#!/bin/sh
# Planted-failure self-test for check-bundled-readme.sh.
#
# The release gate is only worth having if it fails when it should, so each
# scenario below writes a throwaway README into a fresh mktemp workspace and
# asserts the gate's exit status and named cause. Nothing outside the
# workspace is touched, and the workspace is removed on exit.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
check="$root/check-bundled-readme.sh"
tmp_root=$(mktemp -d "${TMPDIR:-/tmp}/oddytwo-bundled-readme.XXXXXX")
trap 'rm -rf -- "$tmp_root"' EXIT

fail=0

# expect <pass|fail> <label> <expected message fragment or empty> <path>
expect() {
    want=$1
    label=$2
    fragment=$3
    path=$4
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

# A version-free README names the archive glob and the latest prerelease.
printf '%s\n' \
    'Download the latest prerelease and the oddytwo-*-linux-x86_64-libretro.tar.gz archive.' \
    > "$tmp_root/version-free.md"
expect pass version-free '' "$tmp_root/version-free.md"

# A three-component lowercase-v release token must be rejected by name.
printf '%s\n' 'Built from v1.2.3 and released.' > "$tmp_root/pinned.md"
expect fail pinned 'release version' "$tmp_root/pinned.md"

# An uppercase-V token must be rejected by name.
printf '%s\n' 'Built from V1.2.3 and released.' > "$tmp_root/uppercase.md"
expect fail uppercase 'release version' "$tmp_root/uppercase.md"

# A two-component v-prefixed token must be rejected by name.
printf '%s\n' 'Built from v1.2 and released.' > "$tmp_root/two-component.md"
expect fail two-component 'release version' "$tmp_root/two-component.md"

# An OddyTwo identifier followed by a bare dotted version must be rejected
# even without a v prefix.
printf '%s\n' 'OddyTwo 1.2.3 is the pinned build.' > "$tmp_root/oddy-context.md"
expect fail oddy-context 'release version' "$tmp_root/oddy-context.md"

# The natural "OddyTwo version 1.2.3" phrasing must be rejected.
printf '%s\n' 'OddyTwo version 1.2.3 is the pinned build.' > "$tmp_root/oddy-version.md"
expect fail oddy-version 'release version' "$tmp_root/oddy-version.md"

# "release version" with the extra word must be rejected too.
printf '%s\n' 'OddyTwo release version 1.2.3 is the pinned build.' > "$tmp_root/release-version.md"
expect fail release-version 'release version' "$tmp_root/release-version.md"

# A bare version in a releases/download/ path must be rejected.
printf '%s\n' 'See https://github.com/szTheory/oddytwo/releases/download/1.2.3/x.tar.gz for the archive.' \
    > "$tmp_root/download.md"
expect fail download 'release version' "$tmp_root/download.md"

# A releases/tag/ link with no version token must be rejected by name.
printf '%s\n' 'See https://github.com/szTheory/oddytwo/releases/tag/latest for the archive.' \
    > "$tmp_root/tag.md"
expect fail tag 'release tag' "$tmp_root/tag.md"

# A token split across a source line wrap must be caught by the stripped pass.
printf 'Built from v1.\n2.3 and released.\n' > "$tmp_root/wrapped.md"
expect fail wrapped 'token split across a line wrap' "$tmp_root/wrapped.md"

printf 'See https://github.com/szTheory/oddytwo/releases/ta\ng/latest for the archive.\n' \
    > "$tmp_root/wrapped-tag.md"
expect fail wrapped-tag 'token split across a line wrap' "$tmp_root/wrapped-tag.md"

# A missing README must fail closed rather than compare as empty.
expect fail missing 'missing or unreadable' "$tmp_root/absent.md"

if [ "$fail" -ne 0 ]; then
    exit 1
fi
printf '%s\n' 'bundled_readme_selftest: PASS version-free=pass pinned=rejected uppercase=rejected two-component=rejected oddy-context=rejected oddy-version=rejected release-version=rejected download=rejected tag=rejected wrapped=rejected wrapped-tag=rejected missing=rejected'
