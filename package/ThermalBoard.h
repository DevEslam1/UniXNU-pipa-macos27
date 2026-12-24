// SPDX-License-Identifier: BSD-2-Clause-Patent
// Xiaomi Pad 6 (pipa, SM8250 "kona") TSENS v2 thermal sensor reader and EPSS dynamic CPUFreq thermal governor.
// Pure hardware constants, decoders, 3-sample majority filter, EPSS LUT parser, and hysteresis-protected scaling policy;
// host-tested by ThermalTests.c. Nothing here maps MMIO directly; PipaThermal.cpp owns the XNU/IOKit integration.
//
// Sources (every constant cites its verified DTS / mainline Linux source):
//   sm8250.dtsi       : /run/media/eslam/linux/woa/ref_linux/sm8250.dtsi
//                       (tsens0@c263000, tsens1@c265000, epss_l3@18590000, cpufreq_hw@18591000, thermal-zones)
//   pipa.dts          : uefi-pipa/Resources/DTBs/pipa.dts (qcom,cpufreq-hw L350, tsens@c222000/c223000 L8127-8147)
//   tsens-v2.c/tsens.c: mainline Linux drivers/thermal/qcom/{tsens-v2.c,tsens.c,tsens.h}
//   qcom-cpufreq-hw.c : mainline Linux drivers/cpufreq/qcom-cpufreq-hw.c (epss_soc_data)
//   BootRamoops.c     : package/BootRamoops.c (existing pipa-cpufreq=1 EPSS max-OPP request)
#ifndef PIPA_THERMAL_BOARD_H
#define PIPA_THERMAL_BOARD_H

#include <stddef.h>
#include <stdint.h>

// ============================================================================
// 1. SM8250 TSENS v2 Controllers (sm8250.dtsi L5075-5095, pipa.dts L8127-8147)
// ============================================================================

#define THM_TSENS0_TM_BASE              0x0c263000ULL
#define THM_TSENS0_SROT_BASE            0x0c222000ULL
#define THM_TSENS0_SENSORS              16u
#define THM_TSENS0_IRQ_UPLOW_SPI        506u  // 0x1fa -> GIC INTID 538
#define THM_TSENS0_IRQ_CRIT_SPI         508u  // 0x1fc -> GIC INTID 540

#define THM_TSENS1_TM_BASE              0x0c265000ULL
#define THM_TSENS1_SROT_BASE            0x0c223000ULL
#define THM_TSENS1_SENSORS              9u
#define THM_TSENS1_IRQ_UPLOW_SPI        507u  // 0x1fb -> GIC INTID 539
#define THM_TSENS1_IRQ_CRIT_SPI         509u  // 0x1fd -> GIC INTID 541

#define THM_TSENS_MAP_SIZE              0x1000ULL  // DTS size 0x1ff, page-aligned for ml_io_map
#define THM_TOTAL_SENSORS               (THM_TSENS0_SENSORS + THM_TSENS1_SENSORS)  // 25

// SROT register offsets (tsens-v2.c):
#define THM_SROT_HW_VER_OFF             0x0000u
#define THM_SROT_CTRL_OFF               0x0004u
#define THM_SROT_MEASURE_PERIOD_OFF     0x0008u
#define THM_SROT_CTRL_TSENS_EN          (1u << 0)
#define THM_SROT_CTRL_SW_RST            (1u << 1)
#define THM_SROT_CTRL_SENSOR_EN_SHIFT   3u
#define THM_SROT_CTRL_SENSOR_EN_MASK    0xffffu
#define THM_SROT_CTRL_CODE_OR_TEMP      (1u << 21)

// TM register offsets (tsens-v2.c):
#define THM_TM_INT_EN_OFF               0x0004u
#define THM_TM_UPLOW_INT_STATUS_OFF     0x0008u
#define THM_TM_UPLOW_INT_CLEAR_OFF      0x000cu
#define THM_TM_UPLOW_INT_MASK_OFF       0x0010u
#define THM_TM_CRIT_INT_STATUS_OFF      0x0014u
#define THM_TM_CRIT_INT_CLEAR_OFF       0x0018u
#define THM_TM_CRIT_INT_MASK_OFF        0x001cu
#define THM_TM_SN_UPLOW_THRESH_OFF      0x0020u
#define THM_TM_SN_CRIT_THRESH_OFF       0x0060u
#define THM_TM_SN_STATUS_OFF            0x00a0u
#define THM_TM_SN_STATUS(n)             (THM_TM_SN_STATUS_OFF + 4u * (n))
#define THM_TM_TRDY_OFF                 0x00e4u
#define THM_TM_WDOG_LOG_OFF             0x013cu

// TM_Sn_STATUS bitfields (tsens-v2.c tsens_v2_regfields):
#define THM_STATUS_LAST_TEMP_MASK       0x0fffu   // bits 11:0: signed 12-bit deci-Celsius
#define THM_STATUS_MIN_VIOL             (1u << 16)
#define THM_STATUS_LOWER_VIOL           (1u << 17)
#define THM_STATUS_UPPER_VIOL           (1u << 18)
#define THM_STATUS_CRIT_VIOL            (1u << 19)
#define THM_STATUS_MAX_VIOL             (1u << 20)
#define THM_STATUS_VALID                (1u << 21)
#define THM_TRDY_READY                  (1u << 0)

// Sensor indices in sm8250.dtsi thermal-zones (L6320-7065):
// TSENS0 (0..15):
#define THM_S0_AOSS0                    0u
#define THM_S0_CPU0                     1u   // Silver (EPSS domain 0)
#define THM_S0_CPU1                     2u   // Silver
#define THM_S0_CPU2                     3u   // Silver
#define THM_S0_CPU3                     4u   // Silver
#define THM_S0_CLUSTER0                 5u   // Silver cluster
#define THM_S0_CLUSTER1                 6u   // Gold+Prime cluster
#define THM_S0_CPU4_TOP                 7u   // Gold (EPSS domain 1)
#define THM_S0_CPU5_TOP                 8u   // Gold
#define THM_S0_CPU6_TOP                 9u   // Gold
#define THM_S0_CPU7_TOP                 10u  // Gold Prime (EPSS domain 2)
#define THM_S0_CPU4_BOT                 11u  // Gold
#define THM_S0_CPU5_BOT                 12u  // Gold
#define THM_S0_CPU6_BOT                 13u  // Gold
#define THM_S0_CPU7_BOT                 14u  // Gold Prime
#define THM_S0_GPU_TOP                  15u  // Adreno 650 top
// TSENS1 (0..8):
#define THM_S1_AOSS1                    0u
#define THM_S1_WLAN                     1u
#define THM_S1_VIDEO                    2u
#define THM_S1_MEM                      3u
#define THM_S1_Q6_HVX                   4u
#define THM_S1_CAMERA                   5u
#define THM_S1_COMPUTE                  6u
#define THM_S1_NPU                      7u
#define THM_S1_GPU_BOT                  8u   // Adreno 650 bottom

// DTS trip points (sm8250.dtsi thermal-zones, milliCelsius):
#define THM_DTS_CPU_PASSIVE0_MC         90000
#define THM_DTS_CPU_PASSIVE1_MC         95000
#define THM_DTS_CPU_CRIT_MC             110000
#define THM_DTS_GPU_PASSIVE_MC          85000
#define THM_DTS_GPU_HOT_MC              90000
#define THM_DTS_GPU_CRIT_MC             110000
#define THM_DTS_POLL_PASSIVE_MS         250u

// Plausible die temperature range (-40 C to +130 C; catches unpowered/garbage reads):
#define THM_PLAUSIBLE_MIN_MC            (-40000)
#define THM_PLAUSIBLE_MAX_MC            130000

// ============================================================================
// 2. SM8250 EPSS CPUFreq Hardware (sm8250.dtsi L6280-6306, qcom-cpufreq-hw.c)
// ============================================================================

#define THM_EPSS_L3_BASE                0x18590000ULL
#define THM_EPSS_DOM0_BASE              0x18591000ULL  // CPUs 0..3 (Silver, Kryo 585 Silver / A55)
#define THM_EPSS_DOM1_BASE              0x18592000ULL  // CPUs 4..6 (Gold, Kryo 585 Gold / A77)
#define THM_EPSS_DOM2_BASE              0x18593000ULL  // CPU 7     (Gold Prime, Kryo 585 Prime / A77)
#define THM_EPSS_DOMAIN_SIZE            0x1000ULL
#define THM_EPSS_DOMAINS                3u

#define THM_EPSS_DOM0_DCVSH_SPI         30u  // 0x1e -> GIC INTID 62
#define THM_EPSS_DOM1_DCVSH_SPI         31u  // 0x1f -> GIC INTID 63
#define THM_EPSS_DOM2_DCVSH_SPI         19u  // 0x13 -> GIC INTID 51

// epss_soc_data register offsets (qcom-cpufreq-hw.c L415-425):
#define THM_EPSS_REG_ENABLE             0x000u
#define THM_EPSS_REG_DOMAIN_STATE       0x020u  // bits 7:0 = current LMh/HW L-val (freq = lval * 19.2 MHz)
#define THM_EPSS_REG_DCVS_CTRL          0x0b0u
#define THM_EPSS_REG_FREQ_LUT           0x100u  // stride 4 bytes, up to 40 rows
#define THM_EPSS_REG_VOLT_LUT           0x200u  // stride 4 bytes, bits 11:0 = mV
#define THM_EPSS_REG_INTR_CLR           0x308u  // GT_IRQ_STATUS = BIT(2)
#define THM_EPSS_REG_PERF_STATE         0x320u  // requested LUT row index
#define THM_EPSS_LUT_ROW_SIZE           4u
#define THM_EPSS_LUT_MAX_ROWS           40u

#define THM_EPSS_LUT_SRC_SHIFT          30u
#define THM_EPSS_LUT_SRC_MASK           0x3u
#define THM_EPSS_LUT_CORE_SHIFT         16u
#define THM_EPSS_LUT_CORE_MASK          0x7u
#define THM_EPSS_LUT_LVAL_MASK          0xffu
#define THM_EPSS_VOLT_MASK              0xfffu
#define THM_EPSS_XO_KHZ                 19200u   // 19.2 MHz XO
#define THM_EPSS_ALT_CLK_KHZ            300000u  // 300 MHz GPLL0/2 alternate clock (src == 0)

// ============================================================================
// 3. Pure Decoding Helpers (TSENS v2 & EPSS)
// ============================================================================

// Decode TSENS v2 12-bit signed deci-Celsius temperature into milliCelsius (tsens.c tsens_hw_to_mC).
static inline int thm_tsens_decode_mc(uint32_t status_reg) {
    int raw = (int)(status_reg & THM_STATUS_LAST_TEMP_MASK);
    if (raw & 0x800) raw -= 0x1000;  // sign-extend 12-bit two's complement
    return raw * 100;                // deci-C -> milli-C
}

static inline int thm_tsens_status_valid(uint32_t status_reg) {
    return (status_reg & THM_STATUS_VALID) != 0u;
}

static inline int thm_temp_plausible(int mc) {
    return mc >= THM_PLAUSIBLE_MIN_MC && mc <= THM_PLAUSIBLE_MAX_MC;
}

static inline void thm_tsens_decode_ver(uint32_t hw_ver, unsigned *major, unsigned *minor, unsigned *step) {
    if (major) *major = (hw_ver >> 28) & 0xfu;
    if (minor) *minor = (hw_ver >> 16) & 0xfffu;
    if (step) *step = hw_ver & 0xffffu;
}

// 3-sample majority filter matching Linux tsens.c tsens_read_temp():
// If sample 0 has VALID=1, take it; else take matching adjacent pair among up to 3 reads.
static inline int thm_tsens_read_sensor_mc(uint32_t (*rd32)(void *ctx, uint32_t off), void *ctx,
                                           unsigned sensor_idx, int *out_mc, uint32_t *out_status) {
    int samples[3] = {0, 0, 0};
    uint32_t last_st = 0;
    for (unsigned i = 0; i < 3u; ++i) {
        last_st = rd32(ctx, THM_TM_SN_STATUS(sensor_idx));
        samples[i] = thm_tsens_decode_mc(last_st);
        if (thm_tsens_status_valid(last_st)) {
            if (out_status) *out_status = last_st;
            if (!thm_temp_plausible(samples[i])) return -2;
            *out_mc = samples[i];
            return 0;
        }
    }
    if (out_status) *out_status = last_st;
    int chosen = 0;
    if (samples[0] == samples[1]) chosen = samples[1];
    else if (samples[1] == samples[2]) chosen = samples[2];
    else return -1;  // unstable reading (-EAGAIN)
    if (!thm_temp_plausible(chosen)) return -2;
    *out_mc = chosen;
    return 0;
}

// Decode EPSS FREQ_LUT entry into kHz (qcom-cpufreq-hw.c qcom_cpufreq_hw_read_lut).
static inline uint32_t thm_epss_lut_khz(uint32_t freq_entry) {
    unsigned src = (freq_entry >> THM_EPSS_LUT_SRC_SHIFT) & THM_EPSS_LUT_SRC_MASK;
    uint32_t lval = freq_entry & THM_EPSS_LUT_LVAL_MASK;
    return src ? (lval * THM_EPSS_XO_KHZ) : THM_EPSS_ALT_CLK_KHZ;
}

// Decode EPSS DOMAIN_STATE into current hardware/LMh actual frequency in kHz.
static inline uint32_t thm_epss_domain_state_khz(uint32_t domain_state_reg) {
    uint32_t lval = domain_state_reg & THM_EPSS_LUT_LVAL_MASK;
    return lval * THM_EPSS_XO_KHZ;
}

static inline uint32_t thm_epss_volt_mv(uint32_t volt_entry) {
    return volt_entry & THM_EPSS_VOLT_MASK;
}

struct thm_epss_lut {
    unsigned count;
    uint32_t freq_khz[THM_EPSS_LUT_MAX_ROWS];
    uint32_t volt_mv[THM_EPSS_LUT_MAX_ROWS];
    uint32_t min_khz;
    uint32_t max_khz;
};

static inline void thm_epss_parse_lut(const uint32_t *raw_freq, const uint32_t *raw_volt,
                                      unsigned max_entries, struct thm_epss_lut *out) {
    __builtin_memset(out, 0, sizeof *out);
    if (max_entries > THM_EPSS_LUT_MAX_ROWS) max_entries = THM_EPSS_LUT_MAX_ROWS;
    uint32_t prev = 0;
    for (unsigned i = 0; i < max_entries; ++i) {
        uint32_t khz = thm_epss_lut_khz(raw_freq[i]);
        if (i > 0u && khz == prev) break;  // repeated frequency terminates EPSS LUT
        out->freq_khz[i] = khz;
        out->volt_mv[i] = raw_volt ? thm_epss_volt_mv(raw_volt[i]) : 0u;
        if (i == 0u || khz < out->min_khz) out->min_khz = khz;
        if (khz > out->max_khz) out->max_khz = khz;
        out->count = i + 1u;
        prev = khz;
    }
}

// Find the highest LUT index whose frequency does not exceed `target_khz` (always >= 0 if count > 0).
static inline unsigned thm_epss_row_for_cap(const struct thm_epss_lut *lut, uint32_t cap_khz) {
    if (!lut || lut->count == 0u) return 0u;
    unsigned best = 0u;
    for (unsigned i = 0; i < lut->count; ++i) {
        if (lut->freq_khz[i] <= cap_khz) best = i;
    }
    return best;
}

// ============================================================================
// 4. Hysteresis-Protected Thermal Governor & Safe EPSS OPP Policy
// ============================================================================

enum thm_tier {
    THM_TIER_NOMINAL  = 0,  // < 65 C: full performance (100% / 100% / 100%)
    THM_TIER_WARM     = 1,  // >= 65 C (clear < 61 C): soft cap Prime 80%, Gold 85%, Silver 100%
    THM_TIER_HOT      = 2,  // >= 75 C (clear < 71 C): cap Prime 60%, Gold 65%, Silver 80%
    THM_TIER_SEVERE   = 3,  // >= 85 C (clear < 81 C): cap Prime 40%, Gold 45%, Silver 60%
    THM_TIER_CRITICAL = 4,  // >= 95 C (clear < 90 C): emergency floor <= 30% all domains (well below 110 C crit)
};

enum thm_profile {
    THM_PROFILE_BALANCED = 0,  // default: 65/75/85/95 C 5-tier balanced curve
    THM_PROFILE_TURBO    = 1,  // opt-in `pipa-thermal-perf=1`: full 3.19/2.42 GHz < 75 C, smooth ramp 75..92 C, hard clamp >= 95 C
};

// Thresholds (milliCelsius) with 4-5 C hysteresis band to prevent OPP oscillation (Balanced):
#define THM_TRIP_WARM_MC                65000
#define THM_CLEAR_WARM_MC               61000
#define THM_TRIP_HOT_MC                 75000
#define THM_CLEAR_HOT_MC                71000
#define THM_TRIP_SEVERE_MC              85000
#define THM_CLEAR_SEVERE_MC             81000
#define THM_TRIP_CRITICAL_MC            95000
#define THM_CLEAR_CRITICAL_MC           90000

// Turbo profile (`pipa-thermal-perf=1`) thresholds (milliCelsius) tuned to SM8250 silicon
// (LOG.BIN showed Prime bursts naturally peaking 75..81 C while GPU stays 55..59 C):
#define THM_TURBO_BOOST_MAX_MC          75000  // full 3.19 GHz Prime / 2.42 GHz Gold below 75 C (avoids 85 C LMh=7 spikes)
#define THM_TURBO_CLEAR_BOOST_MC        70000  // 5 C hysteresis before re-entering full boost
#define THM_TURBO_RAMP_START_MC         75000  // start of smooth multi-step thermal ramp
#define THM_TURBO_RAMP_END_MC           94000  // end of smooth multi-step thermal ramp
#define THM_TURBO_TRIP_HOT_MC           87000
#define THM_TURBO_CLEAR_HOT_MC          81000  // 6 C hysteresis
#define THM_TURBO_TRIP_SEVERE_MC        91000
#define THM_TURBO_CLEAR_SEVERE_MC       86000  // 5 C hysteresis
#define THM_TURBO_HARD_CLAMP_MC         95000  // hard safety clamp >= 95 C (well below 110 C DTS crit)
#define THM_TURBO_CLEAR_CLAMP_MC        90000  // 5 C hysteresis before releasing hard safety clamp
#define THM_TURBO_UP_DEBOUNCE           2u     // consecutive polls required for non-CRITICAL escalation

struct thm_snapshot {
    int tsens0_mc[THM_TSENS0_SENSORS];
    int tsens1_mc[THM_TSENS1_SENSORS];
    uint32_t tsens0_valid_mask;
    uint32_t tsens1_valid_mask;
    int max_silver_mc;
    int max_gold_mc;
    int max_prime_mc;
    int max_cpu_mc;
    int max_gpu_mc;
    int max_soc_mc;
    int hottest_sensor_id;  // 0..15 = tsens0[id], 16..24 = tsens1[id-16]
    int valid_count;
};

struct thm_governor_state {
    enum thm_tier tier;
    enum thm_profile profile;
    int e_first_shed;
    unsigned target_row[THM_EPSS_DOMAINS];
    uint32_t target_khz[THM_EPSS_DOMAINS];
    uint32_t actual_khz[THM_EPSS_DOMAINS];
    int lmh_throttled[THM_EPSS_DOMAINS];
    unsigned transitions;
    unsigned min_cool_samples;  // 0/1 = immediate step-down; >1 = require N consecutive cool polls before de-escalating
    unsigned cool_streak;
    uint8_t turbo_up_streak;
    uint32_t lmh_cap_khz[THM_EPSS_DOMAINS];       // 0 = uncapped; closed-loop LMh ceiling
    uint8_t lmh_cool_streak[THM_EPSS_DOMAINS];
    uint8_t lmh_hit_count[THM_EPSS_DOMAINS];      // consecutive LMh hits at ceiling for backoff
    uint16_t lmh_backoff_polls[THM_EPSS_DOMAINS]; // required unthrottled polls at cap before re-probe
    uint8_t lmh_reprobing[THM_EPSS_DOMAINS];      // 1 during a planned silent re-probe poll
    uint32_t lmh_last_cap_khz[THM_EPSS_DOMAINS];  // prior cap before re-probe
};

// Summarize a 25-sensor TSENS snapshot into per-cluster / GPU / SoC maxima.
static inline void thm_summarize_snapshot(struct thm_snapshot *s) {
    s->max_silver_mc = THM_PLAUSIBLE_MIN_MC;
    s->max_gold_mc = THM_PLAUSIBLE_MIN_MC;
    s->max_prime_mc = THM_PLAUSIBLE_MIN_MC;
    s->max_cpu_mc = THM_PLAUSIBLE_MIN_MC;
    s->max_gpu_mc = THM_PLAUSIBLE_MIN_MC;
    s->max_soc_mc = THM_PLAUSIBLE_MIN_MC;
    s->hottest_sensor_id = -1;
    s->valid_count = 0;

    for (unsigned i = 0; i < THM_TSENS0_SENSORS; ++i) {
        if (!(s->tsens0_valid_mask & (1u << i))) continue;
        int t = s->tsens0_mc[i];
        s->valid_count++;
        if (t > s->max_soc_mc) { s->max_soc_mc = t; s->hottest_sensor_id = (int)i; }
        if ((i >= THM_S0_CPU0 && i <= THM_S0_CPU3) || i == THM_S0_CLUSTER0) {
            if (t > s->max_silver_mc) s->max_silver_mc = t;
            if (t > s->max_cpu_mc) s->max_cpu_mc = t;
        } else if ((i >= THM_S0_CPU4_TOP && i <= THM_S0_CPU6_TOP) ||
                   (i >= THM_S0_CPU4_BOT && i <= THM_S0_CPU6_BOT) || i == THM_S0_CLUSTER1) {
            if (t > s->max_gold_mc) s->max_gold_mc = t;
            if (t > s->max_cpu_mc) s->max_cpu_mc = t;
        } else if (i == THM_S0_CPU7_TOP || i == THM_S0_CPU7_BOT) {
            if (t > s->max_prime_mc) s->max_prime_mc = t;
            if (t > s->max_cpu_mc) s->max_cpu_mc = t;
        } else if (i == THM_S0_GPU_TOP) {
            if (t > s->max_gpu_mc) s->max_gpu_mc = t;
        }
    }
    for (unsigned i = 0; i < THM_TSENS1_SENSORS; ++i) {
        if (!(s->tsens1_valid_mask & (1u << i))) continue;
        int t = s->tsens1_mc[i];
        s->valid_count++;
        if (t > s->max_soc_mc) { s->max_soc_mc = t; s->hottest_sensor_id = (int)(THM_TSENS0_SENSORS + i); }
        if (i == THM_S1_GPU_BOT && t > s->max_gpu_mc) s->max_gpu_mc = t;
    }
}

// Compute next thermal tier using asymmetric step-up (immediate) and hysteresis step-down.
static inline enum thm_tier thm_next_tier(enum thm_tier current, int control_temp_mc) {
    // Immediate escalation if temperature exceeds higher trip point:
    if (control_temp_mc >= THM_TRIP_CRITICAL_MC) return THM_TIER_CRITICAL;
    if (control_temp_mc >= THM_TRIP_SEVERE_MC && current < THM_TIER_SEVERE) return THM_TIER_SEVERE;
    if (control_temp_mc >= THM_TRIP_HOT_MC && current < THM_TIER_HOT) return THM_TIER_HOT;
    if (control_temp_mc >= THM_TRIP_WARM_MC && current < THM_TIER_WARM) return THM_TIER_WARM;

    // Hysteresis de-escalation:
    enum thm_tier next = current;
    if (next == THM_TIER_CRITICAL && control_temp_mc < THM_CLEAR_CRITICAL_MC) next = THM_TIER_SEVERE;
    if (next == THM_TIER_SEVERE && control_temp_mc < THM_CLEAR_SEVERE_MC) next = THM_TIER_HOT;
    if (next == THM_TIER_HOT && control_temp_mc < THM_CLEAR_HOT_MC) next = THM_TIER_WARM;
    if (next == THM_TIER_WARM && control_temp_mc < THM_CLEAR_WARM_MC) next = THM_TIER_NOMINAL;
    return next;
}

// Compute next thermal tier for opt-in Turbo profile (`pipa-thermal-perf=1`):
// Full boost below 75 C, smooth multi-step ramp 75..92 C, hard safety clamp >= 95 C.
static inline enum thm_tier thm_next_tier_turbo(enum thm_tier current, int control_temp_mc) {
    if (control_temp_mc >= THM_TURBO_HARD_CLAMP_MC) return THM_TIER_CRITICAL;
    if (control_temp_mc >= THM_TURBO_TRIP_SEVERE_MC && current < THM_TIER_SEVERE) return THM_TIER_SEVERE;
    if (control_temp_mc >= THM_TURBO_TRIP_HOT_MC && current < THM_TIER_HOT) return THM_TIER_HOT;
    if (control_temp_mc >= THM_TURBO_BOOST_MAX_MC && current < THM_TIER_WARM) return THM_TIER_WARM;

    enum thm_tier next = current;
    if (next == THM_TIER_CRITICAL && control_temp_mc < THM_TURBO_CLEAR_CLAMP_MC) next = THM_TIER_SEVERE;
    if (next == THM_TIER_SEVERE && control_temp_mc < THM_TURBO_CLEAR_SEVERE_MC) next = THM_TIER_HOT;
    if (next == THM_TIER_HOT && control_temp_mc < THM_TURBO_CLEAR_HOT_MC) next = THM_TIER_WARM;
    if (next == THM_TIER_WARM && control_temp_mc < THM_TURBO_CLEAR_BOOST_MC) next = THM_TIER_NOMINAL;
    return next;
}

// Per-domain percentage ceiling of max_khz for Balanced thermal tier.
static inline unsigned thm_domain_pct_cap(enum thm_tier tier, unsigned domain) {
    static const unsigned kCaps[5][THM_EPSS_DOMAINS] = {
        /* NOMINAL  */ { 100u, 100u, 100u },
        /* WARM     */ { 100u,  85u,  80u },
        /* HOT      */ {  80u,  65u,  60u },
        /* SEVERE   */ {  60u,  45u,  40u },
        /* CRITICAL */ {  30u,  30u,  30u },
    };
    unsigned t = (unsigned)tier;
    if (t > (unsigned)THM_TIER_CRITICAL) t = (unsigned)THM_TIER_CRITICAL;
    if (domain >= THM_EPSS_DOMAINS) domain = THM_EPSS_DOMAINS - 1u;
    return kCaps[t][domain];
}

// Per-domain percentage ceiling for Turbo profile (`pipa-thermal-perf=1`):
// - Below 75 C (NOMINAL): 100% across Silver / Gold (2.42 GHz) / Prime (3.19 GHz).
// - 75..92 C (smooth multi-step ramp): piecewise-linear ramp per domain (Silver 100->65%,
//   Gold 96->50%, Prime 95->45%), holding pre-clamp floor 92..94.9 C.
// - >= 95 C (CRITICAL): hard safety clamp to 30% across all 3 domains.
static inline unsigned thm_turbo_domain_pct_cap(enum thm_tier tier, int control_temp_mc, unsigned domain) {
    if (domain >= THM_EPSS_DOMAINS) domain = THM_EPSS_DOMAINS - 1u;
    if (tier >= THM_TIER_CRITICAL) return 30u;
    if (tier == THM_TIER_NOMINAL) return 100u;

    static const unsigned kStartPct[THM_EPSS_DOMAINS] = { 100u, 96u, 95u };
    static const unsigned kEndPct[THM_EPSS_DOMAINS]   = {  65u, 50u, 45u };
    const int span = THM_TURBO_RAMP_END_MC - THM_TURBO_RAMP_START_MC;  // 17000 mC
    int t_rel = control_temp_mc - THM_TURBO_RAMP_START_MC;
    if (t_rel < 0) t_rel = 0;
    if (t_rel > span) t_rel = span;
    unsigned drop = ((kStartPct[domain] - kEndPct[domain]) * (unsigned)t_rel) / (unsigned)span;
    return kStartPct[domain] - drop;
}

// E-First Thermal Shedding for Turbo profile (`cpufreq-e-shed=1`, LLM-Docs GPU_BOOT_ARGS_REFERENCE §5):
// Sheds Silver (d0, E-cores) first during 75..88 C (78% -> 50% efficiency knee) to free LMh/thermal
// headroom so Gold (d1, 2.42 GHz) stays 100% -> 76% and Prime (d2, 3.19 GHz) stays 100% -> 72%.
// Above 88..94.9 C converges smoothly to safe pre-clamp floors (45/50/45%); >= 95 C hard clamps to 30%.
#define THM_ESHED_MID_MC  89000
static inline unsigned thm_turbo_domain_pct_cap_eshed(enum thm_tier tier, int control_temp_mc,
                                                      unsigned domain, int e_first_shed) {
    if (!e_first_shed) return thm_turbo_domain_pct_cap(tier, control_temp_mc, domain);
    if (domain >= THM_EPSS_DOMAINS) domain = THM_EPSS_DOMAINS - 1u;
    if (tier >= THM_TIER_CRITICAL) return 30u;
    if (tier == THM_TIER_NOMINAL) return 100u;

    static const unsigned kPhase1Start[THM_EPSS_DOMAINS] = {  88u,  98u,  90u };
    static const unsigned kPhase1End[THM_EPSS_DOMAINS]   = {  55u,  80u,  80u };
    static const unsigned kPhase2End[THM_EPSS_DOMAINS]   = {  45u,  50u,  45u };

    if (control_temp_mc <= THM_ESHED_MID_MC) {
        const int span1 = THM_ESHED_MID_MC - THM_TURBO_RAMP_START_MC;  // 14000 mC
        int t_rel = control_temp_mc - THM_TURBO_RAMP_START_MC;
        if (t_rel < 0) t_rel = 0;
        if (t_rel > span1) t_rel = span1;
        unsigned drop = ((kPhase1Start[domain] - kPhase1End[domain]) * (unsigned)t_rel) / (unsigned)span1;
        return kPhase1Start[domain] - drop;
    } else {
        const int span2 = THM_TURBO_RAMP_END_MC - THM_ESHED_MID_MC;    // 5000 mC
        int t_rel = control_temp_mc - THM_ESHED_MID_MC;
        if (t_rel < 0) t_rel = 0;
        if (t_rel > span2) t_rel = span2;
        unsigned drop = ((kPhase1End[domain] - kPhase2End[domain]) * (unsigned)t_rel) / (unsigned)span2;
        return kPhase1End[domain] - drop;
    }
}

// Resolve boot arguments into (mode, profile). Strictly opt-in: default is mode=1, BALANCED.
// Explicit `pipa-thermal-perf=<0|1>` overrides `pipa-perf=1`; explicit `pipa-thermal=<0..2>`
// overrides mode promotion.
static inline void thm_resolve_boot_config(unsigned mode_arg, int has_mode_arg,
                                           unsigned perf_arg, int has_perf_arg,
                                           unsigned global_perf_arg,
                                           unsigned *out_mode, enum thm_profile *out_profile) {
    enum thm_profile prof = THM_PROFILE_BALANCED;
    if (has_perf_arg) {
        prof = (perf_arg != 0u) ? THM_PROFILE_TURBO : THM_PROFILE_BALANCED;
    } else if (global_perf_arg != 0u) {
        prof = THM_PROFILE_TURBO;
    }
    unsigned mode = has_mode_arg ? mode_arg : (prof == THM_PROFILE_TURBO ? 2u : 1u);
    if (out_mode) *out_mode = mode;
    if (out_profile) *out_profile = prof;
}

// Evaluate one governor step with an explicit thermal profile (`THM_PROFILE_BALANCED` or `THM_PROFILE_TURBO`).
// Fails safe: if `snap->valid_count == 0` (no readable TSENS sensors), caps domains to THM_TIER_HOT instead of running unchecked at max.
static inline void thm_governor_step_profile(struct thm_governor_state *gov,
                                             const struct thm_snapshot *snap,
                                             const struct thm_epss_lut luts[THM_EPSS_DOMAINS],
                                             const uint32_t domain_state_regs[THM_EPSS_DOMAINS],
                                             enum thm_profile profile) {
    gov->profile = profile;
    enum thm_tier prev = gov->tier;
    int ctrl = 85000;  // safe fallback control temperature if valid_count == 0
    if (snap->valid_count == 0) {
        gov->tier = THM_TIER_HOT;
    } else {
        // Control temperature is max(CPU, GPU+5C bias since GPU trips 5C earlier at 85C in sm8250.dtsi).
        ctrl = snap->max_cpu_mc;
        if (snap->max_gpu_mc > THM_PLAUSIBLE_MIN_MC && (snap->max_gpu_mc + 5000) > ctrl) {
            ctrl = snap->max_gpu_mc + 5000;
        }
        if (snap->max_soc_mc > ctrl) ctrl = snap->max_soc_mc;
        enum thm_tier cand = (profile == THM_PROFILE_TURBO)
                                 ? thm_next_tier_turbo(gov->tier, ctrl)
                                 : thm_next_tier(gov->tier, ctrl);
        if (cand < gov->tier) {
            gov->turbo_up_streak = 0u;
            if (gov->min_cool_samples > 1u) {
                gov->cool_streak++;
                if (gov->cool_streak >= gov->min_cool_samples) {
                    gov->tier = cand;
                    gov->cool_streak = 0u;
                }
            } else {
                gov->cool_streak = 0u;
                gov->tier = cand;
            }
        } else if (profile == THM_PROFILE_TURBO && cand > gov->tier && cand < THM_TIER_CRITICAL) {
            // Non-CRITICAL Turbo escalation requires THM_TURBO_UP_DEBOUNCE consecutive hot polls.
            gov->cool_streak = 0u;
            gov->turbo_up_streak++;
            if (gov->turbo_up_streak >= THM_TURBO_UP_DEBOUNCE) {
                gov->tier = cand;
                gov->turbo_up_streak = 0u;
            }
        } else {
            // Equal tier, balanced escalation, or CRITICAL (>= 95 C) hard clamp: apply immediately.
            gov->cool_streak = 0u;
            gov->turbo_up_streak = 0u;
            gov->tier = cand;
        }
    }
    if (gov->tier != prev) gov->transitions++;

    for (unsigned d = 0; d < THM_EPSS_DOMAINS; ++d) {
        if (luts[d].count == 0u) {
            gov->target_row[d] = 0u;
            gov->target_khz[d] = 0u;
            gov->actual_khz[d] = 0u;
            gov->lmh_throttled[d] = 0;
            continue;
        }
        unsigned pct = (profile == THM_PROFILE_TURBO)
                           ? thm_turbo_domain_pct_cap_eshed(gov->tier, ctrl, d, gov->e_first_shed)
                           : thm_domain_pct_cap(gov->tier, d);
        uint32_t cap_khz = (uint32_t)(((uint64_t)luts[d].max_khz * (uint64_t)pct) / 100ULL);
        unsigned row = thm_epss_row_for_cap(&luts[d], cap_khz);
        gov->target_row[d] = row;
        gov->target_khz[d] = luts[d].freq_khz[row];
        gov->actual_khz[d] = domain_state_regs ? thm_epss_domain_state_khz(domain_state_regs[d]) : gov->target_khz[d];
        // Flag hardware LMh throttling when actual DOMAIN_STATE frequency is > 50 MHz below requested OPP:
        gov->lmh_throttled[d] = (gov->actual_khz[d] > 0u && gov->actual_khz[d] + 50000u < gov->target_khz[d]) ? 1 : 0;
    }
}

// Backward-compatible wrapper preserving gov->profile (defaults to THM_PROFILE_BALANCED when zero-initialized).
static inline void thm_governor_step(struct thm_governor_state *gov,
                                     const struct thm_snapshot *snap,
                                     const struct thm_epss_lut luts[THM_EPSS_DOMAINS],
                                     const uint32_t domain_state_regs[THM_EPSS_DOMAINS]) {
    thm_governor_step_profile(gov, snap, luts, domain_state_regs, gov->profile);
}

// Closed-loop hardware LMh ceiling feedback: locks domain ceiling to observed DOMAIN_STATE
// when SM8250 DCVSh/LMh clamps below cmp_target_khz, and steps up 1 LUT row only when
// pushing against the ceiling in cool NOMINAL (< 68 C) with exponential backoff (16..128 polls).
// Never raises clocks above thermal caps; CRITICAL (95 C) always dominates.
#define THM_LMH_RELEASE_SAMPLES    16u
#define THM_LMH_BACKOFF_MAX_POLLS  128u
#define THM_LMH_REPROBE_MAX_MC     68000
#define THM_LMH_SEED_PRIME_CAP_KHZ 2841600u

// Seed Prime LMh cap on SM8250-AC (> 2.9 GHz LUT max) to avoid guaranteed cold-boot lmh=4
// on the first poll; controlled silent re-probe still tests higher OPPs when cool.
static inline void thm_lmh_seed_initial_caps(struct thm_governor_state *gov,
                                             const struct thm_epss_lut luts[THM_EPSS_DOMAINS]) {
    if (!gov || !luts) return;
    if (luts[2].count > 0u && luts[2].max_khz > 2900000u && gov->lmh_cap_khz[2] == 0u) {
        unsigned row = thm_epss_row_for_cap(&luts[2], THM_LMH_SEED_PRIME_CAP_KHZ);
        if (luts[2].freq_khz[row] < luts[2].max_khz) {
            gov->lmh_cap_khz[2] = luts[2].freq_khz[row];
            gov->lmh_backoff_polls[2] = THM_LMH_RELEASE_SAMPLES;
        }
    }
}

static inline void thm_lmh_feedback_step_ex(struct thm_governor_state *gov,
                                            const struct thm_epss_lut luts[THM_EPSS_DOMAINS],
                                            const uint32_t cmp_target_khz[THM_EPSS_DOMAINS],
                                            int control_temp_mc) {
    if (!gov || !luts || !cmp_target_khz || gov->tier >= THM_TIER_CRITICAL) return;
    for (unsigned d = 0u; d < THM_EPSS_DOMAINS; ++d) {
        if (luts[d].count == 0u) continue;
        uint32_t act = gov->actual_khz[d];
        if (act > 0u && act + 50000u < cmp_target_khz[d]) {
            uint32_t floor_act = (act < luts[d].min_khz) ? luts[d].min_khz : act;
            if (gov->lmh_cap_khz[d] == 0u || floor_act < gov->lmh_cap_khz[d]) {
                gov->lmh_cap_khz[d] = floor_act;
            }
            if (gov->lmh_hit_count[d] < 255u) gov->lmh_hit_count[d]++;
            uint32_t shift = (gov->lmh_hit_count[d] > 4u) ? 4u : (uint32_t)(gov->lmh_hit_count[d] - 1u);
            uint32_t next_bo = (uint32_t)THM_LMH_RELEASE_SAMPLES << shift;
            if (next_bo > THM_LMH_BACKOFF_MAX_POLLS) next_bo = THM_LMH_BACKOFF_MAX_POLLS;
            gov->lmh_backoff_polls[d] = (uint16_t)next_bo;
            gov->lmh_cool_streak[d] = 0u;
            gov->lmh_reprobing[d] = 0u;
        } else {
            if (gov->lmh_reprobing[d] != 0u) {
                // Re-probe succeeded without hardware LMh clamp: reset backoff state.
                gov->lmh_reprobing[d] = 0u;
                gov->lmh_hit_count[d] = 0u;
                gov->lmh_backoff_polls[d] = THM_LMH_RELEASE_SAMPLES;
            }
            if (gov->lmh_cap_khz[d] > 0u) {
                const unsigned cap_row = thm_epss_row_for_cap(&luts[d], gov->lmh_cap_khz[d]);
                const int at_ceiling = (cmp_target_khz[d] >= luts[d].freq_khz[cap_row]);
                const int cool_enough = (gov->tier == THM_TIER_NOMINAL &&
                                         control_temp_mc < THM_LMH_REPROBE_MAX_MC);
                if (at_ceiling && cool_enough) {
                    uint16_t need = gov->lmh_backoff_polls[d]
                                        ? gov->lmh_backoff_polls[d]
                                        : (uint16_t)THM_LMH_RELEASE_SAMPLES;
                    if (++gov->lmh_cool_streak[d] >= need) {
                        gov->lmh_last_cap_khz[d] = gov->lmh_cap_khz[d];
                        gov->lmh_reprobing[d] = 1u;
                        gov->lmh_cool_streak[d] = 0u;
                        unsigned cur_r = thm_epss_row_for_cap(&luts[d], gov->lmh_cap_khz[d]);
                        unsigned next_r = cur_r + 1u;
                        gov->lmh_cap_khz[d] = (next_r + 1u >= luts[d].count) ? 0u : luts[d].freq_khz[next_r];
                    }
                } else if (!cool_enough) {
                    gov->lmh_cool_streak[d] = 0u;
                }
            }
        }
        if (gov->lmh_cap_khz[d] > 0u && gov->target_khz[d] > gov->lmh_cap_khz[d]) {
            unsigned row = thm_epss_row_for_cap(&luts[d], gov->lmh_cap_khz[d]);
            gov->target_row[d] = row;
            gov->target_khz[d] = luts[d].freq_khz[row];
        }
    }
}

static inline void thm_lmh_feedback_step(struct thm_governor_state *gov,
                                         const struct thm_epss_lut luts[THM_EPSS_DOMAINS],
                                         const uint32_t cmp_target_khz[THM_EPSS_DOMAINS]) {
    thm_lmh_feedback_step_ex(gov, luts, cmp_target_khz, 0);
}

// Sustained over-temperature guard for IOPMrootDomain kIOPMOverTemp signaling (LLM-Docs GPU_BOOT_ARGS_REFERENCE §5):
// Trips after >= 3000 ms of SoC >= 108 C or Battery >= 52 C; re-arms only after cooling below 103 C SoC and 49 C Battery.
#define THM_OVERTEMP_SOC_MC          108000
#define THM_OVERTEMP_SOC_CLEAR_MC    103000
#define THM_OVERTEMP_BATT_MC         52000
#define THM_OVERTEMP_BATT_CLEAR_MC   49000
#define THM_OVERTEMP_HOLD_MS         3000u

struct thm_overtemp_state {
    uint32_t hold_ms;
    int active;
    uint32_t trips;
};

// Returns 1 on the rising edge when kIOPMOverTemp should be signaled to IOPMrootDomain, 0 otherwise.
static inline int thm_overtemp_step(struct thm_overtemp_state *st, int soc_mc, int batt_mc, uint32_t dt_ms) {
    if (!st) return 0;
    const int soc_hot  = (soc_mc  >= THM_OVERTEMP_SOC_MC);
    const int batt_hot = (batt_mc >= THM_OVERTEMP_BATT_MC);
    const int soc_cool = (soc_mc  <= 0 || soc_mc  <= THM_OVERTEMP_SOC_CLEAR_MC);
    const int batt_cool = (batt_mc <= 0 || batt_mc <= THM_OVERTEMP_BATT_CLEAR_MC);

    if (soc_hot || batt_hot) {
        if (st->hold_ms < THM_OVERTEMP_HOLD_MS) {
            uint32_t add = dt_ms ? dt_ms : 250u;
            st->hold_ms = (st->hold_ms + add >= THM_OVERTEMP_HOLD_MS) ? THM_OVERTEMP_HOLD_MS : (st->hold_ms + add);
        }
        if (st->hold_ms >= THM_OVERTEMP_HOLD_MS && !st->active) {
            st->active = 1;
            ++st->trips;
            return 1;
        }
    } else {
        st->hold_ms = 0u;
        if (st->active && soc_cool && batt_cool) {
            st->active = 0;
        }
    }
    return 0;
}


// Adaptive poll interval (ms) to cut idle wakeups when SoC is well below thermal trip while
// preserving THM_DTS_POLL_PASSIVE_MS (250 ms) fast reaction once approaching or inside thermal ramp.
static inline unsigned thm_poll_interval_ms(enum thm_profile profile,
                                            enum thm_tier tier,
                                            int max_soc_mc) {
    if (tier >= THM_TIER_WARM) return THM_DTS_POLL_PASSIVE_MS;
    if (profile == THM_PROFILE_TURBO) {
        if (max_soc_mc >= 80000) return THM_DTS_POLL_PASSIVE_MS;
        if (max_soc_mc < 72000) return 1500u;
        return 1000u;
    }
    if (max_soc_mc >= 60000) return THM_DTS_POLL_PASSIVE_MS;
    if (max_soc_mc < 55000) return 1500u;
    return 1000u;
}

// Demand-proportional L3 EPSS (0x18590000) target LUT row derived from Gold/Prime active clocks
// and thermal tier. Hardware write remains opt-in until verified on pipa silicon.
static inline unsigned thm_epss_l3_target_row(const struct thm_epss_lut *l3_lut,
                                              uint32_t d1_khz, uint32_t d1_max_khz,
                                              uint32_t d2_khz, uint32_t d2_max_khz,
                                              enum thm_tier tier) {
    if (!l3_lut || l3_lut->count == 0u) return 0u;
    if (tier == THM_TIER_CRITICAL) return 0u;
    unsigned pct1 = (d1_max_khz > 0u) ? (unsigned)(((uint64_t)d1_khz * 100u) / d1_max_khz) : 100u;
    unsigned pct2 = (d2_max_khz > 0u) ? (unsigned)(((uint64_t)d2_khz * 100u) / d2_max_khz) : 100u;
    unsigned pct  = (pct2 > pct1) ? pct2 : pct1;
    if (tier == THM_TIER_SEVERE && pct > 60u) pct = 60u;
    else if (tier == THM_TIER_HOT && pct > 75u) pct = 75u;
    if (pct > 100u) pct = 100u;
    uint32_t target_khz = (uint32_t)(((uint64_t)l3_lut->max_khz * pct) / 100u);
    return thm_epss_row_for_cap(l3_lut, target_khz);
}

// Change-gated IORegistry telemetry cache to avoid 18 OSNumber allocations/poll when steady.
struct thm_telemetry_cache {
    int valid;
    int max_cpu_mc;
    int max_gpu_mc;
    enum thm_tier tier;
    uint32_t target_khz[THM_EPSS_DOMAINS];
    uint32_t actual_khz[THM_EPSS_DOMAINS];
    uint32_t lmh_mask;
};

static inline int thm_telemetry_is_dirty(struct thm_telemetry_cache *cache,
                                         int max_cpu_mc, int max_gpu_mc,
                                         enum thm_tier tier,
                                         const uint32_t target_khz[THM_EPSS_DOMAINS],
                                         const uint32_t actual_khz[THM_EPSS_DOMAINS],
                                         uint32_t lmh_mask) {
    if (!cache) return 1;
    int dirty = !cache->valid || cache->tier != tier || cache->lmh_mask != lmh_mask;
    if (!dirty) {
        int dcpu = max_cpu_mc - cache->max_cpu_mc;
        int dgpu = max_gpu_mc - cache->max_gpu_mc;
        if (dcpu < 0) dcpu = -dcpu;
        if (dgpu < 0) dgpu = -dgpu;
        if (dcpu >= 1000 || dgpu >= 1000) dirty = 1;
    }
    if (!dirty) {
        for (unsigned d = 0u; d < THM_EPSS_DOMAINS; ++d) {
            if (target_khz[d] != cache->target_khz[d] || actual_khz[d] != cache->actual_khz[d]) {
                dirty = 1;
                break;
            }
        }
    }
    if (dirty) {
        cache->valid = 1;
        cache->max_cpu_mc = max_cpu_mc;
        cache->max_gpu_mc = max_gpu_mc;
        cache->tier = tier;
        cache->lmh_mask = lmh_mask;
        for (unsigned d = 0u; d < THM_EPSS_DOMAINS; ++d) {
            cache->target_khz[d] = target_khz[d];
            cache->actual_khz[d] = actual_khz[d];
        }
    }
    return dirty;
}


// Step hysteresis for L3 EPSS (0x18590000) demand scaling: instant ramp-up and instant CRITICAL drop,
// but requires THM_L3_DOWN_HYST_SAMPLES consecutive lower samples before stepping down to prevent
// OPP oscillation near cluster frequency thresholds. MMIO writes remain opt-in until silicon-verified.
#define THM_L3_DOWN_HYST_SAMPLES 3u

struct thm_l3_gov_state {
    int initialized;
    unsigned cur_row;
    unsigned down_streak;
};

static inline unsigned thm_epss_l3_step_hyst(struct thm_l3_gov_state *st,
                                             const struct thm_epss_lut *l3_lut,
                                             uint32_t d1_khz, uint32_t d1_max_khz,
                                             uint32_t d2_khz, uint32_t d2_max_khz,
                                             enum thm_tier tier) {
    unsigned raw = thm_epss_l3_target_row(l3_lut, d1_khz, d1_max_khz, d2_khz, d2_max_khz, tier);
    if (!st) return raw;
    if (!st->initialized || tier == THM_TIER_CRITICAL || raw > st->cur_row) {
        st->initialized = 1;
        st->cur_row = raw;
        st->down_streak = 0u;
        return st->cur_row;
    }
    if (raw < st->cur_row) {
        st->down_streak++;
        if (st->down_streak >= THM_L3_DOWN_HYST_SAMPLES) {
            st->cur_row = raw;
            st->down_streak = 0u;
        }
    } else {
        st->down_streak = 0u;
    }
    return st->cur_row;
}

// Strict validation for SM8250 L3 EPSS (0x18590000) LUT before enabling MMIO PERF_STATE writes:
// requires enabled bit, 2..40 rows, 300..1900 MHz plausible bounds, and monotonic non-decreasing OPPs.
static inline int thm_epss_l3_lut_is_valid(const struct thm_epss_lut *l3_lut, uint32_t enable_reg) {
    if (!l3_lut || (enable_reg & 1u) == 0u) return 0;
    if (l3_lut->count < 2u || l3_lut->count > THM_EPSS_LUT_MAX_ROWS) return 0;
    if (l3_lut->min_khz < 300000u || l3_lut->max_khz > 1900000u) return 0;
    if (l3_lut->max_khz <= l3_lut->min_khz) return 0;
    for (unsigned i = 1u; i < l3_lut->count; ++i) {
        if (l3_lut->freq_khz[i] < l3_lut->freq_khz[i - 1u]) return 0;
    }
    return 1;
}

// Utilization-driven DVFS overlay (instant burst-up, 3-poll idle-drop to efficient floor OPP)
// to preserve thermal headroom for Prime (3.187 GHz) under sustained fanless workloads.
// Domain CPU bitmasks on SM8250: d0 Silver = bits [0..3], d1 Gold = bits [4..6], d2 Prime = bit 7.
#define THM_UTIL_IDLE_DROP_SAMPLES 3u
#define THM_UTIL_MASK_SILVER       0x0Fu
#define THM_UTIL_MASK_GOLD         0x70u
#define THM_UTIL_MASK_PRIME        0x80u
#define THM_UTIL_FLOOR_SILVER_KHZ  691200u
#define THM_UTIL_FLOOR_GOLD_KHZ    825600u
#define THM_UTIL_FLOOR_PRIME_KHZ   844800u

struct thm_util_gov_state {
    uint8_t idle_streak[THM_EPSS_DOMAINS];
    uint8_t idle_dropped[THM_EPSS_DOMAINS];
};

static inline void thm_util_governor_step(struct thm_util_gov_state *ust,
                                          struct thm_governor_state *gov,
                                          const struct thm_epss_lut luts[THM_EPSS_DOMAINS],
                                          uint32_t active_cpu_mask) {
    if (!ust || !gov || !luts) return;
    static const uint32_t kDomMask[THM_EPSS_DOMAINS] = {
        THM_UTIL_MASK_SILVER, THM_UTIL_MASK_GOLD, THM_UTIL_MASK_PRIME
    };
    static const uint32_t kIdleFloorKhz[THM_EPSS_DOMAINS] = {
        THM_UTIL_FLOOR_SILVER_KHZ, THM_UTIL_FLOOR_GOLD_KHZ, THM_UTIL_FLOOR_PRIME_KHZ
    };
    for (unsigned d = 0u; d < THM_EPSS_DOMAINS; ++d) {
        if (luts[d].count == 0u) continue;
        if ((active_cpu_mask & kDomMask[d]) != 0u) {
            // Instant burst-up: any active core in domain immediately uses full thermal target.
            ust->idle_streak[d] = 0u;
            ust->idle_dropped[d] = 0u;
            continue;
        }
        if (ust->idle_streak[d] < THM_UTIL_IDLE_DROP_SAMPLES) {
            ust->idle_streak[d]++;
        }
        if (ust->idle_streak[d] >= THM_UTIL_IDLE_DROP_SAMPLES) {
            uint32_t cap = kIdleFloorKhz[d];
            if (gov->target_khz[d] > cap) {
                unsigned row = thm_epss_row_for_cap(&luts[d], cap);
                gov->target_row[d] = row;
                gov->target_khz[d] = luts[d].freq_khz[row];
                ust->idle_dropped[d] = 1u;
            }
        }
    }
}

static inline int thm_util_cpu_to_domain(uint32_t cpu_id) {
    if (cpu_id < 4u) return 0;   // Silver (CPU 0..3)
    if (cpu_id < 7u) return 1;   // Gold (CPU 4..6)
    if (cpu_id == 7u) return 2;  // Prime (CPU 7)
    return -1;
}

static inline uint32_t thm_util_idle_dropped_mask(const struct thm_util_gov_state *ust) {
    if (!ust) return 0u;
    uint32_t mask = 0u;
    for (unsigned d = 0u; d < THM_EPSS_DOMAINS; ++d) {
        if (ust->idle_dropped[d] != 0u) mask |= (1u << d);
    }
    return mask;
}

static inline int thm_util_domain_needs_wake(uint32_t idle_dropped_mask, uint32_t cpu_id) {
    int dom = thm_util_cpu_to_domain(cpu_id);
    if (dom < 0) return 0;
    return (idle_dropped_mask & (1u << (unsigned)dom)) != 0u ? 1 : 0;
}

static inline uint32_t thm_util_domain_cpu_mask(unsigned domain) {
    static const uint32_t kDomMask[THM_EPSS_DOMAINS] = {
        THM_UTIL_MASK_SILVER, THM_UTIL_MASK_GOLD, THM_UTIL_MASK_PRIME
    };
    return (domain < THM_EPSS_DOMAINS) ? kDomMask[domain] : 0u;
}

// Lock-free Dekker + publish-after-write EPSS commit for one CPU domain.
// Closes the race where pipa_thermal_wake_cpu() restores resume_row on an
// idle-exit and thermalThread's in-flight poll then overwrites EPSS with the
// older idle-floor row. Paired with seq_cst OR of pipa_cpu_active_mask and
// seq_cst load of pipa_thermal_idle_dropped_mask in processor_state_update_from_thread().
// Returns 1 if an idle-drop was aborted/rolled back due to concurrent CPU wake, 0 otherwise.
static inline int thm_util_commit_domain_opp(
    unsigned dom,
    struct thm_util_gov_state *ust,
    struct thm_governor_state *gov,
    const struct thm_epss_lut *lut,
    unsigned resume_row,
    volatile uint32_t *idle_dropped_mask,
    const volatile uint32_t *active_cpu_mask,
    void (*write_opp)(void *ctx, unsigned row),
    void *ctx) {
    if (dom >= THM_EPSS_DOMAINS || !gov || !lut || lut->count == 0u || !write_opp) return 0;
    const uint32_t bit = 1u << dom;
    const uint32_t dom_cpus = thm_util_domain_cpu_mask(dom);
    if (resume_row >= lut->count) resume_row = lut->count - 1u;

    if (!ust || !ust->idle_dropped[dom]) {
        if (idle_dropped_mask) {
            __atomic_fetch_and(idle_dropped_mask, ~bit, __ATOMIC_RELEASE);
        }
        unsigned row = gov->target_row[dom];
        if (row >= lut->count) row = lut->count - 1u;
        write_opp(ctx, row);
        return 0;
    }

    if (active_cpu_mask &&
        (__atomic_load_n(active_cpu_mask, __ATOMIC_SEQ_CST) & dom_cpus) != 0u) {
        if (idle_dropped_mask) {
            __atomic_fetch_and(idle_dropped_mask, ~bit, __ATOMIC_ACQ_REL);
        }
        ust->idle_dropped[dom] = 0u;
        ust->idle_streak[dom] = 0u;
        gov->target_row[dom] = resume_row;
        gov->target_khz[dom] = lut->freq_khz[resume_row];
        write_opp(ctx, resume_row);
        return 1;
    }

    unsigned floor_row = gov->target_row[dom];
    if (floor_row >= lut->count) floor_row = lut->count - 1u;
    write_opp(ctx, floor_row);

    if (idle_dropped_mask) {
        __atomic_fetch_or(idle_dropped_mask, bit, __ATOMIC_SEQ_CST);
    }

    if (active_cpu_mask &&
        (__atomic_load_n(active_cpu_mask, __ATOMIC_SEQ_CST) & dom_cpus) != 0u) {
        if (idle_dropped_mask) {
            __atomic_fetch_and(idle_dropped_mask, ~bit, __ATOMIC_ACQ_REL);
        }
        ust->idle_dropped[dom] = 0u;
        ust->idle_streak[dom] = 0u;
        gov->target_row[dom] = resume_row;
        gov->target_khz[dom] = lut->freq_khz[resume_row];
        write_opp(ctx, resume_row);
        return 1;
    }
    return 0;
}

// SM8250 RPMh Bus Clock Manager (BCM) TCS vote encoder for LPDDR5 (MC0) & System Hub (SHUB).
// Encoding matches mainline Linux drivers/interconnect/qcom/bcm-voter.c:
//   bits [13:0]  = x (average bandwidth floor, saturated to 0x3fff)
//   bits [27:14] = y (peak/instantaneous bandwidth floor, saturated to 0x3fff)
//   bit  29      = VALID  (1 when x != 0 || y != 0; matches GpuProbe.cpp & Linux BCM_TCS_CMD_VALID_MASK)
//   bit  30      = COMMIT (1; matches GpuProbe.cpp & Linux BCM_TCS_CMD_COMMIT_MASK)
#define THM_BCM_VCD_MAX_VAL   0x3fffu
#define THM_BCM_VALID_BIT     (1u << 29)
#define THM_BCM_COMMIT_BIT    (1u << 30)
#define THM_SM8250_DDR_MAX_IB_KBPS 44000000u  // 2750 MHz * 16 B/cycle (dual-ch LPDDR5)

static inline uint32_t thm_rpmh_bcm_encode_vote(uint32_t ab_kbps, uint32_t ib_kbps,
                                                uint32_t bus_width_bytes, uint32_t unit_khz) {
    if (bus_width_bytes == 0u || unit_khz == 0u) return 0u;
    uint64_t denom = (uint64_t)bus_width_bytes * (uint64_t)unit_khz;
    uint64_t x = (ab_kbps > 0u) ? (((uint64_t)ab_kbps + denom - 1ULL) / denom) : 0ULL;
    uint64_t y = (ib_kbps > 0u) ? (((uint64_t)ib_kbps + denom - 1ULL) / denom) : 0ULL;
    if (x > THM_BCM_VCD_MAX_VAL) x = THM_BCM_VCD_MAX_VAL;
    if (y > THM_BCM_VCD_MAX_VAL) y = THM_BCM_VCD_MAX_VAL;
    uint32_t cmd = ((uint32_t)x) | (((uint32_t)y) << 14) | THM_BCM_COMMIT_BIT;
    if (x != 0ULL || y != 0ULL) cmd |= THM_BCM_VALID_BIT;
    return cmd;
}

static inline uint32_t thm_ddr_target_ib_kbps(uint32_t d1_khz, uint32_t d1_max_khz,
                                              uint32_t d2_khz, uint32_t d2_max_khz,
                                              enum thm_tier tier) {
    if (tier == THM_TIER_CRITICAL) return 4800000u;  // 300 MHz safe floor
    unsigned p1 = (d1_max_khz > 0u) ? (unsigned)(((uint64_t)d1_khz * 100u) / d1_max_khz) : 100u;
    unsigned p2 = (d2_max_khz > 0u) ? (unsigned)(((uint64_t)d2_khz * 100u) / d2_max_khz) : 100u;
    unsigned pct = (p2 > p1) ? p2 : p1;
    if (tier == THM_TIER_SEVERE && pct > 60u) pct = 60u;
    else if (tier == THM_TIER_HOT && pct > 80u) pct = 80u;
    if (pct < 20u) pct = 20u;
    if (pct > 100u) pct = 100u;
    return (uint32_t)(((uint64_t)THM_SM8250_DDR_MAX_IB_KBPS * pct) / 100u);
}

// ============================================================================
// 5. TSENS Hardware Threshold IRQ Readiness, Safe SROT Mask & Aux Thermistors
// ============================================================================

// GIC INTIDs (32 + SPI) from sm8250.dtsi / pipa.dts:
#define THM_TSENS0_IRQ_UPLOW_INTID      (32u + THM_TSENS0_IRQ_UPLOW_SPI)  // 538
#define THM_TSENS1_IRQ_UPLOW_INTID      (32u + THM_TSENS1_IRQ_UPLOW_SPI)  // 539
#define THM_TSENS0_IRQ_CRIT_INTID       (32u + THM_TSENS0_IRQ_CRIT_SPI)   // 540
#define THM_TSENS1_IRQ_CRIT_INTID       (32u + THM_TSENS1_IRQ_CRIT_SPI)   // 541

// Resolve SROT sensor enable mask explicitly; sets *used_fallback = 1 when SROT reads back 0
// so callers log the fallback instead of silently assuming 0xFFFF / 0x01FF.
static inline uint32_t thm_tsens_srot_en_resolve(uint32_t srot_ctrl, uint32_t fallback_mask, int *used_fallback) {
    uint32_t en = (srot_ctrl >> THM_SROT_CTRL_SENSOR_EN_SHIFT) & THM_SROT_CTRL_SENSOR_EN_MASK;
    if (en == 0u) {
        if (used_fallback) *used_fallback = 1;
        return fallback_mask;
    }
    if (used_fallback) *used_fallback = 0;
    return en;
}

// Check whether a TSENS controller's TM_INT_EN register has upper/lower or crit IRQ armed
// and whether any sensors are unmasked.
static inline int thm_tsens_irq_ready(uint32_t tm_int_en, uint32_t uplow_mask, uint32_t crit_mask, uint32_t sensor_mask) {
    if ((tm_int_en & 0x7u) == 0u) return 0;
    uint32_t unmasked = ((~uplow_mask) | (~crit_mask)) & sensor_mask;
    return unmasked != 0u ? 1 : 0;
}

// Return maximum temperature across CPU, GPU, and all SoC (MEM/WLAN/Video/Camera/AOSS TSENS1) hotspots.
static inline int32_t thm_max_temp_mc(int32_t cpu_mc, int32_t gpu_mc, int32_t soc_mc) {
    int32_t m = cpu_mc;
    if (gpu_mc > m) m = gpu_mc;
    if (soc_mc > m) m = soc_mc;
    return m;
}

// PMIC die (PM8150B SPMI ADC) & board skin thermistor telemetry abstraction with safe fallback.
#define THM_AUX_MIN_MC                  (-30000)
#define THM_AUX_MAX_MC                  125000

struct thm_aux_therms {
    int pmic_die_valid;
    int32_t pmic_die_mc;
    int skin_valid;
    int32_t skin_mc;
};

static inline int thm_aux_plausible_mc(int32_t mc) {
    return (mc >= THM_AUX_MIN_MC && mc <= THM_AUX_MAX_MC) ? 1 : 0;
}

static inline void thm_aux_update_pmic_die(struct thm_aux_therms *aux, int read_ok, int32_t mc) {
    if (!aux) return;
    if (read_ok && thm_aux_plausible_mc(mc)) {
        aux->pmic_die_valid = 1;
        aux->pmic_die_mc = mc;
    } else {
        aux->pmic_die_valid = 0;
    }
}

static inline void thm_aux_update_skin(struct thm_aux_therms *aux, int read_ok, int32_t mc) {
    if (!aux) return;
    if (read_ok && thm_aux_plausible_mc(mc)) {
        aux->skin_valid = 1;
        aux->skin_mc = mc;
    } else {
        aux->skin_valid = 0;
    }
}

// ============================================================================
// 6. PM8150 / PM8150B SPMI Arbiter v5 & ADC5 (qcom-spmi-adc5.c, qcom-vadc-common.c)
// ============================================================================

// SM8250 SPMI PMIC Arbiter v5 register windows (matches RtcPowerBoard.h / PipaRtcPower.cpp).
#define THM_SPMI_CORE_BASE              0x0C440000ULL
#define THM_SPMI_CHNLS_BASE             0x0C600000ULL
#define THM_SPMI_OBSRVR_BASE            0x0E600000ULL
#define THM_SPMI_CNFG_BASE              0x0C40A000ULL
#define THM_SPMI_CORE_SIZE              0x00004000ULL
#define THM_SPMI_CNFG_SIZE              0x00002000ULL
#define THM_SPMI_APID_MAP_OFF           0x0900u
#define THM_SPMI_CNFG_OWNER_OFF         0x0700u
#define THM_SPMI_MAX_APIDS              512u
#define THM_SPMI_OBS_STRIDE             0x0080ULL
#define THM_SPMI_CHNL_STRIDE            0x10000ULL
#define THM_SPMI_CMD_OFF                0x00u
#define THM_SPMI_STATUS_OFF             0x08u
#define THM_SPMI_WDATA0_OFF             0x10u
#define THM_SPMI_RDATA0_OFF             0x18u
#define THM_SPMI_STATUS_DONE            (1u << 0)
#define THM_SPMI_STATUS_ERR_MASK        0xFF00u

// PM8150 (USID 0) and PM8150B (USID 2) VADC/ADC5 peripheral IDs:
#define THM_ADC5_PPID_PM8150            0x0031u
#define THM_ADC5_PPID_PM8150B           0x0231u

// ADC5 register offsets (mainline drivers/iio/adc/qcom-spmi-adc5.c):
#define THM_ADC5_REG_STATUS1            0x08u
#define THM_ADC5_STATUS1_EOC            (1u << 0)
#define THM_ADC5_REG_DIG_PARAM          0x42u
#define THM_ADC5_REG_FAST_AVG_CTL       0x43u
#define THM_ADC5_REG_CH_SEL_CTL         0x44u
#define THM_ADC5_REG_DELAY_CTL          0x45u
#define THM_ADC5_REG_EN_CTL1            0x46u
#define THM_ADC5_EN_CTL1_EN             (1u << 7)
#define THM_ADC5_REG_CONV_REQ           0x47u
#define THM_ADC5_CONV_REQ_REQ           (1u << 7)
#define THM_ADC5_REG_DATA0              0x50u
#define THM_ADC5_REG_DATA1              0x51u

// ADC5 channel IDs (include/dt-bindings/iio/qcom,spmi-vadc.h):
#define THM_ADC5_CH_DIE_TEMP            0x06u
#define THM_ADC5_CH_XO_THERM            0x4Cu
#define THM_ADC5_CH_QUIET_THERM         0x4Eu

// ADC5 full-scale calibration reference (1:1 prescale, 1875 mV reference, 15-bit signed / 0x4000 full-scale):
#define THM_ADC5_VREF_UV                1875000ULL
#define THM_ADC5_FULL_SCALE             0x4000ULL
#define THM_ADC5_NTC_PULLUP_OHM         100000u

static inline uint32_t thm_spmi_read_cmd(uint8_t reg) {
    return (1u << 27) | ((uint32_t)reg << 4);
}

static inline uint32_t thm_spmi_write_cmd(uint8_t reg) {
    return (uint32_t)reg << 4;
}

static inline int thm_spmi_apid_is_ee0(uint32_t cnfg_owner_reg) {
    return ((cnfg_owner_reg & 7u) == 0u) ? 1 : 0;
}

// Convert PM8150/PM8150B ADC5 DIE_TEMP raw 16-bit code to milliCelsius (qcom-vadc-common.c).
// At 25.0 C: v_uv = 596300 uV -> temp_mc = 298150 - 273150 = 25000 mC.
static inline int32_t thm_adc5_die_temp_mc(uint16_t raw) {
    uint64_t v_uv = ((uint64_t)raw * THM_ADC5_VREF_UV) / THM_ADC5_FULL_SCALE;
    return (int32_t)(v_uv / 2ULL) - 273150;
}

// Ratio-metric 100k NTC resistance from ADC5 raw code (returns 0 on open/short/invalid code).
static inline uint32_t thm_adc5_ntc_r_ohm(uint16_t raw, uint32_t pullup_ohm) {
    if (raw == 0u || raw >= THM_ADC5_FULL_SCALE || pullup_ohm == 0u) return 0u;
    uint64_t num = (uint64_t)pullup_ohm * (uint64_t)raw;
    uint64_t den = THM_ADC5_FULL_SCALE - (uint64_t)raw;
    return (uint32_t)(num / den);
}

// Piecewise-linear conversion for 100k NTC thermistor (104EF/104FB) with 100k pull-up (qcom-vadc-common.c).
// Returns THM_AUX_MIN_MC - 1 on open/short/out-of-range raw codes.
static inline int32_t thm_adc5_ntc_temp_mc(uint16_t raw) {
    uint32_t r_ohm = thm_adc5_ntc_r_ohm(raw, THM_ADC5_NTC_PULLUP_OHM);
    if (r_ohm == 0u) return THM_AUX_MIN_MC - 1;
    struct ntc_pt { uint32_t r_ohm; int32_t temp_mc; };
    static const struct ntc_pt kTbl[] = {
        { 1796000u, -30000 },
        {  970700u, -20000 },
        {  553300u, -10000 },
        {  326500u,      0 },
        {  199000u,  10000 },
        {  124900u,  20000 },
        {  100000u,  25000 },
        {   80570u,  30000 },
        {   53270u,  40000 },
        {   36030u,  50000 },
        {   24880u,  60000 },
        {   17520u,  70000 },
        {   12580u,  80000 },
        {    9177u,  90000 },
        {    6800u, 100000 },
        {    5112u, 110000 },
        {    3893u, 120000 },
        {    3417u, 125000 },
    };
    const unsigned n = (unsigned)(sizeof(kTbl) / sizeof(kTbl[0]));
    if (r_ohm > kTbl[0].r_ohm || r_ohm < kTbl[n - 1u].r_ohm) {
        return THM_AUX_MIN_MC - 1;
    }
    for (unsigned i = 1u; i < n; ++i) {
        if (r_ohm >= kTbl[i].r_ohm) {
            uint64_t r_hi = kTbl[i - 1u].r_ohm;
            uint64_t r_lo = kTbl[i].r_ohm;
            int64_t t_lo = kTbl[i - 1u].temp_mc;
            int64_t t_hi = kTbl[i].temp_mc;
            return (int32_t)(t_lo + ((t_hi - t_lo) * (int64_t)(r_hi - r_ohm)) / (int64_t)(r_hi - r_lo));
        }
    }
    return kTbl[n - 1u].temp_mc;
}

#endif  // PIPA_THERMAL_BOARD_H
