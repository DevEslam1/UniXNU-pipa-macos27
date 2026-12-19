// Host test for TouchScrollCore.h. cc -std=c11 -Wall -Wextra -Werror TouchScrollTests.c && ./a.out
#include "TouchScrollCore.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(c) do{if(!(c)){printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c);exit(1);}}while(0)
static struct ts_out touch(struct ts_core *s, int down, int x, int y) { struct ts_out o = {0}; ts_touch(s, down, x, y, &o); return o; }
static struct ts_out tick(struct ts_core *s) { struct ts_out o = {0}; ts_tick(s, &o); return o; }

int main(void) {
    struct ts_core s = {.scale = 100};
    CHECK(ts_px(30480) == 900 * 256 && ts_py(20320) == 1440 * 256);

    // Tap: nothing pressed until the finger lifts, then press and release.
    struct ts_out o = touch(&s, 1, 1000, 1000);
    CHECK(o.move && !o.press && ts_active(&s));
    tick(&s);
    o = touch(&s, 0, 0, 0);
    CHECK(o.move && o.press && !o.release);
    o = tick(&s); CHECK(!o.release);
    o = tick(&s); CHECK(o.release && !ts_active(&s));

    // A second tap before the first one's release still gives two clicks.
    touch(&s, 1, 1000, 1000); touch(&s, 0, 0, 0);
    o = touch(&s, 1, 1000, 1000); CHECK(o.release);
    o = touch(&s, 0, 0, 0); CHECK(o.press);
    tick(&s); tick(&s); CHECK(!ts_active(&s));

    // Hold, then drag: one press, no scrolling, release on lift.
    touch(&s, 1, 1000, 1000);
    for (int i = 1; i < TS_HOLD_TICKS; ++i) CHECK(!tick(&s).press);
    CHECK(tick(&s).press && s.state == TS_DRAG && !ts_active(&s));
    o = touch(&s, 1, 9000, 9000); CHECK(!o.press && s.state == TS_DRAG);
    o = touch(&s, 0, 0, 0); CHECK(o.release && !ts_active(&s));

    // Swipe up: no button at all, positive wheel, then a fling that ends by itself.
    touch(&s, 1, 15000, 15000);
    int wheel = 0;
    for (int i = 1; i <= 20; ++i) {
        o = touch(&s, 1, 15000, 15000 - i * 200); CHECK(!o.press);
        o = tick(&s); CHECK(!o.press && !o.pan && o.wheel >= 0); wheel += o.wheel;
    }
    CHECK(wheel > 0);
    o = touch(&s, 0, 0, 0); CHECK(!o.press && !o.release && ts_active(&s));
    int n = 0, last = 1 << 30;
    while (ts_active(&s)) { o = tick(&s); CHECK(!o.press && !o.release && o.wheel >= 0 && o.wheel <= last + 1); last = o.wheel ? o.wheel : last; CHECK(++n < 300); }
    CHECK(n > 10);

    // Touching during a fling stops it and does not click.
    touch(&s, 1, 15000, 5000);
    for (int i = 1; i <= 10; ++i) { touch(&s, 1, 15000, 5000 + i * 300); CHECK(tick(&s).wheel <= 0); }
    touch(&s, 0, 0, 0); CHECK(ts_active(&s));
    touch(&s, 1, 15000, 15000);
    CHECK(tick(&s).wheel == 0);
    o = touch(&s, 0, 0, 0); CHECK(!o.press && !ts_active(&s));

    // Resting before lifting: no fling. Sideways: pan only.
    touch(&s, 1, 5000, 9000);
    for (int i = 1; i <= 10; ++i) { touch(&s, 1, 5000 + i * 500, 9000); o = tick(&s); CHECK(!o.wheel && o.pan >= 0); }
    for (int i = 0; i < 6; ++i) tick(&s);
    touch(&s, 0, 0, 0); CHECK(!ts_active(&s));

    // Slow movement is not lost, and extremes stay inside the report's range.
    int rest = 0, sum = 0;
    for (int i = 0; i < 100; ++i) sum += ts_counts(50, &rest);
    CHECK(sum >= 15 && sum <= 20);
    rest = 0; CHECK(ts_counts(-2000000000 / 4, &rest) >= -TS_WHEEL_MAX);

    // Fast short flick that lifts before any 16 ms tick fires: flushes scroll and starts a fling.
    s = (struct ts_core){.scale = 100};
    touch(&s, 1, 15000, 15000);
    touch(&s, 1, 15000, 14500);     // crosses TS_SLOP -> TS_SCROLL
    touch(&s, 1, 15000, 13000);     // moves further before first tick
    o = touch(&s, 0, 0, 0);
    CHECK(!o.press && !o.release && o.wheel > 0 && o.pan == 0 && ts_active(&s));
    int fling_wheel = 0;
    while (ts_active(&s)) { o = tick(&s); CHECK(o.wheel >= 0 && o.pan == 0); fling_wheel += o.wheel; }
    CHECK(fling_wheel > 0);

    // Vertical swipe with minor horizontal finger wobble (< 4 pt): pan is suppressed, wheel stays smooth.
    s = (struct ts_core){.scale = 100};
    touch(&s, 1, 15000, 15000);
    wheel = 0;
    for (int i = 1; i <= 15; ++i) {
        int wobble = (i & 1) ? 40 : -40;   // ~1.2 pt sideways jitter
        touch(&s, 1, 15000 + wobble, 15000 - i * 300);
        o = tick(&s);
        CHECK(!o.press && o.pan == 0 && o.wheel >= 0);
        wheel += o.wheel;
    }
    CHECK(wheel > 0);
    o = touch(&s, 0, 0, 0);
    CHECK(o.pan == 0 && ts_active(&s));
    while (ts_active(&s)) { o = tick(&s); CHECK(o.pan == 0 && o.wheel >= 0); }

    // Genuine diagonal swipe (both axes large): both wheel and pan are emitted.
    s = (struct ts_core){.scale = 100};
    touch(&s, 1, 10000, 10000);
    int diag_w = 0, diag_p = 0;
    for (int i = 1; i <= 10; ++i) {
        touch(&s, 1, 10000 + i * 400, 10000 - i * 300);
        o = tick(&s);
        diag_w += o.wheel;
        diag_p += o.pan;
    }
    CHECK(diag_w > 0 && diag_p > 0);
    touch(&s, 0, 0, 0);
    puts("TouchScroll: PASS");
    return 0;
}
