# Stock-route census

The census is the evidence authority for Phase 20. It boots the stock NTSC
tuple under a bounded total work cap, drains completed audio/video output, and
records the first unsupported opcode and the first unhandled VDC register
accesses. Every later CPU or VDC feature must cite a census entry or a named
disassembly fact; nothing is implemented from prediction.

The commercial UFO!/Satellite Attack run is deferred until the owner supplies
`.local/stock/`. The tracked artifact is the schema and the citation rule, not
the commercial result. An absent run is recorded as `not run — owner media absent` and is
never reported as passed or cited as evidence.

## What the census proves, and what it does not

It proves the harness contract: a bounded run of an admitted stock tuple, the
first unsupported-opcode PC and opcode, the first unhandled VDC read address,
byte-identical repeat runs, and an honest not-run report without owner media.
The stock VDC write map is total across `00h–FFh`, so a handled write is never
reported; the unhandled-read observer is the remaining positive control.

It does not prove stock BIOS boot, rendering fidelity, commercial
compatibility, or the commercial census result. Those depend on owner media
that is absent from the public tree.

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

A report contains only media sizes, SHA-256 values, PCs, opcodes, register
addresses, counts and stop metadata. It never contains guest RAM, VDC register
values, frame pixels or any media bytes. Reports stay under 4096 bytes
regardless of the frame count, and the self-test rejects any `ram` or `pixels`
key.

## Where reports live

Reports are written to `.local/census/report.json` by default. The repository
ignores `/.local/`, so no report, media byte or ROM-derived frame enters
tracked files, CI logs or release archives.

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
