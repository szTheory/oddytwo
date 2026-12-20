#include "libretro.h"
#include "media.h"
#include "oddytwo_version.h"
#include "oddytwo/machine.h"

#include <string.h>

enum {
    dots_per_frame = 119665,
    dots_per_tick = 20,
    sample_repeats = 12
};

static const uint8_t preview_shim[ODDYTWO_SHIM_BYTES] = {0x84u, 0x00u};
static const uint8_t shim_name[] = "Docking Beacon reset";
static const uint8_t cart_name[] = "Docking Beacon";

static retro_environment_t environment;
static retro_video_refresh_t video_refresh;
static retro_audio_sample_t audio_sample;
static retro_audio_sample_batch_t audio_batch;
static retro_input_poll_t input_poll;
static retro_input_state_t input_state;
static retro_log_printf_t log_message;
static bool controller_connected = true;

static struct {
    oddytwo_machine *machine;
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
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
}

void retro_deinit(void)
{
    retro_unload_game();
    log_message = NULL;
    controller_connected = true;
}

unsigned retro_api_version(void) { return RETRO_API_VERSION; }
unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }

void retro_get_system_info(struct retro_system_info *info)
{
    *info = (struct retro_system_info){
        .library_name = "OddyTwo",
        .library_version = ODDYTWO_LIBRARY_VERSION,
        .valid_extensions = "od2p",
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
    if (game == NULL || game->data == NULL) return refuse("a Docking Beacon cartridge is required");
    if (game->size != ODDYTWO_CARTRIDGE_BYTES) return refuse("expected a 2048-byte Docking Beacon cartridge");
    if (!oddytwo_preview_cartridge(game->data, game->size)) {
        return refuse("unsupported Docking Beacon cartridge checksum");
    }
    if (environment == NULL) return refuse("frontend environment callback is missing");
    enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
    if (!environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
        return refuse("frontend declined XRGB8888 video");
    }
    const oddytwo_machine_config route = preview_route(game->data);
    if (oddytwo_machine_create(&route, &session.machine) != ODDYTWO_STATUS_OK) {
        return refuse("could not create the preview machine");
    }
    memcpy(session.cartridge, game->data, sizeof(session.cartridge));
    reset_pacing();
    environment(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void *)input_descriptors);
    return true;
}

void retro_reset(void)
{
    if (session.machine == NULL) return;
    const oddytwo_machine_config route = preview_route(session.cartridge);
    if (oddytwo_machine_replace_routes(session.machine, &route) != ODDYTWO_STATUS_OK) {
        (void)refuse("could not reset the preview machine");
        return;
    }
    reset_pacing();
}

void retro_set_controller_port_device(unsigned port, unsigned device)
{
    if (port == 0) controller_connected = device == RETRO_DEVICE_JOYPAD;
}

static uint8_t read_controller(void)
{
    static const unsigned buttons[] = {
        RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_RIGHT,
        RETRO_DEVICE_ID_JOYPAD_DOWN, RETRO_DEVICE_ID_JOYPAD_LEFT,
        RETRO_DEVICE_ID_JOYPAD_B
    };
    input_poll();
    uint8_t pressed = 0;
    if (controller_connected) {
        for (unsigned bit = 0; bit < sizeof(buttons) / sizeof(buttons[0]); ++bit) {
            if (input_state(0, RETRO_DEVICE_JOYPAD, 0, buttons[bit])) {
                pressed |= (uint8_t)(1u << bit);
            }
        }
    }
    return pressed;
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
    const oddytwo_input_event event = {
        .guest_tick = session.tick,
        .state = {.joystick_ports = {read_controller(), 0}}
    };
    const uint64_t target = session.tick + work;
    oddytwo_run_result result;
    oddytwo_video_frame_info frame;
    size_t frame_bytes = sizeof(indexed_pixels);
    size_t samples = 0;
    if (oddytwo_machine_enqueue_input(session.machine, &event, 1) != ODDYTWO_STATUS_OK ||
        oddytwo_machine_run_until(session.machine, target, work, &result) != ODDYTWO_STATUS_OK ||
        result.stop_reason != ODDYTWO_STOP_TARGET_REACHED || result.guest_ticks != work ||
        oddytwo_machine_copy_video(session.machine, indexed_pixels, &frame_bytes, &frame) != ODDYTWO_STATUS_OK ||
        frame_bytes != sizeof(indexed_pixels) || frame.completion_guest_tick != target ||
        oddytwo_machine_read_audio(session.machine, mono, ODDYTWO_AUDIO_QUEUE_CAPACITY, &samples) != ODDYTWO_STATUS_OK ||
        samples != target / ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS -
                   session.tick / ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS) {
        stop_session("guest did not produce a complete frame and audio batch");
        return;
    }
    session.tick = target;
    session.frame_remainder = dots % dots_per_tick;
    for (size_t pixel = 0; pixel < sizeof(indexed_pixels); ++pixel) {
        rgb_pixels[pixel] = palette[indexed_pixels[pixel] & 15u];
    }
    video_refresh(rgb_pixels, ODDYTWO_VIDEO_WIDTH, ODDYTWO_VIDEO_HEIGHT,
                  ODDYTWO_VIDEO_WIDTH * sizeof(*rgb_pixels));
    deliver_audio(samples);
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
