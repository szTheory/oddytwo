#define _XOPEN_SOURCE 700

#include "../src/libretro/libretro.h"

#include <dlfcn.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { width = 360, height = 243, audio_capacity = 2000, sample_repeats = 12 };

#define REQUIRE(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "libretro stock failed at line %d: %s\n", __LINE__, #condition); \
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
    unsigned poll_calls;
    unsigned input_calls;
    unsigned expected_input_calls;
    unsigned input_bad;
    int16_t audio[audio_capacity * 2];
    size_t audio_frames;
    size_t batch_calls;
    unsigned callback_bad;
    char system_directory[PATH_MAX];
    bool answer_system_directory;
    unsigned system_directory_calls;
    unsigned environment_calls;
} host_state;

static host_state host = {.accept_pixel_format = true,
                          .answer_system_directory = true,
                          .expected_input_calls = 5};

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
    ++host.environment_calls;
    switch (command) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = frontend_log;
        return true;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        ++host.system_directory_calls;
        if (!host.answer_system_directory) return false;
        *(const char **)data = host.system_directory;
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

static void video_refresh(const void *data, unsigned actual_width,
                          unsigned actual_height, size_t pitch)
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
        frames > audio_capacity - host.audio_frames) {
        ++host.callback_bad;
        return 0;
    }
    memcpy(host.audio + host.audio_frames * 2, data, frames * 2 * sizeof(int16_t));
    host.audio_frames += frames;
    return frames;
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
    return 0;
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

static void install_run_callbacks(api *functions)
{
    functions->set_video(video_refresh);
    functions->set_input_poll(input_poll);
    functions->set_input_state(input_state);
    functions->set_audio(NULL);
    functions->set_audio_batch(audio_batch);
}

static int fixture_path(char *path, size_t capacity, const char *directory,
                        const char *name)
{
    const int written = snprintf(path, capacity, "%s/%s", directory, name);
    return written >= 0 && (size_t)written < capacity;
}

static int run_test(const char *module_path, const char *fixture_dir,
                    const char *docking_path)
{
    REQUIRE(fixture_dir != NULL && fixture_dir[0] != '\0');
    REQUIRE(docking_path != NULL && docking_path[0] != '\0');
    const int copied = snprintf(host.system_directory, sizeof(host.system_directory),
                                "%s", fixture_dir);
    REQUIRE(copied >= 0 && (size_t)copied < sizeof(host.system_directory));

    uint8_t cartridge[2048];
    char cartridge_path[PATH_MAX];
    REQUIRE(fixture_path(cartridge_path, sizeof(cartridge_path), fixture_dir,
                         "stock-cartridge.bin"));
    REQUIRE(read_exact(cartridge_path, cartridge, sizeof(cartridge)));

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

    struct retro_game_info game = {
        .path = "stock-cartridge.bin",
        .data = cartridge,
        .size = sizeof(cartridge)
    };
    REQUIRE(functions.load_game(&game));
    install_run_callbacks(&functions);
    reset_observation();
    functions.run();
    REQUIRE(host.video_calls == 1);
    REQUIRE(host.poll_calls == 1);
    REQUIRE(host.input_calls == host.expected_input_calls);
    REQUIRE(host.input_bad == 0 && host.callback_bad == 0);
    REQUIRE(host.audio_frames == 780);
    REQUIRE(host.shutdown_calls == 0);

    functions.unload_game();
    functions.deinit();
    REQUIRE(dlclose(module) == 0);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: %s MODULE FIXTURE_DIR DOCKING_BEACON_CART\n", argv[0]);
        return 2;
    }
    if (!run_test(argv[1], argv[2], argv[3])) return 1;
    puts("libretro_stock: passed stock discovery, digest routing and first-frame checks");
    return 0;
}
