/*
 * Original OddyTwo Apache-2.0 guest-side Hello compatibility services.
 * The byte listing below is intentionally explicit so the generated code can
 * be reviewed against the MCS-48 instruction set and native VDC bus model.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum {
    FIRMWARE_EXTENT = 1024,
    GLYPH_EXTENT = 512,
    OUTPUT_PATH_CAPACITY = 4096,
    GFXOFF_ADDRESS = 0x011C,
    GFXON_ADDRESS = 0x0127,
    PRINTCHAR_ADDRESS = 0x03EA,
    PRINTCHAR_BODY = 0x0180,
    STARTUP_ADDRESS = 0x02C3
};

static int image_write(uint8_t *image, size_t extent, size_t offset,
                       const uint8_t *bytes, size_t size)
{
    if (image == NULL || bytes == NULL || size == 0u || offset > extent ||
        size > extent - offset) return 0;
    memcpy(&image[offset], bytes, size);
    return 1;
}

static int append(uint8_t *image, size_t *cursor, size_t end, uint8_t byte)
{
    if (image == NULL || cursor == NULL || *cursor >= end) return 0;
    image[(*cursor)++] = byte;
    return 1;
}

static int append_pair(uint8_t *image, size_t *cursor, size_t end,
                       uint8_t opcode, uint8_t operand)
{
    return append(image, cursor, end, opcode) &&
           append(image, cursor, end, operand);
}

static int build_printchar(uint8_t firmware[FIRMWARE_EXTENT])
{
    size_t cursor = PRINTCHAR_BODY;
    size_t end = FIRMWARE_EXTENT;
    size_t jnc_operand;
    size_t jmp_operand;

#define EMIT(value) do { if (!append(firmware, &cursor, end, (uint8_t)(value))) return 0; } while (0)
#define EMIT2(opcode, operand) do { if (!append_pair(firmware, &cursor, end, (uint8_t)(opcode), (uint8_t)(operand))) return 0; } while (0)

    /* Select VDC only, then write Y and X through the guest MOVX bus. */
    EMIT2(0x23u, 0xB7u); /* MOV A,#B7h */
    EMIT(0x39u);         /* OUTL P1,A */
    EMIT(0xFCu);         /* MOV A,R4: Y */
    EMIT(0x90u);         /* MOVX @R0,A */
    EMIT(0x18u);         /* INC R0 */
    EMIT(0xFBu);         /* MOV A,R3: X */
    EMIT(0x90u);         /* MOVX @R0,A */
    EMIT(0x18u);         /* INC R0 */

    /* Save index*8 and original bit 5 in R5; bit 5 rotates to bit 0. */
    EMIT(0xFDu);         /* MOV A,R5 */
    EMIT(0xE7u);         /* RL A */
    EMIT(0xE7u);         /* RL A */
    EMIT(0xE7u);         /* RL A */
    EMIT2(0x53u, 0xF9u); /* ANL A,#F9h: retain rotated index bit 5 */
    EMIT(0xADu);         /* MOV R5,A */

    /* R7 = ~(Y >> 1); carry-in one implements low-byte subtraction. */
    EMIT(0xFCu);         /* MOV A,R4 */
    EMIT(0x97u);         /* CLR C */
    EMIT(0x67u);         /* RRC A */
    EMIT(0xAFu);         /* MOV R7,A */
    EMIT(0xFFu);         /* MOV A,R7 */
    EMIT(0x37u);         /* CPL A */
    EMIT(0xAFu);         /* MOV R7,A */

    /* Product low minus Y/2; C is set exactly when the nine-bit result did not borrow. */
    EMIT(0xFDu);         /* MOV A,R5 */
    EMIT2(0x53u, 0xF8u); /* ANL A,#F8h */
    EMIT(0x97u);         /* CLR C */
    EMIT(0xA7u);         /* CPL C: set carry for subtraction */
    EMIT(0x7Fu);         /* ADDC A,R7 */
    EMIT(0xAFu);         /* MOV R7,A: retain transmitted low byte */
    EMIT(0x90u);         /* MOVX @R0,A */

    /* Result bit 8 is index bit 5 XOR the low-byte borrow. */
    EMIT(0xE6u);         /* JNC borrow */
    jnc_operand = cursor;
    EMIT(0x00u);
    EMIT(0xFDu);         /* MOV A,R5 */
    EMIT2(0x53u, 0x01u); /* ANL A,#01h */
    EMIT(0x24u);         /* JMP merged high bit (page 1) */
    jmp_operand = cursor;
    EMIT(0x00u);
    size_t borrow_address = cursor;
    EMIT(0xFDu);         /* MOV A,R5 */
    EMIT2(0x53u, 0x01u); /* ANL A,#01h */
    EMIT2(0xD3u, 0x01u); /* XRL A,#01h */
    size_t merged_address = cursor;
    if (borrow_address > 0x01FFu || merged_address > 0x01FFu) return 0;
    firmware[jnc_operand] = (uint8_t)borrow_address;
    firmware[jmp_operand] = (uint8_t)merged_address;

    /* Combine address bit 8 with VDC byte 3 bit 0 and guest color bits. */
    EMIT(0x4Eu);         /* ORL A,R6 */
    EMIT(0xAEu);         /* MOV R6,A */

    /* Write pointer high/color, return pointer bytes, and advance guest X. */
    EMIT(0x18u);         /* INC R0 */
    EMIT(0xFEu);         /* MOV A,R6 */
    EMIT(0x90u);         /* MOVX @R0,A */
    EMIT(0x18u);         /* INC R0 */
    EMIT(0xFFu);         /* MOV A,R7 */
    EMIT(0xADu);         /* MOV R5,A */
    for (size_t index = 0u; index < 8u; ++index) EMIT(0x1Bu); /* INC R3 */
    EMIT(0x83u);         /* RET */

#undef EMIT
#undef EMIT2
    return cursor <= end;
}

static void build_glyphs(uint8_t glyphs[GLYPH_EXTENT])
{
    static const uint8_t h[] = {0x44u, 0x44u, 0x44u, 0x7Cu, 0x44u, 0x44u, 0x44u};
    static const uint8_t e[] = {0x7Cu, 0x40u, 0x40u, 0x78u, 0x40u, 0x40u, 0x7Cu};
    static const uint8_t l[] = {0x40u, 0x40u, 0x40u, 0x40u, 0x40u, 0x40u, 0x7Cu};
    static const uint8_t o[] = {0x38u, 0x44u, 0x44u, 0x44u, 0x44u, 0x44u, 0x38u};
    static const uint8_t w[] = {0x44u, 0x44u, 0x44u, 0x54u, 0x54u, 0x54u, 0x28u};
    static const uint8_t r[] = {0x78u, 0x44u, 0x44u, 0x78u, 0x50u, 0x48u, 0x44u};
    static const uint8_t d[] = {0x78u, 0x44u, 0x44u, 0x44u, 0x44u, 0x44u, 0x78u};

    memset(glyphs, 0, GLYPH_EXTENT);
    memcpy(&glyphs[0x1Du * 8u], h, sizeof(h));
    memcpy(&glyphs[0x12u * 8u], e, sizeof(e));
    memcpy(&glyphs[0x0Eu * 8u], l, sizeof(l));
    memcpy(&glyphs[0x17u * 8u], o, sizeof(o));
    memcpy(&glyphs[0x11u * 8u], w, sizeof(w));
    memcpy(&glyphs[0x13u * 8u], r, sizeof(r));
    memcpy(&glyphs[0x1Au * 8u], d, sizeof(d));
}

static int build_firmware(uint8_t firmware[FIRMWARE_EXTENT])
{
    static const uint8_t reset[] = {0x84u, 0x00u}; /* JMP 0400h */
    static const uint8_t gfxoff[] = {
        0x23u, 0xB7u, 0x39u, 0xB9u, 0xA0u, 0x23u, 0x00u, 0x91u, 0x83u
    };
    static const uint8_t gfxon[] = {
        0x23u, 0xB7u, 0x39u, 0xB9u, 0xA0u, 0x23u, 0x20u, 0x91u, 0x83u
    };
    static const uint8_t printchar_entry[] = {0x24u, 0x80u}; /* JMP 0180h */
    static const uint8_t startup[] = {
        0x15u,             /* DIS I */
        0x35u,             /* DIS TCNTI */
        0x23u, 0xB7u,      /* MOV A,#B7h */
        0x39u,             /* OUTL P1,A */
        0xB9u, 0xA0u,      /* MOV R1,#A0h */
        0x23u, 0x20u,      /* MOV A,#20h */
        0x91u,             /* MOVX @R1,A */
        0x84u, 0x08u       /* JMP 0408h */
    };

    memset(firmware, 0, FIRMWARE_EXTENT);
    return image_write(firmware, FIRMWARE_EXTENT, 0u, reset, sizeof(reset)) &&
           image_write(firmware, FIRMWARE_EXTENT, GFXOFF_ADDRESS,
                       gfxoff, sizeof(gfxoff)) &&
           image_write(firmware, FIRMWARE_EXTENT, GFXON_ADDRESS,
                       gfxon, sizeof(gfxon)) &&
           image_write(firmware, FIRMWARE_EXTENT, PRINTCHAR_ADDRESS,
                       printchar_entry, sizeof(printchar_entry)) &&
           image_write(firmware, FIRMWARE_EXTENT, STARTUP_ADDRESS,
                       startup, sizeof(startup)) &&
           build_printchar(firmware);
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

    uint8_t firmware[FIRMWARE_EXTENT];
    uint8_t glyphs[GLYPH_EXTENT];
    char firmware_path[OUTPUT_PATH_CAPACITY];
    char glyphs_path[OUTPUT_PATH_CAPACITY];
    build_glyphs(glyphs);
    if (!build_firmware(firmware) ||
        !output_path(firmware_path, sizeof(firmware_path), argv[1],
                     "hello-firmware.bin") ||
        !output_path(glyphs_path, sizeof(glyphs_path), argv[1],
                     "hello-glyphs.bin")) {
        fprintf(stderr, "could not compose original Hello services\n");
        return 1;
    }

    int firmware_created = 0;
    int glyphs_created = 0;
    if (!write_exclusive(firmware_path, firmware, sizeof(firmware),
                         &firmware_created) ||
        !write_exclusive(glyphs_path, glyphs, sizeof(glyphs), &glyphs_created)) {
        if (glyphs_created != 0) (void)remove(glyphs_path);
        if (firmware_created != 0) (void)remove(firmware_path);
        fprintf(stderr, "could not exclusively write both Hello fixture files\n");
        return 1;
    }
    return 0;
}
