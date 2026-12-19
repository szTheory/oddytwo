#!/bin/sh
# Prove the native package staging guard rejects generated images.
#
# A clean scratch stage must pass, and each planted Collision or Docking
# Beacon image or emitter must be rejected with the guard's named cause.
set -eu

here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
checker="$here/check.cmake"
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT

clean="$scratch/clean"
mkdir -p "$clean/include" "$clean/lib"
clean_output=$(cmake -DCHECK_STAGE_GUARD_DIR="$clean" -P "$checker" 2>&1) && clean_status=0 || clean_status=$?
if [ "$clean_status" -ne 0 ]; then
    printf '%s\n' "clean stage was not accepted: $clean_output" >&2
    exit 1
fi
case "$clean_output" in
    *'native_stage_guard: PASS'*) ;;
    *)
        printf '%s\n' "clean stage did not print its PASS line: $clean_output" >&2
        exit 1
        ;;
esac

expect_rejection() {
    name=$1
    stage="$scratch/$name"
    mkdir -p "$stage"
    : > "$stage/$name"
    output=$(cmake -DCHECK_STAGE_GUARD_DIR="$stage" -P "$checker" 2>&1) && status=0 || status=$?
    if [ "$status" -eq 0 ]; then
        printf '%s\n' "guard accepted planted image $name" >&2
        exit 1
    fi
    case "$output" in
        *'native package staging contains test inputs'*) ;;
        *)
            printf '%s\n' "guard rejected $name for the wrong reason: $output" >&2
            exit 1
            ;;
    esac
}

expect_rejection collision-firmware.bin
expect_rejection collision.rom
expect_rejection collision-glyphs.bin
expect_rejection docking-beacon.bin
expect_rejection docking-beacon-shim.bin
expect_rejection oddytwo_emit_docking_beacon

printf '%s\n' 'native_stage_guard_selftest: PASS clean=pass collision=rejected docking=rejected'
