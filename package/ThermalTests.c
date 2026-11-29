// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for ThermalBoard.h (SM8250 TSENS v2 sensors + EPSS dynamic CPUFreq thermal governor).
// Compile & run: cc -std=c11 -Wall -Wextra -Werror ThermalTests.c && ./a.out
#include "ThermalBoard.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

struct mock_tsens_seq {
    uint32_t vals[3];
    unsigned idx;
};

static uint32_t mock_tsens_rd(void *ctx, uint32_t off) {
    (void)off;
    struct mock_tsens_seq *seq = (struct mock_tsens_seq *)ctx;
    uint32_t v = seq->vals[seq->idx < 3u ? seq->idx : 2u];
    seq->idx++;
    return v;
}

static void build_sm8250_luts(struct thm_epss_lut luts[THM_EPSS_DOMAINS]) {
    // Realistic SM8250 EPSS frequency tables (300 MHz alt + 19.2 MHz * L-val):
    // Domain 0 (Silver, Kryo 585 Silver): 300 MHz .. 1804.8 MHz (L=94)
    const uint32_t dom0_f[] = {
        0u, (1u << 30) | 36u, (1u << 30) | 56u, (1u << 30) | 74u, (1u << 30) | 94u, (1u << 30) | 94u
    };
    const uint32_t dom0_v[] = { 600u, 640u, 700u, 780u, 880u, 880u };

    // Domain 1 (Gold, Kryo 585 Gold): 710.4 MHz (L=37) .. 2419.2 MHz (L=126)
    const uint32_t dom1_f[] = {
        (1u << 30) | 37u, (1u << 30) | 55u, (1u << 30) | 77u, (1u << 30) | 102u, (1u << 30) | 126u, (1u << 30) | 126u
    };
    const uint32_t dom1_v[] = { 620u, 680u, 760u, 860u, 960u, 960u };

    // Domain 2 (Gold Prime, Kryo 585 Prime on SM8250-AC / Pad 6): 844.8 MHz (L=44) .. 3187.2 MHz (L=166)
    const uint32_t dom2_f[] = {
        (1u << 30) | 44u, (1u << 30) | 71u, (1u << 30) | 100u, (1u << 30) | 132u, (1u << 30) | 166u, (1u << 30) | 166u
    };
    const uint32_t dom2_v[] = { 640u, 720u, 820u, 940u, 1060u, 1060u };

    thm_epss_parse_lut(dom0_f, dom0_v, 6u, &luts[0]);
    thm_epss_parse_lut(dom1_f, dom1_v, 6u, &luts[1]);
    thm_epss_parse_lut(dom2_f, dom2_v, 6u, &luts[2]);
}

int main(void) {
    // 1. Verify SM8250 TSENS & EPSS physical addresses and IRQs against sm8250.dtsi / pipa.dts:
    CHECK(THM_TSENS0_TM_BASE == 0x0c263000ULL);
    CHECK(THM_TSENS0_SROT_BASE == 0x0c222000ULL);
    CHECK(THM_TSENS0_SENSORS == 16u);
    CHECK(THM_TSENS0_IRQ_UPLOW_SPI == 506u);
    CHECK(THM_TSENS0_IRQ_CRIT_SPI == 508u);
    CHECK(THM_TSENS1_TM_BASE == 0x0c265000ULL);
    CHECK(THM_TSENS1_SROT_BASE == 0x0c223000ULL);
    CHECK(THM_TSENS1_SENSORS == 9u);
    CHECK(THM_TSENS1_IRQ_UPLOW_SPI == 507u);
    CHECK(THM_TSENS1_IRQ_CRIT_SPI == 509u);
    CHECK(THM_EPSS_L3_BASE == 0x18590000ULL);
    CHECK(THM_EPSS_DOM0_BASE == 0x18591000ULL);
    CHECK(THM_EPSS_DOM1_BASE == 0x18592000ULL);
    CHECK(THM_EPSS_DOM2_BASE == 0x18593000ULL);
    CHECK(THM_EPSS_REG_DOMAIN_STATE == 0x020u);
    CHECK(THM_EPSS_REG_FREQ_LUT == 0x100u);
    CHECK(THM_EPSS_REG_VOLT_LUT == 0x200u);
    CHECK(THM_EPSS_REG_PERF_STATE == 0x320u);

    // 2. TSENS v2 12-bit signed deci-Celsius decoding (tsens.c sign_extend32(temp, 11) * 100):
    CHECK(thm_tsens_decode_mc(THM_STATUS_VALID | 425u) == 42500);     // +42.5 C
    CHECK(thm_tsens_decode_mc(THM_STATUS_VALID | 0u) == 0);           // 0.0 C
    CHECK(thm_tsens_decode_mc(THM_STATUS_VALID | 0xff6u) == -1000);   // -1.0 C (-10 deci-C = 0xff6)
    CHECK(thm_tsens_decode_mc(THM_STATUS_VALID | 0xec4u) == -31600);  // -31.6 C (-316 deci-C)
    CHECK(thm_tsens_decode_mc(THM_STATUS_VALID | 0x44cu) == 110000);  // +110.0 C (crit)
    CHECK(thm_tsens_status_valid(THM_STATUS_VALID | 425u) == 1);
    CHECK(thm_tsens_status_valid(425u) == 0);

    // 3. TSENS HW version decoding:
    unsigned maj = 0, min = 0, stp = 0;
    thm_tsens_decode_ver((2u << 28) | (4u << 16) | 3u, &maj, &min, &stp);
    CHECK(maj == 2u && min == 4u && stp == 3u);

    // 4. TSENS 3-sample majority filter (valid fast-path, fallback pair match, unstable rejection):
    struct mock_tsens_seq seq1 = { { THM_STATUS_VALID | 512u, 0u, 0u }, 0u };
    int mc = 0;
    CHECK(thm_tsens_read_sensor_mc(mock_tsens_rd, &seq1, 1u, &mc, NULL) == 0);
    CHECK(mc == 51200 && seq1.idx == 1u);

    struct mock_tsens_seq seq2 = { { 600u, 605u, 605u }, 0u };
    CHECK(thm_tsens_read_sensor_mc(mock_tsens_rd, &seq2, 1u, &mc, NULL) == 0);
    CHECK(mc == 60500 && seq2.idx == 3u);

    struct mock_tsens_seq seq3 = { { 600u, 610u, 620u }, 0u };
    CHECK(thm_tsens_read_sensor_mc(mock_tsens_rd, &seq3, 1u, &mc, NULL) == -1);

    // Implausible value (+200 C) rejected even with VALID bit set:
    struct mock_tsens_seq seq4 = { { THM_STATUS_VALID | 2000u, 0u, 0u }, 0u };
    CHECK(thm_tsens_read_sensor_mc(mock_tsens_rd, &seq4, 1u, &mc, NULL) == -2);

    // 5. EPSS LUT parsing & LMh DOMAIN_STATE decoding:
    struct thm_epss_lut luts[THM_EPSS_DOMAINS];
    build_sm8250_luts(luts);
    CHECK(luts[0].count == 5u && luts[0].min_khz == 300000u && luts[0].max_khz == 1804800u);
    CHECK(luts[1].count == 5u && luts[1].min_khz == 710400u && luts[1].max_khz == 2419200u);
    CHECK(luts[2].count == 5u && luts[2].min_khz == 844800u && luts[2].max_khz == 3187200u);
    CHECK(luts[2].volt_mv[4] == 1060u);
    CHECK(thm_epss_domain_state_khz(126u) == 2419200u);

    // 6. Thermal governor escalation, hysteresis hold, de-escalation, GPU bias, and LMh detection:
    struct thm_governor_state gov;
    memset(&gov, 0, sizeof(gov));
    struct thm_snapshot snap;
    memset(&snap, 0, sizeof(snap));
    snap.tsens0_valid_mask = (1u << THM_S0_CPU0) | (1u << THM_S0_CPU4_TOP) | (1u << THM_S0_CPU7_TOP) | (1u << THM_S0_GPU_TOP);
    snap.tsens0_mc[THM_S0_CPU0] = 45000;
    snap.tsens0_mc[THM_S0_CPU4_TOP] = 48000;
    snap.tsens0_mc[THM_S0_CPU7_TOP] = 52000;
    snap.tsens0_mc[THM_S0_GPU_TOP] = 44000;
    thm_summarize_snapshot(&snap);
    CHECK(snap.valid_count == 4 && snap.max_cpu_mc == 52000 && snap.hottest_sensor_id == (int)THM_S0_CPU7_TOP);

    // Nominal (< 65 C): all 3 domains at top OPP (row 4):
    uint32_t dom_full[3] = { 94u, 126u, 166u };
    thm_governor_step(&gov, &snap, luts, dom_full);
    CHECK(gov.tier == THM_TIER_NOMINAL);
    CHECK(gov.target_row[0] == 4u && gov.target_row[1] == 4u && gov.target_row[2] == 4u);
    CHECK(gov.lmh_throttled[0] == 0 && gov.lmh_throttled[1] == 0 && gov.lmh_throttled[2] == 0);

    // Simulate LMh hardware throttling Prime down to L=100 (1920 MHz) while requesting 3187 MHz:
    uint32_t dom_lmh[3] = { 94u, 126u, 100u };
    thm_governor_step(&gov, &snap, luts, dom_lmh);
    CHECK(gov.lmh_throttled[2] == 1 && gov.actual_khz[2] == 1920000u);

    // Escalate to WARM (66 C): Prime capped <= 80% (2549 MHz -> row 3 = 2534.4 MHz), Gold <= 85% (row 3), Silver 100% (row 4):
    snap.tsens0_mc[THM_S0_CPU7_TOP] = 66000;
    thm_summarize_snapshot(&snap);
    thm_governor_step(&gov, &snap, luts, dom_full);
    CHECK(gov.tier == THM_TIER_WARM);
    CHECK(gov.target_row[0] == 4u && gov.target_row[1] == 3u && gov.target_row[2] == 3u);

    // Hysteresis check: cooling to 62 C stays WARM (clear threshold is < 61 C):
    snap.tsens0_mc[THM_S0_CPU7_TOP] = 62000;
    thm_summarize_snapshot(&snap);
    thm_governor_step(&gov, &snap, luts, dom_full);
    CHECK(gov.tier == THM_TIER_WARM);

    // Cooling to 60 C returns to NOMINAL:
    snap.tsens0_mc[THM_S0_CPU7_TOP] = 60000;
    thm_summarize_snapshot(&snap);
    thm_governor_step(&gov, &snap, luts, dom_full);
    CHECK(gov.tier == THM_TIER_NOMINAL);

    // Escalate straight to CRITICAL (96 C): all domains dropped to floor row 0:
    snap.tsens0_mc[THM_S0_CPU7_TOP] = 96000;
    thm_summarize_snapshot(&snap);
    thm_governor_step(&gov, &snap, luts, dom_full);
    CHECK(gov.tier == THM_TIER_CRITICAL);
    CHECK(gov.target_row[0] == 0u && gov.target_row[1] == 0u && gov.target_row[2] == 0u);

    // GPU +5C bias check: GPU at 81 C (effective 86 C) with cool CPU (50 C) triggers SEVERE:
    memset(&gov, 0, sizeof(gov));
    snap.tsens0_mc[THM_S0_CPU7_TOP] = 50000;
    snap.tsens0_mc[THM_S0_GPU_TOP] = 81000;
    thm_summarize_snapshot(&snap);
    thm_governor_step(&gov, &snap, luts, dom_full);
    CHECK(gov.tier == THM_TIER_SEVERE);

    // Fail-safe check: zero valid TSENS sensors caps to HOT instead of max clocks:
    struct thm_snapshot empty_snap;
    memset(&empty_snap, 0, sizeof(empty_snap));
    gov.tier = THM_TIER_NOMINAL;
    thm_governor_step(&gov, &empty_snap, luts, dom_full);
    CHECK(gov.tier == THM_TIER_HOT);
    CHECK(gov.target_row[2] < 4u);

    puts("PASS: pipa thermal (SM8250 TSENS v2 25 sensors, EPSS LUT/LMh, 5-tier hysteresis governor)");
    return 0;
}
