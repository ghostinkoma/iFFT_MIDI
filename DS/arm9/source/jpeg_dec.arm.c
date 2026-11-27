// jpeg_dec.arm.c - 説明は jpeg_dec.h を参照
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jpeg_dec.h"

#define FAST_BITS 10
#define INBUF     4096

typedef struct
{
    uint16_t fast[1 << FAST_BITS];   // 先頭 9 ビット → 記号の番号 (0xFFFF = 9 ビットより長い符号)
    uint16_t code[256];
    uint8_t  size[257];
    uint8_t  values[256];
    uint32_t maxcode[18];
    int      delta[17];
    int      present;
} huff_t;

typedef struct
{
    int id, h, v, tq, td, ta;
    int pred;           // DC の予測値
    uint8_t *buf;       // 1 MCU 分 (縮めた後)
    int bw;             // buf の幅
    int xs, ys;         // MCU 内の位置 → この成分の位置のシフト量 (hmax / h が 2 のべき乗のとき。-1 = 割り算)
} comp_t;

// MCU 内の位置 (縮めた画素) → この成分のバッファの位置 (色差の間引きに合わせる)
static inline int sub_x(const comp_t *c, int px, int hmax)
{
    return c->xs >= 0 ? px >> c->xs : px * c->h / hmax;
}

static inline int sub_y(const comp_t *c, int py, int vmax)
{
    return c->ys >= 0 ? py >> c->ys : py * c->v / vmax;
}

static int shift_of(int big, int small)
{
    if (big % small)
        return -1;
    int q = big / small, s = 0;
    while ((1 << s) < q)
        s++;
    return (1 << s) == q ? s : -1;
}

typedef struct
{
    const jpeg_io_t *io;
    uint8_t  in[INBUF];
    int      in_pos, in_len, eof;

    uint32_t code_buffer;
    int      code_bits;
    int      marker;    // エントロピー符号の途中で見つけたマーカー (0 = なし)
    int      nomore;

    uint16_t q[4][64];  // 量子化表 (ジグザグ順)
    huff_t   hdc[4], hac[4];
    comp_t   comp[3];
    int      ncomp, width, height, restart;
    char    *err;
    int      errlen;
} dec_t;

static const uint8_t dezigzag[64 + 15] = {
    0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
   12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
   35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
   58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
   // 壊れたデータで 63 を超えたときの逃げ場
   63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63
};

static int fail(dec_t *d, const char *msg)
{
    if (d->err && d->errlen > 0)
        snprintf(d->err, (size_t)d->errlen, "%s", msg);
    return -1;
}

// ---------------------------------------------------------------- バイト単位の読み込み
#if defined(__GNUC__)
#define NOINLINE __attribute__((noinline))
#else
#define NOINLINE __declspec(noinline)
#endif

static NOINLINE int refill(dec_t *d)
{
    if (d->eof)
        return 0;
    d->in_len = d->io->read(d->io->ctx, d->in, INBUF);
    d->in_pos = 0;
    if (d->in_len <= 0)
    {
        d->in_len = 0;
        d->eof = 1;
        return 0;
    }
    return d->in[d->in_pos++];
}

static inline int get8(dec_t *d)
{
    if (d->in_pos < d->in_len)
        return d->in[d->in_pos++];
    return refill(d);
}

static int get16(dec_t *d)
{
    int a = get8(d);
    return (a << 8) | get8(d);
}

static void skip(dec_t *d, int n)
{
    while (n-- > 0)
        get8(d);
}

// ---------------------------------------------------------------- ハフマン
static int build_huff(huff_t *h, const uint8_t counts[16])
{
    int k = 0;
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < counts[i]; j++)
        {
            if (k >= 256)
                return -1;
            h->size[k++] = (uint8_t)(i + 1);
        }
    h->size[k] = 0;

    int code = 0;
    k = 0;
    for (int j = 1; j <= 16; j++)
    {
        h->delta[j] = k - code;
        if (h->size[k] == j)
        {
            while (h->size[k] == j)
                h->code[k++] = (uint16_t)code++;
            if (code - 1 >= (1 << j))
                return -1;
        }
        h->maxcode[j] = (uint32_t)code << (16 - j);
        code <<= 1;
    }
    h->maxcode[17] = 0xFFFFFFFFu;

    for (int i = 0; i < (1 << FAST_BITS); i++)
        h->fast[i] = 0xFFFF;
    for (int i = 0; i < k; i++)
    {
        int s = h->size[i];
        if (s <= FAST_BITS)
        {
            int c = h->code[i] << (FAST_BITS - s);
            int m = 1 << (FAST_BITS - s);
            for (int j = 0; j < m; j++)
                h->fast[c + j] = (uint16_t)i;
        }
    }
    h->present = 1;
    return 0;
}

// エントロピー符号のビットを 25 ビット以上ためる。マーカーに当たったら、その先は 0 を詰める
static void grow(dec_t *d)
{
    uint32_t buf = d->code_buffer;
    int bits = d->code_bits;
    while (bits <= 24)
    {
        unsigned b;
        // 速い道: バッファにある 0xFF 以外のバイトはそのまま入れる
        if (!d->nomore && d->in_pos < d->in_len && d->in[d->in_pos] != 0xFF)
        {
            buf |= (uint32_t)d->in[d->in_pos++] << (24 - bits);
            bits += 8;
            continue;
        }
        b = d->nomore ? 0 : (unsigned)get8(d);
        if (b == 0xFF)
        {
            int c = get8(d);
            while (c == 0xFF)
                c = get8(d);
            if (c != 0)
            {
                d->marker = c;
                d->nomore = 1;
                b = 0;
            }
        }
        buf |= b << (24 - bits);
        bits += 8;
    }
    d->code_buffer = buf;
    d->code_bits = bits;
}

static int huff_decode(dec_t *d, const huff_t *h)
{
    if (d->code_bits < 16)
        grow(d);
    int c = (int)(d->code_buffer >> (32 - FAST_BITS));
    int k = h->fast[c];
    if (k != 0xFFFF)
    {
        int s = h->size[k];
        d->code_buffer <<= s;
        d->code_bits -= s;
        return h->values[k];
    }
    uint32_t temp = d->code_buffer >> 16;
    for (k = FAST_BITS + 1; k < 17; k++)
        if (temp < h->maxcode[k])
            break;
    if (k == 17)
    {
        d->code_bits = 0;
        return -1;
    }
    int idx = (int)(d->code_buffer >> (32 - k)) + h->delta[k];
    if (idx < 0 || idx > 255)
        return -1;
    d->code_bits -= k;
    d->code_buffer <<= k;
    return h->values[idx];
}

static int receive_extend(dec_t *d, int n)
{
    if (n == 0)
        return 0;
    if (d->code_bits < n)
        grow(d);
    unsigned k = d->code_buffer >> (32 - n);
    d->code_buffer <<= n;
    d->code_bits -= n;
    if (k < (1u << (n - 1)))
        return (int)k - (1 << n) + 1;
    return (int)k;
}

// 1 ブロックを読む。戻り値 = 最後に値を入れたジグザグ位置 (0〜63)、壊れていれば -1
static int decode_block(dec_t *d, int coef[64], const huff_t *hdc, const huff_t *hac, int *pred, const uint16_t *q)
{
    memset(coef, 0, 64 * sizeof(int));
    int t = huff_decode(d, hdc);
    if (t < 0 || t > 15)
        return -1;
    *pred += receive_extend(d, t);
    coef[0] = *pred * q[0];
    int k = 1, last = 0;
    while (k < 64)
    {
        int rs = huff_decode(d, hac);
        if (rs < 0)
            return -1;
        int r = rs >> 4, s = rs & 15;
        if (s == 0)
        {
            if (r != 15)
                break;   // EOB
            k += 16;
            continue;
        }
        k += r;
        if (k > 63)
            return -1;
        coef[dezigzag[k]] = receive_extend(d, s) * q[k];
        last = k;
        k++;
    }
    return last;
}

// ---------------------------------------------------------------- IDCT (stb_image と同じ整数の計算)
#define F2F(x) ((int)(((x) * 4096 + 0.5)))
#define FSH(x) ((x) * 4096)
#define IDCT_1D(s0, s1, s2, s3, s4, s5, s6, s7)                         \
    int t0, t1, t2, t3, p1, p2, p3, p4, p5, x0, x1, x2, x3;              \
    p2 = s2; p3 = s6;                                                    \
    p1 = (p2 + p3) * F2F(0.5411961f);                                    \
    t2 = p1 + p3 * F2F(-1.847759065f);                                   \
    t3 = p1 + p2 * F2F(0.765366865f);                                    \
    p2 = s0; p3 = s4;                                                    \
    t0 = FSH(p2 + p3); t1 = FSH(p2 - p3);                                \
    x0 = t0 + t3; x3 = t0 - t3; x1 = t1 + t2; x2 = t1 - t2;              \
    t0 = s7; t1 = s5; t2 = s3; t3 = s1;                                  \
    p3 = t0 + t2; p4 = t1 + t3; p1 = t0 + t3; p2 = t1 + t2;              \
    p5 = (p3 + p4) * F2F(1.175875602f);                                  \
    t0 = t0 * F2F(0.298631336f); t1 = t1 * F2F(2.053119869f);            \
    t2 = t2 * F2F(3.072711026f); t3 = t3 * F2F(1.501321110f);            \
    p1 = p5 + p1 * F2F(-0.899976223f); p2 = p5 + p2 * F2F(-2.562915447f); \
    p3 = p3 * F2F(-1.961570560f); p4 = p4 * F2F(-0.390180644f);          \
    t3 += p1 + p4; t2 += p2 + p3; t1 += p2 + p4; t0 += p1 + p3;

static inline uint8_t clamp8(int x)
{
    return (uint8_t)(x < 0 ? 0 : (x > 255 ? 255 : x));
}

static void idct_block(uint8_t out[64], const int d0[64])
{
    int val[64];
    for (int i = 0; i < 8; i++)
    {
        const int *d = d0 + i;
        int *v = val + i;
        if (d[8] == 0 && d[16] == 0 && d[24] == 0 && d[32] == 0 && d[40] == 0 && d[48] == 0 && d[56] == 0)
        {
            int dc = d[0] * 4;
            v[0] = v[8] = v[16] = v[24] = v[32] = v[40] = v[48] = v[56] = dc;
        }
        else
        {
            IDCT_1D(d[0], d[8], d[16], d[24], d[32], d[40], d[48], d[56])
            x0 += 512; x1 += 512; x2 += 512; x3 += 512;
            v[0]  = (x0 + t3) >> 10;
            v[56] = (x0 - t3) >> 10;
            v[8]  = (x1 + t2) >> 10;
            v[48] = (x1 - t2) >> 10;
            v[16] = (x2 + t1) >> 10;
            v[40] = (x2 - t1) >> 10;
            v[24] = (x3 + t0) >> 10;
            v[32] = (x3 - t0) >> 10;
        }
    }
    for (int i = 0; i < 8; i++)
    {
        const int *v = val + i * 8;
        uint8_t *o = out + i * 8;
        IDCT_1D(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7])
        x0 += 65536 + (128 << 17);
        x1 += 65536 + (128 << 17);
        x2 += 65536 + (128 << 17);
        x3 += 65536 + (128 << 17);
        o[0] = clamp8((x0 + t3) >> 17);
        o[7] = clamp8((x0 - t3) >> 17);
        o[1] = clamp8((x1 + t2) >> 17);
        o[6] = clamp8((x1 - t2) >> 17);
        o[2] = clamp8((x2 + t1) >> 17);
        o[5] = clamp8((x2 - t1) >> 17);
        o[3] = clamp8((x3 + t0) >> 17);
        o[4] = clamp8((x3 - t0) >> 17);
    }
}

// ---- 縮小つきの逆変換 (1/2・1/4) ----
// 画素 f(x) = Σ_u (C(u)/2)·F(u)·cos((2x+1)uπ/16) (縦横それぞれ) なので、r 画素ずつの平均は
// 重み W[m][u] = (C(u)/2) × (cos((2(mr+i)+1)uπ/16) の i = 0..r-1 の平均) を使った和で「正確に」求まる。
// 8×8 の IDCT をしてから平均するのと同じ結果で、0 でない係数の範囲 (K×K) だけ回せばよいので速い。
// 重みは Q11。1 段目 (縦) の結果を Q4 に落としてから 2 段目 (横) に掛け、最後に 15 ビット戻す。
static int16_t wred[2][4][8];      // [0] = 1/2 (4 画素)、[1] = 1/4 (2 画素)
static uint8_t zz_bound[64];       // ジグザグ位置 k までに出てくる係数の、行・列の最大 + 1
static int     tables_ready;

static void init_tables(void)
{
    if (tables_ready)
        return;
    const double pi = 3.14159265358979323846;
    for (int t = 0; t < 2; t++)
    {
        const int r = t ? 4 : 2, n = 8 / r;
        for (int m = 0; m < n; m++)
            for (int u = 0; u < 8; u++)
            {
                double avg = 0;
                for (int i = 0; i < r; i++)
                    avg += cos((2 * (m * r + i) + 1) * u * pi / 16);
                avg /= r;
                double c = (u ? 1.0 : 1.0 / 1.41421356237309505) / 2;
                double w = c * avg * 2048.0;
                wred[t][m][u] = (int16_t)(w >= 0 ? w + 0.5 : w - 0.5);
            }
    }
    int b = 0;
    for (int k = 0; k < 64; k++)
    {
        int n = dezigzag[k], rc = (n >> 3) > (n & 7) ? (n >> 3) : (n & 7);
        if (rc + 1 > b)
            b = rc + 1;
        zz_bound[k] = (uint8_t)b;
    }
    tables_ready = 1;
}

// 係数のブロック (last = 最後の係数のジグザグ位置) を 8/reduce 角の画素にして dst (幅 stride) に書く
static void block_to_pixels(const int coef[64], int last, int reduce, uint8_t *dst, int stride)
{
    if (reduce == 8)
    {
        // DC 成分 = ブロックの平均 × 8
        int c = coef[0];
        dst[0] = clamp8((c >= 0 ? (c + 4) >> 3 : -((-c + 4) >> 3)) + 128);
        return;
    }
    if (reduce == 1)
    {
        uint8_t px[64];
        idct_block(px, coef);
        for (int y = 0; y < 8; y++)
            memcpy(dst + y * stride, px + y * 8, 8);
        return;
    }
    const int16_t (*w)[8] = wred[reduce == 4];
    const int n = 8 / reduce, K = zz_bound[last];
    int t[4][8];   // t[m][u] = 縦方向を縮めた値 (Q4)
    for (int u = 0; u < K; u++)
        for (int m = 0; m < n; m++)
        {
            int s = 0;
            for (int v = 0; v < K; v++)
                s += w[m][v] * coef[v * 8 + u];
            t[m][u] = (s + 64) >> 7;
        }
    for (int m = 0; m < n; m++)
        for (int x = 0; x < n; x++)
        {
            int s = 0;
            for (int u = 0; u < K; u++)
                s += w[x][u] * t[m][u];
            dst[m * stride + x] = clamp8(((s + (1 << 14)) >> 15) + 128);
        }
}

// ---------------------------------------------------------------- マーカー
static int next_marker(dec_t *d)
{
    int c;
    do
    {
        c = get8(d);
        if (d->eof)
            return -1;
    } while (c != 0xFF);
    while (c == 0xFF)
        c = get8(d);
    return d->eof ? -1 : c;
}

static int read_dqt(dec_t *d)
{
    int len = get16(d) - 2;
    while (len > 0)
    {
        int pq_tq = get8(d), pq = pq_tq >> 4, tq = pq_tq & 15;
        if (tq > 3)
            return fail(d, "bad DQT");
        for (int i = 0; i < 64; i++)
            d->q[tq][i] = (uint16_t)(pq ? get16(d) : get8(d));
        len -= 1 + (pq ? 128 : 64);
    }
    return 0;
}

static int read_dht(dec_t *d)
{
    int len = get16(d) - 2;
    while (len > 0)
    {
        int tc_th = get8(d), tc = tc_th >> 4, th = tc_th & 15;
        if (tc > 1 || th > 3)
            return fail(d, "bad DHT");
        uint8_t counts[16];
        int total = 0;
        for (int i = 0; i < 16; i++)
            total += counts[i] = (uint8_t)get8(d);
        huff_t *h = tc ? &d->hac[th] : &d->hdc[th];
        if (total > 256 || build_huff(h, counts) != 0)
            return fail(d, "bad Huffman table");
        for (int i = 0; i < total; i++)
            h->values[i] = (uint8_t)get8(d);
        len -= 17 + total;
    }
    return 0;
}

static int read_sof(dec_t *d)
{
    get16(d);
    if (get8(d) != 8)
        return fail(d, "not 8-bit JPEG");
    d->height = get16(d);
    d->width = get16(d);
    d->ncomp = get8(d);
    if (d->width <= 0 || d->height <= 0 || d->width > 16384 || d->height > 16384)
        return fail(d, "bad image size");
    if (d->ncomp != 1 && d->ncomp != 3)
        return fail(d, "unsupported colors (CMYK?)");
    for (int i = 0; i < d->ncomp; i++)
    {
        comp_t *c = &d->comp[i];
        c->id = get8(d);
        int hv = get8(d);
        c->h = hv >> 4;
        c->v = hv & 15;
        c->tq = get8(d) & 3;
        if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4)
            return fail(d, "bad sampling");
    }
    if (d->ncomp == 1)
        d->comp[0].h = d->comp[0].v = 1;   // 1 成分のときは常に 8×8 ごと
    return 0;
}

// ---------------------------------------------------------------- 本体
struct jpeg_dec
{
    dec_t    d;
    uint16_t *out;
    int      ow, oh, ox, oy, dw, dh, reduce, rw, rh;
    uint16_t *map, *col0, *coln, *row0, *rown;
    int      hmax, vmax, bs, mw, mh, mcux, mcuy;
    int      mx, my, mcu_count;
};

void jpeg_end(jpeg_dec_t *j)
{
    if (!j)
        return;
    for (int i = 0; i < 3; i++)
        free(j->d.comp[i].buf);
    free(j->map);
    free(j);
}

jpeg_dec_t *jpeg_begin(const jpeg_io_t *io, uint16_t *out, int ow, int oh, jpeg_info_t *info, char *err, int errlen)
{
    jpeg_dec_t *j = calloc(1, sizeof(jpeg_dec_t));
    if (!j)
    {
        if (err && errlen > 0)
            snprintf(err, (size_t)errlen, "no memory");
        return NULL;
    }
    dec_t *d = &j->d;
    d->io = io;
    d->err = err;
    d->errlen = errlen;
    j->out = out;
    j->ow = ow;
    j->oh = oh;
    init_tables();

    if (get8(d) != 0xFF || get8(d) != 0xD8)
    {
        fail(d, "not a JPEG file");
        goto bad;
    }

    // ---- SOS までの見出しを読む ----
    int have_sof = 0;
    for (;;)
    {
        int m = next_marker(d);
        if (m < 0)
        {
            fail(d, "unexpected end of file");
            goto bad;
        }
        if (m == 0xDB) { if (read_dqt(d)) goto bad; }
        else if (m == 0xC4) { if (read_dht(d)) goto bad; }
        else if (m == 0xC0 || m == 0xC1) { if (read_sof(d)) goto bad; have_sof = 1; }
        else if (m == 0xC2 || m == 0xC6 || m == 0xCA || m == 0xCE) { fail(d, "progressive JPEG not supported"); goto bad; }
        else if ((m >= 0xC3 && m <= 0xCF) && m != 0xC4 && m != 0xC8 && m != 0xCC) { fail(d, "unsupported JPEG type"); goto bad; }
        else if (m == 0xDD) { get16(d); d->restart = get16(d); }
        else if (m == 0xDA) break;
        else if (m == 0xD9) { fail(d, "no image data"); goto bad; }
        else if (m >= 0xD0 && m <= 0xD8) { /* 長さなし */ }
        else skip(d, get16(d) - 2);
    }
    if (!have_sof)
    {
        fail(d, "no SOF");
        goto bad;
    }

    // ---- スキャンの見出し ----
    get16(d);
    int ns = get8(d);
    if (ns != d->ncomp)
    {
        fail(d, "multi-scan JPEG not supported");
        goto bad;
    }
    for (int i = 0; i < ns; i++)
    {
        int id = get8(d), t = get8(d);
        int k;
        for (k = 0; k < d->ncomp; k++)
            if (d->comp[k].id == id)
                break;
        if (k == d->ncomp)
        {
            fail(d, "bad component in SOS");
            goto bad;
        }
        d->comp[k].td = (t >> 4) & 3;
        d->comp[k].ta = t & 3;
        if (!d->hdc[d->comp[k].td].present || !d->hac[d->comp[k].ta].present)
        {
            fail(d, "missing Huffman table");
            goto bad;
        }
    }
    skip(d, 3);   // Ss, Se, Ah/Al (ベースラインでは決まった値)

    // ---- 出力の大きさと縮め方 ----
    const int w = d->width, h = d->height;
    if ((int64_t)w * oh >= (int64_t)h * ow)
    {
        j->dw = ow;
        j->dh = (int)((int64_t)h * ow / w);
    }
    else
    {
        j->dh = oh;
        j->dw = (int)((int64_t)w * oh / h);
    }
    if (j->dw < 1) j->dw = 1;
    if (j->dh < 1) j->dh = 1;
    j->reduce = 1;
    while (j->reduce < 8 && w / (j->reduce * 2) >= j->dw && h / (j->reduce * 2) >= j->dh)
        j->reduce *= 2;
    j->rw = (w + j->reduce - 1) / j->reduce;
    j->rh = (h + j->reduce - 1) / j->reduce;
    if (info)
    {
        info->width = w;
        info->height = h;
        info->reduce = j->reduce;
    }

    // 縮めた画像の列 (行) → 出力の最初の列 (行) と個数 (最近傍)
    j->map = calloc((size_t)(j->rw + j->rh) * 2, sizeof(uint16_t));
    if (!j->map)
    {
        fail(d, "no memory");
        goto bad;
    }
    j->col0 = j->map;
    j->coln = j->map + j->rw;
    j->row0 = j->map + 2 * j->rw;
    j->rown = j->map + 2 * j->rw + j->rh;
    for (int x = 0; x < j->dw; x++)
    {
        int sx = (int)(((int64_t)(2 * x + 1) * j->rw) / (2 * j->dw));
        if (sx >= j->rw) sx = j->rw - 1;
        if (j->coln[sx]++ == 0) j->col0[sx] = (uint16_t)x;
    }
    for (int y = 0; y < j->dh; y++)
    {
        int sy = (int)(((int64_t)(2 * y + 1) * j->rh) / (2 * j->dh));
        if (sy >= j->rh) sy = j->rh - 1;
        if (j->rown[sy]++ == 0) j->row0[sy] = (uint16_t)y;
    }
    j->ox = (ow - j->dw) / 2;
    j->oy = (oh - j->dh) / 2;
    for (int i = 0; i < ow * oh; i++)
        out[i] = 0x8000;   // 余白は黒

    j->hmax = j->vmax = 1;
    for (int i = 0; i < d->ncomp; i++)
    {
        if (d->comp[i].h > j->hmax) j->hmax = d->comp[i].h;
        if (d->comp[i].v > j->vmax) j->vmax = d->comp[i].v;
    }
    j->bs = 8 / j->reduce;            // 縮めた 1 ブロックの辺
    j->mw = j->hmax * j->bs;          // 縮めた 1 MCU の大きさ
    j->mh = j->vmax * j->bs;
    for (int i = 0; i < d->ncomp; i++)
    {
        comp_t *c = &d->comp[i];
        c->bw = c->h * j->bs;
        c->xs = shift_of(j->hmax, c->h);
        c->ys = shift_of(j->vmax, c->v);
        c->buf = malloc((size_t)(c->h * j->bs) * (size_t)(c->v * j->bs));
        if (!c->buf)
        {
            fail(d, "no memory");
            goto bad;
        }
        c->pred = 0;
    }
    j->mcux = (w + 8 * j->hmax - 1) / (8 * j->hmax);
    j->mcuy = (h + 8 * j->vmax - 1) / (8 * j->vmax);
    return j;

bad:
    jpeg_end(j);
    return NULL;
}

int jpeg_step(jpeg_dec_t *j, int max_blocks)
{
    dec_t *d = &j->d;
    const int bs = j->bs, hmax = j->hmax, vmax = j->vmax;
    int coef[64];
    int blocks = 0;
    while (j->my < j->mcuy)
    {
        if (blocks >= max_blocks)
            return 0;
        if (d->restart && j->mcu_count > 0 && j->mcu_count % d->restart == 0)
        {
            // リスタート: ビットを捨てて RSTn を探し、DC の予測を戻す
            if (!(d->marker >= 0xD0 && d->marker <= 0xD7))
            {
                int m;
                do
                    m = next_marker(d);
                while (m >= 0 && !(m >= 0xD0 && m <= 0xD7));
            }
            d->marker = 0;
            d->nomore = 0;
            d->code_bits = 0;
            d->code_buffer = 0;
            for (int i = 0; i < d->ncomp; i++)
                d->comp[i].pred = 0;
        }
        for (int i = 0; i < d->ncomp; i++)
        {
            comp_t *c = &d->comp[i];
            for (int by = 0; by < c->v; by++)
                for (int bx = 0; bx < c->h; bx++)
                {
                    int last = decode_block(d, coef, &d->hdc[c->td], &d->hac[c->ta], &c->pred, d->q[c->tq]);
                    if (last < 0)
                    {
                        fail(d, "corrupt image data");
                        return -1;
                    }
                    block_to_pixels(coef, last, j->reduce, c->buf + by * bs * c->bw + bx * bs, c->bw);
                    blocks++;
                }
        }
        // この MCU の画素を出力へ
        const int mx = j->mx, my = j->my;
        for (int py = 0; py < j->mh; py++)
        {
            const int ry = my * j->mh + py;
            if (ry >= j->rh)
                break;
            if (!j->rown[ry])
                continue;
            for (int px = 0; px < j->mw; px++)
            {
                const int rx = mx * j->mw + px;
                if (rx >= j->rw)
                    break;
                if (!j->coln[rx])
                    continue;
                const comp_t *c0 = &d->comp[0];
                int Y = c0->buf[sub_y(c0, py, vmax) * c0->bw + sub_x(c0, px, hmax)];
                int r, g, b;
                if (d->ncomp == 3)
                {
                    const comp_t *c1 = &d->comp[1], *c2 = &d->comp[2];
                    int cb = c1->buf[sub_y(c1, py, vmax) * c1->bw + sub_x(c1, px, hmax)] - 128;
                    int cr = c2->buf[sub_y(c2, py, vmax) * c2->bw + sub_x(c2, px, hmax)] - 128;
                    r = Y + ((359 * cr + 128) >> 8);
                    g = Y - ((88 * cb + 183 * cr + 128) >> 8);
                    b = Y + ((454 * cb + 128) >> 8);
                }
                else
                    r = g = b = Y;
                const uint16_t pix = (uint16_t)(0x8000 | (clamp8(r) >> 3) | ((clamp8(g) >> 3) << 5) | ((clamp8(b) >> 3) << 10));
                for (int yy = 0; yy < j->rown[ry]; yy++)
                {
                    uint16_t *o = j->out + (j->oy + j->row0[ry] + yy) * j->ow + j->ox + j->col0[rx];
                    for (int xx = 0; xx < j->coln[rx]; xx++)
                        o[xx] = pix;
                }
            }
        }
        j->mcu_count++;
        if (++j->mx >= j->mcux)
        {
            j->mx = 0;
            j->my++;
        }
    }
    return 1;
}

int jpeg_decode_fit(const jpeg_io_t *io, uint16_t *out, int ow, int oh, jpeg_info_t *info, char *err, int errlen)
{
    jpeg_dec_t *j = jpeg_begin(io, out, ow, oh, info, err, errlen);
    if (!j)
        return -1;
    int rc;
    while ((rc = jpeg_step(j, 1 << 30)) == 0)
        ;
    jpeg_end(j);
    return rc == 1 ? 0 : -1;
}
