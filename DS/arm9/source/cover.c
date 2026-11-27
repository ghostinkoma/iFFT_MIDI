// cover.c - 説明は cover.h を参照
#include <nds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cover.h"
#include "jpeg_dec.h"

#define COVER_W 256
#define COVER_H 192
// 1 フレームに展開する 8×8 ブロックの数。DS で 1 ブロック約 40µs (melonDS で計測) → 約 4ms。
// 合成 (1 ホップ 31ms のうち最大 76%) と合わせても、リングバッファの余裕 (2 ホップ) の中に収まる
#define BLOCKS_PER_FRAME 96

static uint16_t   *pixels;
static FILE       *file;
static jpeg_dec_t *dec;
static jpeg_io_t   io;
static jpeg_info_t info;
static bool        ready;
static uint32_t    frames;          // 展開にかかったフレーム数
static char        err[40];
static char        status[48] = "none";

static int file_read(void *ctx, uint8_t *buf, int n)
{
    return (int)fread(buf, 1, (size_t)n, (FILE *)ctx);
}

static void stop_decoding(void)
{
    jpeg_end(dec);
    dec = NULL;
    if (file)
        fclose(file);
    file = NULL;
}

void cover_free(void)
{
    stop_decoding();
    free(pixels);
    pixels = NULL;
    ready = false;
    snprintf(status, sizeof(status), "none");
}

bool cover_begin(const char *midi_path)
{
    cover_free();
    if (!midi_path)
        return false;

    // 拡張子を .jpg / .jpeg に替えたパス
    char path[300];
    const char *dot = strrchr(midi_path, '.');
    const char *slash = strrchr(midi_path, '/');
    size_t base = (dot && (!slash || dot > slash)) ? (size_t)(dot - midi_path) : strlen(midi_path);
    if (base + 6 >= sizeof(path))
        return false;
    static const char *const exts[] = { ".jpg", ".jpeg" };
    for (unsigned i = 0; i < sizeof(exts) / sizeof(exts[0]) && !file; i++)
    {
        memcpy(path, midi_path, base);
        strcpy(path + base, exts[i]);
        file = fopen(path, "rb");
    }
    if (!file)
        return false;

    pixels = malloc(COVER_W * COVER_H * sizeof(uint16_t));
    if (!pixels)
    {
        stop_decoding();
        snprintf(status, sizeof(status), "no memory");
        return false;
    }
    io = (jpeg_io_t){ file_read, file };
    err[0] = 0;
    dec = jpeg_begin(&io, pixels, COVER_W, COVER_H, &info, err, sizeof(err));
    if (!dec)
    {
        stop_decoding();
        free(pixels);
        pixels = NULL;
        snprintf(status, sizeof(status), "%.40s", err);
        return false;
    }
    frames = 0;
    snprintf(status, sizeof(status), "%dx%d/%d decoding", info.width, info.height, info.reduce);
    return true;
}

bool cover_step(void)
{
    if (!dec)
        return false;
    frames++;
    int rc = jpeg_step(dec, BLOCKS_PER_FRAME);
    if (rc == 0)
        return false;
    stop_decoding();
    if (rc < 0)
    {
        free(pixels);
        pixels = NULL;
        snprintf(status, sizeof(status), "%.40s", err);
        return false;
    }
    ready = true;
    // 60 フレーム = 約 1 秒
    snprintf(status, sizeof(status), "%dx%d/%d %lu.%lus", info.width, info.height, info.reduce,
             (unsigned long)(frames / 60), (unsigned long)(frames % 60 / 6));
    return true;
}

const uint16_t *cover_pixels(void)
{
    return ready ? pixels : NULL;
}

const char *cover_status(void)
{
    return status;
}
