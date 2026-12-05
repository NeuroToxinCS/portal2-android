#pragma once
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
// Path of the shared object holding this code (libmain.so): the Android
// equivalent of the executable the Mac build asks dyld for. rt_android_exe is
// filled in by main_android.c from dladdr().
extern char rt_android_exe[PATH_MAX];
static inline int _NSGetExecutablePath(char *buf, uint32_t *size) {
    size_t n = strlen(rt_android_exe);
    if (n + 1 > *size) { *size = (uint32_t)(n + 1); return -1; }
    memcpy(buf, rt_android_exe, n + 1);
    return 0;
}
