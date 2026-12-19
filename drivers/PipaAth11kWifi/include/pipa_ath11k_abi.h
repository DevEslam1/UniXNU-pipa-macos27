// SPDX-License-Identifier: BSD-2-Clause-Patent
// Binary-compatible ABI header for PipaAth11kWifi (QCA6390 hw2.0 on Xiaomi Pad 6 / SM8250),
// matching UniXNU/Ath12kWifi include/nw_abi.h and include/nw_control.h field-for-field.
#ifndef PIPA_ATH11K_ABI_H
#define PIPA_ATH11K_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Exact layout match to UniXNU/Ath12kWifi include/nw_abi.h (guarded so both headers can coexist).
#ifndef NW_ABI_H
#define NW_ABI_H

struct lx_platform {
    uint64_t (*now_ms)(void);
    void (*sleep_ms)(unsigned int ms);
    void (*poll)(void);
    void (*log)(int level, const char *line);
    void (*halt)(void);
    void *(*alloc)(size_t n);
    void (*free)(void *p);
    void *(*dma_alloc)(size_t n, uint64_t *bus);
    void (*dma_free)(size_t n, void *p, uint64_t bus);
    uint64_t (*dma_map)(void *p, size_t n, int dir);
    void (*dma_sync)(uint64_t bus, size_t n, int dir);
    int (*fw_get)(const char *name, const uint8_t **data, size_t *size);
    uint64_t (*now_ns)(void);
    uint64_t (*boottime_ns)(void);
    void (*busy_delay_us)(unsigned int us);
    void (*preempt_disable)(void);
    void (*preempt_enable)(void);
};

struct nw_board {
    void *bar;
    size_t bar_len;
    uint16_t device_id;
    uint16_t msi_cap;
    int irq_base;
    int (*cfg_read)(int off, int size, uint32_t *v);
    int (*cfg_write)(int off, int size, uint32_t v);
    int (*msi_target)(uint32_t *lo, uint32_t *hi, uint32_t *data);
    void *(*map_phys)(uint64_t pa, size_t n);
    unsigned diagnostics;
    uint16_t pci_mrrs;   /* PCIe Max Read Request Size in bytes (0 = default 512); mirrors UniXNU/Ath12kWifi include/nw_abi.h */
};

struct nw_wifi_stats {
    uint32_t stage, scans, frames, beacons, bss_seen;
    int last_err;
};

struct nw_buffer_stats {
    uint64_t skb_allocations, skb_frees, dma_allocations, dma_frees;
    uint64_t live_dma, peak_dma, clones, cow, expansions, copied_bytes, allocation_failures;
    uint64_t pool_hits, pool_misses, pool_cached_bytes, pool_cached_blocks;
};

struct nw_bss_info {
    uint8_t bssid[6];
    uint8_t ssid_len;
    uint8_t ssid[32];
    uint32_t freq_mhz;
    int8_t signal_dbm;
    uint16_t caps, beacon_int;
    uint32_t age_ms;
    uint16_t ie_len;
    uint8_t ie[384];
};

enum { NW_STA_OFF, NW_STA_IDLE, NW_STA_SCANNING, NW_STA_AUTH, NW_STA_ASSOC, NW_STA_KEYS, NW_STA_UP };
enum { NW_RES_OK = 0, NW_RES_NOT_FOUND = 1, NW_RES_TIMEOUT = 2, NW_RES_REJECTED = 3, NW_RES_BAD_KEY = 4, NW_RES_UNSUPPORTED = 5, NW_RES_FAILED = 6 };

struct nw_wifi_status {
    uint32_t state;
    int32_t result;
    uint8_t bssid[6];
    uint8_t ssid_len;
    uint8_t ssid[32];
    uint32_t freq_mhz;
    int8_t signal_dbm;
    uint8_t mac[6];
    uint32_t channels, tx_rate_100kbps;
    uint8_t phy_mode, mcs, nss, bw_code;
};

typedef int (*nw_packet_reader)(void *context, size_t offset, void *destination, size_t length);

struct nw_wifi_events {
    void (*scan_done)(void);
    void (*connect_done)(int result);
    void (*link_lost)(int reason);
    void (*rx)(const uint8_t *eth, size_t len);
    void (*rx_flush)(void);
    void (*rx_packet)(void *context, size_t length, nw_packet_reader reader);
    void (*link_update)(const struct nw_wifi_status *status);
    void (*rx_packet_ex)(void *context, size_t length, nw_packet_reader reader, uint32_t csum_flags);   /* optional; mirrors UniXNU/Ath12kWifi */
};

#define NW_WIFI_SCAN_FREQUENCIES_MAX 32
#endif // NW_ABI_H

// Exact layout match to UniXNU/Ath12kWifi include/nw_control_endpoint.h (guarded so both headers can coexist).
#ifndef NW_CONTROL_ENDPOINT_H
#define NW_CONTROL_ENDPOINT_H
enum nw_control_send_result { NW_CONTROL_SEND_OK, NW_CONTROL_SEND_AGAIN, NW_CONTROL_SEND_CLOSED };
struct nw_control_transport {
    void *context;
    int (*send)(void *context, uint64_t session, const void *bytes, size_t length);
    void (*wake)(void *context);
};
#endif // NW_CONTROL_ENDPOINT_H

// QCA6390 hw2.0 (ath11k_pci) protocol & board-2.bin TLV constants (Linux v6.12 ath11k/{hw.h,pci.h,mhi.c,core.c}).
#define PIPA_QCA6390_VENDOR_ID          0x17cbu
#define PIPA_QCA6390_DEVICE_ID          0x1101u
#define PIPA_QCA6390_MHI_CH_TX          20u     // IPCR host-to-device
#define PIPA_QCA6390_MHI_CH_RX          21u     // IPCR device-to-host (auto_queue = true)
#define PIPA_QCA6390_MHI_ER_CTRL        0u      // 32 elements, irq 1
#define PIPA_QCA6390_MHI_ER_DATA        1u      // 256 elements, irq 2, prio 1
#define PIPA_QCA6390_MHI_SBL_SIZE       (512u * 1024u)
#define PIPA_QCA6390_MHI_SEG_LEN        (512u * 1024u)
#define PIPA_QCA6390_MHI_TIMEOUT_MS     2000u
#define PIPA_QCA6390_MHI_BUF_LEN        8192u
#define PIPA_QCA6390_RDDM_DUMP_SIZE     0x420000u
#define PIPA_QCA6390_BDF_ADDR           0x4b0c0000u
#define PIPA_QCA6390_CE_COUNT           9u
#define PIPA_QCA6390_BOARD_MAGIC        "QCA-ATH11K-BOARD"
#define PIPA_QCA6390_BOARD_MAGIC_LEN    17u     // strlen("QCA-ATH11K-BOARD") + 1
#define PIPA_QCA6390_BOARD_MAGIC_ALIGN  20u     // ALIGN(17, 4)
#define PIPA_QCA6390_BD_IE_BOARD        0u      // enum ath11k_bd_ie_type
#define PIPA_QCA6390_BD_IE_BOARD_NAME   0u      // enum ath11k_bd_ie_board_type
#define PIPA_QCA6390_BD_IE_BOARD_DATA   1u
#define PIPA_WIFI_CONTROL_NAME          "org.unixnu.wifi.control"

// Pure host-testable board-2.bin TLV parser matching Linux v6.12 ath11k/core.c:1325-1390.
// Finds the board data payload for `boardname` inside `data[0..len)`. Returns 0 on match, -2 (-ENOENT) if not found,
// or -22 (-EINVAL) if malformed.
static inline uint32_t pipa_ath11k_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline size_t pipa_ath11k_align4(size_t n) {
    return (n + 3u) & ~(size_t)3u;
}

static inline int pipa_ath11k_find_board_ie(const uint8_t *data, size_t len, const char *boardname,
                                            const uint8_t **bd_out, size_t *bd_len_out) {
    if (!data || !boardname || !bd_out || !bd_len_out) return -22;
    if (len < PIPA_QCA6390_BOARD_MAGIC_ALIGN) return -22;
    static const char magic[17] = PIPA_QCA6390_BOARD_MAGIC;
    for (size_t i = 0; i < PIPA_QCA6390_BOARD_MAGIC_LEN; ++i) {
        if (data[i] != (uint8_t)magic[i]) return -22;
    }
    size_t name_len = 0;
    while (boardname[name_len]) ++name_len;

    const uint8_t *p = data + PIPA_QCA6390_BOARD_MAGIC_ALIGN;
    size_t rem = len - PIPA_QCA6390_BOARD_MAGIC_ALIGN;
    while (rem >= 8u) {
        uint32_t ie_id = pipa_ath11k_le32(p);
        uint32_t ie_len = pipa_ath11k_le32(p + 4u);
        p += 8u;
        rem -= 8u;
        size_t padded = pipa_ath11k_align4(ie_len);
        if (rem < padded) return -22;

        if (ie_id == PIPA_QCA6390_BD_IE_BOARD) {
            const uint8_t *sub = p;
            size_t sub_rem = ie_len;
            int matched = 0;
            while (sub_rem >= 8u) {
                uint32_t sub_id = pipa_ath11k_le32(sub);
                uint32_t sub_len = pipa_ath11k_le32(sub + 4u);
                sub += 8u;
                sub_rem -= 8u;
                size_t sub_pad = pipa_ath11k_align4(sub_len);
                if (sub_rem < sub_pad) return -22;
                if (sub_id == PIPA_QCA6390_BD_IE_BOARD_NAME) {
                    size_t cmp_len = sub_len;
                    while (cmp_len > 0 && sub[cmp_len - 1u] == 0u) --cmp_len;
                    matched = (cmp_len == name_len);
                    for (size_t k = 0; matched && k < name_len; ++k) {
                        if (sub[k] != (uint8_t)boardname[k]) matched = 0;
                    }
                } else if (sub_id == PIPA_QCA6390_BD_IE_BOARD_DATA && matched) {
                    *bd_out = sub;
                    *bd_len_out = sub_len;
                    return 0;
                }
                sub += sub_pad;
                sub_rem -= sub_pad;
            }
        }
        p += padded;
        rem -= padded;
    }
    return -2;
}

#ifdef __cplusplus
}
#endif
#endif // PIPA_ATH11K_ABI_H
