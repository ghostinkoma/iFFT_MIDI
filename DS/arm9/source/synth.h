// synth - iFFT パレット合成 (元リポジトリ palette_synth.cpp の DS 版)
//
// 1 ホップごとに
//   1. 鳴っているノートの倍音を FFT の bin に置く (paint)
//   2. 共役対称にして ifft_fast で時間波形へ
//   3. Hann 窓 + 50% オーバーラップ加算 + ソフトクリップ → 16bit PCM
// を行う。2 と 3 は元の ps_render_block と同じ計算 (同じ丸め)。
//
// 元との違い:
//   - エンベロープ・周波数→bin 変換を固定小数点にした。pow/exp は起動時に表へ
//     (ノートごと・音色ごと) 計算しておき、ノートオン以降は整数演算だけ
//   - 時刻はミリ秒ではなく「ホップ番号」で扱う (end_hop)
//   - ADPCM ドラムは ARM7 がミックスし、synth_set_mix_source() で渡された結果を足す
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define SYNTH_MAX_POLY 128

void synth_init(void);

// voice_idx: voice_idx_from_note() で選んだ音色番号
// end_hop  : このホップ番号に達したら離鍵扱い (打楽器カテゴリは無視して鳴らし切る)
void synth_note_on(uint8_t midi, uint8_t vel, uint16_t voice_idx, uint8_t channel, uint32_t end_hop);
// 次の synth_note_on / synth_note_off / synth_set_sustain が、そのホップの頭から何サンプル目のイベントか (0〜1023)。
// 発音と離鍵の時刻を MIDI どおりにする (DS 版で追加)。1 回使うと 0 に戻る
void synth_set_event_offset(uint16_t offset);
void synth_note_off(uint8_t midi, uint8_t channel);
void synth_all_off(void);

// ---- チャンネルの状態 (DS 版で追加。元は CC・ピッチベンドを使わない) ----
// 次のホップの合成から反映される (1 ホップ = 42.7ms 単位)
void synth_reset_channels(void);                          // 音量 1.0、ペダルなし、ベンドなし
void synth_set_channel_gain(uint8_t ch, int32_t gain_q15); // 32768 = 1.0 (CC7 × CC11 から計算したもの)
void synth_set_sustain(uint8_t ch, bool on);              // CC64。離すとペダルで伸ばしていた音を離鍵
void synth_set_pitch_bend(uint8_t ch, int32_t cents);     // ピッチベンド (セント)
void synth_channel_off(uint8_t ch, bool immediately);     // CC120 (true: すぐ消す) / CC123 (false: 離鍵)
void synth_set_pan(uint8_t ch, uint8_t pan);              // CC10 (0 = 左、64 = 中央、127 = 右)
void synth_set_mix_pan(uint8_t pan);                      // 足し込む波形 (ドラム) のパン

// 聞き比べ用 (DS 版): 時間で変わる音色 (遅い時点のスペクトル) / ピアノの非調和性 の有効・無効
void synth_set_features(bool late, bool inharm);
void synth_get_features(bool *late, bool *inharm);
// 倍音を正確な (小数の) bin 位置に置く (既定 true)。false で元の「一番近い bin」方式
void synth_set_exact_placement(bool on);
bool synth_exact_placement(void);
bool synth_exact_placement_degraded(void);   // 重すぎて一時的に一番近い bin に置いている
// 倍音の位相を共通の時計 (周波数 × 時刻) で決める (既定 true)。false で元の「打鍵ごとにランダム」。
// 同じ周波数の倍音 (オクターブの重なりなど) が打ち消し合わなくなる。新しく鳴らす音から効く
void synth_set_phase_lock(bool on);
bool synth_phase_lock(void);
// 同じ音の打ち直しを新しい打鍵として鳴らす (既定 true)。false で元の再トリガー (同じ枠・位相のまま音量を戻す)
void synth_set_restrike(bool on);
bool synth_restrike(void);

// 1 ホップ (1024 サンプル) 分を左右それぞれに作る。stream_render_fn として使える
// (DS 版: 複素 iFFT の 実部 = 左、虚部 = 右 で、iFFT 1 回のままステレオにしている)
void synth_render(int16_t *out_l, int16_t *out_r, uint32_t hop_index);

// 窓掛けの段 (ソフトクリップの前) で足し込む時間波形を返す関数を登録する (ドラム用)。
// iFFT の後に呼ばれ、1024 サンプルの配列か NULL (足さない) を返す。
typedef const volatile int32_t *(*synth_mix_source_fn)(void);
void synth_set_mix_source(synth_mix_source_fn fn);

int  synth_active_notes(void);
// 鍵盤表示用: 打鍵中 (離鍵前) の音について、key_ch[音高] にチャンネルのビットを立てる
void synth_key_channels(uint16_t key_ch[128]);
int  synth_active_harmonics(void);   // 直近ホップで bin に置いた倍音の数
// 音量の確認用: ソフトクリップ前のピーク (直近ホップ / 最大) と、ソフトクリップ (24000 超) にかかった割合 (‰)
void synth_get_levels(int32_t *peak, int32_t *peak_max, uint32_t *clip_permille);
void synth_reset_levels(void);

// 自動音量 (DS の 10 ビット出力で小さい曲が雑音に埋もれないよう、全体の音量を自動で上げ下げする)。既定はオン
void    synth_set_agc(bool on);
bool    synth_agc(void);
int32_t synth_agc_gain(void);   // いまの倍率 (4096 = 1 倍)
// 10 ビット出力の端数を次のサンプルに繰り越す (誤差拡散。聞こえやすい帯域で 11 ビット以上相当)。既定はオン。
// オンのとき出力のサンプルは、DS のミキサー (音量 127、パン 0 / 127、マスター 127) を通ると
// ちょうど狙った 10 ビットの段になる値になっている
void    synth_set_noise_shaping(bool on);
bool    synth_noise_shaping(void);

// 時間差によるステレオ (DS 版で追加。既定オン): パン (CC10) に左右の到達時間の差を足し (端で ±0.5ms)、
// パンが中央のチャンネルのピアノ系は鍵盤の位置で広げる (A0 左〜C8 右、±0.25ms)。新しい音も鳴っている音もすぐ効く
void    synth_set_stereo_itd(bool on);
bool    synth_stereo_itd(void);

// 同時発音 (128 枠) が埋まって音を置き換えた回数、そのうち押されている (離鍵前の) 音を止めた回数、
// 一度も鳴っていない音を置き換えた回数 (デバッグ表示用)
void    synth_steal_stats(uint32_t *steals, uint32_t *held, uint32_t *lost);
void synth_get_side_peaks(int32_t *left, int32_t *right);   // 左右それぞれの最大値 (リセットまで)
// 直近ホップの内訳 (ARM9 サイクル)。wait は足し込む波形 (ドラム) の完了待ち
void synth_last_profile(uint32_t *paint_cyc, uint32_t *ifft_cyc, uint32_t *wait_cyc, uint32_t *post_cyc);
