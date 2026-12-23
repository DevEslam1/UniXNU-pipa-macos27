// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "UfsWriteBoosterBoard.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    uint8_t desc[UFS_DEV_DESC_MIN_LEN];
    memset(desc, 0, sizeof(desc));

    // UFS 3.1 (0x0310), WriteBooster feature bit 8 set, shared buffer with 16 alloc units.
    desc[UFS_DEV_DESC_SPEC_VER_OFF + 0] = 0x03;
    desc[UFS_DEV_DESC_SPEC_VER_OFF + 1] = 0x10;
    desc[UFS_DEV_DESC_EXT_UFS_FEAT_OFF + 2] = 0x01;  // bit 8
    desc[UFS_DEV_DESC_WB_PRESERVE_US_OFF] = 0x01;
    desc[UFS_DEV_DESC_WB_BUF_TYPE_OFF] = UFS_WB_BUF_TYPE_SHARED;
    desc[UFS_DEV_DESC_WB_SHARED_AU_OFF + 3] = 16u;

    struct ufs_wb_caps caps = {0};
    assert(ufs_wb_parse_dev_desc(desc, sizeof(desc), &caps) == 0);
    assert(caps.supported == 1 && caps.shared_alloc_units == 16u);

    struct ufs_wb_policy pol = {0};
    ufs_wb_select_policy(&caps, 1, 0x02u, &pol);
    assert(pol.enable_wb == 1 && pol.enable_flush == 1 && pol.enable_hibern8_flush == 1);

    // Boot-arg opt-out (ufs-wb=0) disables WriteBooster cleanly.
    ufs_wb_select_policy(&caps, 0, 0x02u, &pol);
    assert(pol.enable_wb == 0 && pol.enable_flush == 0);

    // Lifetime wear >= 90% (0x0A) disables WriteBooster to protect flash endurance.
    ufs_wb_select_policy(&caps, 1, 0x0Au, &pol);
    assert(pol.enable_wb == 0);

    // Shared buffer with 0 alloc units is treated as unsupported.
    desc[UFS_DEV_DESC_WB_SHARED_AU_OFF + 3] = 0u;
    assert(ufs_wb_parse_dev_desc(desc, sizeof(desc), &caps) == 0);
    assert(caps.supported == 0);

    // 0215: HW auto-hibern8 + SW clk-gating collision sets BROKEN_AUTO_HIBERN8 quirk.
    assert((ufs_qcom_apply_hibern8_quirks(UFS_CAP_HIBERN8_WITH_CLK_GATING, 0u) & UFS_QUIRK_BROKEN_AUTO_HIBERN8) != 0u);
    assert((ufs_qcom_apply_hibern8_quirks(0u, 0u) & UFS_QUIRK_BROKEN_AUTO_HIBERN8) == 0u);

    // 0214: Host reset error exit balances IRQ disable depth when reenable_intr is set.
    assert(ufs_qcom_reset_exit_irq(1, 1) == 0);
    assert(ufs_qcom_reset_exit_irq(0, 1) == 1);
    assert(ufs_qcom_reset_exit_irq(1, 0) == 0);

    // Multi-slot Queue Depth (QD=32) tag allocator, doorbell bitmask, and completion reclaim.
    struct ufs_qd_pool qd;
    ufs_qd_init(&qd, UFS_PIPA_MAX_QD);
    assert(qd.max_qd == 32u && ufs_qd_in_flight(&qd) == 0u);
    for (int i = 0; i < 32; ++i) {
        int tag = ufs_qd_alloc_tag(&qd);
        assert(tag == i);
        assert(ufs_qd_doorbell_bit(tag) == (1u << (uint32_t)tag));
    }
    assert(ufs_qd_in_flight(&qd) == 32u && qd.peak_in_flight == 32u);
    assert(ufs_qd_alloc_tag(&qd) == -1);  // Full queue rejects overflow.
    assert(ufs_qd_free_tag(&qd, 5) == 0);
    assert(ufs_qd_free_tag(&qd, 5) == -1);  // Double-free rejected.
    assert(ufs_qd_alloc_tag(&qd) == 5);     // Lowest free tag reused.
    // Reclaim tags 0, 1, 2 via hardware doorbell clearing bits 0..2.
    uint32_t done = ufs_qd_complete_mask(&qd, 0xFFFFFFF8u);
    assert(done == 0x07u && ufs_qd_in_flight(&qd) == 29u);
    assert(ufs_qd_doorbell_bit(-1) == 0u && ufs_qd_doorbell_bit(32) == 0u);

    // Sub-32 queue depth clamp test.
    ufs_qd_init(&qd, 4u);
    assert(ufs_qd_alloc_tag(&qd) == 0);
    assert(ufs_qd_alloc_tag(&qd) == 1);
    assert(ufs_qd_alloc_tag(&qd) == 2);
    assert(ufs_qd_alloc_tag(&qd) == 3);
    assert(ufs_qd_alloc_tag(&qd) == -1);

    // SCSI UNMAP (0x42) CDB & parameter list builder.
    const struct ufs_unmap_range ranges[2] = {
        { 0x0000000100002000ULL, 64u },
        { 0x0000000000008000ULL, 128u },
    };
    uint8_t param[UFS_SCSI_UNMAP_HDR_LEN + 2u * UFS_SCSI_UNMAP_DESC_LEN];
    int plen = ufs_build_unmap_param_list(ranges, 2u, param, sizeof(param));
    assert(plen == 40);
    assert(ufs_wb_be16(param + 0) == 38u);  // UNMAP DATA LENGTH = 40 - 2
    assert(ufs_wb_be16(param + 2) == 32u);  // BLOCK DESC DATA LENGTH = 2 * 16
    assert(ufs_wb_be32(param + 8) == 0x00000001u && ufs_wb_be32(param + 12) == 0x00002000u);
    assert(ufs_wb_be32(param + 16) == 64u);
    assert(ufs_wb_be32(param + 24) == 0u && ufs_wb_be32(param + 28) == 0x00008000u);
    assert(ufs_wb_be32(param + 32) == 128u);

    uint8_t cdb[UFS_SCSI_UNMAP_CDB_LEN];
    assert(ufs_build_unmap_cdb(cdb, (uint16_t)plen, 1) == 0);
    assert(cdb[0] == 0x42u && cdb[1] == 0x01u && ufs_wb_be16(cdb + 7) == 40u);
    assert(ufs_build_unmap_param_list(ranges, 2u, param, 10u) == -1);  // Buffer too small.
    const struct ufs_unmap_range zero_rng = { 0x100u, 0u };
    assert(ufs_build_unmap_param_list(&zero_rng, 1u, param, sizeof(param)) == -1);

    puts("PASS: UfsWriteBoosterTests");
    return 0;
}
