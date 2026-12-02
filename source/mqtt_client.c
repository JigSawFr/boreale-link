// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "mqtt_client.h"

#include "bl_trace.h"

#include <stdio.h>
#include <string.h>

#define WRITE_TIMEOUT_MS 5000

void mqtt_client_init(MqttClient *c, BlIo io, uint8_t *rx, size_t rx_cap, uint64_t (*now_ms)(void),
                      MqttOnMessage on_message, void *user)
{
    memset(c, 0, sizeof(*c));
    c->io = io;
    c->rx = rx;
    c->rx_cap = rx_cap;
    c->now_ms = now_ms;
    c->on_message = on_message;
    c->user = user;
    c->next_id = 1;
}

static int fail(MqttClient *c, const char *why)
{
    if (why) snprintf(c->error, sizeof(c->error), "%s", why);
    BL_TRACE(BL_LOG_DEBUG, "mqtt", "failed: %.100s (was %s)", c->error, c->connected ? "connected" : "connecting");
    if (c->open && c->io.close) c->io.close(c->io.ctx);
    c->open = false;
    c->connected = false;
    c->rx_len = 0;
    c->skip = 0;
    c->ping_sent_ms = 0;
    return -1;
}

static int send_bytes(MqttClient *c, const void *buf, size_t len)
{
    if (!c->open) return -1;
    if (c->io.write(c->io.ctx, buf, len, WRITE_TIMEOUT_MS) < 0) return fail(c, "the connection was lost while sending");
    c->last_out_ms = c->now_ms();
    return 0;
}

static uint16_t take_id(MqttClient *c)
{
    const uint16_t id = c->next_id++;
    if (c->next_id == 0) c->next_id = 1;
    return id;
}

// What a packet just received asks for. `want` / `want_id`: the packet a
// caller waits for (CONNACK, SUBACK); *got is set when it arrived.
static int handle(MqttClient *c, const MqttPacket *p, uint8_t want, uint16_t want_id, bool *got, MqttPacket *got_packet)
{
    switch (p->type) {
    case MQTT_PUBLISH: {
        MqttPublish msg;
        if (mqtt_decode_publish(p, c->version, &msg) != MQTT_OK) return fail(c, "the broker sent a malformed message");
        BL_TRACE(BL_LOG_VERBOSE, "mqtt", "message in: %.*s, %u B, qos %u%s", (int)(msg.topic_len > 80 ? 80 : msg.topic_len), msg.topic, (unsigned)msg.payload_len,
                 (unsigned)msg.qos, msg.retain ? ", retained" : "");
        if (c->on_message) c->on_message(c->user, &msg);
        if (msg.qos == 1) {
            const size_t n = mqtt_encode_puback(c->tx, sizeof(c->tx), msg.packet_id);
            if (send_bytes(c, c->tx, n) < 0) return -1;
        }
        // QoS 2 is never asked for; a broker that sends it anyway gets no
        // PUBREC and will resend: the message is still delivered once here.
        return 0;
    }
    case MQTT_PINGRESP:
        BL_TRACE(BL_LOG_VERBOSE, "mqtt", "pong in %u ms", c->ping_sent_ms ? (unsigned)(c->now_ms() - c->ping_sent_ms) : 0u);
        c->ping_sent_ms = 0;
        return 0;
    case MQTT_CONNACK:
    case MQTT_SUBACK:
    case MQTT_PUBACK:
    case MQTT_UNSUBACK:
        if (p->type == want) {
            uint16_t id = 0;
            if (p->type == MQTT_SUBACK && p->body_len >= 2) id = (uint16_t)((p->body[0] << 8) | p->body[1]);
            if (want != MQTT_SUBACK || id == want_id) {
                *got = true;
                *got_packet = *p;
            }
        } else if (p->type == MQTT_CONNACK) {
            return fail(c, "the broker sent a second CONNACK");
        }
        return 0;
    case MQTT_DISCONNECT: {
        // 5.0: the broker says why it ends the connection.
        if (c->version != MQTT_V5) return fail(c, "the broker sent a packet a client never receives");
        uint8_t code = 0;
        char reason[80], why[128];
        if (mqtt_decode_disconnect(p, &code, reason, sizeof(reason)) != MQTT_OK) reason[0] = '\0';
        snprintf(why, sizeof(why), "the broker disconnected: %s%s%.80s%s", mqtt_reason_text(code),
                 reason[0] ? " (" : "", reason, reason[0] ? ")" : "");
        return fail(c, why);
    }
    default:
        return fail(c, "the broker sent a packet a client never receives");
    }
}

// Reads what is there (waiting up to `timeout_ms` for the first bytes) and
// handles every whole packet. Stops early once `want` arrived; the packet is
// then copied out before the buffer moves on.
static int pump(MqttClient *c, int timeout_ms, uint8_t want, uint16_t want_id, bool *got, uint8_t *copy,
                size_t copy_cap, size_t *copy_len)
{
    if (!c->open) return -1;
    if (c->rx_len == c->rx_cap && c->skip == 0) return fail(c, "receive buffer full");
    const long n = c->io.read(c->io.ctx, c->rx + c->rx_len, c->rx_cap - c->rx_len, timeout_ms);
    if (n < 0) return fail(c, "the broker closed the connection");
    if (n > 0) c->last_in_ms = c->now_ms();
    c->rx_len += (size_t)n;

    // Drop the rest of a message too large to hold.
    if (c->skip) {
        const size_t d = c->skip < c->rx_len ? c->skip : c->rx_len;
        memmove(c->rx, c->rx + d, c->rx_len - d);
        c->rx_len -= d;
        c->skip -= d;
    }

    while (c->rx_len > 0 && c->skip == 0) {
        MqttPacket p;
        const MqttResult r = mqtt_parse(c->rx, c->rx_len, c->rx_cap, &p);
        if (r == MQTT_INCOMPLETE) break;
        if (r == MQTT_MALFORMED) BL_TRACE(BL_LOG_DEBUG, "mqtt", "malformed packet, first byte 0x%02x, %u B held", c->rx[0], (unsigned)c->rx_len);
        if (r == MQTT_MALFORMED) return fail(c, "the broker sent a malformed packet");
        if (r == MQTT_TOO_LARGE) {
            // Its whole size, from its header (the length bytes are there).
            size_t remaining = 0, mult = 1, i = 1;
            for (; i < c->rx_len && i <= 4; i++) {
                remaining += (size_t)(c->rx[i] & 0x7Fu) * mult;
                if (!(c->rx[i] & 0x80u)) {
                    i++;
                    break;
                }
                mult *= 128u;
            }
            c->skip = i + remaining;
            c->dropped++;
            BL_TRACE(BL_LOG_WARN, "mqtt", "a packet of %u B does not fit the %u B buffer: skipped (%u so far)",
                     (unsigned)(i + remaining), (unsigned)c->rx_cap, (unsigned)c->dropped);
            const size_t d = c->skip < c->rx_len ? c->skip : c->rx_len;
            memmove(c->rx, c->rx + d, c->rx_len - d);
            c->rx_len -= d;
            c->skip -= d;
            continue;
        }
        bool here = false;
        MqttPacket wanted;
        if (handle(c, &p, want, want_id, &here, &wanted) < 0) return -1;
        if (here && copy) {
            const size_t m = wanted.body_len < copy_cap ? wanted.body_len : copy_cap;
            memcpy(copy, wanted.body, m);
            *copy_len = m;
        }
        memmove(c->rx, c->rx + p.size, c->rx_len - p.size);
        c->rx_len -= p.size;
        if (here) {
            *got = true;
            break;
        }
    }
    return 0;
}

// Waits for `want` (with id `want_id` for a SUBACK) for up to `timeout_ms`.
static int await(MqttClient *c, uint8_t want, uint16_t want_id, int timeout_ms, uint8_t *body, size_t cap, size_t *len)
{
    const uint64_t until = c->now_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 0);
    bool got = false;
    while (!got) {
        const uint64_t now = c->now_ms();
        if (now >= until) return fail(c, "the broker did not answer in time");
        const uint64_t left = until - now;
        if (pump(c, (int)(left > 250 ? 250 : left), want, want_id, &got, body, cap, len) < 0) return -1;
    }
    return 0;
}

int mqtt_client_connect(MqttClient *c, const char *host, uint16_t port, const MqttConnect *opts, int timeout_ms)
{
    if (c->open) mqtt_client_close(c, false);
    c->error[0] = '\0';
    c->rx_len = 0;
    c->skip = 0;
    c->ping_sent_ms = 0;
    c->version = opts->version == MQTT_V5 ? MQTT_V5 : MQTT_V311;
    c->max_out = 0;
    c->version_refused = false;
    if (c->io.open(c->io.ctx, host, port, timeout_ms, c->error, sizeof(c->error)) < 0) {
        if (!c->error[0]) snprintf(c->error, sizeof(c->error), "cannot reach the broker");
        return -1;
    }
    c->open = true;
    const uint64_t t0 = c->now_ms();
    BL_TRACE(BL_LOG_DEBUG, "mqtt", "CONNECT %s to %.64s:%u, keep-alive %u s, user %s", c->version == MQTT_V5 ? "5.0" : "3.1.1",
             host, (unsigned)port, (unsigned)opts->keepalive_s, opts->username ? "yes" : "no");
    MqttConnect o = *opts;
    o.version = c->version;
    // 5.0: nothing larger than the receive buffer (the broker drops it, rather
    // than this client skipping it).
    if (c->version == MQTT_V5 && !o.max_packet) o.max_packet = (uint32_t)c->rx_cap;
    const size_t n = mqtt_encode_connect(c->tx, sizeof(c->tx), &o);
    if (n == 0) return fail(c, "the connection settings are too long");
    if (send_bytes(c, c->tx, n) < 0) return -1;
    // The CONNACK's body (5.0 properties included: a long reason string is
    // cut, which only drops the properties after it).
    uint8_t body[256];
    size_t len = 0;
    if (await(c, MQTT_CONNACK, 0, timeout_ms, body, sizeof(body), &len) < 0) {
        // A broker that does not know the version may just close the stream.
        if (!strcmp(c->error, "the broker closed the connection")) c->version_refused = true;
        BL_TRACE(BL_LOG_DEBUG, "mqtt", "no CONNACK after %u ms%s", (unsigned)(c->now_ms() - t0),
                 c->version_refused ? " (the broker hung up: a version refusal?)" : "");
        return -1;
    }
    MqttPacket p;
    memset(&p, 0, sizeof(p));
    p.type = MQTT_CONNACK;
    p.body = body;
    p.body_len = len;
    MqttConnack ack;
    if (mqtt_decode_connack(&p, c->version, &ack) != MQTT_OK) {
        if (len < sizeof(body) || len < 2) return fail(c, "the broker sent a malformed CONNACK");
        // Properties cut short: keep the answer, without them.
        p.body_len = 2;
        mqtt_decode_connack(&p, MQTT_V311, &ack);
        ack.v311 = false;
    }
    if (ack.return_code != 0) {
        char why[128];
        const char *text = ack.v311 ? mqtt_connack_text(ack.return_code) : mqtt_reason_text(ack.return_code);
        c->version_refused = ack.v311 ? ack.return_code == 1 : ack.return_code == MQTT_RC_UNSUPPORTED_VERSION;
        BL_TRACE(BL_LOG_DEBUG, "mqtt", "CONNACK refused: code 0x%02x after %u ms", (unsigned)ack.return_code,
                 (unsigned)(c->now_ms() - t0));
        snprintf(why, sizeof(why), "the broker refused the connection: %s%s%.60s%s", text, ack.reason[0] ? " (" : "",
                 ack.reason, ack.reason[0] ? ")" : "");
        return fail(c, why);
    }
    if (c->version == MQTT_V5 && ack.v311) {
        c->version_refused = true;
        return fail(c, "the broker answered a 5.0 connection in 3.1.1");
    }
    if (ack.retain_unavailable) return fail(c, "the broker does not keep retained messages, which the link needs");
    c->keepalive_s = ack.has_server_keepalive ? ack.server_keepalive : opts->keepalive_s;
    c->max_out = ack.max_packet;
    c->connected = true;
    c->last_in_ms = c->now_ms();
    BL_TRACE(BL_LOG_DEBUG, "mqtt", "CONNACK ok in %u ms: keep-alive %u s%s, max packet %u B", (unsigned)(c->last_in_ms - t0),
             (unsigned)c->keepalive_s, ack.has_server_keepalive ? " (the broker's)" : "", (unsigned)c->max_out);
    return 0;
}

int mqtt_client_subscribe(MqttClient *c, const char *const *topics, const uint8_t *qos, size_t count,
                          size_t required, int timeout_ms)
{
    if (!c->connected) return -1;
    const uint16_t id = take_id(c);
    const size_t n = mqtt_encode_subscribe(c->tx, sizeof(c->tx), c->version, id, topics, qos, count);
    BL_TRACE(BL_LOG_DEBUG, "mqtt", "SUBSCRIBE %u filter(s), %u required, id %u", (unsigned)count, (unsigned)required, (unsigned)id);
    for (size_t k = 0; k < count; k++) BL_TRACE(BL_LOG_VERBOSE, "mqtt", "  filter %.100s (qos %u)", topics[k], (unsigned)qos[k]);
    if (n == 0) return fail(c, "the subscription does not fit");
    if (send_bytes(c, c->tx, n) < 0) return -1;
    uint8_t body[256];
    size_t len = 0;
    if (await(c, MQTT_SUBACK, id, timeout_ms, body, sizeof(body), &len) < 0) return -1;
    MqttPacket p;
    memset(&p, 0, sizeof(p));
    p.type = MQTT_SUBACK;
    p.body = body;
    p.body_len = len;
    uint16_t got_id = 0;
    uint8_t codes[16];
    size_t got = 0;
    if (mqtt_decode_suback(&p, c->version, &got_id, codes, sizeof(codes), &got) != MQTT_OK || got < count)
        return fail(c, "the broker sent a malformed SUBACK");
    int refused = 0;
    for (size_t i = 0; i < count; i++) {
        BL_TRACE(BL_LOG_VERBOSE, "mqtt", "  filter %u: code 0x%02x", (unsigned)i, (unsigned)codes[i]);
        if (codes[i] < 0x80u) continue;
        if (i >= required) {
            BL_TRACE(BL_LOG_WARN, "mqtt", "optional filter %u refused (code 0x%02x)", (unsigned)i, (unsigned)codes[i]);
            refused++;
            continue;
        }
        char why[128];
        if (c->version == MQTT_V5 && codes[i] != 0x80u)
            snprintf(why, sizeof(why), "the broker refused a subscription: %s", mqtt_reason_text(codes[i]));
        else
            snprintf(why, sizeof(why), "the broker refused a subscription (check the user's access list)");
        return fail(c, why);
    }
    return refused;
}

int mqtt_client_publish_begin(MqttClient *c, const char *topic, size_t len, bool retain)
{
    if (!c->connected) return -1;
    const size_t n = mqtt_encode_publish_head(c->tx, sizeof(c->tx), c->version, topic, len, 0, retain, false, 0);
    if (n == 0) {
        BL_TRACE(BL_LOG_DEBUG, "mqtt", "publish to %.80s not encodable (%u B)", topic, (unsigned)len);
        return -1;   // a topic that cannot be published to: the connection is fine
    }
    BL_TRACE(BL_LOG_VERBOSE, "mqtt", "publish %.80s: %u B%s", topic, (unsigned)len, retain ? ", retained" : "");
    if (c->max_out && n + len > c->max_out) {
        // Larger than the broker takes (5.0): it would disconnect.
        c->too_large++;
        BL_TRACE(BL_LOG_WARN, "mqtt", "publish to %.80s not sent: %u B over the broker's %u B limit (%u so far)", topic,
                 (unsigned)(n + len), (unsigned)c->max_out, (unsigned)c->too_large);
        return -1;
    }
    return send_bytes(c, c->tx, n);
}

int mqtt_client_publish_more(MqttClient *c, const void *bytes, size_t n)
{
    if (!c->connected) return -1;
    return n ? send_bytes(c, bytes, n) : 0;
}

int mqtt_client_publish(MqttClient *c, const char *topic, const void *payload, size_t len, bool retain)
{
    if (mqtt_client_publish_begin(c, topic, len, retain) < 0) return -1;
    return mqtt_client_publish_more(c, payload, len);
}

int mqtt_client_poll(MqttClient *c, int timeout_ms)
{
    if (!c->connected) return -1;
    const uint64_t now = c->now_ms();
    if (c->keepalive_s) {
        const uint64_t period = (uint64_t)c->keepalive_s * 1000u;
        if (c->ping_sent_ms && now - c->ping_sent_ms > period) return fail(c, "the broker stopped answering");
        // A PINGREQ well before the keep-alive runs out, so a slow answer
        // still arrives in time. Also when the broker has said nothing for
        // as long, though this client keeps publishing: a connection the
        // broker dropped (the console slept) can still take what is sent,
        // and only an answer shows it is there.
        const uint64_t quiet = period * 3 / 4;
        if (!c->ping_sent_ms && (now - c->last_out_ms >= quiet || now - c->last_in_ms >= quiet)) {
            const size_t n = mqtt_encode_empty(c->tx, sizeof(c->tx), MQTT_PINGREQ);
            if (send_bytes(c, c->tx, n) < 0) return -1;
            c->ping_sent_ms = c->now_ms();
            BL_TRACE(BL_LOG_VERBOSE, "mqtt", "ping (quiet for %u ms)", (unsigned)(now - (c->last_out_ms < c->last_in_ms ? c->last_in_ms : c->last_out_ms)));
        }
    }
    bool got = false;
    return pump(c, timeout_ms, 0, 0, &got, NULL, 0, NULL);
}

void mqtt_client_close(MqttClient *c, bool send_disconnect)
{
    if (c->open) BL_TRACE(BL_LOG_DEBUG, "mqtt", "closed (%s)", send_disconnect && c->connected ? "DISCONNECT sent" : "no DISCONNECT");
    if (c->open && c->connected && send_disconnect) {
        const size_t n = mqtt_encode_empty(c->tx, sizeof(c->tx), MQTT_DISCONNECT);
        c->io.write(c->io.ctx, c->tx, n, 1000);
    }
    if (c->open && c->io.close) c->io.close(c->io.ctx);
    c->open = false;
    c->connected = false;
    c->rx_len = 0;
    c->skip = 0;
    c->ping_sent_ms = 0;
}
