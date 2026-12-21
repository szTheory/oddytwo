#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Original synthetic stock fixtures. No owner bytes are used. The BIOS selects
   the VDC-only path and jumps to the cartridge. The stock cartridge scans
   keyboard row 1, joystick port 0 and joystick port 1, then copies the three
   reads into the three sprites' attribute registers. The sprites sit at fixed
   Y positions 40, 80 and 120 with the same X, so each input class shows up in
   its own on-screen region. The trap cartridge's first byte is the project's
   unsupported-opcode trap. */

#define BIOS_EXTENT 1024u
#define CHARSET_EXTENT 512u
#define CARTRIDGE_EXTENT 2048u
#define PROGRAM_BASE 0x0400u
#define PROGRAM_LIMIT 0x0500u
#define OUTPUT_PATH_CAPACITY 4096u
#define GUEST_JMP_OFFSET 0x5Fu

static const uint8_t bios_program[] = {
    0x23u, 0xB7u, /* MOV A,#B7h: select the VDC-only path */
    0x39u,        /* OUTL P1,A */
    0x84u, 0x00u  /* JMP 0400h: enter the cartridge */
};

static const uint8_t guest_program[] = {
    /* 0400h: read keyboard row 1 and retain it in internal RAM[20h]. */
    0x23u, 0xFBu,             /* MOV A,#FBh: bus reads enabled */
    0x39u,                    /* OUTL P1,A */
    0x23u, 0xF9u,             /* MOV A,#F9h: keyboard row 1 */
    0x3Au,                    /* OUTL P2,A */
    0x0Au,                    /* IN A,P2 */
    0xB8u, 0x20u,             /* MOV R0,#20h */
    0xA0u,                    /* MOV @R0,A */
    /* Read joystick port 0 and retain it in RAM[21h]. */
    0x23u, 0xF8u,             /* MOV A,#F8h: joystick port 0 */
    0x3Au,                    /* OUTL P2,A */
    0x08u,                    /* INS A,BUS */
    0xB8u, 0x21u,             /* MOV R0,#21h */
    0xA0u,                    /* MOV @R0,A */
    /* Read joystick port 1 and retain it in RAM[22h]. */
    0x23u, 0xF9u,             /* MOV A,#F9h: joystick port 1 */
    0x3Au,                    /* OUTL P2,A */
    0x08u,                    /* INS A,BUS */
    0xB8u, 0x22u,             /* MOV R0,#22h */
    0xA0u,                    /* MOV @R0,A */
    /* Switch to the VDC and publish the three reads. */
    0x23u, 0xB7u,             /* MOV A,#B7h: VDC-only select */
    0x39u,                    /* OUTL P1,A */
    0xB8u, 0x20u,             /* MOV R0,#20h */
    0xF0u,                    /* MOV A,@R0 */
    0xB9u, 0x02u,             /* MOV R1,#02h: sprite 0 attribute */
    0x91u,                    /* MOVX @R1,A */
    0xB8u, 0x21u,             /* MOV R0,#21h */
    0xF0u,                    /* MOV A,@R0 */
    0xB9u, 0x06u,             /* MOV R1,#06h: sprite 1 attribute */
    0x91u,                    /* MOVX @R1,A */
    0xB8u, 0x22u,             /* MOV R0,#22h */
    0xF0u,                    /* MOV A,@R0 */
    0xB9u, 0x0Au,             /* MOV R1,#0Ah: sprite 2 attribute */
    0x91u,                    /* MOVX @R1,A */
    /* Give the three sprites visible positions and shapes. */
    0xB9u, 0x00u, 0x23u, 0x28u, 0x91u, /* sprite 0 Y=40 */
    0xB9u, 0x01u, 0x23u, 0x0Au, 0x91u, /* sprite 0 X=10 */
    0xB9u, 0x80u, 0x23u, 0x01u, 0x91u, /* sprite 0 shape */
    0xB9u, 0x04u, 0x23u, 0x50u, 0x91u, /* sprite 1 Y=80 */
    0xB9u, 0x05u, 0x23u, 0x0Au, 0x91u, /* sprite 1 X=10 */
    0xB9u, 0x88u, 0x23u, 0x01u, 0x91u, /* sprite 1 shape */
    0xB9u, 0x08u, 0x23u, 0x78u, 0x91u, /* sprite 2 Y=120 */
    0xB9u, 0x09u, 0x23u, 0x0Au, 0x91u, /* sprite 2 X=10 */
    0xB9u, 0x90u, 0x23u, 0x01u, 0x91u, /* sprite 2 shape */
    0xB9u, 0xA0u, 0x23u, 0x20u, 0x91u, /* display on */
    0x84u, 0x00u              /* JMP 0400h: rescan each pass */
};

static const uint8_t trap_program[] = {0x06u};

_Static_assert(PROGRAM_BASE + sizeof(guest_program) <= PROGRAM_LIMIT,
               "stock guest must fit inside the cartridge's first 2 KiB page");
_Static_assert(((PROGRAM_BASE + GUEST_JMP_OFFSET) & 0x0F00u) == PROGRAM_BASE,
               "the loop jump must stay in the cartridge's first page");
_Static_assert(GUEST_JMP_OFFSET + 2u <= sizeof(guest_program),
               "the loop jump must be present in the guest program");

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

static int build_bios(uint8_t bios[BIOS_EXTENT])
{
    memset(bios, 0, BIOS_EXTENT);
    return write_at(bios, BIOS_EXTENT, 0u, bios_program, sizeof(bios_program));
}

static int build_charset(uint8_t charset[CHARSET_EXTENT])
{
    memset(charset, 0, CHARSET_EXTENT);
    charset[0x03Fu] = 0xA0u;
    charset[0x040u] = 0xC0u;
    charset[0x15Fu] = 0x14u;
    return 1;
}

static int build_cartridge(uint8_t cartridge[CARTRIDGE_EXTENT])
{
    memset(cartridge, 0, CARTRIDGE_EXTENT);
    return write_at(cartridge, CARTRIDGE_EXTENT, 0u, guest_program,
                    sizeof(guest_program));
}

static int build_trap(uint8_t cartridge[CARTRIDGE_EXTENT])
{
    memset(cartridge, 0, CARTRIDGE_EXTENT);
    return write_at(cartridge, CARTRIDGE_EXTENT, 0u, trap_program,
                    sizeof(trap_program));
}

static int output_path(char *path, size_t capacity, const char *directory,
                       const char *name)
{
    if (path == NULL || capacity == 0u || directory == NULL ||
        directory[0] == '\0' || name == NULL) {
        return 0;
    }
    int written = snprintf(path, capacity, "%s/%s", directory, name);
    return written >= 0 && (size_t)written < capacity;
}

static int write_exclusive(const char *path, const uint8_t *bytes,
                           size_t extent, int *created)
{
    if (path == NULL || bytes == NULL || extent == 0u || created == NULL) return 0;
    FILE *output = fopen(path, "wbx");
    if (output == NULL) return 0;
    *created = 1;
    int failed = fwrite(bytes, 1u, extent, output) != extent;
    if (fclose(output) != 0) failed = 1;
    return failed == 0;
}

int main(int argc, char **argv)
{
    if (argc != 2 || argv[1] == NULL || argv[1][0] == '\0') {
        fprintf(stderr, "expected an existing output directory\n");
        return 2;
    }

    uint8_t bios[BIOS_EXTENT];
    uint8_t charset[CHARSET_EXTENT];
    uint8_t cartridge[CARTRIDGE_EXTENT];
    uint8_t trap[CARTRIDGE_EXTENT];
    char bios_path[OUTPUT_PATH_CAPACITY];
    char charset_path[OUTPUT_PATH_CAPACITY];
    char cartridge_path[OUTPUT_PATH_CAPACITY];
    char trap_path[OUTPUT_PATH_CAPACITY];
    if (!build_bios(bios) || !build_charset(charset) ||
        !build_cartridge(cartridge) || !build_trap(trap) ||
        !output_path(bios_path, sizeof(bios_path), argv[1], "o2rom.bin") ||
        !output_path(charset_path, sizeof(charset_path), argv[1],
                     "charset_i8244.bin") ||
        !output_path(cartridge_path, sizeof(cartridge_path), argv[1],
                     "stock-cartridge.bin") ||
        !output_path(trap_path, sizeof(trap_path), argv[1],
                     "trap-cartridge.bin")) {
        fprintf(stderr, "could not compose the stock fixture\n");
        return 1;
    }

    int bios_created = 0;
    int charset_created = 0;
    int cartridge_created = 0;
    int trap_created = 0;
    if (!write_exclusive(bios_path, bios, sizeof(bios), &bios_created) ||
        !write_exclusive(charset_path, charset, sizeof(charset),
                         &charset_created) ||
        !write_exclusive(cartridge_path, cartridge, sizeof(cartridge),
                         &cartridge_created) ||
        !write_exclusive(trap_path, trap, sizeof(trap), &trap_created)) {
        if (trap_created != 0) (void)remove(trap_path);
        if (cartridge_created != 0) (void)remove(cartridge_path);
        if (charset_created != 0) (void)remove(charset_path);
        if (bios_created != 0) (void)remove(bios_path);
        fprintf(stderr, "could not exclusively write the stock fixture files\n");
        return 1;
    }
    return 0;
}
