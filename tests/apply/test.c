// sync_apply: the orders for the eye-care pauses (break_interval, break_pause)
// and the weekly budget (week_budget):
// whole minutes within the bounds, the interval's 0 meaning "no pauses", both
// taken as timer writes and handed to the host, not carried out on the console.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <string.h>

#include "check.h"
#include "sync_apply.h"
#include "sync_breaks.h"

static SyncReason parse(const char *entity, const char *payload, SyncIntent *in)
{
    return sync_apply_parse(entity, payload, strlen(payload), in);
}

static void test_interval(void)
{
    SyncIntent in;
    CHECK(parse("break_interval", "30", &in) == SyncReason_None);
    CHECK(in.kind == SyncIntent_BreakInterval && in.minutes == 30);
    CHECK(parse("break_interval", "0", &in) == SyncReason_None && in.minutes == 0);   // no pauses
    CHECK(parse("break_interval", "5", &in) == SyncReason_None);
    CHECK(parse("break_interval", "240", &in) == SyncReason_None);
    CHECK(parse("break_interval", "2", &in) == SyncReason_None);
    CHECK(parse("break_interval", "1", &in) == SyncReason_OutOfRange);
    CHECK(parse("break_interval", "241", &in) == SyncReason_OutOfRange);
    CHECK(parse("break_interval", "-5", &in) == SyncReason_Invalid);
    CHECK(parse("break_interval", "30.5", &in) == SyncReason_Invalid);
    CHECK(parse("break_interval", "soon", &in) == SyncReason_Invalid);
    CHECK(parse("break_interval", "", &in) == SyncReason_Invalid);
}

static void test_pause(void)
{
    SyncIntent in;
    CHECK(parse("break_pause", "5", &in) == SyncReason_None);
    CHECK(in.kind == SyncIntent_BreakPause && in.minutes == 5);
    CHECK(parse("break_pause", "1", &in) == SyncReason_None);
    CHECK(parse("break_pause", "60", &in) == SyncReason_None);
    CHECK(parse("break_pause", "0", &in) == SyncReason_OutOfRange);   // a pause is at least a minute
    CHECK(parse("break_pause", "61", &in) == SyncReason_OutOfRange);
    CHECK(parse("break_pause", "x", &in) == SyncReason_Invalid);
}

static void test_week_budget(void)
{
    SyncIntent in;
    CHECK(parse("week_budget", "300", &in) == SyncReason_None);
    CHECK(in.kind == SyncIntent_WeekBudget && in.minutes == 300);
    CHECK(parse("week_budget", "0", &in) == SyncReason_None && in.minutes == 0);   // no budget
    CHECK(parse("week_budget", "10080", &in) == SyncReason_None && in.minutes == 10080);
    CHECK(parse("week_budget", "10081", &in) == SyncReason_OutOfRange);
    CHECK(parse("week_budget", "-5", &in) == SyncReason_Invalid);
    CHECK(parse("week_budget", "2.5", &in) == SyncReason_Invalid);
    CHECK(parse("week_budget", "", &in) == SyncReason_Invalid);
    CHECK(sync_intent_is_week_budget(SyncIntent_WeekBudget) && !sync_intent_is_week_budget(SyncIntent_BreakPause));
    CHECK(!sync_intent_is_breaks(SyncIntent_WeekBudget));
    CHECK(sync_intent_needs_timer_writes(SyncIntent_WeekBudget) && sync_intent_on_console(SyncIntent_WeekBudget));
    CHECK(!sync_intent_harmless(SyncIntent_WeekBudget));
}

static void test_kinds(void)
{
    CHECK(sync_intent_is_breaks(SyncIntent_BreakInterval) && sync_intent_is_breaks(SyncIntent_BreakPause));
    CHECK(!sync_intent_is_breaks(SyncIntent_LimitDay) && !sync_intent_is_breaks(SyncIntent_None));
    // They change the play timer's rules: a timer write, and not a harmless one.
    CHECK(sync_intent_needs_timer_writes(SyncIntent_BreakInterval) && sync_intent_needs_timer_writes(SyncIntent_BreakPause));
    CHECK(sync_intent_on_console(SyncIntent_BreakInterval) && !sync_intent_harmless(SyncIntent_BreakPause));
    CHECK(!strcmp(sync_reason_name(SyncReason_BreaksOff), "breaks_off"));
    CHECK(!strcmp(sync_reason_name(SyncReason_NoRules), "no_rules"));
}

int main(void)
{
    test_interval();
    test_pause();
    test_week_budget();
    test_kinds();
    return CHECK_DONE("apply: break orders assertions passed");
}
