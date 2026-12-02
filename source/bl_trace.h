// bl_trace — the library's way to write to the journal of whoever uses it.
//
// The transport (net, TLS, MQTT, session, HTTP, NTP) has no journal of its
// own: it calls BL_TRACE, which hands one line (level, module, text) to the
// sink the caller installed, or to nothing when there is none. The level is
// tested before anything is formatted or evaluated: with no sink, or under the
// threshold, a call is one integer comparison.
//
//     BL_TRACE(BL_LOG_DEBUG, "net", "connected to %s in %u ms", host, ms);
//
// Levels (the same five everywhere, see bl_log.h): Error is a failure the
// user must know about, Warn a degraded step that goes on, Info a state change
// a person reads, Debug the steps and their durations and codes, Verbose every
// exchange (packets, bytes). Never put a secret (password, token) in a line.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include "bl_log.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*BlTraceSink)(BlLogLevel level, const char *module, const char *text);

// -1: nothing is written (no sink). Set by bl_trace_set, kept equal to the
// caller's log level by bl_trace_level_set.
extern volatile int bl_trace_threshold;

void bl_trace_set(BlTraceSink sink);                 // NULL removes it
void bl_trace_level_set(BlLogLevel level);
void bl_trace_emit(BlLogLevel level, const char *module, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

#define BL_TRACE(level, module, ...) \
    do { if (BL_LOG_ON(bl_trace_threshold, (level))) bl_trace_emit((level), (module), __VA_ARGS__); } while (0)

#ifdef __cplusplus
}
#endif
