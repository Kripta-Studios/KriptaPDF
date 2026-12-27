/* SPDX-License-Identifier: AGPL-3.0-only */
/* Para las pruebas en Windows: allí clock() da el tiempo de reloj, y los topes de las pruebas son de CPU. */
#ifndef KRIPTA_PRUEBAS_TIME_H
#define KRIPTA_PRUEBAS_TIME_H
#include_next <time.h>
#include <stdint.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
static inline clock_t clock_cpu(void) {
    FILETIME creado, fin, nucleo, usuario;
    if (!GetProcessTimes(GetCurrentProcess(), &creado, &fin, &nucleo, &usuario)) return -1;
    const uint64_t t = ((uint64_t)nucleo.dwHighDateTime << 32 | nucleo.dwLowDateTime) + ((uint64_t)usuario.dwHighDateTime << 32 | usuario.dwLowDateTime);
    return (clock_t)(t / (10000000 / CLOCKS_PER_SEC));
}
#define clock clock_cpu
#endif
