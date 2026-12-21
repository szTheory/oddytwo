#include "oddytwo/machine.h"

#include "vdc8244.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The census is a testing-build tool: it drives one machine in bounded slices,
   drains completed A/V each slice, and records only metadata (sizes, digests,
   PCs, opcodes, register addresses, counts and stop reasons). It never reads
   or reports guest RAM, register values or frame pixels. */

void oddytwo_machine_test_copy_vdc_observation(
    const oddytwo_machine *machine,
    oddytwo_vdc_observation *out_observation);
void oddytwo_machine_test_watch_pc(oddytwo_machine *machine, uint16_t pc);
int oddytwo_machine_test_watch_result(const oddytwo_machine *machine, uint16_t pc,
                                      uint64_t *out_tick,
                                      uint8_t *out_accumulator);

enum {
    TICKS_PER_FRAME_CEIL = 5984, /* ceil(455 * 263 / 20) */
    SLICE_TICKS = 4096,
    MAX_NO_PROGRESS = 4,
    DEFAULT_FRAMES = 600,
    DEFAULT_WORK_LIMIT = 4000000,
    CHECKPOINT_WAITVSYNC_PC = 0x176,
    CHECKPOINT_GETKEYSTROKE_PC = 0x13D,
    CHECKPOINT_SELECT_GAME_PC = 0x2C3,
    CHECKPOINT_CART_ENTRY_PC = 0x408,
    CHECKPOINT_CART_START_PC = 0x500,
    CHECKPOINT_CLOCK_DA_PC = 0x1CA
};

typedef struct census_options {
    const char *bios_path;
    const char *cart_path;
    const char *charset_path;
    const char *bios_digest;
    const char *cart_digest;
    const char *charset_digest;
    const char *output_path;
    const char *schedule_path;
    uint64_t frames;
    uint64_t work_limit;
} census_options;

typedef struct census_result {
    const char *stop_reason;
    uint64_t guest_ticks;
    uint64_t work_units;
    uint64_t instructions;
    uint64_t video_frames;
    uint64_t audio_samples;
    uint64_t input_events_applied;
    int trap_seen;
    uint16_t trap_pc;
    uint8_t trap_opcode;
    int read_seen;
    uint8_t read_address;
    int write_seen;
    uint8_t write_address;
    int waitvsync_seen;
    uint64_t waitvsync_tick;
    int getkeystroke_seen;
    uint64_t getkeystroke_tick;
    int select_game_seen;
    uint64_t select_game_tick;
    int cart_entry_seen;
    uint64_t cart_entry_tick;
    int cart_start_seen;
    uint64_t cart_start_tick;
    int clock_da_seen;
    uint64_t clock_da_tick;
    int cart_entry_accumulator_seen;
    uint8_t cart_entry_accumulator;
} census_result;

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_digest(const char *text, uint8_t out[32])
{
    if (text == NULL || strlen(text) != 64u) return 0;
    for (size_t index = 0u; index < 32u; ++index) {
        int high = hex_value(text[2u * index]);
        int low = hex_value(text[2u * index + 1u]);
        if (high < 0 || low < 0) return 0;
        out[index] = (uint8_t)((high << 4) | low);
    }
    return 1;
}

static int parse_u64(const char *text, uint64_t *out)
{
    if (text == NULL || *text == '\0' || out == NULL) return 0;
    int base = 10;
    const char *start = text;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        start = text + 2;
        if (*start == '\0') return 0;
    }
    errno = 0;
    char *end = NULL;
    unsigned long long value = strtoull(start, &end, base);
    if (errno != 0 || end == start || *end != '\0') return 0;
    *out = (uint64_t)value;
    return 1;
}

static int parse_arguments(int argc, char **argv, census_options *options)
{
    for (int index = 1; index < argc; index += 2) {
        if (index + 1 >= argc) return 0;
        const char *name = argv[index];
        const char *value = argv[index + 1];
        if (strcmp(name, "--bios") == 0) {
            options->bios_path = value;
        } else if (strcmp(name, "--cart") == 0) {
            options->cart_path = value;
        } else if (strcmp(name, "--charset") == 0) {
            options->charset_path = value;
        } else if (strcmp(name, "--bios-digest") == 0) {
            options->bios_digest = value;
        } else if (strcmp(name, "--cart-digest") == 0) {
            options->cart_digest = value;
        } else if (strcmp(name, "--charset-digest") == 0) {
            options->charset_digest = value;
        } else if (strcmp(name, "--output") == 0) {
            options->output_path = value;
        } else if (strcmp(name, "--schedule") == 0) {
            options->schedule_path = value;
        } else if (strcmp(name, "--frames") == 0) {
            if (!parse_u64(value, &options->frames)) return 0;
        } else if (strcmp(name, "--work-limit") == 0) {
            if (!parse_u64(value, &options->work_limit)) return 0;
        } else {
            return 0;
        }
    }
    return 1;
}

static int read_exact(const char *path, uint8_t *bytes, size_t size)
{
    FILE *input = fopen(path, "rb");
    if (input == NULL) return 0;
    size_t read_size = fread(bytes, 1, size, input);
    int trailing = fgetc(input);
    int error = ferror(input);
    int closed = fclose(input);
    return read_size == size && trailing == EOF && error == 0 && closed == 0;
}

/* Parse the deterministic input schedule. Each non-comment line is a change
   record: a tick, then either "key <row> <mask>" or "joy <port> <mask>".
   Records are applied to a running state and emitted as full snapshots, so the
   census injects exactly the scheduled state and nothing else. */
static int parse_schedule(const char *path,
                          oddytwo_input_event events[ODDYTWO_INPUT_QUEUE_CAPACITY],
                          size_t *out_count)
{
    static const uint8_t row_masks[8] = {
        0xFFu, 0xF3u, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x00u, 0x00u
    };
    FILE *input = fopen(path, "r");
    if (input == NULL) {
        fprintf(stderr, "census: schedule-open-failed\n");
        return 0;
    }

    oddytwo_input_state running;
    memset(&running, 0, sizeof(running));
    size_t count = 0u;
    uint64_t previous_tick = 0u;
    int have_previous = 0;
    char line[256];
    int ok = 1;

    while (ok && fgets(line, sizeof(line), input) != NULL) {
        size_t length = strlen(line);
        if (length > 0u && line[length - 1u] != '\n' && feof(input) == 0) {
            fprintf(stderr, "census: schedule-line-too-long\n");
            ok = 0;
            break;
        }
        char *comment = strchr(line, '#');
        if (comment != NULL) *comment = '\0';

        char *tick_text = strtok(line, " \t\r\n");
        if (tick_text == NULL) continue;
        char *kind = strtok(NULL, " \t\r\n");
        char *first_text = strtok(NULL, " \t\r\n");
        char *second_text = strtok(NULL, " \t\r\n");
        char *extra = strtok(NULL, " \t\r\n");

        uint64_t tick = 0u;
        uint64_t first = 0u;
        uint64_t second = 0u;
        if (kind == NULL || first_text == NULL || second_text == NULL ||
            extra != NULL || !parse_u64(tick_text, &tick) ||
            !parse_u64(first_text, &first) ||
            !parse_u64(second_text, &second)) {
            fprintf(stderr, "census: schedule-malformed-line\n");
            ok = 0;
            break;
        }
        if (have_previous != 0 && tick < previous_tick) {
            fprintf(stderr, "census: schedule-decreasing-tick\n");
            ok = 0;
            break;
        }
        previous_tick = tick;
        have_previous = 1;

        if (strcmp(kind, "key") == 0) {
            if (first > 7u || second > 0xFFu) {
                fprintf(stderr, "census: schedule-invalid-key\n");
                ok = 0;
                break;
            }
            if ((second & (uint8_t)~row_masks[first]) != 0u) {
                fprintf(stderr, "census: schedule-invalid-key-mask\n");
                ok = 0;
                break;
            }
            running.keyboard_rows[first] = (uint8_t)second;
        } else if (strcmp(kind, "joy") == 0) {
            if (first > 1u || second > 0x1Fu) {
                fprintf(stderr, "census: schedule-invalid-joystick\n");
                ok = 0;
                break;
            }
            running.joystick_ports[first] = (uint8_t)second;
        } else {
            fprintf(stderr, "census: schedule-unknown-kind\n");
            ok = 0;
            break;
        }

        if (count >= ODDYTWO_INPUT_QUEUE_CAPACITY) {
            fprintf(stderr, "census: schedule-too-many-records\n");
            ok = 0;
            break;
        }
        memset(&events[count], 0, sizeof(events[count]));
        events[count].guest_tick = tick;
        events[count].state = running;
        ++count;
    }

    if (ferror(input) != 0) {
        fprintf(stderr, "census: schedule-read-failed\n");
        ok = 0;
    }
    fclose(input);
    if (ok == 0) return 0;
    *out_count = count;
    return 1;
}

static void print_digest(FILE *out, const uint8_t digest[32])
{
    static const char hex[] = "0123456789abcdef";
    for (size_t index = 0u; index < 32u; ++index) {
        fputc(hex[digest[index] >> 4], out);
        fputc(hex[digest[index] & 0x0Fu], out);
    }
}

static const char *status_name(oddytwo_status status)
{
    switch (status) {
    case ODDYTWO_STATUS_OK: return "ok";
    case ODDYTWO_STATUS_INVALID_ARGUMENT: return "invalid-argument";
    case ODDYTWO_STATUS_INVALID_MEDIA: return "invalid-media";
    case ODDYTWO_STATUS_NO_MEMORY: return "no-memory";
    case ODDYTWO_STATUS_BUFFER_TOO_SMALL: return "buffer-too-small";
    case ODDYTWO_STATUS_UNSUPPORTED: return "unsupported";
    case ODDYTWO_STATUS_NO_DATA: return "no-data";
    case ODDYTWO_STATUS_INPUT_QUEUE_FULL: return "input-queue-full";
    case ODDYTWO_STATUS_DIGEST_MISMATCH: return "digest-mismatch";
    default: return "unknown";
    }
}

static void drain_outputs(oddytwo_machine *machine, uint8_t *pixels,
                          oddytwo_audio_sample *samples,
                          census_result *result)
{
    size_t capacity = ODDYTWO_VIDEO_FRAME_BYTES;
    oddytwo_video_frame_info frame_info;
    if (oddytwo_machine_copy_video(machine, pixels, &capacity, &frame_info) ==
        ODDYTWO_STATUS_OK) {
        ++result->video_frames;
    }

    size_t count = 0u;
    if (oddytwo_machine_read_audio(machine, samples,
                                   ODDYTWO_AUDIO_QUEUE_CAPACITY, &count) ==
        ODDYTWO_STATUS_OK) {
        result->audio_samples += (uint64_t)count;
    }
}

static void observe(oddytwo_machine *machine, census_result *result)
{
    oddytwo_vdc_observation observation;
    oddytwo_machine_test_copy_vdc_observation(machine, &observation);
    if (observation.unhandled_read_seen != 0u && result->read_seen == 0) {
        result->read_seen = 1;
        result->read_address = observation.unhandled_read_address;
    }
    if (observation.unhandled_write_seen != 0u && result->write_seen == 0) {
        result->write_seen = 1;
        result->write_address = observation.unhandled_write_address;
    }
}

/* Register the six named PC watchpoints before the run. The census records
   the first guest tick at which each named PC executes, not a frame-boundary
   sample. */
static void register_checkpoints(oddytwo_machine *machine)
{
    oddytwo_machine_test_watch_pc(machine, CHECKPOINT_WAITVSYNC_PC);
    oddytwo_machine_test_watch_pc(machine, CHECKPOINT_GETKEYSTROKE_PC);
    oddytwo_machine_test_watch_pc(machine, CHECKPOINT_SELECT_GAME_PC);
    oddytwo_machine_test_watch_pc(machine, CHECKPOINT_CART_ENTRY_PC);
    oddytwo_machine_test_watch_pc(machine, CHECKPOINT_CART_START_PC);
    oddytwo_machine_test_watch_pc(machine, CHECKPOINT_CLOCK_DA_PC);
}

static void collect_checkpoints(oddytwo_machine *machine, census_result *result)
{
    uint64_t tick = 0u;
    uint8_t accumulator = 0u;
    if (oddytwo_machine_test_watch_result(machine, CHECKPOINT_WAITVSYNC_PC,
                                          &tick, NULL)) {
        result->waitvsync_seen = 1;
        result->waitvsync_tick = tick;
    }
    if (oddytwo_machine_test_watch_result(machine, CHECKPOINT_GETKEYSTROKE_PC,
                                          &tick, NULL)) {
        result->getkeystroke_seen = 1;
        result->getkeystroke_tick = tick;
    }
    if (oddytwo_machine_test_watch_result(machine, CHECKPOINT_SELECT_GAME_PC,
                                          &tick, NULL)) {
        result->select_game_seen = 1;
        result->select_game_tick = tick;
    }
    if (oddytwo_machine_test_watch_result(machine, CHECKPOINT_CART_ENTRY_PC,
                                          &tick, &accumulator)) {
        result->cart_entry_seen = 1;
        result->cart_entry_tick = tick;
        result->cart_entry_accumulator_seen = 1;
        result->cart_entry_accumulator = accumulator;
    }
    if (oddytwo_machine_test_watch_result(machine, CHECKPOINT_CART_START_PC,
                                          &tick, NULL)) {
        result->cart_start_seen = 1;
        result->cart_start_tick = tick;
    }
    if (oddytwo_machine_test_watch_result(machine, CHECKPOINT_CLOCK_DA_PC,
                                          &tick, NULL)) {
        result->clock_da_seen = 1;
        result->clock_da_tick = tick;
    }
}

static int run_census(oddytwo_machine *machine, const census_options *options,
                      census_result *result)
{
    const uint64_t target = options->frames * (uint64_t)TICKS_PER_FRAME_CEIL;
    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_audio_sample samples[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    uint64_t current_tick = 0u;
    uint64_t total_work = 0u;
    unsigned no_progress = 0u;
    result->stop_reason = "target-reached";

    for (;;) {
        if (current_tick >= target) {
            result->stop_reason = "target-reached";
            break;
        }
        if (total_work >= options->work_limit) {
            result->stop_reason = "work-limit";
            break;
        }

        uint64_t remaining_target = target - current_tick;
        uint64_t remaining_work = options->work_limit - total_work;
        uint64_t slice = remaining_target;
        if (slice > (uint64_t)SLICE_TICKS) slice = (uint64_t)SLICE_TICKS;
        if (slice > remaining_work) slice = remaining_work;

        oddytwo_run_result run;
        if (oddytwo_machine_run_until(machine, current_tick + slice, slice,
                                      &run) != ODDYTWO_STATUS_OK) {
            return 0;
        }

        drain_outputs(machine, pixels, samples, result);
        observe(machine, result);

        current_tick += run.guest_ticks;
        total_work += run.work_units;
        result->guest_ticks = current_tick;
        result->work_units = total_work;
        result->instructions += run.instructions;
        result->input_events_applied += run.applied_input_events;

        if (run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE) {
            result->stop_reason = "unsupported-opcode";
            result->trap_seen = 1;
            result->trap_pc = run.trap_pc;
            result->trap_opcode = run.trap_opcode;
            break;
        }
        if (run.guest_ticks == 0u && run.work_units == 0u) {
            ++no_progress;
            if (no_progress >= MAX_NO_PROGRESS) {
                result->stop_reason = "no-progress";
                break;
            }
        } else {
            no_progress = 0u;
        }
    }
    return 1;
}

static void write_integer_field(FILE *out, const char *name, int present,
                                uint64_t value, int trailing_comma)
{
    fprintf(out, "      \"%s\": ", name);
    if (present != 0) fprintf(out, "%" PRIu64, value);
    else fprintf(out, "null");
    fprintf(out, trailing_comma != 0 ? ",\n" : "\n");
}

static void write_report(FILE *out, const census_options *options,
                         const oddytwo_stock_media *media,
                         const census_result *result)
{
    fprintf(out, "{\n");
    fprintf(out, "  \"schema\": \"oddytwo-stock-census-v1\",\n");
    fprintf(out, "  \"status\": \"run\",\n");
    fprintf(out, "  \"media\": {\n");
    fprintf(out, "    \"bios_bytes\": %zu,\n",
            (size_t)ODDYTWO_SHIM_BYTES);
    fprintf(out, "    \"bios_sha256\": \"");
    print_digest(out, media->bios_digest.bytes);
    fprintf(out, "\",\n");
    fprintf(out, "    \"charset_bytes\": %zu,\n",
            (size_t)ODDYTWO_CHARACTER_BYTES);
    fprintf(out, "    \"charset_sha256\": \"");
    print_digest(out, media->character_digest.bytes);
    fprintf(out, "\",\n");
    fprintf(out, "    \"cartridge_bytes\": %zu,\n",
            (size_t)ODDYTWO_CARTRIDGE_BYTES);
    fprintf(out, "    \"cartridge_sha256\": \"");
    print_digest(out, media->cartridge_digest.bytes);
    fprintf(out, "\"\n");
    fprintf(out, "  },\n");
    fprintf(out, "  \"limits\": {\n");
    fprintf(out, "    \"frames\": %" PRIu64 ",\n", options->frames);
    fprintf(out, "    \"work_limit\": %" PRIu64 "\n", options->work_limit);
    fprintf(out, "  },\n");
    fprintf(out, "  \"result\": {\n");
    fprintf(out, "    \"stop_reason\": \"%s\",\n", result->stop_reason);
    fprintf(out, "    \"guest_ticks\": %" PRIu64 ",\n", result->guest_ticks);
    fprintf(out, "    \"work_units\": %" PRIu64 ",\n", result->work_units);
    fprintf(out, "    \"instructions\": %" PRIu64 ",\n", result->instructions);
    fprintf(out, "    \"video_frames\": %" PRIu64 ",\n", result->video_frames);
    fprintf(out, "    \"audio_samples\": %" PRIu64 ",\n", result->audio_samples);
    fprintf(out, "    \"input_events_applied\": %" PRIu64 ",\n",
            result->input_events_applied);
    if (result->trap_seen != 0) {
        fprintf(out, "    \"first_trap\": {\"pc\": %u, \"opcode\": %u},\n",
                (unsigned)result->trap_pc, (unsigned)result->trap_opcode);
    } else {
        fprintf(out, "    \"first_trap\": null,\n");
    }
    if (result->read_seen != 0) {
        fprintf(out, "    \"unhandled_vdc_read\": %u,\n",
                (unsigned)result->read_address);
    } else {
        fprintf(out, "    \"unhandled_vdc_read\": null,\n");
    }
    if (result->write_seen != 0) {
        fprintf(out, "    \"unhandled_vdc_write\": %u,\n",
                (unsigned)result->write_address);
    } else {
        fprintf(out, "    \"unhandled_vdc_write\": null,\n");
    }
    fprintf(out, "    \"checkpoints\": {\n");
    write_integer_field(out, "waitvsync_tick", result->waitvsync_seen,
                        result->waitvsync_tick, 1);
    write_integer_field(out, "getkeystroke_tick", result->getkeystroke_seen,
                        result->getkeystroke_tick, 1);
    write_integer_field(out, "select_game_tick", result->select_game_seen,
                        result->select_game_tick, 1);
    write_integer_field(out, "cart_entry_tick", result->cart_entry_seen,
                        result->cart_entry_tick, 1);
    write_integer_field(out, "cart_start_tick", result->cart_start_seen,
                        result->cart_start_tick, 1);
    write_integer_field(out, "clock_da_tick", result->clock_da_seen,
                        result->clock_da_tick, 1);
    write_integer_field(out, "select_game_frame", result->select_game_seen,
                        result->select_game_seen != 0
                            ? result->select_game_tick /
                                  (uint64_t)TICKS_PER_FRAME_CEIL
                            : 0u,
                        1);
    write_integer_field(out, "cart_entry_accumulator",
                        result->cart_entry_accumulator_seen,
                        result->cart_entry_accumulator, 0);
    fprintf(out, "    }\n");
    fprintf(out, "  }\n");
    fprintf(out, "}\n");
}

int main(int argc, char **argv)
{
    census_options options;
    memset(&options, 0, sizeof(options));
    options.frames = DEFAULT_FRAMES;
    options.work_limit = DEFAULT_WORK_LIMIT;

    if (!parse_arguments(argc, argv, &options) || options.bios_path == NULL ||
        options.cart_path == NULL || options.charset_path == NULL ||
        options.bios_digest == NULL || options.cart_digest == NULL ||
        options.charset_digest == NULL ||
        options.frames > UINT64_MAX / (uint64_t)TICKS_PER_FRAME_CEIL) {
        fprintf(stderr,
                "usage: %s --bios <path> --cart <path> --charset <path> "
                "--bios-digest <hex> --cart-digest <hex> "
                "--charset-digest <hex> [--frames N] [--work-limit N] "
                "[--schedule <path>] [--output <path>]\n",
                argv[0]);
        return 2;
    }

    uint8_t bios[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t charset[ODDYTWO_CHARACTER_BYTES];
    if (!read_exact(options.bios_path, bios, sizeof(bios)) ||
        !read_exact(options.cart_path, cartridge, sizeof(cartridge)) ||
        !read_exact(options.charset_path, charset, sizeof(charset))) {
        fprintf(stderr, "census: could not read exact 1024/2048/512-byte media\n");
        return 1;
    }

    /* Parse and stage the deterministic schedule before any run. No default
       key or joystick is ever injected; an absent schedule means no input. */
    oddytwo_input_event schedule_events[ODDYTWO_INPUT_QUEUE_CAPACITY];
    size_t schedule_count = 0u;
    if (options.schedule_path != NULL &&
        !parse_schedule(options.schedule_path, schedule_events, &schedule_count)) {
        return 2;
    }

    oddytwo_stock_media media;
    memset(&media, 0, sizeof(media));    media.config.profile_id = ODDYTWO_PROFILE_STOCK_NTSC_8244;
    media.config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    media.config.shim_route_id = ODDYTWO_ROUTE_STOCK_NTSC_BIOS;
    media.config.cartridge_route_id = ODDYTWO_ROUTE_STOCK_CARTRIDGE;
    media.config.shim.data = bios;
    media.config.shim.size = sizeof(bios);
    media.config.cartridge.data = cartridge;
    media.config.cartridge.size = sizeof(cartridge);
    media.characters.route_id = ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE;
    media.characters.table.data = charset;
    media.characters.table.size = sizeof(charset);
    if (!parse_digest(options.bios_digest, media.bios_digest.bytes) ||
        !parse_digest(options.cart_digest, media.cartridge_digest.bytes) ||
        !parse_digest(options.charset_digest, media.character_digest.bytes)) {
        fprintf(stderr, "census: expected SHA-256 digests must be 64 hex digits\n");
        return 2;
    }

    oddytwo_machine *machine = NULL;
    oddytwo_status status = oddytwo_machine_create_stock(&media, &machine);
    if (status != ODDYTWO_STATUS_OK) {
        fprintf(stderr, "census: admission refused: %s\n", status_name(status));
        return 1;
    }

    census_result result;
    memset(&result, 0, sizeof(result));
    if (schedule_count > 0u) {
        oddytwo_status enqueue_status =
            oddytwo_machine_enqueue_input(machine, schedule_events, schedule_count);
        if (enqueue_status != ODDYTWO_STATUS_OK) {
            fprintf(stderr, "census: schedule-enqueue-refused: %s\n",
                    status_name(enqueue_status));
            oddytwo_machine_destroy(machine);
            return 1;
        }
    }
    register_checkpoints(machine);
    int completed = run_census(machine, &options, &result);
    if (completed) collect_checkpoints(machine, &result);
    oddytwo_machine_destroy(machine);
    if (!completed) {
        fprintf(stderr, "census: bounded run failed\n");
        return 1;
    }

    FILE *out = stdout;
    if (options.output_path != NULL) {
        out = fopen(options.output_path, "wb");
        if (out == NULL) {
            fprintf(stderr, "census: could not open output path\n");
            return 1;
        }
    }
    write_report(out, &options, &media, &result);
    if (options.output_path != NULL && fclose(out) != 0) {
        fprintf(stderr, "census: could not close output path\n");
        return 1;
    }
    return 0;
}
