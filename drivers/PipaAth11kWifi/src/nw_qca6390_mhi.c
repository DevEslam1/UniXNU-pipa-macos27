// SPDX-License-Identifier: BSD-2-Clause-Patent
// QCA6390 hw2.0 MHI controller adapter for UniXNU/PipaAth11kWifi, patterned on UniXNU/Ath12kWifi src/nw_mhi.c
// and Linux v6.12 drivers/net/wireless/ath/ath11k/mhi.c (lines 24-87).
// Key QCA6390 differences vs WCN7850:
//   - Channel 21 (IPCR RX) sets auto_queue = true (ath11k/mhi.c:51)
//   - RDDM dump size = 0x420000 (ath11k/mhi.c:21, vendor_boot_00.dts:5176)
//   - Secondary boot image amss.bin loaded via BHI/BHIe (fbc_download = true, 512 KiB SBL/segment)
//   - Separate m3.bin image loaded by QMI stage via lx_plat->fw_get("m3.bin", ...)
#include "lx_os.h"
#include "linux/mhi.h"
#include "nw_mhi.h"
#include "pipa_ath11k_abi.h"

static const struct mhi_channel_config qca6390_mhi_channels[] = {
    {
        .num = PIPA_QCA6390_MHI_CH_TX,
        .name = "IPCR",
        .num_elements = 64,
        .event_ring = PIPA_QCA6390_MHI_ER_DATA,
        .dir = DMA_TO_DEVICE,
        .ee_mask = 0x4,
        .doorbell = MHI_DB_BRST_DISABLE,
        .auto_queue = false,
    },
    {
        .num = PIPA_QCA6390_MHI_CH_RX,
        .name = "IPCR",
        .num_elements = 64,
        .event_ring = PIPA_QCA6390_MHI_ER_DATA,
        .dir = DMA_FROM_DEVICE,
        .ee_mask = 0x4,
        .doorbell = MHI_DB_BRST_DISABLE,
        .auto_queue = true,
    },
};

static struct mhi_event_config qca6390_mhi_events[] = {
    {
        .num_elements = 32,
        .irq_moderation_ms = 0,
        .irq = 1,
        .mode = MHI_DB_BRST_DISABLE,
        .data_type = MHI_ER_CTRL,
    },
    {
        .num_elements = 256,
        .irq_moderation_ms = 1,
        .irq = 2,
        .mode = MHI_DB_BRST_DISABLE,
        .priority = 1,
    },
};

static const struct mhi_controller_config qca6390_mhi_config = {
    .max_channels = 128,
    .timeout_ms = PIPA_QCA6390_MHI_TIMEOUT_MS,
    .buf_len = PIPA_QCA6390_MHI_BUF_LEN,
    .num_channels = ARRAY_SIZE(qca6390_mhi_channels),
    .ch_cfg = qca6390_mhi_channels,
    .num_events = ARRAY_SIZE(qca6390_mhi_events),
    .event_cfg = qca6390_mhi_events,
};

static int qca6390_op_runtime_get(struct mhi_controller *c) { (void)c; return 0; }
static void qca6390_op_runtime_put(struct mhi_controller *c) { (void)c; }

static void qca6390_op_status_cb(struct mhi_controller *c, enum mhi_callback cb) {
    struct nw_mhi *n = dev_get_drvdata(c->cntrl_dev);
    if (!n) return;
    n->last_cb = cb;
    if (cb == MHI_CB_EE_MISSION_MODE) n->mission = 1;
    if (cb == MHI_CB_SYS_ERROR || cb == MHI_CB_FATAL_ERROR || cb == MHI_CB_EE_RDDM) n->failed = 1;
}

static int qca6390_op_read_reg(struct mhi_controller *c, void __iomem *a, u32 *out) {
    (void)c;
    *out = readl(a);
    return 0;
}

static void qca6390_op_write_reg(struct mhi_controller *c, void __iomem *a, u32 v) {
    (void)c;
    writel(v, a);
}

int nw_mhi_register(struct nw_mhi *n, void *bar, size_t bar_len, u32 msi_base, u64 dma_limit,
                    const u8 *amss, size_t amss_len) {
    struct mhi_controller *c = mhi_alloc_controller();
    if (!c) return -ENOMEM;

    memset(&n->dev, 0, sizeof n->dev);
    device_initialize(&n->dev);
    n->dev.name = "qca6390";
    n->dev.drvdata = n;
    n->dev.dma_mask = dma_limit;
    n->c = c;

    c->cntrl_dev = &n->dev;
    c->regs = bar;
    c->reg_len = bar_len;
    c->fw_data = amss;
    c->fw_sz = amss_len;
    c->rddm_size = PIPA_QCA6390_RDDM_DUMP_SIZE;
    c->nr_irqs = qca6390_mhi_config.num_events + 1;
    c->irq = lx_alloc(sizeof(int) * c->nr_irqs, 1);
    if (!c->irq) {
        mhi_free_controller(c);
        n->c = 0;
        return -ENOMEM;
    }
    for (u32 i = 0; i < c->nr_irqs; ++i) c->irq[i] = (int)(msi_base + i);

    c->iova_start = 0;
    c->iova_stop = dma_limit;
    c->sbl_size = PIPA_QCA6390_MHI_SBL_SIZE;
    c->seg_len = PIPA_QCA6390_MHI_SEG_LEN;
    c->fbc_download = true;
    c->runtime_get = qca6390_op_runtime_get;
    c->runtime_put = qca6390_op_runtime_put;
    c->status_cb = qca6390_op_status_cb;
    c->read_reg = qca6390_op_read_reg;
    c->write_reg = qca6390_op_write_reg;

    int r = mhi_register_controller(c, &qca6390_mhi_config);
    if (r) {
        lx_free(c->irq);
        mhi_free_controller(c);
        n->c = 0;
    }
    return r;
}

int nw_mhi_power_up(struct nw_mhi *n) {
    int r = mhi_prepare_for_power_up(n->c);
    if (r) return r;
    return mhi_sync_power_up(n->c);
}

void nw_mhi_power_down(struct nw_mhi *n) {
    if (n->c) mhi_power_down(n->c, false);
}

void nw_mhi_unregister(struct nw_mhi *n) {
    if (!n->c) return;
    mhi_unregister_controller(n->c);
    lx_free(n->c->irq);
    mhi_free_controller(n->c);
    n->c = 0;
}

#ifndef NW_BOOT_SETTLE_MS
#define NW_BOOT_SETTLE_MS 200
#endif

int mhi_init_mmio(struct mhi_controller *mhi_cntrl);

void nw_mhi_pre_load(struct mhi_controller *c) {
    static int done;
    if (done) return;
    done = 1;
    lx_delay_ms(NW_BOOT_SETTLE_MS);
    int r = mhi_init_mmio(c);
    lx_log(6, "qca6390 mhi: contexts programmed before BHI load: %d", r);
}
