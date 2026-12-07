// boreale-link — keeps the console's remote link (MQTT, Home Assistant) up
// while PlayGuard is closed: the same session engine as the app
// (source/sync/sync_engine.c), the console read and changed through the same
// service layer (source/core/), orders carried out through the same gate,
// unlock and relock (source/sync/sync_exec.c), and only under the "auto"
// policy; with "ask" they wait for PlayGuard.
//
// While PlayGuard runs it holds a pg:agent session (agent_ipc.c): the agent
// stays the only MQTT client, publishes what PlayGuard pushes, and hands it
// the orders; in the foreground PlayGuard is the only one to read pctl.
//
// Files (sd:/config/playguard/, as PlayGuard's): sync.conf (the settings,
// PlayGuard's Remote access screen) and sync/profiles.txt, shared by every
// system on the SD card; in this system's own folder, nand/<system>/sync/
// (core/nand_key.h): nro_state.txt (what PlayGuard last saved: records,
// read-only) and names.txt, and, written here, agent_state.txt (the records of
// what the agent changed) and agent_events.log (its orders, imported into
// PlayGuard's history); logs/reports/report_*.txt (reports asked for, named
// and pruned as PlayGuard's).
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <switch.h>

#include "agent_core.h"
#include "agent_relay.h"
#include "bl_agent_conf.h"
#include "bl_awake.h"
#include "bl_log.h"
#include "bl_app.h"
#include "bl_cache.h"
#include "bl_http.h"
#include "bl_latest.h"
#include "bl_ntp.h"
#include "bl_relay.h"
#include "bl_net.h"
#include "bl_trace.h"
#include "bl_tls.h"
#include "core/calendar.h"
#include "console_info.h"
#include "nand_key.h"
#include "pctl_ops.h"
#include "playstats.h"
#include "sync_engine.h"
#include "sync_icons.h"
#include "sync_state.h"
#include "sync_system.h"
#include "sync_notices.h"
#include "sync_rules.h"
#include "sync_seen.h"
#include "sync_titles.h"
#include "sync_watch.h"
#include "core/sysinfo.h"
#include "time_ops.h"
#include "core/write_guard.h"

#ifndef AGENT_VERSION
#define AGENT_VERSION "0.0.0"
#endif
#ifndef AGENT_BUILD
#define AGENT_BUILD ""   // unknown: the documents say null
#endif

#define DATA_DIR     "sdmc:/config/playguard"
#define CONF_PATH    DATA_DIR "/sync.conf"
#define LINK_PATH    "sdmc:/" BL_LINK_CONF_FILE   // the broker's settings, every Boréale homebrew's
#define SYNC_DIR     DATA_DIR "/sync"
#define PROFILES     SYNC_DIR "/profiles.txt"
#define REPORTS_DIR  DATA_DIR "/logs/reports"
#define ICON_CACHE   "sdmc:/" BL_CACHE_ICONS_DIR   // the homebrews' shared icons (bl_cache), read only

// This system's (nand/<key>/sync/), once the system is known (system_paths()).
static char g_system_dir[64];
static char NRO_STATE[96], AGENT_STATE[96], AGENT_EVENTS[96], NAMES[96], INTEGRATION[96], AGENT_WATCHDOG[96];
static char ICONS[96], AGENT_ICONS[96], TITLES[96];
static char RULES_JSON[96], RULES_STATE[96], WEEK_LEDGER[96], APP_SEEN[96];   // the local rules: PlayGuard's, and the agent's record
static bool g_emummc;

#define ACTIVITY_EVERY_MS (5 * 60 * 1000ULL)
#define CONF_CHECK_MS     (30 * 1000ULL)

// Where the loop is, and when it last turned (the system tick): what the
// watchdog says when a call never returns (seen on a console, the link then
// showed its last status for hours). Each part that calls a service names
// itself, and puts back the part it was called from.
static const char PHASE_LINK[] = "the link (network)";
static const char PHASE_HANDOVER[] = "the hand-over (network)";
static const char PHASE_ICON[] = "the game's icon (SD card, network)";
static const char *volatile g_phase = "start-up";
static volatile uint64_t g_turn_ms;

static const char *phase(const char *p)
{
    const char *was = g_phase;
    g_phase = p;
    return was;
}

// The wall clock read once a turn: a line logged, the watchdog's too, starts
// with its local time without calling the time service (it may be the call
// that hangs).
static volatile u64 g_wall_posix, g_wall_ms;
static volatile s32 g_wall_offset;   // local time minus UTC, in seconds

static void wall_read(uint64_t now_ms)
{
    u64 posix = 0;
    LocalTime t;
    if (!time_local_now(&posix, &t)) return;
    g_wall_offset = (s32)((s64)t.hour * 3600 + t.minute * 60 + t.second - (s64)(posix % 86400));
    g_wall_ms = now_ms;
    g_wall_posix = posix;
}

// The local date and time from it, "YYYY-MM-DD HH:MM:SS"; false while unknown.
static bool wall_stamp(char out[32])
{
    const u64 wall = g_wall_posix;
    if (!wall) return false;
    const uint64_t now = bl_now_ms(), read = g_wall_ms;
    const s64 local = (s64)(wall + (now > read ? (now - read) / 1000 : 0)) + g_wall_offset;
    const s64 days = local >= 0 ? local / 86400 : (local - 86399) / 86400;
    const unsigned s = (unsigned)(local - days * 86400);
    int y = 0;
    unsigned m = 0, d = 0;
    calendar_civil_from_days(days, &y, &m, &d);
    snprintf(out, 32, "%04d-%02u-%02u %02u:%02u:%02u", y, m, d, s / 3600, s / 60 % 60, s % 60);
    return true;
}

// A sysmodule: no applet, one fs session, a heap of its own.
u32 __nx_applet_type = AppletType_None;
u32 __nx_fs_num_sessions = 1;

#define INNER_HEAP_SIZE 0x180000
static char g_heap[INNER_HEAP_SIZE];

void __libnx_initheap(void)
{
    extern char *fake_heap_start;
    extern char *fake_heap_end;
    fake_heap_start = g_heap;
    fake_heap_end   = g_heap + INNER_HEAP_SIZE;
}

static bool s_sd_mounted;

void __appInit(void)
{
    Result rc = smInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    // The firmware version (the service layer gates commands on it), and
    // Atmosphère's mark (bit 31), as hbloader gives an application.
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) {
            u32 v = MAKEHOSVERSION(fw.major, fw.minor, fw.micro);
            if (R_SUCCEEDED(splInitialize())) {
                u64 ams = 0;
                if (R_SUCCEEDED(splGetConfig((SplConfigItem)65000, &ams))) v |= BIT(31);
                splExit();
            }
            hosversionSet(v);
        }
        setsysExit();
    }
    rc = fsInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    s_sd_mounted = R_SUCCEEDED(fsdevMountSdmc());
    timeInitialize();
}

void __appExit(void)
{
    timeExit();
    fsdevUnmountAll();
    fsExit();
    smExit();
}

// ---- shared with the IPC thread (agent_ipc.c) ----

AgentShared g_shared;
AgentRelay  g_relay;     // the bl:link sessions, under g_lock as well
Mutex       g_lock;
void        agent_ipc_start(void);

// ---- the journal ----
// One line per record, "HH:MM:SS.mmm L module text" (bl_log.h), into the ring
// PlayGuard reads and into agent.log on the card, written in groups by the loop
// (log_flush) and rotated by size. The level (agent.conf's log_level) is read
// before a line is formatted (ALOG, agent_core.h); the file's limits are the
// same file's log_max_kb and log_keep_files, read again when it changes.
volatile int g_log_level = BL_LOG_INFO;
static volatile uint32_t g_log_max_kb = BL_LOG_KB_DEFAULT, g_log_keep = BL_LOG_KEEP_DEFAULT;
#define AGENT_LOG_PATH   "sdmc:/" BL_AGENT_LOG_FILE
#define AGENT_CONF_PATH  "sdmc:/" BL_AGENT_CONF_FILE
#define LOG_BUF_SIZE     8192
#define LOG_FLUSH_MS     3000ULL
static char     g_log_store[LOG_BUF_SIZE];
static BlLogBuf g_log_buf;   // under g_lock
static uint64_t g_log_flushed_at;

// The local time of day from the wall clock read once a turn, to the
// millisecond (the time since that reading is the system tick's).
static bool wall_clock(unsigned *h, unsigned *m, unsigned *s, unsigned *ms)
{
    const u64 wall = g_wall_posix;
    if (!wall) return false;
    const uint64_t now = bl_now_ms(), read = g_wall_ms;
    s64 day_ms = (((s64)wall + g_wall_offset) * 1000 + (s64)(now > read ? now - read : 0)) % 86400000;
    if (day_ms < 0) day_ms += 86400000;
    *h = (unsigned)(day_ms / 3600000);
    *m = (unsigned)(day_ms / 60000 % 60);
    *s = (unsigned)(day_ms / 1000 % 60);
    *ms = (unsigned)(day_ms % 1000);
    return true;
}

void agent_logf(BlLogLevel level, const char *module, const char *fmt, ...)
{
    char text[BL_LOG_LINE_MAX - 32], line[BL_LOG_LINE_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    unsigned h = 0, m = 0, s = 0, ms = 0;
    const bool known = wall_clock(&h, &m, &s, &ms);
    bl_log_format(line, sizeof(line), known, h, m, s, ms, level, module, text);
    mutexLock(&g_lock);
    agent_log(&g_shared, line);
    bl_logbuf_add(&g_log_buf, line);
    mutexUnlock(&g_lock);
}

// The library's lines (net, tls, mqtt, link, http, ntp: bl_trace.h) come here,
// into the same journal and under the same level.
static void trace_sink(BlLogLevel level, const char *module, const char *text)
{
    agent_logf(level, module, "%s", text);
}

// The lines waiting go to the card: at most every LOG_FLUSH_MS, or at once
// when the buffer is over half full. From the loop only (the card may be slow:
// the watchdog names the phase).
static void log_flush(uint64_t now)
{
    static char out[LOG_BUF_SIZE + 128];
    mutexLock(&g_lock);
    const size_t pending = g_log_buf.len;
    mutexUnlock(&g_lock);
    if (!pending || (now - g_log_flushed_at < LOG_FLUSH_MS && pending < LOG_BUF_SIZE / 2)) return;
    g_log_flushed_at = now;
    mutexLock(&g_lock);
    const size_t n = bl_logbuf_take(&g_log_buf, out, sizeof(out));
    mutexUnlock(&g_lock);
    if (n) bl_log_append(AGENT_LOG_PATH, g_log_max_kb, g_log_keep, out, n);
}

// agent.conf's level and rotation, applied: the checks thread reads the file
// when its date changes, and once at start (before the first line).
static void log_conf_apply(const BlAgentConf *c)
{
    const int was = g_log_level;
    g_log_level = (int)c->log_level;
    bl_trace_level_set(c->log_level);
    g_log_max_kb = c->log_max_kb;
    g_log_keep = c->log_keep_files;
    if (was != (int)c->log_level)
        agent_logf(BL_LOG_INFO, "log", "level %s, file %u KB x %u", bl_log_level_name(c->log_level),
                   (unsigned)c->log_max_kb, (unsigned)c->log_keep_files);
}

// ---- files ----

static size_t read_file(const char *path, char *out, size_t cap)
{
    const uint64_t t0 = bl_now_ms();
    FILE *f = fopen(path, "rb");
    if (!f) {
        ALOG(BL_LOG_VERBOSE, "sd", "read %s: absent (errno %d)", strrchr(path, '/') ? strrchr(path, '/') + 1 : path, errno);
        return 0;
    }
    const size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = '\0';
    ALOG(BL_LOG_VERBOSE, "sd", "read %s: %u B in %u ms", strrchr(path, '/') ? strrchr(path, '/') + 1 : path, (unsigned)n,
         (unsigned)(bl_now_ms() - t0));
    return n;
}

// A file opened for writing, created owner-writable only (fopen would ask
// for 0666; the SD card's FAT keeps no modes, but nothing should ask for it).
static FILE *open_write(const char *path, bool append)
{
    const int fd = open(path, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC), 0644);
    if (fd < 0) return NULL;
    FILE *f = fdopen(fd, append ? "ab" : "wb");
    if (!f) close(fd);
    return f;
}

static bool write_file_raw(const char *path, const char *text, size_t len)
{
    // As PlayGuard's paths::atomic_write (sync.conf is written by both):
    // "<path>.part", renamed "<path>.tmp" once whole, so a ".tmp" is always
    // a complete file and a write cut short leaves only a ".part".
    char tmp[160], part[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    snprintf(part, sizeof(part), "%s.part", path);
    struct stat st;
    // A write stopped between removing the file and renaming its ".tmp":
    // that ".tmp" is the only good copy, put in place first.
    if (stat(path, &st) != 0 && stat(tmp, &st) == 0) rename(tmp, path);
    FILE *f = open_write(part, false);
    if (!f) {
        ALOG(BL_LOG_DEBUG, "sd", "cannot open %s for writing (errno %d)", part, errno);
        return false;
    }
    // On the card before the old file goes: a power loss cannot leave an
    // empty one.
    const bool ok = fwrite(text, 1, len, f) == len && fflush(f) == 0 && fsync(fileno(f)) == 0;
    if (fclose(f) != 0 || !ok) {
        ALOG(BL_LOG_DEBUG, "sd", "write of %s cut short (errno %d)", part, errno);
        remove(part);
        return false;
    }
    // An older ".tmp" next to the file goes (FAT: no rename over a file);
    // without the file it is kept, and this write fails rather than lose it.
    if (stat(path, &st) == 0) remove(tmp);
    if (rename(part, tmp) != 0) {
        ALOG(BL_LOG_DEBUG, "sd", "rename %s to .tmp failed (errno %d)", part, errno);
        remove(part);
        return false;
    }
    remove(path);
    return rename(tmp, path) == 0;
}

static bool write_file(const char *path, const char *text, size_t len)
{
    const uint64_t t0 = bl_now_ms();
    const bool ok = write_file_raw(path, text, len);
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    if (ok) ALOG(BL_LOG_DEBUG, "sd", "wrote %s: %u B in %u ms", name, (unsigned)len, (unsigned)(bl_now_ms() - t0));
    else ALOG(BL_LOG_ERROR, "sd", "cannot write %s (%u B, errno %d, %u ms)", name, (unsigned)len, errno, (unsigned)(bl_now_ms() - t0));
    return ok;
}

static uint64_t mtime_of(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? (uint64_t)st.st_mtime : 0;
}

static bool exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

// The SD card at boot may come a moment after the agent: retried for about
// 10 s (as the recovery sysmodule does), then again by the main loop.
static bool wait_for_sd(int tries)
{
    for (int i = 0; i < tries && !s_sd_mounted; i++) {
        svcSleepThread(250000000ULL);
        const Result rc = fsdevMountSdmc();
        s_sd_mounted = R_SUCCEEDED(rc);
        if (s_sd_mounted) ALOG(BL_LOG_INFO, "sd", "card mounted after %d try(ies)", i + 1);
        else ALOG(BL_LOG_VERBOSE, "sd", "mount try %d/%d failed: 0x%x", i + 1, tries, (unsigned)rc);
    }
    if (!s_sd_mounted) ALOG(BL_LOG_WARN, "sd", "card not mounted after %d try(ies)", tries);
    return s_sd_mounted;
}

// The folders, each level in turn (mkdir makes one).
static void make_dirs(void)
{
    mkdir("sdmc:/config", 0777);
    mkdir(DATA_DIR, 0777);
    mkdir(SYNC_DIR, 0777);
    mkdir("sdmc:/config/boreale", 0777);   // agent.conf, latest.conf, agent.log
    mkdir(DATA_DIR "/nand", 0777);
    mkdir(g_system_dir, 0777);
    char sync_dir[80];
    snprintf(sync_dir, sizeof(sync_dir), "%s/sync", g_system_dir);
    mkdir(sync_dir, 0777);
}

// This system's folder, named as PlayGuard names it (util/nand.hpp).
static void system_paths(void)
{
    static SysInfo si;
    sysinfo_get(&si);
    const SysStorage storage = sysinfo_storage(&si);
    g_emummc = storage == SysStorage_EmuMMC;
    ALOG(BL_LOG_DEBUG, "agent", "system: %s (storage %d)", g_emummc ? "emuMMC" : "sysMMC", (int)storage);
    snprintf(g_system_dir, sizeof(g_system_dir), DATA_DIR "/nand/%s",
             nand_key_name(storage != SysStorage_Unknown, g_emummc));
    snprintf(NRO_STATE, sizeof(NRO_STATE), "%s/sync/nro_state.txt", g_system_dir);
    snprintf(AGENT_STATE, sizeof(AGENT_STATE), "%s/sync/agent_state.txt", g_system_dir);
    snprintf(AGENT_EVENTS, sizeof(AGENT_EVENTS), "%s/sync/agent_events.log", g_system_dir);
    snprintf(NAMES, sizeof(NAMES), "%s/sync/names.txt", g_system_dir);
    snprintf(INTEGRATION, sizeof(INTEGRATION), "%s/sync/integration.json", g_system_dir);
    snprintf(AGENT_WATCHDOG, sizeof(AGENT_WATCHDOG), "%s/sync/agent_watchdog.log", g_system_dir);
    snprintf(ICONS, sizeof(ICONS), "%s/sync/icons.txt", g_system_dir);
    snprintf(AGENT_ICONS, sizeof(AGENT_ICONS), "%s/sync/agent_icons.txt", g_system_dir);
    snprintf(TITLES, sizeof(TITLES), "%s/sync/titles.txt", g_system_dir);
    snprintf(RULES_JSON, sizeof(RULES_JSON), "%s/rules.json", g_system_dir);
    snprintf(RULES_STATE, sizeof(RULES_STATE), "%s/sync/rules_state.txt", g_system_dir);
    snprintf(WEEK_LEDGER, sizeof(WEEK_LEDGER), "%s/sync/week_ledger.txt", g_system_dir);
    snprintf(APP_SEEN, sizeof(APP_SEEN), "%s/sync/app_seen.txt", g_system_dir);
}

// ---- the agent's state ----

static SyncConf      g_conf;
static bool          g_conf_ok;
static uint64_t      g_conf_mtime, g_link_mtime, g_nro_mtime, g_conf_checked;
static BlLinkConf    g_link;
static AgentNroState g_nro;
static SyncRecords   g_records;
static char          g_firmware[16];
static char          g_today[11];
static SyncEngine    g_engine;
static bool          g_engine_on;
static BlTcp         g_tcp;
static BlTls         g_tls;
static bool          g_sockets;
static bool          g_stopped;   // asked to leave (bl:link's Shutdown): offline until Resume or the process ends

// What the checks thread found (latest.conf), for the system document: written
// there, read by the loop. g_checks_on: agent.conf asks for a check at least,
// so that the document says "checked" or "not yet" instead of saying nothing.
static BlLatest      g_latest;
static bool          g_checks_on;

static char     g_text[0x4000];          // files read
// The local rules (rules_tick, further down); the state tells the pauses.
static SyncRules      g_rules;
static SyncRulesState g_rules_state;
static SyncBreaksState g_breaks;      // the pauses' block in progress (memory only)
static SyncWeekView   g_week_view;    // the weekly budget and the week, as the last reading found them
static bool           g_rules_state_read;
static uint64_t       g_rules_at;
static char           g_rules_last[32];   // the last failure logged, not said again every minute
static char     g_doc[AGENT_DOC_LARGE];  // documents taken from the shared state
static char     g_activity[AGENT_DOC_STATE];
static size_t   g_activity_len;
static uint64_t g_activity_at;
static uint32_t g_activity_s;            // today's total, for the state
static bool     g_activity_ok;
static u64      g_playing, g_playing_since;
static u64      g_waiting;               // none in front: the one suspended in the background
static bool     g_front_ok;              // the last read of what is in front worked
static PlayLogTotal g_totals[PLAYSTATS_MAX];
static size_t   g_n_totals;
static PlayLogAccountDays g_accounts[PLAYSTATS_MAX_ACCOUNTS];
static size_t   g_n_accounts;            // SIZE_MAX: not known
static u8       g_day_wday[7];

static void load_conf(void)
{
    sync_conf_defaults(&g_conf);
    const size_t n = read_file(CONF_PATH, g_text, sizeof(g_text));
    g_conf_ok = n > 0 && sync_conf_parse(&g_conf, g_text, n);
    // The broker's settings are link.conf's alone.
    const size_t l = read_file(LINK_PATH, g_text, sizeof(g_text));
    bl_link_conf_defaults(&g_link);
    if (l > 0) {
        bl_link_conf_parse(&g_link, g_text, l);
        sync_conf_from_link(&g_conf, &g_link);
        g_conf_ok = true;
    }
    g_conf.emummc = g_emummc;   // this system's device (sync_conf_device_id)
    g_conf_mtime = mtime_of(CONF_PATH);
    g_link_mtime = mtime_of(LINK_PATH);
    ALOG(BL_LOG_DEBUG, "conf", "sync.conf %u B, link.conf %u B: %s, link %s, %.64s:%u %s, policy %d, poll %u s, order delay %u min",
         (unsigned)n, (unsigned)l, g_conf_ok ? "read" : "unreadable", g_conf.enabled ? "on" : "off", g_conf.host,
         (unsigned)g_conf.port, g_conf.tls ? "tls" : "tcp", (int)g_conf.policy, (unsigned)g_conf.poll_s,
         (unsigned)g_conf.order_ttl_min);
    ALOG(BL_LOG_VERBOSE, "conf", "publish: activity %d, games %d, icons %d, serial %d; remote timer writes %d, ha discovery %d",
         g_conf.publish_activity, g_conf.publish_games, g_conf.publish_icons, g_conf.publish_serial,
         g_conf.remote_timer_writes, g_conf.ha_discovery);
}

// PlayGuard's module: carried only while its registry file
// (config/boreale/apps/playguard.conf, written by PlayGuard) unlocks it and
// its .nro is still on the SD card. Without it the agent publishes the
// console's own documents and relays, reads no parental controls, takes no
// order of PlayGuard's and does not announce it.
static bool g_module_on;

// The `version` PlayGuard wrote in that file at its last start: what the
// documents say of the app when no session has said it since the agent
// started (remember_app_version).
static char g_conf_app_version[AGENT_VERSION_MAX];

static bool module_read(void)
{
    static BlApp app;
    char rel[BL_APP_PATH_MAX], path[BL_APP_PATH_MAX + 8];
    if (!bl_app_path("playguard", rel, sizeof(rel))) return false;
    snprintf(path, sizeof(path), "sdmc:/%s", rel);
    const size_t n = read_file(path, g_text, sizeof(g_text));
    bl_app_defaults(&app);
    if (n) bl_app_parse(&app, g_text, n);
    // Kept even when the module is off (the app is installed, only its .nro or
    // `publish` says otherwise); a read that failed keeps the last one.
    if (n && app.version[0]) snprintf(g_conf_app_version, sizeof(g_conf_app_version), "%.*s", AGENT_VERSION_MAX - 1, app.version);
    if (!bl_app_unlocks(&app)) {
        ALOG(BL_LOG_VERBOSE, "agent", "PlayGuard's registry: %s, does not unlock the module", n ? "read" : "absent");
        return false;
    }
    snprintf(path, sizeof(path), "sdmc:/%s", app.nro);
    const bool there = exists(path);
    ALOG(BL_LOG_VERBOSE, "agent", "PlayGuard's registry: unlocked, version %.47s, .nro %s", g_conf_app_version, there ? "present" : "missing");
    return there;
}

// Off only after a few reads in a row: a card that did not answer once must
// not clear the module's documents from the broker.
#define MODULE_OFF_READS 3

static void module_refresh(void)
{
    static unsigned off_reads;
    const bool on = module_read();
    off_reads = on ? 0 : off_reads + 1;
    if (!on && off_reads && g_module_on) ALOG(BL_LOG_DEBUG, "agent", "module read off (%u/%u)", off_reads, (unsigned)MODULE_OFF_READS);
    if (on == g_module_on || (!on && off_reads < MODULE_OFF_READS)) return;
    g_module_on = on;
    if (g_engine_on) sync_engine_set_module(&g_engine, on);
    ALOG(BL_LOG_INFO, "agent", "PlayGuard's module is %s", on ? "on" : "off");
}

static void save_records(void)
{
    char out[512];
    const size_t n = sync_records_write(&g_records, out, sizeof(out));
    if (n) write_file(AGENT_STATE, out, n);
    ALOG(BL_LOG_DEBUG, "records", "saved (%u B)", (unsigned)n);
    mutexLock(&g_lock);
    g_shared.records.valid = 1;
    g_shared.records.records = g_records;
    mutexUnlock(&g_lock);
}

// PlayGuard's records when it saved after the agent last did, else the agent's.
static void load_records(void)
{
    const size_t n = read_file(NRO_STATE, g_text, sizeof(g_text));
    agent_nro_parse(&g_nro, n ? g_text : NULL, n);
    g_nro_mtime = mtime_of(NRO_STATE);
    sync_records_clear(&g_records);
    if (g_nro.known && g_nro_mtime >= mtime_of(AGENT_STATE)) {
        g_records = g_nro.records;
        ALOG(BL_LOG_DEBUG, "records", "taken from PlayGuard's nro_state.txt (%u B)", (unsigned)n);
    } else {
        const size_t m = read_file(AGENT_STATE, g_text, sizeof(g_text));
        if (m) sync_records_parse(&g_records, g_text, m);
        ALOG(BL_LOG_DEBUG, "records", "taken from agent_state.txt (%u B)%s", (unsigned)m, g_nro.known ? ", older than the agent's" : "");
    }
    mutexLock(&g_lock);
    g_shared.records.valid = 1;
    g_shared.records.records = g_records;
    mutexUnlock(&g_lock);
}

static bool may_write(void)
{
    return agent_may_write(&g_nro, g_firmware);
}

// ---- the console ----

// "YYYY-MM-DD" of a local time (`out` holds 11 bytes).
static void date_of(const LocalTime *t, char out[11])
{
    char text[24];
    snprintf(text, sizeof(text), "%04u-%02u-%02u", (unsigned)t->year % 10000u, (unsigned)t->month % 100u,
             (unsigned)t->day % 100u);
    memcpy(out, text, 10);
    out[10] = '\0';
}

static void today_text(char out[11], int *weekday)
{
    LocalTime t;
    u64 now = 0;
    if (time_local_now(&now, &t)) {
        date_of(&t, out);
        if (weekday) *weekday = t.wday;
    } else {
        out[0] = '\0';
        if (weekday) *weekday = -1;
    }
}

// Each account's time on day k (days back), in `out`: NULL when not known.
static const SyncAccountTime *accounts_of(int k, SyncAccountTime out[PLAYSTATS_MAX_ACCOUNTS], size_t *n)
{
    *n = 0;
    if (g_n_accounts == SIZE_MAX) return NULL;
    for (size_t i = 0; i < g_n_accounts; i++) {
        out[i].uid[0] = g_accounts[i].uid[0];
        out[i].uid[1] = g_accounts[i].uid[1];
        out[i].seconds = g_accounts[i].day_s[k];
    }
    *n = g_n_accounts;
    return out;
}

// What each title is (sync_titles.h): PlayGuard's titles.txt, read with
// each read of the play log; without it, or for a title it does not list
// (one installed since PlayGuard last ran), the title's ID says.
static SyncTitles g_titles;

static void load_titles(void)
{
    const size_t n = read_file(TITLES, g_text, sizeof(g_text));
    sync_titles_parse(&g_titles, g_text, n);
}

static void read_activity(uint64_t now_ms, bool force)
{
    if (!force && g_activity_at && now_ms - g_activity_at < ACTIVITY_EVERY_MS) return;
    g_activity_at = now_ms;
    u64 now = 0;
    Result rc = 0;
    const uint64_t t0 = bl_now_ms();
    const char *was = phase("the play log (pdm)");
    g_n_totals = playstats_days(g_totals, PLAYSTATS_MAX, &now, g_day_wday, &g_playing, &g_playing_since, &g_waiting,
                                g_accounts, PLAYSTATS_MAX_ACCOUNTS, &g_n_accounts, &rc);
    phase(was);
    g_activity_ok = R_SUCCEEDED(rc);
    const uint64_t t1 = bl_now_ms();
    phase("titles.txt (SD card)");
    load_titles();
    phase(was);
    g_activity_s = 0;
    for (size_t i = 0; i < g_n_totals; i++) g_activity_s += g_totals[i].today_s;
    ALOG(g_activity_ok ? BL_LOG_DEBUG : BL_LOG_WARN, "pdm", "play log: %u game(s), %u account(s), today %u s, rc 0x%x, %u ms (titles %u ms)%s",
         (unsigned)g_n_totals, (unsigned)(g_n_accounts == SIZE_MAX ? 0 : g_n_accounts), (unsigned)g_activity_s, (unsigned)rc,
         (unsigned)(t1 - t0), (unsigned)(bl_now_ms() - t1), force ? " (forced)" : "");
    if (!g_activity_ok) {
        g_activity_len = 0;
        return;
    }
    ALOG(BL_LOG_VERBOSE, "pdm", "now playing %016llX since %llu, waiting %016llX", (unsigned long long)g_playing,
         (unsigned long long)g_playing_since, (unsigned long long)g_waiting);
    // Today's document (k = 0).
    static SyncAppTime apps[PLAYSTATS_MAX];
    size_t n = 0;
    for (size_t i = 0; i < g_n_totals; i++)
        if (g_totals[i].today_s) apps[n++] = (SyncAppTime){ g_totals[i].app_id, g_totals[i].today_s };
    char date[11];
    today_text(date, NULL);
    SyncActivity a;
    memset(&a, 0, sizeof(a));
    a.source = "agent";
    a.ts = now;
    a.local_date = date;
    // Only games by their ID: the homebrews' time as one total.
    a.n_apps = sync_titles_games_only(&g_titles, apps, n, &a.homebrew_s);
    a.apps = apps;
    a.now_playing = g_playing;
    a.now_playing_since = g_playing_since;
    a.now_playing_kind = sync_titles_kind(&g_titles, g_playing);
    static SyncAccountTime accounts[PLAYSTATS_MAX_ACCOUNTS];
    a.accounts = accounts_of(0, accounts, &a.n_accounts);
    g_activity_len = sync_activity_build(&a, g_activity, sizeof(g_activity));
}

// A finished day (k days back) from the last read.
static size_t final_doc(int k, const char *date, char *out, size_t cap)
{
    static SyncAppTime apps[PLAYSTATS_MAX];
    size_t n = 0;
    for (size_t i = 0; i < g_n_totals; i++)
        if (g_totals[i].day_s[k]) apps[n++] = (SyncAppTime){ g_totals[i].app_id, g_totals[i].day_s[k] };
    u64 now = 0;
    time_local_now(&now, NULL);
    SyncActivity a;
    memset(&a, 0, sizeof(a));
    a.source = "agent";
    a.ts = now;
    a.local_date = date;
    a.final = true;
    a.n_apps = sync_titles_games_only(&g_titles, apps, n, &a.homebrew_s);
    a.apps = apps;
    static SyncAccountTime accounts[PLAYSTATS_MAX_ACCOUNTS];
    a.accounts = accounts_of(k, accounts, &a.n_accounts);
    return sync_activity_build(&a, out, cap);
}

// The game's name PlayGuard last wrote (names.txt), "" when unknown.
static void name_of(u64 app_id, char *out, size_t cap)
{
    out[0] = '\0';
    if (!app_id) return;
    char id[17];
    snprintf(id, sizeof(id), "%016llX", (unsigned long long)app_id);
    const size_t n = read_file(NAMES, g_text, sizeof(g_text));
    for (size_t at = 0; at < n;) {
        const char *line = g_text + at;
        const char *end = memchr(line, '\n', n - at);
        const size_t len = end ? (size_t)(end - line) : n - at;
        at += len + 1;
        if (len < 18 || line[16] != '=' || strncmp(line, id, 16)) continue;
        size_t name_len = len - 17;
        if (name_len && line[17 + name_len - 1] == '\r') name_len--;
        if (name_len >= cap) name_len = cap - 1;
        memcpy(out, line + 17, name_len);
        out[name_len] = '\0';
        return;
    }
}

static size_t host_profiles(void *ctx, char (*names)[SYNC_PROFILE_MAX], size_t max);
static bool profile_days(void *ctx, const char *name, uint16_t days[7]);

static void readings_nickname(char out[0x80]);

// PlayGuard's version: its session's Hello when there is one (kept after it
// closes), else the `version` of its registry file, which survives an agent
// restart; the state and the system documents both publish it.
static char g_app_version[AGENT_VERSION_MAX];

// When PlayGuard last opened and closed, from the sessions the agent saw
// (sync_seen.h): kept on the SD card so that a restarted agent, or a console
// restarted with PlayGuard closed, still says it. The state document's
// console.app_launched and console.app_closed.
static SyncSeen g_seen;

static void seen_load(void)
{
    char text[SYNC_SEEN_KEPT_MAX + 128];
    const size_t n = read_file(APP_SEEN, text, sizeof(text));
    sync_seen_parse(&g_seen, n ? text : "", n);
    ALOG(BL_LOG_DEBUG, "ipc", "PlayGuard seen: opened %llu, closed %llu%s", (unsigned long long)g_seen.launched,
         (unsigned long long)g_seen.closed, sync_seen_may_write(&g_seen) ? "" : " (file of a newer schema, kept as it is)");
}

// `opened`: the session just opened, else closed.
static void seen_note(bool opened)
{
    u64 now = 0;
    if (!time_local_now(&now, NULL) || !now) {
        ALOG(BL_LOG_WARN, "ipc", "PlayGuard %s: the clock is not known, the time is not noted", opened ? "opened" : "closed");
        return;
    }
    if (!(opened ? sync_seen_opened(&g_seen, now) : sync_seen_closed(&g_seen, now))) return;
    char out[SYNC_SEEN_KEPT_MAX + 128];
    const size_t n = sync_seen_write(&g_seen, out, sizeof(out));
    if (!n) {
        ALOG(BL_LOG_DEBUG, "ipc", "PlayGuard seen: not written (%s)", sync_seen_may_write(&g_seen) ? "does not fit" : "newer schema");
        return;
    }
    if (!write_file(APP_SEEN, out, n)) ALOG(BL_LOG_WARN, "ipc", "cannot write app_seen.txt");
    else ALOG(BL_LOG_VERBOSE, "ipc", "PlayGuard seen: app_seen.txt written (%u B)", (unsigned)n);
}

static const char *remember_app_version(void)
{
    mutexLock(&g_lock);
    if (g_shared.app_session && g_shared.app_version[0])
        snprintf(g_app_version, sizeof(g_app_version), "%s", g_shared.app_version);
    mutexUnlock(&g_lock);
    if (g_app_version[0]) return g_app_version;
    return g_conf_app_version[0] ? g_conf_app_version : NULL;
}

static size_t own_state(char *out, size_t cap)
{
    static PctlStatus st;
    static PtState pt;
    static PtSample sample;
    static SysInfo si;
    const char *was = phase("the console's state (pctl)");
    const uint64_t t0 = bl_now_ms();
    pctl_status_fetch(&st);
    const uint64_t t1 = bl_now_ms();
    pctl_play_timer_query(&pt);
    const uint64_t t2 = bl_now_ms();
    pctl_play_timer_sample(&sample);
    const uint64_t t3 = bl_now_ms();
    phase(was);
    ALOG(BL_LOG_DEBUG, "pctl", "state read in %u ms (status %u, timer %u, sample %u); timer %s, spent %u s (rc 0x%x/0x%x)",
         (unsigned)(t3 - t0), (unsigned)(t1 - t0), (unsigned)(t2 - t1), (unsigned)(t3 - t2),
         pt.fw_supported && pt.valid ? "valid" : "not readable", (unsigned)(sample.spent_ns / 1000000000ULL),
         (unsigned)sample.session_rc, (unsigned)sample.spent_rc);
    ALOG(BL_LOG_VERBOSE, "pctl", "timer: alarm_only %d, alarm_disabled %d (valid %d), days %d,%d,%d,%d,%d,%d,%d",
         pt.alarm_only, pt.alarm_disabled, pt.alarm_disabled_valid,
         (int)pt.day_min[0], (int)pt.day_min[1], (int)pt.day_min[2], (int)pt.day_min[3], (int)pt.day_min[4], (int)pt.day_min[5],
         (int)pt.day_min[6]);
    sysinfo_get(&si);
    char nickname[0x80];
    readings_nickname(nickname);
    bool accurate = false;
    const bool accurate_ok = R_SUCCEEDED(time_network_accuracy(&accurate));
    char date[11];
    int weekday = -1;
    today_text(date, &weekday);
    u64 now = 0;
    LocalTime local;
    const bool local_ok = time_local_now(&now, &local);
    const SyncStatus *ls = sync_engine_status(&g_engine);

    SyncSnapshot s;
    memset(&s, 0, sizeof(s));
    s.source = "agent";
    s.ts = now;
    s.local_date = date;
    s.weekday = weekday;
    s.local_min_ok = local_ok;
    s.local_min = local_ok ? local.hour * 60 + local.minute : 0;
    s.clock_accurate_ok = accurate_ok;
    s.clock_accurate = accurate;
    s.conf = &g_conf;
    s.sys = &si;
    s.nickname = nickname;
    s.app_version = remember_app_version();
    s.app_launched = g_seen.launched;
    s.app_closed = g_seen.closed;
    s.agent_version = AGENT_VERSION;
    s.agent_build = AGENT_BUILD;
    s.read_only = !may_write();
    s.status = &st;
    s.timer = &pt;
    s.spent_ok = R_SUCCEEDED(sample.session_rc) && R_SUCCEEDED(sample.spent_rc);
    s.spent_ns = sample.spent_ns;
    s.records = &g_records;
    // The pauses, as rules.json (read every minute by rules_tick) says them.
    static SyncBreaksView breaks_view;
    memset(&breaks_view, 0, sizeof(breaks_view));
    if (g_rules.valid) {
        breaks_view.enabled = g_rules.breaks.enabled;
        breaks_view.interval_min = g_rules.breaks.interval_min;
        breaks_view.pause_min = g_rules.breaks.pause_min;
        uint64_t next = 0;
        if (g_rules.active && g_rules.breaks.enabled && sync_breaks_next(&g_breaks, &next)) breaks_view.next_ts = next;
        s.breaks = &breaks_view;
    }
    // The weekly budget, as rules.json says it and the last reading worked it out.
    static SyncWeekView week_view;
    week_view = g_week_view;
    week_view.enabled = g_rules.valid && g_rules.week_budget_min;
    week_view.budget_min = g_rules.week_budget_min;
    if (!week_view.enabled || !g_rules.active) week_view.week_known = false;
    if (g_rules.valid) s.week = &week_view;
    s.activity_ok = g_activity_ok;
    s.activity_s = g_activity_s;
    // What is in front, from the newest events (the totals above are read
    // every 5 minutes, this with every state: within poll_s).
    {
        u64 playing = 0, since = 0, waiting = 0;
        load_titles();   // titles.txt: what each title is
        const char *front_was = phase("the play log's newest events (pdm)");
        const uint64_t f0 = bl_now_ms();
        g_front_ok = R_SUCCEEDED(playstats_front(&playing, &since, &waiting));
        ALOG(BL_LOG_VERBOSE, "pdm", "front read in %u ms: %s, playing %016llX, waiting %016llX", (unsigned)(bl_now_ms() - f0),
             g_front_ok ? "ok" : "failed", (unsigned long long)playing, (unsigned long long)waiting);
        if (g_front_ok && playing != g_playing) ALOG(BL_LOG_INFO, "pdm", "now playing %016llX (was %016llX)", (unsigned long long)playing, (unsigned long long)g_playing);
        if (g_front_ok) {
            g_playing = playing;
            g_playing_since = since;
            g_waiting = waiting;
        }
        phase(front_was);
    }
    s.now_playing = g_playing;
    s.now_playing_since = g_playing_since;
    s.now_playing_kind = sync_titles_kind(&g_titles, g_playing);
    // Nothing in front: the HOME menu (or an applet), a game waiting or not.
    s.now = !(g_front_ok || g_activity_ok) ? SyncNow_Unknown : g_waiting ? SyncNow_Suspended : SyncNow_Home;
    char playing_name[129];
    name_of(g_playing, playing_name, sizeof(playing_name));
    s.now_playing_name = playing_name[0] ? playing_name : NULL;
    s.agent = true;
    s.last_result = ls->last_result;
    static char profiles[16][SYNC_PROFILE_MAX];
    s.n_profiles = host_profiles(NULL, profiles, 16);
    s.profiles = profiles;
    // The profile in effect: the saved one whose seven limits are the timer's.
    for (size_t i = 0; i < s.n_profiles && pt.fw_supported && pt.valid && !s.profile_now; i++) {
        uint16_t days[7];
        if (profile_days(NULL, profiles[i], days) && !memcmp(days, pt.day_min, sizeof(days))) s.profile_now = profiles[i];
    }
    // What changed since the last snapshot (a game started, a few minutes
    // left, games blocked): events, published after this state.
    static SyncWatch watch;
    SyncNotice notices[SYNC_NOTICE_MAX];
    const size_t n_notices = sync_watch_step(&watch, &s, notices);
    sync_engine_notices(&g_engine, notices, n_notices);
    return sync_state_build(&s, out, cap);
}

// ---- the engine's host ----

static size_t host_state(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    // PlayGuard in front: its document (it is the one reading pctl now).
    mutexLock(&g_lock);
    const bool front = g_shared.app_session && g_shared.app_foreground;
    size_t n = 0;
    if (front && g_shared.state_info.len && g_shared.state_info.len < cap) {
        n = g_shared.state_info.len;
        memcpy(out, g_shared.state, n);
    }
    mutexUnlock(&g_lock);
    if (front) return n;
    return own_state(out, cap);
}

static size_t host_activity(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    mutexLock(&g_lock);
    const bool session = g_shared.app_session;
    size_t n = 0;
    if (session && g_shared.activity_info.len && g_shared.activity_info.len < cap) {
        n = g_shared.activity_info.len;
        memcpy(out, g_shared.activity, n);
    }
    mutexUnlock(&g_lock);
    if (session) return n;
    read_activity(bl_now_ms(), false);
    if (!g_activity_len || g_activity_len >= cap) return 0;
    memcpy(out, g_activity, g_activity_len);
    return g_activity_len;
}

static bool profile_days(void *ctx, const char *name, uint16_t days[7])
{
    (void)ctx;
    const size_t n = read_file(PROFILES, g_text, sizeof(g_text));
    for (size_t at = 0; at < n;) {
        const char *line = g_text + at;
        const char *end = memchr(line, '\n', n - at);
        const size_t len = end ? (size_t)(end - line) : n - at;
        at += len + 1;
        const char *eq = memchr(line, '=', len);
        if (!eq || line[0] == '#') continue;
        size_t name_len = len - (size_t)(eq + 1 - line);
        if (name_len && eq[name_len] == '\r') name_len--;
        if (name_len != strlen(name) || memcmp(eq + 1, name, name_len)) continue;
        unsigned v[7];
        if (sscanf(line, "%u,%u,%u,%u,%u,%u,%u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]) != 7) return false;
        for (int d = 0; d < 7; d++) days[d] = (uint16_t)v[d];
        return true;
    }
    return false;
}

static void append_event(const char *entity, const char *payload, const SyncOutcome *o)
{
    // One line per order the agent carried out itself, for PlayGuard's
    // history: tab-separated (agent_events.log, docs/sync-protocol.md).
    char line[400];
    u64 now = 0;
    time_local_now(&now, NULL);
    int at = snprintf(line, sizeof(line), "%llu\t%s\t%s\t%d\t%s\t%d\t%d\t%s\t", (unsigned long long)now, entity,
                      payload, o->applied ? 1 : 0, sync_reason_name(o->reason), (int)o->change, o->n,
                      o->source ? o->source : "remote");
    for (int i = 0; i < o->n && at > 0 && at < (int)sizeof(line); i++)
        at += snprintf(line + at, sizeof(line) - (size_t)at, i ? ",%d" : "%d", o->before[i]);
    if (at > 0 && at < (int)sizeof(line)) at += snprintf(line + at, sizeof(line) - (size_t)at, "\t");
    for (int i = 0; i < o->n && at > 0 && at < (int)sizeof(line); i++)
        at += snprintf(line + at, sizeof(line) - (size_t)at, i ? ",%d" : "%d", o->after[i]);
    if (at > 0 && at < (int)sizeof(line)) at += snprintf(line + at, sizeof(line) - (size_t)at, "\t%d", o->console_lock_after);
    if (at <= 0 || at >= (int)sizeof(line) - 1) return;
    line[at++] = '\n';
    FILE *f = open_write(AGENT_EVENTS, true);
    if (!f) return;
    fwrite(line, 1, (size_t)at, f);
    fclose(f);
}

// The records on the SD card before the console changes (sync_exec's
// save_records): agent_state.txt.
static bool save_records_first(void *ctx, const SyncRecords *r)
{
    (void)ctx;
    char out[512];
    const size_t n = sync_records_write(r, out, sizeof(out));
    return n && write_file(AGENT_STATE, out, n);
}

// Carries `in` out on the console, as an order from the broker would be.
// `timer_writes`: the limit writes are allowed (sync.conf's remote_timer_writes
// for an order; the local rules are the parent's own setting, so always).
static void exec_with(const SyncIntent *in, bool timer_writes, SyncOutcome *out)
{
    char today[11];
    int weekday = -1;
    today_text(today, &weekday);
    SyncExecCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.remote_timer_writes = timer_writes;
    ctx.weekday = weekday;
    ctx.today = today;
    ctx.rec = &g_records;
    ctx.profile_days = profile_days;
    ctx.save_records = save_records_first;
    core_set_read_only(!may_write());
    const char *was = phase("an order (pctl)");
    const uint64_t t0 = bl_now_ms();
    ALOG(BL_LOG_DEBUG, "exec", "kind %d, minutes %d, mask 0x%x, timer writes %s, read-only %s", (int)in->kind, (int)in->minutes,
         (unsigned)in->mask, timer_writes ? "allowed" : "not allowed", may_write() ? "no" : "yes");
    sync_exec(in, &ctx, out);
    phase(was);
    ALOG(out->applied ? BL_LOG_DEBUG : BL_LOG_INFO, "exec", "%s (%s) in %u ms, rc 0x%x, %d value(s) changed%s", out->applied ? "applied" : "not applied",
         sync_reason_name(out->reason), (unsigned)(bl_now_ms() - t0), (unsigned)out->rc, out->n, out->relock_failed ? ", relock failed" : "");
    if (out->records_changed) save_records();
}

static void exec_breaks(const SyncIntent *in, SyncOutcome *out);
static void exec_week_budget(const SyncIntent *in, SyncOutcome *out);

static void exec_order(const SyncIntent *in, const char *entity, const char *payload, SyncOutcome *out)
{
    if (sync_intent_is_breaks(in->kind)) {   // rules.json, not the console: nothing for the history either
        exec_breaks(in, out);
        return;
    }
    if (sync_intent_is_week_budget(in->kind)) {   // rules.json too
        exec_week_budget(in, out);
        return;
    }
    exec_with(in, g_conf.remote_timer_writes, out);
    if (out->applied && out->changed) append_event(entity, payload, out);
}

static bool host_order(void *ctx, uint32_t id, const SyncIntent *intent, const char *entity, const char *payload,
                       bool retained, SyncOutcome *out)
{
    (void)ctx;
    mutexLock(&g_lock);
    const bool session = g_shared.app_session;
    bool handed = false;
    if (session) {
        AgentOrder o;
        memset(&o, 0, sizeof(o));
        o.id = id;
        o.retained = retained;
        snprintf(o.entity, sizeof(o.entity), "%s", entity);
        snprintf(o.payload, sizeof(o.payload), "%s", payload);
        o.intent = *intent;
        handed = agent_forward(&g_shared, &o);
    }
    mutexUnlock(&g_lock);
    ALOG(BL_LOG_DEBUG, "order", "#%u %.40s%s: kind %d, %s", (unsigned)id, entity, retained ? " (retained)" : "", (int)intent->kind,
         session ? (handed ? "handed to PlayGuard" : "PlayGuard is busy") : "no session");
    ALOG(BL_LOG_VERBOSE, "order", "#%u payload %.100s", (unsigned)id, payload);
    if (session) {
        if (handed) return false;   // PlayGuard answers it (OrderResult)
        out->reason = SyncReason_Busy;
        return true;
    }
    // On its own the agent only carries out orders under "auto"; with "ask"
    // they wait (retained) for PlayGuard to confirm them on the console.
    if (g_conf.policy != SyncPolicy_Auto) {
        ALOG(BL_LOG_INFO, "order", "#%u %.40s waits for PlayGuard (policy ask)", (unsigned)id, entity);
        out->reason = SyncReason_Waiting;
        return true;
    }
    exec_order(intent, entity, payload, out);
    ALOG(BL_LOG_INFO, "order", "%s: %s", entity, out->applied ? "applied" : sync_reason_name(out->reason));
    return true;
}

static size_t host_report(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    int at = snprintf(out, cap, "=== Boreale Link report ===\nagent version: %s\nagent build: %s\nfirmware: %s\n\n",
                      AGENT_VERSION, AGENT_BUILD[0] ? AGENT_BUILD : "unknown", g_firmware);
    if (at < 0 || (size_t)at >= cap) return 0;
    const char *was = phase("a report (time, pctl)");
    time_clock_dump(out + at, cap - (size_t)at);
    at += (int)strlen(out + at);
    if ((size_t)at < cap - 1) pctl_dump(out + at, cap - (size_t)at);
    phase(was);
    const size_t n = strlen(out);
    // Kept on the SD card as PlayGuard's reports are, named as they are
    // (util/log_files.hpp: report_YYYYMMDD_HHMMSS[_n].txt, local time), so
    // About › Help & diagnostics lists, sends and prunes it with them.
    mkdir(DATA_DIR "/logs", 0777);
    mkdir(REPORTS_DIR, 0777);
    u64 now = 0;
    time_local_now(&now, NULL);
    LocalTime lt;
    const TimeRule *rule = time_console_rule();
    if (!rule->to_local(rule->ctx, now, &lt)) memset(&lt, 0, sizeof(lt));
    char stamp[24], path[128];
    snprintf(stamp, sizeof(stamp), "%04u%02u%02u_%02u%02u%02u", lt.year ? lt.year : 1970, lt.month ? lt.month : 1,
             lt.day ? lt.day : 1, lt.hour, lt.minute, lt.second);
    snprintf(path, sizeof(path), REPORTS_DIR "/report_%s.txt", stamp);
    for (unsigned k = 2; exists(path) && k < 100; k++)
        snprintf(path, sizeof(path), REPORTS_DIR "/report_%s_%u.txt", stamp, k);
    write_file(path, out, n);
    return n;
}

static size_t host_profiles(void *ctx, char (*names)[SYNC_PROFILE_MAX], size_t max)
{
    (void)ctx;
    const size_t n = read_file(PROFILES, g_text, sizeof(g_text));
    size_t count = 0;
    for (size_t at = 0; at < n && count < max;) {
        const char *line = g_text + at;
        const char *end = memchr(line, '\n', n - at);
        const size_t len = end ? (size_t)(end - line) : n - at;
        at += len + 1;
        const char *eq = memchr(line, '=', len);
        if (!eq || line[0] == '#') continue;
        size_t name_len = len - (size_t)(eq + 1 - line);
        if (name_len && eq[name_len] == '\r') name_len--;
        if (!name_len || name_len >= SYNC_PROFILE_MAX) continue;
        memcpy(names[count], eq + 1, name_len);
        names[count][name_len] = '\0';
        count++;
    }
    return count;
}

static void host_conf_changed(void *ctx, const SyncConf *conf)
{
    (void)ctx;
    // Home Assistant's discovery switch, and the old tree cleared
    // (legacy_prefix), change this way.
    ALOG(BL_LOG_DEBUG, "conf", "the engine changed sync.conf: ha discovery %d, legacy prefix \"%.40s\"", conf->ha_discovery,
         conf->legacy_prefix);
    g_conf.ha_discovery = conf->ha_discovery;
    memcpy(g_conf.legacy_prefix, conf->legacy_prefix, sizeof(g_conf.legacy_prefix));
    // A newer version's file, or one whose unknown lines did not all fit:
    // the switch holds until the agent restarts, the file is left as it is.
    if (sync_conf_unwritable(&g_conf)) return;
    const size_t n = sync_conf_write(&g_conf, g_text, sizeof(g_text));
    if (n && write_file(CONF_PATH, g_text, n)) g_conf_mtime = mtime_of(CONF_PATH);
}

static bool host_read_only(void *ctx)
{
    (void)ctx;
    return !may_write();
}

static uint64_t host_now_posix(void *ctx)
{
    (void)ctx;
    u64 now = 0;
    time_local_now(&now, NULL);
    return now;
}

// The sleeps the watchdog sees (see below), and the wake that follows: the
// network and the services come back one after the other, so what fails in
// the BL_AWAKE_GRACE_MS after a wake is told in Info, not as a warning.
static BlAwake g_awake;

static bool just_woke(void)
{
    return bl_awake_recent(&g_awake, bl_now_ms(), BL_AWAKE_GRACE_MS);
}

static BlLogLevel warn_unless_woke(void)
{
    return just_woke() ? BL_LOG_INFO : BL_LOG_WARN;
}

static void host_log(void *ctx, const char *line)
{
    (void)ctx;
    // The engine's and the session's words: a state told is Info, a refusal or a loss is a Warn
    // (Info in the minutes after a wake: the network is not back yet, the session tries again).
    const bool told = strstr(line, "online (") || strstr(line, "cleared");
    ALOG(told ? BL_LOG_INFO : warn_unless_woke(), "link", "%s", line);
}

// ---- the console's readings, off the loop ----
// The services of the console (psm, ts, omm, apm, nifm, set, set:sys, fs)
// are read by a thread of their own, below the loop in priority, into a copy
// the documents take: a call that hangs around a sleep makes the figures
// older, never stops the loop and its keep-alives. The model, the nickname
// and the region are read again every STATIC_EVERY_MS, the rest every
// poll_s; the space left and hekate every SPACE_EVERY_MS. A call that took
// long is in the log (console_info_watch), and one still under way past
// READ_STUCK_MS is named by the watchdog.
#define SPACE_EVERY_MS  (5 * 60 * 1000ULL)
#define STATIC_EVERY_MS (5 * 60 * 1000ULL)
#define READ_SLOW_MS    1500
#define READ_STUCK_MS   30000ULL
static Thread g_readings;
static ConsoleLive g_live_cache;
static ConsoleSpace g_sd_cache = { -1, -1 }, g_nand_cache = { -1, -1 };
static char g_hekate_cache[16];
static bool g_live_ready;   // under g_lock

static void watchdog_keep(const char *line);

static void readings_slow(const char *what, uint32_t ms)
{
    char took[16];
    snprintf(took, sizeof(took), "%lu", (unsigned long)ms);
    // Right after a wake the services answer late: Info. The watchdog's file keeps
    // the very long ones either way, and a read still stuck is named by the watchdog.
    ALOG(warn_unless_woke(), "read", "a read of %s took %s ms%s", what, took, just_woke() ? " (just after the console woke)" : "");
    if (ms >= 10000) {
        char line[AGENT_LOG_LINE];
        snprintf(line, sizeof(line), "a read of %s took %lu ms", what, (unsigned long)ms);
        watchdog_keep(line);
    }
}

static void readings_thread(void *arg)
{
    (void)arg;
    static ConsoleLive live;
    static ConsoleSpace sd = { -1, -1 }, nand = { -1, -1 };
    static char hekate[16];
    uint64_t statics_at = 0, space_at = 0;
    for (;;) {
        const uint64_t now = bl_now_ms();
        const bool with_statics = !statics_at || now - statics_at >= STATIC_EVERY_MS;
        const bool with_space = !space_at || now - space_at >= SPACE_EVERY_MS;
        const uint64_t r0 = bl_now_ms();
        if (with_statics) {
            statics_at = now ? now : 1;
            console_live_read(&live);
        } else {
            console_live_read_dynamic(&live);
        }
        const uint64_t r1 = bl_now_ms();
        ALOG(BL_LOG_VERBOSE, "read", "%s read in %u ms", with_statics ? "console (model, nickname, region, figures)" : "console figures", (unsigned)(r1 - r0));
        if (!space_at || now - space_at >= SPACE_EVERY_MS) {
            space_at = now ? now : 1;
            console_space_read(&sd, &nand);
            const uint64_t r2 = bl_now_ms();
            if (!console_hekate("sdmc:/", hekate)) hekate[0] = '\0';
            ALOG(BL_LOG_VERBOSE, "read", "space in %u ms (SD %lld MiB free, NAND %lld MiB free), hekate %.12s in %u ms", (unsigned)(r2 - r1),
                 (long long)sd.free_mb, (long long)nand.free_mb, hekate[0] ? hekate : "none", (unsigned)(bl_now_ms() - r2));
        }
        mutexLock(&g_lock);
        g_live_cache = live;
        g_sd_cache = sd;
        g_nand_cache = nand;
        memcpy(g_hekate_cache, hekate, sizeof(g_hekate_cache));
        g_live_ready = true;
        mutexUnlock(&g_lock);
        ALOG(BL_LOG_DEBUG, "read", "pass in %u ms (%s%s), next in %u s", (unsigned)(bl_now_ms() - now),
             with_statics ? "model, nickname, region" : "figures", with_space ? ", space, hekate" : "",
             (unsigned)(g_conf.poll_s < 10 ? 10 : g_conf.poll_s));
        const uint16_t every = g_conf.poll_s < 10 ? 10 : g_conf.poll_s;
        svcSleepThread((u64)every * 1000000000ULL);
    }
}

static void readings_start(void)
{
    console_info_watch(readings_slow, READ_SLOW_MS);
    console_live_init(&g_live_cache);
    if (R_SUCCEEDED(threadCreate(&g_readings, readings_thread, NULL, NULL, 0x4000, 0x30, -2))) threadStart(&g_readings);
    // The first documents want a console read: up to 3 s for it, no more.
    for (int i = 0; i < 60; i++) {
        mutexLock(&g_lock);
        const bool ready = g_live_ready;
        mutexUnlock(&g_lock);
        if (ready) return;
        svcSleepThread(50000000ULL);
    }
}

static void readings_nickname(char out[0x80])
{
    mutexLock(&g_lock);
    memcpy(out, g_live_cache.nickname, 0x80);
    mutexUnlock(&g_lock);
    out[0x80 - 1] = '\0';
}

// The system document: the console as last read, PlayGuard's version as its
// last session said it, the serial number only when sync.conf's
// publish_serial asks for it.
static SyncDevice g_device;   // the console as the last system document read it

static size_t host_system(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    static SysInfo si;
    static ConsoleLive live;
    static ConsoleSpace sd, nand;
    static char hekate[16];
    sysinfo_get(&si);
    mutexLock(&g_lock);
    live = g_live_cache;
    sd = g_sd_cache;
    nand = g_nand_cache;
    memcpy(hekate, g_hekate_cache, sizeof(hekate));
    mutexUnlock(&g_lock);
    sync_device_of(&si, &live, &g_device);
    const char *app_version = remember_app_version();
    u64 now = 0;
    time_local_now(&now, NULL);
    const struct mallinfo mi = mallinfo();
    const SyncAgentHealth health = { (uint32_t)(bl_now_ms() / 1000), (int32_t)mi.uordblks, INNER_HEAP_SIZE,
                                     BL_RELAY_PROTOCOL, AGENT_PROTOCOL, g_module_on };
    static BlLatest latest;
    mutexLock(&g_lock);
    const bool checks = g_checks_on;
    if (checks) latest = g_latest;
    mutexUnlock(&g_lock);
    SyncSystem s = { now, &si, &live, &sd, &nand, hekate, app_version, AGENT_VERSION,
                     g_conf.publish_serial && g_nro.serial[0] ? g_nro.serial : NULL, &g_conf, &health,
                     checks ? &latest : NULL, AGENT_BUILD };
    const size_t built = sync_system_build(&s, out, cap);
    ALOG(BL_LOG_VERBOSE, "system", "document %u B; heap used %d of %d B, uptime %u s, checks %s", (unsigned)built, (int)mi.uordblks,
         INNER_HEAP_SIZE, (unsigned)(bl_now_ms() / 1000), checks ? "on" : "off");
    return built;
}

// The console for the discovery's device: as the last system document read
// it, or as the last console read when the discovery comes first (at the
// first connection).
static void host_device(void *ctx, SyncDevice *out)
{
    (void)ctx;
    if (!g_device.hos_version) {
        SysInfo si;
        ConsoleLive live;
        sysinfo_get(&si);
        mutexLock(&g_lock);
        live = g_live_cache;
        mutexUnlock(&g_lock);
        sync_device_of(&si, &live, &g_device);
    }
    *out = g_device;
}

// The Home Assistant integration's document, kept as it came for PlayGuard
// (sync_files::integration_file()): it reads it when it opens and warns of a
// newer release of the integration. Cleared: the file goes. It comes again
// at each connection: the same one is not written again.
static void host_integration(void *ctx, const char *doc, size_t len)
{
    (void)ctx;
    if (len == 0) {
        ALOG(BL_LOG_DEBUG, "link", "the integration's document cleared");
        remove(INTEGRATION);
        return;
    }
    ALOG(BL_LOG_VERBOSE, "link", "the integration's document: %u B", (unsigned)len);
    char kept[SYNC_INTEGRATION_MAX + 1];
    if (read_file(INTEGRATION, kept, sizeof(kept)) == len && !memcmp(kept, doc, len)) return;
    write_file(INTEGRATION, doc, len);
}

// Every Boréale homebrew's shared bell, from their files on the SD card.
static size_t host_notices(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    u64 now = 0;
    time_local_now(&now, NULL);
    return sync_notices_build("sdmc:/", (int64_t)now, out, cap);
}

// An order for another homebrew's module (the broker brought it): handed to
// the session of that module, which fetches it by bl:link.
static void host_relay(void *ctx, const char *rel, const void *payload, size_t len, bool retained)
{
    (void)ctx;
    mutexLock(&g_lock);
    agent_relay_deliver(&g_relay, rel, payload, len, retained);
    mutexUnlock(&g_lock);
}

static const SyncHost HOST = {
    NULL, host_state, host_activity, host_order, host_report, host_profiles, host_conf_changed,
    host_read_only, host_now_posix, host_log, host_integration, host_system, host_device, host_notices,
    host_relay,
};


// ---- the loop ----

static bool sockets_up(void)
{
    if (g_sockets) return true;
    static const SocketInitConfig cfg = {
        .tcp_tx_buf_size = 0x2000,
        .tcp_rx_buf_size = 0x2000,
        .tcp_tx_buf_max_size = 0x8000,
        .tcp_rx_buf_max_size = 0x8000,
        // SNTP is the one UDP user (one 48-byte datagram each way, a day). With
        // no UDP buffers the network service gave the socket no room: the
        // clock check never got an answer and latest.conf's clock stayed empty.
        .udp_tx_buf_size = 0x400,
        .udp_rx_buf_size = 0x800,
        // The network service's room for this process's socket buffers, taken
        // from the heap: four times their sizes, libnx's own default. Seen
        // on a console: the loop stopped twice right after the week, the
        // next document being the games (64 KiB). Room of the buffers' own
        // size (one time) can be filled by it, and then the ACKs that would
        // empty it have none.
        .sb_efficiency = 4,
        .num_bsd_sessions = 3,   // the loop, the checks thread, and the watchdog's shutdown(), which does not wait behind a call that hangs
        .bsd_service_type = BsdServiceType_Auto,
    };
    const uint64_t t0 = bl_now_ms();
    const Result rc = socketInitialize(&cfg);
    g_sockets = R_SUCCEEDED(rc);
    ALOG(g_sockets ? BL_LOG_DEBUG : BL_LOG_WARN, "net", "sockets %s in %u ms (rc 0x%x)", g_sockets ? "ready" : "unavailable",
         (unsigned)(bl_now_ms() - t0), (unsigned)rc);
    return g_sockets;
}

static void engine_start(void)
{
    g_tcp.fd = -1;
    memset(&g_tls, 0, sizeof(g_tls));
    g_tls.tcp.fd = -1;
    const BlIo io = g_conf.tls ? bl_tls_io(&g_tls, g_conf.ca_file) : bl_tcp_io(&g_tcp);
    sync_engine_init(&g_engine, &g_conf, io, &HOST, bl_now_ms, "agent", AGENT_VERSION);
    sync_engine_set_module(&g_engine, g_module_on);
    g_engine_on = true;
    mutexLock(&g_lock);
    sync_conf_device_id(&g_conf, g_shared.console_id);   // this system's
    mutexUnlock(&g_lock);
    ALOG(BL_LOG_INFO, "link", "started (%.64s:%u, %s)", g_conf.host, (unsigned)g_conf.port, g_conf.tls ? "tls" : "tcp");
    ALOG(BL_LOG_DEBUG, "link", "engine: base %.60s, client %s, certificate %s, user %s", g_engine.base, "agent",
         g_conf.ca_file[0] ? g_conf.ca_file : "console store", g_conf.username[0] ? "set" : "none");
}

static void engine_stop(void)
{
    if (!g_engine_on) return;
    ALOG(BL_LOG_INFO, "link", "stopped");
    sync_engine_stop(&g_engine);
    g_engine_on = false;
}

// The loop not turned for a minute: said once in the log, with where it
// stopped, and again when it turns. Stopped in the network, the socket is
// shut down from here (the call then returns, and the link connects again);
// in a service, nothing can free it from outside, and the log says which.
#define WATCHDOG_MS 60000ULL
static Thread g_watchdog;
// The sleeps the watchdog sees as late rounds: out of a read's duration (the
// console's clock runs in sleep, and a call blocked around it took the night).
#define WATCHDOG_ROUND_MS 5000u
#define WATCHDOG_ASLEEP_MS 10000u

// The watchdog's lines, kept on the SD card too: a console restarted to free
// the link loses the log above (PlayGuard's report shows both). Started again
// past 16 KiB. When the card is what hangs, this waits, after the log above.
static void watchdog_keep(const char *line)
{
    char stamp[32];
    if (!wall_stamp(stamp)) snprintf(stamp, sizeof(stamp), "(time unknown)");
    struct stat st;
    const bool full = stat(AGENT_WATCHDOG, &st) == 0 && st.st_size > 16 * 1024;
    FILE *f = open_write(AGENT_WATCHDOG, !full);
    if (!f) return;
    fprintf(f, "%s %s\n", stamp, line);
    fclose(f);
}

static void watchdog(void *arg)
{
    (void)arg;
    uint64_t told = 0, prev = 0, seen_turn = 0, slept_at_turn = 0;
    const char *read_told = NULL;
    for (;;) {
        svcSleepThread(WATCHDOG_ROUND_MS * 1000000ULL);
        const uint64_t turn = g_turn_ms, now = bl_now_ms();
        const uint64_t slept = bl_awake_tick(&g_awake, now, WATCHDOG_ROUND_MS, WATCHDOG_ASLEEP_MS);
        // The gap of every round that came late, whatever it led to: a sleep
        // the ticker does not see (the threads ran on) leaves no gap at all.
        const uint64_t gap = bl_awake_last_gap(&g_awake);
        if (gap >= 1000) ALOG(BL_LOG_DEBUG, "watch", "round came %llu ms late (a sleep is over %u ms): %s",
                              (unsigned long long)gap, (unsigned)WATCHDOG_ASLEEP_MS, slept ? "slept" : "not a sleep");
        if (slept) ALOG(BL_LOG_INFO, "watch", "the console slept for %llu s: not counted in the reads nor in the loop's delay", (unsigned long long)(slept / 1000));
        // The ledger as of the turn seen: the loop's delay is what it is awake.
        if (turn != seen_turn) {
            seen_turn = turn;
            slept_at_turn = bl_awake_total(&g_awake);
        }
        const uint64_t late = turn && now > turn ? bl_awake_span(&g_awake, turn, now, slept_at_turn) : 0;
        ALOG(BL_LOG_VERBOSE, "watch", "loop last turned %u ms ago, in %s", (unsigned)late, g_phase);
        // A round long after the last one (the console slept, and the tick
        // may have run on): the loop has not had its chance to turn yet.
        const bool awake = prev && now - prev < 15000;
        prev = now;
        if (told && turn != told) {
            told = 0;
            ALOG(BL_LOG_WARN, "watch", "the loop turns again");
            watchdog_keep("the loop turns again");
        }
        // A read of the console stuck in a service, on the thread of the
        // readings: the loop is free, but the figures age; said once.
        uint64_t read_for = 0;
        const char *stage = console_read_stage(&read_for);
        if (!stage || read_for < READ_STUCK_MS) {
            read_told = NULL;
        } else if (awake && stage != read_told) {
            read_told = stage;
            char line[AGENT_LOG_LINE];
            snprintf(line, sizeof(line), "a read of %s has not returned for %llu s", stage,
                     (unsigned long long)(read_for / 1000));
            ALOG(BL_LOG_WARN, "watch", "%s", line);
            watchdog_keep(line);
        }
        if (!awake || !turn || now < turn || late < WATCHDOG_MS || told == turn) continue;
        told = turn;
        ALOG(BL_LOG_DEBUG, "watch", "loop late by %u ms, in %s (link socket %d)", (unsigned)late, g_phase,
             g_conf.tls ? g_tls.tcp.fd : g_tcp.fd);
        const char *where = g_phase;
        bool freed = false;
        if (where == PHASE_LINK || where == PHASE_HANDOVER || where == PHASE_ICON) {
            const int fd = g_conf.tls ? g_tls.tcp.fd : g_tcp.fd;
            freed = fd >= 0 && shutdown(fd, SHUT_RDWR) == 0;
        }
        char line[AGENT_LOG_LINE];
        snprintf(line, sizeof(line), "the loop has not turned for %llu s, stopped in %s%s",
                 (unsigned long long)(late / 1000), where, freed ? ": its socket shut down to free it" : "");
        ALOG(BL_LOG_ERROR, "watch", "%s", line);
        watchdog_keep(line);
    }
}

// ---- the checks: the newest versions and the clocks ----
// What the app used to read when it was opened, read here every 12 h and 24 h
// (agent.conf: both checks on by default): the newest Atmosphère, hekate, sys-patch and
// Home Assistant integration from their release pages (the redirect of
// releases/latest, no API call and so no rate limit), the newest firmware from
// switchbrew's System_Versions table, and the console's clocks against a time
// server. Kept in latest.conf for the homebrews and in the system document
// for Home Assistant. A thread of its own, since each exchange waits on the
// network for seconds: the loop and its keep-alives never do. One check at
// a time, after a failure again 10 minutes later, then 20, up to 2 hours.
#define LATEST_PATH      "sdmc:/" BL_LATEST_FILE
#define CHECKS_USER_AGENT "boreale-link/" AGENT_VERSION
#define CHECKS_HTTP_MS   20000
#define FIRMWARE_PAGE    "/w/index.php?title=System_Versions&action=raw"
#define FIRMWARE_MAX     (256 * 1024)

static Thread g_checks;

// A check that fails on its first try, or in the minutes after a wake, is the
// network not being back yet: its lines are Debug and Info and the thread says
// once that it will try again. From the second failure in a row, outside a wake,
// they are warnings: a problem that stays. Set by the thread before each check.
static volatile bool g_check_quiet;

static BlLogLevel check_warn(BlLogLevel quiet)
{
    return g_check_quiet ? quiet : BL_LOG_WARN;
}

// POSIX seconds from the wall clock the loop reads once a turn; 0 unknown.
static int64_t checks_now(void)
{
    const u64 wall = g_wall_posix;
    if (!wall) return 0;
    const uint64_t now = bl_now_ms(), read = g_wall_ms;
    return (int64_t)(wall + (now > read ? (now - read) / 1000 : 0));
}

// The newest release of `repo` ("owner/name"): where releases/latest leads.
static bool latest_release(BlTls *tls, const char *repo, char *version, size_t cap)
{
    char path[160];
    snprintf(path, sizeof(path), "/%s/releases/latest", repo);
    memset(tls, 0, sizeof(*tls));
    tls->tcp.fd = -1;
    BlHttpResult r;
    char tag[BL_LATEST_VER_MAX];
    const uint64_t t0 = bl_now_ms();
    const bool got = bl_http_get(bl_tls_io(tls, NULL), "github.com", 443, path, CHECKS_USER_AGENT, CHECKS_HTTP_MS, NULL, NULL, 0, &r);
    ALOG(BL_LOG_DEBUG, "check", "GET github.com%.100s: status %d, %u ms%s%.60s", path, (int)r.status, (unsigned)(bl_now_ms() - t0),
         r.error[0] ? ", " : "", r.error);
    if (!got || r.status < 300 || r.status > 399 || !bl_tag_of_url(r.location, tag, sizeof(tag)) ||
        !bl_version_of_tag(tag, version, cap)) {
        ALOG(check_warn(BL_LOG_DEBUG), "check", "%.64s: no release (%.64s, status %d)", repo, r.error[0] ? r.error : "no redirect to a release", (int)r.status);
        return false;
    }
    ALOG(BL_LOG_DEBUG, "check", "%.64s: %.32s", repo, version);
    return true;
}

static bool firmware_piece(void *ctx, const char *data, size_t len)
{
    bl_firmware_scan_feed((BlFirmwareScan *)ctx, data, len);
    return true;
}

static bool latest_firmware(BlTls *tls, char *version, size_t cap)
{
    static BlFirmwareScan scan;
    bl_firmware_scan_init(&scan);
    memset(tls, 0, sizeof(*tls));
    tls->tcp.fd = -1;
    BlHttpResult r;
    const uint64_t t0 = bl_now_ms();
    const bool got = bl_http_get(bl_tls_io(tls, NULL), "switchbrew.org", 443, FIRMWARE_PAGE, CHECKS_USER_AGENT, CHECKS_HTTP_MS,
                                 firmware_piece, &scan, FIRMWARE_MAX, &r);
    ALOG(BL_LOG_DEBUG, "check", "GET switchbrew.org System_Versions: status %d, %u B, %u ms%s%.60s", (int)r.status,
         (unsigned)r.body_bytes, (unsigned)(bl_now_ms() - t0), r.error[0] ? ", " : "", r.error);
    if (!got || r.status != 200) {
        ALOG(check_warn(BL_LOG_DEBUG), "check", "firmware: switchbrew (%.64s, status %d)", r.error[0] ? r.error : "not 200", (int)r.status);
        return false;
    }
    const char *best = bl_firmware_scan_end(&scan);
    if (!*best) {
        ALOG(BL_LOG_WARN, "check", "firmware: no version in switchbrew's table");
        return false;
    }
    snprintf(version, cap, "%s", best);
    ALOG(BL_LOG_DEBUG, "check", "firmware: %.16s", version);
    return true;
}

static void latest_save(const BlLatest *l)
{
    if (!bl_latest_may_write(l)) return;   // a newer schema's file: read, never written over
    static char text[1024];
    const size_t n = bl_latest_write(l, text, sizeof(text));
    mkdir("sdmc:/config/boreale", 0777);
    if (!n || !write_file(LATEST_PATH, text, n)) ALOG(BL_LOG_ERROR, "check", "cannot write latest.conf");
}

// All the versions; true when at least one was read (the others keep what
// was known). `now`: Unix time.
static bool checks_versions(BlTls *tls, int64_t now)
{
    static const struct { const char *repo; size_t at; } RELEASES[] = {
        { "Atmosphere-NX/Atmosphere", offsetof(BlLatest, atmosphere) },
        { "CTCaer/hekate", offsetof(BlLatest, hekate) },
        { "impeeza/sys-patch", offsetof(BlLatest, syspatch) },
        { "boreale-labs/boreale-ha", offsetof(BlLatest, integration) },
    };
    BlLatest l;
    mutexLock(&g_lock);
    l = g_latest;
    mutexUnlock(&g_lock);
    bool any = false;
    char v[BL_LATEST_VER_MAX];
    const uint64_t t0 = bl_now_ms();
    ALOG(BL_LOG_DEBUG, "check", "versions: checking %u releases and the firmware table", (unsigned)(sizeof(RELEASES) / sizeof(RELEASES[0])));
    for (size_t i = 0; i < sizeof(RELEASES) / sizeof(RELEASES[0]); i++) {
        if (!latest_release(tls, RELEASES[i].repo, v, sizeof(v))) continue;
        snprintf((char *)&l + RELEASES[i].at, BL_LATEST_VER_MAX, "%s", v);
        any = true;
    }
    if (latest_firmware(tls, v, sizeof(v))) {
        snprintf(l.firmware, sizeof(l.firmware), "%s", v);
        any = true;
    }
    if (!any) {
        ALOG(check_warn(BL_LOG_INFO), "check", "versions: nothing read (%u ms)%s", (unsigned)(bl_now_ms() - t0), g_check_quiet ? ", the network is not back yet?" : "");
        return false;
    }
    ALOG(BL_LOG_DEBUG, "check", "versions: done in %u ms (sys-patch %.16s, boreale-ha %.16s, firmware %.16s)", (unsigned)(bl_now_ms() - t0),
         l.syspatch[0] ? l.syspatch : "?", l.integration[0] ? l.integration : "?", l.firmware[0] ? l.firmware : "?");
    l.checked = now;
    mutexLock(&g_lock);
    g_latest = l;
    mutexUnlock(&g_lock);
    latest_save(&l);
    ALOG(BL_LOG_INFO, "check", "versions: Atmosphère %.16s, hekate %.16s", l.atmosphere[0] ? l.atmosphere : "?", l.hekate[0] ? l.hekate : "?");
    return true;
}

// The console's clocks against the time server: the network clock (what the
// play timer counts on) and the user clock, each in seconds ahead of it.
static bool checks_clock(const BlAgentConf *conf, int64_t now)
{
    uint64_t server = 0, received = 0;
    char err[96];
    const uint64_t t0 = bl_now_ms();
    if (!bl_ntp_sample(conf->ntp_server, 2500, 2, &server, &received, err, sizeof(err))) {
        ALOG(check_warn(BL_LOG_INFO), "clock", "check: %.90s (%u ms)", err, (unsigned)(bl_now_ms() - t0));
        return false;
    }
    TimeSnapshot clocks;
    time_clock_snapshot(&clocks);
    // The server's time at the moment the clocks were read.
    const int64_t at = (int64_t)server + (int64_t)((bl_now_ms() - received) / 1000);
    const bool net_ok = R_SUCCEEDED(clocks.network_rc), user_ok = R_SUCCEEDED(clocks.user_rc);
    ALOG(BL_LOG_DEBUG, "clock", "snapshot: time:s 0x%x, network 0x%x (module %u, desc %u), user 0x%x (module %u, desc %u), local 0x%x, accurate %d (0x%x), automatic %d (0x%x)",
         (unsigned)clocks.service_rc, (unsigned)clocks.network_rc, (unsigned)R_MODULE(clocks.network_rc), (unsigned)R_DESCRIPTION(clocks.network_rc),
         (unsigned)clocks.user_rc, (unsigned)R_MODULE(clocks.user_rc), (unsigned)R_DESCRIPTION(clocks.user_rc), (unsigned)clocks.local_rc,
         clocks.accuracy, (unsigned)clocks.accuracy_rc, clocks.automatic, (unsigned)clocks.automatic_rc);
    if (!net_ok)
        ALOG(check_warn(BL_LOG_INFO), "clock", "check: the network clock cannot be read (0x%x, module %u, desc %u)%s", (unsigned)clocks.network_rc,
             (unsigned)R_MODULE(clocks.network_rc), (unsigned)R_DESCRIPTION(clocks.network_rc), user_ok ? ": the user clock is published alone" : "");
    if (!user_ok)
        ALOG(check_warn(BL_LOG_INFO), "clock", "check: the user clock cannot be read (0x%x, module %u, desc %u)", (unsigned)clocks.user_rc,
             (unsigned)R_MODULE(clocks.user_rc), (unsigned)R_DESCRIPTION(clocks.user_rc));
    BlLatest l;
    mutexLock(&g_lock);
    l = g_latest;
    mutexUnlock(&g_lock);
    // What could be read is published; what could not carries its code, never a drift of 0.
    l.clock_checked = now;
    l.clock_network_rc = net_ok ? 0 : (uint32_t)clocks.network_rc;
    l.clock_user_rc = user_ok ? 0 : (uint32_t)clocks.user_rc;
    l.clock_network = net_ok ? (int32_t)((int64_t)clocks.network_time - at) : 0;
    l.clock_user = user_ok ? (int32_t)((int64_t)clocks.user_time - at) : 0;
    ALOG(BL_LOG_DEBUG, "clock", "ntp %.64s: sample in %u ms, network clock %+d s (%s), user clock %+d s (%s)", conf->ntp_server,
         (unsigned)(bl_now_ms() - t0), (int)l.clock_network, net_ok ? "read" : "unreadable", (int)l.clock_user, user_ok ? "read" : "unreadable");
    snprintf(l.clock_server, sizeof(l.clock_server), "%s", conf->ntp_server);
    mutexLock(&g_lock);
    g_latest = l;
    mutexUnlock(&g_lock);
    latest_save(&l);
    return net_ok || user_ok;   // neither: nothing was learned, try again later
}

static void checks_conf(BlAgentConf *conf, uint64_t *mtime)
{
    const uint64_t m = mtime_of(AGENT_CONF_PATH);
    if (m == *mtime) return;
    *mtime = m;
    static char text[1024];
    const size_t n = m ? read_file(AGENT_CONF_PATH, text, sizeof(text)) : 0;
    bl_agent_conf_parse(conf, text, n);   // absent: both checks on, Info, 512 KB x 3
    ALOG(BL_LOG_DEBUG, "conf", "agent.conf %s: versions check %s, clock check %s, ntp %.64s", n ? "read" : "absent",
         conf->check_versions ? "on" : "off", conf->check_clock ? "on" : "off", conf->ntp_server);
    log_conf_apply(conf);
}

static uint64_t checks_retry_ms(unsigned fails)
{
    const unsigned shift = fails > 4 ? 4 : (fails ? fails - 1 : 0);
    const uint64_t ms = (10ULL * 60 * 1000) << shift;
    return ms > 2ULL * 3600 * 1000 ? 2ULL * 3600 * 1000 : ms;
}

static void checks_thread(void *arg)
{
    (void)arg;
    static BlAgentConf conf;
    static BlTls tls;
    uint64_t conf_mtime = 1, versions_retry = 0, clock_retry = 0;
    unsigned versions_fails = 0, clock_fails = 0;
    bool loaded = false;
    bl_agent_conf_defaults(&conf);
    for (;;) {
        svcSleepThread(10000000000ULL);
        if (!s_sd_mounted) continue;
        checks_conf(&conf, &conf_mtime);
        if (!loaded) {
            // The last reading, from the card: a restart does not start over.
            static char text[1024];
            const size_t n = read_file(LATEST_PATH, text, sizeof(text));
            BlLatest l;
            bl_latest_parse(&l, n ? text : "", n);
            mutexLock(&g_lock);
            g_latest = l;
            mutexUnlock(&g_lock);
            loaded = true;
        }
        const bool want = conf.check_versions || conf.check_clock;
        mutexLock(&g_lock);
        const bool was_on = g_checks_on;
        g_checks_on = want;
        mutexUnlock(&g_lock);
        if (was_on != want) ALOG(BL_LOG_DEBUG, "check", "checks %s", want ? "on" : "off");
        const int64_t now = checks_now();
        if (!want || !now || !g_sockets || g_stopped) continue;
        BlLatest cur;
        mutexLock(&g_lock);
        cur = g_latest;
        mutexUnlock(&g_lock);
        const uint64_t tick = bl_now_ms();
        if (conf.check_versions && bl_latest_versions_due(&cur, now) && tick >= versions_retry) {
            g_check_quiet = versions_fails == 0 || just_woke();
            if (checks_versions(&tls, now)) {
                versions_fails = 0;
            } else {
                versions_retry = tick + checks_retry_ms(++versions_fails);
                ALOG(BL_LOG_INFO, "check", "versions failed (%u in a row): again in %u min", versions_fails, (unsigned)(checks_retry_ms(versions_fails) / 60000));
            }
        }
        if (conf.check_clock && bl_latest_clock_due(&cur, now) && tick >= clock_retry) {
            g_check_quiet = clock_fails == 0 || just_woke();
            if (checks_clock(&conf, now)) {
                clock_fails = 0;
            } else {
                clock_retry = tick + checks_retry_ms(++clock_fails);
                ALOG(BL_LOG_INFO, "check", "clock check failed (%u in a row): again in %u min", clock_fails, (unsigned)(checks_retry_ms(clock_fails) / 60000));
            }
        }
    }
}

// ---- the local rules ----
//
// PlayGuard's rules for the play timer (a weekly budget, breaks) are applied
// here, whatever is running and with or without the remote link: every
// SYNC_RULES_EVERY_MS the agent reads rules.json, the console's limits and
// today's play time (1952), and writes the limits through the same gate as an
// order from the broker (sync_exec). What to write is sync_rules.h's. Nothing
// runs while PlayGuard is open (it is then the only one reading the console
// and applies its own rules), while the agent is asked to leave the broker,
// or without PlayGuard's module. No rules.json, or an unreadable or newer
// one: the console is left as it is.
#if PT_DAY_NOLIMIT != SYNC_RULES_NOLIMIT
#error "sync_rules.h's no-limit value must be the console layer's"
#endif
static SyncWeekLedger g_ledger;           // the weekly budget's day ledger (week_ledger.txt)
static bool           g_ledger_read;
static bool           g_ledger_dirty;
static uint64_t       g_ledger_saved_at;
// The ledger is written when a date is new, and otherwise at most this often
// (an agent that restarts loses what the play log, counted too, gives back).
#define LEDGER_SAVE_EVERY_MS (5 * 60 * 1000ULL)

static void rules_state_save(void)
{
    char out[256];
    const size_t n = sync_rules_state_write(&g_rules_state, out, sizeof(out));
    if (n) write_file(RULES_STATE, out, n);
    ALOG(BL_LOG_DEBUG, "rules", "state saved (%u B)", (unsigned)n);
}

static void ledger_save(uint64_t now)
{
    g_ledger_dirty = false;
    g_ledger_saved_at = now ? now : 1;
    char out[512];
    const size_t n = sync_week_ledger_write(&g_ledger, out, sizeof(out));
    if (n) write_file(WEEK_LEDGER, out, n);
    ALOG(BL_LOG_DEBUG, "week", "ledger saved (%u B)", (unsigned)n);
}

static bool rules_owns_any(void)
{
    for (int d = 0; d < 7; d++)
        if (g_rules_state.written[d] != SYNC_RULES_NONE) return true;
    return false;
}

// An order for the pauses (break_interval, break_pause): rules.json's `breaks`
// is rewritten, every other key as it was, and the next reading applies it.
// Needs the file PlayGuard keeps (its week is not ours to invent) and, for the
// length of a pause, the pauses on.
static void exec_breaks(const SyncIntent *in, SyncOutcome *out)
{
    out->applied = false;
    if (!RULES_JSON[0]) {
        out->reason = SyncReason_NoRules;
        return;
    }
    const size_t n = read_file(RULES_JSON, g_text, sizeof(g_text));
    SyncRules r;
    sync_rules_parse(&r, g_text, n);
    if (!r.valid) {
        ALOG(BL_LOG_DEBUG, "breaks", "order refused: rules.json absent or unreadable (%u B)", (unsigned)n);
        out->reason = SyncReason_NoRules;
        return;
    }
    ALOG(BL_LOG_DEBUG, "breaks", "order: kind %d, %d min (now %s, interval %d, pause %d)", (int)in->kind, (int)in->minutes,
         r.breaks.enabled ? "on" : "off", (int)r.breaks.interval_min, (int)r.breaks.pause_min);
    SyncBreaks b = r.breaks;
    if (in->kind == SyncIntent_BreakInterval) {
        if (in->minutes == 0) {
            b.enabled = false;
        } else {
            // Turned on with the usual 5 minutes (shorter when the interval is).
            if (!b.enabled) b.pause_min = in->minutes > 5 ? 5 : in->minutes - 1;
            b.interval_min = in->minutes;
            b.enabled = true;
        }
    } else {
        if (!b.enabled) {
            out->reason = SyncReason_BreaksOff;
            return;
        }
        b.pause_min = in->minutes;
    }
    if (b.enabled && !sync_breaks_valid(&b)) {   // a pause as long as the interval
        out->reason = SyncReason_OutOfRange;
        return;
    }
    static char text[SYNC_RULES_FILE_MAX];
    size_t len = 0;
    if (!sync_rules_set_breaks(g_text, n, &b, text, sizeof(text), &len)) {
        out->reason = SyncReason_Busy;
        return;
    }
    out->applied = true;
    out->reason = SyncReason_None;
    out->source = "remote_breaks";
    const bool same = b.enabled == r.breaks.enabled && (!b.enabled || (b.interval_min == r.breaks.interval_min &&
                                                                       b.pause_min == r.breaks.pause_min));
    if (same) return;
    if (!write_file(RULES_JSON, text, len)) {
        out->applied = false;
        out->reason = SyncReason_Busy;
        return;
    }
    out->changed = true;
    // What is armed starts again from the new setting, the state tells it now.
    sync_rules_parse(&g_rules, text, len);
    sync_breaks_reset(&g_breaks);
    g_rules_at = 0;
    sync_engine_state_changed(&g_engine);
    ALOG(BL_LOG_INFO, "breaks", "%s (every %d min, %d min pause)", b.enabled ? "set" : "off", (int)b.interval_min, (int)b.pause_min);
}

// An order for the weekly budget (week_budget): rules.json's `week_budget_min`
// is rewritten, every other key as it was (PlayGuard's week stays its own).
static void exec_week_budget(const SyncIntent *in, SyncOutcome *out)
{
    out->applied = false;
    if (!RULES_JSON[0]) {
        out->reason = SyncReason_NoRules;
        return;
    }
    const size_t n = read_file(RULES_JSON, g_text, sizeof(g_text));
    SyncRules r;
    sync_rules_parse(&r, g_text, n);
    if (!r.valid) {
        out->reason = SyncReason_NoRules;
        return;
    }
    static char text[SYNC_RULES_FILE_MAX];
    size_t len = 0;
    if (!sync_rules_set_week_budget(g_text, n, in->minutes, text, sizeof(text), &len)) {
        out->reason = SyncReason_Busy;
        return;
    }
    out->applied = true;
    out->reason = SyncReason_None;
    out->source = "remote_week_budget";
    ALOG(BL_LOG_DEBUG, "week", "order: budget %d min (was %d)", (int)in->minutes, (int)r.week_budget_min);
    if (in->minutes == r.week_budget_min) return;
    if (!write_file(RULES_JSON, text, len)) {
        out->applied = false;
        out->reason = SyncReason_Busy;
        return;
    }
    out->changed = true;
    // The next reading applies it (the week to hold, the state); the state tells the number now.
    sync_rules_parse(&g_rules, text, len);
    memset(&g_week_view, 0, sizeof(g_week_view));
    g_rules_at = 0;
    sync_engine_state_changed(&g_engine);
    ALOG(BL_LOG_INFO, "week", "budget %s (%d min)", in->minutes ? "set" : "off", (int)in->minutes);
}

static void rules_tick(uint64_t now, bool app_session)
{
    if (!g_module_on || g_stopped || app_session || !RULES_JSON[0]) return;
    if (g_rules_at && now - g_rules_at < SYNC_RULES_EVERY_MS) return;
    g_rules_at = now ? now : 1;
    if (!g_rules_state_read) {
        const size_t m = read_file(RULES_STATE, g_text, sizeof(g_text));
        sync_rules_state_parse(&g_rules_state, m ? g_text : "", m);
        g_rules_state_read = true;
    }
    const size_t n = read_file(RULES_JSON, g_text, sizeof(g_text));
    sync_rules_parse(&g_rules, g_text, n);
    // Nothing to apply, nothing of the agent's to put back: no read of the console.
    if (!g_rules.valid || (!g_rules.active && !rules_owns_any())) {
        ALOG(BL_LOG_VERBOSE, "rules", "nothing to do: rules.json %s%s", g_rules.valid ? "valid" : "absent or unreadable",
             g_rules.valid && !g_rules.active ? ", rules off" : "");
        return;
    }
    ALOG(BL_LOG_VERBOSE, "rules", "tick: weekly budget %d min, breaks %s, rules %s", (int)g_rules.week_budget_min,
         g_rules.breaks.enabled ? "on" : "off", g_rules.active ? "active" : "off (limits put back)");

    static PtState pt;
    static PtSample sample;
    const char *was = phase("the rules (pctl)");
    const uint64_t t0 = bl_now_ms();
    pctl_play_timer_query(&pt);
    pctl_play_timer_sample(&sample);
    phase(was);
    const bool console_ok = pt.fw_supported && pt.valid;
    ALOG(console_ok ? BL_LOG_VERBOSE : BL_LOG_DEBUG, "rules", "console read in %u ms: %s, spent %u s (rc 0x%x/0x%x)",
         (unsigned)(bl_now_ms() - t0), console_ok ? "timer readable" : "timer NOT readable", (unsigned)(sample.spent_ns / 1000000000ULL),
         (unsigned)sample.session_rc, (unsigned)sample.spent_rc);

    char date[11];
    SyncRulesInput in;
    memset(&in, 0, sizeof(in));
    today_text(date, &in.weekday);
    in.date = date;
    in.spent_ok = R_SUCCEEDED(sample.session_rc) && R_SUCCEEDED(sample.spent_rc);
    in.spent_s = (uint32_t)(sample.spent_ns / 1000000000ULL);
    // Extra time given today stays on top of the rules (it is put back at midnight).
    if (date[0] && in.weekday >= 0 && g_records.extra_weekday == in.weekday && !strcmp(g_records.extra_date, date) &&
        g_records.extra_base != PT_DAY_NOLIMIT && g_records.extra_value > g_records.extra_base)
        in.extra_min = (uint16_t)(g_records.extra_value - g_records.extra_base);
    // The weekly budget: what was played, by the ledger and by the play log.
    const bool budget = g_rules.active && g_rules.week_budget_min;
    if (budget) {
        if (!g_ledger_read) {
            const size_t m = read_file(WEEK_LEDGER, g_text, sizeof(g_text));
            sync_week_ledger_parse(&g_ledger, m ? g_text : "", m);
            g_ledger_read = true;
        }
        if (in.spent_ok && date[0]) {
            const SyncWeekNote note = sync_week_ledger_note(&g_ledger, date, in.spent_s);
            if (note != SyncWeekNote_Same) {
                g_ledger_dirty = true;
                ALOG(note == SyncWeekNote_NewDate ? BL_LOG_INFO : BL_LOG_DEBUG, "week", "ledger %s: %s, %u s spent",
                     note == SyncWeekNote_NewDate ? "new day" : "updated", date, (unsigned)in.spent_s);
            }
            if (g_ledger_dirty && (note == SyncWeekNote_NewDate || !g_ledger_saved_at ||
                                   now - g_ledger_saved_at >= LEDGER_SAVE_EVERY_MS))
                ledger_save(now);
        }
        read_activity(now, false);
        // A read from before midnight counts today as yesterday: read again.
        if (g_activity_ok && in.weekday >= 0 && g_day_wday[0] != in.weekday) read_activity(now, true);
        in.ledger = &g_ledger;
        in.journal_ok = g_activity_ok && date[0] && (in.weekday < 0 || g_day_wday[0] == in.weekday);
        for (int k = 0; k < SYNC_WEEK_JOURNAL_DAYS; k++) {
            uint32_t s = 0;
            for (size_t i = 0; i < g_n_totals; i++) s += g_totals[i].day_s[k];
            in.journal_s[k] = s;
        }
        in.console = console_ok ? pt.day_min : NULL;
    }
    // The pauses need the console only warning at the limit, with its alarm on
    // (1458): else it would stop the game at each pause, or say nothing. The
    // user clock, which keeps going while the console sleeps, tells a pause.
    in.breaks_ok = console_ok && pt.alarm_only && pt.alarm_disabled_valid && !pt.alarm_disabled;
    if (in.breaks_ok) {
        u64 posix = 0;
        LocalTime lt;
        if (time_local_now(&posix, &lt)) in.at_s = posix;
    }
    uint16_t effective[7];
    sync_rules_effective(&g_rules, &in, &g_breaks, effective);
    {   // What the state tells of the week: played and left, once the budget is worked out.
        SyncWeekPlan wp;
        SyncWeekView view;
        memset(&view, 0, sizeof(view));
        if (sync_rules_week(&g_rules, &in, &wp)) {
            view.week_known = true;
            view.played_min = (int)(wp.played_week_s / 60);
            view.left_min = wp.left_min;
            // Each account's share of the week: the play log's days from the week's first date to today.
            int back = -1;
            if (g_activity_ok && g_n_accounts != SIZE_MAX && date[0] && wp.week_start[0] && sync_week_date_diff(wp.week_start, date, &back) &&
                back >= 0 && back < 7) {
                view.accounts_known = true;
                view.n_accounts = g_n_accounts < SYNC_WEEK_ACCOUNTS ? g_n_accounts : SYNC_WEEK_ACCOUNTS;
                for (size_t i = 0; i < view.n_accounts; i++) {
                    view.accounts[i].uid[0] = g_accounts[i].uid[0];
                    view.accounts[i].uid[1] = g_accounts[i].uid[1];
                    for (int k = 0; k <= back; k++) view.accounts[i].seconds += g_accounts[i].day_s[k];
                }
            }
            ALOG(BL_LOG_DEBUG, "week", "accounts: %s (%u account(s), %d day(s) of the week so far)", view.accounts_known ? "known" : "not known",
                 (unsigned)view.n_accounts, back + 1);
        }
        ALOG(BL_LOG_VERBOSE, "week", "view: %s, played %d min, %d min left", view.week_known ? "known" : "unknown", view.played_min, view.left_min);
        if (view.week_known != g_week_view.week_known || view.played_min != g_week_view.played_min ||
            view.left_min != g_week_view.left_min || view.accounts_known != g_week_view.accounts_known ||
            view.n_accounts != g_week_view.n_accounts || memcmp(view.accounts, g_week_view.accounts, sizeof(view.accounts))) {
            g_week_view = view;
            sync_engine_state_changed(&g_engine);
        }
    }
    if (g_breaks.last_event != SyncBreaksEvent_None && in.breaks_ok) {
        const SyncBreaksEvent ev = g_breaks.last_event;
        g_breaks.last_event = SyncBreaksEvent_None;
        ALOG(BL_LOG_INFO, "breaks", "%s", ev == SyncBreaksEvent_Paused ? "paused" : ev == SyncBreaksEvent_Continued ? "continued" : "new day");
    }
    SyncRulesPlan plan;
    sync_rules_plan(&g_rules, &g_rules_state, pt.day_min, console_ok, effective, &plan);
    ALOG(BL_LOG_VERBOSE, "rules", "plan: %s (mask 0x%x), effective %d,%d,%d,%d,%d,%d,%d", plan.write ? "write" : "no write", (unsigned)plan.mask,
         (int)effective[0], (int)effective[1], (int)effective[2], (int)effective[3], (int)effective[4], (int)effective[5], (int)effective[6]);
    if (!plan.write) return;
    ALOG(BL_LOG_DEBUG, "rules", "writing: %s", plan.why);

    SyncIntent intent;
    memset(&intent, 0, sizeof(intent));
    intent.kind = SyncIntent_LimitsWeek;
    intent.mask = plan.mask;
    memcpy(intent.days, pt.day_min, sizeof(intent.days));
    for (int d = 0; d < 7; d++)
        if (plan.mask & (1u << d)) intent.days[d] = plan.days[d];
    SyncOutcome out;
    sync_outcome_init(&out);
    exec_with(&intent, true, &out);
    if (out.applied) {
        g_rules_last[0] = '\0';
        if (!out.changed) return;
        sync_rules_wrote(&g_rules_state, &g_rules, &plan);
        rules_state_save();
        ALOG(BL_LOG_INFO, "rules", "%s", plan.why);
    } else if (strcmp(g_rules_last, sync_reason_name(out.reason))) {
        snprintf(g_rules_last, sizeof(g_rules_last), "%s", sync_reason_name(out.reason));
        ALOG(BL_LOG_WARN, "rules", "not applied: %s", g_rules_last);
    }
}

static void reload(bool force)
{
    if (!s_sd_mounted) {   // not there at boot: tried again here
        if (!wait_for_sd(1)) return;
        make_dirs();
        force = true;
    }
    const bool conf_changed = force || mtime_of(CONF_PATH) != g_conf_mtime || mtime_of(LINK_PATH) != g_link_mtime;
    const SyncConf before = g_conf;
    if (conf_changed) {
        ALOG(BL_LOG_DEBUG, "conf", "reload%s: sync.conf or link.conf changed", force ? " (asked)" : "");
        load_conf();
    }
    ALOG(BL_LOG_VERBOSE, "conf", "reload%s: %s", force ? " (asked)" : "", conf_changed ? "sync.conf or link.conf changed" : "nothing changed");
    if (force || mtime_of(NRO_STATE) != g_nro_mtime) {
        // PlayGuard saved (it adopts the agent's records first): its view wins.
        const size_t n = read_file(NRO_STATE, g_text, sizeof(g_text));
        agent_nro_parse(&g_nro, n ? g_text : NULL, n);
        g_nro_mtime = mtime_of(NRO_STATE);
        if (g_nro.known) {
            g_records = g_nro.records;
            save_records();
        }
    }
    module_refresh();
    if (!conf_changed || !g_engine_on) return;
    // Another stream (TLS) needs another engine; else it reconnects if needed.
    if (before.tls != g_conf.tls || strcmp(before.ca_file, g_conf.ca_file)) {
        ALOG(BL_LOG_INFO, "link", "the stream changes (%s to %s): the engine starts again", before.tls ? "tls" : "tcp", g_conf.tls ? "tls" : "tcp");
        engine_stop();
        engine_start();
    } else {
        sync_engine_reconfigure(&g_engine, &g_conf);
    }
}

// A new local day: the finished one, and extra time put back (PlayGuard does
// both itself while it runs).
static void new_day(bool app_session)
{
    char today[11];
    today_text(today, NULL);
    if (!today[0] || !strcmp(today, g_today)) return;
    const bool first = !g_today[0];
    memcpy(g_today, today, sizeof(g_today));
    ALOG(first ? BL_LOG_DEBUG : BL_LOG_INFO, "day", "%s: %s%s", first ? "first date read" : "new day", today, app_session ? " (PlayGuard handles it)" : "");
    if (app_session) return;
    if (!first && g_conf.publish_activity && sync_engine_online(&g_engine)) {
        read_activity(bl_now_ms(), true);
        // Yesterday, as the date it was.
        char date[11] = "";
        const TimeRule *rule = time_console_rule();
        u64 now = 0;
        time_local_now(&now, NULL);
        LocalTime t;
        if (rule && rule->to_local(rule->ctx, local_midnight(rule, now, 1), &t)) date_of(&t, date);
        if (date[0]) {
            const size_t n = final_doc(1, date, g_doc, sizeof(g_doc));
            char sub[32];
            snprintf(sub, sizeof(sub), "activity/%s", date);
            if (n) sync_engine_publish(&g_engine, sub, g_doc, n, true);
            ALOG(BL_LOG_DEBUG, "day", "yesterday %s published (%u B)", date, (unsigned)n);
        }
    }
    if (may_write()) {
        int weekday = -1;
        today_text(today, &weekday);
        SyncExecCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.remote_timer_writes = true;   // putting the usual limit back is not a remote order
        ctx.weekday = weekday;
        ctx.today = today;
        ctx.rec = &g_records;
        core_set_read_only(false);
        SyncOutcome out;
        const char *was = phase("the usual limit put back (pctl)");
        const bool restored = sync_exec_restore_extra(&ctx, &out);
        phase(was);
        if (restored || out.records_changed) {
            if (out.records_changed) save_records();
            if (out.applied && out.changed) append_event("restore_extra", "", &out);
            ALOG(BL_LOG_INFO, "rules", "usual limit put back: %s", out.applied ? "done" : sync_reason_name(out.reason));
        }
    }
}

static void hand_over(void)
{
    // Results PlayGuard sent, its requests, and what it pushed.
    AgentResult results[AGENT_ORDERS_MAX];
    uint32_t waiting[AGENT_ORDERS_MAX];
    size_t n_waiting = 0;
    mutexLock(&g_lock);
    const size_t n_results = agent_take_results(&g_shared, results, AGENT_ORDERS_MAX);
    const bool sync_now = g_shared.want_sync_now, want_reload = g_shared.want_reload;
    const bool session_changed = g_shared.session_changed, session = g_shared.app_session;
    const bool foreground_changed = g_shared.foreground_changed;
    g_shared.want_sync_now = g_shared.want_reload = g_shared.session_changed = g_shared.foreground_changed = false;
    const bool state_new = g_shared.state_info.fresh, activity_new = g_shared.activity_info.fresh;
    g_shared.state_info.fresh = g_shared.activity_info.fresh = false;
    char app_version[AGENT_VERSION_MAX];
    snprintf(app_version, sizeof(app_version), "%s", g_shared.app_version);
    mutexUnlock(&g_lock);

    if (n_results || sync_now || want_reload || session_changed || foreground_changed || state_new || activity_new)
        ALOG(BL_LOG_VERBOSE, "ipc", "hand-over: %u result(s)%s%s%s%s%s%s", (unsigned)n_results, sync_now ? ", sync now" : "",
             want_reload ? ", reload" : "", session_changed ? ", session changed" : "", foreground_changed ? ", foreground changed" : "",
             state_new ? ", state pushed" : "", activity_new ? ", activity pushed" : "");
    for (size_t i = 0; i < n_results; i++) {
        SyncOutcome o;
        sync_outcome_init(&o);
        ALOG(BL_LOG_DEBUG, "order", "#%u answered by PlayGuard: %s (%s), rc 0x%x", (unsigned)results[i].id,
             results[i].applied ? "applied" : "not applied", sync_reason_name((SyncReason)results[i].reason), (unsigned)results[i].rc);
        o.rc = results[i].rc;
        o.applied = results[i].applied;
        o.changed = results[i].changed;
        o.reason = (SyncReason)results[i].reason;
        o.relock_failed = results[i].relock_failed;
        sync_engine_order_done(&g_engine, results[i].id, &o);
    }
    if (want_reload) {
        // PlayGuard saved: sync.conf, the profiles, read-only mode.
        ALOG(BL_LOG_DEBUG, "ipc", "PlayGuard saved its settings: read again");
        reload(true);
        if (g_engine_on) sync_engine_discovery_changed(&g_engine);
    }
    if (session_changed) {
        if (session) {
            ALOG(BL_LOG_INFO, "ipc", "PlayGuard opened (%s)", app_version);
            seen_note(true);
        } else {
            mutexLock(&g_lock);
            n_waiting = agent_take_closed(&g_shared, waiting, AGENT_ORDERS_MAX);
            mutexUnlock(&g_lock);
            for (size_t i = 0; i < n_waiting; i++) {
                SyncOutcome o;
                sync_outcome_init(&o);
                o.reason = SyncReason_Waiting;
                ALOG(BL_LOG_DEBUG, "order", "#%u was with PlayGuard, which closed: it waits on the broker", (unsigned)waiting[i]);
                sync_engine_order_done(&g_engine, waiting[i], &o);
            }
            reload(true);   // what PlayGuard saved last
            ALOG(BL_LOG_INFO, "ipc", "PlayGuard closed");
            seen_note(false);
        }
        // The orders kept on the broker come again: to PlayGuard now that
        // it is there, or to the agent now that it is gone.
        sync_engine_replay_orders(&g_engine);
        sync_engine_state_changed(&g_engine);
        sync_engine_activity_changed(&g_engine);
    }
    if (foreground_changed) {
        mutexLock(&g_lock);
        const bool fg = g_shared.app_foreground;
        mutexUnlock(&g_lock);
        ALOG(BL_LOG_DEBUG, "ipc", "PlayGuard is %s", fg ? "in front" : "in the background");
    }
    if (foreground_changed || state_new) sync_engine_state_changed(&g_engine);
    if (activity_new) sync_engine_activity_changed(&g_engine);
    if (sync_now) sync_engine_sync_now(&g_engine);

    // Names, the week and finished days, published as they come.
    if (!sync_engine_online(&g_engine)) return;
    size_t n;
    mutexLock(&g_lock);
    n = agent_take_doc(g_shared.names, &g_shared.names_info, g_doc, sizeof(g_doc));
    mutexUnlock(&g_lock);
    if (n) ALOG(BL_LOG_DEBUG, "ipc", "names pushed by PlayGuard: %u B%s", (unsigned)n, g_conf.publish_activity ? "" : " (not published)");
    if (n && g_conf.publish_activity) sync_engine_publish(&g_engine, "names", g_doc, n, true);
    mutexLock(&g_lock);
    n = agent_take_doc(g_shared.week, &g_shared.week_info, g_doc, sizeof(g_doc));
    mutexUnlock(&g_lock);
    if (n) ALOG(BL_LOG_DEBUG, "ipc", "week pushed by PlayGuard: %u B%s", (unsigned)n, g_conf.publish_activity ? "" : " (not published)");
    if (n && g_conf.publish_activity) sync_engine_publish(&g_engine, "week", g_doc, n, true);
    mutexLock(&g_lock);
    n = agent_take_doc(g_shared.games, &g_shared.games_info, g_doc, sizeof(g_doc));
    mutexUnlock(&g_lock);
    if (n) ALOG(BL_LOG_DEBUG, "ipc", "games pushed by PlayGuard: %u B%s", (unsigned)n, g_conf.publish_games ? "" : " (not published)");
    if (n && g_conf.publish_games) sync_engine_publish(&g_engine, "games", g_doc, n, true);
    for (int i = 0; i < AGENT_FINALS; i++) {
        char sub[32] = "";
        n = 0;
        mutexLock(&g_lock);
        AgentFinal *f = &g_shared.finals[i];
        if (f->fresh && f->len < sizeof(g_doc)) {
            snprintf(sub, sizeof(sub), "activity/%s", f->date);
            memcpy(g_doc, f->doc, f->len);
            n = f->len;
            f->fresh = false;
        }
        mutexUnlock(&g_lock);
        // An empty document clears the day (PlayGuard drops the old ones, and
        // every one when play time is no longer published).
        if (sub[0]) ALOG(BL_LOG_DEBUG, "ipc", "%s pushed by PlayGuard: %u B%s", sub, (unsigned)n, n ? "" : " (clears the day)");
        if (sub[0] && (g_conf.publish_activity || !n)) sync_engine_publish(&g_engine, sub, g_doc, n, true);
    }
}

// The homebrews that relay through the agent (bl:link): their modules' order
// topics are subscribed to, and what they asked to publish goes out, a few
// per turn so the loop is not held up.
static void relay_pump(void)
{
    SyncRelayModule open[AGENT_RELAY_SESSIONS];
    size_t n_open = 0;
    const bool online = sync_engine_online(&g_engine);
    for (int i = 0; i < AGENT_RELAY_SESSIONS; i++) {
        mutexLock(&g_lock);
        const bool got = agent_relay_module_at(&g_relay, i, open[n_open].name, sizeof(open[n_open].name),
                                               open[n_open].version, sizeof(open[n_open].version));
        mutexUnlock(&g_lock);
        if (got) n_open++;
    }
    static size_t seen_open = SIZE_MAX;
    if (n_open != seen_open) {
        seen_open = n_open;
        ALOG(BL_LOG_DEBUG, "relay", "%u homebrew(s) relay through the agent%s", (unsigned)n_open, online ? "" : " (offline)");
    }
    sync_engine_relay_sync(&g_engine, open, n_open);
    mutexLock(&g_lock);
    agent_relay_set_link(&g_relay, g_shared.console_id, online);
    mutexUnlock(&g_lock);
    if (!online) return;
    for (int n = 0; n < 4; n++) {
        char topic[BL_APP_MODULE_MAX + BL_RELAY_SUB_MAX];
        size_t len = 0;
        bool retained = false;
        mutexLock(&g_lock);
        const bool got = agent_relay_take_publish(&g_relay, topic, sizeof(topic), g_doc, sizeof(g_doc), &len, &retained);
        mutexUnlock(&g_lock);
        if (!got) break;
        ALOG(BL_LOG_DEBUG, "relay", "publish for %.60s: %u B%s", topic, (unsigned)len, retained ? ", retained" : "");
        sync_engine_publish_relay(&g_engine, topic, g_doc, len, retained);
    }
}

static void publish_status(void)
{
    mutexLock(&g_lock);
    g_shared.status.link = *sync_engine_status(&g_engine);
    g_shared.status.pending = (uint32_t)sync_engine_pending(&g_engine);
    g_shared.status.configured = g_conf.enabled && !sync_conf_problem(&g_conf);
    g_shared.status.read_only = !may_write();
    g_shared.status.uptime_ms = bl_now_ms();
    const SyncStatus st = g_shared.status.link;
    const uint32_t pending = g_shared.status.pending;
    mutexUnlock(&g_lock);
    {
        static unsigned seen_state = ~0u;
        if ((unsigned)st.state != seen_state) {
            ALOG(BL_LOG_INFO, "link", "state %u -> %u%s%.80s", seen_state == ~0u ? 0u : seen_state, (unsigned)st.state,
                 st.error[0] ? ": " : "", st.error);
            seen_state = (unsigned)st.state;
        }
    }
    if (BL_LOG_ON(g_log_level, BL_LOG_DEBUG)) {
        // What changed since the last turn, not each turn.
        static uint32_t seen[8];
        const uint32_t now_[8] = { (uint32_t)st.state, st.connects, st.publishes, st.orders, st.rejected, st.dropped, pending, st.protocol };
        if (memcmp(seen, now_, sizeof(seen))) {
            memcpy(seen, now_, sizeof(seen));
            ALOG(BL_LOG_DEBUG, "link", "state %u, mqtt %u, connects %u, published %u, orders %u, rejected %u, dropped %u, pending %u%s%.60s",
                 (unsigned)st.state, (unsigned)st.protocol, (unsigned)st.connects, (unsigned)st.publishes, (unsigned)st.orders,
                 (unsigned)st.rejected, (unsigned)st.dropped, (unsigned)pending, st.error[0] ? ", error: " : "", st.error);
        }
    }
}

// ---- the icon of the game played ----

static u64 g_icon_looked;   // the game whose icon was looked for last (0: none)

static size_t read_icon(void *ctx, void *buf, size_t cap)
{
    return fread(buf, 1, cap, (FILE *)ctx);
}

// The app in the foreground (a game, or a homebrew with its own id) has no icon on the broker yet (PlayGuard publishes them,
// docs/sync-protocol.md: one it has not sent, its link offline then, or
// publish_icons turned on since): its JPEG from PlayGuard's icon cache on the
// SD card, streamed a piece at a time (the engine's scratch: no buffer of its
// own), then added to agent_icons.txt, which PlayGuard takes into its
// icons.txt. A game PlayGuard never read (installed or first played since it
// last ran) is not in the cache: without ns the agent cannot read its
// control data, PlayGuard publishes it next time. Looked for once per game.
static void publish_playing_icon(void)
{
    const u64 id = g_playing;
    if (!id || id == g_icon_looked || !g_conf.publish_icons || !sync_engine_online(&g_engine)) return;
    if (sync_titles_kind(&g_titles, id) == SyncTitle_System) return;   // the console's own programs have none
    g_icon_looked = id;
    ALOG(BL_LOG_DEBUG, "icon", "looking for the icon of %016llX", (unsigned long long)id);
    char target[SYNC_ICONS_TARGET_LEN + 1];
    sync_icons_target(g_conf.host, g_conf.port, g_engine.base, target);
    size_t n = read_file(ICONS, g_text, sizeof(g_text));
    if (sync_icons_listed(g_text, n, target, id)) {
        ALOG(BL_LOG_VERBOSE, "icon", "already on the broker (icons.txt)");
        return;
    }
    n = read_file(AGENT_ICONS, g_text, sizeof(g_text));
    if (sync_icons_listed(g_text, n, target, id)) {
        ALOG(BL_LOG_VERBOSE, "icon", "already on the broker (agent_icons.txt)");
        return;
    }
    char path[96], sub[32], id_text[17];
    snprintf(id_text, sizeof(id_text), "%016llX", (unsigned long long)id);
    snprintf(path, sizeof(path), ICON_CACHE "/%s.jpg", id_text);
    snprintf(sub, sizeof(sub), "icon/%s", id_text);
    // Opened first, then measured on the open file (the file cannot change between the two).
    FILE *f = fopen(path, "rb");
    if (!f) {   // PlayGuard's to send
        ALOG(BL_LOG_DEBUG, "icon", "%s: not in PlayGuard's cache (errno %d): PlayGuard will send it", id_text, errno);
        return;
    }
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || st.st_size < 4 || st.st_size > PLAYSTATS_ICON_MAX) {
        ALOG(BL_LOG_DEBUG, "icon", "%s: cached file out of bounds: PlayGuard will send it", id_text);
        fclose(f);
        return;
    }
    unsigned char head[2];
    const bool jpeg = fread(head, 1, 2, f) == 2 && head[0] == 0xFF && head[1] == 0xD8 && fseek(f, 0, SEEK_SET) == 0;
    const int rc = jpeg ? sync_engine_publish_stream(&g_engine, sub, (size_t)st.st_size, true, read_icon, f) : -1;
    fclose(f);
    if (rc < 0) {
        ALOG(BL_LOG_DEBUG, "icon", "%s: %s", id_text, jpeg ? "the connection was lost on the way" : "not a JPEG");
        // The connection lost on the way: again once it is back.
        if (jpeg && !sync_engine_online(&g_engine)) g_icon_looked = 0;
        return;
    }
    n = read_file(AGENT_ICONS, g_text, sizeof(g_text));
    n = sync_icons_add(g_text, n, sizeof(g_text), target, id, (uint32_t)st.st_size);
    if (n) write_file(AGENT_ICONS, g_text, n);
    ALOG(BL_LOG_INFO, "icon", "%s published from PlayGuard's cache (%u B)", id_text, (unsigned)st.st_size);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    mutexInit(&g_lock);
    bl_logbuf_init(&g_log_buf, g_log_store, sizeof(g_log_store));
    bl_trace_set(trace_sink);
    agent_shared_init(&g_shared, AGENT_VERSION);
    agent_relay_init(&g_relay);
    agent_relay_set_version(&g_relay, AGENT_VERSION);
    {
        char fw[16];
        sysinfo_version_string(hosversionGet(), fw, sizeof(fw));
        snprintf(g_firmware, sizeof(g_firmware), "%s", fw);
    }
    system_paths();
    wait_for_sd(40);
    make_dirs();
    {
        // The journal's level before the first line: agent.conf.
        static BlAgentConf jconf;
        static char jtext[1024];
        const size_t jn = read_file(AGENT_CONF_PATH, jtext, sizeof(jtext));
        bl_agent_conf_parse(&jconf, jn ? jtext : "", jn);
        log_conf_apply(&jconf);
    }
    load_conf();
    load_records();
    seen_load();
    g_module_on = module_read();
    agent_ipc_start();
    wall_read(bl_now_ms());
    bl_awake_init(&g_awake);
    console_info_awake(&g_awake);
    readings_start();
    if (R_SUCCEEDED(threadCreate(&g_watchdog, watchdog, NULL, NULL, 0x2000, 0x2D, -2))) threadStart(&g_watchdog);
    // Below the loop's priority (0x2C): a check waiting on the network never delays a turn.
    if (R_SUCCEEDED(threadCreate(&g_checks, checks_thread, NULL, NULL, 0x6000, 0x30, -2))) threadStart(&g_checks);
    ALOG(BL_LOG_INFO, "agent", "%s started, firmware %s, %s", AGENT_VERSION, g_firmware, g_emummc ? "emuMMC" : "sysMMC");
    ALOG(BL_LOG_DEBUG, "agent", "build %s, module %s, sd %s, conf %s, heap %u KB", AGENT_BUILD[0] ? AGENT_BUILD : "unknown",
         g_module_on ? "on" : "off", s_sd_mounted ? "mounted" : "missing", g_conf_ok ? "read" : "defaults", (unsigned)(INNER_HEAP_SIZE / 1024));
    int seen_off = -1;   // why the link is off, said once
    uint64_t turns = 0, turns_since = bl_now_ms(), slowest = 0, last_turn = turns_since;

    for (;;) {
        const uint64_t now = bl_now_ms();
        g_turn_ms = now;
        turns++;
        if (now - last_turn > slowest) slowest = now - last_turn;
        last_turn = now;
        if (now - turns_since >= 30000) {
            const struct mallinfo lmi = mallinfo();
            ALOG(BL_LOG_VERBOSE, "loop", "%u turn(s) in %u s, longest gap %u ms, heap used %d of %d B, phase %s", (unsigned)turns,
                 (unsigned)((now - turns_since) / 1000), (unsigned)slowest, (int)lmi.uordblks, INNER_HEAP_SIZE, g_phase);
            turns = 0;
            slowest = 0;
            turns_since = now;
        }
        phase("the clock (time)");
        wall_read(now);
        if (s_sd_mounted) {
            phase("the journal (SD card)");
            log_flush(now);
        }
        phase("the loop");
        if (now - g_conf_checked >= CONF_CHECK_MS) {
            g_conf_checked = now;
            phase("sync.conf (SD card)");
            reload(false);
        }
        mutexLock(&g_lock);
        // A manager asked it to leave (bl:link's Shutdown), for an update or a stop.
        const bool shutdown = agent_relay_leaving(&g_relay);
        const bool session = g_shared.app_session;
        mutexUnlock(&g_lock);
        if (shutdown && !g_stopped) {
            engine_stop();   // "offline", DISCONNECT
            g_stopped = true;
            ALOG(BL_LOG_INFO, "agent", "stopped: asked to leave the broker");
        } else if (!shutdown && g_stopped) {
            // PlayGuard said Hello again: the update or the stop did not happen.
            g_stopped = false;
            ALOG(BL_LOG_INFO, "agent", "resumed: back on the broker");
        }
        if (g_stopped || !g_conf_ok || !g_conf.enabled || sync_conf_problem(&g_conf)) {
            const int off_why = g_stopped ? 1 : !g_conf_ok ? 2 : !g_conf.enabled ? 3 : 4;
            if (off_why != seen_off) {
                seen_off = off_why;
                ALOG(BL_LOG_INFO, "link", "off: %s", g_stopped ? "asked to leave" : !g_conf_ok ? "no readable settings" :
                     !g_conf.enabled ? "turned off in the settings" : sync_conf_problem(&g_conf));
            }
            phase(PHASE_LINK);
            if (!g_stopped) engine_stop();
            // The local rules need no broker: with none set, they still run.
            rules_tick(now, session);
            publish_status();
            phase("waiting (link off)");
            svcSleepThread(1000000000ULL);
            // Requests still come (reload, a new session); results have
            // nowhere to go and wait.
            mutexLock(&g_lock);
            if (g_shared.want_reload) {
                g_shared.want_reload = false;
                mutexUnlock(&g_lock);
                reload(true);
            } else {
                mutexUnlock(&g_lock);
            }
            continue;
        }
        seen_off = -1;
        phase("the network's start (bsd)");
        if (!sockets_up()) {
            svcSleepThread(5000000000ULL);
            continue;
        }
        if (!g_engine_on) engine_start();
        if (g_module_on) {
            phase("the new day");
            new_day(session);
            phase(PHASE_HANDOVER);
            hand_over();
        }
        relay_pump();
        rules_tick(now, session);
        phase(PHASE_LINK);
        const int sleep_ms = sync_engine_step(&g_engine, 500);
        phase(PHASE_ICON);
        if (g_module_on) publish_playing_icon();
        publish_status();
        phase("waiting");
        if (sleep_ms > 0) svcSleepThread((u64)(sleep_ms > 1000 ? 1000 : sleep_ms) * 1000000ULL);
    }
    return 0;
}
