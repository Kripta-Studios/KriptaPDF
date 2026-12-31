/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un trazo da los mismos bits con una máscara de recorte que no quita nada que sin ella, y con una que quita parte, los mismos en lo que
 * deja (Kripta Studios). Según los hilos, un recorte rectangular va con máscara o por cajas, y el dibujo no puede cambiar. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 160, PIXELES = LADO * LADO, TRAZOS = 600 };

static uint32_t semilla = 20261230u;
static double azar(double a, double b) {
    semilla = semilla * 1664525u + 1013904223u;
    return a + (b - a) * (double)(semilla >> 8) / 16777216.0;
}

static float fondo[PIXELES * 4], libre[PIXELES * 4], entero[PIXELES * 4], parte[PIXELES * 4];
static uint8_t todo[PIXELES], medio[PIXELES];

int main(void) {
    static const double anchos[] = {0.0, 0.4, 0.9, 1.7, 3.6, 9.0, 40.0};
    static const float alfas[] = {0.05f, 0.37f, 0.61f, 0.93f, 1.0f};
    const bp_mat m = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
    memset(todo, 255, sizeof(todo));
    for (int i = 0; i < PIXELES; i++) medio[i] = (i / LADO + i % LADO * 3) % 41 < 29 ? 255 : 0;
    int pintados = 0;
    for (int k = 0; k < TRAZOS; k++) {
        const bool opaco = k % 3 != 0;
        for (int i = 0; i < PIXELES; i++) {
            for (int c = 0; c < 3; c++) fondo[4 * i + c] = (float)azar(0.0, 1.0);
            fondo[4 * i + 3] = opaco ? 1.0f : (float)azar(0.0, 1.0);
        }
        bp_path p;
        bp_path_init(&p);
        bp_path_move(&p, azar(-20, LADO + 20), azar(-20, LADO + 20));
        const int lados = 1 + k % 4;
        for (int i = 0; i < lados; i++) bp_path_line(&p, azar(-20, LADO + 20), azar(-20, LADO + 20));
        const double ancho = anchos[k % 7], guion[2] = {azar(2, 20), azar(1, 9)};
        const float a = alfas[k % 5], r = (float)azar(0, 1), g = (float)azar(0, 1), b = (float)azar(0, 1);
        float *const sale[3] = {libre, entero, parte};
        const uint8_t *const mascara[3] = {NULL, todo, medio};
        for (int i = 0; i < 3; i++) {
            memcpy(sale[i], fondo, sizeof(fondo));
            bp_surface s = {LADO, LADO, sale[i], false, NULL, 0.0f};
            bp_rast_stroke_path(&p, m, ancho, k / 7 % 3, k / 5 % 3, 10.0, guion, k % 6 == 5 ? 2 : 0, 0.0, NULL, r, g, b, a, BP_BM_NORMAL,
                                mascara[i], &s, 1);
        }
        bp_path_free(&p);
        int con = 0, mal = 0;
        for (int i = 0; i < PIXELES; i++) {
            const size_t px = 4 * sizeof(float);
            pintados += memcmp(libre + 4 * i, fondo + 4 * i, px) != 0;
            con += memcmp(entero + 4 * i, libre + 4 * i, px) != 0;
            mal += memcmp(parte + 4 * i, (medio[i] ? libre : fondo) + 4 * i, px) != 0;
        }
        COMPROBAR(con == 0 && mal == 0, "trazo %d, ancho %g, alfa %g, fondo %s: %d píxeles distintos con la máscara entera y %d con la otra", k,
                  ancho, (double)a, opaco ? "opaco" : "transparente", con, mal);
    }
    COMPROBAR(pintados > 100000, "solo %d píxeles pintados", pintados);
    return resultado("trazo_con_mascara");
}
