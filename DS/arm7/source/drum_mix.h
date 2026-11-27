// drum_mix - ARM7 の ADPCM ドラムミキサー (説明は common/drum_shared.h と drum_mix.arm.c)
#pragma once
#include <stdint.h>
#include "drum_shared.h"

void drum_mix_init(const int16_t *pcm, const uint32_t *pcm_off, const DrumSample *map);
void drum_mix_reset(void);
// offset: ホップの頭からの位置 (サンプル)。元の遅れ (半ホップ) に足して、MIDI の時刻どおりに鳴らす (DS 版で追加)
void drum_mix_note_on(uint8_t midi_note, uint8_t velocity, uint16_t offset);
void drum_mix_render(int32_t *out, int samples);
int  drum_mix_active_count(void);
