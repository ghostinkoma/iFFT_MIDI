// drum_shared.h - ARM9 と ARM7 で共有するドラム関連の定義
//
// 仕組み:
//   ARM9 が 1 ホップ分のドラムのノートオンを共有領域 (メインRAM) に書き、FIFO で「ミックスして」と送る。
//   ARM7 は (起動時に ARM9 が展開しておいた) PCM を 22050Hz → 出力レートに線形補間しながら全ボイスを足し、
//   結果 (1024 サンプル) を共有領域に書いて「終わった」と返す。
//   ARM9 はその間に倍音配置と iFFT を進め、窓掛けの段で結果を足す (元と同じくソフトクリップの前)。
//
// ARM9 は共有領域をキャッシュを通さない別名アドレス (memUncached) で読み書きする。
// ARM7 にはキャッシュがないので、そのまま読み書きしてよい。
#pragma once
#include <stdint.h>

// ---- 元リポジトリ voices/drum_data.h と同じ形式 ----
#define DRUM_SAMPLE_RATE 22050

typedef struct
{
    uint32_t offset;          // DRUM_ADPCM_DATA 内のバイト位置
    uint32_t length;          // 展開後のサンプル数 (= ニブル数)
    int16_t  init_predictor;
    uint8_t  init_step_index;
    uint8_t  used;            // 0 = この MIDI ノートには音がない
} DrumSample;

// ---- 元 config.h の設定 ----
#define DRUM_VOICES             48     // 同時発音数
#define DRUM_POLYPHONY_PER_NOTE 3      // 同じノートの重ね数の上限 (元の DRUM_DURINF)
#define DRUM_HOP                1024   // 1 ホップのサンプル数
#define DRUM_OUT_RATE           32728   // 出力のサンプルレート (arm9 の STREAM_RATE と同じ値にすること)
#define DRUM_LATENCY_OFFSET     (DRUM_HOP / 2)   // Hann 窓の中心に合わせる遅れ (元と同じ)
#define DRUM_MIX_GAIN_Q15       6881   // CFG_GAIN_DRUM 0.21 × 32768 (元と同じ値)

#define DRUM_MAX_EVENTS 64             // 1 ホップで受け付けるノートオン数

// ---- 共有領域 (ARM9 のメインRAM 上、32 バイト境界) ----
typedef struct
{
    // 初期化時に ARM9 が書く
    //   ADPCM は起動時に ARM9 が 16bit PCM に展開済み (ARM7 では展開が重すぎるため)。
    //   各ドラム音は毎回同じ初期値から展開されるので、先に展開しても値は元と完全に同じ。
    const int16_t    *pcm;              // 全ドラム音の PCM を連結したもの
    const uint32_t   *pcm_off;          // MIDI ノート → pcm 内の開始位置 (128 個)
    const DrumSample *map;              // length / used を使う

    // ミックス要求ごとに ARM9 が書く
    uint32_t hop;
    uint32_t n_events;
    uint32_t reset;                    // 1 なら全ボイスを止めてからミックス
    uint8_t  ev_note[DRUM_MAX_EVENTS];
    uint8_t  ev_vel[DRUM_MAX_EVENTS];
    uint16_t ev_off[DRUM_MAX_EVENTS];   // ホップの頭からの位置 (サンプル)。この分だけ遅らせて鳴らす (DS 版で追加)

    // 音声ストリームの開始用 (ARM9 が書き、DRUM_CMD_STREAM_START で ARM7 が 2 チャンネル同時に鳴らし始める)
    const int16_t *stream_l, *stream_r;   // 左右のリングバッファ
    uint32_t stream_bytes;                // それぞれの大きさ
    uint16_t stream_timer;                // サウンドタイマー値 (16.76MHz 単位。32728Hz なら 512)

    // ARM7 が書く
    uint32_t active_voices;            // ミックス後に鳴っているボイス数
    uint32_t arm7_cycles;              // 直近のミックスにかかった ARM7 サイクル
    uint32_t arm7_cycles_max;
    uint32_t voices_max;               // 同時に鳴ったボイス数の最大
    int32_t  out[DRUM_HOP] __attribute__((aligned(32)));
} __attribute__((aligned(32))) drum_shared_t;

// ---- FIFO (FIFO_USER_01 の value32) ----
//   上位 4 ビットがコマンド、下位 28 ビットが引数
#define DRUM_FIFO_CH        FIFO_USER_01
#define DRUM_CMD_INIT       0x10000000u   // 引数: 共有領域のアドレス (0x02xxxxxx)
#define DRUM_CMD_MIX        0x20000000u   // 引数: ホップ番号の下位 28 ビット
#define DRUM_CMD_STREAM_START 0x30000000u // 左右のストリームを同時に鳴らし始める (引数なし)
#define DRUM_CMD_STREAM_STOP  0x40000000u
#define DRUM_CMD_MASK       0xF0000000u
#define DRUM_ARG_MASK       0x0FFFFFFFu
#define DRUM_REPLY_INIT_OK  0x0D7D7D7Du
#define DRUM_REPLY_STREAM   0x05757575u

// ストリームに使うハードウェアのサウンドチャンネル (左・右)
#define STREAM_CH_L 0
#define STREAM_CH_R 1
