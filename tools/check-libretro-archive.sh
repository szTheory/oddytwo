#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    printf '%s\n' "Usage: $0 <Linux x86-64 libretro archive>" >&2
    exit 2
fi
archive_dir=$(CDPATH='' cd -- "$(dirname -- "$1")" && pwd)
archive=$(basename -- "$1")
case "$archive" in
    oddytwo-*-linux-x86_64-libretro.tar.gz) ;;
    *) printf '%s\n' 'Unexpected archive name.' >&2; exit 2 ;;
esac
case "$archive" in
    *[!A-Za-z0-9._-]*) printf '%s\n' 'Invalid archive name.' >&2; exit 2 ;;
esac
name=${archive%.tar.gz}
root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT

(cd "$archive_dir" && sha256sum "$archive") > "$scratch/archive.sha256"
cmp "$archive_dir/$archive.sha256" "$scratch/archive.sha256"
# A published asset is rescanned here, not only the archive that was packed.
sh "$root/check-protected-media.sh" --archive "$archive_dir/$archive"

python3 -I - "$archive_dir/$archive" "$scratch" "$name" <<'PY'
import pathlib
import shutil
import sys
import tarfile

archive, output, name = sys.argv[1:]
root = pathlib.Path(output)
directories = {name, f"{name}/bin", f"{name}/cores"}
files = {f"{name}/{path}" for path in (
    "LICENSE", "README.md", "THIRD-PARTY-NOTICES", "es_systems.xml",
    "oddytwo-preview.cfg", "bin/generate-docking-beacon",
    "cores/oddytwo_libretro.info", "cores/oddytwo_libretro.so",
)}
with tarfile.open(archive, "r:gz") as package:
    checked_files = []
    for member in package:
        path = member.name
        if path in directories and member.isdir():
            directories.remove(path)
        elif path in files and member.isreg() and 0 < member.size <= 16 * 1024 * 1024:
            files.remove(path)
            checked_files.append(member)
        else:
            raise SystemExit(f"unexpected archive member: {path!r}")
    if directories or files:
        raise SystemExit(f"incomplete archive: {sorted(directories | files)!r}")
    for member in checked_files:
        destination = root / member.name
        destination.parent.mkdir(parents=True, exist_ok=True)
        with package.extractfile(member) as source, destination.open("xb") as target:
            shutil.copyfileobj(source, target)
        destination.chmod(0o755 if destination.name == "generate-docking-beacon" else 0o644)
PY

package="$scratch/$name"
content="$scratch/Docking Beacon content"
mkdir -p "$content"
"$package/bin/generate-docking-beacon" "$content"
(
    cd "$content"
    sha256sum --check --strict <<'SHA'
b16868afafede216a80c5dab002b9d5214797e818990178e0c8a0ebdc3c27ee1  docking-beacon-shim.bin
f83b2c15aa8bcd3732f075faa453c748293d7ed11969d7b7dbb6d0a909757583  docking-beacon.bin
SHA
    mv docking-beacon.bin 'Docking Beacon.od2p'
)

refuse() {
    printf 'check-libretro-archive: %s: %s\n' "$1" "$2" >&2
    exit 1
}

# The first sh fence of the packaged README is what a player pastes. Run it as
# written, from a download directory, with a home whose path has a space.
download="$scratch/download"
home="$scratch/player home"
mkdir "$download" "$home"
cp "$archive_dir/$archive" "$archive_dir/$archive.sha256" "$download/"
awk 'fence && /^```$/ { exit } fence; /^```sh$/ { fence = 1 }' \
    "$package/README.md" > "$scratch/install.sh"
(cd "$download" && HOME="$home" sh "$scratch/install.sh") \
    > "$scratch/install.log" 2>&1 || {
    cat "$scratch/install.log" >&2
    refuse readme-install-failed 'the README install block did not succeed'
}
core_dir="$home/.var/app/org.libretro.RetroArch/config/retroarch/cores"
for member in cores/oddytwo_libretro.so cores/oddytwo_libretro.info oddytwo-preview.cfg; do
    cmp "$package/$member" "$core_dir/${member##*/}" ||
        refuse readme-install-failed "not installed as packaged: $member"
done

# The ES-DE command and the README's direct launch command must resolve to
# installed files. A stub stands in for Flatpak and records the arguments it is
# given.
python3 -I - "$package/es_systems.xml" > "$scratch/esde-command" <<'PY'
import sys
from xml.etree import ElementTree

command = ElementTree.parse(sys.argv[1]).getroot().findtext("system/command", "")
print(command.replace("%ROM%", '"$oddytwo_rom"'))
PY
mkdir "$scratch/stub"
cat > "$scratch/stub/flatpak" <<'STUB'
#!/bin/sh
printf '%s\n' "$@" > "$ODDYTWO_FLATPAK_ARGS"
STUB
chmod 755 "$scratch/stub/flatpak"
argument_after() {
    awk -v flag="$1" 'found { print; exit } $0 == flag { found = 1 }' \
        "$scratch/flatpak.args"
}

# require_launch CAUSE SCRIPT: the command in SCRIPT runs Flatpak, and the
# overlay, core and content it names are installed files.
require_launch() {
    rm -f "$scratch/flatpak.args"
    HOME="$home" PATH="$scratch/stub:$PATH" \
        ODDYTWO_FLATPAK_ARGS="$scratch/flatpak.args" \
        oddytwo_rom="$home/ROMs/oddytwo/Docking Beacon.od2p" \
        sh "$2" || refuse "$1" 'the command did not run'
    [ -f "$scratch/flatpak.args" ] ||
        refuse "$1" 'the command did not run flatpak'
    for named in "$(argument_after --appendconfig)" "$(argument_after -L)" \
        "$(tail -n 1 "$scratch/flatpak.args")"; do
        [ -f "$named" ] || refuse "$1" "no file at '$named'"
    done
}
require_launch esde-command-missing-file "$scratch/esde-command"
# The direct launch command is the README's sh fence that runs Flatpak.
awk '
    /^```sh$/ { fence = 1; block = ""; next }
    fence && /^```$/ {
        if (index(block, "flatpak run org.libretro.RetroArch")) printf "%s", block
        fence = 0
        next
    }
    fence { block = block $0 "\n" }' "$package/README.md" > "$scratch/launch.sh"
require_launch readme-launch-missing-file "$scratch/launch.sh"

printf '%s\n' 'Archive under test:'
cat "$scratch/archive.sha256"
timeout -k 2 55 xvfb-run -a -s '-screen 0 800x600x24 -nolisten tcp' \
    sh "$root/record-libretro-smoke.sh" "$package/cores/oddytwo_libretro.so" \
    "$content/Docking Beacon.od2p" "$scratch/observations" \
    "$package/oddytwo-preview.cfg"
