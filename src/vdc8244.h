#ifndef ODDYTWO_VDC8244_H
#define ODDYTWO_VDC8244_H

#include "oddytwo/machine.h"

#include <stddef.h>
#include <stdint.h>

enum {
    ODDYTWO_VDC_DOTS_PER_TICK = 20,
    ODDYTWO_VDC_DOTS_PER_LINE = 455,
    ODDYTWO_VDC_LINES_PER_FRAME = 263,
    ODDYTWO_VDC_SHAPE_BYTES = 32,
    ODDYTWO_VDC_SPRITES = 4,
    ODDYTWO_VDC_REGULAR_CHARACTERS = 12,
    ODDYTWO_VDC_REGULAR_CHARACTER_REGISTERS = 4,
    ODDYTWO_VDC_QUADS = 4,
    ODDYTWO_VDC_QUAD_BYTES = 16
};

#ifdef ODDYTWO_TESTING
/* Testing-only observer for the census harness. Never compiled into the
   installed library; the ordinary struct layout is unchanged. */
typedef struct oddytwo_vdc_observation {
    uint8_t unhandled_read_seen;
    uint8_t unhandled_read_address;
    uint8_t unhandled_write_seen;
    uint8_t unhandled_write_address;
    uint64_t quad_nonoff_writes;
    uint64_t object_writes_display_enabled;
    uint64_t grid_writes_grid_enabled;
    uint8_t sprite0_x_min;
    uint8_t sprite0_x_max;
    uint8_t sprite_seen;
    uint8_t beam_x_min;
    uint8_t beam_x_max;
    uint8_t beam_x_seen;
    uint8_t beam_y_min;
    uint8_t beam_y_max;
    uint8_t beam_y_seen;
} oddytwo_vdc_observation;
#endif

typedef struct oddytwo_vdc {
    const uint8_t *character_table;
    uint8_t regular_character[ODDYTWO_VDC_REGULAR_CHARACTERS]
                             [ODDYTWO_VDC_REGULAR_CHARACTER_REGISTERS];
    /* Four 16-byte quad blocks for addresses 40h-7Fh. */
    uint8_t quad[ODDYTWO_VDC_QUADS][ODDYTWO_VDC_QUAD_BYTES];
    uint8_t sprite_y[ODDYTWO_VDC_SPRITES];
    uint8_t sprite_x[ODDYTWO_VDC_SPRITES];
    uint8_t sprite_attribute[ODDYTWO_VDC_SPRITES];
    uint8_t sprite_shape[ODDYTWO_VDC_SHAPE_BYTES];
    uint8_t grid_horizontal[9];
    uint8_t grid_horizontal_ninth[9];
    uint8_t grid_vertical[10];
    uint8_t display_control;
    uint8_t color_latch;
    uint8_t overlap_enable;
    uint8_t overlap_status;
    uint8_t position_frozen;
    uint8_t sound_service_pending;
    uint8_t frame_irq_enabled;
    uint8_t frame_irq_pending;
    uint8_t sprite_lsb_first;
    uint8_t latched_beam_x;
    uint8_t latched_beam_y;
    uint8_t sound_control;
    uint32_t tone_shift;
    uint8_t shifted_bit;
    uint8_t sound_service_count;
    uint8_t sample_phase;
    uint8_t low_rate_phase;
    uint16_t raster_line;
    uint16_t raster_dot;
    uint8_t working[ODDYTWO_VIDEO_FRAME_BYTES];
    uint8_t completed[ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_video_frame_info completed_info;
    uint8_t completed_valid;
    uint64_t frame_sequence;
    oddytwo_audio_sample audio[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    size_t audio_head;
    size_t audio_count;
    uint64_t audio_sequence;
#ifdef ODDYTWO_TESTING
    uint8_t unhandled_read_seen;
    uint8_t unhandled_read_address;
    uint8_t unhandled_write_seen;
    uint8_t unhandled_write_address;
    uint64_t quad_nonoff_writes;
    uint64_t object_writes_display_enabled;
    uint64_t grid_writes_grid_enabled;
    uint8_t sprite0_x_min;
    uint8_t sprite0_x_max;
    uint8_t sprite_seen;
    uint8_t beam_x_min;
    uint8_t beam_x_max;
    uint8_t beam_x_seen;
    uint8_t beam_y_min;
    uint8_t beam_y_max;
    uint8_t beam_y_seen;
#endif
} oddytwo_vdc;

void oddytwo_vdc_init(oddytwo_vdc *vdc, const uint8_t *character_table,
                      uint32_t profile_id);
uint8_t oddytwo_vdc_read_register(oddytwo_vdc *vdc, uint8_t address);
void oddytwo_vdc_write_register(oddytwo_vdc *vdc, uint8_t address, uint8_t value);
int oddytwo_vdc_would_block_next_tick(const oddytwo_vdc *vdc);
void oddytwo_vdc_advance_tick(oddytwo_vdc *vdc, uint64_t guest_tick);
oddytwo_status oddytwo_vdc_copy_video(oddytwo_vdc *vdc, uint8_t *pixels,
                                      size_t *capacity,
                                      oddytwo_video_frame_info *frame_info);
oddytwo_status oddytwo_vdc_read_audio(oddytwo_vdc *vdc,
                                      oddytwo_audio_sample *samples,
                                      size_t capacity, size_t *out_count);

#ifdef ODDYTWO_TESTING
void oddytwo_vdc_test_note_unhandled_read(oddytwo_vdc *vdc, uint8_t address);
#endif

#endif
