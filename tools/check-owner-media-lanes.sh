#!/bin/sh
# Prove the owner-media lanes report not run and stay out of CI.
#
# Modes:
#   --not-run-only   (default) drive all three owner-media runners against an
#                    absent media tuple, assert each writes a local-only
#                    not-run report with ci_claim false, then prove none of the
#                    runner names appears in the required CTest inventory or in
#                    any workflow.
#   --with-media     repeat proof: run the native play lane once (its play_run
#                    writes and compares the byte-identical report pair) and the
#                    libretro smoke twice into fresh directories, then compare
#                    the twelve deterministic identity/configuration fields.
#                    Every write stays under the output root (ignored .local/).
#
# Options:
#   --media <dir>       absent media directory the runners are pointed at
#                       (default: a fresh path inside the temporary workspace)
#   --inventory <path>  canonical required set (default: tools/check-inventory.cmake)
#   --workflows <dir>   workflow directory (default: .github/workflows)
#   --binary <path>     census executable (default: build/dev/oddytwo_census)
#   --output-root <dir> repeat evidence root
#                       (default: .local/verification/owner-media-lanes)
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
binary=build/dev/oddytwo_census
output_root=$root/.local/verification/owner-media-lanes

usage() {
    printf 'Usage: %s [--not-run-only | --with-media] [--media <dir>] [--inventory <path>] [--workflows <dir>] [--binary <path>] [--output-root <dir>]\n' "$0" >&2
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
        --binary) [ "$#" -ge 2 ] || usage; binary=$2; shift 2 ;;
        --output-root) [ "$#" -ge 2 ] || usage; output_root=$2; shift 2 ;;
        *) usage ;;
    esac
done

# sha256_of prints the lowercase hexadecimal SHA-256 of one file, matching the
# runners' helper so the repeat evidence uses the same digest tooling.
sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum -- "$1" | awk '{print $1}'
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 -- "$1" | awk '{print $1}'
    else
        fail digest-tool 'neither sha256sum nor shasum is available'
    fi
}

# extract_field prints the raw JSON value token for a top-level field in the
# libretro smoke's multi-line fixed-order summary.json. It is the project's
# existing awk extractor: find the key, drop the prefix through the colon, drop
# trailing whitespace and an optional comma, then print the token.
extract_field() {
    file=$1
    field=$2
    awk -v key="\"$field\":" '
        index($0, key) {
            text = $0
            sub(/^[^:]*:[ \t]*/, "", text)
            sub(/[ \t]*,?$/, "", text)
            print text
            exit
        }
    ' "$file"
}

# with_media_run proves a second owner-media run reproduces the first. The
# native lane relies on tools/run-play.sh play_run, which writes play.json and
# play-repeat.json and fails with assert-repeat unless their digests match; this
# gate does not re-implement that comparison. The libretro smoke is run twice
# and compared only on the twelve deterministic identity/configuration fields;
# the six wall-clock observations are never compared, and core_sha256 is only
# asserted non-null because a container build is not byte-reproducible.
with_media_run() {
    [ -n "$media" ] || media=${ODDYTWO_STOCK_DIR:-$root/.local/stock}
    case "$binary" in
        /*) ;;
        *) binary=$(pwd)/$binary ;;
    esac

    [ -f "$media/o2rom.bin" ] && [ -f "$media/charset_i8244.bin" ] &&
        [ -f "$media/o2_30.bin" ] ||
        fail media-absent "owner media tuple is absent under $media (o2rom.bin, charset_i8244.bin, o2_30.bin)"
    [ -x "$binary" ] ||
        fail binary-missing "$binary is not executable"
    command -v docker >/dev/null 2>&1 && docker info >/dev/null 2>&1 ||
        fail docker-missing 'Docker is unavailable'

    # Rebuild the census binary so the evidence matches the current source.
    cmake -S "$root" -B "$root/build/dev" -DBUILD_TESTING=ON \
        -DCMAKE_BUILD_TYPE=Release >/dev/null ||
        fail rebuild-configure 'cmake configure of build/dev failed'
    cmake --build "$root/build/dev" --parallel >/dev/null ||
        fail rebuild-build 'cmake build of build/dev failed'

    mkdir -p "$output_root"
    # Remove only the two libretro run directories this gate is about to
    # rewrite; leave any other prior evidence untouched.
    rm -rf -- "$output_root/libretro-run1" "$output_root/libretro-run2"

    # Native lane: play_run writes and compares the byte-identical report pair.
    if ! play_output=$(sh "$root/tools/run-play.sh" --binary "$binary" \
        --media "$media" --script play --output-dir "$output_root/play" 2>&1); then
        printf '%s\n' "$play_output" >&2
        fail native-play-exit 'the native play lane did not exit 0'
    fi
    printf '%s\n' "$play_output" | grep -q 'repeat identical' ||
        fail native-play-repeat 'the native play output lacks the repeat identical phrase'
    play_report=$output_root/play/play.json
    [ -f "$play_report" ] ||
        fail native-play-report "the native play lane wrote no report at $play_report"
    play_digest=$(sha256_of "$play_report")

    # libretro lane: two runs into fresh directories.
    if ! libretro1_output=$(sh "$root/tools/run-libretro-stock-smoke.sh" \
        --media "$media" --output-dir "$output_root/libretro-run1" 2>&1); then
        printf '%s\n' "$libretro1_output" >&2
        fail libretro-run1-exit 'libretro run 1 did not exit 0'
    fi
    if ! libretro2_output=$(sh "$root/tools/run-libretro-stock-smoke.sh" \
        --media "$media" --output-dir "$output_root/libretro-run2" 2>&1); then
        printf '%s\n' "$libretro2_output" >&2
        fail libretro-run2-exit 'libretro run 2 did not exit 0'
    fi

    summary1=$output_root/libretro-run1/summary.json
    summary2=$output_root/libretro-run2/summary.json
    [ -f "$summary1" ] || fail libretro-run1-summary "libretro run 1 wrote no $summary1"
    [ -f "$summary2" ] || fail libretro-run2-summary "libretro run 2 wrote no $summary2"

    # core_sha256 proves the core built and ran in both runs, but a container
    # build is not byte-reproducible, so it is asserted non-null, not compared.
    for run in libretro-run1 libretro-run2; do
        core=$(extract_field "$output_root/$run/summary.json" core_sha256)
        [ -n "$core" ] && [ "$core" != null ] ||
            fail "$run-core-sha256" "$run summary has no non-null core_sha256"
    done

    # Exactly the twelve deterministic identity/configuration fields. The six
    # wall-clock observations (cart_transition_frame, movement_observed,
    # ship_x_min, ship_x_max, frame_region_changed, changed_block_count) are
    # deliberately absent so a valid repeat cannot fail on timing.
    deterministic_fields='schema status scope ci_claim bios_sha256 charset_sha256 cart_sha256 max_frames retroarch_version menu_frames score_delta_status score_delta_reason'
    for field in $deterministic_fields; do
        first=$(extract_field "$summary1" "$field")
        second=$(extract_field "$summary2" "$field")
        [ "$first" = "$second" ] ||
            fail deterministic-field-differs \
                "$field differs between libretro runs: run1=$first run2=$second"
    done

    printf 'owner-media-lanes: PASS — native play repeat identical (report sha256 %s); libretro repeat matches twelve deterministic fields: %s\n' \
        "$play_digest" "$deterministic_fields"
}

# Only --not-run-only continues past this point. The repeat proof needs owner
# media and Docker, so it runs and returns in its own branch.
if [ "$mode" = --with-media ]; then
    with_media_run
    exit 0
fi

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
