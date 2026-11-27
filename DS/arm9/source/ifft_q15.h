// ifft_q15 - 元リポジトリ (ghostinkoma/iFFT_MIDI, MIT License) の RP2040 版を
// そのまま C に移したもの。DS 向けの最適化前の「素の移植」性能を測るために使う。
#pragma once
#include <stdint.h>

#define FFT_N    2048
#define FFT_LOG2 11

void fft_q15_init(void);
void ifft_q15(int32_t *re, int32_t *im);
