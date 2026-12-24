#if defined(ODDYTWO_CONSUMER_DARWIN_MEASUREMENT) && ODDYTWO_CONSUMER_DARWIN_MEASUREMENT
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif
#endif

#include <oddytwo/machine.h>
#include "stock-digests.h"

#include <inttypes.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(ODDYTWO_CONSUMER_DARWIN_MEASUREMENT) && ODDYTWO_CONSUMER_DARWIN_MEASUREMENT
#include <sys/resource.h>
#include <time.h>
#endif

#define FIXTURE_FRAME_COUNT 4u
#define FIXTURE_SAMPLE_COUNT 263u
#define CAPTURE_FRAME_CAPACITY 5u
#define CAPTURE_SAMPLE_CAPACITY 328u

typedef struct av_capture {
    uint8_t frames[CAPTURE_FRAME_CAPACITY][ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_video_frame_info frame_info[CAPTURE_FRAME_CAPACITY];
    size_t frame_count;
    oddytwo_audio_sample samples[CAPTURE_SAMPLE_CAPACITY];
    size_t sample_count;
    uint64_t guest_ticks;
    uint64_t work_units;
    uint64_t instructions;
    uint32_t applied_events;
} av_capture;

#define BENCHMARK_TARGET_TICKS 23933u
#define BENCHMARK_CHUNK_TICKS 128u
#define BENCHMARK_MAX_CALLS 1024u
#define BENCHMARK_WARMUPS 1u
#define BENCHMARK_MEASURED_TRIALS 3u
#define BENCHMARK_TOTAL_TRIALS (BENCHMARK_WARMUPS + BENCHMARK_MEASURED_TRIALS)
#define BENCHMARK_MAX_LATENCIES (BENCHMARK_MAX_CALLS * BENCHMARK_MEASURED_TRIALS)

typedef enum benchmark_mode {
    BENCHMARK_NONE,
    BENCHMARK_TIMED,
    BENCHMARK_SEMANTIC
} benchmark_mode;

typedef enum benchmark_control {
    BENCHMARK_CONTROL_NONE,
    BENCHMARK_CONTROL_NOOP,
    BENCHMARK_CONTROL_CLOCK_FAILED,
    BENCHMARK_CONTROL_CLOCK_UNCHANGED,
    BENCHMARK_CONTROL_CLOCK_BACKWARD,
    BENCHMARK_CONTROL_CLOCK_OVERFLOW,
    BENCHMARK_CONTROL_DRAIN_OMITTED
} benchmark_control;

typedef struct benchmark_metrics {
    uint64_t api_elapsed_ns;
    uint64_t driver_elapsed_ns;
    uint64_t call_ns[BENCHMARK_MAX_CALLS];
    size_t call_count;
    size_t pressure_count;
    int measurement_valid;
} benchmark_metrics;

typedef enum benchmark_clock_status {
    BENCHMARK_CLOCK_OK,
    BENCHMARK_CLOCK_CALL_FAILED,
    BENCHMARK_CLOCK_INVALID,
    BENCHMARK_CLOCK_OVERFLOW,
    BENCHMARK_CLOCK_UNAVAILABLE
} benchmark_clock_status;

static benchmark_control active_clock_control = BENCHMARK_CONTROL_NONE;
static size_t injected_clock_reads;
#if defined(ODDYTWO_CONSUMER_DARWIN_MEASUREMENT) && ODDYTWO_CONSUMER_DARWIN_MEASUREMENT
static struct timespec injected_clock_origin;
#endif

static int read_exact_file(const char *path, uint8_t *destination, size_t expected_size)
{
    FILE *input = fopen(path, "rb");
    if (input == NULL) return 0;
    size_t bytes_read = fread(destination, 1u, expected_size, input);
    int has_extra_byte = fgetc(input) != EOF;
    int failed = ferror(input) != 0;
    if (fclose(input) != 0) failed = 1;
    return failed == 0 && bytes_read == expected_size && has_extra_byte == 0;
}

static void make_config(oddytwo_machine_config *config,
                        const uint8_t *shim,
                        const uint8_t *cartridge,
                        const char *shim_label,
                        const char *cartridge_label)
{
    memset(config, 0, sizeof(*config));
    config->profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244;
    config->board_id = ODDYTWO_BOARD_UNBANKED_2K;
    config->shim_route_id = ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM;
    config->cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    config->shim.data = shim;
    config->shim.size = ODDYTWO_SHIM_BYTES;
    config->cartridge.data = cartridge;
    config->cartridge.size = ODDYTWO_CARTRIDGE_BYTES;
    config->shim_label = (const uint8_t *)shim_label;
    config->shim_label_size = strlen(shim_label);
    config->cartridge_label = (const uint8_t *)cartridge_label;
    config->cartridge_label_size = strlen(cartridge_label);
}

static int fail(const char *message)
{
    fprintf(stderr, "installed_consumer_smoke: %s\n", message);
    return 1;
}

static int check_failure(const char *message)
{
    (void)fail(message);
    return 0;
}

static int drain_av(oddytwo_machine *machine, av_capture *capture,
                    int *drained_output)
{
    *drained_output = 0;
    size_t pixel_capacity = ODDYTWO_VIDEO_FRAME_BYTES;
    oddytwo_video_frame_info info;
    oddytwo_status video_status = oddytwo_machine_copy_video(
        machine, NULL, &pixel_capacity, &info);
    if (video_status == ODDYTWO_STATUS_OK) {
        if (capture->frame_count >= CAPTURE_FRAME_CAPACITY ||
            pixel_capacity != ODDYTWO_VIDEO_FRAME_BYTES ||
            info.sequence != capture->frame_count + 1u) {
            return check_failure("video sequence or bounded frame count changed");
        }
        size_t capacity = ODDYTWO_VIDEO_FRAME_BYTES;
        if (oddytwo_machine_copy_video(machine,
                capture->frames[capture->frame_count], &capacity,
                &capture->frame_info[capture->frame_count]) != ODDYTWO_STATUS_OK ||
            capacity != ODDYTWO_VIDEO_FRAME_BYTES ||
            capture->frame_info[capture->frame_count].sequence != info.sequence ||
            capture->frame_info[capture->frame_count].completion_guest_tick !=
                info.completion_guest_tick) {
            return check_failure("caller-owned frame copy failed or changed metadata");
        }
        ++capture->frame_count;
        *drained_output = 1;
    } else if (video_status != ODDYTWO_STATUS_NO_DATA) {
        return check_failure("video query returned an unexpected status");
    }

    size_t available = 0u;
    oddytwo_status audio_status = oddytwo_machine_read_audio(
        machine, NULL, 0u, &available);
    if ((audio_status == ODDYTWO_STATUS_NO_DATA && available != 0u) ||
        (audio_status != ODDYTWO_STATUS_OK &&
         audio_status != ODDYTWO_STATUS_NO_DATA)) {
        return check_failure("audio queue query returned an unexpected status");
    }
    if (available > CAPTURE_SAMPLE_CAPACITY - capture->sample_count) {
        return check_failure("audio queue exceeded the independent sample ledger");
    }
    if (available != 0u) {
        size_t copied = 0u;
        if (oddytwo_machine_read_audio(machine,
                &capture->samples[capture->sample_count], available, &copied) !=
                ODDYTWO_STATUS_OK || copied != available) {
            return check_failure("caller-owned FIFO audio read was incomplete");
        }
        capture->sample_count += copied;
        *drained_output = 1;
    }
    return 1;
}

static int continue_av_capture(oddytwo_machine *machine, uint64_t start_tick,
                               uint64_t target, int partitioned,
                               av_capture *capture)
{
    static const uint64_t partitions[] = {1u, 13u, 88u, 5u, 127u, 3u, 91u, 257u};
    uint64_t current = start_tick;
    size_t partition_index = 0u;
    while (current < target) {
        uint64_t call_target = target;
        if (partitioned != 0) {
            uint64_t span = partitions[partition_index %
                (sizeof(partitions) / sizeof(partitions[0]))];
            ++partition_index;
            if (span < target - current) call_target = current + span;
        }
        oddytwo_run_result run;
        oddytwo_status status = oddytwo_machine_run_until(
            machine, call_target, call_target - current, &run);
        if (status != ODDYTWO_STATUS_OK || run.guest_ticks > call_target - current ||
            run.work_units != run.guest_ticks) {
            return check_failure("bounded A/V route returned invalid per-call progress");
        }
        current += run.guest_ticks;
        capture->guest_ticks += run.guest_ticks;
        capture->work_units += run.work_units;
        capture->instructions += run.instructions;
        capture->applied_events += run.applied_input_events;
        if (run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE) {
            int drained = 0;
            if (!drain_av(machine, capture, &drained) || drained == 0) {
                return check_failure("output pressure did not expose a queued frame or sample to drain");
            }
            continue;
        }
        if (run.stop_reason != ODDYTWO_STOP_TARGET_REACHED ||
            current != call_target) {
            return check_failure("A/V guest stopped before the requested finite target");
        }
    }
    int drained = 0;
    return drain_av(machine, capture, &drained);
}

static int run_av_capture(oddytwo_machine *machine, uint64_t start_tick,
                          uint64_t target,
                          int partitioned, av_capture *capture)
{
    memset(capture, 0, sizeof(*capture));
    return continue_av_capture(machine, start_tick, target, partitioned, capture);
}

static int check_capture_literals(const av_capture *capture, uint64_t target,
                                 uint8_t sprite_pixel, uint8_t grid_pixel,
                                 uint8_t tone_byte)
{
    static const uint64_t frame_ticks[FIXTURE_FRAME_COUNT] = {
        5984u, 11967u, 17950u, 23933u
    };
    size_t expected_frames = target >= 23933u ? 4u : 1u;
    size_t expected_samples = target / ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS;
    if (capture->frame_count != expected_frames ||
        capture->sample_count != expected_samples) {
        return check_failure("captured A/V count differs from the literal frame/sample schedule");
    }
    for (size_t frame = 0u; frame < capture->frame_count; ++frame) {
        if (capture->frame_info[frame].sequence != frame + 1u ||
            capture->frame_info[frame].completion_guest_tick != frame_ticks[frame]) {
            return check_failure("frame sequence or complete-frame tick differs from the literal ledger");
        }
        const uint8_t *pixels = capture->frames[frame];
        if (pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u] != sprite_pixel ||
            pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 28u] != grid_pixel) {
            return check_failure("input-driven sprite or grid pixel differs from its literal color");
        }
    }
    for (size_t index = 0u; index < capture->sample_count; ++index) {
        uint64_t tick = (uint64_t)(index + 1u) * 91u;
        int16_t expected_value = 0;
        if (index > 0u) {
            size_t bit = (index - 1u) % 24u;
            if (bit < 8u && ((tone_byte >> bit) & 1u) != 0u) {
                expected_value = 32767;
            }
        }
        if (capture->samples[index].sequence != index + 1u ||
            capture->samples[index].guest_tick != tick ||
            capture->samples[index].value != expected_value) {
            return check_failure("literal circular audio bit, sample level, sequence, or tick differs");
        }
    }
    return 1;
}

static int identities_equal(const oddytwo_identity *left,
                            const oddytwo_identity *right)
{
    return left->profile_id == right->profile_id &&
        left->board_id == right->board_id &&
        left->shim_route_id == right->shim_route_id &&
        left->cartridge_route_id == right->cartridge_route_id &&
        left->shim_label_size == right->shim_label_size &&
        left->shim_label_size <= ODDYTWO_ID_LABEL_CAPACITY &&
        memcmp(left->shim_label, right->shim_label, left->shim_label_size) == 0 &&
        left->cartridge_label_size == right->cartridge_label_size &&
        left->cartridge_label_size <= ODDYTWO_ID_LABEL_CAPACITY &&
        memcmp(left->cartridge_label, right->cartridge_label,
               left->cartridge_label_size) == 0;
}

static int copy_route_identity(oddytwo_machine *machine,
                               oddytwo_identity *identity)
{
    size_t capacity = sizeof(*identity);
    return oddytwo_machine_copy_identity(machine, identity, &capacity) ==
            ODDYTWO_STATUS_OK && capacity == sizeof(*identity);
}

static int refusal_state_preserved(oddytwo_machine *machine,
                                   const oddytwo_identity *expected_identity)
{
    oddytwo_identity actual_identity;
    oddytwo_video_frame_info pending_frame;
    size_t video_capacity = 0u;
    size_t pending_samples = 0u;
    if (!copy_route_identity(machine, &actual_identity) ||
        !identities_equal(&actual_identity, expected_identity) ||
        oddytwo_machine_copy_video(machine, NULL, &video_capacity,
                                   &pending_frame) != ODDYTWO_STATUS_OK ||
        video_capacity != ODDYTWO_VIDEO_FRAME_BYTES ||
        pending_frame.sequence != 1u ||
        pending_frame.completion_guest_tick != 5984u ||
        oddytwo_machine_read_audio(machine, NULL, 0u, &pending_samples) !=
            ODDYTWO_STATUS_OK || pending_samples != 131u) {
        return check_failure("refusal changed route identity or pending frame/audio observations");
    }
    return 1;
}

static int check_refusal_continuation(const uint8_t *shim,
                                      const uint8_t *cartridge)
{
    oddytwo_machine_config config;
    oddytwo_machine_config replacement;
    oddytwo_machine *candidate = NULL;
    oddytwo_machine *control = NULL;
    oddytwo_identity original_identity;
    oddytwo_identity candidate_identity;
    oddytwo_identity control_identity;
    oddytwo_input_event admitted[3];
    oddytwo_input_event invalid_batch[2];
    oddytwo_run_result candidate_first;
    oddytwo_run_result control_first;
    oddytwo_run_result candidate_pressure;
    oddytwo_run_result control_pressure;
    oddytwo_run_result refusal_result;
    oddytwo_run_result result_before;
    uint8_t candidate_ram[ODDYTWO_RAM_BYTES];
    uint8_t control_ram[ODDYTWO_RAM_BYTES];
    size_t candidate_ram_capacity;
    size_t control_ram_capacity;
    static av_capture candidate_capture;
    static av_capture control_capture;
    int failed = 0;
    int drained = 0;

    make_config(&config, shim, cartridge,
                "installed refusal shim", "installed refusal cart");
    if (oddytwo_machine_create(&config, &candidate) != ODDYTWO_STATUS_OK ||
        candidate == NULL ||
        oddytwo_machine_create(&config, &control) != ODDYTWO_STATUS_OK ||
        control == NULL) {
        failed = fail("paired refusal machines could not be created from the fixture");
        goto cleanup;
    }
    if (!copy_route_identity(candidate, &original_identity) ||
        !copy_route_identity(control, &control_identity) ||
        !identities_equal(&original_identity, &control_identity) ||
        original_identity.profile_id != ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244 ||
        original_identity.board_id != ODDYTWO_BOARD_UNBANKED_2K ||
        original_identity.shim_route_id != ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM ||
        original_identity.cartridge_route_id != ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE) {
        failed = fail("paired machines did not begin with the same public route identity");
        goto cleanup;
    }
    memset(admitted, 0, sizeof(admitted));
    admitted[0].guest_tick = 17u;
    admitted[0].state.keyboard_rows[0] = 0x01u;
    admitted[0].state.joystick_ports[0] =
        ODDYTWO_JOYSTICK_UP | ODDYTWO_JOYSTICK_DOWN | ODDYTWO_JOYSTICK_FIRE;
    admitted[0].state.joystick_ports[1] =
        ODDYTWO_JOYSTICK_RIGHT | ODDYTWO_JOYSTICK_FIRE;
    admitted[1].guest_tick = 32u;
    admitted[2].guest_tick = 11980u;
    if (oddytwo_machine_enqueue_input(candidate, admitted, 3u) !=
            ODDYTWO_STATUS_OK ||
        oddytwo_machine_enqueue_input(control, admitted, 3u) !=
            ODDYTWO_STATUS_OK) {
        failed = fail("paired machines did not admit the copied 17/32/11980 input schedule");
        goto cleanup;
    }
    memset(invalid_batch, 0, sizeof(invalid_batch));
    invalid_batch[0].guest_tick = 11981u;
    invalid_batch[0].state.keyboard_rows[2] = 0x01u;
    invalid_batch[1].guest_tick = 11982u;
    invalid_batch[1].state.joystick_ports[1] = 1u << 5;
    if (oddytwo_machine_enqueue_input(candidate, invalid_batch, 2u) !=
            ODDYTWO_STATUS_INVALID_ARGUMENT ||
        oddytwo_machine_enqueue_input(candidate, invalid_batch, 2u) !=
            ODDYTWO_STATUS_INVALID_ARGUMENT) {
        failed = fail("valid-prefix/invalid-suffix input batches were not refused");
        goto cleanup;
    }
    puts("consumer_refusal_input: PASS");

    memset(&candidate_capture, 0, sizeof(candidate_capture));
    memset(&control_capture, 0, sizeof(control_capture));
    if (oddytwo_machine_run_until(candidate, 6000u, 6000u,
                                  &candidate_first) != ODDYTWO_STATUS_OK ||
        candidate_first.guest_ticks != 6000u ||
        candidate_first.work_units != 6000u ||
        candidate_first.applied_input_events != 2u ||
        candidate_first.stop_reason != ODDYTWO_STOP_TARGET_REACHED ||
        oddytwo_machine_run_until(control, 6000u, 6000u,
                                  &control_first) != ODDYTWO_STATUS_OK ||
        control_first.guest_ticks != candidate_first.guest_ticks ||
        control_first.work_units != candidate_first.work_units ||
        control_first.instructions != candidate_first.instructions ||
        control_first.applied_input_events != candidate_first.applied_input_events ||
        control_first.stop_reason != ODDYTWO_STOP_TARGET_REACHED) {
        failed = fail("serialized paired advancement diverged before A/V pressure");
        goto cleanup;
    }
    if (oddytwo_machine_run_until(candidate, 11967u, 5967u,
                                  &candidate_pressure) != ODDYTWO_STATUS_OK ||
        candidate_pressure.guest_ticks != 5966u ||
        candidate_pressure.work_units != 5966u ||
        candidate_pressure.applied_input_events != 0u ||
        candidate_pressure.stop_reason != ODDYTWO_STOP_OUTPUT_PRESSURE ||
        oddytwo_machine_run_until(control, 11967u, 5967u,
                                  &control_pressure) != ODDYTWO_STATUS_OK ||
        control_pressure.guest_ticks != candidate_pressure.guest_ticks ||
        control_pressure.work_units != candidate_pressure.work_units ||
        control_pressure.instructions != candidate_pressure.instructions ||
        control_pressure.applied_input_events != candidate_pressure.applied_input_events ||
        control_pressure.stop_reason != candidate_pressure.stop_reason) {
        failed = fail("paired machines did not stop at tick 11966 under output pressure");
        goto cleanup;
    }
    candidate_capture.guest_ticks = candidate_first.guest_ticks +
        candidate_pressure.guest_ticks;
    candidate_capture.work_units = candidate_first.work_units +
        candidate_pressure.work_units;
    candidate_capture.instructions = candidate_first.instructions +
        candidate_pressure.instructions;
    candidate_capture.applied_events = candidate_first.applied_input_events +
        candidate_pressure.applied_input_events;
    control_capture.guest_ticks = control_first.guest_ticks +
        control_pressure.guest_ticks;
    control_capture.work_units = control_first.work_units +
        control_pressure.work_units;
    control_capture.instructions = control_first.instructions +
        control_pressure.instructions;
    control_capture.applied_events = control_first.applied_input_events +
        control_pressure.applied_input_events;
    if (candidate_capture.guest_ticks != 11966u ||
        candidate_capture.applied_events != 2u ||
        control_capture.guest_ticks != candidate_capture.guest_ticks ||
        control_capture.applied_events != candidate_capture.applied_events ||
        !refusal_state_preserved(candidate, &original_identity) ||
        !refusal_state_preserved(control, &control_identity)) {
        failed = fail("pending output or route identity differed at the refusal boundary");
        goto cleanup;
    }

    memset(&refusal_result, 0xA4, sizeof(refusal_result));
    result_before = refusal_result;
    for (size_t attempt = 0u; attempt < 2u; ++attempt) {
        refusal_result = result_before;
        if (oddytwo_machine_run_until(candidate, 11965u, 1u,
                                      &refusal_result) !=
                ODDYTWO_STATUS_INVALID_ARGUMENT ||
            memcmp(&refusal_result, &result_before, sizeof(refusal_result)) != 0 ||
            !refusal_state_preserved(candidate, &original_identity)) {
            failed = fail("past-target refusal changed result, route, or pending output");
            goto cleanup;
        }
    }
    puts("consumer_refusal_past_target: PASS");

    for (size_t attempt = 0u; attempt < 2u; ++attempt) {
        uint8_t pixel = 0xB6u;
        uint8_t pixel_before = pixel;
        oddytwo_video_frame_info frame_info;
        oddytwo_video_frame_info frame_info_before;
        memset(&frame_info, 0x5Cu, sizeof(frame_info));
        frame_info_before = frame_info;
        size_t capacity = 1u;
        if (oddytwo_machine_copy_video(candidate, &pixel, &capacity,
                                       &frame_info) !=
                ODDYTWO_STATUS_BUFFER_TOO_SMALL ||
            capacity != ODDYTWO_VIDEO_FRAME_BYTES || pixel != pixel_before ||
            memcmp(&frame_info, &frame_info_before, sizeof(frame_info)) != 0 ||
            !refusal_state_preserved(candidate, &original_identity)) {
            failed = fail("short-video refusal changed pixels, metadata, route, or pending output");
            goto cleanup;
        }
    }
    puts("consumer_refusal_video: PASS");

    replacement = config;
    replacement.cartridge.size = ODDYTWO_CARTRIDGE_BYTES - 1u;
    for (size_t attempt = 0u; attempt < 2u; ++attempt) {
        if (oddytwo_machine_replace_routes(candidate, &replacement) !=
                ODDYTWO_STATUS_INVALID_MEDIA ||
            !refusal_state_preserved(candidate, &original_identity)) {
            failed = fail("truncated-media refusal changed route or pending output");
            goto cleanup;
        }
    }
    puts("consumer_refusal_media: PASS");

    replacement = config;
    replacement.profile_id = UINT32_MAX;
    for (size_t attempt = 0u; attempt < 2u; ++attempt) {
        if (oddytwo_machine_replace_routes(candidate, &replacement) !=
                ODDYTWO_STATUS_UNSUPPORTED ||
            !refusal_state_preserved(candidate, &original_identity)) {
            failed = fail("unsupported-profile refusal changed route or pending output");
            goto cleanup;
        }
    }
    puts("consumer_refusal_profile: PASS");

    if (!drain_av(candidate, &candidate_capture, &drained) || drained == 0 ||
        candidate_capture.frame_count != 1u ||
        candidate_capture.sample_count != 131u ||
        !drain_av(control, &control_capture, &drained) || drained == 0 ||
        control_capture.frame_count != 1u ||
        control_capture.sample_count != 131u ||
        !continue_av_capture(candidate, 11966u, 23933u, 0,
                             &candidate_capture) ||
        !continue_av_capture(control, 11966u, 23933u, 0,
                             &control_capture) ||
        candidate_capture.guest_ticks != 23933u ||
        candidate_capture.work_units != 23933u ||
        candidate_capture.applied_events != 3u ||
        candidate_capture.guest_ticks != control_capture.guest_ticks ||
        candidate_capture.work_units != control_capture.work_units ||
        candidate_capture.instructions != control_capture.instructions ||
        candidate_capture.applied_events != control_capture.applied_events ||
        candidate_capture.frame_count != FIXTURE_FRAME_COUNT ||
        candidate_capture.sample_count != FIXTURE_SAMPLE_COUNT ||
        memcmp(candidate_capture.frames, control_capture.frames,
               sizeof(candidate_capture.frames)) != 0 ||
        candidate_capture.frame_count != control_capture.frame_count ||
        candidate_capture.sample_count != control_capture.sample_count ||
        !check_capture_literals(&candidate_capture, 23933u,
                                0x0Du, 0x0Cu, 0xEAu) ||
        !check_capture_literals(&control_capture, 23933u,
                                0x0Du, 0x0Cu, 0xEAu)) {
        failed = fail("paired refusal continuation diverged from the literal route");
        goto cleanup;
    }
    for (size_t frame = 0u; frame < FIXTURE_FRAME_COUNT; ++frame) {
        if (candidate_capture.frame_info[frame].sequence !=
                control_capture.frame_info[frame].sequence ||
            candidate_capture.frame_info[frame].completion_guest_tick !=
                control_capture.frame_info[frame].completion_guest_tick) {
            failed = fail("paired continuation frame metadata differs");
            goto cleanup;
        }
    }
    for (size_t sample = 0u; sample < FIXTURE_SAMPLE_COUNT; ++sample) {
        if (candidate_capture.samples[sample].sequence !=
                control_capture.samples[sample].sequence ||
            candidate_capture.samples[sample].guest_tick !=
                control_capture.samples[sample].guest_tick ||
            candidate_capture.samples[sample].value !=
                control_capture.samples[sample].value) {
            failed = fail("paired continuation audio records differ");
            goto cleanup;
        }
    }
    candidate_ram_capacity = sizeof(candidate_ram);
    control_ram_capacity = sizeof(control_ram);
    if (oddytwo_machine_read_ram(candidate, candidate_ram,
                                 &candidate_ram_capacity) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_read_ram(control, control_ram,
                                 &control_ram_capacity) != ODDYTWO_STATUS_OK ||
        candidate_ram_capacity != sizeof(candidate_ram) ||
        control_ram_capacity != sizeof(control_ram) ||
        memcmp(candidate_ram, control_ram, sizeof(candidate_ram)) != 0 ||
        candidate_ram[0x23u] != 0xE8u || candidate_ram[0x24u] != 0xEAu ||
        candidate_ram[0x25u] != 0xEDu || candidate_ram[0x30u] != 10u ||
        candidate_ram[0x33u] != 0x5Au || candidate_ram[0x34u] != 0x5Au ||
        !copy_route_identity(candidate, &candidate_identity) ||
        !copy_route_identity(control, &control_identity) ||
        !identities_equal(&candidate_identity, &original_identity) ||
        !identities_equal(&control_identity, &original_identity)) {
        failed = fail("continued public RAM or route identity differs from the untouched control");
        goto cleanup;
    }
    puts("consumer_refusal_continuation: PASS");

cleanup:
    oddytwo_machine_destroy(control);
    oddytwo_machine_destroy(candidate);
    return failed;
}

static const char *benchmark_control_name(benchmark_control control)
{
    switch (control) {
    case BENCHMARK_CONTROL_NOOP: return "noop";
    case BENCHMARK_CONTROL_CLOCK_FAILED: return "clock-failed";
    case BENCHMARK_CONTROL_CLOCK_UNCHANGED: return "clock-unchanged";
    case BENCHMARK_CONTROL_CLOCK_BACKWARD: return "clock-backward";
    case BENCHMARK_CONTROL_CLOCK_OVERFLOW: return "clock-overflow";
    case BENCHMARK_CONTROL_DRAIN_OMITTED: return "drain-omitted";
    case BENCHMARK_CONTROL_NONE: break;
    }
    return "none";
}

static const char *benchmark_control_cause(benchmark_control control)
{
    switch (control) {
    case BENCHMARK_CONTROL_NOOP: return "no-progress";
    case BENCHMARK_CONTROL_CLOCK_FAILED: return "clock-call-failed";
    case BENCHMARK_CONTROL_CLOCK_UNCHANGED: return "clock-not-advancing";
    case BENCHMARK_CONTROL_CLOCK_BACKWARD: return "clock-backward";
    case BENCHMARK_CONTROL_CLOCK_OVERFLOW: return "clock-conversion-overflow";
    case BENCHMARK_CONTROL_DRAIN_OMITTED: return "pressure-without-drain";
    case BENCHMARK_CONTROL_NONE: break;
    }
    return "unknown-control";
}

#if defined(ODDYTWO_CONSUMER_DARWIN_MEASUREMENT) && ODDYTWO_CONSUMER_DARWIN_MEASUREMENT
static int checked_timespec_nanoseconds(const struct timespec *value,
                                        uint64_t *nanoseconds)
{
    if (value->tv_sec < (time_t)0 || value->tv_nsec < 0L ||
        value->tv_nsec >= 1000000000L) {
        return 0;
    }
    uintmax_t seconds = (uintmax_t)value->tv_sec;
    if (seconds > (uintmax_t)(UINT64_MAX / UINT64_C(1000000000))) {
        return -1;
    }
    uint64_t whole_seconds = (uint64_t)seconds * UINT64_C(1000000000);
    uint64_t fractional = (uint64_t)value->tv_nsec;
    if (whole_seconds > UINT64_MAX - fractional) return -1;
    *nanoseconds = whole_seconds + fractional;
    return 1;
}
#endif

static benchmark_clock_status benchmark_clock_now(uint64_t *nanoseconds,
                                                   int inject_control)
{
#if defined(ODDYTWO_CONSUMER_DARWIN_MEASUREMENT) && ODDYTWO_CONSUMER_DARWIN_MEASUREMENT
    struct timespec sample;
    if (inject_control != 0 && active_clock_control == BENCHMARK_CONTROL_CLOCK_FAILED) {
        return BENCHMARK_CLOCK_CALL_FAILED;
    }
    if (inject_control != 0 &&
        (active_clock_control == BENCHMARK_CONTROL_CLOCK_UNCHANGED ||
         active_clock_control == BENCHMARK_CONTROL_CLOCK_BACKWARD)) {
        if (injected_clock_reads == 0u) {
            injected_clock_origin.tv_sec = (time_t)100;
            injected_clock_origin.tv_nsec = 500L;
            sample = injected_clock_origin;
        } else if (active_clock_control == BENCHMARK_CONTROL_CLOCK_UNCHANGED) {
            sample = injected_clock_origin;
        } else {
            sample = injected_clock_origin;
            --sample.tv_nsec;
        }
        ++injected_clock_reads;
    } else if (inject_control != 0 && active_clock_control == BENCHMARK_CONTROL_CLOCK_OVERFLOW) {
        sample.tv_sec = (time_t)(UINT64_MAX / UINT64_C(1000000000) + 1u);
        sample.tv_nsec = 0L;
    } else if (clock_gettime(CLOCK_MONOTONIC, &sample) != 0) {
        return BENCHMARK_CLOCK_CALL_FAILED;
    }
    int conversion = checked_timespec_nanoseconds(&sample, nanoseconds);
    if (conversion < 0) return BENCHMARK_CLOCK_OVERFLOW;
    if (conversion == 0) return BENCHMARK_CLOCK_INVALID;
    return BENCHMARK_CLOCK_OK;
#else
    (void)nanoseconds;
    (void)inject_control;
    return BENCHMARK_CLOCK_UNAVAILABLE;
#endif
}

static const char *benchmark_clock_failure(benchmark_clock_status status)
{
    switch (status) {
    case BENCHMARK_CLOCK_CALL_FAILED: return "clock-call-failed";
    case BENCHMARK_CLOCK_INVALID: return "clock-invalid-timespec";
    case BENCHMARK_CLOCK_OVERFLOW: return "clock-conversion-overflow";
    case BENCHMARK_CLOCK_UNAVAILABLE: return "clock-backend-unavailable";
    case BENCHMARK_CLOCK_OK: break;
    }
    return "clock-valid";
}

static int compare_capture_semantics(const av_capture *left,
                                     const av_capture *right)
{
    if (left->guest_ticks != right->guest_ticks ||
        left->work_units != right->work_units ||
        left->instructions != right->instructions ||
        left->applied_events != right->applied_events ||
        left->frame_count != right->frame_count ||
        left->sample_count != right->sample_count ||
        memcmp(left->frames, right->frames, sizeof(left->frames)) != 0) {
        return 0;
    }
    for (size_t frame = 0u; frame < FIXTURE_FRAME_COUNT; ++frame) {
        if (left->frame_info[frame].sequence != right->frame_info[frame].sequence ||
            left->frame_info[frame].completion_guest_tick !=
                right->frame_info[frame].completion_guest_tick) {
            return 0;
        }
    }
    for (size_t sample = 0u; sample < FIXTURE_SAMPLE_COUNT; ++sample) {
        if (left->samples[sample].sequence != right->samples[sample].sequence ||
            left->samples[sample].guest_tick != right->samples[sample].guest_tick ||
            left->samples[sample].value != right->samples[sample].value) {
            return 0;
        }
    }
    return 1;
}

static int run_benchmark_trial(const uint8_t *shim,
                               const uint8_t *cartridge,
                               int timed,
                               benchmark_control control,
                               av_capture *capture,
                               benchmark_metrics *metrics,
                               const char **failure)
{
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    oddytwo_input_event events[2];
    uint64_t current = 0u;
    uint64_t driver_start_ns = 0u;
    int driver_clock_valid = 0;
    memset(capture, 0, sizeof(*capture));
    memset(metrics, 0, sizeof(*metrics));
    metrics->measurement_valid = timed;
    *failure = "benchmark-trial-failed";
    make_config(&config, shim, cartridge,
                "installed benchmark shim", "installed benchmark cart");
    if (oddytwo_machine_create(&config, &machine) != ODDYTWO_STATUS_OK ||
        machine == NULL) {
        *failure = "machine-create-failed";
        return 0;
    }
    memset(events, 0, sizeof(events));
    events[0].guest_tick = 17u;
    events[0].state.keyboard_rows[0] = 0x01u;
    events[0].state.joystick_ports[0] =
        ODDYTWO_JOYSTICK_UP | ODDYTWO_JOYSTICK_DOWN | ODDYTWO_JOYSTICK_FIRE;
    events[0].state.joystick_ports[1] =
        ODDYTWO_JOYSTICK_RIGHT | ODDYTWO_JOYSTICK_FIRE;
    events[1].guest_tick = 32u;
    if (oddytwo_machine_enqueue_input(machine, events, 2u) != ODDYTWO_STATUS_OK) {
        *failure = "copied-input-admission-failed";
        oddytwo_machine_destroy(machine);
        return 0;
    }
    memset(events, 0xA5, sizeof(events));

    if (timed != 0) {
        benchmark_clock_status clock_status =
            benchmark_clock_now(&driver_start_ns, 0);
        if (clock_status == BENCHMARK_CLOCK_OK) {
            driver_clock_valid = 1;
        } else {
            metrics->measurement_valid = 0;
        }
    }

    while (current < BENCHMARK_TARGET_TICKS) {
        if (metrics->call_count >= BENCHMARK_MAX_CALLS) {
            *failure = "call-cap-exhausted";
            oddytwo_machine_destroy(machine);
            return 0;
        }
        uint64_t call_target = current + BENCHMARK_CHUNK_TICKS;
        if (call_target > BENCHMARK_TARGET_TICKS) {
            call_target = BENCHMARK_TARGET_TICKS;
        }
        uint64_t requested_ticks = call_target - current;
        uint64_t call_start_ns = 0u;
        int call_clock_started = 0;
        if (timed != 0 && metrics->measurement_valid != 0) {
            benchmark_clock_status clock_status =
                benchmark_clock_now(&call_start_ns, control != BENCHMARK_CONTROL_NONE);
            if (clock_status == BENCHMARK_CLOCK_OK) {
                call_clock_started = 1;
            } else if (control != BENCHMARK_CONTROL_NONE) {
                *failure = benchmark_clock_failure(clock_status);
                active_clock_control = BENCHMARK_CONTROL_NONE;
                oddytwo_machine_destroy(machine);
                return 0;
            } else {
                metrics->measurement_valid = 0;
            }
        }

        oddytwo_status status = ODDYTWO_STATUS_OK;
        if (control == BENCHMARK_CONTROL_NOOP && metrics->call_count == 0u) {
            memset(&run, 0, sizeof(run));
            run.stop_reason = ODDYTWO_STOP_TARGET_REACHED;
        } else {
            status = oddytwo_machine_run_until(machine, call_target,
                                                (uint32_t)requested_ticks, &run);
        }
        ++metrics->call_count;
        if (status != ODDYTWO_STATUS_OK || run.guest_ticks > requested_ticks ||
            run.work_units != run.guest_ticks) {
            *failure = "invalid-run-progress";
            active_clock_control = BENCHMARK_CONTROL_NONE;
            oddytwo_machine_destroy(machine);
            return 0;
        }

        if (call_clock_started != 0) {
            uint64_t call_end_ns = 0u;
            benchmark_clock_status clock_status =
                benchmark_clock_now(&call_end_ns, control != BENCHMARK_CONTROL_NONE);
            if (clock_status != BENCHMARK_CLOCK_OK) {
                if (control != BENCHMARK_CONTROL_NONE) {
                    *failure = benchmark_clock_failure(clock_status);
                    active_clock_control = BENCHMARK_CONTROL_NONE;
                    oddytwo_machine_destroy(machine);
                    return 0;
                }
                metrics->measurement_valid = 0;
            } else if (call_end_ns <= call_start_ns) {
                if (control != BENCHMARK_CONTROL_NONE) {
                    *failure = call_end_ns < call_start_ns ?
                        "clock-backward" : "clock-not-advancing";
                    active_clock_control = BENCHMARK_CONTROL_NONE;
                    oddytwo_machine_destroy(machine);
                    return 0;
                }
                metrics->measurement_valid = 0;
            } else {
                uint64_t duration = call_end_ns - call_start_ns;
                if (metrics->call_count > BENCHMARK_MAX_CALLS ||
                    UINT64_MAX - metrics->api_elapsed_ns < duration) {
                    metrics->measurement_valid = 0;
                } else {
                    metrics->call_ns[metrics->call_count - 1u] = duration;
                    metrics->api_elapsed_ns += duration;
                }
            }
        }

        current += run.guest_ticks;
        capture->guest_ticks += run.guest_ticks;
        capture->work_units += run.work_units;
        capture->instructions += run.instructions;
        capture->applied_events += run.applied_input_events;

        int drained = 0;
        if (control != BENCHMARK_CONTROL_DRAIN_OMITTED &&
            !drain_av(machine, capture, &drained)) {
            *failure = "output-drain-failed";
            active_clock_control = BENCHMARK_CONTROL_NONE;
            oddytwo_machine_destroy(machine);
            return 0;
        }
        if (run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE) {
            ++metrics->pressure_count;
            if (control == BENCHMARK_CONTROL_DRAIN_OMITTED) {
                *failure = "pressure-without-drain";
                active_clock_control = BENCHMARK_CONTROL_NONE;
                oddytwo_machine_destroy(machine);
                return 0;
            }
            if (drained == 0) {
                *failure = "pressure-without-drain";
                oddytwo_machine_destroy(machine);
                return 0;
            }
            continue;
        }
        if (run.guest_ticks == 0u) {
            *failure = "no-progress";
            active_clock_control = BENCHMARK_CONTROL_NONE;
            oddytwo_machine_destroy(machine);
            return 0;
        }
        if (run.stop_reason != ODDYTWO_STOP_TARGET_REACHED || current != call_target) {
            *failure = "short-nonpressure-progress";
            oddytwo_machine_destroy(machine);
            return 0;
        }
    }

    if (control == BENCHMARK_CONTROL_DRAIN_OMITTED) {
        *failure = "pressure-without-drain";
        oddytwo_machine_destroy(machine);
        return 0;
    }
    if (timed != 0 && driver_clock_valid != 0) {
        uint64_t driver_end_ns = 0u;
        benchmark_clock_status clock_status = benchmark_clock_now(&driver_end_ns, 0);
        if (clock_status != BENCHMARK_CLOCK_OK || driver_end_ns <= driver_start_ns) {
            metrics->measurement_valid = 0;
        } else {
            metrics->driver_elapsed_ns = driver_end_ns - driver_start_ns;
        }
    } else if (timed != 0) {
        metrics->measurement_valid = 0;
    }

    if (capture->guest_ticks != BENCHMARK_TARGET_TICKS ||
        capture->work_units != BENCHMARK_TARGET_TICKS ||
        capture->applied_events != 2u ||
        !check_capture_literals(capture, BENCHMARK_TARGET_TICKS,
                                0x0Du, 0x0Cu, 0xEAu)) {
        *failure = "literal-progress-or-av-mismatch";
        oddytwo_machine_destroy(machine);
        return 0;
    }
    uint8_t ram[ODDYTWO_RAM_BYTES];
    size_t ram_capacity = sizeof(ram);
    if (oddytwo_machine_read_ram(machine, ram, &ram_capacity) != ODDYTWO_STATUS_OK ||
        ram_capacity != sizeof(ram) || ram[0x20u] != 0x5Au ||
        ram[0x23u] != 0xE8u || ram[0x24u] != 0xEAu || ram[0x25u] != 0xEDu ||
        ram[0x30u] != 10u || ram[0x33u] != 0x5Au || ram[0x34u] != 0x5Au) {
        *failure = "literal-ram-mismatch";
        oddytwo_machine_destroy(machine);
        return 0;
    }
    oddytwo_machine_destroy(machine);
    *failure = "";
    return 1;
}

#if defined(ODDYTWO_CONSUMER_DARWIN_MEASUREMENT) && ODDYTWO_CONSUMER_DARWIN_MEASUREMENT
static int compare_uint64(const void *left, const void *right)
{
    uint64_t a = *(const uint64_t *)left;
    uint64_t b = *(const uint64_t *)right;
    return (a > b) - (a < b);
}

static int compare_double(const void *left, const void *right)
{
    double a = *(const double *)left;
    double b = *(const double *)right;
    return (a > b) - (a < b);
}
#endif

static uint64_t median_uint64(const uint64_t *sorted, size_t count)
{
    size_t middle = count / 2u;
    if ((count % 2u) != 0u) return sorted[middle];
    return sorted[middle - 1u] +
        (sorted[middle] - sorted[middle - 1u]) / 2u;
}

static double median_double(const double *sorted, size_t count)
{
    size_t middle = count / 2u;
    if ((count % 2u) != 0u) return sorted[middle];
    return sorted[middle - 1u] + (sorted[middle] - sorted[middle - 1u]) / 2.0;
}

#ifndef ODDYTWO_CONSUMER_COMPILER_ID
#define ODDYTWO_CONSUMER_COMPILER_ID "unknown"
#endif
#ifndef ODDYTWO_CONSUMER_COMPILER_VERSION
#define ODDYTWO_CONSUMER_COMPILER_VERSION "unknown"
#endif
#ifndef ODDYTWO_CONSUMER_HOST_OS
#define ODDYTWO_CONSUMER_HOST_OS "unknown"
#endif
#ifndef ODDYTWO_CONSUMER_HOST_ARCH
#define ODDYTWO_CONSUMER_HOST_ARCH "unknown"
#endif

static void print_benchmark_json(benchmark_mode mode,
                                 int measurement_available,
                                 const benchmark_metrics metrics[BENCHMARK_TOTAL_TRIALS],
                                 const double rates[BENCHMARK_MEASURED_TRIALS],
                                 double rate_min,
                                 double rate_median,
                                 double rate_max,
                                 const uint64_t *sorted_latencies,
                                 size_t latency_count,
                                 uint64_t rss_bytes,
                                 uint64_t frame_buffer_bytes,
                                 uint64_t frame_info_buffer_bytes,
                                 uint64_t audio_buffer_bytes,
                                 uint64_t caller_buffer_bytes)
{
    const char *mode_text = mode == BENCHMARK_SEMANTIC ? "semantic" : "timed";
    const char *performance = mode == BENCHMARK_SEMANTIC ?
        "not-measured-instrumented" :
        (measurement_available != 0 ? "measured" : "unavailable");
    const char *clock_backend = "not-sampled";
    const char *rss_backend = "not-sampled";
    if (mode == BENCHMARK_TIMED) {
#if defined(ODDYTWO_CONSUMER_DARWIN_MEASUREMENT) && ODDYTWO_CONSUMER_DARWIN_MEASUREMENT
        clock_backend = measurement_available != 0 ?
            "clock_gettime/CLOCK_MONOTONIC" : "unavailable";
        rss_backend = measurement_available != 0 ?
            "getrusage/RUSAGE_SELF/ru_maxrss" : "unavailable";
#else
        clock_backend = "unavailable";
        rss_backend = "unavailable";
#endif
    }
    (void)setlocale(LC_NUMERIC, "C");
    printf("consumer_benchmark_json: {\"schema\":\"oddytwo-installed-benchmark-v1\","
           "\"mode\":\"%s\",\"performance\":\"%s\","
           "\"compiler\":\"%s %s\",\"os\":\"%s\",\"architecture\":\"%s\","
           "\"monotonic_backend\":\"%s\",\"rss_backend\":\"%s\","
           "\"warmups\":1,\"measured_trials\":3,\"target_guest_ticks\":23933,"
           "\"chunk_guest_ticks\":128,\"max_calls_per_trial\":1024,"
           "\"semantic_validation\":\"pass\",\"semantic_repeatability\":\"pass\","
           "\"machine_storage\":\"not measured through opaque installed API\","
           "\"limitations\":\"descriptive local observation; shared host load uncontrolled; no speed threshold or real-time claim\"",
           mode_text, performance, ODDYTWO_CONSUMER_COMPILER_ID,
           ODDYTWO_CONSUMER_COMPILER_VERSION, ODDYTWO_CONSUMER_HOST_OS,
           ODDYTWO_CONSUMER_HOST_ARCH, clock_backend, rss_backend);
    if (mode == BENCHMARK_TIMED && measurement_available != 0) {
        size_t nearest_rank_95 = (latency_count * 95u + 99u) / 100u;
        if (nearest_rank_95 == 0u) nearest_rank_95 = 1u;
        printf(",\"throughput_unit\":\"guest_ticks_per_second\","
               "\"throughput_trials\":[%.3f,%.3f,%.3f],"
               "\"throughput_min\":%.3f,\"throughput_median\":%.3f,\"throughput_max\":%.3f,"
               "\"api_call_count\":%zu,\"pressure_count\":%zu,"
               "\"call_latency_unit\":\"nanoseconds\",\"call_latency_count\":%zu,"
               "\"call_latency_min\":%" PRIu64 ",\"call_latency_median\":%" PRIu64 ","
               "\"call_latency_p95_nearest_rank\":%" PRIu64 ",\"call_latency_max\":%" PRIu64 ","
               "\"driver_elapsed_unit\":\"nanoseconds\",\"driver_elapsed_trials\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 "],"
               "\"process_peak_rss_unit\":\"bytes\",\"process_peak_rss\":%" PRIu64 ","
               "\"caller_frame_buffer_bytes\":%" PRIu64 ","
               "\"caller_frame_metadata_buffer_bytes\":%" PRIu64 ","
               "\"caller_audio_buffer_bytes\":%" PRIu64 ","
               "\"caller_output_buffer_unit\":\"bytes\",\"caller_output_buffer_bytes\":%" PRIu64,
               rates[0], rates[1], rates[2], rate_min, rate_median, rate_max,
               metrics[1].call_count + metrics[2].call_count + metrics[3].call_count,
               metrics[1].pressure_count + metrics[2].pressure_count + metrics[3].pressure_count,
               latency_count, sorted_latencies[0], median_uint64(sorted_latencies, latency_count),
               sorted_latencies[nearest_rank_95 - 1u], sorted_latencies[latency_count - 1u],
               metrics[1].driver_elapsed_ns, metrics[2].driver_elapsed_ns,
               metrics[3].driver_elapsed_ns, rss_bytes, frame_buffer_bytes,
               frame_info_buffer_bytes, audio_buffer_bytes, caller_buffer_bytes);
        printf(",\"call_latency_samples_sorted\":[");
        for (size_t index = 0u; index < latency_count; ++index) {
            printf("%s%" PRIu64, index == 0u ? "" : ",", sorted_latencies[index]);
        }
        putchar(']');
    }
    puts("}");
}

static int run_installed_benchmark(const uint8_t *shim,
                                   const uint8_t *cartridge,
                                   benchmark_mode mode,
                                   benchmark_control control)
{
    av_capture captures[BENCHMARK_TOTAL_TRIALS];
    benchmark_metrics metrics[BENCHMARK_TOTAL_TRIALS];
    const char *failure = "";
    if (control != BENCHMARK_CONTROL_NONE) {
        benchmark_mode control_mode =
            (control == BENCHMARK_CONTROL_CLOCK_FAILED ||
             control == BENCHMARK_CONTROL_CLOCK_UNCHANGED ||
             control == BENCHMARK_CONTROL_CLOCK_BACKWARD ||
             control == BENCHMARK_CONTROL_CLOCK_OVERFLOW) ?
                BENCHMARK_TIMED : BENCHMARK_SEMANTIC;
        int timed = control_mode == BENCHMARK_TIMED;
        active_clock_control = control;
        injected_clock_reads = 0u;
        int succeeded = run_benchmark_trial(shim, cartridge, timed, control,
                                            &captures[0], &metrics[0], &failure);
        active_clock_control = BENCHMARK_CONTROL_NONE;
        if (succeeded == 0 && strcmp(failure, benchmark_control_cause(control)) == 0) {
            printf("consumer_benchmark_control_rejected: %s; cause=%s\n",
                   benchmark_control_name(control), failure);
            return 1;
        }
        return fail("benchmark driver control was accepted or failed for an unrelated cause");
    }

    for (size_t trial = 0u; trial < BENCHMARK_TOTAL_TRIALS; ++trial) {
        int measured = mode == BENCHMARK_TIMED && trial > 0u;
        if (!run_benchmark_trial(shim, cartridge, measured, BENCHMARK_CONTROL_NONE,
                                 &captures[trial], &metrics[trial], &failure)) {
            fprintf(stderr, "installed_consumer_smoke: benchmark rejected: %s\n", failure);
            return 1;
        }
        if (!check_capture_literals(&captures[trial], BENCHMARK_TARGET_TICKS,
                                    0x0Du, 0x0Cu, 0xEAu)) {
            return 1;
        }
        if (trial > 0u && !compare_capture_semantics(&captures[0], &captures[trial])) {
            return fail("benchmark trial semantic output differs from its fresh warmup");
        }
    }

    int measurement_available = mode == BENCHMARK_TIMED;
    uint64_t latency_values[BENCHMARK_MAX_LATENCIES];
    size_t latency_count = 0u;
    uint64_t rss_bytes = 0u;
    uint64_t frame_buffer_bytes = 0u;
    uint64_t frame_info_buffer_bytes = 0u;
    uint64_t audio_buffer_bytes = 0u;
    uint64_t caller_buffer_bytes = 0u;
    double rates[BENCHMARK_MEASURED_TRIALS] = {0.0, 0.0, 0.0};
    double sorted_rates[BENCHMARK_MEASURED_TRIALS] = {0.0, 0.0, 0.0};
    if (mode == BENCHMARK_TIMED) {
#if defined(ODDYTWO_CONSUMER_DARWIN_MEASUREMENT) && ODDYTWO_CONSUMER_DARWIN_MEASUREMENT
        for (size_t trial = 1u; trial < BENCHMARK_TOTAL_TRIALS; ++trial) {
            if (metrics[trial].measurement_valid == 0 ||
                metrics[trial].api_elapsed_ns == 0u ||
                metrics[trial].driver_elapsed_ns == 0u ||
                metrics[trial].call_count == 0u ||
                metrics[trial].call_count > BENCHMARK_MAX_CALLS ||
                latency_count > BENCHMARK_MAX_LATENCIES - metrics[trial].call_count) {
                measurement_available = 0;
                break;
            }
            rates[trial - 1u] =
                ((double)BENCHMARK_TARGET_TICKS * 1000000000.0) /
                (double)metrics[trial].api_elapsed_ns;
            if (!isfinite(rates[trial - 1u]) || rates[trial - 1u] <= 0.0) {
                measurement_available = 0;
                break;
            }
            for (size_t call = 0u; call < metrics[trial].call_count; ++call) {
                uint64_t latency = metrics[trial].call_ns[call];
                if (latency == 0u) {
                    measurement_available = 0;
                    break;
                }
                latency_values[latency_count++] = latency;
            }
            if (measurement_available == 0) break;
        }
        if (measurement_available != 0 && latency_count == 0u) {
            measurement_available = 0;
        }
        if (measurement_available != 0) {
            struct rusage usage;
            if (getrusage(RUSAGE_SELF, &usage) != 0 || usage.ru_maxrss <= 0) {
                measurement_available = 0;
            } else {
                rss_bytes = (uint64_t)usage.ru_maxrss;
            }
        }
        if (measurement_available != 0) {
            uint64_t capture_multiplier = BENCHMARK_TOTAL_TRIALS;
            uint64_t frame_bytes = sizeof(captures[0].frames);
            uint64_t frame_info_bytes = sizeof(captures[0].frame_info);
            uint64_t audio_bytes = sizeof(captures[0].samples);
            if (frame_bytes > UINT64_MAX / capture_multiplier ||
                frame_info_bytes > UINT64_MAX / capture_multiplier ||
                audio_bytes > UINT64_MAX / capture_multiplier) {
                measurement_available = 0;
            } else {
                frame_buffer_bytes = frame_bytes * capture_multiplier;
                frame_info_buffer_bytes = frame_info_bytes * capture_multiplier;
                audio_buffer_bytes = audio_bytes * capture_multiplier;
                if (UINT64_MAX - frame_buffer_bytes < frame_info_buffer_bytes ||
                    UINT64_MAX - frame_buffer_bytes - frame_info_buffer_bytes < audio_buffer_bytes) {
                    measurement_available = 0;
                } else {
                    caller_buffer_bytes = frame_buffer_bytes +
                        frame_info_buffer_bytes + audio_buffer_bytes;
                }
            }
        }
        if (measurement_available != 0) {
            qsort(latency_values, latency_count, sizeof(latency_values[0]), compare_uint64);
            memcpy(sorted_rates, rates, sizeof(rates));
            qsort(sorted_rates, BENCHMARK_MEASURED_TRIALS,
                  sizeof(sorted_rates[0]), compare_double);
        }
#else
        measurement_available = 0;
#endif
    } else {
        measurement_available = 0;
    }

    puts("consumer_benchmark_semantics: PASS");
    print_benchmark_json(mode, measurement_available, metrics, rates,
                         sorted_rates[0], median_double(sorted_rates, BENCHMARK_MEASURED_TRIALS),
                         sorted_rates[BENCHMARK_MEASURED_TRIALS - 1u],
                         latency_values, latency_count, rss_bytes, frame_buffer_bytes,
                         frame_info_buffer_bytes, audio_buffer_bytes, caller_buffer_bytes);
    if (mode == BENCHMARK_SEMANTIC) {
        puts("consumer_benchmark_measurement: NOT_MEASURED_INSTRUMENTED");
    } else if (measurement_available != 0) {
        puts("consumer_benchmark_measurement: PASS");
    } else {
        puts("consumer_benchmark_measurement: UNAVAILABLE");
    }
    return 0;
}

typedef enum character_control {
    CHARACTER_CONTROL_NONE,
    CHARACTER_CONTROL_WRONG_ROW,
    CHARACTER_CONTROL_REVERSED_BITS,
    CHARACTER_CONTROL_MISSING_OUTPUT
} character_control;

typedef enum character_observation {
    CHARACTER_OBSERVATION_OK,
    CHARACTER_OBSERVATION_ROW_SELECTION,
    CHARACTER_OBSERVATION_HORIZONTAL_BIT_ORDER,
    CHARACTER_OBSERVATION_MISSING_FRAME,
    CHARACTER_OBSERVATION_INVALID
} character_observation;

#define CHARACTER_TARGET_TICKS 11967u
#define CHARACTER_SAMPLE_COUNT (CHARACTER_TARGET_TICKS / ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS)

static int character_failure(const char *message)
{
    fprintf(stderr, "installed_consumer_character: %s\n", message);
    return 1;
}

static int character_pixel_is(const uint8_t *pixels, size_t x, size_t y,
                              uint8_t expected)
{
    return pixels != NULL && x < ODDYTWO_VIDEO_WIDTH && y < ODDYTWO_VIDEO_HEIGHT &&
        pixels[y * ODDYTWO_VIDEO_STRIDE_BYTES + x] == expected;
}

static int character_span_is(const uint8_t *pixels, size_t y, size_t first,
                             size_t last, uint8_t expected)
{
    for (size_t x = first; x <= last; ++x) {
        if (!character_pixel_is(pixels, x, y, expected)) return 0;
    }
    return 1;
}

static int check_initial_character_frame(const uint8_t *pixels)
{
    /* The first assertion is the transparent x=28 gap used by the row control. */
    if (!character_pixel_is(pixels, 28u, 40u, 0u)) return 0;
    for (size_t y = 40u; y <= 41u; ++y) {
        if (!character_span_is(pixels, y, 26u, 27u, 0x0Au) ||
            !character_span_is(pixels, y, 28u, 29u, 0u) ||
            !character_span_is(pixels, y, 30u, 31u, 0x0Au) ||
            !character_span_is(pixels, y, 32u, 34u, 0u)) return 0;
    }
    for (size_t y = 42u; y <= 43u; ++y) {
        if (!character_span_is(pixels, y, 26u, 29u, 0x0Au) ||
            !character_span_is(pixels, y, 30u, 31u, 0u)) return 0;
    }
    return 1;
}

static int check_wrong_row_character_frame(const uint8_t *pixels)
{
    if (!character_pixel_is(pixels, 28u, 40u, 0x0Au)) return 0;
    for (size_t y = 40u; y <= 41u; ++y) {
        if (!character_span_is(pixels, y, 26u, 29u, 0x0Au) ||
            !character_span_is(pixels, y, 30u, 31u, 0u)) return 0;
    }
    for (size_t y = 42u; y <= 43u; ++y) {
        if (!character_span_is(pixels, y, 26u, 27u, 0x0Au) ||
            !character_span_is(pixels, y, 28u, 29u, 0u) ||
            !character_span_is(pixels, y, 30u, 31u, 0x0Au)) return 0;
    }
    return character_pixel_is(pixels, 34u, 40u, 0u);
}

static int check_reversed_bits_character_frame(const uint8_t *pixels)
{
    /* 05h lights bit positions x=36 and x=40 when read MSB first. */
    if (!character_pixel_is(pixels, 28u, 40u, 0u)) return 0;
    for (size_t y = 40u; y <= 41u; ++y) {
        if (!character_span_is(pixels, y, 26u, 35u, 0u) ||
            !character_span_is(pixels, y, 36u, 37u, 0x0Au) ||
            !character_span_is(pixels, y, 38u, 39u, 0u) ||
            !character_span_is(pixels, y, 40u, 41u, 0x0Au)) return 0;
    }
    for (size_t y = 42u; y <= 43u; ++y) {
        if (!character_span_is(pixels, y, 26u, 29u, 0x0Au)) return 0;
    }
    return 1;
}

static int check_updated_character_frame(const uint8_t *pixels)
{
    for (size_t y = 40u; y <= 41u; ++y) {
        if (!character_span_is(pixels, y, 26u, 31u, 0u) ||
            !character_span_is(pixels, y, 32u, 33u, 0x0Au) ||
            !character_span_is(pixels, y, 34u, 35u, 0u) ||
            !character_span_is(pixels, y, 36u, 37u, 0x0Au)) return 0;
    }
    for (size_t y = 42u; y <= 43u; ++y) {
        if (!character_span_is(pixels, y, 26u, 29u, 0u)) return 0;
    }
    return 1;
}

static int check_positive_character_frames(const uint8_t *initial,
                                           const uint8_t *updated)
{
    return check_initial_character_frame(initial) &&
        check_updated_character_frame(updated);
}

static character_observation observe_character_capture(
    const av_capture *capture, character_control control)
{
    if (capture == NULL || capture->frame_count < 2u) {
        return CHARACTER_OBSERVATION_MISSING_FRAME;
    }
    if (capture->frame_count != 2u) return CHARACTER_OBSERVATION_INVALID;
    const uint8_t *initial = capture->frames[0];
    const uint8_t *updated = capture->frames[1];
    if (control == CHARACTER_CONTROL_WRONG_ROW) {
        if (check_positive_character_frames(initial, updated) ||
            !check_updated_character_frame(updated)) {
            return CHARACTER_OBSERVATION_INVALID;
        }
        if (!character_pixel_is(initial, 28u, 40u, 0x0Au)) {
            return CHARACTER_OBSERVATION_INVALID;
        }
        return check_wrong_row_character_frame(initial) &&
                check_updated_character_frame(updated) ?
            CHARACTER_OBSERVATION_ROW_SELECTION : CHARACTER_OBSERVATION_INVALID;
    }
    if (control == CHARACTER_CONTROL_REVERSED_BITS) {
        if (check_positive_character_frames(initial, updated) ||
            !check_updated_character_frame(updated)) {
            return CHARACTER_OBSERVATION_INVALID;
        }
        if (!character_pixel_is(initial, 28u, 40u, 0u)) {
            return CHARACTER_OBSERVATION_INVALID;
        }
        return check_reversed_bits_character_frame(initial) &&
                check_updated_character_frame(updated) ?
            CHARACTER_OBSERVATION_HORIZONTAL_BIT_ORDER : CHARACTER_OBSERVATION_INVALID;
    }
    return check_positive_character_frames(initial, updated) ?
        CHARACTER_OBSERVATION_OK : CHARACTER_OBSERVATION_INVALID;
}

static int check_character_capture_schedule(const av_capture *capture)
{
    if (capture == NULL || capture->guest_ticks != CHARACTER_TARGET_TICKS ||
        capture->work_units != CHARACTER_TARGET_TICKS || capture->instructions == 0u ||
        capture->frame_count != 2u || capture->sample_count != CHARACTER_SAMPLE_COUNT) {
        return 0;
    }
    static const uint64_t frame_ticks[2] = {5984u, 11967u};
    for (size_t frame = 0u; frame < 2u; ++frame) {
        if (capture->frame_info[frame].sequence != frame + 1u ||
            capture->frame_info[frame].completion_guest_tick != frame_ticks[frame]) {
            return 0;
        }
    }
    for (size_t sample = 0u; sample < capture->sample_count; ++sample) {
        if (capture->samples[sample].sequence != sample + 1u ||
            capture->samples[sample].guest_tick != (uint64_t)(sample + 1u) * 91u ||
            capture->samples[sample].value != 0) return 0;
    }
    return 1;
}

static uint8_t reverse_character_byte(uint8_t value)
{
    uint8_t reversed = 0u;
    for (unsigned bit = 0u; bit < 8u; ++bit) {
        reversed = (uint8_t)((uint8_t)(reversed << 1u) | (value & 1u));
        value = (uint8_t)(value >> 1u);
    }
    return reversed;
}

static int run_installed_character(int argc, char **argv)
{
    if (argc != 5 && argc != 6) {
        return character_failure("expected --character shim, cartridge, table, and optional control");
    }
    character_control control = CHARACTER_CONTROL_NONE;
    if (argc == 6) {
        if (strcmp(argv[5], "--character-control=wrong-row") == 0) {
            control = CHARACTER_CONTROL_WRONG_ROW;
        } else if (strcmp(argv[5], "--character-control=reversed-bits") == 0) {
            control = CHARACTER_CONTROL_REVERSED_BITS;
        } else if (strcmp(argv[5], "--character-control=missing-output") == 0) {
            control = CHARACTER_CONTROL_MISSING_OUTPUT;
        } else {
            return character_failure("unknown character control");
        }
    }

    uint8_t shim[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t table[ODDYTWO_CHARACTER_BYTES];
    if (!read_exact_file(argv[2], shim, sizeof(shim))) {
        return character_failure("shim input is missing, truncated, or oversized");
    }
    if (!read_exact_file(argv[3], cartridge, sizeof(cartridge))) {
        return character_failure("character cartridge input is missing, truncated, or oversized");
    }
    if (!read_exact_file(argv[4], table, sizeof(table))) {
        return character_failure("character table input is missing, truncated, or oversized");
    }
    if (control == CHARACTER_CONTROL_WRONG_ROW) {
        uint8_t first_row = table[0x03Fu];
        table[0x03Fu] = table[0x040u];
        table[0x040u] = first_row;
    } else if (control == CHARACTER_CONTROL_REVERSED_BITS) {
        table[0x03Fu] = reverse_character_byte(table[0x03Fu]);
    }

    oddytwo_machine_config config;
    make_config(&config, shim, cartridge,
                "installed character shim", "installed character cartridge");
    static const uint8_t character_label[] = "installed character table";
    oddytwo_character_descriptor characters;
    memset(&characters, 0, sizeof(characters));
    characters.route_id = ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE;
    characters.table.data = table;
    characters.table.size = sizeof(table);
    characters.label = character_label;
    characters.label_size = sizeof(character_label) - 1u;

    oddytwo_machine *machine = NULL;
    oddytwo_status status = oddytwo_machine_create_with_characters(
        &config, &characters, &machine);
    if (status != ODDYTWO_STATUS_OK || machine == NULL) {
        if (machine != NULL) oddytwo_machine_destroy(machine);
        return character_failure("public character-aware machine creation failed");
    }

    static av_capture capture;
    int completed = run_av_capture(machine, 0u, CHARACTER_TARGET_TICKS, 1, &capture);
    oddytwo_machine_destroy(machine);
    if (completed == 0) return character_failure("bounded character guest execution failed");
    if (!check_character_capture_schedule(&capture)) {
        return character_failure("frame, audio, or guest-time ledger did not match the fixed schedule");
    }

    character_observation observation = observe_character_capture(
        &capture, control == CHARACTER_CONTROL_MISSING_OUTPUT ?
            CHARACTER_CONTROL_NONE : control);
    if (control == CHARACTER_CONTROL_MISSING_OUTPUT &&
        observation == CHARACTER_OBSERVATION_OK) {
        /* Drop one actually collected frame after real execution and the positive oracle. */
        capture.frame_count = 1u;
        observation = observe_character_capture(&capture, CHARACTER_CONTROL_NONE);
    }
    if (control != CHARACTER_CONTROL_NONE) {
        const char *cause = NULL;
        if (control == CHARACTER_CONTROL_WRONG_ROW &&
            observation == CHARACTER_OBSERVATION_ROW_SELECTION) {
            cause = "row-selection";
        } else if (control == CHARACTER_CONTROL_REVERSED_BITS &&
                   observation == CHARACTER_OBSERVATION_HORIZONTAL_BIT_ORDER) {
            cause = "horizontal-bit-order";
        } else if (control == CHARACTER_CONTROL_MISSING_OUTPUT &&
                   observation == CHARACTER_OBSERVATION_MISSING_FRAME) {
            cause = "missing-frame";
        }
        if (cause == NULL) {
            return character_failure("requested control did not reach its exact observation cause");
        }
        const char *name = control == CHARACTER_CONTROL_WRONG_ROW ? "wrong-row" :
            control == CHARACTER_CONTROL_REVERSED_BITS ? "reversed-bits" : "missing-output";
        fprintf(stderr, "consumer_character_control_rejected: %s; cause=%s\n", name, cause);
        return 1;
    }
    if (observation != CHARACTER_OBSERVATION_OK) {
        return character_failure("literal character pixels differ from the independent oracle");
    }
    puts("consumer_character_route: PASS");
    return 0;
}

#define HELLO_TARGET_TICKS 11967u
#define HELLO_SAMPLE_COUNT \
    (HELLO_TARGET_TICKS / ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS)

typedef enum hello_raster_result {
    HELLO_RASTER_INVALID,
    HELLO_RASTER_MATCH,
    HELLO_RASTER_DISABLED_PRINTCHAR
} hello_raster_result;

static const uint8_t hello_firmware_label[] = "installed Hello firmware";
static const uint8_t hello_cartridge_label[] = "installed Hello cartridge";
static const uint8_t hello_glyphs_label[] = "installed Hello glyphs";

static int hello_failure(const char *message)
{
    fprintf(stderr, "installed_consumer_hello: %s\n", message);
    return 1;
}

static int hello_identity_matches(oddytwo_machine *machine)
{
    oddytwo_identity route_identity;
    oddytwo_character_identity character_identity;
    size_t route_capacity = sizeof(route_identity);
    size_t character_capacity = sizeof(character_identity);
    return oddytwo_machine_copy_identity(machine, &route_identity,
                                          &route_capacity) == ODDYTWO_STATUS_OK &&
        route_capacity == sizeof(route_identity) &&
        route_identity.profile_id == ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244 &&
        route_identity.board_id == ODDYTWO_BOARD_UNBANKED_2K &&
        route_identity.shim_route_id == ODDYTWO_ROUTE_ORIGINAL_HELLO_FIRMWARE &&
        route_identity.cartridge_route_id ==
            ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE &&
        route_identity.shim_label_size == sizeof(hello_firmware_label) - 1u &&
        memcmp(route_identity.shim_label, hello_firmware_label,
               sizeof(hello_firmware_label) - 1u) == 0 &&
        route_identity.cartridge_label_size == sizeof(hello_cartridge_label) - 1u &&
        memcmp(route_identity.cartridge_label, hello_cartridge_label,
               sizeof(hello_cartridge_label) - 1u) == 0 &&
        oddytwo_machine_copy_character_identity(
            machine, &character_identity, &character_capacity) == ODDYTWO_STATUS_OK &&
        character_capacity == sizeof(character_identity) &&
        character_identity.route_id == ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE &&
        character_identity.label_size == sizeof(hello_glyphs_label) - 1u &&
        memcmp(character_identity.label, hello_glyphs_label,
               sizeof(hello_glyphs_label) - 1u) == 0;
}

static int create_hello_machine(const uint8_t *firmware,
                                const uint8_t *cartridge,
                                const uint8_t *glyphs,
                                oddytwo_machine **out_machine)
{
    oddytwo_machine_config config;
    oddytwo_character_descriptor characters;
    memset(&config, 0, sizeof(config));
    config.profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244;
    config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_HELLO_FIRMWARE;
    config.cartridge_route_id = ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE;
    config.shim.data = firmware;
    config.shim.size = ODDYTWO_SHIM_BYTES;
    config.cartridge.data = cartridge;
    config.cartridge.size = ODDYTWO_CARTRIDGE_BYTES;
    config.shim_label = hello_firmware_label;
    config.shim_label_size = sizeof(hello_firmware_label) - 1u;
    config.cartridge_label = hello_cartridge_label;
    config.cartridge_label_size = sizeof(hello_cartridge_label) - 1u;
    memset(&characters, 0, sizeof(characters));
    characters.route_id = ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE;
    characters.table.data = glyphs;
    characters.table.size = ODDYTWO_CHARACTER_BYTES;
    characters.label = hello_glyphs_label;
    characters.label_size = sizeof(hello_glyphs_label) - 1u;

    *out_machine = NULL;
    if (oddytwo_machine_create_with_characters(
            &config, &characters, out_machine) != ODDYTWO_STATUS_OK ||
        *out_machine == NULL || !hello_identity_matches(*out_machine)) {
        oddytwo_machine_destroy(*out_machine);
        *out_machine = NULL;
        return 0;
    }
    return 1;
}

static int hello_firmware_preimage_is_expected(const uint8_t *firmware)
{
    static const uint8_t reset_vector[2] = {0x84u, 0x00u};
    static const uint8_t printchar_entry[2] = {0x24u, 0x80u};
    return memcmp(firmware, reset_vector, sizeof(reset_vector)) == 0 &&
        memcmp(firmware + 0x03EAu, printchar_entry,
               sizeof(printchar_entry)) == 0;
}

static int hello_cartridge_literals_are_expected(const uint8_t *cartridge)
{
    /* Byte addresses and operands are copied from the pinned Hello v1.2 listing. */
    static const uint8_t reset_vector[2] = {0x44u, 0xC3u};
    static const uint8_t start_vector[2] = {0x84u, 0x0Du};
    static const uint8_t hello_text[11] = {
        0x1Du, 0x12u, 0x0Eu, 0x0Eu, 0x17u, 0x0Cu,
        0x11u, 0x17u, 0x13u, 0x0Eu, 0x1Au
    };
    return memcmp(cartridge, reset_vector, sizeof(reset_vector)) == 0 &&
        memcmp(cartridge + 8u, start_vector, sizeof(start_vector)) == 0 &&
        cartridge[0x0Du] == 0x34u && cartridge[0x0Eu] == 0x1Cu &&
        cartridge[0x1Fu] == 0x74u && cartridge[0x20u] == 0xEAu &&
        cartridge[0x23u] == 0x34u && cartridge[0x24u] == 0x27u &&
        memcmp(cartridge + 0x27u, hello_text, sizeof(hello_text)) == 0;
}

static int hello_service_entries_trap_as_expected(
    const uint8_t *firmware,
    const uint8_t *cartridge,
    const uint8_t *glyphs)
{
    static const uint16_t service_entries[4] = {
        0x02C3u, 0x011Cu, 0x03EAu, 0x0127u
    };
    for (size_t index = 0u;
         index < sizeof(service_entries) / sizeof(service_entries[0]);
         ++index) {
        uint16_t entry = service_entries[index];
        uint8_t probe_firmware[ODDYTWO_SHIM_BYTES];
        memcpy(probe_firmware, firmware, sizeof(probe_firmware));
        probe_firmware[entry] = 0x06u;

        oddytwo_machine *machine = NULL;
        if (!create_hello_machine(probe_firmware, cartridge, glyphs, &machine)) {
            return 0;
        }
        oddytwo_run_result run;
        oddytwo_status status = oddytwo_machine_run_until(
            machine, HELLO_TARGET_TICKS, HELLO_TARGET_TICKS, &run);
        oddytwo_machine_destroy(machine);
        if (status != ODDYTWO_STATUS_OK ||
            run.stop_reason != ODDYTWO_STOP_UNSUPPORTED_OPCODE ||
            run.trap_pc != entry || run.trap_opcode != 0x06u ||
            run.work_units != run.guest_ticks || run.applied_input_events != 0u) {
            return 0;
        }
        if (entry == 0x02C3u) {
            if (run.guest_ticks != 4u || run.work_units != 4u ||
                run.instructions != 2u) return 0;
        } else if (run.guest_ticks <= 4u ||
                   run.guest_ticks >= HELLO_TARGET_TICKS ||
                   run.instructions <= 2u) {
            return 0;
        }
    }
    return 1;
}

static int check_hello_capture_schedule(const av_capture *capture)
{
    static const uint64_t frame_ticks[2] = {5984u, 11967u};
    if (capture == NULL || capture->guest_ticks != HELLO_TARGET_TICKS ||
        capture->work_units != HELLO_TARGET_TICKS || capture->instructions == 0u ||
        capture->applied_events != 0u || capture->frame_count != 2u ||
        capture->sample_count != HELLO_SAMPLE_COUNT) {
        return 0;
    }
    for (size_t frame = 0u; frame < 2u; ++frame) {
        if (capture->frame_info[frame].sequence != frame + 1u ||
            capture->frame_info[frame].completion_guest_tick != frame_ticks[frame]) {
            return 0;
        }
    }
    for (size_t sample = 0u; sample < capture->sample_count; ++sample) {
        if (capture->samples[sample].sequence != sample + 1u ||
            capture->samples[sample].guest_tick !=
                (uint64_t)(sample + 1u) * ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS ||
            capture->samples[sample].value != 0) {
            return 0;
        }
    }
    return 1;
}

static uint8_t hello_pixel(const uint8_t *pixels, size_t x, size_t y)
{
    return pixels[y * ODDYTWO_VIDEO_STRIDE_BYTES + x];
}

static hello_raster_result observe_hello_raster(const uint8_t *pixels,
                                                int disabled_printchar)
{
    static const uint8_t expected_glyphs[11][7] = {
        {0x44u, 0x44u, 0x44u, 0x7Cu, 0x44u, 0x44u, 0x44u},
        {0x7Cu, 0x40u, 0x40u, 0x78u, 0x40u, 0x40u, 0x7Cu},
        {0x40u, 0x40u, 0x40u, 0x40u, 0x40u, 0x40u, 0x7Cu},
        {0x40u, 0x40u, 0x40u, 0x40u, 0x40u, 0x40u, 0x7Cu},
        {0x38u, 0x44u, 0x44u, 0x44u, 0x44u, 0x44u, 0x38u},
        {0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u},
        {0x44u, 0x44u, 0x44u, 0x54u, 0x54u, 0x54u, 0x28u},
        {0x38u, 0x44u, 0x44u, 0x44u, 0x44u, 0x44u, 0x38u},
        {0x78u, 0x44u, 0x44u, 0x78u, 0x50u, 0x48u, 0x44u},
        {0x40u, 0x40u, 0x40u, 0x40u, 0x40u, 0x40u, 0x7Cu},
        {0x78u, 0x44u, 0x44u, 0x44u, 0x44u, 0x44u, 0x78u}
    };
    static const size_t cell_origins_x[11] = {
        74u, 90u, 106u, 122u, 138u, 154u, 170u, 186u, 202u, 218u, 234u
    };
    if (pixels == NULL) return HELLO_RASTER_INVALID;

    for (size_t cell = 0u; cell < 11u; ++cell) {
        for (size_t y = 0u; y < 14u; ++y) {
            size_t glyph_row = y / 2u;
            for (size_t x = 0u; x < 16u; ++x) {
                size_t glyph_column = x / 2u;
                int lit = (expected_glyphs[cell][glyph_row] &
                           (uint8_t)(0x80u >> glyph_column)) != 0u;
                uint8_t expected = disabled_printchar != 0 ? 0u :
                    (lit != 0 ? 15u : 0u);
                if (hello_pixel(pixels, cell_origins_x[cell] + x, 32u + y) !=
                    expected) {
                    return HELLO_RASTER_INVALID;
                }
            }
        }
    }
    for (size_t y = 32u; y < 46u; ++y) {
        if (hello_pixel(pixels, 73u, y) != 0u ||
            hello_pixel(pixels, 250u, y) != 0u) return HELLO_RASTER_INVALID;
    }
    for (size_t x = 74u; x < 250u; ++x) {
        if (hello_pixel(pixels, x, 31u) != 0u ||
            hello_pixel(pixels, x, 46u) != 0u) return HELLO_RASTER_INVALID;
    }
    if (disabled_printchar != 0) {
        /* The first lit H dot is x=76,y=32; the disabled service leaves it blank. */
        return hello_pixel(pixels, 76u, 32u) == 0u ?
            HELLO_RASTER_DISABLED_PRINTCHAR : HELLO_RASTER_INVALID;
    }
    return HELLO_RASTER_MATCH;
}

static int hello_registers_are_expected(oddytwo_machine *machine)
{
    uint8_t ram[ODDYTWO_RAM_BYTES];
    size_t capacity = sizeof(ram);
    return oddytwo_machine_read_ram(machine, ram, &capacity) == ODDYTWO_STATUS_OK &&
        capacity == sizeof(ram) && ram[0u] == 0x3Cu && ram[2u] == 0x00u &&
        ram[3u] == 0x78u && ram[4u] == 0x20u && ram[5u] == 0xC0u &&
        ram[6u] == 0x0Eu;
}

static int run_installed_hello(int argc, char **argv)
{
    if (argc != 5 && argc != 6) {
        return hello_failure("expected --hello firmware, cartridge, glyphs, and optional control");
    }
    int disabled_printchar = 0;
    if (argc == 6) {
        if (strcmp(argv[5], "--hello-control=disabled-printchar") != 0) {
            return hello_failure("unknown Hello control");
        }
        disabled_printchar = 1;
    }

    uint8_t firmware[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t glyphs[ODDYTWO_CHARACTER_BYTES];
    if (!read_exact_file(argv[2], firmware, sizeof(firmware))) {
        return hello_failure("firmware input is missing, truncated, or oversized");
    }
    if (!read_exact_file(argv[3], cartridge, sizeof(cartridge))) {
        return hello_failure("cartridge input is missing, truncated, or oversized");
    }
    if (!read_exact_file(argv[4], glyphs, sizeof(glyphs))) {
        return hello_failure("glyph input is missing, truncated, or oversized");
    }
    if (!hello_firmware_preimage_is_expected(firmware)) {
        return hello_failure("firmware reset or service preimage differs from the independent listing");
    }
    if (!hello_cartridge_literals_are_expected(cartridge)) {
        return hello_failure("cartridge reset/start vectors or call operands differ from the pinned listing");
    }
    if (!hello_service_entries_trap_as_expected(firmware, cartridge, glyphs)) {
        return hello_failure("fresh-machine service probe did not trap at its named PC and opcode");
    }

    oddytwo_machine *machine = NULL;
    if (!create_hello_machine(firmware, cartridge, glyphs, &machine)) {
        return hello_failure("public media tuple creation or copied identities failed");
    }
    static av_capture positive_capture;
    if (!run_av_capture(machine, 0u, HELLO_TARGET_TICKS, 0, &positive_capture) ||
        !check_hello_capture_schedule(&positive_capture)) {
        oddytwo_machine_destroy(machine);
        return hello_failure("bounded Hello run did not drain the expected frames and audio");
    }
    if (observe_hello_raster(positive_capture.frames[1], 0) != HELLO_RASTER_MATCH) {
        oddytwo_machine_destroy(machine);
        return hello_failure("completed frame differs from the literal Hello raster");
    }
    if (!hello_registers_are_expected(machine)) {
        oddytwo_machine_destroy(machine);
        return hello_failure("final Hello register values differ from the guest ABI literals");
    }
    oddytwo_machine_destroy(machine);
    if (disabled_printchar == 0) {
        puts("consumer_hello_route: PASS");
        return 0;
    }

    uint8_t disabled_firmware[ODDYTWO_SHIM_BYTES];
    memcpy(disabled_firmware, firmware, sizeof(disabled_firmware));
    if (disabled_firmware[0x03EAu] != 0x24u ||
        disabled_firmware[0x03EBu] != 0x80u) {
        return hello_failure("disabled printchar control preimage differs from JMP 0180h");
    }
    disabled_firmware[0x03EAu] = 0x83u;
    if (!create_hello_machine(disabled_firmware, cartridge, glyphs, &machine)) {
        return hello_failure("disabled printchar machine creation or copied identities failed");
    }
    static av_capture disabled_capture;
    if (!run_av_capture(machine, 0u, HELLO_TARGET_TICKS, 0, &disabled_capture) ||
        !check_hello_capture_schedule(&disabled_capture)) {
        oddytwo_machine_destroy(machine);
        return hello_failure("disabled printchar did not reach and drain the same bounded frames");
    }
    hello_raster_result control_observation =
        observe_hello_raster(disabled_capture.frames[1], 1);
    oddytwo_machine_destroy(machine);
    if (control_observation != HELLO_RASTER_DISABLED_PRINTCHAR) {
        return hello_failure("disabled printchar did not produce the exact absent foreground pixel");
    }
    fputs("consumer_hello_control_rejected: disabled-printchar; cause=printchar-raster\n",
          stderr);
    return 1;
}

#define JOYSTICK_TARGET_TICKS 29917u
#define JOYSTICK_FRAME_COUNT 5u
#define JOYSTICK_SAMPLE_COUNT \
    (JOYSTICK_TARGET_TICKS / ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS)

static const uint8_t joystick_firmware_label[] = "installed joystick firmware";
static const uint8_t joystick_cartridge_label[] = "installed joystick cartridge";

static int joystick_failure(const char *message)
{
    fprintf(stderr, "installed_consumer_joystick: %s\n", message);
    return 1;
}

static int create_joystick_machine(const uint8_t *firmware,
                                  const uint8_t *cartridge,
                                  oddytwo_machine **out_machine)
{
    oddytwo_machine_config config;
    oddytwo_identity identity;
    size_t identity_capacity;
    memset(&config, 0, sizeof(config));
    config.profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ;
    config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_JOYSTICK_FIRMWARE;
    config.cartridge_route_id = ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE;
    config.shim.data = firmware;
    config.shim.size = ODDYTWO_SHIM_BYTES;
    config.cartridge.data = cartridge;
    config.cartridge.size = ODDYTWO_CARTRIDGE_BYTES;
    config.shim_label = joystick_firmware_label;
    config.shim_label_size = sizeof(joystick_firmware_label) - 1u;
    config.cartridge_label = joystick_cartridge_label;
    config.cartridge_label_size = sizeof(joystick_cartridge_label) - 1u;

    *out_machine = NULL;
    if (oddytwo_machine_create(&config, out_machine) != ODDYTWO_STATUS_OK ||
        *out_machine == NULL) {
        oddytwo_machine_destroy(*out_machine);
        *out_machine = NULL;
        return 0;
    }
    identity_capacity = sizeof(identity);
    if (oddytwo_machine_copy_identity(*out_machine, &identity,
                                      &identity_capacity) != ODDYTWO_STATUS_OK ||
        identity_capacity != sizeof(identity) ||
        identity.profile_id != ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ ||
        identity.board_id != ODDYTWO_BOARD_UNBANKED_2K ||
        identity.shim_route_id != ODDYTWO_ROUTE_ORIGINAL_JOYSTICK_FIRMWARE ||
        identity.cartridge_route_id != ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE ||
        identity.shim_label_size != sizeof(joystick_firmware_label) - 1u ||
        memcmp(identity.shim_label, joystick_firmware_label,
               sizeof(joystick_firmware_label) - 1u) != 0 ||
        identity.cartridge_label_size != sizeof(joystick_cartridge_label) - 1u ||
        memcmp(identity.cartridge_label, joystick_cartridge_label,
               sizeof(joystick_cartridge_label) - 1u) != 0) {
        oddytwo_machine_destroy(*out_machine);
        *out_machine = NULL;
        return 0;
    }
    return 1;
}

static int check_joystick_capture_schedule(const av_capture *capture,
                                           uint32_t expected_events)
{
    static const uint64_t frame_ticks[JOYSTICK_FRAME_COUNT] = {
        5984u, 11967u, 17950u, 23933u, 29917u
    };
    if (capture == NULL || capture->guest_ticks != JOYSTICK_TARGET_TICKS ||
        capture->work_units != JOYSTICK_TARGET_TICKS || capture->instructions == 0u ||
        capture->applied_events != expected_events ||
        capture->frame_count != JOYSTICK_FRAME_COUNT ||
        capture->sample_count != JOYSTICK_SAMPLE_COUNT) {
        return 0;
    }
    for (size_t frame = 0u; frame < JOYSTICK_FRAME_COUNT; ++frame) {
        if (capture->frame_info[frame].sequence != frame + 1u ||
            capture->frame_info[frame].completion_guest_tick != frame_ticks[frame]) {
            return 0;
        }
    }
    for (size_t sample = 0u; sample < capture->sample_count; ++sample) {
        if (capture->samples[sample].sequence != sample + 1u ||
            capture->samples[sample].guest_tick !=
                (uint64_t)(sample + 1u) * ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS ||
            capture->samples[sample].value != 0) {
            return 0;
        }
    }
    return 1;
}

static int create_joystick_input_events(oddytwo_input_event events[2],
                                        int joystick_port, uint8_t buttons)
{
    if (events == NULL || (joystick_port != 0 && joystick_port != 1) ||
        (buttons & (uint8_t)~0x1Fu) != 0u) return 0;
    memset(events, 0, sizeof(oddytwo_input_event) * 2u);
    events[0].guest_tick = 6000u;
    events[0].state.joystick_ports[joystick_port] = buttons;
    events[1].guest_tick = 12000u;
    return 1;
}

static int run_joystick_capture(const uint8_t *firmware,
                                const uint8_t *cartridge,
                                int joystick_port,
                                uint8_t buttons,
                                av_capture *capture,
                                uint8_t guest_ram[ODDYTWO_RAM_BYTES])
{
    oddytwo_machine *machine = NULL;
    oddytwo_input_event events[2];
    if (!create_joystick_machine(firmware, cartridge, &machine)) return 0;
    if (joystick_port >= 0) {
        if (!create_joystick_input_events(events, joystick_port, buttons) ||
            oddytwo_machine_enqueue_input(machine, events, 2u) != ODDYTWO_STATUS_OK) {
            oddytwo_machine_destroy(machine);
            return 0;
        }
        memset(events, 0xA5, sizeof(events));
    }
    int completed = run_av_capture(machine, 0u, JOYSTICK_TARGET_TICKS,
                                   0, capture);
    size_t ram_capacity = ODDYTWO_RAM_BYTES;
    int ram_read = completed && oddytwo_machine_read_ram(
        machine, guest_ram, &ram_capacity) == ODDYTWO_STATUS_OK &&
        ram_capacity == ODDYTWO_RAM_BYTES;
    oddytwo_machine_destroy(machine);
    return ram_read && check_joystick_capture_schedule(
        capture, joystick_port < 0 ? 0u : 2u);
}

static uint8_t joystick_pixel(const uint8_t *pixels, size_t x, size_t y)
{
    return pixels[y * ODDYTWO_VIDEO_STRIDE_BYTES + x];
}

static int joystick_sprite_pixel(size_t x, size_t y,
                                 size_t sprite_x, size_t sprite_y,
                                 unsigned shape, unsigned scale)
{
    static const uint8_t rows[9][8] = {
        {0u, 0x30u, 0x60u, 0xFFu, 0xFFu, 0x60u, 0x30u, 0u},
        {0xF8u, 0xE0u, 0xF0u, 0xB8u, 0x9Cu, 0x0Eu, 0x07u, 0x02u},
        {0x18u, 0x3Cu, 0x7Eu, 0x5Au, 0x18u, 0x18u, 0x18u, 0x18u},
        {0x1Fu, 0x07u, 0x0Fu, 0x1Du, 0x39u, 0x70u, 0xE0u, 0x40u},
        {0u, 0x0Cu, 0x06u, 0xFFu, 0xFFu, 0x06u, 0x0Cu, 0u},
        {0x40u, 0xE0u, 0x70u, 0x39u, 0x1Du, 0x0Fu, 0x07u, 0x1Fu},
        {0x18u, 0x18u, 0x18u, 0x18u, 0x5Au, 0x7Eu, 0x3Cu, 0x18u},
        {0x02u, 0x07u, 0x0Eu, 0x9Cu, 0xB8u, 0xF0u, 0xE0u, 0xF8u},
        {0u, 0u, 0u, 0x18u, 0x18u, 0u, 0u, 0u}
    };
    if (shape >= 9u || (scale != 2u && scale != 4u) ||
        x < sprite_x || x >= sprite_x + 8u * scale ||
        y < sprite_y || y >= sprite_y + 8u * scale) return 0;
    size_t column = (x - sprite_x) / scale;
    size_t row = (y - sprite_y) / scale;
    return (rows[shape][row] & (uint8_t)(1u << column)) != 0u;
}

static int check_joystick_frame(const uint8_t *pixels,
                                size_t sprite_x,
                                size_t sprite_y,
                                unsigned shape,
                                unsigned scale)
{
    if (pixels == NULL || shape >= 9u ||
        (scale != 2u && scale != 4u)) return 0;
    for (size_t y = 0u; y < ODDYTWO_VIDEO_HEIGHT; ++y) {
        for (size_t x = 0u; x < ODDYTWO_VIDEO_WIDTH; ++x) {
            uint8_t expected = joystick_sprite_pixel(
                x, y, sprite_x, sprite_y, shape, scale) ? 15u : 0u;
            if (joystick_pixel(pixels, x, y) != expected) return 0;
        }
    }
    return 1;
}

static int check_joystick_result(const av_capture *capture,
                                 const av_capture *neutral,
                                 const uint8_t guest_ram[ODDYTWO_RAM_BYTES],
                                 uint8_t expected_x,
                                 uint8_t expected_y,
                                 unsigned active_shape,
                                 unsigned active_scale)
{
    if (capture == NULL || neutral == NULL || guest_ram == NULL ||
        active_shape >= 9u ||
        (active_scale != 2u && active_scale != 4u)) return 0;
    for (size_t frame = 0u; frame < 3u; ++frame) {
        if (memcmp(neutral->frames[frame], capture->frames[frame],
                   ODDYTWO_VIDEO_FRAME_BYTES) != 0) return 0;
    }
    size_t sprite_x = (size_t)expected_x + 10u;
    size_t sprite_y = expected_y;
    if (!check_joystick_frame(capture->frames[3], sprite_x, sprite_y,
                              active_shape, active_scale) ||
        !check_joystick_frame(capture->frames[4], sprite_x, sprite_y, 8u, 2u)) {
        return 0;
    }
    return guest_ram[0x20u] == expected_x && guest_ram[0x21u] == 0u &&
        guest_ram[0x22u] == expected_y && guest_ram[0x23u] == 0x38u &&
        guest_ram[0x24u] == 8u;
}

static int run_installed_joystick(int argc, char **argv)
{
    if (argc != 4 && argc != 5) {
        return joystick_failure("expected --joystick firmware, cartridge, and optional control");
    }
    int disabled_tableend = 0;
    if (argc == 5) {
        if (strcmp(argv[4], "--joystick-control=disabled-tableend") != 0) {
            return joystick_failure("unknown joystick control");
        }
        disabled_tableend = 1;
    }
    uint8_t firmware[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    if (!read_exact_file(argv[2], firmware, sizeof(firmware))) {
        return joystick_failure("firmware input is missing, truncated, or oversized");
    }
    if (!read_exact_file(argv[3], cartridge, sizeof(cartridge))) {
        return joystick_failure("cartridge input is missing, truncated, or oversized");
    }

    static av_capture neutral_capture;
    static av_capture input_capture;
    uint8_t neutral_ram[ODDYTWO_RAM_BYTES];
    uint8_t input_ram[ODDYTWO_RAM_BYTES];
    if (!run_joystick_capture(firmware, cartridge, -1, 0u, &neutral_capture,
                              neutral_ram) ||
        !check_joystick_frame(neutral_capture.frames[2], 170u, 0x80u, 8u, 2u) ||
        !check_joystick_frame(neutral_capture.frames[3], 170u, 0x80u, 8u, 2u) ||
        !check_joystick_frame(neutral_capture.frames[4], 170u, 0x80u, 8u, 2u) ||
        neutral_ram[0x20u] != 0xA0u || neutral_ram[0x21u] != 0u ||
        neutral_ram[0x22u] != 0x80u || neutral_ram[0x23u] != 0x38u ||
        neutral_ram[0x24u] != 8u) {
        return joystick_failure("neutral run differs from the documented idle dot and coordinates");
    }

    if (!run_joystick_capture(firmware, cartridge, 1,
                              ODDYTWO_JOYSTICK_RIGHT | ODDYTWO_JOYSTICK_FIRE,
                              &input_capture, input_ram) ||
        memcmp(neutral_ram, input_ram, sizeof(neutral_ram)) != 0) {
        return joystick_failure("wrong-port direction and fire changed guest state");
    }
    for (size_t frame = 0u; frame < JOYSTICK_FRAME_COUNT; ++frame) {
        if (memcmp(neutral_capture.frames[frame], input_capture.frames[frame],
                   ODDYTWO_VIDEO_FRAME_BYTES) != 0) {
            return joystick_failure("wrong-port direction and fire changed the idle raster");
        }
    }

    typedef struct joystick_direction_case {
        uint8_t buttons;
        uint8_t guest_x;
        uint8_t guest_y;
        uint8_t shape;
    } joystick_direction_case;
    static const joystick_direction_case directions[8] = {
        {ODDYTWO_JOYSTICK_RIGHT, 0xA1u, 0x80u, 0u},
        {ODDYTWO_JOYSTICK_RIGHT | ODDYTWO_JOYSTICK_UP, 0xA1u, 0x7Fu, 1u},
        {ODDYTWO_JOYSTICK_UP, 0xA0u, 0x7Fu, 2u},
        {ODDYTWO_JOYSTICK_UP | ODDYTWO_JOYSTICK_LEFT, 0x9Fu, 0x7Fu, 3u},
        {ODDYTWO_JOYSTICK_LEFT, 0x9Fu, 0x80u, 4u},
        {ODDYTWO_JOYSTICK_LEFT | ODDYTWO_JOYSTICK_DOWN, 0x9Fu, 0x81u, 5u},
        {ODDYTWO_JOYSTICK_DOWN, 0xA0u, 0x81u, 6u},
        {ODDYTWO_JOYSTICK_DOWN | ODDYTWO_JOYSTICK_RIGHT, 0xA1u, 0x81u, 7u}
    };
    for (size_t direction = 0u; direction < 8u; ++direction) {
        const joystick_direction_case *expected = &directions[direction];
        if (!run_joystick_capture(firmware, cartridge, 0, expected->buttons,
                                  &input_capture, input_ram) ||
            !check_joystick_result(&input_capture, &neutral_capture, input_ram,
                                   expected->guest_x, expected->guest_y,
                                   expected->shape, 2u)) {
            fprintf(stderr,
                    "installed_consumer_joystick: directional input 0x%02x "
                    "differs from its arrow, position, or release oracle\n",
                    (unsigned)expected->buttons);
            return 1;
        }
    }

    if (!run_joystick_capture(firmware, cartridge, 0, ODDYTWO_JOYSTICK_FIRE,
                              &input_capture, input_ram) ||
        !check_joystick_result(&input_capture, &neutral_capture, input_ram,
                               0xA0u, 0x80u, 8u, 4u)) {
        return joystick_failure("fire press and release differ from the independent size and idle recovery oracle");
    }
    if (!run_joystick_capture(firmware, cartridge, 0,
                              ODDYTWO_JOYSTICK_UP | ODDYTWO_JOYSTICK_FIRE,
                              &input_capture, input_ram) ||
        !check_joystick_result(&input_capture, &neutral_capture, input_ram,
                               0xA0u, 0x7Fu, 2u, 4u)) {
        return joystick_failure("simultaneous upward movement and fire differ from the arrow, position, or scaled raster oracle");
    }
    if (!run_joystick_capture(firmware, cartridge, 0,
                              ODDYTWO_JOYSTICK_LEFT | ODDYTWO_JOYSTICK_RIGHT |
                                  ODDYTWO_JOYSTICK_UP,
                              &input_capture, input_ram) ||
        !check_joystick_result(&input_capture, &neutral_capture, input_ram,
                               0xA0u, 0x7Fu, 2u, 2u)) {
        return joystick_failure("opposing horizontal contacts differ from the documented neutral-axis policy");
    }
    if (disabled_tableend == 0) {
        puts("consumer_joystick_route: PASS");
        return 0;
    }

    /* The original firmware's tableend entry is at image byte offset 0132h. */
    if (firmware[0x132u] != 0x44u || firmware[0x133u] != 0xE0u) {
        return joystick_failure("tableend control preimage differs from the assembled JMP 02E0h");
    }
    uint8_t disabled_firmware[ODDYTWO_SHIM_BYTES];
    memcpy(disabled_firmware, firmware, sizeof(disabled_firmware));
    disabled_firmware[0x132u] = 0x83u;
    static av_capture disabled_capture;
    uint8_t disabled_ram[ODDYTWO_RAM_BYTES];
    if (!run_joystick_capture(disabled_firmware, cartridge, 0,
                              ODDYTWO_JOYSTICK_RIGHT,
                              &disabled_capture, disabled_ram)) {
        return joystick_failure("disabled tableend control did not reach the same bounded frame schedule");
    }
    if (check_joystick_frame(disabled_capture.frames[2], 170u, 0x80u, 8u, 2u) ||
        check_joystick_frame(disabled_capture.frames[3], 170u, 0x80u, 8u, 2u) ||
        check_joystick_frame(disabled_capture.frames[4], 170u, 0x80u, 8u, 2u)) {
        return joystick_failure("disabled tableend unexpectedly produced the required sprite raster");
    }
    if (disabled_ram[0x20u] != 0xA1u || disabled_ram[0x21u] != 0u ||
        disabled_ram[0x22u] != 0x80u || disabled_ram[0x23u] != 0x38u ||
        disabled_ram[0x24u] != 8u) {
        return joystick_failure("disabled service changed the bounded guest-side movement result");
    }
    for (size_t frame = 0u; frame < JOYSTICK_FRAME_COUNT; ++frame) {
        for (size_t pixel = 0u; pixel < ODDYTWO_VIDEO_FRAME_BYTES; ++pixel) {
            if (disabled_capture.frames[frame][pixel] != 0u) {
                return joystick_failure("disabled tableend changed output outside the expected missing sprite");
            }
        }
    }
    fputs("consumer_joystick_control_rejected: disabled-tableend; cause=joystick-raster\n",
          stderr);
    return 1;
}

#define COLLISION_AUDIO_CAPACITY 328u
#define COLLISION_MAX_INPUT_EVENTS 8u
#define COLLISION_MAX_ROUTE_FRAMES 152u
#define COLLISION_FIRE_FIRST_AUDIBLE 328u
#define COLLISION_FIRE_LAST_AUDIBLE 1311u
#define COLLISION_FIRE_NONZERO 176u
#define COLLISION_FIRE_SAMPLE_COUNT 1315u
#define COLLISION_FIRE_SAMPLE_CAPACITY 1400u
#define COLLISION_FIRE_REPEAT_OFFSET 1052u
#define COLLISION_FIRE_REPEAT_FIRST 1380u
#define COLLISION_FIRE_REPEAT_LAST 2363u
#define COLLISION_HELD_FIRE_CAPTURE_CAPACITY 2367u
#define COLLISION_TUNE_RECORD_BYTES 32u
#define COLLISION_TUNE_RECORD_OFFSET 119u

static const uint8_t collision_firmware_label[] = "installed Collision firmware";
static const uint8_t collision_cartridge_label[] = "installed Collision cartridge";
static const uint8_t collision_glyphs_label[] = "installed Collision glyphs";

typedef struct collision_input_change {
    uint32_t after_frame;
    uint8_t buttons;
} collision_input_change;

typedef struct collision_keyframe {
    uint32_t frame;
    uint8_t x;
    uint8_t y;
    uint8_t snapshot;
    uint8_t displayed_snapshot;
    uint8_t guest_x;
    uint8_t guest_y;
} collision_keyframe;

typedef struct collision_route_case {
    const char *name;
    uint8_t initial_buttons;
    uint32_t start_after_frame;
    const collision_input_change *changes;
    size_t change_count;
    const collision_keyframe *keyframes;
    size_t keyframe_count;
    uint32_t last_frame;
} collision_route_case;

typedef struct collision_fire_capture {
    oddytwo_audio_sample samples[COLLISION_FIRE_SAMPLE_CAPACITY];
    size_t sample_count;
} collision_fire_capture;

/* The horizontal route's direction schedule and keyframes. The Fire route
 * reuses them unchanged, so a Fire-frame run proves the same guest trajectory
 * and collision snapshot as the quiet twin. */
static const collision_input_change collision_horizontal_changes[] = {
    {10u, ODDYTWO_JOYSTICK_DOWN}, {13u, 0u}
};
static const collision_keyframe collision_horizontal_keyframes[] = {
    {3u, 42u, 56u, 0x00u, 0x00u, 42u, 56u},
    {10u,42u, 51u, 0x00u, 0x00u, 42u, 50u},
    {11u,42u, 50u, 0x20u, 0x00u, 42u, 49u},
    {12u,42u, 49u, 0x20u, 0x20u, 42u, 50u},
    {13u,42u, 50u, 0x20u, 0x20u, 42u, 51u},
    {14u,42u, 51u, 0x00u, 0x20u, 42u, 52u},
    {15u,42u, 52u, 0x00u, 0x00u, 42u, 52u}
};

typedef struct collision_fire_run {
    uint64_t sequence;
    uint32_t count;
    int16_t value;
} collision_fire_run;

/* The qualified installed Fire run, derived independently from the authored
 * score and the frame-IRQ formula. Each entry covers [sequence, sequence+count)
 * at the given value; every sequence not covered is zero.
 *
 * The installed guest calls playsound from inside its frame loop rather than at
 * tick zero, so the parser's four-write span commits one sample (91 ticks)
 * later than the synthetic Phase 15 guest's schedule. This table is exactly
 * the Phase 15 independently derived in-tree run table shifted by 264 samples,
 * the first-audible offset between the two schedules. */
static const collision_fire_run collision_fire_runs[] = {
    {328u, 4u, 32767},  {424u, 4u, 32767},  {460u, 4u, 21844},
    {508u, 4u, 21844},  {556u, 4u, 21844},  {604u, 4u, 21844},
    {652u, 3u, 21844},  {655u, 5u, 32767},  {688u, 4u, 32767},
    {720u, 4u, 32767},  {752u, 4u, 32767},  {784u, 3u, 32767},
    {787u, 5u, 21844},  {812u, 4u, 21844},  {836u, 4u, 21844},
    {860u, 4u, 21844},  {884u, 4u, 21844},  {908u, 4u, 21844},
    {984u, 4u, 32767},  {1000u, 4u, 32767}, {1016u, 4u, 32767},
    {1032u, 4u, 32767}, {1048u, 4u, 32767}, {1064u, 4u, 32767},
    {1080u, 4u, 32767}, {1096u, 4u, 32767}, {1112u, 4u, 32767},
    {1116u, 4u, 21844}, {1128u, 4u, 21844}, {1140u, 4u, 21844},
    {1152u, 4u, 21844}, {1164u, 4u, 21844}, {1176u, 4u, 21844},
    {1188u, 4u, 21844}, {1200u, 4u, 21844}, {1212u, 4u, 21844},
    {1224u, 4u, 21844}, {1236u, 4u, 21844}, {1248u, 4u, 21844},
    {1260u, 4u, 21844}, {1272u, 4u, 21844}, {1284u, 4u, 21844},
    {1296u, 4u, 21844}, {1308u, 4u, 21844}
};

static int16_t collision_fire_expected_value(uint64_t sequence)
{
    for (size_t index = 0u;
         index < sizeof(collision_fire_runs) / sizeof(collision_fire_runs[0]);
         ++index) {
        const collision_fire_run *run = &collision_fire_runs[index];
        if (sequence >= run->sequence &&
            sequence < run->sequence + (uint64_t)run->count) {
            return run->value;
        }
    }
    return 0;
}

/* The authored 32-byte tune record at firmware offset 0077h (119). The
 * controls locate this exact preimage, patch a copy and fail closed. */
static const uint8_t collision_qualified_tune_record[COLLISION_TUNE_RECORD_BYTES] = {
    0x82u, 0x00u, 0x00u, 0x01u, 0x8Fu,
    0x83u, 0x00u, 0x10u, 0x01u, 0x8Au,
    0x82u, 0x01u, 0x01u, 0x01u, 0x8Fu,
    0x82u, 0x04u, 0x10u, 0x41u, 0x8Au,
    0x21u,
    0x82u, 0x11u, 0x11u, 0x11u, 0x8Fu,
    0x83u, 0x24u, 0x92u, 0x49u, 0x8Au,
    0x00u
};

static const uint8_t collision_wrong_tune_record[COLLISION_TUNE_RECORD_BYTES] = {
    0x82u, 0x24u, 0x92u, 0x49u, 0x8Fu,
    0x83u, 0x11u, 0x11u, 0x11u, 0x8Au,
    0x82u, 0x04u, 0x10u, 0x41u, 0x8Fu,
    0x82u, 0x01u, 0x01u, 0x01u, 0x8Au,
    0x21u,
    0x82u, 0x00u, 0x10u, 0x01u, 0x8Fu,
    0x83u, 0x00u, 0x00u, 0x01u, 0x8Au,
    0x00u
};

static const uint8_t collision_sound_disabled_tune_record[COLLISION_TUNE_RECORD_BYTES] = {
    0x82u, 0x00u, 0x00u, 0x01u, 0x0Fu,
    0x83u, 0x00u, 0x10u, 0x01u, 0x0Au,
    0x82u, 0x01u, 0x01u, 0x01u, 0x0Fu,
    0x82u, 0x04u, 0x10u, 0x41u, 0x0Au,
    0x21u,
    0x82u, 0x11u, 0x11u, 0x11u, 0x0Fu,
    0x83u, 0x24u, 0x92u, 0x49u, 0x0Au,
    0x00u
};

/* The wrong-tune run table is the Phase 15 independently derived reversed-score
 * table shifted by 264 samples, the installed first-audible offset. The shifted
 * parser commit moves the 388/391 boundary to 652/655, extends the 652 tail run
 * to 916/917 and moves the 719 start to 984; the nonzero count is therefore 162
 * (the plan's 161 assumed the one-sample-earlier commit) and the last covered
 * sequence is 1311. */
static const collision_fire_run collision_wrong_tune_runs[] = {
    {328u, 4u, 32767},  {340u, 4u, 32767},  {352u, 4u, 32767},
    {364u, 4u, 32767},  {376u, 4u, 32767},  {388u, 4u, 32767},
    {400u, 4u, 32767},  {412u, 4u, 32767},  {424u, 4u, 32767},
    {436u, 4u, 32767},  {448u, 4u, 32767},  {460u, 4u, 21844},
    {476u, 4u, 21844},  {492u, 4u, 21844},  {508u, 4u, 21844},
    {524u, 4u, 21844},  {540u, 4u, 21844},  {556u, 4u, 21844},
    {572u, 4u, 21844},  {588u, 4u, 21844},  {604u, 4u, 21844},
    {620u, 4u, 21844},  {636u, 4u, 21844},  {652u, 3u, 21844},
    {655u, 5u, 32767},  {680u, 4u, 32767},  {704u, 4u, 32767},
    {728u, 4u, 32767},  {752u, 4u, 32767},  {776u, 4u, 32767},
    {788u, 4u, 21844},  {820u, 4u, 21844},  {852u, 4u, 21844},
    {884u, 4u, 21844},  {916u, 2u, 21844},  {984u, 4u, 32767},
    {1032u, 4u, 32767}, {1080u, 4u, 32767}, {1116u, 4u, 21844},
    {1212u, 4u, 21844}, {1308u, 4u, 21844}
};

static int16_t collision_wrong_tune_expected_value(uint64_t sequence)
{
    for (size_t index = 0u;
         index < sizeof(collision_wrong_tune_runs) /
                     sizeof(collision_wrong_tune_runs[0]);
         ++index) {
        const collision_fire_run *run = &collision_wrong_tune_runs[index];
        if (sequence >= run->sequence &&
            sequence < run->sequence + (uint64_t)run->count) {
            return run->value;
        }
    }
    return 0;
}

/* Held Fire: the first tune plays once, 1312-1379 stay silent, and the repeat
 * begins exactly 1052 samples after the first tune with the same authored
 * values. The repeat's last audible sample is 1311 + 1052 = 2363 at tick
 * 215033; the repeat's stop write lands at 215121, so 2364-2367 are zero. */
static int16_t collision_held_fire_expected_value(uint64_t sequence)
{
    if (sequence <= COLLISION_FIRE_LAST_AUDIBLE) {
        return collision_fire_expected_value(sequence);
    }
    if (sequence < COLLISION_FIRE_REPEAT_FIRST) {
        return 0;
    }
    if (sequence <= COLLISION_FIRE_REPEAT_LAST) {
        return collision_fire_expected_value(
            sequence - COLLISION_FIRE_REPEAT_OFFSET);
    }
    return 0;
}

typedef struct collision_run_state {
    oddytwo_machine *machine;
    uint64_t guest_tick;
    uint64_t instructions;
    uint32_t applied_events;
    uint64_t next_frame_sequence;
    uint64_t next_sample_sequence;
    uint32_t chunk_ticks;
    oddytwo_audio_sample *samples;
    size_t sample_capacity;
    size_t sample_count;
    int16_t (*expected_value)(uint64_t sequence);
} collision_run_state;

typedef struct collision_frame_output {
    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_video_frame_info info;
    int has_frame;
} collision_frame_output;

enum {
    COLLISION_CONTROL_NONE,
    COLLISION_CONTROL_DISABLED_SNAPSHOT,
    COLLISION_CONTROL_WRONG_SELECTOR
};

static uint64_t collision_frame_tick(uint64_t frame)
{
    /* 455 dots/line × 263 lines, advanced 20 dots per guest tick. */
    return (frame * 119665u + 19u) / 20u;
}

static int collision_failure(const char *message)
{
    fprintf(stderr, "installed_consumer_collision: %s\n", message);
    return 0;
}

/* Boolean helpers use collision_failure (0 = failed) as their return value.
 * Process-exit paths must instead report a nonzero status so a direct run or a
 * harness that ignores the marker record cannot treat an input error as
 * success. */
static int collision_exit_failure(const char *message)
{
    (void)collision_failure(message);
    return 1;
}

static int collision_create_machine(const uint8_t *firmware,
                                    const uint8_t *cartridge,
                                    const uint8_t *glyphs,
                                    oddytwo_machine **out_machine)
{
    oddytwo_machine_config config;
    oddytwo_character_descriptor characters;
    oddytwo_identity identity;
    oddytwo_character_identity character_identity;
    size_t identity_capacity = sizeof(identity);
    size_t character_capacity = sizeof(character_identity);
    memset(&config, 0, sizeof(config));
    config.profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ;
    config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_COLLISION_FIRMWARE;
    config.cartridge_route_id = ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE;
    config.shim.data = firmware;
    config.shim.size = ODDYTWO_SHIM_BYTES;
    config.cartridge.data = cartridge;
    config.cartridge.size = ODDYTWO_CARTRIDGE_BYTES;
    config.shim_label = collision_firmware_label;
    config.shim_label_size = sizeof(collision_firmware_label) - 1u;
    config.cartridge_label = collision_cartridge_label;
    config.cartridge_label_size = sizeof(collision_cartridge_label) - 1u;
    memset(&characters, 0, sizeof(characters));
    characters.route_id = ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE;
    characters.table.data = glyphs;
    characters.table.size = ODDYTWO_CHARACTER_BYTES;
    characters.label = collision_glyphs_label;
    characters.label_size = sizeof(collision_glyphs_label) - 1u;
    *out_machine = NULL;
    if (oddytwo_machine_create_with_characters(&config, &characters,
                                               out_machine) != ODDYTWO_STATUS_OK ||
        *out_machine == NULL) {
        oddytwo_machine_destroy(*out_machine);
        *out_machine = NULL;
        return 0;
    }
    if (oddytwo_machine_copy_identity(*out_machine, &identity,
                                      &identity_capacity) != ODDYTWO_STATUS_OK ||
        identity_capacity != sizeof(identity) ||
        identity.profile_id != ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ ||
        identity.board_id != ODDYTWO_BOARD_UNBANKED_2K ||
        identity.shim_route_id != ODDYTWO_ROUTE_ORIGINAL_COLLISION_FIRMWARE ||
        identity.cartridge_route_id != ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE ||
        identity.shim_label_size != sizeof(collision_firmware_label) - 1u ||
        memcmp(identity.shim_label, collision_firmware_label,
               sizeof(collision_firmware_label) - 1u) != 0 ||
        identity.cartridge_label_size != sizeof(collision_cartridge_label) - 1u ||
        memcmp(identity.cartridge_label, collision_cartridge_label,
               sizeof(collision_cartridge_label) - 1u) != 0 ||
        oddytwo_machine_copy_character_identity(*out_machine,
            &character_identity, &character_capacity) != ODDYTWO_STATUS_OK ||
        character_capacity != sizeof(character_identity) ||
        character_identity.route_id != ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE ||
        character_identity.label_size != sizeof(collision_glyphs_label) - 1u ||
        memcmp(character_identity.label, collision_glyphs_label,
               sizeof(collision_glyphs_label) - 1u) != 0) {
        oddytwo_machine_destroy(*out_machine);
        *out_machine = NULL;
        return 0;
    }
    return 1;
}

static int collision_drain(collision_run_state *state,
                           collision_frame_output *frame,
                           int *drained_output,
                           int expect_silence)
{
    *drained_output = 0;
    if (state->expected_value == NULL && expect_silence == 0) {
        return collision_failure(
            "audio drain has no value oracle and no silence requirement");
    }
    size_t pixel_capacity = ODDYTWO_VIDEO_FRAME_BYTES;
    oddytwo_video_frame_info info;
    oddytwo_status video_status = oddytwo_machine_copy_video(
        state->machine, NULL, &pixel_capacity, &info);
    if (video_status == ODDYTWO_STATUS_OK) {
        if (frame->has_frame || pixel_capacity != ODDYTWO_VIDEO_FRAME_BYTES ||
            info.sequence != state->next_frame_sequence) {
            return collision_failure("frame sequence or reusable-buffer bound changed");
        }
        size_t copied_capacity = ODDYTWO_VIDEO_FRAME_BYTES;
        if (oddytwo_machine_copy_video(state->machine, frame->pixels,
                &copied_capacity, &frame->info) != ODDYTWO_STATUS_OK ||
            copied_capacity != ODDYTWO_VIDEO_FRAME_BYTES ||
            frame->info.sequence != info.sequence ||
            frame->info.completion_guest_tick != info.completion_guest_tick) {
            return collision_failure("completed raster copy or metadata query changed");
        }
        frame->has_frame = 1;
        ++state->next_frame_sequence;
        *drained_output = 1;
    } else if (video_status != ODDYTWO_STATUS_NO_DATA ||
               pixel_capacity != ODDYTWO_VIDEO_FRAME_BYTES) {
        return collision_failure("video query returned an unexpected status or extent");
    }

    size_t available = 0u;
    oddytwo_status audio_status = oddytwo_machine_read_audio(
        state->machine, NULL, 0u, &available);
    if ((audio_status == ODDYTWO_STATUS_NO_DATA && available != 0u) ||
        (audio_status != ODDYTWO_STATUS_OK &&
         audio_status != ODDYTWO_STATUS_NO_DATA) ||
        available > COLLISION_AUDIO_CAPACITY) {
        return collision_failure("audio query returned an invalid bounded batch");
    }
    if (available != 0u) {
        oddytwo_audio_sample samples[COLLISION_AUDIO_CAPACITY];
        size_t copied = 0u;
        if (oddytwo_machine_read_audio(state->machine, samples, available,
                                       &copied) != ODDYTWO_STATUS_OK ||
            copied != available) {
            return collision_failure("audio drain was incomplete");
        }
        for (size_t index = 0u; index < copied; ++index) {
            ++state->next_sample_sequence;
            if (samples[index].sequence != state->next_sample_sequence ||
                samples[index].guest_tick != state->next_sample_sequence * 91u) {
                return collision_failure(
                    "audio sequence, guest tick, or quiet level changed");
            }
            if (state->expected_value != NULL) {
                if (samples[index].value !=
                    state->expected_value(state->next_sample_sequence)) {
                    fprintf(stderr,
                            "installed_consumer_collision: audio value differs from the run table at sequence %llu: got %d expected %d\n",
                            (unsigned long long)state->next_sample_sequence,
                            (int)samples[index].value,
                            (int)state->expected_value(
                                state->next_sample_sequence));
                    return 0;
                }
            } else if (expect_silence != 0 && samples[index].value != 0) {
                return collision_failure(
                    "audio sequence, guest tick, or quiet level changed");
            }
            if (state->samples != NULL) {
                if (state->sample_count >= state->sample_capacity) {
                    return collision_failure(
                        "bounded audio capture overflowed its caller ledger");
                }
                state->samples[state->sample_count++] = samples[index];
            }
        }
        *drained_output = 1;
    }
    return 1;
}

static int collision_run_to_frame(collision_run_state *state,
                                  uint64_t frame_number,
                                  collision_frame_output *frame,
                                  uint8_t guest_ram[ODDYTWO_RAM_BYTES],
                                  int expect_silence)
{
    uint64_t target = collision_frame_tick(frame_number);
    uint64_t chunk = state->chunk_ticks != 0u ? state->chunk_ticks : 128u;
    memset(frame, 0, sizeof(*frame));
    while (state->guest_tick < target) {
        uint64_t call_target = target - state->guest_tick > chunk
            ? state->guest_tick + chunk : target;
        oddytwo_run_result run;
        oddytwo_status status = oddytwo_machine_run_until(
            state->machine, call_target, call_target - state->guest_tick, &run);
        if (status != ODDYTWO_STATUS_OK || run.guest_ticks == 0u ||
            run.guest_ticks > call_target - state->guest_tick ||
            run.work_units != run.guest_ticks) {
            return collision_failure("bounded guest call returned invalid progress");
        }
        state->guest_tick += run.guest_ticks;
        state->instructions += run.instructions;
        state->applied_events += run.applied_input_events;
        if (run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE) {
            int drained = 0;
            if (!collision_drain(state, frame, &drained, expect_silence) ||
                drained == 0) {
                return collision_failure("output pressure exposed no bounded A/V output");
            }
        } else if (run.stop_reason != ODDYTWO_STOP_TARGET_REACHED ||
                   state->guest_tick != call_target) {
            return collision_failure("guest stopped before the exact frame boundary");
        }
    }
    int drained = 0;
    if (!collision_drain(state, frame, &drained, expect_silence) ||
        frame->has_frame == 0 ||
        frame->info.sequence != frame_number ||
        frame->info.completion_guest_tick != target) {
        return collision_failure("completed frame sequence or tick differs from the raster ledger");
    }
    size_t ram_capacity = ODDYTWO_RAM_BYTES;
    if (oddytwo_machine_read_ram(state->machine, guest_ram, &ram_capacity) !=
            ODDYTWO_STATUS_OK || ram_capacity != ODDYTWO_RAM_BYTES) {
        return collision_failure("guest RAM snapshot was not an exact bounded read");
    }
    return 1;
}

/* Advance without requiring a completed frame: bounded 10-tick calls drain on
 * output pressure into the same capture. Used to observe the repeat's stop
 * state before the guest's next playsound can re-arm the active flag. */
static int collision_advance_to_tick(collision_run_state *state,
                                     uint64_t target,
                                     collision_frame_output *frame,
                                     int expect_silence)
{
    if (state->guest_tick > target) {
        return collision_failure("bounded advance target precedes the guest tick");
    }
    while (state->guest_tick < target) {
        uint64_t remaining = target - state->guest_tick;
        uint64_t call_target = remaining > 10u ? state->guest_tick + 10u : target;
        oddytwo_run_result run;
        oddytwo_status status = oddytwo_machine_run_until(
            state->machine, call_target, call_target - state->guest_tick, &run);
        if (status != ODDYTWO_STATUS_OK || run.guest_ticks == 0u ||
            run.guest_ticks > call_target - state->guest_tick ||
            run.work_units != run.guest_ticks) {
            return collision_failure(
                "bounded advance returned invalid progress");
        }
        state->guest_tick += run.guest_ticks;
        state->instructions += run.instructions;
        state->applied_events += run.applied_input_events;
        if (run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE) {
            int drained = 0;
            if (!collision_drain(state, frame, &drained, expect_silence) ||
                drained == 0) {
                return collision_failure(
                    "bounded advance output pressure exposed no output");
            }
        } else if (run.stop_reason != ODDYTWO_STOP_TARGET_REACHED ||
                   state->guest_tick != call_target) {
            return collision_failure(
                "guest stopped before the exact advance target");
        }
    }
    int drained = 0;
    if (!collision_drain(state, frame, &drained, expect_silence)) {
        return 0;
    }
    if (frame->has_frame != 0) {
        return collision_failure(
            "bounded advance completed a frame before its target");
    }
    return 1;
}

/* Patch a copied firmware image. The qualified record must occur exactly once
 * at offset 119; a zero, duplicate or shifted match fails closed. The AA-only
 * path patches the six control bytes and asserts the rest of the replacement
 * matches the qualified preimage. */
static int collision_apply_tune_record(
    uint8_t image[ODDYTWO_SHIM_BYTES],
    const uint8_t expected[COLLISION_TUNE_RECORD_BYTES],
    const uint8_t replacement[COLLISION_TUNE_RECORD_BYTES],
    int patch_aa_only)
{
    size_t matches = 0u;
    size_t offset = 0u;
    for (size_t index = 0u;
         index + COLLISION_TUNE_RECORD_BYTES <= ODDYTWO_SHIM_BYTES; ++index) {
        if (memcmp(image + index, expected, COLLISION_TUNE_RECORD_BYTES) == 0) {
            ++matches;
            offset = index;
        }
    }
    if (matches != 1u || offset != COLLISION_TUNE_RECORD_OFFSET ||
        memcmp(image + offset, expected, COLLISION_TUNE_RECORD_BYTES) != 0) {
        return collision_failure(
            "tune-record patch did not find exactly one qualified record at offset 119");
    }
    if (patch_aa_only != 0) {
        static const size_t aa_offsets[6] = {4u, 9u, 14u, 19u, 25u, 30u};
        for (size_t index = 0u; index < COLLISION_TUNE_RECORD_BYTES; ++index) {
            int is_aa = 0;
            for (size_t a = 0u; a < 6u; ++a) {
                is_aa |= (index == aa_offsets[a]);
            }
            if (is_aa == 0 && replacement[index] != expected[index]) {
                return collision_failure(
                    "tune-record AA replacement changed a non-AA byte");
            }
        }
        for (size_t index = 0u; index < 6u; ++index) {
            size_t aa = aa_offsets[index];
            if ((expected[aa] & 0x80u) == 0u ||
                replacement[aa] != (uint8_t)(expected[aa] & 0x7Fu)) {
                return collision_failure(
                    "tune-record AA replacement does not clear exactly bit 7");
            }
        }
        for (size_t index = 0u; index < 6u; ++index) {
            size_t aa = aa_offsets[index];
            image[offset + aa] = replacement[aa];
        }
    } else {
        memcpy(image + offset, replacement, COLLISION_TUNE_RECORD_BYTES);
    }
    return 1;
}

static int collision_schedule_fire_pulse(oddytwo_machine *machine)
{
    oddytwo_input_event events[2];
    memset(events, 0, sizeof(events));
    events[0].guest_tick = collision_frame_tick(3u) + 100u;
    events[0].state.joystick_ports[0] = ODDYTWO_JOYSTICK_FIRE;
    events[1].guest_tick = collision_frame_tick(4u) + 100u;
    return oddytwo_machine_enqueue_input(machine, events, 2u) ==
           ODDYTWO_STATUS_OK;
}

static int collision_pixel_is(const uint8_t *pixels, size_t x, size_t y,
                              uint8_t expected)
{
    return pixels[y * ODDYTWO_VIDEO_STRIDE_BYTES + x] == expected;
}

static int collision_grid_pixel(size_t x, size_t y)
{
    return ((y >= 48u && y < 51u && x >= 26u && x < 94u) ||
            (y >= 24u && y < 48u && x >= 58u && x < 62u));
}

static int collision_ball_pixel(size_t x, size_t y,
                                uint8_t ball_x, uint8_t ball_y)
{
    static const uint8_t rows[8] = {
        0x3Cu, 0x7Eu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x7Eu, 0x3Cu
    };
    if (x < (size_t)ball_x + 10u || x >= (size_t)ball_x + 26u ||
        y < ball_y || y >= (size_t)ball_y + 16u) return 0;
    size_t column = (x - ((size_t)ball_x + 10u)) / 2u;
    size_t row = (y - ball_y) / 2u;
    return (rows[row] & (uint8_t)(1u << column)) != 0u;
}

static int collision_triangle_pixel(size_t x, size_t y)
{
    static const uint8_t rows[8] = {
        0x01u, 0x03u, 0x07u, 0x0Fu, 0x1Fu, 0x3Fu, 0x7Fu, 0xFFu
    };
    if (x < 66u || x >= 82u || y < 28u || y >= 44u) return 0;
    size_t column = (x - 66u) / 2u;
    size_t row = (y - 28u) / 2u;
    return (rows[row] & (uint8_t)(1u << column)) != 0u;
}

static uint8_t collision_glyph_row(uint8_t glyph, size_t row)
{
    static const uint8_t rows[0x3Du][8] = {
        [0x00] = {0x3Cu,0x66u,0x6Eu,0x76u,0x66u,0x66u,0x3Cu,0x00u},
        [0x01] = {0x18u,0x38u,0x18u,0x18u,0x18u,0x18u,0x7Eu,0x00u},
        [0x02] = {0x3Cu,0x66u,0x06u,0x0Cu,0x30u,0x60u,0x7Eu,0x00u},
        [0x03] = {0x3Cu,0x66u,0x06u,0x1Cu,0x06u,0x66u,0x3Cu,0x00u},
        [0x04] = {0x0Cu,0x1Cu,0x3Cu,0x6Cu,0x7Eu,0x0Cu,0x0Cu,0x00u},
        [0x05] = {0x7Eu,0x60u,0x7Cu,0x06u,0x06u,0x66u,0x3Cu,0x00u},
        [0x06] = {0x1Cu,0x30u,0x60u,0x7Cu,0x66u,0x66u,0x3Cu,0x00u},
        [0x07] = {0x7Eu,0x06u,0x0Cu,0x18u,0x30u,0x30u,0x30u,0x00u},
        [0x08] = {0x3Cu,0x66u,0x66u,0x3Cu,0x66u,0x66u,0x3Cu,0x00u},
        [0x09] = {0x3Cu,0x66u,0x66u,0x3Eu,0x06u,0x0Cu,0x38u,0x00u},
        [0x12] = {0x7Eu,0x60u,0x60u,0x7Cu,0x60u,0x60u,0x7Eu,0x00u},
        [0x1A] = {0x78u,0x6Cu,0x66u,0x66u,0x66u,0x6Cu,0x78u,0x00u},
        [0x1B] = {0x7Eu,0x60u,0x60u,0x7Cu,0x60u,0x60u,0x60u,0x00u},
        [0x20] = {0x18u,0x3Cu,0x66u,0x66u,0x7Eu,0x66u,0x66u,0x00u},
        [0x23] = {0x3Cu,0x66u,0x60u,0x60u,0x60u,0x66u,0x3Cu,0x00u},
        [0x25] = {0x7Cu,0x66u,0x66u,0x7Cu,0x66u,0x66u,0x7Cu,0x00u},
        [0x3C] = {0x1Cu,0x3Eu,0x7Fu,0x7Eu,0x7Fu,0x3Eu,0x1Cu,0x00u}
    };
    if (glyph >= 0x3Du || row >= 8u) return 0u;
    return rows[glyph][row];
}

static int collision_glyph_pixel(uint8_t glyph, size_t x, size_t y,
                                 size_t left, size_t top)
{
    if (x < left || x >= left + 16u || y < top || y >= top + 16u) return 0;
    size_t column = (x - left) / 2u;
    size_t row = (y - top) / 2u;
    return (collision_glyph_row(glyph, row) & (uint8_t)(0x80u >> column)) != 0u;
}

static uint8_t collision_digit_glyph(uint8_t digit)
{
    static const uint8_t map[16] = {
        0x00u,0x01u,0x02u,0x03u,0x04u,0x05u,0x06u,0x07u,
        0x08u,0x09u,0x20u,0x25u,0x23u,0x1Au,0x12u,0x1Bu
    };
    return map[digit & 0x0Fu];
}

static uint8_t collision_expected_pixel(size_t x, size_t y,
                                       uint8_t ball_x, uint8_t ball_y,
                                       uint8_t displayed_snapshot)
{
    uint8_t pixel = collision_grid_pixel(x, y) ? 4u : 0u;
    if (collision_glyph_pixel(0x3Cu, x, y, 38u, 30u)) pixel = 10u;
    if (collision_glyph_pixel(collision_digit_glyph(displayed_snapshot >> 4u),
                              x, y, 138u, 30u) ||
        collision_glyph_pixel(collision_digit_glyph(displayed_snapshot),
                              x, y, 154u, 30u)) pixel = 15u;
    if (collision_triangle_pixel(x, y)) pixel = 9u;
    if (collision_ball_pixel(x, y, ball_x, ball_y)) pixel = 15u;
    return pixel;
}

static int collision_check_raster(const uint8_t *pixels,
                                  const collision_keyframe *expected)
{
    if (pixels == NULL || expected == NULL) return 0;
    for (size_t y = 0u; y < ODDYTWO_VIDEO_HEIGHT; ++y) {
        for (size_t x = 0u; x < ODDYTWO_VIDEO_WIDTH; ++x) {
            uint8_t wanted = collision_expected_pixel(
                x, y, expected->x, expected->y, expected->displayed_snapshot);
            if (!collision_pixel_is(pixels, x, y, wanted)) return 0;
        }
    }
    return 1;
}

static int collision_enqueue_schedule(oddytwo_machine *machine,
                                      const collision_route_case *route)
{
    if (route->change_count + 1u > COLLISION_MAX_INPUT_EVENTS) return 0;
    oddytwo_input_event events[COLLISION_MAX_INPUT_EVENTS];
    memset(events, 0, sizeof(events));
    events[0].guest_tick = collision_frame_tick(route->start_after_frame) + 100u;
    events[0].state.joystick_ports[0] = route->initial_buttons;
    for (size_t index = 0u; index < route->change_count; ++index) {
        events[index + 1u].guest_tick =
            collision_frame_tick(route->changes[index].after_frame) + 100u;
        events[index + 1u].state.joystick_ports[0] =
            route->changes[index].buttons;
    }
    if (oddytwo_machine_enqueue_input(machine, events,
            route->change_count + 1u) != ODDYTWO_STATUS_OK) return 0;
    memset(events, 0xA5, sizeof(events));
    return 1;
}

static int collision_run_route(const uint8_t *firmware,
                               const uint8_t *cartridge,
                               const uint8_t *glyphs,
                               const collision_route_case *route,
                               int disabled_snapshot,
                               int *control_reached)
{
    uint8_t route_firmware[ODDYTWO_SHIM_BYTES];
    memcpy(route_firmware, firmware, sizeof(route_firmware));
    if (disabled_snapshot != 0) {
        static const uint8_t store_preimage[6] = {0xB8u,0xA2u,0x80u,0xB8u,0x3Du,0xA0u};
        if (memcmp(&route_firmware[0x217u], store_preimage,
                   sizeof(store_preimage)) != 0) {
            return collision_failure("snapshot-control firmware preimage differs from the assembled IRQ store");
        }
        route_firmware[0x21Cu] = 0u;
    }

    collision_run_state state;
    memset(&state, 0, sizeof(state));
    state.next_frame_sequence = 1u;
    if (!collision_create_machine(route_firmware, cartridge, glyphs,
                                  &state.machine) ||
        !collision_enqueue_schedule(state.machine, route)) {
        oddytwo_machine_destroy(state.machine);
        return collision_failure("character-aware route creation or bounded input scheduling failed");
    }

    int saw_control_mismatch = 0;
    size_t next_keyframe = 0u;
    for (uint32_t frame_number = 1u; frame_number <= route->last_frame; ++frame_number) {
        collision_frame_output frame;
        uint8_t guest_ram[ODDYTWO_RAM_BYTES];
        if (!collision_run_to_frame(&state, frame_number, &frame, guest_ram, 1)) {
            oddytwo_machine_destroy(state.machine);
            return 0;
        }
        if (next_keyframe < route->keyframe_count &&
            route->keyframes[next_keyframe].frame == frame_number) {
            const collision_keyframe *expected = &route->keyframes[next_keyframe];
            collision_keyframe raster_expected = *expected;
            if (disabled_snapshot != 0) raster_expected.displayed_snapshot = 0u;
            if (guest_ram[0x20u] != expected->guest_x ||
                guest_ram[0x22u] != expected->guest_y) {
                oddytwo_machine_destroy(state.machine);
                return collision_failure("guest IRAM position differs from the staged next move");
            }
            if (state.instructions == 0u ||
                frame.info.sequence != frame_number ||
                frame.info.completion_guest_tick != collision_frame_tick(frame_number)) {
                oddytwo_machine_destroy(state.machine);
                return collision_failure("route lacks the exact completed-frame execution ledger");
            }
            if (!collision_check_raster(frame.pixels, &raster_expected)) {
                oddytwo_machine_destroy(state.machine);
                return collision_failure("full independent source-derived raster differs at a route checkpoint");
            }
            if (guest_ram[0x3Du] != expected->snapshot) {
                if (disabled_snapshot != 0 && frame_number == expected->frame &&
                    expected->snapshot != 0u && guest_ram[0x3Du] == 0u) {
                    saw_control_mismatch = 1;
                } else {
                    oddytwo_machine_destroy(state.machine);
                    return collision_failure("IRQ snapshot differs from the independent source-derived collision mask");
                }
            }
            ++next_keyframe;
        }
    }

    uint32_t expected_events = (uint32_t)(route->change_count + 1u);
    uint64_t expected_samples = collision_frame_tick(route->last_frame) / 91u;
    if (next_keyframe != route->keyframe_count ||
        state.guest_tick != collision_frame_tick(route->last_frame) ||
        state.applied_events != expected_events || state.instructions == 0u ||
        state.next_frame_sequence != (uint64_t)route->last_frame + 1u ||
        state.next_sample_sequence != expected_samples) {
        oddytwo_machine_destroy(state.machine);
        return collision_failure("route frame, audio, event, or instruction ledger did not complete exactly");
    }
    oddytwo_machine_destroy(state.machine);
    if (disabled_snapshot != 0) {
        if (saw_control_mismatch == 0) {
            return collision_failure("disabled snapshot control did not reach its exact nonzero-versus-zero contact");
        }
        *control_reached = 1;
    }
    return 1;
}

static int collision_run_fire_route(const uint8_t *firmware,
                                    const uint8_t *cartridge,
                                    const uint8_t *glyphs,
                                    uint32_t chunk_ticks,
                                    int emit_records,
                                    int rejected,
                                    collision_fire_capture *fire_capture,
                                    int *control_reached)
{
    /* A one-frame Fire pulse during frame four admits the authored tune once.
     * The guest's per-frame Fire check reaches the first dispatch at frame
     * five, then the parser follows the record's 2/3/2/2/2/3-frame events, its
     * one-frame silence and the stop terminator. */
    enum {
        COLLISION_FIRE_LAST_FRAME = 20u,
        COLLISION_FIRE_FIRST_DISPATCH = 5u
    };
    typedef struct collision_fire_expectation {
        uint8_t dispatch;
        uint8_t remaining;
        uint8_t active;
    } collision_fire_expectation;
    static const collision_fire_expectation fire_schedule[COLLISION_FIRE_LAST_FRAME] = {
        /* 1-4: Fire has not reached playsound yet. */
        {0u, 0u, 0u}, {0u, 0u, 0u}, {0u, 0u, 0u}, {0u, 0u, 0u},
        /* 5-6: E1, two frames. */
        {1u, 2u, 1u}, {1u, 1u, 1u},
        /* 7-9: E2, three frames. */
        {2u, 3u, 1u}, {2u, 2u, 1u}, {2u, 1u, 1u},
        /* 10-11: E3, two frames. */
        {3u, 2u, 1u}, {3u, 1u, 1u},
        /* 12-13: E4, two frames. */
        {4u, 2u, 1u}, {4u, 1u, 1u},
        /* 14: one-frame silence. */
        {5u, 1u, 1u},
        /* 15-16: E5, two frames. */
        {6u, 2u, 1u}, {6u, 1u, 1u},
        /* 17-19: E6, three frames. */
        {7u, 3u, 1u}, {7u, 2u, 1u}, {7u, 1u, 1u},
        /* 20: stop terminator. */
        {8u, 0u, 0u}
    };
    collision_run_state fire;
    collision_run_state quiet;
    collision_fire_capture captured_fire;
    collision_fire_capture captured_quiet;
    memset(&fire, 0, sizeof(fire));
    memset(&quiet, 0, sizeof(quiet));
    memset(&captured_fire, 0, sizeof(captured_fire));
    memset(&captured_quiet, 0, sizeof(captured_quiet));
    fire.next_frame_sequence = 1u;
    quiet.next_frame_sequence = 1u;
    fire.chunk_ticks = chunk_ticks;
    quiet.chunk_ticks = chunk_ticks;
    fire.samples = fire_capture != NULL ? fire_capture->samples
                                        : captured_fire.samples;
    fire.sample_capacity = COLLISION_FIRE_SAMPLE_CAPACITY;
    quiet.samples = captured_quiet.samples;
    quiet.sample_capacity = COLLISION_FIRE_SAMPLE_CAPACITY;
    fire.expected_value = rejected != 0 ? NULL : collision_fire_expected_value;
    if (!collision_create_machine(firmware, cartridge, glyphs, &fire.machine) ||
        !collision_create_machine(firmware, cartridge, glyphs, &quiet.machine)) {
        oddytwo_machine_destroy(fire.machine);
        oddytwo_machine_destroy(quiet.machine);
        return collision_failure("Fire route machine creation failed");
    }
    /* The Fire route reuses the horizontal route's direction schedule on both
     * machines. Only the Fire machine's first event adds Fire, so the guest
     * still sees exactly one frame of Fire while following the same grid
     * trajectory as the quiet twin. */
    oddytwo_input_event fire_events[4];
    oddytwo_input_event quiet_events[4];
    memset(fire_events, 0, sizeof(fire_events));
    memset(quiet_events, 0, sizeof(quiet_events));
    fire_events[0].guest_tick = collision_frame_tick(3u) + 100u;
    fire_events[0].state.joystick_ports[0] =
        ODDYTWO_JOYSTICK_FIRE | ODDYTWO_JOYSTICK_UP;
    fire_events[1].guest_tick = collision_frame_tick(4u) + 100u;
    fire_events[1].state.joystick_ports[0] = ODDYTWO_JOYSTICK_UP;
    fire_events[2].guest_tick = collision_frame_tick(10u) + 100u;
    fire_events[2].state.joystick_ports[0] = ODDYTWO_JOYSTICK_DOWN;
    fire_events[3].guest_tick = collision_frame_tick(13u) + 100u;
    quiet_events[0].guest_tick = collision_frame_tick(3u) + 100u;
    quiet_events[0].state.joystick_ports[0] = ODDYTWO_JOYSTICK_UP;
    quiet_events[1].guest_tick = collision_frame_tick(4u) + 100u;
    quiet_events[1].state.joystick_ports[0] = ODDYTWO_JOYSTICK_UP;
    quiet_events[2].guest_tick = collision_frame_tick(10u) + 100u;
    quiet_events[2].state.joystick_ports[0] = ODDYTWO_JOYSTICK_DOWN;
    quiet_events[3].guest_tick = collision_frame_tick(13u) + 100u;
    if (oddytwo_machine_enqueue_input(fire.machine, fire_events, 4u) !=
            ODDYTWO_STATUS_OK ||
        oddytwo_machine_enqueue_input(quiet.machine, quiet_events, 4u) !=
            ODDYTWO_STATUS_OK) {
        oddytwo_machine_destroy(fire.machine);
        oddytwo_machine_destroy(quiet.machine);
        return collision_failure("Fire route bounded direction scheduling failed");
    }

    size_t next_keyframe = 0u;
    for (uint32_t frame_number = 1u; frame_number <= COLLISION_FIRE_LAST_FRAME;
         ++frame_number) {
        collision_frame_output fire_frame;
        collision_frame_output quiet_frame;
        uint8_t fire_ram[ODDYTWO_RAM_BYTES];
        uint8_t quiet_ram[ODDYTWO_RAM_BYTES];
        char message[200];
        if (!collision_run_to_frame(&fire, frame_number, &fire_frame, fire_ram,
                                    rejected) ||
            !collision_run_to_frame(&quiet, frame_number, &quiet_frame, quiet_ram,
                                    1)) {
            oddytwo_machine_destroy(fire.machine);
            oddytwo_machine_destroy(quiet.machine);
            return 0;
        }
        if (memcmp(fire_frame.pixels, quiet_frame.pixels,
                   ODDYTWO_VIDEO_FRAME_BYTES) != 0 ||
            fire_ram[0x20u] != quiet_ram[0x20u] ||
            fire_ram[0x22u] != quiet_ram[0x22u] ||
            fire_ram[0x3Du] != quiet_ram[0x3Du]) {
            oddytwo_machine_destroy(fire.machine);
            oddytwo_machine_destroy(quiet.machine);
            return collision_failure(
                "Fire route changed the raster, guest position, or snapshot");
        }
        if ((quiet_ram[0x3Fu] & 0x40u) != 0u) {
            oddytwo_machine_destroy(fire.machine);
            oddytwo_machine_destroy(quiet.machine);
            return collision_failure(
                "no-Fire control set 03Fh bit 6");
        }
        if (rejected != 0) {
            /* The rejected selector must leave the active flag, the selector,
             * the dispatch marker and the countdown at their initial values at
             * frame four and at the derived frames F, F+3 and F+6; checking
             * every frame is a superset of those pinned checkpoints. */
            if ((fire_ram[0x3Fu] & 0x40u) != 0u || fire_ram[0x2Cu] != 0u ||
                fire_ram[0x2Bu] != 0u || fire_ram[0x25u] != 0u) {
                oddytwo_machine_destroy(fire.machine);
                oddytwo_machine_destroy(quiet.machine);
                return collision_failure("rejected selector changed the sound state");
            }
            continue;
        }
        const collision_fire_expectation *expected =
            &fire_schedule[frame_number - 1u];
        uint8_t active = (uint8_t)((fire_ram[0x3Fu] & 0x40u) != 0u ? 1u : 0u);
        if (fire_ram[0x2Bu] != expected->dispatch ||
            fire_ram[0x25u] != expected->remaining ||
            active != expected->active) {
            snprintf(message, sizeof(message),
                     "Fire schedule mismatch at frame %u: dispatch=%u expected=%u remaining=%u expected=%u active=%u expected=%u",
                     (unsigned)frame_number, (unsigned)fire_ram[0x2Bu],
                     (unsigned)expected->dispatch, (unsigned)fire_ram[0x25u],
                     (unsigned)expected->remaining, (unsigned)active,
                     (unsigned)expected->active);
            oddytwo_machine_destroy(fire.machine);
            oddytwo_machine_destroy(quiet.machine);
            return collision_failure(message);
        }
        if (expected->dispatch != 0u ? fire_ram[0x2Cu] != 0x2Eu
                                     : fire_ram[0x2Cu] != 0u) {
            snprintf(message, sizeof(message),
                     "Fire selector %02Xh at frame %u, expected %s",
                     (unsigned)fire_ram[0x2Cu], (unsigned)frame_number,
                     expected->dispatch != 0u ? "2Eh" : "0");
            oddytwo_machine_destroy(fire.machine);
            oddytwo_machine_destroy(quiet.machine);
            return collision_failure(message);
        }
        if (next_keyframe <
                sizeof(collision_horizontal_keyframes) /
                    sizeof(collision_horizontal_keyframes[0]) &&
            collision_horizontal_keyframes[next_keyframe].frame == frame_number) {
            const collision_keyframe *keyframe =
                &collision_horizontal_keyframes[next_keyframe];
            if (!collision_check_raster(fire_frame.pixels, keyframe) ||
                !collision_check_raster(quiet_frame.pixels, keyframe) ||
                fire_ram[0x20u] != keyframe->guest_x ||
                fire_ram[0x22u] != keyframe->guest_y ||
                fire_ram[0x3Du] != keyframe->snapshot ||
                quiet_ram[0x20u] != keyframe->guest_x ||
                quiet_ram[0x22u] != keyframe->guest_y ||
                quiet_ram[0x3Du] != keyframe->snapshot) {
                oddytwo_machine_destroy(fire.machine);
                oddytwo_machine_destroy(quiet.machine);
                return collision_failure(
                    "Fire-frame raster, guest position, or IRAM 3Dh snapshot differs from the horizontal-route keyframe");
            }
            ++next_keyframe;
        }
    }

    if (rejected == 0 &&
        next_keyframe != sizeof(collision_horizontal_keyframes) /
                             sizeof(collision_horizontal_keyframes[0])) {
        oddytwo_machine_destroy(fire.machine);
        oddytwo_machine_destroy(quiet.machine);
        return collision_failure(
            "Fire route did not reach every horizontal-route keyframe");
    }

    uint64_t expected_samples = collision_frame_tick(COLLISION_FIRE_LAST_FRAME) / 91u;
    uint64_t expected_tick = collision_frame_tick(COLLISION_FIRE_LAST_FRAME);
    if (fire.guest_tick != expected_tick || quiet.guest_tick != expected_tick ||
        fire.next_frame_sequence != (uint64_t)COLLISION_FIRE_LAST_FRAME + 1u ||
        quiet.next_frame_sequence != (uint64_t)COLLISION_FIRE_LAST_FRAME + 1u ||
        fire.next_sample_sequence != expected_samples ||
        quiet.next_sample_sequence != expected_samples ||
        fire.applied_events != 4u || quiet.applied_events != 4u ||
        fire.instructions == 0u || quiet.instructions == 0u) {
        oddytwo_machine_destroy(fire.machine);
        oddytwo_machine_destroy(quiet.machine);
        return collision_failure(
            "Fire route frame, audio, or instruction ledger did not complete exactly");
    }
    uint8_t quiet_final_ram[ODDYTWO_RAM_BYTES];
    size_t quiet_final_capacity = ODDYTWO_RAM_BYTES;
    if (oddytwo_machine_read_ram(quiet.machine, quiet_final_ram,
                                 &quiet_final_capacity) != ODDYTWO_STATUS_OK ||
        quiet_final_capacity != ODDYTWO_RAM_BYTES ||
        (quiet_final_ram[0x3Fu] & 0x40u) != 0u) {
        oddytwo_machine_destroy(fire.machine);
        oddytwo_machine_destroy(quiet.machine);
        return collision_failure(
            "no-Fire control did not keep 03Fh bit 6 clear");
    }
    for (size_t offset = 0x24u; offset <= 0x2Du; ++offset) {
        if (quiet_final_ram[offset] != 0u) {
            oddytwo_machine_destroy(fire.machine);
            oddytwo_machine_destroy(quiet.machine);
            return collision_failure(
                "no-Fire control did not keep 024h-02Dh zero");
        }
    }
    oddytwo_machine_destroy(fire.machine);
    oddytwo_machine_destroy(quiet.machine);
    if (rejected != 0) {
        if (control_reached != NULL) *control_reached = 1;
        return 1;
    }
    if (fire_capture != NULL) {
        fire_capture->sample_count = fire.sample_count;
    } else {
        captured_fire.sample_count = fire.sample_count;
    }
    captured_quiet.sample_count = quiet.sample_count;
    const collision_fire_capture *observed_fire =
        fire_capture != NULL ? fire_capture : &captured_fire;
    if (observed_fire->sample_count != COLLISION_FIRE_SAMPLE_COUNT ||
        captured_quiet.sample_count != COLLISION_FIRE_SAMPLE_COUNT) {
        return collision_failure(
            "Fire route capture did not reach the frame-20 sample endpoint");
    }
    const oddytwo_audio_sample *first_audible =
        &observed_fire->samples[COLLISION_FIRE_FIRST_AUDIBLE - 1u];
    const oddytwo_audio_sample *last_audible =
        &observed_fire->samples[COLLISION_FIRE_LAST_AUDIBLE - 1u];
    if (first_audible->sequence != COLLISION_FIRE_FIRST_AUDIBLE ||
        first_audible->guest_tick != COLLISION_FIRE_FIRST_AUDIBLE * 91u ||
        first_audible->value != 32767 ||
        last_audible->sequence != COLLISION_FIRE_LAST_AUDIBLE ||
        last_audible->guest_tick != COLLISION_FIRE_LAST_AUDIBLE * 91u ||
        last_audible->value != 21844) {
        return collision_failure(
            "Fire first or last audible sample boundary changed");
    }
    for (uint64_t sequence = (uint64_t)COLLISION_FIRE_LAST_AUDIBLE + 1u;
         sequence <= COLLISION_FIRE_SAMPLE_COUNT; ++sequence) {
        const oddytwo_audio_sample *sample =
            &observed_fire->samples[sequence - 1u];
        if (sample->sequence != sequence || sample->value != 0) {
            return collision_failure(
                "Fire samples after the last audible sample are not zero");
        }
    }
    size_t observed_nonzero = 0u;
    for (size_t index = 0u; index < observed_fire->sample_count; ++index) {
        if (observed_fire->samples[index].value != 0) {
            ++observed_nonzero;
        }
    }
    size_t table_nonzero = 0u;
    for (size_t index = 0u;
         index < sizeof(collision_fire_runs) / sizeof(collision_fire_runs[0]);
         ++index) {
        table_nonzero += collision_fire_runs[index].count;
    }
    if (observed_nonzero != COLLISION_FIRE_NONZERO ||
        table_nonzero != COLLISION_FIRE_NONZERO) {
        return collision_failure(
            "Fire nonzero sample count differs from the run table");
    }
    if (emit_records != 0 && rejected == 0) {
        printf("consumer_collision_fire: PASS first_audible=%llu/%llu/%d last_audible=%llu/%llu/%d nonzero=%zu samples=%zu\n",
               (unsigned long long)first_audible->sequence,
               (unsigned long long)first_audible->guest_tick,
               (int)first_audible->value,
               (unsigned long long)last_audible->sequence,
               (unsigned long long)last_audible->guest_tick,
               (int)last_audible->value,
               observed_nonzero,
               observed_fire->sample_count);
        puts("consumer_collision_control: no-fire outcome=silent");
        puts("consumer_collision_invariants: PASS frames=3-20 keyframes=7");
    }
    return 1;
}

static int collision_run_sound_disabled_control(const uint8_t *firmware,
                                                const uint8_t *cartridge,
                                                const uint8_t *glyphs)
{
    uint8_t patched[ODDYTWO_SHIM_BYTES];
    memcpy(patched, firmware, sizeof(patched));
    if (!collision_apply_tune_record(patched, collision_qualified_tune_record,
                                     collision_sound_disabled_tune_record, 1)) {
        return 0;
    }
    static collision_fire_capture capture;
    memset(&capture, 0, sizeof(capture));
    collision_run_state state;
    memset(&state, 0, sizeof(state));
    state.next_frame_sequence = 1u;
    state.chunk_ticks = 128u;
    state.samples = capture.samples;
    state.sample_capacity = COLLISION_FIRE_SAMPLE_CAPACITY;
    state.expected_value = NULL;
    if (!collision_create_machine(patched, cartridge, glyphs, &state.machine)) {
        return collision_failure("sound-disabled control machine creation failed");
    }
    if (!collision_schedule_fire_pulse(state.machine)) {
        oddytwo_machine_destroy(state.machine);
        return collision_failure("sound-disabled control Fire scheduling failed");
    }
    uint8_t final_ram[ODDYTWO_RAM_BYTES];
    for (uint32_t frame_number = 1u; frame_number <= 20u; ++frame_number) {
        collision_frame_output frame;
        if (!collision_run_to_frame(&state, frame_number, &frame, final_ram, 1)) {
            oddytwo_machine_destroy(state.machine);
            return 0;
        }
    }
    oddytwo_machine_destroy(state.machine);
    if (final_ram[0x2Bu] != 8u || final_ram[0x25u] != 0u ||
        (final_ram[0x3Fu] & 0x40u) != 0u) {
        return collision_failure(
            "sound-disabled control did not dispatch the tune to its stop terminator");
    }
    capture.sample_count = state.sample_count;
    if (capture.sample_count != COLLISION_FIRE_SAMPLE_COUNT) {
        return collision_failure(
            "sound-disabled control capture did not reach the frame-20 endpoint");
    }
    for (size_t index = 0u; index < capture.sample_count; ++index) {
        if (capture.samples[index].value != 0) {
            return collision_failure(
                "sound-disabled control produced a nonzero sample");
        }
    }
    puts("consumer_collision_control: sound-disabled outcome=silent");
    return 1;
}

static int collision_run_wrong_tune_control(const uint8_t *firmware,
                                            const uint8_t *cartridge,
                                            const uint8_t *glyphs)
{
    uint8_t patched[ODDYTWO_SHIM_BYTES];
    memcpy(patched, firmware, sizeof(patched));
    if (!collision_apply_tune_record(patched, collision_qualified_tune_record,
                                     collision_wrong_tune_record, 0)) {
        return 0;
    }
    static collision_fire_capture capture;
    memset(&capture, 0, sizeof(capture));
    collision_run_state state;
    memset(&state, 0, sizeof(state));
    state.next_frame_sequence = 1u;
    state.chunk_ticks = 128u;
    state.samples = capture.samples;
    state.sample_capacity = COLLISION_FIRE_SAMPLE_CAPACITY;
    state.expected_value = collision_wrong_tune_expected_value;
    if (!collision_create_machine(patched, cartridge, glyphs, &state.machine)) {
        return collision_failure("wrong-tune control machine creation failed");
    }
    if (!collision_schedule_fire_pulse(state.machine)) {
        oddytwo_machine_destroy(state.machine);
        return collision_failure("wrong-tune control Fire scheduling failed");
    }
    for (uint32_t frame_number = 1u; frame_number <= 20u; ++frame_number) {
        collision_frame_output frame;
        uint8_t ram[ODDYTWO_RAM_BYTES];
        if (!collision_run_to_frame(&state, frame_number, &frame, ram, 0)) {
            oddytwo_machine_destroy(state.machine);
            return 0;
        }
    }
    oddytwo_machine_destroy(state.machine);
    capture.sample_count = state.sample_count;
    if (capture.sample_count != COLLISION_FIRE_SAMPLE_COUNT) {
        return collision_failure(
            "wrong-tune control capture did not reach the frame-20 endpoint");
    }
    size_t nonzero = 0u;
    for (size_t index = 0u; index < capture.sample_count; ++index) {
        if (capture.samples[index].value !=
            collision_wrong_tune_expected_value(capture.samples[index].sequence)) {
            return collision_failure(
                "wrong-tune control sample differs from the reversed-score table");
        }
        if (capture.samples[index].value != 0) {
            ++nonzero;
        }
    }
    if (nonzero != 162u) {
        return collision_failure(
            "wrong-tune control nonzero count differs from 162");
    }
    uint64_t first_difference = 0u;
    for (uint64_t sequence = 1u;
         sequence <= COLLISION_FIRE_SAMPLE_COUNT; ++sequence) {
        int16_t qualified = collision_fire_expected_value(sequence);
        int16_t wrong = collision_wrong_tune_expected_value(sequence);
        if (qualified != wrong) {
            first_difference = sequence;
            if (qualified != 0 || wrong != 32767) {
                return collision_failure(
                    "wrong-tune control first difference is not 0 versus 32767");
            }
            break;
        }
    }
    if (first_difference != 340u) {
        return collision_failure(
            "wrong-tune control first difference is not sequence 340");
    }
    const oddytwo_audio_sample *first_audible = &capture.samples[327];
    if (first_audible->sequence != COLLISION_FIRE_FIRST_AUDIBLE ||
        first_audible->guest_tick != COLLISION_FIRE_FIRST_AUDIBLE * 91u ||
        first_audible->value != 32767) {
        return collision_failure(
            "wrong-tune control first audible sample changed");
    }
    puts("consumer_collision_control: wrong-tune outcome=first-difference-340");
    return 1;
}

static int collision_run_held_fire_control(const uint8_t *firmware,
                                           const uint8_t *cartridge,
                                           const uint8_t *glyphs)
{
    static oddytwo_audio_sample samples[COLLISION_HELD_FIRE_CAPTURE_CAPACITY];
    memset(samples, 0, sizeof(samples));
    collision_run_state state;
    memset(&state, 0, sizeof(state));
    state.next_frame_sequence = 1u;
    state.chunk_ticks = 128u;
    state.samples = samples;
    state.sample_capacity = COLLISION_HELD_FIRE_CAPTURE_CAPACITY;
    state.expected_value = collision_held_fire_expected_value;
    if (!collision_create_machine(firmware, cartridge, glyphs, &state.machine)) {
        return collision_failure("held-Fire control machine creation failed");
    }
    oddytwo_input_event event;
    memset(&event, 0, sizeof(event));
    event.guest_tick = collision_frame_tick(3u) + 100u;
    event.state.joystick_ports[0] = ODDYTWO_JOYSTICK_FIRE;
    if (oddytwo_machine_enqueue_input(state.machine, &event, 1u) !=
        ODDYTWO_STATUS_OK) {
        oddytwo_machine_destroy(state.machine);
        return collision_failure("held-Fire control Fire scheduling failed");
    }
    for (uint32_t frame_number = 1u; frame_number <= 35u; ++frame_number) {
        collision_frame_output frame;
        uint8_t ram[ODDYTWO_RAM_BYTES];
        if (!collision_run_to_frame(&state, frame_number, &frame, ram, 0)) {
            oddytwo_machine_destroy(state.machine);
            return 0;
        }
    }
    collision_frame_output advance_frame;
    memset(&advance_frame, 0, sizeof(advance_frame));
    if (!collision_advance_to_tick(&state, 215200u, &advance_frame, 0)) {
        oddytwo_machine_destroy(state.machine);
        return 0;
    }
    uint8_t ram[ODDYTWO_RAM_BYTES];
    size_t ram_capacity = ODDYTWO_RAM_BYTES;
    if (oddytwo_machine_read_ram(state.machine, ram, &ram_capacity) !=
            ODDYTWO_STATUS_OK ||
        ram_capacity != ODDYTWO_RAM_BYTES || ram[0x2Bu] != 16u ||
        (ram[0x3Fu] & 0x40u) != 0u) {
        oddytwo_machine_destroy(state.machine);
        return collision_failure(
            "held-Fire control did not observe dispatch 16 with 03Fh bit 6 clear at tick 215200");
    }
    collision_frame_output frame36;
    if (!collision_run_to_frame(&state, 36u, &frame36, ram, 0)) {
        oddytwo_machine_destroy(state.machine);
        return 0;
    }
    oddytwo_machine_destroy(state.machine);
    if (state.sample_count != COLLISION_HELD_FIRE_CAPTURE_CAPACITY) {
        return collision_failure(
            "held-Fire control capture did not reach the frame-36 endpoint");
    }
    const oddytwo_audio_sample *repeat_first =
        &samples[COLLISION_FIRE_REPEAT_FIRST - 1u];
    const oddytwo_audio_sample *repeat_last =
        &samples[COLLISION_FIRE_REPEAT_LAST - 1u];
    if (repeat_first->sequence != COLLISION_FIRE_REPEAT_FIRST ||
        repeat_first->guest_tick !=
            (COLLISION_FIRE_REPEAT_FIRST - COLLISION_FIRE_REPEAT_OFFSET) * 91u +
                95732u ||
        repeat_first->value != 32767 ||
        repeat_last->sequence != COLLISION_FIRE_REPEAT_LAST ||
        repeat_last->guest_tick !=
            (COLLISION_FIRE_REPEAT_LAST - COLLISION_FIRE_REPEAT_OFFSET) * 91u +
                95732u ||
        repeat_last->value != 21844) {
        return collision_failure(
            "held-Fire control repeat endpoints changed");
    }
    for (uint64_t sequence = COLLISION_FIRE_LAST_AUDIBLE + 1u;
         sequence < COLLISION_FIRE_REPEAT_FIRST; ++sequence) {
        if (samples[sequence - 1u].value != 0) {
            return collision_failure(
                "held-Fire control gap between the tunes is not zero");
        }
    }
    for (uint64_t sequence = COLLISION_FIRE_REPEAT_FIRST;
         sequence <= COLLISION_FIRE_REPEAT_LAST; ++sequence) {
        uint64_t original = sequence - COLLISION_FIRE_REPEAT_OFFSET;
        if (samples[sequence - 1u].value !=
                collision_fire_expected_value(original) ||
            samples[sequence - 1u].guest_tick != original * 91u + 95732u) {
            return collision_failure(
                "held-Fire control repeat does not match the 1052-sample offset");
        }
    }
    for (uint64_t sequence = COLLISION_FIRE_REPEAT_LAST + 1u;
         sequence <= COLLISION_HELD_FIRE_CAPTURE_CAPACITY; ++sequence) {
        if (samples[sequence - 1u].value != 0) {
            return collision_failure(
                "held-Fire control samples after the repeat stop are not zero");
        }
    }
    puts("consumer_collision_control: held-fire outcome=repeat-1052");
    return 1;
}

static int collision_run_fire_control(const uint8_t *firmware,
                                      const uint8_t *cartridge,
                                      const uint8_t *glyphs)
{
    return collision_run_sound_disabled_control(firmware, cartridge, glyphs) &&
           collision_run_wrong_tune_control(firmware, cartridge, glyphs) &&
           collision_run_held_fire_control(firmware, cartridge, glyphs);
}

static int run_installed_collision(int argc, char **argv)
{
    if (argc != 5 && argc != 6) {
        return collision_exit_failure("expected --collision firmware, cartridge, glyphs, and one optional control");
    }
    int control = COLLISION_CONTROL_NONE;
    if (argc == 6) {
        if (strcmp(argv[5], "--collision-control=disabled-snapshot") == 0) {
            control = COLLISION_CONTROL_DISABLED_SNAPSHOT;
        } else if (strcmp(argv[5], "--collision-control=wrong-selector") == 0) {
            control = COLLISION_CONTROL_WRONG_SELECTOR;
        } else {
            return collision_exit_failure("unknown Collision control");
        }
    }
    uint8_t firmware[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t glyphs[ODDYTWO_CHARACTER_BYTES];
    if (!read_exact_file(argv[2], firmware, sizeof(firmware))) {
        return collision_exit_failure("firmware input is missing, truncated, or oversized");
    }
    if (!read_exact_file(argv[3], cartridge, sizeof(cartridge))) {
        return collision_exit_failure("cartridge input is missing, truncated, or oversized");
    }
    if (!read_exact_file(argv[4], glyphs, sizeof(glyphs))) {
        return collision_exit_failure("glyph input is missing, truncated, or oversized");
    }

    /* The guest's playsound call loads the tune selector through the 23h
     * opcode at 0x7F and its 2Eh operand at 0x80. Patch only that operand and
     * fail closed unless the assembled preimage is exactly 2Eh. */
    uint8_t cartridge_copy[ODDYTWO_CARTRIDGE_BYTES];
    const uint8_t *route_cartridge = cartridge;
    if (control == COLLISION_CONTROL_WRONG_SELECTOR) {
        memcpy(cartridge_copy, cartridge, sizeof(cartridge_copy));
        if (cartridge_copy[0x80u] != 0x2Eu) {
            return collision_exit_failure(
                "wrong-selector control cartridge preimage at 0x80 differs from the assembled selector operand 2Eh");
        }
        cartridge_copy[0x80u] = 0x28u;
        route_cartridge = cartridge_copy;
    }

    static const collision_route_case horizontal_route = {
        "horizontal-grid", ODDYTWO_JOYSTICK_UP,
        3u,
        collision_horizontal_changes,
        sizeof(collision_horizontal_changes) / sizeof(collision_horizontal_changes[0]),
        collision_horizontal_keyframes,
        sizeof(collision_horizontal_keyframes) / sizeof(collision_horizontal_keyframes[0]),
        15u
    };
    static const collision_input_change triangle_changes[] = {
        {47u, ODDYTWO_JOYSTICK_UP}, {71u, ODDYTWO_JOYSTICK_LEFT},
        {87u, ODDYTWO_JOYSTICK_RIGHT}, {90u, 0u}
    };
    static const collision_keyframe triangle_keyframes[] = {
        {3u, 42u, 56u, 0x00u, 0x00u, 42u, 56u},
        {87u,72u, 32u, 0x00u, 0x00u, 71u, 32u},
        {88u,71u, 32u, 0x02u, 0x00u, 70u, 32u},
        {89u,70u, 32u, 0x02u, 0x02u, 71u, 32u},
        {90u,71u, 32u, 0x02u, 0x02u, 72u, 32u},
        {91u,72u, 32u, 0x00u, 0x02u, 73u, 32u},
        {92u,73u, 32u, 0x00u, 0x00u, 73u, 32u}
    };
    static const collision_route_case triangle_route = {
        "triangle", ODDYTWO_JOYSTICK_RIGHT, 3u,
        triangle_changes, sizeof(triangle_changes) / sizeof(triangle_changes[0]),
        triangle_keyframes, sizeof(triangle_keyframes) / sizeof(triangle_keyframes[0]), 92u
    };
    static const collision_input_change vertical_changes[] = {
        {47u, ODDYTWO_JOYSTICK_UP}, {97u, ODDYTWO_JOYSTICK_LEFT},
        {139u, ODDYTWO_JOYSTICK_DOWN}, {143u, ODDYTWO_JOYSTICK_UP},
        {145u, 0u}
    };
    static const collision_keyframe vertical_keyframes[] = {
        {3u, 42u, 56u, 0x00u, 0x00u, 42u, 56u},
        {143u,44u, 8u,  0x00u, 0x00u, 44u, 9u},
        {144u,44u, 9u,  0x10u, 0x00u, 44u, 10u},
        {145u,44u, 10u, 0x10u, 0x10u, 44u, 9u},
        {146u,44u, 9u,  0x10u, 0x10u, 44u, 8u},
        {147u,44u, 8u,  0x00u, 0x10u, 44u, 8u},
        {148u,44u, 8u,  0x00u, 0x00u, 44u, 8u}
    };
    static const collision_route_case vertical_route = {
        "vertical-grid", ODDYTWO_JOYSTICK_RIGHT, 3u,
        vertical_changes, sizeof(vertical_changes) / sizeof(vertical_changes[0]),
        vertical_keyframes, sizeof(vertical_keyframes) / sizeof(vertical_keyframes[0]), 148u
    };
    static const collision_input_change ship_changes[] = {
        {45u, ODDYTWO_JOYSTICK_UP}, {71u, ODDYTWO_JOYSTICK_RIGHT},
        {87u, ODDYTWO_JOYSTICK_LEFT}, {90u, 0u}
    };
    static const collision_keyframe ship_keyframes[] = {
        {3u, 42u, 56u, 0x00u, 0x00u, 42u, 56u},
        {86u,13u, 30u, 0x00u, 0x00u, 14u, 30u},
        {87u,14u, 30u, 0x00u, 0x00u, 15u, 30u},
        {88u,15u, 30u, 0x80u, 0x00u, 16u, 30u},
        {89u,16u, 30u, 0x80u, 0x80u, 15u, 30u},
        {90u,15u, 30u, 0x80u, 0x80u, 14u, 30u},
        {91u,14u, 30u, 0x00u, 0x80u, 13u, 30u},
        {92u,13u, 30u, 0x00u, 0x00u, 13u, 30u}
    };
    static const collision_route_case ship_route = {
        "ship-character", ODDYTWO_JOYSTICK_LEFT, 3u,
        ship_changes, sizeof(ship_changes) / sizeof(ship_changes[0]),
        ship_keyframes, sizeof(ship_keyframes) / sizeof(ship_keyframes[0]), 92u
    };
    int control_reached = 0;
    if (control == COLLISION_CONTROL_DISABLED_SNAPSHOT) {
        if (!collision_run_route(firmware, cartridge, glyphs, &horizontal_route,
                                 1, &control_reached)) return 1;
    } else if (control == COLLISION_CONTROL_WRONG_SELECTOR) {
        if (!collision_run_fire_route(firmware, route_cartridge, glyphs, 128u,
                                      0, 1, NULL, &control_reached)) return 1;
    } else {
        const collision_route_case *routes[] = {
            &horizontal_route, &triangle_route, &vertical_route, &ship_route
        };
        for (size_t index = 0u; index < sizeof(routes) / sizeof(routes[0]); ++index) {
            if (!collision_run_route(firmware, cartridge, glyphs, routes[index],
                                     0, &control_reached)) return 1;
        }
        if (!collision_run_fire_route(firmware, cartridge, glyphs, 128u, 1, 0,
                                      NULL, &control_reached)) return 1;
        static collision_fire_capture partition_full;
        static collision_fire_capture partition_chunked;
        memset(&partition_full, 0, sizeof(partition_full));
        memset(&partition_chunked, 0, sizeof(partition_chunked));
        if (!collision_run_fire_route(firmware, cartridge, glyphs, 128u, 0, 0,
                                      &partition_full, &control_reached) ||
            !collision_run_fire_route(firmware, cartridge, glyphs, 37u, 0, 0,
                                      &partition_chunked, &control_reached)) {
            return 1;
        }
        if (partition_full.sample_count != COLLISION_FIRE_SAMPLE_COUNT ||
            partition_chunked.sample_count != COLLISION_FIRE_SAMPLE_COUNT) {
            return collision_exit_failure(
                "Fire partition sample counts differ from the frame-20 endpoint");
        }
        for (size_t index = 0u; index < partition_full.sample_count; ++index) {
            if (partition_full.samples[index].sequence !=
                    partition_chunked.samples[index].sequence ||
                partition_full.samples[index].guest_tick !=
                    partition_chunked.samples[index].guest_tick ||
                partition_full.samples[index].value !=
                    partition_chunked.samples[index].value) {
                return collision_exit_failure(
                    "Fire partition arrays differ by chunk size");
            }
        }
        puts("consumer_collision_fire_partition: PASS samples=1315");
        if (!collision_run_fire_control(firmware, cartridge, glyphs)) return 1;
    }
    if (control == COLLISION_CONTROL_DISABLED_SNAPSHOT) {
        if (control_reached == 0) return collision_exit_failure("disabled snapshot control was not classified");
        fputs("consumer_collision_control_rejected: disabled-snapshot; cause=collision-snapshot\n",
              stderr);
        return 1;
    }
    if (control == COLLISION_CONTROL_WRONG_SELECTOR) {
        if (control_reached == 0) return collision_exit_failure("wrong-selector control was not classified");
        fputs("consumer_collision_control_rejected: wrong-selector; cause=selector-rejected\n",
              stderr);
        return 1;
    }
    puts("consumer_collision_route: PASS");
    return 0;
}

static int stock_surface_probe(void)
{
    oddytwo_status (*replace_probe)(oddytwo_machine *,
                                    const oddytwo_stock_media *) =
        oddytwo_machine_replace_routes_stock;
    oddytwo_machine *machine = NULL;
    (void)replace_probe;
    if (ODDYTWO_PROFILE_STOCK_NTSC_8244 != 3 ||
        ODDYTWO_ROUTE_STOCK_NTSC_BIOS != 8 ||
        ODDYTWO_ROUTE_STOCK_CARTRIDGE != 9 ||
        ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE != 10 ||
        ODDYTWO_STATUS_DIGEST_MISMATCH == ODDYTWO_STATUS_INVALID_MEDIA) {
        return 1;
    }
    if (oddytwo_machine_create_stock(NULL, &machine) !=
            ODDYTWO_STATUS_INVALID_ARGUMENT ||
        machine != NULL) {
        return 1;
    }
    return 0;
}

static int save_run_equal(const oddytwo_run_result *a, const oddytwo_run_result *b)
{
    return a->status == b->status && a->stop_reason == b->stop_reason &&
        a->guest_ticks == b->guest_ticks && a->work_units == b->work_units &&
        a->instructions == b->instructions && a->applied_input_events == b->applied_input_events &&
        a->trap_pc == b->trap_pc && a->trap_opcode == b->trap_opcode;
}

static int save_drain_equal(oddytwo_machine *a, oddytwo_machine *b, size_t *frames, size_t *samples)
{
    uint8_t pa[ODDYTWO_VIDEO_FRAME_BYTES], pb[ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_video_frame_info ia, ib;
    size_t na = sizeof(pa), nb = sizeof(pb);
    oddytwo_status sa = oddytwo_machine_copy_video(a, pa, &na, &ia);
    oddytwo_status sb = oddytwo_machine_copy_video(b, pb, &nb, &ib);
    if (sa != sb || na != nb) return 0;
    if (sa == ODDYTWO_STATUS_OK) {
        if (ia.sequence != ib.sequence || ia.completion_guest_tick != ib.completion_guest_tick ||
            memcmp(pa, pb, na) != 0) return 0;
        ++*frames;
    } else if (sa != ODDYTWO_STATUS_NO_DATA) return 0;
    oddytwo_audio_sample aa[256], ab[256];
    do {
        sa = oddytwo_machine_read_audio(a, aa, 256u, &na);
        sb = oddytwo_machine_read_audio(b, ab, 256u, &nb);
        if (sa != sb || na != nb || (sa != ODDYTWO_STATUS_OK && sa != ODDYTWO_STATUS_NO_DATA)) return 0;
        for (size_t i = 0; i < na; ++i) {
            if (aa[i].sequence != ab[i].sequence || aa[i].guest_tick != ab[i].guest_tick ||
                aa[i].value != ab[i].value) return 0;
        }
        *samples += na;
    } while (na != 0u);
    return 1;
}

static int run_installed_save(const char *directory)
{
    uint8_t bios[ODDYTWO_SHIM_BYTES], chars[ODDYTWO_CHARACTER_BYTES];
    uint8_t cart[ODDYTWO_CARTRIDGE_BYTES], trap[ODDYTWO_CARTRIDGE_BYTES];
    const uint8_t bd[32] = DIGEST_O2ROM, cd[32] = DIGEST_CHARSET_I8244;
    const uint8_t gd[32] = DIGEST_STOCK_CARTRIDGE, td[32] = DIGEST_TRAP_CARTRIDGE;
    const char *names[] = {"o2rom.bin", "charset_i8244.bin", "stock-cartridge.bin", "trap-cartridge.bin"};
    uint8_t *buffers[] = {bios, chars, cart, trap};
    const size_t sizes[] = {sizeof(bios), sizeof(chars), sizeof(cart), sizeof(trap)};
    char path[4096];
    oddytwo_machine *source = NULL, *peer = NULL, *restored = NULL, *other = NULL;
    uint8_t *wire = malloc(ODDYTWO_SAVE_MAX_BYTES), *mismatch = malloc(ODDYTWO_SAVE_MAX_BYTES);
    size_t size = ODDYTWO_SAVE_MAX_BYTES, mismatch_size = ODDYTWO_SAVE_MAX_BYTES;
    size_t frames = 0u, samples = 0u;
    uint32_t applied = 0u;
    int ok = 0;
    oddytwo_stock_media media = {0};
    oddytwo_input_event events[2] = {{0}};
    oddytwo_run_result ra, rb;
    if (!wire || !mismatch) goto done;
    for (size_t i = 0; i < 4u; ++i) {
        int n = snprintf(path, sizeof(path), "%s/%s", directory, names[i]);
        if (n < 0 || (size_t)n >= sizeof(path) || !read_exact_file(path, buffers[i], sizes[i])) goto done;
    }
    media.config.profile_id = ODDYTWO_PROFILE_STOCK_NTSC_8244;
    media.config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    media.config.shim_route_id = ODDYTWO_ROUTE_STOCK_NTSC_BIOS;
    media.config.cartridge_route_id = ODDYTWO_ROUTE_STOCK_CARTRIDGE;
    media.config.shim.data = bios; media.config.shim.size = sizeof(bios);
    media.config.cartridge.data = cart; media.config.cartridge.size = sizeof(cart);
    media.characters.route_id = ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE;
    media.characters.table.data = chars; media.characters.table.size = sizeof(chars);
    memcpy(media.bios_digest.bytes, bd, 32u); memcpy(media.character_digest.bytes, cd, 32u);
    memcpy(media.cartridge_digest.bytes, gd, 32u);
    if (oddytwo_machine_create_stock(&media, &source) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_create_stock(&media, &peer) != ODDYTWO_STATUS_OK) goto done;
    events[0].guest_tick = 13000u; events[0].state.joystick_ports[0] = ODDYTWO_JOYSTICK_FIRE;
    events[1].guest_tick = 16000u; events[1].state.keyboard_rows[1] = 1u;
    events[1].state.joystick_ports[0] = ODDYTWO_JOYSTICK_FIRE;
    if (oddytwo_machine_enqueue_input(source, events, 2u) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_enqueue_input(peer, events, 2u) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_run_until(source, 12000u, 12000u, &ra) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_run_until(peer, 12000u, 12000u, &rb) != ODDYTWO_STATUS_OK ||
        !save_run_equal(&ra, &rb) || ra.stop_reason != ODDYTWO_STOP_OUTPUT_PRESSURE ||
        oddytwo_machine_export_save(source, wire, &size) != ODDYTWO_STATUS_OK) goto done;
    {
        size_t video_size = 0u, audio_count = 0u;
        oddytwo_video_frame_info pending;
        if (oddytwo_machine_copy_video(peer, NULL, &video_size, &pending) != ODDYTWO_STATUS_OK ||
            video_size != ODDYTWO_VIDEO_FRAME_BYTES || pending.sequence != 1u ||
            pending.completion_guest_tick != 5984u ||
            oddytwo_machine_read_audio(peer, NULL, 0u, &audio_count) != ODDYTWO_STATUS_OK ||
            audio_count != 131u) {
            fputs("save replay: checkpoint lacks the expected pending frame or 131 audio samples\n", stderr);
            goto done;
        }
    }
    oddytwo_machine_destroy(source); source = NULL;
    media.config.cartridge.data = trap; memcpy(media.cartridge_digest.bytes, td, 32u);
    if (oddytwo_machine_create_stock(&media, &other) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_export_save(other, mismatch, &mismatch_size) != ODDYTWO_STATUS_OK) goto done;
    media.config.cartridge.data = cart; memcpy(media.cartridge_digest.bytes, gd, 32u);
    if (oddytwo_machine_create_stock(&media, &restored) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_restore_save(restored, wire, size) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_restore_save(restored, wire, size - 1u) != ODDYTWO_STATUS_INVALID_SAVE ||
        oddytwo_machine_restore_save(restored, mismatch, mismatch_size) != ODDYTWO_STATUS_DIGEST_MISMATCH) goto done;
    wire[size - 1u] ^= 1u;
    if (oddytwo_machine_restore_save(restored, wire, size) != ODDYTWO_STATUS_INVALID_SAVE) goto done;
    wire[size - 1u] ^= 1u;
    for (uint64_t target = 12000u; target <= 30000u; target += 1000u) {
        for (unsigned attempts = 0; attempts < 4u; ++attempts) {
            if (!save_drain_equal(peer, restored, &frames, &samples) ||
                oddytwo_machine_run_until(peer, target, 1000u, &ra) != ODDYTWO_STATUS_OK ||
                oddytwo_machine_run_until(restored, target, 1000u, &rb) != ODDYTWO_STATUS_OK ||
                !save_run_equal(&ra, &rb)) goto done;
            applied += ra.applied_input_events;
            if (ra.stop_reason == ODDYTWO_STOP_TARGET_REACHED) break;
            if (ra.stop_reason != ODDYTWO_STOP_OUTPUT_PRESSURE && ra.stop_reason != ODDYTWO_STOP_WORK_LIMIT) goto done;
            if (attempts == 3u) goto done;
        }
    }
    if (!save_drain_equal(peer, restored, &frames, &samples) || frames != 5u || samples != 329u || applied != 2u) {
        fprintf(stderr, "save replay: output/event counts differ: frames=%zu samples=%zu events=%u\n", frames, samples, applied);
        goto done;
    }
    {
        uint8_t a[ODDYTWO_RAM_BYTES] = {0}, b[ODDYTWO_RAM_BYTES] = {0};
        size_t as = sizeof(a), bs = sizeof(b);
        if (oddytwo_machine_read_ram(peer, a, &as) != ODDYTWO_STATUS_OK ||
            oddytwo_machine_read_ram(restored, b, &bs) != ODDYTWO_STATUS_OK ||
            as != sizeof(a) || bs != sizeof(b) || memcmp(a, b, sizeof(a)) != 0 ||
            a[0x20u] != 0xe9u || a[0x21u] != 0xefu || a[0x22u] != 0xffu) {
            fprintf(stderr, "save replay: guest input observations differ: %02x %02x %02x\n",
                    (unsigned)a[0x20u], (unsigned)a[0x21u], (unsigned)a[0x22u]);
            goto done;
        }
    }
    puts("consumer_save_replay: PASS"); ok = 1;
done:
    oddytwo_machine_destroy(source); oddytwo_machine_destroy(peer);
    oddytwo_machine_destroy(restored); oddytwo_machine_destroy(other);
    free(wire); free(mismatch);
    return ok ? 0 : fail("installed save replay differed or setup failed");
}

int main(int argc, char **argv)
{
    if (stock_surface_probe() != 0) {
        fputs("stock surface probe failed\n", stderr);
        return 1;
    }
    if (argc == 3 && strcmp(argv[1], "--save") == 0) return run_installed_save(argv[2]);
    if (argc >= 2 && strcmp(argv[1], "--joystick") == 0) {
        return run_installed_joystick(argc, argv);
    }
    if (argc >= 2 && strcmp(argv[1], "--hello") == 0) {
        return run_installed_hello(argc, argv);
    }
    if (argc >= 2 && strcmp(argv[1], "--character") == 0) {
        return run_installed_character(argc, argv);
    }
    if (argc >= 2 && strcmp(argv[1], "--collision") == 0) {
        return run_installed_collision(argc, argv);
    }
    if (argc != 3 && argc != 4) {
        return fail("expected installed shim and cartridge paths with an optional benchmark mode");
    }

    benchmark_mode selected_benchmark = BENCHMARK_NONE;
    benchmark_control selected_control = BENCHMARK_CONTROL_NONE;
    if (argc == 4) {
        if (strcmp(argv[3], "--benchmark=timed") == 0) {
            selected_benchmark = BENCHMARK_TIMED;
        } else if (strcmp(argv[3], "--benchmark=semantic") == 0) {
            selected_benchmark = BENCHMARK_SEMANTIC;
        } else if (strcmp(argv[3], "--benchmark-control=noop") == 0) {
            selected_control = BENCHMARK_CONTROL_NOOP;
        } else if (strcmp(argv[3], "--benchmark-control=clock-failed") == 0) {
            selected_control = BENCHMARK_CONTROL_CLOCK_FAILED;
        } else if (strcmp(argv[3], "--benchmark-control=clock-unchanged") == 0) {
            selected_control = BENCHMARK_CONTROL_CLOCK_UNCHANGED;
        } else if (strcmp(argv[3], "--benchmark-control=clock-backward") == 0) {
            selected_control = BENCHMARK_CONTROL_CLOCK_BACKWARD;
        } else if (strcmp(argv[3], "--benchmark-control=clock-overflow") == 0) {
            selected_control = BENCHMARK_CONTROL_CLOCK_OVERFLOW;
        } else if (strcmp(argv[3], "--benchmark-control=drain-omitted") == 0) {
            selected_control = BENCHMARK_CONTROL_DRAIN_OMITTED;
        } else {
            return fail("unknown benchmark mode or control");
        }
    }

    uint8_t shim[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    if (!read_exact_file(argv[1], shim, sizeof(shim))) {
        return fail("shim input is missing, truncated, or oversized");
    }
    if (!read_exact_file(argv[2], cartridge, sizeof(cartridge))) {
        return fail("cartridge input is missing, truncated, or oversized");
    }
    if (selected_control != BENCHMARK_CONTROL_NONE) {
        return run_installed_benchmark(shim, cartridge, BENCHMARK_NONE,
                                       selected_control);
    }
    uint8_t benchmark_shim[ODDYTWO_SHIM_BYTES];
    uint8_t benchmark_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memcpy(benchmark_shim, shim, sizeof(benchmark_shim));
    memcpy(benchmark_cartridge, cartridge, sizeof(benchmark_cartridge));

    oddytwo_machine_config config;
    oddytwo_machine *first = NULL;
    oddytwo_machine *second = NULL;
    oddytwo_machine *third = NULL;
    oddytwo_machine *fourth = NULL;
    oddytwo_run_result run;
    oddytwo_identity identity;
    size_t identity_capacity = sizeof(identity);
    uint8_t ram[ODDYTWO_RAM_BYTES];
    size_t capacity;
    static av_capture full_capture;
    static av_capture partition_capture;
    static av_capture missing_capture;
    static av_capture wrong_port_capture;
    int failed = 0;
    make_config(&config, shim, cartridge, "installed consumer shim", "installed consumer cart");
    if (oddytwo_machine_create(&config, &first) != ODDYTWO_STATUS_OK || first == NULL) {
        failed = fail("first independent machine creation failed");
        goto cleanup;
    }
    if (oddytwo_machine_create(&config, &second) != ODDYTWO_STATUS_OK || second == NULL) {
        failed = fail("second independent machine creation failed");
        goto cleanup;
    }
    if (oddytwo_machine_create(&config, &third) != ODDYTWO_STATUS_OK || third == NULL ||
        oddytwo_machine_create(&config, &fourth) != ODDYTWO_STATUS_OK || fourth == NULL) {
        failed = fail("wrong-port or partitioned installed machine creation failed");
        goto cleanup;
    }
    if (check_refusal_continuation(shim, cartridge) != 0) {
        failed = 1;
        goto cleanup;
    }

    /* A successful create owns the spans; later caller mutation cannot affect execution. */
    shim[0] = 0x00u;
    cartridge[3] = 0x6Bu;
    if (oddytwo_machine_copy_identity(first, &identity, &identity_capacity) != ODDYTWO_STATUS_OK ||
        identity_capacity != sizeof(identity) ||
        identity.profile_id != ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244 ||
        identity.board_id != ODDYTWO_BOARD_UNBANKED_2K ||
        identity.shim_route_id != ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM ||
        identity.cartridge_route_id != ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE ||
        identity.shim_label_size != sizeof("installed consumer shim") - 1u ||
        memcmp(identity.shim_label, "installed consumer shim",
               sizeof("installed consumer shim") - 1u) != 0 ||
        identity.cartridge_label_size != sizeof("installed consumer cart") - 1u ||
        memcmp(identity.cartridge_label, "installed consumer cart",
               sizeof("installed consumer cart") - 1u) != 0) {
        failed = fail("installed target did not expose the copied public identity");
        goto cleanup;
    }
    capacity = sizeof(ram);
    if (oddytwo_machine_read_ram(second, ram, &capacity) != ODDYTWO_STATUS_OK ||
        capacity != sizeof(ram) || ram[0x20u] != 0u) {
        failed = fail("second machine changed before it was executed");
        goto cleanup;
    }
    oddytwo_input_event input_events[2];
    memset(input_events, 0, sizeof(input_events));
    input_events[0].guest_tick = 17u;
    input_events[0].state.keyboard_rows[0] = 0x01u;
    input_events[0].state.joystick_ports[0] =
        ODDYTWO_JOYSTICK_UP | ODDYTWO_JOYSTICK_DOWN | ODDYTWO_JOYSTICK_FIRE;
    input_events[0].state.joystick_ports[1] =
        ODDYTWO_JOYSTICK_RIGHT | ODDYTWO_JOYSTICK_FIRE;
    input_events[1].guest_tick = 32u;
    oddytwo_input_event partition_events[2];
    memcpy(partition_events, input_events, sizeof(input_events));
    oddytwo_input_event wrong_port_events[2];
    memcpy(wrong_port_events, input_events, sizeof(input_events));
    wrong_port_events[0].state.joystick_ports[0] = input_events[0].state.joystick_ports[1];
    wrong_port_events[0].state.joystick_ports[1] = input_events[0].state.joystick_ports[0];
    if (oddytwo_machine_enqueue_input(first, input_events, 2u) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_enqueue_input(fourth, partition_events, 2u) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_enqueue_input(third, wrong_port_events, 2u) != ODDYTWO_STATUS_OK) {
        failed = fail("correct and wrong-port complete snapshots were not admitted");
        goto cleanup;
    }
    memset(input_events, 0xA5, sizeof(input_events));
    memset(partition_events, 0xA5, sizeof(partition_events));
    memset(wrong_port_events, 0xA5, sizeof(wrong_port_events));

    if (oddytwo_machine_run_until(first, 7u, 128u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 7u || run.work_units != 7u || run.instructions != 4u ||
        run.applied_input_events != 0u ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED) {
        failed = fail("first machine did not reach the literal tick-7 boundary");
        goto cleanup;
    }
    capacity = sizeof(ram);
    if (oddytwo_machine_read_ram(first, ram, &capacity) != ODDYTWO_STATUS_OK ||
        capacity != sizeof(ram) || ram[0x20u] != 0x5Au) {
        failed = fail("installed route did not write literal RAM[20h]=5Ah at tick 7");
        goto cleanup;
    }
    if (oddytwo_machine_run_until(second, 7u, 128u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 7u || run.work_units != 7u || run.instructions != 4u ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED) {
        failed = fail("second machine did not independently reach tick 7");
        goto cleanup;
    }
    if (oddytwo_machine_run_until(third, 7u, 128u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 7u || run.work_units != 7u || run.instructions != 4u ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED ||
        oddytwo_machine_run_until(fourth, 7u, 128u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 7u || run.work_units != 7u || run.instructions != 4u ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED) {
        failed = fail("wrong-port and partitioned machines did not independently reach tick 7");
        goto cleanup;
    }
    if (oddytwo_machine_run_until(second, 88u, 128u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 81u || run.work_units != 81u || run.instructions != 43u ||
        run.applied_input_events != 0u ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED) {
        failed = fail("unscheduled second guest did not reach tick 88");
        goto cleanup;
    }
    capacity = sizeof(ram);
    if (oddytwo_machine_read_ram(second, ram, &capacity) != ODDYTWO_STATUS_OK ||
        capacity != sizeof(ram) || ram[0x20u] != 0x5Au ||
        ram[0x23u] != 0xF8u || ram[0x24u] != 0xFFu || ram[0x25u] != 0xFFu ||
        ram[0x26u] != 0x5Au || ram[0x27u] != 0x5Au) {
        failed = fail("unscheduled machine must observe F8h/FFh/FFh and retain copy/source markers");
        goto cleanup;
    }
    if (oddytwo_machine_run_until(first, 88u, 128u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 81u || run.work_units != 81u || run.instructions != 43u ||
        run.applied_input_events != 2u ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED) {
        failed = fail("scheduled input/copy guest did not reach its literal tick-88 boundary");
        goto cleanup;
    }
    if (oddytwo_machine_run_until(third, 88u, 128u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 81u || run.work_units != 81u || run.instructions != 43u ||
        run.applied_input_events != 2u ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED ||
        oddytwo_machine_run_until(fourth, 88u, 128u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 81u || run.work_units != 81u || run.instructions != 43u ||
        run.applied_input_events != 2u ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED) {
        failed = fail("wrong-port and partitioned guest routes did not reach tick 88");
        goto cleanup;
    }
    capacity = sizeof(ram);
    if (oddytwo_machine_read_ram(first, ram, &capacity) != ODDYTWO_STATUS_OK ||
        capacity != sizeof(ram) || ram[0x20u] != 0x5Au ||
        ram[0x23u] != 0xE8u || ram[0x24u] != 0xEAu || ram[0x25u] != 0xEDu ||
        ram[0x26u] != 0x5Au || ram[0x27u] != 0x5Au) {
        failed = fail("installed input schedule must reach literal E8h/EAh/EDh and 5Ah markers");
        goto cleanup;
    }
    if (oddytwo_machine_read_ram(third, ram, &capacity) != ODDYTWO_STATUS_OK ||
        capacity != sizeof(ram) || ram[0x23u] != 0xE8u ||
        ram[0x24u] != 0xEDu || ram[0x25u] != 0xEAu) {
        failed = fail("wrong-port input must alter only the literal electrical readings");
        goto cleanup;
    }
    oddytwo_status bounded_status = oddytwo_machine_run_until(first, 200u, 32u, &run);
    if (bounded_status != ODDYTWO_STATUS_OK ||
        run.stop_reason != ODDYTWO_STOP_WORK_LIMIT || run.guest_ticks != 32u ||
        run.work_units != 32u) {
        failed = fail("installed route did not stop at the explicit 32-cycle work cap");
        goto cleanup;
    }
    bounded_status = oddytwo_machine_run_until(fourth, 200u, 32u, &run);
    if (bounded_status != ODDYTWO_STATUS_OK ||
        run.stop_reason != ODDYTWO_STOP_WORK_LIMIT || run.guest_ticks != 32u ||
        run.work_units != 32u) {
        failed = fail("partitioned route did not stop at the explicit 32-cycle work cap");
        goto cleanup;
    }

    if (!run_av_capture(first, 120u, 23933u, 0, &full_capture) ||
        !run_av_capture(fourth, 120u, 23933u, 1, &partition_capture) ||
        full_capture.guest_ticks != 23813u || full_capture.work_units != 23813u ||
        full_capture.applied_events != 0u ||
        partition_capture.guest_ticks != 23813u ||
        partition_capture.work_units != 23813u ||
        partition_capture.applied_events != 0u ||
        full_capture.instructions != partition_capture.instructions ||
        full_capture.frame_count != FIXTURE_FRAME_COUNT ||
        full_capture.sample_count != FIXTURE_SAMPLE_COUNT ||
        memcmp(full_capture.frames, partition_capture.frames,
               sizeof(full_capture.frames)) != 0 ||
        memcmp(full_capture.frame_info, partition_capture.frame_info,
               sizeof(full_capture.frame_info)) != 0 ||
        !check_capture_literals(&full_capture, 23933u, 0x0Du, 0x0Cu, 0xEAu)) {
        failed = fail("full and partitioned installed A/V routes disagree with literal output");
        goto cleanup;
    }
    for (size_t index = 0u; index < FIXTURE_SAMPLE_COUNT; ++index) {
        if (full_capture.samples[index].sequence != partition_capture.samples[index].sequence ||
            full_capture.samples[index].guest_tick != partition_capture.samples[index].guest_tick ||
            full_capture.samples[index].value != partition_capture.samples[index].value) {
            failed = fail("full and partitioned audio samples differ");
            goto cleanup;
        }
    }
    if (!run_av_capture(second, 88u, 5984u, 0, &missing_capture) ||
        !check_capture_literals(&missing_capture, 5984u, 0x0Fu, 0x0Eu, 0xFFu) ||
        !run_av_capture(third, 88u, 5984u, 0, &wrong_port_capture) ||
        !check_capture_literals(&wrong_port_capture, 5984u, 0x0Du, 0x0Bu, 0xEDu)) {
        failed = fail("missing or wrong-port installed input did not change literal A/V output");
        goto cleanup;
    }
    if (oddytwo_machine_read_ram(first, ram, &capacity) != ODDYTWO_STATUS_OK ||
        capacity != sizeof(ram) || ram[0x30u] != 10u ||
        ram[0x33u] != 0x5Au || ram[0x34u] != 0x5Au) {
        failed = fail("guest did not poll repeated sound IRQ, VBlank, and collision progress");
        goto cleanup;
    }
    puts("consumer_positive_route: PASS");
    if (oddytwo_machine_reset(first) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_run_until(first, 23934u, 128u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 1u) {
        failed = fail("warm reset did not preserve the absolute guest-time timeline");
        goto cleanup;
    }
    if (selected_benchmark != BENCHMARK_NONE &&
        run_installed_benchmark(benchmark_shim, benchmark_cartridge,
                                selected_benchmark, BENCHMARK_CONTROL_NONE) != 0) {
        failed = 1;
        goto cleanup;
    }

cleanup:
    oddytwo_machine_destroy(fourth);
    oddytwo_machine_destroy(third);
    oddytwo_machine_destroy(second);
    oddytwo_machine_destroy(first);
    if (failed != 0) return failed;
    puts("installed OddyTwo consumer passed copied input snapshots, literal keyboard/joystick/copy RAM, bounded loop, and reset checks");
    return 0;
}
