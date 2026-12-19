# Collision Demonstration homebrew fixture

Sören Gust’s unmodified Collision Demonstration v1.3 exercises the synthetic
frame-IRQ profile with an original replacement firmware service and an
independently authored character table. The archived guest bytes are preserved
in [`tests/fixtures/collision/collision.a48`](../tests/fixtures/collision/collision.a48)
and retain the author’s GPL notice.

The source came from the author’s [archived Collision Demonstration](https://web.archive.org/web/20121101012720id_/http://soeren.informationstheater.de/g7000/demoprograms/collision.a48).
The guest includes the shared [`g7000.h`](../tests/fixtures/hello/g7000.h),
whose permissive copyright and license notice remains intact. The complete
GPL-2.0-or-later text is in
[`tests/fixtures/hello/COPYING`](../tests/fixtures/hello/COPYING). The source
and generated guest image are test and local-qualification inputs; the image
is excluded from release archives.

| Asset | Extent | SHA-256 |
|---|---:|---|
| Original `collision.a48` source | 6,324 bytes | `99d41ef8881f20c88976a944ef0b11bd8f8102deed130deb6ced091241f9a486` |
| Shared `g7000.h` include | 9,263 bytes | `4fb1e7c65f833386bd0d580f11f8de5b1de8e25cff5ebdaa68cc4b6fea28176d` |
| GPL text `COPYING` | 17,984 bytes | `edaef632cbb643e4e7a221717a6c441a4c1a7c918e6e4d56debc3d8739b233f6` |
| Rebuilt cartridge | 2,048 bytes | `dda8e9be736b86d446f5ecd53b7972b50b05395d7a696392eb95186d3e9d21af` |
| Collision replacement firmware | 1,024 bytes | `3b3caf70b3d06543a79b7d44dc59d1333912a5135b6ec5c2f4aec07e4cf50296` |
| Authored glyph table | 512 bytes | `ab8e9da70ab7401565c948ed2a65ca37ad5800598d76e08e0813bcafdfe113f6` |
| Original tune source | 1,104 bytes | `0313e401cb5c7c40f00f6f209d638c01abaf3bbb234a46c2f6164b086cb73b32` |

## Rebuild the local images

The recipe verifies the pinned Macroassembler AS commit
`c7155b4fd3d33110f0eb098dede4295a8c008772` and both executable hashes against
the completed Hello tool build. It verifies the archived source, shared include
and GPL text identities, builds the guest, firmware and glyph table in two
separate source stages, checks extents and hashes, and compares independent
outputs byte for byte. It uses the required `asl -q` and `p2bin` guest range
`1024-3071`.

```sh
cmake -DHELLO_BUILD_DIR=build/qualification/hello-source-build \
  -DCOLLISION_BUILD_DIR=build/qualification/collision-source-build \
  -P tools/build-collision.cmake
```

The output directory contains `collision.rom`,
`collision-firmware.bin`, `collision-glyphs.bin`, a provenance record and the
build log. Generated images stay in ignored local or CI build output and are
excluded from release archives.

The firmware recipe assembles the shared bounded joystick services with
`COLLISION_DEMO` defined. It keeps the default `joystick.a48` output byte-identical,
verified as SHA-256
`6e2634617fd2d8f22c015e938f1a747ede0bab6441e832319b6d7d778985f47d`,
moves its X/Y/BUS scratch to IRAM `34h–36h`, keeps the clock slot at `3Eh`, and
uses `3Dh` for the IRQ snapshot. At the frame IRQ it selects VDC-only P1,
acknowledges A1 bit 3, reads A2, stores the value in IRAM `3Dh`, then services
the wait flag and bounded descending table. The firmware also supplies the
guest’s `vdcenable`, `gfxoff`, `gfxon`, `waitvsync`, `printchar`, joystick and
table services. Graphics-off uses A0 `08h` and graphics-on uses `28h`, leaving
the grid enabled while foreground characters are blanked for direct writes.

The firmware supplies the guest’s `playsound` entry at `01A2h` and `soundirq`
entry at `0044h` as 2-byte page-0 `JMP`s. The `soundirq` entry jumps to the
79-byte parser body at `0097h`–`00E5h` with a 4-byte out-of-range stop handler
at `00F0h`–`00F3h`, and the original 32-byte tune record occupies
`0077h`–`0096h`; all three stay in page 0, so `MOVP` never crosses a page, and
the layout checker pins each symbol’s range. The parser bounds the advanced
record pointer against `0097h`; a truncated record that runs past `0096h`
clamps to the `00h` terminator and takes the stop path, so it terminates and
clears `03Fh` bit 6 without relying on finding a stop byte. The printchar body
moves to `01A4h` behind the `01A2h` entry and keeps its `03EAh` target. Sound state
occupies IRAM `024h`–`02Fh` (`02Eh`–`02Fh` reserved), with `03Fh` bit 6 as the
documented sound-active flag. `playsound` admits only the exact `2Eh` selector,
records the selector, and ignores held Fire while the flag is set. After the
snapshot and table copy, the frame IRQ decrements the `025h` countdown and
dispatches the guest’s `040Ah` vector on expiry; the `soundirq` body at `0097h`
parses the record at `0077h`, increments the dispatch marker at `02Bh`, applies
the tone command (bit 7 set, frame duration in bits 0–6) or the silence command
(bit 5 set) with `P1=0B7h` before every `A7h`–`AAh` write, stores the new
duration in `025h`, and clears `03Fh` bit 6 at the `00h` stop terminator. The
record’s 2/3/2/2/2/3-frame events and one-frame silence are the cadence; no
stub or fixed three-frame reload remains. The 24-shift sound service stays
disabled.

The original six-event record is an Apache-2.0 project work, not BIOS,
disassembly or recorded material. Its command vocabulary is a tone command
(bit 7 set, frame duration in bits 0–6, four inline `A7`/`A8`/`A9`/`AA` bytes),
a silence command (bit 5 set, no parameters) and a stop command (neither bit).
The six tone events last 2, 3, 2, 2, 2 and 3 frames with a one-frame silence
after the fourth; volumes alternate 15 and 10, the record ends in the `00h`
stop terminator, and no event sets AA bit 6. On the in-tree service-level
timeline, the first audible sample is sequence 64 at tick 5824 and the last is
sequence 1047 at tick 95277, with every sample from 1048 zero. Holding Fire
repeats the tune sample-exactly 1052 samples later, because the stop and the
next `playsound` land on frames 15 and 16 and 16 frames are exactly 95,732
ticks. A warm reset clears IRAM
`024h`–`03Fh` and writes `AA=0`, so the tune stops and the active flag clears.

The relocated installed consumer runs the same unchanged guest with a one-frame
Fire pulse (Fire at frame 3 + 100 ticks, release at frame 4 + 100 ticks) and
drains the contiguous sample sequence through the frame-20 stop. Because the
first dispatch IRQ shifts the absolute sequence, its timeline is not the
in-tree offsets: the first audible sample is sequence 328 at tick 29848 with
value 32767, the last audible sample is sequence 1311 at tick 119301 with value
21844, samples from 1312 are zero, and 176 of the 1315 samples are nonzero. The
first-to-last audible span is 983 samples, and the wrong-tune control's first
difference is twelve samples after the first audible, at sequence 340. The
installed consumer classifies four controls: `no-fire=silent`,
`sound-disabled=silent`, `wrong-tune=first-difference-340` and
`held-fire=repeat-1052`. Its 128-tick and 37-tick partitioned drains produce
identical sequence, tick and value arrays, and the route reads only the public
`read_audio`, `read_ram` and `copy_video` API.

Evidence identity. The installed evidence is bound to the Collision replacement
firmware `3b3caf70b3d06543a79b7d44dc59d1333912a5135b6ec5c2f4aec07e4cf50296`,
the unchanged default joystick image
`6e2634617fd2d8f22c015e938f1a747ede0bab6441e832319b6d7d778985f47d`, and the
original tune source
`0313e401cb5c7c40f00f6f209d638c01abaf3bbb234a46c2f6164b086cb73b32`. Each
qualification lane executes 52 cases with 0 skipped, and 24 required proof
markers (seven package and seventeen consumer) must each occur exactly once.

The original snapshot read/store sequence begins at firmware offset `0x217`.
The store opcode is at `0x21c` and its preimage is byte `A0` (`MOV @R0,A`). A
cause-specific no-snapshot control replaces only that byte with `00` (`NOP`),
keeping the A2 read/clear, IRQ and drawing code intact. The equal-width
single-byte instruction replacement preserves timing.

## Authored glyph table

Rows are 8-bit, most-significant-bit first; unlisted indices are blank. The
hexadecimal symbols occupy the indices selected by Gust’s original `hextable`:

| Glyph | Index | Eight row bytes |
|---|---:|---|
| 0 | `00h` | `3C 66 6E 76 66 66 3C 00` |
| 1 | `01h` | `18 38 18 18 18 18 7E 00` |
| 2 | `02h` | `3C 66 06 0C 30 60 7E 00` |
| 3 | `03h` | `3C 66 06 1C 06 66 3C 00` |
| 4 | `04h` | `0C 1C 3C 6C 7E 0C 0C 00` |
| 5 | `05h` | `7E 60 7C 06 06 66 3C 00` |
| 6 | `06h` | `1C 30 60 7C 66 66 3C 00` |
| 7 | `07h` | `7E 06 0C 18 30 30 30 00` |
| 8 | `08h` | `3C 66 66 3C 66 66 3C 00` |
| 9 | `09h` | `3C 66 66 3E 06 0C 38 00` |
| A | `20h` | `18 3C 66 66 7E 66 66 00` |
| B | `25h` | `7C 66 66 7C 66 66 7C 00` |
| C | `23h` | `3C 66 60 60 60 66 3C 00` |
| D | `1Ah` | `78 6C 66 66 66 6C 78 00` |
| E | `12h` | `7E 60 60 7C 60 60 7E 00` |
| F | `1Bh` | `7E 60 60 7C 60 60 60 00` |
| Ship | `3Ch` | `1C 3E 7F 7E 7F 3E 1C 00` |

The ship’s leftmost column is clear on every row, so its first column is
transparent during approach. The static, deterministic assembler source is
[`tools/firmware/collision-glyphs.a48`](../tools/firmware/collision-glyphs.a48).

## Guest observation and limits

The selected tuple is
`ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ`,
`ODDYTWO_BOARD_UNBANKED_2K`,
`ODDYTWO_ROUTE_ORIGINAL_COLLISION_FIRMWARE`,
`ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE`, and a required
`ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE` descriptor. The legacy create and
replace entry points refuse this tuple. Character-aware create and replacement
copy the bounded firmware, cartridge, glyph and label bytes before returning.

The guest begins at `(42,56)`. A public-API probe scheduled port 0 Up at guest
tick `5600`, drained each completed video frame and audio batch, and reached
the first horizontal-grid contact at `(42,50)`. Frame 8 completed at tick
`47866` with IRAM `3Dh = 20h`. The guest had already prepared the next update,
so its current position bytes read `(42,49)`; the completed raster’s pixel at
dot 56, line 50 was `0Fh`, confirming the independently derived contact
position. The A2 snapshot is sampled on the IRQ before the next descending
table update, while the displayed guest readout reflects the prior snapshot.

The regular-character test uses an opaque literal pixel with sprite 0 selected
and expects destination mask `80h`; same-bounds transparent, separated and
foreground-disabled controls expect zero. A second A2 read after the contact
expects zero. The source route qualifies the synthetic destination-only latch,
not hardware ghosting, quad collisions, stock firmware, host audio playback,
regional variants, physical hardware or general console compatibility.
