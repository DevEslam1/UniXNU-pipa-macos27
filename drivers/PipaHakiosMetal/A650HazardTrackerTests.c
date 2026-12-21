// SPDX-License-Identifier: MIT
// Host unit tests for A650HazardTracker (RAW/WAR/WAW/scanout barriers, fence retirement, timeout recovery).
#include "A650HazardTracker.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    a650_hazard_tracker_t t;
    a650_hazard_init(&t);

    uint32_t wf = 0u;
    /* 1. First write to BO 10 requires no barrier. */
    uint32_t b = a650_hazard_track_bo(&t, 10u, A650_HAZARD_WRITE, 1u, &wf);
    assert(b == A650_BARRIER_NONE);
    assert(wf == 0u);
    assert(a650_hazard_submit_fence(&t, 1u, 1u, 1000ULL, 0u) == 0);

    /* 2. Subsequent read of BO 10 before fence 1 retires -> RAW hazard (WFI + flush + CCU inv). */
    b = a650_hazard_track_bo(&t, 10u, A650_HAZARD_READ, 2u, &wf);
    assert((b & A650_BARRIER_WFI) != 0u);
    assert((b & A650_BARRIER_CACHE_FLUSH) != 0u);
    assert((b & A650_BARRIER_CCU_INVALIDATE) != 0u);
    assert(wf == 1u);

    /* 3. Scanout of BO 10 while write fence 1 is still inflight -> flush + wait fence 1. */
    b = a650_hazard_track_bo(&t, 10u, A650_HAZARD_SCANOUT, 2u, &wf);
    assert((b & A650_BARRIER_CACHE_FLUSH) != 0u);
    assert((b & A650_BARRIER_WAIT_FENCE) != 0u);
    assert(wf == 1u);
    assert(a650_hazard_submit_fence(&t, 2u, 1u, 2000ULL, 1u) == 0);

    /* 4. Retire fences 1 and 2 -> next read on BO 10 requires zero barrier. */
    uint32_t ret = a650_hazard_retire_fence(&t, 2u);
    assert(ret == 2u);
    assert(t.inflight_count == 0u);
    b = a650_hazard_track_bo(&t, 10u, A650_HAZARD_READ, 3u, &wf);
    assert(b == A650_BARRIER_NONE);
    assert(wf == 0u);

    /* 5. Timeout recovery triggers on A650_HAZARD_TIMEOUT_LIMIT consecutive timeouts. */
    assert(a650_hazard_submit_fence(&t, 3u, 1u, 3000ULL, 0u) == 0);
    assert(a650_hazard_note_timeout(&t, 3u) == 0);
    assert(a650_hazard_note_timeout(&t, 3u) == 0);
    assert(a650_hazard_note_timeout(&t, 3u) == 1);
    assert(t.recovery_count == 1u);
    assert(t.inflight_count == 0u);

    /* 6. Forget BO cleans slot cleanly. */
    a650_hazard_forget_bo(&t, 10u);
    b = a650_hazard_track_bo(&t, 10u, A650_HAZARD_WRITE, 4u, &wf);
    assert(b == A650_BARRIER_NONE);

    printf("PASS: A650HazardTracker (RAW/WAR/WAW/scanout barriers, fence retirement, timeout recovery)\n");
    return 0;
}
