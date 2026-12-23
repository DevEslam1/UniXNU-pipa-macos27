// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C11 JESD220E UFS 3.1 WriteBooster capability parser and runtime policy for Xiaomi Pad 6
// (pipa, SM8250-AC `ufshc@1d84000`); host-tested by UfsWriteBoosterTests.c.
//
// References:
//   - JEDEC JESD220E (UFS 3.1) Section 14.1.6.2 (Device Descriptor) & 14.1.6.4 (Geometry Descriptor)
//   - Linux mainline drivers/ufs/core/ufshcd.c (`ufshcd_wb_probe`, `ufshcd_wb_toggle`)
#ifndef PIPA_UFS_WRITEBOOSTER_BOARD_H
#define PIPA_UFS_WRITEBOOSTER_BOARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// UFS 3.1 Query Flag IDNs for WriteBooster (JESD220E Table 14-14).
#define UFS_FLAG_WB_EN                      0x0Eu  // fWriteBoosterEn
#define UFS_FLAG_WB_BUF_FLUSH_EN            0x0Fu  // fWriteBoosterBufferFlushEn
#define UFS_FLAG_WB_BUF_FLUSH_HIBERN8       0x10u  // fWriteBoosterBufferFlushDuringHibernate

// UFS 3.1 Query Attribute IDNs for WriteBooster (JESD220E Table 14-16).
#define UFS_ATTR_WB_FLUSH_STATUS            0x1Cu  // bWriteBoosterBufferFlushStatus
#define UFS_ATTR_WB_AVAIL_BUF_SIZE          0x1Du  // bAvailableWriteBoosterBufferSize (0x00..0x0A = 0..100%)
#define UFS_ATTR_WB_LIFETIME_EST            0x1Eu  // bWriteBoosterBufferLifeTimeEst (0x01..0x0B)
#define UFS_ATTR_WB_CUR_BUF_SIZE            0x1Fu  // dCurrentWriteBoosterBufferSize

// Device Descriptor offsets (JESD220E).
#define UFS_DEV_DESC_MIN_LEN                0x59u
#define UFS_DEV_DESC_SPEC_VER_OFF           0x10u  // wSpecVersion (big-endian, >= 0x0310 for UFS 3.1)
#define UFS_DEV_DESC_EXT_UFS_FEAT_OFF       0x4Fu  // dExtendedUFSFeaturesSupport (BE u32, bit 8 = WB)
#define UFS_DEV_DESC_WB_PRESERVE_US_OFF     0x53u  // bWriteBoosterBufferPreserveUserSpaceEn
#define UFS_DEV_DESC_WB_BUF_TYPE_OFF        0x54u  // bWriteBoosterBufferType (0=LU dedicated, 1=shared)
#define UFS_DEV_DESC_WB_SHARED_AU_OFF       0x55u  // dNumSharedWriteBoosterBufferAllocUnits (BE u32)

#define UFS_EXT_FEAT_WRITEBOOSTER_BIT       (1u << 8)
#define UFS_WB_BUF_TYPE_LU_DEDICATED        0x00u
#define UFS_WB_BUF_TYPE_SHARED              0x01u
#define UFS_WB_LIFETIME_WARN_PCT            0x0Au  // 90-100% worn -> disable WB to protect flash endurance

struct ufs_wb_caps {
    uint16_t spec_version;
    uint32_t ext_features;
    uint8_t preserve_user_space;
    uint8_t buf_type;
    uint32_t shared_alloc_units;
    int supported;
};

struct ufs_wb_policy {
    int enable_wb;
    int enable_flush;
    int enable_hibern8_flush;
};

static inline uint16_t ufs_wb_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline uint32_t ufs_wb_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

// Parse JESD220E Device Descriptor to verify WriteBooster support on pipa's UFS 3.1 flash.
static inline int ufs_wb_parse_dev_desc(const uint8_t *desc, size_t len, struct ufs_wb_caps *out) {
    if (!desc || !out || len < UFS_DEV_DESC_MIN_LEN) return -1;
    out->spec_version = ufs_wb_be16(desc + UFS_DEV_DESC_SPEC_VER_OFF);
    out->ext_features = ufs_wb_be32(desc + UFS_DEV_DESC_EXT_UFS_FEAT_OFF);
    out->preserve_user_space = desc[UFS_DEV_DESC_WB_PRESERVE_US_OFF];
    out->buf_type = desc[UFS_DEV_DESC_WB_BUF_TYPE_OFF];
    out->shared_alloc_units = ufs_wb_be32(desc + UFS_DEV_DESC_WB_SHARED_AU_OFF);
    out->supported = (out->spec_version >= 0x0310u &&
                      (out->ext_features & UFS_EXT_FEAT_WRITEBOOSTER_BIT) != 0u &&
                      (out->buf_type == UFS_WB_BUF_TYPE_SHARED ? out->shared_alloc_units > 0u : 1))
                         ? 1
                         : 0;
    return 0;
}

// Decide safe runtime WriteBooster flags based on hardware capability, boot-arg opt-out (`ufs-wb=0`),
// and flash lifetime health (`bWriteBoosterBufferLifeTimeEst`).
static inline void ufs_wb_select_policy(const struct ufs_wb_caps *caps,
                                        int boot_arg_enable,
                                        uint8_t lifetime_est,
                                        struct ufs_wb_policy *out) {
    if (!out) return;
    out->enable_wb = 0;
    out->enable_flush = 0;
    out->enable_hibern8_flush = 0;
    if (!caps || !caps->supported || !boot_arg_enable) return;
    if (lifetime_est >= UFS_WB_LIFETIME_WARN_PCT) return;  // Preserve flash endurance if >=90% worn.
    out->enable_wb = 1;
    out->enable_flush = 1;
    out->enable_hibern8_flush = 1;
}

// 0215-scsi-ufs-qcom-auto-hibern8-clk-gating-collision.patch:
// When HW auto-hibern8 and SW clock-gating are both enabled, disable auto-hibern8 to prevent collision.
#define UFS_CAP_HIBERN8_WITH_CLK_GATING     (1u << 1)
#define UFS_QUIRK_BROKEN_AUTO_HIBERN8       (1u << 10)

static inline uint32_t ufs_qcom_apply_hibern8_quirks(uint32_t caps, uint32_t quirks) {
    if ((caps & UFS_CAP_HIBERN8_WITH_CLK_GATING) != 0u) {
        quirks |= UFS_QUIRK_BROKEN_AUTO_HIBERN8;
    }
    return quirks;
}

// 0214-scsi-ufs-qcom-balance-irq-on-host-reset-error.patch:
// On host reset error exit, re-enable IRQ if it was disabled for the reset sequence.
static inline int ufs_qcom_reset_exit_irq(int reenable_intr, int irq_disabled_depth) {
    if (reenable_intr && irq_disabled_depth > 0) {
        return irq_disabled_depth - 1;
    }
    return irq_disabled_depth;
}

#ifdef __cplusplus
}
#endif

#endif  // PIPA_UFS_WRITEBOOSTER_BOARD_H
