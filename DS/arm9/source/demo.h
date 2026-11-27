// demo - テスト用フレーズ (C - Am - F - G のアルペジオ + ベース) の自動演奏
#pragma once
#include <stdint.h>

void demo_tick(uint32_t hop);     // 合成の直前に呼ぶ
void demo_reset(void);
// DEMO で使う楽器 (GM プログラム) に印を付ける (voice_bank_load 用)
void demo_voice_mask(uint8_t used[128]);
void demo_next_program(int dir);  // アルペジオの音色を +1 / -1
void demo_more_pad(void);         // 和音の重ね数を +4 (0〜28 で一周)
int  demo_pad_layers(void);
uint8_t demo_program(void);       // GM プログラム番号 (0 始まり)
const char *demo_program_name(void);
