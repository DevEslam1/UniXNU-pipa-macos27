# PipaAth11kWifi

QCA6390 hw2.0 (`ath11k_pci`, PCI `17cb:1101`) Wi-Fi driver component for Xiaomi Pad 6 (`pipa`, SM8250) under UniXNU (macOS 27 / iPadOS).

## Architecture

`PipaAth11kWifi` reuses `UniXNU/Ath12kWifi`'s entire upper wireless stack (`cfg80211`, `mac80211`, `nw_mainline`, `nw_control` / `org.unixnu.wifi.control`, `wpa_supplicant 2.12`, QRTR, QMI, MHI core, and portable AES/CCM/GCM/CMAC/SIV crypto) and replaces only the hardware-specific WCN7850 (`ath12k`) transport layer with QCA6390 (`ath11k_pci`):

- `package/WifiPcieBoard.h`: SM8250 PCIe0 (`0x01c00000` PARF, `0x01c06000` QMP Gen3x1 PHY, `0x60000000` DBI/ELBI, `0x60001000` iATU, `0x60100000` config, `0x60300000` 61 MiB MEM), GCC clocks/GDSC/resets, TLMM NORTH pins (`GPIO 20` `wlan-en`, `GPIO 79` `PERST#`, `GPIO 80` `CLKREQ#`, `GPIO 81` `WAKE#`), RPMh VRM rails (`ldoa5`, `ldoa9`, `smpa4`, `smpa5`, `smpa6`, `smpc8`, `ldoa16`), and `apps_smmu` SIDs (`0x1c00`/`0x1c01`).
- `package/PipaWifiPcie.cpp` / `.h`: Staged XNU/IOKit bring-up driver (`pipa-wifi=<1..5>`) implementing `struct lx_platform` and `struct nw_board` (binary-compatible with `UniXNU/Ath12kWifi/include/nw_abi.h`).
- `drivers/PipaAth11kWifi/src/`:
  - `nw_qca6390_mhi.c`: QCA6390 MHI controller (IPCR CH 20/21 with `auto_queue = true` on CH 21, ER 0 CTRL / ER 1 DATA, 512 KiB SBL/FBC, `RDDM_DUMP_SIZE = 0x420000`).
  - `nw_qca6390_pci.c`: `ath11k_pci` PCIe endpoint shim over `nw_board` (`0x17cb:0x1101`, BAR0, 32-vector MSI, 128-byte MRRS clamp).
  - `nw_qca6390_wifi.c`: `nw_wifi_start`/`nw_wifi_step`/`nw_wifi_stop` entry points wiring `ath11k_pci_init()` into `Ath12kWifi`'s `cfg80211`/`mac80211`/`org.unixnu.wifi.control` runtime.

## Firmware Preparation (Never Committed to Git)

Run `scripts/extract-wifi-firmware.py` to populate `.cache/firmware/wifi/ath11k/QCA6390/hw2.0/` with `amss.bin`, `m3.bin`, and `board-2.bin` (plus `board.bin` fallback and `manifest.json`):

```sh
python3 scripts/extract-wifi-firmware.py \
  --pipa-firmware /run/media/eslam/linux/woa/pipa_firmware \
  --staged /run/media/eslam/linux/woa/staged_drivers/qca6390_wifi_arm64 \
  --out .cache/firmware/wifi
```

## Integration Snippets (for `@repo-boot`)

### `board.toml` (`[kernel]` archives & `[payload]` `kernel_args`)

```toml
# Under [kernel] archives = [ ... ]:
"drivers/PipaAth11kWifi/tools/build-pipa-ath11k.py",

# Under [payload] kernel_args = [ ... ] (default stage 1 = safe read-only snapshot; raise to 5 on hardware test):
"pipa-wifi=1",
```

### `configs/pipa_defconfig`

```kconfig
CONFIG_XNU_PIPA_WIFI=y
CONFIG_XNU_PIPA_ATH11K_ARCHIVE="{tree}/build/pipa-ath11k-wifi/libPipaAth11kWifi.a"
```

## Verification Status

- **Host-verified**: Hardware register/DTS audit against `sm8250.dtsi`, `sm8250-xiaomi-pipa-pipamainline.dts`, `vendor_boot_00.dts`, `gcc-sm8250.c`, `pinctrl-sm8250.c`, `pcie-qcom.c`, and `ath11k`; manifest & ABI parity check (`build-pipa-ath11k.py --check`); firmware extraction & `QCA-ATH11K-BOARD` TLV generation (`extract-wifi-firmware.py --verify`).
- **Pending target toolchain & hardware**: Cross-compiling `libPipaAth11kWifi.a` + `PipaWifiPcie.cpp` with Xcode/Clang arm64 kernel toolchain, and booting `pipa-wifi=1..5` on Xiaomi Pad 6 hardware.
