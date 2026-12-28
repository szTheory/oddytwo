#!/bin/sh
# Prove the libretro package content check is not vacuous.
#
# A copy of the tracked inputs must pass. Each planted change is applied alone
# to a fresh copy, must really alter its file, and must be rejected with its
# named cause.
set -eu

here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH='' cd -- "$here/.." && pwd)
check="$here/check-libretro-package-content.sh"
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT

overlay=packaging/libretro/oddytwo-preview.cfg
systems=packaging/libretro/es_systems.xml
info=src/libretro/oddytwo_libretro.info
inputs="$overlay $systems $info"
planted=0

make_copy() {
    for input in $inputs; do
        mkdir -p "$1/$(dirname -- "$input")"
        cp "$root/$input" "$1/$input"
    done
}

new_case() {
    planted=$((planted + 1))
    tree="$scratch/case-$planted"
    make_copy "$tree"
}

expect_rejection() {
    cause=$1
    output=$(sh "$check" "$tree" 2>&1) && status=0 || status=$?
    if [ "$status" -eq 0 ]; then
        printf '%s\n' "selftest expected rejection ($cause) but the check passed" >&2
        exit 1
    fi
    case "$output" in
        *"libretro_package_content: $cause: "*) ;;
        *)
            printf '%s\n' "selftest rejection ($cause) had the wrong cause: $output" >&2
            exit 1
            ;;
    esac
}

require_altered() {
    if cmp -s "$valid/$2" "$tree/$2"; then
        printf '%s\n' "selftest change for $1 did not alter $2" >&2
        exit 1
    fi
}

# edited <cause> <file> <sed script>
edited() {
    new_case
    sed "$3" "$valid/$2" > "$tree/$2"
    require_altered "$1" "$2"
    expect_rejection "$1"
}

# appended <cause> <file> <line>
appended() {
    new_case
    printf '%s\n' "$3" >> "$tree/$2"
    require_altered "$1" "$2"
    expect_rejection "$1"
}

valid="$scratch/valid"
make_copy "$valid"
sh "$check" "$valid" > /dev/null

edited menu-combo "$overlay" 's/gamepad_combo = "2"/gamepad_combo = "4"/'
edited quit-on-close "$overlay" 's/close_content = "2"/close_content = "1"/'
edited config-save "$overlay" 's/save_on_exit = "false"/save_on_exit = "true"/'
appended core-path-override "$overlay" 'libretro_info_path = "cores"'
appended unexpected-setting "$overlay" 'input_player1_start = "nul"'
appended unexpected-setting "$overlay" '#include "other.cfg"'
edited es-xml "$systems" 's|</systemList>||'
edited es-load-exclusive "$systems" 's|<systemList>|<loadExclusive/><systemList>|'
edited es-overrides-bundled "$systems" \
    's|<name>odyssey2_oddytwo_preview</name>|<name>odyssey2</name>|'
edited es-extensions "$systems" 's| .ROM</extension>| .ROM .zip</extension>|'
edited es-command "$systems" 's| %ROM%</command>|</command>|'
edited info-firmware "$info" 's/^firmware1_opt = "true"/firmware1_opt = "false"/'

new_case
rm "$tree/$info"
expect_rejection missing-input

printf '%s\n' "libretro_package_content_selftest: PASS valid=pass rejected=$planted"
