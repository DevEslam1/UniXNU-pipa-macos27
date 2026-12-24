// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
#include "A650AirCompiler.h"

#include <string.h>

static a650_ir3_backend_fn_t g_backend_fn = NULL;
static void *g_backend_ctx = NULL;

void a650_air_register_backend(a650_ir3_backend_fn_t fn, void *ctx) {
    g_backend_fn = fn;
    g_backend_ctx = ctx;
}

static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t fnv1a64(const uint8_t *data, size_t len, uint64_t seed) {
    uint64_t h = seed;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)data[i];
        h *= 0x100000001B3ULL;
    }
    return h;
}

int a650_air_parse_metallib(const uint8_t *buf, size_t len, a650_metallib_info_t *out) {
    if (!buf || !out || len < 32u) return -22;
    memset(out, 0, sizeof(*out));

    if (rd_le32(buf + 0) != A650_METALLIB_MAGIC) return -2;  // Not an MTLB container
    out->version_major = rd_le16(buf + 6);
    out->version_minor = rd_le16(buf + 8);
    out->file_size = rd_le32(buf + 16);
    if (out->file_size == 0u || out->file_size > len) {
        out->file_size = (uint32_t)len;
    }
    out->air_hash64 = fnv1a64(buf, len, 0xCBF29CE484222325ULL);
    out->function_count = 1u;
    out->stage = A650_STAGE_FRAGMENT;
    out->has_explicit_stage = 0u;
    memcpy(out->entry_name, "main0", 6u);

    // Scan Apple metallib metadata tags ("NAME", "TYPE") within the container.
    for (size_t i = 24u; i + 7u <= len; ++i) {
        if (buf[i] == 'N' && buf[i + 1] == 'A' && buf[i + 2] == 'M' && buf[i + 3] == 'E') {
            uint16_t nlen = rd_le16(buf + i + 4);
            if (nlen > 0u && i + 6u + nlen <= len) {
                size_t copy = nlen < (A650_IR3_MAX_NAME - 1u) ? nlen : (A650_IR3_MAX_NAME - 1u);
                memcpy(out->entry_name, buf + i + 6u, copy);
                out->entry_name[copy] = '\0';
            }
        } else if (buf[i] == 'T' && buf[i + 1] == 'Y' && buf[i + 2] == 'P' && buf[i + 3] == 'E') {
            uint16_t tlen = rd_le16(buf + i + 4);
            if (tlen >= 1u && i + 6u + tlen <= len) {
                uint8_t kind = buf[i + 6u];
                if (kind == 0u) {
                    out->stage = A650_STAGE_VERTEX;
                    out->has_explicit_stage = 1u;
                } else if (kind == 1u) {
                    out->stage = A650_STAGE_FRAGMENT;
                    out->has_explicit_stage = 1u;
                } else if (kind == 2u) {
                    out->stage = A650_STAGE_COMPUTE;
                    out->has_explicit_stage = 1u;
                }
            }
        }
    }
    return 0;
}

#ifdef PIPA_HAVE_MESA_IR3
// Compiled-in Mesa libfreedreno_ir3 + AIR->NIR bridge (built on macOS/Linux with Mesa deps):
// Expected external symbol provided by air_to_nir_ir3_bridge.cpp linking against:
//   - Mesa `libfreedreno_ir3` (`ir3_compiler_create` for chip_id=0x06050002 / a6xx_gen3)
//   - Mesa `libnir` + `libmesa_util`
//   - AIR-to-NIR frontend (LLVM 17+ bitcode reader / DXMT airconv / Mesa nir_builder)
extern int pipa_mesa_ir3_compile_air(const uint8_t *metallib, size_t len,
                                     const a650_metallib_info_t *info,
                                     const a650_air_compile_opts_t *opts,
                                     a650_ir3_program_t *out);
#endif

int a650_air_compile_to_ir3(const uint8_t *metallib, size_t len,
                            const a650_air_compile_opts_t *opts,
                            a650_ir3_program_t *out) {
    if (!metallib || !opts || !out) return -22;
    a650_metallib_info_t info;
    int rc = a650_air_parse_metallib(metallib, len, &info);
    if (rc != 0) return rc;

    // Respect parsed metallib TYPE stage; reject mismatch if caller requested strict check.
    a650_shader_stage_t effective_stage = info.has_explicit_stage ? info.stage : opts->stage;
    if (opts->strict_stage_match && info.has_explicit_stage && info.stage != opts->stage) {
        return -22;
    }

    memset(out, 0, sizeof(*out));
    out->stage = effective_stage;
    out->chip_id = 0x06050002u;
    out->uses_ubwc = opts->enable_ubwc ? 1u : 0u;
    out->uses_xr10 = (opts->color_format == A650_PFMT_BGR10_XR) ? 1u : 0u;

    uint8_t opt_bytes[8] = {
        (uint8_t)effective_stage, (uint8_t)opts->color_format, opts->enable_ubwc,
        opts->enable_blend, opts->enable_fb_fetch, opts->tex_slot, opts->samp_slot, 0x65u
    };
    out->pipeline_hash64 = fnv1a64(opt_bytes, sizeof(opt_bytes), info.air_hash64);

    if (g_backend_fn) {
        rc = g_backend_fn(g_backend_ctx, metallib, len, &info, opts, out);
        if (rc != 0) return rc;
    } else {
#ifdef PIPA_HAVE_MESA_IR3
        rc = pipa_mesa_ir3_compile_air(metallib, len, &info, opts, out);
        if (rc != 0) return rc;
#else
        // Refuse to emit fake/placeholder ISA when no real AIR->NIR->IR3 backend is linked.
        return -38;  // -ENOSYS
#endif
    }

    // Pad to 4-instruction (32-byte) icache line boundary required by Adreno 650 SP.
    while ((out->insn_count % 4u) != 0u && out->insn_count < A650_IR3_MAX_INSTRUCTIONS) {
        out->insns[out->insn_count++] = A650_IR3_CAT0_NOP;
    }
    out->instrlen_blocks = out->insn_count / 4u;
    return a650_ir3_validate(out);
}

int a650_ir3_validate(const a650_ir3_program_t *prog) {
    if (!prog) return -22;
    if (prog->chip_id != 0x06050002u) return -19;
    if (prog->insn_count == 0u || prog->insn_count > A650_IR3_MAX_INSTRUCTIONS) return -22;
    if ((prog->insn_count % 4u) != 0u) return -22;
    if (prog->instrlen_blocks != prog->insn_count / 4u) return -22;
    if (prog->full_regs > 63u || prog->half_regs > 63u ||
        (prog->full_regs + ((prog->half_regs + 1u) / 2u)) > 64u) return -7;  // -E2BIG

    int found_end = 0;
    for (uint32_t i = 0; i < prog->insn_count; ++i) {
        if (prog->insns[i] == A650_IR3_CAT0_END) found_end = 1;
    }
    if (!found_end) return -71;  // Missing mandatory IR3 cat0 `end` terminator
    return 0;
}

int a650_ir3_validate_for_hw(const a650_ir3_program_t *prog) {
    int rc = a650_ir3_validate(prog);
    if (rc != 0) return rc;
    if (prog->is_mock != 0u) return -95;  // -EOPNOTSUPP: never submit mock IR3 to real silicon!
    return 0;
}


int a650_ir3_serialize(const a650_ir3_program_t *prog, void *out_buf, size_t out_cap, size_t *out_len) {
    if (!prog || !out_buf || !out_len) return -22;
    int rc = a650_ir3_validate(prog);
    if (rc != 0) return rc;
    size_t bin_bytes = (size_t)prog->insn_count * sizeof(uint64_t);
    size_t total = sizeof(a650_ir3_blob_hdr_t) + bin_bytes;
    if (total > out_cap) return -12;
    a650_ir3_blob_hdr_t bh;
    memset(&bh, 0, sizeof(bh));
    bh.magic           = A650_IR3_BLOB_MAGIC;
    bh.stage           = (uint32_t)prog->stage;
    bh.chip_id         = prog->chip_id;
    bh.insn_count      = prog->insn_count;
    bh.pipeline_hash64 = prog->pipeline_hash64;
    bh.instrlen_blocks = prog->instrlen_blocks;
    bh.full_regs       = prog->full_regs;
    bh.half_regs       = prog->half_regs;
    bh.constlen        = prog->constlen;
    bh.sp_ctrl_reg0    = prog->sp_ctrl_reg0;
    bh.flags           = (prog->uses_texture ? 1u : 0u)
                       | (prog->uses_ubwc    ? 2u : 0u)
                       | (prog->uses_xr10    ? 4u : 0u)
                       | (prog->is_mock      ? 8u : 0u);
    memcpy(out_buf, &bh, sizeof(bh));
    memcpy(((uint8_t *)out_buf) + sizeof(bh), prog->insns, bin_bytes);
    *out_len = total;
    return 0;
}

int a650_ir3_deserialize(const void *buf, size_t len, a650_ir3_program_t *out) {
    if (!buf || !out || len < sizeof(a650_ir3_blob_hdr_t)) return -22;
    a650_ir3_blob_hdr_t bh;
    memcpy(&bh, buf, sizeof(bh));
    if (bh.magic != A650_IR3_BLOB_MAGIC || bh.chip_id != 0x06050002u) return -71;
    if (bh.insn_count == 0u || bh.insn_count > A650_IR3_MAX_INSTRUCTIONS) return -71;
    size_t bin_bytes = (size_t)bh.insn_count * sizeof(uint64_t);
    if (len != sizeof(bh) + bin_bytes) return -71;
    memset(out, 0, sizeof(*out));
    out->stage           = (a650_shader_stage_t)bh.stage;
    out->chip_id         = bh.chip_id;
    out->pipeline_hash64 = bh.pipeline_hash64;
    out->insn_count      = bh.insn_count;
    out->instrlen_blocks = bh.instrlen_blocks;
    out->full_regs       = bh.full_regs;
    out->half_regs       = bh.half_regs;
    out->constlen        = bh.constlen;
    out->sp_ctrl_reg0    = bh.sp_ctrl_reg0;
    out->uses_texture    = (bh.flags & 1u) ? 1u : 0u;
    out->uses_ubwc       = (bh.flags & 2u) ? 1u : 0u;
    out->uses_xr10       = (bh.flags & 4u) ? 1u : 0u;
    out->is_mock         = (bh.flags & 8u) ? 1u : 0u;
    memcpy(out->insns, ((const uint8_t *)buf) + sizeof(bh), bin_bytes);
    return a650_ir3_validate(out);
}

#ifdef PIPA_HOST_TEST_MOCK_IR3
// Strictly host-test-only synthetic fixture (marked `is_mock = 1`, rejected by `validate_for_hw`).
int a650_air_host_test_mock_backend(void *ctx,
                                    const uint8_t *metallib, size_t len,
                                    const a650_metallib_info_t *info,
                                    const a650_air_compile_opts_t *opts,
                                    a650_ir3_program_t *out) {
    (void)ctx; (void)metallib; (void)len; (void)info;
    if (!opts || !out) return -22;
    out->is_mock = 1u;
    out->insns[0] = A650_IR3_CAT0_NOP;
    out->insns[1] = A650_IR3_CAT0_END;
    out->insns[2] = A650_IR3_CAT0_NOP;
    out->insns[3] = A650_IR3_CAT0_NOP;
    out->insn_count = 4u;
    out->full_regs = 2u;
    out->half_regs = 0u;
    out->constlen = 4u;
    out->uses_texture = (out->stage == A650_STAGE_FRAGMENT) ? 1u : 0u;
    out->sp_ctrl_reg0 = ((out->half_regs & 0x3Fu) << 1) | ((out->full_regs & 0x3Fu) << 7) | (1u << 31);
    return 0;
}
#endif
