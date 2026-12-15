// SPDX-License-Identifier: BSD-2-Clause-Patent
// The audio DSP's view of the shared sample buffer. ASM takes 32-bit addresses (the upper word names the SMMU stream), and nearly all of
// macOS's memory on pipa lies above 4 GiB. So stream 0x1801 gets its own translation with only this buffer in it: three 4 KiB tables for the
// SMMU set-up in UsbHostBoard.h (36-bit input, first level of 1 GiB entries). Host-tested by AudioTests.c.
#ifndef PIPA_APR_WINDOW_H
#define PIPA_APR_WINDOW_H
#include <stdint.h>
#define APR_WINDOW_TABLES 12288u          // first, second and third level
#define APR_WINDOW_BASE   0x40000000ull   // where the DSP sees the buffer (first-level entry 1); ours to choose
#define APR_WINDOW_MAX    0x200000u       // one third-level table
#define APR_WINDOW_MAIR0  0x44ffu         // attribute 0 as UsbHostBoard.h sets it; attribute 1: normal, not cached
static inline int apr_window_fill(uint64_t *tables, uint64_t tables_pa, uint64_t buffer_pa, uint32_t bytes) {
    if (!tables || !tables_pa || (tables_pa & 4095u) || !buffer_pa || (buffer_pa & 4095u) || !bytes || (bytes & 4095u) || bytes > APR_WINDOW_MAX ||
        tables_pa + APR_WINDOW_TABLES > 1ull << 36 || buffer_pa + bytes > 1ull << 36) return -1;
    for (unsigned i = 0; i < APR_WINDOW_TABLES / 8u; ++i) tables[i] = 0;
    tables[APR_WINDOW_BASE >> 30] = (tables_pa + 4096u) | 3u;
    tables[512] = (tables_pa + 8192u) | 3u;
    for (unsigned i = 0; i < bytes / 4096u; ++i)   // page, attribute 1, read/write, outer shareable, accessed, never executed
        tables[1024 + i] = (buffer_pa + i * 4096ull) | 3u | 1u << 2 | 1u << 6 | 2u << 8 | 1u << 10 | 3ull << 53;
    return 0;
}
// The payload's place in an APR packet: the header's length in words is in bits 4 to 7 of the first field. Ours is 5 words, the DSP's 8.
static inline uint32_t apr_header_bytes(const uint8_t *packet, uint32_t length) {
    const uint32_t bytes = length ? (packet[0] >> 4 & 15u) * 4u : 0u;
    return bytes >= 20u && bytes <= length ? bytes : 0u;
}
#endif
