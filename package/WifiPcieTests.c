// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for Xiaomi Pad 6 (pipa, SM8250) PCIe0 + QCA6390 board constants, pure helpers, staged bring-up
// (stages 1-4), and apps_smmu pass-through on the tablet's real SMMU geometry (matching TouchBoardTests.c).
// Build & run: cc -std=c11 -Wall -Wextra -Werror package/WifiPcieTests.c -o /tmp/WifiPcieTests && /tmp/WifiPcieTests
#include "WifiPcieBoard.h"
#include "WifiScan.h"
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
    int pipe_voted_at_sw_reset;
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
        if (off == WPB_QMP_PHY_SW_RESET_OFF)
            h->pipe_voted_at_sw_reset = (h->gcc[WPB_GCC_VOTE_REG / 4u] & WPB_VOTE_PCIE0_PIPE) ? 1 : 0;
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

struct rec_trace {
    unsigned seq[4];
    unsigned n;
    int fail_mhi;
};

static void rec_cb_link_down(void *ctx) {
    struct rec_trace *t = (struct rec_trace *)ctx;
    if (t->n < 4u) t->seq[t->n++] = WPB_REC_LINK_DOWN;
}

static void rec_cb_msi_reset(void *ctx) {
    struct rec_trace *t = (struct rec_trace *)ctx;
    if (t->n < 4u) t->seq[t->n++] = WPB_REC_MSI_RESET;
}

static int rec_cb_mhi_wait(void *ctx) {
    struct rec_trace *t = (struct rec_trace *)ctx;
    if (t->n < 4u) t->seq[t->n++] = WPB_REC_MHI_RESET;
    return t->fail_mhi ? -5 : 0;
}

static void rec_cb_wake(void *ctx) {
    struct rec_trace *t = (struct rec_trace *)ctx;
    if (t->n < 4u) t->seq[t->n++] = WPB_REC_WORKER_WAKE;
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
    CHECK(g_hw.pipe_voted_at_sw_reset == 1);   // Linux order: pipe clock on before PHY SW_RESET release
    CHECK(wpb_gdsc_on(g_hw.gcc[WPB_GCC_PCIE0_GDSCR / 4u]));
    CHECK((g_hw.gcc[WPB_GCC_VOTE_REG / 4u] & WPB_VOTE_PCIE0_ALL) == WPB_VOTE_PCIE0_ALL);
    CHECK(g_hw.tlmm[wpb_tlmm_io_off(WPB_GPIO_WLAN_EN) / 4u] == WPB_TLMM_IO_OUT);
    CHECK(g_hw.tlmm[wpb_tlmm_io_off(WPB_GPIO_PCIE0_PERST) / 4u] == 0u);
    CHECK(g_hw.parf[WPB_PARF_DEVICE_TYPE / 4u] == WPB_PARF_DEVICE_TYPE_RC);
    CHECK(g_hw.parf[WPB_PARF_DBI_BASE_V2 / 4u] == 0x60000000u);
    CHECK(g_hw.parf[WPB_PARF_ATU_BASE_ADDR / 4u] == 0x60001000u);
    CHECK(g_hw.parf[WPB_PARF_AXI_MSTR_WR_HALT2 / 4u] & (1u << 31));   // Linux init_2_7_0 AXI master write halt EN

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

    static const uint8_t chip_a[8] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 };
    static const uint8_t chip_b[8] = { 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11 };
    uint8_t pm_a1[6], pm_a2[6], pm_b[6], pm_def[6];
    wpb_wlan_derive_persistent_mac(chip_a, sizeof chip_a, pm_a1);
    wpb_wlan_derive_persistent_mac(chip_a, sizeof chip_a, pm_a2);
    wpb_wlan_derive_persistent_mac(chip_b, sizeof chip_b, pm_b);
    wpb_wlan_derive_persistent_mac(NULL, 0u, pm_def);
    CHECK(wpb_wlan_mac_valid(pm_a1) && (pm_a1[0] & 0x03u) == 0x02u);
    CHECK(memcmp(pm_a1, pm_a2, 6u) == 0);
    CHECK(memcmp(pm_a1, pm_b, 6u) != 0);
    CHECK(wpb_wlan_mac_valid(pm_def) && memcmp(pm_a1, pm_def, 6u) != 0);

    char mac_bin[32];
    CHECK(wpb_wlan_format_mac_bin(mac_mcast, mac_bin, sizeof mac_bin) == 0u);
    CHECK(wpb_wlan_format_mac_bin(mac_good, mac_bin, 29u) == 0u);
    CHECK(wpb_wlan_format_mac_bin(mac_good, mac_bin, sizeof mac_bin) == 29u);
    CHECK(strcmp(mac_bin, "Intf0MacAddress=021122334455\n") == 0);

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

    // Inbound iATU for the 32-bit DMA window: device-measured pool address 0x11e73f000.
    init_pipa_fixture();
    {
        struct wpb_io iio = { &g_hw, fake_rd32, fake_wr32, NULL };
        const uint64_t phys = 0x11e73f000ULL, bus = wpb_dma_bus_base(phys);
        CHECK(bus == 0x1000f000ULL && bus + 0x2000000ULL <= 0x60000000ULL && (bus & 0xffffULL) == (phys & 0xffffULL));
        CHECK(WPB_ATU_IB_BASE(0) == 0x100u && WPB_ATU_IB_BASE(1) == 0x300u);
        CHECK(wpb_atu_program_ib(&iio, 0, phys, bus, 0x2000000ULL) == 0);
        CHECK(g_hw.atu[(0x100u + WPB_ATU_UNR_LOWER_BASE) / 4u] == 0x1000f000u);
        CHECK(g_hw.atu[(0x100u + WPB_ATU_UNR_LOWER_LIMIT) / 4u] == 0x1200efffu);
        CHECK(g_hw.atu[(0x100u + WPB_ATU_UNR_LOWER_TARGET) / 4u] == 0x1e73f000u);
        CHECK(g_hw.atu[(0x100u + WPB_ATU_UNR_UPPER_TARGET) / 4u] == 0x1u);
        CHECK(g_hw.atu[(0x100u + WPB_ATU_UNR_CTRL2) / 4u] == WPB_ATU_ENABLE);
    }

    // Apple80211 capability bitmap (23 bytes for 26C5035r; named-scan and scan-done bits set).
    {
        uint8_t caps[SHENG_WIFI_CAPS_BYTES];
        CHECK(sizeof(caps) == 23u);
        memset(caps, 0xff, sizeof caps);
        sheng_wifi_caps_fill(caps);
        CHECK((caps[SHENG_WIFI_CAP_NAMED_SCAN / 8u] & (1u << (SHENG_WIFI_CAP_NAMED_SCAN % 8u))) != 0u);
        CHECK((caps[SHENG_WIFI_CAP_SCAN_DONE_EVENT / 8u] & (1u << (SHENG_WIFI_CAP_SCAN_DONE_EVENT % 8u))) != 0u);
        for (size_t i = 12u; i < sizeof caps; ++i) CHECK(caps[i] == 0u);
    }

    // D3cold endpoint-only veto (maakiopus 0217) & PM state initialization.
    {
        const uint32_t cap_ep     = (WPB_PCI_EXP_TYPE_ENDPOINT << WPB_PCI_EXP_CAP_TYPE_SHIFT);
        const uint32_t cap_leg_ep = (WPB_PCI_EXP_TYPE_LEG_END << WPB_PCI_EXP_CAP_TYPE_SHIFT);
        const uint32_t cap_rc_ep  = (WPB_PCI_EXP_TYPE_RC_INT_EP << WPB_PCI_EXP_CAP_TYPE_SHIFT);
        const uint32_t cap_rc     = (WPB_PCI_EXP_TYPE_RC_PORT << WPB_PCI_EXP_CAP_TYPE_SHIFT);
        CHECK(wpb_pci_is_endpoint_type(cap_ep) == 1);
        CHECK(wpb_pci_is_endpoint_type(cap_leg_ep) == 1);
        CHECK(wpb_pci_is_endpoint_type(cap_rc_ep) == 1);
        CHECK(wpb_pci_is_endpoint_type(cap_rc) == 0);
        CHECK(wpb_pci_can_veto_d3cold(cap_ep, 1) == 1);
        CHECK(wpb_pci_can_veto_d3cold(cap_rc, 1) == 0);
        CHECK(wpb_pci_can_veto_d3cold(cap_rc, 0) == 1);
        struct wpb_pm_state pm;
        pm.suspended = 1u;
        pm.recover_count = 7u;
        wpb_pm_init(&pm);
        CHECK(pm.suspended == 0u && pm.d3cold_vetoed == 0u && pm.suspend_count == 0u &&
              pm.resume_count == 0u && pm.recover_count == 0u);
    }
    // PCIe/MHI recovery state machine ordering and error propagation.
    {
        struct rec_trace tr;
        struct wpb_recover_state rs;
        struct wpb_recover_ops rops;
        memset(&tr, 0, sizeof tr);
        rops.ctx = &tr;
        rops.set_link_down = rec_cb_link_down;
        rops.reset_msi = rec_cb_msi_reset;
        rops.reset_mhi_wait = rec_cb_mhi_wait;
        rops.wake_worker = rec_cb_wake;

        wpb_recover_init(&rs);
        CHECK(wpb_recover_run(&rs, &rops) == 0);
        CHECK(rs.step == WPB_REC_DONE && rs.last_error == 0);
        CHECK(tr.n == 4u);
        CHECK(tr.seq[0] == WPB_REC_LINK_DOWN);
        CHECK(tr.seq[1] == WPB_REC_MSI_RESET);
        CHECK(tr.seq[2] == WPB_REC_MHI_RESET);
        CHECK(tr.seq[3] == WPB_REC_WORKER_WAKE);

        memset(&tr, 0, sizeof tr);
        tr.fail_mhi = 1;
        wpb_recover_init(&rs);
        CHECK(wpb_recover_run(&rs, &rops) == -5);
        CHECK(rs.step == WPB_REC_MHI_RESET && rs.last_error == -5);
        CHECK(tr.n == 3u);
    }
    puts("PASS: pipa Wi-Fi PCIe0 (TLMM, GCC RCG, QMP PHY, CRC-8 BDF->SID, iATU, QCA6390 BAR/MSI, SMMU bypass, Darwin WLAN/IONetworkStack, D3cold PM, recovery SM)");
    return 0;
}
