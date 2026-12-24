#!/bin/sh
# Prove the milestone-close check rejects every planted failure.
#
# A valid fixture must pass, and each planted failure must be rejected with its
# named cause. The stub gh in a scratch bin keeps the self-test offline.
set -eu

here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
check="$here/check-milestone-close.sh"
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
mkdir -p "$scratch/bin"

TAG=v0.9.0-alpha.2
REPO=szTheory/oddytwo
native="oddytwo-$TAG-linux-x86_64-native.tar.gz"
libretro="oddytwo-$TAG-linux-x86_64-libretro.tar.gz"
libretro_sha="$libretro.sha256"

cat > "$scratch/bin/gh" <<'STUB'
#!/bin/sh
# Offline gh fixture. STUB_DATA names a directory of canned query results.
data=${STUB_DATA:?}

state() {
    [ -f "$data/$1" ] || return 1
    cat "$data/$1"
}

case "$1" in
    auth)
        if [ -f "$data/auth-fail" ]; then
            printf 'not logged in\n' >&2
            exit 1
        fi
        exit 0
        ;;
    api)
        path=$2
        case "$path" in
            */compare/*) state compare.status ;;
            */commits/main) state main.sha ;;
            */commits/*) state tag.sha ;;
            *) exit 1 ;;
        esac
        ;;
    run)
        case "$2" in
            list)
                commit=
                prev=
                for arg in "$@"; do
                    if [ "$prev" = "--commit" ]; then
                        commit=$arg
                    fi
                    prev=$arg
                done
                if [ "$commit" = "$(state main.sha)" ]; then
                    state main-runs.tsv
                else
                    state tag-runs.tsv
                fi
                ;;
            view)
                if [ "$3" = 100 ]; then
                    state main-jobs.tsv
                else
                    state tag-jobs.tsv
                fi
                ;;
            *) exit 1 ;;
        esac
        ;;
    release)
        case "$2" in
            view)
                state release.tsv
                ;;
            download)
                dir=
                prev=
                for arg in "$@"; do
                    if [ "$prev" = "--dir" ]; then
                        dir=$arg
                    fi
                    prev=$arg
                done
                [ -n "$dir" ] || exit 1
                cp "$data"/assets/* "$dir"/
                ;;
            *) exit 1 ;;
        esac
        ;;
    attestation)
        if [ "$2" != verify ]; then
            exit 1
        fi
        for arg in "$@"; do
            if [ "$arg" = "--help" ]; then
                printf -- '--repo --source-ref --source-digest --signer-workflow\n'
                exit 0
            fi
        done
        target=$3
        name=$(basename "$target")
        if [ -f "$data/attest-missing" ] && grep -qx "$name" "$data/attest-missing"; then
            printf 'no attestations found\n' >&2
            exit 1
        fi
        if [ -f "$data/attest-inconclusive" ] && grep -qx "$name" "$data/attest-inconclusive"; then
            printf 'network error: connection reset\n' >&2
            exit 1
        fi
        if [ -f "$data/attest-false-negative" ]; then
            exit 0
        fi
        first=$(od -An -tu1 -N1 "$target" | tr -d ' \n')
        if [ "$first" = 0 ]; then
            printf 'no attestations found\n' >&2
            exit 1
        fi
        exit 0
        ;;
    *) exit 1 ;;
esac
STUB
chmod +x "$scratch/bin/gh"

digest() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | cut -d' ' -f1
    else
        shasum -a 256 "$1" | cut -d' ' -f1
    fi
}

make_case() {
    case_dir="$scratch/case-$1"
    mkdir -p "$case_dir/assets"
    printf 'main-sha-111\n' > "$case_dir/main.sha"
    printf 'tag-sha-222\n' > "$case_dir/tag.sha"
    printf 'identical\n' > "$case_dir/compare.status"
    printf '100\tcompleted\tsuccess\n' > "$case_dir/main-runs.tsv"
    printf '200\tcompleted\tsuccess\n' > "$case_dir/tag-runs.tsv"
    printf 'ci-gate\tsuccess\nmacOS full qualification\tskipped\n' > "$case_dir/main-jobs.tsv"
    printf 'ci-gate\tsuccess\nmacOS full qualification\tsuccess\n' > "$case_dir/tag-jobs.tsv"

    assets="$case_dir/assets"
    printf 'native archive bytes\n' > "$assets/$native"
    printf 'libretro archive bytes\n' > "$assets/$libretro"
    printf '%s  %s\n' "$(digest "$assets/$libretro")" "$libretro" > "$assets/$libretro_sha"
    {
        printf '%s  %s\n' "$(digest "$assets/$native")" "$native"
        printf '%s  %s\n' "$(digest "$assets/$libretro")" "$libretro"
    } > "$assets/SHA256SUMS"
    printf '%s\tfalse\t2026-12-20T00:00:00Z\t%s,%s,%s,SHA256SUMS\n' \
        "$TAG" "$native" "$libretro" "$libretro_sha" > "$case_dir/release.tsv"
}

run_case() {
    PATH="$scratch/bin:$PATH" STUB_DATA="$case_dir" \
        sh "$check" --repo "$REPO" --release "$TAG"
}

expect_ok() {
    label=$1
    if run_case >"$scratch/output" 2>&1; then
        printf 'ok   %-52s (pass)\n' "$label"
    else
        printf 'FAIL %-52s wanted success: %s\n' "$label" "$(cat "$scratch/output")" >&2
        fail=1
    fi
}

expect_fail() {
    label=$1
    cause=$2
    if run_case >"$scratch/output" 2>&1; then
        printf 'FAIL %-52s wanted failure (%s)\n' "$label" "$cause" >&2
        fail=1
    elif grep -q -- "$cause" "$scratch/output"; then
        printf 'ok   %-52s (fail: %s)\n' "$label" "$cause"
    else
        printf 'FAIL %-52s wrong cause, wanted %s: %s\n' "$label" "$cause" "$(cat "$scratch/output")" >&2
        fail=1
    fi
}

expect_unavailable() {
    label=$1
    status=0
    run_case >"$scratch/output" 2>&1 || status=$?
    if [ "$status" -ne 3 ]; then
        printf 'FAIL %-52s wanted exit 3, got %s: %s\n' "$label" "$status" "$(cat "$scratch/output")" >&2
        fail=1
    elif grep -q 'milestone-close: unavailable' "$scratch/output"; then
        printf 'ok   %-52s (unavailable, exit 3)\n' "$label"
    else
        printf 'FAIL %-52s missing unavailable line: %s\n' "$label" "$(cat "$scratch/output")" >&2
        fail=1
    fi
}

fail=0

make_case success
expect_ok 'published release with four verified assets'

make_case main-in-progress
printf '100\tin_progress\t\n' > "$case_dir/main-runs.tsv"
expect_fail 'main CI still running' main-ci-in-progress

make_case main-missing
: > "$case_dir/main-runs.tsv"
expect_fail 'main CI run missing' main-ci-missing

make_case main-ambiguous
printf '100\tcompleted\tsuccess\n101\tcompleted\tsuccess\n' > "$case_dir/main-runs.tsv"
expect_fail 'main CI run ambiguous' main-ci-ambiguous

make_case main-failed
printf '100\tcompleted\tfailure\n' > "$case_dir/main-runs.tsv"
expect_fail 'main CI run failed' main-ci-failed

make_case main-gate-failed
printf 'ci-gate\tfailure\nmacOS full qualification\tskipped\n' > "$case_dir/main-jobs.tsv"
expect_fail 'main ci-gate failed' main-ci-gate-failed

make_case tag-not-on-main
printf 'behind\n' > "$case_dir/compare.status"
expect_fail 'tag commit not on main' tag-not-on-main

make_case tag-run-missing
: > "$case_dir/tag-runs.tsv"
expect_fail 'tag CI run missing' tag-ci-run-missing

make_case tag-run-ambiguous
printf '200\tcompleted\tsuccess\n201\tcompleted\tsuccess\n' > "$case_dir/tag-runs.tsv"
expect_fail 'tag CI run ambiguous' tag-ci-run-ambiguous

make_case tag-run-failed
printf '200\tcompleted\tfailure\n' > "$case_dir/tag-runs.tsv"
expect_fail 'tag CI run failed' tag-ci-run-failed

make_case tag-gate-failed
printf 'ci-gate\tfailure\nmacOS full qualification\tsuccess\n' > "$case_dir/tag-jobs.tsv"
expect_fail 'tag ci-gate failed' tag-ci-gate-failed

make_case tag-macos-failed
printf 'ci-gate\tsuccess\nmacOS full qualification\tfailure\n' > "$case_dir/tag-jobs.tsv"
expect_fail 'tag macOS failed' tag-ci-macos-failed

make_case release-missing
rm -f "$case_dir/release.tsv"
expect_fail 'release missing' release-missing

make_case release-draft
printf '%s\ttrue\t\t%s,%s,%s,SHA256SUMS\n' \
    "$TAG" "$native" "$libretro" "$libretro_sha" > "$case_dir/release.tsv"
expect_fail 'release still a draft' release-draft

make_case release-unpublished
printf '%s\tfalse\tnull\t%s,%s,%s,SHA256SUMS\n' \
    "$TAG" "$native" "$libretro" "$libretro_sha" > "$case_dir/release.tsv"
expect_fail 'release unpublished' release-unpublished

make_case asset-set-mismatch
printf '%s\tfalse\t2026-12-20T00:00:00Z\t%s,%s,SHA256SUMS\n' \
    "$TAG" "$native" "$libretro" > "$case_dir/release.tsv"
expect_fail 'extra or missing asset' asset-set-mismatch

make_case checksum-mismatch
printf 'altered native bytes\n' > "$case_dir/assets/$native"
expect_fail 'checksum mismatch' checksum-mismatch

make_case attestation-missing
printf '%s\n' "$native" > "$case_dir/attest-missing"
expect_fail 'unattested asset' attestation-missing

make_case tamper-false-negative
: > "$case_dir/attest-false-negative"
expect_fail 'tamper control false negative' tamper-control-false-negative

make_case tamper-inconclusive
printf 'tampered-asset\n' > "$case_dir/attest-inconclusive"
expect_fail 'tamper control inconclusive' tamper-control-inconclusive

make_case unavailable
: > "$case_dir/auth-fail"
expect_unavailable 'unauthenticated gh'

if [ "$fail" -ne 0 ]; then
    printf 'milestone_close_selftest: FAIL\n' >&2
    exit 1
fi

printf '%s\n' 'milestone_close_selftest: PASS success=pass main-ci-in-progress=rejected main-ci-missing=rejected main-ci-ambiguous=rejected main-ci-failed=rejected main-ci-gate-failed=rejected tag-not-on-main=rejected tag-ci-run-missing=rejected tag-ci-run-ambiguous=rejected tag-ci-run-failed=rejected tag-ci-gate-failed=rejected tag-ci-macos-failed=rejected release-missing=rejected release-draft=rejected release-unpublished=rejected asset-set-mismatch=rejected checksum-mismatch=rejected attestation-missing=rejected tamper-control-false-negative=rejected tamper-control-inconclusive=rejected unavailable=exit-3'
