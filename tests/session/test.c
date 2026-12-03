// Host tests for bl_session (and mqtt_client under it) against a fake MQTT
// 5.0 / 3.1.1 broker kept in memory (retained messages, subscriptions, last
// will, keep-alive), with a scripted clock: the connection, its last will
// and "online", the subscriptions, publishing, the pause between attempts,
// the version fallback, the keep-alive, a console that slept, a stop.
#include "check.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bl_session.h"
#include "mqtt_client.h"
#include "mqtt_packet.h"

#include "fake_broker.h"

// ---------------------------------------------------------------- the session's host

static BlSession session;

static struct {
    int      subscribes, losts;
    int      sub_fail;            // the subscription callback fails
    uint64_t posix;               // the console's clock (0: unknown)
    char     log[320];
    size_t   got;                 // messages handed over
    char     got_topic[160], got_payload[256];
    bool     got_retain;
} host;

static int h_subscribe(void *ctx)
{
    (void)ctx;
    host.subscribes++;
    if (host.sub_fail) return -1;
    const char *filters[2] = { "home/c1/+/set", "home/c1/optional" };
    const uint8_t qos[2] = { 1, 0 };
    return bl_session_subscribe(&session, filters, qos, 2, 1) < 0 ? -1 : 0;
}

static void h_lost(void *ctx)
{
    (void)ctx;
    host.losts++;
}

static uint64_t h_posix(void *ctx)
{
    (void)ctx;
    return host.posix;
}

static void h_log(void *ctx, const char *line)
{
    (void)ctx;
    snprintf(host.log, sizeof(host.log), "%s", line);
}

static void on_message(void *user, const MqttPublish *m)
{
    CHECK(user == &host);
    host.got++;
    snprintf(host.got_topic, sizeof(host.got_topic), "%.*s", (int)m->topic_len, m->topic);
    snprintf(host.got_payload, sizeof(host.got_payload), "%.*s", (int)m->payload_len, (const char *)m->payload);
    host.got_retain = m->retain;
}

static BlSessionConf conf;

static void setup(uint8_t version)
{
    broker_reset();
    memset(&host, 0, sizeof(host));
    memset(&conf, 0, sizeof(conf));
    conf.host = "broker.lan";
    conf.port = 1883;
    conf.username = "parent";
    conf.password = "secret";
    conf.version = version;
    conf.base = "home/c1";
    conf.client_id = "bl-c1-test";
    const BlIo io = { NULL, io_open, io_write, io_read, io_close };
    const BlSessionHost h = { NULL, h_subscribe, h_lost, h_posix, h_log };
    bl_session_init(&session, &conf, io, &h, clock_ms, on_message, &host);
}

// One turn as a caller drives it: connect when due, then wait for the broker.
static void turns(int n)
{
    for (int i = 0; i < n; i++) {
        bl_session_woke(&session);
        bool connected;
        const int sleep = bl_session_connect_due(&session, 50, &connected);
        if (sleep >= 0) {
            now += (uint64_t)sleep;
            continue;
        }
        if (!bl_session_check(&session)) continue;
        bl_session_poll(&session, 50);
    }
}

// ---------------------------------------------------------------- tests

static void test_connect_and_publish(void)
{
    setup(0);
    turns(1);
    CHECK(bl_session_online(&session) && session.status.state == BlLink_Online);
    CHECK(session.status.connects == 1 && session.status.protocol == MQTT_V5 && !session.status.error[0]);
    CHECK(!strcmp(broker.client_id, "bl-c1-test"));
    CHECK(!strcmp(broker.username, "parent") && !strcmp(broker.password, "secret"));
    // The last will: offline, retained, on the availability topic.
    CHECK(broker.has_will && !strcmp(broker.will.topic, "home/c1/availability"));
    CHECK(!strcmp(broker.will.payload, "offline") && broker.will.retain);
    // Then online, retained, and the caller's subscriptions.
    const Message *avail = find_retained("home/c1/availability");
    CHECK(avail && !strcmp(avail->payload, "online"));
    CHECK(host.subscribes == 1 && broker.n_subs == 2);

    // Publishing under the base, counted.
    CHECK(bl_session_publish(&session, "state", "{\"a\":1}", 7, true) == 0);
    const Message *m = last_on("home/c1/state");
    CHECK(m && m->retain && !strcmp(m->payload, "{\"a\":1}"));
    CHECK(session.status.publishes == 1 && session.status.last_publish_ms == now);
    // Another root, not counted; "online" again.
    CHECK(bl_session_publish_topic(&session, "other/topic", "x", 1, false) == 0 && last_on("other/topic"));
    CHECK(bl_session_announce(&session) == 0 && session.status.publishes == 1);

    // What the subscriptions bring goes to the caller.
    broker_publish("home/c1/limit/set", "90", 2, true);
    turns(1);
    CHECK(host.got == 1 && !strcmp(host.got_topic, "home/c1/limit/set") && !strcmp(host.got_payload, "90"));

    // A clean stop: offline, DISCONNECT, no last will; off until the next turn.
    const unsigned disconnects = broker.disconnects;
    bl_session_stop(&session);
    CHECK(!bl_session_online(&session) && session.status.state == BlLink_Off);
    CHECK(broker.disconnects == disconnects + 1);
    avail = find_retained("home/c1/availability");
    CHECK(!strcmp(avail->payload, "offline"));
    CHECK(bl_session_publish(&session, "state", "{}", 2, true) < 0);
    // A retained order waiting on the broker comes with the next connection.
    turns(1);
    CHECK(bl_session_online(&session) && host.got == 2 && host.got_retain);
}

static void test_subscriptions(void)
{
    // An optional filter refused: still online, and the caller is told how many.
    setup(0);
    snprintf(broker.deny, sizeof(broker.deny), "home/c1/optional");
    turns(1);
    CHECK(bl_session_online(&session) && broker.n_subs == 1);
    const char *filters[2] = { "home/c1/+/set", "home/c1/optional" };
    const uint8_t qos[2] = { 1, 0 };
    CHECK(bl_session_subscribe(&session, filters, qos, 2, 1) == 1);

    // A required one refused, or the caller failing: the connection fails.
    setup(0);
    snprintf(broker.deny, sizeof(broker.deny), "home/c1/+/set");
    turns(1);
    CHECK(!bl_session_online(&session) && session.status.state == BlLink_Waiting && host.losts == 1);
    setup(0);
    host.sub_fail = 1;
    turns(1);
    CHECK(!bl_session_online(&session) && host.subscribes == 1 && host.losts == 1);
    CHECK(strstr(session.status.error, "the subscriptions failed"));
    const Message *avail = find_retained("home/c1/availability");
    CHECK(avail && !strcmp(avail->payload, "offline"));   // the last will
}

static void test_failures_and_pause(void)
{
    // Refused credentials: the reason, then a pause before the next attempt.
    setup(0);
    broker.refuse_code = 4;
    turns(1);
    CHECK(!bl_session_online(&session) && session.status.state == BlLink_Waiting);
    CHECK(strstr(session.status.error, "bad user name or password") && strstr(host.log, "remote link: "));
    CHECK(session.backoff_ms == BL_BACKOFF_MIN_MS && session.status.next_attempt_ms == now + BL_BACKOFF_MIN_MS);
    const unsigned attempts = broker.connects;
    bool connected;
    CHECK(bl_session_connect_due(&session, 50, &connected) == 50 && !connected);
    CHECK(broker.connects == attempts);   // not before the pause
    broker.refuse_code = 0;
    now += 5000;
    turns(1);
    CHECK(bl_session_online(&session) && session.backoff_ms == 0);

    // The broker drops the connection: its last will says offline; the next
    // turn after the shortest pause connects again and says online.
    broker_drop(true);
    turns(1);
    const Message *avail = find_retained("home/c1/availability");
    CHECK(avail && !strcmp(avail->payload, "offline") && !bl_session_online(&session));
    now += 6000;
    turns(2);
    CHECK(bl_session_online(&session) && !strcmp(find_retained("home/c1/availability")->payload, "online"));

    // Unreachable: the pause doubles, up to 5 minutes.
    broker_drop(false);
    broker.up = false;
    turns(1);
    CHECK(!bl_session_online(&session) && session.status.state == BlLink_Waiting);
    for (int i = 0; i < 12; i++) {
        now += 400000;
        turns(1);
    }
    CHECK(session.backoff_ms == BL_BACKOFF_MAX_MS && strstr(session.status.error, "connection refused"));
    // New settings: the next attempt at once.
    bl_session_retry_now(&session);
    CHECK(session.backoff_ms == 0 && session.status.next_attempt_ms == 0 && session.status.state == BlLink_Waiting);
    broker.up = true;
    turns(1);
    CHECK(bl_session_online(&session));
}

static void test_versions(void)
{
    // Version 0: 5.0 first, 3.1.1 when the broker refuses it, kept from then on.
    setup(0);
    broker.max_version = 4;
    turns(1);
    CHECK(bl_session_online(&session) && broker.version == MQTT_V311 && session.proto_ok == MQTT_V311);
    CHECK(session.status.protocol == MQTT_V311 && broker.refused_versions == 1);
    bl_session_stop(&session);
    turns(1);
    CHECK(bl_session_online(&session) && broker.refused_versions == 1);   // straight to 3.1.1
    // Another broker: 5.0 again.
    bl_session_stop(&session);
    broker.max_version = 5;
    bl_session_configure(&session, &conf, true);
    turns(1);
    CHECK(bl_session_online(&session) && broker.version == MQTT_V5 && session.proto_ok == MQTT_V5);

    // A version asked for: no fallback.
    setup(MQTT_V5);
    broker.max_version = 4;
    broker.close_on_unknown = true;
    turns(1);
    CHECK(!bl_session_online(&session) && broker.refused_versions == 1);
}

static void test_keepalive(void)
{
    setup(0);
    turns(1);
    const unsigned pings = broker.pings;
    // Nothing sent for 3/4 of the keep-alive: a PINGREQ.
    for (int i = 0; i < 30 && broker.pings == pings; i++) {
        now += 1000;
        bl_session_poll(&session, 0);
    }
    CHECK(broker.pings == pings + 1 && bl_session_online(&session));
    // The broker stops answering: closed after the keep-alive, and told lost.
    broker.answer_pings = false;
    for (int i = 0; i < 90 && bl_session_online(&session); i++) {
        now += 1000;
        bl_session_poll(&session, 0);
    }
    CHECK(!bl_session_online(&session) && strstr(session.status.error, "stopped answering"));
    CHECK(host.losts == 1 && session.backoff_ms == BL_BACKOFF_MIN_MS);
}

// The console slept: its clock moved on by more than the broker keeps a
// silent connection. Closed without a word before anything is written.
static void test_woke(void)
{
    setup(0);
    host.posix = 1791000000;
    turns(1);
    CHECK(bl_session_online(&session) && bl_session_publish(&session, "names", "{}", 2, true) == 0);
    const unsigned connects = broker.connects, disconnects = broker.disconnects;
    const size_t sent = broker.n_log;
    host.posix += 40;   // within the keep-alive
    CHECK(bl_session_publish(&session, "names", "{}", 2, true) == 0 && bl_session_online(&session));
    host.posix += 600;   // ten minutes asleep
    CHECK(bl_session_publish(&session, "names", "{}", 2, true) < 0);
    CHECK(!bl_session_online(&session) && strstr(session.status.error, "slept") && session.backoff_ms == 0);
    CHECK(broker.n_log == sent + 1 && broker.disconnects == disconnects);   // not written, no DISCONNECT
    turns(1);
    CHECK(bl_session_online(&session) && broker.connects == connects + 1);
    // No clock: never asked.
    setup(0);
    turns(1);
    CHECK(!bl_session_woke(&session) && bl_session_online(&session));
}

// 5.0: the broker ends the connection saying why; the reason is the status.
static void test_kicked(void)
{
    setup(0);
    turns(1);
    broker_kick(0x8E, "session taken over");
    turns(1);
    CHECK(!bl_session_online(&session) && strstr(session.status.error, "session taken over"));
    CHECK(host.losts == 1 && strstr(host.log, "session taken over"));
}

typedef struct {
    const char *data;
    size_t      len, at, piece;
} Reader;

static size_t read_piece(void *ctx, void *buf, size_t cap)
{
    Reader *r = (Reader *)ctx;
    size_t n = r->len - r->at;
    if (n > cap) n = cap;
    if (n > r->piece) n = r->piece;
    memcpy(buf, r->data + r->at, n);
    r->at += n;
    return n;
}

static void test_publish_stream(void)
{
    setup(0);
    turns(1);
    static char icon[20000];
    for (size_t i = 0; i < sizeof(icon); i++) icon[i] = (char)(i * 7 + 1);
    char buf[4096];
    Reader r = { icon, sizeof(icon), 0, 1500 };
    CHECK(bl_session_publish_stream(&session, "icon/1", sizeof(icon), true, read_piece, &r, buf, sizeof(buf)) == 0);
    const Message *m = last_on("home/c1/icon/1");
    CHECK(m && m->retain && m->len == sizeof(icon) && !memcmp(m->payload, icon, sizeof(icon)));
    CHECK(session.status.publishes == 1 && bl_session_online(&session));
    // A file that comes short: half a packet went out, the connection is
    // closed and connects again at the next turn; nothing was published.
    Reader cut = { icon, 5000, 0, 1500 };
    CHECK(bl_session_publish_stream(&session, "icon/2", 6000, true, read_piece, &cut, buf, sizeof(buf)) < 0);
    CHECK(!bl_session_online(&session) && strstr(session.status.error, "cut short"));
    turns(1);
    CHECK(bl_session_online(&session) && !last_on("home/c1/icon/2"));
    // Offline: refused at once, nothing read.
    bl_session_stop(&session);
    Reader none = { icon, 10, 0, 10 };
    CHECK(bl_session_publish_stream(&session, "icon/3", 10, true, read_piece, &none, buf, sizeof(buf)) < 0 && none.at == 0);
}

int main(void)
{
    static Message log[MAX_LOG];
    broker.log = log;
    test_connect_and_publish();
    test_subscriptions();
    test_failures_and_pause();
    test_versions();
    test_keepalive();
    test_woke();
    test_kicked();
    test_publish_stream();
    return CHECK_DONE("session: all tests passed");
}
