#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CARTRIDGE_EXTENT 2048u
#define CHARACTER_TABLE_EXTENT 512u
#define PROGRAM_BASE 0x0400u
#define PROGRAM_LIMIT 0x0C00u
#define OUTPUT_PATH_CAPACITY 4096u
#define WAIT_VBLANK_OFFSET 0x21u
#define WAIT_VBLANK_OPERAND_OFFSET 0x27u
#define IDLE_OFFSET 0x3Cu

static const uint8_t guest_program[] = {
    0x23u, 0xB7u,             /* MOV A,#B7h: select the VDC-only path */
    0x39u,                     /* OUTL P1,A */
    0xB9u, 0xA0u, 0x23u, 0x00u, 0x91u, /* A0=00h: foreground off */
    0xB9u, 0x10u, 0x23u, 0x28u, 0x91u, /* character Y=28h */
    0xB9u, 0x11u, 0x23u, 0x08u, 0x91u, /* character X=08h */
    0xB9u, 0x12u, 0x23u, 0x2Bu, 0x91u, /* pointer=2Bh */
    0xB9u, 0x13u, 0x23u, 0x04u, 0x91u, /* color=04h */
    0xB9u, 0xA0u, 0x23u, 0x20u, 0x91u, /* foreground on */
    0xB9u, 0xA1u,             /* MOV R1,#A1h */
    0x81u,                     /* MOVX A,@R1 */
    0x53u, 0x08u,             /* ANL A,#08h: VBlank bit */
    0xC6u, WAIT_VBLANK_OFFSET, /* JZ back to the same-page poll */
    0xB9u, 0xA0u, 0x23u, 0x00u, 0x91u, /* A0=00h before object writes */
    0xB9u, 0x12u, 0x23u, 0x4Bu, 0x91u, /* pointer=4Bh: set table bit 8 */
    0xB9u, 0x13u, 0x23u, 0x05u, 0x91u, /* color=05h */
    0xB9u, 0xA0u, 0x23u, 0x20u, 0x91u, /* foreground on */
    0x84u, IDLE_OFFSET        /* JMP to the bounded idle loop */
};

_Static_assert(sizeof(guest_program) == IDLE_OFFSET + 2u,
               "guest byte offsets must match the audited branch and idle addresses");
_Static_assert(((PROGRAM_BASE + WAIT_VBLANK_OPERAND_OFFSET) & 0x0F00u) ==
               ((PROGRAM_BASE + WAIT_VBLANK_OFFSET) & 0x0F00u),
               "conditional VBlank branch must stay on its operand page");
_Static_assert(((PROGRAM_BASE + IDLE_OFFSET) & 0x0F00u) == PROGRAM_BASE,
               "idle jump must remain in the cartridge's current 2 KiB page");
_Static_assert(PROGRAM_BASE + sizeof(guest_program) <= PROGRAM_LIMIT,
               "guest program must fit inside the 2 KiB cartridge window");

static int image_write(uint8_t *image, size_t extent, size_t offset,
                       const uint8_t *bytes, size_t size)
{
    if (image == NULL || bytes == NULL || size == 0u || offset > extent ||
        size > extent - offset) return 0;
    memcpy(&image[offset], bytes, size);
    return 1;
}

static int build_cartridge(uint8_t cartridge[CARTRIDGE_EXTENT])
{
    memset(cartridge, 0, CARTRIDGE_EXTENT);
    return image_write(cartridge, CARTRIDGE_EXTENT, 0u,
                       guest_program, sizeof(guest_program));
}

static void build_table(uint8_t table[CHARACTER_TABLE_EXTENT])
{
    memset(table, 0, CHARACTER_TABLE_EXTENT);
    table[0x03Fu] = 0xA0u;
    table[0x040u] = 0xC0u;
    table[0x15Fu] = 0x14u;
}

static int output_path(char *path, size_t capacity,
                       const char *directory, const char *name)
{
    if (path == NULL || capacity == 0u || directory == NULL ||
        directory[0] == '\0' || name == NULL) return 0;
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

    uint8_t cartridge[CARTRIDGE_EXTENT];
    uint8_t table[CHARACTER_TABLE_EXTENT];
    char cartridge_path[OUTPUT_PATH_CAPACITY];
    char table_path[OUTPUT_PATH_CAPACITY];
    build_table(table);
    if (!build_cartridge(cartridge) ||
        !output_path(cartridge_path, sizeof(cartridge_path), argv[1],
                     "character-cartridge.bin") ||
        !output_path(table_path, sizeof(table_path), argv[1],
                     "character-table.bin")) {
        fprintf(stderr, "could not compose the original character fixture\n");
        return 1;
    }

    int cartridge_created = 0;
    int table_created = 0;
    if (!write_exclusive(cartridge_path, cartridge, sizeof(cartridge),
                         &cartridge_created) ||
        !write_exclusive(table_path, table, sizeof(table), &table_created)) {
        if (table_created != 0) (void)remove(table_path);
        if (cartridge_created != 0) (void)remove(cartridge_path);
        fprintf(stderr, "could not exclusively write both character fixture files\n");
        return 1;
    }
    return 0;
}
