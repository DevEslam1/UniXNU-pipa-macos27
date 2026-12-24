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

struct mock_epss_race_ctx {
    unsigned writes[8];
    unsigned write_count;
    unsigned last_row;
    unsigned mask_at_first_write;
    int inject_wake_on_first_write;
    volatile uint32_t *idle_dropped_mask;
    volatile uint32_t *active_cpu_mask;
    uint32_t wake_cpu_bit;
    uint32_t wake_dom_bit;
    unsigned wake_resume_row;
};

static void mock_epss_write(void *vctx, unsigned row) {
    struct mock_epss_race_ctx *c = (struct mock_epss_race_ctx *)vctx;
    if (c->write_count == 0u) {
        c->mask_at_first_write = *c->idle_dropped_mask;
    }
    if (c->write_count < 8u) c->writes[c->write_count] = row;
    c->write_count++;
    c->last_row = row;
    if (c->inject_wake_on_first_write && c->write_count == 1u) {
        // Simulate scheduler waking CPU 7 concurrently during EPSS write:
        // sets active bit, clears any prior idle-dropped bit, and writes resume_row
        // right before/as thermalThread writes floor_row.
        __atomic_fetch_or(c->active_cpu_mask, c->wake_cpu_bit, __ATOMIC_SEQ_CST);
        __atomic_fetch_and(c->idle_dropped_mask, ~c->wake_dom_bit, __ATOMIC_ACQ_REL);
    }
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

    // 7. Opt-in Turbo profile (`pipa-thermal-perf=1`) boot-arg resolution:
    {
        unsigned mode = 0u;
        enum thm_profile prof = THM_PROFILE_TURBO;
        // Default (no args): strictly opt-in -> mode=1 (read-only), BALANCED:
        thm_resolve_boot_config(1u, 0, 0u, 0, 0u, &mode, &prof);
        CHECK(mode == 1u && prof == THM_PROFILE_BALANCED);
        // `pipa-thermal-perf=1` alone: promotes to active mode=2, TURBO:
        thm_resolve_boot_config(1u, 0, 1u, 1, 0u, &mode, &prof);
        CHECK(mode == 2u && prof == THM_PROFILE_TURBO);
        // `pipa-perf=1` alone: activates TURBO + mode=2:
        thm_resolve_boot_config(1u, 0, 0u, 0, 1u, &mode, &prof);
        CHECK(mode == 2u && prof == THM_PROFILE_TURBO);
        // Explicit `pipa-thermal-perf=0` overrides `pipa-perf=1`:
        thm_resolve_boot_config(1u, 0, 0u, 1, 1u, &mode, &prof);
        CHECK(mode == 1u && prof == THM_PROFILE_BALANCED);
        // Explicit `pipa-thermal=1 pipa-thermal-perf=1` stays read-only monitor in TURBO:
        thm_resolve_boot_config(1u, 1, 1u, 1, 0u, &mode, &prof);
        CHECK(mode == 1u && prof == THM_PROFILE_TURBO);
        // Explicit `pipa-thermal=0 pipa-thermal-perf=1` stays disabled:
        thm_resolve_boot_config(0u, 1, 1u, 1, 0u, &mode, &prof);
        CHECK(mode == 0u);
    }

    // 8. Turbo profile (`pipa-thermal-perf=1`): full 3.19 GHz Prime / 2.42 GHz Gold < 75 C,
    //    smooth multi-step thermal ramp 75..92 C, and hard safety clamp >= 95 C:
    {
        // Dense realistic SM8250-AC EPSS LUTs (9 rows each) to verify smooth multi-step ramp:
        struct thm_epss_lut dense[THM_EPSS_DOMAINS];
        const uint32_t d0_f[] = {
            0u, (1u<<30)|36u, (1u<<30)|48u, (1u<<30)|56u, (1u<<30)|64u,
            (1u<<30)|74u, (1u<<30)|82u, (1u<<30)|88u, (1u<<30)|94u, (1u<<30)|94u
        };
        const uint32_t d1_f[] = {
            (1u<<30)|37u, (1u<<30)|55u, (1u<<30)|68u, (1u<<30)|77u, (1u<<30)|88u,
            (1u<<30)|98u, (1u<<30)|108u, (1u<<30)|117u, (1u<<30)|126u, (1u<<30)|126u
        };
        const uint32_t d2_f[] = {
            (1u<<30)|44u, (1u<<30)|71u, (1u<<30)|85u, (1u<<30)|100u, (1u<<30)|114u,
            (1u<<30)|128u, (1u<<30)|142u, (1u<<30)|154u, (1u<<30)|166u, (1u<<30)|166u
        };
        thm_epss_parse_lut(d0_f, NULL, 10u, &dense[0]);
        thm_epss_parse_lut(d1_f, NULL, 10u, &dense[1]);
        thm_epss_parse_lut(d2_f, NULL, 10u, &dense[2]);
        CHECK(dense[0].count == 9u && dense[0].max_khz == 1804800u);
        CHECK(dense[1].count == 9u && dense[1].max_khz == 2419200u);
        CHECK(dense[2].count == 9u && dense[2].max_khz == 3187200u);

        struct thm_governor_state tgov;
        memset(&tgov, 0, sizeof(tgov));
        struct thm_snapshot tsnap;
        memset(&tsnap, 0, sizeof(tsnap));
        tsnap.tsens0_valid_mask = (1u << THM_S0_CPU0) | (1u << THM_S0_CPU4_TOP) |
                                  (1u << THM_S0_CPU7_TOP) | (1u << THM_S0_GPU_TOP);
        tsnap.tsens0_mc[THM_S0_CPU0] = 55000;
        tsnap.tsens0_mc[THM_S0_CPU4_TOP] = 62000;
        tsnap.tsens0_mc[THM_S0_GPU_TOP] = 55000;

        // 74.9 C (< 75 C): MUST hold full 3.19 GHz Prime (3187.2 MHz) & 2.42 GHz Gold (2419.2 MHz)!
        tsnap.tsens0_mc[THM_S0_CPU7_TOP] = 74900;
        thm_summarize_snapshot(&tsnap);
        thm_governor_step_profile(&tgov, &tsnap, dense, dom_full, THM_PROFILE_TURBO);
        CHECK(tgov.profile == THM_PROFILE_TURBO && tgov.tier == THM_TIER_NOMINAL);
        CHECK(tgov.target_khz[0] == 1804800u);
        CHECK(tgov.target_khz[1] == 2419200u);
        CHECK(tgov.target_khz[2] == 3187200u);

        // 2-sample upward burst debounce: a single transient 76 C spike holds NOMINAL (3187 MHz):
        tsnap.tsens0_mc[THM_S0_CPU7_TOP] = 76000;
        thm_summarize_snapshot(&tsnap);
        thm_governor_step_profile(&tgov, &tsnap, dense, dom_full, THM_PROFILE_TURBO);
        CHECK(tgov.tier == THM_TIER_NOMINAL && tgov.turbo_up_streak == 1u && tgov.target_khz[2] == 3187200u);
        // Cooling back below 75 C resets burst debounce streak:
        tsnap.tsens0_mc[THM_S0_CPU7_TOP] = 73000;
        thm_summarize_snapshot(&tsnap);
        thm_governor_step_profile(&tgov, &tsnap, dense, dom_full, THM_PROFILE_TURBO);
        CHECK(tgov.tier == THM_TIER_NOMINAL && tgov.turbo_up_streak == 0u);

        // Smooth multi-step ramp 75..94 C (2 consecutive samples per tier step):
        const int ramp_temps[] = { 75000, 78000, 81000, 84000, 87000, 90000, 94000 };
        uint32_t prev_prime = tgov.target_khz[2];
        uint32_t prev_gold  = tgov.target_khz[1];
        unsigned distinct_prime_steps = 0u;
        for (size_t i = 0; i < sizeof(ramp_temps) / sizeof(ramp_temps[0]); ++i) {
            tsnap.tsens0_mc[THM_S0_CPU7_TOP] = ramp_temps[i];
            thm_summarize_snapshot(&tsnap);
            // Apply 2 consecutive polls so sustained temperature commits any tier escalation:
            thm_governor_step_profile(&tgov, &tsnap, dense, dom_full, THM_PROFILE_TURBO);
            thm_governor_step_profile(&tgov, &tsnap, dense, dom_full, THM_PROFILE_TURBO);
            CHECK(tgov.tier >= THM_TIER_WARM && tgov.tier < THM_TIER_CRITICAL);
            CHECK(tgov.target_khz[2] <= prev_prime);
            CHECK(tgov.target_khz[1] <= prev_gold);
            CHECK(tgov.target_row[2] > 0u);  // still ramping smoothly, not hard-clamped yet
            if (tgov.target_khz[2] < prev_prime) distinct_prime_steps++;
            prev_prime = tgov.target_khz[2];
            prev_gold  = tgov.target_khz[1];
        }
        CHECK(distinct_prime_steps >= 5u);
        // At 94 C end of ramp: Prime ~45% (row 1), Gold ~50% (row 1), Silver 65%:
        CHECK(thm_turbo_domain_pct_cap(THM_TIER_SEVERE, 94000, 2u) == 45u);
        CHECK(thm_turbo_domain_pct_cap(THM_TIER_SEVERE, 94000, 1u) == 50u);
        CHECK(thm_turbo_domain_pct_cap(THM_TIER_SEVERE, 94000, 0u) == 65u);
        CHECK(tgov.tier == THM_TIER_SEVERE && tgov.target_row[2] == 1u);

        // >= 95 C: hard safety clamp drops ALL 3 domains IMMEDIATELY on sample 1 (no debounce)!
        tsnap.tsens0_mc[THM_S0_CPU7_TOP] = 95000;
        thm_summarize_snapshot(&tsnap);
        thm_governor_step_profile(&tgov, &tsnap, dense, dom_full, THM_PROFILE_TURBO);
        CHECK(tgov.tier == THM_TIER_CRITICAL);
        CHECK(tgov.target_row[0] == 0u && tgov.target_row[1] == 0u && tgov.target_row[2] == 0u);

        // Hard clamp hysteresis: 91 C stays CRITICAL; 89 C (< 90 C) releases to SEVERE ramp:
        tsnap.tsens0_mc[THM_S0_CPU7_TOP] = 91000;
        thm_summarize_snapshot(&tsnap);
        thm_governor_step_profile(&tgov, &tsnap, dense, dom_full, THM_PROFILE_TURBO);
        CHECK(tgov.tier == THM_TIER_CRITICAL && tgov.target_row[2] == 0u);

        tsnap.tsens0_mc[THM_S0_CPU7_TOP] = 89000;
        thm_summarize_snapshot(&tsnap);
        thm_governor_step_profile(&tgov, &tsnap, dense, dom_full, THM_PROFILE_TURBO);
        CHECK(tgov.tier == THM_TIER_SEVERE && tgov.target_row[2] >= 1u);

        // Ramp exit hysteresis: cooling to 71 C stays WARM; cooling to 69 C (< 70 C) restores full 3.19 GHz boost!
        tsnap.tsens0_mc[THM_S0_CPU7_TOP] = 71000;
        thm_summarize_snapshot(&tsnap);
        thm_governor_step_profile(&tgov, &tsnap, dense, dom_full, THM_PROFILE_TURBO);
        CHECK(tgov.tier == THM_TIER_WARM);

        tsnap.tsens0_mc[THM_S0_CPU7_TOP] = 69000;
        thm_summarize_snapshot(&tsnap);
        thm_governor_step_profile(&tgov, &tsnap, dense, dom_full, THM_PROFILE_TURBO);
        CHECK(tgov.tier == THM_TIER_NOMINAL);
        CHECK(tgov.target_khz[1] == 2419200u && tgov.target_khz[2] == 3187200u);

        // Fail-safe in Turbo mode: 0 valid sensors caps to HOT (never left unchecked at 3.19 GHz):
        thm_governor_step_profile(&tgov, &empty_snap, dense, dom_full, THM_PROFILE_TURBO);
        CHECK(tgov.tier == THM_TIER_HOT && tgov.target_khz[2] < 3187200u);
    }

    // 9. Sustained over-temperature guard (kIOPMOverTemp: SoC >= 108 C or Battery >= 52 C for >= 3 s):
    {
        struct thm_overtemp_state ot = {0, 0, 0};
        // Transient SoC spike (2.5 s) does NOT trip:
        for (int i = 0; i < 10; ++i) CHECK(thm_overtemp_step(&ot, 109000, 35000, 250u) == 0);
        CHECK(ot.active == 0 && ot.trips == 0);
        // Dropping below threshold resets hold timer:
        CHECK(thm_overtemp_step(&ot, 95000, 35000, 250u) == 0 && ot.hold_ms == 0u);
        // Sustained 3.0 s SoC >= 108 C trips ONCE on rising edge:
        for (int i = 0; i < 11; ++i) CHECK(thm_overtemp_step(&ot, 108000, 35000, 250u) == 0);
        CHECK(thm_overtemp_step(&ot, 108000, 35000, 250u) == 1 && ot.active == 1 && ot.trips == 1);
        // Subsequent hot ticks do not re-trigger while active:
        CHECK(thm_overtemp_step(&ot, 110000, 35000, 250u) == 0 && ot.trips == 1);
        // Hysteresis: 105 C stays active; <= 103 C clears & re-arms:
        CHECK(thm_overtemp_step(&ot, 105000, 35000, 250u) == 0 && ot.active == 1);
        CHECK(thm_overtemp_step(&ot, 103000, 35000, 250u) == 0 && ot.active == 0);
        // Sustained Battery >= 52 C for 3 s also trips:
        for (int i = 0; i < 11; ++i) CHECK(thm_overtemp_step(&ot, 60000, 52000, 250u) == 0);
        CHECK(thm_overtemp_step(&ot, 60000, 52000, 250u) == 1 && ot.active == 1 && ot.trips == 2);
    }

    // 10. E-First Thermal Shedding (`cpufreq-e-shed=1`): Silver sheds first at 75..88 C so Gold/Prime stay higher:
    {
        unsigned s_eshed = thm_turbo_domain_pct_cap_eshed(THM_TIER_WARM, 85500, 0u, 1);
        unsigned g_eshed = thm_turbo_domain_pct_cap_eshed(THM_TIER_WARM, 85500, 1u, 1);
        unsigned p_eshed = thm_turbo_domain_pct_cap_eshed(THM_TIER_WARM, 85500, 2u, 1);
        unsigned p_plain = thm_turbo_domain_pct_cap_eshed(THM_TIER_WARM, 85500, 2u, 0);
        CHECK(s_eshed < g_eshed && s_eshed < p_eshed);   // Silver sheds harder than Gold & Prime
        CHECK(p_eshed > p_plain);                        // Prime retains higher clock ceiling with E-shed
        CHECK(thm_turbo_domain_pct_cap_eshed(THM_TIER_CRITICAL, 96000, 2u, 1) == 30u);
    }


    // 11. Adaptive poll interval, L3 EPSS demand scaling, and dirty-gated telemetry cache:
    {
        CHECK(thm_poll_interval_ms(THM_PROFILE_TURBO, THM_TIER_NOMINAL, 68000) == 1500u);
        CHECK(thm_poll_interval_ms(THM_PROFILE_TURBO, THM_TIER_NOMINAL, 76000) == 1000u);
        CHECK(thm_poll_interval_ms(THM_PROFILE_TURBO, THM_TIER_NOMINAL, 80500) == THM_DTS_POLL_PASSIVE_MS);
        CHECK(thm_poll_interval_ms(THM_PROFILE_TURBO, THM_TIER_WARM, 76000) == THM_DTS_POLL_PASSIVE_MS);

        struct thm_epss_lut l3_lut;
        const uint32_t l3_f[] = { 0u, (1u<<30)|36u, (1u<<30)|56u, (1u<<30)|78u, (1u<<30)|78u };
        thm_epss_parse_lut(l3_f, NULL, 5u, &l3_lut);
        CHECK(thm_epss_l3_target_row(&l3_lut, 2419200u, 2419200u, 3187200u, 3187200u, THM_TIER_NOMINAL) == 3u);
        CHECK(thm_epss_l3_target_row(&l3_lut, 710400u, 2419200u, 844800u, 3187200u, THM_TIER_NOMINAL) <= 1u);
        CHECK(thm_epss_l3_target_row(&l3_lut, 2419200u, 2419200u, 3187200u, 3187200u, THM_TIER_CRITICAL) == 0u);
        // L3 hysteresis: instant ramp-up, damped step-down (3 consecutive low samples), instant CRITICAL drop:
        struct thm_l3_gov_state l3st;
        memset(&l3st, 0, sizeof(l3st));
        CHECK(thm_epss_l3_step_hyst(&l3st, &l3_lut, 2419200u, 2419200u, 3187200u, 3187200u, THM_TIER_NOMINAL) == 3u);
        // 1st and 2nd low samples hold row 3 (no oscillation):
        CHECK(thm_epss_l3_step_hyst(&l3st, &l3_lut, 710400u, 2419200u, 844800u, 3187200u, THM_TIER_NOMINAL) == 3u);
        CHECK(thm_epss_l3_step_hyst(&l3st, &l3_lut, 710400u, 2419200u, 844800u, 3187200u, THM_TIER_NOMINAL) == 3u);
        // High sample resets streak:
        CHECK(thm_epss_l3_step_hyst(&l3st, &l3_lut, 2419200u, 2419200u, 3187200u, 3187200u, THM_TIER_NOMINAL) == 3u && l3st.down_streak == 0u);
        // 3 consecutive low samples step down cleanly:
        CHECK(thm_epss_l3_step_hyst(&l3st, &l3_lut, 710400u, 2419200u, 844800u, 3187200u, THM_TIER_NOMINAL) == 3u);
        CHECK(thm_epss_l3_step_hyst(&l3st, &l3_lut, 710400u, 2419200u, 844800u, 3187200u, THM_TIER_NOMINAL) == 3u);
        CHECK(thm_epss_l3_step_hyst(&l3st, &l3_lut, 710400u, 2419200u, 844800u, 3187200u, THM_TIER_NOMINAL) <= 1u);
        // Instant ramp-up on burst:
        CHECK(thm_epss_l3_step_hyst(&l3st, &l3_lut, 2419200u, 2419200u, 3187200u, 3187200u, THM_TIER_NOMINAL) == 3u);
        // Instant drop to row 0 on CRITICAL:
        CHECK(thm_epss_l3_step_hyst(&l3st, &l3_lut, 2419200u, 2419200u, 3187200u, 3187200u, THM_TIER_CRITICAL) == 0u);


        struct thm_telemetry_cache cache;
        memset(&cache, 0, sizeof(cache));
        uint32_t tk[3] = { 1804800u, 2419200u, 3187200u };
        uint32_t ak[3] = { 1804800u, 2419200u, 3187200u };
        CHECK(thm_telemetry_is_dirty(&cache, 52000, 51000, THM_TIER_NOMINAL, tk, ak, 0u) == 1);
        CHECK(thm_telemetry_is_dirty(&cache, 52400, 51500, THM_TIER_NOMINAL, tk, ak, 0u) == 0);
        CHECK(thm_telemetry_is_dirty(&cache, 53100, 51500, THM_TIER_NOMINAL, tk, ak, 0u) == 1);
        CHECK(thm_telemetry_is_dirty(&cache, 53100, 51500, THM_TIER_NOMINAL, tk, ak, 4u) == 1);
        // L3 EPSS LUT validation:
        CHECK(thm_epss_l3_lut_is_valid(&l3_lut, 1u) == 1);
        CHECK(thm_epss_l3_lut_is_valid(&l3_lut, 0u) == 0);  // disabled
        struct thm_epss_lut bad_l3 = l3_lut;
        bad_l3.max_khz = 2500000u;
        CHECK(thm_epss_l3_lut_is_valid(&bad_l3, 1u) == 0);  // out of SM8250 L3 range
        bad_l3 = l3_lut;
        bad_l3.freq_khz[2] = 300000u;
        CHECK(thm_epss_l3_lut_is_valid(&bad_l3, 1u) == 0);  // non-monotonic

        // Utilization-driven DVFS (instant burst-up, 3-poll idle-drop to floor OPP):
        struct thm_util_gov_state ust;
        memset(&ust, 0, sizeof(ust));
        struct thm_governor_state ugov;
        memset(&ugov, 0, sizeof(ugov));
        for (unsigned d = 0u; d < THM_EPSS_DOMAINS; ++d) {
            ugov.target_row[d] = luts[d].count - 1u;
            ugov.target_khz[d] = luts[d].max_khz;
        }
        // Only Prime (bit 7) active; Silver & Gold idle for 2 polls -> hold Turbo
        thm_util_governor_step(&ust, &ugov, luts, THM_UTIL_MASK_PRIME);
        thm_util_governor_step(&ust, &ugov, luts, THM_UTIL_MASK_PRIME);
        CHECK(ugov.target_khz[0] == luts[0].max_khz && ugov.target_khz[1] == luts[1].max_khz && ugov.target_khz[2] == luts[2].max_khz);
        // 3rd consecutive idle poll drops Silver & Gold to efficient floor, keeps Prime at 3187 MHz:
        thm_util_governor_step(&ust, &ugov, luts, THM_UTIL_MASK_PRIME);
        CHECK(ugov.target_khz[0] <= THM_UTIL_FLOOR_SILVER_KHZ && ust.idle_dropped[0] == 1u);
        CHECK(ugov.target_khz[1] <= THM_UTIL_FLOOR_GOLD_KHZ   && ust.idle_dropped[1] == 1u);
        CHECK(ugov.target_khz[2] == luts[2].max_khz           && ust.idle_dropped[2] == 0u);
        // Instant burst-up on Silver+Gold activity:
        for (unsigned d = 0u; d < THM_EPSS_DOMAINS; ++d) {
            ugov.target_row[d] = luts[d].count - 1u;
            ugov.target_khz[d] = luts[d].max_khz;
        }
        thm_util_governor_step(&ust, &ugov, luts, 0xFFu);
        CHECK(ust.idle_streak[0] == 0u && ust.idle_streak[1] == 0u && ugov.target_khz[0] == luts[0].max_khz);

        // RPMh BCM DDR (MC0) bandwidth vote encoder:
        uint32_t ib_full = thm_ddr_target_ib_kbps(2419200u, 2419200u, 3187200u, 3187200u, THM_TIER_NOMINAL);
        uint32_t ib_crit = thm_ddr_target_ib_kbps(2419200u, 2419200u, 3187200u, 3187200u, THM_TIER_CRITICAL);
        CHECK(ib_full == THM_SM8250_DDR_MAX_IB_KBPS && ib_crit == 4800000u);
        uint32_t bcm_cmd = thm_rpmh_bcm_encode_vote(0u, ib_full, 16u, 1000u);
        CHECK(THM_BCM_VALID_BIT == (1u << 29) && THM_BCM_COMMIT_BIT == (1u << 30));
        CHECK((bcm_cmd & THM_BCM_VALID_BIT) != 0u && (bcm_cmd & THM_BCM_COMMIT_BIT) != 0u);
        CHECK(((bcm_cmd >> 14) & THM_BCM_VCD_MAX_VAL) == 2750u);  // 2750 MHz LPDDR5
        CHECK((thm_rpmh_bcm_encode_vote(0u, 0u, 16u, 1000u) & THM_BCM_VALID_BIT) == 0u);
    }

    // De-escalation dwell hysteresis (prevents 250 ms tier 0<->1 flapping on real silicon):
    {
        struct thm_governor_state dgov;
        memset(&dgov, 0, sizeof(dgov));
        dgov.min_cool_samples = 4u;
        struct thm_snapshot hot = snap;
        hot.max_cpu_mc = 83000;
        hot.max_soc_mc = 83000;
        hot.max_gpu_mc = 52000;
        hot.valid_count = 25;
        // 2-poll Turbo upward debounce commits WARM (no single-spike escalation):
        thm_governor_step_profile(&dgov, &hot, luts, NULL, THM_PROFILE_TURBO);
        CHECK(dgov.tier == THM_TIER_NOMINAL && dgov.turbo_up_streak == 1u);
        thm_governor_step_profile(&dgov, &hot, luts, NULL, THM_PROFILE_TURBO);
        CHECK(dgov.tier == THM_TIER_WARM && dgov.cool_streak == 0u && dgov.turbo_up_streak == 0u);
        // 3 cool samples (< 70 C clear) hold WARM (no 250 ms flap):
        struct thm_snapshot cool = hot;
        cool.max_cpu_mc = 69000;
        cool.max_soc_mc = 69000;
        for (unsigned k = 0; k < 3u; ++k) {
            thm_governor_step_profile(&dgov, &cool, luts, NULL, THM_PROFILE_TURBO);
            CHECK(dgov.tier == THM_TIER_WARM && dgov.cool_streak == k + 1u);
        }
        // A warm bounce resets cool_streak:
        thm_governor_step_profile(&dgov, &hot, luts, NULL, THM_PROFILE_TURBO);
        CHECK(dgov.tier == THM_TIER_WARM && dgov.cool_streak == 0u);
        // 4 consecutive cool samples step down cleanly to NOMINAL:
        for (unsigned k = 0; k < 3u; ++k) {
            thm_governor_step_profile(&dgov, &cool, luts, NULL, THM_PROFILE_TURBO);
            CHECK(dgov.tier == THM_TIER_WARM);
        }
        thm_governor_step_profile(&dgov, &cool, luts, NULL, THM_PROFILE_TURBO);
        CHECK(dgov.tier == THM_TIER_NOMINAL && dgov.cool_streak == 0u);
    }

    // Closed-loop LMh feedback & d2 e-shed Phase 1 boundary tests
    {
        CHECK(thm_turbo_domain_pct_cap_eshed(THM_TIER_WARM, 75000, 0u, 1) == 88u);
        CHECK(thm_turbo_domain_pct_cap_eshed(THM_TIER_WARM, 75000, 1u, 1) == 98u);
        CHECK(thm_turbo_domain_pct_cap_eshed(THM_TIER_WARM, 75000, 2u, 1) == 90u);
        CHECK(thm_turbo_domain_pct_cap_eshed(THM_TIER_WARM, 89000, 0u, 1) == 55u);
        CHECK(thm_turbo_domain_pct_cap_eshed(THM_TIER_WARM, 89000, 1u, 1) == 80u);
        CHECK(thm_turbo_domain_pct_cap_eshed(THM_TIER_WARM, 89000, 2u, 1) == 80u);
        struct thm_governor_state lgov;
        memset(&lgov, 0, sizeof(lgov));
        lgov.tier = THM_TIER_NOMINAL;
        lgov.profile = THM_PROFILE_TURBO;
        for (unsigned d = 0; d < THM_EPSS_DOMAINS; ++d) {
            lgov.target_row[d] = luts[d].count - 1u;
            lgov.target_khz[d] = luts[d].max_khz;
            lgov.actual_khz[d] = luts[d].max_khz;
        }
        uint32_t cmp[THM_EPSS_DOMAINS] = { luts[0].max_khz, luts[1].max_khz, luts[2].max_khz };
        // 1. LMh attack: Prime actual clamped to 2841.6 MHz while cmp asks 3187.2 MHz
        lgov.actual_khz[2] = 2841600u;
        thm_lmh_feedback_step(&lgov, luts, cmp);
        CHECK(lgov.lmh_cap_khz[2] == 2841600u);
        CHECK(lgov.target_khz[2] <= 2841600u);
        // 2. Garbage DOMAIN_STATE floor guard (19.2 MHz -> clamped to LUT min)
        struct thm_governor_state fgov = lgov;
        fgov.actual_khz[2] = 19200u;
        thm_lmh_feedback_step(&fgov, luts, cmp);
        CHECK(fgov.lmh_cap_khz[2] == luts[2].min_khz);
        // 3. Gradual 1-row release after THM_LMH_RELEASE_SAMPLES unthrottled polls
        uint32_t cap_before = lgov.lmh_cap_khz[2];
        unsigned r_before = thm_epss_row_for_cap(&luts[2], cap_before);
        lgov.actual_khz[2] = lgov.target_khz[2];
        cmp[2] = lgov.target_khz[2];
        for (unsigned k = 0; k < THM_LMH_RELEASE_SAMPLES - 1u; ++k) {
            thm_lmh_feedback_step(&lgov, luts, cmp);
            CHECK(lgov.lmh_cap_khz[2] == cap_before);
        }
        thm_lmh_feedback_step(&lgov, luts, cmp);
        CHECK(lgov.lmh_cap_khz[2] == luts[2].freq_khz[r_before + 1u] ||
              (r_before + 2u >= luts[2].count && lgov.lmh_cap_khz[2] == 0u));
        // 4. CRITICAL dominance: 95 C hard clamp always forces row 0 regardless of lmh_cap_khz
        struct thm_snapshot crit;
        memset(&crit, 0, sizeof(crit));
        crit.valid_count = 25;
        crit.max_cpu_mc = 95000;
        crit.max_soc_mc = 95000;
        thm_governor_step_profile(&lgov, &crit, luts, NULL, THM_PROFILE_TURBO);
        thm_lmh_feedback_step(&lgov, luts, cmp);
        CHECK(lgov.tier == THM_TIER_CRITICAL);
        CHECK(lgov.target_row[0] == 0u && lgov.target_row[1] == 0u && lgov.target_row[2] == 0u);

        // 5. Demand-gated release: idle 844 MHz polls must NOT clear lmh_cap_khz[2]
        struct thm_governor_state dgov2;
        memset(&dgov2, 0, sizeof(dgov2));
        dgov2.tier = THM_TIER_NOMINAL;
        dgov2.profile = THM_PROFILE_TURBO;
        dgov2.lmh_cap_khz[2] = 2841600u;
        dgov2.actual_khz[2] = 844800u;
        dgov2.target_khz[2] = 844800u;
        uint32_t idle_cmp[THM_EPSS_DOMAINS] = { luts[0].max_khz, luts[1].max_khz, 844800u };
        for (unsigned k = 0; k < THM_LMH_BACKOFF_MAX_POLLS; ++k) {
            thm_lmh_feedback_step_ex(&dgov2, luts, idle_cmp, 40000);
        }
        CHECK(dgov2.lmh_cap_khz[2] == 2841600u && dgov2.lmh_cool_streak[2] == 0u);

        // 6. Warm-state re-probe suppression (>= 68 C holds ceiling)
        dgov2.actual_khz[2] = 2841600u;
        dgov2.target_khz[2] = 2841600u;
        uint32_t ceil_cmp[THM_EPSS_DOMAINS] = { luts[0].max_khz, luts[1].max_khz, 2841600u };
        for (unsigned k = 0; k < THM_LMH_BACKOFF_MAX_POLLS; ++k) {
            thm_lmh_feedback_step_ex(&dgov2, luts, ceil_cmp, 70000);
        }
        CHECK(dgov2.lmh_cap_khz[2] == 2841600u && dgov2.lmh_cool_streak[2] == 0u);

        // 7. Exponential backoff doubling on consecutive LMh hits
        struct thm_governor_state bgov;
        memset(&bgov, 0, sizeof(bgov));
        bgov.tier = THM_TIER_NOMINAL;
        bgov.profile = THM_PROFILE_TURBO;
        bgov.actual_khz[2] = 2841600u;
        bgov.target_khz[2] = luts[2].max_khz;
        uint32_t max_cmp[THM_EPSS_DOMAINS] = { luts[0].max_khz, luts[1].max_khz, luts[2].max_khz };
        thm_lmh_feedback_step_ex(&bgov, luts, max_cmp, 50000);
        thm_lmh_feedback_step_ex(&bgov, luts, max_cmp, 50000);
        CHECK(bgov.lmh_hit_count[2] == 2u);
        CHECK(bgov.lmh_backoff_polls[2] == THM_LMH_RELEASE_SAMPLES * 2u);
        uint32_t bcap = bgov.lmh_cap_khz[2];
        bgov.actual_khz[2] = bcap;
        bgov.target_khz[2] = bcap;
        for (unsigned k = 0; k < (unsigned)(THM_LMH_RELEASE_SAMPLES * 2u) - 1u; ++k) {
            thm_lmh_feedback_step_ex(&bgov, luts, ceil_cmp, 50000);
            CHECK(bgov.lmh_cap_khz[2] == bcap);
        }
        thm_lmh_feedback_step_ex(&bgov, luts, ceil_cmp, 50000);
        CHECK(bgov.lmh_cap_khz[2] != bcap);

        // 8. Boot seed prevents guaranteed cold-boot Prime 3187 -> 2841 lmh=4 trip
        struct thm_governor_state sgov;
        memset(&sgov, 0, sizeof(sgov));
        sgov.tier = THM_TIER_NOMINAL;
        sgov.profile = THM_PROFILE_TURBO;
        thm_lmh_seed_initial_caps(&sgov, luts);
        CHECK(sgov.lmh_cap_khz[2] > 0u && sgov.lmh_cap_khz[2] <= THM_LMH_SEED_PRIME_CAP_KHZ);
        CHECK(sgov.lmh_backoff_polls[2] == THM_LMH_RELEASE_SAMPLES);

        // 9. Silent re-probe sets lmh_reprobing on release, doubles backoff on reject,
        //    and resets hit_count/backoff when a re-probe succeeds (even if cap released to 0).
        uint32_t seed_cap = sgov.lmh_cap_khz[2];
        uint32_t seed_cmp[THM_EPSS_DOMAINS] = { luts[0].max_khz, luts[1].max_khz, seed_cap };
        sgov.actual_khz[2] = seed_cap;
        sgov.target_khz[2] = seed_cap;
        for (unsigned k = 0; k < THM_LMH_RELEASE_SAMPLES; ++k) {
            thm_lmh_feedback_step_ex(&sgov, luts, seed_cmp, 37000);
        }
        CHECK(sgov.lmh_reprobing[2] == 1u);
        CHECK(sgov.lmh_last_cap_khz[2] == seed_cap);
        uint32_t probe_cmp[THM_EPSS_DOMAINS] = { luts[0].max_khz, luts[1].max_khz, luts[2].max_khz };
        sgov.actual_khz[2] = 2841600u;
        sgov.target_khz[2] = luts[2].max_khz;
        thm_lmh_feedback_step_ex(&sgov, luts, probe_cmp, 37000);
        CHECK(sgov.lmh_reprobing[2] == 0u);
        CHECK(sgov.lmh_cap_khz[2] == 2841600u);
        CHECK(sgov.lmh_hit_count[2] == 1u);
        CHECK(sgov.lmh_backoff_polls[2] == THM_LMH_RELEASE_SAMPLES);
        // Second reject doubles backoff to 32
        sgov.lmh_reprobing[2] = 1u;
        thm_lmh_feedback_step_ex(&sgov, luts, probe_cmp, 37000);
        CHECK(sgov.lmh_hit_count[2] == 2u);
        CHECK(sgov.lmh_backoff_polls[2] == THM_LMH_RELEASE_SAMPLES * 2u);
        // Succeeding probe with cap=0 resets hit_count & backoff cleanly
        sgov.lmh_cap_khz[2] = 0u;
        sgov.lmh_reprobing[2] = 1u;
        sgov.actual_khz[2] = luts[2].max_khz;
        sgov.target_khz[2] = luts[2].max_khz;
        thm_lmh_feedback_step_ex(&sgov, luts, probe_cmp, 37000);
        CHECK(sgov.lmh_reprobing[2] == 0u);
        CHECK(sgov.lmh_hit_count[2] == 0u);
        CHECK(sgov.lmh_backoff_polls[2] == THM_LMH_RELEASE_SAMPLES);

        // 10. Safety invariants untouched
        CHECK(THM_TURBO_HARD_CLAMP_MC == 95000);
        CHECK(THM_OVERTEMP_SOC_MC == 108000);

        // 11. TSENS GIC INTIDs 538..541, SROT zero-mask fallback flag, IRQ readiness, max_soc_mc, aux thermistors:
        CHECK(THM_TSENS0_IRQ_UPLOW_INTID == 538u);
        CHECK(THM_TSENS1_IRQ_UPLOW_INTID == 539u);
        CHECK(THM_TSENS0_IRQ_CRIT_INTID == 540u);
        CHECK(THM_TSENS1_IRQ_CRIT_INTID == 541u);
        {
            int fb = 0;
            CHECK(thm_tsens_srot_en_resolve(0u, 0xFFFFu, &fb) == 0xFFFFu && fb == 1);
            CHECK(thm_tsens_srot_en_resolve(0u, 0x01FFu, &fb) == 0x01FFu && fb == 1);
            uint32_t ctrl = (0x00FFu << THM_SROT_CTRL_SENSOR_EN_SHIFT) | THM_SROT_CTRL_TSENS_EN;
            CHECK(thm_tsens_srot_en_resolve(ctrl, 0xFFFFu, &fb) == 0x00FFu && fb == 0);
        }
        CHECK(thm_tsens_irq_ready(0u, 0u, 0u, 0xFFFFu) == 0);
        CHECK(thm_tsens_irq_ready(0x7u, 0xFFFFu, 0xFFFFu, 0xFFFFu) == 0);
        CHECK(thm_tsens_irq_ready(0x2u, 0xFFFEu, 0xFFFFu, 0xFFFFu) == 1);
        CHECK(thm_tsens_irq_ready(0x4u, 0xFFFFu, 0x00FFu, 0x01FFu) == 1);
        // max_soc_mc hotspot dominates CPU/GPU:
        CHECK(thm_max_temp_mc(50000, 48000, 72000) == 72000);
        CHECK(thm_max_temp_mc(65000, 48000, 62000) == 65000);
        CHECK(thm_max_temp_mc(50000, 68000, 62000) == 68000);
        // PMIC die / board skin thermistor abstraction with safe fallback:
        {
            struct thm_aux_therms aux;
            memset(&aux, 0, sizeof(aux));
            thm_aux_update_pmic_die(&aux, 1, 45000);
            CHECK(aux.pmic_die_valid == 1 && aux.pmic_die_mc == 45000);
            thm_aux_update_pmic_die(&aux, 0, 45000);
            CHECK(aux.pmic_die_valid == 0);
            thm_aux_update_pmic_die(&aux, 1, 200000);  // implausible -> invalid
            CHECK(aux.pmic_die_valid == 0);
            thm_aux_update_skin(&aux, 1, 36500);
            CHECK(aux.skin_valid == 1 && aux.skin_mc == 36500);
            thm_aux_update_skin(&aux, 1, -50000);      // implausible -> invalid
            CHECK(aux.skin_valid == 0);
        }
        // PM8150 / PM8150B SPMI Arbiter v5 & ADC5 register/math checks:
        {
            CHECK(THM_ADC5_PPID_PM8150 == 0x0031u);
            CHECK(THM_ADC5_PPID_PM8150B == 0x0231u);
            CHECK(thm_spmi_read_cmd(THM_ADC5_REG_STATUS1) == ((1u << 27) | (0x08u << 4)));
            CHECK(thm_spmi_write_cmd(THM_ADC5_REG_CONV_REQ) == (0x47u << 4));
            CHECK(thm_spmi_apid_is_ee0(0u) == 1);
            CHECK(thm_spmi_apid_is_ee0(1u) == 0);
            CHECK(thm_spmi_apid_is_ee0(8u) == 1); // only low 3 bits encode EE owner
            // 25.0 C: v_uv ~ 596300 uV -> raw ~ (596300 * 16384) / 1875000 = 5210.
            int32_t die25 = thm_adc5_die_temp_mc(5210u);
            CHECK(die25 >= 24500 && die25 <= 25500);
            // Mid-scale (0x2000) with 100k pull-up => R_ntc = 100k => 25.0 C.
            CHECK(thm_adc5_ntc_r_ohm(0x2000u, 100000u) == 100000u);
            CHECK(thm_adc5_ntc_temp_mc(0x2000u) == 25000);
            // Open/short/zero rejected cleanly:
            CHECK(thm_adc5_ntc_r_ohm(0u, 100000u) == 0u);
            CHECK(thm_adc5_ntc_r_ohm(0x4000u, 100000u) == 0u);
            CHECK(!thm_aux_plausible_mc(thm_adc5_ntc_temp_mc(0u)));
            CHECK(!thm_aux_plausible_mc(thm_adc5_ntc_temp_mc(0x4000u)));
        }
    }

        // Item K: util-DVFS scheduler idle-exit wake helpers (domain mapping + dropped mask):
        {
            CHECK(thm_util_cpu_to_domain(0u) == 0);
            CHECK(thm_util_cpu_to_domain(3u) == 0);
            CHECK(thm_util_cpu_to_domain(4u) == 1);
            CHECK(thm_util_cpu_to_domain(6u) == 1);
            CHECK(thm_util_cpu_to_domain(7u) == 2);
            CHECK(thm_util_cpu_to_domain(8u) == -1);
            struct thm_util_gov_state ust;
            memset(&ust, 0, sizeof(ust));
            CHECK(thm_util_idle_dropped_mask(&ust) == 0u);
            CHECK(thm_util_domain_needs_wake(0u, 7u) == 0);
            ust.idle_dropped[1] = 1u;  // Gold idle-dropped
            ust.idle_dropped[2] = 1u;  // Prime idle-dropped
            uint32_t dm = thm_util_idle_dropped_mask(&ust);
            CHECK(dm == ((1u << 1) | (1u << 2)));
            CHECK(thm_util_domain_needs_wake(dm, 0u) == 0); // Silver not dropped
            CHECK(thm_util_domain_needs_wake(dm, 5u) == 1); // Gold dropped -> wake!
            CHECK(thm_util_domain_needs_wake(dm, 7u) == 1); // Prime dropped -> wake!
            CHECK(thm_util_domain_needs_wake(dm, 9u) == 0); // Out-of-range CPU
        }

        // Dekker + publish-after-write race tests (thermalThread vs pipa_thermal_wake_cpu):
        {
            struct thm_epss_lut prime_lut;
            memset(&prime_lut, 0, sizeof(prime_lut));
            prime_lut.count = 4u;
            prime_lut.freq_khz[0] = 844800u;
            prime_lut.freq_khz[1] = 1555200u;
            prime_lut.freq_khz[2] = 2419200u;
            prime_lut.freq_khz[3] = 3187200u;
            prime_lut.min_khz = 844800u;
            prime_lut.max_khz = 3187200u;

            // (a) Normal idle-drop: bit 2 MUST NOT be published before write_opp(floor_row),
            //     and MUST be published after write_opp(floor_row) when CPU 7 stays idle.
            struct thm_util_gov_state ust;
            struct thm_governor_state gov;
            memset(&ust, 0, sizeof(ust));
            memset(&gov, 0, sizeof(gov));
            ust.idle_dropped[2] = 1u;
            ust.idle_streak[2] = THM_UTIL_IDLE_DROP_SAMPLES;
            gov.target_row[2] = 0u;
            gov.target_khz[2] = prime_lut.freq_khz[0];
            volatile uint32_t dropped_mask = 0u;
            volatile uint32_t active_mask = 0x0Fu; // Prime (bit 7) idle
            struct mock_epss_race_ctx rctx;
            memset(&rctx, 0, sizeof(rctx));
            rctx.idle_dropped_mask = &dropped_mask;
            rctx.active_cpu_mask = &active_mask;
            int rolled = thm_util_commit_domain_opp(2u, &ust, &gov, &prime_lut, 3u,
                                                    &dropped_mask, &active_mask,
                                                    mock_epss_write, &rctx);
            CHECK(rolled == 0);
            CHECK(rctx.write_count == 1u && rctx.writes[0] == 0u);
            CHECK((rctx.mask_at_first_write & (1u << 2)) == 0u); // publish-after-write!
            CHECK((dropped_mask & (1u << 2)) != 0u);
            CHECK(ust.idle_dropped[2] == 1u);

            // (b) Pre-write wake race: CPU 7 wakes between thm_util_governor_step and
            //     applyEpssTargets -> floor_row is NEVER written; resume_row (3) is written.
            active_mask = 0x8Fu; // CPU 7 active
            memset(&rctx, 0, sizeof(rctx));
            rctx.idle_dropped_mask = &dropped_mask;
            rctx.active_cpu_mask = &active_mask;
            rolled = thm_util_commit_domain_opp(2u, &ust, &gov, &prime_lut, 3u,
                                                &dropped_mask, &active_mask,
                                                mock_epss_write, &rctx);
            CHECK(rolled == 1);
            CHECK(rctx.write_count == 1u && rctx.writes[0] == 3u && rctx.last_row == 3u);
            CHECK((dropped_mask & (1u << 2)) == 0u);
            CHECK(ust.idle_dropped[2] == 0u && ust.idle_streak[2] == 0u);
            CHECK(gov.target_row[2] == 3u && gov.target_khz[2] == 3187200u);

            // (c) Mid-write wake race: CPU 7 wakes DURING write_opp(floor_row) (the exact
            //     interleaving where pipa_thermal_wake_cpu restored OPP and thermalThread
            //     wrote the stale idle-floor row) -> Dekker re-check detects active CPU 7
            //     and restores resume_row (3) as the final write.
            ust.idle_dropped[2] = 1u;
            ust.idle_streak[2] = THM_UTIL_IDLE_DROP_SAMPLES;
            gov.target_row[2] = 0u;
            gov.target_khz[2] = prime_lut.freq_khz[0];
            dropped_mask = (1u << 2); // stale bit from previous poll
            active_mask = 0x0Fu;      // idle at pre-check
            memset(&rctx, 0, sizeof(rctx));
            rctx.idle_dropped_mask = &dropped_mask;
            rctx.active_cpu_mask = &active_mask;
            rctx.inject_wake_on_first_write = 1;
            rctx.wake_cpu_bit = (1u << 7);
            rctx.wake_dom_bit = (1u << 2);
            rctx.wake_resume_row = 3u;
            rolled = thm_util_commit_domain_opp(2u, &ust, &gov, &prime_lut, 3u,
                                                &dropped_mask, &active_mask,
                                                mock_epss_write, &rctx);
            CHECK(rolled == 1);
            CHECK(rctx.write_count == 2u && rctx.writes[0] == 0u && rctx.writes[1] == 3u);
            CHECK(rctx.last_row == 3u);
            CHECK((dropped_mask & (1u << 2)) == 0u);
            CHECK(ust.idle_dropped[2] == 0u && ust.idle_streak[2] == 0u);
            CHECK(gov.target_row[2] == 3u && gov.target_khz[2] == 3187200u);
        }

    puts("PASS: pipa thermal (SM8250 TSENS v2 25 sensors, IRQ 538-541, EPSS LUT/LMh, L3 hyst, util-DVFS, balanced + turbo E-first shed + aux + kIOPMOverTemp)");
    return 0;
}
