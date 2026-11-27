// demo.c - 説明は demo.h を参照
#include "demo.h"
#include "drum.h"
#include "synth.h"
#include "voices/voice_table.h"

// 4 ホップ (約 171ms) ごとに 1 音。1 小節 = 8 ステップ。
#define STEP_HOPS 4

static const uint8_t chords[4][4] = {
    { 60, 64, 67, 72 }, // C
    { 57, 60, 64, 69 }, // Am
    { 53, 57, 60, 65 }, // F
    { 55, 59, 62, 67 }, // G
};
static const uint8_t arp_order[8] = { 0, 1, 2, 3, 2, 1, 2, 3 };

static const struct { uint8_t prog; const char *name; } programs[] = {
    {   0, "Acoustic Grand Piano" },
    {   4, "Electric Piano 1" },
    {  11, "Vibraphone" },
    {  16, "Drawbar Organ" },
    {  19, "Church Organ" },
    {  24, "Nylon Guitar" },
    {  40, "Violin" },
    {  48, "String Ensemble 1" },
    {  56, "Trumpet" },
    {  65, "Alto Sax" },
    {  73, "Flute" },
    {  80, "Square Lead" },
    {  88, "New Age Pad" },
    { 105, "Banjo" },
};
#define NUM_PROGRAMS ((int)(sizeof(programs) / sizeof(programs[0])))
#define PROG_BASS 33   // Electric Bass (finger)
#define PROG_PAD  48   // String Ensemble 1
#define CH_ARP  0
#define CH_BASS 1
#define CH_PAD  2      // 2〜 (重ねるごとに別チャンネル)

#ifndef PAD_LAYERS_INIT
#define PAD_LAYERS_INIT 0
#endif

static int prog_sel = 0;
static int pad_layers = PAD_LAYERS_INIT;
static uint32_t step = 0;
static uint8_t last_arp = 0;
static uint8_t last_bass = 0;

void demo_voice_mask(uint8_t used[128])
{
    for (int i = 0; i < NUM_PROGRAMS; i++)
        used[programs[i].prog & 0x7F] = 1;
    used[PROG_BASS] = used[PROG_PAD] = 1;
}

void demo_reset(void)
{
    step = 0;
    last_arp = last_bass = 0;

    // ステレオの確認用: アルペジオはやや右、ベースは中央、重ねる和音は左右に交互に振る
    synth_reset_channels();
    synth_set_pan(CH_ARP, 96);
    synth_set_pan(CH_BASS, 64);
    for (int l = 0; l < 30; l++)
        synth_set_pan((uint8_t)(CH_PAD + l), (l & 1) ? 112 : 16);
    synth_set_mix_pan(64);
}

void demo_tick(uint32_t hop)
{
    // ドラムは 1 ホップ先読み (次のホップが新しいステップの頭なら、そのステップの分を今 ARM7 に渡す)
    // キック (36) 1・3 拍、スネア (38) 2・4 拍、ハイハット (42) 毎ステップ
    if (((hop + 1) % STEP_HOPS) == 0)
    {
        int dpos = step % 8;
        if (dpos == 0 || dpos == 4)
            drum_note_on(36, 110, 0);
        if (dpos == 2 || dpos == 6)
            drum_note_on(38, 100, 0);
        drum_note_on(42, (dpos & 1) ? 60 : 85, 0);
    }

    if ((hop % STEP_HOPS) != 0)
        return;

    int bar = (step / 8) % 4;
    int pos = step % 8;
    uint8_t prog = programs[prog_sel].prog;

    if (last_arp)
        synth_note_off(last_arp, CH_ARP);
    last_arp = chords[bar][arp_order[pos]];
    synth_note_on(last_arp, 100, voice_idx_from_note(last_arp, prog), CH_ARP, hop + 3 * STEP_HOPS);

    if (pos == 0)
    {
        if (last_bass)
            synth_note_off(last_bass, CH_BASS);
        last_bass = chords[bar][0] - 24;
        synth_note_on(last_bass, 110, voice_idx_from_note(last_bass, PROG_BASS), CH_BASS,
                      hop + 8 * STEP_HOPS);

        // 同時発音数テスト: 和音をオクターブ違いで重ねる
        for (int l = 0; l < pad_layers; l++)
            for (int k = 0; k < 4; k++)
            {
                uint8_t m = (uint8_t)(chords[bar][k] - 12 + 12 * (l % 3));
                synth_note_on(m, 40, voice_idx_from_note(m, PROG_PAD), (uint8_t)(CH_PAD + l),
                              hop + 8 * STEP_HOPS);
            }
    }
    step++;
}

void demo_next_program(int dir)
{
    prog_sel = (prog_sel + NUM_PROGRAMS + (dir > 0 ? 1 : -1)) % NUM_PROGRAMS;
}

void demo_more_pad(void)
{
    pad_layers = (pad_layers + 4) % 32;
}

int demo_pad_layers(void)
{
    return pad_layers;
}

uint8_t demo_program(void)
{
    return programs[prog_sel].prog;
}

const char *demo_program_name(void)
{
    return programs[prog_sel].name;
}
