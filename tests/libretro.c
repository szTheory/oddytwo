#include "../src/libretro/libretro.h"

#include <dlfcn.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { width = 360, height = 243, audio_capacity = 1000, sample_repeats = 12 };

#define REQUIRE(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "libretro preview failed at line %d: %s\n", __LINE__, #condition); \
        return 0; \
    } \
} while (0)

typedef struct api {
    void (*set_environment)(retro_environment_t);
    void (*set_video)(retro_video_refresh_t);
    void (*set_audio)(retro_audio_sample_t);
    void (*set_audio_batch)(retro_audio_sample_batch_t);
    void (*set_input_poll)(retro_input_poll_t);
    void (*set_input_state)(retro_input_state_t);
    void (*init)(void);
    void (*deinit)(void);
    unsigned (*api_version)(void);
    void (*get_system_info)(struct retro_system_info *);
    void (*get_av_info)(struct retro_system_av_info *);
    bool (*load_game)(const struct retro_game_info *);
    void (*unload_game)(void);
    void (*run)(void);
    void (*reset)(void);
    void (*set_controller)(unsigned, unsigned);
    bool (*load_special)(unsigned, const struct retro_game_info *, size_t);
} api;

typedef struct host_state {
    bool accept_pixel_format;
    unsigned pixel_calls;
    unsigned shutdown_calls;
    enum retro_pixel_format pixel_format;
    char last_log[256];
    uint32_t pixels[width * height];
    unsigned video_calls;
    unsigned frame_index;
    unsigned poll_calls;
    unsigned input_calls;
    unsigned expected_input_calls;
    unsigned input_bad;
    uint16_t buttons;
    bool answer_port_zero;
    int16_t audio[audio_capacity * 2];
    size_t audio_frames;
    size_t batch_calls;
    size_t max_batch_accept;
    unsigned callback_bad;
    int16_t previous_mono;
    size_t alternating_run;
    size_t longest_alternating_run;
    bool have_previous_mono;
} host_state;

static host_state host = {.accept_pixel_format = true, .answer_port_zero = true,
                          .expected_input_calls = 5, .max_batch_accept = 17};

static void frontend_log(enum retro_log_level level, const char *format, ...)
{
    (void)level;
    va_list args;
    va_start(args, format);
    (void)vsnprintf(host.last_log, sizeof(host.last_log), format, args);
    va_end(args);
}

static bool environment(unsigned command, void *data)
{
    switch (command) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = frontend_log;
        return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        host.pixel_format = *(enum retro_pixel_format *)data;
        ++host.pixel_calls;
        return host.accept_pixel_format;
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
        return true;
    case RETRO_ENVIRONMENT_SHUTDOWN:
        ++host.shutdown_calls;
        return true;
    default:
        return false;
    }
}

static void video_refresh(const void *data, unsigned actual_width, unsigned actual_height,
                          size_t pitch)
{
    ++host.video_calls;
    if (data == NULL || actual_width != width || actual_height != height ||
        pitch != width * sizeof(uint32_t)) {
        ++host.callback_bad;
        return;
    }
    for (unsigned y = 0; y < height; ++y) {
        memcpy(host.pixels + y * width, (const uint8_t *)data + y * pitch,
               width * sizeof(uint32_t));
    }
}

static size_t audio_batch(const int16_t *data, size_t frames)
{
    ++host.batch_calls;
    if (data == NULL || host.audio_frames > audio_capacity ||
        frames > audio_capacity - host.audio_frames || host.max_batch_accept == 0) {
        ++host.callback_bad;
        return 0;
    }
    const size_t accepted = frames < host.max_batch_accept ? frames : host.max_batch_accept;
    memcpy(host.audio + host.audio_frames * 2, data, accepted * 2 * sizeof(int16_t));
    host.audio_frames += accepted;
    return accepted;
}

static void input_poll(void)
{
    ++host.poll_calls;
}

static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
    static const unsigned expected_ids[5] = {
        RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_RIGHT,
        RETRO_DEVICE_ID_JOYPAD_DOWN, RETRO_DEVICE_ID_JOYPAD_LEFT,
        RETRO_DEVICE_ID_JOYPAD_B
    };
    const unsigned query = host.input_calls++;
    if (query >= 5 || port != 0 || device != RETRO_DEVICE_JOYPAD || index != 0 ||
        id != expected_ids[query]) {
        ++host.input_bad;
        return 0;
    }
    if (!host.answer_port_zero || (host.buttons & (uint16_t)(1u << query)) == 0) return 0;
    return query == 4 ? INT16_MIN : INT16_MAX;
}

static void reset_observation(void)
{
    host.video_calls = 0;
    host.poll_calls = 0;
    host.input_calls = 0;
    host.audio_frames = 0;
    host.batch_calls = 0;
    host.input_bad = 0;
    host.callback_bad = 0;
}

static void reset_audio_pattern(void)
{
    host.frame_index = 0;
    host.previous_mono = 0;
    host.alternating_run = 0;
    host.longest_alternating_run = 0;
    host.have_previous_mono = false;
}

static uint32_t pixel(unsigned x, unsigned y)
{
    return host.pixels[y * width + x];
}

static int verify_frame(unsigned expected_audio_frames, bool silent, size_t *loud_samples)
{
    REQUIRE(host.callback_bad == 0);
    REQUIRE(host.input_bad == 0);
    REQUIRE(host.video_calls == 1);
    REQUIRE(host.poll_calls == 1);
    REQUIRE(host.input_calls == host.expected_input_calls);
    REQUIRE(host.audio_frames == expected_audio_frames);
    REQUIRE(host.batch_calls > 1);

    size_t loud = 0;
    for (size_t start = 0; start < host.audio_frames; start += sample_repeats) {
        const int16_t value = host.audio[start * 2];
        REQUIRE(value == 0 || value == INT16_MAX);
        for (size_t repeat = 0; repeat < sample_repeats; ++repeat) {
            REQUIRE(host.audio[(start + repeat) * 2] == value);
            REQUIRE(host.audio[(start + repeat) * 2 + 1] == value);
        }
        if (value != 0) ++loud;
        if (!host.have_previous_mono || value == host.previous_mono) {
            host.alternating_run = 1;
        } else {
            ++host.alternating_run;
            if (host.alternating_run > host.longest_alternating_run) {
                host.longest_alternating_run = host.alternating_run;
            }
        }
        host.previous_mono = value;
        host.have_previous_mono = true;
    }
    REQUIRE(!silent || loud == 0);
    if (loud_samples != NULL) *loud_samples = loud;
    return 1;
}

static int read_exact(const char *path, uint8_t *data, size_t size)
{
    FILE *file = fopen(path, "rb");
    REQUIRE(file != NULL);
    const size_t count = fread(data, 1, size, file);
    const int extra = fgetc(file);
    const int failed = ferror(file);
    const int closed = fclose(file);
    REQUIRE(count == size && extra == EOF && failed == 0 && closed == 0);
    return 1;
}

static int resolve(void *handle, const char *name, void *function_storage, size_t size)
{
    void *symbol = dlsym(handle, name);
    REQUIRE(symbol != NULL && size == sizeof(symbol));
    memcpy(function_storage, &symbol, size);
    return 1;
}

static int bind_api(void *handle, api *functions)
{
#define BIND(member, symbol) REQUIRE(resolve(handle, symbol, &functions->member, sizeof(functions->member)))
    BIND(set_environment, "retro_set_environment");
    BIND(set_video, "retro_set_video_refresh");
    BIND(set_audio, "retro_set_audio_sample");
    BIND(set_audio_batch, "retro_set_audio_sample_batch");
    BIND(set_input_poll, "retro_set_input_poll");
    BIND(set_input_state, "retro_set_input_state");
    BIND(init, "retro_init");
    BIND(deinit, "retro_deinit");
    BIND(api_version, "retro_api_version");
    BIND(get_system_info, "retro_get_system_info");
    BIND(get_av_info, "retro_get_system_av_info");
    BIND(load_game, "retro_load_game");
    BIND(unload_game, "retro_unload_game");
    BIND(run, "retro_run");
    BIND(reset, "retro_reset");
    BIND(set_controller, "retro_set_controller_port_device");
    BIND(load_special, "retro_load_game_special");
#undef BIND
    return 1;
}

static int expect_refusal(api *functions, const struct retro_game_info *game)
{
    const unsigned pixel_calls = host.pixel_calls;
    host.last_log[0] = '\0';
    REQUIRE(!functions->load_game(game));
    REQUIRE(host.last_log[0] != '\0');
    REQUIRE(host.pixel_calls == pixel_calls);
    REQUIRE(host.video_calls == 0 && host.audio_frames == 0);
    return 1;
}

static void install_run_callbacks(api *functions, bool with_audio)
{
    functions->set_video(video_refresh);
    functions->set_input_poll(input_poll);
    functions->set_input_state(input_state);
    functions->set_audio(NULL);
    functions->set_audio_batch(with_audio ? audio_batch : NULL);
}

static int run_frame(api *functions, bool silent, size_t *loud)
{
    static const unsigned cadence[4] = {780, 792, 792, 792};
    const unsigned expected_audio_frames = cadence[host.frame_index++ % 4];
    reset_observation();
    functions->run();
    return verify_frame(expected_audio_frames, silent, loud);
}

static int scene_is_start(void)
{
    REQUIRE(pixel(64, 48) == UINT32_C(0x00FFFF00));
    REQUIRE(pixel(100, 100) == UINT32_C(0x00000000));
    REQUIRE(pixel(122, 112) == UINT32_C(0x00FF00FF));
    return 1;
}

static int run_test(const char *module_path, const char *cartridge_path)
{
    uint8_t cartridge[2048];
    uint8_t modified[2048];
    uint8_t expanded[2049];
    REQUIRE(read_exact(cartridge_path, cartridge, sizeof(cartridge)));
    memcpy(modified, cartridge, sizeof(modified));
    modified[777] ^= 0x80u;
    memcpy(expanded, cartridge, sizeof(cartridge));
    expanded[2048] = 0;

    void *module = dlopen(module_path, RTLD_NOW | RTLD_LOCAL);
    REQUIRE(module != NULL);
    REQUIRE(dlsym(module, "oddytwo_machine_create") == NULL);
    api functions = {0};
    REQUIRE(bind_api(module, &functions));
    REQUIRE(functions.api_version() == RETRO_API_VERSION);

    functions.set_environment(environment);
    functions.init();
    struct retro_system_info system = {0};
    functions.get_system_info(&system);
    REQUIRE(system.library_name != NULL && strcmp(system.library_name, "OddyTwo") == 0);
    REQUIRE(system.valid_extensions != NULL && strcmp(system.valid_extensions, "od2p|bin|rom") == 0);
    REQUIRE(!system.need_fullpath && system.block_extract);
    struct retro_system_av_info av = {0};
    functions.get_av_info(&av);
    REQUIRE(av.geometry.base_width == width && av.geometry.base_height == height);
    REQUIRE(av.geometry.max_width == width && av.geometry.max_height == height);
    REQUIRE(av.geometry.aspect_ratio > 1.333f && av.geometry.aspect_ratio < 1.334f);
    const double expected_fps = (715909.0 / 2.0) * 20.0 / 119665.0;
    const double expected_rate = (715909.0 / 2.0) * 12.0 / 91.0;
    REQUIRE(av.timing.fps > expected_fps - 0.00001 && av.timing.fps < expected_fps + 0.00001);
    REQUIRE(av.timing.sample_rate > expected_rate - 0.001 && av.timing.sample_rate < expected_rate + 0.001);

    struct retro_game_info missing = {.data = NULL, .size = sizeof(cartridge)};
    REQUIRE(expect_refusal(&functions, &missing));
    struct retro_game_info short_game = {.data = cartridge, .size = sizeof(cartridge) - 1};
    REQUIRE(expect_refusal(&functions, &short_game));
    struct retro_game_info long_game = {.data = expanded, .size = sizeof(expanded)};
    REQUIRE(expect_refusal(&functions, &long_game));
    struct retro_game_info bad_digest = {.data = modified, .size = sizeof(modified)};
    REQUIRE(expect_refusal(&functions, &bad_digest));
    REQUIRE(!functions.load_special(0, &bad_digest, 1));
    REQUIRE(host.pixel_calls == 0);

    struct retro_game_info valid = {
        .path = "/path/with spaces/Docking Beacon.od2p",
        .data = cartridge,
        .size = sizeof(cartridge),
        .meta = NULL
    };
    host.accept_pixel_format = false;
    host.last_log[0] = '\0';
    REQUIRE(!functions.load_game(&valid));
    REQUIRE(host.pixel_calls == 1 && host.pixel_format == RETRO_PIXEL_FORMAT_XRGB8888);
    REQUIRE(host.last_log[0] != '\0' && host.video_calls == 0 && host.audio_frames == 0);
    host.accept_pixel_format = true;

    /* A load can precede run callbacks; an incomplete first run must not emit output. */
    REQUIRE(functions.load_game(&valid));
    reset_observation();
    const unsigned shutdown_before = host.shutdown_calls;
    host.last_log[0] = '\0';
    functions.run();
    REQUIRE(host.video_calls == 0 && host.audio_frames == 0 && host.poll_calls == 0);
    REQUIRE(host.shutdown_calls == shutdown_before + 1 && host.last_log[0] != '\0');

    /* Missing audio is also refused before guest advancement or video publication. */
    REQUIRE(functions.load_game(&valid));
    install_run_callbacks(&functions, false);
    reset_observation();
    const unsigned shutdown_without_audio = host.shutdown_calls;
    functions.run();
    REQUIRE(host.video_calls == 0 && host.audio_frames == 0 && host.poll_calls == 0);
    REQUIRE(host.shutdown_calls == shutdown_without_audio + 1);

    /* Register callbacks only after load, as RetroArch does in the supported ordering. */
    REQUIRE(functions.load_game(&valid));
    install_run_callbacks(&functions, true);
    reset_audio_pattern();
    host.buttons = 0;
    REQUIRE(run_frame(&functions, true, NULL));
    REQUIRE(scene_is_start());
    uint32_t baseline[width * height];
    memcpy(baseline, host.pixels, sizeof(baseline));

    /* A missing controller suppresses a pressed direction at the core boundary. */
    functions.set_controller(0, RETRO_DEVICE_NONE);
    host.expected_input_calls = 0;
    host.buttons = (uint16_t)(1u << 1);
    REQUIRE(run_frame(&functions, true, NULL));
    REQUIRE(run_frame(&functions, true, NULL));
    REQUIRE(pixel(64, 48) == UINT32_C(0x00FFFF00));
    functions.set_controller(0, RETRO_DEVICE_JOYPAD);
    host.expected_input_calls = 5;

    /* Right is queried as a full signed callback value; two VBlanks move the ship. */
    REQUIRE(run_frame(&functions, true, NULL));
    REQUIRE(run_frame(&functions, true, NULL));
    REQUIRE(pixel(68, 48) == UINT32_C(0x00FFFF00));
    REQUIRE(pixel(64, 48) == UINT32_C(0x00000000));
    for (unsigned frame = 2; frame < 16; ++frame) {
        REQUIRE(run_frame(&functions, true, NULL));
    }
    /* Drive the documented downward approach while holding Fire through docking. */
    host.buttons = (uint16_t)((1u << 2) | (1u << 4));
    size_t cue_samples = 0;
    for (unsigned frame = 0; frame < 20; ++frame) {
        size_t loud = 0;
        REQUIRE(run_frame(&functions, frame < 13 || frame > 15, &loud));
        if (frame >= 13 && frame <= 15) REQUIRE(loud != 0);
        cue_samples += loud;
        if (frame == 0) REQUIRE(pixel(128, 48) == UINT32_C(0x00FFFF00));
    }
    REQUIRE(cue_samples >= 65 && cue_samples <= 66);
    REQUIRE(host.longest_alternating_run >= 32);
    REQUIRE(pixel(100, 100) == UINT32_C(0x0000AAAA));
    REQUIRE(pixel(128, 100) == UINT32_C(0x00FFFFFF));

    /* A held Fire cannot restart; release, then press it again for a clean round. */
    REQUIRE(run_frame(&functions, true, NULL));
    REQUIRE(pixel(100, 100) == UINT32_C(0x0000AAAA));
    host.buttons = 0;
    REQUIRE(run_frame(&functions, true, NULL));
    host.buttons = (uint16_t)(1u << 4);
    REQUIRE(run_frame(&functions, true, NULL));
    host.buttons = 0;
    REQUIRE(run_frame(&functions, true, NULL));
    REQUIRE(scene_is_start());

    /* Cold reset replaces the route; its first frame and audio cadence match baseline. */
    functions.reset();
    reset_audio_pattern();
    REQUIRE(run_frame(&functions, true, NULL));
    REQUIRE(memcmp(baseline, host.pixels, sizeof(baseline)) == 0);

    /* Controls supplied on the wrong frontend port cannot dock the guest. */
    host.answer_port_zero = false;
    host.buttons = (uint16_t)((1u << 1) | (1u << 2));
    for (unsigned frame = 0; frame < 37; ++frame) {
        REQUIRE(run_frame(&functions, true, NULL));
    }
    REQUIRE(scene_is_start());
    host.answer_port_zero = true;

    functions.unload_game();
    REQUIRE(functions.load_game(&valid));
    reset_audio_pattern();
    host.buttons = 0;
    REQUIRE(run_frame(&functions, true, NULL));
    REQUIRE(memcmp(baseline, host.pixels, sizeof(baseline)) == 0);
    functions.unload_game();
    functions.deinit();
    REQUIRE(dlclose(module) == 0);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s MODULE CARTRIDGE\n", argv[0]);
        return 2;
    }
    if (!run_test(argv[1], argv[2])) return 1;
    puts("libretro_preview: passed independent callback, lifecycle, media, A/V, and reset checks");
    return 0;
}
