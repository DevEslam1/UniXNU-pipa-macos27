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

// Multi-slot Queue Depth (UFS 3.1 UTRD supports up to 32 outstanding commands).
#define UFS_PIPA_MAX_QD                     32u

struct ufs_qd_pool {
    uint32_t in_flight_mask;  // bit i = 1 while tag i is allocated
    uint32_t max_qd;          // active queue depth (1..UFS_PIPA_MAX_QD)
    uint32_t peak_in_flight;  // high-water mark for telemetry
};

static inline void ufs_qd_init(struct ufs_qd_pool *pool, uint32_t max_qd) {
    if (!pool) return;
    pool->in_flight_mask = 0u;
    pool->peak_in_flight = 0u;
    if (max_qd == 0u || max_qd > UFS_PIPA_MAX_QD) {
        pool->max_qd = UFS_PIPA_MAX_QD;
    } else {
        pool->max_qd = max_qd;
    }
}

static inline uint32_t ufs_qd_in_flight(const struct ufs_qd_pool *pool) {
    if (!pool) return 0u;
    return (uint32_t)__builtin_popcount(pool->in_flight_mask);
}

static inline uint32_t ufs_qd_doorbell_bit(int tag) {
    if (tag < 0 || (uint32_t)tag >= UFS_PIPA_MAX_QD) return 0u;
    return 1u << (uint32_t)tag;
}

// Allocate the lowest free UTRD tag in [0, max_qd). Returns tag or -1 if full.
static inline int ufs_qd_alloc_tag(struct ufs_qd_pool *pool) {
    if (!pool || pool->max_qd == 0u) return -1;
    uint32_t valid_mask = (pool->max_qd >= 32u) ? 0xFFFFFFFFu : ((1u << pool->max_qd) - 1u);
    uint32_t free_mask = (~pool->in_flight_mask) & valid_mask;
    if (free_mask == 0u) return -1;
    int tag = __builtin_ctz(free_mask);
    pool->in_flight_mask |= (1u << (uint32_t)tag);
    uint32_t depth = ufs_qd_in_flight(pool);
    if (depth > pool->peak_in_flight) pool->peak_in_flight = depth;
    return tag;
}

// Free a single UTRD tag. Returns 0 on success, -1 if tag was invalid or not in flight.
static inline int ufs_qd_free_tag(struct ufs_qd_pool *pool, int tag) {
    if (!pool || tag < 0 || (uint32_t)tag >= pool->max_qd) return -1;
    uint32_t bit = 1u << (uint32_t)tag;
    if ((pool->in_flight_mask & bit) == 0u) return -1;
    pool->in_flight_mask &= ~bit;
    return 0;
}

// Reclaim all completed tags indicated by cleared bits in hardware UTRDBR.
// Returns bitmask of tags that transitioned from in-flight to completed.
static inline uint32_t ufs_qd_complete_mask(struct ufs_qd_pool *pool, uint32_t hw_doorbell) {
    if (!pool) return 0u;
    uint32_t done = pool->in_flight_mask & ~hw_doorbell;
    pool->in_flight_mask &= hw_doorbell;
    return done;
}

// SCSI UNMAP (opcode 0x42, SBC-4 Section 5.31) / TRIM parameter list builder.
#define UFS_SCSI_OP_UNMAP                   0x42u
#define UFS_SCSI_UNMAP_CDB_LEN              10u
#define UFS_SCSI_UNMAP_HDR_LEN              8u
#define UFS_SCSI_UNMAP_DESC_LEN             16u

struct ufs_unmap_range {
    uint64_t lba;
    uint32_t num_blocks;
};

static inline void ufs_wb_put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}

static inline void ufs_wb_put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v & 0xFFu);
}

static inline void ufs_wb_put_be64(uint8_t *p, uint64_t v) {
    ufs_wb_put_be32(p, (uint32_t)(v >> 32));
    ufs_wb_put_be32(p + 4, (uint32_t)(v & 0xFFFFFFFFu));
}

// Build a 10-byte SCSI UNMAP CDB. Returns 0 on success, -1 on invalid args.
static inline int ufs_build_unmap_cdb(uint8_t cdb[UFS_SCSI_UNMAP_CDB_LEN],
                                      uint16_t param_list_len,
                                      int anchor) {
    if (!cdb || param_list_len < UFS_SCSI_UNMAP_HDR_LEN) return -1;
    for (size_t i = 0; i < UFS_SCSI_UNMAP_CDB_LEN; ++i) cdb[i] = 0u;
    cdb[0] = UFS_SCSI_OP_UNMAP;
    cdb[1] = anchor ? 0x01u : 0x00u;
    ufs_wb_put_be16(cdb + 7, param_list_len);
    return 0;
}

// Build a SCSI UNMAP parameter list (8-byte header + N * 16-byte block descriptors).
// Returns total parameter list byte length on success, or -1 on error/overflow.
static inline int ufs_build_unmap_param_list(const struct ufs_unmap_range *ranges,
                                             size_t count,
                                             uint8_t *buf,
                                             size_t buf_len) {
    if (!buf || (count > 0u && !ranges)) return -1;
    if (count > (size_t)((0xFFFFu - UFS_SCSI_UNMAP_HDR_LEN) / UFS_SCSI_UNMAP_DESC_LEN)) return -1;
    size_t desc_bytes = count * UFS_SCSI_UNMAP_DESC_LEN;
    size_t total_len = UFS_SCSI_UNMAP_HDR_LEN + desc_bytes;
    if (buf_len < total_len) return -1;

    // Header: UNMAP DATA LENGTH = total_len - 2; UNMAP BLOCK DESCRIPTOR DATA LENGTH = desc_bytes.
    ufs_wb_put_be16(buf + 0, (uint16_t)(total_len - 2u));
    ufs_wb_put_be16(buf + 2, (uint16_t)desc_bytes);
    ufs_wb_put_be32(buf + 4, 0u);

    for (size_t i = 0; i < count; ++i) {
        if (ranges[i].num_blocks == 0u) return -1;
        uint8_t *d = buf + UFS_SCSI_UNMAP_HDR_LEN + i * UFS_SCSI_UNMAP_DESC_LEN;
        ufs_wb_put_be64(d + 0, ranges[i].lba);
        ufs_wb_put_be32(d + 8, ranges[i].num_blocks);
        ufs_wb_put_be32(d + 12, 0u);
    }
    return (int)total_len;
}

#ifdef __cplusplus
}
#endif

#endif  // PIPA_UFS_WRITEBOOSTER_BOARD_H
