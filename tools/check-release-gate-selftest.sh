#!/bin/sh
# Prove the exact-tag release gate rejects every unqualified state.
#
# A single completed successful tag run with ci-gate and macOS success must
# pass. Zero runs, two runs, an unfinished run past the deadline, a failed
# conclusion, a skipped macOS job, a missing ci-gate job, a malformed tag and an
# unresolvable tag must each fail with their named cause. A run that belongs to
# main is never accepted as the tag's qualification.
#
# A stub gh on PATH supplies raw run rows and emulates the checker's
# headBranch/workflowName selection; --timeout-seconds 0 --poll-seconds 0 keeps
# the rejection cases from waiting.
set -eu

here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
check="$here/check-release-gate.sh"
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT

bin="$scratch/bin"
mkdir -p "$bin"

cat > "$bin/gh" <<'STUB'
#!/bin/sh
set -eu
: "${GH_FIXTURE:?GH_FIXTURE must point at the fixture directory}"
tab=$(printf '\t')
case "${1:-}" in
    api)
        cat "$GH_FIXTURE/sha"
        ;;
    run)
        case "${2:-}" in
            list)
                # The checker passes its jq selector as the last argument.
                # Extract the selected tag and apply the same headBranch and
                # workflowName filter the real gh --jq would apply. Rows are
                # id, workflowName, headBranch, status, conclusion.
                selector=
                for arg in "$@"; do
                    selector=$arg
                done
                tag=$(printf '%s\n' "$selector" |
                    sed -n 's/.*headBranch=="\([^"]*\)".*/\1/p')
                awk -F "$tab" -v tag="$tag" \
                    '$2=="CI" && $3==tag { print $1"\t"$4"\t"$5 }' \
                    "$GH_FIXTURE/runs"
                ;;
            view)
                cat "$GH_FIXTURE/jobs"
                ;;
            *)
                exit 1
                ;;
        esac
        ;;
    *)
        exit 1
        ;;
esac
STUB
chmod +x "$bin/gh"

fixture() {
    dir="$scratch/$1"
    mkdir -p "$dir"
    printf 'abc123\n' > "$dir/sha"
    : > "$dir/runs"
    : > "$dir/jobs"
    printf '%s\n' "$dir"
}

run_check() {
    fixture_dir=$1
    shift
    PATH="$bin:$PATH" GH_FIXTURE="$fixture_dir" sh "$check" "$@"
}

expect_ok() {
    label=$1
    fixture_dir=$2
    shift 2
    if run_check "$fixture_dir" "$@" >"$scratch/out" 2>&1; then
        if grep -q 'release-gate: ok:' "$scratch/out"; then
            printf 'ok   %-16s (pass)\n' "$label"
            return 0
        fi
        printf 'FAIL %-16s passed without the ok line\n' "$label" >&2
        exit 1
    fi
    printf 'FAIL %-16s wanted success: %s\n' "$label" "$(cat "$scratch/out")" >&2
    exit 1
}

expect_fail() {
    label=$1
    cause=$2
    fixture_dir=$3
    shift 3
    status=0
    run_check "$fixture_dir" "$@" >"$scratch/out" 2>&1 || status=$?
    if [ "$status" -eq 0 ]; then
        printf 'FAIL %-16s wanted failure (%s)\n' "$label" "$cause" >&2
        exit 1
    fi
    if ! grep -q "$cause" "$scratch/out"; then
        printf 'FAIL %-16s had the wrong cause (%s): %s\n' \
            "$label" "$cause" "$(cat "$scratch/out")" >&2
        exit 1
    fi
    printf 'ok   %-16s (fail: %s)\n' "$label" "$cause"
}

# Raw run rows: databaseId, workflowName, headBranch, status, conclusion.
ok_fix=$(fixture ok)
printf '42\tCI\tv0.9.0-alpha.2\tcompleted\tsuccess\n' > "$ok_fix/runs"
printf 'ci-gate\tsuccess\nmacOS full qualification\tsuccess\nLinux x86-64\tsuccess\n' \
    > "$ok_fix/jobs"

missing_fix=$(fixture missing)

ambiguous_fix=$(fixture ambiguous)
printf '42\tCI\tv0.9.0-alpha.2\tcompleted\tsuccess\n43\tCI\tv0.9.0-alpha.2\tcompleted\tsuccess\n' \
    > "$ambiguous_fix/runs"

timeout_fix=$(fixture timeout)
printf '42\tCI\tv0.9.0-alpha.2\tin_progress\t\n' > "$timeout_fix/runs"

failed_fix=$(fixture failed)
printf '42\tCI\tv0.9.0-alpha.2\tcompleted\tfailure\n' > "$failed_fix/runs"

macos_fix=$(fixture macos)
printf '42\tCI\tv0.9.0-alpha.2\tcompleted\tsuccess\n' > "$macos_fix/runs"
printf 'ci-gate\tsuccess\nmacOS full qualification\tskipped\n' > "$macos_fix/jobs"

gate_missing_fix=$(fixture gate-missing)
printf '42\tCI\tv0.9.0-alpha.2\tcompleted\tsuccess\n' > "$gate_missing_fix/runs"
printf 'Linux x86-64\tsuccess\nmacOS full qualification\tsuccess\n' \
    > "$gate_missing_fix/jobs"

main_fix=$(fixture main)
printf '99\tCI\tmain\tcompleted\tsuccess\n' > "$main_fix/runs"
printf 'ci-gate\tsuccess\nmacOS full qualification\tskipped\n' > "$main_fix/jobs"

resolve_fix=$(fixture resolve)
: > "$resolve_fix/sha"

expect_ok success "$ok_fix" \
    --repo owner/repo --tag v0.9.0-alpha.2 --timeout-seconds 0 --poll-seconds 0
expect_fail missing tag-ci-run-missing "$missing_fix" \
    --repo owner/repo --tag v0.9.0-alpha.2 --timeout-seconds 0 --poll-seconds 0
expect_fail ambiguous tag-ci-run-ambiguous "$ambiguous_fix" \
    --repo owner/repo --tag v0.9.0-alpha.2 --timeout-seconds 0 --poll-seconds 0
expect_fail timeout tag-ci-run-timeout "$timeout_fix" \
    --repo owner/repo --tag v0.9.0-alpha.2 --timeout-seconds 0 --poll-seconds 0
expect_fail failed tag-ci-run-failed "$failed_fix" \
    --repo owner/repo --tag v0.9.0-alpha.2 --timeout-seconds 0 --poll-seconds 0
expect_fail macos-skipped tag-ci-macos-failed "$macos_fix" \
    --repo owner/repo --tag v0.9.0-alpha.2 --timeout-seconds 0 --poll-seconds 0
expect_fail ci-gate-missing tag-ci-gate-failed "$gate_missing_fix" \
    --repo owner/repo --tag v0.9.0-alpha.2 --timeout-seconds 0 --poll-seconds 0
expect_fail main-only tag-ci-run-missing "$main_fix" \
    --repo owner/repo --tag v0.9.0-alpha.2 --timeout-seconds 0 --poll-seconds 0
expect_fail bad-tag tag-format "$ok_fix" \
    --repo owner/repo --tag 0.9.0-alpha.2 --timeout-seconds 0 --poll-seconds 0
expect_fail resolve-failed tag-resolve-failed "$resolve_fix" \
    --repo owner/repo --tag v0.9.0-alpha.2 --timeout-seconds 0 --poll-seconds 0

status=0
PATH="$bin:$PATH" GH_FIXTURE="$ok_fix" sh "$check" >"$scratch/out" 2>&1 || status=$?
if [ "$status" -ne 2 ] || ! grep -q 'Usage:' "$scratch/out"; then
    printf 'FAIL %-16s expected exit 2 with a usage line (status %s): %s\n' \
        usage "$status" "$(cat "$scratch/out")" >&2
    exit 1
fi
printf 'ok   %-16s (fail: usage)\n' usage

printf '%s\n' 'release_gate_selftest: PASS success=pass missing=rejected ambiguous=rejected timeout=rejected failed=rejected macos-skipped=rejected ci-gate-missing=rejected main-only=rejected resolve-failed=rejected usage=rejected'
