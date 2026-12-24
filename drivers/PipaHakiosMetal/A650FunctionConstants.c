// SPDX-License-Identifier: MIT
// Metal MTLFunctionConstantValues canonical store, FNV-1a cache hashing, and serialization.
#include "A650FunctionConstants.h"
#include <string.h>

static inline uint64_t fnv1a_step(uint64_t h, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 0x100000001b3ULL;
    }
    return h;
}

void a650_fn_const_init(a650_fn_const_set_t *set) {
    if (!set) return;
    memset(set, 0, sizeof(*set));
}

uint8_t a650_const_type_size(a650_const_type_t type) {
    switch (type) {
    case A650_CONST_BOOL:
    case A650_CONST_INT8:
    case A650_CONST_UINT8:
        return 1u;
    case A650_CONST_INT16:
    case A650_CONST_UINT16:
    case A650_CONST_HALF16:
        return 2u;
    case A650_CONST_INT32:
    case A650_CONST_UINT32:
    case A650_CONST_FLOAT32:
        return 4u;
    case A650_CONST_INT2:
    case A650_CONST_UINT2:
    case A650_CONST_FLOAT2:
        return 8u;
    case A650_CONST_FLOAT4:
        return 16u;
    default:
        return 0u;
    }
}

int a650_fn_const_set_index(a650_fn_const_set_t *set,
                            uint16_t index,
                            a650_const_type_t type,
                            const void *data,
                            const char *optional_name) {
    if (!set || !data) return -22;
    uint8_t sz = a650_const_type_size(type);
    if (sz == 0u || sz > A650_FN_CONST_MAX_BYTES) return -22;

    a650_fn_const_t *slot = NULL;
    for (uint32_t i = 0; i < set->count; ++i) {
        if (set->entries[i].index == index) {
            slot = &set->entries[i];
            break;
        }
    }
    if (!slot) {
        if (set->count >= A650_FN_CONST_MAX_ENTRIES) return -28; /* -ENOSPC */
        slot = &set->entries[set->count++];
    }
    memset(slot, 0, sizeof(*slot));
    slot->index = index;
    slot->type = (uint8_t)type;
    slot->byte_len = sz;
    memcpy(slot->value, data, sz);
    if (type == A650_CONST_BOOL) {
        /* Canonicalize non-zero bools to 1 so cache keys never diverge on 0x01 vs 0xff. */
        slot->value[0] = slot->value[0] ? 1u : 0u;
    }
    if (optional_name && optional_name[0] != '\0') {
        slot->has_name = 1u;
        size_t n = strlen(optional_name);
        if (n >= A650_FN_CONST_MAX_NAME) n = A650_FN_CONST_MAX_NAME - 1u;
        memcpy(slot->name, optional_name, n);
        slot->name[n] = '\0';
    }
    return 0;
}

const a650_fn_const_t *a650_fn_const_find_index(const a650_fn_const_set_t *set, uint16_t index) {
    if (!set) return NULL;
    for (uint32_t i = 0; i < set->count && i < A650_FN_CONST_MAX_ENTRIES; ++i) {
        if (set->entries[i].index == index) return &set->entries[i];
    }
    return NULL;
}

const a650_fn_const_t *a650_fn_const_find_name(const a650_fn_const_set_t *set, const char *name) {
    if (!set || !name || name[0] == '\0') return NULL;
    for (uint32_t i = 0; i < set->count && i < A650_FN_CONST_MAX_ENTRIES; ++i) {
        if (set->entries[i].has_name && strcmp(set->entries[i].name, name) == 0) {
            return &set->entries[i];
        }
    }
    return NULL;
}

uint64_t a650_fn_const_hash64(const a650_fn_const_set_t *set) {
    if (!set || set->count == 0u) return 0ULL;
    uint32_t n = set->count < A650_FN_CONST_MAX_ENTRIES ? set->count : A650_FN_CONST_MAX_ENTRIES;

    /* Insertion-sort indices so insertion order never affects the specialization hash. */
    uint32_t order[A650_FN_CONST_MAX_ENTRIES];
    for (uint32_t i = 0; i < n; ++i) order[i] = i;
    for (uint32_t i = 1; i < n; ++i) {
        uint32_t key = order[i];
        uint16_t key_idx = set->entries[key].index;
        uint32_t j = i;
        while (j > 0u && set->entries[order[j - 1u]].index > key_idx) {
            order[j] = order[j - 1u];
            --j;
        }
        order[j] = key;
    }

    uint64_t h = 0xcbf29ce484222325ULL;
    h = fnv1a_step(h, &n, sizeof(n));
    for (uint32_t i = 0; i < n; ++i) {
        const a650_fn_const_t *e = &set->entries[order[i]];
        h = fnv1a_step(h, &e->index, sizeof(e->index));
        h = fnv1a_step(h, &e->type, sizeof(e->type));
        h = fnv1a_step(h, &e->byte_len, sizeof(e->byte_len));
        h = fnv1a_step(h, e->value, e->byte_len);
    }
    return h;
}

uint64_t a650_fn_const_mix_pipeline_hash(uint64_t base_air_hash64,
                                         const a650_fn_const_set_t *set) {
    uint64_t ch = a650_fn_const_hash64(set);
    if (ch == 0ULL) return base_air_hash64;
    uint64_t h = 0xcbf29ce484222325ULL;
    h = fnv1a_step(h, &base_air_hash64, sizeof(base_air_hash64));
    h = fnv1a_step(h, &ch, sizeof(ch));
    return h;
}

typedef struct {
    uint32_t magic;
    uint32_t count;
    uint64_t hash64;
} fn_const_blob_hdr_t;

int a650_fn_const_serialize(const a650_fn_const_set_t *set,
                            void *out_buf, size_t out_cap, size_t *out_len) {
    if (!set || !out_buf || !out_len) return -22;
    if (set->count > A650_FN_CONST_MAX_ENTRIES) return -22;
    size_t needed = sizeof(fn_const_blob_hdr_t) + (size_t)set->count * sizeof(a650_fn_const_t);
    if (out_cap < needed) return -28;

    fn_const_blob_hdr_t hdr;
    hdr.magic = A650_FN_CONST_BLOB_MAGIC;
    hdr.count = set->count;
    hdr.hash64 = a650_fn_const_hash64(set);

    uint8_t *dst = (uint8_t *)out_buf;
    memcpy(dst, &hdr, sizeof(hdr));
    if (set->count > 0u) {
        memcpy(dst + sizeof(hdr), set->entries, (size_t)set->count * sizeof(a650_fn_const_t));
    }
    *out_len = needed;
    return 0;
}

int a650_fn_const_deserialize(const void *buf, size_t len, a650_fn_const_set_t *out) {
    if (!buf || !out || len < sizeof(fn_const_blob_hdr_t)) return -22;
    fn_const_blob_hdr_t hdr;
    memcpy(&hdr, buf, sizeof(hdr));
    if (hdr.magic != A650_FN_CONST_BLOB_MAGIC || hdr.count > A650_FN_CONST_MAX_ENTRIES) {
        return -22;
    }
    size_t expected = sizeof(fn_const_blob_hdr_t) + (size_t)hdr.count * sizeof(a650_fn_const_t);
    if (len != expected) return -22;

    a650_fn_const_init(out);
    out->count = hdr.count;
    if (hdr.count > 0u) {
        memcpy(out->entries, (const uint8_t *)buf + sizeof(hdr),
               (size_t)hdr.count * sizeof(a650_fn_const_t));
    }
    for (uint32_t i = 0u; i < out->count; ++i) {
        const a650_fn_const_t *e = &out->entries[i];
        uint8_t expected_sz = a650_const_type_size((a650_const_type_t)e->type);
        if (expected_sz == 0u || e->byte_len != expected_sz || e->byte_len > A650_FN_CONST_MAX_BYTES ||
            (e->has_name != 0u && memchr(e->name, '\0', A650_FN_CONST_MAX_NAME) == NULL)) {
            a650_fn_const_init(out);
            return -22;
        }
    }
    if (a650_fn_const_hash64(out) != hdr.hash64) {
        a650_fn_const_init(out);
        return -74; /* -EBADMSG */
    }
    return 0;
}
