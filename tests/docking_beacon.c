#include "oddytwo/machine.h"

#include <inttypes.h>
#include <stdio.h>

#define REQUIRE(condition)                                                  \
    do {                                                                    \
        if (!(condition)) {                                                 \
            fprintf(stderr, "Docking Beacon check failed at line %d: %s\n",  \
                    __LINE__, #condition);                                  \
            return 0;                                                       \
        }                                                                   \
    } while (0)

typedef struct play {
    oddytwo_machine *machine;
    uint64_t tick;
    uint64_t frame;
    uint64_t sample;
    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    size_t loud_samples;
    size_t longest_alternating_run;
} play;

static int read_image(const char *path, uint8_t *bytes, size_t size)
{
    FILE *input = fopen(path, "rb");
    REQUIRE(input != NULL);
    const size_t read_size = fread(bytes, 1, size, input);
    const int trailing = fgetc(input);
    const int error = ferror(input);
    const int closed = fclose(input);
    REQUIRE(read_size == size && trailing == EOF && error == 0 && closed == 0);
    return 1;
}

static int next_frame(play *run, uint8_t port0, uint8_t port1)
{
    const oddytwo_input_event event = {
        .guest_tick = run->tick,
        .state = {.joystick_ports = {port0, port1}},
    };
    REQUIRE(oddytwo_machine_enqueue_input(run->machine, &event, 1) == ODDYTWO_STATUS_OK);

    /* One completed frame occupies 119665 dots; one guest cycle covers 20. */
    const uint64_t target = ((run->frame + 1) * 119665 + 19) / 20;
    oddytwo_run_result step;
    REQUIRE(oddytwo_machine_run_until(run->machine, target, target - run->tick, &step) ==
            ODDYTWO_STATUS_OK);
    if (step.stop_reason != ODDYTWO_STOP_TARGET_REACHED) {
        fprintf(stderr, "frame %" PRIu64 ": stop %d at %04X (opcode %02X)\n",
                run->frame + 1, step.stop_reason, (unsigned)step.trap_pc,
                (unsigned)step.trap_opcode);
        return 0;
    }
    REQUIRE(step.guest_ticks == target - run->tick && step.work_units == step.guest_ticks);
    REQUIRE(step.applied_input_events == 1 && step.instructions != 0);

    oddytwo_video_frame_info frame_info;
    size_t capacity = sizeof(run->pixels);
    REQUIRE(oddytwo_machine_copy_video(run->machine, run->pixels, &capacity,
                                      &frame_info) == ODDYTWO_STATUS_OK);
    REQUIRE(capacity == sizeof(run->pixels));
    REQUIRE(frame_info.sequence == run->frame + 1 && frame_info.completion_guest_tick == target);

    oddytwo_audio_sample samples[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    size_t count;
    REQUIRE(oddytwo_machine_read_audio(run->machine, samples, ODDYTWO_AUDIO_QUEUE_CAPACITY,
                                      &count) == ODDYTWO_STATUS_OK);
    REQUIRE(count != 0 && count == target / 91 - run->sample);
    size_t alternating_run = 0;
    int16_t previous = 0;
    run->longest_alternating_run = 0;
    run->loud_samples = 0;
    for (size_t index = 0; index < count; ++index) {
        REQUIRE(samples[index].sequence == ++run->sample);
        REQUIRE(samples[index].guest_tick == run->sample * 91);
        const int16_t value = samples[index].value;
        REQUIRE(value == 0 || value == INT16_MAX);
        run->loud_samples += value != 0;
        alternating_run = (index == 0 || value == previous) ? 1 : alternating_run + 1;
        if (alternating_run > run->longest_alternating_run) {
            run->longest_alternating_run = alternating_run;
        }
        previous = value;
    }

    run->tick = target;
    ++run->frame;
    return 1;
}

static uint8_t pixel(const play *run, unsigned x, unsigned y)
{
    return run->pixels[y * ODDYTWO_VIDEO_STRIDE_BYTES + x];
}

static int start_scene(const play *run)
{
    /* Ship bow, empty field and leftmost corner of the stationary beacon. */
    REQUIRE(pixel(run, 64, 48) == 11);
    REQUIRE(pixel(run, 100, 100) == 0);
    REQUIRE(pixel(run, 122, 112) == 13);
    REQUIRE(run->loud_samples == 0);
    return 1;
}

static int dock(play *run, uint8_t held_buttons)
{
    int saw_alternation = 0;
    unsigned sounding_frames = 0;
    size_t loud_samples = 0;
    uint64_t first_tone_frame = 0;

    for (unsigned index = 0; index < 20; ++index) {
        REQUIRE(next_frame(run, ODDYTWO_JOYSTICK_DOWN | held_buttons, 0));
        if (index == 0) {
            REQUIRE(pixel(run, 128, 48) == 11 && pixel(run, 64, 48) == 0);
        }
        if (index < 13) {
            REQUIRE(pixel(run, 100, 100) == 0 && run->loud_samples == 0);
        }
        if (run->loud_samples != 0) {
            if (sounding_frames == 0) {
                REQUIRE(index == 13);
                first_tone_frame = run->frame;
            }
            ++sounding_frames;
            loud_samples += run->loud_samples;
            if (run->longest_alternating_run >= 32) saw_alternation = 1;
            REQUIRE(run->frame - first_tone_frame <= 2);
        }
    }

    REQUIRE(saw_alternation && sounding_frames == 3);
    REQUIRE(loud_samples >= 65 && loud_samples <= 66);
    REQUIRE(run->loud_samples == 0);
    REQUIRE(pixel(run, 100, 100) == 6);
    REQUIRE(pixel(run, 128, 100) == 15);
    return 1;
}

static int play_twice(play *run)
{
    REQUIRE(next_frame(run, 0, 0));
    REQUIRE(start_scene(run));
    const uint8_t opposing_directions = ODDYTWO_JOYSTICK_LEFT | ODDYTWO_JOYSTICK_RIGHT |
                                        ODDYTWO_JOYSTICK_UP | ODDYTWO_JOYSTICK_DOWN;
    REQUIRE(next_frame(run, opposing_directions, 0));
    REQUIRE(next_frame(run, 0, 0));
    REQUIRE(start_scene(run));
    for (unsigned index = 0; index < 16; ++index) {
        REQUIRE(next_frame(run, ODDYTWO_JOYSTICK_RIGHT | ODDYTWO_JOYSTICK_FIRE, 0));
        REQUIRE(run->loud_samples == 0);
        if (index == 1) {
            REQUIRE(pixel(run, 68, 48) == 11 && pixel(run, 64, 48) == 0);
        }
    }
    REQUIRE(dock(run, ODDYTWO_JOYSTICK_FIRE));
    REQUIRE(next_frame(run, ODDYTWO_JOYSTICK_FIRE, 0));
    REQUIRE(pixel(run, 64, 48) == 6 && run->loud_samples == 0);
    REQUIRE(next_frame(run, 0, 0));
    REQUIRE(pixel(run, 64, 48) == 6 && run->loud_samples == 0);
    REQUIRE(next_frame(run, ODDYTWO_JOYSTICK_FIRE, 0));
    REQUIRE(next_frame(run, 0, 0));
    REQUIRE(start_scene(run));

    /* The second round turns back before following the approach route. */
    for (unsigned index = 0; index < 2; ++index) {
        REQUIRE(next_frame(run, ODDYTWO_JOYSTICK_RIGHT, 0));
    }
    REQUIRE(next_frame(run, ODDYTWO_JOYSTICK_LEFT, 0));
    REQUIRE(pixel(run, 72, 48) == 11 && pixel(run, 64, 48) == 0);
    REQUIRE(next_frame(run, ODDYTWO_JOYSTICK_LEFT, 0));
    REQUIRE(pixel(run, 68, 48) == 11 && pixel(run, 64, 48) == 0);
    REQUIRE(next_frame(run, 0, 0));
    REQUIRE(start_scene(run));
    for (unsigned index = 0; index < 16; ++index) {
        REQUIRE(next_frame(run, ODDYTWO_JOYSTICK_RIGHT, 0));
        REQUIRE(run->loud_samples == 0);
    }
    REQUIRE(dock(run, 0));
    return 1;
}

static int stays_undocked(play *run, int wrong_port)
{
    for (unsigned index = 0; index < 37; ++index) {
        const uint8_t buttons = index < 17 ? ODDYTWO_JOYSTICK_RIGHT : ODDYTWO_JOYSTICK_DOWN;
        REQUIRE(next_frame(run, 0, wrong_port ? buttons : 0));
        REQUIRE(start_scene(run));
    }
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s SHIM CARTRIDGE\n", argv[0]);
        return 2;
    }
    uint8_t shim[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    if (!read_image(argv[1], shim, sizeof(shim)) ||
        !read_image(argv[2], cartridge, sizeof(cartridge))) return 1;

    const oddytwo_machine_config config = {
        .profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244,
        .board_id = ODDYTWO_BOARD_UNBANKED_2K,
        .shim_route_id = ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM,
        .cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE,
        .shim = {shim, sizeof(shim)},
        .cartridge = {cartridge, sizeof(cartridge)},
    };
    for (unsigned scenario = 0; scenario < 3; ++scenario) {
        play run = {0};
        if (oddytwo_machine_create(&config, &run.machine) != ODDYTWO_STATUS_OK) {
            fprintf(stderr, "could not create the synthetic NTSC game route\n");
            return 1;
        }
        const int pass = scenario == 0 ? play_twice(&run) : stays_undocked(&run, scenario == 2);
        oddytwo_machine_destroy(run.machine);
        if (!pass) return 1;
    }
    return 0;
}
