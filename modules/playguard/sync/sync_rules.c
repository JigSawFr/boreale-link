// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "sync_rules.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bl_jread.h"

void sync_rules_clear(SyncRules *r)
{
    memset(r, 0, sizeof(*r));
    r->week_first_day = 1;
}

static bool limit_from_wire(int64_t v, uint16_t *out)
{
    if (v < 0 || v > SYNC_RULES_WIRE_NOLIMIT) return false;
    *out = v == SYNC_RULES_WIRE_NOLIMIT ? SYNC_RULES_NOLIMIT : (uint16_t)v;
    return true;
}

// "breaks": two integers in range; anything else is off, and never spoils the rest of the file.
static SyncBreaks breaks_parse(const char *text, const BlJTok *t, int n, int obj)
{
    SyncBreaks b = { false, 0, 0 };
    if (t[obj].type != BlJ_Obj) return b;
    bool have_i = false, have_p = false;
    int64_t i64 = 0, p64 = 0;
    for (int i = obj + 1, k = 0; k < t[obj].size && i < n; k++) {
        const int key = i, val = i + 1;
        if (bl_jread_eq(text, &t[key], "interval")) have_i = bl_jread_int(text, &t[val], &i64);
        else if (bl_jread_eq(text, &t[key], "pause")) have_p = bl_jread_int(text, &t[val], &p64);
        i = bl_jread_skip(t, n, val);
    }
    if (!have_i || !have_p || i64 < SYNC_BREAKS_MIN_INTERVAL || i64 > SYNC_BREAKS_MAX_INTERVAL ||
        p64 < SYNC_BREAKS_MIN_PAUSE || p64 > SYNC_BREAKS_MAX_PAUSE)
        return b;
    b.interval_min = (int)i64;
    b.pause_min = (int)p64;
    b.enabled = sync_breaks_valid(&b);
    return b.enabled ? b : (SyncBreaks){ false, 0, 0 };
}

void sync_rules_parse(SyncRules *r, const char *text, size_t len)
{
    sync_rules_clear(r);
    BlJTok t[64];
    const int n = bl_jread_parse(text, len, t, 64);
    if (n < 1 || t[0].type != BlJ_Obj) return;
    int64_t schema = 1;
    bool active = true, have_active = false;
    uint16_t nominal[7];
    bool have_nominal = false;
    uint16_t budget = 0;
    int first_day = 1;
    SyncBreaks breaks = { false, 0, 0 };
    for (int i = 1, k = 0; k < t[0].size; k++) {
        const int key = i, val = i + 1;
        if (bl_jread_eq(text, &t[key], "schema")) {
            if (!bl_jread_int(text, &t[val], &schema)) return;
        } else if (bl_jread_eq(text, &t[key], "active")) {
            have_active = bl_jread_bool(text, &t[val], &active);
        } else if (bl_jread_eq(text, &t[key], "nominal")) {
            if (t[val].type != BlJ_Arr || t[val].size != 7) return;
            for (int d = 0; d < 7; d++) {
                int64_t v;
                if (!bl_jread_int(text, &t[val + 1 + d], &v) || !limit_from_wire(v, &nominal[d])) return;
            }
            have_nominal = true;
        } else if (bl_jread_eq(text, &t[key], "week_budget_min")) {
            int64_t v;
            // Not a whole number, or not above 0: no budget.
            if (bl_jread_int(text, &t[val], &v) && v > 0)
                budget = (uint16_t)(v > SYNC_WEEK_BUDGET_MAX ? SYNC_WEEK_BUDGET_MAX : v);
        } else if (bl_jread_eq(text, &t[key], "week_first_day")) {
            int64_t v;
            if (bl_jread_int(text, &t[val], &v) && v >= 0 && v <= 6) first_day = (int)v;
        } else if (bl_jread_eq(text, &t[key], "breaks")) {
            breaks = breaks_parse(text, t, n, val);
        }
        i = bl_jread_skip(t, n, val);
    }
    // A schema from the future is read by nobody but its own version.
    if (schema < 1 || schema > SYNC_RULES_SCHEMA || !have_nominal) return;
    r->valid = true;
    r->active = have_active ? active : true;
    memcpy(r->nominal, nominal, sizeof(nominal));
    r->week_budget_min = budget;
    r->week_first_day = first_day;
    r->breaks = breaks;
}

// ---- the agent's record ----

void sync_rules_state_clear(SyncRulesState *s)
{
    for (int d = 0; d < 7; d++) s->written[d] = SYNC_RULES_NONE;
    bl_kv_file_init(&s->file, s->kept, sizeof(s->kept));
}

static void state_on_kv(void *ctx, const char *key, const char *value)
{
    SyncRulesState *s = ctx;
    if (!strcmp(key, "written")) {
        uint16_t w[7];
        const char *p = value;
        for (int d = 0; d < 7; d++) {
            char *end;
            const long v = strtol(p, &end, 10);
            if (end == p || v < 0 || v > 0xFFFF || (d < 6 && *end != ',')) return;
            w[d] = (uint16_t)v;
            if (d < 6) p = end + 1;
        }
        memcpy(s->written, w, sizeof(w));
    } else {
        bl_kv_keep(&s->file, key, value);
    }
}

void sync_rules_state_parse(SyncRulesState *s, const char *text, size_t len)
{
    sync_rules_state_clear(s);
    bl_kv_read(&s->file, text, len, state_on_kv, s);
    // A record from a newer schema is not ours to act on.
    if (s->file.schema > SYNC_RULES_STATE_SCHEMA)
        for (int d = 0; d < 7; d++) s->written[d] = SYNC_RULES_NONE;
}

bool sync_rules_state_may_write(const SyncRulesState *s)
{
    return bl_kv_may_rewrite(&s->file, SYNC_RULES_STATE_SCHEMA);
}

size_t sync_rules_state_write(const SyncRulesState *s, char *out, size_t cap)
{
    if (!sync_rules_state_may_write(s)) return 0;
    int n = snprintf(out, cap, "schema=%u\nwritten=%u,%u,%u,%u,%u,%u,%u\n", SYNC_RULES_STATE_SCHEMA, s->written[0],
                     s->written[1], s->written[2], s->written[3], s->written[4], s->written[5], s->written[6]);
    if (n <= 0 || (size_t)n >= cap) return 0;
    return bl_kv_write_kept(&s->file, out, cap, (size_t)n);
}

// ---- the rules ----

static uint16_t min16(uint16_t a, uint16_t b)
{
    return a < b ? a : b;
}

bool sync_rules_week(const SyncRules *r, const SyncRulesInput *in, SyncWeekPlan *p)
{
    memset(p, 0, sizeof(*p));
    if (!r->valid || !r->active || !r->week_budget_min) return false;
    SyncWeekInput w;
    memset(&w, 0, sizeof(w));
    w.budget_min = r->week_budget_min;
    w.nominal = r->nominal;
    w.first_day = r->week_first_day;
    w.today = in->date;
    w.spent_ok = in->spent_ok;
    w.spent_s = in->spent_s;
    w.ledger = in->ledger;
    w.journal_ok = in->journal_ok;
    memcpy(w.journal_s, in->journal_s, sizeof(w.journal_s));
    w.console = in->console;
    sync_week_plan(&w, p);
    return p->active;
}

void sync_rules_effective(const SyncRules *r, const SyncRulesInput *in, SyncBreaksState *breaks, uint16_t out[7])
{
    for (int d = 0; d < 7; d++) out[d] = r->valid ? r->nominal[d] : SYNC_RULES_NOLIMIT;
    // The weekly budget lowers the days it has to.
    SyncWeekPlan p;
    if (sync_rules_week(r, in, &p)) memcpy(out, p.effective, sizeof(p.effective));
    // Whatever a rule does, the effective week stays at or below the nominal one.
    if (r->valid)
        for (int d = 0; d < 7; d++) out[d] = min16(out[d], r->nominal[d]);
    // Extra time given today (by the parent, or by an order): on top of what the
    // rules leave, else the next reading would take it back.
    if (r->valid && r->active && in->extra_min && in->weekday >= 0 && in->weekday < 7 &&
        out[in->weekday] != SYNC_RULES_NOLIMIT) {
        const uint32_t v = (uint32_t)out[in->weekday] + in->extra_min;
        out[in->weekday] = (uint16_t)(v < SYNC_RULES_WIRE_NOLIMIT ? v : SYNC_RULES_WIRE_NOLIMIT - 1);
    }
    // The pauses: today's limit becomes the end of the block in progress, when
    // that is below the limit the other rules leave. Else they forget their block.
    const bool breaks_on = r->valid && r->active && r->breaks.enabled && in->breaks_ok && in->spent_ok &&
                           in->weekday >= 0 && in->weekday < 7 && in->at_s != 0;
    if (!breaks_on) {
        if (breaks) sync_breaks_reset(breaks);
        return;
    }
    if (!breaks) return;
    const uint16_t today = out[in->weekday];
    const SyncBreaksStep step = sync_breaks_step(
        breaks, &r->breaks, today == SYNC_RULES_NOLIMIT ? SYNC_BREAKS_DAY_MIN : today, in->spent_s, in->at_s);
    if (step.rule) out[in->weekday] = min16(out[in->weekday], (uint16_t)step.limit_min);
}

void sync_rules_plan(const SyncRules *r, const SyncRulesState *state, const uint16_t console[7], bool console_ok,
                     const uint16_t effective[7], SyncRulesPlan *out)
{
    memset(out, 0, sizeof(*out));
    out->why = "";
    if (!r->valid || !console_ok) return;
    for (int d = 0; d < 7; d++) {
        const bool ours = state->written[d] != SYNC_RULES_NONE && console[d] == state->written[d];
        // Switched off: the week the parent set. On: the effective one.
        const uint16_t want = r->active ? effective[d] : r->nominal[d];   // effective is already held to the nominal week (and today's extra time)
        if (console[d] == want) continue;
        // Above what the rules allow: lowered, whoever raised it (not once they
        // are off: the parent may have raised it). Below it: put back only when
        // the agent had lowered it, never a limit someone else set.
        const bool above = console[d] > want;
        if (above ? !r->active : !ours) continue;
        out->mask |= (uint8_t)(1u << d);
        out->days[d] = want;
        out->why = above ? "lower" : r->active ? "raise" : "restore";
    }
    out->write = out->mask != 0;
}

// Every member of rules.json but `skip`, as it was written (a newer
// version's too), into out[0..cap); *at is the text so far, "{" included.
static bool copy_but(const char *text, size_t len, const char *skip, char *out, size_t cap, size_t *at)
{
    BlJTok t[64];
    const int count = bl_jread_parse(text, len, t, 64);
    if (count < 1 || t[0].type != BlJ_Obj || cap < 3) return false;
    size_t n = 0;
    out[n++] = '{';
    for (int i = 1, k = 0; k < t[0].size; k++) {
        const int key = i;
        i = bl_jread_skip(t, count, i + 1);
        if (bl_jread_eq(text, &t[key], skip)) continue;
        if (n > 1) out[n++] = ',';
        const size_t m = bl_jread_member(text, t, count, key, out + n, cap - n);
        if (!m) return false;
        n += m;
    }
    *at = n;
    return true;
}

// Closes the object after a member (`member`, NULL: none) has been added.
static bool finish(char *out, size_t cap, size_t at, const char *member, size_t *n)
{
    if (member) {
        const size_t m = strlen(member);
        if (at + m + 3 > cap) return false;
        if (at > 1) out[at++] = ',';
        memcpy(out + at, member, m);
        at += m;
    }
    if (at + 2 > cap) return false;
    out[at++] = '}';
    out[at] = '\0';
    *n = at;
    return true;
}

bool sync_rules_set_breaks(const char *text, size_t len, const SyncBreaks *b, char *out, size_t cap, size_t *n)
{
    SyncRules r;
    sync_rules_parse(&r, text, len);
    if (!r.valid) return false;
    size_t at = 0;
    if (!copy_but(text, len, "breaks", out, cap, &at)) return false;
    char member[48];
    const bool set = b && sync_breaks_valid(b);
    if (set) snprintf(member, sizeof(member), "\"breaks\":{\"interval\":%d,\"pause\":%d}", b->interval_min, b->pause_min);
    return finish(out, cap, at, set ? member : NULL, n);
}

bool sync_rules_set_week_budget(const char *text, size_t len, uint16_t budget_min, char *out, size_t cap, size_t *n)
{
    SyncRules r;
    sync_rules_parse(&r, text, len);
    if (!r.valid || budget_min > SYNC_WEEK_BUDGET_MAX) return false;
    size_t at = 0;
    if (!copy_but(text, len, "week_budget_min", out, cap, &at)) return false;
    char member[32];
    if (budget_min) snprintf(member, sizeof(member), "\"week_budget_min\":%u", (unsigned)budget_min);
    return finish(out, cap, at, budget_min ? member : NULL, n);
}

void sync_rules_wrote(SyncRulesState *s, const SyncRules *r, const SyncRulesPlan *p)
{
    for (int d = 0; d < 7; d++) {
        if (!(p->mask & (1u << d))) continue;
        // Back at the nominal week: the day is the parent's again.
        s->written[d] = p->days[d] == r->nominal[d] ? SYNC_RULES_NONE : p->days[d];
    }
}
