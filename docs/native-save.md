# Native save format, version 1

The native save API supports the stock NTSC 8244, unbanked 2 KiB route.
It captures a serialized public-call
boundary, including output pressure, a latched trap, instruction debt and input
due at the current tick. It is not a file-management, slot or migration API.
The host owns persistence and must protect private media and save bytes.

All integers are little-endian, with no padding. `u8`, `u16`, `u32`, and
`u64` are unsigned 1-, 2-, 4-, and 8-byte integers; `i16` is a two's-complement
signed 16-bit integer. Arrays are in increasing index order. There are no
optional extensions, alternate encodings, or trailing bytes. Increment the
version for an incompatible change. The version covers encoding and validity,
not emulation behavior: a checkpoint from a session that uses noise, whether or
not noise is on at the save, can continue differently across releases that do
and do not model it. The SHA-256 trailer detects
accidental corruption; it is not authentication against an attacker.

## Native calls

Call `oddytwo_machine_export_save(machine, NULL, &size)` to query the exact
size, then supply a writable span and its capacity. A short span returns
`BUFFER_TOO_SMALL` and updates only the size. Export consumes no output and
does not run the guest. The host may destroy the source after export.

Call `oddytwo_machine_restore_save(machine, bytes, size)` on a fresh or live
stock machine. The input remains caller-owned. A successful restore replaces
the guest timeline, including future input and unread output. A refusal
preserves the entire session. Status names use the omitted `ODDYTWO_STATUS_`
prefix. Both calls report `INVALID_ARGUMENT` for required null pointers and
`UNSUPPORTED` for non-stock machines. Restore checks the following in order.

1. Bad extent, magic or declared length returns `INVALID_SAVE`.
2. A different version returns `UNSUPPORTED`.
3. Bad checksum or wrong configuration IDs return `INVALID_SAVE`.
4. A different media digest returns `DIGEST_MISMATCH`.
5. Allocation failure returns `NO_MEMORY`. Invalid body or state returns
   `INVALID_SAVE`. Success returns `OK`.

## Header and identity

The 132-byte header is, in order: eight ASCII bytes `ODDYSAVE`; `u32` version
1; `u32` total byte length including header and trailer; five `u32` IDs
`profile_id`, `board_id`, `shim_route_id`, `cartridge_route_id`,
`character_route_id`; then three raw 32-byte SHA-256 digests of the owned BIOS,
cartridge and character-table bytes, respectively. Version 1 requires IDs
`3, 1, 8, 9, 10` and the stock route's 1,024-, 2,048-, and 512-byte media.
Compute digests from the machine-owned bytes, not labels or caller pointers.
All IDs and all three digests must match the destination. Labels are neither
encoded nor matched; destination labels and owned media stay intact.

## Body, in wire order

The following table fully defines the body. Adjacent names are separate fields
in the order shown; all unqualified fields in the CPU and VDC rows are `u8`.
There is no C structure representation on the wire.

| Field | Encoding |
|---|---|
| Guest time and external RAM | `u64 guest_ticks`; 128 raw RAM bytes |
| CPU | 64 raw `ram` bytes; `accumulator`, `psw`, `flag1`, `memory_bank`, `p1_latch`, `p2_latch`, `bus_latch`; `timer`, `timer_prescaler`, `counter_ticks_since_edge`, `timer_running`, `counter_running`, `t1_previous`, `timer_overflow`, `timer_irq_pending`, `external_interrupt_enabled`, `timer_interrupt_enabled`, `irq_active`, `irq_kind`; `instruction_debt`, `u16 pc`, `trap_latched`, `u16 trap_pc`, `trap_opcode` (90 bytes) |
| Held and queued input | Held state: 8 `keyboard_rows` bytes then 2 `joystick_ports` bytes; `u16 input_count`; each active event in FIFO order is `u64 guest_tick` then a 10-byte state. Count is 0–256. |
| VDC before surfaces | `regular_character[12][4]`, `quad[4][16]`, `sprite_y[4]`, `sprite_x[4]`, `sprite_attribute[4]`, `sprite_shape[32]`, `grid_horizontal[9]`, `grid_horizontal_ninth[9]`, `grid_vertical[10]`; `display_control`, `color_latch`, `overlap_enable`, `overlap_status`, `position_frozen`, `sound_service_pending`, `frame_irq_pending`, `latched_beam_x`, `latched_beam_y`, `sound_control`; `u32 tone_shift`; `shifted_bit`, `sound_service_count`, `sample_phase`, `low_rate_phase`; `u16 raster_line`, `u16 raster_dot` (206 bytes) |
| Video | 87,480 raw bytes of `working`; `u8 completed_valid`; if 1, 87,480 raw `completed` bytes followed by `u64 completed_info.sequence`, `u64 completed_info.completion_guest_tick`; then `u64 frame_sequence`. If 0, the completed bytes and info are absent. |
| Audio | `u16 audio_count`, then active FIFO records, each `u64 sequence`, `u64 guest_tick`, `i16 value`; `u64 audio_sequence`. Count is 0–256. |
| Trailer | 32 raw SHA-256 bytes over every preceding byte, including the complete header and body. |

Video bytes are indexed pixels with only bits 0–3 used. Both surfaces matter:
at tick 5,984 the next working frame already contains 15 pixels. FIFO entries
are encoded from head to tail, not physical ring indices. Inactive slots and
stale completed-frame storage are absent, making the byte representation
unique for the same serialized state and media. The minimum is 88,107 bytes;
the maximum is `88107 + 256*18 + 87496 + 256*18 = 184819` bytes, below
192 KiB (196,608 bytes).

## Validation and restore

Treat imported bytes as untrusted. Check the exact total length and every
conditional/count extent with overflow-safe arithmetic before access; reject
unknown versions, non-stock or mismatching identity, bad checksum, malformed
fields and any trailing bytes. The checksum covers identity and payload. Check
before committing any changes, including on a live machine. A refusal leaves
the complete destination and caller output unchanged, except a documented
required-size result for a short export buffer.

Field checks include: booleans `flag1`, `memory_bank`, `timer_running`,
`counter_running`, `t1_previous`, `timer_overflow`, `timer_irq_pending`,
`external_interrupt_enabled`, `timer_interrupt_enabled`, `irq_active`,
`trap_latched`, `position_frozen`, `sound_service_pending`,
`frame_irq_pending`, `shifted_bit`, and `completed_valid` are 0 or 1;
`irq_kind` is 0–2, and is 0 iff `irq_active` is 0; `psw` bit 3 is set;
`pc` and `trap_pc` are at most `0x0fff`; `instruction_debt` is 0 or 1 at a
public boundary; timer and counter cannot both be running;
`timer_prescaler` is below 32 and `counter_ticks_since_edge` at most 3.
`tone_shift` fits 24 bits, `sound_service_count` is below 24, `sample_phase`
below 91, `low_rate_phase` below 4, `raster_line` below 263 and `raster_dot`
below 455. `overlap_enable` fits six bits and each ninth-grid byte fits one bit.
Input keyboard row masks are `ff f3 ff ff ff ff 00 00`, and joystick masks are
`1f 1f`. Events are nondecreasing and at or after `guest_ticks`; equal and
due-now events remain in FIFO order.

For `t = guest_ticks`, let `dots = (t % 119665) * 20` and
`frames = (t / 119665) * 20 + dots / 119665`. The raster's linear position is
`dots % 119665`, so `raster_line = position / 455` and `raster_dot = position
% 455`; `frame_sequence = frames`. `sample_phase = t % 91`,
`audio_sequence = t / 91`, and `low_rate_phase = audio_sequence % 4`.
These formulas avoid overflowing a 64-bit multiplication. A pending frame
has sequence `frames` and completion tick `ceil(frames * 119665 / 20)`;
compute the latter as `(frames / 20) * 119665 + ceil((frames % 20) * 119665 /
20)`. A nonempty audio FIFO contains the final `audio_count` consecutive
sequences ending at `audio_sequence`, each with tick `sequence * 91`, and
each value is zero or `floor(volume * 32767 / 15)` for volume 1–15. Counts
cannot exceed their sequence counters. Check arithmetic before multiplying.

Stage a single candidate machine, validate it, and only then commit. Rebind
CPU bus callbacks and context and the VDC character-table pointer to the
destination's owned storage; derive `frame_irq_enabled` and `sprite_lsb_first`
from its profile. Do not serialize pointers, labels, media, ring heads,
inactive slots, structure padding, or testing-only observers. Rebuild rings
in FIFO order. Total temporary restore storage is limited to 256 KiB (262,144
bytes), including the staged machine and any additional temporary storage;
avoid a second full save or machine copy. This limit must be measured for each
supported build rather than inferred from a single ABI.

A size query reports the exact current size. Export to a caller-owned buffer
must report the required size and leave a short buffer untouched; a sufficient
buffer receives exactly that many bytes and leaves its tail untouched. The
caller serializes all calls per machine and supplies readable/writable,
mutually disjoint spans and size objects. Restore accepts a fresh or live
matching machine. No API may silently change the destination's identity,
labels, bindings, or media. See the [native API contract](native-api.md).

## Structural sample

For a fresh machine with zero-filled synthetic BIOS, cartridge and character
bytes of the stock span lengths, the first 36 bytes are `4f 44 44 59 53 41 56
45 01 00 00 00 2b 58 01 00 03 00 00 00 01 00 00 00 08 00 00 00 09 00 00 00
0a 00 00 00`. At body offsets relative to byte 132, the only nonzero bytes are
CPU `psw = 08` at 201, P1/P2/BUS latches `ff ff ff` at 204–206, and
`t1_previous = 01` at 212. All queues, surfaces and other body bytes are zero.
The three header digests are SHA-256 of 1,024, 2,048 and 512 zero bytes,
respectively. The trailer is
`d3bf6842952150f189eba93c79c5b00a02bdf695ae8ba30a816bded3f2b8ce09`.
This is a format example, not a qualified firmware or content fixture.
