// sync_apply: an order's envelope and its shelf life. Plain text stays the
// original form; a versioned JSON object carries the time it was sent, read
// only up to the schema this version knows, with unknown members skipped. A
// retained one-shot order too old for its delay is expired, within the
// tolerance for the console's clock; settings never are. sync.conf's
// `order_ttl_min` is read and written back.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <string.h>

#include "check.h"
#include "sync_apply.h"
#include "sync_conf.h"

static SyncReason unwrap(const char *payload, char *value, SyncOrderMeta *m)
{
    return sync_order_unwrap(payload, strlen(payload), value, SYNC_PAYLOAD_MAX, m);
}

static void test_plain(void)
{
    char v[SYNC_PAYLOAD_MAX];
    SyncOrderMeta m;
    CHECK(unwrap("45", v, &m) == SyncReason_None && !strcmp(v, "45") && m.schema == 0 && m.ts == 0);
    CHECK(unwrap("PRESS", v, &m) == SyncReason_None && !strcmp(v, "PRESS"));
    CHECK(unwrap("1440,60,60,60,60,60,1440", v, &m) == SyncReason_None && !strcmp(v, "1440,60,60,60,60,60,1440"));
    CHECK(unwrap("", v, &m) == SyncReason_None && !strcmp(v, ""));
    // Not a JSON object: still the text it always was.
    CHECK(unwrap("{not json", v, &m) == SyncReason_None && !strcmp(v, "{not json") && m.schema == 0);
    CHECK(unwrap("[1,2]", v, &m) == SyncReason_None && !strcmp(v, "[1,2]"));
}

static void test_envelope(void)
{
    char v[SYNC_PAYLOAD_MAX];
    SyncOrderMeta m;
    CHECK(unwrap("{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}", v, &m) == SyncReason_None);
    CHECK(!strcmp(v, "45") && m.schema == 1 && m.ts == 1764797000);
    // A number, members in another order, spaces, unknown members of any shape.
    CHECK(unwrap(" {\"value\": 45 ,\"x\":{\"a\":[1,2]},\"ts\":1764797000,\"schema\":1,\"note\":\"hi\"}", v, &m) == SyncReason_None);
    CHECK(!strcmp(v, "45") && m.ts == 1764797000);
    CHECK(unwrap("{\"schema\":1,\"value\":\"PRESS\"}", v, &m) == SyncReason_None && !strcmp(v, "PRESS") && m.schema == 1 && m.ts == 0);
    // No usable stamp: none.
    CHECK(unwrap("{\"schema\":1,\"ts\":-5,\"value\":\"30\"}", v, &m) == SyncReason_None && m.ts == 0);
    // The value feeds the parser as before.
    SyncIntent in;
    CHECK(unwrap("{\"schema\":1,\"ts\":1,\"value\":\"45\"}", v, &m) == SyncReason_None);
    CHECK(sync_apply_parse("add_bonus_time", v, strlen(v), &in) == SyncReason_None && in.kind == SyncIntent_BonusTime && in.minutes == 45);
}

static void test_refused(void)
{
    char v[SYNC_PAYLOAD_MAX];
    SyncOrderMeta m;
    // A newer schema is not read, whatever it holds.
    CHECK(unwrap("{\"schema\":2,\"ts\":1764797000,\"value\":\"45\"}", v, &m) == SyncReason_Invalid && m.schema == 2);
    CHECK(unwrap("{\"schema\":9999999999,\"value\":\"45\"}", v, &m) == SyncReason_Invalid);
    // An object that is not an order.
    CHECK(unwrap("{\"ts\":1764797000,\"value\":\"45\"}", v, &m) == SyncReason_Invalid);          // no schema
    CHECK(unwrap("{\"schema\":1,\"ts\":1764797000}", v, &m) == SyncReason_Invalid);              // no value
    CHECK(unwrap("{\"schema\":0,\"value\":\"45\"}", v, &m) == SyncReason_Invalid);
    CHECK(unwrap("{\"schema\":1,\"value\":[1]}", v, &m) == SyncReason_Invalid);
    CHECK(unwrap("{\"schema\":\"1\",\"value\":\"45\"}", v, &m) == SyncReason_Invalid);
    CHECK(unwrap("{\"schema\":1,\"ts\":1.5,\"value\":\"45\"}", v, &m) == SyncReason_Invalid);
    // Too big for the caller's buffer.
    char small[4];
    CHECK(sync_order_unwrap("{\"schema\":1,\"value\":\"12345\"}", 28, small, sizeof(small), &m) == SyncReason_Invalid);
    CHECK(sync_order_unwrap("12345", 5, small, sizeof(small), &m) == SyncReason_Invalid);
}

static void test_expiry(void)
{
    const int64_t ts = 1764797000;
    const uint64_t t0 = (uint64_t)ts;
    // 30 minutes, then the clock's tolerance.
    CHECK(!sync_order_expired(t0, ts, 30));
    CHECK(!sync_order_expired(t0 + 30 * 60, ts, 30));
    CHECK(!sync_order_expired(t0 + 30 * 60 + SYNC_ORDER_SKEW_S, ts, 30));
    CHECK(sync_order_expired(t0 + 30 * 60 + SYNC_ORDER_SKEW_S + 1, ts, 30));
    CHECK(sync_order_expired(t0 + 3 * 86400, ts, 30));   // delivered days later
    // The delay is a setting.
    CHECK(!sync_order_expired(t0 + 40 * 60, ts, 60));
    CHECK(sync_order_expired(t0 + 70 * 60, ts, 60));
    CHECK(!sync_order_expired(t0 + 3 * 86400, ts, 0));   // 0: never
    // Not enough to judge: kept (the old behaviour).
    CHECK(!sync_order_expired(t0 + 3 * 86400, 0, 30));   // no stamp
    CHECK(!sync_order_expired(0, ts, 30));               // the console's clock is unknown
    // The console's clock behind the sender's: the order is in its future, fresh.
    CHECK(!sync_order_expired(t0 - 7200, ts, 30));
    // A few minutes the other way is within the tolerance.
    CHECK(!sync_order_expired(t0 + 30 * 60 + 200, ts, 30));
}

static void test_one_shots(void)
{
    CHECK(sync_intent_is_one_shot(SyncIntent_BonusTime) && sync_intent_is_one_shot(SyncIntent_StopToday));
    CHECK(sync_intent_is_one_shot(SyncIntent_LockNow) && sync_intent_is_one_shot(SyncIntent_SyncNow));
    CHECK(sync_intent_is_one_shot(SyncIntent_ExportReport));
    // Settings stay retained, without a delay.
    const SyncIntentKind settings[] = { SyncIntent_LimitDay, SyncIntent_LimitUniform, SyncIntent_LimitsWeek,
                                        SyncIntent_LimitToday, SyncIntent_RemoveLimit, SyncIntent_ConsoleLock,
                                        SyncIntent_Alarm, SyncIntent_BedtimeEnabled, SyncIntent_Bedtime,
                                        SyncIntent_BedtimeEnd, SyncIntent_Profile, SyncIntent_BreakInterval,
                                        SyncIntent_BreakPause, SyncIntent_WeekBudget, SyncIntent_Level,
                                        SyncIntent_Vr, SyncIntent_Sns, SyncIntent_Comm, SyncIntent_Discovery,
                                        SyncIntent_None };
    for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) CHECK(!sync_intent_is_one_shot(settings[i]));
    // The entities of the one-shots, as the parser sees them.
    SyncIntent in;
    const char *const shots[] = { "add_bonus_time", "add_bonus_time_15", "add_bonus_time_30", "add_bonus_time_60",
                                  "stop_today", "lock_now", "sync_now", "export_report" };
    for (size_t i = 0; i < sizeof(shots) / sizeof(shots[0]); i++) {
        const char *payload = !strcmp(shots[i], "add_bonus_time") ? "45" : "PRESS";
        CHECK(sync_apply_parse(shots[i], payload, strlen(payload), &in) == SyncReason_None);
        CHECK(sync_intent_is_one_shot(in.kind));
    }
    CHECK(sync_apply_parse("limit_mon", "60", 2, &in) == SyncReason_None && !sync_intent_is_one_shot(in.kind));
    CHECK(sync_apply_parse("console_lock", "ON", 2, &in) == SyncReason_None && !sync_intent_is_one_shot(in.kind));
    CHECK(!strcmp(sync_reason_name(SyncReason_Expired), "expired"));
}

static void test_conf(void)
{
    SyncConf c;
    sync_conf_defaults(&c);
    CHECK(c.order_ttl_min == SYNC_ORDER_TTL_MIN);
    const char *file = "schema=3\norder_ttl_min=10\nfuture_key=1\n";
    CHECK(sync_conf_parse(&c, file, strlen(file)) && c.order_ttl_min == 10);
    char out[1024];
    CHECK(sync_conf_write(&c, out, sizeof(out)) > 0 && strstr(out, "order_ttl_min=10\n") && strstr(out, "future_key=1"));
    SyncConf d;
    sync_conf_defaults(&d);
    const char *zero = "order_ttl_min=0\n";
    CHECK(sync_conf_parse(&d, zero, strlen(zero)) && d.order_ttl_min == 0);   // never expires
    const char *bad = "order_ttl_min=soon\n";
    sync_conf_defaults(&d);
    sync_conf_parse(&d, bad, strlen(bad));
    CHECK(d.order_ttl_min == SYNC_ORDER_TTL_MIN);
    const char *big = "order_ttl_min=9999\n";
    sync_conf_parse(&d, big, strlen(big));
    CHECK(d.order_ttl_min == SYNC_ORDER_TTL_MIN);
}

int main(void)
{
    test_plain();
    test_envelope();
    test_refused();
    test_expiry();
    test_one_shots();
    test_conf();
    return CHECK_DONE("orders: envelope and expiry assertions passed");
}
