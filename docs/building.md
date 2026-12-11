# Building and checking OddyTwo

## Requirements

OddyTwo requires CMake 3.21 or newer and a C compiler supporting strict C17.
The installed library has no third-party runtime dependency. The local route
qualification also uses Git for its base revision and sorted source-input
fingerprint. Git is not used by the installed library or consumer at runtime.
The canonical qualification also uses Git, Make and the host C compiler to
build the pinned Macroassembler AS snapshot for the Hello homebrew test. That
step needs GitHub access. Plain configure, build, and install stay offline.

## Configure, build, and qualify

```sh
cmake -S . -B build/dev -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/dev --config Release
cmake -P tools/qualify.cmake
```

The qualification command is the canonical local check and the configured
workflow test command. It runs the ordinary lane and, by default, requests an
ASan/UBSan semantic lane. Use `-DSANITIZERS=OFF` to request ordinary-only
qualification. The sanitizer lane is counted as passed only when the compiler
probe succeeds and the instrumented semantics execute; an unavailable probe is
reported explicitly and is not an instrumented pass.

The qualifier locks its selected output root, uses separate ordinary and
sanitized build trees, and serializes both lanes. Do not run concurrent checks
against the same output root. The current report and per-lane evidence are
local build outputs under `build/qualification`; they are not source-controlled.
For the complete command options, report fields, observed timings, and limits,
see [local route qualification](qualification.md).

`tools/check.cmake` remains the checker for one configuration. It can be run
directly for a focused lane, but it does not replace the serialized two-lane
qualifier or publish its aggregate report.

## What the checker proves

The checker independently authors the required 50 case names, compares them
with the case registries and CTest discovery, and parses JUnit results to prove
each required case executed once. Discovery alone is not treated as execution
evidence. It rejects missing, duplicate, disabled, skipped, failed, or
otherwise unexecuted records. CTest's JUnit output is documented in the
[CMake 3.21 CTest manual](https://cmake.org/cmake/help/v3.21/manual/ctest.1.html);
the checker does not rely on the newer `--no-tests=error` option.

Each lane retains eight existing behavior controls and adds real subprocess
timeout, guest-budget, unsupported-opcode, and missing/empty/skipped execution
evidence checks. The installed consumer independently exercises the relocated
package under the observed Darwin source-read denial policy, then checks
missing config/header/library, no-op success, wrong proof marker, and an
unenforced denial policy. Together the report records seven package outcomes
and nine consumer markers in a full qualification, alongside the required case
inventory and disposable report-mutation, lock, and interruption controls. The
qualification report describes every required control class and its result.

The source denial observed here uses Darwin `sandbox-exec`, which is deprecated
on macOS. A host without this backend cannot claim the same installed-consumer
source-isolation result. The normal build and install remain available without
that host-specific proof.

## Source and fixture evidence

The fixture manifest records a base Git revision separately from the sorted
working-tree input digest, plus actual toolchain metadata, route and image
extents/digests, emitter/listing identity, and separate source/generated-byte
rights. A local input hash establishes which files were checked; it does not
establish fixture correctness, hardware equivalence, rights, or a hermetic
build. See the [diagnostic fixture record](diagnostic-fixture.md) for its
independent listing and boundaries.

The [Docking Beacon recipe](docking-beacon.md) documents a separate original
playable guest on the same native profile. The qualification runs its scripted
steering, docking, audio and restart check through the public API.
It also runs the [original character cartridge](qualification.md#original-character-cartridge)
through the relocated installed package.
The [Hello homebrew check](hello-homebrew.md) uses the same relocated library
to boot a third-party cartridge with original replacement firmware and authored
glyphs. Its paired control disables `printchar` and verifies the expected pixel
failure.

The qualification records the actual compiler, version, CMake, generator,
build type, system, architecture, sanitizer status, and each lane's installed
library digest. The ordinary artifact supplies descriptive host measurements.
The instrumented artifact supplies sanitizer semantics and is validated
against its own digest; the two binaries are not expected to have the same
digest.

## Scope limits

The current results were produced with AppleClang 21.0.0.21000101 and CMake
4.4.3 on Darwin 25.6.0/arm64. The declared CMake 3.21 minimum, GCC, other
platforms, and alternate source-denial backends were not tested. The route is a
project-authored synthetic diagnostic; it does not qualify stock firmware,
retail software, physical hardware, full console compatibility, or real-time
behavior. The test source is Apache-2.0. Generated images are excluded from release assets.
Qualification is local and headless; it does not provision or publish anything.
