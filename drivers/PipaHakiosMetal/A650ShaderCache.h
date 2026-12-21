// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
// Persistent On-Disk Format-v3 Shader Cache (`PM3C`) for Adreno 650 Direct Metal.
// Uses per-UID writable directory `/private/var/tmp/NativeAdrenoMetal.cache-<uid>/` with
// macOS `sandbox_check` + `lstat` ownership/mode guard (never falls back to `/var/root/Library`).
//
// Wire/header layout is 1:1 ABI-identical to `hmb_shader_cache_v3_hdr_t` in
// `package/HakiosMetalBridgeBoard.h` (selector 0x79).
#ifndef PIPA_A650_SHADER_CACHE_H
#define PIPA_A650_SHADER_CACHE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define A650_SCACHE_MAGIC       0x43334D50u  // 'PM3C'
#define A650_SCACHE_VERSION     3u
#define A650_SCACHE_GPU_ID      0x06050002u
#define A650_SCACHE_MAX_PATH    256u
#define A650_SCACHE_MAX_PAYLOAD (256u * 1024u)

typedef struct a650_scache_v3_hdr {
    uint32_t magic;
    uint32_t version;
    uint32_t gpu_id;
    uint32_t payload_bytes;
    uint64_t pipeline_hash;
    uint32_t flags;
    uint32_t payload_checksum;  // Checksum over payload[0..payload_bytes-1]
    uint32_t header_checksum;   // Checksum over all header fields above (binds payload_checksum)
    uint32_t reserved;
} a650_scache_v3_hdr_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(a650_scache_v3_hdr_t) == 40u, "a650_scache_v3_hdr_t must be 40 bytes");
#endif

typedef struct a650_scache {
    char     dir_path[A650_SCACHE_MAX_PATH];
    uint32_t hits;
    uint32_t misses;
    uint32_t stores;
    int      writable;
} a650_scache_t;

// Exact checksum functions shared with package/HakiosMetalBridgeBoard.h (selector 0x79):
uint32_t a650_scache_payload_checksum(const uint8_t *payload, size_t len);
uint32_t a650_scache_header_checksum(const a650_scache_v3_hdr_t *hdr);

// Initialize per-UID cache directory (if base_dir == NULL, uses `/private/var/tmp/NativeAdrenoMetal.cache-<uid>`).
int a650_scache_init(a650_scache_t *sc, const char *base_dir_override);

// Store compiled IR3 binary atomically (temp file + rename).
int a650_scache_put(a650_scache_t *sc, uint64_t pipeline_hash, uint32_t flags,
                    const void *payload, size_t payload_len);

// Lookup compiled IR3 binary; verifies regular file, exact size, PM3C magic, version=3,
// gpu_id=0x06050002, header_checksum, and payload_checksum. Optionally returns the verified header.
int a650_scache_get_hdr(a650_scache_t *sc, uint64_t pipeline_hash,
                        a650_scache_v3_hdr_t *hdr_out,
                        void *out_buf, size_t out_cap, size_t *out_len);

int a650_scache_get(a650_scache_t *sc, uint64_t pipeline_hash,
                    void *out_buf, size_t out_cap, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif  // PIPA_A650_SHADER_CACHE_H
