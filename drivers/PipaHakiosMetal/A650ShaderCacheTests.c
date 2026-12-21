// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
#define _POSIX_C_SOURCE 200809L
#include "A650ShaderCache.h"
#include "HakiosMetalBridgeBoard.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int dummy_submit(void *ctx, const uint64_t *iova, const uint32_t *w, uint32_t n, uint32_t *f) {
    (void)ctx; (void)iova; (void)w; (void)n; *f = 1u; return 0;
}

int main(void) {
    char tmpl[] = "/tmp/pipa_scache_test_XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir != NULL);

    a650_scache_t sc;
    assert(a650_scache_init(&sc, dir) == 0);
    assert(sc.writable == 1);

    uint64_t hash = 0x1122334455667788ULL;
    uint8_t payload[64];
    for (size_t i = 0; i < sizeof(payload); ++i) payload[i] = (uint8_t)(i ^ 0xA5u);

    // 1. Put + Get with header extraction
    assert(a650_scache_put(&sc, hash, 0x3u, payload, sizeof(payload)) == 0);
    a650_scache_v3_hdr_t hdr;
    uint8_t out[128];
    size_t out_len = 0;
    assert(a650_scache_get_hdr(&sc, hash, &hdr, out, sizeof(out), &out_len) == 0);
    assert(out_len == sizeof(payload));
    assert(memcmp(payload, out, sizeof(payload)) == 0);

    // 2. Round-trip through kernel hmb_client_dispatch(..., HMB_SEL_SHADER_CACHE_V3, ...)
    hmb_client_t client;
    hmb_client_init(&client);
    hmb_ops_t ops;
    memset(&ops, 0, sizeof(ops));
    ops.submit_ibs = dummy_submit;

    // Header-only validation via selector 0x79:
    assert(hmb_client_dispatch(&client, &ops, HMB_SEL_SHADER_CACHE_V3, &hdr, sizeof(hdr)) == 0);

    // Header + payload full validation via selector 0x79:
    uint8_t wire[sizeof(hdr) + sizeof(payload)];
    memcpy(wire, &hdr, sizeof(hdr));
    memcpy(wire + sizeof(hdr), out, sizeof(payload));
    assert(hmb_client_dispatch(&client, &ops, HMB_SEL_SHADER_CACHE_V3, wire, sizeof(wire)) == 0);

    // Tampered payload MUST fail selector 0x79 with -6:
    wire[sizeof(hdr) + 10] ^= 0xFFu;
    assert(hmb_client_dispatch(&client, &ops, HMB_SEL_SHADER_CACHE_V3, wire, sizeof(wire)) == -6);

    // 3. Test trailing garbage bytes rejected by fstat() exact-size check in a650_scache_get():
    char entry_path[512];
    snprintf(entry_path, sizeof(entry_path), "%s/%016llx.pm3c", sc.dir_path, (unsigned long long)hash);
    int fd = open(entry_path, O_WRONLY | O_APPEND);
    assert(fd >= 0);
    uint8_t extra = 0xEE;
    assert(write(fd, &extra, 1) == 1);
    close(fd);
    assert(a650_scache_get(&sc, hash, out, sizeof(out), &out_len) == -71);

    // Cleanup
    unlink(entry_path);
    rmdir(sc.dir_path);
    rmdir(dir);

    puts("PASS: A650ShaderCacheTests (Format-v3 0x79 round-trip checksum parity, tamper reject, fstat exact-size check)");
    return 0;
}
