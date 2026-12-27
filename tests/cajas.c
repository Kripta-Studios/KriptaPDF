/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de bp_caja_sumar_fila (Kripta Studios): suma a la fila lo mismo que la cuenta píxel a píxel, con el ancho de
 * cada columna calculado, en cajas al azar y con los lados en enteros, a una unidad en coma flotante de ellos, dentro de
 * un solo píxel o sin ancho; en la fila entera y en trozos; y no escribe fuera del trozo. Sale con 0 si todo va bien. */
#include "bp_internal.h"

#define ANCHO 97

static unsigned long long semilla = 0x9e3779b97f4a7c15ULL;

static unsigned azar(unsigned n) {
    semilla = semilla * 6364136223846793005ULL + 1442695040888963407ULL;
    return (unsigned)(semilla >> 33) % n;
}

static float lado(void) {
    const float v = (float)azar(ANCHO + 1);
    switch (azar(5)) {
        case 0: return v;
        case 1: return nextafterf(v, 0.0f);
        case 2: return nextafterf(v, (float)ANCHO);
        default: return (float)azar(ANCHO * 1000u + 1u) / 1000.0f;
    }
}

/* La cuenta de siempre: cada columna de [qa, qb). */
static void de_una_en_una(uint16_t *row, int c0, float x0, float x1, int qa, int qb, float wy) {
    for (int px = qa; px < qb; px++) {
        const float cx0 = (float)px, cx1 = cx0 + 1.0f;
        const float ox = (x1 < cx1 ? x1 : cx1) - (x0 > cx0 ? x0 : cx0);
        if (ox <= 0.0f) continue;
        const uint32_t sum = (uint32_t)row[px - c0] + bp_caja_parte(ox, wy);
        row[px - c0] = sum > 65535u ? 65535u : (uint16_t)sum;
    }
}

int main(void) {
    int mal = 0;
    for (int i = 0; i < 400000 && mal < 10; i++) {
        float x0 = lado(), x1 = azar(4) ? lado() : x0 + (float)azar(3000) / 1000.0f;
        if (x0 > x1) { const float t = x0; x0 = x1; x1 = t; }
        if (x1 > (float)ANCHO) x1 = (float)ANCHO;
        const int ix0 = (int)x0, ix1 = (int)x1 + ((float)(int)x1 < x1);
        /* el trozo que pide la franja, y la columna en que empieza su plano */
        const int c0 = azar(2) ? 0 : (int)azar(ANCHO), c1 = c0 + (int)azar((unsigned)(ANCHO - c0) + 1u);
        const int qa = ix0 > c0 ? ix0 : c0, qb = ix1 < c1 ? ix1 : c1;
        const float wy = bp_caja_fila(azar(3) ? (float)azar(1001) / 1000.0f : 1.0f);
        uint16_t a[ANCHO + 1], b[ANCHO + 1];
        for (int k = 0; k <= ANCHO; k++) a[k] = b[k] = azar(3) ? (uint16_t)azar(65536) : azar(2) ? 0u : 65535u;
        bp_caja_sumar_fila(a, c0, x0, x1, ix0, ix1, qa, qb, wy);
        de_una_en_una(b, c0, x0, x1, qa, qb, wy);
        if (memcmp(a, b, sizeof(a)) != 0) {
            fprintf(stderr, "caja [%.9g, %.9g), columnas [%d, %d) desde %d: distinta\n", (double)x0, (double)x1, qa, qb, c0);
            mal++;
        }
    }
    printf("cajas: %d mal\n", mal);
    return mal != 0;
}
