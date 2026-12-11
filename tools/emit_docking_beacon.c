#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SHIM_EXTENT 1024u
#define CARTRIDGE_EXTENT 2048u
#define PROGRAM_BASE 0x0400u
#define PROGRAM_LIMIT 0x0C00u
#define GUEST_PAGE 0x0500u
#define SHAPE_TABLE 0x04E0u
#define OUTPUT_PATH_CAPACITY 4096u

typedef enum label_id {
    LABEL_SHAPE_LOOP,
    LABEL_PAGE_BRIDGE,
    LABEL_WAIT_LOW,
    LABEL_WAIT_HIGH,
    LABEL_HORIZONTAL_DONE,
    LABEL_RIGHT_CHECK_LEFT,
    LABEL_LEFT_DONE,
    LABEL_VERTICAL_DONE,
    LABEL_DOWN_CHECK_UP,
    LABEL_UP_DONE,
    LABEL_WRITE_POSITION,
    LABEL_DOCK,
    LABEL_CUE_WAIT_LOW,
    LABEL_CUE_WAIT_HIGH,
    LABEL_CUE_AGAIN,
    LABEL_POST_CUE_WAIT_LOW,
    LABEL_POST_CUE_WAIT_HIGH,
    LABEL_POST_CUE_AGAIN,
    LABEL_POST_CUE_PRESSED,
    LABEL_RESTART,
    LABEL_COUNT
} label_id;

typedef struct branch_fixup {
    size_t operand_offset;
    uint16_t instruction_address;
    label_id target;
    uint8_t opcode;
    uint8_t page_limited;
} branch_fixup;

typedef struct assembler {
    uint8_t *image;
    size_t capacity;
    uint16_t pc;
    uint16_t labels[LABEL_COUNT];
    uint8_t label_set[LABEL_COUNT];
    branch_fixup fixups[96];
    size_t fixup_count;
    int failed;
} assembler;

static int image_write(uint8_t *image, size_t extent, size_t offset,
                       const uint8_t *bytes, size_t size)
{
    if (image == NULL || bytes == NULL || size == 0u || offset > extent ||
        size > extent - offset) {
        return 0;
    }
    memcpy(&image[offset], bytes, size);
    return 1;
}

static int emit_byte(assembler *as, uint8_t byte)
{
    if (as == NULL || as->failed != 0 || as->pc < PROGRAM_BASE ||
        as->pc >= PROGRAM_LIMIT) {
        if (as != NULL) {
            fprintf(stderr, "guest byte does not fit at %04Xh\n", (unsigned)as->pc);
            as->failed = 1;
        }
        return 0;
    }
    size_t offset = (size_t)(as->pc - PROGRAM_BASE);
    if (offset >= as->capacity) {
        as->failed = 1;
        return 0;
    }
    as->image[offset] = byte;
    ++as->pc;
    return 1;
}

static int origin(assembler *as, uint16_t address)
{
    if (as == NULL || address < PROGRAM_BASE || address >= PROGRAM_LIMIT) {
        if (as != NULL) as->failed = 1;
        return 0;
    }
    as->pc = address;
    return 1;
}

static int set_label(assembler *as, label_id label)
{
    if (as == NULL || label >= LABEL_COUNT || as->label_set[label] != 0u) {
        if (as != NULL) {
            fprintf(stderr, "guest label %u cannot be placed\n", (unsigned)label);
            as->failed = 1;
        }
        return 0;
    }
    as->labels[label] = as->pc;
    as->label_set[label] = 1u;
    return 1;
}

static int add_fixup(assembler *as, uint8_t opcode, label_id target,
                     int page_limited)
{
    if (as == NULL || target >= LABEL_COUNT ||
        as->fixup_count >= sizeof(as->fixups) / sizeof(as->fixups[0])) {
        if (as != NULL) as->failed = 1;
        return 0;
    }
    uint16_t instruction_address = as->pc;
    if (!emit_byte(as, opcode)) return 0;
    size_t operand_offset = (size_t)(as->pc - PROGRAM_BASE);
    if (!emit_byte(as, 0u)) return 0;
    branch_fixup *fixup = &as->fixups[as->fixup_count++];
    fixup->operand_offset = operand_offset;
    fixup->instruction_address = instruction_address;
    fixup->target = target;
    fixup->opcode = opcode;
    fixup->page_limited = (uint8_t)(page_limited != 0);
    return 1;
}

static int branch(assembler *as, uint8_t opcode, label_id target)
{
    return add_fixup(as, opcode, target, 1);
}

static int jump(assembler *as, label_id target)
{
    return add_fixup(as, 0x04u, target, 0);
}

static int finish_assembly(assembler *as)
{
    if (as == NULL || as->failed != 0) return 0;
    for (size_t index = 0u; index < as->fixup_count; ++index) {
        branch_fixup *fixup = &as->fixups[index];
        if (as->label_set[fixup->target] == 0u) {
            fprintf(stderr, "branch target label %u was not placed\n",
                    (unsigned)fixup->target);
            return 0;
        }
        uint16_t target = as->labels[fixup->target];
        if (fixup->page_limited != 0u) {
            /* MCS-48 conditional jumps take their page from the operand PC. */
            uint16_t operand_address = (uint16_t)(fixup->instruction_address + 1u);
            if ((operand_address & 0x0F00u) != (target & 0x0F00u)) {
                fprintf(stderr, "conditional branch %04Xh to %04Xh crosses a page\n",
                        (unsigned)fixup->instruction_address, (unsigned)target);
                return 0;
            }
            as->image[fixup->operand_offset] = (uint8_t)target;
        } else {
            uint8_t page_bits = (uint8_t)((target >> 8u) & 0x07u);
            as->image[fixup->operand_offset - 1u] =
                (uint8_t)(0x04u | (uint8_t)(page_bits << 5u));
            as->image[fixup->operand_offset] = (uint8_t)target;
        }
    }
    return 1;
}

static int emit_imm(assembler *as, uint8_t opcode, uint8_t value)
{
    return emit_byte(as, opcode) && emit_byte(as, value);
}

static int mov_a_imm(assembler *as, uint8_t value)
{
    return emit_imm(as, 0x23u, value);
}

static int mov_r_imm(assembler *as, unsigned reg, uint8_t value)
{
    if (reg > 7u) return 0;
    return emit_imm(as, (uint8_t)(0xB8u + reg), value);
}

static int movx_read_r1(assembler *as)
{
    return emit_byte(as, 0x81u);
}

static int movx_write_r1(assembler *as)
{
    return emit_byte(as, 0x91u);
}

static int internal_store(assembler *as, uint8_t address, uint8_t value)
{
    return mov_r_imm(as, 0u, address) && mov_a_imm(as, value) &&
           emit_byte(as, 0xA0u);
}

static int vdc_write(assembler *as, uint8_t address, uint8_t value)
{
    return mov_r_imm(as, 1u, address) && mov_a_imm(as, value) &&
           movx_write_r1(as);
}

static int read_vdc_status_and_mask(assembler *as)
{
    return mov_r_imm(as, 1u, 0xA1u) && movx_read_r1(as) &&
           emit_imm(as, 0x53u, 0x08u);
}

static int setup_guest(assembler *as)
{
    static const uint8_t ship_shape[8] = {
        0x18u, 0x3Cu, 0x7Eu, 0xFFu, 0xDBu, 0x18u, 0x24u, 0x42u
    };
    static const uint8_t beacon_shape[8] = {
        0x81u, 0x42u, 0x24u, 0x18u, 0x18u, 0x24u, 0x42u, 0x81u
    };
    uint8_t shape_table[16];
    memcpy(shape_table, ship_shape, sizeof(ship_shape));
    memcpy(shape_table + sizeof(ship_shape), beacon_shape, sizeof(beacon_shape));

    /* Original reset shim jumps directly into the original cartridge. */
    if (!origin(as, 0x0400u) ||
        !mov_a_imm(as, 0xB3u) || !emit_byte(as, 0x39u) || /* VDC and BUS */
        !mov_a_imm(as, 0xF8u) || !emit_byte(as, 0x3Au) || /* electrical port 0 */
        !internal_store(as, 0x21u, 24u) ||
        !internal_store(as, 0x22u, 48u) ||
        !internal_store(as, 0x23u, 0u) ||
        !internal_store(as, 0x24u, 0u) ||
        !internal_store(as, 0x25u, 0u) ||
        !mov_r_imm(as, 1u, 0x80u) || !mov_r_imm(as, 7u, 0u) ||
        !set_label(as, LABEL_SHAPE_LOOP) ||
        !emit_byte(as, 0xFFu) || /* MOV A,R7 */
        !emit_imm(as, 0x43u, 0xE0u) || /* add the 4E0h sprite table offset */
        !emit_byte(as, 0xA3u) || /* MOVP A,@A in program page 4 */
        !movx_write_r1(as) || !emit_byte(as, 0x19u) || !emit_byte(as, 0x1Fu) ||
        !emit_byte(as, 0xFFu) || !emit_imm(as, 0xD3u, 16u) ||
        !branch(as, 0x96u, LABEL_SHAPE_LOOP)) {
        return 0;
    }

    /* Ship at (24,48), beacon at (56,112); sprite colors are bright RGB. */
    if (!vdc_write(as, 0x00u, 48u) || !vdc_write(as, 0x01u, 24u) ||
        !vdc_write(as, 0x02u, 0x18u) ||
        !vdc_write(as, 0x04u, 112u) || !vdc_write(as, 0x05u, 56u) ||
        !vdc_write(as, 0x06u, 0x28u) ||
        !vdc_write(as, 0xA2u, 0x01u) || /* sprite 0 detects destination 1 */
        !vdc_write(as, 0xA3u, 0x00u) || /* black background */
        /* Load the circular word while muted, so every round has a stable phase. */
        !vdc_write(as, 0xA7u, 0xAAu) || !vdc_write(as, 0xA8u, 0xAAu) ||
        !vdc_write(as, 0xA9u, 0xAAu) || !vdc_write(as, 0xAAu, 0x00u) ||
        !vdc_write(as, 0xA0u, 0x20u) || /* foreground sprite output */
        as->pc >= SHAPE_TABLE || !jump(as, LABEL_PAGE_BRIDGE)) {
        return 0;
    }
    if (!image_write(as->image, as->capacity,
                     (size_t)(SHAPE_TABLE - PROGRAM_BASE),
                     shape_table, sizeof(shape_table))) {
        return 0;
    }
    if (!origin(as, 0x04FEu) || !mov_a_imm(as, 0u) ||
        !origin(as, GUEST_PAGE) || !set_label(as, LABEL_PAGE_BRIDGE)) {
        return 0;
    }
    return 1;
}

static int build_guest(assembler *as)
{
    if (!setup_guest(as)) return 0;

    if (!set_label(as, LABEL_WAIT_LOW) || !read_vdc_status_and_mask(as) ||
        !branch(as, 0x96u, LABEL_WAIT_LOW) ||
        !set_label(as, LABEL_WAIT_HIGH) || !read_vdc_status_and_mask(as) ||
        !branch(as, 0xC6u, LABEL_WAIT_HIGH) ||
        !emit_byte(as, 0x08u) || /* exactly one active-low BUS snapshot */
        !mov_r_imm(as, 0u, 0x20u) || !emit_byte(as, 0xA0u) ||
        !mov_r_imm(as, 1u, 0xA2u) || !movx_read_r1(as) ||
        !emit_imm(as, 0x53u, 0x02u) || !branch(as, 0x96u, LABEL_DOCK)) {
        fprintf(stderr, "could not assemble flight entry at %04Xh\n", (unsigned)as->pc);
        return 0;
    }

    /* Cancel simultaneous opposite directions and clamp both axes. */
    if (!mov_r_imm(as, 0u, 0x20u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0x53u, 0x0Au) ||
        !branch(as, 0xC6u, LABEL_HORIZONTAL_DONE) ||
        !mov_r_imm(as, 0u, 0x20u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0x53u, 0x02u) ||
        !branch(as, 0x96u, LABEL_RIGHT_CHECK_LEFT) ||
        !mov_r_imm(as, 0u, 0x21u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0xD3u, 56u) ||
        !branch(as, 0xC6u, LABEL_RIGHT_CHECK_LEFT) ||
        !mov_r_imm(as, 0u, 0x21u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0x03u, 2u) || !emit_byte(as, 0xA0u) ||
        !set_label(as, LABEL_RIGHT_CHECK_LEFT) ||
        !mov_r_imm(as, 0u, 0x20u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0x53u, 0x08u) ||
        !branch(as, 0x96u, LABEL_HORIZONTAL_DONE) ||
        !mov_r_imm(as, 0u, 0x21u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0xD3u, 24u) ||
        !branch(as, 0xC6u, LABEL_HORIZONTAL_DONE) ||
        !mov_r_imm(as, 0u, 0x21u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0x03u, 0xFEu) || !emit_byte(as, 0xA0u) ||
        !set_label(as, LABEL_HORIZONTAL_DONE)) {
        fprintf(stderr, "could not assemble horizontal steering at %04Xh\n", (unsigned)as->pc);
        return 0;
    }

    if (!mov_r_imm(as, 0u, 0x20u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0x53u, 0x05u) ||
        !branch(as, 0xC6u, LABEL_VERTICAL_DONE) ||
        !mov_r_imm(as, 0u, 0x20u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0x53u, 0x04u) ||
        !branch(as, 0x96u, LABEL_DOWN_CHECK_UP) ||
        !mov_r_imm(as, 0u, 0x22u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0xD3u, 112u) ||
        !branch(as, 0xC6u, LABEL_DOWN_CHECK_UP) ||
        !mov_r_imm(as, 0u, 0x22u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0x03u, 4u) || !emit_byte(as, 0xA0u) ||
        !set_label(as, LABEL_DOWN_CHECK_UP) ||
        !mov_r_imm(as, 0u, 0x20u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0x53u, 0x01u) ||
        !branch(as, 0x96u, LABEL_VERTICAL_DONE) ||
        !mov_r_imm(as, 0u, 0x22u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0xD3u, 48u) ||
        !branch(as, 0xC6u, LABEL_VERTICAL_DONE) ||
        !mov_r_imm(as, 0u, 0x22u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0x03u, 0xFCu) || !emit_byte(as, 0xA0u) ||
        !set_label(as, LABEL_VERTICAL_DONE) ||
        !set_label(as, LABEL_WRITE_POSITION) ||
        !mov_r_imm(as, 0u, 0x22u) || !emit_byte(as, 0xF0u) ||
        !mov_r_imm(as, 1u, 0x00u) || !movx_write_r1(as) ||
        !mov_r_imm(as, 0u, 0x21u) || !emit_byte(as, 0xF0u) ||
        !mov_r_imm(as, 1u, 0x01u) || !movx_write_r1(as) ||
        !jump(as, LABEL_WAIT_LOW)) {
        fprintf(stderr, "could not assemble vertical steering at %04Xh\n", (unsigned)as->pc);
        return 0;
    }

    if (!set_label(as, LABEL_DOCK) ||
        !vdc_write(as, 0x02u, 0x38u) || !vdc_write(as, 0xA3u, 0x18u) ||
        !vdc_write(as, 0xAAu, 0xAFu) ||
        !internal_store(as, 0x24u, 0u) || !internal_store(as, 0x25u, 0u) ||
        !set_label(as, LABEL_CUE_WAIT_LOW) || !read_vdc_status_and_mask(as) ||
        !branch(as, 0x96u, LABEL_CUE_WAIT_LOW) ||
        !set_label(as, LABEL_CUE_WAIT_HIGH) || !read_vdc_status_and_mask(as) ||
        !branch(as, 0xC6u, LABEL_CUE_WAIT_HIGH) ||
        !emit_byte(as, 0x08u) || !mov_r_imm(as, 0u, 0x20u) ||
        !emit_byte(as, 0xA0u) || !set_label(as, LABEL_CUE_AGAIN) ||
        !mov_r_imm(as, 0u, 0x24u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0x03u, 1u) || !emit_byte(as, 0xA0u) ||
        !emit_imm(as, 0xD3u, 2u) || !branch(as, 0x96u, LABEL_CUE_WAIT_LOW) ||
        !vdc_write(as, 0xAAu, 0u) ||
        !set_label(as, LABEL_POST_CUE_WAIT_LOW) || !read_vdc_status_and_mask(as) ||
        !branch(as, 0x96u, LABEL_POST_CUE_WAIT_LOW) ||
        !set_label(as, LABEL_POST_CUE_WAIT_HIGH) || !read_vdc_status_and_mask(as) ||
        !branch(as, 0xC6u, LABEL_POST_CUE_WAIT_HIGH) ||
        !emit_byte(as, 0x08u) || !mov_r_imm(as, 0u, 0x20u) ||
        !emit_byte(as, 0xA0u) || !set_label(as, LABEL_POST_CUE_AGAIN) ||
        !mov_r_imm(as, 0u, 0x20u) || !emit_byte(as, 0xF0u) ||
        !emit_imm(as, 0x53u, 0x10u) ||
        !branch(as, 0xC6u, LABEL_POST_CUE_PRESSED) ||
        !internal_store(as, 0x25u, 1u) || !jump(as, LABEL_POST_CUE_WAIT_LOW) ||
        !set_label(as, LABEL_POST_CUE_PRESSED) ||
        !mov_r_imm(as, 0u, 0x25u) || !emit_byte(as, 0xF0u) ||
        !branch(as, 0xC6u, LABEL_POST_CUE_WAIT_LOW) ||
        !set_label(as, LABEL_RESTART) ||
        !vdc_write(as, 0xAAu, 0u) ||
        !mov_r_imm(as, 1u, 0xA2u) || !movx_read_r1(as) ||
        !internal_store(as, 0x21u, 24u) || !internal_store(as, 0x22u, 48u) ||
        !internal_store(as, 0x23u, 0u) || !internal_store(as, 0x24u, 0u) ||
        !internal_store(as, 0x25u, 0u) ||
        !vdc_write(as, 0x00u, 48u) || !vdc_write(as, 0x01u, 24u) ||
        !vdc_write(as, 0x02u, 0x18u) || !vdc_write(as, 0xA3u, 0x00u) ||
        !jump(as, LABEL_WAIT_LOW)) {
        fprintf(stderr, "could not assemble dock/restart path at %04Xh\n", (unsigned)as->pc);
        return 0;
    }
    return finish_assembly(as);
}

static int output_path(char *path, size_t capacity, const char *directory,
                       const char *name)
{
    if (path == NULL || capacity == 0u || directory == NULL || name == NULL) return 0;
    int written = snprintf(path, capacity, "%s/%s", directory, name);
    return written >= 0 && (size_t)written < capacity;
}

static int write_exclusive(const char *path, const uint8_t *bytes, size_t extent,
                           int *created)
{
    if (path == NULL || bytes == NULL || extent == 0u || created == NULL) return 0;
    FILE *output = fopen(path, "wbx");
    if (output == NULL) return 0;
    *created = 1;
    int failed = fwrite(bytes, 1u, extent, output) != extent;
    if (fclose(output) != 0) failed = 1;
    return failed == 0;
}

static int build_images(uint8_t shim[SHIM_EXTENT],
                        uint8_t cartridge[CARTRIDGE_EXTENT])
{
    static const uint8_t reset_jump[2] = {0x84u, 0x00u};
    assembler as;
    memset(shim, 0, SHIM_EXTENT);
    memset(cartridge, 0, CARTRIDGE_EXTENT);
    memset(&as, 0, sizeof(as));
    as.image = cartridge;
    as.capacity = CARTRIDGE_EXTENT;
    if (!image_write(shim, SHIM_EXTENT, 0u, reset_jump, sizeof(reset_jump)) ||
        !build_guest(&as)) {
        fprintf(stderr, "guest assembly stopped at %04Xh (limit %04Xh)\n",
                (unsigned)as.pc, (unsigned)PROGRAM_LIMIT);
        return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 2 || argv[1] == NULL || argv[1][0] == '\0') {
        fprintf(stderr, "expected an existing output directory\n");
        return 2;
    }

    uint8_t shim[SHIM_EXTENT];
    uint8_t cartridge[CARTRIDGE_EXTENT];
    char shim_path[OUTPUT_PATH_CAPACITY];
    char cartridge_path[OUTPUT_PATH_CAPACITY];
    if (!build_images(shim, cartridge) ||
        !output_path(shim_path, sizeof(shim_path), argv[1],
                     "docking-beacon-shim.bin") ||
        !output_path(cartridge_path, sizeof(cartridge_path), argv[1],
                     "docking-beacon.bin")) {
        fprintf(stderr, "could not compose the Docking Beacon images\n");
        return 1;
    }

    int shim_created = 0;
    int cartridge_created = 0;
    if (!write_exclusive(shim_path, shim, sizeof(shim), &shim_created) ||
        !write_exclusive(cartridge_path, cartridge, sizeof(cartridge),
                         &cartridge_created)) {
        if (cartridge_created != 0) (void)remove(cartridge_path);
        if (shim_created != 0) (void)remove(shim_path);
        fprintf(stderr, "could not exclusively write both Docking Beacon images\n");
        return 1;
    }
    return 0;
}
