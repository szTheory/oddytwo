#!/bin/sh
set -eu

if [ "$#" -ne 3 ]; then
    printf '%s\n' "Usage: $0 <build directory> <output directory> <version>" >&2
    exit 2
fi
build=$1
out=$2
version=$3
case "$version" in
    ''|*[!A-Za-z0-9.-]*) printf '%s\n' 'Invalid package version.' >&2; exit 2 ;;
esac
if [ "$(uname -s):$(uname -m)" != Linux:x86_64 ]; then
    printf '%s\n' 'This package targets Linux x86-64.' >&2
    exit 1
fi

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
name=oddytwo-$version-linux-x86_64-libretro
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
package="$stage/$name"
mkdir -p "$package/bin" "$package/cores" "$out"

install -m 0755 "$build/oddytwo_emit_docking_beacon" "$package/bin/generate-docking-beacon"
install -m 0644 "$build/oddytwo_libretro.so" "$package/cores/oddytwo_libretro.so"
install -m 0644 "$root/src/libretro/oddytwo_libretro.info" "$package/cores/"
install -m 0644 "$root/packaging/libretro/es_systems.xml" "$package/"
install -m 0644 "$root/packaging/libretro/oddytwo-preview.cfg" "$package/"
install -m 0644 "$root/packaging/libretro/THIRD-PARTY-NOTICES" "$package/"
install -m 0644 "$root/LICENSE" "$package/"
install -m 0644 "$root/docs/steam-deck.md" "$package/README.md"

"$root/tools/check-libretro-stage.sh" "$package"
cmp "$package/cores/oddytwo_libretro.so" "$build/oddytwo_libretro.so"
cmp "$package/cores/oddytwo_libretro.info" "$root/src/libretro/oddytwo_libretro.info"
cmp "$package/README.md" "$root/docs/steam-deck.md"
cmp "$package/es_systems.xml" "$root/packaging/libretro/es_systems.xml"
cmp "$package/oddytwo-preview.cfg" "$root/packaging/libretro/oddytwo-preview.cfg"
cmp "$package/THIRD-PARTY-NOTICES" "$root/packaging/libretro/THIRD-PARTY-NOTICES"
cmp "$package/LICENSE" "$root/LICENSE"
"$root/tools/check-bundled-readme.sh" "$package/README.md"

tar -C "$stage" -czf "$stage/$name.tar.gz" "$name"
# Refuse a release archive that carries a known protected-media digest before
# it is moved into the output directory.
"$root/tools/check-protected-media.sh" --archive "$stage/$name.tar.gz"
(cd "$stage" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
mv -- "$stage/$name.tar.gz" "$stage/$name.tar.gz.sha256" "$out/"
