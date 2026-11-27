// screens.c - 説明は screens.h を参照
#include <nds.h>
#include <stdio.h>
#include <string.h>

#include "screens.h"

static int roll_bg, keys_bg;
static uint16_t *roll_bmp, *keys_bmp;

static int sub_bmp_bg;
static uint16_t *sub_bmp;
static PrintConsole con;
static bool debug_on;

void screens_init(void)
{
    // ---- 上画面: ノーツの絵 (BG3, VRAM A) + 鍵盤 (BG2, VRAM B) ----
    videoSetMode(MODE_5_2D);
    vramSetBankA(VRAM_A_MAIN_BG_0x06000000);
    vramSetBankB(VRAM_B_MAIN_BG_0x06020000);

    roll_bg = bgInit(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0);   // 0x06000000
    bgWrapOn(roll_bg);
    bgSetPriority(roll_bg, 1);
    roll_bmp = bgGetGfxPtr(roll_bg);

    keys_bg = bgInit(2, BgType_Bmp16, BgSize_B16_256x256, 8, 0);   // 0x06020000 (16KB × 8)
    bgSetPriority(keys_bg, 0);
    keys_bmp = bgGetGfxPtr(keys_bg);
    // 鍵盤の層は最初は全部透明 (ビット 15 = 0 は透明)
    dmaFillHalfWords(0, keys_bmp, SCREEN_W * SCREEN_H * 2);

    // ---- 下画面: コンソール (BG0) + ビットマップ (BG3) ----
    videoSetModeSub(MODE_5_2D);
    vramSetBankC(VRAM_C_SUB_BG_0x06200000);
    // マップはサブ BG の先頭 (2KB 単位で 0)、文字は 16KB 目から (16KB 単位で 1)
    consoleInit(&con, 0, BgType_Text4bpp, BgSize_T_256x256, 0, 1, false, true);
    // ビットマップは 32KB 目から (16KB 単位で 2)。192 ライン分 = 96KB でちょうど VRAM C の終わり
    sub_bmp_bg = bgInitSub(3, BgType_Bmp16, BgSize_B16_256x256, 2, 0);
    sub_bmp = bgGetGfxPtr(sub_bmp_bg);

    screens_set_debug(false);
}

uint16_t *screens_roll_bitmap(void)
{
    return roll_bmp;
}

void screens_roll_scroll(int y)
{
    bgSetScroll(roll_bg, 0, y & (ROLL_H - 1));
    bgUpdate();
}

uint16_t *screens_keys_bitmap(void)
{
    return keys_bmp;
}

uint16_t *screens_bottom_bitmap(void)
{
    return sub_bmp;
}

void screens_set_debug(bool on)
{
    debug_on = on;
    if (on)
    {
        bgShow(con.bgId);
        bgHide(sub_bmp_bg);
    }
    else
    {
        bgHide(con.bgId);
        bgShow(sub_bmp_bg);
    }
    bgUpdate();
}

bool screens_debug(void)
{
    return debug_on;
}
