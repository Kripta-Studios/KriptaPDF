/* SPDX-License-Identifier: AGPL-3.0-only */
/* Dos letras de la misma fuente cuyos contornos giran al revés una de la otra (Kripta Studios; ISO 32000-1, 9.4): donde se pisan
 * hay tinta, porque cada glifo se pinta aparte, y el hueco de una letra lo sigue siendo. */
#include "cara.h"

enum { LADO = 100 };

/* La A de la cara es una caja; se cambia por estos contornos, de cuatro puntos cada uno. */
static void ver(const char *caso, const int (*c)[4][2], int n, const char *texto_, double tc, const int (*puntos)[3], int np) {
    texto cara = cara_con(c, n);
    pdf p = {0};
    texto t = {0};
    static uint8_t px[LADO * LADO * 4];
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /Font << /F 5 0 R >> >> >>");
    poner(&t, "0 0 1 rg BT /F 100 Tf %g Tc (%s) Tj ET", tc, texto_);
    pdf_contenido(&p, t.b);
    pdf_objeto(&p, "<< /Type /Font /Subtype /TrueType /BaseFont /Caja /FirstChar 65 /LastChar 65 /Widths [600]"
                   " /Encoding /WinAnsiEncoding /FontDescriptor 6 0 R >>");
    pdf_objeto(&p, "<< /Type /FontDescriptor /FontName /Caja /Flags 32 /FontBBox [0 0 1000 1000] /Ascent 1000 /Descent 0"
                   " /CapHeight 1000 /ItalicAngle 0 /StemV 80 /FontFile2 7 0 R >>");
    pdf_flujo(&p, cara.b, cara.n, "/Length1 %zu", cara.n);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    for (int i = 0; i < np; i++) {
        const uint8_t *q = px + 4 * ((LADO - 1 - puntos[i][1]) * LADO + puntos[i][0]);
        COMPROBAR(q[0] == (puntos[i][2] ? 0 : 255), "%s: el punto %d,%d %s tinta", caso, puntos[i][0], puntos[i][1],
                  puntos[i][2] ? "no tiene" : "tiene");
    }
    dibujar_igual(d, 0, LADO, px);
    bp_close(d);
    pdf_liberar(&p);
    free(t.b);
    free(cara.b);
}

int main(void) {
    /* dos cajas separadas: la izquierda gira de una manera y la derecha, de la otra */
    static const int dos[2][4][2] = {{{0, 0}, {300, 0}, {300, 800}, {0, 800}}, {{400, 0}, {400, 800}, {700, 800}, {700, 0}}};
    /* con avance 600 - 200, la caja izquierda de la segunda letra cae sobre la derecha de la primera */
    static const int todo[][3] = {{15, 40, 1}, {35, 40, 0}, {45, 40, 1}, {55, 40, 1}, {65, 40, 1}, {75, 40, 0}, {90, 40, 1}};
    ver("dos letras que se pisan", dos, 2, "AA", -20.0, todo, 7);
    static const int suelta[][3] = {{15, 40, 1}, {35, 40, 0}, {55, 40, 1}, {80, 40, 0}};
    ver("una sola", dos, 2, "A", 0.0, suelta, 4);
    /* una letra con su hueco: sigue vacío con otra al lado, y lo tapa la de encima */
    static const int hueco[2][4][2] = {{{0, 0}, {500, 0}, {500, 800}, {0, 800}}, {{100, 200}, {100, 600}, {400, 600}, {400, 200}}};
    static const int o[][3] = {{5, 40, 1}, {25, 40, 0}, {45, 40, 1}, {55, 40, 0}, {65, 40, 1}, {85, 40, 0}};
    ver("dos con hueco", hueco, 2, "AA", 0.0, o, 6);
    static const int encima[][3] = {{5, 40, 1}, {15, 40, 0}, {25, 40, 1}, {35, 40, 0}, {45, 40, 1}, {55, 40, 0}, {65, 40, 1}};
    ver("dos con hueco que se pisan", hueco, 2, "AA", -40.0, encima, 7);
    return resultado("letras_opuestas");
}
