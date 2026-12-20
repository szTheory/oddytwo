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

repo_root=$(git rev-parse --show-toplevel 2>/dev/null) || fail not-a-repository ''

# The digest list is excluded from its own scan by repository-relative path.
list_rel=
list_dir=$(CDPATH='' cd -- "$(dirname -- "$list")" 2>/dev/null && pwd) || list_dir=
if [ -n "$list_dir" ]; then
    list_abs="$list_dir/$(basename -- "$list")"
    case "$list_abs" in
        "$repo_root"/*) list_rel=${list_abs#"$repo_root"/} ;;
    esac
fi

scan_index() {
    tab=$(printf '\t')
    listing=$(git ls-files -s -z | tr '\000' '\n')
    while IFS= read -r entry; do
        [ -n "$entry" ] || continue
        meta=${entry%%"$tab"*}
        path=${entry#*"$tab"}
        if [ -n "$list_rel" ] && [ "$path" = "$list_rel" ]; then
            continue
        fi
        set -- $meta
        mode_bits=$1
        oid=$2
        case "$mode_bits" in
            100644|100755) ;;
            *) continue ;;
        esac
        size=$(git cat-file -s "$oid") || fail index-unreadable "$path"
        size_listed "$size" || continue
        actual=$(git cat-file blob "$oid" | sha256_stream) ||
            fail index-unreadable "$path"
        if match_digest "$actual"; then
            fail index-match "$path ($matched_name)"
        fi
    done <<EOF
$listing
EOF
}

# A release is cut from main and CI checks out the full history, so
# --history HEAD covers every commit the release depends on. A blob that only
# exists on an unmerged branch is not part of a release and is outside this
# mode's contract.
scan_history() {
    revision=$(git rev-parse --verify --end-of-options "$argument^{commit}" 2>/dev/null) ||
        fail history-unresolved "$argument"
    if [ "$(git rev-parse --is-shallow-repository)" != false ]; then
        fail history-requires-complete-checkout "$argument"
    fi
    list_oid=
    if [ -n "$list_rel" ]; then
        list_oid=$(git rev-parse --verify --end-of-options "$revision:$list_rel" 2>/dev/null) ||
            list_oid=
    fi
    oids=$(git rev-list --objects "$revision" | cut -d' ' -f1)
    batch=$(printf '%s\n' "$oids" |
        git cat-file --batch-check='%(objectname) %(objecttype) %(objectsize)') ||
        fail history-unreadable "$argument"
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        set -- $line
        oid=$1
        kind=$2
        size=$3
        [ "$kind" = blob ] || continue
        if [ -n "$list_oid" ] && [ "$oid" = "$list_oid" ]; then
            continue
        fi
        size_listed "$size" || continue
        actual=$(git cat-file blob "$oid" | sha256_stream) ||
            fail history-unreadable "$oid"
        if match_digest "$actual"; then
            fail history-match "$oid ($matched_name)"
        fi
    done <<EOF
$batch
EOF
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
    case "$tmp" in
        "$repo_root"/*) fail archive-temp-inside-checkout "$tmp" ;;
    esac
    tar -C "$tmp" -xzf "$archive" || fail archive-extract-failed "$archive"

    files=$(find "$tmp" -type f)
    while IFS= read -r file; do
        [ -n "$file" ] || continue
        size=$(wc -c < "$file" | tr -d ' ')
        size_listed "$size" || continue
        actual=$(sha256_file "$file") || fail archive-unreadable "$file"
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
