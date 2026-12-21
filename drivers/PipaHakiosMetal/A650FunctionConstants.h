// SPDX-License-Identifier: MIT
// Metal MTLFunctionConstantValues representation, canonical FNV-1a specialization hash,
// and binary serialization for Adreno 650 Direct Metal (`PipaHakiosMetal`).
#ifndef PIPA_A650_FUNCTION_CONSTANTS_H
#define PIPA_A650_FUNCTION_CONSTANTS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define A650_FN_CONST_MAX_ENTRIES   64u
#define A650_FN_CONST_MAX_NAME      48u
#define A650_FN_CONST_MAX_BYTES     16u   /* up to float4 / uint4 */
#define A650_FN_CONST_BLOB_MAGIC    0x434E4636u  /* '6FNC' */

typedef enum {
    A650_CONST_BOOL    = 1,
    A650_CONST_INT8    = 2,
    A650_CONST_UINT8   = 3,
    A650_CONST_INT16   = 4,
    A650_CONST_UINT16  = 5,
    A650_CONST_INT32   = 6,
    A650_CONST_UINT32  = 7,
    A650_CONST_HALF16  = 8,
    A650_CONST_FLOAT32 = 9,
    A650_CONST_INT2    = 10,
    A650_CONST_UINT2   = 11,
    A650_CONST_FLOAT2  = 12,
    A650_CONST_FLOAT4  = 13,
} a650_const_type_t;

typedef struct {
    uint16_t          index;
    uint8_t           type;       /* a650_const_type_t */
    uint8_t           byte_len;   /* 1..16 */
    uint8_t           has_name;
    uint8_t           _pad[3];
    char              name[A650_FN_CONST_MAX_NAME];
    uint8_t           value[A650_FN_CONST_MAX_BYTES];
} a650_fn_const_t;

typedef struct {
    uint32_t        count;
    uint32_t        _pad;
    a650_fn_const_t entries[A650_FN_CONST_MAX_ENTRIES];
} a650_fn_const_set_t;

/* Initialize an empty function constant set. */
void a650_fn_const_init(a650_fn_const_set_t *set);

/* Return exact byte size for a given a650_const_type_t (0 if invalid). */
uint8_t a650_const_type_size(a650_const_type_t type);

/* Set or overwrite a constant by numeric index (optional name may be NULL). */
int a650_fn_const_set_index(a650_fn_const_set_t *set,
                            uint16_t index,
                            a650_const_type_t type,
                            const void *data,
                            const char *optional_name);

/* Lookup by numeric index or by name (returns NULL if not present). */
const a650_fn_const_t *a650_fn_const_find_index(const a650_fn_const_set_t *set, uint16_t index);
const a650_fn_const_t *a650_fn_const_find_name(const a650_fn_const_set_t *set, const char *name);

/*
 * Compute order-independent canonical FNV-1a 64-bit hash of the constant set
 * (entries are hashed in ascending index order) so identical specialization sets
 * always hit the same Format-v3 disk shader cache key.
 */
uint64_t a650_fn_const_hash64(const a650_fn_const_set_t *set);

/* Combine base metallib air_hash64 + function constant specialization hash. */
uint64_t a650_fn_const_mix_pipeline_hash(uint64_t base_air_hash64,
                                         const a650_fn_const_set_t *set);

/* Serialize / deserialize for Format-v3 shader cache metadata. */
int a650_fn_const_serialize(const a650_fn_const_set_t *set,
                            void *out_buf, size_t out_cap, size_t *out_len);
int a650_fn_const_deserialize(const void *buf, size_t len, a650_fn_const_set_t *out);

#ifdef __cplusplus
}
#endif

#endif /* PIPA_A650_FUNCTION_CONSTANTS_H */
