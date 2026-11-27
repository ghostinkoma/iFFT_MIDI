// stream.c - 説明は stream.h を参照
#include <nds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "drum.h"   // arm7_stream_start (ARM7 で左右を同時に鳴らす)
#include "stream.h"

// ---- サウンドチャンネルとタイマーの周期を揃える ----
// サウンドタイマーは STREAM_SND_TIMER (512) を直接設定する (ARM7 の自前コマンド)。
// libnds の soundPlaySample を使う予備の経路でも、libnds の式
//   タイマー値 = (BUS_CLOCK/2 + (rate+1)/2) / rate   (16.76MHz 単位、小数切り捨て。libnds7 の逆アセンブルで確認)
// が 32728Hz → 512 になるので同じ周期になる。
// → 1 サンプル = 512 × 2 = 1024 バスクロック、実際のレートは 33513982/1024 = 32728.5Hz。
#define SND_TMR_TICKS   STREAM_SND_TIMER                                        // 512
#define BUS_PER_SAMPLE  (SND_TMR_TICKS * 2)                                     // 1024
_Static_assert((BUS_CLOCK / 2 + (STREAM_RATE + 1) / 2) / STREAM_RATE == STREAM_SND_TIMER,
               "STREAM_RATE must map to STREAM_SND_TIMER in libnds");
// 1 ホップ = 1024 × 1024 = 1,048,576 バスクロック = 64 分周で 16384 カウント (割り切れる)
#define HOP_TIMER_COUNT ((BUS_PER_SAMPLE * STREAM_HOP) / 64)
_Static_assert((BUS_PER_SAMPLE * STREAM_HOP) % 64 == 0, "hop must be a whole number of /64 ticks");
_Static_assert(HOP_TIMER_COUNT < 65536, "hop timer overflow");

#define HOP_TIMER  3   // タイマー0/1 は cpuStartTiming (計測)、2 は libnds のシステムカウンタ用

// 左右それぞれのリングバッファ (ステレオ。DS 版で追加)
static int16_t ring_l[STREAM_RING * STREAM_HOP] __attribute__((aligned(32)));
static int16_t ring_r[STREAM_RING * STREAM_HOP] __attribute__((aligned(32)));

static stream_render_fn render_fn;
static volatile u32 play_hop;      // いま再生中のホップ番号 (タイマー割り込みで進む)
static volatile u32 rendered_hop;  // 合成済みのホップ数 (次に作るホップ番号)
static volatile u32 underruns;
static volatile bool muted;
static u32 last_cycles, max_cycles;
static int channel_l = -1, channel_r = -1;   // soundPlaySample を使ったとき (ARM7 が応答しないとき) のチャンネル
static bool arm7_started;

static void hop_timer_isr(void)
{
    play_hop++;
    // 再生が始まったホップがまだ作られていない → 音切れ
    if (!muted && rendered_hop <= play_hop)
        underruns++;
}

// 再生開始からの経過時間 (64 分周タイマー単位 = ARM9 128 サイクル)。
// ホップタイマーのカウンタと play_hop から求めるので、合成側が cpuStartTiming を使っても干渉しない。
// play_hop とホップ内のカウント (0..HOP_TIMER_COUNT-1) を矛盾なく読む
static void stream_read_hop(u32 *hop_out, u32 *cnt_out)
{
    u32 hop, cnt;
    int old = enterCriticalSection();
    cnt = TIMER_DATA(HOP_TIMER);
    hop = play_hop;
    // 読む直前にオーバーフローして割り込みが保留中なら 1 ホップ進める
    if (REG_IF & IRQ_TIMER(HOP_TIMER))
    {
        cnt = TIMER_DATA(HOP_TIMER);
        hop++;
    }
    leaveCriticalSection(old);
    *hop_out = hop;
    *cnt_out = cnt - (65536 - HOP_TIMER_COUNT);
}

// 注意: hop × 16384 なので約 2.28 時間で 2^32 を回って折り返す。差 (経過時間の計測) にだけ使うこと
static u32 stream_ticks(void)
{
    if (!(TIMER_CR(HOP_TIMER) & TIMER_ENABLE))
        return 0;
    u32 hop, cnt;
    stream_read_hop(&hop, &cnt);
    return hop * HOP_TIMER_COUNT + cnt;
}

// ---- 録音 (調査用。stream_capture_*) ----
static int16_t *cap_buf;   // 左右交互
static u32 cap_len, cap_pos;   // サンプル数 (片チャンネル)

bool stream_capture_start(u32 seconds)
{
    free(cap_buf);
    cap_len = seconds * STREAM_RATE;
    cap_pos = 0;
    cap_buf = malloc(cap_len * 2 * sizeof(int16_t));
    if (!cap_buf)
        cap_len = 0;
    return cap_buf != NULL;
}

bool stream_capture_done(void)
{
    return cap_buf && cap_pos >= cap_len;
}

bool stream_capture_save(const char *path)
{
    if (!cap_buf)
        return false;
    FILE *f = fopen(path, "wb");
    if (!f)
        return false;
    const u32 data = cap_pos * 4, rate = 16756991 / STREAM_SND_TIMER;   // 実際のレート 32728Hz
    u8 h[44];
    memcpy(h, "RIFF", 4);
    u32 v = 36 + data; memcpy(h + 4, &v, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4);
    u16 s = 1; memcpy(h + 20, &s, 2);          // PCM
    s = 2; memcpy(h + 22, &s, 2);              // 2ch
    memcpy(h + 24, &rate, 4);
    v = rate * 4; memcpy(h + 28, &v, 4);
    s = 4; memcpy(h + 32, &s, 2);
    s = 16; memcpy(h + 34, &s, 2);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data, 4);
    bool ok = fwrite(h, 1, 44, f) == 44 && fwrite(cap_buf, 1, data, f) == data;
    fclose(f);
    free(cap_buf);
    cap_buf = NULL;
    return ok;
}

static void render_one(void)
{
    u32 hop = rendered_hop;
    int16_t *dst_l = &ring_l[(hop % STREAM_RING) * STREAM_HOP];
    int16_t *dst_r = &ring_r[(hop % STREAM_RING) * STREAM_HOP];

    // 起動前 (タイマー停止中) は計測しない
    u32 t0 = stream_ticks();
    render_fn(dst_l, dst_r, hop);
    u32 cyc = (stream_ticks() - t0) * 128;

    // サウンド DMA はキャッシュを通らずメインRAMを読むので、書き戻しておく
    DC_FlushRange(dst_l, STREAM_HOP * sizeof(int16_t));
    DC_FlushRange(dst_r, STREAM_HOP * sizeof(int16_t));

    // 録音 (調査用): 合成した左右をそのまま (左右交互に) ためる
    if (cap_buf && cap_pos < cap_len)
    {
        for (int n = 0; n < STREAM_HOP && cap_pos < cap_len; n++)
        {
            cap_buf[cap_pos * 2] = dst_l[n];
            cap_buf[cap_pos * 2 + 1] = dst_r[n];
            cap_pos++;
        }
    }

    last_cycles = cyc;
    if (cyc > max_cycles)
        max_cycles = cyc;
    rendered_hop = hop + 1;
}

void stream_start(stream_render_fn fn)
{
    render_fn = fn;
#ifdef TEST_HOP_START   // 試験用: 長時間動かした状態から始める (STREAM_RING の倍数にすること)
    play_hop = TEST_HOP_START;
    rendered_hop = TEST_HOP_START;
#else
    play_hop = 0;
    rendered_hop = 0;
#endif
    underruns = 0;
    last_cycles = max_cycles = 0;

    // 再生前に 3 ホップ分 (0,1,2) を作っておく
    while (rendered_hop < STREAM_RING - 1)
        render_one();
    max_cycles = 0; // 起動時の計測は除外

    soundEnable();
    // 左右 2 チャンネル (パン 0 / 127) を同時に鳴らし始める。
    // ARM7 にレジスタを直接書かせるので、2 本の開始がずれない。
    // ARM7 が応答しないときは libnds の soundPlaySample を 2 回 (わずかにずれる可能性あり)
    arm7_started = arm7_stream_start(ring_l, ring_r, sizeof(ring_l), SND_TMR_TICKS);
    if (!arm7_started)
    {
        channel_l = soundPlaySample(ring_l, SoundFormat_16Bit, sizeof(ring_l), STREAM_RATE, 127, 0, true, 0);
        channel_r = soundPlaySample(ring_r, SoundFormat_16Bit, sizeof(ring_r), STREAM_RATE, 127, 127, true, 0);
    }
    timerStart(HOP_TIMER, ClockDivider_64, (u16)(65536 - HOP_TIMER_COUNT), hop_timer_isr);
}

void stream_mute_begin(void)
{
    muted = true;
    memset(ring_l, 0, sizeof(ring_l));
    memset(ring_r, 0, sizeof(ring_r));
    DC_FlushRange(ring_l, sizeof(ring_l));
    DC_FlushRange(ring_r, sizeof(ring_r));
}

void stream_mute_end(void)
{
    // 今鳴っている (無音の) ホップの 2 つ先から作り直す。
    // 次のホップから作ると、今のホップの残り時間 (0〜1 ホップのどこか) が短いときに間に合わず
    // 音切れになっていた。次のホップは無音のまま流し、丸 1 ホップ以上の余裕を取る。
    int old = enterCriticalSection();
    rendered_hop = play_hop + 2;
    leaveCriticalSection(old);
    muted = false;
    stream_update();
}

void stream_update(void)
{
    if (!render_fn || muted)
        return;
    // 再生中 (play_hop) の次と、その次まで作る。play_hop - 1 のスロットは触らない。
    // 1 回に作るのは最大 2 ホップ。合成が 1 ホップの時間に収まらないほど重いとき、ここで
    // 追いつこうと回り続けて画面やボタンの処理まで止まっていたため (そのときは音切れになる)。
    for (int i = 0; i < 2 && rendered_hop < play_hop + STREAM_RING - 1; i++)
        render_one();
}

void stream_stop(void)
{
    timerStop(HOP_TIMER);
    if (arm7_started)
        arm7_stream_stop();
    if (channel_l >= 0)
        soundKill(channel_l);
    if (channel_r >= 0)
        soundKill(channel_r);
    channel_l = channel_r = -1;
    arm7_started = false;
    render_fn = NULL;
}

void stream_get_stats(stream_stats_t *st)
{
    st->hops_played = play_hop;
    st->underruns   = underruns;
    st->last_cycles = last_cycles;
    st->max_cycles  = max_cycles;
    st->hop_cycles  = BUS_PER_SAMPLE * STREAM_HOP * 2; // ARM9 は バスクロック ×2
}

uint32_t stream_play_position(void)
{
    // サンプル単位で数える (2^32 サンプル ≒ 36 時間で折り返し、start_hop × STREAM_HOP と同じ桁で回る)。
    // 以前は stream_ticks() (約 2.28 時間で折り返し) を 16 で割っていたため、
    // 長時間動かすと位置が 2^28 サンプルで巻き戻り、曲の位置が負のままになってノーツが消えていた。
    if (!(TIMER_CR(HOP_TIMER) & TIMER_ENABLE))
        return 0;
    u32 hop, cnt;
    stream_read_hop(&hop, &cnt);
    return hop * STREAM_HOP + cnt * 64 / BUS_PER_SAMPLE;   // 1 サンプル = BUS_PER_SAMPLE / 64 カウント
}

void stream_reset_max(void)
{
    max_cycles = 0;
}
