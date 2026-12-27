/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una cara TrueType para las pruebas de fuentes sin incrustar (Kripta Studios): se escribe en la carpeta de trabajo
 * con el nombre de la fuente del PDF y se le da al motor como carpeta de fuentes (font_dir). Cuatro glifos, con 1000
 * unidades por em:
 *   0  .notdef  vacío           avance 1000
 *   1  space    vacío           avance  400
 *   2  A        caja 500 x 1000 avance  600
 *   3  otro     caja 1000 x 200 avance 1000
 * y dos 'cmap': el de Macintosh (1, 0) lleva 0x20 al 1, 0x41 al 2 y 0x9B al 3; el de Unicode (3, 1), U+0020 al 1,
 * U+0041 al 2 y U+4E2D al 3. Su 'post' no da nombres. */
#ifndef KRIPTA_CARA_H
#define KRIPTA_CARA_H

#include "prueba.h"

enum { CARA_AVANCE_ESPACIO = 400, CARA_AVANCE_A = 600, CARA_ANCHO_A = 500, CARA_ALTO_OTRO = 200 };

static inline void cara_be(texto *t, unsigned v, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) anadir(t, &(uint8_t){(uint8_t)(v >> (8 * i))}, 1);
}

/* Una caja de w x h desde el origen: un contorno de cuatro puntos. */
static inline void cara_caja(texto *glyf, int w, int h) {
    const unsigned cabeza[] = {1, 0, 0, (unsigned)w, (unsigned)h, 3, 0}; /* un contorno, la caja, su último punto, sin programa */
    const int dx[] = {0, w, 0, -w}, dy[] = {0, 0, h, 0};
    for (int i = 0; i < 7; i++) cara_be(glyf, cabeza[i], 2);
    cara_be(glyf, 0x01010101u, 4); /* cuatro puntos de la curva: x e y con dos bytes */
    for (int i = 0; i < 4; i++) cara_be(glyf, (unsigned)dx[i] & 0xFFFFu, 2);
    for (int i = 0; i < 4; i++) cara_be(glyf, (unsigned)dy[i] & 0xFFFFu, 2);
    cara_be(glyf, 0, 2);
}

/* La cara con esos n contornos de cuatro puntos, en unidades de 0 a 1000, en el glifo A; con n = 0, la caja de arriba. */
static inline texto cara_con(const int (*c)[4][2], int n) {
    static const char *const nombres[] = {"cmap", "glyf", "head", "hhea", "hmtx", "loca", "maxp", "post"};
    enum { N = sizeof(nombres) / sizeof(nombres[0]), GLIFOS = 4, TRAMOS = 4 };
    texto tabla[N] = {{0}};
    texto *cmap = &tabla[0], *glyf = &tabla[1], *head = &tabla[2], *hhea = &tabla[3], *hmtx = &tabla[4];
    texto *loca = &tabla[5], *maxp = &tabla[6], *post = &tabla[7];
    /* cmap: dos tablas, la (1, 0) con formato 0 y la (3, 1) con formato 4 */
    cara_be(cmap, 0, 2);
    cara_be(cmap, 2, 2);
    cara_be(cmap, 0x00010000u, 4);
    cara_be(cmap, 20, 4);
    cara_be(cmap, 0x00030001u, 4);
    cara_be(cmap, 20 + 262, 4);
    cara_be(cmap, 0, 2);
    cara_be(cmap, 262, 2);
    cara_be(cmap, 0, 2);
    for (int c = 0; c < 256; c++) cara_be(cmap, c == 0x20 ? 1 : c == 0x41 ? 2 : c == 0x9B ? 3 : 0, 1);
    static const unsigned codigo[TRAMOS] = {0x20, 0x41, 0x4E2D, 0xFFFF}, glifo[TRAMOS] = {1, 2, 3, 0};
    cara_be(cmap, 4, 2);
    cara_be(cmap, 16 + 8 * TRAMOS, 2);
    cara_be(cmap, 0, 2);
    cara_be(cmap, 2 * TRAMOS, 2);
    cara_be(cmap, 8, 2); /* searchRange, entrySelector y rangeShift de cuatro tramos */
    cara_be(cmap, 2, 2);
    cara_be(cmap, 0, 2);
    for (int i = 0; i < TRAMOS; i++) cara_be(cmap, codigo[i], 2); /* endCode */
    cara_be(cmap, 0, 2);
    for (int i = 0; i < TRAMOS; i++) cara_be(cmap, codigo[i], 2);                           /* startCode */
    for (int i = 0; i < TRAMOS; i++) cara_be(cmap, (glifo[i] - codigo[i]) & 0xFFFFu, 2); /* idDelta */
    for (int i = 0; i < TRAMOS; i++) cara_be(cmap, 0, 2);                                   /* idRangeOffset */
    if (n) {
        const unsigned cabeza[] = {(unsigned)n, 0, 0, 1000, 1000};
        for (int i = 0; i < 5; i++) cara_be(glyf, cabeza[i], 2);
        for (int i = 0; i < n; i++) cara_be(glyf, (unsigned)(4 * i + 3), 2);
        cara_be(glyf, 0, 2);
        for (int i = 0; i < 4 * n; i++) cara_be(glyf, 1, 1);
        for (int eje = 0; eje < 2; eje++) {
            int antes = 0;
            for (int i = 0; i < 4 * n; i++) {
                cara_be(glyf, (unsigned)(c[i / 4][i % 4][eje] - antes) & 0xFFFFu, 2);
                antes = c[i / 4][i % 4][eje];
            }
        }
        while (glyf->n & 3u) cara_be(glyf, 0, 1);
    } else {
        cara_caja(glyf, CARA_ANCHO_A, 1000);
    }
    const unsigned fin2 = (unsigned)glyf->n;
    cara_caja(glyf, 1000, CARA_ALTO_OTRO);
    const unsigned fines[GLIFOS + 1] = {0, 0, 0, fin2, (unsigned)glyf->n};
    for (int i = 0; i <= GLIFOS; i++) cara_be(loca, fines[i], 4);
    cara_be(head, 0x00010000u, 4);
    cara_be(head, 0, 4);
    cara_be(head, 0, 4);
    cara_be(head, 0x5F0F3CF5u, 4);
    cara_be(head, 0, 2);
    cara_be(head, 1000, 2);
    for (int i = 0; i < 17; i++) cara_be(head, i == 15, 2); /* indexToLocFormat: loca de 32 bits */
    cara_be(hhea, 0x00010000u, 4);
    for (int i = 0; i < 15; i++) cara_be(hhea, 0, 2);
    cara_be(hhea, GLIFOS, 2);
    static const unsigned avance[GLIFOS] = {1000, CARA_AVANCE_ESPACIO, CARA_AVANCE_A, 1000};
    for (int i = 0; i < GLIFOS; i++) cara_be(hmtx, avance[i] << 16, 4);
    cara_be(maxp, 0x00010000u, 4);
    cara_be(maxp, GLIFOS, 2);
    for (int i = 0; i < 13; i++) cara_be(maxp, 0, 2);
    cara_be(post, 0x00030000u, 4);
    for (int i = 0; i < 7; i++) cara_be(post, 0, 4);

    texto t = {0};
    cara_be(&t, 0x00010000u, 4);
    cara_be(&t, N, 2);
    cara_be(&t, 0, 4);
    cara_be(&t, 0, 2);
    unsigned pos = 12 + 16 * N;
    for (int i = 0; i < N; i++) {
        anadir(&t, nombres[i], 4);
        cara_be(&t, 0, 4);
        cara_be(&t, pos, 4);
        cara_be(&t, (unsigned)tabla[i].n, 4);
        pos += ((unsigned)tabla[i].n + 3u) & ~3u;
    }
    for (int i = 0; i < N; i++) {
        anadir(&t, tabla[i].b, tabla[i].n);
        while (t.n & 3u) cara_be(&t, 0, 1);
        free(tabla[i].b);
    }
    return t;
}

static inline texto cara_truetype(void) { return cara_con(NULL, 0); }

/* Escribe la cara en fichero, en la carpeta de trabajo. */
static inline void cara_escribir(const char *fichero) {
    texto t = cara_truetype();
    FILE *f = fopen(fichero, "wb");
    COMPROBAR(f && fwrite(t.b, 1, t.n, f) == t.n, "no se puede escribir %s", fichero);
    if (f) fclose(f);
    free(t.b);
}

/* La página en px (ancho x alto), con la carpeta de trabajo como carpeta de fuentes. */
static inline void cara_dibujar(bp_doc *d, int pagina, int ancho, int alto, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = 1;
    o.font_dir = ".";
    COMPROBAR(bp_render_page(d, pagina, ancho, alto, &o, px) == 0, "bp_render_page(página %d)", pagina + 1);
}

/* Lo pintado en una página de ancho x alto: cuántos píxeles y entre qué columnas y filas (x1 e y1, la siguiente a la
 * última; las filas se cuentan desde abajo, como los puntos de la página). */
typedef struct cara_tinta {
    int n, x0, x1, y0, y1;
} cara_tinta;
static inline cara_tinta cara_medir(const uint8_t *px, int ancho, int alto) {
    cara_tinta t = {0, ancho, 0, alto, 0};
    for (int y = 0; y < alto; y++) {
        for (int x = 0; x < ancho; x++) {
            if (px[((size_t)(alto - 1 - y) * (size_t)ancho + (size_t)x) * 4] >= 128) continue;
            t.n++;
            if (x < t.x0) t.x0 = x;
            if (x >= t.x1) t.x1 = x + 1;
            if (y < t.y0) t.y0 = y;
            if (y >= t.y1) t.y1 = y + 1;
        }
    }
    return t;
}

#endif /* KRIPTA_CARA_H */
