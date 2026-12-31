/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del recorte de un formulario sin /Group que se compone por capas, una por objeto (Kripta Studios; src/contenido/bp_render.c,
 * bp_render_form_xobject y bp_form_clip_de; ISO 32000-1, 8.10.1 y 11.3.7). La página recorta con un rectángulo girado y el primer objeto
 * del formulario es un sombreado con otro recorte que comparte con él tres lados: al componer su capa se rehace la máscara de la página y
 * se suelta la de antes, y las capas siguientes tienen que ir con la nueva. Con el recorte pequeño la vieja queda a cero, y los demás
 * objetos desaparecían; con el grande es memoria liberada, que solo se nota siempre con ASan.
 *  - En el centro de cada objeto está su color, mezclado con el papel, y fuera del recorte no hay nada.
 *  - Un solo Do sale igual que uno por objeto, con el mismo recorte.
 *  - A 200 y a 900 píxeles, con el estado del recorte o con otro q dentro, y en ventanas. */
#include "prueba.h"

enum { LADO = 300, PAGINAS = 8 };

/* El recorte, girado unos 16 grados: el pequeño ocupa menos de la cuarta parte de la página; el grande, casi toda, y va en un q
 * dentro de otro recorte: así su máscara es de malloc. */
static const char *const recorte[2] = {".96 .28 -.28 .96 60 0 cm 60 60 120 90 re W n",
                                       "5 5 290 290 re W n q .96 .28 -.28 .96 40 -30 cm 10 10 270 250 re W n"};
#define AZUL "0 0 1 rg 130 70 35 30 re f\n"
#define VERDE "0 1 0 rg 130 110 35 30 re f\n"

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    const int formas = 3 + 2 * PAGINAS;
    for (int i = 0; i < PAGINAS; i++) {
        const int forma0 = formas + (i & 1 ? 4 : 0);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /ExtGState << /T << /ca .5 /BM /Darken >>"
                       " >> /XObject << /F %d 0 R /A %d 0 R /B %d 0 R /C %d 0 R >> >> >>",
                   LADO, LADO, 4 + 2 * i, forma0, forma0 + 1, forma0 + 2, forma0 + 3);
        texto c = {0};
        poner(&c, "q %s /T gs %s %s %sQ%s", recorte[i & 1], i & 2 ? "q" : "", i & 4 ? "/A Do /B Do /C Do" : "/F Do", i & 2 ? "Q " : "", i & 1 ? " Q" : "");
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    /* el sombreado, en un trozo del recorte de la página: comparten tres lados */
#define SOMBRA(caja) "q " caja " re W n /S sh Q\n"
    static const char *const forma[2][4] = {
        {SOMBRA("60 60 50 90") AZUL VERDE, SOMBRA("60 60 50 90"), AZUL, VERDE},
        {SOMBRA("10 10 100 250") AZUL VERDE, SOMBRA("10 10 100 250"), AZUL, VERDE},
    };
    for (int i = 0; i < 8; i++) {
        pdf_flujo(&p, forma[i / 4][i % 4], strlen(forma[i / 4][i % 4]),
                  "/Type /XObject /Subtype /Form /BBox [-200 -200 600 600] /Resources << /Shading << /S %d 0 R >> >>", formas + 8);
    }
    pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 1 0] /Extend [true true]"
                   " /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [1 0 0] /N 1 >> >>");
    pdf_acabar(&p);

    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[900 * 900 * 4], otra[900 * 900 * 4];
    for (int i = 0; i < PAGINAS; i++) {
        /* los centros, en el espacio del recorte */
        static const double centro[3][2] = {{85, 105}, {147.5, 85}, {147.5, 125}};
        static const uint8_t color[3][3] = {{255, 127, 127}, {127, 127, 255}, {127, 255, 127}}, papel[3] = {255, 255, 255};
        dibujar_igual(d, i, LADO, px);
        for (int k = 0; k < 3; k++) {
            const double x = centro[k][0], y = centro[k][1];
            comprobar_punto(px, LADO, i, (int)(.96 * x - .28 * y + (i & 1 ? 40 : 60)), (int)(.28 * x + .96 * y + (i & 1 ? -30 : 0)) + 1, color[k], 1);
        }
        comprobar_punto(px, LADO, i, 290, 8, papel, 0);
        comprobar_ventanas(d, i, LADO, 60);
    }
    for (int i = 0; i < 4; i++) {
        for (int lado = 200; lado <= 900; lado += 700) {
            dibujar(d, i, lado, lado, 4, px);
            dibujar(d, i | 4, lado, lado, 4, otra);
            int n = 0;
            for (int k = 0; k < lado * lado * 4; k++) n += abs(px[k] - otra[k]) > 1;
            COMPROBAR(n == 0, "página %d a %d: %d bytes distintos de los de un Do por objeto", i + 1, lado, n);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("recorte_capas");
}
