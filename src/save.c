#include "machine_internal.h"
#include "sha256.h"

#include <stdlib.h>
#include <string.h>

enum {
    SAVE_VERSION = 1,
    SAVE_HEADER_BYTES = 132,
    SAVE_DIGEST_BYTES = 32,
    SAVE_MIN_BYTES = 88107,
    SAVE_FRAME_BYTES = ODDYTWO_VIDEO_FRAME_BYTES + 16,
    SAVE_EVENT_BYTES = 18,
    SAVE_SAMPLE_BYTES = 18,
    SAVE_MAX_BYTES = SAVE_MIN_BYTES + SAVE_FRAME_BYTES +
                     ODDYTWO_INPUT_QUEUE_CAPACITY * SAVE_EVENT_BYTES +
                     ODDYTWO_AUDIO_QUEUE_CAPACITY * SAVE_SAMPLE_BYTES
};

_Static_assert(SAVE_MAX_BYTES <= ODDYTWO_SAVE_MAX_BYTES, "save exceeds contract");
_Static_assert(sizeof(oddytwo_machine) + 4096u <= ODDYTWO_RESTORE_TEMP_MAX_BYTES,
               "restore needs one machine and space for scalar scratch");

static const uint8_t save_magic[] = {'O', 'D', 'D', 'Y', 'S', 'A', 'V', 'E'};

static int stock_route(const oddytwo_owned_routes *routes)
{
    const oddytwo_identity *id = &routes->identity;
    return id->profile_id == ODDYTWO_PROFILE_STOCK_NTSC_8244 &&
           id->board_id == ODDYTWO_BOARD_UNBANKED_2K &&
           id->shim_route_id == ODDYTWO_ROUTE_STOCK_NTSC_BIOS &&
           id->cartridge_route_id == ODDYTWO_ROUTE_STOCK_CARTRIDGE &&
           routes->character_identity.route_id == ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE;
}

static size_t save_size(const oddytwo_machine *machine)
{
    return SAVE_MIN_BYTES + machine->input_count * SAVE_EVENT_BYTES +
           machine->vdc.audio_count * SAVE_SAMPLE_BYTES +
           (machine->vdc.completed_valid ? SAVE_FRAME_BYTES : 0u);
}

static void write_le(uint8_t *bytes, uint64_t value, size_t width)
{
    for (size_t i = 0; i < width; ++i) {
        bytes[i] = (uint8_t)(value >> (8u * i));
    }
}

static uint64_t read_le(const uint8_t *bytes, size_t width)
{
    uint64_t value = 0;
    for (size_t i = 0; i < width; ++i) {
        value |= (uint64_t)bytes[i] << (8u * i);
    }
    return value;
}

static void write_header(uint8_t *bytes, size_t size, const oddytwo_owned_routes *routes)
{
    const oddytwo_identity *id = &routes->identity;
    memcpy(bytes, save_magic, sizeof(save_magic));
    write_le(bytes + 8, SAVE_VERSION, 4);
    write_le(bytes + 12, size, 4);
    write_le(bytes + 16, id->profile_id, 4);
    write_le(bytes + 20, id->board_id, 4);
    write_le(bytes + 24, id->shim_route_id, 4);
    write_le(bytes + 28, id->cartridge_route_id, 4);
    write_le(bytes + 32, routes->character_identity.route_id, 4);
    oddytwo_sha256(routes->shim, sizeof(routes->shim), bytes + 36);
    oddytwo_sha256(routes->cartridge, sizeof(routes->cartridge), bytes + 68);
    oddytwo_sha256(routes->character_table, sizeof(routes->character_table), bytes + 100);
}

static oddytwo_status check_header(const uint8_t *bytes, size_t size,
                                   const oddytwo_owned_routes *routes)
{
    if (size < SAVE_MIN_BYTES || size > SAVE_MAX_BYTES ||
        memcmp(bytes, save_magic, sizeof(save_magic)) != 0 ||
        read_le(bytes + 12, 4) != size) return ODDYTWO_STATUS_INVALID_SAVE;
    if (read_le(bytes + 8, 4) != SAVE_VERSION) return ODDYTWO_STATUS_UNSUPPORTED;

    uint8_t digest[SAVE_DIGEST_BYTES];
    oddytwo_sha256(bytes, size - SAVE_DIGEST_BYTES, digest);
    if (memcmp(digest, bytes + size - SAVE_DIGEST_BYTES, sizeof(digest)) != 0) {
        return ODDYTWO_STATUS_INVALID_SAVE;
    }
    uint8_t expected[SAVE_HEADER_BYTES];
    write_header(expected, size, routes);
    if (memcmp(expected, bytes, 36) != 0) return ODDYTWO_STATUS_INVALID_SAVE;
    if (memcmp(expected + 36, bytes + 36, sizeof(expected) - 36) != 0) {
        return ODDYTWO_STATUS_DIGEST_MISMATCH;
    }
    return ODDYTWO_STATUS_OK;
}

/* Exactly one direction is active. The body ends before the checksum. */
typedef struct save_cursor {
    const uint8_t *input;
    uint8_t *output;
    size_t remaining;
} save_cursor;

static int transfer_bytes(save_cursor *cursor, void *field, size_t size)
{
    if (size > cursor->remaining) return 0;
    if (cursor->input) {
        memcpy(field, cursor->input, size);
        cursor->input += size;
    } else {
        memcpy(cursor->output, field, size);
        cursor->output += size;
    }
    cursor->remaining -= size;
    return 1;
}

static int transfer_number(save_cursor *cursor, uint64_t *value, size_t width)
{
    if (width > cursor->remaining) return 0;
    if (cursor->input) {
        *value = read_le(cursor->input, width);
        cursor->input += width;
    } else {
        write_le(cursor->output, *value, width);
        cursor->output += width;
    }
    cursor->remaining -= width;
    return 1;
}

static int transfer_u8(save_cursor *cursor, uint8_t *value)
{
    return transfer_bytes(cursor, value, 1);
}

static int transfer_u16(save_cursor *cursor, uint16_t *value)
{
    uint64_t number = *value;
    if (!transfer_number(cursor, &number, 2)) return 0;
    if (cursor->input) *value = (uint16_t)number;
    return 1;
}

static int transfer_u32(save_cursor *cursor, uint32_t *value)
{
    uint64_t number = *value;
    if (!transfer_number(cursor, &number, 4)) return 0;
    if (cursor->input) *value = (uint32_t)number;
    return 1;
}

static int transfer_u64(save_cursor *cursor, uint64_t *value)
{
    uint64_t number = *value;
    if (!transfer_number(cursor, &number, 8)) return 0;
    if (cursor->input) *value = (uint64_t)number;
    return 1;
}

static int transfer_cpu(save_cursor *cursor, oddytwo_cpu *cpu)
{
    if (!transfer_bytes(cursor, cpu->ram, sizeof(cpu->ram))) return 0;
    if (!transfer_u8(cursor, &cpu->accumulator)) return 0;
    if (!transfer_u8(cursor, &cpu->psw)) return 0;
    if (!transfer_u8(cursor, &cpu->flag1)) return 0;
    if (!transfer_u8(cursor, &cpu->memory_bank)) return 0;
    if (!transfer_u8(cursor, &cpu->p1_latch)) return 0;
    if (!transfer_u8(cursor, &cpu->p2_latch)) return 0;
    if (!transfer_u8(cursor, &cpu->bus_latch)) return 0;
    if (!transfer_u8(cursor, &cpu->timer)) return 0;
    if (!transfer_u8(cursor, &cpu->timer_prescaler)) return 0;
    if (!transfer_u8(cursor, &cpu->counter_ticks_since_edge)) return 0;
    if (!transfer_u8(cursor, &cpu->timer_running)) return 0;
    if (!transfer_u8(cursor, &cpu->counter_running)) return 0;
    if (!transfer_u8(cursor, &cpu->t1_previous)) return 0;
    if (!transfer_u8(cursor, &cpu->timer_overflow)) return 0;
    if (!transfer_u8(cursor, &cpu->timer_irq_pending)) return 0;
    if (!transfer_u8(cursor, &cpu->external_interrupt_enabled)) return 0;
    if (!transfer_u8(cursor, &cpu->timer_interrupt_enabled)) return 0;
    if (!transfer_u8(cursor, &cpu->irq_active)) return 0;
    if (!transfer_u8(cursor, &cpu->irq_kind)) return 0;
    if (!transfer_u8(cursor, &cpu->instruction_debt)) return 0;
    if (!transfer_u16(cursor, &cpu->pc)) return 0;
    if (!transfer_u8(cursor, &cpu->trap_latched)) return 0;
    if (!transfer_u16(cursor, &cpu->trap_pc)) return 0;
    if (!transfer_u8(cursor, &cpu->trap_opcode)) return 0;
    return 1;
}

static int transfer_input(save_cursor *cursor, oddytwo_input_state *state)
{
    return transfer_bytes(cursor, state->keyboard_rows, sizeof(state->keyboard_rows)) &&
           transfer_bytes(cursor, state->joystick_ports, sizeof(state->joystick_ports)) &&
           oddytwo_input_state_is_valid(state);
}

static int transfer_inputs(save_cursor *cursor, oddytwo_machine *machine)
{
    uint16_t count = (uint16_t)machine->input_count;
    if (!transfer_input(cursor, &machine->held_input) ||
        !transfer_u16(cursor, &count) || count > ODDYTWO_INPUT_QUEUE_CAPACITY) return 0;
    if (cursor->input) {
        machine->input_count = count;
        machine->input_head = 0;
    }
    uint64_t previous = machine->guest_ticks;
    for (size_t i = 0; i < count; ++i) {
        size_t index = (machine->input_head + i) % ODDYTWO_INPUT_QUEUE_CAPACITY;
        oddytwo_input_event *event = &machine->input_queue[index];
        if (!transfer_u64(cursor, &event->guest_tick) || event->guest_tick < previous ||
            !transfer_input(cursor, &event->state)) return 0;
        previous = event->guest_tick;
    }
    return 1;
}

static int transfer_vdc(save_cursor *cursor, oddytwo_vdc *vdc)
{
    if (!transfer_bytes(cursor, vdc->regular_character, sizeof(vdc->regular_character))) return 0;
    if (!transfer_bytes(cursor, vdc->quad, sizeof(vdc->quad))) return 0;
    if (!transfer_bytes(cursor, vdc->sprite_y, sizeof(vdc->sprite_y))) return 0;
    if (!transfer_bytes(cursor, vdc->sprite_x, sizeof(vdc->sprite_x))) return 0;
    if (!transfer_bytes(cursor, vdc->sprite_attribute, sizeof(vdc->sprite_attribute))) return 0;
    if (!transfer_bytes(cursor, vdc->sprite_shape, sizeof(vdc->sprite_shape))) return 0;
    if (!transfer_bytes(cursor, vdc->grid_horizontal, sizeof(vdc->grid_horizontal))) return 0;
    if (!transfer_bytes(cursor, vdc->grid_horizontal_ninth, sizeof(vdc->grid_horizontal_ninth))) return 0;
    if (!transfer_bytes(cursor, vdc->grid_vertical, sizeof(vdc->grid_vertical))) return 0;
    if (!transfer_u8(cursor, &vdc->display_control)) return 0;
    if (!transfer_u8(cursor, &vdc->color_latch)) return 0;
    if (!transfer_u8(cursor, &vdc->overlap_enable)) return 0;
    if (!transfer_u8(cursor, &vdc->overlap_status)) return 0;
    if (!transfer_u8(cursor, &vdc->position_frozen)) return 0;
    if (!transfer_u8(cursor, &vdc->sound_service_pending)) return 0;
    if (!transfer_u8(cursor, &vdc->frame_irq_pending)) return 0;
    if (!transfer_u8(cursor, &vdc->latched_beam_x)) return 0;
    if (!transfer_u8(cursor, &vdc->latched_beam_y)) return 0;
    if (!transfer_u8(cursor, &vdc->sound_control)) return 0;
    if (!transfer_u32(cursor, &vdc->tone_shift)) return 0;
    if (!transfer_u8(cursor, &vdc->shifted_bit)) return 0;
    if (!transfer_u8(cursor, &vdc->sound_service_count)) return 0;
    if (!transfer_u8(cursor, &vdc->sample_phase)) return 0;
    if (!transfer_u8(cursor, &vdc->low_rate_phase)) return 0;
    if (!transfer_u16(cursor, &vdc->raster_line)) return 0;
    if (!transfer_u16(cursor, &vdc->raster_dot)) return 0;
    if (!transfer_bytes(cursor, vdc->working, sizeof(vdc->working)) ||
        !transfer_u8(cursor, &vdc->completed_valid) || vdc->completed_valid > 1) return 0;
    if (vdc->completed_valid &&
        (!transfer_bytes(cursor, vdc->completed, sizeof(vdc->completed)) ||
         !transfer_u64(cursor, &vdc->completed_info.sequence) ||
         !transfer_u64(cursor, &vdc->completed_info.completion_guest_tick))) return 0;
    return transfer_u64(cursor, &vdc->frame_sequence);
}

static int transfer_audio(save_cursor *cursor, oddytwo_vdc *vdc)
{
    uint16_t count = (uint16_t)vdc->audio_count;
    if (!transfer_u16(cursor, &count) || count > ODDYTWO_AUDIO_QUEUE_CAPACITY) return 0;
    if (cursor->input) {
        vdc->audio_count = count;
        vdc->audio_head = 0;
    }
    for (size_t i = 0; i < count; ++i) {
        size_t index = (vdc->audio_head + i) % ODDYTWO_AUDIO_QUEUE_CAPACITY;
        oddytwo_audio_sample *sample = &vdc->audio[index];
        uint16_t value = (uint16_t)sample->value;
        if (!transfer_u64(cursor, &sample->sequence) ||
            !transfer_u64(cursor, &sample->guest_tick) ||
            !transfer_u16(cursor, &value) || value > INT16_MAX) return 0;
        if (cursor->input) sample->value = (int16_t)value;
    }
    return transfer_u64(cursor, &vdc->audio_sequence);
}

static int transfer_body(save_cursor *cursor, oddytwo_machine *machine)
{
    return transfer_u64(cursor, &machine->guest_ticks) &&
           transfer_bytes(cursor, machine->external_ram, sizeof(machine->external_ram)) &&
           transfer_cpu(cursor, &machine->cpu) && transfer_inputs(cursor, machine) &&
           transfer_vdc(cursor, &machine->vdc) && transfer_audio(cursor, &machine->vdc) &&
           cursor->remaining == 0;
}

static int valid_cpu(const oddytwo_cpu *cpu)
{
    if (cpu->flag1 > 1 || cpu->memory_bank > 1 || cpu->t1_previous > 1 ||
        cpu->timer_overflow > 1 || cpu->timer_irq_pending > 1 ||
        cpu->external_interrupt_enabled > 1 || cpu->timer_interrupt_enabled > 1 ||
        cpu->irq_active > 1 || cpu->trap_latched > 1 ||
        cpu->timer_running > 1 || cpu->counter_running > 1 ||
        (cpu->timer_running && cpu->counter_running)) return 0;
    if (!(cpu->psw & 8u) || cpu->pc > ODDYTWO_CPU_ADDRESS_MASK ||
        cpu->trap_pc > ODDYTWO_CPU_ADDRESS_MASK || cpu->instruction_debt > 1 ||
        cpu->timer_prescaler >= ODDYTWO_CPU_TIMER_PRESCALE ||
        cpu->counter_ticks_since_edge > 3 || cpu->irq_kind > 2 ||
        (cpu->irq_kind != 0) != cpu->irq_active) return 0;
    if (cpu->trap_latched) {
        return !cpu->instruction_debt && cpu->trap_pc == cpu->pc &&
               !oddytwo_cpu_opcode_supported(cpu->trap_opcode) &&
               cpu->trap_opcode == cpu->bus.read_program(cpu->bus_context, cpu->pc);
    }
    return cpu->trap_pc == 0 && cpu->trap_opcode == 0;
}

static int valid_pixels(const uint8_t *pixels)
{
    for (size_t i = 0; i < ODDYTWO_VIDEO_FRAME_BYTES; ++i) {
        if (pixels[i] > 15) return 0;
    }
    return 1;
}

static int valid_video(const oddytwo_vdc *vdc, uint64_t ticks)
{
    const uint64_t frame_dots = ODDYTWO_VDC_LINES_PER_FRAME * ODDYTWO_VDC_DOTS_PER_LINE;
    const uint64_t step = ODDYTWO_VDC_DOTS_PER_TICK;
    uint64_t dots = (ticks % frame_dots) * step;
    uint64_t frames = (ticks / frame_dots) * step + dots / frame_dots;
    uint64_t raster = dots % frame_dots;
    if (vdc->frame_sequence != frames ||
        vdc->raster_line != raster / ODDYTWO_VDC_DOTS_PER_LINE ||
        vdc->raster_dot != raster % ODDYTWO_VDC_DOTS_PER_LINE ||
        !valid_pixels(vdc->working)) return 0;
    if (!vdc->completed_valid) return 1;
    uint64_t completion = (frames / step) * frame_dots +
                          ((frames % step) * frame_dots + step - 1) / step;
    return frames != 0 && vdc->completed_info.sequence == frames &&
           vdc->completed_info.completion_guest_tick == completion &&
           valid_pixels(vdc->completed);
}

static int valid_sample(int16_t value)
{
    for (int volume = 0; volume <= 15; ++volume) {
        if (value == volume * INT16_MAX / 15) return 1;
    }
    return 0;
}

static int valid_audio(const oddytwo_vdc *vdc, uint64_t ticks)
{
    const uint64_t period = ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS;
    uint64_t sequence = ticks / period;
    if (vdc->audio_sequence != sequence || vdc->sample_phase != ticks % period ||
        vdc->low_rate_phase != sequence % 4 || vdc->audio_count > sequence) return 0;
    sequence -= vdc->audio_count;
    for (size_t i = 0; i < vdc->audio_count; ++i) {
        const oddytwo_audio_sample *sample = &vdc->audio[i];
        ++sequence;
        if (sample->sequence != sequence || sample->guest_tick != sequence * period ||
            !valid_sample(sample->value)) return 0;
    }
    return 1;
}

static int valid_state(const oddytwo_machine *machine)
{
    const oddytwo_vdc *vdc = &machine->vdc;
    if (vdc->position_frozen > 1 || vdc->sound_service_pending > 1 ||
        vdc->frame_irq_pending > 1 || vdc->shifted_bit > 1 ||
        vdc->overlap_enable > 0x3f || vdc->tone_shift > 0xffffff ||
        vdc->sound_service_count >= 24) return 0;
    for (size_t i = 0; i < sizeof(vdc->grid_horizontal_ninth); ++i) {
        if (vdc->grid_horizontal_ninth[i] > 1) return 0;
    }
    return valid_cpu(&machine->cpu) && valid_video(vdc, machine->guest_ticks) &&
           valid_audio(vdc, machine->guest_ticks);
}

oddytwo_status oddytwo_machine_export_save(
    const oddytwo_machine *machine, uint8_t *out_bytes, size_t *inout_capacity)
{
    if (!machine || !inout_capacity) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    if (!stock_route(&machine->routes)) return ODDYTWO_STATUS_UNSUPPORTED;
    size_t size = save_size(machine);
    size_t capacity = out_bytes ? *inout_capacity : 0;
    *inout_capacity = size;
    if (!out_bytes) return ODDYTWO_STATUS_OK;
    if (capacity < size) return ODDYTWO_STATUS_BUFFER_TOO_SMALL;

    write_header(out_bytes, size, &machine->routes);
    save_cursor cursor = {NULL, out_bytes + SAVE_HEADER_BYTES,
                          size - SAVE_HEADER_BYTES - SAVE_DIGEST_BYTES};
    /* The shared traversal writes fields only when cursor.input is set. */
    if (!transfer_body(&cursor, (oddytwo_machine *)machine)) {
        return ODDYTWO_STATUS_INVALID_SAVE;
    }
    size_t payload = size - SAVE_DIGEST_BYTES;
    oddytwo_sha256(out_bytes, payload, out_bytes + payload);
    return ODDYTWO_STATUS_OK;
}

oddytwo_status oddytwo_machine_restore_save(
    oddytwo_machine *machine, const uint8_t *bytes, size_t size)
{
    if (!machine || !bytes) return ODDYTWO_STATUS_INVALID_ARGUMENT;
    if (!stock_route(&machine->routes)) return ODDYTWO_STATUS_UNSUPPORTED;
    oddytwo_status status = check_header(bytes, size, &machine->routes);
    if (status != ODDYTWO_STATUS_OK) return status;

    oddytwo_machine *candidate = malloc(sizeof(*candidate));
    if (!candidate) return ODDYTWO_STATUS_NO_MEMORY;
    /* Preserve destination bindings, including pointers into the live machine.
       The decoder never follows them to write into the destination. */
    memcpy(candidate, machine, sizeof(*candidate));
    save_cursor cursor = {bytes + SAVE_HEADER_BYTES, NULL,
                          size - SAVE_HEADER_BYTES - SAVE_DIGEST_BYTES};
    if (transfer_body(&cursor, candidate) && valid_state(candidate)) {
        memcpy(machine, candidate, sizeof(*machine));
    } else {
        status = ODDYTWO_STATUS_INVALID_SAVE;
    }
    free(candidate);
    return status;
}
