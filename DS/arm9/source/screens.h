// screens - 上下画面の初期化と切り替え
//
// 上画面 (メインエンジン, MODE 5):
//   BG3 = 16bit ビットマップ 256x256 (VRAM A)。ノーツの絵。縦方向に巻き取り (wrap) ありで
//         ハードウェアスクロールさせる。毎フレーム描くのは新しく入ってくる数ラインだけ。
//   BG2 = 16bit ビットマップ (VRAM B)。判定線と鍵盤。BG3 より手前。透明部分は BG3 が見える。
// 下画面 (サブエンジン, VRAM C 128KB):
//   BG3 = 16bit ビットマップ (曲情報)。VRAM C の 32KB 目から 96KB
//   BG0 = 文字コンソール (デバッグ表示)。VRAM C の先頭 32KB (マップ 2KB + 文字 8KB)
//   通常は BG3 だけ、デバッグ表示にすると BG0 だけを表示する。
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define SCREEN_W 256
#define SCREEN_H 192
#define ROLL_H   256   // ノーツの絵のビットマップの高さ (巻き取りの周期)

void screens_init(void);

uint16_t *screens_roll_bitmap(void);      // 上画面 BG3 (ノーツの絵)
void      screens_roll_scroll(int y);     // BG3 の縦スクロール量 (画面の 0 行目 = ビットマップの y 行目)
uint16_t *screens_keys_bitmap(void);      // 上画面 BG2 (鍵盤・判定線)

uint16_t *screens_bottom_bitmap(void);
void      screens_set_debug(bool on);
bool      screens_debug(void);
