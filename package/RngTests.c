// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "RngBoard.h"

#include <assert.h>
#include <stdio.h>

int main(void) {
    const uint32_t zeros[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    const uint32_t ones[8] = {
        0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
        0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu
    };
    const uint32_t stuck[8] = {
        0x12345678u, 0x12345678u, 0x12345678u, 0x12345678u,
        0x12345678u, 0x12345678u, 0x12345678u, 0x12345678u
    };
    const uint32_t good[8] = {
        0x91A2B3C4u, 0x10293847u, 0xDEADBEEFu, 0x55AA33CCu,
        0xCAFEBABEu, 0x0F1E2D3Cu, 0x778899AAu, 0x44332211u
    };

    assert(rng_words_healthy(zeros, 8) == 0);
    assert(rng_words_healthy(ones, 8) == 0);
    assert(rng_words_healthy(stuck, 8) == 0);
    assert(rng_words_healthy(good, 2) == 0);
    assert(rng_words_healthy(good, 8) == 1);

    uint64_t a = rng_mix64(good[0], good[1], 100ULL);
    uint64_t b = rng_mix64(good[0], good[1], 101ULL);
    assert(a != 0ULL && b != 0ULL && a != b);

    puts("PASS: RngTests");
    return 0;
}
