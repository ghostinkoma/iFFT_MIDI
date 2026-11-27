// drum - ARM9 側のドラム窓口 (実際のミックスは ARM7。仕組みは common/drum_shared.h)
//
// 1 ホップの流れ:
//   (ホップ h の合成中に、次のホップ h+1 のドラムを頼んでおく = 1 ホップ先読み)
//   drum_note_on()   … ホップ h+1 のノートオンを溜める (MIDI 10ch。player / demo が先読みで呼ぶ)
//   drum_begin_hop() … ホップ h の合成が終わったら、溜めたノートオンを ARM7 に渡して h+1 のミックスを頼む
//   (ARM7 は次の合成まで丸 1 ホップかけてミックスできる)
//   drum_finish_hop() … ホップ h+1 の合成の iFFT の後で完了を待ち、1024 サンプル分の結果を返す (synth が足す)
#pragma once
#include <stdbool.h>
#include <stdint.h>

bool drum_init(void);            // ARM7 と接続。応答がなければ false (ドラムなしで動く)
// offset: そのホップの頭からの位置 (サンプル、0〜1023)。ARM7 がその分遅らせて鳴らす (MIDI の時刻どおり)
void drum_note_on(uint8_t note, uint8_t vel, uint16_t offset);
void drum_reset(void);           // 鳴っているドラムを次のホップで全部止める
void drum_begin_hop(uint32_t hop);
const volatile int32_t *drum_finish_hop(void);   // ARM7 が応答しなければ NULL

typedef struct
{
    bool     ok;                 // ARM7 と接続できている
    uint32_t active_voices;
    uint32_t arm7_cycles;        // 直近ホップのミックスにかかった ARM7 サイクル
    uint32_t arm7_cycles_max;
    uint32_t voices_max;         // 同時に鳴ったボイス数の最大
    uint32_t pcm_bytes;          // 展開した PCM の大きさ
    uint32_t timeouts;
    uint32_t dropped;            // 1 ホップに DRUM_MAX_EVENTS を超えて捨てたノートオン
} drum_status_t;

void drum_get_status(drum_status_t *st);

// 音声ストリームの左右 2 チャンネルを ARM7 で同時に鳴らし始める / 止める (ARM7 と同じ FIFO を使うのでここに置く)。
// drum_init() が成功していないと false (呼ぶ側で soundPlaySample に切り替える)
bool arm7_stream_start(const int16_t *l, const int16_t *r, uint32_t bytes, uint16_t timer);
void arm7_stream_stop(void);
void drum_reset_max(void);
