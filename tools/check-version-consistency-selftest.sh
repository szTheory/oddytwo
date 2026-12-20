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
    printf '0.7.0\n' > "$workspace/version.txt"
    cat > "$workspace/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.21)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/version.txt" ODDYTWO_RELEASE_VERSION LIMIT_COUNT 1)
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" ODDYTWO_PROJECT_VERSION "${ODDYTWO_RELEASE_VERSION}")
project(OddyTwo VERSION ${ODDYTWO_PROJECT_VERSION} LANGUAGES C)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/libretro/oddytwo_version.h.in" "${CMAKE_CURRENT_BINARY_DIR}/generated/oddytwo_version.h" @ONLY)
EOF
    cat > "$workspace/src/libretro/oddytwo_version.h.in" <<'EOF'
#define ODDYTWO_LIBRARY_VERSION "@ODDYTWO_RELEASE_VERSION@"
EOF
    cat > "$workspace/src/libretro/core.c" <<'EOF'
#include "oddytwo_version.h"
static const struct retro_system_info info = {
    .library_version = ODDYTWO_LIBRARY_VERSION,
};
EOF
    cat > "$workspace/.release-please-manifest.json" <<'EOF'
{
  ".": "0.7.0"
}
EOF
}

run() {
    sh "$workspace/tools/check-version-consistency.sh" "$1" >"$workspace/output.txt" 2>&1
}

run_no_tag() {
    sh "$workspace/tools/check-version-consistency.sh" --no-tag >"$workspace/output.txt" 2>&1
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

expect_no_tag_pass() {
    label=$1
    if run_no_tag; then
        printf 'ok   %-52s (pass)\n' "$label"
    else
        printf 'FAIL %-52s wanted pass\n' "$label"
        sed 's/^/       /' "$workspace/output.txt"
        fail=1
    fi
}

expect_no_tag_fail() {
    label=$1
    cause=$2
    if run_no_tag; then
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
expect_pass 'stable tag matches version.txt and the generated header' v0.7.0

printf '%s\n' '== prerelease'
make_tree
printf '0.7.1-alpha.1\n' > "$workspace/version.txt"
expect_pass 'prerelease suffix flows through version.txt to the header' v0.7.1-alpha.1

printf '%s\n' '== planted mismatches'
make_tree
expect_fail 'tag names a different version than version.txt' v0.7.1 version-file-mismatch

make_tree
sed -i.bak 's/^project(OddyTwo VERSION .*/project(OddyTwo VERSION 0.6.9 LANGUAGES C)/' \
    "$workspace/CMakeLists.txt"
rm -f "$workspace/CMakeLists.txt.bak"
expect_fail 'CMake project version differs from the tag base' v0.7.0 cmake-project-version-mismatch

make_tree
sed -i.bak 's/\.library_version = ODDYTWO_LIBRARY_VERSION,/.library_version = "0.6.9",/' \
    "$workspace/src/libretro/core.c"
rm -f "$workspace/src/libretro/core.c.bak"
expect_fail 'core.c hard-codes a different version' v0.7.0 core-version-hardcoded

make_tree
sed -i.bak 's/@ODDYTWO_RELEASE_VERSION@/0.6.9/' \
    "$workspace/src/libretro/oddytwo_version.h.in"
rm -f "$workspace/src/libretro/oddytwo_version.h.in.bak"
expect_fail 'header template hard-codes a different version' v0.7.0 library-version-template-mismatch

make_tree
rm -f "$workspace/version.txt"
expect_fail 'version.txt is missing' v0.7.0 version-file-missing

make_tree
sed -i.bak '/string(REGEX MATCH/d' "$workspace/CMakeLists.txt"
rm -f "$workspace/CMakeLists.txt.bak"
expect_fail 'CMake project version derivation is missing' v0.7.0 cmake-project-version-missing

make_tree
sed -i.bak '/configure_file/d' "$workspace/CMakeLists.txt"
rm -f "$workspace/CMakeLists.txt.bak"
expect_fail 'CMake does not generate the library version header' v0.7.0 library-version-generation-missing

make_tree
expect_fail 'tag has no v prefix' 0.7.0 tag-format

printf '%s\n' '== manifest equality (--no-tag)'
make_tree
expect_no_tag_pass 'version.txt equals the manifest root entry'

make_tree
sed -i.bak 's/"0.7.0"/"0.7.1"/' "$workspace/.release-please-manifest.json"
rm -f "$workspace/.release-please-manifest.json.bak"
expect_no_tag_fail 'manifest version differs from version.txt' manifest-version-mismatch

make_tree
sed -i.bak '/"\.":/d' "$workspace/.release-please-manifest.json"
rm -f "$workspace/.release-please-manifest.json.bak"
expect_no_tag_fail 'manifest has no root entry' manifest-entry-missing

make_tree
cat > "$workspace/.release-please-manifest.json" <<'EOF'
{
  ".": "0.7.0",
  ".": "0.7.0"
}
EOF
expect_no_tag_fail 'manifest has duplicate root entries' manifest-format

make_tree
printf 'not a manifest\n' > "$workspace/.release-please-manifest.json"
expect_no_tag_fail 'manifest is not a JSON object' manifest-format

make_tree
rm -f "$workspace/.release-please-manifest.json"
expect_no_tag_fail 'manifest file is missing' manifest-file-missing

printf '\nworkspaces: %s\n' "$tmp_root"
if [ "$fail" -eq 0 ]; then
    printf '%s\n' 'all check-version-consistency self-tests passed'
fi
exit "$fail"
