# iFFT MIDI DS — 配布用 ROM

[English](README.md) | 日本語

そのまま動かせる iFFT MIDI DS の ROM です。`.nds` ファイルを落として、melonDS か、フラッシュカートを挿した DS で起動してください。
詳しくは [本体の README](../README_JP.md) を見てください。

| 版 | 日付 | ファイル | 内容 |
|---|---|---|---|
| **0.9.0** | 2026-11-28 | [iFFTMIDI_v0.9.0.nds](iFFTMIDI_v0.9.0.nds) | 最初の公開版 |

チェックサム（SHA-256）は [SHA256SUMS.txt](SHA256SUMS.txt) にあります。Windows なら `Get-FileHash iFFTMIDI_v0.9.0.nds` で確かめられます。

## 版番号について

`0.機能.修正` です。1.0.0 未満は開発中で、大きな機能を足したら真ん中、修正だけなら最後を上げます。
1.0.0 は、実機で動くことを確かめてからにします。

## 必要なもの

- **MIDI 曲は入っていません。** 自分の `.mid` を SD カード（melonDS では PC のフォルダ）に置いてください。
- melonDS 1.0 以降（作者は 1.1 で確認）、またはフラッシュカートか TWiLight Menu++ が使える DS / DSi / 3DS（実機は未確認）。

## すぐに試す（melonDS）

1. **Config → Emu settings**: CPU emulation タブで **Enable JIT recompiler** をオン。DLDI タブで **Enable DLDI** と **Sync SD to folder** をオンにして、フォルダを選ぶ。
2. **Config → Audio settings**: Interpolation は **None**、Bit depth は **Auto** か **10-bit**。
3. そのフォルダに `.mid` を置く（曲名用の `SongList.txt`、カバー画像用に曲と同じ名前の `.jpg` も置ける）。
4. `File → Open ROM` → `iFFTMIDI_v0.9.0.nds`。ファイルを足したら melonDS を起動し直す。

## 0.9.0（2026-11-28）— 最初の公開版

- iFFT 加算合成の GM 音源: メロディ 128 音 + ドラム 48 音、ステレオ 32728Hz、GM 128 音色すべてを半音ごとの倍音データで（GeneralUser GS から抽出）。
- SMF フォーマット 0 / 1 を **SD から読みながら再生**するので、ブラック MIDI のような大きな曲も鳴る（確認: Grains of Sand、20.5 万音）。
- CC7 / CC11 / CC10 / CC64、ピッチベンド（RPN 0）、ドラムはサンプル単位の時刻、メロディはホップの途中の発音・離鍵。
- 自動音量と誤差の繰り越し（DS の 10 ビット出力で 11〜13 ビット相当）、時間差によるステレオ。
- 上画面: 降ってくるノーツと鍵盤。下画面: 曲名・作曲者（`SongList.txt`）、シークバー（タップでその位置へ）、曲と同じ名前の JPEG のカバー画像。
- 画面の表示は英語（`SongList.txt` の曲名は日本語でもよい）。

### 分かっている制限

- 実機ではまだ確認していない。
- 1 曲 64 トラック、128 曲まで。A0 より低い音は鳴らさない。
- プログレッシブ JPEG のカバー画像は非対応（ベースラインで保存し直す）。
- シークは曲を頭から読み直すので、とても大きな曲では時間がかかる（その間は無音）。

## ライセンス

個人での非営利の利用は自由、商用で使う場合は事前に作者へ連絡してください。詳しくは [LICENSE_JP.md](../LICENSE_JP.md)。
音色データは GeneralUser GS（S. Christian Collins）から抽出したもので、そのライセンスに従います。
