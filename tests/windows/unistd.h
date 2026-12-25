/* SPDX-License-Identifier: AGPL-3.0-only */
/* Para las pruebas en Windows: la unistd.h del compilador y pread, que no trae. */
#ifndef KRIPTA_PRUEBAS_UNISTD_H
#define KRIPTA_PRUEBAS_UNISTD_H
#include_next <unistd.h>
#include <io.h>
#include <stdint.h>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
static inline int64_t pread(int fd, void *d, size_t n, int64_t pos) {
    OVERLAPPED o = {0};
    DWORD leido = 0;
    o.Offset = (DWORD)pos;
    o.OffsetHigh = (DWORD)(pos >> 32);
    if (!ReadFile((HANDLE)_get_osfhandle(fd), d, (DWORD)n, &leido, &o) && GetLastError() != ERROR_HANDLE_EOF) return -1;
    return leido;
}
#endif
