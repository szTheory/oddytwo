#!/bin/sh
# Require the exact tag's ci-gate and macOS qualification before publishing.
#
# Usage:
#   tools/check-release-gate.sh --repo <owner/repo> --tag <tag>
#     [--timeout-seconds N] [--poll-seconds N]
#
# Publication is allowed only when exactly one completed CI run exists for the
# tag itself (headBranch == tag, workflowName == CI) and that run's ci-gate and
# "macOS full qualification" jobs both succeeded. A missing, ambiguous, queued
# past the deadline, failed or unparseable state fails closed with a named
# cause; this script never exits 0 on a timeout or an unknown state.
#
# The tag is validated against a strict grammar before it is used in an API
# path, and it is never evaluated as shell code.
set -eu

usage() {
    printf 'Usage: %s --repo <owner/repo> --tag <tag> [--timeout-seconds N] [--poll-seconds N]\n' "$0" >&2
    exit 2
}

fail() {
    cause=$1
    shift
    printf 'release-gate: %s: %s\n' "$cause" "$*" >&2
    exit 1
}

repo=
tag=
timeout_seconds=1500
poll_seconds=15

while [ "$#" -gt 0 ]; do
    case "$1" in
        --repo)
            [ "$#" -ge 2 ] || usage
            repo=$2
            shift 2
            ;;
        --tag)
            [ "$#" -ge 2 ] || usage
            tag=$2
            shift 2
            ;;
        --timeout-seconds)
            [ "$#" -ge 2 ] || usage
            timeout_seconds=$2
            shift 2
            ;;
        --poll-seconds)
            [ "$#" -ge 2 ] || usage
            poll_seconds=$2
            shift 2
            ;;
        *)
            usage
            ;;
    esac
done

[ -n "$repo" ] || usage
[ -n "$tag" ] || usage

printf '%s\n' "$tag" |
    grep -Eq '^v[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z][0-9A-Za-z.-]*)?$' ||
    fail tag-format "expected a tag such as v0.9.0-alpha.2, got '$tag'"

sha=$(gh api "repos/$repo/commits/$tag" --jq .sha 2>/dev/null || true)
[ -n "$sha" ] ||
    fail tag-resolve-failed "could not resolve the commit for tag $tag in $repo"

tab=$(printf '\t')
selector='.[] | select(.headBranch=="'"$tag"'" and .workflowName=="CI") | [.databaseId,.status,.conclusion] | @tsv'
deadline=$(( $(date +%s) + timeout_seconds ))
run_id=

while :; do
    match=$(gh run list --repo "$repo" --commit "$sha" --event push --limit 50 \
        --json databaseId,workflowName,headBranch,status,conclusion \
        --jq "$selector" 2>/dev/null || true)
    count=$(printf '%s\n' "$match" | grep -c . || true)
    [ "$count" -le 1 ] ||
        fail tag-ci-run-ambiguous "multiple CI runs for tag $tag on commit $sha"

    if [ "$count" -eq 1 ]; then
        IFS="$tab" read -r run_id status conclusion <<EOF
$match
EOF
        if [ "$status" = completed ]; then
            [ "$conclusion" = success ] ||
                fail tag-ci-run-failed "tag CI run $run_id concluded $conclusion"
            break
        fi
    fi

    if [ "$(date +%s)" -ge "$deadline" ]; then
        if [ "$count" -eq 0 ]; then
            fail tag-ci-run-missing "no CI run for tag $tag on commit $sha before the deadline"
        fi
        fail tag-ci-run-timeout "tag CI run $run_id was $status after the deadline"
    fi

    sleep "$poll_seconds"
done

jobs=$(gh run view "$run_id" --repo "$repo" --json jobs \
    --jq '.jobs[] | [.name,.conclusion] | @tsv' 2>/dev/null || true)
[ -n "$jobs" ] ||
    fail tag-ci-run-failed "tag CI run $run_id reported no jobs"

require_job() {
    job_name=$1
    cause=$2
    line=$(printf '%s\n' "$jobs" | grep -F "${job_name}${tab}" || true)
    [ -n "$line" ] ||
        fail "$cause" "tag CI run $run_id has no '$job_name' job"
    job_conclusion=$(printf '%s\n' "$line" | cut -f2)
    [ "$job_conclusion" = success ] ||
        fail "$cause" "tag CI run $run_id job '$job_name' concluded ${job_conclusion:-unknown}"
}

require_job 'ci-gate' tag-ci-gate-failed
require_job 'macOS full qualification' tag-ci-macos-failed

printf 'release-gate: ok: tag %s run %s sha %s\n' "$tag" "$run_id" "$sha"
