/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la composición de cuatro píxeles (src/dibujo/kripta_componer_4px.inc) y del muestreo en coma fija de las texturas
 * (src/dibujo/kripta_textura_bilineal.inc). Incluye bp_rast.c. Sale con 0 si todo va bien.
 *  1. comp4_px deja los mismos bits que composite_straight_px en cada modo de fusión que admite (en Luminosity en
 *     arm64, a menos de 1e-4), con colores, alfas y fondos al azar y en los bordes de cada rama.
 *     tramo4 (en x86-64, con AVX2 y FMA) deja los mismos bits que el camino de un píxel de raster_aa_segment, que con un
 *     búfer de cobertura da la del tramo: tramos cortos al azar, con recorte y sin él, dentro y en los bordes de la superficie.
 *     bucle4 (en arm64), los mismos que sus lados de uno en uno por ese camino.
 *  2. bp_tex_piramide: cada texel es la media redondeada de los 2 x 2 del nivel anterior (los de fuera, cero).
 *  3. q1t_muestra: la suma de los cuatro vecinos por sus pesos de 8 bits, dentro, en los bordes y fuera.
 *  4. q1t_pesar: los cuatro canales con todos los pesos.
 *  5. q1t_cuatro: cuatro muestras seguidas con pasos de los dos signos.
 *  6. q1_tex_fila: una fila entera como muestrear y componer píxel a píxel. */
#include "dibujo/bp_rast.c"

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

enum { TW = 19, TH = 13 };

static double azar_d(double a, double b) { return a + (b - a) * (double)azar() / 4294967296.0; }

/* Devuelve los tramos que tramo4 pinta distinto; en *pintados, los que ha aceptado. */
static int probar_tramos(int *pintados) {
    static float a[TW * TH * 4], b[TW * TH * 4], cob[TW * TH];
    static uint8_t rec[TW * TH];
    bp_surface sa = {TW, TH, a, false, NULL, 0.0f}, sb = {TW, TH, b, false, NULL, 0.0f};
    int malos = 0;
    for (int n = 0; n < 300000; n++) {
        for (int i = 0; i < TW * TH; i++) rec[i] = (azar() & 7u) != 0;
        for (int i = 0; i < TW * TH * 4; i++) a[i] = (i & 3) == 3 && (n & 1) ? 1.0f : valor();
        memcpy(b, a, sizeof(a));
        memset(cob, 0, sizeof(cob));
        const bp_pt p0 = {azar_d(-1.0, TW + 1.0), azar_d(-1.0, TH + 1.0)};
        const bp_pt p1 = {p0.x + azar_d(-1.5, 1.5), p0.y + azar_d(-4.0, 4.0) * azar_d(0.0, 1.0)};
        const double dx = p1.x - p0.x, dy = p1.y - p0.y, len2 = dx * dx + dy * dy, medio = azar_d(0.5, 1.0);
        if (fabs(dx) < 1e-6 || fabs(dy) < 1e-6) continue;
        const double len = sqrt(len2), inv = 1.0 / len;
        const float r = valor(), g = valor(), bl = valor(), alfa = valor();
        const uint8_t *m = n & 2 ? rec : NULL;
        const int y0 = n & 4 ? 5 : 0, y1 = n & 8 ? 9 : TH;
        if (!BP_TRAMO4(&sa, m, p0, p1, dx * inv, dy * inv, len, medio, y0, y1, r, g, bl, alfa)) continue;
        ++*pintados;
        raster_aa_segment(&sb, m, cob, 0, 0, TW, p0, p1, medio, false, 0, y0, y1, r, g, bl, alfa, BP_BM_NORMAL);
        for (int i = 0; i < TW * TH; i++) {
            if (cob[i] > 0.0f) composite_straight_px(&b[4 * i], r, g, bl, alfa * cob[i], BP_BM_NORMAL);
        }
        malos += memcmp(a, b, sizeof(a)) != 0;
    }
    return malos;
}

static int probar_bucles(int *pintados) {
    int malos = 0;
#if defined(__aarch64__)
    static float a[TW * TH * 4], b[TW * TH * 4], cob[TW * TH];
    static uint8_t rec[TW * TH];
    bp_surface sa = {TW, TH, a, false, NULL, 0.0f};
    for (int n = 0; n < 400000; n++) {
        for (int i = 0; i < TW * TH; i++) rec[i] = (azar() & 7u) != 0;
        for (int i = 0; i < TW * TH * 4; i++) a[i] = (i & 3) == 3 ? 1.0f : valor();
        memcpy(b, a, sizeof(a));
        const double radio = azar_d(0.0, 1.6), cx = azar_d(-1.0, TW + 1.0), cy = azar_d(-1.0, TH + 1.0), medio = azar_d(0.3, 0.9999);
        const int lados = 2 + (int)(azar() % (BUCLE4_LADOS - 1u));
        bp_pt p[BUCLE4_LADOS];
        double miny = 1e300, maxy = -1e300;
        for (int i = 0; i < lados; i++) {
            p[i].x = cx + azar_d(-radio, radio);
            p[i].y = cy + azar_d(-radio, radio);
            const uint32_t caso = azar() & 63u;
            if (i && caso == 0) p[i] = p[i - 1];
            if (i && caso == 1) p[i].y = p[i - 1].y;
            if (caso == 2) p[i].x = (double)(int)p[i].x + 0.5;
            miny = fmin(miny, p[i].y);
            maxy = fmax(maxy, p[i].y);
        }
        const float r = valor(), g = valor(), bl = valor(), alfa = valor();
        const uint8_t *m = n & 2 ? rec : NULL;
        const int y0 = n & 4 ? 5 : 0, y1 = n & 8 ? 9 : TH;
        if (!BP_BUCLE4(&sa, m, p, lados, miny, maxy, medio, y0, y1, r, g, bl, alfa)) {
            malos += memcmp(a, b, sizeof(a)) != 0; /* sin pintar nada */
            continue;
        }
        ++*pintados;
        for (int k = 0; k < lados; k++) {
            memset(cob, 0, sizeof(cob));
            raster_aa_segment(&sa, m, cob, 0, 0, TW, p[k], p[k + 1 == lados ? 0 : k + 1], medio, false, 0, y0, y1, r, g, bl, alfa,
                              BP_BM_NORMAL);
            for (int i = 0; i < TW * TH; i++) {
                if (cob[i] > 0.0f) composite_straight_px(&b[4 * i], r, g, bl, alfa * cob[i], BP_BM_NORMAL);
            }
        }
        malos += memcmp(a, b, sizeof(a)) != 0;
    }
#else
    (void)pintados;
#endif
    return malos;
}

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
    q1_tex q = {.t = t, .w = LADO, .h = ALTO, .uw = (int64_t)LADO << 16, .vh = (int64_t)ALTO << 16};
    q1t_limites(&q);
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

/* Los 65 536 pares de pesos, con contrastes de 255 y de un solo nivel en ambos sentidos. */
static int probar_pesos(void) {
    const uint8_t t[] = {0, 255, 17, 253, 255, 0, 16, 254, 255, 255, 255, 255, 0, 0, 254, 254};
    int malos = 0;
    for (int y = 0; y < 256; y++) {
        for (int x = 0; x < 256; x++) {
            const uint32x4_t r = q1t_pesar(vld1_u8(t), vld1_u8(t + 8), x * 256, y * 256);
            for (int c = 0; c < 4; c++) {
                const int a = t[c] * (256 - x) + t[c + 4] * x;
                const int b = t[c + 8] * (256 - x) + t[c + 12] * x;
                malos += r[c] != (uint32_t)(a * (256 - y) + b * y);
            }
        }
    }
    return malos;
}

/* Zonas interiores y de borde; pasos de ambos signos, también a través de los límites del nivel. */
static int probar_cuatro(const uint8_t *t) {
    q1_tex q = {.t = t, .w = LADO, .h = ALTO, .uw = (int64_t)LADO << 16, .vh = (int64_t)ALTO << 16};
    q1t_limites(&q);
    int malos = 0, hechos = 0;
    for (int n = 0; n < 80000; n++) {
        const int64_t u = (int64_t)(azar() % ((LADO + 2u) << 16)) - 65536;
        const int64_t v = (int64_t)(azar() % ((ALTO + 2u) << 16)) - 65536;
        const int64_t du = (int64_t)(azar() % 262145u) - 131072;
        const int64_t dv = (int64_t)(azar() % 262145u) - 131072;
        uint32x4_t p[4];
        bool dentro = true, canales = false;
        for (int i = 0; i < 4; i++) dentro &= q1t_interior(&q, u + i * du, v + i * dv);
        const bool ok = q1t_cuatro(&q, u, v, du, dv, p, &canales);
        malos += ok != dentro;
        if (!ok) continue;
        hechos++;
        if (canales) q1t_trasponer(p);
        for (int i = 0; i < 4; i++) {
            const uint32x4_t r = q1t_muestra(&q, u + i * du, v + i * dv, false);
            malos += memcmp(&r, &p[i], sizeof(r)) != 0;
        }
    }
    return malos + (hechos < 30000) + (hechos > 70000);
}

/* q1_tex_fila deja los mismos bits (en arm64 y en Luminosity, a menos de 1e-4) que muestrear y componer píxel a píxel: fondos vacíos, a
 * medias y opacos, en cada modo, con máscara y sin ella. */
static int probar_filas(const uint8_t *t) {
    static uint8_t tex[LADO * ALTO * 4];
    for (int i = 0; i < LADO * ALTO; i++) { /* premultiplicada, con zonas sin nada */
        const int a = t[4 * i] < 40 ? 0 : t[4 * i + 3];
        for (int c = 0; c < 3; c++) tex[4 * i + c] = (uint8_t)(t[4 * i + c] * a / 255);
        tex[4 * i + 3] = (uint8_t)a;
    }
    enum { ANCHO = 61 };
#if defined(__x86_64__)
    const bool exacto = true;
#else
    const bool exacto = false;
#endif
    const bp_surface src = {LADO, ALTO, NULL, true, tex, 0.0f};
    q1_tex q = {.t = tex, .w = LADO, .h = ALTO, .uw = (int64_t)LADO << 16, .vh = (int64_t)ALTO << 16};
    int malos = 0;
    for (int n = 0; n < 60000; n++) {
        const bp_blend_mode bm = (bp_blend_mode)(azar() % 32u);
        float a[ANCHO * 4], b[ANCHO * 4], lum[ANCHO];
        if (!comp4_admite(bm)) continue;
        const uint32_t fondo = azar() % 4u;
        for (int i = 0; i < ANCHO; i++) {
            for (int c = 0; c < 4; c++) a[4 * i + c] = valor();
            if (fondo < 2u || (fondo == 2u && i < ANCHO / 2)) a[4 * i + 3] = fondo ? 1e-7f : 0.0f;
            lum[i] = valor();
        }
        memcpy(b, a, sizeof(a));
        bp_surface dst = {ANCHO, 1, a, false, NULL, 0.0f};
        const double g = azar_d(0.0, 6.3), e = azar_d(0.2, 1.2), alfa = valor();
        const bp_mat m = {e * cos(g), e * sin(g), -e * sin(g), e * cos(g), azar_d(0.0, LADO), azar_d(0.0, ALTO)};
        const float *mascara = n & 1 ? lum : NULL;
        const bp_reduccion una = {0, 1, 1, 0.0, 0.0};
        if (!BP_X86_FN(q1_tex_fila)(&dst, &src, m, mascara, (float)alfa, bm, 0, 0, ANCHO, una, NULL)) return 1;
        const int64_t du = llrint(m.a * 65536.0), dv = llrint(m.b * 65536.0);
        const int64_t u0 = llrint((m.a * 0.5 + (m.c * 0.5 + m.e)) * 65536.0), v0 = llrint((m.b * 0.5 + (m.d * 0.5 + m.f)) * 65536.0);
        q.ru = llrint(bp_tex_huella(m.a, m.c) * 65536.0);
        q.rv = llrint(bp_tex_huella(m.b, m.d) * 65536.0);
        q1t_limites(&q);
        for (int i = 0; i < ANCHO; i++) {
            const int64_t u = u0 + i * du, v = v0 + i * dv;
            const uint32x4_t p = q1t_interior(&q, u, v) ? q1t_muestra(&q, u, v, false) : q1t_borde(&q, u, v);
            if (p[3] == 0) continue;
            const float fa = (float)p[3], inv = BP_FIJOF(1.0f / fa);
            float s[3], sa = BP_FIJOF(fminf(BP_FIJOF(fa * (1.0f / (255.0f * 65536.0f))), 1.0f) * (float)alfa);
            for (int c = 0; c < 3; c++) s[c] = fminf(BP_FIJOF((float)p[c] * inv), 1.0f);
            if (mascara) sa = BP_FIJOF(sa * bp_clampf(lum[i], 0.0f, 1.0f));
            composite_straight_px(&b[4 * i], s[0], s[1], s[2], sa, bm);
        }
        float dif = 0.0f;
        for (int i = 0; i < ANCHO * 4; i++) dif = fmaxf(dif, fabsf(a[i] - b[i]));
        malos += exacto && bm != BP_BM_LUMINOSITY ? memcmp(a, b, sizeof(a)) != 0 : !(dif < 1e-4f);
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
#if defined(__x86_64__)
    const bool hay = bp_x86_v3();
#else
    const bool hay = true;
#endif
    int pintados = 0;
    const int tramos = probar_tramos(&pintados);
    printf("tramos: %d distintos de %d\n", tramos, pintados);
    fallos += tramos + (hay && pintados < 100000);
    int cerrados = 0;
    const int bucles = probar_bucles(&cerrados);
    printf("subtrayectos cerrados: %d distintos de %d\n", bucles, cerrados);
    fallos += bucles + (BUCLE4_LADOS > 0 && cerrados < 100000);
    static uint8_t t[LADO * ALTO * 8];
    for (int i = 0; i < LADO * ALTO * 4; i++) t[i] = (uint8_t)azar();
    const int piramide = probar_piramide(t), muestras = probar_muestras(t);
    printf("pirámide: %d valores distintos; muestras: %d\n", piramide, muestras);
    fallos += piramide + muestras;
    const int cuatro = probar_cuatro(t);
    printf("muestras consecutivas: %d distintas\n", cuatro);
    fallos += cuatro;
    const int filas = probar_filas(t);
    printf("filas: %d distintas\n", filas);
    fallos += filas;
    const int pesos = probar_pesos();
    printf("pesos bilineales: %d canales distintos\n", pesos);
    fallos += pesos;
#endif
    return fallos != 0;
}
