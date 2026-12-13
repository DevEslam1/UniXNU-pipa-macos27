// SPDX-License-Identifier: BSD-2-Clause-Patent
// The transmit rate of the joined access point, for macOS. ath11k keeps it per station in txrate, on this chip from the
// transmit completions (dp_tx.c ath11k_dp_tx_update_txcompl; last_txrate is for chips whose firmware sends PPDU statistics); Ath12kWifi's bridge reports its driver's value the same way.
#include <net/mac80211.h>
#include "pipa_ath11k_compat.h"
#include "../ath11k-src/core.h"   // not cfg80211's core.h, which comes first on the search path
#include "../ath11k-src/peer.h"
#include "nw_abi.h"
#include "nw_mainline.h"

// Wireless worker only. Reads cached values, asks the firmware nothing.
void pipa_ath11k_rate_poll(struct ieee80211_hw *hw) {
    struct nw_wifi_status st;
    nw_wifi_status_get(&st);
    if (!hw || st.state != NW_STA_UP) return;
    struct ath11k *ar = hw->priv;
    struct rate_info rate;
    bool have = false;
    spin_lock_bh(&ar->ab->base_lock);
    struct ath11k_peer *peer = ath11k_peer_find_by_addr(ar->ab, st.bssid);
    if (peer && peer->sta) {
        struct ath11k_sta *arsta = ath11k_sta_to_arsta(peer->sta);
        rate = arsta->txrate;
        have = rate.legacy || rate.nss;
    }
    spin_unlock_bh(&ar->ab->base_lock);
    if (have) nw_mainline_rate_update(st.bssid, cfg80211_calculate_bitrate(&rate));
}
