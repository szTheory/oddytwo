#!/bin/sh
# Assert that a release tag names the same version recorded in the source tree.
#
# Usage: tools/check-version-consistency.sh <tag>
#
# version.txt is the single source of truth for a release. The tag must equal
# its full value, including any prerelease suffix. CMakeLists.txt derives the
# numeric base from that file for project(), and it generates
# src/libretro/oddytwo_version.h from src/libretro/oddytwo_version.h.in so that
# src/libretro/core.c reports the same full value. A mismatch fails with a named
# cause so the release workflow reports which source drifted.
set -eu

fail() {
    cause=$1
    shift
    printf 'version-consistency: %s: %s\n' "$cause" "$*" >&2
    exit 1
}

# --no-tag: assert version.txt equals the release manifest's root entry.
# This mode takes no tag and runs on every Linux CI event.
if [ "$#" -eq 1 ] && [ "$1" = "--no-tag" ]; then
    root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
    version_file="$root/version.txt"
    manifest_file="$root/.release-please-manifest.json"

    [ -f "$version_file" ] || fail version-file-missing "version.txt not found"
    [ -f "$manifest_file" ] ||
        fail manifest-file-missing ".release-please-manifest.json not found"

    version=$(cat "$version_file")
    version_lines=$(printf '%s\n' "$version" | wc -l | tr -d ' ')
    [ "$version_lines" -eq 1 ] ||
        fail version-file-format "version.txt must contain one line, found $version_lines"
    printf '%s\n' "$version" |
        grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z][0-9A-Za-z.-]*)?$' ||
        fail version-file-format \
            "version.txt must contain <major>.<minor>.<patch>[-prerelease], got '$version'"

    manifest_text=$(cat "$manifest_file")
    case "$manifest_text" in
        '{'*'}') ;;
        *) fail manifest-format ".release-please-manifest.json is not a JSON object" ;;
    esac

    entry=$(grep -E '^[[:space:]]*"\.":[[:space:]]*"[^"]+"[[:space:]]*,?[[:space:]]*$' \
        "$manifest_file" || :)
    [ -n "$entry" ] ||
        fail manifest-entry-missing "no root '.' version entry in .release-please-manifest.json"
    entry_lines=$(printf '%s\n' "$entry" | wc -l | tr -d ' ')
    [ "$entry_lines" -eq 1 ] ||
        fail manifest-format "multiple root '.' version entries in .release-please-manifest.json"

    manifest_version=$(printf '%s\n' "$entry" |
        sed -E 's/.*"\.":[[:space:]]*"([^"]+)".*/\1/')
    [ "$version" = "$manifest_version" ] ||
        fail manifest-version-mismatch \
            "version.txt records '$version' but .release-please-manifest.json records '$manifest_version'"

    printf 'version-consistency: ok: version.txt %s, manifest %s\n' \
        "$version" "$manifest_version"
    exit 0
fi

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
version_file="$root/version.txt"
cmake_file="$root/CMakeLists.txt"
core_file="$root/src/libretro/core.c"
template_file="$root/src/libretro/oddytwo_version.h.in"

[ -f "$version_file" ] || fail version-file-missing "version.txt not found"
[ -f "$cmake_file" ] || fail cmake-version-missing "CMakeLists.txt not found"
[ -f "$core_file" ] || fail core-version-missing "src/libretro/core.c not found"
[ -f "$template_file" ] ||
    fail library-version-template-missing "src/libretro/oddytwo_version.h.in not found"

version=$(cat "$version_file")
version_lines=$(printf '%s\n' "$version" | wc -l | tr -d ' ')
[ "$version_lines" -eq 1 ] ||
    fail version-file-format "version.txt must contain one line, found $version_lines"
printf '%s\n' "$version" |
    grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z][0-9A-Za-z.-]*)?$' ||
    fail version-file-format \
        "version.txt must contain <major>.<minor>.<patch>[-prerelease], got '$version'"

[ "$version" = "$tag_version" ] ||
    fail version-file-mismatch \
        "tag '$tag' names '$tag_version' but version.txt records '$version'"

project_line=$(grep -E '^[[:space:]]*project\(OddyTwo[[:space:]]+VERSION' "$cmake_file" | head -n 1 || :)
[ -n "$project_line" ] ||
    fail cmake-project-version-missing "no project(OddyTwo VERSION ...) line in CMakeLists.txt"

project_version=$(printf '%s\n' "$project_line" |
    sed -E 's/.*project\(OddyTwo[[:space:]]+VERSION[[:space:]]+([^ )]+).*/\1/')

case "$project_version" in
    *'$'*)
        case "$project_version" in
            *ODDYTWO_PROJECT_VERSION*) ;;
            *)
                fail cmake-project-version-missing \
                    "project() must derive its version from ODDYTWO_PROJECT_VERSION"
                ;;
        esac
        grep -Eq 'file\(STRINGS[^)]*version\.txt[^)]*ODDYTWO_RELEASE_VERSION' "$cmake_file" ||
            fail cmake-project-version-missing \
                "project() derives its version but CMakeLists.txt does not read version.txt into ODDYTWO_RELEASE_VERSION"
        grep -Fq 'string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" ODDYTWO_PROJECT_VERSION' "$cmake_file" ||
            fail cmake-project-version-missing \
                "CMakeLists.txt does not derive the numeric base into ODDYTWO_PROJECT_VERSION"
        grep -Fq 'ODDYTWO_RELEASE_VERSION' "$cmake_file" ||
            fail cmake-project-version-missing \
                "CMakeLists.txt does not derive ODDYTWO_PROJECT_VERSION from ODDYTWO_RELEASE_VERSION"
        cmake_project_version=$base_version
        ;;
    *)
        cmake_project_version=$project_version
        ;;
esac

[ "$cmake_project_version" = "$base_version" ] ||
    fail cmake-project-version-mismatch \
        "tag '$tag' has base '$base_version' but the CMake project version is '$cmake_project_version'"

if grep -Eq '\.library_version[[:space:]]*=[[:space:]]*"[0-9]+\.[0-9]+\.[0-9]+' "$core_file"; then
    fail core-version-hardcoded \
        "src/libretro/core.c hard-codes library_version instead of using ODDYTWO_LIBRARY_VERSION"
fi
grep -Eq '\.library_version[[:space:]]*=[[:space:]]*ODDYTWO_LIBRARY_VERSION' "$core_file" ||
    fail core-version-missing \
        "src/libretro/core.c does not report the generated ODDYTWO_LIBRARY_VERSION"

grep -Eq 'configure_file\(' "$cmake_file" &&
    grep -q 'oddytwo_version\.h\.in' "$cmake_file" &&
    grep -q 'oddytwo_version\.h' "$cmake_file" ||
    fail library-version-generation-missing \
        "CMakeLists.txt does not configure src/libretro/oddytwo_version.h.in"

template_define=$(grep -E '^[[:space:]]*#define[[:space:]]+ODDYTWO_LIBRARY_VERSION' "$template_file" |
    head -n 1 || :)
[ -n "$template_define" ] ||
    fail library-version-template-mismatch \
        "src/libretro/oddytwo_version.h.in does not define ODDYTWO_LIBRARY_VERSION"
printf '%s\n' "$template_define" | grep -Fq '@ODDYTWO_RELEASE_VERSION@' ||
    fail library-version-template-mismatch \
        "ODDYTWO_LIBRARY_VERSION is not generated from @ODDYTWO_RELEASE_VERSION@"

# configure_file substitutes @ODDYTWO_RELEASE_VERSION@ with version.txt. Mirror
# that substitution so the checker compares the value the build will report.
generated_library_version=$(printf '%s\n' "$template_define" |
    sed -E 's/.*"([^"]*)".*/\1/' |
    sed "s|@ODDYTWO_RELEASE_VERSION@|$version|g")
[ "$generated_library_version" = "$tag_version" ] ||
    fail library-version-mismatch \
        "tag '$tag' names '$tag_version' but the generated library version is '$generated_library_version'"

printf 'version-consistency: ok: tag %s, version.txt %s, CMake %s, library %s\n' \
    "$tag" "$version" "$cmake_project_version" "$generated_library_version"
