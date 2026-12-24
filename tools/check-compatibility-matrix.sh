#!/bin/sh
# Fail closed if the compatibility matrix stops being exactly one scoped row.
#
# docs/compatibility.md is the project's only public compatibility claim. It
# must stay one data row for the named title, with the exact three media
# digests, both routes, the local-only/non-CI marker, native save scope and all five non-claim
# phrases. A second row, a missing digest, a missing route, a dropped
# non-claim or a release version token would let the claim drift or age, so
# each is rejected here by name. It runs in Linux CI with no owner media and is
# driven by check-compatibility-matrix-selftest.sh.
set -eu

if [ "$#" -gt 1 ]; then
    printf '%s\n' "Usage: $0 [matrix path]" >&2
    exit 2
fi

file=${1:-docs/compatibility.md}
if [ ! -f "$file" ] || [ ! -r "$file" ]; then
    printf '%s\n' "compatibility matrix is missing or unreadable: $file" >&2
    exit 1
fi

fail() {
    printf 'compatibility matrix %s\n' "$*" >&2
    exit 1
}

# The table is the only pipe-prefixed block; subtract the header and separator
# rows so the count is the number of data rows.
rows=$(awk '/^\|/ { n++ } END { print (n ? n - 2 : 0) }' "$file")
if [ "$rows" -ne 1 ]; then
    fail "must carry exactly one data row, found $rows"
fi

grep -qF 'UFO!/Satellite Attack' "$file" \
    || fail 'must name the title UFO!/Satellite Attack'

for digest in \
    cb5a1ab5d81b337dc267ab63ded433d5963a4285c4e90c114658aa79e82bd056 \
    cb0c5d9ed64f7c1d8870333451832638885b9aa3d7013f0c05fd2a20a5e5bfef \
    3952929c03d3138fe5eaa7d1767a587aeccc5bafa4b1e2633b0877c439167a25; do
    grep -qF "$digest" "$file" || fail "must carry the digest $digest"
done

grep -qF 'native' "$file" || fail 'must name the native API route'
grep -qF 'libretro' "$file" || fail 'must name the libretro route'

grep -Eq 'local-only|non-CI' "$file" \
    || fail 'must mark the libretro route local-only and non-CI'

grep -Eiq 'broad' "$file" \
    || fail 'must state the no-broad-compatibility non-claim'
grep -Eiq 'audio' "$file" || fail 'must state the no-audio non-claim'
grep -Fq 'No libretro save-state support' "$file" \
    || fail 'must state the libretro save-state exclusion'
grep -Fq 'version 1 checkpoints for the stock NTSC 2 KiB route' "$file" \
    || fail 'must state the native checkpoint scope'
grep -Eq '(^|[^[:alpha:]])PAL([^[:alpha:]]|$)' "$file" \
    || fail 'must state the no-PAL non-claim'
grep -Eiq 'bank' "$file" || fail 'must state the no-banking non-claim'

# The claim is version-free so it cannot age into a stale release statement.
# Reject a v/V-prefixed token and a bare dotted three-component token.
version_lines=$(grep -nE '([vV][0-9]+\.[0-9]+|[0-9]+\.[0-9]+\.[0-9]+)' "$file" || true)
if [ -n "$version_lines" ]; then
    printf '%s\n%s\n' 'compatibility matrix names a release version:' "$version_lines" >&2
    exit 1
fi

printf '%s\n' 'compatibility matrix: one row, exact digests, both routes, non-claims stated.'
