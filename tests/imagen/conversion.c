/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los bucles de píxel que llevan una versión por arquitectura. Incluye bp_stream.c. Sale con 0 si todo va bien.
 *  1. bp_conv_bloques (src/imagen/kripta_conversion_8bits.inc) da los bytes de bp_canal8, y bp_conv_premul_bloques los de
 *     bp_p6_k_u8: valores repartidos por todos los exponentes, los del borde de cada nivel y sus vecinos, infinitos y NaN.
 *  2. La suma de un tramo RGB de bp_accum_span_rgb, con todos los largos hasta 200 y uno grande, es la de sus bytes. */
#include "flujos/bp_stream.c"
#include "nivel.h"
#include "imagen/kripta_conversion_8bits.inc"

#include <stdio.h>

static uint32_t semilla = 2463534242u;

static uint32_t azar(void) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return semilla;
}

static float valor(void) {
    static const float bordes[] = {0.0f, -0.0f, 1.0f, -1.0f, 0.5f / 255.0f, 254.5f / 255.0f, 1e-30f, 1e30f, -1e30f, INFINITY, -INFINITY, NAN};
    const uint32_t r = azar();
    union { uint32_t u; float f; } v;
    if ((r & 15u) == 0) return bordes[(r >> 4) % (sizeof(bordes) / sizeof(bordes[0]))];
    if (r & 16u) { /* a unos pasos de donde cambia el nivel */
        v.f = ((float)(azar() % 256u) + 0.5f) / 255.0f;
        v.u += azar() % 9u - 4u;
        return v.f;
    }
    if (r & 32u) return (float)(azar() >> 8) * (1.2f / 16777216.0f) - 0.1f;
    v.u = azar();
    if (v.f != v.f) v.u |= 0x00400000u; /* NaN silencioso */
    return v.f;
}

static uint8_t premul(float c, float a) { return (uint8_t)(bp_clampf(c * a, 0.0f, 1.0f) * 255.0f + 0.5f); }

/* Los canales distintos; en *hechos, los píxeles que hacen los bloques. */
static int probar_conversion(size_t *hechos) {
    enum { N = 1027 };
    static float s[4 * N];
    static uint8_t d[4 * N], p[4 * N];
    int malos = 0;
    for (int v = 0; v < 2000; v++) {
        const size_t n = v < N ? (size_t)v : N;
        for (int i = 0; i < 4 * N; i++) s[i] = valor();
        const size_t a = bp_conv_bloques(s, d, n), b = bp_conv_premul_bloques(s, p, n);
        malos += a > n || b > n;
        *hechos += a;
        for (size_t i = 0; i < 4 * a; i++) malos += d[i] != bp_canal8(s[i]);
        for (size_t i = 0; i < b; i++) {
            const float alfa = bp_clampf(s[4 * i + 3], 0.0f, 1.0f);
            for (size_t k = 0; k < 3; k++) malos += p[4 * i + k] != premul(s[4 * i + k], alfa);
            malos += p[4 * i + 3] != (uint8_t)(alfa * 255.0f + 0.5f);
        }
    }
    return malos;
}
BP_X86_VERSION(int, probar_conversion, (size_t *hechos), (hechos))

static int probar_suma(void) {
    enum { N = 9000 };
    static uint8_t t[3 * N];
    int malos = 0;
    for (int lleno = 0; lleno < 2; lleno++) {
        for (int i = 0; i < 3 * N; i++) t[i] = lleno ? 255 : (uint8_t)azar();
        for (int n = 0; n <= 201; n++) {
            const int x0 = n % 7, x1 = n == 201 ? N : x0 + n;
            uint64_t a[4] = {1, 2, 3, 4}, b[4] = {1, 2, 3, 4};
            bp_accum_span_rgb(t, x0, x1, a, BP_CS_RGB, NULL, NULL);
            for (int x = x0; x < x1; x++) {
                for (int k = 0; k < 3; k++) b[k] += t[3 * x + k];
                b[3]++;
            }
            malos += memcmp(a, b, sizeof(a)) != 0;
        }
    }
    return malos;
}

int main(void) {
    size_t hechos = 0;
    const int conversion = BP_X86_FN(probar_conversion)(&hechos), suma = probar_suma();
    printf("conversión: %d canales distintos (%zu píxeles por bloques); sumas: %d distintas\n", conversion, hechos, suma);
    return conversion != 0 || suma != 0;
}
