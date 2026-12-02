// bl_agent_conf: both checks on by default, the setters, read and written back
// with the keys a version does not know.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "bl_agent_conf.h"
#include "check.h"

static void test_defaults(void)
{
    BlAgentConf c;
    bl_agent_conf_defaults(&c);
    CHECK(c.check_versions && c.check_clock && !strcmp(c.ntp_server, BL_AGENT_NTP_DEFAULT));   // both checks on by default
    bl_agent_conf_parse(&c, "", 0);   // an empty file: the same
    CHECK(c.check_versions && c.check_clock);
    bl_agent_conf_parse(&c, "check_versions=0\n", 17);   // an old file that says 0 stays off
    CHECK(!c.check_versions && c.check_clock);
    bl_agent_conf_parse(&c, "check_clock=0\n", 14);   // asked off: stays off
    CHECK(!c.check_clock);
}

static void test_round_trip(void)
{
    BlAgentConf c;
    const char *text = "schema=1\ncheck_versions=on\ncheck_clock=0\nntp_server=europe.pool.ntp.org\nfuture=1\n";
    bl_agent_conf_parse(&c, text, strlen(text));
    CHECK(c.check_versions && !c.check_clock && !strcmp(c.ntp_server, "europe.pool.ntp.org"));
    char out[512];
    const size_t n = bl_agent_conf_write(&c, out, sizeof(out));
    CHECK(n && strstr(out, "check_versions=1\ncheck_clock=0\nntp_server=europe.pool.ntp.org\n") && strstr(out, "future=1\n"));
    CHECK(bl_agent_conf_write(&c, out, 20) == 0);

    BlAgentConf d;
    bl_agent_conf_parse(&d, out, n);
    CHECK(d.check_versions && !d.check_clock);
}

static void test_setters(void)
{
    BlAgentConf c;
    const char *text = "schema=1\ncheck_versions=0\nfuture=1\n";
    bl_agent_conf_parse(&c, text, strlen(text));
    bl_agent_conf_set_check_versions(&c, true);
    bl_agent_conf_set_check_clock(&c, false);
    CHECK(bl_agent_conf_set_ntp_server(&c, "europe.pool.ntp.org"));
    CHECK(!bl_agent_conf_set_ntp_server(&c, "bad host!") && !strcmp(c.ntp_server, "europe.pool.ntp.org"));
    CHECK(!bl_agent_conf_set_ntp_server(&c, NULL));
    char out[512];
    const size_t n = bl_agent_conf_write(&c, out, sizeof(out));
    CHECK(n && strstr(out, "check_versions=1\ncheck_clock=0\nntp_server=europe.pool.ntp.org\n") && strstr(out, "future=1\n"));
    CHECK(bl_agent_conf_set_ntp_server(&c, "") && !strcmp(c.ntp_server, BL_AGENT_NTP_DEFAULT));   // empty: the default
}

static void test_invalid_and_newer(void)
{
    BlAgentConf c;
    const char *text = "check_versions=maybe\nntp_server=bad host!\n";
    bl_agent_conf_parse(&c, text, strlen(text));
    CHECK(c.check_versions && !strcmp(c.ntp_server, BL_AGENT_NTP_DEFAULT));   // not valid: the default stays
    CHECK(bl_agent_ntp_valid("0.fr.pool.ntp.org") && !bl_agent_ntp_valid("") && !bl_agent_ntp_valid("a b"));
    CHECK(!bl_agent_ntp_valid("a\nb=1"));

    const char *newer = "schema=3\ncheck_clock=1\n";
    bl_agent_conf_parse(&c, newer, strlen(newer));
    CHECK(c.check_clock && !bl_agent_conf_may_write(&c));
}

static void test_log_keys(void)
{
    BlAgentConf c;
    bl_agent_conf_defaults(&c);
    CHECK(c.log_level == BL_LOG_INFO && c.log_max_kb == BL_LOG_KB_DEFAULT && c.log_keep_files == BL_LOG_KEEP_DEFAULT);

    // A schema 1 file (before the journal): the defaults, and it may be rewritten.
    const char *old = "schema=1\ncheck_clock=0\nfuture=1\n";
    bl_agent_conf_parse(&c, old, strlen(old));
    CHECK(c.log_level == BL_LOG_INFO && c.log_max_kb == 512 && c.log_keep_files == 3 && bl_agent_conf_may_write(&c));

    const char *text = "schema=2\nlog_level=DEBUG\nlog_max_kb=1024\nlog_keep_files=5\nfuture=1\n";
    bl_agent_conf_parse(&c, text, strlen(text));
    CHECK(c.log_level == BL_LOG_DEBUG && c.log_max_kb == 1024 && c.log_keep_files == 5);
    char out[512];
    const size_t n = bl_agent_conf_write(&c, out, sizeof(out));
    CHECK(n && strstr(out, "schema=2\n") && strstr(out, "log_level=debug\nlog_max_kb=1024\nlog_keep_files=5\n") &&
          strstr(out, "future=1\n"));
    BlAgentConf d;
    bl_agent_conf_parse(&d, out, n);
    CHECK(d.log_level == BL_LOG_DEBUG && d.log_max_kb == 1024 && d.log_keep_files == 5);

    // Out of range: the nearest limit. Not a number or not a level: the default stays.
    const char *odd = "log_max_kb=10\nlog_keep_files=99\nlog_level=warn\n";
    bl_agent_conf_parse(&c, odd, strlen(odd));
    CHECK(c.log_max_kb == BL_LOG_KB_MIN && c.log_keep_files == BL_LOG_KEEP_MAX && c.log_level == BL_LOG_WARN);
    const char *junk = "log_max_kb=big\nlog_keep_files=0x4\nlog_level=trace\nlog_max_kb=99999999999\n";
    bl_agent_conf_parse(&c, junk, strlen(junk));
    CHECK(c.log_max_kb == BL_LOG_KB_MAX && c.log_keep_files == BL_LOG_KEEP_DEFAULT && c.log_level == BL_LOG_INFO);

    // The setters.
    CHECK(bl_agent_conf_set_log_level(&c, BL_LOG_ERROR) && c.log_level == BL_LOG_ERROR);
    CHECK(bl_agent_conf_set_log_level(&c, BL_LOG_WARN) && c.log_level == BL_LOG_WARN);
    CHECK(bl_agent_conf_set_log_level(&c, BL_LOG_VERBOSE) && c.log_level == BL_LOG_VERBOSE);
    CHECK(!bl_agent_conf_set_log_level(&c, (BlLogLevel)5) && c.log_level == BL_LOG_VERBOSE);
    bl_agent_conf_set_log_level(&c, BL_LOG_ERROR);
    bl_agent_conf_set_log_rotation(&c, 1, 0);
    CHECK(c.log_max_kb == BL_LOG_KB_MIN && c.log_keep_files == BL_LOG_KEEP_MIN);

    // A newer schema: read for the keys known, never written over.
    const char *newer = "schema=3\nlog_level=debug\nlog_max_kb=2048\n";
    bl_agent_conf_parse(&c, newer, strlen(newer));
    CHECK(c.log_level == BL_LOG_DEBUG && c.log_max_kb == 2048 && !bl_agent_conf_may_write(&c));
}

int main(void)
{
    test_defaults();
    test_round_trip();
    test_setters();
    test_invalid_and_newer();
    test_log_keys();
    return CHECK_DONE("agent_conf: assertions passed");
}
