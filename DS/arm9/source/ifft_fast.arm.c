// ifft_fast.arm.c - ifft_q15 の高速版 (結果はビット単位で同じ)。説明は ifft_fast.h を参照。
// 元アルゴリズム: ghostinkoma/iFFT_MIDI ifft_q15.cpp (MIT License)
#include <nds.h>
#include <math.h>

#include "ifft_fast.h"

// ---- ITCM に置くデータ ----
ITCM_BSS int32_t fft_re[FFT_N] __attribute__((aligned(32)));
ITCM_BSS int32_t fft_im[FFT_N] __attribute__((aligned(32)));

static ITCM_BSS int16_t  tw_cos[FFT_N / 2];
static ITCM_BSS int16_t  tw_nsin[FFT_N / 2]; // = +sin を Q15 化したもの (元の tw_sin の符号反転)
static ITCM_BSS uint16_t brev[FFT_N];

void ifft_fast_init(void)
{
    // 元の fft_q15_init と同じ式で作る (丸め結果を一致させるため)
    for (int k = 0; k < FFT_N / 2; k++)
    {
        double a = 2.0 * M_PI * (double)k / (double)FFT_N;
        int16_t c = (int16_t)lround(cos(a) * 32767.0);
        int16_t s = (int16_t)lround(-sin(a) * 32767.0); // 元の tw_sin
        tw_cos[k]  = c;
        tw_nsin[k] = (int16_t)-s;
    }
    for (int i = 0; i < FFT_N; i++)
    {
        unsigned r = 0, x = i;
        for (int b = 0; b < FFT_LOG2; b++)
        {
            r = (r << 1) | (x & 1);
            x >>= 1;
        }
        brev[i] = (uint16_t)r;
    }
}

// (32767 * x) >> 15 を掛け算なしで求める。
// 32767x = 32768x - x なので floor(x - x/32768) = x + floor(-x/32768) = x + ((-x) >> 15)
static inline int32_t mul32767(int32_t x)
{
    return x + ((-x) >> 15);
}

// 64bit 積の和を >>15 して 32bit に切り詰める (元コードと同じ)
static inline int32_t q15_sum(int32_t a, int32_t b, int32_t c, int32_t d)
{
    return (int32_t)(((int64_t)a * b + (int64_t)c * d) >> 15);
}

ITCM_CODE void ifft_fast(void)
{
    int32_t *restrict re = fft_re;
    int32_t *restrict im = fft_im;

    // 1. ビット反転の並べ替え + 入力の共役 (im の符号反転) を同時に行う
    for (int i = 0; i < FFT_N; i++)
    {
        int j = brev[i];
        if (j > i)
        {
            int32_t t = re[i]; re[i] = re[j]; re[j] = t;
            int32_t u = im[i]; im[i] = -im[j]; im[j] = -u;
        }
        else if (j == i)
        {
            im[i] = -im[i];
        }
    }

    // 2. バタフライ演算 (len = 2, 4, ..., N)
    for (int len = 2; len <= FFT_N; len <<= 1)
    {
        const int half = len >> 1;
        const int step = FFT_N >> (31 - __builtin_clz(len)); // = FFT_N / len (割り算を避ける)

        // j = 0 : 回転因子 (32767, 0)
        //   tr = (32767*xr - 0*xi) >> 15,  ti = (32767*xi + 0*xr) >> 15
        for (int a = 0; a < FFT_N; a += len)
        {
            int b = a + half;
            int32_t tr = mul32767(re[b]);
            int32_t ti = mul32767(im[b]);
            int32_t ar = re[a], ai = im[a];
            re[b] = ar - tr; im[b] = ai - ti;
            re[a] = ar + tr; im[a] = ai + ti;
        }

        for (int j = 1; j < half; j++)
        {
            const int k = j * step;
            if (k == FFT_N / 4)
            {
                // 回転因子 (0, -32767)
                //   tr = (0*xr - (-32767)*xi) >> 15 = (32767*xi) >> 15
                //   ti = (0*xi + (-32767)*xr) >> 15 = floor(-xr + xr/32768) = -xr + (xr >> 15)
                for (int a = j; a < FFT_N; a += len)
                {
                    int b = a + half;
                    int32_t xr = re[b], xi = im[b];
                    int32_t tr = mul32767(xi);
                    int32_t ti = -xr + (xr >> 15);
                    int32_t ar = re[a], ai = im[a];
                    re[b] = ar - tr; im[b] = ai - ti;
                    re[a] = ar + tr; im[a] = ai + ti;
                }
                continue;
            }

            // 一般の回転因子: 同じ (wr, wi) を使うバタフライをまとめて処理
            const int32_t wr  = tw_cos[k];
            const int32_t nwi = tw_nsin[k];  // = -wi
            const int32_t wi  = -nwi;
            // (ポインタで回す版も試したが、レジスタが足りず添字版より 2% 遅かった)
            for (int a = j; a < FFT_N; a += len)
            {
                int b = a + half;
                int32_t xr = re[b], xi = im[b];
                int32_t tr = q15_sum(wr, xr, nwi, xi); // wr*xr - wi*xi
                int32_t ti = q15_sum(wr, xi, wi, xr);  // wr*xi + wi*xr
                int32_t ar = re[a], ai = im[a];
                re[b] = ar - tr; im[b] = ai - ti;
                re[a] = ar + tr; im[a] = ai + ti;
            }
        }
    }

    // 3. 出力の共役
    for (int i = 0; i < FFT_N; i++)
        im[i] = -im[i];
}
