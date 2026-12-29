# Building and checking OddyTwo

## Requirements

OddyTwo requires CMake 3.21 or newer and a C compiler supporting strict C17.
The installed library has no third-party runtime dependency. The local route
qualification also uses Git for its base revision and sorted source-input
fingerprint. Git is not used by the installed library or consumer at runtime.
The canonical qualification uses Git, Make and the host C compiler to
build the pinned Macroassembler AS snapshot shared by the Hello, Joystick
Demonstration, and Collision Demonstration homebrew tests. That step needs
GitHub access. Plain configure, build, and install stay offline.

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

Pull requests run the ordinary-lane configure, the portable CTest suite and the
relocated native package smoke on Ubuntu as the `PR canonical gate` job, plus
the conventional-commit title check in the `pr-title` job and the Collision
Fire route in the `fire-route` job. `guest_fire_tune` is excluded from the
plain CTest runs and is owned by `fire-route` and the macOS full qualification,
which run the executable directly so an exit-77 skip cannot pass as execution.
The full qualifier's installed-consumer source-read denial test uses Darwin
`sandbox-exec`, so macOS full qualification remains on the weekly, tag and
manual lanes. The aggregate `ci-gate` job is the only required status check on
`main`; it requires the Linux, PR gate, `pr-title` and `fire-route` jobs on
pull requests and the macOS job on tag, schedule and manual runs.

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

The checker independently defines the required case names, compares them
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
and eighteen consumer markers (25 required proof markers) in a full qualification, alongside the required case
inventory and disposable report-mutation, lock, and interruption controls. The
qualification report describes every required control class and its result.

The version checker's `--no-tag` mode asserts that `version.txt` equals
`.release-please-manifest.json` on every Linux job event; its tag mode remains
the release gate.

The protected-media guard runs on every Linux job event:

```sh
tools/check-protected-media.sh --index
tools/check-protected-media.sh --history HEAD
sh tools/check-protected-media-selftest.sh
```

Detection is by content digest, not by path or extension. The guard size-filters
candidates and then compares SHA-256 values against `tools/protected-media.sha256`,
which contains one-way identifiers only, never media bytes. `--index` scans the
tracked blobs, `--history HEAD` scans every object reachable from the named
revision, and `--archive <tar.gz>` scans the regular members of a release
archive. Releases are cut from `main`, so `--history HEAD` covers the full
history a release depends on; a blob that exists only on an unmerged branch is
outside that release's history. Both packaging scripts run `--archive` on the
tar.gz they produce before it is published, so a match aborts packaging. The
self-test plants a synthetic match and proves each mode rejects it, so a guard
that silently passes cannot land.

On every Linux job event, `tools/check-libretro-package-content.sh` checks the
shipped RetroArch overlay, ES-DE entry, core info and README without a build,
and `tools/check-libretro-package-content-selftest.sh` plants at least one
failure for each rejection cause the check reports. Both smoke recorders use
`tools/check-libretro-overlay-log.sh` to require that RetroArch appended the
shipped overlay and reported no failure, and the same selftest plants each of
its causes. On tags and the release pull request,
`tools/check-libretro-archive.sh` runs the packaged README's install and direct
launch blocks and the ES-DE command; no selftest plants failures for it. It
also scans the archive under test for protected digests again, so a published
asset is rechecked. The digest scan matches whole files only, so it does not
find protected bytes embedded inside a larger file.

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
failure. The [Joystick Demonstration check](joystick-homebrew.md) uses
the same installed library to verify eight directional inputs and Fire.
It checks the exact arrow and position for each direction, the larger sprite
while Fire is held, and the normal size after release. The wrong-port run
retains the neutral result. The graphics-table control verifies the expected
failure when the firmware stops arming the table.
The [Collision Demonstration check](collision-homebrew.md) uses the same
relocated library with its matching firmware, cartridge, and authored glyph
table. The installed consumer steers the ball into a horizontal grid line,
the triangle sprite, a vertical grid line, and a regular character. It checks
the guest's frame snapshot and the two hex digits rendered in the next frame.
A same-binary control replaces the firmware's single
snapshot-store instruction with a no-op and requires the named collision-snapshot
failure.

The qualification records the actual compiler, version, CMake, generator,
build type, system, architecture, sanitizer status, and each lane's installed
library digest. The ordinary artifact supplies descriptive host measurements.
The instrumented artifact supplies sanitizer semantics and is validated
against its own digest; the two binaries are not expected to have the same
digest.

## Scope limits

The full source-isolated qualifier was exercised with AppleClang and CMake
on Darwin/arm64. The portable suite and a separate extracted native package
were also checked on Linux/x86-64. The exact CMake 3.21 minimum and alternate
source-denial backends remain unverified. The named routes use synthetic
machine profiles; it does not qualify stock firmware,
retail software, physical hardware, full console compatibility, or real-time
behavior. The original test code is Apache-2.0 and the vendored fixture sources
carry their upstream terms. Generated images are excluded from release assets.
Qualification is local and headless; it does not provision or publish anything.
