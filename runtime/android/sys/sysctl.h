// Just enough BSD sysctl for runtime/libc.c, threads.c and procfs.c.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#define CTL_KERN 1
#define KERN_PROCARGS2 49
struct xsw_usage { uint64_t xsu_total, xsu_avail, xsu_used; uint32_t xsu_pagesize; int xsu_encrypted; };
static inline int sysctl(int *name, unsigned namelen, void *oldp, size_t *oldlenp, void *newp, size_t newlen) {
    (void)name; (void)namelen; (void)oldp; (void)oldlenp; (void)newp; (void)newlen;
    errno = ENOENT; return -1;   // KERN_PROCARGS2 (another process's arguments): not available
}
static inline int sysctlbyname(const char *name, void *oldp, size_t *oldlenp, void *newp, size_t newlen) {
    (void)newp; (void)newlen;
    uint64_t value;
    if (!strcmp(name, "hw.memsize")) value = (uint64_t)sysconf(_SC_PHYS_PAGES) * (uint64_t)sysconf(_SC_PAGESIZE);
    else if (!strcmp(name, "hw.logicalcpu") || !strcmp(name, "hw.ncpu")) value = (uint64_t)sysconf(_SC_NPROCESSORS_ONLN);
    else if (!strcmp(name, "hw.l2cachesize") || !strcmp(name, "hw.perflevel0.l2cachesize")) value = 1024 * 1024;
    else { errno = ENOENT; return -1; }
    if (!oldp || !oldlenp) { errno = EINVAL; return -1; }
    if (*oldlenp >= 8) { memcpy(oldp, &value, 8); *oldlenp = 8; }
    else if (*oldlenp >= 4) { uint32_t v = (uint32_t)value; memcpy(oldp, &v, 4); *oldlenp = 4; }
    else { errno = ENOMEM; return -1; }
    return 0;
}
