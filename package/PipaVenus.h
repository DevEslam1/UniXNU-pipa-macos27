// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public kernel interface for Xiaomi Pad 6 (pipa, SM8250) Hardware Video Codec
// (Qualcomm Venus Iris2 / VPU 1.0 @ 0x0aa00000, videocc @ 0x0abf0000, HFI v6xx / v4 wire protocol).
//
// Boot argument: `pipa-venus=<stage>` (default 0 = disabled):
//   1  read-only snapshot of GCC video clocks, videocc (PLL0/GDSCs/CBCRs), and Venus Iris2 wrapper (if on)
//   2  enable GCC video branches, videocc Lucid PLL0 + MVS0 RCG2 + MVS0C/MVS0 GDSCs & clocks + apps_smmu bypass (0x2100/0x2500)
//   3  PIL ELF32 Xtensa firmware load into video_mem (0x86e00000+0x500000) + TZ SCM PAS auth/reset (PAS ID 9)
//      + HFI shared queue table init + Iris2 boot + HFI_CMD_SYS_INIT handshake
//   4  publish `PipaVenus` IOService + `PipaVenusUserClient` bridge (H.264/HEVC/VP9 decode & encode sessions,
//      ETB/FTB DMA submission, SPI 174 / INTID 206 completion drain)
#ifndef PIPA_VENUS_H
#define PIPA_VENUS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Diagnostic telemetry rows for BootRamoops.c / kernel log.
extern char native_venus_rows[4][120];
extern volatile uint32_t native_venus_stage_req;
extern volatile uint32_t native_venus_stage_done;
extern volatile int native_venus_error;
extern volatile uint32_t native_venus_hw_version;
extern volatile uint32_t native_venus_sessions_active;
extern volatile uint32_t native_venus_frames_submitted;
extern volatile uint32_t native_venus_frames_completed;

// Entry point invoked from board late boot when `pipa-venus=<1..4>` is present.
void pipa_venus_probe(void);

// Optional hook to register a pre-loaded squashed `venus.mbn` image (from `.cache/firmware/venus/`)
// before Stage 3 runs. Never commits proprietary firmware into the kernel tree.
void pipa_venus_set_firmware(const uint8_t *data, size_t size);

// PipaVenusUserClient IOConnectCallMethod selectors (Stage 4 VideoToolbox / userspace bridge).
enum pipa_venus_uc_selector {
    PIPA_VENUS_UC_GET_CAPS          = 0,
    PIPA_VENUS_UC_CREATE_SESSION    = 1,
    PIPA_VENUS_UC_CONFIGURE_SESSION = 2,
    PIPA_VENUS_UC_SUBMIT_INPUT      = 3,
    PIPA_VENUS_UC_SUBMIT_OUTPUT     = 4,
    PIPA_VENUS_UC_POLL_COMPLETION   = 5,
    PIPA_VENUS_UC_FLUSH_SESSION     = 6,
    PIPA_VENUS_UC_DESTROY_SESSION   = 7,
    PIPA_VENUS_UC_SELECTOR_COUNT    = 8
};

#ifdef __cplusplus
}
#endif

#endif // PIPA_VENUS_H
