// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public kernel interface for Xiaomi Pad 6 (pipa, SM8250) PCIe0 + QCA6390 staged Wi-Fi bring-up.
// Boot argument: `pipa-wifi=<stage>` (1..5):
//   1  read-only GCC/GDSC/TLMM/PARF snapshot
//   2  RPMh VRM rails + GCC clocks/GDSC/resets + TLMM pins + SM8250 QMP Gen3x1 PCIe0 PHY init
//   3  PERST# deassert + DWC RC/LTSSM training + QCA6390 (0x17cb:0x1101) PCIe enumeration
//   4  BAR0 map + DWC MSI target + PARF BDF->SID + apps_smmu pass-through (0x1c00/0x1c01) + 64 MiB DMA pool
//   5  handoff to PipaAth11kWifi (nw_wifi_set_platform, org.unixnu.wifi.control, nw_wifi_start, en0 TX/RX bridge)
#ifndef PIPA_WIFI_PCIE_H
#define PIPA_WIFI_PCIE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Forward declarations matching UniXNU/Ath12kWifi include/nw_abi.h without requiring its include path for pure board callers.
struct lx_platform;
struct nw_board;
struct __mbuf;

// Diagnostic state exported for BootRamoops.c / kernel log telemetry (mirrors TouchProbe.cpp / GpuProbe.cpp).
extern char native_wifi_rows[6][120];
extern volatile uint32_t native_wifi_stage_req;
extern volatile uint32_t native_wifi_stage_done;
extern volatile int native_wifi_error;
extern volatile uint32_t native_wifi_msi_count;
extern volatile uint32_t native_wifi_irq_delivered;
extern volatile uint32_t native_wifi_netstack_ready;
extern volatile uint32_t native_wifi_wlan_published;

// Entry point invoked from board late boot (e.g. LegacyDisplayProbe.cpp or platform init) when `pipa-wifi=<1..5>`
// or `pipa-netstack=1` is set.
void native_wifi_probe(void);

// Cleanly shut down the Wi-Fi worker and release BAR, MSI, and DMA resources
// following the UniXNU porting teardown order (stop submissions -> stop worker -> release resources).
void pipa_wifi_stop(void);

// Power management hooks and D3cold endpoint-only veto policy (maakiopus 0217).
int pipa_wifi_ep_d3cold_enabled(void);
int pipa_wifi_suspend(void);
int pipa_wifi_resume(void);
int pipa_wifi_recover(void);

// Publish IOService:/IOResources/IONetworkStack stand-in (if not already present) so configd's InterfaceNamer
// marks Plugin:InterfaceNamer="*QUIET*" immediately instead of stalling 5 minutes on "*TIMEOUT*".
void pipa_wifi_publish_netstack(void);

// Publish Darwin IO80211Controller / IONetworkInterface registry entries + DT "wlan" local-mac-address once
// for wifid, SystemConfiguration (SCNetworkInterfaceCopyAll), and MobileGestalt/lsd.
// Returns 1 on initial publish, 0 if already published, negative on invalid arguments or IOKit failure.
int pipa_wifi_publish_wlan_registry(const char *ifname, const uint8_t mac[6]);

// Returns the populated Ath12kWifi/PipaAth11kWifi board & platform callback tables once Stage 4 completes (NULL before).
const struct nw_board *pipa_wifi_board(void);
const struct lx_platform *pipa_wifi_platform(void);

// Firmware provider registration: allows VFS/embedded loader to supply QCA6390 blobs (amss.bin, m3.bin, board-2.bin, wlan_mac.bin).
typedef int (*pipa_wifi_fw_loader_fn)(const char *name, const uint8_t **data, size_t *size);
void pipa_wifi_set_fw_loader(pipa_wifi_fw_loader_fn loader);

// Data-plane & link-state bridge between PipaWifiPcie (ath11k/mac80211) and PipaEthernet (en0 IOEthernetController).
typedef int (*pipa_wifi_pkt_reader_fn)(void *context, size_t offset, void *destination, size_t length);
int pipa_wifi_tx_active(void);
int pipa_wifi_tx_mbuf(struct __mbuf *m);
int pipa_wifi_get_mac(uint8_t mac_out[6]);
const uint8_t *pipa_addon_firmware(const char *name, size_t *size) __attribute__((weak_import));

// Implemented by PipaEthernet.cpp (weakly referenced by PipaWifiPcie.cpp when PipaEthernet is not linked).
void pipa_eth_rx_frame(const uint8_t *eth, size_t len) __attribute__((weak_import));
void pipa_eth_rx_packet(void *context, size_t length, pipa_wifi_pkt_reader_fn reader) __attribute__((weak_import));
void pipa_eth_rx_flush(void) __attribute__((weak_import));
void pipa_eth_set_link(int up, uint64_t speed_bps) __attribute__((weak_import));
void pipa_eth_set_mac(const uint8_t mac[6]) __attribute__((weak_import));
int pipa_eth_apply_mac(void) __attribute__((weak_import));

#ifdef __cplusplus
}
#endif
#endif // PIPA_WIFI_PCIE_H
