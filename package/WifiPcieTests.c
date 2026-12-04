// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for Xiaomi Pad 6 (pipa, SM8250) PCIe0 + QCA6390 board constants, pure helpers, staged bring-up
// (stages 1-4), and apps_smmu pass-through on the tablet's real SMMU geometry (matching TouchBoardTests.c).
// Build & run: cc -std=c11 -Wall -Wextra -Werror package/WifiPcieTests.c -o /tmp/WifiPcieTests && /tmp/WifiPcieTests
#include "WifiPcieBoard.h"
#include "SmmuBypass.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

// Simulated MMIO windows for SM8250 GCC, TLMM, PCIe0 PARF/PHY/DBI/iATU/CFG, and apps_smmu.
struct fake_pcie0 {
    uint32_t gcc[0x94000u / 4u];
    uint32_t tlmm[0x960000u / 4u];
    uint32_t parf[0x3000u / 4u];
    uint32_t phy[0x1000u / 4u];
    uint32_t dbi[0x1000u / 4u];
    uint32_t atu[0x1000u / 4u];
    uint32_t cfg[0x1000u / 4u];
    uint32_t smmu[0x100000u / 4u];
    unsigned writes;
    unsigned phy_status_reads;
    unsigned link_status_reads;
    uint32_t ep_bar0_mask_lo;
    uint32_t ep_bar0_mask_hi;
    int bar0_probing_lo;
    int bar0_probing_hi;
};

static struct fake_pcie0 g_hw;

static uint32_t fake_rd32(void *ctx, unsigned win, uint32_t off) {
    struct fake_pcie0 *h = (struct fake_pcie0 *)ctx;
    switch (win) {
    case WPB_WIN_GCC:
        if (off == WPB_GCC_PCIE0_AUX_RCGR || off == WPB_GCC_PCIE_REFGEN_RCGR) {
            return h->gcc[off / 4u] & ~(WPB_RCG_CMD_UPDATE | WPB_RCG_CMD_ROOT_OFF);
        }
        return h->gcc[off / 4u];
    case WPB_WIN_TLMM:
        return h->tlmm[off / 4u];
    case WPB_WIN_PARF:
        return h->parf[off / 4u];
    case WPB_WIN_PHY:
        if (off == WPB_QMP_PHY_STATUS_OFF) {
            h->phy_status_reads++;
            // Hardware invariant (#542 live 0132417): if PIPE clock is not voted or PCS wasn't started/unreset,
            // QMP PCS_STATUS1 stays stuck at 0x69 (BIT6 = PHYSTATUS).
            if ((h->gcc[WPB_GCC_VOTE_REG / 4u] & WPB_VOTE_PCIE0_PIPE) == 0u ||
                (h->gcc[WPB_GCC_PCIE0_PHY_BCR / 4u] & WPB_BCR_BLK_ARES) != 0u ||
                (h->phy[WPB_QMP_PHY_SW_RESET_OFF / 4u] & 1u) != 0u ||
                (h->phy[WPB_QMP_PHY_START_CTRL_OFF / 4u] & 3u) != 3u) {
                return 0x69u;
            }
            // Simulate PHY busy for 2 polls, then ready (bit 6 cleared).
            return (h->phy_status_reads < 3u) ? WPB_QMP_PHY_STATUS_BIT : 0u;
        }
        return h->phy[off / 4u];
    case WPB_WIN_DBI:
        if (off == WPB_DBI_PORT_DEBUG1) {
            h->link_status_reads++;
            if (!(h->parf[WPB_PARF_LTSSM / 4u] & WPB_PARF_LTSSM_EN)) return 0u;
            // Simulate link training on first 2 polls, then LINK_UP on 3rd.
            return (h->link_status_reads < 3u) ? WPB_DBI_DEBUG1_IN_TRAINING : WPB_DBI_DEBUG1_LINK_UP;
        }
        return h->dbi[off / 4u];
    case WPB_WIN_ATU:
        return h->atu[off / 4u];
    case WPB_WIN_CFG:
        if (off == WPB_PCI_BAR0 && h->bar0_probing_lo) {
            h->bar0_probing_lo = 0;
            return h->ep_bar0_mask_lo;
        }
        if (off == WPB_PCI_BAR0 + 4u && h->bar0_probing_hi) {
            h->bar0_probing_hi = 0;
            return h->ep_bar0_mask_hi;
        }
        return h->cfg[off / 4u];
    case WPB_WIN_SMMU:
        return h->smmu[off / 4u];
    default:
        return 0xffffffffu;
    }
}

static void fake_wr32(void *ctx, unsigned win, uint32_t off, uint32_t val) {
    struct fake_pcie0 *h = (struct fake_pcie0 *)ctx;
    h->writes++;
    switch (win) {
    case WPB_WIN_GCC:
        h->gcc[off / 4u] = val;
        if (off == WPB_GCC_PCIE0_GDSCR && !(val & WPB_GDSC_SW_COLLAPSE)) {
            h->gcc[off / 4u] |= WPB_GDSC_PWR_ON;
        }
        if (off == WPB_GCC_VOTE_REG) {
            if (val & WPB_VOTE_PCIE0_MSTR_AXI) h->gcc[WPB_GCC_PCIE0_MSTR_AXI_CBCR / 4u] &= ~WPB_CBCR_CLK_OFF;
            if (val & WPB_VOTE_PCIE0_AUX)      h->gcc[WPB_GCC_PCIE0_AUX_CBCR / 4u]      &= ~WPB_CBCR_CLK_OFF;
            if (val & WPB_VOTE_PCIE0_CFG_AHB)  h->gcc[WPB_GCC_PCIE0_CFG_AHB_CBCR / 4u]  |= WPB_CBCR_ENABLE;
        }
        break;
    case WPB_WIN_TLMM:
        h->tlmm[off / 4u] = val;
        break;
    case WPB_WIN_PARF:
        h->parf[off / 4u] = val;
        break;
    case WPB_WIN_PHY:
        h->phy[off / 4u] = val;
        break;
    case WPB_WIN_DBI:
        h->dbi[off / 4u] = val;
        break;
    case WPB_WIN_ATU:
        h->atu[off / 4u] = val;
        break;
    case WPB_WIN_CFG:
        if (off == WPB_PCI_BAR0 && val == 0xffffffffu) h->bar0_probing_lo = 1;
        else if (off == WPB_PCI_BAR0 + 4u && val == 0xffffffffu) h->bar0_probing_hi = 1;
        else h->cfg[off / 4u] = val;
        break;
    case WPB_WIN_SMMU:
        h->smmu[off / 4u] = val;
        break;
    default:
        break;
    }
}

static uint32_t fake_smmu_rd(void *ctx, unsigned off) {
    return ((struct fake_pcie0 *)ctx)->smmu[off / 4u];
}

static void fake_smmu_wr(void *ctx, unsigned off, uint32_t val) {
    ((struct fake_pcie0 *)ctx)->smmu[off / 4u] = val;
}

static void init_pipa_fixture(void) {
    memset(&g_hw, 0, sizeof g_hw);
    // Initial collapsed PCIe0 GDSC + halted clocks.
    g_hw.gcc[WPB_GCC_PCIE0_GDSCR / 4u]         = WPB_GDSC_SW_COLLAPSE;
    g_hw.gcc[WPB_GCC_PCIE0_MSTR_AXI_CBCR / 4u] = WPB_CBCR_CLK_OFF;
    g_hw.gcc[WPB_GCC_PCIE0_AUX_CBCR / 4u]      = WPB_CBCR_CLK_OFF;

    // Simulated QCA6390 PCI config space at BDF 01:00.0 (Vendor 0x17cb, Device 0x1101, 64-bit 2 MiB BAR0).
    g_hw.cfg[WPB_PCI_VENDOR_ID / 4u]        = ((uint32_t)WPB_QCA6390_DEVICE_ID << 16) | WPB_QCA_VENDOR_ID;
    g_hw.cfg[WPB_PCI_CLASS_REV / 4u]        = 0x02800001u; // Network controller, rev 1
    g_hw.cfg[WPB_PCI_BAR0 / 4u]             = 0x00000004u; // 64-bit memory BAR
    g_hw.cfg[WPB_PCI_SUBSYS_VENDOR_ID / 4u] = 0x110117cbu;
    g_hw.cfg[WPB_PCI_CAP_PTR / 4u]          = 0x40u;
    g_hw.cfg[0x40u / 4u]                    = 0x00005001u; // Cap 0x40: PM (ID 0x01), next 0x50
    g_hw.cfg[0x50u / 4u]                    = 0x008a7005u; // Cap 0x50: MSI (ID 0x05, 64-bit, 32 vecs), next 0x70
    g_hw.cfg[0x70u / 4u]                    = 0x00020010u; // Cap 0x70: PCIe (ID 0x10), next 0x00
    g_hw.ep_bar0_mask_lo                    = 0xffe00004u; // 2 MiB (0x200000), 64-bit MEM
    g_hw.ep_bar0_mask_hi                    = 0xffffffffu;

    // Real pipa apps_smmu geometry (from TouchBoardTests.c, read on hardware 2026-10-23):
    // IDR0 = 0x4c017e57 (87 SMRs), IDR1 = 0x6000004a (74 banks, 128 global pages), IDR2 = 0x00005111.
    g_hw.smmu[0x20u / 4u] = 0x4c017e57u;
    g_hw.smmu[0x24u / 4u] = 0x6000004au;
    g_hw.smmu[0x28u / 4u] = 0x00005111u;
    static const uint32_t uefi_smr[7] = {
        0x80000c00u, 0x80000c01u, 0x800004e0u, 0x800000e0u, 0x80001000u, 0x80001001u, 0x80001002u
    };
    for (unsigned i = 0; i < 7u; ++i) {
        g_hw.smmu[0x800u / 4u + i] = uefi_smr[i];
        g_hw.smmu[0xc00u / 4u + i] = i;
        g_hw.smmu[0x1000u / 4u + i] = 0x1f000u;
        g_hw.smmu[0x1800u / 4u + i] = 1u;
        g_hw.smmu[(128u + i) * 1024u] = 0x009f00e0u;
    }
}

int main(void) {
    // 1. Verify cited SM8250 TLMM NORTH tile addresses & pinmux encodings (pinctrl-sm8250.c).
    CHECK(wpb_tlmm_ctl_phys(WPB_GPIO_WLAN_EN)      == 0x0f914000ULL); // GPIO 20 NORTH
    CHECK(wpb_tlmm_ctl_phys(WPB_GPIO_BT_EN)        == 0x0f915000ULL); // GPIO 21 NORTH
    CHECK(wpb_tlmm_ctl_phys(WPB_GPIO_PCIE0_PERST)  == 0x0f94f000ULL); // GPIO 79 NORTH
    CHECK(wpb_tlmm_ctl_phys(WPB_GPIO_PCIE0_CLKREQ) == 0x0f950000ULL); // GPIO 80 NORTH
    CHECK(wpb_tlmm_ctl_phys(WPB_GPIO_PCIE0_WAKE)   == 0x0f951000ULL); // GPIO 81 NORTH
    CHECK(wpb_pin_cfg(WPB_TLMM_PULL_UP, WPB_TLMM_FUNC_PCIE0, WPB_TLMM_DRIVE_2MA, 0) == (3u | (1u << 2)));
    CHECK(wpb_pin_cfg(WPB_TLMM_PULL_UP, WPB_TLMM_FUNC_GPIO, WPB_TLMM_DRIVE_16MA, 1) == (3u | (7u << 6) | (1u << 9)));

    // 2. Verify GCC RCG clock rate math for AUX (19.2 MHz) and REFGEN (100 MHz).
    CHECK(wpb_rcg_rate_hz((WPB_AUX_19P2M_SRC_SEL << 8) | WPB_AUX_19P2M_HID) == 19200000ULL);
    CHECK(wpb_rcg_rate_hz((WPB_REFGEN_100M_SRC_SEL << 8) | WPB_REFGEN_100M_HID) == 100000000ULL);

    // 3. Verify QMP PCIe0 PHY table count matches stock vendor_boot_00.dts (99 triples).
    CHECK(WPB_QMP_PCIE0_SEQ_LEN == 99u);
    CHECK(wpb_sm8250_qmp_pcie0_seq[0].offset == 0x840u && wpb_sm8250_qmp_pcie0_seq[0].value == 0x03u);
    CHECK(wpb_sm8250_qmp_pcie0_seq[98].offset == 0x844u && wpb_sm8250_qmp_pcie0_seq[98].value == 0x03u);

    // 4. Verify CRC-8 BDF hashing & collision chaining (pcie-qcom.c:172,1080-1115).
    CHECK(wpb_crc8_bdf(0x0000u) == 0x00u);
    // BDF 0x0100 big-endian is {0x01, 0x00}; poly 0x07 -> crc({0x01}) = 0x07, crc({0x01, 0x00}) = 0x2b? Let's verify algebraically:
    // 0x07 << 8 mod (x^8 + x^2 + x + 1):
    // bit-by-bit: 0x01 -> 0x07; 0x07 -> 0x0e -> 0x1c -> 0x38 -> 0x70 -> 0xe0 -> (0xc0^0x07=0xc7) -> (0x8e^0x07=0x89) -> (0x12^0x07=0x15).
    CHECK(wpb_crc8_bdf(0x0100u) == 0x15u);
    CHECK(wpb_bdf_to_sid_entry(0x0100u, 0x1c01u, 0x1c00u, 0u) == 0x01000100u);

    // 5. Verify BAR size decoding (32-bit and 64-bit) and QCA6390 register windowing.
    CHECK(wpb_pci_bar_size_from_mask(0xffe00004u, 0xffffffffu, 1) == 0x200000ULL);
    CHECK(wpb_pci_bar_size_from_mask(0xfff00000u, 0u, 0) == 0x100000ULL);
    uint32_t win = 0;
    int windowed = 0;
    CHECK(wpb_qca6390_reg_offset(WPB_QCA6390_SOC_RESET_REG, &win, &windowed) == 0x3008u && !windowed);
    CHECK(wpb_qca6390_reg_offset(0x01f80500u, &win, &windowed) == (0x80000u | (0x01f80500u & 0x7ffffu)) &&
          windowed == 1 && win == ((0x01f80500u >> 19) & 0x3fu));

    // 6. Verify Stage 1 is strictly read-only (zero writes) and skips PARF when GDSC is collapsed.
    init_pipa_fixture();
    struct wpb_io io = { &g_hw, fake_rd32, fake_wr32, NULL };
    struct wpb_snapshot snap;
    wpb_stage1_snapshot(&io, &snap);
    CHECK(g_hw.writes == 0u);
    CHECK(!wpb_gdsc_on(snap.gdscr) && snap.parf_readable == 0);

    // 7. Verify Stage 2 enables GDSC, votes clocks, drives WLAN_EN HIGH, holds PERST# LOW, and runs QMP PHY to ready.
    unsigned phy_polls = 0;
    CHECK(wpb_stage2_clocks_phy(&io, &phy_polls) == 0);
    CHECK(phy_polls == 3u);
    CHECK(wpb_gdsc_on(g_hw.gcc[WPB_GCC_PCIE0_GDSCR / 4u]));
    CHECK((g_hw.gcc[WPB_GCC_VOTE_REG / 4u] & WPB_VOTE_PCIE0_ALL) == WPB_VOTE_PCIE0_ALL);
    CHECK(g_hw.tlmm[wpb_tlmm_io_off(WPB_GPIO_WLAN_EN) / 4u] == WPB_TLMM_IO_OUT);
    CHECK(g_hw.tlmm[wpb_tlmm_io_off(WPB_GPIO_PCIE0_PERST) / 4u] == 0u);
    CHECK(g_hw.parf[WPB_PARF_DEVICE_TYPE / 4u] == WPB_PARF_DEVICE_TYPE_RC);
    CHECK(g_hw.parf[WPB_PARF_DBI_BASE_V2 / 4u] == 0x60000000u);
    CHECK(g_hw.parf[WPB_PARF_ATU_BASE_ADDR / 4u] == 0x60001000u);
    CHECK(g_hw.parf[WPB_PARF_ECAM_BASE / 4u] == 0x60000000u);
    CHECK((g_hw.parf[WPB_PARF_AXI_MSTR_WR_HALT2 / 4u] & (1u << 31)) != 0u);
    CHECK(g_hw.phy[WPB_QMP_PHY_POWER_DOWN_OFF / 4u] == 0x03u);
    CHECK(g_hw.phy[WPB_QMP_PHY_SW_RESET_OFF / 4u] == 0x00u);
    CHECK(g_hw.phy[WPB_QMP_PHY_START_CTRL_OFF / 4u] == 0x03u);

    // 8. Verify Stage 3 deasserts PERST#, trains link, programs iATUs, and enumerates QCA6390 (0x17cb:0x1101).
    struct wpb_enum_info ep;
    CHECK(wpb_stage3_link_enum(&io, 10u, &ep) == 0);
    CHECK(g_hw.tlmm[wpb_tlmm_io_off(WPB_GPIO_PCIE0_PERST) / 4u] == WPB_TLMM_IO_OUT);
    CHECK(ep.link_polls == 3u);
    CHECK(ep.vendor_id == 0x17cbu && ep.device_id == 0x1101u);
    CHECK(ep.msi_cap == 0x50u && ep.pcie_cap == 0x70u);
    CHECK(g_hw.atu[WPB_ATU_OB_BASE(0u) / 4u + WPB_ATU_UNR_LOWER_BASE / 4u] == 0x60300000u);
    CHECK(g_hw.atu[WPB_ATU_OB_BASE(1u) / 4u + WPB_ATU_UNR_LOWER_TARGET / 4u] == 0x01000000u);

    // 9. Verify Stage 4 sizes/assigns 2 MiB BAR0 inside 0x60300000..0x64000000, configures BDF->SID & MSI.
    struct wpb_bar_msi_info bm;
    CHECK(wpb_stage4_bar_msi_sid(&io, 0x104000000ULL, &bm) == 0);
    CHECK(bm.bar0_size == 0x200000ULL && bm.bar0_is_64bit == 1);
    CHECK(bm.bar0_phys == 0x60400000ULL); // 2 MiB aligned >= 0x60300000
    CHECK(g_hw.cfg[WPB_PCI_BAR0 / 4u] == 0x60400000u && g_hw.cfg[(WPB_PCI_BAR0 + 4u) / 4u] == 0u);
    CHECK(g_hw.dbi[WPB_PCI_BAR0 / 4u] == 0x00000004u && g_hw.dbi[(WPB_PCI_BAR0 + 4u) / 4u] == 0u);
    CHECK((g_hw.dbi[WPB_PCI_CLASS_REV / 4u] >> 16) == 0x0604u);
    CHECK((g_hw.cfg[WPB_PCI_COMMAND / 4u] & (WPB_PCI_CMD_MEMORY | WPB_PCI_CMD_MASTER)) ==
          (WPB_PCI_CMD_MEMORY | WPB_PCI_CMD_MASTER));
    CHECK(g_hw.parf[WPB_PARF_BDF_TO_SID_TABLE / 4u + 0x00u] == 0x00000000u);
    CHECK(g_hw.parf[WPB_PARF_BDF_TO_SID_TABLE / 4u + 0x15u] == 0x01000100u);
    CHECK(g_hw.dbi[WPB_DBI_MSI_ADDR_LO / 4u] == 0x04000000u && g_hw.dbi[WPB_DBI_MSI_ADDR_HI / 4u] == 1u);
    CHECK(g_hw.dbi[WPB_DBI_MSI_INTR0_ENABLE / 4u] == 0xffffffffu);

    // 10. Verify apps_smmu pass-through for RC (0x1c00) and QCA6390 EP (0x1c01) shares top bank 73 and preserves UFS streams.
    struct smmu_io sio = { &g_hw, fake_smmu_rd, fake_smmu_wr };
    struct smmu_plan p_rc = smmu_plan_bypass(&sio, WPB_PCIE0_SMMU_SID_RC, 0x100000000ULL, WPB_WIFI_DMA_WINDOW_BYTES);
    CHECK(!p_rc.error && p_rc.slot == 7u && p_rc.bank == 73u && !p_rc.reuse);
    CHECK(!smmu_configure_bypass(&sio, &p_rc, WPB_PCIE0_SMMU_SID_RC));

    struct smmu_plan p_ep = smmu_plan_bypass(&sio, WPB_PCIE0_SMMU_SID_EP, 0x100000000ULL, WPB_WIFI_DMA_WINDOW_BYTES);
    CHECK(!p_ep.error && p_ep.slot == 8u && p_ep.bank == 73u && p_ep.bank_ready && !p_ep.reuse);
    CHECK(!smmu_configure_bypass(&sio, &p_ep, WPB_PCIE0_SMMU_SID_EP));

    CHECK(g_hw.smmu[0x800u / 4u + 7u] == (0x80000000u | 0x1c00u) && g_hw.smmu[0xc00u / 4u + 7u] == 73u);
    CHECK(g_hw.smmu[0x800u / 4u + 8u] == (0x80000000u | 0x1c01u) && g_hw.smmu[0xc00u / 4u + 8u] == 73u);
    CHECK(g_hw.smmu[0x800u / 4u + 3u] == 0x800000e0u && g_hw.smmu[0xc00u / 4u + 3u] == 3u); // UEFI UFS preserved

    // Re-planning EP finds existing slot 8.
    p_ep = smmu_plan_bypass(&sio, WPB_PCIE0_SMMU_SID_EP, 0x100000000ULL, WPB_WIFI_DMA_WINDOW_BYTES);
    CHECK(!p_ep.error && p_ep.reuse && p_ep.slot == 8u);

    // 10b. Verify Stage-1 AArch64 4K SMMU remap maps 32-bit IOVAs (0xa0000000/0xa4000000) to >4 GiB PA
    // up to 64 MiB (matching scatter-gather DMA + QCA6390 DP RX rings) and avoids bank 72 (USB) & bank 73 (bypass).
    g_hw.smmu[0x800u / 4u + 5u] = 0x80000000u; // slot 5: USB SID 0x0000 -> bank 72
    g_hw.smmu[0xc00u / 4u + 5u] = 72u;
    g_hw.smmu[(128u + 72u) * 1024u] = 1u;
    static uint8_t pt_buf[WPB_WIFI_SMMU_TABLE_BYTES] __attribute__((aligned(4096)));
    CHECK(wpb_smmu_build_dma_tables(pt_buf, sizeof pt_buf, 0x120000000ULL,
                                    0x12576c000ULL, WPB_WIFI_SMMU_MAX_BYTES, 0x11e407000ULL) == 0);
    const uint64_t *l1 = (const uint64_t *)(pt_buf + 0u);
    CHECK(l1[2] == (0x120001000ULL | 0x3ULL));
    const uint64_t *l2 = (const uint64_t *)(pt_buf + 4096u);
    CHECK(l2[256] == (0x120002000ULL | 0x3ULL));
    CHECK(l2[256 + 31] == (0x120021000ULL | 0x3ULL));
    CHECK(l2[256 + 32] == ((0x120000000ULL + (uint64_t)WPB_WIFI_SMMU_MSI_L3_IDX * 4096ULL) | 0x3ULL));
    const uint64_t *l3_0 = (const uint64_t *)(pt_buf + 2u * 4096u);
    const uint64_t *l3_end = (const uint64_t *)(pt_buf + 33u * 4096u);
    const uint64_t *l3_msi = (const uint64_t *)(pt_buf + WPB_WIFI_SMMU_MSI_L3_IDX * 4096u);
    const uint64_t pflags = (1ULL << 10) | (3ULL << 8) | (1ULL << 6) | 0x3ULL;
    CHECK(l3_0[0] == (0x12576c000ULL | pflags));
    CHECK(l3_end[511] == ((0x12576c000ULL + WPB_WIFI_SMMU_MAX_BYTES - 4096ULL) | pflags));
    CHECK(l3_msi[0] == (0x11e407000ULL | pflags));

    // Also verify scatter-gather page array build for 64 MiB (16384 non-contiguous >4 GiB physical pages).
    static uint64_t sg_pages[WPB_WIFI_SMMU_MAX_BYTES / 4096ULL];
    const size_t sg_count = sizeof sg_pages / sizeof sg_pages[0];
    for (size_t i = 0; i < sg_count; ++i) {
        sg_pages[i] = 0x130000000ULL + ((i ^ 3u) * 8192ULL);
    }
    CHECK(wpb_smmu_build_dma_tables_pages(pt_buf, sizeof pt_buf, 0x120000000ULL,
                                          sg_pages, sg_count, 0x11e407000ULL) == 0);
    CHECK(l3_0[0] == (sg_pages[0] | pflags));
    CHECK(l3_0[1] == (sg_pages[1] | pflags));
    CHECK(l3_end[511] == (sg_pages[sg_count - 1u] | pflags));
    CHECK(l3_msi[0] == (0x11e407000ULL | pflags));

    // Re-initialize fixture cleanly without legacy bypass SIDs 7/8 to test Stage-1 bank/slot assignment.
    init_pipa_fixture();
    g_hw.smmu[0x800u / 4u + 5u] = 0x80000000u;
    g_hw.smmu[0xc00u / 4u + 5u] = 72u;
    g_hw.smmu[(128u + 72u) * 1024u] = 1u;
    static const uint16_t pcie_sids[2] = { WPB_PCIE0_SMMU_SID_RC, WPB_PCIE0_SMMU_SID_EP };
    struct wpb_smmu_stage1_plan s1 = wpb_smmu_configure_stage1(
        &io, pcie_sids, 0x120000000ULL, 0x12576c000ULL, WPB_WIFI_SMMU_MAX_BYTES, 0x11e407000ULL);
    CHECK(!s1.error && s1.slots[0] == 7u && s1.slots[1] == 8u && s1.bank == 71u);
    CHECK(g_hw.smmu[0x800u / 4u + 7u] == (0x80000000u | 0x1c00u) && g_hw.smmu[0xc00u / 4u + 7u] == 71u);
    CHECK(g_hw.smmu[0x800u / 4u + 8u] == (0x80000000u | 0x1c01u) && g_hw.smmu[0xc00u / 4u + 8u] == 71u);
    unsigned cb71 = (128u + 71u) * 4096u / 4u;
    CHECK(g_hw.smmu[cb71 + WPB_SMMU_CB_MAIR0 / 4u] == WPB_SMMU_MAIR0_NORMAL_NC);
    CHECK((g_hw.smmu[cb71 + WPB_SMMU_CB_SCTLR / 4u] & 1u) == 1u);

    // 11. Verify Darwin IOKit Wi-Fi registry & IONetworkStack helpers (BoardWLAN + MiniIONetworkStack ABI).
    char prefix[WPB_WLAN_PREFIX_MAX];
    uint32_t unit = 999u;
    CHECK(wpb_wlan_parse_ifname("en0", prefix, sizeof prefix, &unit) == 0 && strcmp(prefix, "en") == 0 && unit == 0u);
    CHECK(wpb_wlan_parse_ifname("en10", prefix, sizeof prefix, &unit) == 0 && strcmp(prefix, "en") == 0 && unit == 10u);
    CHECK(wpb_wlan_parse_ifname("awdl0", prefix, sizeof prefix, &unit) == 0 && strcmp(prefix, "awdl") == 0 && unit == 0u);
    CHECK(wpb_wlan_parse_ifname("", prefix, sizeof prefix, &unit) < 0);
    CHECK(wpb_wlan_parse_ifname("en", prefix, sizeof prefix, &unit) < 0);
    CHECK(wpb_wlan_parse_ifname("0", prefix, sizeof prefix, &unit) < 0);
    CHECK(wpb_wlan_parse_ifname("en0x", prefix, sizeof prefix, &unit) < 0);
    CHECK(wpb_wlan_parse_ifname("toolongprefix0", prefix, sizeof prefix, &unit) < 0);

    static const uint8_t mac_zero[6]  = { 0, 0, 0, 0, 0, 0 };
    static const uint8_t mac_bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    static const uint8_t mac_mcast[6] = { 0x01, 0x00, 0x5e, 0x00, 0x00, 0x01 };
    static const uint8_t mac_good[6]  = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    CHECK(!wpb_wlan_mac_valid(mac_zero));
    CHECK(!wpb_wlan_mac_valid(mac_bcast));
    CHECK(!wpb_wlan_mac_valid(mac_mcast));
    CHECK(wpb_wlan_mac_valid(mac_good));

    uint8_t fb0[6], fb1[6];
    wpb_wlan_derive_fallback_mac(0ULL, fb0);
    wpb_wlan_derive_fallback_mac(0x1101ULL, fb1);
    CHECK(wpb_wlan_mac_valid(fb0) && (fb0[0] & 0x03u) == 0x02u);
    CHECK(wpb_wlan_mac_valid(fb1) && (fb1[0] & 0x03u) == 0x02u);
    CHECK(memcmp(fb0, fb1, 6u) != 0);

    struct wpb_wlan_iface_desc desc;
    CHECK(wpb_wlan_build_iface_desc("en0", mac_mcast, 1, &desc) < 0);
    CHECK(wpb_wlan_build_iface_desc("en", mac_good, 1, &desc) < 0);
    CHECK(wpb_wlan_build_iface_desc("en10", mac_good, 1, &desc) == 0);
    CHECK(strcmp(desc.ifname, "en10") == 0 && strcmp(desc.prefix, "en") == 0 && desc.unit == 10u);
    CHECK(desc.if_type == WPB_IFT_ETHER && desc.builtin == 1 && desc.primary == 1);
    CHECK(strcmp(desc.role, WPB_REG_VAL_ROLE_INFRA) == 0 && memcmp(desc.mac, mac_good, 6u) == 0);

    // IONetworkStack & single-shot primary WLAN state machine (guards duplicate re-attach).
    struct wpb_netstack_state ns;
    wpb_netstack_init(&ns);
    CHECK(wpb_netstack_open(&ns) < 0); // cannot open before register
    CHECK(wpb_netstack_register(&ns) == 1 && ns.stack_registered == 1u);
    CHECK(wpb_netstack_register(&ns) == 0); // idempotent
    CHECK(wpb_netstack_open(&ns) == 0 && wpb_netstack_open(&ns) == 0 && ns.stack_open_count == 2u);
    CHECK(wpb_netstack_handle_name_req(&ns) == -1 && ns.stack_name_refused == 1u);
    CHECK(wpb_netstack_publish_wlan(&ns, "en0", mac_good, 1) == 1);
    CHECK(ns.wlan_published == 1u && ns.dt_local_mac_set == 1u && ns.primary_iface.unit == 0u);
    // Re-attach must be ignored so primary interface stays unique.
    CHECK(wpb_netstack_publish_wlan(&ns, "en1", fb1, 0) == 0);
    CHECK(ns.wlan_reattach_ignored == 1u && strcmp(ns.primary_iface.ifname, "en0") == 0);
    CHECK(wpb_netstack_wlan_uc_refuse(&ns) == -1 && ns.wlan_uc_refused == 1u);

    puts("PASS: pipa Wi-Fi PCIe0 (TLMM, GCC RCG, QMP PHY, CRC-8 BDF->SID, iATU, QCA6390 BAR/MSI, SMMU bypass, Darwin WLAN/IONetworkStack)");
    return 0;
}
