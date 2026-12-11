#!/bin/sh
set -eu

check_paths() {
    if [ "$mode" = --index ]; then
        git ls-files -- "$@"
    else
        git log --full-history -1 --format=%H "$revision" -- "$@"
    fi
}

mode=${1:-}
case "$mode" in
    --index) [ "$#" -eq 1 ] ;;
    --history)
        [ "$#" -eq 2 ]
        revision=$(git rev-parse --verify --end-of-options "$2^{commit}")
        if [ "$(git rev-parse --is-shallow-repository)" != false ]; then
            printf '%s\n' 'Public history check requires a complete checkout.' >&2
            exit 1
        fi
        ;;
    *) printf '%s\n' "Usage: $0 --index | --history <commit>" >&2; exit 2 ;;
esac

blocked=$(check_paths .planning .local .gsd \
    ':(icase,glob)**/*.rom' ':(icase,glob)**/*.bin' \
    ':(icase,glob)**/*.od2p' \
    ':(icase,glob)**/*.sav' ':(icase,glob)**/*.srm' ':(icase,glob)**/*.log')
if [ -n "$blocked" ]; then
    printf '%s\n' 'Public Git contains a reserved private path or file type.' >&2
    exit 1
fi
