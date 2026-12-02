// bl_agent_conf — the agent's own settings, sd:/config/boreale/agent.conf: what
// it may ask of the network beyond its broker. Both checks are on by default
// (no file, or a key missing); a key set to 0 turns one off. The clock check is
// one SNTP sample a day, which compares the console's clocks with a time
// server and never sets them (setting a clock would reset the play time). A
// file that already says check_versions=0 stays off: only a homebrew that sets
// the key changes it.
//
//     schema=1
//     check_versions=1            read the newest Atmosphère, hekate, sys-patch, firmware and
//                                 boreale-ha (GitHub, switchbrew) every 12 h → latest.conf (default)
//     check_clock=1               compare the clocks with a time server every 24 h → latest.conf (default)
//     ntp_server=pool.ntp.org     the server for check_clock
//     log_level=info              the agent's journal: error, warn, info (default), debug or verbose
//     log_max_kb=512              size of agent.log before it rotates (256-2048)
//     log_keep_files=3            rotated files kept, agent.log.1 … .N (1-10)
//
// schema 2 added the three log keys (a schema 1 file reads with their
// defaults, and is written as schema 2 on the next save). The journal is
// BL_AGENT_LOG_FILE (bl_log.h gives its format and rotation); Debug is for a
// homebrew to offer only in its developer mode, it costs the agent nothing
// while off.
//
// A homebrew offers the keys through the setters below, then writes the
// file with bl_agent_conf_write (after bl_agent_conf_may_write); the agent
// notices the new file by its date.
//
// A bl_kv file with a `schema`: keys a version does not know are kept, a file
// of a newer schema read but never written over. No allocation.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "bl_kv.h"
#include "bl_log.h"
#include "bl_link_conf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BL_AGENT_CONF_FILE   BL_LINK_CONF_DIR "/agent.conf"   // under the SD card's root
#define BL_AGENT_LOG_FILE    BL_LINK_CONF_DIR "/agent.log"   // under the SD card's root
#define BL_AGENT_CONF_SCHEMA 2
#define BL_AGENT_NTP_MAX     64
#define BL_AGENT_NTP_DEFAULT "pool.ntp.org"
#define BL_AGENT_CONF_KEPT_MAX 256

typedef struct {
    bool     check_versions;
    bool     check_clock;
    char     ntp_server[BL_AGENT_NTP_MAX];
    BlLogLevel log_level;       // Error, Warn, Info, Debug or Verbose
    uint32_t log_max_kb;
    uint32_t log_keep_files;
    BlKvFile file;
    char     kept[BL_AGENT_CONF_KEPT_MAX];
} BlAgentConf;

void   bl_agent_conf_defaults(BlAgentConf *c);
void   bl_agent_conf_parse(BlAgentConf *c, const char *text, size_t len);
bool   bl_agent_conf_may_write(const BlAgentConf *c);
size_t bl_agent_conf_write(const BlAgentConf *c, char *out, size_t cap);
// Whether a host name can go to a time server's lookup: letters, digits, '.', '-'.
bool   bl_agent_ntp_valid(const char *host);
// Setters for a settings screen. The server is refused (false, nothing
// changed) when it is not a valid host name; an empty one puts the default back.
void   bl_agent_conf_set_check_versions(BlAgentConf *c, bool on);
void   bl_agent_conf_set_check_clock(BlAgentConf *c, bool on);
bool   bl_agent_conf_set_ntp_server(BlAgentConf *c, const char *host);
// Warn is not a setting (it comes with Info): refused (false, nothing changed).
bool   bl_agent_conf_set_log_level(BlAgentConf *c, BlLogLevel level);
// Out-of-range values are brought to the nearest limit (bl_log.h).
void   bl_agent_conf_set_log_rotation(BlAgentConf *c, uint32_t max_kb, uint32_t keep_files);

#ifdef __cplusplus
}
#endif
