// SPDX-License-Identifier: BSD-2-Clause-Patent
// The Apple80211 request handler (PipaAirport.cpp) between the interface (PipaEthernet.cpp) and the radio (PipaWifiPcie.cpp).
#ifndef PIPA_AIRPORT_H
#define PIPA_AIRPORT_H
#include <stdint.h>
#define PIPA_SIOCSA80211 0x802869c8UL   // _IOW('i', 200, struct apple80211req)
#define PIPA_SIOCGA80211 0xc02869c9UL   // _IOWR('i', 201, struct apple80211req)
#ifdef __cplusplus
extern "C" {
#endif
struct nw_wifi_status;
// PipaAirport.cpp: requests (the result is an errno) ...
int pipa_airport_ioctl(unsigned long cmd, void *arg) __attribute__((weak_import));
int pipa_airport_request(unsigned long cmd, void *req, void *buffer, uint32_t capacity) __attribute__((weak_import));
// ... and the module's events.
void pipa_airport_start(unsigned autoJoin) __attribute__((weak_import));
int pipa_airport_user_join(void) __attribute__((weak_import));      // the daemon joined or left by request
void pipa_airport_history(void) __attribute__((weak_import));        // log the first radio requests
int pipa_airport_link_hidden(void) __attribute__((weak_import));    // left or switched off: the module's link is not reported
void pipa_airport_scan_done(void) __attribute__((weak_import));
void pipa_airport_connect_done(int result) __attribute__((weak_import));
void pipa_airport_link_lost(int reason) __attribute__((weak_import));
void pipa_airport_link_update(const struct nw_wifi_status *status) __attribute__((weak_import));
void pipa_airport_tick(void) __attribute__((weak_import));
// PipaWifiPcie.cpp
void pipa_wifi_wake(void);
void pipa_wifi_airport_link_down(void);
// PipaEthernet.cpp: the interface's BSD name; 0 until the network configuration has named it.
int pipa_eth_ifname(char name[16]) __attribute__((weak_import));
#ifdef __cplusplus
}
#endif
#endif
