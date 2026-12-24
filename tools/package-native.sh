#!/bin/sh
set -eu

[ "$#" -eq 3 ] || { printf '%s\n' "Usage: $0 <build directory> <output directory> <version>" >&2; exit 2; }
build=$1
out=$2
version=$3
case "$version" in
    ''|*[!A-Za-z0-9.-]*) printf '%s\n' 'Invalid package version.' >&2; exit 2 ;;
esac
[ "$(uname -s):$(uname -m)" = Linux:x86_64 ] ||
    { printf '%s\n' 'This package targets Linux x86-64.' >&2; exit 1; }

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
name=oddytwo-$version-linux-x86_64-native
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
mkdir -p "$out"
build=$(CDPATH='' cd -- "$build" && pwd)

cmake --install "$build" --config Release --prefix "$stage/$name"
cp "$root/LICENSE" "$stage/$name/LICENSE"
# Fail closed if the install prefix carries generated test inputs or emitters,
# so the released native archive is guarded by the same check the canonical
# qualification applies.
cmake -DCHECK_STAGE_GUARD_DIR="$stage/$name" -P "$root/tools/check.cmake"
tar -C "$stage" -czf "$stage/$name.tar.gz" "$name"
# Refuse a release archive that carries a known protected-media digest before
# relocation, consumer build or publication.
"$root/tools/check-protected-media.sh" --archive "$stage/$name.tar.gz"
mkdir "$stage/relocated"
tar -C "$stage/relocated" -xzf "$stage/$name.tar.gz"
cmake -S "$root/tests/consumer" -B "$stage/consumer" \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
    "-DODDYTWO_INSTALL_PREFIX=$stage/relocated/$name" \
    -DODDYTWO_CONSUMER_BENCHMARK=semantic \
    "-DODDYTWO_STOCK_FIXTURE_DIR=$build/stock-fixture" \
    "-DODDYTWO_SHIM_PATH=$build/fixture/shim.bin" \
    "-DODDYTWO_CARTRIDGE_PATH=$build/fixture/cartridge.bin"
cmake --build "$stage/consumer" --config Release --parallel
ctest --test-dir "$stage/consumer" -C Release --output-on-failure --no-tests=error
mv -- "$stage/$name.tar.gz" "$out/$name.tar.gz"
(cd "$out" && sha256sum "$name.tar.gz" > SHA256SUMS)
