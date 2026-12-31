/* SPDX-License-Identifier: AGPL-3.0-only */
/* Objetos de un object stream que, ya analizados, no caben en memoria (Kripta Studios; ISO 32000-1, 7.5.7 y anexo C). Un flujo de 60 KB
 * se infla a 60 MB de «<<>>», que son 720 MB de valores: el objeto vale null, como si no estuviera, y el resto de la página sale igual
 * con cualquier número de hilos. El que cabe, aunque sea grande, se lee entero. Y la segunda vez que se dibuja da lo mismo. */
#include <sys/resource.h>
#include <zlib.h>

#include "prueba.h"

enum { LADO = 60, DESMEDIDOS = 3, PRIMERO = 20, TAMANO = 40, TOPE_MB = 2000 };

static size_t pico_mb(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#ifdef __APPLE__
    return (size_t)r.ru_maxrss >> 20;
#else
    return (size_t)r.ru_maxrss >> 10;
#endif
}

/* Un object stream con un objeto, num: un estado gráfico con /ca .5 detrás de una lista de n diccionarios vacíos. */
static void objeto(pdf *p, int num, size_t n) {
    texto t = {0};
    poner(&t, "%d 0 << /Lista [", num);
    hacer_sitio(&t, 4 * n);
    for (size_t i = 0; i < n; i++) memcpy(t.b + t.n + 4 * i, "<<>>", 4);
    t.n += 4 * n;
    poner(&t, "] /ca .5 >>");
    uLongf k = compressBound((uLong)t.n);
    uint8_t *z = (uint8_t *)malloc(k);
    if (!z || compress2(z, &k, (const Bytef *)t.b, (uLong)t.n, 1) != Z_OK) exit(2);
    pdf_flujo(p, z, k, "/Type /ObjStm /N 1 /First 5 /Filter /FlateDecode");
    free(z);
    free(t.b);
}

static void entrada(texto *x, int tipo, size_t donde) {
    const uint8_t e[7] = {(uint8_t)tipo, (uint8_t)(donde >> 24), (uint8_t)(donde >> 16), (uint8_t)(donde >> 8), (uint8_t)donde, 0, 0};
    anadir(x, e, sizeof(e));
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    texto r = {0}, c = {0};
    for (int i = 0; i <= DESMEDIDOS; i++) {
        poner(&r, " /G%d %d 0 R", i, PRIMERO + i);
        poner(&c, "q /G%d gs %d 0 10 60 re f Q ", i, 10 * i);
    }
    poner(&c, "1 0 0 rg 50 0 10 60 re f");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 60 60] /Contents 4 0 R /Resources << /ExtGState <<%s >> >> >>", r.b);
    pdf_contenido(&p, c.b);
    const int antes = p.n;
    for (int i = 0; i < DESMEDIDOS; i++) objeto(&p, PRIMERO + i, 15000000);
    objeto(&p, PRIMERO + DESMEDIDOS, 2500000);
    texto x = {0};
    const size_t xref = p.t.n;
    for (int i = 0; i < TAMANO; i++) {
        if (i >= 1 && i <= p.n) entrada(&x, 1, p.pos[i - 1]);
        else if (i == p.n + 1) entrada(&x, 1, xref);
        else if (i >= PRIMERO && i <= PRIMERO + DESMEDIDOS) entrada(&x, 2, (size_t)(antes + 1 + i - PRIMERO));
        else entrada(&x, 0, 0);
    }
    pdf_flujo(&p, x.b, x.n, "/Type /XRef /Size %d /W [1 4 2] /Root 1 0 R", (int)TAMANO);
    poner(&p.t, "startxref\n%zu\n%%%%EOF\n", xref);

    static uint8_t px[LADO * LADO * 4];
    const size_t pico = pico_mb();
    for (int k = 0; k < 5; k++) {
        bp_doc *d = pdf_abrir(&p);
        for (int vez = 0; vez < 2; vez++) {
            dibujar(d, 0, LADO, LADO, k == 4 ? 1 : 1 << k, px);
            for (int i = 0; i < DESMEDIDOS; i++) comprobar_punto(px, LADO, k, 10 * i + 5, 30, (const uint8_t[]){0, 0, 0}, 0);
            comprobar_punto(px, LADO, k, 10 * DESMEDIDOS + 5, 30, (const uint8_t[]){128, 128, 128}, 1);
            comprobar_punto(px, LADO, k, 55, 30, (const uint8_t[]){255, 0, 0}, 0);
        }
        bp_close(d);
    }
    const size_t mas = pico_mb() - pico;
    /* ASan deja lo liberado en cuarentena y TSan suma su propia memoria: ahí el pico no dice nada */
    COMPROBAR(SEGUN_SANEADOR(0, 1, 1) || mas <= TOPE_MB, "el pico de memoria crece %zu MB (tope %d)", mas, (int)TOPE_MB);
    if (getenv("VERLO")) fprintf(stderr, "el pico crece %zu MB\n", mas);
    pdf_liberar(&p);
    free(r.b);
    free(c.b);
    free(x.b);
    return resultado("objstm_desmedido");
}
