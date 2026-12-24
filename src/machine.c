#include "oddytwo/machine.h"

#include "cpu8048.h"
#include "sha256.h"
#include "vdc8244.h"

#include <stdlib.h>
#include <string.h>

enum {
    ODDYTWO_SHIM_END = 0x0400,
    ODDYTWO_CARTRIDGE_END = 0x0C00,
    ODDYTWO_CARTRIDGE_MIRROR_OFFSET = 0x0400,
    ODDYTWO_P1_VDC_SELECT = 0x08,
    ODDYTWO_P1_RAM_SELECT = 0x10,
    ODDYTWO_P1_COPY_ENABLE = 0x40,
    ODDYTWO_VDC_SPRITE_SHAPE = 0x80,
    ODDYTWO_EXTERNAL_RAM_BYTES = 128,
    ODDYTWO_WATCH_PCS = 8
};

typedef struct oddytwo_owned_routes {
    uint8_t shim[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t character_table[ODDYTWO_CHARACTER_BYTES];
    oddytwo_identity identity;
    oddytwo_character_identity character_identity;
} oddytwo_owned_routes;

struct oddytwo_machine {
    oddytwo_owned_routes routes;
    oddytwo_cpu cpu;
    uint64_t guest_ticks;
    uint8_t external_ram[ODDYTWO_EXTERNAL_RAM_BYTES];
    oddytwo_vdc vdc;
#ifdef ODDYTWO_TESTING
    /* Testing-only per-instruction PC watchpoints for the census harness.
       Placed before held_input; the block changes the padding after
       held_input, so the measured testing input-storage total is 6,175 bytes
       (not 6,174). The installed struct layout is unchanged because this
       block is guarded by ODDYTWO_TESTING. */
    uint16_t watch_pcs[ODDYTWO_WATCH_PCS];
    uint64_t watch_first_ticks[ODDYTWO_WATCH_PCS];
    uint8_t watch_accumulators[ODDYTWO_WATCH_PCS];
    uint8_t watch_hits[ODDYTWO_WATCH_PCS];
    uint8_t watch_count;
#endif
    oddytwo_input_state held_input;
    oddytwo_input_event input_queue[ODDYTWO_INPUT_QUEUE_CAPACITY];
    size_t input_head;
    size_t input_count;
};

#ifdef ODDYTWO_TESTING
static void machine_record_watch_hits(oddytwo_machine *machine)
{
    uint16_t pc = machine->cpu.pc;
    for (size_t index = 0u; index < machine->watch_count; ++index) {
        if (machine->watch_hits[index] == 0u &&
            machine->watch_pcs[index] == pc) {
            machine->watch_hits[index] = 1u;
            machine->watch_first_ticks[index] = machine->guest_ticks;
            machine->watch_accumulators[index] = machine->cpu.accumulator;
        }
    }
}
#endif

static uint8_t machine_read_program(void *context, uint16_t address)
{
    const oddytwo_machine *machine = context;
    address &= ODDYTWO_CPU_ADDRESS_MASK;
    if (address < ODDYTWO_SHIM_END) return machine->routes.shim[address];
    if (address < ODDYTWO_CARTRIDGE_END) {
        return machine->routes.cartridge[address - ODDYTWO_SHIM_END];
    }
    return machine->routes.cartridge[
        ODDYTWO_CARTRIDGE_MIRROR_OFFSET + (address - ODDYTWO_CARTRIDGE_END)];
}

static uint8_t machine_read_bus(void *context)
{
    const oddytwo_machine *machine = context;
    if (machine == NULL || (machine->cpu.p1_latch & 0x04u) != 0u) return 0xFFu;

    uint8_t selector = (uint8_t)(machine->cpu.p2_latch & 0x07u);
    if (selector > ODDYTWO_JOYSTICK_PORT_1) return 0xFFu;

    uint8_t pressed = machine->held_input.joystick_ports[selector];
    return (uint8_t)(0xE0u | (uint8_t)(~pressed & 0x1Fu));
}

static void machine_write_bus(void *context, uint8_t value)
{
    (void)context;
    (void)value;
}

static uint8_t machine_read_external_data(void *context, uint8_t address)
{
    oddytwo_machine *machine = context;
    if (machine == NULL) return 0xFFu;

    uint8_t value = 0xFFu;
    uint8_t p1 = machine->cpu.p1_latch;
    int copy_enabled = (p1 & ODDYTWO_P1_COPY_ENABLE) != 0u;
    int admitted_vdc_read = address == ODDYTWO_VDC_SPRITE_SHAPE ||
                            address == 0xA0u || address == 0xA1u ||
                            address == 0xA2u || address == 0xA4u ||
                            address == 0xA5u;
    if ((p1 & ODDYTWO_P1_VDC_SELECT) == 0u && !copy_enabled) {
        if (admitted_vdc_read != 0) {
            value &= oddytwo_vdc_read_register(&machine->vdc, address);
        }
#ifdef ODDYTWO_TESTING
        else {
            oddytwo_vdc_test_note_unhandled_read(&machine->vdc, address);
        }
#endif
    }
    if ((p1 & ODDYTWO_P1_RAM_SELECT) == 0u &&
        address < ODDYTWO_EXTERNAL_RAM_BYTES) {
        value &= machine->external_ram[address];
    }
    return value;
}

static void machine_write_external_data(void *context, uint8_t address,
                                        uint8_t value)
{
    oddytwo_machine *machine = context;
    if (machine == NULL) return;

    uint8_t p1 = machine->cpu.p1_latch;
    int copy_enabled = (p1 & ODDYTWO_P1_COPY_ENABLE) != 0u;
    if ((p1 & ODDYTWO_P1_RAM_SELECT) == 0u && !copy_enabled &&
        address < ODDYTWO_EXTERNAL_RAM_BYTES) {
        machine->external_ram[address] = value;
    }
    if ((p1 & ODDYTWO_P1_VDC_SELECT) == 0u) {
        oddytwo_vdc_write_register(&machine->vdc, address, value);
    }
}

static uint8_t machine_read_port_pins(void *context, uint8_t port)
{
    const oddytwo_machine *machine = context;
    if (machine == NULL || port != 2u || (machine->cpu.p1_latch & 0x04u) != 0u) {
        return 0xFFu;
    }

    uint8_t row = (uint8_t)(machine->cpu.p2_latch & 0x07u);
    uint8_t pressed = machine->held_input.keyboard_rows[row];
    if (pressed == 0u) return 0xFFu;

    uint8_t column = 7u;
    while ((pressed & (uint8_t)(1u << column)) == 0u) --column;
    uint8_t encoded_column = (uint8_t)((~column) & 0x07u);
    return (uint8_t)(0x0Fu | (uint8_t)(encoded_column << 5u));
}

static void machine_write_port(void *context, uint8_t port, uint8_t value)
{
    (void)context;
    (void)port;
    (void)value;
}

static uint8_t machine_read_test_pin(void *context, oddytwo_cpu_test_pin pin)
{
    const oddytwo_machine *machine = context;
    if (pin == ODDYTWO_CPU_TEST_INT && machine != NULL) {
        return machine->vdc.sound_service_pending != 0u ||
                       machine->vdc.frame_irq_pending != 0u
                   ? 0u
                   : 1u;
    }
    return 1u;
}

static const oddytwo_cpu_bus machine_cpu_bus = {
    .read_program = machine_read_program,
    .read_bus = machine_read_bus,
    .write_bus = machine_write_bus,
    .read_port_pins = machine_read_port_pins,
    .write_port = machine_write_port,
    .read_test_pin = machine_read_test_pin,
    .read_external_data = machine_read_external_data,
    .write_external_data = machine_write_external_data
};

static oddytwo_status prepare_routes(
    const oddytwo_machine_config *config,
    const oddytwo_character_descriptor *characters,
    const oddytwo_stock_media *stock_media,
    oddytwo_owned_routes *routes)
{
    if (config == NULL || routes == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    int original_route =
        config->profile_id == ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244 &&
        config->shim_route_id == ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM &&
        config->cartridge_route_id == ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    int hello_route =
        config->profile_id == ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244 &&
        config->shim_route_id == ODDYTWO_ROUTE_ORIGINAL_HELLO_FIRMWARE &&
        config->cartridge_route_id ==
            ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE;
    int joystick_route =
        config->profile_id == ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ &&
        config->shim_route_id == ODDYTWO_ROUTE_ORIGINAL_JOYSTICK_FIRMWARE &&
        config->cartridge_route_id ==
            ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE;
    int collision_route =
        config->profile_id == ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ &&
        config->shim_route_id == ODDYTWO_ROUTE_ORIGINAL_COLLISION_FIRMWARE &&
        config->cartridge_route_id ==
            ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE;
    int stock_route =
        config->profile_id == ODDYTWO_PROFILE_STOCK_NTSC_8244 &&
        config->shim_route_id == ODDYTWO_ROUTE_STOCK_NTSC_BIOS &&
        config->cartridge_route_id == ODDYTWO_ROUTE_STOCK_CARTRIDGE &&
        characters != NULL &&
        characters->route_id == ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE;
    if (config->board_id != ODDYTWO_BOARD_UNBANKED_2K ||
        (!original_route && !hello_route && !joystick_route && !collision_route &&
         !stock_route)) {
        return ODDYTWO_STATUS_UNSUPPORTED;
    }
    if (stock_route && stock_media == NULL) return ODDYTWO_STATUS_UNSUPPORTED;
    if (stock_media != NULL && !stock_route) return ODDYTWO_STATUS_UNSUPPORTED;
    if ((hello_route || collision_route) && characters == NULL) {
        return ODDYTWO_STATUS_UNSUPPORTED;
    }
    if (joystick_route && characters != NULL) return ODDYTWO_STATUS_UNSUPPORTED;
    if (characters != NULL) {
        if (characters->route_id == ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE) {
            if (stock_route) return ODDYTWO_STATUS_UNSUPPORTED;
        } else if (characters->route_id == ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE) {
            if (!stock_route) return ODDYTWO_STATUS_UNSUPPORTED;
        } else {
            return ODDYTWO_STATUS_UNSUPPORTED;
        }
    }
    if (config->shim.data == NULL || config->shim.size != ODDYTWO_SHIM_BYTES ||
        config->cartridge.data == NULL || config->cartridge.size != ODDYTWO_CARTRIDGE_BYTES) {
        return ODDYTWO_STATUS_INVALID_MEDIA;
    }
    if (config->shim_label_size > ODDYTWO_ID_LABEL_MAX_BYTES ||
        config->cartridge_label_size > ODDYTWO_ID_LABEL_MAX_BYTES ||
        (config->shim_label_size > 0u && config->shim_label == NULL) ||
        (config->cartridge_label_size > 0u && config->cartridge_label == NULL)) {
        return ODDYTWO_STATUS_INVALID_MEDIA;
    }
    if (characters != NULL &&
        (characters->table.data == NULL ||
         characters->table.size != ODDYTWO_CHARACTER_BYTES ||
         characters->label_size > ODDYTWO_ID_LABEL_MAX_BYTES ||
         (characters->label_size > 0u && characters->label == NULL))) {
        return ODDYTWO_STATUS_INVALID_MEDIA;
    }
    if (stock_route) {
        uint8_t actual[32];
        oddytwo_sha256(config->shim.data, config->shim.size, actual);
        if (memcmp(actual, stock_media->bios_digest.bytes, sizeof(actual)) != 0) {
            return ODDYTWO_STATUS_DIGEST_MISMATCH;
        }
        oddytwo_sha256(config->cartridge.data, config->cartridge.size, actual);
        if (memcmp(actual, stock_media->cartridge_digest.bytes,
                   sizeof(actual)) != 0) {
            return ODDYTWO_STATUS_DIGEST_MISMATCH;
        }
        oddytwo_sha256(characters->table.data, characters->table.size, actual);
        if (memcmp(actual, stock_media->character_digest.bytes,
                   sizeof(actual)) != 0) {
            return ODDYTWO_STATUS_DIGEST_MISMATCH;
        }
    }

    memset(routes, 0, sizeof(*routes));
    routes->identity.profile_id = config->profile_id;
    routes->identity.board_id = config->board_id;
    routes->identity.shim_route_id = config->shim_route_id;
    routes->identity.cartridge_route_id = config->cartridge_route_id;
    routes->identity.shim_label_size = config->shim_label_size;
    routes->identity.cartridge_label_size = config->cartridge_label_size;

    memcpy(routes->shim, config->shim.data, ODDYTWO_SHIM_BYTES);
    memcpy(routes->cartridge, config->cartridge.data, ODDYTWO_CARTRIDGE_BYTES);
    if (config->shim_label_size > 0u) {
        memcpy(routes->identity.shim_label, config->shim_label, config->shim_label_size);
    }
    if (config->cartridge_label_size > 0u) {
        memcpy(routes->identity.cartridge_label,
               config->cartridge_label,
               config->cartridge_label_size);
    }
    if (characters != NULL) {
        routes->character_identity.route_id = characters->route_id;
        routes->character_identity.label_size = characters->label_size;
        memcpy(routes->character_table, characters->table.data,
               ODDYTWO_CHARACTER_BYTES);
        if (characters->label_size > 0u) {
            memcpy(routes->character_identity.label, characters->label,
                   characters->label_size);
        }
    }
    return ODDYTWO_STATUS_OK;
}

static void power_on(oddytwo_machine *machine)
{
    machine->guest_ticks = 0u;
    memset(machine->external_ram, 0, sizeof(machine->external_ram));
    uint32_t character_route_id = machine->routes.character_identity.route_id;
    const uint8_t *character_table =
        (character_route_id == ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE ||
         character_route_id == ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE)
            ? machine->routes.character_table
            : NULL;
    oddytwo_vdc_init(
        &machine->vdc,
        character_table,
        machine->routes.identity.profile_id);
    memset(&machine->held_input, 0, sizeof(machine->held_input));
    memset(machine->input_queue, 0, sizeof(machine->input_queue));
    machine->input_head = 0u;
    machine->input_count = 0u;
    oddytwo_cpu_init(&machine->cpu, &machine_cpu_bus, machine);
}

static int input_state_is_valid(const oddytwo_input_state *state)
{
    static const uint8_t row_masks[8] = {
        0xFFu, 0xF3u, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x00u, 0x00u
    };
    for (size_t row = 0u; row < 8u; ++row) {
        if ((state->keyboard_rows[row] & (uint8_t)~row_masks[row]) != 0u) return 0;
    }
    for (size_t port = 0u; port < 2u; ++port) {
        if ((state->joystick_ports[port] & 0xE0u) != 0u) return 0;
    }
    return 1;
}

static void copy_input_state(oddytwo_input_state *destination,
                             const oddytwo_input_state *source)
{
    memcpy(destination->keyboard_rows, source->keyboard_rows,
           sizeof(destination->keyboard_rows));
    memcpy(destination->joystick_ports, source->joystick_ports,
           sizeof(destination->joystick_ports));
}

static void machine_apply_due_input(oddytwo_machine *machine,
                                    oddytwo_run_result *result)
{
    while (machine->input_count > 0u &&
           machine->input_queue[machine->input_head].guest_tick <= machine->guest_ticks) {
        oddytwo_input_event *event = &machine->input_queue[machine->input_head];
        copy_input_state(&machine->held_input, &event->state);
        memset(event, 0, sizeof(*event));
        machine->input_head = (machine->input_head + 1u) % ODDYTWO_INPUT_QUEUE_CAPACITY;
        --machine->input_count;
        ++result->applied_input_events;
    }
}

static void fill_trap_result(const oddytwo_cpu *cpu, oddytwo_run_result *result)
{
    result->stop_reason = ODDYTWO_STOP_UNSUPPORTED_OPCODE;
    result->trap_pc = cpu->trap_pc;
    result->trap_opcode = cpu->trap_opcode;
}

static oddytwo_status machine_create(
    const oddytwo_machine_config *config,
    const oddytwo_character_descriptor *characters,
    const oddytwo_stock_media *stock_media,
    oddytwo_machine **out_machine)
{
    if (out_machine == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    *out_machine = NULL;
    if (config == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;

    oddytwo_owned_routes routes;
    oddytwo_status status = prepare_routes(config, characters, stock_media, &routes);
    if (status != ODDYTWO_STATUS_OK) return status;

    oddytwo_machine *machine = malloc(sizeof(*machine));
    if (machine == NULL) return ODDYTWO_STATUS_NO_MEMORY;
    memset(machine, 0, sizeof(*machine));
    machine->routes = routes;
    power_on(machine);
    *out_machine = machine;
    return ODDYTWO_STATUS_OK;
}

oddytwo_status oddytwo_machine_create(
    const oddytwo_machine_config *config,
    oddytwo_machine **out_machine)
{
    return machine_create(config, NULL, NULL, out_machine);
}

oddytwo_status oddytwo_machine_create_with_characters(
    const oddytwo_machine_config *config,
    const oddytwo_character_descriptor *characters,
    oddytwo_machine **out_machine)
{
    if (out_machine == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    *out_machine = NULL;
    if (characters == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    return machine_create(config, characters, NULL, out_machine);
}

oddytwo_status oddytwo_machine_create_stock(
    const oddytwo_stock_media *media,
    oddytwo_machine **out_machine)
{
    if (out_machine == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    *out_machine = NULL;
    if (media == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    return machine_create(&media->config, &media->characters, media, out_machine);
}

void oddytwo_machine_destroy(oddytwo_machine *machine)
{
    free(machine);
}

oddytwo_status oddytwo_machine_reset(oddytwo_machine *machine)
{
    if (machine == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    oddytwo_cpu_warm_reset(&machine->cpu);
    return ODDYTWO_STATUS_OK;
}

static oddytwo_status machine_replace_routes(
    oddytwo_machine *machine,
    const oddytwo_machine_config *config,
    const oddytwo_character_descriptor *characters,
    const oddytwo_stock_media *stock_media)
{
    if (machine == NULL || config == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;

    oddytwo_owned_routes replacement;
    oddytwo_status status =
        prepare_routes(config, characters, stock_media, &replacement);
    if (status != ODDYTWO_STATUS_OK) return status;

    machine->routes = replacement;
    power_on(machine);
    return ODDYTWO_STATUS_OK;
}

oddytwo_status oddytwo_machine_replace_routes(
    oddytwo_machine *machine,
    const oddytwo_machine_config *config)
{
    return machine_replace_routes(machine, config, NULL, NULL);
}

oddytwo_status oddytwo_machine_replace_routes_with_characters(
    oddytwo_machine *machine,
    const oddytwo_machine_config *config,
    const oddytwo_character_descriptor *characters)
{
    if (machine == NULL || config == NULL || characters == NULL) {
        return ODDYTWO_STATUS_INVALID_ARGUMENT;
    }
    return machine_replace_routes(machine, config, characters, NULL);
}

oddytwo_status oddytwo_machine_replace_routes_stock(
    oddytwo_machine *machine,
    const oddytwo_stock_media *media)
{
    if (machine == NULL || media == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    return machine_replace_routes(machine, &media->config, &media->characters,
                                  media);
}

oddytwo_status oddytwo_machine_enqueue_input(
    oddytwo_machine *machine,
    const oddytwo_input_event *events,
    size_t count)
{
    if (machine == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    if (count > ODDYTWO_INPUT_QUEUE_CAPACITY) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    if (count == 0u) return ODDYTWO_STATUS_OK;
    if (events == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    if (count > ODDYTWO_INPUT_QUEUE_CAPACITY - machine->input_count) {
        return ODDYTWO_STATUS_INPUT_QUEUE_FULL;
    }

    uint64_t previous_tick = machine->guest_ticks;
    if (machine->input_count > 0u) {
        size_t tail = (machine->input_head + machine->input_count - 1u) %
                      ODDYTWO_INPUT_QUEUE_CAPACITY;
        if (machine->input_queue[tail].guest_tick > previous_tick) {
            previous_tick = machine->input_queue[tail].guest_tick;
        }
    }
    for (size_t index = 0u; index < count; ++index) {
        if (!input_state_is_valid(&events[index].state) ||
            events[index].guest_tick < previous_tick) {
            return ODDYTWO_STATUS_INVALID_ARGUMENT;
        }
        previous_tick = events[index].guest_tick;
    }

    for (size_t index = 0u; index < count; ++index) {
        size_t tail = (machine->input_head + machine->input_count) %
                      ODDYTWO_INPUT_QUEUE_CAPACITY;
        oddytwo_input_event *destination = &machine->input_queue[tail];
        memset(destination, 0, sizeof(*destination));
        destination->guest_tick = events[index].guest_tick;
        copy_input_state(&destination->state, &events[index].state);
        ++machine->input_count;
    }
    return ODDYTWO_STATUS_OK;
}

oddytwo_status oddytwo_machine_run_until(
    oddytwo_machine *machine,
    uint64_t target_guest_tick,
    uint64_t work_limit,
    oddytwo_run_result *out_result)
{
    if (machine == NULL || out_result == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    if (target_guest_tick < machine->guest_ticks) return ODDYTWO_STATUS_INVALID_ARGUMENT;

    memset(out_result, 0, sizeof(*out_result));
    out_result->status = ODDYTWO_STATUS_OK;
    out_result->stop_reason = ODDYTWO_STOP_TARGET_REACHED;
    machine_apply_due_input(machine, out_result);
    if (machine->cpu.trap_latched != 0u) {
        fill_trap_result(&machine->cpu, out_result);
        return ODDYTWO_STATUS_OK;
    }
    if (target_guest_tick == machine->guest_ticks) return ODDYTWO_STATUS_OK;
    if (work_limit == 0u) {
        out_result->stop_reason = ODDYTWO_STOP_WORK_LIMIT;
        return ODDYTWO_STATUS_OK;
    }

    while (machine->guest_ticks < target_guest_tick && out_result->work_units < work_limit) {
        if (machine->cpu.instruction_debt == 0u) {
            if (oddytwo_vdc_would_block_next_tick(&machine->vdc)) {
                out_result->stop_reason = ODDYTWO_STOP_OUTPUT_PRESSURE;
                return ODDYTWO_STATUS_OK;
            }
            int retired = 0;
            if (!oddytwo_cpu_dispatch(&machine->cpu, &retired)) {
                fill_trap_result(&machine->cpu, out_result);
                return ODDYTWO_STATUS_OK;
            }
            if (retired != 0) ++out_result->instructions;
#ifdef ODDYTWO_TESTING
            /* Per-instruction PC watchpoint sampling: after the instruction
               retires and before its tick is charged. */
            machine_record_watch_hits(machine);
#endif
        }

        if (oddytwo_vdc_would_block_next_tick(&machine->vdc)) {
            out_result->stop_reason = ODDYTWO_STOP_OUTPUT_PRESSURE;
            return ODDYTWO_STATUS_OK;
        }

        --machine->cpu.instruction_debt;
        ++machine->guest_ticks;
        ++out_result->guest_ticks;
        ++out_result->work_units;
        oddytwo_vdc_advance_tick(&machine->vdc, machine->guest_ticks);
        oddytwo_cpu_charge_tick(&machine->cpu);
        machine_apply_due_input(machine, out_result);
    }

    if (machine->guest_ticks == target_guest_tick) {
        out_result->stop_reason = ODDYTWO_STOP_TARGET_REACHED;
    } else {
        out_result->stop_reason = ODDYTWO_STOP_WORK_LIMIT;
    }
    return ODDYTWO_STATUS_OK;
}

oddytwo_status oddytwo_machine_read_ram(
    const oddytwo_machine *machine,
    uint8_t *out_bytes,
    size_t *inout_capacity)
{
    if (machine == NULL || inout_capacity == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    size_t capacity = *inout_capacity;
    *inout_capacity = ODDYTWO_RAM_BYTES;
    if (out_bytes == NULL) return ODDYTWO_STATUS_OK;
    if (capacity < ODDYTWO_RAM_BYTES) return ODDYTWO_STATUS_BUFFER_TOO_SMALL;
    memcpy(out_bytes, machine->cpu.ram, ODDYTWO_RAM_BYTES);
    return ODDYTWO_STATUS_OK;
}

oddytwo_status oddytwo_machine_copy_identity(
    const oddytwo_machine *machine,
    void *out_identity,
    size_t *inout_capacity)
{
    if (machine == NULL || inout_capacity == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    size_t capacity = *inout_capacity;
    *inout_capacity = sizeof(machine->routes.identity);
    if (out_identity == NULL) return ODDYTWO_STATUS_OK;
    if (capacity < sizeof(machine->routes.identity)) return ODDYTWO_STATUS_BUFFER_TOO_SMALL;
    memcpy(out_identity, &machine->routes.identity, sizeof(machine->routes.identity));
    return ODDYTWO_STATUS_OK;
}

oddytwo_status oddytwo_machine_copy_character_identity(
    const oddytwo_machine *machine,
    void *out_identity,
    size_t *inout_capacity)
{
    if (machine == NULL || inout_capacity == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    size_t capacity = *inout_capacity;
    *inout_capacity = sizeof(machine->routes.character_identity);
    if (out_identity == NULL) return ODDYTWO_STATUS_OK;
    if (capacity < sizeof(machine->routes.character_identity)) {
        return ODDYTWO_STATUS_BUFFER_TOO_SMALL;
    }
    memcpy(out_identity, &machine->routes.character_identity,
           sizeof(machine->routes.character_identity));
    return ODDYTWO_STATUS_OK;
}

oddytwo_status oddytwo_machine_get_av_info(
    const oddytwo_machine *machine,
    oddytwo_av_info *out_info)
{
    if (machine == NULL || out_info == NULL) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    oddytwo_av_info info;
    memset(&info, 0, sizeof(info));
    info.width = ODDYTWO_VIDEO_WIDTH;
    info.height = ODDYTWO_VIDEO_HEIGHT;
    info.stride_bytes = ODDYTWO_VIDEO_STRIDE_BYTES;
    info.video_format = ODDYTWO_VIDEO_FORMAT_INDEXED8;
    info.palette_format = ODDYTWO_PALETTE_FORMAT_RGB_BRIGHT4;
    info.audio_format = ODDYTWO_AUDIO_FORMAT_SIGNED16_MONO_ZOH;
    info.audio_channels = 1u;
    info.audio_sample_period_ticks = ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS;
    info.pending_frame_capacity = ODDYTWO_PENDING_FRAME_CAPACITY;
    info.audio_queue_capacity = ODDYTWO_AUDIO_QUEUE_CAPACITY;
    info.video_frame_bytes = ODDYTWO_VIDEO_FRAME_BYTES;
    info.tick_rate_numerator = 715909u;
    info.tick_rate_denominator = 2u;
    *out_info = info;
    return ODDYTWO_STATUS_OK;
}

oddytwo_status oddytwo_machine_copy_video(
    oddytwo_machine *machine,
    uint8_t *out_pixels,
    size_t *inout_capacity,
    oddytwo_video_frame_info *out_frame_info)
{
    if (machine == NULL || inout_capacity == NULL || out_frame_info == NULL) {
        return ODDYTWO_STATUS_INVALID_ARGUMENT;
    }
    return oddytwo_vdc_copy_video(&machine->vdc, out_pixels,
                                  inout_capacity, out_frame_info);
}

oddytwo_status oddytwo_machine_read_audio(
    oddytwo_machine *machine,
    oddytwo_audio_sample *out_samples,
    size_t capacity,
    size_t *out_count)
{
    if (machine == NULL || out_count == NULL ||
        (out_samples == NULL && capacity > 0u)) {
        return ODDYTWO_STATUS_INVALID_ARGUMENT;
    }
    return oddytwo_vdc_read_audio(&machine->vdc, out_samples, capacity, out_count);
}

#ifdef ODDYTWO_TESTING
typedef struct oddytwo_machine_test_state {
    uint64_t guest_ticks;
    oddytwo_cpu cpu;
    uint8_t external_ram[ODDYTWO_EXTERNAL_RAM_BYTES];
    uint8_t vdc_sprite_shape_80;
    uint8_t vdc_display_enabled;
    oddytwo_input_state held_input;
    oddytwo_input_event input_queue[ODDYTWO_INPUT_QUEUE_CAPACITY];
    size_t input_head;
    size_t input_count;
    oddytwo_vdc vdc;
} oddytwo_machine_test_state;

void oddytwo_machine_test_seed_guest_ticks(oddytwo_machine *machine, uint64_t ticks)
{
    if (machine != NULL) machine->guest_ticks = ticks;
}

void oddytwo_machine_test_copy_state(
    const oddytwo_machine *machine,
    oddytwo_machine_test_state *out_state)
{
    if (machine == NULL || out_state == NULL) return;
    memset(out_state, 0, sizeof(*out_state));
    out_state->guest_ticks = machine->guest_ticks;
    memcpy(&out_state->cpu, &machine->cpu, sizeof(machine->cpu));
    memcpy(out_state->external_ram, machine->external_ram,
           sizeof(out_state->external_ram));
    memcpy(&out_state->vdc, &machine->vdc, sizeof(machine->vdc));
    out_state->vdc_sprite_shape_80 = machine->vdc.sprite_shape[0];
    out_state->vdc_display_enabled =
        (uint8_t)((machine->vdc.display_control & 0x20u) != 0u);
    copy_input_state(&out_state->held_input, &machine->held_input);
    memcpy(out_state->input_queue, machine->input_queue, sizeof(machine->input_queue));
    out_state->input_head = machine->input_head;
    out_state->input_count = machine->input_count;
}

void oddytwo_machine_test_copy_vdc_observation(
    const oddytwo_machine *machine,
    oddytwo_vdc_observation *out_observation)
{
    if (machine == NULL || out_observation == NULL) return;
    memset(out_observation, 0, sizeof(*out_observation));
    out_observation->unhandled_read_seen = machine->vdc.unhandled_read_seen;
    out_observation->unhandled_read_address = machine->vdc.unhandled_read_address;
    out_observation->unhandled_write_seen = machine->vdc.unhandled_write_seen;
    out_observation->unhandled_write_address = machine->vdc.unhandled_write_address;
    out_observation->quad_nonoff_writes = machine->vdc.quad_nonoff_writes;
    out_observation->object_writes_display_enabled =
        machine->vdc.object_writes_display_enabled;
    out_observation->grid_writes_grid_enabled =
        machine->vdc.grid_writes_grid_enabled;
    out_observation->sprite0_x_min = machine->vdc.sprite0_x_min;
    out_observation->sprite0_x_max = machine->vdc.sprite0_x_max;
    out_observation->sprite_seen = machine->vdc.sprite_seen;
    out_observation->beam_x_min = machine->vdc.beam_x_min;
    out_observation->beam_x_max = machine->vdc.beam_x_max;
    out_observation->beam_x_seen = machine->vdc.beam_x_seen;
    out_observation->beam_y_min = machine->vdc.beam_y_min;
    out_observation->beam_y_max = machine->vdc.beam_y_max;
    out_observation->beam_y_seen = machine->vdc.beam_y_seen;
}

void oddytwo_machine_test_copy_character_registers(
    const oddytwo_machine *machine,
    uint8_t out_registers[ODDYTWO_VDC_REGULAR_CHARACTERS]
                        [ODDYTWO_VDC_REGULAR_CHARACTER_REGISTERS])
{
    if (machine == NULL || out_registers == NULL) return;
    memcpy(out_registers, machine->vdc.regular_character,
           sizeof(machine->vdc.regular_character));
}

oddytwo_status oddytwo_machine_test_read_external_ram(
    const oddytwo_machine *machine,
    uint8_t *out_bytes,
    size_t *inout_capacity)
{
    if (machine == NULL || inout_capacity == NULL) {
        return ODDYTWO_STATUS_INVALID_ARGUMENT;
    }
    size_t capacity = *inout_capacity;
    *inout_capacity = ODDYTWO_EXTERNAL_RAM_BYTES;
    if (out_bytes == NULL) return ODDYTWO_STATUS_OK;
    if (capacity < ODDYTWO_EXTERNAL_RAM_BYTES) {
        return ODDYTWO_STATUS_BUFFER_TOO_SMALL;
    }
    memcpy(out_bytes, machine->external_ram, ODDYTWO_EXTERNAL_RAM_BYTES);
    return ODDYTWO_STATUS_OK;
}

void oddytwo_machine_test_watch_pc(oddytwo_machine *machine, uint16_t pc)
{
    if (machine == NULL || machine->watch_count >= ODDYTWO_WATCH_PCS) return;
    size_t index = machine->watch_count;
    machine->watch_pcs[index] = pc;
    machine->watch_first_ticks[index] = 0u;
    machine->watch_accumulators[index] = 0u;
    machine->watch_hits[index] = 0u;
    machine->watch_count = (uint8_t)(index + 1u);
}

int oddytwo_machine_test_watch_result(const oddytwo_machine *machine, uint16_t pc,
                                      uint64_t *out_tick,
                                      uint8_t *out_accumulator)
{
    if (machine == NULL) return 0;
    for (size_t index = 0u; index < machine->watch_count; ++index) {
        if (machine->watch_pcs[index] == pc && machine->watch_hits[index] != 0u) {
            if (out_tick != NULL) *out_tick = machine->watch_first_ticks[index];
            if (out_accumulator != NULL) {
                *out_accumulator = machine->watch_accumulators[index];
            }
            return 1;
        }
    }
    return 0;
}

void oddytwo_machine_test_input_storage(size_t *event_size,
                                        size_t *ring_payload,
                                        size_t *header_metadata,
                                        size_t *total_input_cost)
{
    size_t payload = sizeof(((oddytwo_machine *)0)->input_queue);
    /* Start at held_input so external RAM/VDC bytes before it are not input cost. */
    size_t total = sizeof(oddytwo_machine) - offsetof(oddytwo_machine, held_input);
    if (event_size != NULL) *event_size = sizeof(oddytwo_input_event);
    if (ring_payload != NULL) *ring_payload = payload;
    if (header_metadata != NULL) *header_metadata = total - payload;
    if (total_input_cost != NULL) *total_input_cost = total;
}

int oddytwo_machine_test_seed_av_epoch(oddytwo_machine *machine, uint64_t ticks)
{
    if (machine == NULL || machine->guest_ticks != 0u ||
        machine->vdc.completed_valid != 0u || machine->vdc.audio_count != 0u) {
        return 0;
    }

    const uint64_t frame_dots =
        (uint64_t)ODDYTWO_VDC_DOTS_PER_LINE * ODDYTWO_VDC_LINES_PER_FRAME;
    uint64_t whole_dot_frames = ticks / frame_dots;
    uint64_t partial_ticks = ticks % frame_dots;
    uint64_t partial_dots = partial_ticks * ODDYTWO_VDC_DOTS_PER_TICK;
    uint64_t raster_dots = partial_dots % frame_dots;
    uint64_t completed_frames = whole_dot_frames * ODDYTWO_VDC_DOTS_PER_TICK +
                                partial_dots / frame_dots;
    uint64_t completed_samples = ticks / ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS;

    machine->guest_ticks = ticks;
    machine->vdc.raster_line = (uint16_t)(raster_dots / ODDYTWO_VDC_DOTS_PER_LINE);
    machine->vdc.raster_dot = (uint16_t)(raster_dots % ODDYTWO_VDC_DOTS_PER_LINE);
    machine->vdc.frame_sequence = completed_frames;
    machine->vdc.sample_phase =
        (uint8_t)(ticks % ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS);
    machine->vdc.audio_sequence = completed_samples;
    machine->vdc.low_rate_phase = (uint8_t)(completed_samples & 0x03u);
    machine->vdc.sound_service_count = (uint8_t)(completed_samples % 24u);
    return 1;
}

int oddytwo_machine_test_seed_av_service(oddytwo_machine *machine,
                                         uint8_t count,
                                         int pending)
{
    if (machine == NULL || count >= 24u || (pending != 0 && pending != 1)) return 0;
    machine->vdc.display_control |= 0x04u;
    machine->vdc.sound_service_count = count;
    machine->vdc.sound_service_pending = (uint8_t)pending;
    return 1;
}

void oddytwo_machine_test_av_storage(size_t *machine_size,
                                     size_t *vdc_size,
                                     size_t *audio_record_size,
                                     size_t *audio_ring_bytes,
                                     size_t *surface_bytes,
                                     size_t *vdc_metadata_bytes,
                                     size_t *machine_extra_bytes)
{
    const size_t surfaces = sizeof(((oddytwo_vdc *)0)->working) +
                            sizeof(((oddytwo_vdc *)0)->completed);
    const size_t audio = sizeof(((oddytwo_vdc *)0)->audio);
    if (machine_size != NULL) *machine_size = sizeof(oddytwo_machine);
    if (vdc_size != NULL) *vdc_size = sizeof(oddytwo_vdc);
    if (audio_record_size != NULL) *audio_record_size = sizeof(oddytwo_audio_sample);
    if (audio_ring_bytes != NULL) *audio_ring_bytes = audio;
    if (surface_bytes != NULL) *surface_bytes = surfaces;
    if (vdc_metadata_bytes != NULL) *vdc_metadata_bytes = sizeof(oddytwo_vdc) - surfaces - audio;
    if (machine_extra_bytes != NULL) *machine_extra_bytes =
        sizeof(oddytwo_machine) - sizeof(oddytwo_vdc);
}
#endif
