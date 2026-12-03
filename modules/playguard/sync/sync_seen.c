// sync_seen — see sync_seen.h.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "sync_seen.h"

static bool parse_ts(const char *v, uint64_t *out)
{
    if (!*v || strlen(v) > 15) return false;   // POSIX seconds: 15 digits is far beyond any date
    uint64_t n = 0;
    for (const char *p = v; *p; p++) {
        if (*p < '0' || *p > '9') return false;
        n = n * 10 + (uint64_t)(*p - '0');
    }
    *out = n;
    return true;
}

static void on_kv(void *ctx, const char *key, const char *value)
{
    SyncSeen *s = (SyncSeen *)ctx;
    uint64_t n = 0;
    if (!strcmp(key, "launched")) {
        if (parse_ts(value, &n)) s->launched = n;   // not a number: unknown, and not kept (it is a key of ours)
    } else if (!strcmp(key, "closed")) {
        if (parse_ts(value, &n)) s->closed = n;
    } else {
        bl_kv_keep(&s->file, key, value);   // a key of a later version: written back as read
    }
}

void sync_seen_parse(SyncSeen *s, const char *text, size_t len)
{
    memset(s, 0, sizeof(*s));
    bl_kv_file_init(&s->file, s->kept, sizeof(s->kept));
    bl_kv_read(&s->file, text, len, on_kv, s);
    // A newer (or unreadable) schema: its values may mean something else.
    if (s->file.schema > SYNC_SEEN_SCHEMA || s->file.schema == 0) s->launched = s->closed = 0;
}

bool sync_seen_may_write(const SyncSeen *s)
{
    return bl_kv_may_rewrite(&s->file, SYNC_SEEN_SCHEMA);
}

size_t sync_seen_write(const SyncSeen *s, char *out, size_t cap)
{
    if (!sync_seen_may_write(s)) return 0;
    int n = snprintf(out, cap, "schema=%u\n", SYNC_SEEN_SCHEMA);
    if (n < 0 || (size_t)n >= cap) return 0;
    if (s->launched) {
        const int m = snprintf(out + n, cap - (size_t)n, "launched=%" PRIu64 "\n", s->launched);
        if (m < 0 || (size_t)m >= cap - (size_t)n) return 0;
        n += m;
    }
    if (s->closed) {
        const int m = snprintf(out + n, cap - (size_t)n, "closed=%" PRIu64 "\n", s->closed);
        if (m < 0 || (size_t)m >= cap - (size_t)n) return 0;
        n += m;
    }
    return bl_kv_write_kept(&s->file, out, cap, (size_t)n);
}

bool sync_seen_opened(SyncSeen *s, uint64_t ts)
{
    if (!ts || s->launched == ts) return false;
    s->launched = ts;
    return true;
}

bool sync_seen_closed(SyncSeen *s, uint64_t ts)
{
    if (!ts || s->closed == ts) return false;
    s->closed = ts;
    return true;
}
