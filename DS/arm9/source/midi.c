// midi.c - 説明は midi.h を参照
// 解析の規則は元リポジトリ midi_player.cpp (MIT License, ghostinkoma) に合わせている:
//   - 既定テンポ 500000us/4 分音符 (120BPM)、division 0 は 96 とみなす
//   - FF 51 (テンポ) を全トラックから集める、FF 2F でトラック終了
//   - F0 / F7 (SysEx) は読み飛ばす、ランニングステータス対応
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "midi.h"
#include "stream.h"   // STREAM_RATE

#define MIDI_MAX_TRACKS 64   // 元は 24。RAM に余裕があるので広げた

static const char *err_msg = "";

const char *midi_error(void)
{
    return err_msg;
}

// ---- ロード中だけ使う中間イベント ----
//   tick と出現順 (seq) で並べ替える。data は status|d1<<8|d2<<16、テンポは 0xFF|us<<8
typedef struct
{
    uint32_t tick;
    uint32_t seq;
    uint32_t data;
} raw_event_t;

typedef struct
{
    const uint8_t *p;
    const uint8_t *end;
} reader_t;

static uint32_t rd_varlen(reader_t *r)
{
    uint32_t v = 0;
    for (int i = 0; i < 4 && r->p < r->end; i++)
    {
        uint8_t c = *r->p++;
        v = (v << 7) | (c & 0x7F);
        if (!(c & 0x80))
            break;
    }
    return v;
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

// 1 トラックを走査し、残すイベントを out に書く (out == NULL なら数えるだけ)
static uint32_t scan_track(const uint8_t *data, uint32_t len, raw_event_t *out, uint32_t *seq)
{
    reader_t r = { data, data + len };
    uint32_t tick = 0, n = 0;
    uint8_t running = 0;

    while (r.p < r.end)
    {
        tick += rd_varlen(&r);
        if (r.p >= r.end)
            break;
        uint8_t status;
        if (*r.p & 0x80)
        {
            status = *r.p++;
            if (status < 0xF0)
                running = status;   // ランニングステータスはチャンネルメッセージのみ
        }
        else
        {
            status = running;
            if (!status)
                break;              // 壊れたデータ
        }

        if (status == 0xFF)
        {
            if (r.p >= r.end)
                break;
            uint8_t type = *r.p++;
            uint32_t mlen = rd_varlen(&r);
            if (type == 0x2F)
                break;              // End of Track
            if (type == 0x51 && mlen == 3 && r.p + 3 <= r.end)
            {
                uint32_t us = ((uint32_t)r.p[0] << 16) | ((uint32_t)r.p[1] << 8) | r.p[2];
                if (out)
                    out[n] = (raw_event_t){ tick, (*seq)++, 0xFFu | (us << 8) };
                n++;
            }
            r.p += mlen;
        }
        else if (status == 0xF0 || status == 0xF7)
        {
            uint32_t slen = rd_varlen(&r);
            r.p += slen;
        }
        else if (status >= 0x80 && status < 0xF0)
        {
            uint8_t type = status & 0xF0;
            uint8_t d1 = 0, d2 = 0;
            if (type == 0xC0 || type == 0xD0)
            {
                if (r.p >= r.end) break;
                d1 = *r.p++;
            }
            else
            {
                if (r.p + 2 > r.end) break;
                d1 = r.p[0];
                d2 = r.p[1];
                r.p += 2;
            }
            // 元は Note On/Off と Program Change のみ。DS 版はコントロールチェンジとピッチベンドも残す
            if (type == 0x80 || type == 0x90 || type == 0xC0 || type == 0xB0 || type == 0xE0)
            {
                if (out)
                    out[n] = (raw_event_t){ tick, (*seq)++,
                                            status | ((uint32_t)d1 << 8) | ((uint32_t)d2 << 16) };
                n++;
            }
        }
        else
        {
            break;                  // SMF に現れないはずのバイト
        }
    }
    return n;
}

static int cmp_raw(const void *a, const void *b)
{
    const raw_event_t *x = a, *y = b;
    if (x->tick != y->tick)
        return x->tick < y->tick ? -1 : 1;
    return x->seq < y->seq ? -1 : (x->seq > y->seq);
}

// ノーツ表示用の音符リストを作る。
// Note Off は「同じチャンネル・同じ音高でまだ閉じていない、一番新しい音」に対応させる (元の player と同じ)。
// 閉じないまま曲が終わった音は曲の終わりまで。
static bool build_notes(midi_song_t *song)
{
    midi_note_t *notes = malloc(sizeof(midi_note_t) * (song->note_ons ? song->note_ons : 1));
    if (!notes)
        return false;

    // open[ch][note] = 閉じていない音のスタックの先頭 (-1 = なし)。next[] で前の音につなぐ
    static int32_t open_top[16][128];
    int32_t *prev = malloc(sizeof(int32_t) * (song->note_ons ? song->note_ons : 1));
    if (!prev)
    {
        free(notes);
        return false;
    }
    memset(open_top, 0xFF, sizeof(open_top));

    uint32_t n = 0;
    for (uint32_t i = 0; i < song->count; i++)
    {
        const midi_event_t *e = &song->ev[i];
        uint8_t type = e->status & 0xF0, ch = e->status & 0x0F;
        if (type == 0x90 && e->d2 > 0)
        {
            if (n >= song->note_ons)
                break;
            notes[n] = (midi_note_t){ e->sample, song->length_samples, e->d1, ch, e->d2, 0 };
            prev[n] = open_top[ch][e->d1];
            open_top[ch][e->d1] = (int32_t)n;
            n++;
        }
        else if (type == 0x80 || type == 0x90)
        {
            int32_t top = open_top[ch][e->d1];
            if (top >= 0)
            {
                notes[top].end = e->sample;
                open_top[ch][e->d1] = prev[top];
            }
        }
    }
    free(prev);

    uint32_t max_len = 0;
    for (uint32_t i = 0; i < n; i++)
    {
        if (notes[i].end < notes[i].start)
            notes[i].end = notes[i].start;
        uint32_t len = notes[i].end - notes[i].start;
        if (len > max_len)
            max_len = len;
    }
    song->notes = notes;
    song->note_count = n;
    song->max_note_len = max_len;
    return true;
}

bool midi_load(midi_song_t *song, const char *path)
{
    memset(song, 0, sizeof(*song));

    FILE *f = fopen(path, "rb");
    if (!f)
    {
        err_msg = "cannot open";
        return false;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 14)
    {
        fclose(f);
        err_msg = "too small";
        return false;
    }
    uint8_t *buf = malloc(size);
    if (!buf)
    {
        fclose(f);
        err_msg = "out of memory (file)";
        return false;
    }
    size_t got = fread(buf, 1, size, f);
    fclose(f);
    if ((long)got != size)
    {
        free(buf);
        err_msg = "read error";
        return false;
    }
    song->file_size = size;

    // ---- ヘッダ ----
    if (memcmp(buf, "MThd", 4) != 0)
    {
        free(buf);
        err_msg = "not a MIDI file";
        return false;
    }
    uint32_t hlen = be32(buf + 4);
    uint16_t ntrk = be16(buf + 10);
    uint16_t tpb = be16(buf + 12);
    if (tpb & 0x8000)
    {
        free(buf);
        err_msg = "SMPTE time not supported";
        return false;
    }
    if (tpb == 0)
        tpb = 96;
    if (ntrk > MIDI_MAX_TRACKS)
        ntrk = MIDI_MAX_TRACKS;

    // ---- トラックの位置を調べる ----
    const uint8_t *trk_data[MIDI_MAX_TRACKS];
    uint32_t trk_len[MIDI_MAX_TRACKS];
    int tracks = 0;
    long pos = 8 + hlen;
    while (tracks < ntrk && pos + 8 <= size)
    {
        uint32_t clen = be32(buf + pos + 4);
        if (pos + 8 + (long)clen > size)
            clen = size - pos - 8;   // 末尾が欠けているファイルも読めるだけ読む
        if (memcmp(buf + pos, "MTrk", 4) == 0)
        {
            trk_data[tracks] = buf + pos + 8;
            trk_len[tracks] = clen;
            tracks++;
        }
        pos += 8 + clen;
    }

    // ---- 1 回目: 数える / 2 回目: 書く ----
    uint32_t total = 0, seq = 0;
    for (int t = 0; t < tracks; t++)
        total += scan_track(trk_data[t], trk_len[t], NULL, &seq);

    raw_event_t *raw = malloc(sizeof(raw_event_t) * (total ? total : 1));
    if (!raw)
    {
        free(buf);
        err_msg = "out of memory (events)";
        return false;
    }
    uint32_t n = 0;
    seq = 0;
    for (int t = 0; t < tracks; t++)
        n += scan_track(trk_data[t], trk_len[t], raw + n, &seq);
    free(buf);

    // tick 順 (同じ tick はトラック順・出現順) に並べる
    qsort(raw, n, sizeof(raw_event_t), cmp_raw);

    // ---- テンポを反映してサンプル位置に換算 ----
    // 経過時間 = Σ(Δtick × テンポ[us]) / tpb。サンプル = 経過[us] × STREAM_RATE / 1e6
    // DS 版で変更: 変換後のイベント (8 バイト) は、変換前 (12 バイト) と同じ領域に前から詰めて書く。
    // 別に確保すると、大きな曲 (1812 年: 約 50 万バイト) で領域が 2 つ要り、ほかの曲の後に読み直すと
    // メモリが断片化していて確保できなかった。ev[k] (k ≤ i) は raw[i] を読んでから書き、raw[i+1] 以降には届かない
    // (8k + 8 ≤ 12i + 12)。最後に realloc で縮める。
    _Static_assert(sizeof(midi_event_t) <= sizeof(raw_event_t), "in-place conversion needs smaller events");
    midi_event_t *ev = (midi_event_t *)raw;

    uint64_t acc = 0;              // Σ Δtick × us_per_qn
    uint32_t tempo = 500000, prev_tick = 0, k = 0;
    const uint64_t denom = (uint64_t)tpb * 1000000ull;
    for (uint32_t i = 0; i < n; i++)
    {
        const uint32_t tick = raw[i].tick;
        uint32_t d = raw[i].data;
        acc += (uint64_t)(tick - prev_tick) * tempo;
        prev_tick = tick;
        if ((d & 0xFF) == 0xFF)
        {
            tempo = d >> 8;
            if (!tempo)
                tempo = 500000;
            song->tempo_changes++;
            continue;
        }
        midi_event_t ne;
        ne.sample = (uint32_t)(acc * STREAM_RATE / denom);
        ne.status = d & 0xFF;
        ne.d1 = (d >> 8) & 0x7F;
        ne.d2 = (d >> 16) & 0x7F;
        ne.pad = 0;
        midi_event_t *e = &ev[k++];
        *e = ne;
        if ((e->status & 0xF0) == 0x90 && e->d2)
            song->note_ons++;
        else if ((e->status & 0xF0) == 0xB0)
        {
            if (e->d1 == 7 || e->d1 == 11)
                song->cc_volume++;
            else if (e->d1 == 64)
                song->cc_sustain++;
        }
        else if ((e->status & 0xF0) == 0xE0)
            song->bends++;
    }
    // 変換後の大きさに縮める (縮めるだけなので失敗しても元の領域のまま使える)
    midi_event_t *shrunk = realloc(ev, sizeof(midi_event_t) * (k ? k : 1));
    if (shrunk)
        ev = shrunk;

    song->ev = ev;
    song->count = k;
    song->length_samples = k ? ev[k - 1].sample : 0;
    song->tracks = tracks;
    song->tpb = tpb;

    if (!build_notes(song))
    {
        free(song->ev);
        memset(song, 0, sizeof(*song));
        err_msg = "out of memory (notes)";
        return false;
    }
    err_msg = "";
    return true;
}

void midi_free(midi_song_t *song)
{
    free(song->ev);
    free(song->notes);
    memset(song, 0, sizeof(*song));
}
