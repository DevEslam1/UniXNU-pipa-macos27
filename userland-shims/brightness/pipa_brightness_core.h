// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure-C11 CoreBrightness & BacklightServicesHost state machine for Xiaomi Pad 6 (pipa, KTZ8866 backlight).
//
// Wires Darwin's BrightnessSystemClient/BrightnessSystem ("DisplayBrightness", "DisplayBrightnessAuto")
// and SpringBoard's BLSHOSDisplayInterface display-mode transitions directly to PipaBacklight's IOKit
// properties (`package/PipaBacklight.cpp`: "brightness", "brightness-percent", "blank", "dim").
//
// Attribution:
//   Darwin 26/27 CoreBrightness / BLSHOSDisplayInterface watchdog behavior & ObjC method-signature
//   verification patterns informed by oosexgang/hakios-xnu-kernel (components/brightness/inject_backlight.c
//   & inject_brightness.c, APSL-2.0; see userland-shims/README.md). Clean-room BSD-2-Clause-Patent code.
#ifndef PIPA_USERLAND_BRIGHTNESS_CORE_H
#define PIPA_USERLAND_BRIGHTNESS_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// PipaBacklight IOKit service & property names (matching package/PipaBacklight.cpp).
#define PIPA_BL_IOKIT_CLASS          "PipaBacklight"
#define PIPA_BL_PROP_BRIGHTNESS_RAW  "brightness"
#define PIPA_BL_PROP_BRIGHTNESS_PCT  "brightness-percent"
#define PIPA_BL_PROP_BLANK           "blank"
#define PIPA_BL_PROP_DIM             "dim"
#define PIPA_BL_PROP_RO_BRIGHTNESS   "Brightness"
#define PIPA_BL_PROP_RO_PERCENT      "BrightnessPercent"
#define PIPA_BL_PROP_RO_ENABLED      "BacklightEnabled"
#define PIPA_BL_KTZ_MAX_RAW          2047u
#define PIPA_BL_MILLI_MAX            1000u

// Display power actions derived from Darwin's BLS display-mode names.
enum pipa_bl_power_mode {
    PIPA_BL_POWER_UNKNOWN = -1,
    PIPA_BL_POWER_OFF     = 0,
    PIPA_BL_POWER_ON      = 1,
    PIPA_BL_POWER_DIM     = 2,
};

// Strip numeric stack offsets from an ObjC runtime type encoding ("v40@0:8q16d24@?32" -> "v@:qd@?").
// Returns 1 on success, 0 on NULL/invalid input.
static inline int pipa_objc_strip_type_offsets(const char *raw_enc, char *out, size_t cap) {
    if (!raw_enc || !out || cap < 2u) return 0;
    size_t n = 0u;
    for (const char *p = raw_enc; *p != '\0' && n + 1u < cap; ++p) {
        if (*p < '0' || *p > '9') {
            out[n++] = *p;
        }
    }
    out[n] = '\0';
    return (n > 0u) ? 1 : 0;
}

// Validate BLSHOSDisplayInterface method signatures (accepts 32-bit i/I or 64-bit q/Q mode arg).
static inline int pipa_bl_validate_transition_sigs(const char *trans_enc, const char *done_enc,
                                                   int *out_mode_is_32) {
    char t[32], d[32];
    if (!pipa_objc_strip_type_offsets(trans_enc, t, sizeof(t))) return 0;
    if (!pipa_objc_strip_type_offsets(done_enc, d, sizeof(d))) return 0;
    if (strncmp(t, "v@:", 3u) != 0 || strcmp(t + 4, "d@?") != 0) return 0;
    if (strlen(d) != 5u || strncmp(d, "v@:", 3u) != 0 || d[4] != '@') return 0;
    char tm = t[3], dm = d[3];
    if ((tm != 'q' && tm != 'Q' && tm != 'i' && tm != 'I') || tm != dm) return 0;
    if (out_mode_is_32) *out_mode_is_32 = (tm == 'i' || tm == 'I') ? 1 : 0;
    return 1;
}

// Convert CoreBrightness DisplayBrightness scalar (0.0..1.0) to KTZ8866 11-bit raw (0..2047).
// Strictly rejects NaN (returns -1) so a NaN scalar can never blank the panel.
static inline int pipa_bl_scalar_to_ktz_raw(double scalar) {
    if (!(scalar == scalar)) return -1; // NaN guard
    if (scalar <= 0.0) return 0;
    if (scalar >= 1.0) return (int)PIPA_BL_KTZ_MAX_RAW;
    return (int)(scalar * (double)PIPA_BL_KTZ_MAX_RAW + 0.5);
}

// Convert KTZ8866 11-bit raw (0..2047) back to CoreBrightness scalar (0.0..1.0).
static inline double pipa_bl_ktz_raw_to_scalar(uint32_t raw) {
    if (raw >= PIPA_BL_KTZ_MAX_RAW) return 1.0;
    return (double)raw / (double)PIPA_BL_KTZ_MAX_RAW;
}

// Convert CoreBrightness scalar (0.0..1.0) to integer percent (0..100), rejecting NaN (-1).
static inline int pipa_bl_scalar_to_percent(double scalar) {
    if (!(scalar == scalar)) return -1;
    if (scalar <= 0.0) return 0;
    if (scalar >= 1.0) return 100;
    return (int)(scalar * 100.0 + 0.5);
}

// Map Darwin's BLS display-mode name string (e.g. "Off", "AlwaysOnDim", "ActiveOn") to panel power mode.
static inline enum pipa_bl_power_mode pipa_bl_classify_mode_name(const char *mode_name) {
    if (!mode_name || mode_name[0] == '\0') return PIPA_BL_POWER_UNKNOWN;
    if (strstr(mode_name, "Off") != NULL) return PIPA_BL_POWER_OFF;
    if (strstr(mode_name, "Dim") != NULL) return PIPA_BL_POWER_DIM;
    return PIPA_BL_POWER_ON;
}

// Ordered display-mode transition tracker preventing Darwin 27 BLS CB_DM watchdog aborts and stale-Off races.
struct pipa_bl_transition_tracker {
    uint64_t next_seq;
    uint64_t newest_begun;
    int      has_pending;
    uint64_t pending_seq;
    int64_t  pending_mode;
    enum pipa_bl_power_mode pending_power;
};

static inline void pipa_bl_tracker_init(struct pipa_bl_transition_tracker *tr) {
    if (!tr) return;
    tr->next_seq      = 0ULL;
    tr->newest_begun  = 0ULL;
    tr->has_pending   = 0;
    tr->pending_seq   = 0ULL;
    tr->pending_mode  = 0;
    tr->pending_power = PIPA_BL_POWER_UNKNOWN;
}

// Begin a new display-mode transition. Returns its monotonic sequence number (>0).
// If an earlier transition was still pending, `out_flush_prev` is set to 1 with its mode so the
// caller completes the superseded transition strictly BEFORE the newer one.
static inline uint64_t pipa_bl_tracker_begin(struct pipa_bl_transition_tracker *tr,
                                             int64_t mode, enum pipa_bl_power_mode power,
                                             int *out_flush_prev, int64_t *out_prev_mode) {
    if (out_flush_prev) *out_flush_prev = 0;
    if (out_prev_mode) *out_prev_mode = 0;
    if (!tr) return 0ULL;
    uint64_t seq = ++tr->next_seq;
    if (tr->has_pending) {
        if (out_flush_prev) *out_flush_prev = 1;
        if (out_prev_mode) *out_prev_mode = tr->pending_mode;
    }
    tr->newest_begun  = seq;
    tr->has_pending   = 1;
    tr->pending_seq   = seq;
    tr->pending_mode  = mode;
    tr->pending_power = power;
    return seq;
}

// Complete a transition when its ramp timer fires. Returns 1 if it is still the active pending
// transition (caller should apply delayed Off if `out_apply_off` == 1 and notify completion),
// or 0 if it was already superseded/completed earlier.
static inline int pipa_bl_tracker_finish(struct pipa_bl_transition_tracker *tr,
                                         uint64_t seq, int *out_apply_off, int64_t *out_mode) {
    if (out_apply_off) *out_apply_off = 0;
    if (out_mode) *out_mode = 0;
    if (!tr || !tr->has_pending || tr->pending_seq != seq) return 0;
    if (out_mode) *out_mode = tr->pending_mode;
    if (out_apply_off) {
        *out_apply_off = (tr->pending_power == PIPA_BL_POWER_OFF && tr->next_seq == seq) ? 1 : 0;
    }
    tr->has_pending = 0;
    tr->pending_seq = 0ULL;
    return 1;
}

#ifdef __cplusplus
}
#endif

#endif // PIPA_USERLAND_BRIGHTNESS_CORE_H
