#!/bin/sh
set -eu

if [ "$#" -lt 3 ] || [ "$#" -gt 4 ]; then
    printf '%s\n' 'usage: retroarch-smoke.sh CORE CARTRIDGE OUTPUT_DIRECTORY [OVERLAY]' >&2
    exit 2
fi
core=$1
content=$2
out=$3
overlay=${4:-}
mkdir -p "$out"
available_retroarch=$(dpkg-query -W -f '${Version}' retroarch)
test "$(uname -m)" = x86_64
test "$available_retroarch" = '1.14.0+dfsg-1'
export SDL_AUDIODRIVER=dummy LIBGL_ALWAYS_SOFTWARE=1
export XDG_CONFIG_HOME="$out/config" XDG_DATA_HOME="$out/data" XDG_CACHE_HOME="$out/cache"
mkdir -p "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME"
mkdir "$out/empty-system"
cat > "$out/retroarch.cfg" <<'CFG'
audio_driver = "sdl2"
audio_sync = "true"
config_save_on_exit = "false"
gamemode_enable = "false"
history_list_enable = "false"
input_driver = "x"
input_joypad_driver = "null"
input_player1_b = "z"
input_player1_right = "right"
input_player1_down = "down"
menu_driver = "rgui"
pause_nonactive = "false"
system_directory = "$out/empty-system"
video_driver = "gl"
video_fullscreen = "false"
video_gpu_record = "false"
video_vsync = "false"
CFG
cat > "$out/record.cfg" <<'CFG'
vcodec = "ffv1"
acodec = "flac"
format = "matroska"
pix_fmt = "bgr0"
audio_enable = "true"
threads = "1"
CFG

record_run() {
    name=$1
    frames=$2
    retroarch -v -c "$out/retroarch.cfg" ${overlay:+--appendconfig="$overlay"} \
        -L "$core" --max-frames="$frames" -M noload-nosave \
        --record="$out/$name.mkv" --recordconfig="$out/record.cfg" \
        "$content" >"$out/$name.log" 2>&1 &
    retro_pid=$!
    trap 'kill "$retro_pid" 2>/dev/null || :; wait "$retro_pid" 2>/dev/null || :' EXIT HUP INT TERM
    if [ "$name" = active ]; then
        window=$(timeout 7 xdotool search --sync --onlyvisible --class retroarch | head -n 1)
        test -n "$window" || { cat "$out/$name.log"; return 1; }
        xdotool windowfocus "$window"
        sleep 0.18
        xdotool keydown Right keydown Down
        sleep 0.95
        xdotool keyup Right keyup Down
        sleep 0.22
        xdotool keydown z
        sleep 0.17
        xdotool keyup z
    fi
    wait "$retro_pid" || { cat "$out/$name.log"; return 1; }
    trap - EXIT HUP INT TERM
    # RetroArch 1.14.0 logs this line when it loads content with an appended
    # config file.
    if [ -n "$overlay" ] && ! grep -F \
        "[Config]: Appending config: \"$overlay\"." "$out/$name.log"; then
        cat "$out/$name.log"
        printf 'retroarch-smoke: overlay not appended in the %s run\n' "$name" >&2
        return 1
    fi
}

record_run active 216
record_run neutral 48
python3 -I - "$content" "$out/Bad Docking Beacon.od2p" <<'PY'
from pathlib import Path
import sys

cart = Path(sys.argv[1]).read_bytes()
assert len(cart) == 2048
Path(sys.argv[2]).write_bytes(bytes([cart[0] ^ 1]) + cart[1:])
PY
if retroarch -v -c "$out/retroarch.cfg" -L "$core" --max-frames=12 -M noload-nosave \
    --record="$out/refused.mkv" --recordconfig="$out/record.cfg" \
    "$out/Bad Docking Beacon.od2p" >"$out/refused.log" 2>&1; then
    printf '%s\n' 'malformed cartridge launched' >&2
    exit 1
fi
# A changed preview digest selects stock admission. An empty system directory
# makes the missing BIOS the first refusal, independent of host firmware.
grep -F 'OddyTwo: expected a 1024-byte owner BIOS at o2rom.bin' "$out/refused.log" || {
    cat "$out/refused.log" >&2
    exit 1
}
test ! -s "$out/refused.mkv"

python3 -I - "$out" <<'PY'
import array
import json
from pathlib import Path
import subprocess
import sys

out = Path(sys.argv[1])
frame_size = 360 * 243 * 3

def decode_video(recording):
    states = []
    command = ['ffmpeg', '-nostdin', '-v', 'error', '-i', str(recording),
               '-map', '0:v:0', '-pix_fmt', 'rgb24', '-f', 'rawvideo', '-']
    with subprocess.Popen(command, stdout=subprocess.PIPE) as process:
        while frame := process.stdout.read(frame_size):
            assert len(frame) == frame_size, 'incomplete video frame'
            def pixel(x, y):
                offset = (y * 360 + x) * 3
                return frame[offset:offset + 3].hex()
            assert len(states) < 300, 'unexpected number of video frames'
            if pixel(16, 16) == '00aaaa':
                states.append('docked')
            elif pixel(16, 16) == '000000' and pixel(122, 112) in ('ff00ff', 'ffff00'):
                states.append('start' if pixel(64, 48) == 'ffff00' else 'moving')
            else:
                raise AssertionError('unexpected captured guest pixels')
        assert process.wait() == 0, 'video decoder failed'
    return states

def decode_audio(recording):
    command = ['ffmpeg', '-nostdin', '-v', 'error', '-i', str(recording),
               '-map', '0:a:0', '-f', 's16le', '-']
    return array.array('h', subprocess.check_output(command, timeout=15))

active, neutral = (out / f'{kind}.mkv' for kind in ('active', 'neutral'))
states = decode_video(active)
assert len(states) == 216
move = states.index('moving')
dock = states.index('docked')
restart = states.index('start', dock + 1)
assert states[0] == states[-1] == 'start' and 0 < move < dock < restart
assert 'docked' not in states[restart:], 'guest docked again without input'
assert decode_video(neutral) == ['start'] * 48
cue = decode_audio(active)
silence = decode_audio(neutral)
assert len(cue) > 100000 and len(silence) > 10000 and not any(silence)
nonzero = [index for index, value in enumerate(cue) if value != 0]
assert 1200 <= len(nonzero) <= 2000 and max(cue) >= 30000
assert nonzero[0] > 5000 and nonzero[-1] < len(cue) - 5000
assert nonzero[-1] - nonzero[0] < 5000
print(json.dumps({'active_frames': len(states), 'neutral_frames': 48,
                  'first_movement_frame': move + 1, 'first_docked_frame': dock + 1,
                  'restart_frame': restart + 1, 'audible_interleaved_samples': len(nonzero),
                  'audio_peak': max(cue), 'bad_cartridge': 'refused'}))
PY
retroarch --version | head -n 2
sha256sum "$core"
