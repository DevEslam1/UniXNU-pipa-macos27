// SPDX-License-Identifier: BSD-2-Clause-Patent
// Default-off staged bring-up of Xiaomi Pad 6 (pipa, SM8250) Cameras:
//   - Rear Wide (13 MP): OmniVision OV13B10 (`ovti,ov13b10`) on cci0_i2c0 @ 0x10 (fallback 0x36),
//     MCLK0 (GPIO 94, 19.2 MHz), XSHUTDN/reset (GPIO 93, active-low), AVDD GPIO LDO (GPIO 31, active-high),
//     CSIPHY1 (0x0ac6c000, 4-lane D-PHY, 560 MHz) -> CSID0 (0x0acb5200) -> VFE0 (0x0acb4000, Bus WM 23).
//   - Front (8 MP): SK Hynix Hi-846 / Hi-846W (`hynix,hi846`, vendor `pipa_aac_hi846w_front.bin`) on
//     cci1_i2c1 @ 0x20 (fallback 0x21), MCLK3 (GPIO 97, 19.2 MHz), reset (GPIO 109, active-low),
//     AVDD GPIO LDO (GPIO 84, active-high), CSIPHY4 (0x0ac72000, D-PHY) -> CSID2 (0x0acd9200) -> VFE_LITE0
//     (0x0acd9000, Bus WM 0). Downstream DTBO (`dtbo_16.dts`) binds generic `compatible = "qcom,cam-sensor"`.
//
// Boot argument `pipa-camera=<stage>`:
//   0  disabled (default)
//   1  read-only snapshot of GCC camera clocks, camcc GDSCs/RCGs/CBCRs, TLMM camera pins, and (only if
//      TITAN_TOP_GDSC PWR_ON & GCC_CAMERA_AHB active) cci0/cci1 HW_VERSION
//   2  enable GCC camera clocks + TITAN_TOP_GDSC + CAMCC AHB/AXI/CCI/MCLK clocks (19.2 MHz TCXO),
//      configure TLMM CCI/MCLK/AVDD/reset pins, reset & initialize cci0/cci1, probe OV13B10 (0x560d42)
//      and HI846 (0x0846) chip IDs over CCI I2C
//   3  enable IFE_0_GDSC / IFE_1_GDSC + CSIPHY/CSID/VFE clocks, read CSIPHY1/CSIPHY4 3PH HW revision &
//      program verified SM8250 D-PHY lane tables + settle counts, reset & configure CSID0/CSID2 Gen2 RDI0
//      (RAW10 DT=0x2b) and VFE0/VFE_LITE0 Bus WM DMA, and dry-run validate apps SMMU IFE stream IDs
//   4  publish IOKit `PipaCamera` IOService + `PipaCameraUserClient` frame-ring bridge for CoreMediaIO HAL
//
// Safety:
//   - All MMIO polls and CCI queue waits are strictly bounded.
//   - Never touches unclocked CAMSS/CCI registers if TITAN_TOP_GDSC or GCC_CAMERA_AHB fails to come up.
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSharedPtr.h>
#include <pexpert/pexpert.h>
#include "GpuPowerBoard.h"
#include "CameraBoard.h"
#include "ExtraDriversPolicy.h"
#include "PipaCamIsp.h"
#include "PipaOv13b10Tables.h"
#include "PipaCamera.h"
extern "C" uint64_t ml_io_map(uint64_t phys_addr, uint64_t size);
#include "SmmuBypass.h"

extern "C" {
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void IOSleep(unsigned milliseconds);
void IODelay(unsigned microseconds);
uint64_t mach_absolute_time(void);
extern IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                                  uint32_t *readback, uint64_t *router) __attribute__((weak_import));
__attribute__((weak)) void pipa_uvc_start(void) {}
}

char pipa_camera_row[160];
volatile uint32_t pipa_camera_stage_req;
volatile uint32_t pipa_camera_stage_done;
volatile uint32_t pipa_camera_rear_chip_id;
volatile uint32_t pipa_camera_front_chip_id;
volatile uint32_t pipa_camera_csiphy1_ver;
volatile uint32_t pipa_camera_csiphy4_ver;
volatile uint32_t pipa_camera_csid0_ver;
volatile uint32_t pipa_camera_vfe0_ver;
volatile uint32_t pipa_camera_frames_rx;
volatile int pipa_camera_error;

namespace {

constexpr uint32_t kPollLimit = 20000u;

struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
};

struct CamState {
    Region gcc, tlmmNorth, camcc, cci0, cci1;
    Region csiphy1, csiphy4, csid0, csid2, vfe0, vfeLite0, smmu;
    IOLock *lock = nullptr;
    uint32_t activeSensor = CAM_SENSOR_REAR_WIDE;
    bool streaming[CAM_SENSOR_COUNT] = {false, false};
    uint8_t rearAddrFound = 0;
    uint8_t frontAddrFound = 0;
    uint32_t cci0Ver = 0;
    uint32_t cci1Ver = 0;
    uint32_t csid2Ver = 0;
    uint32_t vfeLite0Ver = 0;
    uint32_t smmuValidCount = 0;
    uint32_t titanGdscBefore = 0;
    struct cam_frame_ring rings[CAM_SENSOR_COUNT];
    OSSharedPtr<IOBufferMemoryDescriptor> dmaDesc[CAM_SENSOR_COUNT][2];
    uint8_t *dmaVa[CAM_SENSOR_COUNT][2] = {{nullptr, nullptr}, {nullptr, nullptr}};
    uint64_t dmaPhys[CAM_SENSOR_COUNT][2] = {{0, 0}, {0, 0}};
    uint32_t dmaWidth[CAM_SENSOR_COUNT] = {0, 0};
    uint32_t dmaHeight[CAM_SENSOR_COUNT] = {0, 0};
    uint32_t dmaStride[CAM_SENSOR_COUNT] = {0, 0};
    struct cam_pingpong_dma pingpong[CAM_SENSOR_COUNT];
    bool vfe0IrqAttached = false;
    bool smmuBypassApplied = false;
    bool uvcThreadStarted = false;
};

CamState gCam;
PipaCamera *gService = nullptr;

bool mapRegion(uint64_t phys, uint64_t len, Region &out) {
    if (out.va) return true;
    IODeviceMemory *mem = IODeviceMemory::withRange(phys, len);
    if (!mem) return false;
    out.keep = OSSharedPtr<IOMemoryMap>(mem->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
    mem->release();
    out.va = out.keep ? static_cast<uintptr_t>(out.keep->getVirtualAddress()) : 0;
    return out.va != 0;
}

uint32_t rd32(uintptr_t base, uint32_t reg) {
    return *reinterpret_cast<volatile uint32_t *>(base + reg);
}

void wr32(uintptr_t base, uint32_t reg, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(base + reg) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

void updateRow(const char *note) {
    snprintf(pipa_camera_row, sizeof pipa_camera_row,
             "cam stg=%u/%u err=%d rear=%06x@%02x front=%04x@%02x phy1=%08x csid0=%08x vfe0=%08x sid=%u/8 %s",
             pipa_camera_stage_done, pipa_camera_stage_req, pipa_camera_error,
             pipa_camera_rear_chip_id, gCam.rearAddrFound,
             pipa_camera_front_chip_id, gCam.frontAddrFound,
             pipa_camera_csiphy1_ver, pipa_camera_csid0_ver, pipa_camera_vfe0_ver,
             gCam.smmuValidCount, note ? note : "");
    IOLog("PipaCamera: %s\n", pipa_camera_row);
}

bool enableCbcr(uintptr_t base, uint32_t off) {
    uint32_t v = rd32(base, off);
    wr32(base, off, v | CAMCC_CBCR_ENABLE);
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        if ((rd32(base, off) & CAMCC_CBCR_CLK_OFF) == 0u) return true;
    }
    return false;
}

bool enableGdsc(uintptr_t camccBase, uint32_t gdscrOff) {
    uint32_t v = rd32(camccBase, gdscrOff);
    if (v & CAMCC_GDSCR_PWR_ON) return true;
    wr32(camccBase, gdscrOff, v & ~CAMCC_GDSCR_SW_COLLAPSE);
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        if (rd32(camccBase, gdscrOff) & CAMCC_GDSCR_PWR_ON) return true;
    }
    return false;
}

bool configRcgTcxo(uintptr_t camccBase, uint32_t cmdOff) {
    wr32(camccBase, cmdOff + CAMCC_RCG_CFG_OFF, cam_rcg_cfg_val(1u, CAMCC_SRC_BI_TCXO, 0u));
    uint32_t cmd = rd32(camccBase, cmdOff) | CAMCC_RCG_CMD_UPDATE;
    wr32(camccBase, cmdOff, cmd);
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        if ((rd32(camccBase, cmdOff) & CAMCC_RCG_CMD_UPDATE) == 0u) return true;
    }
    return false;
}

void tlmmConfigPin(uint32_t gpio, uint32_t pull, uint32_t func, uint32_t drv, int oe) {
    wr32(gCam.tlmmNorth.va, cam_tlmm_cfg_off(gpio), cam_tlmm_pack_cfg(pull, func, drv, oe));
}

void tlmmSetOut(uint32_t gpio, int high) {
    wr32(gCam.tlmmNorth.va, cam_tlmm_io_off(gpio), high ? CAM_TLMM_IO_OUT_BIT : 0u);
}

// ---- CCI I2C Master Engine (polled, bounded, exact match to drivers/i2c/busses/i2c-qcom-cci.c) ----
void cciClearIrqs(uintptr_t base, uint32_t mask) {
    wr32(base, CCI_IRQ_CLEAR_0, mask);
    wr32(base, CCI_IRQ_GLOBAL_CLEAR_CMD, 1u);
}

bool cciResetAndInit(uintptr_t base, enum cam_cci_clk_idx clkIdx, enum cam_cci_i2c_mode mode) {
    if (!base) return false;
    const struct cam_cci_hw_params *hw = &cam_cci_timings[clkIdx][mode];
    if (hw->thigh == 0u) return false;

    uint32_t irqMask = CCI_IRQ_M0_RD_DONE | CCI_IRQ_M0_Q0_REPORT | CCI_IRQ_M0_Q1_REPORT
                     | CCI_IRQ_M1_RD_DONE | CCI_IRQ_M1_Q0_REPORT | CCI_IRQ_M1_Q1_REPORT
                     | CCI_IRQ_RST_DONE_ACK | CCI_IRQ_M0_HALT_ACK | CCI_IRQ_M1_HALT_ACK
                     | CCI_IRQ_M0_ERROR | CCI_IRQ_M1_ERROR;
    wr32(base, CCI_IRQ_MASK_0, irqMask);
    cciClearIrqs(base, 0xFFFFFFFFu);

    wr32(base, CCI_RESET_CMD, CCI_RESET_CMD_MASK);
    bool rstOk = false;
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        uint32_t st = rd32(base, CCI_IRQ_STATUS_0);
        if (st & CCI_IRQ_RST_DONE_ACK) {
            cciClearIrqs(base, st);
            rstOk = true;
            break;
        }
    }
    if (!rstOk) return false;

    wr32(base, CCI_IRQ_MASK_0, irqMask);
    for (uint32_t m = 0; m < 2u; ++m) {
        wr32(base, CCI_I2C_Mm_SCL_CTL(m),   ((uint32_t)hw->thigh << 16) | hw->tlow);
        wr32(base, CCI_I2C_Mm_SDA_CTL_0(m), ((uint32_t)hw->tsu_sto << 16) | hw->tsu_sta);
        wr32(base, CCI_I2C_Mm_SDA_CTL_1(m), ((uint32_t)hw->thd_dat << 16) | hw->thd_sta);
        wr32(base, CCI_I2C_Mm_SDA_CTL_2(m), hw->tbuf);
        wr32(base, CCI_I2C_Mm_MISC_CTL(m),
             CCI_I2C_MISC_SCL_STRETCH_EN | ((uint32_t)hw->trdhld << 4) | hw->tsp);
    }
    return true;
}

int cciRunQueue(uintptr_t base, uint8_t master, uint8_t queue) {
    uint32_t cur = rd32(base, CCI_I2C_Mm_Qn_CUR_WCNT(master, queue));
    wr32(base, CCI_I2C_Mm_Qn_EXEC_WCNT(master, queue), cur);
    cciClearIrqs(base, 0xFFFFFFFFu);
    wr32(base, CCI_QUEUE_START, 1u << (master * 2u + queue));

    uint32_t doneMask = (master == 0u)
        ? (CCI_IRQ_M0_RD_DONE | CCI_IRQ_M0_Q0_REPORT | CCI_IRQ_M0_Q1_REPORT)
        : (CCI_IRQ_M1_RD_DONE | CCI_IRQ_M1_Q0_REPORT | CCI_IRQ_M1_Q1_REPORT);
    uint32_t errMask = (master == 0u) ? CCI_IRQ_M0_ERROR : CCI_IRQ_M1_ERROR;

    for (uint32_t i = 0; i < kPollLimit; ++i) {
        uint32_t st = rd32(base, CCI_IRQ_STATUS_0);
        if (st & errMask) {
            cciClearIrqs(base, st);
            wr32(base, CCI_HALT_REQ, (master == 0u) ? CCI_HALT_REQ_M0_Q0Q1 : CCI_HALT_REQ_M1_Q0Q1);
            IODelay(100);
            wr32(base, CCI_RESET_CMD, (master == 0u) ? CCI_RESET_CMD_M0_MASK : CCI_RESET_CMD_M1_MASK);
            return -5;
        }
        if (st & doneMask) {
            cciClearIrqs(base, st);
            return 0;
        }
    }
    return -6;
}

int cciWrite(uintptr_t base, uint8_t master, uint8_t addr7, const uint8_t *buf, uint16_t len) {
    uint32_t words[3] = {0, 0, 0};
    unsigned nw = cam_cci_pack_write_words(buf, len, words, 3u);
    if (nw == 0u) return -1;

    wr32(base, CCI_I2C_Mm_Qn_LOAD_DATA(master, CCI_QUEUE_WRITE), cam_cci_pack_set_param(addr7));
    for (unsigned w = 0u; w < nw; ++w) {
        wr32(base, CCI_I2C_Mm_Qn_LOAD_DATA(master, CCI_QUEUE_WRITE), words[w]);
    }
    wr32(base, CCI_I2C_Mm_Qn_LOAD_DATA(master, CCI_QUEUE_WRITE), cam_cci_pack_report_cmd());
    return cciRunQueue(base, master, CCI_QUEUE_WRITE);
}

int cciReadReg16(uintptr_t base, uint8_t master, uint8_t addr7, uint16_t reg16, uint8_t *out, uint16_t len) {
    if (!base || !out || len == 0u || len > 12u) return -1;
    uint8_t addrBytes[2] = { static_cast<uint8_t>(reg16 >> 8), static_cast<uint8_t>(reg16 & 0xFFu) };
    int rc = cciWrite(base, master, addr7, addrBytes, 2u);
    if (rc != 0) return rc;

    wr32(base, CCI_I2C_Mm_Qn_LOAD_DATA(master, CCI_QUEUE_READ), cam_cci_pack_set_param(addr7));
    wr32(base, CCI_I2C_Mm_Qn_LOAD_DATA(master, CCI_QUEUE_READ), cam_cci_pack_read_cmd(len));
    rc = cciRunQueue(base, master, CCI_QUEUE_READ);
    if (rc != 0) return rc;

    uint32_t wordsRead = rd32(base, CCI_I2C_Mm_READ_BUF_LEVEL(master));
    uint32_t wordsExp = cam_cci_read_words_expected(len);
    if (wordsRead != wordsExp || wordsRead > 4u) return -7;

    uint32_t raw[4] = {0, 0, 0, 0};
    for (uint32_t w = 0; w < wordsRead; ++w) {
        raw[w] = rd32(base, CCI_I2C_Mm_READ_DATA(master));
    }
    return (cam_cci_unpack_read_words(raw, wordsRead, out, len) == len) ? 0 : -8;
}

int cciWriteReg16(uintptr_t base, uint8_t master, uint8_t addr7, uint16_t reg16, uint8_t val) {
    if (!base) return -1;
    uint8_t buf[3] = {
        static_cast<uint8_t>(reg16 >> 8),
        static_cast<uint8_t>(reg16 & 0xFFu),
        val
    };
    return cciWrite(base, master, addr7, buf, 3u);
}

int cciWriteRegTable(uintptr_t base, uint8_t master, uint8_t addr7,
                     const struct pipa_cam_sensor_reg *regs, unsigned count) {
    if (!base || !regs) return -1;
    for (unsigned i = 0; i < count; ++i) {
        int rc;
        if (regs[i].width == 2u) {
            uint8_t buf[4] = {
                static_cast<uint8_t>(regs[i].addr >> 8),
                static_cast<uint8_t>(regs[i].addr & 0xFFu),
                static_cast<uint8_t>(regs[i].val >> 8),
                static_cast<uint8_t>(regs[i].val & 0xFFu)
            };
            rc = cciWrite(base, master, addr7, buf, 4u);
        } else {
            rc = cciWriteReg16(base, master, addr7, regs[i].addr,
                               static_cast<uint8_t>(regs[i].val & 0xFFu));
        }
        if (rc != 0) return rc;
    }
    return 0;
}

// ---- CSIPHY 3PH v1.0 / SM8250 v1.2.1 helpers (camss-csiphy-3ph-1-0.c) ----
uint32_t csiphyReadVersion(uintptr_t base) {
    wr32(base, CSIPHY_CMN_CTRL(6), CSIPHY_CMN_CTRL6_SHOW_REV_ID);
    uint32_t v = (rd32(base, CSIPHY_CMN_STATUS(12)) & 0xFFu)
               | ((rd32(base, CSIPHY_CMN_STATUS(13)) & 0xFFu) << 8)
               | ((rd32(base, CSIPHY_CMN_STATUS(14)) & 0xFFu) << 16)
               | ((rd32(base, CSIPHY_CMN_STATUS(15)) & 0xFFu) << 24);
    return v;
}

void csiphyConfigureSm8250(uintptr_t base, const struct cam_sensor_spec *spec, uint32_t timerClkHz) {
    // Software reset via COMMON_CTRL0 (camss-csiphy-3ph-1-0.c:953-962)
    wr32(base, CSIPHY_CMN_CTRL(0), 0x1u);
    IOSleep(6);
    wr32(base, CSIPHY_CMN_CTRL(0), 0x0u);

    uint8_t settleCnt = cam_csiphy_settle_cnt_calc(spec->link_freq_hz, timerClkHz);
    uint8_t ctrl5 = cam_csiphy_ctrl5_mask(spec->num_lanes, spec->data_lanes);

    wr32(base, CSIPHY_CMN_CTRL(5), ctrl5);
    wr32(base, CSIPHY_CMN_CTRL(6), CSIPHY_CMN_CTRL6_PWRDN_B);
    wr32(base, CSIPHY_CMN_CTRL(7), 0x02u);
    wr32(base, CSIPHY_CMN_CTRL(0), 0x00u);

    for (unsigned i = 0; i < CAM_CSIPHY_SM8250_REG_COUNT; ++i) {
        const struct cam_csiphy_reg_entry *e = &cam_csiphy_sm8250_regs[i];
        if (e->param_type == CAM_CSIPHY_DNP) continue;
        uint32_t val = (e->param_type == CAM_CSIPHY_SETTLE_LOW) ? settleCnt : e->data;
        wr32(base, e->offset, val);
    }

    // Mask all CSIPHY interrupts until frame streaming is enabled
    for (uint32_t r = 11u; r < 22u; ++r) {
        wr32(base, CSIPHY_CMN_CTRL(r), 0u);
    }
}

// ---- CSID Gen2 (`csid480` / `csid-lite480`) helpers (camss-csid-gen2.c) ----
bool csidResetAndConfigRdi0(uintptr_t base, int isLite, const struct cam_sensor_spec *spec) {
    wr32(base, CSID_TOP_IRQ_CLEAR, 1u);
    wr32(base, CSID_IRQ_CMD, 1u);
    wr32(base, CSID_TOP_IRQ_MASK, 1u);
    wr32(base, CSID_IRQ_CMD, 1u);
    wr32(base, CSID_RST_STROBES, CSID_RST_STROBES_PRESERVE);

    bool rstDone = false;
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        uint32_t st = rd32(base, CSID_TOP_IRQ_STATUS);
        if (st & 1u) {
            wr32(base, CSID_TOP_IRQ_CLEAR, st);
            wr32(base, CSID_IRQ_CMD, 1u);
            rstDone = true;
            break;
        }
    }
    if (!rstDone) return false;

    uint32_t rdi0 = cam_csid_rdi_cfg0_off(isLite, 0u);
    wr32(base, rdi0, cam_csid_rdi_cfg0_val(0u, MIPI_CSI2_DT_RAW10, 0u, 0));
    wr32(base, cam_csid_rdi_cfg1_off(isLite, 0u), 2u); // TIMESTAMP_STB_POST_IRQ
    wr32(base, rdi0 + 0x0Cu, 0u); // FRM_DROP_PATTERN
    wr32(base, rdi0 + 0x10u, 1u); // FRM_DROP_PERIOD
    wr32(base, rdi0 + 0x14u, 0u); // IRQ_SUBSAMPLE_PATTERN
    wr32(base, rdi0 + 0x18u, 1u); // IRQ_SUBSAMPLE_PERIOD
    wr32(base, rdi0 + 0x24u, 0u); // RPP_PIX_DROP_PATTERN
    wr32(base, rdi0 + 0x28u, 1u); // RPP_PIX_DROP_PERIOD
    wr32(base, rdi0 + 0x2Cu, 0u); // RPP_LINE_DROP_PATTERN
    wr32(base, rdi0 + 0x30u, 1u); // RPP_LINE_DROP_PERIOD
    wr32(base, cam_csid_rdi_ctrl_off(isLite, 0u), 0u);

    wr32(base, CSID_CSI2_RX_CFG0,
         cam_csid_rx_cfg0_val(spec->num_lanes, spec->lane_assign, spec->csiphy_id, 0));
    wr32(base, CSID_CSI2_RX_CFG1, (1u << 0) | (1u << 6)); // ECC_CORRECTION_EN | MISR_EN
    return true;
}

// ---- VFE 480 (`vfe480` / `vfe-lite480`) helpers (camss-vfe-480.c) ----
bool vfeResetAndArmRdi0(uintptr_t base, int isLite, const struct cam_sensor_spec *spec) {
    uint32_t ackBit = cam_vfe_irq0_reset_ack(isLite);
    wr32(base, cam_vfe_irq_mask0_off(isLite), ackBit);
    wr32(base, cam_vfe_global_reset_off(isLite), cam_vfe_global_reset_val(isLite));

    bool rstDone = false;
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        uint32_t st = rd32(base, cam_vfe_irq_status0_off(isLite));
        if (st & ackBit) {
            wr32(base, cam_vfe_irq_clear0_off(isLite), st);
            wr32(base, cam_vfe_irq_cmd_off(isLite), 1u);
            rstDone = true;
            break;
        }
    }
    if (!rstDone) return false;

    uint8_t wm = cam_vfe_rdi_wm(isLite, 0u);
    uint32_t busBase = cam_vfe_bus_base(isLite);
    uint32_t stride = cam_vfe_raw10_stride(spec->full_width);
    uint32_t frameBytes = stride * spec->full_height;

    wr32(base, busBase + 0x08u, 0x03FFFFFFu); // WM_CGC_OVERRIDE_ALL
    wr32(base, busBase + 0xDCu, 0x0u);        // WM_TEST_BUS_CTRL
    wr32(base, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_FRAME_INCR), frameBytes);
    wr32(base, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_BURST_LIMIT), 0xFu);
    wr32(base, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_IMAGE_CFG_0), VFE480_WM_DEFAULT_WIDTH);
    wr32(base, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_IMAGE_CFG_2), stride);
    wr32(base, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_PACKER_CFG), 0u);
    wr32(base, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_FDROP_PERIOD), 0u);
    wr32(base, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_FDROP_PATTERN), 1u);
    wr32(base, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_IRQ_SUB_PERIOD), 0u);
    wr32(base, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_IRQ_SUB_PATTERN), 1u);
    // Keep WM disabled (bit 0 = 0) until a valid DMA frame buffer is queued at Stage 4
    wr32(base, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_CFG),
         (VFE480_WM_MODE_MIPI_RAW << 16));
    return true;
}

uint32_t smmuRdCb(void *ctx, unsigned off) {
    return rd32(reinterpret_cast<uintptr_t>(ctx), off);
}
void smmuWrCb(void *ctx, unsigned off, uint32_t val) {
    wr32(reinterpret_cast<uintptr_t>(ctx), off, val);
}

void dryRunValidateSmmuStreams(void) {
    if (!mapRegion(CAM_APPS_SMMU_PHYS, CAM_APPS_SMMU_SIZE, gCam.smmu)) return;
    struct smmu_io io = { reinterpret_cast<void *>(gCam.smmu.va), smmuRdCb, smmuWrCb };
    uint32_t ok = 0u;
    for (unsigned i = 0; i < CAM_SMMU_IFE_SID_COUNT; ++i) {
        struct smmu_plan p = smmu_plan_bypass(&io, cam_smmu_ife_sids[i], 0x90000000ULL, 0x02000000ULL);
        if (!p.error) ++ok;
    }
    gCam.smmuValidCount = ok;
}

bool configureSmmuIfeBypass(uint64_t dmaPhys, uint64_t bytes) {
    if (gCam.smmuBypassApplied) return true;
    if (!mapRegion(CAM_APPS_SMMU_PHYS, CAM_APPS_SMMU_SIZE, gCam.smmu)) return false;
    struct smmu_io io = { reinterpret_cast<void *>(gCam.smmu.va), smmuRdCb, smmuWrCb };
    uint32_t ok = 0u;
    for (unsigned i = 0; i < CAM_SMMU_IFE_SID_COUNT; ++i) {
        struct smmu_plan p = smmu_plan_bypass(&io, cam_smmu_ife_sids[i], dmaPhys, bytes);
        if (!p.error && smmu_configure_bypass(&io, &p, cam_smmu_ife_sids[i]) == nullptr) {
            ++ok;
        }
    }
    gCam.smmuValidCount = ok;
    gCam.smmuBypassApplied = (ok > 0u);
    return gCam.smmuBypassApplied;
}

bool ensurePingPongDma(uint32_t idx) {
    if (idx >= CAM_SENSOR_COUNT) return false;
    if (gCam.dmaVa[idx][0] && gCam.dmaVa[idx][1] && gCam.dmaPhys[idx][0] && gCam.dmaPhys[idx][1]) {
        return true;
    }
    uint32_t w = (idx == CAM_SENSOR_REAR_WIDE) ? PIPA_OV13B10_MODE_WIDTH : pipa_camera_sensors[idx].full_width;
    uint32_t h = (idx == CAM_SENSOR_REAR_WIDE) ? PIPA_OV13B10_MODE_HEIGHT : pipa_camera_sensors[idx].full_height;
    uint32_t stride = cam_vfe_raw10_stride(w);
    uint64_t rawBytes = static_cast<uint64_t>(stride) * static_cast<uint64_t>(h);
    size_t allocBytes = static_cast<size_t>((rawBytes + CAM_DMA_ALIGN_BYTES - 1ULL) & ~(CAM_DMA_ALIGN_BYTES - 1ULL));

    for (unsigned b = 0; b < 2u; ++b) {
        IOBufferMemoryDescriptor *md = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
            kernel_task,
            static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
            allocBytes,
            CAM_DMA_PHYS_MASK_40BIT);
        if (!md || md->prepare() != kIOReturnSuccess) {
            if (md) md->release();
            return false;
        }
        uint64_t phys = md->getPhysicalSegment(0, nullptr);
        uint8_t *va = static_cast<uint8_t *>(md->getBytesNoCopy());
        if (!phys || !va) {
            md->complete();
            md->release();
            return false;
        }
        memset(va, 0, allocBytes);
        gCam.dmaDesc[idx][b] = OSSharedPtr<IOBufferMemoryDescriptor>(md, OSNoRetain);
        gCam.dmaPhys[idx][b] = phys;
        gCam.dmaVa[idx][b] = va;
    }
    gCam.dmaWidth[idx] = w;
    gCam.dmaHeight[idx] = h;
    gCam.dmaStride[idx] = stride;
    return cam_pingpong_init(&gCam.pingpong[idx], gCam.dmaPhys[idx][0], gCam.dmaPhys[idx][1],
                             static_cast<uint32_t>(allocBytes)) == 0;
}

void armVfeRdi0Addr(uintptr_t vfeBase, int isLite, uint64_t phys) {
    if (!vfeBase || phys == 0ULL || phys > 0xFFFFFFFFULL) return;
    uint8_t wm = cam_vfe_rdi_wm(isLite, 0u);
    wr32(vfeBase, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_IMAGE_ADDR), static_cast<uint32_t>(phys));
    wr32(vfeBase, cam_vfe_reg_update_off(isLite), cam_vfe_reg_update_rdi_bit(isLite, 0u));
}

bool handleVfe0FrameDone(int fromIrq) {
    if (!gCam.vfe0.va) return false;
    uint32_t st = rd32(gCam.vfe0.va, cam_vfe_irq_status0_off(0));
    if (st == 0u) return false;
    wr32(gCam.vfe0.va, cam_vfe_irq_clear0_off(0), st);
    wr32(gCam.vfe0.va, cam_vfe_irq_cmd_off(0), 1u);
    if (!gCam.streaming[CAM_SENSOR_REAR_WIDE]) return false;
    uint32_t nextIdx = cam_pingpong_complete(&gCam.pingpong[CAM_SENSOR_REAR_WIDE],
                                             mach_absolute_time(), fromIrq);
    armVfeRdi0Addr(gCam.vfe0.va, 0, gCam.pingpong[CAM_SENSOR_REAR_WIDE].phys[nextIdx]);
    pipa_camera_frames_rx = pipa_camera_frames_rx + 1U;
    return true;
}

void vfe0IrqHandler(void *ctx) {
    (void)ctx;
    (void)handleVfe0FrameDone(1);
}

bool attachVfe0Irq(void) {
    if (gCam.vfe0IrqAttached) return true;
    if (!gCam.vfe0.va || &armcpu_spi_attach == nullptr) return false;
    uint32_t readback = 0u;
    uint64_t router = 0u;
    if (armcpu_spi_attach(CAM_VFE0_SPI, false, vfe0IrqHandler, nullptr, &readback, &router) == kIOReturnSuccess) {
        gCam.vfe0IrqAttached = true;
        return true;
    }
    return false;
}

void uvcStartThread(void *arg, int waitResult) {
    (void)arg;
    (void)waitResult;
    IOSleep(4500);
    if (&pipa_uvc_start != nullptr) {
        pipa_uvc_start();
    }
}

int runStage1(void) {
    if (!mapRegion(CAM_GCC_PHYS, CAM_GCC_SIZE, gCam.gcc) ||
        !mapRegion(CAM_TLMM_NORTH_PHYS, CAM_TLMM_TILE_SIZE, gCam.tlmmNorth) ||
        !mapRegion(CAM_CAMCC_PHYS, CAM_CAMCC_SIZE, gCam.camcc)) {
        return -1;
    }
    uint32_t gccAhb = rd32(gCam.gcc.va, GCC_CAMERA_AHB_CBCR);
    uint32_t titanGdsc = 0u;
    // Only touch CAMCC / CCI MMIO in Stage 1 when GCC_CAMERA_AHB is already clocked on (prevents SError/bus hang).
    if ((gccAhb & CAMCC_CBCR_CLK_OFF) == 0u) {
        titanGdsc = rd32(gCam.camcc.va, CAMCC_TITAN_TOP_GDSCR);
    }
    gCam.titanGdscBefore = titanGdsc;

    if (((gccAhb & CAMCC_CBCR_CLK_OFF) == 0u) && (titanGdsc & CAMCC_GDSCR_PWR_ON)) {
        if (mapRegion(CAM_CCI0_PHYS, CAM_CCI_SIZE, gCam.cci0)) {
            gCam.cci0Ver = rd32(gCam.cci0.va, CCI_HW_VERSION);
        }
        if (mapRegion(CAM_CCI1_PHYS, CAM_CCI_SIZE, gCam.cci1)) {
            gCam.cci1Ver = rd32(gCam.cci1.va, CCI_HW_VERSION);
        }
    }
    pipa_camera_stage_done = 1u;
    updateRow("snap");
    return 0;
}

int runStage2(void) {
    if (!mapRegion(CAM_CCI0_PHYS, CAM_CCI_SIZE, gCam.cci0) ||
        !mapRegion(CAM_CCI1_PHYS, CAM_CCI_SIZE, gCam.cci1)) {
        return -10;
    }

    // 1. Enable GCC camera clocks
    if (!enableCbcr(gCam.gcc.va, GCC_CAMERA_AHB_CBCR) ||
        !enableCbcr(gCam.gcc.va, GCC_CAMERA_HF_AXI_CBCR) ||
        !enableCbcr(gCam.gcc.va, GCC_CAMERA_SF_AXI_CBCR) ||
        !enableCbcr(gCam.gcc.va, GCC_CAMERA_XO_CBCR)) {
        return -11;
    }

    // 1b. Vote RPMh VRM rails for OV13B10 (dvdd ldoc3 1.2V, dovdd ldoc1 1.8V) and CAMSS (ldoa5 0.88V, ldoa9 1.2V)
    {
        uint64_t dbVa = ml_io_map(CAM_CMD_DB_BASE, CAM_CMD_DB_SIZE);
        uint64_t rscVa = ml_io_map(CAM_RPMH_RSC_DRV2_BASE, CAM_RPMH_RSC_DRV2_SIZE);
        if (dbVa && rscVa) {
            const uint8_t *db = reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(dbVa));
            volatile uint32_t *drv = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(rscVa));
            auto voteRail = [&](uint32_t baseAddr, uint32_t mv) -> int {
                auto r = [&](uint32_t off) -> uint32_t { return drv[off / 4u]; };
                auto w = [&](uint32_t off, uint32_t v) { drv[off / 4u] = v; __asm__ volatile("dsb sy" ::: "memory"); };
                constexpr uint32_t kTcsBase = 0xd00u, kTcsStride = 672u, kCmdStride = 20u;
                auto tcs = [&](unsigned id, uint32_t reg) -> uint32_t { return kTcsBase + kTcsStride * id + reg; };
                unsigned id = 0;
                for (; id < 2u; ++id) if (r(tcs(id, 0x18u))) break;
                if (id == 2u) return -1;
                const uint32_t addrs[3] = { baseAddr + 0x0u, baseAddr + 0x8u, baseAddr + 0x4u };
                const uint32_t datas[3] = { mv & 0x1fffu, 7u, 1u };
                w(tcs(id, 0x1cu), 0u);
                w(kTcsBase + 0x00u, r(kTcsBase + 0x00u) | (1u << id));
                for (unsigned c = 0; c < 3u; ++c) {
                    w(tcs(id, 0x30u) + kCmdStride * c, 8u | (1u << 16) | (1u << 8));
                    w(tcs(id, 0x34u) + kCmdStride * c, addrs[c]);
                    w(tcs(id, 0x38u) + kCmdStride * c, datas[c]);
                }
                w(tcs(id, 0x1cu), 0x7u);
                uint32_t ctrl = r(tcs(id, 0x14u));
                ctrl &= ~(1u << 24); w(tcs(id, 0x14u), ctrl);
                ctrl &= ~(1u << 16); w(tcs(id, 0x14u), ctrl);
                w(tcs(id, 0x14u), 1u << 16);
                w(tcs(id, 0x14u), (1u << 16) | (1u << 24));
                unsigned polls = 0;
                for (; polls < 2000u && !(r(kTcsBase + 0x04u) & (1u << id)); ++polls) IODelay(5u);
                w(kTcsBase + 0x08u, 1u << id);
                w(tcs(id, 0x1cu), 0u);
                w(kTcsBase + 0x00u, r(kTcsBase + 0x00u) & ~(1u << id));
                return polls < 2000u ? 0 : -2;
            };
            const struct { const char *name; uint32_t mv; } rails[4] = {
                { CAM_VREG_CAMSS_PHY_NAME,  CAM_VREG_CAMSS_PHY_MV },
                { CAM_VREG_CAMSS_PLL_NAME,  CAM_VREG_CAMSS_PLL_MV },
                { CAM_VREG_REAR_DVDD_NAME,  CAM_VREG_REAR_DVDD_MV },
                { CAM_VREG_REAR_DOVDD_NAME, CAM_VREG_REAR_DOVDD_MV },
            };
            for (unsigned i = 0; i < 4u; ++i) {
                gpb_cmd_db_entry e = {};
                if (gpb_cmd_db_find(db, CAM_CMD_DB_SIZE, rails[i].name, &e) == 0 && e.address) {
                    (void)voteRail(e.address, rails[i].mv);
                }
            }
        }
    }

    // 2. Power on TITAN_TOP_GDSC (depends on RPMHPD_MMCX already voted by bootloader/PMGR)
    if (!enableGdsc(gCam.camcc.va, CAMCC_TITAN_TOP_GDSCR)) {
        return -12;
    }

    // 3. Bring up CAMCC AHB/AXI/CCI/MCLK clocks on safe 19.2 MHz BI_TCXO root
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_SLOW_AHB_RCG);
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_CAMNOC_AXI_RCG);
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_CCI_0_RCG);
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_CCI_1_RCG);
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_MCLK0_RCG);
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_MCLK3_RCG);

    if (!enableCbcr(gCam.camcc.va, CAMCC_CPAS_AHB_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_CORE_AHB_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_CAMNOC_AXI_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_CCI_0_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_CCI_1_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_MCLK0_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_MCLK3_CBCR)) {
        return -13;
    }

    // 4. Configure TLMM NORTH pins for CCI0_I2C0, CCI1_I2C1, MCLK0/3, AVDD GPIO LDOs, and active-low resets
    tlmmConfigPin(CAM_GPIO_CCI0_I2C0_SDA, CAM_TLMM_PULL_UP,   CAM_TLMM_FUNC_CCI_I2C,  CAM_TLMM_DRV_4MA, 0);
    tlmmConfigPin(CAM_GPIO_CCI0_I2C0_SCL, CAM_TLMM_PULL_UP,   CAM_TLMM_FUNC_CCI_I2C,  CAM_TLMM_DRV_4MA, 0);
    tlmmConfigPin(CAM_GPIO_CCI1_I2C1_SDA, CAM_TLMM_PULL_UP,   CAM_TLMM_FUNC_CCI_I2C,  CAM_TLMM_DRV_4MA, 0);
    tlmmConfigPin(CAM_GPIO_CCI1_I2C1_SCL, CAM_TLMM_PULL_UP,   CAM_TLMM_FUNC_CCI_I2C,  CAM_TLMM_DRV_4MA, 0);
    tlmmConfigPin(CAM_GPIO_REAR_MCLK0,    CAM_TLMM_PULL_NONE, CAM_TLMM_FUNC_CAM_MCLK, CAM_TLMM_DRV_4MA, 0);
    tlmmConfigPin(CAM_GPIO_FRONT_MCLK3,   CAM_TLMM_PULL_NONE, CAM_TLMM_FUNC_CAM_MCLK, CAM_TLMM_DRV_4MA, 0);

    // Hold both sensors in reset (active-low -> drive LOW), enable AVDD fixed LDOs (135 us ramp -> 2 ms), then release reset
    tlmmConfigPin(CAM_GPIO_REAR_RESET,    CAM_TLMM_PULL_NONE, CAM_TLMM_FUNC_GPIO, CAM_TLMM_DRV_2MA, 1);
    tlmmConfigPin(CAM_GPIO_FRONT_RESET,   CAM_TLMM_PULL_NONE, CAM_TLMM_FUNC_GPIO, CAM_TLMM_DRV_2MA, 1);
    tlmmSetOut(CAM_GPIO_REAR_RESET, 0);
    tlmmSetOut(CAM_GPIO_FRONT_RESET, 0);

    tlmmConfigPin(CAM_GPIO_REAR_VANA_EN,  CAM_TLMM_PULL_NONE, CAM_TLMM_FUNC_GPIO, CAM_TLMM_DRV_2MA, 1);
    tlmmConfigPin(CAM_GPIO_FRONT_VANA_EN, CAM_TLMM_PULL_NONE, CAM_TLMM_FUNC_GPIO, CAM_TLMM_DRV_2MA, 1);
    tlmmSetOut(CAM_GPIO_REAR_VANA_EN, 1);
    tlmmSetOut(CAM_GPIO_FRONT_VANA_EN, 1);
    IOSleep(2);

    tlmmSetOut(CAM_GPIO_REAR_RESET, 1);
    tlmmSetOut(CAM_GPIO_FRONT_RESET, 1);
    IOSleep(6); // OV13B10 requires >= 5 ms after XSHUTDN deassert (ov13b10.c:1234)

    // 5. Reset & init CCI0 and CCI1 at 19.2 MHz Standard mode (100 kHz) for reliable ID probe
    gCam.cci0Ver = rd32(gCam.cci0.va, CCI_HW_VERSION);
    gCam.cci1Ver = rd32(gCam.cci1.va, CCI_HW_VERSION);
    if (!cciResetAndInit(gCam.cci0.va, CAM_CCI_CLK_19_2MHZ, CAM_CCI_MODE_STANDARD) ||
        !cciResetAndInit(gCam.cci1.va, CAM_CCI_CLK_19_2MHZ, CAM_CCI_MODE_STANDARD)) {
        return -14;
    }

    // 6. Probe Rear OV13B10 on cci0_i2c0 (0x10, fallback 0x36): 24-bit BE chip ID at 0x300a == 0x560d42
    const uint8_t rearAddrs[2] = { OV13B10_I2C_ADDR, OV13B10_I2C_ADDR_ALT };
    for (unsigned i = 0; i < 2u; ++i) {
        uint8_t id[3] = {0, 0, 0};
        if (cciReadReg16(gCam.cci0.va, 0u, rearAddrs[i], OV13B10_REG_CHIP_ID, id, 3u) == 0) {
            uint32_t chipId = ((uint32_t)id[0] << 16) | ((uint32_t)id[1] << 8) | id[2];
            pipa_camera_rear_chip_id = chipId;
            gCam.rearAddrFound = rearAddrs[i];
            if (chipId == OV13B10_CHIP_ID) break;
        }
    }

    // 7. Probe Front HI846 on cci1_i2c1 (0x20, fallback 0x21): 0x0f16 (L=0x46), 0x0f17 (H=0x08) -> 0x0846
    const uint8_t frontAddrs[2] = { HI846_I2C_ADDR, HI846_I2C_ADDR_ALT };
    for (unsigned i = 0; i < 2u; ++i) {
        uint8_t lo = 0, hi = 0;
        if (cciReadReg16(gCam.cci1.va, 1u, frontAddrs[i], HI846_REG_CHIP_ID_L, &lo, 1u) == 0 &&
            cciReadReg16(gCam.cci1.va, 1u, frontAddrs[i], HI846_REG_CHIP_ID_H, &hi, 1u) == 0) {
            uint32_t chipId = ((uint32_t)hi << 8) | lo;
            pipa_camera_front_chip_id = chipId;
            gCam.frontAddrFound = frontAddrs[i];
            if (chipId == HI846_CHIP_ID) break;
        }
    }

    pipa_camera_stage_done = 2u;
    updateRow("cci");
    return 0;
}

int runStage3(void) {
    if (!mapRegion(CAM_CSIPHY1_PHYS, CAM_CSIPHY1_SIZE, gCam.csiphy1) ||
        !mapRegion(CAM_CSIPHY4_PHYS, CAM_CSIPHY4_SIZE, gCam.csiphy4) ||
        !mapRegion(CAM_CSID0_PHYS, CAM_CSID_SIZE, gCam.csid0) ||
        !mapRegion(CAM_CSID2_PHYS, CAM_CSID_SIZE, gCam.csid2) ||
        !mapRegion(CAM_VFE0_PHYS, CAM_VFE0_SIZE, gCam.vfe0) ||
        !mapRegion(CAM_VFE_LITE0_PHYS, CAM_VFE_LITE_SIZE, gCam.vfeLite0)) {
        return -20;
    }

    if (!enableGdsc(gCam.camcc.va, CAMCC_IFE_0_GDSCR)) {
        return -21;
    }

    // Bring up CSIPHY1/4 + CSID0/2 + VFE0/VFE_LITE0 clocks (safe 19.2 MHz TCXO root for bring-up)
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_CPHY_RX_RCG);
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_CSI1PHYTIMER_RCG);
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_CSI4PHYTIMER_RCG);
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_IFE_0_RCG);
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_IFE_0_CSID_RCG);
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_IFE_LITE_RCG);
    (void)configRcgTcxo(gCam.camcc.va, CAMCC_IFE_LITE_CSID_RCG);

    if (!enableCbcr(gCam.camcc.va, CAMCC_CSIPHY1_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_CSI1PHYTIMER_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_CSIPHY4_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_CSI4PHYTIMER_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_IFE_0_AHB_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_IFE_0_AXI_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_IFE_0_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_IFE_0_CSID_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_IFE_0_CPHY_RX_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_IFE_0_AREG_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_IFE_LITE_AHB_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_IFE_LITE_AXI_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_IFE_LITE_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_IFE_LITE_CSID_CBCR) ||
        !enableCbcr(gCam.camcc.va, CAMCC_IFE_LITE_CPHY_RX_CBCR)) {
        return -22;
    }

    // Read CSIPHY1 / CSIPHY4 3PH HW revisions and program SM8250 D-PHY lane sequences
    pipa_camera_csiphy1_ver = csiphyReadVersion(gCam.csiphy1.va);
    pipa_camera_csiphy4_ver = csiphyReadVersion(gCam.csiphy4.va);
    csiphyConfigureSm8250(gCam.csiphy1.va, &pipa_camera_sensors[CAM_SENSOR_REAR_WIDE], 19200000u);
    csiphyConfigureSm8250(gCam.csiphy4.va, &pipa_camera_sensors[CAM_SENSOR_FRONT], 19200000u);

    // Read CSID0/CSID2 & VFE0/VFE_LITE0 HW revisions and configure RDI0 RAW10 pipelines
    pipa_camera_csid0_ver = rd32(gCam.csid0.va, CSID_HW_VERSION);
    gCam.csid2Ver         = rd32(gCam.csid2.va, CSID_HW_VERSION);
    pipa_camera_vfe0_ver  = rd32(gCam.vfe0.va, VFE480_HW_VERSION);
    gCam.vfeLite0Ver      = rd32(gCam.vfeLite0.va, VFE480_HW_VERSION);

    if (!csidResetAndConfigRdi0(gCam.csid0.va, 0, &pipa_camera_sensors[CAM_SENSOR_REAR_WIDE]) ||
        !csidResetAndConfigRdi0(gCam.csid2.va, 1, &pipa_camera_sensors[CAM_SENSOR_FRONT])) {
        return -23;
    }
    if (!vfeResetAndArmRdi0(gCam.vfe0.va, 0, &pipa_camera_sensors[CAM_SENSOR_REAR_WIDE]) ||
        !vfeResetAndArmRdi0(gCam.vfeLite0.va, 1, &pipa_camera_sensors[CAM_SENSOR_FRONT])) {
        return -24;
    }

    dryRunValidateSmmuStreams();
    pipa_camera_stage_done = 3u;
    updateRow("camss");
    return 0;
}

} // namespace

// ---- IOKit PipaCamera IOService & PipaCameraUserClient ----
OSDefineMetaClassAndStructors(PipaCamera, IOService)
OSDefineMetaClassAndStructors(PipaCameraUserClient, IOUserClient)

bool PipaCamera::start(IOService *provider) {
    if (provider && !IOService::start(provider)) return false;
    setName("PipaCamera");
    publishTelemetry();
    registerService();
    return true;
}

void PipaCamera::stop(IOService *provider) {
    if (provider) IOService::stop(provider);
}

void PipaCamera::publishTelemetry(void) {
    setProperty("RearSensor", pipa_camera_sensors[CAM_SENSOR_REAR_WIDE].compatible);
    setProperty("FrontSensor", pipa_camera_sensors[CAM_SENSOR_FRONT].compatible);
    setProperty("RearChipID", static_cast<uint64_t>(pipa_camera_rear_chip_id), 32);
    setProperty("FrontChipID", static_cast<uint64_t>(pipa_camera_front_chip_id), 32);
    setProperty("RearI2CAddr", static_cast<uint64_t>(gCam.rearAddrFound), 32);
    setProperty("FrontI2CAddr", static_cast<uint64_t>(gCam.frontAddrFound), 32);
    setProperty("CSIPHY1Version", static_cast<uint64_t>(pipa_camera_csiphy1_ver), 32);
    setProperty("CSIPHY4Version", static_cast<uint64_t>(pipa_camera_csiphy4_ver), 32);
    setProperty("CSID0Version", static_cast<uint64_t>(pipa_camera_csid0_ver), 32);
    setProperty("VFE0Version", static_cast<uint64_t>(pipa_camera_vfe0_ver), 32);
    setProperty("SMMUStreamsValid", static_cast<uint64_t>(gCam.smmuValidCount), 32);
    setProperty("ActiveSensor", static_cast<uint64_t>(gCam.activeSensor), 32);
    setProperty("FramesReceived", static_cast<uint64_t>(pipa_camera_frames_rx), 32);
    setProperty("StageDone", static_cast<uint64_t>(pipa_camera_stage_done), 32);
}

IOReturn PipaCamera::newUserClient(task_t owningTask, void *securityID, UInt32 type,
                                   OSDictionary *properties, IOUserClient **handler) {
    if (!handler) return kIOReturnBadArgument;
    PipaCameraUserClient *client = OSTypeAlloc(PipaCameraUserClient);
    if (!client) return kIOReturnNoMemory;
    if (!client->initWithTask(owningTask, securityID, type, properties) ||
        !client->attach(this) ||
        !client->start(this)) {
        client->release();
        return kIOReturnError;
    }
    *handler = client;
    return kIOReturnSuccess;
}

bool PipaCameraUserClient::initWithTask(task_t owningTask, void *securityToken, UInt32 type,
                                        OSDictionary *properties) {
    if (!IOUserClient::initWithTask(owningTask, securityToken, type, properties)) return false;
    fOwner = nullptr;
    fTask = owningTask;
    return true;
}

bool PipaCameraUserClient::start(IOService *provider) {
    fOwner = OSDynamicCast(PipaCamera, provider);
    if (!fOwner) return false;
    return IOUserClient::start(provider);
}

void PipaCameraUserClient::stop(IOService *provider) {
    fOwner = nullptr;
    IOUserClient::stop(provider);
}

IOReturn PipaCameraUserClient::clientClose(void) {
    terminate();
    return kIOReturnSuccess;
}

IOReturn PipaCameraUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                                              IOExternalMethodDispatch *dispatch, OSObject *target,
                                              void *reference) {
    (void)dispatch;
    (void)target;
    (void)reference;
    if (!fOwner || !args) return kIOReturnNotReady;

    switch (selector) {
    case PIPA_CAM_UC_GET_INFO:
        if (args->scalarOutputCount < 6u) return kIOReturnBadArgument;
        args->scalarOutput[0] = pipa_camera_stage_done;
        args->scalarOutput[1] = pipa_camera_rear_chip_id;
        args->scalarOutput[2] = pipa_camera_front_chip_id;
        args->scalarOutput[3] = gCam.activeSensor;
        args->scalarOutput[4] = pipa_camera_sensors[gCam.activeSensor].full_width;
        args->scalarOutput[5] = pipa_camera_sensors[gCam.activeSensor].full_height;
        return kIOReturnSuccess;

    case PIPA_CAM_UC_SELECT:
        if (args->scalarInputCount < 1u) return kIOReturnBadArgument;
        return (pipa_camera_select_sensor(static_cast<uint32_t>(args->scalarInput[0])) == 0)
             ? kIOReturnSuccess : kIOReturnBadArgument;

    case PIPA_CAM_UC_SET_STREAM: {
        if (args->scalarInputCount < 2u) return kIOReturnBadArgument;
        uint32_t sid = static_cast<uint32_t>(args->scalarInput[0]);
        bool en = args->scalarInput[1] != 0ULL;
        if (sid >= CAM_SENSOR_COUNT || pipa_camera_stage_done < 3u) return kIOReturnBadArgument;
        IOLockLock(gCam.lock);
        gCam.streaming[sid] = en;
        uintptr_t vfeBase = (sid == CAM_SENSOR_REAR_WIDE) ? gCam.vfe0.va : gCam.vfeLite0.va;
        int isLite = pipa_camera_sensors[sid].vfe_is_lite;
        uint8_t wm = cam_vfe_rdi_wm(isLite, 0u);
        uint32_t wmCfg = (VFE480_WM_MODE_MIPI_RAW << 16) | (en ? 1u : 0u);
        if (vfeBase) {
            wr32(vfeBase, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_CFG), wmCfg);
            if (en) wr32(vfeBase, cam_vfe_reg_update_off(isLite), cam_vfe_reg_update_rdi_bit(isLite, 0u));
        }
        IOLockUnlock(gCam.lock);
        fOwner->publishTelemetry();
        return kIOReturnSuccess;
    }

    case PIPA_CAM_UC_ENQUEUE_BUF:
        if (args->scalarInputCount < 3u) return kIOReturnBadArgument;
        return (pipa_camera_submit_frame_buf(static_cast<uint32_t>(args->scalarInput[0]),
                                             args->scalarInput[1],
                                             static_cast<uint32_t>(args->scalarInput[2])) == 0)
             ? kIOReturnSuccess : kIOReturnNoSpace;

    case PIPA_CAM_UC_DEQUEUE_BUF: {
        if (args->scalarInputCount < 1u || args->scalarOutputCount < 4u) return kIOReturnBadArgument;
        struct cam_frame_desc desc;
        if (pipa_camera_dequeue_frame(static_cast<uint32_t>(args->scalarInput[0]), &desc) != 0) {
            return kIOReturnUnderrun;
        }
        args->scalarOutput[0] = desc.phys_addr;
        args->scalarOutput[1] = desc.size_bytes;
        args->scalarOutput[2] = desc.seq;
        args->scalarOutput[3] = desc.timestamp_ns;
        return kIOReturnSuccess;
    }

    case PIPA_CAM_UC_GET_STATS: {
        if (args->scalarInputCount < 1u || args->scalarOutputCount < 4u) return kIOReturnBadArgument;
        uint32_t sid = static_cast<uint32_t>(args->scalarInput[0]);
        if (sid >= CAM_SENSOR_COUNT) return kIOReturnBadArgument;
        IOLockLock(gCam.lock);
        args->scalarOutput[0] = gCam.rings[sid].count;
        args->scalarOutput[1] = gCam.rings[sid].next_seq;
        args->scalarOutput[2] = gCam.rings[sid].dropped;
        args->scalarOutput[3] = gCam.streaming[sid] ? 1ULL : 0ULL;
        IOLockUnlock(gCam.lock);
        return kIOReturnSuccess;
    }

    default:
        return kIOReturnUnsupported;
    }
}

extern "C" int pipa_camera_select_sensor(uint32_t sensor_id) {
    if (sensor_id >= CAM_SENSOR_COUNT || !gCam.lock) return -1;
    IOLockLock(gCam.lock);
    gCam.activeSensor = sensor_id;
    IOLockUnlock(gCam.lock);
    if (gService) gService->publishTelemetry();
    return 0;
}

extern "C" int pipa_camera_submit_frame_buf(uint32_t sensor_id, uint64_t phys_addr, uint32_t size_bytes) {
    if (sensor_id >= CAM_SENSOR_COUNT || pipa_camera_stage_done < 4u || !gCam.lock) return -1;
    const struct cam_sensor_spec *spec = &pipa_camera_sensors[sensor_id];
    uint32_t stride = cam_vfe_raw10_stride(spec->full_width);
    if (size_bytes < stride * spec->full_height) return -2;

    struct cam_frame_desc desc = {
        phys_addr,
        mach_absolute_time(),
        size_bytes,
        stride,
        spec->full_width,
        spec->full_height,
        0u,
        static_cast<uint16_t>(sensor_id),
        0u,
    };

    IOLockLock(gCam.lock);
    int rc = cam_frame_ring_enqueue(&gCam.rings[sensor_id], &desc);
    if (rc == 0) {
        uintptr_t vfeBase = (sensor_id == CAM_SENSOR_REAR_WIDE) ? gCam.vfe0.va : gCam.vfeLite0.va;
        int isLite = spec->vfe_is_lite;
        uint8_t wm = cam_vfe_rdi_wm(isLite, 0u);
        if (vfeBase && (phys_addr <= 0xFFFFFFFFULL)) {
            wr32(vfeBase, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_IMAGE_ADDR),
                 static_cast<uint32_t>(phys_addr));
            wr32(vfeBase, cam_vfe_reg_update_off(isLite), cam_vfe_reg_update_rdi_bit(isLite, 0u));
        }
        pipa_camera_frames_rx = pipa_camera_frames_rx + 1U;
    }
    IOLockUnlock(gCam.lock);
    if (gService) gService->publishTelemetry();
    return rc;
}

extern "C" int pipa_camera_dequeue_frame(uint32_t sensor_id, struct cam_frame_desc *out_desc) {
    if (sensor_id >= CAM_SENSOR_COUNT || !out_desc || !gCam.lock) return -1;
    IOLockLock(gCam.lock);
    int rc = cam_frame_ring_dequeue(&gCam.rings[sensor_id], out_desc);
    IOLockUnlock(gCam.lock);
    return rc;
}

extern "C" int pipa_camera_start_stream(uint32_t idx) {
    if (idx >= CAM_SENSOR_COUNT || pipa_camera_stage_done < 3u || !gCam.lock) return -1;
    const struct cam_sensor_spec *spec = &pipa_camera_sensors[idx];
    IOLockLock(gCam.lock);

    if (!ensurePingPongDma(idx)) {
        IOLockUnlock(gCam.lock);
        return -2;
    }
    uint64_t dmaMin = gCam.dmaPhys[idx][0] < gCam.dmaPhys[idx][1]
                    ? gCam.dmaPhys[idx][0] : gCam.dmaPhys[idx][1];
    (void)configureSmmuIfeBypass(dmaMin, gCam.pingpong[idx].size_bytes);

    int isLite = spec->vfe_is_lite;
    uintptr_t vfeBase = isLite ? gCam.vfeLite0.va : gCam.vfe0.va;
    uint8_t wm = cam_vfe_rdi_wm(isLite, 0u);
    uint32_t stride = gCam.dmaStride[idx];
    uint32_t frameBytes = stride * gCam.dmaHeight[idx];

    if (vfeBase) {
        wr32(vfeBase, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_FRAME_INCR), frameBytes);
        wr32(vfeBase, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_IMAGE_CFG_2), stride);
        armVfeRdi0Addr(vfeBase, isLite, gCam.pingpong[idx].phys[gCam.pingpong[idx].active_idx]);
        uint32_t irqMask = cam_vfe_irq0_bus_top(isLite) | cam_vfe_irq0_reset_ack(isLite);
        wr32(vfeBase, cam_vfe_irq_mask0_off(isLite), irqMask);
        wr32(vfeBase, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_CFG),
             (VFE480_WM_MODE_MIPI_RAW << 16) | 1u);
        wr32(vfeBase, cam_vfe_reg_update_off(isLite), cam_vfe_reg_update_rdi_bit(isLite, 0u));
    }

    if (idx == CAM_SENSOR_REAR_WIDE) {
        (void)attachVfe0Irq();
        uint8_t addr = gCam.rearAddrFound ? gCam.rearAddrFound : OV13B10_I2C_ADDR;
        if (gCam.cci0.va) {
            int rc = cciWriteRegTable(gCam.cci0.va, 0u, addr,
                                      kPipaOv13b10InitRegs, PIPA_OV13B10_INIT_REG_COUNT);
            if (rc == 0) {
                rc = cciWriteRegTable(gCam.cci0.va, 0u, addr,
                                      kPipaOv13b10ModeRegs, PIPA_OV13B10_MODE_REG_COUNT);
            }
            if (rc == 0) {
                struct pipa_cam_sensor_reg on = pipa_ov13b10_stream_on_reg();
                rc = cciWriteReg16(gCam.cci0.va, 0u, addr, on.addr, static_cast<uint8_t>(on.val));
            }
            if (rc != 0) {
                IOLockUnlock(gCam.lock);
                return rc;
            }
        }
    }

    gCam.activeSensor = idx;
    gCam.streaming[idx] = true;
    IOLockUnlock(gCam.lock);
    if (gService) gService->publishTelemetry();
    return 0;
}

extern "C" void pipa_camera_stop_stream(uint32_t idx) {
    if (idx >= CAM_SENSOR_COUNT || !gCam.lock) return;
    IOLockLock(gCam.lock);
    gCam.streaming[idx] = false;

    if (idx == CAM_SENSOR_REAR_WIDE && gCam.cci0.va) {
        uint8_t addr = gCam.rearAddrFound ? gCam.rearAddrFound : OV13B10_I2C_ADDR;
        struct pipa_cam_sensor_reg off = pipa_ov13b10_stream_off_reg();
        (void)cciWriteReg16(gCam.cci0.va, 0u, addr, off.addr, static_cast<uint8_t>(off.val));
    }

    int isLite = pipa_camera_sensors[idx].vfe_is_lite;
    uintptr_t vfeBase = isLite ? gCam.vfeLite0.va : gCam.vfe0.va;
    if (vfeBase) {
        uint8_t wm = cam_vfe_rdi_wm(isLite, 0u);
        wr32(vfeBase, cam_vfe_bus_wm_off(isLite, wm, VFE_WM_F_CFG),
             (VFE480_WM_MODE_MIPI_RAW << 16));
    }
    IOLockUnlock(gCam.lock);
    if (gService) gService->publishTelemetry();
}

extern "C" void pipa_camera_idle(void) {
    for (uint32_t idx = 0u; idx < CAM_SENSOR_COUNT; ++idx) {
        if (gCam.streaming[idx]) {
            pipa_camera_stop_stream(idx);
        }
    }
}

extern "C" int pipa_camera_grab_yuy2(uint32_t idx, uint8_t *yuy2_dst, uint32_t dst_w, uint32_t dst_h,
                                     uint32_t *last_seq, uint32_t timeout_ms) {
    if (idx >= CAM_SENSOR_COUNT || !yuy2_dst || !last_seq || !gCam.lock) return -1;
    if (pipa_cam_yuy2_bytes(dst_w, dst_h) == 0U) return -2;
    if (!gCam.streaming[idx] || !gCam.dmaVa[idx][0] || !gCam.dmaVa[idx][1]) return -3;

    uint32_t waited = 0u;
    const uint32_t stepMs = 2u;
    while (waited <= timeout_ms) {
        if (idx == CAM_SENSOR_REAR_WIDE) {
            (void)handleVfe0FrameDone(0);
        }
        IOLockLock(gCam.lock);
        uint32_t seq = gCam.pingpong[idx].frame_seq;
        uint32_t doneIdx = gCam.pingpong[idx].done_idx & 1U;
        const uint8_t *raw = gCam.dmaVa[idx][doneIdx];
        uint32_t rw = gCam.dmaWidth[idx];
        uint32_t rh = gCam.dmaHeight[idx];
        uint32_t stride = gCam.dmaStride[idx];
        IOLockUnlock(gCam.lock);

        if (seq != *last_seq && raw && rw >= 4U && rh >= 4U) {
            *last_seq = seq;
            return pipa_cam_debayer_raw10_to_yuy2(raw, rw, rh, stride,
                                                  PIPA_CAM_BAYER_BGGR,
                                                  yuy2_dst, dst_w, dst_h);
        }
        if (waited >= timeout_ms) break;
        IOSleep(stepMs);
        waited += stepMs;
    }
    return -4; /* timeout waiting for fresh frame */
}

extern "C" int pipa_camera_set_exposure(uint32_t idx, uint32_t lines) {
    if (idx != CAM_SENSOR_REAR_WIDE || !gCam.cci0.va) return -1;
    uint8_t addr = gCam.rearAddrFound ? gCam.rearAddrFound : OV13B10_I2C_ADDR;
    struct pipa_cam_sensor_reg regs[3];
    pipa_ov13b10_encode_exposure(lines, regs);
    return cciWriteRegTable(gCam.cci0.va, 0u, addr, regs, 3u);
}

extern "C" int pipa_camera_set_gain(uint32_t idx, uint16_t gain_reg) {
    if (idx != CAM_SENSOR_REAR_WIDE || !gCam.cci0.va) return -1;
    uint8_t addr = gCam.rearAddrFound ? gCam.rearAddrFound : OV13B10_I2C_ADDR;
    struct pipa_cam_sensor_reg regs[2];
    pipa_ov13b10_encode_gain(gain_reg, regs);
    return cciWriteRegTable(gCam.cci0.va, 0u, addr, regs, 2u);
}

extern "C" void pipa_camera_probe(void) {
    uint32_t rawReq = 0u, extraArg = 0u;
    int hasExplicit = PE_parse_boot_argn("pipa-camera", &rawReq, sizeof rawReq) != 0;
    PE_parse_boot_argn("pipa-extra", &extraArg, sizeof extraArg);
    uint32_t req = pipa_extra_resolve_stage(PIPA_EXTRA_CAMERA, hasExplicit, rawReq, extraArg);
    pipa_camera_stage_req = req;
    if (req == 0u) return;

    if (!gCam.lock) gCam.lock = IOLockAlloc();
    for (unsigned s = 0; s < CAM_SENSOR_COUNT; ++s) {
        cam_frame_ring_init(&gCam.rings[s]);
    }

    int rc = runStage1();
    if (rc != 0) { pipa_camera_error = rc; updateRow("s1fail"); return; }
    if (req < 2u) return;

    rc = runStage2();
    if (rc != 0) { pipa_camera_error = rc; updateRow("s2fail"); return; }
    if (req < 3u) return;

    rc = runStage3();
    if (rc != 0) { pipa_camera_error = rc; updateRow("s3fail"); return; }
    if (req < 4u) return;

    if (!gService) {
        gService = OSTypeAlloc(PipaCamera);
        if (!gService || !gService->init() || !gService->start(nullptr)) {
            if (gService) { gService->release(); gService = nullptr; }
            pipa_camera_error = -30;
            updateRow("s4fail");
            return;
        }
    } else {
        gService->publishTelemetry();
    }
    pipa_camera_stage_done = 4u;
    updateRow("ready");

    if (!gCam.uvcThreadStarted && &pipa_uvc_start != nullptr) {
        gCam.uvcThreadStarted = true;
        thread_t th = THREAD_NULL;
        if (kernel_thread_start(uvcStartThread, nullptr, &th) == KERN_SUCCESS && th != THREAD_NULL) {
            thread_deallocate(th);
        }
    }
}
