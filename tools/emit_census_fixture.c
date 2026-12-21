#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Original census fixture bytes. The firmware selects the VDC-only span,
   writes one mapped quad register (40h), reads it back, and jumps to the
   cartridge, whose first byte is the project's unsupported-opcode trap. The
   40h write is handled by the total VDC write map; the 40h read remains the
   positive unhandled-read control. */

#define FIRMWARE_EXTENT 1024u
#define CARTRIDGE_EXTENT 2048u

static int write_at(uint8_t *image, size_t extent, size_t offset,
                    const uint8_t *bytes, size_t size)
{
    if (image == NULL || bytes == NULL || size == 0u || offset > extent ||
        size > extent - offset) {
        return 0;
    }
    memcpy(&image[offset], bytes, size);
    return 1;
}

static int build_images(uint8_t firmware[FIRMWARE_EXTENT],
                        uint8_t cartridge[CARTRIDGE_EXTENT])
{
    static const uint8_t firmware_start[] = {
        0x23u, 0xB7u, /* MOV A,#B7h: VDC-only select */
        0x39u,        /* OUTL P1,A */
        0xB9u, 0x40u, /* MOV R1,#40h */
        0x23u, 0x00u, /* MOV A,#00h */
        0x91u,        /* MOVX @R1,A: unhandled VDC write 40h */
        0x81u,        /* MOVX A,@R1: unhandled VDC read 40h */
        0x84u, 0x00u  /* JMP 0400h: enter the cartridge */
    };
    static const uint8_t cartridge_trap[] = {0x06u};

    if (firmware == NULL || cartridge == NULL) return 0;
    memset(firmware, 0, FIRMWARE_EXTENT);
    memset(cartridge, 0, CARTRIDGE_EXTENT);
    return write_at(firmware, FIRMWARE_EXTENT, 0u, firmware_start,
                    sizeof(firmware_start)) &&
           write_at(cartridge, CARTRIDGE_EXTENT, 0u, cartridge_trap,
                    sizeof(cartridge_trap));
}

static int write_image(const char *path, const uint8_t *bytes, size_t extent)
{
    if (path == NULL || bytes == NULL || extent == 0u) return 0;
    FILE *output = fopen(path, "wb");
    if (output == NULL) return 0;
    size_t written = fwrite(bytes, 1u, extent, output);
    int failed = written != extent;
    if (fclose(output) != 0) failed = 1;
    return failed == 0;
}

static int output_path(char *path, size_t capacity, const char *directory,
                       const char *name)
{
    if (path == NULL || capacity == 0u || directory == NULL || name == NULL) return 0;
    int written = snprintf(path, capacity, "%s/%s", directory, name);
    return written >= 0 && (size_t)written < capacity;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "expected output directory\n");
        return 2;
    }

    uint8_t firmware[FIRMWARE_EXTENT];
    uint8_t cartridge[CARTRIDGE_EXTENT];
    char firmware_path[4096];
    char cartridge_path[4096];
    if (!build_images(firmware, cartridge) ||
        !output_path(firmware_path, sizeof(firmware_path), argv[1],
                     "census-firmware.bin") ||
        !output_path(cartridge_path, sizeof(cartridge_path), argv[1],
                     "census-cartridge.bin")) {
        fprintf(stderr, "could not compose the census fixture\n");
        return 1;
    }
    if (!write_image(firmware_path, firmware, sizeof(firmware)) ||
        !write_image(cartridge_path, cartridge, sizeof(cartridge))) {
        fprintf(stderr, "could not write both census images\n");
        return 1;
    }
    return 0;
}
