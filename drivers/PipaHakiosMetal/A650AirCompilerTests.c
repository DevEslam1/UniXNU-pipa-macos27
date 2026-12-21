// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
#include "A650AirCompiler.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void build_test_metallib(uint8_t *buf, size_t *len_out, const char *name, uint8_t stage_kind) {
    memset(buf, 0, 128);
    buf[0] = 'M'; buf[1] = 'T'; buf[2] = 'L'; buf[3] = 'B';
    buf[6] = 2; buf[8] = 7;  // version 2.7
    size_t pos = 32;
    size_t nlen = strlen(name);
    memcpy(buf + pos, "NAME", 4);
    buf[pos + 4] = (uint8_t)(nlen & 0xFFu);
    buf[pos + 5] = (uint8_t)(nlen >> 8);
    memcpy(buf + pos + 6, name, nlen);
    pos += 6 + nlen;
    memcpy(buf + pos, "TYPE", 4);
    buf[pos + 4] = 1; buf[pos + 5] = 0;
    buf[pos + 6] = stage_kind;
    pos += 7;
    buf[16] = (uint8_t)(pos & 0xFFu);
    *len_out = pos;
}

int main(void) {
    uint8_t lib[128];
    size_t lib_len = 0;
    build_test_metallib(lib, &lib_len, "fs_textured_quad", 1u /* fragment */);

    // 1. Parse metallib metadata & stage accurately
    a650_metallib_info_t info;
    assert(a650_air_parse_metallib(lib, lib_len, &info) == 0);
    assert(info.has_explicit_stage == 1u);
    assert(info.stage == A650_STAGE_FRAGMENT);
    assert(strcmp(info.entry_name, "fs_textured_quad") == 0);

    // 2. Without a registered/linked IR3 backend, compile MUST fail with -38 (-ENOSYS)
    a650_air_register_backend(NULL, NULL);
    a650_air_compile_opts_t opts = {
        .stage = A650_STAGE_VERTEX,  // Deliberately different from metallib TYPE=fragment
        .color_format = A650_PFMT_BGR10_XR,
        .enable_ubwc = 1u,
        .enable_blend = 1u,
        .enable_fb_fetch = 0u,
        .strict_stage_match = 0u,
        .tex_slot = 0u,
        .samp_slot = 0u,
    };
    a650_ir3_program_t prog;
    assert(a650_air_compile_to_ir3(lib, lib_len, &opts, &prog) == -38);

    // 3. Strict stage mismatch must fail with -22
    opts.strict_stage_match = 1u;
    assert(a650_air_compile_to_ir3(lib, lib_len, &opts, &prog) == -22);
    opts.strict_stage_match = 0u;

    // 4. With host-test mock backend registered, info.stage (FRAGMENT) overrides opts.stage,
    //    structural validation passes, AND hardware validation refuses is_mock==1 (-95).
#ifdef PIPA_HOST_TEST_MOCK_IR3
    a650_air_register_backend(a650_air_host_test_mock_backend, NULL);
    assert(a650_air_compile_to_ir3(lib, lib_len, &opts, &prog) == 0);
    assert(prog.stage == A650_STAGE_FRAGMENT);
    assert(prog.chip_id == 0x06050002u);
    assert(prog.uses_ubwc == 1u && prog.uses_xr10 == 1u);
    assert(prog.is_mock == 1u);
    assert(a650_ir3_validate(&prog) == 0);
    assert(a650_ir3_validate_for_hw(&prog) == -95);
    // Verify compact serialization is tiny (48B hdr + 4*8B = 80B, not 16 KiB!) and round-trips cleanly:
    uint8_t blob[256];
    size_t blob_len = 0;
    assert(a650_ir3_serialize(&prog, blob, sizeof(blob), &blob_len) == 0);
    assert(blob_len == sizeof(a650_ir3_blob_hdr_t) + prog.insn_count * sizeof(uint64_t));
    assert(blob_len < 128u);
    a650_ir3_program_t roundtrip;
    assert(a650_ir3_deserialize(blob, blob_len, &roundtrip) == 0);
    assert(roundtrip.stage == prog.stage && roundtrip.insn_count == prog.insn_count);
    assert(roundtrip.pipeline_hash64 == prog.pipeline_hash64 && roundtrip.is_mock == 1u);
    assert(a650_ir3_validate_for_hw(&roundtrip) == -95);
    a650_air_register_backend(NULL, NULL);
#endif

    // 5. Reject non-MTLB container
    uint8_t bad[32] = {0};
    assert(a650_air_parse_metallib(bad, sizeof(bad), &info) == -2);

    puts("PASS: A650AirCompilerTests (MTLB parser, stage fidelity, -ENOSYS without Mesa ir3, hardware mock gate)");
    return 0;
}
