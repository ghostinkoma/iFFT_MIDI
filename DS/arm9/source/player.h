// player - MIDI 曲の一覧と再生 (元リポジトリ iFFT_MIDI.ino の再生部分の DS 版)
//
// ・曲の置き場所: SD カードのルート直下と /midi/ (fat:/ または sd:/)。ROM の nitro:/midi/ も探すが、配布用 ROM には曲を入れない
// ・曲順: SongList.txt に載った曲が先 (載った順)、残りはファイル名順 (元と同じ)
// ・発音の規則は元と同じ:
//     ch10 (内部 9) はドラム → drum_note_on() で ARM7 の ADPCM ミキサーへ (Note Off は使わない)
//     それ以外は voice_idx_from_note(音高, そのチャンネルのプログラム) で音色を選んで発音
//     Note Off (または velocity 0 の Note On) で離鍵。鳴りっぱなし防止に最長 30 秒
// ・DS 版で追加: CC7 (音量) / CC11 (エクスプレッション) / CC64 (ダンパーペダル) / ピッチベンド
//     (RPN 0 のベンド幅も) / CC120・CC123 (全音消し) / CC121 (リセット) / CC10 (パン)。
//     ドラムは音量 (ベロシティに掛ける) とパン (ドラム全体) を反映
// ・イベントはホップ単位 (42.7ms) で発音させる。合成の直前に player_tick() を呼ぶ。
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "midi.h"

#define PLAYER_MAX_SONGS 128

// 曲の情報。SongList.txt (nitro:/ と SD のルート) があれば、その書式で曲名・作者・編曲者を付ける
typedef struct
{
    char *path;              // 読み込みに使うパス
    char  file[128];         // ファイル名 (UTF-8)
    char  title[128];        // 曲名 (UTF-8。"\n" で改行)。なければ拡張子なしのファイル名
    char  author[96];        // 作曲者。なければ "Unknown"
    char  arranger[96];      // 編曲者 (has_arranger のときだけ表示)
    char  ascii_name[40];    // 下画面 (ASCII のみ) 用の名前
    bool  has_title, has_arranger;
    int   list_order;        // SongList.txt に載った順 (載っていなければ大きな値)
} player_song_t;

void player_init(void);                 // ファイルシステム初期化、曲の検索、SongList.txt の読み込み
int  player_song_count(void);
const char *player_song_name(int i);    // 下画面用 (ASCII の名前)
const player_song_t *player_song(int i);
const char *player_storage_info(void);  // どこから曲を見つけたか

// 曲を読み込む。次に合成されるホップが曲頭になる。失敗で false (理由は player_error())
// 読み込み中は合成できないので、呼ぶ側で stream_mute_begin/end で挟むこと。
bool player_load(int index);
void player_stop(void);
// 読み込んである曲を pos_ms の位置から再生する (止まっていても再生を始める)。曲がなければ false
bool player_seek(uint32_t pos_ms);
uint32_t player_length_ms(void);        // 読み込んである曲の長さ (なければ 0)
const char *player_error(void);

void player_tick(uint32_t hop);         // stream のコールバック内で、合成の直前に呼ぶ
bool player_is_playing(void);
bool player_is_finished(uint32_t hop);  // 最後のイベント + 余韻 2 秒を過ぎた

typedef struct
{
    int      index;
    uint32_t pos_ms;
    uint32_t len_ms;
    uint32_t events;
    uint32_t note_ons;
    uint32_t cc_volume, cc_sustain, bends;   // 曲に含まれる CC7/11・CC64・ピッチベンドの数
    uint32_t drum_ons;      // ここまでに鳴らしたドラムの数
    uint16_t tracks;
    uint32_t load_ms;       // 読み込みにかかった時間
} player_status_t;

void player_get_status(uint32_t hop, player_status_t *st);

// 曲は SD から少しずつ読む (midi.c)。メインループから毎フレーム呼んで、2 秒先まで読み足す
void player_pump(void);

// ノーツ表示用
//   player_song_position: 今聞こえている曲内の位置 (サンプル)。再生前は負、止まっていれば false
//   player_song_serial  : 曲を読んだ・シークしたら変わる番号 (表示を最初から描き直す合図)
//   player_view_start   : 表示が読み始めるリングの通し番号と、その時点で押されている音 (シークしたとき)
//   イベントそのものは midi_at() でリングから読む
bool player_song_position(int32_t *pos);
uint32_t player_song_serial(void);
uint32_t player_view_start(const midi_held_t **held, int *n);
