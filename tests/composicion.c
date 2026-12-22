/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la composición de cuatro píxeles (src/kripta_comp4.inc) y del muestreo en coma fija de las texturas
 * (src/kripta_q1_tex.inc). Incluye bp_rast.c. Sale con 0 si todo va bien.
 *  1. comp4_px deja los mismos bits que composite_straight_px en cada modo de fusión que admite (en Luminosity en
 *     arm64, a menos de 1e-4), con colores, alfas y fondos al azar y en los bordes de cada rama.
 *  2. bp_tex_piramide: cada texel es la media redondeada de los 2 x 2 del nivel anterior (los de fuera, cero).
 *  3. q1t_muestra: la suma de los cuatro vecinos por sus pesos de 8 bits, dentro, en los bordes y fuera. */
#include "bp_rast.c"

#include <stdio.h>

#if defined(KRIPTA_COMP4)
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
BP_X86_VERSION(int, probar_modo, (bp_blend_mode bm), (bm))

enum { LADO = 37, ALTO = 21 };

static uint32_t texel(const uint8_t *t, int w, int h, int x, int y, int c) {
    return x < w && y < h ? t[(y * w + x) * 4 + c] : 0u;
}

static int probar_piramide(uint8_t *t) {
    int malos = 0, w = LADO, h = ALTO;
    bp_tex_piramide(t, w, h);
    while (w > 1 || h > 1) {
        const uint8_t *s = t;
        t += w * h * 4;
        const int w2 = (w + 1) / 2, h2 = (h + 1) / 2;
        for (int i = 0; i < w2 * h2 * 4; i++) {
            const int c = i & 3, x = 2 * (i / 4 % w2), y = 2 * (i / 4 / w2);
            const uint32_t v = texel(s, w, h, x, y, c) + texel(s, w, h, x + 1, y, c) + texel(s, w, h, x, y + 1, c) +
                               texel(s, w, h, x + 1, y + 1, c);
            malos += t[i] != (v + 2u) / 4u;
        }
        w = w2;
        h = h2;
    }
    return malos;
}

static int probar_muestras(const uint8_t *t) {
    const q1_tex q = {t, LADO, ALTO, (int64_t)LADO << 16, (int64_t)ALTO << 16};
    int malos = 0;
    for (int n = 0; n < 200000; n++) {
        const int64_t u = (int64_t)(azar() % ((LADO + 2u) << 16)) - 65536;
        const int64_t v = (int64_t)(azar() % ((ALTO + 2u) << 16)) - 65536;
        const uint32x4_t r = q1t_muestra(&q, u, v, q1t_interior(&q, u, v));
        const bool fuera = u < 0 || v < 0 || u >= q.uw || v >= q.vh;
        const int64_t fu = u - 32768, fv = v - 32768;
        const int x = (int)(fu >> 16), y = (int)(fv >> 16);
        const uint32_t tx = (uint32_t)(fu >> 8) & 255u, ty = (uint32_t)(fv >> 8) & 255u;
        const int xs[2] = {bp_tex_lim(x, LADO), bp_tex_lim(x + 1, LADO)};
        const int ys[2] = {bp_tex_lim(y, ALTO), bp_tex_lim(y + 1, ALTO)};
        for (int c = 0; c < 4; c++) {
            const uint32_t e = texel(t, LADO, ALTO, xs[0], ys[0], c) * (256u - tx) * (256u - ty) +
                               texel(t, LADO, ALTO, xs[1], ys[0], c) * tx * (256u - ty) +
                               texel(t, LADO, ALTO, xs[0], ys[1], c) * (256u - tx) * ty +
                               texel(t, LADO, ALTO, xs[1], ys[1], c) * tx * ty;
            malos += r[c] != (fuera ? 0u : e);
        }
    }
    return malos;
}
#endif

int main(void) {
    int fallos = 0;
#if defined(KRIPTA_COMP4)
    for (int bm = 0; bm < 32; bm++) {
        if (!comp4_admite((bp_blend_mode)bm)) continue;
        int malos = BP_X86_FN(probar_modo)((bp_blend_mode)bm);
        printf("modo %d: %d de 200000 bloques distintos\n", bm, malos);
        fallos += malos;
    }
    static uint8_t t[LADO * ALTO * 8];
    for (int i = 0; i < LADO * ALTO * 4; i++) t[i] = (uint8_t)azar();
    const int piramide = probar_piramide(t), muestras = probar_muestras(t);
    printf("pirámide: %d valores distintos; muestras: %d\n", piramide, muestras);
    fallos += piramide + muestras;
#endif
    return fallos != 0;
}
