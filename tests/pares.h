/* SPDX-License-Identifier: AGPL-3.0-only */
/* Pares de escrituras del mismo dibujo (Kripta Studios), para las pruebas: cada par son dos contenidos de página de
 * 100 x 100 que ISO 32000-1 obliga a dibujar igual. pares_correr los pone en un solo PDF, los dibuja con 1 y con 8
 * hilos y cuenta los que difieren en más de `tol` en algún canal, o que quedan en blanco. */
#ifndef KRIPTA_PARES_H
#define KRIPTA_PARES_H

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

typedef struct par {
    const char *nombre, *a, *b;
    int lado, tol;
} par;

typedef struct pares_buf {
    char *b;
    size_t n, cap;
} pares_buf;

static void pares_poner(pares_buf *o, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) exit(2);
    if (o->n + (size_t)n + 1 > o->cap) {
        o->cap = 2 * (o->n + (size_t)n + 1);
        o->b = (char *)realloc(o->b, o->cap);
        if (!o->b) exit(2);
    }
    va_start(ap, fmt);
    vsnprintf(o->b + o->n, o->cap - o->n, fmt, ap);
    va_end(ap);
    o->n += (size_t)n;
}

/* Un flujo: el diccionario (sin /Length) y los datos. */
static void pares_flujo(pares_buf *o, int num, const char *dic, const char *datos) {
    pares_poner(o, "%d 0 obj\n<< %s /Length %zu >>\nstream\n%s\nendstream\nendobj\n", num, dic, strlen(datos), datos);
}

/* Objetos: 1 catálogo, 2 páginas, los `objetos` (un diccionario, o diccionario y datos) desde el 3 y luego, por página,
 * la página y su contenido. */
typedef struct par_objeto {
    const char *dic, *datos;
} par_objeto;

static pares_buf pares_pdf(const char *recursos, const par_objeto *objetos, int nobj, const par *p, int n) {
    pares_buf o = {0};
    const int pag = 3 + nobj, total = pag + 4 * n;
    size_t *off = (size_t *)calloc((size_t)total, sizeof(size_t));
    if (!off) exit(2);
    pares_poner(&o, "%%PDF-1.7\n");
    off[1] = o.n;
    pares_poner(&o, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[2] = o.n;
    pares_poner(&o, "2 0 obj\n<< /Type /Pages /Count %d /MediaBox [0 0 100 100] /Resources << %s >> /Kids [", 2 * n, recursos);
    for (int i = 0; i < 2 * n; i++) pares_poner(&o, " %d 0 R", pag + 2 * i);
    pares_poner(&o, " ] >>\nendobj\n");
    for (int i = 0; i < nobj; i++) {
        off[3 + i] = o.n;
        if (objetos[i].datos) pares_flujo(&o, 3 + i, objetos[i].dic, objetos[i].datos);
        else pares_poner(&o, "%d 0 obj\n<< %s >>\nendobj\n", 3 + i, objetos[i].dic);
    }
    for (int i = 0; i < 2 * n; i++) {
        off[pag + 2 * i] = o.n;
        pares_poner(&o, "%d 0 obj\n<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>\nendobj\n", pag + 2 * i, pag + 2 * i + 1);
        off[pag + 2 * i + 1] = o.n;
        pares_flujo(&o, pag + 2 * i + 1, "", i & 1 ? p[i / 2].b : p[i / 2].a);
    }
    const size_t xref = o.n;
    pares_poner(&o, "xref\n0 %d\n0000000000 65535 f \n", total);
    for (int i = 1; i < total; i++) pares_poner(&o, "%010zu 00000 n \n", off[i]);
    pares_poner(&o, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", total, xref);
    free(off);
    return o;
}

/* Número de fallos. */
static int pares_correr(const char *prueba, const char *recursos, const par_objeto *objetos, int nobj, const par *p, int n) {
    pares_buf pdf = pares_pdf(recursos, objetos, nobj, p, n);
    char err[256] = "";
    bp_doc *d = bp_open_memory((const uint8_t *)pdf.b, pdf.n, err, sizeof(err));
    if (!d) {
        fprintf(stderr, "FALLO: bp_open_memory: %s\n", err);
        return 1;
    }
    int fallos = 0;
    for (int i = 0; i < n; i++) {
        const size_t bytes = (size_t)p[i].lado * (size_t)p[i].lado * 4u;
        uint8_t *im[4];
        bool bien = true;
        for (int k = 0; k < 4; k++) { /* a y b con 1 hilo, a y b con 8 */
            bp_render_opts op;
            memset(&op, 0, sizeof(op));
            op.num_threads = k < 2 ? 1 : 8;
            im[k] = (uint8_t *)calloc(bytes, 1);
            if (!im[k]) exit(2);
            if (bp_render_page(d, 2 * i + (k & 1), p[i].lado, p[i].lado, &op, im[k]) != 0) bien = false;
        }
        int peor = 0, tinta = 0;
        for (size_t j = 0; j < bytes; j++) {
            int e = abs((int)im[0][j] - (int)im[1][j]);
            if (e > peor) peor = e;
            tinta += im[0][j] < 128;
        }
        if (!bien || peor > p[i].tol || tinta == 0) {
            fprintf(stderr, "FALLO: %s: diferencia máxima %d (se admite %d), %d componentes oscuros\n", p[i].nombre, peor,
                    p[i].tol, tinta);
            fallos++;
        }
        for (int k = 0; k < 2; k++) {
            if (memcmp(im[k], im[k + 2], bytes) == 0) continue;
            fprintf(stderr, "FALLO: %s (%c): distinta con 1 y con 8 hilos\n", p[i].nombre, "ab"[k]);
            fallos++;
        }
        for (int k = 0; k < 4; k++) free(im[k]);
    }
    bp_close(d);
    free(pdf.b);
    printf("%s: %s\n", prueba, fallos ? "FALLA" : "ok");
    return fallos;
}

/* c con `medio` 200.000 veces por delante: varios MiB, que se leen en paralelo. */
static inline char *pares_largo(const char *medio, const char *c) {
    const size_t rep = 200000, m = strlen(medio), n = strlen(c);
    char *s = (char *)malloc(rep * m + n + 1);
    if (!s) exit(2);
    for (size_t i = 0; i < rep; i++) memcpy(s + i * m, medio, m);
    memcpy(s + rep * m, c, n + 1);
    return s;
}

#endif /* KRIPTA_PARES_H */
