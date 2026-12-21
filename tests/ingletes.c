/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los ingletes de los trazos translúcidos (Kripta Studios): uves muy agudas con un límite de inglete
 * grande, hacia los cuatro lados y junto a los bordes, en dos páginas que solo cambian en el CA del trazo (0,5 en
 * la 1, que une la cobertura en un búfer por trazo; 1 en la 2, que pinta directamente). Las dos deben pintar los
 * mismos píxeles: la punta entera de cada inglete y nada fuera de ella. Cada página sale idéntica byte a byte con 1
 * y con 8 hilos. Sale con 0 si todo va bien. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 200 };

static const char contenido[] =
    "/T gs 1000 M 3 w\n"
    "46 30 m 50 42 l 54 30 l S 46 70 m 50 58 l 54 70 l S\n"
    "30 46 m 42 50 l 30 54 l S 70 46 m 58 50 l 70 54 l S\n"
    "4.6 60 m 5 72 l 5.4 60 l S 94.6 40 m 95 28 l 95.4 40 l S\n"
    "40 4.6 m 28 5 l 40 5.4 l S 60 94.6 m 72 95 l 60 95.4 l h S\n"
    "1 J 2 w 20 80 m 32 80.3 l 20 80.6 l S\n"
    "0.0001 0 0 0.0001 0 0 cm 20000 w 178346 8306 m 179141 8044 l 178346 8044 l h S\n";

static size_t pdf_de_prueba(char *b, size_t cap) {
    char flujo[1024];
    snprintf(flujo, sizeof(flujo), "<< /Length %zu >>\nstream\n%s\nendstream", strlen(contenido), contenido);
    const char *obj[] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R 5 0 R] /Count 2 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R"
        " /Resources << /ExtGState << /T << /CA 0.5 >> >> >> >>",
        flujo,
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R"
        " /Resources << /ExtGState << /T << /CA 1 >> >> >> >>",
    };
    enum { N = sizeof(obj) / sizeof(obj[0]) };
    size_t off[N], n = (size_t)snprintf(b, cap, "%%PDF-1.4\n");
    for (int i = 0; i < N; i++) {
        off[i] = n;
        n += (size_t)snprintf(b + n, cap - n, "%d 0 obj\n%s\nendobj\n", i + 1, obj[i]);
    }
    size_t xref = n;
    n += (size_t)snprintf(b + n, cap - n, "xref\n0 %d\n0000000000 65535 f \n", N + 1);
    for (int i = 0; i < N; i++) n += (size_t)snprintf(b + n, cap - n, "%010zu 00000 n \n", off[i]);
    n += (size_t)snprintf(b + n, cap - n, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", N + 1, xref);
    return n;
}

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

static void dibujar(bp_doc *d, int pagina, int hilos, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    COMPROBAR(bp_render_page(d, pagina, LADO, LADO, &o, px) == 0, "bp_render_page(página %d, %d hilos)", pagina + 1, hilos);
}

/* Cuánto oscurece el píxel i respecto del blanco (el máximo de los tres canales). */
static int tinta(const uint8_t *px, size_t i) {
    int t = 0;
    for (int c = 0; c < 3; c++) {
        int v = 255 - px[i * 4 + (size_t)c];
        if (v > t) t = v;
    }
    return t;
}

int main(void) {
    char pdf[4096], err[256] = "";
    size_t n = pdf_de_prueba(pdf, sizeof(pdf));
    bp_doc *d = bp_open_memory((const uint8_t *)pdf, n, err, sizeof(err));
    if (!d) {
        fprintf(stderr, "FALLO: bp_open_memory: %s\n", err);
        return 1;
    }
    static uint8_t tr[LADO * LADO * 4], op[LADO * LADO * 4], otra[LADO * LADO * 4];
    dibujar(d, 0, 1, tr);
    dibujar(d, 0, 8, otra);
    COMPROBAR(memcmp(tr, otra, sizeof(tr)) == 0, "página 1 distinta con 1 y con 8 hilos");
    dibujar(d, 1, 1, op);
    dibujar(d, 1, 8, otra);
    COMPROBAR(memcmp(op, otra, sizeof(op)) == 0, "página 2 distinta con 1 y con 8 hilos");
    /* Lo que el opaco oscurece de verdad lo cubre también el translúcido, y este no pinta donde el opaco no. */
    int falta = 0, sobra = 0;
    for (size_t i = 0; i < (size_t)LADO * LADO; i++) {
        falta += tinta(op, i) > 2 && tinta(tr, i) == 0;
        sobra += tinta(tr, i) > 0 && tinta(op, i) == 0;
    }
    COMPROBAR(falta == 0 && sobra == 0, "el trazo translúcido deja sin pintar %d píxeles del opaco y pinta %d fuera", falta, sobra);
    bp_close(d);
    printf("ingletes: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
