/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un grupo se compone con el recorte de quien lo pinta en bytes, y solo donde corta se pasa a coma flotante (Kripta Studios;
 * comp_surf_filas, bp_rast.c). Tiene que dar, bit a bit, lo mismo que con la máscara entera ya multiplicada: superficies al azar con
 * trozos opacos, vacíos y a medias, con y sin máscara suave, en todos los modos de fusión y con 1, 2, 4 y 8 hilos. */
#include "bp_internal.h"
#include "prueba.h"

enum { CASOS = 600, LADO = 300 };

static uint32_t semilla = 26122613u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static float parte(void) { return (float)azar(1001) / 1000.0f; }

/* Rachas de hasta 200 píxeles: enteras a 0, enteras a 255, o cada uno con lo suyo. */
static void recorte(uint8_t *m, size_t n) {
    for (size_t i = 0; i < n;) {
        const uint32_t que = azar(5);
        for (size_t fin = i + 1 + azar(200); i < fin && i < n; i++) m[i] = que < 2 ? 255 : que == 2 ? 0 : que == 3 ? (uint8_t)azar(256) : azar(2) ? 255 : 0;
    }
}

static void pintura(float *p, size_t n, bool premul) {
    for (size_t i = 0; i < n;) {
        const uint32_t que = azar(4);
        const float c[3] = {parte(), parte(), parte()};
        for (size_t fin = i + 1 + azar(150); i < fin && i < n; i++) {
            const float a = que == 0 ? 0.0f : que < 3 ? 1.0f : parte();
            for (int k = 0; k < 3; k++) p[4 * i + (size_t)k] = (que == 2 ? parte() : c[k]) * (premul ? a : 1.0f);
            p[4 * i + 3] = a;
        }
    }
}

int main(void) {
    const size_t px = (size_t)LADO * LADO;
    float *fondo = malloc(px * 16), *uno = malloc(px * 16), *otro = malloc(px * 16), *de = malloc(px * 16), *suave = malloc(px * 4), *lum = malloc(px * 4);
    uint8_t *m = malloc(px), *de8 = malloc(px * 4);
    size_t cambian = 0;
    for (int n = 0; n < CASOS; n++) {
        /* a partir de 64 filas y 16.384 píxeles va en hilos */
        const int w = 1 + (int)azar(LADO), h = 1 + (int)azar(LADO), sw = 1 + (int)azar(LADO), sh = 1 + (int)azar(LADO);
        const int x0 = (int)azar((uint32_t)w), y0 = (int)azar((uint32_t)h);
        const bool con_suave = azar(3) == 0, en8 = azar(6) == 0;
        const float alfa = azar(2) ? 1.0f : parte();
        const bp_blend_mode bm = azar(2) ? BP_BM_NORMAL : (bp_blend_mode)azar((uint32_t)BP_BM_LUMINOSITY + 1u);
        const size_t total = (size_t)w * (size_t)h;
        bp_surface dst = {w, h, uno, azar(4) == 0, NULL, 0.0f}, src = {sw, sh, de, azar(4) == 0, NULL, 0.0f};
        pintura(fondo, total, dst.premul);
        pintura(de, (size_t)sw * (size_t)sh, src.premul || en8);
        for (size_t i = 0; en8 && i < 4 * (size_t)sw * (size_t)sh; i++) de8[i] = (uint8_t)(de[i] * 255.0f + 0.5f);
        if (en8) {
            src.rgba = NULL;
            src.rgba8_direct = de8;
            src.premul = true;
        }
        recorte(m, total);
        for (size_t i = 0; i < total; i++) {
            /* ya redondeado, como en comp_surf_filas: con -ffast-math son tres factores que el compilador puede multiplicar en otro orden */
            const volatile float c = (float)m[i] * (1.0f / 255.0f);
            suave[i] = parte();
            lum[i] = con_suave ? suave[i] * c : c;
        }
        memcpy(uno, fondo, total * 16);
        bp_composite_surface_offset(&dst, &src, x0, y0, lum, alfa, bm, 1);
        cambian += memcmp(uno, fondo, total * 16) != 0;
        dst.rgba = otro;
        for (int hilos = 1; hilos <= 8; hilos *= 2) {
            memcpy(otro, fondo, total * 16);
            bp_composite_surface_recorte(&dst, &src, x0, y0, con_suave ? suave : NULL, m, alfa, bm, hilos);
            COMPROBAR(memcmp(uno, otro, total * 16) == 0, "caso %d: distinto con %d hilos (modo %d, alfa %g, %d x %d en %d, %d)", n, hilos,
                      (int)bm, (double)alfa, sw, sh, x0, y0);
        }
    }
    COMPROBAR(cambian > CASOS / 2, "solo pintan algo %d casos", (int)cambian);
    free(fondo);
    free(uno);
    free(otro);
    free(de);
    free(suave);
    free(lum);
    free(m);
    free(de8);
    return resultado("grupo_recorte");
}
