#!/bin/sh
# Planted-failure self-test for check-version-consistency.sh.
#
# Each case builds a throwaway source tree in a fresh mktemp workspace, copies
# the checker into it, and asserts both the passing and failing verdicts. The
# workspaces are left for the OS to reclaim; the root is printed at the end.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
checker="$root/check-version-consistency.sh"
tmp_root=$(mktemp -d "${TMPDIR:-/tmp}/oddytwo-version.XXXXXX")
fail=0
workspace=

make_tree() {
    workspace=$(mktemp -d "$tmp_root/case.XXXXXX")
    mkdir -p "$workspace/tools" "$workspace/src/libretro"
    cp "$checker" "$workspace/tools/check-version-consistency.sh"
    cat > "$workspace/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.21)
set(ODDYTWO_RELEASE_VERSION 0.7.0) # x-release-please-version
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" ODDYTWO_PROJECT_VERSION "${ODDYTWO_RELEASE_VERSION}")
project(OddyTwo VERSION ${ODDYTWO_PROJECT_VERSION} LANGUAGES C)
EOF
    cat > "$workspace/src/libretro/core.c" <<'EOF'
static const struct retro_system_info info = {
    .library_version = "0.7.0-alpha.1", /* x-release-please-version */
};
EOF
}

run() {
    sh "$workspace/tools/check-version-consistency.sh" "$1" >"$workspace/output.txt" 2>&1
}

expect_pass() {
    label=$1
    tag=$2
    if run "$tag"; then
        printf 'ok   %-52s (pass)\n' "$label"
    else
        printf 'FAIL %-52s wanted pass\n' "$label"
        sed 's/^/       /' "$workspace/output.txt"
        fail=1
    fi
}

expect_fail() {
    label=$1
    tag=$2
    cause=$3
    if run "$tag"; then
        printf 'FAIL %-52s wanted failure (%s)\n' "$label" "$cause"
        fail=1
    elif grep -q "$cause" "$workspace/output.txt"; then
        printf 'ok   %-52s (fail: %s)\n' "$label" "$cause"
    else
        printf 'FAIL %-52s failed without %s\n' "$label" "$cause"
        sed 's/^/       /' "$workspace/output.txt"
        fail=1
    fi
}

printf '%s\n' '== stable release'
make_tree
expect_pass 'stable tag matches the source tree' v0.7.0

printf '%s\n' '== prerelease'
make_tree
sed -i.bak 's/ODDYTWO_RELEASE_VERSION 0\.7\.0/ODDYTWO_RELEASE_VERSION 0.7.1-alpha.1/' \
    "$workspace/CMakeLists.txt"
sed -i.bak 's/"0\.7\.0-alpha\.1"/"0.7.1-alpha.1"/' "$workspace/src/libretro/core.c"
rm -f "$workspace/CMakeLists.txt.bak" "$workspace/src/libretro/core.c.bak"
expect_pass 'prerelease tag matches the source tree' v0.7.1-alpha.1

printf '%s\n' '== planted mismatches'
make_tree
expect_fail 'tag names a different CMake version' v0.7.1 cmake-version-mismatch

make_tree
sed -i.bak 's/0\.7\.0/0.6.9/' "$workspace/src/libretro/core.c"
rm -f "$workspace/src/libretro/core.c.bak"
expect_fail 'core.c names a different version' v0.7.0 core-version-mismatch

make_tree
sed -i.bak '/ODDYTWO_RELEASE_VERSION/d' "$workspace/CMakeLists.txt"
rm -f "$workspace/CMakeLists.txt.bak"
expect_fail 'annotated CMake version line is missing' v0.7.0 cmake-version-missing

make_tree
expect_fail 'tag has no v prefix' 0.7.0 tag-format

printf '\nworkspaces: %s\n' "$tmp_root"
if [ "$fail" -eq 0 ]; then
    printf '%s\n' 'all check-version-consistency self-tests passed'
fi
exit "$fail"
