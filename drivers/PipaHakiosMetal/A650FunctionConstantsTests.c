// SPDX-License-Identifier: MIT
// Unit tests for A650FunctionConstants (order-independent hashing, bool canonicalization, round-trip serialization).
#include "A650FunctionConstants.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    a650_fn_const_set_t a, b;
    a650_fn_const_init(&a);
    a650_fn_const_init(&b);

    uint8_t flag_a = 1u, flag_b = 0xffu; /* both represent true */
    uint32_t mode = 3u;
    float scale[4] = {1.0f, 0.5f, 0.25f, 1.0f};

    /* Insert in opposite orders: hashes MUST match identically. */
    assert(a650_fn_const_set_index(&a, 0u, A650_CONST_BOOL, &flag_a, "use_ubwc") == 0);
    assert(a650_fn_const_set_index(&a, 7u, A650_CONST_UINT32, &mode, "blend_mode") == 0);
    assert(a650_fn_const_set_index(&a, 2u, A650_CONST_FLOAT4, scale, "color_scale") == 0);

    assert(a650_fn_const_set_index(&b, 2u, A650_CONST_FLOAT4, scale, "color_scale") == 0);
    assert(a650_fn_const_set_index(&b, 7u, A650_CONST_UINT32, &mode, "blend_mode") == 0);
    assert(a650_fn_const_set_index(&b, 0u, A650_CONST_BOOL, &flag_b, "use_ubwc") == 0);

    uint64_t ha = a650_fn_const_hash64(&a);
    uint64_t hb = a650_fn_const_hash64(&b);
    assert(ha != 0ULL && ha == hb);

    /* Lookup by index and name. */
    const a650_fn_const_t *f = a650_fn_const_find_name(&a, "use_ubwc");
    assert(f && f->index == 0u && f->value[0] == 1u);
    assert(a650_fn_const_find_index(&b, 0u)->value[0] == 1u);

    /* Pipeline hash mixes cleanly. */
    uint64_t base = 0x1122334455667788ULL;
    assert(a650_fn_const_mix_pipeline_hash(base, &a) != base);
    assert(a650_fn_const_mix_pipeline_hash(base, &a) == a650_fn_const_mix_pipeline_hash(base, &b));

    /* Serialization round-trip + tamper detection. */
    uint8_t blob[4096];
    size_t blob_len = 0;
    assert(a650_fn_const_serialize(&a, blob, sizeof(blob), &blob_len) == 0);
    a650_fn_const_set_t decoded;
    assert(a650_fn_const_deserialize(blob, blob_len, &decoded) == 0);
    assert(decoded.count == 3u && a650_fn_const_hash64(&decoded) == ha);

    blob[blob_len - 1] ^= 0x55u;
    assert(a650_fn_const_deserialize(blob, blob_len, &decoded) == -74);

    printf("PASS: A650FunctionConstants (canonical hash, bool norm, lookup, Format-v3 blob round-trip)\n");
    return 0;
}
