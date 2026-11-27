// version - iFFT MIDI DS のバージョン番号 (ここだけで決める)
//
// 番号の付け方: 0.機能.修正 (1.0.0 未満は開発中)。
//   大きな機能を足したら真ん中、不具合の修正だけなら最後を上げる。1.0.0 は実機での動作を確かめてから。
// この番号は、画面 (起動時とデバッグ表示)・ROM のバナー (Makefile が読む)・配布ファイル名 (tools/make_publish.ps1 が読む) に使う。
#pragma once

#define IFFTMIDI_VERSION "0.9.0"
