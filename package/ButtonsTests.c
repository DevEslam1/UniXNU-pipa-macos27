// Host test for ButtonsCore.h. cc -std=c11 -Wall -Wextra -Werror package/ButtonsTests.c && ./a.out
#include "ButtonsCore.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(c) do{if(!(c)){printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c);exit(1);}}while(0)

int main(void) {
    // Released: PON bits clear, GPIO6 high (pull-up).
    CHECK(buttons_mask(0, 1) == 0);
    CHECK(buttons_mask(BTN_PON_KPDPWR, 1) == BTN_POWER);
    CHECK(buttons_mask(BTN_PON_RESIN, 1) == BTN_VOLUME_DOWN);
    CHECK(buttons_mask(0, 0) == BTN_VOLUME_UP);
    CHECK(buttons_mask(BTN_PON_KPDPWR | BTN_PON_RESIN, 0) == (BTN_POWER | BTN_VOLUME_UP | BTN_VOLUME_DOWN));
    // Other PON status bits (bark, PMIC watchdog) and other GPIO bits are ignored.
    CHECK(buttons_mask(0xfc, 0xfe) == BTN_VOLUME_UP);
    // Inside NativeHidInput's 0xe.
    CHECK(((BTN_POWER | BTN_VOLUME_UP | BTN_VOLUME_DOWN) & ~0xeu) == 0);

    struct buttons_debounce d = {0, 0, 0};
    CHECK(!buttons_debounce_step(&d, 0, 2) && !buttons_debounce_step(&d, 0, 2) && d.stable == 0);
    // A single-sample glitch does not count.
    CHECK(!buttons_debounce_step(&d, BTN_VOLUME_UP, 2) && !buttons_debounce_step(&d, 0, 2) && d.stable == 0);
    // Two samples in a row do, once.
    CHECK(!buttons_debounce_step(&d, BTN_POWER, 2));
    CHECK(buttons_debounce_step(&d, BTN_POWER, 2) && d.stable == BTN_POWER);
    CHECK(!buttons_debounce_step(&d, BTN_POWER, 2));
    // Release.
    CHECK(!buttons_debounce_step(&d, 0, 2) && buttons_debounce_step(&d, 0, 2) && d.stable == 0);
    // Adaptive polling interval: 40 ms when released & stable, 10 ms during press/debounce/powerAt.
    CHECK(buttons_poll_interval_ms(&d, 0) == BTN_POLL_IDLE_MS);
    CHECK(buttons_poll_interval_ms(&d, 1) == BTN_POLL_ACTIVE_MS);
    CHECK(!buttons_debounce_step(&d, BTN_VOLUME_UP, 2));
    CHECK(buttons_poll_interval_ms(&d, 0) == BTN_POLL_ACTIVE_MS);
    CHECK(buttons_debounce_step(&d, BTN_VOLUME_UP, 2));
    CHECK(buttons_poll_interval_ms(&d, 0) == BTN_POLL_ACTIVE_MS);
    CHECK(!buttons_debounce_step(&d, 0, 2) && buttons_debounce_step(&d, 0, 2));
    CHECK(buttons_poll_interval_ms(&d, 0) == BTN_POLL_IDLE_MS);

    // Default-ON (0 bytes in kernel_args) with explicit pipa-buttons=0 kill-switch; pipa-buttons=1 remains compatible.
    CHECK(buttons_default_enabled(0, 0u) == 1);
    CHECK(buttons_default_enabled(1, 0u) == 0);
    CHECK(buttons_default_enabled(1, 1u) == 1);

    // IRQ-attached idle backoff reduces idle wakeups from 40 ms (25 Hz) to 250 ms (4 Hz).
    CHECK(buttons_poll_interval_ms_ex(&d, 0, 1) == BTN_POLL_IRQ_IDLE_MS);
    CHECK(buttons_poll_interval_ms_ex(&d, 1, 1) == BTN_POLL_ACTIVE_MS);

    // Event classification: press, release, long-press (once per hold >= 700 ms), Power+VolDown combo.
    struct btn_classifier cls = {0, 0, 0, 0};
    CHECK(buttons_classify_event(&cls, 0u, 40u) == BTN_EVT_NONE);
    CHECK(buttons_classify_event(&cls, BTN_POWER, 10u) == BTN_EVT_PRESS && cls.wake_pending == 1u);
    CHECK(buttons_classify_event(&cls, BTN_POWER, 690u) == BTN_EVT_NONE);
    CHECK(buttons_classify_event(&cls, BTN_POWER, 10u) == BTN_EVT_LONG_PRESS);
    CHECK(buttons_classify_event(&cls, BTN_POWER, 100u) == BTN_EVT_NONE); // fired once
    CHECK(buttons_classify_event(&cls, 0u, 10u) == BTN_EVT_RELEASE && cls.wake_pending == 0u);
    CHECK(buttons_classify_event(&cls, BTN_POWER | BTN_VOLUME_DOWN, 10u) == BTN_EVT_COMBO_RESET);
    CHECK(buttons_classify_event(&cls, 0u, 10u) == BTN_EVT_RELEASE);

    puts("PASS: pipa buttons (default-ON/kill-switch, decoding, debounce, event classify, IRQ backoff)");
    return 0;
}
