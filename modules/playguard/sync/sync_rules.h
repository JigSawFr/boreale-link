// sync_rules — the play timer's local rules, applied by the agent without the
// remote link: PlayGuard keeps the week the parent set (the *nominal* week) in
// `nand/<system>/rules.json`, and the agent keeps the console's limits at or
// below it, by the rules, every minute. The console only holds one limit per
// weekday, so a rule can only act by writing that limit at the right time;
// what is written is the *effective* week.
//
// What this file does is the part every rule shares; each rule adds its own
// to sync_rules_effective() (the pauses, sync_breaks.h; the weekly budget,
// sync_week.h):
//
//   - rules.json read with the `schema` rule (docs/contributing/formats.md of
//     PlayGuard): a missing, malformed or newer file is "no rules", never an
//     error and never written over (the agent only reads it);
//   - the effective week, never above the nominal one;
//   - what to write: only the days that differ, a limit is lowered at once,
//     and raised again only when the agent itself had lowered it, so that a
//     limit someone else set is left alone;
//   - rules switched off: the nominal week comes back at once, on the days
//     the agent had lowered;
//   - the agent's own record of what it wrote (rules_state.txt, bl_kv with a
//     `schema`), so that an agent that restarts still knows which limits are
//     its own.
//
// Safe fallback: when the agent stops, the console keeps the last effective
// week, which is never above the nominal one: time permitted is lost, a
// ceiling never. No allocation, no console call: the agent reads and writes
// the console, this decides.
//
// rules.json, schema 1 (the keys the agent reads; others are skipped):
//     {"schema":1,"active":true,"nominal":[60,60,60,60,60,60,1440]}
//   nominal: seven limits, Sunday first, minutes 0..1440, 1440 = no limit.
//   active:  false puts the nominal week back (the rules are off).
//   week_budget_min: the weekly play budget, minutes 1..10080; 0 or absent: none.
//   week_first_day:  the day the week begins on (0 = Sunday), 1 (Monday) when
//                    absent; PlayGuard writes the one the parent chose.
//   breaks:  {"interval":30,"pause":5}, minutes both (sync_breaks.h); absent
//            or unusable is off.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_kv.h"
#include "sync_week.h"
#include "sync_breaks.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_RULES_SCHEMA       1
#define SYNC_RULES_STATE_SCHEMA 1
// How often the agent reads the play time and applies the rules.
#define SYNC_RULES_EVERY_MS     60000ULL
// "No limit", as the console's layer says it (core/pctl_ops.h PT_DAY_NOLIMIT);
// the wire and rules.json say 1440 minutes.
#define SYNC_RULES_NOLIMIT      0xFFFFu
#define SYNC_RULES_WIRE_NOLIMIT 1440
#define SYNC_RULES_KEPT_MAX     128
// The most rules.json is rewritten to (the agent's text buffer holds what it reads).
#define SYNC_RULES_FILE_MAX     1024

typedef struct {
    bool     valid;        // a readable schema-1 file with its seven limits
    bool     active;       // the rules apply (false: they were switched off)
    uint16_t nominal[7];   // Sunday first, SYNC_RULES_NOLIMIT for none
    uint16_t week_budget_min;   // 0: no weekly budget
    int      week_first_day;    // 0 = Sunday, 1 when not said
    SyncBreaks breaks;     // the eye-care pauses; `enabled` false when absent or unusable
} SyncRules;

void sync_rules_clear(SyncRules *r);
// The whole file. Anything unusable leaves `valid` false.
void sync_rules_parse(SyncRules *r, const char *text, size_t len);

// rules.json with its `breaks` set to `b` (NULL, or not enabled: the key
// removed), every other key kept as written, a newer version's too. Only a
// file sync_rules_parse reads as valid is rewritten; false (nothing written to
// `out`) for any other, or when `cap` is too small. The pauses are the one
// part of rules.json the agent writes (an order from Home Assistant), with the
// weekly budget below; the nominal week is PlayGuard's.
bool sync_rules_set_breaks(const char *text, size_t len, const SyncBreaks *b, char *out, size_t cap, size_t *n);

// The same for `week_budget_min` (0: the key removed; above SYNC_WEEK_BUDGET_MAX:
// false). The budget is PlayGuard's setting, which Home Assistant's number
// *Weekly limit* also sets; `week_first_day` and the nominal week stay as written.
bool sync_rules_set_week_budget(const char *text, size_t len, uint16_t budget_min, char *out, size_t cap, size_t *n);

// What the agent last wrote, per day, SYNC_RULES_NOLIMIT-free: a day it has
// not written is SYNC_RULES_NONE.
#define SYNC_RULES_NONE 0xFFFEu
typedef struct {
    uint16_t written[7];
    BlKvFile file;
    char     kept[SYNC_RULES_KEPT_MAX];
} SyncRulesState;

void   sync_rules_state_clear(SyncRulesState *s);
void   sync_rules_state_parse(SyncRulesState *s, const char *text, size_t len);
bool   sync_rules_state_may_write(const SyncRulesState *s);
size_t sync_rules_state_write(const SyncRulesState *s, char *out, size_t cap);

// What the rules see of the day. `spent_s`: today's play time as the console
// counts it (1952), when `spent_ok`. `weekday`: 0 = Sunday, -1 not known.
// The rest is for the weekly budget (all optional): the agent's day ledger,
// the play log's seconds per day (k days back, today first) and the limits
// the console holds now, so that a day to come is not rewritten for a few
// minutes.
typedef struct {
    int         weekday;
    bool        spent_ok;
    uint32_t    spent_s;
    const char *date;      // "YYYY-MM-DD" or ""
    const SyncWeekLedger *ledger;
    bool        journal_ok;
    uint32_t    journal_s[SYNC_WEEK_JOURNAL_DAYS];
    const uint16_t *console;
    // The pauses need the day's alarm to be the end-of-time message in warning
    // mode (the console would else stop the game at each pause, or say
    // nothing), and a clock that sleep does not stop: the user clock, POSIX
    // seconds, 0 when unknown.
    bool        breaks_ok;
    uint64_t    at_s;
    uint16_t    extra_min;   // extra time given today (minutes above the limit it replaced), 0 for none
} SyncRulesInput;

// The weekly budget's plan for these readings, as sync_rules_effective uses it
// (what was played this week, what is left). false, and `p` cleared, when no
// budget applies (rules off, not valid, none set) or the date is not known.
bool sync_rules_week(const SyncRules *r, const SyncRulesInput *in, SyncWeekPlan *p);

// The effective week: the nominal one lowered by the rules, never above it
// (today's extra time, `extra_min`, raises today's limit on top of the rules).
// The pauses lower today's limit to the end of the block in progress (`breaks`
// holds what they remember between two calls, in memory; it is reset while
// they cannot apply). `breaks` may be NULL: no pauses.
void sync_rules_effective(const SyncRules *r, const SyncRulesInput *in, SyncBreaksState *breaks, uint16_t out[7]);

typedef struct {
    bool     write;       // something is to be written
    uint8_t  mask;        // the days to write (bit 0 = Sunday)
    uint16_t days[7];     // the new limits (meaningful where the mask is set)
    const char *why;      // for the log: "lower", "raise", "restore", "" when nothing
} SyncRulesPlan;

// What to write, given the week the console holds now (`console_ok`: it was
// read; else nothing is written), the effective week and the agent's record.
// Rules that are not valid change nothing (the nominal week is unknown). Does
// not touch `state`: sync_rules_wrote() after a write that succeeded.
void sync_rules_plan(const SyncRules *r, const SyncRulesState *state, const uint16_t console[7], bool console_ok,
                     const uint16_t effective[7], SyncRulesPlan *out);
// The write went through: the days it wrote are the agent's own; a day put
// back to the nominal week is no longer.
void sync_rules_wrote(SyncRulesState *s, const SyncRules *r, const SyncRulesPlan *p);

#ifdef __cplusplus
}
#endif
