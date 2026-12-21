#!/bin/sh
# Run the owner-media play lane against owner media.
#
# Owner media lives outside tracked files (ignored .local/stock/ by default).
# When the media directory or any of the three files is absent, this script
# prints an explicit not-run line and exits 0. It is never a required CTest
# case and must never be registered with add_test or the required inventory.
#
# Scripts:
#   bring-up   boot the stock tuple, prove SELECT GAME within 300 frames with
#              the 11 guide-position glyph cells, then prove SPACE enters the
#              cart at 0x408 with A=0x0C and reaches 0x500.
#   key        run only the scheduled key-entry invocation.
#   admission  run the no-key, wrong-key and admission controls; every control
#              must fail for its intended reason.
set -eu

usage() {
    printf 'Usage: %s --binary <path> [--media <dir>] [--bios <path>] [--cart <path>] [--charset <path>] [--output-dir <dir>] [--script bring-up|key|admission] [--control <name>]\n' "$0" >&2
    exit 2
}

fail() {
    cause=$1
    shift
    printf 'run-play: %s: %s\n' "$cause" "$*" >&2
    exit 1
}

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
media=${ODDYTWO_STOCK_DIR:-$root/.local/stock}
bios=
cart=
charset=
binary=
output_dir=$root/.local/play
script=bring-up
control=

while [ "$#" -gt 0 ]; do
    case "$1" in
        --media) [ "$#" -ge 2 ] || usage; media=$2; shift 2 ;;
        --bios) [ "$#" -ge 2 ] || usage; bios=$2; shift 2 ;;
        --cart) [ "$#" -ge 2 ] || usage; cart=$2; shift 2 ;;
        --charset) [ "$#" -ge 2 ] || usage; charset=$2; shift 2 ;;
        --binary) [ "$#" -ge 2 ] || usage; binary=$2; shift 2 ;;
        --output-dir) [ "$#" -ge 2 ] || usage; output_dir=$2; shift 2 ;;
        --script) [ "$#" -ge 2 ] || usage; script=$2; shift 2 ;;
        --control) [ "$#" -ge 2 ] || usage; control=$2; shift 2 ;;
        *) usage ;;
    esac
done

[ -n "$bios" ] || bios=$media/o2rom.bin
[ -n "$cart" ] || cart=$media/o2_30.bin
[ -n "$charset" ] || charset=$media/charset_i8244.bin

if [ ! -d "$media" ] || [ ! -f "$bios" ] || [ ! -f "$cart" ] || [ ! -f "$charset" ]; then
    mkdir -p "$output_dir"
    printf '{"schema": "oddytwo-play-v1", "status": "not run — owner media absent"}\n' \
        >"$output_dir/not-run.json"
    printf '%s\n' 'not run — owner media absent'
    exit 0
fi

[ -n "$binary" ] || fail binary-required 'the runner has no default census executable; pass --binary'
[ -x "$binary" ] || fail binary-not-executable "$binary is not executable"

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
    if [ -f "$media/SHA256SUMS" ]; then
        value=$(awk -v name="$base" '
            {
                candidate = $2
                sub(/^\*/, "", candidate)
                if (candidate == name) { print $1; exit }
            }
        ' "$media/SHA256SUMS")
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

mkdir -p "$output_dir"

# json_field prints the raw value token (integer or null) for a top-level or
# checkpoint field. Field names are unique in the fixed-order report.
json_field() {
    file=$1
    field=$2
    value=$(awk -v key="\"$field\":" '
        index($0, key) == 0 { next }
        {
            text = $0
            sub(/^[^:]*:[ \t]*/, "", text)
            sub(/[ \t]*,.*$/, "", text)
            print text
            exit
        }
    ' "$file")
    printf '%s\n' "$value"
}

# json_int extracts an integer field and fails on null or missing.
json_int() {
    file=$1
    field=$2
    value=$(json_field "$file" "$field")
    case "$value" in
        ''|null)
            fail "field-$field" "expected an integer in $file (found '${value:-missing}')"
            ;;
        *[!0-9]*)
            fail "field-$field" "expected an integer in $file (found '$value')"
            ;;
    esac
    printf '%s\n' "$value"
}

expect_fragment() {
    file=$1
    fragment=$2
    grep -q -- "$fragment" "$file" || fail "assert-$fragment" "expected '$fragment' in $file"
}

reject_fragment() {
    file=$1
    fragment=$2
    if grep -q -- "$fragment" "$file"; then
        fail "assert-$fragment" "unexpected '$fragment' in $file"
    fi
}

expect_null() {
    file=$1
    field=$2
    expect_fragment "$file" "\"$field\": null"
}

expect_at_most() {
    file=$1
    field=$2
    bound=$3
    value=$(json_int "$file" "$field")
    [ "$value" -le "$bound" ] || fail "assert-$field" "$field=$value exceeds $bound in $file"
}

# run_census stages the report with mktemp, invokes the census binary with the
# media paths, digests and extra arguments, then moves the staged file into
# place atomically.
run_census() {
    report=$1
    shift
    stage=$(mktemp "${TMPDIR:-/tmp}/oddytwo-play.XXXXXX")
    if ! "$binary" --bios "$bios" --cart "$cart" --charset "$charset" \
        --bios-digest "$bios_digest" --cart-digest "$cart_digest" \
        --charset-digest "$charset_digest" --output "$stage" "$@"; then
        rm -f -- "$stage"
        fail run-failed "census invocation failed for $report"
    fi
    mv -- "$stage" "$report"
    printf '%s\n' "report: $report"
}

# The SPACE contact is keyboard row 1, mask 0x10, which the BIOS decodes to
# row*8 + column = 0x0C. The press lands at tick 7984; the release must stay
# past the BIOS key poll (observed cart entry near tick 12290), because input
# snapshots are applied at slice boundaries. Releasing at tick 8500 would apply
# the release at the 12288 boundary and the poll would see no key.
schedule_press_tick=7984
schedule_release_tick=20000

write_key_schedule() {
    path=$1
    printf '%s key 1 0x10\n%s key 1 0x00\n' \
        "$schedule_press_tick" "$schedule_release_tick" >"$path"
}

bring_up_run() {
    report=$output_dir/select-game.json
    run_census "$report" --frames 300 --work-limit 2000000
    expect_fragment "$report" '"stop_reason": "target-reached"'
    expect_null "$report" first_trap
    expect_null "$report" unhandled_vdc_read
    expect_null "$report" unhandled_vdc_write
    json_int "$report" select_game_tick >/dev/null
    expect_at_most "$report" select_game_frame 300
    [ "$(json_int "$report" select_game_glyph_cells)" -eq 11 ] ||
        fail assert-glyph-cells "select_game_glyph_cells is not 11 in $report"
    [ "$(json_int "$report" select_game_glyph_mismatches)" -eq 0 ] ||
        fail assert-glyph-mismatches "select_game_glyph_mismatches is not 0 in $report"
    expect_null "$report" cart_entry_tick
    printf 'bring-up: SELECT GAME at tick %s (frame %s), %s cells, %s mismatches\n' \
        "$(json_int "$report" select_game_tick)" \
        "$(json_int "$report" select_game_frame)" \
        "$(json_int "$report" select_game_glyph_cells)" \
        "$(json_int "$report" select_game_glyph_mismatches)"
}

key_entry_run() {
    schedule=$output_dir/key-entry.schedule
    write_key_schedule "$schedule"
    report=$output_dir/key-entry.json
    run_census "$report" --frames 300 --work-limit 2000000 --schedule "$schedule"
    expect_fragment "$report" '"stop_reason": "target-reached"'
    expect_null "$report" first_trap
    entry_tick=$(json_int "$report" cart_entry_tick)
    start_tick=$(json_int "$report" cart_start_tick)
    accumulator=$(json_int "$report" cart_entry_accumulator)
    [ "$accumulator" -eq 12 ] ||
        fail assert-cart-accumulator "cart_entry_accumulator is $accumulator, not 12 in $report"
    expect_at_most "$report" select_game_frame 300
    printf 'key-entry: cart entry at tick %s with A=%s, cart start at tick %s\n' \
        "$entry_tick" "$accumulator" "$start_tick"
}

# ---- admission controls -----------------------------------------------------

control_no_key() {
    schedule=$output_dir/no-key.schedule
    : >"$schedule"
    report=$output_dir/control-no-key.json
    run_census "$report" --frames 300 --work-limit 2000000 --schedule "$schedule"
    expect_null "$report" cart_entry_tick
    expect_null "$report" cart_start_tick
    printf 'control no-key: no cart entry (intended)\n'
}

control_wrong_key() {
    schedule=$output_dir/wrong-key.schedule
    # Row 0 mask 0x02 is the documented '1' contact, not SPACE (row 1 mask 0x10).
    printf '%s key 0 0x02\n%s key 0 0x00\n' \
        "$schedule_press_tick" "$schedule_release_tick" >"$schedule"
    report=$output_dir/control-wrong-key.json
    run_census "$report" --frames 300 --work-limit 2000000 --schedule "$schedule"
    entry=$(json_field "$report" cart_entry_tick)
    if [ "$entry" = "null" ]; then
        printf 'control wrong-key: no cart entry (intended)\n'
        return 0
    fi
    accumulator=$(json_int "$report" cart_entry_accumulator)
    [ "$accumulator" -ne 12 ] ||
        fail wrong-key-rescued "wrong key entered the cart with A=12"
    printf 'control wrong-key: entered at tick %s with A=%s, not 12 (intended)\n' \
        "$entry" "$accumulator"
}

zero_digest=0000000000000000000000000000000000000000000000000000000000000000

# run_admission_control invokes the census directly and asserts a digest
# refusal: non-zero exit, the named admission message, and no report file.
run_admission_control() {
    name=$1
    bios_value=$2
    cart_value=$3
    charset_value=$4
    cart_path=$5
    report=$output_dir/control-$name.json
    log=$output_dir/control-$name.log
    rm -f -- "$report" "$log"
    set +e
    "$binary" --bios "$bios" --cart "$cart_path" --charset "$charset" \
        --bios-digest "$bios_value" --cart-digest "$cart_value" \
        --charset-digest "$charset_value" --frames 300 --work-limit 2000000 \
        --output "$report" >"$log" 2>&1
    status=$?
    set -e
    if [ "$status" -eq 0 ]; then
        fail "control-$name-rescued" "$name returned 0; admission should have refused"
    fi
    grep -q 'admission refused: digest-mismatch' "$log" ||
        fail "control-$name-reason" "$name did not report digest-mismatch (see $log)"
    if [ -e "$report" ]; then
        fail "control-$name-report" "$name wrote a report despite the refusal"
    fi
    printf 'control %s: refused with digest-mismatch (intended)\n' "$name"
}

control_wrong_bios() {
    run_admission_control wrong-bios "$zero_digest" "$cart_digest" "$charset_digest" "$cart"
}

control_wrong_charset() {
    run_admission_control wrong-charset "$bios_digest" "$cart_digest" "$zero_digest" "$cart"
}

control_wrong_cart() {
    run_admission_control wrong-cart "$bios_digest" "$zero_digest" "$charset_digest" "$cart"
}

# corrupt_byte copies a file and flips its first byte without a third tool:
# read the byte with od, choose a different value, write it back with dd.
corrupt_byte() {
    source=$1
    destination=$2
    cp -- "$source" "$destination"
    first=$(dd if="$destination" bs=1 count=1 2>/dev/null | od -An -tu1 | tr -d ' ')
    if [ "$first" = "0" ]; then
        replacement=255
    else
        replacement=0
    fi
    printf "\\$(printf '%03o' "$replacement")" |
        dd of="$destination" bs=1 count=1 conv=notrunc 2>/dev/null
}

control_corrupt_cart() {
    corrupt=$output_dir/corrupt-cart.bin
    corrupt_byte "$cart" "$corrupt"
    # Pass the original SHA256SUMS digest for the corrupted span.
    run_admission_control corrupt-cart "$bios_digest" "$cart_digest" "$charset_digest" "$corrupt"
}

run_controls() {
    case "$control" in
        '') control_no_key; control_wrong_key; control_wrong_bios; \
            control_wrong_charset; control_wrong_cart; control_corrupt_cart ;;
        no-key) control_no_key ;;
        wrong-key) control_wrong_key ;;
        wrong-bios) control_wrong_bios ;;
        wrong-charset) control_wrong_charset ;;
        wrong-cart) control_wrong_cart ;;
        corrupt-cart) control_corrupt_cart ;;
        *) fail unknown-control "$control" ;;
    esac
    printf 'admission: every control failed for its intended reason\n'
}

case "$script" in
    bring-up) bring_up_run; key_entry_run ;;
    key) key_entry_run ;;
    admission) run_controls ;;
    *) usage ;;
esac

printf '%s\n' "play lane complete: $output_dir"
