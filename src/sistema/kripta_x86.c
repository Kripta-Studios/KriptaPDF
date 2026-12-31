/* SPDX-License-Identifier: AGPL-3.0-only */
/* El nivel de instrucciones de esta CPU (Kripta Studios): ver kripta_x86.h. */
#include "sistema/kripta_x86.h"

#if defined(__x86_64__) && defined(__GNUC__)
int bp_x86_nivel;

/* Con prioridad: antes que los constructores corrientes. */
__attribute__((constructor(101))) static void mirar(void) {
    __builtin_cpu_init();
    if (!__builtin_cpu_supports("ssse3")) return;
    bp_x86_nivel = 1;
    if (!__builtin_cpu_supports("avx2") || !__builtin_cpu_supports("fma") || !__builtin_cpu_supports("bmi") ||
        !__builtin_cpu_supports("bmi2") || !__builtin_cpu_supports("popcnt")) return;
    bp_x86_nivel = 2;
    if (__builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("avx512dq") &&
        __builtin_cpu_supports("avx512vl")) bp_x86_nivel = 3;
}
#else
typedef int bp_x86_nada; /* ISO C no admite un fichero vacío */
#endif
