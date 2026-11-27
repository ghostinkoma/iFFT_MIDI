# iFFT MIDI DS

English | [日本語](README_JP.md)

A port and extension of [iFFT_MIDI](https://github.com/ghostinkoma/iFFT_MIDI) (an iFFT additive-synthesis GM sound module for the RP2040) to the **Nintendo DS**.
It plays standard MIDI files (SMF) from the SD card on a plain DS, with no extra hardware.

- **The ROM contains no MIDI songs at all.** Every song is read from the SD card (or, in melonDS, from a folder on your PC).
- If a **JPEG image** with the same name as a song is present, it is shown on the bottom screen while the song plays.
- The user interface is in English. Song titles and composer names are shown exactly as written in `SongList.txt`, and Japanese text is supported.
- **Download the ROM**: [release/](release/README.md) (current version **0.9.0**; `release/iFFTMIDI_v0.9.0.nds`).
- The detailed design notes and measurements are in [docs/DevLog.md](docs/DevLog.md), and the list of bugs and fixes is in [docs/BugFixHistory.md](docs/BugFixHistory.md).
  Japanese versions: [docs/開発記録.md](docs/開発記録.md) and [docs/バグ修正履歴.md](docs/バグ修正履歴.md).

---

## Main specifications

| Item | Specification |
|---|---|
| Method | iFFT additive synthesis (2048-point complex iFFT, hop 1024, Hann window with 50% overlap-add), plus PCM drums |
| Polyphony | Melody **128 notes** (up to 64 harmonics per note) + drums **48 voices** (software mixer on the ARM7) |
| Output | Stereo, 32728 Hz. The DS's 10-bit output is raised to the equivalent of 11–13 bits by carrying the rounding error forward (noise shaping) |
| Stereo | CC10 pan as level difference + interaural time difference (±0.5 ms at the extremes). Pianos without a pan setting are spread by keyboard position (best on headphones) |
| Voices | All 128 GM programs. Every program has its own harmonic data for each semitone (8849 voices in total), extracted from a SoundFont (GeneralUser GS) |
| Drums | GM standard kit, 61 sounds (notes 27–87) |
| MIDI | SMF format 0 / 1, 16 channels (channel 10 is drums), up to 64 tracks, up to 128 songs |
| Song size | Songs are played while being read from the SD card a little at a time, so there is practically no size limit (the black MIDI Grains of Sand, 200,000 notes, plays). Memory use is about 0.6 MB for any song |
| Supported messages | Note on / off, program change, pitch bend (range changeable with RPN 0), CC7 / CC11 / CC10 / CC64 / CC120 / CC121 / CC123 |
| Timing | Drums are sample-accurate. Melody notes can start and be released in the middle of a hop (31.3 ms) |
| Automatic gain | Yes (×1/8 to ×6, with look-ahead) |
| Screens | Top: falling notes and a keyboard / Bottom: song title and composer (`SongList.txt`) with a seek bar, or a cover image (JPEG) |
| Seeking | Tap the seek bar on the bottom screen to play from that point (programs, volume, pedal and so on are restored to their state at that point) |

Load (measured in melonDS 1.1): even with 128 notes sounding at once, the ARM9 uses about 70–76% of each hop. The 1812 Overture (about 30,000 notes) peaks at about 40%.

---

## How to play (melonDS)

### 1. Set up melonDS

Use [melonDS](https://melonds.kuribo64.net/) 1.0 or later (tested with 1.1). It runs in DS mode without BIOS files (using the built-in FreeBIOS).

**Config → Emu settings**

| Tab | Setting | Value | Why |
|---|---|---|---|
| CPU emulation | **Enable JIT recompiler** | **On (recommended)** | Without JIT, the emulator cannot keep up with real time when the number of notes suddenly increases, and the sound crackles (132 dropouts per 30 seconds → 1 with JIT on) |
| DLDI | **Enable DLDI (for homebrew)** | On | Needed to use the SD card |
| DLDI | **Sync SD to folder** | On, choose a folder | This folder becomes the root of the SD card (see below) |

**Config → Audio settings**

| Setting | Value | Why |
|---|---|---|
| Interpolation | **None** | Interpolation weakens the output stage, which aims at the middle of each 10-bit step |
| Bit depth | **Auto** or **10-bit** | Same 10-bit output as real hardware (Auto means 10-bit in DS mode) |

(Optional) Setting `TargetFPS` in `melonDS.toml` to `59.8261` (the real DS frame rate) removes a small pitch error: with the default of 60.0, everything plays 0.28% sharp.

### 2. Put songs and images in the folder that acts as the SD card

The folder chosen in melonDS's "Sync SD to folder" appears to the DS as the root of the SD card.

```
(the folder chosen in "Sync SD to folder")
├─ Bond.mid           ← a song (*.mid / *.smf; the subfolder midi\ also works)
├─ Bond.jpg           ← a JPEG with the same name as the song (optional; .jpeg also works), shown while playing
└─ SongList.txt       ← song titles, composers and so on (optional; format below)
```

- melonDS builds the SD image from this folder **when it starts** and writes it back **when it exits**. Restart melonDS after adding songs or images.
- File names containing Japanese characters or symbols (such as `☆` and `↓`) work.
- The ROM file (`iFFTMIDI.nds`) can be anywhere (melonDS also copies it to the SD root automatically).

### 3. Start

Open `iFFTMIDI.nds` with `File → Open ROM`. The songs play one after another, wrapping from the last song back to the first. If there are no songs, it starts in DEMO mode.

### Cover images (JPEG)

- Put a `.jpg` (or, if none, `.jpeg`) with **the same name as the song, apart from the extension**, in the same folder as the song. Upper and lower case are not distinguished.
- Once the song starts, the image is decoded a little at a time in the background, so the silence at the start of the song does not get longer. When it is ready it fills the bottom screen.
  The aspect ratio is kept, with black bars where needed. The song title is shown on a dark band at the top, and the seek bar, time and status on a dark band at the bottom.
- Tap the image to switch to the song-information screen (title, composer, file name) and back.
- Supported: baseline JPEG (the usual kind), color (4:4:4 / 4:2:2 / 4:2:0) and grayscale, any size (large images are scaled down while decoding).
- Not supported: **progressive JPEG**. No image is shown, and the song plays normally. Re-save such images as "baseline" in an image editor.
- Time until the image appears (melonDS): about 1.5 s for 500×375, about 3.7 s for 1280×720.

### Song titles (`SongList.txt`)

The format is the same as in the original iFFT_MIDI. A `SongList.txt` in the SD root takes priority over the one inside the ROM. Use UTF-8, with or without a BOM.

```
; comment
FilenameHash=Bond.mid                ← which song (file name; case-insensitive)
Title="From 007\nJames Bond"         ← title; \n starts a new line; omitted or NULL → the file name
Author="Monty Norman"                ← composer; omitted or NULL → Unknown
Arranger="..."                       ← arranger; omitted or NULL → not shown
```

Songs listed in `SongList.txt` come first, in the listed order, followed by the rest in file-name order.

---

## Running on real hardware

(The author has not yet tested on real hardware.)

- **Flash cartridges**: copy `iFFTMIDI.nds` and the MIDI files (and JPEGs) to the SD card. Put the songs in the **root** of the SD card or in **`/midi/`**.
  Most cartridge menus apply DLDI automatically, so the ROM starts as is.
- **DSi / 3DS (TWiLight Menu++ and so on)**: songs are read from the root of the console's SD card (`sd:/`) or from `/midi/`.

---

## Controls (melonDS default keys in parentheses)

**MIDI mode**

| Input | Action |
|---|---|
| A (X key) | Play / stop (playing again after a stop starts from the beginning) |
| → / ← | Next / previous song |
| Tap the seek bar on the bottom screen | Play from that point (also starts playback when stopped) |
| Tap above the seek bar | Switch between the cover image and the song information (when there is an image) |
| Y (A) / X (S) / R (W) / ↓ / ↑ | For listening comparisons: toggle time-varying timbre (T) / piano inharmonicity (I) / exact harmonic placement (P) / re-strike (S) / phase from a common clock (F) |
| SELECT (Backspace) | Bottom screen: song information ⇔ debug view |
| Tap the top / middle / bottom third of the bottom screen in the debug view | Toggle automatic gain (G) / noise shaping (N) / time-difference stereo (W) |
| L (Q) | Switch to DEMO mode |
| B (Z) | Reset the peak-load display |
| START (Enter) | Quit |

**DEMO mode**: A start/stop, Y / R change voice, X stack more chords (polyphony test, up to 112 notes), L back to MIDI mode.

On the bottom line of the bottom screen, `CPU34/47%` is the ARM9 load (current / peak), `V12` is the number of sounding notes, and `T+I+…W+` after it shows which features are on (+) or off (-). `Underrun n` appears if synthesis failed to keep up, with the number of times.

---

## Building (Windows / PowerShell)

### Requirements

| What | Notes |
|---|---|
| [MSYS2](https://www.msys2.org/) | Unix-style tools such as make |
| [Wonderful Toolchain](https://wonderful.asie.pl/) + [BlocksDS](https://blocksds.skylyrac.net/) (the author uses 1.25.0) | GCC for ARM and the DS SDK (libnds and so on). See "Setup" in the BlocksDS documentation (`wf-pacman -S blocksds-toolchain`) |
| melonDS | For testing (optional) |

### Steps

```powershell
# Locations of MSYS2 and melonDS (the defaults are the author's paths)
$env:IFFTMIDI_MSYS2   = 'C:\msys64'
$env:IFFTMIDI_MELONDS = 'C:\melonDS\melonDS.exe'

cd DS
.\build.ps1          # build → iFFTMIDI.nds
.\run.ps1            # start in melonDS
.\run.ps1 -Build     # build, then start
.\build.ps1 clean    # delete build output
```

`build.ps1` calls the MSYS2 bash, loads `wf-env` and then runs `make`. You do not need to open an MSYS2 shell yourself.

### Regenerating the voice data (optional)

Generated voice data (`arm9/source/voices/voice_table.c`, `voice_extra.c`, `nitrofs/voices_harm.bin`) is included.
To regenerate it, get the SoundFont (GeneralUser GS) and the Visual Studio C++ compiler, then run:

```powershell
cd DS\tools\gm_extract
.\make_voices.ps1 -Sf2 C:\path\to\GeneralUser-GS.sf2
```

---

## Folder layout

```
DS/
├─ README.md / README_JP.md      this document (English / Japanese)
├─ LICENSE.md / LICENSE_JP.md    license of this DS version (free for personal use; contact the author for commercial use)
├─ release/             ready-to-run ROMs (iFFTMIDI_v<version>.nds), release notes, SHA256SUMS.txt
├─ docs/                development log, bug-fix history, study notes (English and Japanese)
├─ Makefile, Makefile.arm9, Makefile.arm7   BlocksDS rom_arm9arm7 layout
├─ build.ps1, run.ps1   build and start
├─ arm9/source/         ARM9: iFFT synthesis (synth.arm.c), MIDI (midi.c, player.c), audio output (stream.c), screens, JPEG (jpeg_dec.arm.c, cover.c)
├─ arm7/source/         ARM7: sound control and drum mixer (drum_mix.arm.c)
├─ common/              definitions shared by the ARM9 and ARM7
├─ nitrofs/             files inside the ROM (SongList.txt and the harmonic data voices_harm.bin; no songs)
└─ tools/
    ├─ gm_extract/      SoundFont → voice data extractor (modified from the original gm_voice_extract)
    ├─ timing_test/     scripts for measuring note timing
    ├─ make_release.ps1 builds the ROM and puts it in release/ with the version number (from arm9/source/version.h)
    └─ make_publish.ps1 script that assembles the files for publishing
```

The comments in the source code are in Japanese.

---

## License and credits

This DS version (the `DS` folder) is covered by [LICENSE.md](LICENSE.md) (Japanese: [LICENSE_JP.md](LICENSE_JP.md)).

- **Personal, non-commercial use is free** (use, modify, redistribute).
- **For commercial use, contact the author in advance** (for example, through a GitHub issue).

Work made by others is covered by its own license:

- Voice data: extracted from [GeneralUser GS](https://schristiancollins.com/generaluser.php) (S. Christian Collins), under the GeneralUser GS license.
- `tools/gm_extract/src/third_party/tsf.h`: [TinySoundFont](https://github.com/schellingb/TinySoundFont) (MIT License).
- JPEG inverse DCT (`idct_block` in `jpeg_dec.arm.c`): the same integer computation as [stb_image](https://github.com/nothings/stb) (public domain).
- Fonts: Shinonome fonts (public domain; copied from the original repository).
- DS SDK: [BlocksDS](https://github.com/blocksds/sdk) (libnds and others, each under its own license).
- No MIDI songs or images are included. Please provide your own.
