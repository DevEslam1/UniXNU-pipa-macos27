// SPDX-License-Identifier: BSD-2-Clause-Patent
// Mainline Wi-Fi lifecycle bridge for PipaAth11kWifi (QCA6390 hw2.0 / ath11k_pci) wired into UniXNU/Ath12kWifi's
// shared cfg80211 / mac80211 / nw_mainline / org.unixnu.wifi.control / wpa_supplicant stack.
// Mirrors UniXNU/Ath12kWifi src/nw_wifi.c with ath11k_pci_init()/ath11k_pci_exit() replacing ath12k_wifi7_pci_init().
#include "lx_pci.h"
#include "lx_plat.h"
#include <net/mac80211.h>
#include "nw_board.h"
#include "nw_control_endpoint.h"
#include "nw_events.h"
#include "nw_mainline.h"
#include "nw_mhi.h"
#include "nw_qrtr.h"
#include "nw_wifi.h"
#include "pipa_ath11k_abi.h"

void pipa_ath11k_rate_poll(struct ieee80211_hw *hw);   // nw_qca6390_rate.c
int ath11k_pci_init(void);
void ath11k_pci_exit(void);
int mhi_init_hook(void);
int lx_init_cfg80211_init(void);
int lx_init_ieee80211_init(void);
void lx_exit_cfg80211_exit(void);
void lx_exit_ieee80211_exit(void);

extern const struct bus_type mhi_bus_type;
extern unsigned int ath11k_debug_mask __attribute__((weak));

struct nw_wifi_stats nw_wifi_stats;
static struct ieee80211_hw *g_hw;
static bool cfg_started, mac_started, pci_started, mhi_started, qrtr_started;

void nw_wifi_hw_ready(struct ieee80211_hw *hw) {
    g_hw = hw;
}

static int hexval(char c) {
    return c >= '0' && c <= '9' ? c - '0' :
           c >= 'a' && c <= 'f' ? c - 'a' + 10 :
           c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// Parse MAC address from wlan_mac.bin (same format as pipa /mnt/vendor/persist/wlan/wlan_mac.bin),
// falling back to a locally-administered random MAC if absent.
void nw_board_mac(u8 *a) {
    static u8 made[6];
    static int have;
    const u8 *d = NULL;
    size_t n = 0;

    if (!have && lx_plat && lx_plat->fw_get && !lx_plat->fw_get("wlan_mac.bin", &d, &n)) {
        size_t s = 0;
        for (size_t i = 0; i < n; ++i) {
            if (d[i] == '=') s = i + 1;
        }
        u8 m[6] = { 0 };
        size_t k = 0;
        for (size_t i = s; i < n && k < 12; ++i) {
            int v = hexval((char)d[i]);
            if (v < 0) {
                if (k) break;
                continue;
            }
            m[k / 2] = (u8)((k & 1) ? ((m[k / 2] << 4) | (u8)v) : (u8)v);
            ++k;
        }
        if (k == 12 && is_valid_ether_addr(m)) {
            memcpy(made, m, 6);
            have = 1;
            lx_log(6, "qca6390 wifi: MAC loaded from wlan_mac.bin");
        }
    }
    if (!have) {
        for (int i = 0; i < 6; ++i) {
            made[i] = (u8)(lx_random_u32() ^ (lx_now_ms() >> (i * 3)));
        }
        made[0] = (made[0] & 0xfeu) | 0x02u;
        have = 1;
        lx_log(4, "qca6390 wifi: no MAC in firmware/wlan_mac.bin; using locally administered MAC");
    }
    memcpy(a, made, 6);
}

void nw_wifi_irq_mode(int delivered) {
    lx_irq_polling(!delivered);
}

void nw_wifi_poll(void) {
    nw_mainline_poll();
    nw_wifi_control_poll();
}

void nw_wifi_irq_pending(uint32_t vectors) {
    if (!nw_board) return;
    while (vectors) {
        unsigned bit = (unsigned)__builtin_ctz(vectors);
        vectors &= vectors - 1u;
        lx_irq_raise(nw_board->irq_base + (int)bit);
    }
}

unsigned nw_wifi_wait_ms(unsigned maximum) {
    return (nw_mainline_pending() || nw_wifi_control_pending()) ? 0u : lx_next_wait_ms(maximum);
}

void nw_wifi_set_platform(const struct lx_platform *p) {
    lx_plat = p;
}

void nw_wifi_tx_reasons(char *text, int size) {
    if (text && size > 0) snprintf(text, (size_t)size, "qca6390 frames=%u", nw_wifi_stats.frames);
}

void nw_wifi_link_state(char *text, int size) {
    struct nw_wifi_status st;
    nw_wifi_status_get(&st);
    if (!text || size <= 0) return;
    if (!g_hw || st.state != NW_STA_UP) {
        text[0] = 0;
        return;
    }
    snprintf(text, (size_t)size, "qca6390 freq %u rssi %d tx %u.%u Mbps",
             st.freq_mhz, (int)st.signal_dbm, st.tx_rate_100kbps / 10u, st.tx_rate_100kbps % 10u);
}

int nw_wifi_start(const struct lx_platform *p, const struct nw_board *b) {
    lx_plat = p;
    nw_board = b;
    if (&ath11k_debug_mask) ath11k_debug_mask = 0;

    nw_wifi_buffer_pool_configure(4u * 1024u * 1024u);
    lx_root_init();
    nw_qrtr_init();

    int r = nw_mainline_init();
    if (r) goto fail;

    r = lx_init_cfg80211_init();
    if (r) goto fail;
    cfg_started = true;

    r = lx_init_ieee80211_init();
    if (r) goto fail;
    mac_started = true;

    r = mhi_init_hook();
    if (r) goto fail;
    mhi_started = true;

    r = nw_qrtr_mhi_register();
    if (r) goto fail;
    qrtr_started = true;

    nw_wifi_stats.stage = 1;
    r = ath11k_pci_init();
    if (r) goto fail;
    pci_started = true;
    nw_wifi_stats.stage = 2;
    return 0;

fail:
    nw_wifi_stats.last_err = r;
    nw_wifi_stop();
    lx_log(3, "qca6390 wifi: driver start failed: %d", r);
    return r;
}

int nw_wifi_step(void) {
    static unsigned last_frames;
    static u64 rate_at;
    u64 now = lx_now_ms();
    if (now - rate_at >= 2000) {
        rate_at = now;
        pipa_ath11k_rate_poll(g_hw);
    }
    nw_wifi_control_poll();
    lx_pump();
    nw_mainline_run();
    const unsigned f = nw_wifi_stats.frames;
    const int moved = (f != last_frames);
    last_frames = f;
    return moved || nw_mainline_pending() || nw_wifi_control_pending() || lx_next_wait_ms(1000) == 0;
}

void nw_wifi_stop(void) {
    nw_mainline_shutdown();
    nw_wifi_control_shutdown();
    if (pci_started) { ath11k_pci_exit(); pci_started = false; }
    if (qrtr_started) { nw_qrtr_mhi_unregister(); qrtr_started = false; }
    if (mhi_started) { bus_unregister(&mhi_bus_type); mhi_started = false; }
    if (mac_started) { lx_exit_ieee80211_exit(); mac_started = false; }
    if (cfg_started) { lx_exit_cfg80211_exit(); cfg_started = false; }
    g_hw = NULL;
    nw_wifi_buffer_pool_configure(0);
}
