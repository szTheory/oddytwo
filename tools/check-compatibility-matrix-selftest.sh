#!/bin/sh
# Planted-failure self-test for check-compatibility-matrix.sh, driven as
# tools/check-compatibility-matrix-selftest.sh in Linux CI.
#
# The matrix lint is only worth having if it fails when it should, so this
# harness writes one valid matrix into a fresh mktemp workspace, then derives
# one mutant per rejection class from it and asserts the lint's exit status and
# named cause. Every mutant replaces text so the row count and the other fields
# stay intact, which keeps each failure attributable to the planted change.
# Nothing outside the workspace is touched, and the workspace is removed on
# exit.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
check="$root/check-compatibility-matrix.sh"
tmp_root=$(mktemp -d "${TMPDIR:-/tmp}/oddytwo-compatibility-matrix.XXXXXX")
trap 'rm -rf -- "$tmp_root"' EXIT

fail=0
scenarios=''

# expect <pass|fail> <label> <expected message fragment or empty> <path>
expect() {
    want=$1
    label=$2
    fragment=$3
    path=$4
    scenarios="$scenarios $label"
    if output=$(sh "$check" "$path" 2>&1); then got=pass; else got=fail; fi
    if [ "$got" != "$want" ]; then
        printf 'FAIL %s: wanted %s, got %s\n%s\n' "$label" "$want" "$got" "$output" >&2
        fail=1
        return 0
    fi
    if [ -n "$fragment" ]; then
        case "$output" in
            *"$fragment"*) ;;
            *)
                printf 'FAIL %s: missing "%s" in:\n%s\n' "$label" "$fragment" "$output" >&2
                fail=1
                ;;
        esac
    fi
}

# One complete valid matrix: a single table (header, separator, one data row),
# the three exact digests, the title, both routes, the local-only/non-CI marker
# and all five non-claim phrases.
cat > "$tmp_root/valid.md" <<'FIXTURE'
# Compatibility fixture

| Title | Cartridge SHA-256 | Routes | Evidence | Scope |
|---|---|---|---|---|
| UFO!/Satellite Attack | `cb5a1ab5d81b337dc267ab63ded433d5963a4285c4e90c114658aa79e82bd056` | native API and libretro | [owner media contract](stock-media.md) | native locally qualified; libretro local-only, non-CI |

Required owner media: `o2rom.bin` SHA-256 `cb0c5d9ed64f7c1d8870333451832638885b9aa3d7013f0c05fd2a20a5e5bfef`, `charset_i8244.bin` SHA-256 `3952929c03d3138fe5eaa7d1767a587aeccc5bafa4b1e2633b0877c439167a25`, `o2_30.bin`.

Native save format supports version 1 checkpoints for the stock NTSC 2 KiB route.
Not claimed: no broad compatibility claim, no audio claim, No libretro save-state support, no PAL claim, no banking claim.
FIXTURE

expect pass valid '' "$tmp_root/valid.md"

# A second data row breaks the one-row contract.
{ cat "$tmp_root/valid.md"; printf '%s\n' '| Extra | `deadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeef` | native | none | local-only |'; } \
    > "$tmp_root/two-rows.md"
expect fail two-rows 'exactly one data row' "$tmp_root/two-rows.md"

# Each exact digest replaced by a different 64-hex value must be named.
sed 's/cb5a1ab5d81b337dc267ab63ded433d5963a4285c4e90c114658aa79e82bd056/deadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeef/' \
    "$tmp_root/valid.md" > "$tmp_root/missing-cart.md"
expect fail missing-cart 'must carry the digest' "$tmp_root/missing-cart.md"

sed 's/cb0c5d9ed64f7c1d8870333451832638885b9aa3d7013f0c05fd2a20a5e5bfef/deadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeef/' \
    "$tmp_root/valid.md" > "$tmp_root/missing-bios.md"
expect fail missing-bios 'must carry the digest' "$tmp_root/missing-bios.md"

sed 's/3952929c03d3138fe5eaa7d1767a587aeccc5bafa4b1e2633b0877c439167a25/deadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeef/' \
    "$tmp_root/valid.md" > "$tmp_root/missing-charset.md"
expect fail missing-charset 'must carry the digest' "$tmp_root/missing-charset.md"

# The title replaced leaves the row count intact but drops the named title.
sed 's#UFO!/Satellite Attack#Other Title#' "$tmp_root/valid.md" \
    > "$tmp_root/missing-title.md"
expect fail missing-title 'must name the title' "$tmp_root/missing-title.md"

# Each route removed by name (all occurrences) must be named.
sed 's/native/platform/g' "$tmp_root/valid.md" > "$tmp_root/missing-native.md"
expect fail missing-native 'must name the native API route' "$tmp_root/missing-native.md"

sed 's/libretro/otherfrontend/g' "$tmp_root/valid.md" \
    > "$tmp_root/missing-libretro.md"
expect fail missing-libretro 'must name the libretro route' "$tmp_root/missing-libretro.md"

# The local-only/non-CI marker removed in both spellings must be named.
sed -e 's/local-only/localonly/g' -e 's/non-CI/nonci/g' "$tmp_root/valid.md" \
    > "$tmp_root/missing-marker.md"
expect fail missing-marker 'local-only and non-CI' "$tmp_root/missing-marker.md"

# Each non-claim phrase replaced must be named.
sed 's/broad/wide/g' "$tmp_root/valid.md" > "$tmp_root/missing-broad.md"
expect fail missing-broad 'no-broad-compatibility' "$tmp_root/missing-broad.md"

sed 's/audio/sound/g' "$tmp_root/valid.md" > "$tmp_root/missing-audio.md"
expect fail missing-audio 'no-audio' "$tmp_root/missing-audio.md"

sed 's/save-state/progress/g' "$tmp_root/valid.md" > "$tmp_root/missing-save-state.md"
expect fail missing-save-state 'libretro save-state exclusion' "$tmp_root/missing-save-state.md"

sed 's/stock NTSC 2 KiB route/other route/' "$tmp_root/valid.md" > "$tmp_root/missing-save-scope.md"
expect fail missing-save-scope 'native checkpoint scope' "$tmp_root/missing-save-scope.md"

sed 's/PAL/regional/g' "$tmp_root/valid.md" > "$tmp_root/missing-pal.md"
expect fail missing-pal 'no-PAL' "$tmp_root/missing-pal.md"

sed 's/banking/memory/g' "$tmp_root/valid.md" > "$tmp_root/missing-bank.md"
expect fail missing-bank 'no-banking' "$tmp_root/missing-bank.md"

# A v-prefixed release version token appended must be rejected by name.
{ cat "$tmp_root/valid.md"; printf '%s\n' 'Built from v1.2.3 and released.'; } \
    > "$tmp_root/v-version.md"
expect fail v-version 'names a release version' "$tmp_root/v-version.md"

# A bare dotted three-component version token appended must be rejected too.
{ cat "$tmp_root/valid.md"; printf '%s\n' 'Build 1.2.3 is the pinned build.'; } \
    > "$tmp_root/dotted-version.md"
expect fail dotted-version 'names a release version' "$tmp_root/dotted-version.md"

# A missing matrix must fail closed rather than compare as empty.
expect fail missing-file 'missing or unreadable' "$tmp_root/absent.md"

if [ "$fail" -ne 0 ]; then
    exit 1
fi
printf '%s\n' "compatibility_matrix_selftest: PASS$scenarios"
