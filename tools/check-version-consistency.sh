#!/bin/sh
# Assert that a release tag names the same version recorded in the source tree.
#
# Usage: tools/check-version-consistency.sh <tag>
#
# The tag is the single source of truth for a release. CMakeLists.txt records
# the full release version on its annotated ODDYTWO_RELEASE_VERSION line and
# derives the numeric base for project(). src/libretro/core.c records the full
# version in library_version. A mismatch fails with a named cause so the
# release workflow reports which source drifted.
set -eu

fail() {
    cause=$1
    shift
    printf 'version-consistency: %s: %s\n' "$cause" "$*" >&2
    exit 1
}

[ "$#" -eq 1 ] || {
    printf 'Usage: %s <tag>\n' "$0" >&2
    exit 2
}

tag=$1

case "$tag" in
    v*) ;;
    *) fail tag-format "expected a tag such as v0.7.0 or v0.7.1-alpha.1, got '$tag'" ;;
esac

tag_version=${tag#v}
printf '%s\n' "$tag_version" |
    grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z][0-9A-Za-z.-]*)?$' ||
    fail tag-format "tag '$tag' is not v<major>.<minor>.<patch>[-prerelease]"

base_version=${tag_version%%-*}

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
cmake_file="$root/CMakeLists.txt"
core_file="$root/src/libretro/core.c"

[ -f "$cmake_file" ] || fail cmake-version-missing "CMakeLists.txt not found"
[ -f "$core_file" ] || fail core-version-missing "src/libretro/core.c not found"

project_line=$(grep -E '^[[:space:]]*project\(OddyTwo[[:space:]]+VERSION' "$cmake_file" | head -n 1 || :)
[ -n "$project_line" ] ||
    fail cmake-project-version-missing "no project(OddyTwo VERSION ...) line in CMakeLists.txt"

project_version=$(printf '%s\n' "$project_line" |
    sed -E 's/.*project\(OddyTwo[[:space:]]+VERSION[[:space:]]+([^ )]+).*/\1/')

cmake_release_line=$(grep -E 'ODDYTWO_RELEASE_VERSION' "$cmake_file" |
    grep 'x-release-please-version' | head -n 1 || :)

if [ -n "$cmake_release_line" ]; then
    cmake_version=$(printf '%s\n' "$cmake_release_line" |
        sed -E 's/.*ODDYTWO_RELEASE_VERSION[[:space:]]+([0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?).*/\1/')
    [ -n "$cmake_version" ] ||
        fail cmake-version-missing "cannot parse the annotated ODDYTWO_RELEASE_VERSION line"
else
    cmake_version=$project_version
fi

case "$project_version" in
    '${'*'}')
        [ -n "$cmake_release_line" ] ||
            fail cmake-version-missing \
                "project() derives its version but no annotated ODDYTWO_RELEASE_VERSION line exists"
        ;;
    *)
        expected_project=$(printf '%s\n' "$cmake_version" |
            sed -E 's/^([0-9]+\.[0-9]+\.[0-9]+).*/\1/')
        [ "$project_version" = "$expected_project" ] ||
            fail cmake-project-version-mismatch \
                "project(VERSION) is '$project_version' but the release version base is '$expected_project'"
        ;;
esac

[ "$cmake_version" = "$tag_version" ] ||
    fail cmake-version-mismatch \
        "tag '$tag' names '$tag_version' but CMakeLists.txt records '$cmake_version'"

cmake_base=$(printf '%s\n' "$cmake_version" |
    sed -E 's/^([0-9]+\.[0-9]+\.[0-9]+).*/\1/')
[ "$cmake_base" = "$base_version" ] ||
    fail cmake-version-mismatch \
        "tag '$tag' has base '$base_version' but CMakeLists.txt has base '$cmake_base'"

core_version=$(grep -E 'library_version[[:space:]]*=' "$core_file" | head -n 1 |
    sed -E 's/.*library_version[[:space:]]*=[[:space:]]*"([^"]+)".*/\1/')
printf '%s\n' "$core_version" |
    grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z][0-9A-Za-z.-]*)?$' ||
    fail core-version-missing "cannot parse library_version in src/libretro/core.c"

case "$tag_version" in
    *-*)
        [ "$core_version" = "$tag_version" ] ||
            fail core-version-mismatch \
                "prerelease tag '$tag' requires core version '$tag_version' but core.c records '$core_version'"
        ;;
    *)
        core_base=$(printf '%s\n' "$core_version" |
            sed -E 's/^([0-9]+\.[0-9]+\.[0-9]+).*/\1/')
        [ "$core_base" = "$base_version" ] ||
            fail core-version-mismatch \
                "stable tag '$tag' has base '$base_version' but core.c records '$core_version'"
        ;;
esac

printf 'version-consistency: ok: tag %s, CMake %s, core %s\n' \
    "$tag" "$cmake_version" "$core_version"
