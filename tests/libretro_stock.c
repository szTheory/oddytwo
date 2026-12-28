#define _XOPEN_SOURCE 700

#include "../src/libretro/libretro.h"

#include <dlfcn.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(__APPLE__)
/* macOS hides mkdtemp under a strict _XOPEN_SOURCE level. The CTest target
   builds only on Linux; this keeps host-side syntax checks clean. */
extern char *mkdtemp(char *);
#endif

enum { width = 360, height = 243, audio_capacity = 2000, sample_repeats = 12 };
enum { descriptor_capacity = 16 };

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
    unsigned keyboard_calls;
    unsigned port0_calls;
    unsigned port1_calls;
    uint8_t keyboard_rows[8];
    uint16_t buttons[2];
    unsigned input_bad;
    int16_t audio[audio_capacity * 2];
    size_t audio_frames;
    size_t batch_calls;
    unsigned callback_bad;
    char system_directory[PATH_MAX];
    bool answer_system_directory;
    bool null_system_directory;
    unsigned system_directory_calls;
    unsigned environment_calls;
    struct retro_input_descriptor descriptors[descriptor_capacity];
    size_t descriptor_count;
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
        *(const char **)data =
            host.null_system_directory ? NULL : host.system_directory;
        return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        host.pixel_format = *(enum retro_pixel_format *)data;
        ++host.pixel_calls;
        return host.accept_pixel_format;
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS: {
        const struct retro_input_descriptor *entry = data;
        host.descriptor_count = 0;
        while (host.descriptor_count < descriptor_capacity &&
               entry->description != NULL) {
            host.descriptors[host.descriptor_count++] = *entry++;
        }
        return true;
    }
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

typedef struct test_contact {
    unsigned key;
    uint8_t row;
    uint8_t mask;
} test_contact;

/* Mirrors the core's key_contacts order so the fake frontend can prove the
   stock route polls all 46 contacts by their printed label. */
static const test_contact test_contacts[] = {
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

_Static_assert(sizeof(test_contacts) / sizeof(test_contacts[0]) == 46,
               "the fake keyboard must accept all 46 mapped contacts");

static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
    /* Port 0 is asked for Start after its five controller buttons. Port 1 is
       never asked for it, so a port-1 Start query counts as bad input. */
    static const unsigned expected_ids[6] = {
        RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_RIGHT,
        RETRO_DEVICE_ID_JOYPAD_DOWN, RETRO_DEVICE_ID_JOYPAD_LEFT,
        RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_START
    };
    ++host.input_calls;
    if (device == RETRO_DEVICE_KEYBOARD) {
        const unsigned query = host.keyboard_calls++;
        const test_contact *contact = &test_contacts[query % 46];
        if (port != 0 || index != 0 || id != contact->key) {
            ++host.input_bad;
            return 0;
        }
        return (host.keyboard_rows[contact->row] & contact->mask) != 0 ? 1 : 0;
    }
    if (device == RETRO_DEVICE_JOYPAD) {
        if (port > 1 || index != 0) {
            ++host.input_bad;
            return 0;
        }
        const unsigned query =
            port == 0 ? host.port0_calls++ : host.port1_calls++;
        const unsigned button = query % (port == 0 ? 6u : 5u);
        if (id != expected_ids[button]) {
            ++host.input_bad;
            return 0;
        }
        return (host.buttons[port] & (uint16_t)(1u << button)) != 0 ? 1 : 0;
    }
    ++host.input_bad;
    return 0;
}

static void reset_observation(void)
{
    host.video_calls = 0;
    host.poll_calls = 0;
    host.input_calls = 0;
    host.keyboard_calls = 0;
    host.port0_calls = 0;
    host.port1_calls = 0;
    host.audio_frames = 0;
    host.batch_calls = 0;
    host.input_bad = 0;
    host.callback_bad = 0;
}

typedef struct region {
    unsigned x;
    unsigned y;
    unsigned width;
    unsigned height;
} region;

enum { region_max_pixels = 20 * 8 };

typedef struct region_snapshot {
    uint32_t pixels[region_max_pixels];
} region_snapshot;

/* Sprite 0 carries keyboard row 1, sprite 1 joystick port 0 and sprite 2
   joystick port 1. Each sprite sits at a fixed Y with the same X, so a small
   window around it shows one input class and nothing else. */
static const region keyboard_region = {24, 38, 20, 8};
static const region port0_region = {24, 78, 20, 8};
static const region port1_region = {24, 118, 20, 8};

static int capture_region(const region *window, region_snapshot *snapshot)
{
    REQUIRE(window->width * window->height <= region_max_pixels);
    REQUIRE(window->x + window->width <= width);
    REQUIRE(window->y + window->height <= height);
    for (unsigned row = 0; row < window->height; ++row) {
        memcpy(snapshot->pixels + row * window->width,
               host.pixels + (window->y + row) * width + window->x,
               window->width * sizeof(uint32_t));
    }
    return 1;
}

static int region_unchanged(const region *window,
                            const region_snapshot *snapshot)
{
    REQUIRE(window->width * window->height <= region_max_pixels);
    for (unsigned row = 0; row < window->height; ++row) {
        if (memcmp(snapshot->pixels + row * window->width,
                   host.pixels + (window->y + row) * width + window->x,
                   window->width * sizeof(uint32_t)) != 0) {
            return 0;
        }
    }
    return 1;
}

static int run_stock_frame(api *functions, unsigned expected_calls)
{
    host.expected_input_calls = expected_calls;
    reset_observation();
    functions->run();
    REQUIRE(host.video_calls == 1);
    REQUIRE(host.poll_calls == 1);
    REQUIRE(host.input_calls == expected_calls);
    REQUIRE(host.input_bad == 0 && host.callback_bad == 0);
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

static int fixture_path(char *path, size_t capacity, const char *directory,
                        const char *name)
{
    const int written = snprintf(path, capacity, "%s/%s", directory, name);
    return written >= 0 && (size_t)written < capacity;
}

static int write_exact(const char *path, const uint8_t *data, size_t size)
{
    FILE *file = fopen(path, "wb");
    REQUIRE(file != NULL);
    const size_t written = fwrite(data, 1, size, file);
    const int closed = fclose(file);
    REQUIRE(written == size && closed == 0);
    return 1;
}

static int stage_bytes(const char *directory, const char *name,
                       const uint8_t *data, size_t size)
{
    char path[PATH_MAX];
    REQUIRE(fixture_path(path, sizeof(path), directory, name));
    return write_exact(path, data, size);
}

static void remove_staged(const char *directory)
{
    static const char *const names[] = {
        "o2rom.bin", "charset_i8244.bin", "stock-cartridge.bin",
        "trap-cartridge.bin"
    };
    char path[PATH_MAX];
    for (size_t index = 0; index < sizeof(names) / sizeof(names[0]); ++index) {
        if (fixture_path(path, sizeof(path), directory, names[index])) {
            (void)remove(path);
        }
    }
    (void)rmdir(directory);
}

static int make_temp_directory(char *path, size_t capacity)
{
    const char *base = getenv("TMPDIR");
    if (base == NULL || base[0] == '\0') base = "/tmp";
    const int written =
        snprintf(path, capacity, "%s/oddytwo-stock-XXXXXX", base);
    REQUIRE(written >= 0 && (size_t)written < capacity);
    REQUIRE(mkdtemp(path) != NULL);
    return 1;
}

static int set_system_directory(const char *directory)
{
    const int copied = snprintf(host.system_directory,
                                sizeof(host.system_directory), "%s", directory);
    REQUIRE(copied >= 0 && (size_t)copied < sizeof(host.system_directory));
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

static int refuse_with_media(api *functions, const char *label,
                             const uint8_t *bios, size_t bios_size,
                             int have_bios,
                             const uint8_t *charset, size_t charset_size,
                             int have_charset,
                             const uint8_t *cartridge, size_t cartridge_size)
{
    (void)label;
    char directory[PATH_MAX];
    REQUIRE(make_temp_directory(directory, sizeof(directory)));
    if (have_bios != 0) {
        REQUIRE(stage_bytes(directory, "o2rom.bin", bios, bios_size));
    }
    if (have_charset != 0) {
        REQUIRE(stage_bytes(directory, "charset_i8244.bin", charset,
                            charset_size));
    }
    REQUIRE(set_system_directory(directory));
    host.answer_system_directory = true;
    host.null_system_directory = false;
    host.accept_pixel_format = true;
    struct retro_game_info game = {
        .path = "stock-cartridge.bin",
        .data = cartridge,
        .size = cartridge_size
    };
    REQUIRE(expect_refusal(functions, &game));
    remove_staged(directory);
    return 1;
}

static int exercise_first_frame(api *functions, const char *fixture_dir,
                                const uint8_t *cartridge)
{
    REQUIRE(set_system_directory(fixture_dir));
    host.answer_system_directory = true;
    host.null_system_directory = false;
    host.accept_pixel_format = true;
    struct retro_game_info game = {
        .path = "stock-cartridge.bin",
        .data = cartridge,
        .size = 2048
    };
    REQUIRE(functions->load_game(&game));
    install_run_callbacks(functions);
    reset_observation();
    host.expected_input_calls = 57;
    functions->run();
    REQUIRE(host.video_calls == 1);
    REQUIRE(host.poll_calls == 1);
    REQUIRE(host.input_calls == host.expected_input_calls);
    REQUIRE(host.keyboard_calls == 46);
    REQUIRE(host.port0_calls == 6 && host.port1_calls == 5);
    REQUIRE(host.input_bad == 0 && host.callback_bad == 0);
    REQUIRE(host.audio_frames == 780);
    REQUIRE(host.shutdown_calls == 0);
    functions->unload_game();
    return 1;
}

static int exercise_input_classes(api *functions, const char *fixture_dir,
                                  const uint8_t *cartridge)
{
    REQUIRE(set_system_directory(fixture_dir));
    host.answer_system_directory = true;
    host.null_system_directory = false;
    host.accept_pixel_format = true;
    memset(host.keyboard_rows, 0, sizeof(host.keyboard_rows));
    host.buttons[0] = 0;
    host.buttons[1] = 0;
    struct retro_game_info game = {
        .path = "stock-cartridge.bin",
        .data = cartridge,
        .size = 2048
    };
    REQUIRE(functions->load_game(&game));
    install_run_callbacks(functions);
    const unsigned shutdown_before = host.shutdown_calls;

    /* No set_controller call: both ports default connected. */
    REQUIRE(run_stock_frame(functions, 57));
    REQUIRE(host.keyboard_calls == 46);
    REQUIRE(host.port0_calls == 6);
    REQUIRE(host.port1_calls == 5);
    region_snapshot keyboard_baseline;
    region_snapshot port0_baseline;
    region_snapshot port1_baseline;
    REQUIRE(capture_region(&keyboard_region, &keyboard_baseline));
    REQUIRE(capture_region(&port0_region, &port0_baseline));
    REQUIRE(capture_region(&port1_region, &port1_baseline));

    /* Space is row 1 mask 0x10; only the row-1 region may change. */
    host.keyboard_rows[1] = 0x10;
    REQUIRE(run_stock_frame(functions, 57));
    REQUIRE(!region_unchanged(&keyboard_region, &keyboard_baseline));
    REQUIRE(region_unchanged(&port0_region, &port0_baseline));
    REQUIRE(region_unchanged(&port1_region, &port1_baseline));
    host.keyboard_rows[1] = 0;

    /* Right on port 0 changes only the port-0 region. */
    host.buttons[0] = (uint16_t)(1u << 1);
    REQUIRE(run_stock_frame(functions, 57));
    REQUIRE(!region_unchanged(&port0_region, &port0_baseline));
    REQUIRE(region_unchanged(&keyboard_region, &keyboard_baseline));
    REQUIRE(region_unchanged(&port1_region, &port1_baseline));
    host.buttons[0] = 0;

    /* Up on port 1 changes only the port-1 region. */
    host.buttons[1] = (uint16_t)(1u << 0);
    REQUIRE(run_stock_frame(functions, 57));
    REQUIRE(!region_unchanged(&port1_region, &port1_baseline));
    REQUIRE(region_unchanged(&keyboard_region, &keyboard_baseline));
    REQUIRE(region_unchanged(&port0_region, &port0_baseline));
    host.buttons[1] = 0;

    /* A disconnected port is no longer queried and stops reaching the guest. */
    functions->set_controller(1, RETRO_DEVICE_NONE);
    REQUIRE(run_stock_frame(functions, 52));
    REQUIRE(host.port1_calls == 0);
    REQUIRE(region_unchanged(&port1_region, &port1_baseline));
    host.buttons[1] = (uint16_t)(1u << 0);
    REQUIRE(run_stock_frame(functions, 52));
    REQUIRE(host.port1_calls == 0);
    REQUIRE(region_unchanged(&port1_region, &port1_baseline));
    host.buttons[1] = 0;

    /* Reconnecting restores both port queries and the port-1 region. */
    functions->set_controller(1, RETRO_DEVICE_JOYPAD);
    REQUIRE(run_stock_frame(functions, 57));
    REQUIRE(host.port0_calls == 6 && host.port1_calls == 5);
    host.buttons[1] = (uint16_t)(1u << 0);
    REQUIRE(run_stock_frame(functions, 57));
    REQUIRE(!region_unchanged(&port1_region, &port1_baseline));
    host.buttons[1] = 0;

    /* A disconnected port from a prior session must not leak into the next
       load: unloading restores the documented both-ports-connected default. */
    functions->set_controller(1, RETRO_DEVICE_NONE);
    functions->unload_game();
    REQUIRE(functions->load_game(&game));
    REQUIRE(run_stock_frame(functions, 57));
    REQUIRE(host.port0_calls == 6 && host.port1_calls == 5);

    REQUIRE(host.shutdown_calls == shutdown_before);
    functions->unload_game();
    return 1;
}

/* Pad Start as the fake frontend holds it: the sixth port-0 button. */
static const uint16_t start_button = (uint16_t)(1u << 5);

/* The name the captured list gives a port-0 pad button, or "" if unlisted. */
static const char *pad_description(unsigned id)
{
    for (size_t index = 0; index < host.descriptor_count; ++index) {
        const struct retro_input_descriptor *entry = &host.descriptors[index];
        if (entry->port == 0 && entry->device == RETRO_DEVICE_JOYPAD &&
            entry->index == 0 && entry->id == id) {
            return entry->description;
        }
    }
    return "";
}

static int directions_listed(void)
{
    REQUIRE(strcmp(pad_description(RETRO_DEVICE_ID_JOYPAD_UP), "Up") == 0);
    REQUIRE(strcmp(pad_description(RETRO_DEVICE_ID_JOYPAD_RIGHT), "Right") == 0);
    REQUIRE(strcmp(pad_description(RETRO_DEVICE_ID_JOYPAD_DOWN), "Down") == 0);
    REQUIRE(strcmp(pad_description(RETRO_DEVICE_ID_JOYPAD_LEFT), "Left") == 0);
    return 1;
}

/* The stock fixture copies the row-1 read into sprite 0's attribute, whose
   colour is bits 3-5, so it shows only column parity. The read carries the
   column in bits 5-7. Two RR A after the port read move those three bits into
   the colour, so every column of the row draws differently. The guest's only
   jump is absolute, so shifting the rest of the program is safe. */
static int build_column_probe(const uint8_t *cartridge, uint8_t *probe)
{
    REQUIRE(cartridge[6] == 0x0Au); /* IN A,P2 */
    memcpy(probe, cartridge, 7);
    probe[7] = 0x77u; /* RR A */
    probe[8] = 0x77u;
    memcpy(probe + 9, cartridge + 7, 2048 - 9);
    return 1;
}

/* Two frames let the guest rescan with the new input before the capture. */
static int settle_stock_frame(api *functions, unsigned expected_calls,
                              uint32_t *frame)
{
    REQUIRE(run_stock_frame(functions, expected_calls));
    REQUIRE(run_stock_frame(functions, expected_calls));
    memcpy(frame, host.pixels, sizeof(host.pixels));
    return 1;
}

static int exercise_start(api *functions, const char *fixture_dir,
                          const uint8_t *cartridge)
{
    /* Whole frames are too large for the stack. */
    static uint32_t idle[width * height];
    static uint32_t space[width * height];
    static uint32_t question[width * height];
    static uint32_t frame[width * height];
    static uint8_t probe[2048];

    REQUIRE(build_column_probe(cartridge, probe));
    REQUIRE(set_system_directory(fixture_dir));
    host.answer_system_directory = true;
    host.null_system_directory = false;
    host.accept_pixel_format = true;
    memset(host.keyboard_rows, 0, sizeof(host.keyboard_rows));
    host.buttons[0] = 0;
    host.buttons[1] = 0;
    struct retro_game_info game = {
        .path = "column-probe.bin",
        .data = probe,
        .size = sizeof(probe)
    };
    host.descriptor_count = 0;
    REQUIRE(functions->load_game(&game));
    install_run_callbacks(functions);
    REQUIRE(host.descriptor_count == 6);
    REQUIRE(directions_listed());
    REQUIRE(strcmp(pad_description(RETRO_DEVICE_ID_JOYPAD_B), "Fire") == 0);
    REQUIRE(strcmp(pad_description(RETRO_DEVICE_ID_JOYPAD_START),
                   "SPACE (start game)") == 0);

    region_snapshot port0_idle;
    region_snapshot port1_idle;
    REQUIRE(settle_stock_frame(functions, 57, idle));
    REQUIRE(host.keyboard_calls == 46);
    REQUIRE(host.port0_calls == 6 && host.port1_calls == 5);
    REQUIRE(capture_region(&port0_region, &port0_idle));
    REQUIRE(capture_region(&port1_region, &port1_idle));

    host.keyboard_rows[1] = 0x10; /* SPACE */
    REQUIRE(settle_stock_frame(functions, 57, space));
    REQUIRE(memcmp(space, idle, sizeof(space)) != 0);

    /* '8', '9', '?', 'L' and 'P' each draw differently from SPACE, so the
       probe tells the row-1 columns apart. */
    host.keyboard_rows[1] = 0x20; /* '?' */
    REQUIRE(settle_stock_frame(functions, 57, question));
    REQUIRE(memcmp(question, space, sizeof(space)) != 0);
    static const uint8_t others[] = {0x01, 0x02, 0x40, 0x80};
    for (size_t other = 0; other < sizeof(others); ++other) {
        host.keyboard_rows[1] = others[other];
        REQUIRE(settle_stock_frame(functions, 57, frame));
        REQUIRE(memcmp(frame, space, sizeof(space)) != 0);
    }
    host.keyboard_rows[1] = 0;

    /* Pad Start alone is the SPACE contact and leaves both joysticks alone. */
    host.buttons[0] = start_button;
    REQUIRE(settle_stock_frame(functions, 57, frame));
    REQUIRE(memcmp(frame, space, sizeof(space)) == 0);
    REQUIRE(region_unchanged(&port0_region, &port0_idle));
    REQUIRE(region_unchanged(&port1_region, &port1_idle));

    /* A row reports its highest held column. Start outranks '9' and loses to
       '?', which leaves only the SPACE column for it. */
    host.keyboard_rows[1] = 0x02;
    REQUIRE(settle_stock_frame(functions, 57, frame));
    REQUIRE(memcmp(frame, space, sizeof(space)) == 0);
    host.keyboard_rows[1] = 0x20;
    REQUIRE(settle_stock_frame(functions, 57, frame));
    REQUIRE(memcmp(frame, question, sizeof(question)) == 0);
    host.keyboard_rows[1] = 0;

    host.buttons[0] = 0;
    REQUIRE(settle_stock_frame(functions, 57, frame));
    REQUIRE(memcmp(frame, idle, sizeof(idle)) == 0);

    /* RetroArch reports a physical Enter as RETURN and as pad Start, so a held
       RETURN keeps its own meaning. The probe does not read row 5. Start alone
       comes first, so the idle frame cannot come from a dead Start. */
    host.buttons[0] = start_button;
    REQUIRE(settle_stock_frame(functions, 57, frame));
    REQUIRE(memcmp(frame, space, sizeof(space)) == 0);
    host.keyboard_rows[5] = 0x80; /* RETURN */
    REQUIRE(settle_stock_frame(functions, 57, frame));
    REQUIRE(memcmp(frame, idle, sizeof(idle)) == 0);
    host.keyboard_rows[5] = 0x40; /* CLEAR: no other row-5 key blocks Start */
    REQUIRE(settle_stock_frame(functions, 57, frame));
    REQUIRE(memcmp(frame, space, sizeof(space)) == 0);
    host.keyboard_rows[5] = 0;
    host.buttons[0] = 0;

    /* Only port 0 Start counts. */
    host.buttons[1] = start_button;
    REQUIRE(settle_stock_frame(functions, 57, frame));
    REQUIRE(memcmp(frame, idle, sizeof(idle)) == 0);
    host.buttons[1] = 0;

    /* A disconnected port 0 is not asked for Start; reconnecting restores it. */
    functions->set_controller(0, RETRO_DEVICE_NONE);
    host.buttons[0] = start_button;
    REQUIRE(settle_stock_frame(functions, 51, frame));
    REQUIRE(host.port0_calls == 0);
    REQUIRE(memcmp(frame, idle, sizeof(idle)) == 0);
    functions->set_controller(0, RETRO_DEVICE_JOYPAD);
    REQUIRE(settle_stock_frame(functions, 57, frame));
    REQUIRE(memcmp(frame, space, sizeof(space)) == 0);
    host.buttons[0] = 0;

    functions->unload_game();
    return 1;
}

static int exercise_refusals(api *functions, const uint8_t *bios,
                             const uint8_t *charset, const uint8_t *cartridge)
{
    uint8_t bios_short[1024];
    uint8_t bios_long[1025];
    uint8_t bios_flipped[1024];
    uint8_t charset_short[512];
    uint8_t charset_long[513];
    uint8_t charset_flipped[512];
    uint8_t cart_long[2049];
    memcpy(bios_short, bios, sizeof(bios_short));
    memcpy(bios_long, bios, sizeof(bios_short));
    bios_long[1024] = 0;
    memcpy(bios_flipped, bios, sizeof(bios_flipped));
    bios_flipped[0] ^= 0x01u;
    memcpy(charset_short, charset, sizeof(charset_short));
    memcpy(charset_long, charset, sizeof(charset_short));
    charset_long[512] = 0;
    memcpy(charset_flipped, charset, sizeof(charset_flipped));
    charset_flipped[0] ^= 0x01u;
    memcpy(cart_long, cartridge, 2048);
    cart_long[2048] = 0;

    /* The callback declines the system-directory query. */
    {
        char directory[PATH_MAX];
        REQUIRE(make_temp_directory(directory, sizeof(directory)));
        REQUIRE(stage_bytes(directory, "o2rom.bin", bios, sizeof(bios_short)));
        REQUIRE(stage_bytes(directory, "charset_i8244.bin", charset,
                            sizeof(charset_short)));
        REQUIRE(set_system_directory(directory));
        host.answer_system_directory = false;
        host.null_system_directory = false;
        host.accept_pixel_format = true;
        struct retro_game_info game = {
            .path = "stock-cartridge.bin", .data = cartridge, .size = 2048
        };
        REQUIRE(expect_refusal(functions, &game));
        remove_staged(directory);
        host.answer_system_directory = true;
    }
    /* The callback returns true with a NULL pointer. */
    {
        char directory[PATH_MAX];
        REQUIRE(make_temp_directory(directory, sizeof(directory)));
        REQUIRE(stage_bytes(directory, "o2rom.bin", bios, sizeof(bios_short)));
        REQUIRE(stage_bytes(directory, "charset_i8244.bin", charset,
                            sizeof(charset_short)));
        REQUIRE(set_system_directory(directory));
        host.null_system_directory = true;
        struct retro_game_info game = {
            .path = "stock-cartridge.bin", .data = cartridge, .size = 2048
        };
        REQUIRE(expect_refusal(functions, &game));
        remove_staged(directory);
        host.null_system_directory = false;
    }

    REQUIRE(refuse_with_media(functions, "missing BIOS", NULL, 0, 0,
                              charset, sizeof(charset_short), 1, cartridge,
                              2048));
    REQUIRE(refuse_with_media(functions, "short BIOS", bios_short,
                              sizeof(bios_short) - 1, 1, charset,
                              sizeof(charset_short), 1, cartridge, 2048));
    REQUIRE(refuse_with_media(functions, "long BIOS", bios_long,
                              sizeof(bios_long), 1, charset,
                              sizeof(charset_short), 1, cartridge, 2048));
    REQUIRE(refuse_with_media(functions, "wrong BIOS digest", bios_flipped,
                              sizeof(bios_flipped), 1, charset,
                              sizeof(charset_short), 1, cartridge, 2048));
    REQUIRE(refuse_with_media(functions, "missing charset", bios,
                              sizeof(bios_short), 1, NULL, 0, 0, cartridge,
                              2048));
    REQUIRE(refuse_with_media(functions, "short charset", bios,
                              sizeof(bios_short), 1, charset_short,
                              sizeof(charset_short) - 1, 1, cartridge, 2048));
    REQUIRE(refuse_with_media(functions, "long charset", bios,
                              sizeof(bios_short), 1, charset_long,
                              sizeof(charset_long), 1, cartridge, 2048));
    REQUIRE(refuse_with_media(functions, "wrong charset digest", bios,
                              sizeof(bios_short), 1, charset_flipped,
                              sizeof(charset_flipped), 1, cartridge, 2048));
    REQUIRE(refuse_with_media(functions, "short cartridge", bios,
                              sizeof(bios_short), 1, charset,
                              sizeof(charset_short), 1, cartridge, 2047));
    REQUIRE(refuse_with_media(functions, "long cartridge", bios,
                              sizeof(bios_short), 1, charset,
                              sizeof(charset_short), 1, cart_long,
                              sizeof(cart_long)));
    return 1;
}

static int exercise_null_environment(api *functions, const uint8_t *cartridge)
{
    host.environment_calls = 0;
    const unsigned pixel_calls = host.pixel_calls;
    functions->set_environment(NULL);
    host.last_log[0] = '\0';
    struct retro_game_info game = {
        .path = "stock-cartridge.bin", .data = cartridge, .size = 2048
    };
    REQUIRE(!functions->load_game(&game));
    REQUIRE(host.last_log[0] != '\0');
    REQUIRE(host.environment_calls == 0);
    REQUIRE(host.pixel_calls == pixel_calls);
    functions->set_environment(environment);
    return 1;
}

static int exercise_declined_pixel_format(api *functions,
                                          const char *fixture_dir,
                                          const uint8_t *cartridge)
{
    REQUIRE(set_system_directory(fixture_dir));
    host.answer_system_directory = true;
    host.null_system_directory = false;
    host.accept_pixel_format = false;
    const unsigned pixel_calls = host.pixel_calls;
    host.last_log[0] = '\0';
    struct retro_game_info game = {
        .path = "stock-cartridge.bin", .data = cartridge, .size = 2048
    };
    REQUIRE(!functions->load_game(&game));
    REQUIRE(host.last_log[0] != '\0');
    REQUIRE(host.pixel_calls == pixel_calls + 1);
    host.accept_pixel_format = true;
    REQUIRE(functions->load_game(&game));
    functions->unload_game();
    return 1;
}

static int exercise_routing(api *functions, const uint8_t *docking,
                            const uint8_t *cartridge)
{
    const unsigned system_before = host.system_directory_calls;
    host.answer_system_directory = true;
    host.null_system_directory = false;
    host.accept_pixel_format = true;
    struct retro_game_info docking_game = {
        .path = "docking-beacon.bin", .data = docking, .size = 2048
    };
    host.descriptor_count = 0;
    REQUIRE(functions->load_game(&docking_game));
    install_run_callbacks(functions);
    REQUIRE(host.descriptor_count == 5);
    REQUIRE(directions_listed());
    REQUIRE(strcmp(pad_description(RETRO_DEVICE_ID_JOYPAD_B),
                   "Fire / start another round") == 0);
    REQUIRE(strcmp(pad_description(RETRO_DEVICE_ID_JOYPAD_START), "") == 0);
    reset_observation();
    host.expected_input_calls = 5;
    functions->run();
    REQUIRE(host.video_calls == 1);
    REQUIRE(host.poll_calls == 1);
    REQUIRE(host.input_calls == 5);
    REQUIRE(host.keyboard_calls == 0 && host.port1_calls == 0);
    REQUIRE(host.system_directory_calls == system_before);
    functions->unload_game();

    const unsigned stock_before = host.system_directory_calls;
    struct retro_game_info stock_game = {
        .path = "stock-cartridge.bin", .data = cartridge, .size = 2048
    };
    REQUIRE(functions->load_game(&stock_game));
    REQUIRE(host.system_directory_calls == stock_before + 1);
    functions->unload_game();
    return 1;
}

static int exercise_trap_stop(api *functions, const char *fixture_dir,
                              const uint8_t *trap)
{
    REQUIRE(set_system_directory(fixture_dir));
    host.answer_system_directory = true;
    host.null_system_directory = false;
    host.accept_pixel_format = true;
    struct retro_game_info game = {
        .path = "trap-cartridge.bin", .data = trap, .size = 2048
    };
    REQUIRE(functions->load_game(&game));
    install_run_callbacks(functions);
    reset_observation();
    const unsigned shutdown_before = host.shutdown_calls;
    host.last_log[0] = '\0';
    functions->run();
    REQUIRE(host.shutdown_calls == shutdown_before + 1);
    REQUIRE(host.video_calls == 0);
    REQUIRE(strstr(host.last_log, "unsupported opcode") != NULL);
    functions->run();
    REQUIRE(host.video_calls == 0);
    return 1;
}

/* Audio frames per run follow the guest phase: after a load, runs 1 and 6
   deliver 780 and 792. A reset that restarts the guest therefore gives 780
   where the running session would give 792. */
static int exercise_stock_reset(api *functions, const char *fixture_dir,
                                const uint8_t *cartridge)
{
    static uint32_t first[width * height];
    static uint32_t started[width * height];
    static uint8_t probe[2048];

    REQUIRE(build_column_probe(cartridge, probe));
    REQUIRE(set_system_directory(fixture_dir));
    host.answer_system_directory = true;
    host.null_system_directory = false;
    host.accept_pixel_format = true;
    memset(host.keyboard_rows, 0, sizeof(host.keyboard_rows));
    host.buttons[0] = 0;
    host.buttons[1] = 0;
    struct retro_game_info game = {
        .path = "column-probe.bin",
        .data = probe,
        .size = sizeof(probe)
    };
    const unsigned shutdown_before = host.shutdown_calls;

    /* Control: without a reset the sixth run delivers 792. */
    REQUIRE(functions->load_game(&game));
    install_run_callbacks(functions);
    for (unsigned run = 0; run < 6; ++run) {
        REQUIRE(run_stock_frame(functions, 57));
    }
    REQUIRE(host.audio_frames == 792);
    functions->unload_game();

    REQUIRE(functions->load_game(&game));
    REQUIRE(run_stock_frame(functions, 57));
    REQUIRE(host.audio_frames == 780);
    memcpy(first, host.pixels, sizeof(first));
    REQUIRE(run_stock_frame(functions, 57));
    host.buttons[0] = start_button;
    for (unsigned run = 0; run < 3; ++run) {
        REQUIRE(run_stock_frame(functions, 57));
    }
    memcpy(started, host.pixels, sizeof(started));
    REQUIRE(memcmp(started, first, sizeof(first)) != 0);
    host.buttons[0] = 0;

    const unsigned system_before = host.system_directory_calls;
    host.last_log[0] = '\0';
    functions->reset();
    REQUIRE(run_stock_frame(functions, 57));
    REQUIRE(host.audio_frames == 780);
    REQUIRE(memcmp(host.pixels, first, sizeof(first)) == 0);
    REQUIRE(host.system_directory_calls == system_before);
    REQUIRE(host.last_log[0] == '\0');

    /* Pad Start works again after the reset. */
    host.buttons[0] = start_button;
    REQUIRE(run_stock_frame(functions, 57));
    REQUIRE(run_stock_frame(functions, 57));
    REQUIRE(memcmp(host.pixels, started, sizeof(started)) == 0);
    host.buttons[0] = 0;

    REQUIRE(host.shutdown_calls == shutdown_before);
    functions->unload_game();
    return 1;
}

static int run_test(const char *module_path, const char *fixture_dir,
                    const char *docking_path)
{
    REQUIRE(fixture_dir != NULL && fixture_dir[0] != '\0');
    REQUIRE(docking_path != NULL && docking_path[0] != '\0');

    uint8_t bios[1024];
    uint8_t charset[512];
    uint8_t cartridge[2048];
    uint8_t trap[2048];
    uint8_t docking[2048];
    char path[PATH_MAX];
    REQUIRE(fixture_path(path, sizeof(path), fixture_dir, "o2rom.bin"));
    REQUIRE(read_exact(path, bios, sizeof(bios)));
    REQUIRE(fixture_path(path, sizeof(path), fixture_dir, "charset_i8244.bin"));
    REQUIRE(read_exact(path, charset, sizeof(charset)));
    REQUIRE(fixture_path(path, sizeof(path), fixture_dir, "stock-cartridge.bin"));
    REQUIRE(read_exact(path, cartridge, sizeof(cartridge)));
    REQUIRE(fixture_path(path, sizeof(path), fixture_dir, "trap-cartridge.bin"));
    REQUIRE(read_exact(path, trap, sizeof(trap)));
    REQUIRE(read_exact(docking_path, docking, sizeof(docking)));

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

    REQUIRE(exercise_first_frame(&functions, fixture_dir, cartridge));
    REQUIRE(exercise_input_classes(&functions, fixture_dir, cartridge));
    REQUIRE(exercise_start(&functions, fixture_dir, cartridge));
    reset_observation();
    REQUIRE(exercise_refusals(&functions, bios, charset, cartridge));
    REQUIRE(exercise_null_environment(&functions, cartridge));
    REQUIRE(exercise_declined_pixel_format(&functions, fixture_dir, cartridge));
    REQUIRE(exercise_routing(&functions, docking, cartridge));
    REQUIRE(exercise_trap_stop(&functions, fixture_dir, trap));
    REQUIRE(exercise_stock_reset(&functions, fixture_dir, cartridge));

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
    puts("libretro_stock: passed discovery, refusal, digest routing and first-frame checks");
    return 0;
}
