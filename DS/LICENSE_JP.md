# ライセンス（iFFT MIDI DS）

[English](LICENSE.md) | 日本語

Copyright (c) 2026 ghostinkoma

この条件は、このリポジトリの `DS` フォルダ（Nintendo DS 版。ソース・音色データ・ROM・説明書を含む）に適用されます。

## 個人での利用

個人での非営利の利用（使う・改造する・再配布する）は**自由**です。
再配布するときは、この著作権表示とライセンス文を含めてください。

## 商用での利用

商用で利用する場合は、**事前に作者へ連絡してください**（GitHub の Issue などで）。
販売物への組み込み、有償の配布、営利目的のサービスや製品での利用などがこれにあたります。

## 無保証

このソフトウェアは「現状のまま」提供され、明示・黙示を問わず、いかなる保証もありません。
作者は、このソフトウェアの利用によって生じたいかなる損害についても責任を負いません。

## ほかの人が作ったもの

次のものは、それぞれの作者のライセンスに従います（上の条件より優先します）。

| もの | 場所 | ライセンス |
|---|---|---|
| 音色データの元の SoundFont: GeneralUser GS（S. Christian Collins） | `arm9/source/voices/voice_table.c`・`voice_extra.c`・`nitrofs/voices_harm.bin`（抽出したデータ） | GeneralUser GS のライセンス（<https://schristiancollins.com/generaluser.php>） |
| TinySoundFont（Bernhard Schelling） | `tools/gm_extract/src/third_party/tsf.h` | MIT License |
| stb_image の逆 DCT の計算（Sean Barrett ほか） | `arm9/source/jpeg_dec.arm.c` の `idct_block` | パブリックドメイン |
| 東雲フォント | `arm9/source/font/` | パブリックドメイン |
| BlocksDS（libnds ほか） | ビルド時にリンクされるライブラリ | 各ライブラリのライセンス |

リポジトリ直下の `License.md`（MIT License）は、元の RP2040 版などに適用されます。
