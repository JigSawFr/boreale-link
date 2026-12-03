// sync_seen: the agent's note of when PlayGuard last opened and closed
// (schema rule: absent, newer, unknown key, not a number).
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "sync_seen.h"

static void load(SyncSeen *s, const char *text)
{
    sync_seen_parse(s, text, strlen(text));   // in place: `file.kept` points into the struct
}

static void test_absent_and_round_trip(void)
{
    SyncSeen s;
    load(&s, "");
    CHECK(s.launched == 0 && s.closed == 0 && sync_seen_may_write(&s));
    char out[256];
    CHECK(sync_seen_write(&s, out, sizeof(out)) && !strcmp(out, "schema=1\n"));   // nothing known: only the schema
    CHECK(sync_seen_opened(&s, 1764800000) && !sync_seen_opened(&s, 1764800000));  // the same value: no change
    CHECK(sync_seen_closed(&s, 1764803600) && !sync_seen_closed(&s, 1764803600));
    CHECK(!sync_seen_opened(&s, 0) && !sync_seen_closed(&s, 0) && s.launched == 1764800000);   // 0: not a time
    CHECK(sync_seen_write(&s, out, sizeof(out)) && !strcmp(out, "schema=1\nlaunched=1764800000\nclosed=1764803600\n"));
    SyncSeen t;
    load(&t, out);
    CHECK(t.launched == 1764800000 && t.closed == 1764803600);
    load(&t, "launched=5\n");   // no schema: 1
    CHECK(t.launched == 5 && t.closed == 0 && sync_seen_may_write(&t));
    CHECK(!sync_seen_write(&s, out, 8));   // does not fit
}

static void test_newer_schema_is_never_written_over(void)
{
    SyncSeen s;
    load(&s, "schema=2\nlaunched=1764800000\nclosed=1764803600\nnew=1\n");
    CHECK(s.launched == 0 && s.closed == 0);   // read as unknown
    CHECK(!sync_seen_may_write(&s));
    char out[128];
    CHECK(sync_seen_write(&s, out, sizeof(out)) == 0);
    CHECK(sync_seen_opened(&s, 10) && s.launched == 10);   // kept in memory
    load(&s, "schema=0\nlaunched=1\n");   // unreadable: as newer
    CHECK(!sync_seen_may_write(&s) && s.launched == 0);
}

static void test_unknown_key_and_bad_values(void)
{
    SyncSeen s;
    load(&s, "schema=1\nlaunched=12\nfuture=yes\nclosed=abc\n");
    CHECK(s.launched == 12 && s.closed == 0);   // not a number: unknown
    char out[256];
    CHECK(sync_seen_closed(&s, 20));
    CHECK(sync_seen_write(&s, out, sizeof(out)));
    CHECK(!strcmp(out, "schema=1\nlaunched=12\nclosed=20\nfuture=yes\n"));   // the unknown key written back, no duplicate
    load(&s, "launched=-5\nclosed=\nlaunched2=7\n");
    CHECK(s.launched == 0 && s.closed == 0);
    load(&s, "launched=99999999999999999999\n");   // too long to be a time
    CHECK(s.launched == 0);
}

int main(void)
{
    test_absent_and_round_trip();
    test_newer_schema_is_never_written_over();
    test_unknown_key_and_bad_values();
    CHECK_DONE("sync_seen");
}
