// text.c - 説明は text.h を参照
//
// u8g2 フォント形式 (bdfconv が出力するもの) の読み方:
//   先頭 23 バイトがヘッダ。各グリフは
//     [文字コード (256 未満は 1 バイト、以上は 2 バイト BE)] [次のグリフまでのバイト数] [ビット列]
//   ビット列 (LSB から詰めて読む):
//     幅, 高さ, x オフセット, y オフセット, 送り幅 (それぞれヘッダで決まるビット数。オフセットは符号付き)
//     以降は「背景の連続数 a, 前景の連続数 b」の組と、同じ組を繰り返すかの 1 ビットの並び (ランレングス)
//   256 以上の文字は、ヘッダが指す位置の「ブロック表 (オフセット, ブロック最後の文字コード)」から探す。
#include <stddef.h>
#include <string.h>

#include "text.h"

extern const uint8_t u8g2_font_shnmk16_jp[];   // 16x16 全角 (かな・漢字・記号, JIS X 0208)
extern const uint8_t u8g2_font_shnm8x16_jp[];  // 8x16 ASCII + Latin-1 + 半角カナ

#define FONT_HEADER_SIZE 23
#define TEXT_ASCENT      14   // 文字の上端からベースラインまで (元の既定値と同じ)

typedef struct
{
    const uint8_t *font;
    uint8_t bits_0, bits_1, bits_w, bits_h, bits_x, bits_y, bits_d;
    uint16_t pos_A, pos_a, pos_unicode;
} font_t;

static font_t font_kanji, font_latin;
static bool fonts_ready;

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static void font_open(font_t *f, const uint8_t *data)
{
    f->font = data;
    f->bits_0 = data[2];
    f->bits_1 = data[3];
    f->bits_w = data[4];
    f->bits_h = data[5];
    f->bits_x = data[6];
    f->bits_y = data[7];
    f->bits_d = data[8];
    f->pos_A = be16(data + 17);
    f->pos_a = be16(data + 19);
    f->pos_unicode = be16(data + 21);
}

static void fonts_init(void)
{
    if (fonts_ready)
        return;
    font_open(&font_kanji, u8g2_font_shnmk16_jp);
    font_open(&font_latin, u8g2_font_shnm8x16_jp);
    fonts_ready = true;
}

// グリフのビット列の先頭を返す。なければ NULL
static const uint8_t *find_glyph(const font_t *f, uint16_t cp)
{
    const uint8_t *p = f->font + FONT_HEADER_SIZE;
    if (cp <= 255)
    {
        if (cp >= 'a')
            p += f->pos_a;
        else if (cp >= 'A')
            p += f->pos_A;
        for (;;)
        {
            if (p[1] == 0)
                return NULL;
            if (p[0] == cp)
                return p + 2;
            p += p[1];
        }
    }

    const uint8_t *table = p + f->pos_unicode;
    p = table;
    uint16_t e;
    do
    {
        p += be16(table);
        e = be16(table + 2);
        table += 4;
    } while (e < cp);
    for (;;)
    {
        e = be16(p);
        if (e == 0)
            return NULL;
        if (e == cp)
            return p + 3;
        p += p[2];
    }
}

typedef struct
{
    const uint8_t *ptr;
    uint8_t bit;
} bitreader_t;

static unsigned get_bits(bitreader_t *r, unsigned cnt)
{
    unsigned val = r->ptr[0] >> r->bit;
    unsigned end = r->bit + cnt;
    if (end >= 8)
    {
        r->ptr++;
        val |= (unsigned)r->ptr[0] << (8 - r->bit);
        end -= 8;
    }
    r->bit = (uint8_t)end;
    return val & ((1u << cnt) - 1);
}

static int get_signed(bitreader_t *r, unsigned cnt)
{
    return (int)get_bits(r, cnt) - (1 << (cnt - 1));
}

static void put_pixel(const text_surface_t *s, int x, int y, uint16_t color)
{
    if (x >= 0 && y >= 0 && x < s->w && y < s->h)
        s->fb[y * s->pitch + x] = color;
}

// 1 グリフを描く (前景のみ。背景はそのまま)。baseline はベースラインの y
static bool draw_glyph(const text_surface_t *s, const font_t *f, int x0, int baseline,
                       uint16_t cp, uint16_t color)
{
    const uint8_t *g = find_glyph(f, cp);
    if (!g)
        return false;

    bitreader_t r = { g, 0 };
    unsigned gw = get_bits(&r, f->bits_w);
    unsigned gh = get_bits(&r, f->bits_h);
    int gx = get_signed(&r, f->bits_x);
    int gy = get_signed(&r, f->bits_y);
    (void)get_signed(&r, f->bits_d);   // 送り幅 (ここでは等幅で扱う)
    if (gw == 0)
        return true;                   // 空白など

    int left = x0 + gx;
    int top = baseline - ((int)gh + gy);
    unsigned px = 0, py = 0;
    while (py < gh)
    {
        unsigned a = get_bits(&r, f->bits_0);
        unsigned b = get_bits(&r, f->bits_1);
        do
        {
            // 背景 a 個
            unsigned n = a;
            while (n)
            {
                unsigned rem = gw - px;
                unsigned cur = n < rem ? n : rem;
                px += cur;
                n -= cur;
                if (px >= gw)
                {
                    px = 0;
                    py++;
                }
            }
            // 前景 b 個
            n = b;
            while (n)
            {
                unsigned rem = gw - px;
                unsigned cur = n < rem ? n : rem;
                for (unsigned i = 0; i < cur; i++)
                    put_pixel(s, left + (int)(px + i), top + (int)py, color);
                px += cur;
                n -= cur;
                if (px >= gw)
                {
                    px = 0;
                    py++;
                }
            }
        } while (get_bits(&r, 1));
    }
    return true;
}

// ---- UTF-8 → コードポイント (BMP のみ。元と同じ) ----
static const char *u8_next(const char *str, uint16_t *cp)
{
    const uint8_t *p = (const uint8_t *)str;
    uint8_t c = p[0];
    if (c == 0)
    {
        *cp = 0;
        return str;
    }
    if (c < 0x80)
    {
        *cp = c;
        return str + 1;
    }
    if ((c & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80)
    {
        *cp = (uint16_t)(((c & 0x1F) << 6) | (p[1] & 0x3F));
        return str + 2;
    }
    if ((c & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80)
    {
        *cp = (uint16_t)(((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F));
        return str + 3;
    }
    if ((c & 0xF8) == 0xF0)
    {
        *cp = '?';
        return str + 4;
    }
    *cp = '?';
    return str + 1;
}

static bool is_half(uint16_t cp)
{
    return cp < 0x100 || (cp >= 0xFF61 && cp <= 0xFF9F);
}

static int cp_width(uint16_t cp)
{
    return is_half(cp) ? 8 : 16;
}

static int draw_cp(const text_surface_t *s, int x, int baseline, uint16_t cp, uint16_t color)
{
    fonts_init();
    // 半角 (ASCII / Latin-1 / 半角カナ) は 8x16 を優先 (元は ASCII と半角カナのみ。Latin-1 も追加)
    if (is_half(cp) && draw_glyph(s, &font_latin, x, baseline, cp, color))
        return 8;
    if (!is_half(cp) && draw_glyph(s, &font_kanji, x, baseline, cp, color))
        return 16;
    draw_glyph(s, &font_latin, x, baseline, '?', color);
    return cp_width(cp);
}

int text_draw(const text_surface_t *s, int x, int y_top, const char *utf8, uint16_t color)
{
    uint16_t cp;
    const char *p = utf8;
    for (;;)
    {
        p = u8_next(p, &cp);
        if (!cp)
            break;
        x += draw_cp(s, x, y_top + TEXT_ASCENT, cp, color);
    }
    return x;
}

int text_width(const char *utf8)
{
    int w = 0;
    uint16_t cp;
    const char *p = utf8;
    for (;;)
    {
        p = u8_next(p, &cp);
        if (!cp)
            break;
        w += cp_width(cp);
    }
    return w;
}

bool text_draw_clip(const text_surface_t *s, int x, int y_top, const char *utf8, int max_w,
                    uint16_t color)
{
    int x0 = x;
    uint16_t cp;
    const char *p = utf8;
    for (;;)
    {
        p = u8_next(p, &cp);
        if (!cp)
            break;
        int w = cp_width(cp);
        if (x + w - x0 > max_w)
            return false;
        draw_cp(s, x, y_top + TEXT_ASCENT, cp, color);
        x += w;
    }
    return true;
}

int text_draw_wrap(const text_surface_t *s, int x0, int y_top, const char *utf8, int max_w,
                   int max_lines, uint16_t color, bool draw)
{
    int line = 0, x = x0, top = y_top;
    uint16_t cp;
    const char *p = utf8;
    for (;;)
    {
        // 明示改行: SongList.txt に書いた "\n" (バックスラッシュ + n) または実際の改行
        if (p[0] == '\\' && p[1] == 'n')
        {
            p += 2;
            if (++line >= max_lines)
                break;
            x = x0;
            top += TEXT_LINE_H;
            continue;
        }
        const char *np = u8_next(p, &cp);
        if (!cp)
            break;
        if (cp == '\n')
        {
            p = np;
            if (++line >= max_lines)
                break;
            x = x0;
            top += TEXT_LINE_H;
            continue;
        }
        int w = cp_width(cp);
        if (x + w - x0 > max_w)
        {
            // 幅で折り返し
            if (++line >= max_lines)
                break;
            x = x0;
            top += TEXT_LINE_H;
        }
        if (draw)
            draw_cp(s, x, top + TEXT_ASCENT, cp, color);
        x += w;
        p = np;
    }
    return line + 1;
}
