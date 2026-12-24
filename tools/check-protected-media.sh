#!/bin/sh
# Fail closed when tracked content, history or a release archive carries a
# known protected-media digest.
#
# The guard never matches on a path, extension or size alone. A candidate is
# hashed only after its byte count equals a listed size, and it is refused only
# when its SHA-256 equals a listed one-way identifier. The digest list is
# excluded from its own scan.
#
# Modes:
#   --index            scan the tracked blobs in the index
#   --history <commit> scan every blob reachable from the named revision
#   --archive <tar.gz> scan the regular files inside a release archive
#
# Options:
#   --list <path>      digest list (default: tools/protected-media.sha256)
#
# Exit status is 0 when clean, 1 on a named refusal, and 2 on a usage error.
set -eu
set -f

root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
list="$root/protected-media.sha256"
mode=
argument=

usage() {
    printf '%s\n' "Usage: $0 [--list <path>] --index | --history <commit> | --archive <tar.gz>" >&2
    exit 2
}

fail() {
    printf 'protected-media: %s: %s\n' "$1" "$2" >&2
    exit 1
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --list)
            [ "$#" -ge 2 ] || usage
            list=$2
            shift 2
            ;;
        --index)
            [ -z "$mode" ] || usage
            mode=--index
            shift
            ;;
        --history|--archive)
            [ -z "$mode" ] || usage
            [ "$#" -ge 2 ] || usage
            mode=$1
            argument=$2
            shift 2
            ;;
        *)
            usage
            ;;
    esac
done
[ -n "$mode" ] || usage

# A missing, empty or malformed list turns the guard into a no-op, so it is a
# named refusal rather than a silent pass.
[ -f "$list" ] && [ -r "$list" ] || fail list-missing "$list"

entries=
entry_count=0
while IFS= read -r raw; do
    line=${raw%%#*}
    set -- $line
    if [ "$#" -eq 0 ]; then
        continue
    fi
    [ "$#" -eq 3 ] || fail list-malformed "$raw"
    sha=$1
    bytes=$2
    name=$3
    case "$sha" in
        *[!0-9a-f]*) fail list-malformed "$raw" ;;
    esac
    [ "${#sha}" -eq 64 ] || fail list-malformed "$raw"
    case "$bytes" in
        ''|*[!0-9]*) fail list-malformed "$raw" ;;
    esac
    entries="${entries}${sha} ${bytes} ${name}
"
    entry_count=$((entry_count + 1))
done < "$list"
[ "$entry_count" -gt 0 ] || fail list-empty "$list"

# Resolve the digest tool once. A missing tool must fail the scan rather than
# turn it into a no-op.
if command -v sha256sum >/dev/null 2>&1; then
    sha256_tool=sha256sum
elif command -v shasum >/dev/null 2>&1; then
    sha256_tool=shasum
else
    fail sha256-tool-missing ''
fi

# Print the SHA-256 of $1, or return nonzero when the read fails or the tool
# does not produce a well-formed digest. Callers treat a nonzero status as a
# failed scan; a truncated or empty digest must never be skipped.
sha256_file() {
    if [ "$sha256_tool" = sha256sum ]; then
        _digest=$(sha256sum "$1") || return 1
    else
        _digest=$(shasum -a 256 "$1") || return 1
    fi
    _digest=${_digest%% *}
    case "$_digest" in
        ''|*[!0-9a-f]*) return 1 ;;
    esac
    [ "${#_digest}" -eq 64 ] || return 1
    printf '%s\n' "$_digest"
}

# Echo the listed name whose digest equals $1, or fail.
match_digest() {
    _digest=$1
    matched_name=
    while IFS= read -r _line; do
        [ -n "$_line" ] || continue
        set -- $_line
        if [ "$1" = "$_digest" ]; then
            matched_name=$3
            return 0
        fi
    done <<EOF
$entries
EOF
    return 1
}

# Succeed when $1 equals a listed byte count.
size_listed() {
    _size=$1
    while IFS= read -r _line; do
        [ -n "$_line" ] || continue
        set -- $_line
        if [ "$2" = "$_size" ]; then
            return 0
        fi
    done <<EOF
$entries
EOF
    return 1
}

# The repository root is required only by the index and history modes; --archive
# scans a release archive and must work outside a checkout. Resolve it
# best-effort here, then fail closed in the modes that need it.
repo_root=$(git rev-parse --show-toplevel 2>/dev/null) || repo_root=

list_abs=
list_dir=$(CDPATH='' cd -- "$(dirname -- "$list")" 2>/dev/null && pwd) || list_dir=
if [ -n "$list_dir" ]; then
    list_abs="$list_dir/$(basename -- "$list")"
fi

require_repo() {
    [ -n "$repo_root" ] || fail not-a-repository ''
}

# The digest list is excluded from its own scan by repository-relative path.
resolve_list_rel() {
    list_rel=
    if [ -n "$list_abs" ] && [ -n "$repo_root" ]; then
        case "$list_abs" in
            "$repo_root"/*) list_rel=${list_abs#"$repo_root"/} ;;
        esac
    fi
}

scan_index() {
    require_repo
    resolve_list_rel
    work=$(mktemp -d "${TMPDIR:-/tmp}/oddytwo-index.XXXXXX") ||
        fail index-unreadable ''
    trap 'rm -rf -- "$work"' EXIT HUP INT TERM
    # Enumerate the whole repository, not just the caller's subtree. Capture
    # the raw listing before converting separators so a failing git command
    # fails the scan instead of yielding an empty listing.
    if ! git -C "$repo_root" ls-files -s -z > "$work/listing"; then
        fail index-unreadable ''
    fi
    if ! tr '\000' '\n' < "$work/listing" > "$work/listing.txt"; then
        fail index-unreadable ''
    fi
    tab=$(printf '\t')
    while IFS= read -r entry; do
        [ -n "$entry" ] || continue
        meta=${entry%%"$tab"*}
        path=${entry#*"$tab"}
        if [ -n "$list_rel" ] && [ "$path" = "$list_rel" ]; then
            continue
        fi
        set -- $meta
        mode_bits=${1:-}
        oid=${2:-}
        case "$mode_bits" in
            100644|100755) ;;
            *) continue ;;
        esac
        size=$(git -C "$repo_root" cat-file -s "$oid") ||
            fail index-unreadable "$path"
        size_listed "$size" || continue
        if ! git -C "$repo_root" cat-file blob "$oid" > "$work/blob"; then
            fail index-unreadable "$path"
        fi
        actual=$(sha256_file "$work/blob") || fail index-unreadable "$path"
        if match_digest "$actual"; then
            fail index-match "$path ($matched_name)"
        fi
    done < "$work/listing.txt"
}

# A release is cut from main and CI checks out the full history, so
# --history HEAD covers every commit the release depends on. A blob that only
# exists on an unmerged branch is not part of a release and is outside this
# mode's contract.
scan_history() {
    require_repo
    resolve_list_rel
    revision=$(git -C "$repo_root" rev-parse --verify --end-of-options "$argument^{commit}" 2>/dev/null) ||
        fail history-unresolved "$argument"
    if [ "$(git -C "$repo_root" rev-parse --is-shallow-repository)" != false ]; then
        fail history-requires-complete-checkout "$argument"
    fi
    work=$(mktemp -d "${TMPDIR:-/tmp}/oddytwo-history.XXXXXX") ||
        fail history-unreadable "$argument"
    trap 'rm -rf -- "$work"' EXIT HUP INT TERM
    list_oid=
    if [ -n "$list_rel" ]; then
        list_oid=$(git -C "$repo_root" rev-parse --verify --end-of-options "$revision:$list_rel" 2>/dev/null) ||
            list_oid=
    fi
    # Enumerate objects and resolve their types before scanning. A failed
    # enumeration, or an object the store cannot describe, fails the scan
    # instead of silently shrinking it.
    if ! git -C "$repo_root" rev-list --objects "$revision" > "$work/rev-list"; then
        fail history-unreadable "$argument"
    fi
    if ! cut -d' ' -f1 "$work/rev-list" > "$work/oids"; then
        fail history-unreadable "$argument"
    fi
    if ! git -C "$repo_root" cat-file --batch-check='%(objectname) %(objecttype) %(objectsize)' \
        < "$work/oids" > "$work/batch"; then
        fail history-unreadable "$argument"
    fi
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        set -- $line
        oid=${1:-}
        kind=${2:-}
        size=${3:-}
        case "$kind" in
            blob) ;;
            tree|commit) continue ;;
            *) fail history-unreadable "${oid} (${kind:-missing})" ;;
        esac
        if [ -n "$list_oid" ] && [ "$oid" = "$list_oid" ]; then
            continue
        fi
        size_listed "$size" || continue
        if ! git -C "$repo_root" cat-file blob "$oid" > "$work/blob"; then
            fail history-unreadable "$oid"
        fi
        actual=$(sha256_file "$work/blob") || fail history-unreadable "$oid"
        if match_digest "$actual"; then
            fail history-match "$oid ($matched_name)"
        fi
    done < "$work/batch"
}

scan_archive() {
    archive=$argument
    [ -f "$archive" ] && [ -r "$archive" ] || fail archive-missing "$archive"

    # Validate every member name and type before anything is extracted. A
    # leading slash or a parent-relative component could write outside the
    # extraction root; a symlink or hardlink could redirect a later member.
    names=$(tar -tzf "$archive") || fail archive-unreadable "$archive"
    while IFS= read -r name; do
        [ -n "$name" ] || continue
        case "$name" in
            /*) fail archive-member-unsafe "$name" ;;
        esac
        case "/$name/" in
            */../*) fail archive-member-unsafe "$name" ;;
        esac
        case "$name" in
            *"$(printf '\r')"*) fail archive-member-unsafe "$name" ;;
        esac
    done <<EOF
$names
EOF

    types=$(tar -tvzf "$archive") || fail archive-unreadable "$archive"
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        first=${line%"${line#?}"}
        case "$first" in
            -|d) ;;
            *) fail archive-member-unsafe "$line" ;;
        esac
    done <<EOF
$types
EOF

    tmp=$(mktemp -d "${TMPDIR:-/tmp}/oddytwo-archive.XXXXXX") ||
        fail archive-temp-failed "$archive"
    trap 'rm -rf -- "$tmp"' EXIT HUP INT TERM
    if [ -n "$repo_root" ]; then
        case "$tmp" in
            "$repo_root"/*) fail archive-temp-inside-checkout "$tmp" ;;
        esac
    fi
    tar -C "$tmp" -xzf "$archive" || fail archive-extract-failed "$archive"

    # tar escapes a newline in a member name in its listings, so such a name
    # survives the pre-extraction checks and would split into several
    # non-existent paths under a line-based enumeration. Refuse any extracted
    # path that carries a newline instead of skipping it.
    if newline_path=$(find "$tmp" -type f -path "$(printf '*\n*')"); then
        if [ -n "$newline_path" ]; then
            unsafe_name=$(printf '%s' "${newline_path#"$tmp"/}" | tr '\n' '|')
            fail archive-member-unsafe "$unsafe_name"
        fi
    else
        fail archive-unreadable "$archive"
    fi

    # A member that cannot be read must fail the scan. Do not pipe wc or the
    # digest helper into a filter that would mask their status.
    files=$(find "$tmp" -type f) || fail archive-unreadable "$archive"
    while IFS= read -r file; do
        [ -n "$file" ] || continue
        size=$(wc -c < "$file") || fail archive-unreadable "${file#"$tmp"/}"
        size=$(printf '%s' "$size" | tr -d '[:space:]')
        size_listed "$size" || continue
        actual=$(sha256_file "$file") || fail archive-unreadable "${file#"$tmp"/}"
        if match_digest "$actual"; then
            fail archive-match "${file#"$tmp"/} ($matched_name)"
        fi
    done <<EOF
$files
EOF
}

case "$mode" in
    --index) scan_index ;;
    --history) scan_history ;;
    --archive) scan_archive ;;
    *) usage ;;
esac
