// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C11 board constants, health checks, and whitener for Qualcomm SM8250 Hardware PRNG-EE
// (`qcom,prng-ee` @ 0x010d2000) on Xiaomi Pad 6 (pipa); host-tested by RngTests.c.
//
// Hardware reference:
//   - Linux mainline arch/arm64/boot/dts/qcom/sm8250.dtsi (`rng@10d2000`, `qcom,prng-ee`, size 0x1000)
//   - Linux mainline drivers/char/hw_random/msm-rng.c (`PRNG_DATA_OUT = 0x0000`, `PRNG_STATUS = 0x0004`,
//     bit 0 = `PRNG_STATUS_DATA_AVAIL`). On SM8250, TrustZone initializes the PRNG-EE engine before HLOS.
#ifndef PIPA_RNG_BOARD_H
#define PIPA_RNG_BOARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RNG_PRNG_EE_BASE        0x010D2000ULL
#define RNG_PRNG_EE_SIZE        0x1000ULL
#define RNG_REG_DATA_OUT        0x0000u
#define RNG_REG_STATUS          0x0004u
#define RNG_STATUS_DATA_AVAIL   (1u << 0)

#define RNG_HEALTH_WORDS        8u
#define RNG_POLL_LIMIT          2000u

// Continuous health check: rejects all-zero, all-ones, or stuck-constant MMIO reads
// (e.g. if the PRNG-EE clock/power rail were ever gated).
static inline int rng_words_healthy(const uint32_t *words, size_t n) {
    if (!words || n < 4u) return 0;
    uint32_t first = words[0];
    int all_same = 1;
    int all_zero = 1;
    int all_ones = 1;
    for (size_t i = 0; i < n; ++i) {
        uint32_t w = words[i];
        if (w != first) all_same = 0;
        if (w != 0u) all_zero = 0;
        if (w != 0xFFFFFFFFu) all_ones = 0;
    }
    if (all_zero || all_ones || all_same) return 0;
    return 1;
}

// SplitMix64 avalanche whitener for combining two 32-bit hardware TRNG words.
static inline uint64_t rng_mix64(uint32_t lo, uint32_t hi, uint64_t salt) {
    uint64_t z = ((uint64_t)hi << 32) | (uint64_t)lo;
    z ^= salt + 0x9E3779B97F4A7C15ULL;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

#ifdef __cplusplus
}
#endif

#endif  // PIPA_RNG_BOARD_H
