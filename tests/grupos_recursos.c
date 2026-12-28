/* SPDX-License-Identifier: AGPL-3.0-only */
/* Muchos formularios que citan todos la misma lista larga de recursos (Kripta Studios): decidir si alguno usa un modo de
 * fusión no puede releer la lista en cada uno. Se acota el tiempo de CPU. Y lo que se recuerda de un recurso no tapa el modo
 * de fusión que llega por otro: un grupo aislado se salta al mirar la página, pero no al mirar un formulario que lo
 * dibuja; y el mismo objeto puede estar en dos clases de recursos. */
#include <time.h>

#include "prueba.h"

enum { LADO = 100, FORMULARIOS = 400, FUENTES = 400 };
#define CPU_MAX SEGUN_SANEADOR(1.5, 6.0, 15.0) /* segundos; sale en menos de 0,1, y releyendo la lista en más de 4 */

int main(void) {
    pdf p = {0};
    texto r = {0}, f = {0}, c = {0}, w = {0};
    const int fuentes = 12, forms = fuentes + FUENTES;
    for (int i = 0; i < 2048; i++) poner(&w, " 500"); /* largas, para que leerlas cueste */
    for (int i = 0; i < FUENTES; i++) poner(&f, " /F%d %d 0 R", i, fuentes + i);
    for (int i = 0; i < FORMULARIOS; i++) {
        poner(&r, " /X%d %d 0 R", i, forms + i);
        poner(&c, "/X%d Do ", i);
    }
    pdf_arbol(&p, 2, 3, 2);
    /* 3 y 4: la página de los muchos formularios, cada uno en un cuadro de 5 x 5 */
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject <<%s >> >> >>", r.b);
    pdf_contenido(&p, c.b);
    /* 5 y 6: amarillo, y encima cian con Multiply desde un formulario dentro de otro: verde */
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 6 0 R"
                   " /Resources << /XObject << /A 7 0 R /N 8 0 R >> /ExtGState << /D 9 0 R >> >> >>");
    pdf_contenido(&p, "1 1 0 rg 0 0 100 100 re f q /N Do Q q 1 0 0 1 50 0 cm /A Do Q");
    /* 7: aislado, con Multiply dentro, sobre su propio amarillo */
    pdf_flujo(&p, "1 1 0 rg 0 0 40 40 re f /D gs 0 1 1 rg 0 0 40 40 re f", 53,
              "/Type /XObject /Subtype /Form /BBox [0 0 40 40] /Group << /S /Transparency /I true >>"
              " /Resources << /ExtGState << /D 10 0 R >> >>");
    /* 8: no aislado; el objeto 10 está también, sin usarse, entre sus /Font y sus /XObject */
    pdf_flujo(&p, "/D gs 0 1 1 rg 0 0 40 40 re f", 29,
              "/Type /XObject /Subtype /Form /BBox [0 0 40 40] /Group << /S /Transparency >>"
              " /Resources << /XObject << /Z 10 0 R /A 7 0 R >> /Font << /Z 10 0 R >> /ExtGState << /C 9 0 R /D 10 0 R >> >>");
    pdf_objeto(&p, "<< /Type /ExtGState /BM /Normal >>");
    pdf_objeto(&p, "<< /Type /ExtGState /BM /Multiply >>");
    pdf_objeto(&p, "[ %s ]", "0");
    for (int i = 0; i < FUENTES; i++) {
        pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding /FirstChar 0 /LastChar 255"
                       " /Widths [%s ] >>", w.b);
    }
    for (int i = 0; i < FORMULARIOS; i++) {
        texto t = {0};
        poner(&t, "1 0 0 rg %d %d 4 4 re f", 5 * (i % 20), 5 * (i / 20));
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /I false >>"
                  " /Resources << /ExtGState << /C 9 0 R >> /Font <<%s >> >>", f.b);
        free(t.b);
    }
    free(r.b);
    free(f.b);
    free(c.b);
    free(w.b);
    pdf_acabar(&p);

    bp_doc *doc = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    const uint8_t rojo[3] = {255, 0, 0}, blanco[3] = {255, 255, 255}, verde[3] = {0, 255, 0}, amarillo[3] = {255, 255, 0};
    dibujar_igual(doc, 1, LADO, px);
    comprobar_punto(px, LADO, 1, 20, 20, verde, 0);
    comprobar_punto(px, LADO, 1, 70, 20, verde, 0);
    comprobar_punto(px, LADO, 1, 45, 20, amarillo, 0);
    comprobar_punto(px, LADO, 1, 20, 80, amarillo, 0);
    const clock_t antes = clock();
    dibujar_igual(doc, 0, LADO, px);
    const double cpu = (double)(clock() - antes) / CLOCKS_PER_SEC;
    COMPROBAR(cpu <= CPU_MAX, "%.1f s de CPU", cpu);
    for (int i = 0; i < FORMULARIOS; i++) {
        comprobar_punto(px, LADO, 0, 5 * (i % 20) + 1, 5 * (i / 20) + 2, rojo, 0);
        comprobar_punto(px, LADO, 0, 5 * (i % 20) + 4, 5 * (i / 20) + 5, blanco, 0);
    }
    bp_close(doc);
    pdf_liberar(&p);
    return resultado("grupos_recursos");
}
