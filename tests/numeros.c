/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los números del contenido (Kripta Studios): el mismo literal da el mismo double lo lea el tokenizador
 * que lo lea (la ruta rápida o la lenta, que lee los últimos 64 bytes del flujo). Una página de puntos
 * `x y m x y l S` sale idéntica byte a byte con cualquier número de espacios, o un comentario de cualquier longitud,
 * al final: así el borde entre las dos rutas pasa por cada byte del contenido, también entre la `m` y la `l` de cada
 * punto, y un subcamino solo es degenerado (un punto) si sus dos puntos guardados son iguales. Los literales tienen
 * de 1 a 22 cifras, con y sin parte entera o decimal, y con signo. Y el mismo número escrito de otra forma (ceros de más
 * por delante o por detrás, un `+`) también da el mismo double. Sale con 0 si todo va bien. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kret_pdf_engine.h"

enum { LADO = 200, PUNTOS = 30, CAP = 4096 };

/* Añade a b[*n..cap) el texto con formato (si no cabe, no añade nada). */
static void pon(char *b, size_t cap, size_t *n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(b + *n, cap - *n, fmt, ap);
    va_end(ap);
    if (k > 0 && (size_t)k < cap - *n) *n += (size_t)k;
}

static uint32_t azar = 12345u;
static uint32_t siguiente(uint32_t n) {
    azar = azar * 1103515245u + 12345u;
    return (azar >> 8) % n;
}

/* Un literal entre -45 y 45 escrito de una de varias formas. */
static void literal(char *s, size_t cap) {
    unsigned e = siguiente(45), f = siguiente(100);
    const char *sg = siguiente(2) ? "-" : (siguiente(4) ? "" : "+");
    switch (siguiente(10)) {
    case 0: snprintf(s, cap, "%s%u.%03u", sg, e, siguiente(1000)); break;
    case 1: snprintf(s, cap, "%s.%02u", sg, f); break;
    case 2: snprintf(s, cap, "%s%u.", sg, e); break;
    case 3: snprintf(s, cap, "%s%u.%u", sg, e, siguiente(10)); break;
    case 4: snprintf(s, cap, "%s%u.%06u", sg, e, siguiente(1000000)); break;
    case 5: snprintf(s, cap, "%s%u.%07u%08u", sg, e, siguiente(10000000), siguiente(100000000)); break;
    case 6: snprintf(s, cap, "%s0.%09u%09u%04u", sg, siguiente(1000000000), siguiente(1000000000), f); break;
    case 7: snprintf(s, cap, "%s%u", sg, e); break;
    default: snprintf(s, cap, "%s%u.%02u", sg, e, f); break;
    }
}

/* El literal s escrito de otra forma: con `+` si no lleva signo, ceros delante y hasta 20 detrás de los decimales. */
static void otra_forma(char *o, size_t cap, const char *s) {
    const char *cifras = s + (*s == '-' || *s == '+');
    snprintf(o, cap, "%c%.*s%s%s%.*s", *s == '-' ? '-' : '+', (int)siguiente(4), "000", cifras, strchr(s, '.') ? "" : ".",
             (int)siguiente(21), "00000000000000000000");
}

/* PDF de una página de 100 x 100 con el contenido c (len bytes) seguido de rel bytes de relleno (espacios, o un
 * comentario si coment); devuelve su longitud. */
static size_t pdf_de(char *b, size_t cap, const char *c, size_t len, size_t rel, int coment) {
    size_t off[4], n = 0;
    pon(b, cap, &n, "%%PDF-1.4\n");
    off[0] = n; pon(b, cap, &n, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[1] = n; pon(b, cap, &n, "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");
    off[2] = n; pon(b, cap, &n, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>"
                                "\nendobj\n");
    off[3] = n; pon(b, cap, &n, "4 0 obj\n<< /Length %zu >>\nstream\n", len + rel);
    if (n + len + rel + 512 > cap) return 0;
    memcpy(b + n, c, len);
    n += len;
    memset(b + n, ' ', rel);
    if (coment && rel > 0) b[n] = '%';
    n += rel;
    pon(b, cap, &n, "\nendstream\nendobj\n");
    size_t xref = n;
    pon(b, cap, &n, "xref\n0 5\n0000000000 65535 f \n");
    for (int i = 0; i < 4; i++) pon(b, cap, &n, "%010zu 00000 n \n", off[i]);
    pon(b, cap, &n, "trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xref);
    return n;
}

static int fallos = 0;
#define COMPROBAR(c, ...) do { if (!(c)) { fprintf(stderr, "FALLO: " __VA_ARGS__); fputc('\n', stderr); fallos++; } } while (0)

static int dibujar(const char *pdf, size_t n, uint8_t *px) {
    char err[256] = "";
    bp_doc *d = bp_open_memory((const uint8_t *)pdf, n, err, sizeof(err));
    if (!d) return -1;
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = 1;
    int rc = bp_render_page(d, 0, LADO, LADO, &o, px);
    bp_close(d);
    return rc;
}

int main(void) {
    static char c[CAP], pdf[2 * CAP];
    static uint8_t ref[LADO * LADO * 4], img[LADO * LADO * 4];
    for (int ronda = 0; ronda < 2; ronda++) {
        size_t len = 0;
        pon(c, sizeof(c), &len, "1 0 0 1 50 50 cm 1 J 0 0 0 RG 0.4 w\n");
        for (int i = 0; i < PUNTOS; i++) {
            char x[48], y[48];
            literal(x, sizeof(x));
            literal(y, sizeof(y));
            pon(c, sizeof(c), &len, "%s %s m %s %s l S\n", x, y, x, y);
        }
        size_t n = pdf_de(pdf, sizeof(pdf), c, len, 0, 0);
        COMPROBAR(n > 0 && dibujar(pdf, n, ref) == 0, "ronda %d: no se pinta", ronda);
        int marcados = 0;
        for (size_t i = 0; i < sizeof(ref); i += 4) marcados += ref[i] < 255;
        COMPROBAR(marcados > PUNTOS / 2, "ronda %d: solo %d píxeles pintados", ronda, marcados);
        for (int coment = 0; coment < 2; coment++) {
            for (size_t rel = 1; rel <= len + 64; rel++) {
                n = pdf_de(pdf, sizeof(pdf), c, len, rel, coment);
                memset(img, 0, sizeof(img));
                COMPROBAR(n > 0 && dibujar(pdf, n, img) == 0, "ronda %d: no se pinta con %zu de relleno", ronda, rel);
                COMPROBAR(memcmp(ref, img, sizeof(ref)) == 0, "ronda %d: con %zu bytes de %s al final, otra imagen",
                          ronda, rel, coment ? "comentario" : "espacios");
            }
        }
    }
    /* cada punto, con el segundo extremo escrito igual (ref) o de otra forma (img) */
    for (int ronda = 0; ronda < 200; ronda++) {
        static char c2[CAP];
        size_t len = 0, len2 = 0;
        pon(c, sizeof(c), &len, "1 0 0 1 50 50 cm 1 J 0 0 0 RG 0.4 w\n");
        memcpy(c2, c, len2 = len);
        for (int i = 0; i < PUNTOS; i++) {
            char x[48], y[48], xo[96], yo[96];
            literal(x, sizeof(x));
            literal(y, sizeof(y));
            otra_forma(xo, sizeof(xo), x);
            otra_forma(yo, sizeof(yo), y);
            pon(c, sizeof(c), &len, "%s %s m %s %s l S\n", x, y, x, y);
            pon(c2, sizeof(c2), &len2, "%s %s m %s %s l S\n", x, y, xo, yo);
        }
        size_t n = pdf_de(pdf, sizeof(pdf), c, len, 0, 0);
        COMPROBAR(n > 0 && dibujar(pdf, n, ref) == 0, "formas %d: no se pinta", ronda);
        n = pdf_de(pdf, sizeof(pdf), c2, len2, 0, 0);
        COMPROBAR(n > 0 && dibujar(pdf, n, img) == 0, "formas %d: no se pinta escrita de otra forma", ronda);
        COMPROBAR(memcmp(ref, img, sizeof(ref)) == 0, "formas %d: escrita de otra forma, otra imagen", ronda);
    }
    printf("numeros: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
