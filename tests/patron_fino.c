/* SPDX-License-Identifier: AGPL-3.0-only */
/* Trozos de menos de un píxel de un patrón dentro de otro (Kripta Studios; ISO 32000-1, 8.7.3).
 * En cada celda, de 8 píxeles, caen en el mismo píxel cuatro cuadros de 0,2 de lado pintados con un patrón mucho mayor,
 * mitad negro y mitad blanco. El píxel lleva lo que se ve del patrón en los cuadros, no su color medio. */
#include "prueba.h"

enum { LADO = 64 };

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                   " /Resources << /Pattern << /P 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, "/Pattern cs /P scn 0 0 64 64 re f");
    const char *celda = "1 g 0 0 8 8 re f /Pattern cs /Q scn 2.1 2.1 .2 .2 re 2.6 2.1 .2 .2 re 2.1 2.6 .2 .2 re"
                        " 2.6 2.6 .2 .2 re f /Q scn 6.1 2.1 .2 .2 re 6.6 2.1 .2 .2 re 6.1 2.6 .2 .2 re 6.6 2.6 .2 .2 re f";
    pdf_flujo(&p, celda, strlen(celda), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 8 8]"
              " /XStep 8 /YStep 8 /Resources << /Pattern << /Q 6 0 R >> >>");
    const char *mitades = "0 g 0 0 4 8 re f 1 g 4 0 4 8 re f";
    pdf_flujo(&p, mitades, strlen(mitades), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 8 8]"
              " /XStep 8 /YStep 8 /Resources << >>");
    pdf_acabar(&p);

    bp_doc *doc = pdf_abrir(&p);
    uint8_t px[LADO * LADO * 4];
    dibujar_igual(doc, 0, LADO, px);
    /* 0,16 px² de negro en el píxel 2; en el 6, de blanco sobre blanco. */
    const uint8_t gris[3] = {214, 214, 214}, blanco[3] = {255, 255, 255};
    for (int y = 0; y < LADO; y += 8) {
        for (int x = 0; x < LADO; x += 8) {
            comprobar_punto(px, LADO, 0, x + 2, y + 3, gris, 1);
            comprobar_punto(px, LADO, 0, x + 6, y + 3, blanco, 0);
            comprobar_punto(px, LADO, 0, x + 4, y + 3, blanco, 0);
        }
    }
    bp_close(doc);
    pdf_liberar(&p);
    return resultado("patron_fino");
}
