// drum.c - 説明は drum.h を参照
#include <nds.h>
#include <stdlib.h>
#include <string.h>

#include "drum.h"
#include "drum_shared.h"
#include "stream.h"
#include "voices/drum_data.h"

_Static_assert(DRUM_OUT_RATE == STREAM_RATE, "DRUM_OUT_RATE (common/drum_shared.h) must equal STREAM_RATE");

// 共有領域の実体 (メインRAM)。ARM9 からはキャッシュを通さない別名 (sh) だけで触る
static drum_shared_t storage;
static drum_shared_t *sh;

static bool     ok;
static bool     in_flight;
static uint32_t flight_hop;
static uint8_t  q_note[DRUM_MAX_EVENTS], q_vel[DRUM_MAX_EVENTS];
static uint16_t q_off[DRUM_MAX_EVENTS];   // ホップの頭からの位置 (サンプル)
static uint32_t n_q;
static bool     reset_req;
static uint32_t timeouts, dropped;

// ARM7 の応答待ち。1 回の確認は数十サイクルなので、これで 0.1〜0.2 秒程度
#define WAIT_SPINS 400000

static bool wait_reply(uint32_t want)
{
    for (int i = 0; i < WAIT_SPINS; i++)
    {
        if (fifoCheckValue32(DRUM_FIFO_CH))
        {
            uint32_t v = fifoGetValue32(DRUM_FIFO_CH);
            if (v == want)
                return true;
            // 以前タイムアウトした要求の遅れた返事は捨てる
        }
    }
    return false;
}

// ---- IMA-ADPCM 展開 (元 drum_engine.cpp の decode_nibble / fetch_nibble と同じ) ----
static const int8_t IMA_INDEX[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8
};
static const int16_t IMA_STEP[89] = {
        7,     8,     9,    10,    11,    12,    13,    14,    16,    17,
       19,    21,    23,    25,    28,    31,    34,    37,    41,    45,
       50,    55,    60,    66,    73,    80,    88,    97,   107,   118,
      130,   143,   157,   173,   190,   209,   230,   253,   279,   307,
      337,   371,   408,   449,   494,   544,   598,   658,   724,   796,
      876,   963,  1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
     2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,
     5894,  6484,  7132,  7845,  8630,  9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static int16_t decode_nibble(uint8_t nib, int16_t *pred, uint8_t *si)
{
    int step = IMA_STEP[*si];
    int delta = step >> 3;
    if (nib & 4) delta += step;
    if (nib & 2) delta += step >> 1;
    if (nib & 1) delta += step >> 2;
    int p = *pred;
    if (nib & 8) p -= delta;
    else         p += delta;
    if (p > 32767)  p = 32767;
    if (p < -32768) p = -32768;
    *pred = (int16_t)p;
    int s = (int)*si + IMA_INDEX[nib];
    if (s < 0)  s = 0;
    if (s > 88) s = 88;
    *si = (uint8_t)s;
    return *pred;
}

static int16_t  *pcm_all;            // 全ドラム音の PCM (約 1.2MB)
static uint32_t  pcm_off[128];
static uint32_t  pcm_total;

// 起動時に全ドラム音を 16bit PCM に展開する。
// 元は発音のたびに先頭から (同じ初期値で) 展開していたので、ここで展開しても値は同じ。
static bool predecode(void)
{
    pcm_total = 0;
    for (int n = 0; n < 128; n++)
        if (drum_map[n].used)
            pcm_total += drum_map[n].length;

    pcm_all = malloc(sizeof(int16_t) * (pcm_total ? pcm_total : 1));
    if (!pcm_all)
        return false;

    uint32_t pos = 0;
    for (int n = 0; n < 128; n++)
    {
        const DrumSample *d = &drum_map[n];
        pcm_off[n] = pos;
        if (!d->used)
            continue;
        int16_t pred = d->init_predictor;
        uint8_t si = d->init_step_index;
        for (uint32_t i = 0; i < d->length; i++)
        {
            uint8_t b = DRUM_ADPCM_DATA[d->offset + (i >> 1)];
            uint8_t nib = (i & 1) ? ((b >> 4) & 0x0F) : (b & 0x0F);
            pcm_all[pos++] = decode_nibble(nib, &pred, &si);
        }
    }
    // ARM7 はキャッシュを通さずメインRAMを読むので、書いた内容を書き出しておく
    DC_FlushRange(pcm_all, sizeof(int16_t) * pcm_total);
    DC_FlushRange(pcm_off, sizeof(pcm_off));
    return true;
}

bool drum_init(void)
{
    if (!predecode())
        return false;

    // 起動時のゼロクリアなどでキャッシュに載った分を書き出してから、以後は別名だけを使う
    DC_FlushRange(&storage, sizeof(storage));
    sh = memUncached(&storage);
    memset(sh, 0, sizeof(*sh));
    sh->pcm = pcm_all;
    sh->pcm_off = pcm_off;
    sh->map = drum_map;

    fifoSendValue32(DRUM_FIFO_CH, DRUM_CMD_INIT | ((uint32_t)sh & DRUM_ARG_MASK));
    ok = wait_reply(DRUM_REPLY_INIT_OK);
    return ok;
}

void drum_note_on(uint8_t note, uint8_t vel, uint16_t offset)
{
    if (n_q < DRUM_MAX_EVENTS)
    {
        q_note[n_q] = note;
        q_vel[n_q] = vel;
        q_off[n_q] = offset;
        n_q++;
    }
    else
    {
        dropped++;
    }
}

void drum_reset(void)
{
    n_q = 0;
    reset_req = true;
}

void drum_begin_hop(uint32_t hop)
{
    if (!ok)
    {
        n_q = 0;
        return;
    }
    if (in_flight)
        drum_finish_hop();   // 念のため (通常は synth が前のホップで受け取り済み)

    sh->n_events = n_q;
    memcpy(sh->ev_note, q_note, n_q);
    memcpy(sh->ev_vel, q_vel, n_q);
    memcpy(sh->ev_off, q_off, n_q * sizeof(uint16_t));
    sh->reset = reset_req ? 1 : 0;
    sh->hop = hop;
    reset_req = false;
    n_q = 0;

    flight_hop = hop & DRUM_ARG_MASK;
    fifoSendValue32(DRUM_FIFO_CH, DRUM_CMD_MIX | flight_hop);
    in_flight = true;
}

const volatile int32_t *drum_finish_hop(void)
{
    if (!in_flight)
        return NULL;
    in_flight = false;
    if (!wait_reply(flight_hop))
    {
        // 応答がない: このホップはドラムなし。続けて止まらないよう 3 回で切り離す
        if (++timeouts >= 3)
            ok = false;
        return NULL;
    }
    return sh->out;
}

// ---- 音声ストリームの開始・停止 (ARM7 経由で左右 2 チャンネルを同時に) ----
bool arm7_stream_start(const int16_t *l, const int16_t *r, uint32_t bytes, uint16_t timer)
{
    if (!ok)
        return false;
    if (in_flight)
        drum_finish_hop();
    sh->stream_l = l;
    sh->stream_r = r;
    sh->stream_bytes = bytes;
    sh->stream_timer = timer;
    fifoSendValue32(DRUM_FIFO_CH, DRUM_CMD_STREAM_START);
    return wait_reply(DRUM_REPLY_STREAM);
}

void arm7_stream_stop(void)
{
    if (!ok)
        return;
    if (in_flight)
        drum_finish_hop();
    fifoSendValue32(DRUM_FIFO_CH, DRUM_CMD_STREAM_STOP);
    wait_reply(DRUM_REPLY_STREAM);
}

void drum_get_status(drum_status_t *st)
{
    st->ok = ok;
    st->active_voices = sh ? sh->active_voices : 0;
    st->arm7_cycles = sh ? sh->arm7_cycles : 0;
    st->arm7_cycles_max = sh ? sh->arm7_cycles_max : 0;
    st->voices_max = sh ? sh->voices_max : 0;
    st->pcm_bytes = pcm_total * sizeof(int16_t);
    st->timeouts = timeouts;
    st->dropped = dropped;
}

void drum_reset_max(void)
{
    if (sh)
        sh->arm7_cycles_max = sh->voices_max = 0;
}
