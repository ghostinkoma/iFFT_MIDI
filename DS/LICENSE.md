# License (iFFT MIDI DS)

English | [日本語](LICENSE_JP.md)

Copyright (c) 2026 ghostinkoma

These terms apply to the `DS` folder of this repository (the Nintendo DS version, including its source code, voice data, ROM and documentation).

## Personal use

Personal, non-commercial use (using, modifying and redistributing) is **free**.
When redistributing, include this copyright notice and this license text.

## Commercial use

For commercial use, **contact the author in advance** (for example, through a GitHub issue).
This includes building it into products for sale, paid distribution, and use in services or products for profit.

## No warranty

This software is provided "as is", without warranty of any kind, express or implied.
The author is not liable for any damage arising from the use of this software.

## Work made by others

The following are covered by their authors' licenses, which take precedence over the terms above.

| What | Where | License |
|---|---|---|
| The SoundFont the voice data comes from: GeneralUser GS (S. Christian Collins) | `arm9/source/voices/voice_table.c`, `voice_extra.c`, `nitrofs/voices_harm.bin` (extracted data) | GeneralUser GS license (<https://schristiancollins.com/generaluser.php>) |
| TinySoundFont (Bernhard Schelling) | `tools/gm_extract/src/third_party/tsf.h` | MIT License |
| Inverse DCT computation from stb_image (Sean Barrett and contributors) | `idct_block` in `arm9/source/jpeg_dec.arm.c` | Public domain |
| Shinonome fonts | `arm9/source/font/` | Public domain |
| BlocksDS (libnds and others) | Libraries linked at build time | Each library's own license |

The `License.md` (MIT License) at the repository root applies to the original RP2040 version and the other parts of the repository.
