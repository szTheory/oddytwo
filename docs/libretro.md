# OddyTwo libretro preview

The Linux x86-64 preview runs [Docking Beacon](docking-beacon.md) in
RetroArch. The game uses an original reset shim and cartridge built from
project source.

## Build and launch

On Linux x86-64, configure with a C17 compiler and CMake 3.21 or later.
Run these commands from the repository root:

```sh
cmake -S . -B build/libretro -DODDYTWO_LIBRETRO=ON -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/libretro --config Release --target oddytwo_libretro_test
ctest --test-dir build/libretro -C Release -R '^libretro_preview$' --output-on-failure
cp build/libretro/docking-beacon/docking-beacon.bin 'build/libretro/Docking Beacon.od2p'
retroarch -L build/libretro/oddytwo_libretro.so 'build/libretro/Docking Beacon.od2p'
```

The preview test target builds the core and generates the cartridge. The
`.od2p` file contains the original 2 KiB cartridge with its bytes unchanged.
The core builds the corresponding reset shim internally. Use
`src/libretro/oddytwo_libretro.info` as the matching metadata file when
installing the core into RetroArch.

Use the D-pad to steer toward the beacon. A white ship, cyan background and
brief tone signal docking. After the cue, release RetroPad B and press it
again to start another round. B is the bottom face button on a standard
RetroPad layout. RetroArch's **Restart** action starts a fresh machine
session. Unloading and loading the cartridge also starts a fresh session.

## Frontend contract

The preview identifies the cartridge by exact length and matching SHA-256.
The frontend supplies the content buffer. Only the original Docking Beacon
cartridge is supported. The [source recipe](docking-beacon.md) records the
expected checksum and the local and CI use of both generated images.

Each run polls port 0 once and advances the native machine to the next frame
boundary. The core presents 360×243 XRGB8888 with a 4:3 aspect ratio.
Audio is stereo, with each native mono sample repeated 12 times. RetroArch
receives the nominal 59.826 Hz video and 47,202.79 Hz audio rates derived
from the synthetic guest clock.

Pixel-format negotiation occurs during load. The frontend supplies video,
input poll, input state and at least one audio callback before its first run.
The core prefers batched audio when the frontend supplies it. The single
sample callback provides a fallback. The preview has no save-state or cheat
support.

The `libretro_preview` test loads the shared module through the libretro
ABI. It checks callback timing, visible movement, docking, the audio cue and
cold restart behavior. The native [qualification command](building.md)
remains available independently.

## Upstream source

The ABI header and SHA-256 transform use the file-specific MIT terms included
in their sources. The SHA-256 adaptation retains the upstream attribution
and accepts only the fixed preview extent. See the
[libretro ABI header](https://github.com/libretro/RetroArch/blob/v1.14.0/libretro-common/include/libretro.h)
and [libretro-common hash source](https://github.com/libretro/RetroArch/blob/v1.14.0/libretro-common/hash/lrc_hash.c).
