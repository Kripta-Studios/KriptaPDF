/* SPDX-License-Identifier: AGPL-3.0-only */
/* Pares de escrituras del mismo dibujo (Kripta Studios), para las pruebas: cada par son dos contenidos de página de
 * 100 x 100 que ISO 32000-1 obliga a dibujar igual. pares_correr los pone en un solo PDF, los dibuja con 1 y con 8
 * hilos y cuenta los que difieren en más de `tol` en algún canal, o que quedan en blanco. */
#ifndef KRIPTA_PARES_H
#define KRIPTA_PARES_H

#include "prueba.h"

typedef struct par {
    const char *nombre, *a, *b;
    int lado, tol;
} par;

static const char *pares_catalogo = ""; /* más entradas para el catálogo */
static const char *pares_pagina = "";   /* y para cada página */

enum { PARES_LARGO = 4 * 1024 * 1024 };

/* Objetos: 1 catálogo, 2 páginas, los `objetos` (un diccionario, o diccionario y datos) desde el 3 y luego, por página,
 * la página y su contenido. */
typedef struct par_objeto {
    const char *dic, *datos;
} par_objeto;

static pdf pares_pdf(const char *recursos, const par_objeto *objetos, int nobj, const par *p, int n) {
    const int pag = 3 + nobj;
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < 2 * n; i++) poner(&hijas, " %d 0 R", pag + 2 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R %s >>", pares_catalogo);
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 100 100] /Resources << %s >> /Kids [%s ] >>", 2 * n, recursos,
               hijas.b);
    free(hijas.b);
    for (int i = 0; i < nobj; i++) {
        if (objetos[i].datos) pdf_flujo(&o, objetos[i].datos, strlen(objetos[i].datos), "%s", objetos[i].dic);
        else pdf_objeto(&o, "<< %s >>", objetos[i].dic);
    }
    for (int i = 0; i < 2 * n; i++) {
        const char *c = i & 1 ? p[i / 2].b : p[i / 2].a;
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R %s >>", pag + 2 * i + 1, pares_pagina);
        if (strlen(c) < PARES_LARGO) {
            pdf_contenido(&o, c);
        } else { /* solo se lee en paralelo si va en Flate */
            texto z = zlib_sin_comprimir(c, strlen(c));
            pdf_flujo(&o, z.b, z.n, "/Filter /FlateDecode");
            free(z.b);
        }
    }
    pdf_acabar(&o);
    return o;
}

static void pares_correr(const char *prueba, const char *recursos, const par_objeto *objetos, int nobj, const par *p, int n) {
    pdf doc = pares_pdf(recursos, objetos, nobj, p, n);
    bp_doc *d = pdf_abrir(&doc);
    const int antes = fallos;
    for (int i = 0; i < n; i++) {
        const size_t bytes = (size_t)p[i].lado * (size_t)p[i].lado * 4u;
        uint8_t *im[4];
        for (int k = 0; k < 4; k++) { /* a y b con 1 hilo, a y b con 8 */
            im[k] = (uint8_t *)calloc(bytes, 1);
            if (!im[k]) exit(2);
            dibujar(d, 2 * i + (k & 1), p[i].lado, p[i].lado, k < 2 ? 1 : 8, im[k]);
        }
        int peor = 0, tinta = 0;
        for (size_t j = 0; j < bytes; j++) {
            int e = abs((int)im[0][j] - (int)im[1][j]);
            if (e > peor) peor = e;
            tinta += im[0][j] < 128;
        }
        COMPROBAR(peor <= p[i].tol && tinta > 0, "%s: diferencia máxima %d (se admite %d), %d componentes oscuros",
                  p[i].nombre, peor, p[i].tol, tinta);
        for (int k = 0; k < 2; k++) {
            COMPROBAR(memcmp(im[k], im[k + 2], bytes) == 0, "%s (%c): distinta con 1 y con 8 hilos", p[i].nombre, "ab"[k]);
        }
        for (int k = 0; k < 4; k++) free(im[k]);
    }
    bp_close(d);
    pdf_liberar(&doc);
    printf("%s: %s\n", prueba, fallos > antes ? "FALLA" : "ok");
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
