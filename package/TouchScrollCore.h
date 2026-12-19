// SPDX-License-Identifier: BSD-2-Clause-Patent
// One finger on the Mac pointer device: a swipe scrolls, a tap clicks, and holding still for 300 ms presses the button so the
// finger can drag. Pure logic without clocks or allocation; PipaMacHidInput.cpp feeds it contacts and 16 ms ticks and turns the
// results into HID reports. Host test: cc -std=c11 -Wall -Wextra -Werror TouchScrollTests.c && ./a.out
//
// Finger units are TouchProbe.cpp's: x 0..30480 over the 1800-pixel width, y 0..20320 over the 2880-pixel height. Distances
// here are 1/256 screen point, one point being two pixels (the 900 x 1440 desktop the owner uses).
#ifndef TOUCH_SCROLL_CORE_H
#define TOUCH_SCROLL_CORE_H
#include <stdint.h>

#define TS_TICK_MS 16
#define TS_HOLD_TICKS 19        // 304 ms without moving: press the button
#define TS_SLOP (8 * 256)       // the finger may wander 8 points before it counts as a swipe
#define TS_WHEEL_MAX 2000       // the report descriptor's logical range
#define TS_FLING_MIN (2 * 256)  // slowest release that keeps scrolling, per tick
#define TS_FLING_MAX (120 * 256)
#define TS_STILL_TICKS 3        // a finger that rested this long before lifting does not fling
#define TS_AXIS_JITTER (4 * 256) // minor cross-axis wobble suppressed during a dominant-axis swipe

enum ts_state { TS_IDLE, TS_PENDING, TS_SCROLL, TS_DRAG, TS_DEAD };

struct ts_run { int dir, n; };   // wheel events sent in one direction so far

struct ts_core {
    enum ts_state state;
    int x0, y0, x, y;           // where the finger landed / is, finger units
    int sx, sy;                 // the part already turned into scrolling
    unsigned ticks, still;
    int vx, vy;                 // smoothed speed, 1/256 point per tick
    int rx, ry;                 // distance not yet expressible as a wheel count
    unsigned click_ticks;       // a tap's button is down; release it when this reaches zero
    struct ts_run hrun, vrun;
    int scale;                  // percent, 100 = the content follows the finger
};

struct ts_out { int press, release, move, wheel, pan; };

static inline int ts_abs(int v) { return v < 0 ? -v : v; }
static inline int ts_px(int units) { return (int)((int64_t)units * 1800 * 128 / 30480); }   // x units -> 1/256 point
static inline int ts_py(int units) { return (int)((int64_t)units * 2880 * 128 / 20320); }

// macOS puts every wheel event through its mouse acceleration curve. This is that curve's inverse for a device declaring 400
// counts per inch, at the default scroll speed and one report per 16 ms: {points moved (1/256), wheel counts}. Computed by running
// Apple's IOHIDFamily 777ccd9 IOHIDScrollAccelerator and its default table on the host (EXPERIMENTS.md, perf27).
static const int kTsCurve[][2] = {
#include "TouchScrollCurve.inc"
};

// The curve also averages over the last nine events, so the first ones after a pause or a change of direction come out far too
// small. Percentages for events 1..8 of a run, chosen with the same host simulation.
static const int kTsStart[] = {300, 560, 250, 150, 115, 105, 100, 100};

static inline int ts_boost(int counts, struct ts_run *r) {
    if (!counts) return 0;
    const int dir = counts < 0 ? -1 : 1;
    if (dir != r->dir) { r->dir = dir; r->n = 0; }
    if (r->n < (int)(sizeof kTsStart / sizeof kTsStart[0])) counts = counts * kTsStart[r->n++] / 100;
    return counts > TS_WHEEL_MAX ? TS_WHEEL_MAX : counts < -TS_WHEEL_MAX ? -TS_WHEEL_MAX : counts;
}

static inline int ts_counts(int dist, int *rest) {
    const int total = dist + *rest, mag = ts_abs(total), n = (int)(sizeof kTsCurve / sizeof kTsCurve[0]);
    if (mag < kTsCurve[0][0]) { *rest = total; return 0; }
    int c = kTsCurve[n - 1][1];
    for (int i = 1; i < n; ++i) {
        if (mag >= kTsCurve[i][0]) continue;
        const int x0 = kTsCurve[i - 1][0], x1 = kTsCurve[i][0], y0 = kTsCurve[i - 1][1], y1 = kTsCurve[i][1];
        c = y0 + ((mag - x0) * (y1 - y0) + (x1 - x0) / 2) / (x1 - x0);
        break;
    }
    if (c > TS_WHEEL_MAX) c = TS_WHEEL_MAX;
    *rest = 0;
    return total < 0 ? -c : c;
}

static inline void ts_suppress_wobble(int *dx, int *dy, int *rx, int *ry) {
    const int adx = ts_abs(*dx), ady = ts_abs(*dy);
    if (ady >= 2 * adx && adx < TS_AXIS_JITTER) { *dx = 0; *rx = 0; }
    else if (adx >= 2 * ady && ady < TS_AXIS_JITTER) { *dy = 0; *ry = 0; }
}

static inline void ts_touch(struct ts_core *s, int down, int x, int y, struct ts_out *o) {
    if (!down) {
        if (s->state == TS_PENDING) { o->move = 1; o->press = 1; s->click_ticks = 2; }   // a tap, at the place it landed
        if (s->state == TS_DRAG) o->release = 1;
        if (s->state == TS_SCROLL) {
            // Flush movement since the last 16 ms tick so fast short flicks are not dropped on lift.
            int dx = ts_px(s->x - s->sx), dy = ts_py(s->y - s->sy);
            s->sx = s->x;
            s->sy = s->y;
            if (dx || dy) {
                ts_suppress_wobble(&dx, &dy, &s->rx, &s->ry);
                if (dx || dy) {
                    s->still = 0;
                    s->vx = s->vx ? (s->vx + dx) / 2 : dx;
                    s->vy = s->vy ? (s->vy + dy) / 2 : dy;
                    o->pan = ts_boost(ts_counts(dx * s->scale / 100, &s->rx), &s->hrun);
                    o->wheel = -ts_boost(ts_counts(dy * s->scale / 100, &s->ry), &s->vrun);
                }
            }
            if (s->still >= TS_STILL_TICKS || (ts_abs(s->vx) < TS_FLING_MIN && ts_abs(s->vy) < TS_FLING_MIN)) {
                s->vx = s->vy = 0;
            } else if (ts_abs(s->vy) >= 4 * ts_abs(s->vx)) {
                s->vx = 0;
            } else if (ts_abs(s->vx) >= 4 * ts_abs(s->vy)) {
                s->vy = 0;
            }
        }
        s->state = TS_IDLE;
        return;
    }
    if (s->state == TS_IDLE) {
        const int flinging = s->vx || s->vy;
        if (s->click_ticks) { o->release = 1; s->click_ticks = 0; }
        s->vx = s->vy = s->rx = s->ry = 0;
        s->hrun.dir = s->vrun.dir = 0;
        s->x0 = s->x = s->sx = x;
        s->y0 = s->y = s->sy = y;
        s->ticks = s->still = 0;
        s->state = flinging ? TS_SCROLL : TS_PENDING;   // a touch that stops a fling is not a click
        o->move = 1;
        return;
    }
    s->x = x;
    s->y = y;
    if (s->state == TS_PENDING && (ts_abs(ts_px(x - s->x0)) > TS_SLOP || ts_abs(ts_py(y - s->y0)) > TS_SLOP)) {
        s->state = TS_SCROLL;
        s->sx = x;      // start from here, so the content does not jump by the slop
        s->sy = y;
    }
}

// Every 16 ms while ts_active(). Finger right or down scrolls the content right or down (macOS "natural" scrolling, its default).
static inline void ts_tick(struct ts_core *s, struct ts_out *o) {
    if (s->click_ticks && !--s->click_ticks) o->release = 1;
    if (s->state == TS_PENDING && ++s->ticks >= TS_HOLD_TICKS) { s->state = TS_DRAG; o->press = 1; }
    int dx = 0, dy = 0;
    if (s->state == TS_SCROLL) {
        dx = ts_px(s->x - s->sx);
        dy = ts_py(s->y - s->sy);
        s->sx = s->x;
        s->sy = s->y;
        ts_suppress_wobble(&dx, &dy, &s->rx, &s->ry);
        s->still = dx || dy ? 0 : s->still + 1;
        s->vx = (s->vx + dx) / 2;
        s->vy = (s->vy + dy) / 2;
    } else if (s->state == TS_IDLE && (s->vx || s->vy)) {
        s->vx = s->vx > TS_FLING_MAX ? TS_FLING_MAX : s->vx < -TS_FLING_MAX ? -TS_FLING_MAX : s->vx;
        s->vy = s->vy > TS_FLING_MAX ? TS_FLING_MAX : s->vy < -TS_FLING_MAX ? -TS_FLING_MAX : s->vy;
        dx = s->vx;
        dy = s->vy;
        s->vx = s->vx * 31 / 32;
        s->vy = s->vy * 31 / 32;
        if (ts_abs(s->vx) < 128 && ts_abs(s->vy) < 128) s->vx = s->vy = 0;
    }
    o->pan = ts_boost(ts_counts(dx * s->scale / 100, &s->rx), &s->hrun);
    o->wheel = -ts_boost(ts_counts(dy * s->scale / 100, &s->ry), &s->vrun);
}

static inline int ts_active(const struct ts_core *s) {
    return s->state == TS_PENDING || s->state == TS_SCROLL || s->click_ticks || (s->state == TS_IDLE && (s->vx || s->vy));
}
#endif
