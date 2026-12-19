<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Xiaomi Pad 6 (`pipa`) Darwin Userland Shims

Lightweight, host-testable userland shims that connect macOS 27 / iPadOS 26–27 system daemons (`backboardd`, `SpringBoard`, `mediaserverd`, `CoreAudio`, `StatusKitUI`) to `pipa`'s native SM8250 IOKit drivers.

## Architecture & Kernel IOKit Contracts

| Shim Directory | Target Darwin Daemon / Framework | Kernel IOKit Service | Property / Control Contract |
|---|---|---|---|
| `userland-shims/brightness/` | `CoreBrightness` (`BrightnessSystemClient`, `BrightnessSystem`) & `BacklightServicesHost` (`BLSHOSDisplayInterface`) | `PipaBacklight` (`package/PipaBacklight.cpp`, KTZ8866 @ `i2c11:0x11`) | Sets `"brightness"` (`0..2047`), `"brightness-percent"` (`0..100`), `"blank"`, `"dim"`; reads `"Brightness"`. Completes ordered BLS mode transitions to prevent Darwin 27 `BLS CB_DM watchdog` aborts. |
| `userland-shims/statusbar/` | `UIKit` (`_UIStatusBarVisualProvider_*`) & Darwin 27 `StatusKitUI` (`STUIStatusBarVisualProvider_*`) + Battery HUD | `IOPMPowerSource` (`package/NativeBattery.cpp`, PM8150B FG/SMB5, 8840 mAh) | Reads `CurrentCapacity`, `MaxCapacity`, `IsCharging`, `ExternalConnected`, `Voltage`, `InstantAmperage`, `Temperature`, `TimeRemaining`; keeps default `0.0 pt` leading shift on `pipa`'s bezel-camera panel (env-overridable via `PIPA_STATUSBAR_LEADING_SHIFT`). |
| `userland-shims/audio/` | `CoreAudio` / `mediaserverd` `AudioServerPlugIn` (`VirtualAudio.plugin` routes `"Speaker"`, `"Hawking"`, `"Codec"`) | `PipaAudioDevice` (`package/PipaAudio.cpp`, 4x AW88261) & `PipaWcd9380` (`package/PipaWcd9380.cpp`, WCD9380 4x AMIC) | Sets `"volume-percent"`, `"volume-db-tenths"` (`-480..0`, NaN-safe 48 dB curve), `"mute"` on `PipaAudioDevice`; exposes `'MCCs' = 4` (`'imic'`/`'smic'`/`'fmic'`/`'lmic'`) mapped to `"micbias-mask"` & `"capture-active"` on `PipaWcd9380`. |
| `userland-shims/sep/` | `Security` / Keychain / `AppleKeyStore` (maintained alongside Phase 1A) | `AppleKeyStore` / KeyStore shim | See `userland-shims/sep/`. |

## Host Unit Testing (Pure C11, Zero Apple SDK Required)

All pure-C11 core headers (`pipa_brightness_core.h`, `pipa_statusbar_core.h`, `pipa_audio_hal_core.h`) are verified on Linux under GCC 15 (`-std=c11 -O2 -Wall -Wextra -Werror`):

```bash
cc -std=c11 -O2 -Wall -Wextra -Werror -Ipackage -Iuserland-shims \
   package/UserlandShimsTests.c -o /tmp/userland_shims_tests && /tmp/userland_shims_tests
```

## License & Third-Party Attribution Notices

- All files authored in `userland-shims/{brightness,statusbar,audio}/` and `package/UserlandShimsTests.c` are clean-room implementations distributed under **`BSD-2-Clause-Patent`** (matching this repository).
- **HakiOS Attribution (`oosexgang/hakios-xnu-kernel`):**
  The Darwin 26/27 daemon and framework ABI discoveries used here — specifically:
  1. `CoreBrightness` (`DisplayBrightness`, `DisplayBrightnessAuto`) and `BLSHOSDisplayInterface` display-mode transition completion ordering (`components/brightness/inject_backlight.c`, `inject_brightness.c`),
  2. Darwin 27 `STUIStatusBarVisualProvider_*` / `_UIStatusBarVisualProvider_*` `leadingCenteringOffset` re-entrancy handling and `IOPMPowerSource` USB family codes (`components/statusbar/inject_statusbar.c`, `drivers/iokit/BoardBattery.cpp`), and
  3. CoreAudio `AudioServerPlugIn` `VirtualAudio.plugin` device UIDs (`"Speaker"`, `"Hawking"`, `"Codec"`), `'MCCs'` 4-channel input declaration (`'imic'`/`'smic'`/`'fmic'`/`'lmic'`), 48 dB NaN-safe volume curve, and PCM silence detection (`components/audio/audio_plugin.c`, `drivers/board/audio.c`)
  — are informed by **`oosexgang/hakios-xnu-kernel`** (`NOTICE.md`; kernel/userland/components under **APSL-2.0**, `hakios-metal` & tools under **MIT**, `Copyright (c) 2025-2026 the HakiOS authors`). No APSL-2.0 source code was copied verbatim.

> **Audio architecture note (macOS 27)**: Live full-duplex PCM streaming uses `hal/PipaAudioPlugIn.c` -> `ShengAudio` (`package/PipaSoundService.cpp` + `package/PipaSound.cpp`), while `package/PipaAudio.cpp` owns AW88261 I2C/TDM amplifier control and `package/PipaWcd9380.cpp` owns WCD9380 SoundWire/MBHC control. `userland-shims/audio/pipa_audio_hal.c` is retained only for legacy VirtualAudio/iOS control-plane testing.
