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

remove() {
    git rm -q -- "$@"
    git commit -qm "remove $1"
}

# in_dir <directory> <command...>: run a command from another checkout.
in_dir() {
    _target=$1
    shift
    sh -c 'cd "$1" || exit 1; shift; exec "$@"' sh "$_target" "$@"
}

# A git stub that defers to the real git except for the enumeration failure it
# is asked to inject. The scenario chooses the failure with an environment
# variable so the guard sees a genuinely failing command, not an empty result.
real_git=$(command -v git)
make_git_stub() {
    _stub=$1
    mkdir -p "$_stub"
    cat > "$_stub/git" <<EOF
#!/bin/sh
for _arg do
    case "\$_arg" in
        ls-files)
            [ "\${GIT_STUB_FAIL_LS_FILES:-0}" = 1 ] && exit 128
            ;;
        rev-list)
            if [ "\${GIT_STUB_FAIL_REV_LIST:-0}" = 1 ]; then
                "$real_git" "\$@"
                exit 128
            fi
            if [ "\${GIT_STUB_INJECT_MISSING:-0}" = 1 ]; then
                "$real_git" "\$@"
                printf '%s\n' 0123456789012345678901234567890123456789
                exit 0
            fi
            ;;
    esac
done
exec "$real_git" "\$@"
EOF
    chmod +x "$_stub/git"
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

printf '%s\n' '== planted blob only in history'
fresh
cp "$scratch/planted.bin" planted.bin
commit planted.bin
remove planted.bin
printf 'clean line\n' > note.txt
commit note.txt
expect pass 'current index is clean' '' sh "$guard" --list "$list" --index
expect fail 'planted digest only in history' 'history-match' \
    sh "$guard" --list "$list" --history HEAD

printf '%s\n' '== git enumeration failures fail closed'
fresh
printf 'clean line\n' > note.txt
commit note.txt
stub="$tmp_root/git-stub"
make_git_stub "$stub"
expect fail 'failing git ls-files is refused' 'index-unreadable' \
    env GIT_STUB_FAIL_LS_FILES=1 PATH="$stub:$PATH" \
    sh "$guard" --list "$list" --index
expect fail 'failing git rev-list is refused' 'history-unreadable' \
    env GIT_STUB_FAIL_REV_LIST=1 PATH="$stub:$PATH" \
    sh "$guard" --list "$list" --history HEAD
expect fail 'missing batch-check object is refused' 'history-unreadable' \
    env GIT_STUB_INJECT_MISSING=1 PATH="$stub:$PATH" \
    sh "$guard" --list "$list" --history HEAD

printf '%s\n' '== complete checkout required'
shallow=$(mktemp -d "$tmp_root/shallow.XXXXXX")
if git clone -q --depth 1 "file://$workspace" "$shallow/repo" 2>/dev/null; then
    expect fail 'shallow checkout is refused' 'history-requires-complete-checkout' \
        in_dir "$shallow/repo" sh "$guard" --list "$list" --history HEAD
else
    # Fall back to a stubbed git so the shallow refusal path is still proven.
    stub="$tmp_root/stub-bin"
    mkdir -p "$stub"
    printf '%s\n' '#!/bin/sh' \
        'case "$1 $2" in' \
        '    "rev-parse --show-toplevel") pwd; exit 0 ;;' \
        '    "rev-parse --is-shallow-repository") printf "true\n"; exit 0 ;;' \
        '    "rev-parse --verify") printf "0000000000000000000000000000000000000000\n"; exit 0 ;;' \
        'esac' \
        'exit 1' > "$stub/git"
    chmod +x "$stub/git"
    saved_path=$PATH
    PATH="$stub:$PATH"
    expect fail 'shallow checkout is refused (stubbed)' \
        'history-requires-complete-checkout' \
        sh "$guard" --list "$list" --history HEAD
    PATH=$saved_path
fi

printf '%s\n' '== release archives'
fresh
mkdir -p stage
printf 'clean member\n' > stage/clean.txt
tar -czf "$workspace/clean.tar.gz" -C stage clean.txt
expect pass 'clean archive passes' '' \
    sh "$guard" --list "$list" --archive "$workspace/clean.tar.gz"

fresh
mkdir -p stage
cp "$scratch/planted.bin" stage/planted.bin
tar -czf "$workspace/planted.tar.gz" -C stage planted.bin
expect fail 'planted archive member is refused' 'archive-match' \
    sh "$guard" --list "$list" --archive "$workspace/planted.tar.gz"

fresh
mkdir -p stage
ln -s /etc/hostname stage/link
tar -czf "$workspace/symlink.tar.gz" -C stage link
expect fail 'symlink member is refused' 'archive-member-unsafe' \
    sh "$guard" --list "$list" --archive "$workspace/symlink.tar.gz"

fresh
mkdir -p stage tmpdir
printf 'escape\n' > "$workspace/escape-source"
tar -P -czf "$workspace/traversal.tar.gz" -C stage ../escape-source
saved_tmpdir=${TMPDIR:-}
TMPDIR="$workspace/tmpdir"
export TMPDIR
expect fail 'traversal member is refused' 'archive-member-unsafe' \
    sh "$guard" --list "$list" --archive "$workspace/traversal.tar.gz"
if [ -e "$workspace/tmpdir/escape-source" ]; then
    printf '%s\n' 'FAIL a traversal member was written outside the temp directory'
    fail=1
else
    printf 'ok   %-52s\n' 'nothing written outside the temp directory'
fi
TMPDIR=$saved_tmpdir
export TMPDIR

printf '%s\n' '== newline-named archive member'
fresh
mkdir -p stage
newline_member=$(printf 'evil\nname.bin')
cp "$scratch/planted.bin" "stage/$newline_member"
tar -czf "$workspace/newline.tar.gz" -C stage "$newline_member"
expect fail 'newline-named member is refused' 'archive-member-unsafe' \
    sh "$guard" --list "$list" --archive "$workspace/newline.tar.gz"

printf '%s\n' '== unreadable archive member'
fresh
mkdir -p stage
cp "$scratch/planted.bin" stage/planted.bin
tar -cf "$workspace/mode0.tar" -C stage planted.bin
if command -v python3 >/dev/null 2>&1; then
    python3 -I - "$workspace/mode0.tar" "$workspace/mode0.tar.gz" <<'PY'
import sys
import tarfile

source, target = sys.argv[1], sys.argv[2]
with tarfile.open(source) as package, tarfile.open(target, "w:gz") as out:
    for member in package.getmembers():
        member.mode = 0
        payload = package.extractfile(member) if member.isreg() else None
        out.addfile(member, payload)
PY
    expect fail 'unreadable member is refused' 'archive-unreadable' \
        sh "$guard" --list "$list" --archive "$workspace/mode0.tar.gz"
else
    printf 'skip %-52s (python3 unavailable)\n' 'unreadable member is refused'
fi

printf '%s\n' '== archive scan outside a git repository'
fresh
nonrepo=$(mktemp -d "$tmp_root/nonrepo.XXXXXX")
mkdir -p "$nonrepo/stage"
printf 'clean member\n' > "$nonrepo/stage/clean.txt"
tar -czf "$nonrepo/clean.tar.gz" -C "$nonrepo/stage" clean.txt
expect pass 'archive outside a repo passes' '' \
    in_dir "$nonrepo" sh "$guard" --list "$list" --archive "$nonrepo/clean.tar.gz"

printf '\nworkspaces: %s\n' "$tmp_root"
if [ "$fail" -eq 0 ]; then
    printf '%s\n' 'all check-protected-media self-tests passed'
fi
exit "$fail"
