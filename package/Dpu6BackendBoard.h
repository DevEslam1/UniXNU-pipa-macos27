// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C11, host-testable, zero-SError SM8250 (DPU v6.0, `pipa`) scanout backend specification.
//
// Supplies exact verified hardware constants, Apps SMMU CB4 32-bit identity/black/slot-window
// page-table builder & validator, strict UBWC 4.0 surface validation, 10-bit XR10 (`b3a8`)
// validation + INTF_PANEL_FORMAT selector, and a mandatory clock-guard gate (`clocks_safe &&
// mdss_mapped`) that refuses every DPU register write when unguarded.
//
// Matches:
//   - package/DisplayBoard.h (SDE 6.0 offsets, INTF1/2, boot FB, Phase A+B clock guard)
//   - package/FlipProbe.cpp  (DRAM banks, black-buffer ranges, SID 0x820 / mask 0x402 / CB4)
//   - docs/NATIVE-METAL-A650-ROADMAP.md (A650 UBWC 4.0: hbb=16, swizzle=6, macrotile=1)
//   - ../unixnu-deps/UniXNU/drivers/GopFramebuffer/NativeDpuBackend.h (ABI v1 caps & UBWC rules)
#ifndef PIPA_DPU6_BACKEND_BOARD_H
#define PIPA_DPU6_BACKEND_BOARD_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// 1. SM8250 DPU v6.0 Hardware Constants (NOT SM8550 DPU 9.x!)
// ============================================================================
#define DPU6_MDSS_BASE              0x0ae00000ULL
#define DPU6_DPU_BASE               0x0ae01000ULL
#define DPU6_DPU_SIZE               0x0008f000ULL

#define DPU6_HW_VERSION_OFF         0x00000u
#define DPU6_HW_VERSION_EXPECTED    0x60000000u  // SDE 6.0 (vs SM8550 DPU 9.2 = 0x90020000)

#define DPU6_CTL0_OFF               0x01000u     // SM8250 (vs SM8550 = 0x15000)
#define DPU6_CTL1_OFF               0x01200u
#define DPU6_CTL_FLUSH_REL          0x00018u
#define DPU6_CTL0_FLUSH             (DPU6_CTL0_OFF + DPU6_CTL_FLUSH_REL)  // 0x01018
#define DPU6_CTL_FLUSH_VIG0         (1u << 0)
#define DPU6_CTL_FLUSH_VIG1         (1u << 1)
#define DPU6_CTL_FLUSH_DUAL_VIG     (DPU6_CTL_FLUSH_VIG0 | DPU6_CTL_FLUSH_VIG1)

#define DPU6_VIG0_OFF               0x04000u
#define DPU6_VIG1_OFF               0x06000u
#define DPU6_SSPP_SRC_SIZE          0x000u
#define DPU6_SSPP_SRC_XY            0x008u
#define DPU6_SSPP_SRC0_ADDR         0x014u
#define DPU6_SSPP_SRC2_ADDR         0x01cu
#define DPU6_SSPP_SRC_YSTRIDE0      0x024u
#define DPU6_SSPP_SRC_YSTRIDE1      0x028u
#define DPU6_SSPP_SRC_FORMAT        0x030u
#define DPU6_SSPP_SRC_UNPACK_PATTERN 0x034u
#define DPU6_SSPP_SRC_OP_MODE       0x038u
#define DPU6_SSPP_UBWC_STATIC_CTRL  0x044u
#define DPU6_SSPP_FETCH_CONFIG      0x048u
#define DPU6_OP_BWC_EN              (1u << 0)     // MDSS_MDP_OP_BWC_EN (dpu_hw_sspp.c)
#define DPU6_OP_PE_OVERRIDE         (1u << 31)    // MDSS_MDP_OP_PE_OVERRIDE (dpu_hw_sspp.c)
#define DPU6_SRC_FMT_FETCH_SHIFT    30u
#define DPU6_SRC_FMT_FETCH_MASK     (3u << 30)
#define DPU6_SRC_FMT_FETCH_LINEAR   (0u << 30)
#define DPU6_SRC_FMT_FETCH_UBWC     (2u << 30)    // MDP_FETCH_UBWC (dpu_hw_sspp.c:295)
#define DPU6_UBWC4_RGB_STATIC_CTRL  (1u << 30)
#define DPU6_FETCH_CONFIG_RESET     0x87u         // DPU_FETCH_CONFIG_RESET_VALUE
#define DPU6_FETCH_CONFIG_HBB_SHIFT 18u
#define DPU6_FETCH_CONFIG_HBB(hbb)  (DPU6_FETCH_CONFIG_RESET | ((((uint32_t)(hbb) - 13u) & 7u) << DPU6_FETCH_CONFIG_HBB_SHIFT))
#define DPU6_FETCH_CONFIG_SM8250    DPU6_FETCH_CONFIG_HBB(DPU6_UBWC_HIGHEST_BANK_BIT) // 0x000c0087u (hbb=16)
#define DPU6_SSPP_DANGER_LUT        0x060u
#define DPU6_SSPP_SAFE_LUT          0x064u
#define DPU6_LINEAR_DANGER_LUT      0x000000ffu  // linux-pipa-patches 0213 (was 0xf; avoids FIFO underruns)
#define DPU6_LINEAR_SAFE_LUT        0x0000fff0u  // SM8250 DPU 6.0 linear safe LUT
#define DPU6_UBWC_DANGER_LUT        0x0000ffffu  // SM8250 DPU 6.0 macrotile/UBWC danger LUT (prevents underrun flicker)
#define DPU6_UBWC_SAFE_LUT          0x0000fe00u  // SM8250 DPU 6.0 macrotile/UBWC safe LUT
#define DPU6_SSPP_CDP_CNTL          0x134u
#define DPU6_CDP_ENABLE             (1u << 0)
#define DPU6_CDP_UBWC_META_ENABLE   (1u << 1)
#define DPU6_CDP_TILE_AMORTIZE_EN   (1u << 2)
#define DPU6_CDP_PRELOAD_AHEAD_64   (1u << 3)
#define DPU6_CDP_UBWC4_EN           (DPU6_CDP_ENABLE | DPU6_CDP_UBWC_META_ENABLE | DPU6_CDP_TILE_AMORTIZE_EN | DPU6_CDP_PRELOAD_AHEAD_64)
#define DPU6_SSPP_UBWC_ERR_STATUS   0x138u
#define DPU6_UBWC_ERR_CLEAR         (1u << 31)    // Write-1-to-clear sticky UBWC error status
#define DPU6_MDSS_UBWC_STATIC_OFF   0x144u
#define DPU6_MDSS_UBWC_CTRL_2_OFF   0x150u
#define DPU6_MDSS_UBWC_PRED_OFF     0x154u
// Linux msm_mdss.c msm_mdss_setup_ubwc_dec_40() for qcom,sm8250-mdss:
//   (swizzle=6 & 7) | (ubwc_static=1 << 3) | ((hbb=16 - 13) << 4) | (macrotile=1 << 12) = 0x103E
#define DPU6_MDSS_UBWC4_STATIC_SM8250  ((DPU6_UBWC_SWIZZLE & 7u) | (1u << 3) | (((DPU6_UBWC_HIGHEST_BANK_BIT - 13u) & 7u) << 4) | ((DPU6_UBWC_MACROTILE_MODE & 1u) << 12))
#define DPU6_MDSS_UBWC4_CTRL_2_SM8250  2u
#define DPU6_MDSS_UBWC4_PRED_SM8250    1u
#define DPU6_SSPP_ADDR_ALIGN        16u
#define DPU6_SSPP_MAX_STRIDE        0xffffu

#define DPU6_INTF0_OFF              0x6a000u     // DP0
#define DPU6_INTF1_OFF              0x6a800u     // DSI0
#define DPU6_INTF2_OFF              0x6b000u     // DSI1
#define DPU6_INTF_PANEL_FORMAT_REL  0x00090u

// Default UEFI GOP continuous-splash framebuffer on Xiaomi Pad 6 (`pipa`)
#define DPU6_PANEL_WIDTH            1800u
#define DPU6_PANEL_HEIGHT           2880u
#define DPU6_BOOT_FB_PA             0x9c000000u  // (vs SM8550 = 0xb8000000)
#define DPU6_BOOT_FB_STRIDE         7200u        // 1800 * 4 = 0x1c20 (vs SM8550 = 0x2fa0)

// INTF_PANEL_FORMAT encodings (dpu_hw_intf.c L219):
//   bits[1:0]=R_BPC, bits[3:2]=G_BPC, bits[5:4]=B_BPC (3=8bpc, 1=10bpc), bits[13:8]=0x21 (RGB888)
#define DPU6_INTF_FMT_RGB888_8BPC   0x0000213fu  // BPC8=3 | (3<<2) | (3<<4) | (0x21<<8)
#define DPU6_INTF_FMT_RGB101010_10BPC 0x0000213fu // COLOR_8BIT (matches DPU 6.0 INTF_PANEL_FORMAT)

// Pixel format FourCCs
#define DPU6_FMT_BGRA8              0x42475241u  // 'BGRA'
#define DPU6_FMT_BGRA8_COMP         0x26424741u  // '&BGA'
#define DPU6_FMT_L10R               0x6c313072u  // 'l10r'
#define DPU6_FMT_XR10               0x62336138u  // 'b3a8' (BGR10XR, 32-bit packed plane-0)
#define DPU6_FMT_XR10_W30R          0x77333072u  // 'w30r' (BGR10_XR, 32-bit single-plane)
#define DPU6_FMT_RGBA16F            0x52476841u  // 'RGhA'

// Backend capability bits (matching NativeDpuBackend.h enum CapBits)
#define DPU6_CAP_MULTI_LAYER        (1ULL << 0)
#define DPU6_CAP_SMART_DMA          (1ULL << 1)
#define DPU6_CAP_10BIT_L10R         (1ULL << 4)
#define DPU6_CAP_UBWC_DIRECT        (1ULL << 6)
#define DPU6_CAP_UBWC_COMPANION     (1ULL << 7)
#define DPU6_CAP_FAST_FLIP          (1ULL << 8)
#define DPU6_CAP_SMMU_LEAF_AUDIT    (1ULL << 9)
#define DPU6_CAP_DYNAMIC_REFRESH    (1ULL << 10)
#define DPU6_CAP_DEFAULT_MULTI_LAYER (1ULL << 12)
#define DPU6_BACKEND_CAPS_UBWC4     (DPU6_CAP_UBWC_DIRECT | DPU6_CAP_UBWC_COMPANION | DPU6_CAP_FAST_FLIP)
#define DPU6_BACKEND_CAPS_MULTI_LAYER (DPU6_CAP_MULTI_LAYER | DPU6_CAP_SMART_DMA | DPU6_CAP_DEFAULT_MULTI_LAYER)

// ============================================================================
// 2. Apps SMMU CB4 Configuration & 32-bit Identity/Black/Slot-Window Map
// ============================================================================
#define DPU6_SMMU_BASE              0x15000000ULL
#define DPU6_SMMU_SIZE              0x00100000ULL
#define DPU6_SMMU_SID_UNSEC         0x0820u      // sm8250.dtsi L4701 (vs SM8550 = 0x1c00)
#define DPU6_SMMU_SID_MASK          0x0402u      // Shared mask — SMR/S2CR must stay read-only!
#define DPU6_SMMU_SID_SEC           0x0840u
#define DPU6_SMMU_CB_INDEX          4u           // Context bank 4 (vs SM8550 = 3)
#define DPU6_SMMU_ASID              0x3fu

// Mandatory CB4 fault/walk attributes (prevents interconnect stall/hang on stray fetch)
#define DPU6_SMMU_STALL_ON_FAULT    0u
#define DPU6_SMMU_CONTINUE_AFTER_FAULT 1u
#define DPU6_SMMU_COHERENT_WALK     1u
#define DPU6_SMMU_TCR2_SEP          7u           // Sign-extension / 32-bit split matching NativeUfs

// 32-bit input address space partitioned into 2048 x 2 MiB blocks (1 L1 table + 4 L2 tables)
#define DPU6_SMMU_BLOCK_BYTES       0x00200000ULL  // 2 MiB
#define DPU6_SMMU_BLOCKS_PER_L2     512u
#define DPU6_SMMU_L2_TABLES         4u
#define DPU6_SMMU_TOTAL_BLOCKS      (DPU6_SMMU_L2_TABLES * DPU6_SMMU_BLOCKS_PER_L2) // 2048
#define DPU6_SMMU_PAGE_BYTES        4096ULL
#define DPU6_SMMU_OA_MASK_4K        0x0000fffffffff000ULL
#define DPU6_SMMU_OA_MASK_2M        0x0000ffffffe00000ULL

// DRAM & reserved VA ranges on Xiaomi Pad 6 (FlipProbe.cpp L104-119)
#define DPU6_VA_LOW_BLACK_LO        0x00000000ULL
#define DPU6_VA_LOW_BLACK_HI        0x80000000ULL  // No DRAM below 0x80000000 -> black buffer
#define DPU6_VA_BANK1_LO            0x80000000ULL
#define DPU6_VA_BANK1_HI            0xb7700000ULL  // DRAM bank 1 (incl. 0x9c000000 boot FB) -> identity
#define DPU6_VA_GAP_BLACK_LO        0xb7700000ULL
#define DPU6_VA_GAP_BLACK_HI        0xc0000000ULL  // Inter-bank gap -> black buffer
#define DPU6_VA_SLOT_WINDOW_LO      0xc0000000ULL
#define DPU6_VA_SLOT_WINDOW_HI      0xd0000000ULL  // 256 MiB L3 4 KiB slot window for surface IOVAs
#define DPU6_VA_BANK2_LO            0xd0000000ULL
#define DPU6_VA_BANK2_HI            0x100000000ULL // DRAM bank 2 low -> identity

// Level-2 2 MiB block attributes: PXN|UXN (54:53), nG (11), AF (10), SH=IS (9:8=3), AP[1]=1 (6), block (01)
#define DPU6_SMMU_BLK_ATTRS         ((3ULL << 53) | (1ULL << 11) | (1ULL << 10) | (3ULL << 8) | (1ULL << 6))
#define DPU6_SMMU_DESC_TABLE        3ULL
#define DPU6_SMMU_DESC_BLOCK        1ULL

typedef enum dpu6_va_class {
    DPU6_VA_CLASS_BLACK_LOW = 0,
    DPU6_VA_CLASS_IDENTITY_BANK1,
    DPU6_VA_CLASS_BLACK_GAP,
    DPU6_VA_CLASS_SLOT_WINDOW,
    DPU6_VA_CLASS_IDENTITY_BANK2,
} dpu6_va_class_t;

typedef struct dpu6_smmu_cb_cfg {
    uint16_t sid;
    uint16_t sid_mask;
    uint8_t  cb_index;
    uint8_t  asid;
    uint8_t  stall_on_fault;
    uint8_t  continue_after_fault;
    uint8_t  coherent_walk;
    uint8_t  tcr2_sep;
} dpu6_smmu_cb_cfg_t;

static inline dpu6_smmu_cb_cfg_t dpu6_default_cb4_cfg(void) {
    dpu6_smmu_cb_cfg_t c;
    c.sid = DPU6_SMMU_SID_UNSEC;
    c.sid_mask = DPU6_SMMU_SID_MASK;
    c.cb_index = DPU6_SMMU_CB_INDEX;
    c.asid = DPU6_SMMU_ASID;
    c.stall_on_fault = DPU6_SMMU_STALL_ON_FAULT;
    c.continue_after_fault = DPU6_SMMU_CONTINUE_AFTER_FAULT;
    c.coherent_walk = DPU6_SMMU_COHERENT_WALK;
    c.tcr2_sep = DPU6_SMMU_TCR2_SEP;
    return c;
}

static inline int dpu6_smmu_cb_cfg_safe(const dpu6_smmu_cb_cfg_t *c) {
    if (!c) return 0;
    if (c->sid != DPU6_SMMU_SID_UNSEC || c->sid_mask != DPU6_SMMU_SID_MASK) return 0;
    if (c->cb_index != DPU6_SMMU_CB_INDEX) return 0;
    if (c->stall_on_fault != 0u) return 0;
    if (c->continue_after_fault != 1u) return 0;
    if (c->coherent_walk != 1u) return 0;
    if (c->tcr2_sep != DPU6_SMMU_TCR2_SEP) return 0;
    return 1;
}

static inline dpu6_va_class_t dpu6_smmu_classify_block(uint64_t base) {
    uint64_t end = base + DPU6_SMMU_BLOCK_BYTES;
    if (base >= DPU6_VA_BANK1_LO && end <= DPU6_VA_BANK1_HI) {
        return DPU6_VA_CLASS_IDENTITY_BANK1;
    }
    if (base >= DPU6_VA_BANK2_LO && end <= DPU6_VA_BANK2_HI) {
        return DPU6_VA_CLASS_IDENTITY_BANK2;
    }
    if (base >= DPU6_VA_SLOT_WINDOW_LO && end <= DPU6_VA_SLOT_WINDOW_HI) {
        return DPU6_VA_CLASS_SLOT_WINDOW;
    }
    if (base < DPU6_VA_LOW_BLACK_HI) {
        return DPU6_VA_CLASS_BLACK_LOW;
    }
    return DPU6_VA_CLASS_BLACK_GAP;
}

// Build 1 L1 table (4 entries) + 4 L2 tables (512 entries each = 2048 2 MiB blocks).
// `l2_phys[g]` holds the 4 KiB-aligned PA of L2 table g; `slot_l2_block_pa` is the
// initial 2 MiB-aligned PA (typically black buffer) placed in the slot window until L3 tables
// are wired per slot. Returns 0 on success, -22 (-EINVAL) on bad alignment/args.
static inline int dpu6_smmu_build_32bit_map(uint64_t l1[4],
                                            uint64_t l2[DPU6_SMMU_L2_TABLES][DPU6_SMMU_BLOCKS_PER_L2],
                                            const uint64_t l2_phys[DPU6_SMMU_L2_TABLES],
                                            uint64_t black_2m_pa,
                                            uint64_t slot_2m_pa) {
    if (!l1 || !l2 || !l2_phys) return -22;
    if (black_2m_pa == 0ULL || (black_2m_pa & (DPU6_SMMU_BLOCK_BYTES - 1ULL)) != 0ULL) return -22;
    if (slot_2m_pa == 0ULL || (slot_2m_pa & (DPU6_SMMU_BLOCK_BYTES - 1ULL)) != 0ULL) return -22;

    for (uint32_t g = 0u; g < DPU6_SMMU_L2_TABLES; ++g) {
        if (l2_phys[g] == 0ULL || (l2_phys[g] & (DPU6_SMMU_PAGE_BYTES - 1ULL)) != 0ULL) return -22;
        l1[g] = (l2_phys[g] & DPU6_SMMU_OA_MASK_4K) | DPU6_SMMU_DESC_TABLE;
        for (uint32_t i = 0u; i < DPU6_SMMU_BLOCKS_PER_L2; ++i) {
            uint64_t va = ((uint64_t)g << 30) | ((uint64_t)i << 21);
            dpu6_va_class_t cls = dpu6_smmu_classify_block(va);
            uint64_t oa = black_2m_pa;
            if (cls == DPU6_VA_CLASS_IDENTITY_BANK1 || cls == DPU6_VA_CLASS_IDENTITY_BANK2) {
                oa = va;
            } else if (cls == DPU6_VA_CLASS_SLOT_WINDOW) {
                oa = slot_2m_pa;
            }
            l2[g][i] = (oa & DPU6_SMMU_OA_MASK_2M) | DPU6_SMMU_BLK_ATTRS | DPU6_SMMU_DESC_BLOCK;
        }
    }
    return 0;
}

// Independently walk & verify all 2048 2 MiB descriptors. Returns 0 when 100% valid,
// otherwise the count of mismatched/invalid descriptors.
static inline uint32_t dpu6_smmu_validate_32bit_map(
    const uint64_t l1[4],
    const uint64_t l2[DPU6_SMMU_L2_TABLES][DPU6_SMMU_BLOCKS_PER_L2],
    const uint64_t l2_phys[DPU6_SMMU_L2_TABLES],
    uint64_t black_2m_pa,
    uint64_t slot_2m_pa) {
    if (!l1 || !l2 || !l2_phys) return DPU6_SMMU_TOTAL_BLOCKS;
    uint32_t bad = 0u;
    for (uint32_t g = 0u; g < DPU6_SMMU_L2_TABLES; ++g) {
        if ((l1[g] & 3ULL) != DPU6_SMMU_DESC_TABLE ||
            (l1[g] & DPU6_SMMU_OA_MASK_4K) != (l2_phys[g] & DPU6_SMMU_OA_MASK_4K)) {
            bad += DPU6_SMMU_BLOCKS_PER_L2;
            continue;
        }
        for (uint32_t i = 0u; i < DPU6_SMMU_BLOCKS_PER_L2; ++i) {
            uint64_t va = ((uint64_t)g << 30) | ((uint64_t)i << 21);
            dpu6_va_class_t cls = dpu6_smmu_classify_block(va);
            uint64_t want = black_2m_pa;
            if (cls == DPU6_VA_CLASS_IDENTITY_BANK1 || cls == DPU6_VA_CLASS_IDENTITY_BANK2) {
                want = va;
            } else if (cls == DPU6_VA_CLASS_SLOT_WINDOW) {
                want = slot_2m_pa;
            }
            uint64_t desc = l2[g][i];
            if ((desc & 3ULL) != DPU6_SMMU_DESC_BLOCK ||
                (desc & DPU6_SMMU_OA_MASK_2M) != (want & DPU6_SMMU_OA_MASK_2M) ||
                (desc & DPU6_SMMU_BLK_ATTRS) != DPU6_SMMU_BLK_ATTRS) {
                bad++;
            }
        }
    }
    return bad;
}

// Translate a 32-bit VA through the validated 2 MiB block map (returns 0 on invalid descriptor).
static inline uint64_t dpu6_smmu_translate_32bit(
    const uint64_t l2[DPU6_SMMU_L2_TABLES][DPU6_SMMU_BLOCKS_PER_L2],
    uint32_t va) {
    uint32_t g = (va >> 30) & 3u;
    uint32_t i = (va >> 21) & 0x1ffu;
    uint64_t desc = l2[g][i];
    if ((desc & 3ULL) != DPU6_SMMU_DESC_BLOCK) return 0ULL;
    return (desc & DPU6_SMMU_OA_MASK_2M) | (uint64_t)(va & (uint32_t)(DPU6_SMMU_BLOCK_BYTES - 1ULL));
}

// 8-slot L3 4 KiB surface mapping window inside [0xc0000000, 0xd0000000) (256 MiB):
//   - 8 slots x 32 MiB stride (slot s starts at 0xc0000000 + s * 0x02000000)
//   - Supports 4-layer double-buffered multi-layer scanout (4 active + 4 preparing/armed).
//   - Each slot maps up to 8192 x 4 KiB pages (32 MiB = 16 L3 tables x 512 entries),
//     matching GopFramebuffer NativeLegacyDisplay's 8192-page directPages limit.
//   - Tail L3 entries [count..8191] point to black_4k_pa, so stray fetches never fault.
#define DPU6_SLOT_COUNT             8u
#define DPU6_INTERNAL_SLOT_MASK     ((1u << DPU6_SLOT_COUNT) - 1u) // 0x00ffu (8 slots)
#define DPU6_SLOT_STRIDE_BYTES      0x02000000ULL  // 32 MiB stride per slot (8 x 32 MiB = 256 MiB)
#define DPU6_SLOT_L3_TABLES         16u            // 16 x 2 MiB = 32 MiB mapped per slot
#define DPU6_SLOT_L3_ENTRIES        512u           // 512 x 4 KiB per L3 table
#define DPU6_SLOT_MAX_PAGES         (DPU6_SLOT_L3_TABLES * DPU6_SLOT_L3_ENTRIES) // 8192
#define DPU6_SMMU_L2_SLOT_GIGABYTE  3u             // 0xc0000000..0xffffffff sits in L2[3]
#define DPU6_SMMU_L2_SLOT_STRIDE    16u            // 32 MiB / 2 MiB blocks per slot stride
#define DPU6_SMMU_DESC_PAGE         3ULL           // Level-3 4 KiB page descriptor (bits[1:0]=11)
#define DPU6_SMMU_PAGE_ATTRS        DPU6_SMMU_BLK_ATTRS
#define DPU6_SMMU_OA_LIMIT          (1ULL << 36)   // SM8250 apps_smmu 36-bit output address width

// Total 4 KiB pages required for 1 L1 + 4 L2 + (8 * 16) L3 tables = 133 pages (532 KiB).
static inline uint32_t dpu6_smmu_pool_pages(void) {
    return 1u + DPU6_SMMU_L2_TABLES + (DPU6_SLOT_COUNT * DPU6_SLOT_L3_TABLES);
}

// Base 32-bit IOVA for direct-scanout slot `slot` (0..7), or 0 if out of range.
static inline uint32_t dpu6_smmu_slot_iova(unsigned slot) {
    if (slot >= DPU6_SLOT_COUNT) return 0u;
    return (uint32_t)(DPU6_VA_SLOT_WINDOW_LO + (uint64_t)slot * DPU6_SLOT_STRIDE_BYTES);
}

// Wire the 16 L2 entries for `slot` (0..7) in l2[3][slot*16 .. slot*16+15] to L3 tables.
// Returns 0 on success, -22 (-EINVAL) on bad slot or unaligned/out-of-range L3 table PAs.
static inline int dpu6_smmu_wire_slot_l2(
    uint64_t l2[DPU6_SMMU_L2_TABLES][DPU6_SMMU_BLOCKS_PER_L2],
    unsigned slot,
    const uint64_t l3_phys[DPU6_SLOT_L3_TABLES]) {
    if (!l2 || !l3_phys || slot >= DPU6_SLOT_COUNT) return -22;
    uint32_t base_idx = slot * DPU6_SMMU_L2_SLOT_STRIDE;
    for (uint32_t b = 0u; b < DPU6_SLOT_L3_TABLES; ++b) {
        uint64_t pa = l3_phys[b];
        if (pa == 0ULL || (pa & (DPU6_SMMU_PAGE_BYTES - 1ULL)) != 0ULL || pa >= DPU6_SMMU_OA_LIMIT) {
            return -22;
        }
        l2[DPU6_SMMU_L2_SLOT_GIGABYTE][base_idx + b] =
            (pa & DPU6_SMMU_OA_MASK_4K) | DPU6_SMMU_DESC_TABLE;
    }
    return 0;
}

// Populate all 8192 L3 4 KiB page descriptors for one direct-scanout slot.
// Maps `pages[0..count-1]` and fills tail `[count..8191]` with `black_4k_pa` so any
// prefetch beyond the surface end reads zeros instead of triggering an SMMU fault.
// Returns 0 on success, -22 (-EINVAL) if count/alignment/OA bounds are invalid.
static inline int dpu6_smmu_map_slot_l3(
    uint64_t l3_pages[DPU6_SLOT_MAX_PAGES],
    const uint64_t *pages,
    unsigned count,
    uint64_t black_4k_pa) {
    if (!l3_pages || !pages || count == 0u || count > DPU6_SLOT_MAX_PAGES) return -22;
    if (black_4k_pa == 0ULL || (black_4k_pa & (DPU6_SMMU_PAGE_BYTES - 1ULL)) != 0ULL ||
        black_4k_pa >= DPU6_SMMU_OA_LIMIT) {
        return -22;
    }
    for (unsigned i = 0u; i < count; ++i) {
        uint64_t pa = pages[i];
        if (pa == 0ULL || (pa & (DPU6_SMMU_PAGE_BYTES - 1ULL)) != 0ULL || pa >= DPU6_SMMU_OA_LIMIT) {
            return -22;
        }
    }
    for (unsigned i = 0u; i < count; ++i) {
        l3_pages[i] = (pages[i] & DPU6_SMMU_OA_MASK_4K) | DPU6_SMMU_PAGE_ATTRS | DPU6_SMMU_DESC_PAGE;
    }
    uint64_t black_desc = (black_4k_pa & DPU6_SMMU_OA_MASK_4K) | DPU6_SMMU_PAGE_ATTRS | DPU6_SMMU_DESC_PAGE;
    for (unsigned i = count; i < DPU6_SLOT_MAX_PAGES; ++i) {
        l3_pages[i] = black_desc;
    }
    return 0;
}

// Translate a 32-bit VA inside slot `slot`'s 32 MiB L3 window (returns 0 if out of range/invalid).
static inline uint64_t dpu6_smmu_translate_slot_4k(
    const uint64_t l3_pages[DPU6_SLOT_MAX_PAGES],
    unsigned slot,
    uint32_t va) {
    if (!l3_pages || slot >= DPU6_SLOT_COUNT) return 0ULL;
    uint32_t base = dpu6_smmu_slot_iova(slot);
    if (va < base) return 0ULL;
    uint32_t off = va - base;
    uint32_t page_idx = off >> 12;
    if (page_idx >= DPU6_SLOT_MAX_PAGES) return 0ULL;
    uint64_t desc = l3_pages[page_idx];
    if ((desc & 3ULL) != DPU6_SMMU_DESC_PAGE) return 0ULL;
    return (desc & DPU6_SMMU_OA_MASK_4K) | (uint64_t)(off & 0xfffu);
}

// Returns 1 when SM8250 DPU6_CTL0_FLUSH (0x01018) indicates all bits in `flush_mask` have latched.
static inline int dpu6_ctl_flush_latched_mask(uint32_t ctl_flush_reg, uint32_t flush_mask) {
    uint32_t mask = flush_mask ? flush_mask : DPU6_CTL_FLUSH_DUAL_VIG;
    return ((ctl_flush_reg & mask) == 0u) ? 1 : 0;
}

// Returns 1 when SM8250 DPU6_CTL0_FLUSH (0x01018) indicates both VIG0 and VIG1 have latched.
static inline int dpu6_ctl_flush_latched(uint32_t ctl_flush_reg) {
    return dpu6_ctl_flush_latched_mask(ctl_flush_reg, DPU6_CTL_FLUSH_DUAL_VIG);
}

// Returns 1 when a pending flip can defer MMIO polling until an armed hardware VSync IRQ advances.
static inline int dpu6_poll_defer_until_vsync_irq(unsigned flip_pending,
                                                  unsigned vsync_irq_armed,
                                                  uint32_t irq_now,
                                                  uint32_t irq_at_flip) {
    return (flip_pending != 0u && vsync_irq_armed != 0u && irq_now == irq_at_flip) ? 1 : 0;
}

// Clear a pending INTF1_VSYNC edge on arm unless a flip is in flight AND
// hardware frame counter has already advanced past fc_at_flip (genuine latch edge).
static inline int dpu6_vblank_should_clear_on_arm(unsigned flip_pending,
                                                  uint32_t fc_now,
                                                  uint32_t fc_at_flip) {
    if (flip_pending == 0u) return 1;
    return (fc_now == fc_at_flip) ? 1 : 0;
}

// Disarm one-shot flip INTF1_VSYNC immediately after latch when no consumer wants continuous vblank.
static inline int dpu6_should_disarm_vsync_after_latch(unsigned vblank_wanted,
                                                       unsigned flip_irq_armed) {
    return (vblank_wanted == 0u && flip_irq_armed != 0u) ? 1 : 0;
}

// ============================================================================
// 3. Strict UBWC 4.0 Surface Validation (Adreno 650 / SM8250)
// ============================================================================
#define DPU6_UBWC_VERSION           4u
#define DPU6_UBWC_HIGHEST_BANK_BIT  16u
#define DPU6_UBWC_SWIZZLE           6u
#define DPU6_UBWC_MACROTILE_MODE    1u
#define DPU6_UBWC_MAX_TOTAL_BYTES   (64u << 20)  // 64 MiB
#define DPU6_UBWC_PIXEL_OFF_ALIGN   4096u
#define DPU6_UBWC_PIXEL_PITCH_ALIGN 256u
#define DPU6_UBWC_FLAG_PITCH_ALIGN  64u

typedef struct dpu6_ubwc_info {
    uint8_t  active;
    uint8_t  ubwc_version;
    uint8_t  highest_bank_bit;
    uint8_t  ubwc_swizzle;
    uint8_t  macrotile_mode;
    uint32_t pixel_offset;
    uint32_t pixel_pitch;
    uint32_t flag_pitch;
    uint32_t total_bytes;
} dpu6_ubwc_info_t;

// Mirrors NativeLegacyDisplay::validUbwcCoverage() AND enforces A650 UBWC 4.0 geometry params.
static inline int dpu6_ubwc4_validate(const dpu6_ubwc_info_t *u, uint32_t w, uint32_t h) {
    if (!u || !u->active || w == 0u || h == 0u) return 0;
    if (u->ubwc_version != DPU6_UBWC_VERSION) return 0;
    if (u->highest_bank_bit != DPU6_UBWC_HIGHEST_BANK_BIT) return 0;
    if (u->ubwc_swizzle != DPU6_UBWC_SWIZZLE) return 0;
    if (u->macrotile_mode != DPU6_UBWC_MACROTILE_MODE) return 0;
    if (u->total_bytes > DPU6_UBWC_MAX_TOTAL_BYTES) return 0;
    if (u->pixel_offset < DPU6_UBWC_PIXEL_OFF_ALIGN || u->pixel_offset >= u->total_bytes) return 0;
    if ((u->pixel_offset & (DPU6_UBWC_PIXEL_OFF_ALIGN - 1u)) != 0u) return 0;
    if (u->pixel_pitch == 0u || u->pixel_pitch > DPU6_SSPP_MAX_STRIDE) return 0;
    if ((u->pixel_pitch & (DPU6_UBWC_PIXEL_PITCH_ALIGN - 1u)) != 0u) return 0;
    if (u->flag_pitch == 0u || u->flag_pitch > DPU6_SSPP_MAX_STRIDE) return 0;
    if ((u->flag_pitch & (DPU6_UBWC_FLAG_PITCH_ALIGN - 1u)) != 0u) return 0;
    if (w > u->pixel_pitch / 4u) return 0;
    if (h > (u->total_bytes - u->pixel_offset) / u->pixel_pitch) return 0;
    if ((w + 15u) / 16u > u->flag_pitch) return 0;
    if ((h + 3u) / 4u > u->pixel_offset / u->flag_pitch) return 0;
    return 1;
}

// Validates 32-bit SSPP address bounds (no wrap past 4 GiB) and 4 KiB page alignment for UBWC 4.0.
static inline int dpu6_ubwc4_validate_addr(const dpu6_ubwc_info_t *u, uint64_t fb_pa) {
    if (!u || !u->active || fb_pa == 0ULL) return 0;
    if ((fb_pa & (DPU6_UBWC_PIXEL_OFF_ALIGN - 1ULL)) != 0ULL) return 0;
    if (fb_pa > 0xffffffffULL) return 0;
    if ((uint64_t)u->total_bytes > (0xffffffffULL - fb_pa)) return 0;
    return 1;
}

// ============================================================================
// 4. 10-bit XR10 (`b3a8`/`w30r`/`l10r`) Validation & SSPP/INTF Format Selectors
// ============================================================================
// SM8250 DPU v6.0 SSPP_SRC_FORMAT (0x030) RGB bit encodings (matches Linux dpu_hw_catalog.c):
//   bits[1:0]  BPC_G, [3:2] BPC_B, [5:4] BPC_R, [7:6] BPC_A
//   bits[9:8]  alpha_en=1 (bit 8), [11:10] num_planes=0 (1 plane)
//   bits[14:12] fetch_planes=0 (packed), [18:16] bpp-1=3 (4 Bpp -> 3<<16)
#define DPU6_SSPP_FMT_BGRA8888      0x000237ffu  // 8bpc RGBA/BGRA, alpha_en, unpack_count=4 (bits[13:12]=3), 4 Bpp
#define DPU6_SSPP_FMT_ARGB2101010   0x000277ffu  // 10bpc RGB + 2bpc A (COLOR_8BIT=0xff, unpack_count=4, BIT(14) DX), 4 Bpp
// SSPP_SRC_UNPACK_PATTERN (0x034): C3<<24 | C2<<16 | C1<<8 | C0
// (C0=G(0), C1=B(1), C2=R(2), C3=A(3))
#define DPU6_SSPP_UNPACK_BGRA       0x03020001u
#define DPU6_SSPP_UNPACK_ARGB2101010 0x03020001u

static inline int dpu6_is_xr10_format(uint32_t fourcc) {
    return (fourcc == DPU6_FMT_XR10 ||
            fourcc == DPU6_FMT_XR10_W30R ||
            fourcc == DPU6_FMT_L10R) ? 1 : 0;
}

static inline int dpu6_validate_xr10_surface(uint32_t fourcc, uint32_t planes,
                                             uint32_t width, uint32_t height,
                                             uint32_t stride, uint64_t bytes) {
    if (!dpu6_is_xr10_format(fourcc)) return 0;
    if (planes > 1u) return 0;  // Single-plane packed 10-bit scanout only
    if (width == 0u || width > DPU6_PANEL_WIDTH || (width & 1u) != 0u) return 0;
    if (height == 0u || height > DPU6_PANEL_HEIGHT) return 0;
    if (stride < width * 4u || (stride & (DPU6_SSPP_ADDR_ALIGN - 1u)) != 0u ||
        stride > DPU6_SSPP_MAX_STRIDE) return 0;
    uint64_t needed = (uint64_t)stride * (uint64_t)(height - 1u) + (uint64_t)width * 4ULL;
    if (bytes < needed) return 0;
    return 1;
}

static inline uint32_t dpu6_select_intf_panel_format(int ten_bit) {
    return ten_bit ? DPU6_INTF_FMT_RGB101010_10BPC : DPU6_INTF_FMT_RGB888_8BPC;
}

static inline uint32_t dpu6_select_sspp_format(int ten_bit) {
    return ten_bit ? DPU6_SSPP_FMT_ARGB2101010 : DPU6_SSPP_FMT_BGRA8888;
}

static inline uint32_t dpu6_select_sspp_unpack(int ten_bit) {
    return ten_bit ? DPU6_SSPP_UNPACK_ARGB2101010 : DPU6_SSPP_UNPACK_BGRA;
}

// ============================================================================
// 5. Zero-SError Clock-Guarded Write Helpers
// ============================================================================
typedef struct dpu6_guard_state {
    uint8_t  clocks_safe;
    uint8_t  mdss_mapped;
    uint32_t writes_allowed;
    uint32_t writes_blocked;
} dpu6_guard_state_t;

typedef struct dpu6_mmio_ops {
    void (*wr32)(void *ctx, uint32_t off, uint32_t val);
    void *ctx;
    uint32_t (*rd32)(void *ctx, uint32_t off);
} dpu6_mmio_ops_t;

static inline int dpu6_guard_ready(const dpu6_guard_state_t *g) {
    return (g && g->clocks_safe && g->mdss_mapped) ? 1 : 0;
}

static inline int dpu6_guarded_rd32(dpu6_guard_state_t *g, const dpu6_mmio_ops_t *ops,
                                    uint32_t off, uint32_t *out) {
    if (!dpu6_guard_ready(g) || !ops || !ops->rd32 || !out) {
        return -13;  // -EACCES: clock gate closed, MDSS unmapped, or rd32 missing
    }
    if ((uint64_t)off + 4ULL > DPU6_DPU_SIZE) {
        return -22;  // -EINVAL: out-of-range DPU offset
    }
    *out = ops->rd32(ops->ctx, off);
    return 0;
}

static inline int dpu6_guarded_wr32(dpu6_guard_state_t *g, const dpu6_mmio_ops_t *ops,
                                    uint32_t off, uint32_t val) {
    if (!dpu6_guard_ready(g) || !ops || !ops->wr32) {
        if (g) g->writes_blocked++;
        return -13;  // -EACCES: clock gate closed or MDSS unmapped
    }
    if ((uint64_t)off + 4ULL > DPU6_DPU_SIZE) {
        g->writes_blocked++;
        return -22;  // -EINVAL: out-of-range DPU offset
    }
    ops->wr32(ops->ctx, off, val);
    g->writes_allowed++;
    return 0;
}

// Linear dual-pipe scanout flip (VIG0/VIG1 + CTL0_FLUSH=0x3 at 0x01018).
// Refuses UBWC surfaces on the linear path and refuses unguarded writes.
static inline int dpu6_present_linear(dpu6_guard_state_t *g, const dpu6_mmio_ops_t *ops,
                                      uint64_t iova, uint32_t width, uint32_t height,
                                      uint32_t stride, int is_ubwc) {
    if (!dpu6_guard_ready(g)) {
        if (g) g->writes_blocked++;
        return -13;
    }
    if (is_ubwc) return -22;  // Never scan out UBWC on linear register path
    if (iova == 0ULL || (iova & (DPU6_SSPP_ADDR_ALIGN - 1ULL)) != 0ULL) return -22;
    if (iova > 0xffffffffULL) return -75;  // -EOVERFLOW (> 32-bit SRC0_ADDR)
    if (width == 0u || width > DPU6_PANEL_WIDTH || (width & 1u) != 0u) return -22;
    if (height == 0u || height > DPU6_PANEL_HEIGHT) return -22;
    if (stride < width * 4u || (stride & (DPU6_SSPP_ADDR_ALIGN - 1u)) != 0u ||
        stride > DPU6_SSPP_MAX_STRIDE) return -22;

    uint32_t addr32 = (uint32_t)iova;
    int rc = dpu6_guarded_wr32(g, ops, DPU6_VIG0_OFF + DPU6_SSPP_DANGER_LUT, DPU6_LINEAR_DANGER_LUT);
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_VIG0_OFF + DPU6_SSPP_SAFE_LUT, DPU6_LINEAR_SAFE_LUT);
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_VIG0_OFF + DPU6_SSPP_SRC_YSTRIDE0, stride);
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_VIG0_OFF + DPU6_SSPP_SRC0_ADDR, addr32);
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_VIG1_OFF + DPU6_SSPP_DANGER_LUT, DPU6_LINEAR_DANGER_LUT);
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_VIG1_OFF + DPU6_SSPP_SAFE_LUT, DPU6_LINEAR_SAFE_LUT);
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_VIG1_OFF + DPU6_SSPP_SRC_YSTRIDE0, stride);
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_VIG1_OFF + DPU6_SSPP_SRC0_ADDR, addr32);
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_CTL0_FLUSH, DPU6_CTL_FLUSH_DUAL_VIG);
    return rc;
}

// Complete SM8250 DPU v6.0 UBWC 4.0 dual-pipe scanout presenter (Linux dpu_hw_sspp.c:219-345).
// When already_ubwc != 0, takes the minimal fast-flip path (stride + addr + CTL0_FLUSH only)
// to avoid redundant per-frame RMW churn on mode/QoS/unpack registers at 120 Hz.
static inline int dpu6_present_ubwc4_ex(dpu6_guard_state_t *g, const dpu6_mmio_ops_t *ops,
                                        uint64_t fb_pa, uint32_t width, uint32_t height,
                                        const dpu6_ubwc_info_t *u, int already_ubwc,
                                        int has_unpack, uint32_t unpack0, uint32_t unpack1) {
    if (!dpu6_guard_ready(g)) {
        if (g) g->writes_blocked++;
        return -13;
    }
    if (!ops || !ops->wr32 || (!already_ubwc && !ops->rd32)) return -22;
    if (!dpu6_ubwc4_validate(u, width, height)) return -22;
    if (!dpu6_ubwc4_validate_addr(u, fb_pa)) return -75;

    uint64_t pixel_pa = fb_pa + (uint64_t)u->pixel_offset;
    uint32_t fetch_cfg = DPU6_FETCH_CONFIG_HBB(u->highest_bank_bit);
    const uint32_t pipes[2] = { DPU6_VIG0_OFF, DPU6_VIG1_OFF };
    const uint32_t unpacks[2] = { unpack0, unpack1 };
    int rc = 0;
    for (int p = 0; p < 2 && rc == 0; ++p) {
        if (!already_ubwc) {
            uint32_t fmt = 0u, op = 0u;
            rc = dpu6_guarded_rd32(g, ops, pipes[p] + DPU6_SSPP_SRC_FORMAT, &fmt);
            if (rc == 0) rc = dpu6_guarded_rd32(g, ops, pipes[p] + DPU6_SSPP_SRC_OP_MODE, &op);
            if (rc == 0 && has_unpack) {
                rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_SRC_UNPACK_PATTERN, unpacks[p]);
            }
            if (rc == 0) {
                fmt = (fmt & ~DPU6_SRC_FMT_FETCH_MASK) | DPU6_SRC_FMT_FETCH_UBWC;
                op |= (DPU6_OP_BWC_EN | DPU6_OP_PE_OVERRIDE);
                rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_SRC_FORMAT, fmt);
            }
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_SRC_OP_MODE, op);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_DANGER_LUT, DPU6_UBWC_DANGER_LUT);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_SAFE_LUT, DPU6_UBWC_SAFE_LUT);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_FETCH_CONFIG, fetch_cfg);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_UBWC_STATIC_CTRL, DPU6_UBWC4_RGB_STATIC_CTRL);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_CDP_CNTL, DPU6_CDP_UBWC4_EN);
        }
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_SRC_YSTRIDE0, u->pixel_pitch);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_SRC_YSTRIDE1, u->flag_pitch);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_SRC0_ADDR, (uint32_t)pixel_pa);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_SRC2_ADDR, (uint32_t)fb_pa);
    }
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_CTL0_FLUSH, DPU6_CTL_FLUSH_DUAL_VIG);
    return rc;
}

static inline int dpu6_present_ubwc4(dpu6_guard_state_t *g, const dpu6_mmio_ops_t *ops,
                                     uint64_t fb_pa, uint32_t width, uint32_t height,
                                     const dpu6_ubwc_info_t *u) {
    return dpu6_present_ubwc4_ex(g, ops, fb_pa, width, height, u, 0, 0, 0u, 0u);
}

// Fully clears UBWC 4.0 state on both VIG pipes when transitioning back to linear scanout.
static inline int dpu6_clear_ubwc_ctrl(dpu6_guard_state_t *g, const dpu6_mmio_ops_t *ops) {
    if (!dpu6_guard_ready(g)) {
        if (g) g->writes_blocked++;
        return -13;
    }
    const uint32_t pipes[2] = { DPU6_VIG0_OFF, DPU6_VIG1_OFF };
    int rc = 0;
    for (int p = 0; p < 2 && rc == 0; ++p) {
        rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_UBWC_STATIC_CTRL, 0u);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_CDP_CNTL, 0u);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_FETCH_CONFIG, DPU6_FETCH_CONFIG_RESET);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_SRC_YSTRIDE1, 0u);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_SRC2_ADDR, 0u);
        if (rc == 0 && ops && ops->rd32) {
            uint32_t op = 0u, fmt = 0u;
            rc = dpu6_guarded_rd32(g, ops, pipes[p] + DPU6_SSPP_SRC_OP_MODE, &op);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_SRC_OP_MODE, op & ~(DPU6_OP_BWC_EN | DPU6_OP_PE_OVERRIDE));
            if (rc == 0) rc = dpu6_guarded_rd32(g, ops, pipes[p] + DPU6_SSPP_SRC_FORMAT, &fmt);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, pipes[p] + DPU6_SSPP_SRC_FORMAT, fmt & ~DPU6_SRC_FMT_FETCH_MASK);
        }
    }
    return rc;
}

// Swaps C1 (Blue=1) and C2 (Red=2) in SSPP_SRC_UNPACK_PATTERN (0x034) so Adreno GPU
// UBWC 4.0 WZYX (RGBA byte order) displays with accurate colors on BGRA8 scanout pipes.
static inline uint32_t dpu6_swap_rb_unpack(uint32_t pat) {
    uint32_t out = 0u;
    for (unsigned i = 0u; i < 4u; ++i) {
        uint32_t c = (pat >> (i * 8u)) & 0xffu;
        if (c == 1u) c = 2u;
        else if (c == 2u) c = 1u;
        out |= (c << (i * 8u));
    }
    return out;
}

#ifdef __cplusplus
}
#endif

#endif  // PIPA_DPU6_BACKEND_BOARD_H
