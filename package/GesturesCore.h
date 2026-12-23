// SPDX-License-Identifier: BSD-2-Clause-Patent
// The geometry of the scripted touches in Gestures.c, for the host test GesturesTests.c.
//
// The panel is 1800 x 2880 pixels; the finger set NativeHidInput reports runs x 0..30480 across the width and y 0..20320 down
// the height (TouchProbe.cpp's units, the orientation the user's own strokes of 2026-10-24 confirmed: a swipe up is a falling
// y). Every point of the script is written in panel pixels and converted here, so the log rows can be read against a
// screenshot.
//
// NativeHidInput marks a contact that starts within 48 of its reference panel's 3048 x 2032 pixels as an edge one
// (kIOHIDDigitizerEventFromEdgeTip, NativeHidInput.cpp edge::kEdgeX/kEdgeY), which is 480 of the finger set's units on
// either axis; SpringBoard's home gesture needs that bit, so the unlock swipe must start inside the band.
#ifndef PIPA_GESTURES_CORE_H
#define PIPA_GESTURES_CORE_H
#include <stdint.h>

#define GESTURE_PANEL_WIDTH 1800
#define GESTURE_PANEL_HEIGHT 2880
#define GESTURE_TOUCH_X_UNITS 30480
#define GESTURE_TOUCH_Y_UNITS 20320
#define GESTURE_EDGE_UNITS 480   // 48 of 3048 x 2032, in the finger set's units

// The unlock swipe: up from the last rows of the panel, where the contact counts as an edge one, to the home screen. The user's
// own unlock strokes ran from y 20200 of 20320 to 15500 in 250 to 360 ms.
#define GESTURE_UNLOCK_X 900
#define GESTURE_UNLOCK_START_Y 2870
#define GESTURE_UNLOCK_END_Y 1300
// The page turns across the middle of the panel, the reach that turned the pages on the tablet (w/5 to w*4/5 at h/2).
#define GESTURE_PAGE_Y 1440
#define GESTURE_PAGE_FROM_X 1440
#define GESTURE_PAGE_TO_X 360
// The tap after them.
#define GESTURE_TAP_X 900
#define GESTURE_TAP_Y 2000
// The App Library's list, scrolled through its middle (script 1).
#define GESTURE_PAGE_X_MIDDLE 900
#define GESTURE_SCROLL_LOW_Y 2200
#define GESTURE_SCROLL_HIGH_Y 1000
// The dock's five icons (script 2), from the frame buffer pictures of 2026-10-25 (fbpic row 34, 40 x 80 pixel cells): icons in columns
// 13-15, 17-19, 21-23, 25-27 and 29-31 at y 2760, the dock platter alone at y 2680, nothing at y 2840. Above the edge band (2812).
#define GESTURE_DOCK_Y 2760
#define GESTURE_DOCK_X1 580
#define GESTURE_DOCK_X2 740
#define GESTURE_DOCK_X3 900
#define GESTURE_DOCK_X4 1060
#define GESTURE_DOCK_X5 1220

static inline int gesture_touch_x(int px) {return px * GESTURE_TOUCH_X_UNITS / GESTURE_PANEL_WIDTH;}
static inline int gesture_touch_y(int py) {return py * GESTURE_TOUCH_Y_UNITS / GESTURE_PANEL_HEIGHT;}
// With the point after it, so the band's inner boundary does not matter.
static inline int gesture_near_x_edge(int x) {return x < GESTURE_EDGE_UNITS || x > GESTURE_TOUCH_X_UNITS - GESTURE_EDGE_UNITS;}
static inline int gesture_near_y_edge(int y) {return y < GESTURE_EDGE_UNITS || y > GESTURE_TOUCH_Y_UNITS - GESTURE_EDGE_UNITS;}
// Point `i` of the `steps + 1` a stroke is sent in; the last one lands exactly on the end, so the release is where the script
// says and not one interpolation short of it.
static inline int gesture_lerp(int from, int to, int i, int steps) {return from + (to - from) * i / steps;}

// ============================================================================
// Pure-C Multi-Touch Gesture Recognizer (2-finger pinch/scroll, 3-finger swipe)
// ============================================================================
#define GESTURE_MT_MAX_POINTS        10u
#define GESTURE_MT_SCROLL_DEADZONE   4
#define GESTURE_MT_PINCH_DEADZONE    8
#define GESTURE_MT_SWIPE3_THRESHOLD  120

enum gesture_mt_kind {
    GESTURE_MT_NONE = 0,
    GESTURE_MT_SCROLL_2F = 1,
    GESTURE_MT_PINCH_2F = 2,
    GESTURE_MT_SWIPE_3F_LEFT = 3,
    GESTURE_MT_SWIPE_3F_RIGHT = 4,
    GESTURE_MT_SWIPE_3F_UP = 5,
    GESTURE_MT_SWIPE_3F_DOWN = 6
};

struct gesture_mt_point {
    int32_t x;
    int32_t y;
};

struct gesture_mt_event {
    enum gesture_mt_kind kind;
    int32_t dx;          // horizontal delta (scroll/swipe)
    int32_t dy;          // vertical delta (scroll/swipe)
    int32_t pinch_delta; // positive = spread (zoom in), negative = pinch (zoom out)
};

struct gesture_mt_recognizer {
    uint8_t active_fingers;
    uint8_t swipe_latched;
    int32_t start_cx;
    int32_t start_cy;
    int32_t prev_cx;
    int32_t prev_cy;
    int32_t prev_span;
    int32_t scroll_rem_x;
    int32_t scroll_rem_y;
};

static inline int32_t gesture_isqrt_u64(uint64_t n) {
    uint64_t x = n;
    uint64_t c = 0u;
    uint64_t d = 1ULL << 62;
    while (d > n) d >>= 2;
    while (d != 0u) {
        if (x >= c + d) {
            x -= c + d;
            c = (c >> 1) + d;
        } else {
            c >>= 1;
        }
        d >>= 2;
    }
    return (int32_t)c;
}

static inline int32_t gesture_point_span(const struct gesture_mt_point *a, const struct gesture_mt_point *b) {
    int64_t dx = (int64_t)a->x - (int64_t)b->x;
    int64_t dy = (int64_t)a->y - (int64_t)b->y;
    return gesture_isqrt_u64((uint64_t)(dx * dx + dy * dy));
}

static inline void gesture_mt_reset(struct gesture_mt_recognizer *rec) {
    if (!rec) return;
    __builtin_memset(rec, 0, sizeof *rec);
}

// Feed a frame of `count` active contacts into the recognizer. Returns 1 when an event is emitted.
static inline int gesture_mt_update(struct gesture_mt_recognizer *rec,
                                    const struct gesture_mt_point *pts,
                                    unsigned count,
                                    struct gesture_mt_event *out) {
    if (!rec || !out) return 0;
    __builtin_memset(out, 0, sizeof *out);
    if (count > GESTURE_MT_MAX_POINTS) count = GESTURE_MT_MAX_POINTS;
    if (!pts || (count != 2u && count != 3u)) {
        gesture_mt_reset(rec);
        return 0;
    }

    int64_t sx = 0, sy = 0;
    for (unsigned i = 0; i < count; ++i) {
        sx += pts[i].x;
        sy += pts[i].y;
    }
    int32_t cx = (int32_t)(sx / (int64_t)count);
    int32_t cy = (int32_t)(sy / (int64_t)count);
    int32_t span = (count == 2u) ? gesture_point_span(&pts[0], &pts[1]) : 0;

    if (rec->active_fingers != (uint8_t)count) {
        rec->active_fingers = (uint8_t)count;
        rec->swipe_latched = 0u;
        rec->start_cx = cx;
        rec->start_cy = cy;
        rec->prev_cx = cx;
        rec->prev_cy = cy;
        rec->prev_span = span;
        rec->scroll_rem_x = 0;
        rec->scroll_rem_y = 0;
        return 0;
    }

    if (count == 2u) {
        int32_t dspan = span - rec->prev_span;
        int32_t dcx = cx - rec->prev_cx;
        int32_t dcy = cy - rec->prev_cy;
        int32_t abs_span = dspan < 0 ? -dspan : dspan;
        int32_t abs_cx = dcx < 0 ? -dcx : dcx;
        int32_t abs_cy = dcy < 0 ? -dcy : dcy;

        rec->prev_cx = cx;
        rec->prev_cy = cy;

        // Prioritize pinch when span change clearly exceeds centroid drift.
        if (abs_span >= GESTURE_MT_PINCH_DEADZONE && abs_span >= abs_cx && abs_span >= abs_cy) {
            rec->prev_span = span;
            out->kind = GESTURE_MT_PINCH_2F;
            out->pinch_delta = dspan;
            return 1;
        }
        rec->prev_span = span;

        rec->scroll_rem_x += dcx;
        rec->scroll_rem_y += dcy;
        int32_t emit_x = 0, emit_y = 0;
        if (rec->scroll_rem_x >= GESTURE_MT_SCROLL_DEADZONE || rec->scroll_rem_x <= -GESTURE_MT_SCROLL_DEADZONE) {
            emit_x = rec->scroll_rem_x;
            rec->scroll_rem_x = 0;
        }
        if (rec->scroll_rem_y >= GESTURE_MT_SCROLL_DEADZONE || rec->scroll_rem_y <= -GESTURE_MT_SCROLL_DEADZONE) {
            emit_y = rec->scroll_rem_y;
            rec->scroll_rem_y = 0;
        }
        if (emit_x != 0 || emit_y != 0) {
            out->kind = GESTURE_MT_SCROLL_2F;
            out->dx = emit_x;
            out->dy = emit_y;
            return 1;
        }
        return 0;
    }

    // 3-finger swipe (one-shot latch per gesture hold)
    rec->prev_cx = cx;
    rec->prev_cy = cy;
    if (rec->swipe_latched) return 0;

    int32_t tdx = cx - rec->start_cx;
    int32_t tdy = cy - rec->start_cy;
    int32_t abs_x = tdx < 0 ? -tdx : tdx;
    int32_t abs_y = tdy < 0 ? -tdy : tdy;
    if (abs_x < GESTURE_MT_SWIPE3_THRESHOLD && abs_y < GESTURE_MT_SWIPE3_THRESHOLD) return 0;

    rec->swipe_latched = 1u;
    out->dx = tdx;
    out->dy = tdy;
    if (abs_x >= abs_y) {
        out->kind = (tdx < 0) ? GESTURE_MT_SWIPE_3F_LEFT : GESTURE_MT_SWIPE_3F_RIGHT;
    } else {
        out->kind = (tdy < 0) ? GESTURE_MT_SWIPE_3F_UP : GESTURE_MT_SWIPE_3F_DOWN;
    }
    return 1;
}

#endif
