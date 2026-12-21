// SPDX-License-Identifier: MIT
// Adreno 650 IR3 compiler performance policy & pre-prime shader inventory.
#include "A650Ir3PerfPolicy.h"
#include <string.h>

void a650_ir3_perf_policy_default(a650_ir3_perf_policy_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->enable_fp16_fast_math = 1u;
    out->push_ubo_with_preamble = 1u;
    out->allow_early_z = 1u;
    out->enable_disk_preprime = 1u;
    out->target_max_full_regs = A650_MAX_FULL_REGS_FAST;
    out->target_max_half_regs = A650_MAX_HALF_REGS_FAST;
}

uint32_t a650_ir3_estimate_waves_per_sp(uint32_t full_regs, uint32_t half_regs) {
    /* Adreno 650 SP register file: 64 full vec4 registers / 16 max waves in double-wave mode. */
    uint32_t eff = full_regs + ((half_regs + 1u) / 2u);
    if (eff <= 16u) return 16u;
    if (eff <= 24u) return 12u;
    if (eff <= 32u) return 8u;
    if (eff <= 48u) return 4u;
    return 2u;
}

const char *const *a650_ir3_preprime_framework_list(size_t *count_out) {
    static const char *const kFrameworks[] = {
        "/System/Library/Frameworks/QuartzCore.framework/Versions/A/Resources/default.metallib",
        "/System/Library/PrivateFrameworks/RenderBox.framework/Versions/A/Resources/default.metallib",
        "/System/Library/Frameworks/CoreImage.framework/Versions/A/Resources/ci_stdlib.metallib",
        "/System/Library/PrivateFrameworks/SkyLight.framework/Versions/A/Resources/default.metallib",
    };
    if (count_out) *count_out = sizeof(kFrameworks) / sizeof(kFrameworks[0]);
    return kFrameworks;
}
