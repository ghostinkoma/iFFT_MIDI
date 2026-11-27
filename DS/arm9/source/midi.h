// midi - SMF (標準 MIDI ファイル) の読み込みと再生位置の管理
//
// 元リポジトリの midi_player.cpp は RP2040 の少ない RAM に合わせて「少しずつ読みながら
// 再生」する作りだった。DS は RAM が 4MB あるので、曲を丸ごと読んで
//   全トラックのイベントを 1 本の時刻順リストにし、時刻をサンプル単位 (24kHz) に換算
// してから再生する。テンポ変更はロード時に反映済みなので、再生中の計算はほぼない。
//
// 残すイベント: Note On / Note Off / Program Change (ここまでは元と同じ)
//             + Control Change / Pitch Bend (DS 版で追加。音量・ペダル・ベンド用)
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct
{
    uint32_t sample;   // 曲頭からのサンプル位置 (24kHz)
    uint8_t  status;   // 0x8n / 0x9n / 0xBn / 0xCn / 0xEn
    uint8_t  d1;
    uint8_t  d2;
    uint8_t  pad;
} midi_event_t;

// ノーツ表示用: Note On と Note Off を組にした音符 (開始順に並ぶ)
typedef struct
{
    uint32_t start;    // サンプル位置
    uint32_t end;
    uint8_t  note;
    uint8_t  ch;
    uint8_t  vel;
    uint8_t  pad;
} midi_note_t;

typedef struct
{
    midi_event_t *ev;
    midi_note_t  *notes;            // ドラム (10ch) も含む。表示側で除く
    uint32_t      note_count;
    uint32_t      max_note_len;     // 一番長い音符の長さ (サンプル)
    uint32_t      count;
    uint32_t      length_samples;   // 最後のイベントの位置
    uint16_t      tracks;
    uint16_t      tpb;              // 4 分音符あたりの tick 数
    uint32_t      tempo_changes;
    uint32_t      note_ons;
    uint32_t      cc_volume;        // CC7 / CC11 の数
    uint32_t      cc_sustain;       // CC64 の数
    uint32_t      bends;            // ピッチベンドの数
    uint32_t      file_size;
} midi_song_t;

// 読み込み。成功で true。失敗理由は midi_error() で取れる
bool midi_load(midi_song_t *song, const char *path);
void midi_free(midi_song_t *song);
const char *midi_error(void);
