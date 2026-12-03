// sync_apply — an order received on `<prefix>/<id>/<entity>/set` turned into
// a SyncIntent, checked and bounded. Payloads are plain scalars ("90", "ON",
// "21:30", a profile name): there is no JSON on the order side, so nothing to
// parse that could surprise. There is deliberately no intent that deletes
// parental controls, unlinks the companion app, or reads or changes the PIN:
// the host tests check every entity the parser accepts.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_ENTITY_MAX   40
#define SYNC_PAYLOAD_MAX  96
#define SYNC_PROFILE_MAX  33

// A day's limit on the wire: 0..1440 minutes, 1440 meaning "no limit".
#define SYNC_NO_LIMIT_MIN 1440u

typedef enum {
    SyncIntent_None = 0,
    // Play timer (need remote_timer_writes).
    SyncIntent_LimitDay,        // day, minutes (and days[day], mask)
    SyncIntent_LimitUniform,    // minutes (and days, mask 0x7F)
    SyncIntent_LimitsWeek,      // days, mask (several limit orders merged give a partial week)
    SyncIntent_LimitToday,      // minutes
    SyncIntent_RemoveLimit,
    SyncIntent_ConsoleLock,     // on
    SyncIntent_BonusTime,       // minutes
    SyncIntent_StopToday,
    SyncIntent_Unlock,          // on = unlocked
    SyncIntent_Alarm,           // on = the "time's up" alarm sounds
    SyncIntent_BedtimeEnabled,  // on
    SyncIntent_Bedtime,         // hour, minute: the alarm
    SyncIntent_BedtimeEnd,      // hour, minute: allowed again
    SyncIntent_Profile,         // profile
    SyncIntent_BreakInterval,   // minutes of play in a row between two pauses, 0 = no pauses
    SyncIntent_BreakPause,      // minutes of rest that count as a pause
    SyncIntent_WeekBudget,      // minutes of play in the week, 0 = no weekly budget
    // Restrictions and locking (no unlock involved).
    SyncIntent_LockNow,
    SyncIntent_Level,           // level (PctlSafetyLevel)
    SyncIntent_Vr,              // on = restricted
    SyncIntent_Sns,             // on = posting restricted (custom level only)
    SyncIntent_Comm,            // on = communication restricted (custom level only)
    // Handled by the engine or the host, not the console.
    SyncIntent_SyncNow,
    SyncIntent_ExportReport,
    SyncIntent_Discovery,       // on
} SyncIntentKind;

typedef struct {
    SyncIntentKind kind;
    int            day;          // 0 = Sunday
    uint16_t       minutes;      // limits: PT_DAY_NOLIMIT (0xFFFF) for "no limit"
    uint16_t       days[7];      // Sunday first, PT_DAY_NOLIMIT for "no limit"
    uint8_t        mask;         // the days of `days` that are set (bit 0 = Sunday)
    bool           on;
    uint8_t        hour, minute;
    uint32_t       level;
    char           profile[SYNC_PROFILE_MAX];
} SyncIntent;

typedef enum {
    SyncReason_None = 0,             // applied
    SyncReason_UnknownEntity,
    SyncReason_Invalid,              // the payload is not what the entity takes
    SyncReason_OutOfRange,
    SyncReason_PolicyOff,            // the link is set to publish only
    SyncReason_TimerWritesDisabled,  // remote_timer_writes is off
    SyncReason_ReadOnly,             // PlayGuard's read-only mode (untested firmware)
    SyncReason_NotConfirmed,         // declined on the console, or the PIN was not entered
    SyncReason_Gated,                // the timer counts down and could not be unlocked
    SyncReason_UnlockFailed,
    SyncReason_NotCustom,            // a custom restriction outside the custom level
    SyncReason_NoSuchProfile,
    SyncReason_NoLimitToday,         // extra time needs a limit today
    SyncReason_ConsoleLocked,        // extra time / no more play while the console lock is on
    SyncReason_Unsupported,          // firmware, or a bedtime the block does not hold as reported
    SyncReason_BedtimeOff,           // the end of the bedtime needs the bedtime on
    SyncReason_PctlError,            // the console refused; see rc
    SyncReason_Waiting,              // kept for PlayGuard to confirm (policy "ask")
    SyncReason_Busy,                 // PlayGuard could not take it now; try again
    SyncReason_BreaksOff,            // the pause's length needs the pauses on
    SyncReason_NoRules,              // the pauses and the weekly budget are kept in rules.json, which is not there (or not readable)
    SyncReason_Expired,              // a retained one-shot order (extra time, a press) older than the delay: ignored, cleared on the broker
} SyncReason;

// Bytes of `payload` (not NUL-terminated) for `entity`. On success *out is
// filled; otherwise the reason (UnknownEntity, Invalid, OutOfRange).
SyncReason sync_apply_parse(const char *entity, const char *payload, size_t len, SyncIntent *out);

// The intent changes the play timer or unlocks: it needs remote_timer_writes.
bool sync_intent_needs_timer_writes(SyncIntentKind kind);
// The intent is carried out on the console (sync_exec), not by the engine or
// the host (SyncNow, Discovery, ExportReport).
bool sync_intent_on_console(SyncIntentKind kind);
// Whether the intent changes nothing on the console (SyncNow, ExportReport).
bool sync_intent_harmless(SyncIntentKind kind);

// The intent changes the eye-care pauses (rules.json's `breaks`), not the
// console: the host writes them (sync_rules_set_breaks).
bool sync_intent_is_breaks(SyncIntentKind kind);
// The same for the weekly budget (rules.json's `week_budget_min`).
bool sync_intent_is_week_budget(SyncIntentKind kind);

// ---- the order's envelope and its shelf life ----
//
// An order is either plain text (the scalars above: the original form, always
// accepted) or a versioned JSON object, which carries when it was sent:
//
//     {"schema":1,"ts":1764797000,"value":"45"}
//
// `ts` is POSIX seconds on the sender's clock, `value` the plain text above
// (a string, or a number written as is), unknown members are skipped. A
// `schema` above SYNC_ORDER_SCHEMA is not read (Invalid, never guessed at);
// an object without `schema` or `value` is Invalid; text that is not a JSON
// object at all is taken as plain text.
#define SYNC_ORDER_SCHEMA         1
// How long a retained one-shot order waits for its console, in minutes
// (sync.conf's `order_ttl_min`; 0 = it never expires).
#define SYNC_ORDER_TTL_MIN        30
#define SYNC_ORDER_TTL_MAX        1440
// The console's clock may be off from the sender's: an order is kept this
// many seconds longer than its delay, and one stamped in the console's future
// is fresh.
#define SYNC_ORDER_SKEW_S         300

typedef struct {
    int     schema;   // 0 plain text, else the envelope's
    int64_t ts;       // POSIX seconds the sender stamped, 0 none
} SyncOrderMeta;

// Splits `payload` into the plain text for sync_apply_parse (into `value`,
// '\0' ended, `cap` bytes) and its envelope. None, or Invalid (see above, or
// when `value` does not fit).
SyncReason sync_order_unwrap(const char *payload, size_t len, char *value, size_t cap, SyncOrderMeta *meta);
// The intent is a one-shot that adds up when it is repeated or comes late
// (extra time, no more play today, lock now, a button press): the ones a
// retained order must not carry over a long absence. Settings (limits, the
// bedtime, switches) are not: they stay retained, without delay.
bool sync_intent_is_one_shot(SyncIntentKind kind);
// A one-shot order stamped `ts` is too old at `now_posix` (the console's
// clock, 0 when unknown) for a delay of `ttl_min` minutes. Never when the
// order has no stamp, the delay is 0, the clock is unknown, or the stamp is
// not in the past (the clocks differ: it is fresh).
bool sync_order_expired(uint64_t now_posix, int64_t ts, uint32_t ttl_min);

// "out_of_range" …, as the protocol names them.
const char *sync_reason_name(SyncReason r);

#ifdef __cplusplus
}
#endif
