# OddyTwo Steam Deck preview

Docking Beacon is an original playable guest for OddyTwo's synthetic NTSC
model. The Linux x86-64 preview includes the libretro core, matching metadata,
an ES-DE custom system and an original guest generator. Generating the guest
requires no compiler or stock firmware.

The same core runs the stock NTSC game UFO!/Satellite Attack from a BIOS, a
character set and a cartridge that you supply. The archive contains none of
the three. UFO!/Satellite Attack is the only retail title that has been
qualified, and other cartridges are not claimed.

## Download and install

In Steam Deck Desktop Mode, install RetroArch from Flathub using Discover,
then open it once to initialize its user directories.
[Flathub RetroArch setup](https://github.com/flathub/org.libretro.RetroArch#installation)

Download the libretro archive and its `.sha256` companion from the
[latest prerelease](https://github.com/szTheory/oddytwo/releases).
Run this block in Konsole from the download directory. Remove older OddyTwo
libretro archives from it first. Set `rom_root` to the ROM directory
configured in ES-DE if it differs from `$HOME/ROMs`.

```sh
(
set -eu
set -- ./oddytwo-*-linux-x86_64-libretro.tar.gz
if [ "$#" -ne 1 ] || [ ! -f "$1" ]; then
    echo 'Keep exactly one OddyTwo libretro archive in this directory.' >&2
    exit 1
fi
archive=$1
sha256sum -c "$archive.sha256"

install_root="$HOME/.local/share/oddytwo-preview"
core_dir="$HOME/.var/app/org.libretro.RetroArch/config/retroarch/cores"
rom_root="$HOME/ROMs"
rom_dir="$rom_root/oddytwo"
mkdir -p "$install_root" "$core_dir" "$rom_dir"
tar -xzf "$archive" -C "$install_root"
preview_dir="$install_root/$(basename "$archive" .tar.gz)"

install -m 0644 "$preview_dir/cores/oddytwo_libretro.so" "$core_dir/"
install -m 0644 "$preview_dir/cores/oddytwo_libretro.info" "$core_dir/"
install -m 0644 "$preview_dir/oddytwo-preview.cfg" "$core_dir/"

generated=$(mktemp -d)
trap 'rm -rf -- "$generated"' EXIT
"$preview_dir/bin/generate-docking-beacon" "$generated"
(
    cd "$generated"
    sha256sum -c - <<'SHA'
b16868afafede216a80c5dab002b9d5214797e818990178e0c8a0ebdc3c27ee1  docking-beacon-shim.bin
f83b2c15aa8bcd3732f075faa453c748293d7ed11969d7b7dbb6d0a909757583  docking-beacon.bin
SHA
)
install -m 0644 "$generated/docking-beacon.bin" "$rom_dir/Docking Beacon.od2p"
)
```

The installed `.od2p` file has the original cartridge bytes. The core
constructs the matching shim at load. The generated media policy and source
provenance are documented in the
[Docking Beacon recipe](https://github.com/szTheory/oddytwo/blob/main/docs/docking-beacon.md).

## Your files for the stock game

Docking Beacon needs none of these. For the stock game you supply all three.

Put `o2rom.bin` (the NTSC BIOS, 1,024 bytes) and `charset_i8244.bin` (the 8244
character set, 512 bytes) in the root of RetroArch's System directory, under
exactly those names. For the Flathub build the default is
`$HOME/.var/app/org.libretro.RetroArch/config/retroarch/system`. The directory
can be changed, so confirm it in RetroArch under **Settings**, **Directory**.

An `o2rom.bin` may already be there from another setup, and it may be another
BIOS revision. Check its checksum, and keep a copy before you replace it.

Check both files with this block. Change `system_dir` if RetroArch shows a
different directory.

```sh
(
system_dir="$HOME/.var/app/org.libretro.RetroArch/config/retroarch/system"
cd "$system_dir" && sha256sum -c - <<'SHA'
cb0c5d9ed64f7c1d8870333451832638885b9aa3d7013f0c05fd2a20a5e5bfef  o2rom.bin
3952929c03d3138fe5eaa7d1767a587aeccc5bafa4b1e2633b0877c439167a25  charset_i8244.bin
SHA
)
```

Put the cartridge in `$HOME/ROMs/oddytwo`, or the `oddytwo` folder under your
ROM directory. Unzip it first, because zip files are refused. Its name must end
in `.bin` or `.rom`. The UFO!/Satellite Attack cartridge is 2,048 bytes, and
`sha256sum` on your file should print this digest:

```text
cb5a1ab5d81b337dc267ab63ded433d5963a4285c4e90c114658aa79e82bd056
```

## Launch directly in RetroArch

```sh
core_dir="$HOME/.var/app/org.libretro.RetroArch/config/retroarch/cores"
rom_root="$HOME/ROMs"
flatpak run org.libretro.RetroArch --appendconfig "$core_dir/oddytwo-preview.cfg" \
    -L "$core_dir/oddytwo_libretro.so" "$rom_root/oddytwo/Docking Beacon.od2p"
```

For the stock game, replace the last argument with your cartridge file, for
example `"$rom_root/oddytwo/cartridge.bin"`.

The launch overlay `oddytwo-preview.cfg` is configured to do three things for
this session: open RetroArch's menu with L3+R3, exit RetroArch on **Close
Content** when the game was launched by command, and leave the configuration
unsaved on exit. RetroArch 1.14.0 does not exit on **Close Content** from its
menu; Controls below says how to quit.

Loading the core and game from RetroArch's own menu does not apply the overlay.
Before you play that way with only a controller, set **Settings**, **Input**,
**Hotkeys**, **Menu Toggle (Controller Combo)** to L3+R3. Otherwise the controller
may have no way to open the menu.

For controller-only play, start the game from Gaming Mode, for example through
ES-DE or a non-Steam shortcut. That is the expected setup and has not been
observed.

Flatpak RetroArch reads core information from its own read-only folder. It does
not read OddyTwo's `.info` file, so it may show the core by its file name.

## Launch from ES-DE

The extracted archive has `es_systems.xml` next to this guide. Place it in
`$HOME/ES-DE/custom_systems/`. If that directory already contains an
`es_systems.xml`, add this archive's `<system>` entry to the existing
`<systemList>` so the other systems stay available. If you added an earlier
OddyTwo entry there, replace it, because it listed only `.od2p`. Restart ES-DE
and select Docking Beacon or your cartridge from
**Magnavox Odyssey² (OddyTwo Preview)**.

The entry uses `%ROMPATH%/oddytwo`, lists `.od2p`, `.bin` and `.rom` files, and
uses the same Flatpak app, core and overlay as direct launch. Keep `%ROM%` as
written. ES-DE escapes the path so the content name and directory can contain
spaces.
[ES-DE custom system setup](https://docs.es-de.org/install/)

The Flathub manifest includes host filesystem access. If you tightened
RetroArch's permissions and it cannot open the game, grant read-only access
to the selected `oddytwo` directory for this app. For the default ROM root,
use the following command.
[Flathub manifest](https://github.com/flathub/org.libretro.RetroArch/blob/master/org.libretro.RetroArch.json)
[Flatpak filesystem permissions](https://docs.flatpak.org/en/latest/sandbox-permissions.html)

```sh
flatpak override --user --filesystem="$HOME/ROMs/oddytwo:ro" org.libretro.RetroArch
```

## Controls

The shipped files configure these controls, and this is how they are expected
to work on a Steam Deck. They are not yet observed on a Steam Deck.

| Control | What it does |
| --- | --- |
| D-pad | Moves. |
| A, the bottom face button (RetroPad B) | Fires. |
| Start, the Menu button with three lines | Stock game only: presses the console's SPACE key, which starts the game at SELECT GAME. |
| L3+R3, both stick clicks together | Opens RetroArch's Quick Menu. |

In the Quick Menu:

- **Restart** starts a fresh session. The stock game returns to SELECT GAME.
- **Close Content** closes the game. The overlay asks RetroArch to exit too
  when the game was launched by command or from ES-DE. RetroArch 1.14.0 stays
  open all the same. Newer versions, such as 1.22.2 from Flathub, are expected
  to exit, but that has not been observed.
- If RetroArch stays open, go to **Main Menu**, then **Quit** (called **Quit
  RetroArch** in some versions).

On a default setup, A (the bottom face button) confirms in RetroArch's menu.

In Docking Beacon, steer with the D-pad. The ship changes color and a brief
tone plays when it docks. After the cue, release RetroPad B, then press it
again to start another round.

With a keyboard on the stock game, digits and letters press the console keys
with the same labels. Enter is the console's Enter key and is not treated as
Start while it is held.

Several of those keys are also RetroArch hotkeys. H resets the game, so the
round in progress is lost. P pauses, K advances one frame, F toggles full
screen and Space toggles fast forward. Holding L fast forwards and holding E
slows the game. Turn on Game Focus (Scroll Lock) before you type on a
keyboard.

## Missing or wrong files

If the BIOS or character set is missing or wrong, or the cartridge file is not
2,048 bytes, the stock game does not open. Run the direct launch command again
in Konsole with `--verbose` added after `org.libretro.RetroArch`, and look for
the line that contains `OddyTwo:`.

The core does not check which cartridge a 2,048-byte file holds. Another file
starts anyway and may show a wrong screen or stop, so compare its `sha256sum`
with the digest above.

| Log line | What it means |
| --- | --- |
| `OddyTwo: expected a 1024-byte owner BIOS at o2rom.bin` | `o2rom.bin` is not in the System directory, cannot be read or is not 1,024 bytes. |
| `OddyTwo: owner BIOS does not match the admitted NTSC revision` | `o2rom.bin` has the right size and another checksum. |
| `OddyTwo: expected a 512-byte owner charset at charset_i8244.bin` | `charset_i8244.bin` is not in the System directory, cannot be read or is not 512 bytes. |
| `OddyTwo: owner charset does not match the admitted 8244 table` | `charset_i8244.bin` has the right size and another checksum. |
| `OddyTwo: expected a 2048-byte cartridge` | The cartridge file is not 2,048 bytes, for example because it is still zipped. |

## Verification

The release workflow runs the core extracted from the archive in pinned
Debian x86-64 RetroArch. It checks steering, docking, the sound cue, restart,
and refusal of modified content. ES-DE 3.5.0 on Linux passed a launch-argument
probe with spaces in the directory and filename.

On a physical Steam Deck, the 2026-12-18 Linux x86-64 archive installed
and ran over Flatpak RetroArch 1.22.2 at 360×243 and 59.83 Hz. The staged and
installed cores loaded and unloaded cleanly, and the packaged generator
produced the same bytes as the existing ES-DE fixture. Physical steering and
the docking cue remain unobserved. That archive predates the stock game and
the current overlay.

## Not yet observed on a Steam Deck

The stock game has not been tried on a Steam Deck. These remain to be observed
there:

- L3 (left stick click) delivery to RetroArch.
- R3 (right stick click) delivery to RetroArch.
- Start delivery to the core.
- Opening the menu with L3+R3, and Restart and Close Content from it.
- Running the core without its `.info` file on Flatpak RetroArch.
- An ES-DE launch of this entry.
