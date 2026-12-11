#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SHIM_EXTENT 1024u
#define CARTRIDGE_EXTENT 2048u

static int write_at(uint8_t *image,
                    size_t extent,
                    size_t offset,
                    const uint8_t *bytes,
                    size_t size)
{
    if (image == NULL || bytes == NULL || size == 0u || offset > extent ||
        size > extent - offset) {
        return 0;
    }
    memcpy(&image[offset], bytes, size);
    return 1;
}

static int build_images(uint8_t shim[SHIM_EXTENT],
                        uint8_t cartridge[CARTRIDGE_EXTENT])
{
    static const uint8_t reset_jump[] = {0x84u, 0x00u};
    static const uint8_t cartridge_boot[] = {
        0xB8u, 0x20u, /* MOV R0,#20h */
        0x23u, 0x5Au, /* MOV A,#5Ah */
        0xA0u,        /* MOV @R0,A */
        0x24u, 0x00u  /* JMP 0100h in the internal shim */
    };
    static const uint8_t input_copy_guest[] = {
        0x23u, 0xFBu,             /* 0100h t=9:  MOV A,#FBh */
        0x39u,                    /* 0102h t=11: OUTL P1,A */
        0x23u, 0xF8u,             /* 0103h t=13: MOV A,#F8h */
        0x3Au,                    /* 0105h t=15: OUTL P2,A */
        0x0Au,                    /* 0106h t=17: IN A,P2 */
        0xB8u, 0x23u,             /* 0107h t=19: MOV R0,#23h */
        0xA0u,                    /* 0109h t=21: MOV @R0,A; stored by 22 */
        0x08u,                    /* 010Ah t=22: INS A,BUS */
        0xB8u, 0x24u,             /* 010Bh t=24: MOV R0,#24h */
        0xA0u,                    /* 010Dh t=26: MOV @R0,A; stored by 27 */
        0x23u, 0xF9u,             /* 010Eh t=27: MOV A,#F9h */
        0x3Au,                    /* 0110h t=29: OUTL P2,A */
        0x08u,                    /* 0111h t=31: INS A,BUS */
        0xB8u, 0x25u,             /* 0112h t=33: MOV R0,#25h */
        0xA0u,                    /* 0114h t=35: MOV @R0,A; stored by 36 */
        0x23u, 0xAFu,             /* 0115h t=36: MOV A,#AFh (RAM only) */
        0x39u,                    /* 0117h t=38: OUTL P1,A */
        0xB8u, 0x6Au,             /* 0118h t=40: MOV R0,#6Ah */
        0x23u, 0x5Au,             /* 011Ah t=42: MOV A,#5Ah */
        0x90u,                    /* 011Ch t=44: MOVX @R0,A; seed RAM[6Ah] */
        0x23u, 0xB7u,             /* 011Dh t=46: MOV A,#B7h (VDC only) */
        0x39u,                    /* 011Fh t=48: OUTL P1,A */
        0xB9u, 0xA0u,             /* 0120h t=50: MOV R1,#A0h */
        0x23u, 0x00u,             /* 0122h t=52: MOV A,#00h */
        0x91u,                    /* 0124h t=54: MOVX @R1,A; disable display */
        0xB9u, 0x80u,             /* 0125h t=56: MOV R1,#80h */
        0x91u,                    /* 0127h t=58: MOVX @R1,A; initialize shape */
        0x23u, 0xE7u,             /* 0128h t=60: MOV A,#E7h (exact copy) */
        0x39u,                    /* 012Ah t=62: OUTL P1,A */
        0x80u,                    /* 012Bh t=64: MOVX A,@R0; read RAM[6Ah] */
        0x91u,                    /* 012Ch t=66: MOVX @R1,A; write VDC[80h] */
        0x23u, 0xB7u,             /* 012Dh t=68: MOV A,#B7h (VDC only) */
        0x39u,                    /* 012Fh t=70: OUTL P1,A */
        0x81u,                    /* 0130h t=72: MOVX A,@R1; read VDC[80h] */
        0xB8u, 0x26u,             /* 0131h t=74: MOV R0,#26h */
        0xA0u,                    /* 0133h t=76: MOV @R0,A; stored by 77 */
        0x23u, 0xAFu,             /* 0134h t=77: MOV A,#AFh (RAM only) */
        0x39u,                    /* 0136h t=79: OUTL P1,A */
        0xB9u, 0x6Au,             /* 0137h t=81: MOV R1,#6Ah */
        0x81u,                    /* 0139h t=83: MOVX A,@R1; reread source */
        0xB8u, 0x27u,             /* 013Ah t=85: MOV R0,#27h */
        0xA0u,                    /* 013Ch t=87: MOV @R0,A; stored by 88 */
        0x24u, 0x40u              /* 013Dh t=88: JMP 0140h */
    };
    static const uint8_t av_guest[] = {
        0x23u, 0xB7u,             /* 0140h: VDC-only select */
        0x39u,
        0xB9u, 0xA7u,             /* 0143h: clear tone high byte */
        0x23u, 0x00u,
        0x91u,
        0xB9u, 0xA8u,             /* 0148h: clear tone middle byte */
        0x23u, 0x00u,
        0x91u,
        0xB9u, 0xA9u,             /* 014Dh: tone low byte follows port 0 */
        0xB8u, 0x24u,
        0xF0u,
        0x91u,
        0xB9u, 0xAAu,             /* 0153h: enable high-rate tone at volume 15 */
        0x23u, 0xAFu,
        0x91u,
        0xB9u, 0xA3u,             /* 0158h: grid color follows port 1, xor 4 */
        0xB8u, 0x25u,
        0xF0u,
        0xD3u, 0x04u,
        0x91u,
        0xB9u, 0x00u,             /* 0160h: sprite at y=40, x=8 */
        0x23u, 0x28u,
        0x91u,
        0xB9u, 0x01u,
        0x23u, 0x08u,
        0x91u,
        0xB9u, 0x02u,             /* 016Ah: sprite color follows scanned key */
        0xB8u, 0x23u,
        0xF0u,
        0x91u,
        0xB9u, 0x80u,             /* 0170h: overwrite the RAM/VDC copy seed */
        0x23u, 0x80u,
        0x91u,
        0xB9u, 0xE0u,             /* 0175h: enable first vertical grid segment */
        0x23u, 0x01u,
        0x91u,
        0xB9u, 0xA2u,             /* 017Ah: observe sprite/grid collision */
        0x23u, 0x11u,
        0x91u,
        0xB9u, 0xA0u,             /* 017Fh: display, grid and sound service */
        0x23u, 0x2Cu,
        0x91u,
        0x05u,                    /* 0184h: enable external service interrupts */
        0xB9u, 0xA1u,             /* 0185h: loop: poll status/service */
        0x81u,
        0xB8u, 0x31u,
        0xA0u,
        0xB9u, 0xA2u,             /* 018Bh: poll and clear collision status */
        0x81u,
        0xB8u, 0x32u,
        0xA0u,
        0xB8u, 0x32u,
        0xF0u,
        0xC6u, 0x9Bu,             /* 0194h: skip if no collision was read */
        0xB8u, 0x34u,
        0x23u, 0x5Au,
        0xA0u,
        0xB8u, 0x31u,             /* 019Bh: retain a VBlank observation */
        0xF0u,
        0x53u, 0x08u,
        0xC6u, 0x85u,             /* 01A0h: return to poll when VBlank is low */
        0xB8u, 0x33u,
        0x23u, 0x5Au,
        0xA0u,
        0x24u, 0x85u              /* 01A7h: loop */
    };
    static const uint8_t interrupt_vector[] = {0x04u, 0x40u};
    static const uint8_t service_handler[] = {
        0xD5u,                    /* SEL RB1: preserve interrupted R0/R1 bank */
        0xB8u, 0x3Fu,             /* save A in RAM[3Fh] */
        0xA0u,
        0xB9u, 0xA1u,             /* acknowledge service by reading A1 */
        0x81u,
        0xB8u, 0x30u,
        0x10u,                    /* INC @R0: IRQ count */
        0xB8u, 0x3Fu,
        0xF0u,                    /* restore A */
        0x93u                     /* RETR */
    };

    if (shim == NULL || cartridge == NULL) return 0;
    memset(shim, 0, SHIM_EXTENT);
    memset(cartridge, 0, CARTRIDGE_EXTENT);
    return write_at(shim, SHIM_EXTENT, 0u, reset_jump, sizeof(reset_jump)) &&
           write_at(shim, SHIM_EXTENT, 3u,
                    interrupt_vector, sizeof(interrupt_vector)) &&
           write_at(shim, SHIM_EXTENT, 0x0040u,
                    service_handler, sizeof(service_handler)) &&
           write_at(shim, SHIM_EXTENT, 0x0100u,
                    input_copy_guest, sizeof(input_copy_guest)) &&
           write_at(shim, SHIM_EXTENT, 0x0140u,
                    av_guest, sizeof(av_guest)) &&
           write_at(cartridge, CARTRIDGE_EXTENT, 0u,
                    cartridge_boot, sizeof(cartridge_boot));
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

static int output_path(char *path, size_t capacity,
                       const char *directory, const char *name)
{
    if (path == NULL || capacity == 0u || directory == NULL || name == NULL) return 0;
    int written = snprintf(path, capacity, "%s/%s", directory, name);
    return written >= 0 && (size_t)written < capacity;
}

static int probe_overrun(const char *asset)
{
    uint8_t image[CARTRIDGE_EXTENT] = {0u};
    static const uint8_t adjacent_bytes[] = {0xAAu, 0x55u};
    size_t extent;
    if (strcmp(asset, "shim") == 0) {
        extent = SHIM_EXTENT;
    } else if (strcmp(asset, "cartridge") == 0) {
        extent = CARTRIDGE_EXTENT;
    } else {
        fprintf(stderr, "expected shim or cartridge extent\n");
        return 2;
    }

    if (write_at(image, extent, extent - 1u,
                 adjacent_bytes, sizeof(adjacent_bytes))) {
        fprintf(stderr, "%s boundary write unexpectedly succeeded\n", asset);
        return 1;
    }
    if (write_at(image, extent, 0u, adjacent_bytes, 0u)) {
        fprintf(stderr, "%s empty write unexpectedly succeeded\n", asset);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "--probe-overrun") == 0) {
        return probe_overrun(argv[2]);
    }
    if (argc != 2) {
        fprintf(stderr, "expected output directory\n");
        return 2;
    }

    uint8_t shim[SHIM_EXTENT];
    uint8_t cartridge[CARTRIDGE_EXTENT];
    char shim_path[4096];
    char cartridge_path[4096];
    if (!build_images(shim, cartridge) ||
        !output_path(shim_path, sizeof(shim_path), argv[1], "shim.bin") ||
        !output_path(cartridge_path, sizeof(cartridge_path), argv[1], "cartridge.bin")) {
        fprintf(stderr, "could not compose the diagnostic fixture\n");
        return 1;
    }
    if (!write_image(shim_path, shim, sizeof(shim)) ||
        !write_image(cartridge_path, cartridge, sizeof(cartridge))) {
        fprintf(stderr, "could not write both non-empty diagnostic images\n");
        return 1;
    }
    return 0;
}
