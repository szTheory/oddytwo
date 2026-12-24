#include "sha256.h"

#include <string.h>

enum {
    ODDYTWO_SHA256_BLOCK_BYTES = 64,
    ODDYTWO_SHA256_DIGEST_BYTES = 32
};

_Static_assert(ODDYTWO_SHA256_BLOCK_BYTES == 64,
               "SHA-256 compresses 64-byte blocks");
_Static_assert(ODDYTWO_SHA256_DIGEST_BYTES == 32,
               "SHA-256 emits a 32-byte digest");

static const uint32_t sha256_round_constants[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static uint32_t rotate_right(uint32_t value, unsigned count)
{
    return (value >> count) | (value << (32u - count));
}

static void sha256_compress(uint32_t state[8], const uint8_t block[64])
{
    uint32_t words[64];
    for (size_t index = 0u; index < 16u; ++index) {
        words[index] = ((uint32_t)block[index * 4u] << 24u) |
                       ((uint32_t)block[index * 4u + 1u] << 16u) |
                       ((uint32_t)block[index * 4u + 2u] << 8u) |
                       (uint32_t)block[index * 4u + 3u];
    }
    for (size_t index = 16u; index < 64u; ++index) {
        uint32_t s0 = rotate_right(words[index - 15u], 7u) ^
                      rotate_right(words[index - 15u], 18u) ^
                      (words[index - 15u] >> 3u);
        uint32_t s1 = rotate_right(words[index - 2u], 17u) ^
                      rotate_right(words[index - 2u], 19u) ^
                      (words[index - 2u] >> 10u);
        words[index] = words[index - 16u] + s0 + words[index - 7u] + s1;
    }

    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];
    uint32_t f = state[5];
    uint32_t g = state[6];
    uint32_t h = state[7];

    for (size_t index = 0u; index < 64u; ++index) {
        uint32_t sum1 = rotate_right(e, 6u) ^ rotate_right(e, 11u) ^
                        rotate_right(e, 25u);
        uint32_t choose = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + sum1 + choose + sha256_round_constants[index] +
                         words[index];
        uint32_t sum0 = rotate_right(a, 2u) ^ rotate_right(a, 13u) ^
                        rotate_right(a, 22u);
        uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = sum0 + majority;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void oddytwo_sha256(const uint8_t *data, size_t size, uint8_t out[32])
{
    uint32_t state[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    size_t offset = 0u;
    while (size - offset >= (size_t)ODDYTWO_SHA256_BLOCK_BYTES) {
        sha256_compress(state, data + offset);
        offset += (size_t)ODDYTWO_SHA256_BLOCK_BYTES;
    }

    size_t remaining = size - offset;
    uint8_t tail[128];
    memset(tail, 0, sizeof(tail));
    if (remaining > 0u) {
        memcpy(tail, data + offset, remaining);
    }
    tail[remaining] = 0x80u;
    size_t tail_blocks =
        remaining + 1u + 8u <= (size_t)ODDYTWO_SHA256_BLOCK_BYTES ? 1u : 2u;
    size_t tail_size = tail_blocks * (size_t)ODDYTWO_SHA256_BLOCK_BYTES;
    uint64_t bit_length = (uint64_t)size * 8u;
    for (size_t index = 0u; index < 8u; ++index) {
        tail[tail_size - 1u - index] =
            (uint8_t)(bit_length >> (8u * index));
    }
    sha256_compress(state, tail);
    if (tail_blocks == 2u) {
        sha256_compress(state, tail + ODDYTWO_SHA256_BLOCK_BYTES);
    }

    for (size_t index = 0u; index < 8u; ++index) {
        out[index * 4u] = (uint8_t)(state[index] >> 24u);
        out[index * 4u + 1u] = (uint8_t)(state[index] >> 16u);
        out[index * 4u + 2u] = (uint8_t)(state[index] >> 8u);
        out[index * 4u + 3u] = (uint8_t)state[index];
    }
}
