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

The core identifies the cartridge by exact length and content digest. The
frontend supplies the content buffer. The original Docking Beacon cartridge
takes the preview route; any other exact 2,048-byte `.bin`/`.rom` cartridge
takes the stock route described below. The [source recipe](docking-beacon.md)
records the expected checksum and the local and CI use of both generated
images.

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

## Stock owner media

Stock owner media is discovered through
`RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY`. The frontend supplies that directory,
and the core reads `o2rom.bin` (1,024 bytes) and `charset_i8244.bin` (512
bytes) from it by fixed name. Embedded SHA-256 constants authenticate both
files; a missing, wrong-size or wrong-digest file is refused by name and no
machine is published.

Route selection is by content digest, never by file extension. The original
Docking Beacon bytes keep the preview route. Any other exact 2,048-byte
`.bin`/`.rom` cartridge takes the stock route. The advertised extensions are
`od2p|bin|rom`, but they are only a frontend content filter and are never
trusted for routing.

The stock route maps the Odyssey² 46-contact keyboard matrix and both joystick
ports through the core. Digits, letters and symbols map by their printed label;
Clear, Enter, Yes and No use `RETROK_CLEAR`, `RETROK_RETURN`, `RETROK_Y` and
`RETROK_N`. Keyboard text entry and joystick player mapping stay separate: the
keyboard does not drive joystick port 0. Both ports default connected, and
`retro_set_controller_port_device` changes only the named port below 2.

On the stock route, pad Start on port 0 presses the console's SPACE key, so a
player can pass SELECT GAME with only the controller. RetroArch also reports the
Enter key as pad Start, so the core ignores Start while Enter (`RETURN`) is
held. The Docking Beacon route does not read Start.

An unsupported opcode or a work-limit stop logs a named cause and requests
`RETRO_ENVIRONMENT_SHUTDOWN`. Output pressure drains and resumes rather than
stopping the session.

The Docker/RetroArch smoke is local-only. It boots the stock tuple in
RetroArch 1.14.0 under xvfb in the pinned Debian image with the shipped overlay
appended, presses pad Start at SELECT GAME to enter the cart, starts a round
with Fire, moves the ship with the mapped Left key and records a 60-second run.
A further run presses Start, uses the RetroArch reset hotkey (the same
`retro_reset`) and presses Start again. It requires the game, SELECT GAME and
the game again, in that order. Its output stays under the ignored
`.local/verification/libretro-stock/` directory and its evidence JSON carries
`ci_claim: false`; it is never a CTest case and never CI evidence. The single
public [compatibility matrix](compatibility.md) records this route as
local-only and non-CI. The smoke
asserts a sustained cart transition, a tracked ship movement (the ship is
followed at full resolution because the coarse block grid cannot see a sprite
that moves a few pixels) and a frame-region change (a whole-frame signature
difference, ship and UFO motion included) rather than an isolated score read.
The exact external RAM 0x13 packed-BCD score delta is not exposed through the
libretro ABI, so it stays with the native play lane (`tools/run-play.sh`). The
smoke presses Start only after the recording has opened and SELECT GAME has had
time to show, because a press made before RetroArch runs its first frames can be
lost. Which key reaches which guest contact remains the deterministic
`libretro_stock` test's job.

## Upstream source

The ABI header and SHA-256 transform use the file-specific MIT terms included
in their sources. The SHA-256 adaptation retains the upstream attribution
and accepts only the fixed preview extent. See the
[libretro ABI header](https://github.com/libretro/RetroArch/blob/v1.14.0/libretro-common/include/libretro.h)
and [libretro-common hash source](https://github.com/libretro/RetroArch/blob/v1.14.0/libretro-common/hash/lrc_hash.c).
