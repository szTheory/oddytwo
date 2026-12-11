# Hello v1.2 homebrew fixture

OddyTwo uses Sören Gust's unmodified **Hello demonstration v1.2** as a
separately licensed guest program for the base synthetic NTSC route. The 8048
cartridge starts at `0400h`, transfers through the documented `selectgame`
service to `0408h`, and draws `HELLO WORLD` with `gfxoff`, `printchar`, and
`gfxon`. It requires no BIOS image or original character ROM. The native test
supplies the selected glyphs separately.

## Reproduce the cartridge

Run this from the repository root with CMake, Git, Make, and a native C
compiler available:

```sh
cmake -DHELLO_BUILD_DIR="$PWD/build/hello-homebrew" -P tools/build-hello.cmake
cmake -E sha256sum "$PWD/build/hello-homebrew/hello.rom"
```

The script fetches only Macroassembler AS commit
[`c7155b4fd3d33110f0eb098dede4295a8c008772`](https://github.com/Macroassembler-AS/asl-releases/tree/c7155b4fd3d33110f0eb098dede4295a8c008772),
verifies the detached checkout, builds `asl` and `p2bin` in the requested
output directory, and assembles two byte-identical staged copies of the guest
source. It checks source and include hashes before assembly, then requires each
ROM to be exactly 2,048 bytes with SHA-256
`64e20d93495c76545f841547a6d6daba1bc584d0c53f114a0897469448b60975` before
writing `hello.rom`.

On Apple Silicon macOS the recipe uses the pinned AS tree's
`Makefile.def-samples/Makefile.def-arm-osx`. It also supports macOS x86-64 and
Linux x86-64 using the matching pinned make samples. Other hosts fail closed.
The AS build is bounded, uses at most two make jobs, and does not run `make
install`; it does not install tools or change the normal CMake configure,
build, or consumer requirements. The generated toolchain, message inputs,
staged assemblies, logs, provenance, and ROM stay under `HELLO_BUILD_DIR`.
Repeat runs in the same owned directory are serialized and replace only this
recipe's outputs. A concurrent run fails immediately on the directory lock.

The build leaves `hello.rom`, `hello-provenance.txt`, `hello-complete.txt`,
`hello-build.log`, and the `work/` tree in `HELLO_BUILD_DIR`. The provenance
record includes `assembler_commit`, tool hashes, fixture hashes, host, ROM
extent, and ROM digest. Use a dedicated directory; the script refuses to
overwrite an unowned output directory. Outputs under the repository must be
below the ignored `build/` directory. The generated guest image is for local
and CI checks only and is excluded from release archives.

## Source and license provenance

The archived author files are preserved byte-for-byte:

| Input | Source and terms | SHA-256 |
|---|---|---|
| `hello.a48` | [Author's archived Hello source](https://web.archive.org/web/20121030184559id_/http://soeren.informationstheater.de/g7000/demoprograms/hello.a48), v1.2; GPL-2.0-or-later notice retained in the file | `dc06bbae221febdc81ff446ae0acefa681f54ba5751cab0859176042cdafaa49` |
| `g7000.h` | [Author's archived include](https://web.archive.org/web/20121101012730id_/http://soeren.informationstheater.de/g7000/demoprograms/g7000.h); its permissive copyright and license notice is retained in the file | `4fb1e7c65f833386bd0d580f11f8de5b1de8e25cff5ebdaa68cc4b6fea28176d` |
| `COPYING` | Full GPL version 2 license text accompanying the guest source | `edaef632cbb643e4e7a221717a6c441a4c1a7c918e6e4d56debc3d8739b233f6` |

The fixture-local `.gitattributes` disables line-ending conversion for these
hash-pinned files. It also marks only `hello.a48` as exempt from whitespace
cleanup because the original source contains a trailing tab; the source bytes
and their pinned digest remain unchanged.

This is third-party guest source, not Apache-2.0 emulator code. Keep its
original headers and adjacent `COPYING` when redistributing the source. The AS
assembler source and binaries are fetched and built only in the ignored build
directory; they are not included in OddyTwo packages. Neither package includes
the generated Hello ROM.

The cartridge is a display demonstration. This fixture establishes its named
guest behavior through the synthetic route; it does not establish original
hardware equivalence, stock BIOS behavior, PAL compatibility, or interactive
input support.
