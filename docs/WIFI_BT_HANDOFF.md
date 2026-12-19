# Xiaomi Pad 6 (`pipa`) macOS 27.3 — Wi-Fi, Bluetooth, GPU & Touch Handoff

## 1. Environment & Build Rules

- **Repository:** `/run/media/eslam/linux/mac/unixnu-pipa-macos27`
- **Boot image output:** `/run/media/eslam/linux/mac/out/macos-27.3/boot.img` (MUST remain `<= 201,326,592` bytes / `192 MB`)
- **Log reader:** `/run/media/eslam/linux/mac/out/reader.img` (captures `pstore/console-ramoops-0`, `cmdline`, `dmesg` into `PIPALOG` `/dev/sda1` `LOG.BIN`)
- **Fastboot serial / slot:** `7be39ba8` (`boot_b`)
- **Required build environment variable:** `UNIXNU_GOP_FRAMEBUFFER=/tmp/gop_3b1ec23` (detached worktree at `3b1ec23` in `unixnu-deps/UniXNU/drivers/GopFramebuffer`)
- **Protected files / partitions:** Do **not** modify `scripts/make-macos-data-seed-linux.py` or `scripts/make-pipa-adt.py`, and do **not** wipe `userdata` or `Data`.
- **Prelink text budget:** `__PRELINK_TEXT` largest free run is `0x1db750` bytes. Keep cold and diagnostic helpers marked `__attribute__((minsize))`.

## 2. Verified Hardware Progress

- **USB Mouse (`0x3554/0xf55e`), Display & SwPac (`e0a4a45`):** Fixed and verified (`IOUSBHostHIDDevice` async binding, SwPac SMP I-cache race, WindowServer display plist reset).
- **Adreno 650 GPU & Touch (`INTID 240` + Y-flip):** Verified (`usbfix58`: `fence waits calls=21039 timeouts=0`, `submit-to-retire mean 17 ms`; touch `edges1323 reads1323 bad0 recov0 idle0`).
- **Bluetooth (Classic + BLE encrypted) alongside Wi-Fi (`pipa-wifi=5`):** **DONE & VERIFIED (`usbfix63`+)**
  - Root cause of earlier `0x08` / `0x3e` disconnects was **Windows/WOA `amss.bin` (`WLAN.HST.1.0.1.c8-00400`)** clashing with BT RF/coex.
  - Resolved using **mixed firmware**:
    - **Wi-Fi (`.cache/firmware/wifi/ath11k/QCA6390/hw2.0/`):** `linux-firmware` (`amss.bin` `3,628,672` B `WLAN.HST.1.0.1-05266`, `board-2.bin` `231,980` B with `qmi-board-id=255`, `m3.bin` `266,684` B).
    - **BT (`.cache/firmware/bt/`):** stock Android (`htbtfw20.tlv` `188,628` B `0x27ed`, `htnv20.bin` `5,733` B). *(Note: `linux-firmware` BT `0x3ac0` + `5857` B failed `post-NVM HCI_Reset` with `disable logging rx: 00 00 60 14` in `usbfix62`.)*
  - Applied NVM Tags 161 & 162 (`0x01 -> 0x00`) coex patch + `evt=0x13` (`aclAckPkts`) diagnostics in `package/BluetoothBoard.h`, `package/PipaBluetooth.cpp`, `package/BluetoothTests.c`.
  - Verified in `usbfix63`: BLE `ec:82:25:3a:16:a0` and `ec:68:15:9e:1c:1d` complete `evt=0x08 st=0x00 x=0x01` encryption + GATT/ATT with zero `0x3e`/`0x08` disconnects while `pipa-wifi=5` scans 53+ networks.
- **Wi-Fi Radio (`QCA6390` + `ath11k` + `unixnu-wpa_supplicant`):** **DONE & VERIFIED (`usbfix63`–`usbfix75`)**
  - Reaches `stage5 RUNNING ath11k rdy=1 run=1`, `control client connected`, `state=1 result=0 ctl=1`.
  - Captures **63–88 real BSS networks** (`2.4 GHz` + `5 GHz+`, best `-46..-67 dBm`).
  - `countryCode` returns `cc=EG` (`req_len=3`), `supportedChannels` returns `20` valid channels (`type=27 ver=1 count=20 first=(1,1,0x8a) last=(1,165,0x92) req_len=4824`).
  - `get kPower` (`type 19`) returns `w=1,1,1 gPower=1 state=1` (8/8 calls in `usbfix74`).

## 3. Remaining Issue: Wi-Fi Networks Not Listed in System Settings

- **Symptom:** System Settings -> Wi-Fi shows Wi-Fi ON and scanning, but **0 networks appear** and `airportd` sends **0** `type 10` (`kScanReq`), `type 86` (`kScanReqMultiple`), or `type 11` (`kScanResult`) requests.
- **Key findings (`usbfix69`–`usbfix75`):**
  - `networksetup -listallnetworkservices`: `Wi-Fi` (enabled, no `*`)
  - `networksetup -getnetworkserviceenabled Wi-Fi`: `Enabled`
  - `networksetup -listallhardwareports`: `Hardware Port: Wi-Fi`, `Device: en0`, `Ethernet Address: 0e:68:69:ee:ad:9d`
  - `preferences.plist`: `DeviceName=en0`, `Hardware=AirPort`, `Type=Ethernet`, `UserDefinedName=Wi-Fi`
  - `com.apple.airport.preferences.plist`: `Counter=2`, `DeviceUUID=...`, `PreferredOrder=()`, `Version=7200`
  - `Setup:/Network/Interface/en0/AirPort`: `{ JoinMode : Automatic }`
  - `configd[110]`, `airportd[202]`, `unixnu-wpa_supplicant[300]`: all alive with 0 crashes.
  - **However:**
    - `networksetup -setairportpower en0 on` returns `You cannot set Wi-Fi power because all AirPort network services are disabled.`
    - `networksetup -getairportpower en0` returns `Wi-Fi Power (en0): Off (forced)`
    - `scutil` `show State:/Network/Interface/en0/AirPort`: **`No such key`**
    - `scutil` `list State:/Network/Interface/en0/.*`: **only** `subKey [0] = State:/Network/Interface/en0/Link` (`Active : FALSE`).
  - Resetting all 5 plists in `/Library/Preferences/SystemConfiguration/` (`.pipa-wifi-netreset-v3`) did not change this behavior.
  - `package/PipaAirport.cpp` and `package/PipaEthernet.cpp` match commit `e01737e` (where Wi-Fi scanning & manual join worked on `pipa` RAM boot with `en1`).
  - `pipa-eth=1` was tested (`usbfix65`); `pipa-eth` already defaults to `1` in `LegacyDisplayProbe.cpp:657`, so `PipaEthernet` binds `en0` either way.

## 4. Temporary Diagnostic Code Currently in Tree

The current `HEAD` intentionally includes temporary, isolated diagnostics used to capture `usbfix64`–`usbfix75` without terminal access on the tablet. Remove or gate these before a final release commit:

- **`package/BootWatchdogPolicy.c`:**
  - `pipa_klog_sysctl` (`kern.pipa_klog` sysctl for writing userspace diagnostic lines into `console-ramoops-0`)
  - `pipa_install_airport_diag_plist()` (writes `/Library/LaunchDaemons/org.unixnu.airportdiag.plist` to run `ps`/`scutil` diagnostics after boot)
  - `.pipa-wifi-netreset-v3` sentinel bump in `pipa_reset_wifi_net_prefs()` (keep or review as needed)
- **`package/PipaAirport.cpp`:**
  - Bounded diagnostic logs in `on_scan_done()`, `kCountryCode`, `kSupportedChannels`, and `kPower` GET (`get kPower w=...`).

## 5. Last Flashed Build (`boot_b`)

- **`kernel.macho` SHA256:** `b186177eddb4f46992cd443d7065668a96a0311ca3d07e01628b67d601a697ca`
- **`boot.img` size:** `195,753,984` bytes (`<= 201,326,592`)
- **`boot.img` SHA256:** `404e64f6c47e1a0b2649c62698fb5e948acacda91ee1340f1e8cc3d1a55c46b4`
- **Boot args:** includes `pipa-wifi=5 pipa-wifi-aj=1`

## 6. Recommended Next Steps

1. Determine why `airportd[202]` never publishes `State:/Network/Interface/en0/AirPort` in `configd` on `pipa` even though `get kPower` returns `1,1,1`, `event 55` fires, `Wi-Fi` service is `Enabled`, and `Setup:/Network/Interface/en0/AirPort` exists (check `e01737e` vs current `IO80211` / `PipaEthernet` / `PipaAirport` properties and `NativeSandboxGrantProcess`, or test `pipa-wifi-aj=2` + `join.txt` to verify DHCP/DNS/internet on `en0`).
2. Remove the temporary `org.unixnu.airportdiag.plist` / `kern.pipa_klog` diagnostics in `package/BootWatchdogPolicy.c` and noisy diagnostic prints in `package/PipaAirport.cpp` once Wi-Fi UI scanning is resolved.
3. Re-run `python3 scripts/check-pipa.py --board-only` and all C11 host tests (`package/BluetoothTests.c`, `package/WifiPcieTests.c`, `package/PerfPolicyTests.c`).
