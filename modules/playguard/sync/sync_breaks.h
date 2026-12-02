// sync_breaks — the eye-care pauses (PlayGuard#528): after I minutes of play in
// a row the console asks for a pause. The console only knows one limit per day,
// so the pause is a limit used as an alarm: the agent arms A = min(E, t0 + I)
// as the day's limit, E being the day's effective limit and t0 the play time at
// the start of the block. At t = A the console says time is up. A pause is the
// play time (1952) not moving for at least P minutes, whatever the reason
// (sleep, HOME menu, console off): the block starts again at t0 = t. Playing on
// past A starts a new block there (the reminder comes back I minutes later).
// When A reaches E the rule is gone: it is the day's limit, in the mode the
// parent set.
//
// This is the same rule as PlayGuard's action/break_logic (the app shows it,
// the agent applies it); a change to one is made to both. Pure: no allocation,
// no console call, no clock of its own (the caller gives the readings).
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_BREAKS_MIN_INTERVAL 2     // minutes of play in a row, least and most (PlayGuard offers under 5 only in developer mode)
#define SYNC_BREAKS_MAX_INTERVAL 240
#define SYNC_BREAKS_MIN_PAUSE    1     // minutes of rest, least and most
#define SYNC_BREAKS_MAX_PAUSE    60
#define SYNC_BREAKS_DAY_MIN      1440  // the console's "no limit", in minutes

// rules.json's "breaks": {"interval": 30, "pause": 5}, minutes both.
typedef struct {
    bool enabled;
    int  interval_min;
    int  pause_min;
} SyncBreaks;

// Usable: an interval and a pause in range, the pause shorter than the interval.
bool sync_breaks_valid(const SyncBreaks *b);

typedef enum {
    SyncBreaksEvent_None = 0,
    SyncBreaksEvent_Paused,      // a pause of at least P minutes: a new block starts
    SyncBreaksEvent_Continued,   // played on past the alarm: a new block starts there
    SyncBreaksEvent_NewDay,      // the play time went back (a new day): start again
} SyncBreaksEvent;

// What the rule remembers between two readings (kept in memory only: an agent
// that restarts begins a block where the play time is).
typedef struct {
    bool     started;
    uint32_t t0_s;        // play time at the start of the block
    uint32_t last_s;      // play time at the last reading
    uint64_t last_at_s;   // the clock at the last reading
    uint32_t idle_s;      // time the play time has not moved
    bool     rested;      // the pause was counted for this stretch of idleness
    SyncBreaksEvent last_event;   // what the last reading found, for the log
    bool     moving;      // the play time moved since the reading before (someone is playing)
    bool     rule;        // the block's alarm is below the day's limit (the pause is armed)
    uint32_t alarm_s;     // A, the end of the block, at the last reading
} SyncBreaksState;

typedef struct {
    SyncBreaksEvent event;
    bool            rule;        // the alarm is below the day's limit: the console is to be given limit_min
    uint32_t        alarm_s;     // A, the end of the block (the day's limit when no rule)
    uint32_t        limit_min;   // A as the console's limit, in whole minutes, rounded up
} SyncBreaksStep;

void sync_breaks_reset(SyncBreaksState *st);

// The next pause, for the state document (`breaks.next_ts`): the clock reading
// (`at_s`, as given to sync_breaks_step) at which the block in progress ends,
// while the pause is armed and the play time is moving. false: not known (no
// block, nobody playing, the day's limit comes first, or the alarm passed).
bool sync_breaks_next(const SyncBreaksState *st, uint64_t *at_s);

// One reading. `limit_min` is the day's effective limit E in minutes (1440 or
// more: none). `b` must be valid and enabled. `at_s` is a clock in seconds
// that sleep does not stop (the user clock): one that goes back counts as no
// time passed.
SyncBreaksStep sync_breaks_step(SyncBreaksState *st, const SyncBreaks *b, uint32_t limit_min, uint32_t played_s,
                                uint64_t at_s);

#ifdef __cplusplus
}
#endif
