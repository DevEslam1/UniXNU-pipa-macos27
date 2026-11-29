<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Xiaomi Pad 6 (`pipa`, SM8250) Multi-OS Dual-Boot & Partitioning Guide

This guide documents how to safely plan and partition the Xiaomi Pad 6 UFS 3.1 LUN 0 (`/dev/block/sda`, **4096-byte logical sectors**) to multi-boot **HyperOS (Android)**, **Windows on ARM (`woa-pipa`)**, **Mainline Linux ARM64**, and **UniXNU (iPadOS 17 / 26 / 27 or macOS 27)** side by side using `scripts/setup-multiboot.py`.

> **Safety First:** `scripts/setup-multiboot.py` is **`--dry-run` by default** and **never** opens or writes to any `/dev/*` block device (nor inside `/run/media/eslam/linux/woa/`). Always back up your stock GPT (`sgdisk --backup`) and critical partitions (`persist`, `modemst1/2`, `fsg`, `boot_a/b`, `dtbo_a/b`) in TWRP before modifying partition 34 (`userdata`).

## 1. Verified Xiaomi Pad 6 UFS LUN 0 (`sda`) Geometry

Partitions `sda1..sda33` occupy LBAs `0x000000..0x292FFF` (~10.30 GiB) and hold Qualcomm/Xiaomi firmware, `super`, `persist`, `metadata`, and `misc`. **Never delete or move `sda1..sda33`.**

All multi-OS layouts split **only** the stock `sda34` (`userdata`) window:

| Storage SKU | `sda34` First LBA | `sda34` Last LBA | Sector Size | Usable Window | Source |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **128 GB** | `0x293000` | `0x1D387FA` | 4096 B | **106.59 GiB** (`27,940,859` sectors) | `board.toml` `[userdata]` |
| **256 GB** | `0x293000` | `0x3B007FA` | 4096 B | **225.70 GiB** (`59,165,901` sectors) | `woa-pipa/README.md` (`1 GiB esp + 224.7 GiB win`) |

> Tip: Always verify your exact device's `sda34` range in TWRP (`sgdisk --info=34 /dev/block/sda`) and pass `--first-lba` / `--last-lba` if your unit differs.

## 2. Generating a Validated Dry-Run Plan

```bash
# Dual-boot HyperOS + iPadOS 27.0.1 on 128 GB model (dry-run report)
python3 scripts/setup-multiboot.py --storage 128gb --preset dual-android-unixnu --unixnu-os 27

# Triple-boot HyperOS + Windows on ARM + macOS 27.3 on 256 GB model, exporting plan bundle
python3 scripts/setup-multiboot.py \
  --storage 256gb \
  --preset triple-android-woa-unixnu \
  --unixnu-os macos-27 \
  --write-plan ./build/multiboot-plan

# Quad-boot HyperOS + Windows on ARM + Linux + iPadOS 27 on 256 GB model (JSON)
python3 scripts/setup-multiboot.py --storage 256gb --preset quad-all --unixnu-os 27 --json
```

### Preset Summary (All Partitions 1 MiB / 256-Sector Aligned)

| Preset | 128 GB Default Split | 256 GB Default Split |
| :--- | :--- | :--- |
| `dual-android-unixnu` | 512 MiB `PIPAESP` + 40 GiB `userdata` + ~66.1 GiB `unixnu` | 1 GiB `PIPAESP` + 96 GiB `userdata` + ~128.7 GiB `unixnu` |
| `dual-woa-unixnu` | 1 GiB `PIPAESP` + 52 GiB `win` + ~53.6 GiB `unixnu` | 1 GiB `PIPAESP` + 120 GiB `win` + ~104.7 GiB `unixnu` |
| `triple-android-woa-unixnu` | 1 GiB `PIPAESP` + 24 GiB `userdata` + 40 GiB `win` + ~41.6 GiB `unixnu` | 1 GiB `PIPAESP` + 64 GiB `userdata` + 80 GiB `win` + ~80.7 GiB `unixnu` |
| `quad-all` | 1 GiB `PIPAESP` + 20 GiB `userdata` + 36 GiB `win` + 16 GiB `linux_root` + ~33.6 GiB `unixnu` | 1 GiB `PIPAESP` + 48 GiB `userdata` + 72 GiB `win` + 32 GiB `linux_root` + ~72.7 GiB `unixnu` |

## 3. Applying the Plan Safely (Manual Recovery Procedure)

1. Boot TWRP via `fastboot boot twrp-pipa.img` and dump the existing GPT:
   ```sh
   sgdisk --backup=/tmp/pipa-sda-gpt-backup.bin /dev/block/sda
   sgdisk --print /dev/block/sda
   ```
   Copy `/tmp/pipa-sda-gpt-backup.bin` off the tablet via `adb pull`.
2. Review the generated `apply-sgdisk-plan.sh` line by line (confirming every `first_lba >= 0x293000` and partition numbers start at `34`), then run the `sgdisk` commands in TWRP.
3. Format the shared 4K-sector ESP (`sda34`, `PIPAESP`):
   ```sh
   mkfs.fat -F32 -S 4096 -n PIPAESP /dev/block/sda34
   ```
4. Copy the emitted `[userdata]` LBA bounds from `board-userdata-override.toml` into your local `board.toml` (or pass them to `unixnu build userdata`) so UniXNU writes its OS / SystemOS / App APFS container **strictly inside the dedicated `unixnu` partition** without touching Android `userdata`, Windows `win`, or Linux `linux_root`.

## 4. UEFI Boot Menu & OS Switching (`uefi-pipa` + `DarwinBoot`)

The shared `PIPAESP` FAT32 partition hosts all UEFI bootloaders simultaneously:

- **HyperOS (Android):** Stock Qualcomm ABL boots `boot_a`/`boot_b` normally whenever you reboot without `fastboot boot uefi-pipa.img` (or keep `uefi-pipa` in `boot_b` and switch A/B slots via `fastboot set_active`).
- **Windows 11 on ARM (`woa-pipa`):** `\EFI\Microsoft\Boot\bootaa64.efi` selected from the Mu-Silicium `uefi-pipa` boot manager menu (UEFI Mass Storage & BCD installed onto `PIPAESP` + `win`).
- **Mainline Linux ARM64:** `\EFI\Linux\grubaa64.efi` loading `sm8250-xiaomi-pipa.dtb` and mounting `PARTLABEL=linux_root`.
- **UniXNU (`iPadOS 17/26/27` or `macOS 27.3`):** `\EFI\UniXNU\<profile>\DarwinBoot.efi` launched from `uefi-pipa`, reading the kernelcache, ADT (`ipados27.adt` / `macos27.adt`), and APFS root strictly within the planned `unixnu` LBA window.

## 5. Self-Test Verification

```bash
python3 scripts/test-multiboot.py -v
```
