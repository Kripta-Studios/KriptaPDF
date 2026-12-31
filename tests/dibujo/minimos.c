/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de fmin, fmax, fminf y fmaxf tal como los ve el motor con kripta_x86.h (Kripta Studios): los mismos valores que
 * libm, con infinitos y NaN. Entre 0 y -0, que la norma de C deja libres, basta con que sea uno de los dos.
 * Sale con 0 si todo va bien. */
#include "patrones/bp_mesh_pat.c"

#include "prueba.h"

static uint32_t semilla = 2463534242u;

static uint32_t azar(uint32_t n) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return (semilla >> 8) % n;
}

static double real(double a) { return a * ((double)azar(1u << 20) / (double)(1u << 19) - 1.0); }

static bool mismo(double a, double b) { return isnan(a) ? isnan(b) : a == b; }

static void probar_minimos(void) {
    /* entre paréntesis, la función de libm y no la macro */
    double (*volatile libm[2])(double, double) = {(fmin), (fmax)};
    float (*volatile libmf[2])(float, float) = {(fminf), (fmaxf)};
    const double raros[] = {0.0, -0.0, 1.0, -1.0, (double)INFINITY, -(double)INFINITY, (double)NAN, 1e300, -1e-300, 255.0};
    enum { RAROS = sizeof(raros) / sizeof(*raros) };
    for (int k = 0; k < 20000; k++) {
        const volatile double va = k < RAROS * RAROS ? raros[k / RAROS] : real(4.0), vb = k < RAROS * RAROS ? raros[k % RAROS] : real(4.0);
        const double a = va, b = vb;
        const float af = (float)a, bf = (float)b;
        COMPROBAR(mismo(fmin(a, b), libm[0](a, b)) && mismo(fmax(a, b), libm[1](a, b)), "fmin o fmax de %g y %g", a, b);
        COMPROBAR(mismo((double)fminf(af, bf), (double)libmf[0](af, bf)) && mismo((double)fmaxf(af, bf), (double)libmf[1](af, bf)),
                  "fminf o fmaxf de %g y %g", a, b);
    }
}

int main(void) {
    probar_minimos();
    return resultado("minimos");
}
