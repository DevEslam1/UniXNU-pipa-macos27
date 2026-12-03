/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Minimal Linux kernel compat shims needed by Linux v7.0 ath11k on top of Ath12kWifi's lx_pci.h. */
#ifndef PIPA_ATH11K_COMPAT_H
#define PIPA_ATH11K_COMPAT_H

typedef unsigned long kernel_ulong_t;

#ifndef swab16
static inline uint16_t swab16(uint16_t x) { return __builtin_bswap16(x); }
#endif
#ifndef swab32
static inline uint32_t swab32(uint32_t x) { return __builtin_bswap32(x); }
#endif
#ifndef swab64
static inline uint64_t swab64(uint64_t x) { return __builtin_bswap64(x); }
#endif

static inline void *memset32(uint32_t *s, uint32_t v, size_t count) {
    uint32_t *p = s;
    while (count--) *p++ = v;
    return s;
}

static inline void prefetch(const void *x) { (void)x; }

static inline void *dma_alloc_noncoherent(struct device *dev, size_t size,
                                          dma_addr_t *dma_handle,
                                          enum dma_data_direction dir, gfp_t gfp) {
    (void)dir;
    return dma_alloc_coherent(dev, size, dma_handle, gfp);
}

static inline void dma_free_noncoherent(struct device *dev, size_t size, void *vaddr,
                                        dma_addr_t dma_handle, enum dma_data_direction dir) {
    (void)dir;
    dma_free_coherent(dev, size, vaddr, dma_handle);
}

static inline int device_get_mac_address(struct device *dev, char *addr) {
    (void)dev; (void)addr;
    return -ENOENT;
}

static inline struct device_node *of_find_node_by_type(struct device_node *from, const char *type) {
    (void)from; (void)type;
    return NULL;
}

static inline bool of_property_present(const struct device_node *np, const char *propname) {
    (void)np; (void)propname;
    return false;
}

static inline int of_machine_is_compatible(const char *compat) {
    (void)compat;
    return 0;
}

static inline int of_reserved_mem_region_to_resource(const struct device_node *np, int idx,
                                                     struct resource *res) {
    (void)np; (void)idx; (void)res;
    return -ENODEV;
}

static inline phys_addr_t resource_size(const struct resource *res) {
    return res->end - res->start + 1;
}

static inline void *devm_ioremap(struct device *dev, phys_addr_t offset,
                                 size_t size) {
    (void)dev;
    return lx_ioremap(offset, size);
}

static inline void *devm_ioremap_wc(struct device *dev, phys_addr_t offset,
                                    size_t size) {
    (void)dev;
    return lx_ioremap(offset, size);
}

/* Minimal DMI stubs for ath11k/core.c laptop quirk tables (not applicable on SM8250 pipa). */
enum dmi_field {
    DMI_NONE = 0,
    DMI_BIOS_VENDOR,
    DMI_BIOS_VERSION,
    DMI_BIOS_DATE,
    DMI_SYS_VENDOR,
    DMI_PRODUCT_NAME,
    DMI_PRODUCT_VERSION,
    DMI_PRODUCT_SERIAL,
    DMI_PRODUCT_UUID,
    DMI_PRODUCT_SKU,
    DMI_PRODUCT_FAMILY,
    DMI_BOARD_VENDOR,
    DMI_BOARD_NAME,
    DMI_BOARD_VERSION,
    DMI_BOARD_SERIAL,
    DMI_BOARD_ASSET_TAG,
    DMI_CHASSIS_VENDOR,
    DMI_CHASSIS_TYPE,
    DMI_CHASSIS_VERSION,
    DMI_CHASSIS_SERIAL,
    DMI_CHASSIS_ASSET_TAG,
};

struct dmi_strmatch {
    unsigned char slot : 7;
    unsigned char exact_match : 1;
    char substr[79];
};

struct dmi_system_id {
    int (*callback)(const struct dmi_system_id *d);
    const char *ident;
    struct dmi_strmatch matches[4];
    void *driver_data;
};

#define DMI_MATCH(a, b) { .slot = a, .substr = b }
#define DMI_EXACT_MATCH(a, b) { .slot = a, .exact_match = 1, .substr = b }

static inline int dmi_check_system(const struct dmi_system_id *list) {
    (void)list;
    return 0;
}

static inline const struct dmi_system_id *dmi_first_match(const struct dmi_system_id *list) {
    (void)list;
    return NULL;
}

#endif
