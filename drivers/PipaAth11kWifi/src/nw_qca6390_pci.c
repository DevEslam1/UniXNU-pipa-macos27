// SPDX-License-Identifier: BSD-2-Clause-Patent
// PCI endpoint shim binding Linux ath11k_pci (QCA6390 hw2.0, 0x17cb:0x1101) to UniXNU/PipaWifiPcie's struct nw_board
// callbacks, patterned directly on UniXNU/Ath12kWifi src/nw_pci.c.
#include "lx_pci.h"
#include "lx_plat.h"
#include "nw_board.h"
#include "pipa_ath11k_abi.h"

const struct nw_board *nw_board;
struct atomic_notifier_head lx_panic_list;

static struct pci_driver *g_drv;
static struct pci_dev g_dev;
static struct msi_desc g_msi[32];
static struct pci_bus g_bus = { 1 };

int lx_pci_read_config(struct pci_dev *d, int off, int size, u32 *v) {
    (void)d;
    return nw_board->cfg_read(off, size, v);
}

int lx_pci_write_config(struct pci_dev *d, int off, int size, u32 v) {
    (void)d;
    return nw_board->cfg_write(off, size, v);
}

int pcie_capability_clear_and_set_word(struct pci_dev *d, int off, u16 clear, u16 set) {
    u32 v = 0;
    int r = lx_pci_read_config(d, (int)(0x80000000u | (u32)off), 2, &v);
    if (r) return r;
    v = (v & ~(u32)clear) | set;
    return lx_pci_write_config(d, (int)(0x80000000u | (u32)off), 2, v);
}

int pci_enable_device(struct pci_dev *d) { (void)d; return 0; }
void pci_disable_device(struct pci_dev *d) { (void)d; }
int pci_is_enabled(struct pci_dev *d) { (void)d; return 1; }
void pci_set_master(struct pci_dev *d) { (void)d; }
int pci_request_region(struct pci_dev *d, int bar, const char *n) { (void)d; (void)bar; (void)n; return 0; }
void pci_release_region(struct pci_dev *d, int bar) { (void)d; (void)bar; }
int pci_assign_resource(struct pci_dev *d, int bar) { (void)d; (void)bar; return 0; }
void *pci_iomap(struct pci_dev *d, int bar, unsigned long max) { (void)d; (void)bar; (void)max; return nw_board->bar; }
void pci_iounmap(struct pci_dev *d, void *p) { (void)d; (void)p; }
unsigned long lx_pci_resource_len(struct pci_dev *d, int bar) { (void)d; (void)bar; return nw_board->bar_len; }

void *lx_ioremap(phys_addr_t pa, size_t n) {
    return nw_board->map_phys ? nw_board->map_phys(pa, n) : (void *)(unsigned long)pa;
}

// Allocate up to 32 MSI vectors via board->msi_target and program QCA6390's PCI MSI capability.
// ath11k_pci requests 32 vectors on QCA6390 (with single-MSI fallback if < 32).
int pci_alloc_irq_vectors(struct pci_dev *d, unsigned int min, unsigned int max, unsigned int flags) {
    (void)flags;
    unsigned int n = max < 32u ? max : 32u;
    if (n < min || !nw_board || !nw_board->msi_target) return -ENOSPC;

    u32 lo = 0, hi = 0, data = 0;
    if (nw_board->msi_target(&lo, &hi, &data)) return -ENOSPC;

    for (unsigned int i = 0; i < n; ++i) {
        g_msi[i].msg.address_lo = lo;
        g_msi[i].msg.address_hi = hi;
        g_msi[i].msg.data = data + i;
        g_msi[i].pci.msi_attrib.is_64 = 1;
    }

    int mme = 0;
    while ((1u << mme) < n) mme++;

    u32 ctl = 0;
    nw_board->cfg_read(nw_board->msi_cap, 4, &ctl);
    int is64 = (int)((ctl >> 23) & 1u);
    nw_board->cfg_write(nw_board->msi_cap + 4, 4, lo);
    if (is64) {
        nw_board->cfg_write(nw_board->msi_cap + 8, 4, hi);
        nw_board->cfg_write(nw_board->msi_cap + 12, 4, data);
    } else {
        nw_board->cfg_write(nw_board->msi_cap + 8, 4, data);
    }
    ctl = (ctl & 0xff8fffffu) | ((u32)mme << 20) | (1u << 16);
    nw_board->cfg_write(nw_board->msi_cap, 4, ctl);

    d->nvec = (int)n;
    d->msi_enabled = 1;
    d->irq = nw_board->irq_base;
    return (int)n;
}

void pci_free_irq_vectors(struct pci_dev *d) {
    if (d && d->msi_enabled && nw_board && d->msi_cap) {
        u32 ctrl = 0;
        if (!nw_board->cfg_read((int)(d->msi_cap + 2u), 2, &ctrl))
            nw_board->cfg_write((int)(d->msi_cap + 2u), 2, ctrl & ~1u);
    }
    d->nvec = 0;
    d->msi_enabled = 0;
}

int pci_irq_vector(struct pci_dev *d, unsigned int nr) {
    (void)d;
    return nw_board->irq_base + (int)nr;
}

struct msi_desc *irq_get_msi_desc(unsigned int irq) {
    unsigned int i = (unsigned int)(irq - (unsigned int)nw_board->irq_base);
    return i < 32u ? &g_msi[i] : 0;
}

int pci_register_driver(struct pci_driver *drv) {
    if (!drv || !nw_board) return -EINVAL;
    g_drv = drv;
    memset(&g_dev, 0, sizeof g_dev);
    g_dev.vendor = PIPA_QCA6390_VENDOR_ID;
    g_dev.device = nw_board->device_id;
    g_dev.dev.name = "qca6390pci";
    g_dev.dev.dma_mask = 0xffffffffull;
    device_initialize(&g_dev.dev);
    g_dev.msi_cap = nw_board->msi_cap;
    g_dev.bus = &g_bus;

    u32 sub = 0;
    if (!nw_board->cfg_read(0x2c, 4, &sub)) {
        g_dev.subsystem_vendor = (u16)(sub & 0xffffu);
        g_dev.subsystem_device = (u16)(sub >> 16);
    }

    // Honor board MRRS setting (default 512 B = 0x2000 for PCIe Gen3 throughput; 128 B = 0x0000, 256 B = 0x1000).
    u32 ctl = 0, after = 0;
    if (!nw_board->cfg_read((int)0x80000008u, 2, &ctl)) {
        u32 mrrs = (nw_board->pci_mrrs == 128u) ? 0x0000u
                 : (nw_board->pci_mrrs == 256u) ? 0x1000u
                 : (nw_board->pci_mrrs == 1024u) ? 0x3000u
                 : 0x2000u;
        nw_board->cfg_write((int)0x80000008u, 2, (ctl & ~0x7000u) | mrrs);
        nw_board->cfg_read((int)0x80000008u, 2, &after);
        lx_log(6, "qca6390 pci: devctl %04x -> %04x", ctl, after);
    }

    for (const struct pci_device_id *id = drv->id_table; id && id->vendor; ++id) {
        if (id->vendor == g_dev.vendor && id->device == g_dev.device) {
            return drv->probe(&g_dev, id);
        }
    }
    return -ENODEV;
}

void pci_unregister_driver(struct pci_driver *drv) {
    if (g_drv == drv && drv && drv->remove) {
        drv->remove(&g_dev);
        g_drv = 0;
    }
}
