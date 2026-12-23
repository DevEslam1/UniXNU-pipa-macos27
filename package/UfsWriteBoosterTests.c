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

    puts("PASS: UfsWriteBoosterTests");
    return 0;
}
