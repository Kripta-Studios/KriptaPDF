/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las cadenas modulares de E1 (Kripta Studios): un sombreado tipo 1 cuya función tipo 4 hace muchas rondas
 * (x, y) -> (y, (x + y^2 + k) mod p) sale idéntico byte a byte con 1 hilo (siempre en la CPU) y con 8 hilos (donde
 * hay Metal, la GPU hace parte de las rondas: la primera pasada la arranca y la segunda ya la encuentra lista), con un
 * módulo del núcleo en float (4093) y otro del núcleo entero (20011). Sale con 0 si todo va bien. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 512, RONDAS = 40000 };

/* Añade a b[*n..cap) el texto con formato (si no cabe, no añade nada). */
static void pon(char *b, size_t cap, size_t *n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(b + *n, cap - *n, fmt, ap);
    va_end(ap);
    if (k > 0 && (size_t)k < cap - *n) *n += (size_t)k;
}

/* PDF de una página de LADO x LADO puntos con el sombreado de módulo p; NULL sin memoria. */
static char *pdf_de_prueba(int p, size_t *len) {
    size_t capf = (size_t)RONDAS * 48 + 256, cap = capf + 4096, n = 0, nf = 0;
    char *f = (char *)malloc(capf), *b = (char *)malloc(cap);
    if (!f || !b) { free(f); free(b); return NULL; }
    pon(f, capf, &nf, "{ cvi exch cvi exch ");
    uint32_t s = 12345u;
    for (int i = 0; i < RONDAS; i++) {
        s = s * 1103515245u + 12345u;
        pon(f, capf, &nf, "dup dup mul %u add 3 -1 roll add %d mod ", (s >> 8) % (uint32_t)p, p);
    }
    pon(f, capf, &nf, "exch %d div exch %d div 1 2 index sub }", p - 1, p - 1);
    size_t off[6];
    pon(b, cap, &n, "%%PDF-1.4\n");
    off[0] = n; pon(b, cap, &n, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[1] = n; pon(b, cap, &n, "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");
    off[2] = n; pon(b, cap, &n, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                                " /Resources << /Shading << /S1 5 0 R >> >> >>\nendobj\n", LADO, LADO);
    off[3] = n; pon(b, cap, &n, "4 0 obj\n<< /Length 6 >>\nstream\n/S1 sh\nendstream\nendobj\n");
    off[4] = n; pon(b, cap, &n, "5 0 obj\n<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [0 %d 0 %d]"
                                " /Function 6 0 R >>\nendobj\n", LADO, LADO);
    off[5] = n; pon(b, cap, &n, "6 0 obj\n<< /FunctionType 4 /Domain [0 %d 0 %d] /Range [0 1 0 1 0 1]"
                                " /Length %zu >>\nstream\n", LADO, LADO, nf);
    memcpy(b + n, f, nf); n += nf;
    pon(b, cap, &n, "\nendstream\nendobj\n");
    size_t xref = n;
    pon(b, cap, &n, "xref\n0 7\n0000000000 65535 f \n");
    for (int i = 0; i < 6; i++) pon(b, cap, &n, "%010zu 00000 n \n", off[i]);
    pon(b, cap, &n, "trailer\n<< /Size 7 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xref);
    free(f);
    *len = n;
    return b;
}

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

int main(void) {
    static const int modulos[2] = {4093, 20011};
    size_t tam = (size_t)LADO * LADO * 4;
    uint8_t *a = (uint8_t *)malloc(tam), *b = (uint8_t *)malloc(tam);
    if (!a || !b) return 1;
    for (int m = 0; m < 2; m++) {
        size_t len = 0;
        char *pdf = pdf_de_prueba(modulos[m], &len);
        char err[256] = "";
        bp_doc *d = pdf ? bp_open_memory((const uint8_t *)pdf, len, err, sizeof(err)) : NULL;
        COMPROBAR(d != NULL, "bp_open_memory (módulo %d): %s", modulos[m], err);
        if (!d) { free(pdf); continue; }
        bp_render_opts o;
        memset(&o, 0, sizeof(o));
        o.num_threads = 1;
        COMPROBAR(bp_render_page(d, 0, LADO, LADO, &o, a) == 0, "bp_render_page (módulo %d, 1 hilo)", modulos[m]);
        int distintos = 0;
        for (size_t i = 4; i < tam; i += 4) distintos += memcmp(a + i, a, 3) != 0;
        COMPROBAR(distintos > LADO * LADO / 2, "módulo %d: casi de un solo color", modulos[m]);
        for (int pasada = 0; pasada < 2; pasada++) {
            o.num_threads = 8;
            memset(b, 0, tam);
            COMPROBAR(bp_render_page(d, 0, LADO, LADO, &o, b) == 0, "bp_render_page (módulo %d, 8 hilos)", modulos[m]);
            COMPROBAR(memcmp(a, b, tam) == 0, "módulo %d: distinto con 1 y con 8 hilos (pasada %d)", modulos[m], pasada + 1);
        }
        bp_close(d);
        free(pdf);
    }
    free(a);
    free(b);
    printf("cadenas: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
