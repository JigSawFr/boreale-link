// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "sync_breaks.h"

#include <string.h>

static uint32_t day_limit_s(uint32_t limit_min)
{
    return (limit_min < SYNC_BREAKS_DAY_MIN ? limit_min : SYNC_BREAKS_DAY_MIN) * 60u;
}

// A = min(E, t0 + I), in seconds.
static uint32_t alarm_for(uint32_t t0_s, const SyncBreaks *b, uint32_t limit_min)
{
    const uint64_t a = (uint64_t)t0_s + (uint64_t)b->interval_min * 60u;
    const uint32_t e = day_limit_s(limit_min);
    return a < e ? (uint32_t)a : e;
}

// The limit the console holds for the alarm: whole minutes, rounded up. The
// console speaks only once the play time reaches it, so a block is over (and
// the next one starts) only past that, not past the alarm's second.
static uint32_t alarm_limit_s(uint32_t alarm_s)
{
    return (alarm_s + 59u) / 60u * 60u;
}

static void begin_block(SyncBreaksState *st, uint32_t played_s)
{
    st->t0_s = played_s;
    st->idle_s = 0;
}

static SyncBreaksStep make(const SyncBreaksState *st, const SyncBreaks *b, uint32_t limit_min, SyncBreaksEvent ev)
{
    SyncBreaksStep out;
    out.event = ev;
    out.alarm_s = alarm_for(st->t0_s, b, limit_min);
    out.rule = out.alarm_s < day_limit_s(limit_min);
    out.limit_min = (out.alarm_s + 59u) / 60u;
    return out;
}

bool sync_breaks_valid(const SyncBreaks *b)
{
    return b->interval_min >= SYNC_BREAKS_MIN_INTERVAL && b->interval_min <= SYNC_BREAKS_MAX_INTERVAL &&
           b->pause_min >= SYNC_BREAKS_MIN_PAUSE && b->pause_min <= SYNC_BREAKS_MAX_PAUSE &&
           b->pause_min < b->interval_min;
}

void sync_breaks_reset(SyncBreaksState *st)
{
    memset(st, 0, sizeof(*st));
}

SyncBreaksStep sync_breaks_step(SyncBreaksState *st, const SyncBreaks *b, uint32_t limit_min, uint32_t played_s,
                                uint64_t at_s)
{
    SyncBreaksEvent ev = SyncBreaksEvent_None;
    if (!st->started) {
        st->started = true;
        begin_block(st, played_s);
        st->rested = false;
    } else if (played_s < st->last_s) {
        // The play time went back: a new day.
        begin_block(st, played_s);
        st->rested = false;
        st->moving = false;
        ev = SyncBreaksEvent_NewDay;
    } else {
        const uint64_t dt = at_s > st->last_at_s ? at_s - st->last_at_s : 0;
        st->moving = played_s != st->last_s;
        if (played_s == st->last_s) {
            const uint64_t idle = (uint64_t)st->idle_s + dt;
            st->idle_s = idle > UINT32_MAX ? UINT32_MAX : (uint32_t)idle;
            if (!st->rested && st->idle_s >= (uint32_t)b->pause_min * 60u) {
                st->rested = true;
                // A pause only matters when something was played since the last block began.
                if (played_s > st->t0_s) {
                    begin_block(st, played_s);
                    ev = SyncBreaksEvent_Paused;
                }
            }
        } else {
            st->idle_s = 0;
            st->rested = false;
            const uint32_t a = alarm_for(st->t0_s, b, limit_min);
            // Played on past the alarm, which is below the day's limit: the next one is I minutes on.
            if (a < day_limit_s(limit_min) && played_s > alarm_limit_s(a)) {
                begin_block(st, played_s);
                ev = SyncBreaksEvent_Continued;
            }
        }
    }
    st->last_s = played_s;
    st->last_at_s = at_s;
    st->last_event = ev;
    const SyncBreaksStep step = make(st, b, limit_min, ev);
    st->rule = step.rule;
    st->alarm_s = step.alarm_s;
    return step;
}

bool sync_breaks_next(const SyncBreaksState *st, uint64_t *at_s)
{
    if (!st->started || !st->rule || !st->moving || st->alarm_s < st->last_s) return false;
    *at_s = st->last_at_s + (st->alarm_s - st->last_s);
    return true;
}
