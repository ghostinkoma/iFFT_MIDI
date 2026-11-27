// midi.c - 説明は midi.h を参照
// 解析の規則は元リポジトリ midi_player.cpp (MIT License, ghostinkoma) に合わせている:
//   - 既定テンポ 500000us/4 分音符 (120BPM)、division 0 は 96 とみなす
//   - FF 51 (テンポ) を全トラックから集める、FF 2F でトラック終了
//   - F0 / F7 (SysEx) は読み飛ばす、ランニングステータス対応
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "midi.h"
#include "stream.h"   // STREAM_RATE

#define MIDI_MAX_TRACKS  64          // 元は 24
#define TRACK_BUF_TOTAL  (64 * 1024) // トラックごとの読み口の合計 (トラック数で分ける)
#define TRACK_BUF_MIN    256

static const char *err_msg = "";

const char *midi_error(void)
{
    return err_msg;
}

// ---------------------------------------------------------------- トラックの読み口
typedef struct
{
    uint32_t start, end;   // ファイル内のチャンクの範囲 (データ部)
    uint32_t pos;          // 次にバッファへ読むファイル位置
    uint8_t *buf;
    uint32_t bsize, bpos, blen;
    uint32_t tick;
    uint8_t  running;
    bool     done;
    // 次のイベント (先読み済み)。data = status | d1<<8 | d2<<16、テンポは 0xFF | us<<8
    uint32_t ntick, ndata;
} trk_t;

static FILE    *file;
static trk_t    trk[MIDI_MAX_TRACKS];
static int      ntrk;
static uint8_t *trk_block;
static uint16_t tpb;

static void trk_reset(trk_t *t)
{
    t->pos = t->start;
    t->bpos = t->blen = 0;
    t->tick = 0;
    t->running = 0;
    t->done = false;
}

// 1 バイト読む (チャンクの終わりなら -1)
static int trk_byte(trk_t *t)
{
    if (t->bpos >= t->blen)
    {
        if (t->pos >= t->end)
            return -1;
        uint32_t n = t->end - t->pos;
        if (n > t->bsize)
            n = t->bsize;
        if (fseek(file, (long)t->pos, SEEK_SET) != 0)
            return -1;
        size_t got = fread(t->buf, 1, n, file);
        if (got == 0)
        {
            t->pos = t->end;   // 読めない: このトラックは終わり
            return -1;
        }
        t->pos += (uint32_t)got;
        t->blen = (uint32_t)got;
        t->bpos = 0;
    }
    return t->buf[t->bpos++];
}

static void trk_skip(trk_t *t, uint32_t n)
{
    uint32_t inbuf = t->blen - t->bpos;
    if (n <= inbuf)
    {
        t->bpos += n;
        return;
    }
    n -= inbuf;
    t->bpos = t->blen;
    t->pos = (t->end - t->pos > n) ? t->pos + n : t->end;
}

static bool trk_at_end(const trk_t *t)
{
    return t->bpos >= t->blen && t->pos >= t->end;
}

static uint32_t trk_varlen(trk_t *t)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++)
    {
        int c = trk_byte(t);
        if (c < 0)
            break;
        v = (v << 7) | (c & 0x7F);
        if (!(c & 0x80))
            break;
    }
    return v;
}

// 次に残すイベント (チャンネルメッセージ 8/9/B/C/E と FF 51 テンポ) を ntick / ndata に。なければ done
static void trk_next(trk_t *t)
{
    while (!t->done)
    {
        if (trk_at_end(t))
            break;
        t->tick += trk_varlen(t);
        if (trk_at_end(t))
            break;
        int b = trk_byte(t);
        if (b < 0)
            break;
        uint8_t status;
        int first = -1;   // ランニングステータスのときに読んでしまった 1 個目のデータバイト
        if (b & 0x80)
        {
            status = (uint8_t)b;
            if (status < 0xF0)
                t->running = status;   // ランニングステータスはチャンネルメッセージのみ
        }
        else
        {
            status = t->running;
            if (!status)
                break;                 // 壊れたデータ
            first = b;
        }

        if (status == 0xFF)
        {
            int type = trk_byte(t);
            if (type < 0)
                break;
            uint32_t mlen = trk_varlen(t);
            if (type == 0x2F)
                break;                 // End of Track
            if (type == 0x51 && mlen == 3)
            {
                int a = trk_byte(t), c = trk_byte(t), d = trk_byte(t);
                if (d < 0)
                    break;
                uint32_t us = ((uint32_t)a << 16) | ((uint32_t)c << 8) | (uint32_t)d;
                t->ntick = t->tick;
                t->ndata = 0xFFu | (us << 8);
                return;
            }
            trk_skip(t, mlen);
        }
        else if (status == 0xF0 || status == 0xF7)
        {
            trk_skip(t, trk_varlen(t));
        }
        else if (status >= 0x80 && status < 0xF0)
        {
            uint8_t type = status & 0xF0;
            int d1, d2 = 0;
            d1 = first >= 0 ? first : trk_byte(t);
            if (d1 < 0)
                break;
            if (type != 0xC0 && type != 0xD0)
            {
                d2 = trk_byte(t);
                if (d2 < 0)
                    break;
            }
            // 元は Note On/Off と Program Change のみ。DS 版はコントロールチェンジとピッチベンドも残す
            if (type == 0x80 || type == 0x90 || type == 0xC0 || type == 0xB0 || type == 0xE0)
            {
                t->ntick = t->tick;
                t->ndata = status | ((uint32_t)(d1 & 0xFF) << 8) | ((uint32_t)(d2 & 0xFF) << 16);
                return;
            }
        }
        else
        {
            break;                     // SMF に現れないはずのバイト
        }
    }
    t->done = true;
}

// ---------------------------------------------------------------- テンポの表
typedef struct
{
    uint32_t tick;
    uint32_t us;    // この tick からのテンポ
    uint64_t acc;   // この tick までの Σ Δtick × テンポ
} tempo_t;

typedef struct
{
    uint32_t tick, seq, us;
} tempo_raw_t;

static tempo_t *tempo_map;
static uint32_t tempo_n;
static uint32_t tempo_j;   // いまの区間 (逐次読みの時刻は増えるだけなので前から進める)

static int cmp_tempo(const void *a, const void *b)
{
    const tempo_raw_t *x = a, *y = b;
    if (x->tick != y->tick)
        return x->tick < y->tick ? -1 : 1;
    return x->seq < y->seq ? -1 : (x->seq > y->seq);
}

static uint32_t tick_to_sample(uint32_t tick)
{
    while (tempo_j + 1 < tempo_n && tempo_map[tempo_j + 1].tick <= tick)
        tempo_j++;
    while (tempo_j > 0 && tempo_map[tempo_j].tick > tick)
        tempo_j--;
    const tempo_t *s = &tempo_map[tempo_j];
    uint64_t acc = s->acc + (uint64_t)(tick - s->tick) * s->us;
    return (uint32_t)(acc * STREAM_RATE / ((uint64_t)tpb * 1000000ull));
}

// ---------------------------------------------------------------- リング (ビン)
static midi_event_t *ring;
static uint32_t ring_cap;          // 2 のべき乗
static uint32_t head, tail;        // 通し番号: [tail, head) がリングにある
static bool     have_unread;
static midi_event_t unread_ev;
static bool     merge_done;
static uint32_t last_sample;       // 最後にリングへ入れたイベントの sample

// 全トラックを時刻順に混ぜて、次の (テンポ以外の) イベントを取る
static bool merge_next(midi_event_t *e)
{
    for (;;)
    {
        int best = -1;
        uint32_t bt = 0;
        for (int i = 0; i < ntrk; i++)
            if (!trk[i].done && (best < 0 || trk[i].ntick < bt))
            {
                best = i;
                bt = trk[i].ntick;
            }
        if (best < 0)
            return false;
        trk_t *t = &trk[best];
        uint32_t d = t->ndata, tick = t->ntick;
        trk_next(t);
        if ((d & 0xFF) == 0xFF)
            continue;   // テンポはテンポの表で反映済み
        e->sample = tick_to_sample(tick);
        e->status = d & 0xFF;
        e->d1 = (d >> 8) & 0x7F;
        e->d2 = (d >> 16) & 0x7F;
        e->pad = 0;
        return true;
    }
}

bool midi_read_direct(midi_event_t *e)
{
    if (have_unread)
    {
        *e = unread_ev;
        have_unread = false;
        return true;
    }
    return merge_next(e);
}

void midi_unread(const midi_event_t *e)
{
    unread_ev = *e;
    have_unread = true;
}

void midi_fill(uint32_t until_sample)
{
    if (!ring)
        return;
    while (!merge_done && head - tail < ring_cap && (head == 0 || last_sample < until_sample))
    {
        midi_event_t e;
        if (!midi_read_direct(&e))
        {
            merge_done = true;
            break;
        }
        ring[head & (ring_cap - 1)] = e;
        head++;
        last_sample = e.sample;
    }
}

uint32_t midi_head(void)
{
    return head;
}

uint32_t midi_tail(void)
{
    return tail;
}

const midi_event_t *midi_at(uint32_t idx)
{
    if (!ring || idx >= head || idx < tail)
        return NULL;
    return &ring[idx & (ring_cap - 1)];
}

void midi_release(uint32_t idx)
{
    if (idx > head)
        idx = head;
    if (idx > tail)
        tail = idx;
}

bool midi_done(void)
{
    return merge_done;
}

uint32_t midi_ready_sample(void)
{
    if (merge_done)
        return UINT32_MAX;
    return head ? last_sample : 0;
}

uint32_t midi_ring_capacity(void)
{
    return ring_cap;
}

bool midi_rewind(void)
{
    if (!file)
        return false;
    for (int i = 0; i < ntrk; i++)
    {
        trk_reset(&trk[i]);
        trk_next(&trk[i]);
    }
    tempo_j = 0;
    head = tail = 0;
    have_unread = false;
    merge_done = false;
    last_sample = 0;
    return true;
}

// ---------------------------------------------------------------- 開く・閉じる
void midi_close(void)
{
    if (file)
        fclose(file);
    file = NULL;
    free(trk_block);
    trk_block = NULL;
    free(tempo_map);
    tempo_map = NULL;
    tempo_n = 0;
    free(ring);
    ring = NULL;
    ring_cap = 0;
    ntrk = 0;
    head = tail = 0;
    merge_done = true;
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static bool fail(const char *msg)
{
    err_msg = msg;
    midi_close();
    return false;
}

bool midi_open(const char *path, midi_info_t *info)
{
    midi_close();
    memset(info, 0, sizeof(*info));

    file = fopen(path, "rb");
    if (!file)
    {
        err_msg = "cannot open";
        return false;
    }
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (size < 14)
        return fail("too small");
    info->file_size = (uint32_t)size;

    // ---- ヘッダ ----
    uint8_t h[14];
    if (fread(h, 1, 14, file) != 14 || memcmp(h, "MThd", 4) != 0)
        return fail("not a MIDI file");
    uint32_t hlen = be32(h + 4);
    uint16_t ntrk_hdr = (uint16_t)((h[10] << 8) | h[11]);
    tpb = (uint16_t)((h[12] << 8) | h[13]);
    if (tpb & 0x8000)
        return fail("SMPTE time not supported");
    if (tpb == 0)
        tpb = 96;
    if (ntrk_hdr > MIDI_MAX_TRACKS)
        ntrk_hdr = MIDI_MAX_TRACKS;

    // ---- トラックの位置を調べる ----
    ntrk = 0;
    long pos = 8 + (long)hlen;
    while (ntrk < ntrk_hdr && pos + 8 <= size)
    {
        uint8_t ch[8];
        if (fseek(file, pos, SEEK_SET) != 0 || fread(ch, 1, 8, file) != 8)
            break;
        uint32_t clen = be32(ch + 4);
        if (pos + 8 + (long)clen > size)
            clen = (uint32_t)(size - pos - 8);   // 末尾が欠けているファイルも読めるだけ読む
        if (memcmp(ch, "MTrk", 4) == 0)
        {
            trk[ntrk].start = (uint32_t)pos + 8;
            trk[ntrk].end = (uint32_t)pos + 8 + clen;
            ntrk++;
        }
        pos += 8 + (long)clen;
    }
    info->tracks = (uint16_t)ntrk;
    info->tpb = tpb;

    // ---- 読み口のバッファ (流し読みでは 1 トラックずつ全部を使い、再生ではトラック数で分ける) ----
    trk_block = malloc(TRACK_BUF_TOTAL);
    if (!trk_block)
        return fail("out of memory (track buffers)");

    // ---- 流し読み: トラックごとに最後まで読み、テンポ・長さ・楽器・数を集める ----
    uint32_t tempo_cap = 64, tempo_cnt = 0, seq = 0, max_tick = 0;
    bool any = false;
    tempo_raw_t *raw = malloc(sizeof(tempo_raw_t) * tempo_cap);
    if (!raw)
        return fail("out of memory (tempo)");
    for (int i = 0; i < ntrk; i++)
    {
        trk_t *t = &trk[i];
        t->buf = trk_block;
        t->bsize = TRACK_BUF_TOTAL;
        trk_reset(t);
        for (trk_next(t); !t->done; trk_next(t))
        {
            uint32_t d = t->ndata;
            seq++;
            if ((d & 0xFF) == 0xFF)
            {
                if (tempo_cnt == tempo_cap)
                {
                    tempo_raw_t *nr = realloc(raw, sizeof(tempo_raw_t) * tempo_cap * 2);
                    if (!nr)
                    {
                        free(raw);
                        return fail("out of memory (tempo)");
                    }
                    raw = nr;
                    tempo_cap *= 2;
                }
                raw[tempo_cnt++] = (tempo_raw_t){ t->ntick, seq, d >> 8 };
                continue;
            }
            const uint8_t st = d & 0xFF, type = st & 0xF0, chn = st & 0x0F;
            const uint8_t d1 = (d >> 8) & 0x7F, d2 = (d >> 16) & 0x7F;
            info->events++;
            if (!any || t->ntick > max_tick)
                max_tick = t->ntick;
            any = true;
            if (type == 0x90 && d2)
                info->note_ons++;
            else if (type == 0xB0)
            {
                if (d1 == 7 || d1 == 11)
                    info->cc_volume++;
                else if (d1 == 64)
                    info->cc_sustain++;
            }
            else if (type == 0xE0)
                info->bends++;
            else if (type == 0xC0 && chn != 9)
                info->programs[d1] = 1;
        }
    }
    info->tempo_changes = tempo_cnt;

    // テンポの表: tick 順 (同じ tick はトラック順・出現順)。最初は 120BPM
    qsort(raw, tempo_cnt, sizeof(tempo_raw_t), cmp_tempo);
    tempo_map = malloc(sizeof(tempo_t) * (tempo_cnt + 1));
    if (!tempo_map)
    {
        free(raw);
        return fail("out of memory (tempo)");
    }
    tempo_map[0] = (tempo_t){ 0, 500000, 0 };
    tempo_n = 1;
    for (uint32_t i = 0; i < tempo_cnt; i++)
    {
        const tempo_t *p = &tempo_map[tempo_n - 1];
        tempo_t nt;
        nt.tick = raw[i].tick;
        nt.acc = p->acc + (uint64_t)(raw[i].tick - p->tick) * p->us;
        nt.us = raw[i].us ? raw[i].us : 500000;
        tempo_map[tempo_n++] = nt;
    }
    free(raw);
    tempo_j = 0;
    info->length_samples = any ? tick_to_sample(max_tick) : 0;

    // ---- 再生用: 読み口をトラック数で分ける ----
    uint32_t each = ntrk ? (TRACK_BUF_TOTAL / (uint32_t)ntrk) & ~3u : TRACK_BUF_TOTAL;
    if (each < TRACK_BUF_MIN)
        each = TRACK_BUF_MIN;   // 64 トラック × 1KB = 64KB に収まる
    for (int i = 0; i < ntrk; i++)
    {
        trk[i].buf = trk_block + (uint32_t)i * each;
        trk[i].bsize = each;
    }

    // ---- リング (ビン): 大きく取れなければ小さく ----
    for (uint32_t cap = 65536; cap >= 4096 && !ring; cap >>= 1)
    {
        ring = malloc(sizeof(midi_event_t) * cap);
        if (ring)
            ring_cap = cap;
    }
    if (!ring)
        return fail("out of memory (event ring)");

    midi_rewind();
    err_msg = "";
    return true;
}
