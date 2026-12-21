// SPDX-License-Identifier: MIT
// Adreno 650 (a6xx_gen3, 3 SPs) IR3 compiler performance policy (FP16 2x ALU, SHPS preamble,
// wave occupancy register budgets, and system framework shader pre-prime inventory).
#ifndef PIPA_A650_IR3_PERF_POLICY_H
#define PIPA_A650_IR3_PERF_POLICY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define A650_SP_COUNT               3u
#define A650_MAX_FULL_REGS_FAST     32u  /* keeps high wave occupancy on A650 SPs */
#define A650_MAX_HALF_REGS_FAST     48u

typedef struct {
    uint8_t  enable_fp16_fast_math;   /* 2x ALU throughput on A650 half-precision pipes */
    uint8_t  push_ubo_with_preamble;  /* hoist uniform loads into SHPS preamble */
    uint8_t  allow_early_z;
    uint8_t  enable_disk_preprime;
    uint32_t target_max_full_regs;
    uint32_t target_max_half_regs;
} a650_ir3_perf_policy_t;

void a650_ir3_perf_policy_default(a650_ir3_perf_policy_t *out);
uint32_t a650_ir3_estimate_waves_per_sp(uint32_t full_regs, uint32_t half_regs);
const char *const *a650_ir3_preprime_framework_list(size_t *count_out);

#ifdef __cplusplus
}
#endif

#endif /* PIPA_A650_IR3_PERF_POLICY_H */
