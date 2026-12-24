#!/bin/sh
# Prove a milestone can close: main CI is green and the named release is
# published, complete and attested.
#
# Usage:
#   tools/check-milestone-close.sh --repo <owner/repo> --release <tag>
#
# The check is read-only. It proves main HEAD's ci-gate, the tag commit's
# ancestry on main, the tag run's ci-gate and macOS qualification, a published
# (non-draft) release, the exact four-asset set, the checksums, every asset's
# attestation and a tamper control. It takes the actual tag as an argument and
# assumes no prerelease suffix.
#
# Without gh or authentication it prints `milestone-close: unavailable` and
# exits 3; it never exits 0 when it cannot look. It never publishes, uploads,
# edits or deletes a release and never pushes.
set -eu

usage() {
    printf 'Usage: %s --repo <owner/repo> --release <tag>\n' "$0" >&2
    exit 2
}

fail() {
    cause=$1
    shift
    printf 'milestone-close: %s: %s\n' "$cause" "$*" >&2
    exit 1
}

unavailable() {
    printf 'milestone-close: unavailable: %s\n' "$*" >&2
    exit 3
}

repo=
release=

while [ "$#" -gt 0 ]; do
    case "$1" in
        --repo)
            [ "$#" -ge 2 ] || usage
            repo=$2
            shift 2
            ;;
        --release)
            [ "$#" -ge 2 ] || usage
            release=$2
            shift 2
            ;;
        *)
            usage
            ;;
    esac
done

[ -n "$repo" ] || usage
[ -n "$release" ] || usage

printf '%s\n' "$repo" |
    grep -Eq '^[A-Za-z0-9._-]+/[A-Za-z0-9._-]+$' ||
    fail repo-format "expected <owner/repo>, got '$repo'"

printf '%s\n' "$release" |
    grep -Eq '^v[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z][0-9A-Za-z.-]*)?$' ||
    fail tag-format "expected a tag such as v0.9.0-alpha.2, got '$release'"

command -v gh >/dev/null 2>&1 ||
    unavailable "gh is not installed"
gh auth status >/dev/null 2>&1 ||
    unavailable "gh is not authenticated"

tab=$(printf '\t')

# Main HEAD's push run must exist, be unique, be complete and be green.
main_sha=$(gh api "repos/$repo/commits/main" --jq .sha 2>/dev/null || true)
[ -n "$main_sha" ] ||
    fail main-ci-missing "could not resolve main HEAD in $repo"

main_selector='.[] | select(.headBranch=="main" and .workflowName=="CI") | [.databaseId,.status,.conclusion] | @tsv'
main_runs=$(gh run list --repo "$repo" --commit "$main_sha" --event push \
    --branch main --limit 50 \
    --json databaseId,workflowName,headBranch,status,conclusion \
    --jq "$main_selector" 2>/dev/null || true)
main_count=$(printf '%s\n' "$main_runs" | grep -c . || true)
[ "$main_count" -gt 0 ] ||
    fail main-ci-missing "no push CI run for main HEAD $main_sha"
[ "$main_count" -eq 1 ] ||
    fail main-ci-ambiguous "multiple push CI runs for main HEAD $main_sha"

IFS="$tab" read -r main_run main_status main_conclusion <<EOF
$main_runs
EOF
[ "$main_status" = completed ] ||
    fail main-ci-in-progress "main CI run $main_run is $main_status"
[ "$main_conclusion" = success ] ||
    fail main-ci-failed "main CI run $main_run concluded $main_conclusion"

main_jobs=$(gh run view "$main_run" --repo "$repo" --json jobs \
    --jq '.jobs[] | [.name,.conclusion] | @tsv' 2>/dev/null || true)

require_job() {
    jobs_text=$1
    job_name=$2
    cause=$3
    run_id=$4
    line=$(printf '%s\n' "$jobs_text" | grep -F "${job_name}${tab}" || true)
    [ -n "$line" ] ||
        fail "$cause" "run $run_id has no '$job_name' job"
    job_conclusion=$(printf '%s\n' "$line" | cut -f2)
    [ "$job_conclusion" = success ] ||
        fail "$cause" "run $run_id job '$job_name' concluded ${job_conclusion:-unknown}"
}

require_job "$main_jobs" ci-gate main-ci-gate-failed "$main_run"

# The tag commit must be reachable from main, and its own run must have passed
# ci-gate and the macOS full qualification.
tag_sha=$(gh api "repos/$repo/commits/$release" --jq .sha 2>/dev/null || true)
[ -n "$tag_sha" ] ||
    fail tag-resolve-failed "could not resolve $release in $repo"

compare_status=$(gh api "repos/$repo/compare/$tag_sha...main" --jq .status 2>/dev/null || true)
case "$compare_status" in
    ahead|identical) ;;
    *) fail tag-not-on-main "compare $tag_sha...main is '${compare_status:-unknown}'" ;;
esac

tag_selector='.[] | select(.headBranch=="'"$release"'" and .workflowName=="CI") | [.databaseId,.status,.conclusion] | @tsv'
tag_runs=$(gh run list --repo "$repo" --commit "$tag_sha" --event push --limit 50 \
    --json databaseId,workflowName,headBranch,status,conclusion \
    --jq "$tag_selector" 2>/dev/null || true)
tag_count=$(printf '%s\n' "$tag_runs" | grep -c . || true)
[ "$tag_count" -gt 0 ] ||
    fail tag-ci-run-missing "no CI run for $release on commit $tag_sha"
[ "$tag_count" -eq 1 ] ||
    fail tag-ci-run-ambiguous "multiple CI runs for $release on commit $tag_sha"

IFS="$tab" read -r tag_run tag_status tag_conclusion <<EOF
$tag_runs
EOF
[ "$tag_status" = completed ] ||
    fail tag-ci-run-failed "tag CI run $tag_run is $tag_status"
[ "$tag_conclusion" = success ] ||
    fail tag-ci-run-failed "tag CI run $tag_run concluded $tag_conclusion"

tag_jobs=$(gh run view "$tag_run" --repo "$repo" --json jobs \
    --jq '.jobs[] | [.name,.conclusion] | @tsv' 2>/dev/null || true)
require_job "$tag_jobs" ci-gate tag-ci-gate-failed "$tag_run"
require_job "$tag_jobs" 'macOS full qualification' tag-ci-macos-failed "$tag_run"

# The release must be published, not a draft, with exactly the four assets.
release_line=$(gh release view "$release" --repo "$repo" \
    --json tagName,isDraft,publishedAt,assets \
    --jq '[.tagName, (.isDraft|tostring), ((.publishedAt // "null")|tostring), ([.assets[].name]|join(","))] | @tsv' \
    2>/dev/null || true)
[ -n "$release_line" ] ||
    fail release-missing "release $release does not exist in $repo"

IFS="$tab" read -r release_tag is_draft published_at asset_list <<EOF
$release_line
EOF
[ "$release_tag" = "$release" ] ||
    fail release-missing "release $release reported tagName '$release_tag'"
[ "$is_draft" = false ] ||
    fail release-draft "release $release is still a draft"
[ "$published_at" != null ] ||
    fail release-unpublished "release $release has no publication time"

native="oddytwo-$release-linux-x86_64-native.tar.gz"
libretro="oddytwo-$release-linux-x86_64-libretro.tar.gz"
libretro_sha="$libretro.sha256"
expected_assets=$(printf '%s\n' "$native" "$libretro" "$libretro_sha" SHA256SUMS | LC_ALL=C sort)
actual_assets=$(printf '%s' "$asset_list" | tr ',' '\n' | LC_ALL=C sort)
[ "$actual_assets" = "$expected_assets" ] ||
    fail asset-set-mismatch "release $release has '$actual_assets', expected '$expected_assets'"

tmp=$(mktemp -d "${TMPDIR:-/tmp}/oddytwo-milestone-close.XXXXXX")
trap 'rm -rf -- "$tmp"' EXIT

gh release download "$release" --repo "$repo" --dir "$tmp" >/dev/null 2>&1 ||
    fail release-download-failed "could not download the assets for $release"

# sha256sum is absent on macOS; shasum provides the same digest.
sha256() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | cut -d' ' -f1
    else
        shasum -a 256 "$1" | cut -d' ' -f1
    fi
}

# Verify every entry in a checksum file. When expected_names is non-empty the
# file must cover exactly those names.
verify_checksums() {
    checksum_file=$1
    expected_names=$2
    checksum_label=$(basename "$checksum_file")
    [ -f "$checksum_file" ] ||
        fail checksum-mismatch "missing checksum file $checksum_label"
    seen="$tmp/seen.$$"
    : > "$seen"
    count=0
    while IFS= read -r line || [ -n "$line" ]; do
        [ -n "$line" ] || continue
        case "$line" in \#*) continue ;; esac
        hash=${line%%[[:space:]]*}
        rest=${line#"$hash"}
        while :; do
            case "$rest" in
                [[:space:]]*) rest=${rest#?} ;;
                *) break ;;
            esac
        done
        case "$rest" in \**) rest=${rest#\*} ;; esac
        name=$rest
        case "$name" in
            ''|*/*) fail checksum-mismatch "unsafe checksum entry '$name' in $checksum_label" ;;
        esac
        [ -f "$tmp/$name" ] ||
            fail checksum-mismatch "$checksum_label lists missing file $name"
        actual=$(sha256 "$tmp/$name")
        [ "$actual" = "$hash" ] ||
            fail checksum-mismatch "$name digest $actual does not match $hash"
        printf '%s\n' "$name" >> "$seen"
        count=$((count + 1))
    done < "$checksum_file"
    [ "$count" -gt 0 ] ||
        fail checksum-mismatch "$checksum_label lists no assets"
    if [ -n "$expected_names" ]; then
        actual_names=$(LC_ALL=C sort "$seen")
        wanted=$(printf '%s\n' "$expected_names" | LC_ALL=C sort)
        [ "$actual_names" = "$wanted" ] ||
            fail checksum-mismatch "$checksum_label covers '$actual_names', expected '$wanted'"
    fi
    rm -f "$seen"
}

verify_checksums "$tmp/SHA256SUMS" "$(printf '%s\n' "$native" "$libretro")"
verify_checksums "$tmp/$libretro_sha" "$libretro"

# Every asset must carry a verifiable attestation bound to this repository, the
# tag and the release workflow.
att_help=$(gh attestation verify --help 2>&1 || true)
printf '%s\n' "$att_help" | grep -q -- '--source-ref' ||
    unavailable "this gh lacks attestation --source-ref/--source-digest; update gh"
printf '%s\n' "$att_help" | grep -q -- '--signer-workflow' ||
    unavailable "this gh lacks attestation --signer-workflow; update gh"

attestation_verify() {
    gh attestation verify "$1" --repo "$repo" \
        --source-ref "refs/tags/$release" \
        --source-digest "$tag_sha" \
        --signer-workflow "$repo/.github/workflows/release.yml"
}

for name in $native $libretro $libretro_sha SHA256SUMS; do
    attestation_verify "$tmp/$name" >/dev/null 2>&1 ||
        fail attestation-missing "no verified attestation for $name"
done

# Tamper control: the positive control runs first, then a byte-flipped copy
# must fail for a no-attestation reason, not an auth or network error.
control="$tmp/$native"
attestation_verify "$control" >/dev/null 2>&1 ||
    fail attestation-missing "positive control $native failed verification"

cp "$control" "$tmp/tampered-asset"
printf '\000' | dd of="$tmp/tampered-asset" bs=1 seek=0 conv=notrunc 2>/dev/null
tamper_log="$tmp/tamper.log"
if attestation_verify "$tmp/tampered-asset" >"$tamper_log" 2>&1; then
    fail tamper-control-false-negative "the altered copy passed attestation verification"
fi
if ! grep -Eiq 'no attestations|not found' "$tamper_log"; then
    fail tamper-control-inconclusive "the altered copy failed for an unexpected reason: $(tr '\n' ' ' < "$tamper_log")"
fi

printf 'milestone-close: ok: release %s sha %s assets 4 main %s\n' \
    "$release" "$tag_sha" "$main_sha"
