// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
// Adreno 650 (a6xx_gen3, chip_id 0x06050002) hardware facts, Mesa a6xx register definitions,
// PM4 type-4/type-7 odd-parity packet builder/decoder, GMEM 3-CCU tiler, UBWC 4.0 layout &
// NC_MODE_CNTL encoders, and A650 gen3 compute/render stream generators for Xiaomi Pad 6 (pipa).
//
// Attribution:
//   - Ported from HakiOS `hakios-metal` (components/metal/plugin/, MIT, Copyright 2025-2026 HakiOS authors)
//     from Adreno 7c+ Gen 3 (a635 / a6xx_gen4) to Adreno 650 (SM8250 / a6xx_gen3).
//   - Register offsets, bitfields, PM4 formulas, and a650 device info verified against Mesa
//     (MIT, Copyright 2013-2026 Rob Clark & Mesa contributors):
//       * src/freedreno/common/freedreno_devices.py (a6xx_base, a6xx_gen3, GPUId(650) L519-550)
//       * src/freedreno/registers/adreno/a6xx.xml & adreno_pm4.xml
//       * src/freedreno/common/freedreno_pm4.h
//   - Board MMIO addresses, GMU, SMMU, and UBWC verified against package/GpuPowerBoard.h,
//     package/A650Gmu.h, package/GpuProbe.cpp L1031-1038, and ref_linux/sm8250.dtsi.
//
// Pure C11/C++17 header — host-compilable and unit-tested by PipaHakiosMetalTests.c.
#ifndef PIPA_A650_METAL_BOARD_H
#define PIPA_A650_METAL_BOARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// 1. SM8250 / Adreno 650 Hardware Identity & MMIO Map
//    Sources: ref_linux/sm8250.dtsi, package/GpuPowerBoard.h L16-30,
//             package/A650Gmu.h L18-21, package/GpuProbe.cpp L1031-1038
// ============================================================================
#define A650_CHIP_ID                    0x06050002u  // DTS qcom,chipid & A650Gmu.h:21
#define A650_GPU_ID                     650u         // Mesa freedreno_devices.py:520 GPUId(650)
#define A650_A6XX_GEN                   3u           // Mesa freedreno_devices.py:523 a6xx_gen3

#define A650_GPU_REG_BASE               0x03d00000ULL  // GpuPowerBoard.h:25 kgsl-3d0@3d00000
#define A650_GPU_REG_SIZE               0x00040000ULL  // GpuPowerBoard.h:26
#define A650_GMU_BASE                   0x03d6a000ULL  // GpuPowerBoard.h:27
#define A650_GMU_SIZE                   0x00030000ULL  // GpuPowerBoard.h:28
#define A650_RSCC_BASE                  0x03de0000ULL  // GpuPowerBoard.h:29
#define A650_RSCC_SIZE                  0x00010000ULL  // GpuPowerBoard.h:30
#define A650_GPUCC_BASE                 0x03d90000ULL  // GpuPowerBoard.h:21
#define A650_SMMU_BASE                  0x03da0000ULL  // GpuPowerBoard.h:23
#define A650_IRQ_SPI                    300u           // GpuPowerBoard.h:16 -> GIC INTID 332
#define A650_IRQ_GIC_INTID              (A650_IRQ_SPI + 32u)

#define A650_MAX_FREQ_HZ                670000000u   // A650Gmu.h:80,88 (pipa.dts gpu-opp-table_v2: 305..670 MHz)
#define A650_AON_CLOCK_HZ               19200000u    // 19.2 MHz CP_ALWAYS_ON_COUNTER

// ============================================================================
// 2. Mesa freedreno_devices.py `a650` + `a6xx_gen3` Device Properties
//    Sources: freedreno_devices.py L110-133 (a6xx_base), L183-210 (a6xx_gen3),
//             L519-550 (GPUId(650)), package/GpuProbe.cpp L1037-1038
// ============================================================================
#define A650_GMEM_SIZE                  (1024u * 1024u + 128u * 1024u)  // 0x120000 (1152 KiB)
#define A650_GMEM_BASE_DEFAULT          0x00000000ULL  // GpuProbe.cpp:1037 (0x1000000 with pipa-gpu-gmem16m=1)
#define A650_GMEM_BASE_16M              0x01000000ULL
#define A650_UCHE_TRAP_BASE             0x0001fffffffff000ULL  // GpuProbe.cpp:1037
#define A650_VA_START                   0x20000000ULL  // GpuProbe.cpp:1037 (client VA window start)
#define A650_VA_SIZE                    0x60000000ULL  // GpuProbe.cpp:1037 (1.5 GiB inside 2 GiB aperture)

#define A650_NUM_CCU                    3u           // freedreno_devices.py:525
#define A650_NUM_SP_CORES               3u           // matches num_ccu on a650
#define A650_TILE_ALIGN_W               96u          // freedreno_devices.py:526 (3 CCUs * 32 px)
#define A650_TILE_ALIGN_H               16u          // freedreno_devices.py:527
#define A650_TILE_MAX_W                 1024u        // freedreno_devices.py:528
#define A650_TILE_MAX_H                 1024u        // freedreno_devices.py:529
#define A650_NUM_VSC_PIPES              32u          // freedreno_devices.py:530
#define A650_CS_SHARED_MEM_SIZE         (32u * 1024u)// freedreno_devices.py:531
#define A650_WAVE_GRANULARITY           2u           // freedreno_devices.py:532
#define A650_FIBERS_PER_SP              (128u * 2u * 16u)  // 4096, freedreno_devices.py:533
#define A650_THREADSIZE_BASE            64u          // A6xxGPUInfo default
#define A650_MAX_WAVES                  16u          // A6xxGPUInfo default
#define A650_REG_SIZE_VEC4              64u          // freedreno_devices.py:184 (a6xx_gen3)
#define A650_INSTR_CACHE_SIZE           127u         // freedreno_devices.py:186 (128 hangs HW)

// Critical a6xx_gen3 vs a6xx_gen4 feature flags (freedreno_devices.py L183-230):
#define A650_HAS_LPAC                   0u           // gen3 has NO LPAC (DO NOT write SP_CS_CNTL_0/1!)
#define A650_SUPPORTS_DOUBLE_THREADSIZE 1u           // a6xx_base L116
#define A650_HAS_DP2ACC                 1u           // a6xx_gen3 L195
#define A650_HAS_TEX_FILTER_CUBIC       1u           // a6xx_gen3 L191
#define A650_HAS_LRZ_FEEDBACK           1u           // a6xx_gen3 L199
#define A650_HAS_EARLY_PREAMBLE         1u           // a6xx_gen3 L202
#define A650_HAS_SCALAR_ALU             1u           // a6xx_gen3 L201
#define A650_HAS_PRED_BIT               1u           // a6xx_gen3 L204
#define A650_HAS_8BPP_UBWC              0u           // a6xx_gen3 L194

// CCU cache geometry (a6xx_base L118-121):
#define A650_SYSMEM_PER_CCU_COLOR_CACHE (64u * 1024u)
#define A650_SYSMEM_PER_CCU_DEPTH_CACHE (64u * 1024u)
#define A650_GMEM_PER_CCU_COLOR_CACHE   (A650_SYSMEM_PER_CCU_COLOR_CACHE / 4u)  // 16 KiB/CCU (QUARTER)
#define A650_GMEM_PER_CCU_DEPTH_CACHE   (A650_SYSMEM_PER_CCU_DEPTH_CACHE / 4u)  // 16 KiB/CCU (QUARTER)
#define A650_GMEM_COLOR_CACHE_TOTAL     (A650_NUM_CCU * A650_GMEM_PER_CCU_COLOR_CACHE)  // 48 KiB (0x0c000)
#define A650_GMEM_DEPTH_CACHE_TOTAL     (A650_NUM_CCU * A650_GMEM_PER_CCU_DEPTH_CACHE)  // 48 KiB (0x0c000)
#define A650_SYSMEM_COLOR_CACHE_TOTAL   (A650_NUM_CCU * A650_SYSMEM_PER_CCU_COLOR_CACHE)// 192 KiB (0x30000)
#define A650_SYSMEM_DEPTH_CACHE_TOTAL   (A650_NUM_CCU * A650_SYSMEM_PER_CCU_DEPTH_CACHE)// 192 KiB (0x30000)
#define A650_GMEM_USABLE_BYTES          (A650_GMEM_SIZE - A650_GMEM_COLOR_CACHE_TOTAL)  // 1104 KiB (0x114000)

// UBWC 4.0 configuration on SM8250 / Adreno 650 (freedreno_devices.py:534, GpuProbe.cpp:1034-1038):
#define A650_HIGHEST_BANK_BIT           16u          // freedreno_devices.py:534 & GpuProbe.cpp:1038
#define A650_UBWC_SWIZZLE               6u           // bit1 (level 2) | bit2 (level 3)
#define A650_MACROTILE_MODE             1u           // 8-channel macrotiles (RBBM_NC_MODE_CNTL=1 on Pad 6)
#define A650_UBWC_VERSION               4u           // UBWC 4.0 (SM8250)

// ============================================================================
// 3. Verified Mesa a6xx.xml Register Dword Offsets
//    Every offset checked directly against Mesa src/freedreno/registers/adreno/a6xx.xml
// ============================================================================
#define A650_REG_RBBM_STATUS            0x0210u  // a6xx.xml / GpuPowerBoard.h:78
#define A650_REG_RBBM_NC_MODE_CNTL      0x0534u  // a6xx.xml:739
#define A650_REG_UCHE_ADDR_MODE_CNTL    0x0e00u  // a6xx.xml:1215
#define A650_REG_UCHE_MODE_CNTL         0x0e01u  // a6xx.xml:1216
#define A650_REG_UCHE_TRAP_BASE         0x0e09u  // a6xx.xml:1221 (64-bit)
#define A650_REG_UCHE_GMEM_RANGE_MIN    0x0e0bu  // a6xx.xml:1223 (64-bit)
#define A650_REG_UCHE_GMEM_RANGE_MAX    0x0e0du  // a6xx.xml:1224 (64-bit)
#define A650_REG_UCHE_UNKNOWN_0E12      0x0e12u  // a6xx.xml:1427
#define A650_REG_GRAS_SC_WIN_SCISSOR_TL 0x80f0u  // a6xx.xml:1936
#define A650_REG_GRAS_SC_WIN_SCISSOR_BR 0x80f1u  // a6xx.xml:1937
#define A650_REG_GRAS_DBG_ECO_CNTL      0x8600u  // a6xx.xml:2226
#define A650_REG_RB_MRT_BASE_ARRAY      0x8820u  // a6xx.xml (stride 8 dwords)
#define A650_REG_RB_MRT_STRIDE          8u
#define A650_REG_RB_MRT_CONTROL(i)      (0x8820u + 8u * (i))
#define A650_REG_RB_MRT_BUF_INFO(i)     (0x8822u + 8u * (i))
#define A650_REG_RB_MRT_PITCH(i)        (0x8823u + 8u * (i))
#define A650_REG_RB_MRT_ARRAY_PITCH(i)  (0x8824u + 8u * (i))
#define A650_REG_RB_MRT_BASE(i)         (0x8825u + 8u * (i))  // 64-bit
#define A650_REG_RB_MRT_BASE_GMEM(i)    (0x8827u + 8u * (i))
#define A650_REG_RB_WINDOW_OFFSET       0x8890u  // a6xx.xml:2554
#define A650_REG_RB_MRT_FLAG_ADDR(i)    (0x8903u + 3u * (i))  // 64-bit, stride 3
#define A650_REG_RB_MRT_FLAG_PITCH(i)   (0x8905u + 3u * (i))
#define A650_REG_RB_RBP_CNTL            0x8e01u  // a6xx.xml:2850
#define A650_REG_RB_DBG_ECO_CNTL        0x8e04u  // a6xx.xml:2852
#define A650_REG_RB_CCU_CNTL            0x8e07u  // a6xx.xml:2857
#define A650_REG_RB_NC_MODE_CNTL        0x8e08u  // a6xx.xml:2892
#define A650_REG_VPC_DBG_ECO_CNTL       0x9600u  // a6xx.xml:3269
#define A650_REG_PC_MODE_CNTL           0x9804u  // a6xx.xml:3312
#define A650_REG_PC_POWER_CNTL          0x9805u  // a6xx.xml:3337
#define A650_REG_VFD_POWER_CNTL         0xa0f8u  // a6xx.xml:3622
#define A650_REG_SP_CS_CTRL_REG0        0xa9b0u  // a6xx.xml.h:9109
#define A650_REG_SP_CS_CTRL_REG1        0xa9b1u  // a6xx.xml.h:9147
#define A650_REG_SP_CS_OBJ_START        0xa9b4u  // a6xx.xml.h:9168 (64-bit)
#define A650_REG_SP_CS_CONFIG           0xa9bbu  // a6xx.xml.h:9204
#define A650_REG_SP_CS_INSTRLEN         0xa9bcu  // a6xx.xml.h:9230
// NOTE: SP_CS_CNTL_0 (0xa9c2) & SP_CS_CNTL_1 (0xa9c3) are gen4 (LPAC) ONLY — NEVER write on A650!
#define A650_REG_SP_CS_CNTL_0_GEN4_ONLY 0xa9c2u
#define A650_REG_SP_CS_CNTL_1_GEN4_ONLY 0xa9c3u
#define A650_REG_SP_MODE_CONTROL        0xab00u  // a6xx.xml.h:9430
#define A650_REG_SP_FS_INSTRLEN         0xab05u  // a6xx.xml.h:9473
#define A650_REG_SP_DBG_ECO_CNTL        0xae00u  // a6xx.xml:4371
#define A650_REG_SP_NC_MODE_CNTL        0xae02u  // a6xx.xml:4374
#define A650_REG_SP_CHICKEN_BITS        0xae03u  // a6xx.xml:4377
#define A650_REG_SP_FLOAT_CNTL          0xae04u  // a6xx.xml:4385
#define A650_REG_TPL1_DBG_ECO_CNTL      0xb600u  // a6xx.xml:4592
#define A650_REG_TPL1_NC_MODE_CNTL      0xb604u  // a6xx.xml:4602
#define A650_REG_HLSQ_CS_CNTL           0xb987u  // a6xx.xml.h:10499
#define A650_REG_HLSQ_CS_NDRANGE_0      0xb990u  // a6xx.xml.h:10644 (7 dwords: 0xb990..0xb996)
#define A650_REG_HLSQ_CS_CNTL_0         0xb997u  // a6xx.xml.h:10725
#define A650_REG_HLSQ_CS_CNTL_1         0xb998u  // a6xx.xml.h:10752
#define A650_REG_HLSQ_CS_KERNEL_GROUP_X 0xb999u  // a6xx.xml.h:10769 (X/Y/Z: 0xb999..0xb99b)
#define A650_REG_HLSQ_DBG_ECO_CNTL      0xbe04u  // a6xx.xml:5016

#define A650_REGID_NONE                 0xfcu    // ir3 INVALID_REG = regid(63, 0)

// Exact 12-entry Adreno 650 raw_magic_regs from Mesa freedreno_devices.py L535-549:
typedef struct a650_reg_val {
    uint32_t reg;
    uint32_t val;
} a650_reg_val_t;

#define A650_MAGIC_REG_COUNT            12u
static const a650_reg_val_t a650_magic_regs[A650_MAGIC_REG_COUNT] = {
    { A650_REG_PC_MODE_CNTL,       0x0000001fu },  // freedreno_devices.py:536
    { A650_REG_PC_POWER_CNTL,      0x00000002u },  // freedreno_devices.py:537 (num_ccu - 1)
    { A650_REG_VFD_POWER_CNTL,     0x00000002u },  // freedreno_devices.py:538 (num_ccu - 1)
    { A650_REG_TPL1_DBG_ECO_CNTL,  0x01008000u },  // freedreno_devices.py:540 (bit 24 cubic fix)
    { A650_REG_GRAS_DBG_ECO_CNTL,  0x00000000u },  // freedreno_devices.py:541
    { A650_REG_SP_CHICKEN_BITS,    0x00001400u },  // freedreno_devices.py:542
    { A650_REG_SP_DBG_ECO_CNTL,    0x01000000u },  // freedreno_devices.py:543
    { A650_REG_HLSQ_DBG_ECO_CNTL,  0x00000000u },  // freedreno_devices.py:544
    { A650_REG_VPC_DBG_ECO_CNTL,   0x02000000u },  // freedreno_devices.py:545
    { A650_REG_UCHE_UNKNOWN_0E12,  0x00000001u },  // freedreno_devices.py:546
    { A650_REG_RB_RBP_CNTL,        0x00000000u },  // freedreno_devices.py:547
    { A650_REG_RB_DBG_ECO_CNTL,    0x04100000u },  // freedreno_devices.py:548
};

// ============================================================================
// 4. PM4 Type-4 & Type-7 Packet Encoder / Decoder (Mesa freedreno_pm4.h / hakios pm4.hpp)
// ============================================================================
#define A650_PM4_TYPE4_TAG              0x40000000u
#define A650_PM4_TYPE7_TAG              0x70000000u
#define A650_PM4_MAX_TYPE4_COUNT        0x7eu
#define A650_PM4_MAX_TYPE7_COUNT        0x3fffu
#define A650_PM4_MAX_IB_WORDS           0x000fffffu  // CP_INDIRECT_BUFFER 20-bit IB_SIZE

enum a650_pm4_opcode {
    A650_CP_NOP                     = 0x10u,
    A650_CP_WAIT_MEM_WRITES         = 0x12u,
    A650_CP_WAIT_FOR_ME             = 0x13u,
    A650_CP_SKIP_IB2_ENABLE_GLOBAL  = 0x1du,
    A650_CP_WAIT_FOR_IDLE           = 0x26u,
    A650_CP_BLIT                    = 0x2cu,
    A650_CP_LOAD_STATE6_GEOM        = 0x32u,
    A650_CP_EXEC_CS                 = 0x33u,
    A650_CP_LOAD_STATE6_FRAG        = 0x34u,
    A650_CP_LOAD_STATE6             = 0x36u,
    A650_CP_DRAW_INDX_OFFSET        = 0x38u,
    A650_CP_WAIT_REG_MEM            = 0x3cu,
    A650_CP_MEM_WRITE               = 0x3du,
    A650_CP_INDIRECT_BUFFER         = 0x3fu,
    A650_CP_EVENT_WRITE             = 0x46u,
    A650_CP_SET_MODE                = 0x63u,
    A650_CP_SET_VISIBILITY_OVERRIDE = 0x64u,
    A650_CP_SET_MARKER              = 0x65u,
    A650_CP_MEM_TO_MEM              = 0x73u,
    A650_CP_MEMCPY                  = 0x75u,
};

enum a650_event_type {
    A650_EVT_CACHE_FLUSH_TS         = 4u,
    A650_EVT_CACHE_FLUSH            = 6u,
    A650_EVT_RB_DONE_TS             = 22u,
    A650_EVT_PC_CCU_INV_DEPTH       = 24u,
    A650_EVT_PC_CCU_INV_COLOR       = 25u,
    A650_EVT_PC_CCU_RESOLVE_TS      = 26u,
    A650_EVT_PC_CCU_FLUSH_DEPTH_TS  = 28u,
    A650_EVT_PC_CCU_FLUSH_COLOR_TS  = 29u,
    A650_EVT_LRZ_FLUSH              = 38u,
    A650_EVT_CACHE_INVALIDATE       = 49u,
    A650_EVT_LABEL                  = 63u,
};

enum a650_marker_mode {
    A650_RM6_DIRECT_RENDER          = 1u,
    A650_RM6_BIN_VISIBILITY         = 2u,
    A650_RM6_BIN_RENDER_START       = 4u,
    A650_RM6_BIN_END_OF_DRAWS       = 5u,
    A650_RM6_BIN_RESOLVE            = 6u,
    A650_RM6_BIN_RENDER_END         = 7u,
    A650_RM6_COMPUTE                = 8u,
};

enum a650_ccu_cache_size {
    A650_CCU_SIZE_FULL              = 0u,
    A650_CCU_SIZE_HALF              = 1u,
    A650_CCU_SIZE_QUARTER           = 2u,
    A650_CCU_SIZE_EIGHTH            = 3u,
};

// Odd parity bit for PM4 headers (freedreno_pm4.h / hakios pm4.hpp).
static inline uint32_t a650_pm4_odd_parity(uint32_t v) {
    v ^= v >> 16;
    v ^= v >> 8;
    v ^= v >> 4;
    v &= 0xfu;
    return (~0x6996u >> v) & 1u;
}

static inline uint32_t a650_pm4_pkt4_hdr(uint32_t reg, uint32_t count) {
    uint32_t r = reg & 0x3ffffu;
    uint32_t c = count & 0x7fu;
    return A650_PM4_TYPE4_TAG
         | c
         | (a650_pm4_odd_parity(c) << 7)
         | (r << 8)
         | (a650_pm4_odd_parity(r) << 27);
}

static inline uint32_t a650_pm4_pkt7_hdr(uint32_t opcode, uint32_t count) {
    uint32_t op = opcode & 0x7fu;
    uint32_t c  = count & 0x3fffu;
    return A650_PM4_TYPE7_TAG
         | c
         | (a650_pm4_odd_parity(c) << 15)
         | (op << 16)
         | (a650_pm4_odd_parity(op) << 23);
}

enum a650_pm4_hdr_kind {
    A650_PM4_BAD = 0,
    A650_PM4_TYPE4 = 4,
    A650_PM4_TYPE7 = 7,
};

typedef struct a650_pm4_decoded {
    enum a650_pm4_hdr_kind kind;
    uint32_t reg;
    uint32_t opcode;
    uint32_t count;
} a650_pm4_decoded_t;

static inline a650_pm4_decoded_t a650_pm4_decode(uint32_t word) {
    a650_pm4_decoded_t d = { A650_PM4_BAD, 0u, 0u, 0u };
    uint32_t tag = word & 0xf0000000u;
    if (tag == A650_PM4_TYPE4_TAG) {
        uint32_t c = word & 0x7fu;
        uint32_t pc = (word >> 7) & 1u;
        uint32_t r = (word >> 8) & 0x3ffffu;
        uint32_t pr = (word >> 27) & 1u;
        if ((word & 0x04000000u) == 0u &&
            pc == a650_pm4_odd_parity(c) &&
            pr == a650_pm4_odd_parity(r) &&
            c <= A650_PM4_MAX_TYPE4_COUNT) {
            d.kind = A650_PM4_TYPE4;
            d.reg = r;
            d.count = c;
        }
    } else if (tag == A650_PM4_TYPE7_TAG) {
        uint32_t c = word & 0x3fffu;
        uint32_t pc = (word >> 15) & 1u;
        uint32_t op = (word >> 16) & 0x7fu;
        uint32_t pop = (word >> 23) & 1u;
        if ((word & 0x0f004000u) == 0u &&
            pc == a650_pm4_odd_parity(c) &&
            pop == a650_pm4_odd_parity(op)) {
            d.kind = A650_PM4_TYPE7;
            d.opcode = op;
            d.count = c;
        }
    }
    return d;
}

// ============================================================================
// 5. Adreno 650 RB_CCU_CNTL, GMEM 3-CCU Tiler, & UBWC 4.0 NC_MODE_CNTL Encoders
// ============================================================================

// Encode A650 RB_CCU_CNTL (0x8e07, a6xx.xml:2857-2874):
//   bit 2      : CONCURRENT_RESOLVE
//   bit 7      : DEPTH_OFFSET_HI (bit 21 of offset)
//   bit 9      : COLOR_OFFSET_HI (bit 21 of offset)
//   bits 11:10 : DEPTH_CACHE_SIZE (a6xx_ccu_cache_size)
//   bits 20:12 : DEPTH_OFFSET >> 12 (9 bits)
//   bits 22:21 : COLOR_CACHE_SIZE (a6xx_ccu_cache_size)
//   bits 31:23 : COLOR_OFFSET >> 12 (9 bits)
static inline uint32_t a650_encode_rb_ccu_cntl(uint32_t color_off, uint32_t color_sz,
                                               uint32_t depth_off, uint32_t depth_sz,
                                               int concurrent_resolve) {
    uint32_t c_lo = (color_off >> 12) & 0x1ffu;
    uint32_t c_hi = (color_off >> 21) & 1u;
    uint32_t d_lo = (depth_off >> 12) & 0x1ffu;
    uint32_t d_hi = (depth_off >> 21) & 1u;
    return (concurrent_resolve ? (1u << 2) : 0u)
         | (d_hi << 7)
         | (c_hi << 9)
         | ((depth_sz & 3u) << 10)
         | (d_lo << 12)
         | ((color_sz & 3u) << 21)
         | (c_lo << 23);
}

// Sysmem CCU layout on A650 (1152 KiB GMEM, 3 CCUs, FULL=64 KiB/CCU -> 192 KiB color + 192 KiB depth):
//   color_off = 0x120000 - 0x30000 = 0x0f0000; depth_off = 0x0f0000 - 0x30000 = 0x0c0000.
static inline uint32_t a650_rb_ccu_cntl_sysmem(void) {
    uint32_t color_off = A650_GMEM_SIZE - A650_SYSMEM_COLOR_CACHE_TOTAL;
    uint32_t depth_off = color_off - A650_SYSMEM_DEPTH_CACHE_TOTAL;
    return a650_encode_rb_ccu_cntl(color_off, A650_CCU_SIZE_FULL,
                                   depth_off, A650_CCU_SIZE_FULL, 0);
}

// GMEM CCU layout on A650 (1152 KiB GMEM, 3 CCUs, QUARTER=16 KiB/CCU -> 48 KiB color at end of GMEM):
//   color_off = 0x120000 - 0x0c000 = 0x114000; depth_off = 0x000000; CONCURRENT_RESOLVE = 1.
static inline uint32_t a650_rb_ccu_cntl_gmem(void) {
    uint32_t color_off = A650_GMEM_SIZE - A650_GMEM_COLOR_CACHE_TOTAL;
    return a650_encode_rb_ccu_cntl(color_off, A650_CCU_SIZE_QUARTER,
                                   0u, A650_CCU_SIZE_QUARTER, 1);
}

// Encode UBWC 4.0 NC_MODE_CNTL registers for SM8250 / Adreno 650 (highest_bank_bit=16, macrotile_mode=1):
//   a6xx.xml:2892 (RB_NC_MODE_CNTL): MODE(0)=1, LOWER_BIT(2:1)=(hbb-13)&3=3, MIN_ACCESS_LEN(3)=1,
//     AMSBC(4)=1 (UBWC 4.0), UPPER_BIT(10)=(hbb>=16)=1, RGB565_PREDICATOR(11)=1
static inline uint32_t a650_encode_rb_nc_mode_cntl(void) {
    uint32_t lower = (A650_HIGHEST_BANK_BIT - 13u) & 3u;  // 3
    uint32_t upper = (A650_HIGHEST_BANK_BIT >= 16u) ? 1u : 0u;  // 1
    return (A650_MACROTILE_MODE & 1u)
         | (lower << 1)
         | (1u << 3)   // MIN_ACCESS_LENGTH = 64B
         | (1u << 4)   // AMSBC (UBWC 4.0)
         | (upper << 10)
         | (1u << 11); // RGB565_PREDICATOR
}

//   a6xx.xml:4602 (TPL1_NC_MODE_CNTL): MODE(0)=1, LOWER_BIT(2:1)=3, MIN_ACCESS_LEN(3)=1, UPPER_BIT(4)=1
static inline uint32_t a650_encode_tpl1_nc_mode_cntl(void) {
    uint32_t lower = (A650_HIGHEST_BANK_BIT - 13u) & 3u;
    uint32_t upper = (A650_HIGHEST_BANK_BIT >= 16u) ? 1u : 0u;
    return (A650_MACROTILE_MODE & 1u)
         | (lower << 1)
         | (1u << 3)
         | (upper << 4);
}

//   a6xx.xml:739 (RBBM_NC_MODE_CNTL): macrotile_mode bit 0 = 1 (measured on Pad 6: GpuProbe.cpp:1035)
static inline uint32_t a650_encode_rbbm_nc_mode_cntl(void) {
    return A650_MACROTILE_MODE & 1u;
}

// ============================================================================
// 6. A650 GMEM Tile Grid Calculator & Linear / UBWC 4.0 Surface Layout
// ============================================================================
static inline uint32_t a650_align_up(uint32_t v, uint32_t align) {
    if (align == 0u) return v;
    return ((v + align - 1u) / align) * align;
}

typedef struct a650_gmem_grid {
    uint32_t tile_w;
    uint32_t tile_h;
    uint32_t tiles_x;
    uint32_t tiles_y;
    uint32_t color_gmem_bytes;
    uint32_t depth_gmem_bytes;
    uint32_t total_gmem_bytes;
    uint32_t depth_gmem_offset;
} a650_gmem_grid_t;

// Compute an A650-valid GMEM tile grid (tile_w multiple of 96, tile_h multiple of 16, <= 1024x1024)
// fitting within A650_GMEM_USABLE_BYTES (1104 KiB after 48 KiB 3-CCU color cache carveout).
// Returns 0 on success, -22 on invalid arguments, -12 if even minimum 96x16 tile exceeds GMEM.
static inline int a650_compute_tile_grid(uint32_t fb_w, uint32_t fb_h,
                                         uint32_t color_cpp, uint32_t depth_cpp,
                                         a650_gmem_grid_t *out) {
    if (!out || fb_w == 0u || fb_h == 0u || color_cpp == 0u || color_cpp > 16u || depth_cpp > 8u) {
        return -22;
    }
    uint32_t tw = a650_align_up(fb_w, A650_TILE_ALIGN_W);
    uint32_t th = a650_align_up(fb_h, A650_TILE_ALIGN_H);
    if (tw > A650_TILE_MAX_W) tw = (A650_TILE_MAX_W / A650_TILE_ALIGN_W) * A650_TILE_ALIGN_W;  // 960
    if (th > A650_TILE_MAX_H) th = A650_TILE_MAX_H;

    uint32_t gmem_align = 16384u;  // 16 KiB GMEM base alignment per attachment on A6xx
    for (;;) {
        uint32_t c_bytes = a650_align_up(tw * th * color_cpp, gmem_align);
        uint32_t d_bytes = depth_cpp ? a650_align_up(tw * th * depth_cpp, gmem_align) : 0u;
        if (c_bytes + d_bytes <= A650_GMEM_USABLE_BYTES) {
            out->tile_w = tw;
            out->tile_h = th;
            out->tiles_x = (fb_w + tw - 1u) / tw;
            out->tiles_y = (fb_h + th - 1u) / th;
            out->color_gmem_bytes = c_bytes;
            out->depth_gmem_bytes = d_bytes;
            out->total_gmem_bytes = c_bytes + d_bytes;
            out->depth_gmem_offset = depth_cpp ? c_bytes : 0u;
            return 0;
        }
        // Halve the larger tile dimension while respecting 96x16 alignment:
        if (tw > A650_TILE_ALIGN_W && tw >= th) {
            uint32_t next_w = a650_align_up(tw / 2u, A650_TILE_ALIGN_W);
            tw = (next_w < tw) ? next_w : (tw - A650_TILE_ALIGN_W);
        } else if (th > A650_TILE_ALIGN_H) {
            uint32_t next_h = a650_align_up(th / 2u, A650_TILE_ALIGN_H);
            th = (next_h < th) ? next_h : (th - A650_TILE_ALIGN_H);
        } else {
            return -12;
        }
    }
}

// 2D surface layout matching Mesa fdl6_layout / hakios-metal texture.hpp (linear & UBWC 4.0):
typedef struct a650_surface_layout {
    uint32_t width;
    uint32_t height;
    uint32_t cpp;
    uint32_t pitch;          // bytes per row
    uint32_t aligned_height; // rows
    uint32_t ubwc_flag_pitch;
    uint32_t ubwc_flag_size; // 4 KiB aligned metadata buffer size (0 if linear)
    uint64_t pixel_offset;   // byte offset of pixels (ubwc_flag_size if UBWC, 0 if linear)
    uint64_t total_size;     // 4 KiB aligned total GPU allocation bytes
    uint8_t  ubwc;
} a650_surface_layout_t;

// Linear 2D layout (hakios-metal texture.hpp / Mesa fdl6_layout):
//   pitch = align(width * cpp, 64 * cpp) (or caller_pitch if >= width*cpp and 64B aligned for IOSurface)
//   aligned_height = align(height, 4)
//   total_size = align(aligned_height * pitch, 4096)
static inline int a650_layout_linear_2d(uint32_t width, uint32_t height, uint32_t cpp,
                                        uint32_t caller_pitch, a650_surface_layout_t *out) {
    if (!out || width == 0u || height == 0u || width > 16384u || height > 16384u ||
        (cpp != 1u && cpp != 2u && cpp != 4u && cpp != 8u && cpp != 16u)) {
        return -22;
    }
    uint32_t min_pitch = a650_align_up(width * cpp, 64u * cpp);
    uint32_t pitch = min_pitch;
    if (caller_pitch != 0u) {
        if (caller_pitch < width * cpp || (caller_pitch & 63u) != 0u) return -22;
        pitch = caller_pitch;
    }
    uint32_t ah = a650_align_up(height, 4u);
    uint64_t bytes = ((uint64_t)ah * (uint64_t)pitch + 4095ULL) & ~4095ULL;
    out->width = width;
    out->height = height;
    out->cpp = cpp;
    out->pitch = pitch;
    out->aligned_height = ah;
    out->ubwc_flag_pitch = 0u;
    out->ubwc_flag_size = 0u;
    out->pixel_offset = 0ULL;
    out->total_size = bytes;
    out->ubwc = 0u;
    return 0;
}

// UBWC 4.0 2D layout for 32-bit/64-bit/128-bit color targets on A650 (Mesa fdl6_layout.c):
//   Note: A650 has has_8bpp_ubwc = False (freedreno_devices.py:194), so cpp == 1 is refused!
//   Block dims for 4Bpp: 16x4 pixels (256B block), macrotile 64x16 pixels; meta flag 1 byte/block,
//   flag pitch aligned to 64 B, flag height aligned to 16 meta-rows, flag buffer 4096 B aligned.
static inline int a650_layout_ubwc_2d(uint32_t width, uint32_t height, uint32_t cpp,
                                      a650_surface_layout_t *out) {
    if (!out || width == 0u || height == 0u || width > 16384u || height > 16384u) return -22;
    if (cpp == 1u) return -95;  // EOPNOTSUPP: a6xx_gen3 has_8bpp_ubwc = False
    if (cpp != 2u && cpp != 4u && cpp != 8u && cpp != 16u) return -22;

    uint32_t block_w = (cpp == 2u) ? 16u : (cpp == 4u) ? 16u : (cpp == 8u) ? 8u : 4u;
    uint32_t block_h = (cpp == 2u) ? 8u  : 4u;
    uint32_t mt_w = block_w * 4u;  // 4x4 blocks per macrotile (64x16 for 4Bpp)
    uint32_t mt_h = block_h * 4u;

    uint32_t aw = a650_align_up(width, mt_w);
    uint32_t ah = a650_align_up(height, mt_h);
    uint32_t pitch = a650_align_up(aw * cpp, 256u);

    uint32_t meta_cols = (aw + block_w - 1u) / block_w;
    uint32_t meta_rows = (ah + block_h - 1u) / block_h;
    uint32_t flag_pitch = a650_align_up(meta_cols, 64u);
    uint32_t flag_rows  = a650_align_up(meta_rows, 16u);
    uint32_t flag_size  = a650_align_up(flag_pitch * flag_rows, 4096u);

    uint64_t data_bytes = ((uint64_t)ah * (uint64_t)pitch + 4095ULL) & ~4095ULL;
    out->width = width;
    out->height = height;
    out->cpp = cpp;
    out->pitch = pitch;
    out->aligned_height = ah;
    out->ubwc_flag_pitch = flag_pitch;
    out->ubwc_flag_size = flag_size;
    out->pixel_offset = (uint64_t)flag_size;
    out->total_size = (uint64_t)flag_size + data_bytes;
    out->ubwc = 1u;
    return 0;
}

// ============================================================================
// 7. Fixed-Buffer PM4 Stream Builder (C11, zero heap allocation in core helpers)
// ============================================================================
typedef struct a650_pm4_buf {
    uint32_t *words;
    uint32_t  count;
    uint32_t  cap;
    int       overflow;
} a650_pm4_buf_t;

static inline void a650_pm4_init(a650_pm4_buf_t *b, uint32_t *storage, uint32_t cap) {
    b->words = storage;
    b->count = 0u;
    b->cap = cap;
    b->overflow = 0;
}

static inline void a650_pm4_push(a650_pm4_buf_t *b, uint32_t w) {
    if (b->count < b->cap) {
        b->words[b->count++] = w;
    } else {
        b->overflow = 1;
    }
}

static inline void a650_pm4_emit_reg(a650_pm4_buf_t *b, uint32_t reg, uint32_t val) {
    a650_pm4_push(b, a650_pm4_pkt4_hdr(reg, 1u));
    a650_pm4_push(b, val);
}

static inline void a650_pm4_emit_reg64(a650_pm4_buf_t *b, uint32_t reg, uint64_t val) {
    a650_pm4_push(b, a650_pm4_pkt4_hdr(reg, 2u));
    a650_pm4_push(b, (uint32_t)(val & 0xffffffffULL));
    a650_pm4_push(b, (uint32_t)(val >> 32));
}

static inline void a650_pm4_emit_wfi(a650_pm4_buf_t *b) {
    a650_pm4_push(b, a650_pm4_pkt7_hdr(A650_CP_WAIT_FOR_IDLE, 0u));
}

static inline void a650_pm4_emit_wfm(a650_pm4_buf_t *b) {
    a650_pm4_push(b, a650_pm4_pkt7_hdr(A650_CP_WAIT_FOR_ME, 0u));
}

static inline void a650_pm4_emit_wait_mem_writes(a650_pm4_buf_t *b) {
    a650_pm4_push(b, a650_pm4_pkt7_hdr(A650_CP_WAIT_MEM_WRITES, 0u));
}

static inline void a650_pm4_emit_marker(a650_pm4_buf_t *b, unsigned int mode) {
    a650_pm4_push(b, a650_pm4_pkt7_hdr(A650_CP_SET_MARKER, 1u));
    a650_pm4_push(b, (uint32_t)mode);
}

// 4-word CP_EVENT_WRITE (NEVER sets TIMESTAMP bit — hakios README L34-36 verified hang fix!).
static inline void a650_pm4_emit_event_ts(a650_pm4_buf_t *b, enum a650_event_type evt,
                                          uint64_t ts_iova, uint32_t seq) {
    a650_pm4_push(b, a650_pm4_pkt7_hdr(A650_CP_EVENT_WRITE, 4u));
    a650_pm4_push(b, (uint32_t)evt & 0xffu);  // TIMESTAMP bit (31) MUST stay 0!
    a650_pm4_push(b, (uint32_t)(ts_iova & 0xffffffffULL));
    a650_pm4_push(b, (uint32_t)(ts_iova >> 32));
    a650_pm4_push(b, seq);
}

static inline void a650_pm4_emit_event_1w(a650_pm4_buf_t *b, enum a650_event_type evt) {
    a650_pm4_push(b, a650_pm4_pkt7_hdr(A650_CP_EVENT_WRITE, 1u));
    a650_pm4_push(b, (uint32_t)evt & 0xffu);
}

// CP_MEMCPY (0x75): 5 words = dwords, src_lo, src_hi, dst_lo, dst_hi
static inline void a650_pm4_emit_memcpy(a650_pm4_buf_t *b, uint64_t dst_iova,
                                        uint64_t src_iova, uint32_t dwords) {
    a650_pm4_push(b, a650_pm4_pkt7_hdr(A650_CP_MEMCPY, 5u));
    a650_pm4_push(b, dwords);
    a650_pm4_push(b, (uint32_t)(src_iova & 0xffffffffULL));
    a650_pm4_push(b, (uint32_t)(src_iova >> 32));
    a650_pm4_push(b, (uint32_t)(dst_iova & 0xffffffffULL));
    a650_pm4_push(b, (uint32_t)(dst_iova >> 32));
}

// CP_MEM_WRITE (0x3d): write `count` dwords to `dst_iova`
static inline void a650_pm4_emit_mem_write(a650_pm4_buf_t *b, uint64_t dst_iova,
                                           const uint32_t *vals, uint32_t count) {
    if (count == 0u || count + 2u > A650_PM4_MAX_TYPE7_COUNT) {
        b->overflow = 1;
        return;
    }
    a650_pm4_push(b, a650_pm4_pkt7_hdr(A650_CP_MEM_WRITE, count + 2u));
    a650_pm4_push(b, (uint32_t)(dst_iova & 0xffffffffULL));
    a650_pm4_push(b, (uint32_t)(dst_iova >> 32));
    for (uint32_t i = 0u; i < count; ++i) a650_pm4_push(b, vals[i]);
}

// Emit Adreno 650 batch-start preamble: 12 Mesa a650 magic regs + UBWC 4.0 NC_MODE_CNTL +
// WFI + RB_CCU_CNTL (sysmem or GMEM).
static inline void a650_pm4_emit_batch_init(a650_pm4_buf_t *b, int gmem_mode) {
    for (uint32_t i = 0u; i < A650_MAGIC_REG_COUNT; ++i) {
        a650_pm4_emit_reg(b, a650_magic_regs[i].reg, a650_magic_regs[i].val);
    }
    a650_pm4_emit_reg(b, A650_REG_RB_NC_MODE_CNTL, a650_encode_rb_nc_mode_cntl());
    a650_pm4_emit_reg(b, A650_REG_TPL1_NC_MODE_CNTL, a650_encode_tpl1_nc_mode_cntl());
    a650_pm4_emit_wfi(b);
    a650_pm4_emit_reg(b, A650_REG_RB_CCU_CNTL,
                      gmem_mode ? a650_rb_ccu_cntl_gmem() : a650_rb_ccu_cntl_sysmem());
}

// Emit A650 (a6xx_gen3, has_lpac=0) compute dispatch PM4 sequence.
// IMPORTANT: Writes HLSQ_CS_CNTL_0/1 ONLY (does NOT write gen4-only SP_CS_CNTL_0/1!).
typedef struct a650_cs_dispatch {
    uint64_t shader_iova;     // 32-byte aligned shader binary IOVA
    uint32_t instrlen;        // 128-byte instruction groups (capped at 127 for preload)
    uint32_t constlen;        // vec4 units
    uint32_t full_regs;       // 0..48
    uint32_t half_regs;       // 0..48
    uint32_t local_size[3];   // workgroup dims (>= 1)
    uint32_t num_groups[3];   // grid workgroup counts (>= 1)
    uint32_t local_id_regid;  // A650_REGID_NONE if unused
    uint32_t wgid_regid;      // A650_REGID_NONE if unused
    uint64_t ts_iova;         // completion timestamp IOVA (4-byte aligned)
    uint32_t ts_seq;
} a650_cs_dispatch_t;

static inline int a650_pm4_emit_compute_dispatch(a650_pm4_buf_t *b, const a650_cs_dispatch_t *d) {
    if (!b || !d || d->shader_iova == 0ULL || (d->shader_iova & 31ULL) != 0ULL ||
        d->instrlen == 0u || d->local_size[0] == 0u || d->local_size[1] == 0u ||
        d->local_size[2] == 0u || d->num_groups[0] == 0u || d->num_groups[1] == 0u ||
        d->num_groups[2] == 0u) {
        return -22;
    }
    a650_pm4_emit_marker(b, A650_RM6_COMPUTE);
    // SP_MODE_CONTROL: ISAMMODE_GL (2 << 1) | CONSTANT_DEMOTION_ENABLE (1)
    a650_pm4_emit_reg(b, A650_REG_SP_MODE_CONTROL, (2u << 1) | 1u);

    uint32_t ctrl0 = ((d->half_regs & 0x3fu) << 1)
                   | ((d->full_regs & 0x3fu) << 7)
                   | (1u << 31);  // MERGEDREGS
    a650_pm4_emit_reg(b, A650_REG_SP_CS_CTRL_REG0, ctrl0);
    a650_pm4_emit_reg(b, A650_REG_SP_CS_CTRL_REG1, 0u);
    a650_pm4_emit_reg64(b, A650_REG_SP_CS_OBJ_START, d->shader_iova);
    a650_pm4_emit_reg(b, A650_REG_SP_CS_INSTRLEN, d->instrlen);
    // Mesa MR 19023 workaround: mirror length into SP_FS_INSTRLEN + LABEL event
    a650_pm4_emit_reg(b, A650_REG_SP_FS_INSTRLEN, d->instrlen);
    a650_pm4_emit_event_1w(b, A650_EVT_LABEL);

    // Preload shader into SP instruction cache (capped at A650_INSTR_CACHE_SIZE = 127)
    uint32_t preload = (d->instrlen > A650_INSTR_CACHE_SIZE) ? A650_INSTR_CACHE_SIZE : d->instrlen;
    // CP_LOAD_STATE6_FRAG: ST6_SHADER(0), SS6_INDIRECT(2), SB6_CS_SHADER(13)
    uint32_t ls0 = (preload << 22) | (13u << 18) | (2u << 16);
    a650_pm4_push(b, a650_pm4_pkt7_hdr(A650_CP_LOAD_STATE6_FRAG, 3u));
    a650_pm4_push(b, ls0);
    a650_pm4_push(b, (uint32_t)(d->shader_iova & 0xffffffffULL));
    a650_pm4_push(b, (uint32_t)(d->shader_iova >> 32));

    // HLSQ_CS_CNTL (enabled + constlen>>2)
    a650_pm4_emit_reg(b, A650_REG_HLSQ_CS_CNTL, (1u << 8) | ((d->constlen >> 2) & 0xffu));

    // HLSQ_CS_NDRANGE_0..6
    uint32_t nd0 = 3u  // 3D dispatch
                 | (((d->local_size[0] - 1u) & 0x3ffu) << 2)
                 | (((d->local_size[1] - 1u) & 0x3ffu) << 12)
                 | (((d->local_size[2] - 1u) & 0x3ffu) << 22);
    a650_pm4_push(b, a650_pm4_pkt4_hdr(A650_REG_HLSQ_CS_NDRANGE_0, 7u));
    a650_pm4_push(b, nd0);
    a650_pm4_push(b, d->local_size[0] * d->num_groups[0]);  // GLOBALSIZE_X
    a650_pm4_push(b, 0u);                                   // GLOBALOFF_X
    a650_pm4_push(b, d->local_size[1] * d->num_groups[1]);  // GLOBALSIZE_Y
    a650_pm4_push(b, 0u);                                   // GLOBALOFF_Y
    a650_pm4_push(b, d->local_size[2] * d->num_groups[2]);  // GLOBALSIZE_Z
    a650_pm4_push(b, 0u);                                   // GLOBALOFF_Z

    // A650 is a6xx_gen3 (A650_HAS_LPAC == 0): write HLSQ_CS_CNTL_0/1 ONLY!
    uint32_t hlsq0 = (d->wgid_regid & 0xffu)
                   | (A650_REGID_NONE << 8)
                   | (A650_REGID_NONE << 16)
                   | ((d->local_id_regid & 0xffu) << 24);
    uint32_t hlsq1 = A650_REGID_NONE;
    a650_pm4_emit_reg(b, A650_REG_HLSQ_CS_CNTL_0, hlsq0);
    a650_pm4_emit_reg(b, A650_REG_HLSQ_CS_CNTL_1, hlsq1);

    // HLSQ_CS_KERNEL_GROUP_X/Y/Z
    a650_pm4_push(b, a650_pm4_pkt4_hdr(A650_REG_HLSQ_CS_KERNEL_GROUP_X, 3u));
    a650_pm4_push(b, d->num_groups[0]);
    a650_pm4_push(b, d->num_groups[1]);
    a650_pm4_push(b, d->num_groups[2]);

    // CP_EXEC_CS (4 words: 0, X, Y, Z)
    a650_pm4_push(b, a650_pm4_pkt7_hdr(A650_CP_EXEC_CS, 4u));
    a650_pm4_push(b, 0u);
    a650_pm4_push(b, d->num_groups[0]);
    a650_pm4_push(b, d->num_groups[1]);
    a650_pm4_push(b, d->num_groups[2]);

    if (d->ts_iova != 0ULL) {
        a650_pm4_emit_event_ts(b, A650_EVT_CACHE_FLUSH_TS, d->ts_iova, d->ts_seq);
    }
    return b->overflow ? -12 : 0;
}

#ifdef __cplusplus
}
#endif

#endif  // PIPA_A650_METAL_BOARD_H
