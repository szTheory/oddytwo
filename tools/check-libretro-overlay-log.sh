#!/bin/sh
# Fail closed unless a RetroArch 1.14.0 log shows that an appended config was
# applied. RetroArch logs "Appending config" whether or not the append works and
# then "Failed to append config" when it does not, so the first line alone only
# shows that the flag was passed. Both smoke recorders use this check.
set -eu

if [ "$#" -ne 2 ]; then
    printf '%s\n' "Usage: $0 <RetroArch log> <appended config path>" >&2
    exit 2
fi
log=$1
config=$2

fail() {
    printf '%s\n' "libretro_overlay_log: $1: $2" >&2
    exit 1
}

[ -f "$log" ] && [ -r "$log" ] || fail missing-log "$log"
grep -F "[Config]: Appending config: \"$config\"." "$log" ||
    fail overlay-not-appended "$config"
if grep -F "[Config]: Failed to append config: \"$config\"." "$log" >&2; then
    fail overlay-append-failed "$config"
fi
