// infoscreen.c - 説明は infoscreen.h を参照
// 描画先は下画面のビットマップ (screens.c)。
#include <nds.h>
#include <stdio.h>
#include <string.h>

#include "infoscreen.h"
#include "player.h"
#include "screens.h"
#include "text.h"
#include "version.h"

#define COL(r, g, b) (RGB15(r, g, b) | BIT(15))
#define C_BG      COL(2, 3, 7)
#define C_HEADER  COL(5, 8, 16)
#define C_TITLE   COL(31, 31, 31)
#define C_LABEL   COL(14, 18, 26)
#define C_TEXT    COL(26, 28, 31)
#define C_DIM     COL(14, 15, 18)
#define C_LINE    COL(8, 11, 18)
#define C_BAR_BG  COL(6, 8, 14)
#define C_BAR     COL(10, 24, 31)
#define C_PLAY    COL(12, 30, 14)
#define C_STOP    COL(30, 18, 10)

// 配置 (y は文字の上端)
#define Y_HEADER    0
#define Y_TITLE     22    // 曲名: 最大 3 行
#define TITLE_LINES 3
#define Y_SEP       (Y_TITLE + TITLE_LINES * TEXT_LINE_H + 4)
#define Y_AUTHOR    (Y_SEP + 6)
#define Y_ARRANGER  (Y_AUTHOR + 18)
#define Y_FILE      (Y_ARRANGER + 18)
#define Y_BAR       (Y_FILE + 22)
#define Y_TIME      (Y_BAR + 5)
#define Y_STATUS    (SCREEN_H - TEXT_LINE_H - 1)
#define MARGIN      8
#define BAR_H       3

// カバー画像を出しているときの暗い帯 (上: 曲名、下: シークバー・時間・状態)
#define BAND_TOP_H  19
#define BAND_BOT_Y  (Y_BAR - 7)

// シークバーのタッチを受け付ける範囲 (細いバーの上下に余裕を持たせる)
#define SEEK_Y0     (Y_BAR - 9)
#define SEEK_Y1     (Y_BAR + BAR_H + 4)

static uint16_t *fb;
static text_surface_t surf;
static const uint16_t *cover;   // カバー画像 (NULL = なし)
static bool cover_view;         // カバー画像の画面を出している
static int  last_index = -1, last_total;
static bool demo_shown;

// 画素を約 3/8 の明るさに (帯の上の文字を読みやすく)
static inline uint16_t dim(uint16_t c)
{
    return (uint16_t)(0x8000 | (((c >> 2) & 0x1CE7) + ((c >> 3) & 0x0C63)));
}

static void fill_rect(int x, int y, int w, int h, uint16_t c)
{
    for (int j = y; j < y + h && j < SCREEN_H; j++)
    {
        uint16_t *row = fb + j * SCREEN_W;
        for (int i = x; i < x + w && i < SCREEN_W; i++)
            row[i] = c;
    }
}

// 背景で塗る: カバー画像の画面では暗くした画像、それ以外は色 c
static void fill_bg(int x, int y, int w, int h, uint16_t c)
{
    if (!cover_view)
    {
        fill_rect(x, y, w, h, c);
        return;
    }
    for (int j = y; j < y + h && j < SCREEN_H; j++)
    {
        uint16_t *row = fb + j * SCREEN_W;
        const uint16_t *src = cover + j * SCREEN_W;
        for (int i = x; i < x + w && i < SCREEN_W; i++)
            row[i] = dim(src[i]);
    }
}

void infoscreen_init(void)
{
    fb = screens_bottom_bitmap();
    surf = (text_surface_t){ fb, SCREEN_W, SCREEN_W, SCREEN_H };
    fill_rect(0, 0, SCREEN_W, SCREEN_H, C_BG);
}

static void draw_header(const char *right)
{
    fill_rect(0, Y_HEADER, SCREEN_W, 18, C_HEADER);
    text_draw(&surf, MARGIN, Y_HEADER + 1, "iFFT MIDI DS v" IFFTMIDI_VERSION, C_TITLE);
    if (right)
        text_draw(&surf, SCREEN_W - MARGIN - text_width(right), Y_HEADER + 1, right, C_TEXT);
}

// ラベル + 1 行 (はみ出す分は描かない)
static void draw_field(int y, const char *label, const char *value, uint16_t color)
{
    int x = text_draw(&surf, MARGIN, y, label, C_LABEL) + 8;
    text_draw_clip(&surf, x, y, value, SCREEN_W - MARGIN - x, color);
}

// カバー画像の画面: 画像を全面に、上の帯に曲名 1 行と曲番号
static void draw_cover_view(const player_song_t *s, const char *num)
{
    memcpy(fb, cover, SCREEN_W * SCREEN_H * sizeof(uint16_t));
    fill_bg(0, 0, SCREEN_W, BAND_TOP_H, 0);
    fill_bg(0, BAND_BOT_Y, SCREEN_W, SCREEN_H - BAND_BOT_Y, 0);
    int nw = text_width(num);
    text_draw(&surf, SCREEN_W - MARGIN - nw, 1, num, C_TEXT);
    if (s)
        text_draw_wrap(&surf, MARGIN, 1, s->title, SCREEN_W - 3 * MARGIN - nw, 1, C_TITLE, true);
}

void infoscreen_show_song(int index, int total)
{
    if (!fb)
        return;
    last_index = index;
    last_total = total;
    demo_shown = false;
    const player_song_t *s = player_song(index);
    char num[24];
    snprintf(num, sizeof(num), "[%d/%d]", index + 1, total);

    if (cover_view)
    {
        draw_cover_view(s, num);
        return;
    }
    fill_rect(0, 0, SCREEN_W, Y_STATUS, C_BG);   // 最下行 (状態) は残す
    draw_header(num);
    if (!s)
        return;

    // 曲名 (最大 3 行、"\n" で改行。行数が少なければ縦方向の中央に寄せる)
    int lines = text_draw_wrap(&surf, MARGIN, Y_TITLE, s->title, SCREEN_W - 2 * MARGIN, TITLE_LINES,
                               C_TITLE, false);
    int y = Y_TITLE + (TITLE_LINES - lines) * TEXT_LINE_H / 2;
    text_draw_wrap(&surf, MARGIN, y, s->title, SCREEN_W - 2 * MARGIN, TITLE_LINES, C_TITLE, true);

    fill_rect(MARGIN, Y_SEP, SCREEN_W - 2 * MARGIN, 1, C_LINE);

    draw_field(Y_AUTHOR, "Composer", s->author, C_TEXT);
    if (s->has_arranger && s->arranger[0])
        draw_field(Y_ARRANGER, "Arranger", s->arranger, C_TEXT);
    draw_field(Y_FILE, "File", s->file, C_DIM);
}

void infoscreen_show_demo(const char *program_name, int program_no)
{
    if (!fb)
        return;
    cover_view = false;
    cover = NULL;
    demo_shown = true;
    fill_rect(0, 0, SCREEN_W, SCREEN_H, C_BG);
    draw_header("DEMO");
    text_draw(&surf, MARGIN, Y_TITLE, "Test performance", C_TITLE);
    text_draw(&surf, MARGIN, Y_TITLE + TEXT_LINE_H, "C - Am - F - G", C_TEXT);
    fill_rect(MARGIN, Y_SEP, SCREEN_W - 2 * MARGIN, 1, C_LINE);
    char buf[64];
    snprintf(buf, sizeof(buf), "%d %s", program_no, program_name);
    draw_field(Y_AUTHOR, "Voice", buf, C_TEXT);
    draw_field(Y_ARRANGER, "Keys", "Y/R voice  X add chord", C_DIM);
    draw_field(Y_FILE, "", "L: back to MIDI", C_DIM);
}

void infoscreen_set_cover(const uint16_t *pixels)
{
    cover = pixels;
    cover_view = pixels != NULL;
}

bool infoscreen_toggle_view(void)
{
    if (!cover || demo_shown)
        return false;
    cover_view = !cover_view;
    if (!cover_view)
        fill_rect(0, 0, SCREEN_W, SCREEN_H, C_BG);
    infoscreen_show_song(last_index, last_total);
    return true;
}

static void fmt_time(char *buf, size_t n, uint32_t ms)
{
    snprintf(buf, n, "%lu:%02lu", (unsigned long)(ms / 60000), (unsigned long)(ms / 1000 % 60));
}

void infoscreen_update_progress(uint32_t pos_ms, uint32_t len_ms, bool playing)
{
    if (!fb)
        return;
    if (pos_ms > len_ms)
        pos_ms = len_ms;

    int bw = SCREEN_W - 2 * MARGIN;
    int filled = len_ms ? (int)((uint64_t)bw * pos_ms / len_ms) : 0;
    fill_rect(MARGIN, Y_BAR, filled, BAR_H, C_BAR);
    fill_rect(MARGIN + filled, Y_BAR, bw - filled, BAR_H, C_BAR_BG);

    fill_bg(0, Y_TIME, SCREEN_W, TEXT_LINE_H, C_BG);
    char a[16], b[16], line[40];
    fmt_time(a, sizeof(a), pos_ms);
    fmt_time(b, sizeof(b), len_ms);
    snprintf(line, sizeof(line), "%s / %s", a, b);
    text_draw(&surf, MARGIN, Y_TIME, line, C_TEXT);
    const char *st = playing ? "PLAY" : "STOP";
    text_draw(&surf, SCREEN_W - MARGIN - text_width(st), Y_TIME, st, playing ? C_PLAY : C_STOP);
}

void infoscreen_update_status(const char *text)
{
    if (!fb)
        return;
    fill_bg(0, Y_STATUS - 1, SCREEN_W, TEXT_LINE_H + 1, C_HEADER);
    text_draw_clip(&surf, MARGIN, Y_STATUS, text, SCREEN_W - 2 * MARGIN, C_DIM);
}

int infoscreen_hit(int x, int y, uint32_t *permille)
{
    if (demo_shown)
        return INFO_HIT_NONE;
    if (y >= SEEK_Y0 && y < SEEK_Y1 && x >= MARGIN - 4 && x < SCREEN_W - MARGIN + 4)
    {
        int bw = SCREEN_W - 2 * MARGIN;
        int p = x - MARGIN;
        if (p < 0) p = 0;
        if (p > bw) p = bw;
        *permille = (uint32_t)(p * 1000 / bw);
        return INFO_HIT_SEEK;
    }
    if (y < SEEK_Y0)
        return INFO_HIT_PICTURE;
    return INFO_HIT_NONE;
}
