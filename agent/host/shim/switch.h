// A stand-in for libnx's <switch.h> on a desktop: just what the agent's
// main.c names, so that it builds and runs unchanged on the host (see
// host/README.md). Threads are pthreads, services are fakes (fake_console.c).
#pragma once
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;
typedef int64_t  s64;
typedef u32      Result;

#define R_SUCCEEDED(rc) ((rc) == 0)
#define R_FAILED(rc)    ((rc) != 0)
#define MAKEHOSVERSION(_major, _minor, _micro) (((u32)(_major) << 16) | ((u32)(_minor) << 8) | (u32)(_micro))
#define HOSVER_MAJOR(_v) (((_v) >> 16) & 0xFF)
#define HOSVER_MINOR(_v) (((_v) >> 8) & 0xFF)
#define HOSVER_MICRO(_v) ((_v) & 0xFF)

typedef pthread_mutex_t Mutex;
static inline void mutexInit(Mutex *m) { pthread_mutex_init(m, NULL); }
static inline void mutexLock(Mutex *m) { pthread_mutex_lock(m); }
static inline void mutexUnlock(Mutex *m) { pthread_mutex_unlock(m); }

typedef struct {
    pthread_t t;
    void (*fn)(void *);
    void *arg;
} Thread;
Result threadCreate(Thread *t, void (*entry)(void *), void *arg, void *stack, size_t stack_size, int prio, int cpu);
Result threadStart(Thread *t);

static inline void svcSleepThread(s64 ns)
{
    struct timespec ts = { ns / 1000000000LL, ns % 1000000000LL };
    nanosleep(&ts, NULL);
}

// ---- names main.c's start-up hooks and the pure game-log logic use ----
typedef int AppletType;
#define AppletType_None 0
#define BIT(n) (1ULL << (n))
typedef struct { u8 major, minor, micro; } SetSysFirmwareVersion;
typedef int SplConfigItem;
typedef struct { u32 tcp_tx_buf_size, tcp_rx_buf_size, tcp_tx_buf_max_size, tcp_rx_buf_max_size, udp_tx_buf_size, udp_rx_buf_size, sb_efficiency, num_bsd_sessions, bsd_service_type; } SocketInitConfig;
#define BsdServiceType_Auto 0
#define R_MODULE(rc) ((rc) & 0x1FF)
#define R_DESCRIPTION(rc) (((rc) >> 9) & 0x1FFF)
static inline Result smInitialize(void) { return 0; }
static inline void smExit(void) {}
static inline void diagAbortWithResult(Result rc) { (void)rc; abort(); }
static inline Result setsysInitialize(void) { return 1; }
static inline void setsysExit(void) {}
static inline Result setsysGetFirmwareVersion(SetSysFirmwareVersion *f) { (void)f; return 1; }
static inline Result splInitialize(void) { return 1; }
static inline void splExit(void) {}
static inline Result splGetConfig(SplConfigItem i, u64 *o) { (void)i; (void)o; return 1; }
void hosversionSet(u32 v);
u32  hosversionGet(void);
static inline Result fsInitialize(void) { return 0; }
static inline void fsExit(void) {}
static inline Result fsdevMountSdmc(void) { return 0; }
static inline void fsdevUnmountAll(void) {}
static inline Result timeInitialize(void) { return 0; }
static inline void timeExit(void) {}
static inline Result socketInitialize(const SocketInitConfig *c) { (void)c; return 0; }
