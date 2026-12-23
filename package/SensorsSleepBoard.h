// SPDX-License-Identifier: BSD-2-Clause-Patent
// pipa (Xiaomi Pad 6, SM8250 "kona") sensors topology (SLPI/SSC + direct HLOS Hall lid GPIOs) and
// PSCI 1.0 deep sleep / CPU idle board facts + pure helpers for PipaSensorsSleep.cpp;
// host-tested by SensorsSleepTests.c.
//
// Honest Hardware Findings (verified from ref_linux/sm8250-xiaomi-pipa-pipamainline.dts & stock dtbo_16.dts):
//   1. Motion / Environment Sensors (IMU accel+gyro, ALS, magnetometer):
//      Xiaomi Pad 6 has NO direct HLOS I2C IMU or ALS nodes. All motion & ambient light sensors sit behind
//      Qualcomm's SLPI / SSC (Snapdragon Sensor Core) remoteproc (`slpi@5c00000`, `slpi_mem@88c00000` 47 MiB,
//      PAS ID 12, firmware `qcom/sm8250/xiaomi/pipa/slpi.mbn`), with PMIC `gpio3` supplying `imu_clkin`
//      (`dtbo_16.dts` L815-835). HLOS accesses IMU/ALS via IPCC (`0x00408000`) -> GLINK/QRTR -> QMI
//      `SNS_CLIENT_SVC` (service ID 400 / 0x190).
//   2. Direct HLOS Hall Effect / Smart Cover Sensors:
//      - `hall_key` (`event-hall-sensor`, `SW_LID`): TLMM GPIO 110 (NORTH, active-low, pull-up, 2 mA, wakeup)
//      - `hall_key1` (secondary folio hall): TLMM GPIO 121 (NORTH, active-low, wakeup)
//      - Pen-dock hall interrupts (read-only telemetry): TLMM GPIOs 136 & 138 (WEST)
//   3. PSCI 1.0 Deep Sleep & CPU Idle (`sm8250.dtsi` L339-372, L694-750, L5065-5112):
//      - `psci` compatible `"arm,psci-1.0"`, method `"smc"`
//      - Silver cores (CPUs 0..3, `little_cpu_sleep_0`): param `0x40000004`, entry 360 us, exit 531 us, min-res 3934 us
//      - Gold/Prime cores (CPUs 4..7, `big_cpu_sleep_0`): param `0x40000004`, entry 702 us, exit 1061 us, min-res 4488 us
//      - Cluster (`cluster_sleep_0`): param `0x4100c244`, entry 3264 us, exit 6562 us, min-res 9987 us
//      - RPMh sleep stats SRAM: `sram@c3f0000` (size 0x400, 19.2 MHz XO ticks)
//
// Sources:
//   - ref_linux/sm8250.dtsi (L339-372 idle-states/domain-idle-states, L694-750 psci, L792 smem, L930-952 smp2p-slpi,
//     L976-983 ipcc, L3085-3145 slpi, L5065-5112 pdc/aoss_qmp/rpmh-stats)
//   - ref_linux/sm8250-xiaomi-pipa-pipamainline.dts (L141-149 event-hall-sensor, L260-263 slpi_mem, L841-842 hall_int3/4,
//     L1283-1286 slpi, L1340-1345 hall_sensor_default, L1435-1495 hall_intr3/4)
//   - pipa_firmware/dtb/dtbo_dts/dtbo_16.dts (L815-835 imu_clkin, L14815-14830 hall_key/hall_key1)
//   - Linux mainline drivers/pinctrl/qcom/pinctrl-sm8250.c (PINGROUP 110/121 NORTH, 136/138 WEST)
//   - Linux mainline drivers/remoteproc/qcom_q6v5_pas.c (`sdm845_slpi_resource_init`: pas_id=12, crash_reason_smem=424)
//   - Linux mainline include/uapi/linux/psci.h (PSCI 1.0 SMC function IDs & extended power-state encoding)
#ifndef PIPA_SENSORS_SLEEP_BOARD_H
#define PIPA_SENSORS_SLEEP_BOARD_H
#include <stddef.h>
#include <stdint.h>

// SLPI / SSC remoteproc & IPC addresses (sm8250.dtsi & sm8250-xiaomi-pipa-pipamainline.dts).
#define SENS_SLPI_BASE              0x05c00000ULL   // slpi: remoteproc@5c00000
#define SENS_SLPI_SIZE              0x4000ULL
#define SENS_SLPI_MEM_BASE          0x88c00000ULL   // pipa slpi_mem@88c00000
#define SENS_SLPI_MEM_SIZE          0x02f00000ULL
#define SENS_SLPI_PAS_ID            12u             // qcom_q6v5_pas.c sdm845_slpi_resource_init
#define SENS_SLPI_CRASH_SMEM        424u
#define SENS_SLPI_SMP2P_OUT_SMEM    481u
#define SENS_SLPI_SMP2P_IN_SMEM     430u
#define SENS_SLPI_REMOTE_PID        3u
#define SENS_SLPI_SMMU_CB1_SID      0x0541u
#define SENS_SLPI_SMMU_CB2_SID      0x0542u
#define SENS_SLPI_SMMU_CB3_SID      0x0543u

#define SENS_IPCC_BASE              0x00408000ULL   // ipcc: mailbox@408000
#define SENS_IPCC_SIZE              0x1000ULL
#define SENS_IPCC_GIC_SPI           229u
#define SENS_IPCC_INTID             (SENS_IPCC_GIC_SPI + 32u)
#define SENS_SMEM_BASE              0x80900000ULL   // smem_mem@80900000

// Qualcomm SSC SEE QMI Sensor Client Service (over GLINK/QRTR to SLPI).
#define SENS_QMI_SNS_CLIENT_SVC     400u            // 0x0190: SNS_CLIENT_SVC_V01
#define SENS_QMI_CTL_REQ            0x00u
#define SENS_QMI_CTL_RESP           0x02u
#define SENS_QMI_CTL_IND            0x04u
#define SENS_QMI_MSG_CLIENT_REQ     0x0020u         // SNS_CLIENT_REQ_V01
#define SENS_QMI_MSG_CLIENT_IND     0x0021u         // SNS_CLIENT_REPORT_IND_V01
#define SENS_QMI_HDR_SIZE           7u

// Direct HLOS Hall Effect GPIOs (TLMM base 0x0f000000: WEST +0x100000, NORTH +0x900000).
#define SENS_TLMM_BASE              0x0f000000ULL
#define SENS_TILE_WEST              0x100000u
#define SENS_TILE_NORTH             0x900000u
#define SENS_GPIO_STRIDE            0x1000u
#define SENS_GPIO_HALL_LID          110u            // NORTH, active-low, SW_LID (event-hall-sensor / hall_key)
#define SENS_GPIO_HALL_FOLIO        121u            // NORTH, active-low (hall_key1)
#define SENS_GPIO_HALL_PEN_3        136u            // WEST (hall_intr3_active)
#define SENS_GPIO_HALL_PEN_4        138u            // WEST (hall_intr4_active)
#define SENS_HALL_DEBOUNCE_SAMPLES  3u

// SM8250 TLMM summary interrupt (tlmm: pinctrl@f100000, GIC SPI 208 -> INTID 240) and per-pin IRQ regs.
#define SENS_TLMM_SUMMARY_SPI       208u
#define SENS_TLMM_SUMMARY_INTID     (SENS_TLMM_SUMMARY_SPI + 32u)
#define SENS_GPIO_INTR_CFG_OFF      0x08u
#define SENS_GPIO_INTR_STATUS_OFF   0x0cu
#define SENS_TLMM_INTR_ENABLE       (1u << 0)
#define SENS_TLMM_INTR_POL_HIGH     (1u << 1)
#define SENS_TLMM_INTR_DET_BOTH     (3u << 2)       // dual-edge detection (lid close + lid open)
#define SENS_TLMM_INTR_RAW_EN       (1u << 4)
#define SENS_TLMM_INTR_TARGET_APSS  (3u << 5)       // route summary IRQ to APSS (HLOS)

static inline uint32_t sens_tlmm_intr_cfg_both_edges(void) {
    return SENS_TLMM_INTR_ENABLE | SENS_TLMM_INTR_POL_HIGH | SENS_TLMM_INTR_DET_BOTH |
           SENS_TLMM_INTR_RAW_EN | SENS_TLMM_INTR_TARGET_APSS;
}

// PSCI 1.0 SMC function IDs (Linux include/uapi/linux/psci.h).
#define PSCI_FN_VERSION             0x84000000u
#define PSCI_FN_CPU_SUSPEND_32      0x84000001u
#define PSCI_FN64_CPU_SUSPEND       0xC4000001u
#define PSCI_FN_CPU_OFF             0x84000002u
#define PSCI_FN64_CPU_ON            0xC4000003u
#define PSCI_FN64_AFFINITY_INFO     0xC4000004u
#define PSCI_FN_SYSTEM_OFF          0x84000008u
#define PSCI_FN_SYSTEM_RESET        0x84000009u
#define PSCI_FN_FEATURES            0x8400000Au
#define PSCI_FN64_SYSTEM_SUSPEND    0xC400000Eu
#define PSCI_FN_SET_SUSPEND_MODE    0x8400000Fu
#define PSCI_FN64_STAT_RESIDENCY    0xC4000010u
#define PSCI_FN64_STAT_COUNT        0xC4000011u

#define PSCI_RET_SUCCESS            0
#define PSCI_RET_NOT_SUPPORTED      (-1)
#define PSCI_RET_INVALID_PARAMS     (-2)
#define PSCI_RET_DENIED             (-3)

// PSCI 1.0 extended power-state format (include/uapi/linux/psci.h L85-88).
#define PSCI_EXT_STATE_ID_MASK      0x0FFFFFFFu
#define PSCI_EXT_STATE_TYPE_SHIFT   30u
#define PSCI_EXT_STATE_POWERDOWN    (1u << PSCI_EXT_STATE_TYPE_SHIFT)

// SM8250 idle-states & domain-idle-states (ref_linux/sm8250.dtsi L339-372, L698-750).
#define SM8250_PSCI_WFI_STANDBY     0x00000000u
#define SM8250_PSCI_CPU_PC          0x40000004u     // little_cpu_sleep_0 & big_cpu_sleep_0
#define SM8250_PSCI_CLUSTER_PC      0x4100C244u     // cluster_sleep_0

#define SM8250_SILVER_ENTRY_US      360u
#define SM8250_SILVER_EXIT_US       531u
#define SM8250_SILVER_MIN_RES_US    3934u

#define SM8250_GOLD_ENTRY_US        702u
#define SM8250_GOLD_EXIT_US         1061u
#define SM8250_GOLD_MIN_RES_US      4488u

#define SM8250_CLUSTER_ENTRY_US     3264u
#define SM8250_CLUSTER_EXIT_US      6562u
#define SM8250_CLUSTER_MIN_RES_US   9987u

#define SM8250_CPU_COUNT            8u
#define SM8250_SILVER_CPU_MAX       3u              // CPUs 0..3 = Kryo 585 Silver, 4..7 = Gold/Prime

// Low-latency PSCI idle governor tuning (`pipa-sleep-perf=1` / `pipa-perf=1`, strictly opt-in; default 0).
// Cluster sleep (`0x4100C244`) carries 3264 us entry + 6562 us exit latency (~9.8 ms total > 120 Hz 8.33 ms frame).
// Under interactive load, the perf governor selects fast shallow CPU sleep (`0x40000004`, 531/1061 us exit)
// and reserves deep cluster sleep (`0x4100C244`) for sustained long idle windows (>= 50 ms for 4+ consecutive entries).
enum psci_idle_profile {
    PSCI_IDLE_PROFILE_BALANCED = 0, // Default DTS thresholds (3934 / 4488 / 9987 us)
    PSCI_IDLE_PROFILE_PERF     = 1, // Low-latency interactive governor (`pipa-sleep-perf=1`)
};

#define SM8250_PERF_CLUSTER_MIN_RES_US      50000u  // 50 ms min idle window before cluster PC (0x4100c244)
#define SM8250_PERF_INTERACTIVE_THRESH_US   16667u  // <= 16.67 ms (60 Hz frame) EWMA idle = interactive load
#define SM8250_PERF_DEEP_IDLE_STREAK        4u      // Consecutive long idle windows required before cluster PC

// Power-management telemetry blocks (ref_linux/sm8250.dtsi L5065-5112).
#define SLEEP_PDC_BASE              0x0b220000ULL
#define SLEEP_PDC_SIZE              0x10000ULL
#define SLEEP_AOSS_QMP_BASE         0x0c300000ULL
#define SLEEP_AOSS_QMP_SIZE         0x400ULL
#define SLEEP_RPMH_STATS_BASE       0x0c3f0000ULL   // qcom,rpmh-stats (AOSD / CXSD records)
#define SLEEP_RPMH_STATS_SIZE       0x400ULL
#define SLEEP_XO_HZ                 19200000ULL     // SM8250 19.2 MHz XO clock

// RPMh stats record layout (Linux drivers/soc/qcom/rpmh_master_stats.c / qcom_stats.c: 48-byte records).
#define SLEEP_RPMH_REC_SIZE         48u
#define SLEEP_STAT_TYPE_AOSD        0x44534F41u     // "AOSD" little-endian
#define SLEEP_STAT_TYPE_CXSD        0x44535843u     // "CXSD" little-endian

struct psci_idle_decision {
    uint32_t power_state;
    uint32_t entry_latency_us;
    uint32_t exit_latency_us;
    uint32_t min_residency_us;
    uint8_t  is_powerdown;
    uint8_t  is_cluster;
};

struct psci_idle_gov_state {
    uint32_t avg_idle_us;        // EWMA of recent expected idle durations (alpha = 1/4)
    uint32_t long_idle_streak;   // Consecutive idle windows >= SM8250_PERF_CLUSTER_MIN_RES_US
    uint32_t wfi_picks;          // Telemetry: 0x00000000 WFI standby selections
    uint32_t shallow_picks;      // Telemetry: 0x40000004 shallow CPU PC selections
    uint32_t cluster_picks;      // Telemetry: 0x4100C244 deep cluster PC selections
    uint32_t cluster_suppressed; // Telemetry: times perf governor kept shallow 0x40000004 instead of 0x4100C244
};

struct sleep_rpmh_stat {
    uint32_t stat_type;
    uint32_t count;
    uint64_t last_entered_ticks;
    uint64_t last_exited_ticks;
    uint64_t accumulated_ticks;
    uint64_t accumulated_us;
};

struct sens_qmi_hdr {
    uint8_t  ctl_flags;
    uint16_t txn_id;
    uint16_t msg_id;
    uint16_t msg_len;
};

static inline uint32_t sens_tlmm_tile(unsigned gpio) {
    return (gpio == SENS_GPIO_HALL_PEN_3 || gpio == SENS_GPIO_HALL_PEN_4)
               ? SENS_TILE_WEST
               : SENS_TILE_NORTH;
}

static inline uint32_t sens_tlmm_ctl(unsigned gpio) {
    return sens_tlmm_tile(gpio) + (uint32_t)gpio * SENS_GPIO_STRIDE;
}

static inline uint32_t sens_tlmm_io(unsigned gpio) {
    return sens_tlmm_ctl(gpio) + 4u;
}

static inline uint32_t sens_pin_input_pullup(void) {
    // func 0 (GPIO), 2 mA drive (0), pull-up (3), OE=0 (input).
    return 3u;
}

// Active-low hall sensor decode: TLMM IO bit 0 == 0 means magnet present (lid closed).
static inline int sens_hall_is_closed(uint32_t tlmm_io_reg) {
    return ((tlmm_io_reg & 1u) == 0u) ? 1 : 0;
}

// Simple N-sample debouncer for active-low hall lid state. Returns 1 if debounced state changed.
static inline int sens_hall_debounce(int raw_closed, int *debounced_closed, unsigned *same_count) {
    if (!debounced_closed || !same_count) return 0;
    if (raw_closed == *debounced_closed) {
        *same_count = 0u;
        return 0;
    }
    if (++(*same_count) >= SENS_HALL_DEBOUNCE_SAMPLES) {
        *debounced_closed = raw_closed;
        *same_count = 0u;
        return 1;
    }
    return 0;
}

// Encode / decode 7-byte QMI message header for SLPI SNS_CLIENT_SVC (service 400).
static inline size_t sens_qmi_encode_hdr(uint8_t *buf, size_t cap, const struct sens_qmi_hdr *h) {
    if (!buf || !h || cap < SENS_QMI_HDR_SIZE) return 0u;
    buf[0] = h->ctl_flags;
    buf[1] = (uint8_t)(h->txn_id & 0xFFu);
    buf[2] = (uint8_t)((h->txn_id >> 8) & 0xFFu);
    buf[3] = (uint8_t)(h->msg_id & 0xFFu);
    buf[4] = (uint8_t)((h->msg_id >> 8) & 0xFFu);
    buf[5] = (uint8_t)(h->msg_len & 0xFFu);
    buf[6] = (uint8_t)((h->msg_len >> 8) & 0xFFu);
    return SENS_QMI_HDR_SIZE;
}

static inline int sens_qmi_decode_hdr(const uint8_t *buf, size_t len, struct sens_qmi_hdr *out) {
    if (!buf || !out || len < SENS_QMI_HDR_SIZE) return -1;
    out->ctl_flags = buf[0];
    out->txn_id    = (uint16_t)((uint16_t)buf[1] | ((uint16_t)buf[2] << 8));
    out->msg_id    = (uint16_t)((uint16_t)buf[3] | ((uint16_t)buf[4] << 8));
    out->msg_len   = (uint16_t)((uint16_t)buf[5] | ((uint16_t)buf[6] << 8));
    return 0;
}

// PSCI version & extended power-state helpers.
static inline unsigned psci_version_major(uint32_t ver) { return (ver >> 16) & 0xFFFFu; }
static inline unsigned psci_version_minor(uint32_t ver) { return ver & 0xFFFFu; }
static inline int psci_ext_is_powerdown(uint32_t state) {
    return (state & PSCI_EXT_STATE_POWERDOWN) ? 1 : 0;
}
static inline uint32_t psci_ext_state_id(uint32_t state) {
    return state & PSCI_EXT_STATE_ID_MASK;
}

// Select the deepest safe SM8250 PSCI idle state for `cpu_id` (0..7) given `expected_idle_us`.
static inline void psci_select_sm8250_idle(unsigned cpu_id, uint32_t expected_idle_us,
                                           int allow_powerdown, int allow_cluster,
                                           struct psci_idle_decision *out) {
    if (!out) return;
    out->power_state      = SM8250_PSCI_WFI_STANDBY;
    out->entry_latency_us = 1u;
    out->exit_latency_us  = 1u;
    out->min_residency_us = 0u;
    out->is_powerdown     = 0u;
    out->is_cluster       = 0u;
    if (!allow_powerdown) return;

    if (allow_cluster && expected_idle_us >= SM8250_CLUSTER_MIN_RES_US) {
        out->power_state      = SM8250_PSCI_CLUSTER_PC;
        out->entry_latency_us = SM8250_CLUSTER_ENTRY_US;
        out->exit_latency_us  = SM8250_CLUSTER_EXIT_US;
        out->min_residency_us = SM8250_CLUSTER_MIN_RES_US;
        out->is_powerdown     = 1u;
        out->is_cluster       = 1u;
        return;
    }

    int is_silver = (cpu_id <= SM8250_SILVER_CPU_MAX);
    uint32_t min_res = is_silver ? SM8250_SILVER_MIN_RES_US : SM8250_GOLD_MIN_RES_US;
    if (expected_idle_us >= min_res) {
        out->power_state      = SM8250_PSCI_CPU_PC;
        out->entry_latency_us = is_silver ? SM8250_SILVER_ENTRY_US : SM8250_GOLD_ENTRY_US;
        out->exit_latency_us  = is_silver ? SM8250_SILVER_EXIT_US  : SM8250_GOLD_EXIT_US;
        out->min_residency_us = min_res;
        out->is_powerdown     = 1u;
        out->is_cluster       = 0u;
    }
}

static inline void psci_gov_init(struct psci_idle_gov_state *gov) {
    if (!gov) return;
    gov->avg_idle_us        = 0u;
    gov->long_idle_streak   = 0u;
    gov->wfi_picks          = 0u;
    gov->shallow_picks      = 0u;
    gov->cluster_picks      = 0u;
    gov->cluster_suppressed = 0u;
}

// Update per-CPU idle history EWMA (alpha = 1/4) and sustained long-idle streak (overflow-safe).
static inline void psci_gov_record_idle(struct psci_idle_gov_state *gov, uint32_t idle_us) {
    if (!gov) return;
    if (gov->avg_idle_us == 0u) {
        gov->avg_idle_us = idle_us;
    } else {
        uint64_t next = ((uint64_t)gov->avg_idle_us * 3ULL + (uint64_t)idle_us) >> 2;
        gov->avg_idle_us = (next > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : (uint32_t)next;
    }
    if (idle_us >= SM8250_PERF_CLUSTER_MIN_RES_US) {
        if (gov->long_idle_streak < 0xFFFFu) gov->long_idle_streak++;
    } else {
        gov->long_idle_streak = 0u;
    }
}

// Governor-aware SM8250 PSCI idle selector:
//   - PSCI_IDLE_PROFILE_BALANCED (default): identical to DTS `psci_select_sm8250_idle()`.
//   - PSCI_IDLE_PROFILE_PERF (`pipa-sleep-perf=1`): keeps interactive bursts in fast shallow CPU PC
//     (`0x40000004`, 531/1061 us exit) and gates deep cluster PC (`0x4100C244`, 6562 us exit) behind
//     `>= 50 ms` idle windows + sustained quiet history (`avg >= 16.67 ms`, `streak >= 4`, `!interactive_hint`).
static inline void psci_gov_select_sm8250_idle(unsigned cpu_id, uint32_t expected_idle_us,
                                               int allow_powerdown, int allow_cluster,
                                               enum psci_idle_profile profile, int interactive_hint,
                                               struct psci_idle_gov_state *gov,
                                               struct psci_idle_decision *out) {
    if (!out) return;
    if (gov) {
        psci_gov_record_idle(gov, expected_idle_us);
    }

    int effective_cluster = allow_cluster;
    int suppressed = 0;
    if (profile == PSCI_IDLE_PROFILE_PERF && allow_powerdown && allow_cluster) {
        int cluster_ready = (!interactive_hint) && (expected_idle_us >= SM8250_PERF_CLUSTER_MIN_RES_US);
        if (cluster_ready && gov) {
            cluster_ready = (gov->avg_idle_us >= SM8250_PERF_INTERACTIVE_THRESH_US) &&
                            (gov->long_idle_streak >= SM8250_PERF_DEEP_IDLE_STREAK);
        }
        if (!cluster_ready) {
            effective_cluster = 0;
            if (expected_idle_us >= SM8250_CLUSTER_MIN_RES_US) {
                suppressed = 1;
            }
        }
    }

    psci_select_sm8250_idle(cpu_id, expected_idle_us, allow_powerdown, effective_cluster, out);

    if (gov) {
        if (suppressed) gov->cluster_suppressed++;
        if (out->is_cluster) gov->cluster_picks++;
        else if (out->is_powerdown) gov->shallow_picks++;
        else gov->wfi_picks++;
    }
}

// Convert SM8250 19.2 MHz XO ticks to microseconds without 64-bit overflow:
// 19,200,000 ticks/s = 19.2 ticks/us = (ticks * 5) / 96.
static inline uint64_t sleep_xo_ticks_to_us(uint64_t ticks) {
    uint64_t q = ticks / 96ULL;
    uint64_t r = ticks % 96ULL;
    return q * 5ULL + (r * 5ULL) / 96ULL;
}

static inline uint32_t sleep_rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t sleep_rd_le64(const uint8_t *p) {
    return (uint64_t)sleep_rd_le32(p) | ((uint64_t)sleep_rd_le32(p + 4) << 32);
}

// Parse one 48-byte qcom,rpmh-stats record (type, count, last_entered, last_exited, accumulated).
static inline int sleep_parse_rpmh_stat(const uint8_t *rec, size_t len, struct sleep_rpmh_stat *out) {
    if (!rec || !out || len < SLEEP_RPMH_REC_SIZE) return -1;
    uint32_t stype = sleep_rd_le32(rec + 0);
    if (stype != SLEEP_STAT_TYPE_AOSD && stype != SLEEP_STAT_TYPE_CXSD) return -2;
    out->stat_type          = stype;
    out->count              = sleep_rd_le32(rec + 4);
    out->last_entered_ticks = sleep_rd_le64(rec + 8);
    out->last_exited_ticks  = sleep_rd_le64(rec + 16);
    out->accumulated_ticks  = sleep_rd_le64(rec + 24);
    out->accumulated_us     = sleep_xo_ticks_to_us(out->accumulated_ticks);
    return 0;
}


// ---- SLPI / SSC QMI SNS_CLIENT_SVC (0x0190) + Protobuf IMU/ALS Framing ----
#ifndef SENS_QMI_MSG_CLIENT_REQ
#define SENS_QMI_MSG_CLIENT_REQ         0x0020u
#endif
#ifndef SENS_QMI_MSG_CLIENT_IND
#define SENS_QMI_MSG_CLIENT_IND         0x0021u
#endif
#define SENS_QMI_TLV_PAYLOAD            0x01u
#define SENS_QMI_HDR_LEN                7u   // flags(1) + txn(2) + msg_id(2) + msg_len(2)

#define SENS_IPCC_PROTOCOL_MPROC        0u
#define SENS_IPCC_CLIENT_SLPI           4u   // qcom-ipcc.h: 3 = LPASS (ADSP), 4 = SLPI (SSC)
#define SENS_IPCC_SEND_DATA_OFF         0x000Cu

enum sens_orient {
    SENS_ORIENT_UNKNOWN = 0,
    SENS_ORIENT_PORTRAIT = 1,
    SENS_ORIENT_PORTRAIT_UPSIDE_DOWN = 2,
    SENS_ORIENT_LANDSCAPE_LEFT = 3,
    SENS_ORIENT_LANDSCAPE_RIGHT = 4,
};

struct sens_imu_als_sample {
    int32_t accel_mg[3];   // X, Y, Z in milli-g (1000 mg = 1 g)
    int32_t gyro_mdps[3];  // X, Y, Z in milli-deg/s
    uint32_t als_lux;      // Ambient light in lux
    enum sens_orient orient;
    uint32_t seq;
};

static inline uint32_t sens_ipcc_send_word(uint16_t client_id, uint16_t sig_id) {
    return ((uint32_t)client_id << 16) | (uint32_t)sig_id;
}

// Pack a minimal QMI SNS_CLIENT_REQ (TLV 0x01 = protobuf payload) into `out`.
static inline size_t sens_qmi_pack_req(uint16_t txn_id, const uint8_t *pb, size_t pb_len,
                                       uint8_t *out, size_t out_cap) {
    if (!pb || !out || pb_len == 0u || pb_len > 0xFFFCu) return 0u;
    const size_t tlv_len = 3u + pb_len;
    const size_t total = SENS_QMI_HDR_LEN + tlv_len;
    if (total > out_cap) return 0u;
    out[0] = 0x00u;  // QMI Request
    out[1] = (uint8_t)(txn_id & 0xFFu);
    out[2] = (uint8_t)((txn_id >> 8) & 0xFFu);
    out[3] = (uint8_t)(SENS_QMI_MSG_CLIENT_REQ & 0xFFu);
    out[4] = (uint8_t)((SENS_QMI_MSG_CLIENT_REQ >> 8) & 0xFFu);
    out[5] = (uint8_t)(tlv_len & 0xFFu);
    out[6] = (uint8_t)((tlv_len >> 8) & 0xFFu);
    out[7] = SENS_QMI_TLV_PAYLOAD;
    out[8] = (uint8_t)(pb_len & 0xFFu);
    out[9] = (uint8_t)((pb_len >> 8) & 0xFFu);
    for (size_t i = 0; i < pb_len; ++i) out[10u + i] = pb[i];
    return total;
}

// Parse a QMI SNS_CLIENT_IND packet and return pointer/length of the inner TLV 0x01 payload.
static inline int sens_qmi_parse_ind(const uint8_t *pkt, size_t pkt_len,
                                     const uint8_t **out_pb, size_t *out_pb_len) {
    if (!pkt || !out_pb || !out_pb_len || pkt_len < SENS_QMI_HDR_LEN + 3u) return -1;
    if (pkt[0] != 0x04u) return -2;  // 0x04 = QMI Indication
    uint16_t msg_id = (uint16_t)pkt[3] | ((uint16_t)pkt[4] << 8);
    uint16_t msg_len = (uint16_t)pkt[5] | ((uint16_t)pkt[6] << 8);
    if (msg_id != SENS_QMI_MSG_CLIENT_IND) return -3;
    if ((size_t)msg_len + SENS_QMI_HDR_LEN > pkt_len) return -4;
    if (pkt[7] != SENS_QMI_TLV_PAYLOAD) return -5;
    uint16_t tlv_len = (uint16_t)pkt[8] | ((uint16_t)pkt[9] << 8);
    if ((size_t)tlv_len + 3u > (size_t)msg_len) return -6;
    *out_pb = pkt + 10u;
    *out_pb_len = tlv_len;
    return 0;
}

// Encode a compact fixed-format sensor stream subscription payload (type: 1=accel, 2=gyro, 3=als; rate_hz).
static inline size_t sens_pb_encode_stream_req(uint8_t sensor_type, uint16_t rate_hz,
                                               uint8_t *out, size_t cap) {
    if (!out || cap < 8u || sensor_type == 0u || sensor_type > 3u) return 0u;
    out[0] = 0x08u; out[1] = sensor_type;               // field 1 (varint): sensor_type
    out[2] = 0x10u; out[3] = (uint8_t)(rate_hz & 0x7Fu) | (rate_hz >= 128u ? 0x80u : 0u);
    if (rate_hz >= 128u) {
        out[4] = (uint8_t)((rate_hz >> 7) & 0x7Fu);
        return 5u;
    }
    return 4u;
}

// Classify Xiaomi Pad 6 tablet orientation from 3-axis accelerometer (milli-g).
static inline enum sens_orient sens_orient_from_accel(int32_t ax_mg, int32_t ay_mg, int32_t az_mg) {
    (void)az_mg;
    int32_t abs_x = ax_mg < 0 ? -ax_mg : ax_mg;
    int32_t abs_y = ay_mg < 0 ? -ay_mg : ay_mg;
    if (abs_x < 500 && abs_y < 500) return SENS_ORIENT_UNKNOWN;  // flat on table
    if (abs_y >= abs_x) {
        return (ay_mg >= 0) ? SENS_ORIENT_PORTRAIT : SENS_ORIENT_PORTRAIT_UPSIDE_DOWN;
    }
    return (ax_mg >= 0) ? SENS_ORIENT_LANDSCAPE_LEFT : SENS_ORIENT_LANDSCAPE_RIGHT;
}

// Decode a compact SLPI indication payload (tag 0x01=accel 3x int32 LE, 0x02=gyro 3x int32 LE, 0x03=als uint32 LE).
// Sets *out_kind to 1 (accel), 2 (gyro), or 3 (als) when non-NULL so callers only forward ALS updates on ALS samples.
static inline int sens_decode_slpi_sample_kind(const uint8_t *pb, size_t len,
                                               struct sens_imu_als_sample *dst, uint8_t *out_kind) {
    if (!pb || !dst || len < 5u) return -1;
    uint8_t kind = pb[0];
    if (kind == 1u && len >= 13u) {
        dst->accel_mg[0] = (int32_t)sleep_rd_le32(pb + 1);
        dst->accel_mg[1] = (int32_t)sleep_rd_le32(pb + 5);
        dst->accel_mg[2] = (int32_t)sleep_rd_le32(pb + 9);
        dst->orient = sens_orient_from_accel(dst->accel_mg[0], dst->accel_mg[1], dst->accel_mg[2]);
        dst->seq++;
        if (out_kind) *out_kind = 1u;
        return 0;
    }
    if (kind == 2u && len >= 13u) {
        dst->gyro_mdps[0] = (int32_t)sleep_rd_le32(pb + 1);
        dst->gyro_mdps[1] = (int32_t)sleep_rd_le32(pb + 5);
        dst->gyro_mdps[2] = (int32_t)sleep_rd_le32(pb + 9);
        dst->seq++;
        if (out_kind) *out_kind = 2u;
        return 0;
    }
    if (kind == 3u && len >= 5u) {
        dst->als_lux = sleep_rd_le32(pb + 1);
        dst->seq++;
        if (out_kind) *out_kind = 3u;
        return 0;
    }
    return -2;
}

static inline int sens_decode_slpi_sample(const uint8_t *pb, size_t len, struct sens_imu_als_sample *dst) {
    return sens_decode_slpi_sample_kind(pb, len, dst, NULL);
}

// Pack a QMI SNS_CLIENT_REPORT_IND (TLV 0x01 = protobuf/compact sensor payload) into `out`.
static inline size_t sens_qmi_pack_ind(uint16_t txn_id, const uint8_t *pb, size_t pb_len,
                                       uint8_t *out, size_t out_cap) {
    if (!pb || !out || pb_len == 0u || pb_len > 0xFFFCu) return 0u;
    const size_t tlv_len = 3u + pb_len;
    const size_t total = SENS_QMI_HDR_SIZE + tlv_len;
    if (total > out_cap) return 0u;
    out[0] = SENS_QMI_CTL_IND;  // 0x04 = QMI Indication
    out[1] = (uint8_t)(txn_id & 0xFFu);
    out[2] = (uint8_t)((txn_id >> 8) & 0xFFu);
    out[3] = (uint8_t)(SENS_QMI_MSG_CLIENT_IND & 0xFFu);
    out[4] = (uint8_t)((SENS_QMI_MSG_CLIENT_IND >> 8) & 0xFFu);
    out[5] = (uint8_t)(tlv_len & 0xFFu);
    out[6] = (uint8_t)((tlv_len >> 8) & 0xFFu);
    out[7] = SENS_QMI_TLV_PAYLOAD;
    out[8] = (uint8_t)(pb_len & 0xFFu);
    out[9] = (uint8_t)((pb_len >> 8) & 0xFFu);
    for (size_t i = 0; i < pb_len; ++i) out[10u + i] = pb[i];
    return total;
}

// GLINK/QRTR channel state and IPCC MPROC RX/TX doorbell plumbing for SLPI SNS_CLIENT_SVC (0x0190).
#define SENS_GLINK_CH_NAME_SNS          "sns_client_svc"
#define SENS_QRTR_SNS_SVC               SENS_QMI_SNS_CLIENT_SVC
#define SENS_SLPI_STREAM_ACCEL          (1u << 0)
#define SENS_SLPI_STREAM_GYRO           (1u << 1)
#define SENS_SLPI_STREAM_ALS            (1u << 2)
#define SENS_IPCC_RECV_ID_OFF           0x0010u
#define SENS_IPCC_RECV_SIGNAL_CLEAR_OFF 0x001Cu

struct sens_slpi_glink_state {
    uint8_t  channel_ready;
    uint8_t  slpi_live;
    uint16_t next_txn_id;
    uint32_t stream_mask;
    uint32_t tx_reqs;
    uint32_t rx_inds;
    uint32_t rx_errors;
    uint32_t last_tx_len;
};

static inline void sens_slpi_glink_init(struct sens_slpi_glink_state *st, int ipcc_ready) {
    if (!st) return;
    st->channel_ready = ipcc_ready ? 1u : 0u;
    st->slpi_live     = 0u;
    st->next_txn_id   = 1u;
    st->stream_mask   = 0u;
    st->tx_reqs       = 0u;
    st->rx_inds       = 0u;
    st->rx_errors     = 0u;
    st->last_tx_len   = 0u;
}

static inline size_t sens_slpi_build_subscribe_req(struct sens_slpi_glink_state *st,
                                                   uint8_t sensor_type, uint16_t rate_hz,
                                                   uint8_t *out, size_t out_cap) {
    if (!st || !out || sensor_type == 0u || sensor_type > 3u) return 0u;
    uint8_t pb[8];
    size_t pb_len = sens_pb_encode_stream_req(sensor_type, rate_hz, pb, sizeof pb);
    if (pb_len == 0u) return 0u;
    uint16_t txn = st->next_txn_id ? st->next_txn_id : 1u;
    size_t pkt_len = sens_qmi_pack_req(txn, pb, pb_len, out, out_cap);
    if (pkt_len == 0u) return 0u;
    st->next_txn_id = (uint16_t)(txn + 1u);
    if (st->next_txn_id == 0u) st->next_txn_id = 1u;
    st->stream_mask |= (1u << (unsigned)(sensor_type - 1u));
    st->tx_reqs++;
    st->last_tx_len = (uint32_t)pkt_len;
    return pkt_len;
}

static inline int sens_ipcc_recv_is_slpi(uint32_t recv_id_word, uint16_t expected_sig) {
    uint16_t client = (uint16_t)((recv_id_word >> 16) & 0xFFFFu);
    uint16_t sig    = (uint16_t)(recv_id_word & 0xFFFFu);
    return (client == SENS_IPCC_CLIENT_SLPI && sig == expected_sig) ? 1 : 0;
}



// Adaptive Hall GPIO polling cadence: 5 ms active (3 samples * 5 ms = 15 ms, matching Linux pipa
// patch 0052-dts-pipa-add-hall-sensor.patch debounce-interval = <15>), 250 ms at steady state.
#define SENS_HALL_DEBOUNCE_MS    15u
#define SENS_HALL_POLL_ACTIVE_MS 5u
#define SENS_HALL_POLL_IDLE_MS   250u

static inline unsigned sens_hall_poll_interval_ms(unsigned lid_count, unsigned folio_count) {
    return (lid_count > 0u || folio_count > 0u) ? SENS_HALL_POLL_ACTIVE_MS : SENS_HALL_POLL_IDLE_MS;
}


// Change-gated IORegistry telemetry caches for PipaSensors & PipaSleep (skip redundant OSNumber allocations).
struct sens_telemetry_cache {
    int valid;
    uint32_t lid_closed;
    uint32_t folio_closed;
    uint32_t pen_hall_raw;
};

static inline int sens_telemetry_is_dirty(struct sens_telemetry_cache *c,
                                          uint32_t lid_closed,
                                          uint32_t folio_closed,
                                          uint32_t pen_hall_raw) {
    if (!c) return 1;
    if (c->valid && c->lid_closed == lid_closed &&
        c->folio_closed == folio_closed && c->pen_hall_raw == pen_hall_raw) {
        return 0;
    }
    c->valid = 1;
    c->lid_closed = lid_closed;
    c->folio_closed = folio_closed;
    c->pen_hall_raw = pen_hall_raw;
    return 1;
}

struct sleep_telemetry_cache {
    int valid;
    uint32_t psci_ver;
    uint32_t feat_mask;
    int powerdown_allowed;
    int perf_mode;
    uint32_t aosd_count;
    uint32_t cxsd_count;
    uint32_t idle_entries;
    uint32_t shallow_picks;
    uint32_t cluster_picks;
    uint32_t cluster_suppressed;
};

static inline int sleep_telemetry_is_dirty(struct sleep_telemetry_cache *c,
                                           uint32_t psci_ver, uint32_t feat_mask,
                                           int powerdown_allowed, int perf_mode,
                                           uint32_t aosd_count, uint32_t cxsd_count,
                                           uint32_t idle_entries, uint32_t shallow_picks,
                                           uint32_t cluster_picks, uint32_t cluster_suppressed) {
    if (!c) return 1;
    if (c->valid && c->psci_ver == psci_ver && c->feat_mask == feat_mask &&
        c->powerdown_allowed == powerdown_allowed && c->perf_mode == perf_mode &&
        c->aosd_count == aosd_count && c->cxsd_count == cxsd_count &&
        c->idle_entries == idle_entries && c->shallow_picks == shallow_picks &&
        c->cluster_picks == cluster_picks && c->cluster_suppressed == cluster_suppressed) {
        return 0;
    }
    c->valid = 1;
    c->psci_ver = psci_ver;
    c->feat_mask = feat_mask;
    c->powerdown_allowed = powerdown_allowed;
    c->perf_mode = perf_mode;
    c->aosd_count = aosd_count;
    c->cxsd_count = cxsd_count;
    c->idle_entries = idle_entries;
    c->shallow_picks = shallow_picks;
    c->cluster_picks = cluster_picks;
    c->cluster_suppressed = cluster_suppressed;
    return 1;
}

// ---- Wakeup-Source Accounting, Ordered Suspend/Resume Hooks, Warm-Resume Gating & RPMh Deltas ----
// Nanosic 8030 keyboard folio wake pin (patches/pipa-local/0241-arm64-dts-qcom-pipa-describe-the-Nanosic-status-line.patch).
#define SLEEP_GPIO_NANOSIC_STATUS   46u

// Wakeup source bitmask (verified: ButtonsCore.h kpdpwr, Linux 0052 GPIO 110, PM8150 RTC_ALARM 0x0061, Linux 0241 GPIO 46).
#define SLEEP_WAKE_NONE             0u
#define SLEEP_WAKE_POWER_KEY        (1u << 0)
#define SLEEP_WAKE_LID_HALL         (1u << 1)
#define SLEEP_WAKE_RTC_ALARM        (1u << 2)
#define SLEEP_WAKE_NANOSIC          (1u << 3)
#define SLEEP_WAKE_FOLIO_HALL       (1u << 4)
#define SLEEP_WAKE_DEFAULT_MASK     (SLEEP_WAKE_POWER_KEY | SLEEP_WAKE_LID_HALL | \
                                     SLEEP_WAKE_RTC_ALARM | SLEEP_WAKE_NANOSIC | \
                                     SLEEP_WAKE_FOLIO_HALL)

struct sleep_wakeup_stats {
    uint32_t enabled_mask;
    uint32_t last_source;
    uint32_t total_wakes;
    uint32_t ignored_wakes;
    uint32_t per_source[5];
};

static inline void sleep_wakeup_init(struct sleep_wakeup_stats *ws, uint32_t enabled_mask) {
    if (!ws) return;
    ws->enabled_mask  = enabled_mask & SLEEP_WAKE_DEFAULT_MASK;
    ws->last_source   = SLEEP_WAKE_NONE;
    ws->total_wakes   = 0u;
    ws->ignored_wakes = 0u;
    for (unsigned i = 0; i < 5u; ++i) ws->per_source[i] = 0u;
}

static inline int sleep_wakeup_is_allowed(const struct sleep_wakeup_stats *ws, uint32_t src_mask) {
    if (!ws || src_mask == SLEEP_WAKE_NONE) return 0;
    return ((ws->enabled_mask & src_mask) != 0u) ? 1 : 0;
}

static inline int sleep_wakeup_record(struct sleep_wakeup_stats *ws, uint32_t src_mask) {
    if (!ws || src_mask == SLEEP_WAKE_NONE) return 0;
    uint32_t allowed = src_mask & ws->enabled_mask;
    if (allowed == 0u) {
        ws->ignored_wakes++;
        return 0;
    }
    ws->last_source = allowed;
    ws->total_wakes++;
    for (unsigned i = 0; i < 5u; ++i) {
        if (allowed & (1u << i)) ws->per_source[i]++;
    }
    return 1;
}

// Ordered peripheral suspend/resume hook registry:
//   Suspend runs forward (0..6): Display -> Audio -> USB -> Wi-Fi -> BT -> Input -> UFS.
//   Resume runs reverse (6..0):  UFS -> Input -> BT -> Wi-Fi -> USB -> Audio -> Display.
enum sleep_subsys_id {
    SLEEP_SUBSYS_DISPLAY = 0,
    SLEEP_SUBSYS_AUDIO   = 1,
    SLEEP_SUBSYS_USB     = 2,
    SLEEP_SUBSYS_WIFI    = 3,
    SLEEP_SUBSYS_BT      = 4,
    SLEEP_SUBSYS_INPUT   = 5,
    SLEEP_SUBSYS_UFS     = 6,
    SLEEP_SUBSYS_COUNT   = 7,
};

typedef int (*sleep_hook_fn)(void *ctx);

struct sleep_hook_entry {
    const char   *name;
    sleep_hook_fn suspend;
    sleep_hook_fn resume;
    void         *ctx;
    uint8_t       registered;
};

struct sleep_hook_registry {
    struct sleep_hook_entry entries[SLEEP_SUBSYS_COUNT];
    uint32_t suspended_mask;
    uint32_t registered_count;
    int      last_error;
    int      last_error_subsys;
};

static inline void sleep_hooks_init(struct sleep_hook_registry *reg) {
    if (!reg) return;
    reg->suspended_mask = 0u;
    reg->registered_count = 0u;
    reg->last_error = 0;
    reg->last_error_subsys = -1;
    for (unsigned i = 0; i < SLEEP_SUBSYS_COUNT; ++i) {
        reg->entries[i].name = NULL;
        reg->entries[i].suspend = NULL;
        reg->entries[i].resume = NULL;
        reg->entries[i].ctx = NULL;
        reg->entries[i].registered = 0u;
    }
}

static inline int sleep_hooks_register(struct sleep_hook_registry *reg,
                                       enum sleep_subsys_id id,
                                       const char *name,
                                       sleep_hook_fn suspend,
                                       sleep_hook_fn resume,
                                       void *ctx) {
    if (!reg || (unsigned)id >= SLEEP_SUBSYS_COUNT) return -1;
    if (!reg->entries[id].registered) reg->registered_count++;
    reg->entries[id].name = name;
    reg->entries[id].suspend = suspend;
    reg->entries[id].resume = resume;
    reg->entries[id].ctx = ctx;
    reg->entries[id].registered = 1u;
    return 0;
}

static inline int sleep_hooks_suspend_all(struct sleep_hook_registry *reg) {
    if (!reg) return -1;
    reg->last_error = 0;
    reg->last_error_subsys = -1;
    for (unsigned i = 0; i < SLEEP_SUBSYS_COUNT; ++i) {
        if (!reg->entries[i].registered) continue;
        if (reg->entries[i].suspend) {
            int rc = reg->entries[i].suspend(reg->entries[i].ctx);
            if (rc != 0) {
                reg->last_error = rc;
                reg->last_error_subsys = (int)i;
                return rc;
            }
        }
        reg->suspended_mask |= (1u << i);
    }
    return 0;
}

static inline int sleep_hooks_resume_all(struct sleep_hook_registry *reg) {
    if (!reg) return -1;
    int first_err = 0;
    for (int i = (int)SLEEP_SUBSYS_COUNT - 1; i >= 0; --i) {
        if ((reg->suspended_mask & (1u << (unsigned)i)) == 0u) continue;
        if (reg->entries[i].registered && reg->entries[i].resume) {
            int rc = reg->entries[i].resume(reg->entries[i].ctx);
            if (rc != 0 && first_err == 0) {
                first_err = rc;
                reg->last_error = rc;
                reg->last_error_subsys = i;
            }
        }
        reg->suspended_mask &= ~(1u << (unsigned)i);
    }
    return first_err;
}

// Strict warm-resume entry-point gate: never enter CPU_PC/CLUSTER_PC without a verified,
// non-zero, 4-byte-aligned physical warm-resume entry point.
static inline int psci_can_enter_powerdown(int powerdown_allowed, uint64_t warm_resume_pa) {
    return (powerdown_allowed && warm_resume_pa != 0ULL && (warm_resume_pa & 3ULL) == 0ULL) ? 1 : 0;
}

static inline uint32_t psci_select_safe_suspend_state(uint32_t requested_state,
                                                      int powerdown_allowed,
                                                      uint64_t warm_resume_pa) {
    if (psci_ext_is_powerdown(requested_state) &&
        !psci_can_enter_powerdown(powerdown_allowed, warm_resume_pa)) {
        return SM8250_PSCI_WFI_STANDBY;
    }
    return requested_state;
}

// RPMh stats (AOSD/CXSD) residency delta telemetry across a suspend/resume cycle.
struct sleep_rpmh_delta {
    uint32_t count_delta;
    uint64_t ticks_delta;
    uint64_t us_delta;
};

static inline int sleep_rpmh_stat_delta(const struct sleep_rpmh_stat *before,
                                        const struct sleep_rpmh_stat *after,
                                        struct sleep_rpmh_delta *out) {
    if (!before || !after || !out) return -1;
    if (before->stat_type != after->stat_type) return -2;
    out->count_delta = (after->count >= before->count) ? (after->count - before->count) : 0u;
    out->ticks_delta = (after->accumulated_ticks >= before->accumulated_ticks)
                           ? (after->accumulated_ticks - before->accumulated_ticks)
                           : 0ULL;
    out->us_delta = sleep_xo_ticks_to_us(out->ticks_delta);
    return 0;
}

// ============================================================================
// Unified Platform Suspend/Resume Orchestrator (0209 USB-C + 0212 LPASS LPI)
//   Suspend order: Display/Backlight off -> Wi-Fi -> BT -> LPASS LPI (0212) -> PSCI s2idle/suspend
//   Resume order:  PSCI resume -> LPASS LPI -> BT -> Wi-Fi -> Display/Backlight on -> USB-C recheck (0209)
// ============================================================================

#define PIPA_PM_MAX_STEPS 8u

enum pipa_pm_step {
    PIPA_PM_STEP_DISPLAY_BACKLIGHT = 0,
    PIPA_PM_STEP_WIFI              = 1,
    PIPA_PM_STEP_BT                = 2,
    PIPA_PM_STEP_LPASS_LPI         = 3,  // linux-pipa-patches 0212
    PIPA_PM_STEP_PSCI_SUSPEND      = 4,
    PIPA_PM_STEP_USBC_RECHECK      = 5,  // linux-pipa-patches 0209 (resume only)
};

struct pipa_pm_plan {
    enum pipa_pm_step steps[PIPA_PM_MAX_STEPS];
    uint32_t count;
};

struct pipa_pm_ops {
    int (*display_set_power)(int on);
    int (*backlight_set_suspended)(int suspended);
    int (*wifi_suspend)(void);
    int (*wifi_resume)(void);
    int (*bt_suspend)(void);
    int (*bt_resume)(void);
    int (*lpass_lpi_suspend)(void);
    int (*lpass_lpi_resume)(void);
    int (*psci_enter_suspend)(void);
    int (*usbc_recheck_port)(void);
};

struct pipa_pm_state {
    uint8_t  suspended;
    uint32_t completed_mask;
    int      last_error;
    int      last_failed_step;
    uint32_t suspend_cycles;
    uint32_t resume_cycles;
};

static inline void pipa_pm_state_init(struct pipa_pm_state *st) {
    if (!st) return;
    st->suspended = 0u;
    st->completed_mask = 0u;
    st->last_error = 0;
    st->last_failed_step = -1;
    st->suspend_cycles = 0u;
    st->resume_cycles = 0u;
}

static inline int pipa_pm_plan_suspend(struct pipa_pm_plan *out) {
    if (!out) return -1;
    out->steps[0] = PIPA_PM_STEP_DISPLAY_BACKLIGHT;
    out->steps[1] = PIPA_PM_STEP_WIFI;
    out->steps[2] = PIPA_PM_STEP_BT;
    out->steps[3] = PIPA_PM_STEP_LPASS_LPI;
    out->steps[4] = PIPA_PM_STEP_PSCI_SUSPEND;
    out->count = 5u;
    return 0;
}

static inline int pipa_pm_plan_resume(struct pipa_pm_plan *out) {
    if (!out) return -1;
    out->steps[0] = PIPA_PM_STEP_PSCI_SUSPEND;
    out->steps[1] = PIPA_PM_STEP_LPASS_LPI;
    out->steps[2] = PIPA_PM_STEP_BT;
    out->steps[3] = PIPA_PM_STEP_WIFI;
    out->steps[4] = PIPA_PM_STEP_DISPLAY_BACKLIGHT;
    out->steps[5] = PIPA_PM_STEP_USBC_RECHECK;
    out->count = 6u;
    return 0;
}

static inline int pipa_pm_run_suspend_step(enum pipa_pm_step step, const struct pipa_pm_ops *ops) {
    if (!ops) return 0;
    switch (step) {
        case PIPA_PM_STEP_DISPLAY_BACKLIGHT: {
            int r1 = ops->backlight_set_suspended ? ops->backlight_set_suspended(1) : 0;
            int r2 = ops->display_set_power ? ops->display_set_power(0) : 0;
            return (r1 != 0) ? r1 : r2;
        }
        case PIPA_PM_STEP_WIFI:
            return ops->wifi_suspend ? ops->wifi_suspend() : 0;
        case PIPA_PM_STEP_BT:
            return ops->bt_suspend ? ops->bt_suspend() : 0;
        case PIPA_PM_STEP_LPASS_LPI:
            return ops->lpass_lpi_suspend ? ops->lpass_lpi_suspend() : 0;
        case PIPA_PM_STEP_PSCI_SUSPEND:
            return ops->psci_enter_suspend ? ops->psci_enter_suspend() : 0;
        default:
            return 0;
    }
}

static inline int pipa_pm_run_resume_step(enum pipa_pm_step step, const struct pipa_pm_ops *ops) {
    if (!ops) return 0;
    switch (step) {
        case PIPA_PM_STEP_PSCI_SUSPEND:
            return 0;
        case PIPA_PM_STEP_LPASS_LPI:
            return ops->lpass_lpi_resume ? ops->lpass_lpi_resume() : 0;
        case PIPA_PM_STEP_BT:
            return ops->bt_resume ? ops->bt_resume() : 0;
        case PIPA_PM_STEP_WIFI:
            return ops->wifi_resume ? ops->wifi_resume() : 0;
        case PIPA_PM_STEP_DISPLAY_BACKLIGHT: {
            int r1 = ops->display_set_power ? ops->display_set_power(1) : 0;
            int r2 = ops->backlight_set_suspended ? ops->backlight_set_suspended(0) : 0;
            return (r1 != 0) ? r1 : r2;
        }
        case PIPA_PM_STEP_USBC_RECHECK:
            return ops->usbc_recheck_port ? ops->usbc_recheck_port() : 0;
        default:
            return 0;
    }
}

static inline int pipa_pm_execute_suspend(struct pipa_pm_state *st, const struct pipa_pm_ops *ops) {
    if (!st) return -1;
    struct pipa_pm_plan plan;
    pipa_pm_plan_suspend(&plan);
    st->last_error = 0;
    st->last_failed_step = -1;
    st->completed_mask = 0u;

    for (uint32_t i = 0u; i < plan.count; ++i) {
        enum pipa_pm_step step = plan.steps[i];
        int rc = pipa_pm_run_suspend_step(step, ops);
        if (rc != 0) {
            st->last_error = rc;
            st->last_failed_step = (int)step;
            // Roll back already-completed steps in reverse order
            for (int j = (int)i - 1; j >= 0; --j) {
                (void)pipa_pm_run_resume_step(plan.steps[j], ops);
                st->completed_mask &= ~(1u << (unsigned)plan.steps[j]);
            }
            return rc;
        }
        st->completed_mask |= (1u << (unsigned)step);
    }
    st->suspended = 1u;
    st->suspend_cycles++;
    return 0;
}

static inline int pipa_pm_execute_resume(struct pipa_pm_state *st, const struct pipa_pm_ops *ops) {
    if (!st) return -1;
    struct pipa_pm_plan plan;
    pipa_pm_plan_resume(&plan);
    int first_err = 0;
    st->last_error = 0;
    st->last_failed_step = -1;

    for (uint32_t i = 0u; i < plan.count; ++i) {
        enum pipa_pm_step step = plan.steps[i];
        int rc = pipa_pm_run_resume_step(step, ops);
        if (rc != 0 && first_err == 0) {
            first_err = rc;
            st->last_error = rc;
            st->last_failed_step = (int)step;
        }
        st->completed_mask &= ~(1u << (unsigned)step);
    }
    st->suspended = 0u;
    st->resume_cycles++;
    return first_err;
}

#endif
