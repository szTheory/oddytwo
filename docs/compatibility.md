# Compatibility

This document records the project's single public compatibility claim. It names
one qualified title, UFO!/Satellite Attack, identifies the content by its
one-way SHA-256 digests, names the routes that were qualified, and points at the
evidence. It is not a general compatibility claim: it does not assert that the
emulator runs arbitrary Odyssey² software.

## Required owner media

The stock route reads three protected, owner-supplied files by fixed name from
the system directory: `o2rom.bin` (the NTSC BIOS, SHA-256
`cb0c5d9ed64f7c1d8870333451832638885b9aa3d7013f0c05fd2a20a5e5bfef`),
`charset_i8244.bin` (the 8244 character generator, SHA-256
`3952929c03d3138fe5eaa7d1767a587aeccc5bafa4b1e2633b0877c439167a25`) and
`o2_30.bin` (the 2 KiB cartridge). The revision is identified by the cartridge
SHA-256 below because there is no separate textual revision string. The files
never enter tracked content; see the [owner media contract](stock-media.md).

## Qualified title

| Title | Cartridge SHA-256 | Routes | Evidence | Scope |
|---|---|---|---|---|
| UFO!/Satellite Attack | `cb5a1ab5d81b337dc267ab63ded433d5963a4285c4e90c114658aa79e82bd056` | native API and libretro | [owner media contract](stock-media.md), [census](census.md), [libretro](libretro.md) | native locally qualified; libretro local-only, non-CI |

## Evidence

The native API route is qualified by the play lane. The [native save format](native-save.md)
supports version 1 checkpoints for the stock NTSC 2 KiB route with matching
media and configuration. The local UFO!/Satellite Attack replay compares a
fresh restore with uninterrupted play through the scripted score change
from 0 to 3. After the checkpoint, all 3,590 frames and 236,009 audio
samples matched, along with ship motion and guest progress.
A checkpoint from a session that uses noise can continue differently across releases
that do and do not model it, even if noise is off at the save.
The installed consumer uses original synthetic stock fixtures for replay and
refusal checks. The commercial play reports stay under the
ignored `.local/play/` directory and never enter tracked files, CI logs or
release archives. The libretro route is local-only: the RetroArch smoke runs
under the pinned container, its evidence stays under ignored `.local/`, and it
is never CI evidence.

## Not claimed

- No broad compatibility claim: only the one title above is qualified.
- No audio claim.
- No libretro save-state support.
- No PAL claim.
- No banking claim.

Only the three one-way SHA-256 values above identify the media. They do not
disclose or reproduce it.
