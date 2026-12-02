// sync_breaks: the eye-care pauses, the same rule as PlayGuard's break_logic:
// the alarm is min(E, t0 + I), a pause is the play time standing still for P
// minutes, playing on past the alarm starts a block there, a new day starts
// again, and when the alarm reaches the day's limit there is no rule.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <string.h>

#include "check.h"
#include "sync_breaks.h"

static const SyncBreaks B = { true, 30, 5 };

static void test_valid(void)
{
    SyncBreaks b = { true, 30, 5 };
    CHECK(sync_breaks_valid(&b));
    b = (SyncBreaks){ true, 2, 1 };
    CHECK(sync_breaks_valid(&b));
    b = (SyncBreaks){ true, 240, 60 };
    CHECK(sync_breaks_valid(&b));
    b = (SyncBreaks){ true, 1, 1 };
    CHECK(!sync_breaks_valid(&b));
    b = (SyncBreaks){ true, 241, 5 };
    CHECK(!sync_breaks_valid(&b));
    b = (SyncBreaks){ true, 30, 0 };
    CHECK(!sync_breaks_valid(&b));
    b = (SyncBreaks){ true, 30, 61 };
    CHECK(!sync_breaks_valid(&b));
    b = (SyncBreaks){ true, 10, 10 };   // the pause is shorter than the interval
    CHECK(!sync_breaks_valid(&b));
}

static void test_first_reading_and_alarm(void)
{
    SyncBreaksState st;
    sync_breaks_reset(&st);
    SyncBreaksStep s = sync_breaks_step(&st, &B, 1440, 600, 1000);
    CHECK(s.event == SyncBreaksEvent_None && s.rule && s.alarm_s == 2400 && s.limit_min == 40);
    // Rounded up to whole minutes.
    sync_breaks_reset(&st);
    s = sync_breaks_step(&st, &B, 1440, 601, 1000);
    CHECK(s.alarm_s == 2401 && s.limit_min == 41);
    // The day's limit is nearer than the block's end: no rule.
    sync_breaks_reset(&st);
    s = sync_breaks_step(&st, &B, 20, 0, 1000);
    CHECK(!s.rule && s.alarm_s == 1200);
    sync_breaks_reset(&st);
    s = sync_breaks_step(&st, &B, 30, 0, 1000);   // equal: the day's limit itself
    CHECK(!s.rule);
}

static void test_pause_starts_a_block(void)
{
    SyncBreaksState st;
    sync_breaks_reset(&st);
    sync_breaks_step(&st, &B, 1440, 600, 1000);
    SyncBreaksStep s = sync_breaks_step(&st, &B, 1440, 1200, 1600);   // played on
    CHECK(s.event == SyncBreaksEvent_None && s.alarm_s == 2400);
    s = sync_breaks_step(&st, &B, 1440, 1200, 1900);   // 300 s without play: the pause
    CHECK(s.event == SyncBreaksEvent_Paused && s.alarm_s == 1200 + 1800);
    s = sync_breaks_step(&st, &B, 1440, 1200, 2500);   // still idle: counted once
    CHECK(s.event == SyncBreaksEvent_None && s.alarm_s == 3000);
}

static void test_short_idleness_is_no_pause(void)
{
    SyncBreaksState st;
    sync_breaks_reset(&st);
    sync_breaks_step(&st, &B, 1440, 600, 1000);
    sync_breaks_step(&st, &B, 1440, 1200, 1600);
    SyncBreaksStep s = sync_breaks_step(&st, &B, 1440, 1200, 1800);   // 200 s: too short
    CHECK(s.event == SyncBreaksEvent_None && s.alarm_s == 2400);
    s = sync_breaks_step(&st, &B, 1440, 1260, 1860);   // played again: the count starts over
    s = sync_breaks_step(&st, &B, 1440, 1260, 2100);   // 240 s
    CHECK(s.event == SyncBreaksEvent_None && s.alarm_s == 2400);
}

static void test_idle_across_sleep(void)
{
    // The agent is not reading while the console sleeps: the next reading
    // finds the play time where it was and the clock far on.
    SyncBreaksState st;
    sync_breaks_reset(&st);
    sync_breaks_step(&st, &B, 1440, 0, 1000);
    sync_breaks_step(&st, &B, 1440, 900, 1900);
    const SyncBreaksStep s = sync_breaks_step(&st, &B, 1440, 900, 1900 + 3600);
    CHECK(s.event == SyncBreaksEvent_Paused && s.alarm_s == 900 + 1800);
}

static void test_nothing_played_is_no_pause(void)
{
    SyncBreaksState st;
    sync_breaks_reset(&st);
    sync_breaks_step(&st, &B, 1440, 0, 1000);
    const SyncBreaksStep s = sync_breaks_step(&st, &B, 1440, 0, 5000);   // idle since the start of the block
    CHECK(s.event == SyncBreaksEvent_None && s.alarm_s == 1800);
}

static void test_continue_past_alarm(void)
{
    SyncBreaksState st;
    sync_breaks_reset(&st);
    sync_breaks_step(&st, &B, 1440, 0, 1000);
    sync_breaks_step(&st, &B, 1440, 1800, 2800);   // at the alarm
    SyncBreaksStep s = sync_breaks_step(&st, &B, 1440, 1860, 2860);   // past it
    CHECK(s.event == SyncBreaksEvent_Continued && s.alarm_s == 1860 + 1800 && s.limit_min == 61);
    // At the alarm's day limit (A = E): no new block, the console's own limit.
    sync_breaks_reset(&st);
    sync_breaks_step(&st, &B, 40, 600, 1000);   // A = 2400 = E
    s = sync_breaks_step(&st, &B, 40, 2500, 2100);
    CHECK(s.event == SyncBreaksEvent_None && !s.rule);
}

// The alarm is written as whole minutes, rounded up: a reading between the
// alarm and that minute is not yet "played on past it" (the console has not
// spoken), so the limit stays and the reminder still shows.
static void test_continue_waits_for_the_written_minute(void)
{
    SyncBreaksState st;
    sync_breaks_reset(&st);
    SyncBreaksStep s = sync_breaks_step(&st, &B, 1440, 1234, 1000);   // alarm 3034, written as 51 min = 3060
    CHECK(s.alarm_s == 3034 && s.limit_min == 51);
    s = sync_breaks_step(&st, &B, 1440, 3040, 1000 + 1806);   // past the alarm, before the written minute
    CHECK(s.event == SyncBreaksEvent_None && s.alarm_s == 3034 && s.limit_min == 51);
    s = sync_breaks_step(&st, &B, 1440, 3060, 1000 + 1826);   // at the limit: the console speaks
    CHECK(s.event == SyncBreaksEvent_None && s.limit_min == 51);
    s = sync_breaks_step(&st, &B, 1440, 3061, 1000 + 1827);   // played on
    CHECK(s.event == SyncBreaksEvent_Continued && s.alarm_s == 3061 + 1800 && s.limit_min == 82);
}

static void test_new_day(void)
{
    SyncBreaksState st;
    sync_breaks_reset(&st);
    sync_breaks_step(&st, &B, 1440, 3000, 1000);
    const SyncBreaksStep s = sync_breaks_step(&st, &B, 1440, 60, 1060);
    CHECK(s.event == SyncBreaksEvent_NewDay && s.alarm_s == 60 + 1800);
}

static void test_clock_never_goes_back(void)
{
    SyncBreaksState st;
    sync_breaks_reset(&st);
    sync_breaks_step(&st, &B, 1440, 600, 1000);
    sync_breaks_step(&st, &B, 1440, 600, 1100);   // idle 100 s
    SyncBreaksStep s = sync_breaks_step(&st, &B, 1440, 600, 500);   // the clock went back: no time passed
    CHECK(s.event == SyncBreaksEvent_None && st.idle_s == 100);
    s = sync_breaks_step(&st, &B, 1440, 600, 800);   // 300 s on from 500: 400 s idle in all
    CHECK(s.event == SyncBreaksEvent_None && st.idle_s == 400);   // nothing was played since the block began: no pause
}

static void test_day_end_clamp(void)
{
    SyncBreaksState st;
    sync_breaks_reset(&st);
    const SyncBreaksStep s = sync_breaks_step(&st, &B, 1440, 24 * 3600 - 600, 1000);   // block would end after midnight
    CHECK(!s.rule && s.alarm_s == 24 * 3600);
    sync_breaks_reset(&st);
    const SyncBreaksStep t = sync_breaks_step(&st, &B, 5000, 0, 1000);   // a limit above a day is none
    CHECK(t.rule && t.alarm_s == 1800);
}

static void test_next_pause(void)
{
    SyncBreaksState st;
    sync_breaks_reset(&st);
    uint64_t at = 0;
    CHECK(!sync_breaks_next(&st, &at));                       // nothing read yet
    sync_breaks_step(&st, &B, 1440, 600, 10000);              // the first reading: nobody known to play
    CHECK(!sync_breaks_next(&st, &at));
    sync_breaks_step(&st, &B, 1440, 660, 10060);              // played 60 s: the alarm is at 600 + 1800 = 2400
    CHECK(sync_breaks_next(&st, &at));
    CHECK(at == 10060 + (2400 - 660));
    sync_breaks_step(&st, &B, 1440, 660, 10120);              // the play time stood still: unknown
    CHECK(!sync_breaks_next(&st, &at));
    sync_breaks_step(&st, &B, 1440, 720, 10180);
    CHECK(sync_breaks_next(&st, &at));
    CHECK(at == 10180 + (2400 - 720));
    // The day's limit comes first: no pause is armed, so none is due.
    sync_breaks_reset(&st);
    sync_breaks_step(&st, &B, 40, 600, 20000);
    sync_breaks_step(&st, &B, 40, 660, 20060);
    CHECK(!sync_breaks_next(&st, &at));
    // A new day starts again.
    sync_breaks_reset(&st);
    sync_breaks_step(&st, &B, 1440, 3000, 30000);
    sync_breaks_step(&st, &B, 1440, 3060, 30060);
    CHECK(sync_breaks_next(&st, &at));
    sync_breaks_step(&st, &B, 1440, 10, 90000);
    CHECK(!sync_breaks_next(&st, &at));
}

int main(void)
{
    test_valid();
    test_first_reading_and_alarm();
    test_pause_starts_a_block();
    test_short_idleness_is_no_pause();
    test_idle_across_sleep();
    test_nothing_played_is_no_pause();
    test_continue_past_alarm();
    test_continue_waits_for_the_written_minute();
    test_new_day();
    test_clock_never_goes_back();
    test_day_end_clamp();
    test_next_pause();
    return CHECK_DONE("breaks: assertions passed");
}
