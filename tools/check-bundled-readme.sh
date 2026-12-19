#!/bin/sh
# Fail closed if the bundled README names a release version or tag.
#
# The packaged README is the first thing a downloader reads, so a pinned
# version there becomes a shipped defect: the text ages out with every
# release. This check rejects any v/V-prefixed version token with two or more
# components, any OddyTwo or release identifier followed by a dotted version
# (with or without the word "version"), any releases/download/<version> path,
# and any releases/tag/ link, wherever they appear, including across a line
# wrap. Bare third-party versions such as ES-DE 3.5.0 or RetroArch 1.22.2 are
# intentionally permitted, so a bare x.y.z token with no v/V prefix and no
# OddyTwo/release context is not caught. It is invoked by
# tools/package-libretro.sh on the staged README.md before the archive is
# created.
set -eu

if [ "$#" -ne 1 ]; then
    printf '%s\n' "Usage: $0 <README path>" >&2
    exit 2
fi

readme=$1
if [ ! -f "$readme" ] || [ ! -r "$readme" ]; then
    printf '%s\n' "bundled README is missing or unreadable: $readme" >&2
    exit 1
fi

# Two passes per pattern. The line pass names the offending lines; the
# stripped pass catches a token split across a source line wrap, which the
# line pass cannot see. Either pass matching fails closed.
scan() {
    pattern=$1
    cause=$2
    line_matches=$(grep -n -E "$pattern" "$readme" || true)
    if [ -n "$line_matches" ]; then
        printf '%s\n%s\n' "bundled README $cause:" "$line_matches" >&2
        return 1
    fi
    if tr -d '\n' < "$readme" | grep -q -E "$pattern"; then
        printf '%s\n' "bundled README $cause: token split across a line wrap" >&2
        return 1
    fi
    return 0
}

scan '[vV][0-9]+\.[0-9]+(\.[0-9]+)?' 'names a release version' || exit 1
scan '([Oo]ddy[Tt]wo|[Rr]elease)[^0-9]{0,8}([Vv]ersion[^0-9]{0,8})?[0-9]+\.[0-9]+(\.[0-9]+)?' 'names a release version' || exit 1
scan 'releases/download/[0-9]+\.[0-9]+(\.[0-9]+)?' 'names a release version' || exit 1
scan 'releases/tag/' 'links a release tag' || exit 1

printf '%s\n' 'bundled README is version-free.'
