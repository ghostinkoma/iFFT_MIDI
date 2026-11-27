// drum_mix.arm.c - ARM7 で動くドラムのソフトウェアミキサー
// 元: ghostinkoma/iFFT_MIDI drum_engine.cpp (MIT License)。
//   補間・音量・ボイス割り当て・発音の遅れは元と同じ計算。
//   IMA-ADPCM の展開だけは起動時に ARM9 が済ませた PCM を読む (値は元と同じ。drum_shared.h 参照)。
// ARM モードでコンパイル (*.arm.c) して ARM7 の WRAM で動かす。
#include <nds.h>
#include <string.h>

#include "drum_mix.h"

typedef struct
{
    uint8_t  used;
    uint8_t  midi_note;
    uint32_t age;
    const int16_t *pcm;      // このボイスの PCM の先頭
    uint32_t length;
    uint32_t pos_src;        // 次に読む PCM の位置
    int16_t  cur, nxt;
    uint32_t phase;
    uint32_t phase_inc;
    int16_t  vel;
    int32_t  delay_remain;
} drum_voice_t;

static drum_voice_t g_v[DRUM_VOICES];
static uint32_t g_age_counter;
static const int16_t *g_pcm;
static const uint32_t *g_pcm_off;
static const DrumSample *g_map;

void drum_mix_init(const int16_t *pcm, const uint32_t *pcm_off, const DrumSample *map)
{
    g_pcm = pcm;
    g_pcm_off = pcm_off;
    g_map = map;
    drum_mix_reset();
}

void drum_mix_reset(void)
{
    memset(g_v, 0, sizeof(g_v));
    g_age_counter = 0;
}

int drum_mix_active_count(void)
{
    int n = 0;
    for (int i = 0; i < DRUM_VOICES; i++)
        if (g_v[i].used)
            n++;
    return n;
}

void drum_mix_note_on(uint8_t midi_note, uint8_t velocity, uint16_t offset)
{
    if (!g_map || midi_note >= 128)
        return;
    const DrumSample *d = &g_map[midi_note];
    if (!d->used || d->length == 0)
        return;

    int slot = -1;

    // 同じノートが上限まで鳴っていたら、その中で一番古いものを置き換える
    int same_count = 0, oldest_same_slot = -1;
    uint32_t oldest_age = 0xFFFFFFFFu;
    for (int i = 0; i < DRUM_VOICES; i++)
    {
        if (g_v[i].used && g_v[i].midi_note == midi_note)
        {
            same_count++;
            if (g_v[i].age < oldest_age)
            {
                oldest_age = g_v[i].age;
                oldest_same_slot = i;
            }
        }
    }
    if (same_count >= DRUM_POLYPHONY_PER_NOTE)
        slot = oldest_same_slot;

    if (slot < 0)
        for (int i = 0; i < DRUM_VOICES; i++)
            if (!g_v[i].used)
            {
                slot = i;
                break;
            }

    // 空きがなければ「一番最後まで鳴り進んだ」ボイスを置き換える
    if (slot < 0)
    {
        uint32_t best = 0;
        slot = 0;
        for (int i = 0; i < DRUM_VOICES; i++)
        {
            uint32_t r = (uint32_t)(((uint64_t)g_v[i].pos_src * 1024) /
                                    (g_v[i].length ? g_v[i].length : 1));
            if (r > best)
            {
                best = r;
                slot = i;
            }
        }
    }

    drum_voice_t *v = &g_v[slot];
    v->used = 1;
    v->midi_note = midi_note;
    v->age = ++g_age_counter;
    v->pcm = g_pcm + g_pcm_off[midi_note];
    v->length = d->length;
    v->phase = 0;
    v->phase_inc = (uint32_t)(((uint64_t)DRUM_SAMPLE_RATE << 16) / (uint32_t)DRUM_OUT_RATE);
    v->vel = velocity;
    v->delay_remain = DRUM_LATENCY_OFFSET + (offset < DRUM_HOP ? offset : DRUM_HOP - 1);

    // 元: cur = 1 個目、nxt = 2 個目 (1 個しかなければ cur と同じ)
    v->cur = v->pcm[0];
    v->pos_src = 1;
    if (v->length >= 2)
    {
        v->nxt = v->pcm[1];
        v->pos_src = 2;
    }
    else
    {
        v->nxt = v->cur;
    }
}

// out[samples] に加算する (呼ぶ側で 0 クリアしておく)
void drum_mix_render(int32_t *out, int samples)
{
    for (int vi = 0; vi < DRUM_VOICES; vi++)
    {
        drum_voice_t *v = &g_v[vi];
        if (!v->used)
            continue;

        int j = 0;
        // 発音までの遅れ (Hann 窓の中心合わせ) をまとめて消化
        if (v->delay_remain > 0)
        {
            int skip = v->delay_remain < samples ? v->delay_remain : samples;
            v->delay_remain -= skip;
            j = skip;
        }

        // 1 ボイス分の状態をレジスタに載せて回す (ARM7 は遅いので構造体の読み書きを減らす)
        uint32_t phase = v->phase;
        const uint32_t inc = v->phase_inc;
        int32_t cur = v->cur, nxt = v->nxt;
        const int32_t vel = v->vel;
        const int16_t *pcm = v->pcm;
        uint32_t pos = v->pos_src;
        const uint32_t len = v->length;
        for (; j < samples; j++)
        {
            uint32_t frac = phase & 0xFFFFu;
            int32_t s = cur * (int32_t)(0x10000u - frac) + nxt * (int32_t)frac;
            s >>= 16;
            s = (s * vel) >> 7;
            // 元は 64bit 積。|s| < 32768 なので 32bit 積でも桁あふれせず、結果は同じ
            s = (s * DRUM_MIX_GAIN_Q15) >> 15;
            out[j] += s;
            phase += inc;
            // 22050 < 出力レートなので、1 出力サンプルで進む元サンプルは 0 か 1 個
            if (phase >= 0x10000u)
            {
                phase -= 0x10000u;
                cur = nxt;
                if (pos >= len)
                {
                    v->used = 0;
                    goto next_voice;
                }
                nxt = pcm[pos++];
            }
        }
        v->phase = phase;
        v->cur = (int16_t)cur;
        v->nxt = (int16_t)nxt;
        v->pos_src = pos;
    next_voice:;
    }
}
