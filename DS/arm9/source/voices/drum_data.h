// drum_data.h - 元リポジトリ voices/drum_data.h の C 版 (MIT License, ghostinkoma)
// 構造体 DrumSample と DRUM_SAMPLE_RATE は ARM7 とも共有するので common/drum_shared.h にある。
#pragma once
#include <stdint.h>
#include "drum_shared.h"

extern const uint8_t    DRUM_ADPCM_DATA[];
extern const uint32_t   DRUM_ADPCM_TOTAL_BYTES;
extern const DrumSample drum_map[128];
