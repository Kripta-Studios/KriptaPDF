/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las filas iguales del rectángulo no necesitan un barrido por hilo. Se compara toda la
 * máscara, incluidos los bytes que ya traía y las filas que no se han pedido. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "sistema/kripta_hilos_trozos.h"

static int repartos;
static int contar_trozos(int n, int hilos) {
    repartos++;
    return bp_p_trozos(n, hilos);
}
#define bp_p_trozos contar_trozos
#include "dibujo/bp_rast.c"
#undef bp_p_trozos
#include "prueba.h"

static void comparar(int w, int h, int y0, int y1, bp_mat m, double x, double y, double dx, double dy, bool par) {
    const size_t n = (size_t)w * (size_t)h;
    uint8_t *a = (uint8_t *)malloc(n * 2u);
    if (!a) exit(2);
    uint8_t *b = a + n;
    bp_path p;
    bp_path_init(&p);
    bp_path_rect(&p, x, y, dx, dy);
    /* Usar todas las subfilas del barrido de K0 como referencia. */
    int ne = 0, ini = 0, fin = 0, *izq = NULL;
    bp_edge *aristas = build_clipped_edges(&p, m, w, h, &ne, &ini, &fin, &izq);
    for (size_t i = 0; i < n; i++) a[i] = (uint8_t)(3u + i * 19u);
    if (ini < y0) ini = y0;
    if (fin > y1) fin = y1;
    if (ini >= fin || (!aristas && !izq)) ini = fin = y1;
    memset(a + y0 * w, 0, (size_t)((ini - y0) * w));
    memset(a + fin * w, 0, (size_t)((y1 - fin) * w));
    if (ini < fin) {
        scanline_fill_task t = {.edges = aristas, .num_edges = ne, .left_w = izq, .even_odd = par,
                                .band_y0 = ini, .band_y1 = fin, .w = w, .clip_mask_out = a, .bm = BP_BM_NORMAL};
        scanline_fill_worker(&t);
    }
    free(aristas);
    free(izq);
    for (int nt = 1; nt <= 8; nt *= 2) {
        for (size_t i = 0; i < n; i++) b[i] = (uint8_t)(3u + i * 19u);
        bp_rast_clip_filas(&p, m, par, b, w, h, y0, y1, nt);
        COMPROBAR(memcmp(a, b, n) == 0, "recorte distinto en %d x %d, filas %d a %d con %d hilos", w, h, y0, y1, nt);
    }
    bp_path_free(&p);
    free(a);
}

int main(void) {
    const bp_mat m = bp_mat_identity();
    comparar(641, 512, 3, 505, m, -8.0, 3.125, 611.5, 498.0, false);
    COMPROBAR(!repartos, "el rectángulo ha pedido %d repartos de filas", repartos);
    const double d[] = {-4.0, 0.0, 0.124999, 0.125, 0.375, 0.5, 0.625, 0.875, 0.875001, 12.5};
    const bp_mat giro = {0, 1, -1, 0, 63, 0}, oblicua = {1, .2, -.4, 1, 2, 1};
    for (int k = 0; k < (int)(sizeof(d) / sizeof(*d)); k++) {
        comparar(83, 64, 0, 64, m, d[k], d[k], 79.5, 51.75, k & 1);
        comparar(83, 64, 6, 51, m, 79.5, 54.0, -75.0 + d[k], -56.0, k & 1);
        comparar(83, 64, 4, 20, giro, d[k], -2.0, 57.125, 60.375, k & 1);
        comparar(83, 64, 5, 49, m, 30.0, 10.0, d[k], 51.0, k & 1);
        comparar(83, 64, 3, 31, oblicua, d[k], 1, 31, 24.5, k & 1);
    }
    return resultado("recorte_rectangular");
}
