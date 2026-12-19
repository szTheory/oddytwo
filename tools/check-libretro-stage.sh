#!/bin/sh
# Fail closed on any staged libretro package that is not the exact qualified set.
#
# The staged directory is the last gate before tar. Generated images and media
# must never ship, and the archive must carry exactly the eight expected
# members, each a regular file (the generator also executable), so a missing,
# mistyped or extra entry fails before an archive exists. Only the expected
# files and the `bin` and `cores` directories may appear; any other entry, file
# or directory, fails closed. An otherwise valid stage with no generated image
# passes: the exclusion is a rule, not a requirement that an image be present.
set -eu

if [ "$#" -ne 1 ]; then
    printf '%s\n' "Usage: $0 <staged libretro package directory>" >&2
    exit 2
fi

package=$1
if [ ! -d "$package" ] || [ ! -r "$package" ]; then
    printf '%s\n' "libretro stage is missing or unreadable: $package" >&2
    exit 1
fi

expected='LICENSE
README.md
THIRD-PARTY-NOTICES
es_systems.xml
oddytwo-preview.cfg
bin/generate-docking-beacon
cores/oddytwo_libretro.info
cores/oddytwo_libretro.so'

actual=$(
    cd "$package"
    find . -mindepth 1 -print | sed 's|^\./||' | LC_ALL=C sort
)

is_expected() {
    for candidate in $expected; do
        if [ "$1" = "$candidate" ]; then
            return 0
        fi
    done
    return 1
}

bad=0
while IFS= read -r path; do
    case "$path" in
        *.bin|*.rom|*.od2p)
            printf '%s\n' "generated image or media is staged: $path" >&2
            bad=1
            ;;
    esac
done <<EOF
$actual
EOF
[ "$bad" -eq 0 ] || exit 1

for path in $expected; do
    if [ ! -f "$package/$path" ]; then
        printf '%s\n' "required package file is missing: $path" >&2
        exit 1
    fi
done

while IFS= read -r path; do
    case "$path" in
        bin|cores) continue ;;
    esac
    if ! is_expected "$path"; then
        printf '%s\n' "unexpected package entry: $path" >&2
        exit 1
    fi
done <<EOF
$actual
EOF

if [ ! -f "$package/bin/generate-docking-beacon" ] ||
    [ ! -x "$package/bin/generate-docking-beacon" ]; then
    printf '%s\n' 'package generator is missing or not executable' >&2
    exit 1
fi

printf '%s\n' 'libretro_stage: PASS members=8'
