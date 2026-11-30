// sync_week — the weekly play budget, without any console: from the budget,
// the week the parent set (the nominal one), what was played this week and
// today, it says which limit each day of the week should hold. The console
// only keeps one limit per weekday, so the budget acts by writing that limit
// (sync_rules.h asks for it, the agent writes it). Plain C over strings and
// integers, host-tested (tests/week). It is PlayGuard's week_budget_logic
// (source/action/week_budget_logic.cpp) in C: the two must give the same week.
//
// The rule, for a budget B and a nominal limit N[d] (minutes, 1440 = none),
// with W the time played this week up to this morning (today left out):
//   - today:         E = min(N[today], max(0, B - W)). The console counts
//                    today's time against E itself, so one write at the first
//                    reading of the day holds both ceilings;
//   - days to come:  min(N[d], max(0, B - W - played today)), written ahead
//                    so that midnight is covered before the agent has run;
//                    rewritten only when it falls by SYNC_WEEK_AHEAD_STEP_MIN
//                    (the console's value is kept below that), which bounds
//                    the overrun a missed write can cause;
//   - days gone by:  their nominal limit (they only come back next week);
//   - a week begins: min(N[d], B).
// Every figure rounds down: the budget is never exceeded by a rounding.
//
// W is measured twice: by the day ledger the agent keeps (the last value of
// the console's counter seen for each local date), and by the play log (pdm,
// every account and homebrew). The larger of the two counts: never more than
// the budget is given back. A date before one the ledger has seen (a clock set
// back) is read as that newer date, so it cannot give the budget back.
//
// The ledger, nand/<system>/sync/week_ledger.txt, follows the `schema` rule:
//     schema=1
//     2026-11-30=3600        one line per local date, seconds, the 14 newest
// A newer schema reads as empty and is never written over; the lines this
// version does not know are written back as they were read.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_kv.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_WEEK_LEDGER_SCHEMA 1
#define SYNC_WEEK_LEDGER_KEEP   14
#define SYNC_WEEK_KEPT_MAX      512
// The biggest budget: seven days of 24 h, in minutes.
#define SYNC_WEEK_BUDGET_MAX    (7 * 24 * 60)
#define SYNC_WEEK_NOLIMIT       1440
#define SYNC_WEEK_AHEAD_STEP_MIN 15
// A day of the play log, k days back: 0 is today.
#define SYNC_WEEK_JOURNAL_DAYS  7

// ---- local dates, "YYYY-MM-DD" ----

bool sync_week_date_valid(const char *date);
// The date `delta` days from `date` in `out` (11 bytes); false when `date` is not valid.
bool sync_week_date_add(const char *date, int delta, char out[11]);
// Whole days from `a` to `b` (positive when b is later), false when either is not valid.
bool sync_week_date_diff(const char *a, const char *b, int *days);
// 0 = Sunday, -1 when not valid.
int  sync_week_weekday(const char *date);
// The place of weekday `wday` in a week that begins on `first` (0 = first day).
int  sync_week_place(int wday, int first);
// The weekday at place `place` of a week that begins on `first`.
int  sync_week_day_at(int place, int first);

// ---- the day ledger ----

typedef struct {
    char     date[11];
    uint32_t seconds;
} SyncWeekDay;

typedef struct {
    SyncWeekDay days[SYNC_WEEK_LEDGER_KEEP];   // sorted by date
    size_t      n;
    BlKvFile    file;
    char        kept[SYNC_WEEK_KEPT_MAX];
} SyncWeekLedger;

void sync_week_ledger_clear(SyncWeekLedger *l);
void sync_week_ledger_parse(SyncWeekLedger *l, const char *text, size_t len);
bool sync_week_ledger_may_write(const SyncWeekLedger *l);
// The text to write, 0 when the file is not ours to write over.
size_t sync_week_ledger_write(const SyncWeekLedger *l, char *out, size_t cap);

typedef enum {
    SyncWeekNote_Same = 0,   // nothing new
    SyncWeekNote_Raised,     // the date was known, its value went up
    SyncWeekNote_NewDate,    // a date the ledger had not seen
} SyncWeekNote;
// A value seen for a date: it never goes down, a new date is added, and only
// the newest SYNC_WEEK_LEDGER_KEEP dates stay.
SyncWeekNote sync_week_ledger_note(SyncWeekLedger *l, const char *date, uint32_t seconds);
uint32_t     sync_week_ledger_seconds(const SyncWeekLedger *l, const char *date);

// ---- the week ----

typedef struct {
    uint16_t       budget_min;          // 0: no budget (the rule is off)
    const uint16_t *nominal;            // 7 limits, Sunday first, SYNC_WEEK_NOLIMIT for none
    int            first_day;           // the week begins on this weekday (0 = Sunday)
    const char     *today;              // local date, "" or NULL when not known
    bool           spent_ok;            // `spent_s` was read
    uint32_t       spent_s;             // the console's counter for today
    const SyncWeekLedger *ledger;       // may be NULL
    bool           journal_ok;          // `journal_s` was read
    uint32_t       journal_s[SYNC_WEEK_JOURNAL_DAYS];   // the play log, k days back from `today`
    const uint16_t *console;            // what the console holds now (7), NULL when not known
} SyncWeekInput;

typedef struct {
    bool     active;                    // a budget applies and the date is known
    bool     clock_back;                // the date is before one the ledger has seen
    uint16_t effective[7];              // the week to hold, Sunday first
    uint32_t played_before_s;           // W: this week up to this morning
    uint32_t played_week_s;             // W and today
    int      left_min;                  // what is left of the budget, rounded down
    bool     exhausted;                 // nothing is left this week
    char     week_start[11];            // the first date of this week, "" unknown
} SyncWeekPlan;

// The week to hold now. Without a budget or a date, `effective` is the
// nominal week and `active` false.
void sync_week_plan(const SyncWeekInput *in, SyncWeekPlan *p);

#ifdef __cplusplus
}
#endif
