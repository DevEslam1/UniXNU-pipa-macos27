// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for Xiaomi Pad 6 (pipa, SM8250) Hardware Video Codec (`VenusBoard.h`).
// Compiles and runs natively on the build host with C11 (-std=c11 -O2 -Wall -Wextra -Werror).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "VenusBoard.h"

static int g_failures = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        ++g_failures; \
    } \
} while (0)

// ============================================================================
// Mock MMIO harness for GCC / VIDEOCC / Venus Iris2
// ============================================================================

struct mock_hw {
    uint32_t gcc[0x100 / 4];
    uint32_t videocc[0x1000 / 4];
    uint32_t venus_cpu[0x200 / 4];
    uint32_t venus_wrap[0x100 / 4];
    uint32_t venus_aon[0x100 / 4];
    unsigned rd_count[VENUS_WIN_COUNT];
    unsigned wr_count[VENUS_WIN_COUNT];
    int pll_fail_lock;
    int iris2_fail_uc_region;
    int iris2_timeout;
    uint32_t preset_writes;
    uint32_t doorbell_writes;
};

static uint32_t *mock_ptr(struct mock_hw *m, unsigned win, uint32_t off) {
    if (win == VENUS_WIN_GCC && off < sizeof(m->gcc)) return &m->gcc[off / 4u];
    if (win == VENUS_WIN_VIDEOCC && off < sizeof(m->videocc)) return &m->videocc[off / 4u];
    if (win == VENUS_WIN_MMIO) {
        if (off >= VENUS_CPU_CS_BASE_V6 && off < VENUS_CPU_CS_BASE_V6 + sizeof(m->venus_cpu))
            return &m->venus_cpu[(off - VENUS_CPU_CS_BASE_V6) / 4u];
        if (off >= VENUS_WRAPPER_BASE_V6 && off < VENUS_WRAPPER_BASE_V6 + sizeof(m->venus_wrap))
            return &m->venus_wrap[(off - VENUS_WRAPPER_BASE_V6) / 4u];
        if (off >= VENUS_AON_BASE_V6 && off < VENUS_AON_BASE_V6 + sizeof(m->venus_aon))
            return &m->venus_aon[(off - VENUS_AON_BASE_V6) / 4u];
    }
    return NULL;
}

static uint32_t mock_rd32(void *ctx, unsigned win, uint32_t off) {
    struct mock_hw *m = (struct mock_hw *)ctx;
    if (win < VENUS_WIN_COUNT) ++m->rd_count[win];
    uint32_t *p = mock_ptr(m, win, off);
    return p ? *p : 0xdeadbeefu;
}

static void mock_wr32(void *ctx, unsigned win, uint32_t off, uint32_t val) {
    struct mock_hw *m = (struct mock_hw *)ctx;
    if (win < VENUS_WIN_COUNT) ++m->wr_count[win];
    uint32_t *p = mock_ptr(m, win, off);
    if (!p) return;
    *p = val;

    // Simulate hardware side-effects
    if (win == VENUS_WIN_GCC && (off == VENUS_GCC_VIDEO_XO_CBCR || off == VENUS_GCC_VIDEO_AXI0_CBCR)) {
        if (val & VENUS_CBCR_ENABLE) *p &= ~VENUS_CBCR_CLK_OFF;
    } else if (win == VENUS_WIN_VIDEOCC) {
        if (off == VENUS_CC_PLL0_BASE + VENUS_PLL_OFF_OPMODE && val == VENUS_PLL_OPMODE_RUN && !m->pll_fail_lock) {
            m->videocc[(VENUS_CC_PLL0_BASE + VENUS_PLL_OFF_MODE) / 4u] |= VENUS_PLL_MODE_LOCK_DET;
        } else if (off == VENUS_CC_MVS0_CMD_RCGR && (val & VENUS_RCG_CMD_UPDATE)) {
            *p &= ~VENUS_RCG_CMD_UPDATE;
        } else if ((off == VENUS_CC_MVS0C_GDSCR || off == VENUS_CC_MVS0_GDSCR) && !(val & VENUS_GDSC_SW_COLLAPSE)) {
            *p |= VENUS_GDSC_PWR_ON;
        } else if (off == VENUS_CC_MVS0C_CBCR || off == VENUS_CC_MVS0_CBCR) {
            if (val & VENUS_CBCR_ENABLE) *p &= ~VENUS_CBCR_CLK_OFF;
        }
    } else if (win == VENUS_WIN_MMIO) {
        if (off == VENUS_REG_SM8250_PRESET_0) {
            ++m->preset_writes;
        } else if (off == VENUS_REG_CPU_IC_SOFTINT_V6 && (val & VENUS_CPU_IC_SOFTINT_H2A_V6)) {
            ++m->doorbell_writes;
        } else if (off == VENUS_REG_VIDC_CTRL_INIT && (val & VENUS_CTRL_INIT_CTRL_BIT)) {
            uint32_t *arg0 = mock_ptr(m, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_SCIACMDARG0);
            if (m->iris2_fail_uc_region) *arg0 = VENUS_SCIACMDARG0_ERR_UC_REGION;
            else if (!m->iris2_timeout)  *arg0 = VENUS_SCIACMDARG0_INIT_STATUS;
        } else if (off == VENUS_REG_AON_MVP_LPI_CTRL && (val & 1u)) {
            *mock_ptr(m, VENUS_WIN_MMIO, VENUS_REG_AON_MVP_LPI_STAT) = 1u;
        } else if (off == VENUS_REG_WRAPPER_DBLP_CTRL_V6 && val == 0u) {
            *mock_ptr(m, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_DBLP_STAT_V6) = 0u;
        }
    }
}

// ============================================================================
// Mock apps_smmu (pipa real geometry: 128 global pages, 74 context banks, 48-bit VA/PA)
// ============================================================================

struct mock_smmu {
    uint32_t idr0, idr1, idr2;
    uint32_t smr[128];
    uint32_t s2cr[128];
    uint32_t cbar[74];
    uint32_t cba2r[74];
    uint32_t sctlr[74];
};

static uint32_t mock_smmu_rd(void *ctx, unsigned off) {
    struct mock_smmu *s = (struct mock_smmu *)ctx;
    if (off == 0x20u) return s->idr0;
    if (off == 0x24u) return s->idr1;
    if (off == 0x28u) return s->idr2;
    if (off >= 0x800u && off < 0xa00u) return s->smr[(off - 0x800u) / 4u];
    if (off >= 0xc00u && off < 0xe00u) return s->s2cr[(off - 0xc00u) / 4u];
    if (off >= 0x1000u && off < 0x1000u + 74u * 4u) return s->cbar[(off - 0x1000u) / 4u];
    if (off >= 0x1800u && off < 0x1800u + 74u * 4u) return s->cba2r[(off - 0x1800u) / 4u];
    if (off >= 128u * 4096u && ((off - 128u * 4096u) % 4096u) == 0u) {
        unsigned b = (off - 128u * 4096u) / 4096u;
        if (b < 74u) return s->sctlr[b];
    }
    return 0u;
}

static void mock_smmu_wr(void *ctx, unsigned off, uint32_t val) {
    struct mock_smmu *s = (struct mock_smmu *)ctx;
    if (off >= 0x800u && off < 0xa00u) s->smr[(off - 0x800u) / 4u] = val;
    else if (off >= 0xc00u && off < 0xe00u) s->s2cr[(off - 0xc00u) / 4u] = val;
    else if (off >= 0x1000u && off < 0x1000u + 74u * 4u) s->cbar[(off - 0x1000u) / 4u] = val;
    else if (off >= 0x1800u && off < 0x1800u + 74u * 4u) s->cba2r[(off - 0x1800u) / 4u] = val;
    else if (off >= 128u * 4096u && ((off - 128u * 4096u) % 4096u) == 0u) {
        unsigned b = (off - 128u * 4096u) / 4096u;
        if (b < 74u) s->sctlr[b] = val;
    }
}

static void init_pipa_smmu(struct mock_smmu *s) {
    memset(s, 0, sizeof(*s));
    s->idr0 = (1u << 30) | 128u;      // S1TS=1, 128 SMRs
    s->idr1 = (6u << 28) | 74u;       // 2^(6+1)=128 global pages, 74 context banks
    s->idr2 = (1u << 12) | 0x555u;    // PTFSv8_4K=1, 48-bit IAS/OAS/UBS
    // Pre-occupy slot 0 with UFS/touch bypass on bank 73 to ensure sharing works
    s->smr[0] = 0x80000000u | 0x5a3u;
    s->s2cr[0] = 73u;
    s->sctlr[73] = 0u;
    s->cbar[73] = 0x10000u;
    s->cba2r[73] = 1u;
}

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

// ============================================================================
// Tests
// ============================================================================

static void test_hardware_constants(void) {
    CHECK(VENUS_MMIO_BASE == 0x0aa00000ULL);
    CHECK(VENUS_MMIO_SIZE == 0x00100000ULL);
    CHECK(VENUS_VIDEOCC_BASE == 0x0abf0000ULL);
    CHECK(VENUS_VIDEOCC_SIZE == 0x00010000ULL);
    CHECK(VENUS_GCC_VIDEO_PAGE == 0x0010b000ULL);
    CHECK(VENUS_APPS_SMMU_BASE == 0x15000000ULL);
    CHECK(VENUS_SMMU_SID_PRIMARY == 0x2100u);
    CHECK(VENUS_SMMU_SID_MASK == 0x0400u);
    CHECK(VENUS_SMMU_SID_SECONDARY == 0x2500u);
    CHECK(VENUS_FW_MEM_PHYS == 0x86e00000ULL);
    CHECK(VENUS_FW_MEM_SIZE == 0x00500000ULL);
    CHECK(VENUS_GIC_SPI == 174u && VENUS_GIC_INTID == 206u);
    CHECK(VENUS_PAS_ID == 9u);
    CHECK(VENUS_DMA_ADDR_LIMIT == 0xe0000000ULL);
    CHECK(VENUS_REG_CPU_IC_SOFTINT_V6 == 0x0a0150u);
    CHECK(VENUS_REG_SM8250_PRESET_0 == 0x0b0088u);
    CHECK(VENUS_SCM_FN_PAS_INIT_IMAGE == 0x42000201u);
    CHECK(VENUS_SCM_FN_PAS_MEM_SETUP == 0x42000202u);
    CHECK(VENUS_SCM_FN_PAS_AUTH_AND_RESET == 0x42000205u);
    CHECK(VENUS_SCM_FN_PAS_SHUTDOWN == 0x42000206u);
    CHECK(VENUS_SCM_FN_SET_REMOTE_STATE == 0x4200010au);

    // Wire-format struct sizes must exactly match Linux hfi_venus.c / hfi_cmds.h
    CHECK(sizeof(struct venus_hfi_qtable_hdr) == 24u);
    CHECK(sizeof(struct venus_hfi_qhdr) == 56u);
    CHECK(venus_hfi_table_header_bytes() == 24u + 3u * 56u);
    CHECK(sizeof(struct venus_hfi_pkt_hdr) == 8u);
    CHECK(sizeof(struct venus_hfi_session_hdr) == 12u);
    CHECK(sizeof(struct venus_hfi_sys_init_pkt) == 12u);
    CHECK(sizeof(struct venus_hfi_session_init_pkt) == 20u);
    CHECK(sizeof(struct venus_hfi_session_etb_dec_pkt) == 60u);
    CHECK(sizeof(struct venus_hfi_session_etb_enc_pkt) == 64u);
    CHECK(sizeof(struct venus_hfi_session_ftb_pkt) == 44u);
}

static void test_stage1_snapshot_gating(void) {
    struct mock_hw hw;
    memset(&hw, 0, sizeof(hw));
    hw.gcc[VENUS_GCC_VIDEO_AXI0_CBCR / 4u] = VENUS_CBCR_CLK_OFF;
    hw.gcc[VENUS_GCC_VIDEO_XO_CBCR / 4u] = VENUS_CBCR_CLK_OFF;
    hw.videocc[VENUS_CC_MVS0C_CBCR / 4u] = VENUS_CBCR_CLK_OFF;
    *mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_HW_VERSION) = 0x50040001u;

    struct venus_io io = { &hw, mock_rd32, mock_wr32, NULL };
    struct venus_snapshot s;
    const unsigned all_wins = (1u << VENUS_WIN_GCC) | (1u << VENUS_WIN_VIDEOCC) | (1u << VENUS_WIN_MMIO);

    // 1. GCC_VIDEO_AHB off -> neither videocc nor venus MMIO may be touched!
    venus_snapshot_read(&io, all_wins, &s);
    CHECK(s.videocc_read == 0);
    CHECK(s.venus_read == 0);
    CHECK(hw.rd_count[VENUS_WIN_VIDEOCC] == 0u);
    CHECK(hw.rd_count[VENUS_WIN_MMIO] == 0u);

    // 2. GCC_VIDEO_AHB on, MVS0C_GDSC off -> videocc read, venus skipped
    hw.gcc[VENUS_GCC_VIDEO_AHB_CBCR / 4u] = VENUS_CBCR_ENABLE;
    venus_snapshot_read(&io, all_wins, &s);
    CHECK(s.videocc_read == 1);
    CHECK(s.venus_read == 0);
    CHECK(hw.rd_count[VENUS_WIN_MMIO] == 0u);

    // 3. GCC_VIDEO_AXI0 + MVS0C_GDSC + MVS0C_CBCR all on -> venus HW_VERSION read & decoded
    hw.gcc[VENUS_GCC_VIDEO_AXI0_CBCR / 4u] = VENUS_CBCR_ENABLE;
    hw.videocc[VENUS_CC_MVS0C_GDSCR / 4u] = VENUS_GDSC_PWR_ON;
    hw.videocc[VENUS_CC_MVS0C_CBCR / 4u] = VENUS_CBCR_ENABLE;
    venus_snapshot_read(&io, all_wins, &s);
    CHECK(s.venus_read == 1);
    CHECK(s.hw_version == 0x50040001u);
    uint32_t maj = 0, min = 0, step = 0;
    venus_decode_hw_version(s.hw_version, &maj, &min, &step);
    CHECK(maj == 5u && min == 4u && step == 1u);
}

static void test_stage2_clocks_and_smmu(void) {
    struct mock_hw hw;
    memset(&hw, 0, sizeof(hw));
    hw.gcc[VENUS_GCC_VIDEO_AXI0_CBCR / 4u] = VENUS_CBCR_CLK_OFF;
    hw.gcc[VENUS_GCC_VIDEO_XO_CBCR / 4u] = VENUS_CBCR_CLK_OFF;
    hw.videocc[VENUS_CC_MVS0C_GDSCR / 4u] = VENUS_GDSC_SW_COLLAPSE;
    hw.videocc[VENUS_CC_MVS0_GDSCR / 4u] = VENUS_GDSC_SW_COLLAPSE;
    hw.videocc[VENUS_CC_MVS0C_CBCR / 4u] = VENUS_CBCR_CLK_OFF;
    hw.videocc[VENUS_CC_MVS0_CBCR / 4u] = VENUS_CBCR_CLK_OFF;
    hw.videocc[VENUS_CC_MVS0C_DIV2_RO / 4u] = 2u; // hardware RO /3 divider
    hw.videocc[VENUS_CC_MVS0_DIV_RO / 4u] = 2u;

    struct venus_io io = { &hw, mock_rd32, mock_wr32, NULL };
    struct venus_clock_report rep;

    // Cold PLL0 + RCG2 + GDSCs + CBCRs bring-up
    CHECK(venus_power_clocks_enable(&io, &rep) == 0);
    CHECK(rep.step_failed == 0u);
    CHECK((rep.pll0_mode & (VENUS_PLL_MODE_LOCK_DET | VENUS_PLL_MODE_OUTCTRL | VENUS_PLL_MODE_RESET_N)) ==
          (VENUS_PLL_MODE_LOCK_DET | VENUS_PLL_MODE_OUTCTRL | VENUS_PLL_MODE_RESET_N));
    CHECK(hw.videocc[(VENUS_CC_PLL0_BASE + VENUS_PLL_OFF_L_VAL) / 4u] == VENUS_PLL0_CFG_L);
    CHECK(hw.videocc[(VENUS_CC_PLL0_BASE + VENUS_PLL_OFF_ALPHA_VAL) / 4u] == VENUS_PLL0_CFG_ALPHA);
    CHECK(hw.videocc[VENUS_CC_MVS0_CFG_RCGR / 4u] == ((VENUS_RCG_SRC_SEL_PLL0 << 8) | VENUS_RCG_HID_DIV1));
    CHECK(venus_gdsc_on(rep.mvs0c_gdscr) && venus_gdsc_on(rep.mvs0_gdscr));
    CHECK(venus_cbcr_on(rep.mvs0c_cbcr) && venus_cbcr_on(rep.mvs0_cbcr));
    CHECK(rep.mvs0c_div_ro == 2u && rep.mvs0_div_ro == 2u);

    // Bootloader-already-locked PLL0 must not be disturbed
    hw.wr_count[VENUS_WIN_VIDEOCC] = 0u;
    CHECK(venus_configure_enable_pll0(&io) == 0);
    CHECK(hw.wr_count[VENUS_WIN_VIDEOCC] == 0u);

    // PLL lock failure must fail cleanly at step 5
    memset(&hw, 0, sizeof(hw));
    hw.pll_fail_lock = 1;
    CHECK(venus_power_clocks_enable(&io, &rep) == -5);
    CHECK(rep.step_failed == 5u);

    // apps_smmu dual-SID (0x2100 + 0x2500) bypass on pipa's 74-bank geometry
    struct mock_smmu smmu;
    init_pipa_smmu(&smmu);
    struct smmu_io sio = { &smmu, mock_smmu_rd, mock_smmu_wr };
    struct venus_smmu_result sres;

    // Reject >= 0xe0000000 DMA addresses
    CHECK(venus_smmu_configure_streams(&sio, 0xe0000000ULL, 0x100000ULL, &sres) == -1);
    CHECK(venus_smmu_configure_streams(&sio, 0xdf800000ULL, 0x1000000ULL, &sres) == -1);

    // Accept valid DMA range below 0xe0000000 and map both 0x2100 & 0x2500 sharing bank 73
    CHECK(venus_smmu_configure_streams(&sio, 0x90000000ULL, 0x01000000ULL, &sres) == 0);
    CHECK(sres.primary.bank == 73u && sres.secondary.bank == 73u);
    CHECK(sres.primary.slot == 1u && sres.secondary.slot == 2u);
    CHECK(smmu.smr[1] == (0x80000000u | VENUS_SMMU_SID_PRIMARY));
    CHECK(smmu.smr[2] == (0x80000000u | VENUS_SMMU_SID_SECONDARY));
    CHECK(smmu.s2cr[1] == 73u && smmu.s2cr[2] == 73u);

    // Re-running must reuse existing slots idempotently
    CHECK(venus_smmu_configure_streams(&sio, 0x90000000ULL, 0x01000000ULL, &sres) == 0);
    CHECK(sres.primary.reuse == 1 && sres.secondary.reuse == 1);
}

static void test_pil_elf32_validator(void) {
    uint8_t img[512];
    memset(img, 0, sizeof(img));

    // Build minimal valid ELF32 LE Xtensa PIL MBN:
    // ph[0]: ELF header+phdrs metadata (type=0, filesz=148)
    // ph[1]: QCOM hash segment (type=0, flags=0x2200000 -> seg_type=2, off=160, filesz=32)
    // ph[2]: relocatable PT_LOAD code segment (paddr=0x0f500000, off=256, filesz=64, memsz=0x10000, flags=0x08000005)
    img[0] = 0x7fu; img[1] = 'E'; img[2] = 'L'; img[3] = 'F';
    img[4] = 1u; img[5] = 1u; // ELF32 LE
    put_le16(img + 18, VENUS_ELF_MACHINE_XTENSA);
    put_le32(img + 24, 0x0f500000u); // entry
    put_le32(img + 28, 52u);         // phoff
    put_le16(img + 42, 32u);         // phentsize
    put_le16(img + 44, 3u);          // phnum

    // ph[0]
    put_le32(img + 52 + 0, 0u);
    put_le32(img + 52 + 16, 148u);
    put_le32(img + 52 + 24, 0x07000000u);
    // ph[1] hash
    put_le32(img + 84 + 0, 0u);
    put_le32(img + 84 + 4, 160u);
    put_le32(img + 84 + 16, 32u);
    put_le32(img + 84 + 24, 0x02200000u);
    // ph[2] PT_LOAD
    put_le32(img + 116 + 0, VENUS_ELF_PT_LOAD);
    put_le32(img + 116 + 4, 256u);
    put_le32(img + 116 + 12, 0x0f500000u);
    put_le32(img + 116 + 16, 64u);
    put_le32(img + 116 + 20, 0x10000u);
    put_le32(img + 116 + 24, 0x08000005u);

    struct venus_elf_info info;
    CHECK(venus_elf_validate_mbn(img, sizeof(img), &info) == 0);
    CHECK(info.entry == 0x0f500000u);
    CHECK(info.hash_idx == 1u && info.hash_offset == 160u && info.hash_filesz == 32u);
    CHECK(info.relocatable == 1 && info.loadable_count == 1u);
    CHECK(info.load_lo == 0x0f500000u && info.load_span == 0x10000u);

    // Reject wrong e_machine (e.g. ARM=40 from old kona_orig_mbn)
    put_le16(img + 18, 40u);
    CHECK(venus_elf_validate_mbn(img, sizeof(img), &info) == -4);
    put_le16(img + 18, VENUS_ELF_MACHINE_XTENSA);

    // Reject span > 5 MiB video_mem
    put_le32(img + 116 + 20, 0x00600000u);
    CHECK(venus_elf_validate_mbn(img, sizeof(img), &info) == -13);
    put_le32(img + 116 + 20, 0x10000u);

    // Reject missing hash segment
    put_le32(img + 84 + 24, 0x00000000u);
    CHECK(venus_elf_validate_mbn(img, sizeof(img), &info) == -11);
}

static void test_iris2_boot_and_halt(void) {
    struct mock_hw hw;
    memset(&hw, 0, sizeof(hw));
    *mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_HW_VERSION) = 0x60010000u;
    *mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_INTR_MASK) = 0xffffffffu;
    *mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_DBLP_STAT_V6) = 0x7u;

    struct venus_io io = { &hw, mock_rd32, mock_wr32, NULL };
    uint32_t ver = 0u;

    CHECK(venus_iris2_boot_core(&io, 0x91000000u, 0x00100000u, 0x91100000u, &ver) == 0);
    CHECK(ver == 0x60010000u);
    CHECK(hw.preset_writes == 1u);
    CHECK(*mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_UC_REGION_ADDR) == 0x91000000u);
    CHECK(*mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_UC_REGION_SIZE) == 0x00100000u);
    CHECK(*mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_SCIACMDARG2) == 0x91000000u);
    CHECK(*mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_SCIACMDARG1) == 0x01u);
    CHECK(*mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_SFR_ADDR) == 0x91100000u);
    CHECK(*mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_H2XSOFTINTEN) == 0x1u);
    CHECK(*mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_X2RPMH_V6) == 0x0u);
    CHECK((*mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_INTR_MASK) &
           (VENUS_WRAPPER_INTR_A2H | VENUS_WRAPPER_INTR_A2HWD_V6)) == 0u);

    venus_iris2_ring_doorbell(&io);
    CHECK(hw.doorbell_writes == 1u);

    *mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_INTR_STATUS) = VENUS_WRAPPER_INTR_A2H;
    CHECK(venus_iris2_ack_irq(&io) == VENUS_WRAPPER_INTR_A2H);
    CHECK(*mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_A2HSOFTINTCLR) == 1u);

    // Halt AXI
    CHECK(venus_iris2_halt_axi(&io) == 0);
    CHECK(*mock_ptr(&hw, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_X2RPMH_V6) == 0x3u);

    // Invalid UC_REGION error path
    memset(&hw, 0, sizeof(hw));
    hw.iris2_fail_uc_region = 1;
    CHECK(venus_iris2_boot_core(&io, 0x91000000u, 0x00100000u, 0u, &ver) == -3);

    // Out-of-range DMA address rejected
    CHECK(venus_iris2_boot_core(&io, 0xe0000000u, 0x00100000u, 0u, &ver) == -1);
}

static void test_hfi_queues_and_packets(void) {
    // Use small 128-byte per-queue rings to exercise wraparound thoroughly!
    uint8_t arena[1024];
    struct venus_hfi_ring_ctx ring;
    CHECK(venus_hfi_ring_init(&ring, arena, 0x92000000u, 128u) == 0);
    CHECK(ring.tbl_hdr->num_q == 3u && ring.tbl_hdr->num_active_q == 3u);
    CHECK(ring.q[VENUS_IFACEQ_CMD_IDX].qhdr->rx_req == 1u);
    CHECK(ring.q[VENUS_IFACEQ_MSG_IDX].qhdr->rx_req == 1u);
    CHECK(ring.q[VENUS_IFACEQ_DBG_IDX].qhdr->rx_req == 0u); // debug queue must not request IRQ

    // Empty read returns -61 (ENODATA) and preserves rx_req semantics
    uint8_t rxbuf[256];
    uint32_t tx_req = 99u;
    CHECK(venus_hfi_queue_read(&ring.q[VENUS_IFACEQ_MSG_IDX], rxbuf, sizeof(rxbuf), &tx_req) == -61);
    CHECK(ring.q[VENUS_IFACEQ_MSG_IDX].qhdr->rx_req == 1u && tx_req == 0u);
    CHECK(venus_hfi_queue_read(&ring.q[VENUS_IFACEQ_DBG_IDX], rxbuf, sizeof(rxbuf), &tx_req) == -61);
    CHECK(ring.q[VENUS_IFACEQ_DBG_IDX].qhdr->rx_req == 0u);

    // Push SYS_INIT, SYS_IMAGE_VERSION, SYS_PING, and SESSION_INIT (H.264/HEVC/VP9) with wraparound
    struct venus_hfi_sys_init_pkt sys_init;
    venus_pkt_sys_init(&sys_init);
    CHECK(sys_init.hdr.size == 12u && sys_init.hdr.pkt_type == HFI_CMD_SYS_INIT && sys_init.arch_type == HFI_VIDEO_ARCH_OX);

    struct venus_hfi_sys_get_prop_pkt img_ver;
    venus_pkt_sys_image_version(&img_ver);
    CHECK(img_ver.hdr.pkt_type == HFI_CMD_SYS_GET_PROPERTY && img_ver.property == HFI_PROPERTY_SYS_IMAGE_VERSION);

    struct venus_hfi_session_init_pkt sess_h264, sess_hevc, sess_vp9, sess_enc;
    CHECK(venus_pkt_session_init(&sess_h264, 0x101u, HFI_SESSION_TYPE_DEC, HFI_VIDEO_CODEC_H264) == 0);
    CHECK(venus_pkt_session_init(&sess_hevc, 0x102u, HFI_SESSION_TYPE_DEC, HFI_VIDEO_CODEC_HEVC) == 0);
    CHECK(venus_pkt_session_init(&sess_vp9,  0x103u, HFI_SESSION_TYPE_DEC, HFI_VIDEO_CODEC_VP9)  == 0);
    CHECK(venus_pkt_session_init(&sess_enc,  0x201u, HFI_SESSION_TYPE_ENC, HFI_VIDEO_CODEC_HEVC) == 0);
    // VP9 encode is not supported on SM8250 Venus Iris2
    CHECK(venus_pkt_session_init(&sess_enc,  0x202u, HFI_SESSION_TYPE_ENC, HFI_VIDEO_CODEC_VP9)  == -22);

    // Push and pop across wraparound multiple times on the 128-byte CMD queue
    struct venus_hfi_queue *cmdq = &ring.q[VENUS_IFACEQ_CMD_IDX];
    uint32_t rx_req = 0u;
    for (unsigned round = 0; round < 10u; ++round) {
        struct venus_hfi_session_etb_dec_pkt etb;
        CHECK(venus_pkt_session_etb_dec(&etb, 0x101u, 0x93000000ULL + round * 4096u,
                                        4096u, 1500u + round, 0u, 33333ULL * round,
                                        HFI_BUFFERFLAG_ENDOFFRAME, 0xa000u + round) == 0);
        CHECK(venus_hfi_queue_write(cmdq, &etb, &rx_req) == 0);
        CHECK(rx_req == 1u);

        struct venus_hfi_session_ftb_pkt ftb;
        CHECK(venus_pkt_session_ftb(&ftb, 0x101u, 0u, 0x94000000ULL + round * 4096u, 3133440u, 0xb000u + round) == 0);
        CHECK(venus_hfi_queue_write(cmdq, &ftb, &rx_req) == 0);

        // Next 60B ETB won't fit in remaining 24B of 128B ring -> must return -28 (ENOSPC) and set tx_req=1
        CHECK(venus_hfi_queue_write(cmdq, &etb, &rx_req) == -28);
        CHECK(cmdq->qhdr->tx_req == 1u);

        // Pop both and verify bit-exact match
        struct venus_hfi_session_etb_dec_pkt got_etb;
        struct venus_hfi_session_ftb_pkt got_ftb;
        CHECK(venus_hfi_queue_read(cmdq, &got_etb, sizeof(got_etb), &tx_req) == 0);
        CHECK(tx_req == 1u);
        CHECK(memcmp(&got_etb, &etb, sizeof(etb)) == 0);

        CHECK(venus_hfi_queue_read(cmdq, &got_ftb, sizeof(got_ftb), &tx_req) == 0);
        CHECK(memcmp(&got_ftb, &ftb, sizeof(ftb)) == 0);
    }

    // Corrupt packet on MSG queue must return -74 (EBADMSG) and recover read_idx == write_idx
    struct venus_hfi_queue *msgq = &ring.q[VENUS_IFACEQ_MSG_IDX];
    uint32_t bad_pkt[2] = { 99999u, HFI_MSG_SYS_INIT };
    memcpy(msgq->kva, bad_pkt, sizeof(bad_pkt));
    msgq->qhdr->read_idx = 0u;
    msgq->qhdr->write_idx = 2u;
    CHECK(venus_hfi_queue_read(msgq, rxbuf, sizeof(rxbuf), &tx_req) == -74);
    CHECK(msgq->qhdr->read_idx == msgq->qhdr->write_idx);

    // Verify message parsing: SYS_INIT_DONE, EBD, FBD (decoder uncompressed & encoder compressed), EVENT_NOTIFY
    uint8_t msg[128];
    struct venus_hfi_msg_info mi;

    memset(msg, 0, sizeof(msg));
    put_le32(msg + 0, 16u);
    put_le32(msg + 4, HFI_MSG_SYS_INIT);
    put_le32(msg + 8, HFI_ERR_NONE);
    CHECK(venus_hfi_parse_msg(msg, 16u, 0, &mi) == 0);
    CHECK(mi.pkt_type == HFI_MSG_SYS_INIT && mi.error_type == HFI_ERR_NONE);

    memset(msg, 0, sizeof(msg));
    put_le32(msg + 0, 100u);
    put_le32(msg + 4, HFI_MSG_SESSION_FILL_BUFFER);
    put_le32(msg + 8, 0x101u);
    put_le32(msg + 20, HFI_ERR_NONE);
    put_le32(msg + 24, 0x00000001u); // ts_hi
    put_le32(msg + 28, 0x00000020u); // ts_lo
    put_le32(msg + 52, 3133440u);    // filled_len
    put_le32(msg + 60, 1920u);       // frame_width
    put_le32(msg + 64, 1080u);       // frame_height
    put_le32(msg + 84, 0xb007u);     // output_tag
    put_le32(msg + 92, 0x94000000u); // packet_buffer
    CHECK(venus_hfi_parse_msg(msg, 100u, 0, &mi) == 0);
    CHECK(mi.session_id == 0x101u && mi.width == 1920u && mi.height == 1080u);
    CHECK(mi.filled_len == 3133440u && mi.tag == 0xb007u && mi.dma_addr == 0x94000000u);
    CHECK(mi.timestamp_us == 0x0000000100000020ULL);

    memset(msg, 0, sizeof(msg));
    put_le32(msg + 0, 72u);
    put_le32(msg + 4, HFI_MSG_SESSION_FILL_BUFFER);
    put_le32(msg + 8, 0x201u);
    put_le32(msg + 48, 65432u);      // filled_len
    put_le32(msg + 56, 0xc009u);     // output_tag
    put_le32(msg + 64, 0x95000000u); // packet_buffer
    CHECK(venus_hfi_parse_msg(msg, 72u, 1, &mi) == 0);
    CHECK(mi.session_id == 0x201u && mi.filled_len == 65432u && mi.tag == 0xc009u && mi.dma_addr == 0x95000000u);

    memset(msg, 0, sizeof(msg));
    put_le32(msg + 0, 24u);
    put_le32(msg + 4, HFI_MSG_EVENT_NOTIFY);
    put_le32(msg + 8, 0x101u);
    put_le32(msg + 12, HFI_EVENT_SEQ_CHANGED_INSUFFICIENT);
    put_le32(msg + 16, 3840u);
    put_le32(msg + 20, 2160u);
    CHECK(venus_hfi_parse_msg(msg, 24u, 0, &mi) == 0);
    CHECK(mi.event_id == HFI_EVENT_SEQ_CHANGED_INSUFFICIENT && mi.width == 3840u && mi.height == 2160u);
}

static void test_nv12_and_opp_scaling(void) {
    struct venus_nv12_layout l;
    // 1920x1080 -> y_stride=1920 (div by 128), y_scanlines=1088 (aligned 32), uv_scanlines=544 (aligned 16)
    CHECK(venus_nv12_calc_layout(1920u, 1080u, &l) == 0);
    CHECK(l.y_stride == 1920u && l.y_scanlines == 1088u);
    CHECK(l.y_plane_bytes == 1920u * 1088u);
    CHECK(l.uv_offset == l.y_plane_bytes);
    CHECK(l.uv_plane_bytes == 1920u * 544u);
    CHECK((l.total_bytes & 4095u) == 0u && l.total_bytes >= l.y_plane_bytes + l.uv_plane_bytes);

    // 3840x2160 -> y_stride=3840 (div by 128), y_scanlines=2176 (aligned 32)
    CHECK(venus_nv12_calc_layout(3840u, 2160u, &l) == 0);
    CHECK(l.y_stride == 3840u && l.y_scanlines == 2176u);

    // Reject out-of-range dimensions
    CHECK(venus_nv12_calc_layout(32u, 32u, &l) == -22);
    CHECK(venus_nv12_calc_layout(8192u, 4320u, &l) == -22);

    // SM8250 OPP table matching sm8250.dtsi venus_opp_table & core.c sm8250_freq_table
    CHECK(venus_select_opp_hz(1920u, 1080u, 30u) == VENUS_OPP_SVS_LOW_HZ);
    CHECK(venus_select_opp_hz(1920u, 1080u, 60u) == VENUS_OPP_SVS_HZ);
    CHECK(venus_select_opp_hz(3840u, 2160u, 30u) == VENUS_OPP_SVS_L1_HZ);
    CHECK(venus_select_opp_hz(3840u, 2160u, 60u) == VENUS_OPP_NOM_HZ);
    CHECK(venus_select_opp_hz(4096u, 2160u, 240u) == 0u); // exceeds max_load 7833600
}

static void test_sm8250_iris_gen1_fixes(void) {
    // Patch 0088: SM8250 secure CP layout
    CHECK(VENUS_CP_START == 0ULL);
    CHECK(VENUS_CP_SIZE == 0x25800000ULL);
    CHECK(VENUS_CP_NONPIXEL_START == 0x01000000ULL);
    CHECK(VENUS_CP_NONPIXEL_SIZE == 0x24800000ULL);
    CHECK(venus_cp_layout_valid() == 1);

    // Patch 0173/0201: Linear NV12 & P010 only; reject UBWC 4.0
    CHECK(venus_color_fmt_is_linear(HFI_COLOR_FORMAT_NV12) == 1);
    CHECK(venus_color_fmt_is_linear(HFI_COLOR_FORMAT_P010) == 1);
    CHECK(venus_color_fmt_is_linear(HFI_COLOR_FORMAT_NV12_UBWC) == 0);
    CHECK(venus_color_fmt_is_linear(0xc002u) == 0); // TP10 UBWC rejected

    struct venus_hfi_session_prop_format_pkt cf;
    CHECK(venus_pkt_session_set_format(&cf, 0x101u, HFI_BUFFER_OUTPUT, HFI_COLOR_FORMAT_NV12) == 0);
    CHECK(venus_pkt_session_set_format(&cf, 0x101u, HFI_BUFFER_OUTPUT, HFI_COLOR_FORMAT_P010) == 0);
    CHECK(venus_pkt_session_set_format(&cf, 0x101u, HFI_BUFFER_OUTPUT, HFI_COLOR_FORMAT_NV12_UBWC) == -22);

    // P010 1920x1080 -> y_stride = ALIGN(1920*2, 256) = 3840, y_scanlines = 1088, 4 KiB page total
    struct venus_nv12_layout p010;
    CHECK(venus_p010_calc_layout(1920u, 1080u, &p010) == 0);
    CHECK(p010.y_stride == 3840u && p010.y_scanlines == 1088u);
    CHECK(p010.y_plane_bytes == 3840u * 1088u);
    CHECK((p010.total_bytes & 4095u) == 0u);

    // P010 1280x720 -> ALIGN(2560, 256) = 2560, y_scanlines = ALIGN(720, 32) = 736
    CHECK(venus_p010_calc_layout(1280u, 720u, &p010) == 0);
    CHECK(p010.y_stride == 2560u && p010.y_scanlines == 736u);

    // Patch 0195: SM8250 VP9 non-secure session property packet
    struct venus_hfi_session_prop_u32_pkt sec;
    venus_pkt_session_set_secure(&sec, 0x103u, 0u);
    CHECK(sec.shdr.hdr.size == sizeof(sec));
    CHECK(sec.shdr.hdr.pkt_type == HFI_CMD_SESSION_SET_PROPERTY);
    CHECK(sec.shdr.session_id == 0x103u);
    CHECK(sec.num_properties == 1u);
    CHECK(sec.property == HFI_PROPERTY_PARAM_SECURE_SESSION);
    CHECK(sec.value == 0u);

    // Patch 0196: preserve timestamp_us on error FBD messages
    uint8_t msg[128];
    memset(msg, 0, sizeof(msg));
    put_le32(msg + 0, 100u);
    put_le32(msg + 4, HFI_MSG_SESSION_FILL_BUFFER);
    put_le32(msg + 8, 0x103u);
    put_le32(msg + 20, 0x05u);       // non-zero error
    put_le32(msg + 24, 0u);          // ts_hi
    put_le32(msg + 28, 123456u);     // ts_lo
    put_le32(msg + 52, 0u);          // empty payload on error
    struct venus_hfi_msg_info mi;
    CHECK(venus_hfi_parse_msg(msg, 100u, 0, &mi) == 0);
    CHECK(mi.error_type == 0x05u && mi.filled_len == 0u && mi.timestamp_us == 123456ULL);
}

int main(void) {
    test_hardware_constants();
    test_stage1_snapshot_gating();
    test_stage2_clocks_and_smmu();
    test_pil_elf32_validator();
    test_iris2_boot_and_halt();
    test_hfi_queues_and_packets();
    test_nv12_and_opp_scaling();
    test_sm8250_iris_gen1_fixes();

    if (g_failures) {
        fprintf(stderr, "VenusTests: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("VenusTests: all tests passed\n");
    return 0;
}
