// The version a build carries, whole, through the two IPC services: the fixed
// fields of Hello and Info cut it at 23 characters (their size is frozen), the
// commands beside them carry the rest, and a peer from before them still works.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "agent_core.h"
#include "agent_relay.h"
#include "check.h"

// A full build: 24 characters, one more than the frozen fields hold.
#define FULL "1.10.0-dev.12345+abcdef0"
#define CUT  "1.10.0-dev.12345+abcdef"

static void test_sizes(void)
{
    CHECK(sizeof(FULL) - 1 == 24 && sizeof(FULL) <= AGENT_VERSION_MAX);
    CHECK(AGENT_WIRE_VERSION_MAX == 24 && BL_RELAY_WIRE_VERSION_MAX == 24);
    CHECK(sizeof(AgentHello) == 28 && sizeof(AgentHelloReply) == 44 && sizeof(AgentStatus) == 304);
    CHECK(sizeof(BlRelayHello) == 64 && sizeof(BlRelayInfo) == 32);
    CHECK(AGENT_VERSION_MAX >= 48 && BL_APP_VERSION_MAX >= 48);
}

static uint32_t call(AgentShared *s, uint32_t cmd, AgentCall *c)
{
    return agent_dispatch(s, cmd, c);
}

static void test_pg_agent(void)
{
    static AgentShared s;
    agent_shared_init(&s, FULL);

    // The agent's whole version needs no session.
    char out[AGENT_VERSION_MAX + 8];
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf_out = out;
    c.buf_out_cap = sizeof(out);
    CHECK(call(&s, AgentCmd_GetVersion, &c) == 0 && c.buf_out_len == sizeof(FULL) && !strcmp(out, FULL));
    c.buf_out_cap = 5;
    CHECK(call(&s, AgentCmd_GetVersion, &c) == AGENT_RC_BAD_INPUT);

    // Setting the app's version before the session is refused.
    memset(&c, 0, sizeof(c));
    c.buf = FULL;
    c.buf_len = sizeof(FULL);
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == AGENT_RC_NO_SESSION);

    // Hello (the frozen layout): the version of both sides is cut at 23.
    AgentHello h;
    memset(&h, 0, sizeof(h));
    h.protocol = AGENT_PROTOCOL;
    memcpy(h.version, FULL, sizeof(h.version) - 1);   // what PlayGuard's 24-byte field holds
    AgentHelloReply r;
    memset(&c, 0, sizeof(c));
    c.in = &h;
    c.in_len = sizeof(h);
    c.out = &r;
    c.out_cap = sizeof(r);
    CHECK(call(&s, AgentCmd_Hello, &c) == 0 && c.out_len == sizeof(r));
    CHECK(r.accepted == 1 && r.protocol == AGENT_PROTOCOL && !strcmp(r.version, CUT));
    CHECK(!strcmp(s.app_version, CUT));   // an app from before SetAppVersion stays at that

    // SetAppVersion: the whole one, with or without its NUL.
    memset(&c, 0, sizeof(c));
    c.buf = FULL;
    c.buf_len = sizeof(FULL);
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == 0 && !strcmp(s.app_version, FULL));
    c.buf_len = sizeof(FULL) - 1;
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == 0 && !strcmp(s.app_version, FULL));
    c.buf = "1.4.0";
    c.buf_len = 5;
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == 0 && !strcmp(s.app_version, "1.4.0"));

    // What does not fit, or says nothing, is refused and the version stays.
    char big[AGENT_VERSION_MAX + 1];
    memset(big, '9', sizeof(big));
    c.buf = big;
    c.buf_len = AGENT_VERSION_MAX;   // no room for the NUL
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == AGENT_RC_TOO_LARGE && !strcmp(s.app_version, "1.4.0"));
    c.buf_len = AGENT_VERSION_MAX - 1;
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == 0 && strlen(s.app_version) == AGENT_VERSION_MAX - 1);
    c.buf = "";
    c.buf_len = 1;
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == AGENT_RC_BAD_INPUT && strlen(s.app_version) == AGENT_VERSION_MAX - 1);
    c.buf = NULL;
    c.buf_len = 0;
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == AGENT_RC_BAD_INPUT);

    // A short version (a release) goes through Hello alone, as before.
    static AgentShared t;
    agent_shared_init(&t, "1.4.0");
    memset(&h, 0, sizeof(h));
    h.protocol = AGENT_PROTOCOL;
    snprintf(h.version, sizeof(h.version), "1.4.0");
    memset(&c, 0, sizeof(c));
    c.in = &h;
    c.in_len = sizeof(h);
    c.out = &r;
    c.out_cap = sizeof(r);
    CHECK(call(&t, AgentCmd_Hello, &c) == 0 && r.accepted && !strcmp(r.version, "1.4.0") && !strcmp(t.app_version, "1.4.0"));
    memset(&c, 0, sizeof(c));
    c.buf_out = out;
    c.buf_out_cap = sizeof(out);
    CHECK(call(&t, AgentCmd_GetVersion, &c) == 0 && !strcmp(out, "1.4.0"));
}

static void test_relay(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    agent_relay_set_version(&r, FULL);
    agent_relay_set_link(&r, "0123abcd", true);

    // Info (the frozen layout) cuts it, InfoVersion has it whole, with no session.
    BlRelayInfo info;
    int slot = -1;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.out = &info;
    c.out_cap = sizeof(info);
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_Info, &c) == 0 && c.out_len == sizeof(info));
    CHECK(info.protocol == BL_RELAY_PROTOCOL && !strcmp(info.version, CUT));
    char out[BL_RELAY_VERSION_MAX + 8];
    memset(&c, 0, sizeof(c));
    c.buf_out = out;
    c.buf_out_cap = sizeof(out);
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_InfoVersion, &c) == 0 && !strcmp(out, FULL) && c.buf_out_len == sizeof(FULL));
    c.buf_out_cap = 4;
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_InfoVersion, &c) == AGENT_RC_BAD_INPUT);

    // Hello cuts the homebrew's, SetVersion gives the whole.
    BlRelayHello h;
    BlRelayHelloReply rep;
    memset(&h, 0, sizeof(h));
    h.protocol = BL_RELAY_PROTOCOL;
    snprintf(h.module, sizeof(h.module), "playshelf");
    memcpy(h.version, FULL, sizeof(h.version) - 1);
    memset(&c, 0, sizeof(c));
    c.in = &h;
    c.in_len = sizeof(h);
    c.out = &rep;
    c.out_cap = sizeof(rep);
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_Hello, &c) == 0 && rep.accepted && slot >= 0);
    char module[BL_APP_MODULE_MAX], version[BL_RELAY_VERSION_MAX];
    CHECK(agent_relay_module_at(&r, slot, module, sizeof(module), version, sizeof(version)) && !strcmp(version, CUT));
    memset(&c, 0, sizeof(c));
    c.buf = FULL;
    c.buf_len = sizeof(FULL) - 1;
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_SetVersion, &c) == 0);
    CHECK(agent_relay_module_at(&r, slot, module, sizeof(module), version, sizeof(version)) && !strcmp(version, FULL));
    c.buf_len = 0;
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_SetVersion, &c) == AGENT_RC_BAD_INPUT);
    char big[BL_RELAY_VERSION_MAX];
    memset(big, '7', sizeof(big));
    c.buf = big;
    c.buf_len = sizeof(big);
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_SetVersion, &c) == AGENT_RC_TOO_LARGE);
    CHECK(agent_relay_module_at(&r, slot, module, sizeof(module), version, sizeof(version)) && !strcmp(version, FULL));

    // No session, no SetVersion.
    int none = -1;
    c.buf = FULL;
    c.buf_len = sizeof(FULL) - 1;
    CHECK(agent_relay_dispatch(&r, &none, BlRelayCmd_SetVersion, &c) == AGENT_RC_NO_SESSION);
    // A command neither knows is still "unknown": the answer an older peer gives these two.
    CHECK(agent_relay_dispatch(&r, &slot, 99, &c) == AGENT_RC_UNKNOWN_CMD);
    static AgentShared s;
    agent_shared_init(&s, FULL);
    CHECK(agent_dispatch(&s, 99, &c) == AGENT_RC_NO_SESSION || agent_dispatch(&s, 99, &c) == AGENT_RC_UNKNOWN_CMD);
}

int main(void)
{
    test_sizes();
    test_pg_agent();
    test_relay();
    CHECK_DONE("agent: ok");
}
