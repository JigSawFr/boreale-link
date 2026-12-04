// bl_awake — time slept through, so a wait is measured on awake time only.
// The console's monotonic clock keeps running while it sleeps, and the threads
// stop: a call to a service that blocks around a sleep then "took" the whole
// night. A ticker thread that runs on a short period (the agent's watchdog,
// every 5 s) sees the sleep as a round that came far later than it should:
// bl_awake_tick() adds that surplus to a ledger, and a reader of that ledger
// takes what was slept from any span it measures. Plain C, no allocation;
// one writer (the ticker), any number of readers.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    volatile uint64_t slept_ms;   // all the time slept through since start
    uint64_t prev_ms;             // the ticker's last round (0: none yet)
    uint64_t gap_ms;              // the delay of the last round beyond its period (0: on time)
    volatile uint64_t woke_ms;    // the round that saw the last sleep end (0: none yet)
} BlAwake;

// How long after a wake what the network and the services do is expected
// (the link, DNS and the services come back one after the other): a failure
// in this window is told in Info or Debug, not as a warning.
#define BL_AWAKE_GRACE_MS 120000u

void bl_awake_init(BlAwake *a);

// A round of the ticker at `now_ms`, one expected every `period_ms`. A round
// later than period_ms + gap_ms after the last one is a sleep: the surplus
// (the delay beyond the period) is added to the ledger. Returns the time
// slept through in this round (0 when awake), for a log line.
uint64_t bl_awake_tick(BlAwake *a, uint64_t now_ms, uint32_t period_ms, uint32_t gap_ms);

// The delay of the last round beyond its period, slept or not: what the
// threshold was compared with, for a Debug line (a sleep the ticker did not
// see shows as a gap under the threshold, or as none).
uint64_t bl_awake_last_gap(const BlAwake *a);

// A call blocked `blocked_ms` (raw, from its start to its return) of which the
// ledger accounts for what it slept since `total_at_start`. Some sleeps keep
// the threads running (the network comes back, the link connects again) and
// only block the console's services: no round of the ticker is late, so the
// ledger sees nothing. Returns the time blocked that the ledger did not see,
// when it is at least `min_ms`, else 0.
uint64_t bl_awake_unseen(const BlAwake *a, uint64_t blocked_ms, uint64_t total_at_start, uint32_t min_ms);
// True when a sleep ended less than `grace_ms` before `now_ms` (seen by the
// ticker, so up to one round late).
bool bl_awake_recent(const BlAwake *a, uint64_t now_ms, uint32_t grace_ms);

// The ledger now, to keep at the start of a span.
uint64_t bl_awake_total(const BlAwake *a);

// The length of the span from `start_ms` to `now_ms` without what was slept
// through in it: `total_at_start` is bl_awake_total() read at the start. Never
// negative, and never more than the span itself.
uint64_t bl_awake_span(const BlAwake *a, uint64_t start_ms, uint64_t now_ms, uint64_t total_at_start);

#ifdef __cplusplus
}
#endif
