# Native machine API contract

This document describes the current C API, including the Phase 2 electrical-input and console-wiring additions, Phase 3 bounded synthetic A/V, Phase 10 media routes, Phase 11 frame-IRQ profile, and Phase 19 hash-pinned stock owner media. It records implemented behavior without promising a stable ABI or public release.

## Build and package use

The library is portable C17, requires CMake 3.21 or newer, and has no third-party runtime dependency. It installs the public header and the `OddyTwo::oddytwo` target with `OddyTwoConfig.cmake` and version metadata. A consumer uses `find_package(OddyTwo CONFIG REQUIRED)` and links only `OddyTwo::oddytwo`. The config resolves its target file relative to the installed package directory. The canonical local qualification relocates a copied install prefix and requires Config-mode discovery only from that prefix with `NO_DEFAULT_PATH`; it checks the loaded config plus imported include and library locations. CMake documents this [import/export package pattern](https://cmake.org/cmake/help/v3.21/guide/importing-exporting/index.html) and the [`install(EXPORT)` command](https://cmake.org/cmake/help/v3.21/command/install.html).

The canonical local command is `cmake -P tools/qualify.cmake`. It runs the ordinary and requested sanitizer lanes sequentially, including a public-API playback check for [Docking Beacon](docking-beacon.md). The detached diagnostic consumer checks the relocated package and source-read denial under Darwin `sandbox-exec`. Missing config, header, and library cases must fail at their intended boundaries. The aggregate report binds each lane to its own installed-library digest. [Local qualification documentation](qualification.md) records the inventory, measurements and observed platform limits.

The source-read check is host-specific and `sandbox-exec` is deprecated on macOS. It qualifies this local provider/read boundary only; it does not establish equivalent isolation on other platforms. The normal library build and install remain usable independently of that qualification backend.

## Ownership and lifecycle

`oddytwo_machine` is opaque. Each instance owns copies of its shim bytes, cartridge bytes, and identity labels before create or replacement returns. The caller provides readable spans of exactly 1,024 shim bytes and 2,048 cartridge bytes, explicit profile/board/route IDs, and labels as byte pointers plus explicit byte counts. Labels may be empty; positive lengths require readable storage and are limited to 63 bytes. They are copied and compared as bytes, with no NUL scan, text normalization, or UTF-8 interpretation. Labels are descriptive identity only; they do not verify the supplied assets. The host-side fixture manifest records image digests separately. A C API cannot determine whether an arbitrary non-null pointer maps readable memory, so readable spans of their declared sizes remain the caller's responsibility.

The core contains no filesystem, wall clock, host input device, presentation, or durable-write dependency. A host may own several independent machines, but must serialize calls on each individual instance.

| Operation | Current contract |
|---|---|
| Create | Clears the output handle, then validates profile, board, route IDs, exact spans, and label lengths before copying data. Unknown profile/board/route IDs return `UNSUPPORTED`; malformed spans or labels return `INVALID_MEDIA`. On refusal, no instance is returned. Initial internal RAM, external RAM, modeled VDC state and guest time are zero; input is released and input/audio queues are empty. |
| Destroy | Releases one instance; destroying a null pointer is a no-op. |
| Warm reset | Restarts CPU dispatch, stops timer/counter operation, clears timer/interrupt flags and enables, instruction-cycle debt, and a latched unsupported-opcode stop, while preserving monotonic guest time, internal RAM, external RAM, VDC registers/raster, audio phase and queued A/V output, accumulator, timer byte, held input, and queued input events. CPU-owned P1/P2 output latches return to `FFh`. |
| Replace routes | Validates and copies the complete replacement into temporary owned storage before changing the live machine. Null arguments return `INVALID_ARGUMENT`; unsupported typed IDs return `UNSUPPORTED`; malformed spans or labels return `INVALID_MEDIA`. Every refusal preserves media, identity, CPU fields, internal and external RAM, VDC registers/raster/output, timer, instruction debt, trap, guest time, held input, and queued events. A successful replacement begins a fresh zero-time epoch with zeroed RAM and VDC state, released input, reset audio phase, no pending frame, and empty input/audio queues. |
| Enqueue input | `oddytwo_machine_enqueue_input` copies complete timestamped keyboard/joystick snapshots into a fixed 256-event per-machine queue. Null machine, null positive batch, count over 256, reserved bits, late timestamps, or decreasing timestamps return `INVALID_ARGUMENT`. A valid null/count-zero batch is a no-op. A batch that does not fit returns `INPUT_QUEUE_FULL`. Every refused batch leaves the machine unchanged. |
| Read RAM | Copies the 64-byte internal RAM into a caller buffer. A null output with a valid capacity pointer queries the required capacity. A short buffer returns `BUFFER_TOO_SMALL`, reports 64, and remains untouched. A capacity of 64 or more copies exactly 64 bytes and preserves trailing caller bytes. Invalid null combinations do not change the destination or capacity. |
| Copy identity | Copies the explicit profile, board, route IDs, label lengths, and copied label bytes into a caller-owned buffer. The caller supplies a capacity; null output queries `sizeof(oddytwo_identity)`. A short buffer returns `BUFFER_TOO_SMALL`, reports the required size, and remains untouched. It does not return or infer a content digest. |

The profile names a synthetic NTSC/8244 source model and an ordinary unbanked 2 KiB board. The guest address map is the 1 KiB firmware image at `000h–3FFh`, the cartridge at `400h–BFFh`, and a mirror of the cartridge's upper 1 KiB at `C00h–FFFh`. The firmware executes a real jump into the cartridge. `ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ` preserves this geometry and adds a latched external interrupt at line 242, dot 365. Its A1h bit 3 reports that pending request and an A1h read acknowledges it. The existing profile retains its live VBlank bit. Sprite rows are low-bit-first in the frame-IRQ and stock profiles; the original synthetic NTSC/8244 profile keeps MSB-first sprites.

### Admitted media tuples

Route IDs are descriptive type labels. They do not identify or authenticate
asset bytes; the caller or qualification layer owns provenance and digests.
The one exception is the stock tuple, whose descriptor carries an expected
SHA-256 per span and whose SHA-256 values are the content authentication.

| Firmware route | Cartridge route | Character route | Result |
|---|---|---|---|
| `ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM` (1) | `ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE` (2) | absent or `ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE` (3) | Existing synthetic diagnostic route |
| `ODDYTWO_ROUTE_ORIGINAL_HELLO_FIRMWARE` (4) | `ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE` (5) | `ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE` (3), required | Project-authored Hello replacement route |
| `ODDYTWO_ROUTE_ORIGINAL_JOYSTICK_FIRMWARE` (6) | `ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE` (5) | absent | Synthetic frame-IRQ profile for the joystick demonstration |
| `ODDYTWO_ROUTE_ORIGINAL_COLLISION_FIRMWARE` (7) | `ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE` (5) | `ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE` (3), required | Synthetic frame-IRQ profile for the Collision Demonstration |
| `ODDYTWO_ROUTE_STOCK_NTSC_BIOS` (8) | `ODDYTWO_ROUTE_STOCK_CARTRIDGE` (9) | `ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE` (10), required | Stock NTSC profile (3) with hash-pinned owner media |
| Any unknown, mixed, or incomplete combination | — | — | `UNSUPPORTED` before span validation |

All five tuples use the unbanked 2 KiB board and fixed 1,024-byte firmware and
2,048-byte cartridge spans. The reset-shim and Hello routes use the original
synthetic NTSC/8244 profile. Hello requires the exact 512-byte character table.
The joystick route uses the frame-IRQ profile and has no character media. The
Collision route uses the same profile but requires the original character-table
descriptor through both character-aware entry points. The stock route uses the
stock NTSC profile and requires all three hash-pinned spans through the
stock-aware entry points only. The legacy tuple continues to accept
character-aware create and replace calls. On an admitted tuple, null,
wrong-sized, or malformed-label spans return `INVALID_MEDIA`. A refused
replacement leaves the current identity, CPU, guest-time epoch, raster, and
pending outputs available for continuation.

For both RAM and identity reads, `inout_capacity` must point to writable `size_t` storage that does not overlap the output buffer. Overlapping destinations cannot simultaneously retain a size value and the promised output bytes, so disjoint storage is a caller precondition. A null output still requires a valid capacity pointer.

## Original character data

Use `oddytwo_machine_create_with_characters` or
`oddytwo_machine_replace_routes_with_characters` with the existing
`oddytwo_machine_config` and a separate `oddytwo_character_descriptor`.
Set its route ID to `ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE` and supply
exactly `ODDYTWO_CHARACTER_BYTES` (512) readable bytes. Its opaque label
follows the existing length and ownership rules. The host is responsible
for identifying and provisioning original data for this route.

The machine validates and copies all media together. The character-aware
entry points require a descriptor. An unknown route returns `UNSUPPORTED`,
a malformed table span or label returns `INVALID_MEDIA`, and a null
descriptor returns `INVALID_ARGUMENT`. A refusal preserves the active
route and all machine state. A successful replacement starts a fresh
zero-time epoch. Warm CPU reset preserves the admitted character data and
the VDC state. Legacy create and successful legacy replacement select the
route without character data.

`oddytwo_machine_copy_character_identity` reports the character route ID
and copied label in an `oddytwo_character_identity`. A machine without
character data reports route ID zero and an empty label. Size discovery
and short-buffer refusal use the same contract as
`oddytwo_machine_copy_identity`. Existing config and identity layouts
continue to serve legacy callers.

The character route adds twelve single-object records at `10h–3Fh`.
Each has Y, X, pointer and color bytes. The guest writes these records
with foreground disabled, then enables them with A0 bit 5. The
renderer draws set bits from the selected table row, from the most
significant bit to the least significant. Clear bits let the grid or
background show through. Existing sprites draw over the character layer.
The [qualification recipe](qualification.md#original-character-cartridge)
documents the specific pixels and guest times covered. The verified
scope uses synthetic timing and original character data. Quad objects
and stock software compatibility remain outside that scope.

On the explicit Collision frame-IRQ route, an opaque regular-character pixel
participates in the existing A2 overlap latch as destination bit `80h`. With
sprite 0 selected in the source mask, an opaque overlap reads `80h`; transparent
pixels and separated objects read zero. A2 remains read-and-clear. Character,
sprite, and grid coverage is accumulated independently of paint priority. This
qualifies the named synthetic pixel-overlap cases only; quads and stock console
collision behavior are not implied.

### Collision tune on the frame IRQ

On the Collision frame-IRQ route the tune advances on the VSYNC frame IRQ at
line 242, dot 365. The frame IRQ reads `A1h` bit 3 once per interrupt and
acknowledges it. The firmware exposes `playsound` at `01A2h` and `soundirq` at
`0044h`. Two named deviations bound the sound path: `playsound` admits only the
exact `2Eh` selector, the selector-admission deviation, and ignores held Fire
while the active flag is set; the held-Fire retrigger guard then plays one
bounded tune and repeats it exactly 1052 samples later. The 24-shift
sound-service interrupt stays disabled. The installed anchors are the first
audible sample 328 at tick 29848 with value 32767 and the last audible sample
1311 at tick 119301 with value 21844, with 176 nonzero of 1315 samples. The
evidence identity is the firmware
`3b3caf70b3d06543a79b7d44dc59d1333912a5135b6ec5c2f4aec07e4cf50296`, the tune
source `0313e401cb5c7c40f00f6f209d638c01abaf3bbb234a46c2f6164b086cb73b32`, 60
cases per lane and 24 required proof markers. This qualifies the named synthetic
route only, not stock firmware, host audio playback, physical hardware or PAL
tone.

## Stock owner media

`oddytwo_stock_media` bundles the existing `oddytwo_machine_config` and
`oddytwo_character_descriptor` with three 32-byte SHA-256 digests: one for the
1,024-byte NTSC BIOS in the shim span, one for the 2,048-byte cartridge, and one
for the 512-byte 8244 charset. `oddytwo_machine_create_stock` and
`oddytwo_machine_replace_routes_stock` are the only entry points that accept the
stock tuple. The legacy create and replace entry points reject it because they
carry no digest descriptor.

The profile and route IDs remain descriptive labels; the descriptor's SHA-256
values are the content authentication. Admission checks the tuple and board,
then the exact span sizes and labels, and only then recomputes each span's
SHA-256. A span is never hashed or copied before its exact size and label
checks pass. The refusal mapping is explicit:

| Refusal class | Status |
|---|---|
| Wrong span size, null span with an exact declared size, or malformed label | `INVALID_MEDIA` |
| Recomputed digest differs from the descriptor for any span | `DIGEST_MISMATCH` |
| Mixed stock/synthetic tuple, unknown profile/board/route, or the legacy entry point with the stock tuple | `UNSUPPORTED` |
| Null output handle or null stock descriptor | `INVALID_ARGUMENT` |

A create refusal publishes no machine. A replace refusal preserves media
identity, CPU fields, internal and external RAM, VDC registers/raster/output,
timer, instruction debt, trap, guest time, held input, and queued events. A
successful stock replacement copies the media and starts a fresh zero-time
epoch. The stock NTSC profile asserts the VBlank request at line 242, dot 365
and reports it through `A1h` bit 3 until acknowledged, renders sprites
LSB-first, and renders regular characters and quad objects MSB-first. Profiles
1 and 2 keep their prior behavior. The owner-media layout, sizes and digest
policy are recorded in [stock owner media](stock-media.md). The commercial
census is not run in Phase 19 and is never reported as passed.

### Stock VDC behavior and bounded limits

The stock NTSC profile renders quad objects at `40h–7Fh` with the pinned MAME
`draw_major` geometry: the first sub-object starts at `2*(X+5)`, four
sub-objects sit on a 16-pixel pitch, the fourth sub-object's pointer fixes the
character height, each glyph row is read MSB-first, and the color is
`8 + ((color >> 1) & 7)`. Writes apply the MAME `fix_register_mirrors` rule:
quad Y/X registers mirror within each 16-byte block, and `A0h–AFh` mirrors at
`B0h–BFh`. Quad (`40h–7Fh`) and regular-character (`10h–3Fh`) writes are ignored
while the display is enabled; sprite-control writes (`00h–0Fh`) are stored
unconditionally, a bounded divergence from the reference. The `C00h–FFFh`
program mirror is verified by the existing
`cpu_page_bank` case.

The following are explicit bounded limits rather than implemented behavior:

- Quad collision is a bounded limit: the named cart writes `A2=8Fh` (mask
  `0Fh`), so only sprite classes `0–3` participate.
- LUM (`P1.7`) and the T1 counter are bounded limits and stay inert, because
  the trace does not use them.
- `B0h–BFh` reads are a bounded limit at the machine layer; only the writes
  mirror to `A0h–AFh`.
- Object and grid write gating is a bounded limit with zero observed counts:
  the named cart records `object_writes_display_enabled = 0` and
  `grid_writes_grid_enabled = 0`. Quad and regular-character writes are gated
  while display bit 5 is set; sprite-control writes (`00h–0Fh`) are stored
  unconditionally, a bounded divergence pending a cart that requires the gate.

## Hello replacement guest ABI

`ODDYTWO_ROUTE_ORIGINAL_HELLO_FIRMWARE` is an original project-authored
replacement image, not the Odyssey² stock BIOS. It is admitted with the
unmodified Sören Gust Hello v1.2 cartridge and an independently authored glyph
table. The reset vector jumps to cartridge address `0400h`; that cartridge
vector jumps to firmware setup at `02C3h`. Setup disables interrupts, selects
the VDC-only P1 path (`B7h`), enables foreground output through a real `MOVX`
write to `A0h`, and returns execution to cartridge entry `0408h`. The guest
starts automatically and has no menu or key-scan dependency.

The firmware supplies the documented guest calls `gfxoff` at `011Ch`, `gfxon`
at `0127h`, and `printchar` at `03EAh`. The display calls change A0 bit 5 through
guest VDC bus writes. `printchar` accepts `R0` as the first character-register
address, X in `R3`, Y in `R4`, character index in `R5`, and color in `R6`. It
writes Y, X, pointer-low, and pointer-high/color to the four VDC character
registers; returns `R0 + 4`, `R3 + 8`, and the transmitted pointer/color bytes in
`R5/R6`; and preserves `R1`, `R2`, and `R4`. The nine-bit table address is
`(character_index × 8 − (Y >> 1)) mod 512`; its low byte is register 2 and its
high bit occupies bit 0 of register 3 alongside the color bits. The authored
table uses MSB-first row masks for only the seven letters in `HELLO WORLD` and
a zero blank glyph. Guest instructions and `MOVX` perform these services; the
machine has no cartridge-specific rendering or dispatch path.

This guest ABI follows Gust's guide sections 2.5–2.7 (startup and the Hello
cartridge), 17.15–17.16 (graphics control), and 17.34–17.37 (`printchar` and
`selectgame`): [Videopac G7000 / Odyssey² BIOS guide](https://www.videopac.nl/g7kbios.pdf).
The source-backed call contract and headless checks qualify this named
replacement route only. They do not establish normal BIOS startup, menu/key
behavior, stock glyph compatibility, physical hardware timing, or general game
compatibility.

## Guest time and bounded execution

One guest tick is one 8048 CPU machine cycle at the profile's nominal `715909/2` ticks per second, with ten 8244 input clocks per tick. This is a declared source-model ratio, not a measured original-board phase relationship. The Intel manual describes the CPU oscillator divider; the pinned [MAME Odyssey² profile](https://github.com/mamedev/mame/blob/6791b703df25abfee13d3c4973a98a148584d066/src/mame/philips/odyssey2.cpp) supplies implementation ratios and remains corroboration rather than hardware proof.

`oddytwo_machine_run_until` accepts an absolute target and a separate finite work limit. It never advances past the target; each charged guest tick consumes one work unit, and unfinished one/two-cycle instruction debt carries into the next call. Targets are compared as `uint64_t` values without floating-point conversion. A target equal to current time completes without dispatch, including when the work limit is zero; due input at that boundary is still applied. A null machine/result or target earlier than current guest time returns `INVALID_ARGUMENT` without changing machine state or a supplied result object. A valid call initializes its result. Results distinguish target reached, work limit, unsupported opcode, and output pressure, and report actual guest ticks, work units, instruction count, applied input events, and trap address/opcode where applicable. Output pressure is a successful progress stop before dispatch or any effect of the next charged tick when the bounded frame or due-sample slot is full.

Instruction effects occur at the current dispatch boundary; timer/prescaler advancement follows charged CPU cycles, and interrupt dispatch is deferred to an instruction boundary. This is the documented diagnostic ordering, not a claim of sub-instruction or ALE-edge accuracy. Warm reset preserves the absolute timeline so later callers can retain one monotonically ordered schedule; creation and successful replacement begin at tick zero.

The decoder generally handles the Phase 1 admitted movement, exchange, arithmetic, logic, branch, stack, page/bank/table, PSW/flag, BUS/P1/P2, timer, counter, and interrupt instruction families. Other fetched opcodes stop without retiring and latch the same address/value for subsequent calls until reset or route replacement. Exact admitted bytes, costs, address behavior, and independent literal vectors are listed in the [CPU model](cpu-model.md). The [Intel MCS-48 manual](https://bitsavers.trailing-edge.com/components/intel/8048/9800270D_MCS-48_Family_Users_Manual_Jul78.pdf) is the primary source for instruction semantics; the vectors are independent of emulator output. This subset does not qualify normal firmware or general 8048 compatibility.

## Input, audio/video, and persistence boundaries

`oddytwo_input_state` stores eight keyboard row bytes and two independent joystick-port bytes. Set bits mean pressed. The valid keyboard masks are `FF/F3/FF/FF/FF/FF/00/00`; each joystick port accepts bits `1F` for Up, Right, Down, Left, and Fire. `ODDYTWO_JOYSTICK_PORT_0` and `_1` are electrical port IDs, not game-player assignments. This API carries electrical switch state only; host text entry, shortcuts, controller discovery, focus handling, and player mapping remain host policy.

Each `oddytwo_input_event` is a complete replacement snapshot at an absolute guest tick. Accepted events are copied, kept FIFO at equal timestamps, and held until the next snapshot. The 256-event limit bounds pending lookahead, not total playback: advance far enough to drain slots, then append the next chronological batch. The host must submit its complete intended event prefix through target `T` before advancing through `T`; the core cannot detect an event the host never submitted. Non-null event spans must be readable for `count` records, as with other caller-provided C spans.

The current configured build measured `sizeof(oddytwo_input_event)` as 24 bytes, the 256-record ring payload as 6,144 bytes, and held-state/index/count metadata plus layout padding as 31 bytes, for 6,175 bytes of input storage per machine. The earlier 6,176-byte observation belongs to the earlier machine layout; this one-byte layout difference is not a throughput or memory-performance improvement. The testing-only helper computes the span from the actual `oddytwo_machine` type with `sizeof` and `offsetof`. These are measured AppleClang/C17 layout values, not a portable ABI size guarantee.

Keyboard reads use the CPU-owned P1/P2 latches and the existing quasi-bidirectional latch-AND-pins path. P1.2 low enables scanning, P2.0–P2.2 select the row, P2.4 reads active-low key-present, and P2.5–P2.7 read the active-low encoded column. The 46 mapped contacts are:

| P2 row | Column 0 | Column 1 | Column 2 | Column 3 | Column 4 | Column 5 | Column 6 | Column 7 |
|---:|---|---|---|---|---|---|---|---|
| 0 | `0` | `1` | `2` | `3` | `4` | `5` | `6` | `7` |
| 1 | `8` | `9` | — | — | Space | `?` | `L` | `P` |
| 2 | `+` | `W` | `E` | `R` | `T` | `U` | `I` | `O` |
| 3 | `Q` | `S` | `D` | `F` | `G` | `H` | `J` | `K` |
| 4 | `A` | `Z` | `X` | `C` | `V` | `B` | `M` | `.` |
| 5 | `-` | `*` | `/` | `=` | `Y / Yes` | `N / No` | Clear | Enter |
| 6 | — | — | — | — | — | — | — | — |
| 7 | — | — | — | — | — | — | — | — |

The reset contact is separate from the keyboard matrix. State preserves every mapped switch even when simultaneous keys resolve to one encoded read. This source model uses highest-column priority for same-row combinations. The documented matrix and scan signals come from [Boris's Odyssey² technical notes](https://atarihq.com/danb/files/o2doc.pdf), with the row declarations corroborated by the [pinned MAME Odyssey² input map](https://github.com/mamedev/mame/blob/6791b703df25abfee13d3c4973a98a148584d066/src/mame/philips/odyssey2.cpp#L555-L633). A [TI SN74LS148 truth table](https://www.ti.com/lit/ds/symlink/sn74ls148.pdf) describes the standard active-low priority encoder used as this reversible model convention. The Magnavox service schematic identifies custom encoder/decoder parts but does not establish their complete truth table, so original-board multi-key priority and cross-row ghosting remain unqualified. The diagnostic scan executes from the internal shim; external-fetch P2 transients are not claimed.

Joystick port IDs 0 and 1 map to P2 selectors 0 and 1. With P1.2 low, `INS A,BUS` returns the selected port's Up, Right, Down, Left, and Fire contacts on BUS bits 0–4, active low; BUS bits 5–7 remain high. An unpressed port reads `FFh`. P1.2 high or P2 selectors 2–7 leave the BUS input released (`FFh`). Port IDs are electrical identities and do not assign players. The signal order and port selection follow [Boris's controller notes](https://atarihq.com/danb/files/o2doc.pdf); the [pinned MAME driver](https://github.com/mamedev/mame/blob/6791b703df25abfee13d3c4973a98a148584d066/src/mame/philips/odyssey2.cpp#L409-L449) corroborates the active-low model. No host text entry, controller discovery, focus policy, or player mapping enters the native core.

## MOVX and selected console wiring

The CPU's four `MOVX` instructions use raw eight-bit R0/R1 addresses, leave the pointer unchanged, and each cost two machine-cycle ticks. They use private external-data callbacks, separate from internal RAM, program fetch, and static BUS instructions. The CPU uses its own P1 output latch as the only selector state. P13 selects VDC and P14 selects external RAM when low; P16 is the active-high copy control. These signal meanings and the exact P13/P14/P16 copy combination follow [Boris's first-hand console notes](https://atarihq.com/danb/files/o2doc.pdf), with the caveat that the notes may contain errors or omissions.

The table lists the implementation for all P1.3/P1.4/P1.6 combinations, with every unrelated P1 output high. “Source-described” rows are the RAM-only, VDC-only, and exact copy paths. Other rows are deterministic model policy corroborated by the pinned [MAME driver](https://github.com/mamedev/mame/blob/6791b703df25abfee13d3c4973a98a148584d066/src/mame/philips/odyssey2.cpp#L370-L397); they are not a measured or independently proven board truth table.

| P13 | P14 | P16 | P1 | Read behavior | Write behavior | Evidence |
|---:|---:|---:|---:|---|---|---|
| 1 | 1 | 0 | `BFh` | No selected device; returns `FFh` | Ignored | Synthetic released-read policy |
| 0 | 1 | 0 | `B7h` | Shape byte `80h` and admitted `A0h/A1h/A2h/A4h/A5h` registers; other reads return `FFh` | Admitted sprite, shape, display, background, and tone registers | VDC-only selector is source-described; the admitted register subset is model behavior (`A0h` readback: `disasm:o2romsrc:0x011E/0x0129` and the pinned MAME `read()`) |
| 1 | 0 | 0 | `AFh` | External RAM at `00h–7Fh` | External RAM at `00h–7Fh` | RAM-only selector is source-described; A7-low decode is model policy |
| 0 | 0 | 0 | `A7h` | RAM at `00h–7Fh`; the VDC subset has no readable register in this range | RAM at `00h–7Fh` plus admitted VDC sprite-control writes at `00h–0Fh` | Overlap behavior is policy-only |
| 1 | 1 | 1 | `FFh` | No selected device; returns `FFh` | Ignored | Synthetic released-read policy |
| 0 | 1 | 1 | `F7h` | VDC reads are suppressed and return `FFh` | VDC writes remain enabled | Unusual select combination; model policy |
| 1 | 0 | 1 | `EFh` | RAM at `00h–7Fh` | RAM writes are suppressed | Unusual select combination; model policy |
| 0 | 0 | 1 | `E7h` | Reads RAM at `00h–7Fh` | Writes VDC | Source-described RAM-to-VDC copy path |

The machine owns 128 external-RAM bytes and does not mirror addresses `80h–FFh` into the low half. The first-hand notes establish capacity but do not settle the upper-half decode; A7-low selection follows the pinned MAME implementation. An unselected external-data read returns `FFh` and an unselected write is ignored as a deterministic software policy, not a claim about original-board pull-ups or bus hold.

The admitted VDC model stores four RAM-backed sprite objects, segmented grid data, display/background controls, A7–AA tone state, beam/status latches, and directional collision state. Shape bytes occupy `80h–9Fh`; sprite controls occupy `00h–0Fh`. The synthetic renderer supports the selected crop, sprite geometry/attributes, grid segments and the named smoothing/duration controls. A1 status/service acknowledgement, A2 collision read-clear, and A4/A5 beam reads follow the selected register contract. Sound-service requests use the 24-shift boundary and A1 acknowledgement described below. Unadmitted reads return `FFh` and writes are ignored. Pixels, timing and samples are deterministic synthetic source-model output based on shared 8245 mechanisms and selected MAME-derived geometry; they are not measured NTSC 8244 edge timing, analog color, speaker output or stock software compatibility.

The current AppleClang 21 C17 testing build (`ODDYTWO_TESTING`, as used by the
census and the API tests) measured `sizeof(oddytwo_vdc)` at 181,424 bytes and
`sizeof(oddytwo_machine)` at 191,824 bytes. The two indexed surfaces use
174,960 bytes. The 256-record audio ring uses 6,144 bytes at 24 bytes per
record. The four 16-byte quad blocks add 64 bytes, and the remaining VDC state
and alignment use 256 bytes (320 bytes of VDC metadata beyond the surfaces and
audio ring). Machine fields outside the VDC use 10,400 bytes.
The per-instruction PC watchpoint state is compiled only under `ODDYTWO_TESTING`,
so the installed (non-testing) `oddytwo_machine` layout is 191,680 bytes with
10,304 bytes outside the VDC. The machine's fixed allocation owns
these surfaces and queues. Output production uses no per-frame or per-sample
allocations. These measurements describe this compiler and ABI.

Each charged machine tick advances the VDC by 20 dots. The synthetic raster has 455 dots per line and 263 lines, so the first complete surface is published at guest tick 5,984 and later frames follow the same bounded phase. The public indexed8 surface is 360×243, stride 360 and 87,480 bytes. Pixel values use RGB in bits 0–2 and brightness in bit 3. The declared nominal tick rate is 715,909/2 ticks per second. Sprite writes take effect at the CPU dispatch boundary and the renderer updates pixels as the beam passes; a later write does not repaint already scanned pixels.

The three tone bytes form a 24-bit shift chain, with A9’s least-significant bit emitted first, then A8 and A7. With AA bit 4 clear the emitted bit re-enters at the top, so the chain is circular. With AA bit 4 set the chain makes noise: the bit entering the top is the emitted bit XOR the bit that was at position 5 before the shift, and the same value also replaces bit 15 of the shifted chain. Rate, volume and the 24-shift service count are the same as for tone. Sample opportunities occur globally every 91 guest ticks, beginning at tick 91. The stream shifts at each opportunity in the selected high-rate mode and each fourth opportunity in low-rate mode; the sample clock continues while sound is disabled. AA bit 5 set selects H/4 (one shift per 91 ticks), while clear selects H/16 (one per 364 ticks). A tone-byte write replaces only that byte in the current chain and resets the service count; it preserves the other live bytes and a pending IRQ. AA bit 7 gates output, its low four bits select volume, and bit 6 is ignored. A set output bit, tone or noise, produces a positive signed16 value `floor(volume × 32767 / 15)`; all other supported cases produce a valid zero sample. This is a zero-order-hold digital level, with no analog filter or physical PWM claim. The noise bit sequence matches MAME at commit [`c8ce1abda27d38f3e0c60f6e2e0c809ddfa5bc18`](https://github.com/mamedev/mame/blob/c8ce1abda27d38f3e0c60f6e2e0c809ddfa5bc18/src/devices/video/i8244.cpp); no loudness or hardware-accuracy claim is made.

`oddytwo_machine_get_av_info` reports the fixed video/audio formats, geometry, crop, tick rate, sample cadence and capacities. A null machine or output object returns `INVALID_ARGUMENT` without changing a supplied object.

`oddytwo_machine_copy_video` requires writable capacity and frame-info objects, including for null-pixel queries. With no pending frame it returns `NO_DATA`, writes the required 87,480-byte capacity, and leaves pixels and metadata unchanged. A null pixel pointer queries a pending frame’s capacity, sequence and completion tick without consuming it. A nonnull short span returns `BUFFER_TOO_SMALL`, reports the required size, and leaves pixels, metadata and machine output unchanged. A sufficient buffer receives exactly one frame and its metadata, then consumes that frame; a trailing buffer region is untouched. Null machine/capacity/metadata arguments are refused before any output or machine change.

`oddytwo_machine_read_audio` requires a writable count object. A null sample pointer with zero capacity is a nonconsuming count query (`OK` when records exist, otherwise `NO_DATA` with count zero). A nonnull pointer with zero capacity is an `OK` no-op with count zero. A null pointer with positive capacity is `INVALID_ARGUMENT` and preserves count and queue state. An empty positive read returns `NO_DATA`, count zero, and leaves sample storage untouched. Otherwise the call copies and consumes `min(capacity, queued_count)` timestamped records in FIFO order; a capacity larger than the available count reads only available records.

All A/V output spans must be readable or writable for their declared extent and disjoint from machine storage and other outputs. The caller serializes calls per machine; the API cannot detect unreadable pointers or overlapping storage. When the next tick would publish into a full frame slot or audio ring, `run_until` stops before dispatch/tick side effects. At the shared frame/sample edge on tick 23,933, either full destination blocks both publications; after draining, the same tick publishes frame 4 and sample 263 once. Guest-time and instruction debt remain at the last charged tick. Warm reset preserves VDC registers/raster, audio phase, unread outputs, input epoch and pending service level while resetting CPU execution state and P1/P2 latches. Successful route replacement clears the raster, output queues and sequence numbers with a fresh zero-time epoch; the first sample is at tick 91 and first frame at tick 5,984. Sequence 1 identifies the current route epoch and is not a globally unique generation. Refused route replacement preserves media identity and the complete pending machine state.

The API output cases verify audio-ring pressure before dispatch and during a real guest instruction's carried cycle debt, the three frame/audio fullness combinations at tick 23,933, coherent bounded phase near `UINT64_MAX`, reset/refusal/replacement postconditions, and full-stream agreement across different host advance and drain schedules. Private phase-seeding and storage-measurement hooks are compiled only into tests; they are not part of the installed interface.

The `console_copy_guest` case checks RAM-only `AFh`, VDC-only `B7h`, overlap `A7h`, exact copy `E7h`, and every other selector row as model policy. Its independent A7-low pair seeds `RAM[20h]=33h`: a write under `E7h` leaves `33h`, while a write under `A7h` changes it to `96h`. The positive copy to VDC address `80h` cannot establish this P16 write gate because A7 already excludes that address from RAM. The same guest reads and overwrites VDC `80h`, reads unsupported VDC addresses, exercises unselected reads/writes, checks RAM `7Fh` and high-half no-alias behavior, and retains separate literal results for wrong source, wrong destination, deselection, and missing seed.

With P13 and P14 both low, this VDC subset cannot distinguish a wired-AND read from RAM-priority at any overlapping response: admitted VDC read addresses are `80h`, `A0h`, `A1h`, `A2h`, `A4h`, and `A5h`, all above the external RAM decode, and low RAM addresses have no VDC response. The implementation's `AND` read and write fan-out rule are therefore source-reviewed against the selected decoder table, not presented as a guest-distinguished or board-qualified result. Guest `A0h` reads are admitted and return the latched control byte, so the BIOS `gfxoff`/`gfxon` read-modify-write sequence preserves the display state; the public A/V tracer observes the display-enable effect through pixels.

The `keyboard_joystick_guest` case reads every mapped key through guest P2 instructions and all ten joystick contacts through guest `INS A,BUS` instructions. Literal cases include press/hold/release, selected and unselected rows/ports, opposing directions, all contacts held, keyboard plus both ports, and wrong-key, missing-input, wrong-time, and wrong-port schedules. This qualifies the selected source-model convention, not the exact encoder, ghosting, or transient behavior of every original console.

On a valid run call, due events at the current boundary are applied before trap, target-now, and zero-work handling. Events becoming due are applied after each charged guest tick and before another instruction dispatch or return. An event at target `T` is applied before the call returns at `T`; it does not replay a port read from an instruction already dispatched before that boundary. `oddytwo_run_result.applied_input_events` counts consumed snapshots separately from CPU `work_units`, which continue to count charged CPU ticks. A due-now event may therefore be applied by a target-now or zero-work call without dispatching an instruction. Invalid run requests still preserve both machine and result state.

Warm reset preserves the held snapshot and pending queue along with absolute guest time. A caller that wants input released at reset must enqueue a released snapshot at the current boundary. Refused route replacement preserves the schedule; successful replacement starts a new zero-time epoch with released input and an empty queue. No input-state readback API is exposed.

The `api_input_schedule` case exercises tick-zero and exact-target events, work-limited calls before future events, due-now handling at a sticky trap, equal-tick last-snapshot ordering across batches, and refused-call state/result preservation. It compares a whole guest run with one-tick, instruction-boundary, and arbitrary partitions, including a P2 read dispatched at tick 8 followed by an event at tick 9: the in-flight two-cycle read keeps its earlier sample, and the next read at tick 17 sees the event. It also covers seeded `UINT64_MAX` boundaries, warm reset with a held key and pending release, refused and successful replacement, and interleaved machine independence.


The installed consumer uses only the staged public header, library, and CMake package. It submits complete snapshots for tick 17 and release tick 32 before advancing, then overwrites the caller's event records to exercise copied ownership. At tick 88 it checks the literal keyboard/joystick reads `RAM[23h]=E8h`, `RAM[24h]=EAh`, `RAM[25h]=EDh` and the console copy/source markers `RAM[26h]=RAM[27h]=5Ah`. Separate no-input and swapped-port instances observe `F8h/FFh/FFh` and `E8h/EDh/EAh`, respectively.

On the correct input route the guest writes its keyboard result to sprite attributes and its port 1 result to the grid color, then feeds port 0 into the circular tone register. The consumer checks literal sprite/grid pixels, all four frame sequence/tick pairs through tick 23,933, and all 263 audio sequence/tick/level records. A full-target run and an irregularly partitioned run compare the complete frame buffers, metadata, samples, guest ticks, work units, and retired-instruction totals. When the single pending-frame slot or 256-sample FIFO applies backpressure, the caller drains the available output and retries the same absolute target. The guest polls VBlank and collision state, services repeated A1 requests, and leaves checked markers in RAM. Tick 91's zero-valued audio record is a valid sample; an empty queue remains `NO_DATA`.

The installed refusal continuation runs a candidate beside an untouched control using the same copied input schedule at ticks 17 and 32, plus a future release at tick 11,980. The candidate rejects a valid-prefix/invalid-suffix input batch, a past-target advance, a one-byte video destination, a truncated media replacement, and an unsupported-profile replacement. The calls retain their distinct `INVALID_ARGUMENT`, `BUFFER_TOO_SMALL`, `INVALID_MEDIA`, and `UNSUPPORTED` outcomes. The short video call updates only the required-capacity value; its pixel byte, frame metadata, pending frame, and queued audio remain available. Repeated refusals preserve the candidate's route identity and pending frame 1/audio count of 131. Both machines then drain and resume through tick 23,933, matching semantic RAM and identity, all four frame records and 263 audio samples, and the independent fixture literals. This establishes synchronous public refusal-and-continuation behavior for the named synthetic route; it does not imply asynchronous cancellation.

Calls on one machine remain serialized by the caller; the paired machines are advanced with alternating serial calls at the tick-6,000 and tick-11,967 checkpoints, while existing instance-isolation cases retain separate-machine coverage. The caller must supply readable media and input spans and writable output spans for every declared extent. The API cannot detect unreadable memory or overlapping objects; output pixels, capacity values, metadata, samples, and machine storage must follow the documented disjoint-storage preconditions. The one-byte video destination is backed by one real writable byte, and the truncated media request points to a readable full fixture while declaring the shorter size.

These checks establish the named synthetic fixture route through the exact relocated installed library, with source and provider-build reads denied to the detached consumer's configure/build/test commands on the observed Darwin host. They do not establish firmware boot, stock glyph compatibility, original-board timing, broad game compatibility, equivalent isolation on other platforms, or publication rights. The fixture uses no BIOS, character ROM, voice data, or game bytes; see the [diagnostic fixture record](diagnostic-fixture.md) for independent literals and fixture distribution details.

`ODDYTWO_STATUS_NO_DATA` means a supported output queue is currently empty; it is distinct from unsupported capability. `ODDYTWO_STATUS_UNSUPPORTED` identifies a profile, board, or route that this build does not implement. These status values are separate from successful run stop reasons such as an unsupported fetched opcode or output pressure. The [version 1 native save specification](native-save.md) defines the stock-route state encoding and the export and restore calls. Durable storage remains the host's responsibility.

## LibFuturo fit

The selected implementation boundary is OddyTwo's native API. A local read-only review of the experimental LibFuturo contract found no lossless mapping for the complete keyboard/input state and Odyssey² machine-cycle timeline required by this route, and no distinct asset mapping that qualifies the selected synthetic inputs. That inspection was local-only, not public release evidence. No Odyssey² LibFuturo route is selected or qualified; matching an API name or passing a CPU-only test would not establish adoption.

## Scope limits

The installed smoke test proves that a separately configured C project can find and link the relocated package, exercise scheduled and wrong-port input, observe the selected sprite/grid/audio route, drain bounded output under pressure, compare full and partitioned advancement, continue after the named public refusals, warm-reset, and destroy. The source-tree `keyboard_joystick_guest` case checks all 46 mapped keys and both joystick ports independently. This does not qualify full VDC behavior, hardware timing, firmware boot, stock graphics or sound, ABI stability, equivalent source-denial on other platforms, or publication rights. The [whole-route qualification report](qualification.md) describes the current local evidence and unqualified boundaries.
