#ifndef ODDYTWO_MACHINE_INTERNAL_H
#define ODDYTWO_MACHINE_INTERNAL_H

#include "cpu8048.h"
#include "vdc8244.h"

enum {
    ODDYTWO_EXTERNAL_RAM_BYTES = 128,
    ODDYTWO_WATCH_PCS = 8
};

typedef struct oddytwo_owned_routes {
    uint8_t shim[ODDYTWO_SHIM_BYTES];
    uint8_t cartridge[ODDYTWO_CARTRIDGE_BYTES];
    uint8_t character_table[ODDYTWO_CHARACTER_BYTES];
    oddytwo_identity identity;
    oddytwo_character_identity character_identity;
} oddytwo_owned_routes;

struct oddytwo_machine {
    oddytwo_owned_routes routes;
    oddytwo_cpu cpu;
    uint64_t guest_ticks;
    uint8_t external_ram[ODDYTWO_EXTERNAL_RAM_BYTES];
    oddytwo_vdc vdc;
#ifdef ODDYTWO_TESTING
    /* Testing-only per-instruction PC watchpoints for the census harness.
       Placed before held_input; the block changes the padding after
       held_input, so the measured testing input-storage total is 6,175 bytes
       (not 6,174). The installed struct layout is unchanged because this
       block is guarded by ODDYTWO_TESTING. */
    uint16_t watch_pcs[ODDYTWO_WATCH_PCS];
    uint64_t watch_first_ticks[ODDYTWO_WATCH_PCS];
    uint8_t watch_accumulators[ODDYTWO_WATCH_PCS];
    uint8_t watch_hits[ODDYTWO_WATCH_PCS];
    uint8_t watch_count;
#endif
    oddytwo_input_state held_input;
    oddytwo_input_event input_queue[ODDYTWO_INPUT_QUEUE_CAPACITY];
    size_t input_head;
    size_t input_count;
};

int oddytwo_input_state_is_valid(const oddytwo_input_state *state);

#endif
