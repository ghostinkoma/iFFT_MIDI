# iFFT MIDI DS — releases

English | [日本語](README_JP.md)

Ready-to-run ROMs of iFFT MIDI DS. Download the `.nds` file and run it in melonDS or on a DS with a flash cartridge.
For details, see the [main README](../README.md).

| Version | Date | File | Notes |
|---|---|---|---|
| **0.9.0** | 2026-11-28 | [iFFTMIDI_v0.9.0.nds](iFFTMIDI_v0.9.0.nds) | First public release |

Checksums (SHA-256) are in [SHA256SUMS.txt](SHA256SUMS.txt). On Windows you can check with `Get-FileHash iFFTMIDI_v0.9.0.nds`.

## About the version number

`0.feature.fix`. Versions below 1.0.0 are still in development: the middle number goes up when a major feature is added, the last one for fixes only.
1.0.0 will come after the ROM has been confirmed to work on real hardware.

## What you need

- **No MIDI songs are included.** Put your own `.mid` files on the SD card (in melonDS, a folder on your PC).
- melonDS 1.0 or later (tested with 1.1), or a DS / DSi / 3DS with a flash cartridge or TWiLight Menu++ (real hardware not yet tested).

## Quick start (melonDS)

1. **Config → Emu settings**: turn on **Enable JIT recompiler** (CPU emulation tab). In the DLDI tab, turn on **Enable DLDI** and **Sync SD to folder**, then choose a folder.
2. **Config → Audio settings**: Interpolation **None**, Bit depth **Auto** or **10-bit**.
3. Put `.mid` files in that folder (optionally `SongList.txt` for titles, and a `.jpg` with the same name as a song for a cover image).
4. `File → Open ROM` → `iFFTMIDI_v0.9.0.nds`. Restart melonDS after adding files.

## 0.9.0 (2026-11-28) — first public release

- iFFT additive synthesis GM sound module: 128 melody notes + 48 drum voices, stereo 32728 Hz, all 128 GM programs with per-semitone harmonic data (from GeneralUser GS).
- Plays SMF format 0 / 1 **while reading from the SD card**, so large songs such as black MIDI (tested: Grains of Sand, 205,000 notes) play.
- CC7 / CC11 / CC10 / CC64, pitch bend (RPN 0), sample-accurate drum timing, note on/off within a hop.
- Automatic gain and noise shaping (11–13-bit-equivalent output from the DS's 10-bit DAC); time-difference stereo.
- Top screen: falling notes and keyboard. Bottom screen: title / composer (`SongList.txt`), seek bar (tap to jump), and a cover image from a same-name JPEG.
- English user interface (titles in `SongList.txt` can be Japanese).

### Known limitations

- Not yet tested on real hardware.
- Up to 64 tracks per song and 128 songs. Notes below A0 are not played.
- Progressive JPEG covers are not supported (re-save as baseline).
- Seeking re-reads the song from the start, so it takes longer in very large songs (silent meanwhile).

## License

Free for personal, non-commercial use; contact the author in advance for commercial use. See [LICENSE.md](../LICENSE.md).
The voice data is derived from GeneralUser GS (S. Christian Collins) and follows its license.
