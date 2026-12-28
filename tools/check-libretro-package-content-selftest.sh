#!/bin/sh
# Prove the libretro package content check is not vacuous, and likewise the
# overlay log check the smoke recorders use.
#
# A copy of the tracked inputs must pass. Each planted change is applied alone
# to a fresh copy, must really alter its file, and must be rejected with its
# named cause. The log check gets a passing log and one log for each cause.
set -eu

here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH='' cd -- "$here/.." && pwd)
check="$here/check-libretro-package-content.sh"
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT

overlay=packaging/libretro/oddytwo-preview.cfg
systems=packaging/libretro/es_systems.xml
info=src/libretro/oddytwo_libretro.info
readme=docs/steam-deck.md
core=src/libretro/core.c
digests=tools/protected-media.sha256
inputs="$overlay $systems $info $readme $core $digests"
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

# rejected_by <reporting name> <cause> <command ...>
rejected_by() {
    reporter=$1
    cause=$2
    shift 2
    output=$("$@" 2>&1) && status=0 || status=$?
    if [ "$status" -eq 0 ]; then
        printf '%s\n' "selftest expected rejection ($cause) but the check passed" >&2
        exit 1
    fi
    case "$output" in
        *"$reporter: $cause: "*) ;;
        *)
            printf '%s\n' "selftest rejection ($cause) had the wrong cause: $output" >&2
            exit 1
            ;;
    esac
}

expect_rejection() {
    rejected_by libretro_package_content "$1" sh "$check" "$tree"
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

# reworded <cause> <file> <phrase> <replacement>: the phrase may be wrapped.
reworded() {
    new_case
    python3 -I - "$valid/$2" "$tree/$2" "$3" "$4" <<'PY'
import re
import sys

source, target, phrase, replacement = sys.argv[1:]
pattern = r"\s+".join(map(re.escape, phrase.split()))
with open(source, encoding="utf-8") as original:
    text = original.read()
with open(target, "w", encoding="utf-8") as changed:
    changed.write(re.sub(pattern, lambda _: replacement, text))
PY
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

edited readme-digest "$readme" 's/cb5a1ab5/00000000/g'
reworded readme-failure-line "$readme" \
    'owner BIOS does not match the admitted NTSC revision' 'the BIOS is wrong'
edited readme-failure-line "$core" \
    's/refuse("expected a 2048-byte cartridge")/refuse("wrong size")/'
edited readme-digest "$readme" \
    's/  o2rom\.bin$/  @@/;s/  charset_i8244\.bin$/  o2rom.bin/;s/  @@$/  charset_i8244.bin/'
edited readme-digest "$digests" 's/ntsc-bios-1k$/renamed/'
# Each control goes from the Controls section only; its words stay elsewhere.
edited readme-controls "$readme" '/^| L3+R3/d'
edited readme-controls "$readme" '/^- \*\*Restart\*\*/d'
edited readme-controls "$readme" 's/^- \*\*Close Content\*\*/- Closing the game/'
edited readme-quit-path "$readme" 's/\*\*Main Menu\*\*/the main screen/'
edited readme-quit-path "$readme" 's/\*\*Quit\*\* (called/**Leave** (called/'
reworded readme-quit-path "$readme" '**Quit RetroArch**' 'the older entry'
edited readme-launch "$readme" \
    's|"$core_dir/oddytwo-preview\.cfg"|"$core_dir/missing.cfg"|'
appended readme-stale-install "$readme" '@ODDYTWO_CORES@'
reworded readme-deck-status "$readme" \
    'not yet observed on a Steam Deck' 'observed on a Steam Deck'
# Drop the ES-DE item from the unobserved section and nowhere else.
new_case
awk '
    /^## / { inside = ($0 == "## Not yet observed on a Steam Deck") }
    !(inside && /ES-DE/)' "$valid/$readme" > "$tree/$readme"
require_altered readme-not-observed "$readme"
expect_rejection readme-not-observed

new_case
rm "${tree:?}/${info:?}"
expect_rejection missing-input

# The overlay log check, on the lines RetroArch 1.14.0 writes.
log="$scratch/retroarch.log"
appended_line='[INFO] [Config]: Appending config: "/x/overlay.cfg".'
failed_line='[ERROR] [Config]: Failed to append config: "/x/overlay.cfg".'

# log_rejected <cause> <log file>
log_rejected() {
    planted=$((planted + 1))
    rejected_by libretro_overlay_log "$1" \
        sh "$here/check-libretro-overlay-log.sh" "$2" /x/overlay.cfg
}

printf '%s\n' "$appended_line" > "$log"
sh "$here/check-libretro-overlay-log.sh" "$log" /x/overlay.cfg > /dev/null
printf '%s\n' "$appended_line" "$failed_line" > "$log"
log_rejected overlay-append-failed "$log"
printf '%s\n' '[INFO] [Config]: Looking for config in: "/x".' > "$log"
log_rejected overlay-not-appended "$log"
log_rejected missing-log "$scratch/absent.log"

printf '%s\n' "libretro_package_content_selftest: PASS valid=pass rejected=$planted"
