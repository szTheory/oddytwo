# Stock-route census

The census is the evidence authority for Phase 20. It boots the stock NTSC
tuple under a bounded total work cap, drains completed audio/video output, and
records the first unsupported opcode and the first unhandled VDC register
accesses. Every later CPU or VDC feature must cite a census entry or a named
disassembly fact; nothing is implemented from prediction.

The owner media is staged in ignored `.local/stock/` (BIOS, charset and the
UFO!/Satellite Attack cartridge with `SHA256SUMS`), and the 600-frame stock
census has run. Three owner-media lanes consume that tuple: the census runner
(`tools/run-census.sh`), the play runner (`tools/run-play.sh`) and the
local-only libretro stock smoke (`tools/run-libretro-stock-smoke.sh`). The
tracked artifact is the schema, the runners and the citation rule, not the
commercial result. An absent run is recorded as `not run — owner media absent`
and is never reported as passed or cited as evidence.

## What the census proves, and what it does not

It proves the harness contract: a bounded run of an admitted stock tuple, the
first unsupported-opcode PC and opcode, the first unhandled VDC read address,
byte-identical repeat runs, and an honest not-run report without owner media.
The stock VDC write map is total across `00h–FFh`, so a handled write is never
reported; the unhandled-read observer is the remaining positive control.

The census alone does not prove stock BIOS boot. The play lane does: it boots
the staged tuple through the native API, proves SELECT GAME within 300 frames
with the 11 guide-position glyph cells, and proves SPACE enters the cart. It
does not prove general commercial compatibility or physical-hardware timing.
Those depend on owner media and remain outside the public tree.

## Report schema

Reports use schema `oddytwo-stock-census-v1` with a fixed field order and no
host paths or timestamps in the body:

- `schema`
- `status` (`run`)
- `media`
  - `bios_bytes`, `bios_sha256`
  - `charset_bytes`, `charset_sha256`
  - `cartridge_bytes`, `cartridge_sha256`
- `limits`
  - `frames`
  - `work_limit`
- `result`
  - `stop_reason`
  - `guest_ticks`
  - `work_units`
  - `instructions`
  - `video_frames`
  - `audio_samples`
  - `input_events_applied`
  - `quad_nonoff_writes`, `object_writes_display_enabled`,
    `grid_writes_grid_enabled` (counts)
  - `sprite0_x_min`, `sprite0_x_max` (integer or `null`)
  - `beam_x_min`, `beam_x_max`, `beam_y_min`, `beam_y_max` (integer or `null`)
  - `select_game_glyph_cells`, `select_game_glyph_mismatches` (counts)
  - `score_before`, `score_after`, `score_delta` (integer or `null`)
  - `first_trap` (`{"pc": <n>, "opcode": <n>}` or `null`)
  - `unhandled_vdc_read` (address or `null`)
  - `unhandled_vdc_write` (address or `null`)
  - `checkpoints`
    - `waitvsync_tick`, `getkeystroke_tick`, `select_game_tick`,
      `cart_entry_tick`, `cart_start_tick`, `clock_da_tick` (first guest tick
      at which the named PC executes, or `null`)
    - `select_game_frame` (`select_game_tick` divided by 5984, or `null`)
    - `cart_entry_accumulator` (the CPU accumulator at the cart entry PC, or
      `null`)

Checkpoint fields are recorded per instruction from the named PC watchpoints,
not sampled at frame boundaries, so a brief cart-entry transient is not missed.
Every checkpoint value is an integer or `null`.

`stop_reason` is one of `target-reached`, `work-limit`, `unsupported-opcode` or
`no-progress`.

## Deterministic input schedule

`--schedule <path>` applies a deterministic input timeline at absolute guest
ticks. Each non-comment line is a change record: a tick, then either
`key <row> <mask>` or `joy <port> <mask>`. Integers are decimal or `0x`-prefixed
hex; `#` starts a comment. A change record updates a running input state, and
the census enqueues a full snapshot of that state at the tick. Ticks must be
nondecreasing, keyboard rows are `0–7`, row masks must match the machine's
admitted masks (`FF/F3/FF/FF/FF/FF/00/00`), joystick ports are `0–1`, and
joystick masks stay within `1F`. A malformed line, a decreasing tick, or more
than 256 records fails closed with a named error and writes no report.

There is no default key or joystick; an empty or absent schedule means no
input. A schedule is the only input source, and the harness never injects a
default event. The count of applied snapshots is reported as
`input_events_applied`.

## VDC counters, glyph proof and score

The VDC observer records `quad_nonoff_writes` (writes to `40h–7Fh` with a value
other than `F8h`), `object_writes_display_enabled` (writes below `80h` while
display bit 5 is set) and `grid_writes_grid_enabled` (writes `C0h–E9h` while
grid bit 3 is set). It records the sprite 0 X range on writes to `01h` and the
`A4h`/`A5h` beam X/Y ranges on every read, each as an integer or `null`. The
sprite range excludes the `F8h` reset/off-screen marker, so it describes active
ship positions: a no-joystick control has `sprite0_x_min` equal to
`sprite0_x_max`, while the play session moves the range.

`select_game_glyph_cells` counts regular-character cells at Y=`70h` and X=`28h`
through `78h`. `select_game_glyph_mismatches` reproduces the renderer's
regular-character geometry against the retained last completed frame and the
character registers snapshotted when that frame was drained: a set glyph bit
must render the cell's character color `8 + ((color >> 1) & 7)`. Clear bits are
not compared, so overlapping same-color sprite, grid or quad content cannot
cause a false mismatch. Registers are captured at the drain boundary, so a guest
rewrite between frame publication and drain is a documented tolerance. It is `0`
when every cell matches the owner charset.

`--score-address <hex>`, `--score-bytes <n>` (`n` is 1–3) and
`--score-space internal|external` (default `external`, the cart's 128-byte RAM)
select a packed-BCD score. The census performs a controlled named-address read
before and after the run and reports `score_before`, `score_after` and
`score_delta` as integers, decoding the bytes as little-endian packed BCD. The
read yields only an integer; no RAM byte, register tuple or score byte is ever
reported. The play lane pins `--score-address 0x13 --score-bytes 1
--score-space external`, the cart's single-byte packed-BCD score. The UFO!
manual documents 1, 3 and 10 points for the three UFO types; the play run
accepts only those deltas.

A report contains only media sizes, SHA-256 values, PCs, opcodes, register
addresses, counts, derived position/accumulator/score integers
(`sprite0_x_min`/`sprite0_x_max`, `beam_x_min`/`beam_x_max`/`beam_y_min`/
`beam_y_max`, `cart_entry_accumulator`, `score_before`/`score_after`/
`score_delta`) and stop metadata. It never contains register dumps, RAM dumps,
frame pixels or media bytes. Reports stay under 4096 bytes
regardless of the frame count, and the self-test rejects any `ram` or `pixels`
key.

## Where reports live

Reports are written to `.local/census/report.json` by default. The play lane
writes its reports and schedule files to `.local/play/`. The repository ignores
`/.local/`, so no report, media byte, schedule-derived guest byte or
ROM-derived frame enters tracked files, CI logs or release archives.

## Required control versus the owner-media lane

`census_selftest` is the required synthetic control. It runs with original
emitted bytes, proves the trap and unhandled-register reporting, proves
byte-identical repeat runs, proves the work cap and A/V drain, and proves the
absence path. Its synthetic `40h` write is a mapped quad register, so the
unhandled-write field is null while the `40h` read exercises the read
observer. It is the only census case in the required CTest inventory.

The owner-media runner (`tools/run-census.sh`) is not a required CTest case and
must never be registered with `add_test`. CI stays green when `.local/stock/`
is absent.

These lanes feed the single public [compatibility matrix](compatibility.md).
The play, census and libretro not-run reports all carry `scope: local-only` and
`ci_claim: false`, so a clean checkout is never mistaken for CI evidence.
`tools/check-owner-media-lanes.sh --not-run-only` runs in Linux CI: it drives
all three runners against an absent media tuple, asserts the four-field not-run
contract, and proves none of the three runner names appears in the required
CTest inventory or in any workflow.

## Owner-media play lane

`tools/run-play.sh` is the second owner-media lane. It consumes the same staged
tuple and stays out of the required inventory: it is never registered with
`add_test`, and CI stays green when `.local/stock/` is absent because the
runner prints `not run — owner media absent` and exits 0.

```sh
tools/run-play.sh --binary build/dev/oddytwo_census --script bring-up
```

- `--script bring-up` runs two bounded 300-frame invocations. The first asserts
  `stop_reason` is `target-reached`, no trap, no unhandled VDC access, a
  `select_game_tick`, `select_game_frame` at most 300, 11 glyph cells at
  Y=`0x70` and X=`0x28..0x78`, zero glyph mismatches against the owner charset,
  and no cart entry. The second applies a SPACE schedule and asserts a cart
  entry at `0x408` with accumulator `0x0C`, a cart start at `0x500`, and the
  same frame bound.
- `--script key` runs only the scheduled key-entry invocation.
- `--script admission` runs the negative controls below.
- `--script play` runs the pinned 60-second session below.
- `--script controls` runs the play controls below.
- `--script derive` rebuilds and runs the local-only derivation probe when
  `.local/play/derive-probe.c` is present.

The key schedule presses SPACE as keyboard row 1, mask `0x10`, at tick 7984 and
releases it at tick 20000. The release must stay past the BIOS key poll near
tick 12290 because input snapshots are applied at slice boundaries; an earlier
release is seen as no key.

The BIOS jumps to the cart entry vector `0x408`, not to the page base `0x400`.
PLAY-09 names `0x400` as the cart page; the entry vector at `0x408` holds the
first cart instruction, which jumps to `0x500`. The runner asserts both
checkpoints.

### 60-second play

`--script play` runs 3,600 frames (21,542,400 guest ticks) under an explicit
`--work-limit 25000000`, so a work-limit stop is never accepted as play
evidence. The pinned schedule has 218 records: SPACE row 1 mask `0x10` at tick
7984 and release at 20000, LEFT on joystick port 0 from 30000 to 130000, then a
FIRE pulse every 200,000 ticks from 140,000 with a 10,000-tick hold through
21,340,000. The schedule is deterministic and is the local derivation's
winning candidate.

The run asserts `stop_reason` is `target-reached`, no trap, no unhandled VDC
access, a cart entry with accumulator `0x0C`, integer `score_before` and
`score_after`, a `score_delta` of 1, 3 or 10, `sprite0_x_max` greater than
`sprite0_x_min`, `input_events_applied` equal to the schedule record count, and
`quad_nonoff_writes` at least 1. It runs twice and requires byte-identical
reports. The report is `.local/play/play.json`.

The score address is derived once, locally: an untracked probe under
`.local/play/` boots the same tuple through the public API, tries candidate
schedules, snapshots the 64-byte internal and 128-byte external RAM before and
after each run, and accepts the first candidate whose packed-BCD delta is 1, 3
or 10 and whose sprite X range moves. The probe records only ticks, addresses,
spaces and integer scores in `.local/play/score-derivation.txt`. The pinned
address, byte count and space are literals in `tools/run-play.sh`; the play
lane does not depend on the probe.

### Play controls

`--script controls` keeps the key entry and the full 60-second window and
changes exactly one input class. Each control writes
`.local/play/control-<name>.json` and asserts the cart entry with accumulator
`0x0C`.

| Control | Change | Intended failure |
|---------|--------|------------------|
| `no-joystick` | Remove every `joy` record | Ship X range unchanged |
| `wrong-port` | Rewrite every `joy` record from port 0 to port 1 | Ship X range unchanged |
| `no-fire` | Remove only the FIRE presses, keep the movement | No score |

The game awards its 1/3/10 points through a shared UFO collision handler; a
stationary ship still collides with UFOs, so the no-joystick and wrong-port
controls prove the absence of ship movement rather than a zero score. The
no-fire control proves the score requires fire: with the same movement and no
fire presses, the score stays 0. The script also requires the no-joystick and
wrong-port score deltas to match, so both controls leave the same collision
baseline. A control that moves the ship when it should not, scores when it
should not, or loses the cart entry fails the script.

### Play bounded limits

- Quad collision is not enabled by the named cart: it writes `A2 = 0x8F`
  every frame, which selects only sprite classes `0x0F`. Quads render but do
  not participate in quad collision.
- LUM and T1 are not required by the trace; they remain out of scope. Noise was
  also unused by the trace and is now modelled (see the
  [native API](native-api.md)).
- Beam phase follows the documented `X = dot/2`, `Y = line & 0xFF` formula
  rather than a per-read MAME comparison.
- Object and grid write gating is a bounded limit with zero observed counts:
  the 60-second play report records `object_writes_display_enabled = 0` and
  `grid_writes_grid_enabled = 0`, and the play lane asserts both. Quad and
  regular-character writes are gated while display bit 5 is set; sprite-control
  writes (`00h–0Fh`) are stored unconditionally, a bounded divergence from the
  reference that the zero count keeps inert for the named cart.

### Admission controls

Every control changes exactly one input or one digest, and the script fails if
any control passes for the wrong reason. The intended failure for each control
is listed below; a control that exits 0 or enters the cart as SPACE would is a
harness rescue, not a pass.

| Control | Change | Intended failure |
|---------|--------|------------------|
| `no-key` | Empty schedule; the key press record is removed | No cart entry and no `0x500` hit |
| `wrong-key` | Row 0 mask `0x02` (the documented `1` contact) replaces SPACE | No entry, or an entry with `A != 0x0C`; the harness reports the observed value |
| `wrong-bios` | All-zero BIOS digest | `admission refused: digest-mismatch`, no report |
| `wrong-charset` | All-zero charset digest | `admission refused: digest-mismatch`, no report |
| `wrong-cart` | All-zero cartridge digest | `admission refused: digest-mismatch`, no report |
| `corrupt-cart` | One byte flipped in a copy, original digest passed | `admission refused: digest-mismatch`, no report |

The script never relies on the cart rejecting a wrong key: it compares the
observed accumulator against `0x0C`. Control reports and logs stay under
`.local/play/` and are never tracked.

## Owner-media libretro stock smoke

`tools/run-libretro-stock-smoke.sh` is the third owner-media lane. It boots the
same staged tuple in RetroArch 1.14.0 under xvfb in the pinned Debian image and
records a local-only 60-second play session. It is never a CTest case, never
registered with `add_test`, and never CI evidence. When any media file is
absent it prints `not run — owner media absent` and exits 0, so CI stays green
without `.local/stock/`.

The host wrapper mounts the repository read-only at `/src`, the owner media
read-only at `/owner` and the evidence directory writable at `/evidence`, then
runs the in-container recorder (`tools/record-libretro-stock-smoke.sh`) under
xvfb. The recorder sets `system_directory` to `/owner`, reads `o2rom.bin` and
`charset_i8244.bin` by their fixed names, enters the cart with SPACE, moves the
ship and pulses Fire. Output stays under the ignored
`.local/verification/libretro-stock/` directory: `summary.json`,
`observations.json`, the recordings and logs. The evidence carries
`scope: local-only` and `ci_claim: false`.

The smoke asserts a cart transition, ship movement and a frame-region change (a
whole-frame pre-fire/post-fire signature difference). The exact external RAM
0x13 packed-BCD score delta is not exposed through the libretro ABI, so the
evidence records an explicit deferral to the native play lane above.

## Phase 20 citation rule

Every implemented CPU or VDC feature cites exactly one of:

- `census:<field>@<hex>`, for example `census:first_trap@0x400` or
  `census:unhandled_vdc_write@0x40`; or
- `disasm:<source>:<address>`, for a named disassembly fact.

The two namespaces are disjoint: a feature cites a census entry or a
disassembly fact, never both. A not-run census cannot be cited as evidence for
any CPU or VDC feature.

When several traps or unhandled registers occur, the report records the first
by guest tick and PC. The observer stores only the first occurrence and never
merges a later one into that entry.

## Owner pre-flight

1. Place the owner-supplied `o2rom.bin` (1024 bytes), `charset_i8244.bin`
   (512 bytes) and `o2_30.bin` (2048 bytes) in ignored `.local/stock/`.
2. Optionally add `.local/stock/SHA256SUMS` so the runner resolves the expected
   digests instead of recomputing them.
3. Build the testing tree and run the census:

   ```sh
   cmake -S . -B build/dev -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
   cmake --build build/dev --parallel
   tools/run-census.sh --binary build/dev/oddytwo_census
   ```

The `--binary` path is required because the runner has no default census
executable. `--media`, `--bios`, `--cart`, `--charset`, `--output`, `--frames`
and `--work-limit` override the defaults.
