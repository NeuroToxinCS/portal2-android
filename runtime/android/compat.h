// Force-included (-include) in every runtime translation unit of the Android
// build, never in generated code. Fills in the Darwin-only pthread/stat
// names the runtime uses so the shared sources stay untouched.
#pragma once
#ifdef __ANDROID__
#include <pthread.h>
#include <sched.h>
#include <sys/stat.h>
#include <stdint.h>
#include <time.h>

// SDL runs SDL_main on its own thread, not on the process's main thread: this
// is "the thread the game runs on" (set by main_android.c). The runtime uses
// pthread_main_np to mean exactly that (window and GL calls, profiler).
extern pthread_t rt_android_main_thread;
static inline int pthread_main_np(void) { return pthread_equal(pthread_self(), rt_android_main_thread); }

// Relative wait (Darwin) on top of the absolute CLOCK_REALTIME one.
static inline int pthread_cond_timedwait_relative_np(pthread_cond_t *cond, pthread_mutex_t *mutex, const struct timespec *rel) {
    struct timespec at; clock_gettime(CLOCK_REALTIME, &at);
    at.tv_sec += rel->tv_sec; at.tv_nsec += rel->tv_nsec;
    if (at.tv_nsec >= 1000000000L) { at.tv_sec += 1; at.tv_nsec -= 1000000000L; }
    return pthread_cond_timedwait(cond, mutex, &at);
}

// Darwin's pthread_setname_np names the calling thread; bionic's takes a thread.
#define pthread_setname_np(name) pthread_setname_np(pthread_self(), (name))

// Quality-of-service classes: no equivalent, scheduling is left to Android.
#define QOS_CLASS_USER_INTERACTIVE 0x21
static inline int pthread_attr_set_qos_class_np(pthread_attr_t *a, int qos, int priority) { (void)a; (void)qos; (void)priority; return 0; }
static inline int pthread_set_qos_class_self_np(int qos, int priority) { (void)qos; (void)priority; return 0; }

// struct stat field names.
#define st_atimespec st_atim
#define st_mtimespec st_mtim
#define st_ctimespec st_ctim
#define st_birthtimespec st_ctim


// Darwin clock helpers (runtime/frame_times.c).
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC
static inline uint64_t clock_gettime_nsec_np(clockid_t clock) {
    struct timespec t;
    if (clock_gettime(clock, &t)) return 0;
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

#include <errno.h>
#include <unistd.h>
#ifndef ENOATTR
#define ENOATTR ENODATA
#endif
#ifndef _PC_CASE_SENSITIVE
#define _PC_CASE_SENSITIVE 0x7fff   // pathconf answers EINVAL (-1): treated as case-sensitive
#endif

#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#ifndef TCP_KEEPALIVE
#define TCP_KEEPALIVE TCP_KEEPIDLE   // Darwin's idle time before keepalive probes
#endif
#ifndef EAI_BADHINTS
#define EAI_BADHINTS 1001            // Darwin-only EAI codes: never returned on Linux
#endif
#ifndef EAI_PROTOCOL
#define EAI_PROTOCOL 1002
#endif

// Darwin's <xlocale.h> declares the *_l functions and newlocale; on bionic they are in these.
#include <langinfo.h>
#include <limits.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#ifndef LC_CTYPE_MASK
#define LC_CTYPE_MASK (1 << LC_CTYPE)
#endif

// POSIX shared memory does not exist in bionic: shm_open becomes a file under <data folder>/shm
// (HOME is the app's data folder, set by android/main_android.c).
#ifndef RT_HOST_HAS_SHM_OPEN
#include <fcntl.h>
static inline int shm_open(const char *name, int oflag, mode_t mode) {
    if (!name || !*name) { errno = EINVAL; return -1; }
    while (*name == '/') ++name;
    const char *home = getenv("HOME");
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/shm", home && *home ? home : "/data/local/tmp");
    mkdir(path, 0777);
    size_t used = strlen(path);
    snprintf(path + used, sizeof(path) - used, "/%s", name);
    return open(path, oflag, mode);
}
static inline int shm_unlink(const char *name) {
    const char *home = getenv("HOME");
    char path[PATH_MAX];
    while (name && *name == '/') ++name;
    snprintf(path, sizeof(path), "%s/shm/%s", home && *home ? home : "/data/local/tmp", name ? name : "");
    return unlink(path);
}
#endif

// Registers of a signal context (runtime/rt.c, profile.c): Darwin has uc_mcontext->__ss.__pc,
// Linux arm64 has uc_mcontext.pc and regs[].
#include <signal.h>
#include <ucontext.h>
#define RT_UC_PC(uc) ((uintptr_t)(uc)->uc_mcontext.pc)
#define RT_UC_LR(uc) ((uintptr_t)(uc)->uc_mcontext.regs[30])
#define RT_UC_FP(uc) ((uintptr_t)(uc)->uc_mcontext.regs[29])

// getloadavg: bionic has it from API 29 (the build targets 28); sysinfo() gives the same averages.
#if defined(__ANDROID_API__) && __ANDROID_API__ < 29
#include <sys/sysinfo.h>
static inline int getloadavg(double loadavg[], int nelem) {
    struct sysinfo info;
    if (nelem < 0 || sysinfo(&info)) return -1;
    if (nelem > 3) nelem = 3;
    for (int i = 0; i < nelem; ++i) loadavg[i] = (double)info.loads[i] / 65536.0;
    return nelem;
}
#endif

#ifndef MAP_ANON
#define MAP_ANON MAP_ANONYMOUS
#endif
#endif
