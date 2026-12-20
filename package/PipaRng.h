// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef PIPA_RNG_H
#define PIPA_RNG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern char native_rng_row[160];
extern volatile int native_rng_ready;
extern volatile uint32_t native_rng_words;
extern volatile int native_rng_error;

void pipa_rng_probe(void);
int pipa_rng_read_bytes(void *buf, size_t len);
uint64_t pipa_rng_read64(void);

#ifdef __cplusplus
}
#endif

#endif  // PIPA_RNG_H
