// ifft_fast - ifft_q15 の DS 向け高速版
//
// 計算結果は元の ifft_q15 とビット単位で同じ (同じ丸め・同じ演算順)。
// 速くしているのは「どこで・どう計算するか」だけ:
//   - 作業配列・cos/sin 表・ビット反転表・コードをすべて ITCM (32KB, 1 サイクルでアクセス) に置く
//   - 同じ cos/sin 値を使うバタフライをまとめて回し、表の読み込みを減らす
//   - 回転因子が (32767, 0) と (0, -32767) のバタフライは掛け算を使わない等価式で計算
//   - 入出力の符号反転 (共役) をビット反転の並べ替えに混ぜる
//
// 注意: ITCM は DMA から読めない。結果をサウンド DMA に渡すときはメインRAMへコピーすること。
#pragma once
#include <stdint.h>
#include "ifft_q15.h" // FFT_N, FFT_LOG2

// 入出力バッファ (ITCM 上)。ここにスペクトルを書いて ifft_fast() を呼ぶと、時間波形に置き換わる。
extern int32_t fft_re[FFT_N];
extern int32_t fft_im[FFT_N];

void ifft_fast_init(void);
void ifft_fast(void);
