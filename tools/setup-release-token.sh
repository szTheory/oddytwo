#!/bin/sh
# Store the Release Please token and kick off the first release.
#
# Usage:
#   pbpaste | tools/setup-release-token.sh      # after clicking "Copy" on GitHub
#   tools/setup-release-token.sh                # then paste and press Ctrl-D
#
# The token is read from stdin and never echoed, so it stays out of shell
# history and out of any transcript. It must be a fine-grained PAT with
# "Contents: Read and write" and "Pull requests: Read and write" on this
# repository. Creating the token is the one step a human must do in the browser.
set -eu

repo=szTheory/oddytwo
name=RELEASE_PLEASE_TOKEN

token=$(cat)
token=$(printf '%s' "$token" | tr -d '[:space:]')

[ -n "$token" ] || {
    printf 'setup-release-token: no token on stdin\n' >&2
    exit 2
}

case "$token" in
    github_pat_*) : ;;
    ghp_*)
        printf 'setup-release-token: warning: classic token; fine-grained is preferred\n' >&2
        ;;
    *)
        printf 'setup-release-token: not a GitHub token (expected github_pat_... or ghp_...)\n' >&2
        exit 2
        ;;
esac

printf '%s' "$token" | gh secret set "$name" --repo "$repo" >/dev/null
printf 'Stored %s on %s.\n' "$name" "$repo"

gh workflow run "Release Please" --repo "$repo" >/dev/null
printf 'Dispatched Release Please. Waiting for the release pull request...\n'

i=0
while [ "$i" -lt 30 ]; do
    pr=$(gh pr list --repo "$repo" --search 'head:release-please--branches--main' \
        --json number,title,url -q '.[0].url' 2>/dev/null || true)
    if [ -n "$pr" ]; then
        printf 'Release pull request: %s\n' "$pr"
        printf 'Review it, then merge it once ci-gate is green; the tag and release follow automatically.\n'
        exit 0
    fi
    i=$((i + 1))
    sleep 10
done

printf 'No release pull request appeared yet. Check: gh run list --workflow "Release Please"\n' >&2
exit 1
