#include "oddytwo/machine.h"

#include "cpu8048.h"
#include "sha256.h"
#include "vdc8244.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct oddytwo_machine_test_state {
    uint64_t guest_ticks;
    oddytwo_cpu cpu;
    uint8_t external_ram[128];
    uint8_t vdc_sprite_shape_80;
    uint8_t vdc_display_enabled;
    oddytwo_input_state held_input;
    oddytwo_input_event input_queue[ODDYTWO_INPUT_QUEUE_CAPACITY];
    size_t input_head;
    size_t input_count;
    oddytwo_vdc vdc;
} oddytwo_machine_test_state;

void oddytwo_machine_test_seed_guest_ticks(oddytwo_machine *machine, uint64_t ticks);
void oddytwo_machine_test_copy_state(
    const oddytwo_machine *machine,
    oddytwo_machine_test_state *out_state);
void oddytwo_machine_test_input_storage(size_t *event_size,
                                       size_t *ring_payload,
                                       size_t *header_metadata,
                                       size_t *total_input_cost);
int oddytwo_machine_test_seed_av_epoch(oddytwo_machine *machine, uint64_t ticks);
int oddytwo_machine_test_seed_av_service(oddytwo_machine *machine,
                                         uint8_t count,
                                         int pending);
void oddytwo_machine_test_av_storage(size_t *machine_size,
                                     size_t *vdc_size,
                                     size_t *audio_record_size,
                                     size_t *audio_ring_bytes,
                                     size_t *surface_bytes,
                                     size_t *vdc_metadata_bytes,
                                     size_t *machine_extra_bytes);

static const uint8_t shim_image[ODDYTWO_SHIM_BYTES] = {0x84u, 0x00u};
static const uint8_t input_scan_shim[ODDYTWO_SHIM_BYTES] = {
    0x23u, 0xFBu, 0x39u, 0x23u, 0xF8u, 0x3Au, 0x0Au,
    0xB8u, 0x20u, 0xA0u, 0x04u, 0x0Au
};
static const uint8_t cartridge_image[ODDYTWO_CARTRIDGE_BYTES] = {
    0xB8u, 0x20u, 0x23u, 0x5Au, 0xA0u, 0x84u, 0x05u
};

static const char *hello_firmware_path;
static const char *hello_glyphs_path;
static const char *media_contract_paths[3];
static const char *media_contract_digest_hex[3];

static int expect_true(const char *case_name, int condition, const char *message)
{
    if (condition) return 1;
    fprintf(stderr, "%s: %s\n", case_name, message);
    return 0;
}

static int api_av_character_media_and_render(const char *case_name);
static int api_audio_sample_equal(const oddytwo_audio_sample *left,
                                  const oddytwo_audio_sample *right);

#define EXPECT_CLEAN(case_name, condition, message) \
    do { \
        if (!expect_true((case_name), (condition), (message))) { \
            failed = 1; \
            goto cleanup; \
        } \
    } while (0)

static void make_config(oddytwo_machine_config *config,
                        const uint8_t *shim,
                        size_t shim_size,
                        const uint8_t *cartridge,
                        size_t cartridge_size,
                        const uint8_t *shim_label,
                        size_t shim_label_size,
                        const uint8_t *cartridge_label,
                        size_t cartridge_label_size)
{
    memset(config, 0, sizeof(*config));
    config->profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244;
    config->board_id = ODDYTWO_BOARD_UNBANKED_2K;
    config->shim_route_id = ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM;
    config->cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    config->shim.data = shim;
    config->shim.size = shim_size;
    config->cartridge.data = cartridge;
    config->cartridge.size = cartridge_size;
    config->shim_label = shim_label;
    config->shim_label_size = shim_label_size;
    config->cartridge_label = cartridge_label;
    config->cartridge_label_size = cartridge_label_size;
}

static void make_standard_config(oddytwo_machine_config *config,
                                 const uint8_t *shim,
                                 const uint8_t *cartridge)
{
    static const uint8_t shim_label[] = "synthetic shim";
    static const uint8_t cartridge_label[] = "synthetic cartridge";
    make_config(config,
                shim, ODDYTWO_SHIM_BYTES,
                cartridge, ODDYTWO_CARTRIDGE_BYTES,
                shim_label, sizeof(shim_label) - 1u,
                cartridge_label, sizeof(cartridge_label) - 1u);
}

static oddytwo_status copy_identity(const oddytwo_machine *machine,
                                    oddytwo_identity *identity)
{
    size_t capacity = sizeof(*identity);
    memset(identity, 0, sizeof(*identity));
    return oddytwo_machine_copy_identity(machine, identity, &capacity);
}

static int label_equals(const uint8_t *actual,
                        size_t actual_size,
                        const uint8_t *expected,
                        size_t expected_size)
{
    return actual_size == expected_size &&
           (expected_size == 0u || memcmp(actual, expected, expected_size) == 0);
}

static int read_exact_file(const char *path, uint8_t *destination, size_t extent)
{
    if (path == NULL || destination == NULL || extent == 0u) return 0;
    FILE *input = fopen(path, "rb");
    if (input == NULL) return 0;
    int ok = fread(destination, 1u, extent, input) == extent &&
             fgetc(input) == EOF && ferror(input) == 0;
    if (fclose(input) != 0) ok = 0;
    return ok;
}

static int build_hello_focus_cartridge(
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES], int borrow_probe)
{
    static const uint8_t hello_program[] = {
        0xB8u, 0x10u, 0xBBu, 0x4Au, 0xBCu, 0x20u, 0xBDu, 0x1Du,
        0xBEu, 0x0Eu, 0x34u, 0x1Cu, 0x74u, 0xEAu, 0x34u, 0x27u,
        0x84u, 0x18u
    };
    static const uint8_t borrow_program[] = {
        0xB8u, 0x10u, 0xBBu, 0x4Au, 0xBCu, 0xE0u, 0xBDu, 0x0Cu,
        0xBEu, 0x0Eu, 0x34u, 0x1Cu, 0xB9u, 0x55u, 0xBAu, 0x66u,
        0x74u, 0xEAu, 0x84u, 0x1Au
    };
    static const uint8_t reset_vector[] = {0x44u, 0xC3u}; /* JMP 02C3h */
    const uint8_t *program = borrow_probe != 0 ? borrow_program : hello_program;
    size_t program_size = borrow_probe != 0 ? sizeof(borrow_program)
                                             : sizeof(hello_program);
    size_t loop_offset = borrow_probe != 0 ? 26u : 24u;

    memset(cartridge, 0, ODDYTWO_CARTRIDGE_BYTES);
    memcpy(cartridge, reset_vector, sizeof(reset_vector));
    memcpy(&cartridge[8u], program, program_size);
    return cartridge[loop_offset] == 0x84u;
}

static int read_ram_exact(const oddytwo_machine *machine,
                          uint8_t bytes[ODDYTWO_RAM_BYTES])
{
    size_t capacity = ODDYTWO_RAM_BYTES;
    return oddytwo_machine_read_ram(machine, bytes, &capacity) == ODDYTWO_STATUS_OK &&
           capacity == ODDYTWO_RAM_BYTES;
}

static void copy_test_state(const oddytwo_machine *machine,
                            oddytwo_machine_test_state *state)
{
    memset(state, 0, sizeof(*state));
    oddytwo_machine_test_copy_state(machine, state);
}

static int states_equal(const oddytwo_machine_test_state *left,
                        const oddytwo_machine_test_state *right)
{
    return memcmp(left, right, sizeof(*left)) == 0;
}

static int execution_states_equal(const oddytwo_machine_test_state *left,
                                  const oddytwo_machine_test_state *right)
{
    oddytwo_machine_test_state normalized_left = *left;
    oddytwo_machine_test_state normalized_right = *right;
    normalized_left.cpu.bus_context = NULL;
    normalized_right.cpu.bus_context = NULL;
    return states_equal(&normalized_left, &normalized_right);
}

static int enqueue_preserves_state(const char *case_name,
                                   oddytwo_machine *machine,
                                   const oddytwo_input_event *events,
                                   size_t count,
                                   oddytwo_status expected,
                                   const char *message)
{
    oddytwo_machine_test_state before;
    oddytwo_machine_test_state after;
    copy_test_state(machine, &before);
    oddytwo_status actual = oddytwo_machine_enqueue_input(machine, events, count);
    copy_test_state(machine, &after);
    return expect_true(case_name,
                       actual == expected && states_equal(&before, &after),
                       message);
}

static int case_api_null_refusal(void)
{
    const char *case_name = "api_null_refusal";
    int failed = 0;
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result result;
    oddytwo_run_result result_before;
    oddytwo_machine_test_state state_before;
    oddytwo_machine_test_state state_after;
    oddytwo_identity identity;
    oddytwo_identity identity_before;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    uint8_t ram_before[ODDYTWO_RAM_BYTES];
    size_t capacity;

    make_standard_config(&config, shim_image, cartridge_image);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machine) == ODDYTWO_STATUS_OK && machine != NULL,
                 "valid route creation failed");

    memset(&result, 0xA5, sizeof(result));
    result_before = result;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(NULL, 1u, 1u, &result) == ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null machine run must be refused");
    EXPECT_CLEAN(case_name,
                 memcmp(&result, &result_before, sizeof(result)) == 0,
                 "refused null-machine run must leave the caller's result unchanged");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 7u, 128u, &result) == ODDYTWO_STATUS_OK,
                 "valid setup run failed");
    copy_test_state(machine, &state_before);
    memset(&result, 0x6D, sizeof(result));
    result_before = result;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 8u, 1u, NULL) == ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null run result must be refused");
    copy_test_state(machine, &state_after);
    EXPECT_CLEAN(case_name,
                 states_equal(&state_before, &state_after),
                 "null result refusal must not change machine state");
    EXPECT_CLEAN(case_name,
                 memcmp(&result, &result_before, sizeof(result)) == 0,
                 "null result refusal must not change a caller result object");

    memset(ram, 0xA9, sizeof(ram));
    memcpy(ram_before, ram, sizeof(ram));
    capacity = 23u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_ram(NULL, ram, &capacity) == ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null machine RAM read must be refused");
    EXPECT_CLEAN(case_name,
                 capacity == 23u && memcmp(ram, ram_before, sizeof(ram)) == 0,
                 "null machine RAM refusal must preserve capacity and destination");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_ram(machine, ram, NULL) == ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null RAM capacity must be refused");

    memset(&identity, 0xB4, sizeof(identity));
    identity_before = identity;
    capacity = sizeof(identity);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_identity(NULL, &identity, &capacity) ==
                     ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null machine identity copy must be refused");
    EXPECT_CLEAN(case_name,
                 capacity == sizeof(identity) &&
                     memcmp(&identity, &identity_before, sizeof(identity)) == 0,
                 "null machine identity refusal must preserve capacity and destination");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_identity(machine, NULL, NULL) == ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null identity output and capacity combination must be refused");

    capacity = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_identity(machine, NULL, &capacity) == ODDYTWO_STATUS_OK &&
                     capacity == sizeof(oddytwo_identity),
                 "null identity output must query the required size");
    capacity = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_ram(machine, NULL, &capacity) == ODDYTWO_STATUS_OK &&
                     capacity == ODDYTWO_RAM_BYTES,
                 "null RAM output must query the required size");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_reset(NULL) == ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null reset must be refused");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(NULL, &config) == ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null machine replacement must be refused");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine, NULL) == ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null replacement config must be refused");

    memset(&result, 0x3C, sizeof(result));
    result_before = result;
    copy_test_state(machine, &state_before);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 6u, 1u, &result) ==
                     ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "past absolute target must be refused");
    copy_test_state(machine, &state_after);
    EXPECT_CLEAN(case_name,
                 states_equal(&state_before, &state_after) &&
                     memcmp(&result, &result_before, sizeof(result)) == 0,
                 "past-target refusal must preserve machine state and caller result");

    oddytwo_machine_destroy(NULL);
    machine = NULL;
cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

static int create_status_is(oddytwo_machine_config *config,
                            oddytwo_status expected,
                            const char *case_name,
                            const char *message)
{
    oddytwo_machine *machine = (oddytwo_machine *)(uintptr_t)1u;
    oddytwo_status status = oddytwo_machine_create(config, &machine);
    if (status == ODDYTWO_STATUS_OK && machine != NULL) oddytwo_machine_destroy(machine);
    return expect_true(case_name, status == expected && machine == NULL, message);
}

static int case_media_extent_refusal(void)
{
    const char *case_name = "media_extent_refusal";
    int failed = 0;
    static const uint8_t tiny[1] = {0x7Eu};
    static const size_t shim_sizes[] = {
        0u, 1u, ODDYTWO_SHIM_BYTES - 1u, ODDYTWO_SHIM_BYTES,
        ODDYTWO_SHIM_BYTES + 1u, SIZE_MAX
    };
    static const size_t cartridge_sizes[] = {
        0u, 1u, ODDYTWO_CARTRIDGE_BYTES - 1u, ODDYTWO_CARTRIDGE_BYTES,
        ODDYTWO_CARTRIDGE_BYTES + 1u, SIZE_MAX
    };
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;

    for (size_t i = 0u; i < sizeof(shim_sizes) / sizeof(shim_sizes[0]); ++i) {
        size_t size = shim_sizes[i];
        const uint8_t *data = size == ODDYTWO_SHIM_BYTES ? shim_image : tiny;
        make_config(&config, data, size,
                    cartridge_image, ODDYTWO_CARTRIDGE_BYTES,
                    NULL, 0u, NULL, 0u);
        if (size == ODDYTWO_SHIM_BYTES) {
            oddytwo_machine *machine = NULL;
            oddytwo_status status = oddytwo_machine_create(&config, &machine);
            EXPECT_CLEAN(case_name,
                         status == ODDYTWO_STATUS_OK && machine != NULL,
                         "exact 1024-byte shim span must be accepted");
            oddytwo_machine_destroy(machine);
        } else {
            EXPECT_CLEAN(case_name,
                         create_status_is(&config, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                                          "invalid shim extent must be rejected before reading"),
                         "shim extent refusal matrix failed");
        }
    }

    for (size_t i = 0u; i < sizeof(cartridge_sizes) / sizeof(cartridge_sizes[0]); ++i) {
        size_t size = cartridge_sizes[i];
        const uint8_t *data = size == ODDYTWO_CARTRIDGE_BYTES ? cartridge_image : tiny;
        make_config(&config, shim_image, ODDYTWO_SHIM_BYTES,
                    data, size, NULL, 0u, NULL, 0u);
        if (size == ODDYTWO_CARTRIDGE_BYTES) {
            oddytwo_machine *machine = NULL;
            oddytwo_status status = oddytwo_machine_create(&config, &machine);
            EXPECT_CLEAN(case_name,
                         status == ODDYTWO_STATUS_OK && machine != NULL,
                         "exact 2048-byte cartridge span must be accepted");
            oddytwo_machine_destroy(machine);
        } else {
            EXPECT_CLEAN(case_name,
                         create_status_is(&config, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                                          "invalid cartridge extent must be rejected before reading"),
                         "cartridge extent refusal matrix failed");
        }
    }

    make_config(&config, NULL, ODDYTWO_SHIM_BYTES,
                cartridge_image, ODDYTWO_CARTRIDGE_BYTES,
                NULL, 0u, NULL, 0u);
    EXPECT_CLEAN(case_name,
                 create_status_is(&config, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                                  "null exact-size shim pointer must be refused"),
                 "null shim span was not rejected");
    make_config(&config, shim_image, ODDYTWO_SHIM_BYTES,
                NULL, ODDYTWO_CARTRIDGE_BYTES,
                NULL, 0u, NULL, 0u);
    EXPECT_CLEAN(case_name,
                 create_status_is(&config, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                                  "null exact-size cartridge pointer must be refused"),
                 "null cartridge span was not rejected");

    static const uint8_t long_label[ODDYTWO_ID_LABEL_CAPACITY] = {0x41u};
    make_config(&config, shim_image, ODDYTWO_SHIM_BYTES,
                cartridge_image, ODDYTWO_CARTRIDGE_BYTES,
                long_label, sizeof(long_label), NULL, 0u);
    EXPECT_CLEAN(case_name,
                 create_status_is(&config, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                                  "overlength label must be refused before reading its bytes"),
                 "64-byte label was not refused");
    make_config(&config, shim_image, ODDYTWO_SHIM_BYTES,
                cartridge_image, ODDYTWO_CARTRIDGE_BYTES,
                NULL, 1u, NULL, 0u);
    EXPECT_CLEAN(case_name,
                 create_status_is(&config, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                                  "positive label length requires a readable pointer"),
                 "null positive-length label was not refused");

    static const uint8_t max_label[ODDYTWO_ID_LABEL_MAX_BYTES] = {0x5Au};
    make_config(&config, shim_image, ODDYTWO_SHIM_BYTES,
                cartridge_image, ODDYTWO_CARTRIDGE_BYTES,
                max_label, sizeof(max_label), NULL, 0u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machine) == ODDYTWO_STATUS_OK && machine != NULL,
                 "63-byte label and null zero-length label must be accepted");
cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

static int case_unsupported_route_refusal(void)
{
    const char *case_name = "unsupported_route_refusal";
    int failed = 0;
    oddytwo_machine_config config;
    make_standard_config(&config, shim_image, cartridge_image);
    config.profile_id = 99u;

    EXPECT_CLEAN(case_name,
                 create_status_is(&config, ODDYTWO_STATUS_UNSUPPORTED, case_name,
                                  "unknown profile ID must be refused"),
                 "unknown profile was not refused as unsupported");

    make_standard_config(&config, shim_image, cartridge_image);
    config.board_id = 99u;
    EXPECT_CLEAN(case_name,
                 create_status_is(&config, ODDYTWO_STATUS_UNSUPPORTED, case_name,
                                  "unknown board ID must be refused"),
                 "unsupported board ID result was incorrect");
    make_standard_config(&config, shim_image, cartridge_image);
    config.shim_route_id = 99u;
    EXPECT_CLEAN(case_name,
                 create_status_is(&config, ODDYTWO_STATUS_UNSUPPORTED, case_name,
                                  "unknown shim route ID must be refused"),
                 "unsupported shim route ID result was incorrect");
    make_standard_config(&config, shim_image, cartridge_image);
    config.cartridge_route_id = 99u;
    EXPECT_CLEAN(case_name,
                 create_status_is(&config, ODDYTWO_STATUS_UNSUPPORTED, case_name,
                                  "unknown cartridge route ID must be refused"),
                 "unsupported cartridge route ID result was incorrect");

    EXPECT_CLEAN(case_name,
                 ODDYTWO_STATUS_UNSUPPORTED != ODDYTWO_STATUS_INVALID_ARGUMENT &&
                     ODDYTWO_STATUS_UNSUPPORTED != ODDYTWO_STATUS_INVALID_MEDIA &&
                     ODDYTWO_STATUS_UNSUPPORTED != ODDYTWO_STATUS_BUFFER_TOO_SMALL &&
                     ODDYTWO_STATUS_UNSUPPORTED != ODDYTWO_STATUS_NO_DATA,
                 "unsupported, invalid, capacity, and no-data outcomes must be distinct");
    EXPECT_CLEAN(case_name,
                 ODDYTWO_STATUS_NO_DATA != ODDYTWO_STATUS_INVALID_ARGUMENT &&
                     ODDYTWO_STATUS_NO_DATA != ODDYTWO_STATUS_INVALID_MEDIA &&
                     ODDYTWO_STATUS_NO_DATA != ODDYTWO_STATUS_BUFFER_TOO_SMALL,
                 "no-data status must remain distinct even though no A/V API is exposed");
cleanup:
    return failed;
}

static int case_api_media_copy_isolation(void)
{
    const char *case_name = "api_media_copy_isolation";
    int failed = 0;
    oddytwo_machine_config first_config;
    oddytwo_machine_config second_config;
    oddytwo_machine_config replacement_config;
    oddytwo_machine *first = NULL;
    oddytwo_machine *second = NULL;
    oddytwo_run_result run;
    oddytwo_identity identity;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    uint8_t *shim_source = NULL;
    uint8_t *cartridge_source = NULL;
    uint8_t *shim_label_source = NULL;
    uint8_t *cartridge_label_source = NULL;
    uint8_t *replacement_shim = NULL;
    uint8_t *replacement_cartridge = NULL;
    uint8_t *replacement_label = NULL;
    static const uint8_t shared_label[] = {'S', 0x00u, 'H'};

    shim_source = malloc(ODDYTWO_SHIM_BYTES);
    cartridge_source = malloc(ODDYTWO_CARTRIDGE_BYTES);
    shim_label_source = malloc(sizeof(shared_label));
    cartridge_label_source = malloc(sizeof(shared_label));
    EXPECT_CLEAN(case_name,
                 shim_source != NULL && cartridge_source != NULL &&
                     shim_label_source != NULL && cartridge_label_source != NULL,
                 "source allocation failed");
    memcpy(shim_source, shim_image, ODDYTWO_SHIM_BYTES);
    memcpy(cartridge_source, cartridge_image, ODDYTWO_CARTRIDGE_BYTES);
    memcpy(shim_label_source, shared_label, sizeof(shared_label));
    memcpy(cartridge_label_source, shared_label, sizeof(shared_label));
    make_config(&first_config,
                shim_source, ODDYTWO_SHIM_BYTES,
                cartridge_source, ODDYTWO_CARTRIDGE_BYTES,
                shim_label_source, sizeof(shared_label),
                cartridge_label_source, sizeof(shared_label));
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&first_config, &first) == ODDYTWO_STATUS_OK && first != NULL,
                 "first route creation failed");
    memset(shim_source, 0xCC, ODDYTWO_SHIM_BYTES);
    memset(cartridge_source, 0xCC, ODDYTWO_CARTRIDGE_BYTES);
    memset(shim_label_source, 0xCC, sizeof(shared_label));
    memset(cartridge_label_source, 0xCC, sizeof(shared_label));
    free(shim_source);
    free(cartridge_source);
    free(shim_label_source);
    free(cartridge_label_source);
    shim_source = NULL;
    cartridge_source = NULL;
    shim_label_source = NULL;
    cartridge_label_source = NULL;

    make_config(&second_config,
                shim_image, ODDYTWO_SHIM_BYTES,
                cartridge_image, ODDYTWO_CARTRIDGE_BYTES,
                NULL, 0u, NULL, 0u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&second_config, &second) == ODDYTWO_STATUS_OK && second != NULL,
                 "second route with two empty labels must be accepted");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(first, 3u, 128u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 3u,
                 "first interleaved machine run failed");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(second, 7u, 128u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 7u && read_ram_exact(second, ram) && ram[0x20u] == 0x5Au,
                 "second machine did not independently reach its literal result");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(first, 7u, 128u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 4u && read_ram_exact(first, ram) && ram[0x20u] == 0x5Au,
                 "first machine did not use its copied bytes after source mutation and free");
    EXPECT_CLEAN(case_name,
                 copy_identity(first, &identity) == ODDYTWO_STATUS_OK &&
                     identity.shim_route_id == ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM &&
                     identity.cartridge_route_id == ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE &&
                     label_equals(identity.shim_label, identity.shim_label_size,
                                  shared_label, sizeof(shared_label)) &&
                     label_equals(identity.cartridge_label, identity.cartridge_label_size,
                                  shared_label, sizeof(shared_label)),
                 "equal explicit byte labels must remain separately copied with typed route IDs");
    EXPECT_CLEAN(case_name,
                 copy_identity(second, &identity) == ODDYTWO_STATUS_OK &&
                     identity.shim_label_size == 0u && identity.cartridge_label_size == 0u,
                 "zero-length labels must be preserved without scanning for a terminator");

    replacement_shim = malloc(ODDYTWO_SHIM_BYTES);
    replacement_cartridge = malloc(ODDYTWO_CARTRIDGE_BYTES);
    replacement_label = malloc(sizeof(shared_label));
    EXPECT_CLEAN(case_name,
                 replacement_shim != NULL && replacement_cartridge != NULL && replacement_label != NULL,
                 "replacement source allocation failed");
    memcpy(replacement_shim, shim_image, ODDYTWO_SHIM_BYTES);
    memcpy(replacement_cartridge, cartridge_image, ODDYTWO_CARTRIDGE_BYTES);
    replacement_cartridge[3] = 0x6Bu;
    memcpy(replacement_label, shared_label, sizeof(shared_label));
    make_config(&replacement_config,
                replacement_shim, ODDYTWO_SHIM_BYTES,
                replacement_cartridge, ODDYTWO_CARTRIDGE_BYTES,
                replacement_label, sizeof(shared_label),
                replacement_label, sizeof(shared_label));
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(first, &replacement_config) == ODDYTWO_STATUS_OK,
                 "complete alternate route replacement failed");
    memset(replacement_shim, 0xDD, ODDYTWO_SHIM_BYTES);
    memset(replacement_cartridge, 0xDD, ODDYTWO_CARTRIDGE_BYTES);
    memset(replacement_label, 0xDD, sizeof(shared_label));
    free(replacement_shim);
    free(replacement_cartridge);
    free(replacement_label);
    replacement_shim = NULL;
    replacement_cartridge = NULL;
    replacement_label = NULL;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(first, 7u, 128u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 7u && read_ram_exact(first, ram) && ram[0x20u] == 0x6Bu,
                 "replacement must execute its copied 6Bh bytes after source mutation and free");
    EXPECT_CLEAN(case_name,
                 copy_identity(first, &identity) == ODDYTWO_STATUS_OK &&
                     label_equals(identity.shim_label, identity.shim_label_size,
                                  shared_label, sizeof(shared_label)) &&
                     label_equals(identity.cartridge_label, identity.cartridge_label_size,
                                  shared_label, sizeof(shared_label)),
                 "replacement must own both copied byte labels");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(second, 8u, 1u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 1u && read_ram_exact(second, ram) && ram[0x20u] == 0x5Au,
                 "interleaved second instance must retain its original independent route");

cleanup:
    free(replacement_label);
    free(replacement_cartridge);
    free(replacement_shim);
    free(cartridge_label_source);
    free(shim_label_source);
    free(cartridge_source);
    free(shim_source);
    oddytwo_machine_destroy(second);
    oddytwo_machine_destroy(first);
    return failed;
}

static int case_api_replacement_rollback(void)
{
    const char *case_name = "api_replacement_rollback";
    int failed = 0;
    oddytwo_machine_config config;
    oddytwo_machine_config invalid;
    oddytwo_machine *machine = NULL;
    oddytwo_machine *trapped = NULL;
    oddytwo_machine *timer_machine = NULL;
    oddytwo_run_result run;
    oddytwo_machine_test_state before;
    oddytwo_machine_test_state after;
    oddytwo_identity identity_before;
    oddytwo_identity identity_after;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    uint8_t unsupported_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t replacement_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t active_timer_cartridge[ODDYTWO_CARTRIDGE_BYTES] = {
        0x23u, 0xFEu, 0x62u, 0x55u, 0x84u, 0x04u
    };

    make_standard_config(&config, shim_image, cartridge_image);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machine) == ODDYTWO_STATUS_OK && machine != NULL,
                 "initial guest creation failed");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 7u, 128u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 7u && read_ram_exact(machine, ram) && ram[0x20u] == 0x5Au,
                 "real route did not reach tick 7 and RAM[20h]=5Ah");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 8u, 1u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 1u && run.work_units == 1u && run.instructions == 1u,
                 "bounded run did not leave a two-cycle loop instruction in debt");
    copy_test_state(machine, &before);
    EXPECT_CLEAN(case_name,
                 copy_identity(machine, &identity_before) == ODDYTWO_STATUS_OK,
                 "pre-refusal identity copy failed");

    invalid = config;
    invalid.cartridge.size = ODDYTWO_CARTRIDGE_BYTES - 1u;
    invalid.cartridge.data = (const uint8_t *)"x";
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine, &invalid) == ODDYTWO_STATUS_INVALID_MEDIA,
                 "truncated replacement cartridge must be refused");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 states_equal(&before, &after),
                 "refused replacement must preserve ticks, RAM, timer, debt, trap, and CPU state");
    EXPECT_CLEAN(case_name,
                 copy_identity(machine, &identity_after) == ODDYTWO_STATUS_OK &&
                     memcmp(&identity_before, &identity_after, sizeof(identity_before)) == 0,
                 "refused replacement must preserve copied route identity");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 9u, 1u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 1u && run.instructions == 0u &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "old route must resume by consuming its preserved instruction debt");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 10u, 1u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 1u && run.instructions == 1u,
                 "old route must continue dispatching after the refused replacement");
    EXPECT_CLEAN(case_name,
                 read_ram_exact(machine, ram) && ram[0x20u] == 0x5Au,
                 "old guest RAM must remain usable after refusal and resume");

    memcpy(unsupported_cartridge, cartridge_image, sizeof(unsupported_cartridge));
    unsupported_cartridge[0] = 0x06u;
    make_standard_config(&invalid, shim_image, unsupported_cartridge);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&invalid, &trapped) == ODDYTWO_STATUS_OK && trapped != NULL,
                 "unsupported-opcode guest setup failed");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(trapped, 20u, 128u, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE && run.trap_pc == 0x400u,
                 "unsupported-opcode trap setup failed");
    copy_test_state(trapped, &before);
    invalid.cartridge.size = ODDYTWO_CARTRIDGE_BYTES + 1u;
    invalid.cartridge.data = (const uint8_t *)"x";
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(trapped, &invalid) == ODDYTWO_STATUS_INVALID_MEDIA,
                 "oversized replacement of a trapped guest must be refused");
    copy_test_state(trapped, &after);
    EXPECT_CLEAN(case_name,
                 states_equal(&before, &after),
                 "refused replacement must preserve a latched trap exactly");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(trapped, 20u, 128u, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
                     run.guest_ticks == 0u && run.trap_pc == 0x400u && run.trap_opcode == 0x06u,
                 "old trap must remain observable after refusal");

    make_standard_config(&invalid, shim_image, active_timer_cartridge);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&invalid, &timer_machine) == ODDYTWO_STATUS_OK &&
                     timer_machine != NULL,
                 "active timer guest setup failed");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(timer_machine, 8u, 64u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 8u,
                 "timer guest did not start the CPU timer");
    copy_test_state(timer_machine, &before);
    EXPECT_CLEAN(case_name,
                 before.cpu.timer == 0xFEu && before.cpu.timer_running != 0u,
                 "timer rollback probe did not establish a nonzero running timer");
    invalid.cartridge.size = ODDYTWO_CARTRIDGE_BYTES - 1u;
    invalid.cartridge.data = (const uint8_t *)"x";
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(timer_machine, &invalid) ==
                     ODDYTWO_STATUS_INVALID_MEDIA,
                 "replacement refusal with a running timer must be reported");
    copy_test_state(timer_machine, &after);
    EXPECT_CLEAN(case_name,
                 states_equal(&before, &after),
                 "rejected replacement must preserve the nonzero timer and prescaler exactly");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_reset(timer_machine) == ODDYTWO_STATUS_OK,
                 "warm reset of timer probe failed");
    copy_test_state(timer_machine, &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == before.guest_ticks && after.cpu.timer == 0xFEu &&
                     after.cpu.timer_running == 0u && after.cpu.instruction_debt == 0u,
                 "warm reset must preserve the absolute timeline and timer byte while stopping it");
    make_standard_config(&invalid, shim_image, cartridge_image);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(timer_machine, &invalid) == ODDYTWO_STATUS_OK,
                 "valid replacement of the timer route failed");
    copy_test_state(timer_machine, &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == 0u && after.cpu.timer == 0u &&
                     after.cpu.timer_running == 0u,
                 "successful replacement must clear timer state in its new epoch");

    memcpy(replacement_cartridge, cartridge_image, sizeof(replacement_cartridge));
    replacement_cartridge[3] = 0x6Bu;
    make_standard_config(&invalid, shim_image, replacement_cartridge);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine, &invalid) == ODDYTWO_STATUS_OK,
                 "valid replacement must commit after the old route remains usable");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == 0u && after.cpu.pc == 0u && after.cpu.accumulator == 0u &&
                     after.cpu.timer == 0u && after.cpu.instruction_debt == 0u &&
                     after.cpu.trap_latched == 0u,
                 "successful replacement must start a fresh deterministic CPU and time epoch");
    for (size_t i = 0u; i < ODDYTWO_RAM_BYTES; ++i) {
        EXPECT_CLEAN(case_name, after.cpu.ram[i] == 0u,
                     "successful replacement must clear RAM");
    }
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 7u, 128u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 7u && read_ram_exact(machine, ram) && ram[0x20u] == 0x6Bu,
                 "replacement route must produce the alternate literal after a fresh reset");

cleanup:
    oddytwo_machine_destroy(timer_machine);
    oddytwo_machine_destroy(trapped);
    oddytwo_machine_destroy(machine);
    return failed;
}

static int case_api_ram_capacity(void)
{
    const char *case_name = "api_ram_capacity";
    int failed = 0;
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    oddytwo_machine_test_state before;
    oddytwo_machine_test_state after;
    uint8_t expected[ODDYTWO_RAM_BYTES];
    uint8_t output[ODDYTWO_RAM_BYTES + 2u];
    static const size_t short_sizes[] = {0u, ODDYTWO_RAM_BYTES - 1u};

    make_standard_config(&config, shim_image, cartridge_image);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machine) == ODDYTWO_STATUS_OK && machine != NULL,
                 "machine creation failed");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 7u, 128u, &run) == ODDYTWO_STATUS_OK &&
                     read_ram_exact(machine, expected) && expected[0x20u] == 0x5Au,
                 "RAM capacity baseline run failed");
    copy_test_state(machine, &before);

    for (size_t index = 0u; index < sizeof(short_sizes) / sizeof(short_sizes[0]); ++index) {
        memset(output, 0xD3, sizeof(output));
        size_t capacity = short_sizes[index];
        EXPECT_CLEAN(case_name,
                     oddytwo_machine_read_ram(machine, output, &capacity) ==
                         ODDYTWO_STATUS_BUFFER_TOO_SMALL && capacity == ODDYTWO_RAM_BYTES,
                     "zero and 63-byte RAM buffers must report capacity status and required size");
        for (size_t i = 0u; i < sizeof(output); ++i) {
            EXPECT_CLEAN(case_name, output[i] == 0xD3u,
                         "short RAM read must leave the full destination and canary untouched");
        }
        copy_test_state(machine, &after);
        EXPECT_CLEAN(case_name,
                     states_equal(&before, &after),
                     "short RAM read must not change guest state");
    }

    memset(output, 0xD3, sizeof(output));
    size_t capacity = ODDYTWO_RAM_BYTES;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_ram(machine, output, &capacity) == ODDYTWO_STATUS_OK &&
                     capacity == ODDYTWO_RAM_BYTES &&
                     memcmp(output, expected, ODDYTWO_RAM_BYTES) == 0 &&
                     output[ODDYTWO_RAM_BYTES] == 0xD3u && output[ODDYTWO_RAM_BYTES + 1u] == 0xD3u,
                 "exact 64-byte RAM output must succeed and preserve trailing canaries");
    memset(output, 0xE4, sizeof(output));
    capacity = ODDYTWO_RAM_BYTES + 1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_ram(machine, output, &capacity) == ODDYTWO_STATUS_OK &&
                     capacity == ODDYTWO_RAM_BYTES &&
                     memcmp(output, expected, ODDYTWO_RAM_BYTES) == 0 &&
                     output[ODDYTWO_RAM_BYTES] == 0xE4u && output[ODDYTWO_RAM_BYTES + 1u] == 0xE4u,
                 "oversized RAM output must write only 64 bytes");
    capacity = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_ram(machine, NULL, &capacity) == ODDYTWO_STATUS_OK &&
                     capacity == ODDYTWO_RAM_BYTES,
                 "null RAM output must query its required capacity");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 states_equal(&before, &after),
                 "successful and queried RAM reads must not change guest state");
cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

static int case_api_identity_capacity(void)
{
    const char *case_name = "api_identity_capacity";
    int failed = 0;
    static const uint8_t shim_label[] = {'S', 0u, 'H'};
    static const uint8_t cartridge_label[] = {0xC3u, 0xA9u};
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_identity identity;
    oddytwo_machine_test_state before;
    oddytwo_machine_test_state after;
    uint8_t output[sizeof(oddytwo_identity) + 3u];

    make_config(&config, shim_image, ODDYTWO_SHIM_BYTES,
                cartridge_image, ODDYTWO_CARTRIDGE_BYTES,
                shim_label, sizeof(shim_label),
                cartridge_label, sizeof(cartridge_label));
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machine) == ODDYTWO_STATUS_OK && machine != NULL,
                 "byte-label machine creation failed");
    copy_test_state(machine, &before);

    static const size_t capacities[] = {0u, sizeof(oddytwo_identity) - 1u};
    for (size_t index = 0u; index < sizeof(capacities) / sizeof(capacities[0]); ++index) {
        memset(output, 0xE7, sizeof(output));
        size_t capacity = capacities[index];
        EXPECT_CLEAN(case_name,
                     oddytwo_machine_copy_identity(machine, output, &capacity) ==
                         ODDYTWO_STATUS_BUFFER_TOO_SMALL && capacity == sizeof(oddytwo_identity),
                     "zero and short identity buffers must report distinct capacity status");
        for (size_t i = 0u; i < sizeof(output); ++i) {
            EXPECT_CLEAN(case_name, output[i] == 0xE7u,
                         "short identity copy must leave destination and canaries untouched");
        }
    }

    size_t capacity = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_identity(machine, NULL, &capacity) == ODDYTWO_STATUS_OK &&
                     capacity == sizeof(oddytwo_identity),
                 "null identity output must report its required capacity");
    memset(output, 0xD8, sizeof(output));
    capacity = sizeof(oddytwo_identity);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_identity(machine, output, &capacity) == ODDYTWO_STATUS_OK &&
                     capacity == sizeof(oddytwo_identity) &&
                     output[sizeof(oddytwo_identity)] == 0xD8u &&
                     output[sizeof(oddytwo_identity) + 1u] == 0xD8u &&
                     output[sizeof(oddytwo_identity) + 2u] == 0xD8u,
                 "exact identity output must not overrun trailing canaries");
    memcpy(&identity, output, sizeof(identity));
    EXPECT_CLEAN(case_name,
                 identity.profile_id == ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244 &&
                     identity.board_id == ODDYTWO_BOARD_UNBANKED_2K &&
                     identity.shim_route_id == ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM &&
                     identity.cartridge_route_id == ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE &&
                     label_equals(identity.shim_label, identity.shim_label_size,
                                  shim_label, sizeof(shim_label)) &&
                     label_equals(identity.cartridge_label, identity.cartridge_label_size,
                                  cartridge_label, sizeof(cartridge_label)),
                 "identity must preserve explicit label lengths and opaque bytes exactly");

    memset(output, 0xB6, sizeof(output));
    capacity = sizeof(output);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_identity(machine, output, &capacity) == ODDYTWO_STATUS_OK &&
                     capacity == sizeof(oddytwo_identity) &&
                     output[sizeof(oddytwo_identity)] == 0xB6u &&
                     output[sizeof(oddytwo_identity) + 1u] == 0xB6u &&
                     output[sizeof(oddytwo_identity) + 2u] == 0xB6u,
                 "oversized identity output must copy exactly one identity object");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 states_equal(&before, &after),
                 "identity queries and copies must not change guest state");
cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

static int case_api_tick_overflow(void)
{
    const char *case_name = "api_tick_overflow";
    int failed = 0;
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    oddytwo_run_result before_result;
    oddytwo_machine_test_state state;
    oddytwo_machine_test_state before_state;

    make_standard_config(&config, shim_image, cartridge_image);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machine) == ODDYTWO_STATUS_OK && machine != NULL,
                 "machine creation failed");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, UINT64_MAX, 1u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 1u && run.work_units == 1u &&
                     run.stop_reason == ODDYTWO_STOP_WORK_LIMIT,
                 "UINT64_MAX target with one unit of work must advance once without target rounding");

    oddytwo_machine_test_seed_guest_ticks(machine, UINT64_MAX - 2u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, UINT64_MAX - 1u, 1u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 1u && run.work_units == 1u,
                 "one tick below UINT64_MAX must be reachable without wraparound");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, UINT64_MAX, 1u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 1u && run.work_units == 1u &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "UINT64_MAX must be reached exactly without increment overflow");
    copy_test_state(machine, &state);
    EXPECT_CLEAN(case_name,
                 state.guest_ticks == UINT64_MAX,
                 "private seeded-clock observation must remain exactly UINT64_MAX");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, UINT64_MAX, 0u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 0u && run.work_units == 0u &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "equal maximum target must be a no-op even with zero work");
    copy_test_state(machine, &before_state);
    memset(&run, 0x92, sizeof(run));
    before_result = run;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, UINT64_MAX - 1u, 1u, &run) ==
                     ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "target below UINT64_MAX current time must be refused");
    copy_test_state(machine, &state);
    EXPECT_CLEAN(case_name,
                 states_equal(&before_state, &state) &&
                     memcmp(&run, &before_result, sizeof(run)) == 0,
                 "past maximum target refusal must not wrap or mutate state/result");
cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

static int case_api_input_admission(void)
{
    const char *case_name = "api_input_admission";
    int failed = 0;
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_machine *scan_machine = NULL;
    oddytwo_machine *capacity_machine = NULL;
    oddytwo_input_event event;
    oddytwo_input_event invalid_event;
    oddytwo_input_event batch[2];
    oddytwo_input_event equal_batch[2];
    oddytwo_input_event capacity_events[ODDYTWO_INPUT_QUEUE_CAPACITY];
    oddytwo_input_event wrap_events[200];
    oddytwo_input_event append_events[156];
    oddytwo_run_result run;
    oddytwo_machine_test_state state;
    oddytwo_machine_test_state before_state;
    oddytwo_machine_test_state after_state;
    oddytwo_input_state final_equal_state;
    oddytwo_input_state final_capacity_state;
    oddytwo_input_state final_wrap_state;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    size_t event_size = 0u;
    size_t ring_payload = 0u;
    size_t header_metadata = 0u;
    size_t total_input_cost = 0u;

    typedef struct input_event_canary_span {
        uint64_t before;
        oddytwo_input_event event;
        uint64_t after;
    } input_event_canary_span;
    input_event_canary_span canary_span;
    uint8_t canary_bytes_before[sizeof(canary_span)];

    static const uint8_t row_masks[8] = {
        0xFFu, 0xF3u, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x00u, 0x00u
    };

    make_standard_config(&config, shim_image, cartridge_image);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machine) == ODDYTWO_STATUS_OK && machine != NULL,
                 "valid route creation failed");

    EXPECT_CLEAN(case_name,
                 enqueue_preserves_state(case_name, machine, NULL, 0u,
                                         ODDYTWO_STATUS_OK,
                                         "valid null/count-zero batch must be a no-op"),
                 "empty input batch changed machine state");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(NULL, NULL, 0u) == ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null machine must be refused even for an empty batch");
    EXPECT_CLEAN(case_name,
                 enqueue_preserves_state(case_name, machine, NULL, 1u,
                                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                                         "null-positive batch must preserve all state"),
                 "null-positive input batch was not refused atomically");

    memset(&event, 0, sizeof(event));
    event.guest_tick = 8u;
    event.state.keyboard_rows[0] = 0x81u;
    event.state.joystick_ports[1] = 0x1Fu;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine, &event, 1u) == ODDYTWO_STATUS_OK,
                 "valid complete snapshot was refused");
    copy_test_state(machine, &state);
    int snapshot_matches = state.input_count == 1u && state.input_head == 0u &&
                          state.input_queue[0].guest_tick == 8u &&
                          state.input_queue[0].state.keyboard_rows[0] == 0x81u &&
                          state.input_queue[0].state.joystick_ports[1] == 0x1Fu;
    if (!snapshot_matches) {
        fprintf(stderr,
                "%s: expected queued count=1 tick=8 keys=81h joy1=1Fh; got count=%zu tick=%llu keys=%02Xh joy1=%02Xh\n",
                case_name, state.input_count,
                (unsigned long long)state.input_queue[0].guest_tick,
                (unsigned)state.input_queue[0].state.keyboard_rows[0],
                (unsigned)state.input_queue[0].state.joystick_ports[1]);
    }
    EXPECT_CLEAN(case_name,
                 snapshot_matches,
                 "private state snapshot must copy the queued input record");
    memset(&event.state, 0, sizeof(event.state));
    copy_test_state(machine, &state);
    EXPECT_CLEAN(case_name,
                 state.input_count == 1u && state.input_queue[0].guest_tick == 8u &&
                     state.input_queue[0].state.keyboard_rows[0] == 0x81u &&
                     state.input_queue[0].state.joystick_ports[1] == 0x1Fu,
                 "mutating caller storage must not change the copied event");

    memset(&canary_span, 0xA7, sizeof(canary_span));
    memset(&canary_span.event, 0, sizeof(canary_span.event));
    canary_span.before = UINT64_C(0x1122334455667788);
    canary_span.after = UINT64_C(0x8877665544332211);
    canary_span.event.guest_tick = 9u;
    memcpy(canary_bytes_before, &canary_span, sizeof(canary_span));
    copy_test_state(machine, &before_state);
    oddytwo_status oversized_status = oddytwo_machine_enqueue_input(
        machine, &canary_span.event, ODDYTWO_INPUT_QUEUE_CAPACITY + 1u);
    copy_test_state(machine, &after_state);
    EXPECT_CLEAN(case_name,
                 oversized_status == ODDYTWO_STATUS_INVALID_ARGUMENT &&
                     memcmp(&canary_span, canary_bytes_before, sizeof(canary_span)) == 0 &&
                     states_equal(&before_state, &after_state),
                 "count 257 must refuse before reading and preserve the valid event object, canaries, and machine");

    for (size_t row = 0u; row < 8u; ++row) {
        for (size_t bit = 0u; bit < 8u; ++bit) {
            uint8_t mask = (uint8_t)(1u << bit);
            if ((row_masks[row] & mask) != 0u) continue;
            memset(&invalid_event, 0, sizeof(invalid_event));
            invalid_event.guest_tick = 9u;
            invalid_event.state.keyboard_rows[row] = mask;
            EXPECT_CLEAN(case_name,
                         enqueue_preserves_state(case_name, machine, &invalid_event, 1u,
                                                 ODDYTWO_STATUS_INVALID_ARGUMENT,
                                                 "reserved keyboard bit must preserve complete machine state"),
                         "reserved keyboard bit was not refused atomically");
        }
    }
    for (size_t port = 0u; port < 2u; ++port) {
        for (size_t bit = 5u; bit < 8u; ++bit) {
            memset(&invalid_event, 0, sizeof(invalid_event));
            invalid_event.guest_tick = 9u;
            invalid_event.state.joystick_ports[port] = (uint8_t)(1u << bit);
            EXPECT_CLEAN(case_name,
                         enqueue_preserves_state(case_name, machine, &invalid_event, 1u,
                                                 ODDYTWO_STATUS_INVALID_ARGUMENT,
                                                 "reserved joystick bit must preserve complete machine state"),
                         "reserved joystick bit was not refused atomically");
        }
    }

    memset(batch, 0, sizeof(batch));
    batch[0].guest_tick = 9u;
    batch[0].state.keyboard_rows[2] = 0x01u;
    batch[1].guest_tick = 10u;
    batch[1].state.keyboard_rows[1] = 0x04u;
    EXPECT_CLEAN(case_name,
                 enqueue_preserves_state(case_name, machine, batch, 2u,
                                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                                         "invalid suffix must preserve the complete existing queue and machine"),
                 "valid prefix from an invalid suffix batch leaked into the queue");

    memset(&invalid_event, 0, sizeof(invalid_event));
    invalid_event.guest_tick = 7u;
    EXPECT_CLEAN(case_name,
                 enqueue_preserves_state(case_name, machine, &invalid_event, 1u,
                                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                                         "timestamp before the queued tail must preserve all state"),
                 "timestamp before queue tail was accepted");
    memset(batch, 0, sizeof(batch));
    batch[0].guest_tick = 9u;
    batch[0].state.keyboard_rows[0] = 0x02u;
    batch[1].guest_tick = 8u;
    batch[1].state.keyboard_rows[0] = 0x04u;
    EXPECT_CLEAN(case_name,
                 enqueue_preserves_state(case_name, machine, batch, 2u,
                                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                                         "decreasing batch timestamps must preserve all state"),
                 "decreasing batch timestamps were accepted");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 8u, 128u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 8u && run.work_units == 8u &&
                     run.applied_input_events == 1u,
                 "event at target tick must apply after eight CPU ticks");
    copy_test_state(machine, &state);
    EXPECT_CLEAN(case_name,
                 state.input_count == 0u && state.held_input.keyboard_rows[0] == 0x81u &&
                     state.held_input.joystick_ports[1] == 0x1Fu,
                 "due snapshot must replace the held electrical state");

    memset(equal_batch, 0, sizeof(equal_batch));
    equal_batch[0].guest_tick = 8u;
    equal_batch[0].state.keyboard_rows[0] = 0x01u;
    equal_batch[0].state.joystick_ports[0] = ODDYTWO_JOYSTICK_UP;
    equal_batch[1].guest_tick = 8u;
    equal_batch[1].state.keyboard_rows[0] = 0x02u;
    equal_batch[1].state.joystick_ports[0] = ODDYTWO_JOYSTICK_DOWN;
    memset(&event, 0, sizeof(event));
    event.guest_tick = 8u;
    event.state.keyboard_rows[0] = 0x80u;
    event.state.joystick_ports[0] = ODDYTWO_JOYSTICK_FIRE;
    event.state.joystick_ports[1] = 0x1Fu;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine, equal_batch, 2u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_enqueue_input(machine, &event, 1u) == ODDYTWO_STATUS_OK,
                 "equal-current timestamps must be accepted in FIFO order across batches");
    copy_test_state(machine, &state);
    EXPECT_CLEAN(case_name,
                 state.input_count == 3u &&
                     state.input_queue[state.input_head].state.keyboard_rows[0] == 0x01u &&
                     state.input_queue[(state.input_head + 1u) % ODDYTWO_INPUT_QUEUE_CAPACITY]
                             .state.keyboard_rows[0] == 0x02u &&
                     state.input_queue[(state.input_head + 2u) % ODDYTWO_INPUT_QUEUE_CAPACITY]
                             .state.keyboard_rows[0] == 0x80u,
                 "equal-tick snapshots must retain FIFO order");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 8u, 0u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 0u && run.work_units == 0u &&
                     run.applied_input_events == 3u,
                 "target-now zero-work call must apply all due snapshots without CPU work");
    copy_test_state(machine, &state);
    final_equal_state = event.state;
    EXPECT_CLEAN(case_name,
                 state.input_count == 0u &&
                     memcmp(&state.held_input, &final_equal_state, sizeof(final_equal_state)) == 0,
                 "last equal-tick snapshot must replace all earlier held input fields");

    memset(&event, 0, sizeof(event));
    event.guest_tick = 10u;
    event.state.keyboard_rows[4] = 0x20u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine, &event, 1u) == ODDYTWO_STATUS_OK,
                 "future input after target-now must be accepted");
    memset(&invalid_event, 0, sizeof(invalid_event));
    invalid_event.guest_tick = 9u;
    EXPECT_CLEAN(case_name,
                 enqueue_preserves_state(case_name, machine, &invalid_event, 1u,
                                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                                         "timestamp before future queue tail must preserve all state"),
                 "timestamp below queued tail was accepted");
    memset(batch, 0, sizeof(batch));
    batch[0].guest_tick = 11u;
    batch[0].state.keyboard_rows[0] = 0x08u;
    batch[1].guest_tick = 12u;
    batch[1].state.keyboard_rows[1] = 0x04u;
    EXPECT_CLEAN(case_name,
                 enqueue_preserves_state(case_name, machine, batch, 2u,
                                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                                         "invalid suffix after a pending tail must preserve all state"),
                 "invalid suffix behind a pending event changed the queue");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 9u, 1u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 1u && run.applied_input_events == 0u,
                 "future event must remain pending while guest advances to tick 9");
    memset(&invalid_event, 0, sizeof(invalid_event));
    invalid_event.guest_tick = 8u;
    EXPECT_CLEAN(case_name,
                 enqueue_preserves_state(case_name, machine, &invalid_event, 1u,
                                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                                         "event earlier than machine time must preserve all state"),
                 "late event was accepted after advancing guest time");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 10u, 1u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 1u && run.applied_input_events == 1u,
                 "event at target tick must apply before returning");

    make_config(&config, input_scan_shim, ODDYTWO_SHIM_BYTES,
                cartridge_image, ODDYTWO_CARTRIDGE_BYTES,
                (const uint8_t *)"input scan", sizeof("input scan") - 1u,
                (const uint8_t *)"input cart", sizeof("input cart") - 1u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &scan_machine) == ODDYTWO_STATUS_OK &&
                     scan_machine != NULL,
                 "input scan route creation failed");
    memset(batch, 0, sizeof(batch));
    batch[0].guest_tick = 8u;
    batch[0].state.keyboard_rows[0] = 0x01u;
    batch[1].guest_tick = 9u;
    batch[1].state.keyboard_rows[1] = 0x04u;
    copy_test_state(scan_machine, &before_state);
    oddytwo_status suffix_status = oddytwo_machine_enqueue_input(scan_machine, batch, 2u);
    copy_test_state(scan_machine, &after_state);
    EXPECT_CLEAN(case_name,
                 suffix_status == ODDYTWO_STATUS_INVALID_ARGUMENT &&
                     states_equal(&before_state, &after_state),
                 "invalid suffix must not commit its valid key prefix");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(scan_machine, 13u, 128u, &run) == ODDYTWO_STATUS_OK &&
                     run.applied_input_events == 0u && read_ram_exact(scan_machine, ram) &&
                     ram[0x20u] == 0xF8u,
                 "guest continuation after refused suffix must observe the released-key literal");

    make_standard_config(&config, shim_image, cartridge_image);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &capacity_machine) == ODDYTWO_STATUS_OK &&
                     capacity_machine != NULL,
                 "queue capacity route creation failed");
    memset(capacity_events, 0, sizeof(capacity_events));
    for (size_t index = 0u; index < ODDYTWO_INPUT_QUEUE_CAPACITY; ++index) {
        capacity_events[index].guest_tick = 0u;
        capacity_events[index].state.keyboard_rows[0] = (uint8_t)index;
        capacity_events[index].state.joystick_ports[0] = (uint8_t)(index & 0x1Fu);
        capacity_events[index].state.joystick_ports[1] = (uint8_t)((index * 3u + 1u) & 0x1Fu);
    }
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(capacity_machine, capacity_events,
                                               ODDYTWO_INPUT_QUEUE_CAPACITY) == ODDYTWO_STATUS_OK,
                 "exactly 256 valid input snapshots must be admitted");
    copy_test_state(capacity_machine, &state);
    EXPECT_CLEAN(case_name,
                 state.input_count == ODDYTWO_INPUT_QUEUE_CAPACITY &&
                     state.input_queue[ODDYTWO_INPUT_QUEUE_CAPACITY - 1u].state.keyboard_rows[0] == 0xFFu,
                 "exact-capacity batch must retain all 256 records");
    memset(&capacity_events[ODDYTWO_INPUT_QUEUE_CAPACITY - 1u].state, 0,
           sizeof(capacity_events[ODDYTWO_INPUT_QUEUE_CAPACITY - 1u].state));
    memset(&event, 0, sizeof(event));
    event.guest_tick = 0u;
    event.state.keyboard_rows[0] = 0x42u;
    EXPECT_CLEAN(case_name,
                 enqueue_preserves_state(case_name, capacity_machine, &event, 1u,
                                         ODDYTWO_STATUS_INPUT_QUEUE_FULL,
                                         "full queue refusal must preserve all 256 records and machine state"),
                 "one event beyond capacity must report INPUT_QUEUE_FULL");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(capacity_machine, 0u, 0u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 0u && run.work_units == 0u &&
                     run.applied_input_events == ODDYTWO_INPUT_QUEUE_CAPACITY,
                 "zero-work current-boundary drain must apply all 256 queued events");
    copy_test_state(capacity_machine, &state);
    final_capacity_state = capacity_events[ODDYTWO_INPUT_QUEUE_CAPACITY - 1u].state;
    final_capacity_state.keyboard_rows[0] = 0xFFu;
    final_capacity_state.joystick_ports[0] = 0x1Fu;
    final_capacity_state.joystick_ports[1] = 0x1Eu;
    EXPECT_CLEAN(case_name,
                 state.input_count == 0u &&
                     memcmp(&state.held_input, &final_capacity_state, sizeof(final_capacity_state)) == 0,
                 "full batch must preserve its original final snapshot after caller mutation");

    memset(wrap_events, 0, sizeof(wrap_events));
    for (size_t index = 0u; index < sizeof(wrap_events) / sizeof(wrap_events[0]); ++index) {
        wrap_events[index].guest_tick = (uint64_t)(index + 1u);
        wrap_events[index].state.keyboard_rows[0] = (uint8_t)index;
        wrap_events[index].state.joystick_ports[0] = (uint8_t)(index & 0x1Fu);
    }
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(capacity_machine, wrap_events,
                                               sizeof(wrap_events) / sizeof(wrap_events[0])) ==
                         ODDYTWO_STATUS_OK,
                 "initial lifetime batch for ring-wrap test was refused");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(capacity_machine, 100u, 100u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 100u && run.work_units == 100u &&
                     run.applied_input_events == 100u,
                 "draining a prefix must advance the ring head through tick 100");
    memset(append_events, 0, sizeof(append_events));
    for (size_t index = 0u; index < sizeof(append_events) / sizeof(append_events[0]); ++index) {
        append_events[index].guest_tick = (uint64_t)(201u + index);
        append_events[index].state.keyboard_rows[0] = (uint8_t)(0xA0u | (index & 0x1Fu));
        append_events[index].state.joystick_ports[1] = (uint8_t)(index & 0x1Fu);
    }
    append_events[sizeof(append_events) / sizeof(append_events[0]) - 1u].state.joystick_ports[1] =
        ODDYTWO_JOYSTICK_FIRE;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(capacity_machine, append_events,
                                               sizeof(append_events) / sizeof(append_events[0])) ==
                         ODDYTWO_STATUS_OK,
                 "append after draining a prefix must wrap the physical queue tail");
    copy_test_state(capacity_machine, &state);
    EXPECT_CLEAN(case_name,
                 state.input_head == 100u && state.input_count == ODDYTWO_INPUT_QUEUE_CAPACITY,
                 "wrapped queue must contain 256 logical records starting at physical slot 100");
    memset(&append_events[sizeof(append_events) / sizeof(append_events[0]) - 1u].state,
           0, sizeof(append_events[0].state));
    memset(&invalid_event, 0, sizeof(invalid_event));
    invalid_event.guest_tick = 356u;
    EXPECT_CLEAN(case_name,
                 enqueue_preserves_state(case_name, capacity_machine, &invalid_event, 1u,
                                         ODDYTWO_STATUS_INPUT_QUEUE_FULL,
                                         "wrapped full queue refusal must preserve ring contents"),
                 "wrapped full queue did not reject its next event");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(capacity_machine, 356u, 256u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 256u && run.work_units == 256u &&
                     run.applied_input_events == ODDYTWO_INPUT_QUEUE_CAPACITY,
                 "wrapped queue must drain all records after more than 256 lifetime admissions");
    copy_test_state(capacity_machine, &state);
    final_wrap_state = append_events[sizeof(append_events) / sizeof(append_events[0]) - 1u].state;
    final_wrap_state.keyboard_rows[0] = 0xBBu;
    final_wrap_state.joystick_ports[1] = ODDYTWO_JOYSTICK_FIRE;
    EXPECT_CLEAN(case_name,
                 state.input_count == 0u && state.input_head == 100u &&
                     memcmp(&state.held_input, &final_wrap_state, sizeof(final_wrap_state)) == 0,
                 "wrapped drain must preserve the original copied final state");

    oddytwo_machine_test_input_storage(&event_size, &ring_payload,
                                       &header_metadata, &total_input_cost);
    EXPECT_CLEAN(case_name,
                 ring_payload == ODDYTWO_INPUT_QUEUE_CAPACITY * event_size &&
                     total_input_cost == ring_payload + header_metadata,
                 "measured queue payload, header metadata, and total must agree");
    printf("input storage: event=%zu bytes ring_payload=%zu bytes header_metadata=%zu bytes total=%zu bytes\n",
           event_size, ring_payload, header_metadata, total_input_cost);
cleanup:
    oddytwo_machine_destroy(capacity_machine);
    oddytwo_machine_destroy(scan_machine);
    oddytwo_machine_destroy(machine);
    return failed;
}

typedef struct accumulated_run {
    uint64_t guest_ticks;
    uint64_t work_units;
    uint64_t instructions;
    uint32_t applied_input_events;
} accumulated_run;

static void build_schedule_shim(uint8_t shim[ODDYTWO_SHIM_BYTES],
                                uint8_t p1_latch,
                                const uint8_t *selectors,
                                const uint8_t *read_bus,
                                size_t sample_count,
                                int append_trap)
{
    size_t cursor = 0u;
    memset(shim, 0, ODDYTWO_SHIM_BYTES);
    shim[cursor++] = 0x23u;
    shim[cursor++] = p1_latch;
    shim[cursor++] = 0x39u;
    for (size_t index = 0u; index < sample_count; ++index) {
        shim[cursor++] = 0x23u;
        shim[cursor++] = (uint8_t)(0xF8u | selectors[index]);
        shim[cursor++] = 0x3Au;
        shim[cursor++] = read_bus[index] != 0u ? 0x08u : 0x0Au;
        shim[cursor++] = 0xB8u;
        shim[cursor++] = (uint8_t)(0x20u + index);
        shim[cursor++] = 0xA0u;
    }
    if (append_trap != 0) shim[cursor] = 0x06u;
}

static void set_schedule_event(oddytwo_input_event *event,
                               uint64_t tick,
                               const oddytwo_input_state *state)
{
    memset(event, 0, sizeof(*event));
    event->guest_tick = tick;
    if (state != NULL) event->state = *state;
}

typedef struct console_lifecycle_program {
    uint8_t bytes[256];
    size_t byte_count;
    uint64_t cycles;
    uint64_t display_on_tick;
    uint64_t display_off_tick;
    uint64_t display_unselected_tick;
    uint64_t partial_setup_tick;
    uint64_t setup_complete_tick;
    uint64_t observer_cycles;
    uint16_t unsupported_pc;
    size_t branch_operand_index;
    int overflow;
} console_lifecycle_program;

static void lifecycle_emit_one(console_lifecycle_program *program,
                               uint8_t opcode,
                               uint8_t machine_cycles)
{
    if (program->byte_count >= sizeof(program->bytes)) {
        program->overflow = 1;
        return;
    }
    program->bytes[program->byte_count++] = opcode;
    program->cycles += machine_cycles;
}

static void lifecycle_emit_immediate(console_lifecycle_program *program,
                                     uint8_t opcode,
                                     uint8_t immediate,
                                     uint8_t machine_cycles)
{
    if (program->byte_count + 2u > sizeof(program->bytes)) {
        program->overflow = 1;
        return;
    }
    program->bytes[program->byte_count++] = opcode;
    program->bytes[program->byte_count++] = immediate;
    program->cycles += machine_cycles;
}

static void lifecycle_emit_raw(console_lifecycle_program *program, uint8_t value)
{
    if (program->byte_count >= sizeof(program->bytes)) {
        program->overflow = 1;
        return;
    }
    program->bytes[program->byte_count++] = value;
}

static void lifecycle_set_accumulator(console_lifecycle_program *program,
                                      uint8_t value)
{
    lifecycle_emit_immediate(program, 0x23u, value, 2u); /* MOV A,#data */
}

static void lifecycle_set_p1(console_lifecycle_program *program, uint8_t value)
{
    lifecycle_set_accumulator(program, value);
    lifecycle_emit_one(program, 0x39u, 2u); /* OUTL P1,A */
}

static void lifecycle_set_p2(console_lifecycle_program *program, uint8_t value)
{
    lifecycle_set_accumulator(program, value);
    lifecycle_emit_one(program, 0x3Au, 2u); /* OUTL P2,A */
}

static void lifecycle_set_r0(console_lifecycle_program *program, uint8_t value)
{
    lifecycle_emit_immediate(program, 0xB8u, value, 2u); /* MOV R0,#data */
}

static void lifecycle_write_r0(console_lifecycle_program *program)
{
    lifecycle_emit_one(program, 0x90u, 2u); /* MOVX @R0,A */
}

static void lifecycle_read_r0(console_lifecycle_program *program)
{
    lifecycle_emit_one(program, 0x80u, 2u); /* MOVX A,@R0 */
}

static void lifecycle_store_accumulator(console_lifecycle_program *program,
                                        uint8_t internal_address)
{
    lifecycle_set_r0(program, internal_address);
    lifecycle_emit_one(program, 0xA0u, 1u); /* MOV @R0,A */
}

static void lifecycle_write_r0_literal(console_lifecycle_program *program,
                                       uint8_t p1,
                                       uint8_t address,
                                       uint8_t value)
{
    lifecycle_set_p1(program, p1);
    lifecycle_set_accumulator(program, value);
    lifecycle_set_r0(program, address);
    lifecycle_write_r0(program);
}

static void lifecycle_read_r0_to_internal(console_lifecycle_program *program,
                                          uint8_t p1,
                                          uint8_t address,
                                          uint8_t internal_address)
{
    lifecycle_set_p1(program, p1);
    lifecycle_set_r0(program, address);
    lifecycle_read_r0(program);
    lifecycle_store_accumulator(program, internal_address);
}

static void lifecycle_append_observer(console_lifecycle_program *program,
                                     int append_loop)
{
    uint64_t start_cycles = program->cycles;
    uint8_t observer_address = (uint8_t)(0x07u + program->byte_count);
    if (program->byte_count > (size_t)(UINT8_MAX - 0x07u)) program->overflow = 1;

    lifecycle_read_r0_to_internal(program, 0xAFu, 0x6Au, 0x20u);
    lifecycle_read_r0_to_internal(program, 0xB7u, 0x80u, 0x21u);
    lifecycle_read_r0_to_internal(program, 0xB7u, 0xA0u, 0x24u);
    lifecycle_set_p1(program, 0xFBu);
    lifecycle_set_p2(program, 0xF8u);
    lifecycle_emit_one(program, 0x0Au, 2u); /* IN A,P2 */
    lifecycle_store_accumulator(program, 0x22u);
    lifecycle_set_accumulator(program, 0x11u);
    lifecycle_set_accumulator(program, 0x22u);
    lifecycle_set_accumulator(program, 0x33u);
    lifecycle_set_accumulator(program, 0x44u);
    lifecycle_set_p1(program, 0xFBu);
    lifecycle_set_p2(program, 0xF8u);
    lifecycle_emit_one(program, 0x0Au, 2u); /* IN A,P2 */
    lifecycle_store_accumulator(program, 0x23u);

    program->observer_cycles = program->cycles - start_cycles;
    if (append_loop != 0) {
        lifecycle_emit_immediate(program, 0x04u, observer_address, 2u);
    }
}

static void build_console_lifecycle_program(console_lifecycle_program *program,
                                            uint8_t ram_seed,
                                            uint8_t vdc_seed)
{
    memset(program, 0, sizeof(*program));

    lifecycle_set_r0(program, 0x2Fu);
    lifecycle_emit_one(program, 0xF0u, 1u); /* MOV A,@R0 */
    program->branch_operand_index = program->byte_count + 1u;
    lifecycle_emit_immediate(program, 0x96u, 0u, 2u); /* JNZ read-only observer */

    lifecycle_set_p1(program, 0xB7u);
    lifecycle_set_r0(program, 0xA0u);
    lifecycle_set_accumulator(program, 0x20u);
    lifecycle_write_r0(program);
    program->display_on_tick = 9u + program->cycles;

    lifecycle_set_accumulator(program, 0xDFu);
    lifecycle_write_r0(program);
    lifecycle_set_accumulator(program, 0x1Fu);
    lifecycle_write_r0(program);
    program->display_off_tick = 9u + program->cycles;

    lifecycle_set_p1(program, 0xFFu);
    lifecycle_set_accumulator(program, 0x20u);
    lifecycle_set_r0(program, 0xA0u);
    lifecycle_write_r0(program);
    program->display_unselected_tick = 9u + program->cycles;

    lifecycle_set_p1(program, 0xB7u);
    lifecycle_set_accumulator(program, 0x20u);
    lifecycle_set_r0(program, 0xA0u);
    lifecycle_write_r0(program);
    lifecycle_set_accumulator(program, 0xDFu);
    lifecycle_write_r0(program);
    lifecycle_set_r0(program, 0x80u);
    lifecycle_set_accumulator(program, vdc_seed);
    lifecycle_write_r0(program);
    lifecycle_set_r0(program, 0xA0u);
    lifecycle_set_accumulator(program, 0x20u);
    lifecycle_write_r0(program);

    lifecycle_write_r0_literal(program, 0xAFu, 0x6Au, ram_seed);
    lifecycle_set_p2(program, 0x00u);
    uint64_t cycles_before_marker = program->cycles;
    lifecycle_set_accumulator(program, 0x01u);
    program->partial_setup_tick = 9u + cycles_before_marker + 1u;
    lifecycle_set_r0(program, 0x2Fu);
    lifecycle_emit_one(program, 0xA0u, 1u);
    program->setup_complete_tick = 9u + program->cycles;
    program->unsupported_pc = (uint16_t)(0x0400u + 0x07u + program->byte_count);
    lifecycle_emit_raw(program, 0x06u); /* deliberate trap after setup */

    if (program->byte_count > (size_t)(UINT8_MAX - 0x07u)) program->overflow = 1;
    uint8_t observer_address = (uint8_t)(0x07u + program->byte_count);
    program->bytes[program->branch_operand_index] = observer_address;
    uint64_t observer_start_cycles = program->cycles;
    lifecycle_append_observer(program, 1);
    if (program->cycles < observer_start_cycles) program->overflow = 1;
}

static int make_console_lifecycle_config(oddytwo_machine_config *config,
                                         uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES],
                                         const console_lifecycle_program *program,
                                         const char *label)
{
    static const uint8_t shim_label[] = "console lifecycle shim";
    if (program->overflow != 0 ||
        program->byte_count > ODDYTWO_CARTRIDGE_BYTES - 7u) return 0;
    memcpy(cartridge, cartridge_image, ODDYTWO_CARTRIDGE_BYTES);
    cartridge[6u] = 0x07u;
    memcpy(&cartridge[7u], program->bytes, program->byte_count);
    make_config(config,
                shim_image, sizeof(shim_image),
                cartridge, ODDYTWO_CARTRIDGE_BYTES,
                shim_label, sizeof(shim_label) - 1u,
                (const uint8_t *)label, strlen(label));
    return 1;
}

static void add_run_totals(accumulated_run *total, const oddytwo_run_result *run)
{
    total->guest_ticks += run->guest_ticks;
    total->work_units += run->work_units;
    total->instructions += run->instructions;
    total->applied_input_events += run->applied_input_events;
}

static int run_partition_targets(const char *case_name,
                                 oddytwo_machine *machine,
                                 const uint64_t *targets,
                                 size_t target_count,
                                 accumulated_run *total)
{
    memset(total, 0, sizeof(*total));
    for (size_t index = 0u; index < target_count; ++index) {
        oddytwo_machine_test_state state;
        oddytwo_run_result boundary;
        oddytwo_run_result run;
        copy_test_state(machine, &state);
        if (!expect_true(case_name, targets[index] > state.guest_ticks,
                         "partition targets must advance monotonically")) {
            return 0;
        }
        if (!expect_true(case_name,
                         oddytwo_machine_run_until(machine, state.guest_ticks, 0u,
                                                   &boundary) == ODDYTWO_STATUS_OK &&
                             boundary.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                             boundary.guest_ticks == 0u && boundary.work_units == 0u &&
                             boundary.instructions == 0u,
                         "zero-work call at the current boundary must not dispatch CPU work")) {
            return 0;
        }
        add_run_totals(total, &boundary);
        uint64_t delta = targets[index] - state.guest_ticks;
        if (!expect_true(case_name,
                         oddytwo_machine_run_until(machine, targets[index], delta,
                                                   &run) == ODDYTWO_STATUS_OK &&
                             run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                             run.guest_ticks == delta && run.work_units == delta,
                         "partition call must stop at its exact target/work tie")) {
            return 0;
        }
        add_run_totals(total, &run);
    }
    return 1;
}

static int case_api_input_schedule(void)
{
    const char *case_name = "api_input_schedule";
    int failed = 0;
    oddytwo_machine *machines[13] = {0};
    oddytwo_machine_config config;
    oddytwo_input_event events[2];
    oddytwo_input_event event;
    oddytwo_input_state state_a;
    oddytwo_input_state state_b;
    oddytwo_input_state released;
    oddytwo_machine_test_state before;
    oddytwo_machine_test_state after;
    oddytwo_machine_test_state other_before;
    oddytwo_machine_test_state other_after;
    oddytwo_run_result run;
    oddytwo_run_result sentinel;
    oddytwo_run_result sentinel_before;
    accumulated_run one_tick_total;
    accumulated_run instruction_total;
    accumulated_run arbitrary_total;
    uint8_t scan_shim[ODDYTWO_SHIM_BYTES];
    uint8_t bus_shim[ODDYTWO_SHIM_BYTES];
    uint8_t trapped_shim[ODDYTWO_SHIM_BYTES];
    uint8_t single_selector[1] = {0u};
    uint8_t single_p2[1] = {0u};
    uint8_t selectors[2] = {0u, 0u};
    uint8_t joystick_selectors[2] = {0u, 1u};
    uint8_t p2_reads[2] = {0u, 0u};
    uint8_t bus_reads[2] = {1u, 1u};
    uint8_t mixed_reads[2] = {0u, 1u};
    uint8_t ram[ODDYTWO_RAM_BYTES];
    uint8_t baseline_ram[ODDYTWO_RAM_BYTES];
    static const uint8_t shim_label[] = "schedule shim";
    static const uint8_t cartridge_label[] = "schedule cartridge";
    static const uint64_t one_tick_targets[24] = {
        1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u,
        13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 24u
    };
    static const uint64_t instruction_targets[14] = {
        2u, 4u, 6u, 8u, 10u, 12u, 13u, 15u, 17u, 19u, 21u, 22u, 23u, 24u
    };
    static const uint64_t arbitrary_targets[6] = {3u, 8u, 9u, 13u, 18u, 24u};

    memset(&released, 0, sizeof(released));
    build_schedule_shim(scan_shim, 0xFBu, single_selector, single_p2, 1u, 0);
    make_config(&config, scan_shim, sizeof(scan_shim), cartridge_image,
                sizeof(cartridge_image), shim_label, sizeof(shim_label) - 1u,
                cartridge_label, sizeof(cartridge_label) - 1u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machines[0]) == ODDYTWO_STATUS_OK,
                 "invalid-run route creation failed");
    memset(&state_a, 0, sizeof(state_a));
    state_a.keyboard_rows[0] = 0x01u;
    oddytwo_machine_test_seed_guest_ticks(machines[0], 1u);
    set_schedule_event(&event, 1u, &state_a);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[0], &event, 1u) == ODDYTWO_STATUS_OK,
                 "due event for refused-call postcondition was not admitted");
    copy_test_state(machines[0], &before);
    memset(&run, 0xA5, sizeof(run));
    sentinel = run;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[0], 0u, 1u, &run) ==
                     ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "past target with a due event must be refused");
    copy_test_state(machines[0], &after);
    EXPECT_CLEAN(case_name,
                 states_equal(&before, &after) && memcmp(&run, &sentinel, sizeof(run)) == 0,
                 "past-target refusal must preserve due queue, machine, and result sentinel");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[0], 1u, 1u, NULL) ==
                     ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null result with a due event must be refused");
    copy_test_state(machines[0], &after);
    EXPECT_CLEAN(case_name,
                 states_equal(&before, &after),
                 "null-result refusal must precede due-event application");
    memset(&run, 0x5A, sizeof(run));
    sentinel = run;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(NULL, 1u, 0u, &run) ==
                     ODDYTWO_STATUS_INVALID_ARGUMENT &&
                     memcmp(&run, &sentinel, sizeof(run)) == 0,
                 "null-machine refusal must leave the caller result untouched");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[0], 1u, 0u, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == 0u && run.work_units == 0u &&
                     run.instructions == 0u && run.applied_input_events == 1u,
                 "valid target-now/work-zero call must apply due input before returning");
    copy_test_state(machines[0], &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == 1u && after.input_count == 0u &&
                     memcmp(&after.held_input, &state_a, sizeof(state_a)) == 0,
                 "target-now application must hold the complete due snapshot without advancing CPU");

    build_schedule_shim(scan_shim, 0xFBu, single_selector, single_p2, 1u, 0);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machines[1]) == ODDYTWO_STATUS_OK,
                 "boundary route creation failed");
    set_schedule_event(&event, 0u, &state_a);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[1], &event, 1u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(machines[1], 0u, 0u, &run) == ODDYTWO_STATUS_OK &&
                     run.applied_input_events == 1u && run.guest_ticks == 0u &&
                     run.work_units == 0u && run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "tick-zero snapshot must apply before a target-now zero-work return");
    set_schedule_event(&event, 5u, &released);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[1], &event, 1u) == ODDYTWO_STATUS_OK,
                 "future release snapshot was not admitted");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[1], 3u, 0u, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_WORK_LIMIT && run.guest_ticks == 0u &&
                     run.work_units == 0u && run.applied_input_events == 0u,
                 "future input must remain queued on a work-zero run before its timestamp");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[1], 10u, 4u, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_WORK_LIMIT && run.guest_ticks == 4u &&
                     run.applied_input_events == 0u,
                 "work stop before a future timestamp must not consume that event");
    copy_test_state(machines[1], &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == 4u && after.input_count == 1u &&
                     after.input_queue[after.input_head].guest_tick == 5u,
                 "work-limited run must leave the not-yet-due event queued");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[1], 5u, 1u, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED && run.guest_ticks == 1u &&
                     run.work_units == 1u && run.applied_input_events == 1u,
                 "event at the exact target/work tie must apply before return");

    make_standard_config(&config, shim_image, cartridge_image);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machines[2]) == ODDYTWO_STATUS_OK,
                 "sticky-trap route creation failed");
    uint8_t trap_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memset(trap_cartridge, 0, sizeof(trap_cartridge));
    trap_cartridge[0] = 0x06u;
    make_config(&config, shim_image, sizeof(shim_image), trap_cartridge,
                sizeof(trap_cartridge), shim_label, sizeof(shim_label) - 1u,
                cartridge_label, sizeof(cartridge_label) - 1u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machines[2], &config) == ODDYTWO_STATUS_OK,
                 "unsupported-opcode route setup failed");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[2], 20u, 20u, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE,
                 "unsupported guest opcode must latch a sticky trap");
    copy_test_state(machines[2], &before);
    EXPECT_CLEAN(case_name,
                 before.cpu.trap_latched != 0u && before.guest_ticks == 2u,
                 "JMP-to-cartridge route must trap at its first unsupported opcode");
    set_schedule_event(&event, before.guest_ticks, &state_a);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[2], &event, 1u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(machines[2], before.guest_ticks, 0u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
                     run.applied_input_events == 1u && run.guest_ticks == 0u &&
                     run.work_units == 0u,
                 "due-now input must apply before an existing sticky trap returns");
    copy_test_state(machines[2], &after);
    EXPECT_CLEAN(case_name,
                 after.cpu.trap_latched != 0u && after.input_count == 0u &&
                     memcmp(&after.held_input, &state_a, sizeof(state_a)) == 0,
                 "sticky trap remains while due snapshot is applied");

    build_schedule_shim(bus_shim, 0xFBu, selectors, mixed_reads, 2u, 0);
    make_config(&config, bus_shim, sizeof(bus_shim), cartridge_image,
                sizeof(cartridge_image), shim_label, sizeof(shim_label) - 1u,
                cartridge_label, sizeof(cartridge_label) - 1u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machines[3]) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_create(&config, &machines[4]) == ODDYTWO_STATUS_OK,
                 "equal-timestamp guest routes creation failed");
    memset(&state_a, 0, sizeof(state_a));
    state_a.keyboard_rows[0] = 0x01u;
    memset(&state_b, 0, sizeof(state_b));
    state_b.joystick_ports[0] = ODDYTWO_JOYSTICK_UP;
    set_schedule_event(&events[0], 0u, &state_a);
    set_schedule_event(&events[1], 0u, &state_b);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[3], &events[0], 1u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_enqueue_input(machines[3], &events[1], 1u) == ODDYTWO_STATUS_OK,
                 "equal tick records across batches were refused");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[4], &events[1], 1u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_enqueue_input(machines[4], &events[0], 1u) == ODDYTWO_STATUS_OK,
                 "reverse equal tick records across batches were refused");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[3], 24u, 24u, &run) == ODDYTWO_STATUS_OK &&
                     run.applied_input_events == 2u && read_ram_exact(machines[3], ram) &&
                     ram[0x20u] == 0xF8u && ram[0x21u] == 0xFEu,
                 "last full snapshot must release the key while selecting port0 Up on guest reads");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[4], 24u, 24u, &run) == ODDYTWO_STATUS_OK &&
                     run.applied_input_events == 2u && read_ram_exact(machines[4], ram) &&
                     ram[0x20u] == 0xE8u && ram[0x21u] == 0xFFu,
                 "reverse FIFO order must retain the key while replacing the joystick with released state");

    build_schedule_shim(scan_shim, 0xFBu, selectors, p2_reads, 2u, 0);
    make_config(&config, scan_shim, sizeof(scan_shim), cartridge_image,
                sizeof(cartridge_image), shim_label, sizeof(shim_label) - 1u,
                cartridge_label, sizeof(cartridge_label) - 1u);
    for (size_t index = 5u; index <= 8u; ++index) {
        EXPECT_CLEAN(case_name,
                     oddytwo_machine_create(&config, &machines[index]) == ODDYTWO_STATUS_OK,
                     "partition comparison route creation failed");
        memset(&state_a, 0, sizeof(state_a));
        state_a.keyboard_rows[0] = 0x01u;
        set_schedule_event(&event, 9u, &state_a);
        EXPECT_CLEAN(case_name,
                     oddytwo_machine_enqueue_input(machines[index], &event, 1u) == ODDYTWO_STATUS_OK,
                     "partition comparison event admission failed");
    }
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[5], 24u, 24u, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED && run.guest_ticks == 24u &&
                     run.work_units == 24u && run.applied_input_events == 1u &&
                     read_ram_exact(machines[5], baseline_ram) &&
                     baseline_ram[0x20u] == 0xF8u && baseline_ram[0x21u] == 0xE8u,
                 "whole run must keep the dispatch-at-8 read released and dispatch-at-18 read pressed");
    EXPECT_CLEAN(case_name,
                 run_partition_targets(case_name, machines[6], one_tick_targets,
                                       sizeof(one_tick_targets) / sizeof(one_tick_targets[0]),
                                       &one_tick_total),
                 "one-tick partition sequence failed");
    EXPECT_CLEAN(case_name,
                 run_partition_targets(case_name, machines[7], instruction_targets,
                                       sizeof(instruction_targets) / sizeof(instruction_targets[0]),
                                       &instruction_total),
                 "instruction-boundary partition sequence failed");
    EXPECT_CLEAN(case_name,
                 run_partition_targets(case_name, machines[8], arbitrary_targets,
                                       sizeof(arbitrary_targets) / sizeof(arbitrary_targets[0]),
                                       &arbitrary_total),
                 "arbitrary partition sequence failed");
    EXPECT_CLEAN(case_name,
                 one_tick_total.guest_ticks == run.guest_ticks &&
                     one_tick_total.work_units == run.work_units &&
                     one_tick_total.instructions == run.instructions &&
                     one_tick_total.applied_input_events == run.applied_input_events &&
                     instruction_total.guest_ticks == run.guest_ticks &&
                     instruction_total.work_units == run.work_units &&
                     instruction_total.instructions == run.instructions &&
                     instruction_total.applied_input_events == run.applied_input_events &&
                     arbitrary_total.guest_ticks == run.guest_ticks &&
                     arbitrary_total.work_units == run.work_units &&
                     arbitrary_total.instructions == run.instructions &&
                     arbitrary_total.applied_input_events == run.applied_input_events,
                 "call partitions must preserve accumulated time, work, retired instructions, and event count");
    for (size_t index = 6u; index <= 8u; ++index) {
        EXPECT_CLEAN(case_name,
                     read_ram_exact(machines[index], ram) &&
                         memcmp(ram, baseline_ram, sizeof(ram)) == 0,
                     "partitioned guest RAM must match the whole-run literal snapshot");
        copy_test_state(machines[5], &before);
        copy_test_state(machines[index], &after);
        EXPECT_CLEAN(case_name,
                     before.cpu.bus_context == machines[5] &&
                         after.cpu.bus_context == machines[index] &&
                         execution_states_equal(&before, &after),
                     "partitioned machine execution state must match, ignoring its per-instance callback context");
    }

    oddytwo_machine_test_seed_guest_ticks(machines[1], UINT64_MAX - 1u);
    set_schedule_event(&event, UINT64_MAX - 1u, &state_a);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[1], &event, 1u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(machines[1], UINT64_MAX - 1u, 0u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.applied_input_events == 1u && run.guest_ticks == 0u &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "event at UINT64_MAX-1 must apply without incrementing the seeded epoch");
    set_schedule_event(&event, UINT64_MAX, &released);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[1], &event, 1u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(machines[1], UINT64_MAX, 1u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 1u && run.work_units == 1u &&
                     run.applied_input_events == 1u && run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "one final tick and event at UINT64_MAX must not overflow");
    oddytwo_machine_test_seed_guest_ticks(machines[0], UINT64_MAX);
    set_schedule_event(&event, UINT64_MAX, &state_a);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[0], &event, 1u) == ODDYTWO_STATUS_OK,
                 "equal-maximum timestamp must be admitted at maximum current time");
    copy_test_state(machines[0], &before);
    memset(&run, 0x96, sizeof(run));
    sentinel_before = run;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[0], UINT64_MAX - 1u, 1u, &run) ==
                     ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "past target at maximum time must be refused before consuming its event");
    copy_test_state(machines[0], &after);
    EXPECT_CLEAN(case_name,
                 states_equal(&before, &after) && memcmp(&run, &sentinel_before, sizeof(run)) == 0,
                 "maximum-time past refusal must preserve queue, full state, and caller result");
    set_schedule_event(&event, UINT64_MAX - 1u, &released);
    EXPECT_CLEAN(case_name,
                 enqueue_preserves_state(case_name, machines[0], &event, 1u,
                                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                                         "late maximum-time enqueue must preserve all state"),
                 "late event below maximum guest time was accepted");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[0], UINT64_MAX, 0u, &run) ==
                     ODDYTWO_STATUS_OK && run.applied_input_events == 1u &&
                     run.guest_ticks == 0u && run.work_units == 0u,
                 "equal-maximum due event must apply on a target-now zero-work call");

    build_schedule_shim(scan_shim, 0xFBu, selectors, p2_reads, 2u, 0);
    make_config(&config, scan_shim, sizeof(scan_shim), cartridge_image,
                sizeof(cartridge_image), shim_label, sizeof(shim_label) - 1u,
                cartridge_label, sizeof(cartridge_label) - 1u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machines[9]) == ODDYTWO_STATUS_OK,
                 "replacement/debt route creation failed");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[9], 1u, 1u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 1u,
                 "setup call must stop with one cycle of instruction debt");
    copy_test_state(machines[9], &before);
    EXPECT_CLEAN(case_name,
                 before.cpu.instruction_debt == 1u,
                 "one-tick setup must leave a real partially charged instruction");
    memset(&state_a, 0, sizeof(state_a));
    state_a.keyboard_rows[0] = 0x01u;
    memset(&state_b, 0, sizeof(state_b));
    set_schedule_event(&events[0], 1u, &state_a);
    set_schedule_event(&events[1], 9u, &state_b);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[9], events, 2u) == ODDYTWO_STATUS_OK,
                 "debt continuation input schedule admission failed");
    oddytwo_machine_config invalid_config = config;
    invalid_config.profile_id = 0u;
    copy_test_state(machines[9], &before);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machines[9], &invalid_config) == ODDYTWO_STATUS_UNSUPPORTED,
                 "unsupported route replacement must refuse while debt and schedule are pending");
    copy_test_state(machines[9], &after);
    EXPECT_CLEAN(case_name,
                 states_equal(&before, &after),
                 "refused replacement must preserve debt and full pending input queue");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[9], 24u, 24u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 23u && run.applied_input_events == 2u &&
                     read_ram_exact(machines[9], ram) &&
                     ram[0x20u] == 0xE8u && ram[0x21u] == 0xF8u,
                 "old guest must resume after refusal and sample each due snapshot at dispatch boundaries");
    memset(&state_a, 0, sizeof(state_a));
    state_a.keyboard_rows[0] = 0x01u;
    set_schedule_event(&events[0], 24u, &state_a);
    set_schedule_event(&events[1], 40u, &released);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[9], events, 2u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(machines[9], 24u, 0u, &run) == ODDYTWO_STATUS_OK &&
                     run.applied_input_events == 1u,
                 "replacement setup must hold due key and retain a later release");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machines[9], &config) == ODDYTWO_STATUS_OK,
                 "valid route replacement failed");
    copy_test_state(machines[9], &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == 0u && after.input_count == 0u && after.input_head == 0u &&
                     memcmp(&after.held_input, &released, sizeof(released)) == 0 &&
                     after.cpu.p1_latch == 0xFFu && after.cpu.p2_latch == 0xFFu,
                 "successful replacement must start a fresh epoch with released ports and no schedule");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[9], 14u, 14u, &run) == ODDYTWO_STATUS_OK &&
                     run.applied_input_events == 0u && read_ram_exact(machines[9], ram) &&
                     ram[0x20u] == 0xF8u,
                 "replacement guest must begin with released input and cleared schedule");

    build_schedule_shim(trapped_shim, 0xFBu, selectors, p2_reads, 2u, 1);
    make_config(&config, trapped_shim, sizeof(trapped_shim), cartridge_image,
                sizeof(cartridge_image), shim_label, sizeof(shim_label) - 1u,
                cartridge_label, sizeof(cartridge_label) - 1u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machines[10]) == ODDYTWO_STATUS_OK,
                 "warm-reset route creation failed");
    memset(&state_a, 0, sizeof(state_a));
    state_a.keyboard_rows[0] = 0x01u;
    memset(&state_b, 0, sizeof(state_b));
    set_schedule_event(&events[0], 8u, &state_a);
    set_schedule_event(&events[1], 35u, &state_b);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[10], events, 2u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(machines[10], 80u, 80u, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
                     run.applied_input_events == 1u && read_ram_exact(machines[10], ram) &&
                     ram[0x20u] == 0xE8u && ram[0x21u] == 0xE8u,
                 "trap route must observe held input twice while retaining the later release");
    copy_test_state(machines[10], &before);
    EXPECT_CLEAN(case_name,
                 before.guest_ticks == 22u && before.cpu.trap_latched != 0u &&
                     before.input_count == 1u && before.input_queue[before.input_head].guest_tick == 35u,
                 "sticky guest must retain its queued release at the trap boundary");
    invalid_config = config;
    invalid_config.profile_id = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machines[10], &invalid_config) ==
                     ODDYTWO_STATUS_UNSUPPORTED,
                 "refused replacement with held input, trap, and queue must report unsupported");
    copy_test_state(machines[10], &after);
    EXPECT_CLEAN(case_name,
                 states_equal(&before, &after),
                 "refused trapped replacement must preserve full CPU/input/time state");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_reset(machines[10]) == ODDYTWO_STATUS_OK,
                 "warm reset with held and queued input failed");
    copy_test_state(machines[10], &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == before.guest_ticks && after.input_count == 1u &&
                     after.input_queue[after.input_head].guest_tick == 35u &&
                     memcmp(&after.held_input, &state_a, sizeof(state_a)) == 0 &&
                     after.cpu.trap_latched == 0u && after.cpu.instruction_debt == 0u &&
                     after.cpu.pc == 0u && after.cpu.p1_latch == 0xFFu &&
                     after.cpu.p2_latch == 0xFFu,
                 "warm reset must preserve epoch, held state, and future input while releasing CPU ports");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machines[10], 44u, 44u, &run) == ODDYTWO_STATUS_OK &&
                     run.guest_ticks == 22u && run.applied_input_events == 1u &&
                     read_ram_exact(machines[10], ram) &&
                     ram[0x20u] == 0xE8u && ram[0x21u] == 0xF8u,
                 "guest after warm reset must reprogram selectors and observe preserved press then release");

    build_schedule_shim(scan_shim, 0xFBu, selectors, p2_reads, 2u, 0);
    make_config(&config, scan_shim, sizeof(scan_shim), cartridge_image,
                sizeof(cartridge_image), shim_label, sizeof(shim_label) - 1u,
                cartridge_label, sizeof(cartridge_label) - 1u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machines[11]) == ODDYTWO_STATUS_OK,
                 "interleaved keyboard machine creation failed");
    memset(&state_a, 0, sizeof(state_a));
    state_a.keyboard_rows[0] = 0x01u;
    memset(&state_b, 0, sizeof(state_b));
    set_schedule_event(&events[0], 8u, &state_a);
    set_schedule_event(&events[1], 26u, &released);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[11], events, 2u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(machines[11], 24u, 24u, &run) == ODDYTWO_STATUS_OK &&
                     run.applied_input_events == 1u && read_ram_exact(machines[11], ram) &&
                     ram[0x20u] == 0xE8u && ram[0x21u] == 0xE8u,
                 "keyboard machine must retain its held key and later release independently");
    build_schedule_shim(bus_shim, 0xFBu, joystick_selectors, bus_reads, 2u, 0);
    make_config(&config, bus_shim, sizeof(bus_shim), cartridge_image,
                sizeof(cartridge_image), shim_label, sizeof(shim_label) - 1u,
                cartridge_label, sizeof(cartridge_label) - 1u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machines[12]) == ODDYTWO_STATUS_OK,
                 "interleaved joystick machine creation failed");
    memset(&state_a, 0, sizeof(state_a));
    memset(&state_b, 0, sizeof(state_b));
    state_b.joystick_ports[0] = ODDYTWO_JOYSTICK_UP;
    state_b.joystick_ports[1] = ODDYTWO_JOYSTICK_FIRE;
    set_schedule_event(&events[0], 8u, &state_a);
    set_schedule_event(&events[1], 17u, &state_b);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machines[12], events, 2u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(machines[12], 24u, 24u, &run) == ODDYTWO_STATUS_OK &&
                     run.applied_input_events == 2u && read_ram_exact(machines[12], ram),
                 "joystick machine must record its own independent port schedule");
    if (ram[0x20u] != 0xFFu || ram[0x21u] != 0xEFu) {
        fprintf(stderr, "%s: interleaved BUS RAM was %02Xh/%02Xh, expected FFh/EFh\n",
                case_name, (unsigned)ram[0x20u], (unsigned)ram[0x21u]);
    }
    EXPECT_CLEAN(case_name,
                 ram[0x20u] == 0xFFu && ram[0x21u] == 0xEFu,
                 "guest BUS samples must distinguish port0 release from port1 Fire");
    copy_test_state(machines[12], &other_before);
    memset(&state_a, 0, sizeof(state_a));
    state_a.keyboard_rows[0] = 0x01u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_reset(machines[11]) == ODDYTWO_STATUS_OK,
                 "interleaved keyboard warm reset failed");
    copy_test_state(machines[11], &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == 24u && after.input_count == 1u &&
                     after.input_queue[after.input_head].guest_tick == 26u &&
                     memcmp(&after.held_input, &state_a, sizeof(state_a)) == 0,
                 "interleaved keyboard reset must preserve its own epoch and future release");
    copy_test_state(machines[12], &other_after);
    EXPECT_CLEAN(case_name,
                 states_equal(&other_before, &other_after),
                 "resetting the keyboard machine must not alter the joystick machine");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machines[11], &config) == ODDYTWO_STATUS_OK,
                 "interleaved keyboard route replacement failed");
    copy_test_state(machines[11], &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == 0u && after.input_count == 0u &&
                     memcmp(&after.held_input, &released, sizeof(released)) == 0,
                 "replacement must clear only the selected machine's epoch and input schedule");
    copy_test_state(machines[12], &other_after);
    EXPECT_CLEAN(case_name,
                 states_equal(&other_before, &other_after) && read_ram_exact(machines[12], ram) &&
                     ram[0x20u] == 0xFFu && ram[0x21u] == 0xEFu,
                 "replacing the keyboard machine must preserve joystick state and guest markers");

cleanup:
    for (size_t index = 0u; index < sizeof(machines) / sizeof(machines[0]); ++index) {
        oddytwo_machine_destroy(machines[index]);
    }
    return failed;
}

static int case_api_console_lifecycle(void)
{
    const char *case_name = "api_console_lifecycle";
    int failed = 0;
    oddytwo_machine *machine_a = NULL;
    oddytwo_machine *machine_b = NULL;
    oddytwo_machine_config config_a;
    oddytwo_machine_config config_b;
    oddytwo_machine_config invalid_config;
    oddytwo_machine_config replacement_config;
    console_lifecycle_program program_a;
    console_lifecycle_program program_b;
    console_lifecycle_program read_only_program;
    uint8_t cartridge_a[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t cartridge_b[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t replacement_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    oddytwo_machine_test_state state;
    oddytwo_machine_test_state before;
    oddytwo_machine_test_state after;
    oddytwo_machine_test_state other_before;
    oddytwo_machine_test_state other_after;
    oddytwo_input_state held_a;
    oddytwo_input_state held_b;
    oddytwo_input_state released;
    oddytwo_input_event event;
    oddytwo_input_event invalid_event;
    oddytwo_run_result run;
    oddytwo_run_result run_before;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    oddytwo_identity identity;

    memset(&released, 0, sizeof(released));
    build_console_lifecycle_program(&program_a, 0x5Au, 0xC3u);
    build_console_lifecycle_program(&program_b, 0xA6u, 0x69u);
    EXPECT_CLEAN(case_name,
                 program_a.overflow == 0 && program_b.overflow == 0 &&
                     program_a.observer_cycles == 67u &&
                     program_b.observer_cycles == 67u &&
                     program_a.setup_complete_tick == program_b.setup_complete_tick,
                 "independent lifecycle guest byte/cycle vectors must fit and agree on timing");
    EXPECT_CLEAN(case_name,
                 make_console_lifecycle_config(&config_a, cartridge_a,
                                               &program_a, "console route A") &&
                     make_console_lifecycle_config(&config_b, cartridge_b,
                                                   &program_b, "console route B"),
                 "first-boot and read-only observer guests must fit their copied routes");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config_a, &machine_a) == ODDYTWO_STATUS_OK &&
                     machine_a != NULL &&
                     oddytwo_machine_create(&config_b, &machine_b) == ODDYTWO_STATUS_OK &&
                     machine_b != NULL,
                 "independent console lifecycle machines must be created");

    copy_test_state(machine_a, &state);
    EXPECT_CLEAN(case_name,
                 state.guest_ticks == 0u && state.input_count == 0u &&
                     state.vdc_sprite_shape_80 == 0u && state.vdc_display_enabled == 0u,
                 "creation must start at zero with empty input and zeroed VDC storage");
    for (size_t index = 0u; index < sizeof(state.external_ram); ++index) {
        EXPECT_CLEAN(case_name, state.external_ram[index] == 0u,
                     "creation must zero every external-RAM byte");
    }

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine_a, program_a.display_on_tick,
                                           program_a.display_on_tick, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == program_a.display_on_tick,
                 "display-enable guest must reach its first write boundary");
    copy_test_state(machine_a, &state);
    EXPECT_CLEAN(case_name, state.vdc_display_enabled == 1u,
                 "A0h bit 5 set must enable the modeled display state");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine_a, program_a.display_off_tick,
                                           program_a.display_off_tick, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "display-disable and inert-bit writes must complete");
    copy_test_state(machine_a, &state);
    EXPECT_CLEAN(case_name, state.vdc_display_enabled == 0u,
                 "A0h bit 5 clear must disable display and other bits must be inert");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine_a, program_a.display_unselected_tick,
                                           program_a.display_unselected_tick, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "unselected A0h write policy guest must complete");
    copy_test_state(machine_a, &state);
    EXPECT_CLEAN(case_name, state.vdc_display_enabled == 0u,
                 "unselected A0h writes must not alter the VDC display state");

    oddytwo_status partial_status = oddytwo_machine_run_until(
        machine_a, program_a.partial_setup_tick, program_a.partial_setup_tick, &run);
    if (!(partial_status == ODDYTWO_STATUS_OK &&
          run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
          run.guest_ticks == program_a.partial_setup_tick -
                                 program_a.display_unselected_tick)) {
        fprintf(stderr,
                "%s: partial_setup status=%u target=%llu ticks=%llu stop=%u trap=%03X/%02X expected_delta=%llu\n",
                case_name, (unsigned)partial_status,
                (unsigned long long)program_a.partial_setup_tick,
                (unsigned long long)run.guest_ticks, (unsigned)run.stop_reason,
                (unsigned)run.trap_pc, (unsigned)run.trap_opcode,
                (unsigned long long)(program_a.partial_setup_tick -
                                     program_a.display_unselected_tick));
    }
    EXPECT_CLEAN(case_name,
                 partial_status == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == program_a.partial_setup_tick -
                                            program_a.display_unselected_tick,
                 "guest-seeded stores must be ready at the split immediate instruction");
    copy_test_state(machine_a, &state);
    if (!(state.cpu.instruction_debt == 1u && state.cpu.p1_latch == 0xAFu &&
          state.cpu.p2_latch == 0x00u && state.external_ram[0x6Au] == 0x5Au &&
          state.vdc_sprite_shape_80 == 0xC3u && state.vdc_display_enabled == 1u &&
          state.cpu.ram[0x2Fu] == 0u)) {
        fprintf(stderr,
                "%s: setup_state ticks=%llu debt=%u p1=%02X p2=%02X ram6A=%02X shape=%02X display=%u mark=%02X trap=%u\n",
                case_name, (unsigned long long)state.guest_ticks,
                (unsigned)state.cpu.instruction_debt, (unsigned)state.cpu.p1_latch,
                (unsigned)state.cpu.p2_latch, (unsigned)state.external_ram[0x6Au],
                (unsigned)state.vdc_sprite_shape_80, (unsigned)state.vdc_display_enabled,
                (unsigned)state.cpu.ram[0x2Fu], (unsigned)state.cpu.trap_latched);
    }
    EXPECT_CLEAN(case_name,
                 state.cpu.instruction_debt == 1u &&
                     state.cpu.p1_latch == 0xAFu && state.cpu.p2_latch == 0x00u &&
                     state.external_ram[0x6Au] == 0x5Au &&
                     state.vdc_sprite_shape_80 == 0xC3u &&
                     state.vdc_display_enabled == 1u && state.cpu.ram[0x2Fu] == 0u,
                 "seed guest must establish distinct stores and nonzero debt before refusal tests");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine_b, program_b.partial_setup_tick,
                                           program_b.partial_setup_tick, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "second machine must independently seed different console stores");
    copy_test_state(machine_b, &other_before);
    EXPECT_CLEAN(case_name,
                 other_before.cpu.bus_context == (void *)machine_b &&
                     other_before.external_ram[0x6Au] == 0xA6u &&
                     other_before.vdc_sprite_shape_80 == 0x69u &&
                     other_before.vdc_display_enabled == 1u &&
                     other_before.cpu.instruction_debt == 1u,
                 "second machine must own its distinct device state and callback context");

    memset(&held_a, 0, sizeof(held_a));
    held_a.keyboard_rows[0] = 0x01u;
    set_schedule_event(&event, program_a.partial_setup_tick, &held_a);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine_a, &event, 1u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(machine_a, program_a.partial_setup_tick,
                                               0u, &run) == ODDYTWO_STATUS_OK &&
                     run.applied_input_events == 1u && run.work_units == 0u,
                 "due-now held key must apply without consuming the outstanding CPU debt");
    memset(&held_b, 0, sizeof(held_b));
    held_b.keyboard_rows[0] = 0x80u;
    set_schedule_event(&event, program_b.partial_setup_tick, &held_b);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine_b, &event, 1u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(machine_b, program_b.partial_setup_tick,
                                               0u, &run) == ODDYTWO_STATUS_OK &&
                     run.applied_input_events == 1u,
                 "second machine must hold an independent guest key");

    set_schedule_event(&event, program_a.setup_complete_tick + 65u, &released);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine_a, &event, 1u) == ODDYTWO_STATUS_OK,
                 "future release must be queued before the warm reset");
    set_schedule_event(&event, program_b.setup_complete_tick + 65u, &released);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine_b, &event, 1u) == ODDYTWO_STATUS_OK,
                 "second machine must retain its own future release");
    copy_test_state(machine_b, &other_before);
    EXPECT_CLEAN(case_name,
                 other_before.cpu.bus_context == (void *)machine_b &&
                     other_before.input_count == 1u &&
                     memcmp(&other_before.held_input, &held_b, sizeof(held_b)) == 0 &&
                     other_before.input_queue[other_before.input_head].guest_tick ==
                         program_b.setup_complete_tick + 65u,
                 "interleaved machine snapshot must include its distinct held and queued input");

    copy_test_state(machine_a, &before);
    EXPECT_CLEAN(case_name,
                 before.cpu.bus_context == (void *)machine_a &&
                     before.cpu.instruction_debt == 1u && before.input_count == 1u &&
                     before.input_queue[before.input_head].guest_tick ==
                         program_a.setup_complete_tick + 65u &&
                     memcmp(&before.held_input, &held_a, sizeof(held_a)) == 0,
                 "refusal baseline must include debt, held input, queued release and devices");

    invalid_config = config_a;
    invalid_config.board_id = 0xFFFFu;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine_a, &invalid_config) ==
                     ODDYTWO_STATUS_UNSUPPORTED,
                 "unsupported route replacement must be refused");
    copy_test_state(machine_a, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "refused replacement must preserve every store, input and CPU debt byte");

    memset(&invalid_event, 0, sizeof(invalid_event));
    invalid_event.guest_tick = program_a.partial_setup_tick;
    invalid_event.state.keyboard_rows[6] = 0x01u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine_a, &invalid_event, 1u) ==
                     ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "reserved input bits must be refused during device lifecycle");
    copy_test_state(machine_a, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "invalid input admission must preserve device stores and queued state");

    memset(&run, 0xA5, sizeof(run));
    run_before = run;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine_a, program_a.partial_setup_tick - 1u,
                                           1u, &run) == ODDYTWO_STATUS_INVALID_ARGUMENT &&
                     memcmp(&run, &run_before, sizeof(run)) == 0,
                 "invalid past-target call must preserve its output sentinel");
    copy_test_state(machine_a, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "invalid run must preserve all device, input, debt and epoch state");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine_a, program_a.setup_complete_tick,
                                           program_a.setup_complete_tick, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "old guest must finish the split write and marker after refused operations");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine_a, program_a.setup_complete_tick + 1u,
                                           1u, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
                     run.guest_ticks == 0u && run.trap_pc == program_a.unsupported_pc &&
                     run.trap_opcode == 0x06u,
                 "continued old route must reach its literal trap after refusal");
    copy_test_state(machine_a, &before);
    EXPECT_CLEAN(case_name,
                 before.cpu.trap_latched != 0u && before.input_count == 1u &&
                     before.external_ram[0x6Au] == 0x5Au &&
                     before.vdc_sprite_shape_80 == 0xC3u,
                 "trap refusal baseline must include retained queue and guest-seeded stores");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine_a, &invalid_config) ==
                     ODDYTWO_STATUS_UNSUPPORTED,
                 "replacement of a trapped console guest must be refused");
    copy_test_state(machine_a, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "trapped refusal must preserve the exact device and input snapshot");
    EXPECT_CLEAN(case_name,
                 copy_identity(machine_a, &identity) == ODDYTWO_STATUS_OK &&
                     label_equals(identity.cartridge_label, identity.cartridge_label_size,
                                  (const uint8_t *)"console route A", strlen("console route A")),
                 "refused replacement must preserve the old route identity");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_reset(machine_a) == ODDYTWO_STATUS_OK,
                 "warm reset of the trapped guest must succeed");
    copy_test_state(machine_a, &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == program_a.setup_complete_tick &&
                     after.cpu.trap_latched == 0u && after.cpu.instruction_debt == 0u &&
                     after.cpu.p1_latch == 0xFFu && after.cpu.p2_latch == 0xFFu &&
                     after.cpu.accumulator == 0x01u && after.cpu.ram[0x2Fu] == 0x01u &&
                     after.external_ram[0x6Au] == 0x5Au &&
                     after.vdc_sprite_shape_80 == 0xC3u &&
                     after.vdc_display_enabled == 1u && after.input_count == 1u &&
                     after.input_queue[after.input_head].guest_tick ==
                         program_a.setup_complete_tick + 65u &&
                     memcmp(&after.held_input, &held_a, sizeof(held_a)) == 0,
                 "warm reset must retain epoch, devices and input while releasing CPU latches");

    uint64_t observer_span = 9u + 5u + program_a.observer_cycles;
    EXPECT_CLEAN(case_name, observer_span == 81u,
                 "observer path must retain its independent literal 81-tick budget");
    uint64_t observer_target = program_a.setup_complete_tick + observer_span;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine_a, observer_target,
                                           observer_span, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == observer_span && run.work_units == observer_span &&
                     run.applied_input_events == 1u,
                 "warm-reset branch must reach read-only guest observations and consume release");
    EXPECT_CLEAN(case_name,
                 read_ram_exact(machine_a, ram) && ram[0x20u] == 0x5Au &&
                     ram[0x21u] == 0xC3u && ram[0x22u] == 0xE8u &&
                     ram[0x23u] == 0xF8u && ram[0x24u] == 0x20u &&
                     ram[0x2Fu] == 0x01u,
                 "read-only guest must witness retained RAM/VDC and held/released input literals");
    copy_test_state(machine_a, &after);
    memset(&released, 0, sizeof(released));
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == observer_target && after.input_count == 0u &&
                     memcmp(&after.held_input, &released, sizeof(released)) == 0 &&
                     after.external_ram[0x6Au] == 0x5Au &&
                     after.vdc_sprite_shape_80 == 0xC3u &&
                     after.vdc_display_enabled == 1u &&
                     after.cpu.p1_latch == 0xFBu && after.cpu.p2_latch == 0xF8u,
                 "observer must retain device stores and consume only its scheduled release");

    memset(&held_a, 0, sizeof(held_a));
    held_a.keyboard_rows[0] = 0x02u;
    set_schedule_event(&event, observer_target, &held_a);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine_a, &event, 1u) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(machine_a, observer_target, 0u, &run) ==
                         ODDYTWO_STATUS_OK && run.applied_input_events == 1u,
                 "successful replacement probe must establish a held key");
    memset(&released, 0, sizeof(released));
    set_schedule_event(&event, observer_target + 100u, &released);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine_a, &event, 1u) == ODDYTWO_STATUS_OK,
                 "successful replacement probe must also establish a future queued event");

    memset(&read_only_program, 0, sizeof(read_only_program));
    lifecycle_append_observer(&read_only_program, 0);
    EXPECT_CLEAN(case_name,
                 read_only_program.overflow == 0 && read_only_program.observer_cycles == 67u &&
                     make_console_lifecycle_config(&replacement_config,
                                                   replacement_cartridge,
                                                   &read_only_program,
                                                   "read-only replacement"),
                 "replacement route must be a bounded read-only guest");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine_a, &replacement_config) ==
                     ODDYTWO_STATUS_OK,
                 "valid replacement route must commit");
    copy_test_state(machine_a, &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == 0u && after.input_count == 0u &&
                     after.vdc_sprite_shape_80 == 0u && after.vdc_display_enabled == 0u &&
                     after.cpu.p1_latch == 0xFFu && after.cpu.p2_latch == 0xFFu &&
                     after.cpu.instruction_debt == 0u && after.cpu.trap_latched == 0u &&
                     memcmp(&after.held_input, &released, sizeof(released)) == 0,
                 "successful replacement must begin a zero epoch with empty input and VDC");
    for (size_t index = 0u; index < sizeof(after.external_ram); ++index) {
        EXPECT_CLEAN(case_name, after.external_ram[index] == 0u,
                     "successful replacement must zero every external-RAM byte");
    }
    for (size_t index = 0u; index < ODDYTWO_RAM_BYTES; ++index) {
        EXPECT_CLEAN(case_name, after.cpu.ram[index] == 0u,
                     "successful replacement must zero internal guest RAM");
    }
    EXPECT_CLEAN(case_name,
                 copy_identity(machine_a, &identity) == ODDYTWO_STATUS_OK &&
                     label_equals(identity.cartridge_label, identity.cartridge_label_size,
                                  (const uint8_t *)"read-only replacement",
                                  strlen("read-only replacement")),
                 "successful replacement must commit only the new route identity");

    uint64_t read_only_target = 9u + read_only_program.observer_cycles;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine_a, read_only_target,
                                           read_only_target, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == read_only_target && run.applied_input_events == 0u &&
                     read_ram_exact(machine_a, ram) && ram[0x20u] == 0x00u &&
                     ram[0x21u] == 0x00u && ram[0x22u] == 0xF8u &&
                     ram[0x23u] == 0xF8u && ram[0x24u] == 0x00u,
                 "new read-only guest must observe cleared stores and released input before reseeding");

    copy_test_state(machine_b, &other_after);
    EXPECT_CLEAN(case_name,
                 other_before.cpu.bus_context == (void *)machine_b &&
                     other_after.cpu.bus_context == (void *)machine_b &&
                     states_equal(&other_before, &other_after),
                 "resetting and replacing machine A must not alter machine B's pending state");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine_b, program_b.setup_complete_tick,
                                           program_b.setup_complete_tick, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "machine B's guest must remain usable after machine A replacement");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine_b, program_b.setup_complete_tick + 1u,
                                           1u, &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
                     run.trap_pc == program_b.unsupported_pc,
                 "machine B must retain its own independent trap boundary");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_reset(machine_b) == ODDYTWO_STATUS_OK,
                 "machine B warm reset must succeed independently");
    uint64_t observer_target_b = program_b.setup_complete_tick + 9u + 5u +
                                 program_b.observer_cycles;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine_b, observer_target_b, observer_span,
                                           &run) == ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.applied_input_events == 1u && read_ram_exact(machine_b, ram) &&
                     ram[0x20u] == 0xA6u && ram[0x21u] == 0x69u &&
                     ram[0x22u] == 0x08u && ram[0x23u] == 0xF8u &&
                     ram[0x24u] == 0x20u && ram[0x2Fu] == 0x01u,
                 "machine B guest must observe its own stores and held/released input history");

cleanup:
    oddytwo_machine_destroy(machine_a);
    oddytwo_machine_destroy(machine_b);
    return failed;
}

static int run_api_av_to(const char *case_name, oddytwo_machine *machine,
                         uint64_t target, uint64_t *current)
{
    oddytwo_run_result run;
    uint64_t budget = target - *current;
    if (oddytwo_machine_run_until(machine, target, budget, &run) != ODDYTWO_STATUS_OK ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED ||
        run.guest_ticks != budget || run.work_units != budget) {
        fprintf(stderr,
                "%s: av_run_mismatch target=%llu from=%llu stop=%u ticks=%llu work=%llu\n",
                case_name, (unsigned long long)target, (unsigned long long)*current,
                (unsigned)run.stop_reason, (unsigned long long)run.guest_ticks,
                (unsigned long long)run.work_units);
        return 0;
    }
    *current = target;
    return 1;
}

static int consume_api_av_frame(const char *case_name, oddytwo_machine *machine,
                                uint64_t sequence, uint64_t tick,
                                uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES])
{
    oddytwo_video_frame_info frame;
    memset(&frame, 0, sizeof(frame));
    size_t capacity = ODDYTWO_VIDEO_FRAME_BYTES;
    if (oddytwo_machine_copy_video(machine, pixels, &capacity, &frame) !=
            ODDYTWO_STATUS_OK ||
        capacity != ODDYTWO_VIDEO_FRAME_BYTES || frame.sequence != sequence ||
        frame.completion_guest_tick != tick) {
        fprintf(stderr, "%s: frame_identity_mismatch sequence=%llu tick=%llu capacity=%zu\n",
                case_name, (unsigned long long)frame.sequence,
                (unsigned long long)frame.completion_guest_tick, capacity);
        return 0;
    }
    return 1;
}

static int case_api_av_output(void)
{
    const char *case_name = "api_av_output";
    int failed = 0;
    oddytwo_machine_config config;
    oddytwo_machine_config invalid_config;
    oddytwo_machine *machine = NULL;
    oddytwo_machine_test_state before;
    oddytwo_machine_test_state after;
    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES + 4u];
    uint8_t short_pixels[2];
    oddytwo_video_frame_info frame;
    oddytwo_av_info info;
    uint64_t current = 0u;

    make_standard_config(&config, shim_image, cartridge_image);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machine) == ODDYTWO_STATUS_OK &&
                     machine != NULL,
                 "valid route creation failed");

    memset(&info, 0xA5, sizeof(info));
    oddytwo_av_info info_before = info;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_get_av_info(NULL, &info) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT &&
                     memcmp(&info, &info_before, sizeof(info)) == 0,
                 "null machine must preserve metadata output");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_get_av_info(machine, NULL) ==
                     ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null required metadata output must be refused");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_get_av_info(machine, &info) == ODDYTWO_STATUS_OK &&
                     info.width == 360u && info.height == 243u &&
                     info.stride_bytes == 360u && info.crop_x == 0u && info.crop_y == 0u &&
                     info.video_frame_bytes == 87480u &&
                     info.video_format == ODDYTWO_VIDEO_FORMAT_INDEXED8 &&
                     info.palette_format == ODDYTWO_PALETTE_FORMAT_RGB_BRIGHT4 &&
                     info.audio_format == ODDYTWO_AUDIO_FORMAT_SIGNED16_MONO_ZOH &&
                     info.audio_channels == 1u && info.audio_sample_period_ticks == 91u &&
                     info.pending_frame_capacity == 1u && info.audio_queue_capacity == 256u &&
                     info.tick_rate_numerator == 715909u &&
                     info.tick_rate_denominator == 2u,
                 "metadata must publish every fixed output format and bound");

    memset(pixels, 0xA7, sizeof(pixels));
    memset(&frame, 0x5C, sizeof(frame));
    oddytwo_video_frame_info frame_before = frame;
    size_t capacity = 7u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_video(machine, pixels, &capacity, &frame) ==
                         ODDYTWO_STATUS_NO_DATA && capacity == ODDYTWO_VIDEO_FRAME_BYTES &&
                     pixels[0] == 0xA7u && pixels[sizeof(pixels) - 1u] == 0xA7u &&
                     memcmp(&frame, &frame_before, sizeof(frame)) == 0,
                 "empty video must set required size without changing pixels or metadata");
    copy_test_state(machine, &before);
    capacity = 19u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_video(machine, pixels, NULL, &frame) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT && capacity == 19u,
                 "null video capacity must be refused before output mutation");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "invalid video call must preserve complete machine state");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_video(machine, NULL, &capacity, NULL) ==
                     ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null required frame metadata must be refused");

    size_t audio_count = 88u;
    copy_test_state(machine, &before);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, NULL, 0u, &audio_count) ==
                         ODDYTWO_STATUS_NO_DATA && audio_count == 0u,
                 "empty audio count query must report no data and zero count");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "empty audio query must not advance or mutate the device");
    oddytwo_audio_sample audio[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    memset(audio, 0xD3, sizeof(audio));
    oddytwo_audio_sample audio_before = audio[0];
    audio_count = 41u;
    copy_test_state(machine, &before);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, audio, 0u, &audio_count) ==
                         ODDYTWO_STATUS_OK && audio_count == 0u &&
                     memcmp(&audio[0], &audio_before, sizeof(audio_before)) == 0,
                 "nonnull zero-capacity audio is a no-op with count zero");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, NULL, 1u, &audio_count) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT && audio_count == 0u,
                 "null positive-capacity audio must be refused without count mutation");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "invalid audio calls must preserve complete machine state");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(NULL, audio, 1u, &audio_count) ==
                     ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null machine must be refused for audio");

    EXPECT_CLEAN(case_name, run_api_av_to(case_name, machine, 182u, &current),
                 "two fixed-cadence silent samples must be produced");
    audio_count = 77u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, NULL, 0u, &audio_count) ==
                         ODDYTWO_STATUS_OK && audio_count == 2u,
                 "audio null/zero query must report queued silence without consuming it");
    copy_test_state(machine, &before);
    audio_count = 77u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, audio, 0u, &audio_count) ==
                         ODDYTWO_STATUS_OK && audio_count == 0u,
                 "nonnull zero-capacity read must not consume queued records");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "zero-capacity audio call must preserve the queue");
    audio_count = 66u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, NULL, 4u, &audio_count) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT && audio_count == 66u,
                 "invalid null-positive request must preserve its count sentinel");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, audio, 1u, &audio_count) ==
                         ODDYTWO_STATUS_OK && audio_count == 1u &&
                     audio[0].sequence == 1u && audio[0].guest_tick == 91u &&
                     audio[0].value == 0,
                 "valid silent sample must be distinguishable from an empty queue");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, audio, 4u, &audio_count) ==
                         ODDYTWO_STATUS_OK && audio_count == 1u &&
                     audio[0].sequence == 2u && audio[0].guest_tick == 182u &&
                     audio[0].value == 0,
                 "partial audio read must consume only the available record");
    memset(audio, 0xD3, sizeof(audio));
    audio_before = audio[0];
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, audio, 1u, &audio_count) ==
                         ODDYTWO_STATUS_NO_DATA && audio_count == 0u &&
                     memcmp(&audio[0], &audio_before, sizeof(audio_before)) == 0,
                 "empty audio output read must preserve destination storage");

    EXPECT_CLEAN(case_name, run_api_av_to(case_name, machine, 5984u, &current),
                 "first raster frame must complete at tick 5984");
    memset(&frame, 0x5C, sizeof(frame));
    frame_before = frame;
    capacity = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_video(machine, NULL, &capacity, &frame) ==
                         ODDYTWO_STATUS_OK && capacity == ODDYTWO_VIDEO_FRAME_BYTES &&
                     frame.sequence == 1u && frame.completion_guest_tick == 5984u,
                 "null pixel query must return stable frame identity without consuming it");
    oddytwo_video_frame_info queried = frame;
    capacity = 123u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_video(machine, NULL, &capacity, &frame) ==
                         ODDYTWO_STATUS_OK && capacity == ODDYTWO_VIDEO_FRAME_BYTES &&
                     memcmp(&queried, &frame, sizeof(frame)) == 0,
                 "repeated frame query must preserve identity");
    copy_test_state(machine, &before);
    memset(short_pixels, 0xB6, sizeof(short_pixels));
    oddytwo_video_frame_info short_info = frame;
    capacity = 1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_video(machine, short_pixels, &capacity, &frame) ==
                         ODDYTWO_STATUS_BUFFER_TOO_SMALL &&
                     capacity == ODDYTWO_VIDEO_FRAME_BYTES &&
                     short_pixels[0] == 0xB6u && short_pixels[1] == 0xB6u &&
                     memcmp(&frame, &short_info, sizeof(frame)) == 0,
                 "short frame destination must only update its required capacity");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "short frame refusal must preserve the pending output");

    memset(pixels, 0xA7, sizeof(pixels));
    capacity = sizeof(pixels);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_video(machine, pixels, &capacity, &frame) ==
                         ODDYTWO_STATUS_OK && capacity == ODDYTWO_VIDEO_FRAME_BYTES &&
                     frame.sequence == 1u && frame.completion_guest_tick == 5984u &&
                     pixels[0] == 0u && pixels[ODDYTWO_VIDEO_FRAME_BYTES - 1u] == 0u &&
                     pixels[ODDYTWO_VIDEO_FRAME_BYTES] == 0xA7u &&
                     pixels[ODDYTWO_VIDEO_FRAME_BYTES + 3u] == 0xA7u,
                 "adequate frame copy must consume exactly one fixed surface");
    capacity = sizeof(pixels);
    frame = queried;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_video(machine, pixels, &capacity, &frame) ==
                         ODDYTWO_STATUS_NO_DATA &&
                     capacity == ODDYTWO_VIDEO_FRAME_BYTES &&
                     memcmp(&frame, &queried, sizeof(frame)) == 0 &&
                     pixels[0] == 0u && pixels[ODDYTWO_VIDEO_FRAME_BYTES] == 0xA7u,
                 "consumed frame must return no data and preserve pixels/metadata");

    /* Warm reset preserves output phase and queues; route replacement clears the epoch. */
    copy_test_state(machine, &before);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_reset(machine) == ODDYTWO_STATUS_OK,
                 "warm reset must succeed with queued audio");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 before.guest_ticks == after.guest_ticks &&
                     memcmp(&before.vdc, &after.vdc, sizeof(before.vdc)) == 0,
                 "warm reset must retain raster and queued A/V output");

    memcpy(&invalid_config, &config, sizeof(invalid_config));
    invalid_config.profile_id = UINT32_MAX;
    copy_test_state(machine, &before);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine, &invalid_config) ==
                     ODDYTWO_STATUS_UNSUPPORTED,
                 "unsupported replacement must be rejected");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "refused replacement must retain partial audio and VDC state");

    /* Drain frames as they arrive while the audio ring crosses its wrap point. */
    static const uint64_t frame_ticks[2] = {11967u, 17950u};
    for (size_t index = 0u; index < 2u; ++index) {
        EXPECT_CLEAN(case_name,
                     run_api_av_to(case_name, machine, frame_ticks[index], &current),
                     "bounded raster advance to frame boundary failed");
        EXPECT_CLEAN(case_name,
                     consume_api_av_frame(case_name, machine, index + 2u,
                                          frame_ticks[index], pixels),
                     "completed frame did not retain sequence and tick identity");
    }

    oddytwo_audio_sample batch[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    audio_count = 0u;
    EXPECT_CLEAN(case_name,
                 run_api_av_to(case_name, machine, 23296u, &current),
                 "audio ring must reach sequence 256 before a bounded drain");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, NULL, 0u, &audio_count) ==
                         ODDYTWO_STATUS_OK && audio_count == 254u,
                 "audio count before the ring wrap must match fixed sample cadence");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, batch, 250u, &audio_count) ==
                         ODDYTWO_STATUS_OK && audio_count == 250u &&
                     batch[0].sequence == 3u && batch[249].sequence == 252u,
                 "partial drain must preserve exact sequence before wrap");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, batch, 4u, &audio_count) ==
                         ODDYTWO_STATUS_OK && audio_count == 4u &&
                     batch[0].sequence == 253u && batch[3].sequence == 256u,
                 "remaining records must drain in FIFO order across the queue end");
    EXPECT_CLEAN(case_name,
                 run_api_av_to(case_name, machine, 23933u, &current),
                 "audio producer must advance after full ring drain");
    EXPECT_CLEAN(case_name,
                 consume_api_av_frame(case_name, machine, 4u, 23933u, pixels),
                 "fourth frame must be independently consumable");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, batch, ODDYTWO_AUDIO_QUEUE_CAPACITY,
                                            &audio_count) == ODDYTWO_STATUS_OK &&
                     audio_count == 7u && batch[0].sequence == 257u &&
                     batch[6].sequence == 263u && batch[6].guest_tick == 23933u,
                 "audio records inserted after wrap must retain FIFO timestamps");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine, &config) == ODDYTWO_STATUS_OK,
                 "valid route replacement must start a fresh A/V epoch");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == 0u && after.vdc.raster_line == 0u &&
                     after.vdc.raster_dot == 0u && after.vdc.frame_sequence == 0u &&
                     after.vdc.audio_sequence == 0u && after.vdc.audio_count == 0u &&
                     after.vdc.completed_valid == 0u,
                 "successful replacement must clear raster, outputs and sequence identity");
    audio_count = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, NULL, 0u, &audio_count) ==
                         ODDYTWO_STATUS_NO_DATA && audio_count == 0u,
                 "replacement epoch must begin with an empty output queue");

cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

static int create_standard_av_machine(oddytwo_machine **out_machine)
{
    oddytwo_machine_config config;
    make_standard_config(&config, shim_image, cartridge_image);
    return oddytwo_machine_create(&config, out_machine) == ODDYTWO_STATUS_OK &&
           *out_machine != NULL;
}

static int advance_av_through_first_three_frames(const char *case_name,
                                                  oddytwo_machine *machine,
                                                  uint64_t *current,
                                                  int keep_third_frame,
                                                  uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES])
{
    static const uint64_t frame_ticks[3] = {5984u, 11967u, 17950u};
    for (size_t index = 0u; index < 3u; ++index) {
        if (!run_api_av_to(case_name, machine, frame_ticks[index], current)) return 0;
        if (index < 2u || keep_third_frame == 0) {
            if (!consume_api_av_frame(case_name, machine, index + 1u,
                                      frame_ticks[index], pixels)) return 0;
        }
    }
    return 1;
}

static int drain_all_api_audio(const char *case_name, oddytwo_machine *machine,
                               oddytwo_audio_sample samples[ODDYTWO_AUDIO_QUEUE_CAPACITY],
                               size_t *out_count)
{
    size_t count = 0u;
    oddytwo_status status = oddytwo_machine_read_audio(machine, NULL, 0u, &count);
    if ((count == 0u && status != ODDYTWO_STATUS_NO_DATA) ||
        (count != 0u && status != ODDYTWO_STATUS_OK)) {
        fprintf(stderr, "%s: audio_count_query_failed status=%u count=%zu\n",
                case_name, (unsigned)status, count);
        return 0;
    }
    if (count != 0u &&
        (oddytwo_machine_read_audio(machine, samples,
                                    ODDYTWO_AUDIO_QUEUE_CAPACITY, &count) !=
             ODDYTWO_STATUS_OK || count > ODDYTWO_AUDIO_QUEUE_CAPACITY)) {
        fprintf(stderr, "%s: audio_drain_failed count=%zu\n", case_name, count);
        return 0;
    }
    *out_count = count;
    return 1;
}

static int case_api_av_pressure(void)
{
    const char *case_name = "api_av_pressure";
    int failed = 0;
    oddytwo_machine *machine = NULL;
    oddytwo_machine_test_state before;
    oddytwo_machine_test_state after;
    oddytwo_run_result run;
    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_audio_sample samples[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    uint64_t current = 0u;

    size_t machine_size = 0u;
    size_t vdc_size = 0u;
    size_t record_size = 0u;
    size_t audio_bytes = 0u;
    size_t surface_bytes = 0u;
    size_t vdc_metadata = 0u;
    size_t machine_extra = 0u;
    oddytwo_machine_test_av_storage(&machine_size, &vdc_size, &record_size,
                                    &audio_bytes, &surface_bytes, &vdc_metadata,
                                    &machine_extra);
    printf("%s: storage machine=%zu vdc=%zu record=%zu audio_ring=%zu surfaces=%zu vdc_metadata=%zu machine_extra=%zu\n",
           case_name, machine_size, vdc_size, record_size, audio_bytes,
           surface_bytes, vdc_metadata, machine_extra);
    EXPECT_CLEAN(case_name,
                 surface_bytes == 2u * ODDYTWO_VIDEO_FRAME_BYTES &&
                     audio_bytes == ODDYTWO_AUDIO_QUEUE_CAPACITY * record_size &&
                     vdc_size == surface_bytes + audio_bytes + vdc_metadata &&
                     machine_size == vdc_size + machine_extra,
                 "fixed surfaces, ring payload, metadata, and instance cost must be measured from types");
    EXPECT_CLEAN(case_name, create_standard_av_machine(&machine),
                 "valid output-pressure machine creation failed");
    EXPECT_CLEAN(case_name,
                 advance_av_through_first_three_frames(case_name, machine, &current,
                                                       0, pixels) &&
                     run_api_av_to(case_name, machine, 23296u, &current),
                 "frames must be drained while the fixed audio ring fills");
    copy_test_state(machine, &before);
    EXPECT_CLEAN(case_name,
                 before.vdc.audio_count == ODDYTWO_AUDIO_QUEUE_CAPACITY &&
                     before.vdc.audio_sequence == 256u && before.guest_ticks == 23296u,
                 "audio pressure boundary must be full at literal sample 256/tick 23296");
    EXPECT_CLEAN(case_name, run_api_av_to(case_name, machine, 23386u, &current),
                 "advance to one tick before sample 257");
    copy_test_state(machine, &before);
    EXPECT_CLEAN(case_name,
                 before.guest_ticks == 23386u && before.cpu.pc == 0x0405u &&
                     before.cpu.instruction_debt == 1u,
                 "guest cycle ledger must place the two-cycle JMP at 0405h in carried debt before sample 257");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 23387u, 1u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE &&
                     run.guest_ticks == 0u && run.work_units == 0u &&
                     run.instructions == 0u,
                 "full audio must refuse before dispatch or the due tick");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after) && current == 23386u,
                 "pre-dispatch output refusal must preserve all machine/device state");
    size_t copied = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, samples, 1u, &copied) ==
                         ODDYTWO_STATUS_OK && copied == 1u &&
                     samples[0].sequence == 1u && samples[0].guest_tick == 91u,
                 "one audio slot must be freed by consuming the oldest record");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 23387u, 1u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == 1u && run.work_units == 1u,
                 "resume must publish the previously refused sample tick once");
    copied = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, samples,
                                            ODDYTWO_AUDIO_QUEUE_CAPACITY, &copied) ==
                         ODDYTWO_STATUS_OK && copied == ODDYTWO_AUDIO_QUEUE_CAPACITY &&
                     samples[0].sequence == 2u && samples[0].guest_tick == 182u &&
                     samples[ODDYTWO_AUDIO_QUEUE_CAPACITY - 1u].sequence == 257u &&
                     samples[ODDYTWO_AUDIO_QUEUE_CAPACITY - 1u].guest_tick == 23387u,
                 "drain/resume must preserve FIFO records and publish sample 257 exactly once");

    /* This schedule reaches the next due sample at a debt-free dispatch boundary. */
    oddytwo_machine_destroy(machine);
    machine = NULL;
    current = 0u;
    EXPECT_CLEAN(case_name, create_standard_av_machine(&machine),
                 "valid debt-pressure machine creation failed");
    EXPECT_CLEAN(case_name,
                 advance_av_through_first_three_frames(case_name, machine, &current,
                                                       0, pixels) &&
                     run_api_av_to(case_name, machine, 23296u, &current),
                 "second fixed audio ring fill failed");
    copied = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, samples, 1u, &copied) ==
                         ODDYTWO_STATUS_OK && copied == 1u && samples[0].sequence == 1u,
                 "single dequeue must make exactly one slot for sample 257");
    EXPECT_CLEAN(case_name, run_api_av_to(case_name, machine, 23387u, &current),
                 "sample 257 must refill the audio ring");
    EXPECT_CLEAN(case_name, run_api_av_to(case_name, machine, 23477u, &current),
                 "advance through carried guest debt to sample 258 edge");
    copy_test_state(machine, &before);
    if (!(before.guest_ticks == 23477u && before.cpu.instruction_debt == 1u &&
          before.vdc.audio_count == ODDYTWO_AUDIO_QUEUE_CAPACITY)) {
        fprintf(stderr, "%s: debt_probe tick=%llu debt=%u audio=%zu sample_seq=%llu sample_phase=%u pc=%03X\n",
                case_name, (unsigned long long)before.guest_ticks,
                (unsigned)before.cpu.instruction_debt, before.vdc.audio_count,
                (unsigned long long)before.vdc.audio_sequence,
                (unsigned)before.vdc.sample_phase, (unsigned)before.cpu.pc);
    }
    EXPECT_CLEAN(case_name,
                 before.guest_ticks == 23477u &&
                     before.cpu.instruction_debt == 0u &&
                     before.vdc.audio_count == ODDYTWO_AUDIO_QUEUE_CAPACITY,
                 "literal sample 258 edge must begin with a full ring and a debt-free dispatch boundary");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 23478u, 1u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE &&
                     run.guest_ticks == 0u && run.work_units == 0u,
                 "pressure before a debt-free dispatch must not dispatch or charge a tick");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "pre-dispatch refusal must preserve registers, PC, debt, and all outputs");
    copied = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, samples, 1u, &copied) ==
                         ODDYTWO_STATUS_OK && copied == 1u &&
                     samples[0].sequence == 2u && samples[0].guest_tick == 182u,
                 "pre-dispatch recovery must free the oldest sample only");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 23478u, 1u, &run) ==
                         ODDYTWO_STATUS_OK && run.guest_ticks == 1u &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "pre-dispatch resume must charge the due sample tick exactly once");
    copied = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, samples,
                                            ODDYTWO_AUDIO_QUEUE_CAPACITY, &copied) ==
                         ODDYTWO_STATUS_OK && copied == ODDYTWO_AUDIO_QUEUE_CAPACITY &&
                     samples[ODDYTWO_AUDIO_QUEUE_CAPACITY - 1u].sequence == 258u &&
                     samples[ODDYTWO_AUDIO_QUEUE_CAPACITY - 1u].guest_tick == 23478u,
                 "pre-dispatch resume must retain every FIFO record through sample 258");

cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

static int prepare_api_av_coincidence(const char *case_name,
                                      oddytwo_machine *machine,
                                      int keep_third_frame,
                                      int full_audio,
                                      uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES],
                                      uint64_t *current)
{
    if (!advance_av_through_first_three_frames(case_name, machine, current,
                                               keep_third_frame, pixels) ||
        !run_api_av_to(case_name, machine, 23296u, current)) return 0;
    oddytwo_audio_sample samples[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    size_t copied = 0u;
    if (full_audio != 0) {
        if (oddytwo_machine_read_audio(machine, samples, 6u, &copied) !=
                ODDYTWO_STATUS_OK || copied != 6u || samples[0].sequence != 1u ||
            samples[5].sequence != 6u) return 0;
    } else if (!drain_all_api_audio(case_name, machine, samples, &copied)) {
        return 0;
    }
    if (!run_api_av_to(case_name, machine, 23932u, current)) return 0;
    oddytwo_machine_test_state state;
    copy_test_state(machine, &state);
    return state.guest_ticks == 23932u && state.vdc.audio_count ==
               (full_audio != 0 ? ODDYTWO_AUDIO_QUEUE_CAPACITY : 6u) &&
           state.vdc.audio_sequence == 262u &&
           state.vdc.completed_valid == (uint8_t)(keep_third_frame != 0);
}

static int case_api_av_coincident(void)
{
    const char *case_name = "api_av_coincident";
    int failed = 0;
    oddytwo_machine *machine = NULL;
    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_audio_sample samples[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    const int full_frame[3] = {1, 0, 1};
    const int full_audio[3] = {0, 1, 1};

    for (size_t variant = 0u; variant < 3u; ++variant) {
        oddytwo_machine_test_state before;
        oddytwo_machine_test_state after;
        oddytwo_run_result run;
        uint64_t current = 0u;
        EXPECT_CLEAN(case_name, create_standard_av_machine(&machine),
                     "valid coincidence machine creation failed");
        EXPECT_CLEAN(case_name,
                     prepare_api_av_coincidence(case_name, machine,
                                                full_frame[variant], full_audio[variant],
                                                pixels, &current),
                     "independent frame/audio destination state did not reach tick 23932");
        copy_test_state(machine, &before);
        EXPECT_CLEAN(case_name,
                     oddytwo_machine_run_until(machine, 23933u, 1u, &run) ==
                             ODDYTWO_STATUS_OK &&
                         run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE &&
                         run.guest_ticks == 0u && run.work_units == 0u &&
                         before.vdc.frame_sequence == 3u &&
                         before.vdc.audio_sequence == 262u,
                     "a full destination at the shared 23933 edge must refuse both publications");
        copy_test_state(machine, &after);
        EXPECT_CLEAN(case_name, states_equal(&before, &after) && current == 23932u,
                     "23933 pressure must preserve the complete pre-tick snapshot");

        if (full_frame[variant] != 0) {
            EXPECT_CLEAN(case_name,
                         consume_api_av_frame(case_name, machine, 3u, 17950u, pixels),
                         "pending frame 3 must be consumed before retry");
        }
        if (full_audio[variant] != 0 && full_frame[variant] != 0) {
            copy_test_state(machine, &before);
            EXPECT_CLEAN(case_name,
                         oddytwo_machine_run_until(machine, 23933u, 1u, &run) ==
                                 ODDYTWO_STATUS_OK &&
                             run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE &&
                             run.guest_ticks == 0u,
                         "clearing only the frame slot must leave full audio as an independent blocker");
            copy_test_state(machine, &after);
            EXPECT_CLEAN(case_name, states_equal(&before, &after),
                         "audio-only retry refusal must still be nonmutating");
        }
        if (full_audio[variant] != 0) {
            size_t copied = 0u;
            EXPECT_CLEAN(case_name,
                         oddytwo_machine_read_audio(machine, samples,
                                                    ODDYTWO_AUDIO_QUEUE_CAPACITY,
                                                    &copied) == ODDYTWO_STATUS_OK &&
                             copied == ODDYTWO_AUDIO_QUEUE_CAPACITY &&
                             samples[0].sequence == 7u &&
                             samples[ODDYTWO_AUDIO_QUEUE_CAPACITY - 1u].sequence == 262u,
                         "drain must free audio without dropping or reordering the full ring");
        }
        EXPECT_CLEAN(case_name,
                     oddytwo_machine_run_until(machine, 23933u, 1u, &run) ==
                             ODDYTWO_STATUS_OK &&
                         run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                         run.guest_ticks == 1u && run.work_units == 1u,
                     "resume must publish frame 4 and sample 263 together");
        EXPECT_CLEAN(case_name,
                     consume_api_av_frame(case_name, machine, 4u, 23933u, pixels) &&
                         pixels[0] == 0u &&
                         pixels[ODDYTWO_VIDEO_FRAME_BYTES - 1u] == 0u,
                     "resumed frame must carry sequence 4 and literal blank-surface pixels");
        size_t final_count = 0u;
        EXPECT_CLEAN(case_name,
                     drain_all_api_audio(case_name, machine, samples, &final_count) &&
                         final_count != 0u &&
                         samples[final_count - 1u].sequence == 263u &&
                         samples[final_count - 1u].guest_tick == 23933u &&
                         samples[final_count - 1u].value == 0,
                     "resumed valid-silence sample 263 must be present exactly once");
        oddytwo_machine_destroy(machine);
        machine = NULL;
    }

cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

static int case_api_av_time_edges(void)
{
    const char *case_name = "api_av_time_edges";
    int failed = 0;
    oddytwo_machine *machine = NULL;
    oddytwo_machine_test_state before;
    oddytwo_machine_test_state after;
    oddytwo_run_result run;
    oddytwo_run_result run_before;
    uint64_t seed_tick = UINT64_MAX - 16u;
    EXPECT_CLEAN(case_name, create_standard_av_machine(&machine),
                 "valid near-maximum machine creation failed");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_test_seed_av_epoch(machine, seed_tick),
                 "bounded phase seed must accept only an empty fresh route and maintain phase/sequence congruence");
    oddytwo_input_event due = {0};
    due.guest_tick = seed_tick;
    due.state.keyboard_rows[0] = 0x01u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine, &due, 1u) == ODDYTWO_STATUS_OK,
                 "near-maximum due input must be admitted before target-now call");
    copy_test_state(machine, &before);
    memset(&run, 0xA5, sizeof(run));
    run_before = run;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, seed_tick - 1u, 1u, &run) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT &&
                     memcmp(&run, &run_before, sizeof(run)) == 0,
                 "past-target refusal must preserve supplied result bytes");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "past-target refusal must preserve due input and seeded phase state");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, seed_tick, 0u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == 0u && run.work_units == 0u &&
                     run.applied_input_events == 1u,
                 "due-now input must apply before target-now and zero-work return");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 after.vdc.sample_phase == before.vdc.sample_phase &&
                     after.vdc.raster_line == before.vdc.raster_line &&
                     after.vdc.raster_dot == before.vdc.raster_dot &&
                     after.vdc.audio_sequence == before.vdc.audio_sequence &&
                     after.vdc.audio_count == 0u,
                 "due input/target-now must not publish output or advance device phase");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, seed_tick + 1u, 0u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_WORK_LIMIT &&
                     run.guest_ticks == 0u && run.work_units == 0u,
                 "zero-work before a future target must not charge the seeded due sample tick");
    copy_test_state(machine, &before);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, seed_tick + 1u, 1u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == 1u && run.work_units == 1u,
                 "one bounded increment must cross the seeded sample edge near UINT64_MAX");
    oddytwo_audio_sample sample;
    size_t count = 0u;
    oddytwo_status sample_status =
        oddytwo_machine_read_audio(machine, &sample, 1u, &count);
    if (!(sample_status == ODDYTWO_STATUS_OK && count == 1u && sample.value == 0 &&
          sample.sequence == seed_tick / 91u + 1u && sample.guest_tick == seed_tick + 1u)) {
        fprintf(stderr, "%s: seeded_sample status=%u count=%zu seq=%llu tick=%llu value=%d expected_seq=%llu expected_tick=%llu phase=%u\n",
                case_name, (unsigned)sample_status, count,
                (unsigned long long)sample.sequence,
                (unsigned long long)sample.guest_tick, (int)sample.value,
                (unsigned long long)(seed_tick / 91u + 1u),
                (unsigned long long)(seed_tick + 1u),
                (unsigned)after.vdc.sample_phase);
    }
    EXPECT_CLEAN(case_name,
                 sample_status == ODDYTWO_STATUS_OK && count == 1u && sample.value == 0 &&
                     sample.sequence == seed_tick / 91u + 1u &&
                     sample.guest_tick == seed_tick + 1u,
                 "coherently seeded audio phase must emit the independently derived boundary record");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, UINT64_MAX, 32u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == 15u && run.work_units == 15u,
                 "remaining bounded increments must reach UINT64_MAX without wraparound");
    copy_test_state(machine, &before);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, UINT64_MAX, 0u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == 0u && run.work_units == 0u,
                 "now-at-maximum zero-work call must be a stable successful boundary");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "maximum target-now must preserve complete device and guest state");
    oddytwo_machine_destroy(machine);
    machine = NULL;

    /* Due-now input is applied before a sticky trap is returned, with no output tick. */
    oddytwo_machine_config bad_config;
    uint8_t bad_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memcpy(bad_cartridge, cartridge_image, sizeof(bad_cartridge));
    bad_cartridge[0u] = 0x06u;
    static const uint8_t shim_label[] = "time-edge shim";
    static const uint8_t cart_label[] = "time-edge trap";
    make_config(&bad_config, shim_image, sizeof(shim_image),
                bad_cartridge, sizeof(bad_cartridge), shim_label,
                sizeof(shim_label) - 1u, cart_label, sizeof(cart_label) - 1u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&bad_config, &machine) == ODDYTWO_STATUS_OK &&
                     machine != NULL,
                 "unsupported guest route creation failed");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 16u, 16u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
                     run.guest_ticks == 2u,
                 "test guest must reach the known sticky unsupported-opcode trap");
    uint64_t trap_tick = 0u;
    copy_test_state(machine, &before);
    trap_tick = before.guest_ticks;
    due.guest_tick = trap_tick;
    due.state.keyboard_rows[0] = 0x02u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine, &due, 1u) == ODDYTWO_STATUS_OK,
                 "due snapshot at sticky trap tick must be admitted");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, trap_tick, 0u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
                     run.guest_ticks == 0u && run.applied_input_events == 1u,
                 "due-now input must apply before sticky-trap return");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == trap_tick && after.cpu.trap_latched != 0u &&
                     after.vdc.audio_sequence == before.vdc.audio_sequence &&
                     after.vdc.audio_count == 0u &&
                     after.vdc.raster_line == before.vdc.raster_line &&
                     after.vdc.raster_dot == before.vdc.raster_dot,
                 "sticky trap must not charge output phase while due input is accepted");

cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

static int hello_route_refusal_preserves_pair(
    const char *case_name,
    oddytwo_machine *candidate,
    oddytwo_machine *control,
    const oddytwo_machine_config *replacement,
    const oddytwo_character_descriptor *characters,
    oddytwo_status expected,
    const char *message)
{
    oddytwo_machine_test_state candidate_before;
    oddytwo_machine_test_state candidate_after;
    oddytwo_machine_test_state control_before;
    oddytwo_machine_test_state control_after;
    oddytwo_identity candidate_identity_before;
    oddytwo_identity candidate_identity_after;
    oddytwo_identity control_identity_before;
    oddytwo_identity control_identity_after;

    copy_test_state(candidate, &candidate_before);
    copy_test_state(control, &control_before);
    if (copy_identity(candidate, &candidate_identity_before) != ODDYTWO_STATUS_OK ||
        copy_identity(control, &control_identity_before) != ODDYTWO_STATUS_OK) return 0;
    oddytwo_status actual = characters != NULL
        ? oddytwo_machine_replace_routes_with_characters(
              candidate, replacement, characters)
        : oddytwo_machine_replace_routes(candidate, replacement);
    copy_test_state(candidate, &candidate_after);
    copy_test_state(control, &control_after);
    int preserved = actual == expected &&
        states_equal(&candidate_before, &candidate_after) &&
        states_equal(&control_before, &control_after) &&
        copy_identity(candidate, &candidate_identity_after) == ODDYTWO_STATUS_OK &&
        copy_identity(control, &control_identity_after) == ODDYTWO_STATUS_OK &&
        memcmp(&candidate_identity_before, &candidate_identity_after,
               sizeof(candidate_identity_before)) == 0 &&
        memcmp(&control_identity_before, &control_identity_after,
               sizeof(control_identity_before)) == 0;
    return expect_true(case_name, preserved, message);
}

static int api_av_hello_firmware(const char *case_name)
{
    int failed = 0;
    oddytwo_machine *candidate = NULL;
    oddytwo_machine *control = NULL;
    oddytwo_machine *borrow = NULL;
    oddytwo_machine_config legacy_config;
    oddytwo_machine_config hello_config;
    oddytwo_machine_config disabled_config;
    oddytwo_machine_config borrow_config;
    oddytwo_machine_config invalid;
    oddytwo_character_descriptor characters;
    oddytwo_character_descriptor invalid_characters;
    oddytwo_identity identity;
    oddytwo_identity control_identity;
    oddytwo_character_identity character_identity;
    oddytwo_machine_test_state state;
    oddytwo_run_result run;
    uint8_t firmware_template[ODDYTWO_SHIM_BYTES];
    uint8_t firmware_source[ODDYTWO_SHIM_BYTES];
    uint8_t disabled_firmware[ODDYTWO_SHIM_BYTES];
    uint8_t glyph_source[ODDYTWO_CHARACTER_BYTES];
    uint8_t oversized_glyphs[ODDYTWO_CHARACTER_BYTES + 1u];
    uint8_t expected_glyphs[ODDYTWO_CHARACTER_BYTES] = {0};
    uint8_t cartridge_source[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t borrow_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t oversized_label[ODDYTWO_ID_LABEL_CAPACITY];
    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    uint8_t disabled_pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_audio_sample candidate_audio[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    oddytwo_audio_sample control_audio[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    size_t candidate_audio_count = 0u;
    size_t control_audio_count = 0u;
    size_t character_identity_capacity = sizeof(character_identity);
    static const uint8_t firmware_label_expected[] = "hello firmware";
    static const uint8_t disabled_label_expected[] = "disabled gfxoff";
    static const uint8_t cartridge_label_expected[] = "focused hello";
    static const uint8_t glyph_label_expected[] = "authored glyphs";
    static const uint8_t expected_h[] = {
        0x44u, 0x44u, 0x44u, 0x7Cu, 0x44u, 0x44u, 0x44u
    };
    static const uint8_t expected_e[] = {
        0x7Cu, 0x40u, 0x40u, 0x78u, 0x40u, 0x40u, 0x7Cu
    };
    static const uint8_t expected_l[] = {
        0x40u, 0x40u, 0x40u, 0x40u, 0x40u, 0x40u, 0x7Cu
    };
    static const uint8_t expected_o[] = {
        0x38u, 0x44u, 0x44u, 0x44u, 0x44u, 0x44u, 0x38u
    };
    static const uint8_t expected_w[] = {
        0x44u, 0x44u, 0x44u, 0x54u, 0x54u, 0x54u, 0x28u
    };
    static const uint8_t expected_r[] = {
        0x78u, 0x44u, 0x44u, 0x78u, 0x50u, 0x48u, 0x44u
    };
    static const uint8_t expected_d[] = {
        0x78u, 0x44u, 0x44u, 0x44u, 0x44u, 0x44u, 0x78u
    };
    uint8_t firmware_label[] = "hello firmware";
    uint8_t disabled_label[] = "disabled gfxoff";
    uint8_t cartridge_label[] = "focused hello";
    uint8_t glyph_label[] = "authored glyphs";

    if (hello_firmware_path == NULL || hello_glyphs_path == NULL) {
        return expect_true(case_name, 0,
                           "api_av_lifecycle requires the generated firmware and glyph paths");
    }
    EXPECT_CLEAN(case_name,
                 read_exact_file(hello_firmware_path, firmware_template,
                                 sizeof(firmware_template)) &&
                     read_exact_file(hello_glyphs_path, glyph_source,
                                     sizeof(glyph_source)),
                 "generated firmware and glyph files must have exact independent extents");
    memcpy(&expected_glyphs[0x1Du * 8u], expected_h, sizeof(expected_h));
    memcpy(&expected_glyphs[0x12u * 8u], expected_e, sizeof(expected_e));
    memcpy(&expected_glyphs[0x0Eu * 8u], expected_l, sizeof(expected_l));
    memcpy(&expected_glyphs[0x17u * 8u], expected_o, sizeof(expected_o));
    memcpy(&expected_glyphs[0x11u * 8u], expected_w, sizeof(expected_w));
    memcpy(&expected_glyphs[0x13u * 8u], expected_r, sizeof(expected_r));
    memcpy(&expected_glyphs[0x1Au * 8u], expected_d, sizeof(expected_d));
    EXPECT_CLEAN(case_name,
                 memcmp(glyph_source, expected_glyphs, sizeof(glyph_source)) == 0 &&
                     firmware_template[0u] == 0x84u && firmware_template[1u] == 0x00u &&
                     memcmp(&firmware_template[0x011Cu],
                            (const uint8_t[]){0x23u, 0xB7u, 0x39u, 0xB9u,
                                             0xA0u, 0x23u, 0x00u, 0x91u, 0x83u},
                            9u) == 0 &&
                     memcmp(&firmware_template[0x0127u],
                            (const uint8_t[]){0x23u, 0xB7u, 0x39u, 0xB9u,
                                             0xA0u, 0x23u, 0x20u, 0x91u, 0x83u},
                            9u) == 0 &&
                     firmware_template[0x03EAu] == 0x24u &&
                     firmware_template[0x03EBu] == 0x80u,
                 "literal glyph table and documented firmware entry vectors must match independent expectations");
    EXPECT_CLEAN(case_name,
                 ODDYTWO_ROUTE_ORIGINAL_HELLO_FIRMWARE == 4 &&
                     ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE == 5,
                 "new descriptive route IDs must retain their stable values");

    make_standard_config(&legacy_config, shim_image, cartridge_image);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&legacy_config, &candidate) ==
                         ODDYTWO_STATUS_OK &&
                     oddytwo_machine_create(&legacy_config, &control) ==
                         ODDYTWO_STATUS_OK,
                 "paired legacy machines must exist for refusal continuation");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(candidate, 200u, 200u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     oddytwo_machine_run_until(control, 200u, 200u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "paired legacy machines must hold equivalent guest and output progress before refusal probes");

    make_config(&hello_config, firmware_template, sizeof(firmware_template),
                cartridge_image, sizeof(cartridge_image),
                firmware_label, sizeof(firmware_label) - 1u,
                cartridge_label, sizeof(cartridge_label) - 1u);
    hello_config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_HELLO_FIRMWARE;
    hello_config.cartridge_route_id =
        ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE;
    characters.route_id = ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE;
    characters.table.data = glyph_source;
    characters.table.size = sizeof(glyph_source);
    characters.label = glyph_label;
    characters.label_size = sizeof(glyph_label) - 1u;

    invalid = hello_config;
    invalid.shim_route_id = UINT32_MAX;
    invalid.shim.data = NULL;
    EXPECT_CLEAN(case_name,
                 hello_route_refusal_preserves_pair(
                     case_name, candidate, control, &invalid, &characters,
                     ODDYTWO_STATUS_UNSUPPORTED,
                     "unknown route IDs must be rejected before span validation"),
                 "unknown route ID refusal must preserve both machines");
    invalid = hello_config;
    invalid.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_HELLO_FIRMWARE;
    invalid.cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    invalid.shim.data = NULL;
    EXPECT_CLEAN(case_name,
                 hello_route_refusal_preserves_pair(
                     case_name, candidate, control, &invalid, &characters,
                     ODDYTWO_STATUS_UNSUPPORTED,
                     "mixed firmware and cartridge routes must be rejected before span validation"),
                 "mixed route tuple refusal must preserve both machines");
    EXPECT_CLEAN(case_name,
                 hello_route_refusal_preserves_pair(
                     case_name, candidate, control, &hello_config, NULL,
                     ODDYTWO_STATUS_UNSUPPORTED,
                     "replacement firmware and homebrew cartridge require the character-aware route"),
                 "incomplete route tuple refusal must preserve both machines");

    invalid = hello_config;
    invalid.shim.data = NULL;
    EXPECT_CLEAN(case_name,
                 hello_route_refusal_preserves_pair(
                     case_name, candidate, control, &invalid, &characters,
                     ODDYTWO_STATUS_INVALID_MEDIA,
                     "null firmware span on the admitted route must be invalid media"),
                 "null firmware span refusal must preserve both machines");
    invalid = hello_config;
    invalid.shim.size = ODDYTWO_SHIM_BYTES - 1u;
    EXPECT_CLEAN(case_name,
                 hello_route_refusal_preserves_pair(
                     case_name, candidate, control, &invalid, &characters,
                     ODDYTWO_STATUS_INVALID_MEDIA,
                     "short firmware span on the admitted route must be invalid media"),
                 "short firmware span refusal must preserve both machines");
    invalid = hello_config;
    invalid.cartridge.size = ODDYTWO_CARTRIDGE_BYTES - 1u;
    EXPECT_CLEAN(case_name,
                 hello_route_refusal_preserves_pair(
                     case_name, candidate, control, &invalid, &characters,
                     ODDYTWO_STATUS_INVALID_MEDIA,
                     "short cartridge span on the admitted route must be invalid media"),
                 "short cartridge span refusal must preserve both machines");
    memcpy(oversized_glyphs, glyph_source, sizeof(glyph_source));
    oversized_glyphs[ODDYTWO_CHARACTER_BYTES] = 0xA5u;
    invalid_characters = characters;
    invalid_characters.table.data = oversized_glyphs;
    invalid_characters.table.size = ODDYTWO_CHARACTER_BYTES + 1u;
    EXPECT_CLEAN(case_name,
                 hello_route_refusal_preserves_pair(
                     case_name, candidate, control, &hello_config,
                     &invalid_characters, ODDYTWO_STATUS_INVALID_MEDIA,
                     "oversized glyph table on the admitted route must be invalid media"),
                 "oversized glyph table refusal must preserve both machines");
    memset(oversized_label, 0x41, sizeof(oversized_label));
    invalid = hello_config;
    invalid.shim_label = oversized_label;
    invalid.shim_label_size = sizeof(oversized_label);
    EXPECT_CLEAN(case_name,
                 hello_route_refusal_preserves_pair(
                     case_name, candidate, control, &invalid, &characters,
                     ODDYTWO_STATUS_INVALID_MEDIA,
                     "oversized firmware label must be invalid media"),
                 "oversized firmware label refusal must preserve both machines");
    invalid_characters = characters;
    invalid_characters.label = NULL;
    invalid_characters.label_size = 1u;
    EXPECT_CLEAN(case_name,
                 hello_route_refusal_preserves_pair(
                     case_name, candidate, control, &hello_config,
                     &invalid_characters, ODDYTWO_STATUS_INVALID_MEDIA,
                     "positive character label length requires readable storage"),
                 "null character label refusal must preserve both machines");

    uint8_t legacy_candidate_pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    uint8_t legacy_control_pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(candidate, 5984u, 5984u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     oddytwo_machine_run_until(control, 5984u, 5984u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     consume_api_av_frame(case_name, candidate, 1u, 5984u,
                                          legacy_candidate_pixels) &&
                     consume_api_av_frame(case_name, control, 1u, 5984u,
                                          legacy_control_pixels) &&
                     memcmp(legacy_candidate_pixels, legacy_control_pixels,
                            sizeof(legacy_candidate_pixels)) == 0,
                 "both legacy routes must complete the same frame after every refused replacement");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(candidate, candidate_audio,
                                            ODDYTWO_AUDIO_QUEUE_CAPACITY,
                                            &candidate_audio_count) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_read_audio(control, control_audio,
                                                ODDYTWO_AUDIO_QUEUE_CAPACITY,
                                                &control_audio_count) == ODDYTWO_STATUS_OK &&
                     candidate_audio_count == control_audio_count,
                 "legacy route audio continuation must remain readable after refusal");
    for (size_t index = 0u; index < candidate_audio_count; ++index) {
        EXPECT_CLEAN(case_name,
                     api_audio_sample_equal(&candidate_audio[index],
                                            &control_audio[index]),
                     "paired legacy audio must remain identical after refusal");
    }

    memcpy(firmware_source, firmware_template, sizeof(firmware_template));
    memcpy(disabled_firmware, firmware_template, sizeof(firmware_template));
    EXPECT_CLEAN(case_name, disabled_firmware[0x011Cu] == 0x23u,
                 "gfxoff control preimage must be the original MOV A immediate");
    disabled_firmware[0x011Cu] = 0x83u; /* RET skips the real display-off writes. */
    EXPECT_CLEAN(case_name,
                 build_hello_focus_cartridge(cartridge_source, 0) &&
                     build_hello_focus_cartridge(borrow_cartridge, 1),
                 "focused cartridge reset/start vectors and bounded loops must compose");
    make_config(&hello_config, firmware_source, sizeof(firmware_source),
                cartridge_source, sizeof(cartridge_source),
                firmware_label, sizeof(firmware_label) - 1u,
                cartridge_label, sizeof(cartridge_label) - 1u);
    hello_config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_HELLO_FIRMWARE;
    hello_config.cartridge_route_id =
        ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE;
    disabled_config = hello_config;
    disabled_config.shim.data = disabled_firmware;
    disabled_config.shim_label = disabled_label;
    disabled_config.shim_label_size = sizeof(disabled_label) - 1u;
    characters.table.data = glyph_source;
    characters.table.size = sizeof(glyph_source);
    characters.label = glyph_label;
    characters.label_size = sizeof(glyph_label) - 1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes_with_characters(
                     candidate, &hello_config, &characters) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_replace_routes_with_characters(
                         control, &disabled_config, &characters) == ODDYTWO_STATUS_OK,
                 "successful replacement with each complete new media tuple must be accepted");
    copy_test_state(candidate, &state);
    EXPECT_CLEAN(case_name,
                 state.guest_ticks == 0u && state.cpu.pc == 0u &&
                     state.vdc.character_table != NULL &&
                     state.vdc.display_control == 0u &&
                     copy_identity(candidate, &identity) == ODDYTWO_STATUS_OK &&
                     identity.shim_route_id == ODDYTWO_ROUTE_ORIGINAL_HELLO_FIRMWARE &&
                     identity.cartridge_route_id ==
                         ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE &&
                     label_equals(identity.shim_label, identity.shim_label_size,
                                  firmware_label_expected,
                                  sizeof(firmware_label_expected) - 1u) &&
                     label_equals(identity.cartridge_label,
                                  identity.cartridge_label_size,
                                  cartridge_label_expected,
                                  sizeof(cartridge_label_expected) - 1u) &&
                     oddytwo_machine_copy_character_identity(
                         candidate, &character_identity,
                         &character_identity_capacity) == ODDYTWO_STATUS_OK &&
                     character_identity.route_id ==
                         ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE &&
                     label_equals(character_identity.label,
                                  character_identity.label_size,
                                  glyph_label_expected,
                                  sizeof(glyph_label_expected) - 1u),
                 "replacement must start at tick zero and expose the copied complete media identity");

    make_config(&borrow_config, firmware_source, sizeof(firmware_source),
                borrow_cartridge, sizeof(borrow_cartridge),
                firmware_label, sizeof(firmware_label) - 1u,
                cartridge_label, sizeof(cartridge_label) - 1u);
    borrow_config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_HELLO_FIRMWARE;
    borrow_config.cartridge_route_id =
        ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(
                     &borrow_config, &characters, &borrow) == ODDYTWO_STATUS_OK &&
                     borrow != NULL,
                 "borrow guest must use the same complete public route");

    /* Mutate every caller-owned asset and label after the successful copies. */
    memset(firmware_source, 0xD1, sizeof(firmware_source));
    memset(disabled_firmware, 0xD2, sizeof(disabled_firmware));
    memset(cartridge_source, 0xD3, sizeof(cartridge_source));
    memset(borrow_cartridge, 0xD9, sizeof(borrow_cartridge));
    memset(glyph_source, 0xD4, sizeof(glyph_source));
    memset(firmware_label, 0xD5, sizeof(firmware_label) - 1u);
    memset(disabled_label, 0xD6, sizeof(disabled_label) - 1u);
    memset(cartridge_label, 0xD7, sizeof(cartridge_label) - 1u);
    memset(glyph_label, 0xD8, sizeof(glyph_label) - 1u);
    character_identity_capacity = sizeof(character_identity);
    EXPECT_CLEAN(case_name,
                 copy_identity(candidate, &identity) == ODDYTWO_STATUS_OK &&
                     copy_identity(control, &control_identity) == ODDYTWO_STATUS_OK &&
                     identity.shim_label_size == sizeof(firmware_label_expected) - 1u &&
                     label_equals(identity.shim_label, identity.shim_label_size,
                                  firmware_label_expected,
                                  sizeof(firmware_label_expected) - 1u) &&
                     label_equals(identity.cartridge_label,
                                  identity.cartridge_label_size,
                                  cartridge_label_expected,
                                  sizeof(cartridge_label_expected) - 1u) &&
                     label_equals(control_identity.shim_label,
                                  control_identity.shim_label_size,
                                  disabled_label_expected,
                                  sizeof(disabled_label_expected) - 1u) &&
                     label_equals(control_identity.cartridge_label,
                                  control_identity.cartridge_label_size,
                                  cartridge_label_expected,
                                  sizeof(cartridge_label_expected) - 1u) &&
                     oddytwo_machine_copy_character_identity(
                         candidate, &character_identity,
                         &character_identity_capacity) == ODDYTWO_STATUS_OK &&
                     label_equals(character_identity.label,
                                  character_identity.label_size,
                                  glyph_label_expected,
                                  sizeof(glyph_label_expected) - 1u),
                 "caller asset and label mutations must not change copied media identities");

    copy_test_state(candidate, &state);
    EXPECT_CLEAN(case_name,
                 state.cpu.pc == 0u &&
                     oddytwo_machine_run_until(candidate, 2u, 2u, &run) ==
                         ODDYTWO_STATUS_OK,
                 "machine must begin at reset before executing the first vector");
    copy_test_state(candidate, &state);
    EXPECT_CLEAN(case_name,
                 state.cpu.pc == 0x0400u,
                 "reset must charge two ticks before entering the cartridge vector at 0400h");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(candidate, 4u, 2u, &run) ==
                         ODDYTWO_STATUS_OK,
                 "first cartridge vector must finish its bounded two-tick dispatch");
    copy_test_state(candidate, &state);
    EXPECT_CLEAN(case_name,
                 state.cpu.pc == 0x02C3u,
                 "the cartridge's first real jump must reach firmware startup at 02C3h");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(candidate, 18u, 14u, &run) ==
                         ODDYTWO_STATUS_OK,
                 "firmware startup must complete its bounded initialization sequence");
    copy_test_state(candidate, &state);
    EXPECT_CLEAN(case_name,
                 state.cpu.pc == 0x0408u,
                 "firmware startup must initialize the VDC then enter cartridge code at 0408h");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(candidate, 5984u, 5966u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == 5966u &&
                     oddytwo_machine_run_until(control, 5984u, 5984u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "positive and skipped-gfxoff guests must follow the same bounded frame run");
    copy_test_state(candidate, &state);
    EXPECT_CLEAN(case_name,
                 state.vdc.display_control == 0x20u &&
                     state.vdc.regular_character[0][0] == 0x20u &&
                     state.vdc.regular_character[0][1] == 0x4Au &&
                     state.vdc.regular_character[0][2] == 0xD8u &&
                     state.vdc.regular_character[0][3] == 0x0Eu &&
                     state.cpu.ram[0] == 0x14u && state.cpu.ram[3] == 0x52u &&
                     state.cpu.ram[4] == 0x20u && state.cpu.ram[5] == 0xD8u &&
                     state.cpu.ram[6] == 0x0Eu,
                 "printchar must transmit Y/X/pointer/color, preserve guest Y, and return adjusted registers");
    EXPECT_CLEAN(case_name,
                 consume_api_av_frame(case_name, candidate, 1u, 5984u, pixels) &&
                     consume_api_av_frame(case_name, control, 1u, 5984u,
                                          disabled_pixels),
                 "positive and negative guest runs must publish their completed frame");
    EXPECT_CLEAN(case_name,
                 pixels[32u * ODDYTWO_VIDEO_STRIDE_BYTES + 160u] == 15u &&
                     pixels[32u * ODDYTWO_VIDEO_STRIDE_BYTES + 161u] == 15u &&
                     pixels[32u * ODDYTWO_VIDEO_STRIDE_BYTES + 168u] == 15u &&
                     pixels[32u * ODDYTWO_VIDEO_STRIDE_BYTES + 169u] == 15u &&
                     pixels[32u * ODDYTWO_VIDEO_STRIDE_BYTES + 158u] == 0u &&
                     pixels[32u * ODDYTWO_VIDEO_STRIDE_BYTES + 162u] == 0u &&
                     pixels[33u * ODDYTWO_VIDEO_STRIDE_BYTES + 160u] == 15u,
                 "independent H glyph bits must render at the literal row, column, color, and neighboring background");
    copy_test_state(control, &state);
    EXPECT_CLEAN(case_name,
                 state.vdc.display_control == 0x20u &&
                     state.vdc.regular_character[0][0] == 0u &&
                     disabled_pixels[32u * ODDYTWO_VIDEO_STRIDE_BYTES + 160u] == 0u &&
                     disabled_pixels[32u * ODDYTWO_VIDEO_STRIDE_BYTES + 168u] == 0u,
                 "RET at gfxoff must leave foreground writes gated and the literal H pixels absent");
    puts("api_av_hello_gfxoff_control: PASS");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(borrow, 512u, 512u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "borrow vector must reach printchar and remain bounded");
    copy_test_state(borrow, &state);
    EXPECT_CLEAN(case_name,
                 state.vdc.regular_character[0][0] == 0xE0u &&
                     state.vdc.regular_character[0][1] == 0x4Au &&
                     state.vdc.regular_character[0][2] == 0xF0u &&
                     state.vdc.regular_character[0][3] == 0x0Fu &&
                     state.cpu.ram[0] == 0x14u && state.cpu.ram[1] == 0x55u &&
                     state.cpu.ram[2] == 0x66u && state.cpu.ram[3] == 0x52u &&
                     state.cpu.ram[4] == 0xE0u && state.cpu.ram[5] == 0xF0u &&
                     state.cpu.ram[6] == 0x0Fu,
                 "nine-bit borrow must wrap to F0h/bit 8 while preserving R1, R2, and R4");
    puts("api_av_hello_pointer_borrow: PASS");
    puts("api_av_hello_guest: PASS");

cleanup:
    oddytwo_machine_destroy(borrow);
    oddytwo_machine_destroy(control);
    oddytwo_machine_destroy(candidate);
    return failed == 0;
}

static int case_api_av_lifecycle(void)
{
    const char *case_name = "api_av_lifecycle";
    int failed = 0;
    oddytwo_machine *machine = NULL;
    oddytwo_machine *other = NULL;
    oddytwo_machine_config config;
    oddytwo_machine_config invalid;
    oddytwo_machine_test_state before;
    oddytwo_machine_test_state after;
    oddytwo_machine_test_state other_before;
    oddytwo_machine_test_state other_after;
    oddytwo_run_result run;
    oddytwo_identity identity_before;
    oddytwo_identity identity_after;
    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_audio_sample samples[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    size_t count = 0u;

    make_config(&config, shim_image, sizeof(shim_image),
                cartridge_image, sizeof(cartridge_image),
                (const uint8_t *)"av lifecycle shim", 17u,
                (const uint8_t *)"av lifecycle route", 18u);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machine) == ODDYTWO_STATUS_OK &&
                     machine != NULL && create_standard_av_machine(&other),
                 "two independent lifecycle routes must create");

    oddytwo_input_event events[2] = {{0}};
    events[0].guest_tick = 0u;
    events[0].state.keyboard_rows[0] = 0x01u;
    events[1].guest_tick = 11980u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine, events, 2u) ==
                         ODDYTWO_STATUS_OK,
                 "held and future input snapshots must be admitted before output pressure");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 5984u, 5984u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == 5984u,
                 "first pending frame and audio stream must be produced");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 11967u, 5983u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE &&
                     run.guest_ticks == 5982u && run.work_units == 5982u,
                 "unread frame 1 must stop the next publication at tick 11967");
    copy_test_state(machine, &before);
    EXPECT_CLEAN(case_name,
                 before.guest_ticks == 11966u && before.vdc.completed_valid == 1u &&
                     before.vdc.completed_info.sequence == 1u &&
                     before.vdc.completed_info.completion_guest_tick == 5984u &&
                     before.vdc.audio_count == 131u && before.vdc.audio_sequence == 131u &&
                     before.vdc.sample_phase == 45u && before.input_count == 1u &&
                     before.held_input.keyboard_rows[0] == 0x01u &&
                     before.cpu.instruction_debt <= 1u,
                 "pressure snapshot must include partial raster, unread frame/audio, held key, and future release");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_test_seed_av_service(machine,
                     (uint8_t)(before.vdc.audio_sequence % 24u), 1),
                 "private lifecycle seed must create a valid enabled pending service level at the current shift count");
    copy_test_state(machine, &before);

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(other, 10000u, 10000u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "second instance must establish independent pending output");
    copy_test_state(other, &other_before);
    EXPECT_CLEAN(case_name,
                 other_before.cpu.bus_context == (void *)other &&
                     oddytwo_machine_test_seed_av_service(other,
                         (uint8_t)(other_before.vdc.audio_sequence % 24u), 1),
                 "second instance callback ownership must be verified before independent-state comparison");
    copy_test_state(other, &other_before);

    EXPECT_CLEAN(case_name, oddytwo_machine_reset(machine) == ODDYTWO_STATUS_OK,
                 "warm reset while frame pressure is stopped must succeed");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 before.guest_ticks == after.guest_ticks &&
                     memcmp(&before.vdc, &after.vdc, sizeof(before.vdc)) == 0 &&
                     memcmp(before.external_ram, after.external_ram,
                            sizeof(before.external_ram)) == 0 &&
                     memcmp(&before.held_input, &after.held_input,
                            sizeof(before.held_input)) == 0 &&
                     before.input_count == after.input_count &&
                     memcmp(before.input_queue, after.input_queue,
                            sizeof(before.input_queue)) == 0 &&
                     after.cpu.pc == 0u && after.cpu.instruction_debt == 0u &&
                     after.cpu.p1_latch == 0xFFu && after.cpu.p2_latch == 0xFFu,
                 "warm reset must preserve complete A/V/input epoch while applying CPU reset policy");
    EXPECT_CLEAN(case_name,
                 after.vdc.sound_service_count != 0u &&
                     after.vdc.sound_service_pending != 0u &&
                     after.vdc.completed_valid != 0u && after.vdc.audio_count == 131u,
                 "warm reset must retain service level, unread frame, and queued samples");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 11967u, 1u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE &&
                     run.guest_ticks == 0u,
                 "warm reset must remain pressure-stopped until the completed frame is drained");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == before.guest_ticks &&
                     after.vdc.frame_sequence == before.vdc.frame_sequence &&
                     after.vdc.audio_sequence == before.vdc.audio_sequence &&
                     after.vdc.sound_service_pending == 1u,
                 "repeated pressure after reset must not change device epoch or service state");

    EXPECT_CLEAN(case_name,
                 consume_api_av_frame(case_name, machine, 1u, 5984u, pixels) &&
                     pixels[0] == 0u && pixels[ODDYTWO_VIDEO_FRAME_BYTES - 1u] == 0u,
                 "pending frame 1 must remain readable after reset");
    count = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, samples, 1u, &count) ==
                         ODDYTWO_STATUS_OK && count == 1u &&
                     samples[0].sequence == 1u && samples[0].guest_tick == 91u &&
                     samples[0].value == 0,
                 "first valid silent sample must remain queued across reset");

    copy_test_state(machine, &before);
    identity_before = (oddytwo_identity){0};
    EXPECT_CLEAN(case_name,
                 copy_identity(machine, &identity_before) == ODDYTWO_STATUS_OK,
                 "route identity query before refusal failed");
    memcpy(&invalid, &config, sizeof(invalid));
    invalid.cartridge.size = ODDYTWO_CARTRIDGE_BYTES - 1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine, &invalid) ==
                         ODDYTWO_STATUS_INVALID_MEDIA,
                 "wrong-extent replacement must be refused");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 states_equal(&before, &after) &&
                     copy_identity(machine, &identity_after) == ODDYTWO_STATUS_OK &&
                     memcmp(&identity_before, &identity_after,
                            sizeof(identity_before)) == 0,
                 "wrong-extent refusal must preserve identity and complete pending A/V state");
    invalid = config;
    invalid.profile_id = UINT32_MAX;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine, &invalid) ==
                         ODDYTWO_STATUS_UNSUPPORTED,
                 "unsupported replacement must be refused");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 states_equal(&before, &after) &&
                     copy_identity(machine, &identity_after) == ODDYTWO_STATUS_OK &&
                     memcmp(&identity_before, &identity_after,
                            sizeof(identity_before)) == 0,
                 "unsupported refusal must preserve the live route and output queues");

    copy_test_state(other, &other_after);
    EXPECT_CLEAN(case_name,
                 other_after.cpu.bus_context == (void *)other &&
                     states_equal(&other_before, &other_after),
                 "reset and refused replacements on instance A must not mutate instance B");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 11967u, 1u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == 1u,
                 "draining the frame must let the exact blocked tick resume");
    EXPECT_CLEAN(case_name,
                 consume_api_av_frame(case_name, machine, 2u, 11967u, pixels),
                 "resumed frame 2 must publish at the original boundary");
    count = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, samples,
                                            ODDYTWO_AUDIO_QUEUE_CAPACITY, &count) ==
                         ODDYTWO_STATUS_OK && count == 130u &&
                     samples[0].sequence == 2u && samples[0].guest_tick == 182u &&
                     samples[129].sequence == 131u &&
                     samples[129].guest_tick == 11921u,
                 "partial audio drain and resumed frame must preserve every queued timestamp");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 11980u, 13u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == 13u && run.applied_input_events == 1u,
                 "future held-key release must remain scheduled after warm reset");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 after.input_count == 0u && after.held_input.keyboard_rows[0] == 0u,
                 "future release must be consumed at its exact guest tick");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine, &config) == ODDYTWO_STATUS_OK,
                 "successful route replacement must start a new output epoch");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name,
                 after.guest_ticks == 0u && after.vdc.raster_line == 0u &&
                     after.vdc.raster_dot == 0u && after.vdc.sample_phase == 0u &&
                     after.vdc.frame_sequence == 0u && after.vdc.audio_sequence == 0u &&
                     after.vdc.audio_count == 0u && after.vdc.completed_valid == 0u &&
                     after.vdc.sound_service_count == 0u &&
                     after.vdc.sound_service_pending == 0u && after.input_count == 0u &&
                     after.held_input.keyboard_rows[0] == 0u,
                 "replacement must clear output phases, queues, input, and IRQ in the fresh epoch");
    count = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, NULL, 0u, &count) ==
                         ODDYTWO_STATUS_NO_DATA && count == 0u,
                 "new epoch must not expose stale samples");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 91u, 91u, &run) ==
                         ODDYTWO_STATUS_OK && run.guest_ticks == 91u &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "replacement epoch must reach its first sample boundary");
    count = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, samples, 1u, &count) ==
                         ODDYTWO_STATUS_OK && count == 1u &&
                     samples[0].sequence == 1u && samples[0].guest_tick == 91u &&
                     samples[0].value == 0,
                 "sequence 1 at tick 91 is the new route epoch, not a global generation");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 5984u, 5984u - 91u, &run) ==
                         ODDYTWO_STATUS_OK && run.guest_ticks == 5984u - 91u &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     consume_api_av_frame(case_name, machine, 1u, 5984u, pixels),
                 "new epoch must publish its first independently blank frame at tick 5984");

    copy_test_state(other, &other_after);
    EXPECT_CLEAN(case_name,
                 other_after.cpu.bus_context == (void *)other &&
                     states_equal(&other_before, &other_after),
                 "replacement and resumed output on instance A must leave B isolated");

    EXPECT_CLEAN(case_name,
                 api_av_character_media_and_render(case_name),
                 "character route admission, rendering, and lifecycle checks failed");
    EXPECT_CLEAN(case_name,
                 api_av_hello_firmware(case_name),
                 "Hello media admission, startup, service execution, and raster checks failed");

cleanup:
    oddytwo_machine_destroy(machine);
    oddytwo_machine_destroy(other);
    return failed;
}

typedef struct api_av_guest_program {
    uint8_t bytes[512];
    size_t count;
    int overflow;
} api_av_guest_program;

typedef struct api_av_partition_trace {
    uint8_t *frames;
    oddytwo_video_frame_info frame_info[4];
    size_t frame_count;
    oddytwo_audio_sample samples[300];
    size_t sample_count;
    oddytwo_machine_test_state *final_state;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    uint64_t guest_ticks;
    uint64_t work_units;
    uint64_t instructions;
    uint64_t applied_input_events;
    unsigned pressure_stops;
    int pressure_with_debt;
    int pressure_without_debt;
    int coincident_full_stop;
} api_av_partition_trace;

static void api_av_emit_one(api_av_guest_program *program, uint8_t opcode)
{
    if (program->count >= sizeof(program->bytes)) {
        program->overflow = 1;
        return;
    }
    program->bytes[program->count++] = opcode;
}

static void api_av_emit_immediate(api_av_guest_program *program,
                                  uint8_t opcode, uint8_t value)
{
    if (program->count + 2u > sizeof(program->bytes)) {
        program->overflow = 1;
        return;
    }
    program->bytes[program->count++] = opcode;
    program->bytes[program->count++] = value;
}

static void api_av_write_vdc(api_av_guest_program *program,
                             uint8_t address, uint8_t value)
{
    api_av_emit_immediate(program, 0x23u, value); /* MOV A,#value */
    api_av_emit_immediate(program, 0xB8u, address); /* MOV R0,#address */
    api_av_emit_one(program, 0x90u); /* MOVX @R0,A */
}

static int api_av_build_frame_irq_guest(
    uint8_t shim[ODDYTWO_SHIM_BYTES],
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES])
{
    static const uint8_t shape[8] = {
        0x00u, 0x30u, 0x60u, 0xFFu, 0xFFu, 0x60u, 0x30u, 0x00u
    };
    static const uint8_t irq_handler[] = {
        0x15u,             /* DIS I */
        0xB8u, 0xA1u,      /* MOV R0,#A1h */
        0x80u,             /* IN A,@R0 acknowledges frame request */
        0xB9u, 0x30u,      /* MOV R1,#30h */
        0xA1u,             /* MOV @R1,A */
        0xB8u, 0x31u,      /* MOV R0,#31h */
        0xF0u, 0x17u,      /* MOV A,@R0; INC A */
        0xB8u, 0x31u,
        0xA0u,             /* MOV @R0,A */
        0x05u, 0x93u       /* EN I; RETR */
    };
    api_av_guest_program program;
    memset(&program, 0, sizeof(program));

    memset(shim, 0, ODDYTWO_SHIM_BYTES);
    shim[0u] = 0x84u;
    shim[1u] = 0x00u;
    shim[3u] = 0x04u;
    shim[4u] = 0x40u;
    memcpy(&shim[0x40u], irq_handler, sizeof(irq_handler));

    api_av_emit_immediate(&program, 0x23u, 0xB7u);
    api_av_emit_one(&program, 0x39u); /* Select VDC and expose external reads. */
    api_av_write_vdc(&program, 0x00u, 80u);
    api_av_write_vdc(&program, 0x01u, 80u);
    api_av_write_vdc(&program, 0x02u, 0x08u);
    for (size_t row = 0u; row < sizeof(shape); ++row) {
        api_av_write_vdc(&program, (uint8_t)(0x80u + row), shape[row]);
    }
    api_av_write_vdc(&program, 0xA0u, 0x20u);

    size_t loop_address = 7u + program.count;
    if (program.overflow != 0 || loop_address > UINT8_MAX ||
        program.count + 2u > sizeof(program.bytes)) return 0;
    api_av_emit_one(&program, 0x05u); /* EN I */
    api_av_emit_immediate(&program, 0x84u, (uint8_t)(loop_address + 1u));
    if (program.overflow != 0) return 0;

    memcpy(cartridge, cartridge_image, ODDYTWO_CARTRIDGE_BYTES);
    cartridge[6u] = 0x07u;
    memcpy(&cartridge[7u], program.bytes, program.count);
    return 1;
}

static int api_av_frame_irq_pixel_check(
    const char *case_name,
    const uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES])
{
    static const uint8_t shape[8] = {
        0x00u, 0x30u, 0x60u, 0xFFu, 0xFFu, 0x60u, 0x30u, 0x00u
    };
    for (int row = -1; row <= 8; ++row) {
        for (int column = -1; column <= 8; ++column) {
            uint8_t expected = 0u;
            if (row >= 0 && row < 8 && column >= 0 && column < 8 &&
                (shape[row] & (uint8_t)(1u << (unsigned)column)) != 0u) {
                expected = 0x09u;
            }
            for (size_t y = 0u; y < 2u; ++y) {
                for (size_t x = 0u; x < 2u; ++x) {
                    size_t pixel_y = (size_t)(80 + row * 2) + y;
                    size_t pixel_x = (size_t)(170 + column * 2) + x;
                    if (pixels[pixel_y * ODDYTWO_VIDEO_STRIDE_BYTES + pixel_x] !=
                        expected) {
                        fprintf(stderr,
                                "%s: frame_irq_pixel_mismatch row=%d column=%d expected=%02X actual=%02X\n",
                                case_name, row, column, (unsigned)expected,
                                (unsigned)pixels[pixel_y * ODDYTWO_VIDEO_STRIDE_BYTES + pixel_x]);
                        return 0;
                    }
                }
            }
        }
    }
    return 1;
}

static int case_api_av_joystick_frame_irq(void)
{
    const char *case_name = "api_av_joystick_frame_irq";
    int failed = 0;
    oddytwo_machine *machine = NULL;
    oddytwo_machine *rejected = NULL;
    oddytwo_machine *collision_machine = NULL;
    oddytwo_machine_config config;
    oddytwo_machine_config invalid;
    oddytwo_machine_config collision_config;
    oddytwo_character_descriptor collision_characters;
    oddytwo_character_descriptor invalid_collision_characters;
    oddytwo_character_identity collision_character_identity;
    oddytwo_machine_test_state before_refusal;
    oddytwo_machine_test_state after_refusal;
    oddytwo_machine_test_state collision_before;
    oddytwo_machine_test_state collision_after;
    oddytwo_machine_test_state state;
    uint8_t shim[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t collision_glyphs[ODDYTWO_CHARACTER_BYTES] = {0};
    uint8_t replacement_glyphs[ODDYTWO_CHARACTER_BYTES] = {0};
    uint8_t collision_glyph_label[] = "Collision glyph table";
    uint8_t replacement_glyph_label[] = "Replacement glyphs";
    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    uint8_t second_pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    uint64_t current = 0u;
    uint64_t collision_current = 0u;

    EXPECT_CLEAN(case_name,
                 api_av_build_frame_irq_guest(shim, cartridge),
                 "the bounded guest vectors, sprite setup and main loop must fit their image");
    make_config(&config, shim, sizeof(shim), cartridge, sizeof(cartridge),
                (const uint8_t *)"frame IRQ firmware", 18u,
                (const uint8_t *)"frame IRQ guest", 15u);
    config.profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ;
    config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_JOYSTICK_FIRMWARE;
    config.cartridge_route_id = ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE;

    collision_config = config;
    collision_config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_COLLISION_FIRMWARE;
    collision_glyphs[0] = 0x3Cu;
    collision_characters.route_id = ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE;
    collision_characters.table.data = collision_glyphs;
    collision_characters.table.size = sizeof(collision_glyphs);
    collision_characters.label = collision_glyph_label;
    collision_characters.label_size = sizeof(collision_glyph_label) - 1u;
    rejected = (oddytwo_machine *)(uintptr_t)1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&collision_config, &rejected) ==
                         ODDYTWO_STATUS_UNSUPPORTED && rejected == NULL,
                 "Collision route must require character-aware creation");
    rejected = (oddytwo_machine *)(uintptr_t)1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(&collision_config,
                                                        &collision_characters,
                                                        &collision_machine) ==
                         ODDYTWO_STATUS_OK && collision_machine != NULL,
                 "the explicit Collision tuple and original glyph table must be admitted");
    oddytwo_identity collision_identity;
    EXPECT_CLEAN(case_name,
                 copy_identity(collision_machine, &collision_identity) == ODDYTWO_STATUS_OK &&
                     collision_identity.profile_id ==
                         ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244_FRAME_IRQ &&
                     collision_identity.board_id == ODDYTWO_BOARD_UNBANKED_2K &&
                     collision_identity.shim_route_id ==
                         ODDYTWO_ROUTE_ORIGINAL_COLLISION_FIRMWARE &&
                     collision_identity.cartridge_route_id ==
                         ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE,
                 "Collision identity must name the exact admitted route tuple");
    size_t collision_identity_capacity = sizeof(collision_character_identity);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_character_identity(
                     collision_machine, &collision_character_identity,
                     &collision_identity_capacity) == ODDYTWO_STATUS_OK &&
                     collision_identity_capacity == sizeof(collision_character_identity) &&
                     collision_character_identity.route_id ==
                         ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE &&
                     collision_character_identity.label_size ==
                         sizeof(collision_glyph_label) - 1u &&
                     memcmp(collision_character_identity.label, collision_glyph_label,
                            sizeof(collision_glyph_label) - 1u) == 0,
                 "Collision character identity must preserve the copied opaque label");
    copy_test_state(collision_machine, &collision_after);
    memset(collision_glyphs, 0xCC, sizeof(collision_glyphs));
    memset(collision_glyph_label, 0xDD, sizeof(collision_glyph_label) - 1u);
    EXPECT_CLEAN(case_name,
                 collision_after.vdc.character_table != NULL &&
                     collision_after.vdc.character_table[0] == 0x3Cu,
                 "create must own a copy of the Collision glyph bytes");
    collision_identity_capacity = sizeof(collision_character_identity);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_character_identity(
                     collision_machine, &collision_character_identity,
                     &collision_identity_capacity) == ODDYTWO_STATUS_OK &&
                     collision_character_identity.label[0] == 'C' &&
                     collision_character_identity.label_size ==
                         sizeof("Collision glyph table") - 1u,
                 "create must own a copy of the Collision glyph label");

    invalid = collision_config;
    invalid.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_JOYSTICK_FIRMWARE;
    rejected = (oddytwo_machine *)(uintptr_t)1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(&invalid,
                                                        &collision_characters,
                                                        &rejected) ==
                         ODDYTWO_STATUS_UNSUPPORTED && rejected == NULL,
                 "mixed frame IRQ firmware routes must be refused");
    invalid = collision_config;
    invalid.profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244;
    rejected = (oddytwo_machine *)(uintptr_t)1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(&invalid,
                                                        &collision_characters,
                                                        &rejected) ==
                         ODDYTWO_STATUS_UNSUPPORTED && rejected == NULL,
                 "Collision route must reject the non-frame profile");
    invalid = collision_config;
    invalid.board_id = UINT32_MAX;
    rejected = (oddytwo_machine *)(uintptr_t)1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(&invalid,
                                                        &collision_characters,
                                                        &rejected) ==
                         ODDYTWO_STATUS_UNSUPPORTED && rejected == NULL,
                 "Collision route must reject an unsupported board");
    invalid = collision_config;
    invalid.cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    rejected = (oddytwo_machine *)(uintptr_t)1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(&invalid,
                                                        &collision_characters,
                                                        &rejected) ==
                         ODDYTWO_STATUS_UNSUPPORTED && rejected == NULL,
                 "Collision route must reject a mismatched cartridge tuple");
    invalid_collision_characters = collision_characters;
    invalid_collision_characters.route_id = UINT32_MAX;
    rejected = (oddytwo_machine *)(uintptr_t)1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(
                     &collision_config, &invalid_collision_characters,
                     &rejected) == ODDYTWO_STATUS_UNSUPPORTED && rejected == NULL,
                 "Collision route must reject unknown character route IDs");
    rejected = (oddytwo_machine *)(uintptr_t)1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(&collision_config, NULL,
                                                        &rejected) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT && rejected == NULL,
                 "character-aware Collision creation must distinguish a null descriptor");
    invalid_collision_characters = collision_characters;
    invalid_collision_characters.table.size = ODDYTWO_CHARACTER_BYTES - 1u;
    rejected = NULL;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(
                     &collision_config, &invalid_collision_characters,
                     &rejected) == ODDYTWO_STATUS_INVALID_MEDIA && rejected == NULL,
                 "malformed Collision character extents must report INVALID_MEDIA");
    invalid_collision_characters = collision_characters;
    invalid_collision_characters.label = NULL;
    invalid_collision_characters.label_size = 1u;
    rejected = NULL;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(
                     &collision_config, &invalid_collision_characters,
                     &rejected) == ODDYTWO_STATUS_INVALID_MEDIA && rejected == NULL,
                 "malformed Collision labels must report INVALID_MEDIA");

    EXPECT_CLEAN(case_name,
                 run_api_av_to(case_name, collision_machine, 100u,
                               &collision_current),
                 "the admitted Collision machine must advance before refusal checks");
    copy_test_state(collision_machine, &collision_before);
    invalid = collision_config;
    invalid.cartridge.size = ODDYTWO_CARTRIDGE_BYTES - 1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes_with_characters(
                     collision_machine, &invalid, &collision_characters) ==
                         ODDYTWO_STATUS_INVALID_MEDIA,
                 "malformed replacement media must be refused");
    copy_test_state(collision_machine, &collision_after);
    EXPECT_CLEAN(case_name,
                 states_equal(&collision_before, &collision_after),
                 "refused Collision replacement must preserve guest and device state");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(collision_machine,
                                                &collision_config) ==
                         ODDYTWO_STATUS_UNSUPPORTED,
                 "legacy replacement must refuse the Collision tuple without glyph media");

    replacement_glyphs[0] = 0xA5u;
    collision_characters.table.data = replacement_glyphs;
    collision_characters.label = replacement_glyph_label;
    collision_characters.label_size = sizeof(replacement_glyph_label) - 1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes_with_characters(
                     collision_machine, &collision_config,
                     &collision_characters) == ODDYTWO_STATUS_OK,
                 "character-aware replacement must admit the Collision tuple");
    copy_test_state(collision_machine, &collision_after);
    memset(replacement_glyphs, 0xEE, sizeof(replacement_glyphs));
    memset(replacement_glyph_label, 0xEE,
           sizeof(replacement_glyph_label) - 1u);
    collision_identity_capacity = sizeof(collision_character_identity);
    EXPECT_CLEAN(case_name,
                 collision_after.guest_ticks == 0u &&
                     collision_after.vdc.character_table != NULL &&
                     collision_after.vdc.character_table[0] == 0xA5u &&
                     oddytwo_machine_copy_character_identity(
                         collision_machine, &collision_character_identity,
                         &collision_identity_capacity) == ODDYTWO_STATUS_OK &&
                     collision_character_identity.label[0] == 'R' &&
                     collision_character_identity.label_size ==
                         sizeof("Replacement glyphs") - 1u,
                 "replacement must start a fresh epoch with copied glyph and label bytes");

    invalid = config;
    invalid.profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244;
    rejected = (oddytwo_machine *)(uintptr_t)1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&invalid, &rejected) ==
                         ODDYTWO_STATUS_UNSUPPORTED && rejected == NULL,
                 "the joystick firmware route must reject the legacy profile before copying media");
    invalid = config;
    invalid.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM;
    invalid.cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    rejected = (oddytwo_machine *)(uintptr_t)1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&invalid, &rejected) ==
                         ODDYTWO_STATUS_UNSUPPORTED && rejected == NULL,
                 "the frame IRQ profile must reject the legacy reset tuple");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &machine) == ODDYTWO_STATUS_OK &&
                     machine != NULL,
                 "the named joystick firmware tuple must be admitted without character media");

    EXPECT_CLEAN(case_name,
                 run_api_av_to(case_name, machine, 5523u, &current),
                 "the guest must run to the tick before the modeled VBlank edge");
    copy_test_state(machine, &state);
    EXPECT_CLEAN(case_name,
                 state.vdc.frame_irq_enabled != 0u &&
                     state.vdc.frame_irq_pending == 0u &&
                     state.cpu.ram[0x31u] == 0u && state.cpu.trap_latched == 0u,
                 "the frame request must remain clear through tick 5523");

    copy_test_state(machine, &before_refusal);
    invalid = config;
    invalid.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM;
    invalid.cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine, &invalid) ==
                         ODDYTWO_STATUS_UNSUPPORTED,
                 "a mismatched profile and firmware tuple must be refused");
    copy_test_state(machine, &after_refusal);
    EXPECT_CLEAN(case_name,
                 memcmp(&before_refusal, &after_refusal, sizeof(before_refusal)) == 0,
                 "route refusal must preserve the running guest and VDC state");

    EXPECT_CLEAN(case_name,
                 run_api_av_to(case_name, machine, 5524u, &current),
                 "the VBlank edge must be reached at its documented guest tick");
    copy_test_state(machine, &state);
    EXPECT_CLEAN(case_name,
                 state.vdc.frame_irq_pending != 0u && state.cpu.ram[0x31u] == 0u,
                 "the frame request must latch before the guest services it");
    EXPECT_CLEAN(case_name,
                 run_api_av_to(case_name, machine, 5600u, &current),
                 "the guest must enter its external interrupt handler and acknowledge A1h");
    copy_test_state(machine, &state);
    EXPECT_CLEAN(case_name,
                 state.vdc.frame_irq_pending == 0u && state.cpu.ram[0x30u] == 0x0Au &&
                     state.cpu.ram[0x31u] == 1u && state.cpu.irq_active == 0u &&
                     state.cpu.trap_latched == 0u,
                 "A1h bit 3 must report the latched frame request and clear it on read");

    EXPECT_CLEAN(case_name,
                 run_api_av_to(case_name, machine, 5984u, &current) &&
                     consume_api_av_frame(case_name, machine, 1u, 5984u, pixels) &&
                     api_av_frame_irq_pixel_check(case_name, pixels),
                 "the first frame must contain the complete expected low-bit-first sprite");
    EXPECT_CLEAN(case_name,
                 run_api_av_to(case_name, machine, 11506u, &current),
                 "the second frame request must remain clear before the VBlank edge");
    copy_test_state(machine, &state);
    EXPECT_CLEAN(case_name,
                 state.vdc.frame_irq_pending == 0u && state.cpu.ram[0x31u] == 1u,
                 "the acknowledged frame request must not repeat before the next frame");
    EXPECT_CLEAN(case_name,
                 run_api_av_to(case_name, machine, 11507u, &current),
                 "the next modeled VBlank edge must latch another request");
    copy_test_state(machine, &state);
    EXPECT_CLEAN(case_name,
                 state.vdc.frame_irq_pending != 0u,
                 "each frame must raise one new request at the same raster phase");
    EXPECT_CLEAN(case_name,
                 run_api_av_to(case_name, machine, 11600u, &current),
                 "the guest must acknowledge the second frame request");
    copy_test_state(machine, &state);
    EXPECT_CLEAN(case_name,
                 state.vdc.frame_irq_pending == 0u && state.cpu.ram[0x30u] == 0x0Au &&
                     state.cpu.ram[0x31u] == 2u,
                 "the second A1h read must clear its request and count exactly once");
    EXPECT_CLEAN(case_name,
                 run_api_av_to(case_name, machine, 11967u, &current) &&
                     consume_api_av_frame(case_name, machine, 2u, 11967u,
                                          second_pixels) &&
                     api_av_frame_irq_pixel_check(case_name, second_pixels) &&
                     memcmp(pixels, second_pixels, sizeof(pixels)) == 0,
                 "the next complete frame must retain the guest-owned sprite pixels");

cleanup:
    oddytwo_machine_destroy(machine);
    oddytwo_machine_destroy(collision_machine);
    if (rejected != (oddytwo_machine *)(uintptr_t)1u) {
        oddytwo_machine_destroy(rejected);
    }
    return failed;
}

static int api_av_build_character_cartridge(
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES])
{
    api_av_guest_program program;
    memset(&program, 0, sizeof(program));
    api_av_emit_immediate(&program, 0x23u, 0xB7u);
    api_av_emit_one(&program, 0x39u); /* Select the VDC through P1. */
    api_av_write_vdc(&program, 0x24u, 0x29u); /* Y bit zero is discarded. */
    api_av_write_vdc(&program, 0x25u, 0x08u);
    api_av_write_vdc(&program, 0x26u, 0x2Bu);
    api_av_write_vdc(&program, 0x27u, 0xF4u); /* Upper color bits are discarded. */
    api_av_write_vdc(&program, 0x3Cu, 0x29u);
    api_av_write_vdc(&program, 0x3Du, 0x0Bu);
    api_av_write_vdc(&program, 0x3Eu, 0x4Bu);
    api_av_write_vdc(&program, 0x3Fu, 0xF5u);
    api_av_write_vdc(&program, 0xA0u, 0x20u); /* Foreground enable. */
    api_av_write_vdc(&program, 0x24u, 0x70u); /* Must be ignored while enabled. */

    size_t loop_address = 7u + program.count;
    if (program.overflow != 0 || loop_address > UINT8_MAX ||
        program.count + 2u > sizeof(program.bytes)) return 0;

    memcpy(cartridge, cartridge_image, ODDYTWO_CARTRIDGE_BYTES);
    cartridge[6u] = 0x07u;
    memcpy(&cartridge[7u], program.bytes, program.count);
    cartridge[7u + program.count] = 0x04u; /* JMP within cartridge page. */
    cartridge[8u + program.count] = (uint8_t)loop_address;
    return 1;
}

static int api_av_copy_character_identity(
    const oddytwo_machine *machine,
    oddytwo_character_identity *identity)
{
    size_t capacity = sizeof(*identity);
    memset(identity, 0, sizeof(*identity));
    return oddytwo_machine_copy_character_identity(machine, identity, &capacity) ==
               ODDYTWO_STATUS_OK && capacity == sizeof(*identity);
}

static int api_av_character_create_refusal(
    const char *case_name,
    const oddytwo_machine_config *config,
    const oddytwo_character_descriptor *characters,
    oddytwo_status expected,
    const char *message)
{
    oddytwo_machine *created = NULL;
    oddytwo_status status = oddytwo_machine_create_with_characters(
        config, characters, &created);
    if (created != NULL) oddytwo_machine_destroy(created);
    return expect_true(case_name, status == expected && created == NULL, message);
}

static int api_av_character_audio_equal(const oddytwo_audio_sample *left,
                                         const oddytwo_audio_sample *right)
{
    return left->sequence == right->sequence &&
           left->guest_tick == right->guest_tick && left->value == right->value;
}

static int api_av_character_media_and_render(const char *case_name)
{
    int failed = 0;
    oddytwo_machine *machine = NULL;
    oddytwo_machine *control = NULL;
    oddytwo_machine *legacy = NULL;
    oddytwo_machine *rejected = NULL;
    oddytwo_machine_config config;
    oddytwo_character_descriptor characters;
    oddytwo_character_descriptor invalid;
    oddytwo_character_identity identity_before;
    oddytwo_character_identity identity_after;
    oddytwo_character_identity short_identity;
    oddytwo_machine_test_state state_before;
    oddytwo_machine_test_state state_after;
    oddytwo_run_result machine_run;
    oddytwo_run_result control_run;
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t character_source[ODDYTWO_CHARACTER_BYTES] = {0};
    uint8_t oversized_table[ODDYTWO_CHARACTER_BYTES + 1u] = {0};
    uint8_t replacement_source[ODDYTWO_CHARACTER_BYTES] = {0};
    uint8_t character_label[ODDYTWO_ID_LABEL_MAX_BYTES];
    uint8_t oversized_label[ODDYTWO_ID_LABEL_CAPACITY] = {0};
    uint8_t first_pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    uint8_t control_pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    uint8_t replacement_pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    uint8_t legacy_pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_audio_sample machine_audio[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    oddytwo_audio_sample control_audio[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    size_t machine_audio_count = 0u;
    size_t control_audio_count = 0u;

    EXPECT_CLEAN(case_name,
                 api_av_build_character_cartridge(cartridge),
                 "literal character guest program did not fit its bounded cartridge");
    make_config(&config, shim_image, sizeof(shim_image), cartridge, sizeof(cartridge),
                (const uint8_t *)"character shim", 14u,
                (const uint8_t *)"character guest", 15u);
    character_source[0x03Fu] = 0xA0u;
    character_source[0x040u] = 0xC0u;
    character_source[0x15Fu] = 0xA0u;
    character_source[0x160u] = 0xC0u;
    replacement_source[0x15Fu] = 0x40u;
    for (size_t index = 0u; index < sizeof(character_label); ++index) {
        character_label[index] = (uint8_t)(0x20u + index);
    }
    character_label[7u] = 0u;
    characters.route_id = ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE;
    characters.table.data = character_source;
    characters.table.size = sizeof(character_source);
    characters.label = character_label;
    characters.label_size = sizeof(character_label);

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create(&config, &legacy) == ODDYTWO_STATUS_OK &&
                     legacy != NULL,
                 "legacy creation must remain valid without character media");
    rejected = legacy;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(&config, NULL, &rejected) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT && rejected == NULL,
                 "character-aware creation must reject a null descriptor and clear its output handle");

    invalid = characters;
    invalid.route_id = UINT32_MAX;
    EXPECT_CLEAN(case_name,
                 api_av_character_create_refusal(case_name, &config, &invalid,
                     ODDYTWO_STATUS_UNSUPPORTED,
                     "unsupported character route must have a distinct refusal status"),
                 "unsupported character route check failed");
    invalid = characters;
    invalid.table.size = ODDYTWO_CHARACTER_BYTES - 1u;
    EXPECT_CLEAN(case_name,
                 api_av_character_create_refusal(case_name, &config, &invalid,
                     ODDYTWO_STATUS_INVALID_MEDIA,
                     "511-byte character table must be rejected"),
                 "short table extent check failed");
    invalid.table.size = ODDYTWO_CHARACTER_BYTES + 1u;
    invalid.table.data = oversized_table;
    EXPECT_CLEAN(case_name,
                 api_av_character_create_refusal(case_name, &config, &invalid,
                     ODDYTWO_STATUS_INVALID_MEDIA,
                     "513-byte character table must be rejected"),
                 "long table extent check failed");
    invalid = characters;
    invalid.table.data = NULL;
    EXPECT_CLEAN(case_name,
                 api_av_character_create_refusal(case_name, &config, &invalid,
                     ODDYTWO_STATUS_INVALID_MEDIA,
                     "null character table data must be rejected"),
                 "null table data check failed");
    invalid = characters;
    invalid.label = NULL;
    EXPECT_CLEAN(case_name,
                 api_av_character_create_refusal(case_name, &config, &invalid,
                     ODDYTWO_STATUS_INVALID_MEDIA,
                     "positive opaque label length requires readable storage"),
                 "null positive label check failed");
    invalid = characters;
    invalid.label = oversized_label;
    invalid.label_size = sizeof(oversized_label);
    EXPECT_CLEAN(case_name,
                 api_av_character_create_refusal(case_name, &config, &invalid,
                     ODDYTWO_STATUS_INVALID_MEDIA,
                     "64-byte opaque labels exceed the fixed identity capacity"),
                 "oversized opaque label check failed");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(&config, &characters,
                                                        &machine) == ODDYTWO_STATUS_OK &&
                     machine != NULL,
                 "character-aware creation with exact media extents failed");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_with_characters(&config, &characters,
                                                        &control) == ODDYTWO_STATUS_OK &&
                     control != NULL,
                 "paired character route creation failed");
    memset(character_source, 0xCC, sizeof(character_source));
    memset(character_label, 0xDD, sizeof(character_label));

    size_t identity_capacity = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_character_identity(machine, NULL,
                                                         &identity_capacity) ==
                         ODDYTWO_STATUS_OK &&
                     identity_capacity == sizeof(oddytwo_character_identity),
                 "null identity output must discover the required capacity");
    memset(&short_identity, 0xA5, sizeof(short_identity));
    identity_capacity = sizeof(short_identity) - 1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_character_identity(machine, &short_identity,
                                                         &identity_capacity) ==
                         ODDYTWO_STATUS_BUFFER_TOO_SMALL &&
                     identity_capacity == sizeof(short_identity),
                 "undersized identity output must report the required capacity");
    for (size_t index = 0u; index < sizeof(short_identity); ++index) {
        EXPECT_CLEAN(case_name,
                     ((const uint8_t *)&short_identity)[index] == 0xA5u,
                     "undersized identity output must remain untouched");
    }
    EXPECT_CLEAN(case_name,
                 api_av_copy_character_identity(machine, &identity_before) &&
                     identity_before.route_id == ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE &&
                     identity_before.label_size == ODDYTWO_ID_LABEL_MAX_BYTES &&
                     identity_before.label[0] == 0x20u && identity_before.label[7] == 0u &&
                     identity_before.label[62] == 0x5Eu,
                 "copied identity must retain the exact route and opaque embedded-zero label bytes");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 5984u, 5984u, &machine_run) ==
                         ODDYTWO_STATUS_OK &&
                     machine_run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     machine_run.guest_ticks == 5984u &&
                     oddytwo_machine_run_until(control, 5984u, 5984u, &control_run) ==
                         ODDYTWO_STATUS_OK &&
                     control_run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     control_run.guest_ticks == 5984u,
                 "paired character guests must reach the first published frame");
    copy_test_state(machine, &state_before);
    EXPECT_CLEAN(case_name,
                 state_before.vdc.character_table != NULL &&
                     state_before.vdc.regular_character[5][0] == 0x28u &&
                     state_before.vdc.display_control == 0x20u,
                 "guest must program the regular object and enable foreground output");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_reset(machine) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_reset(control) == ODDYTWO_STATUS_OK,
                 "warm reset on both paired routes must succeed");
    copy_test_state(machine, &state_after);
    EXPECT_CLEAN(case_name,
                 state_before.guest_ticks == state_after.guest_ticks &&
                     memcmp(&state_before.vdc, &state_after.vdc,
                            sizeof(state_before.vdc)) == 0,
                 "warm reset must preserve character view, VDC registers, raster and pending output");

    invalid = characters;
    invalid.table.size = ODDYTWO_CHARACTER_BYTES - 1u;
    copy_test_state(machine, &state_before);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes_with_characters(machine, &config,
                                                                &invalid) ==
                         ODDYTWO_STATUS_INVALID_MEDIA,
                 "malformed character replacement must be refused");
    copy_test_state(machine, &state_after);
    EXPECT_CLEAN(case_name,
                 states_equal(&state_before, &state_after) &&
                     api_av_copy_character_identity(machine, &identity_after) &&
                     memcmp(&identity_before, &identity_after,
                            sizeof(identity_before)) == 0,
                 "malformed replacement must preserve media identity and pending continuation");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes_with_characters(machine, &config,
                                                                NULL) ==
                         ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "character-aware replacement must reject a null descriptor");
    copy_test_state(machine, &state_after);
    EXPECT_CLEAN(case_name,
                 states_equal(&state_before, &state_after),
                 "null descriptor refusal must preserve pending guest and output state");
    invalid = characters;
    invalid.route_id = UINT32_MAX;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes_with_characters(machine, &config,
                                                                &invalid) ==
                         ODDYTWO_STATUS_UNSUPPORTED,
                 "unsupported character replacement must be refused separately");
    copy_test_state(machine, &state_after);
    EXPECT_CLEAN(case_name,
                 states_equal(&state_before, &state_after) &&
                     api_av_copy_character_identity(machine, &identity_after) &&
                     memcmp(&identity_before, &identity_after,
                            sizeof(identity_before)) == 0,
                 "unsupported replacement must preserve media identity and pending continuation");

    EXPECT_CLEAN(case_name,
                 consume_api_av_frame(case_name, machine, 1u, 5984u, first_pixels) &&
                     consume_api_av_frame(case_name, control, 1u, 5984u, control_pixels) &&
                     memcmp(first_pixels, control_pixels, sizeof(first_pixels)) == 0,
                 "paired output must agree after refused replacements and warm reset");
    EXPECT_CLEAN(case_name,
                 first_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u] == 10u &&
                     first_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 27u] == 10u &&
                     first_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 28u] == 0u &&
                     first_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 30u] == 10u &&
                     first_pixels[41u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u] == 10u &&
                     first_pixels[42u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u] == 10u &&
                     first_pixels[42u * ODDYTWO_VIDEO_STRIDE_BYTES + 28u] == 10u &&
                     first_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 32u] == 10u &&
                     first_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 34u] == 0u &&
                     first_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 36u] == 10u &&
                     first_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 34u] == 0u,
                 "owned bytes must render position, source rows, MSB order, color, transparency, and the second character");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 11967u, 5983u, &machine_run) ==
                         ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(control, 11967u, 5983u, &control_run) ==
                         ODDYTWO_STATUS_OK &&
                     machine_run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     control_run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     machine_run.guest_ticks == control_run.guest_ticks &&
                     machine_run.work_units == control_run.work_units &&
                     consume_api_av_frame(case_name, machine, 2u, 11967u, first_pixels) &&
                     consume_api_av_frame(case_name, control, 2u, 11967u,
                                          control_pixels) &&
                     memcmp(first_pixels, control_pixels, sizeof(first_pixels)) == 0,
                 "paired bounded continuation and second frame must remain equal after refusal");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_read_audio(machine, machine_audio,
                                            ODDYTWO_AUDIO_QUEUE_CAPACITY,
                                            &machine_audio_count) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_read_audio(control, control_audio,
                                                ODDYTWO_AUDIO_QUEUE_CAPACITY,
                                                &control_audio_count) == ODDYTWO_STATUS_OK &&
                     machine_audio_count == control_audio_count &&
                     machine_audio_count > 0u,
                 "paired route audio must remain readable after refused replacement");
    for (size_t index = 0u; index < machine_audio_count; ++index) {
        EXPECT_CLEAN(case_name,
                     api_av_character_audio_equal(&machine_audio[index],
                                                  &control_audio[index]),
                     "paired route audio must continue with identical records");
    }

    replacement_source[0x040u] = 0x00u;
    invalid.route_id = ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE;
    invalid.table.data = replacement_source;
    invalid.table.size = sizeof(replacement_source);
    invalid.label = NULL;
    invalid.label_size = 0u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes_with_characters(machine, &config,
                                                                &invalid) == ODDYTWO_STATUS_OK,
                 "valid zero-label character replacement must start a cold epoch");
    memset(replacement_source, 0xEE, sizeof(replacement_source));
    copy_test_state(machine, &state_after);
    EXPECT_CLEAN(case_name,
                 state_after.guest_ticks == 0u && state_after.vdc.raster_line == 0u &&
                     state_after.vdc.raster_dot == 0u &&
                     state_after.vdc.display_control == 0u &&
                     state_after.vdc.regular_character[0][0] == 0u &&
                     state_after.vdc.character_table != NULL &&
                     api_av_copy_character_identity(machine, &identity_after) &&
                     identity_after.route_id == ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE &&
                     identity_after.label_size == 0u,
                 "successful replacement must copy the new bytes, clear VDC state, and keep zero label size");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 5984u, 5984u, &machine_run) ==
                         ODDYTWO_STATUS_OK &&
                     consume_api_av_frame(case_name, machine, 1u, 5984u,
                                          replacement_pixels) &&
                     replacement_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u] == 0u &&
                     replacement_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 32u] == 0u &&
                     replacement_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 34u] == 10u &&
                     replacement_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 35u] == 10u &&
                     replacement_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 36u] == 0u,
                 "replacement bytes must preserve the high pointer bit and render the changed horizontal bit");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes(machine, &config) == ODDYTWO_STATUS_OK,
                 "legacy route replacement must remain available after character media");
    copy_test_state(machine, &state_after);
    EXPECT_CLEAN(case_name,
                 state_after.guest_ticks == 0u && state_after.vdc.character_table == NULL &&
                     api_av_copy_character_identity(machine, &identity_after) &&
                     identity_after.route_id == 0u && identity_after.label_size == 0u,
                 "legacy replacement must start a cold epoch with absent character identity");
    for (size_t index = 0u; index < sizeof(identity_after.label); ++index) {
        EXPECT_CLEAN(case_name, identity_after.label[index] == 0u,
                     "absent character identity must have zeroed label storage");
    }
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 5984u, 5984u, &machine_run) ==
                         ODDYTWO_STATUS_OK &&
                     consume_api_av_frame(case_name, machine, 1u, 5984u, legacy_pixels) &&
                     legacy_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u] == 0u &&
                     legacy_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 28u] == 0u,
                 "legacy replacement must continue without selecting a character table");

    identity_capacity = sizeof(identity_after);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_character_identity(legacy, &identity_after,
                                                         &identity_capacity) ==
                         ODDYTWO_STATUS_OK && identity_after.route_id == 0u &&
                     identity_after.label_size == 0u,
                 "legacy creation must report absent character identity");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(legacy, 5984u, 5984u, &machine_run) ==
                         ODDYTWO_STATUS_OK &&
                     consume_api_av_frame(case_name, legacy, 1u, 5984u,
                                          legacy_pixels) &&
                     legacy_pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u] == 0u,
                 "legacy creation must run with a null character view");

cleanup:
    oddytwo_machine_destroy(machine);
    oddytwo_machine_destroy(control);
    oddytwo_machine_destroy(legacy);
    return failed == 0;
}

static int create_api_av_partition_guest(oddytwo_machine **out_machine)
{
    static const uint8_t shape = 0x80u;
    api_av_guest_program program;
    memset(&program, 0, sizeof(program));
    api_av_emit_immediate(&program, 0x23u, 0xB3u);
    api_av_emit_one(&program, 0x39u); /* select VDC and enable P2 keyboard pins */
    api_av_emit_immediate(&program, 0x23u, 0xF8u);
    api_av_emit_one(&program, 0x3Au); /* select keyboard row 0 */
    api_av_emit_one(&program, 0x0Au); /* read electrical P2 snapshot */
    api_av_emit_immediate(&program, 0xB8u, 0x20u);
    api_av_emit_one(&program, 0xA0u); /* preserve the input byte in guest RAM */
    api_av_emit_immediate(&program, 0xB8u, 0xA3u);
    api_av_emit_one(&program, 0x90u); /* input-derived background color */

    api_av_write_vdc(&program, 0xA7u, 0x01u);
    api_av_write_vdc(&program, 0xA8u, 0x02u);
    api_av_write_vdc(&program, 0xA9u, 0x03u);
    api_av_write_vdc(&program, 0xAAu, 0xAFu);
    api_av_write_vdc(&program, 0xA2u, 0x30u);
    api_av_write_vdc(&program, 0x00u, 72u);
    api_av_write_vdc(&program, 0x01u, 8u);
    api_av_write_vdc(&program, 0x02u, 0x08u);
    api_av_write_vdc(&program, 0x80u, shape);
    api_av_write_vdc(&program, 0xC0u, 0x01u);
    api_av_write_vdc(&program, 0xE0u, 0x01u);
    api_av_write_vdc(&program, 0xA0u, 0x2Cu); /* display, grid, service enable */
    api_av_emit_immediate(&program, 0x23u, 0x5Au);
    api_av_emit_immediate(&program, 0xB8u, 0x21u);
    api_av_emit_one(&program, 0xA0u);
    api_av_emit_one(&program, 0x05u); /* EN I */
    uint8_t loop = (uint8_t)(7u + program.count);
    api_av_emit_immediate(&program, 0x84u, loop); /* cartridge-bank JMP loop */
    if (program.overflow != 0 || program.count > ODDYTWO_CARTRIDGE_BYTES - 7u) return 0;

    uint8_t shim[ODDYTWO_SHIM_BYTES] = {0};
    shim[0] = 0x84u;
    shim[1] = 0x00u;
    shim[3] = 0x04u;
    shim[4] = 0x40u;
    /* Repeated external-service ISR: snapshot/ack A1 and increment RAM[31]. */
    shim[0x40u] = 0x15u; /* DIS I */
    shim[0x41u] = 0xB8u; shim[0x42u] = 0xA1u;
    shim[0x43u] = 0x80u; /* IN A,@R0 reads A1 before acknowledging */
    shim[0x44u] = 0xB8u; shim[0x45u] = 0x30u;
    shim[0x46u] = 0xA0u;
    shim[0x47u] = 0xB8u; shim[0x48u] = 0x31u;
    shim[0x49u] = 0xF0u; /* MOV A,@R0 */
    shim[0x4Au] = 0x17u; /* INC A */
    shim[0x4Bu] = 0xB8u; shim[0x4Cu] = 0x31u;
    shim[0x4Du] = 0xA0u;
    shim[0x4Eu] = 0x05u; /* Re-enable after the A1 acknowledgement. */
    shim[0x4Fu] = 0x93u; /* RETR */

    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memcpy(cartridge, cartridge_image, sizeof(cartridge));
    cartridge[6u] = 0x07u;
    memcpy(&cartridge[7u], program.bytes, program.count);
    static const uint8_t shim_label[] = "partition A/V shim";
    static const uint8_t cart_label[] = "input-driven A/V guest";
    oddytwo_machine_config config;
    make_config(&config, shim, sizeof(shim), cartridge, sizeof(cartridge),
                shim_label, sizeof(shim_label) - 1u,
                cart_label, sizeof(cart_label) - 1u);
    return oddytwo_machine_create(&config, out_machine) == ODDYTWO_STATUS_OK &&
           *out_machine != NULL;
}

static int api_av_frame_boundary(uint64_t tick)
{
    return tick == 5984u || tick == 11967u || tick == 17950u || tick == 23933u;
}

static int api_av_append_frame(const char *case_name, oddytwo_machine *machine,
                               api_av_partition_trace *trace)
{
    size_t capacity = 0u;
    oddytwo_video_frame_info info;
    oddytwo_status status = oddytwo_machine_copy_video(machine, NULL, &capacity, &info);
    if (status == ODDYTWO_STATUS_NO_DATA) return 1;
    if (status != ODDYTWO_STATUS_OK || capacity != ODDYTWO_VIDEO_FRAME_BYTES ||
        trace->frame_count >= 4u) {
        fprintf(stderr, "%s: frame_query_mismatch status=%u capacity=%zu count=%zu\n",
                case_name, (unsigned)status, capacity, trace->frame_count);
        return 0;
    }
    uint8_t *destination = trace->frames +
                           trace->frame_count * ODDYTWO_VIDEO_FRAME_BYTES;
    capacity = ODDYTWO_VIDEO_FRAME_BYTES;
    oddytwo_video_frame_info copied_info;
    if (oddytwo_machine_copy_video(machine, destination, &capacity, &copied_info) !=
            ODDYTWO_STATUS_OK || capacity != ODDYTWO_VIDEO_FRAME_BYTES ||
        copied_info.sequence != info.sequence ||
        copied_info.completion_guest_tick != info.completion_guest_tick) {
        fprintf(stderr, "%s: frame_copy_mismatch sequence=%llu tick=%llu\n",
                case_name, (unsigned long long)copied_info.sequence,
                (unsigned long long)copied_info.completion_guest_tick);
        return 0;
    }
    trace->frame_info[trace->frame_count++] = copied_info;
    return 1;
}

static int api_av_append_audio(const char *case_name, oddytwo_machine *machine,
                               api_av_partition_trace *trace, size_t maximum)
{
    size_t available = 0u;
    oddytwo_status status = oddytwo_machine_read_audio(machine, NULL, 0u, &available);
    if ((available == 0u && status != ODDYTWO_STATUS_NO_DATA) ||
        (available != 0u && status != ODDYTWO_STATUS_OK)) {
        fprintf(stderr, "%s: audio_query_mismatch status=%u count=%zu\n",
                case_name, (unsigned)status, available);
        return 0;
    }
    if (maximum < available) available = maximum;
    if (available == 0u) return 1;
    if (trace->sample_count + available >
        sizeof(trace->samples) / sizeof(trace->samples[0])) return 0;
    oddytwo_audio_sample drained[ODDYTWO_AUDIO_QUEUE_CAPACITY];
    size_t copied = 0u;
    if (oddytwo_machine_read_audio(machine, drained, available, &copied) !=
            ODDYTWO_STATUS_OK || copied != available) {
        fprintf(stderr, "%s: audio_drain_mismatch expected=%zu actual=%zu\n",
                case_name, available, copied);
        return 0;
    }
    for (size_t index = 0u; index < copied; ++index) {
        trace->samples[trace->sample_count++] = drained[index];
    }
    return 1;
}

static int api_av_collect(const char *case_name, oddytwo_machine *machine,
                          api_av_partition_trace *trace, size_t audio_max,
                          int drain_frame_first)
{
    if (drain_frame_first != 0) {
        return api_av_append_frame(case_name, machine, trace) &&
               api_av_append_audio(case_name, machine, trace, audio_max);
    }
    return api_av_append_audio(case_name, machine, trace, audio_max) &&
           api_av_append_frame(case_name, machine, trace);
}

static void api_av_add_progress(api_av_partition_trace *trace,
                                const oddytwo_run_result *run)
{
    trace->guest_ticks += run->guest_ticks;
    trace->work_units += run->work_units;
    trace->instructions += run->instructions;
    trace->applied_input_events += run->applied_input_events;
}

static int api_av_run_until(const char *case_name, oddytwo_machine *machine,
                            api_av_partition_trace *trace, uint64_t target,
                            uint64_t work_limit, oddytwo_run_result *out_run)
{
    if (oddytwo_machine_run_until(machine, target, work_limit, out_run) !=
        ODDYTWO_STATUS_OK) {
        fprintf(stderr, "%s: run_until_status_failure target=%llu\n",
                case_name, (unsigned long long)target);
        return 0;
    }
    api_av_add_progress(trace, out_run);
    return 1;
}

static int api_av_run_full_pressure(const char *case_name, oddytwo_machine *machine,
                                    api_av_partition_trace *trace)
{
    oddytwo_run_result run;
    for (size_t attempt = 0u; attempt < 8u; ++attempt) {
        oddytwo_machine_test_state state;
        copy_test_state(machine, &state);
        if (state.guest_ticks == 23933u) return 1;
        if (!api_av_run_until(case_name, machine, trace, 23933u,
                              23933u - state.guest_ticks, &run)) return 0;
        if (run.stop_reason == ODDYTWO_STOP_TARGET_REACHED) return 1;
        if (run.stop_reason != ODDYTWO_STOP_OUTPUT_PRESSURE ||
            (run.guest_ticks == 0u && run.work_units != 0u)) {
            fprintf(stderr, "%s: full_run_stop_mismatch tick=%llu stop=%u\n",
                    case_name, (unsigned long long)state.guest_ticks,
                    (unsigned)run.stop_reason);
            return 0;
        }
        copy_test_state(machine, &state);
        ++trace->pressure_stops;
        if (state.cpu.instruction_debt != 0u) trace->pressure_with_debt = 1;
        else trace->pressure_without_debt = 1;
        if (state.guest_ticks == 23932u && state.vdc.completed_valid != 0u &&
            state.vdc.audio_count == ODDYTWO_AUDIO_QUEUE_CAPACITY) {
            trace->coincident_full_stop = 1;
        }
        size_t old_frames = trace->frame_count;
        size_t old_samples = trace->sample_count;
        int drained = 0;
        if (state.guest_ticks == 23386u &&
            state.vdc.audio_count == ODDYTWO_AUDIO_QUEUE_CAPACITY) {
            /* Keep frame 3 pending; free exactly six slots to refill at 23932. */
            drained = api_av_append_audio(case_name, machine, trace, 6u);
        } else if (state.guest_ticks == 23932u &&
                   state.vdc.completed_valid != 0u &&
                   state.vdc.audio_count == ODDYTWO_AUDIO_QUEUE_CAPACITY) {
            drained = api_av_append_frame(case_name, machine, trace);
        } else if (state.vdc.completed_valid != 0u) {
            drained = api_av_append_frame(case_name, machine, trace);
        } else {
            drained = api_av_append_audio(case_name, machine, trace,
                                          ODDYTWO_AUDIO_QUEUE_CAPACITY);
        }
        if (!drained ||
            (old_frames == trace->frame_count && old_samples == trace->sample_count)) {
            fprintf(stderr, "%s: pressure_stop_without_drainable_output tick=%llu\n",
                    case_name, (unsigned long long)state.guest_ticks);
            return 0;
        }
    }
    fprintf(stderr, "%s: pressure_resume_attempt_limit\n", case_name);
    return 0;
}

static int api_av_run_one_tick(const char *case_name, oddytwo_machine *machine,
                               api_av_partition_trace *trace)
{
    for (uint64_t target = 1u; target <= 23933u; ++target) {
        oddytwo_run_result run;
        if (!api_av_run_until(case_name, machine, trace, target, 1u, &run)) return 0;
        while (run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE) {
            size_t old_frames = trace->frame_count;
            size_t old_samples = trace->sample_count;
            if (!api_av_collect(case_name, machine, trace,
                                ODDYTWO_AUDIO_QUEUE_CAPACITY, 0) ||
                (old_frames == trace->frame_count && old_samples == trace->sample_count)) {
                fprintf(stderr, "%s: one_tick_pressure_without_output\n", case_name);
                return 0;
            }
            if (!api_av_run_until(case_name, machine, trace, target, 1u, &run)) return 0;
        }
        if (run.stop_reason != ODDYTWO_STOP_TARGET_REACHED || run.guest_ticks != 1u) {
            fprintf(stderr, "%s: one_tick_progress_mismatch target=%llu ticks=%llu stop=%u\n",
                    case_name, (unsigned long long)target,
                    (unsigned long long)run.guest_ticks, (unsigned)run.stop_reason);
            return 0;
        }
        if (target % ODDYTWO_AUDIO_SAMPLE_PERIOD_TICKS == 0u ||
            api_av_frame_boundary(target)) {
            if (!api_av_collect(case_name, machine, trace,
                                ODDYTWO_AUDIO_QUEUE_CAPACITY, 0)) return 0;
        }
    }
    return 1;
}

static int api_av_run_irregular(const char *case_name, oddytwo_machine *machine,
                                api_av_partition_trace *trace)
{
    static const uint64_t steps[] = {17u, 89u, 1u, 364u, 553u, 5524u, 91u, 7u, 1024u};
    uint64_t current = 0u;
    size_t turn = 0u;
    while (current < 23933u) {
        uint64_t step = steps[turn % (sizeof(steps) / sizeof(steps[0]))];
        uint64_t target = current + step;
        if (target > 23933u) target = 23933u;
        oddytwo_run_result run;
        if (!api_av_run_until(case_name, machine, trace, target,
                              target - current, &run)) return 0;
        while (run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE) {
            size_t old_frames = trace->frame_count;
            size_t old_samples = trace->sample_count;
            if (!api_av_collect(case_name, machine, trace,
                                ODDYTWO_AUDIO_QUEUE_CAPACITY, 1) ||
                (old_frames == trace->frame_count && old_samples == trace->sample_count)) {
                fprintf(stderr, "%s: irregular_pressure_without_output\n", case_name);
                return 0;
            }
            oddytwo_machine_test_state state;
            copy_test_state(machine, &state);
            if (!api_av_run_until(case_name, machine, trace, target,
                                  target - state.guest_ticks, &run)) return 0;
        }
        if (run.stop_reason != ODDYTWO_STOP_TARGET_REACHED) {
            fprintf(stderr, "%s: irregular_stop_mismatch target=%llu stop=%u\n",
                    case_name, (unsigned long long)target,
                    (unsigned)run.stop_reason);
            return 0;
        }
        current = target;
        if (!api_av_collect(case_name, machine, trace, (turn % 5u) + 1u, 1)) return 0;
        ++turn;
    }
    return 1;
}

static int api_cpu_semantic_equal(const oddytwo_cpu *left, const oddytwo_cpu *right)
{
    return left->bus.read_program == right->bus.read_program &&
           left->bus.read_bus == right->bus.read_bus &&
           left->bus.write_bus == right->bus.write_bus &&
           left->bus.read_port_pins == right->bus.read_port_pins &&
           left->bus.write_port == right->bus.write_port &&
           left->bus.read_test_pin == right->bus.read_test_pin &&
           left->bus.read_external_data == right->bus.read_external_data &&
           left->bus.write_external_data == right->bus.write_external_data &&
           memcmp(left->ram, right->ram, sizeof(left->ram)) == 0 &&
           left->accumulator == right->accumulator && left->psw == right->psw &&
           left->flag1 == right->flag1 && left->memory_bank == right->memory_bank &&
           left->p1_latch == right->p1_latch && left->p2_latch == right->p2_latch &&
           left->bus_latch == right->bus_latch && left->timer == right->timer &&
           left->timer_prescaler == right->timer_prescaler &&
           left->counter_ticks_since_edge == right->counter_ticks_since_edge &&
           left->timer_running == right->timer_running &&
           left->counter_running == right->counter_running &&
           left->t1_previous == right->t1_previous &&
           left->timer_overflow == right->timer_overflow &&
           left->timer_irq_pending == right->timer_irq_pending &&
           left->external_interrupt_enabled == right->external_interrupt_enabled &&
           left->timer_interrupt_enabled == right->timer_interrupt_enabled &&
           left->irq_active == right->irq_active && left->irq_kind == right->irq_kind &&
           left->instruction_debt == right->instruction_debt && left->pc == right->pc &&
           left->trap_latched == right->trap_latched && left->trap_pc == right->trap_pc &&
           left->trap_opcode == right->trap_opcode;
}

static int api_input_state_equal(const oddytwo_input_state *left,
                                 const oddytwo_input_state *right)
{
    return memcmp(left->keyboard_rows, right->keyboard_rows,
                  sizeof(left->keyboard_rows)) == 0 &&
           memcmp(left->joystick_ports, right->joystick_ports,
                  sizeof(left->joystick_ports)) == 0;
}

static int api_audio_sample_equal(const oddytwo_audio_sample *left,
                                  const oddytwo_audio_sample *right)
{
    return left->sequence == right->sequence && left->guest_tick == right->guest_tick &&
           left->value == right->value;
}

static int api_vdc_semantic_equal(const oddytwo_vdc *left,
                                  const oddytwo_vdc *right)
{
    if (memcmp(left->sprite_y, right->sprite_y, sizeof(left->sprite_y)) != 0 ||
        memcmp(left->sprite_x, right->sprite_x, sizeof(left->sprite_x)) != 0 ||
        memcmp(left->sprite_attribute, right->sprite_attribute,
               sizeof(left->sprite_attribute)) != 0 ||
        memcmp(left->sprite_shape, right->sprite_shape, sizeof(left->sprite_shape)) != 0 ||
        memcmp(left->grid_horizontal, right->grid_horizontal,
               sizeof(left->grid_horizontal)) != 0 ||
        memcmp(left->grid_horizontal_ninth, right->grid_horizontal_ninth,
               sizeof(left->grid_horizontal_ninth)) != 0 ||
        memcmp(left->grid_vertical, right->grid_vertical,
               sizeof(left->grid_vertical)) != 0 ||
        left->display_control != right->display_control ||
        left->color_latch != right->color_latch ||
        left->overlap_enable != right->overlap_enable ||
        left->overlap_status != right->overlap_status ||
        left->position_frozen != right->position_frozen ||
        left->sound_service_pending != right->sound_service_pending ||
        left->latched_beam_x != right->latched_beam_x ||
        left->latched_beam_y != right->latched_beam_y ||
        left->sound_control != right->sound_control ||
        left->tone_shift != right->tone_shift || left->shifted_bit != right->shifted_bit ||
        left->sound_service_count != right->sound_service_count ||
        left->sample_phase != right->sample_phase ||
        left->low_rate_phase != right->low_rate_phase ||
        left->raster_line != right->raster_line || left->raster_dot != right->raster_dot ||
        memcmp(left->working, right->working, sizeof(left->working)) != 0 ||
        memcmp(left->completed, right->completed, sizeof(left->completed)) != 0 ||
        left->completed_info.sequence != right->completed_info.sequence ||
        left->completed_info.completion_guest_tick !=
            right->completed_info.completion_guest_tick ||
        left->completed_valid != right->completed_valid ||
        left->frame_sequence != right->frame_sequence ||
        left->audio_count != right->audio_count ||
        left->audio_sequence != right->audio_sequence) return 0;
    for (size_t index = 0u; index < left->audio_count; ++index) {
        size_t left_index = (left->audio_head + index) % ODDYTWO_AUDIO_QUEUE_CAPACITY;
        size_t right_index = (right->audio_head + index) % ODDYTWO_AUDIO_QUEUE_CAPACITY;
        if (!api_audio_sample_equal(&left->audio[left_index], &right->audio[right_index])) {
            return 0;
        }
    }
    return 1;
}

static int api_av_logical_state_equal(const oddytwo_machine_test_state *left,
                                      const oddytwo_machine_test_state *right)
{
    if (left->guest_ticks != right->guest_ticks ||
        !api_cpu_semantic_equal(&left->cpu, &right->cpu) ||
        memcmp(left->external_ram, right->external_ram,
               sizeof(left->external_ram)) != 0 ||
        left->vdc_sprite_shape_80 != right->vdc_sprite_shape_80 ||
        left->vdc_display_enabled != right->vdc_display_enabled ||
        !api_input_state_equal(&left->held_input, &right->held_input) ||
        left->input_count != right->input_count ||
        !api_vdc_semantic_equal(&left->vdc, &right->vdc)) return 0;
    for (size_t index = 0u; index < left->input_count; ++index) {
        size_t left_index = (left->input_head + index) % ODDYTWO_INPUT_QUEUE_CAPACITY;
        size_t right_index = (right->input_head + index) % ODDYTWO_INPUT_QUEUE_CAPACITY;
        if (left->input_queue[left_index].guest_tick !=
                right->input_queue[right_index].guest_tick ||
            !api_input_state_equal(&left->input_queue[left_index].state,
                                   &right->input_queue[right_index].state)) return 0;
    }
    return 1;
}

static int case_api_av_partition(void)
{
    const char *case_name = "api_av_partition";
    int failed = 0;
    oddytwo_machine *machines[3] = {NULL, NULL, NULL};
    api_av_partition_trace traces[3];
    memset(traces, 0, sizeof(traces));

    for (size_t index = 0u; index < 3u; ++index) {
        traces[index].frames = calloc(4u, ODDYTWO_VIDEO_FRAME_BYTES);
        traces[index].final_state = calloc(1u, sizeof(*traces[index].final_state));
        EXPECT_CLEAN(case_name,
                     traces[index].frames != NULL && traces[index].final_state != NULL &&
                         create_api_av_partition_guest(&machines[index]),
                     "partition trace buffers and public guest route must initialize");
        oddytwo_input_event event = {0};
        event.guest_tick = 0u;
        event.state.keyboard_rows[0] = 0x01u;
        EXPECT_CLEAN(case_name,
                     oddytwo_machine_enqueue_input(machines[index], &event, 1u) ==
                         ODDYTWO_STATUS_OK,
                     "identical tick-zero electrical key snapshot must be copied by each route");
    }

    EXPECT_CLEAN(case_name,
                 api_av_run_full_pressure(case_name, machines[0], &traces[0]),
                 "full-target drain-on-pressure schedule must reach tick23933");
    if (!(traces[0].pressure_stops >= 4u &&
          traces[0].pressure_without_debt != 0 &&
          traces[0].pressure_with_debt != 0 &&
          traces[0].coincident_full_stop != 0)) {
        fprintf(stderr, "%s: pressure_probe stops=%u debt=%d no_debt=%d coincident=%d frames=%zu samples=%zu\n",
                case_name, traces[0].pressure_stops, traces[0].pressure_with_debt,
                traces[0].pressure_without_debt, traces[0].coincident_full_stop,
                traces[0].frame_count, traces[0].sample_count);
    }
    EXPECT_CLEAN(case_name,
                 traces[0].pressure_stops >= 4u &&
                     traces[0].pressure_without_debt != 0 &&
                     traces[0].pressure_with_debt != 0 &&
                     traces[0].coincident_full_stop != 0,
                 "full-target schedule must observe pressure before and during debt plus both full destinations at tick23933");
    EXPECT_CLEAN(case_name,
                 api_av_run_one_tick(case_name, machines[1], &traces[1]),
                 "one-tick schedule must reach tick23933");
    EXPECT_CLEAN(case_name,
                 api_av_run_irregular(case_name, machines[2], &traces[2]),
                 "irregular-target partial-drain schedule must reach tick23933");
    for (size_t index = 0u; index < 3u; ++index) {
        EXPECT_CLEAN(case_name,
                     api_av_collect(case_name, machines[index], &traces[index],
                                    ODDYTWO_AUDIO_QUEUE_CAPACITY, 1) &&
                         traces[index].frame_count == 4u &&
                         traces[index].sample_count == 263u,
                     "each variant must retain all four frames and 263 audio records exactly once");
        static const uint64_t frame_ticks[4] = {5984u, 11967u, 17950u, 23933u};
        for (size_t frame = 0u; frame < 4u; ++frame) {
            if (traces[index].frame_info[frame].sequence != frame + 1u ||
                traces[index].frame_info[frame].completion_guest_tick != frame_ticks[frame]) {
                fprintf(stderr, "%s: independent_frame_literal variant=%zu frame=%zu seq=%llu tick=%llu\n",
                        case_name, index, frame,
                        (unsigned long long)traces[index].frame_info[frame].sequence,
                        (unsigned long long)traces[index].frame_info[frame].completion_guest_tick);
                failed = 1;
                goto cleanup;
            }
        }
        for (size_t sample = 0u; sample < traces[index].sample_count; ++sample) {
            size_t pattern_index = sample % 24u;
            static const uint8_t tone_bits[24] = {
                1u, 1u, 0u, 0u, 0u, 0u, 0u, 0u,
                0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u,
                1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u
            };
            int16_t expected_value = tone_bits[pattern_index] != 0u ? 32767 : 0;
            oddytwo_audio_sample *actual = &traces[index].samples[sample];
            if (actual->sequence != sample + 1u ||
                actual->guest_tick != (sample + 1u) * 91u ||
                actual->value != expected_value) {
                fprintf(stderr, "%s: independent_sample_literal variant=%zu index=%zu seq=%llu tick=%llu value=%d expected=%d\n",
                        case_name, index, sample,
                        (unsigned long long)actual->sequence,
                        (unsigned long long)actual->guest_tick, (int)actual->value,
                        (int)expected_value);
                failed = 1;
                goto cleanup;
            }
        }
        uint8_t *first_frame = traces[index].frames;
        if (first_frame[6u * ODDYTWO_VIDEO_STRIDE_BYTES] != 0x05u ||
            first_frame[24u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u] != 0x08u ||
            first_frame[72u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u] != 0x09u) {
            oddytwo_machine_test_state pixel_state;
            uint8_t pixel_ram[ODDYTWO_RAM_BYTES] = {0};
            size_t pixel_ram_capacity = sizeof(pixel_ram);
            copy_test_state(machines[index], &pixel_state);
            (void)oddytwo_machine_read_ram(machines[index], pixel_ram,
                                           &pixel_ram_capacity);
            fprintf(stderr, "%s: independent_pixel_literal variant=%zu bg6=%02X grid=%02X sprite=%02X\n",
                    case_name, index, first_frame[6u * ODDYTWO_VIDEO_STRIDE_BYTES],
                    first_frame[24u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u],
                    first_frame[72u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u]);
            fprintf(stderr, "%s: pixel_probe color=%02X display=%02X ram20=%02X statuscount=%u pending=%u pc=%03X trap=%u\n",
                    case_name, (unsigned)pixel_state.vdc.color_latch,
                    (unsigned)pixel_state.vdc.display_control, pixel_ram[0x20u],
                    (unsigned)pixel_state.vdc.sound_service_count,
                    (unsigned)pixel_state.vdc.sound_service_pending,
                    (unsigned)pixel_state.cpu.pc, (unsigned)pixel_state.cpu.trap_latched);
            failed = 1;
            goto cleanup;
        }
        size_t ram_capacity = ODDYTWO_RAM_BYTES;
        oddytwo_status ram_status = oddytwo_machine_read_ram(
            machines[index], traces[index].ram, &ram_capacity);
        if (!(ram_status == ODDYTWO_STATUS_OK &&
              traces[index].ram[0x20u] == 0xE8u &&
              traces[index].ram[0x21u] == 0x5Au &&
              traces[index].ram[0x30u] == 0x06u &&
              traces[index].ram[0x31u] == 10u)) {
            fprintf(stderr, "%s: guest_ram_probe variant=%zu in=%02X marker=%02X service=%02X irq_count=%u\n",
                    case_name, index, traces[index].ram[0x20u],
                    traces[index].ram[0x21u], traces[index].ram[0x30u],
                    (unsigned)traces[index].ram[0x31u]);
        }
        EXPECT_CLEAN(case_name,
                     ram_status == ODDYTWO_STATUS_OK &&
                         ram_capacity == ODDYTWO_RAM_BYTES &&
                         traces[index].ram[0x20u] == 0xE8u &&
                         traces[index].ram[0x21u] == 0x5Au &&
                         traces[index].ram[0x30u] == 0x06u &&
                         traces[index].ram[0x31u] == 10u,
                     "guest input, setup, and ten acknowledged 24-shift IRQs must leave literal RAM evidence");
        copy_test_state(machines[index], traces[index].final_state);
        oddytwo_machine_test_state *state = traces[index].final_state;
        EXPECT_CLEAN(case_name,
                     state->cpu.bus_context == (void *)machines[index] &&
                         state->guest_ticks == 23933u && state->vdc.audio_sequence == 263u &&
                         state->vdc.sound_service_count == 23u &&
                         state->vdc.sound_service_pending == 0u &&
                         state->vdc.overlap_status == 0x30u &&
                         state->held_input.keyboard_rows[0] == 0x01u &&
                         state->input_count == 0u,
                     "final guest state must retain input-driven setup, collision and acknowledged service state");
    }

    for (size_t variant = 1u; variant < 3u; ++variant) {
        EXPECT_CLEAN(case_name,
                     traces[variant].guest_ticks == traces[0].guest_ticks &&
                         traces[variant].work_units == traces[0].work_units &&
                         traces[variant].instructions == traces[0].instructions &&
                         traces[variant].applied_input_events ==
                             traces[0].applied_input_events &&
                         traces[variant].guest_ticks == 23933u &&
                         traces[variant].work_units == 23933u &&
                         traces[variant].applied_input_events == 1u,
                     "summed guest ticks, work, instructions, and copied input count must match exactly");
        EXPECT_CLEAN(case_name,
                     traces[variant].frame_count == traces[0].frame_count &&
                         traces[variant].sample_count == traces[0].sample_count &&
                         memcmp(traces[variant].frames, traces[0].frames,
                                4u * ODDYTWO_VIDEO_FRAME_BYTES) == 0 &&
                         api_cpu_semantic_equal(&traces[variant].final_state->cpu,
                                                &traces[0].final_state->cpu) &&
                         api_av_logical_state_equal(traces[variant].final_state,
                                                    traces[0].final_state) &&
                         memcmp(traces[variant].ram, traces[0].ram,
                                ODDYTWO_RAM_BYTES) == 0,
                     "complete semantic pixels, logical guest/device/input state, and RAM must match");
        for (size_t sample = 0u; sample < traces[0].sample_count; ++sample) {
            EXPECT_CLEAN(case_name,
                         api_audio_sample_equal(&traces[variant].samples[sample],
                                                &traces[0].samples[sample]),
                         "complete audio records must agree by value, timestamp, and sequence without padding comparisons");
        }
    }

cleanup:
    for (size_t index = 0u; index < 3u; ++index) {
        oddytwo_machine_destroy(machines[index]);
        free(traces[index].frames);
        free(traces[index].final_state);
    }
    return failed;
}

static int hex_nibble(char value)
{
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static int parse_sha256_digest(const char *hex, oddytwo_sha256_digest *digest)
{
    if (hex == NULL || digest == NULL || strlen(hex) != 64u) return 0;
    for (size_t index = 0u; index < 32u; ++index) {
        int high = hex_nibble(hex[index * 2u]);
        int low = hex_nibble(hex[index * 2u + 1u]);
        if (high < 0 || low < 0) return 0;
        digest->bytes[index] = (uint8_t)((high << 4) | low);
    }
    return 1;
}

static void digest_to_hex(const uint8_t digest[32], char hex[65])
{
    static const char digits[] = "0123456789abcdef";
    for (size_t index = 0u; index < 32u; ++index) {
        hex[index * 2u] = digits[digest[index] >> 4u];
        hex[index * 2u + 1u] = digits[digest[index] & 0x0Fu];
    }
    hex[64] = '\0';
}

static int case_sha256_vectors(void)
{
    const char *case_name = "sha256_vectors";
    int failed = 0;
    static const char two_block_text[] =
        "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    static const uint8_t abc[3] = {'a', 'b', 'c'};
    uint8_t a55[55];
    uint8_t a56[56];
    uint8_t a64[64];
    uint8_t *million = NULL;
    char hex[65];

    memset(a55, 'a', sizeof(a55));
    memset(a56, 'a', sizeof(a56));
    memset(a64, 'a', sizeof(a64));
    million = malloc(1000000u);
    EXPECT_CLEAN(case_name, million != NULL,
                 "one-million-byte vector allocation failed");
    memset(million, 'a', 1000000u);

    struct sha256_vector {
        const uint8_t *data;
        size_t size;
        const char *expected;
    };
    const struct sha256_vector vectors[] = {
        {NULL, 0u,
         "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {abc, sizeof(abc),
         "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {(const uint8_t *)two_block_text, sizeof(two_block_text) - 1u,
         "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
        {a55, sizeof(a55),
         "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318"},
        {a56, sizeof(a56),
         "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a"},
        {a64, sizeof(a64),
         "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb"},
        {million, 1000000u,
         "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"}
    };
    for (size_t index = 0u; index < sizeof(vectors) / sizeof(vectors[0]);
         ++index) {
        oddytwo_sha256_digest digest;
        oddytwo_sha256(vectors[index].data, vectors[index].size, digest.bytes);
        digest_to_hex(digest.bytes, hex);
        EXPECT_CLEAN(case_name,
                     strcmp(hex, vectors[index].expected) == 0,
                     "SHA-256 vector did not match its NIST digest");
    }

cleanup:
    free(million);
    return failed;
}

static void fill_stock_media(oddytwo_stock_media *media,
                             uint8_t *shim,
                             uint8_t *cartridge,
                             uint8_t *character)
{
    memset(media, 0, sizeof(*media));
    media->config.profile_id = ODDYTWO_PROFILE_STOCK_NTSC_8244;
    media->config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    media->config.shim_route_id = ODDYTWO_ROUTE_STOCK_NTSC_BIOS;
    media->config.cartridge_route_id = ODDYTWO_ROUTE_STOCK_CARTRIDGE;
    media->config.shim.data = shim;
    media->config.shim.size = ODDYTWO_SHIM_BYTES;
    media->config.cartridge.data = cartridge;
    media->config.cartridge.size = ODDYTWO_CARTRIDGE_BYTES;
    media->characters.route_id = ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE;
    media->characters.table.data = character;
    media->characters.table.size = ODDYTWO_CHARACTER_BYTES;
}

static int stock_create_status_is(const oddytwo_stock_media *media,
                                  oddytwo_status expected,
                                  const char *case_name,
                                  const char *message)
{
    oddytwo_machine *machine = (oddytwo_machine *)(uintptr_t)1u;
    oddytwo_status status = oddytwo_machine_create_stock(media, &machine);
    if (status == ODDYTWO_STATUS_OK && machine != NULL) {
        oddytwo_machine_destroy(machine);
    }
    return expect_true(case_name, status == expected && machine == NULL,
                       message);
}

/* The expected fresh image is specified independently in docs/native-save.md. */
static int case_api_save(void)
{
    const char *case_name = "api_save";
    int failed = 0;
    uint8_t bios[ODDYTWO_SHIM_BYTES] = {0};
    uint8_t cart[ODDYTWO_CARTRIDGE_BYTES] = {0};
    uint8_t chars[ODDYTWO_CHARACTER_BYTES] = {0};
    oddytwo_stock_media media;
    oddytwo_machine *source = NULL, *dest = NULL, *other = NULL, *synthetic = NULL;
    uint8_t *expected = calloc(1u, ODDYTWO_SAVE_MAX_BYTES);
    uint8_t *wire = malloc(ODDYTWO_SAVE_MAX_BYTES + 1u);
    uint8_t *scratch = malloc(ODDYTWO_SAVE_MAX_BYTES + 1u);
    size_t size = 0u, capacity;
    oddytwo_sha256_digest digest;
    oddytwo_run_result run, run2;
    oddytwo_input_event events[ODDYTWO_INPUT_QUEUE_CAPACITY];
    oddytwo_machine_test_state *before = malloc(sizeof(*before));
    oddytwo_machine_test_state *after = malloc(sizeof(*after));
    static const uint8_t header[36] = {
        0x4f,0x44,0x44,0x59,0x53,0x41,0x56,0x45,1,0,0,0,0x2b,0x58,1,0,
        3,0,0,0,1,0,0,0,8,0,0,0,9,0,0,0,10,0,0,0
    };
    static const char *const hashes[] = {
        "5f70bf18a086007016e948b04aed3b82103a36bea41755b6cddfaf10ace3c6ef",
        "e5a00aa9991ac8a5ee3109844d84a55583bd20572ad3ffcd42792f3c36b183ad",
        "076a27c79e5ace2a3d47f9dd2e83e4ff6ea8872b3c2218f66c92b89b55f36560",
        "d3bf6842952150f189eba93c79c5b00a02bdf695ae8ba30a816bded3f2b8ce09"
    };
    EXPECT_CLEAN(case_name, expected && wire && scratch && before && after, "allocation failed");
    fill_stock_media(&media, bios, cart, chars);
    oddytwo_sha256(bios, sizeof(bios), media.bios_digest.bytes);
    oddytwo_sha256(cart, sizeof(cart), media.cartridge_digest.bytes);
    oddytwo_sha256(chars, sizeof(chars), media.character_digest.bytes);
    EXPECT_CLEAN(case_name, oddytwo_machine_create_stock(&media, &source) == ODDYTWO_STATUS_OK,
                 "stock source setup failed");
    static const uint8_t dest_label[] = "destination label";
    media.config.shim_label = dest_label;
    media.config.shim_label_size = sizeof(dest_label) - 1u;
    EXPECT_CLEAN(case_name, oddytwo_machine_create_stock(&media, &dest) == ODDYTWO_STATUS_OK,
                 "stock destination setup failed");
    EXPECT_CLEAN(case_name, oddytwo_machine_export_save(NULL, NULL, &size) == ODDYTWO_STATUS_INVALID_ARGUMENT &&
                 oddytwo_machine_export_save(source, NULL, NULL) == ODDYTWO_STATUS_INVALID_ARGUMENT &&
                 oddytwo_machine_restore_save(NULL, expected, 1u) == ODDYTWO_STATUS_INVALID_ARGUMENT &&
                 oddytwo_machine_restore_save(dest, NULL, 1u) == ODDYTWO_STATUS_INVALID_ARGUMENT,
                 "null argument accepted");
    memcpy(expected, header, sizeof(header));
    for (size_t i = 0; i < 3u; ++i) {
        EXPECT_CLEAN(case_name, parse_sha256_digest(hashes[i], &digest), "literal digest invalid");
        memcpy(expected + 36u + 32u * i, digest.bytes, 32u);
    }
    expected[132u + 201u] = 8u;
    expected[132u + 204u] = expected[132u + 205u] = expected[132u + 206u] = 255u;
    expected[132u + 212u] = 1u;
    EXPECT_CLEAN(case_name, parse_sha256_digest(hashes[3], &digest), "literal trailer invalid");
    memcpy(expected + 88107u - 32u, digest.bytes, 32u);
    EXPECT_CLEAN(case_name, oddytwo_machine_export_save(source, NULL, &size) == ODDYTWO_STATUS_OK &&
                 size == 88107u, "fresh save size differs from wire specification");
    memset(wire, 0xa5, size + 1u);
    capacity = size - 1u;
    EXPECT_CLEAN(case_name, oddytwo_machine_export_save(source, wire, &capacity) == ODDYTWO_STATUS_BUFFER_TOO_SMALL &&
                 capacity == size, "short export did not report required size");
    for (size_t i = 0; i <= size; ++i) EXPECT_CLEAN(case_name, wire[i] == 0xa5u, "short export wrote bytes");
    capacity = size + 1u;
    EXPECT_CLEAN(case_name, oddytwo_machine_export_save(source, wire, &capacity) == ODDYTWO_STATUS_OK &&
                 capacity == size && wire[size] == 0xa5u && memcmp(wire, expected, size) == 0,
                 "fresh export differs from independent literal image or wrote its tail");
    EXPECT_CLEAN(case_name, oddytwo_machine_restore_save(dest, expected, size) == ODDYTWO_STATUS_OK,
                 "independent sample restore failed");
    oddytwo_identity identity;
    EXPECT_CLEAN(case_name, copy_identity(dest, &identity) == ODDYTWO_STATUS_OK &&
                 label_equals(identity.shim_label, identity.shim_label_size,
                              dest_label, sizeof(dest_label) - 1u),
                 "restore changed destination identity or labels");
    copy_test_state(dest, before);
    EXPECT_CLEAN(case_name, oddytwo_machine_restore_save(dest, wire, size - 1u) == ODDYTWO_STATUS_INVALID_SAVE &&
                 oddytwo_machine_restore_save(dest, wire, size + 1u) == ODDYTWO_STATUS_INVALID_SAVE,
                 "short or trailing input accepted");
    /* Recompute checksum for each semantic mutation so the semantic checks are exercised. */
    static const struct { size_t offset; uint8_t value; oddytwo_status status; } mutations[] = {
        {8u, 2u, ODDYTWO_STATUS_UNSUPPORTED}, {16u, 2u, ODDYTWO_STATUS_INVALID_SAVE},
        {36u, 0u, ODDYTWO_STATUS_DIGEST_MISMATCH}, {132u + 201u, 0u, ODDYTWO_STATUS_INVALID_SAVE},
        {132u + 202u, 2u, ODDYTWO_STATUS_INVALID_SAVE}, {132u + 218u, 2u, ODDYTWO_STATUS_INVALID_SAVE},
        {132u + 222u, 1u, ODDYTWO_STATUS_INVALID_SAVE}, /* NOP cannot latch a trap. */
        {132u + 234u, 32u, ODDYTWO_STATUS_INVALID_SAVE}
    };
    for (size_t i = 0; i < sizeof(mutations)/sizeof(mutations[0]); ++i) {
        memcpy(scratch, wire, size);
        scratch[mutations[i].offset] = mutations[i].value;
        oddytwo_sha256(scratch, size - 32u, scratch + size - 32u);
        EXPECT_CLEAN(case_name, oddytwo_machine_restore_save(dest, scratch, size) == mutations[i].status,
                     "valid-checksum mutation returned unexpected status");
        copy_test_state(dest, after);
        EXPECT_CLEAN(case_name, states_equal(before, after), "refused restore changed destination");
    }
    memcpy(scratch, wire, size); scratch[size - 1u] ^= 1u;
    EXPECT_CLEAN(case_name, oddytwo_machine_restore_save(dest, scratch, size) == ODDYTWO_STATUS_INVALID_SAVE,
                 "bad checksum accepted");
    cart[0] = 1u; oddytwo_sha256(cart, sizeof(cart), media.cartridge_digest.bytes);
    EXPECT_CLEAN(case_name, oddytwo_machine_create_stock(&media, &other) == ODDYTWO_STATUS_OK &&
                 oddytwo_machine_restore_save(other, wire, size) == ODDYTWO_STATUS_DIGEST_MISMATCH,
                 "different owned media accepted");
    oddytwo_machine_config config;
    make_standard_config(&config, shim_image, cartridge_image);
    EXPECT_CLEAN(case_name, oddytwo_machine_create(&config, &synthetic) == ODDYTWO_STATUS_OK,
                 "synthetic setup failed");
    capacity = 123u;
    EXPECT_CLEAN(case_name, oddytwo_machine_export_save(synthetic, NULL, &capacity) == ODDYTWO_STATUS_UNSUPPORTED &&
                 oddytwo_machine_restore_save(synthetic, wire, size) == ODDYTWO_STATUS_UNSUPPORTED,
                 "non-stock machine accepted save operation");
    /* Fill a wrapped input ring, restore it, and compare continuation after source destruction. */
    memset(events, 0, sizeof(events));
    for (size_t i = 0; i < 200u; ++i) { events[i].guest_tick = i + 1u; events[i].state.keyboard_rows[0] = (uint8_t)i; }
    EXPECT_CLEAN(case_name, oddytwo_machine_enqueue_input(source, events, 200u) == ODDYTWO_STATUS_OK &&
                 oddytwo_machine_run_until(source, 100u, 100u, &run) == ODDYTWO_STATUS_OK &&
                 run.guest_ticks == 100u, "wrapped queue prefix setup failed");
    for (size_t i = 0; i < 156u; ++i) { events[i].guest_tick = 201u + i; events[i].state.keyboard_rows[0] = (uint8_t)i; }
    EXPECT_CLEAN(case_name, oddytwo_machine_enqueue_input(source, events, 156u) == ODDYTWO_STATUS_OK,
                 "wrapped queue fill failed");
    copy_test_state(source, before);
    EXPECT_CLEAN(case_name, before->input_head == 100u && before->input_count == 256u,
                 "expected full wrapped input ring");
    capacity = ODDYTWO_SAVE_MAX_BYTES;
    EXPECT_CLEAN(case_name, oddytwo_machine_export_save(source, wire, &capacity) == ODDYTWO_STATUS_OK &&
                 oddytwo_machine_restore_save(dest, wire, capacity) == ODDYTWO_STATUS_OK,
                 "wrapped ring save or restore failed");
    copy_test_state(dest, after);
    EXPECT_CLEAN(case_name, api_av_logical_state_equal(before, after), "restored logical state differs");
    EXPECT_CLEAN(case_name, oddytwo_machine_run_until(source, 400u, 400u, &run) == ODDYTWO_STATUS_OK &&
                 oddytwo_machine_run_until(dest, 400u, 400u, &run2) == ODDYTWO_STATUS_OK &&
                 run.guest_ticks == run2.guest_ticks && run.applied_input_events == run2.applied_input_events,
                 "restored execution diverged");
    copy_test_state(source, before); copy_test_state(dest, after);
    EXPECT_CLEAN(case_name, api_av_logical_state_equal(before, after), "continued states differ");
    oddytwo_machine_destroy(source); source = NULL;
    EXPECT_CLEAN(case_name, oddytwo_machine_restore_save(dest, wire, capacity) == ODDYTWO_STATUS_OK &&
                 oddytwo_machine_run_until(dest, 400u, 400u, &run2) == ODDYTWO_STATUS_OK,
                 "restore depended on source lifetime");
    /* Leave a completed frame unread and reproduce the same pressure stop. */
    EXPECT_CLEAN(case_name, oddytwo_machine_run_until(dest, 12000u, 12000u, &run) == ODDYTWO_STATUS_OK &&
                 run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE, "pressure setup failed");
    capacity = ODDYTWO_SAVE_MAX_BYTES;
    EXPECT_CLEAN(case_name, oddytwo_machine_export_save(dest, wire, &capacity) == ODDYTWO_STATUS_OK &&
                 oddytwo_machine_create_stock(&media, &source) == ODDYTWO_STATUS_OK,
                 "pressure checkpoint setup failed");
    /* media currently has a deliberately different cartridge; restore must refuse it. */
    EXPECT_CLEAN(case_name, oddytwo_machine_restore_save(source, wire, capacity) == ODDYTWO_STATUS_DIGEST_MISMATCH,
                 "pressure save accepted different media");
    oddytwo_machine_destroy(source); source = NULL;
    cart[0] = 0u; oddytwo_sha256(cart, sizeof(cart), media.cartridge_digest.bytes);
    EXPECT_CLEAN(case_name, oddytwo_machine_create_stock(&media, &source) == ODDYTWO_STATUS_OK &&
                 oddytwo_machine_restore_save(source, wire, capacity) == ODDYTWO_STATUS_OK,
                 "pressure restore failed");
    copy_test_state(source, before); copy_test_state(dest, after);
    EXPECT_CLEAN(case_name, api_av_logical_state_equal(before, after) &&
                 oddytwo_machine_run_until(source, 12000u, 12000u, &run2) == ODDYTWO_STATUS_OK &&
                 run2.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE && run2.guest_ticks == 0u,
                 "restored pressure state differs");
    /* Drain only video until both FIFOs and the pending frame are full. */
    uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES];
    oddytwo_video_frame_info info;
    for (size_t i = 0; i < 2; ++i) {
        size_t extent = sizeof(pixels);
        EXPECT_CLEAN(case_name,
                     oddytwo_machine_copy_video(source, pixels, &extent, &info) == ODDYTWO_STATUS_OK &&
                     oddytwo_machine_run_until(source, 23296u, 23296u, &run) == ODDYTWO_STATUS_OK,
                     "full audio FIFO setup failed");
    }
    for (size_t i = 0; i < ODDYTWO_INPUT_QUEUE_CAPACITY; ++i) {
        events[i].guest_tick = 23296u + i;
    }
    EXPECT_CLEAN(case_name, oddytwo_machine_enqueue_input(source, events, ODDYTWO_INPUT_QUEUE_CAPACITY)
                                == ODDYTWO_STATUS_OK, "full input FIFO setup failed");
    capacity = ODDYTWO_SAVE_MAX_BYTES;
    EXPECT_CLEAN(case_name, oddytwo_machine_export_save(source, wire, &capacity) == ODDYTWO_STATUS_OK &&
                 capacity == 184819u && oddytwo_machine_restore_save(dest, wire, capacity) == ODDYTWO_STATUS_OK,
                 "maximum checkpoint failed");
    memcpy(scratch, wire, capacity);
    scratch[capacity - 33u] ^= 1u;
    oddytwo_sha256(scratch, capacity - 32u, scratch + capacity - 32u);
    EXPECT_CLEAN(case_name, oddytwo_machine_restore_save(dest, scratch, capacity) == ODDYTWO_STATUS_INVALID_SAVE &&
                 oddytwo_machine_restore_save(dest, wire, ODDYTWO_SAVE_MAX_BYTES + 1u) == ODDYTWO_STATUS_INVALID_SAVE,
                 "late sequence or oversized input accepted");
    copy_test_state(source, before);
    copy_test_state(dest, after);
    EXPECT_CLEAN(case_name, api_av_logical_state_equal(before, after), "refusal changed pending state");
    EXPECT_CLEAN(case_name, oddytwo_machine_run_until(source, 24000u, 1000u, &run) == ODDYTWO_STATUS_OK &&
                 oddytwo_machine_run_until(dest, 24000u, 1000u, &run2) == ODDYTWO_STATUS_OK &&
                 run.stop_reason == ODDYTWO_STOP_OUTPUT_PRESSURE && run2.stop_reason == run.stop_reason &&
                 run.applied_input_events == run2.applied_input_events && run.guest_ticks == run2.guest_ticks,
                 "continuation after late refusal differs");
    copy_test_state(source, before);
    copy_test_state(dest, after);
    EXPECT_CLEAN(case_name, api_av_logical_state_equal(before, after), "late refusal changed continuation");
    /* A sticky unsupported opcode survives export and restore. */
    oddytwo_machine_destroy(source); source = NULL;
    oddytwo_machine_destroy(other); other = NULL;
    bios[0] = 0x06u; oddytwo_sha256(bios, sizeof(bios), media.bios_digest.bytes);
    EXPECT_CLEAN(case_name, oddytwo_machine_create_stock(&media, &source) == ODDYTWO_STATUS_OK &&
                 oddytwo_machine_create_stock(&media, &other) == ODDYTWO_STATUS_OK &&
                 oddytwo_machine_run_until(source, 20u, 20u, &run) == ODDYTWO_STATUS_OK &&
                 run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE, "trap setup failed");
    capacity = ODDYTWO_SAVE_MAX_BYTES;
    EXPECT_CLEAN(case_name, oddytwo_machine_export_save(source, wire, &capacity) == ODDYTWO_STATUS_OK &&
                 oddytwo_machine_restore_save(other, wire, capacity) == ODDYTWO_STATUS_OK &&
                 oddytwo_machine_run_until(other, 20u, 20u, &run2) == ODDYTWO_STATUS_OK &&
                 run2.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE && run2.guest_ticks == 0u &&
                 run2.trap_pc == run.trap_pc && run2.trap_opcode == run.trap_opcode,
                 "restored trap differs");
cleanup:
    oddytwo_machine_destroy(source); oddytwo_machine_destroy(dest);
    oddytwo_machine_destroy(other); oddytwo_machine_destroy(synthetic);
    free(expected); free(wire); free(scratch); free(before); free(after);
    return failed;
}

static int case_media_contract(void)
{
    const char *case_name = "media_contract";
    int failed = 0;
    static const uint8_t tiny[1] = {0x7Eu};
    static const uint8_t long_label[ODDYTWO_ID_LABEL_CAPACITY] = {0x41u};
    static const size_t shim_sizes[] = {
        0u, 1u, ODDYTWO_SHIM_BYTES - 1u, ODDYTWO_SHIM_BYTES + 1u, SIZE_MAX
    };
    static const size_t cartridge_sizes[] = {
        0u, 1u, ODDYTWO_CARTRIDGE_BYTES - 1u,
        ODDYTWO_CARTRIDGE_BYTES + 1u, SIZE_MAX
    };
    static const size_t character_sizes[] = {
        0u, 1u, ODDYTWO_CHARACTER_BYTES - 1u,
        ODDYTWO_CHARACTER_BYTES + 1u, SIZE_MAX
    };
    uint8_t shim[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t character[ODDYTWO_CHARACTER_BYTES];
    uint8_t shim_mutable[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge_mutable[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t character_mutable[ODDYTWO_CHARACTER_BYTES];
    oddytwo_stock_media media;
    oddytwo_stock_media invalid;
    oddytwo_machine *machine = NULL;
    oddytwo_machine_test_state before;
    oddytwo_machine_test_state after;
    oddytwo_identity identity;
    oddytwo_identity identity_before;
    oddytwo_identity identity_after;
    oddytwo_character_identity character_identity;
    oddytwo_run_result run;
    oddytwo_input_event event;
    size_t identity_capacity;
    size_t character_capacity;

    EXPECT_CLEAN(case_name,
                 media_contract_paths[0] != NULL &&
                     media_contract_paths[1] != NULL &&
                     media_contract_paths[2] != NULL &&
                     media_contract_digest_hex[0] != NULL &&
                     media_contract_digest_hex[1] != NULL &&
                     media_contract_digest_hex[2] != NULL,
                 "media_contract requires three paths and three digests");
    EXPECT_CLEAN(case_name,
                 read_exact_file(media_contract_paths[0], shim, sizeof(shim)),
                 "shim fixture is missing, truncated, or oversized");
    EXPECT_CLEAN(case_name,
                 read_exact_file(media_contract_paths[1], cartridge,
                                 sizeof(cartridge)),
                 "cartridge fixture is missing, truncated, or oversized");
    EXPECT_CLEAN(case_name,
                 read_exact_file(media_contract_paths[2], character,
                                 sizeof(character)),
                 "character fixture is missing, truncated, or oversized");

    fill_stock_media(&media, shim, cartridge, character);
    EXPECT_CLEAN(case_name,
                 parse_sha256_digest(media_contract_digest_hex[0],
                                     &media.bios_digest),
                 "BIOS digest argument is not 64 hexadecimal characters");
    EXPECT_CLEAN(case_name,
                 parse_sha256_digest(media_contract_digest_hex[1],
                                     &media.cartridge_digest),
                 "cartridge digest argument is not 64 hexadecimal characters");
    EXPECT_CLEAN(case_name,
                 parse_sha256_digest(media_contract_digest_hex[2],
                                     &media.character_digest),
                 "character digest argument is not 64 hexadecimal characters");

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_create_stock(&media, &machine) ==
                         ODDYTWO_STATUS_OK &&
                     machine != NULL,
                 "exact-size stock tuple with matching digests must be admitted");
    identity_capacity = sizeof(identity);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_identity(machine, &identity,
                                               &identity_capacity) ==
                         ODDYTWO_STATUS_OK &&
                     identity_capacity == sizeof(identity) &&
                     identity.profile_id == ODDYTWO_PROFILE_STOCK_NTSC_8244 &&
                     identity.shim_route_id == ODDYTWO_ROUTE_STOCK_NTSC_BIOS &&
                     identity.cartridge_route_id ==
                         ODDYTWO_ROUTE_STOCK_CARTRIDGE,
                 "admitted stock identity must report profile 3 and routes 8/9");
    character_capacity = sizeof(character_identity);
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_copy_character_identity(
                     machine, &character_identity, &character_capacity) ==
                         ODDYTWO_STATUS_OK &&
                     character_capacity == sizeof(character_identity) &&
                     character_identity.route_id ==
                         ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE,
                 "admitted stock character identity must report route 10");

    for (size_t index = 0u;
         index < sizeof(shim_sizes) / sizeof(shim_sizes[0]); ++index) {
        invalid = media;
        invalid.config.shim.data = tiny;
        invalid.config.shim.size = shim_sizes[index];
        EXPECT_CLEAN(case_name,
                     stock_create_status_is(
                         &invalid, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                         "invalid shim extent must be rejected before hashing"),
                     "shim extent refusal matrix failed");
    }
    for (size_t index = 0u;
         index < sizeof(cartridge_sizes) / sizeof(cartridge_sizes[0]);
         ++index) {
        invalid = media;
        invalid.config.cartridge.data = tiny;
        invalid.config.cartridge.size = cartridge_sizes[index];
        EXPECT_CLEAN(case_name,
                     stock_create_status_is(
                         &invalid, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                         "invalid cartridge extent must be rejected before hashing"),
                     "cartridge extent refusal matrix failed");
    }
    for (size_t index = 0u;
         index < sizeof(character_sizes) / sizeof(character_sizes[0]);
         ++index) {
        invalid = media;
        invalid.characters.table.data = tiny;
        invalid.characters.table.size = character_sizes[index];
        EXPECT_CLEAN(case_name,
                     stock_create_status_is(
                         &invalid, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                         "invalid character extent must be rejected before hashing"),
                     "character extent refusal matrix failed");
    }

    invalid = media;
    invalid.config.shim.data = NULL;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                     "null exact-size shim pointer must be refused"),
                 "null shim span was not rejected");
    invalid = media;
    invalid.config.cartridge.data = NULL;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                     "null exact-size cartridge pointer must be refused"),
                 "null cartridge span was not rejected");
    invalid = media;
    invalid.characters.table.data = NULL;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                     "null exact-size character pointer must be refused"),
                 "null character span was not rejected");
    invalid = media;
    invalid.config.shim_label = long_label;
    invalid.config.shim_label_size = sizeof(long_label);
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_INVALID_MEDIA, case_name,
                     "overlength stock label must be refused before reading"),
                 "64-byte stock label was not refused");

    memcpy(shim_mutable, shim, sizeof(shim_mutable));
    shim_mutable[0] = (uint8_t)(shim_mutable[0] ^ 0x01u);
    invalid = media;
    invalid.config.shim.data = shim_mutable;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_DIGEST_MISMATCH, case_name,
                     "flipped shim byte must return DIGEST_MISMATCH"),
                 "wrong BIOS digest was not rejected as a mismatch");
    memcpy(cartridge_mutable, cartridge, sizeof(cartridge_mutable));
    cartridge_mutable[0] = (uint8_t)(cartridge_mutable[0] ^ 0x01u);
    invalid = media;
    invalid.config.cartridge.data = cartridge_mutable;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_DIGEST_MISMATCH, case_name,
                     "flipped cartridge byte must return DIGEST_MISMATCH"),
                 "wrong cartridge digest was not rejected as a mismatch");
    memcpy(character_mutable, character, sizeof(character_mutable));
    character_mutable[0] = (uint8_t)(character_mutable[0] ^ 0x01u);
    invalid = media;
    invalid.characters.table.data = character_mutable;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_DIGEST_MISMATCH, case_name,
                     "flipped character byte must return DIGEST_MISMATCH"),
                 "wrong character digest was not rejected as a mismatch");
    invalid = media;
    invalid.cartridge_digest = media.bios_digest;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_DIGEST_MISMATCH, case_name,
                     "shim digest in the cartridge slot must be a mismatch"),
                 "cross-span BIOS/cartridge digest swap was not rejected");
    invalid = media;
    invalid.character_digest = media.cartridge_digest;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_DIGEST_MISMATCH, case_name,
                     "cartridge digest in the character slot must be a mismatch"),
                 "cross-span cartridge/character digest swap was not rejected");
    EXPECT_CLEAN(case_name,
                 ODDYTWO_STATUS_DIGEST_MISMATCH != ODDYTWO_STATUS_INVALID_ARGUMENT &&
                     ODDYTWO_STATUS_DIGEST_MISMATCH != ODDYTWO_STATUS_INVALID_MEDIA &&
                     ODDYTWO_STATUS_DIGEST_MISMATCH != ODDYTWO_STATUS_UNSUPPORTED &&
                     ODDYTWO_STATUS_DIGEST_MISMATCH != ODDYTWO_STATUS_BUFFER_TOO_SMALL &&
                     ODDYTWO_STATUS_DIGEST_MISMATCH != ODDYTWO_STATUS_NO_DATA,
                 "digest-mismatch status must be distinct from every other refusal");

    invalid = media;
    invalid.config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM;
    invalid.config.cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_UNSUPPORTED, case_name,
                     "stock profile with synthetic routes must be unsupported"),
                 "mixed stock/synthetic tuple was not rejected");
    invalid = media;
    invalid.config.cartridge_route_id =
        ODDYTWO_ROUTE_THIRD_PARTY_HOMEBREW_CARTRIDGE;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_UNSUPPORTED, case_name,
                     "stock profile with a homebrew cartridge must be unsupported"),
                 "mixed stock/homebrew tuple was not rejected");
    invalid = media;
    invalid.characters.route_id = ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_UNSUPPORTED, case_name,
                     "stock tuple with the original character route must be unsupported"),
                 "mixed stock/original character tuple was not rejected");
    invalid = media;
    invalid.config.profile_id = 99u;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_UNSUPPORTED, case_name,
                     "unknown stock profile must be unsupported"),
                 "unknown profile was not rejected");
    invalid = media;
    invalid.config.board_id = 99u;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_UNSUPPORTED, case_name,
                     "unknown stock board must be unsupported"),
                 "unknown board was not rejected");
    invalid = media;
    invalid.config.shim_route_id = 99u;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_UNSUPPORTED, case_name,
                     "unknown stock shim route must be unsupported"),
                 "unknown shim route was not rejected");
    invalid = media;
    invalid.config.cartridge_route_id = 99u;
    EXPECT_CLEAN(case_name,
                 stock_create_status_is(
                     &invalid, ODDYTWO_STATUS_UNSUPPORTED, case_name,
                     "unknown stock cartridge route must be unsupported"),
                 "unknown cartridge route was not rejected");

    {
        oddytwo_machine *legacy = (oddytwo_machine *)(uintptr_t)1u;
        oddytwo_status status = oddytwo_machine_create(&media.config, &legacy);
        EXPECT_CLEAN(case_name,
                     status == ODDYTWO_STATUS_UNSUPPORTED && legacy == NULL,
                     "legacy create must reject the stock tuple without a descriptor");
    }
    {
        oddytwo_machine *null_machine = (oddytwo_machine *)(uintptr_t)1u;
        oddytwo_status status =
            oddytwo_machine_create_stock(NULL, &null_machine);
        EXPECT_CLEAN(case_name,
                     status == ODDYTWO_STATUS_INVALID_ARGUMENT &&
                         null_machine == NULL,
                     "null stock descriptor must return INVALID_ARGUMENT");
    }

    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 512u, 512u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                     run.guest_ticks == 512u,
                 "stock machine did not run to the tick-512 boundary");
    memset(&event, 0, sizeof(event));
    event.guest_tick = 700u;
    event.state.keyboard_rows[0] = 0x01u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_enqueue_input(machine, &event, 1u) ==
                     ODDYTWO_STATUS_OK,
                 "stock machine did not admit a future input snapshot");
    copy_test_state(machine, &before);
    EXPECT_CLEAN(case_name,
                 copy_identity(machine, &identity_before) ==
                     ODDYTWO_STATUS_OK,
                 "pre-refusal stock identity copy failed");

    invalid = media;
    invalid.config.shim.data = shim_mutable;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes_stock(machine, &invalid) ==
                     ODDYTWO_STATUS_DIGEST_MISMATCH,
                 "wrong-digest stock replacement must be refused");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "refused replacement must preserve ticks, RAM, VDC, input and trap state");
    EXPECT_CLEAN(case_name,
                 copy_identity(machine, &identity_after) ==
                         ODDYTWO_STATUS_OK &&
                     memcmp(&identity_before, &identity_after,
                            sizeof(identity_before)) == 0,
                 "refused replacement must preserve the admitted route identity");

    invalid = media;
    invalid.config.cartridge.data = tiny;
    invalid.config.cartridge.size = ODDYTWO_CARTRIDGE_BYTES - 1u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes_stock(machine, &invalid) ==
                     ODDYTWO_STATUS_INVALID_MEDIA,
                 "wrong-size stock replacement must be refused");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "wrong-size refusal must preserve the complete machine state");

    invalid = media;
    invalid.config.profile_id = 99u;
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_replace_routes_stock(machine, &invalid) ==
                     ODDYTWO_STATUS_UNSUPPORTED,
                 "mixed-route stock replacement must be refused");
    copy_test_state(machine, &after);
    EXPECT_CLEAN(case_name, states_equal(&before, &after),
                 "mixed-route refusal must preserve the complete machine state");
    EXPECT_CLEAN(case_name,
                 oddytwo_machine_run_until(machine, 640u, 128u, &run) ==
                         ODDYTWO_STATUS_OK &&
                     run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
                 "old stock route must still reach its next target after refusals");

    {
        oddytwo_machine_config synthetic;
        oddytwo_machine *legacy_machine = NULL;
        make_standard_config(&synthetic, shim_image, cartridge_image);
        EXPECT_CLEAN(case_name,
                     oddytwo_machine_create(&synthetic, &legacy_machine) ==
                             ODDYTWO_STATUS_OK &&
                         legacy_machine != NULL,
                     "legacy synthetic create must remain admitted");
        identity_capacity = sizeof(identity);
        EXPECT_CLEAN(case_name,
                     oddytwo_machine_copy_identity(legacy_machine, &identity,
                                                   &identity_capacity) ==
                             ODDYTWO_STATUS_OK &&
                         identity.profile_id ==
                             ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244 &&
                         identity.shim_route_id ==
                             ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM &&
                         identity.cartridge_route_id ==
                             ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE,
                     "legacy synthetic identity must keep its original values");
        oddytwo_machine_destroy(legacy_machine);
    }
    {
        oddytwo_machine_config synthetic;
        oddytwo_character_descriptor characters;
        oddytwo_machine *legacy_machine = NULL;
        make_standard_config(&synthetic, shim_image, cartridge_image);
        memset(&characters, 0, sizeof(characters));
        characters.route_id = ODDYTWO_ROUTE_ORIGINAL_CHARACTER_TABLE;
        characters.table.data = character;
        characters.table.size = ODDYTWO_CHARACTER_BYTES;
        EXPECT_CLEAN(case_name,
                     oddytwo_machine_create_with_characters(
                         &synthetic, &characters, &legacy_machine) ==
                             ODDYTWO_STATUS_OK &&
                         legacy_machine != NULL,
                     "legacy character-aware create must remain admitted");
        oddytwo_machine_destroy(legacy_machine);
    }

cleanup:
    oddytwo_machine_destroy(machine);
    return failed;
}

static const struct api_case {
    const char *name;
    int (*run)(void);
} cases[] = {
    {"api_save", case_api_save},
    {"api_null_refusal", case_api_null_refusal},
    {"media_extent_refusal", case_media_extent_refusal},
    {"unsupported_route_refusal", case_unsupported_route_refusal},
    {"api_media_copy_isolation", case_api_media_copy_isolation},
    {"api_replacement_rollback", case_api_replacement_rollback},
    {"api_ram_capacity", case_api_ram_capacity},
    {"api_identity_capacity", case_api_identity_capacity},
    {"api_tick_overflow", case_api_tick_overflow},
    {"api_input_admission", case_api_input_admission},
    {"api_input_schedule", case_api_input_schedule},
    {"api_console_lifecycle", case_api_console_lifecycle},
    {"api_av_output", case_api_av_output},
    {"api_av_pressure", case_api_av_pressure},
    {"api_av_coincident", case_api_av_coincident},
    {"api_av_time_edges", case_api_av_time_edges},
    {"api_av_lifecycle", case_api_av_lifecycle},
    {"api_av_joystick_frame_irq", case_api_av_joystick_frame_irq},
    {"api_av_partition", case_api_av_partition},
    {"sha256_vectors", case_sha256_vectors},
    {"media_contract", case_media_contract}
};

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--list-cases") == 0) {
        for (size_t index = 0u; index < sizeof(cases) / sizeof(cases[0]); ++index) {
            puts(cases[index].name);
        }
        return 0;
    }
    if (argc == 8 && strcmp(argv[1], "media_contract") == 0) {
        for (size_t index = 0u; index < 3u; ++index) {
            media_contract_paths[index] = argv[2u + index];
            media_contract_digest_hex[index] = argv[5u + index];
        }
    } else if (argc == 4 && strcmp(argv[1], "api_av_lifecycle") == 0) {
        hello_firmware_path = argv[2];
        hello_glyphs_path = argv[3];
    } else if (argc != 2) {
        fprintf(stderr, "expected one named API case or api_av_lifecycle with firmware and glyph paths\n");
        return 2;
    }
    for (size_t index = 0u; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        if (strcmp(argv[1], cases[index].name) == 0) return cases[index].run();
    }
    fprintf(stderr, "unknown named API case: %s\n", argv[1]);
    return 2;
}
