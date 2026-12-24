# Local route qualification

Developers can use one headless command to reproduce the installed synthetic
route and inspect what the result establishes. Run it from the repository root:

```sh
cmake -P tools/qualify.cmake
```

The defaults use the repository containing the script, `build/qualification`,
and `SANITIZERS=ON`. The workflow configuration uses this same command. It
serializes work on the selected output root and runs the ordinary lane followed
by the requested sanitizer lane. Use `SANITIZERS=OFF` for an explicitly
ordinary-only run:

```sh
cmake -DSANITIZERS=OFF -P tools/qualify.cmake
```

Set `SOURCE_DIR` and `QUALIFY_DIR` with CMake `-D` options when another local
checkout or output root is needed. Do not run another check against a shared
output root at the same time. The per-configuration checker remains the proof
spine for one lane; the qualifier calls it once for each selected lane.

For focused review of the current reports and disposable evidence controls,
use:

```sh
cmake -DQUALIFY_MODE=contracts -P tools/qualify.cmake
```

Contracts mode needs a completed report and its lane reports from the current
source snapshot. It does
not configure, build, install, or run the positive route, and it verifies that
the published report bytes remain unchanged. A contracts-only result is not a
new route qualification.

## Pre-tag proof and the post-publish close

The pre-tag local proof is the canonical qualifier plus the reproducibility
gate: run `cmake -P tools/qualify.cmake`, then run the reproducibility gate
against the qualification worker's clean builds. The qualifier proves the
required route inventory, and the reproducibility gate proves the pinned
firmware, tune, joystick and version-free README identities before any tag is
cut.

`tools/check-milestone-close.sh` is a post-publish, read-only check. It fails
before the release exists by design, because it requires the published release,
its four assets and their attestations. Never present a pre-publish failure as
a defect; the local qualification and reproducibility gates are the proof that
precedes publication.

## What a passing report means

The ordinary and supported instrumented configurations each compare the
independently authored case inventory against the C registries, CTest
discovery, and parsed JUnit execution records. Every required case must execute
once; missing, duplicate, disabled, skipped, or failed records are rejected.
CTest's JUnit output is available at the declared CMake 3.21 minimum. The
checker does not depend on the later `--no-tests=error` option; it keeps its
own exact discovery and execution checks. See the [CTest 3.21 manual](https://cmake.org/cmake/help/v3.21/manual/ctest.1.html).

The current inventory includes the [Docking Beacon](docking-beacon.md) native
playback test. Its gameplay observations are independent of the installed
diagnostic fixture and its benchmark.

Each lane also retains the eight inherited behavior controls, seven separate
installed-package outcomes, and 25 required proof markers (seven package and
eighteen consumer). Added
controls exercise a real subprocess timeout, guest work-budget exhaustion,
an unsupported-opcode guest stop, and missing, empty, or skipped execution
records through the same classifier and parser used by the positive lane.
No-op, unrelated-error, and unexpected-success counterexamples are rejected.
Disposable report mutations go through the same validator used for genuine
lane aggregation. Timeout results are classified separately from numeric
process exits as specified by CMake's [`execute_process`](https://cmake.org/cmake/help/v3.21/command/execute_process.html).

The local JSON report uses schema `oddytwo-route-qualification-v1` and is written
to `build/qualification/qualification-report.json` only after all selected
evidence and lifecycle controls pass. It binds the source base revision to a
separate digest over the sorted working-tree inputs, including uncommitted or
untracked source files. The base revision alone is not an exact source claim.
Each lane records its actual toolchain, exact execution inventory, route and
fixture metadata, and its own relocated installed-library digest. Ordinary
benchmark evidence is tied to the ordinary artifact; the instrumented artifact
has its own digest and semantic result. The report contains no absolute or
private workspace paths.

An owned run removes a stale final success after acquiring the output lock. A
candidate is validated before the parent adds its own timing and atomically
publishes the final report. Disposable interruption and lock-contention
controls verify that a timeout removes seeded stale success and a contending
caller leaves owner evidence untouched. The outer worker and lane spans are
reported separately from nested configure/build/install/CTest/consumer stages.
Parent candidate validation and its four path-mutation controls, final JSON augmentation, rename, and console output are outside the worker span. The parent projects the whole candidate through explicit field allowlists and compares embedded lanes to their validated evidence before publication.

## Current evidence identity

The current inventory executes 61 cases per lane with 0 skipped and 25 required
proof markers (seven package and eighteen consumer). The Collision evidence is
bound to firmware
`3b3caf70b3d06543a79b7d44dc59d1333912a5135b6ec5c2f4aec07e4cf50296`, tune source
`0313e401cb5c7c40f00f6f209d638c01abaf3bbb234a46c2f6164b086cb73b32` and default
joystick image
`6e2634617fd2d8f22c015e938f1a747ede0bab6441e832319b6d7d778985f47d`. The tune
runs on the VSYNC frame IRQ with the exact `2Eh` selector and the held-Fire
retrigger guard. The focused release gate is
`cmake -DQUALIFY_MODE=release-gate -P tools/qualify.cmake`.

### Clean rebuild reproducibility

From the repository root, build the three source images into fresh directories,
then run the gate:

```sh
cmake -DHELLO_BUILD_DIR=build/clean/hello -P tools/build-hello.cmake
cmake -DHELLO_BUILD_DIR=build/clean/hello \
  -DJOYSTICK_BUILD_DIR=build/clean/joystick -P tools/build-joystick.cmake
cmake -DHELLO_BUILD_DIR=build/clean/hello \
  -DCOLLISION_BUILD_DIR=build/clean/collision -P tools/build-collision.cmake
cmake -DREBUILD_DIR=build/clean/collision \
  -DJOYSTICK_BUILD_DIR=build/clean/joystick -DREADME=docs/steam-deck.md \
  -P tools/check-release-reproducibility.cmake
```

The gate compares the firmware, cartridge, glyph, tune and default-joystick
digests and the provenance keys to the pinned values, and runs the version-free
README check. The canonical qualification invokes it before any release
acceptance, so a changed firmware, cartridge, glyph, tune, joystick or
provenance value fails closed.

## Observed local run

An earlier observed 49-case diagnostic run used AppleClang 21.0.0.21000101, CMake 4.4.3,
Unix Makefiles, Release, Darwin 25.6.0 and arm64. ASan/UBSan support and semantic
execution were confirmed. The declared CMake3.21 minimum, GCC and other host
backends remain unexecuted. These measurements use reused local build trees and
uncontrolled shared-host load; they are descriptive, not a speed threshold.

| Scope | Ordinary | ASan/UBSan |
|---|---:|---:|
| Full lane span | 4.971 s | 10.819 s |
| Configure | 0.115 s | 0.117 s |
| Build | 0.237 s | 0.235 s |
| Install | 0.019 s | 0.019 s |
| CTest stage | 4.108 s | 7.750 s |
| Installed consumer, nested inside CTest | 3.922 s | 4.478 s |

The serial worker span was 24.407 seconds. Final report
augmentation, rename and console emission are outside that interval. Nested
consumer stages are already inside CTest; do not add them again. The two lane
binaries have distinct independently checked digests. No provider is rebuilt by
the disposable report controls.

The ordinary benchmark replays one warmup and three measured23933-tick trials
in128-tick chunks, preserving independent guest/A/V literals and semantic
repeatability. Its median advance throughput was 10,369,584 guest
ticks/second, median call latency 12,000 nanoseconds and nearest-rank
p95 latency 17,000 nanoseconds. Process peak RSS was
6,569,984 bytes and caller output buffers totaled 1,425,184 bytes;
these are separate categories, not additive core storage. Opaque machine storage
was not measured. Sorted bounded latency samples are retained so min/median/p95/max
can be independently checked; throughput summaries are recomputed from trial
values. Lane benchmark evidence must match the actual consumer record. The
instrumented lane provides semantic proof with no numeric performance claim.

## Original character cartridge

From the repository root, configure a test build and generate the original
cartridge and character table twice:

```sh
cmake -S . -B build/character -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/character --config Release --target oddytwo_character_fixture
```

The target reuses the generated diagnostic reset shim at `fixture/shim.bin`.
It compares independent emissions of the 2,048-byte
`character-fixture/character-cartridge.bin` and 512-byte
`character-fixture/character-table.bin`, and records their SHA-256 values
in `character-fixture/reproduction.txt`. The source and generated program
and patterns are original. The source is Apache-2.0. Generated inputs are
used by local and public CI tests and stay outside native and libretro
release archives.

With AppleClang 21.0.0.21000101 and CMake 4.4.3, the independently generated
files had these SHA-256 values:

| File | SHA-256 |
|---|---|
| `character-cartridge.bin` | `53174b00aa065b5a0906b8fb2ae3c7c3c8ed402ac57eea4b1dcce63b3186c96a` |
| `character-table.bin` | `c8cdd5c57f3557587f46d11559aef6aa12a254a3d02dc6516d84b8d6b07459c0` |

The cartridge runs on the synthetic NTSC/8244 profile and unbanked 2 KiB
board with the original shim, cartridge and character-table route IDs.
It programs an asymmetric character and changes its pointer during VBlank.
The detached consumer reads actual frames at guest ticks 5,984 and
11,967. Its literal observations include lit and transparent pixels,
row selection, horizontal bit order, color, position, and the changed
pattern. Independent negative runs swap rows, reverse the first row's
bits, or suppress a collected frame. Each must produce its own exact
failure cause.

The installed test runs on the same relocated library and observed
Darwin source-denial path as the diagnostic. In each executed lane,
`character_fixture` records checked fixture digests and the observed
negative-control causes alongside the relocated library digest. Refer
to the [original emitter](../tools/emit_character_cartridge.c) and
[independent installed consumer](../tests/consumer/main.c) for the program
and checked literals. Register behavior is grounded in [Boris's
technical notes](https://atarihq.com/danb/files/o2doc.pdf) and the
[pinned MAME character model](https://github.com/mamedev/mame/blob/6791b703df25abfee13d3c4973a98a148584d066/src/devices/video/i8244.cpp#L621-L646).

## Hello homebrew cartridge

The canonical qualifier builds the [pinned Hello source](hello-homebrew.md)
once and checks the resulting cartridge in every executed lane. The detached
consumer observes the original replacement firmware boot the cartridge and
draw `HELLO WORLD` from separate authored glyphs. Its paired `printchar` control
reaches the same frame and fails at the expected foreground pixel.

The `hello_fixture` lane record binds the installed test and disabled-service
result to the relocated library and the three exact input images. The report
records the assembler revision and cartridge build time. The outer worker
span includes that time. A regular build and the Linux portable checks use
their existing offline path. The macOS CI job runs the full qualification.

## Joystick Demonstration cartridge

The canonical qualifier uses the same pinned assembler to assemble the
[Joystick Demonstration v1.3 source and original firmware](joystick-homebrew.md)
twice each. Both lanes use the verified bytes. The detached consumer checks
the idle dot and all eight directions, including each authored arrow and the
guest's coordinate values. Fire tests cover doubling, release, and Fire while
moving. Neutral and wrong-port runs keep the idle raster. A separate run
disables `tableend` and requires a specific raster failure after the guest
advances.

The `joystick_fixture` lane record ties the executed child case, its disabled
service result, and the cartridge and firmware digests to the relocated
library. The qualifier also rejects missing or mismatched joystick reports.

## Collision Demonstration cartridge

The canonical qualifier builds the Collision Demonstration v1.3 cartridge,
frame-IRQ firmware, and authored glyph table once from the pinned assembler and
copies exactly those three images into each executed lane. The consumer admits
the named Collision firmware route only with the original character-table
route, then checks four independent movements against authored raster geometry
and guest frame snapshots. The synthetic raster uses two scanlines per glyph
row, two dots per column, and a ten-dot offset from twice the character X
register. The evidence covers the authored glyphs and this synthetic timing.

The `collision_fixture` lane record identifies the NTSC/8244 frame-IRQ profile,
unbanked 2 KiB board, original Collision firmware route, third-party homebrew
cartridge route, and original character-table route. It binds the executed
`installed_consumer_collision` case and its `collision-snapshot` disabled-store
control to the relocated library digest and all three checked asset extents and
hashes. Both lane validation and the parent report projection reject a missing
record, wrong case, changed input digest, wrong control cause, or report that
differs from the detached consumer's executed evidence. The public report keeps
these records path-free.

## Native checkpoint replay

The `api_save` case checks an independent version 1 byte sample, full
queues, pressure, traps and transactional refusals. The relocated consumer
uses original synthetic stock fixtures emitted by
[the stock fixture generator](../tools/emit_stock_fixture.c). It destroys
the source, restores on a fresh machine and compares output and run results
with an uninterrupted peer after malformed and mismatched imports.

The local game check uses the existing pinned play schedule. Run
`tools/run-play.sh --binary build/dev/oddytwo_census --script replay` with
the owner-provisioned tuple. It checkpoints during movement at tick 65,536,
compares output and guest progress through the fire schedule, and reads the
packed-BCD score separately through the testing-only external RAM observer.
Absent media produces a local-only not-run result. Checkpoints and frames
stay in memory. See the [compatibility record](compatibility.md) for scope.

## Owner-media census lane

The stock-route census is a separate evidence lane, not part of the required
CTest inventory. The owner media is staged in ignored `.local/stock/` (BIOS,
8244 charset and the UFO!/Satellite Attack cartridge with `SHA256SUMS`), and
the 600-frame census has run. Two owner-media lanes consume that tuple: the
census runner (`tools/run-census.sh`) and the play runner
(`tools/run-play.sh`). Without owner media, both runners write
`not run — owner media absent` under `.local/` and exit 0. CI stays green on a
clean checkout because neither runner is registered with `add_test` or appears
in `_oddytwo_required_cases`.

`census_selftest` is the required synthetic control. It proves the bounded run,
first-trap and unhandled-register reporting, byte-identical repeat runs, A/V
draining, the work cap and the absence path using original emitted bytes only.

The play lane proves the scripted 60-second session (3,600 frames under an
explicit 25,000,000 work limit), the documented 1/3/10 score values at external
RAM `0x13`, and the no-joystick, wrong-port and no-fire controls. Its evidence
stays under `.local/play/` and is never tracked.

The commercial evidence is local only and is not a qualification claim. Its
reports are cited under the rule in [the census contract](census.md); they do
not retroactively qualify the stock BIOS, rendering or commercial
compatibility.

## Accuracy, host, and rights limits

The fixture is an authored synthetic NTSC/8244 route. Its expected instruction
and cycle behavior uses Intel's [MCS-48 Family User's Manual](https://bitsavers.trailing-edge.com/components/intel/8048/9800270D_MCS-48_Family_Users_Manual_Jul78.pdf); other selected display and input conventions are documented with their sources in the [fixture record](diagnostic-fixture.md). These sources support the named diagnostic model, not original-board equivalence.

This run did not perform differential comparison against another emulator or
physical machine. It does not qualify stock firmware, character ROMs, voice
data, retail software, complete console compatibility, or real-time behavior.
The source-read denial backend observed here is Darwin `sandbox-exec`, which is
deprecated on macOS; no equivalent isolation on another host is claimed. The
authored diagnostic source is Apache-2.0. The generated images are for local
and CI tests and are excluded from release assets. The
qualification command runs headlessly. It provisions no service, uploads
no report, and grants no publication authority.

Report-integrity corrections compare declared inputs with current source bytes,
require the one canonical case set, and bind fixtures to actual manifests and
bytes. Public lane objects are projected through an explicit nested allowlist;
unknown fields and private filesystem locators are rejected. Worker entry requires
a live lock-owning parent, a one-use run handoff and an exclusive worker lock.
Direct workers cannot remove or rewrite parent reports. Controls cover forged
metadata, summaries and ownership as well as interruption and contention.
