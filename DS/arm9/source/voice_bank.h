// voice_bank.h - 音色の倍音データを ROM のファイルから曲ごとに読む (DS 版で追加)
//
// ・倍音データ (早い時点 harm と遅い時点 late) は nitrofs/voices_harm.bin に入っている
//   (tools/gm_extract/make_voices.ps1 が作る)。全楽器を 1 音ごとに取ると数 MB になり、
//   DS のメインRAM (4MB) には全部載らないので、曲で使う楽器 (GM プログラム) の分だけ RAM に読む。
// ・ピアノ (プログラム 0〜7) は常に読む。読んでいない楽器の音はピアノで鳴らす (synth_note_on)。
// ・読み直す前に、鳴っている音はすべて止めること (古いデータを指しているため)。
#pragma once
#include <stdbool.h>
#include <stdint.h>

// 音色ごとの倍音データの先頭 (読んでいなければ NULL)。harm[0..nh] の後ろに late[0..nh] が続く
extern const int16_t **voice_bank_ptr;

// used[p] が 0 以外の GM プログラムを読む (前に読んだ分は捨てる)。足りなければピアノだけにする
// 起動時に 1 回 (曲を読む前に)。音色ごとの表をヒープの下の方に置き、曲の読み込みで断片化しないようにする
bool voice_bank_init(void);
bool voice_bank_load(const uint8_t used[128]);
void voice_bank_free(void);
uint32_t voice_bank_bytes(void);       // いま RAM に読んでいる量 (バイト)
const char *voice_bank_error(void);    // 失敗の理由 (なければ "")
