#include "oddytwo/machine.h"
#include "cpu8048.h"

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t shim_image[ODDYTWO_SHIM_BYTES] = {0x84u, 0x00u};
static char failure_detail[256];

typedef struct cpu_test_context {
    uint8_t program[4096];
    uint8_t bus_input;
    uint8_t bus_output;
    uint8_t port_pins[3];
    uint8_t port_output[3];
    uint8_t test_pins[3];
    uint8_t external_input;
    uint8_t external_output;
    uint8_t external_read_address;
    uint8_t external_write_address;
    unsigned external_read_count;
    unsigned external_write_count;
} cpu_test_context;

static uint8_t cpu_test_read_program(void *opaque, uint16_t address)
{
    cpu_test_context *context = opaque;
    return context->program[address & ODDYTWO_CPU_ADDRESS_MASK];
}

static uint8_t cpu_test_read_bus(void *opaque)
{
    cpu_test_context *context = opaque;
    return context->bus_input;
}

static void cpu_test_write_bus(void *opaque, uint8_t value)
{
    cpu_test_context *context = opaque;
    context->bus_output = value;
}

static uint8_t cpu_test_read_port_pins(void *opaque, uint8_t port)
{
    cpu_test_context *context = opaque;
    return context->port_pins[port];
}

static void cpu_test_write_port(void *opaque, uint8_t port, uint8_t value)
{
    cpu_test_context *context = opaque;
    context->port_output[port] = value;
}

static uint8_t cpu_test_read_pin(void *opaque, oddytwo_cpu_test_pin pin)
{
    cpu_test_context *context = opaque;
    return context->test_pins[(size_t)pin];
}

static uint8_t cpu_test_read_external_data(void *opaque, uint8_t address)
{
    cpu_test_context *context = opaque;
    context->external_read_address = address;
    ++context->external_read_count;
    return context->external_input;
}

static void cpu_test_write_external_data(void *opaque, uint8_t address,
                                         uint8_t value)
{
    cpu_test_context *context = opaque;
    context->external_write_address = address;
    context->external_output = value;
    ++context->external_write_count;
}

static const oddytwo_cpu_bus cpu_test_bus = {
    .read_program = cpu_test_read_program,
    .read_bus = cpu_test_read_bus,
    .write_bus = cpu_test_write_bus,
    .read_port_pins = cpu_test_read_port_pins,
    .write_port = cpu_test_write_port,
    .read_test_pin = cpu_test_read_pin,
    .read_external_data = cpu_test_read_external_data,
    .write_external_data = cpu_test_write_external_data
};

static int expect_true(const char *case_name, int condition, const char *message)
{
    (void)case_name;
    if (condition) return 1;
    (void)snprintf(failure_detail, sizeof(failure_detail), "%s", message);
    return 0;
}

#define EXPECT(case_name, condition, message) \
    do { if (!expect_true((case_name), (condition), (message))) return 1; } while (0)

static void make_config(oddytwo_machine_config *config,
                        const uint8_t *cartridge,
                        const char *cartridge_label)
{
    memset(config, 0, sizeof(*config));
    config->profile_id = ODDYTWO_PROFILE_SYNTHETIC_NTSC_8244;
    config->board_id = ODDYTWO_BOARD_UNBANKED_2K;
    config->shim_route_id = ODDYTWO_ROUTE_ORIGINAL_RESET_SHIM;
    config->cartridge_route_id = ODDYTWO_ROUTE_ORIGINAL_CARTRIDGE;
    config->shim.data = shim_image;
    config->shim.size = sizeof(shim_image);
    config->cartridge.data = cartridge;
    config->cartridge.size = ODDYTWO_CARTRIDGE_BYTES;
    config->shim_label = (const uint8_t *)"original reset shim";
    config->shim_label_size = sizeof("original reset shim") - 1u;
    config->cartridge_label = (const uint8_t *)cartridge_label;
    config->cartridge_label_size = strlen(cartridge_label);
}

static int create_machine(const char *case_name,
                          const oddytwo_machine_config *config,
                          oddytwo_machine **machine)
{
    oddytwo_status status = oddytwo_machine_create(config, machine);
    return expect_true(case_name, status == ODDYTWO_STATUS_OK && *machine != NULL,
                       "valid original route must create a machine");
}

static int read_ram(const char *case_name, const oddytwo_machine *machine,
                    uint8_t ram[ODDYTWO_RAM_BYTES])
{
    size_t capacity = ODDYTWO_RAM_BYTES;
    return expect_true(case_name,
                       oddytwo_machine_read_ram(machine, ram, &capacity) == ODDYTWO_STATUS_OK &&
                           capacity == ODDYTWO_RAM_BYTES,
                       "literal internal RAM observation must succeed");
}

static void prepare_cpu(cpu_test_context *context, oddytwo_cpu *cpu)
{
    memset(context, 0, sizeof(*context));
    memset(context->program, 0x00, sizeof(context->program));
    context->bus_input = 0xFFu;
    context->port_pins[1] = 0xFFu;
    context->port_pins[2] = 0xFFu;
    context->test_pins[ODDYTWO_CPU_TEST_T0] = 1u;
    context->test_pins[ODDYTWO_CPU_TEST_T1] = 1u;
    context->test_pins[ODDYTWO_CPU_TEST_INT] = 1u;
    oddytwo_cpu_init(cpu, &cpu_test_bus, context);
}

static uint16_t literal_next_program_address(uint16_t address, uint16_t amount)
{
    return (uint16_t)((address & 0x0800u) | ((address + amount) & 0x07FFu));
}

static int dispatch_literal(const char *case_name, cpu_test_context *context,
                            oddytwo_cpu *cpu, uint16_t address,
                            uint8_t opcode, uint8_t operand,
                            uint8_t expected_cycles)
{
    (void)case_name;
    cpu->pc = address;
    context->program[address & ODDYTWO_CPU_ADDRESS_MASK] = opcode;
    context->program[(address + 1u) & ODDYTWO_CPU_ADDRESS_MASK] = operand;
    int retired = 0;
    if (!oddytwo_cpu_dispatch(cpu, &retired) || retired == 0 ||
        cpu->instruction_debt != expected_cycles) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "%02Xh at %03Xh should retire with %u tick(s); got retired=%d debt=%u trap=%02Xh",
                       (unsigned)opcode, (unsigned)address, (unsigned)expected_cycles,
                       retired, (unsigned)cpu->instruction_debt, (unsigned)cpu->trap_opcode);
        return 0;
    }
    return 1;
}

static int cpu_arithmetic_family_vectors(const char *case_name)
{
    cpu_test_context context;
    oddytwo_cpu cpu;

    for (uint8_t index = 0u; index < 8u; ++index) {
        prepare_cpu(&context, &cpu);
        cpu.ram[index] = (uint8_t)(0x80u + index);
        if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                              (uint8_t)(0xF8u + index), 0u, 1u) ||
            cpu.accumulator != (uint8_t)(0x80u + index)) return 0;

        prepare_cpu(&context, &cpu);
        cpu.accumulator = (uint8_t)(0x30u + index);
        if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                              (uint8_t)(0xA8u + index), 0u, 1u) ||
            cpu.ram[index] != (uint8_t)(0x30u + index)) return 0;

        prepare_cpu(&context, &cpu);
        if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                              (uint8_t)(0xB8u + index), (uint8_t)(0xC0u + index), 2u) ||
            cpu.ram[index] != (uint8_t)(0xC0u + index)) return 0;

        prepare_cpu(&context, &cpu);
        cpu.accumulator = (uint8_t)(0xE0u + index);
        cpu.ram[index] = (uint8_t)(0x20u + index);
        if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                              (uint8_t)(0x28u + index), 0u, 1u) ||
            cpu.accumulator != (uint8_t)(0x20u + index) ||
            cpu.ram[index] != (uint8_t)(0xE0u + index)) return 0;
    }

    for (uint8_t index = 0u; index < 2u; ++index) {
        static const uint8_t addresses[] = {0x00u, 0x3Fu, 0x7Fu};
        for (size_t address_index = 0u;
             address_index < sizeof(addresses) / sizeof(addresses[0]); ++address_index) {
            uint8_t address = addresses[address_index];
            uint8_t mapped = (uint8_t)(address & 0x3Fu);
            prepare_cpu(&context, &cpu);
            cpu.psw |= 0x10u;
            cpu.ram[24u + index] = address;
            cpu.ram[mapped] = (uint8_t)(0x41u + index);
            if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                                  (uint8_t)(0xF0u + index), 0u, 1u) ||
                cpu.accumulator != (uint8_t)(0x41u + index)) return 0;

            prepare_cpu(&context, &cpu);
            cpu.psw |= 0x10u;
            cpu.ram[24u + index] = address;
            cpu.accumulator = (uint8_t)(0x90u + index);
            if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                                  (uint8_t)(0xA0u + index), 0u, 1u) ||
                cpu.ram[mapped] != (uint8_t)(0x90u + index)) return 0;

            prepare_cpu(&context, &cpu);
            cpu.psw |= 0x10u;
            cpu.ram[24u + index] = address;
            if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                                  (uint8_t)(0xB0u + index), (uint8_t)(0x50u + index), 2u) ||
                cpu.ram[mapped] != (uint8_t)(0x50u + index)) return 0;

            prepare_cpu(&context, &cpu);
            cpu.psw |= 0x10u;
            cpu.ram[24u + index] = address;
            cpu.accumulator = 0xABu;
            cpu.ram[mapped] = 0xCDu;
            if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                                  (uint8_t)(0x20u + index), 0u, 1u) ||
                cpu.accumulator != 0xCDu || cpu.ram[mapped] != 0xABu) return 0;

            prepare_cpu(&context, &cpu);
            cpu.psw |= 0x10u;
            cpu.ram[24u + index] = address;
            cpu.accumulator = 0xABu;
            cpu.ram[mapped] = 0xCDu;
            if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                                  (uint8_t)(0x30u + index), 0u, 1u) ||
                cpu.accumulator != 0xADu || cpu.ram[mapped] != 0xCBu) return 0;

            prepare_cpu(&context, &cpu);
            cpu.psw |= 0x10u;
            cpu.ram[24u + index] = address;
            cpu.ram[mapped] = 0xFFu;
            if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                                  (uint8_t)(0x10u + index), 0u, 1u) ||
                cpu.ram[mapped] != 0u) return 0;
        }
    }

    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0xFFu;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0x03u, 0x01u, 2u) ||
        cpu.accumulator != 0x00u || (cpu.psw & 0xC0u) != 0xC0u) return 0;

    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0x0Fu;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0x03u, 0x01u, 2u) ||
        cpu.accumulator != 0x10u || (cpu.psw & 0xC0u) != 0x40u) return 0;

    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0x7Fu;
    cpu.psw |= 0x80u;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0x13u, 0x00u, 2u) ||
        cpu.accumulator != 0x80u || (cpu.psw & 0xC0u) != 0x40u) return 0;

    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0x80u;
    cpu.psw |= 0x80u;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0xF7u, 0u, 1u) ||
        cpu.accumulator != 0x01u || (cpu.psw & 0x80u) == 0u) return 0;

    return 1;
}

static int cpu_arithmetic_flag_vectors(const char *case_name)
{
    cpu_test_context context;
    oddytwo_cpu cpu;

    for (uint8_t index = 0u; index < 8u; ++index) {
        prepare_cpu(&context, &cpu);
        cpu.accumulator = 0x0Fu;
        cpu.ram[index] = 0x01u;
        if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                              (uint8_t)(0x68u + index), 0u, 1u) ||
            cpu.accumulator != 0x10u || (cpu.psw & 0xC0u) != 0x40u) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "ADD A,R%u must produce 10h with AC=1,CY=0", (unsigned)index);
            return 0;
        }

        prepare_cpu(&context, &cpu);
        cpu.accumulator = 0x7Fu;
        cpu.psw |= 0x80u;
        cpu.ram[index] = 0x00u;
        if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                              (uint8_t)(0x78u + index), 0u, 1u) ||
            cpu.accumulator != 0x80u || (cpu.psw & 0xC0u) != 0x40u) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "ADDC A,R%u with carry must produce 80h with AC=1,CY=0", (unsigned)index);
            return 0;
        }

        static const struct logic_vector {
            uint8_t opcode_base;
            uint8_t left;
            uint8_t right;
            uint8_t expected;
            const char *name;
        } logic[] = {
            {0x48u, 0x5Au, 0xA3u, 0xFBu, "ORL"},
            {0x58u, 0x5Au, 0xA3u, 0x02u, "ANL"},
            {0xD8u, 0x5Au, 0xA3u, 0xF9u, "XRL"}
        };
        for (size_t logic_index = 0u;
             logic_index < sizeof(logic) / sizeof(logic[0]); ++logic_index) {
            prepare_cpu(&context, &cpu);
            cpu.accumulator = logic[logic_index].left;
            cpu.ram[index] = logic[logic_index].right;
            if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                                  (uint8_t)(logic[logic_index].opcode_base + index), 0u, 1u) ||
                cpu.accumulator != logic[logic_index].expected) {
                (void)snprintf(failure_detail, sizeof(failure_detail),
                               "%s A,R%u literal logic result mismatch",
                               logic[logic_index].name, (unsigned)index);
                return 0;
            }
        }

        prepare_cpu(&context, &cpu);
        cpu.ram[index] = 0xFFu;
        if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                              (uint8_t)(0x18u + index), 0u, 1u) || cpu.ram[index] != 0u) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "INC R%u must wrap FFh to 00h", (unsigned)index);
            return 0;
        }

        prepare_cpu(&context, &cpu);
        cpu.ram[index] = 0u;
        if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                              (uint8_t)(0xC8u + index), 0u, 1u) || cpu.ram[index] != 0xFFu) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "DEC R%u must wrap 00h to FFh", (unsigned)index);
            return 0;
        }
    }

    for (uint8_t index = 0u; index < 2u; ++index) {
        static const struct indirect_vector {
            uint8_t opcode_base;
            uint8_t left;
            uint8_t right;
            uint8_t expected;
            const char *name;
        } vectors[] = {
            {0x60u, 0x0Fu, 0x01u, 0x10u, "ADD"},
            {0x70u, 0x7Fu, 0x00u, 0x80u, "ADDC"},
            {0x40u, 0x5Au, 0xA3u, 0xFBu, "ORL"},
            {0x50u, 0x5Au, 0xA3u, 0x02u, "ANL"},
            {0xD0u, 0x5Au, 0xA3u, 0xF9u, "XRL"}
        };
        for (size_t vector_index = 0u;
             vector_index < sizeof(vectors) / sizeof(vectors[0]); ++vector_index) {
            prepare_cpu(&context, &cpu);
            cpu.psw |= 0x10u;
            cpu.ram[24u + index] = 0x20u;
            cpu.ram[0x20u] = vectors[vector_index].right;
            cpu.accumulator = vectors[vector_index].left;
            if (vectors[vector_index].opcode_base == 0x70u) cpu.psw |= 0x80u;
            if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                                  (uint8_t)(vectors[vector_index].opcode_base + index), 0u, 1u) ||
                cpu.accumulator != vectors[vector_index].expected) {
                (void)snprintf(failure_detail, sizeof(failure_detail),
                               "%s A,@R%u literal result mismatch",
                               vectors[vector_index].name, (unsigned)index);
                return 0;
            }
        }
    }

    static const struct immediate_vector {
        uint8_t opcode;
        uint8_t left;
        uint8_t right;
        uint8_t expected;
    } immediate_logic[] = {
        {0x43u, 0x5Au, 0xA3u, 0xFBu},
        {0x53u, 0x5Au, 0xA3u, 0x02u},
        {0xD3u, 0x5Au, 0xA3u, 0xF9u}
    };
    for (size_t index = 0u; index < sizeof(immediate_logic) / sizeof(immediate_logic[0]); ++index) {
        prepare_cpu(&context, &cpu);
        cpu.accumulator = immediate_logic[index].left;
        if (!dispatch_literal(case_name, &context, &cpu, 0x0400u,
                              immediate_logic[index].opcode,
                              immediate_logic[index].right, 2u) ||
            cpu.accumulator != immediate_logic[index].expected) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "immediate logic opcode %02Xh literal result mismatch",
                           (unsigned)immediate_logic[index].opcode);
            return 0;
        }
    }

    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0xFFu;
    cpu.psw = 0xC8u;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0x17u, 0u, 1u) ||
        cpu.accumulator != 0x00u || cpu.psw != 0xC8u) return 0;
    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0x00u;
    cpu.psw = 0xC8u;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0x07u, 0u, 1u) ||
        cpu.accumulator != 0xFFu || cpu.psw != 0xC8u) return 0;

    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0x01u;
    cpu.psw |= 0x80u;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0x67u, 0u, 1u) ||
        cpu.accumulator != 0x80u || (cpu.psw & 0x80u) == 0u) return 0;
    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0x01u;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0x77u, 0u, 1u) ||
        cpu.accumulator != 0x80u) return 0;
    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0x80u;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0xE7u, 0u, 1u) ||
        cpu.accumulator != 0x01u) return 0;
    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0xABu;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0x47u, 0u, 1u) ||
        cpu.accumulator != 0xBAu) return 0;

    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0x55u;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0x37u, 0u, 1u) ||
        cpu.accumulator != 0xAAu) return 0;
    prepare_cpu(&context, &cpu);
    cpu.psw |= 0x40u;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0x97u, 0u, 1u) ||
        (cpu.psw & 0xC0u) != 0x40u) return 0;
    prepare_cpu(&context, &cpu);
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0xA7u, 0u, 1u) ||
        (cpu.psw & 0x80u) == 0u) return 0;

    prepare_cpu(&context, &cpu);
    cpu.psw |= 0x30u;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0x85u, 0u, 1u) ||
        (cpu.psw & 0x30u) != 0x10u) return 0;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0401u, 0x95u, 0u, 1u) ||
        (cpu.psw & 0x20u) == 0u) return 0;
    prepare_cpu(&context, &cpu);
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0xB5u, 0u, 1u) || cpu.flag1 != 1u) return 0;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0401u, 0xA5u, 0u, 1u) || cpu.flag1 != 0u) return 0;

    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0xF7u;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0400u, 0xD7u, 0u, 1u) ||
        cpu.psw != 0xFFu) return 0;
    cpu.accumulator = 0u;
    if (!dispatch_literal(case_name, &context, &cpu, 0x0401u, 0xC7u, 0u, 1u) ||
        cpu.accumulator != 0xFFu) return 0;
    return 1;
}

static int case_cpu_da_a_vectors(void)
{
    static const struct da_a_vector {
        uint8_t input;
        int carry_in;
        int auxiliary_in;
        uint8_t expected;
        int carry_out;
    } vectors[] = {
        {0x9Bu, 0, 0, 0x01u, 1},
        {0x0Fu, 0, 0, 0x15u, 0},
        {0x0Fu, 0, 1, 0x15u, 0},
        {0x99u, 1, 0, 0xF9u, 1},
        {0xFAu, 0, 0, 0x60u, 1},
        {0x00u, 0, 0, 0x00u, 0}
    };

    for (size_t index = 0u; index < sizeof(vectors) / sizeof(vectors[0]); ++index) {
        cpu_test_context context;
        oddytwo_cpu cpu;
        prepare_cpu(&context, &cpu);
        cpu.accumulator = vectors[index].input;
        if (vectors[index].carry_in) cpu.psw |= 0x80u;
        if (vectors[index].auxiliary_in) cpu.psw |= 0x40u;
        if (!dispatch_literal("cpu_da_a_vectors", &context, &cpu, 0x0400u,
                              0x57u, 0u, 1u)) return 1;
        if (cpu.accumulator != vectors[index].expected ||
            ((cpu.psw & 0x80u) != 0u) != (vectors[index].carry_out != 0) ||
            ((cpu.psw & 0x40u) != 0u) != (vectors[index].auxiliary_in != 0)) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "DA A %02Xh AC=%d C=%d must yield A=%02Xh C=%d with AC preserved",
                           (unsigned)vectors[index].input, vectors[index].auxiliary_in,
                           vectors[index].carry_in, (unsigned)vectors[index].expected,
                           vectors[index].carry_out);
            return 1;
        }
    }
    return 0;
}

static int case_cpu_arithmetic_ram(void)
{
    const char *case_name = "cpu_arithmetic_ram";
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memset(cartridge, 0x06, sizeof(cartridge));
    const uint8_t program[] = {
        0xB8u, 0x20u,       /* MOV R0,#20h */
        0x23u, 0xFFu,       /* MOV A,#FFh */
        0x03u, 0x01u,       /* ADD A,#01h: A=00h, CY=1, AC=1 */
        0xA0u,              /* MOV @R0,A */
        0x18u,              /* INC R0 */
        0xC7u,              /* MOV A,PSW */
        0xA0u,              /* save PSW flags at RAM[21h] */
        0x18u,              /* INC R0 */
        0xF6u, 0x11u,       /* JC 411h */
        0x23u, 0xEEu,       /* failure path */
        0xA0u,
        0x06u,
        0x23u, 0xA5u,       /* success marker */
        0xA0u
    };
    memcpy(cartridge, program, sizeof(program));

    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    make_config(&config, cartridge, "literal arithmetic guest");
    EXPECT(case_name, create_machine(case_name, &config, &machine), "machine creation failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 18u, 256u, &run) == ODDYTWO_STATUS_OK,
           "bounded arithmetic guest run failed");
    EXPECT(case_name, read_ram(case_name, machine, ram), "RAM observation failed");
    if (ram[0x20u] != 0x00u || ram[0x21u] != 0xC8u || ram[0x22u] != 0xA5u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "expected RAM[20h..22h]=00h,C8h,A5h; got %02Xh,%02Xh,%02Xh",
                       (unsigned)ram[0x20u], (unsigned)ram[0x21u], (unsigned)ram[0x22u]);
        oddytwo_machine_destroy(machine);
        return 1;
    }
    EXPECT(case_name,
           run.guest_ticks == 18u && run.work_units == 18u &&
               run.stop_reason == ODDYTWO_STOP_TARGET_REACHED && run.instructions == 12u,
           "shim plus arithmetic guest must retire twelve instructions in exactly eighteen ticks");
    oddytwo_machine_destroy(machine);
    if (!cpu_arithmetic_family_vectors(case_name) ||
        !cpu_arithmetic_flag_vectors(case_name)) {
        if (strcmp(failure_detail, "assertion failed") == 0) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "arithmetic, flag, rotate, register-endpoint, or indirect-address vector mismatch");
        }
        return 1;
    }
    return 0;
}

static int case_cpu_register_banks(void)
{
    const char *case_name = "cpu_register_banks";
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memset(cartridge, 0x06, sizeof(cartridge));
    const uint8_t program[] = {
        0xB8u, 0x11u,       /* RB0 R0=11h */
        0xD5u,              /* SEL RB1 */
        0xB8u, 0x22u,       /* RB1 R0=22h */
        0xC5u,              /* SEL RB0 */
        0xF8u,              /* MOV A,R0 */
        0xB9u, 0x20u,       /* MOV R1,#20h */
        0xA1u,              /* MOV @R1,A */
        0xD5u,              /* SEL RB1 */
        0xF8u,              /* MOV A,R0 */
        0xB9u, 0x21u,       /* MOV R1,#21h */
        0xA1u,              /* MOV @R1,A */
        0x00u               /* NOP keeps the exact route at eighteen ticks */
    };
    memcpy(cartridge, program, sizeof(program));

    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    make_config(&config, cartridge, "literal register-bank guest");
    EXPECT(case_name, create_machine(case_name, &config, &machine), "machine creation failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 18u, 256u, &run) == ODDYTWO_STATUS_OK,
           "bounded register-bank guest run failed");
    EXPECT(case_name, read_ram(case_name, machine, ram), "RAM observation failed");
    EXPECT(case_name, ram[0x20u] == 0x11u && ram[0x21u] == 0x22u,
           "RB0 R0=11h and RB1 R0=22h must remain distinct through indirect RAM stores");
    EXPECT(case_name,
           run.guest_ticks == 18u && run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
           "register-bank guest must finish at exactly eighteen ticks");
    oddytwo_machine_destroy(machine);
    return 0;
}

static int dispatch_at(cpu_test_context *context, oddytwo_cpu *cpu,
                       uint16_t address, uint8_t opcode, uint8_t operand,
                       uint8_t expected_cycles)
{
    cpu->pc = (uint16_t)(address & ODDYTWO_CPU_ADDRESS_MASK);
    cpu->instruction_debt = 0u;
    context->program[cpu->pc] = opcode;
    context->program[literal_next_program_address(cpu->pc, 1u)] = operand;
    int retired = 0;
    return oddytwo_cpu_dispatch(cpu, &retired) && retired != 0 &&
           cpu->instruction_debt == expected_cycles;
}

static int case_cpu_movx_external_data(void)
{
    const char *case_name = "cpu_movx_external_data";
    static const uint8_t addresses[] = {0x3Fu, 0x40u, 0x7Fu, 0x80u, 0xFFu};
    cpu_test_context context;
    oddytwo_cpu cpu;
    prepare_cpu(&context, &cpu);
    cpu.psw |= 0x10u;
    cpu.memory_bank = 1u;
    cpu.p1_latch = 0xA5u;
    cpu.p2_latch = 0x5Au;
    context.port_output[1] = 0xA5u;
    context.port_output[2] = 0x5Au;
    cpu.ram[0] = 0x12u;

    for (size_t address_index = 0u;
         address_index < sizeof(addresses) / sizeof(addresses[0]);
         ++address_index) {
        uint8_t address = addresses[address_index];
        for (uint8_t register_index = 0u; register_index < 2u; ++register_index) {
            uint8_t pointer_index = (uint8_t)(24u + register_index);
            uint8_t read_value = (uint8_t)(0xC1u + (uint8_t)(address_index * 2u) +
                                           register_index);
            cpu.ram[pointer_index] = address;
            cpu.accumulator = 0xEEu;
            cpu.bus_latch = 0x5Au;
            context.bus_output = 0x5Au;
            context.bus_input = 0x3Cu;
            context.external_input = read_value;
            context.external_read_count = 0u;
            context.external_write_count = 0u;
            context.program[0x0401u] = 0x6Du;
            if (!dispatch_at(&context, &cpu, 0x0400u,
                             (uint8_t)(0x80u + register_index), 0x6Du, 2u)) {
                (void)snprintf(failure_detail, sizeof(failure_detail),
                               "MOVX A,@R%u at %02Xh did not retire with two ticks",
                               (unsigned)register_index, (unsigned)address);
                return 1;
            }
            if (cpu.accumulator != read_value ||
                context.external_read_count != 1u ||
                context.external_read_address != address ||
                context.external_write_count != 0u ||
                cpu.ram[pointer_index] != address || cpu.pc != 0x0401u ||
                cpu.ram[0] != 0x12u || context.program[0x0401u] != 0x6Du ||
                cpu.memory_bank != 1u || cpu.p1_latch != 0xA5u ||
                cpu.p2_latch != 0x5Au || context.port_output[1] != 0xA5u ||
                context.port_output[2] != 0x5Au || cpu.bus_latch != 0xFFu ||
                context.bus_output != 0xFFu) {
                (void)snprintf(failure_detail, sizeof(failure_detail),
                               "MOVX A,@R%u must use raw address %02Xh without aliasing or touching other paths",
                               (unsigned)register_index, (unsigned)address);
                return 1;
            }
            if (cpu.instruction_debt != 2u || cpu.pc != 0x0401u) return 1;

            uint8_t write_value = (uint8_t)(0x41u + (uint8_t)(address_index * 2u) +
                                            register_index);
            cpu.ram[pointer_index] = address;
            cpu.accumulator = write_value;
            cpu.bus_latch = 0x5Au;
            context.bus_output = 0x5Au;
            context.external_read_count = 0u;
            context.external_write_count = 0u;
            if (!dispatch_at(&context, &cpu, 0x0400u,
                             (uint8_t)(0x90u + register_index), 0x6Du, 2u)) {
                (void)snprintf(failure_detail, sizeof(failure_detail),
                               "MOVX @R%u,A at %02Xh did not retire with two ticks",
                               (unsigned)register_index, (unsigned)address);
                return 1;
            }
            if (context.external_write_count != 1u ||
                context.external_write_address != address ||
                context.external_output != write_value ||
                context.external_read_count != 0u || cpu.accumulator != write_value ||
                cpu.ram[pointer_index] != address || cpu.pc != 0x0401u ||
                cpu.ram[0] != 0x12u || cpu.memory_bank != 1u ||
                cpu.p1_latch != 0xA5u || cpu.p2_latch != 0x5Au ||
                context.port_output[1] != 0xA5u || context.port_output[2] != 0x5Au ||
                cpu.bus_latch != 0xFFu || context.bus_output != 0xFFu) {
                (void)snprintf(failure_detail, sizeof(failure_detail),
                               "MOVX @R%u,A must write value %02Xh through raw address %02Xh",
                               (unsigned)register_index, (unsigned)write_value,
                               (unsigned)address);
                return 1;
            }
            if (cpu.instruction_debt != 2u || cpu.pc != 0x0401u) return 1;
        }
    }

    oddytwo_cpu_bus missing_callbacks = cpu_test_bus;
    missing_callbacks.read_external_data = NULL;
    missing_callbacks.write_external_data = NULL;
    prepare_cpu(&context, &cpu);
    oddytwo_cpu_init(&cpu, &missing_callbacks, &context);
    cpu.ram[0] = 0xFFu;
    context.external_read_count = 0u;
    context.external_write_count = 0u;
    if (!dispatch_at(&context, &cpu, 0x0400u, 0x80u, 0x00u, 2u) ||
        cpu.accumulator != 0xFFu || cpu.ram[0] != 0xFFu ||
        context.external_read_count != 0u || cpu.bus_latch != 0xFFu ||
        cpu.instruction_debt != 2u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "missing MOVX read callback must return FFh without changing R0");
        return 1;
    }
    prepare_cpu(&context, &cpu);
    oddytwo_cpu_init(&cpu, &missing_callbacks, &context);
    cpu.ram[1] = 0xFFu;
    cpu.accumulator = 0x96u;
    context.external_write_count = 0u;
    if (!dispatch_at(&context, &cpu, 0x0400u, 0x91u, 0x00u, 2u) ||
        cpu.ram[1] != 0xFFu || context.external_write_count != 0u ||
        cpu.bus_latch != 0xFFu || cpu.instruction_debt != 2u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "missing MOVX write callback must be ignored without changing R1");
        return 1;
    }

    prepare_cpu(&context, &cpu);
    context.bus_input = 0x3Cu;
    cpu.accumulator = 0x5Au;
    if (!dispatch_at(&context, &cpu, 0x0400u, 0x02u, 0u, 2u) ||
        context.bus_output != 0x5Au || cpu.bus_latch != 0x5Au) return 1;
    cpu.ram[0] = 0x7Fu;
    context.external_input = 0xA6u;
    context.external_read_count = 0u;
    if (!dispatch_at(&context, &cpu, 0x0401u, 0x80u, 0u, 2u) ||
        cpu.accumulator != 0xA6u || context.external_read_count != 1u ||
        context.external_read_address != 0x7Fu || cpu.bus_latch != 0xFFu ||
        context.bus_output != 0xFFu) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "MOVX must release a prior OUTL BUS value through the private FFh convention");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x0402u, 0x08u, 0u, 2u) ||
        cpu.accumulator != 0x3Cu || context.external_read_count != 1u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "INS A,BUS after MOVX must sample independent static BUS input 3Ch");
        return 1;
    }
    cpu.accumulator = 0x96u;
    if (!dispatch_at(&context, &cpu, 0x0403u, 0x02u, 0u, 2u) ||
        context.bus_output != 0x96u || cpu.bus_latch != 0x96u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "OUTL BUS,A after INS must drive the new literal 96h");
        return 1;
    }

    uint8_t split_cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memset(split_cartridge, 0x00, sizeof(split_cartridge));
    static const uint8_t split_program[] = {
        0x23u, 0xAFu, 0x39u,       /* select RAM-only */
        0xB8u, 0x6Au, 0x23u, 0xA5u, 0x90u,
        0xB8u, 0x6Au, 0x80u,       /* MOVX read resumes after a split write tick */
        0xB8u, 0x20u, 0xA0u
    };
    memcpy(split_cartridge, split_program, sizeof(split_program));
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    make_config(&config, split_cartridge, "literal split MOVX guest");
    EXPECT(case_name, create_machine(case_name, &config, &machine),
           "split MOVX guest machine creation failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 11u, 128u, &run) == ODDYTWO_STATUS_OK &&
               run.stop_reason == ODDYTWO_STOP_TARGET_REACHED && run.guest_ticks == 11u &&
               run.work_units == 11u && run.instructions == 6u,
           "first call must stop after the first tick of the dispatched MOVX write");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 19u, 128u, &run) == ODDYTWO_STATUS_OK &&
               run.stop_reason == ODDYTWO_STOP_TARGET_REACHED && run.guest_ticks == 8u &&
               run.work_units == 8u && run.instructions == 4u,
           "second call must finish MOVX debt and reach the literal guest store");
    EXPECT(case_name, read_ram(case_name, machine, ram),
           "split MOVX guest RAM observation failed");
    EXPECT(case_name, ram[0x20u] == 0xA5u,
           "split MOVX write/read must preserve the external value through debt carry-over");
    oddytwo_machine_destroy(machine);
    return 0;
}

static int case_cpu_register_stack_psw(void)
{
    const char *case_name = "cpu_register_stack_psw";
    cpu_test_context context;
    oddytwo_cpu cpu;
    prepare_cpu(&context, &cpu);
    cpu.pc = 0x0400u;
    cpu.psw = 0xA8u;
    if (!dispatch_at(&context, &cpu, 0x0400u, 0x94u, 0x20u, 2u) ||
        cpu.pc != 0x0420u || cpu.psw != 0xA9u ||
        cpu.ram[0x08u] != 0x02u || cpu.ram[0x09u] != 0xA4u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "CALL 420h must save return PC 402h and PSW A0h in RAM[08h..09h]");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x0420u, 0x97u, 0u, 1u) ||
        !dispatch_at(&context, &cpu, 0x0421u, 0x85u, 0u, 1u) ||
        !dispatch_at(&context, &cpu, 0x0422u, 0x83u, 0u, 2u) ||
        cpu.pc != 0x0402u || cpu.psw != 0x08u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "RET must restore PC/SP while retaining modified upper PSW flags");
        return 1;
    }

    prepare_cpu(&context, &cpu);
    cpu.psw = 0xA8u;
    for (uint8_t level = 0u; level < 8u; ++level) {
        uint16_t call_pc = (uint16_t)(0x0400u + (uint16_t)level * 0x10u);
        uint8_t target_low = (uint8_t)(0x10u + (uint8_t)level * 0x10u);
        context.program[call_pc] = 0x94u;
        context.program[call_pc + 1u] = target_low;
        context.program[0x0410u + (uint16_t)level * 0x10u] = 0x83u;
        if (!dispatch_at(&context, &cpu, call_pc, 0x94u, target_low, 2u) ||
            cpu.pc != (uint16_t)(0x0410u + (uint16_t)level * 0x10u)) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "CALL nesting must enter each literal target through stack level %u",
                           (unsigned)(level + 1u));
            return 1;
        }
    }
    if ((cpu.psw & 7u) != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "eight occupied stack pairs must wrap the three-bit stack pointer");
        return 1;
    }
    for (uint8_t level = 0u; level < 8u; ++level) {
        uint16_t return_pc = (uint16_t)(0x0402u + (uint16_t)level * 0x10u);
        uint8_t low_index = (uint8_t)(8u + 2u * level);
        if (cpu.ram[low_index] != (uint8_t)return_pc ||
            cpu.ram[(uint8_t)(low_index + 1u)] != 0xA4u) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "stack pair %u must contain literal return address and PSW upper nibble",
                           (unsigned)level);
            return 1;
        }
    }
    for (uint8_t level = 0u; level < 8u; ++level) {
        uint16_t expected_pc = (uint16_t)(0x0472u - (uint16_t)level * 0x10u);
        if (!dispatch_at(&context, &cpu, cpu.pc, 0x83u, 0u, 2u) ||
            cpu.pc != expected_pc) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "RET must unwind stack level %u to its literal return PC",
                           (unsigned)(8u - level));
            return 1;
        }
    }
    if ((cpu.psw & 7u) != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "eight RET instructions must return the stack pointer to zero");
        return 1;
    }

    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0xF7u;
    if (!dispatch_at(&context, &cpu, 0x0400u, 0xD7u, 0u, 1u) || cpu.psw != 0xFFu) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "MOV PSW,A must retain writable bits and force fixed bit 3 high");
        return 1;
    }
    cpu.accumulator = 0u;
    if (!dispatch_at(&context, &cpu, 0x0401u, 0xC7u, 0u, 1u) || cpu.accumulator != 0xFFu) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "MOV A,PSW must expose fixed bit 3 as one");
        return 1;
    }
    (void)case_name;
    return 0;
}

static int case_cpu_memory_ports(void)
{
    cpu_test_context context;
    oddytwo_cpu cpu;
    prepare_cpu(&context, &cpu);

    context.bus_input = 0x3Cu;
    if (!dispatch_at(&context, &cpu, 0x0400u, 0x08u, 0u, 2u) || cpu.accumulator != 0x3Cu) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "INS A,BUS must sample literal BUS input 3Ch");
        return 1;
    }

    cpu.accumulator = 0xF0u;
    if (!dispatch_at(&context, &cpu, 0x0401u, 0x39u, 0u, 2u) ||
        cpu.p1_latch != 0xF0u || context.port_output[1] != 0xF0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "OUTL P1,A must update the P1 latch and callback");
        return 1;
    }
    context.port_pins[1] = 0xAAu;
    if (!dispatch_at(&context, &cpu, 0x0403u, 0x09u, 0u, 2u) || cpu.accumulator != 0xA0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "IN A,P1 must read latch F0h AND pin level AAh = A0h");
        return 1;
    }

    cpu.accumulator = 0x5Au;
    if (!dispatch_at(&context, &cpu, 0x0405u, 0x02u, 0u, 2u) ||
        cpu.bus_latch != 0x5Au || context.bus_output != 0x5Au) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "OUTL BUS,A must write literal BUS value 5Ah");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x0407u, 0x88u, 0xA5u, 2u) ||
        cpu.bus_latch != 0xFFu || context.bus_output != 0xFFu) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "ORL BUS,#A5h must modify and report the BUS output latch");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x0409u, 0x98u, 0xF0u, 2u) ||
        cpu.bus_latch != 0xF0u || context.bus_output != 0xF0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "ANL BUS,#F0h must modify and report the BUS output latch");
        return 1;
    }

    cpu.accumulator = 0x05u;
    if (!dispatch_at(&context, &cpu, 0x040Bu, 0x3Au, 0u, 2u) ||
        cpu.p2_latch != 0x05u || context.port_output[2] != 0x05u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "OUTL P2,A must update only the P2 latch");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x040Du, 0x89u, 0xA0u, 2u) ||
        cpu.p1_latch != 0xF0u || context.port_output[1] != 0xF0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "ORL P1,#A0h must preserve and report the P1 latch");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x040Fu, 0x9Au, 0x03u, 2u) ||
        cpu.p2_latch != 0x01u || context.port_output[2] != 0x01u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "ANL P2,#03h must preserve and report the P2 latch");
        return 1;
    }

    context.test_pins[ODDYTWO_CPU_TEST_T0] = 0u;
    context.test_pins[ODDYTWO_CPU_TEST_T1] = 1u;
    context.test_pins[ODDYTWO_CPU_TEST_INT] = 0u;
    if (!dispatch_at(&context, &cpu, 0x0411u, 0x26u, 0x20u, 2u) || cpu.pc != 0x0420u ||
        !dispatch_at(&context, &cpu, 0x0413u, 0x56u, 0x22u, 2u) || cpu.pc != 0x0422u ||
        !dispatch_at(&context, &cpu, 0x0415u, 0x86u, 0x24u, 2u) || cpu.pc != 0x0424u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "T0/T1/INT conditional branches must sample their private input callbacks");
        return 1;
    }
    return 0;
}

static int case_cpu_page_bank(void)
{
    cpu_test_context context;
    oddytwo_cpu cpu;
    prepare_cpu(&context, &cpu);

    cpu.psw |= 0x80u;
    cpu.memory_bank = 1u;
    if (!dispatch_at(&context, &cpu, 0x04FEu, 0xF6u, 0x20u, 2u) || cpu.pc != 0x0420u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "JC at 4FEh must use the pre-operand page and ignore the MB latch, reaching 420h");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x04FFu, 0xF6u, 0x20u, 2u) || cpu.pc != 0x0520u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "JC at 4FFh must use next-page PC before operand fetch and reach 520h");
        return 1;
    }

    if (!dispatch_at(&context, &cpu, 0x0400u, 0xF5u, 0u, 1u) || cpu.memory_bank != 1u ||
        !dispatch_at(&context, &cpu, 0x0401u, 0x04u, 0x04u, 2u) || cpu.pc != 0x0804u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "SEL MB1 plus JMP 004h must reach bank-one address 804h");
        return 1;
    }

    prepare_cpu(&context, &cpu);
    if (!dispatch_at(&context, &cpu, 0x07FEu, 0xF5u, 0u, 1u) ||
        !dispatch_at(&context, &cpu, 0x07FFu, 0x14u, 0x04u, 2u) || cpu.pc != 0x0804u ||
        !dispatch_at(&context, &cpu, 0x0804u, 0xE5u, 0u, 1u) ||
        !dispatch_at(&context, &cpu, 0x0805u, 0x83u, 0u, 2u) || cpu.pc != 0x0001u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "CALL at 7FFh must fetch its operand at 000h and return to 001h despite SEL MB1");
        return 1;
    }

    prepare_cpu(&context, &cpu);
    cpu.memory_bank = 1u;
    if (!dispatch_at(&context, &cpu, 0x0FFEu, 0x14u, 0x40u, 2u) ||
        cpu.pc != 0x0840u || cpu.ram[0x08u] != 0x00u || cpu.ram[0x09u] != 0x08u ||
        !dispatch_at(&context, &cpu, 0x0840u, 0xE5u, 0u, 1u) ||
        !dispatch_at(&context, &cpu, 0x0841u, 0x83u, 0u, 2u) || cpu.pc != 0x0800u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "CALL originating in bank one must save FFEh+2 as 800h and RET must restore it");
        return 1;
    }

    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0x7Au;
    context.program[0x047Au] = 0xC3u;
    if (!dispatch_at(&context, &cpu, 0x0450u, 0xA3u, 0u, 2u) || cpu.accumulator != 0xC3u || cpu.pc != 0x0451u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "MOVP at 450h must read literal program byte 47Ah and restore PC");
        return 1;
    }
    cpu.accumulator = 0x21u;
    context.program[0x0321u] = 0x6Du;
    if (!dispatch_at(&context, &cpu, 0x0451u, 0xE3u, 0u, 2u) || cpu.accumulator != 0x6Du || cpu.pc != 0x0452u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "MOVP3 must read literal address 321h and restore PC");
        return 1;
    }
    cpu.accumulator = 0x33u;
    context.program[0x0533u] = 0x96u;
    if (!dispatch_at(&context, &cpu, 0x0550u, 0xB3u, 0u, 2u) || cpu.pc != 0x0596u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "JMPP must take its literal table byte within the current page");
        return 1;
    }

    unsigned sequential_failures = 0u;
    prepare_cpu(&context, &cpu);
    cpu.pc = 0x07FFu;
    context.program[0x07FFu] = 0x23u;
    context.program[0x000u] = 0x5Au;
    context.program[0x800u] = 0xA5u;
    int retired = 0;
    if (!oddytwo_cpu_dispatch(&cpu, &retired) || retired == 0 ||
        cpu.accumulator != 0x5Au || cpu.pc != 0x0001u) {
        sequential_failures |= 1u;
    }

    prepare_cpu(&context, &cpu);
    cpu.pc = 0x0FFFu;
    context.program[0x0FFFu] = 0x00u;
    retired = 0;
    if (!oddytwo_cpu_dispatch(&cpu, &retired) || retired == 0 || cpu.pc != 0x0800u) {
        sequential_failures |= 2u;
    }

    prepare_cpu(&context, &cpu);
    cpu.pc = 0x0FFFu;
    context.program[0x0FFFu] = 0x23u;
    context.program[0x800u] = 0x5Au;
    context.program[0x000u] = 0xA5u;
    retired = 0;
    if (!oddytwo_cpu_dispatch(&cpu, &retired) || retired == 0 ||
        cpu.accumulator != 0x5Au || cpu.pc != 0x0801u) {
        sequential_failures |= 4u;
    }
    if (sequential_failures != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "bank-preserving sequential fetch/increment vectors failed (mask %u): 7FFh->000h and FFFh->800h",
                       sequential_failures);
        return 1;
    }

    uint8_t shim[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memset(shim, 0x00, sizeof(shim));
    memset(cartridge, 0x00, sizeof(cartridge));
    shim[0] = 0xB8u;
    shim[1] = 0x20u;
    shim[0x3FFu] = 0x23u;
    cartridge[0] = 0x5Au;
    cartridge[1] = 0xA0u;
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    make_config(&config, cartridge, "literal shim boundary guest");
    config.shim.data = shim;
    EXPECT("cpu_page_bank", create_machine("cpu_page_bank", &config, &machine),
           "shim boundary machine creation failed");
    EXPECT("cpu_page_bank",
           oddytwo_machine_run_until(machine, 1026u, 2048u, &run) == ODDYTWO_STATUS_OK &&
               run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
           "sequential guest must fetch the immediate operand across 3FFh/400h");
    EXPECT("cpu_page_bank", read_ram("cpu_page_bank", machine, ram),
           "shim boundary RAM observation failed");
    EXPECT("cpu_page_bank", ram[0x20u] == 0x5Au,
           "shim 3FFh opcode must fetch its operand from cartridge address 400h");
    oddytwo_machine_destroy(machine);

    memset(shim, 0x00, sizeof(shim));
    memset(cartridge, 0x00, sizeof(cartridge));
    shim[0] = 0xB8u;
    shim[1] = 0x20u;
    shim[2] = 0xF5u;
    shim[3] = 0x64u;
    shim[4] = 0xFFu;
    cartridge[0x7FFu] = 0x23u;
    cartridge[0x400u] = 0x5Au;
    cartridge[0x401u] = 0xA0u;
    make_config(&config, cartridge, "literal cartridge mirror boundary guest");
    config.shim.data = shim;
    machine = NULL;
    EXPECT("cpu_page_bank", create_machine("cpu_page_bank", &config, &machine),
           "cartridge boundary machine creation failed");
    EXPECT("cpu_page_bank",
           oddytwo_machine_run_until(machine, 8u, 64u, &run) == ODDYTWO_STATUS_OK &&
               run.stop_reason == ODDYTWO_STOP_TARGET_REACHED,
           "bank-one guest must execute across BFFh/C00h mirror boundary");
    EXPECT("cpu_page_bank", read_ram("cpu_page_bank", machine, ram),
           "cartridge mirror RAM observation failed");
    EXPECT("cpu_page_bank", ram[0x20u] == 0x5Au,
           "BFFh instruction operand at C00h must map to cartridge offset 400h");
    oddytwo_machine_destroy(machine);
    return 0;
}

static int case_cpu_opcode_coverage(void)
{
    typedef struct admitted_range {
        uint8_t first;
        uint8_t last;
        uint8_t stride;
        uint8_t cycles;
    } admitted_range;
    /* This manifest is the refusal authority: an unlisted byte must trap at its
       PC without retiring, and the manifest is updated only alongside a literal
       vector that proves the newly admitted opcode. */
    static const admitted_range expected[] = {
        {0x00u,0x00u,1u,1u}, {0x23u,0x23u,1u,2u},
        {0xB8u,0xBFu,1u,2u}, {0xB0u,0xB1u,1u,2u},
        {0xA8u,0xAFu,1u,1u}, {0xA0u,0xA1u,1u,1u}, {0xF8u,0xFFu,1u,1u}, {0xF0u,0xF1u,1u,1u},
        {0x28u,0x2Fu,1u,1u}, {0x20u,0x21u,1u,1u}, {0x30u,0x31u,1u,1u},
        {0x17u,0x17u,1u,1u}, {0x18u,0x1Fu,1u,1u}, {0x10u,0x11u,1u,1u}, {0x07u,0x07u,1u,1u}, {0xC8u,0xCFu,1u,1u},
        {0x03u,0x03u,1u,2u}, {0x13u,0x13u,1u,2u}, {0x43u,0x43u,1u,2u}, {0x53u,0x53u,1u,2u}, {0xD3u,0xD3u,1u,2u},
        {0x68u,0x6Fu,1u,1u}, {0x60u,0x61u,1u,1u}, {0x78u,0x7Fu,1u,1u}, {0x70u,0x71u,1u,1u},
        {0x48u,0x4Fu,1u,1u}, {0x40u,0x41u,1u,1u}, {0x58u,0x5Fu,1u,1u}, {0x50u,0x51u,1u,1u}, {0xD8u,0xDFu,1u,1u}, {0xD0u,0xD1u,1u,1u},
        {0x27u,0x27u,1u,1u}, {0x37u,0x37u,1u,1u}, {0x97u,0x97u,1u,1u}, {0xA7u,0xA7u,1u,1u}, {0x47u,0x47u,1u,1u}, {0x67u,0x67u,1u,1u}, {0x77u,0x77u,1u,1u}, {0xE7u,0xE7u,1u,1u}, {0xF7u,0xF7u,1u,1u},
        {0x57u,0x57u,1u,1u},
        {0xC5u,0xC5u,1u,1u}, {0xD5u,0xD5u,1u,1u}, {0xE5u,0xE5u,1u,1u}, {0xF5u,0xF5u,1u,1u}, {0xC7u,0xC7u,1u,1u}, {0xD7u,0xD7u,1u,1u}, {0x85u,0x85u,1u,1u}, {0x95u,0x95u,1u,1u}, {0xA5u,0xA5u,1u,1u}, {0xB5u,0xB5u,1u,1u},
        {0x04u,0xE4u,0x20u,2u}, {0x14u,0xF4u,0x20u,2u},
        {0x83u,0x83u,1u,2u}, {0x93u,0x93u,1u,2u}, {0xB3u,0xB3u,1u,2u}, {0xA3u,0xA3u,1u,2u}, {0xE3u,0xE3u,1u,2u},
        {0xC6u,0xC6u,1u,2u}, {0x96u,0x96u,1u,2u}, {0xF6u,0xF6u,1u,2u}, {0xE6u,0xE6u,1u,2u}, {0x16u,0x16u,1u,2u}, {0x26u,0x26u,1u,2u}, {0x36u,0x36u,1u,2u}, {0x46u,0x46u,1u,2u}, {0x56u,0x56u,1u,2u}, {0x76u,0x76u,1u,2u}, {0xB6u,0xB6u,1u,2u}, {0x86u,0x86u,1u,2u},
        {0x12u,0x12u,0x20u,2u}, {0x32u,0x32u,0x20u,2u}, {0x52u,0x52u,0x20u,2u}, {0x72u,0x72u,0x20u,2u}, {0x92u,0x92u,0x20u,2u}, {0xB2u,0xB2u,0x20u,2u}, {0xD2u,0xD2u,0x20u,2u}, {0xF2u,0xF2u,0x20u,2u}, {0xE8u,0xEFu,1u,2u},
        {0x08u,0x08u,1u,2u}, {0x09u,0x0Au,1u,2u}, {0x02u,0x02u,1u,2u}, {0x39u,0x3Au,1u,2u},
        {0x88u,0x8Au,1u,2u}, {0x98u,0x9Au,1u,2u},
        {0x80u,0x81u,1u,2u}, {0x90u,0x91u,1u,2u}
        ,{0x42u,0x42u,1u,1u}, {0x62u,0x62u,1u,1u}, {0x45u,0x45u,1u,1u}
        ,{0x55u,0x55u,1u,1u}, {0x65u,0x65u,1u,1u}, {0x25u,0x25u,1u,1u}
        ,{0x35u,0x35u,1u,1u}, {0x05u,0x05u,1u,1u}, {0x15u,0x15u,1u,1u}
    };
    uint8_t costs[256] = {0};
    for (size_t range = 0u; range < sizeof(expected) / sizeof(expected[0]); ++range) {
        for (unsigned opcode = expected[range].first; opcode <= expected[range].last;
             opcode += expected[range].stride) costs[opcode] = expected[range].cycles;
    }

    for (unsigned opcode = 0u; opcode < 256u; ++opcode) {
        cpu_test_context context;
        oddytwo_cpu cpu;
        prepare_cpu(&context, &cpu);
        cpu.ram[0u] = 0x20u;
        cpu.ram[1u] = 0x20u;
        cpu.ram[0x20u] = 0x55u;
        cpu.accumulator = 0x22u;
        cpu.psw |= 0x80u;
        cpu.pc = 0x0400u;
        context.test_pins[ODDYTWO_CPU_TEST_INT] = 1u;
        context.program[0x0400u] = (uint8_t)opcode;
        context.program[0x0401u] = 0x20u;
        context.program[0x0422u] = 0x00u;
        int retired = 0;
        int dispatched = oddytwo_cpu_dispatch(&cpu, &retired);
        if (costs[opcode] == 0u) {
            if (dispatched || retired != 0 || cpu.trap_latched == 0u || cpu.trap_pc != 0x0400u ||
                cpu.trap_opcode != (uint8_t)opcode) {
                (void)snprintf(failure_detail, sizeof(failure_detail),
                               "unlisted opcode %02Xh must trap without retiring", opcode);
                return 1;
            }
        } else if (!dispatched || retired == 0 || cpu.instruction_debt != costs[opcode]) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "admitted opcode %02Xh must retire with %u tick(s); retired=%d debt=%u",
                           opcode, (unsigned)costs[opcode], retired,
                           (unsigned)cpu.instruction_debt);
            return 1;
        }
    }
    return 0;
}

static int case_cpu_unsupported_repeat(void)
{
    const char *case_name = "cpu_unsupported_repeat";
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    memset(cartridge, 0x00, sizeof(cartridge));
    cartridge[0] = 0x06u;
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result first;
    oddytwo_run_result second;
    uint8_t before[ODDYTWO_RAM_BYTES];
    uint8_t after[ODDYTWO_RAM_BYTES];
    make_config(&config, cartridge, "literal unsupported-repeat guest");
    EXPECT(case_name, create_machine(case_name, &config, &machine), "machine creation failed");
    EXPECT(case_name, oddytwo_machine_run_until(machine, 16u, 64u, &first) == ODDYTWO_STATUS_OK &&
                      first.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
                      first.guest_ticks == 2u && first.trap_pc == 0x0400u && first.trap_opcode == 0x06u,
           "first unsupported fetch must preserve its exact address/opcode and prior charged time");
    EXPECT(case_name, read_ram(case_name, machine, before), "pre-repeat RAM observation failed");
    EXPECT(case_name, oddytwo_machine_run_until(machine, 32u, 64u, &second) == ODDYTWO_STATUS_OK &&
                      second.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
                      second.guest_ticks == 0u && second.work_units == 0u && second.instructions == 0u &&
                      second.trap_pc == first.trap_pc && second.trap_opcode == first.trap_opcode,
           "repeated advance must preserve the same trap without time, work or retirement");
    EXPECT(case_name, read_ram(case_name, machine, after), "post-repeat RAM observation failed");
    EXPECT(case_name, memcmp(before, after, sizeof(before)) == 0,
           "repeated unsupported advance must preserve architectural RAM");
    oddytwo_machine_destroy(machine);
    return 0;
}

static void make_timer_handler_route(uint8_t shim[ODDYTWO_SHIM_BYTES],
                                     uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES])
{
    memset(shim, 0x00, ODDYTWO_SHIM_BYTES);
    memset(cartridge, 0x00, ODDYTWO_CARTRIDGE_BYTES);
    shim[0] = 0x84u;
    shim[1] = 0x00u;
    shim[7] = 0xE4u;
    shim[8] = 0x00u;
    cartridge[0x00u] = 0x23u;
    cartridge[0x01u] = 0xFEu;
    cartridge[0x02u] = 0x62u;
    cartridge[0x03u] = 0x25u;
    cartridge[0x04u] = 0x05u;
    cartridge[0x05u] = 0x55u;
    cartridge[0x06u] = 0xA4u;
    cartridge[0x07u] = 0xF0u;
    cartridge[0x2Cu] = 0x23u;
    cartridge[0x2Du] = 0x7Au;
    cartridge[0x300u] = 0xB8u;
    cartridge[0x301u] = 0x21u;
    cartridge[0x302u] = 0x23u;
    cartridge[0x303u] = 0x71u;
    cartridge[0x304u] = 0xA0u;
    cartridge[0x305u] = 0x93u;
}

static int case_interrupt_entry_return(void)
{
    const char *case_name = "interrupt_entry_return";
    uint8_t shim[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    make_timer_handler_route(shim, cartridge);
    make_config(&config, cartridge, "literal timer interrupt guest");
    config.shim.data = shim;
    EXPECT(case_name, create_machine(case_name, &config, &machine), "timer guest machine creation failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 90u, 128u, &run) == ODDYTWO_STATUS_OK &&
               run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
               run.guest_ticks == 90u && run.work_units == 90u,
           "bounded timer guest must reach tick 90 after its handler and return");
    EXPECT(case_name, read_ram(case_name, machine, ram), "timer guest RAM observation failed");
    if (ram[0x21u] != 0x71u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "timer overflow during the 2-cycle MOV must vector through 007h, store 71h, and RETR; RAM[21h]=%02Xh",
                       (unsigned)ram[0x21u]);
        oddytwo_machine_destroy(machine);
        return 1;
    }
    oddytwo_machine_destroy(machine);
    return 0;
}

static int case_cpu_partition_boundaries(void)
{
    const char *case_name = "cpu_partition_boundaries";
    uint8_t shim[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    oddytwo_machine_config config;
    oddytwo_machine *whole = NULL;
    oddytwo_machine *split = NULL;
    oddytwo_machine *max_guard = NULL;
    oddytwo_run_result whole_run;
    oddytwo_run_result part;
    oddytwo_run_result totals = {0};
    uint8_t whole_ram[ODDYTWO_RAM_BYTES];
    uint8_t split_ram[ODDYTWO_RAM_BYTES];
    make_timer_handler_route(shim, cartridge);
    make_config(&config, cartridge, "literal partitioned timer guest");
    config.shim.data = shim;
    EXPECT(case_name, create_machine(case_name, &config, &whole), "whole-run machine creation failed");
    EXPECT(case_name, create_machine(case_name, &config, &split), "split-run machine creation failed");
    EXPECT(case_name, create_machine(case_name, &config, &max_guard), "maximum-target guard creation failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(max_guard, UINT64_MAX, 3u, &part) == ODDYTWO_STATUS_OK &&
               part.stop_reason == ODDYTWO_STOP_WORK_LIMIT &&
               part.guest_ticks == 3u && part.work_units == 3u,
           "UINT64_MAX target arithmetic must remain bounded by the explicit work cap");
    oddytwo_machine_destroy(max_guard);
    EXPECT(case_name,
           oddytwo_machine_run_until(whole, 90u, 128u, &whole_run) == ODDYTWO_STATUS_OK &&
               whole_run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
               whole_run.guest_ticks == 90u && whole_run.work_units == 90u,
           "whole guest run must finish at the literal tick 90 target");

    EXPECT(case_name,
           oddytwo_machine_run_until(split, 0u, 0u, &part) == ODDYTWO_STATUS_OK &&
               part.stop_reason == ODDYTWO_STOP_TARGET_REACHED && part.guest_ticks == 0u &&
               part.work_units == 0u && part.instructions == 0u,
           "current target zero must complete without dispatch even with no work budget");
    EXPECT(case_name,
           oddytwo_machine_run_until(split, 90u, 0u, &part) == ODDYTWO_STATUS_OK &&
               part.stop_reason == ODDYTWO_STOP_WORK_LIMIT && part.guest_ticks == 0u &&
               part.work_units == 0u && part.instructions == 0u,
           "a future target with zero work budget must not dispatch or advance");
    EXPECT(case_name,
           oddytwo_machine_run_until(split, 71u, 71u, &part) == ODDYTWO_STATUS_OK &&
               part.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
               part.guest_ticks == 71u && part.work_units == 71u,
           "timer overflow must occur at the literal target while the two-cycle MOV is pending");
    totals.guest_ticks += part.guest_ticks;
    totals.work_units += part.work_units;
    totals.instructions += part.instructions;
    EXPECT(case_name, read_ram(case_name, split, split_ram), "tick-71 RAM observation failed");
    EXPECT(case_name, split_ram[0x21u] == 0x00u,
           "pending timer IRQ must wait for the two-cycle MOV instruction boundary");
    EXPECT(case_name,
           oddytwo_machine_run_until(split, 71u, 64u, &part) == ODDYTWO_STATUS_OK &&
               part.stop_reason == ODDYTWO_STOP_TARGET_REACHED && part.guest_ticks == 0u &&
               part.work_units == 0u && part.instructions == 0u,
           "repeating the current target must not dispatch a pending interrupt");
    EXPECT(case_name,
           oddytwo_machine_run_until(split, 72u, 1u, &part) == ODDYTWO_STATUS_OK &&
               part.stop_reason == ODDYTWO_STOP_TARGET_REACHED && part.guest_ticks == 1u &&
               part.work_units == 1u && part.instructions == 0u,
           "tick 72 must finish the outstanding MOV cycle without fetching the handler yet");
    totals.guest_ticks += part.guest_ticks;
    totals.work_units += part.work_units;
    totals.instructions += part.instructions;
    EXPECT(case_name, read_ram(case_name, split, split_ram), "tick-72 RAM observation failed");
    EXPECT(case_name, split_ram[0x21u] == 0x00u,
           "timer handler must still wait until a positive-work boundary after tick 72");
    EXPECT(case_name,
           oddytwo_machine_run_until(split, 72u, 1u, &part) == ODDYTWO_STATUS_OK &&
               part.stop_reason == ODDYTWO_STOP_TARGET_REACHED && part.guest_ticks == 0u &&
               part.work_units == 0u && part.instructions == 0u,
           "repeating the completed target must not start the timer handler");
    EXPECT(case_name,
           oddytwo_machine_run_until(split, 73u, 1u, &part) == ODDYTWO_STATUS_OK &&
               part.stop_reason == ODDYTWO_STOP_TARGET_REACHED && part.guest_ticks == 1u &&
               part.work_units == 1u && part.instructions == 0u,
           "the next positive-work tick must begin the two-cycle IRQ entry without retiring an opcode");
    totals.guest_ticks += part.guest_ticks;
    totals.work_units += part.work_units;
    totals.instructions += part.instructions;
    for (uint64_t target = 74u; target <= 90u; ++target) {
        EXPECT(case_name,
               oddytwo_machine_run_until(split, target, 1u, &part) == ODDYTWO_STATUS_OK &&
                   part.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
                   part.guest_ticks == 1u && part.work_units == 1u,
               "each remaining one-tick partition must consume exactly one guest work unit");
        totals.guest_ticks += part.guest_ticks;
        totals.work_units += part.work_units;
        totals.instructions += part.instructions;
    }
    EXPECT(case_name, read_ram(case_name, whole, whole_ram), "whole-run RAM observation failed");
    EXPECT(case_name, read_ram(case_name, split, split_ram), "split-run RAM observation failed");
    EXPECT(case_name, whole_ram[0x21u] == 0x71u && split_ram[0x21u] == 0x71u,
           "whole and split runs must both complete the literal timer handler");
    EXPECT(case_name,
           memcmp(whole_ram, split_ram, sizeof(whole_ram)) == 0 &&
               totals.guest_ticks == whole_run.guest_ticks &&
               totals.work_units == whole_run.work_units &&
               totals.instructions == whole_run.instructions,
           "split advancement must preserve final RAM, guest time, work and retired-opcode counts");
    oddytwo_machine_destroy(split);
    oddytwo_machine_destroy(whole);
    return 0;
}

static void make_warm_reset_route(uint8_t shim[ODDYTWO_SHIM_BYTES],
                                  uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES])
{
    memset(shim, 0x00, ODDYTWO_SHIM_BYTES);
    memset(cartridge, 0x00, ODDYTWO_CARTRIDGE_BYTES);
    shim[0] = 0x84u;
    shim[1] = 0x00u;
    shim[7] = 0xE4u;
    shim[8] = 0x00u;
    cartridge[0x00u] = 0xB8u; cartridge[0x01u] = 0x22u;
    cartridge[0x02u] = 0xA0u;
    cartridge[0x03u] = 0xB8u; cartridge[0x04u] = 0x20u;
    cartridge[0x05u] = 0xF0u;
    cartridge[0x06u] = 0x96u; cartridge[0x07u] = 0x12u;
    cartridge[0x08u] = 0x23u; cartridge[0x09u] = 0x01u;
    cartridge[0x0Au] = 0xA0u;
    cartridge[0x0Bu] = 0x23u; cartridge[0x0Cu] = 0xFEu;
    cartridge[0x0Du] = 0x62u;
    cartridge[0x0Eu] = 0x25u;
    cartridge[0x0Fu] = 0x55u;
    cartridge[0x10u] = 0x23u; cartridge[0x11u] = 0x5Au;
    cartridge[0x12u] = 0xB8u; cartridge[0x13u] = 0x20u;
    cartridge[0x14u] = 0xE8u; cartridge[0x15u] = 0x14u;
    cartridge[0x16u] = 0xB8u; cartridge[0x17u] = 0x21u;
    cartridge[0x18u] = 0x42u;
    cartridge[0x19u] = 0xA0u;
    cartridge[0x1Au] = 0x55u;
    cartridge[0x1Bu] = 0xB8u; cartridge[0x1Cu] = 0x0Fu;
    cartridge[0x1Du] = 0xE8u; cartridge[0x1Eu] = 0x1Du;
    cartridge[0x1Fu] = 0x42u;
    cartridge[0x20u] = 0x65u;
    cartridge[0x21u] = 0xB8u; cartridge[0x22u] = 0x23u;
    cartridge[0x23u] = 0xA0u;
    cartridge[0x24u] = 0x06u;
    cartridge[0x300u] = 0xB8u; cartridge[0x301u] = 0x24u;
    cartridge[0x302u] = 0x23u; cartridge[0x303u] = 0xE7u;
    cartridge[0x304u] = 0xA0u;
    cartridge[0x305u] = 0x93u;
}

static int case_cpu_warm_reset(void)
{
    const char *case_name = "cpu_warm_reset";
    cpu_test_context context;
    oddytwo_cpu cpu;
    prepare_cpu(&context, &cpu);
    cpu.accumulator = 0x5Au;
    cpu.ram[0x20u] = 0xA5u;
    cpu.timer = 0xFEu;
    cpu.timer_prescaler = 17u;
    cpu.counter_ticks_since_edge = 2u;
    cpu.timer_running = 1u;
    cpu.counter_running = 1u;
    cpu.timer_overflow = 1u;
    cpu.timer_irq_pending = 1u;
    cpu.external_interrupt_enabled = 1u;
    cpu.timer_interrupt_enabled = 1u;
    cpu.irq_active = 1u;
    cpu.irq_kind = 2u;
    cpu.instruction_debt = 2u;
    cpu.trap_latched = 1u;
    cpu.trap_pc = 0x0400u;
    cpu.trap_opcode = 0x06u;
    oddytwo_cpu_warm_reset(&cpu);
    if (cpu.accumulator != 0x5Au || cpu.ram[0x20u] != 0xA5u || cpu.timer != 0xFEu ||
        cpu.pc != 0u || cpu.psw != 0x08u || cpu.timer_prescaler != 0u ||
        cpu.counter_ticks_since_edge != 0u || cpu.timer_running != 0u ||
        cpu.counter_running != 0u || cpu.timer_overflow != 0u || cpu.timer_irq_pending != 0u ||
        cpu.external_interrupt_enabled != 0u || cpu.timer_interrupt_enabled != 0u ||
        cpu.irq_active != 0u || cpu.irq_kind != 0u || cpu.instruction_debt != 0u ||
        cpu.trap_latched != 0u || cpu.trap_pc != 0u || cpu.trap_opcode != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "warm CPU reset must preserve A/RAM/timer and clear timer, interrupt, debt and trap state");
        return 1;
    }

    uint8_t shim[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    oddytwo_machine_config config;
    oddytwo_machine *machine = NULL;
    oddytwo_run_result run;
    uint8_t ram[ODDYTWO_RAM_BYTES];
    make_warm_reset_route(shim, cartridge);
    make_config(&config, cartridge, "literal warm-reset timer guest");
    config.shim.data = shim;
    EXPECT(case_name, create_machine(case_name, &config, &machine), "warm-reset machine creation failed");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 49u, 128u, &run) == ODDYTWO_STATUS_OK &&
               run.stop_reason == ODDYTWO_STOP_TARGET_REACHED &&
               run.guest_ticks == 49u && run.work_units == 49u,
           "initial guest must reach the literal timer-FF reset point at tick 49");
    EXPECT(case_name, oddytwo_machine_reset(machine) == ODDYTWO_STATUS_OK,
           "warm reset must succeed for the live machine");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 200u, 256u, &run) == ODDYTWO_STATUS_OK &&
               run.stop_reason == ODDYTWO_STOP_UNSUPPORTED_OPCODE &&
               run.guest_ticks == 118u && run.trap_pc == 0x0424u && run.trap_opcode == 0x06u,
           "post-reset guest must preserve the absolute epoch, execute, and reach its literal trap");
    EXPECT(case_name, read_ram(case_name, machine, ram), "post-reset RAM observation failed");
    EXPECT(case_name,
           ram[0x20u] == 0x01u && ram[0x21u] == 0xFFu && ram[0x22u] == 0x5Au &&
               ram[0x23u] == 0x00u && ram[0x24u] == 0x00u,
           "warm reset must preserve RAM/A/timer, stop timer counting, and clear timer IRQ enable");
    EXPECT(case_name, oddytwo_machine_reset(machine) == ODDYTWO_STATUS_OK,
           "reset must clear the public unsupported-opcode trap");
    EXPECT(case_name,
           oddytwo_machine_run_until(machine, 166u, 1u, &run) == ODDYTWO_STATUS_INVALID_ARGUMENT,
           "warm reset must preserve the absolute guest epoch and reject an earlier target");
    if (oddytwo_machine_run_until(machine, 286u, 256u, &run) != ODDYTWO_STATUS_OK ||
        run.stop_reason != ODDYTWO_STOP_UNSUPPORTED_OPCODE || run.guest_ticks != 118u ||
        run.trap_pc != 0x0424u || run.trap_opcode != 0x06u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "second reset expected unsupported at 0424h after 118 ticks; got stop=%d ticks=%llu trap=%03Xh/%02Xh",
                       (int)run.stop_reason, (unsigned long long)run.guest_ticks,
                       (unsigned)run.trap_pc, (unsigned)run.trap_opcode);
        oddytwo_machine_destroy(machine);
        return 1;
    }
    EXPECT(case_name, read_ram(case_name, machine, ram), "second post-reset RAM observation failed");
    EXPECT(case_name,
           ram[0x20u] == 0x01u && ram[0x21u] == 0x00u && ram[0x22u] == 0x00u &&
               ram[0x23u] == 0x01u && ram[0x24u] == 0x00u,
           "the second reset must preserve RAM/timer and keep the timer IRQ disabled");
    oddytwo_machine_destroy(machine);
    return 0;
}

static int case_counter_overflow(void)
{
    cpu_test_context context;
    oddytwo_cpu cpu;
    prepare_cpu(&context, &cpu);
    cpu.timer = 0xFEu;
    if (!dispatch_at(&context, &cpu, 0x0400u, 0x45u, 0u, 1u)) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "STRT CNT must retire in one cycle");
        return 1;
    }
    static const uint8_t t1_levels[8] = {1u, 1u, 1u, 0u, 1u, 0u, 1u, 0u};
    for (size_t tick = 0u; tick < sizeof(t1_levels) / sizeof(t1_levels[0]); ++tick) {
        context.test_pins[ODDYTWO_CPU_TEST_T1] = t1_levels[tick];
        oddytwo_cpu_charge_tick(&cpu);
        if (tick == 3u && (cpu.timer != 0xFFu || cpu.timer_overflow != 0u)) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "first T1 high-to-low transition at tick 4 must increment FEh to FFh");
            return 1;
        }
        if (tick == 5u && (cpu.timer != 0xFFu || cpu.timer_overflow != 0u)) {
            (void)snprintf(failure_detail, sizeof(failure_detail),
                           "a rising edge and a falling edge too soon after tick 4 must not increment");
            return 1;
        }
    }
    if (cpu.timer != 0x00u || cpu.timer_overflow == 0u || cpu.timer_irq_pending != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "second admitted falling transition at tick 8 must wrap to 00h and set TF only");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x0401u, 0x65u, 0u, 1u)) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "STOP TCNT must retire in one cycle");
        return 1;
    }
    context.test_pins[ODDYTWO_CPU_TEST_T1] = 1u;
    for (unsigned tick = 0u; tick < 4u; ++tick) oddytwo_cpu_charge_tick(&cpu);
    context.test_pins[ODDYTWO_CPU_TEST_T1] = 0u;
    for (unsigned tick = 0u; tick < 4u; ++tick) oddytwo_cpu_charge_tick(&cpu);
    if (cpu.timer != 0x00u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "STOP TCNT must prevent later T1 transitions from counting");
        return 1;
    }
    prepare_cpu(&context, &cpu);
    cpu.timer = 0xFFu;
    cpu.timer_interrupt_enabled = 1u;
    if (!dispatch_at(&context, &cpu, 0x0400u, 0x45u, 0u, 1u)) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "enabled event counter must start");
        return 1;
    }
    for (unsigned tick = 0u; tick < 3u; ++tick) oddytwo_cpu_charge_tick(&cpu);
    context.test_pins[ODDYTWO_CPU_TEST_T1] = 0u;
    oddytwo_cpu_charge_tick(&cpu);
    if (cpu.timer != 0x00u || cpu.timer_overflow == 0u || cpu.timer_irq_pending == 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "enabled counter overflow must set TF and latch the timer/counter request");
        return 1;
    }
    return 0;
}

static int case_timer_prescale(void)
{
    cpu_test_context context;
    oddytwo_cpu cpu;
    prepare_cpu(&context, &cpu);
    cpu.timer = 0xFEu;
    if (!dispatch_at(&context, &cpu, 0x0400u, 0x55u, 0u, 1u)) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "STRT T must retire in one cycle");
        return 1;
    }
    for (unsigned tick = 0u; tick < 31u; ++tick) oddytwo_cpu_charge_tick(&cpu);
    if (cpu.timer != 0xFEu || cpu.timer_prescaler != 31u || cpu.timer_overflow != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "thirty-one charged running cycles after STRT T must not increment FEh");
        return 1;
    }
    oddytwo_cpu_charge_tick(&cpu);
    if (cpu.timer != 0xFFu || cpu.timer_prescaler != 0u || cpu.timer_overflow != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "the thirty-second charged running cycle must increment FEh to FFh");
        return 1;
    }
    for (unsigned tick = 0u; tick < 32u; ++tick) oddytwo_cpu_charge_tick(&cpu);
    if (cpu.timer != 0x00u || cpu.timer_overflow == 0u || cpu.timer_irq_pending != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "the next thirty-two cycles must wrap to 00h and set TF without enabling IRQ");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x0401u, 0x42u, 0u, 1u) || cpu.accumulator != 0x00u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "MOV A,T must read the wrapped timer value");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x0402u, 0x16u, 0x10u, 2u) ||
        cpu.pc != 0x0410u || cpu.timer_overflow != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "JTF must take once and clear TF");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x0404u, 0x16u, 0x20u, 2u) ||
        cpu.pc != 0x0406u || cpu.timer_overflow != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "JTF must fall through after clearing TF");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x0406u, 0x65u, 0u, 1u)) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "STOP TCNT must retire in one cycle");
        return 1;
    }
    for (unsigned tick = 0u; tick < 64u; ++tick) oddytwo_cpu_charge_tick(&cpu);
    if (cpu.timer != 0x00u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "STOP TCNT must prevent later timer increments");
        return 1;
    }
    return 0;
}

static int dispatch_cpu_boundary(oddytwo_cpu *cpu, int expected_retired,
                                 uint8_t expected_cycles)
{
    cpu->instruction_debt = 0u;
    int retired = -1;
    return oddytwo_cpu_dispatch(cpu, &retired) && retired == expected_retired &&
           cpu->instruction_debt == expected_cycles;
}

static unsigned irq_retained_bank_vector(void)
{
    cpu_test_context context;
    oddytwo_cpu cpu;
    prepare_cpu(&context, &cpu);
    cpu.pc = 0x0C32u;
    cpu.psw = 0xA8u;
    cpu.memory_bank = 1u;
    cpu.external_interrupt_enabled = 1u;
    context.test_pins[ODDYTWO_CPU_TEST_INT] = 0u;
    if (!dispatch_cpu_boundary(&cpu, 0, 2u) || cpu.pc != 0x0003u ||
        cpu.memory_bank != 1u || cpu.irq_active == 0u ||
        cpu.ram[0x08u] != 0x32u || cpu.ram[0x09u] != 0xACu) {
        return 1u;
    }

    context.test_pins[ODDYTWO_CPU_TEST_INT] = 1u;
    context.program[0x0003u] = 0x94u;
    context.program[0x0004u] = 0x20u;
    context.program[0x0420u] = 0x83u;
    context.program[0x0005u] = 0x93u;
    context.program[0x0C32u] = 0x04u;
    context.program[0x0C33u] = 0x40u;
    if (!dispatch_cpu_boundary(&cpu, 1, 2u)) return 2u;
    if (cpu.pc != 0x0420u) return 3u;
    if (cpu.memory_bank != 1u) return 4u;
    if (cpu.ram[0x0Au] != 0x05u) return 5u;
    if (cpu.ram[0x0Bu] != 0xA0u) return 6u;
    if ((cpu.psw & 0x07u) != 2u) return 7u;
    if (!dispatch_cpu_boundary(&cpu, 1, 2u) || cpu.pc != 0x0005u ||
        cpu.irq_active == 0u || (cpu.psw & 0x07u) != 1u) return 6u;
    if (!dispatch_cpu_boundary(&cpu, 1, 2u) || cpu.pc != 0x0C32u ||
        cpu.irq_active != 0u || cpu.memory_bank != 1u || cpu.psw != 0xA8u) return 7u;
    if (!dispatch_cpu_boundary(&cpu, 1, 2u) || cpu.pc != 0x0840u) return 8u;
    return 0u;
}

static unsigned irq_select_bank_vector(void)
{
    cpu_test_context context;
    oddytwo_cpu cpu;
    prepare_cpu(&context, &cpu);
    cpu.pc = 0x0C32u;
    cpu.psw = 0xA8u;
    cpu.external_interrupt_enabled = 1u;
    context.test_pins[ODDYTWO_CPU_TEST_INT] = 0u;
    if (!dispatch_cpu_boundary(&cpu, 0, 2u) || cpu.pc != 0x0003u ||
        cpu.memory_bank != 0u || cpu.irq_active == 0u) {
        return 1u;
    }

    context.test_pins[ODDYTWO_CPU_TEST_INT] = 1u;
    context.program[0x0003u] = 0xF5u;
    context.program[0x0004u] = 0x84u;
    context.program[0x0005u] = 0x20u;
    context.program[0x0420u] = 0x93u;
    context.program[0x0C32u] = 0x04u;
    context.program[0x0C33u] = 0x40u;
    if (!dispatch_cpu_boundary(&cpu, 1, 1u) || cpu.pc != 0x0004u ||
        cpu.memory_bank != 1u) return 2u;
    if (!dispatch_cpu_boundary(&cpu, 1, 2u) || cpu.pc != 0x0420u ||
        cpu.memory_bank != 1u) return 3u;
    if (!dispatch_cpu_boundary(&cpu, 1, 2u) || cpu.pc != 0x0C32u ||
        cpu.irq_active != 0u || cpu.memory_bank != 1u) return 4u;
    if (!dispatch_cpu_boundary(&cpu, 1, 2u) || cpu.pc != 0x0840u) return 5u;
    return 0u;
}

static unsigned irq_ret_bank_mask_vector(void)
{
    cpu_test_context context;
    oddytwo_cpu cpu;
    prepare_cpu(&context, &cpu);
    cpu.pc = 0x0C32u;
    cpu.memory_bank = 1u;
    cpu.external_interrupt_enabled = 1u;
    context.test_pins[ODDYTWO_CPU_TEST_INT] = 0u;
    if (!dispatch_cpu_boundary(&cpu, 0, 2u) || cpu.pc != 0x0003u ||
        cpu.memory_bank != 1u || cpu.irq_active == 0u) {
        return 1u;
    }

    context.program[0x0003u] = 0x83u;
    context.program[0x0432u] = 0x00u;
    if (!dispatch_cpu_boundary(&cpu, 1, 2u) || cpu.pc != 0x0432u ||
        cpu.memory_bank != 1u || cpu.irq_active == 0u) return 2u;
    if (!dispatch_cpu_boundary(&cpu, 1, 1u) || cpu.pc != 0x0433u ||
        cpu.irq_active == 0u) return 3u;
    return 0u;
}

static int case_interrupt_priority_lockout(void)
{
    cpu_test_context context;
    oddytwo_cpu cpu;
    prepare_cpu(&context, &cpu);
    cpu.pc = 0x0432u;
    cpu.psw = 0xA8u;
    cpu.external_interrupt_enabled = 1u;
    cpu.timer_interrupt_enabled = 1u;
    cpu.timer_irq_pending = 1u;
    context.test_pins[ODDYTWO_CPU_TEST_INT] = 0u;
    int retired = 1;
    if (!oddytwo_cpu_dispatch(&cpu, &retired) || retired != 0 ||
        cpu.pc != 0x0003u || cpu.instruction_debt != 2u ||
        cpu.irq_active == 0u || cpu.irq_kind != 1u || cpu.timer_irq_pending == 0u ||
        cpu.ram[0x08u] != 0x32u || cpu.ram[0x09u] != 0xA4u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "simultaneous enabled requests must enter external vector 003h and preserve timer request");
        return 1;
    }
    context.test_pins[ODDYTWO_CPU_TEST_INT] = 1u;
    if (!dispatch_at(&context, &cpu, 0x0003u, 0x00u, 0u, 1u) ||
        cpu.pc != 0x0004u || cpu.irq_active == 0u || cpu.timer_irq_pending == 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "an active external service must execute without nesting the pending timer IRQ");
        return 1;
    }
    if (!dispatch_at(&context, &cpu, 0x0004u, 0x93u, 0u, 2u) ||
        cpu.pc != 0x0432u || cpu.psw != 0xA8u || cpu.irq_active != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "RETR must restore saved PC/status and end external service");
        return 1;
    }
    cpu.instruction_debt = 0u;
    if (!oddytwo_cpu_dispatch(&cpu, &retired) || retired != 0 ||
        cpu.pc != 0x0007u || cpu.irq_active == 0u || cpu.irq_kind != 2u ||
        cpu.timer_irq_pending != 0u || cpu.instruction_debt != 2u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "the preserved timer request must enter vector 007h after RETR");
        return 1;
    }

    prepare_cpu(&context, &cpu);
    cpu.pc = 0x0400u;
    cpu.external_interrupt_enabled = 1u;
    context.test_pins[ODDYTWO_CPU_TEST_INT] = 0u;
    retired = 1;
    if (!oddytwo_cpu_dispatch(&cpu, &retired) || retired != 0 || cpu.pc != 0x0003u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "active-low external input must enter vector 003h without retiring an opcode");
        return 1;
    }
    context.test_pins[ODDYTWO_CPU_TEST_INT] = 1u;
    if (!dispatch_at(&context, &cpu, 0x0003u, 0xB8u, 0x22u, 2u) ||
        !dispatch_at(&context, &cpu, 0x0005u, 0x23u, 0xE3u, 2u) ||
        !dispatch_at(&context, &cpu, 0x0007u, 0xA0u, 0u, 1u) ||
        cpu.ram[0x22u] != 0xE3u ||
        !dispatch_at(&context, &cpu, 0x0008u, 0x93u, 0u, 2u) ||
        cpu.pc != 0x0400u || cpu.irq_active != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "external handler must store E3h at RAM[22h] and return with RETR");
        return 1;
    }

    prepare_cpu(&context, &cpu);
    cpu.timer_irq_pending = 1u;
    if (!dispatch_at(&context, &cpu, 0x0400u, 0x00u, 0u, 1u) ||
        cpu.pc != 0x0401u || cpu.timer_irq_pending == 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "a masked timer request must not divert the current opcode or be lost");
        return 1;
    }
    context.program[0x0401u] = 0x35u;
    if (!dispatch_at(&context, &cpu, 0x0401u, 0x35u, 0u, 1u) || cpu.timer_irq_pending != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "DIS TCNTI must clear a masked pending timer request");
        return 1;
    }

    prepare_cpu(&context, &cpu);
    cpu.pc = 0x0440u;
    cpu.external_interrupt_enabled = 1u;
    context.test_pins[ODDYTWO_CPU_TEST_INT] = 0u;
    retired = 0;
    if (!oddytwo_cpu_dispatch(&cpu, &retired) || retired != 0 || cpu.pc != 0x0003u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "external low level must enter vector 003h when enabled");
        return 1;
    }
    context.test_pins[ODDYTWO_CPU_TEST_INT] = 1u;
    if (!dispatch_at(&context, &cpu, 0x0003u, 0x83u, 0u, 2u) ||
        cpu.irq_active == 0u || cpu.pc != 0x0440u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "RET must restore PC without ending interrupt lockout");
        return 1;
    }
    context.test_pins[ODDYTWO_CPU_TEST_INT] = 0u;
    if (!dispatch_at(&context, &cpu, 0x0440u, 0x00u, 0u, 1u) ||
        cpu.pc != 0x0441u || cpu.irq_active == 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail), "RET must leave further interrupt service locked out");
        return 1;
    }

    unsigned retained_stage = irq_retained_bank_vector();
    unsigned select_stage = irq_select_bank_vector();
    unsigned ret_stage = irq_ret_bank_mask_vector();
    unsigned bank_failures = 0u;
    if (retained_stage != 0u) bank_failures |= 1u;
    if (select_stage != 0u) bank_failures |= 2u;
    if (ret_stage != 0u) bank_failures |= 4u;
    if (bank_failures != 0u) {
        (void)snprintf(failure_detail, sizeof(failure_detail),
                       "IRQ program-bank vectors failed (mask %u, stages %u/%u/%u): latch/RETR, in-handler SEL MB, RET masking",
                       bank_failures, retained_stage, select_stage, ret_stage);
        return 1;
    }
    return 0;
}

static const struct cpu_case {
    const char *name;
    int (*run)(void);
} cases[] = {
    {"cpu_arithmetic_ram", case_cpu_arithmetic_ram},
    {"cpu_register_banks", case_cpu_register_banks},
    {"cpu_register_stack_psw", case_cpu_register_stack_psw},
    {"cpu_memory_ports", case_cpu_memory_ports},
    {"cpu_movx_external_data", case_cpu_movx_external_data},
    {"cpu_page_bank", case_cpu_page_bank},
    {"cpu_da_a_vectors", case_cpu_da_a_vectors},
    {"cpu_opcode_coverage", case_cpu_opcode_coverage},
    {"cpu_unsupported_repeat", case_cpu_unsupported_repeat},
    {"interrupt_entry_return", case_interrupt_entry_return},
    {"cpu_partition_boundaries", case_cpu_partition_boundaries},
    {"cpu_warm_reset", case_cpu_warm_reset},
    {"counter_overflow", case_counter_overflow},
    {"timer_prescale", case_timer_prescale},
    {"interrupt_priority_lockout", case_interrupt_priority_lockout}
};

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--list-cases") == 0) {
        for (size_t index = 0u; index < sizeof(cases) / sizeof(cases[0]); ++index) {
            puts(cases[index].name);
        }
        return 0;
    }
    if (argc != 2) {
        fprintf(stderr, "expected one named CPU case or --list-cases\n");
        return 2;
    }
    for (size_t index = 0u; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        if (strcmp(argv[1], cases[index].name) == 0) {
            (void)snprintf(failure_detail, sizeof(failure_detail), "assertion failed");
            puts("1..1");
            int result = cases[index].run();
            printf("%s 1 - %s\n", result == 0 ? "ok" : "not ok", cases[index].name);
            if (result != 0) printf("# %s\n", failure_detail);
            return result;
        }
    }
    fprintf(stderr, "unknown named CPU case: %s\n", argv[1]);
    return 2;
}
