#!/bin/sh
# Planted-failure self-test for check-public-tree.sh.
#
# The guard is only worth having if it fails when it should, so each scenario
# below builds a throwaway repository in a fresh mktemp workspace and asserts
# the guard's exit status. Nothing outside the workspace is touched and the
# workspaces are left for the OS to reclaim; the root is printed at the end.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
guard="$root/check-public-tree.sh"
tmp_root=$(mktemp -d "${TMPDIR:-/tmp}/oddytwo-guard.XXXXXX")
fail=0

# The planted paths are assembled from a variable so this file never contains a
# literal home path and cannot trip the scan it is testing.
user=someone
unix_path="/Users/$user/secret"
linux_path="/home/$user/notes"

fresh() {
    workspace=$(mktemp -d "$tmp_root/scenario.XXXXXX")
    cd "$workspace"
    git init -q .
    git config user.email test@example.invalid
    git config user.name test
}

expect() {
    # expect <pass|fail> <label> <command...>
    want=$1
    label=$2
    shift 2
    if "$@" >"$workspace/output.txt" 2>&1; then got=pass; else got=fail; fi
    if [ "$got" = "$want" ]; then
        printf 'ok   %-48s (%s)\n' "$label" "$got"
    else
        printf 'FAIL %-48s wanted %s, got %s\n' "$label" "$want" "$got"
        sed 's/^/       /' "$workspace/output.txt"
        fail=1
    fi
}

commit() {
    git add -A -- "$@" >/dev/null
    git commit -qm "${1:-commit}"
}

printf '%s\n' '== clean tree'
fresh
printf 'clean line\n' > note.txt
commit note.txt
expect pass 'clean tree, --index' sh "$guard" --index
expect pass 'clean tree, --history HEAD' sh "$guard" --history HEAD

printf '%s\n' '== home path added, then removed'
fresh
printf 'clean line\n' > note.txt
commit note.txt
printf 'path=%s\n' "$unix_path" >> note.txt
expect fail 'home path in index' sh "$guard" --index
commit note.txt
printf 'clean line\n' > note.txt
commit note.txt
expect pass 'clean index after removal' sh "$guard" --index
expect fail 'home path only in a past commit' sh "$guard" --history HEAD

printf '%s\n' "== the guard's own escaped pattern literal"
fresh
mkdir -p tools
printf "home_pattern='(\\/Users\\/|\\/home\\/)[A-Za-z0-9._-]+'\n" > tools/check-public-tree.sh
commit tools
expect pass 'escaped literal in the guard path, --index' sh "$guard" --index
expect pass 'escaped literal in the guard path, --history' sh "$guard" --history HEAD

printf '%s\n' '== home path in another file'
fresh
printf 'see %s\n' "$linux_path" > other.txt
commit other.txt
expect fail 'home path in another file, --index' sh "$guard" --index
expect fail 'home path in another file, --history' sh "$guard" --history HEAD

printf '%s\n' '== reserved private path'
fresh
mkdir -p .planning
printf 'x\n' > .planning/state.md
git add -f .planning >/dev/null
git commit -qm planning
expect fail 'reserved .planning path, --history' sh "$guard" --history HEAD

printf '\nworkspaces: %s\n' "$tmp_root"
if [ "$fail" -eq 0 ]; then
    printf '%s\n' 'all check-public-tree self-tests passed'
fi
exit "$fail"
