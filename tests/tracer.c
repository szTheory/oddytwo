#include "oddytwo/machine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t shim_image[ODDYTWO_SHIM_BYTES] = {0x84u, 0x00u};
static const uint8_t input_tracer_shim[ODDYTWO_SHIM_BYTES] = {
    0x23u, 0xFBu, 0x39u, 0x23u, 0xF8u, 0x3Au, 0x0Au,
    0xB8u, 0x20u, 0xA0u, 0x04u, 0x0Au
};
static const uint8_t cartridge_image[ODDYTWO_CARTRIDGE_BYTES] = {
    0xB8u, 0x20u, 0x23u, 0x5Au, 0xA0u, 0x84u, 0x05u
};

static int expect_true(const char *case_name, int condition, const char *message)
{
    if (condition) return 1;
    fprintf(stderr, "%s: %s\n", case_name, message);
    return 0;
}

#define EXPECT(case_name, condition, message) \
    do { if (!expect_true((case_name), (condition), (message))) return 1; } while (0)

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

static oddytwo_status copy_identity(const oddytwo_machine *machine,
                                    oddytwo_identity *identity)
{
    size_t capacity = sizeof(*identity);
    memset(identity, 0, sizeof(*identity));
    return oddytwo_machine_copy_identity(machine, identity, &capacity);
}

static int identity_label_equals(const uint8_t *actual,
                                 size_t actual_size,
                                 const char *expected)
{
    size_t expected_size = strlen(expected);
    return actual_size == expected_size && memcmp(actual, expected, expected_size) == 0;
}

static int create_machine(const char *case_name,
                          const oddytwo_machine_config *config,
                          oddytwo_machine **machine)
{
    oddytwo_status status = oddytwo_machine_create(config, machine);
    return expect_true(case_name, status == ODDYTWO_STATUS_OK && *machine != NULL,
                       "valid copied route must create an owned machine");
}

static int read_ram(const char *case_name, const oddytwo_machine *machine, uint8_t ram[ODDYTWO_RAM_BYTES])
{
    size_t capacity = ODDYTWO_RAM_BYTES;
    return expect_true(case_name,
                       oddytwo_machine_read_ram(machine, ram, &capacity) == ODDYTWO_STATUS_OK &&
                           capacity == ODDYTWO_RAM_BYTES,
                       "64-byte diagnostic RAM read must succeed");
}

typedef struct input_guest_sample {
    uint8_t selector;
    uint8_t read_bus;
} input_guest_sample;

/*
 * Emit a short program in the internal reset shim. Bytes are independently
 * listed here as MOV A,#p1 (23 imm), OUTL P1,A (39), then for each sample
 * MOV A,#selector (23 imm), OUTL P2,A (3A), IN A,P2 (0A) or INS A,BUS (08),
 * MOV R0,#marker (B8 imm), MOV @R0,A (A0). The first read dispatches at tick 8;
 * each later read is nine ticks apart, and each stored byte is visible five
 * ticks after its read dispatch. The reader never derives its expected byte.
 */
static void build_input_guest_shim(uint8_t shim[ODDYTWO_SHIM_BYTES],
                                   uint8_t p1_latch,
                                   const input_guest_sample *samples,
                                   size_t sample_count)
{
    size_t cursor = 0u;
    memset(shim, 0, ODDYTWO_SHIM_BYTES);
    shim[cursor++] = 0x23u;
    shim[cursor++] = p1_latch;
    shim[cursor++] = 0x39u;
    for (size_t index = 0u; index < sample_count; ++index) {
        shim[cursor++] = 0x23u;
        shim[cursor++] = (uint8_t)(0xF8u | samples[index].selector);
        shim[cursor++] = 0x3Au;
        shim[cursor++] = samples[index].read_bus != 0u ? 0x08u : 0x0Au;
        shim[cursor++] = 0xB8u;
        shim[cursor++] = (uint8_t)(0x20u + index);
        shim[cursor++] = 0xA0u;
    }
}

static int run_input_guest(const char *case_name,
                           uint8_t p1_latch,
                           const input_guest_sample *samples,
                           size_t sample_count,
                           const oddytwo_input_event *events,
                           size_t event_count,
                           uint8_t ram[ODDYTWO_RAM_BYTES])
{
    uint8_t shim[ODDYTWO_SHIM_BYTES];
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    uint64_t target = 13u + 9u * (uint64_t)(sample_count - 1u);
    int failed = 0;

    build_input_guest_shim(shim, p1_latch, samples, sample_count);
    make_config(&config, shim, cartridge_image, "internal input shim", "literal input route");
    if (!create_machine(case_name, &config, &machine)) {
        failed = 1;
        goto cleanup;
    }
    if (event_count > 0u &&
        !expect_true(case_name,
                     oddytwo_machine_enqueue_input(machine, events, event_count) ==
                         ODDYTWO_STATUS_OK,
                     "valid timed input snapshots must be admitted")) {
        failed = 1;
        goto cleanup;
    }
    if (!expect_true(case_name,
                     oddytwo_machine_run_until(machine, target, target, &run) ==
                             ODDYTWO_STATUS_OK &&
                         run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                         run.guest_ticks == target && run.work_units == target &&
                         run.applied_input_events == event_count,
                     "bounded internal-shim scan must reach its final literal store")) {
        failed = 1;
        goto cleanup;
    }
    if (!read_ram(case_name, machine, ram)) failed = 1;
cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

static int expect_input_byte(const char *case_name,
                             const char *vector,
                             size_t sample,
                             uint8_t actual,
                             uint8_t expected)
{
    if (actual == expected) return 1;
    fprintf(stderr,
            "%s: input_literal_mismatch vector=%s sample=%zu expected=%02Xh actual=%02Xh\n",
            case_name, vector, sample, (unsigned)expected, (unsigned)actual);
    return 0;
}

static int case_guest_ram_progress(void)
{
    const char *case_name = "guest_ram_progress";
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    uint8_t expected = 0x5Au;
    const char *override = getenv("ODDYTWO_EXPECT_RAM");
    const char *guest_control = getenv("ODDYTWO_GUEST_CONTROL");
    uint8_t controlled_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    const uint8_t *selected_cartridge = cartridge_image;

    if (override != NULL && strcmp(override, "5B") == 0) expected = 0x5Bu;
    if (guest_control != NULL && strcmp(guest_control, "trap") == 0) {
        memcpy(controlled_cartridge, cartridge_image, sizeof(controlled_cartridge));
        controlled_cartridge[0] = 0x06u;
        selected_cartridge = controlled_cartridge;
    } else if (guest_control != NULL && strcmp(guest_control, "budget") != 0) {
        fprintf(stderr, "%s: unknown guest control '%s'\n", case_name, guest_control);
        return 2;
    }
    make_config(&config, shim_image, selected_cartridge,
                "original reset shim", "literal CPU tracer");
    EXPECT(case_name, create_machine(case_name, &config, &machine), "machine creation failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 7u,
                                     guest_control != NULL && strcmp(guest_control, "budget") == 0
                                         ? 5u : 128u,
                                     &run) == ODDYTWO_STATUS_OK,
           "bounded run to guest tick 7 failed");
    EXPECT(case_name, read_ram(case_name, machine, ram), "RAM observation failed");
    if (guest_control != NULL) {
        if (strcmp(guest_control, "budget") == 0 &&
            run.stop_reason == ODDYTWO_STOP_WORK_LIMIT && run.guest_ticks == 5u &&
            run.work_units == 5u && run.instructions < 4u && ram[0x20u] != 0x5Au) {
            fprintf(stderr,
                    "%s: guest_control_rejected: budget; stop=WORK_LIMIT ticks=%llu work=%llu ram20=%02Xh\n",
                    case_name, (unsigned long long)run.guest_ticks,
                    (unsigned long long)run.work_units, (unsigned)ram[0x20u]);
            oddytwo_machine_destroy(machine);
            return 1;
        }
        if (strcmp(guest_control, "trap") == 0 &&
            run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
            run.guest_ticks == 2u && run.work_units == 2u &&
            run.instructions == 1u && run.trap_pc == 0x400u &&
            run.trap_opcode == 0x06u) {
            fprintf(stderr,
                    "%s: guest_control_rejected: trap; stop=UNSUPPORTED_OPCODE pc=%03Xh opcode=%02Xh ticks=%llu work=%llu\n",
                    case_name, (unsigned)run.trap_pc, (unsigned)run.trap_opcode,
                    (unsigned long long)run.guest_ticks,
                    (unsigned long long)run.work_units);
            oddytwo_machine_destroy(machine);
            return 1;
        }
        fprintf(stderr,
                "%s: guest_control_unexpected_result: control=%s stop=%d ticks=%llu work=%llu pc=%03Xh opcode=%02Xh\n",
                case_name, guest_control, (int)run.stop_reason,
                (unsigned long long)run.guest_ticks,
                (unsigned long long)run.work_units, (unsigned)run.trap_pc,
                (unsigned)run.trap_opcode);
        oddytwo_machine_destroy(machine);
        return run.stop_reason == ODDYTWO_STOP_TARGET_REACHED ? 0 : 2;
    }
    if (ram[0x20u] != expected) {
        fprintf(stderr, "%s: expected RAM[20h]=%02Xh, got %02Xh\n",
                case_name, (unsigned)expected, (unsigned)ram[0x20u]);
        oddytwo_machine_destroy(machine);
        return 1;
    }
    EXPECT(case_name, run.guest_ticks == 7u && run.work_units == 7u,
           "tick 7 must report seven charged machine cycles and work units");
    EXPECT(case_name, run.stop_reason == ODDYTWO_STOP_TARGET_REACHED && run.instructions == 4u,
           "tick 7 must finish four fetched instructions at the exact target");
    oddytwo_machine_destroy(machine);

    uint8_t changed_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memcpy(changed_cartridge, cartridge_image, sizeof(changed_cartridge));
    changed_cartridge[3] = 0x6Bu;
    make_config(&config, shim_image, changed_cartridge, "original reset shim", "immediate variant");
    machine = NULL;
    EXPECT(case_name, create_machine(case_name, &config, &machine), "variant machine creation failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 7u, 128u, &run) == ODDYTWO_STATUS_OK,
           "variant run to guest tick 7 failed");
    EXPECT(case_name, read_ram(case_name, machine, ram), "variant RAM observation failed");
    EXPECT(case_name, ram[0x20u] == 0x6Bu,
           "changing only MOV A immediate from 5Ah to 6Bh must change guest RAM to 6Bh");
    oddytwo_machine_destroy(machine);

    uint8_t copy_program[] = {
        0x23u, 0xB7u, 0x39u,       /* select VDC */
        0xB8u, 0xA0u,              /* R0 = display control */
        0x23u, 0x00u, 0x90u,       /* explicitly disable display */
        0x80u, 0xB8u, 0x23u, 0xA0u, /* A0 reads back the disabled latch */
        0x23u, 0xAFu, 0x39u,       /* select RAM only to seed external memory */
        0xB8u, 0x6Au, 0x23u, 0x00u, 0x90u, /* seed external RAM[6Ah] */
        0xB9u, 0x80u,              /* R1 = sprite-shape byte */
        0x23u, 0xE7u, 0x39u,       /* select RAM-to-VDC copy */
        0x80u, 0x91u,              /* read RAM through R0, write VDC through R1 */
        0x23u, 0xB7u, 0x39u,       /* select VDC only */
        0xB8u, 0x80u, 0x80u,       /* read VDC[80h] */
        0xB8u, 0x21u, 0xA0u,       /* save VDC result at internal RAM[21h] */
        0x23u, 0xAFu, 0x39u,       /* select RAM only */
        0xB8u, 0x6Au, 0x80u,       /* independently read source RAM[6Ah] */
        0xB8u, 0x22u, 0xA0u,      /* save source result at RAM[22h] */
        0x23u, 0xB7u, 0x39u,       /* select VDC only */
        0xB8u, 0x81u, 0x23u, 0xA5u, 0x90u, 0x80u, /* ignored write, unadmitted read */
        0xB8u, 0x24u, 0xA0u        /* save released read at RAM[24h] */
    };
    static const uint8_t copy_cycle_listing[] = {
        2u, 2u, 2u, 2u, 2u, 2u, 2u, 1u,
        2u, 2u, 2u, 2u, 2u, 2u, 2u, 2u,
        2u, 2u, 2u, 2u, 2u, 2u, 2u, 1u,
        2u, 2u, 2u, 2u, 2u, 1u,
        2u, 2u, 2u, 2u, 2u, 2u, 2u, 1u
    };
    enum { COPY_GUEST_SEED_OFFSET = 18u };
    uint64_t copy_ticks = 9u; /* reset jump and the original marker path */
    for (size_t instruction = 0u;
         instruction < sizeof(copy_cycle_listing) / sizeof(copy_cycle_listing[0]);
         ++instruction) {
        copy_ticks += copy_cycle_listing[instruction];
    }
    if (copy_ticks != 81u) {
        fprintf(stderr, "%s: copy_cycle_manifest_mismatch expected=81_ticks actual=%llu\n",
                case_name, (unsigned long long)copy_ticks);
        return 1;
    }
    uint8_t copy_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memcpy(copy_cartridge, cartridge_image, sizeof(copy_cartridge));
    copy_cartridge[6u] = 0x07u; /* preserve the original marker, then continue at 0407h */

    for (size_t vector = 0u; vector < 2u; ++vector) {
        uint8_t seed = vector == 0u ? 0x5Au : 0xA6u;
        copy_program[COPY_GUEST_SEED_OFFSET] = seed;
        memcpy(&copy_cartridge[7u], copy_program, sizeof(copy_program));
        make_config(&config, shim_image, copy_cartridge,
                    "original reset shim", "literal MOVX copy route");
        machine = NULL;
        EXPECT(case_name, create_machine(case_name, &config, &machine),
               "MOVX copy guest machine creation failed");
        if (oddytwo_machine_run_until(machine, copy_ticks, 128u, &run) != ODDYTWO_STATUS_OK ||
            run.stop_reason != ODDYTWO_STOP_TARGET_REACHED || run.guest_ticks != copy_ticks ||
            run.work_units != copy_ticks ||
            run.instructions != 5u + sizeof(copy_cycle_listing) / sizeof(copy_cycle_listing[0])) {
            fprintf(stderr,
                    "%s: guest_movx_unavailable seed=%02Xh stop=%u trap=%03Xh/%02Xh ticks=%llu\n",
                    case_name, (unsigned)seed, (unsigned)run.stop_reason,
                    (unsigned)run.trap_pc, (unsigned)run.trap_opcode,
                    (unsigned long long)run.guest_ticks);
            oddytwo_machine_destroy(machine);
            return 1;
        }
        if (!read_ram(case_name, machine, ram)) {
            oddytwo_machine_destroy(machine);
            return 1;
        }
        if (ram[0x20u] != 0x5Au || ram[0x21u] != seed || ram[0x22u] != seed ||
            ram[0x23u] != 0x00u || ram[0x24u] != 0xFFu) {
            fprintf(stderr,
                    "%s: movx_copy_literal_mismatch seed=%02Xh marker=%02Xh vdc=%02Xh source=%02Xh a0=%02Xh other=%02Xh\n",
                    case_name, (unsigned)seed, (unsigned)ram[0x20u],
                    (unsigned)ram[0x21u], (unsigned)ram[0x22u],
                    (unsigned)ram[0x23u], (unsigned)ram[0x24u]);
            oddytwo_machine_destroy(machine);
            return 1;
        }
        oddytwo_machine_destroy(machine);
    }
    return 0;
}

typedef struct console_guest_program {
    uint8_t bytes[512];
    size_t byte_count;
    size_t instruction_count;
    uint64_t total_ticks;
    int overflow;
} console_guest_program;

static void console_emit_one(console_guest_program *program,
                             uint8_t opcode,
                             uint8_t machine_cycles)
{
    if (program->byte_count >= sizeof(program->bytes)) {
        program->overflow = 1;
        return;
    }
    program->bytes[program->byte_count++] = opcode;
    ++program->instruction_count;
    program->total_ticks += machine_cycles;
}

static void console_emit_immediate(console_guest_program *program,
                                   uint8_t opcode,
                                   uint8_t immediate,
                                   uint8_t machine_cycles)
{
    if (program->byte_count + 2u > sizeof(program->bytes)) {
        program->overflow = 1;
        return;
    }
    program->bytes[program->byte_count++] = opcode;
    program->bytes[program->byte_count++] = immediate;
    ++program->instruction_count;
    program->total_ticks += machine_cycles;
}

static void console_program_init(console_guest_program *program)
{
    memset(program, 0, sizeof(*program));
    /* Existing reset shim, marker path and jump to cartridge offset 7. */
    program->total_ticks = 9u;
}

static void console_set_accumulator(console_guest_program *program, uint8_t value)
{
    console_emit_immediate(program, 0x23u, value, 2u); /* MOV A,#data */
}

static void console_set_p1(console_guest_program *program, uint8_t value)
{
    console_set_accumulator(program, value);
    console_emit_one(program, 0x39u, 2u); /* OUTL P1,A */
}

static void console_set_r0(console_guest_program *program, uint8_t value)
{
    console_emit_immediate(program, 0xB8u, value, 2u); /* MOV R0,#data */
}

static void console_set_r1(console_guest_program *program, uint8_t value)
{
    console_emit_immediate(program, 0xB9u, value, 2u); /* MOV R1,#data */
}

static void console_write_r0(console_guest_program *program)
{
    console_emit_one(program, 0x90u, 2u); /* MOVX @R0,A */
}

static void console_write_r1(console_guest_program *program)
{
    console_emit_one(program, 0x91u, 2u); /* MOVX @R1,A */
}

static void console_read_r0(console_guest_program *program)
{
    console_emit_one(program, 0x80u, 2u); /* MOVX A,@R0 */
}

static void console_store_accumulator(console_guest_program *program,
                                      uint8_t internal_address)
{
    console_set_r0(program, internal_address);
    console_emit_one(program, 0xA0u, 1u); /* MOV @R0,A */
}

static void console_write_r0_literal(console_guest_program *program,
                                     uint8_t p1,
                                     uint8_t address,
                                     uint8_t value)
{
    console_set_p1(program, p1);
    console_set_accumulator(program, value);
    console_set_r0(program, address);
    console_write_r0(program);
}

static void console_read_r0_to_internal(console_guest_program *program,
                                        uint8_t p1,
                                        uint8_t address,
                                        uint8_t internal_address)
{
    console_set_p1(program, p1);
    console_set_r0(program, address);
    console_read_r0(program);
    console_store_accumulator(program, internal_address);
}

static int run_console_guest(const char *case_name,
                             const char *vector,
                             const console_guest_program *program,
                             uint8_t ram[ODDYTWO_RAM_BYTES])
{
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    int failed = 0;

    if (program->overflow != 0 || program->byte_count > sizeof(cartridge) - 7u) {
        fprintf(stderr, "%s: console_guest_program_overflow vector=%s\n", case_name, vector);
        return 1;
    }
    memcpy(cartridge, cartridge_image, sizeof(cartridge));
    cartridge[6u] = 0x07u;
    memcpy(&cartridge[7u], program->bytes, program->byte_count);
    make_config(&config, shim_image, cartridge, "original reset shim", vector);
    if (!create_machine(case_name, &config, &machine)) return 1;

    if (oddytwo_machine_run_until(machine, program->total_ticks,
                                   program->total_ticks, &run) != ODDYTWO_STATUS_OK ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED ||
        run.guest_ticks != program->total_ticks ||
        run.work_units != program->total_ticks ||
        run.instructions != 5u + program->instruction_count) {
        fprintf(stderr,
                "%s: console_guest_timing_mismatch vector=%s ticks=%llu/%llu instructions=%llu/%zu stop=%u\n",
                case_name, vector, (unsigned long long)run.guest_ticks,
                (unsigned long long)program->total_ticks,
                (unsigned long long)run.instructions,
                5u + program->instruction_count, (unsigned)run.stop_reason);
        failed = 1;
    } else if (!read_ram(case_name, machine, ram)) {
        failed = 1;
    }
    oddytwo_machine_destroy(machine);
    return failed;
}

static int expect_console_literals(const char *case_name,
                                   const char *vector,
                                   const uint8_t ram[ODDYTWO_RAM_BYTES],
                                   uint8_t first_internal_address,
                                   const uint8_t *expected,
                                   size_t count)
{
    for (size_t index = 0u; index < count; ++index) {
        uint8_t actual = ram[(size_t)first_internal_address + index];
        if (actual != expected[index]) {
            fprintf(stderr,
                    "%s: console_copy_literal_mismatch vector=%s marker=%02Xh expected=%02Xh actual=%02Xh\n",
                    case_name, vector, (unsigned)(first_internal_address + index),
                    (unsigned)expected[index], (unsigned)actual);
            return 0;
        }
    }
    return 1;
}

static int case_console_copy_guest(void)
{
    const char *case_name = "console_copy_guest";
    console_guest_program program;
    uint8_t ram[ODDYTWO_RAM_BYTES];

    /* Independent table rows: no select, VDC, RAM, overlap and copy. */
    console_program_init(&program);
    console_write_r0_literal(&program, 0xAFu, 0x6Au, 0x5Au);
    console_write_r0_literal(&program, 0xAFu, 0x00u, 0x26u);
    console_write_r0_literal(&program, 0xAFu, 0x7Fu, 0x7Bu);
    console_write_r0_literal(&program, 0xB7u, 0x80u, 0x34u);

    console_read_r0_to_internal(&program, 0xBFu, 0x6Au, 0x20u);
    console_write_r0_literal(&program, 0xBFu, 0x6Au, 0x11u);
    console_read_r0_to_internal(&program, 0xAFu, 0x6Au, 0x21u);

    console_read_r0_to_internal(&program, 0xB7u, 0x80u, 0x22u);
    console_write_r0_literal(&program, 0xB7u, 0x80u, 0x5Au);
    console_read_r0_to_internal(&program, 0xB7u, 0x80u, 0x23u);

    console_read_r0_to_internal(&program, 0xA7u, 0x6Au, 0x24u);
    console_write_r0_literal(&program, 0xA7u, 0x6Au, 0x96u);
    console_read_r0_to_internal(&program, 0xAFu, 0x6Au, 0x25u);

    console_set_p1(&program, 0xE7u);
    console_set_r0(&program, 0x6Au);
    console_read_r0(&program);
    console_set_r1(&program, 0x80u);
    console_write_r1(&program);
    console_read_r0_to_internal(&program, 0xB7u, 0x80u, 0x26u);
    console_read_r0_to_internal(&program, 0xAFu, 0x6Au, 0x27u);

    console_read_r0_to_internal(&program, 0xF7u, 0x80u, 0x28u);
    console_write_r0_literal(&program, 0xF7u, 0x80u, 0x6Cu);
    console_read_r0_to_internal(&program, 0xB7u, 0x80u, 0x29u);

    console_read_r0_to_internal(&program, 0xEFu, 0x6Au, 0x2Au);
    console_write_r0_literal(&program, 0xEFu, 0x6Au, 0x22u);
    console_read_r0_to_internal(&program, 0xAFu, 0x6Au, 0x2Bu);

    console_read_r0_to_internal(&program, 0xFFu, 0x6Au, 0x2Cu);
    console_write_r0_literal(&program, 0xFFu, 0x6Au, 0x33u);
    console_read_r0_to_internal(&program, 0xAFu, 0x6Au, 0x2Du);

    console_write_r0_literal(&program, 0xAFu, 0x80u, 0x88u);
    console_write_r0_literal(&program, 0xAFu, 0xFFu, 0xEFu);
    console_read_r0_to_internal(&program, 0xAFu, 0x80u, 0x2Eu);
    console_read_r0_to_internal(&program, 0xAFu, 0xFFu, 0x2Fu);
    console_read_r0_to_internal(&program, 0xAFu, 0x00u, 0x30u);
    console_read_r0_to_internal(&program, 0xAFu, 0x7Fu, 0x31u);

    console_write_r0_literal(&program, 0xB7u, 0x81u, 0xA5u);
    console_write_r0_literal(&program, 0xB7u, 0x9Fu, 0x5Au);
    console_read_r0_to_internal(&program, 0xB7u, 0x81u, 0x32u);
    console_read_r0_to_internal(&program, 0xB7u, 0x9Fu, 0x33u);
    console_read_r0_to_internal(&program, 0xB7u, 0xA0u, 0x34u);
    console_write_r0_literal(&program, 0xB7u, 0x80u, 0x3Cu);
    console_read_r0_to_internal(&program, 0xB7u, 0x80u, 0x35u);

    static const uint8_t table_expected[] = {
        0xFFu, 0x5Au, 0x34u, 0x5Au, 0x5Au, 0x96u, 0x96u, 0x96u,
        0xFFu, 0x6Cu, 0x96u, 0x96u, 0xFFu, 0x96u, 0xFFu, 0xFFu,
        0x26u, 0x7Bu,
        0xFFu, 0xFFu, 0x00u, 0x3Cu
    };
    EXPECT(case_name,
           run_console_guest(case_name, "console P1 read/write table", &program, ram) == 0,
           "bounded select-table guest must complete");
    EXPECT(case_name,
           expect_console_literals(case_name, "P13/P14/P16 table", ram, 0x20u,
                                   table_expected, sizeof(table_expected)),
           "every observable select policy must produce its literal guest result");

    /* The source-described positive path preserves both the VDC copy and source byte. */
    console_program_init(&program);
    console_write_r0_literal(&program, 0xAFu, 0x6Au, 0x5Au);
    console_write_r0_literal(&program, 0xB7u, 0x80u, 0x00u);
    console_set_p1(&program, 0xE7u);
    console_set_r0(&program, 0x6Au);
    console_read_r0(&program);
    console_set_r1(&program, 0x80u);
    console_write_r1(&program);
    console_read_r0_to_internal(&program, 0xB7u, 0x80u, 0x20u);
    console_read_r0_to_internal(&program, 0xAFu, 0x6Au, 0x21u);
    static const uint8_t positive_copy_expected[] = {0x5Au, 0x5Au};
    EXPECT(case_name,
           run_console_guest(case_name, "6Ah to VDC 80h copy", &program, ram) == 0,
           "source-described copy guest must complete");
    EXPECT(case_name,
           expect_console_literals(case_name, "positive 6Ah copy", ram, 0x20u,
                                   positive_copy_expected,
                                   sizeof(positive_copy_expected)),
           "copy must read back 5Ah and leave source RAM unchanged");

    /* P16 needs the independent A7-low pair; address 80h alone cannot prove it. */
    console_program_init(&program);
    console_write_r0_literal(&program, 0xAFu, 0x20u, 0x33u);
    console_write_r0_literal(&program, 0xE7u, 0x20u, 0x96u);
    console_read_r0_to_internal(&program, 0xAFu, 0x20u, 0x20u);
    console_write_r0_literal(&program, 0xA7u, 0x20u, 0x96u);
    console_read_r0_to_internal(&program, 0xAFu, 0x20u, 0x21u);
    static const uint8_t copy_gate_expected[] = {0x33u, 0x96u};
    EXPECT(case_name,
           run_console_guest(case_name, "A7-low P16 discriminator", &program, ram) == 0,
           "A7-low policy guest must complete");
    EXPECT(case_name,
           expect_console_literals(case_name, "P16 A7-low high/low", ram, 0x20u,
                                   copy_gate_expected, sizeof(copy_gate_expected)),
           "P16 high must suppress RAM write while P16 low permits it");

    /* Wrong source is visible as C3h rather than the expected 5Ah source. */
    console_program_init(&program);
    console_write_r0_literal(&program, 0xAFu, 0x6Au, 0x5Au);
    console_write_r0_literal(&program, 0xAFu, 0x6Bu, 0xC3u);
    console_write_r0_literal(&program, 0xB7u, 0x80u, 0x34u);
    console_set_p1(&program, 0xE7u);
    console_set_r0(&program, 0x6Bu);
    console_read_r0(&program);
    console_set_r1(&program, 0x80u);
    console_write_r1(&program);
    console_read_r0_to_internal(&program, 0xB7u, 0x80u, 0x20u);
    console_read_r0_to_internal(&program, 0xAFu, 0x6Au, 0x21u);
    static const uint8_t wrong_source_expected[] = {0xC3u, 0x5Au};
    EXPECT(case_name,
           run_console_guest(case_name, "wrong source address", &program, ram) == 0,
           "wrong-source guest must complete");
    EXPECT(case_name,
           expect_console_literals(case_name, "wrong source 6Bh", ram, 0x20u,
                                   wrong_source_expected, sizeof(wrong_source_expected)),
           "wrong source must select a different seeded byte");

    /* Wrong destination 81h leaves the initialized 80h shape unchanged. */
    console_program_init(&program);
    console_write_r0_literal(&program, 0xAFu, 0x6Au, 0x5Au);
    console_write_r0_literal(&program, 0xB7u, 0x80u, 0x34u);
    console_set_p1(&program, 0xE7u);
    console_set_r0(&program, 0x6Au);
    console_read_r0(&program);
    console_set_r1(&program, 0x81u);
    console_write_r1(&program);
    console_read_r0_to_internal(&program, 0xB7u, 0x80u, 0x20u);
    console_read_r0_to_internal(&program, 0xB7u, 0x81u, 0x21u);
    console_read_r0_to_internal(&program, 0xAFu, 0x6Au, 0x22u);
    static const uint8_t wrong_destination_expected[] = {0x34u, 0xFFu, 0x5Au};
    EXPECT(case_name,
           run_console_guest(case_name, "wrong destination address", &program, ram) == 0,
           "wrong-destination guest must complete");
    EXPECT(case_name,
           expect_console_literals(case_name, "wrong destination 81h", ram, 0x20u,
                                   wrong_destination_expected,
                                   sizeof(wrong_destination_expected)),
           "wrong destination must leave the old shape and source intact");

    /* A fully deselected transfer reads FFh and leaves both seeded devices alone. */
    console_program_init(&program);
    console_write_r0_literal(&program, 0xAFu, 0x6Au, 0x5Au);
    console_write_r0_literal(&program, 0xB7u, 0x80u, 0x34u);
    console_read_r0_to_internal(&program, 0xFFu, 0x6Au, 0x20u);
    console_write_r0_literal(&program, 0xFFu, 0x80u, 0x96u);
    console_read_r0_to_internal(&program, 0xB7u, 0x80u, 0x21u);
    console_read_r0_to_internal(&program, 0xAFu, 0x6Au, 0x22u);
    static const uint8_t deselected_expected[] = {0xFFu, 0x34u, 0x5Au};
    EXPECT(case_name,
           run_console_guest(case_name, "fully deselected access", &program, ram) == 0,
           "deselected guest must complete");
    EXPECT(case_name,
           expect_console_literals(case_name, "no P1 device select", ram, 0x20u,
                                   deselected_expected, sizeof(deselected_expected)),
           "deselected access must be observably released and leave stores intact");

    /* An unseeded external location is zero in the named created-machine model. */
    console_program_init(&program);
    console_set_p1(&program, 0xE7u);
    console_set_r0(&program, 0x6Au);
    console_read_r0(&program);
    console_set_r1(&program, 0x80u);
    console_write_r1(&program);
    console_read_r0_to_internal(&program, 0xB7u, 0x80u, 0x20u);
    console_read_r0_to_internal(&program, 0xAFu, 0x6Au, 0x21u);
    static const uint8_t missing_seed_expected[] = {0x00u, 0x00u};
    EXPECT(case_name,
           run_console_guest(case_name, "missing external RAM seed", &program, ram) == 0,
           "missing-seed guest must complete");
    EXPECT(case_name,
           expect_console_literals(case_name, "power-on zero seed", ram, 0x20u,
                                   missing_seed_expected, sizeof(missing_seed_expected)),
           "missing seed must differ from the separately seeded 5Ah copy");
    return 0;
}

static int observe_input_literal(const char *case_name,
                                 const oddytwo_input_state *state,
                                 uint8_t expected)
{
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    oddytwo_input_event event;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    int failed = 0;

    make_config(&config, input_tracer_shim, cartridge_image,
                "input scan shim", "literal input tracer");
    if (!create_machine(case_name, &config, &machine)) {
        failed = 1;
        goto cleanup;
    }
    if (!expect_true(case_name,
                     oddytwo_machine_run_until(machine, 8u, 128u, &run) == ODDYTWO_STATUS_OK &&
                         run.guest_ticks == 8u,
                     "guest scan setup must reach the tick-8 input boundary")) {
        failed = 1;
        goto cleanup;
    }
    memset(&event, 0, sizeof(event));
    event.guest_tick = 8u;
    event.state = *state;
    if (!expect_true(case_name,
                     oddytwo_machine_enqueue_input(machine, &event, 1u) == ODDYTWO_STATUS_OK,
                     "valid tick-8 snapshot must be accepted")) {
        failed = 1;
        goto cleanup;
    }
    memset(&event.state, 0, sizeof(event.state));
    if (!expect_true(case_name,
                     oddytwo_machine_run_until(machine, 13u, 128u, &run) == ODDYTWO_STATUS_OK &&
                         run.guest_ticks == 5u && run.applied_input_events == 1u,
                     "guest scan must apply one copied snapshot and finish by tick 13")) {
        failed = 1;
        goto cleanup;
    }
    if (!expect_true(case_name, read_ram(case_name, machine, ram),
                     "guest input RAM observation failed")) {
        failed = 1;
        goto cleanup;
    }
    if (ram[0x20u] != expected) {
        fprintf(stderr, "%s: expected RAM[20h]=%02Xh, got %02Xh\n",
                case_name, (unsigned)expected, (unsigned)ram[0x20u]);
        failed = 1;
    }
cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

static int case_guest_input_tracer(void)
{
    const char *case_name = "guest_input_tracer";
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    oddytwo_run_result run_before;
    oddytwo_input_event key_event;
    oddytwo_input_event invalid_event;
    oddytwo_input_event late_event;
    oddytwo_input_state released;
    oddytwo_input_state wrong_column;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    int failed = 0;

    make_config(&config, input_tracer_shim, cartridge_image,
                "input scan shim", "literal input tracer");
    if (!create_machine(case_name, &config, &machine)) {
        failed = 1;
        goto cleanup;
    }
    if (!expect_true(case_name,
                     oddytwo_machine_run_until(machine, 1u, 128u, &run) == ODDYTWO_STATUS_OK &&
                         run.guest_ticks == 1u,
                     "guest scan setup must reach tick 1 before scheduling")) {
        failed = 1;
        goto cleanup;
    }

    memset(&key_event, 0, sizeof(key_event));
    key_event.guest_tick = 8u;
    key_event.state.keyboard_rows[0] = 0x01u;
    if (!expect_true(case_name,
                     oddytwo_machine_enqueue_input(machine, &key_event, 1u) == ODDYTWO_STATUS_OK,
                     "row-0 column-0 snapshot must be accepted at tick 8")) {
        failed = 1;
        goto cleanup;
    }
    memset(&key_event.state, 0, sizeof(key_event.state));

    if (!expect_true(case_name,
                     oddytwo_machine_enqueue_input(machine, NULL, 0u) == ODDYTWO_STATUS_OK,
                     "valid null/count-zero input batch must be a no-op")) {
        failed = 1;
        goto cleanup;
    }
    if (!expect_true(case_name,
                     oddytwo_machine_enqueue_input(NULL, NULL, 0u) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                     "null machine must be refused even for an empty batch")) {
        failed = 1;
        goto cleanup;
    }
    if (!expect_true(case_name,
                     oddytwo_machine_enqueue_input(machine, NULL, 1u) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                     "null positive batch must be refused")) {
        failed = 1;
        goto cleanup;
    }

    memset(&invalid_event, 0, sizeof(invalid_event));
    invalid_event.guest_tick = 8u;
    invalid_event.state.keyboard_rows[1] = 0x04u;
    if (!expect_true(case_name,
                     oddytwo_machine_enqueue_input(machine, &invalid_event, 1u) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                     "reserved row-1 column bits must be refused")) {
        failed = 1;
        goto cleanup;
    }
    memset(&late_event, 0, sizeof(late_event));
    late_event.guest_tick = 0u;
    if (!expect_true(case_name,
                     oddytwo_machine_enqueue_input(machine, &late_event, 1u) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                     "event older than current guest time must be refused")) {
        failed = 1;
        goto cleanup;
    }

    memset(&run, 0xA5, sizeof(run));
    run_before = run;
    if (!expect_true(case_name,
                     oddytwo_machine_run_until(machine, 0u, 1u, &run) ==
                             ODDYTWO_STATUS_INVALID_ARGUMENT &&
                         memcmp(&run, &run_before, sizeof(run)) == 0,
                     "past-target refusal must preserve the supplied result")) {
        failed = 1;
        goto cleanup;
    }
    if (!expect_true(case_name,
                     oddytwo_machine_run_until(machine, 1u, 1u, NULL) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                     "null run result must be refused")) {
        failed = 1;
        goto cleanup;
    }

    if (!expect_true(case_name,
                     oddytwo_machine_run_until(machine, 13u, 128u, &run) == ODDYTWO_STATUS_OK &&
                         run.guest_ticks == 12u && run.applied_input_events == 1u,
                     "rejected batches must preserve the queued key through its tick-8 sample")) {
        failed = 1;
        goto cleanup;
    }
    if (!expect_true(case_name, read_ram(case_name, machine, ram) && ram[0x20u] == 0xE8u,
                     "copied row-0 column-0 key must produce RAM[20h]=E8h")) {
        failed = 1;
        goto cleanup;
    }
    oddytwo_machine_destroy(machine);
    machine = NULL;
    if (failed != 0) return failed;

    memset(&released, 0, sizeof(released));
    if (observe_input_literal(case_name, &released, 0xF8u) != 0) return 1;
    memset(&wrong_column, 0, sizeof(wrong_column));
    wrong_column.keyboard_rows[0] = 0x80u;
    if (observe_input_literal(case_name, &wrong_column, 0x08u) != 0) return 1;
    return 0;
cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

typedef struct keyboard_contact {
    uint8_t row;
    uint8_t column;
    uint8_t pressed_literal;
    const char *name;
} keyboard_contact;

static int case_keyboard_contact(const keyboard_contact *contact)
{
    const char *case_name = "keyboard_joystick_guest";
    input_guest_sample samples[5] = {
        {contact->row, 0u},
        {contact->row, 0u},
        {contact->row, 0u},
        {(uint8_t)((contact->row + 1u) & 0x07u), 0u},
        {contact->row, 0u}
    };
    oddytwo_input_event events[3];
    oddytwo_input_state pressed;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    memset(&pressed, 0, sizeof(pressed));
    pressed.keyboard_rows[contact->row] = (uint8_t)(1u << contact->column);
    memset(events, 0, sizeof(events));
    events[0].guest_tick = 9u;
    events[0].state = pressed;
    events[1].guest_tick = 18u;
    events[1].state = pressed;
    events[2].guest_tick = 36u;

    if (run_input_guest(case_name, 0xFBu, samples, 5u, events, 3u, ram) != 0) return 1;
    uint8_t other_row = samples[3].selector;
    int valid = 1;
    valid &= expect_input_byte(case_name, contact->name, 0u, ram[0x20u],
                               (uint8_t)(0xF8u | contact->row));
    valid &= expect_input_byte(case_name, contact->name, 1u, ram[0x21u],
                               contact->pressed_literal);
    valid &= expect_input_byte(case_name, contact->name, 2u, ram[0x22u],
                               contact->pressed_literal);
    valid &= expect_input_byte(case_name, contact->name, 3u, ram[0x23u],
                               (uint8_t)(0xF8u | other_row));
    valid &= expect_input_byte(case_name, contact->name, 4u, ram[0x24u],
                               (uint8_t)(0xF8u | contact->row));
    return valid ? 0 : 1;
}

static int case_joystick_pattern(uint8_t port, uint8_t pressed_bits,
                                 uint8_t pressed_literal, const char *name)
{
    const char *case_name = "keyboard_joystick_guest";
    uint8_t other_port = (uint8_t)(1u - port);
    input_guest_sample samples[5] = {
        {port, 1u}, {port, 1u}, {port, 1u}, {other_port, 1u}, {port, 1u}
    };
    oddytwo_input_event events[3];
    oddytwo_input_state pressed;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    memset(&pressed, 0, sizeof(pressed));
    pressed.joystick_ports[port] = pressed_bits;
    memset(events, 0, sizeof(events));
    events[0].guest_tick = 9u;
    events[0].state = pressed;
    events[1].guest_tick = 18u;
    events[1].state = pressed;
    events[2].guest_tick = 36u;

    if (run_input_guest(case_name, 0xFBu, samples, 5u, events, 3u, ram) != 0) return 1;
    int valid = 1;
    valid &= expect_input_byte(case_name, name, 0u, ram[0x20u], 0xFFu);
    valid &= expect_input_byte(case_name, name, 1u, ram[0x21u], pressed_literal);
    valid &= expect_input_byte(case_name, name, 2u, ram[0x22u], pressed_literal);
    valid &= expect_input_byte(case_name, name, 3u, ram[0x23u], 0xFFu);
    valid &= expect_input_byte(case_name, name, 4u, ram[0x24u], 0xFFu);
    return valid ? 0 : 1;
}

static int case_keyboard_joystick_guest(void)
{
    const char *case_name = "keyboard_joystick_guest";
    static const keyboard_contact contacts[] = {
        {0u, 0u, 0xE8u, "key-r0-c0"}, {0u, 1u, 0xC8u, "key-r0-c1"},
        {0u, 2u, 0xA8u, "key-r0-c2"}, {0u, 3u, 0x88u, "key-r0-c3"},
        {0u, 4u, 0x68u, "key-r0-c4"}, {0u, 5u, 0x48u, "key-r0-c5"},
        {0u, 6u, 0x28u, "key-r0-c6"}, {0u, 7u, 0x08u, "key-r0-c7"},
        {1u, 0u, 0xE9u, "key-r1-c0"}, {1u, 1u, 0xC9u, "key-r1-c1"},
        {1u, 4u, 0x69u, "key-r1-c4"}, {1u, 5u, 0x49u, "key-r1-c5"},
        {1u, 6u, 0x29u, "key-r1-c6"}, {1u, 7u, 0x09u, "key-r1-c7"},
        {2u, 0u, 0xEAu, "key-r2-c0"}, {2u, 1u, 0xCAu, "key-r2-c1"},
        {2u, 2u, 0xAAu, "key-r2-c2"}, {2u, 3u, 0x8Au, "key-r2-c3"},
        {2u, 4u, 0x6Au, "key-r2-c4"}, {2u, 5u, 0x4Au, "key-r2-c5"},
        {2u, 6u, 0x2Au, "key-r2-c6"}, {2u, 7u, 0x0Au, "key-r2-c7"},
        {3u, 0u, 0xEBu, "key-r3-c0"}, {3u, 1u, 0xCBu, "key-r3-c1"},
        {3u, 2u, 0xABu, "key-r3-c2"}, {3u, 3u, 0x8Bu, "key-r3-c3"},
        {3u, 4u, 0x6Bu, "key-r3-c4"}, {3u, 5u, 0x4Bu, "key-r3-c5"},
        {3u, 6u, 0x2Bu, "key-r3-c6"}, {3u, 7u, 0x0Bu, "key-r3-c7"},
        {4u, 0u, 0xECu, "key-r4-c0"}, {4u, 1u, 0xCCu, "key-r4-c1"},
        {4u, 2u, 0xACu, "key-r4-c2"}, {4u, 3u, 0x8Cu, "key-r4-c3"},
        {4u, 4u, 0x6Cu, "key-r4-c4"}, {4u, 5u, 0x4Cu, "key-r4-c5"},
        {4u, 6u, 0x2Cu, "key-r4-c6"}, {4u, 7u, 0x0Cu, "key-r4-c7"},
        {5u, 0u, 0xEDu, "key-r5-c0"}, {5u, 1u, 0xCDu, "key-r5-c1"},
        {5u, 2u, 0xADu, "key-r5-c2"}, {5u, 3u, 0x8Du, "key-r5-c3"},
        {5u, 4u, 0x6Du, "key-r5-c4"}, {5u, 5u, 0x4Du, "key-r5-c5"},
        {5u, 6u, 0x2Du, "key-r5-c6"}, {5u, 7u, 0x0Du, "key-r5-c7"}
    };
    static const uint8_t joy_bits[5] = {
        ODDYTWO_JOYSTICK_UP, ODDYTWO_JOYSTICK_RIGHT, ODDYTWO_JOYSTICK_DOWN,
        ODDYTWO_JOYSTICK_LEFT, ODDYTWO_JOYSTICK_FIRE
    };
    static const uint8_t joy_literals[5] = {0xFEu, 0xFDu, 0xFBu, 0xF7u, 0xEFu};
    const char *control = getenv("ODDYTWO_INPUT_CONTROL");

    if (control != NULL) {
        if (strcmp(control, "wrong") != 0 && strcmp(control, "missing") != 0) {
            fprintf(stderr, "%s: unknown ODDYTWO_INPUT_CONTROL value\n", case_name);
            return 2;
        }
        input_guest_sample sample = {0u, 0u};
        oddytwo_input_event event;
        oddytwo_input_state state;
        uint8_t ram[ODDYTWO_RAM_BYTES];
        memset(&state, 0, sizeof(state));
        if (strcmp(control, "wrong") == 0) state.keyboard_rows[0] = 0x80u;
        memset(&event, 0, sizeof(event));
        event.guest_tick = 8u;
        event.state = state;
        size_t event_count = strcmp(control, "wrong") == 0 ? 1u : 0u;
        if (run_input_guest(case_name, 0xFBu, &sample, 1u,
                            event_count > 0u ? &event : NULL, event_count, ram) == 0) {
            if (ram[0x20u] != 0xE8u) {
                fprintf(stderr,
                        "%s: input_literal_mismatch control=%s vector=key-r0-c0 expected=E8h actual=%02Xh\n",
                        case_name, control, (unsigned)ram[0x20u]);
                return 1;
            }
            fprintf(stderr, "%s: ODDYTWO_INPUT_CONTROL_UNEXPECTED_MATCH:%s\n",
                    case_name, control);
            return 0;
        }
        return 1;
    }

    if (!expect_true(case_name, sizeof(contacts) / sizeof(contacts[0]) == 46u,
                     "the explicit guest table must enumerate exactly 46 mapped keys")) {
        return 1;
    }
    for (size_t index = 0u; index < sizeof(contacts) / sizeof(contacts[0]); ++index) {
        if (case_keyboard_contact(&contacts[index]) != 0) return 1;
    }

    for (uint8_t port = 0u; port < 2u; ++port) {
        for (size_t bit = 0u; bit < 5u; ++bit) {
            char vector[32];
            (void)snprintf(vector, sizeof(vector), "port%u-contact%zu",
                           (unsigned)port, bit);
            if (case_joystick_pattern(port, joy_bits[bit], joy_literals[bit], vector) != 0) {
                return 1;
            }
        }
        if (case_joystick_pattern(port, 0x1Fu, 0xE0u, "port-all-five") != 0 ||
            case_joystick_pattern(port, 0x05u, 0xFAu, "port-up-down") != 0 ||
            case_joystick_pattern(port, 0x0Au, 0xF5u, "port-right-left") != 0 ||
            case_joystick_pattern(port, 0x15u, 0xEAu, "port-up-down-fire") != 0) {
            return 1;
        }
    }

    {
        input_guest_sample samples[3] = {{0u, 0u}, {0u, 0u}, {0u, 0u}};
        oddytwo_input_event late_press;
        oddytwo_input_state key;
        uint8_t ram[ODDYTWO_RAM_BYTES];
        memset(&key, 0, sizeof(key));
        key.keyboard_rows[0] = 0x01u;
        memset(&late_press, 0, sizeof(late_press));
        late_press.guest_tick = 18u;
        late_press.state = key;
        if (run_input_guest(case_name, 0xFBu, samples, 3u,
                            &late_press, 1u, ram) != 0 ||
            !expect_input_byte(case_name, "wrong-time", 0u, ram[0x20u], 0xF8u) ||
            !expect_input_byte(case_name, "wrong-time", 1u, ram[0x21u], 0xF8u) ||
            !expect_input_byte(case_name, "wrong-time", 2u, ram[0x22u], 0xE8u)) {
            return 1;
        }
    }

    {
        input_guest_sample samples[2] = {{0u, 1u}, {1u, 1u}};
        oddytwo_input_event event;
        oddytwo_input_state state;
        uint8_t ram[ODDYTWO_RAM_BYTES];
        memset(&state, 0, sizeof(state));
        state.joystick_ports[0] = ODDYTWO_JOYSTICK_UP;
        memset(&event, 0, sizeof(event));
        event.state = state;
        if (run_input_guest(case_name, 0xFBu, samples, 2u, &event, 1u, ram) != 0 ||
            !expect_input_byte(case_name, "port0-route", 0u, ram[0x20u], 0xFEu) ||
            !expect_input_byte(case_name, "port0-route", 1u, ram[0x21u], 0xFFu)) {
            return 1;
        }
        state.joystick_ports[0] = 0u;
        state.joystick_ports[1] = ODDYTWO_JOYSTICK_UP;
        event.state = state;
        if (run_input_guest(case_name, 0xFBu, samples, 2u, &event, 1u, ram) != 0 ||
            !expect_input_byte(case_name, "wrong-port", 0u, ram[0x20u], 0xFFu) ||
            !expect_input_byte(case_name, "wrong-port", 1u, ram[0x21u], 0xFEu)) {
            return 1;
        }
    }

    {
        input_guest_sample samples[3] = {{0u, 0u}, {1u, 0u}, {2u, 0u}};
        oddytwo_input_event event;
        oddytwo_input_state state;
        uint8_t ram[ODDYTWO_RAM_BYTES];
        memset(&state, 0, sizeof(state));
        state.keyboard_rows[0] = 0x81u;
        state.keyboard_rows[1] = 0x20u;
        state.keyboard_rows[2] = 0x02u;
        memset(&event, 0, sizeof(event));
        event.state = state;
        if (run_input_guest(case_name, 0xFBu, samples, 3u, &event, 1u, ram) != 0 ||
            !expect_input_byte(case_name, "simultaneous-keyboard", 0u, ram[0x20u], 0x08u) ||
            !expect_input_byte(case_name, "simultaneous-keyboard", 1u, ram[0x21u], 0x49u) ||
            !expect_input_byte(case_name, "simultaneous-keyboard", 2u, ram[0x22u], 0xCAu)) {
            return 1;
        }
    }

    {
        input_guest_sample samples[5] = {
            {0u, 1u}, {0u, 0u}, {1u, 1u}, {0u, 0u}, {0u, 1u}
        };
        oddytwo_input_event events[3];
        oddytwo_input_state both_ports;
        oddytwo_input_state with_key;
        uint8_t ram[ODDYTWO_RAM_BYTES];
        memset(&both_ports, 0, sizeof(both_ports));
        both_ports.joystick_ports[0] = ODDYTWO_JOYSTICK_UP;
        both_ports.joystick_ports[1] = ODDYTWO_JOYSTICK_FIRE;
        with_key = both_ports;
        with_key.keyboard_rows[0] = 0x01u;
        memset(events, 0, sizeof(events));
        events[0].state = both_ports;
        events[1].guest_tick = 18u;
        events[1].state = with_key;
        events[2].guest_tick = 36u;
        events[2].state = both_ports;
        if (run_input_guest(case_name, 0xFBu, samples, 5u, events, 3u, ram) != 0 ||
            !expect_input_byte(case_name, "keyboard-plus-two-ports", 0u, ram[0x20u], 0xFEu) ||
            !expect_input_byte(case_name, "keyboard-plus-two-ports", 1u, ram[0x21u], 0xF8u) ||
            !expect_input_byte(case_name, "keyboard-plus-two-ports", 2u, ram[0x22u], 0xEFu) ||
            !expect_input_byte(case_name, "keyboard-plus-two-ports", 3u, ram[0x23u], 0xE8u) ||
            !expect_input_byte(case_name, "keyboard-plus-two-ports", 4u, ram[0x24u], 0xFEu)) {
            return 1;
        }
    }

    for (uint8_t selector = 2u; selector < 8u; ++selector) {
        input_guest_sample sample = {selector, 1u};
        oddytwo_input_event event;
        oddytwo_input_state state;
        uint8_t ram[ODDYTWO_RAM_BYTES];
        memset(&state, 0, sizeof(state));
        state.joystick_ports[0] = ODDYTWO_JOYSTICK_UP;
        memset(&event, 0, sizeof(event));
        event.state = state;
        if (run_input_guest(case_name, 0xFBu, &sample, 1u, &event, 1u, ram) != 0 ||
            !expect_input_byte(case_name, "unused-selector", selector,
                               ram[0x20u], 0xFFu)) {
            return 1;
        }
    }

    {
        input_guest_sample sample = {0u, 1u};
        oddytwo_input_event event;
        oddytwo_input_state state;
        uint8_t ram[ODDYTWO_RAM_BYTES];
        memset(&state, 0, sizeof(state));
        state.joystick_ports[0] = ODDYTWO_JOYSTICK_UP;
        memset(&event, 0, sizeof(event));
        event.state = state;
        if (run_input_guest(case_name, 0xFFu, &sample, 1u, &event, 1u, ram) != 0 ||
            !expect_input_byte(case_name, "disabled-scanner", 0u,
                               ram[0x20u], 0xFFu)) {
            return 1;
        }
    }
    return 0;
}

static int case_api_lifecycle(void)
{
    const char *case_name = "api_lifecycle";
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    oddytwo_identity identity;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    uint8_t short_buffer[8];
    make_config(&config, shim_image, cartridge_image, "shim-v1", "cart-v1");
    EXPECT(case_name, create_machine(case_name, &config, &machine), "machine creation failed");

    EXPECT(case_name,
           copy_identity(machine, &identity) == ODDYTWO_STATUS_OK &&
               identity.profile_id == ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244 &&
               identity.board_id == ODDYTWO_BOARD_UNBANKED_2K &&
               identity.shim_route_id == ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM &&
               identity.cartridge_route_id == ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE &&
               identity_label_equals(identity.shim_label, identity.shim_label_size, "shim-v1") &&
               identity_label_equals(identity.cartridge_label, identity.cartridge_label_size, "cart-v1"),
           "identity must report explicit copied profile, board, route IDs, and labels");

    size_t required = 0u;
    EXPECT(case_name,
           oddytwo_machine_read_ram(machine, NULL, &required) == ODDYTWO_STATUS_OK &&
               required == ODDYTWO_RAM_BYTES,
           "null RAM output must query the required 64-byte capacity");
    memset(short_buffer, 0xA5, sizeof(short_buffer));
    required = sizeof(short_buffer);
    EXPECT(case_name,
           oddytwo_machine_read_ram(machine, short_buffer, &required) == ODDYTWO_STATUS_BUFFER_TOO_SMALL &&
               required == ODDYTWO_RAM_BYTES,
           "short RAM output must report required capacity");
    for (size_t i = 0u; i < sizeof(short_buffer); ++i) {
        EXPECT(case_name, short_buffer[i] == 0xA5u, "short RAM read must not partially copy");
    }

    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 7u, 128u, &run) == ODDYTWO_STATUS_OK,
           "initial route run failed");
    EXPECT(case_name, read_ram(case_name, machine, ram) && ram[0x20u] == 0x5Au,
           "initial route must have produced RAM progress before reset");

    oddytwo_machine_config invalid = config;
    invalid.cartridge.size = ODDYTWO_CARTRIDGE_BYTES - 1u;
    EXPECT(case_name,
           oddytwo_machine_replace_routes(machine, &invalid) == ODDYTWO_STATUS_INVALID_MEDIA,
           "invalid replacement extent must be refused");
    invalid = config;
    invalid.profile_id = 99u;
    EXPECT(case_name,
           oddytwo_machine_replace_routes(machine, &invalid) == ODDYTWO_STATUS_UNSUPPORTED,
           "unknown profile ID must be refused");
    invalid = config;
    invalid.board_id = 99u;
    EXPECT(case_name,
           oddytwo_machine_replace_routes(machine, &invalid) == ODDYTWO_STATUS_UNSUPPORTED,
           "unknown board ID must be refused");
    EXPECT(case_name,
           copy_identity(machine, &identity) == ODDYTWO_STATUS_OK &&
               identity_label_equals(identity.cartridge_label, identity.cartridge_label_size, "cart-v1"),
           "rejected replacement must preserve route identity");
    EXPECT(case_name,
           oddytwo_machine_read_ram(machine, ram, &(size_t){ODDYTWO_RAM_BYTES}) == ODDYTWO_STATUS_OK &&
               ram[0x20u] == 0x5Au,
           "rejected replacement must preserve guest RAM");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 7u, 128u, &run) == ODDYTWO_STATUS_OK &&
               run.guest_ticks == 0u && run.work_units == 0u &&
               run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
           "rejected replacement must preserve guest time");

    EXPECT(case_name, oddytwo_machine_reset(machine) == ODDYTWO_STATUS_OK,
           "warm reset failed");
    EXPECT(case_name, read_ram(case_name, machine, ram) && ram[0x20u] == 0x5Au,
           "warm reset must preserve internal RAM");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 8u, 128u, &run) == ODDYTWO_STATUS_OK &&
               run.guest_ticks == 1u && run.instructions == 1u,
           "warm reset must preserve the absolute guest timeline while resetting PC");

    oddytwo_machine *fresh = NULL;
    EXPECT(case_name, create_machine(case_name, &config, &fresh), "fresh machine creation failed");
    EXPECT(case_name, read_ram(case_name, fresh, ram) && ram[0x20u] == 0u,
           "fresh creation must zero unspecified RAM independently of warm reset");
    oddytwo_machine_destroy(fresh);
    fresh = NULL;

    EXPECT(case_name,
           oddytwo_machine_create(NULL, &fresh) == ODDYTWO_STATUS_INVALID_ARGUMENT,
           "null config must be rejected");
    EXPECT(case_name, oddytwo_machine_create(&config, NULL) == ODDYTWO_STATUS_INVALID_ARGUMENT,
           "null create output must be rejected");
    invalid = config;
    invalid.shim.data = NULL;
    EXPECT(case_name,
           oddytwo_machine_create(&invalid, &fresh) == ODDYTWO_STATUS_INVALID_MEDIA && fresh == NULL,
           "null shim span must be rejected without publishing a machine");
    invalid = config;
    invalid.cartridge_route_id = 99u;
    EXPECT(case_name,
           oddytwo_machine_create(&invalid, &fresh) == ODDYTWO_STATUS_UNSUPPORTED && fresh == NULL,
           "unknown route ID must be rejected without publishing a machine");
    invalid = config;
    invalid.board_id = 99u;
    EXPECT(case_name,
           oddytwo_machine_create(&invalid, &fresh) == ODDYTWO_STATUS_UNSUPPORTED && fresh == NULL,
           "unknown board ID must be rejected without publishing a machine");
    invalid = config;
    invalid.shim_label = NULL;
    EXPECT(case_name,
           oddytwo_machine_create(&invalid, &fresh) == ODDYTWO_STATUS_INVALID_MEDIA && fresh == NULL,
           "null identity label must be rejected without publishing a machine");
    size_t identity_capacity = 0u;
    EXPECT(case_name,
           oddytwo_machine_copy_identity(machine, NULL, &identity_capacity) == ODDYTWO_STATUS_OK &&
               identity_capacity == sizeof(oddytwo_identity),
           "null identity output must query the required size");
    EXPECT(case_name, oddytwo_machine_read_ram(machine, ram, NULL) == ODDYTWO_STATUS_INVALID_ARGUMENT,
           "null RAM capacity must be rejected");
    EXPECT(case_name,
           oddytwo_machine_read_ram(NULL, ram, &(size_t){ODDYTWO_RAM_BYTES}) == ODDYTWO_STATUS_INVALID_ARGUMENT,
           "null machine RAM read must be rejected");
    EXPECT(case_name,
           oddytwo_machine_copy_identity(NULL, &identity, &identity_capacity) ==
               ODDYTWO_STATUS_INVALID_ARGUMENT,
           "null machine identity read must be rejected");
    EXPECT(case_name, oddytwo_machine_run_until(NULL, 1u, 1u, &run) == ODDYTWO_STATUS_INVALID_ARGUMENT,
           "null machine run must be rejected");
    EXPECT(case_name, oddytwo_machine_run_until(machine, 8u, 1u, NULL) == ODDYTWO_STATUS_INVALID_ARGUMENT,
           "null run result must be rejected");
    EXPECT(case_name, oddytwo_machine_reset(NULL) == ODDYTWO_STATUS_INVALID_ARGUMENT,
           "null reset must be rejected");
    EXPECT(case_name,
           oddytwo_machine_replace_routes(NULL, &config) == ODDYTWO_STATUS_INVALID_ARGUMENT,
           "null machine replacement must be rejected");
    EXPECT(case_name,
           oddytwo_machine_replace_routes(machine, NULL) == ODDYTWO_STATUS_INVALID_ARGUMENT,
           "null replacement config must be rejected");

    uint8_t reset_probe_shim[ODDYTWO_SHIM_BYTES] = {
        0xB8u, 0x20u, 0xA0u, 0x84u, 0x00u
    };
    uint8_t reset_probe_cartridge[ODDYTWO_CARTRIDGE_BYTES] = {0x23u, 0x5Au};
    oddytwo_machine_config reset_probe_config;
    oddytwo_machine *reset_probe = NULL;
    make_config(&reset_probe_config, reset_probe_shim, reset_probe_cartridge,
                "reset probe shim", "reset probe cart");
    EXPECT(case_name,
           create_machine(case_name, &reset_probe_config, &reset_probe),
           "warm-reset accumulator probe creation failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(reset_probe, 7u, 128u, &run) == ODDYTWO_STATUS_OK &&
               run.guest_ticks == 7u,
           "warm-reset accumulator probe setup failed");
    EXPECT(case_name, oddytwo_machine_reset(reset_probe) == ODDYTWO_STATUS_OK,
           "warm-reset accumulator probe reset failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(reset_probe, 10u, 128u, &run) == ODDYTWO_STATUS_OK &&
               run.guest_ticks == 3u,
           "post-reset probe instructions failed");
    EXPECT(case_name, read_ram(case_name, reset_probe, ram) && ram[0x20u] == 0x5Au,
           "warm reset must preserve accumulator state used by the reset-shim route");

    oddytwo_machine_destroy(reset_probe);
    oddytwo_machine_destroy(fresh);
    oddytwo_machine_destroy(machine);
    oddytwo_machine_destroy(NULL);
    return 0;
}

static int case_api_instance_isolation(void)
{
    const char *case_name = "api_instance_isolation";
    uint8_t copied_shim[ODDYTWO_SHIM_BYTES];
    uint8_t copied_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    char shim_label[] = "owned shim";
    char cartridge_label[] = "owned cart";
    memcpy(copied_shim, shim_image, sizeof(copied_shim));
    memcpy(copied_cartridge, cartridge_image, sizeof(copied_cartridge));
    oddytwo_machine_config first_config;
    oddytwo_machine_config second_config;
    oddytwo_machine *first = NULL;
    oddytwo_machine *second = NULL;
    oddytwo_run_result run;
    oddytwo_identity identity;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    make_config(&first_config, copied_shim, copied_cartridge, shim_label, cartridge_label);
    EXPECT(case_name, create_machine(case_name, &first_config, &first), "first machine creation failed");
    copied_shim[0] = 0x00u;
    copied_cartridge[3] = 0x6Bu;
    shim_label[0] = 'X';
    cartridge_label[0] = 'X';
    make_config(&second_config, shim_image, cartridge_image, "second shim", "second cart");
    EXPECT(case_name, create_machine(case_name, &second_config, &second), "second machine creation failed");

    EXPECT(case_name,
           oddytwo_machine_run_until(first, 7u, 128u, &run) == ODDYTWO_STATUS_OK,
           "first machine run failed");
    EXPECT(case_name, read_ram(case_name, first, ram) && ram[0x20u] == 0x5Au,
           "first machine must use copied shim/cartridge bytes after caller mutation");
    EXPECT(case_name, read_ram(case_name, second, ram) && ram[0x20u] == 0u,
           "second instance RAM must remain independent before execution");
    EXPECT(case_name,
           copy_identity(first, &identity) == ODDYTWO_STATUS_OK &&
               identity_label_equals(identity.shim_label, identity.shim_label_size, "owned shim") &&
               identity_label_equals(identity.cartridge_label, identity.cartridge_label_size, "owned cart"),
           "route labels must be copied at creation");
    EXPECT(case_name,
           oddytwo_machine_run_until(second, 7u, 128u, &run) == ODDYTWO_STATUS_OK,
           "second machine run failed");
    EXPECT(case_name, read_ram(case_name, second, ram) && ram[0x20u] == 0x5Au,
           "second instance must execute independently to the same result");
    oddytwo_machine_destroy(second);
    oddytwo_machine_destroy(first);
    return 0;
}

static int case_api_advance_progress(void)
{
    const char *case_name = "api_advance_progress";
    oddytwo_machine_config config;
    oddytwo_machine *split = NULL;
    oddytwo_machine *whole = NULL;
    oddytwo_run_result first_tick;
    oddytwo_run_result second_tick;
    oddytwo_run_result combined;
    oddytwo_run_result later_split;
    oddytwo_run_result later_whole;
    uint8_t split_ram[ODDYTWO_RAM_BYTES];
    uint8_t whole_ram[ODDYTWO_RAM_BYTES];
    make_config(&config, shim_image, cartridge_image, "shim", "cart");
    EXPECT(case_name, create_machine(case_name, &config, &split), "split machine creation failed");
    EXPECT(case_name, create_machine(case_name, &config, &whole), "whole machine creation failed");

    EXPECT(case_name,
           oddytwo_machine_run_until(split, 0u, 128u, &first_tick) == ODDYTWO_STATUS_OK &&
               first_tick.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
               first_tick.guest_ticks == 0u && first_tick.work_units == 0u && first_tick.instructions == 0u,
           "equal target must complete without dispatch or charged work");
    EXPECT(case_name,
           oddytwo_machine_run_until(split, 1u, 0u, &first_tick) == ODDYTWO_STATUS_OK &&
               first_tick.stop_reason == ODDYTWO_STOP_WORK_LIMIT &&
               first_tick.guest_ticks == 0u && first_tick.work_units == 0u && first_tick.instructions == 0u,
           "zero work cap must not dispatch or charge guest ticks");
    EXPECT(case_name,
           oddytwo_machine_run_until(split, 1u, 128u, &first_tick) == ODDYTWO_STATUS_OK &&
               first_tick.guest_ticks == 1u && first_tick.work_units == 1u && first_tick.instructions == 1u,
           "first tick must dispatch the two-cycle reset jump and charge one cycle");
    EXPECT(case_name,
           oddytwo_machine_run_until(split, 2u, 1u, &second_tick) == ODDYTWO_STATUS_OK &&
               second_tick.guest_ticks == 1u && second_tick.work_units == 1u &&
               second_tick.instructions == 0u && second_tick.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
           "second one-tick call must consume JMP debt and target wins simultaneous cap exhaustion");
    EXPECT(case_name,
           oddytwo_machine_run_until(whole, 2u, 128u, &combined) == ODDYTWO_STATUS_OK &&
               combined.guest_ticks == 2u && combined.work_units == 2u && combined.instructions == 1u,
           "two ticks together must complete the same single JMP");
    EXPECT(case_name,
           oddytwo_machine_run_until(split, 7u, 128u, &later_split) == ODDYTWO_STATUS_OK &&
               oddytwo_machine_run_until(whole, 7u, 128u, &later_whole) == ODDYTWO_STATUS_OK &&
               later_split.guest_ticks == 5u && later_whole.guest_ticks == 5u &&
               later_split.instructions == later_whole.instructions,
           "split and combined JMP execution must converge at the same absolute tick");
    EXPECT(case_name, read_ram(case_name, split, split_ram) && read_ram(case_name, whole, whole_ram),
           "final split/whole RAM reads failed");
    EXPECT(case_name, memcmp(split_ram, whole_ram, sizeof(split_ram)) == 0 && split_ram[0x20u] == 0x5Au,
           "split JMP must preserve PC, remaining debt, and final guest-visible state");

    EXPECT(case_name,
           oddytwo_machine_run_until(split, 6u, 128u, &combined) == ODDYTWO_STATUS_INVALID_ARGUMENT,
           "past absolute target must be rejected");
    EXPECT(case_name,
           oddytwo_machine_run_until(split, 7u, 0u, &combined) == ODDYTWO_STATUS_OK &&
               combined.guest_ticks == 0u && combined.work_units == 0u &&
               combined.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
           "equal target must take precedence over zero work at the current boundary");
    oddytwo_machine_destroy(whole);
    oddytwo_machine_destroy(split);
    return 0;
}

static int case_api_loop_budget(void)
{
    const char *case_name = "api_loop_budget";
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    make_config(&config, shim_image, cartridge_image, "shim", "looping cart");
    EXPECT(case_name, create_machine(case_name, &config, &machine), "machine creation failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 7u, 128u, &run) == ODDYTWO_STATUS_OK,
           "guest setup run failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 100u, 32u, &run) == ODDYTWO_STATUS_OK &&
               run.stop_reason == ODDYTWO_STOP_WORK_LIMIT &&
               run.guest_ticks == 32u && run.work_units == 32u && run.instructions == 16u,
           "looping guest must stop after exactly 32 charged work cycles");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 39u, 32u, &run) == ODDYTWO_STATUS_OK &&
               run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
               run.guest_ticks == 0u && run.work_units == 0u,
           "repeating an equal absolute target must make no further progress");
    EXPECT(case_name, read_ram(case_name, machine, ram) && ram[0x20u] == 0x5Au,
           "bounded loop must preserve guest-written RAM");
    oddytwo_machine_destroy(machine);
    return 0;
}

static int case_unsupported_opcode_policy(void)
{
    const char *case_name = "unsupported_opcode_policy";
    uint8_t unsupported_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memcpy(unsupported_cartridge, cartridge_image, sizeof(unsupported_cartridge));
    unsupported_cartridge[0] = 0x06u;
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    make_config(&config, shim_image, unsupported_cartridge, "shim", "unsupported opcode route");
    EXPECT(case_name, create_machine(case_name, &config, &machine), "machine creation failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 20u, 128u, &run) == ODDYTWO_STATUS_OK &&
               run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
               run.guest_ticks == 2u && run.work_units == 2u && run.instructions == 1u &&
               run.trap_pc == 0x400u && run.trap_opcode == 0x06u,
           "06h must trap at 0400h after only the real two-cycle reset jump");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 2u, 0u, &run) == ODDYTWO_STATUS_OK &&
               run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
               run.guest_ticks == 0u && run.work_units == 0u &&
               run.trap_pc == 0x400u && run.trap_opcode == 0x06u,
           "latched unsupported opcode must repeat before no-progress stop reasons");
    EXPECT(case_name, read_ram(case_name, machine, ram) && ram[0x20u] == 0u,
           "unsupported fetch must not synthesize guest RAM changes");
    EXPECT(case_name, oddytwo_machine_reset(machine) == ODDYTWO_STATUS_OK,
           "reset after trap failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 20u, 128u, &run) == ODDYTWO_STATUS_OK &&
               run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE && run.trap_pc == 0x400u,
           "reset must clear the latched trap and re-execute the mapped reset route");

    uint8_t replacement_shim[ODDYTWO_SHIM_BYTES];
    uint8_t replacement_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    char replacement_shim_label[] = "replacement shim";
    char replacement_cartridge_label[] = "replacement cart";
    memcpy(replacement_shim, shim_image, sizeof(replacement_shim));
    memcpy(replacement_cartridge, cartridge_image, sizeof(replacement_cartridge));
    make_config(&config, replacement_shim, replacement_cartridge,
                replacement_shim_label, replacement_cartridge_label);
    EXPECT(case_name,
           oddytwo_machine_replace_routes(machine, &config) == ODDYTWO_STATUS_OK,
           "valid replacement route must be admitted");
    replacement_shim[0] = 0x00u;
    replacement_cartridge[3] = 0x6Bu;
    replacement_shim_label[0] = 'X';
    replacement_cartridge_label[0] = 'X';
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 7u, 128u, &run) == ODDYTWO_STATUS_OK &&
               run.guest_ticks == 7u && run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
           "successful replacement must start a fresh route at tick zero");
    EXPECT(case_name, read_ram(case_name, machine, ram) && ram[0x20u] == 0x5Au,
           "replacement must execute copied bytes through real decoded instructions");
    oddytwo_identity replacement_identity;
    EXPECT(case_name,
           copy_identity(machine, &replacement_identity) == ODDYTWO_STATUS_OK &&
               identity_label_equals(replacement_identity.shim_label,
                                     replacement_identity.shim_label_size, "replacement shim") &&
               identity_label_equals(replacement_identity.cartridge_label,
                                     replacement_identity.cartridge_label_size, "replacement cart"),
           "replacement must own its copied identity labels");
    oddytwo_machine_destroy(machine);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "expected exactly one named case\n");
        return 2;
    }
    if (strcmp(argv[1], "api_lifecycle") == 0) return case_api_lifecycle();
    if (strcmp(argv[1], "api_instance_isolation") == 0) return case_api_instance_isolation();
    if (strcmp(argv[1], "api_advance_progress") == 0) return case_api_advance_progress();
    if (strcmp(argv[1], "api_loop_budget") == 0) return case_api_loop_budget();
    if (strcmp(argv[1], "guest_ram_progress") == 0) return case_guest_ram_progress();
    if (strcmp(argv[1], "console_copy_guest") == 0) return case_console_copy_guest();
    if (strcmp(argv[1], "guest_input_tracer") == 0) return case_guest_input_tracer();
    if (strcmp(argv[1], "keyboard_joystick_guest") == 0) return case_keyboard_joystick_guest();
    if (strcmp(argv[1], "unsupported_opcode_policy") == 0) return case_unsupported_opcode_policy();
    fprintf(stderr, "unknown named case: %s\n", argv[1]);
    return 2;
}
