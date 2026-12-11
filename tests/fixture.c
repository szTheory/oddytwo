#include "oddytwo/machine.h"

#include <stdio.h>
#include <string.h>

typedef struct fixture_image {
    uint8_t bytes[ODDYTWO_CARTRIDGE_BYTES + 1u];
    size_t size;
} fixture_image;

static int read_image(const char *path, fixture_image *image)
{
    FILE *input = fopen(path, "rb");
    if (input == NULL) return 0;
    image->size = fread(image->bytes, 1u, sizeof(image->bytes), input);
    int failed = ferror(input) != 0;
    if (fclose(input) != 0) failed = 1;
    return failed == 0;
}

static int report_case(const char *name, int passed, const char *detail)
{
    printf("TAP version 13\n1..1\n%s 1 - %s\n",
           passed ? "ok" : "not ok", name);
    if (!passed && detail != NULL) printf("# %s\n", detail);
    return passed ? 0 : 1;
}

static int has_extent(const fixture_image *image, size_t expected)
{
    return image->size == expected;
}

typedef struct fixture_instruction_listing {
    uint16_t address;
    uint64_t dispatch_tick;
    uint8_t size;
    uint8_t bytes[2];
    const char *mnemonic;
} fixture_instruction_listing;

/* Independent reviewed bytes, addresses, and dispatch ticks; not shared with the emitter. */
static const fixture_instruction_listing expected_internal_guest[] = {
    {0x0100u,  9u, 2u, {0x23u, 0xFBu}, "MOV A,#FBh"},
    {0x0102u, 11u, 1u, {0x39u, 0x00u}, "OUTL P1,A"},
    {0x0103u, 13u, 2u, {0x23u, 0xF8u}, "MOV A,#F8h"},
    {0x0105u, 15u, 1u, {0x3Au, 0x00u}, "OUTL P2,A"},
    {0x0106u, 17u, 1u, {0x0Au, 0x00u}, "IN A,P2"},
    {0x0107u, 19u, 2u, {0xB8u, 0x23u}, "MOV R0,#23h"},
    {0x0109u, 21u, 1u, {0xA0u, 0x00u}, "MOV @R0,A"},
    {0x010Au, 22u, 1u, {0x08u, 0x00u}, "INS A,BUS"},
    {0x010Bu, 24u, 2u, {0xB8u, 0x24u}, "MOV R0,#24h"},
    {0x010Du, 26u, 1u, {0xA0u, 0x00u}, "MOV @R0,A"},
    {0x010Eu, 27u, 2u, {0x23u, 0xF9u}, "MOV A,#F9h"},
    {0x0110u, 29u, 1u, {0x3Au, 0x00u}, "OUTL P2,A"},
    {0x0111u, 31u, 1u, {0x08u, 0x00u}, "INS A,BUS"},
    {0x0112u, 33u, 2u, {0xB8u, 0x25u}, "MOV R0,#25h"},
    {0x0114u, 35u, 1u, {0xA0u, 0x00u}, "MOV @R0,A"},
    {0x0115u, 36u, 2u, {0x23u, 0xAFu}, "MOV A,#AFh"},
    {0x0117u, 38u, 1u, {0x39u, 0x00u}, "OUTL P1,A"},
    {0x0118u, 40u, 2u, {0xB8u, 0x6Au}, "MOV R0,#6Ah"},
    {0x011Au, 42u, 2u, {0x23u, 0x5Au}, "MOV A,#5Ah"},
    {0x011Cu, 44u, 1u, {0x90u, 0x00u}, "MOVX @R0,A"},
    {0x011Du, 46u, 2u, {0x23u, 0xB7u}, "MOV A,#B7h"},
    {0x011Fu, 48u, 1u, {0x39u, 0x00u}, "OUTL P1,A"},
    {0x0120u, 50u, 2u, {0xB9u, 0xA0u}, "MOV R1,#A0h"},
    {0x0122u, 52u, 2u, {0x23u, 0x00u}, "MOV A,#00h"},
    {0x0124u, 54u, 1u, {0x91u, 0x00u}, "MOVX @R1,A"},
    {0x0125u, 56u, 2u, {0xB9u, 0x80u}, "MOV R1,#80h"},
    {0x0127u, 58u, 1u, {0x91u, 0x00u}, "MOVX @R1,A"},
    {0x0128u, 60u, 2u, {0x23u, 0xE7u}, "MOV A,#E7h"},
    {0x012Au, 62u, 1u, {0x39u, 0x00u}, "OUTL P1,A"},
    {0x012Bu, 64u, 1u, {0x80u, 0x00u}, "MOVX A,@R0"},
    {0x012Cu, 66u, 1u, {0x91u, 0x00u}, "MOVX @R1,A"},
    {0x012Du, 68u, 2u, {0x23u, 0xB7u}, "MOV A,#B7h"},
    {0x012Fu, 70u, 1u, {0x39u, 0x00u}, "OUTL P1,A"},
    {0x0130u, 72u, 1u, {0x81u, 0x00u}, "MOVX A,@R1"},
    {0x0131u, 74u, 2u, {0xB8u, 0x26u}, "MOV R0,#26h"},
    {0x0133u, 76u, 1u, {0xA0u, 0x00u}, "MOV @R0,A"},
    {0x0134u, 77u, 2u, {0x23u, 0xAFu}, "MOV A,#AFh"},
    {0x0136u, 79u, 1u, {0x39u, 0x00u}, "OUTL P1,A"},
    {0x0137u, 81u, 2u, {0xB9u, 0x6Au}, "MOV R1,#6Ah"},
    {0x0139u, 83u, 1u, {0x81u, 0x00u}, "MOVX A,@R1"},
    {0x013Au, 85u, 2u, {0xB8u, 0x27u}, "MOV R0,#27h"},
    {0x013Cu, 87u, 1u, {0xA0u, 0x00u}, "MOV @R0,A"},
    {0x013Du, 88u, 2u, {0x24u, 0x40u}, "JMP 0140h"}
};

typedef struct fixture_av_instruction_listing {
    uint16_t address;
    uint64_t dispatch_tick;
    uint8_t size;
    uint8_t bytes[2];
    const char *mnemonic;
    uint8_t cycles;
} fixture_av_instruction_listing;

/* Independent A/V guest ledger: byte addresses and dispatch times are literal. */
static const fixture_av_instruction_listing expected_av_guest[] = {
    {0x0140u,  90u, 2u, {0x23u, 0xB7u,}, "MOV A,#B7h", 2u},
    {0x0142u,  92u, 1u, {0x39u, 0x00u}, "OUTL P1,A", 2u},
    {0x0143u,  94u, 2u, {0xB9u, 0xA7u,}, "MOV R1,#A7h", 2u},
    {0x0145u,  96u, 2u, {0x23u, 0x00u,}, "MOV A,#00h", 2u},
    {0x0147u,  98u, 1u, {0x91u, 0x00u}, "MOVX @R1,A", 2u},
    {0x0148u, 100u, 2u, {0xB9u, 0xA8u,}, "MOV R1,#A8h", 2u},
    {0x014Au, 102u, 2u, {0x23u, 0x00u,}, "MOV A,#00h", 2u},
    {0x014Cu, 104u, 1u, {0x91u, 0x00u}, "MOVX @R1,A", 2u},
    {0x014Du, 106u, 2u, {0xB9u, 0xA9u,}, "MOV R1,#A9h", 2u},
    {0x014Fu, 108u, 2u, {0xB8u, 0x24u,}, "MOV R0,#24h", 2u},
    {0x0151u, 110u, 1u, {0xF0u, 0x00u}, "MOV A,@R0", 1u},
    {0x0152u, 111u, 1u, {0x91u, 0x00u}, "MOVX @R1,A", 2u},
    {0x0153u, 113u, 2u, {0xB9u, 0xAAu,}, "MOV R1,#AAh", 2u},
    {0x0155u, 115u, 2u, {0x23u, 0xAFu,}, "MOV A,#AFh", 2u},
    {0x0157u, 117u, 1u, {0x91u, 0x00u}, "MOVX @R1,A", 2u},
    {0x0158u, 119u, 2u, {0xB9u, 0xA3u,}, "MOV R1,#A3h", 2u},
    {0x015Au, 121u, 2u, {0xB8u, 0x25u,}, "MOV R0,#25h", 2u},
    {0x015Cu, 123u, 1u, {0xF0u, 0x00u}, "MOV A,@R0", 1u},
    {0x015Du, 124u, 2u, {0xD3u, 0x04u,}, "XRL A,#04h", 2u},
    {0x015Fu, 126u, 1u, {0x91u, 0x00u}, "MOVX @R1,A", 2u},
    {0x0160u, 128u, 2u, {0xB9u, 0x00u,}, "MOV R1,#00h", 2u},
    {0x0162u, 130u, 2u, {0x23u, 0x28u,}, "MOV A,#28h", 2u},
    {0x0164u, 132u, 1u, {0x91u, 0x00u}, "MOVX @R1,A", 2u},
    {0x0165u, 134u, 2u, {0xB9u, 0x01u,}, "MOV R1,#01h", 2u},
    {0x0167u, 136u, 2u, {0x23u, 0x08u,}, "MOV A,#08h", 2u},
    {0x0169u, 138u, 1u, {0x91u, 0x00u}, "MOVX @R1,A", 2u},
    {0x016Au, 140u, 2u, {0xB9u, 0x02u,}, "MOV R1,#02h", 2u},
    {0x016Cu, 142u, 2u, {0xB8u, 0x23u,}, "MOV R0,#23h", 2u},
    {0x016Eu, 144u, 1u, {0xF0u, 0x00u}, "MOV A,@R0", 1u},
    {0x016Fu, 145u, 1u, {0x91u, 0x00u}, "MOVX @R1,A", 2u},
    {0x0170u, 147u, 2u, {0xB9u, 0x80u,}, "MOV R1,#80h", 2u},
    {0x0172u, 149u, 2u, {0x23u, 0x80u,}, "MOV A,#80h", 2u},
    {0x0174u, 151u, 1u, {0x91u, 0x00u}, "MOVX @R1,A", 2u},
    {0x0175u, 153u, 2u, {0xB9u, 0xE0u,}, "MOV R1,#E0h", 2u},
    {0x0177u, 155u, 2u, {0x23u, 0x01u,}, "MOV A,#01h", 2u},
    {0x0179u, 157u, 1u, {0x91u, 0x00u}, "MOVX @R1,A", 2u},
    {0x017Au, 159u, 2u, {0xB9u, 0xA2u,}, "MOV R1,#A2h", 2u},
    {0x017Cu, 161u, 2u, {0x23u, 0x11u,}, "MOV A,#11h", 2u},
    {0x017Eu, 163u, 1u, {0x91u, 0x00u}, "MOVX @R1,A", 2u},
    {0x017Fu, 165u, 2u, {0xB9u, 0xA0u,}, "MOV R1,#A0h", 2u},
    {0x0181u, 167u, 2u, {0x23u, 0x2Cu,}, "MOV A,#2Ch", 2u},
    {0x0183u, 169u, 1u, {0x91u, 0x00u}, "MOVX @R1,A", 2u},
    {0x0184u, 171u, 1u, {0x05u, 0x00u}, "EN I", 1u},
    {0x0185u, 172u, 2u, {0xB9u, 0xA1u,}, "MOV R1,#A1h", 2u},
    {0x0187u, 174u, 1u, {0x81u, 0x00u}, "MOVX A,@R1", 2u},
    {0x0188u, 176u, 2u, {0xB8u, 0x31u,}, "MOV R0,#31h", 2u},
    {0x018Au, 178u, 1u, {0xA0u, 0x00u}, "MOV @R0,A", 1u},
    {0x018Bu, 179u, 2u, {0xB9u, 0xA2u,}, "MOV R1,#A2h", 2u},
    {0x018Du, 181u, 1u, {0x81u, 0x00u}, "MOVX A,@R1", 2u},
    {0x018Eu, 183u, 2u, {0xB8u, 0x32u,}, "MOV R0,#32h", 2u},
    {0x0190u, 185u, 1u, {0xA0u, 0x00u}, "MOV @R0,A", 1u},
    {0x0191u, 186u, 2u, {0xB8u, 0x32u,}, "MOV R0,#32h", 2u},
    {0x0193u, 188u, 1u, {0xF0u, 0x00u}, "MOV A,@R0", 1u},
    {0x0194u, 189u, 2u, {0xC6u, 0x9Bu,}, "JZ 019Bh", 2u},
    {0x0196u, 191u, 2u, {0xB8u, 0x34u,}, "MOV R0,#34h", 2u},
    {0x0198u, 193u, 2u, {0x23u, 0x5Au,}, "MOV A,#5Ah", 2u},
    {0x019Au, 195u, 1u, {0xA0u, 0x00u}, "MOV @R0,A", 1u},
    {0x019Bu, 196u, 2u, {0xB8u, 0x31u,}, "MOV R0,#31h", 2u},
    {0x019Du, 198u, 1u, {0xF0u, 0x00u}, "MOV A,@R0", 1u},
    {0x019Eu, 199u, 2u, {0x53u, 0x08u,}, "ANL A,#08h", 2u},
    {0x01A0u, 201u, 2u, {0xC6u, 0x85u,}, "JZ 0185h", 2u},
    {0x01A2u, 203u, 2u, {0xB8u, 0x33u,}, "MOV R0,#33h", 2u},
    {0x01A4u, 205u, 2u, {0x23u, 0x5Au,}, "MOV A,#5Ah", 2u},
    {0x01A6u, 207u, 1u, {0xA0u, 0x00u}, "MOV @R0,A", 1u},
    {0x01A7u, 208u, 2u, {0x24u, 0x85u,}, "JMP 0185h", 2u}
};

static const uint8_t expected_interrupt_vector[2] = {0x04u, 0x40u};
static const uint8_t expected_service_handler[] = {
    0xD5u, 0xB8u, 0x3Fu, 0xA0u, 0xB9u, 0xA1u, 0x81u,
    0xB8u, 0x30u, 0x10u, 0xB8u, 0x3Fu, 0xF0u, 0x93u
};

static int read_guest_ram(oddytwo_machine *machine, uint8_t ram[ODDYTWO_RAM_BYTES])
{
    size_t capacity = ODDYTWO_RAM_BYTES;
    return oddytwo_machine_read_ram(machine, ram, &capacity) == ODDYTWO_STATUS_OK &&
           capacity == ODDYTWO_RAM_BYTES;
}

static int run_generated_guest(const fixture_image *shim,
                               const fixture_image *cartridge,
                               const oddytwo_input_event *events,
                               size_t event_count,
                               const uint8_t expected[6],
                               uint8_t expected_sprite_pixel,
                               uint8_t expected_grid_pixel,
                               uint8_t expected_tone_byte,
                               const char *scenario,
                               char *detail,
                               size_t detail_capacity)
{
    oddytwo_machine_config config;
    memset(&config, 0, sizeof(config));
    config.profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244;
    config.board_id = ODDYTWO_BOARD_UNBANKED_2K;
    config.shim_route_id = ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM;
    config.cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    config.shim.data = shim->bytes;
    config.shim.size = ODDYTWO_SHIM_BYTES;
    config.cartridge.data = cartridge->bytes;
    config.cartridge.size = ODDYTWO_CARTRIDGE_BYTES;
    config.shim_label = (const uint8_t *)"original reset shim";
    config.shim_label_size = sizeof("original reset shim") - 1u;
    config.cartridge_label = (const uint8_t *)"original diagnostic cartridge";
    config.cartridge_label_size = sizeof("original diagnostic cartridge") - 1u;

    oddytwo_machine *machine = NULL;
    oddytwo_input_event submitted[2];
    oddytwo_run_result run;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    int passed = 0;
    if (detail_capacity > 0u) detail[0] = '\0';
    if (event_count > sizeof(submitted) / sizeof(submitted[0]) ||
        (event_count > 0u && events == NULL)) {
        (void)snprintf(detail, detail_capacity, "%s: invalid fixture input scenario", scenario);
        return 0;
    }
    if (event_count > 0u) {
        memcpy(submitted, events, event_count * sizeof(submitted[0]));
    }
    if (oddytwo_machine_create(&config, &machine) != ODDYTWO_STATUS_OK ||
        machine == NULL) {
        (void)snprintf(detail, detail_capacity, "%s: machine creation failed", scenario);
        return 0;
    }
    if (event_count > 0u &&
        oddytwo_machine_enqueue_input(machine, submitted, event_count) != ODDYTWO_STATUS_OK) {
        (void)snprintf(detail, detail_capacity, "%s: snapshot admission failed", scenario);
        goto cleanup;
    }
    if (event_count > 0u) {
        memset(submitted, 0xA5, event_count * sizeof(submitted[0]));
    }
    if (oddytwo_machine_run_until(machine, 7u, 128u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 7u || run.work_units != 7u || run.instructions != 4u ||
        run.applied_input_events != 0u ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED || !read_guest_ram(machine, ram) ||
        ram[0x20u] != 0x5Au) {
        (void)snprintf(detail, detail_capacity,
                       "%s: reset path did not preserve RAM[20h]=5Ah at tick 7", scenario);
        goto cleanup;
    }
    if (oddytwo_machine_run_until(machine, 88u, 128u, &run) != ODDYTWO_STATUS_OK ||
        run.guest_ticks != 81u || run.work_units != 81u || run.instructions != 43u ||
        run.applied_input_events != event_count ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED || !read_guest_ram(machine, ram)) {
        (void)snprintf(detail, detail_capacity,
                       "%s: guest did not reach the bounded tick-88 observation", scenario);
        goto cleanup;
    }
    {
        static const size_t marker_addresses[6] = {
            0x20u, 0x23u, 0x24u, 0x25u, 0x26u, 0x27u
        };
        for (size_t index = 0u; index < 6u; ++index) {
            if (ram[marker_addresses[index]] != expected[index]) {
                (void)snprintf(detail, detail_capacity,
                               "%s: RAM[%02zXh] expected %02Xh, got %02Xh",
                               scenario, marker_addresses[index],
                               (unsigned)expected[index],
                               (unsigned)ram[marker_addresses[index]]);
                goto cleanup;
            }
        }
    }
    oddytwo_status av_status = oddytwo_machine_run_until(machine, 5984u, 6000u, &run);
    if (av_status != ODDYTWO_STATUS_OK ||
        run.stop_reason != ODDYTWO_STOP_TARGET_REACHED || run.guest_ticks != 5896u ||
        run.work_units != 5896u || !read_guest_ram(machine, ram)) {
        (void)snprintf(detail, detail_capacity,
                       "%s: A/V frame progress status=%d stop=%d ticks=%llu work=%llu",
                       scenario, (int)av_status, (int)run.stop_reason,
                       (unsigned long long)run.guest_ticks,
                       (unsigned long long)run.work_units);
        goto cleanup;
    }
    if (ram[0x30u] != 2u || ram[0x33u] != 0x5Au || ram[0x34u] != 0x5Au) {
        (void)snprintf(detail, detail_capacity,
                       "%s: guest progress/IRQ/collision markers expected 02/5A/5A, got %02X/%02X/%02X",
                       scenario, (unsigned)ram[0x30u], (unsigned)ram[0x33u],
                       (unsigned)ram[0x34u]);
        goto cleanup;
    }
    {
        uint8_t pixels[ODDYTWO_VIDEO_FRAME_BYTES] = {0};
        oddytwo_video_frame_info frame = {0};
        size_t pixel_capacity = sizeof(pixels);
        oddytwo_status video_status = oddytwo_machine_copy_video(
            machine, pixels, &pixel_capacity, &frame);
        if (video_status != ODDYTWO_STATUS_OK) {
            (void)snprintf(detail, detail_capacity,
                           "%s: sprite/grid frame unavailable status=%d",
                           scenario, (int)video_status);
            goto cleanup;
        }
        if (pixel_capacity != sizeof(pixels) ||
            frame.sequence != 1u || frame.completion_guest_tick != 5984u ||
            pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u] != expected_sprite_pixel ||
            pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 28u] != expected_grid_pixel) {
            (void)snprintf(detail, detail_capacity,
                           "%s: sprite/grid frame mismatch status=%d frame=%llu/%llu pixels=%02X/%02X expected=%02X/%02X",
                           scenario, (int)video_status,
                           (unsigned long long)frame.sequence,
                           (unsigned long long)frame.completion_guest_tick,
                           (unsigned)pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 26u],
                           (unsigned)pixels[40u * ODDYTWO_VIDEO_STRIDE_BYTES + 28u],
                           (unsigned)expected_sprite_pixel, (unsigned)expected_grid_pixel);
            goto cleanup;
        }
    }
    {
        oddytwo_audio_sample samples[65];
        size_t sample_count = 0u;
        if (oddytwo_machine_read_audio(machine, samples, 65u, &sample_count) !=
                ODDYTWO_STATUS_OK || sample_count != 65u) {
            (void)snprintf(detail, detail_capacity,
                           "%s: literal circular audio stream mismatch", scenario);
            goto cleanup;
        }
        for (size_t index = 0u; index < sample_count; ++index) {
            uint64_t expected_tick = (uint64_t)(index + 1u) * 91u;
            int16_t expected_value = 0;
            if (index > 0u) {
                size_t bit = (index - 1u) % 24u;
                if (bit < 8u && ((expected_tone_byte >> bit) & 1u) != 0u) {
                    expected_value = 32767;
                }
            }
            if (samples[index].sequence != index + 1u ||
                samples[index].guest_tick != expected_tick ||
                samples[index].value != expected_value) {
                (void)snprintf(detail, detail_capacity,
                               "%s: sample %zu expected tick %llu value %d, got tick %llu value %d",
                               scenario, index + 1u,
                               (unsigned long long)expected_tick, (int)expected_value,
                               (unsigned long long)samples[index].guest_tick,
                               (int)samples[index].value);
                goto cleanup;
            }
        }
    }
    passed = 1;

cleanup:
    oddytwo_machine_destroy(machine);
    return passed;
}

static int case_fixture_rebuild_digest(const char *primary_shim_path,
                                       const char *primary_cartridge_path,
                                       const char *rebuilt_shim_path,
                                       const char *rebuilt_cartridge_path)
{
    fixture_image primary_shim;
    fixture_image primary_cartridge;
    fixture_image rebuilt_shim;
    fixture_image rebuilt_cartridge;
    char detail[192];
    if (!read_image(primary_shim_path, &primary_shim) ||
        !read_image(primary_cartridge_path, &primary_cartridge) ||
        !read_image(rebuilt_shim_path, &rebuilt_shim) ||
        !read_image(rebuilt_cartridge_path, &rebuilt_cartridge)) {
        return report_case("fixture_rebuild_digest", 0,
                           "a generated fixture could not be read");
    }
    if (!has_extent(&primary_shim, ODDYTWO_SHIM_BYTES)) {
        (void)snprintf(detail, sizeof(detail),
                       "expected shim extent %u bytes, got %zu",
                       (unsigned)ODDYTWO_SHIM_BYTES, primary_shim.size);
        return report_case("fixture_rebuild_digest", 0, detail);
    }
    if (!has_extent(&primary_cartridge, ODDYTWO_CARTRIDGE_BYTES)) {
        (void)snprintf(detail, sizeof(detail),
                       "expected cartridge extent %u bytes, got %zu",
                       (unsigned)ODDYTWO_CARTRIDGE_BYTES, primary_cartridge.size);
        return report_case("fixture_rebuild_digest", 0, detail);
    }
    if (!has_extent(&rebuilt_shim, ODDYTWO_SHIM_BYTES) ||
        !has_extent(&rebuilt_cartridge, ODDYTWO_CARTRIDGE_BYTES)) {
        return report_case("fixture_rebuild_digest", 0,
                           "the second generation has a missing or wrong extent");
    }
    if (memcmp(primary_shim.bytes, rebuilt_shim.bytes, ODDYTWO_SHIM_BYTES) != 0 ||
        memcmp(primary_cartridge.bytes, rebuilt_cartridge.bytes,
               ODDYTWO_CARTRIDGE_BYTES) != 0) {
        return report_case("fixture_rebuild_digest", 0,
                           "independent fixture generations differ");
    }
    static const uint8_t correct_markers[6] = {
        0x5Au, 0xE8u, 0xEAu, 0xEDu, 0x5Au, 0x5Au
    };
    static const uint8_t unscheduled_markers[6] = {
        0x5Au, 0xF8u, 0xFFu, 0xFFu, 0x5Au, 0x5Au
    };
    static const uint8_t wrong_contact_markers[6] = {
        0x5Au, 0xC8u, 0xEAu, 0xEDu, 0x5Au, 0x5Au
    };
    static const uint8_t wrong_time_markers[6] = {
        0x5Au, 0xF8u, 0xEAu, 0xEDu, 0x5Au, 0x5Au
    };
    static const uint8_t wrong_port_markers[6] = {
        0x5Au, 0xE8u, 0xEDu, 0xEAu, 0x5Au, 0x5Au
    };
    oddytwo_input_event correct[2];
    memset(correct, 0, sizeof(correct));
    correct[0].guest_tick = 17u;
    correct[0].state.keyboard_rows[0] = 0x01u;
    correct[0].state.joystick_ports[0] =
        ODDYTWO_JOYSTICK_UP | ODDYTWO_JOYSTICK_DOWN | ODDYTWO_JOYSTICK_FIRE;
    correct[0].state.joystick_ports[1] = ODDYTWO_JOYSTICK_RIGHT | ODDYTWO_JOYSTICK_FIRE;
    correct[1].guest_tick = 32u;

    oddytwo_input_event wrong_contact[2];
    memcpy(wrong_contact, correct, sizeof(correct));
    wrong_contact[0].state.keyboard_rows[0] = 0x02u;

    oddytwo_input_event wrong_time[2];
    memcpy(wrong_time, correct, sizeof(correct));
    wrong_time[0].guest_tick = 18u;
    wrong_time[1].guest_tick = 33u;

    oddytwo_input_event wrong_port[2];
    memcpy(wrong_port, correct, sizeof(correct));
    wrong_port[0].state.joystick_ports[0] = correct[0].state.joystick_ports[1];
    wrong_port[0].state.joystick_ports[1] = correct[0].state.joystick_ports[0];

    if (!run_generated_guest(&primary_shim, &primary_cartridge, correct, 2u,
                             correct_markers, 0x0Du, 0x0Cu, 0xEAu,
                             "correct schedule", detail, sizeof(detail)) ||
        !run_generated_guest(&primary_shim, &primary_cartridge, NULL, 0u,
                             unscheduled_markers, 0x0Fu, 0x0Eu, 0xFFu,
                             "unscheduled input", detail, sizeof(detail)) ||
        !run_generated_guest(&primary_shim, &primary_cartridge, wrong_contact, 2u,
                             wrong_contact_markers, 0x09u, 0x0Cu, 0xEAu,
                             "wrong contact", detail, sizeof(detail)) ||
        !run_generated_guest(&primary_shim, &primary_cartridge, wrong_time, 2u,
                             wrong_time_markers, 0x0Fu, 0x0Cu, 0xEAu,
                             "wrong event time", detail, sizeof(detail)) ||
        !run_generated_guest(&primary_shim, &primary_cartridge, wrong_port, 2u,
                             wrong_port_markers, 0x0Du, 0x0Bu, 0xEDu,
                             "wrong electrical port", detail, sizeof(detail))) {
        return report_case("fixture_rebuild_digest", 0, detail);
    }
    return report_case("fixture_rebuild_digest", 1, NULL);
}

static int case_fixture_extent_listing(const char *shim_path,
                                       const char *cartridge_path)
{
    fixture_image shim;
    fixture_image cartridge;
    char detail[192];
    if (!read_image(shim_path, &shim) || !read_image(cartridge_path, &cartridge)) {
        return report_case("fixture_extent_listing", 0,
                           "a generated fixture could not be read");
    }
    if (!has_extent(&shim, ODDYTWO_SHIM_BYTES) ||
        !has_extent(&cartridge, ODDYTWO_CARTRIDGE_BYTES)) {
        return report_case("fixture_extent_listing", 0,
                           "fixture lengths do not match declared extents");
    }

    static const uint8_t expected_shim[] = {0x84u, 0x00u};
    static const uint8_t expected_cartridge[] = {
        0xB8u, 0x20u, 0x23u, 0x5Au, 0xA0u, 0x24u, 0x00u
    };
    if (memcmp(shim.bytes, expected_shim, sizeof(expected_shim)) != 0 ||
        memcmp(cartridge.bytes, expected_cartridge, sizeof(expected_cartridge)) != 0) {
        return report_case("fixture_extent_listing", 0,
                           "an instruction byte differs from the literal listing");
    }
    if (memcmp(&shim.bytes[3u], expected_interrupt_vector,
               sizeof(expected_interrupt_vector)) != 0) {
        return report_case("fixture_extent_listing", 0,
                           "interrupt vector differs from the literal service route");
    }
    for (size_t i = sizeof(expected_shim); i < 3u; ++i) {
        if (shim.bytes[i] != 0u) {
            return report_case("fixture_extent_listing", 0,
                               "reset-vector fill bytes must remain zero");
        }
    }
    for (size_t i = 5u; i < 0x0040u; ++i) {
        if (shim.bytes[i] != 0u) {
            return report_case("fixture_extent_listing", 0,
                               "shim fill bytes must be zero before the service handler");
        }
    }
    if (memcmp(&shim.bytes[0x0040u], expected_service_handler,
               sizeof(expected_service_handler)) != 0) {
        return report_case("fixture_extent_listing", 0,
                           "service handler differs from its independent literal bytes");
    }
    for (size_t i = 0x0040u + sizeof(expected_service_handler); i < 0x0100u; ++i) {
        if (shim.bytes[i] != 0u) {
            return report_case("fixture_extent_listing", 0,
                               "shim fill bytes must be zero before its internal guest");
        }
    }
    size_t next_address = 0x0100u;
    for (size_t index = 0u;
         index < sizeof(expected_internal_guest) / sizeof(expected_internal_guest[0]);
         ++index) {
        const fixture_instruction_listing *instruction = &expected_internal_guest[index];
        if (instruction->address != next_address ||
            (instruction->size != 1u && instruction->size != 2u) ||
            memcmp(&shim.bytes[instruction->address], instruction->bytes,
                   instruction->size) != 0) {
            (void)snprintf(detail, sizeof(detail),
                           "literal mismatch at %04Xh tick %llu (%s)",
                           (unsigned)instruction->address,
                           (unsigned long long)instruction->dispatch_tick,
                           instruction->mnemonic);
            return report_case("fixture_extent_listing", 0, detail);
        }
        next_address += instruction->size;
    }
    if (next_address != 0x013Fu || shim.bytes[next_address] != 0u) {
        return report_case("fixture_extent_listing", 0,
                           "one-byte fill gap before the extended A/V guest changed");
    }
    next_address = 0x0140u;
    uint64_t next_tick = 90u;
    for (size_t index = 0u;
         index < sizeof(expected_av_guest) / sizeof(expected_av_guest[0]); ++index) {
        const fixture_av_instruction_listing *instruction = &expected_av_guest[index];
        if (instruction->address != next_address ||
            instruction->dispatch_tick != next_tick || instruction->cycles == 0u ||
            (instruction->size != 1u && instruction->size != 2u) ||
            memcmp(&shim.bytes[instruction->address], instruction->bytes,
                   instruction->size) != 0) {
            (void)snprintf(detail, sizeof(detail),
                           "A/V literal mismatch at %04Xh tick %llu (%s)",
                           (unsigned)instruction->address,
                           (unsigned long long)instruction->dispatch_tick,
                           instruction->mnemonic);
            return report_case("fixture_extent_listing", 0, detail);
        }
        next_address += instruction->size;
        next_tick += instruction->cycles;
    }
    if (next_address != 0x01A9u || next_tick != 210u) {
        return report_case("fixture_extent_listing", 0,
                           "A/V literal ledger has the wrong extent or dispatch duration");
    }
    for (size_t i = next_address; i < ODDYTWO_SHIM_BYTES; ++i) {
        if (shim.bytes[i] != 0u) {
            return report_case("fixture_extent_listing", 0,
                               "shim fill bytes must be zero after the internal guest");
        }
    }
    for (size_t i = sizeof(expected_cartridge);
         i < ODDYTWO_CARTRIDGE_BYTES; ++i) {
        if (cartridge.bytes[i] != 0u) {
            return report_case("fixture_extent_listing", 0,
                               "cartridge fill bytes must be zero after the internal-shim jump");
        }
    }
    return report_case("fixture_extent_listing", 1, NULL);
}

int main(int argc, char **argv)
{
    if (argc == 6 && strcmp(argv[1], "fixture_rebuild_digest") == 0) {
        return case_fixture_rebuild_digest(argv[2], argv[3], argv[4], argv[5]);
    }
    if (argc == 4 && strcmp(argv[1], "fixture_extent_listing") == 0) {
        return case_fixture_extent_listing(argv[2], argv[3]);
    }
    fprintf(stderr, "expected a named fixture case and its image paths\n");
    return 2;
}
