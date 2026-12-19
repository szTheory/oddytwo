#!/bin/sh
# Prove the libretro stage assertion is not vacuous.
#
# A valid stage must pass, and each planted failure must be rejected with its
# named cause: a generated .bin, a generated .rom, a missing core, a required
# member replaced by a directory, a missing stage, an unexpected empty
# directory and an ordinary extra file.
set -eu

here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
check="$here/check-libretro-stage.sh"
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT

make_valid() {
    dir=$1
    mkdir -p "$dir/bin" "$dir/cores"
    : > "$dir/LICENSE"
    : > "$dir/README.md"
    : > "$dir/THIRD-PARTY-NOTICES"
    : > "$dir/es_systems.xml"
    : > "$dir/oddytwo-preview.cfg"
    printf '#!/bin/sh\n' > "$dir/bin/generate-docking-beacon"
    chmod +x "$dir/bin/generate-docking-beacon"
    : > "$dir/cores/oddytwo_libretro.info"
    : > "$dir/cores/oddytwo_libretro.so"
}

expect_failure() {
    cause=$1
    shift
    output=$("$@" 2>&1) && status=0 || status=$?
    if [ "$status" -eq 0 ]; then
        printf '%s\n' "selftest expected rejection ($cause) but the check passed" >&2
        exit 1
    fi
    case "$output" in
        *"$cause"*) ;;
        *)
            printf '%s\n' "selftest rejection ($cause) had the wrong cause: $output" >&2
            exit 1
            ;;
    esac
}

valid="$scratch/valid"
make_valid "$valid"
sh "$check" "$valid" > /dev/null

bin_stage="$scratch/bin"
make_valid "$bin_stage"
: > "$bin_stage/docking-beacon.bin"
expect_failure 'generated image or media' sh "$check" "$bin_stage"

rom_stage="$scratch/rom"
make_valid "$rom_stage"
: > "$rom_stage/collision.rom"
expect_failure 'generated image or media' sh "$check" "$rom_stage"

media_stage="$scratch/media"
make_valid "$media_stage"
: > "$media_stage/docking-beacon.od2p"
expect_failure 'generated image or media' sh "$check" "$media_stage"

missing_stage="$scratch/missing"
make_valid "$missing_stage"
rm "$missing_stage/cores/oddytwo_libretro.so"
expect_failure 'required package file is missing' sh "$check" "$missing_stage"

dir_member_stage="$scratch/dir-member"
make_valid "$dir_member_stage"
rm "$dir_member_stage/cores/oddytwo_libretro.so"
mkdir "$dir_member_stage/cores/oddytwo_libretro.so"
expect_failure 'required package file is missing' sh "$check" "$dir_member_stage"

empty_stage="$scratch/empty"
mkdir -p "$empty_stage"
expect_failure 'required package file is missing' sh "$check" "$empty_stage"

extra_stage="$scratch/extra"
make_valid "$extra_stage"
: > "$extra_stage/notes.txt"
expect_failure 'unexpected package entry' sh "$check" "$extra_stage"

extra_dir_stage="$scratch/extra-dir"
make_valid "$extra_dir_stage"
mkdir "$extra_dir_stage/extra-empty-dir"
expect_failure 'unexpected package entry' sh "$check" "$extra_dir_stage"

printf '%s\n' 'libretro_stage_selftest: PASS valid=pass bin=rejected rom=rejected media=rejected missing=rejected dir-member=rejected empty=rejected extra=rejected extra-dir=rejected'
