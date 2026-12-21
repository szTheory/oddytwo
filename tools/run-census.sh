#!/bin/sh
# Run the headless stock-route census against owner media.
#
# Owner media lives outside tracked files (ignored .local/stock/ by default).
# When the media directory or any of the three files is absent, this script
# writes an explicit local-only not-run report and exits 0. An absent tuple is
# never reported as a pass and never as CI evidence. It is never a required
# CTest case; only the synthetic census_selftest control is required.
set -eu

usage() {
    printf 'Usage: %s [--media <dir>] [--bios <path>] [--cart <path>] [--charset <path>] [--binary <path>] [--output <path>] [--frames N] [--work-limit N]\n' "$0" >&2
    exit 2
}

fail() {
    cause=$1
    shift
    printf 'run-census: %s: %s\n' "$cause" "$*" >&2
    exit 1
}

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
media=${ODDYTWO_STOCK_DIR:-$root/.local/stock}
bios=
cart=
charset=
binary=
output=$root/.local/census/report.json
frames=
work_limit=

while [ "$#" -gt 0 ]; do
    case "$1" in
        --media) [ "$#" -ge 2 ] || usage; media=$2; shift 2 ;;
        --bios) [ "$#" -ge 2 ] || usage; bios=$2; shift 2 ;;
        --cart) [ "$#" -ge 2 ] || usage; cart=$2; shift 2 ;;
        --charset) [ "$#" -ge 2 ] || usage; charset=$2; shift 2 ;;
        --binary) [ "$#" -ge 2 ] || usage; binary=$2; shift 2 ;;
        --output) [ "$#" -ge 2 ] || usage; output=$2; shift 2 ;;
        --frames) [ "$#" -ge 2 ] || usage; frames=$2; shift 2 ;;
        --work-limit) [ "$#" -ge 2 ] || usage; work_limit=$2; shift 2 ;;
        *) usage ;;
    esac
done

[ -n "$bios" ] || bios=$media/o2rom.bin
[ -n "$cart" ] || cart=$media/o2_30.bin
[ -n "$charset" ] || charset=$media/charset_i8244.bin

if [ ! -d "$media" ] || [ ! -f "$bios" ] || [ ! -f "$cart" ] || [ ! -f "$charset" ]; then
    mkdir -p "$(dirname -- "$output")"
    printf '{"schema": "oddytwo-stock-census-v1", "status": "not run — owner media absent", "scope": "local-only", "ci_claim": false}\n' >"$output"
    printf '%s\n' 'not run — owner media absent'
    exit 0
fi

[ -n "$binary" ] || fail binary-required 'the runner has no default census executable; pass --binary'

sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum -- "$1" | awk '{print $1}'
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 -- "$1" | awk '{print $1}'
    else
        fail digest-tool 'neither sha256sum nor shasum is available'
    fi
}

digest_for() {
    file=$1
    base=$(basename -- "$file")
    if [ -f "$media/SHA256SUMS" ]; then
        value=$(awk -v name="$base" '
            {
                candidate = $2
                sub(/^\*/, "", candidate)
                if (candidate == name) { print $1; exit }
            }
        ' "$media/SHA256SUMS")
        if [ -n "$value" ]; then
            printf '%s\n' "$value"
            return 0
        fi
    fi
    sha256_of "$file"
}

bios_digest=$(digest_for "$bios")
cart_digest=$(digest_for "$cart")
charset_digest=$(digest_for "$charset")

mkdir -p "$(dirname -- "$output")"
stage=$(mktemp "${TMPDIR:-/tmp}/oddytwo-census.XXXXXX")
trap 'rm -f -- "$stage"' EXIT

set -- "$binary" --bios "$bios" --cart "$cart" --charset "$charset" \
    --bios-digest "$bios_digest" --cart-digest "$cart_digest" \
    --charset-digest "$charset_digest" --output "$stage"
[ -z "$frames" ] || set -- "$@" --frames "$frames"
[ -z "$work_limit" ] || set -- "$@" --work-limit "$work_limit"

"$@"
mv -- "$stage" "$output"
trap - EXIT
printf '%s\n' "census report: $output"
