# iFFT MIDI DS — development log

English | [日本語](開発記録.md)

This is the author's detailed development log (the Japanese original is `開発記録.md`). Paths such as `D:\hobby\...` are the author's own environment.
A port and extension of [iFFT_MIDI](https://github.com/ghostinkoma/iFFT_MIDI) (by ghostinkoma; an iFFT additive-synthesis GM sound module for the RP2040, MIT License)
to the Nintendo DS. It plays MIDI files from the SD card on a plain DS, with no extra hardware. The USB features are out of scope.

## Specifications as a GM sound module (as of 2026-11-27)

| Item | Specification |
|---|---|
| Method | iFFT additive synthesis (2048-point complex iFFT, hop 1024, Hann window with 50% overlap-add), plus PCM drums |
| Max polyphony (melody) | **128 notes** (`SYNTH_MAX_POLY`). Up to 64 harmonics per note |
| Max polyphony (drums) | **48 voices** (software mixer on the ARM7, `DRUM_VOICES`; at most 3 overlapping hits of the same instrument) |
| Total | **176 voices** (128 melody + 48 drums) |
| Output | **Stereo 32728 Hz; the DS's 10-bit output raised to the equivalent of 11–13 bits by carrying the rounding error forward** (+19 dB below 1 kHz, +11 dB at 1–2 kHz, +5 dB at 2–4 kHz) |
| Stereo | CC10 pan as **level difference + interaural time difference** (±0.5 ms at the extremes). Pianos without a pan setting are spread by keyboard position (±0.25 ms). The time difference is applied only to harmonics below 1.5 kHz |
| Voices | All 128 GM programs. **Every program has its own harmonic data for each semitone** (88 piano notes + 120 programs × 73 notes from C1 to C7; 8849 voices in total) |
| Voice source | Harmonics extracted from a SoundFont (GeneralUser GS) with our own tool `tools/gm_extract`. Two spectra, early and late, make the timbre change over time. Piano includes string inharmonicity |
| Drums | GM standard kit, 61 sounds (notes 27–87), 22050 Hz PCM (ADPCM decoded at start-up) |
| MIDI channels | 16 (channel 10 is drums) |
| Supported messages | Note on / off (velocity), program change, pitch bend (range changeable with RPN 0, default ±2 semitones),<br>CC7 volume, CC11 expression, CC10 pan (channel 10 pans the whole drum kit), CC64 damper pedal,<br>CC120 all sound off, CC121 reset all controllers, CC123 all notes off |
| Note on / off timing | Drums are sample-accurate to the MIDI timing. Melody notes can start and be released in the middle of a hop (release spread 1.5 ms) |
| Latency | About 60–90 ms (1–2 hops synthesized in advance + half a hop to center the attack + 7.8 ms of automatic-gain look-ahead) |
| Automatic gain | Yes (raises quiet songs so they are not buried in the 10-bit output noise, lowers 128-note chords so they do not clip; ×1/8 to ×6, with look-ahead) |
| Songs | `.mid` files in the SD root and `/midi/` (SMF format 0 / 1, up to 64 tracks, up to 128 songs). Titles from `SongList.txt`. **Read from the SD card a little at a time, so there is practically no limit on song size** (the black MIDI Grains of Sand, 200,000 notes, plays) |

**Measured load** (melonDS 1.1; share of one ARM9 hop = 31.3 ms; above 100% the audio drops out)

| Condition | Notes sounding | Harmonics | ARM9 peak | Dropouts |
|---|---|---|---|---|
| 128 notes at once (church organ, sustained) | 128 | 4359 | 71.2% (69.8%–75.7% with noise shaping) | 0 |
| 128 notes at once (string ensemble) | 121 | 4490 | 73.0% | 0 |
| 128 notes at once (piano, re-struck every 2 s) | 128 | about 2000 | 72.9% | 0 |
| 1812 Overture (about 30,000 notes, orchestra) | — | — | 40.3% | 0 |
| FREEDOM DiVE (fast drums) | — | — | 75% (brief peak while waiting for the drums) | 0 |

Even with 128 notes of harmonically rich voices at once, about 27% headroom remains.
The load test can be reproduced by building with `#define START_STRESS 128` (number of notes) and `#define STRESS_PROG 19` (GM program number) at the top of `main.c`.

---

## Development environment (already set up)

Everything is under `D:\hobby\DS`. Neither the C drive nor PATH was changed.

| Role | Location | Contents |
|---|---|---|
| MSYS2 | `D:\hobby\DS\msys64` | Unix-style tools such as make and git |
| Wonderful Toolchain | `D:\hobby\DS\msys64\opt\wonderful` | GCC 16.2 for ARM |
| BlocksDS 1.25.0 | `D:\hobby\DS\msys64\opt\wonderful\thirdparty\blocksds\core` | DS SDK (libnds, ndstool, maxmod and so on) |
| melonDS 1.1 | `D:\hobby\DS\tools\melonDS\melonDS.exe` | DS / DSi emulator |

---

## Building and running (PowerShell)

```powershell
cd D:\hobby\DS\iFFTMIDI
.\build.ps1          # build → iFFTMIDI.nds
.\run.ps1            # start in melonDS
.\run.ps1 -Build     # build, then start
.\build.ps1 clean    # delete build output
```

`build.ps1` calls the MSYS2 bash, loads `wf-env` (environment variables) and then runs `make`.
There is no need to open an MSYS2 shell yourself.

### On real hardware

Copy `iFFTMIDI.nds` to the flash cartridge's SD card and start it.

---

## What it does now

On start-up it plays the songs one after another in **MIDI mode** (wrapping from the last song to the first). L switches to **DEMO mode** (a test phrase and a polyphony test).
If there are no songs, it starts in DEMO mode.

### Screens

| Screen | Contents |
|---|---|
| Top | **Falling notes** (as on the original OLED, a note sounds the moment it reaches the judgment line) + a keyboard |
| Bottom | **Song information** (title, composer, arranger, file name, progress bar, time) + one status line at the bottom (CPU load, number of notes, number of drums; the dropout count if any). If there is a JPEG with the same name as the song, a **cover image** is shown while playing (see below) |
| Bottom (SELECT) | Switches to the **debug view** (cycle counts of each stage, ARM7 load, underruns and so on). Press again to return to the song information |

### Where songs live (changed 2026-11-27: songs are not put in the ROM; they are read only from the SD card)

The ROM (`iFFTMIDI.nds`) contains **no MIDI songs**, so distributing the ROM by itself never includes anyone else's songs
(the only thing in the ROM is the text of the title list `SongList.txt`). All songs are managed on the SD card.

| Location | Notes |
|---|---|
| `*.mid` / `*.smf` in the SD **root** and in `/midi/` | Flash cartridges use `fat:/`, the DSi's own SD uses `sd:/`. Both are searched |
| **`D:\hobby\midi\mididata\` (melonDS)** | With melonDS's DLDI folder sync this folder appears as the SD card. **All songs are managed here** |
| `nitrofs/midi/` (inside the ROM) | The reading code is still there, but nothing is put there for distribution (the 7 songs formerly bundled were the same as in mididata, so they were removed) |

#### Reading songs from a PC folder in melonDS (DLDI folder sync)

`D:\hobby\midi\mididata\` is set up as the root of the SD card (`[DLDI]` `FolderPath` in `D:\hobby\DS\tools\melonDS\melonDS.toml`;
on screen, "Config → Emu settings → DLDI". The previous settings are in `melonDS.toml.bak` / `melonDS.toml.bak2`).

```
D:\hobby\midi\mididata\
├─ *.mid             ← put songs here (the subfolder midi\ also works)
├─ SongList.txt      ← titles and so on (format below; takes priority over the SongList.txt in the ROM)
└─ iFFTMIDI.nds      ← the ROM, placed here automatically by melonDS on every start (used to read files inside the ROM; contains no songs)
```

- Changes take effect when melonDS is restarted (it builds the SD image `dldi.bin` from the folder at start-up and writes it back to the folder on exit).
- Tested (2026-11-27): all 10 songs in mididata, including file names with symbols and Japanese such as `xi - FREEDOM DiVE↓.mid` and `らき☆すたらららコッペパンRT.mid`,
  were found (`ROM 0 / SD 10 songs, list 7`). The songs with ↓ and ☆ also played. `.dms` files are not supported.
- Other methods (DSi-mode SD, DeSmuME, Wi-Fi) are discussed in `Study_SoundQuality_Stereo_ExternalLoading.md`.

### Falling notes (top screen, `notes_view.c`)

Same behavior as the original `draw_notes()`:

- Notes up to 1.5 seconds ahead are drawn as vertical bars. The bottom of a bar reaches the judgment line at the moment the note sounds. Bar length = note length (at least 2 px).
- Drums (channel 10) are not drawn. The range is the 88 keys from A0 to C8.

Additions and differences on the DS:

- Horizontally, the bars follow the keyboard (white keys 4 px × 52 = 208 px). Black-key notes are thin bars drawn over the white-key bars. Faint guide lines at each C.
- Colored per channel (16 colors). The keyboard at the bottom lights the keys currently held in that channel's color
  (taken from the synthesizer's state, so it also works in DEMO mode).
- When a song is loaded, a list of notes pairing Note On and Note Off is built (`midi.c`) and drawn according to the position currently being heard
  (the sample position derived from the hop timer, `stream_play_position()`).
- **Drawing**: redrawing the whole picture every frame took about 400k cycles per frame (about 18% of the ARM9 at 30 fps).
  So the note picture (BG3) is **scrolled vertically by the hardware**, and only the few lines newly entering at the top of the screen are drawn
  (1 line ≈ 8.8 ms). The judgment line and keyboard are on a separate layer (BG2), and only keys that changed are redrawn.
  → About 17k cycles per frame (60 fps).

### Song titles (`SongList.txt`, bottom screen, `infoscreen.c`)

A `SongList.txt` in the same format as the original is read from `nitrofs/SongList.txt` (inside the ROM) and from the SD root.
The ROM currently contains the original repository's `SongListSample/SongList.txt` (only the FREEDOM DiVE line was changed, dropping the `↓` to match the file name in the ROM).

```
; comment
FilenameHash=Bond.mid          ← which song (file name; case-insensitive)
Title="From 007\nJames Bond"   ← title; \n starts a new line; omitted or NULL → the file name
Author="Monty Norman"          ← composer; omitted or NULL → Unknown
Arranger="..."                 ← arranger; omitted or NULL → not shown
```

- Song order is the same as the original: songs listed in `SongList.txt` first (in the listed order), then the rest in file-name order.
- The file is UTF-8 (with or without a BOM).
- Bottom-screen layout (256×192): header + song number / title, up to 3 lines (centered vertically if shorter) / separator /
  Composer / Arranger / File / progress bar / time and PLAY·STOP / one status line.
- Differences from the original:
  - The original used an OLED (128×64) with 8 full-width characters per line and a 2-line title. The DS has 15 full-width characters per line and 3 lines, wrapping when needed.
  - The original cut values at 47 bytes (title) / 31 bytes (author). Here the limits are 127 / 95 bytes.
  - Latin-1 characters (such as é) are drawn with the 8×16 font (the original showed `?`).

The fonts are the original repository's `font_shnmk16_jp.c` (16×16, the 6879 characters of JIS X 0208) and `font_shnm8x16_jp.c` (8×16),
copied as is (Shinonome fonts, public domain). The u8g2 library is not used; only the way u8g2-format fonts are read
(glyph lookup and run-length decoding) is implemented in `text.c`.

### Controls (melonDS default keys in parentheses)

**MIDI mode**

| Input | Action |
|---|---|
| A (X key) | Play / stop (playing again after a stop starts from the beginning) |
| → / ← | Next / previous song |
| Tap the seek bar on the bottom screen | Play from that point (also starts playback when stopped; added 2026-11-27) |
| Tap above the seek bar | Switch between the cover image and the song information (when there is an image; added 2026-11-27) |
| Y (A key) / X (S key) / R (W key) / ↓ / ↑ | Listening comparisons: toggle time-varying timbre (T) / piano inharmonicity (I) / exact harmonic placement (P, off by default) / re-strike (S) / phase from a common clock (F) |
| Tap the top third of the bottom screen in the debug view | Toggle automatic gain (`G+` / `G-` on the bottom line; on by default) |
| Tap the middle third of the bottom screen in the debug view | Toggle noise shaping (11-bit-equivalent output) (`N+` / `N-` on the bottom line; on by default) |
| Tap the bottom third of the bottom screen in the debug view | Toggle time-difference stereo (`W+` / `W-` on the bottom line; on by default; added 2026-11-27) |
| SELECT (Backspace) | Bottom screen: song information ⇔ debug view |
| L (Q key) | Switch to DEMO mode |
| B (Z key) | Reset the peak-load display |
| START (Enter) | Quit |

**DEMO mode**

| Input | Action |
|---|---|
| A (X key) | Start / stop the test performance |
| Y (A key) / R (W key) | Next / previous arpeggio voice (Piano, E.Piano, Vibraphone, Organ, Guitar, Violin, Strings, Trumpet, Sax, Flute, Lead, Pad, Banjo) |
| X (S key) | Stack chords four notes at a time (0–28 layers = up to 112 notes; polyphony load test) |
| SELECT (Backspace) | Bottom screen: song information ⇔ debug view |
| L (Q key) | Switch to MIDI mode |
| B (Z key) | Reset the peak-load display |

### Loading and playing MIDI (`midi.c`, `player.c`)

The original `midi_player.cpp` "played while reading a little at a time" to suit the RP2040's small RAM.
The DS version first changed this to "read the whole song before playing", but black MIDI did not fit in memory, so
**on 2026-11-27 it went back to "playing while reading a little at a time from the SD card"**, like the original (see "Reading songs from the SD card a little at a time" below).

1. When a song is chosen, the file is skimmed once to collect only the tempo changes, the song length, the instruments used and some counts (`midi_open`).
2. During playback, small per-track readers read from the SD card; the tracks are merged in tick order (same tick: by track order, then order of appearance),
   **converted to sample positions (at the output rate of 32728 Hz)**, and put into a ring buffer (the "bins") (`midi_fill`).
3. Just before each hop is synthesized, "the events that fall in that hop" are taken from the ring and triggered (`player_tick`).
   Event timing is per hop (31.3 ms; 42.7 ms at 24 kHz), exactly aligned with when the sound comes out.

Rules kept from the original:

- Default tempo 120 BPM, running status, SysEx skipped, FF 2F ends a track.
- Channel 10 (9 internally) is drums, played by the ARM7 drum mixer (below; Note Off is not used).
- Other channels choose a voice with `voice_idx_from_note(pitch, that channel's program)`.
- To avoid stuck notes, a note is released after at most 30 seconds even without a Note Off.
- When a song ends (last event + 2 seconds), the next song starts.

Differences from the original:

- The original remembered program changes **per track** (a change on another track had no effect). Here it is the usual **per channel**.
  For ordinary songs (channels matching tracks) the result is the same.
- In the original, notes shorter than one hop (Note Off arriving before the attack) vanished without ever sounding.
  Here they sound for one hop before being released (so notes in fast passages are not lost).
- Synthesis cannot run while a song is loading, so the ring buffer is filled with silence while waiting (`stream_mute_begin/end`).
- Track limit raised from 24 to 64. SMPTE time division is not supported (an error is shown).
- **Control changes and pitch bend are supported** (the original ignored them all; below).

### Control changes, pedal and pitch bend (added 2026-11-27)

| Message | Behavior |
|---|---|
| CC7 volume / CC11 expression | Channel level proportional to (CC7 × CC11)² (the same squared curve the GM recommendation uses). **CC7 = 100, CC11 = 127 is 1.0**; larger values go up to 1.61×. The original ignored them (always 1.0), so most songs keep their previous level |
| CC64 damper pedal | Notes released while the pedal is down keep sounding as if still held (a piano decays naturally). Releasing the pedal releases them |
| Pitch bend | ±8192 × bend range. Multiplies the fundamental's bin position and phase increment (all harmonics shift together) |
| RPN 0 (CC101/100 = 0, CC6/38) | Bend range (semitones and cents). Default ±2 semitones |
| CC120 / CC123 | Silence all notes (CC120 immediately, CC123 by releasing them; still sustained if the pedal is down) |
| CC121 | Reset controllers (expression, pedal, bend; volume and bend range are kept) |
| Drums (channel 10) | CC7 and CC11 levels are multiplied into the velocity |

- Changes take effect per hop (31.3 ms). In songs that move volume or bend finely, the change is stepped (smoothed somewhat by the window overlap).
- All channels are reset to their defaults each time a song is loaded.
- Counts in the test songs: La Campanella pedal 138 / Bond volume 1,188, bend 3,214 / Galaxy Express 999 volume 711 / Umi no Mieru Machi volume 953.
- Checked (melonDS, 60 s each): La Campanella and Bond both had no underruns and under 0.05% soft clipping.
  Bond's peak ARM9 load was 41% (including waiting for the drums). **How the pedal and bend sound has not been checked by ear.**
- Not supported: CC1 (modulation), CC91/93 (reverb, chorus). CC10 (pan) is handled by the stereo support below.

### Stereo (added 2026-11-27)

The original was mono. The DS version makes left and right **without any extra iFFTs**.

- **How**: the iFFT is a complex FFT, yet the original only used the real output (the imaginary part was discarded).
  Combining the left spectrum `L` and the right spectrum `R` into `Z = L + j·R` and doing one iFFT gives **real part = left, imaginary part = right** directly.
  Harmonic placement writes both `Z[k]` and `Z[N−k]` directly (paint in `synth.arm.c`), so no extra memory or folding step is needed.
- **Pan**: CC10. Balance-style (center 64 gives 1.0 on both sides = the same level as the old mono; only the opposite side goes down, reaching 0 at the extremes).
  CC10 on the drum channel pans the whole kit. Center channels skip the multiply.
- **Output**: two ring buffers, left and right, played on sound channel 0 (pan 0 = left) and channel 1 (pan 127 = right).
  Our own ARM7 code writes the registers back to back so that both **start together** (`DRUM_CMD_STREAM_START`).
  If the ARM7 does not respond, libnds `soundPlaySample` is called twice (they may start very slightly apart).
- **Level**: the old mono output was played at center pan (half on each side on the DS), so **each speaker is now 6 dB louder**
  (which also helps resolution, since the output is effectively 10-bit).
- In DEMO mode, the arpeggio is placed slightly right, the bass in the center, and the stacked chords alternate left and right.

**Checked (melonDS)**

| Test | Result |
|---|---|
| Temporary DEMO build with every channel hard left (pan 0) | Left peak 15,567, right 70 (rounding leakage −47 dB). Separation and direction are correct |
| DEMO (arpeggio slightly right) | Left 14,024 / right 15,847 |
| Bond (with the song's CC10) | Left 25,788 / right 29,367, no underruns, ARM9 peak 44.8% (41% in mono) |

- Extra load: windowing and OLA run twice, once per side (about 90k → 220k cycles per hop, +4.5%), and harmonic placement writes twice as much. The iFFT is unchanged.
- The first line of the debug view (SELECT) shows the left and right peaks (`L` / `R`).
- Not done yet: pseudo-stereo for songs without pan settings (by keyboard position, with a short delay and so on), and per-sound drum pan (currently one pan for the whole kit).

### Measurements: MIDI playback (melonDS 1.1, 2026-11-26)

| Song | Length | Notes | Load time | Load while playing |
|---|---|---|---|---|
| 1812Overture (28 tracks) | 14:28 | 30,618 | 1,580 ms | peak 19.7% (first 22 s) |
| Bond | 1:50 | 2,813 | 139 ms | |
| dq6-theme | 1:15 | 1,511 | 64 ms | |
| GraxyExpress999 | 3:04 | 4,647 | 215 ms | |
| la-campanella | 4:04 | 4,145 | 211 ms | |
| Umi no Mieru Machi | 3:06 | 5,538 | 156 ms | |
| xi - FREEDOM DiVE | 4:22 | 13,536 | 366 ms | peak 20.4% (first 68 s) |

- Both songs that were played had no underruns. The load time is also the length of the silence.
- A load test of all songs is shown when building with `#define MIDI_SELFTEST` added at the top of `main.c`.
  `#define START_SONG n` changes the first song played.

### Audio stream (`stream.c`)

1. Two ring buffers (left and right) of 4 hops (4096 samples) each in main RAM, looped by two sound channels (pan 0 / 127)
   (before stereo: one channel at center pan).
2. ARM9 timer 3 interrupts **exactly once per hop (1024 samples)** and counts the hop number being played.
   - The sound timer is 512 (in 16.76 MHz units) = **32728.5 Hz** (see "Output at 32728 Hz" below).
   - 1 hop = 1024 × 1024 bus clocks = 16384 counts of a timer at /64 (divides exactly) = 31.3 ms.
     Sound and timer run from the same clock in an integer ratio, so the playback position never drifts, however long it plays.
3. `stream_update()` in the main loop synthesizes and fills up to 2 hops ahead of the hop being played (latency about 94 ms).
   The slot just before the one being played is always left free as a safety margin.
   After loading a song (silence), one silent hop is inserted before synthesis resumes (to avoid a dropout right after).
4. After synthesis, `DC_FlushRange` writes the cache back (the sound DMA does not go through the cache).
5. The number of times synthesis was late appears as `underrun` (it should be 0).

### Output at 32728 Hz (changed 2026-11-27; previously 24000 Hz)

- The DS audio mixer runs at 33.51 MHz ÷ 2 ÷ 512 = 32728.5 Hz. Setting the sound channel timer to the same 512 makes it one-to-one with the mixer,
  **removing the DS's uninterpolated rate conversion (the cause of harsh, grainy highs)**.
- The highest synthesizable frequency goes from 12 kHz to 16 kHz. The voice data was re-analyzed at 32728 Hz too (C4 harmonics 42 → 62, data 99 KB → 112 KB).
  `make_voices.ps1` defaults to `-Rate 32728`.
- The FFT stays at 2048 points (bin spacing 11.7 Hz → 16 Hz; 1 hop 42.7 ms → 31.3 ms, finer in time).
- There are 1.36 times as many hops per second, so the load is also about 1.36 times higher.
- **Drums are looked ahead by 1 hop**: the drum note-ons for the next hop are handed to the ARM7 in advance,
  so the ARM7 has a full hop for mixing (they still sound at the same time). Without look-ahead, FREEDOM DiVE
  had the ARM9 waiting for the drums at up to 86% → 62%.

**Checked (melonDS, stereo + 32728 Hz + new voice data)**

| Song | Length played | Underruns | ARM9 average / peak | ARM7 peak |
|---|---|---|---|---|
| Bond | 57 s | 0 | 34.5% / 58.1% | 47% |
| xi - FREEDOM DiVE | 72 s | 0 | 33.5% / 62.2% | 75% |
| 1812 Overture | 86 s | 0 | 33.8% / 36.9% | — |

Playback speed: 1,853 hops × 31.3 ms ≈ 58 s, matching the song's elapsed-time display.

### iFFT synthesis (`synth.arm.c`, the DS version of the original `palette_synth.cpp`)

Each hop: "place harmonics in bins → conjugate symmetry → `ifft_fast` → Hann window + 50% OLA + soft clip".
The window, OLA, soft clipping, level formula (velocity × master × category gain), envelope,
re-trigger condition for the same note and the ring-out of percussive categories are the same as the original. Differences from the original:

- Envelope and frequency→bin conversion are in fixed point. pow / exp are precomputed into tables at start-up
  (per MIDI note and per voice); after a note-on everything is integer arithmetic.
- Time is handled in hop numbers (`end_hop`) rather than milliseconds.
- Harmonics are placed directly into `fft_re/fft_im` (ITCM), so the palette does not need copying.
- The values used to search notes (in use, channel, voice, pitch, envelope) are split into small arrays (below).
- Drums mixed by the ARM7 are added before the soft clipper, as in the original (below).

### Drums (handled by the ARM7: `arm7/source/drum_mix.arm.c`, `arm9/source/drum.c`, `common/drum_shared.h`)

The original `drum_engine.cpp` (IMA-ADPCM at 22050 Hz, 48 voices, linear interpolation to the output rate (now 32728 Hz), at most 3 overlapping hits of the same note)
runs on the ARM7, **in parallel** with the ARM9's iFFT.

1. For each hop, the ARM9 writes that hop's drum note-ons to a shared area (main RAM) and sends "please mix" over the FIFO.
2. The ARM7 adds up all voices, writes 1024 samples to the shared area and replies "done".
3. Meanwhile the ARM9 carries on with harmonic placement and the iFFT, and adds the result at the windowing stage (before the soft clipper, as in the original).

- The ARM9 reads and writes the shared area through an uncached alias address (`memUncached`).
- Interpolation, level (velocity × 0.21), voice allocation and onset delay (512 samples = the center of the Hann window) are computed as in the original.
- **Difference from the original**: IMA-ADPCM is decoded all at once to 16-bit PCM by the ARM9 at start-up (about 1.2 MB).
  Each drum sound is always decoded from the same initial state, so the values are exactly the same as the original's.
  Decoding on every hit on the ARM7 (33 MHz) was too heavy (below).
- The ARM7 mixes into a buffer in its own WRAM and writes to main RAM only once at the end (main RAM access from the ARM7 is slow).
- Drums (kick, snare, hi-hat) were also added to DEMO mode.

**Measured (melonDS, xi - FREEDOM DiVE up to 1:27)**: no underruns, up to 18 drum voices at once,
ARM7 load peak 58%, ARM9 load peak 61.9% (including waiting for the ARM7; average around 19%).

How it improved:

| Version | ARM7 peak load | Underruns |
|---|---|---|
| As in the original (ADPCM decoded on the ARM7, added straight into a main-RAM buffer) | 168% | 183 |
| Mix in ARM7 WRAM, then write out | 145% | 73 |
| + ADPCM decoded to PCM at start-up | **58%** | **0** |

Not done yet: handing the overflow to the DS's hardware ADPCM channels when there are more voices than the ARM7 can handle
(the original plan). It was not needed for the current songs.

### Voice data (`voices/`)

- `voice_table.c` … **generated from GeneralUser GS by `tools/gm_extract`** (generated; do not edit by hand).
  1277 voices, 50,524 harmonic amplitudes (about 99 KB), GM program → voice mapping. Same format as the original.
- `voice_table.h` … the original header rewritten for C (contents and the selection logic of `voice_idx_from_note()` are the same).

#### Regenerating the voices (`tools/gm_extract`)

A copy of the original repository's extraction tool `gm_voice_extract` (plays the SF2 with TinySoundFont and measures harmonic amplitudes), modified.
It is built with the Visual Studio 2026 C++ compiler.

```powershell
cd D:\hobby\DS\iFFTMIDI\tools\gm_extract
.\make_voices.ps1                    # regenerate with the new level matching and import into voice_table.c
.\make_voices.ps1 -Loudness voice    # same result as the original tool (for comparison; confirmed byte-identical to the original data)
```

Then rebuild the ROM with `.\build.ps1`. Each voice's level is written to `out_program\loudness_report.txt`.

**Changes from the original tool (2026-11-27)**

| | Original | Changed |
|---|---|---|
| Level matching | **Each note** to the same RMS (4200) | **One factor per voice** (matched at C4). Level differences across the keyboard stay as in the SF2 |
| Matching between voices | Plain RMS | Loudness weighted with **K-weighting** (ITU-R BS.1770). Overall level set so that piano C4 matches the original |
| When the level is measured | The span from 60 ms to 430 ms after the key strike | Measured over the same span, then **converted to the level at the moment of the strike** with the same exponential-decay model as the DS |
| How harmonics are measured | Exactly at the theoretical h×f0 (about ±5 Hz) | The largest point within **±60 cents** of the theoretical value (a range that does not reach the neighboring harmonic) |
| Upper limit per voice | — | 2× the original RMS (+6 dB). The 37 voices above it are capped |

Harmonics are now measured differently because the GeneralUser GS piano is tuned sharper toward the top (+6 cents at C6, +33 at C8),
so measuring exactly at the theoretical values missed harmonics.

Piano levels (C4 = 0 dB; all 0 dB in the original):

| C1–C2 | C3 | C4 | C5 | C6 | C7 | C8 |
|---|---|---|---|---|---|---|
| −4.5 | +0.3 | 0 | −2.9 | −8.3 | −15.1 | −38.3 |

**Checked (melonDS)**: comparing old and new with La Campanella, both had 0.0% soft clipping and no underruns. Peak 6,676 → 6,254.
The 1812 Overture peaks at 42,852 with the new data (under 0.05% of samples hit the soft clipper).
A ROM with the original levels is kept for comparison as `compare\iFFTMIDI_old_loudness.nds` (open it with File → Open ROM in melonDS).

**Voice extraction improvements A, B and C (2026-11-27)**

| | Details | Tool | DS |
|---|---|---|---|
| A. Piano bass classification | In the original, A0–C♯3 were classified as "sustained voices" and did not decay while held. Piano voices are forced to the decaying type, and the decay time constant is estimated only from the part before release (A0 2.9 s, C2 1.8 s and so on) | `AnalyzeOpt.force_decay` | No change |
| B. Timbre changing over time | Harmonics in a second analysis window (432–804 ms) are measured too, and the DS blends them by time since the key strike (the first set at 246 ms, the second at 618 ms, and beyond that only the decreasing harmonics are extrapolated). High piano notes lose their high harmonics sooner | `VOICE_HARM_LATE` in `voice_extra.c` | One multiply per harmonic |
| C. Inharmonicity (piano) | The coefficient B is estimated from harmonic offsets (3×10⁻⁵ at C2 to 1.5×10⁻³ at C6), and harmonics are re-measured at the stretched positions. The DS places harmonics at h×√((1+Bh²)/(1+B)) and advances the phase per harmonic | `VOICE_INHARM` | Per-harmonic phase for piano notes only (33 KB) |

- The extra data is in `voices/voice_extra.c` (`make_voices.ps1` imports it together with `voice_table.c`).
  The format of `voice_table.c` is unchanged, so `-Loudness voice -Rate 22050` still gives byte-identical results to the original data.
- Checked (melonDS): La Campanella peak 33.1%, Bond peak 45.3% (harmonic placement peak 197k → 233k cycles), no underruns in either.
  **Not yet checked by ear.**
- The offset of the fundamental itself (the SF2's sharp tuning in the high range, +33 cents at C8) is not reproduced (fundamentals stay in equal temperament so that they stay in tune with other instruments).

**Revised version (same day, after the remark that "the beating in the low-mid range sounds unnatural")**

| | Problem with the first version | Improvement |
|---|---|---|
| B | It measured only at the second moment, so in the low-mid range a harmonic that happened to land on a peak of the string beating was judged to "grow" (for example, the 8th harmonic of C3 at 4.2×), and on the DS it swelled over 0.6 s and lingered | Fit a straight line to the log of "harmonic ÷ overall decay" over **four half-overlapping windows**, and take the second moment's value from that line. Also, **a harmonic is not allowed to decay more slowly than the note as a whole (to swell)** |
| C | B was estimated note by note, so it jumped between neighboring notes (3×10⁻⁵ to 2×10⁻⁴ and so on), and harmonics in a chord were stretched inconsistently | Fit B for the 88 keys to a smooth curve **log₁₀B = a + b(n−60) + c(n−60)²** (weighted least squares over notes 28–96) and re-measure with that value. Current curve: A0 1.7×10⁻⁵, C4 2.4×10⁻⁴, C6 1.35×10⁻³ |

**Toggles for listening comparisons (MIDI mode)**: **Y** = time-varying timbre (T), **X** = piano inharmonicity (I), **R** = exact harmonic placement (P), on / off.
The bottom line of the bottom screen shows them like `T+ I+ P+` (`+` on, `-` off; `~` for P means it is temporarily using the original method because it is too heavy).
At the moment I is toggled, the phases of sounding notes do not join up and there is a brief glitch.

### Placing harmonics at their exact positions (2026-11-27; addressing the main cause of the low-mid "beating")

After the remark that even with B and C fixed "the nature of the beating has not changed", the synthesis method itself was simulated numerically on a PC
(the calculation in `ola_sim.py`: synthesize a single harmonic with the original method and measure how its level wobbles after OLA).

| Harmonic position (offset from bin) | Original: level wobble | Original: waveform error | New: level wobble | New: waveform error |
|---|---|---|---|---|
| 0 | 0 dB | none | 0 dB | none |
| 0.25 | −0.6 to −0.1 dB | −5.5 dB | −0.2 to +0.2 dB | −34 dB |
| 0.5 | **−2.3 to −0.4 dB (32 times per second)** | −0.6 dB | −0.2 to +0.4 dB | −33 dB |

- **Cause**: the original method puts each harmonic in the nearest bin (16 Hz apart) and makes up the difference from its true frequency with the phase from hop to hop.
  Within a frame it sounds at the bin frequency, so neighboring frames partly cancel where they overlap, and harmonics lying between bins
  **wobble 32 times per second by up to about 2 dB**. The depth differs per harmonic, so it is heard as beating in long low-mid notes.
- **New method**: each harmonic is turned into the spectrum of "a Hann-windowed sine wave (at its exact fractional bin position)" and placed in the 4 nearest bins
  (the same idea as Rodet & Depalle's FFT⁻¹ additive synthesis). The window spectrum is
  `e^{jπδ(N−1)/N} × (−1)^t × G(δ−t)`, `G(x) = 0.5R(x) + 0.25R(x+1) + 0.25R(x−1)`, `R(x) = sin πx / (N sin(πx/N))`;
  the phase rotation is added first and then four real weights are applied (tables `ktab` / `krot` with δ in 128 steps). The window is applied here, so there is no windowing after the iFFT.
- **Load**: harmonic placement about ×3 (Bond peak 230k → 670k cycles). The iFFT is unchanged, and windowing gets a little lighter.

| Song (melonDS) | Underruns | ARM9 average / peak |
|---|---|---|
| La Campanella | 0 | 30% / 34% |
| Bond | 0 | 44% / 61.5% |
| 1812 Overture | 0 | 40% / 50% |
| xi - FREEDOM DiVE | 0 | 38% / 72% (including drum waits) |
| DEMO with 28 chord layers (about 90–120 notes) | 0 | switches to the original method automatically, average 62% |

- **Automatic switching when too heavy**: if synthesis (excluding waits) exceeds 70% of a hop, the original method is used from the next hop,
  and it switches back when the estimate after switching back (harmonic placement ×3) is under 55%. Both methods produce windowed signals in the second half of the OLA, so switching per hop joins up.
  (Later changed: see "About 0.7 s of noise on the first chord of the first song".)
- **Preventing freezes**: `stream_update` synthesizes at most 2 hops per call. Previously, when synthesis did not fit in a hop,
  it kept looping to catch up and froze the screen and buttons too (found during this test).

### Re-striking the same note (2026-11-27; addressing the odd feel at the start of La Campanella)

Remark: "Toggling P makes almost no difference to the sound. What bothers me most is the two chords at the start of La Campanella."
The MIDI shows that the opening **repeats the same octaves (D#4+D#5, then D#6+D#7) three times each, 0.375 s apart, softly (vel 51), with the pedal held down**.

- **Most likely cause**: in the original design, re-striking the same note with the same voice on the same channel **keeps the same slot and continues the phase, only resetting the level to 1.0**.
  From the second strike on, a note that had decayed to about 0.5 just swells back over about 60 ms and does not sound like a key strike (a swell like an organ or a bowed string).
- **Fix**: for decaying voices (piano and so on), a re-strike is played as **a new key strike in a new slot with a new phase**, and the previous note is damped
  (even with the pedal down — close to striking the same string again with the hammer). Sustained voices (organ and so on) behave as before. On by default; **↓** restores the original behavior (`S+` / `S-` on the bottom line).
- Checked (melonDS): at the start, four notes sound: "the new 2 notes + the previous 2 fading away". One minute of playback: no underruns, peak 34.5%. **Not yet checked by ear.**

Remaining differences that may stand out at the start:

| Item | Details | Possible remedy |
|---|---|---|
| Attack | iFFT additive synthesis rises within a window of about 62 ms, and there is no hammer noise | Extract from each SF2 note "the first ~80 ms minus its harmonic components (the strike noise)" and layer it on the ARM7 the same way as drums |
| Reverb | This MIDI has CC91 (reverb) = 127; it was made for an electronic piano with reverb. There is currently no reverb | A simple stereo reverb (depending on the load) |
| Timing | Notes start on hop boundaries (31.3 ms). The 0.387 s interval becomes 12/12/13 hops, a wobble of up to about 16 ms | Shorter hops (2× load) or similar. Low priority |

### Setting harmonic phases from a common clock (2026-11-27; from the suggestion about "the start phase of the rotators")

Suggestion: "A. Randomize the rotators' start phase within one radian so the sounds do not cancel / B. Prepare rotators starting at different phases."

- **Problem**: the original chose the fundamental's phase at random for every key strike, with each harmonic at "fundamental phase × h". With an octave (the opening D#4+D#5),
  **harmonics at the same frequency** overlap, such as the 2nd harmonic of D#4 and the fundamental of D#5, and the random phase difference makes them
  **reinforce or cancel differently on every strike** (from almost nothing to 2× when equal in size). Repeated strikes each sound different. "Re-strike with a new phase" (S) may have made this worse.
- **Fix (one step beyond suggestions A and B)**: set each harmonic's phase as "**a clock common to everything (the hop number) × that harmonic's frequency**".
  Harmonics at the same frequency always have the same phase, whichever note and whenever it was struck, so they never cancel. The strike-to-strike difference also disappears.
  With inharmonicity (I) on, octave harmonics are also very slightly apart in frequency, giving slow beating (the same property as a real piano).
- On by default. **↑** restores the original "random per key strike" (`F+` / `F-` on the bottom line). It applies to newly struck notes.

### Bug fix: the 1812 Overture would not play when loaded a second time (2026-11-27; memory fragmentation)

Report: the 1812 Overture plays the first time, but choosing it again after another song fails (a memory leak?).

- **Reproduced** with `#define START_SWITCH_TEST` (switches 1812 → another song → 1812 … every 4 seconds, 8 times, and lists the results):
  every 1812 load from the second on failed with `out of memory (events)`.
- **The cause was fragmentation, not a leak**: switching repeatedly did not grow the heap (no leak). At the point of failure there was 1.4 MB free in total, but
  the 1812 Overture needs the file (263 KB) and the unconverted event table (about 780,000 bytes) at the same time, plus the converted table (about 520,000 bytes) separately,
  and there was not enough contiguous free space. During the first load, the permanent voice table (`voice_bank_ptr`, 35 KB) had been placed in the middle of the heap, splitting the free space.
- **Fix**
  - Allocate the voice table at start-up (`voice_bank_init()`; before any song is read, so it goes low in the heap).
  - When loading MIDI, write the converted events (8 bytes) **packed from the front into the same area** as the unconverted ones (12 bytes), then shrink it (`midi.c`).
    One large allocation fewer, so even the largest song needs a smaller contiguous block.
- **Checked**: 1812 → 1 → 1812 → 2 → …, all 8 switches OK. The heap state after loading 1812 is the same every time (it does not grow).
  `f…K` in the debug view is the free space inside the heap (the allocated area).

### Every instrument per semitone (2026-11-27; voice data moved to a file in the ROM and read per song)

Suggestion: "The DS has looser ROM limits; could the other instruments be sampled per note like the piano (instruments with attacks, harp, strings and so on)?"

- **Before**: only the piano (88 notes) was per note. Decaying instruments were every 6 semitones, sustained instruments (violin, string ensemble and so on)
  every octave (7–13 notes each). Notes in between **raised the lower voice by up to 11 semitones**, so the resonances (formants) were off for high and low notes.
- **Now**: every instrument (GM 8–127) is sampled per semitone from C1 to C7 (24–96). 8849 voices, 1.6 MB of harmonic data.
  - Extraction: `--dense-programs 8-127` added to `tools/gm_extract` (`make_voices.ps1 -Dense '8-127'` is the default; empty gives the original spacing). About 4 minutes.
  - When an instrument is not per note, the **nearest** voice is now used (`voice_idx_from_note`; halves the offset).
- **RAM problem and fix**: with all the harmonic data in the program, the 1812 Overture (263 KB of MIDI, about 30,000 notes) failed to load with `out of memory`.
  So the harmonic data (early and late) was moved to **a file in the ROM, `nitrofs/voices_harm.bin`**,
  and **when a song is loaded, only the instruments in that song's program changes are read into RAM** (`voice_bank.c`).
  - The piano is always loaded. If memory runs short, only the piano is loaded and other instruments are played with the piano (error shown as `voices: ...`).
  - DEMO mode loads the instruments DEMO uses. The data is reloaded on every song change (the previous song's data is discarded first).
  - Measured (melonDS): 1812 Overture 209 KB / FREEDOM DiVE 130 KB / Umi no Mieru Machi 209 KB / DEMO 183 KB, all loaded during the song load.
    The program's static size went from 1.76 MB to 1.34 MB (smaller with every instrument per note than when only the piano was per note).
  - Synthesis load is unchanged (1812 peak 39.8%, FREEDOM DiVE peak 75% (a brief peak while waiting for the drums), no underruns).
  - `bank 209K` in the debug view is the amount currently loaded.
- **Note**: what is now per note is "the timbre at each pitch (the harmonic pattern)". The scrape of a bow or the noise at the instant of plucking (attack transients) themselves
  cannot be produced by the current method (summing harmonics). The early → late change of the time-varying timbre (T) does give the change in brightness of the attack.
- `voice_table.c` / `voice_extra.c` now hold only voice information (names, decay, number of harmonics, inharmonicity and so on). Regenerate them together with `voices_harm.bin`
  (if they do not match: `voices: file does not match build`).

### Aligning note starts within the hop (2026-11-27; tempo wobble in fast songs)

Report: in fast songs such as FREEDOM DiVE, the tempo feels slightly off.

- **Cause**: synthesis and drums both work in units of one hop (1024 samples = 31.3 ms), and note-ons were aligned to the start of the hop.
  Note starts spread from 0 to 31 ms after the MIDI time (uniformly, regardless of tempo). The faster the song, the more it stands out relative to the note spacing.
- **Measurement method** (`tools/timing_test/`): a test song with known timing (`make_timing_midi.py`; 16 piano notes, hi-hat every 150 ms)
  is recorded with `#define START_CAPTURE`, and `measure_onsets.py` measures the difference between each note's attack (the 50% point) and its MIDI time.
  The test song is placed in `nitrofs/midi/` only temporarily while recording and deleted afterwards (so the distributed ROM contains no songs).
- **Fix**
  - Drums: pass the position within the hop (in samples) to the ARM7 (`ev_off` in `drum_shared.h`) and add it to the original delay (half a hop) → **sample-accurate**.
  - Synthesis (piano and so on): scale only the first frame's level by s so that the 50% point of the attack lands on "MIDI time + half a hop"
    (`onset_tab` in `synth.arm.c`; the same delay as the drums, so both line up). Almost no extra load.
- **Results** (standard deviation of the spread; max − min in parentheses)

  | | Before | After |
  |---|---|---|
  | Drums | 9.1 ms (30 ms) | **0.02 ms** (0.07 ms) |
  | Piano (150 ms apart) | 9.1 ms (26 ms) | 4.7 ms (24 ms) |
  | Piano (16 notes at varying positions within the hop) | 10.1 ms (29 ms) | 6.0 ms (29 ms) |

  The average delays of piano and drums differ by 0.7 ms (they line up). The overall delay grows uniformly by about 15 ms (no effect on tempo).
- **Limit**: a note starting in the second half of the hop (from sample 512) has a two-step attack (quiet first, full in the next hop),
  leaving a 10–18 ms range depending on "where you hear the start". With 31 ms synthesis frames, scaling the level cannot move the shape of the attack
  (look-ahead using the previous frame does not help either). Exact timing would need half-size hops (512), roughly doubling the synthesis load
  (average above 70%, too slow for heavy songs), so it was not done.
- For comparison: `#define NO_SUBHOP` at the top of `player.c` restores the original behavior (start of the hop) for both note-on and release.

### Aligning releases within the hop too (2026-11-27)

Request: make note-off timing accurate as well.

- **Cause**: releases (note off, pedal up, damping the previous note on a re-strike) were aligned to the start of the hop, so note lengths were off by up to 31 ms.
- **Fix** (`release_note` in `synth.arm.c`): as with note-on, the decay is treated as starting at "MIDI time + half a hop",
  and the amount of decay at the frame center (the end of the hop) is computed with a fractional number of hops. For a release at position o within the hop (in samples):
  - o < 512: decay starts in this frame. Only the first frame uses the decay factor r^((512 − o)/1024)
  - o ≥ 512: this frame still counts as held; decay starts in the next frame with r^((1536 − o)/1024)

  (r is the decay per hop; the exponent joins continuously between 0 and 1). The fractional power of r is computed as √r in integers and joined with two straight lines (error under 0.1 dB, no FPU needed).
  The player passes the position within the hop before note-on, note-off and CC64 (`synth_set_event_offset`; it resets to 0 after one use).
- **Results** (same method as `tools/timing_test`; 20 C4 piano notes with release times shifted gradually within the hop; difference between the time the level falls to 50% and the MIDI time)

  | | Before | After |
  |---|---|---|
  | Release spread (standard deviation) | 7.9 ms | **1.5 ms** |
  | Max − min | 24.7 ms (a ±12 ms sawtooth over the position within the hop) | **4.9 ms** |

  The remaining ±2.5 ms comes from the frame-to-frame level being joined in the shape of the Hann window (a cosine) (the PC model also gives ±3 ms).
- Measurement note: with the nearest-bin method the level has a per-hop wobble (±10%), so the envelope is averaged over one hop before measuring the 50% point.

### Investigating the "crackling record" noise, and automatic gain (2026-11-27)

Report: "Overall there is noticeable noise like a crackling record. It has got worse since the SF extension."

1. **Recorded the sound made by the DS** (`#define START_CAPTURE seconds` saves `capture.wav` to the SD card from the start of the song, 16-bit stereo; `stream.c`).
   Analyzing La Campanella / Bond recorded with F (phase) on and off → **almost no steps in the waveform**, and the noise floor is the same with F on or off. The synthesis itself is clean.
2. **Recorded what the PC actually plays** (WASAPI loopback) and compared: many steps. In a sine test (`#define START_SINE` /
   `START_SINE_SKIP`, which stops synthesis), melonDS itself skips (jumps of a few samples, gaps of about 10 ms) **about 0.3 times per second**,
   regardless of DS load (the same with and without load). This is a property of the emulator.
3. **Main cause: the DS audio output is 10-bit** (melonDS `BitDepth = 1`, or Auto = 10-bit in DS mode; real hardware is the same).
   Solo piano peaks around 4500, using only 1/7 of the 16-bit range, so truncated to 10 bits
   **the SNR is only 28 dB at the median and 18 dB in quiet passages**. Decaying tails become "grainy and crackly".
   The recent improvements (T, I, S, F) made tails ring out longer and cleaner, which probably made this more noticeable.
4. **Fix: automatic gain** (in the output stage of `synth.arm.c`, applied to everything including drums). Measure each hop's peak in advance (1-hop look-ahead)
   and choose a gain that brings the peak to about 20000. Lowering is immediate (smoothly over the first 256 samples of the hop), raising is about 1 dB/s,
   range ×0.5 to ×6 (−6 to +15.6 dB). Each song starts at ×6.
   - Results (SNR after truncating to 10 bits): La Campanella **27.8 → 42.4 dB** (quiet passages 18.4 → 33.3 dB), Bond quiet passages 27.0 → 31.3 dB.
   - Loud songs are turned down instead, so they hit the soft clipper less (FREEDOM DiVE runs around ×0.75).
   - Load: about +30k cycles in the windowing stage (+1.5%). The debug view shows `AGC x gain` and the bottom line `G+`; tap the top third of the bottom screen in the debug view to toggle it.
   - Side effect: long soft passages are raised slowly (the dynamic range shrinks a little).
5. **Re-measured (night of 2026-11-27, after noise shaping)**: re-checked following the suggestion to "isolate the problem by just streaming a waveform from RAM by DMA".
   The DS sound channels already have the hardware read the ring buffer in main RAM (8 KB each for left and right = 4 hops) by itself,
   and the drums (ARM7) are added on the ARM9 side before going into the same buffer, so the output path already has this form.
   melonDS skips (2–33 missing samples) in a sine-only test (30 s × 2–3 runs each, WASAPI loopback):
   no synthesis 0.03/s, with synthesis 0.03–0.10/s, JIT on 0.03–0.07/s, TargetFPS = 59.8261 0–0.07/s.
   **Hardly affected by load, JIT or frame rate** (emulator side). Note that with melonDS's default TargetFPS = 60.0, it runs **0.28% faster than real hardware (59.8261)
   and the pitch is 0.28% sharp** (a 1000 Hz sine is heard at 1002.8 Hz). At 59.8261 it is 1000.0 Hz.
6. **Crackling when the number of notes suddenly increases (night of 2026-11-27)**: following the remark that "it happens most when the note count suddenly swells",
   investigated with a test song repeating silence → 8/24/48/88-note chords (piano, strings) (`000_swell_test.mid`, on the SD side).
   - Waveform made by the DS (`START_CAPTURE`): no steps even at the moment of an 88-note chord, no clipping. **The synthesis and output path are clean.**
   - With synthesis running as usual but the output replaced by a sine and recorded on the PC (`START_SINE` + `START_SONG`):
     **132 dropouts in 30 s with JIT off**, concentrated in the heavy chord sections, and the sine drops to 993.9 Hz (the emulator falls behind real time).
     **1 per 30 s with JIT on** (both runs).
   - Conclusion: when the DS load jumped, melonDS without JIT could not keep up with real time on this PC, and the PC-side audio dropped out.
     **Use melonDS with "Enable JIT recompiler" turned on in the CPU emulation tab of Config → Emu settings (in the settings file, `Enable = true` under `[JIT]`)**.
     On real hardware this does not happen unless the DS load (peak about 76%) goes over 100%.

### Overflow in high polyphony, and 11-bit-equivalent output (2026-11-27)

Report: overflow noise appears easily with high polyphony. Suggestion: look at the bit below the 10 bits and alternate two values one LSB apart
(with a carrier at 16 kHz or above) to get the equivalent of 11 bits and reduce the overflow.

1. **Cause of the overflow**: with 128 notes, the peak before the soft clipper reaches **110k–130k** (3.4–4 times the 16-bit range).
   The automatic gain only went down to ×0.5, so 50k–60k remained and clipped (clip around 1% in the debug view).
   Also, lowering the gain took the first 256 samples of the hop, so loud sounds at the start of a hop clipped before the gain had come down.
2. **Changes to the automatic gain**: the lower limit is now **×1/8** (−18 dB). The output is delayed by 256 samples (7.8 ms) so that
   **the gain has finished falling before the loud sound arrives** (it falls during the last 256 samples of the previous hop = true look-ahead).
   With 128 organ notes it goes down to ×0.15–0.22, and soft clipping becomes almost zero (clip 1.x% → 0.x%).
3. **Output equivalent to 11 bits or more (carrying the error forward)** (`out_span` / `ns_quant` in `synth.arm.c`):
   the suggested "alternate values one step apart to make the value in between", extended to the whole truncated fraction (first-order error diffusion, i.e. noise shaping).
   - Every sample, choose the 10-bit step c with `u = wanted value + previous error`, `c = round(u)`, `error = u − c`.
     The noise becomes (previous error − current error): smaller at low frequencies, pushed toward Nyquist (16 kHz).
     When the fraction is exactly 1/2, c and c+1 alternate (exactly the suggested 16 kHz carrier).
   - The DS mixer multiplies each 16-bit sample by the volume 127/128, the pan and the master 127/128 and truncates the fractions (following GBATEK's bit widths at each stage).
     To output step c exactly, this calculation is traced backwards into **a table of the 16-bit values that hit the middle of each step** (`q_tab`).
     The right channel (pan 127) leaks 1/128 into the left, so that amount is subtracted from the left value.
     Checked on the PC through both the GBATEK formula and melonDS's formula: every combination lands on the intended step (100% for both left and right).
   - The output recorded from melonDS, converted back to 10 bits with the same formula, was confirmed to be **bit-identical** to the values computed on the PC.
   - Results (La Campanella, 9 s, SNR per band)

     | Band | 10-bit (before) | Error carried forward | Difference |
     |---|---|---|---|
     | 20 Hz–1 kHz | 57.0 dB | **76.3 dB** | **+19 dB** (about 13 bits) |
     | 1–2 kHz | 49.0 dB | **60.1 dB** | +11 dB (about 12 bits) |
     | 2–4 kHz | 39.2 dB | 44.1 dB | +5 dB (about 11 bits) |
     | 4–6 kHz | 18.0 dB | 18.7 dB | ±0 |
     | 6–10 kHz | −0.6 dB | −3.3 dB | −3 dB |
     | 10–16 kHz | 1.0 dB | −4.3 dB | −5 dB (the noise pushed upward) |
     | Overall | 38.1 dB | **43.0 dB** | +5 dB |

     No tones at particular pitches (idle tones) appear in the noise (the difference between the maximum and median of the noise spectrum is 6 dB, previously 7 dB).
   - Load: the output stage was rewritten as a whole (removing the division in the gain ramp), so even with the error carried forward it stays at about 270k cycles per hop, as before.
   - Toggled by tapping the middle third of the bottom screen in the debug view (`N+` / `N-` on the bottom line). `#define START_NO_NS` turns it off at start-up.
   - Real hardware uses the same formula (GBATEK), so the effect should be the same (not checked). Use melonDS with audio interpolation set to "None" (the default)
     (interpolation moves values away from the middle of the steps and reduces the effect).

### Bug fix: about 0.7 s of noise on the first chord of the first song (2026-11-27)

- Cause: the automatic switching of "exact placement (P)". The first chord of the first song right after start-up is heavy because the caches are cold,
  and it kept falling back to the lighter method and returning, hop after hop. The two methods give slightly different harmonic frequencies within a frame,
  so the phases went out of line where switched hops overlapped, making noise. From the second time on it was already on the lighter method, so it did not happen.
- Fix: P made no audible difference, so it is **off by default (the original method)** again. Even when it is on, once it has fallen back to the lighter method **it does not switch back for the rest of the song**.
- Checked (melonDS): 1812 Overture right after start-up: no underruns around the first chord or after one minute, peak 38.3%.

### Bug fix: the falling notes disappear after running for a long time (2026-11-27)

- Cause: the playback position `stream_play_position()` was computed as "the count of the /64 timer (16384 per hop) counted in a `u32`, divided by 16".
  The count wraps past 2^32 to 0 **about 2.28 hours after start-up** (2^32 / 16384 hops), so the position (in samples)
  wrapped back at 2^28. The song's start position in `player.c`, `start_hop × 1024`, does not wrap, so the difference, "the position within the song", stayed negative,
  and the note display stood still at time 0 and drew nothing (the sound is driven by `play_hop`, so it kept playing normally).
  Once this happened, no song chosen afterwards was displayed either.
- Fix: count the position **directly in samples** from the hop number and the count within the hop (it wraps at 2^32 samples ≈ 36 hours,
  in step with `start_hop × 1024`, so the difference is always correct). `stream_ticks()` is now used only for differences (load measurement).
- Checked (melonDS): for testing, `TEST_HOP_START` was defined to start the hop number 44 seconds before the wrap, and the 1812 Overture was played.
  Before the fix, at 1:11 the keys lit up but no notes appeared (reproduced); after the fix, notes keep flowing even at 2:08.

### Reading songs from the SD card a little at a time (2026-11-27; black MIDI support; from the suggestion "prepare bins, read sequentially, and refill emptied bins with new notes")

Report: the black MIDI "Grains of Sand" (Andrew Huang) placed on the SD card would not play.

- **The cause was memory**: with the read-the-whole-song design, Grains of Sand (1.4 MB, 205,000 notes, 426,000 events) needed
  about 6.4 MB while loading (the file + the unconverted table) and about 2.4 MB for the note-display list. The DS has about 1.8 MB free.
  The synthesis load is not a problem (at most 45 notes held at once, 532 note-ons per second).
- **Design (bins = a ring buffer)** (`midi.c` / `midi.h`):
  - Per-track readers (64 KB in total, split by the number of tracks; at least 1 KB per track) read the file from the SD card a little at a time,
    merge all tracks in tick order (same tick: by track order, then order of appearance), and put events converted to sample positions into the ring.
  - The ring holds 65,536 events (512 KB; smaller if that cannot be allocated). There are three readers (playback, the 1-hop drum look-ahead, and the note display 1.5 s ahead),
    each reading by sequence number. **What playback has passed is freed** (`midi_release`), and the main loop reads ahead to 2 s every frame (`player_pump`).
  - Timing: when the song is chosen, the skim collects the tempo changes of all tracks into a table (`tempo_map`), and tick → sample is computed from it,
    with exactly the same integer arithmetic as the old one-shot conversion (Σ Δtick × tempo, × 32728 ÷ (tpb × 10⁶)).
  - The memory needed is almost constant regardless of song length (about 0.6 MB + the tempo table).
- **Note display** (`notes_view.c`): the whole-song note list is gone. The display reads the same ring with its own sequence number, adds notes to "held notes" on note-on,
  and sets their ends on note-off (the newest note with the same channel and pitch) while drawing new lines. Lines whose time has not yet been read from the SD card are not drawn until it has.
- **Seeking** (`player_seek`): the file is read from the start to apply programs, volume, pedal and bend up to the target, and the notes held at that point (up to 512)
  are handed to the note display (long-note bars continue from where they are). Reading up to the target takes time, so audio is muted meanwhile (`stream_mute_begin/end`).
- **Checked on a PC**: the old `midi.c` (stable version) and the new `midi.c` were compiled on the same PC, and for all 13 songs on the SD card the event sequences
  (including Grains of Sand with 426,000 events and La Campanella with 1235 tempo changes) and the length and counts were **byte-identical**. This was checked while reading and freeing the ring in small steps, wrapping it many times.
- **Checked (melonDS)**

  | Song | Load | Result |
  |---|---|---|
  | Grains of Sand (205,000 notes, 6:24) | 2.56 s (skim) | Played to the end, **no underruns**, peak 79.3% (116–123 notes and about 1300 harmonics at once; note-ons alone peak at 420k cycles in one hop). Moves on to the next song at the end |
  | 〃 seek to 90% | — | Plays from around 5:45, no underruns |
  | 1812 Overture (30,000 notes) | **0.46 s** (previously 1.58 s) | Seek to 50%: plays from around 7:14, no underruns, long-note bars continue |
- For investigation: `#define START_SEEK_PCT n` (seek to n% five seconds after start-up); the song line in the debug view shows `trk <tracks> <load time>`.
- Limits: still up to 64 tracks (some black MIDIs have hundreds). Seeking reads the file from the start up to the target,
  so the silence grows with song size (near the end of Grains of Sand, probably a little over 2 s, about the same as the skim; not measured). The SD read speed on real hardware has not been checked.

### Bug fix: with black MIDI, the note display flickered and some notes did not sound (2026-11-28)

Report: the note display flickers (is the screen being rebuilt while reading from the SD card, or is there a periodic addressing error?).
Some notes do not sound (is the voice buffer overflowing?).

- **Cause of the flicker**: the per-frame read-ahead from the SD card (`player_pump`) had been placed **before** the note-display update.
  The note display assumes it rewrites the scroll position right after VBlank, so when SD reading delayed it, the scroll position changed while the screen was being drawn,
  and the picture shifted between the top and bottom. Also, lines not yet read were left undrawn, so old content from the previous lap (256 lines earlier) could show.
  - Fix: the read-ahead now comes **after** the note display. Lines not yet read are cleared for now (and redrawn once read).
- **Cause of the missing notes** (exactly as suggested, "the slots overflowed"): when all 128 polyphony slots were full, the quietest note was replaced,
  but a note struck in the current hop has not sounded yet, so its level counts as 0. When several new notes arrived in a hop with the slots full,
  each one replaced the previous new note, and only one new note per hop survived.
  Grains of Sand has 532 notes per second with a median length of 25 ms, and the release tails (about 0.5 s until silent) keep all 128 slots full.
  - Fix (`synth_note_on`): notes that have not sounded yet (st 1) are never replaced. The quietest released note (a tail) is replaced first,
    otherwise the quietest held note.
  - The debug view's event line shows `ev st<replaced>/<held notes stopped>/<lost before sounding>`. For comparison, `#define STEAL_OLD` at the top of `synth.arm.c`.
  - Checked (melonDS, first 94 s of Grains of Sand):

    | Method | Replaced | Held notes stopped | Notes lost before sounding |
    |---|---|---|---|
    | Before | 823 | 0 | **823** (every replacement) |
    | After | 4667 | 0 | **0** |
- Notes below A0 (448 in Grains of Sand) are not played, as in the original.

### Bug fix: striking the same note twice, the later note was stopped by the earlier note's note-off (2026-11-28)

- **Cause**: a note-off released **every** note with the same channel and pitch. In songs that strike the same note again while it is held (unison, black MIDI),
  "strike → strike the same note again → the first note-off" also stopped the second note (still held).
  On top of that, re-strike (S) stops the first note at the second strike, so nothing sounded at that pitch from the first note-off until the second.
- **Fix** (`synth_note_off` / `synth_note_on`):
  - A note-off releases **only the oldest of the held notes** with the same channel and pitch.
  - When the same note is struck again while the previous one has not had its note-off yet (it is stopped by re-strike or merged by re-trigger),
    **one note-off is swallowed** later so that it does not stop the new note (`off_owed[channel][pitch]`). Cleared by all-notes-off (CC120/123) and on song changes.
- **Effect** (replayed from the event sequence on a PC: a pitch should sound while "struck > released"; the time it should sound but nothing does, summed):

  | Song | Before | After |
  |---|---|---|
  | Grains of Sand | **1533 s** | 0 |
  | 1812 Overture | **60 s** | 0 |
  | La Campanella | 2 s | 0 |
  | Bond, FREEDOM DiVE, Galaxy Express 999 | 0 | 0 |
- **Checked (melonDS, recording what the PC played)**: the same note struck at 0.5 s and 1.0 s, with note-offs at 1.1 s and 2.5 s. Level of the second note after the first note-off:
  piano −43.9 dB → **−12.5 dB** (keeps sounding while decaying), organ −24.3 dB → **−2.9 dB**. Grains of Sand for 94 s: no underruns, no notes lost before sounding, peak 64.6%.
  For comparison, `#define NOTEOFF_OLD` at the top of `synth.arm.c` (the old rule).
- The recording feature (`START_CAPTURE`) could not save, because the SD folder had grown and melonDS's SD image had no room to write 1 MB, so the PC-side recording (WASAPI loopback) was used instead.

### Version number and release ROM (2026-11-28; first public release 0.9.0)

- The version number is defined only in `IFFTMIDI_VERSION` in `arm9/source/version.h`. It is used for the bottom-screen header (`iFFT MIDI DS v0.9.0`), the start-up message,
  the ROM banner (the Makefile reads it from `version.h`: `iFFT MIDI DS / iFFT additive GM synth v0.9.0 / ghostinkoma`) and the release file name.
- Numbering is `0.feature.fix`; below 1.0.0 means still in development. 0.9 because the features planned for a GM sound module (128 notes, stereo, all instruments, streaming, display, seeking)
  are in place, but neither real hardware nor the sound after the streaming rewrite has been checked yet. 1.0.0 will come after confirming it on real hardware.
- `tools\make_release.ps1`: checks that no test `#define` is left (the first 5 lines of each .c file), builds, puts the ROM at `release\iFFTMIDI_v<version>.nds`
  and regenerates `release\SHA256SUMS.txt` (stops if that version already exists; `-Force` overwrites). Per-version notes are written by hand in `release\README.md` / `README_JP.md`.
- The publishing script (`tools\make_publish.ps1`) copies `release\` as `DS\release\`. `!release/*.nds` was added to `.gitignore` so that only the release ROMs go into the repository.
- 0.9.0: `iFFTMIDI_v0.9.0.nds` (2,806,784 bytes, SHA-256 `72f57150…6247d1e`).

### English user interface (2026-11-27)

Request: "Make the UI entirely English. It is mostly playback and song titles, so Japanese users will not mind most of the words."

- Bottom-screen labels: 作曲 → `Composer`, 編曲 → `Arranger` (`File` was already English). DEMO texts (`Test performance`, `Voice`, `Keys`, `L: back to MIDI`).
- Bottom line: 音切れ → `Underrun n`, number of sounding notes 音n → `Vn`. The debug view was already in English.
- Titles, composers and arrangers are shown exactly as written in `SongList.txt` (Japanese is shown too). The font is still the Shinonome font.

### Tap the seek bar to play from that point (2026-11-27)

Request: "Add a feature where tapping the seek bar plays the song from that point."

- Tapping the progress bar on the bottom screen (around y = 138, with 9 / 4 pixels of slack above and below) plays from "fraction from the left end of the bar × song length"
  (`infoscreen_hit` → `player_seek`). It also starts playback when stopped. The bar is at the same position on the cover-image screen.
- **Restoring the state at the target** (`player_seek` in `player.c`): stop sounding notes and drums, reset the channels to their defaults, then
  walk through all program changes, control changes (except CC120/123) and pitch bends from the start of the song up to the target, applying each one.
  Program, volume, pan, pedal and bend range end up exactly as if the song had been played from the start. Notes struck before the target that would still be sounding are not played (playback resumes from the next key strike).
- The target is aligned to a hop (1024 samples = 31.3 ms), and the next hop to be synthesized becomes that hop of the song (`seek_pending`; `player_tick` adjusts `start_hop`).
  The note display redraws automatically when the position jumps (existing behavior).
- Checked (melonDS): Bond to 75% (1:23), and the 1812 Overture (about 30,000 notes, 28 tracks) to the middle (about 7:10). No dropouts in either, and the note display flows from the target.
  Seeking from the stopped state was not checked, because key input (A) could not be delivered to melonDS by the automated test (it goes through the same code).
- Change to the touch assignments: tapping the upper / lower half of the bottom screen used to toggle automatic gain / noise shaping; this now works **only in the debug view (SELECT)**.

### Cover images (a JPEG with the same name as the song; 2026-11-27)

Request: "If the SD folder has a JPEG with the same name apart from the extension, process it at the start of playback and show it during play."

- For a song `X.mid`, look for `X.jpg` (or, if none, `X.jpeg`) in the same folder (`cover.c`). FAT does not distinguish upper and lower case.
- **Display** (`infoscreen.c`): while playing, the image fills the bottom screen (fitted to 256×192 keeping the aspect ratio, black bars). A dark band at the top (about 3/8 brightness)
  shows one line of the title and the song number; a dark band at the bottom shows the seek bar, time, PLAY/STOP and the status line. Tapping the image switches to the song-information screen and back.
  The top screen stays the note display.
- **Our own JPEG decoder** (`jpeg_dec.arm.c`, about 800 lines; there was no DS library at hand, and nothing was downloaded):
  - Baseline (SOF0/1), Huffman, 8-bit. Grayscale, YCbCr with any subsampling (4:4:4 / 4:2:2 / 4:2:0 and so on), restart markers.
  - Unsupported cases are errors and no image is shown: progressive (`progressive JPEG not supported`), arithmetic coding, 12-bit, CMYK, scans split per component.
  - The whole image is never decoded into memory; each MCU is reduced and placed into 256×192 by nearest neighbor (memory needed: the 96 KB output plus about 30 KB of tables).
  - Large images are reduced by 1/2, 1/4 or 1/8 during the inverse transform. The average of r pixels can be computed **exactly** as a sum of the DCT coefficients weighted by
    "(C(u)/2) × the average of the cosines", so it gives the same result as doing an 8×8 IDCT and then averaging, while computing only over the range of non-zero coefficients (1/8 uses DC only).
    At full size, the same integer IDCT as stb_image is used.
  - The DS has no divide instruction, so chroma positions are aligned with shifts.
- **Checked on a PC** (the same source compiled with Visual Studio and compared with PIL, in steps of 5 bits per RGB channel):

  | Image | Result |
  |---|---|
  | 4:4:4 and grayscale (full size) | At most 1 step off (practically identical) |
  | 4:2:2 and 4:2:0 | 0.4 steps on average (PIL interpolates chroma smoothly, this uses nearest neighbor; the expected difference) |
  | Reduced by 1/2 and 1/4 (4:4:4) | At most 1 step off from PIL's full decode box-averaged |
  | Odd sizes (403×301), restart markers, enlargement (97×61), 1/8 (2400×1800) | Correct |
  | Progressive | `progressive JPEG not supported` |
  | Decoding 7 blocks at a time | Byte-identical to decoding in one go |
- **Speed**: decoding 1280×720 (4:2:0) all at once at the start of the song took 1.66 s at first, and 0.93 s after the reduction maths was fixed (reading the file took 17 ms; the rest is reading the Huffman codes and computation).
  That would lengthen the silence at the start of the song by the same amount, so the image is now **decoded 96 blocks (about 4 ms) per frame while playing** (`jpeg_begin` / `jpeg_step` / `jpeg_end`, `cover_step`).
  Loading a song only opens the file and reads the headers.

  | Song + image (melonDS) | Time until shown | Dropouts | ARM9 peak |
  |---|---|---|---|
  | La Campanella + 1280×720 (reduced to 1/4) | 3.7 s | 0 | 33.9% |
  | FREEDOM DiVE (the heaviest song) + a 500×375 random-noise image, quality 95, 4:4:4 (full size; the heaviest case per block) | 1.5 s | 0 | 65.0% |
  | Test song + progressive JPEG | Not shown (the reason appears in the debug view) | 0 | — |
- The `cover` line in the debug view shows the image size, the reduction factor and the time taken to decode (or the error).
- Memory: the 96 KB of pixels is allocated each time a song is loaded and freed before the next song is loaded (to leave memory for reading large MIDI files). About 30 KB of tables while decoding.

### Time-difference stereo (2026-11-27; from the question "is stereo by phase difference possible?", ideas A and B)

- **How**: delaying the right channel by τ is the same as delaying the phase of a harmonic at frequency f by 2πfτ in the right channel only. The synthesis builds
  `Z = L + jR` with a single complex iFFT, so placing each harmonic with **phase +πfτ on the left and −πfτ on the right** (keeping the overall timing unchanged)
  adds an interaural time difference (ITD) without any extra iFFTs. The phase is 2^32 per turn, so
  offset = harmonic bin position (16.16) × factor, multiplied in 32 bits (the overflow is a whole number of turns, so the angle is still correct).
  The offset is constant per note, so phases join up across hops, and it works together with "phase from a common clock (F)".
- **A. Pan (CC10)**: a time difference is added to the level-difference pan (unchanged). Pan 0 (left) gives +0.5 ms (right delayed), 127 (right) −0.49 ms, center 0.
- **B. Keyboard position**: only for piano voices (GM category 0 = programs 0–7) on channels whose CC10 is centered (64):
  +0.25 ms (to the left) at A0, 0 at the middle of the keyboard, −0.25 ms (to the right) at C8. Solo piano without pan settings spreads left and right.
- **Only harmonics below 1.5 kHz** (below bin 94) get the time difference. People judge direction from the interaural phase difference only up to about 1.5 kHz; above that they use level differences.
  At first every harmonic got it, but with 128 piano notes (the heaviest case, with B on every note) harmonic placement grew by 21%, the peak reached 82.8%, and re-striking 128 notes every 2 s caused 12 underruns.
  Limiting it to below 1.5 kHz brought underruns to 0. It also avoids cancellation in the treble when left and right are summed (the DS's own speakers, or listening in mono).
- The time differences are smaller than the ear's maximum (about 0.65 ms), because summing left and right creates notches every 1/(2τ) Hz (1 kHz, 3 kHz… for 0.5 ms).
  The effect is strong on headphones and small on the DS's own speakers. Drums (PCM from the ARM7) still use level difference only.
- On by default. Toggle by tapping the bottom third of the bottom screen in the debug view (`W+` / `W-` on the bottom line). `#define START_NO_ITD` turns it off at start-up.
  To keep the bottom line within 30 characters, `CPU 34/47%` became `CPU34/47%`.
- **Checked** (the DS output was recorded and the delay measured by cross-correlating left and right; + means the right is later)

  | Segment | Expected | Measured (on) | Measured (off) | Right / left level |
  |---|---|---|---|---|
  | Piano C2, center | +5.37 samples (+164 µs) | **+5.34** | +0.05 | 1.01 |
  | Piano C6, center | −3.67 (−112 µs) | **−3.69** | +0.04 | 1.01 |
  | Piano C4, center | +0.85 (+26 µs) | **+0.87** | +0.04 | 1.02 |
  | Strings C4, pan 32 | +8.18 (+250 µs) | **+8.19** | +0.05 | 0.51 |
  | Organ C4, pan 100 | −9.20 (−281 µs) | **−9.06** | +0.02 | 2.18 |

  At pan 0 the right channel is almost silent from the level difference (0.07), so the time difference does not affect what is heard.
- **Load** (melonDS): 128 piano notes (re-struck every 2 s): off peak 74.0% → on 79.5% (harmonic-placement peak 880k → 1,010k cycles), no underruns.
  FREEDOM DiVE for 69 s: peak 66.6%, no underruns.

### Measurements: stream (melonDS 1.1, 2026-11-26)

| Stage (ARM9 cycles / hop) | 4 notes, 59 harmonics | 127 notes, 4800 harmonics |
|---|---|---|
| Harmonic placement (paint) | about 17,000 | about 338,000 |
| iFFT | about 417,000 | about 417,000 |
| Window, OLA, clip | about 62,000 | about 62,000 |
| **Total (average)** | **about 496,000 (17.3%)** | **about 817,000 (28.5%)** |
| Peak (including note-ons at the start of a bar) | 17.8% | 46.7% |

- No underruns in either. The 127-note measurement used 28 layers (built temporarily with `PAD_LAYERS_INIT 28`).
- Turning on 112 notes at once at the start of a bar takes about 490k cycles for that alone.
  The stream is synthesized 2 hops ahead, so this peak is absorbed.
- How it improved:
  - When pow / exp (software floating point) were computed on every note-on, the peak was 105%. → Table lookups at start-up: 56%.
  - The note table (128 × 40 bytes = 5 KB) was scanned in full every time and did not fit in the 4 KB data cache, so it was slow.
    → Splitting only the search values into a 512-byte array: 46.7%.

### Measuring the iFFT by itself

Two 2048-point iFFTs are run and their cycle counts shown.
   - `as-is` … the original repository's `ifft_q15`, unmodified (data in main RAM)
   - `fast` … `ifft_fast`, optimized for the DS
   - The outputs for a random spectrum are compared; `BIT-EXACT (0 diff)` means exactly the same result.
   - Emulator figures are a guide. Check exact values on real hardware.

### Measurements (melonDS 1.1, 2026-11-26)

| Version | Cycles | Time | Load (share of one hop) |
|---|---|---|---|
| as-is | 927,282 | 13.8 ms | 32.4% |
| fast | 405,446 | 6.0 ms | 14.1% (2.28× faster) |

- The output matches the original code bit for bit (all 4096 values of a random spectrum).
- In a single-bin check, `re[0]` is 1990 rather than the ideal 2000 because of the original code's rounding (truncating `>>15` at each stage); it is the same in both versions.

### What ifft_fast does

The original formulas, rounding and order of operations are unchanged; only where things live and how the loops run were changed.

1. The work arrays (16 KB), cos/sin tables, bit-reversal table and code are all placed in **ITCM** (32 KB of fast memory).
   As it was, the 24 KB of data did not fit in the 4 KB data cache, and waiting for main RAM made it slow.
2. Butterflies that use the same cos/sin values are run together, reducing table reads.
3. Butterflies with twiddle factors (32767, 0) and (0, −32767) use equivalent formulas without multiplication (stages 1–2 have no multiplications).
4. The sign flip on the input (conjugation) is folded into the bit-reversal reordering.

What remains is almost entirely multiplication time (SMULL/SMLAL), so it is hard to make it much faster while keeping bit-exact results.
Going faster would need methods that change the result slightly, such as radix-4.

**Note**: ITCM cannot be read by DMA. Synthesis results are copied into a main-RAM buffer before being handed to the sound DMA.
About 6 KB of ITCM remains free.

---

## Folder layout

```
iFFTMIDI/
├─ Makefile          top level (includes BlocksDS's rom_arm9arm7 layout)
├─ Makefile.arm9     ARM9 settings
├─ Makefile.arm7     ARM7 settings
├─ nitrofs/SongList.txt  list of titles and authors (same format as the original)
├─ nitrofs/voices_harm.bin  harmonic data for the voices (only the instruments a song needs are loaded; made by make_voices.ps1)
├─ tools/gm_extract/      SoundFont → voice data extractor (modified original tool; regenerate with make_voices.ps1)
├─ compare/               old ROMs for comparison
├─ docs/                  study notes, public READMEs (README_github_EN/JP.md), licenses (LICENSE_DS_EN/JP.md), bug-fix history (Japanese / English), this development log in English (DevLog.md)
├─ tools/make_publish.ps1 assembles the files to put on GitHub in D:\hobby\DS\publish\DS (no songs or build output; the only ROMs are the release ones in release\)
├─ tools/make_release.ps1 puts the release ROM at release\iFFTMIDI_v<version>.nds and writes SHA256SUMS.txt
├─ release/               release ROMs, per-version notes (README.md / README_JP.md), SHA256SUMS.txt
├─ build.ps1         build
├─ run.ps1           start in melonDS
├─ arm9/source/      ARM9: iFFT synthesis, MIDI parsing, screens
│   ├─ main.c           mode switching, screens, benchmark
│   ├─ midi.h / midi.c           reading SMF from the SD card a little at a time (per-track readers, merged in time order, ring buffer)
│   ├─ player.h / player.c       finding songs (NitroFS / SD) and playback
│   ├─ demo.h / demo.c           test phrase (DEMO mode)
│   ├─ screens.h / screens.c     top/bottom screen setup (BG assignment, debug-view switching)
│   ├─ notes_view.h / .c         falling notes on the top screen (scrolling) and the keyboard
│   ├─ infoscreen.h / .c         song information on the bottom screen, the cover-image screen, seek-bar hit testing
│   ├─ cover.h / cover.c         finds the JPEG with the same name as the song and decodes it a little at a time
│   ├─ jpeg_dec.h / jpeg_dec.arm.c  small JPEG decoder (baseline, with reduction, can decode a little at a time)
│   ├─ text.h / text.c           drawing UTF-8 text (decoding u8g2-format fonts)
│   ├─ font/                     Shinonome fonts 16×16 / 8×16 (copied from the original repository)
│   ├─ stream.h / stream.c       audio stream (ring buffer + hop timer)
│   ├─ synth.h / synth.arm.c     iFFT palette synthesis (window, OLA, soft clip)
│   ├─ voices/voice_table.c / .h  GM voice data (1277 voices; generated by tools/gm_extract)
│   ├─ voices/voice_extra.c       extra voice data (late harmonics, inharmonicity)
│   ├─ voices/drum_data.c / .h    the original repository's drum ADPCM data (about 300 KB)
│   ├─ drum.h / drum.c           ARM9 side of the drums (PCM decoding at start-up, talking to the ARM7)
│   ├─ ifft_q15.h
│   ├─ ifft_q15.arm.c   the original repository's FFT (for comparison; compiled in ARM mode)
│   ├─ ifft_fast.h
│   └─ ifft_fast.arm.c  fast FFT (placed in ITCM, same results as the original)
├─ common/drum_shared.h   definitions shared by the ARM9 and ARM7 (drum shared area, FIFO commands)
└─ arm7/source/      ARM7: sound control and drum mixer (drum_mix.arm.c)
    └─ main.c
```

---

## Important: Thumb and ARM mode

By default, BlocksDS compiles C code in **Thumb mode** (16-bit instructions: smaller but with fewer features).

- The ARM9's DSP extension instructions (`SMULWB`, `SMLAWB`, `QADD` and so on) **are only available in ARM mode**.
- Name files with heavy loops (FFT, harmonic placement, mixer) **`*.arm.c` / `*.arm.cpp`**.
  `-marm` is then added automatically.
- Confirmed: the butterflies in `ifft_q15.arm.c` and `ifft_fast.arm.c` compile to `SMULL` / `SMLAL` instructions.
- Mark things that should go in ITCM / DTCM with libnds's `ITCM_CODE` / `ITCM_BSS` / `DTCM_BSS`.

The ARM7 (ARM7TDMI) has no DSP extension instructions (it does have `SMULL`).

---

## Updating the tools

```powershell
$env:MSYSTEM='UCRT64'; D:\hobby\DS\msys64\usr\bin\bash.exe -lc "/opt/wonderful/bin/wf-pacman -Syu"
```

If `wf-pacman` itself was updated, run the same command again.

---

## Plans (ideas)

1. ~~ARM9: build the audio stream and replace the sine wave with iFFT output~~ (done)
2. ~~Port the voice data and replace the test voices~~ (done; the original repository was fetched for reference into `D:\hobby\DS\ref\iFFT_MIDI`)
3. ~~Port the MIDI player (reading from NitroFS / the SD card)~~ (done)
4. ~~ARM7: build a software mixer for the drum ADPCM~~ (done). Handing the overflow to hardware channels can come later if needed
5. ~~Song titles (Shinonome font) and the note display~~ (done)

## License

Code derived from the original repository (`ifft_q15.arm.c` and others) is under the MIT License (Copyright (c) 2026 ghostinkoma).

The terms for the `DS` folder published as the DS version are in `docs/LICENSE_DS_JP.md` / `docs/LICENSE_DS_EN.md` (published as `DS/LICENSE_JP.md` / `DS/LICENSE.md`):
**personal, non-commercial use is free; contact the author in advance for commercial use**.
The SoundFont-derived voice data, TinySoundFont, the stb_image inverse-DCT computation, the Shinonome fonts and BlocksDS are each under their own license.
