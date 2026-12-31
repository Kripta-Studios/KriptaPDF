/* SPDX-License-Identifier: AGPL-3.0-only */
/* La línea de grosor 0 dentro de un formulario (Kripta Studios; ISO 32000-1, 8.4.3.2: la más fina del dispositivo, un píxel). El
 * formulario se pinta en una textura con más muestras que la página, y ahí la línea tiene que medir lo que un píxel de la página, no una
 * muestra, y lo mismo en todas las direcciones aunque la escala no sea igual en los dos ejes. Cada caso va dentro del formulario
 * (página impar) y suelto en la página (par): la misma tinta, y sin puntas que salgan más arriba. */
#include "prueba.h"

enum { LADO = 600, CASOS = 13 };

#define V "4.9 0 m 4.9 30 l 9.9 0 m 9.9 30 l 14.9 0 m 14.9 30 l 19.9 0 m 19.9 30 l 24.9 0 m 24.9 30 l "
#define H "0 4.9 m 30 4.9 l 0 9.9 m 30 9.9 l 0 14.9 m 30 14.9 l 0 19.9 m 30 19.9 l 0 24.9 m 30 24.9 l "

static const struct {
    const char *nombre, *matriz, *dibujo;
} casos[CASOS] = {
    {"verticales", "2 0 0 2", "0 w " V "S"},
    {"horizontales", "2 0 0 2", "0 w " H "S"},
    {"giradas", "1.6 1.2 -1.2 1.6", "0 w " V "S"},
    {"verticales, más alto", "1 0 0 5", "0 w " V "S"},
    {"horizontales, más alto", "1 0 0 5", "0 w " H "S"},
    {"verticales, más ancho", "5 0 0 1", "0 w " V "S"},
    {"horizontales, más ancho", "5 0 0 1", "0 w " H "S"},
    {"inclinadas", "2 0 3 2", "0 w " V H "S"},
    {"quebrada", "5 0 0 1", "0 w 2 2 m 8 28 l 14 2 l 20 28 l 26 2 l S"},
    {"curva", "1 0 0 5", "0 w 2 2 m 2 28 28 28 28 2 c 20 20 10 20 2 2 c S"},
    {"guiones", "5 0 0 1", "0 w [4 3] 0 d " V H "S"},
    {"translúcidas", "1 0 0 5", "/A gs 0 w " V H "S"},
    {"pico", "2 0 0 2", "0 w 100 M 14 2 m 15 24 l 16 2 l S"},
};

static double tinta(const uint8_t *p) {
    double t = 0.0;
    for (int i = 0; i < LADO * LADO; i++) t += 255 - p[4 * i + 1];
    return t / 255.0;
}

/* la primera fila con más de un quinto de tinta */
static int arriba(const uint8_t *p) {
    for (int i = 0; i < LADO * LADO; i++)
        if (p[4 * i + 1] < 204) return i / LADO;
    return LADO;
}

int main(void) {
    static uint8_t dentro[LADO * LADO * 4], fuera[LADO * LADO * 4];
    pdf p = {0};
    pdf_arbol(&p, 2 * CASOS, 3, 2);
    const int primero = 3 + 4 * CASOS;
    for (int i = 0; i < 2 * CASOS; i++) {
        texto t = {0};
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents %d 0 R /Resources << /ExtGState << /A << /CA .5 >> >> "
                       "/XObject << /F %d 0 R >> >> >>", 4 + 2 * i, primero + i / 2);
        poner(&t, "q %s 20.3 20.3 cm %s Q", casos[i / 2].matriz, i % 2 ? casos[i / 2].dibujo : "/F Do");
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    for (int i = 0; i < CASOS; i++)
        pdf_flujo(&p, casos[i].dibujo, strlen(casos[i].dibujo), "/Type /XObject /Subtype /Form /BBox [-1 -1 31 31] /Resources << /ExtGState << /A << /CA .5 >> >> >>");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < CASOS; i++) {
        dibujar(d, 2 * i, LADO, LADO, 1, dentro);
        dibujar(d, 2 * i + 1, LADO, LADO, 1, fuera);
        const double a = tinta(dentro), b = tinta(fuera);
        COMPROBAR(b > 100.0 && a > 0.75 * b && a < 1.25 * b, "%s: en el formulario, %.1f píxeles de tinta; en la página, %.1f", casos[i].nombre, a, b);
        COMPROBAR(abs(arriba(dentro) - arriba(fuera)) <= 2, "%s: en el formulario empieza en la fila %d; en la página, en la %d", casos[i].nombre, arriba(dentro), arriba(fuera));
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("linea_minima");
}
