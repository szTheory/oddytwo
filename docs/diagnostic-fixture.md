# Original synthetic input-driven A/V diagnostic fixture

This is a project-authored diagnostic for the named synthetic NTSC/8244 route. It is not stock firmware, a retail cartridge, a game, or a glyph set. The reset shim is 1,024 bytes and the ordinary unbanked cartridge image is 2,048 bytes. The C17 emitter writes both under the build directory; generated image files are not checked in.

## Independent byte, address, and tick listing

The fixture begins with the same reset route and tick-7 RAM marker used by the earlier CPU tracer. At tick 7, the cartridge at `0405h` jumps to the input/copy routine at internal shim address `0100h`. Listing entries give instruction dispatch ticks; one-cycle stores complete at the end of that tick, and two-cycle instructions leave debt until the next boundary.

| Asset/address | Tick | Bytes | Instruction and purpose |
|---|---:|---|---|
| Reset shim `0000h` | 0 | `84 00` | `JMP 0400h` |
| Cartridge `0400h` | 2 | `B8 20` | `MOV R0,#20h` |
| Cartridge `0402h` | 4 | `23 5A` | `MOV A,#5Ah` |
| Cartridge `0404h` | 6 | `A0` | `MOV @R0,A`; RAM[20h] is 5Ah by tick 7 |
| Cartridge `0405h` | 7 | `24 00` | `JMP 0100h`, into the internal shim |
| Shim `0100h` | 9 | `23 FB` | `MOV A,#FBh`; enable the selected scanner path |
| Shim `0102h` | 11 | `39` | `OUTL P1,A` |
| Shim `0103h` | 13 | `23 F8` | `MOV A,#F8h`; select keyboard row 0 |
| Shim `0105h` | 15 | `3A` | `OUTL P2,A` |
| Shim `0106h` | 17 | `0A` | `IN A,P2`; sample the key snapshot |
| Shim `0107h` | 19 | `B8 23` | `MOV R0,#23h` |
| Shim `0109h` | 21 | `A0` | `MOV @R0,A`; store key result by tick 22 |
| Shim `010Ah` | 22 | `08` | `INS A,BUS`; sample electrical port 0 |
| Shim `010Bh` | 24 | `B8 24` | `MOV R0,#24h` |
| Shim `010Dh` | 26 | `A0` | `MOV @R0,A`; store port 0 result by tick 27 |
| Shim `010Eh` | 27 | `23 F9` | `MOV A,#F9h`; select electrical port 1 |
| Shim `0110h` | 29 | `3A` | `OUTL P2,A` |
| Shim `0111h` | 31 | `08` | `INS A,BUS`; sample port 1 before the tick-32 release applies |
| Shim `0112h` | 33 | `B8 25` | `MOV R0,#25h` |
| Shim `0114h` | 35 | `A0` | `MOV @R0,A`; store port 1 result by tick 36 |
| Shim `0115h` | 36 | `23 AF` | `MOV A,#AFh`; RAM-only select |
| Shim `0117h` | 38 | `39` | `OUTL P1,A` |
| Shim `0118h` | 40 | `B8 6A` | `MOV R0,#6Ah` |
| Shim `011Ah` | 42 | `23 5A` | `MOV A,#5Ah`; seed literal copy source |
| Shim `011Ch` | 44 | `90` | `MOVX @R0,A`; write external RAM[6Ah] |
| Shim `011Dh` | 46 | `23 B7` | `MOV A,#B7h`; VDC-only select |
| Shim `011Fh` | 48 | `39` | `OUTL P1,A` |
| Shim `0120h` | 50 | `B9 A0` | `MOV R1,#A0h` |
| Shim `0122h` | 52 | `23 00` | `MOV A,#00h` |
| Shim `0124h` | 54 | `91` | `MOVX @R1,A`; explicitly disable display |
| Shim `0125h` | 56 | `B9 80` | `MOV R1,#80h` |
| Shim `0127h` | 58 | `91` | `MOVX @R1,A`; initialize shape byte 80h |
| Shim `0128h` | 60 | `23 E7` | `MOV A,#E7h`; exact RAM-to-VDC copy select |
| Shim `012Ah` | 62 | `39` | `OUTL P1,A` |
| Shim `012Bh` | 64 | `80` | `MOVX A,@R0`; read external RAM[6Ah] |
| Shim `012Ch` | 66 | `91` | `MOVX @R1,A`; write VDC shape byte 80h |
| Shim `012Dh` | 68 | `23 B7` | `MOV A,#B7h`; VDC-only readback select |
| Shim `012Fh` | 70 | `39` | `OUTL P1,A` |
| Shim `0130h` | 72 | `81` | `MOVX A,@R1`; read VDC[80h] |
| Shim `0131h` | 74 | `B8 26` | `MOV R0,#26h` |
| Shim `0133h` | 76 | `A0` | `MOV @R0,A`; RAM[26h] becomes 5Ah by tick 77 |
| Shim `0134h` | 77 | `23 AF` | `MOV A,#AFh`; RAM-only source recheck |
| Shim `0136h` | 79 | `39` | `OUTL P1,A` |
| Shim `0137h` | 81 | `B9 6A` | `MOV R1,#6Ah` |
| Shim `0139h` | 83 | `81` | `MOVX A,@R1`; reread the source RAM byte |
| Shim `013Ah` | 85 | `B8 27` | `MOV R0,#27h` |
| Shim `013Ch` | 87 | `A0` | `MOV @R0,A`; RAM[27h] becomes 5Ah by tick 88 |
| Shim `013Dh` | 88 | `24 40` | `JMP 0140h`; enters the A/V route after preserving the original input/copy observations |

The A/V setup starts at shim `0140h`, dispatch tick 90. Its independent instruction table in the fixture test records every encoded byte, address, dispatch tick, and instruction cost through the polling loop at `01A7h` (tick 208). The interrupt vector at `0003h` jumps to the independent handler at `0040h`; it selects register bank 1, saves and restores A around the A1 acknowledgement, increments RAM[30h], and returns with `RETR`. The route uses the installed 8048 byte encodings and public machine execution; it does not call a private VDC hook.

The principal literal device writes are:

| Shim address | Dispatch tick | Bytes | Effect |
|---|---:|---|---|
| `0152h` | 111 | `91` | Write the previously read port 0 byte `RAM[24h]` to VDC tone byte A9h. A7h/A8h were set to zero; AA receives `AFh` (bit 5 set: high rate). |
| `015Fh` | 126 | `91` | Write `RAM[25h] XOR 04h` to VDC color A3h. This makes the grid color depend on port 1. |
| `016Fh` | 145 | `91` | Write the scanned keyboard byte `RAM[23h]` to sprite 0 attributes. |
| `0174h` | 151 | `91` | Write `80h` to sprite shape byte 80h; this replaces the earlier RAM/VDC copy seed. |
| `0179h` | 157 | `91` | Enable vertical grid segment 0 at E0h. |
| `017Eh` | 163 | `91` | Enable sprite/grid collision observation at A2h with mask `11h`. |
| `0183h` | 169 | `91` | Enable display, grid, and sound-service requests with A0h=`2Ch`. |
| `0184h` | 171 | `05` | Enable CPU external interrupts; service handler polls and acknowledges A1h. |

All unlisted shim bytes and cartridge bytes after the seven-byte boot segment are zero fill. The fixture test checks exact image extents, every listed instruction byte/address/tick/cost, service vector/handler bytes, and fill regions. Its expected table is maintained separately from the emitter.

## Input schedule and independent results

The installed consumer submits complete snapshots before advancing and mutates its source records after enqueue to verify that the machine copied them.

| Guest tick | Keyboard rows (hex) | Port 0 (hex mask) | Port 1 (hex mask) | Effect |
|---:|---|---:|---:|---|
| 17 | `01 00 00 00 00 00 00 00` | `15` (Up + Down + Fire) | `12` (Right + Fire) | Key and port snapshots are due before their tick-17, tick-22, and tick-31 device reads. |
| 32 | `00 00 00 00 00 00 00 00` | `00` | `00` | Release applies during the two-cycle BUS read's debt; that read is not replayed. |

At tick 88 the scheduled route must show RAM[20h]=5Ah, RAM[23h]=E8h for row 0/column 0, RAM[24h]=EAh for port 0, RAM[25h]=EDh for port 1, and RAM[26h]=RAM[27h]=5Ah for VDC readback and unchanged RAM source. A fresh call from tick 7 to tick 88 reports deltas of 81 ticks and 43 retired instructions. From tick 88, a target beyond the two-cycle loop with a 32-work-unit cap consumes 32 ticks and retires 16 loop instructions.

The unscheduled route has distinct literal observations RAM[23h]=F8h and RAM[24h]=RAM[25h]=FFh while retaining the 5Ah copy/source markers. The host fixture also checks a wrong column (C8h), a key event after its read (F8h), and swapped electrical joystick ports (EAh/EDh exchanged). These expectations are literals chosen from the separately reviewed input mapping; they are not computed from machine output.

## Independent A/V observations

The sprite is at Y=`28h`, X=`08h`, so its first two output pixels begin at x=26 on line 40. The enabled E0h vertical segment occupies dots 26–29 there. Sprite color wins at x=26; the unoccluded grid is checked at x=28. The sprite attribute is the literal keyboard scan byte. The grid receives the port 1 byte XOR `04h`; the source model's BGR-to-RGB mapping then yields the listed indexed colors.

| Schedule | RAM[23h]/[24h]/[25h] | Sprite x26,y40 | Grid x28,y40 | Sample at tick 182 | Sample at tick 273 |
|---|---|---:|---:|---:|---:|
| Correct | `E8h / EAh / EDh` | `0Dh` | `0Ch` | 0 | 32767 |
| No input | `F8h / FFh / FFh` | `0Fh` | `0Eh` | 32767 | 32767 |
| Wrong key column | `C8h / EAh / EDh` | `09h` | `0Ch` | 0 | 32767 |
| Event after scan | `F8h / EAh / EDh` | `0Fh` | `0Ch` | 0 | 32767 |
| Ports swapped | `E8h / EDh / EAh` | `0Dh` | `0Bh` | 32767 | 0 |

The tone bytes are A7=`00h`, A8=`00h`, and A9 equal to the port 0 result. The sound clock continues independently of the AA amplitude gate, with a 24-bit circular word and LSB-first samples every 91 ticks. Tick 91 is a valid silent sample produced before the guest enables audio; tick 182 uses bit 0 and tick 273 uses bit 1. At tick 5984 the fixture checks the first 65 sample records through tick 5915, including every sequence, timestamp, and literal level, plus frame 1 and its indexed pixels. Its guest polls VBlank and collision status and acknowledges repeated service interrupts; RAM[30h]=02h and the retained VBlank/collision markers are checked at that boundary.

The installed public consumer drains frame sequences 1–4 at ticks 5984, 11967, 17950, and 23933 and all 263 samples through tick 23933. It handles `OUTPUT_PRESSURE` by draining caller-owned output and resuming at the same absolute target. A full-advance run and an irregularly partitioned run produce identical frame bytes/metadata, sample sequences/ticks/levels, guest-tick/work totals, and retired instruction totals. The installed caller also compares the no-input and swapped-port pixel/sample values above. No host audio playback or display presentation is part of the machine.

## Source model and qualification limits

Intel's [MCS-48 Family User's Manual (July 1978)](https://bitsavers.trailing-edge.com/components/intel/8048/9800270D_MCS-48_Family_Users_Manual_Jul78.pdf) supports the reset/JMP/MOV/MOVX/interrupt encodings and their cycle costs. The key and joystick vector derives from the first-hand [Odyssey 2 Technical Specs v1.1](https://atarihq.com/danb/files/o2doc.pdf) and [Magnavox Service Manual No. 6510](https://www.videogameconsolelibrary.com/images/Manuals/78_Magnavox_Odyssey_2-Service_Manual.pdf); the switch map and BUS bit positions are reproduced in the Phase 2 electrical research. The selected highest-column active-low encoder, A7 decode, overlapping-select result, and released-high unselected reads are named synthetic policies corroborated by the pinned [MAME Odyssey² implementation](https://github.com/mamedev/mame/blob/6791b703df25abfee13d3c4973a98a148584d066/src/mame/philips/odyssey2.cpp), not measured original-board behavior. The fixture exercises only the named sprite/grid/color, selected raster, A1/A2 status, and circular-tone behaviors implemented by the synthetic source model. MAME is an implementation reference for these conventions, not hardware observation; the route does not establish full VDC compatibility or original-board equivalence.

Each lane manifest is stored below its isolated qualification build tree, for example `build/qualification/ordinary/fixture/manifest.json`. It records the Git base revision separately from a sorted per-file SHA-256 snapshot of the working-tree CMake/include/source/test/tool inputs, including untracked files, as well as sanitizer mode, emitter/listing digests, actual compiler/CMake versions, a mode-specific reproduction command, per-image extents and digests, the selected route, schedule/result literals, expected-result sources, and separate source/generated-byte rights. The canonical command is `cmake -P tools/qualify.cmake`; it delegates once to the exact per-configuration checker for each selected lane. Running `tools/check.cmake` directly remains a single-lane check. Git supplies provenance only; the installed runtime and consumer do not use Git. CMake generates the build outputs through its [custom-command interface](https://cmake.org/cmake/help/v3.21/command/add_custom_command.html) and computes hashes with [`file(SHA256)`](https://cmake.org/cmake/help/v3.21/command/file.html), outside the machine core.

| Material | Current status |
|---|---|
| Authored emitter and independent listing | Project-authored test source licensed under Apache-2.0. |
| Generated shim and cartridge bytes | Generated for local and CI tests. Excluded from release assets. |
| BIOS, character ROM, voice data, and game data | Absent. |

Matching bytes and hashes establish repeatability, not correctness, hardware equivalence, license status, or redistribution permission. This diagnostic qualifies only the named synthetic route and exercised CPU/input/copy subset. It does not qualify firmware boot, stock glyph compatibility, full console I/O, or a complete Odyssey² emulator.

The source snapshot is independent of Git cleanliness. Its aggregate SHA-256 hashes sorted records of each file hash, two spaces, its repository-relative path, and a newline. The checker compares snapshots before configuration and after execution, refuses a changed input set, and writes the version-2 manifest only after the required suite succeeds. The base revision alone does not identify locally edited sources. This identifies source inputs, not a hermetic build environment.
