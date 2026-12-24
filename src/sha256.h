#ifndef ODDYTWO_SHA256_H
#define ODDYTWO_SHA256_H

#include <stddef.h>
#include <stdint.h>

void oddytwo_sha256(const uint8_t *data, size_t size, uint8_t out[32]);

#endif
