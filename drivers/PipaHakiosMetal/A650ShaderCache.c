// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
#if !defined(__APPLE__)
#define _POSIX_C_SOURCE 200809L
#endif
#include "A650ShaderCache.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__)
extern int sandbox_check(pid_t pid, const char *operation, int type, ...);
#define A650_SANDBOX_FILTER_PATH_NO_REPORT (1 | 0x40000000)
#endif

uint32_t a650_scache_payload_checksum(const uint8_t *payload, size_t len) {
    uint32_t c = 0x811C9DC5u;
    for (size_t i = 0; i < len; ++i) {
        c = ((c << 5) | (c >> 27)) ^ (uint32_t)payload[i];
        c *= 0x01000193u;
    }
    return c;
}

uint32_t a650_scache_header_checksum(const a650_scache_v3_hdr_t *hdr) {
    uint32_t c = hdr->magic ^ (hdr->version * 0x9E3779B1u) ^ hdr->gpu_id ^ hdr->payload_bytes;
    c ^= (uint32_t)(hdr->pipeline_hash & 0xFFFFFFFFu) ^ (uint32_t)(hdr->pipeline_hash >> 32);
    c ^= hdr->flags ^ (hdr->payload_checksum * 0x85EBCA6Bu);
    return c;
}

int a650_scache_init(a650_scache_t *sc, const char *base_dir_override) {
    if (!sc) return -22;
    memset(sc, 0, sizeof(*sc));

    uid_t uid = geteuid();
    const char *parent = base_dir_override ? base_dir_override : "/private/var/tmp";
    int n = snprintf(sc->dir_path, sizeof(sc->dir_path),
                     "%s/NativeAdrenoMetal.cache-%u", parent, (unsigned)uid);
    if (n <= 0 || (size_t)n >= sizeof(sc->dir_path)) return -36;

#if defined(__APPLE__)
    if (sandbox_check(getpid(), "file-write-create", A650_SANDBOX_FILTER_PATH_NO_REPORT, parent) != 0) {
        sc->writable = 0;
        return -1;  // Graceful fallback: cache disabled inside strict sandbox
    }
#endif

    if (mkdir(sc->dir_path, 0700) != 0 && errno != EEXIST) {
        sc->writable = 0;
        return -errno;
    }

    struct stat st;
    if (lstat(sc->dir_path, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != uid) {
        sc->writable = 0;
        return -13;  // Refuse symlink or foreign-owned cache directory
    }
    if ((st.st_mode & 0777u) != 0700u) {
        (void)chmod(sc->dir_path, 0700);
    }
    sc->writable = 1;
    return 0;
}

static int format_entry_path(const a650_scache_t *sc, uint64_t hash, char *out, size_t cap, int is_tmp) {
    static uint64_t s_tmp_seq = 0u;
    int n = is_tmp
        ? snprintf(out, cap, "%s/%016llx.pm3c.tmp.%d.%llu", sc->dir_path, (unsigned long long)hash,
                   (int)getpid(), (unsigned long long)__atomic_fetch_add(&s_tmp_seq, 1u, __ATOMIC_RELAXED))
        : snprintf(out, cap, "%s/%016llx.pm3c", sc->dir_path, (unsigned long long)hash);
    return (n > 0 && (size_t)n < cap) ? 0 : -36;
}

int a650_scache_put(a650_scache_t *sc, uint64_t pipeline_hash, uint32_t flags,
                    const void *payload, size_t payload_len) {
    if (!sc || !sc->writable || !payload || payload_len == 0u || payload_len > A650_SCACHE_MAX_PAYLOAD) {
        return -22;
    }
    char tmp_path[A650_SCACHE_MAX_PATH + 72];
    char dst_path[A650_SCACHE_MAX_PATH + 32];
    if (format_entry_path(sc, pipeline_hash, tmp_path, sizeof(tmp_path), 1) != 0 ||
        format_entry_path(sc, pipeline_hash, dst_path, sizeof(dst_path), 0) != 0) {
        return -36;
    }

    a650_scache_v3_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = A650_SCACHE_MAGIC;
    hdr.version = A650_SCACHE_VERSION;
    hdr.gpu_id = A650_SCACHE_GPU_ID;
    hdr.payload_bytes = (uint32_t)payload_len;
    hdr.pipeline_hash = pipeline_hash;
    hdr.flags = flags;
    hdr.payload_checksum = a650_scache_payload_checksum((const uint8_t *)payload, payload_len);
    hdr.header_checksum = a650_scache_header_checksum(&hdr);

    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) return -errno;
    ssize_t w1 = write(fd, &hdr, sizeof(hdr));
    ssize_t w2 = (w1 == (ssize_t)sizeof(hdr)) ? write(fd, payload, payload_len) : -1;
    close(fd);
    if (w1 != (ssize_t)sizeof(hdr) || w2 != (ssize_t)payload_len) {
        unlink(tmp_path);
        return -5;
    }
    if (rename(tmp_path, dst_path) != 0) {
        unlink(tmp_path);
        return -errno;
    }
    sc->stores++;
    return 0;
}

int a650_scache_get_hdr(a650_scache_t *sc, uint64_t pipeline_hash,
                        a650_scache_v3_hdr_t *hdr_out,
                        void *out_buf, size_t out_cap, size_t *out_len) {
    if (!sc || !sc->writable || !out_buf || !out_len) return -22;
    char path[A650_SCACHE_MAX_PATH + 32];
    if (format_entry_path(sc, pipeline_hash, path, sizeof(path), 0) != 0) return -36;

    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) {
        sc->misses++;
        return -2;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < (off_t)sizeof(a650_scache_v3_hdr_t)) {
        close(fd);
        sc->misses++;
        return -71;
    }

    a650_scache_v3_hdr_t hdr;
    ssize_t r1 = read(fd, &hdr, sizeof(hdr));
    if (r1 != (ssize_t)sizeof(hdr) ||
        hdr.magic != A650_SCACHE_MAGIC ||
        hdr.version != A650_SCACHE_VERSION ||
        hdr.gpu_id != A650_SCACHE_GPU_ID ||
        hdr.pipeline_hash != pipeline_hash ||
        hdr.payload_bytes == 0u ||
        hdr.payload_bytes > A650_SCACHE_MAX_PAYLOAD ||
        hdr.payload_bytes > out_cap ||
        (uint64_t)st.st_size != (uint64_t)sizeof(hdr) + (uint64_t)hdr.payload_bytes) {
        close(fd);
        sc->misses++;
        return -71;
    }
    if (a650_scache_header_checksum(&hdr) != hdr.header_checksum) {
        close(fd);
        sc->misses++;
        return -74;
    }
    ssize_t r2 = read(fd, out_buf, hdr.payload_bytes);
    close(fd);
    if (r2 != (ssize_t)hdr.payload_bytes) {
        sc->misses++;
        return -5;
    }
    if (a650_scache_payload_checksum((const uint8_t *)out_buf, hdr.payload_bytes) != hdr.payload_checksum) {
        sc->misses++;
        return -74;  // Corrupted payload
    }
    if (hdr_out) *hdr_out = hdr;
    *out_len = hdr.payload_bytes;
    sc->hits++;
    return 0;
}

int a650_scache_get(a650_scache_t *sc, uint64_t pipeline_hash,
                    void *out_buf, size_t out_cap, size_t *out_len) {
    return a650_scache_get_hdr(sc, pipeline_hash, NULL, out_buf, out_cap, out_len);
}
