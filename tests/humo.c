/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de humo de KriptaPDF (Kripta Studios): abre un PDF de dos páginas generado en memoria y comprueba
 *  - página 1 (rectángulo rojo de 50 x 50 en una página de 100 x 100): centro rojo y esquina blanca;
 *  - página 2 (sombreado tipo 1 con una función PostScript tipo 4, la ruta de F1/E1/OF1): no es de un solo color;
 *  - las dos páginas salen idénticas byte a byte con 1 y con 8 hilos.
 * Sale con 0 si todo va bien. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 64 };

static size_t pdf_de_prueba(char *b, size_t cap) {
    static const char *obj[] = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R 6 0 R] /Count 2 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>",
        "<< /Length 25 >>\nstream\n1 0 0 rg 25 25 50 50 re f\nendstream",
        "<< /FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1] /Length 14 >>\nstream\n{ 2 copy mul }\nendstream",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 7 0 R"
        " /Resources << /Shading << /S1 8 0 R >> >> >>",
        "<< /Length 6 >>\nstream\n/S1 sh\nendstream",
        "<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [0 1 0 1] /Matrix [100 0 0 100 0 0] /Function 5 0 R >>",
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

int main(void) {
    char pdf[4096], err[256] = "";
    size_t n = pdf_de_prueba(pdf, sizeof(pdf));
    bp_doc *d = bp_open_memory((const uint8_t *)pdf, n, err, sizeof(err));
    if (!d) {
        fprintf(stderr, "FALLO: bp_open_memory: %s\n", err);
        return 1;
    }
    COMPROBAR(bp_page_count(d) == 2, "bp_page_count = %d, se esperaban 2", bp_page_count(d));
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4];
    for (int p = 0; p < 2; p++) {
        dibujar(d, p, 1, a);
        dibujar(d, p, 8, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "página %d distinta con 1 y con 8 hilos", p + 1);
        if (p == 0) {
            const uint8_t *c = a + ((size_t)(LADO / 2) * LADO + LADO / 2) * 4u, *e = a;
            COMPROBAR(c[0] == 255 && c[1] == 0 && c[2] == 0, "centro de la página 1 = (%d, %d, %d), se esperaba rojo", c[0], c[1], c[2]);
            COMPROBAR(e[0] == 255 && e[1] == 255 && e[2] == 255, "esquina de la página 1 = (%d, %d, %d), se esperaba blanco", e[0], e[1], e[2]);
        } else {
            int distintos = 0;
            for (size_t i = 4; i < sizeof(a); i += 4) distintos += memcmp(a + i, a, 3) != 0;
            COMPROBAR(distintos > LADO * LADO / 2, "página 2 casi de un solo color (%d píxeles distintos)", distintos);
        }
    }
    bp_close(d);
    printf("humo: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
