// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for SensorsSleepBoard.h (Xiaomi Pad 6 pipa: SLPI/SSC + Hall lid GPIOs + PSCI 1.0 deep sleep/idle).
// Build & run: cc -std=c11 -O2 -Wall -Wextra -Werror package/SensorsSleepTests.c -o /tmp/sens_tests && /tmp/sens_tests
#include "SensorsSleepBoard.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_le64(uint8_t *p, uint64_t v) {
    put_le32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    put_le32(p + 4, (uint32_t)(v >> 32));
}

static int g_hook_log[32];
static unsigned g_hook_log_len;
static int g_hook_fail_id = -1;

static int test_hook_suspend(void *ctx) {
    int id = *(const int *)ctx;
    if (id == g_hook_fail_id) return -19;
    g_hook_log[g_hook_log_len++] = id;
    return 0;
}

static int test_hook_resume(void *ctx) {
    int id = *(const int *)ctx;
    g_hook_log[g_hook_log_len++] = 100 + id;
    return 0;
}

static int g_pm_log[32];
static unsigned g_pm_log_len;
static int g_pm_bt_fail;

static int pm_test_disp(int on) { g_pm_log[g_pm_log_len++] = on ? 200 : 100; return 0; }
static int pm_test_bl(int s)    { g_pm_log[g_pm_log_len++] = s ? 101 : 201; return 0; }
static int pm_test_ws(void)     { g_pm_log[g_pm_log_len++] = 102; return 0; }
static int pm_test_wr(void)     { g_pm_log[g_pm_log_len++] = 202; return 0; }
static int pm_test_bs(void)     { g_pm_log[g_pm_log_len++] = 103; return g_pm_bt_fail; }
static int pm_test_br(void)     { g_pm_log[g_pm_log_len++] = 203; return 0; }
static int pm_test_ls(void)     { g_pm_log[g_pm_log_len++] = 104; return 0; }
static int pm_test_lr(void)     { g_pm_log[g_pm_log_len++] = 204; return 0; }
static int pm_test_ps(void)     { g_pm_log[g_pm_log_len++] = 105; return 0; }
static int pm_test_uc(void)     { g_pm_log[g_pm_log_len++] = 205; return 0; }

int main(void) {
    // 1. Verify SLPI/SSC remoteproc, memory, PAS ID, IPCC, and SMEM facts (sm8250.dtsi + pipamainline.dts).
    CHECK(SENS_SLPI_BASE == 0x05c00000ULL && SENS_SLPI_SIZE == 0x4000ULL);
    CHECK(SENS_SLPI_MEM_BASE == 0x88c00000ULL && SENS_SLPI_MEM_SIZE == 0x02f00000ULL);
    CHECK(SENS_SLPI_PAS_ID == 12u && SENS_SLPI_CRASH_SMEM == 424u);
    CHECK(SENS_SLPI_SMP2P_OUT_SMEM == 481u && SENS_SLPI_SMP2P_IN_SMEM == 430u && SENS_SLPI_REMOTE_PID == 3u);
    CHECK(SENS_IPCC_BASE == 0x00408000ULL && SENS_IPCC_GIC_SPI == 229u && SENS_IPCC_INTID == 261u);
    CHECK(SENS_SMEM_BASE == 0x80900000ULL && SENS_QMI_SNS_CLIENT_SVC == 400u);

    // 2. Verify Hall Effect TLMM tile addresses (110/121 NORTH, 136/138 WEST) and active-low debouncing.
    CHECK(SENS_TLMM_BASE + sens_tlmm_ctl(SENS_GPIO_HALL_LID)   == 0x0f96e000ULL);
    CHECK(SENS_TLMM_BASE + sens_tlmm_io(SENS_GPIO_HALL_LID)    == 0x0f96e004ULL);
    CHECK(SENS_TLMM_BASE + sens_tlmm_ctl(SENS_GPIO_HALL_FOLIO) == 0x0f979000ULL);
    CHECK(SENS_TLMM_BASE + sens_tlmm_ctl(SENS_GPIO_HALL_PEN_3) == 0x0f188000ULL);
    CHECK(SENS_TLMM_BASE + sens_tlmm_ctl(SENS_GPIO_HALL_PEN_4) == 0x0f18a000ULL);
    CHECK(sens_hall_is_closed(0u) == 1 && sens_hall_is_closed(1u) == 0);

    int state = 0;
    unsigned cnt = 0;
    CHECK(sens_hall_debounce(1, &state, &cnt) == 0 && state == 0 && cnt == 1u);
    CHECK(sens_hall_debounce(0, &state, &cnt) == 0 && state == 0 && cnt == 0u); // glitch reset
    CHECK(sens_hall_debounce(1, &state, &cnt) == 0);
    CHECK(sens_hall_debounce(1, &state, &cnt) == 0);
    CHECK(sens_hall_debounce(1, &state, &cnt) == 1 && state == 1 && cnt == 0u); // 3 consecutive samples

    // 3. Verify QMI SNS_CLIENT_SVC 7-byte header round-trip.
    struct sens_qmi_hdr h_in = { SENS_QMI_CTL_REQ, 0x1234u, SENS_QMI_MSG_CLIENT_REQ, 0x0042u };
    uint8_t qbuf[16];
    CHECK(sens_qmi_encode_hdr(qbuf, sizeof qbuf, &h_in) == SENS_QMI_HDR_SIZE);
    struct sens_qmi_hdr h_out = {0};
    CHECK(sens_qmi_decode_hdr(qbuf, SENS_QMI_HDR_SIZE, &h_out) == 0);
    CHECK(h_out.ctl_flags == SENS_QMI_CTL_REQ && h_out.txn_id == 0x1234u &&
          h_out.msg_id == SENS_QMI_MSG_CLIENT_REQ && h_out.msg_len == 0x0042u);

    // 4. Verify PSCI 1.0 SMC function IDs, version decode, and extended power-state encoding.
    CHECK(PSCI_FN_VERSION == 0x84000000u && PSCI_FN64_CPU_SUSPEND == 0xC4000001u);
    CHECK(PSCI_FN64_CPU_ON == 0xC4000003u && PSCI_FN_FEATURES == 0x8400000Au);
    CHECK(PSCI_FN64_SYSTEM_SUSPEND == 0xC400000Eu && PSCI_FN64_STAT_RESIDENCY == 0xC4000010u);
    CHECK(psci_version_major(0x00010001u) == 1u && psci_version_minor(0x00010001u) == 1u);
    CHECK(psci_ext_is_powerdown(SM8250_PSCI_WFI_STANDBY) == 0);
    CHECK(psci_ext_is_powerdown(SM8250_PSCI_CPU_PC) == 1 && psci_ext_state_id(SM8250_PSCI_CPU_PC) == 0x4u);
    CHECK(psci_ext_is_powerdown(SM8250_PSCI_CLUSTER_PC) == 1 && psci_ext_state_id(SM8250_PSCI_CLUSTER_PC) == 0x0100C244u);

    // 5. Verify SM8250 CPU/cluster idle selection against exact DTS residency thresholds (3934 / 4488 / 9987 us).
    struct psci_idle_decision dec = {0};
    psci_select_sm8250_idle(0u, 10000u, 0, 1, &dec); // powerdown disabled -> WFI standby
    CHECK(dec.power_state == SM8250_PSCI_WFI_STANDBY && !dec.is_powerdown);

    psci_select_sm8250_idle(0u, 3933u, 1, 1, &dec); // Silver just below 3934 us -> WFI
    CHECK(dec.power_state == SM8250_PSCI_WFI_STANDBY && !dec.is_powerdown);
    psci_select_sm8250_idle(0u, 3934u, 1, 0, &dec); // Silver at 3934 us -> CPU PC
    CHECK(dec.power_state == SM8250_PSCI_CPU_PC && dec.is_powerdown && !dec.is_cluster && dec.entry_latency_us == 360u);

    psci_select_sm8250_idle(7u, 4487u, 1, 1, &dec); // Gold/Prime just below 4488 us -> WFI
    CHECK(dec.power_state == SM8250_PSCI_WFI_STANDBY && !dec.is_powerdown);
    psci_select_sm8250_idle(7u, 4488u, 1, 1, &dec); // Gold/Prime at 4488 us -> CPU PC
    CHECK(dec.power_state == SM8250_PSCI_CPU_PC && dec.is_powerdown && !dec.is_cluster && dec.entry_latency_us == 702u);

    psci_select_sm8250_idle(7u, 9987u, 1, 1, &dec); // Cluster at 9987 us -> Cluster PC
    CHECK(dec.power_state == SM8250_PSCI_CLUSTER_PC && dec.is_powerdown && dec.is_cluster && dec.exit_latency_us == 6562u);

    // 6. Verify 19.2 MHz XO tick conversion and qcom,rpmh-stats (0x0c3f0000) 48-byte record parser.
    CHECK(SLEEP_PDC_BASE == 0x0b220000ULL && SLEEP_AOSS_QMP_BASE == 0x0c300000ULL && SLEEP_RPMH_STATS_BASE == 0x0c3f0000ULL);
    CHECK(sleep_xo_ticks_to_us(19200000ULL) == 1000000ULL);
    CHECK(sleep_xo_ticks_to_us(192000000000ULL) == 10000000000ULL);

    uint8_t rec[SLEEP_RPMH_REC_SIZE];
    memset(rec, 0, sizeof rec);
    put_le32(rec + 0, SLEEP_STAT_TYPE_CXSD);
    put_le32(rec + 4, 42u);
    put_le64(rec + 8, 19200000ULL);
    put_le64(rec + 16, 38400000ULL);
    put_le64(rec + 24, 192000000ULL); // 10 seconds = 10,000,000 us
    struct sleep_rpmh_stat st = {0};
    CHECK(sleep_parse_rpmh_stat(rec, sizeof rec, &st) == 0);
    CHECK(st.stat_type == SLEEP_STAT_TYPE_CXSD && st.count == 42u && st.accumulated_us == 10000000ULL);
    put_le32(rec + 0, 0xDEADBEEFu);
    CHECK(sleep_parse_rpmh_stat(rec, sizeof rec, &st) == -2);

    // 7. Verify low-latency PSCI idle governor (`pipa-sleep-perf=1`, opt-in; balanced remains default).
    struct psci_idle_gov_state gov;
    psci_gov_init(&gov);
    // Balanced profile reproduces exact DTS behavior (cluster sleep at 9987 us).
    psci_gov_select_sm8250_idle(7u, 10000u, 1, 1, PSCI_IDLE_PROFILE_BALANCED, 0, &gov, &dec);
    CHECK(dec.power_state == SM8250_PSCI_CLUSTER_PC && dec.is_cluster && gov.cluster_picks == 1u && gov.cluster_suppressed == 0u);

    // Perf profile under interactive load (short/medium 120 Hz / 60 Hz windows 10..49 ms):
    // must pick fast shallow CPU sleep (0x40000004) instead of stutter-prone cluster sleep (0x4100c244).
    psci_gov_init(&gov);
    psci_gov_select_sm8250_idle(4u, 2000u, 1, 1, PSCI_IDLE_PROFILE_PERF, 0, &gov, &dec);  // < 4488 us -> WFI
    CHECK(dec.power_state == SM8250_PSCI_WFI_STANDBY && !dec.is_powerdown && gov.wfi_picks == 1u);

    psci_gov_select_sm8250_idle(0u, 12000u, 1, 1, PSCI_IDLE_PROFILE_PERF, 0, &gov, &dec); // 12 ms Silver -> shallow 0x40000004
    CHECK(dec.power_state == SM8250_PSCI_CPU_PC && dec.is_powerdown && !dec.is_cluster &&
          dec.exit_latency_us == SM8250_SILVER_EXIT_US && gov.cluster_suppressed == 1u);

    psci_gov_select_sm8250_idle(7u, 49999u, 1, 1, PSCI_IDLE_PROFILE_PERF, 0, &gov, &dec); // just under 50 ms -> shallow 0x40000004
    CHECK(dec.power_state == SM8250_PSCI_CPU_PC && !dec.is_cluster &&
          dec.exit_latency_us == SM8250_GOLD_EXIT_US && gov.cluster_suppressed == 2u);

    // Explicit interactive hint suppresses cluster sleep even on a 100 ms window.
    psci_gov_select_sm8250_idle(7u, 100000u, 1, 1, PSCI_IDLE_PROFILE_PERF, 1, &gov, &dec);
    CHECK(dec.power_state == SM8250_PSCI_CPU_PC && !dec.is_cluster && gov.cluster_suppressed == 3u);

    // Sustained quiet idle (>= 50 ms for SM8250_PERF_DEEP_IDLE_STREAK=4 consecutive entries, no interactive hint)
    // smoothly re-enables deep cluster sleep (0x4100c244) for long idle windows.
    psci_gov_init(&gov);
    psci_gov_record_idle(&gov, 4000u); // start from interactive EWMA = 4 ms
    for (unsigned s = 1u; s < SM8250_PERF_DEEP_IDLE_STREAK; ++s) {
        psci_gov_select_sm8250_idle(7u, 60000u, 1, 1, PSCI_IDLE_PROFILE_PERF, 0, &gov, &dec);
        CHECK(dec.power_state == SM8250_PSCI_CPU_PC && !dec.is_cluster && gov.long_idle_streak == s);
    }
    psci_gov_select_sm8250_idle(7u, 60000u, 1, 1, PSCI_IDLE_PROFILE_PERF, 0, &gov, &dec); // 4th consecutive >= 50 ms
    CHECK(dec.power_state == SM8250_PSCI_CLUSTER_PC && dec.is_cluster && gov.cluster_picks == 1u);

    // A single short interactive wakeup immediately resets the streak and returns to low-latency WFI / shallow sleep.
    psci_gov_select_sm8250_idle(7u, 2000u, 1, 1, PSCI_IDLE_PROFILE_PERF, 0, &gov, &dec);
    CHECK(dec.power_state == SM8250_PSCI_WFI_STANDBY && gov.long_idle_streak == 0u);
    psci_gov_select_sm8250_idle(7u, 60000u, 1, 1, PSCI_IDLE_PROFILE_PERF, 0, &gov, &dec);
    CHECK(dec.power_state == SM8250_PSCI_CPU_PC && !dec.is_cluster && gov.long_idle_streak == 1u);

    // Stateless perf call (gov == NULL) still enforces 50 ms cluster threshold and interactive_hint.
    psci_gov_select_sm8250_idle(7u, 20000u, 1, 1, PSCI_IDLE_PROFILE_PERF, 0, NULL, &dec);
    CHECK(dec.power_state == SM8250_PSCI_CPU_PC && !dec.is_cluster);
    psci_gov_select_sm8250_idle(7u, 50000u, 1, 1, PSCI_IDLE_PROFILE_PERF, 0, NULL, &dec);
    CHECK(dec.power_state == SM8250_PSCI_CLUSTER_PC && dec.is_cluster);
    psci_gov_select_sm8250_idle(7u, 50000u, 1, 1, PSCI_IDLE_PROFILE_PERF, 1, NULL, &dec);
    CHECK(dec.power_state == SM8250_PSCI_CPU_PC && !dec.is_cluster);


    // SLPI QMI SNS_CLIENT_SVC + IMU/ALS + Orientation tests
    uint8_t pbReq[16] = {0};
    size_t pbReqLen = sens_pb_encode_stream_req(1u, 50u, pbReq, sizeof(pbReq));
    CHECK(pbReqLen == 4u && pbReq[1] == 1u && pbReq[3] == 50u);
    uint8_t qmiBuf[32] = {0};
    size_t qmiLen = sens_qmi_pack_req(7u, pbReq, pbReqLen, qmiBuf, sizeof(qmiBuf));
    CHECK(qmiLen == SENS_QMI_HDR_LEN + 3u + pbReqLen);
    CHECK(sens_ipcc_send_word(SENS_IPCC_CLIENT_SLPI, 0u) == (4u << 16));

    // Craft a QMI indication containing accel (0, 1000, 0 mg -> Portrait) and ALS (320 lux)
    uint8_t ind[32] = {
        0x04, 0x01, 0x00, 0x21, 0x00, 16, 0x00,
        0x01, 13, 0x00,
        1, 0,0,0,0, 0xE8,0x03,0x00,0x00, 0,0,0,0
    };
    const uint8_t *outPb = NULL;
    size_t outPbLen = 0;
    CHECK(sens_qmi_parse_ind(ind, 23u, &outPb, &outPbLen) == 0 && outPbLen == 13u);
    struct sens_imu_als_sample smp = {0};
    CHECK(sens_decode_slpi_sample(outPb, outPbLen, &smp) == 0);
    CHECK(smp.accel_mg[1] == 1000 && smp.orient == SENS_ORIENT_PORTRAIT && smp.seq == 1u);

    uint8_t alsPb[5] = { 3, 0x40, 0x01, 0x00, 0x00 };  // 320 lux
    CHECK(sens_decode_slpi_sample(alsPb, sizeof(alsPb), &smp) == 0);
    CHECK(smp.als_lux == 320u && smp.seq == 2u);
    CHECK(sens_orient_from_accel(980, 100, 0) == SENS_ORIENT_LANDSCAPE_LEFT);
    CHECK(sens_orient_from_accel(-980, 100, 0) == SENS_ORIENT_LANDSCAPE_RIGHT);
    CHECK(sens_orient_from_accel(100, 100, 980) == SENS_ORIENT_UNKNOWN);


    // Adaptive Hall polling backoff: 250 ms steady vs 5 ms active (3 * 5 ms = 15 ms Linux 0052 debounce)
    CHECK(sens_hall_poll_interval_ms(0u, 0u) == SENS_HALL_POLL_IDLE_MS);
    CHECK(sens_hall_poll_interval_ms(1u, 0u) == SENS_HALL_POLL_ACTIVE_MS);
    CHECK(sens_hall_poll_interval_ms(0u, 2u) == SENS_HALL_POLL_ACTIVE_MS);
    CHECK(SENS_HALL_DEBOUNCE_SAMPLES * SENS_HALL_POLL_ACTIVE_MS == SENS_HALL_DEBOUNCE_MS);
    CHECK(SENS_TLMM_SUMMARY_INTID == 240u);
    CHECK((sens_tlmm_intr_cfg_both_edges() & SENS_TLMM_INTR_DET_BOTH) == SENS_TLMM_INTR_DET_BOTH);
    CHECK((sens_tlmm_intr_cfg_both_edges() & SENS_TLMM_INTR_TARGET_APSS) == SENS_TLMM_INTR_TARGET_APSS);
    // INTID 240 sharing contract: defer to TouchProbe iff (pipa-touch & 0xff) != 0 && pipa-touch-irq != 0.
    {
        const uint32_t touch_cases[][3] = {
            { 1u,     1u, 1u }, // default ON
            { 5u,     1u, 1u }, // stage 5 touch + IRQ on
            { 10245u, 1u, 1u }, // scripted strokes + stage 5
            { 0u,     1u, 0u }, // pipa-touch=0 -> PipaSensors may attach
            { 5u,     0u, 0u }, // pipa-touch-irq=0 -> PipaSensors may attach
            { 0u,     0u, 0u }, // both off -> PipaSensors may attach
        };
        for (size_t i = 0; i < sizeof(touch_cases) / sizeof(touch_cases[0]); ++i) {
            uint32_t defer = (((touch_cases[i][0] & 0xffu) != 0u) && (touch_cases[i][1] != 0u)) ? 1u : 0u;
            CHECK(defer == touch_cases[i][2]);
        }
    }


    // Dirty-gated telemetry caches for PipaSensors & PipaSleep
    {
        struct sens_telemetry_cache scache = {0};
        CHECK(sens_telemetry_is_dirty(&scache, 0u, 0u, 0x3u) == 1);
        CHECK(sens_telemetry_is_dirty(&scache, 0u, 0u, 0x3u) == 0);
        CHECK(sens_telemetry_is_dirty(&scache, 1u, 0u, 0x3u) == 1);
        struct sleep_telemetry_cache slcache = {0};
        CHECK(sleep_telemetry_is_dirty(&slcache, 0x10001u, 0xfu, 1, 1, 2u, 4u, 100u, 80u, 10u, 10u) == 1);
        CHECK(sleep_telemetry_is_dirty(&slcache, 0x10001u, 0xfu, 1, 1, 2u, 4u, 100u, 80u, 10u, 10u) == 0);
        CHECK(sleep_telemetry_is_dirty(&slcache, 0x10001u, 0xfu, 1, 1, 2u, 4u, 101u, 80u, 10u, 10u) == 1);
    }

    // 8. Wakeup-source accounting (power key, lid Hall GPIO 110, RTC alarm, Nanosic GPIO 46, folio Hall GPIO 121).
    {
        CHECK(SLEEP_GPIO_NANOSIC_STATUS == 46u);
        struct sleep_wakeup_stats ws;
        sleep_wakeup_init(&ws, SLEEP_WAKE_POWER_KEY | SLEEP_WAKE_LID_HALL | SLEEP_WAKE_RTC_ALARM | SLEEP_WAKE_NANOSIC);
        CHECK(sleep_wakeup_is_allowed(&ws, SLEEP_WAKE_LID_HALL) == 1);
        CHECK(sleep_wakeup_is_allowed(&ws, SLEEP_WAKE_FOLIO_HALL) == 0);
        CHECK(sleep_wakeup_record(&ws, SLEEP_WAKE_FOLIO_HALL) == 0 && ws.ignored_wakes == 1u && ws.total_wakes == 0u);
        CHECK(sleep_wakeup_record(&ws, SLEEP_WAKE_POWER_KEY) == 1 && ws.last_source == SLEEP_WAKE_POWER_KEY);
        CHECK(sleep_wakeup_record(&ws, SLEEP_WAKE_LID_HALL) == 1 && ws.per_source[1] == 1u);
        CHECK(sleep_wakeup_record(&ws, SLEEP_WAKE_RTC_ALARM) == 1 && ws.per_source[2] == 1u);
        CHECK(sleep_wakeup_record(&ws, SLEEP_WAKE_NANOSIC) == 1 && ws.per_source[3] == 1u && ws.total_wakes == 4u);
    }

    // 9. Ordered peripheral suspend/resume hook registry (forward suspend, strict reverse resume, rollback on error).
    {
        int ctxs[SLEEP_SUBSYS_COUNT];
        for (int i = 0; i < SLEEP_SUBSYS_COUNT; ++i) ctxs[i] = i;

        struct sleep_hook_registry reg;
        sleep_hooks_init(&reg);
        CHECK(reg.registered_count == 0u && reg.suspended_mask == 0u);
        CHECK(sleep_hooks_register(&reg, SLEEP_SUBSYS_COUNT, "bad", test_hook_suspend, test_hook_resume, NULL) == -1);
        for (int i = 0; i < SLEEP_SUBSYS_COUNT; ++i) {
            CHECK(sleep_hooks_register(&reg, (enum sleep_subsys_id)i, "sub",
                                       test_hook_suspend, test_hook_resume, &ctxs[i]) == 0);
        }
        CHECK(reg.registered_count == SLEEP_SUBSYS_COUNT);

        // Full cycle: suspend 0..6, resume 6..0.
        g_hook_log_len = 0u;
        g_hook_fail_id = -1;
        CHECK(sleep_hooks_suspend_all(&reg) == 0);
        CHECK(reg.suspended_mask == ((1u << SLEEP_SUBSYS_COUNT) - 1u));
        CHECK(sleep_hooks_resume_all(&reg) == 0);
        CHECK(reg.suspended_mask == 0u);
        CHECK(g_hook_log_len == 2u * SLEEP_SUBSYS_COUNT);
        for (int i = 0; i < SLEEP_SUBSYS_COUNT; ++i) {
            CHECK(g_hook_log[i] == i);
            CHECK(g_hook_log[SLEEP_SUBSYS_COUNT + i] == 100 + (SLEEP_SUBSYS_COUNT - 1 - i));
        }

        // Failure at USB (2) leaves only 0..1 suspended; resume rolls back 1 then 0.
        g_hook_log_len = 0u;
        g_hook_fail_id = SLEEP_SUBSYS_USB;
        CHECK(sleep_hooks_suspend_all(&reg) == -19);
        CHECK(reg.last_error_subsys == SLEEP_SUBSYS_USB);
        CHECK(reg.suspended_mask == ((1u << SLEEP_SUBSYS_DISPLAY) | (1u << SLEEP_SUBSYS_AUDIO)));
        CHECK(sleep_hooks_resume_all(&reg) == 0);
        CHECK(reg.suspended_mask == 0u);
        CHECK(g_hook_log_len == 4u);
        CHECK(g_hook_log[0] == SLEEP_SUBSYS_DISPLAY && g_hook_log[1] == SLEEP_SUBSYS_AUDIO);
        CHECK(g_hook_log[2] == 100 + SLEEP_SUBSYS_AUDIO && g_hook_log[3] == 100 + SLEEP_SUBSYS_DISPLAY);
    }

    // 10. Strict warm-resume gating for CPU_PC (0x40000004) / CLUSTER_PC (0x4100C244).
    CHECK(psci_can_enter_powerdown(1, 0ULL) == 0);
    CHECK(psci_can_enter_powerdown(1, 0x80000002ULL) == 0); // unaligned PA rejected
    CHECK(psci_can_enter_powerdown(0, 0x80001000ULL) == 0); // powerdown disabled
    CHECK(psci_can_enter_powerdown(1, 0x80001000ULL) == 1); // valid aligned PA
    CHECK(psci_select_safe_suspend_state(SM8250_PSCI_CPU_PC, 1, 0ULL) == SM8250_PSCI_WFI_STANDBY);
    CHECK(psci_select_safe_suspend_state(SM8250_PSCI_CLUSTER_PC, 1, 0x80000001ULL) == SM8250_PSCI_WFI_STANDBY);
    CHECK(psci_select_safe_suspend_state(SM8250_PSCI_CPU_PC, 1, 0x80001000ULL) == SM8250_PSCI_CPU_PC);
    CHECK(psci_select_safe_suspend_state(SM8250_PSCI_CLUSTER_PC, 1, 0x80001000ULL) == SM8250_PSCI_CLUSTER_PC);
    CHECK(psci_select_safe_suspend_state(SM8250_PSCI_WFI_STANDBY, 0, 0ULL) == SM8250_PSCI_WFI_STANDBY);

    // 11. RPMh AOSD/CXSD delta math across suspend/resume.
    {
        struct sleep_rpmh_stat b = { SLEEP_STAT_TYPE_AOSD, 10u, 0ULL, 0ULL, 19200000ULL, 1000000ULL };
        struct sleep_rpmh_stat a = { SLEEP_STAT_TYPE_AOSD, 13u, 0ULL, 0ULL, 57600000ULL, 3000000ULL };
        struct sleep_rpmh_stat bad = { SLEEP_STAT_TYPE_CXSD, 13u, 0ULL, 0ULL, 57600000ULL, 3000000ULL };
        struct sleep_rpmh_delta d = {0};
        CHECK(sleep_rpmh_stat_delta(&b, &a, &d) == 0);
        CHECK(d.count_delta == 3u && d.ticks_delta == 38400000ULL && d.us_delta == 2000000ULL);
        CHECK(sleep_rpmh_stat_delta(&a, &b, &d) == 0 && d.count_delta == 0u && d.ticks_delta == 0ULL);
        CHECK(sleep_rpmh_stat_delta(&b, &bad, &d) == -2);
    }

    // 12. Live SLPI GLINK/QRTR + QMI SNS_CLIENT_IND packing/decoding for ALS & IMU samples.
    {
        struct sens_slpi_glink_state gl;
        sens_slpi_glink_init(&gl, 1);
        CHECK(gl.channel_ready == 1u && gl.slpi_live == 0u && gl.next_txn_id == 1u);

        uint8_t req[32];
        size_t req_len = sens_slpi_build_subscribe_req(&gl, 3u, 5u, req, sizeof req);
        CHECK(req_len > SENS_QMI_HDR_SIZE);
        CHECK(gl.stream_mask == SENS_SLPI_STREAM_ALS && gl.tx_reqs == 1u && gl.next_txn_id == 2u);
        CHECK(sens_slpi_build_subscribe_req(&gl, 1u, 100u, req, sizeof req) > SENS_QMI_HDR_SIZE);
        CHECK(gl.stream_mask == (SENS_SLPI_STREAM_ALS | SENS_SLPI_STREAM_ACCEL));

        // Pack & parse ALS sample (kind 3, 420 lux).
        uint8_t als_pb[5] = { 3u, 0xA4u, 0x01u, 0x00u, 0x00u }; // 420 LE
        uint8_t qmi_pkt[32];
        size_t qmi_len = sens_qmi_pack_ind(7u, als_pb, sizeof als_pb, qmi_pkt, sizeof qmi_pkt);
        CHECK(qmi_len == SENS_QMI_HDR_SIZE + 3u + sizeof als_pb);
        const uint8_t *pb_out = NULL;
        size_t pb_len = 0u;
        CHECK(sens_qmi_parse_ind(qmi_pkt, qmi_len, &pb_out, &pb_len) == 0);
        struct sens_imu_als_sample s = {0};
        uint8_t kind = 0u;
        CHECK(sens_decode_slpi_sample_kind(pb_out, pb_len, &s, &kind) == 0);
        CHECK(kind == 3u && s.als_lux == 420u && s.seq == 1u);

        // Pack & parse Accel sample (kind 1, Z = +1000 mg).
        uint8_t acc_pb[13] = { 1u, 0,0,0,0, 0,0,0,0, 0xE8u,0x03u,0x00u,0x00u };
        qmi_len = sens_qmi_pack_ind(8u, acc_pb, sizeof acc_pb, qmi_pkt, sizeof qmi_pkt);
        CHECK(sens_qmi_parse_ind(qmi_pkt, qmi_len, &pb_out, &pb_len) == 0);
        CHECK(sens_decode_slpi_sample_kind(pb_out, pb_len, &s, &kind) == 0);
        CHECK(kind == 1u && s.accel_mg[2] == 1000 && s.seq == 2u);

        // Pack & parse Gyro sample (kind 2, X = -500 mdps).
        uint8_t gyr_pb[13] = { 2u, 0x0Cu,0xFEu,0xFFu,0xFFu, 0,0,0,0, 0,0,0,0 };
        qmi_len = sens_qmi_pack_ind(9u, gyr_pb, sizeof gyr_pb, qmi_pkt, sizeof qmi_pkt);
        CHECK(sens_qmi_parse_ind(qmi_pkt, qmi_len, &pb_out, &pb_len) == 0);
        CHECK(sens_decode_slpi_sample_kind(pb_out, pb_len, &s, &kind) == 0);
        CHECK(kind == 2u && s.gyro_mdps[0] == -500 && s.seq == 3u);

        // IPCC RX doorbell filter matches only SLPI client (4) + expected signal (QCOM_IPCC_SIGNAL_GLINK_QMP = 0u).
        uint32_t slpi_word = sens_ipcc_send_word(SENS_IPCC_CLIENT_SLPI, 0u);
        uint32_t adsp_word = sens_ipcc_send_word(3u, 0u);
        CHECK(sens_ipcc_recv_is_slpi(slpi_word, 0u) == 1);
        CHECK(sens_ipcc_recv_is_slpi(adsp_word, 0u) == 0);
    }

    // 13. Unified platform suspend/resume orchestrator (0209 USB-C recheck + 0212 LPASS LPI runtime suspend).
    {
        struct pipa_pm_plan sp, rp;
        CHECK(pipa_pm_plan_suspend(&sp) == 0 && sp.count == 5u);
        CHECK(sp.steps[0] == PIPA_PM_STEP_DISPLAY_BACKLIGHT);
        CHECK(sp.steps[1] == PIPA_PM_STEP_WIFI);
        CHECK(sp.steps[2] == PIPA_PM_STEP_BT);
        CHECK(sp.steps[3] == PIPA_PM_STEP_LPASS_LPI);
        CHECK(sp.steps[4] == PIPA_PM_STEP_PSCI_SUSPEND);

        CHECK(pipa_pm_plan_resume(&rp) == 0 && rp.count == 6u);
        CHECK(rp.steps[0] == PIPA_PM_STEP_PSCI_SUSPEND);
        CHECK(rp.steps[1] == PIPA_PM_STEP_LPASS_LPI);
        CHECK(rp.steps[2] == PIPA_PM_STEP_BT);
        CHECK(rp.steps[3] == PIPA_PM_STEP_WIFI);
        CHECK(rp.steps[4] == PIPA_PM_STEP_DISPLAY_BACKLIGHT);
        CHECK(rp.steps[5] == PIPA_PM_STEP_USBC_RECHECK);

        struct pipa_pm_ops ops = {
            pm_test_disp, pm_test_bl, pm_test_ws, pm_test_wr,
            pm_test_bs, pm_test_br, pm_test_ls, pm_test_lr,
            pm_test_ps, pm_test_uc
        };
        struct pipa_pm_state pst;
        pipa_pm_state_init(&pst);

        // Full suspend: BL off(101), Disp off(100), Wi-Fi(102), BT(103), LPASS LPI(104), PSCI(105)
        g_pm_log_len = 0u;
        g_pm_bt_fail = 0;
        CHECK(pipa_pm_execute_suspend(&pst, &ops) == 0);
        CHECK(pst.suspended == 1u && pst.suspend_cycles == 1u && pst.last_error == 0);
        CHECK(g_pm_log_len == 6u);
        CHECK(g_pm_log[0] == 101 && g_pm_log[1] == 100 && g_pm_log[2] == 102 &&
              g_pm_log[3] == 103 && g_pm_log[4] == 104 && g_pm_log[5] == 105);

        // Full resume: LPASS LPI(204), BT(203), Wi-Fi(202), Disp on(200), BL on(201), USB-C recheck(205)
        g_pm_log_len = 0u;
        CHECK(pipa_pm_execute_resume(&pst, &ops) == 0);
        CHECK(pst.suspended == 0u && pst.resume_cycles == 1u && pst.completed_mask == 0u);
        CHECK(g_pm_log_len == 6u);
        CHECK(g_pm_log[0] == 204 && g_pm_log[1] == 203 && g_pm_log[2] == 202 &&
              g_pm_log[3] == 200 && g_pm_log[4] == 201 && g_pm_log[5] == 205);

        // Failure at BT suspend -> rolls back Wi-Fi(202), Disp on(200), BL on(201)
        g_pm_log_len = 0u;
        g_pm_bt_fail = -5;
        CHECK(pipa_pm_execute_suspend(&pst, &ops) == -5);
        CHECK(pst.suspended == 0u && pst.last_error == -5 && pst.last_failed_step == PIPA_PM_STEP_BT);
        CHECK(pst.completed_mask == 0u);
        CHECK(g_pm_log_len == 7u);
        CHECK(g_pm_log[0] == 101 && g_pm_log[1] == 100 && g_pm_log[2] == 102 && g_pm_log[3] == 103 &&
              g_pm_log[4] == 202 && g_pm_log[5] == 200 && g_pm_log[6] == 201);

        // NULL ops must succeed safely (all optional weak hooks absent)
        pipa_pm_state_init(&pst);
        CHECK(pipa_pm_execute_suspend(&pst, NULL) == 0 && pst.suspended == 1u && pst.suspend_cycles == 1u);
        CHECK(pipa_pm_execute_resume(&pst, NULL) == 0 && pst.suspended == 0u && pst.resume_cycles == 1u);
        CHECK(pst.completed_mask == 0u);
    }

    puts("PASS: pipa sensors & PSCI sleep board (SLPI PAS 12, Hall GPIOs 110/121, PSCI 1.0, rpmh-stats delta, wakeup masks, hooks, PM orchestrator, warm-resume gate)");
    return 0;
}
