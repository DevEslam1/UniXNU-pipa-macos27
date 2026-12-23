// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for UsbHostBoard.h (SM8250 / Xiaomi Pad 6 pipa primary USB3 DWC3 / xHCI host bring-up).
// Compile & run: cc -std=c11 -Wall -Wextra -Werror UsbHostTests.c && ./a.out
#include "UsbHostBoard.h"
#include "SmmuBypass.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

// ============================================================================
// Simulated SM8250 USB3 MMIO + PM8150B SPMI Harness
// ============================================================================

struct mock_usb_hw {
    uint32_t gcc[0x90000 / 4];
    uint32_t qscratch[0x400 / 4];
    uint32_t dwc3_globals[0x1000 / 4];
    uint32_t xhci[0x8000 / 4];
    uint32_t hsphy[0x400 / 4];
    uint32_t qmpphy[0x3000 / 4];

    uint8_t spmi_dcdc[256];
    uint8_t spmi_usbin[256];
    uint8_t spmi_typec[256];

    int simulate_qmp_timeout;
    int hs_bcr_pulses;
    int usb30_bcr_pulses;
    int qmp_init_writes;
    int dwc3_soft_resets;
    int total_writes;
};

static uint32_t *win_ptr(struct mock_usb_hw *hw, unsigned win, uint32_t off) {
    if (off & 3u) return NULL;
    switch (win) {
        case USBH_WIN_GCC:          return off < sizeof(hw->gcc) ? &hw->gcc[off / 4u] : NULL;
        case USBH_WIN_QSCRATCH:     return off < sizeof(hw->qscratch) ? &hw->qscratch[off / 4u] : NULL;
        case USBH_WIN_DWC3_GLOBALS: return off < sizeof(hw->dwc3_globals) ? &hw->dwc3_globals[off / 4u] : NULL;
        case USBH_WIN_XHCI:         return off < sizeof(hw->xhci) ? &hw->xhci[off / 4u] : NULL;
        case USBH_WIN_HSPHY:        return off < sizeof(hw->hsphy) ? &hw->hsphy[off / 4u] : NULL;
        case USBH_WIN_QMPPHY:       return off < sizeof(hw->qmpphy) ? &hw->qmpphy[off / 4u] : NULL;
        default: return NULL;
    }
}

static int mock_read32(void *cookie, unsigned win, uint32_t off, uint32_t *out) {
    struct mock_usb_hw *hw = (struct mock_usb_hw *)cookie;
    uint32_t *p = win_ptr(hw, win, off);
    if (!p) return -1;
    *out = *p;
    return 0;
}

static int mock_write32(void *cookie, unsigned win, uint32_t off, uint32_t val) {
    struct mock_usb_hw *hw = (struct mock_usb_hw *)cookie;
    uint32_t *p = win_ptr(hw, win, off);
    if (!p) return -1;
    hw->total_writes++;

    if (win == USBH_WIN_GCC) {
        if (off == USBH_GCC_USB30_PRIM_GDSCR) {
            if (!(val & USBH_GDSC_SW_COLLAPSE)) val |= USBH_GDSC_PWR_ON;
            else val &= ~USBH_GDSC_PWR_ON;
        } else if (off == USBH_GCC_MASTER_CMD_RCGR || off == USBH_GCC_MOCK_UTMI_CMD_RCGR || off == USBH_GCC_PHY_AUX_CMD_RCGR) {
            // Hardware clears UPDATE immediately on valid RCG transition.
            val &= ~USBH_RCG_CMD_UPDATE;
        } else if (off == USBH_GCC_USB30_PRIM_MASTER_CBCR || off == USBH_GCC_USB30_PRIM_SLEEP_CBCR ||
                   off == USBH_GCC_USB30_PRIM_UTMI_CBCR || off == USBH_GCC_USB3_PRIM_AUX_CBCR ||
                   off == USBH_GCC_USB3_PRIM_COM_AUX_CBCR || off == USBH_GCC_USB3_PRIM_PIPE_CBCR ||
                   off == USBH_GCC_CFG_NOC_USB3_AXI_CBCR || off == USBH_GCC_AGGRE_USB3_AXI_CBCR ||
                   off == USBH_GCC_USB3_SEC_CLKREF_EN) {
            if (val & USBH_CBCR_ENABLE) val &= ~USBH_CBCR_CLK_OFF;
            else val |= USBH_CBCR_CLK_OFF;
        } else if (off == USBH_GCC_QUSB2PHY_PRIM_BCR && (val & USBH_BCR_BLK_ARES)) {
            hw->hs_bcr_pulses++;
        } else if (off == USBH_GCC_USB30_PRIM_BCR && (val & USBH_BCR_BLK_ARES)) {
            hw->usb30_bcr_pulses++;
        }
    } else if (win == USBH_WIN_QMPPHY) {
        if (off >= 0x1000u && off < 0x2000u && off != USBH_QMP_PCS_SW_RESET &&
            off != USBH_QMP_PCS_POWER_DOWN_CTRL && off != USBH_QMP_PCS_START_CTRL) {
            hw->qmp_init_writes++;
        }
        if (off == USBH_QMP_PCS_START_CTRL && (val & (USBH_QMP_PCS_SERDES_START | USBH_QMP_PCS_PCS_START))) {
            if (!hw->simulate_qmp_timeout) {
                hw->qmpphy[USBH_QMP_PCS_STATUS1 / 4u] &= ~USBH_QMP_PCS_PHYSTATUS_BUSY;
            }
        }
    } else if (win == USBH_WIN_DWC3_GLOBALS) {
        if (off == USBH_DWC3_GCTL) {
            if (val & USBH_DWC3_GCTL_CORESOFTRESET) {
                hw->dwc3_soft_resets++;
                // Model Synopsys RTL CORESOFTRESET wiping global registers to 24 MHz defaults:
                hw->dwc3_globals[USBH_DWC3_GSBUSCFG0 / 4u] = 0x00000001u;
                hw->dwc3_globals[USBH_DWC3_GUCTL / 4u] = (41u << USBH_DWC3_GUCTL_REFCLKPER_SHIFT);
                hw->dwc3_globals[USBH_DWC3_GFLADJ / 4u] = 0u;
                hw->dwc3_globals[USBH_DWC3_GUSB2PHYCFG0 / 4u] =
                    USBH_DWC3_GUSB2PHYCFG_SUSPHY | USBH_DWC3_GUSB2PHYCFG_ENBLSLPM;
            }
            unsigned prtcap = (val & USBH_DWC3_GCTL_PRTCAP_MASK) >> USBH_DWC3_GCTL_PRTCAP_SHIFT;
            if (prtcap == USBH_DWC3_GCTL_PRTCAP_HOST) {
                hw->dwc3_globals[USBH_DWC3_GSTS / 4u] =
                    (hw->dwc3_globals[USBH_DWC3_GSTS / 4u] & ~USBH_DWC3_GSTS_CURMOD_MASK) | USBH_DWC3_GSTS_CURMOD_HOST;
            }
        }
    }

    *p = val;
    return 0;
}

static int mock_spmi_read8(void *cookie, uint16_t ppid, uint8_t reg, uint8_t *out) {
    struct mock_usb_hw *hw = (struct mock_usb_hw *)cookie;
    if (ppid == USBH_SPMI_PPID_SMB_DCDC) { *out = hw->spmi_dcdc[reg]; return 0; }
    if (ppid == USBH_SPMI_PPID_SMB_USBIN) { *out = hw->spmi_usbin[reg]; return 0; }
    if (ppid == USBH_SPMI_PPID_SMB_TYPEC) { *out = hw->spmi_typec[reg]; return 0; }
    return -1;
}

static int mock_spmi_write8(void *cookie, uint16_t ppid, uint8_t reg, uint8_t val) {
    struct mock_usb_hw *hw = (struct mock_usb_hw *)cookie;
    if (ppid == USBH_SPMI_PPID_SMB_DCDC) { hw->spmi_dcdc[reg] = val; return 0; }
    if (ppid == USBH_SPMI_PPID_SMB_TYPEC) { hw->spmi_typec[reg] = val; return 0; }
    return -1;
}

static void init_mock_hw(struct mock_usb_hw *hw) {
    memset(hw, 0, sizeof(*hw));
    // Initial cold state: GDSC collapsed, branch clocks halted (CLK_OFF = bit 31), QMP PHYSTATUS busy.
    hw->gcc[USBH_GCC_USB30_PRIM_GDSCR / 4u] = USBH_GDSC_SW_COLLAPSE;
    hw->gcc[USBH_GCC_USB30_PRIM_MASTER_CBCR / 4u] = USBH_CBCR_CLK_OFF;
    hw->gcc[USBH_GCC_USB30_PRIM_SLEEP_CBCR / 4u] = USBH_CBCR_CLK_OFF;
    hw->gcc[USBH_GCC_USB30_PRIM_UTMI_CBCR / 4u] = USBH_CBCR_CLK_OFF;
    hw->gcc[USBH_GCC_USB3_PRIM_AUX_CBCR / 4u] = USBH_CBCR_CLK_OFF;
    hw->gcc[USBH_GCC_USB3_PRIM_COM_AUX_CBCR / 4u] = USBH_CBCR_CLK_OFF;
    hw->gcc[USBH_GCC_USB3_PRIM_PIPE_CBCR / 4u] = USBH_CBCR_CLK_OFF;
    hw->gcc[USBH_GCC_CFG_NOC_USB3_AXI_CBCR / 4u] = USBH_CBCR_CLK_OFF;
    hw->gcc[USBH_GCC_AGGRE_USB3_AXI_CBCR / 4u] = USBH_CBCR_CLK_OFF;
    hw->gcc[USBH_GCC_USB3_SEC_CLKREF_EN / 4u] = USBH_CBCR_CLK_OFF;

    hw->qmpphy[USBH_QMP_PCS_STATUS1 / 4u] = USBH_QMP_PCS_PHYSTATUS_BUSY;

    // SM8250 DWC3.1 controller ID (0x3331370a) and realistic xHCI 1.10 caps (CAPLENGTH=0x20, 2 ports: HS + SS).
    hw->dwc3_globals[USBH_DWC3_GSNPSID / 4u] = 0x3331370au;
    hw->dwc3_globals[USBH_DWC3_GSBUSCFG0 / 4u] = 0x0000000eu;
    hw->dwc3_globals[USBH_DWC3_GUCTL / 4u] = (52u << USBH_DWC3_GUCTL_REFCLKPER_SHIFT) | 0x00008010u;
    hw->dwc3_globals[USBH_DWC3_GFLADJ / 4u] = 0x000000a0u;
    hw->dwc3_globals[USBH_DWC3_GUSB2PHYCFG0 / 4u] =
        USBH_DWC3_GUSB2PHYCFG_SUSPHY | USBH_DWC3_GUSB2PHYCFG_ENBLSLPM | (5u << USBH_DWC3_GUSB2PHYCFG_USBTRDTIM_SHIFT);
    hw->dwc3_globals[USBH_DWC3_GUSB3PIPECTL0 / 4u] = USBH_DWC3_GUSB3PIPECTL_SUSPHY;
    hw->dwc3_globals[USBH_DWC3_GCTL / 4u] = (USBH_DWC3_GCTL_PRTCAP_DEVICE << USBH_DWC3_GCTL_PRTCAP_SHIFT);

    hw->xhci[USBH_XHCI_CAPLENGTH_HCIVERSION / 4u] = (0x0110u << 16) | 0x20u;
    hw->xhci[USBH_XHCI_HCSPARAMS1 / 4u] = (2u << 24) | (1u << 8) | 32u;  // 2 ports, 1 interrupter, 32 slots
    hw->xhci[USBH_XHCI_HCCPARAMS1 / 4u] = 0x0220f065u;                    // AC64=1, CSZ=1 (64B contexts)
    hw->xhci[(0x20u + USBH_XHCI_OP_USBSTS) / 4u] = USBH_XHCI_USBSTS_HCH;

    // Simulate a USB-C peripheral (keyboard/Ethernet dongle) attached on CC2 (reverse orientation):
    hw->spmi_typec[USBH_SMB_TYPEC_MISC_STATUS] =
        USBH_TYPEC_MISC_CC_ATTACHED | USBH_TYPEC_MISC_CC_ORIENTATION |
        USBH_TYPEC_MISC_DEBOUNCE_DONE | USBH_TYPEC_MISC_SNK_SRC_MODE;
    hw->spmi_typec[USBH_SMB_TYPEC_SRC_STATUS] = USBH_TYPEC_SRC_RD_OPEN;
}

// ============================================================================
// SMMU Stream 0x0000 Bypass Test (verifying SmmuBypass.h compatibility)
// ============================================================================

struct mock_smmu {
    uint32_t regs[0xd0000 / 4];
};

static uint32_t mock_smmu_rd(void *ctx, unsigned off) {
    return ((struct mock_smmu *)ctx)->regs[off / 4u];
}

static void mock_smmu_wr(void *ctx, unsigned off, uint32_t val) {
    ((struct mock_smmu *)ctx)->regs[off / 4u] = val;
}

static void test_smmu_stream0(void) {
    struct mock_smmu *s = (struct mock_smmu *)calloc(1, sizeof(*s));
    CHECK(s != NULL);
    // Geometry matching pipa's observed apps SMMU (128 global pages, 74 context banks, 48-bit IAS/OAS/UB):
    s->regs[0x20 / 4u] = (1u << 30) | 128u;        // IDR0: S1TS=1, NUMSMRG=128
    s->regs[0x24 / 4u] = (6u << 28) | 74u;         // IDR1: NUMPAGENDXB=6 (128 pages), NUMCB=74
    s->regs[0x28 / 4u] = (1u << 12) | 0x555u;      // IDR2: PTFSv8_4K=1, 48-bit addresses
    // Pre-populate slot 0 with UFS stream 0xe0 so USB stream 0x0000 picks slot 1:
    s->regs[0x800 / 4u] = 0x80000000u | 0xe0u;
    s->regs[0xc00 / 4u] = 73u;
    // Set bank 73 as already configured for bypass (SCTLR=0, CBAR=0x10000, CBA2R=1):
    s->regs[0x1000 / 4u + 73u] = 0x10000u;
    s->regs[0x1800 / 4u + 73u] = 1u;

    struct smmu_io io = { s, mock_smmu_rd, mock_smmu_wr };
    struct smmu_plan plan = smmu_plan_bypass(&io, USBH_SMMU_SID, 0x80000000ULL, 0x980000000ULL);
    CHECK(plan.error == NULL);
    CHECK(plan.slot == 1u);
    CHECK(plan.bank == 73u);
    CHECK(plan.bank_ready == 1);
    CHECK(plan.reuse == 0);
    CHECK(smmu_configure_bypass(&io, &plan, USBH_SMMU_SID) == NULL);
    CHECK(s->regs[0x800 / 4u + 1u] == (0x80000000u | USBH_SMMU_SID));
    CHECK(s->regs[0xc00 / 4u + 1u] == 73u);
    free(s);
}

static void test_smmu_nc_identity(void) {
    struct mock_smmu *s = (struct mock_smmu *)calloc(1, sizeof(*s));
    CHECK(s != NULL);
    // Exact hardware IDRs observed on Xiaomi Pad 6 (pipa) in console-ramoops:
    s->regs[0x20 / 4u] = 0x4c017e57u;  // IDR0: S1TS=1, NUMSMRG=87
    s->regs[0x24 / 4u] = 0x6000004au;  // IDR1: NUMPAGENDXB=6 (128 pages), NUMCB=74
    s->regs[0x28 / 4u] = 0x00005111u;  // IDR2: PTFSv8_4K=1, 36-bit IAS/OAS/UBS (code 1)
    // Pre-populate slot 0 -> UFS shared bypass bank 73, and slot 5 -> UEFI XhciDxe bank 5 (SCTLR=0xe0):
    s->regs[0x800 / 4u + 0u] = 0x80000000u | 0xe0u;
    s->regs[0xc00 / 4u + 0u] = 73u;
    s->regs[0x800 / 4u + 5u] = 0x80000000u | USBH_SMMU_SID;
    s->regs[0xc00 / 4u + 5u] = 5u;
    s->regs[128u * 1024u + 5u * 1024u] = 0xe0u;
    s->regs[0x1000 / 4u + 5u] = 0x1f000u;
    s->regs[0x1800 / 4u + 5u] = 1u;

    uint64_t l1[512];
    usbh_smmu_fill_identity_l1(l1);
    CHECK(l1[0] == 0ULL && l1[1] == 0ULL);
    CHECK(l1[2] == ((2ULL << 30) | (1ULL << 10) | (3ULL << 8) | (1ULL << 6) | 1ULL));
    CHECK(l1[63] == ((63ULL << 30) | (1ULL << 10) | (3ULL << 8) | (1ULL << 6) | 1ULL));
    CHECK(l1[64] == 0ULL);

    struct usbh_smmu_nc_io io = { s, mock_smmu_rd, mock_smmu_wr, NULL };
    uint64_t table_pa = 0x108000000ULL;  // realistic XNU DRAM PA (>4 GiB, <64 GiB)
    struct usbh_smmu_nc_plan plan = usbh_smmu_configure_nc(&io, USBH_SMMU_SID, table_pa);
    CHECK(plan.error == NULL);
    CHECK(plan.reclaimed == 1);
    CHECK(plan.slot == 5u);
    CHECK(plan.bank == 72u);  // skips shared bypass bank 73
    CHECK(plan.oas == 1u);
    CHECK(s->regs[0x800 / 4u + 5u] == (0x80000000u | USBH_SMMU_SID));
    CHECK(s->regs[0xc00 / 4u + 5u] == 72u);
    unsigned cb_w = (128u + 72u) * 1024u;
    CHECK(s->regs[0x1800 / 4u + 72u] == 1u);
    CHECK(s->regs[0x1000 / 4u + 72u] == USBH_SMMU_CBAR_S1_BYPASS_S2);
    CHECK(s->regs[cb_w + USBH_SMMU_CB_TCR2 / 4u] == (1u | (7u << 15)));
    CHECK(s->regs[cb_w + USBH_SMMU_CB_TCR / 4u] == USBH_SMMU_CB_TCR_64G_WB_ISH);
    CHECK(s->regs[cb_w + USBH_SMMU_CB_TTBR0_LO / 4u] == (uint32_t)table_pa);
    CHECK(s->regs[cb_w + USBH_SMMU_CB_TTBR0_HI / 4u] == (uint32_t)(table_pa >> 32));
    CHECK(s->regs[cb_w + USBH_SMMU_CB_MAIR0 / 4u] == USBH_SMMU_MAIR0_NORMAL_NC);
    CHECK(s->regs[cb_w + USBH_SMMU_CB_SCTLR / 4u] == USBH_SMMU_CB_SCTLR_S1);

    // Reject table PA outside 36-bit OAS (>= 64 GiB):
    struct usbh_smmu_nc_plan bad_pa = usbh_smmu_configure_nc(&io, USBH_SMMU_SID, (1ULL << 36));
    CHECK(bad_pa.error != NULL);
    free(s);
}

int main(void) {
    // 1. Verify SM8250 / pipa hardware addresses, IRQs, clocks, and table size against DTS/Linux sources:
    CHECK(USBH_GCC_BASE == 0x00100000ULL);
    CHECK(USBH_HSPHY_BASE == 0x088e3000ULL);
    CHECK(USBH_QMPPHY_BASE == 0x088e8000ULL);
    CHECK(USBH_DWC3_BASE == 0x0a600000ULL);
    CHECK(USBH_QSCRATCH_BASE == 0x0a6f8800ULL);
    CHECK(USBH_IRQ_DWC3_SPI == 133u);
    CHECK(USBH_IRQ_DWC3_INTID == 165u);
    CHECK(USBH_SMMU_SID == 0x0000u);
    CHECK(USBH_GPIO_VBUS_DISABLE == 74u);
    CHECK(USBH_GPIO_VBUS_DISABLE_CTL == 0x0054a000u);
    CHECK(USBH_PIPA_QMP_INIT_COUNT == 153u);

    // 2. Verify RCG2 clock math (200 MHz master from 600 MHz GPLL0/3; 19.2 MHz mock_utmi/aux from TCXO/1):
    CHECK(usbh_rcg_cfg_val(USBH_RCG_SRC_GPLL0_MAIN, 5u) == 0x105u);
    CHECK(usbh_rcg_rate_hz(0x105u) == 200000000ULL);
    CHECK(usbh_rcg_cfg_val(USBH_RCG_SRC_BI_TCXO, 1u) == 0x001u);
    CHECK(usbh_rcg_rate_hz(0x001u) == 19200000ULL);
    CHECK(usbh_rcg_rate_hz(usbh_rcg_cfg_val(USBH_RCG_SRC_GPLL0_EVEN, 8u)) == 66666666ULL);

    // 3. Verify DWC3 ID validation, GCTL host mode mask, QMP orientation mux, and xHCI caps decoding:
    CHECK(usbh_dwc3_id_valid(0x5533310au));
    CHECK(usbh_dwc3_id_valid(0x3331370au));
    CHECK(usbh_dwc3_id_valid(0x3332100au));
    CHECK(!usbh_dwc3_id_valid(0x00000000u));
    CHECK(!usbh_dwc3_id_valid(0xffffffffu));

    uint32_t gctl = usbh_dwc3_gctl_set_host(USBH_DWC3_GCTL_PRTCAP_DEVICE << USBH_DWC3_GCTL_PRTCAP_SHIFT);
    CHECK(((gctl & USBH_DWC3_GCTL_PRTCAP_MASK) >> USBH_DWC3_GCTL_PRTCAP_SHIFT) == USBH_DWC3_GCTL_PRTCAP_HOST);
    CHECK((gctl & USBH_DWC3_GCTL_DSBLCLKGTNG) != 0u);
    CHECK((gctl & USBH_DWC3_GCTL_U2EXIT_LFPS) != 0u);

    CHECK(usbh_qmp_typec_ctrl_val(USBH_ORIENT_NORMAL) == USBH_QMP_TYPEC_PORTSELECT_MUX);
    CHECK(usbh_qmp_typec_ctrl_val(USBH_ORIENT_REVERSE) == (USBH_QMP_TYPEC_PORTSELECT_MUX | USBH_QMP_TYPEC_PORTSELECT_VAL));

    struct usbh_xhci_caps caps = usbh_decode_xhci_caps((0x0110u << 16) | 0x20u, (2u << 24) | (1u << 8) | 32u, 0x0220f065u);
    CHECK(caps.cap_length == 0x20u);
    CHECK(caps.hci_version == 0x0110u);
    CHECK(caps.max_ports == 2u);
    CHECK(caps.max_intrs == 1u);
    CHECK(caps.max_slots == 32u);
    CHECK(caps.ac64 == 1);
    CHECK(caps.context_64b == 1);

    // 4. Verify PM8150B Type-C role & orientation decoding:
    struct usbh_typec_state tc_host = usbh_decode_typec(
        USBH_TYPEC_MISC_CC_ATTACHED | USBH_TYPEC_MISC_CC_ORIENTATION | USBH_TYPEC_MISC_SNK_SRC_MODE,
        USBH_TYPEC_SRC_RD_OPEN, 0u, USBH_SMB_DCDC_OTG_EN, 0u);
    CHECK(tc_host.attached == 1);
    CHECK(tc_host.orientation == USBH_ORIENT_REVERSE);
    CHECK(tc_host.role == USBH_ROLE_HOST);
    CHECK(tc_host.vbus_out_enabled == 1);
    CHECK(tc_host.vbus_in == 0);

    struct usbh_typec_state tc_dev = usbh_decode_typec(
        USBH_TYPEC_MISC_CC_ATTACHED | USBH_TYPEC_MISC_VBUS_DETECT,
        0u, 0x08u, 0u, USBH_SMB_USBIN_PLUGIN);
    CHECK(tc_dev.attached == 1);
    CHECK(tc_dev.orientation == USBH_ORIENT_NORMAL);
    CHECK(tc_dev.role == USBH_ROLE_DEVICE);
    CHECK(tc_dev.vbus_in == 1);

    struct usbh_typec_state tc_none = usbh_decode_typec(0u, 0u, 0u, 0u, 0u);
    CHECK(tc_none.attached == 0 && tc_none.role == USBH_ROLE_NONE);

    // 5. Stage 1 read-only snapshot MUST perform zero writes:
    struct mock_usb_hw *hw = (struct mock_usb_hw *)calloc(1, sizeof(*hw));
    CHECK(hw != NULL);
    init_mock_hw(hw);
    struct usbh_io io = { hw, mock_read32, mock_write32, mock_spmi_read8, mock_spmi_write8, NULL };
    struct usbh_bringup_result res;
    CHECK(usbh_run_stages(&io, 1u, 1, 1, &res) == 0);
    CHECK(res.stage_done == 1u);
    CHECK(hw->total_writes == 0);
    CHECK(res.snap.typec.role == USBH_ROLE_HOST);
    CHECK(res.snap.typec.orientation == USBH_ORIENT_REVERSE);

    // Pre-seed HS PHY retention/sleep/misc bits to prove usbh_init_hsphy clears them and sets RETENABLEN:
    hw->hsphy[USBH_HS_UTMI_CTRL5 / 4u] = USBH_HS_UTMI_CTRL5_SLEEP;
    hw->hsphy[USBH_HS_CTRL_COMMON0 / 4u] = USBH_HS_CTRL_COMMON0_LOW_MASK | USBH_HS_CTRL_COMMON0_SIDDQ | USBH_HS_CTRL_COMMON0_FSEL_MASK;
    hw->hsphy[USBH_HS_MISC_REG0 / 4u] = 0xffu;
    hw->hsphy[USBH_HS_MISC_REG1 / 4u] = USBH_HS_MISC_REG1_CLEAR_MASK;
    hw->hsphy[USBH_HS_PHY_CTRL_COMMON3 / 4u] = USBH_HS_PHY_CTRL_COMMON3_BIT0;

    // 6. Full Stages 1..4 bring-up with SuperSpeed QMP PHY + 5V OTG VBUS:
    CHECK(usbh_run_stages(&io, 4u, 1, 1, &res) == 0);
    CHECK(res.stage_done == 4u);
    CHECK(res.error == 0);
    CHECK(res.superspeed_ready == 1);
    CHECK(res.utmi_fallback == 0);
    CHECK(hw->usb30_bcr_pulses == 1);
    CHECK(hw->hs_bcr_pulses == 1);
    CHECK(hw->dwc3_soft_resets == 1);
    CHECK(hw->qmp_init_writes == (int)USBH_PIPA_QMP_INIT_COUNT);
    // Check pipa HS PHY tuning overrides + RETENABLEN + UsbConfigDxe clears:
    CHECK(hw->hsphy[USBH_HS_OVERRIDE_X0 / 4u] == USBH_PIPA_HS_OVRD_X0_HOST);
    CHECK(hw->hsphy[USBH_HS_OVERRIDE_X1 / 4u] == USBH_PIPA_HS_OVRD_X1);
    CHECK(hw->hsphy[USBH_HS_OVERRIDE_X2 / 4u] == USBH_PIPA_HS_OVRD_X2);
    CHECK((hw->hsphy[USBH_HS_CTRL_COMMON0 / 4u] &
           (USBH_HS_CTRL_COMMON0_RETENABLEN | USBH_HS_CTRL_COMMON0_SIDDQ |
            USBH_HS_CTRL_COMMON0_LOW_MASK | USBH_HS_CTRL_COMMON0_FSEL_MASK)) == USBH_HS_CTRL_COMMON0_RETENABLEN);
    CHECK((hw->hsphy[USBH_HS_UTMI_CTRL5 / 4u] & (USBH_HS_UTMI_CTRL5_POR | USBH_HS_UTMI_CTRL5_SLEEP)) == 0u);
    CHECK((hw->hsphy[USBH_HS_UTMI_CTRL0 / 4u] & USBH_HS_UTMI_CTRL0_SLEEPM) != 0u);
    CHECK((hw->hsphy[USBH_HS_MISC_REG0 / 4u] & USBH_HS_MISC_REG0_CLEAR_MASK) == 0u);
    CHECK((hw->hsphy[USBH_HS_MISC_REG1 / 4u] & USBH_HS_MISC_REG1_CLEAR_MASK) == 0u);
    CHECK((hw->hsphy[USBH_HS_PHY_CTRL_COMMON3 / 4u] & USBH_HS_PHY_CTRL_COMMON3_BIT0) == 0u);
    // Check QMP reverse orientation applied from PM8150B CC2 status:
    CHECK(hw->qmpphy[USBH_QMP_DP_COM_TYPEC_CTRL / 4u] == (USBH_QMP_TYPEC_PORTSELECT_MUX | USBH_QMP_TYPEC_PORTSELECT_VAL));
    // Check QSCRATCH RAM1 + DWC3 host mode + quirks + 5V OTG VBUS enabled:
    CHECK((hw->qscratch[USBH_QSCRATCH_RAM1_REG / 4u] & USBH_QSCRATCH_RAM1_RAM13_EN) != 0u);
    CHECK((res.gsts_after & USBH_DWC3_GSTS_CURMOD_MASK) == USBH_DWC3_GSTS_CURMOD_HOST);
    CHECK((res.gctl_after & USBH_DWC3_GCTL_U2EXIT_LFPS) != 0u);
    CHECK((hw->dwc3_globals[USBH_DWC3_GSBUSCFG1 / 4u] & USBH_DWC3_GSBUSCFG1_HOST_INIT) == USBH_DWC3_GSBUSCFG1_HOST_INIT);
    CHECK((hw->dwc3_globals[USBH_DWC3_GRXTHRCFG / 4u] & USBH_DWC3_GRXTHRCFG_HOST_INIT) == USBH_DWC3_GRXTHRCFG_HOST_INIT);
    CHECK((hw->dwc3_globals[USBH_DWC3_GUCTL1 / 4u] &
           (USBH_DWC3_GUCTL1_PARK_DIS_HS | USBH_DWC3_GUCTL1_PARK_DIS_SS |
            USBH_DWC3_GUCTL1_IP_GAP_MASK | USBH_DWC3_GUCTL1_DEV_L1_EXIT_HW | USBH_DWC3_GUCTL1_DEV_DECOUPLE)) ==
          (USBH_DWC3_GUCTL1_PARK_DIS_HS | USBH_DWC3_GUCTL1_PARK_DIS_SS |
           USBH_DWC3_GUCTL1_IP_GAP_3 | USBH_DWC3_GUCTL1_DEV_L1_EXIT_HW | USBH_DWC3_GUCTL1_DEV_DECOUPLE));
    CHECK((hw->dwc3_globals[USBH_DWC3_GUSB2PHYCFG0 / 4u] & (USBH_DWC3_GUSB2PHYCFG_SUSPHY | USBH_DWC3_GUSB2PHYCFG_ENBLSLPM)) == 0u);
    CHECK((hw->dwc3_globals[USBH_DWC3_GUSB3PIPECTL0 / 4u] & USBH_DWC3_GUSB3PIPECTL_SUSPHY) == 0u);
    // Verify pre-reset DWC3 snapshot + SM8250 19.2 MHz host programming across CORESOFTRESET:
    CHECK(res.dwc3_pre.gsbuscfg0 == 0x0000000eu);
    CHECK(res.dwc3_pre.gfladj == 0x000000a0u);
    CHECK(hw->dwc3_globals[USBH_DWC3_GSBUSCFG0 / 4u] == 0x0000000eu);
    CHECK(((hw->dwc3_globals[USBH_DWC3_GUCTL / 4u] & USBH_DWC3_GUCTL_REFCLKPER_MASK) >> USBH_DWC3_GUCTL_REFCLKPER_SHIFT) == 52u);
    CHECK((hw->dwc3_globals[USBH_DWC3_GUCTL / 4u] & 0x00008010u) == 0x00008010u);
    CHECK((hw->dwc3_globals[USBH_DWC3_GUCTL / 4u] & USBH_DWC3_GUCTL_HOST_IN_AUTORETRY) != 0u);
    CHECK(hw->dwc3_globals[USBH_DWC3_GFLADJ / 4u] == 0x8c80c8a0u);
    CHECK((hw->dwc3_globals[USBH_DWC3_GFLADJ / 4u] & USBH_DWC3_GFLADJ_REFCLK_LPM_SEL) != 0u);
    CHECK((hw->dwc3_globals[USBH_DWC3_GUSB2PHYCFG0 / 4u] & USBH_DWC3_GUSB2PHYCFG_PHYIF_MASK) == 0u);
    CHECK(((hw->dwc3_globals[USBH_DWC3_GUSB2PHYCFG0 / 4u] & USBH_DWC3_GUSB2PHYCFG_USBTRDTIM_MASK) >>
           USBH_DWC3_GUSB2PHYCFG_USBTRDTIM_SHIFT) == USBH_DWC3_USBTRDTIM_8BIT);
    // Also verify 16-bit UTMI PHYIF preservation selects USBTRDTIM=5:
    uint32_t phy16 = usbh_dwc3_gusb2phycfg_host(USBH_DWC3_GUSB2PHYCFG_PHYIF_MASK, 0u);
    CHECK((phy16 & USBH_DWC3_GUSB2PHYCFG_PHYIF_MASK) != 0u);
    CHECK(((phy16 & USBH_DWC3_GUSB2PHYCFG_USBTRDTIM_MASK) >> USBH_DWC3_GUSB2PHYCFG_USBTRDTIM_SHIFT) ==
          USBH_DWC3_USBTRDTIM_16BIT);
    CHECK(hw->spmi_dcdc[USBH_SMB_DCDC_CMD_OTG] == USBH_SMB_DCDC_OTG_EN);
    CHECK(res.xhci_caps.max_ports == 2u);

    // 7. Verify QMP PHYSTATUS timeout triggers clean UTMI HS-only fallback without aborting host bring-up:
    init_mock_hw(hw);
    hw->simulate_qmp_timeout = 1;
    CHECK(usbh_run_stages(&io, 4u, 1, 0, &res) == 0);
    CHECK(res.stage_done == 4u);
    CHECK(res.superspeed_ready == 0);
    CHECK(res.utmi_fallback == 1);
    CHECK((hw->qscratch[USBH_QSCRATCH_GENERAL_CFG / 4u] &
           (USBH_QSCRATCH_PIPE_UTMI_CLK_SEL | USBH_QSCRATCH_PIPE3_PHYSTATUS_SW)) ==
          (USBH_QSCRATCH_PIPE_UTMI_CLK_SEL | USBH_QSCRATCH_PIPE3_PHYSTATUS_SW));
    CHECK(hw->spmi_dcdc[USBH_SMB_DCDC_CMD_OTG] == 0u);

    // 8. Verify TLMM GPIO74 vbus-disable-gpio helper, PM8150B Type-C DRP recovery, and OTG_CFG + CMD_OTG VBUS sequence:
    CHECK(usbh_vbus_gpio_explicitly_disabled(0x000u, 0x001u) == 0);                      // input pull-up (not active output-high)
    CHECK(usbh_vbus_gpio_explicitly_disabled(USBH_TLMM_VBUS_SUSPEND_CFG, 0x000u) == 0);  // usb_vbus_suspend output-low
    CHECK(usbh_vbus_gpio_explicitly_disabled(USBH_TLMM_OE_BIT | 3u, USBH_TLMM_OUT_BIT) == 1);  // usb_vbus_active output-high

    CHECK(usbh_typec_needs_drp_fix(0x00u) == 0);
    CHECK(usbh_typec_needs_drp_fix(USBH_TYPEC_MODE_EN_TRY_SNK) == 0);
    CHECK(usbh_typec_needs_drp_fix(USBH_TYPEC_MODE_EN_SNK_ONLY) == 1);
    CHECK(usbh_typec_needs_drp_fix(USBH_TYPEC_MODE_DISABLE_CMD) == 1);
    CHECK(usbh_typec_drp_val(0xa0u | USBH_TYPEC_MODE_EN_SNK_ONLY) == (0xa0u | USBH_TYPEC_MODE_EN_TRY_SNK));

    init_mock_hw(hw);
    hw->spmi_typec[USBH_SMB_TYPEC_MODE_CFG] = 0x80u | USBH_TYPEC_MODE_EN_SNK_ONLY;
    int drp_changed = 0;
    uint8_t old_mode = 0, new_mode = 0;
    CHECK(usbh_ensure_typec_drp(&io, &drp_changed, &old_mode, &new_mode) == 0);
    CHECK(drp_changed == 1);
    CHECK(old_mode == (0x80u | USBH_TYPEC_MODE_EN_SNK_ONLY));
    CHECK(new_mode == (0x80u | USBH_TYPEC_MODE_EN_TRY_SNK));
    CHECK(hw->spmi_typec[USBH_SMB_TYPEC_MODE_CFG] == (0x80u | USBH_TYPEC_MODE_EN_TRY_SNK));
    // Re-running once DRP Try.SNK is set must be a no-op:
    CHECK(usbh_ensure_typec_drp(&io, &drp_changed, &old_mode, &new_mode) == 0);
    CHECK(drp_changed == 0);

    // PM8150B OTG boost: OTG_CFG starts with OTG_EN_SRC_CFG=1 (HW mode) and OTG_ICL=0.
    // usbh_set_otg_vbus(1) MUST clear OTG_EN_SRC_CFG, set non-zero OTG_ICL, and set CMD_OTG.OTG_EN while preserving other bits.
    hw->spmi_dcdc[USBH_SMB_DCDC_OTG_CFG] = 0x40u | USBH_SMB_DCDC_OTG_EN_SRC_CFG;
    hw->spmi_dcdc[USBH_SMB_DCDC_OTG_ICL_CFG] = 0x00u;
    hw->spmi_dcdc[USBH_SMB_DCDC_CMD_OTG] = 0x00u;
    CHECK(usbh_otg_vbus_hw_on(hw->spmi_dcdc[USBH_SMB_DCDC_CMD_OTG], hw->spmi_dcdc[USBH_SMB_DCDC_OTG_CFG]) == 0);
    CHECK(usbh_set_otg_vbus(&io, 1) == 0);
    CHECK(hw->spmi_dcdc[USBH_SMB_DCDC_OTG_CFG] == 0x40u);
    CHECK(hw->spmi_dcdc[USBH_SMB_DCDC_OTG_ICL_CFG] == USBH_SMB_DCDC_OTG_ICL_DEFAULT);
    CHECK(hw->spmi_dcdc[USBH_SMB_DCDC_CMD_OTG] == USBH_SMB_DCDC_OTG_EN);
    CHECK(usbh_otg_vbus_hw_on(hw->spmi_dcdc[USBH_SMB_DCDC_CMD_OTG], hw->spmi_dcdc[USBH_SMB_DCDC_OTG_CFG]) == 1);
    // Turning OTG off clears CMD_OTG.OTG_EN and preserves SW control:
    CHECK(usbh_set_otg_vbus(&io, 0) == 0);
    CHECK(hw->spmi_dcdc[USBH_SMB_DCDC_CMD_OTG] == 0x00u);
    CHECK(usbh_otg_vbus_hw_on(hw->spmi_dcdc[USBH_SMB_DCDC_CMD_OTG], hw->spmi_dcdc[USBH_SMB_DCDC_OTG_CFG]) == 0);

    // 9. Verify SMMU stream 0x0000 bypass planning, Normal-NC Stage-1 identity setup, and cc=04 glitch hold:
    test_smmu_stream0();
    test_smmu_nc_identity();
    CHECK((0x00000400u & USBH_SMMU_CB_FSR_FAULT_MASK) == 0u);  // FORMAT=2 (AArch64) is read-only status, not a fault
    CHECK((0x00000002u & USBH_SMMU_CB_FSR_FAULT_MASK) != 0u);  // TF (Translation Fault) is reported

    struct usbh_typec_state glitch = usbh_decode_typec(0x04u, 0x00u, 0u, USBH_SMB_DCDC_OTG_EN, 0u);
    unsigned otg_streak = 0u;
    CHECK(usbh_otg_hold_on_glitch(1, &glitch, &otg_streak, 3u) == 1 && otg_streak == 1u);
    CHECK(usbh_otg_hold_on_glitch(1, &glitch, &otg_streak, 3u) == 1 && otg_streak == 2u);
    CHECK(usbh_otg_hold_on_glitch(1, &glitch, &otg_streak, 3u) == 1 && otg_streak == 3u);
    CHECK(usbh_otg_hold_on_glitch(1, &glitch, &otg_streak, 3u) == 0);
    CHECK(usbh_otg_hold_on_glitch(1, &tc_host, &otg_streak, 3u) == 1 && otg_streak == 0u);
    CHECK(usbh_otg_hold_on_glitch(1, &tc_dev, &otg_streak, 3u) == 0 && otg_streak == 0u);

    // Real Pad 6 LOG.BIN transient cc=0xc8 (DEBOUNCE_DONE=1, role=NONE, vbus_in=0) blip must also debounce:
    struct usbh_typec_state glitch_db = usbh_decode_typec(0xc8u, 0x20u, 0u, USBH_SMB_DCDC_OTG_EN, 0u);
    CHECK(glitch_db.role == USBH_ROLE_NONE && (glitch_db.misc_sts & USBH_TYPEC_MISC_DEBOUNCE_DONE) != 0u);
    otg_streak = 0u;
    CHECK(usbh_otg_hold_on_glitch(1, &glitch_db, &otg_streak, 6u) == 1 && otg_streak == 1u);
    CHECK(usbh_otg_hold_on_glitch(1, &tc_host, &otg_streak, 6u) == 1 && otg_streak == 0u);
    for (unsigned i = 1u; i <= 6u; ++i) {
        CHECK(usbh_otg_hold_on_glitch(1, &glitch_db, &otg_streak, 6u) == 1 && otg_streak == i);
    }
    CHECK(usbh_otg_hold_on_glitch(1, &glitch_db, &otg_streak, 6u) == 0);
    CHECK(usbh_otg_hold_on_glitch(1, &tc_dev, &otg_streak, 6u) == 0 && otg_streak == 0u);

    // Verify bootloader icl=0x03 (~300 mA) is raised to 0x1e (1200 mA) when enabling 5V OTG VBUS for USB 3.0 drives:
    hw->spmi_dcdc[USBH_SMB_DCDC_OTG_ICL_CFG] = 0x03u;
    hw->spmi_dcdc[USBH_SMB_DCDC_CMD_OTG] = 0x00u;
    CHECK(usbh_set_otg_vbus(&io, 1) == 0);
    CHECK((hw->spmi_dcdc[USBH_SMB_DCDC_OTG_ICL_CFG] & USBH_SMB_DCDC_OTG_ICL_MASK) ==
          USBH_SMB_DCDC_OTG_ICL_DEFAULT);

    // Verify QMP COM init matches Linux v6.6 (USB3|DP mode + SWI_CTRL cleared) and live orientation re-init latches CC2:
    hw->qmpphy[USBH_QMP_DP_COM_SWI_CTRL / 4u] = 0x03u;
    CHECK(usbh_reinit_qmp_orientation(&io, USBH_ORIENT_REVERSE) == 0);
    // Verify xHCI PORTSC RW1C clearing and Warm Reset NEVER set PED (bit 1) while preserving PP (bit 9):
    uint32_t stuck_p1 = 0x0ec21203u;  // real Pad 6 LOG.BIN value: CCS=1, PED=1, PP=1, SPD=4, CSC=1, PLC=1, CEC=1
    uint32_t clr_p1 = usbh_xhci_portsc_clear_w1c(stuck_p1, stuck_p1 & USBH_XHCI_PORTSC_W1C_MASK);
    CHECK((clr_p1 & 0x2u) == 0u);                               // PED MUST be 0 (writing 1 disables port!)
    CHECK((clr_p1 & (1u << 9)) != 0u);                          // PP preserved
    CHECK((clr_p1 & USBH_XHCI_PORTSC_W1C_MASK) == 0x00c20000u); // clears CEC|PLC|CSC
    uint32_t wpr_p1 = usbh_xhci_portsc_warm_reset(stuck_p1);
    CHECK((wpr_p1 & USBH_XHCI_PORTSC_WPR_BIT) != 0u);
    CHECK((wpr_p1 & 0x2u) == 0u);
    CHECK((wpr_p1 & USBH_XHCI_PORTSC_W1C_MASK) == 0u);
    uint32_t u3_p1 = 0x0e001263u;  // real Pad 6 LOG.BIN value: CCS=1, PED=1, PLS=3 (U3), PP=1, SPD=4
    uint32_t res_p1 = usbh_xhci_portsc_usb3_u3_resume(u3_p1);
    CHECK((res_p1 & (1u << 16)) != 0u);  // LWS=1
    CHECK(((res_p1 >> 5) & 0xfu) == 0u); // PLS=0 (U0)
    CHECK((res_p1 & 0x2u) == 0u);        // PED MUST be 0
    CHECK((res_p1 & (1u << 9)) != 0u);   // PP preserved
    CHECK(hw->qmpphy[USBH_QMP_DP_COM_TYPEC_CTRL / 4u] == (USBH_QMP_TYPEC_PORTSELECT_MUX | USBH_QMP_TYPEC_PORTSELECT_VAL));
    CHECK(hw->qmpphy[USBH_QMP_DP_COM_PHY_MODE_CTRL / 4u] == (USBH_QMP_MODE_USB3 | USBH_QMP_MODE_DP));
    CHECK((hw->qmpphy[USBH_QMP_DP_COM_SWI_CTRL / 4u] & 0x03u) == 0u);

    // Verify xHCI Transfer Ring TRB classifier for Bulk OUT/IN, Data Stage, IDT, and Link TRBs:
    uint32_t trb_len = 0u;
    int trb_in = -1;
    CHECK(usbh_xhci_trb_cache_op(2u, 31u, (1u << 10) | 1u, &trb_len, &trb_in) == 1 && trb_len == 31u && trb_in == 0);   // Bulk OUT CBW
    CHECK(usbh_xhci_trb_cache_op(3u, 13u, (1u << 10) | 1u, &trb_len, &trb_in) == 1 && trb_len == 13u && trb_in == 1);   // Bulk IN CSW
    CHECK(usbh_xhci_trb_cache_op(1u, 18u, (3u << 10) | (1u << 16) | 1u, &trb_len, &trb_in) == 1 && trb_len == 18u && trb_in == 1); // EP0 Data IN
    CHECK(usbh_xhci_trb_cache_op(1u, 8u,  (3u << 10) | 1u, &trb_len, &trb_in) == 1 && trb_len == 8u && trb_in == 0);    // EP0 Data OUT
    CHECK(usbh_xhci_trb_cache_op(2u, 8u,  (1u << 10) | (1u << 6) | 1u, &trb_len, &trb_in) == 0);                        // IDT=1 inline data
    CHECK(usbh_xhci_trb_cache_op(2u, 0u,  (6u << 10) | 1u, &trb_len, &trb_in) == 2);                                    // Link TRB
    CHECK(usbh_xhci_trb_cache_op(1u, 8u,  (2u << 10) | 1u, &trb_len, &trb_in) == 0);                                    // Setup TRB skip

    // Regression test for real-hardware charging SPMI race (cc=ab src=04 snk=00 usbin=10):
    // When VBUS_IN is present and SNK_SRC_MODE==0, transient src=04 MUST decode as DEVICE (not HOST).
    {
        struct usbh_typec_state race = usbh_decode_typec(0xabu, 0x04u, 0x00u, 0x00u, 0x10u);
        CHECK(race.attached == 1 && race.vbus_in == 1 && race.role == USBH_ROLE_DEVICE);
        // Without VBUS_IN, src=04 still decodes cleanly as HOST (real OTG peripheral):
        struct usbh_typec_state real_otg = usbh_decode_typec(0xabu, 0x04u, 0x00u, 0x00u, 0x00u);
        CHECK(real_otg.attached == 1 && real_otg.vbus_in == 0 && real_otg.role == USBH_ROLE_HOST);
    }

    // 0179-phy-qcom-qmp-combo-hold-USB3-in-reset-in-SAFE-and-fo.patch:
    CHECK(usbh_qmp_should_skip_usb3(USBH_QMP_MODE_SEL_SAFE) == 1);
    CHECK(usbh_qmp_should_skip_usb3(USBH_QMP_MODE_SEL_DP_ONLY) == 1);
    CHECK(usbh_qmp_should_skip_usb3(USBH_QMP_MODE_SEL_USB) == 0);

    free(hw);
    puts("PASS: pipa USB Host (SM8250 DWC3/xHCI, GCC clocks/GDSC, QUSB2+QMP PHYs, PM8150B Type-C/OTG, SMMU SID 0)");
    return 0;
}
