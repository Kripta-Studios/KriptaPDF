/* SPDX-License-Identifier: AGPL-3.0-only */
/* Para las pruebas en Windows, que no trae esta cabecera: la memoria máxima que ha tenido el proceso. */
#ifndef KRIPTA_PRUEBAS_RESOURCE_H
#define KRIPTA_PRUEBAS_RESOURCE_H
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#define RUSAGE_SELF 0
struct rusage { long ru_maxrss; /* KiB */ };
static inline int getrusage(int quien, struct rusage *r) {
    PROCESS_MEMORY_COUNTERS m;
    (void)quien;
    r->ru_maxrss = 0;
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof(m))) return -1;
    r->ru_maxrss = (long)(m.PeakWorkingSetSize >> 10);
    return 0;
}
#endif
