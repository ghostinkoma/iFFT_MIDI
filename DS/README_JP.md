# iFFT MIDI DS

[English](README.md) | 日本語

[iFFT_MIDI](https://github.com/ghostinkoma/iFFT_MIDI)（RP2040 用の iFFT 加算合成 GM 音源）を **Nintendo DS** へ移植・拡張したものです。
DS 単体（追加ハードウェアなし）で、SD カードに置いた MIDI ファイル（SMF）を演奏します。

- **ROM には MIDI 曲を 1 曲も入れていません。** 曲はすべて SD カード（melonDS では PC のフォルダ）から読みます。
- 曲と同じ名前の **JPEG 画像**を置くと、再生中に下画面へ表示します。
- 画面の表示は英語です（曲名・作曲者などは `SongList.txt` の文字のまま。日本語も表示できます）。
- **ROM のダウンロード**: [release/](release/README_JP.md)（いまの版は **0.9.0**。`release/iFFTMIDI_v0.9.0.nds`）。
- 詳しい作りと計測の記録は [docs/開発記録.md](docs/開発記録.md)、不具合と修正の一覧は [docs/バグ修正履歴.md](docs/バグ修正履歴.md) にあります
  （英語版: [docs/DevLog.md](docs/DevLog.md)、[docs/BugFixHistory.md](docs/BugFixHistory.md)）。

---

## 主な仕様

| 項目 | 仕様 |
|---|---|
| 方式 | iFFT 加算合成（2048 点の複素 iFFT、ホップ 1024、Hann 窓 50% 重ね合わせ）＋ ドラムは PCM |
| 同時発音数 | メロディ **128 音**（1 音あたり倍音最大 64 本）＋ ドラム **48 音**（ARM7 のソフトウェアミキサー） |
| 出力 | ステレオ 32728Hz。DS の 10 ビット出力を、誤差の繰り越し（ノイズシェーピング）で 11〜13 ビット相当に |
| ステレオ | CC10 のパンを音量差＋左右の時間差（端で ±0.5ms）で。パン指定のないピアノは鍵盤の位置で左右に広げる（イヤホン向き） |
| 音色 | GM 128 音色。全音色を半音ごとに個別の倍音データで持つ（計 8849 音色）。SoundFont（GeneralUser GS）から抽出 |
| ドラム | GM 標準キット 61 音（ノート 27〜87） |
| MIDI | SMF フォーマット 0 / 1、16 チャンネル（10ch がドラム）、最大 64 トラック、最大 128 曲 |
| 曲の大きさ | SD から少しずつ読みながら再生するので、上限はほぼなし（ブラック MIDI の Grains of Sand、20 万音も再生できる）。使うメモリは曲によらず約 0.6MB |
| 対応メッセージ | ノートオン / オフ、プログラムチェンジ、ピッチベンド（RPN 0 で幅変更）、CC7 / CC11 / CC10 / CC64 / CC120 / CC121 / CC123 |
| 時刻 | ドラムはサンプル単位。メロディはホップ（31.3ms）の途中から鳴り始め・離鍵できる |
| 自動音量 | あり（×1/8〜×6、先読みつき） |
| 画面 | 上: 降ってくるノーツと鍵盤 / 下: 曲名・作曲者（`SongList.txt`）・シークバー、またはカバー画像（JPEG） |
| シーク | 下画面のシークバーをタップすると、その位置から再生（音色・音量・ペダルなどはその時点の状態にそろえる） |

負荷（melonDS 1.1 での実測）: 128 音を同時に鳴らしても ARM9 は 1 ホップの約 70〜76%。1812 年（約 3 万音）で最大約 40%。

---

## 遊び方（melonDS）

### 1. melonDS の準備

[melonDS](https://melonds.kuribo64.net/)（1.0 以降、作者は 1.1 で確認）を用意します。DS モードで、BIOS なし（内蔵の FreeBIOS）で動きます。

**Config → Emu settings**

| タブ | 設定 | 値 | 理由 |
|---|---|---|---|
| CPU emulation | **Enable JIT recompiler** | **オン（推奨）** | オフだと、ノーツが急に増える重い場面でエミュレーターが実時間に追いつけず、音が「ぷつぷつ」途切れる（30 秒あたり 132 回 → JIT オンで 1 回） |
| DLDI | **Enable DLDI (for homebrew)** | オン | SD カードを使うため |
| DLDI | **Sync SD to folder** | オン、フォルダを指定 | このフォルダが SD カードのルートになる（下記） |

**Config → Audio settings**

| 設定 | 値 | 理由 |
|---|---|---|
| Interpolation | **None** | 補間すると、10 ビットの段の真ん中を狙う出力の効果が減る |
| Bit depth | **Auto** または **10-bit** | 実機と同じ 10 ビット出力（Auto は DS モードで 10 ビット） |

（任意）設定ファイル `melonDS.toml` の `TargetFPS` を `59.8261`（実機と同じ）にすると、音程のずれ（既定の 60.0 だと 0.28% 高い）がなくなります。

### 2. 曲と画像を置く（SD カードとして見えるフォルダ）

melonDS の「Sync SD to folder」で指定したフォルダが、DS からは SD カードのルートとして見えます。

```
（Sync SD to folder で指定したフォルダ）
├─ Bond.mid           ← 曲（*.mid / *.smf。サブフォルダ midi\ でもよい）
├─ Bond.jpg           ← 曲と同じ名前の JPEG（任意。.jpeg でもよい）。再生中に下画面へ表示
└─ SongList.txt       ← 曲名・作曲者など（任意。書式は下記）
```

- melonDS は**起動時**にこのフォルダから SD イメージを作り、**終了時**に書き戻します。曲や画像を足したら melonDS を起動し直してください。
- ファイル名に日本語や記号（`☆` `↓` など）を含んでも読めます。
- ROM ファイル（`iFFTMIDI.nds`）は、どこに置いても構いません（melonDS が SD のルートにも自動でコピーします）。

### 3. 起動

`File → Open ROM` で `iFFTMIDI.nds` を開くと、曲を順に再生します（最後の曲の次は先頭へ）。曲が 1 つもないときは DEMO モードで起動します。

### カバー画像（JPEG）

- 曲と**拡張子を除いて同じ名前**の `.jpg`（なければ `.jpeg`）を、曲と同じフォルダに置きます。大文字小文字は区別しません。
- 再生が始まると裏で少しずつ展開し（曲の頭の無音は増えません）、できあがると下画面の全体に表示します。
  縦横比を保って収め、余白は黒。上の暗い帯に曲名、下の暗い帯にシークバー・時間・状態を重ねます。
- 画像をタップすると、曲情報の画面（曲名・作曲者・ファイル名）と切り替わります。
- 対応: ベースライン JPEG（普通の JPEG）、カラー（4:4:4 / 4:2:2 / 4:2:0）・グレースケール、どんな大きさでも可（大きい画像は縮めて読む）。
- 非対応: **プログレッシブ JPEG**（画像は出ず、曲は普通に再生されます）。プログレッシブの画像は、画像ソフトで「ベースライン」として保存し直してください。
- 表示までの時間（melonDS）: 500×375 で約 1.5 秒、1280×720 で約 3.7 秒。

### 曲名の表示（`SongList.txt`）

元の iFFT_MIDI と同じ書式です。SD のルートに置いた `SongList.txt` が、ROM 内のものより優先されます。UTF-8（BOM の有無は問わない）。

```
; コメント
FilenameHash=Bond.mid                ← どの曲か（ファイル名。大文字小文字は区別しない）
Title="007 から\nジェームズ・ボンド"   ← 曲名。\n で改行。省略・NULL ならファイル名
Author="Monty Norman"                ← 作曲者。省略・NULL なら Unknown
Arranger="..."                       ← 編曲者。省略・NULL なら表示しない
```

曲順は `SongList.txt` に載った曲が先（載った順）、残りはファイル名順です。

---

## 実機で動かす

（作者は実機ではまだ確認していません。）

- **フラッシュカート**: `iFFTMIDI.nds` と MIDI ファイル（と JPEG）を SD カードにコピーします。曲は SD の**ルート直下**か **`/midi/`** に置きます。
  多くのカートのメニューは DLDI を自動で当てるので、そのまま起動できます。
- **DSi / 3DS（TWiLight Menu++ など）**: 本体の SD（`sd:/`）のルート直下か `/midi/` から読みます。

---

## 操作（カッコ内は melonDS の初期キー割り当て）

**MIDI モード**

| 操作 | 動作 |
|---|---|
| A（X キー） | 再生 / 停止（停止から再生すると曲頭から） |
| → / ← | 次 / 前の曲 |
| 下画面のシークバーをタップ | その位置から再生（止まっていても再生を始める） |
| 下画面のそれより上をタップ | カバー画像 ⇔ 曲情報 の切り替え（画像があるとき） |
| Y（A） / X（S） / R（W） / ↓ / ↑ | 聞き比べ用: 時間で変わる音色 (T) / ピアノの非調和性 (I) / 倍音を正確な位置に置く (P) / 打ち直し (S) / 位相を共通の時計で (F) のオン・オフ |
| SELECT（Backspace） | 下画面: 曲情報 ⇔ デバッグ表示 |
| デバッグ表示中に下画面の上 / 中 / 下の 1/3 をタップ | 自動音量 (G) / 誤差の繰り越し (N) / 時間差によるステレオ (W) のオン・オフ |
| L（Q） | DEMO モードへ |
| B（Z） | 最大負荷の表示をリセット |
| START（Enter） | 終了 |

**DEMO モード**: A 開始/停止、Y / R 音色、X 和音を重ねる（同時発音数テスト、最大 112 音）、L で MIDI モードへ。

下画面の最下行の `CPU34/47%` は ARM9 の負荷（今 / 最大）、`V12` は鳴っている音の数、その後ろの `T+I+…W+` は各機能のオン（+）・オフ（-）です。`Underrun n` と出たら合成が間に合わなかった回数です。

---

## ビルド（Windows / PowerShell）

### 必要なもの

| もの | 内容 |
|---|---|
| [MSYS2](https://www.msys2.org/) | make などの Unix 系ツール |
| [Wonderful Toolchain](https://wonderful.asie.pl/) + [BlocksDS](https://blocksds.skylyrac.net/)（作者は 1.25.0） | ARM 用 GCC と DS 用 SDK（libnds など）。インストール方法は BlocksDS の説明書の「Setup」を参照（`wf-pacman -S blocksds-toolchain`） |
| melonDS | 動作確認用（任意） |

### 手順

```powershell
# MSYS2 と melonDS の場所を指定（既定は作者の環境のパス）
$env:IFFTMIDI_MSYS2   = 'C:\msys64'
$env:IFFTMIDI_MELONDS = 'C:\melonDS\melonDS.exe'

cd DS
.\build.ps1          # ビルド → iFFTMIDI.nds ができる
.\run.ps1            # melonDS で起動
.\run.ps1 -Build     # ビルドしてから起動
.\build.ps1 clean    # 生成物を削除
```

`build.ps1` は MSYS2 の bash を呼び、`wf-env` を読み込んでから `make` を実行します。MSYS2 のシェルを自分で開く必要はありません。

### 音色データの作り直し（任意）

音色データ（`arm9/source/voices/voice_table.c`、`voice_extra.c`、`nitrofs/voices_harm.bin`）は生成済みのものが入っています。
作り直すときは SoundFont（GeneralUser GS）と Visual Studio の C++ コンパイラを用意して:

```powershell
cd DS\tools\gm_extract
.\make_voices.ps1 -Sf2 C:\path\to\GeneralUser-GS.sf2
```

---

## フォルダ構成

```
DS/
├─ README.md / README_JP.md      この説明（英語 / 日本語）
├─ LICENSE.md / LICENSE_JP.md    この DS 版のライセンス（個人利用は自由、商用は要連絡）
├─ release/             そのまま動かせる ROM（iFFTMIDI_v<版>.nds）、版ごとの説明、SHA256SUMS.txt
├─ docs/                開発記録・バグ修正履歴・検討メモ（英語版と日本語版）
├─ Makefile, Makefile.arm9, Makefile.arm7   BlocksDS の rom_arm9arm7 構成
├─ build.ps1, run.ps1   ビルドと起動
├─ arm9/source/         ARM9: iFFT 合成 (synth.arm.c)・MIDI (midi.c, player.c)・音声出力 (stream.c)・画面・JPEG (jpeg_dec.arm.c, cover.c)
├─ arm7/source/         ARM7: サウンド制御とドラムミキサー (drum_mix.arm.c)
├─ common/              ARM9 と ARM7 の共有定義
├─ nitrofs/             ROM に入るファイル（曲名一覧 SongList.txt、音色の倍音データ voices_harm.bin。曲は入れない）
└─ tools/
    ├─ gm_extract/      SoundFont → 音色データの抽出ツール（元の gm_voice_extract を改造）
    ├─ timing_test/     発音時刻の計測用スクリプト
    ├─ make_release.ps1 ROM をビルドし、版番号（arm9/source/version.h）つきで release/ に置く
    └─ make_publish.ps1 公開用の一式を作るスクリプト
```

---

## ライセンス・クレジット

この DS 版（`DS` フォルダ）の条件は [LICENSE_JP.md](LICENSE_JP.md)（英語: [LICENSE.md](LICENSE.md)）のとおりです。

- **個人での非営利の利用は自由**（使う・改造する・再配布する）。
- **商用で利用する場合は、事前に作者へ連絡してください**（GitHub の Issue などで）。

ほかの人が作ったものは、それぞれのライセンスに従います。

- 音色データ: [GeneralUser GS](https://schristiancollins.com/generaluser.php)（S. Christian Collins）から抽出。GeneralUser GS のライセンスに従います。
- `tools/gm_extract/src/third_party/tsf.h`: [TinySoundFont](https://github.com/schellingb/TinySoundFont)（MIT License）。
- JPEG の逆 DCT（`jpeg_dec.arm.c` の `idct_block`）: [stb_image](https://github.com/nothings/stb)（パブリックドメイン）と同じ整数の計算。
- フォント: 東雲フォント（パブリックドメイン。元リポジトリからコピー）。
- DS 用 SDK: [BlocksDS](https://github.com/blocksds/sdk)（libnds ほか。各ライブラリのライセンスに従う）。
- MIDI 曲・画像は含みません。各自で用意してください。
