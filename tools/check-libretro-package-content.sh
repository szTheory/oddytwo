#!/bin/sh
# Fail closed on wrong libretro package contents, judged from the sources.
#
# Packaging runs only on tags and the release pull request, so this reads the
# tracked inputs of the archive and needs no build: the RetroArch overlay, the
# ES-DE entry and the core info. The first broken rule is reported as
# "libretro_package_content: CAUSE: detail".
set -eu

if [ "$#" -gt 1 ]; then
    printf '%s\n' "Usage: $0 [source tree root]" >&2
    exit 2
fi
if [ "$#" -eq 1 ]; then
    root=$1
else
    root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
fi
overlay=$root/packaging/libretro/oddytwo-preview.cfg
systems=$root/packaging/libretro/es_systems.xml
info=$root/src/libretro/oddytwo_libretro.info

fail() {
    printf '%s\n' "libretro_package_content: $1: $2" >&2
    exit 1
}

for input in "$overlay" "$systems" "$info"; do
    [ -f "$input" ] && [ -r "$input" ] || fail missing-input "$input"
done

# The overlay holds exactly three settings. RetroArch acts on #include and
# #reference lines, so those are settings here and not comments.
combo=0
quit=0
save=0
while IFS= read -r line || [ -n "$line" ]; do
    setting=$(printf '%s' "$line" | sed 's/^[[:space:]]*//;s/[[:space:]]*$//')
    case "$setting" in
        '') ;;
        '#include'*|'#reference'*) fail unexpected-setting "$setting" ;;
        '#'*) ;;
        libretro_directory*|libretro_info_path*)
            fail core-path-override "$setting" ;;
        input_menu_toggle_gamepad_combo*)
            [ "$setting" = 'input_menu_toggle_gamepad_combo = "2"' ] ||
                fail menu-combo "$setting"
            combo=$((combo + 1)) ;;
        quit_on_close_content*)
            [ "$setting" = 'quit_on_close_content = "2"' ] ||
                fail quit-on-close "$setting"
            quit=$((quit + 1)) ;;
        config_save_on_exit*)
            [ "$setting" = 'config_save_on_exit = "false"' ] ||
                fail config-save "$setting"
            save=$((save + 1)) ;;
        *) fail unexpected-setting "$setting" ;;
    esac
done < "$overlay"
[ "$combo" -eq 1 ] || fail menu-combo "expected the L3+R3 line once, found $combo"
[ "$quit" -eq 1 ] || fail quit-on-close "expected the setting once, found $quit"
[ "$save" -eq 1 ] || fail config-save "expected the setting once, found $save"

python3 -I - "$systems" <<'PY'
import re
import sys
from xml.etree import ElementTree


def fail(cause, detail):
    print(f"libretro_package_content: {cause}: {detail}", file=sys.stderr)
    raise SystemExit(1)


with open(sys.argv[1], encoding="utf-8") as source:
    text = source.read()
# ES-DE puts <loadExclusive/> beside <systemList>, which is not one XML
# document, so look for it under a wrapper before parsing the file itself.
body = re.sub(r"\A<\?xml[^>]*\?>", "", text)
try:
    wrapped = ElementTree.fromstring(f"<wrapper>{body}</wrapper>")
except ElementTree.ParseError as error:
    fail("es-xml", error)
if next(wrapped.iter("loadExclusive"), None) is not None:
    fail("es-load-exclusive", "the entry must add to the bundled systems")
try:
    document = ElementTree.parse(sys.argv[1]).getroot()
except ElementTree.ParseError as error:
    fail("es-xml", error)
if document.tag != "systemList":
    fail("es-xml", f"expected a systemList, found {document.tag}")
systems = list(document.iter("system"))
if any((system.findtext("name") or "").strip() == "odyssey2" for system in systems):
    fail("es-overrides-bundled", "a system named odyssey2 replaces the bundled one")
extensions = ".od2p .bin .BIN .rom .ROM"
if len(systems) != 1 or systems[0].findtext("extension") != extensions:
    fail("es-extensions", f"expected one system listing {extensions}")
command = systems[0].findtext("command") or ""
for needed in ("oddytwo-preview.cfg", "oddytwo_libretro.so", "%ROM%"):
    if needed not in command:
        fail("es-command", f"the command does not name {needed}")
PY

# Both files are optional, so the preview still loads without them. No MD5:
# the tracked evidence for these files is SHA-256.
info_line() {
    if [ "$(grep -c "^$1[[:space:]]*=" "$info")" -ne 1 ] ||
        ! grep -qxF "$1 = $2" "$info"; then
        fail info-firmware "expected $1 = $2"
    fi
}
info_line firmware_count 2
info_line firmware0_path '"o2rom.bin"'
info_line firmware0_opt '"true"'
info_line firmware1_path '"charset_i8244.bin"'
info_line firmware1_opt '"true"'
if grep -qi 'md5' "$info"; then
    fail info-firmware 'the core info names an MD5'
fi

printf '%s\n' 'libretro_package_content: PASS'
