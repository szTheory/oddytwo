#!/bin/sh
# Planted-failure self-test for check-protected-media.sh.
#
# The guard is only worth having if it rejects a planted match, so every
# scenario below builds a throwaway repository in a fresh mktemp workspace and
# asserts both the exit status and the named cause. The planted bytes are
# synthetic (1024 copies of a single ASCII letter) and the scenario-local
# digest list is written from those bytes, so no owner media is ever needed.
# Nothing outside the workspace is touched; the root is printed at the end.
set -eu
set -f

root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
guard="$root/check-protected-media.sh"
tmp_root=$(mktemp -d "${TMPDIR:-/tmp}/oddytwo-protected-media.XXXXXX")
fail=0

sha256_stream() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum | cut -d' ' -f1
    else
        shasum -a 256 | cut -d' ' -f1
    fi
}

sha256_file() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | cut -d' ' -f1
    else
        shasum -a 256 "$1" | cut -d' ' -f1
    fi
}

# planted <path> <bytes> <character>: write synthetic repeated bytes.
planted() {
    dd if=/dev/zero bs=1 count="$2" 2>/dev/null | tr '\000' "$3" > "$1"
}

# make_list <file> <planted-file>: a one-entry list for the planted content.
make_list() {
    _digest=$(sha256_file "$2")
    _size=$(wc -c < "$2" | tr -d ' ')
    printf '# synthetic planted digest\n%s  %s  planted-synthetic\n' \
        "$_digest" "$_size" > "$1"
}

fresh() {
    workspace=$(mktemp -d "$tmp_root/scenario.XXXXXX")
    cd "$workspace"
    git init -q .
    git config user.email test@example.invalid
    git config user.name test
}

# expect <pass|fail> <label> <cause-fragment> <command...>
expect() {
    want=$1
    label=$2
    fragment=$3
    shift 3
    if "$@" >"$workspace/output.txt" 2>&1; then got=pass; else got=fail; fi
    if [ "$got" != "$want" ]; then
        printf 'FAIL %-52s wanted %s, got %s\n' "$label" "$want" "$got"
        sed 's/^/       /' "$workspace/output.txt"
        fail=1
        return 0
    fi
    if [ -n "$fragment" ] && ! grep -qF -- "$fragment" "$workspace/output.txt"; then
        printf 'FAIL %-52s missing cause: %s\n' "$label" "$fragment"
        sed 's/^/       /' "$workspace/output.txt"
        fail=1
        return 0
    fi
    printf 'ok   %-52s (%s)\n' "$label" "$got"
}

commit() {
    git add -A -- "$@" >/dev/null
    git commit -qm "${1:-commit}"
}

scratch=$(mktemp -d "$tmp_root/scratch.XXXXXX")
planted "$scratch/planted.bin" 1024 A
list="$tmp_root/list.sha256"
make_list "$list" "$scratch/planted.bin"

printf '%s\n' '== clean index'
fresh
printf 'clean line\n' > note.txt
commit note.txt
expect pass 'clean tree passes' '' sh "$guard" --list "$list" --index

printf '%s\n' '== planted tracked blob'
fresh
cp "$scratch/planted.bin" planted.bin
commit planted.bin
expect fail 'tracked planted blob is refused' 'index-match' \
    sh "$guard" --list "$list" --index

printf '%s\n' '== planted untracked blob'
fresh
cp "$scratch/planted.bin" planted.bin
printf 'clean line\n' > note.txt
commit note.txt
expect pass 'untracked planted blob is ignored' '' \
    sh "$guard" --list "$list" --index

printf '%s\n' '== the digest list is excluded from its own scan'
fresh
mkdir -p tools
cp "$list" tools/protected-media.sha256
cp "$scratch/planted.bin" planted.bin
commit tools/protected-media.sha256 planted.bin
expect fail 'planted match beside a tracked list' 'index-match: planted.bin' \
    sh "$guard" --list "$workspace/tools/protected-media.sha256" --index
if grep -qF 'protected-media.sha256' "$workspace/output.txt"; then
    printf '%s\n' 'FAIL the digest list reported itself'
    sed 's/^/       /' "$workspace/output.txt"
    fail=1
else
    printf 'ok   %-52s\n' 'digest list does not report itself'
fi

printf '%s\n' '== fail closed on the digest list'
fresh
printf 'clean line\n' > note.txt
commit note.txt
expect fail 'missing list is refused' 'list-missing' \
    sh "$guard" --list "$workspace/absent.sha256" --index
: > "$workspace/empty.sha256"
expect fail 'empty list is refused' 'list-empty' \
    sh "$guard" --list "$workspace/empty.sha256" --index
printf 'not-a-digest 12 planted\n' > "$workspace/malformed.sha256"
expect fail 'malformed list is refused' 'list-malformed' \
    sh "$guard" --list "$workspace/malformed.sha256" --index

printf '\nworkspaces: %s\n' "$tmp_root"
if [ "$fail" -eq 0 ]; then
    printf '%s\n' 'all check-protected-media self-tests passed'
fi
exit "$fail"
