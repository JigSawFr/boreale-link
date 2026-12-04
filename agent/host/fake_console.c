// fake_console — the console the host agent reads and changes: the services
// agent/source/main.c calls (pctl, pdm, time, set:sys, the console's own
// readings) over a small model in memory, which `console …` commands of the
// control channel (host_ipc.c) set. The agent's own code is the real one; only
// what it asks a service lives here. Names, ids and numbers are made up.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#define _GNU_SOURCE
#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "console_info.h"
#include "core/calendar.h"
#include "core/local_time.h"
#include "core/sysinfo.h"
#include "core/write_guard.h"
#include "pctl_ops.h"
#include "playstats.h"
#include "time_ops.h"

char *fake_heap_start, *fake_heap_end;   // __libnx_initheap names them; never called here

// ---- the model ----

#define FAKE_GAMES 4

typedef struct {
    uint64_t id;
    uint32_t day_s[7];   // [0] today
} FakeGame;

static struct {
    pthread_mutex_t lock;
    uint32_t  hos;
    bool      ams, emummc;
    int64_t   clock_skew;                 // seconds added to the real clock
    u16       limits[7];                  // Sun..Sat minutes, 0xFFFF none
    bool      alarm_only, alarm_disabled, unlocked;
    u32       safety;
    uint64_t  spent_s;                    // today's, the console's counter
    uint64_t  playing, playing_since, waiting;
    FakeGame  games[FAKE_GAMES];
    int       n_games;
    ConsoleLive live;
    int64_t   sd_free_mb, sd_total_mb;
} M = { .lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP };   // a reading calls another one

static bool s_inited;

static void model_init(void)
{
    if (s_inited) return;
    s_inited = true;
    M.hos = MAKEHOSVERSION(22, 0, 0);
    M.ams = true;
    for (int i = 0; i < 7; i++) M.limits[i] = 120;
    M.safety = PctlSafetyLevel_Custom;
    console_live_init(&M.live);
    M.live.model = ConsoleModel_Oled;
    snprintf(M.live.nickname, sizeof(M.live.nickname), "Salon");
    snprintf(M.live.region, sizeof(M.live.region), "eur");
    M.live.battery_pct = 80;
    M.live.charger = 1;
    M.live.docked = 1;
    M.live.temperature_c = 38;
    M.live.network = 1;
    snprintf(M.live.ip, sizeof(M.live.ip), "192.168.1.20");
    M.live.wifi_bars = 3;
    snprintf(M.live.ssid, sizeof(M.live.ssid), "maison");
    M.sd_free_mb = 90000;
    M.sd_total_mb = 128000;
}

static uint64_t now_posix(void) { return (uint64_t)((int64_t)time(NULL) + M.clock_skew); }

static int today_wday(void)
{
    LocalTime t;
    return time_local_now(NULL, &t) ? t.wday : 0;
}

// `console <what> <args…>`, from the control channel. Returns false for an unknown command.
bool fake_console_command(const char *line)
{
    pthread_mutex_lock(&M.lock);
    model_init();
    bool ok = true;
    unsigned a[7];
    unsigned long long id, n;
    char word[32];
    if (sscanf(line, "limits %u %u %u %u %u %u %u", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6]) == 7) {
        for (int i = 0; i < 7; i++) M.limits[i] = (u16)a[i];
    } else if (sscanf(line, "spent %llu", &n) == 1) {
        M.spent_s = n;
    } else if (sscanf(line, "playing %llx", &id) == 1) {
        M.playing = id;
        M.playing_since = id ? now_posix() : 0;
    } else if (sscanf(line, "waiting %llx", &id) == 1) {
        M.waiting = id;
    } else if (sscanf(line, "game %llx %llu", &id, &n) == 2) {
        FakeGame *g = NULL;
        for (int i = 0; i < M.n_games; i++)
            if (M.games[i].id == id) g = &M.games[i];
        if (!g && M.n_games < FAKE_GAMES) {
            g = &M.games[M.n_games++];
            g->id = id;
        }
        if (g) g->day_s[0] = (uint32_t)n;
        else ok = false;
    } else if (sscanf(line, "battery %llu", &n) == 1) {
        M.live.battery_pct = (int)n;
    } else if (sscanf(line, "docked %llu", &n) == 1) {
        M.live.docked = (int)n;
    } else if (sscanf(line, "clock %llu", &n) == 1) {
        M.clock_skew = (int64_t)n - (int64_t)time(NULL);
    } else if (sscanf(line, "unlocked %llu", &n) == 1) {
        M.unlocked = n != 0;
    } else if (sscanf(line, "alarm_only %llu", &n) == 1) {
        M.alarm_only = n != 0;
    } else if (sscanf(line, "nickname %31s", word) == 1) {
        snprintf(M.live.nickname, sizeof(M.live.nickname), "%s", word);
    } else if (sscanf(line, "firmware %u.%u.%u", &a[0], &a[1], &a[2]) == 3) {
        M.hos = MAKEHOSVERSION(a[0], a[1], a[2]);
    } else if (sscanf(line, "emummc %llu", &n) == 1) {
        M.emummc = n != 0;
    } else {
        ok = false;
    }
    pthread_mutex_unlock(&M.lock);
    return ok;
}

// The model as one line, for the control channel's `console` query.
void fake_console_describe(char *out, size_t cap)
{
    pthread_mutex_lock(&M.lock);
    model_init();
    snprintf(out, cap, "limits %u %u %u %u %u %u %u spent %llu unlocked %d playing %llx", M.limits[0], M.limits[1], M.limits[2],
             M.limits[3], M.limits[4], M.limits[5], M.limits[6], (unsigned long long)M.spent_s, M.unlocked,
             (unsigned long long)M.playing);
    pthread_mutex_unlock(&M.lock);
}

// ---- libnx's few reads ----

void hosversionSet(u32 v) { (void)v; }
u32 hosversionGet(void)
{
    pthread_mutex_lock(&M.lock);
    model_init();
    const u32 v = M.hos;
    pthread_mutex_unlock(&M.lock);
    return v;
}

Result threadCreate(Thread *t, void (*entry)(void *), void *arg, void *stack, size_t stack_size, int prio, int cpu)
{
    (void)stack; (void)stack_size; (void)prio; (void)cpu;
    t->fn = entry;
    t->arg = arg;
    return 0;
}

static void *thread_main(void *p)
{
    Thread *t = (Thread *)p;
    t->fn(t->arg);
    return NULL;
}

Result threadStart(Thread *t)
{
    return pthread_create(&t->t, NULL, thread_main, t) == 0 ? 0 : 1;
}

// ---- sysinfo (set:sys, spl) ----

void sysinfo_get(SysInfo *out)
{
    pthread_mutex_lock(&M.lock);
    model_init();
    memset(out, 0, sizeof(*out));
    out->hos_version = M.hos;
    out->is_atmosphere = M.ams;
    out->ams_valid = M.ams;
    out->ams_major = 1; out->ams_minor = 10; out->ams_micro = 2;
    out->emummc_valid = true;
    out->emummc = M.emummc;
    out->serial_valid = true;
    snprintf(out->serial, sizeof(out->serial), "XAW10000000000");
    out->device_id_valid = true;
    out->device_id = 0x0123456789ABCDEFULL;
    pthread_mutex_unlock(&M.lock);
}

void sysinfo_version_string(u32 v, char *buf, size_t size)
{
    snprintf(buf, size, "%u.%u.%u", (unsigned)HOSVER_MAJOR(v), (unsigned)HOSVER_MINOR(v), (unsigned)HOSVER_MICRO(v));
}

// ---- the console's own readings ----

void console_live_read(ConsoleLive *out)
{
    pthread_mutex_lock(&M.lock);
    model_init();
    *out = M.live;
    out->uptime_s = (uint64_t)clock() / CLOCKS_PER_SEC + 3600;
    pthread_mutex_unlock(&M.lock);
}

void console_live_read_dynamic(ConsoleLive *out) { console_live_read(out); }
void console_info_watch(console_slow_fn fn, uint32_t slow_ms) { (void)fn; (void)slow_ms; }
void console_info_awake(const BlAwake *awake) { (void)awake; }
const char *console_read_stage(uint64_t *since_ms)
{
    if (since_ms) *since_ms = 0;
    return NULL;
}
void console_nickname_read(char out[0x80])
{
    pthread_mutex_lock(&M.lock);
    model_init();
    snprintf(out, 0x80, "%s", M.live.nickname);
    pthread_mutex_unlock(&M.lock);
}
void console_space_read(ConsoleSpace *sd, ConsoleSpace *nand)
{
    pthread_mutex_lock(&M.lock);
    model_init();
    sd->free_mb = M.sd_free_mb;
    sd->total_mb = M.sd_total_mb;
    nand->free_mb = 20000;
    nand->total_mb = 29000;
    pthread_mutex_unlock(&M.lock);
}

// ---- time ----

static bool to_local(void *ctx, u64 posix, LocalTime *out)
{
    (void)ctx;
    const time_t t = (time_t)posix;
    struct tm tm;
    gmtime_r(&t, &tm);   // the made-up console lives in UTC
    out->year = (u16)(tm.tm_year + 1900);
    out->month = (u8)(tm.tm_mon + 1);
    out->day = (u8)tm.tm_mday;
    out->hour = (u8)tm.tm_hour;
    out->minute = (u8)tm.tm_min;
    out->second = (u8)tm.tm_sec;
    out->wday = (u8)tm.tm_wday;
    return true;
}

static int to_posix(void *ctx, const LocalTime *w, u64 out[2])
{
    (void)ctx;
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = w->year - 1900;
    tm.tm_mon = w->month - 1;
    tm.tm_mday = w->day;
    tm.tm_hour = w->hour;
    tm.tm_min = w->minute;
    tm.tm_sec = w->second;
    out[0] = (u64)timegm(&tm);
    return 1;
}

const TimeRule *time_console_rule(void)
{
    static const TimeRule rule = { to_local, to_posix, NULL };
    return &rule;
}

bool time_local_now(u64 *posix, LocalTime *local)
{
    pthread_mutex_lock(&M.lock);
    model_init();
    const u64 now = now_posix();
    pthread_mutex_unlock(&M.lock);
    if (posix) *posix = now;
    return local ? to_local(NULL, now, local) : true;
}

void time_clock_snapshot(TimeSnapshot *out)
{
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&M.lock);
    model_init();
    out->user_time = out->network_time = out->local_time = now_posix();
    pthread_mutex_unlock(&M.lock);
    out->automatic = true;
    out->accuracy = true;
    snprintf(out->location, sizeof(out->location), "UTC");
}

Result time_network_accuracy(bool *accurate)
{
    if (accurate) *accurate = true;
    return 0;
}

void time_clock_dump(char *buf, size_t size) { snprintf(buf, size, "clock: made up (host agent)\n"); }

// ---- pctl ----

void pctl_status_fetch(PctlStatus *out)
{
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&M.lock);
    model_init();
    out->safety_level_ok = true;           out->safety_level = M.safety;
    out->pin_length_ok = true;             out->pin_length = 4;
    out->restriction_enabled_ok = true;    out->restriction_enabled = true;
    out->temp_unlocked_ok = true;          out->temp_unlocked = M.unlocked;
    out->pairing_active_ok = true;         out->pairing_active = false;
    out->settings_ok = true;               out->settings.rating_age = 12;
    out->rating_org_ok = true;             out->rating_org = 0;
    out->stereo_vision_ok = true;
    out->free_comm_count_ok = true;
    out->last_updated_ok = true;           out->last_updated = now_posix() - 86400;
    pthread_mutex_unlock(&M.lock);
}

Result pctl_lock_state(u32 *pin_length, bool *unlocked)
{
    pthread_mutex_lock(&M.lock);
    model_init();
    if (pin_length) *pin_length = 4;
    if (unlocked) *unlocked = M.unlocked;
    pthread_mutex_unlock(&M.lock);
    return 0;
}

Result pctl_unlock_restriction_temporarily(void)
{
    pthread_mutex_lock(&M.lock);
    M.unlocked = true;
    pthread_mutex_unlock(&M.lock);
    return 0;
}

Result pctl_relock(void)
{
    pthread_mutex_lock(&M.lock);
    M.unlocked = false;
    pthread_mutex_unlock(&M.lock);
    return 0;
}

void pctl_play_timer_query(PtState *out)
{
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&M.lock);
    model_init();
    out->session_valid = true;
    out->fw_supported = M.hos >= MAKEHOSVERSION(21, 0, 0);
    if (out->fw_supported) {
        out->valid = true;
        memcpy(out->day_min, M.limits, sizeof(out->day_min));
        out->alarm_only = M.alarm_only;
        bool any = false;
        for (int i = 0; i < 7; i++) any |= M.limits[i] != PT_DAY_NOLIMIT;
        out->enabled_valid = true;
        out->enabled = any;
        out->restricted_valid = true;
        out->restricted = any && !M.alarm_only;
        out->temporary_unlocked_valid = true;
        out->temporary_unlocked = M.unlocked;
        out->alarm_disabled_valid = true;
        out->alarm_disabled = M.alarm_disabled;
        const u16 today = M.limits[today_wday()];
        out->remaining_valid = true;
        out->remaining_ns = today == PT_DAY_NOLIMIT ? 0 : ((s64)today * 60 - (s64)M.spent_s) * 1000000000LL;
    }
    pthread_mutex_unlock(&M.lock);
}

void pctl_play_timer_sample(PtSample *out)
{
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&M.lock);
    model_init();
    out->spent_ns = M.spent_s * 1000000000ULL;
    pthread_mutex_unlock(&M.lock);
}

static Result set_limits(const u16 *days)
{
    pthread_mutex_lock(&M.lock);
    memcpy(M.limits, days, sizeof(M.limits));
    pthread_mutex_unlock(&M.lock);
    return 0;
}

Result pctl_play_timer_set_days(const u16 days_min[7]) { return set_limits(days_min); }
Result pctl_play_timer_set_bedtime(const PtBedtime bed[7], int today)
{
    (void)bed; (void)today;
    return 0;
}
Result pctl_play_timer_set_alarm_disabled(bool disabled)
{
    pthread_mutex_lock(&M.lock);
    M.alarm_disabled = disabled;
    pthread_mutex_unlock(&M.lock);
    return 0;
}
Result pctl_set_safety_level(u32 level)
{
    pthread_mutex_lock(&M.lock);
    M.safety = level;
    pthread_mutex_unlock(&M.lock);
    return 0;
}
Result pctl_set_custom_settings(const PctlCustomSettings *s) { (void)s; return 0; }
Result pctl_set_stereo_vision_restricted(bool restricted) { (void)restricted; return 0; }
void pctl_dump(char *buf, size_t bufsz) { snprintf(buf, bufsz, "pctl: made up (host agent)\n"); }

// ---- pdm ----

Result playstats_front(u64 *playing, u64 *since, u64 *waiting)
{
    pthread_mutex_lock(&M.lock);
    model_init();
    *playing = M.playing;
    *since = M.playing_since;
    *waiting = M.waiting;
    pthread_mutex_unlock(&M.lock);
    return 0;
}

size_t playstats_days(PlayLogTotal *out, size_t max, u64 *now, u8 day_wday[7], u64 *playing, u64 *playing_since,
                      u64 *waiting, PlayLogAccountDays *accounts, size_t max_accounts, size_t *n_accounts, Result *rc)
{
    pthread_mutex_lock(&M.lock);
    model_init();
    const u64 t = now_posix();
    if (now) *now = t;
    const int wd = today_wday();
    for (int k = 0; k < 7; k++) day_wday[k] = (u8)(((wd - k) % 7 + 7) % 7);
    size_t n = 0;
    for (int i = 0; i < M.n_games && n < max; i++) {
        memset(&out[n], 0, sizeof(out[n]));
        out[n].app_id = M.games[i].id;
        out[n].today_s = M.games[i].day_s[0];
        for (int k = 0; k < 7; k++) out[n].day_s[k] = M.games[i].day_s[k];
        out[n].week_s = 0;
        for (int k = 0; k < 7; k++) out[n].week_s += out[n].day_s[k];
        n++;
    }
    if (playing) *playing = M.playing;
    if (playing_since) *playing_since = M.playing_since;
    if (waiting) *waiting = M.waiting;
    if (n_accounts) *n_accounts = 0;
    (void)accounts; (void)max_accounts;
    if (rc) *rc = 0;
    pthread_mutex_unlock(&M.lock);
    return n;
}
