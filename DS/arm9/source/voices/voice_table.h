// voice_table.h - 元リポジトリ voices/voice_table.h の C 版 (MIT License, ghostinkoma)
// Arduino.h を stdint.h に、struct を typedef に変えただけで内容は同じ。
#pragma once
#include <stdint.h>

#define VOICE_HARM_MAX 64

typedef struct
{
    const char *name;
    float       base_hz;
    float       decay_tau_ms;
    uint8_t     nh;          // 倍音数
    uint8_t     sustained;   // 1=鳴り続ける(オルガン系) 0=減衰する(ピアノ系)
    uint8_t     category;    // GM カテゴリ 0..16 (16=ドラム)
    float       peak;
    uint32_t    harm_off;    // VOICE_HARM_DATA 内の位置。harm[0] は未使用、harm[1..nh]
} VoiceMeta;

// stride = 隣り合うサンプル音色の半音間隔 (1=1 音ごと, 12=1 オクターブごと)
typedef struct
{
    uint8_t  program;
    uint8_t  note_lo;
    uint8_t  note_hi;
    uint8_t  stride;
    uint16_t base_voice;
} MultiSample;

// DS 版で変更: 倍音データ (VOICE_HARM_DATA / VOICE_HARM_LATE) は ROM のファイル nitrofs/voices_harm.bin に移し、
// 曲で使う楽器の分だけ voice_bank.c が RAM に読む (全楽器を 1 音ごとに取ると RAM に載らないため)
extern const int16_t   **voice_bank_ptr;       // voice_bank.h。音色ごとの harm[0..nh] + late[0..nh] (読んでいなければ NULL)
// DS 版で追加 (voice_extra.c。tools/gm_extract が出力)
extern const float       VOICE_INHARM[];       // 音色ごとの非調和性 B (0 = 整数倍音)
extern const float       VOICE_T_EARLY_MS;     // 1 つ目の解析窓の中心 (VOICE_HARM_DATA の時刻)
extern const float       VOICE_T_LATE_MS;      // 2 つ目の解析窓の中心 (VOICE_HARM_LATE の時刻)
extern const uint32_t    VOICE_HARM_TOTAL;
extern const VoiceMeta   voice_table[];
extern const int         VOICE_COUNT;
extern const uint16_t    piano_note_to_voice[88];
extern const uint16_t    gm_program_to_voice[128];
extern const uint16_t    gm_drum_to_voice[128];
extern const MultiSample multi_samples[];
extern const int         MULTI_SAMPLE_COUNT;

// 早い時点の倍音 (読んでいなければ NULL)
static inline const int16_t *voice_harm_ptr(uint16_t vi)
{
    return voice_bank_ptr ? voice_bank_ptr[vi] : (const int16_t *)0;
}

// 遅い時点の倍音 (harm の直後に同じ数だけ並んでいる)
static inline const int16_t *voice_harm_late_ptr(uint16_t vi)
{
    const int16_t *p = voice_harm_ptr(vi);
    return p ? p + voice_table[vi].nh + 1 : (const int16_t *)0;
}

static inline uint16_t voice_idx_from_drum(uint8_t note)
{
    return gm_drum_to_voice[note & 0x7F];
}

// MIDI ノート番号と GM プログラム番号から音色番号を選ぶ (元と同じ)
static inline uint16_t voice_idx_from_note(uint8_t midi_note, uint8_t prog)
{
    if (prog < 8 && midi_note >= 21 && midi_note <= 108)
        return piano_note_to_voice[midi_note - 21];
    for (int i = 0; i < MULTI_SAMPLE_COUNT; i++)
    {
        const MultiSample *m = &multi_samples[i];
        if (m->program == prog)
        {
            uint8_t n = midi_note;
            if (n < m->note_lo) n = m->note_lo;
            if (n > m->note_hi) n = m->note_hi;
            // DS 版で変更: 一番近いサンプル音色を使う (元は下側の音色を最大 stride−1 半音持ち上げていた)。
            // 1 音ごとに取った楽器 (stride 1) は元と同じ
            const uint8_t st = m->stride ? m->stride : 1;
            const uint16_t last = (uint16_t)((m->note_hi - m->note_lo) / st);
            uint16_t idx = (uint16_t)((n - m->note_lo + st / 2) / st);
            if (idx > last)
                idx = last;
            return (uint16_t)(m->base_voice + idx);
        }
    }
    return gm_program_to_voice[prog];
}
