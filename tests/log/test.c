// bl_log: levels, the line format and its reader (both formats), the write
// buffer and the rotating file.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bl_log.h"
#include "bl_trace.h"
#include "check.h"

static void test_levels(void)
{
    BlLogLevel l;
    CHECK(bl_log_level_parse("error", &l) && l == BL_LOG_ERROR);
    CHECK(bl_log_level_parse("Info", &l) && l == BL_LOG_INFO);
    CHECK(bl_log_level_parse("DEBUG", &l) && l == BL_LOG_DEBUG);
    CHECK(bl_log_level_parse("Warn", &l) && l == BL_LOG_WARN && bl_log_level_parse("warning", &l) && l == BL_LOG_WARN);
    CHECK(bl_log_level_parse("VERBOSE", &l) && l == BL_LOG_VERBOSE);
    CHECK(!bl_log_level_parse("trace", &l) && !bl_log_level_parse("", &l) && !bl_log_level_parse(NULL, &l));
    CHECK(!strcmp(bl_log_level_name(BL_LOG_WARN), "warn") && !strcmp(bl_log_level_name(BL_LOG_VERBOSE), "verbose"));
    // Each threshold lets through its own level and the ones below; Verbose shows everything.
    CHECK(BL_LOG_ON(BL_LOG_WARN, BL_LOG_WARN) && BL_LOG_ON(BL_LOG_WARN, BL_LOG_ERROR) && !BL_LOG_ON(BL_LOG_WARN, BL_LOG_INFO));
    CHECK(BL_LOG_ON(BL_LOG_VERBOSE, BL_LOG_VERBOSE) && BL_LOG_ON(BL_LOG_VERBOSE, BL_LOG_DEBUG) && !BL_LOG_ON(BL_LOG_DEBUG, BL_LOG_VERBOSE));
    CHECK(BL_LOG_ON(BL_LOG_ERROR, BL_LOG_ERROR) && !BL_LOG_ON(BL_LOG_ERROR, BL_LOG_WARN));
    CHECK(BL_LOG_ON(BL_LOG_INFO, BL_LOG_WARN) && BL_LOG_ON(BL_LOG_INFO, BL_LOG_INFO) && !BL_LOG_ON(BL_LOG_INFO, BL_LOG_DEBUG));
    CHECK(BL_LOG_ON(BL_LOG_DEBUG, BL_LOG_DEBUG));
    CHECK(bl_log_level_char(BL_LOG_ERROR) == 'E' && bl_log_level_char(BL_LOG_WARN) == 'W' &&
          bl_log_level_char(BL_LOG_INFO) == 'I' && bl_log_level_char(BL_LOG_DEBUG) == 'D' && bl_log_level_char(BL_LOG_VERBOSE) == 'V');
    CHECK(bl_log_clamp_kb(0) == 256 && bl_log_clamp_kb(1000) == 1000 && bl_log_clamp_kb(9999) == 2048);
    CHECK(bl_log_clamp_keep(0) == 1 && bl_log_clamp_keep(4) == 4 && bl_log_clamp_keep(50) == 10);
}

static void test_format_parse(void)
{
    char line[BL_LOG_LINE_MAX];
    CHECK(bl_log_format(line, sizeof(line), true, 10, 42, 7, 315, BL_LOG_DEBUG, "link", "took 48 ms") == 30);
    CHECK(!strcmp(line, "10:42:07.315 D link took 48 ms"));
    BlLogLine p;
    CHECK(bl_log_parse(line, &p) && p.time_known && p.h == 10 && p.m == 42 && p.s == 7 && p.ms == 315 &&
          p.level == BL_LOG_DEBUG && !strcmp(p.module, "link") && !strcmp(p.text, "took 48 ms"));
    bl_log_format(line, sizeof(line), true, 1, 2, 3, 4, BL_LOG_VERBOSE, "ipc", "cmd 7");
    CHECK(!strcmp(line, "01:02:03.004 V ipc cmd 7") && bl_log_parse(line, &p) && p.level == BL_LOG_VERBOSE && !strcmp(p.module, "ipc"));

    // No module, a module with a space, a module too long, an unknown time.
    bl_log_format(line, sizeof(line), true, 0, 0, 0, 0, BL_LOG_ERROR, NULL, "x");
    CHECK(!strcmp(line, "00:00:00.000 E - x"));
    CHECK(bl_log_parse(line, &p) && !p.module[0] && !strcmp(p.text, "x"));
    bl_log_format(line, sizeof(line), true, 1, 2, 3, 4, BL_LOG_INFO, "a b", "t");
    CHECK(!strcmp(line, "01:02:03.004 I a_b t"));
    bl_log_format(line, sizeof(line), true, 1, 2, 3, 4, BL_LOG_WARN, "averyveryverylongmodule", "t");
    CHECK(bl_log_parse(line, &p) && strlen(p.module) == BL_LOG_MODULE_MAX - 1 && p.level == BL_LOG_WARN);
    bl_log_format(line, sizeof(line), false, 0, 0, 0, 0, BL_LOG_INFO, "clock", "no time yet");
    CHECK(!strcmp(line, "--:--:--.--- I clock no time yet"));
    CHECK(bl_log_parse(line, &p) && !p.time_known && !strcmp(p.text, "no time yet"));

    // Cut to fit, never past the buffer.
    char small[20];
    CHECK(bl_log_format(small, sizeof(small), true, 1, 2, 3, 4, BL_LOG_INFO, "net", "a long text that does not fit") == 19);
    CHECK(small[19] == '\0' && bl_log_format(small, 0, true, 0, 0, 0, 0, BL_LOG_INFO, "x", "y") == 0);

    // The older format reads as an Info line without a module; a text that
    // starts with a letter and a space is not taken for a level.
    CHECK(bl_log_parse("09:15:00 link started (host)", &p) && p.level == BL_LOG_INFO && !p.module[0] &&
          !strcmp(p.text, "link started (host)"));
    CHECK(bl_log_parse("09:15:00 E x", &p) && p.level == BL_LOG_INFO && !strcmp(p.text, "E x"));
    // Not a record.
    CHECK(!bl_log_parse("", &p) && !bl_log_parse("  continued", &p) && !bl_log_parse("12:00 x", &p) &&
          !bl_log_parse("12:00:00.1 I m t", &p) && !bl_log_parse(NULL, &p));
}

static void test_buffer(void)
{
    char store[64], out[256];
    BlLogBuf b;
    bl_logbuf_init(&b, store, sizeof(store));
    CHECK(bl_logbuf_take(&b, out, sizeof(out)) == 0);
    CHECK(bl_logbuf_add(&b, "one") && bl_logbuf_add(&b, "two"));
    CHECK(bl_logbuf_take(&b, out, sizeof(out)) == 8 && !strcmp(out, "one\ntwo\n") && b.len == 0);

    // Full: the line is dropped and counted, the next take says so once.
    char big[40];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    CHECK(bl_logbuf_add(&b, big) && !bl_logbuf_add(&b, big) && !bl_logbuf_add(&b, big));
    CHECK(bl_logbuf_take(&b, out, sizeof(out)) > 0 && strstr(out, "W log 2 lines dropped") && strstr(out, big));
    CHECK(bl_logbuf_add(&b, "after") && bl_logbuf_take(&b, out, sizeof(out)) == 6 && !strcmp(out, "after\n"));

    // A destination too small takes whole lines only; the rest waits.
    CHECK(bl_logbuf_add(&b, "aaaa") && bl_logbuf_add(&b, "bbbb"));
    char tiny[8];
    CHECK(bl_logbuf_take(&b, tiny, sizeof(tiny)) == 5 && !strcmp(tiny, "aaaa\n") && b.len == 5);
    CHECK(bl_logbuf_take(&b, tiny, sizeof(tiny)) == 5 && !strcmp(tiny, "bbbb\n") && b.len == 0);
}

static bool exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static long size_of(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

static void test_rotation(void)
{
    char dir[] = "/tmp/bl_log_test_XXXXXX";
    REQUIRE(mkdtemp(dir));
    char base[128], f1[140], f2[140], f3[140], f4[140];
    snprintf(base, sizeof(base), "%s/agent.log", dir);
    CHECK(bl_log_rotated_name(base, 2, f2, sizeof(f2)) && !strcmp(f2 + strlen(dir), "/agent.log.2"));
    CHECK(!bl_log_rotated_name(base, 2, f2, 5));
    bl_log_rotated_name(base, 1, f1, sizeof(f1));
    bl_log_rotated_name(base, 2, f2, sizeof(f2));
    bl_log_rotated_name(base, 3, f3, sizeof(f3));
    bl_log_rotated_name(base, 4, f4, sizeof(f4));

    char line[101];
    memset(line, 'a', 99);
    line[99] = '\n';
    line[100] = '\0';
    for (int i = 0; i < 300; i++) CHECK(bl_log_append(base, 256, 2, line, 100));
    CHECK(size_of(base) == 30000 && !exists(f1));

    // 256 KB = 262144 B: past it the file moves to .1, whole lines in each.
    for (int i = 0; i < 2400; i++) bl_log_append(base, 256, 2, line, 100);
    CHECK(exists(f1) && !exists(f2));
    CHECK(size_of(f1) + size_of(base) == 2700 * 100 && size_of(f1) <= 256 * 1024 && size_of(f1) % 100 == 0);
    CHECK(size_of(base) > 0 && size_of(base) < 256 * 1024);

    // Keep 2: a second rotation shifts .1 to .2, a third drops the oldest.
    for (int i = 0; i < 5400; i++) bl_log_append(base, 256, 2, line, 100);
    CHECK(exists(f1) && exists(f2) && !exists(f3));
    for (int i = 0; i < 5400; i++) bl_log_append(base, 256, 2, line, 100);
    CHECK(exists(f2) && !exists(f3) && size_of(f2) <= 256 * 1024);

    // Keep 1, and a limit below the minimum is brought up to it.
    bl_log_rotate(base, 1);
    CHECK(!exists(base) && exists(f1) && !exists(f2));
    CHECK(bl_log_append(base, 0, 0, "x\n", 2) && size_of(base) == 2);
    CHECK(bl_log_append(base, 256, 3, "", 0));

    // A folder that does not exist: false, nothing thrown.
    CHECK(!bl_log_append("/tmp/bl_log_no_such_dir/agent.log", 256, 3, "x\n", 2));

    remove(base); remove(f1); remove(f2); remove(f3); remove(f4);
    rmdir(dir);
}

// bl_trace: nothing without a sink, the level cut before anything is evaluated,
// the library's lines reach the sink with their module and text.
static int s_got;
static BlLogLevel s_level;
static char s_module[16], s_text[256];
static void sink(BlLogLevel level, const char *module, const char *text)
{
    s_got++;
    s_level = level;
    snprintf(s_module, sizeof(s_module), "%s", module);
    snprintf(s_text, sizeof(s_text), "%s", text);
}

static int s_evaluated;
static int touch(void)
{
    return ++s_evaluated;
}

static void test_trace(void)
{
    // No sink: the threshold is below Error, so even an Error costs a comparison.
    BL_TRACE(BL_LOG_ERROR, "net", "nobody listens %d", touch());
    CHECK(s_evaluated == 0 && s_got == 0);

    bl_trace_set(sink);
    bl_trace_level_set(BL_LOG_INFO);
    BL_TRACE(BL_LOG_DEBUG, "net", "refused %d", touch());   // under the threshold: not even evaluated
    BL_TRACE(BL_LOG_VERBOSE, "net", "refused %d", touch());
    CHECK(s_evaluated == 0 && s_got == 0);
    BL_TRACE(BL_LOG_WARN, "mqtt", "kept %d", touch());
    CHECK(s_evaluated == 1 && s_got == 1 && s_level == BL_LOG_WARN && !strcmp(s_module, "mqtt") && !strcmp(s_text, "kept 1"));

    bl_trace_level_set(BL_LOG_VERBOSE);
    BL_TRACE(BL_LOG_VERBOSE, "tls", "read %u B", 512u);
    CHECK(s_got == 2 && s_level == BL_LOG_VERBOSE && !strcmp(s_text, "read 512 B"));
    bl_trace_level_set(BL_LOG_ERROR);
    BL_TRACE(BL_LOG_WARN, "net", "cut");
    CHECK(s_got == 2);

    // A long text is cut to the line, never overruns.
    bl_trace_level_set(BL_LOG_DEBUG);
    char big[600];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    BL_TRACE(BL_LOG_DEBUG, "net", "%s", big);
    CHECK(s_got == 3 && strlen(s_text) < BL_LOG_LINE_MAX);

    // The sink removed: silent again, and the level kept for the next sink.
    bl_trace_set(NULL);
    BL_TRACE(BL_LOG_ERROR, "net", "gone");
    CHECK(s_got == 3);
    bl_trace_set(sink);
    BL_TRACE(BL_LOG_DEBUG, "net", "back");
    CHECK(s_got == 4);
    bl_trace_set(NULL);
}

int main(void)
{
    test_trace();
    test_levels();
    test_format_parse();
    test_buffer();
    test_rotation();
    return CHECK_DONE("log: assertions passed");
}
