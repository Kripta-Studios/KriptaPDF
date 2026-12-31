/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las vueltas de tramos repetidos se suman, aun si otras se restan. Compara los dos barridos de la rejilla
 * con una cuenta directa de todos los cortes antes de compactar. Incluye vueltas mayores que un byte,
 * lados coincidentes, sentidos distintos, tramos parcialmente activos y salidas por ambos bordes. */
#include "dibujo/bp_rast.c"
#include "nivel.h"

#ifdef KRIPTA_KR_LS
enum { FILAS = 3, BLOQUES = KR_GRUPO + 1, N = BLOQUES * KR_BLQ - 19 };

static void contornos(kr_bloque *b, int ancho, int ls, int modo) {
    for (int i = 0; i < N; i++) {
        const int q = i % KR_BLQ, k = modo == 0 ? i % 467 : i / 137;
        const int x = modo == 1 ? 23 : (k * 73 + 17) % ancho;
        const int y = modo == 1 ? 0 : k % 5;
        const float u = (float)(x << ls) + (float)((k % 17) * 2 + 11);
        const float v = u + (float)(k % 21) + 1.0f;
        kr_bloque *p = &b[i / KR_BLQ];
        p->ta[q] = (float)y;
        p->tb[q] = (float)(FILAS * KR_NSUB - (modo == 1 ? 0 : k % 4));
        p->xa[q] = k % 3 == 2 ? v : u;
        p->xb[q] = k % 3 == 2 ? u : v;
        p->da[q] = (float)(k % 5 - 2) * 0.125f;
        p->db[q] = (float)(k % 7 - 3) * 0.25f;
        if (modo == 2 && k % 4 == 0) p->xa[q] = -3.0f;
        if (modo == 2 && k % 4 == 1) p->xb[q] = (float)(ancho << ls) + 10.0f;
        if (modo == 1 && k % 2 == 0) {
            p->xa[q] = u;
            p->xb[q] = v;
        }
    }
}

static void directo(const kr_bloque *b, const kr_ctx *c, int y, int *d, uint16_t *dentro) {
    memset(dentro, 0, (size_t)c->w * sizeof(*dentro));
    for (int t = y * KR_NSUB; t < (y + 1) * KR_NSUB; t++) {
        memset(d, 0, (size_t)(c->ws + 1) * sizeof(*d));
        for (int i = 0; i < N; i++) {
            const kr_bloque *p = &b[i / KR_BLQ];
            const int q = i % KR_BLQ;
            const float s = (float)t - p->ta[q];
            if (s < 0 || (float)t >= p->tb[q]) continue;
            const int a = (int)(p->xa[q] + s * p->da[q]), z = (int)(p->xb[q] + s * p->db[q]);
            d[a < 0 ? 0 : (a < c->ws ? a : c->ws)]++;
            d[z < 0 ? 0 : (z < c->ws ? z : c->ws)]--;
        }
        int v = 0;
        for (int i = 0; i < c->ws; i++) {
            v += d[i];
            dentro[i >> c->ls] += (uint16_t)(c->par_impar ? v % 2 != 0 : v != 0);
        }
    }
}

static int comprobar(int modo) {
    const int ancho = modo == 2 ? 677 : 65, ls = 8;
    uint8_t lut[256][16];
    int izq[FILAS * KR_NSUB] = {0};
    kr_tabla(lut);
    kr_ctx c = {.w = ancho, .ws = ancho << ls, .T = FILAS * KR_NSUB, .ls = ls, .nblq = BLOQUES,
                .fin = {BLOQUES, BLOQUES, BLOQUES}, .npar = {N, 0, 0}, .izq = izq, .lut = lut};
    kr8_puesto p = {0};
    c.tam = kr8_puesto_de(&c, NULL, &p);
    c.mem = (char *)calloc(c.tam, 1);
    c.tm = (kr_tramo *)calloc(BLOQUES, sizeof(*c.tm));
    c.blq = (kr_bloque *)calloc(BLOQUES, sizeof(*c.blq));
    kr_bloque *base = (kr_bloque *)calloc(BLOQUES, sizeof(*base));
    int *d = (int *)malloc((size_t)(c.ws + 1) * sizeof(*d));
    uint16_t *respuesta = (uint16_t *)malloc((size_t)c.w * sizeof(*respuesta));
    int error = 1;
    if (!c.mem || !c.tm || !c.blq || !base || !d || !respuesta) goto fin;
    kr8_puesto_de(&c, c.mem, &p);
    contornos(base, ancho, ls, modo);
    memcpy(c.blq, base, BLOQUES * sizeof(*base));
    for (int i = 0; i < (BLOQUES + KR_GRUPO - 1) / KR_GRUPO; i++) kr_agrupar(&c, i);
    int unicas = 0, total = 0;
    for (int i = 0; i < BLOQUES; i++) {
        kr_medir(&c, i);
        unicas += c.tm[i].cuantos;
        total += c.tm[i].cuantos * c.tm[i].peso;
    }
    error = total != N || unicas >= N;
    for (int regla = 0; regla < 2; regla++) {
        c.par_impar = regla != 0;
        for (int y = 0; y < FILAS; y++) {
            directo(base, &c, y, d, respuesta);
            kr8_fila(&c, &p, y);
            error |= memcmp(respuesta, p.cnt, (size_t)ancho * sizeof(*respuesta)) != 0;
            kr8_fila_lenta(&c, &p, y);
            error |= memcmp(respuesta, p.cnt, (size_t)ancho * sizeof(*respuesta)) != 0;
        }
    }
    kr8_cerrar(&p);
fin:
    free(respuesta); free(d); free(base); free(c.blq); free(c.tm); free(c.mem);
    return error;
}
#endif

int main(void) {
#ifdef KRIPTA_KR_LS
    EN_CADA_NIVEL for (int i = 0; i < 3; i++)
        if (comprobar(i)) {
            fprintf(stderr, "La compactación de aristas ha cambiado las vueltas (caso %d, nivel %d)\n", i, PRUEBA_NIVEL);
            return 1;
        }
#endif
    return 0;
}
