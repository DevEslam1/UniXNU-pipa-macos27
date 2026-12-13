// SPDX-License-Identifier: BSD-2-Clause-Patent
// ath11k diagnostic/logging bridge routed through lx_plat->log (matching Ath12kWifi src/nw_debug.c).
#include "lx_pci.h"
#include "lx_plat.h"
#include "core.h"
#include "debug.h"

static void emit(int level, const char *fmt, va_list ap) {
    char b[300];
    vsnprintf(b, sizeof b, fmt, ap);
    size_t n = strlen(b);
    if (n && b[n - 1] == '\n') b[n - 1] = 0;
    if (lx_plat && lx_plat->log) lx_plat->log(level, b);
    if (lx_log_tap) lx_log_tap(level, b);
}

void ath11k_info(struct ath11k_base *ab, const char *fmt, ...) {
    (void)ab;
    va_list ap;
    va_start(ap, fmt);
    emit(6, fmt, ap);
    va_end(ap);
}

void ath11k_err(struct ath11k_base *ab, const char *fmt, ...) {
    (void)ab;
    va_list ap;
    va_start(ap, fmt);
    emit(3, fmt, ap);
    va_end(ap);
}

void ath11k_warn(struct ath11k_base *ab, const char *fmt, ...) {
    (void)ab;
    va_list ap;
    va_start(ap, fmt);
    emit(4, fmt, ap);
    va_end(ap);
}

#ifdef CONFIG_ATH11K_DEBUG
// "debug.h" here resolves to another copy on the include path, not ath11k's, so the mask is a plain unsigned int (the C
// enum's ABI) and the variable is declared locally; ath11k core.c defines it.
extern unsigned int ath11k_debug_mask;
void __ath11k_dbg(struct ath11k_base *ab, unsigned int mask, const char *fmt, ...) {
    (void)ab;
    (void)mask;
    va_list ap;
    va_start(ap, fmt);
    emit(7, fmt, ap);
    va_end(ap);
}

void ath11k_dbg_dump(struct ath11k_base *ab, unsigned int mask, const char *msg,
                     const char *prefix, const void *buf, size_t len) {
    (void)ab;
    (void)prefix;
    if (!(ath11k_debug_mask & mask)) return;
    if (msg && lx_plat && lx_plat->log) lx_plat->log(7, msg);
    const u8 *p = buf;
    char l[100];
    for (size_t i = 0; i < len; i += 16) {
        int o = snprintf(l, sizeof l, "%04zx:", i);
        for (size_t k = i; k < i + 16 && k < len; k++) {
            o += snprintf(l + o, sizeof l - o, " %02x", p[k]);
        }
        if (lx_plat && lx_plat->log) lx_plat->log(7, l);
    }
}
#endif
