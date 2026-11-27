// text - 東雲フォント (16 ドット) による UTF-8 文字列の描画 (元 text_render.cpp の DS 版)
//
// ・フォントは元リポジトリ同梱の u8g2 形式 (font/font_shnmk16_jp.c, font/font_shnm8x16_jp.c)。
//   u8g2 ライブラリは使わず、フォントの読み方 (グリフ検索とランレングス展開) だけを自前で実装した。
// ・ASCII / Latin-1 / 半角カナは 8x16、それ以外 (かな・漢字・記号) は 16x16。
//   どちらにもない文字は '?'。幅は等幅 (半角 8、全角 16)。
// ・描画先は 16bit ビットマップ (DS の BG ビットマップモード。1 ライン 256 ピクセル)。
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define TEXT_LINE_H 16

typedef struct
{
    uint16_t *fb;     // 左上ピクセルのアドレス
    int       pitch;  // 1 ラインのピクセル数
    int       w, h;   // 描画してよい範囲
} text_surface_t;

// 1 行描画。(x, y_top) は文字の左上。戻り値 = 描画後の x
int  text_draw(const text_surface_t *s, int x, int y_top, const char *utf8, uint16_t color);

// 描画せず幅 (px) を返す
int  text_width(const char *utf8);

// max_w に収まる分だけ描画。全部入れば true
bool text_draw_clip(const text_surface_t *s, int x, int y_top, const char *utf8, int max_w,
                    uint16_t color);

// max_w で折り返し、最大 max_lines 行まで描画。"\n" (バックスラッシュ + n) と改行文字で改行。
// 戻り値 = 使った行数。draw=false なら行数を数えるだけ
int  text_draw_wrap(const text_surface_t *s, int x, int y_top, const char *utf8, int max_w,
                    int max_lines, uint16_t color, bool draw);
