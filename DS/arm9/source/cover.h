// cover - 曲と同じ名前の JPEG (カバー画像) を読み、下画面の大きさ (256×192) にして持っておく (DS 版で追加)
//
// 例: fat:/Bond.mid → fat:/Bond.jpg (なければ .jpeg)。大文字小文字は区別しない (FAT)。
// 展開は重い (1280×720 で DS の約 0.9 秒分) ので、曲の頭でまとめてはやらない:
//   cover_begin: 曲の読み込み時 (無音の間) にファイルを開いて見出しだけ読む
//   cover_step : メインループから毎フレーム呼び、少しずつ (約 4ms 分) 展開する。できあがったフレームだけ true
// 画素 (96KB) は次の曲を読む前に cover_free() で捨てる。
#pragma once
#include <stdbool.h>
#include <stdint.h>

bool cover_begin(const char *midi_path);   // 画像が見つかって展開を始めたら true
bool cover_step(void);                     // 展開を進める。いま完成したら true (その後は false)
void cover_free(void);                     // 途中でもやめて捨てる
const uint16_t *cover_pixels(void);        // 完成した 256×192 の RGB555 (まだ / なければ NULL)
const char *cover_status(void);            // デバッグ表示用 ("none" / "1280x720/4 2.9s" / エラー)
