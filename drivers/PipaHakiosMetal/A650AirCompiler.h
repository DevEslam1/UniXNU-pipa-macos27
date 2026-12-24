// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
// Apple AIR (.metallib) -> Qualcomm Adreno 650 (a6xx_gen3, chip_id 0x06050002) IR3 compiler interface.
//
// Production codegen architecture (no fake/placeholder opcodes ever emitted for hardware):
//   Apple .metallib (LLVM bitcode AIR) -> AIR-to-NIR frontend (e.g. metal-ir / airconv -> NIR)
//   -> Mesa `libfreedreno_ir3` (`src/freedreno/ir3/`, `ir3_compiler_create` for GPUId(650) /
//      `a6xx_gen3`, single CP thread, NO LPAC `SP_CS_CNTL_0/1`).
//
// Build with `-DPIPA_HAVE_MESA_IR3` and link against `libfreedreno_ir3`, `libnir`, `libmesa_util`,
// and an AIR->NIR frontend (or register a runtime backend via `a650_air_register_backend()`).
// When built without a real IR3 backend, `a650_air_compile_to_ir3()` returns `-38` (-ENOSYS) so
// placeholder machine code can NEVER reach Adreno 650 hardware.
#ifndef PIPA_A650_AIR_COMPILER_H
#define PIPA_A650_AIR_COMPILER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define A650_METALLIB_MAGIC             0x424C544Du  // "MTLB" little-endian
#define A650_IR3_MAX_INSTRUCTIONS       2032u  // 127 icache blocks * 16 insns (A650_INSTR_CACHE_SIZE = 127)
#define A650_IR3_MAX_NAME               64u

// Real Adreno a6xx cat0 `nop` and `end` bit-patterns (Mesa src/freedreno/ir3/instr-a3xx.h):
// cat0 encoding: bits[63:61]=0 (OPC_CAT0), bits[58:53]=opc (0=nop, 12=end -> 0x0300000000000000ULL).
#define A650_IR3_CAT0_NOP               0x0000000000000000ULL
#define A650_IR3_CAT0_END               0x0300000000000000ULL

typedef enum a650_shader_stage {
    A650_STAGE_VERTEX   = 0,
    A650_STAGE_FRAGMENT = 1,
    A650_STAGE_COMPUTE  = 2,
} a650_shader_stage_t;

typedef enum a650_pixel_fmt {
    A650_PFMT_BGRA8_UNORM      = 0,
    A650_PFMT_BGRA8_UNORM_SRGB = 1,
    A650_PFMT_RGBA16_FLOAT     = 2,
    A650_PFMT_BGR10_XR         = 3,
} a650_pixel_fmt_t;

typedef struct a650_metallib_info {
    uint16_t version_major;
    uint16_t version_minor;
    uint32_t file_size;
    uint32_t function_count;
    char     entry_name[A650_IR3_MAX_NAME];
    a650_shader_stage_t stage;
    uint8_t  has_explicit_stage;
    uint64_t air_hash64;
} a650_metallib_info_t;

typedef struct a650_air_compile_opts {
    a650_shader_stage_t stage;       // Fallback stage if metallib omits TYPE tag
    a650_pixel_fmt_t    color_format;
    uint8_t             enable_ubwc;
    uint8_t             enable_blend;
    uint8_t             enable_fb_fetch;
    uint8_t             strict_stage_match; // If 1, fail (-22) when metallib TYPE != opts->stage
    uint8_t             tex_slot;
    uint8_t             samp_slot;
} a650_air_compile_opts_t;

typedef struct a650_ir3_program {
    a650_shader_stage_t stage;
    uint32_t            chip_id;          // Always 0x06050002 (Adreno 650 a6xx_gen3)
    uint64_t            pipeline_hash64;  // Format-v3 shader cache key
    uint32_t            insn_count;
    uint64_t            insns[A650_IR3_MAX_INSTRUCTIONS];
    uint32_t            instrlen_blocks;  // 128-byte (16-insn) or 32-byte (4-insn) aligned blocks
    uint32_t            full_regs;
    uint32_t            half_regs;
    uint32_t            constlen;
    uint32_t            sp_ctrl_reg0;
    uint8_t             uses_texture;
    uint8_t             uses_ubwc;
    uint8_t             uses_xr10;
    uint8_t             is_mock;          // 0 = real libfreedreno_ir3 binary; 1 = host-test mock ONLY
} a650_ir3_program_t;

// Pluggable AIR -> NIR -> libfreedreno_ir3 backend callback.
// Must populate out->insns, out->insn_count, out->full_regs, out->half_regs, out->constlen,
// out->sp_ctrl_reg0, and set out->is_mock = 0 for real hardware binaries.
typedef int (*a650_ir3_backend_fn_t)(void *ctx,
                                     const uint8_t *metallib, size_t len,
                                     const a650_metallib_info_t *info,
                                     const a650_air_compile_opts_t *opts,
                                     a650_ir3_program_t *out);

// Register (or clear with fn=NULL) the active AIR -> NIR -> IR3 compiler backend.
void a650_air_register_backend(a650_ir3_backend_fn_t fn, void *ctx);

// Parse an Apple .metallib (MTLB) container header and extract stage/entry metadata + FNV-1a hash.
int a650_air_parse_metallib(const uint8_t *buf, size_t len, a650_metallib_info_t *out);

// Compile parsed AIR / .metallib to Adreno 650 (a6xx_gen3) IR3 machine code via registered backend
// (or compiled-in Mesa libfreedreno_ir3 when built with -DPIPA_HAVE_MESA_IR3).
// Returns -38 (-ENOSYS) if no real IR3 backend is linked/registered (never emits fake hardware ISA).
int a650_air_compile_to_ir3(const uint8_t *metallib, size_t len,
                            const a650_air_compile_opts_t *opts,
                            a650_ir3_program_t *out);

// Validate emitted IR3 binary structure (chip_id, 4-insn alignment, instrlen_blocks, cat0 `end`).
int a650_ir3_validate(const a650_ir3_program_t *prog);

// Strict hardware submission gate: rejects `is_mock != 0` with -95 (-EOPNOTSUPP) in addition to
// structural validation, guaranteeing test fixtures can never be submitted to real A650 silicon.
int a650_ir3_validate_for_hw(const a650_ir3_program_t *prog);


#define A650_IR3_BLOB_MAGIC             0x42335249u  // 'IR3B'

typedef struct a650_ir3_blob_hdr {
    uint32_t magic;
    uint32_t stage;
    uint32_t chip_id;
    uint32_t insn_count;
    uint64_t pipeline_hash64;
    uint32_t instrlen_blocks;
    uint32_t full_regs;
    uint32_t half_regs;
    uint32_t constlen;
    uint32_t sp_ctrl_reg0;
    uint32_t flags;           // bit0=tex, bit1=ubwc, bit2=xr10, bit3=is_mock
} a650_ir3_blob_hdr_t;

// Compact serialization for Format-v3 disk shader cache (48-byte hdr + insn_count * 8 bytes):
int a650_ir3_serialize(const a650_ir3_program_t *prog, void *out_buf, size_t out_cap, size_t *out_len);
int a650_ir3_deserialize(const void *buf, size_t len, a650_ir3_program_t *out);

#ifdef PIPA_HOST_TEST_MOCK_IR3
// Host-unit-test-only synthetic IR3 backend (NEVER compiled into production runtime/plugin!).
int a650_air_host_test_mock_backend(void *ctx,
                                    const uint8_t *metallib, size_t len,
                                    const a650_metallib_info_t *info,
                                    const a650_air_compile_opts_t *opts,
                                    a650_ir3_program_t *out);
#endif

#ifdef __cplusplus
}
#endif

#endif  // PIPA_A650_AIR_COMPILER_H
