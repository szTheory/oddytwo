#!/bin/sh
# Assert that the README bundled in a release archive is version-free.
#
# Usage: tools/check-bundled-readme.sh <libretro-archive|README.md>
#
# The bundled guide describes the latest download. A hard-coded release tag or
# archive name goes stale the moment the next release is cut, so the release
# workflow rejects one before it reaches users. Plain tool versions such as
# "ES-DE 3.5.0" are not release references and are allowed.
set -eu

[ "$#" -eq 1 ] || {
    printf 'Usage: %s <libretro-archive|README.md>\n' "$0" >&2
    exit 2
}

input=$1
[ -f "$input" ] || {
    printf 'check-bundled-readme: input-missing: %s\n' "$input" >&2
    exit 1
}

scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT

case "$input" in
    *.tar.gz|*.tgz)
        member=$(tar -tzf "$input" | grep -E '(^|/)README\.md$' | head -n 1 || :)
        [ -n "$member" ] || {
            printf 'check-bundled-readme: bundled-readme-missing: no README.md in %s\n' "$input" >&2
            exit 1
        }
        tar -xzf "$input" -C "$scratch" "$member"
        readme="$scratch/$member"
        ;;
    *)
        readme=$input
        ;;
esac

[ -f "$readme" ] || {
    printf 'check-bundled-readme: bundled-readme-missing: %s\n' "$readme" >&2
    exit 1
}

if matches=$(grep -nE \
    '(^|[^A-Za-z0-9])(v[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z][0-9A-Za-z.-]*)?|oddytwo-v?[0-9]+\.[0-9]+\.[0-9]+)' \
    "$readme"); then
    printf 'check-bundled-readme: bundled-readme-versioned: %s names a release version:\n%s\n' \
        "$readme" "$matches" >&2
    exit 1
fi

printf 'check-bundled-readme: ok: %s is version-free\n' "$readme"
