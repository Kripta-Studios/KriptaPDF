/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los diccionarios de cientos de miles de claves (Kripta Studios; ISO 32000-1, 7.3.7). Son válidos y leerlos, o
 * dibujar cada uno de sus nombres, no puede costar un tiempo cuadrático:
 *  - de una clave repetida vale el último valor, en un diccionario corto y en uno ancho, con las repetidas juntas o no;
 *  - se encuentran la primera, la última y todas las demás, y la que no está no dibuja nada;
 *  - los /Resources anchos de un formulario que se dibuja miles de veces no se analizan cada vez;
 *  - la imagen en línea con un diccionario ancho.
 * Sale con 0 si todo va bien; el tiempo lo corta CTest. */
#include "prueba.h"

enum { LADO = 40, ROJO = 5, VERDE = 6, AZUL = 7 }; /* números de objeto */
static const uint8_t rojo[3] = {255, 0, 0}, verde[3] = {0, 255, 0}, azul[3] = {0, 0, 255}, blanco[3] = {255, 255, 255};

static void probar(int caso, const char *contenido, const texto *xobject, const uint8_t esperado[3], const char *form) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 40 40] /Contents 4 0 R /Resources << /XObject << %s >> >> >>",
               form ? "/F 8 0 R" : xobject->b);
    pdf_contenido(&p, contenido);
    static const char *const caja[] = {"1 0 0 rg 0 0 40 40 re f", "0 1 0 rg 0 0 40 40 re f", "0 0 1 rg 0 0 40 40 re f"};
    for (int i = 0; i < 3; i++) pdf_flujo(&p, caja[i], strlen(caja[i]), "/Type /XObject /Subtype /Form /BBox [0 0 40 40]");
    if (form) {
        pdf_flujo(&p, form, strlen(form), "/Type /XObject /Subtype /Form /BBox [0 0 40 40] /Resources 9 0 R");
        pdf_objeto(&p, "<< /XObject << %s >> >>", xobject->b);
    }
    bp_doc *d = pdf_abrir(&p);
    static uint8_t a[LADO * LADO * 4];
    dibujar_igual(d, 0, LADO, a);
    comprobar_punto(a, LADO, caso, 20, 20, esperado, 0);
    bp_close(d);
    pdf_liberar(&p);
}

/* n nombres /O0, /O1... al objeto obj. */
static void nombres(texto *t, int n, int obj) {
    for (int i = 0; i < n; i++) poner(t, "/O%d %d 0 R ", i, obj);
}

int main(void) {
    static const int anchos[] = {3, 31, 32, 33, 34, 1000, 200000};
    for (int k = 0; k < (int)(sizeof(anchos) / sizeof(anchos[0])); k++) {
        const int n = anchos[k], caso = 10 * k;
        texto t = {0};
        char c[64];
        /* todas repetidas: valen las segundas */
        nombres(&t, n, ROJO);
        nombres(&t, n, VERDE);
        probar(caso, "/O0 Do", &t, verde, NULL);
        snprintf(c, sizeof(c), "/O%d Do", n - 1);
        probar(caso + 1, c, &t, verde, NULL);
        snprintf(c, sizeof(c), "/O%d Do", n);
        probar(caso + 2, c, &t, blanco, NULL);
        /* y una tercera vez, solo la de en medio */
        poner(&t, "/O%d %d 0 R", n / 2, AZUL);
        snprintf(c, sizeof(c), "/O0 Do /O%d Do", n / 2);
        probar(caso + 3, c, &t, azul, NULL);
        free(t.b);
    }

    /* una sola clave repetida muchas veces */
    texto t = {0};
    for (int i = 0; i < 200000; i++) poner(&t, "/O %d 0 R ", i == 199999 ? AZUL : ROJO);
    probar(100, "/O Do", &t, azul, NULL);
    free(t.b);

    /* cada nombre, dibujado una vez, y unos recursos anchos usados miles de veces */
    t = (texto){0};
    nombres(&t, 200000, VERDE);
    texto c = {0};
    poner(&c, "q 0.001 0 0 0.001 0 0 cm ");
    for (int i = 0; i < 20000; i++) poner(&c, "/O%d Do ", (int)((long long)i * 7919 % 200000));
    poner(&c, "Q /O77 Do");
    probar(110, c.b, &t, verde, NULL);
    c.n = 0;
    for (int i = 0; i < 3000; i++) poner(&c, "q 1 0 0 1 0 %d.%04d cm /F Do Q ", i % 2, i);
    probar(120, c.b, &t, verde, "/O199998 Do");
    free(t.b);

    /* imagen en línea: la clave que vale es la última */
    t = (texto){0};
    c.n = 0;
    poner(&c, "0 1 0 rg q 40 0 0 40 0 0 cm BI /W 9 /H 1 /IM true /D [1 0] ");
    for (int i = 0; i < 5000; i++) poner(&c, "/Z%d 1 ", i); /* el tope del motor son 64 KB */
    poner(&c, "/W 1 /D [0 1] ID ");
    anadir(&c, "\0", 1);
    poner(&c, " EI Q");
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 40 40] /Contents 4 0 R >>");
    pdf_flujo(&p, c.b, c.n, "%s", "");
    bp_doc *d = pdf_abrir(&p);
    static uint8_t a[LADO * LADO * 4];
    dibujar_igual(d, 0, LADO, a);
    comprobar_punto(a, LADO, 130, 20, 20, verde, 0);
    bp_close(d);
    pdf_liberar(&p);
    free(c.b);
    return resultado("diccionarios_anchos");
}
