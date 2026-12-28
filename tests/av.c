#include "oddytwo/machine.h"
#include "sha256.h"
#include "vdc8244.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t shim_image[ODDYTWO_SHIM_BYTES] = {0x84u, 0x00u};
static const uint8_t boot_cartridge[ODDYTWO_CARTRIDGE_BYTES] = {
    0xB8u, 0x20u, 0x23u, 0x5Au, 0xA0u, 0x84u, 0x07u
};

typedef struct av_guest_program {
    uint8_t bytes[512];
    size_t count;
    uint64_t cycles;
    int overflow;
} av_guest_program;

static void emit_one(av_guest_program *program, uint8_t opcode, uint8_t cycles)
{
    if (program->count == sizeof(program->bytes)) {
        program->overflow = 1;
        return;
    }
    program->bytes[program->count++] = opcode;
    program->cycles += cycles;
}

static void emit_immediate(av_guest_program *program, uint8_t opcode,
                           uint8_t immediate, uint8_t cycles)
{
    if (program->count + 2u > sizeof(program->bytes)) {
        program->overflow = 1;
        return;
    }
    program->bytes[program->count++] = opcode;
    program->bytes[program->count++] = immediate;
    program->cycles += cycles;
}

static void set_p1(av_guest_program *program, uint8_t value)
{
    emit_immediate(program, 0x23u, value, 2u);
    emit_one(program, 0x39u, 2u);
}

static void write_vdc(av_guest_program *program, uint8_t address, uint8_t value)
{
    emit_immediate(program, 0x23u, value, 2u);
    emit_immediate(program, 0xB8u, address, 2u);
    emit_one(program, 0x90u, 2u);
}

static int expect(const char *case_name, int condition, const char *message)
{
    if (condition) return 1;
    fprintf(stderr, "%s: %s\n", case_name, message);
    return 0;
}

static int expect_pixel(const char *case_name, const uint8_t *pixels,
                        size_t x, size_t y, uint8_t expected)
{
    size_t index = y * ODDYTWO_VIDEO_STRIDE_BYTES + x;
    if (pixels[index] == expected) return 1;
    fprintf(stderr, "%s: literal_pixel_mismatch x=%zu y=%zu expected=%02Xh actual=%02Xh\n",
            case_name, x, y, (unsigned)expected, (unsigned)pixels[index]);
    return 0;
}

static int case_guest_av_tracer(const char *control)
{
    const char *case_name = "guest_av_tracer";
    static const uint8_t shape[8] = {
        0x81u, 0x42u, 0x24u, 0x18u, 0x24u, 0x42u, 0x81u, 0xFFu
    };
    av_guest_program program;
    memset(&program, 0, sizeof(program));
    set_p1(&program, 0xB7u);

    /* Asymmetric circular pattern; A9 is observed LSB first. */
    write_vdc(&program, 0xA7u, 0x01u);
    write_vdc(&program, 0xA8u, 0x02u);
    write_vdc(&program, 0xA9u, 0x03u);
    write_vdc(&program, 0xAAu, 0xAFu);

    write_vdc(&program, 0xA0u, 0x20u);
    write_vdc(&program, 0xA3u, 0x00u);
    write_vdc(&program, 0x00u, 12u);
    write_vdc(&program, 0x01u, 0u);
    write_vdc(&program, 0x02u, 0x08u);
    for (size_t row = 0u; row < sizeof(shape); ++row) {
        write_vdc(&program, (uint8_t)(0x80u + row), shape[row]);
    }

    /* The guest leaves an independent readiness marker in its CPU RAM. */
    emit_immediate(&program, 0x23u, 0x5Au, 2u);
    emit_immediate(&program, 0xB8u, 0x20u, 2u);
    emit_one(&program, 0xA0u, 1u);
    if (program.overflow != 0 || program.count + 2u > sizeof(program.bytes)) {
        fprintf(stderr, "%s: guest_program_overflow\n", case_name);
        return 1;
    }
    size_t loop_offset = 7u + program.count;
    program.bytes[program.count++] = 0x04u;
    program.bytes[program.count++] = (uint8_t)loop_offset;
    program.cycles += 2u;

    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memcpy(cartridge, boot_cartridge, sizeof(cartridge));
    memcpy(&cartridge[7u], program.bytes, program.count);
    oddytwo_machine_config config;
    memset(&config, 0, sizeof(config));
    config.profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244;
    config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM;
    config.cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    config.shim.data = shim_image;
    config.shim.size = sizeof(shim_image);
    config.cartridge.data = cartridge;
    config.cartridge.size = sizeof(cartridge);
    static const uint8_t shim_label[] = "synthetic reset shim";
    static const uint8_t cartridge_label[] = "literal A/V guest";
    config.shim_label = shim_label;
    config.shim_label_size = sizeof(shim_label) - 1u;
    config.cartridge_label = cartridge_label;
    config.cartridge_label_size = sizeof(cartridge_label) - 1u;

    oddytwo_machine *machine = NULL;
    oddytwo_status status = oddytwo_machine_create(&config, &machine);
    if (!expect(case_name, status == ODDYTWO_STATUS_OK && machine != NULL,
                "valid original guest route must create")) {
        oddytwo_machine_destroy(machine);
        return 1;
    }

    oddytwo_av_info info;
    memset(&info, 0xA5, sizeof(info));
    if (!expect(case_name,
                oddytwo_machine_get_av_info(machine, &info) == ODDYTWO_STATUS_OK &&
                    info.width == 360u && info.height == 243u &&
                    info.stride_bytes == 360u && info.video_frame_bytes == 87480u &&
                    info.audio_sample_period_ticks == 91u &&
                    info.tick_rate_numerator == 715909u &&
                    info.tick_rate_denominator == 2u,
                "public metadata must name the fixed source-model geometry and cadence")) {
        oddytwo_machine_destroy(machine);
        return 1;
    }

    oddytwo_audio_sample samples[65];
    size_t sample_count = 0u;
    uint64_t last_tick = 0u;
    for (uint64_t target = 91u; target <= 5984u; target += 91u) {
        oddytwo_run_result run;
        if (oddytwo_machine_run_until(machine, target, target - last_tick, &run) !=
                ODDYTWO_STATUS_OK ||
            run.stop_reason != ODDYTWO_STOP_TARGET_REACHED ||
            run.guest_ticks != target - last_tick || run.work_units != target - last_tick) {
            fprintf(stderr, "%s: guest_progress_mismatch target=%llu stop=%u ticks=%llu\n",
                    case_name, (unsigned long long)target, (unsigned)run.stop_reason,
                    (unsigned long long)run.guest_ticks);
            oddytwo_machine_destroy(machine);
            return 1;
        }
        if (control != NULL && strcmp(control, "missing_audio") == 0) {
            size_t available = 0u;
            oddytwo_status queued = oddytwo_machine_read_audio(
                machine, NULL, 0u, &available);
            if (queued != ODDYTWO_STATUS_OK || available != 1u) {
                fprintf(stderr,
                        "%s: control_baseline_audio_unavailable status=%u count=%zu\n",
                        case_name, (unsigned)queued, available);
                oddytwo_machine_destroy(machine);
                return 1;
            }
            fprintf(stderr,
                    "%s: required_audio_missing control=missing_audio\n", case_name);
            oddytwo_machine_destroy(machine);
            return 1;
        }
        size_t copied = 0u;
        oddytwo_status audio_status = oddytwo_machine_read_audio(
            machine, &samples[sample_count], 1u, &copied);
        if (audio_status != ODDYTWO_STATUS_OK || copied != 1u) {
            fprintf(stderr, "%s: missing_audio_sample tick=%llu status=%u count=%zu\n",
                    case_name, (unsigned long long)target, (unsigned)audio_status, copied);
            oddytwo_machine_destroy(machine);
            return 1;
        }
        ++sample_count;
        last_tick = target;
    }

    static const uint64_t expected_ticks[3] = {91u, 182u, 273u};
    static const int16_t expected_values[3] = {32767, 32767, 0};
    int valid = expect(case_name, sample_count == 65u,
                       "all samples through tick 5915 must be drained exactly once");
    for (size_t index = 0u; index < 3u; ++index) {
        int16_t expected_value = expected_values[index];
        if (index == 0u && control != NULL &&
            strcmp(control, "wrong_sample") == 0) expected_value = 0;
        if (samples[index].sequence != index + 1u ||
            samples[index].guest_tick != expected_ticks[index] ||
            samples[index].value != expected_value) {
            if (index == 0u && control != NULL &&
                strcmp(control, "wrong_sample") == 0) {
                if (samples[index].value != expected_values[index]) {
                    fprintf(stderr,
                            "%s: control_baseline_sample_mismatch expected=32767 actual=%d\n",
                            case_name, (int)samples[index].value);
                } else {
                    fprintf(stderr,
                            "%s: literal_audio_mismatch control=wrong_sample expected=0 actual=%d\n",
                            case_name, (int)samples[index].value);
                }
                oddytwo_machine_destroy(machine);
                return 1;
            }
            fprintf(stderr,
                    "%s: literal_audio_mismatch index=%zu sequence=%llu tick=%llu value=%d\n",
                    case_name, index, (unsigned long long)samples[index].sequence,
                    (unsigned long long)samples[index].guest_tick, (int)samples[index].value);
            valid = 0;
        }
    }

    size_t empty_count = 99u;
    if (!expect(case_name,
                oddytwo_machine_read_audio(machine, NULL, 0u, &empty_count) ==
                    ODDYTWO_STATUS_NO_DATA && empty_count == 0u,
                "an empty audio queue must differ from a queued silent sample")) {
        valid = 0;
    }

    if (last_tick < 5984u) {
        oddytwo_run_result run;
        if (oddytwo_machine_run_until(machine, 5984u, 5984u - last_tick, &run) !=
                ODDYTWO_STATUS_OK ||
            run.stop_reason != ODDYTWO_STOP_TARGET_REACHED ||
            run.guest_ticks != 5984u - last_tick) {
            fprintf(stderr, "%s: first_frame_boundary_mismatch stop=%u ticks=%llu\n",
                    case_name, (unsigned)run.stop_reason,
                    (unsigned long long)run.guest_ticks);
            valid = 0;
        }
    }

    uint8_t ram[ODDYTWO_RAM_BYTES];
    size_t ram_capacity = sizeof(ram);
    if (!expect(case_name,
                oddytwo_machine_read_ram(machine, ram, &ram_capacity) ==
                    ODDYTWO_STATUS_OK && ram_capacity == sizeof(ram) && ram[0x20u] == 0x5Au,
                "guest CPU RAM marker must prove guest setup completed")) {
        valid = 0;
    }

    if (control != NULL && strcmp(control, "missing_video") == 0) {
        size_t query_capacity = 0u;
        oddytwo_video_frame_info query_info = {0};
        oddytwo_status queued = oddytwo_machine_copy_video(
            machine, NULL, &query_capacity, &query_info);
        if (queued != ODDYTWO_STATUS_OK) {
            fprintf(stderr, "%s: control_baseline_video_unavailable status=%u\n",
                    case_name, (unsigned)queued);
            oddytwo_machine_destroy(machine);
            return 1;
        }
        if (query_info.sequence != 1u ||
            query_info.completion_guest_tick != 5984u) {
            fprintf(stderr,
                    "%s: control_baseline_video_unavailable status=%u sequence=%llu tick=%llu\n",
                    case_name, (unsigned)queued,
                    (unsigned long long)query_info.sequence,
                    (unsigned long long)query_info.completion_guest_tick);
            oddytwo_machine_destroy(machine);
            return 1;
        }
        fprintf(stderr, "%s: required_video_missing control=missing_video\n", case_name);
        oddytwo_machine_destroy(machine);
        return 1;
    }

    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES] = {0};
    memset(pixels, 0xCC, sizeof(pixels));
    oddytwo_video_frame_info frame = {0};
    size_t pixel_capacity = sizeof(pixels);
    if (!expect(case_name,
                oddytwo_machine_copy_video(machine, pixels, &pixel_capacity, &frame) ==
                    ODDYTWO_STATUS_OK && pixel_capacity == sizeof(pixels) &&
                    frame.sequence == 1u && frame.completion_guest_tick == 5984u,
                "first completed surface must be available at tick 5984")) {
        valid = 0;
    }
    valid &= expect_pixel(case_name, pixels, 0u, 0u, 0x00u);
    if (control != NULL && strcmp(control, "wrong_pixel") == 0) {
        uint8_t actual = pixels[12u * ODDYTWO_VIDEO_STRIDE_BYTES + 10u];
        if (actual != 0x09u) {
            fprintf(stderr,
                    "%s: control_baseline_pixel_mismatch expected=09h actual=%02Xh\n",
                    case_name, (unsigned)actual);
        } else {
            fprintf(stderr,
                    "%s: literal_pixel_mismatch control=wrong_pixel expected=0Ah actual=%02Xh\n",
                    case_name, (unsigned)actual);
        }
        oddytwo_machine_destroy(machine);
        return 1;
    }
    valid &= expect_pixel(case_name, pixels, 10u, 12u, 0x09u);
    valid &= expect_pixel(case_name, pixels, 11u, 12u, 0x09u);
    valid &= expect_pixel(case_name, pixels, 12u, 12u, 0x00u);
    valid &= expect_pixel(case_name, pixels, 24u, 12u, 0x09u);
    valid &= expect_pixel(case_name, pixels, 12u, 14u, 0x09u);
    valid &= expect_pixel(case_name, pixels, 10u, 26u, 0x09u);

    /* Drain later frames while allowing the independently bounded audio FIFO to fill. */
    static const uint64_t later_frame_ticks[3] = {11967u, 17950u, 23933u};
    for (size_t index = 0u; index < 3u; ++index) {
        oddytwo_run_result run;
        uint64_t current_tick = later_frame_ticks[index] -
                                (index == 0u ? 5984u : later_frame_ticks[index - 1u]);
        if (oddytwo_machine_run_until(machine, later_frame_ticks[index], current_tick,
                                      &run) != ODDYTWO_STATUS_OK ||
            run.stop_reason != ODDYTWO_STOP_TARGET_REACHED ||
            run.guest_ticks != current_tick) {
            fprintf(stderr, "%s: bounded_frame_progress_mismatch target=%llu stop=%u\n",
                    case_name, (unsigned long long)later_frame_ticks[index],
                    (unsigned)run.stop_reason);
            valid = 0;
            break;
        }
        pixel_capacity = sizeof(pixels);
        if (oddytwo_machine_copy_video(machine, pixels, &pixel_capacity, &frame) !=
                ODDYTWO_STATUS_OK ||
            frame.sequence != index + 2u ||
            frame.completion_guest_tick != later_frame_ticks[index]) {
            fprintf(stderr, "%s: later_frame_identity_mismatch target=%llu\n",
                    case_name, (unsigned long long)later_frame_ticks[index]);
            valid = 0;
            break;
        }
    }

    oddytwo_run_result pressure_run;
    if (oddytwo_machine_run_until(machine, 29920u, 5987u, &pressure_run) !=
            ODDYTWO_STATUS_OK ||
        pressure_run.stop_reason != ODDYTWO_STOP_OUTPUT_PRESSURE ||
        pressure_run.guest_ticks != 5368u || pressure_run.work_units != 5368u) {
        fprintf(stderr,
                "%s: audio_pressure_boundary_mismatch stop=%u ticks=%llu work=%llu\n",
                case_name, (unsigned)pressure_run.stop_reason,
                (unsigned long long)pressure_run.guest_ticks,
                (unsigned long long)pressure_run.work_units);
        valid = 0;
    }
    oddytwo_audio_sample pressure_audio[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    size_t pressure_count = 0u;
    if (oddytwo_machine_read_audio(machine, pressure_audio,
                                   ODDYTWO_AUDIO_QUEUE_CAPACITY, &pressure_count) !=
            ODDYTWO_STATUS_OK ||
        pressure_count != ODDYTWO_AUDIO_QUEUE_CAPACITY ||
        pressure_audio[0].sequence != 66u || pressure_audio[0].guest_tick != 6006u ||
        pressure_audio[ODDYTWO_AUDIO_QUEUE_CAPACITY - 1u].sequence != 321u ||
        pressure_audio[ODDYTWO_AUDIO_QUEUE_CAPACITY - 1u].guest_tick != 29211u) {
        fprintf(stderr, "%s: full_audio_fifo_not_lossless count=%zu\n",
                case_name, pressure_count);
        valid = 0;
    }

    oddytwo_machine_destroy(machine);
    return valid ? 0 : 1;
}

static void emit_delay(av_guest_program *program, uint32_t cycles)
{
    uint32_t best_cycles = 0u;
    uint16_t best_outer = 0u;
    uint16_t best_inner = 0u;
    for (uint16_t outer = 1u; outer <= 255u; ++outer) {
        for (uint16_t inner = 1u; inner <= 255u; ++inner) {
            uint32_t candidate = 2u + (uint32_t)outer * (4u + 3u * inner);
            if (candidate <= cycles && candidate > best_cycles) {
                best_cycles = candidate;
                best_outer = outer;
                best_inner = inner;
            }
        }
    }
    if (best_cycles != 0u) {
        uint8_t outer_target = (uint8_t)(7u + program->count + 2u);
        uint8_t inner_target = (uint8_t)(7u + program->count + 4u);
        emit_immediate(program, 0xBEu, (uint8_t)best_outer, 2u);
        emit_immediate(program, 0xBFu, (uint8_t)best_inner, 2u);
        emit_one(program, 0x00u, 1u);
        emit_immediate(program, 0xEFu, inner_target, 2u);
        emit_immediate(program, 0xEEu, outer_target, 2u);
        cycles -= best_cycles;
    }
    while (cycles-- != 0u) emit_one(program, 0x00u, 1u);
}

static int create_guest_machine_with_shim(av_guest_program *program,
                                          const uint8_t *shim,
                                          oddytwo_machine **out_machine)
{
    if (program->overflow != 0 || program->count + 2u > sizeof(program->bytes)) {
        return 0;
    }
    size_t loop_address = 7u + program->count;
    program->bytes[program->count++] = 0x84u;
    program->bytes[program->count++] = (uint8_t)loop_address;
    program->cycles += 2u;

    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memcpy(cartridge, boot_cartridge, sizeof(cartridge));
    memcpy(&cartridge[7u], program->bytes, program->count);
    oddytwo_machine_config config;
    memset(&config, 0, sizeof(config));
    config.profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244;
    config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM;
    config.cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    config.shim.data = shim != NULL ? shim : shim_image;
    config.shim.size = sizeof(shim_image);
    config.cartridge.data = cartridge;
    config.cartridge.size = sizeof(cartridge);
    static const uint8_t shim_label[] = "synthetic reset shim";
    static const uint8_t cartridge_label[] = "literal raster guest";
    config.shim_label = shim_label;
    config.shim_label_size = sizeof(shim_label) - 1u;
    config.cartridge_label = cartridge_label;
    config.cartridge_label_size = sizeof(cartridge_label) - 1u;
    return oddytwo_machine_create(&config, out_machine) == ODDYTWO_STATUS_OK &&
           *out_machine != NULL;
}

static int create_character_guest_machine(av_guest_program *program,
                                          const uint8_t *character_table,
                                          int collision_route,
                                          oddytwo_machine **out_machine)
{
    if (program->overflow != 0 || program->count + 2u > sizeof(program->bytes) ||
        character_table == NULL || out_machine == NULL) return 0;
    size_t loop_address = 7u + program->count;
    if (loop_address > UINT8_MAX) return 0;
    program->bytes[program->count++] = 0x84u;
    program->bytes[program->count++] = (uint8_t)loop_address;
    program->cycles += 2u;

    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memcpy(cartridge, boot_cartridge, sizeof(cartridge));
    memcpy(&cartridge[7u], program->bytes, program->count);
    oddytwo_machine_config config;
    memset(&config, 0, sizeof(config));
    config.profile_id = collision_route ? ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ
                                        : ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244;
    config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    config.shim_route_id = collision_route ? ODDYTWO_ROUTE_ORIGINAL_COLLISION_FIRMWARE
                                           : ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM;
    config.cartridge_route_id = collision_route ? ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE
                                                : ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    config.shim.data = shim_image;
    config.shim.size = sizeof(shim_image);
    config.cartridge.data = cartridge;
    config.cartridge.size = sizeof(cartridge);
    static const uint8_t shim_label[] = "literal collision shim";
    static const uint8_t cartridge_label[] = "literal character collision";
    config.shim_label = shim_label;
    config.shim_label_size = sizeof(shim_label) - 1u;
    config.cartridge_label = cartridge_label;
    config.cartridge_label_size = sizeof(cartridge_label) - 1u;

    oddytwo_character_descriptor characters;
    memset(&characters, 0, sizeof(characters));
    characters.route_id = ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE;
    characters.table.data = character_table;
    characters.table.size = ODDYTWO_CHARACTER_BYTES;
    return oddytwo_machine_create_with_characters(&config, &characters,
                                                   out_machine) == ODDYTWO_STATUS_OK &&
           *out_machine != NULL;
}

static int create_guest_machine(av_guest_program *program,
                                oddytwo_machine **out_machine)
{
    return create_guest_machine_with_shim(program, NULL, out_machine);
}

static int run_guest_frame(const char *case_name, av_guest_program *program,
                           uint8_t *pixels, uint8_t *ram)
{
    oddytwo_machine *machine = NULL;
    if (!create_guest_machine(program, &machine)) {
        fprintf(stderr, "%s: guest_machine_create_failed\n", case_name);
        return 0;
    }
    oddytwo_run_result run;
    int valid = oddytwo_machine_run_until(machine, 5984u, 5984u, &run) ==
                    ODDYTWO_STATUS_OK &&
                run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                run.guest_ticks == 5984u && run.work_units == 5984u;
    if (!valid) {
        fprintf(stderr, "%s: guest_progress_mismatch tick=%llu stop=%u\n",
                case_name, (unsigned long long)run.guest_ticks,
                (unsigned)run.stop_reason);
    }
    size_t ram_capacity = ODDYTWO_RAM_BYTES;
    valid &= oddytwo_machine_read_ram(machine, ram, &ram_capacity) ==
                 ODDYTWO_STATUS_OK &&
             ram_capacity == ODDYTWO_RAM_BYTES;
    size_t pixel_capacity = ODDYTWO_VIDEO_FRAME_BYTES;
    oddytwo_video_frame_info frame = {0};
    memset(&frame, 0, sizeof(frame));
    valid &= oddytwo_machine_copy_video(machine, pixels, &pixel_capacity, &frame) ==
                 ODDYTWO_STATUS_OK &&
             pixel_capacity == ODDYTWO_VIDEO_FRAME_BYTES &&
             frame.sequence == 1u && frame.completion_guest_tick == 5984u;
    if (!valid) fprintf(stderr, "%s: frame_or_guest_observation_missing\n", case_name);
    oddytwo_machine_destroy(machine);
    return valid;
}

static void read_vdc_to_ram(av_guest_program *program, uint8_t address,
                            uint8_t destination)
{
    emit_immediate(program, 0xB8u, address, 2u);
    emit_one(program, 0x80u, 2u);
    emit_immediate(program, 0xB8u, destination, 2u);
    emit_one(program, 0xA0u, 1u);
}

static void delay_to_register_read(av_guest_program *program, uint64_t read_tick)
{
    uint64_t current_read = 9u + program->cycles + 2u;
    if (current_read > read_tick) {
        program->overflow = 1;
        return;
    }
    emit_delay(program, (uint32_t)(read_tick - current_read));
}

static void delay_to_register_write(av_guest_program *program, uint64_t write_tick,
                                    uint8_t address, uint8_t value)
{
    uint64_t current_write = 9u + program->cycles + 4u;
    if (current_write > write_tick) {
        program->overflow = 1;
        return;
    }
    emit_delay(program, (uint32_t)(write_tick - current_write));
    write_vdc(program, address, value);
}

static int run_guest_until(const char *case_name, av_guest_program *program,
                           uint64_t target, uint8_t *ram)
{
    oddytwo_machine *machine = NULL;
    if (!create_guest_machine(program, &machine)) {
        fprintf(stderr, "%s: guest_machine_create_failed\n", case_name);
        return 0;
    }
    oddytwo_run_result run;
    uint64_t finish = target + 32u;
    int valid = oddytwo_machine_run_until(machine, finish, finish, &run) ==
                    ODDYTWO_STATUS_OK &&
                run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                run.guest_ticks == finish;
    size_t ram_capacity = ODDYTWO_RAM_BYTES;
    valid &= oddytwo_machine_read_ram(machine, ram, &ram_capacity) ==
                 ODDYTWO_STATUS_OK &&
             ram_capacity == ODDYTWO_RAM_BYTES;
    if (!valid) {
        fprintf(stderr, "%s: guest_timeline_mismatch target=%llu tick=%llu stop=%u\n",
                case_name, (unsigned long long)finish,
                (unsigned long long)run.guest_ticks, (unsigned)run.stop_reason);
    }
    oddytwo_machine_destroy(machine);
    return valid;
}

static int run_character_guest_until(const char *case_name,
                                     av_guest_program *program,
                                     const uint8_t *character_table,
                                     int collision_route, uint64_t target, uint8_t *ram)
{
    oddytwo_machine *machine = NULL;
    if (!create_character_guest_machine(program, character_table, collision_route, &machine)) {
        fprintf(stderr, "%s: character_guest_machine_create_failed\n", case_name);
        return 0;
    }
    oddytwo_run_result run;
    uint64_t finish = target + 32u;
    int valid = oddytwo_machine_run_until(machine, finish, finish, &run) ==
                    ODDYTWO_STATUS_OK &&
                run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                run.guest_ticks == finish;
    size_t ram_capacity = ODDYTWO_RAM_BYTES;
    valid &= oddytwo_machine_read_ram(machine, ram, &ram_capacity) ==
                 ODDYTWO_STATUS_OK &&
             ram_capacity == ODDYTWO_RAM_BYTES;
    if (!valid) {
        fprintf(stderr, "%s: character_guest_timeline_mismatch target=%llu tick=%llu stop=%u\n",
                case_name, (unsigned long long)finish,
                (unsigned long long)run.guest_ticks, (unsigned)run.stop_reason);
    }
    oddytwo_machine_destroy(machine);
    return valid;
}

static void write_sprite(av_guest_program *program, uint8_t index,
                         uint8_t y, uint8_t x, uint8_t attributes,
                         const uint8_t shape[8])
{
    uint8_t base = (uint8_t)(index * 4u);
    write_vdc(program, base, y);
    write_vdc(program, (uint8_t)(base + 1u), x);
    write_vdc(program, (uint8_t)(base + 2u), attributes);
    for (uint8_t row = 0u; row < 8u; ++row) {
        write_vdc(program, (uint8_t)(0x80u + index * 8u + row), shape[row]);
    }
}

static int case_guest_raster_grid(void)
{
    const char *case_name = "guest_raster_grid";
    static const uint8_t sprite0[8] = {0x80u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    static const uint8_t sprite1[8] = {0xC0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    static const uint8_t sprite2[8] = {0x80u, 0x80u, 0u, 0u, 0u, 0u, 0u, 0u};
    static const uint8_t sprite3[8] = {0xFFu, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    av_guest_program program;
    memset(&program, 0, sizeof(program));
    set_p1(&program, 0xB7u);
    write_vdc(&program, 0xA3u, 0x69u);
    write_vdc(&program, 0xA0u, 0x68u);
    write_sprite(&program, 0u, 40u, 0u, 0x08u, sprite0);
    write_sprite(&program, 1u, 40u, 0u, 0x14u, sprite1);
    write_sprite(&program, 2u, 40u, 30u, 0x23u, sprite2);
    write_sprite(&program, 3u, 40u, 170u, 0x08u, sprite3);
    write_vdc(&program, 0xC0u, 0x01u);
    write_vdc(&program, 0xD0u, 0x01u);
    write_vdc(&program, 0xE0u, 0x01u);
    write_vdc(&program, 0xE1u, 0x02u);
    if (program.cycles + 7u >= 819u) {
        fprintf(stderr, "%s: setup_exceeds_scan_transition\n", case_name);
        return 1;
    }
    emit_delay(&program, (uint32_t)(819u - 9u - program.cycles));
    write_vdc(&program, 0xA0u, 0xE8u);

    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES] = {0};
    uint8_t ram[ODDYTWO_RAM_BYTES];
    int valid = run_guest_frame(case_name, &program, pixels, ram);
    valid &= expect_pixel(case_name, pixels, 0u, 0u, 0x00u);
    valid &= expect_pixel(case_name, pixels, 0u, 30u, 0x05u);
    valid &= expect_pixel(case_name, pixels, 10u, 40u, 0x09u);
    valid &= expect_pixel(case_name, pixels, 12u, 40u, 0x0Au);
    valid &= expect_pixel(case_name, pixels, 12u, 43u, 0x0Au);
    valid &= expect_pixel(case_name, pixels, 12u, 44u, 0x05u);
    valid &= expect_pixel(case_name, pixels, 70u, 40u, 0x0Cu);
    valid &= expect_pixel(case_name, pixels, 70u, 41u, 0x05u);
    valid &= expect_pixel(case_name, pixels, 71u, 41u, 0x0Cu);
    valid &= expect_pixel(case_name, pixels, 350u, 40u, 0x09u);
    valid &= expect_pixel(case_name, pixels, 359u, 40u, 0x09u);
    valid &= expect_pixel(case_name, pixels, 26u, 24u, 0x0Cu);
    valid &= expect_pixel(case_name, pixels, 61u, 24u, 0x0Cu);
    valid &= expect_pixel(case_name, pixels, 62u, 24u, 0x05u);
    valid &= expect_pixel(case_name, pixels, 314u, 24u, 0x0Cu); /* Dot cell, not D0. */
    valid &= expect_pixel(case_name, pixels, 26u, 47u, 0x0Cu);
    valid &= expect_pixel(case_name, pixels, 26u, 48u, 0x0Cu);
    valid &= expect_pixel(case_name, pixels, 30u, 30u, 0x05u);
    valid &= expect_pixel(case_name, pixels, 90u, 48u, 0x0Cu);
    valid &= expect_pixel(case_name, pixels, 58u, 50u, 0x0Cu);
    valid &= expect_pixel(case_name, pixels, 70u, 50u, 0x0Cu);

    /* Intel column-addressed C/D RAM, isolated from dots, sprites and verticals.
       C1=02: column1,row1; C2=0A: column2,rows1/3; Dn=1: row8.
       Each bar begins at26+32*column, spans36 dots, and has height3. */
    av_guest_program isolated;
    memset(&isolated, 0, sizeof(isolated));
    set_p1(&isolated, 0xB7u);
    write_vdc(&isolated, 0xA3u, 0x61u); /* Red background, bright blue grid. */
    write_vdc(&isolated, 0xA0u, 0x08u); /* Grid enabled, foreground disabled. */
    write_vdc(&isolated, 0xC1u, 0x02u);
    write_vdc(&isolated, 0xC2u, 0x0Au);
    write_vdc(&isolated, 0xD0u, 0x01u);
    write_vdc(&isolated, 0xD4u, 0x01u);
    write_vdc(&isolated, 0xD8u, 0x01u);
    if (!run_guest_frame(case_name, &isolated, pixels, ram)) return 1;
    static const struct { uint16_t x, y; uint8_t color; } grid_vectors[] = {
        {57u,48u,1u}, {58u,48u,12u}, {89u,48u,12u},
        {90u,48u,12u}, {93u,48u,12u}, {94u,48u,12u},
        {125u,48u,12u}, {126u,48u,1u}, {90u,72u,1u},
        {90u,96u,12u}, {125u,98u,12u}, {90u,99u,1u},
        {26u,216u,12u}, {61u,218u,12u}, {62u,216u,1u},
        {153u,216u,1u}, {154u,216u,12u}, {189u,216u,12u},
        {190u,216u,1u}, {282u,216u,12u}, {317u,218u,12u},
        {318u,216u,1u}, {314u,24u,1u}, {314u,120u,1u}
    };
    for (size_t i = 0u; i < sizeof(grid_vectors)/sizeof(grid_vectors[0]); ++i) {
        valid &= expect_pixel(case_name, pixels, grid_vectors[i].x,
                              grid_vectors[i].y, grid_vectors[i].color);
    }
    return valid ? 0 : 1;
}

static int probe_register(const char *case_name, uint8_t address,
                          uint64_t read_tick, uint8_t *value)
{
    av_guest_program program;
    memset(&program, 0, sizeof(program));
    set_p1(&program, 0xB7u);
    delay_to_register_read(&program, read_tick);
    read_vdc_to_ram(&program, address, 0x20u);
    uint8_t ram[ODDYTWO_RAM_BYTES];
    if (program.overflow != 0 || !run_guest_until(case_name, &program, read_tick, ram)) {
        return 0;
    }
    *value = ram[0x20u];
    return 1;
}

static int case_guest_raster_status(void)
{
    const char *case_name = "guest_raster_status";
    static const struct {
        uint64_t tick;
        uint8_t expected;
    } status_vectors[] = {
        {33u, 0x02u}, /* dot 205: outside H-status */
        {34u, 0x03u}, /* dot 225: H-status begins */
        {41u, 0x03u}, /* dot 365: immediately before HBlank */
        {42u, 0x03u}, /* dot 385: inside HBlank */
        {43u, 0x03u}, /* dot 405: inside H-status and HBlank */
        {44u, 0x02u}, /* dot 425: H-status ended; HBlank remains active */
        {5523u, 0x03u}, /* line 242, dot 350: H-status, before VBlank */
        {5524u, 0x0Bu}, /* line 242, dot 370: H-status and VBlank active */
        {5983u, 0x0Au}, /* last source-frame tick remains in VBlank */
        {5984u, 0x02u}  /* frame wrap has cleared VBlank */
    };
    int valid = 1;
    for (size_t index = 0u; index < sizeof(status_vectors) / sizeof(status_vectors[0]);
         ++index) {
        uint8_t value = 0u;
        if (!probe_register(case_name, 0xA1u, status_vectors[index].tick, &value)) {
            return 1;
        }
        if (value != status_vectors[index].expected) {
            fprintf(stderr,
                    "%s: literal_status_mismatch tick=%llu expected=%02Xh actual=%02Xh\n",
                    case_name, (unsigned long long)status_vectors[index].tick,
                    (unsigned)status_vectors[index].expected, (unsigned)value);
            valid = 0;
        }
    }
    uint8_t beam_x_value = 0u;
    if (!probe_register(case_name, 0xA5u, 44u, &beam_x_value)) return 1;
    valid &= expect(case_name, beam_x_value == 212u,
                    "A5 must expose beamX=floor(425/2) inside HBlank");
    static const struct {
        uint64_t tick;
        uint8_t beam_x;
        uint8_t beam_y;
    } beam_edges[] = {
        {41u, 182u, 1u}, /* line 1, dot 365: HBlank not yet active */
        {42u, 192u, 1u}, /* line 1, dot 385: inside HBlank */
        {68u, 225u, 2u}, /* line 2, dot 450 */
        {69u, 7u, 3u},   /* line 3, dot 15 */
        {5983u, 225u, 6u}, /* last frame tick: line 262 maps to Y=6 */
        {5984u, 7u, 0u}    /* frame wrap */
    };
    for (size_t index = 0u; index < sizeof(beam_edges) / sizeof(beam_edges[0]);
         ++index) {
        uint8_t x = 0u;
        uint8_t y = 0u;
        if (!probe_register(case_name, 0xA5u, beam_edges[index].tick, &x) ||
            !probe_register(case_name, 0xA4u, beam_edges[index].tick, &y)) {
            return 1;
        }
        if (x != beam_edges[index].beam_x || y != beam_edges[index].beam_y) {
            fprintf(stderr,
                    "%s: literal_beam_mismatch tick=%llu expected=%u,%u actual=%u,%u\n",
                    case_name, (unsigned long long)beam_edges[index].tick,
                    (unsigned)beam_edges[index].beam_x, (unsigned)beam_edges[index].beam_y,
                    (unsigned)x, (unsigned)y);
            valid = 0;
        }
    }

    av_guest_program program;
    memset(&program, 0, sizeof(program));
    set_p1(&program, 0xB7u);
    write_vdc(&program, 0xA0u, 0x22u);
    delay_to_register_write(&program, 100u, 0xA0u, 0x20u);
    read_vdc_to_ram(&program, 0xA4u, 0x20u);
    read_vdc_to_ram(&program, 0xA1u, 0x21u);
    read_vdc_to_ram(&program, 0xA5u, 0x22u);
    read_vdc_to_ram(&program, 0xA5u, 0x23u);
    read_vdc_to_ram(&program, 0xA1u, 0x24u);
    uint8_t ram[ODDYTWO_RAM_BYTES];
    if (program.overflow != 0 || !run_guest_until(case_name, &program, 132u, ram)) {
        return 1;
    }
    valid &= expect(case_name, ram[0x20u] == 4u,
                    "A4 must retain frozen beamY after a falling position strobe");
    valid &= expect(case_name, ram[0x21u] == 0x01u,
                    "A1 snapshot must report H-status and latched position before acknowledgement");
    valid &= expect(case_name, ram[0x22u] == 90u,
                    "first A5 read must return the frozen floor(180/2) coordinate");
    valid &= expect(case_name, ram[0x23u] == 112u,
                    "A5 read releases the latch so the next read follows beamX at tick 125");
    valid &= expect(case_name, ram[0x24u] == 0x03u,
                    "A1 must report follow mode after X-read release without clearing live H-status");
    return valid ? 0 : 1;
}

static int collision_probe(const char *case_name, uint8_t class_a,
                           uint8_t class_b, uint8_t mask,
                           uint8_t sprite0_y, uint8_t sprite0_x,
                           uint8_t sprite1_y, uint8_t sprite1_x,
                           uint8_t expected)
{
    static const uint8_t mark[8] = {0x80u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    av_guest_program program;
    memset(&program, 0, sizeof(program));
    set_p1(&program, 0xB7u);
    write_vdc(&program, 0xA0u, 0x28u);
    write_vdc(&program, 0xA2u, mask);
    if (class_a < 4u) {
        write_sprite(&program, class_a, sprite0_y, sprite0_x, 0x08u, mark);
    }
    if (class_b < 4u && class_b != class_a) {
        write_sprite(&program, class_b, sprite1_y, sprite1_x, 0x10u, mark);
    }
    if (class_a == 4u || class_b == 4u) write_vdc(&program, 0xE0u, 0x01u);
    if (class_a == 5u || class_b == 5u) write_vdc(&program, 0xC0u, 0x01u);

    delay_to_register_read(&program, 600u);
    read_vdc_to_ram(&program, 0xA1u, 0x20u);
    read_vdc_to_ram(&program, 0xA2u, 0x21u);
    read_vdc_to_ram(&program, 0xA2u, 0x22u);
    uint8_t ram[ODDYTWO_RAM_BYTES];
    if (program.overflow != 0 || !run_guest_until(case_name, &program, 618u, ram)) {
        return 0;
    }
    if (ram[0x20u] != 0x02u || ram[0x21u] != expected || ram[0x22u] != 0u) {
        fprintf(stderr,
                "%s: literal_collision_mismatch classes=%u,%u mask=%02Xh expected=%02Xh status=%02Xh first=%02Xh second=%02Xh\n",
                case_name, (unsigned)class_a, (unsigned)class_b, (unsigned)mask,
                (unsigned)expected, (unsigned)ram[0x20u], (unsigned)ram[0x21u],
                (unsigned)ram[0x22u]);
        return 0;
    }
    return 1;
}

static int character_collision_probe(const char *case_name, uint8_t glyph_pixel,
                                     uint8_t sprite_x, uint8_t character_x,
                                     uint8_t display_control, int collision_route,
                                     uint8_t expected)
{
    static const uint8_t mark[8] = {0x81u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    uint8_t glyphs[ODDYTWO_CHARACTER_BYTES] = {0};
    glyphs[12u] = glyph_pixel;
    av_guest_program program;
    memset(&program, 0, sizeof(program));
    set_p1(&program, 0xB7u);
    write_vdc(&program, 0xA0u, 0x08u);
    write_vdc(&program, 0xA2u, 0x01u);
    write_sprite(&program, 0u, 24u, sprite_x, 0x08u, mark);
    write_vdc(&program, 0x10u, 24u);
    write_vdc(&program, 0x11u, character_x);
    write_vdc(&program, 0x12u, 0u);
    write_vdc(&program, 0x13u, 0u);
    write_vdc(&program, 0xA0u, display_control);
    delay_to_register_read(&program, 600u);
    read_vdc_to_ram(&program, 0xA2u, 0x20u);
    read_vdc_to_ram(&program, 0xA2u, 0x21u);

    uint8_t ram[ODDYTWO_RAM_BYTES];
    if (program.overflow != 0 ||
        !run_character_guest_until(case_name, &program, glyphs, collision_route, 618u, ram)) {
        return 0;
    }
    if (ram[0x20u] != expected || ram[0x21u] != 0u) {
        fprintf(stderr,
                "%s: literal_character_collision_mismatch glyph=%02Xh sprite_x=%u char_x=%u control=%02Xh expected=%02Xh actual=%02Xh cleared=%02Xh\n",
                case_name, (unsigned)glyph_pixel, (unsigned)sprite_x,
                (unsigned)character_x, (unsigned)display_control,
                (unsigned)expected, (unsigned)ram[0x20u],
                (unsigned)ram[0x21u]);
        return 0;
    }
    return 1;
}

static int case_guest_vdc_collision(void)
{
    const char *case_name = "guest_vdc_collision";
    int valid = 1;
    for (uint8_t first = 0u; first < 6u; ++first) {
        for (uint8_t second = (uint8_t)(first + 1u); second < 6u; ++second) {
            uint8_t coordinates[2] = {8u, 8u};
            uint8_t ys[2] = {24u, 24u};
            const uint8_t mask_values[4] = {
                0u, (uint8_t)(1u << first), (uint8_t)(1u << second),
                (uint8_t)((1u << first) | (1u << second))
            };
            const uint8_t expected_values[4] = {
                0u, (uint8_t)(1u << second), (uint8_t)(1u << first),
                (uint8_t)((1u << first) | (1u << second))
            };
            for (size_t vector = 0u; vector < 4u; ++vector) {
                if (!collision_probe(case_name, first, second, mask_values[vector],
                                     ys[0], coordinates[0], ys[1], coordinates[1],
                                     expected_values[vector])) {
                    valid = 0;
                }
            }
        }
    }
    if (!collision_probe(case_name, 0u, 0u, 0x01u, 24u, 8u, 24u, 8u, 0u)) {
        valid = 0;
    }
    if (!collision_probe(case_name, 0u, 1u, 0x03u, 24u, 8u, 100u, 8u, 0u)) {
        valid = 0;
    }
    if (!collision_probe(case_name, 0u, 1u, 0x03u, 250u, 250u, 250u, 250u, 0u)) {
        valid = 0;
    }

    if (!character_collision_probe(case_name, 0x80u, 10u, 10u,
                                   0x28u, 1, 0x80u)) valid = 0;
    if (!character_collision_probe(case_name, 0u, 10u, 10u,
                                   0x28u, 1, 0u)) valid = 0;
    if (!character_collision_probe(case_name, 0x80u, 20u, 10u,
                                   0x28u, 1, 0u)) valid = 0;
    if (!character_collision_probe(case_name, 0x80u, 10u, 10u,
                                   0x08u, 1, 0u)) valid = 0;
    if (!character_collision_probe(case_name, 0x80u, 10u, 10u,
                                   0x28u, 0, 0u)) valid = 0;
    return valid ? 0 : 1;
}

static void setup_audio_guest(av_guest_program *program, uint8_t a7,
                              uint8_t a8, uint8_t a9, uint8_t control)
{
    set_p1(program, 0xB7u);
    write_vdc(program, 0xA7u, a7);
    write_vdc(program, 0xA8u, a8);
    write_vdc(program, 0xA9u, a9);
    write_vdc(program, 0xAAu, control);
    emit_immediate(program, 0x23u, 0x5Au, 2u);
    emit_immediate(program, 0xB8u, 0x20u, 2u);
    emit_one(program, 0xA0u, 1u);
}

static int collect_audio_guest(const char *case_name, av_guest_program *program,
                               uint64_t target, oddytwo_audio_sample *samples,
                               size_t capacity, size_t *out_count,
                               uint8_t out_ram[ODDYTWO_RAM_BYTES])
{
    oddytwo_machine *machine = NULL;
    if (!create_guest_machine(program, &machine)) {
        fprintf(stderr, "%s: guest_machine_create_failed\n", case_name);
        return 0;
    }
    oddytwo_run_result run;
    int valid = oddytwo_machine_run_until(machine, target, target, &run) ==
                    ODDYTWO_STATUS_OK &&
                run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                run.guest_ticks == target && run.work_units == target;
    if (!valid) {
        fprintf(stderr, "%s: audio_guest_progress_mismatch target=%llu ticks=%llu stop=%u\n",
                case_name, (unsigned long long)target,
                (unsigned long long)run.guest_ticks, (unsigned)run.stop_reason);
    }
    *out_count = 0u;
    oddytwo_status audio_status = oddytwo_machine_read_audio(
        machine, samples, capacity, out_count);
    valid &= (audio_status == ODDYTWO_STATUS_OK && *out_count > 0u) ||
             (audio_status == ODDYTWO_STATUS_NO_DATA && *out_count == 0u);
    if (out_ram != NULL) {
        size_t ram_capacity = ODDYTWO_RAM_BYTES;
        valid &= oddytwo_machine_read_ram(machine, out_ram, &ram_capacity) ==
                     ODDYTWO_STATUS_OK &&
                 ram_capacity == ODDYTWO_RAM_BYTES && out_ram[0x20u] == 0x5Au;
    }
    oddytwo_machine_destroy(machine);
    return valid;
}

static int expect_reload_bits(const char *case_name,
                               const oddytwo_audio_sample *samples,
                               size_t count, const char *bits)
{
    size_t expected_count = strlen(bits);
    if (!expect(case_name, count == expected_count, "reload vector sample count")) return 0;
    for (size_t i = 0u; i < expected_count; ++i) {
        int16_t expected = bits[i] == '1' ? 32767 : 0;
        if (samples[i].sequence != i + 1u || samples[i].guest_tick != (i + 1u) * 91u ||
            samples[i].value != expected) {
            fprintf(stderr, "%s: reload_literal_mismatch index=%zu expected=%d actual=%d\n",
                    case_name, i, (int)expected, (int)samples[i].value);
            return 0;
        }
    }
    return 1;
}

/*
 * Noise literals. They come from the recurrence at MAME
 * c8ce1abda27d38f3e0c60f6e2e0c809ddfa5bc18, restated in prose, and were not
 * produced by the code under test. Per shift of the 24-bit register: the
 * output bit is bit 0 before the shift; the register shifts right by one; the
 * feedback is the output bit, which in noise mode is XORed with bit 4 of the
 * shifted value and also replaces its bit 15; the feedback enters bit 23.
 */
typedef struct noise_segment {
    uint8_t control;
    uint16_t samples;
} noise_segment;

static void write_noise_seed(oddytwo_vdc *vdc, uint8_t a7, uint8_t a8,
                             uint8_t a9)
{
    oddytwo_vdc_write_register(vdc, 0xA7u, a7);
    oddytwo_vdc_write_register(vdc, 0xA8u, a8);
    oddytwo_vdc_write_register(vdc, 0xA9u, a9);
}

static void advance_vdc_samples(oddytwo_vdc *vdc, uint64_t *tick,
                                unsigned samples)
{
    for (unsigned i = 0u; i < samples * ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS; ++i) {
        oddytwo_vdc_advance_tick(vdc, ++*tick);
    }
}

static int expect_noise_vector(const char *name, oddytwo_vdc *vdc,
                               uint8_t a7, uint8_t a8, uint8_t a9,
                               const noise_segment *segments,
                               size_t segment_count, const char *bits)
{
    oddytwo_vdc_init(vdc, NULL, ODDYTWO_PROFILE_STOCK_NTSC_8244);
    write_noise_seed(vdc, a7, a8, a9);
    uint64_t tick = 0u;
    for (size_t i = 0u; i < segment_count; ++i) {
        oddytwo_vdc_write_register(vdc, 0xAAu, segments[i].control);
        advance_vdc_samples(vdc, &tick, segments[i].samples);
    }
    oddytwo_audio_sample samples[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    size_t count = 0u;
    if (!expect(name, oddytwo_vdc_read_audio(vdc, samples,
                                             ODDYTWO_AUDIO_QUEUE_CAPACITY,
                                             &count) == ODDYTWO_STATUS_OK,
                "noise vector must drain")) return 0;
    return expect_reload_bits(name, samples, count, bits);
}

static int expect_noise_vectors(void)
{
    static oddytwo_vdc vdc;
    int valid = 1;

    /* Seed S = 359C2Bh; at shift 17 tone emits 1 and noise emits 0. */
    static const noise_segment high_rate[] = {{0xBFu, 48u}};
    valid &= expect_noise_vector(
        "guest_audio_pattern V1", &vdc, 0x35u, 0x9Cu, 0x2Bu, high_rate, 1u,
        "110101000011100101010011000100110011000101110101");

    static const noise_segment low_rate[] = {{0x9Fu, 163u}};
    valid &= expect_noise_vector(
        "guest_audio_pattern V2", &vdc, 0x35u, 0x9Cu, 0x2Bu, low_rate, 1u,
        "0001111111100001111000011110000000000000000111111111111000000001"
        "1110000111100001111000000001111111100000000000011110000000011111"
        "11100000000111111110000000000001111");

    /* Tone to noise to tone; the only vector that pins bit 23. */
    static const noise_segment toggled[] = {
        {0xAFu, 4u}, {0xBFu, 20u}, {0xAFu, 32u}
    };
    valid &= expect_noise_vector(
        "guest_audio_pattern V3", &vdc, 0x35u, 0x9Cu, 0x2Bu, toggled, 3u,
        "11010100001110011010001100001101110000101100001000001101");

    static const noise_segment rate_change[] = {
        {0xBFu, 18u}, {0x9Fu, 15u}, {0xBFu, 26u}
    };
    valid &= expect_noise_vector(
        "guest_audio_pattern V4", &vdc, 0x35u, 0x9Cu, 0x2Bu, rate_change, 3u,
        "11010100001110010110000111100000011000100110011000101110101");

    /* Low 16 bits zero stay silent under noise, and the tone tail proves the
       high byte was discarded rather than merely muted. */
    static const noise_segment silent[] = {{0xBFu, 48u}, {0xAFu, 24u}};
    valid &= expect_noise_vector(
        "guest_audio_pattern V5", &vdc, 0xFFu, 0x00u, 0x00u, silent, 2u,
        "000000000000000000000000"
        "000000000000000000000000"
        "000000000000000000000000");
    valid &= expect("guest_audio_pattern V5", vdc.tone_shift == 0u,
                    "silent noise seed must leave the register empty");

    static const noise_segment early_off[] = {{0xBFu, 3u}, {0xAFu, 24u}};
    valid &= expect_noise_vector(
        "guest_audio_pattern V6", &vdc, 0xFFu, 0x00u, 0x00u, early_off, 2u,
        "000000000000000000011111000");
    return valid;
}

/* Noise uses the tone volume mapping: floor(5 * 32767 / 15) = 10922. */
static int expect_noise_volume(void)
{
    static oddytwo_vdc vdc;
    oddytwo_vdc_init(&vdc, NULL, ODDYTWO_PROFILE_STOCK_NTSC_8244);
    write_noise_seed(&vdc, 0x35u, 0x9Cu, 0x2Bu);
    oddytwo_vdc_write_register(&vdc, 0xAAu, 0xB5u);
    uint64_t tick = 0u;
    advance_vdc_samples(&vdc, &tick, 4u);
    oddytwo_audio_sample samples[4];
    size_t count = 0u;
    return expect("guest_audio_pattern noise volume",
                  oddytwo_vdc_read_audio(&vdc, samples, 4u, &count) ==
                      ODDYTWO_STATUS_OK &&
                  count == 4u && samples[0].value == 10922 &&
                  samples[1].value == 10922 && samples[2].value == 0 &&
                  samples[3].value == 10922,
                  "noise must use the selected volume");
}

/* Noise shifts raise the sound service request every 24th shift, as tone does. */
static int expect_noise_sound_irq(void)
{
    const char *name = "guest_audio_pattern noise sound IRQ";
    static oddytwo_vdc vdc;
    oddytwo_vdc_init(&vdc, NULL, ODDYTWO_PROFILE_STOCK_NTSC_8244);
    oddytwo_vdc_write_register(&vdc, 0xA0u, 0x04u);
    write_noise_seed(&vdc, 0x35u, 0x9Cu, 0x2Bu);
    oddytwo_vdc_write_register(&vdc, 0xAAu, 0xBFu);
    static const struct {
        uint8_t samples;
        uint8_t request;
    } steps[] = {{23u, 0x00u}, {1u, 0x04u}, {23u, 0x00u}, {1u, 0x04u}};
    uint64_t tick = 0u;
    for (size_t i = 0u; i < sizeof(steps) / sizeof(steps[0]); ++i) {
        advance_vdc_samples(&vdc, &tick, steps[i].samples);
        uint8_t status = oddytwo_vdc_read_register(&vdc, 0xA1u);
        if ((status & 0x04u) != steps[i].request) {
            fprintf(stderr, "%s: request_mismatch step=%zu tick=%llu status=%02Xh\n",
                    name, i, (unsigned long long)tick, (unsigned)status);
            return 0;
        }
    }
    return 1;
}

/*
 * A stock BIOS image that writes the seed once, then jumps to itself in page 0.
 * A checkpoint taken mid-noise and restored into a second machine must produce
 * the same samples as the uninterrupted one.
 */
static int expect_noise_restore(const char *name, uint8_t control,
                                uint64_t checkpoint, size_t queued,
                                const char *bits)
{
    static uint8_t bios[ODDYTWO_SHIM_BYTES];
    static uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    static uint8_t characters[ODDYTWO_CHARACTER_BYTES];
    av_guest_program program;
    memset(&program, 0, sizeof(program));
    set_p1(&program, 0xB7u);
    write_vdc(&program, 0xA7u, 0x35u);
    write_vdc(&program, 0xA8u, 0x9Cu);
    write_vdc(&program, 0xA9u, 0x2Bu);
    write_vdc(&program, 0xAAu, control);
    if (!expect(name, program.overflow == 0 && program.count == 23u,
                "stock noise program must end at offset 23")) return 0;
    memset(bios, 0, sizeof(bios));
    memcpy(bios, program.bytes, program.count);
    bios[23] = 0x04u;
    bios[24] = 0x17u;

    oddytwo_stock_media media;
    memset(&media, 0, sizeof(media));
    media.config.profile_id = ODDYTWO_PROFILE_STOCK_NTSC_8244;
    media.config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    media.config.shim_route_id = ODDYTWO_ROUTE_STOCK_NTSC_BIOS;
    media.config.cartridge_route_id = ODDYTWO_ROUTE_STOCK_CARTRIDGE;
    media.config.shim.data = bios;
    media.config.shim.size = sizeof(bios);
    media.config.cartridge.data = cartridge;
    media.config.cartridge.size = sizeof(cartridge);
    media.characters.route_id = ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE;
    media.characters.table.data = characters;
    media.characters.table.size = sizeof(characters);
    oddytwo_sha256(bios, sizeof(bios), media.bios_digest.bytes);
    oddytwo_sha256(cartridge, sizeof(cartridge), media.cartridge_digest.bytes);
    oddytwo_sha256(characters, sizeof(characters), media.character_digest.bytes);

    oddytwo_machine *source = NULL;
    oddytwo_machine *restored = NULL;
    uint8_t *save = NULL;
    size_t save_size = 0u;
    oddytwo_audio_sample from_source[48];
    oddytwo_audio_sample from_restored[48];
    size_t count = 0u;
    char first_bits[49];
    oddytwo_run_result run;
    int valid = 0;

    if (!expect(name, queued < 48u && strlen(bits) == 48u,
                "restore vector shape")) goto cleanup;
    memcpy(first_bits, bits, queued);
    first_bits[queued] = '\0';

    if (!expect(name,
                oddytwo_machine_create_stock(&media, &source) == ODDYTWO_STATUS_OK &&
                    oddytwo_machine_create_stock(&media, &restored) == ODDYTWO_STATUS_OK,
                "stock machines must create")) goto cleanup;
    if (!expect(name,
                oddytwo_machine_run_until(source, checkpoint, checkpoint, &run) ==
                        ODDYTWO_STATUS_OK &&
                    run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                    run.guest_ticks == checkpoint,
                "source must reach the checkpoint")) goto cleanup;
    if (!expect(name,
                oddytwo_machine_export_save(source, NULL, &save_size) ==
                        ODDYTWO_STATUS_OK && save_size != 0u,
                "save size query")) goto cleanup;
    save = malloc(save_size);
    if (!expect(name, save != NULL, "save allocation")) goto cleanup;
    if (!expect(name,
                oddytwo_machine_export_save(source, save, &save_size) ==
                    ODDYTWO_STATUS_OK,
                "mid-noise export")) goto cleanup;
    if (!expect(name,
                oddytwo_machine_restore_save(restored, save, save_size) ==
                    ODDYTWO_STATUS_OK,
                "mid-noise restore")) goto cleanup;

    /* A fresh machine has no queued records, so these came from the save. */
    if (!expect(name,
                oddytwo_machine_read_audio(restored, from_restored, 48u, &count) ==
                        ODDYTWO_STATUS_OK && count == queued,
                "restored queue must hold the checkpoint records") ||
        !expect_reload_bits(name, from_restored, count, first_bits)) goto cleanup;
    if (!expect(name,
                oddytwo_machine_read_audio(source, from_source, 48u, &count) ==
                        ODDYTWO_STATUS_OK && count == queued,
                "source queue must hold the checkpoint records")) goto cleanup;

    if (!expect(name,
                oddytwo_machine_run_until(source, 4368u, 4368u, &run) ==
                        ODDYTWO_STATUS_OK &&
                    run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                    oddytwo_machine_run_until(restored, 4368u, 4368u, &run) ==
                        ODDYTWO_STATUS_OK &&
                    run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                "both machines must reach tick 4368")) goto cleanup;
    if (!expect(name,
                oddytwo_machine_read_audio(source, from_source + queued,
                                           48u - queued, &count) ==
                        ODDYTWO_STATUS_OK && count == 48u - queued,
                "source must publish the remaining records")) goto cleanup;
    if (!expect(name,
                oddytwo_machine_read_audio(restored, from_restored + queued,
                                           48u - queued, &count) ==
                        ODDYTWO_STATUS_OK && count == 48u - queued,
                "restored machine must publish the remaining records")) goto cleanup;
    valid = expect_reload_bits(name, from_source, 48u, bits);
    valid &= expect_reload_bits(name, from_restored, 48u, bits);

cleanup:
    free(save);
    oddytwo_machine_destroy(source);
    oddytwo_machine_destroy(restored);
    return valid;
}

static int case_guest_audio_pattern(void)
{
    const char *case_name = "guest_audio_pattern";
    int valid = 1;

    /* Forty-eight literal LSB-first samples prove two full rotations and FIFO drains. */
    av_guest_program pattern;
    memset(&pattern, 0, sizeof(pattern));
    setup_audio_guest(&pattern, 0x01u, 0x02u, 0x03u, 0xAFu);
    oddytwo_machine *machine = NULL;
    if (!expect(case_name, create_guest_machine(&pattern, &machine),
                "literal sound guest must create")) return 1;
    static const uint8_t one_bits[24] = {
        1u, 1u, 0u, 0u, 0u, 0u, 0u, 0u,
        0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u,
        1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u
    };
    oddytwo_audio_sample samples[48];
    size_t copied = 0u;
    oddytwo_run_result run;
    if (oddytwo_machine_run_until(machine, 2184u, 2184u, &run) != ODDYTWO_STATUS_OK ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED || run.guest_ticks != 2184u ||
        oddytwo_machine_read_audio(machine, samples, 24u, &copied) != ODDYTWO_STATUS_OK ||
        copied != 24u) {
        valid &= expect(case_name, 0, "first 24 audio samples must be independently drainable");
    }
    if (oddytwo_machine_run_until(machine, 4368u, 2184u, &run) != ODDYTWO_STATUS_OK ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED || run.guest_ticks != 2184u ||
        oddytwo_machine_read_audio(machine, samples + 24u, 24u, &copied) != ODDYTWO_STATUS_OK ||
        copied != 24u) {
        valid &= expect(case_name, 0, "second 24 samples must follow the first drained batch");
    }
    for (size_t index = 0u; index < 48u; ++index) {
        size_t bit_index = index % 24u;
        int16_t expected = one_bits[bit_index] != 0u ? 32767 : 0;
        if (samples[index].sequence != index + 1u ||
            samples[index].guest_tick != (index + 1u) * 91u ||
            samples[index].value != expected) {
            fprintf(stderr,
                    "%s: literal_sample_mismatch index=%zu sequence=%llu tick=%llu value=%d expected_tick=%zu expected_value=%d\n",
                    case_name, index, (unsigned long long)samples[index].sequence,
                    (unsigned long long)samples[index].guest_tick, (int)samples[index].value,
                    (index + 1u) * 91u, (int)expected);
            valid = 0;
        }
    }
    uint8_t ram[ODDYTWO_RAM_BYTES];
    size_t ram_capacity = sizeof(ram);
    if (!expect(case_name,
                oddytwo_machine_read_ram(machine, ram, &ram_capacity) == ODDYTWO_STATUS_OK &&
                    ram_capacity == sizeof(ram) && ram[0x20u] == 0x5Au,
                "guest RAM marker must prove tone setup completed")) valid = 0;
    size_t empty_count = 7u;
    if (!expect(case_name,
                oddytwo_machine_read_audio(machine, NULL, 0u, &empty_count) ==
                        ODDYTWO_STATUS_NO_DATA && empty_count == 0u,
                "an empty audio queue must remain distinct from valid zero samples")) valid = 0;
    oddytwo_machine_destroy(machine);

    /* Samples are scheduled at the fixed tick boundary, independent of call partition. */
    av_guest_program edge;
    memset(&edge, 0, sizeof(edge));
    setup_audio_guest(&edge, 0u, 0u, 1u, 0xAFu);
    if (!expect(case_name, create_guest_machine(&edge, &machine),
                "sample-edge guest must create")) return 1;
    size_t edge_count = 99u;
    if (oddytwo_machine_run_until(machine, 90u, 90u, &run) != ODDYTWO_STATUS_OK ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED || run.guest_ticks != 90u ||
        oddytwo_machine_read_audio(machine, NULL, 0u, &edge_count) != ODDYTWO_STATUS_NO_DATA ||
        edge_count != 0u) {
        valid &= expect(case_name, 0, "tick 90 must precede the first audio record");
    }
    if (oddytwo_machine_run_until(machine, 91u, 1u, &run) != ODDYTWO_STATUS_OK ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED || run.guest_ticks != 1u ||
        oddytwo_machine_read_audio(machine, samples, 1u, &edge_count) != ODDYTWO_STATUS_OK ||
        edge_count != 1u || samples[0].sequence != 1u || samples[0].guest_tick != 91u ||
        samples[0].value != 32767) {
        valid &= expect(case_name, 0, "tick 91 must publish the first audible record");
    }
    if (oddytwo_machine_run_until(machine, 92u, 1u, &run) != ODDYTWO_STATUS_OK ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED || run.guest_ticks != 1u ||
        oddytwo_machine_read_audio(machine, NULL, 0u, &edge_count) != ODDYTWO_STATUS_NO_DATA ||
        edge_count != 0u) {
        valid &= expect(case_name, 0, "tick 92 must not publish a duplicate record");
    }
    oddytwo_machine_destroy(machine);

    /* All sixteen levels use exact integer floor normalization. */
    for (uint8_t volume = 0u; volume < 16u; ++volume) {
        av_guest_program level;
        memset(&level, 0, sizeof(level));
        setup_audio_guest(&level, 0u, 0u, 1u,
                          (uint8_t)(0xE0u | volume));
        oddytwo_audio_sample level_sample;
        size_t level_count = 0u;
        if (!collect_audio_guest(case_name, &level, 91u, &level_sample, 1u,
                                 &level_count, NULL) ||
            level_count != 1u || level_sample.sequence != 1u ||
            level_sample.guest_tick != 91u ||
            level_sample.value != (int16_t)(((uint32_t)volume * 32767u) / 15u)) {
            fprintf(stderr,
                    "%s: volume_literal_mismatch volume=%u count=%zu tick=%llu value=%d\n",
                    case_name, (unsigned)volume, level_count,
                    level_count == 0u ? 0u : (unsigned long long)level_sample.guest_tick,
                    level_count == 0u ? 0 : (int)level_sample.value);
            valid = 0;
        }
    }

    /* AA bit 5 clear selects low rate: shift at 364, 728, ... */
    av_guest_program low_rate;
    memset(&low_rate, 0, sizeof(low_rate));
    setup_audio_guest(&low_rate, 0u, 0u, 1u, 0x8Fu);
    if (!expect(case_name, create_guest_machine(&low_rate, &machine),
                "low-rate guest must create")) return 1;
    oddytwo_audio_sample low_samples[5];
    size_t low_count = 0u;
    static const uint64_t low_ticks[5] = {91u, 182u, 273u, 364u, 455u};
    if (oddytwo_machine_run_until(machine, 363u, 363u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 363u ||
        oddytwo_machine_read_audio(machine, low_samples, 5u, &low_count) !=
            ODDYTWO_STATUS_OK || low_count != 3u) {
        valid &= expect(case_name, 0, "tick 363 must contain exactly three low-rate records");
    }
    for (size_t index = 0u; index < 3u; ++index) {
        if (low_samples[index].guest_tick != low_ticks[index] ||
            low_samples[index].value != 0) valid = 0;
    }
    if (oddytwo_machine_run_until(machine, 364u, 1u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 1u ||
        oddytwo_machine_read_audio(machine, low_samples, 1u, &low_count) !=
            ODDYTWO_STATUS_OK || low_count != 1u || low_samples[0].sequence != 4u ||
        low_samples[0].guest_tick != 364u || low_samples[0].value != 32767) {
        valid &= expect(case_name, 0, "fourth low-rate shift must occur at tick 364");
    }
    if (oddytwo_machine_run_until(machine, 455u, 91u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 91u ||
        oddytwo_machine_read_audio(machine, low_samples, 1u, &low_count) !=
            ODDYTWO_STATUS_OK || low_count != 1u || low_samples[0].sequence != 5u ||
        low_samples[0].guest_tick != 455u || low_samples[0].value != 32767) {
        valid &= expect(case_name, 0, "low-rate samples must hold the previous shifted bit");
    }
    if (oddytwo_machine_run_until(machine, 456u, 1u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 1u ||
        oddytwo_machine_read_audio(machine, NULL, 0u, &low_count) != ODDYTWO_STATUS_NO_DATA ||
        low_count != 0u) {
        valid &= expect(case_name, 0, "tick 456 must not add a low-rate sample");
    }
    oddytwo_machine_destroy(machine);

    /* Rate changes keep the global four-opportunity phase established at tick zero. */
    av_guest_program rate_switch;
    memset(&rate_switch, 0, sizeof(rate_switch));
    setup_audio_guest(&rate_switch, 0u, 0u, 1u, 0xAFu);
    delay_to_register_write(&rate_switch, 100u, 0xAAu, 0x8Fu);
    oddytwo_audio_sample switched_samples[5];
    size_t switched_count = 0u;
    if (!collect_audio_guest(case_name, &rate_switch, 455u, switched_samples, 5u,
                             &switched_count, NULL) || switched_count != 5u ||
        switched_samples[0].guest_tick != 91u || switched_samples[0].value != 32767 ||
        switched_samples[1].guest_tick != 182u || switched_samples[1].value != 32767 ||
        switched_samples[2].guest_tick != 273u || switched_samples[2].value != 32767 ||
        switched_samples[3].guest_tick != 364u || switched_samples[3].value != 0 ||
        switched_samples[4].guest_tick != 455u || switched_samples[4].value != 0) {
        valid &= expect(case_name, 0,
                        "high-to-low switch at tick 100 must shift on global opportunity four at tick 364");
    }

    /* Disabled shifts continue; bit 6 is ignored when output is re-enabled. */
    av_guest_program disabled;
    memset(&disabled, 0, sizeof(disabled));
    setup_audio_guest(&disabled, 0u, 0u, 0x03u, 0x6Fu);
    delay_to_register_write(&disabled, 200u, 0xAAu, 0xEFu);
    oddytwo_audio_sample resumed[3];
    size_t resumed_count = 0u;
    if (!collect_audio_guest(case_name, &disabled, 273u, resumed, 3u,
                             &resumed_count, NULL) || resumed_count != 3u ||
        resumed[0].guest_tick != 91u || resumed[0].value != 0 ||
        resumed[1].guest_tick != 182u || resumed[1].value != 0 ||
        resumed[2].guest_tick != 273u || resumed[2].value != 0) {
        valid &= expect(case_name, 0,
                        "disabled tone must shift twice before enable and retain valid zero samples");
    }

    /* Seed bit 0 is one, so the first noise sample is audible. */
    av_guest_program noise;
    memset(&noise, 0, sizeof(noise));
    setup_audio_guest(&noise, 0u, 0u, 1u, 0xBFu);
    oddytwo_audio_sample audible;
    size_t audible_count = 0u;
    if (!collect_audio_guest(case_name, &noise, 91u, &audible, 1u,
                             &audible_count, NULL) || audible_count != 1u ||
        audible.guest_tick != 91u || audible.value != 32767) {
        valid &= expect(case_name, 0, "noise mode must emit an audible first sample");
    }

    /* Replacing the low byte retains the other two byte latches. */
    av_guest_program reload;
    memset(&reload, 0, sizeof(reload));
    setup_audio_guest(&reload, 0x01u, 0x02u, 0x03u, 0xAFu);
    delay_to_register_write(&reload, 100u, 0xA9u, 0x00u);
    oddytwo_audio_sample reload_samples[26];
    size_t reload_count = 0u;
    if (!collect_audio_guest(case_name, &reload, 2366u, reload_samples, 26u,
                             &reload_count, NULL) || reload_count != 26u ||
        reload_samples[0].guest_tick != 91u || reload_samples[0].value != 32767 ||
        reload_samples[1].guest_tick != 182u || reload_samples[1].value != 0 ||
        reload_samples[9].guest_tick != 910u || reload_samples[9].value != 32767 ||
        reload_samples[16].guest_tick != 1547u || reload_samples[16].value != 32767 ||
        reload_samples[24].guest_tick != 2275u || reload_samples[24].value != 32767 ||
        reload_samples[25].guest_tick != 2366u || reload_samples[25].value != 0) {
        valid &= expect(case_name, 0,
                        "A9 reload must replace only A9 and retain A8/A7 pattern bits");
    }

    /* After first rotation: 808101h; replace A9 with00h =>808100h. */
    valid &= expect_reload_bits(case_name, reload_samples, reload_count,
                                "10000000010000001000000010");
    av_guest_program reload_a8;
    memset(&reload_a8, 0, sizeof(reload_a8));
    setup_audio_guest(&reload_a8, 0x01u, 0x02u, 0x01u, 0xAFu);
    delay_to_register_write(&reload_a8, 100u, 0xA8u, 0x04u);
    oddytwo_audio_sample reload_a8_samples[26];
    size_t reload_a8_count = 0u;
    if (!collect_audio_guest(case_name, &reload_a8, 2366u, reload_a8_samples, 26u,
                             &reload_a8_count, NULL) || reload_a8_count != 26u ||
        reload_a8_samples[0].guest_tick != 91u || reload_a8_samples[0].value != 32767 ||
        reload_a8_samples[1].guest_tick != 182u || reload_a8_samples[1].value != 0 ||
        reload_a8_samples[11].guest_tick != 1092u || reload_a8_samples[11].value != 32767 ||
        reload_a8_samples[12].guest_tick != 1183u || reload_a8_samples[12].value != 0 ||
        reload_a8_samples[24].guest_tick != 2275u || reload_a8_samples[24].value != 32767 ||
        reload_a8_samples[25].guest_tick != 2366u || reload_a8_samples[25].value != 0) {
        valid &= expect(case_name, 0,
                        "A8 reload must retain A9 and replace only the selected middle byte");
    }

    /* 010201h rotates to808100h; A8=04h =>800400h. */
    valid &= expect_reload_bits(case_name, reload_a8_samples, reload_a8_count,
                                "10000000000100000000000010");
    av_guest_program reload_a7;
    memset(&reload_a7, 0, sizeof(reload_a7));
    setup_audio_guest(&reload_a7, 0u, 0x01u, 0x01u, 0xAFu);
    delay_to_register_write(&reload_a7, 100u, 0xA7u, 0x02u);
    oddytwo_audio_sample reload_a7_samples[26];
    size_t reload_a7_count = 0u;
    if (!collect_audio_guest(case_name, &reload_a7, 2366u, reload_a7_samples, 26u,
                             &reload_a7_count, NULL) || reload_a7_count != 26u ||
        reload_a7_samples[0].guest_tick != 91u || reload_a7_samples[0].value != 32767 ||
        reload_a7_samples[1].guest_tick != 182u || reload_a7_samples[1].value != 0 ||
        reload_a7_samples[8].guest_tick != 819u || reload_a7_samples[8].value != 32767 ||
        reload_a7_samples[16].guest_tick != 1547u || reload_a7_samples[16].value != 0 ||
        reload_a7_samples[18].guest_tick != 1729u || reload_a7_samples[18].value != 32767 ||
        reload_a7_samples[24].guest_tick != 2275u || reload_a7_samples[24].value != 0) {
        valid &= expect(case_name, 0,
                        "A7 reload must retain A8/A9 and replace only the high byte");
    }
    /* 000101h rotates to800080h; A7=02h =>020080h. */
    valid &= expect_reload_bits(case_name, reload_a7_samples, reload_a7_count,
                                "10000000100000000010000000");

    valid &= expect_noise_vectors();
    valid &= expect_noise_volume();
    valid &= expect_noise_sound_irq();
    valid &= expect_noise_restore(
        "guest_audio_pattern noise restore high rate", 0xBFu, 1865u, 20u,
        "110101000011100101010011000100110011000101110101");
    valid &= expect_noise_restore(
        "guest_audio_pattern noise restore low rate", 0x9Fu, 2300u, 25u,
        "000111111110000111100001111000000000000000011111");
    return valid ? 0 : 1;
}

static void build_sound_service_shim(uint8_t shim[ODDYTWO_SHIM_BYTES])
{
    memset(shim, 0, ODDYTWO_SHIM_BYTES);
    shim[0] = 0x84u;
    shim[1] = 0x00u;
    shim[3] = 0x04u;
    shim[4] = 0x40u;
    shim[0x40u] = 0x15u; /* DIS I: return once, leaving the device level asserted. */
    shim[0x41u] = 0xB8u;
    shim[0x42u] = 0x21u;
    shim[0x43u] = 0xF0u;
    shim[0x44u] = 0x17u;
    shim[0x45u] = 0xB8u;
    shim[0x46u] = 0x21u;
    shim[0x47u] = 0xA0u;
    shim[0x48u] = 0x93u; /* RETR does not read or acknowledge A1. */
}

static void build_sound_timer_priority_shim(uint8_t shim[ODDYTWO_SHIM_BYTES])
{
    memset(shim, 0, ODDYTWO_SHIM_BYTES);
    shim[0] = 0x84u;
    shim[1] = 0x00u;
    shim[3] = 0x04u;
    shim[4] = 0x40u;
    shim[7] = 0x04u;
    shim[8] = 0x60u;

    /* External VDC handler snapshots and acknowledges A1, then leaves a marker. */
    shim[0x40u] = 0xB8u; shim[0x41u] = 0xA1u;
    shim[0x42u] = 0x80u;
    shim[0x43u] = 0xB8u; shim[0x44u] = 0x22u;
    shim[0x45u] = 0xA0u;
    shim[0x46u] = 0xB8u; shim[0x47u] = 0x30u;
    shim[0x48u] = 0x23u; shim[0x49u] = 0x5Au;
    shim[0x4Au] = 0xB8u; shim[0x4Bu] = 0x30u;
    shim[0x4Cu] = 0xA0u;
    shim[0x4Du] = 0x93u;

    /* Timer handler copies the external marker before leaving its own marker. */
    shim[0x60u] = 0xB8u; shim[0x61u] = 0x30u;
    shim[0x62u] = 0xF0u;
    shim[0x63u] = 0xB8u; shim[0x64u] = 0x32u;
    shim[0x65u] = 0xA0u;
    shim[0x66u] = 0xB8u; shim[0x67u] = 0x31u;
    shim[0x68u] = 0x23u; shim[0x69u] = 0x71u;
    shim[0x6Au] = 0xB8u; shim[0x6Bu] = 0x31u;
    shim[0x6Cu] = 0xA0u;
    shim[0x6Du] = 0x93u;
}

static void begin_sound_service_guest(av_guest_program *program,
                                     uint8_t device_control)
{
    setup_audio_guest(program, 0u, 0u, 0x01u, 0xAFu);
    write_vdc(program, 0xA0u, device_control);
}

static void append_sound_service_guest_loop(av_guest_program *program)
{
    uint8_t loop_address = (uint8_t)(7u + program->count);
    size_t interrupt_branch_operand = program->count + 1u;
    emit_immediate(program, 0x86u, 0u, 2u); /* JNI to the A1 acknowledgement path. */
    emit_immediate(program, 0x84u, loop_address, 2u);
    uint8_t acknowledge_address = (uint8_t)(7u + program->count);
    program->bytes[interrupt_branch_operand] = acknowledge_address;
    read_vdc_to_ram(program, 0xA1u, 0x22u);
    read_vdc_to_ram(program, 0xA2u, 0x23u);
    emit_one(program, 0x05u, 1u); /* Re-enable only after the explicit A1 read. */
    emit_immediate(program, 0x84u, loop_address, 2u);
}

static void build_sound_service_guest(av_guest_program *program)
{
    static const uint8_t collision_shape[8] = {
        0x80u, 0u, 0u, 0u, 0u, 0u, 0u, 0u
    };
    begin_sound_service_guest(program, 0x24u);
    write_vdc(program, 0xA2u, 0x03u);
    write_sprite(program, 0u, 24u, 8u, 0x08u, collision_shape);
    write_sprite(program, 1u, 24u, 8u, 0x10u, collision_shape);
    emit_one(program, 0x05u, 1u); /* EN I */
    append_sound_service_guest_loop(program);
}

static int read_guest_ram(const char *case_name, oddytwo_machine *machine,
                          uint8_t ram[ODDYTWO_RAM_BYTES])
{
    size_t capacity = ODDYTWO_RAM_BYTES;
    int valid = oddytwo_machine_read_ram(machine, ram, &capacity) ==
                    ODDYTWO_STATUS_OK && capacity == ODDYTWO_RAM_BYTES;
    if (!valid) fprintf(stderr, "%s: guest_ram_read_failed\n", case_name);
    return valid;
}

static int advance_irq_guest(const char *case_name, oddytwo_machine *machine,
                             uint64_t target, uint64_t work)
{
    oddytwo_run_result run;
    if (oddytwo_machine_run_until(machine, target, work, &run) != ODDYTWO_STATUS_OK ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED ||
        run.guest_ticks != work) {
        fprintf(stderr,
                "%s: irq_timeline_mismatch target=%llu delta=%llu stop=%u\n",
                case_name, (unsigned long long)target,
                (unsigned long long)run.guest_ticks, (unsigned)run.stop_reason);
        return 0;
    }
    return 1;
}

static int expect_service_ram(const char *case_name, oddytwo_machine *machine,
                              uint64_t target, uint8_t expected_count,
                              uint8_t expected_status)
{
    uint8_t ram[ODDYTWO_RAM_BYTES];
    if (!read_guest_ram(case_name, machine, ram)) return 0;
    if (ram[0x21u] == expected_count && ram[0x22u] == expected_status) return 1;
    fprintf(stderr,
            "%s: service_ram_mismatch target=%llu count expected=%u actual=%u status expected=%02Xh actual=%02Xh\n",
            case_name, (unsigned long long)target, (unsigned)expected_count,
            (unsigned)ram[0x21u], (unsigned)expected_status, (unsigned)ram[0x22u]);
    return 0;
}

static int service_checkpoint(const char *case_name, oddytwo_machine *machine,
                              uint64_t target, uint64_t work,
                              uint8_t expected_count, uint8_t expected_status)
{
    return advance_irq_guest(case_name, machine, target, work) &&
           expect_service_ram(case_name, machine, target, expected_count,
                              expected_status);
}

static int case_guest_sound_service_irq(void)
{
    const char *case_name = "guest_sound_service_irq";
    av_guest_program program;
    memset(&program, 0, sizeof(program));
    build_sound_service_guest(&program);
    uint8_t shim[ODDYTWO_SHIM_BYTES];
    build_sound_service_shim(shim);
    uint8_t ram[ODDYTWO_RAM_BYTES];
    oddytwo_machine *machine = NULL;
    if (!create_guest_machine_with_shim(&program, shim, &machine)) {
        fprintf(stderr, "%s: guest_machine_create_failed\n", case_name);
        return 1;
    }

    int valid = advance_irq_guest(case_name, machine, 2183u, 2183u);
    valid &= expect_service_ram(case_name, machine, 2183u, 0u, 0u);
    valid &= advance_irq_guest(case_name, machine, 2184u, 1u);
    valid &= expect_service_ram(case_name, machine, 2184u, 0u, 0u);
    valid &= advance_irq_guest(case_name, machine, 2186u, 2u);
    valid &= expect_service_ram(case_name, machine, 2186u, 0u, 0u);
    valid &= advance_irq_guest(case_name, machine, 2220u, 34u);
    valid &= expect_service_ram(case_name, machine, 2220u, 1u, 0x06u);
    valid &= read_guest_ram(case_name, machine, ram) && ram[0x23u] == 0x03u;

    valid &= advance_irq_guest(case_name, machine, 4367u, 2147u);
    valid &= expect_service_ram(case_name, machine, 4367u, 1u, 0x06u);
    valid &= advance_irq_guest(case_name, machine, 4368u, 1u);
    valid &= expect_service_ram(case_name, machine, 4368u, 1u, 0x06u);
    valid &= read_guest_ram(case_name, machine, ram) && ram[0x23u] == 0x03u;
    valid &= advance_irq_guest(case_name, machine, 4420u, 52u);
    valid &= expect_service_ram(case_name, machine, 4420u, 2u, 0x07u);
    valid &= read_guest_ram(case_name, machine, ram) && ram[0x23u] == 0u;
    oddytwo_machine_destroy(machine);

    /* A disabled service counter still reaches 23, so enabling before shift 24 works. */
    av_guest_program enable_at_23;
    memset(&enable_at_23, 0, sizeof(enable_at_23));
    begin_sound_service_guest(&enable_at_23, 0u);
    emit_one(&enable_at_23, 0x05u, 1u);
    delay_to_register_write(&enable_at_23, 2100u, 0xA0u, 0x04u);
    append_sound_service_guest_loop(&enable_at_23);
    if (!create_guest_machine_with_shim(&enable_at_23, shim, &machine)) return 1;
    valid &= service_checkpoint(case_name, machine, 2093u, 2093u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 2184u, 91u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 2220u, 36u, 1u, 0x07u);
    oddytwo_machine_destroy(machine);

    /* Enabling just after a missed wrap does not request service retroactively. */
    av_guest_program enable_after_wrap;
    memset(&enable_after_wrap, 0, sizeof(enable_after_wrap));
    begin_sound_service_guest(&enable_after_wrap, 0u);
    emit_one(&enable_after_wrap, 0x05u, 1u);
    delay_to_register_write(&enable_after_wrap, 2200u, 0xA0u, 0x04u);
    append_sound_service_guest_loop(&enable_after_wrap);
    if (!create_guest_machine_with_shim(&enable_after_wrap, shim, &machine)) return 1;
    valid &= service_checkpoint(case_name, machine, 2184u, 2184u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 2200u, 16u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 4367u, 2167u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 4368u, 1u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 4420u, 52u, 1u, 0x07u);
    oddytwo_machine_destroy(machine);

    /* A byte reload at count 23 restarts the modulo-24 count, not the global cadence. */
    av_guest_program reload_count;
    memset(&reload_count, 0, sizeof(reload_count));
    begin_sound_service_guest(&reload_count, 0x04u);
    emit_one(&reload_count, 0x05u, 1u);
    delay_to_register_write(&reload_count, 2100u, 0xA7u, 0x02u);
    append_sound_service_guest_loop(&reload_count);
    if (!create_guest_machine_with_shim(&reload_count, shim, &machine)) return 1;
    valid &= service_checkpoint(case_name, machine, 2184u, 2184u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 4276u, 2092u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 4277u, 1u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 4320u, 43u, 1u, 0x07u);
    oddytwo_machine_destroy(machine);

    /* AA rate changes preserve count and global phase; the next opportunity wraps. */
    av_guest_program control_change;
    memset(&control_change, 0, sizeof(control_change));
    begin_sound_service_guest(&control_change, 0x04u);
    emit_one(&control_change, 0x05u, 1u);
    delay_to_register_write(&control_change, 2100u, 0xAAu, 0x8Fu);
    append_sound_service_guest_loop(&control_change);
    if (!create_guest_machine_with_shim(&control_change, shim, &machine)) return 1;
    valid &= service_checkpoint(case_name, machine, 2183u, 2183u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 2184u, 1u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 2220u, 36u, 1u, 0x07u);
    oddytwo_machine_destroy(machine);

    /* A pending request survives a byte reload while CPU acceptance is disabled. */
    av_guest_program pending_reload;
    memset(&pending_reload, 0, sizeof(pending_reload));
    begin_sound_service_guest(&pending_reload, 0x04u);
    delay_to_register_write(&pending_reload, 2200u, 0xA7u, 0x02u);
    emit_delay(&pending_reload, 8u); /* MOVX write ends at 2202; EN I dispatches at 2210. */
    emit_one(&pending_reload, 0x05u, 1u);
    emit_immediate(&pending_reload, 0x23u, 0xA5u, 2u);
    emit_immediate(&pending_reload, 0xB8u, 0x24u, 2u);
    emit_one(&pending_reload, 0xA0u, 1u);
    append_sound_service_guest_loop(&pending_reload);
    if (!create_guest_machine_with_shim(&pending_reload, shim, &machine)) return 1;
    valid &= service_checkpoint(case_name, machine, 2184u, 2184u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 2210u, 26u, 0u, 0u);
    valid &= service_checkpoint(case_name, machine, 2250u, 40u, 1u, 0x06u);
    if (read_guest_ram(case_name, machine, ram) && ram[0x24u] != 0xA5u) {
        fprintf(stderr, "%s: delayed_enable_marker expected=A5h actual=%02Xh\n",
                case_name, (unsigned)ram[0x24u]);
        valid = 0;
    }
    oddytwo_machine_destroy(machine);

    /* The VDC external request wins over a timer overflow on the same guest tick. */
    av_guest_program priority;
    memset(&priority, 0, sizeof(priority));
    begin_sound_service_guest(&priority, 0x04u);
    emit_immediate(&priority, 0x23u, 0xFEu, 2u);
    emit_one(&priority, 0x62u, 1u); /* MOV T,A */
    emit_one(&priority, 0x05u, 1u); /* EN I */
    uint64_t start_dispatch = 9u + priority.cycles;
    if (start_dispatch > 2120u) priority.overflow = 1;
    else emit_delay(&priority, (uint32_t)(2120u - start_dispatch));
    emit_one(&priority, 0x55u, 1u); /* STRT T: 64 timer ticks to overflow at 2184. */
    emit_one(&priority, 0x25u, 1u); /* EN TCNTI */
    uint8_t priority_loop = (uint8_t)(7u + priority.count);
    emit_immediate(&priority, 0x84u, priority_loop, 2u);
    uint8_t priority_shim[ODDYTWO_SHIM_BYTES];
    build_sound_timer_priority_shim(priority_shim);
    if (!create_guest_machine_with_shim(&priority, priority_shim, &machine)) {
        fprintf(stderr, "%s: priority_guest_machine_create_failed\n", case_name);
        return 1;
    }
    valid &= advance_irq_guest(case_name, machine, 2183u, 2183u);
    valid &= read_guest_ram(case_name, machine, ram) && ram[0x30u] == 0u && ram[0x31u] == 0u;
    valid &= advance_irq_guest(case_name, machine, 2184u, 1u);
    valid &= read_guest_ram(case_name, machine, ram) && ram[0x30u] == 0u && ram[0x31u] == 0u;
    valid &= advance_irq_guest(case_name, machine, 2260u, 76u);
    if (!read_guest_ram(case_name, machine, ram) || ram[0x22u] != 0x06u ||
        ram[0x30u] != 0x5Au || ram[0x31u] != 0x71u || ram[0x32u] != 0x5Au) {
        fprintf(stderr,
                "%s: external_over_timer_mismatch status=%02X marker=%02X timer=%02X observed=%02X\n",
                case_name, (unsigned)ram[0x22u], (unsigned)ram[0x30u],
                (unsigned)ram[0x31u], (unsigned)ram[0x32u]);
        valid = 0;
    }
    oddytwo_machine_destroy(machine);

    if (!valid) {
        fprintf(stderr,
                "%s: literal_service_mismatch expected count=1/status=06h after tick 2220 and count=2/status=07h after tick 4420\n",
                case_name);
        return 1;
    }
    return 0;
}

#ifdef ODDYTWO_COLLISION_FIRMWARE_PATH
static int read_collision_firmware(const char *case_name,
                                   uint8_t out_firmware[ODDYTWO_SHIM_BYTES])
{
    FILE *file = fopen(ODDYTWO_COLLISION_FIRMWARE_PATH, "rb");
    if (file == NULL) {
        fprintf(stderr, "%s: firmware_open_failed path=%s\n", case_name,
                ODDYTWO_COLLISION_FIRMWARE_PATH);
        return 0;
    }
    uint8_t bytes[ODDYTWO_SHIM_BYTES + 1u];
    size_t count = fread(bytes, 1u, sizeof(bytes), file);
    int extra = fgetc(file);
    fclose(file);
    if (count != ODDYTWO_SHIM_BYTES || extra != EOF) {
        fprintf(stderr, "%s: firmware_extent_mismatch expected=%u observed=%zu\n",
                case_name, (unsigned)ODDYTWO_SHIM_BYTES, count);
        return 0;
    }
    memcpy(out_firmware, bytes, ODDYTWO_SHIM_BYTES);
    return 1;
}

static int create_collision_firmware_machine(
    const uint8_t *firmware, const uint8_t *cartridge, oddytwo_machine **out_machine)
{
    oddytwo_machine_config config;
    memset(&config, 0, sizeof(config));
    config.profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ;
    config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_COLLISION_FIRMWARE;
    config.cartridge_route_id = ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE;
    config.shim.data = firmware;
    config.shim.size = ODDYTWO_SHIM_BYTES;
    config.cartridge.data = cartridge;
    config.cartridge.size = ODDYTWO_CARTRIDGE_BYTES;
    static const uint8_t shim_label[] = "collision tune firmware";
    static const uint8_t cartridge_label[] = "collision tune cartridge";
    config.shim_label = shim_label;
    config.shim_label_size = sizeof(shim_label) - 1u;
    config.cartridge_label = cartridge_label;
    config.cartridge_label_size = sizeof(cartridge_label) - 1u;

    static const uint8_t character_table[ODDYTWO_CHARACTER_BYTES] = {0};
    oddytwo_character_descriptor characters;
    memset(&characters, 0, sizeof(characters));
    characters.route_id = ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE;
    characters.table.data = character_table;
    characters.table.size = ODDYTWO_CHARACTER_BYTES;
    return oddytwo_machine_create_with_characters(&config, &characters, out_machine) ==
               ODDYTWO_STATUS_OK &&
           *out_machine != NULL;
}

/* The authored record and parser live at page-0 0077h-0096h. The test-local
 * controls locate the exact 32-byte record, assert the preimage, and patch a
 * copy; a missing or duplicate record fails closed. */
#define TUNE_RECORD_BYTES 32u
#define TUNE_TONE_WRITE_OFFSET 126u
#define TUNE_SILENCE_WRITE_OFFSET 97u
#define TUNE_STOP_WRITE_OFFSET 92u
#define TUNE_QUALIFIED_TARGET_TICK 101465u
#define TUNE_QUALIFIED_SAMPLES 1115u
#define TUNE_CONTROL_TARGET_TICK 95459u
#define TUNE_CONTROL_SAMPLES 1049u
#define TUNE_WARM_RESET_TICK 30000u
#define TUNE_WARM_RESET_CLEAR_OFFSET 130u
#define TUNE_WARM_RESET_ASSERT_OFFSET 140u
#define TUNE_WARM_RESET_END_OFFSET 220u
#define TUNE_WARM_RESET_SAMPLES 400u
#define TUNE_HELD_FIRE_TARGET_TICK 191100u
#define TUNE_HELD_FIRE_SAMPLES 2100u
#define TUNE_HELD_FIRE_REPEAT_OFFSET 1052u
#define TUNE_HELD_FIRE_REPEAT_TICK_SHIFT 95732u
#define TUNE_HELD_FIRE_FIRST_STOP_TICK 95400u
#define TUNE_HELD_FIRE_RESTART_TICK 96000u
#define TUNE_HELD_FIRE_STOP_SETTLE_TICK 191120u

typedef struct tune_write {
    unsigned frame;
    unsigned offset;
    uint32_t tone_word;
    uint8_t control;
    int tone;
} tune_write;

typedef struct tune_literal {
    uint64_t sequence;
    uint64_t tick;
    int16_t value;
} tune_literal;

static const uint8_t qualified_tune_record[TUNE_RECORD_BYTES] = {
    0x82u, 0x00u, 0x00u, 0x01u, 0x8Fu,
    0x83u, 0x00u, 0x10u, 0x01u, 0x8Au,
    0x82u, 0x01u, 0x01u, 0x01u, 0x8Fu,
    0x82u, 0x04u, 0x10u, 0x41u, 0x8Au,
    0x21u,
    0x82u, 0x11u, 0x11u, 0x11u, 0x8Fu,
    0x83u, 0x24u, 0x92u, 0x49u, 0x8Au,
    0x00u
};

static const uint8_t wrong_tune_record[TUNE_RECORD_BYTES] = {
    0x82u, 0x24u, 0x92u, 0x49u, 0x8Fu,
    0x83u, 0x11u, 0x11u, 0x11u, 0x8Au,
    0x82u, 0x04u, 0x10u, 0x41u, 0x8Fu,
    0x82u, 0x01u, 0x01u, 0x01u, 0x8Au,
    0x21u,
    0x82u, 0x00u, 0x10u, 0x01u, 0x8Fu,
    0x83u, 0x00u, 0x00u, 0x01u, 0x8Au,
    0x00u
};

static const uint8_t sound_disabled_tune_record[TUNE_RECORD_BYTES] = {
    0x82u, 0x00u, 0x00u, 0x01u, 0x0Fu,
    0x83u, 0x00u, 0x10u, 0x01u, 0x0Au,
    0x82u, 0x01u, 0x01u, 0x01u, 0x0Fu,
    0x82u, 0x04u, 0x10u, 0x41u, 0x0Au,
    0x21u,
    0x82u, 0x11u, 0x11u, 0x11u, 0x0Fu,
    0x83u, 0x24u, 0x92u, 0x49u, 0x0Au,
    0x00u
};

/* The write tick is the frame IRQ assertion plus the parser latency. A tone
 * write replaces the 24-bit ring and the AA byte; silence and stop write AA=0.
 * Neither resets shifted_bit or the low-rate phase. */
static const tune_write qualified_tune_writes[] = {
    {0u, TUNE_TONE_WRITE_OFFSET, 0x000001u, 0x8Fu, 1},
    {2u, TUNE_TONE_WRITE_OFFSET, 0x001001u, 0x8Au, 1},
    {5u, TUNE_TONE_WRITE_OFFSET, 0x010101u, 0x8Fu, 1},
    {7u, TUNE_TONE_WRITE_OFFSET, 0x041041u, 0x8Au, 1},
    {9u, TUNE_SILENCE_WRITE_OFFSET, 0u, 0u, 0},
    {10u, TUNE_TONE_WRITE_OFFSET, 0x111111u, 0x8Fu, 1},
    {12u, TUNE_TONE_WRITE_OFFSET, 0x249249u, 0x8Au, 1},
    {15u, TUNE_STOP_WRITE_OFFSET, 0u, 0u, 0}
};

static const tune_write wrong_tune_writes[] = {
    {0u, TUNE_TONE_WRITE_OFFSET, 0x249249u, 0x8Fu, 1},
    {2u, TUNE_TONE_WRITE_OFFSET, 0x111111u, 0x8Au, 1},
    {5u, TUNE_TONE_WRITE_OFFSET, 0x041041u, 0x8Fu, 1},
    {7u, TUNE_TONE_WRITE_OFFSET, 0x010101u, 0x8Au, 1},
    {9u, TUNE_SILENCE_WRITE_OFFSET, 0u, 0u, 0},
    {10u, TUNE_TONE_WRITE_OFFSET, 0x001001u, 0x8Fu, 1},
    {12u, TUNE_TONE_WRITE_OFFSET, 0x000001u, 0x8Au, 1},
    {15u, TUNE_STOP_WRITE_OFFSET, 0u, 0u, 0}
};

/* Nonzero-run starts derived from the authored score. Sequence 392 continues
 * the run started at 391 and sequence 524 continues 523. */
static const tune_literal qualified_tune_literals[] = {
    {64u, 5824u, 32767},   {160u, 14560u, 32767},
    {196u, 17836u, 21844}, {244u, 22204u, 21844},
    {292u, 26572u, 21844}, {340u, 30940u, 21844},
    {388u, 35308u, 21844}, {391u, 35581u, 32767},
    {424u, 38584u, 32767}, {456u, 41496u, 32767},
    {488u, 44408u, 32767}, {520u, 47320u, 32767},
    {523u, 47593u, 21844}, {548u, 49868u, 21844},
    {572u, 52052u, 21844}, {596u, 54236u, 21844},
    {620u, 56420u, 21844}, {644u, 58604u, 21844},
    {720u, 65520u, 32767}, {736u, 66976u, 32767},
    {752u, 68432u, 32767}, {768u, 69888u, 32767},
    {784u, 71344u, 32767}, {800u, 72800u, 32767},
    {816u, 74256u, 32767}, {832u, 75712u, 32767},
    {848u, 77168u, 32767}, {852u, 77532u, 21844},
    {864u, 78624u, 21844}, {876u, 79716u, 21844},
    {888u, 80808u, 21844}, {900u, 81900u, 21844},
    {912u, 82992u, 21844}, {924u, 84084u, 21844},
    {936u, 85176u, 21844}, {948u, 86268u, 21844},
    {960u, 87360u, 21844}, {972u, 88452u, 21844},
    {984u, 89544u, 21844}, {996u, 90636u, 21844},
    {1008u, 91728u, 21844}, {1020u, 92820u, 21844},
    {1032u, 93912u, 21844}, {1044u, 95004u, 21844}
};

static const tune_literal wrong_tune_literals[] = {
    {64u, 5824u, 32767},   {76u, 6916u, 32767},
    {88u, 8008u, 32767},   {100u, 9100u, 32767},
    {112u, 10192u, 32767}, {124u, 11284u, 32767},
    {136u, 12376u, 32767}, {148u, 13468u, 32767},
    {160u, 14560u, 32767}, {172u, 15652u, 32767},
    {184u, 16744u, 32767}, {196u, 17836u, 21844},
    {212u, 19292u, 21844}, {228u, 20748u, 21844},
    {244u, 22204u, 21844}, {260u, 23660u, 21844},
    {276u, 25116u, 21844}, {292u, 26572u, 21844},
    {308u, 28028u, 21844}, {324u, 29484u, 21844},
    {340u, 30940u, 21844}, {356u, 32396u, 21844},
    {372u, 33852u, 21844}, {388u, 35308u, 21844},
    {391u, 35581u, 32767}, {416u, 37856u, 32767},
    {440u, 40040u, 32767}, {464u, 42224u, 32767},
    {488u, 44408u, 32767}, {512u, 46592u, 32767},
    {524u, 47684u, 21844}, {556u, 50596u, 21844},
    {588u, 53508u, 21844}, {620u, 56420u, 21844},
    {652u, 59332u, 21844}, {720u, 65520u, 32767},
    {768u, 69888u, 32767}, {816u, 74256u, 32767},
    {852u, 77532u, 21844}, {948u, 86268u, 21844},
    {1044u, 95004u, 21844}
};

static uint64_t frame_irq_tick(unsigned frame)
{
    return ((uint64_t)frame * 119665u + 110475u + 19u) / 20u;
}

static int16_t tune_value(uint8_t volume)
{
    return (int16_t)(((unsigned)volume * 32767u) / 15u);
}

/* Stateful simulation of the VDC's published samples. It never calls
 * src/vdc8244.c and never reads the machine's audio queue. out is indexed by
 * sequence, so out[1] is sample 1 and out[0] is unused.
 *
 * The core dispatches a guest write before the VDC publishes the sample for
 * the same guest tick, so a write exactly on a sample tick is visible in that
 * sample. This model applies writes with strict '<'. Requiring that no
 * authored write lands on a sample boundary keeps both orderings in agreement
 * and preserves the derived literal tables.
 *
 * A tone command is modeled atomically at the AA write, but the parser issues
 * four MOVX writes 9 ticks apart: A7, A8 and A9 update the ring at
 * write_tick-27, -18 and -9 before AA updates the control at write_tick. A
 * shift-opportunity sample inside that span would shift a partially updated
 * ring in the core while this model shifts the old ring, so reject it rather
 * than let the oracle silently disagree. Samples strictly before the span and
 * at the AA tick itself are already covered by the boundary check above. */
static int expected_tune_samples(const tune_write *writes, size_t write_count,
                                 size_t target, int16_t *out)
{
    for (size_t index = 0u; index < write_count; ++index) {
        uint64_t write_tick =
            frame_irq_tick(writes[index].frame) + writes[index].offset;
        if (write_tick % ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS == 0u) {
            fprintf(stderr,
                    "guest_fire_tune: tune_write_on_sample_boundary index=%zu tick=%llu\n",
                    index, (unsigned long long)write_tick);
            return 0;
        }
        if (writes[index].tone != 0) {
            /* A7/A8/A9 land at write_tick-27/-18/-9; see the comment above. */
            for (uint64_t tick = write_tick - 27u; tick < write_tick; ++tick) {
                if (tick % ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS != 0u) {
                    continue;
                }
                uint64_t sample = tick / ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS;
                if (((sample - 1u) % 4u) == 3u) {
                    fprintf(stderr,
                            "guest_fire_tune: tune_write_span_on_shift_sample"
                            " index=%zu tick=%llu\n",
                            index, (unsigned long long)tick);
                    return 0;
                }
            }
        }
    }
    uint32_t tone_shift = 0u;
    uint8_t shifted_bit = 0u;
    uint8_t sound_control = 0u;
    uint8_t low_rate_phase = 0u;
    size_t next_write = 0u;
    for (size_t sample = 1u; sample <= target; ++sample) {
        uint64_t tick = (uint64_t)sample * ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS;
        while (next_write < write_count &&
               frame_irq_tick(writes[next_write].frame) + writes[next_write].offset < tick) {
            if (writes[next_write].tone != 0) {
                tone_shift = writes[next_write].tone_word & 0x00FFFFFFu;
            }
            sound_control = writes[next_write].control;
            ++next_write;
        }
        uint8_t opportunity_phase = low_rate_phase;
        low_rate_phase = (uint8_t)((opportunity_phase + 1u) & 3u);
        if ((sound_control & 0x20u) != 0u || opportunity_phase == 3u) {
            shifted_bit = (uint8_t)(tone_shift & 1u);
            tone_shift =
                ((tone_shift >> 1) | ((uint32_t)shifted_bit << 23)) & 0x00FFFFFFu;
        }
        int16_t value = 0;
        if ((sound_control & 0x80u) != 0u && (sound_control & 0x10u) == 0u &&
            shifted_bit != 0u) {
            value = tune_value((uint8_t)(sound_control & 0x0Fu));
        }
        out[sample] = value;
    }
    return 1;
}

static int find_unique_tune_record(const char *case_name, const uint8_t *image,
                                   size_t image_size, const uint8_t *record,
                                   size_t record_size, size_t *out_offset)
{
    size_t matches = 0u;
    size_t offset = 0u;
    if (record_size == 0u || record_size > image_size) {
        fprintf(stderr, "%s: tune_record_extent_invalid\n", case_name);
        return 0;
    }
    for (size_t index = 0u; index + record_size <= image_size; ++index) {
        if (memcmp(image + index, record, record_size) == 0) {
            ++matches;
            offset = index;
        }
    }
    if (matches != 1u) {
        fprintf(stderr, "%s: tune_record_matches=%zu expected=1\n", case_name, matches);
        return 0;
    }
    *out_offset = offset;
    return 1;
}

static int drain_fire_tune_outputs(const char *case_name, oddytwo_machine *machine,
                                   oddytwo_audio_sample *samples, size_t capacity,
                                   size_t *inout_count, int *out_freed)
{
    int freed = 0;
    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    size_t frame_capacity = sizeof(pixels);
    oddytwo_video_frame_info frame;
    memset(&frame, 0, sizeof(frame));
    oddytwo_status video_status =
        oddytwo_machine_copy_video(machine, pixels, &frame_capacity, &frame);
    if (video_status == ODDYTWO_STATUS_OK) {
        if (frame_capacity != sizeof(pixels)) {
            fprintf(stderr, "%s: frame_drain_capacity=%zu expected=%zu\n",
                    case_name, frame_capacity, sizeof(pixels));
            return 0;
        }
        freed = 1;
    } else if (video_status != ODDYTWO_STATUS_NO_DATA) {
        fprintf(stderr, "%s: frame_drain_status=%u\n", case_name, (unsigned)video_status);
        return 0;
    }

    size_t available = 0u;
    oddytwo_status audio_status = oddytwo_machine_read_audio(machine, NULL, 0u, &available);
    if (available > 0u) {
        if (audio_status != ODDYTWO_STATUS_OK) {
            fprintf(stderr, "%s: audio_query_status=%u\n", case_name, (unsigned)audio_status);
            return 0;
        }
        if (*inout_count + available > capacity) {
            fprintf(stderr, "%s: audio_overflow available=%zu collected=%zu capacity=%zu\n",
                    case_name, available, *inout_count, capacity);
            return 0;
        }
        size_t copied = available;
        if (oddytwo_machine_read_audio(machine, samples + *inout_count, available,
                                       &copied) != ODDYTWO_STATUS_OK ||
            copied != available) {
            fprintf(stderr, "%s: audio_drain_failed available=%zu copied=%zu\n",
                    case_name, available, copied);
            return 0;
        }
        *inout_count += copied;
        freed = 1;
    } else if (audio_status != ODDYTWO_STATUS_NO_DATA) {
        fprintf(stderr, "%s: audio_query_status=%u\n", case_name, (unsigned)audio_status);
        return 0;
    }
    *out_freed = freed;
    return 1;
}

/* Advance the absolute target in chunks, draining completed frames and queued
 * samples. A full output store reports OUTPUT_PRESSURE before dispatch; drain
 * and resume the same target without losing or duplicating a sample. */
static int run_fire_tune_to(const char *case_name, oddytwo_machine *machine,
                            uint64_t from, uint64_t to, uint64_t chunk,
                            oddytwo_audio_sample *samples, size_t capacity,
                            size_t *inout_count)
{
    uint64_t current = from;
    while (current < to) {
        uint64_t next = current + chunk;
        if (next > to) next = to;
        uint64_t budget = next - current;
        oddytwo_run_result run;
        oddytwo_status status = oddytwo_machine_run_until(machine, next, budget, &run);
        if (status != ODDYTWO_STATUS_OK) {
            fprintf(stderr, "%s: run_status=%u target=%llu budget=%llu\n",
                    case_name, (unsigned)status, (unsigned long long)next,
                    (unsigned long long)budget);
            return 0;
        }
        if (run.stop_reason == ODDYTWO_STOP_TARGET_REACHED) {
            if (run.guest_ticks != budget) {
                fprintf(stderr, "%s: run_short target=%llu budget=%llu ticks=%llu\n",
                        case_name, (unsigned long long)next,
                        (unsigned long long)budget,
                        (unsigned long long)run.guest_ticks);
                return 0;
            }
            current = next;
        } else if (run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE) {
            current += run.guest_ticks;
            int freed = 0;
            if (!drain_fire_tune_outputs(case_name, machine, samples, capacity,
                                         inout_count, &freed)) {
                return 0;
            }
            if (!freed) {
                fprintf(stderr, "%s: output_pressure_without_drainable_output\n", case_name);
                return 0;
            }
        } else {
            fprintf(stderr,
                    "%s: unexpected_stop=%u target=%llu ticks=%llu trap_pc=%04X trap_opcode=%02X\n",
                    case_name, (unsigned)run.stop_reason,
                    (unsigned long long)next, (unsigned long long)run.guest_ticks,
                    (unsigned)run.trap_pc, (unsigned)run.trap_opcode);
            return 0;
        }
    }
    int freed = 0;
    return drain_fire_tune_outputs(case_name, machine, samples, capacity,
                                   inout_count, &freed);
}

static int assert_tune_run_table(const char *case_name, const int16_t *values,
                                 size_t first, size_t last,
                                 const tune_literal *table, size_t table_count)
{
    size_t matched = 0u;
    for (size_t sequence = first; sequence <= last; ++sequence) {
        if (values[sequence] == 0 ||
            (sequence != first && values[sequence - 1u] == values[sequence])) {
            continue;
        }
        if (matched >= table_count) {
            fprintf(stderr, "%s: tune_run_table_extra sequence=%zu value=%d\n",
                    case_name, sequence, (int)values[sequence]);
            return 0;
        }
        const tune_literal *entry = &table[matched];
        if (entry->sequence != sequence ||
            entry->tick != sequence * ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS ||
            entry->value != values[sequence]) {
            fprintf(stderr,
                    "%s: tune_run_table_mismatch index=%zu expected_seq=%llu expected_tick=%llu expected_value=%d actual_seq=%zu actual_value=%d\n",
                    case_name, matched, (unsigned long long)entry->sequence,
                    (unsigned long long)entry->tick, (int)entry->value,
                    sequence, (int)values[sequence]);
            return 0;
        }
        ++matched;
    }
    if (matched != table_count) {
        fprintf(stderr, "%s: tune_run_table_missing matched=%zu expected=%zu\n",
                case_name, matched, table_count);
        return 0;
    }
    return 1;
}

static int assert_tune_samples(const char *case_name,
                               const oddytwo_audio_sample *samples, size_t count,
                               const int16_t *model, size_t target)
{
    if (count != target) {
        fprintf(stderr, "%s: sample_count_mismatch expected=%zu actual=%zu\n",
                case_name, target, count);
        return 0;
    }
    for (size_t index = 0u; index < count; ++index) {
        uint64_t sequence = (uint64_t)index + 1u;
        uint64_t expected_tick = sequence * ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS;
        if (samples[index].sequence != sequence ||
            samples[index].guest_tick != expected_tick ||
            samples[index].value != model[sequence]) {
            fprintf(stderr,
                    "%s: sample_mismatch sequence=%llu expected_tick=%llu actual_tick=%llu expected_value=%d actual_value=%d\n",
                    case_name, (unsigned long long)sequence,
                    (unsigned long long)expected_tick,
                    (unsigned long long)samples[index].guest_tick,
                    (int)model[sequence], (int)samples[index].value);
            return 0;
        }
    }
    return 1;
}

static const uint8_t fire_tune_vectors[13] = {
    0x44u, 0xC3u, 0x04u, 0x09u, 0x84u, 0x0Cu, 0x04u, 0x1Au,
    0x84u, 0x0Du, 0x04u, 0x44u, 0x93u
};

static void build_fire_tune_cartridge(uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES])
{
    memset(cartridge, 0, ODDYTWO_CARTRIDGE_BYTES);
    /* Reset targets the firmware selectgame entry 02C3h; 02CAh is the clear body. */
    memcpy(cartridge, fire_tune_vectors, sizeof(fire_tune_vectors));
    static const uint8_t program[6] = {
        0x23u, 0x2Eu, 0x34u, 0xA2u, 0x84u, 0x0Du
    };
    memcpy(&cartridge[13u], program, sizeof(program));
}

static void build_no_fire_cartridge(uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES])
{
    memset(cartridge, 0, ODDYTWO_CARTRIDGE_BYTES);
    memcpy(cartridge, fire_tune_vectors, sizeof(fire_tune_vectors));
    static const uint8_t program[2] = {0x84u, 0x0Du};
    memcpy(&cartridge[13u], program, sizeof(program));
}

/* Boot-count guest: 020h is outside the 024h-03Fh range selectgame clears, so
 * only the first boot (count 1) calls playsound. A warm reset then leaves the
 * tune stopped instead of re-arming it from the guest. */
static void build_boot_count_cartridge(uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES])
{
    memset(cartridge, 0, ODDYTWO_CARTRIDGE_BYTES);
    memcpy(cartridge, fire_tune_vectors, sizeof(fire_tune_vectors));
    static const uint8_t program[15] = {
        0xB8u, 0x20u,       /* MOV R0,#020h */
        0xF0u,              /* MOV A,@R0 */
        0x17u,              /* INC A */
        0xA0u,              /* MOV @R0,A */
        0xD3u, 0x01u,       /* XRL A,#01h */
        0x96u, 0xFEu,       /* JNZ 0414h (not the first boot: loop) */
        0x23u, 0x2Eu,       /* MOV A,#2Eh */
        0x34u, 0xA2u,       /* CALL 01A2h (playsound) */
        0x84u, 0x1Au        /* JMP 041Ah */
    };
    memcpy(&cartridge[13u], program, sizeof(program));
}

/* Held Fire: one boot call, then a call after every waitvsync. The guard
 * rejects the per-frame calls until the stop clears the active flag; the
 * frame-15 call then restarts the tune at frame 16, exactly 1052 samples on. */
static void build_held_fire_cartridge(uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES])
{
    memset(cartridge, 0, ODDYTWO_CARTRIDGE_BYTES);
    memcpy(cartridge, fire_tune_vectors, sizeof(fire_tune_vectors));
    static const uint8_t program[12] = {
        0x23u, 0x2Eu,       /* MOV A,#2Eh */
        0x34u, 0xA2u,       /* CALL 01A2h (boot playsound) */
        0x34u, 0x76u,       /* CALL 0176h (waitvsync) */
        0x23u, 0x2Eu,       /* MOV A,#2Eh */
        0x34u, 0xA2u,       /* CALL 01A2h */
        0x84u, 0x11u        /* JMP 0411h */
    };
    memcpy(&cartridge[13u], program, sizeof(program));
}

static int run_qualified_subrun(void)
{
    const char *case_name = "guest_fire_tune";
    uint8_t firmware[ODDYTWO_SHIM_BYTES];
    if (!read_collision_firmware(case_name, firmware)) return 0;

    static int16_t model[TUNE_QUALIFIED_SAMPLES + 1u];
    if (!expected_tune_samples(qualified_tune_writes,
                               sizeof(qualified_tune_writes) /
                                   sizeof(qualified_tune_writes[0]),
                               TUNE_QUALIFIED_SAMPLES, model)) {
        return 0;
    }
    if (!assert_tune_run_table(case_name, model, 1u, 1047u,
                               qualified_tune_literals,
                               sizeof(qualified_tune_literals) /
                                   sizeof(qualified_tune_literals[0]))) {
        return 0;
    }

    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    build_fire_tune_cartridge(cartridge);
    oddytwo_machine *machine = NULL;
    if (!expect(case_name, create_collision_firmware_machine(firmware, cartridge, &machine),
                "qualified: collision tune machine must create")) {
        return 0;
    }

    static oddytwo_audio_sample samples[TUNE_QUALIFIED_SAMPLES + 1u];
    size_t count = 0u;
    int valid = run_fire_tune_to(case_name, machine, 0u, 17836u, 91u, samples,
                                 TUNE_QUALIFIED_SAMPLES + 1u, &count);

    uint8_t ram[ODDYTWO_RAM_BYTES];
    size_t ram_capacity = sizeof(ram);
    if (valid) {
        valid = expect(case_name,
                       oddytwo_machine_read_ram(machine, ram, &ram_capacity) ==
                               ODDYTWO_STATUS_OK &&
                           ram_capacity == sizeof(ram) && (ram[0x3Fu] & 0x40u) != 0u,
                       "qualified: 03Fh bit 6 must be set after the first dispatch");
    }
    if (valid) {
        valid = run_fire_tune_to(case_name, machine, 17836u, TUNE_QUALIFIED_TARGET_TICK,
                                 91u, samples, TUNE_QUALIFIED_SAMPLES + 1u, &count);
    }
    if (valid) {
        valid = assert_tune_samples(case_name, samples, count, model,
                                    TUNE_QUALIFIED_SAMPLES);
    }
    if (valid) {
        valid = expect(case_name,
                       samples[390u].value == 32767 &&
                           samples[390u].guest_tick == 35581u &&
                           samples[522u].value == 21844 &&
                           samples[522u].guest_tick == 47593u &&
                           samples[1046u].value == 21844 &&
                           samples[1046u].guest_tick == 95277u &&
                           samples[1047u].value == 0 &&
                           samples[1047u].guest_tick == 95368u,
                       "qualified: carry-over 391/523 and terminator 1047/1048 mismatch");
    }
    for (size_t sequence = 1048u; valid && sequence <= TUNE_QUALIFIED_SAMPLES; ++sequence) {
        if (samples[sequence - 1u].value != 0) {
            fprintf(stderr,
                    "guest_fire_tune: qualified post_tune_sample_mismatch sequence=%zu value=%d\n",
                    sequence, (int)samples[sequence - 1u].value);
            valid = 0;
        }
    }
    oddytwo_machine_destroy(machine);
    return valid;
}

static int run_partition_subrun(void)
{
    const char *case_name = "guest_fire_tune";
    uint8_t firmware[ODDYTWO_SHIM_BYTES];
    if (!read_collision_firmware(case_name, firmware)) return 0;

    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    build_fire_tune_cartridge(cartridge);

    static oddytwo_audio_sample full[TUNE_QUALIFIED_SAMPLES + 1u];
    static oddytwo_audio_sample partitioned[TUNE_QUALIFIED_SAMPLES + 1u];
    size_t full_count = 0u;
    size_t partitioned_count = 0u;

    oddytwo_machine *machine = NULL;
    if (!expect(case_name, create_collision_firmware_machine(firmware, cartridge, &machine),
                "partition: collision tune machine must create")) {
        return 0;
    }
    int valid = run_fire_tune_to(case_name, machine, 0u, TUNE_QUALIFIED_TARGET_TICK,
                                 91u, full, TUNE_QUALIFIED_SAMPLES + 1u, &full_count);
    oddytwo_machine_destroy(machine);
    machine = NULL;

    if (valid) {
        valid = expect(case_name,
                       create_collision_firmware_machine(firmware, cartridge, &machine),
                       "partition: collision tune machine must create");
    }
    if (valid) {
        valid = run_fire_tune_to(case_name, machine, 0u, TUNE_QUALIFIED_TARGET_TICK,
                                 37u, partitioned, TUNE_QUALIFIED_SAMPLES + 1u,
                                 &partitioned_count);
        oddytwo_machine_destroy(machine);
    }
    if (valid) {
        valid = expect(case_name,
                       full_count == partitioned_count &&
                           full_count == TUNE_QUALIFIED_SAMPLES,
                       "partition: sample count must match the full run");
    }
    for (size_t index = 0u; valid && index < full_count; ++index) {
        if (full[index].sequence != partitioned[index].sequence ||
            full[index].guest_tick != partitioned[index].guest_tick ||
            full[index].value != partitioned[index].value) {
            fprintf(stderr,
                    "guest_fire_tune: partition_mismatch index=%zu full_seq=%llu part_seq=%llu full_tick=%llu part_tick=%llu full_value=%d part_value=%d\n",
                    index, (unsigned long long)full[index].sequence,
                    (unsigned long long)partitioned[index].sequence,
                    (unsigned long long)full[index].guest_tick,
                    (unsigned long long)partitioned[index].guest_tick,
                    (int)full[index].value, (int)partitioned[index].value);
            valid = 0;
        }
    }
    return valid;
}

static int run_no_fire_subrun(void)
{
    const char *case_name = "guest_fire_tune";
    uint8_t firmware[ODDYTWO_SHIM_BYTES];
    if (!read_collision_firmware(case_name, firmware)) return 0;

    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    build_no_fire_cartridge(cartridge);
    oddytwo_machine *machine = NULL;
    if (!expect(case_name, create_collision_firmware_machine(firmware, cartridge, &machine),
                "no-fire: collision tune machine must create")) {
        return 0;
    }

    static oddytwo_audio_sample samples[TUNE_CONTROL_SAMPLES + 1u];
    size_t count = 0u;
    int valid = run_fire_tune_to(case_name, machine, 0u, TUNE_CONTROL_TARGET_TICK,
                                 91u, samples, TUNE_CONTROL_SAMPLES + 1u, &count);
    if (valid) {
        valid = expect(case_name, count == TUNE_CONTROL_SAMPLES,
                       "no-fire: run must publish 1049 samples");
    }
    for (size_t index = 0u; valid && index < count; ++index) {
        if (samples[index].value != 0) {
            fprintf(stderr,
                    "guest_fire_tune: no-fire sample_mismatch sequence=%llu value=%d\n",
                    (unsigned long long)samples[index].sequence,
                    (int)samples[index].value);
            valid = 0;
        }
    }

    uint8_t ram[ODDYTWO_RAM_BYTES];
    size_t ram_capacity = sizeof(ram);
    static const uint8_t zeros[10] = {0};
    if (valid) {
        valid = expect(case_name,
                       oddytwo_machine_read_ram(machine, ram, &ram_capacity) ==
                               ODDYTWO_STATUS_OK &&
                           ram_capacity == sizeof(ram) && (ram[0x3Fu] & 0x40u) == 0u &&
                           memcmp(ram + 0x24u, zeros, sizeof(zeros)) == 0,
                       "no-fire: 03Fh bit 6 must be clear and 024h-02Dh zero");
    }
    oddytwo_machine_destroy(machine);
    return valid;
}

static int run_sound_disabled_subrun(void)
{
    const char *case_name = "guest_fire_tune";
    uint8_t firmware[ODDYTWO_SHIM_BYTES];
    if (!read_collision_firmware(case_name, firmware)) return 0;

    size_t record_offset = 0u;
    if (!find_unique_tune_record(case_name, firmware, sizeof(firmware),
                                 qualified_tune_record, sizeof(qualified_tune_record),
                                 &record_offset)) {
        return 0;
    }
    if (!expect(case_name,
                memcmp(firmware + record_offset, qualified_tune_record,
                       sizeof(qualified_tune_record)) == 0,
                "sound-disabled: qualified record preimage mismatch")) {
        return 0;
    }

    uint8_t patched[ODDYTWO_SHIM_BYTES];
    memcpy(patched, firmware, sizeof(patched));
    memcpy(patched + record_offset, sound_disabled_tune_record,
           sizeof(sound_disabled_tune_record));

    static const size_t aa_offsets[6] = {4u, 9u, 14u, 19u, 25u, 30u};
    static const uint8_t aa_expected[6] = {0x0Fu, 0x0Au, 0x0Fu, 0x0Au, 0x0Fu, 0x0Au};
    for (size_t index = 0u; index < 6u; ++index) {
        uint8_t actual = patched[record_offset + aa_offsets[index]];
        if (actual != aa_expected[index]) {
            fprintf(stderr,
                    "guest_fire_tune: sound-disabled aa_mismatch offset=%zu expected=%02Xh actual=%02Xh\n",
                    aa_offsets[index], (unsigned)aa_expected[index], (unsigned)actual);
            return 0;
        }
    }

    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    build_fire_tune_cartridge(cartridge);
    oddytwo_machine *machine = NULL;
    if (!expect(case_name, create_collision_firmware_machine(patched, cartridge, &machine),
                "sound-disabled: collision tune machine must create")) {
        return 0;
    }

    static oddytwo_audio_sample samples[TUNE_CONTROL_SAMPLES + 1u];
    size_t count = 0u;
    int valid = run_fire_tune_to(case_name, machine, 0u, 35581u, 91u, samples,
                                 TUNE_CONTROL_SAMPLES + 1u, &count);

    uint8_t ram[ODDYTWO_RAM_BYTES];
    size_t ram_capacity = sizeof(ram);
    if (valid) {
        valid = expect(case_name,
                       oddytwo_machine_read_ram(machine, ram, &ram_capacity) ==
                               ODDYTWO_STATUS_OK &&
                           ram_capacity == sizeof(ram) && (ram[0x3Fu] & 0x40u) != 0u,
                       "sound-disabled: parser must still set 03Fh bit 6 by frame 5");
    }
    if (valid) {
        valid = run_fire_tune_to(case_name, machine, 35581u, 95400u, 91u, samples,
                                 TUNE_CONTROL_SAMPLES + 1u, &count);
    }
    /* The synthetic guest re-calls playsound after the stop, so the guard
     * re-sets bit 6 by the next admitted call. Observe the stop's clear at
     * tick 95400, inside the frame-15 window before that restart. */
    ram_capacity = sizeof(ram);
    if (valid) {
        valid = expect(case_name,
                       oddytwo_machine_read_ram(machine, ram, &ram_capacity) ==
                               ODDYTWO_STATUS_OK &&
                           ram_capacity == sizeof(ram) && (ram[0x3Fu] & 0x40u) == 0u,
                       "sound-disabled: stop must clear 03Fh bit 6 at frame 15");
    }
    if (valid) {
        valid = run_fire_tune_to(case_name, machine, 95400u, TUNE_CONTROL_TARGET_TICK,
                                 91u, samples, TUNE_CONTROL_SAMPLES + 1u, &count);
    }
    if (valid) {
        valid = expect(case_name, count == TUNE_CONTROL_SAMPLES,
                       "sound-disabled: run must publish 1049 samples");
    }
    for (size_t index = 0u; valid && index < count; ++index) {
        if (samples[index].value != 0) {
            fprintf(stderr,
                    "guest_fire_tune: sound-disabled sample_mismatch sequence=%llu value=%d\n",
                    (unsigned long long)samples[index].sequence,
                    (int)samples[index].value);
            valid = 0;
        }
    }
    oddytwo_machine_destroy(machine);
    return valid;
}

static int run_wrong_tune_subrun(void)
{
    const char *case_name = "guest_fire_tune";
    uint8_t firmware[ODDYTWO_SHIM_BYTES];
    if (!read_collision_firmware(case_name, firmware)) return 0;

    size_t record_offset = 0u;
    if (!find_unique_tune_record(case_name, firmware, sizeof(firmware),
                                 qualified_tune_record, sizeof(qualified_tune_record),
                                 &record_offset)) {
        return 0;
    }
    if (!expect(case_name,
                memcmp(firmware + record_offset, qualified_tune_record,
                       sizeof(qualified_tune_record)) == 0,
                "wrong-tune: qualified record preimage mismatch")) {
        return 0;
    }

    uint8_t patched[ODDYTWO_SHIM_BYTES];
    memcpy(patched, firmware, sizeof(patched));
    memcpy(patched + record_offset, wrong_tune_record, sizeof(wrong_tune_record));

    static int16_t qualified_model[TUNE_CONTROL_SAMPLES + 1u];
    static int16_t wrong_model[TUNE_CONTROL_SAMPLES + 1u];
    if (!expected_tune_samples(qualified_tune_writes,
                               sizeof(qualified_tune_writes) /
                                   sizeof(qualified_tune_writes[0]),
                               TUNE_CONTROL_SAMPLES, qualified_model) ||
        !expected_tune_samples(wrong_tune_writes,
                               sizeof(wrong_tune_writes) /
                                   sizeof(wrong_tune_writes[0]),
                               TUNE_CONTROL_SAMPLES, wrong_model)) {
        return 0;
    }
    if (!assert_tune_run_table(case_name, wrong_model, 1u, 1047u,
                               wrong_tune_literals,
                               sizeof(wrong_tune_literals) /
                                   sizeof(wrong_tune_literals[0]))) {
        return 0;
    }

    size_t first_difference = 0u;
    for (size_t sequence = 1u; sequence <= TUNE_CONTROL_SAMPLES; ++sequence) {
        if (qualified_model[sequence] != wrong_model[sequence]) {
            first_difference = sequence;
            break;
        }
    }
    if (!expect(case_name, first_difference == 76u,
                "wrong-tune: first difference must be sequence 76")) {
        return 0;
    }

    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    build_fire_tune_cartridge(cartridge);
    oddytwo_machine *machine = NULL;
    if (!expect(case_name, create_collision_firmware_machine(patched, cartridge, &machine),
                "wrong-tune: collision tune machine must create")) {
        return 0;
    }

    static oddytwo_audio_sample samples[TUNE_CONTROL_SAMPLES + 1u];
    size_t count = 0u;
    int valid = run_fire_tune_to(case_name, machine, 0u, TUNE_CONTROL_TARGET_TICK,
                                 91u, samples, TUNE_CONTROL_SAMPLES + 1u, &count);
    if (valid) {
        valid = assert_tune_samples(case_name, samples, count, wrong_model,
                                    TUNE_CONTROL_SAMPLES);
    }
    if (valid) {
        valid = expect(case_name,
                       samples[390u].value == 32767 &&
                           samples[63u].value == 32767 &&
                           samples[75u].value == 32767 &&
                           qualified_model[76u] == 0,
                       "wrong-tune: carry-over 391/64/76 mismatch");
    }
    oddytwo_machine_destroy(machine);
    return valid;
}

static int run_warm_reset_subrun(void)
{
    const char *case_name = "guest_fire_tune";
    uint8_t firmware[ODDYTWO_SHIM_BYTES];
    if (!read_collision_firmware(case_name, firmware)) return 0;

    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    build_boot_count_cartridge(cartridge);
    oddytwo_machine *machine = NULL;
    if (!expect(case_name,
                create_collision_firmware_machine(firmware, cartridge, &machine),
                "warm-reset: collision tune machine must create")) {
        return 0;
    }

    static oddytwo_audio_sample samples[TUNE_WARM_RESET_SAMPLES];
    size_t count = 0u;
    int valid = run_fire_tune_to(case_name, machine, 0u, TUNE_WARM_RESET_TICK, 91u,
                                 samples, TUNE_WARM_RESET_SAMPLES, &count);
    if (valid) {
        valid = expect(case_name,
                       count == TUNE_WARM_RESET_TICK / ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS,
                       "warm-reset: mid-tune run must publish 329 samples");
    }
    if (valid) {
        valid = expect(case_name, oddytwo_machine_reset(machine) == ODDYTWO_STATUS_OK,
                       "warm-reset: warm reset must succeed");
    }
    if (valid) {
        valid = run_fire_tune_to(case_name, machine, TUNE_WARM_RESET_TICK,
                                 TUNE_WARM_RESET_TICK + TUNE_WARM_RESET_ASSERT_OFFSET,
                                 91u, samples, TUNE_WARM_RESET_SAMPLES, &count);
    }
    uint8_t ram[ODDYTWO_RAM_BYTES];
    size_t ram_capacity = sizeof(ram);
    static const uint8_t zeros[28] = {0};
    if (valid) {
        valid = expect(case_name,
                       oddytwo_machine_read_ram(machine, ram, &ram_capacity) ==
                               ODDYTWO_STATUS_OK &&
                           ram_capacity == sizeof(ram) &&
                           (ram[0x3Fu] & 0x40u) == 0u &&
                           memcmp(ram + 0x24u, zeros, sizeof(zeros)) == 0,
                       "warm-reset: selectgame must clear 024h-03Fh and 03Fh bit 6");
    }
    if (valid) {
        valid = run_fire_tune_to(case_name, machine,
                                 TUNE_WARM_RESET_TICK + TUNE_WARM_RESET_ASSERT_OFFSET,
                                 TUNE_WARM_RESET_TICK + TUNE_WARM_RESET_END_OFFSET,
                                 91u, samples, TUNE_WARM_RESET_SAMPLES, &count);
    }
    for (size_t index = 0u; valid && index < count; ++index) {
        if (samples[index].guest_tick >
                (uint64_t)TUNE_WARM_RESET_TICK + TUNE_WARM_RESET_CLEAR_OFFSET &&
            samples[index].value != 0) {
            fprintf(stderr,
                    "guest_fire_tune: warm-reset post_reset_sample sequence=%llu tick=%llu value=%d\n",
                    (unsigned long long)samples[index].sequence,
                    (unsigned long long)samples[index].guest_tick,
                    (int)samples[index].value);
            valid = 0;
        }
    }
    oddytwo_machine_destroy(machine);
    return valid;
}

static int run_held_fire_subrun(void)
{
    const char *case_name = "guest_fire_tune";
    uint8_t firmware[ODDYTWO_SHIM_BYTES];
    if (!read_collision_firmware(case_name, firmware)) return 0;

    static int16_t model[TUNE_HELD_FIRE_SAMPLES + 1u];
    if (!expected_tune_samples(qualified_tune_writes,
                               sizeof(qualified_tune_writes) /
                                   sizeof(qualified_tune_writes[0]),
                               TUNE_HELD_FIRE_SAMPLES, model)) {
        return 0;
    }

    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    build_held_fire_cartridge(cartridge);
    oddytwo_machine *machine = NULL;
    if (!expect(case_name,
                create_collision_firmware_machine(firmware, cartridge, &machine),
                "held-fire: collision tune machine must create")) {
        return 0;
    }

    static oddytwo_audio_sample samples[TUNE_HELD_FIRE_SAMPLES + 1u];
    size_t count = 0u;
    int valid = run_fire_tune_to(case_name, machine, 0u, TUNE_HELD_FIRE_FIRST_STOP_TICK,
                                 91u, samples, TUNE_HELD_FIRE_SAMPLES + 1u, &count);

    uint8_t ram[ODDYTWO_RAM_BYTES];
    size_t ram_capacity = sizeof(ram);
    if (valid) {
        valid = expect(case_name,
                       oddytwo_machine_read_ram(machine, ram, &ram_capacity) ==
                               ODDYTWO_STATUS_OK &&
                           ram_capacity == sizeof(ram) && (ram[0x3Fu] & 0x40u) == 0u,
                       "held-fire: the first stop must clear 03Fh bit 6");
    }
    ram_capacity = sizeof(ram);
    if (valid) {
        valid = run_fire_tune_to(case_name, machine, TUNE_HELD_FIRE_FIRST_STOP_TICK,
                                 TUNE_HELD_FIRE_RESTART_TICK, 91u, samples,
                                 TUNE_HELD_FIRE_SAMPLES + 1u, &count);
    }
    if (valid) {
        valid = expect(case_name,
                       oddytwo_machine_read_ram(machine, ram, &ram_capacity) ==
                               ODDYTWO_STATUS_OK &&
                           ram_capacity == sizeof(ram) && (ram[0x3Fu] & 0x40u) != 0u,
                       "held-fire: the frame-15 playsound must re-arm 03Fh bit 6");
    }
    if (valid) {
        valid = run_fire_tune_to(case_name, machine, TUNE_HELD_FIRE_RESTART_TICK,
                                 TUNE_HELD_FIRE_TARGET_TICK, 91u, samples,
                                 TUNE_HELD_FIRE_SAMPLES + 1u, &count);
    }
    if (valid) {
        valid = expect(case_name, count == TUNE_HELD_FIRE_SAMPLES,
                       "held-fire: run must publish 2100 samples");
    }
    for (size_t sequence = 1u; valid && sequence <= 1047u; ++sequence) {
        if (samples[sequence - 1u].value != model[sequence]) {
            fprintf(stderr,
                    "guest_fire_tune: held-fire first_tune_mismatch sequence=%zu expected=%d actual=%d\n",
                    sequence, (int)model[sequence], (int)samples[sequence - 1u].value);
            valid = 0;
        }
    }
    if (valid) {
        valid = expect(case_name,
                       samples[1046u].value == 21844 &&
                           samples[1046u].guest_tick == 95277u &&
                           samples[1047u].value == 0 &&
                           samples[1047u].guest_tick == 95368u &&
                           samples[1115u].value == 32767 &&
                           samples[1115u].guest_tick == 101556u &&
                           samples[2098u].value == 21844 &&
                           samples[2098u].guest_tick == 191009u &&
                           samples[2099u].value == 0 &&
                           samples[2099u].guest_tick == 191100u,
                       "held-fire: adjacency 1047/1048/1116 and repeat endpoints mismatch");
    }
    for (size_t sequence = 1048u; valid && sequence <= 1115u; ++sequence) {
        if (samples[sequence - 1u].value != 0) {
            fprintf(stderr,
                    "guest_fire_tune: held-fire gap_sample_mismatch sequence=%zu value=%d\n",
                    sequence, (int)samples[sequence - 1u].value);
            valid = 0;
        }
    }
    for (size_t sequence = 1116u; valid && sequence <= 2099u; ++sequence) {
        const oddytwo_audio_sample *repeat = &samples[sequence - 1u];
        const oddytwo_audio_sample *original =
            &samples[sequence - 1u - TUNE_HELD_FIRE_REPEAT_OFFSET];
        if (repeat->value != original->value ||
            repeat->guest_tick !=
                original->guest_tick + TUNE_HELD_FIRE_REPEAT_TICK_SHIFT) {
            fprintf(stderr,
                    "guest_fire_tune: held-fire repeat_mismatch sequence=%zu expected_value=%d actual_value=%d expected_tick=%llu actual_tick=%llu\n",
                    sequence, (int)original->value, (int)repeat->value,
                    (unsigned long long)(original->guest_tick +
                                         TUNE_HELD_FIRE_REPEAT_TICK_SHIFT),
                    (unsigned long long)repeat->guest_tick);
            valid = 0;
        }
    }
    ram_capacity = sizeof(ram);
    if (valid) {
        valid = run_fire_tune_to(case_name, machine, TUNE_HELD_FIRE_TARGET_TICK,
                                 TUNE_HELD_FIRE_STOP_SETTLE_TICK, 91u, samples,
                                 TUNE_HELD_FIRE_SAMPLES + 1u, &count);
    }
    ram_capacity = sizeof(ram);
    if (valid) {
        valid = expect(case_name,
                       oddytwo_machine_read_ram(machine, ram, &ram_capacity) ==
                               ODDYTWO_STATUS_OK &&
                           ram_capacity == sizeof(ram) && ram[0x2Bu] == 16u &&
                           ram[0x25u] == 0u && (ram[0x3Fu] & 0x40u) == 0u,
                       "held-fire: the repeat's stop must leave dispatch count 16 and 03Fh bit 6 clear");
        if (!valid) {
            fprintf(stderr,
                    "guest_fire_tune: held-fire repeat_stop_state dispatch=%u active=%u remaining=%u step=%02X\n",
                    (unsigned)ram[0x2Bu], (unsigned)((ram[0x3Fu] & 0x40u) != 0u),
                    (unsigned)ram[0x25u], (unsigned)ram[0x24u]);
        }
    }
    oddytwo_machine_destroy(machine);
    return valid;
}

static int case_guest_fire_tune(const char *control)
{
    /* Service-level seam: one synthetic Fire-equivalent call exercises the real
     * firmware. The unchanged Collision contiguous sample sequence is Phase 16. */
    int valid = 1;
    if (control == NULL || strcmp(control, "qualified") == 0) {
        valid &= run_qualified_subrun();
    }
    if (control == NULL || strcmp(control, "partition") == 0) {
        valid &= run_partition_subrun();
    }
    if (control == NULL || strcmp(control, "no-fire") == 0) {
        valid &= run_no_fire_subrun();
    }
    if (control == NULL || strcmp(control, "sound-disabled") == 0) {
        valid &= run_sound_disabled_subrun();
    }
    if (control == NULL || strcmp(control, "wrong-tune") == 0) {
        valid &= run_wrong_tune_subrun();
    }
    if (control == NULL || strcmp(control, "warm-reset") == 0) {
        valid &= run_warm_reset_subrun();
    }
    if (control == NULL || strcmp(control, "held-fire") == 0) {
        valid &= run_held_fire_subrun();
    }
    return valid ? 0 : 1;
}
#else
/* CTest maps 77 to a skipped result (SKIP_RETURN_CODE), so a plain lane
 * neither fails nor records a pass. The checker's executed-inventory parser
 * rejects skipped evidence, so a lane that claims this mandatory case still
 * fails closed until ODDYTWO_COLLISION_FIXTURE_DIR is provided. */
static int case_guest_fire_tune(const char *control)
{
    (void)control;
    printf("guest_fire_tune: SKIP no collision firmware path\n");
    return 77;
}
#endif

/* Quad objects at 40h-7Fh render MSB-first with MAME draw_major geometry. */
static int case_quad_render_literal(void)
{
    const char *case_name = "quad_render_literal";
    static uint8_t glyphs[ODDYTWO_CHARACTER_BYTES];
    memset(glyphs, 0, sizeof(glyphs));
    glyphs[12u] = 0x80u;

    static oddytwo_vdc vdc;
    oddytwo_vdc_init(&vdc, glyphs, ODDYTWO_PROFILE_STOCK_NTSC_8244);
    /* Object writes are gated while the display is on, so write first. */
    oddytwo_vdc_write_register(&vdc, 0x40u, 24u);   /* Y */
    oddytwo_vdc_write_register(&vdc, 0x41u, 10u);   /* X */
    oddytwo_vdc_write_register(&vdc, 0x42u, 0u);    /* sub 0 PTR */
    oddytwo_vdc_write_register(&vdc, 0x43u, 0u);    /* sub 0 COLOR */
    oddytwo_vdc_write_register(&vdc, 0x46u, 0u);    /* sub 1 PTR */
    oddytwo_vdc_write_register(&vdc, 0x47u, 0u);    /* sub 1 COLOR */
    oddytwo_vdc_write_register(&vdc, 0x4Eu, 0x08u); /* sub 3 PTR sets height */
    oddytwo_vdc_write_register(&vdc, 0x4Fu, 0u);    /* sub 3 COLOR */
    oddytwo_vdc_write_register(&vdc, 0xA0u, 0x20u); /* display on */
    for (uint32_t tick = 1u; tick <= 550u; ++tick) {
        oddytwo_vdc_advance_tick(&vdc, tick);
    }

    int valid = 1;
    valid &= expect_pixel(case_name, vdc.working, 30u, 24u, 0x08u);
    valid &= expect_pixel(case_name, vdc.working, 44u, 24u, 0x00u);
    valid &= expect_pixel(case_name, vdc.working, 46u, 24u, 0x08u);
    return valid ? 0 : 1;
}

/* The stock collision direction for sprite classes 0-3 is literal. */
static int case_stock_collision_literal(void)
{
    const char *case_name = "stock_collision_literal";
    static oddytwo_vdc vdc;
    oddytwo_vdc_init(&vdc, NULL, ODDYTWO_PROFILE_STOCK_NTSC_8244);
    oddytwo_vdc_write_register(&vdc, 0xA2u, 0x0Fu);
    /* Two coincident sprites using LSB-first shape bit 0. */
    oddytwo_vdc_write_register(&vdc, 0x00u, 24u);
    oddytwo_vdc_write_register(&vdc, 0x01u, 10u);
    oddytwo_vdc_write_register(&vdc, 0x02u, 0x08u);
    oddytwo_vdc_write_register(&vdc, 0x80u, 0x01u);
    oddytwo_vdc_write_register(&vdc, 0x04u, 24u);
    oddytwo_vdc_write_register(&vdc, 0x05u, 10u);
    oddytwo_vdc_write_register(&vdc, 0x06u, 0x10u);
    oddytwo_vdc_write_register(&vdc, 0x88u, 0x01u);
    oddytwo_vdc_write_register(&vdc, 0xA0u, 0x20u);
    for (uint32_t tick = 1u; tick <= 550u; ++tick) {
        oddytwo_vdc_advance_tick(&vdc, tick);
    }

    int valid = 1;
    valid &= expect(case_name, oddytwo_vdc_read_register(&vdc, 0xA2u) == 0x03u,
                    "coincident sprites 0 and 1 must latch A2=03h");
    valid &= expect(case_name, oddytwo_vdc_read_register(&vdc, 0xA2u) == 0x00u,
                    "the second A2 read must clear the collision latch");
    return valid ? 0 : 1;
}

/* A0 readback through the machine and the total 00-FF VDC write map. */
static int case_vdc_register_map(void)
{
    const char *case_name = "vdc_register_map";
    int valid = 1;

    /* The guest writes A0=28h under the VDC-only selector and reads it back
       into internal RAM 20h, mirroring the BIOS read-modify-write path. */
    av_guest_program program;
    memset(&program, 0, sizeof(program));
    set_p1(&program, 0xB7u);
    write_vdc(&program, 0xA0u, 0x28u);
    read_vdc_to_ram(&program, 0xA0u, 0x20u);
    uint8_t ram[ODDYTWO_RAM_BYTES];
    valid &= run_guest_until(case_name, &program, 128u, ram);
    valid &= expect(case_name, ram[0x20u] == 0x28u,
                    "A0 must read back the latched control byte through the machine");

    static oddytwo_vdc vdc;
    oddytwo_vdc_init(&vdc, NULL, ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244);

    oddytwo_vdc_write_register(&vdc, 0xB0u, 0x28u);
    valid &= expect(case_name,
                    vdc.display_control == 0x28u &&
                        oddytwo_vdc_read_register(&vdc, 0xA0u) == 0x28u,
                    "a B0h write must mirror to the A0h control latch");

    oddytwo_vdc_write_register(&vdc, 0xA0u, 0x20u);
    for (unsigned address = 0xF0u; address <= 0xFFu; ++address) {
        oddytwo_vdc_write_register(&vdc, (uint8_t)address, 0xFFu);
    }
    valid &= expect(case_name, oddytwo_vdc_read_register(&vdc, 0xA0u) == 0x20u,
                    "F0h-FFh writes must leave the control latch unchanged");

    oddytwo_vdc_write_register(&vdc, 0xA1u, 0xFFu);
    valid &= expect(case_name, oddytwo_vdc_read_register(&vdc, 0xA1u) == 0x02u,
                    "an A1h write must not change the A1h status read");

    oddytwo_vdc_write_register(&vdc, 0xC0u, 0xAAu);
    oddytwo_vdc_write_register(&vdc, 0xC9u, 0xFFu);
    valid &= expect(case_name, vdc.grid_horizontal[0] == 0xAAu,
                    "an unused C9h write must not change grid state");

    return valid ? 0 : 1;
}

/* Literal VDC-level checks for the stock NTSC 8244 profile. The profile must
   assert the latched VBlank request and render sprites LSB-first while
   regular characters stay MSB-first. Profiles 1 and 2 must not change. */
static int case_stock_profile_status(void)
{
    const char *case_name = "stock_profile_status";
    int valid = 1;

    static oddytwo_vdc profile1;
    static oddytwo_vdc profile2;
    static oddytwo_vdc profile3;
    oddytwo_vdc_init(&profile1, NULL, ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244);
    oddytwo_vdc_init(&profile2, NULL, ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ);
    oddytwo_vdc_init(&profile3, NULL, ODDYTWO_PROFILE_STOCK_NTSC_8244);

    valid &= expect(case_name,
                    profile1.frame_irq_enabled == 0u &&
                        profile1.sprite_lsb_first == 0u,
                    "profile 1 must keep the live VBlank bit and MSB-first sprites");
    valid &= expect(case_name,
                    profile2.frame_irq_enabled == 1u &&
                        profile2.sprite_lsb_first == 1u,
                    "profile 2 must keep the latched frame IRQ and LSB-first sprites");
    valid &= expect(case_name,
                    profile3.frame_irq_enabled == 1u &&
                        profile3.sprite_lsb_first == 1u,
                    "profile 3 must assert the frame IRQ and render LSB-first sprites");

    /* Line 242, dot 365 raises the request; the A1 read acknowledges it. */
    for (uint32_t tick = 1u; tick <= 5524u; ++tick) {
        oddytwo_vdc_advance_tick(&profile3, tick);
    }
    valid &= expect(case_name, profile3.frame_irq_pending == 1u,
                    "the stock profile must latch the VBlank request by line 242 dot 370");
    uint8_t status = oddytwo_vdc_read_register(&profile3, 0xA1u);
    valid &= expect(case_name, (status & 0x08u) != 0u,
                    "A1 bit 3 must report the stock VBlank request");
    status = oddytwo_vdc_read_register(&profile3, 0xA1u);
    valid &= expect(case_name, (status & 0x08u) == 0u,
                    "the second A1 read must clear the stock VBlank request");

    /* Stock sprites are LSB-first: shape bit 0 lights the leftmost dot. */
    static oddytwo_vdc sprite_vdc;
    oddytwo_vdc_init(&sprite_vdc, NULL, ODDYTWO_PROFILE_STOCK_NTSC_8244);
    oddytwo_vdc_write_register(&sprite_vdc, 0x00u, 24u);
    oddytwo_vdc_write_register(&sprite_vdc, 0x01u, 10u);
    oddytwo_vdc_write_register(&sprite_vdc, 0x02u, 0x00u);
    oddytwo_vdc_write_register(&sprite_vdc, 0x80u, 0x01u);
    oddytwo_vdc_write_register(&sprite_vdc, 0xA0u, 0x20u);
    for (uint32_t tick = 1u; tick <= 550u; ++tick) {
        oddytwo_vdc_advance_tick(&sprite_vdc, tick);
    }
    valid &= expect_pixel(case_name, sprite_vdc.working, 30u, 24u, 0x08u);
    valid &= expect_pixel(case_name, sprite_vdc.working, 44u, 24u, 0x00u);

    /* Profile 1 regular characters remain MSB-first. */
    uint8_t glyphs[ODDYTWO_CHARACTER_BYTES] = {0};
    glyphs[12u] = 0x80u;
    static oddytwo_vdc character_vdc;
    oddytwo_vdc_init(&character_vdc, glyphs, ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244);
    oddytwo_vdc_write_register(&character_vdc, 0x10u, 24u);
    oddytwo_vdc_write_register(&character_vdc, 0x11u, 10u);
    oddytwo_vdc_write_register(&character_vdc, 0x12u, 0u);
    oddytwo_vdc_write_register(&character_vdc, 0x13u, 0u);
    oddytwo_vdc_write_register(&character_vdc, 0xA0u, 0x20u);
    for (uint32_t tick = 1u; tick <= 550u; ++tick) {
        oddytwo_vdc_advance_tick(&character_vdc, tick);
    }
    valid &= expect_pixel(case_name, character_vdc.working, 30u, 24u, 0x08u);
    valid &= expect_pixel(case_name, character_vdc.working, 44u, 24u, 0x00u);

    return valid ? 0 : 1;
}

int main(int argc, char **argv)
{
    static const char *const cases[] = {
        "guest_av_tracer", "guest_raster_grid", "guest_raster_status",
        "guest_vdc_collision", "guest_audio_pattern", "guest_sound_service_irq",
        "guest_fire_tune", "stock_profile_status", "vdc_register_map",
        "quad_render_literal", "stock_collision_literal"
    };
    if (argc == 2 && strcmp(argv[1], "--list-cases") == 0) {
        for (size_t index = 0u; index < sizeof(cases) / sizeof(cases[0]); ++index) {
            puts(cases[index]);
        }
        return 0;
    }
    if (argc == 3 && strcmp(argv[1], cases[0]) == 0) {
        if (strcmp(argv[2], "wrong_pixel") == 0 ||
            strcmp(argv[2], "wrong_sample") == 0 ||
            strcmp(argv[2], "missing_video") == 0 ||
            strcmp(argv[2], "missing_audio") == 0) {
            return case_guest_av_tracer(argv[2]);
        }
        fprintf(stderr, "unknown A/V control: %s\n", argv[2]);
        return 2;
    }
    if (argc == 3 && strcmp(argv[1], "guest_fire_tune") == 0) {
        if (strcmp(argv[2], "qualified") == 0 ||
            strcmp(argv[2], "partition") == 0 ||
            strcmp(argv[2], "no-fire") == 0 ||
            strcmp(argv[2], "sound-disabled") == 0 ||
            strcmp(argv[2], "wrong-tune") == 0 ||
            strcmp(argv[2], "warm-reset") == 0 ||
            strcmp(argv[2], "held-fire") == 0) {
            return case_guest_fire_tune(argv[2]);
        }
        fprintf(stderr, "unknown guest_fire_tune sub-run: %s\n", argv[2]);
        return 2;
    }
    if (argc != 2) {
        fprintf(stderr, "usage: oddytwo_av_tests CASE|--list-cases [CONTROL]\n");
        return 2;
    }
    if (strcmp(argv[1], cases[0]) == 0) return case_guest_av_tracer(NULL);
    if (strcmp(argv[1], cases[1]) == 0) return case_guest_raster_grid();
    if (strcmp(argv[1], cases[2]) == 0) return case_guest_raster_status();
    if (strcmp(argv[1], cases[3]) == 0) return case_guest_vdc_collision();
    if (strcmp(argv[1], cases[4]) == 0) return case_guest_audio_pattern();
    if (strcmp(argv[1], cases[5]) == 0) return case_guest_sound_service_irq();
    if (strcmp(argv[1], cases[6]) == 0) return case_guest_fire_tune(NULL);
    if (strcmp(argv[1], cases[7]) == 0) return case_stock_profile_status();
    if (strcmp(argv[1], cases[8]) == 0) return case_vdc_register_map();
    if (strcmp(argv[1], cases[9]) == 0) return case_quad_render_literal();
    if (strcmp(argv[1], cases[10]) == 0) return case_stock_collision_literal();
    fprintf(stderr, "unknown A/V test case: %s\n", argv[1]);
    return 2;
}
