#include "vdc8244.h"

#include <string.h>

enum {
    VDC_DISPLAY_ENABLE = 0x20,
    VDC_GRID_ENABLE = 0x08,
    VDC_POSITION_FOLLOW = 0x02,
    VDC_DOT_ENABLE = 0x40,
    VDC_WIDE_GRID = 0x80,
    VDC_SOUND_ENABLE = 0x80,
    VDC_SOUND_NOISE = 0x10,
    VDC_SOUND_HIGH_RATE = 0x20,
    VDC_SPRITE_SHAPE_BASE = 0x80,
    VDC_CONTROL = 0xA0,
    VDC_STATUS = 0xA1,
    VDC_OVERLAP = 0xA2,
    VDC_COLOR = 0xA3,
    VDC_BEAM_Y = 0xA4,
    VDC_BEAM_X = 0xA5,
    VDC_SOUND_A7 = 0xA7,
    VDC_SOUND_A8 = 0xA8,
    VDC_SOUND_A9 = 0xA9,
    VDC_SOUND_CONTROL = 0xAA
};

_Static_assert(ODDYTWO_VIDEO_FRAME_BYTES == 87480u,
               "the indexed surface has the declared fixed extent");
_Static_assert(ODDYTWO_VDC_DOTS_PER_LINE <= UINT16_MAX &&
                   ODDYTWO_VDC_LINES_PER_FRAME <= UINT16_MAX,
               "raster coordinates fit their fixed-width fields");

static uint8_t color_bgr_to_rgb(uint8_t bgr, int bright)
{
    uint8_t rgb = (uint8_t)(((bgr & 0x01u) << 2u) |
                            (bgr & 0x02u) |
                            ((bgr & 0x04u) >> 2u));
    if (bright != 0) rgb |= 0x08u;
    return rgb;
}

static uint8_t beam_x(const oddytwo_vdc *vdc)
{
    return (uint8_t)(vdc->raster_dot / 2u);
}

static uint8_t beam_y(const oddytwo_vdc *vdc)
{
    return (uint8_t)(vdc->raster_line & 0xFFu);
}

static void freeze_beam(oddytwo_vdc *vdc)
{
    vdc->latched_beam_x = beam_x(vdc);
    vdc->latched_beam_y = beam_y(vdc);
    vdc->position_frozen = 1u;
}

static void replace_tone_byte(oddytwo_vdc *vdc, unsigned shift, uint8_t value)
{
    uint32_t mask = (uint32_t)0xFFu << shift;
    vdc->tone_shift = (vdc->tone_shift & ~mask) |
                      ((uint32_t)value << shift);
    vdc->tone_shift &= 0x00FFFFFFu;
    vdc->sound_service_count = 0u;
}

void oddytwo_vdc_init(oddytwo_vdc *vdc, const uint8_t *character_table,
                      uint32_t profile_id)
{
    if (vdc == NULL) return;
    memset(vdc, 0, sizeof(*vdc));
    vdc->character_table = character_table;
    /* Profile 1 keeps the live VBlank bit and MSB-first sprites. The
       synthetic frame-IRQ profile and the stock NTSC profile both assert a
       latched VBlank request at line 242, dot 365 and render sprites
       LSB-first; the two properties stay independently assignable. */
    int latched_frame_irq =
        profile_id == ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ ||
        profile_id == ODDYTWO_PROFILE_STOCK_NTSC_8244;
    vdc->frame_irq_enabled = (uint8_t)latched_frame_irq;
    vdc->sprite_lsb_first = (uint8_t)latched_frame_irq;
}

uint8_t oddytwo_vdc_read_register(oddytwo_vdc *vdc, uint8_t address)
{
    if (vdc == NULL) return 0xFFu;
    if (address >= VDC_SPRITE_SHAPE_BASE &&
        address < VDC_SPRITE_SHAPE_BASE + ODDYTWO_VDC_SHAPE_BYTES) {
        return vdc->sprite_shape[address - VDC_SPRITE_SHAPE_BASE];
    }
    if (address == VDC_STATUS) {
        uint8_t status = 0u;
        if (vdc->raster_dot >= 225u && vdc->raster_dot <= 412u) status |= 0x01u;
        if (vdc->position_frozen == 0u) status |= 0x02u;
        if (vdc->sound_service_pending != 0u) status |= 0x04u;
        if ((vdc->frame_irq_enabled != 0u && vdc->frame_irq_pending != 0u) ||
            (vdc->frame_irq_enabled == 0u &&
             (vdc->raster_line > 242u ||
              (vdc->raster_line == 242u && vdc->raster_dot >= 365u)))) {
            status |= 0x08u;
        }
        vdc->sound_service_pending = 0u;
        vdc->frame_irq_pending = 0u;
        return status;
    }
    if (address == VDC_OVERLAP) {
        uint8_t status = vdc->overlap_status;
        vdc->overlap_status = 0u;
        return status;
    }
    if (address == VDC_BEAM_Y) {
        uint8_t result = vdc->position_frozen != 0u ? vdc->latched_beam_y : beam_y(vdc);
#ifdef ODDYTWO_TESTING
        if (vdc->beam_y_seen == 0u) {
            vdc->beam_y_seen = 1u;
            vdc->beam_y_min = result;
            vdc->beam_y_max = result;
        } else {
            if (result < vdc->beam_y_min) vdc->beam_y_min = result;
            if (result > vdc->beam_y_max) vdc->beam_y_max = result;
        }
#endif
        return result;
    }
    if (address == VDC_BEAM_X) {
        uint8_t result = vdc->position_frozen != 0u ? vdc->latched_beam_x : beam_x(vdc);
#ifdef ODDYTWO_TESTING
        if (vdc->beam_x_seen == 0u) {
            vdc->beam_x_seen = 1u;
            vdc->beam_x_min = result;
            vdc->beam_x_max = result;
        } else {
            if (result < vdc->beam_x_min) vdc->beam_x_min = result;
            if (result > vdc->beam_x_max) vdc->beam_x_max = result;
        }
#endif
        vdc->position_frozen = 0u;
        return result;
    }
    if (address == VDC_CONTROL) {
        /* The BIOS gfxoff/gfxon/copier sequence reads A0 back to preserve the
           display state (disasm:o2romsrc:0x011E/0x0129). */
        return vdc->display_control;
    }
#ifdef ODDYTWO_TESTING
    if (vdc->unhandled_read_seen == 0u) {
        vdc->unhandled_read_seen = 1u;
        vdc->unhandled_read_address = address;
    }
#endif
    return 0xFFu;
}

static int vdc_write_matched(oddytwo_vdc *vdc, uint8_t address, uint8_t value)
{
    /* MAME i8244 fix_register_mirrors at the pinned commit: quad Y/X
       registers mirror within each 16-byte block, and A0-AF is mirrored at
       B0-BF. */
    if ((address & 0xC2u) == 0x40u) {
        address = (uint8_t)(address & (uint8_t)~0x0Cu);
    }
    if ((address & 0xE0u) == 0xA0u) {
        address = (uint8_t)(address & (uint8_t)~0x10u);
    }
#ifdef ODDYTWO_TESTING
    /* Census counters: object writes below 80h while the display is enabled
       and grid writes while the grid is enabled are the writes MAME ignores. */
    if (address < 0x80u && (vdc->display_control & VDC_DISPLAY_ENABLE) != 0u) {
        ++vdc->object_writes_display_enabled;
    }
    if (address >= 0xC0u && address <= 0xE9u &&
        (vdc->display_control & VDC_GRID_ENABLE) != 0u) {
        ++vdc->grid_writes_grid_enabled;
    }
#endif
    if (address < 0x10u) {
        size_t sprite = address / 4u;
        switch (address & 0x03u) {
        case 0u: vdc->sprite_y[sprite] = value; break;
        case 1u:
            vdc->sprite_x[sprite] = value;
#ifdef ODDYTWO_TESTING
            /* 0xF8 is the reset/off-screen marker, not a ship position. The
               census range covers active sprite-0 X values only, so a
               no-joystick control can prove an unchanged range. */
            if (sprite == 0u && value != 0xF8u) {
                if (vdc->sprite_seen == 0u) {
                    vdc->sprite_seen = 1u;
                    vdc->sprite0_x_min = value;
                    vdc->sprite0_x_max = value;
                } else {
                    if (value < vdc->sprite0_x_min) vdc->sprite0_x_min = value;
                    if (value > vdc->sprite0_x_max) vdc->sprite0_x_max = value;
                }
            }
#endif
            break;
        case 2u: vdc->sprite_attribute[sprite] = value; break;
        default: break;
        }
        return 1;
    }
    if (address >= 0x10u && address <= 0x3Fu) {
        if (vdc->character_table != NULL &&
            (vdc->display_control & VDC_DISPLAY_ENABLE) == 0u) {
            size_t offset = (size_t)(address - 0x10u);
            size_t character = offset / ODDYTWO_VDC_REGULAR_CHARACTER_REGISTERS;
            size_t register_index = offset % ODDYTWO_VDC_REGULAR_CHARACTER_REGISTERS;
            if (register_index == 0u) value &= 0xFEu;
            if (register_index == 3u) value &= 0x0Fu;
            vdc->regular_character[character][register_index] = value;
        }
        return 1;
    }
    if (address >= VDC_SPRITE_SHAPE_BASE &&
        address < VDC_SPRITE_SHAPE_BASE + ODDYTWO_VDC_SHAPE_BYTES) {
        vdc->sprite_shape[address - VDC_SPRITE_SHAPE_BASE] = value;
        return 1;
    }
    if (address == VDC_CONTROL) {
        if ((vdc->display_control & VDC_POSITION_FOLLOW) != 0u &&
            (value & VDC_POSITION_FOLLOW) == 0u) {
            freeze_beam(vdc);
        } else if ((value & VDC_POSITION_FOLLOW) != 0u) {
            vdc->position_frozen = 0u;
        }
        vdc->display_control = value;
        return 1;
    }
    if (address == VDC_OVERLAP) {
        vdc->overlap_enable = value & 0x3Fu;
        return 1;
    }
    if (address == VDC_COLOR) {
        vdc->color_latch = value;
        return 1;
    }
    if (address >= 0xC0u && address <= 0xC8u) {
        vdc->grid_horizontal[address - 0xC0u] = value;
        return 1;
    }
    if (address >= 0xD0u && address <= 0xD8u) {
        vdc->grid_horizontal_ninth[address - 0xD0u] = value & 0x01u;
        return 1;
    }
    if (address >= 0xE0u && address <= 0xE9u) {
        vdc->grid_vertical[address - 0xE0u] = value;
        return 1;
    }
    if (address == VDC_SOUND_A7) {
        replace_tone_byte(vdc, 16u, value);
        return 1;
    }
    if (address == VDC_SOUND_A8) {
        replace_tone_byte(vdc, 8u, value);
        return 1;
    }
    if (address == VDC_SOUND_A9) {
        replace_tone_byte(vdc, 0u, value);
        return 1;
    }
    if (address == VDC_SOUND_CONTROL) {
        vdc->sound_control = value;
        return 1;
    }
    /* The remaining 00-FF offsets are classified so no write byte is
       unhandled: 40-7F are quad registers, the read-only or unused registers
       are ignored, and F0-FF is unmapped. */
    if (address >= 0x40u && address <= 0x7Fu) {
#ifdef ODDYTWO_TESTING
        if (value != 0xF8u) ++vdc->quad_nonoff_writes;
#endif
        /* MAME gates object writes while the display is enabled. */
        if ((vdc->display_control & VDC_DISPLAY_ENABLE) == 0u) {
            size_t offset = (size_t)(address - 0x40u);
            vdc->quad[offset / ODDYTWO_VDC_QUAD_BYTES]
                      [offset % ODDYTWO_VDC_QUAD_BYTES] = value;
        }
        return 1;
    }
    if (address == 0xA1u || address == 0xA4u || address == 0xA5u ||
        address == 0xA6u ||
        (address >= 0xABu && address <= 0xAFu) ||
        (address >= 0xC9u && address <= 0xCFu) ||
        (address >= 0xD9u && address <= 0xDFu) ||
        (address >= 0xEAu && address <= 0xEFu)) {
        return 1;
    }
    if (address >= 0xF0u) return 1;
    return 0;
}

void oddytwo_vdc_write_register(oddytwo_vdc *vdc, uint8_t address, uint8_t value)
{
    if (vdc == NULL) return;
    int matched = vdc_write_matched(vdc, address, value);
#ifdef ODDYTWO_TESTING
    if (!matched && vdc->unhandled_write_seen == 0u) {
        vdc->unhandled_write_seen = 1u;
        vdc->unhandled_write_address = address;
    }
#else
    (void)matched;
#endif
}

#ifdef ODDYTWO_TESTING
void oddytwo_vdc_test_note_unhandled_read(oddytwo_vdc *vdc, uint8_t address)
{
    if (vdc == NULL || vdc->unhandled_read_seen != 0u) return;
    vdc->unhandled_read_seen = 1u;
    vdc->unhandled_read_address = address;
}
#endif

static uint8_t sprite_delay(const oddytwo_vdc *vdc, size_t sprite, uint16_t line)
{
    uint8_t attr = vdc->sprite_attribute[sprite];
    int duration = (attr & 0x04u) != 0u;
    int smoothing = (attr & 0x02u) != 0u;
    int x9 = (attr & 0x01u) != 0u;
    int odd = (line & 0x01u) != 0u;
    if (smoothing != 0) {
        if (x9 == 0) return (uint8_t)(odd ? 0u : (duration ? 2u : 1u));
        return (uint8_t)(odd ? (duration ? 2u : 1u) : 0u);
    }
    return (uint8_t)(x9 ? (duration ? 2u : 1u) : 0u);
}

static uint8_t sprite_classes_at(const oddytwo_vdc *vdc, uint16_t line,
                                uint16_t dot)
{
    uint8_t classes = 0u;
    if ((vdc->display_control & VDC_DISPLAY_ENABLE) == 0u) return classes;

    for (size_t sprite = 0u; sprite < ODDYTWO_VDC_SPRITES; ++sprite) {
        uint8_t scale = (vdc->sprite_attribute[sprite] & 0x04u) != 0u ? 4u : 2u;
        uint16_t y = vdc->sprite_y[sprite];
        uint16_t x = (uint16_t)(2u * ((uint16_t)vdc->sprite_x[sprite] + 5u) +
                                sprite_delay(vdc, sprite, line));
        if (line < y || line >= (uint16_t)(y + (uint16_t)(8u * scale)) ||
            dot < x || dot >= (uint16_t)(x + (uint16_t)(8u * scale))) continue;
        uint16_t row = (uint16_t)((line - y) / scale);
        uint16_t column = (uint16_t)((dot - x) / scale);
        size_t shape_index = sprite * 8u + (size_t)row;
        uint8_t shape = vdc->sprite_shape[shape_index];
        uint8_t pixel_mask = vdc->sprite_lsb_first != 0u
            ? (uint8_t)(1u << column)
            : (uint8_t)(0x80u >> column);
        if ((shape & pixel_mask) != 0u) {
            classes |= (uint8_t)(1u << sprite);
        }
    }
    return classes;
}

static uint8_t grid_classes_at(const oddytwo_vdc *vdc, uint16_t line,
                               uint16_t dot)
{
    uint8_t classes = 0u;
    /* A0 bit 3 controls the background grid independently of foreground bit 5. */
    if ((vdc->display_control & VDC_GRID_ENABLE) == 0u) return classes;

    if (line >= 24u) {
        uint16_t row_offset = (uint16_t)(line - 24u);
        uint16_t row = (uint16_t)(row_offset / 24u);
        uint16_t row_line = (uint16_t)(row_offset % 24u);
        if (row < 9u && row_line < 3u && dot >= 26u) {
            /* Adjacent 36-dot bars overlap by four dots at the 32-dot pitch. */
            for (size_t column = 0u; column < 9u; ++column) {
                uint16_t x_start = (uint16_t)(26u + column * 32u);
                int enabled = row < 8u
                    ? (vdc->grid_horizontal[column] & (uint8_t)(1u << row)) != 0u
                    : vdc->grid_horizontal_ninth[column] != 0u;
                if (enabled && dot >= x_start && dot < x_start + 36u) {
                    classes |= 0x20u;
                    break;
                }
            }
        }
    }

    if (dot >= 26u) {
        uint16_t column = (uint16_t)((dot - 26u) / 32u);
        if (column < 10u) {
            uint16_t width = (vdc->display_control & VDC_WIDE_GRID) != 0u ? 32u : 4u;
            uint16_t x_start = (uint16_t)(26u + column * 32u);
            if (dot < (uint16_t)(x_start + width) && line >= 24u) {
                uint16_t segment = (uint16_t)((line - 24u) / 24u);
                if (segment < 8u &&
                    (vdc->grid_vertical[column] & (uint8_t)(1u << segment)) != 0u) {
                    classes |= 0x10u;
                }
            }
        }
    }

    if ((vdc->display_control & VDC_DOT_ENABLE) != 0u && line >= 24u) {
        uint16_t row = (uint16_t)((line - 24u) / 24u);
        uint16_t row_line = (uint16_t)((line - 24u) % 24u);
        if (row < 9u && row_line < 3u && dot >= 26u) {
            uint16_t column = (uint16_t)((dot - 26u) / 32u);
            uint16_t x_start = (uint16_t)(26u + column * 32u);
            if (column < 10u && dot < (uint16_t)(x_start + 4u)) classes |= 0x20u;
        }
    }
    return classes;
}

static uint8_t regular_character_color_at(const oddytwo_vdc *vdc,
                                          uint16_t line,
                                          uint16_t dot)
{
    if (vdc->character_table == NULL ||
        (vdc->display_control & VDC_DISPLAY_ENABLE) == 0u) return 0u;

    for (size_t character = 0u;
         character < ODDYTWO_VDC_REGULAR_CHARACTERS; ++character) {
        const uint8_t *registers = vdc->regular_character[character];
        uint16_t y = registers[0];
        uint16_t x_start = (uint16_t)(2u * ((uint16_t)registers[1] + 5u));
        uint8_t pointer_byte = registers[2];
        uint8_t color = registers[3];
        uint16_t row_count = (uint16_t)(
            7u - (((y >> 1u) + pointer_byte) & 0x07u));
        if (row_count == 0u) row_count = 8u;
        if (y < 0x0Eu || line < y ||
            line >= (uint16_t)(y + row_count * 2u) ||
            dot < x_start || dot >= (uint16_t)(x_start + 16u)) continue;

        uint16_t relative_row = (uint16_t)((line - y) / 2u);
        uint16_t table_base = (uint16_t)pointer_byte |
                              (uint16_t)((uint16_t)(color & 0x01u) << 8u);
        uint16_t table_offset = (uint16_t)(
            (table_base + (y >> 1u) + relative_row) & 0x01FFu);
        uint16_t column = (uint16_t)((dot - x_start) / 2u);
        uint8_t row_bits = vdc->character_table[table_offset];
        if ((row_bits & (uint8_t)(0x80u >> column)) != 0u) {
            return (uint8_t)(8u + ((color >> 1u) & 0x07u));
        }
    }
    return 0u;
}

/* MAME draw_major quad geometry: the first sub-object starts at 2*(X+5),
   the four sub-objects sit on a 16-pixel pitch, the 4th sub-object's PTR
   fixes the character height, and each glyph row is MSB-first. Quad
   collision stays unimplemented: the named cart enables only classes 0Fh. */
static uint8_t quad_color_at(const oddytwo_vdc *vdc, uint16_t line, uint16_t dot)
{
    if (vdc->character_table == NULL ||
        (vdc->display_control & VDC_DISPLAY_ENABLE) == 0u) return 0u;

    for (size_t quad = 0u; quad < ODDYTWO_VDC_QUADS; ++quad) {
        const uint8_t *registers = vdc->quad[quad];
        uint16_t y = registers[0];
        if (y < 0x0Eu) continue;
        uint16_t height = (uint16_t)(
            7u - (((y >> 1u) + registers[14]) & 0x07u));
        if (height == 0u) height = 8u;
        if (line < y || line >= (uint16_t)(y + height * 2u)) continue;

        uint16_t x = (uint16_t)(2u * ((uint16_t)registers[1] + 5u));
        for (size_t object = 0u; object < 4u;
             ++object, x = (uint16_t)(x + 16u)) {
            if (dot < x || dot >= (uint16_t)(x + 16u)) continue;
            uint8_t pointer_byte = registers[object * 4u + 2u];
            uint8_t color = registers[object * 4u + 3u];
            uint16_t table_offset = (uint16_t)(
                (((uint16_t)pointer_byte |
                  (uint16_t)((uint16_t)(color & 0x01u) << 8u)) +
                 (y >> 1u) + ((line - y) >> 1u)) & 0x01FFu);
            uint16_t column = (uint16_t)((dot - x) / 2u);
            uint8_t row_bits = vdc->character_table[table_offset];
            if ((row_bits & (uint8_t)(0x80u >> column)) != 0u) {
                return (uint8_t)(8u + ((color >> 1u) & 0x07u));
            }
        }
    }
    return 0u;
}

static void collect_collisions(oddytwo_vdc *vdc, uint8_t classes)
{
    uint8_t sources = (uint8_t)(classes & vdc->overlap_enable);
    if (sources == 0u) return;

    /* A sole source cannot report itself. With two or more sources, each
       source is a destination for at least one other selected source. */
    uint8_t destinations = (sources & (sources - 1u)) == 0u
        ? (uint8_t)(classes & (uint8_t)~sources)
        : classes;
    vdc->overlap_status |= destinations;
}

static uint8_t vdc_pixel(const oddytwo_vdc *vdc, uint8_t sprites, uint8_t grid,
                         uint8_t regular_character)
{
    uint8_t pixel = color_bgr_to_rgb((uint8_t)((vdc->color_latch >> 3u) & 0x07u), 0);
    if (grid != 0u) {
        pixel = color_bgr_to_rgb((uint8_t)(vdc->color_latch & 0x07u),
                                 (vdc->color_latch & 0x40u) != 0u);
    }
    if (regular_character != 0u) pixel = regular_character;
    for (size_t sprite = 0u; sprite < ODDYTWO_VDC_SPRITES; ++sprite) {
        if ((sprites & (uint8_t)(1u << sprite)) != 0u) {
            pixel = (uint8_t)(((vdc->sprite_attribute[sprite] >> 3u) & 0x07u) | 0x08u);
            break;
        }
    }
    return pixel;
}

static int frame_due_next_tick(const oddytwo_vdc *vdc)
{
    uint32_t dots_remaining =
        ((uint32_t)ODDYTWO_VDC_LINES_PER_FRAME - (uint32_t)vdc->raster_line) *
            (uint32_t)ODDYTWO_VDC_DOTS_PER_LINE -
        (uint32_t)vdc->raster_dot;
    return dots_remaining <= (uint32_t)ODDYTWO_VDC_DOTS_PER_TICK;
}

int oddytwo_vdc_would_block_next_tick(const oddytwo_vdc *vdc)
{
    if (vdc == NULL) return 1;
    int frame_due = frame_due_next_tick(vdc);
    int sample_due = vdc->sample_phase == ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS - 1u;
    return (frame_due != 0 && vdc->completed_valid != 0u) ||
           (sample_due != 0 && vdc->audio_count == ODDYTWO_AUDIO_QUEUE_CAPACITY);
}

static void publish_frame(oddytwo_vdc *vdc, uint64_t guest_tick)
{
    memcpy(vdc->completed, vdc->working, sizeof(vdc->completed));
    ++vdc->frame_sequence;
    vdc->completed_info.sequence = vdc->frame_sequence;
    vdc->completed_info.completion_guest_tick = guest_tick;
    vdc->completed_valid = 1u;
}

static void shift_tone_if_due(oddytwo_vdc *vdc)
{
    uint8_t opportunity_phase = vdc->low_rate_phase;
    vdc->low_rate_phase = (uint8_t)((opportunity_phase + 1u) & 0x03u);
    if ((vdc->sound_control & VDC_SOUND_HIGH_RATE) == 0u &&
        opportunity_phase != 3u) return;
    vdc->shifted_bit = (uint8_t)(vdc->tone_shift & 1u);
    uint32_t feedback = vdc->shifted_bit;
    uint32_t next = vdc->tone_shift >> 1u;
    if ((vdc->sound_control & VDC_SOUND_NOISE) != 0u) {
        /* Noise taps the old bit 5 and writes the result to bit 15 too. */
        feedback ^= (next >> 4u) & 1u;
        next = (next & ~(uint32_t)0x8000u) | (feedback << 15u);
    }
    vdc->tone_shift = (next | (feedback << 23u)) & 0x00FFFFFFu;
    ++vdc->sound_service_count;
    if (vdc->sound_service_count == 24u) {
        vdc->sound_service_count = 0u;
        if ((vdc->display_control & 0x04u) != 0u) {
            vdc->sound_service_pending = 1u;
        }
    }
}

static void publish_audio(oddytwo_vdc *vdc, uint64_t guest_tick)
{
    shift_tone_if_due(vdc);
    int16_t value = 0;
    if ((vdc->sound_control & VDC_SOUND_ENABLE) != 0u && vdc->shifted_bit != 0u) {
        uint16_t volume = (uint16_t)(vdc->sound_control & 0x0Fu);
        value = (int16_t)(((uint32_t)volume * 32767u) / 15u);
    }

    size_t tail = (vdc->audio_head + vdc->audio_count) % ODDYTWO_AUDIO_QUEUE_CAPACITY;
    oddytwo_audio_sample *sample = &vdc->audio[tail];
    ++vdc->audio_sequence;
    sample->sequence = vdc->audio_sequence;
    sample->guest_tick = guest_tick;
    sample->value = value;
    ++vdc->audio_count;
}

void oddytwo_vdc_advance_tick(oddytwo_vdc *vdc, uint64_t guest_tick)
{
    if (vdc == NULL) return;
    for (uint8_t step = 0u; step < ODDYTWO_VDC_DOTS_PER_TICK; ++step) {
        uint16_t line = vdc->raster_line;
        uint16_t dot = vdc->raster_dot;
        if (line < ODDYTWO_VIDEO_HEIGHT && dot < ODDYTWO_VIDEO_WIDTH) {
            size_t pixel_index = (size_t)line * ODDYTWO_VIDEO_STRIDE_BYTES + dot;
            uint8_t sprites = sprite_classes_at(vdc, line, dot);
            uint8_t grid = grid_classes_at(vdc, line, dot);
            uint8_t character_color = regular_character_color_at(vdc, line, dot);
            uint8_t quad_color = quad_color_at(vdc, line, dot);
            /* The frame-IRQ route with glyph media opts in to character hits. */
            uint8_t characters =
                vdc->frame_irq_enabled != 0u && character_color != 0u
                    ? 0x80u : 0u;
            collect_collisions(vdc, (uint8_t)(sprites | grid | characters));
            vdc->working[pixel_index] = vdc_pixel(
                vdc, sprites, grid,
                character_color != 0u ? character_color : quad_color);
        }

        ++vdc->raster_dot;
        if (vdc->raster_dot == ODDYTWO_VDC_DOTS_PER_LINE) {
            vdc->raster_dot = 0u;
            ++vdc->raster_line;
            if (vdc->raster_line == ODDYTWO_VDC_LINES_PER_FRAME) {
                vdc->raster_line = 0u;
                publish_frame(vdc, guest_tick);
            }
        }
        if (vdc->frame_irq_enabled != 0u && vdc->raster_line == 242u &&
            vdc->raster_dot == 365u) {
            vdc->frame_irq_pending = 1u;
        }
    }

    ++vdc->sample_phase;
    if (vdc->sample_phase == ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS) {
        vdc->sample_phase = 0u;
        publish_audio(vdc, guest_tick);
    }
}

oddytwo_status oddytwo_vdc_copy_video(oddytwo_vdc *vdc, uint8_t *pixels,
                                      size_t *capacity,
                                      oddytwo_video_frame_info *frame_info)
{
    size_t supplied = *capacity;
    *capacity = ODDYTWO_VIDEO_FRAME_BYTES;
    if (vdc->completed_valid == 0u) return ODDYTWO_STATUS_NO_DATA;
    if (pixels == NULL) {
        *frame_info = vdc->completed_info;
        return ODDYTWO_STATUS_OK;
    }
    if (supplied < ODDYTWO_VIDEO_FRAME_BYTES) return ODDYTWO_STATUS_BUFFER_TOO_SMALL;
    memcpy(pixels, vdc->completed, sizeof(vdc->completed));
    *frame_info = vdc->completed_info;
    vdc->completed_valid = 0u;
    return ODDYTWO_STATUS_OK;
}

oddytwo_status oddytwo_vdc_read_audio(oddytwo_vdc *vdc,
                                      oddytwo_audio_sample *samples,
                                      size_t capacity, size_t *out_count)
{
    if (samples == NULL && capacity == 0u) {
        *out_count = vdc->audio_count;
        return vdc->audio_count == 0u ? ODDYTWO_STATUS_NO_DATA : ODDYTWO_STATUS_OK;
    }
    if (capacity == 0u) {
        *out_count = 0u;
        return ODDYTWO_STATUS_OK;
    }
    if (vdc->audio_count == 0u) {
        *out_count = 0u;
        return ODDYTWO_STATUS_NO_DATA;
    }

    size_t copied = capacity < vdc->audio_count ? capacity : vdc->audio_count;
    for (size_t index = 0u; index < copied; ++index) {
        size_t source = (vdc->audio_head + index) % ODDYTWO_AUDIO_QUEUE_CAPACITY;
        samples[index] = vdc->audio[source];
    }
    vdc->audio_head = (vdc->audio_head + copied) % ODDYTWO_AUDIO_QUEUE_CAPACITY;
    vdc->audio_count -= copied;
    *out_count = copied;
    return ODDYTWO_STATUS_OK;
}
