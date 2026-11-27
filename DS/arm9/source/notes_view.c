// notes_view.c - 説明は notes_view.h を参照
//
// 時間と画面の対応:
//   1 ライン = 1.5 秒 / PLAY_Y ライン (約 8.8ms)。時刻 t のライン番号 R(t) = t × PLAY_Y / 36000。
//   画面の y 行目に見えるのは R = R(今) + (PLAY_Y - y) のライン (上ほど未来)。
//   ライン R はビットマップの (-R) mod 256 行目に描き、スクロール量で今の位置に合わせる。
#include <nds.h>
#include <string.h>

#include "notes_view.h"
#include "player.h"
#include "screens.h"
#include "stream.h"
#include "synth.h"

#define NOTE_LO 21    // A0
#define NOTE_HI 108   // C8

#define WINDOW_MS     1500u                             // 元の VIS_WINDOW_MS
#define WINDOW_SMP    (WINDOW_MS * STREAM_RATE / 1000)  // 1.5 秒分のサンプル数
#define PLAY_Y        171                               // 判定線 (発音の瞬間に棒の下端が来る)
#define KEY_Y         (PLAY_Y + 3)                      // 鍵盤の上端
#define WHITE_H       (SCREEN_H - KEY_Y)                // 白鍵の高さ 18
#define BLACK_H       11
#define WHITE_W       4
#define AHEAD         4                                 // 画面の上の外側に先に描いておくライン数
#define MAX_ACTIVE    512                               // 1 ラインに重なって描ける音の数
#define MIN_ROWS      2                                 // 棒の最低の高さ (元と同じ 2px)

#define COL(r, g, b) (RGB15(r, g, b) | BIT(15))
#define C_BG     COL(1, 1, 3)
#define C_GUIDE  COL(3, 3, 6)
#define C_LINE   COL(20, 22, 28)
#define C_WHITE  COL(26, 26, 27)
#define C_BLACK  COL(2, 2, 3)
#define C_GAP    COL(10, 10, 12)

// チャンネルごとの色 (16 色)
static const uint16_t ch_color[16] = {
    COL(31, 12, 12), COL(31, 20, 6),  COL(28, 28, 6),  COL(12, 28, 8),
    COL(6, 28, 20),  COL(6, 22, 31),  COL(12, 14, 31), COL(22, 12, 31),
    COL(31, 12, 26), COL(31, 31, 31), COL(20, 31, 12), COL(31, 24, 18),
    COL(14, 31, 31), COL(24, 20, 31), COL(31, 16, 18), COL(18, 24, 18),
};

static int16_t key_x[128];   // 棒・鍵の左端
static uint8_t key_w[128];   // 棒の幅
static bool    key_black[128];
static int     x0, keys_w;   // 鍵盤の左端と全体の幅

// ---- ノーツの絵の状態 ----
static uint16_t *roll;
static int32_t  filled_to;        // ここまで (ライン番号) 描いた
static int32_t  last_row_now;
static const midi_note_t *cur_notes;
static uint32_t cur_count;
static uint32_t next_note;        // まだ「描く候補」に入れていない最初の音符
static uint32_t active_idx[MAX_ACTIVE];   // 描く候補の音符 (cur_notes の番号)
static int      n_active;
static bool     roll_blank;       // 何も描いていない状態 (DEMO 等)

// ---- 鍵盤の状態 ----
static uint16_t *keys;
static uint16_t key_shown[128];   // 今描いてある色

static bool is_black_note(int m)
{
    int k = m % 12;
    return k == 1 || k == 3 || k == 6 || k == 8 || k == 10;
}

static void fill(uint16_t *fb, int x, int y, int w, int h, uint16_t c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCREEN_W) w = SCREEN_W - x;
    if (y + h > SCREEN_H) h = SCREEN_H - y;
    if (w <= 0 || h <= 0)
        return;
    for (int j = 0; j < h; j++)
    {
        uint16_t *row = fb + (y + j) * SCREEN_W + x;
        for (int i = 0; i < w; i++)
            row[i] = c;
    }
}

// ---------------------------------------------------------------- 鍵盤 (BG2)
static uint16_t key_color(int m, uint16_t chmask)
{
    if (chmask)
        return ch_color[__builtin_ctz(chmask)];   // 一番小さいチャンネル番号の色
    return key_black[m] ? C_BLACK : C_WHITE;
}

static void draw_key(int m, uint16_t c)
{
    if (key_black[m])
        fill(keys, key_x[m], KEY_Y, key_w[m] + 1, BLACK_H, c);
    else
    {
        // 白鍵は黒鍵に隠れない部分も含めて塗り、そのあと隣の黒鍵を描き直す
        fill(keys, key_x[m], KEY_Y, key_w[m], WHITE_H, c);
        if (m > NOTE_LO && key_black[m - 1])
            fill(keys, key_x[m - 1], KEY_Y, key_w[m - 1] + 1, BLACK_H, key_shown[m - 1]);
        if (m < NOTE_HI && key_black[m + 1])
            fill(keys, key_x[m + 1], KEY_Y, key_w[m + 1] + 1, BLACK_H, key_shown[m + 1]);
    }
}

static void keys_init(void)
{
    // 判定線から下を不透明にする (下に回り込んだノーツの絵を隠す)
    fill(keys, 0, PLAY_Y, SCREEN_W, SCREEN_H - PLAY_Y, C_BG);
    fill(keys, 0, PLAY_Y, SCREEN_W, 1, C_LINE);
    fill(keys, x0, KEY_Y, keys_w, WHITE_H, C_GAP);
    for (int m = NOTE_LO; m <= NOTE_HI; m++)
        key_shown[m] = key_color(m, 0);
    for (int pass = 0; pass < 2; pass++)
        for (int m = NOTE_LO; m <= NOTE_HI; m++)
            if (key_black[m] == (pass == 1))
                draw_key(m, key_shown[m]);
}

static void keys_update(void)
{
    uint16_t key_ch[128];
    synth_key_channels(key_ch);
    // 変わった鍵だけ描き直す (白鍵 → 黒鍵の順)
    for (int pass = 0; pass < 2; pass++)
        for (int m = NOTE_LO; m <= NOTE_HI; m++)
        {
            if (key_black[m] != (pass == 1))
                continue;
            uint16_t c = key_color(m, key_ch[m]);
            if (c != key_shown[m])
            {
                key_shown[m] = c;
                draw_key(m, c);
            }
        }
}

// ---------------------------------------------------------------- ノーツの絵 (BG3)
static int32_t row_of(int32_t t)   // 時刻 (サンプル) → ライン番号
{
    return (int32_t)(((int64_t)t * PLAY_Y) / (int32_t)WINDOW_SMP - (t < 0 ? 1 : 0));
}

static int32_t time_of(int32_t r)  // ライン番号 → そのラインの開始時刻
{
    return (int32_t)(((int64_t)r * (int32_t)WINDOW_SMP) / PLAY_Y);
}

static uint16_t *bitmap_row(int32_t r)
{
    return roll + ((-r) & (ROLL_H - 1)) * SCREEN_W;
}

static void clear_row(uint16_t *row)
{
    uint32_t *p = (uint32_t *)row;
    const uint32_t v = (uint32_t)C_BG | ((uint32_t)C_BG << 16);
    for (int i = 0; i < SCREEN_W / 2; i++)
        p[i] = v;
    for (int m = 24; m <= NOTE_HI; m += 12)   // C の位置の薄いガイド線
        row[key_x[m]] = C_GUIDE;
}

static uint32_t note_end_eff(const midi_note_t *n)
{
    uint32_t min_end = n->start + (uint32_t)(MIN_ROWS * WINDOW_SMP / PLAY_Y);
    return n->end > min_end ? n->end : min_end;
}

// 時刻 t 以降の描画のために、描く候補を作り直す (曲が変わった・巻き戻ったとき)
static void roll_reset(int32_t r_from)
{
    uint32_t max_len;
    cur_notes = player_notes(&cur_count, &max_len);
    n_active = 0;
    int32_t t = time_of(r_from);
    // 開始が t - 最長の音 より前の音符は、t には鳴り終わっている
    uint32_t lo = 0, hi = cur_count;
    int32_t from = t - (int32_t)max_len - (int32_t)(MIN_ROWS * WINDOW_SMP / PLAY_Y);
    while (lo < hi)
    {
        uint32_t mid = (lo + hi) / 2;
        if ((int32_t)cur_notes[mid].start < from)
            lo = mid + 1;
        else
            hi = mid;
    }
    next_note = lo;
    filled_to = r_from - 1;
}

// ライン r を描く (r は filled_to + 1 から順番に)
static void draw_row(int32_t r)
{
    int32_t t0 = time_of(r), t1 = time_of(r + 1);
    uint16_t *row = bitmap_row(r);
    clear_row(row);

    // このラインまでに始まる音を候補に入れる
    while (next_note < cur_count && (int32_t)cur_notes[next_note].start < t1)
    {
        const midi_note_t *n = &cur_notes[next_note];
        if (n->ch != 9 && n->note >= NOTE_LO && n->note <= NOTE_HI &&
            (int32_t)note_end_eff(n) > t0 && n_active < MAX_ACTIVE)
            active_idx[n_active++] = next_note;
        next_note++;
    }

    // 白鍵の音 → 黒鍵の音 の順に描き、終わった音は候補から外す
    for (int pass = 0; pass < 2; pass++)
    {
        for (int i = 0; i < n_active;)
        {
            const midi_note_t *n = &cur_notes[active_idx[i]];
            if ((int32_t)note_end_eff(n) <= t0)
            {
                active_idx[i] = active_idx[--n_active];
                continue;
            }
            if (key_black[n->note] == (pass == 1))
            {
                uint16_t c = ch_color[n->ch];
                for (int x = 0; x < key_w[n->note]; x++)
                    row[key_x[n->note] + x] = c;
            }
            i++;
        }
    }
    filled_to = r;
}

static void roll_blank_all(void)
{
    dmaFillHalfWords(C_BG, roll, SCREEN_W * ROLL_H * 2);
    for (int r = 0; r < ROLL_H; r++)
        for (int m = 24; m <= NOTE_HI; m += 12)
            roll[r * SCREEN_W + key_x[m]] = C_GUIDE;
    roll_blank = true;
}

void notes_view_init(void)
{
    // 白鍵の数を数えて中央に寄せる
    int whites = 0;
    for (int m = NOTE_LO; m <= NOTE_HI; m++)
        if (!is_black_note(m))
            whites++;
    keys_w = whites * WHITE_W;
    x0 = (SCREEN_W - keys_w) / 2;

    int wi = 0;
    for (int m = NOTE_LO; m <= NOTE_HI; m++)
    {
        if (is_black_note(m))
        {
            // 黒鍵: 左右の白鍵の境目にまたがる
            key_x[m] = (int16_t)(x0 + wi * WHITE_W - 1);
            key_w[m] = 2;
            key_black[m] = true;
        }
        else
        {
            key_x[m] = (int16_t)(x0 + wi * WHITE_W);
            key_w[m] = WHITE_W - 1;
            key_black[m] = false;
            wi++;
        }
    }

    roll = screens_roll_bitmap();
    keys = screens_keys_bitmap();
    roll_blank_all();
    keys_init();
    cur_notes = NULL;
    last_row_now = 0;
    screens_roll_scroll(-PLAY_Y);
}

void notes_view_update(bool show_roll)
{
    keys_update();

    int32_t now;
    if (!show_roll || !player_song_position(&now))
    {
        // 止まっている: DEMO なら絵を消す。MIDI の停止中はそのまま止めておく
        if (!show_roll && !roll_blank)
        {
            roll_blank_all();
            cur_notes = NULL;
        }
        return;
    }
    if (now < 0)
        now = 0;

    int32_t rnow = row_of(now);
    uint32_t count, max_len;
    const midi_note_t *notes = player_notes(&count, &max_len);

    // 曲が変わった・巻き戻った・大きく飛んだときは描き直し
    if (notes != cur_notes || count != cur_count || rnow < last_row_now ||
        rnow - filled_to > PLAY_Y + AHEAD)
    {
        roll_reset(rnow - 1);
        roll_blank = false;
    }
    last_row_now = rnow;

    // 画面の上端 (rnow + PLAY_Y) より AHEAD ライン先まで描く
    int32_t target = rnow + PLAY_Y + AHEAD;
    while (filled_to < target)
        draw_row(filled_to + 1);

    // 画面の PLAY_Y 行目にライン rnow (ビットマップの -rnow 行目) が来るようにスクロール
    screens_roll_scroll(-rnow - PLAY_Y);
}
