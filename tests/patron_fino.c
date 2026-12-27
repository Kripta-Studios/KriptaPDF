/* SPDX-License-Identifier: AGPL-3.0-only */
/* Trozos de menos de un píxel de un patrón dentro de otro (Kripta Studios; ISO 32000-1, 8.7.3).
 * En cada celda, de 8 píxeles, caen en el mismo píxel cuatro cuadros de 0,2 de lado pintados con un patrón mucho mayor,
 * mitad negro y mitad blanco. El píxel lleva lo que se ve del patrón en los cuadros, no su color medio. Sale lo mismo si
 * el relleno va en tiras, aunque en ninguna quepan varias celdas, y si la página se ve por trozos. Y también si las celdas
 * van cada 9,5 píxeles, que no se pueden calcular una vez y copiar. */
#include "prueba.h"

enum { LADO = 64, TROZO = 8 };

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, 3, 3, 1);
    for (int i = 0; i < 3; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R"
                       " /Resources << /Pattern << /P %d 0 R >> >> >>", LADO, LADO, 6 + i, i < 2 ? 9 : 11);
    }
    pdf_contenido(&p, "/Pattern cs /P scn 0 0 64 64 re f");
    texto t = {0};
    poner(&t, "/Pattern cs /P scn");
    for (int y = 0; y < LADO; y += 4) poner(&t, " 0 %d 64 4 re f", y);
    pdf_contenido(&p, t.b);
    free(t.b);
    pdf_contenido(&p, "/Pattern cs /P scn 0 0 64 64 re f");
    const char *celda = "1 g 0 0 8 8 re f /Pattern cs /Q scn 2.1 2.1 .2 .2 re 2.6 2.1 .2 .2 re 2.1 2.6 .2 .2 re"
                        " 2.6 2.6 .2 .2 re f /Q scn 6.1 2.1 .2 .2 re 6.6 2.1 .2 .2 re 6.1 2.6 .2 .2 re 6.6 2.6 .2 .2 re f";
    pdf_flujo(&p, celda, strlen(celda), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 8 8]"
              " /XStep 8 /YStep 8 /Resources << /Pattern << /Q 10 0 R >> >>");
    const char *mitades = "0 g 0 0 4 8 re f 1 g 4 0 4 8 re f";
    pdf_flujo(&p, mitades, strlen(mitades), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 8 8]"
              " /XStep 8 /YStep 8 /Resources << >>");
    pdf_flujo(&p, celda, strlen(celda), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 8 8]"
              " /XStep 9.5 /YStep 8 /Resources << /Pattern << /Q 10 0 R >> >>");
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
    static uint8_t sueltas[LADO * LADO * 4];
    dibujar_igual(doc, 2, LADO, sueltas);
    for (int y = 0; y < LADO; y += 8) {
        for (int x = 0; x + 8 <= LADO; x += 19) {   /* una celda sí y otra no empieza en un píxel entero */
            comprobar_punto(sueltas, LADO, 2, x + 2, y + 3, gris, 1);
            comprobar_punto(sueltas, LADO, 2, x + 6, y + 3, blanco, 1);
        }
    }
    static uint8_t tiras[LADO * LADO * 4];
    dibujar_igual(doc, 1, LADO, tiras);
    COMPROBAR(memcmp(px, tiras, sizeof(tiras)) == 0, "en tiras sale distinto");
    int distintos = 0;
    for (int k = 0; k < LADO / TROZO * (LADO / TROZO); k++) {
        const int x = k % (LADO / TROZO), y = k / (LADO / TROZO);
        uint8_t v[TROZO * TROZO * 4];
        bp_render_opts o = {0};
        o.num_threads = 1;
        o.use_viewport = 1;
        o.vx0 = (double)(x * TROZO) / LADO; o.vx1 = (double)((x + 1) * TROZO) / LADO;
        o.vy0 = (double)(y * TROZO) / LADO; o.vy1 = (double)((y + 1) * TROZO) / LADO;
        bp_render_page(doc, 0, TROZO, TROZO, &o, v);
        for (int f = 0; f < TROZO; f++) {
            distintos += memcmp(v + f * TROZO * 4, px + ((y * TROZO + f) * LADO + x * TROZO) * 4, TROZO * 4) != 0;
        }
    }
    COMPROBAR(distintos == 0, "por trozos, %d filas distintas", distintos);
    bp_close(doc);
    pdf_liberar(&p);
    return resultado("patron_fino");
}
