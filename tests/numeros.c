/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los números del contenido (Kripta Studios): el mismo literal da el mismo double lo lea el tokenizador
 * que lo lea (la ruta rápida o la lenta, que lee los últimos 64 bytes del flujo). Una página de puntos
 * `x y m x y l S` sale idéntica byte a byte con cualquier número de espacios, o un comentario de cualquier longitud,
 * al final: así el borde entre las dos rutas pasa por cada byte del contenido, también entre la `m` y la `l` de cada
 * punto, y un subcamino solo es degenerado (un punto) si sus dos puntos guardados son iguales. Los literales tienen
 * de 1 a 22 cifras, con y sin parte entera o decimal, y con signo. Y el mismo número escrito de otra forma (ceros de más
 * por delante o por detrás, un `+`) también da el mismo double. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 200, PUNTOS = 30 };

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

/* PDF de una página de 100 x 100 con el contenido c seguido de rel bytes de relleno (espacios, o un comentario). */
static pdf pdf_de(const texto *c, size_t rel, int coment) {
    texto t = {0};
    anadir(&t, c->b, c->n);
    for (size_t i = 0; i < rel; i++) anadir(&t, coment && i == 0 ? "%" : " ", 1);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>");
    pdf_contenido(&p, t.b);
    pdf_acabar(&p);
    free(t.b);
    return p;
}

static void pintar(const texto *c, size_t rel, int coment, uint8_t *px) {
    pdf p = pdf_de(c, rel, coment);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    static uint8_t ref[LADO * LADO * 4], img[LADO * LADO * 4];
    for (int ronda = 0; ronda < 2; ronda++) {
        texto c = {0};
        poner(&c, "1 0 0 1 50 50 cm 1 J 0 0 0 RG 0.4 w\n");
        for (int i = 0; i < PUNTOS; i++) {
            char x[48], y[48];
            literal(x, sizeof(x));
            literal(y, sizeof(y));
            poner(&c, "%s %s m %s %s l S\n", x, y, x, y);
        }
        pintar(&c, 0, 0, ref);
        int marcados = 0;
        for (size_t i = 0; i < sizeof(ref); i += 4) marcados += ref[i] < 255;
        COMPROBAR(marcados > PUNTOS / 2, "ronda %d: solo %d píxeles pintados", ronda, marcados);
        for (int coment = 0; coment < 2; coment++) {
            for (size_t rel = 1; rel <= c.n + 64; rel++) {
                memset(img, 0, sizeof(img));
                pintar(&c, rel, coment, img);
                COMPROBAR(memcmp(ref, img, sizeof(ref)) == 0, "ronda %d: con %zu bytes de %s al final, otra imagen",
                          ronda, rel, coment ? "comentario" : "espacios");
            }
        }
        free(c.b);
    }
    /* cada punto, con el segundo extremo escrito igual (ref) o de otra forma (img) */
    for (int ronda = 0; ronda < 200; ronda++) {
        texto c = {0}, c2 = {0};
        poner(&c, "1 0 0 1 50 50 cm 1 J 0 0 0 RG 0.4 w\n");
        anadir(&c2, c.b, c.n);
        for (int i = 0; i < PUNTOS; i++) {
            char x[48], y[48], xo[96], yo[96];
            literal(x, sizeof(x));
            literal(y, sizeof(y));
            otra_forma(xo, sizeof(xo), x);
            otra_forma(yo, sizeof(yo), y);
            poner(&c, "%s %s m %s %s l S\n", x, y, x, y);
            poner(&c2, "%s %s m %s %s l S\n", x, y, xo, yo);
        }
        pintar(&c, 0, 0, ref);
        pintar(&c2, 0, 0, img);
        COMPROBAR(memcmp(ref, img, sizeof(ref)) == 0, "formas %d: escrita de otra forma, otra imagen", ronda);
        free(c.b);
        free(c2.b);
    }
    return resultado("numeros");
}
