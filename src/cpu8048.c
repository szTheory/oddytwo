#include "cpu8048.h"

#include <string.h>

enum {
    PSW_CARRY = 0x80,
    PSW_AUXILIARY_CARRY = 0x40,
    PSW_FLAG0 = 0x20,
    PSW_REGISTER_BANK = 0x10,
    PSW_FIXED = 0x08,
    PSW_STACK_POINTER = 0x07,
    PSW_UPPER = 0xF0,
    FLAG_MASK = 0xF8
};

static uint8_t cpu_read_program(const oddytwo_cpu *cpu, uint16_t address)
{
    address &= ODDYTWO_CPU_ADDRESS_MASK;
    if (cpu->bus.read_program == NULL) return 0xFFu;
    return cpu->bus.read_program(cpu->bus_context, address);
}

static uint16_t cpu_next_address(uint16_t address, uint16_t amount)
{
    return (uint16_t)((address & 0x0800u) |
                      ((address + amount) & 0x07FFu));
}

static uint8_t *cpu_register(oddytwo_cpu *cpu, uint8_t index)
{
    uint8_t base = (cpu->psw & PSW_REGISTER_BANK) != 0u ? 24u : 0u;
    return &cpu->ram[(size_t)base + (size_t)(index & 7u)];
}

static uint8_t *cpu_indirect(oddytwo_cpu *cpu, uint8_t index)
{
    uint8_t address = (uint8_t)(*cpu_register(cpu, index) & 0x3Fu);
    return &cpu->ram[address];
}

static void cpu_set_flag(oddytwo_cpu *cpu, uint8_t mask, int enabled)
{
    if (enabled) cpu->psw |= mask;
    else cpu->psw &= (uint8_t)~mask;
    cpu->psw |= PSW_FIXED;
}

static void cpu_set_accumulator_flags(oddytwo_cpu *cpu, uint8_t result,
                                      uint8_t operand, uint8_t carry_in,
                                      int carry_enabled)
{
    unsigned sum = (unsigned)cpu->accumulator + (unsigned)operand + (unsigned)carry_in;
    int auxiliary = ((unsigned)(cpu->accumulator & 0x0Fu) +
                     (unsigned)(operand & 0x0Fu) + (unsigned)carry_in) > 0x0Fu;
    cpu->accumulator = result;
    cpu_set_flag(cpu, PSW_CARRY, carry_enabled && sum > 0xFFu);
    cpu_set_flag(cpu, PSW_AUXILIARY_CARRY, auxiliary);
}

static void cpu_add(oddytwo_cpu *cpu, uint8_t operand, int with_carry)
{
    uint8_t carry_in = with_carry && (cpu->psw & PSW_CARRY) != 0u ? 1u : 0u;
    unsigned sum = (unsigned)cpu->accumulator + (unsigned)operand + (unsigned)carry_in;
    cpu_set_accumulator_flags(cpu, (uint8_t)sum, operand, carry_in, 1);
}

static uint8_t cpu_read_test_pin(const oddytwo_cpu *cpu, oddytwo_cpu_test_pin pin)
{
    if (cpu->bus.read_test_pin == NULL) return 1u;
    return (uint8_t)(cpu->bus.read_test_pin(cpu->bus_context, pin) != 0u);
}

static void cpu_push(oddytwo_cpu *cpu, uint16_t return_pc)
{
    uint8_t stack_pointer = (uint8_t)(cpu->psw & PSW_STACK_POINTER);
    uint8_t stack_index = (uint8_t)(8u + 2u * stack_pointer);
    cpu->ram[stack_index] = (uint8_t)return_pc;
    cpu->ram[(uint8_t)(stack_index + 1u)] =
        (uint8_t)((cpu->psw & PSW_UPPER) | ((return_pc >> 8u) & 0x0Fu));
    cpu->psw = (uint8_t)((cpu->psw & (uint8_t)~PSW_STACK_POINTER) |
                         ((stack_pointer + 1u) & PSW_STACK_POINTER) | PSW_FIXED);
}

static uint16_t cpu_pop(oddytwo_cpu *cpu, int restore_status)
{
    uint8_t stack_pointer = (uint8_t)(((cpu->psw & PSW_STACK_POINTER) - 1u) & 7u);
    uint8_t stack_index = (uint8_t)(8u + 2u * stack_pointer);
    uint8_t saved_high = cpu->ram[(uint8_t)(stack_index + 1u)];
    uint16_t return_pc = (uint16_t)(((uint16_t)(saved_high & 0x0Fu) << 8u) |
                                    cpu->ram[stack_index]);
    uint8_t status = restore_status != 0 ? (uint8_t)(saved_high & PSW_UPPER)
                                         : (uint8_t)(cpu->psw & PSW_UPPER);
    cpu->psw = (uint8_t)(status | stack_pointer | PSW_FIXED);
    return return_pc;
}

static void cpu_write_bus_latch(oddytwo_cpu *cpu, uint8_t value)
{
    cpu->bus_latch = value;
    if (cpu->bus.write_bus != NULL) cpu->bus.write_bus(cpu->bus_context, value);
}

static void cpu_write_port_latch(oddytwo_cpu *cpu, uint8_t port, uint8_t value)
{
    if (port == 1u) cpu->p1_latch = value;
    else cpu->p2_latch = value;
    if (cpu->bus.write_port != NULL) cpu->bus.write_port(cpu->bus_context, port, value);
}

static uint8_t cpu_read_port(const oddytwo_cpu *cpu, uint8_t port)
{
    uint8_t latch = port == 1u ? cpu->p1_latch : cpu->p2_latch;
    uint8_t pins = cpu->bus.read_port_pins != NULL
                       ? cpu->bus.read_port_pins(cpu->bus_context, port)
                       : 0xFFu;
    return (uint8_t)(latch & pins);
}

static void cpu_conditional_jump(oddytwo_cpu *cpu, uint8_t operand,
                                 uint16_t pc_after_opcode, int take)
{
    cpu->pc = take != 0
                  ? (uint16_t)((pc_after_opcode & 0x0F00u) | operand)
                  : cpu_next_address(cpu->pc, 2u);
}

void oddytwo_cpu_warm_reset(oddytwo_cpu *cpu)
{
    if (cpu == NULL) return;
    cpu->pc = 0u;
    cpu->psw = PSW_FIXED;
    cpu->flag1 = 0u;
    cpu->memory_bank = 0u;
    cpu->timer_prescaler = 0u;
    cpu->counter_ticks_since_edge = 0u;
    cpu->timer_running = 0u;
    cpu->counter_running = 0u;
    cpu->timer_overflow = 0u;
    cpu->timer_irq_pending = 0u;
    cpu->external_interrupt_enabled = 0u;
    cpu->timer_interrupt_enabled = 0u;
    cpu->irq_active = 0u;
    cpu->irq_kind = 0u;
    cpu->p1_latch = 0xFFu;
    cpu->p2_latch = 0xFFu;
    cpu->bus_latch = 0xFFu;
    cpu->instruction_debt = 0u;
    cpu->trap_latched = 0u;
    cpu->trap_pc = 0u;
    cpu->trap_opcode = 0u;
    cpu->t1_previous = cpu_read_test_pin(cpu, ODDYTWO_CPU_TEST_T1);
    if (cpu->bus.write_port != NULL) {
        cpu->bus.write_port(cpu->bus_context, 1u, cpu->p1_latch);
        cpu->bus.write_port(cpu->bus_context, 2u, cpu->p2_latch);
    }
    if (cpu->bus.write_bus != NULL) cpu->bus.write_bus(cpu->bus_context, cpu->bus_latch);
}

void oddytwo_cpu_init(oddytwo_cpu *cpu, const oddytwo_cpu_bus *bus, void *context)
{
    if (cpu == NULL) return;
    memset(cpu, 0, sizeof(*cpu));
    if (bus != NULL) cpu->bus = *bus;
    cpu->bus_context = context;
    oddytwo_cpu_warm_reset(cpu);
    cpu->accumulator = 0u;
    cpu->timer = 0u;
}

static int cpu_dispatch_supported(oddytwo_cpu *cpu, uint8_t opcode, uint8_t *cycles)
{
    uint8_t index = (uint8_t)(opcode & 7u);
    uint16_t pc_after_opcode = cpu_next_address(cpu->pc, 1u);
    uint8_t operand;

    if ((opcode & 0xF8u) == 0xB8u) {
        *cpu_register(cpu, index) = cpu_read_program(cpu, cpu_next_address(cpu->pc, 1u));
        cpu->pc = cpu_next_address(cpu->pc, 2u);
        *cycles = 2u;
        return 1;
    }
    if (opcode == 0xB0u || opcode == 0xB1u) {
        *cpu_indirect(cpu, index) = cpu_read_program(cpu, cpu_next_address(cpu->pc, 1u));
        cpu->pc = cpu_next_address(cpu->pc, 2u);
        *cycles = 2u;
        return 1;
    }
    if ((opcode & 0xF8u) == 0xA8u) {
        *cpu_register(cpu, index) = cpu->accumulator;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if (opcode == 0xA0u || opcode == 0xA1u) {
        *cpu_indirect(cpu, index) = cpu->accumulator;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if ((opcode & 0xF8u) == 0xF8u) {
        cpu->accumulator = *cpu_register(cpu, index);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if (opcode == 0xF0u || opcode == 0xF1u) {
        cpu->accumulator = *cpu_indirect(cpu, index);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if ((opcode & 0xF8u) == 0x28u) {
        uint8_t *reg = cpu_register(cpu, index);
        operand = *reg;
        *reg = cpu->accumulator;
        cpu->accumulator = operand;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if (opcode == 0x20u || opcode == 0x21u) {
        uint8_t *value = cpu_indirect(cpu, index);
        operand = *value;
        *value = cpu->accumulator;
        cpu->accumulator = operand;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if (opcode == 0x30u || opcode == 0x31u) {
        uint8_t *value = cpu_indirect(cpu, index);
        operand = *value;
        *value = (uint8_t)((*value & 0xF0u) | (cpu->accumulator & 0x0Fu));
        cpu->accumulator = (uint8_t)((cpu->accumulator & 0xF0u) | (operand & 0x0Fu));
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if (opcode == 0x17u) {
        ++cpu->accumulator;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if ((opcode & 0xF8u) == 0x18u) {
        ++(*cpu_register(cpu, index));
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if (opcode == 0x10u || opcode == 0x11u) {
        ++(*cpu_indirect(cpu, index));
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if (opcode == 0x07u) {
        --cpu->accumulator;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if ((opcode & 0xF8u) == 0xC8u) {
        --(*cpu_register(cpu, index));
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if ((opcode & 0xF8u) == 0x68u || (opcode & 0xF8u) == 0x78u ||
        (opcode & 0xF8u) == 0x48u || (opcode & 0xF8u) == 0x58u ||
        (opcode & 0xF8u) == 0xD8u) {
        if ((opcode & 0xF8u) == 0x68u) {
            cpu_add(cpu, *cpu_register(cpu, index), 0);
        } else if ((opcode & 0xF8u) == 0x78u) {
            cpu_add(cpu, *cpu_register(cpu, index), 1);
        } else if ((opcode & 0xF8u) == 0x48u) {
            cpu->accumulator |= *cpu_register(cpu, index);
        } else if ((opcode & 0xF8u) == 0x58u) {
            cpu->accumulator &= *cpu_register(cpu, index);
        } else {
            cpu->accumulator ^= *cpu_register(cpu, index);
        }
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if (opcode == 0x60u || opcode == 0x61u || opcode == 0x70u || opcode == 0x71u ||
        opcode == 0x40u || opcode == 0x41u || opcode == 0x50u || opcode == 0x51u ||
        opcode == 0xD0u || opcode == 0xD1u) {
        operand = *cpu_indirect(cpu, index);
        switch (opcode & 0xF0u) {
        case 0x60u: cpu_add(cpu, operand, 0); break;
        case 0x70u: cpu_add(cpu, operand, 1); break;
        case 0x40u: cpu->accumulator |= operand; break;
        case 0x50u: cpu->accumulator &= operand; break;
        default: cpu->accumulator ^= operand; break;
        }
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    if ((opcode & 0x1Fu) == 0x04u || (opcode & 0x1Fu) == 0x14u) {
        uint16_t return_pc = cpu_next_address(cpu->pc, 2u);
        uint16_t bank = cpu->irq_active != 0u
                            ? 0u
                            : (cpu->memory_bank != 0u ? 0x0800u : 0u);
        uint16_t page = (uint16_t)(((uint16_t)(opcode & 0xE0u)) << 3u);
        operand = cpu_read_program(cpu, cpu_next_address(cpu->pc, 1u));
        if ((opcode & 0x1Fu) == 0x14u) cpu_push(cpu, return_pc);
        cpu->pc = (uint16_t)(bank | page | operand);
        *cycles = 2u;
        return 1;
    }
    switch (opcode) {
    case 0x00u:
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x23u:
        cpu->accumulator = cpu_read_program(cpu, cpu_next_address(cpu->pc, 1u));
        cpu->pc = cpu_next_address(cpu->pc, 2u);
        *cycles = 2u;
        return 1;
    case 0x02u:
        cpu_write_bus_latch(cpu, cpu->accumulator);
        cpu->pc = pc_after_opcode;
        *cycles = 2u;
        return 1;
    case 0x08u:
        cpu->accumulator = cpu->bus.read_bus != NULL
                               ? cpu->bus.read_bus(cpu->bus_context)
                               : 0xFFu;
        cpu->pc = pc_after_opcode;
        *cycles = 2u;
        return 1;
    case 0x80u:
    case 0x81u:
        cpu->accumulator = cpu->bus.read_external_data != NULL
                               ? cpu->bus.read_external_data(cpu->bus_context,
                                                             *cpu_register(cpu, index))
                               : 0xFFu;
        cpu_write_bus_latch(cpu, 0xFFu);
        cpu->pc = pc_after_opcode;
        *cycles = 2u;
        return 1;
    case 0x90u:
    case 0x91u:
        if (cpu->bus.write_external_data != NULL) {
            cpu->bus.write_external_data(cpu->bus_context,
                                         *cpu_register(cpu, index),
                                         cpu->accumulator);
        }
        cpu_write_bus_latch(cpu, 0xFFu);
        cpu->pc = pc_after_opcode;
        *cycles = 2u;
        return 1;
    case 0x09u:
    case 0x0Au:
        cpu->accumulator = cpu_read_port(cpu, opcode == 0x09u ? 1u : 2u);
        cpu->pc = pc_after_opcode;
        *cycles = 2u;
        return 1;
    case 0x39u:
    case 0x3Au:
        cpu_write_port_latch(cpu, opcode == 0x39u ? 1u : 2u,
                             cpu->accumulator);
        cpu->pc = pc_after_opcode;
        *cycles = 2u;
        return 1;
    case 0x88u: case 0x89u: case 0x8Au:
    case 0x98u: case 0x99u: case 0x9Au:
        operand = cpu_read_program(cpu, pc_after_opcode);
        if (opcode == 0x88u || opcode == 0x98u) {
            uint8_t value = opcode == 0x88u
                                ? (uint8_t)(cpu->bus_latch | operand)
                                : (uint8_t)(cpu->bus_latch & operand);
            cpu_write_bus_latch(cpu, value);
        } else {
            uint8_t port = (opcode == 0x89u || opcode == 0x99u) ? 1u : 2u;
            uint8_t latch = port == 1u ? cpu->p1_latch : cpu->p2_latch;
            uint8_t value = opcode == 0x89u || opcode == 0x8Au
                                ? (uint8_t)(latch | operand)
                                : (uint8_t)(latch & operand);
            cpu_write_port_latch(cpu, port, value);
        }
        cpu->pc = cpu_next_address(cpu->pc, 2u);
        *cycles = 2u;
        return 1;
    case 0x42u:
        cpu->accumulator = cpu->timer;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x62u:
        cpu->timer = cpu->accumulator;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x45u:
        cpu->timer_running = 0u;
        cpu->counter_running = 1u;
        cpu->counter_ticks_since_edge = 3u;
        cpu->t1_previous = cpu_read_test_pin(cpu, ODDYTWO_CPU_TEST_T1);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x55u:
        cpu->counter_running = 0u;
        cpu->timer_running = 1u;
        cpu->timer_prescaler = 0u;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x65u:
        cpu->timer_running = 0u;
        cpu->counter_running = 0u;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x25u:
        cpu->timer_interrupt_enabled = 1u;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x35u:
        cpu->timer_interrupt_enabled = 0u;
        cpu->timer_irq_pending = 0u;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x05u:
        cpu->external_interrupt_enabled = 1u;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x15u:
        cpu->external_interrupt_enabled = 0u;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0xF6u: {
        operand = cpu_read_program(cpu, pc_after_opcode);
        cpu_conditional_jump(cpu, operand, pc_after_opcode,
                             (cpu->psw & PSW_CARRY) != 0u);
        *cycles = 2u;
        return 1;
    }
    case 0xC6u: case 0x96u: case 0xE6u: case 0x16u:
    case 0x26u: case 0x36u: case 0x46u: case 0x56u:
    case 0x76u: case 0xB6u: case 0x86u: {
        int take = 0;
        operand = cpu_read_program(cpu, pc_after_opcode);
        switch (opcode) {
        case 0xC6u: take = cpu->accumulator == 0u; break;
        case 0x96u: take = cpu->accumulator != 0u; break;
        case 0xE6u: take = (cpu->psw & PSW_CARRY) == 0u; break;
        case 0x16u:
            take = cpu->timer_overflow != 0u;
            cpu->timer_overflow = 0u;
            break;
        case 0x26u: take = cpu_read_test_pin(cpu, ODDYTWO_CPU_TEST_T0) == 0u; break;
        case 0x36u: take = cpu_read_test_pin(cpu, ODDYTWO_CPU_TEST_T0) != 0u; break;
        case 0x46u: take = cpu_read_test_pin(cpu, ODDYTWO_CPU_TEST_T1) == 0u; break;
        case 0x56u: take = cpu_read_test_pin(cpu, ODDYTWO_CPU_TEST_T1) != 0u; break;
        case 0x76u: take = cpu->flag1 != 0u; break;
        case 0xB6u: take = (cpu->psw & PSW_FLAG0) != 0u; break;
        case 0x86u: take = cpu_read_test_pin(cpu, ODDYTWO_CPU_TEST_INT) == 0u; break;
        default: break;
        }
        cpu_conditional_jump(cpu, operand, pc_after_opcode, take);
        *cycles = 2u;
        return 1;
    }
    case 0x12u: case 0x32u: case 0x52u: case 0x72u:
    case 0x92u: case 0xB2u: case 0xD2u: case 0xF2u:
        operand = cpu_read_program(cpu, pc_after_opcode);
        cpu_conditional_jump(cpu, operand, pc_after_opcode,
                             (cpu->accumulator & (uint8_t)(1u << ((opcode >> 5u) & 7u))) != 0u);
        *cycles = 2u;
        return 1;
    case 0x83u:
    case 0x93u:
        cpu->pc = cpu_pop(cpu, opcode == 0x93u);
        if (opcode == 0x83u && cpu->irq_active != 0u) {
            cpu->pc &= 0x07FFu;
        }
        if (opcode == 0x93u) {
            cpu->irq_active = 0u;
            cpu->irq_kind = 0u;
        }
        *cycles = 2u;
        return 1;
    case 0xA3u:
        cpu->accumulator = cpu_read_program(
            cpu, (uint16_t)((pc_after_opcode & 0x0F00u) | cpu->accumulator));
        cpu->pc = pc_after_opcode;
        *cycles = 2u;
        return 1;
    case 0xE3u:
        cpu->accumulator = cpu_read_program(cpu, (uint16_t)(0x0300u | cpu->accumulator));
        cpu->pc = pc_after_opcode;
        *cycles = 2u;
        return 1;
    case 0xB3u:
        cpu->pc = (uint16_t)((pc_after_opcode & 0x0F00u) |
                             cpu_read_program(cpu, (uint16_t)((pc_after_opcode & 0x0F00u) |
                                                              cpu->accumulator)));
        *cycles = 2u;
        return 1;
    case 0xE5u:
    case 0xF5u:
        cpu->memory_bank = opcode == 0xF5u ? 1u : 0u;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0xE8u: case 0xE9u: case 0xEAu: case 0xEBu:
    case 0xECu: case 0xEDu: case 0xEEu: case 0xEFu: {
        uint8_t *reg = cpu_register(cpu, index);
        --(*reg);
        operand = cpu_read_program(cpu, pc_after_opcode);
        cpu_conditional_jump(cpu, operand, pc_after_opcode, *reg != 0u);
        *cycles = 2u;
        return 1;
    }
    case 0x03u:
    case 0x13u:
    case 0x43u:
    case 0x53u:
    case 0xD3u:
        operand = cpu_read_program(cpu, cpu_next_address(cpu->pc, 1u));
        if (opcode == 0x03u) cpu_add(cpu, operand, 0);
        else if (opcode == 0x13u) cpu_add(cpu, operand, 1);
        else if (opcode == 0x43u) cpu->accumulator |= operand;
        else if (opcode == 0x53u) cpu->accumulator &= operand;
        else cpu->accumulator ^= operand;
        cpu->pc = cpu_next_address(cpu->pc, 2u);
        *cycles = 2u;
        return 1;
    case 0x27u:
        cpu->accumulator = 0u;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x37u:
        cpu->accumulator = (uint8_t)~cpu->accumulator;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x97u:
        cpu_set_flag(cpu, PSW_CARRY, 0);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0xA7u:
        cpu_set_flag(cpu, PSW_CARRY, (cpu->psw & PSW_CARRY) == 0u);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x47u:
        cpu->accumulator = (uint8_t)((cpu->accumulator << 4u) | (cpu->accumulator >> 4u));
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x57u: {
        uint8_t adjusted = cpu->accumulator;
        int carry = (cpu->psw & PSW_CARRY) != 0u;
        if ((adjusted & 0x0Fu) > 9u || (cpu->psw & PSW_AUXILIARY_CARRY) != 0u) {
            unsigned sum = (unsigned)adjusted + 0x06u;
            adjusted = (uint8_t)sum;
            if (sum > 0xFFu) carry = 1;
        }
        if ((adjusted >> 4u) > 9u || carry) {
            unsigned sum = (unsigned)adjusted + 0x60u;
            adjusted = (uint8_t)sum;
            if (sum > 0xFFu) carry = 1;
        }
        cpu->accumulator = adjusted;
        cpu_set_flag(cpu, PSW_CARRY, carry);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    case 0x67u: {
        uint8_t old = cpu->accumulator;
        uint8_t carry_in = (cpu->psw & PSW_CARRY) != 0u ? 0x80u : 0u;
        cpu->accumulator = (uint8_t)((old >> 1u) | carry_in);
        cpu_set_flag(cpu, PSW_CARRY, (old & 1u) != 0u);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    case 0x77u:
        cpu->accumulator = (uint8_t)((cpu->accumulator >> 1u) | (cpu->accumulator << 7u));
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0xE7u:
        cpu->accumulator = (uint8_t)((cpu->accumulator << 1u) | (cpu->accumulator >> 7u));
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0xF7u: {
        uint8_t old = cpu->accumulator;
        uint8_t carry_in = (cpu->psw & PSW_CARRY) != 0u ? 1u : 0u;
        cpu->accumulator = (uint8_t)((old << 1u) | carry_in);
        cpu_set_flag(cpu, PSW_CARRY, (old & 0x80u) != 0u);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    }
    case 0xC5u:
        cpu_set_flag(cpu, PSW_REGISTER_BANK, 0);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0xD5u:
        cpu_set_flag(cpu, PSW_REGISTER_BANK, 1);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0xC7u:
        cpu->accumulator = (uint8_t)(cpu->psw | PSW_FIXED);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0xD7u:
        cpu->psw = (uint8_t)((cpu->accumulator & (uint8_t)~PSW_FIXED) | PSW_FIXED);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x85u:
        cpu_set_flag(cpu, PSW_FLAG0, 0);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0x95u:
        cpu_set_flag(cpu, PSW_FLAG0, (cpu->psw & PSW_FLAG0) == 0u);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0xA5u:
        cpu->flag1 = 0u;
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    case 0xB5u:
        cpu->flag1 = (uint8_t)(cpu->flag1 == 0u);
        cpu->pc = pc_after_opcode;
        *cycles = 1u;
        return 1;
    default:
        return 0;
    }
}

int oddytwo_cpu_opcode_supported(uint8_t opcode)
{
    /* Use the actual decoder with no connected bus or live machine. */
    oddytwo_cpu probe = {0};
    uint8_t cycles = 0;
    return cpu_dispatch_supported(&probe, opcode, &cycles);
}

int oddytwo_cpu_dispatch(oddytwo_cpu *cpu, int *retired)
{
    if (retired != NULL) *retired = 0;
    if (cpu == NULL || cpu->trap_latched != 0u) return 0;

    if (cpu->irq_active == 0u) {
        int external_request = cpu->external_interrupt_enabled != 0u &&
                              cpu_read_test_pin(cpu, ODDYTWO_CPU_TEST_INT) == 0u;
        int timer_request = cpu->timer_interrupt_enabled != 0u &&
                            cpu->timer_irq_pending != 0u;
        if (external_request || timer_request) {
            uint8_t selected_kind = external_request ? 1u : 2u;
            cpu_push(cpu, cpu->pc);
            cpu->pc = selected_kind == 1u ? 0x0003u : 0x0007u;
            cpu->irq_active = 1u;
            cpu->irq_kind = selected_kind;
            if (selected_kind == 2u) cpu->timer_irq_pending = 0u;
            cpu->instruction_debt = 2u;
            return 1;
        }
    }

    uint8_t opcode = cpu_read_program(cpu, cpu->pc);
    uint8_t cycles = 0u;
    if (!cpu_dispatch_supported(cpu, opcode, &cycles)) {
        cpu->trap_latched = 1u;
        cpu->trap_pc = cpu->pc;
        cpu->trap_opcode = opcode;
        return 0;
    }
    cpu->instruction_debt = cycles;
    if (retired != NULL) *retired = 1;
    return 1;
}

void oddytwo_cpu_charge_tick(oddytwo_cpu *cpu)
{
    if (cpu == NULL) return;
    if (cpu->timer_running != 0u) {
        ++cpu->timer_prescaler;
        if (cpu->timer_prescaler >= ODDYTWO_CPU_TIMER_PRESCALE) {
            cpu->timer_prescaler = 0u;
            ++cpu->timer;
            if (cpu->timer == 0u) {
                cpu->timer_overflow = 1u;
                if (cpu->timer_interrupt_enabled != 0u) cpu->timer_irq_pending = 1u;
            }
        }
    }
    if (cpu->counter_running != 0u) {
        uint8_t t1 = cpu_read_test_pin(cpu, ODDYTWO_CPU_TEST_T1);
        if (cpu->counter_ticks_since_edge < 3u) ++cpu->counter_ticks_since_edge;
        if (cpu->t1_previous != 0u && t1 == 0u && cpu->counter_ticks_since_edge >= 3u) {
            cpu->counter_ticks_since_edge = 0u;
            ++cpu->timer;
            if (cpu->timer == 0u) {
                cpu->timer_overflow = 1u;
                if (cpu->timer_interrupt_enabled != 0u) cpu->timer_irq_pending = 1u;
            }
        }
        cpu->t1_previous = t1;
    }
}
