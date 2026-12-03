// A fake MQTT 5.0 / 3.1.1 broker kept in memory (retained messages, subscriptions, last
// will, keep-alive), the client's stream onto it and a scripted clock, shared by the
// host tests that need a broker (tests/session, tests/engine). Static, one translation unit each.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bl_session.h"
#include "mqtt_client.h"
#include "mqtt_packet.h"

#pragma GCC diagnostic ignored "-Wunused-function"

// ---------------------------------------------------------------- clock

static uint64_t now = 1000000;
static uint64_t clock_ms(void) { return now; }

// ---------------------------------------------------------------- broker

#define MAX_RETAINED 64
#define MAX_LOG      512

typedef struct {
    char    topic[160];
    char    payload[32768];   // the discovery: 18.5 KiB
    size_t  len;
    bool    retain;
} Message;

static struct {
    bool     up;              // accepts connections
    uint8_t  refuse_code;     // CONNACK return code (3.1.1's; mapped for a 5.0 client)
    uint8_t  min_version, max_version;   // the protocol levels it speaks (4: 3.1.1, 5: 5.0)
    bool     close_on_unknown;           // another level: closes the stream instead of answering
    unsigned refused_versions;
    uint8_t  version;         // the connected client's
    uint32_t client_max_packet;          // what a 5.0 CONNECT said
    uint16_t server_keepalive;           // 5.0 CONNACK properties (0: not sent)
    uint32_t max_packet;
    bool     no_retain;
    char     reason[64];
    bool     connected;       // a client is connected (CONNECT accepted)
    bool     open;
    bool     answer_pings;
    char     client_id[64], username[64], password[64];
    Message  will;
    bool     has_will;
    char     subs[4][160];
    uint8_t  sub_qos[4];
    size_t   n_subs;
    char     deny[160];       // a filter its access list refuses ("" none)
    Message  retained[MAX_RETAINED];
    size_t   n_retained;
    Message *log;             // every PUBLISH the client sent
    size_t   n_log;
    unsigned pings, disconnects, connects;
    uint8_t  in[65536];       // client -> broker, not parsed yet
    size_t   in_len;
    uint8_t  out[262144];     // broker -> client
    size_t   out_len;
    uint16_t next_id;
} broker;

static void broker_reset(void)
{
    Message *log = broker.log;
    memset(&broker, 0, sizeof(broker));
    broker.log = log;
    broker.up = true;
    broker.answer_pings = true;
    broker.next_id = 1;
    broker.min_version = 4;
    broker.max_version = 5;
}

static void emit(const uint8_t *b, size_t n)
{
    REQUIRE(broker.out_len + n <= sizeof(broker.out));
    memcpy(broker.out + broker.out_len, b, n);
    broker.out_len += n;
}

static void emit_publish(const char *topic, const char *payload, size_t len, bool retain, uint8_t qos)
{
    uint8_t head[256];
    const size_t h = mqtt_encode_publish_head(head, sizeof(head), broker.version ? broker.version : MQTT_V311, topic, len,
                                              qos, retain, false, qos ? broker.next_id++ : 0);
    REQUIRE(h);
    emit(head, h);
    emit((const uint8_t *)payload, len);
}

static bool subscribed(const char *topic, uint8_t *qos)
{
    for (size_t i = 0; i < broker.n_subs; i++)
        if (mqtt_topic_matches(broker.subs[i], topic, strlen(topic))) {
            *qos = broker.sub_qos[i];
            return true;
        }
    return false;
}

static Message *find_retained(const char *topic)
{
    for (size_t i = 0; i < broker.n_retained; i++)
        if (!strcmp(broker.retained[i].topic, topic)) return &broker.retained[i];
    return NULL;
}

// Stores (or deletes, empty payload) a retained message, and delivers it to
// the client when it is subscribed (RETAIN 0: an established subscription).
static void broker_publish(const char *topic, const char *payload, size_t len, bool retain)
{
    if (retain) {
        Message *m = find_retained(topic);
        if (len == 0) {
            if (m) *m = broker.retained[--broker.n_retained];
        } else {
            if (!m) {
                REQUIRE(broker.n_retained < MAX_RETAINED);
                m = &broker.retained[broker.n_retained++];
            }
            snprintf(m->topic, sizeof(m->topic), "%s", topic);
            memcpy(m->payload, payload, len);
            m->payload[len] = '\0';
            m->len = len;
            m->retain = true;
        }
    }
    uint8_t qos;
    if (broker.connected && subscribed(topic, &qos)) emit_publish(topic, payload, len, false, qos);
}

static void broker_drop(bool send_will)
{
    if (broker.connected && send_will && broker.has_will)
        broker_publish(broker.will.topic, broker.will.payload, broker.will.len, broker.will.retain);
    broker.connected = false;
    broker.open = false;
    broker.n_subs = 0;
    broker.in_len = broker.out_len = 0;
}

// 5.0: the broker ends the connection itself, saying why.
static void broker_kick(uint8_t code, const char *reason)
{
    const size_t n = strlen(reason);
    uint8_t d[64] = { 0xE0, (uint8_t)(2 + 3 + n), code, (uint8_t)(3 + n), 0x1F, 0x00, (uint8_t)n };
    memcpy(d + 7, reason, n);
    emit(d, 7 + n);
}

static void read_str(const uint8_t **p, char *out, size_t cap)
{
    const size_t n = ((size_t)(*p)[0] << 8) | (*p)[1];
    REQUIRE(n < cap);
    memcpy(out, *p + 2, n);
    out[n] = '\0';
    *p += 2 + n;
}

static void broker_handle(const MqttPacket *pk)
{
    switch (pk->type) {
    case MQTT_CONNECT: {
        const uint8_t version = pk->body[6];
        const uint8_t *p = pk->body + 7;
        const uint8_t flags = *p++;
        p += 2;   // keep-alive
        if (version == MQTT_V5) {
            // The client's properties: only its maximum packet size.
            const uint8_t n = *p++;
            broker.client_max_packet = 0;
            if (n == 5 && p[0] == 0x27)
                broker.client_max_packet = ((uint32_t)p[1] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 8) | p[4];
            p += n;
        }
        if (version < broker.min_version || version > broker.max_version) {
            // A broker of another version: "unacceptable protocol version"
            // in 3.1.1's words, or nothing at all.
            broker.refused_versions++;
            if (broker.close_on_unknown) {
                broker_drop(false);
            } else {
                const uint8_t ack[4] = { 0x20, 0x02, 0x00, 0x01 };
                emit(ack, 4);
            }
            break;
        }
        broker.version = version;
        read_str(&p, broker.client_id, sizeof(broker.client_id));
        broker.has_will = flags & 0x04;
        if (broker.has_will) {
            if (version == MQTT_V5) p += 1 + p[0];   // will properties
            read_str(&p, broker.will.topic, sizeof(broker.will.topic));
            char tmp[64];
            read_str(&p, tmp, sizeof(tmp));
            snprintf(broker.will.payload, sizeof(broker.will.payload), "%s", tmp);
            broker.will.len = strlen(tmp);
            broker.will.retain = flags & 0x20;
        }
        broker.username[0] = broker.password[0] = '\0';
        if (flags & 0x80) read_str(&p, broker.username, sizeof(broker.username));
        if (flags & 0x40) read_str(&p, broker.password, sizeof(broker.password));
        if (version == MQTT_V5) {
            uint8_t props[96];
            size_t np = 0;
            if (broker.server_keepalive) {
                props[np++] = 0x13;
                props[np++] = (uint8_t)(broker.server_keepalive >> 8);
                props[np++] = (uint8_t)broker.server_keepalive;
            }
            if (broker.max_packet) {
                props[np++] = 0x27;
                for (int i = 3; i >= 0; i--) props[np++] = (uint8_t)(broker.max_packet >> (8 * i));
            }
            if (broker.no_retain) {
                props[np++] = 0x25;
                props[np++] = 0;
            }
            if (broker.reason[0]) {
                const size_t n = strlen(broker.reason);
                props[np++] = 0x1F;
                props[np++] = 0;
                props[np++] = (uint8_t)n;
                memcpy(props + np, broker.reason, n);
                np += n;
            }
            const uint8_t rc = broker.refuse_code == 0 ? 0 : broker.refuse_code == 4 ? 0x86
                             : broker.refuse_code == 5 ? 0x87 : 0x80;
            uint8_t ack[128] = { 0x20, (uint8_t)(3 + np), 0x00, rc, (uint8_t)np };
            memcpy(ack + 5, props, np);
            emit(ack, 5 + np);
        } else {
            const uint8_t ack[4] = { 0x20, 0x02, 0x00, broker.refuse_code };
            emit(ack, 4);
        }
        broker.connects++;
        broker.connected = broker.refuse_code == 0;
        break;
    }
    case MQTT_PUBLISH: {
        MqttPublish m;
        CHECK(mqtt_decode_publish(pk, broker.version, &m) == MQTT_OK);
        CHECK(m.qos == 0);   // the client publishes QoS 0 only
        char topic[160];
        memcpy(topic, m.topic, m.topic_len);
        topic[m.topic_len] = '\0';
        REQUIRE(broker.n_log < MAX_LOG);
        Message *l = &broker.log[broker.n_log++];
        snprintf(l->topic, sizeof(l->topic), "%s", topic);
        memcpy(l->payload, m.payload, m.payload_len);
        l->payload[m.payload_len] = '\0';
        l->len = m.payload_len;
        l->retain = m.retain;
        broker_publish(topic, (const char *)m.payload, m.payload_len, m.retain);
        break;
    }
    case MQTT_SUBSCRIBE: {
        const uint8_t *p = pk->body;
        const uint16_t id = (uint16_t)((p[0] << 8) | p[1]);
        p += 2;
        if (broker.version == MQTT_V5) p += 1 + p[0];   // properties
        uint8_t codes[4];
        size_t n = 0;
        char filters[4][160];
        while (p < pk->body + pk->body_len) {
            read_str(&p, filters[n], sizeof(filters[n]));
            const uint8_t q = *p++;
            if (broker.deny[0] && !strcmp(filters[n], broker.deny)) {
                codes[n++] = broker.version == MQTT_V5 ? 0x87 : 0x80;   // not authorised / failure
                continue;
            }
            // Replace an identical filter, as the spec says.
            size_t k = 0;
            while (k < broker.n_subs && strcmp(broker.subs[k], filters[n])) k++;
            if (k == broker.n_subs) broker.n_subs++;
            snprintf(broker.subs[k], sizeof(broker.subs[k]), "%s", filters[n]);
            broker.sub_qos[k] = q;
            codes[n++] = q;
        }
        if (broker.version == MQTT_V5) {
            uint8_t ack[9] = { 0x90, (uint8_t)(3 + n), (uint8_t)(id >> 8), (uint8_t)id, 0x00 };
            memcpy(ack + 5, codes, n);
            emit(ack, 5 + n);
        } else {
            uint8_t ack[8] = { 0x90, (uint8_t)(2 + n), (uint8_t)(id >> 8), (uint8_t)id };
            memcpy(ack + 4, codes, n);
            emit(ack, 4 + n);
        }
        // Retained messages matching a new subscription, RETAIN 1.
        for (size_t f = 0; f < n; f++)
            for (size_t i = 0; codes[f] < 0x80 && i < broker.n_retained; i++)
                if (mqtt_topic_matches(filters[f], broker.retained[i].topic, strlen(broker.retained[i].topic)))
                    emit_publish(broker.retained[i].topic, broker.retained[i].payload, broker.retained[i].len, true,
                                 codes[f]);
        break;
    }
    case MQTT_PUBACK:
        break;
    case MQTT_PINGREQ:
        broker.pings++;
        if (broker.answer_pings) {
            const uint8_t r[2] = { 0xD0, 0x00 };
            emit(r, 2);
        }
        break;
    case MQTT_DISCONNECT:
        broker.disconnects++;
        broker_drop(false);
        break;
    default:
        CHECK(!"unexpected packet from the client");
    }
}

static void broker_feed(void)
{
    for (;;) {
        MqttPacket pk;
        if (mqtt_parse(broker.in, broker.in_len, sizeof(broker.in), &pk) != MQTT_OK) return;
        const size_t size = pk.size;
        broker_handle(&pk);
        if (!broker.open) return;
        memmove(broker.in, broker.in + size, broker.in_len - size);
        broker.in_len -= size;
    }
}

// ---------------------------------------------------------------- the client's stream

static int io_open(void *ctx, const char *host, uint16_t port, int timeout_ms, char *err, size_t err_size)
{
    (void)ctx;
    (void)timeout_ms;
    CHECK(!strcmp(host, "broker.lan"));
    CHECK(port == 1883);
    if (!broker.up) {
        snprintf(err, err_size, "connection refused");
        return -1;
    }
    broker.open = true;
    broker.in_len = broker.out_len = 0;
    return 0;
}

static int io_write(void *ctx, const void *buf, size_t len, int timeout_ms)
{
    (void)ctx;
    (void)timeout_ms;
    if (!broker.open) return -1;
    REQUIRE(broker.in_len + len <= sizeof(broker.in));
    memcpy(broker.in + broker.in_len, buf, len);
    broker.in_len += len;
    broker_feed();
    return 0;
}

static long io_read(void *ctx, void *buf, size_t len, int timeout_ms)
{
    (void)ctx;
    if (!broker.open) return -1;
    if (broker.out_len == 0) {
        now += (uint64_t)(timeout_ms > 0 ? timeout_ms : 0);   // waited that long
        return 0;
    }
    const size_t n = broker.out_len < len ? broker.out_len : len;
    memcpy(buf, broker.out, n);
    memmove(broker.out, broker.out + n, broker.out_len - n);
    broker.out_len -= n;
    return (long)n;
}

static void io_close(void *ctx)
{
    (void)ctx;
    if (broker.open) broker_drop(true);
}

// The last message the client published on `topic`, NULL if none.
static const Message *last_on(const char *topic)
{
    for (size_t i = broker.n_log; i-- > 0;)
        if (!strcmp(broker.log[i].topic, topic)) return &broker.log[i];
    return NULL;
}

