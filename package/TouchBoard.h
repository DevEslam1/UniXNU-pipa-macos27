// SPDX-License-Identifier: BSD-2-Clause-Patent
// pipa (Xiaomi Pad 6, SM8250 "kona") touch controller board facts and the pure helpers around them, after UniXNU-sheng's
// TouchBoard.h (SM8550). Every constant states its source: DTS = the tablet's device tree (android-devinfo dump), gcc/pinctrl =
// Linux's gcc-sm8250.c / pinctrl-sm8250.c, elish = Linux's sm8250-xiaomi-elish dts (the Xiaomi Pad 5 Pro, the same SoC with its
// Novatek panel on the same SPI). Nothing here touches hardware; TouchProbe.cpp owns the MMIO.
#ifndef PIPA_TOUCH_BOARD_H
#define PIPA_TOUCH_BOARD_H
#include <stdint.h>

// DTS spi@990000 size 0x4000 (SE4 of the QUP wrapper qcom,qupv3_0_geni_se@9c0000, size 0x2000), clocks gcc 0x60/0x84/0x85.
#define TB_QUP_WRAPPER_BASE 0x009c0000ULL
#define TB_SE_BASE 0x00990000ULL
#define TB_SE_SIZE 0x4000ULL
// DTS: the wrapper's iommus = <&apps_smmu 0x5a3 0> (Android maps it, "fastmap"); apps-smmu@15000000 size 0x100000. Only needed if
// the engine's FIFO is disabled and transfers must go through its DMA.
#define TB_QUP_SMMU_SID 0x5a3
#define TB_APPS_SMMU_BASE 0x15000000ULL
#define TB_APPS_SMMU_SIZE 0x100000ULL
// gcc: GCC at 0x100000 (DTS qcom,gcc@100000), every QUP branch below votes in 0x52008, GPLL0 in 0x52018 bit 0.
#define TB_GCC_BASE 0x00100000ULL
#define TB_GCC_VOTE_ENABLE 0x52008
#define TB_GCC_GPLL0_ENABLE 0x52018
#define TB_GCC_GPLL0_MODE 0x0                 // Lucid PLL MODE, LOCK_DET bit 31
#define TB_VOTE_WRAP0_M_AHB (1u<<6)           // gcc_qupv3_wrap_0_m_ahb_clk, halt 0x17004
#define TB_VOTE_WRAP0_S_AHB (1u<<7)           // gcc_qupv3_wrap_0_s_ahb_clk, halt 0x17008 (hwcg bit 1)
#define TB_VOTE_WRAP0_CORE (1u<<8)            // gcc_qupv3_wrap0_core_clk, halt 0x23000
#define TB_VOTE_WRAP0_CORE_2X (1u<<9)         // gcc_qupv3_wrap0_core_2x_clk, halt 0x23008
#define TB_VOTE_WRAP0_S4 (1u<<14)             // gcc_qupv3_wrap0_s4_clk, halt 0x174cc
#define TB_VOTE_ALL (TB_VOTE_WRAP0_CORE_2X|TB_VOTE_WRAP0_CORE|TB_VOTE_WRAP0_M_AHB|TB_VOTE_WRAP0_S_AHB|TB_VOTE_WRAP0_S4)
#define TB_HALT_M_AHB 0x17004
#define TB_HALT_S_AHB 0x17008
#define TB_HALT_S4 0x174cc
#define TB_HALT_CORE 0x23000
#define TB_HALT_CORE_2X 0x23008
#define TB_CBCR_CLK_OFF (1u<<31)
// gcc_qupv3_wrap0_s4_clk_src: cmd_rcgr 0x174d0, mnd 16, hid 5, gcc_parent_map_0, registered for DFS (clk-rcg2.c SE_* offsets).
#define TB_S4_RCG 0x174d0
#define TB_RCG_CMD 0x0
#define TB_RCG_CFG 0x4
#define TB_RCG_DFSR_CMD 0x14                  // bit0 DFS enable, bits 4:1 current level
#define TB_RCG_PERF_CFG(l) (0x1c+4*(l))
#define TB_RCG_PERF_M(l) (0x5c+4*(l))
#define TB_RCG_PERF_N(l) (0x9c+4*(l))
#define TB_DFS_LEVELS 8
// TLMM: DTS pinctrl@f000000 (one 16 MiB window), pinctrl-sm8250.c three tiles: west +0x100000, south +0x500000, north +0x900000;
// in a tile ctl_reg = 0x1000*gpio (pull 1:0, func 5:2, drive 8:6 as mA/2-1, OE 9), io_reg +4 (bit 0 in, bit 1 out), intr_cfg +8,
// intr_status +0xc.
#define TB_TLMM_BASE 0x0f000000ULL
#define TB_TILE_SOUTH 0x500000u
#define TB_TILE_NORTH 0x900000u
#define TB_GPIO_STRIDE 0x1000
#define TB_GPIO_SPI_FIRST 8                   // DTS qupv3_se4_spi_active: gpio8/9/10 (data and clock), ts_cs_active: gpio11; all NORTH
#define TB_GPIO_SPI_CS 11
#define TB_GPIO_PANEL_ID 30                   // Panel maker strap (NORTH): CSOT 0x36 LOW vs Tianma 0x42 HIGH (0019/0020)
#define TB_GPIO_IRQ 39                        // DTS novatek,irq-gpio = <&tlmm 39 0x2001> (rising edge); SOUTH
// Panel maker codes matching linux-pipa-patches 0019/0020 display_maker readback.
#define TB_PANEL_MAKER_UNKNOWN 0x00u
#define TB_PANEL_MAKER_CSOT    0x36u
#define TB_PANEL_MAKER_TIANMA  0x42u
// SM8250 TLMM summary interrupt: SPI 208 (GIC INTID 240, level-high). pinctrl-sm8250.c intr_cfg bits:
// enable 0, polarity 1, detection 3:2 (1 = rising edge), raw status 4, target 7:5 (3 = KPSS/APSS); intr_status bit 0.
#define TB_TLMM_SUMMARY_SPI 208u
#define TB_TLMM_SUMMARY_INTID (32u + TB_TLMM_SUMMARY_SPI)
#define TB_TLMM_INTR_CFG 0x8u
#define TB_TLMM_INTR_STATUS 0xcu
#define TB_TLMM_INTR_ENABLE (1u << 0)
#define TB_TLMM_INTR_POL_HIGH (1u << 1)
#define TB_TLMM_INTR_DECT_RISE (1u << 2)
#define TB_TLMM_INTR_RAW_EN (1u << 4)
#define TB_TLMM_INTR_TARGET_KPSS (3u << 5)
#define TB_TLMM_CFG_RISE_POLL (TB_TLMM_INTR_RAW_EN | TB_TLMM_INTR_DECT_RISE | TB_TLMM_INTR_POL_HIGH)
#define TB_TLMM_CFG_RISE_IRQ (TB_TLMM_INTR_TARGET_KPSS | TB_TLMM_CFG_RISE_POLL | TB_TLMM_INTR_ENABLE)
// Shared TLMM IRQ storm-guard threshold and rate-limited recovery backoff (do not permanently downgrade to polling).
#define TB_TLMM_IRQ_UNOWNED_MAX 16u
#define TB_TLMM_IRQ_RECOVER_BASE_MS 5000u
#define TB_TLMM_IRQ_RECOVER_MAX_MS 60000u
#define TB_FUNC_QUP4 1                        // pinctrl-sm8250.c PINGROUP(8..11, NORTH, qup4, ...): function slot 1
#define TB_DRIVE_6MA 2                        // DTS drive-strength = <6>, bias-disable
// The vendor driver sets SPI_MODE_0 (nt36xxx nvt_ts_probe); DTS spi-max-frequency = <9600000> (elish runs its panel at 19.2 MHz).
#define TB_SPI_MODE 0
#define TB_SPI_DEFAULT_HZ 9600000u
#define TB_SPI_MAX_HZ 19200000u

static inline uint32_t tb_pin_cfg(unsigned func, unsigned drive_code) {return (func&15u)<<2|(drive_code&7u)<<6;}   // pull disabled
static inline uint32_t tb_tlmm_tile(unsigned gpio) {return gpio==TB_GPIO_IRQ?TB_TILE_SOUTH:TB_TILE_NORTH;}   // the pins used here
static inline uint32_t tb_tlmm_ctl(unsigned gpio) {return tb_tlmm_tile(gpio)+(uint32_t)gpio*TB_GPIO_STRIDE;}
static inline uint32_t tb_tlmm_io(unsigned gpio) {return tb_tlmm_ctl(gpio)+4;}

// Decode panel maker from TLMM GPIO 30 IO register (bit 0: LOW = CSOT 0x36, HIGH = Tianma 0x42).
static inline uint8_t tb_panel_maker_from_gpio30(uint32_t io_reg) {
    return (io_reg & 1u) ? TB_PANEL_MAKER_TIANMA : TB_PANEL_MAKER_CSOT;
}

// Select touch firmware blob by panel maker, keeping safe fallback to built-in Tianma blob when CSOT blob is absent.
static inline int tb_select_fw_blob(uint8_t maker,
                                    const uint8_t *tm_data, uint32_t tm_size,
                                    const uint8_t *csot_data, uint32_t csot_size,
                                    const uint8_t **out_data, uint32_t *out_size,
                                    int *out_is_csot) {
    if (!out_data || !out_size) return -22;
    *out_data = 0;
    *out_size = 0;
    if (out_is_csot) *out_is_csot = 0;
    if (maker == TB_PANEL_MAKER_CSOT && csot_data && csot_size > 0u) {
        *out_data = csot_data;
        *out_size = csot_size;
        if (out_is_csot) *out_is_csot = 1;
        return 0;
    }
    if (tm_data && tm_size > 0u) {
        *out_data = tm_data;
        *out_size = tm_size;
        return 0;
    }
    if (csot_data && csot_size > 0u) {
        *out_data = csot_data;
        *out_size = csot_size;
        if (out_is_csot) *out_is_csot = 1;
        return 0;
    }
    return -2;
}

// Compute exponential backoff interval (ms) for recovering shared TLMM IRQ after storm-guard fallback.
static inline uint32_t tb_irq_recover_delay_ms(unsigned retries) {
    uint32_t d = TB_TLMM_IRQ_RECOVER_BASE_MS;
    for (unsigned i = 0; i < retries && d < TB_TLMM_IRQ_RECOVER_MAX_MS; ++i) {
        d = (d > TB_TLMM_IRQ_RECOVER_MAX_MS / 2u) ? TB_TLMM_IRQ_RECOVER_MAX_MS : (d * 2u);
    }
    return d;
}

// Source clock rates by RCG source-select value (gcc_parent_map_0: 0 = TCXO, 1 = GPLL0 main, 6 = GPLL0 even). GPLL0 main is
// 600 MHz and even 300 MHz (the frequency table: 32 MHz = even * 8 / 75).
static inline uint64_t tb_src_hz(unsigned sel) {return sel==0?19200000ULL:sel==1?600000000ULL:sel==6?300000000ULL:0;}
// clk-rcg2.c calc_rate: half-integer divider, then M/N.
static inline uint64_t tb_calc_rate(uint64_t prate, uint32_t m, uint32_t n, unsigned mode, unsigned hid) {
    if (hid) {prate*=2;prate/=hid+1;}
    if (mode && n) {prate*=m;prate/=n;}
    return prate;
}
// Frequency of DFS level l (or of the plain RCG) from its CFG (src 10:8, mode 13:12, hid 4:0), M register and N register (stored
// inverted: n = (~N & mask) + m, mnd_width 16).
static inline uint64_t tb_dfs_level_hz(uint32_t cfg, uint32_t mreg, uint32_t nreg) {
    unsigned src=(cfg>>8)&7,mode=(cfg>>12)&3,hid=cfg&0x1f;
    uint32_t m=0,n=0;
    if (mode) {m=mreg&0xffff;n=((~nreg)&0xffff)+m;}
    return tb_calc_rate(tb_src_hz(src),m,n,mode,hid);
}
struct tb_clock_choice {unsigned level, div;uint64_t sclk_hz, actual_hz;};
// Choose the level that gives the highest SPI rate not above target with divider div = ceil(sclk / (os * target)). Returns 0 on
// success.
static inline int tb_choose_clock(const uint64_t *level_hz, unsigned n, unsigned os, unsigned target, struct tb_clock_choice *out) {
    int found=0;
    for (unsigned l=0;l<n;++l) {
        uint64_t f=level_hz[l];if (!f) continue;
        uint64_t d=((f+(uint64_t)os*target-1)/((uint64_t)os*target));if (d<1) d=1;if (d>0xfff) continue;
        uint64_t actual=f/(os*d);if (actual>target) continue;
        if (!found || actual>out->actual_hz || (actual==out->actual_hz && d<out->div)) {
            out->level=l;out->div=(unsigned)d;out->sclk_hz=f;out->actual_hz=actual;found=1;
        }
    }
    return found?0:-1;
}
// ============================================================================
// 10-finger Multi-Touch HID report builder & contact state table
// ============================================================================
#define PIPA_MT_MAX_CONTACTS  10u
#define PIPA_MT_REPORT_ID     3u
#define PIPA_MT_TIP_SWITCH    (1u << 0)
#define PIPA_MT_IN_RANGE      (1u << 1)
#define PIPA_MT_HID_MAX_COORD 32767u

struct pipa_mt_contact {
    uint8_t  active;
    uint8_t  id;
    uint16_t x;
    uint16_t y;
    uint16_t pressure;
};

struct pipa_mt_frame {
    uint16_t scan_time;
    uint8_t  count;
    struct pipa_mt_contact contacts[PIPA_MT_MAX_CONTACTS];
};

struct pipa_mt_state {
    int      prev_ids[PIPA_MT_MAX_CONTACTS];
    uint16_t prev_x[PIPA_MT_MAX_CONTACTS];
    uint16_t prev_y[PIPA_MT_MAX_CONTACTS];
};

struct __attribute__((packed)) pipa_mt_hid_slot {
    uint8_t  flags;      // bit 0 = Tip Switch, bit 1 = In-Range
    uint8_t  contact_id;
    uint16_t x;          // 0..32767
    uint16_t y;          // 0..32767
};

struct __attribute__((packed)) pipa_mt_hid_report {
    uint8_t  report_id;  // PIPA_MT_REPORT_ID (3)
    struct pipa_mt_hid_slot slots[PIPA_MT_MAX_CONTACTS];
    uint8_t  contact_count;
    uint16_t scan_time;  // 100 us ticks (mod 65536)
};

static inline void pipa_mt_state_init(struct pipa_mt_state *st) {
    if (!st) return;
    for (unsigned i = 0; i < PIPA_MT_MAX_CONTACTS; ++i) {
        st->prev_ids[i] = -1;
        st->prev_x[i] = 0u;
        st->prev_y[i] = 0u;
    }
}

static inline uint16_t pipa_mt_scale_coord(int32_t value, int32_t max_val) {
    if (value <= 0 || max_val <= 0) return 0u;
    if (value >= max_val) return PIPA_MT_HID_MAX_COORD;
    return (uint16_t)(((uint64_t)(uint32_t)value * (uint64_t)PIPA_MT_HID_MAX_COORD) /
                      (uint64_t)(uint32_t)max_val);
}

// Build a 10-finger Multi-Touch HID report with Contact ID, Tip Switch, In-Range, X/Y, Contact Count, and Scan Time.
// Contacts present in `st` but absent from `frame` are emitted lifted (In-Range=1, Tip Switch=0) at their last X/Y.
// Returns total emitted contact slots (0 when idle with no lifts to send).
static inline unsigned pipa_mt_build_hid_report(struct pipa_mt_state *st,
                                                const struct pipa_mt_frame *frame,
                                                struct pipa_mt_hid_report *out) {
    if (!st || !frame || !out) return 0u;
    __builtin_memset(out, 0, sizeof *out);
    out->report_id = PIPA_MT_REPORT_ID;
    out->scan_time = frame->scan_time;

    unsigned count = frame->count;
    if (count > PIPA_MT_MAX_CONTACTS) count = PIPA_MT_MAX_CONTACTS;
    unsigned slot = 0u;
    int cur_ids[PIPA_MT_MAX_CONTACTS];
    uint16_t cur_x[PIPA_MT_MAX_CONTACTS];
    uint16_t cur_y[PIPA_MT_MAX_CONTACTS];
    for (unsigned i = 0; i < PIPA_MT_MAX_CONTACTS; ++i) {
        cur_ids[i] = -1;
        cur_x[i] = 0u;
        cur_y[i] = 0u;
    }

    for (unsigned i = 0; i < count && slot < PIPA_MT_MAX_CONTACTS; ++i) {
        const struct pipa_mt_contact *c = &frame->contacts[i];
        if (!c->active) continue;
        uint16_t x = c->x > PIPA_MT_HID_MAX_COORD ? PIPA_MT_HID_MAX_COORD : c->x;
        uint16_t y = c->y > PIPA_MT_HID_MAX_COORD ? PIPA_MT_HID_MAX_COORD : c->y;
        cur_ids[slot] = (int)c->id;
        cur_x[slot] = x;
        cur_y[slot] = y;
        out->slots[slot].flags = (uint8_t)(PIPA_MT_TIP_SWITCH | PIPA_MT_IN_RANGE);
        out->slots[slot].contact_id = c->id;
        out->slots[slot].x = x;
        out->slots[slot].y = y;
        ++slot;
    }

    unsigned active_count = slot;
    for (unsigned j = 0; j < PIPA_MT_MAX_CONTACTS && slot < PIPA_MT_MAX_CONTACTS; ++j) {
        if (st->prev_ids[j] < 0) continue;
        int kept = 0;
        for (unsigned i = 0; i < active_count; ++i) {
            if (cur_ids[i] == st->prev_ids[j]) { kept = 1; break; }
        }
        if (!kept) {
            out->slots[slot].flags = PIPA_MT_IN_RANGE;  // lifted, still in range
            out->slots[slot].contact_id = (uint8_t)st->prev_ids[j];
            out->slots[slot].x = st->prev_x[j];
            out->slots[slot].y = st->prev_y[j];
            ++slot;
        }
    }

    for (unsigned j = 0; j < PIPA_MT_MAX_CONTACTS; ++j) {
        st->prev_ids[j] = cur_ids[j];
        st->prev_x[j] = cur_x[j];
        st->prev_y[j] = cur_y[j];
    }

    out->contact_count = (uint8_t)slot;
    return slot;
}

// Pack the 62-byte Report ID 3 buffer ({id, 10x6B slots, count}) matching PipaMacHidInput's HID descriptor.
static inline unsigned pipa_mt_build_screen_report62(struct pipa_mt_state *st,
                                                     unsigned count, const int *ids,
                                                     const int *xs, const int *ys,
                                                     int32_t max_x, int32_t max_y,
                                                     uint8_t out_buf[1u + PIPA_MT_MAX_CONTACTS * 6u + 1u]) {
    if (!st || !out_buf) return 0u;
    struct pipa_mt_frame frame;
    __builtin_memset(&frame, 0, sizeof frame);
    if (count > PIPA_MT_MAX_CONTACTS) count = PIPA_MT_MAX_CONTACTS;
    for (unsigned i = 0; i < count; ++i) {
        frame.contacts[i].active = 1u;
        frame.contacts[i].id = (uint8_t)(ids[i] & 0xff);
        frame.contacts[i].x = pipa_mt_scale_coord(xs[i], max_x);
        frame.contacts[i].y = pipa_mt_scale_coord(ys[i], max_y);
    }
    frame.count = (uint8_t)count;

    struct pipa_mt_hid_report rep;
    unsigned emitted = pipa_mt_build_hid_report(st, &frame, &rep);
    __builtin_memset(out_buf, 0, 1u + PIPA_MT_MAX_CONTACTS * 6u + 1u);
    out_buf[0] = PIPA_MT_REPORT_ID;
    for (unsigned i = 0; i < emitted && i < PIPA_MT_MAX_CONTACTS; ++i) {
        uint8_t *f = out_buf + 1u + i * 6u;
        f[0] = rep.slots[i].flags;
        f[1] = rep.slots[i].contact_id;
        f[2] = (uint8_t)(rep.slots[i].x & 0xffu);
        f[3] = (uint8_t)(rep.slots[i].x >> 8);
        f[4] = (uint8_t)(rep.slots[i].y & 0xffu);
        f[5] = (uint8_t)(rep.slots[i].y >> 8);
    }
    out_buf[1u + PIPA_MT_MAX_CONTACTS * 6u] = (uint8_t)emitted;
    return emitted;
}

// Dynamic CSOT vs Tianma panel/touch firmware selector (maakiopus/linux-pipa-patches 0019/0020).
// Decodes panel maker from TLMM GPIO 30 IO register and picks the matching firmware blob with safe fallback.
static inline int touch_select_panel_firmware(uint32_t gpio30_io_reg,
                                              const uint8_t *tm_data, uint32_t tm_size,
                                              const uint8_t *csot_data, uint32_t csot_size,
                                              uint8_t *out_maker,
                                              const uint8_t **out_data, uint32_t *out_size,
                                              int *out_is_csot) {
    uint8_t maker = tb_panel_maker_from_gpio30(gpio30_io_reg);
    if (out_maker) *out_maker = maker;
    return tb_select_fw_blob(maker, tm_data, tm_size, csot_data, csot_size,
                             out_data, out_size, out_is_csot);
}


// Default display & touch mounting rotation on macOS (270 deg CW / 90 deg CCW = Xiaomi Pad 6
// standard landscape: front camera on top bezel, POGO keyboard on bottom, USB-C on right).
#define TB_DEFAULT_ROTATION_MACOS 270u

static inline uint32_t tb_sanitize_rotation(uint32_t deg) {
    return (deg == 0u || deg == 90u || deg == 180u || deg == 270u) ? deg : 0u;
}

// Normalize a raw NT36532-cascade portrait touch coordinate (0..max_x, 0..max_y):
//   1. Clamp to [0, max_x] x [0, max_y].
//   2. When fix_csot_right_y != 0 (CSOT 0x36 panel running Tianma-fallback firmware), the
//      right-half Slave IC (x >= max_x / 2) reports inverted Y relative to the left-half
//      Master IC; un-invert it via y = max_y - y so both halves agree in portrait.
//   3. Apply clockwise desktop rotation (rot_deg in {0, 90, 180, 270}) to match macOS
//      WindowServer orientation so touch maps 1:1 to the rotated display.
static inline void tb_normalize_point(int32_t x, int32_t y, int32_t max_x, int32_t max_y,
                                      int fix_csot_right_y, uint32_t rot_deg,
                                      int32_t *out_x, int32_t *out_y,
                                      int32_t *out_max_x, int32_t *out_max_y) {
    if (max_x <= 0) max_x = 1;
    if (max_y <= 0) max_y = 1;
    if (x < 0) x = 0;
    else if (x > max_x) x = max_x;
    if (y < 0) y = 0;
    else if (y > max_y) y = max_y;

    if (fix_csot_right_y && x >= (max_x / 2)) {
        y = max_y - y;
    }

    int32_t rx = x, ry = y, rmx = max_x, rmy = max_y;
    switch (tb_sanitize_rotation(rot_deg)) {
    case 90u:
        rx = max_y - y;
        ry = x;
        rmx = max_y;
        rmy = max_x;
        break;
    case 180u:
        rx = max_x - x;
        ry = max_y - y;
        break;
    case 270u:
        rx = y;
        ry = max_x - x;
        rmx = max_y;
        rmy = max_x;
        break;
    default:
        break;
    }
    if (out_x) *out_x = rx;
    if (out_y) *out_y = ry;
    if (out_max_x) *out_max_x = rmx;
    if (out_max_y) *out_max_y = rmy;
}

#endif
