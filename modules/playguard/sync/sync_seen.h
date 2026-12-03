// sync_seen — when PlayGuard last opened and last closed, as the agent saw it
// (its IPC session opening and closing), so that Home Assistant can tell a
// console whose PlayGuard has been closed for hours from one whose module is
// off. Plain C over a flat file, host-tested (tests/seen).
//
// The file, nand/<system>/sync/app_seen.txt, follows the `schema` rule:
//     schema=1
//     launched=1764800000    POSIX seconds (user clock) of the last opening
//     closed=1764803600      POSIX seconds of the last closing
// A key that is absent or not a number is unknown (0). A newer schema reads
// as unknown and is never written over; keys this version does not know are
// written back as they were read.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_kv.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_SEEN_SCHEMA   1
#define SYNC_SEEN_KEPT_MAX 256

typedef struct {
    uint64_t launched;   // the last opening, POSIX seconds; 0 unknown
    uint64_t closed;     // the last closing; 0 unknown (closed < launched: open since)
    BlKvFile file;
    char     kept[SYNC_SEEN_KEPT_MAX];
} SyncSeen;

// Reads `text` (nothing known on an empty one). `s` must not move afterwards:
// `file.kept` points into it.
void sync_seen_parse(SyncSeen *s, const char *text, size_t len);
// Whether the file may be written over (bl_kv_may_rewrite).
bool sync_seen_may_write(const SyncSeen *s);
// The file's text: its length, 0 when it does not fit or may not be written.
size_t sync_seen_write(const SyncSeen *s, char *out, size_t cap);
// Notes an opening / a closing at `ts`. false (nothing changed) when `ts` is 0
// or the value is already that one.
bool sync_seen_opened(SyncSeen *s, uint64_t ts);
bool sync_seen_closed(SyncSeen *s, uint64_t ts);

#ifdef __cplusplus
}
#endif
