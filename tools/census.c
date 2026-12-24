#include "oddytwo/machine.h"

#include "vdc8244.h"
#include "cpu8048.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The census is a testing-build tool: it drives one machine in bounded slices,
   drains completed A/V each slice, and records only metadata (sizes, digests,
   PCs, opcodes, register addresses, counts, derived position/accumulator/score
   integers and stop reasons). The score path performs a controlled
   named-address read before and after the run that yields only an integer,
   which is distinct from reporting guest bytes. The report never carries
   register dumps, RAM dumps, frame pixels or media bytes. */

typedef struct oddytwo_machine_test_state {
    uint64_t guest_ticks;
    oddytwo_cpu cpu;
    uint8_t external_ram[128];
    uint8_t vdc_sprite_shape_80;
    uint8_t vdc_display_enabled;
    oddytwo_input_state held_input;
    oddytwo_input_event input_queue[ODDYTWO_INPUT_QUEUE_CAPACITY];
    size_t input_head;
    size_t input_count;
    oddytwo_vdc vdc;
} oddytwo_machine_test_state;
void oddytwo_machine_test_copy_state(const oddytwo_machine *, oddytwo_machine_test_state *);

void oddytwo_machine_test_copy_vdc_observation(
    const oddytwo_machine *machine,
    oddytwo_vdc_observation *out_observation);
void oddytwo_machine_test_watch_pc(oddytwo_machine *machine, uint16_t pc);
int oddytwo_machine_test_watch_result(const oddytwo_machine *machine, uint16_t pc,
                                      uint64_t *out_tick,
                                      uint8_t *out_accumulator);
void oddytwo_machine_test_copy_character_registers(
    const oddytwo_machine *machine,
    uint8_t out_registers[ODDYTWO_VDC_REGULAR_CHARACTERS]
                        [ODDYTWO_VDC_REGULAR_CHARACTER_REGISTERS]);
oddytwo_status oddytwo_machine_test_read_external_ram(
    const oddytwo_machine *machine,
    uint8_t *out_bytes,
    size_t *inout_capacity);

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
    CHECKPOINT_CLOCK_DA_PC = 0x1CA,
    CENSUS_EXTERNAL_RAM_BYTES = 128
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
    int score_enabled;
    uint64_t score_address;
    uint64_t score_bytes;
    int score_external;
    int replay;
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
    uint64_t quad_nonoff_writes;
    uint64_t object_writes_display_enabled;
    uint64_t grid_writes_grid_enabled;
    int sprite_seen;
    uint8_t sprite0_x_min;
    uint8_t sprite0_x_max;
    int beam_x_seen;
    uint8_t beam_x_min;
    uint8_t beam_x_max;
    int beam_y_seen;
    uint8_t beam_y_min;
    uint8_t beam_y_max;
    uint64_t glyph_cells;
    uint64_t glyph_mismatches;
    uint8_t glyph_registers[ODDYTWO_VDC_REGULAR_CHARACTERS]
                           [ODDYTWO_VDC_REGULAR_CHARACTER_REGISTERS];
    int glyph_registers_valid;
    int score_present;
    uint64_t score_before;
    uint64_t score_after;
    int64_t score_delta;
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
        } else if (strcmp(name, "--score-address") == 0) {
            if (!parse_u64(value, &options->score_address)) return 0;
            options->score_enabled = 1;
        } else if (strcmp(name, "--score-bytes") == 0) {
            if (!parse_u64(value, &options->score_bytes) ||
                options->score_bytes < 1u || options->score_bytes > 3u) {
                return 0;
            }
        } else if (strcmp(name, "--score-space") == 0) {
            if (strcmp(value, "internal") == 0) {
                options->score_external = 0;
            } else if (strcmp(value, "external") == 0) {
                options->score_external = 1;
            } else {
                return 0;
            }
        } else if (strcmp(name, "--replay") == 0) {
            if (strcmp(value, "local") != 0) return 0;
            options->replay = 1;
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
        /* Snapshot the character registers when the frame is drained so the
           glyph oracle compares a register/frame pair from the same boundary,
           not the post-run register state. */
        oddytwo_machine_test_copy_character_registers(machine,
                                                      result->glyph_registers);
        result->glyph_registers_valid = 1;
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
    result->quad_nonoff_writes = observation.quad_nonoff_writes;
    result->object_writes_display_enabled =
        observation.object_writes_display_enabled;
    result->grid_writes_grid_enabled = observation.grid_writes_grid_enabled;
    if (observation.sprite_seen != 0u) {
        result->sprite_seen = 1;
        result->sprite0_x_min = observation.sprite0_x_min;
        result->sprite0_x_max = observation.sprite0_x_max;
    }
    if (observation.beam_x_seen != 0u) {
        result->beam_x_seen = 1;
        result->beam_x_min = observation.beam_x_min;
        result->beam_x_max = observation.beam_x_max;
    }
    if (observation.beam_y_seen != 0u) {
        result->beam_y_seen = 1;
        result->beam_y_min = observation.beam_y_min;
        result->beam_y_max = observation.beam_y_max;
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

/* Count the SELECT GAME character cells at Y=70h and X=28h..78h, and prove
   each rendered glyph matches the owner charset. The comparison reproduces
   the renderer's regular-character geometry exactly, then checks the retained
   last completed frame against the character registers snapshotted when that
   frame was drained: a set glyph bit must render the cell's character color.
   Clear bits are not compared, so an overlapping sprite, grid or quad of the
   same color cannot cause a false mismatch. Registers are captured at the
   drain boundary, so a guest rewrite between publication and drain is a
   documented tolerance. Only counts and mismatches are reported. */
/* Registers are passed flattened: qualifying a pointer-to-array parameter
   const is rejected by GCC 12's -Wpedantic before C2X even though the caller's
   array is never modified. */
static void observe_glyphs(const uint8_t *charset, const uint8_t *frame,
                           const uint8_t *registers,
                           census_result *result)
{
    static const uint8_t target_x[11] = {
        0x28u, 0x30u, 0x38u, 0x40u, 0x48u, 0x50u, 0x58u,
        0x60u, 0x68u, 0x70u, 0x78u
    };
    if (charset == NULL || frame == NULL || registers == NULL || result == NULL) {
        return;
    }

    for (size_t character = 0u; character < ODDYTWO_VDC_REGULAR_CHARACTERS;
         ++character) {
        const uint8_t *cell =
            registers + character * ODDYTWO_VDC_REGULAR_CHARACTER_REGISTERS;
        uint16_t y = cell[0];
        uint16_t x = cell[1];
        if (y != 0x70u) continue;
        int selected = 0;
        for (size_t index = 0u; index < 11u; ++index) {
            if (x == target_x[index]) { selected = 1; break; }
        }
        if (selected == 0) continue;

        ++result->glyph_cells;

        uint8_t pointer_byte = cell[2];
        uint8_t color = cell[3];
        uint16_t x_start = (uint16_t)(2u * ((uint16_t)x + 5u));
        uint16_t row_count = (uint16_t)(
            7u - (((y >> 1u) + pointer_byte) & 0x07u));
        if (row_count == 0u) row_count = 8u;
        uint16_t table_base = (uint16_t)pointer_byte |
                              (uint16_t)((uint16_t)(color & 0x01u) << 8u);
        uint8_t expected = (uint8_t)(8u + ((color >> 1u) & 0x07u));
        int mismatched = 0;

        for (uint16_t line = y;
             line < (uint16_t)(y + row_count * 2u) && mismatched == 0;
             ++line) {
            uint16_t relative_row = (uint16_t)((line - y) / 2u);
            uint16_t table_offset = (uint16_t)(
                (table_base + (y >> 1u) + relative_row) & 0x01FFu);
            uint8_t row_bits = charset[table_offset];
            for (uint16_t dot = x_start;
                 dot < (uint16_t)(x_start + 16u); ++dot) {
                uint16_t column = (uint16_t)((dot - x_start) / 2u);
                int bit_set =
                    (row_bits & (uint8_t)(0x80u >> column)) != 0u;
                uint8_t actual = frame[(size_t)line * ODDYTWO_VIDEO_STRIDE_BYTES +
                                       (size_t)dot];
                if (bit_set != 0 && actual != expected) { mismatched = 1; break; }
            }
        }
        if (mismatched != 0) ++result->glyph_mismatches;
    }
}

/* Controlled named-address read: copy the selected RAM space into a local
   buffer, extract the requested bytes and decode them as little-endian packed
   BCD. Only the resulting integer is retained; no RAM byte is reported. */
static int read_score(oddytwo_machine *machine, const census_options *options,
                      uint64_t *out_score)
{
    uint8_t bytes[128];
    size_t capacity = sizeof(bytes);
    oddytwo_status status;
    if (options->score_external != 0) {
        status = oddytwo_machine_test_read_external_ram(machine, bytes, &capacity);
    } else {
        status = oddytwo_machine_read_ram(machine, bytes, &capacity);
    }
    if (status != ODDYTWO_STATUS_OK) return 0;

    uint64_t value = 0u;
    uint64_t scale = 1u;
    for (uint64_t index = 0u; index < options->score_bytes; ++index) {
        uint8_t byte = bytes[options->score_address + index];
        value += (uint64_t)(((byte >> 4u) & 0x0Fu) * 10u +
                            (byte & 0x0Fu)) * scale;
        scale *= 100u;
    }
    *out_score = value;
    return 1;
}

static int run_census(oddytwo_machine *machine, const census_options *options,
                      const uint8_t *charset, census_result *result)
{
    const uint64_t target = options->frames * (uint64_t)TICKS_PER_FRAME_CEIL;
    /* The last drained frame persists across slices so the glyph comparison
       can run once after the loop; it is never reported. */
    uint8_t last_frame[ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_audio_sample samples[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    uint64_t current_tick = 0u;
    uint64_t total_work = 0u;
    unsigned no_progress = 0u;
    memset(last_frame, 0, sizeof(last_frame));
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

        drain_outputs(machine, last_frame, samples, result);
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

    if (result->glyph_registers_valid != 0) {
        observe_glyphs(charset, last_frame, &result->glyph_registers[0][0],
                       result);
    }
    return 1;
}

/* The two machines are stepped and drained at identical boundaries. Compare
   individual fields rather than structure padding; no guest bytes leave memory. */
static int replay_outputs_equal(oddytwo_machine *a, oddytwo_machine *b,
                                uint64_t *frames, uint64_t *samples)
{
    uint8_t pixels_a[ODDYTWO_VIDEO_FRAME_BYTES], pixels_b[ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_video_frame_info va, vb;
    size_t ca = sizeof(pixels_a), cb = sizeof(pixels_b);
    oddytwo_status sa = oddytwo_machine_copy_video(a, pixels_a, &ca, &va);
    oddytwo_status sb = oddytwo_machine_copy_video(b, pixels_b, &cb, &vb);
    if (sa != sb || ca != cb) return 0;
    if (sa == ODDYTWO_STATUS_OK) {
        if (va.sequence != vb.sequence ||
            va.completion_guest_tick != vb.completion_guest_tick ||
            memcmp(pixels_a, pixels_b, ca) != 0) return 0;
        ++*frames;
    } else if (sa != ODDYTWO_STATUS_NO_DATA) return 0;

    oddytwo_audio_sample aa[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    oddytwo_audio_sample ab[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    ca = cb = 0u;
    sa = oddytwo_machine_read_audio(a, aa, ODDYTWO_AUDIO_QUEUE_CAPACITY, &ca);
    sb = oddytwo_machine_read_audio(b, ab, ODDYTWO_AUDIO_QUEUE_CAPACITY, &cb);
    if (sa != sb || ca != cb ||
        (sa != ODDYTWO_STATUS_OK && sa != ODDYTWO_STATUS_NO_DATA)) return 0;
    for (size_t i = 0u; i < ca; ++i) {
        if (aa[i].sequence != ab[i].sequence || aa[i].guest_tick != ab[i].guest_tick ||
            aa[i].value != ab[i].value) return 0;
    }
    *samples += ca;
    return 1;
}

static int replay_run(const oddytwo_stock_media *media, const census_options *options,
                      const oddytwo_input_event *events, size_t count)
{
    const uint64_t checkpoint = 65536u;
    const uint64_t target = options->frames * (uint64_t)TICKS_PER_FRAME_CEIL;
    oddytwo_machine *control = NULL, *source = NULL, *restored = NULL;
    uint8_t *save = NULL;
    size_t save_size = 0u;
    uint64_t tick = 0u, work = 0u, frames = 0u, samples = 0u, applied = 0u;
    uint64_t checkpoint_score = 0u, last_score = 0u;
    int changed = 0, ok = 0, motion_seen = 0;
    uint8_t min_x = 255u, max_x = 0u;
    oddytwo_machine_test_state *state_a = malloc(sizeof(*state_a));
    oddytwo_machine_test_state *state_b = malloc(sizeof(*state_b));
    if (state_a == NULL || state_b == NULL || options->frames != 3600u ||
        options->work_limit != 25000000u || options->score_enabled == 0 ||
        options->score_external == 0 || options->score_address != 0x13u ||
        options->score_bytes != 1u || count != 218u ||
        oddytwo_machine_create_stock(media, &control) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_create_stock(media, &source) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_enqueue_input(control, events, count) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_enqueue_input(source, events, count) != ODDYTWO_STATUS_OK) goto done;
    while (tick < target) {
        uint64_t end = tick + SLICE_TICKS;
        if (end > target) end = target;
        if (tick < checkpoint && end > checkpoint) end = checkpoint;
        oddytwo_run_result a, b;
        if (oddytwo_machine_run_until(control, end, end - tick, &a) != ODDYTWO_STATUS_OK ||
            oddytwo_machine_run_until(source, end, end - tick, &b) != ODDYTWO_STATUS_OK ||
            a.status != b.status || a.stop_reason != b.stop_reason ||
            a.guest_ticks != b.guest_ticks || a.work_units != b.work_units ||
            a.instructions != b.instructions || a.applied_input_events != b.applied_input_events ||
            a.trap_pc != b.trap_pc || a.trap_opcode != b.trap_opcode ||
            a.stop_reason != ODDYTWO_STOP_TARGET_REACHED || a.guest_ticks != end - tick ||
            !replay_outputs_equal(control, source, &frames, &samples)) goto done;
        tick += a.guest_ticks;
        work += a.work_units;
        applied += a.applied_input_events;
        uint64_t score_a, score_b;
        if (!read_score(control, options, &score_a) || !read_score(source, options, &score_b) ||
            score_a != score_b) goto done;
        last_score = score_a;
        oddytwo_machine_test_copy_state(control, state_a);
        oddytwo_machine_test_copy_state(source, state_b);
        if (state_a->guest_ticks != tick || state_b->guest_ticks != tick ||
            state_a->vdc.sprite_x[0] != state_b->vdc.sprite_x[0]) goto done;
        /* F8 is the off-screen marker, not an active ship position. */
        if (tick > checkpoint && state_a->vdc.sprite_x[0] != 0xF8u) {
            uint8_t x = state_a->vdc.sprite_x[0];
            if (x < min_x) min_x = x;
            if (x > max_x) max_x = x;
            motion_seen = 1;
        }
        if (tick == checkpoint) {
            checkpoint_score = score_a;
            frames = samples = 0u;
            if (oddytwo_machine_export_save(source, NULL, &save_size) != ODDYTWO_STATUS_OK ||
                save_size == 0u || (save = malloc(save_size)) == NULL ||
                oddytwo_machine_export_save(source, save, &save_size) != ODDYTWO_STATUS_OK) goto done;
            oddytwo_machine_destroy(source);
            source = NULL;
            if (oddytwo_machine_create_stock(media, &restored) != ODDYTWO_STATUS_OK ||
                oddytwo_machine_restore_save(restored, save, save_size) != ODDYTWO_STATUS_OK) goto done;
            free(save);
            save = NULL;
            source = restored;
            restored = NULL;
        } else if (tick > checkpoint && score_a != checkpoint_score) changed = 1;
    }
    oddytwo_vdc_observation motion;
    oddytwo_machine_test_copy_vdc_observation(control, &motion);
    if (!changed || checkpoint_score != 0u || last_score != 3u ||
        !motion_seen || min_x >= max_x || !motion.sprite_seen ||
        motion.unhandled_read_seen || motion.unhandled_write_seen || applied != count ||
        work > options->work_limit || frames != 3590u || samples != 236009u) goto done;
    printf("local replay: matched through score change (%" PRIu64 " to %" PRIu64
           "), movement %u..%u, %" PRIu64 " frames and %" PRIu64 " audio samples\n",
           checkpoint_score, last_score, (unsigned)min_x, (unsigned)max_x, frames, samples);
    ok = 1;
done:
    free(state_a);
    free(state_b);
    free(save);
    oddytwo_machine_destroy(restored);
    oddytwo_machine_destroy(source);
    oddytwo_machine_destroy(control);
    return ok;
}

static void write_integer_field(FILE *out, const char *name, int present,
                                uint64_t value, int trailing_comma)
{
    fprintf(out, "      \"%s\": ", name);
    if (present != 0) fprintf(out, "%" PRIu64, value);
    else fprintf(out, "null");
    fprintf(out, trailing_comma != 0 ? ",\n" : "\n");
}

static void write_result_integer(FILE *out, const char *name, int present,
                                 uint64_t value, int trailing_comma)
{
    fprintf(out, "    \"%s\": ", name);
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
    fprintf(out, "    \"quad_nonoff_writes\": %" PRIu64 ",\n",
            result->quad_nonoff_writes);
    fprintf(out, "    \"object_writes_display_enabled\": %" PRIu64 ",\n",
            result->object_writes_display_enabled);
    fprintf(out, "    \"grid_writes_grid_enabled\": %" PRIu64 ",\n",
            result->grid_writes_grid_enabled);
    write_result_integer(out, "sprite0_x_min", result->sprite_seen,
                         result->sprite0_x_min, 1);
    write_result_integer(out, "sprite0_x_max", result->sprite_seen,
                         result->sprite0_x_max, 1);
    write_result_integer(out, "beam_x_min", result->beam_x_seen,
                         result->beam_x_min, 1);
    write_result_integer(out, "beam_x_max", result->beam_x_seen,
                         result->beam_x_max, 1);
    write_result_integer(out, "beam_y_min", result->beam_y_seen,
                         result->beam_y_min, 1);
    write_result_integer(out, "beam_y_max", result->beam_y_seen,
                         result->beam_y_max, 1);
    fprintf(out, "    \"select_game_glyph_cells\": %" PRIu64 ",\n",
            result->glyph_cells);
    fprintf(out, "    \"select_game_glyph_mismatches\": %" PRIu64 ",\n",
            result->glyph_mismatches);
    write_result_integer(out, "score_before", result->score_present,
                         result->score_before, 1);
    write_result_integer(out, "score_after", result->score_present,
                         result->score_after, 1);
    fprintf(out, "    \"score_delta\": ");
    if (result->score_present != 0) fprintf(out, "%" PRId64, result->score_delta);
    else fprintf(out, "null");
    fprintf(out, ",\n");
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
    options.score_bytes = 1u;
    options.score_external = 1;

    if (!parse_arguments(argc, argv, &options) || options.bios_path == NULL ||
        options.cart_path == NULL || options.charset_path == NULL ||
        options.bios_digest == NULL || options.cart_digest == NULL ||
        options.charset_digest == NULL ||
        options.frames > UINT64_MAX / (uint64_t)TICKS_PER_FRAME_CEIL) {
        fprintf(stderr,
                "usage: %s --bios <path> --cart <path> --charset <path> "
                "--bios-digest <hex> --cart-digest <hex> "
                "--charset-digest <hex> [--frames N] [--work-limit N] "
                "[--schedule <path>] [--score-address <hex>] [--score-bytes N] "
                "[--score-space internal|external] [--output <path>]\n",
                argv[0]);
        return 2;
    }

    uint64_t score_space_bytes = options.score_external != 0
        ? (uint64_t)CENSUS_EXTERNAL_RAM_BYTES
        : (uint64_t)ODDYTWO_RAM_BYTES;
    if (options.score_enabled != 0 &&
        (options.score_address >= score_space_bytes ||
         options.score_bytes > score_space_bytes - options.score_address)) {
        fprintf(stderr, "census: score range exceeds the selected RAM space\n");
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

    if (options.replay != 0) {
        if (!replay_run(&media, &options, schedule_events, schedule_count)) {
            fprintf(stderr, "census: local replay comparison failed\n");
            return 1;
        }
        return 0;
    }

    oddytwo_machine *machine = NULL;
    oddytwo_status status = oddytwo_machine_create_stock(&media, &machine);
    if (status != ODDYTWO_STATUS_OK) {
        fprintf(stderr, "census: admission refused: %s\n", status_name(status));
        return 1;
    }

    census_result result;
    memset(&result, 0, sizeof(result));
    if (options.score_enabled != 0) {
        uint64_t before = 0u;
        if (!read_score(machine, &options, &before)) {
            fprintf(stderr, "census: score-before-read-failed\n");
            oddytwo_machine_destroy(machine);
            return 1;
        }
        result.score_present = 1;
        result.score_before = before;
    }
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
    int completed = run_census(machine, &options, charset, &result);
    if (completed) collect_checkpoints(machine, &result);
    if (completed && options.score_enabled != 0) {
        uint64_t after = 0u;
        if (!read_score(machine, &options, &after)) {
            fprintf(stderr, "census: score-after-read-failed\n");
            oddytwo_machine_destroy(machine);
            return 1;
        }
        result.score_after = after;
        result.score_delta = (int64_t)after - (int64_t)result.score_before;
    }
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
