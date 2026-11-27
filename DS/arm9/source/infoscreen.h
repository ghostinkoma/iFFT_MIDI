// infoscreen - 下画面の曲情報 (曲名・作曲・編曲・ファイル名・進行バー・時間・状態 1 行)
// (元 song_list.cpp の show_on_oled / start_song の曲情報表示の DS 版)
//
// DS 版で追加:
//   ・表示は英語 (曲名・作曲者などは SongList.txt のまま。日本語も出る)
//   ・カバー画像の画面: 曲と同じ名前の JPEG があれば (cover.c)、再生中は画像を全面に出し、
//     上の暗い帯に曲名、下の暗い帯にシークバー・時間・状態を重ねる。画像をタップすると曲情報の画面と切り替わる
//   ・シークバーのタッチ判定 (infoscreen_hit)
#pragma once
#include <stdbool.h>
#include <stdint.h>

void infoscreen_init(void);
void infoscreen_show_song(int index, int total);   // 曲が変わったときに全体を描き直す
void infoscreen_show_demo(const char *program_name, int program_no);
void infoscreen_update_progress(uint32_t pos_ms, uint32_t len_ms, bool playing);
// 最下行の簡単な状態表示 (デバッグ表示を切っているときの最小限の情報)
void infoscreen_update_status(const char *text);

// カバー画像 (256×192、NULL = なし)。設定するとカバー画像の画面になる。次の infoscreen_show_song から反映
void infoscreen_set_cover(const uint16_t *pixels);
// カバー画像の画面 ⇔ 曲情報の画面 (画像がなければ何もしない。切り替えたら true)
bool infoscreen_toggle_view(void);

// タッチした場所: シークバー (permille = バーの左端から 0〜1000) / それより上 (画像や曲名) / それ以外
enum { INFO_HIT_NONE, INFO_HIT_SEEK, INFO_HIT_PICTURE };
int infoscreen_hit(int x, int y, uint32_t *permille);
