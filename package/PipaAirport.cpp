// SPDX-License-Identifier: BSD-2-Clause-Patent
// The Apple80211 requests macOS's wireless daemon (airportd) and System Settings make on the pipa Wi-Fi interface: power, scan,
// join, leave and state. Adapted from UniXNU-sheng package/WifiNet.cpp (632d260efe314b07a481d260367b4d4984a2c4b2,
// BSD-2-Clause-Patent); the structure layouts, request numbers and their explanations are from there. This file talks to no radio:
// it calls the module's station interface (nw_abi.h) and turns the answers into the structures IO80211.framework reads.
// PipaEthernet.cpp owns the interface and its user client and hands the requests over; PipaWifiPcie.cpp passes on the module's events.
//
// pipa-wifi-aj=1: the unattended join of join.txt stops for good once the daemon joins, leaves or switches the radio.
// pipa-wifi-aj=2: the same, but a request to leave is not carried out until the daemon has joined a network or switched the radio off
// itself: at start it leaves any association it did not make.
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <stdarg.h>
#include <string.h>
#include <sys/errno.h>
#include <sys/kern_event.h>
#include <sys/systm.h>
#include "pipa_ath11k_abi.h"
#include "PipaWifiPcie.h"
#include "PipaAirport.h"
#include "WifiScan.h"
#include "WifiScanResult.h"
#include "WifiScanPolicy.h"
static_assert(SHENG_WIFI_SCAN_FREQUENCIES == NW_WIFI_SCAN_FREQUENCIES_MAX, "the frequencies a scan request carries");

extern "C" {
// The radio module; weak, as the kernel also links without it.
void nw_wifi_status_get(struct nw_wifi_status *st) __attribute__((weak_import));
int nw_wifi_bss_count(void) __attribute__((weak_import));
int nw_wifi_bss_get(int i, struct nw_bss_info *out) __attribute__((weak_import));
int nw_wifi_scan_frequencies(const uint8_t *ssid, size_t len, const uint32_t *mhz, size_t count) __attribute__((weak_import));
int nw_wifi_connect(const uint8_t *ssid, size_t len, const uint8_t *bssid, const char *pass, size_t plen) __attribute__((weak_import));
void nw_wifi_disconnect(void) __attribute__((weak_import));
void nw_wifi_power(int enabled) __attribute__((weak_import));
int pipa_kev_post(struct kev_msg *) __asm__("_kev_post_msg");   // the header declares it without C linkage
}
#ifdef __clang__
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

namespace {

struct apple80211req {
  char req_if_name[16];
  int32_t req_type;
  int32_t req_val;
  uint32_t req_len;
  uint32_t req_kernel;   // the layout's padding: nonzero when req_data is a kernel buffer (a user client's request); an ioctl clears it
  user_addr_t req_data;
};
static_assert(sizeof(apple80211req) == 40 && __builtin_offsetof(apple80211req, req_data) == 32, "request layout");

// request types
enum {
  kSsid = 1, kAuthType = 2, kCipherKey = 3, kChannel = 4, kPowerSave = 5, kTxPower = 7, kRate = 8, kBssid = 9, kScanReq = 10, kScanResult = 11,
  kCardCaps = 12, kState = 13, kPhyMode = 14, kOpMode = 15, kRssi = 16, kNoise = 17, kPower = 19, kAssociate = 20, kAssociateResult = 21,
  kDisassociate = 22, kSupportedChannels = 27, kLocale = 28, kDeauth = 29, kDriverVersion = 43, kHardwareVersion = 44, kCountryCode = 51,
  kRadioInfo = 54, kMcs = 57, kScanReqMultiple = 86, kScanCacheClear = 90,
  kVirtualIfRole = 96, kVirtualIfParent = 97,
  kCurrentNetwork = 103, kChannelsInfo = 207, kHwSupportedChannels = 254, kNss = 353, kAbortScan = 382,
  kVirtualIfState = 503, kDeviceTypeInDhcpAllow = 552, kProtocolCleanupComplete = 560, kConnectionId = 563,
};
// The scan request's type field (offset 0x34): 3 asks for the results already held; the framework reads them at once, without waiting
// for the scan-done event.
enum { kScanTypeCached = 3 };
// events
enum { kEvPowerChanged = 1, kEvSsidChanged = 2, kEvBssidChanged = 3, kEvLinkChanged = 4, kEvAssocDone = 9, kEvScanDone = 10 };
// results of an association, as the framework numbers them
enum { kAssocPending = 0, kAssocOk = 1, kAssocFailed = 2, kAssocTimeout = 9, kAssocBadKey = 21 };

// 24A446 _dispatchAsyncAssocEvent reads ten 52-byte AP records followed by
// result at 0x214 and its validity flag at 0x218. An empty event is unsafe.
struct assoc_event27 {
  uint8_t attempts[10][52];
  uint32_t reserved[2], reason, result, has_result;
  uint8_t join_addr[6], join_pad[2];
};
static_assert(sizeof(assoc_event27) == 548 && __builtin_offsetof(assoc_event27, result) == 0x214 &&
              __builtin_offsetof(assoc_event27, has_result) == 0x218 &&
              __builtin_offsetof(assoc_event27, join_addr) == 0x21c, "26C5035r association event");
enum { kBssidChangeLinkDown = 2, kBssidChangeLinkUpJoin = 3 };
struct bssid_changed_event { uint32_t reserved[6]; uint32_t reason; };
static_assert(sizeof(bssid_changed_event) == 28 && __builtin_offsetof(bssid_changed_event, reason) == 0x18, "26C5035r bssid changed event");

using channel = sheng_wifi_channel;
struct channels_list { uint32_t version, count; channel list[401]; uint32_t unused; };           // 4824 bytes
// WCL_CHANNELS_INFO (0xc86 bytes) and native CHANNELS_INFO (0x2720 bytes) layouts used by macOS 26/27 airportd.
struct __attribute__((packed)) wcl_channel_entry { uint16_t channel_spec; uint8_t reserved[4]; uint8_t channel; uint8_t flags; };
struct __attribute__((packed)) wcl_channels_info { wcl_channel_entry channels[400]; uint16_t count; uint8_t country[3]; uint8_t supports_6ghz; };
struct native_channels_info {
  uint8_t reserved0[8]; uint8_t country[4]; uint16_t count;
  uint16_t channel_spec[400]; uint8_t channel[400]; uint8_t indoor[400]; uint8_t dfs[400];
  uint8_t passive[400]; uint8_t supports_40mhz[400]; uint8_t supports_80mhz[400]; uint8_t reserved1[2];
  uint32_t fw_channel_spec[400]; uint32_t channel_bitmap[400]; uint8_t reserved2[0x2720 - 0x1910];
};
using scan_result = sheng_wifi_scan_result;                                                       // 0x8e8 bytes (WifiScanResult.h)
struct assoc_parameters {
  uint32_t ssid_length; uint8_t ssid[32]; uint8_t bssid[6], unused[2];
  uint32_t key_version, key_length, key_cipher; uint16_t key_flags, key_index; uint8_t key[64];
};
struct assoc_request {                                                                            // legacy: 592 bytes
  uint32_t version; uint16_t mode, auth_lower, auth_upper, unused;
  assoc_parameters network; uint8_t rest[0x250 - 0x88];
};
// 24A446 IO80211 __performAssociation uses 32-bit authentication fields. The network
// prefix moves by four bytes; the trailing fields also grow. Both requests use version 1.
struct assoc_request27 {                                                                          // 656 bytes
  uint32_t version; uint16_t mode, unused; uint32_t auth_lower, auth_upper;
  assoc_parameters network; uint8_t rest[0x290 - 0x8c];
};
struct link_event { uint8_t down, unused0[3]; int32_t rssi; uint16_t snr, noise; uint8_t unused1[4]; uint8_t involuntary, unused2[3]; uint32_t reason, subreason; uint8_t unused3[4]; };
static_assert(sizeof(scan_result) == SHENG_WIFI_SCAN_RESULT_BYTES && __builtin_offsetof(scan_result, ssid_length) == 0x60 &&
              __builtin_offsetof(scan_result, age_ms) == 0x84 && __builtin_offsetof(scan_result, elements) == SHENG_WIFI_SCAN_ELEMENTS &&
              __builtin_offsetof(scan_result, timestamp) == SHENG_WIFI_SCAN_TIMESTAMP, "scan result layout");
static_assert(sizeof(assoc_parameters) == 0x7c && __builtin_offsetof(assoc_parameters, key) == 0x3c &&
              __builtin_offsetof(assoc_parameters, key_length) == 0x30 &&
              __builtin_offsetof(assoc_parameters, key_cipher) == 0x34, "association network prefix");
static_assert(sizeof(assoc_request) == 592 && __builtin_offsetof(assoc_request, network) == 0x0c, "legacy association layout");
static_assert(sizeof(assoc_request27) == 656 && __builtin_offsetof(assoc_request27, network) == 0x10, "24A446 association layout");
static_assert(sizeof(channels_list) == 4824, "channel list layout");
static_assert(sizeof(wcl_channels_info) == 0xc86, "wcl channels info layout");
static_assert(sizeof(native_channels_info) == 0x2720 && __builtin_offsetof(native_channels_info, country) == 8, "native channels info layout");
static_assert(sizeof(link_event) == 32, "link event layout");

bool gPower = true;
bool gLinkSuppressed;   // hide the old station snapshot while an explicit disconnect drains
bool gKeepJoin;         // pipa-wifi-aj=2
bool gKeyed;            // the last join used a passphrase
int gAssocResult = kAssocPending;
bool gAssocModern;
bool gJoinPending;
uint64_t gJoinStartedMs;
constexpr uint64_t kJoinTimeoutMs = 30000;
unsigned gScanCursor, gScanning;
uint64_t gScanStartedMs = 0;
// When the channels were last scanned on the air and since when the link is up (WifiScanPolicy.h), in ms of the clock that counts sleep.
sheng_wifi_air gAir;
uint64_t gLinkUpMs;
uint64_t continuous_ms() { uint64_t ns = 0; absolutetime_to_nanoseconds(mach_continuous_time(), &ns); return ns / 1000000; }
uint32_t gConnectionId;
uint32_t gLastCleanedConnectionId;
uint64_t gNextStatusMs;
bool gUserJoin;         // the wireless daemon joined, left or switched the radio itself: the unattended join steps aside
enum { kLoggedMax = 640 };
uint32_t gLogged[kLoggedMax / 32];
// The first requests that change the radio, with the seconds since boot: the RAM log overwrites early lines, the auto join prints
// these again while it has no link (pipa_airport_history). 'P' power off, 'p' power on, 'L' leave, 'l' leave not carried out, 'J' join.
struct { char what; uint16_t at; } gHistory[24];
unsigned gHistoryCount;
void remember(char what) {
  const unsigned i = __atomic_fetch_add(&gHistoryCount, 1u, __ATOMIC_RELAXED);
  if (i < 24) { gHistory[i].at = static_cast<uint16_t>(continuous_ms() / 1000); gHistory[i].what = what; }
}

void log(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void log(int level, const char *fmt, ...) {
  (void)level;
  char line[256]; va_list ap; va_start(ap, fmt); vsnprintf(line, sizeof line, fmt, ap); va_end(ap);
  IOLog("%s\n", line);
}

// ---- events to the framework: class IEEE 802.11 (6), subclass 1, data starting with the interface name ----
void post_event(uint32_t code, const void *payload, size_t length) {
  char name[16] = {};
  if (!pipa_eth_ifname(name)) return;   // not named yet: nobody can be listening for it
  struct kev_msg msg; memset(&msg, 0, sizeof msg);
  msg.vendor_code = KEV_VENDOR_APPLE; msg.kev_class = 6; msg.kev_subclass = 1; msg.event_code = code;
  msg.dv[0].data_length = sizeof name; msg.dv[0].data_ptr = name;
  msg.dv[1].data_length = static_cast<uint32_t>(length); msg.dv[1].data_ptr = const_cast<void *>(payload);
  const int error = pipa_kev_post(&msg);
  if (code != kEvScanDone || error) log(6, "PipaAirport: event %u bytes %u -> %d", code, static_cast<unsigned>(length), error);
}
// The link as the network configuration sees it (the family posts the link events and sets the interface's flags).
void post_link(bool up) {
  gLinkUpMs = up ? continuous_ms() : 0;
  if (!up) pipa_wifi_airport_link_down();   // up: PipaWifiPcie.cpp reports it with the speed
}

void post_link_down(bool involuntary, int reason) {
  memset(&gAir, 0, sizeof gAir);
  post_link(false);
  link_event ev{}; ev.down = 1; ev.involuntary = involuntary; ev.reason = static_cast<uint32_t>(reason);
  post_event(kEvLinkChanged, &ev, sizeof ev);
  post_event(kEvSsidChanged, nullptr, 0); bssid_changed_event bev{}; bev.reason = kBssidChangeLinkDown; post_event(kEvBssidChanged, &bev, sizeof bev);
}
void post_association_result() {
  if (gAssocModern) {
    assoc_event27 event{}; event.result = gAssocResult; event.has_result = 1;
    nw_wifi_status current; nw_wifi_status_get(&current);
    memcpy(event.attempts[0], current.bssid, 6);
    memcpy(event.join_addr, current.bssid, 6);
    post_event(kEvAssocDone, &event, sizeof event);
  } else post_event(kEvAssocDone, nullptr, 0);
}
void disconnect_user() {
  // The unattended join keeps its network: the wireless daemon, which did not make this association, asks to leave it.
  remember(gKeepJoin ? 'l' : 'L');
  if (gKeepJoin) { log(6, "PipaAirport: a disconnect request is not carried out (pipa-wifi-aj=2)"); return; }
  const bool pending = __atomic_exchange_n(&gJoinPending, false, __ATOMIC_ACQ_REL);
  gUserJoin = true; gLinkSuppressed = true; gAssocResult = kAssocFailed;
  nw_wifi_disconnect();
  pipa_wifi_wake();
  // A requested disconnect suppresses the station's link_lost callback. Notify
  // both BSD and Apple80211 here, before asynchronous firmware teardown completes.
  log(6, "PipaAirport: explicit link down");
  post_link_down(false, 0);
  if (pending) post_association_result();
}
int drain_disconnect() {
  disconnect_user(); pipa_wifi_wake();
  // Ioctls run on the requesting process, independently of the station worker.
  // Do not replace its one-slot DISCONNECT request with CONNECT before teardown.
  for (unsigned waited = 0; waited < 2000; waited += 10) {
    nw_wifi_status current; nw_wifi_status_get(&current);
    if (current.state < NW_STA_AUTH) return 0;
    IOSleep(10);
  }
  log(4, "PipaAirport: disconnect did not drain within 2000 ms");
  return ETIMEDOUT;
}
void visible_status(nw_wifi_status &st) {
  nw_wifi_status_get(&st);
  if (gLinkSuppressed && st.state < NW_STA_AUTH) gLinkSuppressed = false;
  if (!gPower || gLinkSuppressed) {
    st.state = NW_STA_IDLE; st.ssid_len = 0; memset(st.ssid, 0, sizeof st.ssid);
    memset(st.bssid, 0, sizeof st.bssid); st.freq_mhz = 0; st.signal_dbm = 0;
  }
}

// ---- what the module tells us ----
void on_scan_done() {
  __atomic_store_n(&gScanning, 0u, __ATOMIC_RELEASE);
  gScanCursor = 0;
#ifdef PIPA_AIRPORT_VERBOSE_DIAG
  static unsigned scanDoneCount;
  const unsigned n = ++scanDoneCount;
  if (n <= 16 || (n % 10u) == 0u) log(6, "PipaAirport: on_scan_done #%u (bss=%d)", n, nw_wifi_bss_count());
#endif
  post_event(kEvScanDone, nullptr, 0);
}
// A scan answered from the cache finishes after the time a short scan takes: answered at once, the daemon asks again straight away.
thread_call_t gCachedScan;
void cached_scan_done(thread_call_param_t, thread_call_param_t) { on_scan_done(); }
void on_connect_done(int result) {
  if (!gPower || gLinkSuppressed) {
    log(6, "PipaAirport: ignore join completion after explicit disconnect: %d", result);
    return;
  }
  nw_wifi_status snapshot; nw_wifi_status_get(&snapshot);
  if (result == NW_RES_OK && snapshot.state != NW_STA_UP) {
    log(6, "PipaAirport: ignore authorization without an active link"); return;
  }
  gAssocResult = result == NW_RES_OK ? kAssocOk : result == NW_RES_BAD_KEY ? kAssocBadKey : result == NW_RES_TIMEOUT ? kAssocTimeout : kAssocFailed;
  const bool pending = __atomic_exchange_n(&gJoinPending, false, __ATOMIC_ACQ_REL);
  log(6, "PipaAirport: join finished: module result %d", result);
  post_link(result == NW_RES_OK);
  if (pending) post_association_result();
  if (result == NW_RES_OK) {
    if (++gConnectionId == 0) gConnectionId = 1;
    post_event(kEvSsidChanged, nullptr, 0); bssid_changed_event bev{}; bev.reason = kBssidChangeLinkUpJoin; post_event(kEvBssidChanged, &bev, sizeof bev);
    nw_wifi_status st; nw_wifi_status_get(&st);
    link_event ev; memset(&ev, 0, sizeof ev); ev.rssi = st.signal_dbm; ev.noise = static_cast<uint16_t>(-95); ev.snr = st.signal_dbm > -95 ? st.signal_dbm + 95 : 0;
    post_event(kEvLinkChanged, &ev, sizeof ev);
  }
}
void on_link_lost(int reason) {
  log(6, "PipaAirport: link lost: reason %d", reason);
  gAssocResult = kAssocFailed;
  post_link_down(true, reason);
}
void on_link_update(const nw_wifi_status *status) {
  if (!gPower || gLinkSuppressed || status->state != NW_STA_UP || status->signal_dbm >= 0) return;
  link_event event{}; event.rssi = status->signal_dbm;
  event.noise = static_cast<uint16_t>(-95); event.snr = status->signal_dbm > -95 ? status->signal_dbm + 95 : 0;
  post_event(kEvLinkChanged, &event, sizeof event);
}
// ---- Apple80211 ----
void fill_channel(channel &c, uint32_t mhz) {
  c.version = 1;
  if (mhz >= 4900) { c.channel = (mhz - 5000) / 5; c.flags = 0x2 | 0x10; } else { c.channel = mhz == 2484 ? 14 : (mhz - 2407) / 5; c.flags = 0x2 | 0x8; }
}
// The time the network was heard goes out with the record: now on the clock that counts sleep, less the age (WifiScanResult.h).
void fill_result(scan_result &r, const nw_bss_info &b, uint32_t requestBytes) {
  memset(&r, 0, sizeof r); r.version = 1; fill_channel(r.ch, b.freq_mhz); r.noise_known = 1; r.noise = -95; r.rssi = b.signal_dbm; r.snr = b.signal_dbm + 95;
  r.beacon_interval = b.beacon_int; r.capability = b.caps; memcpy(r.bssid, b.bssid, 6); r.ssid_length = b.ssid_len; memcpy(r.ssid, b.ssid, 32);
  uint64_t now = 0; absolutetime_to_nanoseconds(mach_continuous_time(), &now);
  sheng_wifi_scan_result_stamp(&r, b.ie, b.ie_len, b.age_ms, now, requestBytes);
  r.rate_count = 0;
}
// Whether the joined network is a protected one: it sent an RSN element (48). The join at boot does not come through macOS, so gKeyed misses it.
bool joined_keyed(const nw_wifi_status &st) {
  if (st.state < NW_STA_AUTH) return false;
  nw_bss_info b;
  for (int i = 0, n = nw_wifi_bss_count(); i < n; ++i) {
    if (nw_wifi_bss_get(i, &b) || memcmp(b.bssid, st.bssid, 6)) continue;
    const size_t size = b.ie_len < sizeof b.ie ? b.ie_len : sizeof b.ie;
    for (size_t at = 0; at + 2 <= size; at += 2u + b.ie[at + 1]) if (b.ie[at] == 48) return true;
    return false;
  }
  return false;
}
int copy_out(const apple80211req &rq, const void *src, size_t size) {
  if (rq.req_len == 0 || !rq.req_data) return EINVAL;
  const size_t n = rq.req_len < size ? rq.req_len : size;
  if (rq.req_kernel) { memcpy(reinterpret_cast<void *>(rq.req_data), src, n); return 0; }
  return copyout(src, rq.req_data, n);
}
// A get that gives no buffer takes a single value in req_val; one with a buffer gets {version, value}.
int answer_value(apple80211req &rq, uint32_t value) {
  if (rq.req_len == 0 || !rq.req_data) { rq.req_val = static_cast<int32_t>(value); return 0; }
  const uint32_t w[2] = { 1, value }; return copy_out(rq, w, sizeof w);
}
// The raw bytes, their length in req_len.
int answer_bytes(apple80211req &rq, const void *src, uint32_t size) {
  if (!rq.req_data) return EINVAL;
  const uint32_t n = rq.req_len < size ? rq.req_len : size; rq.req_len = size;
  // A request the kernel made (the user client's) carries a kernel buffer: copyout refuses it with EFAULT.
  if (rq.req_kernel) { memcpy(reinterpret_cast<void *>(rq.req_data), src, n); return 0; }
  return copyout(src, rq.req_data, n);
}
// The joined network's generation, from its beacon's capability elements (the QCA6390 speaks all of them).
uint32_t network_phy(const nw_wifi_status &st) {
  uint32_t phy = st.freq_mhz >= 4900 ? 0x2 : 0x8;   // 11a, 11g
  nw_bss_info b; const int count = nw_wifi_bss_count();
  for (int i = 0; i < count; i++) {
    if (nw_wifi_bss_get(i, &b) || memcmp(b.bssid, st.bssid, 6)) continue;
    for (size_t at = 0; at + 2 <= b.ie_len && at + 2 + b.ie[at + 1] <= b.ie_len; at += 2 + b.ie[at + 1]) {
      const uint8_t id = b.ie[at], length = b.ie[at + 1];
      const uint32_t found = id == 45 ? 0x10 : id == 191 ? 0x80 : id == 255 && length && b.ie[at + 2] == 35 ? 0x100 : 0;   // HT, VHT, HE
      if (found > phy) phy = found;
    }
    break;
  }
  return phy;
}
int copy_in(const apple80211req &rq, void *dst, size_t size) {
  if (!rq.req_data) return EINVAL;
  memset(dst, 0, size);
  const size_t n = rq.req_len < size ? rq.req_len : size;
  if (rq.req_kernel) { memcpy(dst, reinterpret_cast<const void *>(rq.req_data), n); return 0; }
  return copyin(rq.req_data, dst, n);
}
int copy_association(const apple80211req &rq, assoc_parameters &out) {
  // Select only an observed wire layout, never infer it from credential contents.
  if (rq.req_len != sizeof(assoc_request) && rq.req_len != sizeof(assoc_request27)) {
    log(4, "PipaAirport: unsupported association layout: %u bytes", rq.req_len);
    return EINVAL;
  }
  union { assoc_request legacy; assoc_request27 current; } wire;
  int error = copy_in(rq, &wire, sizeof wire);
  if (!error) {
    if (rq.req_len == sizeof(assoc_request27)) {
      if (wire.current.version != 1) error = EINVAL;
      else { out = wire.current.network; log(6, "PipaAirport: join auth lower %x upper %x", wire.current.auth_lower, wire.current.auth_upper); }
    } else {
      if (wire.legacy.version != 1) error = EINVAL;
      else { out = wire.legacy.network; log(6, "PipaAirport: join auth lower %x upper %x", wire.legacy.auth_lower, wire.legacy.auth_upper); }
    }
  }
  memset(&wire, 0, sizeof wire);
  return error;
}
unsigned gResultsShown;
unsigned gResultLines;   // scan result lines in this boot's log; unlike gResultsShown it never starts again
char gCachedCountry[3];
uint32_t gCachedPowerSave;
uint32_t gCachedLocale;
uint32_t gCachedAuthLower;
uint32_t gCachedAuthUpper;
bool gCachedAuthValid;
// The regulatory country: cached host override (kCountryCode SET) if valid, else 802.11d Country element (id 7) of the strongest AP, else "XX".
void country(char cc[3]) {
  if (gCachedCountry[0] >= 'A' && gCachedCountry[0] <= 'Z' && gCachedCountry[1] >= 'A' && gCachedCountry[1] <= 'Z') {
    cc[0] = gCachedCountry[0]; cc[1] = gCachedCountry[1]; cc[2] = 0; return;
  }
  cc[0] = 'X'; cc[1] = 'X'; cc[2] = 0; int best = -200; nw_bss_info b;
  for (int i = 0, n = nw_wifi_bss_count(); i < n; ++i) {
    if (nw_wifi_bss_get(i, &b) || b.signal_dbm <= best) continue;
    for (unsigned o = 0; o + 2 <= b.ie_len && o + 2 + b.ie[o + 1] <= b.ie_len; o += 2 + b.ie[o + 1])
      if (b.ie[o] == 7 && b.ie[o + 1] >= 2 && b.ie[o + 2] >= 'A' && b.ie[o + 2] <= 'Z' && b.ie[o + 3] >= 'A' && b.ie[o + 3] <= 'Z') {
        cc[0] = static_cast<char>(b.ie[o + 2]); cc[1] = static_cast<char>(b.ie[o + 3]); best = b.signal_dbm; break; }
  }
}
int map_state(unsigned s) { switch (s) { case NW_STA_SCANNING: return 1; case NW_STA_AUTH: return 2; case NW_STA_ASSOC: case NW_STA_KEYS: return 3; case NW_STA_UP: return 4; default: return 0; } }

int apple80211(bool set, apple80211req &rq) {
  nw_wifi_status st; visible_status(st);
  const int type = rq.req_type;
  // (not on the stack: the largest answer is 4824 bytes)
  union Out { uint8_t raw[5120]; channels_list chans; wcl_channels_info wcl_chans; scan_result res; };
  Out *outp = static_cast<Out *>(IOMallocData(sizeof(Out)));
  if (!outp) return ENOMEM;
  memset(outp, 0, sizeof(Out));
  struct Free { Out *p; ~Free() { IOFreeData(p, sizeof(Out)); } } freeOut{outp};
  Out &out = *outp;
  uint32_t *w = reinterpret_cast<uint32_t *>(out.raw);
  if (set) {
    switch (type) {
    case kPower: {
      uint32_t in[6]; if (copy_in(rq, in, sizeof in)) return EFAULT;
      const bool on = in[2] != 0, was = gPower;
      remember(on ? 'p' : 'P');
      log(6, "PipaAirport: power set %u", in[2]);
      if (!on && was) {
        // Switching the radio off ends the link but is not a choice of network: the daemon also does it while it starts, so an
        // unattended join (pipa-wifi-aj=2) goes on once the radio is back. Joining or leaving by request still ends it.
        const bool keep = gKeepJoin, user = gUserJoin;
        gKeepJoin = false; disconnect_user(); gKeepJoin = keep; gUserJoin = user || !keep;
      }
      gPower = on;
      if (on) {
        nw_wifi_status current;
        nw_wifi_status_get(&current);
        if (!was || gKeepJoin || current.state < NW_STA_AUTH) gLinkSuppressed = false;
        // Allow auto-join / reconnect after an explicit off->on power cycle if no daemon join is active.
        if (!was && !gJoinPending && current.state < NW_STA_AUTH) gUserJoin = false;
      }
      nw_wifi_power(gPower); pipa_wifi_wake(); post_event(kEvPowerChanged, nullptr, 0); return 0;
    }
    case kScanReq: case kScanReqMultiple: {
      if (!gPower) return ENETDOWN;
      if (gLinkSuppressed) {
        nw_wifi_status current; nw_wifi_status_get(&current);
        if (current.state >= NW_STA_AUTH) return EBUSY; // preserve pending teardown
      }
      // The channels asked for go with it (WifiScan.h sheng_wifi_scan_frequencies): every band took longer than the scan is waited for.
      uint32_t ssidLength = 0, scanType = 0, frequencies = 0, mhz[SHENG_WIFI_SCAN_FREQUENCIES]; const uint8_t *ssid = nullptr;
      if (type == kScanReq) {
        const uint32_t copied = SHENG_WIFI_SCAN_ONE_CHANNELS + SHENG_WIFI_SCAN_CHANNELS_READ * SHENG_WIFI_SCAN_CHANNEL_ENTRY;
        if (copy_in(rq, out.raw, copied)) return EFAULT;
        memcpy(&ssidLength, out.raw + 16, 4); ssid = out.raw + 20; memcpy(&scanType, out.raw + 0x34, 4);
        frequencies = sheng_wifi_scan_frequencies(out.raw, rq.req_len < copied ? rq.req_len : copied, SHENG_WIFI_SCAN_ONE_CHANNEL_COUNT,
                                                  SHENG_WIFI_SCAN_ONE_CHANNELS, mhz);
      } else {
        // Names the networks (WifiScan.h): what airportd sends for a saved network it counts as hidden. The names stay in out.raw,
        // behind the channels read.
        const uint32_t copied = SHENG_WIFI_SCAN_MULTIPLE_CHANNELS + SHENG_WIFI_SCAN_CHANNELS_READ * SHENG_WIFI_SCAN_CHANNEL_ENTRY;
        static_assert(0x600 >= SHENG_WIFI_SCAN_MULTIPLE_CHANNELS + SHENG_WIFI_SCAN_CHANNELS_READ * SHENG_WIFI_SCAN_CHANNEL_ENTRY &&
                      0x600 + sizeof(sheng_wifi_scan_multiple) <= sizeof(Out), "parsed names fit behind the request");
        if (copy_in(rq, out.raw, copied)) return EFAULT;
        sheng_wifi_scan_multiple *names = reinterpret_cast<sheng_wifi_scan_multiple *>(out.raw + 0x600);
        const uint32_t held = rq.req_len < copied ? rq.req_len : copied;
        const int bad = sheng_wifi_scan_multiple_parse(out.raw, held, names);
        if (!bad) frequencies = sheng_wifi_scan_frequencies(out.raw, held, SHENG_WIFI_SCAN_MULTIPLE_CHANNEL_COUNT, SHENG_WIFI_SCAN_MULTIPLE_CHANNELS, mhz);
        if (bad) return EINVAL;
        scanType = names->scan_type; sheng_wifi_scan_multiple_target(names, &ssid, &ssidLength);
      }
      { static unsigned said; if (said++ < 16) log(6, "PipaAirport: scan request: scan type %u, ssid length %u, %d networks held", scanType, ssidLength, nw_wifi_bss_count()); }
      const uint64_t now = continuous_ms();
      // Auto-clear stale in-flight scan flag (> 12 s) so a dropped firmware scan-done callback can never wedge airportd.
      if (__atomic_load_n(&gScanning, __ATOMIC_ACQUIRE) && gScanStartedMs && (now - gScanStartedMs) > 12000ull) {
        __atomic_store_n(&gScanning, 0u, __ATOMIC_RELEASE);
        log(6, "PipaAirport: cleared stale in-flight scan after %llu ms", static_cast<unsigned long long>(now - gScanStartedMs));
      }
      // The held results are asked for: reset cursor and deliver kEvScanDone asynchronously (50 ms) so macOS 27
      // airportd / CWWiFiClient never hangs waiting for scan completion on kScanTypeCached.
      if (scanType == kScanTypeCached && nw_wifi_bss_count() > 0) {
        if (!gCachedScan) gCachedScan = thread_call_allocate(cached_scan_done, nullptr);
        gScanStartedMs = now;
        __atomic_store_n(&gScanning, 1u, __ATOMIC_RELEASE);
        gScanCursor = 0; gResultsShown = 24;
        uint64_t at; clock_interval_to_deadline(50, kMillisecondScale, &at);
        thread_call_enter_delayed(gCachedScan, at);
        return 0;
      }
      // A join under way or a new link keeps the channel: off it the access point's handshake frames and the DHCP answers are missed. On
      // a settled link the scan goes on the air unless its channels were just there (WifiScanPolicy.h). Otherwise the daemon gets the
      // held results.
      if (st.state != NW_STA_UP) gLinkUpMs = 0; else if (!gLinkUpMs) gLinkUpMs = now;
      const sheng_wifi_link link = st.state == NW_STA_UP ? ShengWifiLinkUp : st.state >= NW_STA_AUTH ? ShengWifiLinkJoining : ShengWifiLinkNone;
      if (!sheng_wifi_scan_on_air(&gAir, link, now - gLinkUpMs, nw_wifi_bss_count() > 0, mhz, frequencies, now)) {
        if (!gCachedScan) gCachedScan = thread_call_allocate(cached_scan_done, nullptr);
        static unsigned answered; if (++answered <= 8 || answered % 64 == 0) log(6, "PipaAirport: scan %u while joined: answered from the cache", answered);
        gScanStartedMs = now; __atomic_store_n(&gScanning, 1u, __ATOMIC_RELEASE); gScanCursor = 0; gResultsShown = 24;
        uint64_t at; clock_interval_to_deadline(250, kMillisecondScale, &at); thread_call_enter_delayed(gCachedScan, at); return 0; }
      // (a request that meets a scan under way is merged into it by the module, and its own channels may not be visited)
      const bool merged = __atomic_load_n(&gScanning, __ATOMIC_ACQUIRE) != 0;
      gScanStartedMs = now;
      __atomic_store_n(&gScanning, 1u, __ATOMIC_RELEASE); gScanCursor = 0; gResultsShown = link == ShengWifiLinkNone ? 0 : 24;
      int result = nw_wifi_scan_frequencies(ssid && ssidLength && ssidLength <= 32 ? ssid : nullptr, ssid && ssidLength <= 32 ? ssidLength : 0,
                                            frequencies ? mhz : nullptr, frequencies);
      if (result) { __atomic_store_n(&gScanning, 0u, __ATOMIC_RELEASE); return ENETDOWN; }
      if (!merged) sheng_wifi_air_mark(&gAir, mhz, frequencies, now);
      pipa_wifi_wake(); return 0; }
    case kAssociate: {
      assoc_parameters a{};
      struct Clear { assoc_parameters &p; ~Clear() { memset(&p, 0, sizeof p); } } clear{a};
      int error = copy_association(rq, a); if (error) return error;
      if (!a.ssid_length || a.ssid_length > 32 || a.key_length > 64) return EINVAL;
      // The station accepts open networks, WPA passphrases (8..63 chars), 64-hex PSKs, and 32-byte PMKs.
      // Do not silently interpret an unknown cipher as a password or an open network.
      bool validHexPsk = false;
      if (a.key_cipher == 10 && a.key_length == 64) {
        validHexPsk = true;
        for (unsigned i = 0; i < 64 && validHexPsk; ++i) {
          const uint8_t c = a.key[i];
          validHexPsk = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        }
      }
      if (a.key_length && !((a.key_cipher == 6 && a.key_length == 32) ||
                            (a.key_cipher == 10 && a.key_length >= 8 && a.key_length <= 63) ||
                            validHexPsk)) {
        log(4, "PipaAirport: join rejected (unsupported cipher/key): layout=%u kv=%u cipher=%u klen=%u kflags=0x%x kidx=%u",
            rq.req_len, a.key_version, a.key_cipher, a.key_length, a.key_flags, a.key_index);
        return EINVAL;
      }
      const bool hasBssid = (a.bssid[0] | a.bssid[1] | a.bssid[2] | a.bssid[3] | a.bssid[4] | a.bssid[5]) != 0;
      const bool hasKey = a.key_length != 0 && a.key_length <= 64;
      if (!gPower) return ENETDOWN;
      remember('J');
      gUserJoin = true; gKeepJoin = false;   // from here on the link is the daemon's
      // Consult the physical snapshot too: a just-requested disconnect may not
      // have drained yet, even though getters already report the link as down.
      nw_wifi_status current; nw_wifi_status_get(&current);
      if (current.state >= NW_STA_AUTH) {
        // A matching name does not authenticate the supplied credential.
        // Each explicit request must obtain its own authorization result.
        log(6, "PipaAirport: switching network: draining state %u", current.state);
        int error = drain_disconnect(); if (error) return error;
        if (!gPower) return ENETDOWN;
      }
      char pass[65]; memset(pass, 0, sizeof pass); if (hasKey) memcpy(pass, a.key, a.key_length);
      // cipher 6: the daemon already derived the pairwise master key (32 bytes); the module takes it as 64 hex digits
      unsigned keyLength = a.key_length;
      if (hasKey && a.key_cipher == 6 && a.key_length == 32) { static const char hex[] = "0123456789abcdef"; for (int i = 0; i < 32; i++) { pass[2 * i] = hex[a.key[i] >> 4]; pass[2 * i + 1] = hex[a.key[i] & 15]; } keyLength = 64; }
      gAssocResult = kAssocPending; gAssocModern = rq.req_len == sizeof(assoc_request27);
      gUserJoin = true; gLinkSuppressed = false;
      __atomic_store_n(&gJoinStartedMs, continuous_ms(), __ATOMIC_RELAXED);
      __atomic_store_n(&gJoinPending, true, __ATOMIC_RELEASE);
      log(6, "PipaAirport: join: layout %u, ssid length %u, bssid given %d, key length %u cipher %u", rq.req_len, a.ssid_length, hasBssid, a.key_length, a.key_cipher);
      gKeyed = hasKey; int r = nw_wifi_connect(a.ssid, a.ssid_length, hasBssid ? a.bssid : nullptr, hasKey ? pass : nullptr, hasKey ? keyLength : 0);
      if (!r) pipa_wifi_wake();
      else { gAssocResult = kAssocFailed; __atomic_store_n(&gJoinPending, false, __ATOMIC_RELEASE); }
      memset(pass, 0, sizeof pass); memset(&a, 0, sizeof a);
      return r ? EINVAL : 0; }
    case kDisassociate: case kDeauth: log(6, "PipaAirport: leave"); disconnect_user(); return 0;
    case kPowerSave: {
      uint32_t ps = static_cast<uint32_t>(rq.req_val);
      if (rq.req_len >= sizeof ps && rq.req_data) {
        uint32_t in[2] = {};
        if (copy_in(rq, in, rq.req_len < sizeof in ? rq.req_len : sizeof in)) return EFAULT;
        ps = (rq.req_len >= 8u) ? in[1] : in[0];
      }
      gCachedPowerSave = ps ? 1u : 0u;
      return 0;
    }
    case kScanCacheClear: memset(&gAir, 0, sizeof gAir); return 0;
    case kCountryCode: {
      char in[4] = {};
      if (rq.req_len >= 2 && rq.req_data) {
        if (copy_in(rq, in, sizeof in)) return EFAULT;
      } else if (rq.req_kernel && !rq.req_data) {
        in[0] = static_cast<char>(rq.req_val & 0xff);
        in[1] = static_cast<char>((rq.req_val >> 8) & 0xff);
      }
      auto up = [](char c) -> char { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c; };
      const char c0 = up(in[0]), c1 = up(in[1]);
      if (c0 >= 'A' && c0 <= 'Z' && c1 >= 'A' && c1 <= 'Z') {
        gCachedCountry[0] = c0; gCachedCountry[1] = c1; gCachedCountry[2] = 0;
        log(6, "PipaAirport: countryCode cached %c%c", c0, c1);
      } else if (in[0] == 0 && in[1] == 0) {
        gCachedCountry[0] = 0; gCachedCountry[1] = 0; gCachedCountry[2] = 0;
      }
      return 0;
    }
    case kLocale: {
      uint32_t loc = static_cast<uint32_t>(rq.req_val);
      if (rq.req_len >= sizeof loc && rq.req_data) {
        uint32_t in[2] = {};
        if (copy_in(rq, in, rq.req_len < sizeof in ? rq.req_len : sizeof in)) return EFAULT;
        loc = (rq.req_len >= 8u) ? in[1] : in[0];
      }
      if (loc >= 1u && loc <= 6u) gCachedLocale = loc;
      return 0;
    }
    case kAuthType: {
      uint32_t in[4] = {};
      if (rq.req_len >= 12u && rq.req_data) {
        if (copy_in(rq, in, sizeof in)) return EFAULT;
        gCachedAuthLower = in[1];
        gCachedAuthUpper = in[2];
        gCachedAuthValid = true;
      }
      return 0;
    }
    case kCipherKey: return 0;
    case kAbortScan: {
      if (__atomic_exchange_n(&gScanning, 0u, __ATOMIC_ACQ_REL)) post_event(kEvScanDone, nullptr, 0);
      return 0;
    }
    case kVirtualIfState: return 0;
    case kProtocolCleanupComplete: {
      uint32_t id = static_cast<uint32_t>(rq.req_val);
      if (rq.req_len >= sizeof id && rq.req_data && copy_in(rq, &id, sizeof id)) return EFAULT;
      gLastCleanedConnectionId = id;
      return 0;
    }
    default: return EOPNOTSUPP;
    }
  }
  switch (type) {
  case kPower: {
    w[0] = 1; w[1] = 1; w[2] = gPower && st.state != NW_STA_OFF ? 1 : 0;
#ifdef PIPA_AIRPORT_VERBOSE_DIAG
    static unsigned pwrLogged;
    if (pwrLogged++ < 8) log(6, "PipaAirport: get kPower w=%u,%u,%u gPower=%d state=%u", w[0], w[1], w[2], gPower ? 1 : 0, st.state);
#endif
    return copy_out(rq, w, 24);
  }
  case kState: return answer_value(rq, static_cast<uint32_t>(gPower ? map_state(st.state) : 0));
  case kOpMode: return answer_value(rq, 1);   // station
  case kVirtualIfRole: return answer_value(rq, 0);   // primary physical STA interface (not a virtual AWDL/P2P interface)
  case kVirtualIfParent: return ENOENT;              // en0 has no parent virtual interface
  case kAuthType:
    w[0] = 1;
    w[1] = gCachedAuthValid ? gCachedAuthLower : 1u;
    w[2] = gCachedAuthValid ? gCachedAuthUpper : (gKeyed || joined_keyed(st) ? 0x10u : 0u);
    w[3] = 0;
    return copy_out(rq, w, 16);   // {version, lower: open system, upper: WPA2 personal, extension}
  case kPowerSave: return answer_value(rq, gCachedPowerSave);
  case kCardCaps: sheng_wifi_caps_fill(out.raw); return answer_bytes(rq, out.raw, SHENG_WIFI_CAPS_BYTES);   // WifiScan.h
  case kPhyMode: w[0] = 1; w[1] = 0x1 | 0x2 | 0x4 | 0x8 | 0x10 | 0x20 | 0x40 | 0x80 | 0x100; w[2] = st.state == NW_STA_UP ? network_phy(st) : 0; return copy_out(rq, w, 12);
  case kSsid: if (st.state < NW_STA_ASSOC) return ENOENT; return answer_bytes(rq, st.ssid, st.ssid_len);
  case kBssid: if (st.state < NW_STA_ASSOC) return ENOENT; return answer_bytes(rq, st.bssid, 6);
  case kChannel: if (st.state < NW_STA_AUTH) return ENOENT; w[0] = 1; fill_channel(*reinterpret_cast<channel *>(out.raw + 4), st.freq_mhz); return copy_out(rq, w, 16);
  case kRssi: case kNoise: {   // {version, radios, unit (0: dBm), per chain[4], aggregate, extension per chain[4], its aggregate}
    if (type == kRssi && st.state != NW_STA_UP) return ENOENT;
    const uint32_t v = static_cast<uint32_t>(type == kRssi ? static_cast<int32_t>(st.signal_dbm) : -95);
    w[0] = 1; w[1] = 1; w[2] = 0; for (int i = 3; i < 13; i++) w[i] = v; return copy_out(rq, w, 13 * 4); }
  case kRate: return answer_value(rq, st.state == NW_STA_UP ? st.tx_rate_100kbps / 10 : 0);
  case kMcs: return answer_value(rq, st.state == NW_STA_UP ? 7 : 0);
  case kNss: return answer_value(rq, st.state == NW_STA_UP ? 2 : 0);
  case kTxPower: return answer_value(rq, 15);
  case kDriverVersion: case kHardwareVersion: { const char *v = type == kDriverVersion ? "nativewifi 1" : "QCA6390"; strlcpy(reinterpret_cast<char *>(out.raw), v, 256); return copy_out(rq, out.raw, 256); }
  case kLocale: {
    // Apple80211 locale enum: 1=UNKNOWN, 2=FCC, 3=ETSI, 4=JAPAN, 5=APAC, 6=ROW.
    if (gCachedLocale >= 1u && gCachedLocale <= 6u) return answer_value(rq, gCachedLocale);
    char cc[3];
    country(cc);
    uint32_t loc = 3; // ETSI (covers EG/EU)
    if ((cc[0] == 'U' && cc[1] == 'S') || (cc[0] == 'C' && cc[1] == 'A')) loc = 2;
    else if (cc[0] == 'J' && cc[1] == 'P') loc = 4;
    else if ((cc[0] == 'C' && cc[1] == 'N') || (cc[0] == 'K' && cc[1] == 'R') || (cc[0] == 'A' && cc[1] == 'U')) loc = 5;
    return answer_value(rq, loc);
  }
  case kCountryCode: {
    char cc[3];
    country(cc);
#ifdef PIPA_AIRPORT_VERBOSE_DIAG
    static unsigned ccLogged;
    if (ccLogged++ < 16) {
      log(6, "PipaAirport: countryCode cc=%c%c (bss=%d, req_len=%u, req_data=%d)",
          cc[0], cc[1], nw_wifi_bss_count(), rq.req_len, rq.req_data ? 1 : 0);
    }
#endif
    if (rq.req_kernel && !rq.req_data) {
      // PipaWifiUserClient leaves req_len=0 when room <= 4 and copies min(4, room) bytes from req_val.
      rq.req_val = static_cast<int32_t>(
          static_cast<uint32_t>(static_cast<uint8_t>(cc[0])) |
          (static_cast<uint32_t>(static_cast<uint8_t>(cc[1])) << 8) |
          (static_cast<uint32_t>(static_cast<uint8_t>(cc[2])) << 16));
      return 0;
    }
    return answer_bytes(rq, cc, 3);
  }   // the two letters and a NUL (the daemon asks with a 3-byte buffer)
  case kAssociateResult: return answer_value(rq, static_cast<uint32_t>(gAssocResult));
  case kSupportedChannels: case kHwSupportedChannels: case kChannelsInfo: {
    // 2.4 GHz ch 1-13 (includes ETSI/EG ch 12-13) + 5 GHz UNII-1 (36-48), UNII-2A (52-64), UNII-2C (100-144), UNII-3 (149-165).
    static const uint16_t kSupportedFreqs[] = {
      2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 2467, 2472,
      5180, 5200, 5220, 5240, 5260, 5280, 5300, 5320,
      5500, 5520, 5540, 5560, 5580, 5600, 5620, 5640, 5660, 5680, 5700, 5720,
      5745, 5765, 5785, 5805, 5825
    };
    const unsigned kChanCount = static_cast<unsigned>(sizeof(kSupportedFreqs) / sizeof(kSupportedFreqs[0]));
    if (type == kChannelsInfo) {
      native_channels_info *info = static_cast<native_channels_info *>(IOMallocData(sizeof(native_channels_info)));
      if (!info) return ENOMEM;
      memset(info, 0, sizeof(native_channels_info));
      struct FreeInfo { native_channels_info *p; ~FreeInfo() { IOFreeData(p, sizeof(native_channels_info)); } } freeInfo{info};
      char cc[3];
      country(cc);
      info->country[0] = static_cast<uint8_t>(cc[0]);
      info->country[1] = static_cast<uint8_t>(cc[1]);
      info->country[2] = static_cast<uint8_t>(cc[2]);
      info->count = static_cast<uint16_t>(kChanCount);
      for (unsigned i = 0; i < kChanCount; ++i) {
        const uint16_t f = kSupportedFreqs[i];
        channel ch{};
        fill_channel(ch, f);
        const bool is5g = (f >= 4900);
        const bool isDfs = (f >= 5260 && f <= 5720);
        // Apple80211/Broadcom chanspec band bits: 0x1000 (2.4 GHz), 0x2000 (5 GHz), low byte channel number.
        info->channel_spec[i] = static_cast<uint16_t>((ch.channel & 0xffu) | (is5g ? 0x2000u : 0x1000u));
        info->channel[i] = static_cast<uint8_t>(ch.channel);
        info->indoor[i] = 0;
        info->dfs[i] = isDfs ? 1 : 0;
        info->passive[i] = isDfs ? 1 : 0;
        info->supports_40mhz[i] = (is5g || (f >= 2412 && f <= 2462)) ? 1 : 0;
        info->supports_80mhz[i] = (is5g && f <= 5805) ? 1 : 0;
        info->fw_channel_spec[i] = ch.flags | 0x80u;
        info->channel_bitmap[i] = 1u;
      }
      return copy_out(rq, info, sizeof(native_channels_info));
    }
    out.chans.version = 1; unsigned n = 0;
    for (uint16_t f : kSupportedFreqs) { fill_channel(*reinterpret_cast<channel *>(&out.chans.list[n]), f); out.chans.list[n].flags |= 0x80; n++; }
    out.chans.count = n;
#ifdef PIPA_AIRPORT_VERBOSE_DIAG
    static unsigned chanLogged;
    if (chanLogged++ < 16 && n > 0) {
      log(6, "PipaAirport: supportedChannels type=%d ver=%u count=%u first=(v=%u,ch=%u,fl=0x%x) last=(v=%u,ch=%u,fl=0x%x) req_len=%u",
          type, out.chans.version, out.chans.count,
          out.chans.list[0].version, out.chans.list[0].channel, out.chans.list[0].flags,
          out.chans.list[n - 1].version, out.chans.list[n - 1].channel, out.chans.list[n - 1].flags,
          rq.req_len);
    }
#endif
    return copy_out(rq, &out.chans, sizeof out.chans); }
  case kScanResult: {
    // A held network that has not been heard for a minute is passed over (WifiScanPolicy.h).
    nw_bss_info b; const int count = nw_wifi_bss_count();
    do {
      if (gScanCursor >= static_cast<unsigned>(count) || nw_wifi_bss_get(static_cast<int>(gScanCursor), &b)) { gScanCursor = 0; return EIO; }   // after the last record
      gScanCursor++;
    } while (sheng_wifi_held_stale(b.age_ms));
    fill_result(out.res, b, rq.req_len);
    if (gResultsShown < 24 && gResultLines < 72) { ++gResultsShown; ++gResultLines; log(6, "PipaAirport: scan result %u: %u MHz, %d dBm, name %u bytes", gScanCursor, b.freq_mhz, b.signal_dbm, b.ssid_len); }
    return copy_out(rq, &out.res, sizeof out.res); }
  case kCurrentNetwork: {
    if (st.state < NW_STA_ASSOC) return ENOENT;
    nw_bss_info b; const int count = nw_wifi_bss_count();
    for (int i = 0; i < count; i++) if (!nw_wifi_bss_get(i, &b) && !memcmp(b.bssid, st.bssid, 6)) {
      fill_result(out.res, b, rq.req_len); out.res.rssi = st.signal_dbm;
      out.res.snr = st.signal_dbm > -95 && st.signal_dbm < 0 ? st.signal_dbm + 95 : 0;
      return copy_out(rq, &out.res, sizeof out.res);
    }
    return ENOENT; }
  case kDeviceTypeInDhcpAllow: {
    if (rq.req_len == 0 || !rq.req_data) { rq.req_val = 0; return 0; }
    const uint32_t allow = 0;
    return copy_out(rq, &allow, sizeof allow);
  }
  case kConnectionId: {
    const uint32_t id = st.state == NW_STA_UP ? gConnectionId : 0;
    if (rq.req_len == 0 || !rq.req_data) { rq.req_val = static_cast<int32_t>(id); return 0; }
    return copy_out(rq, &id, sizeof id);
  }
  default: return EOPNOTSUPP;
  }
}

int handle(bool kernel, unsigned long cmd, apple80211req &rq) {
  if (cmd != PIPA_SIOCGA80211 && cmd != PIPA_SIOCSA80211) return EOPNOTSUPP;
  if (!&nw_wifi_status_get || !&nw_wifi_bss_count || !&nw_wifi_bss_get || !&nw_wifi_scan_frequencies || !&nw_wifi_connect ||
      !&nw_wifi_disconnect || !&nw_wifi_power) return ENXIO;
  const bool set = cmd == PIPA_SIOCSA80211;
  const uint32_t len = rq.req_len; const int32_t val = rq.req_val; const int type = rq.req_type;
  const int e = apple80211(set, rq);
  // every request with its answer, for the first few hundred; then all sets, a type's first one, joins, and state changes
  static unsigned shown;
  static int lastAssocErr = -1;
  static int32_t lastAssocVal = -1;
  const bool first = type >= 0 && type < kLoggedMax && !(gLogged[type / 32] & (1u << (type % 32)));
  if (type >= 0 && type < kLoggedMax) gLogged[type / 32] |= 1u << (type % 32);
  bool assocChanged = false;
  if (type == kAssociateResult) {
    if (first || e != 0 || e != lastAssocErr || rq.req_val != lastAssocVal) {
      assocChanged = true;
      lastAssocErr = e;
      lastAssocVal = rq.req_val;
    }
  }
  const bool quietEnoent = !set && e == ENOENT && (type == kSsid || type == kChannel || type == kBssid || type == kRssi || type == kVirtualIfParent || type == kCurrentNetwork);
  const bool errLog = (e != 0) && !quietEnoent;
  if ((shown < 200 && type != kAssociateResult && !quietEnoent) || set || first || type == kAssociate || assocChanged || type == kDisassociate || errLog) {
    ++shown;
    log(6, "PipaAirport: %s %s type %d len %u val %d -> %d (len %u val %d)", kernel ? "uc" : "ioctl", set ? "set" : "get", type, len,
        val, e, rq.req_len, rq.req_val);
  }
  return e;
}
}  // namespace

// An ioctl's request: its data is the caller's memory.
extern "C" int pipa_airport_ioctl(unsigned long cmd, void *arg) {
  apple80211req *rq = static_cast<apple80211req *>(arg);
  rq->req_kernel = 0;   // the caller of an ioctl owns those bytes
  return handle(false, cmd, *rq);
}
// The user client's request: its data is a kernel buffer of capacity bytes.
extern "C" int pipa_airport_request(unsigned long cmd, void *req, void *buffer, uint32_t capacity) {
  apple80211req rq; memcpy(&rq, req, sizeof rq);
  rq.req_kernel = 1; rq.req_data = reinterpret_cast<user_addr_t>(buffer);
  if (rq.req_len > capacity) rq.req_len = capacity;
  if (!rq.req_len) rq.req_data = 0;
  const int e = handle(true, cmd, rq);
  static_cast<apple80211req *>(req)->req_val = rq.req_val; static_cast<apple80211req *>(req)->req_len = rq.req_len;
  return e;
}
extern "C" void pipa_airport_start(unsigned autoJoin) { gKeepJoin = autoJoin == 2; }
extern "C" int pipa_airport_user_join(void) { return gUserJoin ? 1 : 0; }
extern "C" void pipa_airport_history(void) {
  char line[180], ifn[16] = {}; size_t at = 0; line[0] = 0;
  const bool named = pipa_eth_ifname(ifn) != 0;
  for (unsigned i = 0, n = MIN(gHistoryCount, 24u); i < n && at < sizeof line - 10; i++)
    at += static_cast<size_t>(snprintf(line + at, sizeof line - at, " %c@%u", gHistory[i].what ? gHistory[i].what : '?', gHistory[i].at));
  log(6, "PipaAirport: if=%s avail=%u requests %u:%s power=%d hidden=%d user=%d keep=%d",
      named ? ifn : "-", 0u,
      gHistoryCount, line, gPower, gLinkSuppressed, gUserJoin, gKeepJoin);
}
extern "C" int pipa_airport_link_hidden(void) { return !gPower || gLinkSuppressed ? 1 : 0; }
extern "C" void pipa_airport_scan_done(void) { on_scan_done(); }
extern "C" void pipa_airport_connect_done(int result) { on_connect_done(result); }
extern "C" void pipa_airport_link_lost(int reason) { on_link_lost(reason); }
extern "C" void pipa_airport_link_update(const struct nw_wifi_status *status) { on_link_update(status); }
extern "C" void pipa_airport_tick(void) {
  const uint64_t now = continuous_ms();
  // A join must always end: without a completion (or with one that came before the link was up) finish it here.
  if (__atomic_load_n(&gJoinPending, __ATOMIC_ACQUIRE) && now > __atomic_load_n(&gJoinStartedMs, __ATOMIC_RELAXED) + kJoinTimeoutMs) {
    nw_wifi_status st; nw_wifi_status_get(&st);
    const bool up = st.state == NW_STA_UP;
    log(4, "PipaAirport: join watchdog after %llu ms, state %u", static_cast<unsigned long long>(kJoinTimeoutMs), st.state);
    if (!up) nw_wifi_disconnect();
    on_connect_done(up ? NW_RES_OK : NW_RES_TIMEOUT);
  }
  if (now >= gNextStatusMs) {
    gNextStatusMs = now + 120000u;
    pipa_airport_history();
  }
}
#ifdef __clang__
#pragma clang attribute pop
#endif