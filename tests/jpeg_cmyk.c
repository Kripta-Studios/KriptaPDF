/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los JPEG de cuatro componentes (Kripta Studios; ISO 32000-1, 7.4.8 y 8.9.5.2). Cada página de 100 x 100
 * es una imagen /DeviceCMYK /DCTDecode de 16 x 16 de un solo color, en una de las formas en que llegan a un PDF:
 * con el APP14 de Adobe en YCCK (transformación 2) o CMYK (transformación 0), o sin él; con los valores invertidos
 * (convención de Adobe) y /Decode [1 0 1 0 1 0 1 0], o tal cual y sin /Decode. El decodificador da los valores tal
 * cual (YCCK pasado a CMYK) y el /Decode del diccionario es el único que invierte, como en MuPDF, PDFium y Poppler:
 * todas salen del mismo color salvo la invertida sin /Decode, que sale invertida. El color esperado es el CMYK
 * pasado a RGB como lo hace el motor ((1 - c)(1 - k), ...); los JPEG se escribieron con el codificador de
 * conforme.py de PDF Arena. Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 100 };

typedef struct caso {
    const char *nombre;
    const char *decode; /* NULL: sin /Decode */
    uint8_t rgb[3];
    const char *hex;    /* el JPEG */
} caso;

static const caso casos[] = {
    /* YCCK (APP14 2) invertido, con /Decode [1 0 ...] (como los mete Acrobat) */
    {"ycck_inv_decode", "/Decode [1 0 1 0 1 0 1 0]", {181, 93, 207},
     "ffd8ffee000e41646f626500640000000002ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c39"
     "33383740485c4e404457453738506d51575f626768673e4d71797064785c656763ffc000140800100010040111000211000311000411"
     "00ffc40014100100000000000000000000000000000000ffc40017000101010100000000000000000000000000050604ffda000e0401"
     "00020003000400003f00e4474b6c0000001fffd9"},
    /* YCCK sin invertir y sin /Decode */
    {"ycck_crudo", NULL, {181, 93, 207},
     "ffd8ffee000e41646f626500640000000002ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c39"
     "33383740485c4e404457453738506d51575f626768673e4d71797064785c656763ffc000140800100010040111000211000311000411"
     "00ffc40014100100000000000000000000000000000000ffc40017000101010100000000000000000000000000050604ffda000e0401"
     "00020003000400003f00eb5854638000001fffd9"},
    /* YCCK con solo K invertido y /Decode que invierte solo K */
    {"ycck_decode_k", "/Decode [0 1 0 1 0 1 1 0]", {181, 93, 207},
     "ffd8ffee000e41646f626500640000000002ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c39"
     "33383740485c4e404457453738506d51575f626768673e4d71797064785c656763ffc000140800100010040111000211000311000411"
     "00ffc40014100100000000000000000000000000000000ffc40017000101010100000000000000000000000000050604ffda000e0401"
     "00020003000400003f00eb58546c0000001fffd9"},
    /* CMYK (APP14 0) sin invertir */
    {"cmyk0_crudo", NULL, {181, 93, 207},
     "ffd8ffee000e41646f626500640000000000ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c39"
     "33383740485c4e404457453738506d51575f626768673e4d71797064785c656763ffc000140800100010040111000211000311000411"
     "00ffc40014100100000000000000000000000000000000ffc400160001010100000000000000000000000000000604ffda000e040100"
     "020003000400003f00986b44a38000001fffd9"},
    /* CMYK (APP14 0) invertido, con /Decode */
    {"cmyk0_inv_decode", "/Decode [1 0 1 0 1 0 1 0]", {181, 93, 207},
     "ffd8ffee000e41646f626500640000000000ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c39"
     "33383740485c4e404457453738506d51575f626768673e4d71797064785c656763ffc000140800100010040111000211000311000411"
     "00ffc40014100100000000000000000000000000000000ffc400160001010100000000000000000000000000000604ffda000e040100"
     "020003000400003f00a6635b2c0000001fffd9"},
    /* CMYK sin APP14 */
    {"sin_app14_crudo", NULL, {181, 93, 207},
     "ffd8ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c3933383740485c4e404457453738506d51"
     "575f626768673e4d71797064785c656763ffc00014080010001004011100021100031100041100ffc400141001000000000000000000"
     "00000000000000ffc400160001010100000000000000000000000000000604ffda000e040100020003000400003f00986b44a3800000"
     "1fffd9"},
    /* CMYK sin APP14 invertido y sin /Decode: sale invertido, como en todos los lectores */
    {"sin_app14_inv_sin_decode", NULL, {6, 18, 2},
     "ffd8ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c3933383740485c4e404457453738506d51"
     "575f626768673e4d71797064785c656763ffc00014080010001004011100021100031100041100ffc400141001000000000000000000"
     "00000000000000ffc400160001010100000000000000000000000000000604ffda000e040100020003000400003f00a6635b2c000000"
     "1fffd9"},
};
enum { NPAG = sizeof(casos) / sizeof(casos[0]) };

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

typedef struct buf {
    uint8_t *b;
    size_t n, cap;
} buf;

static void poner(buf *o, const void *d, size_t n) {
    if (o->n + n > o->cap) {
        o->cap = 2 * (o->n + n);
        o->b = (uint8_t *)realloc(o->b, o->cap);
        if (!o->b) exit(2);
    }
    memcpy(o->b + o->n, d, n);
    o->n += n;
}

static void ponerf(buf *o, const char *fmt, ...) {
    char t[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(t, sizeof(t), fmt, ap);
    va_end(ap);
    if (n > 0) poner(o, t, (size_t)n < sizeof(t) ? (size_t)n : sizeof(t) - 1);
}

static size_t de_hex(const char *h, uint8_t *out, size_t cap) {
    size_t n = 0;
    for (; h[0] && h[1] && n < cap; h += 2) {
        unsigned v;
        if (sscanf(h, "%2x", &v) != 1) break;
        out[n++] = (uint8_t)v;
    }
    return n;
}

/* Objetos: 1 catálogo, 2 páginas, y por página i: 3 + 3i la página, 4 + 3i el contenido, 5 + 3i la imagen. */
static buf pdf_de_prueba(void) {
    buf o = {0};
    size_t off[2 + 3 * NPAG];
    int k = 0;
    ponerf(&o, "%%PDF-1.4\n");
    off[k++] = o.n;
    ponerf(&o, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[k++] = o.n;
    ponerf(&o, "2 0 obj\n<< /Type /Pages /Count %d /Kids [", NPAG);
    for (int i = 0; i < NPAG; i++) ponerf(&o, " %d 0 R", 3 + 3 * i);
    ponerf(&o, " ] >>\nendobj\n");
    const char *cont = "q 100 0 0 100 0 0 cm /I Do Q";
    for (int i = 0; i < NPAG; i++) {
        off[k++] = o.n;
        ponerf(&o, "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /I %d 0 R"
                   " >> >> /Contents %d 0 R >>\nendobj\n", 3 + 3 * i, 5 + 3 * i, 4 + 3 * i);
        off[k++] = o.n;
        ponerf(&o, "%d 0 obj\n<< /Length %zu >>\nstream\n%s\nendstream\nendobj\n", 4 + 3 * i, strlen(cont), cont);
        uint8_t jpg[512];
        size_t nj = de_hex(casos[i].hex, jpg, sizeof(jpg));
        off[k++] = o.n;
        ponerf(&o, "%d 0 obj\n<< /Type /XObject /Subtype /Image /Width 16 /Height 16 /BitsPerComponent 8 /ColorSpace"
                   " /DeviceCMYK /Filter /DCTDecode %s /Length %zu >>\nstream\n",
               5 + 3 * i, casos[i].decode ? casos[i].decode : "", nj);
        poner(&o, jpg, nj);
        ponerf(&o, "\nendstream\nendobj\n");
    }
    size_t xref = o.n;
    ponerf(&o, "xref\n0 %d\n0000000000 65535 f \n", k + 1);
    for (int i = 0; i < k; i++) ponerf(&o, "%010zu 00000 n \n", off[i]);
    ponerf(&o, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", k + 1, xref);
    return o;
}

static void dibujar(bp_doc *d, int pagina, int hilos, uint8_t *px) {
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    COMPROBAR(bp_render_page(d, pagina, LADO, LADO, &o, px) == 0, "bp_render_page(página %d, %d hilos)", pagina + 1, hilos);
}

int main(void) {
    buf pdf = pdf_de_prueba();
    char err[256] = "";
    bp_doc *d = bp_open_memory(pdf.b, pdf.n, err, sizeof(err));
    if (!d) {
        fprintf(stderr, "FALLO: bp_open_memory: %s\n", err);
        return 1;
    }
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar(d, p, 1, a);
        dibujar(d, p, 8, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "%s: distinta con 1 y con 8 hilos", casos[p].nombre);
        const uint8_t *c = a + ((size_t)(LADO / 2) * LADO + LADO / 2) * 4u;
        int ok = 1;
        for (int j = 0; j < 3; j++) ok &= abs((int)c[j] - (int)casos[p].rgb[j]) <= 3;
        COMPROBAR(ok, "%s: (%d, %d, %d), se esperaba (%d, %d, %d)", casos[p].nombre, c[0], c[1], c[2], casos[p].rgb[0],
                  casos[p].rgb[1], casos[p].rgb[2]);
    }
    bp_close(d);
    free(pdf.b);
    printf("jpeg_cmyk: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
