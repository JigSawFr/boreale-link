// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_agent_conf.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void bl_agent_conf_defaults(BlAgentConf *c)
{
    memset(c, 0, sizeof(*c));
    c->check_versions = true;   // read-only requests to GitHub and switchbrew, twice a day: on unless the file says 0
    c->check_clock = true;      // verification only (never sets a clock), once a day: on unless the file says 0
    snprintf(c->ntp_server, sizeof(c->ntp_server), "%s", BL_AGENT_NTP_DEFAULT);
    c->log_level = BL_LOG_INFO;
    c->log_max_kb = BL_LOG_KB_DEFAULT;
    c->log_keep_files = BL_LOG_KEEP_DEFAULT;
    bl_kv_file_init(&c->file, c->kept, sizeof(c->kept));
    c->file.schema = BL_AGENT_CONF_SCHEMA;
}

bool bl_agent_ntp_valid(const char *host)
{
    if (!host || !*host || strlen(host) >= BL_AGENT_NTP_MAX) return false;
    for (const char *c = host; *c; c++)
        if (!isalnum((unsigned char)*c) && *c != '.' && *c != '-') return false;
    return true;
}

static void on_kv(void *ctx, const char *key, const char *value)
{
    BlAgentConf *c = (BlAgentConf *)ctx;
    bool b;
    if (!strcmp(key, "check_versions")) {
        if (bl_parse_bool(value, &b)) c->check_versions = b;
    } else if (!strcmp(key, "check_clock")) {
        if (bl_parse_bool(value, &b)) c->check_clock = b;
    } else if (!strcmp(key, "ntp_server")) {
        if (bl_agent_ntp_valid(value)) snprintf(c->ntp_server, sizeof(c->ntp_server), "%s", value);
    } else if (!strcmp(key, "log_level")) {
        BlLogLevel l;
        if (bl_log_level_parse(value, &l)) c->log_level = l;
    } else if (!strcmp(key, "log_max_kb") || !strcmp(key, "log_keep_files")) {
        char *end;
        const unsigned long v = strtoul(value, &end, 10);
        if (end != value && !*end) {
            if (key[4] == 'm') c->log_max_kb = bl_log_clamp_kb(v > BL_LOG_KB_MAX ? BL_LOG_KB_MAX : (uint32_t)v);
            else c->log_keep_files = bl_log_clamp_keep(v > BL_LOG_KEEP_MAX ? BL_LOG_KEEP_MAX : (uint32_t)v);
        }
    } else {
        bl_kv_keep(&c->file, key, value);
    }
}

void bl_agent_conf_set_check_versions(BlAgentConf *c, bool on) { c->check_versions = on; }
void bl_agent_conf_set_check_clock(BlAgentConf *c, bool on) { c->check_clock = on; }

bool bl_agent_conf_set_ntp_server(BlAgentConf *c, const char *host)
{
    if (host && !*host) host = BL_AGENT_NTP_DEFAULT;
    if (!bl_agent_ntp_valid(host)) return false;
    snprintf(c->ntp_server, sizeof(c->ntp_server), "%s", host);
    return true;
}

bool bl_agent_conf_set_log_level(BlAgentConf *c, BlLogLevel level)
{
    if (level != BL_LOG_ERROR && level != BL_LOG_INFO && level != BL_LOG_DEBUG) return false;
    c->log_level = level;
    return true;
}

void bl_agent_conf_set_log_rotation(BlAgentConf *c, uint32_t max_kb, uint32_t keep_files)
{
    c->log_max_kb = bl_log_clamp_kb(max_kb);
    c->log_keep_files = bl_log_clamp_keep(keep_files);
}

void bl_agent_conf_parse(BlAgentConf *c, const char *text, size_t len)
{
    bl_agent_conf_defaults(c);
    bl_kv_read(&c->file, text, len, on_kv, c);
}

bool bl_agent_conf_may_write(const BlAgentConf *c)
{
    return bl_kv_may_rewrite(&c->file, BL_AGENT_CONF_SCHEMA);
}

size_t bl_agent_conf_write(const BlAgentConf *c, char *out, size_t cap)
{
    const int n = snprintf(out, cap,
        "# Boréale agent: what it may ask of the network besides its broker (both checks are on by default, a key set to 0 turns one off), and its journal.\n"
        "schema=%u\ncheck_versions=%d\ncheck_clock=%d\nntp_server=%s\nlog_level=%s\nlog_max_kb=%u\nlog_keep_files=%u\n",
        (unsigned)BL_AGENT_CONF_SCHEMA, c->check_versions ? 1 : 0, c->check_clock ? 1 : 0, c->ntp_server,
        bl_log_level_name(c->log_level), (unsigned)c->log_max_kb, (unsigned)c->log_keep_files);
    if (n < 0 || (size_t)n >= cap) return 0;
    BlKvFile kept = c->file;
    kept.kept = (char *)c->kept;
    return bl_kv_write_kept(&kept, out, cap, (size_t)n);
}
