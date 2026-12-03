// host_ipc — the agent's two IPC services (pg:agent for PlayGuard, bl:link for
// the homebrews that relay through it) have no console to listen on here.
// This stands in for agent_ipc.c: a thread reads commands on stdin, one per
// line, and makes the same calls the IPC thread makes (agent_dispatch,
// agent_relay_dispatch) with the same wire structures, under the same lock.
// What a homebrew would be sent (an order) is printed on stdout.
//
//   relay open <module> <version>           a homebrew says Hello on bl:link
//   relay publish <module> <sub> <retained|volatile> <payload…>
//   relay close <module>
//   relay shutdown | relay resume            a manager asks the agent to leave / come back
//   pg open <version> | pg close | pg foreground <0|1>   PlayGuard's pg:agent session
//   console <command…>                       the made-up console (fake_console.c)
//   crash                                    exit at once, the last will not sent
//
// Answers: `OK …` or `ERR …`; and, as they come, `ORDER <module> <sub> <payload>`.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include <unistd.h>

#include "agent_core.h"
#include "agent_relay.h"

extern AgentShared g_shared;
extern AgentRelay  g_relay;
extern Mutex       g_lock;

bool fake_console_command(const char *line);
void fake_console_describe(char *out, size_t cap);

#define MAX_HOMEBREWS 4
static struct {
    char module[BL_APP_MODULE_MAX];
    int  slot;
} s_hb[MAX_HOMEBREWS];
static pthread_mutex_t s_out = PTHREAD_MUTEX_INITIALIZER;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    pthread_mutex_lock(&s_out);
    vprintf(fmt, ap);
    putchar('\n');
    fflush(stdout);
    pthread_mutex_unlock(&s_out);
    va_end(ap);
}

static int *slot_of(const char *module)
{
    for (int i = 0; i < MAX_HOMEBREWS; i++)
        if (s_hb[i].module[0] && !strcmp(s_hb[i].module, module)) return &s_hb[i].slot;
    return NULL;
}

static uint32_t call_relay(int *slot, uint32_t cmd, AgentCall *c)
{
    pthread_mutex_lock(&g_lock);
    const uint32_t rc = agent_relay_dispatch(&g_relay, slot, cmd, c);
    pthread_mutex_unlock(&g_lock);
    return rc;
}

static void relay_open(const char *module, const char *version)
{
    if (slot_of(module)) { say("ERR %s already open", module); return; }
    int *free_entry = NULL;
    for (int i = 0; i < MAX_HOMEBREWS && !free_entry; i++)
        if (!s_hb[i].module[0]) free_entry = &s_hb[i].slot;
    if (!free_entry) { say("ERR too many homebrews"); return; }
    BlRelayHello h;
    memset(&h, 0, sizeof(h));
    h.protocol = BL_RELAY_PROTOCOL;
    snprintf(h.module, sizeof(h.module), "%.32s", module);
    snprintf(h.version, sizeof(h.version), "%.23s", version);
    BlRelayHelloReply reply;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.in = &h; c.in_len = sizeof(h);
    c.out = &reply; c.out_cap = sizeof(reply);
    int slot = -1;
    const uint32_t rc = call_relay(&slot, BlRelayCmd_Hello, &c);
    if (rc || !reply.accepted || slot < 0) { say("ERR hello refused (rc 0x%x)", (unsigned)rc); return; }
    for (int i = 0; i < MAX_HOMEBREWS; i++)
        if (&s_hb[i].slot == free_entry) {
            snprintf(s_hb[i].module, sizeof(s_hb[i].module), "%.32s", module);
            s_hb[i].slot = slot;
        }
    // The whole version, as a homebrew sends it after Hello.
    memset(&c, 0, sizeof(c));
    c.buf = version; c.buf_len = strlen(version) + 1;
    call_relay(&slot, BlRelayCmd_SetVersion, &c);
    say("OK open %s console %s online %d", module, reply.console_id, reply.online);
}

static void relay_publish(const char *module, const char *sub, bool retained, const char *payload)
{
    int *slot = slot_of(module);
    if (!slot) { say("ERR %s not open", module); return; }
    static uint8_t buf[BL_RELAY_PAYLOAD_MAX + BL_RELAY_SUB_MAX + 2];
    const size_t n = bl_relay_encode_publish(sub, payload, strlen(payload), retained, buf, sizeof(buf));
    if (!n) { say("ERR cannot encode"); return; }
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf = buf; c.buf_len = n;
    const uint32_t rc = call_relay(slot, BlRelayCmd_Publish, &c);
    if (rc) say("ERR publish refused (rc 0x%x)", (unsigned)rc);
    else say("OK publish %s/%s", module, sub);
}

static void relay_close(const char *module)
{
    int *slot = slot_of(module);
    if (!slot) { say("ERR %s not open", module); return; }
    AgentCall c;
    memset(&c, 0, sizeof(c));
    call_relay(slot, BlRelayCmd_Close, &c);
    for (int i = 0; i < MAX_HOMEBREWS; i++)
        if (&s_hb[i].slot == slot) s_hb[i].module[0] = '\0';
    say("OK close %s", module);
}

static void relay_control(uint32_t cmd, const char *what)
{
    int slot = -1;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    const uint32_t rc = call_relay(&slot, cmd, &c);
    say(rc ? "ERR %s (rc 0x%x)" : "OK %s", what, (unsigned)rc);
}

static uint32_t call_pg(uint32_t cmd, AgentCall *c)
{
    pthread_mutex_lock(&g_lock);
    const uint32_t rc = agent_dispatch(&g_shared, cmd, c);
    pthread_mutex_unlock(&g_lock);
    return rc;
}

static void pg_open(const char *version)
{
    AgentHello h;
    memset(&h, 0, sizeof(h));
    h.protocol = AGENT_PROTOCOL;
    snprintf(h.version, sizeof(h.version), "%.23s", version);
    AgentHelloReply reply;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.in = &h; c.in_len = sizeof(h);
    c.out = &reply; c.out_cap = sizeof(reply);
    const uint32_t rc = call_pg(AgentCmd_Hello, &c);
    say(rc || !reply.accepted ? "ERR pg hello refused (rc 0x%x)" : "OK pg open", (unsigned)rc);
}

static void pg_foreground(bool on)
{
    const uint8_t v = on;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.in = &v; c.in_len = 1;
    const uint32_t rc = call_pg(AgentCmd_SetForeground, &c);
    say(rc ? "ERR pg foreground (rc 0x%x)" : "OK pg foreground", (unsigned)rc);
}

static void pg_close(void)
{
    pthread_mutex_lock(&g_lock);
    agent_session_closed(&g_shared);
    pthread_mutex_unlock(&g_lock);
    say("OK pg close");
}

static void *poll_orders(void *arg)
{
    (void)arg;
    for (;;) {
        for (int i = 0; i < MAX_HOMEBREWS; i++) {
            if (!s_hb[i].module[0]) continue;
            for (int n = 0; n < 8; n++) {
                static uint8_t buf[1 + BL_RELAY_SUB_MAX + BL_RELAY_ORDER_MAX];
                uint32_t len = 0;
                AgentCall c;
                memset(&c, 0, sizeof(c));
                c.out = &len; c.out_cap = sizeof(len);
                c.buf_out = buf; c.buf_out_cap = sizeof(buf);
                if (call_relay(&s_hb[i].slot, BlRelayCmd_PopOrder, &c) || !len) break;
                const char *sub;
                const void *payload;
                size_t plen;
                bool retained;
                if (bl_relay_decode_order(buf, len, &sub, &payload, &plen, &retained))
                    say("ORDER %s %s %.*s", s_hb[i].module, sub, (int)plen, (const char *)payload);
            }
        }
        const struct timespec ts = { 0, 100 * 1000 * 1000 };
        nanosleep(&ts, NULL);
    }
    return NULL;
}

static void command(char *line)
{
    char a[40] = "", b[BL_APP_MODULE_MAX + 8] = "", d[BL_RELAY_SUB_MAX] = "", e[16] = "";
    int at = 0;
    if (!strncmp(line, "console ", 8)) {
        say(fake_console_command(line + 8) ? "OK console" : "ERR console: not understood");
    } else if (!strcmp(line, "console")) {
        char out[256];
        fake_console_describe(out, sizeof(out));
        say("OK %s", out);
    } else if (sscanf(line, "relay open %32s %23s", a, d) == 2) {
        relay_open(a, d);
    } else if (sscanf(line, "relay publish %32s %95s %15s %n", a, d, e, &at) == 3 && at) {
        relay_publish(a, d, !strcmp(e, "retained"), line + at);
    } else if (sscanf(line, "relay close %32s", a) == 1) {
        relay_close(a);
    } else if (!strcmp(line, "relay shutdown")) {
        relay_control(BlRelayCmd_Shutdown, "shutdown");
    } else if (!strcmp(line, "relay resume")) {
        relay_control(BlRelayCmd_Resume, "resume");
    } else if (sscanf(line, "pg open %23s", a) == 1) {
        pg_open(a);
    } else if (!strcmp(line, "pg close")) {
        pg_close();
    } else if (sscanf(line, "pg foreground %39s", b) == 1) {
        pg_foreground(b[0] == '1');
    } else if (!strcmp(line, "crash")) {
        _exit(0);
    } else {
        say("ERR not understood: %.60s", line);
    }
}

static void *control(void *arg)
{
    (void)arg;
    char line[BL_RELAY_PAYLOAD_MAX + 200];
    while (fgets(line, sizeof(line), stdin)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (n) command(line);
    }
    // Stdin closed: whoever ran the agent has gone.
    _exit(0);
    return NULL;
}

void agent_ipc_start(void)
{
    for (int i = 0; i < MAX_HOMEBREWS; i++) s_hb[i].slot = -1;
    static pthread_t t1, t2;
    pthread_create(&t1, NULL, control, NULL);
    pthread_create(&t2, NULL, poll_orders, NULL);
    say("READY");
}
