// midi - SMF (標準 MIDI ファイル) を SD から少しずつ読みながら再生するための読み込み部
//
// 2026-11-27 まで: 曲を丸ごと RAM に読み、全トラックを時刻順の 1 本の表 (1 イベント 8 バイト) と
// ノーツ表示用の音符の一覧 (1 音 12 バイト) にしていた。ブラック MIDI (Grains of Sand: 20 万音) は
// 約 6MB 要り、DS の RAM (4MB) に入らなかった。
//
// いま (逐次読み。元の RP2040 版の「少しずつ読みながら再生」と同じ考え方):
//   ・曲を選んだとき: ファイルを 1 回流し読みして、テンポの変化・曲の長さ・使う楽器・数だけを集める (midi_open)
//   ・再生中: トラックごとの小さな読み口 (合わせて 64KB) で SD から読み、全トラックを時刻順に混ぜたイベントを
//     リングバッファ (「ビン」。最大 65536 イベント = 512KB) に入れる (midi_fill)。
//     読み手 (再生・ドラムの先読み・ノーツ表示) はそれぞれ通し番号 (カーソル) で読み、
//     再生が通り過ぎた所は空けて (midi_release)、次のイベントを読み足す。
//   必要なメモリは曲の長さによらずほぼ一定。
//
// 時刻: tick → サンプル位置 (出力レート 32728Hz) を、テンポの変化の表から計算する。
//   経過 = Σ(Δtick × テンポ[us]) / tpb、サンプル = 経過 × STREAM_RATE / 1e6 (以前の一括変換と同じ整数の計算)
// 並び順: tick 順、同じ tick はトラック順・トラック内の出現順 (以前と同じ)。
//
// 残すイベント: Note On / Note Off / Program Change (ここまでは元と同じ)
//             + Control Change / Pitch Bend (DS 版で追加。音量・ペダル・ベンド用)
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct
{
    uint32_t sample;   // 曲頭からのサンプル位置 (32728Hz)
    uint8_t  status;   // 0x8n / 0x9n / 0xBn / 0xCn / 0xEn
    uint8_t  d1;
    uint8_t  d2;
    uint8_t  pad;
} midi_event_t;

// シークした時点で押されている音 (ノーツ表示の続きを描くため)
typedef struct
{
    uint32_t start;    // サンプル位置
    uint8_t  note;
    uint8_t  ch;
    uint8_t  pad[2];
} midi_held_t;

// 曲を選んだときの流し読みで集める情報
typedef struct
{
    uint32_t length_samples;   // 最後のイベントの位置
    uint32_t events;           // 残すイベントの数 (テンポを除く)
    uint32_t note_ons;
    uint32_t cc_volume;        // CC7 / CC11 の数
    uint32_t cc_sustain;       // CC64 の数
    uint32_t bends;            // ピッチベンドの数
    uint32_t tempo_changes;
    uint32_t file_size;
    uint16_t tracks;
    uint16_t tpb;              // 4 分音符あたりの tick 数
    uint8_t  programs[128];    // 1 = ドラム以外のチャンネルでこのプログラムが使われる
} midi_info_t;

// 開く (流し読みで info を埋め、曲の頭から読める状態にする)。失敗で false (理由は midi_error())
bool midi_open(const char *path, midi_info_t *info);
void midi_close(void);
const char *midi_error(void);

// ---- 逐次読み ----
bool midi_rewind(void);                     // 曲の頭に戻す。リングは空になり、通し番号は 0 から
bool midi_read_direct(midi_event_t *e);     // リングを通さず次のイベントを取る (シークで飛び先まで進めるとき)
void midi_unread(const midi_event_t *e);    // 1 つだけ戻す (次にリングへ入る)
void midi_fill(uint32_t until_sample);      // sample < until_sample のイベントがすべてリングに入るまで読む (リングが満杯なら途中まで)
uint32_t midi_head(void);                   // 次にリングへ入るイベントの通し番号
uint32_t midi_tail(void);                   // リングに残っている一番古い通し番号
const midi_event_t *midi_at(uint32_t idx);  // 通し番号 idx のイベント (まだ / もうなければ NULL)
void midi_release(uint32_t idx);            // idx より前は読み終わった (上書きしてよい)
bool midi_done(void);                       // 最後まで読んだ
uint32_t midi_ready_sample(void);           // sample がこれ未満のイベントはすべてリングに入っている (最後まで読んだら UINT32_MAX)
uint32_t midi_ring_capacity(void);
