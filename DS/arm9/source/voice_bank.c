// voice_bank.c - 説明は voice_bank.h を参照
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "voice_bank.h"
#include "voices/voice_table.h"

#define BANK_PATH  "nitro:/voices_harm.bin"
#define BANK_MAGIC 0x48564649u   // "IFVH"
#define BANK_HDR   16

const int16_t **voice_bank_ptr;
static int16_t *bank_buf;
static uint32_t bank_bytes;
static char     bank_err[48] = "";

// 1 つの GM プログラムの音色の範囲 [*a, *b)
static void prog_range(int prog, int *a, int *b)
{
    if (prog < 8)
    {
        // ピアノ: 1 音ごと (88 音)。音色番号は連続している
        *a = piano_note_to_voice[0];
        *b = piano_note_to_voice[87] + 1;
        return;
    }
    for (int i = 0; i < MULTI_SAMPLE_COUNT; i++)
    {
        const MultiSample *m = &multi_samples[i];
        if (m->program == prog)
        {
            const int st = m->stride ? m->stride : 1;
            *a = m->base_voice;
            *b = m->base_voice + (m->note_hi - m->note_lo) / st + 1;
            return;
        }
    }
    *a = gm_program_to_voice[prog];
    *b = *a + 1;
}

// 音色 v のデータの位置 (int16 単位、ファイルの先頭のヘッダを除く) と長さ
static inline uint32_t voff(int v)
{
    return 2u * voice_table[v].harm_off;
}
static inline uint32_t vlen(int v)
{
    return 2u * ((uint32_t)voice_table[v].nh + 1);
}

void voice_bank_free(void)
{
    free(bank_buf);
    bank_buf = NULL;
    bank_bytes = 0;
    if (voice_bank_ptr)
        memset(voice_bank_ptr, 0, sizeof(int16_t *) * VOICE_COUNT);
}

static bool load_ranges(const int *ra, const int *rb, int nr)
{
    uint32_t total = 0;
    for (int i = 0; i < nr; i++)
        total += voff(rb[i] - 1) + vlen(rb[i] - 1) - voff(ra[i]);
    bank_buf = malloc(total * sizeof(int16_t));
    if (!bank_buf)
    {
        snprintf(bank_err, sizeof(bank_err), "voices: no memory (%luK)", (unsigned long)(total * 2 / 1024));
        return false;
    }
    FILE *f = fopen(BANK_PATH, "rb");
    if (!f)
    {
        snprintf(bank_err, sizeof(bank_err), "voices: %s not found", BANK_PATH);
        voice_bank_free();
        return false;
    }
    uint32_t hdr[4];
    if (fread(hdr, 4, 4, f) != 4 || hdr[0] != BANK_MAGIC || hdr[2] != (uint32_t)VOICE_COUNT ||
        hdr[3] != VOICE_HARM_TOTAL)
    {
        snprintf(bank_err, sizeof(bank_err), "voices: file does not match build");
        fclose(f);
        voice_bank_free();
        return false;
    }
    int16_t *p = bank_buf;
    for (int i = 0; i < nr; i++)
    {
        const uint32_t o = voff(ra[i]);
        const uint32_t n = voff(rb[i] - 1) + vlen(rb[i] - 1) - o;
        if (fseek(f, BANK_HDR + (long)o * 2, SEEK_SET) != 0 || fread(p, 2, n, f) != n)
        {
            snprintf(bank_err, sizeof(bank_err), "voices: read error");
            fclose(f);
            voice_bank_free();
            return false;
        }
        for (int v = ra[i]; v < rb[i]; v++)
            voice_bank_ptr[v] = p + (voff(v) - o);
        p += n;
    }
    fclose(f);
    bank_bytes = total * sizeof(int16_t);
    return true;
}

bool voice_bank_init(void)
{
    if (!voice_bank_ptr)
        voice_bank_ptr = calloc(VOICE_COUNT, sizeof(int16_t *));
    return voice_bank_ptr != NULL;
}

bool voice_bank_load(const uint8_t used[128])
{
    voice_bank_free();
    if (!voice_bank_ptr)
    {
        voice_bank_ptr = calloc(VOICE_COUNT, sizeof(int16_t *));
        if (!voice_bank_ptr)
        {
            snprintf(bank_err, sizeof(bank_err), "voices: no memory (table)");
            return false;
        }
    }
    bank_err[0] = 0;

    // 読む範囲: 無音の音色 (0)、ピアノ、使う楽器 (同じ範囲は 1 回だけ)
    static int ra[130], rb[130];
    int nr = 0;
    ra[nr] = 0; rb[nr] = 1; nr++;
    for (int p = 0; p < 128; p++)
    {
        if (p != 0 && !used[p])
            continue;
        int a, b;
        prog_range(p, &a, &b);
        bool dup = false;
        for (int i = 0; i < nr; i++)
            if (ra[i] == a)
                dup = true;
        if (!dup && a >= 0 && b <= VOICE_COUNT && a < b)
        {
            ra[nr] = a; rb[nr] = b; nr++;
        }
    }
    if (load_ranges(ra, rb, nr))
        return true;

    // 足りなければピアノだけ (ほかの楽器の音はピアノで鳴る)
    char why[48];
    snprintf(why, sizeof(why), "%s", bank_err);
    int a, b;
    prog_range(0, &a, &b);
    ra[0] = 0; rb[0] = 1; ra[1] = a; rb[1] = b;
    bool ok = load_ranges(ra, rb, 2);
    snprintf(bank_err, sizeof(bank_err), "%s", why);
    return ok;
}

uint32_t voice_bank_bytes(void)
{
    return bank_bytes;
}

const char *voice_bank_error(void)
{
    return bank_err;
}
