# OddyTwo

OddyTwo is an early Magnavox Odyssey² emulator written in portable C17.
Native qualification covers an original synthetic NTSC diagnostic and
character cartridge, plus Sören Gust’s Hello, Joystick Demonstration and
Collision Demonstration cartridges with original replacement firmware. The
Linux x86-64 libretro preview runs Docking Beacon, an original controller
game, in RetroArch. The release includes a separate native development kit.

- [Steam Deck and ES-DE preview setup](docs/steam-deck.md)
- [Download a release](https://github.com/szTheory/oddytwo/releases)
- [Build and test](docs/building.md)
- [Rebuild and qualify the Hello cartridge](docs/hello-homebrew.md)
- [Rebuild and qualify the Joystick Demonstration cartridge](docs/joystick-homebrew.md)
- [Native machine API](docs/native-api.md)
- [Maintainer workflow](docs/maintainer-workflow.md)

OddyTwo code is licensed under [Apache-2.0](LICENSE). The vendored homebrew test
sources carry their upstream licenses.
