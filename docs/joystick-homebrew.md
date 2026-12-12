# Joystick homebrew fixture

Sören Gust’s Joystick Demonstration v1.3 is the first interactive homebrew
guest qualified by OddyTwo. The vendored source preserves the original bytes and
GPL notice. [Vendored fixture](../tests/fixtures/joystick/joystick.a48) · [Author’s archived source](https://web.archive.org/web/20121030184604id_/http://soeren.informationstheater.de/g7000/demoprograms/joystick.a48)

The source SHA-256 is
`a216b62d20472dd8910ee3a26d96ca98197d3e4945f49499e9f2f445b5ab0610`. The
full GPL-2.0 text is in [`tests/fixtures/hello/COPYING`](../tests/fixtures/hello/COPYING).
The included `g7000.h` is shared with the Hello fixture and retains its own
permissive notice.

The demo calls the G7000 BIOS startup, graphics, frame wait, joystick, direction
decode, external-RAM and table-copy services. Gust documents the entry points
and the sprite update table format. [G7000 reference guide](https://www.videopac.nl/g7kbios.pdf#page=12)

OddyTwo's 8048 firmware enables the display, samples the cartridge-selected
port, returns signed X/Y steps and Fire, decodes the eight authored arrow
directions, waits for a modeled frame interrupt, and copies the guest's bounded
descending update table into VDC registers. Opposing contacts cancel only
their axis. The guest changes its sprite from a dot to a directional arrow and
doubles its size while Fire is held. [Original firmware source](../tools/firmware/joystick.a48)

The test build reuses the pinned Macroassembler AS tools from the Hello
fixture. Run these commands from the repository root to reproduce both images.

```sh
cmake -DHELLO_BUILD_DIR=build/hello-source-build -P tools/build-hello.cmake
cmake -DHELLO_BUILD_DIR=build/hello-source-build \
  -DJOYSTICK_BUILD_DIR=build/joystick-source-build -P tools/build-joystick.cmake
```

With a completed canonical qualification, the second command can reuse the
tools in `build/qualification/hello-source-build`.

The recipe verifies the Hello assembler revision and executable hashes, the
archived guest and shared include digests, and the GPL text digest. It builds
the guest and firmware in two isolated source directories, checks their
extents, and compares the resulting images. The guest image is 2,048 bytes with
SHA-256 `9d49fa35b9caedc89c875e975351a88333b82b940f4fc8cd0d2f28237037c044`.
The replacement firmware is 1,024 bytes with SHA-256
`6e2634617fd2d8f22c015e938f1a747ede0bab6441e832319b6d7d778985f47d`.
Build outputs and assembler tools stay in the selected ignored build directory.
Generated images are for local and CI checks and are excluded from release
archives.

The installed-consumer negative control disables `tableend`, the service that
arms a guest table for the next frame. In the generated firmware, its entry is
at offset `0x0132` and contains bytes `44 e0`. Replacing the first byte with
`83` makes that entry return without arming the table. The control then checks
that the expected sprite update does not appear.
