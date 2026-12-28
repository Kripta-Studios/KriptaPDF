/* SPDX-License-Identifier: AGPL-3.0-only */
/* Para las pruebas en Windows, que no trae esta cabecera: el tiempo de CPU del proceso y la memoria máxima que ha tenido. */
#ifndef KRIPTA_PRUEBAS_RESOURCE_H
#define KRIPTA_PRUEBAS_RESOURCE_H
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <stdint.h>
#include <sys/time.h>
#define RUSAGE_SELF 0
struct rusage {
    struct timeval ru_utime, ru_stime;
    long ru_maxrss; /* KiB */
};
static inline struct timeval kripta_tiempo(FILETIME f) { /* f, en unidades de 100 ns */
    const uint64_t us = ((uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime) / 10;
    struct timeval t = {0};
    t.tv_sec = (long)(us / 1000000);
    t.tv_usec = (long)(us % 1000000);
    return t;
}
static inline int getrusage(int quien, struct rusage *r) {
    const struct rusage nada = {0};
    FILETIME creado, fin, nucleo, usuario;
    PROCESS_MEMORY_COUNTERS m;
    (void)quien;
    *r = nada;
    if (!GetProcessTimes(GetCurrentProcess(), &creado, &fin, &nucleo, &usuario) ||
        !GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof(m))) return -1;
    r->ru_utime = kripta_tiempo(usuario);
    r->ru_stime = kripta_tiempo(nucleo);
    r->ru_maxrss = (long)(m.PeakWorkingSetSize >> 10);
    return 0;
}
#endif
