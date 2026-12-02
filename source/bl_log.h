// bl_log — the line format and the rotating file of the Boréale journals
// (the agent's, and the homebrews' that adopt it), with no allocation.
//
// A line is one record:
//
//     HH:MM:SS.mmm L module text        10:42:07.315 I link connected (tls, 48 ms)
//
// L is E, W, I, D or V; module is a short word without spaces (net, link, ipc,
// clock, rules…), at most BL_LOG_MODULE_MAX - 1 characters. A line of the
// older format ("HH:MM:SS text") still reads: it is an Info line with no
// module. The time is the console's local time; "--:--:--.---" while unknown.
//
// Levels run Error < Warn < Info < Debug < Verbose. A threshold (agent.conf's
// `log_level`: error, warn, info, debug or verbose) lets a line through when
// its level is at or below it. Debug and Verbose are for the developer mode:
// the app writes them only while it is on (the agent does not know it). BL_LOG_ON is one integer
// comparison, to be written before any formatting, so a refused line costs
// nothing:
//
//     if (BL_LOG_ON(threshold, BL_LOG_DEBUG)) format_and_log(...);
//
// The file is written in groups (a BlLogBuf the caller fills from any thread
// under its own lock, then takes to write), rotated by size: base, then
// base.1 (the newest rotated) … base.N (the oldest), N = log_keep_files. A
// line is never split between two files.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BL_LOG_ERROR = 0,
    BL_LOG_WARN  = 1,
    BL_LOG_INFO  = 2,
    BL_LOG_DEBUG = 3,
    BL_LOG_VERBOSE = 4,
} BlLogLevel;

#define BL_LOG_ON(threshold, level) ((int)(level) <= (int)(threshold))

#define BL_LOG_MODULE_MAX 12
#define BL_LOG_LINE_MAX   256   // a whole line, newline excluded

// The rotation's limits (agent.conf's log_max_kb and log_keep_files).
#define BL_LOG_KB_MIN       256
#define BL_LOG_KB_MAX       2048
#define BL_LOG_KB_DEFAULT   512
#define BL_LOG_KEEP_MIN     1
#define BL_LOG_KEEP_MAX     10
#define BL_LOG_KEEP_DEFAULT 3

char        bl_log_level_char(BlLogLevel level);          // 'E', 'W', 'I', 'D', 'V'
const char *bl_log_level_name(BlLogLevel level);          // "error", "warn", "info", "debug", "verbose"
// The five thresholds: "error", "warn" (or "warning"), "info", "debug" and "verbose" (case-insensitive).
bool        bl_log_level_parse(const char *name, BlLogLevel *out);
uint32_t    bl_log_clamp_kb(uint32_t kb);
uint32_t    bl_log_clamp_keep(uint32_t n);

// Writes one line (no newline) into out: the time of day, the level, the
// module (empty or NULL: "-") and the text, cut to fit. `known` false puts
// the placeholder time. Returns the length, 0 when cap is 0.
size_t bl_log_format(char *out, size_t cap, bool known, unsigned h, unsigned m, unsigned s, unsigned ms,
                     BlLogLevel level, const char *module, const char *text);

typedef struct {
    unsigned   h, m, s, ms;
    bool       time_known;
    BlLogLevel level;
    char       module[BL_LOG_MODULE_MAX];   // "" for a line of the older format
    const char *text;                       // into the line parsed
} BlLogLine;

// Reads a line of either format; false when it is neither (a continuation, a
// blank). Never writes into the line.
bool bl_log_parse(const char *line, BlLogLine *out);

// ---- the write buffer ----

typedef struct {
    char    *data;
    size_t   cap;
    size_t   len;
    uint32_t dropped;   // lines that did not fit since the last take
} BlLogBuf;

void   bl_logbuf_init(BlLogBuf *b, char *storage, size_t cap);
// Appends line and a newline; a line that does not fit is dropped and counted.
bool   bl_logbuf_add(BlLogBuf *b, const char *line);
// Copies the pending lines to out (NUL-terminated, newline-ended), led by a
// "N lines dropped" record when some were, and empties the buffer. Returns the
// length; 0 when nothing is pending.
size_t bl_logbuf_take(BlLogBuf *b, char *out, size_t cap);

// ---- the rotating file ----

// "<base>.<n>" into out; false when it does not fit.
bool bl_log_rotated_name(const char *base, unsigned n, char *out, size_t cap);
// Shifts base.N-1 … base.1 up, base to base.1 and drops the oldest (and any
// file past N, from a lowered setting): base is
// left absent. keep is clamped.
void bl_log_rotate(const char *base, uint32_t keep);
// Appends len bytes (whole lines) to base, rotating first when they would take
// it past max_kb. Returns false when the file cannot be written.
bool bl_log_append(const char *base, uint32_t max_kb, uint32_t keep, const char *data, size_t len);

#ifdef __cplusplus
}
#endif
