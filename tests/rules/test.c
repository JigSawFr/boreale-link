// sync_rules: rules.json read with its schema, the effective week never above
// the nominal one, what is written (lowered at once, raised only when the
// agent had lowered it, put back when the rules are off), and the agent's own
// record round-tripped with the keys a version does not know.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "sync_rules.h"

#define NL SYNC_RULES_NOLIMIT
#define NO SYNC_RULES_NONE

static SyncRules parse(const char *text)
{
    SyncRules r;
    sync_rules_parse(&r, text, strlen(text));
    return r;
}

static SyncRulesInput input(int weekday, bool spent_ok, uint32_t spent_s, const char *date)
{
    SyncRulesInput in;
    memset(&in, 0, sizeof(in));
    in.weekday = weekday;
    in.spent_ok = spent_ok;
    in.spent_s = spent_s;
    in.date = date;
    return in;
}

static void test_parse(void)
{
    SyncRules r = parse("{\"schema\":1,\"active\":true,\"nominal\":[60,60,60,60,60,90,1440],\"future\":{\"a\":[1,2]}}");
    CHECK(r.valid && r.active && r.nominal[0] == 60 && r.nominal[5] == 90 && r.nominal[6] == NL);
    r = parse("{\"nominal\":[0,1,2,3,4,5,6]}");   // no schema: 1; no active: on
    CHECK(r.valid && r.active && r.nominal[0] == 0 && r.nominal[6] == 6);
    r = parse("{\"schema\":1,\"active\":false,\"nominal\":[1,1,1,1,1,1,1]}");
    CHECK(r.valid && !r.active);
    r = parse("{\"active\":false,\"nominal\":[1,1,1,1,1,1,1],\"schema\":1}");   // key order free
    CHECK(r.valid && !r.active);
}

static void test_unusable(void)
{
    CHECK(!parse("").valid);
    CHECK(!parse("not json").valid);
    CHECK(!parse("[1,2,3]").valid);
    CHECK(!parse("{\"schema\":1}").valid);                                              // no week
    CHECK(!parse("{\"schema\":1,\"nominal\":[1,2,3]}").valid);                          // short
    CHECK(!parse("{\"schema\":1,\"nominal\":[1,1,1,1,1,1,1441]}").valid);               // out of range
    CHECK(!parse("{\"schema\":1,\"nominal\":[1,1,1,1,1,1,-1]}").valid);
    CHECK(!parse("{\"schema\":1,\"nominal\":[1,1,1,1,1,1,\"x\"]}").valid);
    CHECK(!parse("{\"schema\":2,\"nominal\":[1,1,1,1,1,1,1]}").valid);                  // newer: as absent
    CHECK(!parse("{\"schema\":0,\"nominal\":[1,1,1,1,1,1,1]}").valid);
    CHECK(!parse("{\"schema\":\"1\",\"nominal\":[1,1,1,1,1,1,1]}").valid);
}

static void test_effective_not_above_nominal(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,45,30,20,10,0,1440]}");
    const SyncRulesInput in = input(2, true, 600, "2026-11-30");
    uint16_t eff[7];
    sync_rules_effective(&r, &in, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] <= r.nominal[d]);
    CHECK(eff[0] == 60 && eff[6] == NL);
    const SyncRules none = parse("");
    sync_rules_effective(&none, &in, eff);   // no rules: nothing limited by them
    CHECK(eff[0] == NL);
}

static SyncRulesPlan plan(const SyncRules *r, const SyncRulesState *s, const uint16_t console[7], bool ok,
                          const uint16_t eff[7])
{
    SyncRulesPlan p;
    sync_rules_plan(r, s, console, ok, eff, &p);
    return p;
}

static void test_plan_lowers_at_once(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    const uint16_t eff[7] = { 60, 60, 20, 60, 60, 60, 60 };
    const uint16_t console[7] = { 60, 60, 60, 60, 60, 90, NL };   // Saturday and Sunday above
    SyncRulesPlan p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.mask == ((1u << 2) | (1u << 5) | (1u << 6)));
    CHECK(p.days[2] == 20 && p.days[5] == 60 && p.days[6] == 60 && !strcmp(p.why, "lower"));
    // nothing to do: the same
    const uint16_t same[7] = { 60, 60, 20, 60, 60, 60, 60 };
    p = plan(&r, &s, same, true, eff);
    CHECK(!p.write && p.mask == 0);
}

static void test_plan_raises_only_what_it_lowered(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    const uint16_t low[7] = { 60, 60, 20, 60, 60, 60, 60 };
    SyncRulesPlan p = plan(&r, &s, low, true, low);
    CHECK(!p.write);
    // The rule relaxes: Tuesday may go back up to 40, but the agent never wrote it.
    const uint16_t eff[7] = { 60, 60, 40, 60, 60, 60, 60 };
    p = plan(&r, &s, low, true, eff);
    CHECK(!p.write);   // a limit someone set is left alone
    // Now it is the agent's own (it wrote 20).
    s.written[2] = 20;
    p = plan(&r, &s, low, true, eff);
    CHECK(p.write && p.mask == (1u << 2) && p.days[2] == 40 && !strcmp(p.why, "raise"));
    // Someone changed it since: no longer ours.
    const uint16_t other[7] = { 60, 60, 25, 60, 60, 60, 60 };
    p = plan(&r, &s, other, true, eff);
    CHECK(!p.write);
}

static void test_plan_off_restores_nominal(void)
{
    const SyncRules off = parse("{\"schema\":1,\"active\":false,\"nominal\":[60,60,60,60,60,60,60]}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    s.written[1] = 10;
    s.written[3] = 30;
    const uint16_t console[7] = { 60, 10, 15, 30, 60, 90, 60 };   // Tuesday: someone's; Friday above: the parent's
    uint16_t eff[7];
    const SyncRulesInput in = input(1, false, 0, "");
    sync_rules_effective(&off, &in, eff);
    SyncRulesPlan p = plan(&off, &s, console, true, eff);
    CHECK(p.write && p.mask == ((1u << 1) | (1u << 3)) && p.days[1] == 60 && p.days[3] == 60);
    CHECK(!strcmp(p.why, "restore"));
    sync_rules_wrote(&s, &off, &p);
    CHECK(s.written[1] == NO && s.written[3] == NO);   // the parent's again
}

static void test_plan_safe_cases(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    const uint16_t eff[7] = { 10, 10, 10, 10, 10, 10, 10 };
    const uint16_t console[7] = { 60, 60, 60, 60, 60, 60, 60 };
    CHECK(!plan(&r, &s, console, false, eff).write);                 // the console was not read
    const SyncRules none = parse("{\"schema\":2,\"nominal\":[1,1,1,1,1,1,1]}");
    CHECK(!plan(&none, &s, console, true, eff).write);               // no rules: untouched
    // No limit on the console and a limit by the rules: lowered.
    const uint16_t open[7] = { NL, NL, NL, NL, NL, NL, NL };
    const SyncRulesPlan p = plan(&r, &s, open, true, eff);
    CHECK(p.write && p.mask == 0x7F && p.days[0] == 10);
}

static void test_wrote_keeps_what_it_lowered(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    SyncRulesPlan p;
    memset(&p, 0, sizeof(p));
    p.write = true;
    p.mask = (1u << 2) | (1u << 4);
    p.days[2] = 20;
    p.days[4] = 60;   // back at the nominal limit
    sync_rules_wrote(&s, &r, &p);
    CHECK(s.written[2] == 20 && s.written[4] == NO && s.written[0] == NO);
}

static void test_state_round_trip(void)
{
    const char *text = "schema=1\nwritten=60,60,20,65535,60,60,60\nfuture=x\n";
    SyncRulesState s;
    sync_rules_state_parse(&s, text, strlen(text));
    CHECK(s.written[2] == 20 && s.written[3] == NL);
    char out[256];
    const size_t n = sync_rules_state_write(&s, out, sizeof(out));
    CHECK(n && strstr(out, "written=60,60,20,65535,60,60,60\n") && strstr(out, "future=x\n"));
    char small[10];
    CHECK(sync_rules_state_write(&s, small, sizeof(small)) == 0);

    SyncRulesState again;
    sync_rules_state_parse(&again, out, n);
    CHECK(again.written[2] == 20);

    // A fresh agent owns nothing.
    sync_rules_state_parse(&s, "", 0);
    for (int d = 0; d < 7; d++) CHECK(s.written[d] == NO);
    // Short or garbled: nothing is ours.
    sync_rules_state_parse(&s, "schema=1\nwritten=1,2,3\n", 22);
    for (int d = 0; d < 7; d++) CHECK(s.written[d] == NO);
    sync_rules_state_parse(&s, "written=1,2,x,4,5,6,7\n", 22);
    CHECK(s.written[0] == NO);
}

static void test_state_newer_schema(void)
{
    const char *text = "schema=9\nwritten=1,2,3,4,5,6,7\n";
    SyncRulesState s;
    sync_rules_state_parse(&s, text, strlen(text));
    for (int d = 0; d < 7; d++) CHECK(s.written[d] == NO);   // not ours to act on
    char out[64];
    CHECK(!sync_rules_state_may_write(&s) && sync_rules_state_write(&s, out, sizeof(out)) == 0);   // never written over
}

static void test_budget_keys(void)
{
    SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":300,\"week_first_day\":0,\"x\":1}");
    CHECK(r.valid && r.week_budget_min == 300 && r.week_first_day == 0);
    r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");   // PlayGuard writes none without a budget
    CHECK(r.valid && r.week_budget_min == 0 && r.week_first_day == 1);
    r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":99999,\"week_first_day\":7}");
    CHECK(r.week_budget_min == SYNC_WEEK_BUDGET_MAX && r.week_first_day == 1);   // clamped; not a day: Monday
    r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":\"300\",\"week_first_day\":\"0\"}");
    CHECK(r.valid && r.week_budget_min == 0 && r.week_first_day == 1);   // wrong type: skipped
    r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":-5}");
    CHECK(r.valid && r.week_budget_min == 0);
}

static void ledger_of(SyncWeekLedger *l, const char *text)
{
    sync_week_ledger_parse(l, text, strlen(text));
}

// The agent's days, minute by minute where it matters: the budget acts through
// the same plan as every rule, writes once in the morning, and puts the week
// back when it is switched off or a new week begins.
static void test_budget_through_the_plan(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":150}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    SyncWeekLedger l;
    ledger_of(&l, "");
    uint16_t console[7] = { 60, 60, 60, 60, 60, 60, 60 };
    uint16_t eff[7];
    SyncRulesInput in = input(1, true, 0, "2026-11-30");   // Monday morning
    in.ledger = &l;
    in.console = console;
    sync_rules_effective(&r, &in, eff);
    SyncRulesPlan p = plan(&r, &s, console, true, eff);
    CHECK(!p.write);   // 150 min cover Monday at 60: nothing to lower yet

    // Monday and Tuesday played: Wednesday has 30 min, Thursday on too.
    ledger_of(&l, "2026-11-30=3600\n");
    in.date = "2026-12-01";
    in.spent_s = 3600;
    sync_rules_effective(&r, &in, eff);
    CHECK(eff[2] == 60 && eff[3] == 30 && eff[0] == 30);   // Tuesday: 60; to come: 150 - 120
    p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.mask == ((1u << 3) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 0)) && p.days[3] == 30);
    CHECK(!strcmp(p.why, "lower"));
    sync_rules_wrote(&s, &r, &p);
    CHECK(s.written[3] == 30 && s.written[2] == NO);
    for (int d = 0; d < 7; d++)
        if (p.mask & (1u << d)) console[d] = p.days[d];

    // Same minute again: nothing more to write.
    in.console = console;
    sync_rules_effective(&r, &in, eff);
    CHECK(!plan(&r, &s, console, true, eff).write);

    // Wednesday: 20 min played of the 30; Thursday on is 10 min. A fall of 20 min is a step.
    ledger_of(&l, "2026-11-30=3600\n2026-12-01=3600\n");
    in.date = "2026-12-02";
    in.spent_s = 1200;
    sync_rules_effective(&r, &in, eff);
    CHECK(eff[3] == 30 && eff[4] == 10);
    p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.days[4] == 10 && !(p.mask & (1u << 3)));

    // The budget is taken off the file: what the agent lowered goes back.
    const SyncRules none = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");
    in.date = "2026-12-02";
    sync_rules_effective(&none, &in, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] == 60);
    p = plan(&none, &s, console, true, eff);
    CHECK(p.write && p.days[3] == 60 && !strcmp(p.why, "raise"));

    // The rules are off (active:false): the budget stands aside too.
    const SyncRules off = parse("{\"schema\":1,\"active\":false,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":150}");
    sync_rules_effective(&off, &in, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] == 60);
    p = plan(&off, &s, console, true, eff);
    CHECK(p.write && !strcmp(p.why, "restore"));

    // A new week: the next Monday, the days the agent lowered come back (min(N, B)).
    in.date = "2026-12-07";
    in.spent_ok = false;
    sync_rules_effective(&r, &in, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] == 60);
    p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.days[3] == 60 && !strcmp(p.why, "raise"));
}

static void test_budget_without_date_or_clock(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":150}");
    SyncWeekLedger l;
    ledger_of(&l, "");
    uint16_t eff[7];
    SyncRulesInput in = input(-1, false, 0, "");   // the clock is not known, nothing seen: the nominal week
    in.ledger = &l;
    sync_rules_effective(&r, &in, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] == 60);
    // The effective week is never above the nominal one, whatever is given.
    in.date = "2026-12-02";
    in.spent_ok = true;
    in.spent_s = 99999;
    sync_rules_effective(&r, &in, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] <= r.nominal[d]);
}

int main(void)
{
    test_parse();
    test_unusable();
    test_effective_not_above_nominal();
    test_plan_lowers_at_once();
    test_plan_raises_only_what_it_lowered();
    test_plan_off_restores_nominal();
    test_plan_safe_cases();
    test_wrote_keeps_what_it_lowered();
    test_state_round_trip();
    test_state_newer_schema();
    test_budget_keys();
    test_budget_through_the_plan();
    test_budget_without_date_or_clock();
    return CHECK_DONE("rules: assertions passed");
}
