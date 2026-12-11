#!/bin/sh
set -eu

fail() {
    printf '%s\n' "$*" >&2
    exit 1
}

root=$(git rev-parse --show-toplevel)
dir=$root/.planning
repo=szTheory/oddytwo-planning
url=https://github.com/$repo.git

verify_private() {
    [ "$(gh repo view "$repo" --json visibility --jq .visibility)" = PRIVATE ] ||
        fail 'The planning remote could not be verified as private.'
}

git_private() {
    git -C "$dir" -c credential.helper= -c 'credential.helper=!gh auth git-credential' "$@"
}

case "${1:-}" in
    setup)
        [ "$#" -eq 1 ] || fail 'Usage: tools/planning.sh setup'
        git -C "$root" check-ignore -q -- .planning/ ||
            fail '.planning/ must be ignored by the source repository.'
        verify_private
        if [ ! -e "$dir" ]; then
            git -c credential.helper= -c 'credential.helper=!gh auth git-credential' clone -- "$url" "$dir"
        fi
        ;;
    status|pull|save) ;;
    *) fail 'Usage: tools/planning.sh {setup|status|pull|save "commit message"}' ;;
esac

[ -d "$dir/.git" ] && [ ! -L "$dir" ] ||
    fail 'Private planning checkout missing. Run tools/planning.sh setup.'
[ "$(git_private remote get-url --push --all origin)" = "$url" ] &&
    [ "$(git_private remote get-url --all origin)" = "$url" ] ||
    fail 'Unexpected planning remote.'

case "$1" in
    setup)
        hooks=$(git -C "$root" config --get core.hooksPath || :)
        case "$hooks" in
            ''|.githooks) git -C "$root" config --local core.hooksPath .githooks ;;
            *) fail 'Existing hooks are configured. Chain the checks in .githooks into those hooks.' ;;
        esac
        ;;
    status) git_private status --short --branch ;;
    pull)
        verify_private
        git_private pull --ff-only origin main
        ;;
    save)
        [ "$#" -eq 2 ] && [ -n "$2" ] || fail 'Usage: tools/planning.sh save "commit message"'
        [ "$(git_private symbolic-ref --short HEAD)" = main ] || fail 'Switch planning to main before saving.'
        verify_private
        git_private add -A -- .
        if ! git_private diff --cached --quiet; then
            git_private commit -m "$2"
        fi
        git_private push origin HEAD:refs/heads/main
        ;;
esac
