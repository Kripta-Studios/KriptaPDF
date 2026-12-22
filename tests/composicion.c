/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la composición de cuatro píxeles (src/kripta_comp4.inc) y del muestreo en coma fija de las texturas
 * (src/kripta_q1_tex.inc). Incluye bp_rast.c. Sale con 0 si todo va bien.
 *  1. comp4_px deja los mismos bits que composite_straight_px en cada modo de fusión que admite (en Luminosity, a
 *     menos de 1e-4), con colores, alfas y fondos al azar y en los bordes de cada rama. */
#include "bp_rast.c"

#include <stdio.h>

#if defined(KRIPTA_Q1_TEXBIL) && defined(__aarch64__)
static uint32_t semilla = 2463534242u;

static uint32_t azar(void) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return semilla;
}

/* Un valor en [0, 1]: al azar, o uno de los bordes de las ramas de la composición. */
static float valor(void) {
    static const float bordes[] = {0.0f, 1.0f, 1e-7f, 2e-7f, 0.9999f, 0.99995f, 0.5f, 1.0f / 255.0f};
    uint32_t r = azar();
    if ((r & 7u) == 0) return bordes[(r >> 3) & 7u];
    return (float)(azar() >> 8) * (1.0f / 16777216.0f);
}

static int probar_modo(bp_blend_mode bm) {
    int malos = 0;
    for (int n = 0; n < 200000; n++) {
        float a[16], b[16], c[3][4], sa[4];
        for (int i = 0; i < 16; i++) a[i] = b[i] = valor();
        for (int i = 0; i < 4; i++) {
            sa[i] = valor();
            for (int k = 0; k < 3; k++) c[k][i] = valor();
        }
        const float32x4_t s[3] = {vld1q_f32(c[0]), vld1q_f32(c[1]), vld1q_f32(c[2])};
        comp4_px(a, s, vld1q_f32(sa), bm);
        for (int i = 0; i < 4; i++) composite_straight_px(&b[4 * i], c[0][i], c[1][i], c[2][i], sa[i], bm);
        if (bm != BP_BM_LUMINOSITY) {
            malos += memcmp(a, b, sizeof(a)) != 0;
            continue;
        }
        float dif = 0.0f;
        for (int i = 0; i < 16; i++) dif = fmaxf(dif, fabsf(a[i] - b[i]));
        malos += !(dif < 1e-4f);
    }
    return malos;
}
#endif

int main(void) {
    int fallos = 0;
#if defined(KRIPTA_Q1_TEXBIL) && defined(__aarch64__)
    for (int bm = 0; bm < 32; bm++) {
        if (!comp4_admite((bp_blend_mode)bm)) continue;
        int malos = probar_modo((bp_blend_mode)bm);
        printf("modo %d: %d de 200000 bloques distintos\n", bm, malos);
        fallos += malos;
    }
#endif
    return fallos != 0;
}
