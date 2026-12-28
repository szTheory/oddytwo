#!/bin/sh
# Run the local-only libretro stock smoke against owner media.
#
# LOCAL ONLY. This script is never a CTest case, is never referenced by a
# workflow, and never claims CI evidence. Owner media (the NTSC BIOS, the 8244
# charset and a commercial cartridge) is protected and cannot enter CI.
# Everything it writes stays under ignored .local/verification/libretro-stock/;
# the tracked tree receives only this script and one-way digests in docs.
#
# With owner media present it drives the pinned Debian container: build the
# core (or mount a supplied one), then run the recorder under xvfb. With any
# owner media file absent it writes not-run.json, prints the exact line
# "not run — owner media absent", and exits 0.
set -eu

usage() {
    printf 'Usage: %s [--media <dir>] [--bios <path>] [--cart <path>] [--charset <path>] [--core <path>] [--output-dir <dir>] [--max-frames N] [--image <ref>]\n' "$0" >&2
    exit 2
}

fail() {
    cause=$1
    shift
    printf 'run-libretro-stock-smoke: %s: %s\n' "$cause" "$*" >&2
    exit 1
}

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
media=${ODDYTWO_STOCK_DIR:-$root/.local/stock}
bios=
cart=
charset=
core=
output_dir=$root/.local/verification/libretro-stock
max_frames=3600
image=debian@sha256:e67eeead736ff7bbe258ef088bff683635c561b1fcfefad0806c1df4ab49ce0e

while [ "$#" -gt 0 ]; do
    case "$1" in
        --media) [ "$#" -ge 2 ] || usage; media=$2; shift 2 ;;
        --bios) [ "$#" -ge 2 ] || usage; bios=$2; shift 2 ;;
        --cart) [ "$#" -ge 2 ] || usage; cart=$2; shift 2 ;;
        --charset) [ "$#" -ge 2 ] || usage; charset=$2; shift 2 ;;
        --core) [ "$#" -ge 2 ] || usage; core=$2; shift 2 ;;
        --output-dir) [ "$#" -ge 2 ] || usage; output_dir=$2; shift 2 ;;
        --max-frames) [ "$#" -ge 2 ] || usage; max_frames=$2; shift 2 ;;
        --image) [ "$#" -ge 2 ] || usage; image=$2; shift 2 ;;
        *) usage ;;
    esac
done

[ -n "$bios" ] || bios=$media/o2rom.bin
[ -n "$cart" ] || cart=$media/o2_30.bin
[ -n "$charset" ] || charset=$media/charset_i8244.bin

mkdir -p "$output_dir"

# The not-run contract matches tools/run-census.sh and tools/run-play.sh: an
# absent media tuple is not a failure and is never reported as passed.
if [ ! -f "$bios" ] || [ ! -f "$cart" ] || [ ! -f "$charset" ]; then
    printf '{"schema": "oddytwo-libretro-stock-v1", "status": "not run — owner media absent", "scope": "local-only", "ci_claim": false}\n' \
        >"$output_dir/not-run.json"
    printf '%s\n' 'not run — owner media absent'
    exit 0
fi

# Clear derived evidence from any prior run so a failed container run cannot
# fold stale observations or a stale core digest into this run's summary.
rm -f -- "$output_dir/observations.json" "$output_dir/core.sha256" \
    "$output_dir/metrics.env" "$output_dir/active.mkv" "$output_dir/neutral.mkv" \
    "$output_dir/reset.mkv" "$output_dir/active.log" "$output_dir/neutral.log" \
    "$output_dir/reset.log"

# Resolve every media file to an absolute path. The container mounts each file
# at its fixed in-container name, and docker requires an absolute bind source.
# The SHA256SUMS lookup below is keyed by basename, so it is only trusted for a
# file that actually lives in the media directory; an override elsewhere is
# hashed directly so its summary digest describes the bytes that were booted.
canonical_file() {
    dir=$(CDPATH='' cd -- "$(dirname -- "$1")" && pwd) || return 1
    printf '%s/%s\n' "$dir" "$(basename -- "$1")"
}
bios=$(canonical_file "$bios") || fail media-path "$bios has no readable directory"
cart=$(canonical_file "$cart") || fail media-path "$cart has no readable directory"
charset=$(canonical_file "$charset") || fail media-path "$charset has no readable directory"
media_dir=$(CDPATH='' cd -- "$media" 2>/dev/null && pwd) || media_dir=

sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum -- "$1" | awk '{print $1}'
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 -- "$1" | awk '{print $1}'
    else
        fail digest-tool 'neither sha256sum nor shasum is available'
    fi
}

digest_for() {
    file=$1
    base=$(basename -- "$file")
    file_dir=$(CDPATH='' cd -- "$(dirname -- "$file")" && pwd) || file_dir=
    if [ -n "$media_dir" ] && [ "$file_dir" = "$media_dir" ] &&
        [ -f "$media_dir/SHA256SUMS" ]; then
        value=$(awk -v name="$base" '
            {
                candidate = $2
                sub(/^\*/, "", candidate)
                if (candidate == name) { print $1; exit }
            }
        ' "$media_dir/SHA256SUMS")
        if [ -n "$value" ]; then
            printf '%s\n' "$value"
            return 0
        fi
    fi
    sha256_of "$file"
}

bios_digest=$(digest_for "$bios")
cart_digest=$(digest_for "$cart")
charset_digest=$(digest_for "$charset")

core_dir=
core_name=
if [ -n "$core" ]; then
    [ -f "$core" ] || fail core-absent "$core is not a file"
    core_dir=$(CDPATH='' cd -- "$(dirname -- "$core")" && pwd)
    core_name=$(basename -- "$core")
fi

# The inner script runs in the pinned container. It installs only the pinned
# Debian apt set from ci.yml plus container-only build tools, then either uses
# the supplied core or builds it under /tmp. Nothing is written into /src.
container_script='
max_frames=$1
core_name=$2
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -qy --no-install-recommends \
    retroarch=1.14.0+dfsg-1 ffmpeg=7:5.1.9-0+deb12u1 \
    xvfb=2:21.1.7-3+deb12u13 xdotool=1:3.20160805.1-5 \
    xauth=1:1.1.2-1 libgl1-mesa-dri=22.3.6-1+deb12u2 \
    python3=3.11.2-1+b1 cmake gcc make libc6-dev
if [ -n "$core_name" ]; then
    core=/core/$core_name
else
    cmake -S /src -B /tmp/build -DODDYTWO_LIBRETRO=ON -DBUILD_TESTING=OFF -DCMAKE_BUILD_TYPE=Release
    cmake --build /tmp/build --target oddytwo_libretro --parallel
    core=/tmp/build/oddytwo_libretro.so
fi
sha256sum "$core" | awk "{print \$1}" > /evidence/core.sha256
xvfb-run -a -s "-screen 0 800x600x24 -nolisten tcp" \
    sh /verify/record-libretro-stock-smoke.sh "$core" /owner /evidence "$max_frames" \
    /src/packaging/libretro/oddytwo-preview.cfg
'

status=pass
if [ -n "$core" ]; then
    docker run --rm --platform linux/amd64 \
        --mount "type=bind,source=$root,target=/src,readonly" \
        --mount "type=bind,source=$bios,target=/owner/o2rom.bin,readonly" \
        --mount "type=bind,source=$charset,target=/owner/charset_i8244.bin,readonly" \
        --mount "type=bind,source=$cart,target=/owner/o2_30.bin,readonly" \
        --mount "type=bind,source=$output_dir,target=/evidence" \
        --mount "type=bind,source=$root/tools,target=/verify,readonly" \
        --mount "type=bind,source=$core_dir,target=/core,readonly" \
        "$image" sh -ec "$container_script" oddytwo-stock-smoke "$max_frames" "$core_name" \
        || status=fail
else
    docker run --rm --platform linux/amd64 \
        --mount "type=bind,source=$root,target=/src,readonly" \
        --mount "type=bind,source=$bios,target=/owner/o2rom.bin,readonly" \
        --mount "type=bind,source=$charset,target=/owner/charset_i8244.bin,readonly" \
        --mount "type=bind,source=$cart,target=/owner/o2_30.bin,readonly" \
        --mount "type=bind,source=$output_dir,target=/evidence" \
        --mount "type=bind,source=$root/tools,target=/verify,readonly" \
        "$image" sh -ec "$container_script" oddytwo-stock-smoke "$max_frames" "" \
        || status=fail
fi

# json_field prints the raw JSON value token for a top-level field in the
# recorder's fixed-order observations.json. Missing files or fields read null.
json_field() {
    file=$1
    field=$2
    if [ ! -f "$file" ]; then
        printf 'null\n'
        return 0
    fi
    value=$(awk -v key="\"$field\":" '
        index($0, key) == 0 { next }
        {
            text = $0
            sub(/^[^:]*:[ \t]*/, "", text)
            sub(/[ \t]*,?$/, "", text)
            print text
            exit
        }
    ' "$file")
    printf '%s\n' "${value:-null}"
}

core_sha256=null
if [ -f "$output_dir/core.sha256" ]; then
    core_sha256="\"$(cat "$output_dir/core.sha256")\""
fi

observations=$output_dir/observations.json
summary=$output_dir/summary.json
{
    printf '{\n'
    printf '  "schema": "oddytwo-libretro-stock-v1",\n'
    printf '  "status": "%s",\n' "$status"
    printf '  "scope": "local-only",\n'
    printf '  "ci_claim": false,\n'
    printf '  "bios_sha256": "%s",\n' "$bios_digest"
    printf '  "charset_sha256": "%s",\n' "$charset_digest"
    printf '  "cart_sha256": "%s",\n' "$cart_digest"
    printf '  "core_sha256": %s,\n' "$core_sha256"
    printf '  "max_frames": %s,\n' "$max_frames"
    printf '  "retroarch_version": %s,\n' "$(json_field "$observations" retroarch_version)"
    printf '  "menu_frames": %s,\n' "$(json_field "$observations" menu_frames)"
    printf '  "cart_transition_frame": %s,\n' "$(json_field "$observations" cart_transition_frame)"
    printf '  "movement_observed": %s,\n' "$(json_field "$observations" movement_observed)"
    printf '  "ship_x_min": %s,\n' "$(json_field "$observations" ship_x_min)"
    printf '  "ship_x_max": %s,\n' "$(json_field "$observations" ship_x_max)"
    printf '  "frame_region_changed": %s,\n' "$(json_field "$observations" frame_region_changed)"
    printf '  "changed_block_count": %s,\n' "$(json_field "$observations" changed_block_count)"
    printf '  "reset_returned_to_menu": %s,\n' "$(json_field "$observations" reset_returned_to_menu)"
    printf '  "reset_reentry": %s,\n' "$(json_field "$observations" reset_reentry)"
    printf '  "score_delta_status": "deferred",\n'
    printf '  "score_delta_reason": "external RAM 0x13 packed-BCD delta is not exposed through the libretro ABI; tools/run-play.sh is the authority"\n'
    printf '}\n'
} >"$summary"

if [ "$status" = pass ]; then
    printf 'libretro stock smoke: pass (%s)\n' "$summary"
else
    printf 'libretro stock smoke: fail (%s)\n' "$summary" >&2
    exit 1
fi
