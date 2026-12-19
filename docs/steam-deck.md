# OddyTwo Steam Deck preview

Docking Beacon is an original playable guest for OddyTwo's synthetic NTSC
model. The Linux x86-64 preview includes the libretro core, matching metadata,
an ES-DE custom system and an original guest generator. Generating the guest
requires no compiler or stock firmware.

## Download and install

In Steam Deck Desktop Mode, install RetroArch from Flathub using Discover,
then open it once to initialize its user directories.
[Flathub RetroArch setup](https://github.com/flathub/org.libretro.RetroArch#installation)

Download the libretro archive and its `.sha256` companion from the
[latest prerelease](https://github.com/szTheory/oddytwo/releases).
Run this block in Konsole from the download directory. Set `rom_root` to
the ROM directory configured in ES-DE if it differs from `$HOME/ROMs`.

```sh
(
set -eu
archive=$(find . -maxdepth 1 -name 'oddytwo-*-linux-x86_64-libretro.tar.gz' -print -quit)
if [ -z "$archive" ]; then
    echo 'Download the libretro archive into this directory first.' >&2
    exit 1
fi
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
sed "s|@ODDYTWO_CORES@|$core_dir|g" "$preview_dir/oddytwo-preview.cfg" > "$core_dir/oddytwo-preview.cfg"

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

## Launch directly in RetroArch

```sh
core_dir="$HOME/.var/app/org.libretro.RetroArch/config/retroarch/cores"
rom_root="$HOME/ROMs"
flatpak run org.libretro.RetroArch --appendconfig "$core_dir/oddytwo-preview.cfg" \
    -L "$core_dir/oddytwo_libretro.so" "$rom_root/oddytwo/Docking Beacon.od2p"
```

The launch overlay points RetroArch to the installed preview metadata and
disables saving configuration on exit for this session.

Steer with the D-pad. The ship changes color and a brief tone plays when
it docks. After the cue, release RetroPad B, then press it again to start
another round. RetroPad B is the bottom face button. RetroArch's **Restart**
action starts a fresh session.

## Launch from ES-DE

The extracted archive has `es_systems.xml` next to this guide. Place it in
`$HOME/ES-DE/custom_systems/`. If that directory already contains an
`es_systems.xml`, add this archive's `<system>` entry to the existing
`<systemList>` so the other systems stay available. Restart ES-DE and
select Docking Beacon from **Magnavox Odyssey² (OddyTwo Preview)**.

The entry uses `%ROMPATH%/oddytwo` and the same Flatpak app, module and
preview overlay as direct launch. Keep `%ROM%` as written. ES-DE escapes
the path so the content name and directory can contain spaces.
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

## Verification

The release workflow runs the core extracted from the archive in pinned
Debian x86-64 RetroArch. It checks steering, docking, the sound cue, restart,
and refusal of modified content. ES-DE 3.5.0 on Linux passed a launch-argument
probe with spaces in the directory and filename.

On a physical Steam Deck, the v0.7.0-alpha.1 Linux x86-64 archive installed
and ran over Flatpak RetroArch 1.22.2 at 360×243 and 59.83 Hz. The staged and
installed cores loaded and unloaded cleanly, and the packaged generator
produced the same bytes as the existing ES-DE fixture. Physical steering and
the docking cue remain unobserved.
