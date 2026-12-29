#include "libretro.h"
#include "media.h"
#include "oddytwo_version.h"
#include "oddytwo/machine.h"
#include "sha256.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum {
    dots_per_frame = 119665,
    dots_per_tick = 20,
    sample_repeats = 12,
    route_preview = 0,
    route_stock = 1,
    digest_bytes = 32
};

static const uint8_t preview_shim[ODDYTWO_SHIM_BYTES] = {0x84u, 0x00u};
static const uint8_t shim_name[] = "Docking Beacon reset";
static const uint8_t cart_name[] = "Docking Beacon";
static const uint8_t stock_bios_name[] = "o2rom.bin";
static const uint8_t stock_cartridge_name[] = "o2_30.bin";
static const uint8_t stock_charset_name[] = "charset_i8244.bin";

#ifdef ODDYTWO_STOCK_TEST_DIGESTS
#include "stock-test-digests.h"
static const uint8_t stock_bios_digest[digest_bytes] = ODDYTWO_STOCK_BIOS_DIGEST;
static const uint8_t stock_charset_digest[digest_bytes] = ODDYTWO_STOCK_CHARSET_DIGEST;
#else
static const uint8_t stock_bios_digest[digest_bytes] = {
    0xcbu, 0x0cu, 0x5du, 0x9eu, 0xd6u, 0x4fu, 0x7cu, 0x1du,
    0x88u, 0x70u, 0x33u, 0x34u, 0x51u, 0x83u, 0x26u, 0x38u,
    0x88u, 0x5bu, 0x9au, 0xa3u, 0xd7u, 0x01u, 0x3fu, 0x0cu,
    0x05u, 0xfdu, 0x2au, 0x20u, 0xa5u, 0xe5u, 0xbfu, 0xefu
};
static const uint8_t stock_charset_digest[digest_bytes] = {
    0x39u, 0x52u, 0x92u, 0x9cu, 0x03u, 0xd3u, 0x13u, 0x8fu,
    0xe5u, 0xeau, 0xa7u, 0xd1u, 0x76u, 0x7au, 0x58u, 0x7au,
    0xecu, 0xccu, 0x5bu, 0xafu, 0xa4u, 0xb1u, 0xe2u, 0x63u,
    0x3bu, 0x08u, 0x77u, 0xc4u, 0x39u, 0x16u, 0x7au, 0x25u
};
#endif

static retro_environment_t environment;
static retro_video_refresh_t video_refresh;
static retro_audio_sample_t audio_sample;
static retro_audio_sample_batch_t audio_batch;
static retro_input_poll_t input_poll;
static retro_input_state_t input_state;
static retro_log_printf_t log_message;
static bool controller_connected[2] = {true, true};

static struct {
    oddytwo_machine *machine;
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t bios[ODDYTWO_SHIM_BYTES];
    uint8_t charset[ODDYTWO_CHARACTER_BYTES];
    uint8_t cart_digest[digest_bytes];
    uint8_t route_kind;
    uint64_t tick;
    unsigned frame_remainder;
} session;

static uint8_t indexed_pixels[ODDYTWO_VIDEO_FRAME_BYTES];
static uint32_t rgb_pixels[ODDYTWO_VIDEO_FRAME_BYTES];
static oddytwo_audio_sample mono[ODDYTWO_AUDIO_QUEUE_CAPACITY];
static int16_t stereo[ODDYTWO_AUDIO_QUEUE_CAPACITY * sample_repeats * 2];

static const uint32_t palette[16] = {
    0x000000, 0xAA0000, 0x00AA00, 0xAAAA00, 0x0000AA, 0xAA00AA, 0x00AAAA, 0xAAAAAA,
    0x000000, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF
};

static const struct retro_input_descriptor input_descriptors[] = {
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "Up"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "Down"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Fire / start another round"},
    {0, 0, 0, 0, NULL}
};

/* The stock route also takes pad Start on port 0: see read_stock_input. */
static const struct retro_input_descriptor stock_input_descriptors[] = {
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "Up"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "Down"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Fire"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "SPACE (start game)"},
    {0, 0, 0, 0, NULL}
};

static oddytwo_machine_config preview_route(const uint8_t *cart)
{
    return (oddytwo_machine_config){
        .profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244,
        .board_id = ODDYTWO_BOARD_UNBANKED_2K,
        .shim_route_id = ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM,
        .cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE,
        .shim = {preview_shim, sizeof(preview_shim)},
        .cartridge = {cart, ODDYTWO_CARTRIDGE_BYTES},
        .shim_label = shim_name,
        .shim_label_size = sizeof(shim_name) - 1,
        .cartridge_label = cart_name,
        .cartridge_label_size = sizeof(cart_name) - 1
    };
}

static bool refuse(const char *reason)
{
    if (log_message != NULL) log_message(RETRO_LOG_ERROR, "OddyTwo: %s\n", reason);
    return false;
}

static void reset_pacing(void)
{
    session.tick = 0;
    /* Start with this bias to round the cumulative dot count upward once. */
    session.frame_remainder = dots_per_tick - 1;
}

/* Read exactly size bytes and reject short files, trailing bytes and I/O
   errors. Mirrors the census helper; no partial copy reaches the caller. */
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

static const char *stock_status_name(oddytwo_status status)
{
    switch (status) {
    case ODDYTWO_STATUS_INVALID_MEDIA: return "invalid media";
    case ODDYTWO_STATUS_UNSUPPORTED: return "unsupported stock tuple";
    case ODDYTWO_STATUS_DIGEST_MISMATCH: return "digest mismatch";
    case ODDYTWO_STATUS_NO_MEMORY: return "out of memory";
    default: return "admission refused";
    }
}

static void build_stock_media(oddytwo_stock_media *media)
{
    memset(media, 0, sizeof(*media));
    media->config.profile_id = ODDYTWO_PROFILE_STOCK_NTSC_8244;
    media->config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    media->config.shim_route_id = ODDYTWO_ROUTE_STOCK_NTSC_BIOS;
    media->config.cartridge_route_id = ODDYTWO_ROUTE_STOCK_CARTRIDGE;
    media->config.shim = (oddytwo_span){session.bios, ODDYTWO_SHIM_BYTES};
    media->config.cartridge =
        (oddytwo_span){session.cartridge, ODDYTWO_CARTRIDGE_BYTES};
    media->config.shim_label = stock_bios_name;
    media->config.shim_label_size = sizeof(stock_bios_name) - 1u;
    media->config.cartridge_label = stock_cartridge_name;
    media->config.cartridge_label_size = sizeof(stock_cartridge_name) - 1u;
    media->characters.route_id = ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE;
    media->characters.table =
        (oddytwo_span){session.charset, ODDYTWO_CHARACTER_BYTES};
    media->characters.label = stock_charset_name;
    media->characters.label_size = sizeof(stock_charset_name) - 1u;
    memcpy(media->bios_digest.bytes, stock_bios_digest, sizeof(stock_bios_digest));
    oddytwo_sha256(session.cartridge, ODDYTWO_CARTRIDGE_BYTES,
                   media->cartridge_digest.bytes);
    memcpy(media->character_digest.bytes, stock_charset_digest,
           sizeof(stock_charset_digest));
}

/* Discover and authenticate the owner BIOS and charset, then retain the
   cartridge and its self-computed digest. This stage publishes no machine and
   does not negotiate the pixel format. */
static bool load_stock_spans(const struct retro_game_info *game)
{
    const char *directory = NULL;
    if (!environment(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &directory) ||
        directory == NULL) {
        return refuse("the frontend did not provide a system directory for the owner BIOS and charset");
    }

    char path[4096];
    int written = snprintf(path, sizeof(path), "%s/o2rom.bin", directory);
    if (written < 0 || (size_t)written >= sizeof(path)) {
        return refuse("the system directory path is too long for o2rom.bin");
    }
    if (!read_exact(path, session.bios, sizeof(session.bios))) {
        return refuse("expected a 1024-byte owner BIOS at o2rom.bin");
    }
    uint8_t actual[digest_bytes];
    oddytwo_sha256(session.bios, sizeof(session.bios), actual);
    if (memcmp(actual, stock_bios_digest, sizeof(actual)) != 0) {
        return refuse("owner BIOS does not match the admitted NTSC revision");
    }

    written = snprintf(path, sizeof(path), "%s/charset_i8244.bin", directory);
    if (written < 0 || (size_t)written >= sizeof(path)) {
        return refuse("the system directory path is too long for charset_i8244.bin");
    }
    if (!read_exact(path, session.charset, sizeof(session.charset))) {
        return refuse("expected a 512-byte owner charset at charset_i8244.bin");
    }
    oddytwo_sha256(session.charset, sizeof(session.charset), actual);
    if (memcmp(actual, stock_charset_digest, sizeof(actual)) != 0) {
        return refuse("owner charset does not match the admitted 8244 table");
    }

    memcpy(session.cartridge, game->data, sizeof(session.cartridge));
    oddytwo_sha256(session.cartridge, sizeof(session.cartridge),
                   session.cart_digest);
    return true;
}

void retro_set_environment(retro_environment_t callback) { environment = callback; }
void retro_set_video_refresh(retro_video_refresh_t callback) { video_refresh = callback; }
void retro_set_audio_sample(retro_audio_sample_t callback) { audio_sample = callback; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t callback) { audio_batch = callback; }
void retro_set_input_poll(retro_input_poll_t callback) { input_poll = callback; }
void retro_set_input_state(retro_input_state_t callback) { input_state = callback; }

void retro_init(void)
{
    log_message = NULL;
    struct retro_log_callback logger = {0};
    if (environment != NULL && environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logger)) {
        log_message = logger.log;
    }
}

void retro_unload_game(void)
{
    oddytwo_machine_destroy(session.machine);
    memset(&session, 0, sizeof(session));
    /* A fresh session starts from the documented both-ports-connected default;
       a previous session's device choice must not leak into the next load. */
    controller_connected[0] = true;
    controller_connected[1] = true;
}

void retro_deinit(void)
{
    retro_unload_game();
    log_message = NULL;
}

unsigned retro_api_version(void) { return RETRO_API_VERSION; }
unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }

void retro_get_system_info(struct retro_system_info *info)
{
    *info = (struct retro_system_info){
        .library_name = "OddyTwo",
        .library_version = ODDYTWO_LIBRARY_VERSION,
        .valid_extensions = "od2p|bin|rom",
        .need_fullpath = false,
        .block_extract = true
    };
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
    *info = (struct retro_system_av_info){
        .geometry = {
            ODDYTWO_VIDEO_WIDTH, ODDYTWO_VIDEO_HEIGHT,
            ODDYTWO_VIDEO_WIDTH, ODDYTWO_VIDEO_HEIGHT, 4.0f / 3.0f
        },
        .timing = {
            (715909.0 / 2.0) * dots_per_tick / dots_per_frame,
            (715909.0 / 2.0) * sample_repeats / ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS
        }
    };
}

bool retro_load_game(const struct retro_game_info *game)
{
    if (session.machine != NULL) return refuse("a guest is already loaded");
    if (game == NULL || game->data == NULL) return refuse("a 2048-byte cartridge is required");
    if (game->size != ODDYTWO_CARTRIDGE_BYTES) return refuse("expected a 2048-byte cartridge");
    if (environment == NULL) return refuse("frontend environment callback is missing");

    /* Route by content digest: the Docking Beacon bytes keep the preview path
       with no media reads; anything else takes the stock route. */
    const bool preview = oddytwo_preview_cartridge(game->data, game->size);
    if (!preview && !load_stock_spans(game)) return false;

    enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
    if (!environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
        return refuse("frontend declined XRGB8888 video");
    }

    if (preview) {
        const oddytwo_machine_config route = preview_route(game->data);
        if (oddytwo_machine_create(&route, &session.machine) != ODDYTWO_STATUS_OK) {
            return refuse("could not create the preview machine");
        }
        memcpy(session.cartridge, game->data, sizeof(session.cartridge));
    } else {
        oddytwo_stock_media media;
        build_stock_media(&media);
        const oddytwo_status status =
            oddytwo_machine_create_stock(&media, &session.machine);
        if (status != ODDYTWO_STATUS_OK) {
            char message[96];
            snprintf(message, sizeof(message),
                     "could not create the stock machine: %s",
                     stock_status_name(status));
            return refuse(message);
        }
    }

    session.route_kind = preview ? route_preview : route_stock;
    reset_pacing();
    environment(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS,
                (void *)(preview ? input_descriptors : stock_input_descriptors));
    return true;
}

void retro_reset(void)
{
    if (session.machine == NULL) return;
    if (session.route_kind == route_stock) {
        oddytwo_stock_media media;
        build_stock_media(&media);
        if (oddytwo_machine_replace_routes_stock(session.machine, &media) !=
            ODDYTWO_STATUS_OK) {
            (void)refuse("could not reset the stock machine");
            return;
        }
    } else {
        const oddytwo_machine_config route = preview_route(session.cartridge);
        if (oddytwo_machine_replace_routes(session.machine, &route) != ODDYTWO_STATUS_OK) {
            (void)refuse("could not reset the preview machine");
            return;
        }
    }
    reset_pacing();
}

void retro_set_controller_port_device(unsigned port, unsigned device)
{
    if (port < 2) controller_connected[port] = device == RETRO_DEVICE_JOYPAD;
}

/* One electrical keyboard contact: the RetroArch keycode, the P2 row it sits on
   and the bit that selects its column in oddytwo_input_state.keyboard_rows. */
typedef struct key_contact {
    unsigned key;
    uint8_t row;
    uint8_t mask;
} key_contact;

/* The 46 mapped contacts from docs/native-api.md, in printed-label order. Only
   lowercase letter keycodes exist in the libretro ABI, so L/P/W/E/.../Y/N use
   RETROK_l, RETROK_p, RETROK_w and so on. */
static const key_contact key_contacts[] = {
    {RETROK_0, 0, 0x01}, {RETROK_1, 0, 0x02}, {RETROK_2, 0, 0x04},
    {RETROK_3, 0, 0x08}, {RETROK_4, 0, 0x10}, {RETROK_5, 0, 0x20},
    {RETROK_6, 0, 0x40}, {RETROK_7, 0, 0x80},
    {RETROK_8, 1, 0x01}, {RETROK_9, 1, 0x02}, {RETROK_SPACE, 1, 0x10},
    {RETROK_QUESTION, 1, 0x20}, {RETROK_l, 1, 0x40}, {RETROK_p, 1, 0x80},
    {RETROK_PLUS, 2, 0x01}, {RETROK_w, 2, 0x02}, {RETROK_e, 2, 0x04},
    {RETROK_r, 2, 0x08}, {RETROK_t, 2, 0x10}, {RETROK_u, 2, 0x20},
    {RETROK_i, 2, 0x40}, {RETROK_o, 2, 0x80},
    {RETROK_q, 3, 0x01}, {RETROK_s, 3, 0x02}, {RETROK_d, 3, 0x04},
    {RETROK_f, 3, 0x08}, {RETROK_g, 3, 0x10}, {RETROK_h, 3, 0x20},
    {RETROK_j, 3, 0x40}, {RETROK_k, 3, 0x80},
    {RETROK_a, 4, 0x01}, {RETROK_z, 4, 0x02}, {RETROK_x, 4, 0x04},
    {RETROK_c, 4, 0x08}, {RETROK_v, 4, 0x10}, {RETROK_b, 4, 0x20},
    {RETROK_m, 4, 0x40}, {RETROK_PERIOD, 4, 0x80},
    {RETROK_MINUS, 5, 0x01}, {RETROK_ASTERISK, 5, 0x02},
    {RETROK_SLASH, 5, 0x04}, {RETROK_EQUALS, 5, 0x08},
    {RETROK_y, 5, 0x10}, {RETROK_n, 5, 0x20},
    {RETROK_CLEAR, 5, 0x40}, {RETROK_RETURN, 5, 0x80}
};

_Static_assert(sizeof(key_contacts) / sizeof(key_contacts[0]) == 46,
               "the stock keyboard table must hold all 46 mapped contacts");

static void read_keyboard(uint8_t rows[8])
{
    memset(rows, 0, 8);
    for (size_t contact = 0;
         contact < sizeof(key_contacts) / sizeof(key_contacts[0]); ++contact) {
        if (input_state(0, RETRO_DEVICE_KEYBOARD, 0, key_contacts[contact].key)) {
            rows[key_contacts[contact].row] |= key_contacts[contact].mask;
        }
    }
}

static uint8_t read_controller(unsigned port)
{
    static const unsigned buttons[] = {
        RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_RIGHT,
        RETRO_DEVICE_ID_JOYPAD_DOWN, RETRO_DEVICE_ID_JOYPAD_LEFT,
        RETRO_DEVICE_ID_JOYPAD_B
    };
    if (port >= 2 || !controller_connected[port]) return 0;
    uint8_t pressed = 0;
    for (unsigned bit = 0; bit < sizeof(buttons) / sizeof(buttons[0]); ++bit) {
        if (input_state(port, RETRO_DEVICE_JOYPAD, 0, buttons[bit])) {
            pressed |= (uint8_t)(1u << bit);
        }
    }
    return pressed;
}

/* Assemble the stock snapshot. Keyboard text entry and joystick player mapping
   are separate input classes: the 46 key contacts fill keyboard_rows and each
   port fills its own joystick_ports byte. Keyboard bits are never copied into
   joystick port 0. Pad Start on port 0 is the one pad button that presses a key
   contact, so a player can leave the game menu without a keyboard. */
static void read_stock_input(oddytwo_input_state *state)
{
    memset(state, 0, sizeof(*state));
    read_keyboard(state->keyboard_rows);
    state->joystick_ports[0] = read_controller(0);
    state->joystick_ports[1] = read_controller(1);
    /* Queried whenever port 0 is connected, so the number of queries does not
       depend on the keys held. */
    const bool start = controller_connected[0] &&
        input_state(0, RETRO_DEVICE_JOYPAD, 0,
                    RETRO_DEVICE_ID_JOYPAD_START) != 0;
    /* RetroArch also reports a physical Enter as pad Start, so a held RETURN
       (row 5, mask 0x80) keeps its own meaning. */
    if (start && (state->keyboard_rows[5] & 0x80u) == 0u) {
        state->keyboard_rows[1] |= 0x10u; /* SPACE, as in key_contacts */
    }
}

static void deliver_audio(size_t count)
{
    if (audio_batch == NULL) {
        for (size_t sample = 0; sample < count; ++sample) {
            for (unsigned repeat = 0; repeat < sample_repeats; ++repeat) {
                audio_sample(mono[sample].value, mono[sample].value);
            }
        }
        return;
    }

    size_t cursor = 0;
    for (size_t sample = 0; sample < count; ++sample) {
        for (unsigned repeat = 0; repeat < sample_repeats; ++repeat) {
            stereo[cursor++] = mono[sample].value;
            stereo[cursor++] = mono[sample].value;
        }
    }
    const size_t frames = cursor / 2;
    size_t delivered = 0;
    while (delivered < frames) {
        const size_t accepted = audio_batch(stereo + delivered * 2, frames - delivered);
        if (accepted == 0 || accepted > frames - delivered) {
            if (log_message != NULL) {
                log_message(RETRO_LOG_WARN, "OddyTwo: frontend stopped accepting audio\n");
            }
            return;
        }
        delivered += accepted;
    }
}

static void stop_session(const char *reason)
{
    (void)refuse(reason);
    retro_unload_game();
    environment(RETRO_ENVIRONMENT_SHUTDOWN, NULL);
}

static void publish_indexed_frame(void)
{
    for (size_t pixel = 0; pixel < sizeof(indexed_pixels); ++pixel) {
        rgb_pixels[pixel] = palette[indexed_pixels[pixel] & 15u];
    }
    video_refresh(rgb_pixels, ODDYTWO_VIDEO_WIDTH, ODDYTWO_VIDEO_HEIGHT,
                  ODDYTWO_VIDEO_WIDTH * sizeof(*rgb_pixels));
}

void retro_run(void)
{
    if (session.machine == NULL) return;
    if (video_refresh == NULL || input_poll == NULL || input_state == NULL ||
        (audio_batch == NULL && audio_sample == NULL)) {
        stop_session("frontend callbacks are incomplete");
        return;
    }
    const unsigned dots = session.frame_remainder + dots_per_frame;
    const unsigned work = dots / dots_per_tick;
    if (UINT64_MAX - session.tick < work) {
        stop_session("guest clock exhausted");
        return;
    }
    input_poll();
    oddytwo_input_state state = {0};
    if (session.route_kind == route_stock) {
        read_stock_input(&state);
    } else {
        state.joystick_ports[0] = read_controller(0);
    }
    const oddytwo_input_event event = {
        .guest_tick = session.tick,
        .state = state
    };
    const uint64_t target = session.tick + work;
    if (oddytwo_machine_enqueue_input(session.machine, &event, 1) !=
        ODDYTWO_STATUS_OK) {
        stop_session("could not queue the frame input snapshot");
        return;
    }

    const size_t expected_samples =
        target / ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS -
        session.tick / ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS;
    uint64_t advanced = 0;
    uint64_t frame_tick = 0;
    size_t samples = 0;
    unsigned frames = 0;
    for (unsigned round = 0; round < 8; ++round) {
        oddytwo_run_result result;
        if (oddytwo_machine_run_until(session.machine, target,
                                      work - advanced, &result) !=
            ODDYTWO_STATUS_OK) {
            stop_session("guest did not produce a complete frame and audio batch");
            return;
        }
        if (result.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE) {
            char message[96];
            snprintf(message, sizeof(message),
                     "unsupported opcode %02X at PC %03X; stopping",
                     (unsigned)result.trap_opcode, (unsigned)result.trap_pc);
            stop_session(message);
            return;
        }
        if (result.stop_reason == ODDYTWO_STOP_WORK_LIMIT) {
            char message[96];
            snprintf(message, sizeof(message),
                     "guest work limit reached at tick %" PRIu64 "; stopping",
                     target);
            stop_session(message);
            return;
        }
        if (result.stop_reason != ODDYTWO_STOP_TARGET_REACHED &&
            result.stop_reason != ODDYTWO_STOP_OUTPUT_PRESSURE) {
            stop_session("guest did not produce a complete frame and audio batch");
            return;
        }

        /* Drain whatever completed. A pressure round may have no frame yet. */
        int delivered = 0;
        oddytwo_video_frame_info frame;
        size_t frame_bytes = sizeof(indexed_pixels);
        const oddytwo_status video_status = oddytwo_machine_copy_video(
            session.machine, indexed_pixels, &frame_bytes, &frame);
        if (video_status == ODDYTWO_STATUS_OK &&
            frame_bytes == sizeof(indexed_pixels)) {
            frame_tick = frame.completion_guest_tick;
            publish_indexed_frame();
            ++frames;
            delivered = 1;
        } else if (video_status != ODDYTWO_STATUS_NO_DATA) {
            stop_session("guest did not produce a complete frame and audio batch");
            return;
        }
        size_t due = 0;
        if (oddytwo_machine_read_audio(session.machine, mono,
                                       ODDYTWO_AUDIO_QUEUE_CAPACITY,
                                       &due) != ODDYTWO_STATUS_OK) {
            stop_session("guest did not produce a complete frame and audio batch");
            return;
        }
        if (due != 0) {
            deliver_audio(due);
            samples += due;
            delivered = 1;
        }

        if (result.stop_reason == ODDYTWO_STOP_TARGET_REACHED) {
            if (result.guest_ticks != work - advanced || frames != 1 ||
                frame_tick != target || samples != expected_samples) {
                stop_session("guest did not produce a complete frame and audio batch");
                return;
            }
            break;
        }

        /* Output pressure is a progress stop: drain and resume the same target. */
        advanced += result.guest_ticks;
        if (delivered == 0 && result.guest_ticks == 0) {
            stop_session("guest output pressure made no progress; stopping");
            return;
        }
        if (advanced >= work) {
            stop_session("guest did not produce a complete frame and audio batch");
            return;
        }
        if (round == 7) {
            stop_session("guest output pressure did not clear; stopping");
            return;
        }
    }
    session.tick = target;
    session.frame_remainder = dots % dots_per_tick;
}

size_t retro_serialize_size(void) { return 0; }
bool retro_serialize(void *data, size_t size) { (void)data; (void)size; return false; }
bool retro_unserialize(const void *data, size_t size) { (void)data; (void)size; return false; }
void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned index, bool enabled, const char *code)
{ (void)index; (void)enabled; (void)code; }
bool retro_load_game_special(unsigned type, const struct retro_game_info *info, size_t count)
{ (void)type; (void)info; (void)count; return false; }
void *retro_get_memory_data(unsigned id) { (void)id; return NULL; }
size_t retro_get_memory_size(unsigned id) { (void)id; return 0; }
