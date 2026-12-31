/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las mismas muestras, comparadas en coma flotante antes de convertir la página a bytes.
 * La referencia pide la fila entera a bp_patron_fila y pasa por el compositor incluso donde no
 * se ve nada. La prueba cuenta cuántos píxeles le llegan al componer por tramos. */
#include "kripta_profile.h"
#define _POSIX_C_SOURCE 200809L
#include "bp_internal.h"

static int compuestos;
static void contar_mezcla(bp_surface *d, const bp_surface *s, int x, int y, const float *lum,
                          float a, bp_blend_mode bm, int nt) {
    compuestos += s->w * s->h;
    bp_composite_surface_offset(d, s, x, y, lum, a, bm, nt);
}
#define bp_composite_surface_offset contar_mezcla
#include "contenido/bp_render.c"
#undef bp_composite_surface_offset

enum { W = 239, H = 23, N = 787, F = 9 };

static uint32_t estado = 8320123;
static uint32_t siguiente(void) {
    estado ^= estado << 13;
    estado ^= estado >> 17;
    estado ^= estado << 5;
    return estado;
}

static float tono(void) { return (float)(siguiente() >> 8) * (1.0f / 16777216.0f); }

int main(void) {
    static float celda[W * H * 4], fondo[N * F * 4], esperado[N * F * 4], fila[N * 4], lum[N * F];
    static uint32_t fases[F * 32], col[N * 4];
    static uint8_t clip[N * F];
    bp_surface dest = {N, F, fondo, false, NULL, 0.0f}, ref = {N, F, esperado, false, NULL, 0.0f};
    int mal = 0, de_mas = 0;
    for (int r = 0; r < 360; r++) {
        const int modo = r % 9, x0 = (int)(siguiente() % 16), x1 = N - (int)(siguiente() % 29);
        const int y0 = 1, y1 = F - 1;
        const bp_blend_mode bm = modo == 5 ? BP_BM_MULTIPLY : BP_BM_NORMAL;
        const float alfa = modo == 6 ? 0.375f : 1.0f;
        for (int i = 0; i < W * H; i++) {
            for (int k = 0; k < 3; k++) celda[4 * i + k] = tono();
            celda[4 * i + 3] = modo == 2 ? 0.0f : modo == 3 ? tono() : modo == 4 && i % W == W - 1 ? 0.75f : 1.0f;
        }
        for (int i = 0; i < N * F * 4; i++) fondo[i] = esperado[i] = tono();
        for (int i = 0; i < F * 32; i++) fases[i] = siguiente();
        for (int i = 0; i < N * 4; i++) col[i] = (siguiente() % W) * 4;
        for (int i = 0; i < N * F; i++) {
            clip[i] = modo == 1 ? (i % N % 217 == 5 ? 255 : 0) : (siguiente() % 17 ? 255 : (uint8_t)siguiente());
            lum[i] = (float)clip[i] * (1.0f / 255.0f);
        }
        const bp_patron_filas q = {.rgba = celda, .w = W, .h = H, .x0 = x0, .x1 = x1, .y0 = y0, .y1 = y1,
                                    .lado = modo == 7 ? 2 : 4, .fases = fases, .col = modo == 8 ? NULL : col,
                                    .dux = siguiente(), .dvx = siguiente()};
        const uint8_t *c = modo == 0 || modo == 2 ? NULL : clip + y0 * N + x0;
        bp_surface s = {x1 - x0, 1, fila, false, NULL, 0.0f};
        for (int y = y0; y < y1; y++) {
            bp_patron_fila(&q, y - y0, 0, s.w, fila);
            bp_composite_surface_offset(&ref, &s, x0, y, c ? lum : NULL, alfa, bm, 1);
        }
        compuestos = 0;
        bp_patron_pintar_filas(&q, c, N, alfa, bm, &dest, 0, F);
        if (memcmp(esperado, fondo, sizeof(fondo))) mal++;
        if ((modo == 0 || modo == 2) && compuestos) de_mas++;
        if (modo == 1 && compuestos > 4 * 16 * (y1 - y0)) de_mas++;
    }
    printf("mosaico_tramos: %d filas o fondos distintos, %d casos con mezcla evitable\n", mal, de_mas);
    return mal || de_mas;
}
