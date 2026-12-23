// Host test for GesturesCore.h. cc -std=c11 -Wall -Wextra -Werror package/GesturesTests.c && ./a.out
#include "GesturesCore.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(c) do{if(!(c)){printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c);exit(1);}}while(0)

int main(void) {
    // The corners of the panel in the finger set's units, and the middle of it (15240 of 30480, 10160 of 20320).
    CHECK(gesture_touch_x(0) == 0 && gesture_touch_y(0) == 0);
    CHECK(gesture_touch_x(GESTURE_PANEL_WIDTH - 1) < GESTURE_TOUCH_X_UNITS && gesture_touch_x(GESTURE_PANEL_WIDTH - 1) > 30400);
    CHECK(gesture_touch_y(GESTURE_PANEL_HEIGHT - 1) < GESTURE_TOUCH_Y_UNITS && gesture_touch_y(GESTURE_PANEL_HEIGHT - 1) > 20250);
    CHECK(gesture_touch_x(900) == 15240 && gesture_touch_y(1440) == 10160);

    // The unlock swipe starts inside NativeHidInput's edge band on y (or SpringBoard has no home gesture) and ends well inside
    // the panel; the page turns and the tap are ordinary contacts, not edge ones.
    const int unlockStart = gesture_touch_y(GESTURE_UNLOCK_START_Y), unlockEnd = gesture_touch_y(GESTURE_UNLOCK_END_Y);
    CHECK(gesture_near_y_edge(unlockStart) && !gesture_near_x_edge(gesture_touch_x(GESTURE_UNLOCK_X)));
    CHECK(unlockStart > unlockEnd + 3000);   // about half the panel travelled upward
    CHECK(!gesture_near_y_edge(unlockEnd) && !gesture_near_x_edge(gesture_touch_x(GESTURE_UNLOCK_X)));
    CHECK(!gesture_near_y_edge(gesture_touch_y(GESTURE_PAGE_Y)));
    CHECK(!gesture_near_x_edge(gesture_touch_x(GESTURE_PAGE_FROM_X)) && !gesture_near_x_edge(gesture_touch_x(GESTURE_PAGE_TO_X)));
    CHECK(!gesture_near_y_edge(gesture_touch_y(GESTURE_TAP_Y)));
    CHECK(gesture_touch_x(GESTURE_PAGE_FROM_X) > gesture_touch_x(GESTURE_PAGE_TO_X));   // right to left: the next page

    // A stroke's end points are exact, and its middle is between them.
    CHECK(gesture_lerp(GESTURE_UNLOCK_START_Y, GESTURE_UNLOCK_END_Y, 0, 30) == GESTURE_UNLOCK_START_Y);
    CHECK(gesture_lerp(GESTURE_UNLOCK_START_Y, GESTURE_UNLOCK_END_Y, 30, 30) == GESTURE_UNLOCK_END_Y);
    CHECK(gesture_lerp(GESTURE_PAGE_FROM_X, GESTURE_PAGE_TO_X, 30, 30) == GESTURE_PAGE_TO_X);
    const int middle = gesture_lerp(GESTURE_PAGE_FROM_X, GESTURE_PAGE_TO_X, 15, 30);
    CHECK(middle > GESTURE_PAGE_TO_X && middle < GESTURE_PAGE_FROM_X && middle == 900);
    // Every point stays inside the finger set's range, at every step count a stroke may use.
    for (int steps = 1; steps <= 60; ++steps) {
        for (int i = 0; i <= steps; ++i) {
            const int x = gesture_touch_x(gesture_lerp(GESTURE_PAGE_FROM_X, GESTURE_PAGE_TO_X, i, steps));
            const int y = gesture_touch_y(gesture_lerp(GESTURE_UNLOCK_START_Y, GESTURE_UNLOCK_END_Y, i, steps));
            CHECK(x >= 0 && x < GESTURE_TOUCH_X_UNITS && y >= 0 && y < GESTURE_TOUCH_Y_UNITS);
        }
    }
    // Multi-touch gesture recognizer: 2-finger scroll, 2-finger pinch, 3-finger swipe.
    {
        struct gesture_mt_recognizer rec;
        struct gesture_mt_event ev;
        gesture_mt_reset(&rec);

        // 2-finger scroll (parallel movement keeps span constant).
        struct gesture_mt_point p2a[2] = {{100, 100}, {200, 100}};
        struct gesture_mt_point p2b[2] = {{100, 140}, {200, 140}};
        CHECK(gesture_mt_update(&rec, p2a, 2u, &ev) == 0);
        CHECK(gesture_mt_update(&rec, p2b, 2u, &ev) == 1 && ev.kind == GESTURE_MT_SCROLL_2F && ev.dy == 40 && ev.dx == 0);

        // 2-finger pinch spread (zoom in).
        struct gesture_mt_point p2c[2] = {{70, 140}, {230, 140}}; // span 100 -> 160 (+60)
        CHECK(gesture_mt_update(&rec, p2c, 2u, &ev) == 1 && ev.kind == GESTURE_MT_PINCH_2F && ev.pinch_delta == 60);

        // 2-finger pinch close (zoom out).
        struct gesture_mt_point p2d[2] = {{90, 140}, {210, 140}}; // span 160 -> 120 (-40)
        CHECK(gesture_mt_update(&rec, p2d, 2u, &ev) == 1 && ev.kind == GESTURE_MT_PINCH_2F && ev.pinch_delta == -40);

        // 3-finger swipe left (latched once per hold).
        struct gesture_mt_point p3a[3] = {{500, 500}, {550, 500}, {600, 500}};
        struct gesture_mt_point p3b[3] = {{350, 500}, {400, 500}, {450, 500}};
        struct gesture_mt_point p3c[3] = {{250, 500}, {300, 500}, {350, 500}};
        CHECK(gesture_mt_update(&rec, p3a, 3u, &ev) == 0);
        CHECK(gesture_mt_update(&rec, p3b, 3u, &ev) == 1 && ev.kind == GESTURE_MT_SWIPE_3F_LEFT && ev.dx == -150);
        CHECK(gesture_mt_update(&rec, p3c, 3u, &ev) == 0); // latched until lift/reset

        // Reset via lift, then 3-finger swipe up.
        CHECK(gesture_mt_update(&rec, NULL, 0u, &ev) == 0);
        struct gesture_mt_point p3u1[3] = {{500, 600}, {550, 600}, {600, 600}};
        struct gesture_mt_point p3u2[3] = {{500, 440}, {550, 440}, {600, 440}};
        CHECK(gesture_mt_update(&rec, p3u1, 3u, &ev) == 0);
        CHECK(gesture_mt_update(&rec, p3u2, 3u, &ev) == 1 && ev.kind == GESTURE_MT_SWIPE_3F_UP && ev.dy == -160);
    }
    puts("PASS: pipa scripted touches (geometry, edge band, stroke points, 2F pinch/scroll, 3F swipe)");
    return 0;
}
