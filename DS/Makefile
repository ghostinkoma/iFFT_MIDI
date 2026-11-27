# iFFT MIDI DS - トップレベル Makefile
# BlocksDS 標準の ARM9 + ARM7 独自コード構成 (rom_arm9arm7) を利用する。
# ビルドは build.ps1 から実行する (wf-env で BLOCKSDS 等が設定される)。

BLOCKSDS	?= /opt/wonderful/thirdparty/blocksds/core

# バージョン番号は arm9/source/version.h の IFFTMIDI_VERSION から読む (バナーに出す)
VERSION		:= $(shell sed -n 's/^\#define IFFTMIDI_VERSION "\(.*\)"/\1/p' arm9/source/version.h)

NAME		:= iFFTMIDI
GAME_TITLE	:= iFFT MIDI DS
GAME_SUBTITLE	:= iFFT additive GM synth v$(VERSION)
GAME_AUTHOR	:= ghostinkoma

# ROM に同梱するファイル (NitroFS)。配布用に曲 (MIDI) は入れない。曲は SD カードに置く (SongList.txt だけ同梱)
NITROFSDIR	:= nitrofs

include $(BLOCKSDS)/sys/default_makefiles/rom_arm9arm7/Makefile
