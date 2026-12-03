// Host tests for the sync engine's orders against the session tests' fake
// broker: a retained order is delivered when the console comes back, and an
// additive one (extra time, a press) that waited longer than its delay is
// not carried out, is cleared on the broker and is reported as expired; a
// live one, a setting and a plain-text one are not touched; the delay and the
// console's clock tolerance hold.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "check.h"
#include <stdio.h>
#include <string.h>

#include "../session/fake_broker.h"
#include "sync_engine.h"
#include "sync_entities.h"
#include "sync_state.h"

#define BASE "boreale/0a1b2c3d"
#define SET(e) BASE "/playguard/" e "/set"

// The engine's neighbours that need the console's service layer (libnx) are
// replaced by the few lines it uses of them: the topics as sync_discovery.c
// maps them, and a event document with what these tests read.
bool sync_topic_is_device(const char *sub)
{
    return !strcmp(sub, "availability") || !strcmp(sub, "capabilities") || !strcmp(sub, "system") ||
           !strcmp(sub, "integration") || !strcmp(sub, "notices") || !strncmp(sub, "icon/", 5);
}

size_t sync_topic_sub(const char *sub, char *out, size_t cap)
{
    const int n = sync_topic_is_device(sub) ? snprintf(out, cap, "%s", sub) : snprintf(out, cap, SYNC_MODULE "/%s", sub);
    return n < 0 || (size_t)n >= cap ? 0 : (size_t)n;
}

size_t sync_discovery_topic(const SyncConf *conf, char *out, size_t cap)
{
    (void)conf; (void)out; (void)cap;
    return 0;   // no discovery: nothing to publish or clear
}

size_t sync_discovery_build(const SyncDiscovery *d, char *out, size_t cap)
{
    (void)d; (void)out; (void)cap;
    return 0;
}

const SyncEntity *sync_entities(size_t *count)
{
    *count = 0;
    return NULL;
}

size_t sync_capabilities_build(const char *sw_version, bool playguard, const SyncRelayModule *relayed, size_t n_relayed,
                               char *out, size_t cap)
{
    (void)sw_version; (void)playguard; (void)relayed; (void)n_relayed;
    return (size_t)snprintf(out, cap, "{}");
}

size_t sync_event_build(const char *source, uint64_t ts, const char *event_type, const char *entity, const char *payload,
                        SyncReason reason, bool rc_set, uint32_t rc, char *out, size_t cap)
{
    (void)source; (void)ts; (void)payload; (void)rc_set; (void)rc;
    return (size_t)snprintf(out, cap, "{\"type\":\"%s\",\"entity\":\"%s\",\"reason\":\"%s\"}", event_type, entity,
                            sync_reason_name(reason));
}

size_t sync_notice_build(const char *source, uint64_t ts, const SyncNotice *n, char *out, size_t cap)
{
    (void)source; (void)ts; (void)n; (void)out; (void)cap;
    return 0;
}

static struct {
    uint64_t posix;       // the console's clock (0 unknown)
    int      orders;
    char     entity[SYNC_ENTITY_MAX], payload[SYNC_PAYLOAD_MAX];
    bool     retained;
} host;

static size_t h_state(void *ctx, char *out, size_t cap)
{
    (void)ctx; (void)out; (void)cap;
    return 0;
}

static bool h_order(void *ctx, uint32_t id, const SyncIntent *in, const char *entity, const char *payload, bool retained,
                    SyncOutcome *out)
{
    (void)ctx; (void)id; (void)in;
    host.orders++;
    snprintf(host.entity, sizeof(host.entity), "%s", entity);
    snprintf(host.payload, sizeof(host.payload), "%s", payload);
    host.retained = retained;
    out->applied = true;
    return true;
}

static uint64_t h_posix(void *ctx)
{
    (void)ctx;
    return host.posix;
}

static SyncEngine eng;
static SyncConf   conf;

static void setup(uint64_t posix, unsigned ttl_min)
{
    broker_reset();
    memset(&host, 0, sizeof(host));
    host.posix = posix;
    sync_conf_defaults(&conf);
    conf.enabled = true;
    conf.policy = SyncPolicy_Auto;
    snprintf(conf.host, sizeof(conf.host), "broker.lan");
    snprintf(conf.username, sizeof(conf.username), "parent");
    snprintf(conf.console_id, sizeof(conf.console_id), "0a1b2c3d");
    conf.order_ttl_min = (uint16_t)ttl_min;
}

static void start(void)
{
    const BlIo io = { NULL, io_open, io_write, io_read, io_close };
    const SyncHost h = { .state = h_state, .order = h_order, .now_posix = h_posix };
    sync_engine_init(&eng, &conf, io, &h, clock_ms, "agent", "test");
}

static void turns(int n)
{
    for (int i = 0; i < n; i++) {
        const int sleep = sync_engine_step(&eng, 50);
        if (sleep > 0) now += (uint64_t)sleep;
    }
}

// An order that waited on the broker while the console was away.
static void retained_order(const char *topic, const char *payload)
{
    broker_publish(topic, payload, strlen(payload), true);
}

static bool cleared(const char *topic)
{
    const Message *m = find_retained(topic);
    return !m || m->len == 0;
}

#define T0 1764797000ULL

static void test_expired(void)
{
    // Sent 3 days ago: extra time, "no more play today" and a button press are dropped.
    setup(T0 + 3 * 86400, 30);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    retained_order(SET("stop_today"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"PRESS\"}");
    retained_order(SET("add_bonus_time_30"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"PRESS\"}");
    start();
    turns(6);
    CHECK(sync_engine_online(&eng));
    CHECK(host.orders == 0);
    CHECK(cleared(SET("add_bonus_time")) && cleared(SET("stop_today")) && cleared(SET("add_bonus_time_30")));
    CHECK(eng.status.rejected == 3 && strstr(eng.status.last_result, ": expired"));
    const Message *ev = last_on(BASE "/playguard/event");
    CHECK(ev && strstr(ev->payload, "command_rejected") && strstr(ev->payload, "\"expired\""));
}

static void test_fresh_and_exempt(void)
{
    // Ten minutes old: still wanted.
    setup(T0 + 600, 30);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1 && !strcmp(host.entity, "add_bonus_time") && !strcmp(host.payload, "45") && host.retained);
    CHECK(cleared(SET("add_bonus_time")));

    // Days old, but a setting: retained without a delay; and a plain-text one-shot has no stamp to judge by.
    setup(T0 + 3 * 86400, 30);
    retained_order(SET("limit_mon"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"90\"}");
    retained_order(SET("add_bonus_time_60"), "PRESS");
    start();
    turns(8);
    now += 10000;   // limits wait for a pause before they are applied
    turns(4);
    CHECK(host.orders == 2);
    CHECK(eng.status.rejected == 0);

    // A newer envelope is refused, not guessed at.
    setup(T0, 30);
    retained_order(SET("add_bonus_time"), "{\"schema\":2,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 0 && eng.status.rejected == 1);
    const Message *ev = last_on(BASE "/playguard/event");
    CHECK(ev && strstr(ev->payload, "\"invalid\""));
}

static void test_delay_and_clock(void)
{
    // The delay is a setting: 60 minutes keeps a 40-minute-old order, 0 keeps any.
    setup(T0 + 40 * 60, 60);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1);
    setup(T0 + 3 * 86400, 0);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1);

    // The console's clock: unknown, or behind the sender's by hours (the stamp is in its future): kept.
    setup(0, 30);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1);
    setup(T0 - 7200, 30);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1);
    // A little ahead of the sender's (within the tolerance): kept.
    setup(T0 + 30 * 60 + 200, 30);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1);
}

static void test_live(void)
{
    // An order sent while the console is online arrives live (not retained): fresh whatever its stamp says.
    setup(T0 + 3 * 86400, 30);
    start();
    turns(6);
    CHECK(sync_engine_online(&eng));
    const char *p = "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}";
    broker_publish(SET("add_bonus_time"), p, strlen(p), false);
    turns(6);
    CHECK(host.orders == 1 && !host.retained && !strcmp(host.payload, "45"));
}

int main(void)
{
    static Message log[MAX_LOG];
    broker.log = log;
    test_expired();
    test_fresh_and_exempt();
    test_delay_and_clock();
    test_live();
    return CHECK_DONE("engine: order expiry assertions passed");
}
