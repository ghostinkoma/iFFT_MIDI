// notes_view - 上画面のノーツ表示 (元 iFFT_MIDI.ino の draw_notes の DS 版)
//
// 元と同じ動き:
//   ・1.5 秒先までのノーツを縦の棒で描き、発音の瞬間に棒の下端が判定線に届く
//   ・棒の長さ = 音の長さ (最低 2px)。ドラム (10ch) は描かない。範囲は A0〜C8 の 88 鍵
// DS での追加:
//   ・鍵盤の並び (白鍵 4px、黒鍵の音は細い棒)、チャンネルごとの色
//   ・画面下に鍵盤を描き、鳴っている鍵を光らせる (シンセの状態から取るので DEMO でも動く)
//
// 描き方: 毎フレーム全部を描き直すと重い (約 40 万サイクル) ので、ノーツの絵はハードウェアで
//   下へスクロールさせ、画面の上から新しく入ってくる数ライン (時間で言えば数十 ms 分) だけを描く。
#pragma once
#include <stdbool.h>
#include <stdint.h>

void notes_view_init(void);
// VBlank の直後に毎フレーム呼ぶ。show_roll=false なら降ってくるノーツは描かない (DEMO など)
void notes_view_update(bool show_roll);
