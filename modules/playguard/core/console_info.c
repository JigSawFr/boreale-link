// The console's readers of console_info.h (libnx): PlayGuard and the agent.
// Each service is opened for its read and closed again, so the agent keeps
// no session it does not need between two documents; a failed call leaves
// its field unknown.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "console_info.h"

#include <stdio.h>
#include <string.h>
#include <switch.h>

#include "bl_trace.h"

// A call to a service of the console: a failure says which call and its code (Debug).
static bool ok_call(const char *what, Result rc)
{
    if (R_FAILED(rc)) BL_TRACE(BL_LOG_DEBUG, "read", "%s failed: rc 0x%x", what, (unsigned)rc);
    return R_SUCCEEDED(rc);
}
#define OK(call) ok_call(#call, (call))

static void nickname_of(char out[0x80])
{
    SetSysDeviceNickName nick;
    memset(&nick, 0, sizeof(nick));
    out[0] = '\0';
    if (OK(setsysGetDeviceNickname(&nick))) {
        _Static_assert(sizeof(((ConsoleLive *)0)->nickname) == sizeof(nick.nickname), "the nickname's size");
        memcpy(out, nick.nickname, 0x80 - 1);
        out[0x80 - 1] = '\0';
    }
}

// ---- what a read is doing, and how long it took ----
// Each call to a service of the console can block (psm, nifm, ts and the rest
// answer late around a sleep): the stage under way is kept where another
// thread can see it (the agent's watchdog names it while it hangs), and a
// call longer than the threshold is reported once it returns.
// The time the console slept through (kept by the agent's watchdog) is taken
// from a read's duration: the monotonic clock keeps running in sleep, and a
// call that blocks around it "took" the night.
static const BlAwake *g_awake;
static volatile u64 g_stage_slept;
static console_slow_fn g_slow;
static uint32_t g_slow_ms = 1000;
static const char *volatile g_stage;
static volatile u64 g_stage_tick;

void console_info_watch(console_slow_fn fn, uint32_t slow_ms)
{
    g_slow = fn;
    g_slow_ms = slow_ms;
}

void console_info_awake(const BlAwake *awake)
{
    g_awake = awake;
}

// Milliseconds since `tick` awake: what was slept through since is out.
static u64 awake_ms_since(u64 tick, u64 slept_at_start)
{
    const u64 ms = armTicksToNs(armGetSystemTick() - tick) / 1000000ULL;
    return g_awake ? bl_awake_span(g_awake, 0, ms, slept_at_start) : ms;
}

const char *console_read_stage(uint64_t *since_ms)
{
    const char *what = g_stage;
    const u64 tick = g_stage_tick, slept = g_stage_slept;
    if (!what) return NULL;
    if (since_ms) *since_ms = awake_ms_since(tick, slept);
    return what;
}

static void stage_begin(const char *what)
{
    g_stage_slept = g_awake ? bl_awake_total(g_awake) : 0;
    g_stage_tick = armGetSystemTick();
    g_stage = what;
}

static void stage_end(void)
{
    const char *what = g_stage;
    const u64 raw = armTicksToNs(armGetSystemTick() - g_stage_tick) / 1000000ULL;
    const u64 ms = awake_ms_since(g_stage_tick, g_stage_slept);
    g_stage = NULL;
    if (raw > ms) BL_TRACE(BL_LOG_DEBUG, "read", "%s: %u ms, %u ms of it asleep (not counted)", what ? what : "?", (unsigned)ms, (unsigned)(raw - ms));
    else BL_TRACE(ms >= 250 ? BL_LOG_DEBUG : BL_LOG_VERBOSE, "read", "%s: %u ms", what ? what : "?", (unsigned)ms);
    if (what && g_slow && ms >= g_slow_ms) g_slow(what, (uint32_t)ms);
}

static void read_setsys(ConsoleLive *out)
{
    stage_begin("set:sys (model, nickname)");
    if (OK(setsysInitialize())) {
        SetSysProductModel model = SetSysProductModel_Invalid;
        if (OK(setsysGetProductModel(&model))) out->model = console_model_of((int)model);
        nickname_of(out->nickname);
        setsysExit();
    }
    stage_end();
}

void console_nickname_read(char out[0x80])
{
    out[0] = '\0';
    stage_begin("set:sys (nickname)");
    if (OK(setsysInitialize())) {
        nickname_of(out);
        setsysExit();
    }
    stage_end();
}

static void read_region(ConsoleLive *out)
{
    stage_begin("set (region)");
    if (OK(setInitialize())) {
        SetRegion region;
        const char *name = OK(setGetRegionCode(&region)) ? console_region_name((int)region) : NULL;
        if (name) snprintf(out->region, sizeof(out->region), "%s", name);
        setExit();
    }
    stage_end();
}

static void read_battery(ConsoleLive *out)
{
    stage_begin("psm (battery, charger)");
    if (OK(psmInitialize())) {
        u32 pct = 0;
        if (OK(psmGetBatteryChargePercentage(&pct)) && pct <= 100) out->battery_pct = (int)pct;
        PsmChargerType charger;
        if (OK(psmGetChargerType(&charger)) && (int)charger >= 0 && (int)charger <= 3)
            out->charger = (int)charger;
        psmExit();
    }
    stage_end();
}

// ---- omm, bounded ----
// omm can stay silent around a sleep, for minutes (19 min seen, 2026-12-02:
// every other figure, psm, ts and nifm, aged with it, as the read of the
// console is one pass). A call stuck in a service cannot be cancelled, so it
// runs on a thread of its own and the pass waits for it OMM_WAIT_MS at most:
// past that the last answer stays (the figure is older, not lost), the call
// goes on in the background, and no new one starts until it returns.
// g_omm_state: 0 idle, 1 running, 2 answered (to collect).
#define OMM_WAIT_MS 2000
static Thread g_omm_thread;
static volatile int g_omm_state;
static volatile int g_omm_answer = -1;      // 0 handheld, 1 docked, -1 no answer
static volatile u64 g_omm_took_ms;
// A blocked call this long that the watchdog did not see sleep is said (a
// sleep in which the threads keep running, the call alone blocked).
#define OMM_UNSEEN_SLEEP_MS 30000
static int g_omm_last = -1;                 // the last answer that came
static bool g_omm_abandoned;                // the pass stopped waiting for this call
static u64 g_omm_slept_at;                  // the sleep ledger when the call began

// True when the console slept during the omm call or woke a moment ago: a call
// that answers late then is the wake, not a fault (the services come back one
// after the other).
static bool omm_around_sleep(void)
{
    if (!g_awake) return false;
    const u64 now_ms = armTicksToNs(armGetSystemTick()) / 1000000ULL;
    return bl_awake_total(g_awake) > g_omm_slept_at || bl_awake_recent(g_awake, now_ms, BL_AWAKE_GRACE_MS);
}

static void omm_worker(void *arg)
{
    (void)arg;
    const u64 t0 = armGetSystemTick();
    int answer = -1;
    Service omm;
    if (OK(smGetService(&omm, "omm"))) {
        u8 mode = 0xFF;
        if (OK(serviceDispatchOut(&omm, 0, mode)) && mode <= 1) answer = mode;   // GetOperationMode: 1 console
        serviceClose(&omm);
    }
    g_omm_answer = answer;
    g_omm_took_ms = armTicksToNs(armGetSystemTick() - t0) / 1000000ULL;
    __atomic_store_n(&g_omm_state, 2, __ATOMIC_RELEASE);
}

// Takes the answer of a finished call and frees its thread.
static void omm_collect(void)
{
    threadWaitForExit(&g_omm_thread);
    threadClose(&g_omm_thread);
    const u64 ms = g_omm_took_ms;
    if (g_omm_answer >= 0) g_omm_last = g_omm_answer;
    if (g_omm_abandoned) {
        // Around a sleep this is the wake and the call is not at fault: Info, the
        // time asleep is not a measure of the call. Awake, it stays a warning.
        const u64 unseen = g_awake ? bl_awake_unseen(g_awake, ms, g_omm_slept_at, OMM_UNSEEN_SLEEP_MS) : 0;
        const bool slept = omm_around_sleep() || unseen;
        BL_TRACE(slept ? BL_LOG_INFO : BL_LOG_WARN, "read", "omm (operation mode) answered after %u ms (%d)%s", (unsigned)ms, g_omm_answer,
                 slept ? ": the console slept in between" : "");
        const u64 seen = g_awake ? bl_awake_total(g_awake) - g_omm_slept_at : 0;
        BL_TRACE(BL_LOG_DEBUG, "read", "omm blocked %u ms, of which %u ms seen as sleep by the watchdog, %u ms not (threshold %u ms)",
                 (unsigned)ms, (unsigned)seen, (unsigned)unseen, (unsigned)OMM_UNSEEN_SLEEP_MS);
        if (unseen) BL_TRACE(BL_LOG_INFO, "read", "the console slept for about %u s: the call to omm was blocked that long while the threads ran on",
                             (unsigned)(unseen / 1000));
        if (g_slow && ms >= g_slow_ms) g_slow("omm (operation mode)", (uint32_t)ms);
    } else {
        BL_TRACE(ms >= 250 ? BL_LOG_DEBUG : BL_LOG_VERBOSE, "read", "omm (operation mode): %u ms, answer %d", (unsigned)ms, g_omm_answer);
    }
    g_omm_abandoned = false;
    __atomic_store_n(&g_omm_state, 0, __ATOMIC_RELAXED);
}

// The operation mode: 1 docked, 0 handheld, -1 unknown (never answered).
static int omm_read(void)
{
    if (__atomic_load_n(&g_omm_state, __ATOMIC_ACQUIRE) == 2) omm_collect();
    if (__atomic_load_n(&g_omm_state, __ATOMIC_ACQUIRE) == 1) {
        BL_TRACE(BL_LOG_DEBUG, "read", "omm (operation mode) still has not answered: last value %d kept", g_omm_last);
        return g_omm_last;
    }
    __atomic_store_n(&g_omm_state, 1, __ATOMIC_RELAXED);
    g_omm_slept_at = g_awake ? bl_awake_total(g_awake) : 0;
    if (R_FAILED(threadCreate(&g_omm_thread, omm_worker, NULL, NULL, 0x2000, 0x30, -2)) || R_FAILED(threadStart(&g_omm_thread))) {
        BL_TRACE(BL_LOG_WARN, "read", "omm (operation mode): its thread did not start, the last value %d is kept", g_omm_last);
        __atomic_store_n(&g_omm_state, 0, __ATOMIC_RELAXED);
        return g_omm_last;
    }
    for (int waited = 0; waited < OMM_WAIT_MS; waited += 10) {
        if (__atomic_load_n(&g_omm_state, __ATOMIC_ACQUIRE) == 2) {
            omm_collect();
            return g_omm_last;
        }
        svcSleepThread(10000000ULL);
    }
    g_omm_abandoned = true;
    // Info, Debug right after a wake: the call goes on in the background and
    // the watchdog names a read stuck for long (a warning); a late answer is
    // judged when it comes (omm_collect).
    BL_TRACE(omm_around_sleep() ? BL_LOG_DEBUG : BL_LOG_INFO, "read",
             "omm (operation mode) did not answer within %u ms: last value %d kept, the call goes on in the background",
             (unsigned)OMM_WAIT_MS, g_omm_last);
    return g_omm_last;
}

static void read_dock(ConsoleLive *out)
{
    // Docked: the operation mode omm keeps (what the dock says, the console
    // asleep in it too; the applet's is not there for a sysmodule), else the
    // boost performance mode (docked and awake only).
    const int mode = omm_read();
    if (mode >= 0) out->docked = mode;
    if (out->docked >= 0) return;
    stage_begin("apm (performance mode)");
    if (OK(apmInitialize())) {
        ApmPerformanceMode perf = ApmPerformanceMode_Invalid;
        if (OK(apmGetPerformanceMode(&perf)) && perf != ApmPerformanceMode_Invalid)
            out->docked = perf == ApmPerformanceMode_Boost;
        apmExit();
    }
    stage_end();
}

static void read_temperature(ConsoleLive *out)
{
    stage_begin("ts (temperature)");
    if (OK(tsInitialize())) {
        TsSession s;
        if (OK(tsOpenSession(&s, TsDeviceCode_LocationInternal))) {
            float t = 0;
            if (OK(tsSessionGetTemperature(&s, &t)) && t > -50 && t < 150) out->temperature_c = (int)(t + 0.5f);
            tsSessionClose(&s);
        }
        tsExit();
    }
    stage_end();
}

static void read_network(ConsoleLive *out)
{
    stage_begin("nifm (network)");
    if (!OK(nifmInitialize(NifmServiceType_User))) {
        stage_end();
        return;
    }
    NifmInternetConnectionType type;
    NifmInternetConnectionStatus status;
    u32 strength = 0;
    if (OK(nifmGetInternetConnectionStatus(&type, &strength, &status))) {
        out->network = type == NifmInternetConnectionType_WiFi ? 1 : type == NifmInternetConnectionType_Ethernet ? 2 : 0;
        if (out->network == 1 && strength <= 3) out->wifi_bars = (int)strength;
    } else {
        out->network = 0;   // no connection at all
    }
    u32 addr = 0;
    if (out->network > 0 && OK(nifmGetCurrentIpAddress(&addr)) && addr) console_ip_text(addr, out->ip);
    if (out->network == 1) {
        // The profile holds the passphrase too: only the SSID is kept, and
        // the copy is wiped (static: off the agent's small stack).
        static NifmNetworkProfileData p;
        memset(&p, 0, sizeof(p));
        if (OK(nifmGetCurrentNetworkProfile(&p))) {
            size_t n = p.wireless_setting_data.ssid_len;
            if (n > sizeof(out->ssid) - 1) n = sizeof(out->ssid) - 1;
            memcpy(out->ssid, p.wireless_setting_data.ssid, n);
            out->ssid[n] = '\0';
        }
        volatile uint8_t *w = (volatile uint8_t *)&p;
        for (size_t i = 0; i < sizeof(p); i++) w[i] = 0;
    }
    nifmExit();
    stage_end();
}

static void uptime_read(ConsoleLive *out)
{
    const u64 freq = armGetSystemTickFreq();
    if (freq) out->uptime_s = armGetSystemTick() / freq;
}

void console_live_read_dynamic(ConsoleLive *out)
{
    // What changes while it runs, unknown again before its read; the model,
    // the nickname and the region stay as they were.
    out->battery_pct = -1;
    out->charger = -1;
    out->docked = -1;
    out->temperature_c = -1000;
    out->network = -1;
    out->ip[0] = '\0';
    out->wifi_bars = -1;
    out->ssid[0] = '\0';
    out->uptime_s = 0;
    read_battery(out);
    read_dock(out);
    read_temperature(out);
    read_network(out);
    uptime_read(out);
}

void console_live_read(ConsoleLive *out)
{
    console_live_init(out);
    read_setsys(out);
    read_region(out);
    console_live_read_dynamic(out);
}

static void space_of(FsFileSystem *fs, ConsoleSpace *out)
{
    s64 free_b = 0, total_b = 0;
    if (OK(fsFsGetFreeSpace(fs, "/", &free_b))) out->free_mb = free_b / (1024 * 1024);
    if (OK(fsFsGetTotalSpace(fs, "/", &total_b))) out->total_mb = total_b / (1024 * 1024);
}

void console_space_read(ConsoleSpace *sd, ConsoleSpace *nand)
{
    sd->free_mb = sd->total_mb = nand->free_mb = nand->total_mb = -1;
    stage_begin("fs (space left)");
    FsFileSystem fs;
    if (OK(fsOpenSdCardFileSystem(&fs))) {
        space_of(&fs, sd);
        fsFsClose(&fs);
    }
    if (OK(fsOpenBisFileSystem(&fs, FsBisPartitionId_User, ""))) {
        space_of(&fs, nand);
        fsFsClose(&fs);
    }
    stage_end();
}
