// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_log.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

char bl_log_level_char(BlLogLevel level)
{
    switch (level) {
    case BL_LOG_ERROR: return 'E';
    case BL_LOG_WARN:  return 'W';
    case BL_LOG_DEBUG: return 'D';
    case BL_LOG_VERBOSE: return 'V';
    default:           return 'I';
    }
}

const char *bl_log_level_name(BlLogLevel level)
{
    switch (level) {
    case BL_LOG_ERROR: return "error";
    case BL_LOG_WARN:  return "warn";
    case BL_LOG_DEBUG: return "debug";
    case BL_LOG_VERBOSE: return "verbose";
    default:           return "info";
    }
}

static bool iequals(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    return !*a && !*b;
}

bool bl_log_level_parse(const char *name, BlLogLevel *out)
{
    if (!name) return false;
    if (iequals(name, "error")) *out = BL_LOG_ERROR;
    else if (iequals(name, "warn") || iequals(name, "warning")) *out = BL_LOG_WARN;
    else if (iequals(name, "info")) *out = BL_LOG_INFO;
    else if (iequals(name, "debug")) *out = BL_LOG_DEBUG;
    else if (iequals(name, "verbose")) *out = BL_LOG_VERBOSE;
    else return false;
    return true;
}

uint32_t bl_log_clamp_kb(uint32_t kb)
{
    return kb < BL_LOG_KB_MIN ? BL_LOG_KB_MIN : kb > BL_LOG_KB_MAX ? BL_LOG_KB_MAX : kb;
}

uint32_t bl_log_clamp_keep(uint32_t n)
{
    return n < BL_LOG_KEEP_MIN ? BL_LOG_KEEP_MIN : n > BL_LOG_KEEP_MAX ? BL_LOG_KEEP_MAX : n;
}

size_t bl_log_format(char *out, size_t cap, bool known, unsigned h, unsigned m, unsigned s, unsigned ms,
                     BlLogLevel level, const char *module, const char *text)
{
    if (!cap) return 0;
    char mod[BL_LOG_MODULE_MAX];
    size_t k = 0;
    for (const char *p = module; p && *p && k < sizeof(mod) - 1; p++)
        mod[k++] = isspace((unsigned char)*p) ? '_' : *p;
    if (!k) mod[k++] = '-';
    mod[k] = '\0';
    int n;
    if (known) {
        n = snprintf(out, cap, "%02u:%02u:%02u.%03u %c %s %s", h % 24, m % 60, s % 60, ms % 1000,
                     bl_log_level_char(level), mod, text ? text : "");
    } else {
        n = snprintf(out, cap, "--:--:--.--- %c %s %s", bl_log_level_char(level), mod, text ? text : "");
    }
    if (n < 0) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n >= cap ? cap - 1 : (size_t)n;
}

static bool digits(const char *p, int n)
{
    for (int i = 0; i < n; i++)
        if (p[i] < '0' || p[i] > '9') return false;
    return true;
}

static unsigned num(const char *p, int n)
{
    unsigned v = 0;
    for (int i = 0; i < n; i++) v = v * 10 + (unsigned)(p[i] - '0');
    return v;
}

bool bl_log_parse(const char *line, BlLogLine *out)
{
    memset(out, 0, sizeof(*out));
    if (!line) return false;
    // "HH:MM:SS" first (the older format has nothing after but a space).
    if (line[0] == '-' && !strncmp(line, "--:--:--", 8)) {
        out->time_known = false;
    } else if (digits(line, 2) && line[2] == ':' && digits(line + 3, 2) && line[5] == ':' && digits(line + 6, 2)) {
        out->time_known = true;
        out->h = num(line, 2);
        out->m = num(line + 3, 2);
        out->s = num(line + 6, 2);
    } else {
        return false;
    }
    const char *p = line + 8;
    if (*p == '.') {
        if (!(p[1] == '-' ? !strncmp(p, ".---", 4) : digits(p + 1, 3))) return false;
        if (p[1] != '-') out->ms = num(p + 1, 3);
        p += 4;
    }
    if (*p != ' ') return false;
    p++;
    // The new format: a level letter, a module, then the text.
    if ((*p == 'E' || *p == 'W' || *p == 'I' || *p == 'D' || *p == 'V') && p[1] == ' ' && line[8] == '.') {
        out->level = *p == 'E' ? BL_LOG_ERROR : *p == 'W' ? BL_LOG_WARN : *p == 'D' ? BL_LOG_DEBUG : *p == 'V' ? BL_LOG_VERBOSE : BL_LOG_INFO;
        p += 2;
        size_t k = 0;
        while (*p && *p != ' ' && k < sizeof(out->module) - 1) out->module[k++] = *p++;
        out->module[k] = '\0';
        while (*p && *p != ' ') p++;   // a module longer than allowed: the rest is dropped
        if (*p == ' ') p++;
        if (!strcmp(out->module, "-")) out->module[0] = '\0';
        out->text = p;
        return true;
    }
    out->level = BL_LOG_INFO;   // the older format: "HH:MM:SS text"
    out->text = p;
    return true;
}

void bl_logbuf_init(BlLogBuf *b, char *storage, size_t cap)
{
    b->data = storage;
    b->cap = cap;
    b->len = 0;
    b->dropped = 0;
}

bool bl_logbuf_add(BlLogBuf *b, const char *line)
{
    const size_t n = strlen(line);
    if (b->len + n + 1 > b->cap) {
        b->dropped++;
        return false;
    }
    memcpy(b->data + b->len, line, n);
    b->len += n;
    b->data[b->len++] = '\n';
    return true;
}

size_t bl_logbuf_take(BlLogBuf *b, char *out, size_t cap)
{
    size_t at = 0;
    if (!cap) return 0;
    if (b->dropped) {
        const int n = snprintf(out, cap, "--:--:--.--- W log %lu lines dropped (the card was too slow)\n",
                               (unsigned long)b->dropped);
        if (n > 0 && (size_t)n < cap) at = (size_t)n;
    }
    // Whole lines only: what does not fit stays for the next take.
    size_t take = b->len;
    if (at + take >= cap) {
        take = 0;
        size_t last = 0;
        for (size_t i = 0; i < b->len; i++)
            if (b->data[i] == '\n' && at + i + 1 < cap) last = i + 1;
        take = last;
    }
    memcpy(out + at, b->data, take);
    at += take;
    out[at] = '\0';
    memmove(b->data, b->data + take, b->len - take);
    b->len -= take;
    b->dropped = 0;
    return at;
}

bool bl_log_rotated_name(const char *base, unsigned n, char *out, size_t cap)
{
    const int w = snprintf(out, cap, "%s.%u", base, n);
    return w > 0 && (size_t)w < cap;
}

void bl_log_rotate(const char *base, uint32_t keep)
{
    keep = bl_log_clamp_keep(keep);
    char from[160], to[160];
    // FAT: rename does not replace, the target goes first. Files past keep
    // (a lowered setting) go too.
    for (uint32_t i = keep; i <= BL_LOG_KEEP_MAX; i++)
        if (bl_log_rotated_name(base, i, to, sizeof(to))) remove(to);
    for (uint32_t i = keep - 1; i >= 1; i--) {
        if (!bl_log_rotated_name(base, i, from, sizeof(from)) || !bl_log_rotated_name(base, i + 1, to, sizeof(to))) continue;
        remove(to);
        rename(from, to);
    }
    if (bl_log_rotated_name(base, 1, to, sizeof(to))) {
        remove(to);
        rename(base, to);
    }
}

bool bl_log_append(const char *base, uint32_t max_kb, uint32_t keep, const char *data, size_t len)
{
    if (!len) return true;
    struct stat st;
    if (stat(base, &st) == 0 && st.st_size > 0 && (uint64_t)st.st_size + len > (uint64_t)bl_log_clamp_kb(max_kb) * 1024)
        bl_log_rotate(base, keep);
    const int fd = open(base, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return false;
    FILE *f = fdopen(fd, "ab");
    if (!f) {
        close(fd);
        return false;
    }
    const bool ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}
