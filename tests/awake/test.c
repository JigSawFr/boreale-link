// bl_awake: a sleep seen as a late round, and a span measured without it.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>

#include "bl_awake.h"
#include "check.h"

static void test_awake_rounds(void)
{
    BlAwake a;
    bl_awake_init(&a);
    CHECK(bl_awake_tick(&a, 1000, 5000, 10000) == 0);    // the first round: nothing to compare
    CHECK(bl_awake_tick(&a, 6000, 5000, 10000) == 0);
    CHECK(bl_awake_tick(&a, 11050, 5000, 10000) == 0);   // a little late: still awake
    CHECK(bl_awake_tick(&a, 26050, 5000, 10000) == 0);   // exactly period + gap: not a sleep
    CHECK(bl_awake_total(&a) == 0);
}

static void test_sleep_is_the_surplus(void)
{
    BlAwake a;
    bl_awake_init(&a);
    bl_awake_tick(&a, 1000, 5000, 10000);
    CHECK(bl_awake_tick(&a, 1000 + 924171, 5000, 10000) == 924171 - 5000);
    CHECK(bl_awake_total(&a) == 919171);
    CHECK(bl_awake_tick(&a, 1000 + 924171 + 5000, 5000, 10000) == 0);   // awake again
    CHECK(bl_awake_tick(&a, 1000 + 924171 + 5000 + 91481807, 5000, 10000) == 91481807 - 5000);
    CHECK(bl_awake_total(&a) == 919171 + 91476807);
}

static void test_span_without_the_sleep(void)
{
    BlAwake a;
    bl_awake_init(&a);
    bl_awake_tick(&a, 1000, 5000, 10000);
    // A read begins at 2 s, the console sleeps 90 min, the read returns at 5400 s + 2 s + 3 s.
    const uint64_t start = 2000, at_start = bl_awake_total(&a);
    bl_awake_tick(&a, 1000 + 5400000, 5000, 10000);   // seen 5 400 s after the round before
    const uint64_t end = start + 5400000 + 3000;
    CHECK(bl_awake_span(&a, start, end, at_start) == 8000);   // the 3 s of the read and the ticker's 5 s period, not the night
    CHECK(bl_awake_span(&a, start, end, bl_awake_total(&a)) == 5400000 + 3000);   // a read begun after the sleep counts all
}

static void test_span_edges(void)
{
    BlAwake a;
    bl_awake_init(&a);
    CHECK(bl_awake_span(&a, 5000, 5000, 0) == 0);        // empty
    CHECK(bl_awake_span(&a, 6000, 5000, 0) == 0);        // clock set back: never negative
    CHECK(bl_awake_span(&a, 0, 4000, 0) == 4000);        // no sleep: the span itself
    a.slept_ms = 90000;                                   // more slept than the span (late detection): zero
    CHECK(bl_awake_span(&a, 0, 4000, 0) == 0);
    CHECK(bl_awake_span(&a, 0, 4000, 100000) == 4000);   // a start total above the ledger: no sleep
}

static void test_recent_wake(void)
{
    BlAwake a;
    bl_awake_init(&a);
    bl_awake_tick(&a, 1000, 5000, 10000);
    CHECK(!bl_awake_recent(&a, 2000, BL_AWAKE_GRACE_MS));         // never slept
    bl_awake_tick(&a, 6000, 5000, 10000);
    CHECK(!bl_awake_recent(&a, 6000, BL_AWAKE_GRACE_MS));
    CHECK(bl_awake_tick(&a, 6000 + 1588000, 5000, 10000) != 0);   // the console slept 26 min
    CHECK(bl_awake_recent(&a, 6000 + 1588000, BL_AWAKE_GRACE_MS));
    CHECK(bl_awake_recent(&a, 6000 + 1588000 + 119999, BL_AWAKE_GRACE_MS));
    CHECK(!bl_awake_recent(&a, 6000 + 1588000 + 120000, BL_AWAKE_GRACE_MS));   // past the grace
    CHECK(!bl_awake_recent(&a, 1000, BL_AWAKE_GRACE_MS));         // clock set back: not recent
}

static void test_last_gap(void)
{
    BlAwake a;
    bl_awake_init(&a);
    bl_awake_tick(&a, 1000, 5000, 10000);
    bl_awake_tick(&a, 6000, 5000, 10000);
    CHECK(bl_awake_last_gap(&a) == 0);                   // on time
    CHECK(bl_awake_tick(&a, 14000, 5000, 10000) == 0);
    CHECK(bl_awake_last_gap(&a) == 3000);                // late, below the threshold: not a sleep, but seen
    CHECK(bl_awake_tick(&a, 19000, 5000, 10000) == 0);
    CHECK(bl_awake_last_gap(&a) == 0);                   // the gap is the last round's
    CHECK(bl_awake_tick(&a, 19000 + 424000, 5000, 10000) == 419000);
    CHECK(bl_awake_last_gap(&a) == 419000);
}

static void test_unseen_sleep(void)
{
    BlAwake a;
    bl_awake_init(&a);
    // 2026-12-04 08:45: omm blocked 424 618 ms, the threads ran on, no late round.
    CHECK(bl_awake_unseen(&a, 424618, 0, 30000) == 424618);
    CHECK(bl_awake_unseen(&a, 20000, 0, 30000) == 0);             // under the threshold: not said
    // A sleep the ticker saw is not said twice: only what it did not see.
    bl_awake_tick(&a, 1000, 5000, 10000);
    bl_awake_tick(&a, 1000 + 100000, 5000, 10000);                // 95 000 ms slept
    CHECK(bl_awake_unseen(&a, 100000, 0, 30000) == 0);                  // 5 s left: under the threshold
    CHECK(bl_awake_unseen(&a, 400000, 0, 30000) == 305000);
    CHECK(bl_awake_unseen(&a, 100000, bl_awake_total(&a), 30000) == 100000);   // a call begun after the sleep
}

int main(void)
{
    test_awake_rounds();
    test_sleep_is_the_surplus();
    test_span_without_the_sleep();
    test_span_edges();
    test_recent_wake();
    test_last_gap();
    test_unseen_sleep();
    CHECK_DONE("bl_awake");
}
