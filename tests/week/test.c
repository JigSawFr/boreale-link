// sync_week: local dates, the day ledger (schema rule: absent, newer, unknown
// line, never goes down, 14 dates) and the weekly budget's week (today, days
// to come, midnight written ahead, budget spent, clock set back, play log).
// 2026-11-30 is a Monday.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "sync_week.h"

#define NL SYNC_WEEK_NOLIMIT

static void test_dates(void)
{
    char out[11];
    CHECK(sync_week_date_valid("2026-11-30") && sync_week_date_valid("2028-02-29"));
    CHECK(!sync_week_date_valid("2026-02-29") && !sync_week_date_valid("2026-13-01") && !sync_week_date_valid(""));
    CHECK(!sync_week_date_valid("2026-1-30") && !sync_week_date_valid(NULL) && !sync_week_date_valid("2026-11-30x"));
    CHECK(sync_week_weekday("2026-11-30") == 1 && sync_week_weekday("2026-12-06") == 0 && sync_week_weekday("x") == -1);
    CHECK(sync_week_date_add("2026-11-30", 1, out) && !strcmp(out, "2026-12-01"));
    CHECK(sync_week_date_add("2026-12-31", 1, out) && !strcmp(out, "2027-01-01"));
    CHECK(sync_week_date_add("2026-03-01", -1, out) && !strcmp(out, "2026-02-28"));
    CHECK(!sync_week_date_add("nope", 1, out) && out[0] == '\0');
    int d;
    CHECK(sync_week_date_diff("2026-11-23", "2026-11-30", &d) && d == 7);
    CHECK(sync_week_date_diff("2026-11-30", "2026-11-29", &d) && d == -1);
    CHECK(sync_week_place(1, 1) == 0 && sync_week_place(0, 1) == 6 && sync_week_place(1, 0) == 1);
    CHECK(sync_week_day_at(0, 1) == 1 && sync_week_day_at(6, 1) == 0 && sync_week_day_at(3, 5) == 1);
}

static void ledger(SyncWeekLedger *l, const char *text)
{
    sync_week_ledger_parse(l, text, strlen(text));   // in place: `kept` points into the struct
}

static void test_ledger_parse_and_write(void)
{
    SyncWeekLedger l;
    ledger(&l, "schema=1\n2026-11-30=3600\n2026-11-29=120\n");
    CHECK(l.n == 2 && !strcmp(l.days[0].date, "2026-11-29") && l.days[1].seconds == 3600);   // sorted
    ledger(&l, "2026-11-30=60\n");   // no schema: 1
    CHECK(l.n == 1 && sync_week_ledger_may_write(&l));
    ledger(&l, "");
    CHECK(l.n == 0 && sync_week_ledger_may_write(&l));
    char out[512];
    sync_week_ledger_note(&l, "2026-11-30", 90);
    const size_t n = sync_week_ledger_write(&l, out, sizeof(out));
    CHECK(n && !strcmp(out, "schema=1\n2026-11-30=90\n"));
    // Not numbers, out of range, bad dates: kept as unknown, not counted.
    ledger(&l, "schema=1\n2026-11-30=abc\n2026-11-31=5\n2026-11-29=-3\n2026-11-28=999999\nextra=1\n2026-11-27=7\n");
    CHECK(l.n == 1 && l.days[0].seconds == 7);
    CHECK(sync_week_ledger_write(&l, out, sizeof(out)) && strstr(out, "extra=1\n") && strstr(out, "2026-11-30=abc\n"));
}

static void test_ledger_newer_schema(void)
{
    SyncWeekLedger l;
    ledger(&l, "schema=2\n2026-11-30=3600\nnew=1\n");
    CHECK(l.n == 0);                               // read as empty
    CHECK(!sync_week_ledger_may_write(&l));        // never written over
    char out[128];
    CHECK(sync_week_ledger_write(&l, out, sizeof(out)) == 0);
    CHECK(sync_week_ledger_note(&l, "2026-11-30", 10) == SyncWeekNote_NewDate && l.n == 1);   // counted in memory
    ledger(&l, "schema=0\n2026-11-30=3600\n");     // unreadable: as newer
    CHECK(!sync_week_ledger_may_write(&l));
}

static void test_ledger_note(void)
{
    SyncWeekLedger l;
    ledger(&l, "");
    CHECK(sync_week_ledger_note(&l, "2026-11-30", 100) == SyncWeekNote_NewDate);
    CHECK(sync_week_ledger_note(&l, "2026-11-30", 50) == SyncWeekNote_Same);   // never goes down
    CHECK(sync_week_ledger_seconds(&l, "2026-11-30") == 100);
    CHECK(sync_week_ledger_note(&l, "2026-11-30", 200) == SyncWeekNote_Raised);
    CHECK(sync_week_ledger_note(&l, "garbage", 5) == SyncWeekNote_Same && l.n == 1);
    // Only the newest 14 dates stay.
    char date[11];
    for (int i = 0; i < 20; i++) {
        sync_week_date_add("2026-11-01", i, date);
        sync_week_ledger_note(&l, date, 1);
    }
    CHECK(l.n == SYNC_WEEK_LEDGER_KEEP && !strcmp(l.days[0].date, "2026-11-08") && !strcmp(l.days[13].date, "2026-11-30"));
    CHECK(sync_week_ledger_note(&l, "2026-01-01", 1) == SyncWeekNote_Same && l.n == SYNC_WEEK_LEDGER_KEEP);   // older than all
    for (size_t i = 1; i < l.n; i++) CHECK(strcmp(l.days[i - 1].date, l.days[i].date) < 0);
}

// Five hours a week, an hour a day, the week beginning on Monday.
static const uint16_t NOM[7] = { 60, 60, 60, 60, 60, 60, 60 };

static SyncWeekInput input(const char *today, SyncWeekLedger *l)
{
    SyncWeekInput in;
    memset(&in, 0, sizeof(in));
    in.budget_min = 300;
    in.nominal = NOM;
    in.first_day = 1;
    in.today = today;
    in.ledger = l;
    return in;
}

static SyncWeekPlan plan(const SyncWeekInput *in)
{
    SyncWeekPlan p;
    sync_week_plan(in, &p);
    return p;
}

static void test_week_begins(void)
{
    SyncWeekLedger l;
    ledger(&l, "");
    SyncWeekInput in = input("2026-11-30", &l);   // Monday, nothing played
    SyncWeekPlan p = plan(&in);
    CHECK(p.active && !strcmp(p.week_start, "2026-11-30") && p.left_min == 300 && !p.exhausted);
    for (int d = 0; d < 7; d++) CHECK(p.effective[d] == 60);   // min(N, B)
    const uint16_t big[7] = { NL, NL, NL, NL, NL, NL, NL };
    in.nominal = big;
    p = plan(&in);
    for (int d = 0; d < 7; d++) CHECK(p.effective[d] == 300);   // the budget caps a day without limit
}

static void test_today_is_fixed_by_the_morning(void)
{
    // Wednesday 2026-12-02: Monday 1 h, Tuesday 1 h. 3 h left: today 1 h.
    SyncWeekLedger l;
    ledger(&l, "2026-11-30=3600\n2026-12-01=3600\n");
    SyncWeekInput in = input("2026-12-02", &l);
    SyncWeekPlan p = plan(&in);
    CHECK(p.played_before_s == 7200 && p.effective[3] == 60);
    // Playing today does not move today's limit (the console counts it), but
    // the days to come follow what is left.
    in.spent_ok = true;
    in.spent_s = 1800;
    p = plan(&in);
    CHECK(p.effective[3] == 60 && p.left_min == 150);
    CHECK(p.effective[4] == 60 && p.effective[5] == 60 && p.effective[6] == 60 && p.effective[0] == 60);
    CHECK(p.effective[1] == 60 && p.effective[2] == 60);   // Monday, Tuesday: gone by, nominal
}

static void test_budget_spent_on_a_tuesday(void)
{
    // 3 h a week, 2 h a day: Monday took 2 h, so Tuesday has 1 h and the rest 0 after it.
    const uint16_t nom[7] = { 120, 120, 120, 120, 120, 120, 120 };
    SyncWeekLedger l;
    ledger(&l, "2026-11-30=7200\n");
    SyncWeekInput in = input("2026-12-01", &l);
    in.budget_min = 180;
    in.nominal = nom;
    SyncWeekPlan p = plan(&in);
    CHECK(p.effective[2] == 60 && p.effective[3] == 60 && p.effective[6] == 60);
    in.spent_ok = true;
    in.spent_s = 3600;   // Tuesday's hour played
    p = plan(&in);
    CHECK(p.exhausted && p.left_min == 0 && p.effective[2] == 60 && p.effective[3] == 0 && p.effective[0] == 0);
    CHECK(p.effective[1] == 120);   // Monday is gone by: its own limit again, next week
}

static void test_round_down(void)
{
    SyncWeekLedger l;
    ledger(&l, "2026-11-30=3599\n");   // one second short of an hour
    SyncWeekInput in = input("2026-12-01", &l);
    in.budget_min = 61;
    SyncWeekPlan p = plan(&in);
    CHECK(p.effective[2] == 1 && p.left_min == 1);   // 61 min - 59:59 = 1:01, a minute, never rounded up to 2
    ledger(&l, "2026-11-30=3601\n");
    p = plan(&in);
    CHECK(p.effective[2] == 0);
}

static void test_midnight_written_ahead(void)
{
    // Two hours a day, five a week. Monday took 2 h; it is Tuesday.
    const uint16_t nom[7] = { 120, 120, 120, 120, 120, 120, 120 };
    SyncWeekLedger l;
    ledger(&l, "2026-11-30=7200\n");
    SyncWeekInput in = input("2026-12-01", &l);
    in.nominal = nom;
    in.spent_ok = true;
    in.spent_s = 3600;   // 1 h today: 2 h left
    uint16_t console[7] = { 120, 120, 120, 120, 120, 120, 120 };
    in.console = console;
    SyncWeekPlan p = plan(&in);
    CHECK(p.left_min == 120 && p.effective[3] == 120 && p.effective[2] == 120);   // today: 180 left this morning
    in.spent_s = 6000;   // 100 min today: 80 left, Wednesday must fall to 80
    p = plan(&in);
    CHECK(p.left_min == 80 && p.effective[3] == 80 && p.effective[2] == 120);
    // The console already holds 90 (written earlier): a fall of 10 is below the step, kept.
    console[3] = 90;
    p = plan(&in);
    CHECK(p.effective[3] == 90);
    // Held at 100, a fall of 20 is a step: written.
    console[3] = 100;
    p = plan(&in);
    CHECK(p.effective[3] == 80);
    // A day to come is raised at once (a limit below what is allowed).
    console[3] = 10;
    p = plan(&in);
    CHECK(p.effective[3] == 80);
    // Today is never kept by the step: the rule's value, whatever the console holds.
    console[2] = 110;
    p = plan(&in);
    CHECK(p.effective[2] == 120);
    // A console value above the nominal one is not kept either.
    console[3] = 300;
    p = plan(&in);
    CHECK(p.effective[3] == 80);
}

static void test_clock_set_back(void)
{
    // The ledger has seen Wednesday 3 h played; the console clock says Monday.
    SyncWeekLedger l;
    ledger(&l, "2026-11-30=3600\n2026-12-01=3600\n2026-12-02=7200\n");
    SyncWeekInput in = input("2026-11-30", &l);
    in.budget_min = 240;
    SyncWeekPlan p = plan(&in);
    CHECK(p.clock_back && !strcmp(p.week_start, "2026-11-30"));
    CHECK(p.played_before_s == 7200 && p.effective[3] == 60 && p.effective[4] == 0);   // Wednesday: 120 min left this morning; the rest of the week: nothing
}

static void test_play_log_larger_than_ledger(void)
{
    // The agent did not run on Monday: the play log (every account) gives it.
    SyncWeekLedger l;
    ledger(&l, "2026-12-01=1800\n");
    SyncWeekInput in = input("2026-12-02", &l);
    in.journal_ok = true;
    in.journal_s[0] = 0;
    in.journal_s[1] = 600;    // Tuesday: the ledger (1800) is larger
    in.journal_s[2] = 7200;   // Monday: only the log has it
    SyncWeekPlan p = plan(&in);
    CHECK(p.played_before_s == 7200 + 1800);
    CHECK(p.effective[3] == 60);   // 300 - 150 min = 150: capped by the day's 60
    in.budget_min = 180;
    p = plan(&in);
    CHECK(p.effective[3] == 30);   // 180 - 150 min
    in.journal_ok = false;         // the log was not read: the ledger alone
    p = plan(&in);
    CHECK(p.played_before_s == 1800 && p.effective[3] == 60);
}

static void test_no_budget_no_date_other_first_day(void)
{
    SyncWeekLedger l;
    ledger(&l, "");
    SyncWeekInput in = input("2026-12-02", &l);
    in.budget_min = 0;
    SyncWeekPlan p = plan(&in);
    CHECK(!p.active && p.effective[3] == 60);
    in.budget_min = 300;
    in.today = "";
    p = plan(&in);
    CHECK(!p.active && p.effective[3] == 60);   // no date, nothing seen: the nominal week
    in.today = NULL;
    ledger(&l, "2026-12-01=3600\n");            // no date but the ledger has seen one
    p = plan(&in);
    CHECK(p.active && p.clock_back == false && !strcmp(p.week_start, "2026-11-30"));
    // A week that begins on Sunday: Sunday 2026-11-29 is its first day.
    ledger(&l, "2026-11-29=3600\n");
    in = input("2026-12-02", &l);
    in.first_day = 0;
    p = plan(&in);
    CHECK(!strcmp(p.week_start, "2026-11-29") && p.played_before_s == 3600);
    in.first_day = 9;   // not a day: Monday
    p = plan(&in);
    CHECK(!strcmp(p.week_start, "2026-11-30"));
}

int main(void)
{
    test_dates();
    test_ledger_parse_and_write();
    test_ledger_newer_schema();
    test_ledger_note();
    test_week_begins();
    test_today_is_fixed_by_the_morning();
    test_budget_spent_on_a_tuesday();
    test_round_down();
    test_midnight_written_ahead();
    test_clock_set_back();
    test_play_log_larger_than_ledger();
    test_no_budget_no_date_other_first_day();
    CHECK_DONE("sync_week");
}
