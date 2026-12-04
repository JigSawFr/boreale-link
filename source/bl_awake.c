// bl_awake — see bl_awake.h.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_awake.h"

void bl_awake_init(BlAwake *a)
{
    a->slept_ms = 0;
    a->prev_ms = 0;
    a->gap_ms = 0;
    a->woke_ms = 0;
}

uint64_t bl_awake_tick(BlAwake *a, uint64_t now_ms, uint32_t period_ms, uint32_t gap_ms)
{
    uint64_t slept = 0;
    a->gap_ms = 0;
    if (a->prev_ms && now_ms > a->prev_ms) {
        const uint64_t dt = now_ms - a->prev_ms;
        if (dt > period_ms) a->gap_ms = dt - period_ms;
        if (dt > (uint64_t)period_ms + gap_ms) slept = dt - period_ms;
    }
    a->prev_ms = now_ms;
    if (slept) {
        a->slept_ms += slept;
        a->woke_ms = now_ms;
    }
    return slept;
}

uint64_t bl_awake_last_gap(const BlAwake *a)
{
    return a->gap_ms;
}

uint64_t bl_awake_unseen(const BlAwake *a, uint64_t blocked_ms, uint64_t total_at_start, uint32_t min_ms)
{
    const uint64_t unseen = bl_awake_span(a, 0, blocked_ms, total_at_start);
    return unseen >= min_ms ? unseen : 0;
}

bool bl_awake_recent(const BlAwake *a, uint64_t now_ms, uint32_t grace_ms)
{
    const uint64_t woke = a->woke_ms;
    return woke && now_ms >= woke && now_ms - woke < grace_ms;
}

uint64_t bl_awake_total(const BlAwake *a)
{
    return a->slept_ms;
}

uint64_t bl_awake_span(const BlAwake *a, uint64_t start_ms, uint64_t now_ms, uint64_t total_at_start)
{
    if (now_ms <= start_ms) return 0;
    const uint64_t span = now_ms - start_ms;
    const uint64_t total = a->slept_ms;
    const uint64_t slept = total > total_at_start ? total - total_at_start : 0;
    return slept >= span ? 0 : span - slept;
}
