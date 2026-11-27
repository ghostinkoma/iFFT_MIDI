// stream - iFFT 合成結果を DS のサウンドチャンネルへ流し続ける仕組み
//
// ・メインRAMに 4 ホップ分 (4096 サンプル) のリングバッファを左右 2 つ置き、
//   2 本のサウンドチャンネル (パン 0 / 127) でループ再生させる。2 本は ARM7 が同時に鳴らし始める。
// ・ARM9 のタイマー3 を「ちょうど 1 ホップ (1024 サンプル) ごと」に割り込ませ、
//   今どのホップが再生中かを数える。サウンドチャンネルと同じバスクロックから
//   整数比で作っているので、長時間鳴らしても再生位置とずれない。
// ・stream_update() を頻繁に呼ぶと、再生位置より 2 ホップ先までを埋める。
//   (再生中の 1 つ前のスロットは常に空けておく = 安全マージン)
#pragma once
#include <nds.h>

// 出力のサンプルレート。DS のミキサーは 33.51MHz / 2 / 512 = 32728.5Hz で動くので、サウンドチャンネルの
// タイマーを同じ 512 にするとミキサーと 1:1 になり、DS 側での (補間なしの) レート変換がなくなる。
// (2026-11-27 まで 24000Hz = タイマー 698、実際は 24007Hz だった)
#define STREAM_SND_TIMER 512    // サウンドタイマー値 (16.76MHz 単位)
#define STREAM_RATE      32728  // 名目のサンプルレート (実際は 32728.5Hz。差は 0.0015%)
#define STREAM_HOP      1024    // 1 ホップのサンプル数 (= FFT_N / 2)
#define STREAM_RING     4       // リングバッファのホップ数

// 1 ホップ分を作るコールバック: 左右それぞれの out[STREAM_HOP] に 16bit PCM を書く
typedef void (*stream_render_fn)(int16_t *out_l, int16_t *out_r, u32 hop_index);

void stream_start(stream_render_fn fn);
void stream_update(void);
void stream_stop(void);

// 重い処理 (曲の読み込みなど) で stream_update() を呼べない間の無音化。
//   begin: リングバッファを無音で埋める (再生は止めない。無音がループするだけ)
//   end  : 再生位置の次から合成を再開する
// この間はアンダーランを数えない。
void stream_mute_begin(void);
void stream_mute_end(void);

typedef struct
{
    u32 hops_played;    // 再生し終えたホップ数
    u32 underruns;      // 間に合わなかった回数 (0 であるべき)
    u32 last_cycles;    // 直近 1 ホップの合成にかかった ARM9 サイクル数
    u32 max_cycles;     // 最大値
    u32 hop_cycles;     // 1 ホップの長さ (ARM9 サイクル換算)
} stream_stats_t;

void stream_get_stats(stream_stats_t *st);

// 今スピーカーから出ている位置 (再生開始からのサンプル数、ホップ番号 × 1024 + ホップ内の位置)
uint32_t stream_play_position(void);

// 録音 (調査用): これから合成する左右の音を seconds 秒分ためて、WAV (16bit ステレオ 32728Hz) で保存する
bool stream_capture_start(u32 seconds);
bool stream_capture_done(void);
bool stream_capture_save(const char *path);
void stream_reset_max(void);
