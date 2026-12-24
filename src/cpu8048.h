#ifndef ODDYTWO_CPU8048_H
#define ODDYTWO_CPU8048_H

#include <stdint.h>

enum {
    ODDYTWO_CPU_RAM_BYTES = 64,
    ODDYTWO_CPU_ADDRESS_MASK = 0x0FFF,
    ODDYTWO_CPU_TIMER_PRESCALE = 32
};

typedef enum oddytwo_cpu_test_pin {
    ODDYTWO_CPU_TEST_T0 = 0,
    ODDYTWO_CPU_TEST_T1,
    ODDYTWO_CPU_TEST_INT
} oddytwo_cpu_test_pin;

typedef struct oddytwo_cpu_bus {
    uint8_t (*read_program)(void *context, uint16_t address);
    uint8_t (*read_bus)(void *context);
    void (*write_bus)(void *context, uint8_t value);
    uint8_t (*read_port_pins)(void *context, uint8_t port);
    void (*write_port)(void *context, uint8_t port, uint8_t value);
    uint8_t (*read_test_pin)(void *context, oddytwo_cpu_test_pin pin);
    uint8_t (*read_external_data)(void *context, uint8_t address);
    void (*write_external_data)(void *context, uint8_t address, uint8_t value);
} oddytwo_cpu_bus;

typedef struct oddytwo_cpu {
    oddytwo_cpu_bus bus;
    void *bus_context;

    uint8_t ram[ODDYTWO_CPU_RAM_BYTES];
    uint8_t accumulator;
    uint8_t psw;
    uint8_t flag1;
    uint8_t memory_bank;
    uint8_t p1_latch;
    uint8_t p2_latch;
    uint8_t bus_latch;

    uint8_t timer;
    uint8_t timer_prescaler;
    uint8_t counter_ticks_since_edge;
    uint8_t timer_running;
    uint8_t counter_running;
    uint8_t t1_previous;
    uint8_t timer_overflow;
    uint8_t timer_irq_pending;
    uint8_t external_interrupt_enabled;
    uint8_t timer_interrupt_enabled;
    uint8_t irq_active;
    uint8_t irq_kind;

    uint8_t instruction_debt;
    uint16_t pc;
    uint8_t trap_latched;
    uint16_t trap_pc;
    uint8_t trap_opcode;
} oddytwo_cpu;

void oddytwo_cpu_init(oddytwo_cpu *cpu, const oddytwo_cpu_bus *bus, void *context);
void oddytwo_cpu_warm_reset(oddytwo_cpu *cpu);
int oddytwo_cpu_dispatch(oddytwo_cpu *cpu, int *retired);
int oddytwo_cpu_opcode_supported(uint8_t opcode);
void oddytwo_cpu_charge_tick(oddytwo_cpu *cpu);

#endif
