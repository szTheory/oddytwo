#ifndef ODDYTWO_MACHINE_H
#define ODDYTWO_MACHINE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ODDYTWO_SHIM_BYTES 1024u
#define ODDYTWO_CARTRIDGE_BYTES 2048u
#define ODDYTWO_CHARACTER_BYTES 512u
#define ODDYTWO_RAM_BYTES 64u
#define ODDYTWO_ID_LABEL_CAPACITY 64u
#define ODDYTWO_ID_LABEL_MAX_BYTES (ODDYTWO_ID_LABEL_CAPACITY - 1u)
#define ODDYTWO_INPUT_QUEUE_CAPACITY 256u
#define ODDYTWO_VIDEO_WIDTH 360u
#define ODDYTWO_VIDEO_HEIGHT 243u
#define ODDYTWO_VIDEO_STRIDE_BYTES 360u
#define ODDYTWO_VIDEO_FRAME_BYTES (ODDYTWO_VIDEO_WIDTH * ODDYTWO_VIDEO_HEIGHT)
#define ODDYTWO_PENDING_FRAME_CAPACITY 1u
#define ODDYTWO_AUDIO_QUEUE_CAPACITY 256u
#define ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS 91u
#define ODDYTWO_SAVE_MAX_BYTES 196608u
#define ODDYTWO_RESTORE_TEMP_MAX_BYTES 262144u

typedef struct oddytwo_machine oddytwo_machine;

typedef enum oddytwo_status {
    ODDYTWO_STATUS_OK = 0,
    ODDYTWO_STATUS_INVALID_ARGUMENT,
    ODDYTWO_STATUS_INVALID_MEDIA,
    ODDYTWO_STATUS_NO_MEMORY,
    ODDYTWO_STATUS_BUFFER_TOO_SMALL,
    ODDYTWO_STATUS_UNSUPPORTED,
    ODDYTWO_STATUS_NO_DATA,
    ODDYTWO_STATUS_INPUT_QUEUE_FULL,
    ODDYTWO_STATUS_DIGEST_MISMATCH,
    ODDYTWO_STATUS_INVALID_SAVE
} oddytwo_status;

typedef enum oddytwo_profile_id {
    ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244 = 1,
    ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ = 2,
    ODDYTWO_PROFILE_STOCK_NTSC_8244 = 3
} oddytwo_profile_id;

typedef enum oddytwo_board_id {
    ODDYTWO_BOARD_UNBANKED_2K = 1
} oddytwo_board_id;

typedef enum oddytwo_asset_route_id {
    ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM = 1,
    ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE = 2,
    ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE = 3,
    ODDYTWO_ROUTE_ORIGINAL_HELLO_FIRMWARE = 4,
    ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE = 5,
    ODDYTWO_ROUTE_ORIGINAL_JOYSTICK_FIRMWARE = 6,
    ODDYTWO_ROUTE_ORIGINAL_COLLISION_FIRMWARE = 7,
    ODDYTWO_ROUTE_STOCK_NTSC_BIOS = 8,
    ODDYTWO_ROUTE_STOCK_CARTRIDGE = 9,
    ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE = 10
} oddytwo_asset_route_id;

typedef struct oddytwo_span {
    const uint8_t *data;
    size_t size;
} oddytwo_span;

typedef struct oddytwo_machine_config {
    uint32_t profile_id;
    uint32_t board_id;
    uint32_t shim_route_id;
    uint32_t cartridge_route_id;
    oddytwo_span shim;
    oddytwo_span cartridge;
    const uint8_t *shim_label;
    size_t shim_label_size;
    const uint8_t *cartridge_label;
    size_t cartridge_label_size;
} oddytwo_machine_config;

typedef struct oddytwo_identity {
    uint32_t profile_id;
    uint32_t board_id;
    uint32_t shim_route_id;
    uint32_t cartridge_route_id;
    size_t shim_label_size;
    uint8_t shim_label[ODDYTWO_ID_LABEL_CAPACITY];
    size_t cartridge_label_size;
    uint8_t cartridge_label[ODDYTWO_ID_LABEL_CAPACITY];
} oddytwo_identity;

/*
 * Character media is accepted only by the explicit character-aware entry
 * points. The route currently requires one exact 512-byte readable table.
 * Labels are opaque bytes, use the same maximum as route labels, and may be
 * empty. Positive label lengths require readable storage.
 */
typedef struct oddytwo_character_descriptor {
    uint32_t route_id;
    oddytwo_span table;
    const uint8_t *label;
    size_t label_size;
} oddytwo_character_descriptor;

/* Route ID zero and a zeroed label denote an absent character table. */
typedef struct oddytwo_character_identity {
    uint32_t route_id;
    size_t label_size;
    uint8_t label[ODDYTWO_ID_LABEL_CAPACITY];
} oddytwo_character_identity;

/* Expected SHA-256 digest for one owner-supplied stock media span. */
typedef struct oddytwo_sha256_digest {
    uint8_t bytes[32];
} oddytwo_sha256_digest;

/*
 * Stock owner media bundles the existing config and character descriptor with
 * one expected SHA-256 digest per span. Only the stock-aware entry points
 * accept this tuple. Route IDs remain descriptive labels; the digests are the
 * content authentication. Every span is validated and hashed before any copy.
 */
typedef struct oddytwo_stock_media {
    oddytwo_machine_config config;
    oddytwo_character_descriptor characters;
    oddytwo_sha256_digest bios_digest;
    oddytwo_sha256_digest cartridge_digest;
    oddytwo_sha256_digest character_digest;
} oddytwo_stock_media;

/* Stable electrical port IDs; these values do not assign game players. */
typedef enum oddytwo_joystick_port_id {
    ODDYTWO_JOYSTICK_PORT_0 = 0,
    ODDYTWO_JOYSTICK_PORT_1 = 1
} oddytwo_joystick_port_id;

enum {
    /* Input-state bit positions: Up, Right, Down, Left, Fire. */
    ODDYTWO_JOYSTICK_UP = 1u << 0,
    ODDYTWO_JOYSTICK_RIGHT = 1u << 1,
    ODDYTWO_JOYSTICK_DOWN = 1u << 2,
    ODDYTWO_JOYSTICK_LEFT = 1u << 3,
    ODDYTWO_JOYSTICK_FIRE = 1u << 4
};

typedef struct oddytwo_input_state {
    /* Bit c selects the mapped switch at keyboard row r, column c. */
    uint8_t keyboard_rows[8];
    /* Each byte uses ODDYTWO_JOYSTICK_* bits; set means pressed. */
    uint8_t joystick_ports[2];
} oddytwo_input_state;

typedef struct oddytwo_input_event {
    uint64_t guest_tick;
    oddytwo_input_state state;
} oddytwo_input_event;

typedef enum oddytwo_stop_reason {
    ODDYTWO_STOP_TARGET_REACHED = 0,
    ODDYTWO_STOP_WORK_LIMIT,
    ODDYTWO_STOP_UNSUPPORTED_OPCODE,
    ODDYTWO_STOP_OUTPUT_PRESSURE
} oddytwo_stop_reason;

typedef enum oddytwo_video_format {
    ODDYTWO_VIDEO_FORMAT_INDEXED8 = 1
} oddytwo_video_format;

typedef enum oddytwo_palette_format {
    ODDYTWO_PALETTE_FORMAT_RGB_BRIGHT4 = 1
} oddytwo_palette_format;

typedef enum oddytwo_audio_format {
    ODDYTWO_AUDIO_FORMAT_SIGNED16_MONO_ZOH = 1
} oddytwo_audio_format;

typedef struct oddytwo_av_info {
    uint32_t width;
    uint32_t height;
    uint32_t stride_bytes;
    uint32_t crop_x;
    uint32_t crop_y;
    uint32_t video_format;
    uint32_t palette_format;
    uint32_t audio_format;
    uint32_t audio_channels;
    uint32_t audio_sample_period_ticks;
    uint32_t pending_frame_capacity;
    uint32_t audio_queue_capacity;
    size_t video_frame_bytes;
    uint64_t tick_rate_numerator;
    uint64_t tick_rate_denominator;
} oddytwo_av_info;

typedef struct oddytwo_video_frame_info {
    uint64_t sequence;
    uint64_t completion_guest_tick;
} oddytwo_video_frame_info;

typedef struct oddytwo_audio_sample {
    uint64_t sequence;
    uint64_t guest_tick;
    int16_t value;
} oddytwo_audio_sample;

typedef struct oddytwo_run_result {
    oddytwo_status status;
    oddytwo_stop_reason stop_reason;
    uint64_t guest_ticks;
    uint64_t work_units;
    uint64_t instructions;
    uint32_t applied_input_events;
    uint16_t trap_pc;
    uint8_t trap_opcode;
} oddytwo_run_result;

/*
 * Caller-provided asset spans must be readable for their declared sizes.
 * Labels are opaque bytes, not C strings; lengths are explicit and may be zero.
 * Positive label lengths require a readable pointer and may not exceed
 * ODDYTWO_ID_LABEL_MAX_BYTES. The machine copies assets and labels before
 * create returns. A rejected unsupported profile, board, or route returns
 * ODDYTWO_STATUS_UNSUPPORTED; malformed spans or labels return INVALID_MEDIA.
 */
oddytwo_status oddytwo_machine_create(
    const oddytwo_machine_config *config,
    oddytwo_machine **out_machine);
/* Character-aware creation copies config and the complete character descriptor. */
oddytwo_status oddytwo_machine_create_with_characters(
    const oddytwo_machine_config *config,
    const oddytwo_character_descriptor *characters,
    oddytwo_machine **out_machine);
void oddytwo_machine_destroy(oddytwo_machine *machine);

/*
 * Warm reset restarts the CPU at address zero, clears instruction debt and any
 * latched trap, and preserves guest tick, RAM, accumulator, timer byte, held
 * input, pending input, VDC registers/raster, audio phase and queued A/V output.
 * CPU port latches return to released. A newly created machine starts at tick
 * zero with released input, zeroed RAM/registers, and empty output stores.
 */
oddytwo_status oddytwo_machine_reset(oddytwo_machine *machine);

/*
 * Route replacement validates and copies the complete new route before commit.
 * Failure preserves the old route and state; success starts a fresh machine at
 * tick zero with zeroed RAM/registers, released input, an empty input queue,
 * reset raster/audio phase, invalid frame output, and empty audio output.
 */
oddytwo_status oddytwo_machine_replace_routes(
    oddytwo_machine *machine,
    const oddytwo_machine_config *config);
/* Character-aware replacement validates and copies all media before commit. */
oddytwo_status oddytwo_machine_replace_routes_with_characters(
    oddytwo_machine *machine,
    const oddytwo_machine_config *config,
    const oddytwo_character_descriptor *characters);

/*
 * Stock creation admits the stock NTSC BIOS, 8244 charset and cartridge tuple
 * only when every span has its exact size and its SHA-256 matches the
 * descriptor. A wrong size or malformed label returns INVALID_MEDIA, a wrong
 * digest returns DIGEST_MISMATCH, and a mixed, unknown or unsupported-board
 * tuple returns UNSUPPORTED. A null output handle or null media returns
 * INVALID_ARGUMENT. Every refusal returns a named status, publishes no
 * machine, and leaves all machine state untouched. Success copies the media
 * before returning and starts a fresh zero-time epoch.
 */
oddytwo_status oddytwo_machine_create_stock(
    const oddytwo_stock_media *media,
    oddytwo_machine **out_machine);

/*
 * Stock replacement validates and copies the complete replacement before
 * commit. Refusals use the same named statuses as stock creation and preserve
 * the old route and all machine state; success starts a fresh zero-time epoch.
 */
oddytwo_status oddytwo_machine_replace_routes_stock(
    oddytwo_machine *machine,
    const oddytwo_stock_media *media);

/*
 * Enqueue complete electrical-state snapshots by guest tick. Each snapshot is
 * copied before return and replaces the held keyboard and joystick state when
 * due. Calls on one machine are host-serialized. Row masks are FF/F3/FF/FF/
 * FF/FF/00/00 and joystick masks are 1F; set bits mean pressed. Timestamps
 * must be nondecreasing, no earlier than machine time or the queued tail. Up
 * to 256 events may be pending; longer timelines drain and append. A null
 * events pointer is valid only with count zero and a valid machine. A count
 * over capacity or malformed batch is INVALID_ARGUMENT; insufficient free
 * slots returns INPUT_QUEUE_FULL. Either refusal preserves all machine state.
 * This API does not expose input-state readback.
 */
oddytwo_status oddytwo_machine_enqueue_input(
    oddytwo_machine *machine,
    const oddytwo_input_event *events,
    size_t count);

/*
 * Null handles, results, and past targets are refused without changing the
 * machine or a supplied result. A valid handle/result pair initializes the
 * result for that call. Due snapshots are applied FIFO at the current boundary
 * before trap, target-now, and zero-work handling, then after every charged
 * tick before another instruction dispatch or return. Applied input events
 * are counted separately from CPU work units.
 *
 * One guest tick is one CPU machine cycle at the synthetic profile's nominal
 * rate of 715909/2 ticks per second (ten 8244 input clocks per tick). The target
 * is absolute and never overrun. Each charged tick consumes one work unit;
 * instruction-cycle debt is retained across calls. A target equal to current
 * time performs no dispatch. Unsupported opcodes latch a non-retiring stop.
 * ODDYTWO_STOP_OUTPUT_PRESSURE is a successful progress stop: before the next
 * charged tick the machine refuses dispatch/effects if a completed-frame slot
 * or due audio-sample slot is full.
 */
oddytwo_status oddytwo_machine_run_until(
    oddytwo_machine *machine,
    uint64_t target_guest_tick,
    uint64_t work_limit,
    oddytwo_run_result *out_result);

/*
 * A/V is a bounded synthetic source model: indexed pixels use RGB bits 0..2
 * and brightness bit 3; mono samples are signed16 zero-order-hold values at
 * the declared guest-tick cadence. Calls are host-serialized per machine.
 * get_av_info requires a machine and writable output object; invalid arguments
 * preserve it. Geometry is 360x243, stride 360, one byte per pixel, with a
 * nominal 715909/2 tick rate and one audio sample every 91 guest ticks.
 *
 * copy_video requires writable capacity and metadata objects even for queries.
 * Empty output returns NO_DATA, sets required frame bytes and preserves pixels
 * and metadata. A null pixel pointer queries pending frame size/identity without
 * consuming it. A nonnull short span returns BUFFER_TOO_SMALL and changes only
 * required capacity. An adequate span copies exactly one frame, reports its
 * sequence/tick, and consumes it; any trailing caller bytes are untouched.
 *
 * read_audio requires a writable count object. Null samples with zero capacity
 * queries queued count without consuming; null samples with positive capacity
 * is INVALID_ARGUMENT and preserves count/state. Nonnull zero capacity is an OK
 * no-op with count zero. Empty positive reads return NO_DATA/count zero without
 * changing sample storage. Otherwise it copies and consumes min(capacity,
 * queued-count) records in FIFO order. All caller spans must be readable or
 * writable as declared and must be disjoint from machine storage and other
 * outputs. Readability and overlap cannot be portably detected by this API.
 */
oddytwo_status oddytwo_machine_get_av_info(
    const oddytwo_machine *machine,
    oddytwo_av_info *out_info);
oddytwo_status oddytwo_machine_copy_video(
    oddytwo_machine *machine,
    uint8_t *out_pixels,
    size_t *inout_capacity,
    oddytwo_video_frame_info *out_frame_info);
oddytwo_status oddytwo_machine_read_audio(
    oddytwo_machine *machine,
    oddytwo_audio_sample *out_samples,
    size_t capacity,
    size_t *out_count);
/*
 * A null output queries required capacity; a short buffer is left untouched.
 * inout_capacity must point to writable size_t storage that does not overlap
 * the output buffer. Both outputs retain their promises only with disjoint
 * storage; overlapping output/size storage is outside this API contract.
 */
oddytwo_status oddytwo_machine_read_ram(
    const oddytwo_machine *machine,
    uint8_t *out_bytes,
    size_t *inout_capacity);
/*
 * inout_capacity must point to writable size_t storage disjoint from the
 * output buffer, as required by read_ram above.
 * Null output queries the required capacity. A short output buffer is left
 * untouched, reports sizeof(oddytwo_identity), and returns BUFFER_TOO_SMALL.
 */
oddytwo_status oddytwo_machine_copy_identity(
    const oddytwo_machine *machine,
    void *out_identity,
    size_t *inout_capacity);
/* Uses the same capacity-query and no-partial-copy rules as copy_identity. */
oddytwo_status oddytwo_machine_copy_character_identity(
    const oddytwo_machine *machine,
    void *out_identity,
    size_t *inout_capacity);

/*
 * Stock NTSC 2 KiB only. Serialize calls per machine and provide disjoint
 * caller-owned spans and capacity storage. NULL output queries the exact
 * size. A short buffer reports that size without writing any bytes.
 * Export preserves guest time and pending input and output.
 */
oddytwo_status oddytwo_machine_export_save(
    const oddytwo_machine *machine, uint8_t *out_bytes, size_t *inout_capacity);

/*
 * Restore a version 1 checkpoint on a matching fresh or live stock machine.
 * The machine retains its media and labels. Failure leaves all state intact.
 * See docs/native-save.md for the wire format and refusal results.
 */
oddytwo_status oddytwo_machine_restore_save(
    oddytwo_machine *machine, const uint8_t *bytes, size_t size);

#ifdef __cplusplus
}
#endif

#endif
