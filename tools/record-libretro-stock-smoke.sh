#!/bin/sh
# Record and decode the local-only libretro stock play session.
#
# Runs INSIDE the pinned Debian container, under xvfb. It is never a CTest case
# and never CI evidence: the owner media (BIOS, charset and cartridge) is
# mounted read-only and every recording, log and JSON stays under the evidence
# directory. The host wrapper (tools/run-libretro-stock-smoke.sh) mounts owner
# media at /owner and evidence at /evidence and passes MAX_FRAMES through.
#
# The recorder boots the stock tuple in RetroArch 1.14.0, presses pad Start
# (bound to Home) at SELECT GAME to enter the cart, moves the ship left, pulses
# Fire for the 60-second Phase 20 window, and also records a settled neutral
# menu run. A third run enters with Start, uses the RetroArch reset hotkey
# (bound to End; it calls retro_reset) and enters with Start again. It decodes the recordings
# and asserts a cart transition, ship movement, a whole-frame signature change
# and the order entered, back at SELECT GAME, entered again. An OVERLAY file is
# appended to the RetroArch config of every run.
# The exact external-RAM 0x13 packed-BCD score delta is not exposed through the
# libretro ABI (retro_get_memory_data returns NULL), so the recorder records an
# explicit, owner-visible deferral to the native tools/run-play.sh lane.
set -eu

if [ "$#" -lt 3 ] || [ "$#" -gt 5 ]; then
    printf '%s\n' 'usage: record-libretro-stock-smoke.sh CORE MEDIA_DIR OUTPUT_DIR [MAX_FRAMES [OVERLAY]]' >&2
    exit 2
fi
core=$1
media=$2
out=$3
max_frames=${4:-3600}
overlay=${5:-}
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
input_player1_start = "home"
input_reset = "end"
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
    retroarch -v -c "$out/retroarch.cfg" ${overlay:+--appendconfig="$overlay"} \
        -L "$core" --max-frames="$frames" -M noload-nosave \
        --record="$out/$name.mkv" --recordconfig="$out/record.cfg" \
        "$media/o2_30.bin" >"$out/$name.log" 2>&1 &
    retro_pid=$!
    trap 'kill "$retro_pid" 2>/dev/null || :; wait "$retro_pid" 2>/dev/null || :' EXIT HUP INT TERM
    if [ "$name" != neutral ]; then
        # Press pad Start (bound to Home) the way a player does, once SELECT
        # GAME is showing. A press made before RetroArch runs its first frames
        # is lost, and a loaded host takes a while to get there: wait for the
        # recording to open (at most about 30 s), give the menu time to show,
        # then hold Home for about a second. XTest key events reach the X
        # server's global key state without a focused window.
        tries=0
        while [ "$tries" -lt 150 ] && kill -0 "$retro_pid" 2>/dev/null &&
            ! grep -q -F '[Recording]: Recording to' "$out/$name.log"; do
            sleep 0.2
            tries=$((tries + 1))
        done
        sleep 5
        xdotool keydown Home
        sleep 1
        xdotool keyup Home
        # Best-effort focus for frontends that route key events per window; the
        # XTest events used here already reach the global key state.
        window=$(timeout 7 xdotool search --sync --onlyvisible --class retroarch 2>/dev/null | head -n 1)
        if [ -n "$window" ]; then xdotool windowfocus "$window" 2>/dev/null || :; fi
    fi
    if [ "$name" = active ]; then
        # Start a round with a short Fire press, let the entry animation settle,
        # then move the ship with the mapped Left key. Start has already entered
        # the game, and the ship movement check looks only 30 to 300 frames past
        # the cart transition, so the Left hold has to begin well before that.
        sleep 0.3
        xdotool keydown z
        sleep 0.12
        xdotool keyup z
        sleep 2.5
        xdotool keydown Left
        sleep 1.5
        xdotool keyup Left
        # Pulse Fire about every 0.5 s for the rest of the window, stopping when
        # the recording process exits.
        while kill -0 "$retro_pid" 2>/dev/null; do
            xdotool keydown z 2>/dev/null || break
            sleep 0.05
            xdotool keyup z 2>/dev/null || break
            sleep 0.5
        done
    elif [ "$name" = reset ]; then
        # Play, reset, wait for SELECT GAME, then press Start again. The
        # recording is judged by frame order, not by these wall-clock waits.
        sleep 4
        xdotool keydown End
        sleep 0.5
        xdotool keyup End
        sleep 3
        xdotool keydown Home
        sleep 0.5
        xdotool keyup Home
    fi
    wait "$retro_pid" || { cat "$out/$name.log"; return 1; }
    trap - EXIT HUP INT TERM
    # RetroArch 1.14.0 logs this line when it loads content with an appended
    # config file.
    if [ -n "$overlay" ] && ! grep -F -q \
        "[Config]: Appending config: \"$overlay\"." "$out/$name.log"; then
        cat "$out/$name.log"
        printf 'record-libretro-stock-smoke: overlay not appended in the %s run\n' "$name" >&2
        return 1
    fi
}

# The active run is the 60-second Phase 20 window (3,600 frames by default).
# The neutral run is 600 frames (about 10 s), long enough for the BIOS boot to
# settle and the SELECT GAME menu to hold with no input. The reset run is
# 1,200 frames (about 20 s).
record_run active "$max_frames"
record_run neutral 600
record_run reset 1200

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
    command = ['ffmpeg', '-nostdin', '-v', 'error', '-vsync', '0', '-i', str(recording),
               '-map', '0:v:0', '-vf', f'scale={cols}:{rows}:flags=area',
               '-pix_fmt', 'rgb24', '-f', 'rawvideo', '-']
    frames = []
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as process:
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

# The game screen differs from SELECT GAME in only about 10% of these coarse
# blocks (both are mostly black), and the BIOS boot screen can differ for a
# frame or two. A transition must therefore clear a small threshold that the
# no-input run never clears, and it must persist.
neutral_change = [changed_fraction(neutral[index], baseline)
                  for index in range(330, len(neutral))]
transition_threshold = max(0.04, max(neutral_change) + 0.02)
for offset, change in enumerate(neutral_change):
    if change > transition_threshold:
        raise SystemExit(
            f'the neutral run left the menu without input at frame {330 + offset + 1}')

active_change = [changed_fraction(frame, baseline) for frame in active]
sustain = 30
cart_transition = None
for index in range(sustain, len(active) - sustain):
    if all(change > transition_threshold
           for change in active_change[index:index + sustain]):
        cart_transition = index
        break
if cart_transition is None:
    raise SystemExit(
        'the active run never left the SELECT GAME menu (no sustained cart transition)')

# Ship movement: track the player ship (the red-dominant sprite in the
# playfield band) at full resolution. The coarse block grid cannot see a sprite
# that moves a few pixels, and the game's entry animation moves the ship across
# the playfield, so any track span of at least 3 pixels is an observed
# movement. Input attribution is the deterministic libretro_stock test's job;
# this recorder observes the rendered result.
def ship_track(recording, start, end):
    command = ['ffmpeg', '-nostdin', '-v', 'error', '-vsync', '0',
               '-i', str(recording), '-map', '0:v:0',
               '-pix_fmt', 'rgb24', '-f', 'rawvideo', '-']
    lefts = []
    with subprocess.Popen(command, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL) as process:
        index = 0
        while True:
            data = process.stdout.read(frame_size)
            if not data:
                break
            if len(data) != frame_size:
                raise SystemExit(f'incomplete video frame from {recording.name}')
            if start <= index <= end:
                left = None
                for y in range(100, 141):
                    base = y * 360 * 3
                    for x in range(360):
                        offset = base + x * 3
                        if (data[offset] > 120 and data[offset + 1] < 90
                                and data[offset + 2] < 90):
                            if left is None or x < left:
                                left = x
                if left is not None:
                    lefts.append(left)
            index += 1
        if process.wait() != 0:
            raise SystemExit(f'video decoder failed for {recording.name}')
    return lefts


start = min(cart_transition + 30, len(active) - 1)
end = min(cart_transition + 300, len(active) - 1)
track = ship_track(out / 'active.mkv', start, end)
movement_observed = bool(track) and (max(track) - min(track)) >= 3
ship_x_min = min(track) if track else None
ship_x_max = max(track) if track else None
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


# The reset run must show, in this order and each for at least `sustain`
# frames: the game, SELECT GAME again after the reset, and the game again.
def sustained(changes, start, away_from_menu):
    count = 0
    for index in range(start, len(changes)):
        if (changes[index] > transition_threshold) == away_from_menu:
            count += 1
            if count == sustain:
                return index + 1 - sustain
        else:
            count = 0
    return None


reset_change = [changed_fraction(frame, baseline)
                for frame in decode(out / 'reset.mkv')]
entered = sustained(reset_change, 0, True)
if entered is None:
    raise SystemExit('reset run never entered the game with Start')
returned = sustained(reset_change, entered + sustain, False)
if returned is None:
    raise SystemExit('reset did not return to SELECT GAME')
reentered = sustained(reset_change, returned + sustain, True)
if reentered is None:
    raise SystemExit('Start did not work again after reset')

print(f'cart_transition_frame={cart_transition + 1}')
print(f'movement_observed={"true" if movement_observed else "false"}')
print(f'ship_x_min={ship_x_min}')
print(f'ship_x_max={ship_x_max}')
print(f'frame_region_changed={"true" if frame_region_changed else "false"}')
print(f'changed_block_count={changed_block_count}')
print(f'menu_frames={len(neutral)}')
print('reset_returned_to_menu=true')
print('reset_reentry=true')
print(f'reset_frames={len(reset_change)}')
print(f'reset_entered_frame={entered + 1}')
print(f'reset_menu_frame={returned + 1}')
print(f'reset_reentry_frame={reentered + 1}')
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
    printf '  "ship_x_min": %s,\n' "${ship_x_min:-null}"
    printf '  "ship_x_max": %s,\n' "${ship_x_max:-null}"
    printf '  "frame_region_changed": %s,\n' "$frame_region_changed"
    printf '  "changed_block_count": %s,\n' "$changed_block_count"
    printf '  "reset_returned_to_menu": %s,\n' "$reset_returned_to_menu"
    printf '  "reset_reentry": %s,\n' "$reset_reentry"
    printf '  "reset_frames": %s,\n' "$reset_frames"
    printf '  "reset_entered_frame": %s,\n' "$reset_entered_frame"
    printf '  "reset_menu_frame": %s,\n' "$reset_menu_frame"
    printf '  "reset_reentry_frame": %s,\n' "$reset_reentry_frame"
    printf '  "score_delta_status": "deferred",\n'
    printf '  "score_delta_reason": "external RAM 0x13 is not exposed through the libretro ABI; tools/run-play.sh asserts the packed-BCD delta"\n'
    printf '}\n'
} >"$out/observations.json"

printf 'libretro stock smoke: reset run entered at frame %s, back at SELECT GAME at frame %s, entered again at frame %s\n' \
    "$reset_entered_frame" "$reset_menu_frame" "$reset_reentry_frame"
printf 'libretro stock smoke: pass — cart transition at frame %s, movement %s, frame region changed in %s blocks; score delta deferred (external RAM 0x13 is not exposed through the libretro ABI; tools/run-play.sh asserts the packed-BCD delta)\n' \
    "$cart_transition_frame" "$movement_observed" "$changed_block_count"
