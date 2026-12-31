/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las sumas por tramos deben dar el mismo float que el barrido por píxel. Contamos las
 * búsquedas de un cero en la máscara para comprobar el uso del escritor de tramos opacos. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "bp_internal.h"
#include <string.h>

static int tramos, indebidos;
static void *buscar_cero(const void *p, int c, size_t n) {
    if (!c && n >= 32) tramos++;
    return memchr(p, c, n);
}
#define memchr buscar_cero
#include "dibujo/bp_rast.c"
#undef memchr

enum { W = 311 };

static int probar(c1_tmp *t, int modo, int huecos, float alfa, bp_blend_mode mezcla) {
    uint8_t m[W];
    float d[W * 4], ref[W * 4];
    c1_fila f = {.lx1 = W, .nv = (uint8_t)huecos};
    c1_banda b = {0};
    struct c1_vacio v[2];
    bp_c1_lote l = {.w = W, .h = 1, .F = &f, .B = &b, .mask = m, .rgba = d, .V = v};
    c1_op o = {.seq = 1, .tipo = C1_RUTA, .r = .814f, .g = .629f, .b = .037f, .a = alfa, .bm = mezcla};
    int n = 0;
    for (int k = 0; k < 4; k++) {
        for (int j = 0; j < huecos; j++) {
            v[j].a[k] = (float)(32 + j * 148) + .125f * (float)k;
            v[j].b[k] = v[j].a[k] + 8.5f;
        }
        for (int j = 0; j <= modo; j++) {
            int a = 1 + j * 98 + (k & 1);
            int z = a + (modo == 0 ? W - 5 : 93);
            t->E[n++] = (c1_ent){a, -1, .17f * (float)(k + 1), k};
            t->E[n++] = (c1_ent){a + 1, z, 0.0f, k};
            t->E[n++] = (c1_ent){z, -1, .019f * (float)k, k};
        }
    }
    t->q_ok = false;
    for (int pasada = 0; pasada < 3; pasada++) {
        /* Reutilizar la suma de las subfilas al cambiar de lado la parte viva. */
        f.lx0 = pasada == 1 ? 29 : 0;
        f.lx1 = pasada == 2 ? 249 : W;
        for (int k = 0; k < 4; k++) {
            f.xl[k] = (float)f.lx0 + .125f * (float)k;
            f.xr[k] = (float)f.lx1 - .25f * (float)k;
        }
        for (int x = 0; x < W; x++) {
            m[x] = pasada == 1 && x % 43 == 7 ? 0 : (x % 37 == 0 ? 111 : 255);
            if (x < f.lx0 || x >= f.lx1) m[x] = 0;
            for (int j = 0; j < 4; j++) d[x * 4 + j] = (float)((x * 23 + j * 7 + pasada) % 31) / 30.0f;
        }
        memcpy(ref, d, sizeof d);
        c1_cursor q = c1_llenos_fila(&l, 0);
        for (int x = 0; x < W; x++) {
            float c = c1_suma(t->E, n, x) * 0.25f;
            if (!m[x] || c <= 1e-6f) continue;
            if (c > 1.0f) c = 1.0f;
            float a = c1_lleno(&l, 0, x, &q) ? 1.0f : c1_area_viva(&l, 0, x, &q);
            if (a > 0) composite_straight_px(&ref[x * 4], o.r, o.g, o.b, o.a * c * a, o.bm);
        }
        const int antes = tramos;
        c1_cortan corta;
        corta.lo = 0;
        corta.hi = 1;
        corta.n = -1;
        c1_fila_ruta(&l, t, &o, 0, t->E, n, 0, W - 1, &corta);
        /* Aunque .9999f baste para tapar un píxel interior, los bordes siguen mezclándose. */
        if (mezcla != BP_BM_NORMAL || alfa != 1.0f) indebidos += tramos - antes;
        if (memcmp(ref, d, sizeof d) != 0 || f.uni || b.uni) return 1;
    }
    return 0;
}

int main(void) {
    const float alfas[] = {1.0f, .99995f, .9999f, .99989f, .9998f, .7f, .003f, 0.0f};
    c1_tmp t = {0};
    if (!c1_tmp_asegurar(&t, 24, W)) return 2;
    int errores = 0;
    for (int modo = 0; modo <= 2; modo++)
        for (int h = 0; h <= 2; h++)
            for (size_t i = 0; i < sizeof alfas / sizeof alfas[0]; i++) {
                errores += probar(&t, modo, h, alfas[i], BP_BM_NORMAL);
                errores += probar(&t, modo, h, alfas[i], BP_BM_MULTIPLY);
            }
    c1_tmp_liberar(&t);
    fprintf(stderr, "recorte_coberturas: %d filas distintas, %d tramos opacos\n", errores, tramos);
    if (indebidos) fprintf(stderr, "%d tramos con mezcla o alfa no opaco\n", indebidos);
    return errores != 0 || !tramos || indebidos != 0;
}
