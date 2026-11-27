# Bug-fix history (iFFT MIDI DS)

English | [日本語](バグ修正履歴.md)

Bugs and sound-quality problems, with their causes and fixes (newest first). Everything was checked in melonDS 1.1; nothing has been checked on real hardware yet.
The full story and measurements are in the sections with the same headings in [DevLog.md](DevLog.md).

| Date | Symptom | Cause | Fix |
|---|---|---|---|
| 2026-11-27 | Crackling where the number of notes suddenly increases (melonDS) | The waveform made by the DS was clean (no steps and no clipping even with 88-note chords). When the DS load jumped, melonDS without JIT could not keep up with real time and the PC-side audio dropped out (132 times in 30 s; a 1000 Hz test sine came out at 993.9 Hz) | Enable JIT in melonDS (down to 1 dropout per 30 s, which is melonDS's own glitching). No code change |
| 2026-11-27 | After running for a long time, the falling notes disappear (the sound keeps playing; once it happens, every later song is affected too) | The playback position was counted in timer ticks (16384 per hop) in 32 bits, so it wrapped about 2.28 hours after start-up and the in-song position stayed negative | Count the position directly in samples (it wraps only after about 36 hours, in step with the song's start position, so the difference is always right). `stream.c` |
| 2026-11-27 | Clipping (overflow) noise with high polyphony | With 128-note chords the peak reached 3–4 times the 16-bit range, which the automatic gain's lower limit (×1/2) could not bring down. The start of a hop also clipped before the gain had finished falling | Lower limit of the automatic gain set to ×1/8; output delayed by 256 samples so the gain finishes falling during the previous hop (look-ahead). Also, the rounding error of the 10-bit output is carried into the next sample, giving the equivalent of 11–13 bits (SNR +19 dB below 1 kHz) |
| 2026-11-27 | Note lengths off by up to 31 ms (releases aligned to the start of the hop) | Releases (note off, pedal up, release on re-strike) were all processed at the start of the hop | The release time is computed from the position within the hop, and the first frame's decay uses a fractional number of hops. Spread 7.9 ms → 1.5 ms |
| 2026-11-27 | About 0.7 s of noise on the first chord of the first song | The automatic switching of "exact harmonic placement (P)" flipped back and forth every hop on the heavy first chord right after start-up, and the overlap at each switch put the phases out of line | P is off by default. Even when on, once it has fallen back to the lighter method it stays there for the rest of the song |
| 2026-11-27 | Overall noise like a crackling vinyl record | The DS audio output is 10-bit, so quiet songs (peak around 4500) had an SNR of only 18–28 dB and decaying tails sounded grainy | Automatic gain (raises quiet songs and lowers loud ones). La Campanella: SNR 27.8 → 42.4 dB |
| 2026-11-27 | The 1812 Overture would not play when chosen a second time (`out of memory`) | Not a memory leak but fragmentation: a voice table allocated during loading stayed in the middle of the heap, so a large contiguous block was no longer available | Allocate the voice table at start-up. Write the converted MIDI event table into the same area as the unconverted one, removing one large allocation |
| 2026-11-27 | Tempo wobbles in fast songs (such as FREEDOM DiVE) | Notes started at the beginning of a hop (31.3 ms), spreading them by 0–31 ms | Drums: pass the position within the hop to the ARM7 for sample accuracy. Melody: set the first frame's volume so that the attack lands at the right moment |
| 2026-11-27 | The repeated notes at the start of La Campanella did not sound like new key strikes (they swelled instead) | Re-striking the same note kept the same slot and phase and only reset the volume | For decaying voices, a re-strike is played as a new key strike and the previous note is damped (↓ restores the original behavior) |
| 2026-11-27 | Repeated octaves sounded different every time | Phases were chosen at random for each key strike, so harmonics at the same frequency randomly reinforced or cancelled each other | Each harmonic's phase is set from "a common clock × frequency" (↑ restores the original behavior) |
| 2026-11-27 | Unnatural beating in the low-mid range | When each harmonic is put in the nearest bin, its offset from the bin makes the level wobble after overlap-add | Added a method that places harmonics at their exact positions (P; off by default because it is heavy; toggled with R) |
| 2026-11-27 | Harsh, grainy high notes | Output was 24000 Hz, and the DS mixer (32728 Hz) converted it without interpolation | Output at 32728 Hz, one-to-one with the mixer |
| Early development | Audio dropout right after loading a song | After the silent period, synthesis restarted from the next hop and missed it when little time was left in the current hop | Insert one silent hop before restarting |
| Early development | When synthesis was heavy, the screen and buttons froze too | The code kept synthesizing to catch up | Synthesize at most 2 hops per call |
| Early development | Dropouts in drum-heavy songs (183 times) | The ARM7 (33 MHz) decoded ADPCM for every hit and added straight into a buffer in main RAM (ARM7 load 168%) | Decode ADPCM to PCM at start-up, mix in the ARM7's WRAM and write out once (load 58%, no dropouts) |

Differences from the original iFFT_MIDI that amount to bug fixes:

- Notes shorter than one hop (note off arriving before the attack) vanished without ever sounding → they now sound for one hop before being released.
- Program changes were remembered per track → now per channel (the usual behavior).
- Control changes and pitch bend were ignored → CC7 / CC11 / CC10 / CC64, pitch bend and others are now supported.
