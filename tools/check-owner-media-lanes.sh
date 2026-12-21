#!/bin/sh
# Prove the owner-media lanes report not run and stay out of CI.
#
# Modes:
#   --not-run-only   (default, and the only mode implemented here) drive all
#                    three owner-media runners against an absent media tuple,
#                    assert each writes a local-only not-run report with
#                    ci_claim false, then prove none of the runner names appears
#                    in the required CTest inventory or in any workflow.
#   --with-media     reserved for the repeat proof in Plan 22-03; rejected here
#                    with a named not-implemented cause.
#
# Options:
#   --media <dir>       absent media directory the runners are pointed at
#                       (default: a fresh path inside the temporary workspace)
#   --inventory <path>  canonical required set (default: tools/check-inventory.cmake)
#   --workflows <dir>   workflow directory (default: .github/workflows)
#
# The inventory and workflow paths are overridable so the separation scan can
# be proven against a planted fixture without touching the repository. An
# absent media tuple is never reported as a pass and never as CI evidence.
#
# Exit status is 0 when every assertion passes, 1 on a named refusal, and 2 on
# a usage error.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
mode=--not-run-only
media=
inventory=$root/tools/check-inventory.cmake
workflows=$root/.github/workflows

usage() {
    printf 'Usage: %s [--not-run-only | --with-media] [--media <dir>] [--inventory <path>] [--workflows <dir>]\n' "$0" >&2
    exit 2
}

fail() {
    printf 'owner-media-lanes: %s: %s\n' "$1" "$2" >&2
    exit 1
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --not-run-only) mode=--not-run-only; shift ;;
        --with-media) mode=--with-media; shift ;;
        --media) [ "$#" -ge 2 ] || usage; media=$2; shift 2 ;;
        --inventory) [ "$#" -ge 2 ] || usage; inventory=$2; shift 2 ;;
        --workflows) [ "$#" -ge 2 ] || usage; workflows=$2; shift 2 ;;
        *) usage ;;
    esac
done

# Only --not-run-only is implemented in this plan. The repeat proof lands in
# Plan 22-03; a named refusal keeps the reserved mode from silently passing.
[ "$mode" = --with-media ] &&
    fail with-media-not-implemented 'the repeat proof lands in Plan 22-03; only --not-run-only is implemented'

work=$(mktemp -d "${TMPDIR:-/tmp}/oddytwo-owner-media-lanes.XXXXXX") ||
    fail workspace-unavailable 'could not create a temporary workspace'
trap 'rm -rf -- "$work"' EXIT HUP INT TERM
[ -n "$media" ] || media=$work/absent-media

# json_value prints the raw value token for a top-level field in a single-line
# fixed-order report, including its surrounding quotes when the value is a
# string. Missing fields print nothing. This mirrors the project's awk -v
# key= extractor; the not-run reports are one line, so the value is cut at the
# next comma (these reports carry no nested commas) and any closing brace.
json_value() {
    file=$1
    field=$2
    awk -v key="\"$field\":" '
        {
            rest = $0
            while ((at = index(rest, key)) > 0) {
                rest = substr(rest, at + length(key))
                sub(/^[ \t]*/, "", rest)
                cut = index(rest, ",")
                if (cut > 0) value = substr(rest, 1, cut - 1)
                else value = rest
                sub(/[ \t]*}$/, "", value)
                sub(/[ \t]*$/, "", value)
                print value
                exit
            }
        }
    ' "$file"
}

# run_lane drives one runner against the absent media tuple and asserts it
# exits 0 and prints the exact not-run line. Any non-zero exit, including a
# demand for a binary, is a refusal: an absent tuple must never run the lane.
run_lane() {
    name=$1
    shift
    if ! output=$(sh "$@" 2>&1); then
        fail "$name-not-run-exit" "$name did not exit 0 for an absent media tuple"
    fi
    if ! printf '%s\n' "$output" | grep -qx -- 'not run — owner media absent'; then
        fail "$name-not-run-line" "$name did not print the exact not-run line"
    fi
}

# assert_not_run_report proves the four-field not-run contract: status not run
# — owner media absent, scope local-only and ci_claim false. A missing field or
# a wrong value names the runner and the field in the cause.
assert_not_run_report() {
    name=$1
    file=$2
    [ -f "$file" ] || fail "$name-not-run-report" "$name wrote no not-run report at $file"
    status=$(json_value "$file" status)
    [ "$status" = '"not run — owner media absent"' ] ||
        fail "$name-not-run-status" "$name status is '${status:-missing}' in $file"
    scope=$(json_value "$file" scope)
    [ "$scope" = '"local-only"' ] ||
        fail "$name-not-run-scope" "$name scope is '${scope:-missing}' in $file"
    claim=$(json_value "$file" ci_claim)
    [ "$claim" = false ] ||
        fail "$name-not-run-ci-claim" "$name ci_claim is '${claim:-missing}' in $file"
}

run_lane play "$root/tools/run-play.sh" \
    --media "$media" --output-dir "$work/play"
run_lane census "$root/tools/run-census.sh" \
    --media "$media" --output "$work/census/report.json"
run_lane libretro "$root/tools/run-libretro-stock-smoke.sh" \
    --media "$media" --output-dir "$work/libretro"

assert_not_run_report play "$work/play/not-run.json"
assert_not_run_report census "$work/census/report.json"
assert_not_run_report libretro "$work/libretro/not-run.json"

# The canonical required set must never name an owner-media runner. The
# required inventory rejects skips, so a registered runner would break a clean
# checkout.
[ -f "$inventory" ] || fail inventory-missing "$inventory"
inventory_leaks=$(grep -nE 'run-play|run-census|run-libretro-stock-smoke' "$inventory" || true)
if [ -n "$inventory_leaks" ]; then
    printf '%s\n' "$inventory_leaks" >&2
    fail inventory-leak "$inventory registers an owner-media runner"
fi
# census_selftest is the only required census control. Asserting it stays in the
# inventory keeps the separation check from passing against an emptied set.
grep -q 'census_selftest' "$inventory" ||
    fail inventory-control-missing "census_selftest is absent from $inventory"

# No workflow may invoke an owner-media runner; CI must stay green without
# owner media, and only the --not-run-only gate is CI-safe.
[ -d "$workflows" ] || fail workflows-missing "$workflows"
workflow_leaks=$(grep -rnE 'run-play|run-census|run-libretro-stock-smoke' "$workflows" || true)
if [ -n "$workflow_leaks" ]; then
    printf '%s\n' "$workflow_leaks" >&2
    fail workflow-leak "$workflows references an owner-media runner"
fi

printf 'owner-media-lanes: PASS — play, census and libretro report not run with scope local-only and ci_claim false; all three stay out of %s and %s; census_selftest remains required\n' \
    "$inventory" "$workflows"
