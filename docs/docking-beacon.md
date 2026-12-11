# Docking Beacon source recipe

Docking Beacon is an original, headless guest for the synthetic NTSC/8244
machine. It uses no BIOS, character ROM, voice data, commercial game bytes, or
third-party artwork. The C17 emitter in [`tools/emit_docking_beacon.c`](../tools/emit_docking_beacon.c)
builds a 1,024-byte reset shim and a 2,048-byte ordinary cartridge from the
guest instructions and sprite patterns in that source. The shim at address
0000h jumps to 0400h, where the unbanked cartridge is mapped.

The selected native identity is profile
`ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244` (1), board
`ODDYTWO_BOARD_UNBANKED_2K` (1), shim route
`ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM` (1), and cartridge route
`ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE` (2). These names identify this modeled test
route; they do not claim a physical console measurement.

## Build, emit, and check

Run these commands from the repository root:

```sh
cmake -S . -B build/phase6 -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/phase6 --config Release --target oddytwo_docking_beacon_tests
cmake -E sha256sum build/phase6/docking-beacon/docking-beacon-shim.bin build/phase6/docking-beacon/docking-beacon.bin
ctest --test-dir build/phase6 -C Release -R '^guest_docking_beacon$' --output-on-failure
```

The image target writes `docking-beacon-shim.bin` and `docking-beacon.bin`
under `build/phase6/docking-beacon`. To reproduce them independently, build
the emitter and pass it a new, empty destination directory:

```sh
cmake --build build/phase6 --config Release --target oddytwo_emit_docking_beacon
phase6_rebuilt_dir=$(mktemp -d build/phase6/rebuilt.XXXXXX)
build/phase6/oddytwo_emit_docking_beacon "$phase6_rebuilt_dir"
cmake -E compare_files build/phase6/docking-beacon/docking-beacon-shim.bin "$phase6_rebuilt_dir/docking-beacon-shim.bin"
cmake -E compare_files build/phase6/docking-beacon/docking-beacon.bin "$phase6_rebuilt_dir/docking-beacon.bin"
```

The direct emitter uses exclusive creation and expects both named files to be
absent from its destination. The CMake image target removes only its two
declared outputs before regeneration.

Observed on 2026-12-11 with AppleClang 21.0.0.21000101, CMake 4.4.3, and the
Unix Makefiles generator:

| Image | Extent | SHA-256 |
| --- | ---: | --- |
| `docking-beacon-shim.bin` | 1,024 bytes | `b16868afafede216a80c5dab002b9d5214797e818990178e0c8a0ebdc3c27ee1` |
| `docking-beacon.bin` | 2,048 bytes | `f83b2c15aa8bcd3732f075faa453c748293d7ed11969d7b7dbb6d0a909757583` |

A fresh emitter run reproduced both files byte for byte. The digests identify
these generated outputs; they do not establish correctness or physical
hardware equivalence.

## Controls and expected result

The public native test in [`tests/docking_beacon.c`](../tests/docking_beacon.c)
creates the route using only [`include/oddytwo/machine.h`](../include/oddytwo/machine.h),
then supplies complete timestamped snapshots on electrical joystick port 0.
Right and left move the ship by two VDC X units per VBlank; down and up move it
by four raster lines. Opposite directions cancel, and movement clamps at the
start and goal bounds. Fire has no effect during flight.

At round start, the ship's VDC position is (24,48) and the beacon's is
(56,112). Their raster origins are x=58,y=48 and x=122,y=112. The ship uses
indexed bright color 0Bh against background index 0; the beacon uses 0Dh. When
their sprite pixels overlap, the guest changes the ship to index 0Fh and the
background to index 6, then enables the finite sound cue. The guest stops
movement while docked. The cue uses the circular AAh/AAh/AAh pattern at volume
15 for two VBlank intervals and silences the sound register afterward.

A held Fire press cannot erase the docked result. Once the cue has ended, a
sampled release arms restart; a later Fire press starts another round on the
same native machine, restoring the ship's initial coordinates and colors and
clearing the prior overlap status. The public test also runs fresh neutral and
wrong-electrical-port controls and checks their video and silent audio output.

## Source and generated-byte policy

The emitter and guest instructions are original project source under the
repository's Apache-2.0 license. The two images are generated only for local
and CI checks. They are excluded from release archives and are not included in
the installed native package. No redistribution permission is inferred for
other media. These results qualify the named synthetic route and selected
behaviors only; they are not claims about stock firmware, retail software, or
physical hardware.
