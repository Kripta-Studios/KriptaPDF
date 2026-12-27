/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del seno y el coseno de Windows (Kripta Studios): los mismos bits que los de glibc 2.39 en Linux x86-64, con FMA y sin
 * él, desde los ángulos diminutos hasta los que no caben en un entero, los infinitos y los que no son números. Las huellas son
 * de glibc, con este mismo sorteo. Sale con 0 si todo va bien. */
#include "prueba.h"
#include "windows/libm/libm.h"

enum { RANGOS = 8, VALORES = 100000 };

static const uint64_t glibc[2][RANGOS][2] = {
    {{0xd0b2de69ca869f27u, 0x9a938997617b823au}, {0xb6a07e2085e04bdfu, 0xcfffa4cc3f77533fu},
     {0xb7209d35fa724a00u, 0xa06fbc2f15906b61u}, {0xfd24427190f8f48bu, 0x0152b6453dbf19ffu},
     {0x984cb61c33bb2f58u, 0xb35211df2d18b0a0u}, {0xdced53f3f83dd199u, 0x093659fa03971320u},
     {0x31fdb0d810b266c4u, 0xa15f5bde8119f760u}, {0x33eb2b4ba8360720u, 0xffdcb7f69869ae57u}},
    {{0xd0b2de69ca869f27u, 0x9fb3826e03a7917au}, {0x092610e4ce4c7401u, 0x39aa8c7347962cb5u},
     {0x54577414e21f9f8eu, 0xde4fb9a236eabdbeu}, {0xbc26e639f307d418u, 0xf1bfe68f95bc8ecfu},
     {0xaa4fbd86a4fce08bu, 0xdf13521cc4305431u}, {0x6f2ff07da9b6ca40u, 0xa5763f2e4bd07facu},
     {0x20dddd82f91fd64fu, 0x5c03e48a156cd893u}, {0x841e0c412deb683fu, 0x508f52344ad47d82u}},
};

static uint64_t bits(double x) { return isnan(x) ? 1 : asuint64(x); }
static uint64_t sumar(uint64_t h, double x) { return (h ^ bits(x)) * 1099511628211u; }

int main(void) {
    static const double rango[RANGOS] = {0.126, 0.86, 2.5, 7.0, 400.0, 1e5, 2e8, 0.0}; /* 0: cualquier número */
    double (*const seno[2])(double) = {kw_sin_fma, kw_sin_sse2}, (*const coseno[2])(double) = {kw_cos_fma, kw_cos_sse2};
    void (*const los_dos[2])(double, double *, double *) = {kw_sincos_fma, kw_sincos_sse2};
    __builtin_cpu_init();
    const bool fma = __builtin_cpu_supports("fma") && __builtin_cpu_supports("avx2");
    for (int v = fma ? 0 : 1; v < 2; v++) {
        uint64_t s = 88172645463325252u;
        for (int k = 0; k < RANGOS; k++) {
            uint64_t h[4];
            for (int j = 0; j < 4; j++) h[j] = 14695981039346656037u;
            for (int i = 0; i < VALORES; i++) {
                s ^= s << 13;
                s ^= s >> 7;
                s ^= s << 17;
                const double x = rango[k] > 0.0 ? (double)(int64_t)s * 0x1p-63 * rango[k] : asdouble(s);
                double a, b;
                los_dos[v](x, &a, &b);
                h[0] = sumar(h[0], seno[v](x));
                h[1] = sumar(h[1], coseno[v](x));
                h[2] = sumar(h[2], a);
                h[3] = sumar(h[3], b);
            }
            for (int j = 0; j < 4; j++) {
                COMPROBAR(h[j] == glibc[v][k][j & 1], "%s de hasta %g, %s: %016llx", j & 1 ? "coseno" : "seno", rango[k],
                          v ? "sin FMA" : "con FMA", (unsigned long long)h[j]);
            }
        }
    }
    return resultado("seno_windows");
}
