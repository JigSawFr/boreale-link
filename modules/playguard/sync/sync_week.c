// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "sync_week.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- local dates ----

static bool date_parts(const char *s, int *y, int *m, int *d)
{
    if (!s || strlen(s) != 10 || s[4] != '-' || s[7] != '-') return false;
    for (int i = 0; i < 10; i++)
        if (i != 4 && i != 7 && (s[i] < '0' || s[i] > '9')) return false;
    *y = (s[0] - '0') * 1000 + (s[1] - '0') * 100 + (s[2] - '0') * 10 + (s[3] - '0');
    *m = (s[5] - '0') * 10 + (s[6] - '0');
    *d = (s[8] - '0') * 10 + (s[9] - '0');
    if (*y < 1970 || *y > 2999 || *m < 1 || *m > 12 || *d < 1) return false;
    static const int mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    const bool leap = (*y % 4 == 0 && *y % 100 != 0) || *y % 400 == 0;
    return *d <= mdays[*m - 1] + (*m == 2 && leap ? 1 : 0);
}

// Days since 1970-01-01 (Howard Hinnant's days_from_civil).
static long days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    const long era = (y >= 0 ? y : y - 399) / 400;
    const long yoe = y - era * 400;
    const long doy = (153L * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil_from_days(long z, int *y, int *m, int *d)
{
    z += 719468;
    const long era = (z >= 0 ? z : z - 146096) / 146097;
    const long doe = z - era * 146097;
    const long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400 + (*m <= 2));
}

bool sync_week_date_valid(const char *date)
{
    int y, m, d;
    return date_parts(date, &y, &m, &d);
}

bool sync_week_date_add(const char *date, int delta, char out[11])
{
    int y, m, d;
    out[0] = '\0';
    if (!date_parts(date, &y, &m, &d)) return false;
    civil_from_days(days_from_civil(y, m, d) + delta, &y, &m, &d);
    if (y < 1970 || y > 2999) return false;
    // civil_from_days gives 1..12 and 1..31; say so, so that -Wformat-truncation
    // sees a two-digit month and day.
    if (m < 1 || m > 12 || d < 1 || d > 31) return false;
    snprintf(out, 11, "%04d-%02d-%02d", y, m, d);
    return true;
}

bool sync_week_date_diff(const char *a, const char *b, int *days)
{
    int ya, ma, da, yb, mb, db;
    if (!date_parts(a, &ya, &ma, &da) || !date_parts(b, &yb, &mb, &db)) return false;
    *days = (int)(days_from_civil(yb, mb, db) - days_from_civil(ya, ma, da));
    return true;
}

int sync_week_weekday(const char *date)
{
    int y, m, d;
    if (!date_parts(date, &y, &m, &d)) return -1;
    const long z = days_from_civil(y, m, d);   // 1970-01-01 was a Thursday
    return (int)(((z % 7) + 7 + 4) % 7);
}

int sync_week_place(int wday, int first)
{
    return ((wday - first) % 7 + 7) % 7;
}

int sync_week_day_at(int place, int first)
{
    return ((first + place) % 7 + 7) % 7;
}

// ---- the day ledger ----

void sync_week_ledger_clear(SyncWeekLedger *l)
{
    l->n = 0;
    bl_kv_file_init(&l->file, l->kept, sizeof(l->kept));
}

SyncWeekNote sync_week_ledger_note(SyncWeekLedger *l, const char *date, uint32_t seconds)
{
    if (!sync_week_date_valid(date)) return SyncWeekNote_Same;
    for (size_t i = 0; i < l->n; i++) {
        if (strcmp(l->days[i].date, date)) continue;
        if (seconds <= l->days[i].seconds) return SyncWeekNote_Same;
        l->days[i].seconds = seconds;
        return SyncWeekNote_Raised;
    }
    // A new date, in its place (sorted); when full, the oldest goes.
    if (l->n == SYNC_WEEK_LEDGER_KEEP) {
        if (strcmp(date, l->days[0].date) < 0) return SyncWeekNote_Same;   // older than all it keeps
        memmove(&l->days[0], &l->days[1], (l->n - 1) * sizeof(l->days[0]));
        l->n--;
    }
    size_t at = l->n;
    while (at > 0 && strcmp(l->days[at - 1].date, date) > 0) at--;
    memmove(&l->days[at + 1], &l->days[at], (l->n - at) * sizeof(l->days[0]));
    memcpy(l->days[at].date, date, 11);
    l->days[at].seconds = seconds;
    l->n++;
    return SyncWeekNote_NewDate;
}

uint32_t sync_week_ledger_seconds(const SyncWeekLedger *l, const char *date)
{
    if (!l || !date) return 0;
    for (size_t i = 0; i < l->n; i++)
        if (!strcmp(l->days[i].date, date)) return l->days[i].seconds;
    return 0;
}

static void ledger_on_kv(void *ctx, const char *key, const char *value)
{
    SyncWeekLedger *l = ctx;
    if (sync_week_date_valid(key)) {
        char *end;
        const long v = strtol(value, &end, 10);
        if (end != value && *end == '\0' && v >= 0 && v <= 86400L * 2) {
            sync_week_ledger_note(l, key, (uint32_t)v);
            return;
        }
    }
    bl_kv_keep(&l->file, key, value);
}

void sync_week_ledger_parse(SyncWeekLedger *l, const char *text, size_t len)
{
    sync_week_ledger_clear(l);
    bl_kv_read(&l->file, text, len, ledger_on_kv, l);
    // A ledger from a newer schema is read as empty: it is not ours to count.
    if (l->file.schema > SYNC_WEEK_LEDGER_SCHEMA) l->n = 0;
}

bool sync_week_ledger_may_write(const SyncWeekLedger *l)
{
    return bl_kv_may_rewrite(&l->file, SYNC_WEEK_LEDGER_SCHEMA);
}

size_t sync_week_ledger_write(const SyncWeekLedger *l, char *out, size_t cap)
{
    if (!sync_week_ledger_may_write(l)) return 0;
    int n = snprintf(out, cap, "schema=%u\n", SYNC_WEEK_LEDGER_SCHEMA);
    if (n <= 0 || (size_t)n >= cap) return 0;
    size_t len = (size_t)n;
    for (size_t i = 0; i < l->n; i++) {
        n = snprintf(out + len, cap - len, "%s=%lu\n", l->days[i].date, (unsigned long)l->days[i].seconds);
        if (n <= 0 || (size_t)n >= cap - len) return 0;
        len += (size_t)n;
    }
    return bl_kv_write_kept(&l->file, out, cap, len);
}

// ---- the week ----

static uint32_t journal_seconds(const SyncWeekInput *in, const char *date)
{
    int back;
    if (!in->journal_ok || !sync_week_date_diff(date, in->today, &back)) return 0;
    return back >= 0 && back < SYNC_WEEK_JOURNAL_DAYS ? in->journal_s[back] : 0;
}

static uint32_t max32(uint32_t a, uint32_t b)
{
    return a > b ? a : b;
}

static uint16_t min16u(uint32_t a, uint32_t b)
{
    return (uint16_t)(a < b ? a : b);
}

void sync_week_plan(const SyncWeekInput *in, SyncWeekPlan *p)
{
    memset(p, 0, sizeof(*p));
    for (int d = 0; d < 7; d++) p->effective[d] = min16u(in->nominal[d], SYNC_WEEK_NOLIMIT);
    if (in->budget_min == 0) return;

    // The date the rules count from: never before one the ledger has seen, so
    // a clock set back cannot give the week's budget back.
    char day[11] = "";
    char newest[11] = "";   // the newest date the ledger has seen (a copy: always 11 bytes)
    if (in->ledger)
        for (size_t i = 0; i < in->ledger->n; i++)
            if (strcmp(in->ledger->days[i].date, newest) > 0) memcpy(newest, in->ledger->days[i].date, 11);
    if (sync_week_date_valid(in->today)) memcpy(day, in->today, 11);
    else if (newest[0]) memcpy(day, newest, 11);
    else return;   // no date at all
    if (newest[0] && strcmp(day, newest) < 0) {
        memcpy(day, newest, 11);
        p->clock_back = true;
    }

    const int first = in->first_day >= 0 && in->first_day <= 6 ? in->first_day : 1;
    const int place = sync_week_place(sync_week_weekday(day), first);
    if (!sync_week_date_add(day, -place, p->week_start)) return;

    const uint32_t budget_s = (uint32_t)(in->budget_min < SYNC_WEEK_BUDGET_MAX ? in->budget_min : SYNC_WEEK_BUDGET_MAX) * 60u;

    // W: the days of this week before today, the larger of the ledger and the
    // play log: never more than the budget is given back.
    uint32_t before = 0;
    for (int i = 0; i < place; i++) {
        char d[11];
        sync_week_date_add(p->week_start, i, d);
        before += max32(sync_week_ledger_seconds(in->ledger, d), journal_seconds(in, d));
    }
    // Today: the counter, and what the ledger already holds for the date (the
    // console zeroes its counter when the clock is changed).
    uint32_t today = sync_week_ledger_seconds(in->ledger, day);
    if (in->spent_ok) today = max32(today, in->spent_s);
    p->played_before_s = before;
    p->played_week_s = before + today;

    const uint32_t left_before_s = budget_s > before ? budget_s - before : 0;
    const uint32_t left_now_s = budget_s > p->played_week_s ? budget_s - p->played_week_s : 0;
    p->left_min = (int)(left_now_s / 60u);
    p->exhausted = left_now_s < 60u;
    p->active = true;

    for (int i = 0; i < 7; i++) {
        const int d = sync_week_day_at(i, first);
        const uint32_t nominal = min16u(in->nominal[d], SYNC_WEEK_NOLIMIT);
        uint32_t v;
        if (i < place) v = nominal;                                        // gone by: back next week
        else if (i == place) v = nominal < left_before_s / 60u ? nominal : left_before_s / 60u;
        else v = nominal < left_now_s / 60u ? nominal : left_now_s / 60u;   // to come: written ahead
        // A day to come is rewritten only once its limit falls by a step
        // (or rises at all): what the console holds is kept below that.
        if (i > place && in->console && in->console[d] <= nominal && in->console[d] > v &&
            in->console[d] - v < SYNC_WEEK_AHEAD_STEP_MIN)
            v = in->console[d];
        p->effective[d] = (uint16_t)v;
    }
}
