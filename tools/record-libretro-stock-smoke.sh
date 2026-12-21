#!/bin/sh
# Record and decode the local-only libretro stock play session.
#
# Runs INSIDE the pinned Debian container, under xvfb. It is never a CTest case
# and never CI evidence: the owner media (BIOS, charset and cartridge) is
# mounted read-only and every recording, log and JSON stays under the evidence
# directory. The host wrapper (tools/run-libretro-stock-smoke.sh) mounts owner
# media at /owner and evidence at /evidence and passes MAX_FRAMES through.
#
# The recorder boots the stock tuple in RetroArch 1.14.0, holds SPACE to enter
# the cart, moves the ship left, pulses Fire for the 60-second Phase 20 window,
# and also records a settled neutral menu run. It decodes both recordings and
# asserts a cart transition, ship movement and a whole-frame signature change.
# The exact external-RAM 0x13 packed-BCD score delta is not exposed through the
# libretro ABI (retro_get_memory_data returns NULL), so the recorder records an
# explicit, owner-visible deferral to the native tools/run-play.sh lane.
set -eu

if [ "$#" -lt 3 ] || [ "$#" -gt 4 ]; then
    printf '%s\n' 'usage: record-libretro-stock-smoke.sh CORE MEDIA_DIR OUTPUT_DIR [MAX_FRAMES]' >&2
    exit 2
fi
core=$1
media=$2
out=$3
max_frames=${4:-3600}
mkdir -p "$out"

test "$(uname -m)" = x86_64
retroarch_version=$(dpkg-query -W -f '${Version}' retroarch)
test "$retroarch_version" = '1.14.0+dfsg-1'
export SDL_AUDIODRIVER=dummy LIBGL_ALWAYS_SOFTWARE=1
export XDG_CONFIG_HOME="$out/config" XDG_DATA_HOME="$out/data" XDG_CACHE_HOME="$out/cache"
mkdir -p "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME"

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
input_player1_left = "left"
menu_driver = "rgui"
pause_nonactive = "false"
video_driver = "gl"
video_fullscreen = "false"
video_gpu_record = "false"
video_vsync = "false"
system_directory = "/owner"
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
    retroarch -v -c "$out/retroarch.cfg" -L "$core" --max-frames="$frames" -M noload-nosave \
        --record="$out/$name.mkv" --recordconfig="$out/record.cfg" \
        "$media/o2_30.bin" >"$out/$name.log" 2>&1 &
    retro_pid=$!
    trap 'kill "$retro_pid" 2>/dev/null || :; wait "$retro_pid" 2>/dev/null || :' EXIT HUP INT TERM
    if [ "$name" = active ]; then
        window=$(timeout 7 xdotool search --sync --onlyvisible --class retroarch | head -n 1)
        test -n "$window" || { cat "$out/$name.log"; return 1; }
        xdotool windowfocus "$window"
        # Start the SPACE keydown before any settle wait: the BIOS polls the
        # keyboard near guest tick 12290 (about 34 ms into the run), and input
        # snapshots apply at slice boundaries. Hold it ~1.5 s to cover the poll.
        # pre-run keydown fallback: if the window only becomes addressable after
        # the poll, focus it as soon as it exists and inject the SPACE keydown
        # before the run starts.
        xdotool keydown space
        sleep 1.5
        xdotool keyup space
        sleep 2
        xdotool keydown Left
        sleep 1
        xdotool keyup Left
        # Pulse Fire about every 0.5 s for the rest of the window, stopping when
        # the recording process exits.
        while kill -0 "$retro_pid" 2>/dev/null; do
            xdotool keydown z 2>/dev/null || break
            sleep 0.05
            xdotool keyup z 2>/dev/null || break
            sleep 0.5
        done
    fi
    wait "$retro_pid" || { cat "$out/$name.log"; return 1; }
    trap - EXIT HUP INT TERM
}

# The active run is the 60-second Phase 20 window (3,600 frames by default).
# The neutral run is 600 frames (about 10 s), long enough for the BIOS boot to
# settle and the SELECT GAME menu to hold with no input.
record_run active "$max_frames"
record_run neutral 600

metrics=$out/metrics.env
python3 -I - "$out" "$max_frames" >"$metrics" <<'PY'
import subprocess
import sys
from pathlib import Path

out = Path(sys.argv[1])
max_frames = int(sys.argv[2])
frame_size = 360 * 243 * 3

# A 23x16 grid of 16x16 block mean luma values (360/16 and 243/16 rounded up).
# ffmpeg's area scaler produces each block's mean directly, keeping the decode
# bounded; the grid indexes match the native 360x243 frame.
block = 16
cols = (360 + block - 1) // block
rows = (243 + block - 1) // block
cells = cols * rows
threshold = 8


def signature(data):
    sig = []
    for offset in range(0, cells * 3, 3):
        r, g, b = data[offset], data[offset + 1], data[offset + 2]
        sig.append((r * 299 + g * 587 + b * 114) // 1000)
    return sig


def decode(recording):
    command = ['ffmpeg', '-nostdin', '-v', 'error', '-i', str(recording),
               '-map', '0:v:0', '-vf', f'scale={cols}:{rows}:flags=area',
               '-pix_fmt', 'rgb24', '-f', 'rawvideo', '-']
    frames = []
    with subprocess.Popen(command, stdout=subprocess.PIPE) as process:
        while True:
            data = process.stdout.read(cells * 3)
            if not data:
                break
            if len(data) != cells * 3:
                raise SystemExit(f'incomplete video frame from {recording.name}')
            frames.append(signature(data))
        if process.wait() != 0:
            raise SystemExit(f'video decoder failed for {recording.name}')
    return frames


def changed_fraction(a, b):
    changed = sum(1 for x, y in zip(a, b) if abs(x - y) > threshold)
    return changed / cells


def median(values):
    ordered = sorted(values)
    middle = len(ordered) // 2
    return ordered[middle]


active = decode(out / 'active.mkv')
neutral = decode(out / 'neutral.mkv')
if len(active) != max_frames:
    raise SystemExit(f'active run decoded {len(active)} frames, expected {max_frames}')
if len(neutral) < 330:
    raise SystemExit(f'neutral run decoded {len(neutral)} frames, expected at least 330')

# Derive the menu baseline from the neutral run, not the active run's first
# frames: frames 300..329 (about 5 s in) are settled at SELECT GAME.
baseline = [median([frame[i] for frame in neutral[300:330]]) for i in range(cells)]

for index in range(330, len(neutral)):
    if changed_fraction(neutral[index], baseline) > 0.20:
        raise SystemExit(
            f'the neutral run left the menu without input at frame {index + 1}')

cart_transition = None
for index, frame in enumerate(active):
    if changed_fraction(frame, baseline) > 0.20:
        cart_transition = index
        break
if cart_transition is None:
    raise SystemExit('the active run never left the SELECT GAME menu (no cart transition)')

# Ship movement: at least two distinct playfield signatures (grid rows 2..12)
# between transition+60 and transition+240 frames.
playfield = [row * cols + column for row in range(2, 13) for column in range(cols)]
start = min(cart_transition + 60, len(active))
end = min(cart_transition + 240, len(active))
representatives = []
for frame in active[start:end]:
    play = [frame[i] for i in playfield]
    distinct = all(
        sum(1 for a, b in zip(play, rep) if abs(a - b) > threshold) / len(play) > 0.20
        for rep in representatives)
    if distinct:
        representatives.append(play)
movement_observed = len(representatives) >= 2
if not movement_observed:
    raise SystemExit('ship movement was not observed in the play window')


def window_mean(frames):
    count = len(frames)
    return [sum(frame[i] for frame in frames) // count for i in range(cells)]


# The whole-frame pre-fire/post-fire difference (ship and UFO motion included),
# not an isolated score read: it may be true without a score change.
pre_fire = window_mean(active[min(cart_transition + 30, len(active)):min(cart_transition + 90, len(active))])
post_fire = window_mean(active[-60:])
changed_block_count = sum(1 for a, b in zip(pre_fire, post_fire) if abs(a - b) > threshold)
frame_region_changed = changed_block_count > 0
if not frame_region_changed:
    raise SystemExit('the pre-fire and post-fire windows did not differ')

print(f'cart_transition_frame={cart_transition + 1}')
print(f'movement_observed={"true" if movement_observed else "false"}')
print(f'frame_region_changed={"true" if frame_region_changed else "false"}')
print(f'changed_block_count={changed_block_count}')
print(f'menu_frames={len(neutral)}')
PY

. "$metrics"

{
    printf '{\n'
    printf '  "schema": "oddytwo-libretro-stock-v1",\n'
    printf '  "status": "pass",\n'
    printf '  "scope": "local-only",\n'
    printf '  "ci_claim": false,\n'
    printf '  "max_frames": %s,\n' "$max_frames"
    printf '  "retroarch_version": "%s",\n' "$retroarch_version"
    printf '  "menu_frames": %s,\n' "$menu_frames"
    printf '  "cart_transition_frame": %s,\n' "$cart_transition_frame"
    printf '  "movement_observed": %s,\n' "$movement_observed"
    printf '  "frame_region_changed": %s,\n' "$frame_region_changed"
    printf '  "changed_block_count": %s,\n' "$changed_block_count"
    printf '  "score_delta_status": "deferred",\n'
    printf '  "score_delta_reason": "external RAM 0x13 is not exposed through the libretro ABI; tools/run-play.sh asserts the packed-BCD delta"\n'
    printf '}\n'
} >"$out/observations.json"

printf 'libretro stock smoke: pass — cart transition at frame %s, movement %s, frame region changed in %s blocks; score delta deferred (external RAM 0x13 is not exposed through the libretro ABI; tools/run-play.sh asserts the packed-BCD delta)\n' \
    "$cart_transition_frame" "$movement_observed" "$changed_block_count"
