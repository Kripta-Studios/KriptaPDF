/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las matrices con contenidos largos (Kripta Studios). Desde 4 MiB comprimidos y con cuatro hilos el contenido lo ejecuta otro
 * intérprete, y desde 16 MiB otros hilos adelantan además sus rótulos: la matriz que deja cada `cm`, `Td`, `TJ` o cadena tiene que ser,
 * bit a bit, la de un solo hilo.
 * Para que un bit se vea, cada figura se va a unos 1e14 píxeles y vuelve: ahí el último bit vale centésimas de píxel, y dos cuentas que
 * redondeen distinto dejan la figura en otro sitio. Con las cuentas de cada intérprete por su lado fallaba con GCC en arm64. */
#include "prueba.h"
#include <math.h>
#include <zlib.h>

enum { LADO = 300, PX = LADO * LADO * 4, FIGURAS = 330, CLASES = 11 };
static const double PI = 3.14159265358979323846;

static double azar(uint64_t *s) {
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    return (double)(*s >> 11) * 0x1p-53;
}
static double entre(uint64_t *s, double a, double b) { return a + (b - a) * azar(s); }

typedef struct matriz { double a, b, c, d; } matriz;

/* Un giro y una escala, con las cifras con que se escriben. */
static matriz giro(uint64_t *s) {
    const double t = entre(s, 0.0, 2.0 * PI), e = entre(s, 0.6, 1.4) * 1e4;
    const double c = round(e * cos(t)) / 1e4, n = round(e * sin(t)) / 1e4;
    return (matriz){c, n, -n, c};
}

/* Una figura de la clase k. Las de texto lejano van en una escala de un millón: la pluma no puede avanzar más de 1e9. */
static void figura(texto *t, uint64_t *s, int k) {
    const matriz m = giro(s);
    const double lejos = entre(s, 3e13, 3e14), e = azar(s) < 0.5 ? lejos : -lejos, f = entre(s, -3e14, 3e14);
    const double px = entre(s, 20.0, LADO - 20.0), py = entre(s, 20.0, LADO - 20.0), det = m.a * m.d - m.b * m.c;
    const double x = ((px - e) * m.d - (py - f) * m.c) / det, y = ((py - f) * m.a - (px - e) * m.b) / det; /* (e, f) + (x, y) * m = (px, py) */
    const double g = entre(s, 1e8, 9e8), dx = px * 1e-6 - g * m.a, dy = py * 1e-6 - g * m.b;
    const double mil = entre(s, 1e14, 3e15), atras = mil / 1000.0 * 14.0;
    char va[160], alli[160];
    snprintf(va, sizeof(va), "%.4f %.4f %.4f %.4f %.3f %.3f", m.a, m.b, m.c, m.d, e, f);
    snprintf(alli, sizeof(alli), "%.4f %.4f %.4f %.4f %.10f %.10f", m.a, m.b, m.c, m.d, dx, dy);
    poner(t, "0.%d 0.%d 0.%d rg 0.%d 0 0.%d RG\n", (int)entre(s, 0, 9), (int)entre(s, 0, 9), (int)entre(s, 0, 9), (int)entre(s, 0, 9), (int)entre(s, 0, 9));
    switch (k) {
    case 0: poner(t, "q %s cm 1.1 0 0.1 0.9 %.3f %.3f cm 0 0 9 7 re f Q\n", va, x, y); break;
    case 1: poner(t, "%s cm 1 0 0 1 %.3f %.3f cm 0 0 9 7 re f Q q\n", va, x, y); break; /* en el nivel de fuera */
    case 2: poner(t, "q 1 J 3 w %s cm q 1 0 0 1 %.3f %.3f cm 0 0 m 0 0 l S Q q 1 0 0 1 %.3f %.3f cm 0 0 m 0 0 l S Q Q\n", va, x, y, x + 9.0, y); break;
    case 3: poner(t, "q 1.5 w %s cm 1 0.2 0 1 %.3f %.3f cm 0 0 m 12 5 l 8 -9 l S Q\n", va, x, y); break;
    case 4: poner(t, "q %s cm 11 0 0 9 %.3f %.3f cm /I Do Q\n", va, x, y); break;
    case 5: poner(t, "q %s cm 1 0 0 1 %.3f %.3f cm /X Do Q\n", va, x, y); break;
    case 6: poner(t, "BT /F 14 Tf %s Tm %.3f %.3f Td (Hola) Tj ET\n", va, x, y); break;
    case 7: poner(t, "BT /F 14 Tf %.4f %.4f %.4f %.4f %.3f %.3f Tm [%.1f (Kr)] TJ ET\n", m.a, m.b, m.c, m.d, px + atras * m.a, py + atras * m.b, mil); break;
    case 8: poner(t, "BT /F 14 Tf %.3f TL %.4f %.4f %.4f %.4f %.3f %.3f Tm T* (es) Tj ET\n", lejos, m.a, m.b, m.c, m.d, px + lejos * m.c, py + lejos * m.d); break;
    case 9: poner(t, "q 1000000 0 0 1000000 0 0 cm %.6f Tc BT /F .000014 Tf %s Tm (o) Tj 0 Tc (Ax) Tj ET Q\n", g, alli); break;
    case 10: poner(t, "q 1000000 0 0 1000000 0 0 cm %.6f Tc BT /F .000014 Tf %s Tm (o) Tj ET (Ax) Tj Q\n", g, alli); break;
    }
}

/* La página, con las figuras repartidas entre comentarios hasta unos total bytes. clase: -1, todas. */
static pdf hacer(int clase, size_t total) {
    texto t = {0};
    uint64_t s = 0x9E3779B97F4A7C15u;
    unsigned ruido = 1;
    poner(&t, "q\n");
    for (int i = 0; i < FIGURAS; i++) {
        figura(&t, &s, clase < 0 ? i % CLASES : clase);
        hacer_sitio(&t, total / FIGURAS + 1);
        for (size_t j = 0; j < total / FIGURAS; j++) {
            ruido = ruido * 1103515245u + 12345u;
            t.b[t.n++] = j % 1000 == 0 ? '%' : j % 1000 == 999 || j + 1 == total / FIGURAS ? '\n' : (char)(33 + (ruido >> 16) % 94);
        }
    }
    poner(&t, "Q\n");
    uLong n = compressBound((uLong)t.n);
    Bytef *z = (Bytef *)malloc(n);
    if (!z || compress2(z, &n, (const Bytef *)t.b, (uLong)t.n, 1) != Z_OK) exit(2);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Font << /F 5 0 R >>"
                   " /XObject << /I 6 0 R /X 7 0 R >> >> >>", LADO, LADO);
    pdf_flujo(&p, z, n, "/Filter /FlateDecode");
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_flujo(&p, "\20\200\360\60\220\20\377\100\1", 9, "/Type /XObject /Subtype /Image /Width 3 /Height 3 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    const char *const x = "0 0 9 7 re f .4 w 1 1 7 5 re S";
    pdf_flujo(&p, x, strlen(x), "/Type /XObject /Subtype /Form /BBox [-1 -1 20 20]");
    pdf_acabar(&p);
    free(z);
    free(t.b);
    return p;
}

static void probar(int clase, size_t total) {
    static const int hilos[] = {2, 4, 8};
    uint8_t *uno = (uint8_t *)malloc(PX), *px = (uint8_t *)malloc(PX);
    if (!uno || !px) exit(2);
    pdf p = hacer(clase, total);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, uno);
    int tinta = 0;
    for (int i = 0; i < PX; i += 4) tinta += uno[i] != 255 || uno[i + 1] != 255 || uno[i + 2] != 255;
    COMPROBAR(tinta > LADO * LADO / 20, "clase %d, %zu bytes: casi no pinta (%d píxeles)", clase, total, tinta);
    for (int h = 0; h < 3; h++) {
        dibujar(d, 0, LADO, LADO, hilos[h], px);
        int distintos = 0;
        for (int i = 0; i < PX; i += 4) distintos += memcmp(px + i, uno + i, 4) != 0;
        COMPROBAR(distintos == 0, "clase %d, %zu bytes: %d píxeles distintos con 1 y con %d hilos", clase, total, distintos, hilos[h]);
    }
    bp_close(d);
    pdf_liberar(&p);
    free(uno);
    free(px);
}

int main(void) {
    for (int k = -1; k < CLASES; k++) probar(k, 6000000);
    probar(-1, 21000000);
    probar(10, 21000000);
    return resultado("matrices_hilos");
}
