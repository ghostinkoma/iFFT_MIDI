// synth.arm.c - 説明は synth.h を参照
// 元: ghostinkoma/iFFT_MIDI palette_synth.cpp (MIT License)
#include <nds.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "synth.h"
#include "ifft_fast.h"
#include "stream.h"
#include "voices/voice_table.h"

#define HOP         STREAM_HOP              // 1024
#define PS_HALF     (FFT_N / 2 + 1)         // 1025
#define SINTAB_BITS 11
#define SINTAB      (1 << SINTAB_BITS)      // 2048
#define MASTER_GAIN 9000                    // 元 CFG_MASTER_GAIN
#define HOP_MS      ((double)HOP * 1000.0 / STREAM_RATE)   // 31.3ms (24kHz のときは 42.67ms)
#define DAMPER_TAU_MS 80.0                  // 離鍵後の減衰 (元と同じ)
#define ENV_OFF     98                      // 元の env < 0.003 で発音終了 (Q15)
#define CAT_DRUM    16

static int16_t sin_tab[SINTAB];
static int16_t hann[FFT_N];
static int32_t ola_tail[2][HOP];   // 左右それぞれの、次のホップに足す後半
static int32_t damper_q15;

// カテゴリ別ゲイン (元 config.h の CFG_GAIN_* を Q15 化。(int)(g * 32767.0f) と同じ値)
static const float cat_gain_f[17] = {
    1.2f,  // 0  Piano
    1.1f,  // 1  Chromatic
    1.1f,  // 2  Organ
    1.1f,  // 3  Guitar
    1.2f,  // 4  Bass
    1.1f,  // 5  Strings
    1.1f,  // 6  Ensemble
    1.2f,  // 7  Brass
    0.8f,  // 8  Reed
    1.0f,  // 9  Pipe
    1.1f,  // 10 Synth Lead
    1.1f,  // 11 Synth Pad
    1.1f,  // 12 Synth FX
    1.1f,  // 13 Ethnic
    1.1f,  // 14 Percussive
    0.7f,  // 15 SFX
    0.21f, // 16 Drum
};
static int32_t cat_gain_q15[17];

typedef struct
{
    uint8_t  st;         // 1: アタック 2: 打鍵中 3: 離鍵後
    uint8_t  off_pending; // アタック前 (まだ 1 度も鳴っていない) に離鍵された
    uint8_t  pedal_held;  // 離鍵されたがダンパーペダルで鳴らし続けている
    uint8_t  midi;
    uint8_t  channel;
    uint8_t  vel;
    uint8_t  sustained;
    uint8_t  is_drum;
    uint8_t  nh;
    uint8_t  cat;
    uint16_t voice;
    int32_t  decay_q15;  // 1 ホップごとに env に掛ける値
    uint32_t bin_q16;    // 基音の bin 位置 (16.16 固定小数点)
    uint32_t phi;        // 位相 (2^32 = 1 周)
    uint32_t dphi;       // 1 ホップで進む位相
    uint32_t end_hop;
    const int16_t *harm;
    const int16_t *late;    // 遅い時点の倍音 (DS 版で追加。時間で変わる音色)
    const uint32_t *hs;     // 伸ばした倍音番号 h×√((1+Bh²)/(1+B)) (16.16)。非調和性のない音色は NULL
    uint32_t age;           // 打鍵からの経過 (サンプル)
    uint16_t onset_q15;     // 最初のフレームだけ掛ける音量 (ホップの途中で鳴り始める音。DS 版で追加)
    // ホップの途中の離鍵 (DS 版で追加。release_note を参照)
    uint8_t  rel_wait;      // 1: 次のフレームまで打鍵中のまま鳴らし、その次から離鍵後の減衰
    uint8_t  rel_first;     // 1: 離鍵後の最初のフレーム (減衰を rel_f 乗にする)
    uint16_t rel_f;         // 離鍵後の最初のフレームの減衰の指数 (Q15、32768 = 1 ホップ分)
    uint16_t rel_o;         // アタック前に離鍵されたときの、ホップの中の位置
    int16_t  key_itd_us;    // 鍵盤の位置による左右の時間差 (µs。ピアノ系だけ。+ = 右が遅れる = 左寄り)
} note_t;

// ノートオンを整数演算だけにするための事前計算表 (DS には FPU がなく、
// pow/exp をノートオンのたびに計算すると 1 音 2.5 万サイクル以上かかる)
static uint32_t pitch_dphi[128];      // MIDI ノートごとの 1 ホップの位相増分
static uint32_t pitch_bin_q16[128];   // MIDI ノートごとの基音 bin 位置 (16.16)
static int32_t *voice_decay_q15;      // 音色ごとの減衰係数 (VOICE_COUNT 個)
static uint64_t pitch_cph_q32[128];   // MIDI ノートごとの 1 ホップの位相増分 (整数部も含む。ベンド計算用)

// ---- チャンネルごとの状態 (DS 版で追加。MIDI の CC とピッチベンド) ----
#define SYNTH_CHANNELS 32             // DEMO は 2〜31 も使う
#define GAIN_ONE       32768          // チャンネル音量の 1.0
static int32_t  ch_gain[SYNTH_CHANNELS];      // 音量 × エクスプレッション (Q15, GAIN_ONE = 1.0)
static uint8_t  ch_sustain[SYNTH_CHANNELS];   // ダンパーペダル
static uint32_t ch_bend[SYNTH_CHANNELS];      // 周波数の倍率 (16.16, 65536 = ベンドなし)
static int32_t  ch_pan_l[SYNTH_CHANNELS];     // パン (CC10) の左右の係数 (Q15, GAIN_ONE = 1.0)
static int32_t  ch_pan_r[SYNTH_CHANNELS];
static int16_t  ch_itd_us[SYNTH_CHANNELS];    // パンによる左右の時間差 (µs。+ = 右が遅れる = 左寄り)
static uint8_t  ch_pan_center[SYNTH_CHANNELS]; // パンが中央 (CC10 = 64): 鍵盤の位置による広がりを使う
static int32_t  mix_gain_l = GAIN_ONE, mix_gain_r = GAIN_ONE;   // ドラム (足し込む波形) のパン

// ---- 時間差によるステレオ (DS 版で追加) ----
// 音量差だけのパンに、左右の到達時間の差 (ITD) を足す。右を τ 遅らせるのは、周波数 f の倍音の位相を
// 右だけ 2πfτ 遅らせるのと同じなので、倍音を置くときに左 +πfτ、右 −πfτ の位相を足す (全体の時刻は動かない)。
// 位相は 2^32 で 1 周なので、Δ/2 = 倍音の bin 位置 (16.16) × (bin 間隔 × τ/2 × 2^16) を 32 ビットで掛ければよい
// (あふれた分は 1 周の整数倍なので、そのまま正しい角度になる)。iFFT の回数は増えない。
//   A. パン (CC10): 端で ±ITD_PAN_US。音量差のパンはそのまま
//   B. 鍵盤の位置: パンが中央のチャンネルのピアノ系 (GM 0〜7) だけ、A0 で左・C8 で右に ±ITD_KEY_US
// 時間差は大きいほど左右に分かれるが、左右を足す (スピーカーが近い・モノラルで聞く) と 1/(2τ) Hz ごとに
// 打ち消し合う谷ができるので、人の耳の最大 (約 0.65ms) より控えめにしてある。
// 時間差を付けるのは 1.5kHz より下の倍音だけ (bin 94 未満)。人は両耳の位相差で方向を聞き分けるのが約 1.5kHz までで、
// それより上は音量差で聞いている (二重説)。上の倍音は音量差のパンだけにすると、負荷が減り (128 音のピアノで
// 倍音配置 +21% → 数%)、左右を足したときの打ち消し合いも高音で起きない。
#define ITD_PAN_US 500
#define ITD_KEY_US 250
#define ITD_MAX_BIN 94
// bin 間隔 (32728.5 / 2048 Hz) × 1µs × 2^32 / 2 (左右に半分ずつ) を 16.16 で。≒ 1.047 × 2^16 / 2
#define ITD_HALF_PER_US_Q16 34319
static bool feat_itd = true;

// 同時発音の枠の置き換えの回数 (デバッグ表示用): 置き換えた回数 / そのうち、まだ鳴っていない音を置き換えた回数
static uint32_t steal_count, lost_count, held_stolen;

void synth_steal_stats(uint32_t *steals, uint32_t *held, uint32_t *lost)
{
    *steals = steal_count;
    *held = held_stolen;
    *lost = lost_count;
}
static uint32_t semi_q16[97];                 // 2^(k/12)    k = -48..48 (16.16)
static uint32_t cent_q16[100];                // 2^(c/1200)  c = 0..99   (16.16)

static note_t notes[SYNTH_MAX_POLY];

// まだノートオフを受け取っていない (押されている) 音か。
//   st 1 (アタック前): 離鍵の予約 (off_pending) がなければ押されている
//   st 2 (打鍵中)   : ホップの途中の離鍵待ち (rel_wait) でも、ペダルで伸ばしている (pedal_held) のでもなければ押されている
static inline bool held_unreleased(const note_t *n)
{
    if (n->st == 1)
        return !n->off_pending;
    if (n->st == 2)
        return !n->rel_wait && !n->pedal_held;
    return false;
}

// 読み捨てるノートオフの数 (チャンネル × 音高)。同じ音を打ち直したとき、前の音 (まだノートオフ前) はその場で止めるか
// 新しい音とまとめるので、前の音のノートオフが後で来ても新しい音を止めないようにする
static uint8_t off_owed[32][128];

// ---- ホップの途中で鳴り始める音 (DS 版で追加) ----
// 合成は 1 ホップ (1024 サンプル = 31ms) ごとなので、元はノートオンがホップの頭にそろい、発音の時刻が最大 31ms ずれていた
// (速い曲でテンポが揺れて聞こえる)。音が立ち上がる途中の 50% の点を「MIDI の時刻 + 半ホップ」に合わせるため、
// 最初のフレームだけ音量を s 倍にする。Hann 窓の 50% OLA では、最初のホップの包絡は s·w(n)、次のホップは s + (1−s)·w(n)
// (w は窓の立ち上がり)。ホップ内の位置 o に対して 50% の点が 512 + o に来る s を前もって求めておく:
//   o < 512 : s = 0.5 / w(512 + o)            (1 → 0.5)
//   o ≥ 512 : a = w(o − 512), s = (0.5 − a) / (1 − a)   (0.5 → 0)
// ドラム (ARM7) も同じ「半ホップ + o」遅らせて鳴らすので、両方そろう。
static uint16_t onset_tab[HOP];
static uint16_t next_onset_offset;

void synth_set_event_offset(uint16_t offset)
{
    next_onset_offset = offset < HOP ? offset : HOP - 1;
}

// 次のイベントのホップの中の位置を取り出す (1 回使ったら 0 に戻す)
static uint16_t take_offset(void)
{
    uint16_t o = next_onset_offset;
    next_onset_offset = 0;
    return o;
}

// r^f (r: Q15 の減衰係数、f: Q15 の指数 0〜1)。√r を求め、1 → √r → r を 2 本の直線でつなぐ
// (誤差 0.1dB 以下。DS には FPU がないので pow は使わない)
static int32_t pow_frac_q15(int32_t r, uint32_t f)
{
    if (f >= 32768)
        return r;
    uint32_t x = (uint32_t)r << 15, s = 0;   // √(r × 2^15) = √r (Q15)
    for (uint32_t bit = 1u << 30; bit; bit >>= 2)
    {
        if (x >= s + bit)
        {
            x -= s + bit;
            s = (s >> 1) + bit;
        }
        else
            s >>= 1;
    }
    const int32_t sr = (int32_t)s;
    if (f < 16384)
        return 32768 - (int32_t)(((int64_t)(32768 - sr) * f) >> 14);
    return sr - (int32_t)(((int64_t)(sr - r) * (f - 16384)) >> 14);
}
// 非調和性のある音符の倍音ごとの位相 (DS 版で追加。128 音 × 65 = 33KB、メインRAM)
static uint32_t note_hph[SYNTH_MAX_POLY][VOICE_HARM_MAX + 1];
static uint32_t **voice_hs;            // 音色ごとの伸ばした倍音番号の表 (非調和性のない音色は NULL)
static uint32_t t_early_smp, t_span_smp; // 2 つの解析窓の中心 (打鍵から) と、その間隔 (サンプル)
static bool feat_late = true, feat_inharm = true;   // 聞き比べ用の切り替え (synth_set_features)
static bool feat_kernel = false;                     // 倍音を正確な位置に置く (false = 元の一番近い bin)。
                                                     // 聞いて差がなかったので既定は元の方式 (R で切り替え)
static bool feat_phase_lock = true;                  // 倍音の位相を共通の時計で決める (false = 打鍵ごとにランダム)
static uint32_t synth_next_hop;                      // 次に合成するホップ番号 (位相の共通の時計)
static bool kernel_overload;                         // 重すぎて一時的に一番近い bin に置いている
static bool feat_restrike = true;                    // 同じ音の打ち直しを新しい打鍵にする (false = 元の再トリガー)
#define HOP_BUDGET (STREAM_HOP * STREAM_SND_TIMER * 2u)   // 1 ホップの ARM9 サイクル数 (約 210 万)

// 正確な位置に置くための表 (synth_init で作る)。小数部 δ を KQ 段階に分ける
#define KQ 128
static int16_t  ktab[KQ + 1][4];   // 4 本の bin の重み (−1)^t × G(δ − t)、Q15
static uint32_t krot[KQ + 1];      // 位相の回転 πδ(N−1)/N (2^32 = 1 周)
// ノートオン/オフで毎回全ノートを探すため、探索に使う値だけを小さな配列に分けて持つ。
// (note_t 128 個 = 5KB は 4KB のデータキャッシュに入らず、探索のたびに
//  メインRAMを読み直して 1 音 7000 サイクル近くかかっていた)
//   note_key: 0 = 空き、それ以外 = 0x80000000 | channel<<24 | voice<<8 | midi
//   note_env: エンベロープ (Q15 0〜32767)。空きがないとき一番小さい音を置き換えるのに使う
#define NOTE_KEY(ch, voice, midi) (0x80000000u | ((uint32_t)(ch) << 24) | ((uint32_t)(voice) << 8) | (midi))
#define NOTE_KEY_CH_MIDI_MASK     0xFF0000FFu
static uint32_t note_key[SYNTH_MAX_POLY];
static int32_t  note_env[SYNTH_MAX_POLY];
static int active_notes;
static int active_harms;
static uint32_t prof_paint, prof_ifft, prof_wait, prof_post;
static int32_t  level_peak, level_peak_max;    // ソフトクリップ前の最大値
static int32_t  side_peak[2];                  // 左右それぞれの最大値 (synth_reset_levels まで)
static uint32_t clip_samples, total_samples;   // ソフトクリップにかかったサンプル数 / 全サンプル数
static synth_mix_source_fn mix_source;
static uint32_t s_prng = 0xC0FFEE42u;

static uint32_t prng_next(void)
{
    s_prng = s_prng * 1664525u + 1013904223u;
    return s_prng;
}

static void ns_init(void);

void synth_init(void)
{
    ifft_fast_init();
    for (int i = 0; i < SINTAB; i++)
        sin_tab[i] = (int16_t)lround(sin(2.0 * M_PI * i / SINTAB) * 32767.0);
    for (int n = 0; n < FFT_N; n++)
        hann[n] = (int16_t)lround((0.5 - 0.5 * cos(2.0 * M_PI * n / FFT_N)) * 32767.0);
    for (int o = 0; o < HOP; o++)
    {
        double s;
        if (o < HOP / 2)
            s = 0.5 / (0.5 - 0.5 * cos(M_PI * (HOP / 2 + o) / HOP));
        else
        {
            const double a = 0.5 - 0.5 * cos(M_PI * (o - HOP / 2) / HOP);
            s = (0.5 - a) / (1.0 - a);
        }
        onset_tab[o] = (uint16_t)lround(s * 32767.0);
    }
    for (int c = 0; c < 17; c++)
        cat_gain_q15[c] = (int32_t)(cat_gain_f[c] * 32767.0f);
    ns_init();

    for (int m = 0; m < 128; m++)
    {
        double f = 440.0 * pow(2.0, (m - 69) / 12.0);
        double cph = f * HOP / STREAM_RATE;
        pitch_dphi[m] = (uint32_t)((cph - floor(cph)) * 4294967296.0);
        pitch_bin_q16[m] = (uint32_t)(f * FFT_N / STREAM_RATE * 65536.0 + 0.5);
        pitch_cph_q32[m] = (uint64_t)(cph * 4294967296.0);
    }
    for (int k = -48; k <= 48; k++)
        semi_q16[k + 48] = (uint32_t)(pow(2.0, k / 12.0) * 65536.0 + 0.5);
    for (int c = 0; c < 100; c++)
        cent_q16[c] = (uint32_t)(pow(2.0, c / 1200.0) * 65536.0 + 0.5);
    synth_reset_channels();

    // 減衰時定数は音色ごとに決まっているので、起動時に全音色分を計算 (約 0.3 秒)
    if (!voice_decay_q15)
        voice_decay_q15 = malloc(sizeof(int32_t) * VOICE_COUNT);
    for (int v = 0; v < VOICE_COUNT; v++)
    {
        double tau = voice_table[v].decay_tau_ms;
        if (tau < 50.0)   tau = 50.0;
        if (tau > 5000.0) tau = 5000.0;
        voice_decay_q15[v] = (int32_t)(exp(-HOP_MS / tau) * 32768.0);
    }

    // 正確な位置に置くための表: Hann 窓のスペクトル G(x) = 0.5R(x) + 0.25R(x+1) + 0.25R(x−1)、
    // R(x) = sin(πx) / (N sin(πx/N))  (PC の数値シミュレーションで、揺れ ±0.3dB・誤差 −33dB を確認)
    for (int q = 0; q <= KQ; q++)
    {
        double d = (double)q / KQ;
        for (int t = 0; t < 4; t++)
        {
            int tt = t - 1;                 // −1..2
            double x = d - tt, g = 0.0;
            for (int s3 = -1; s3 <= 1; s3++)
            {
                double xx = x + s3;
                double r = fabs(xx) < 1e-9 ? 1.0 : sin(M_PI * xx) / (FFT_N * sin(M_PI * xx / FFT_N));
                g += (s3 == 0 ? 0.5 : 0.25) * r;
            }
            if (tt & 1)
                g = -g;                     // (−1)^t
            ktab[q][t] = (int16_t)lround(g * 32768.0);
        }
        krot[q] = (uint32_t)(d * (FFT_N - 1) / FFT_N * 2147483648.0);   // π·δ·(N−1)/N
    }

    // 時間で変わる音色: 解析窓の中心の時刻 (サンプル)
    t_early_smp = (uint32_t)(VOICE_T_EARLY_MS * STREAM_RATE / 1000.0f);
    t_span_smp = (uint32_t)((VOICE_T_LATE_MS - VOICE_T_EARLY_MS) * STREAM_RATE / 1000.0f);
    if (t_span_smp < 1)
        t_span_smp = 1;

    // 非調和性: B > 0 の音色 (ピアノ) だけ、伸ばした倍音番号の表を作る
    if (!voice_hs)
        voice_hs = calloc(VOICE_COUNT, sizeof(uint32_t *));
    for (int v = 0; v < VOICE_COUNT; v++)
    {
        double B = VOICE_INHARM[v];
        if (B <= 0.0 || voice_hs[v])
            continue;
        int nh = voice_table[v].nh;
        uint32_t *t = malloc(sizeof(uint32_t) * (nh + 1));
        if (!t)
            continue;
        t[0] = 0;
        for (int h = 1; h <= nh; h++)
            t[h] = (uint32_t)(h * sqrt((1.0 + B * h * h) / (1.0 + B)) * 65536.0 + 0.5);
        voice_hs[v] = t;
    }

    damper_q15 = (int32_t)(exp(-HOP_MS / DAMPER_TAU_MS) * 32768.0);
    memset(notes, 0, sizeof(notes));
    memset(note_key, 0, sizeof(note_key));
    memset(note_env, 0, sizeof(note_env));
    memset(ola_tail, 0, sizeof(ola_tail));
    active_notes = 0;
}

static void release_note(note_t *n, uint16_t o);

void synth_note_on(uint8_t midi, uint8_t vel, uint16_t voice_idx, uint8_t channel, uint32_t end_hop)
{
    const uint16_t ev_off = take_offset();
    if (midi < 21 || midi > 108)
        return;
    if (voice_idx >= (uint16_t)VOICE_COUNT)
        voice_idx = 0;
    // 倍音データを読んでいない楽器 (voice_bank.c。メモリが足りなかったとき) はピアノで鳴らす
    if (!voice_harm_ptr(voice_idx))
    {
        voice_idx = piano_note_to_voice[midi - 21];
        if (!voice_harm_ptr(voice_idx))
            return;
    }

    const uint32_t key = NOTE_KEY(channel, voice_idx, midi);
    int slot = -1, free_slot = -1, retrigger = 0;
    // 打ち直し (DS 版で追加。既定): 減衰する音色 (ピアノなど) で同じ音を打ち直したら、新しい打鍵として
    // 別の枠・新しい位相で鳴らし、前の音はダンパーで消す (ペダル中でも。同じ弦をハンマーで打ち直すのに近い)。
    // 元は同じ枠のまま位相を続けて音量だけ 1.0 に戻していたので、打ち直しが「ふくらみ」に聞こえていた
    // (ラ・カンパネラ冒頭のオクターブ連打で目立つ)。持続する音色 (オルガンなど) は元のまま。
    const bool restrike = feat_restrike && !voice_table[voice_idx].sustained;
    for (int i = 0; i < SYNTH_MAX_POLY; i++)
    {
        uint32_t k = note_key[i];
        if (k == key)
        {
            // 前の音はまだノートオフを受け取っていない: そのノートオフは後で来るが、前の音はここで止める (または
            // 新しい音とまとめる) ので、来たときに新しい音を止めないよう 1 回分読み捨てる (off_owed。2026-11-28)
            if (held_unreleased(&notes[i]) && off_owed[channel & 31][midi] < 255)
                off_owed[channel & 31][midi]++;
            if (restrike)
            {
                if (notes[i].st != 3)
                    release_note(&notes[i], ev_off);   // 新しい打鍵と同じ時刻に消す
                continue;
            }
            // 同じ音・同じ音色・同じチャンネルのときだけ再トリガー (元と同じ)
            slot = i;
            retrigger = 1;
            break;
        }
        if (k == 0 && free_slot < 0)
            free_slot = i;
    }
    if (slot < 0)
        slot = free_slot;
    if (slot < 0)
    {
        // 空きがなければ置き換える (2026-11-27 修正):
        //   まだ一度も鳴っていない音 (st 1 = このホップで打鍵したばかり。音量は 0 のまま) は対象にしない。
        //   元は「一番小さい音」を選んでいたので、枠が埋まったホップで新しい音を続けて打つと、
        //   直前に入れた新しい音 (音量 0) ばかりが置き換えられ、そのホップの新しい音が 1 つしか残らなかった
        //   (ブラック MIDI で「鳴らない音」になっていた)。
        //   離鍵した音 (st 3) の一番小さいものを先に、なければ押されている音の一番小さいものを選ぶ。
        int mi = -1;
        int32_t best = 0;
#ifdef STEAL_OLD   // 比較用: 修正前の選び方
        mi = 0;
        for (int i = 1; i < SYNTH_MAX_POLY; i++)
            if (note_env[i] < note_env[mi])
                mi = i;
        (void)best;
#else
        for (int i = 0; i < SYNTH_MAX_POLY; i++)
        {
            if (notes[i].st == 1)
                continue;
            int32_t v = note_env[i] + (notes[i].st == 3 ? 0 : 65536);
            if (mi < 0 || v < best)
            {
                mi = i;
                best = v;
            }
        }
        if (mi < 0)
        {
            // 128 枠すべてがこのホップの新しい音 (1 ホップに 128 音以上): 元どおり一番小さい音
            mi = 0;
            for (int i = 1; i < SYNTH_MAX_POLY; i++)
                if (note_env[i] < note_env[mi])
                    mi = i;
        }
#endif
        slot = mi;
        steal_count++;
        if (notes[mi].st == 1)
            lost_count++;   // まだ一度も鳴っていない音を置き換えた (その音は鳴らずに消える)
        else if (notes[mi].st == 2)
            held_stolen++;  // 押されている (離鍵前の) 音を途中で止めた
    }

    note_t *n = &notes[slot];
    const VoiceMeta *vm = &voice_table[voice_idx];
    n->dphi = pitch_dphi[midi];
    n->bin_q16 = pitch_bin_q16[midi];
    n->decay_q15 = voice_decay_q15[voice_idx];

    n->midi = midi;
    n->channel = channel;
    n->vel = vel;
    n->voice = voice_idx;
    n->sustained = vm->sustained;
    n->cat = vm->category > CAT_DRUM ? CAT_DRUM : vm->category;
    n->is_drum = (vm->category == CAT_DRUM);
    n->harm = voice_harm_ptr(voice_idx);
    n->late = voice_harm_late_ptr(voice_idx);
    n->hs = voice_hs ? voice_hs[voice_idx] : NULL;
    n->nh = vm->nh;
    n->end_hop = end_hop;
    n->st = 1;
    n->off_pending = 0;
    n->pedal_held = 0;
    n->age = 0;             // 打ち直しも、音色の時間変化は最初から
    n->onset_q15 = retrigger ? 32767 : onset_tab[ev_off];
    n->rel_wait = 0;
    n->rel_first = 0;
    // 鍵盤の位置による広がり (ピアノ系だけ): 鍵盤の中央 (64.5) から端 (A0 = 21 / C8 = 108) までで 0 → ±ITD_KEY_US
    n->key_itd_us = (vm->category == 0) ? (int16_t)((129 - 2 * (int)midi) * ITD_KEY_US / 87) : 0;
    if (!retrigger)
    {
        note_env[slot] = 0;
        if (feat_phase_lock)
        {
            // 位相を共通の時計で決める (DS 版で追加。既定):
            //   倍音の位相 = その倍音の周波数 × 時刻 (ホップ番号)。同じ周波数の倍音は、どの音・いつ打った音でも
            //   常に同じ位相になるので打ち消し合わない (オクターブの D#4 の 2 倍音と D#5 の基音など)。
            //   ランダムだと打鍵ごとに |a−b|〜a+b の間で強め合い・打ち消し合いが変わり、
            //   オクターブの連打が 1 回ごとに違う響きになっていた。
            //   paint は使う前に 1 ホップ分進めるので、1 ホップ手前の値を入れておく。
            const uint32_t t = synth_next_hop - 1;
            n->phi = (uint32_t)pitch_cph_q32[midi] * t;
            if (n->hs)
            {
                const uint32_t cph_q16 = (uint32_t)(pitch_cph_q32[midi] >> 16);
                note_hph[slot][0] = 0;
                for (int h = 1; h <= n->nh && h <= VOICE_HARM_MAX; h++)
                    note_hph[slot][h] = (uint32_t)((uint64_t)cph_q16 * n->hs[h]) * t;
            }
        }
        else
        {
            n->phi = prng_next();
            // 非調和性のある音符: 倍音ごとの位相の初期値は h × φ (整数倍音のときと同じ)
            if (n->hs)
            {
                uint32_t a = 0;
                for (int h = 0; h <= n->nh && h <= VOICE_HARM_MAX; h++, a += n->phi)
                    note_hph[slot][h] = a;
            }
        }
    }
    note_key[slot] = key;
}

// 元は st 1 (アタック前) でも即 st 3 にしていたため、1 ホップ (42.7ms) より短い音は
// 一度も鳴らずに消えていた。ここでは 1 ホップだけ鳴らしてから離鍵にする。
// 1 音を離鍵する (st 1 なら 1 ホップ鳴らしてから)
//
// ホップの途中の離鍵 (DS 版で追加): 元は離鍵がホップの頭にそろい、音の長さが最大 31ms ずれていた。
// 鳴り始め (onset_tab) と同じく「MIDI の時刻 + 半ホップ」から減衰が始まるようにする。
// フレーム k はホップ k の終わり (= 頭から 1024) が中心なので、離鍵の時刻 t = 512 + o に対して
//   o < 512 : フレーム k から減衰。最初のフレームの減衰は r^((1024 − t)/1024) = r^((512 − o)/1024)
//   o ≥ 512 : フレーム k は打鍵中のまま、フレーム k+1 から。最初の減衰は r^((1536 − o)/1024)
// (r は 1 ホップの減衰係数)。指数が 0〜1 の間で連続につながるので、離鍵の時刻が滑らかにずれる。
static void release_note(note_t *n, uint16_t o)
{
    n->pedal_held = 0;
    if (n->st == 1)
    {
        n->off_pending = 1;
        n->rel_o = o;
    }
    else if (n->st == 2)
    {
        if (o < HOP / 2)
        {
            n->st = 3;
            n->rel_wait = 0;
            n->rel_first = 1;
            n->rel_f = (uint16_t)((HOP / 2 - o) * (32768 / HOP));
        }
        else
        {
            n->rel_wait = 1;
            n->rel_f = (uint16_t)((HOP + HOP / 2 - o) * (32768 / HOP));
        }
    }
}

// ノートオフ (2026-11-28 変更): 同じチャンネル・同じ音高で押されている音のうち、一番古い 1 つだけを離鍵する。
// 元は該当する音をすべて離鍵していたので、同じ音を重ねて打つ曲 (ユニゾン、ブラック MIDI) では 1 つ目のノートオフが
// 後から打った音まで止めていた (「鳴っているべき音高が鳴っていない」時間の合計が、イベント列からの再現で
// Grains of Sand 1533 秒、1812 年 60 秒 → この規則で 0)。打ち直しで先に止めた音のノートオフは読み捨てる (off_owed)。
void synth_note_off(uint8_t midi, uint8_t channel)
{
    const uint16_t o = take_offset();
    if (midi > 127)
        return;
#ifdef NOTEOFF_OLD   // 比較用: 元の規則 (該当する音をすべて離鍵)
    {
        const uint32_t w = NOTE_KEY(channel, 0, midi);
        const bool pd = channel < SYNTH_CHANNELS && ch_sustain[channel];
        for (int i = 0; i < SYNTH_MAX_POLY; i++)
            if ((note_key[i] & NOTE_KEY_CH_MIDI_MASK) == w && notes[i].st != 3)
            {
                if (pd)
                    notes[i].pedal_held = 1;
                else
                    release_note(&notes[i], o);
            }
        return;
    }
#endif
    uint8_t *owed = &off_owed[channel & 31][midi];
    if (*owed)
    {
        (*owed)--;   // この音はもう止めてある (打ち直しで)
        return;
    }
    const uint32_t want = NOTE_KEY(channel, 0, midi);
    const bool pedal = channel < SYNTH_CHANNELS && ch_sustain[channel];
    int oldest = -1;
    for (int i = 0; i < SYNTH_MAX_POLY; i++)
        if ((note_key[i] & NOTE_KEY_CH_MIDI_MASK) == want && held_unreleased(&notes[i]) &&
            (oldest < 0 || notes[i].age > notes[oldest].age))
            oldest = i;
    if (oldest < 0)
        return;
    // ダンパーペダルが踏まれていれば、ペダルを離すまで打鍵中と同じに鳴らし続ける
    if (pedal)
        notes[oldest].pedal_held = 1;
    else
        release_note(&notes[oldest], o);
}

void synth_all_off(void)
{
    memset(note_key, 0, sizeof(note_key));
    memset(note_env, 0, sizeof(note_env));
    memset(off_owed, 0, sizeof(off_owed));
}

// ---------------------------------------------------------------- チャンネルの状態 (DS 版で追加)
static void agc_reset(void);

void synth_reset_channels(void)
{
    for (int c = 0; c < SYNTH_CHANNELS; c++)
    {
        ch_gain[c] = GAIN_ONE;
        ch_sustain[c] = 0;
        ch_bend[c] = 65536;
        ch_pan_l[c] = ch_pan_r[c] = GAIN_ONE;
        ch_itd_us[c] = 0;
        ch_pan_center[c] = 1;
    }
    mix_gain_l = mix_gain_r = GAIN_ONE;
    kernel_overload = false;   // 曲が変わったら、正確な位置に置く方式をもう一度試す
    agc_reset();               // 曲の頭は自動音量を最大から (最初の大きな音ですぐ下がる)
}

// パンの係数 (バランス型): 中央 (64) で左右とも 1.0 = モノラルのときと同じ音量。
// 片側に寄せると反対側だけが下がり、端 (0 / 127) で反対側が 0。
static void pan_gains(uint8_t pan, int32_t *gl, int32_t *gr)
{
    if (pan > 127)
        pan = 127;
    *gl = pan <= 64 ? GAIN_ONE : (int32_t)((127 - pan) * GAIN_ONE / 63);
    *gr = pan >= 64 ? GAIN_ONE : (int32_t)(pan * GAIN_ONE / 64);
}

void synth_set_pan(uint8_t ch, uint8_t pan)
{
    if (ch >= SYNTH_CHANNELS)
        return;
    if (pan > 127)
        pan = 127;
    pan_gains(pan, &ch_pan_l[ch], &ch_pan_r[ch]);
    ch_itd_us[ch] = (int16_t)((64 - (int)pan) * ITD_PAN_US / 64);   // 0 (左) → +500、127 (右) → −492
    ch_pan_center[ch] = pan == 64;
}

void synth_set_stereo_itd(bool on)
{
    feat_itd = on;
}

bool synth_stereo_itd(void)
{
    return feat_itd;
}

void synth_set_mix_pan(uint8_t pan)
{
    pan_gains(pan, &mix_gain_l, &mix_gain_r);
}

void synth_set_channel_gain(uint8_t ch, int32_t gain_q15)
{
    if (ch < SYNTH_CHANNELS)
        ch_gain[ch] = gain_q15;
}

void synth_set_sustain(uint8_t ch, bool on)
{
    if (ch >= SYNTH_CHANNELS)
        return;
    const uint16_t o = take_offset();
    ch_sustain[ch] = on;
    if (on)
        return;
    // ペダルを離した: ペダルで伸ばしていた音を離鍵する
    for (int i = 0; i < SYNTH_MAX_POLY; i++)
        if (note_key[i] && notes[i].channel == ch && notes[i].pedal_held)
            release_note(&notes[i], o);
}

void synth_set_pitch_bend(uint8_t ch, int32_t cents)
{
    if (ch >= SYNTH_CHANNELS)
        return;
    if (cents < -4800) cents = -4800;
    if (cents > 4800)  cents = 4800;
    // 2^(cents/1200) = 2^(半音/12) × 2^(残りセント/1200)
    int32_t semi = cents >= 0 ? cents / 100 : -((-cents + 99) / 100);
    int32_t rest = cents - semi * 100;   // 0〜99
    ch_bend[ch] = (uint32_t)(((uint64_t)semi_q16[semi + 48] * cent_q16[rest]) >> 16);
}

void synth_channel_off(uint8_t ch, bool immediately)
{
    memset(off_owed[ch & 31], 0, sizeof(off_owed[0]));   // このチャンネルの音はすべて止めるので、読み捨ても要らない
    for (int i = 0; i < SYNTH_MAX_POLY; i++)
    {
        if (!note_key[i] || notes[i].channel != ch)
            continue;
        if (immediately)
        {
            note_key[i] = 0;   // All Sound Off: すぐ消す
            note_env[i] = 0;
        }
        else if (!ch_sustain[ch])
            release_note(&notes[i], 0);   // All Notes Off: 離鍵と同じ (ペダル中は伸ばす)
        else
            notes[i].pedal_held = 1;
    }
}

// ---- 1. 倍音を bin に置く (fft_re / fft_im の 0〜PS_HALF-1 に直接書く) ----
static void paint(uint32_t now_hop, bool kernel)
{
    int32_t *pre = fft_re;
    int32_t *pim = fft_im;
    // ステレオでは Z[k] と Z[N−k] の両方に直接書くので、全体を 0 にする
    memset(pre, 0, FFT_N * sizeof(int32_t));
    memset(pim, 0, FFT_N * sizeof(int32_t));

    int alive = 0, harms = 0;
    for (int i = 0; i < SYNTH_MAX_POLY; i++)
    {
        if (!note_key[i])
            continue;
        note_t *n = &notes[i];
        int32_t env = note_env[i];
        bool first = false;

        // エンベロープ (元のロジックを Q15 にしたもの)
        switch (n->st)
        {
            case 1: // アタック: 元は 1 ホップで env が 1.0 に達する
                env = 32767;
                n->st = n->off_pending ? 3 : 2;
                first = true;
                if (n->off_pending)
                {
                    // 同じホップの中で離鍵された: 次のフレームの減衰を時刻に合わせる (o ≥ 512 のときと同じ式)
                    n->rel_first = 1;
                    n->rel_f = (uint16_t)((HOP + HOP / 2 - n->rel_o) * (32768 / HOP));
                }
                break;
            case 2:
                if (!n->sustained)
                    env = (env * n->decay_q15) >> 15;
                if (n->rel_wait)
                {
                    // ホップの後半で離鍵された: このフレームは打鍵中のまま、次から減衰
                    n->rel_wait = 0;
                    n->rel_first = 1;
                    n->st = 3;
                }
                else if ((int32_t)(now_hop - n->end_hop) >= 0 && !n->is_drum)
                    n->st = 3;   // 打楽器はリングアウト
                break;
            case 3:
            {
                int32_t r = n->sustained ? n->decay_q15 : damper_q15;
                if (n->rel_first)
                {
                    n->rel_first = 0;
                    r = pow_frac_q15(r, n->rel_f);   // ホップの途中の離鍵
                }
                env = (env * r) >> 15;
                break;
            }
        }
        note_env[i] = env;
        if (env < ENV_OFF)
        {
            note_key[i] = 0;
            continue;
        }
        alive++;

        // 振幅 = env × vel × master × カテゴリゲイン (元と同じ式) × チャンネル音量 (DS 版で追加)
        int32_t velm = (int32_t)n->vel * 257;
        int32_t amp0 = (env * velm) >> 15;
        amp0 = (amp0 * MASTER_GAIN) >> 15;
        amp0 = (int32_t)(((int64_t)amp0 * cat_gain_q15[n->cat]) >> 15);
        const uint8_t ch = n->channel < SYNTH_CHANNELS ? n->channel : 0;
        if (ch_gain[ch] != GAIN_ONE)
            amp0 = (int32_t)(((int64_t)amp0 * ch_gain[ch]) >> 15);
        if (first)
            amp0 = (amp0 * n->onset_q15) >> 15;   // ホップの途中で鳴り始める音

        // ピッチベンド (DS 版で追加): 基音の bin 位置と 1 ホップの位相増分に倍率を掛ける
        uint32_t bin_q16 = n->bin_q16, dphi = n->dphi;
        uint64_t cph_q32 = pitch_cph_q32[n->midi];
        if (ch_bend[ch] != 65536)
        {
            bin_q16 = (uint32_t)(((uint64_t)bin_q16 * ch_bend[ch]) >> 16);
            cph_q32 = (cph_q32 * ch_bend[ch]) >> 16;
            dphi = (uint32_t)cph_q32;
        }
        n->phi += dphi;

        // パン (DS 版で追加): チャンネルの左右の係数。中央なら掛け算を省く
        const int32_t gl = ch_pan_l[ch], gr = ch_pan_r[ch];
        const bool centered = (gl == GAIN_ONE && gr == GAIN_ONE);

        // 時間差によるステレオ (DS 版で追加): 倍音の位相のずれの半分 = 倍音の bin 位置 × hk (32 ビットで掛ける)
        int32_t hk = 0;
        if (feat_itd)
        {
            int32_t tau = ch_itd_us[ch] + (ch_pan_center[ch] ? n->key_itd_us : 0);
            hk = (tau * ITD_HALF_PER_US_Q16 + (tau >= 0 ? 32768 : -32768)) / 65536;
        }

        // 時間で変わる音色 (DS 版で追加): 打鍵からの経過時間で、早い時点 (harm) と遅い時点 (late) の
        // スペクトルを混ぜる。s = 0 (T_EARLY まで) → 1 (T_LATE) → 2 (その先、減っていく倍音だけ外挿)
        int32_t s = 0;
        if (n->age > t_early_smp)
        {
            uint32_t d = n->age - t_early_smp;
            s = d >= 2 * t_span_smp ? 2 * 32768 : (int32_t)((d << 15) / t_span_smp);
        }
        n->age += HOP;

        const int16_t *harm = n->harm;
        const int16_t *late = n->late;
        const uint32_t *hs = feat_inharm ? n->hs : NULL;
        if (!feat_late)
            s = 0;
        uint32_t *hph = note_hph[i];
        uint32_t binacc = bin_q16;       // h × 基音 bin (16.16)
        uint32_t angle = n->phi;         // h × phi
        const uint32_t cph_q16 = (uint32_t)(cph_q32 >> 16);   // 1 ホップの位相の進み (周、16.16)
        for (int h = 1; h <= n->nh; h++, binacc += bin_q16, angle += n->phi)
        {
            uint32_t pos;                // 倍音の bin 位置 (16.16)
            uint32_t ang;
            if (hs)
            {
                // 非調和性 (DS 版で追加。ピアノ): 倍音の位置は h × √((1+B h²)/(1+B)) 倍 (hs[h], 16.16)。
                // 整数倍ではないので h × φ は使えず、倍音ごとに位相を進める
                pos = (uint32_t)(((uint64_t)bin_q16 * hs[h]) >> 16);
                hph[h] += (uint32_t)((uint64_t)cph_q16 * hs[h]);
                ang = hph[h];
            }
            else
            {
                pos = binacc;
                ang = angle;
            }
            int bin = (int)((pos + 0x8000) >> 16);
            if (bin >= PS_HALF - 1)
                break;                   // これより上の倍音も範囲外 (ナイキスト bin 1024 は左右に分けられないので置かない)

            int32_t ha = harm[h];
            if (s)
            {
                int32_t lt = late[h];
                int32_t ss = (lt < ha || s <= 32768) ? s : 32768;   // 増える倍音は外挿しない
                ha += ((lt - ha) * ss) >> 15;
                if (ha < 0)
                    ha = 0;
            }
            if (!ha || bin < 1)
                continue;

            int32_t val = (amp0 * ha) >> 15;

            if (kernel)
            {
                // ---- 正確な位置に置く (DS 版で追加) ----
                // 倍音を一番近い bin に置くと、フレーム内では bin の周波数で鳴り、隣のフレームとの重なりで
                // 打ち消し合って最大 −2.3dB の揺れが毎秒 32 回起きていた (中低音の「うなり」の主因)。
                // ここでは Hann 窓をかけた正弦波 (周波数は小数の bin 位置そのまま) のスペクトルを、
                // 近くの 4 本の bin に置く。窓はここでかかっているので、iFFT の後で窓は掛けない。
                //   窓付き正弦波のスペクトル ≈ e^{jπδ(N−1)/N} × (−1)^t × G(δ − t)  (t = −1..2、δ = 小数部)
                //   位相の回転 (krot) を足してから cos/sin を引き、実数の重み G (ktab) を 4 本に掛ける。
                int k0 = (int)(pos >> 16);
                int q = (int)(((pos & 0xFFFF) * KQ + 0x8000) >> 16);
                if (q >= KQ)
                {
                    k0++;
                    q = 0;
                }
                uint32_t a2 = ang + krot[q];
                int32_t aL, bL, aR, bR;
                if (hk && bin < ITD_MAX_BIN)
                {
                    // 左右で位相をずらす (左 +d、右 −d)
                    const uint32_t d = pos * (uint32_t)hk;
                    const int il = (int)((a2 + d) >> (32 - SINTAB_BITS));
                    const int ir = (int)((a2 - d) >> (32 - SINTAB_BITS));
                    aL = (int32_t)(((int64_t)val * sin_tab[(il + SINTAB / 4) & (SINTAB - 1)]) >> 15);
                    bL = (int32_t)(((int64_t)val * sin_tab[il]) >> 15);
                    aR = (int32_t)(((int64_t)val * sin_tab[(ir + SINTAB / 4) & (SINTAB - 1)]) >> 15);
                    bR = (int32_t)(((int64_t)val * sin_tab[ir]) >> 15);
                }
                else
                {
                    int ix = (int)(a2 >> (32 - SINTAB_BITS));
                    aL = aR = (int32_t)(((int64_t)val * sin_tab[(ix + SINTAB / 4) & (SINTAB - 1)]) >> 15);
                    bL = bR = (int32_t)(((int64_t)val * sin_tab[ix]) >> 15);
                }
                if (!centered)
                {
                    aL = (aL * gl) >> 15;
                    bL = (bL * gl) >> 15;
                    aR = (aR * gr) >> 15;
                    bR = (bR * gr) >> 15;
                }
                const int16_t *g4 = ktab[q];
                for (int t = 0; t < 4; t++)
                {
                    int k = k0 - 1 + t;
                    if (k < 1 || k > FFT_N / 2 - 1)
                        continue;
                    int32_t g = g4[t];
                    int32_t A = (aL * g) >> 15, B = (bL * g) >> 15;
                    int32_t C = (aR * g) >> 15, D = (bR * g) >> 15;
                    const int mk = FFT_N - k;
                    pre[k]  += A - D;
                    pim[k]  += B + C;
                    pre[mk] += A + D;
                    pim[mk] += C - B;
                }
                harms++;
                continue;
            }

            if (hk && bin < ITD_MAX_BIN)
            {
                // 時間差つき: 左は位相 +d、右は −d の倍音を Z = L + j·R に置く (式は下と同じ)
                const uint32_t d = pos * (uint32_t)hk;
                const int il = (int)((ang + d) >> (32 - SINTAB_BITS));
                const int ir = (int)((ang - d) >> (32 - SINTAB_BITS));
                int32_t A = (int32_t)(((int64_t)val * sin_tab[(il + SINTAB / 4) & (SINTAB - 1)]) >> 15);
                int32_t B = (int32_t)(((int64_t)val * sin_tab[il]) >> 15);
                int32_t C = (int32_t)(((int64_t)val * sin_tab[(ir + SINTAB / 4) & (SINTAB - 1)]) >> 15);
                int32_t D = (int32_t)(((int64_t)val * sin_tab[ir]) >> 15);
                if (!centered)
                {
                    A = (A * gl) >> 15;
                    B = (B * gl) >> 15;
                    C = (C * gr) >> 15;
                    D = (D * gr) >> 15;
                }
                const int m = FFT_N - bin;
                pre[bin] += A - D;
                pim[bin] += B + C;
                pre[m]   += A + D;
                pim[m]   += C - B;
                harms++;
                continue;
            }

            int idx = (int)(ang >> (32 - SINTAB_BITS));
            int32_t cos_v = sin_tab[(idx + SINTAB / 4) & (SINTAB - 1)];
            int32_t sin_v = sin_tab[idx];

            // ステレオ (DS 版で追加): 左のスペクトル L と右の R を Z = L + j·R にまとめて置く。
            //   倍音 c = a + j·b (a = val·cos, b = val·sin) の寄与は
            //     Z[k]   += gL·c + j·gR·c             = (A − D) + j(B + C)
            //     Z[N−k] += gL·conj(c) + j·gR·conj(c) = (A + D) + j(C − B)
            //   (A = gL·a, B = gL·b, C = gR·a, D = gR·b)。iFFT の結果は 実部 = 左、虚部 = 右。
            //   iFFT の回数は 1 回のまま (元は虚部の出力を捨てていた)。
            int32_t A = (int32_t)(((int64_t)val * cos_v) >> 15);
            int32_t B = (int32_t)(((int64_t)val * sin_v) >> 15);
            int32_t C = A, D = B;
            if (!centered)
            {
                C = (A * gr) >> 15;
                D = (B * gr) >> 15;
                A = (A * gl) >> 15;
                B = (B * gl) >> 15;
            }
            const int m = FFT_N - bin;
            pre[bin] += A - D;
            pim[bin] += B + C;
            pre[m]   += A + D;
            pim[m]   += C - B;
            harms++;
        }
    }
    active_notes = alive;
    active_harms = harms;
}

// ---- 自動音量 (DS 版で追加) ----
// DS の音声出力は 10 ビット (ミキサーの出力を 1/64 に切り捨て)。ピアノ独奏のように小さい曲 (ピーク 4500 程度) は
// 16 ビットの 1/7 しか使わず、量子化の雑音 (ざらざら・ぷつぷつ) が音の -18〜-28dB まで来ていた。
// ホップのピークを先に測り (1 ホップ先読み)、ピークが AGC_TARGET 付近になるよう全体 (ドラム込み) の音量を変える。
//   下げる: すぐ (ホップの頭 AGC_RAMP サンプルでなめらかに)。上げる: ゆっくり (約 1dB/秒)、最大 AGC_MAX 倍
//   高ポリフォニー (128 音) ではピークが 11 万を超える (16 ビットの 3.4 倍) ので、下げる側は 1/8 まで。
//   ホップの頭で音量を下げると、下げ終わる前 (ランプの途中) の大きな音が振り切れるので、
//   出力を AGC_RAMP サンプル遅らせ、前のホップの最後の AGC_RAMP サンプルの間に下げ終える (先読み)。
#define AGC_ONE     4096
#define AGC_MAX     (AGC_ONE * 6)          // +15.6dB
#define AGC_MIN     (AGC_ONE / 8)          // -18dB
#define AGC_TARGET  20000
#define AGC_REL_Q16 65772                  // 1 ホップ (31.3ms) で +0.031dB = 約 1dB/秒
#define AGC_RAMP    256
static int32_t agc_gain = AGC_MAX;
static bool    feat_agc = true;
static int32_t agc_buf[2][HOP];
static int32_t agc_la[2][AGC_RAMP];        // 前のホップの最後の AGC_RAMP サンプル (まだ出していない)

// ---- 11 ビット以上相当の出力 (誤差の繰り越し。DS 版で追加) ----
// DS のミキサーは 16 ビットのサンプルに音量 (127/128) とパンを掛け、最後に 10 ビットに切り捨てる
// (GBATEK "DS Sound": 端数は捨てるだけ)。切り捨てた端数 (量子化誤差) は音と無関係な雑音として全帯域に広がる。
// ここでは 10 ビットのどの段に出すかを自分で決め、切り捨てた端数を次のサンプルに繰り越す (1 次の誤差拡散):
//   u = 欲しい値 + 前の誤差、 c = round(u)、 誤差 = u − c
// 出力の雑音は (前の誤差 − 今の誤差) = 誤差 × (1 − z⁻¹) になり、低い周波数ほど小さく、
// ナイキスト (16kHz) 付近に寄る。1 段の差を交互に出して間の値を作るのと同じ考えを、端数すべてに広げたもの。
// 聞こえやすい 1〜4kHz で 10 ビットより約 6〜14dB 雑音が下がる (5.4kHz で同じ、16kHz で +6dB)。
// 段 c を確実に出すため、ハードの計算 (切り捨て込み) を逆にたどって段の真ん中に当たる 16 ビット値を表にしておく。
//   左 (パン 0)  : sum = ⌊x·254⌋ + ⌊xR·2032/1024⌋ (右チャンネルの 1/128 が漏れる)、 段 = ⌊sum·127 / 2²¹⌋
//   右 (パン 127): sum = ⌊x·2032·127/1024⌋、 段 = ⌊sum·127 / 2²¹⌋
#define QMAX 496                           // 使う段の範囲 ±QMAX (右の +500 付近の段は 16 ビットを超えるので、
                                           //  左の漏れの補正も含めて int16 に収まる範囲。PC で全組み合わせを確認)
static int16_t q_tab[2][2 * QMAX + 1];     // 段 c → その段の真ん中に当たる 16 ビット値
static int32_t ns_err[2];                  // 繰り越す誤差 (段の 1/256 単位)
static bool    feat_ns = true;

static void ns_init(void)
{
    for (int c = -QMAX; c <= QMAX; c++)
    {
        const double sum = (c + 0.5) * 2097152.0 / 127.0;   // 段 c の真ん中の sum
        q_tab[0][c + QMAX] = (int16_t)lround(sum / 254.0);
        q_tab[1][c + QMAX] = (int16_t)lround(sum * 1024.0 / (2032.0 * 127.0));
    }
}

void synth_set_noise_shaping(bool on)
{
    feat_ns = on;
    ns_err[0] = ns_err[1] = 0;
}

bool synth_noise_shaping(void)
{
    return feat_ns;
}

// 音量 g (Q12) を掛けてソフトクリップ (SC 超を 1/8 に) した 16 ビットの値
#define SOFT_CLIP 24000
static inline int32_t gain_clip(int32_t s, int32_t g, uint32_t *clipped)
{
    int32_t v = (int32_t)(((int64_t)s * g) >> 12);
    if ((uint32_t)(v + SOFT_CLIP) > 2u * SOFT_CLIP)
    {
        (*clipped)++;
        v = v > 0 ? SOFT_CLIP + ((v - SOFT_CLIP) >> 3) : -SOFT_CLIP + ((v + SOFT_CLIP) >> 3);
        if (v > 32767)  v = 32767;
        if (v < -32767) v = -32767;
    }
    return v;
}

// 16 ビットの値 v を段に丸め (誤差 e は繰り越す)、段の番号 + QMAX を返す
static inline int32_t ns_quant(int32_t v, int32_t *e)
{
    int32_t u = (v << 2) + *e;             // v / 64 を 1/256 単位で
    int32_t c = (u + 128) >> 8;
    if ((uint32_t)(c + QMAX) > 2u * QMAX)
    {
        c = c > 0 ? QMAX : -QMAX;
        u -= c << 8;
        *e = u > 512 ? 512 : (u < -512 ? -512 : u);   // 範囲の端で誤差がたまり続けないように
    }
    else
        *e = u - (c << 8);
    return c + QMAX;
}

// count サンプルを出す。音量は g0 から始めて 1 サンプルごとに dg/256 ずつ変える (Q12)。ソフトクリップの数を返す
static uint32_t out_span(const int32_t *sl, const int32_t *sr, int16_t *ol, int16_t *orr, int count,
                         int32_t g0, int32_t dg)
{
    uint32_t clipped = 0;
    int32_t gacc = g0 << 8;
    if (feat_ns)
    {
        int32_t el = ns_err[0], er = ns_err[1];
        const int16_t *tl = q_tab[0], *tr = q_tab[1];
        for (int n = 0; n < count; n++, gacc += dg)
        {
            const int32_t g = gacc >> 8;
            const int32_t vl = gain_clip(sl[n], g, &clipped);
            const int32_t vr = gain_clip(sr[n], g, &clipped);
            // 右を先に決める (左には右の 1/128 が漏れるので、その分を引いておく)
            const int32_t xr = tr[ns_quant(vr, &er)];
            orr[n] = (int16_t)xr;
            ol[n] = (int16_t)(tl[ns_quant(vl, &el)] - (xr >> 7));
        }
        ns_err[0] = el;
        ns_err[1] = er;
    }
    else
    {
        for (int n = 0; n < count; n++, gacc += dg)
        {
            const int32_t g = gacc >> 8;
            ol[n] = (int16_t)gain_clip(sl[n], g, &clipped);
            orr[n] = (int16_t)gain_clip(sr[n], g, &clipped);
        }
    }
    return clipped;
}

void synth_set_agc(bool on)
{
    feat_agc = on;
}

bool synth_agc(void)
{
    return feat_agc;
}

static void agc_reset(void)
{
    agc_gain = AGC_MAX;
    memset(agc_la, 0, sizeof(agc_la));   // 前の曲の残りを新しい曲の音量で出さない
    ns_err[0] = ns_err[1] = 0;
}

int32_t synth_agc_gain(void)
{
    return feat_agc ? agc_gain : AGC_ONE;
}

void synth_render(int16_t *out_l, int16_t *out_r, uint32_t hop_index)
{
    u32 t0, t1, t2;

    // 倍音の置き方はホップの途中で変えない (窓掛けの段と合わせる必要がある)。
    // 正確な位置に置く方式は倍音配置が約 3 倍重いので、重すぎるときは自動で一番近い bin に置く方式に落とす
    // (ホップ単位で切り替えても、OLA の後半はどちらも窓のかかった信号なのでつながる)。
    const bool kernel = feat_kernel && !kernel_overload;

    cpuStartTiming(0);
    paint(hop_index, kernel);
    t0 = cpuGetTiming();

    // ---- 2. iFFT ----
    // 元は下半分だけ置いて共役対称に折り返していた。ステレオでは paint が Z[k] と Z[N−k] の
    // 両方に直接書いているので、折り返しは要らない。結果は 実部 = 左、虚部 = 右。
    ifft_fast();
    t1 = cpuGetTiming();

    // ドラム (ARM7 がミックス) の完了を待つ。iFFT の間に終わっていれば待ちはほぼ 0
    const volatile int32_t *mix = mix_source ? mix_source() : NULL;
    u32 tw = cpuGetTiming();

    // ---- 3. Hann 窓 + 50% OLA + ドラム加算 + ソフトクリップ (元と同じ式を左右それぞれに) ----
    int32_t peak = 0;
    uint32_t clipped = 0;
    for (int side = 0; side < 2; side++)
    {
        const int32_t *src = side ? fft_im : fft_re;
        int32_t *buf = agc_buf[side];
        int32_t *tail = ola_tail[side];
        const int32_t mg = side ? mix_gain_r : mix_gain_l;   // ドラムのパン
        for (int n = 0; n < HOP; n++)
        {
            // 正確な位置に置く方式では、窓は倍音を置くときにかかっている
            int32_t wv = kernel ? src[n] : (int32_t)(((int64_t)src[n] * hann[n]) >> 15);
            int32_t v = wv + tail[n];
            if (mix)
                v += (mg == GAIN_ONE) ? mix[n] : (int32_t)(((int64_t)mix[n] * mg) >> 15);
            buf[n] = v;
            int32_t av = v < 0 ? -v : v;
            if (av > peak)
                peak = av;
            if (av > side_peak[side])
                side_peak[side] = av;
        }
        if (kernel)
            memcpy(tail, &src[HOP], HOP * sizeof(int32_t));
        else
            for (int n = 0; n < HOP; n++)
                tail[n] = (int32_t)(((int64_t)src[HOP + n] * hann[HOP + n]) >> 15);
    }

    // 自動音量: このホップの音量を決める
    int32_t g_new = AGC_ONE;
    if (feat_agc)
    {
        int32_t g_t = peak > 0 ? (int32_t)((int64_t)AGC_TARGET * AGC_ONE / peak) : AGC_MAX;
        if (g_t > AGC_MAX) g_t = AGC_MAX;
        if (g_t < AGC_MIN) g_t = AGC_MIN;
        int32_t g_up = (int32_t)(((int64_t)agc_gain * AGC_REL_Q16) >> 16);
        if (g_up == agc_gain)
            g_up++;
        g_new = g_t < agc_gain ? g_t : (g_t < g_up ? g_t : g_up);
    }
    const int32_t g_old = feat_agc ? agc_gain : AGC_ONE;
    agc_gain = g_new;

    // 出力 = 前のホップの最後の AGC_RAMP サンプル (この間に g_old → g_new) + このホップの頭から HOP − AGC_RAMP
    clipped += out_span(agc_la[0], agc_la[1], out_l, out_r, AGC_RAMP, g_old, g_new - g_old);
    clipped += out_span(agc_buf[0], agc_buf[1], out_l + AGC_RAMP, out_r + AGC_RAMP, HOP - AGC_RAMP, g_new, 0);
    for (int side = 0; side < 2; side++)
        memcpy(agc_la[side], &agc_buf[side][HOP - AGC_RAMP], sizeof(agc_la[side]));
    // 音量の確認用: ソフトクリップ前のピーク (左右の大きい方。自動音量の前) と、ソフトクリップにかかったサンプル数
    level_peak = peak;
    if (peak > level_peak_max)
        level_peak_max = peak;
    clip_samples += clipped;
    total_samples += 2 * HOP;
    t2 = cpuEndTiming();

    prof_paint = t0 * 2;
    prof_ifft = (t1 - t0) * 2;
    prof_wait = (tw - t1) * 2;
    prof_post = (t2 - tw) * 2;

    // 自動の切り替え (待ち時間を除いた合成の時間で判断。1 ホップ = HOP_BUDGET サイクル)
    //   正確な位置 → 一番近い bin: 合成が 1 ホップの 70% を超えた
    //   一番近い bin → 正確な位置: 正確な位置に戻したときの見込み (倍音配置 ×3) が 55% 未満
    //   一度落としたら、曲が変わる (synth_reset_channels) までは戻さない。
    //   2 つの方式はフレーム内の倍音の周波数がわずかに違い、切り替えたホップの重なりで位相がずれる。
    //   最初は軽くなったら戻していたが、1 曲目の最初の和音 (キャッシュが冷えていて重い) で
    //   ホップごとに行ったり来たりして、約 0.7 秒のノイズになっていた。
    const uint32_t work = prof_paint + prof_ifft + prof_post;
    if (kernel && work > HOP_BUDGET / 10 * 7)
        kernel_overload = true;

    synth_next_hop = hop_index + 1;
}

void synth_set_mix_source(synth_mix_source_fn fn)
{
    mix_source = fn;
}

int synth_active_notes(void)
{
    return active_notes;
}

void synth_key_channels(uint16_t key_ch[128])
{
    memset(key_ch, 0, sizeof(uint16_t) * 128);
    for (int i = 0; i < SYNTH_MAX_POLY; i++)
    {
        if (!note_key[i] || notes[i].st == 3)
            continue;
        key_ch[notes[i].midi & 0x7F] |= (uint16_t)(1u << (notes[i].channel & 15));
    }
}

void synth_set_features(bool late, bool inharm)
{
    // 非調和性を切り替えると、倍音ごとの位相と整数倍音の位相がつながらないので、鳴っている音は一瞬乱れる
    feat_late = late;
    feat_inharm = inharm;
}

void synth_get_features(bool *late, bool *inharm)
{
    *late = feat_late;
    *inharm = feat_inharm;
}

void synth_set_exact_placement(bool on)
{
    feat_kernel = on;
}

bool synth_exact_placement(void)
{
    return feat_kernel;
}

void synth_set_phase_lock(bool on)
{
    feat_phase_lock = on;
}

bool synth_phase_lock(void)
{
    return feat_phase_lock;
}

void synth_set_restrike(bool on)
{
    feat_restrike = on;
}

bool synth_restrike(void)
{
    return feat_restrike;
}

bool synth_exact_placement_degraded(void)
{
    return feat_kernel && kernel_overload;
}

int synth_active_harmonics(void)
{
    return active_harms;
}

void synth_get_levels(int32_t *peak, int32_t *peak_max, uint32_t *clip_permille)
{
    *peak = level_peak;
    *peak_max = level_peak_max;
    *clip_permille = total_samples ? (uint32_t)((uint64_t)clip_samples * 1000 / total_samples) : 0;
}

void synth_get_side_peaks(int32_t *left, int32_t *right)
{
    *left = side_peak[0];
    *right = side_peak[1];
}

void synth_reset_levels(void)
{
    side_peak[0] = side_peak[1] = 0;
    level_peak_max = 0;
    clip_samples = total_samples = 0;
}

void synth_last_profile(uint32_t *paint_cyc, uint32_t *ifft_cyc, uint32_t *wait_cyc, uint32_t *post_cyc)
{
    *paint_cyc = prof_paint;
    *ifft_cyc = prof_ifft;
    *wait_cyc = prof_wait;
    *post_cyc = prof_post;
}
