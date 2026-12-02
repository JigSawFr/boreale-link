// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_trace.h"

#include <stdarg.h>
#include <stdio.h>

volatile int bl_trace_threshold = -1;
static BlTraceSink s_sink;
static volatile int s_level = BL_LOG_INFO;

void bl_trace_set(BlTraceSink sink)
{
    s_sink = sink;
    bl_trace_threshold = sink ? s_level : -1;
}

void bl_trace_level_set(BlLogLevel level)
{
    s_level = (int)level;
    if (s_sink) bl_trace_threshold = (int)level;
}

void bl_trace_emit(BlLogLevel level, const char *module, const char *fmt, ...)
{
    BlTraceSink sink = s_sink;
    if (!sink) return;
    char text[BL_LOG_LINE_MAX - 32];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    sink(level, module, text);
}
