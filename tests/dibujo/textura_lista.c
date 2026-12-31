/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la textura de un formulario con mucho contenido, que se pinta por franjas entre los hilos (Kripta Studios; bp_ld_textura_abrir,
 * src/dibujo/kripta_lienzo_grabar.inc): con 2, 4 y 8 hilos sale lo mismo que con uno, que la dibuja sin lista. Dentro lleva rellenos, líneas,
 * recortes rectos y girados, transparencia, modos de fusión, sombreados, un formulario y otro con mucho contenido dentro. Fuera, se dibuja
 * a escala, girado, con recorte y dentro de un grupo, dos veces seguidas. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { ANCHO = 620, ALTO = 580, PAGINAS = 5, FORMAS = 4 };

static void contenido(texto *t, int k, int otro) {
    for (int i = 0; i < 700; i++) {
        const int x = (i * 37) % 560, y = (i * 53 + k * 11) % 540;
        const double g = (i % 10) / 10.0;
        if (i % 7 == 0) poner(t, "%.1f %.1f %.1f rg %.1f .2 .4 RG ", g, 1 - g, (k + i) % 3 * .4, 1 - g);
        switch ((i + k) % 8) {
        case 0: poner(t, "%d %d m %d %d l %d %d l h f\n", x, y, x + 60, y + 9, x + 21, y + 44); break;
        case 1: poner(t, "%d %d 33.5 21.25 re f\n", x, y); break;
        case 2: poner(t, "%d %d m %d %d %d %d %d %d c f*\n", x, y, x + 10, y + 70, x + 60, y - 30, x + 70, y + 40); break;
        case 3: poner(t, "1.%d w %d %d m %d %d l %d %d l S\n", i % 10, x, y, x + 40, y + 35, x + 80, y); break;
        case 4: poner(t, "q %d %d 50 40 re W n %d %d m %d %d l %d %d l f Q\n", x, y, x - 9, y - 9, x + 90, y + 20, x + 20, y + 80); break;
        case 5: poner(t, "q %d %d m %d %d l %d %d l h W n %d %d 60 60 re f Q\n", x, y, x + 50, y + 15, x + 15, y + 50, x, y); break;
        case 6: poner(t, "q /%c gs %d %d 45 45 re f Q\n", i % 3 ? 'T' : 'M', x, y); break;
        default: poner(t, i % 5 ? "q .8 .3 -.3 .8 %d %d cm 0 0 40 30 re f Q\n" : "q 1 0 0 1 %d %d cm /N Do Q\n", x, y);
        }
        /* lo que se pinta tras el sombreado, dentro del mismo recorte, llega a su borde */
        if (i % 240 == 120) poner(t, "q %d.3 %d.7 90.5 70.4 re W n /S sh .1 .5 .2 rg %d %d 120 30 re f Q\n", x, y, x - 10, y + 20);
        if (i % 240 == 200) poner(t, "q %d %d m %d %d l %d %d l h W n /S sh .7 .1 .2 rg %d %d 90 25 re f Q\n", x, y, x + 95, y + 20, x + 30, y + 80, x, y + 10);
        if (otro && i == 350) poner(t, "q .6 .1 -.1 .6 90 80 cm /O Do Q\n");
    }
}

int main(void) {
    enum { PAG = 3, FO = PAG + 2 * PAGINAS, N = FO + FORMAS, S, G };
    static const char *const pagina[PAGINAS] = {
        "q .97 0 0 .97 3.3 4.7 cm /A Do Q",
        "q .9 .12 -.12 .9 40 5 cm /B Do Q .2 .7 .3 rg 500 500 80 40 re f",
        "q 100 100 m 600 80 l 300 570 l h W n 1.03 0 0 1.01 0 0 cm /C Do Q",
        "0 .3 .3 rg 0 0 620 300 re f /T gs q .95 0 0 .95 8 8 cm /D Do Q",
        "q 1.3 0 0 1.3 -60 -70 cm /G Do Q",
    };
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, PAGINAS, PAG, 2);
    poner(&t, "/ExtGState << /T << /ca .5 /CA .6 >> /M << /BM /Multiply >> >> /Shading << /S %d 0 R >>", S);
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << %s /XObject << /A %d 0 R /B %d 0 R /C %d 0 R "
                       "/D %d 0 R /G %d 0 R >> >> >>", ANCHO, ALTO, PAG + 1 + 2 * i, t.b, FO, FO + 1, FO + 2, FO + 3, G);
        texto c = {0};
        poner(&c, "%s q 1 0 0 1 2 3 cm %s Q", pagina[i], pagina[i]);
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    for (int k = 0; k < FORMAS; k++) {
        texto c = {0};
        contenido(&c, k, k > 0);
        COMPROBAR(c.n >= 16384, "el contenido %d es corto", k);
        pdf_flujo(&p, c.b, c.n, "/Type /XObject /Subtype /Form /BBox [0 0 600 560] %s /Resources << %s /XObject << /N %d 0 R /O %d 0 R >> >>",
                  k == 3 ? "/Group << /S /Transparency /I true >>" : "", t.b, N, FO);
        free(c.b);
    }
    pdf_flujo(&p, "0 0 30 12 re f 10 0 m 30 40 l 0 40 l f", 38, "/Type /XObject /Subtype /Form /BBox [0 0 30 40]");
    pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 600 500] /Function << /FunctionType 2 /Domain [0 1] /C0 [1 .8 0] /C1 [0 .2 .9] /N 1 >> >>");
    pdf_flujo(&p, "/A Do /B Do", 11, "/Type /XObject /Subtype /Form /BBox [0 0 600 560] /Group << /S /Transparency /K true >> /Resources << /XObject << /A %d 0 R /B %d 0 R >> >>",
              FO, FO + 1);
    pdf_acabar(&p);
    static uint8_t una[PAGINAS][ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    for (int i = 0; i < PAGINAS; i++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, i, ANCHO, ALTO, 1, una[i]);
        bp_close(d);
    }
    for (int hilos = 1; hilos <= 8; hilos *= 2) {
        bp_doc *d = pdf_abrir(&p);
        for (int k = 0; k < 2 * PAGINAS; k++) {
            const int i = k < PAGINAS ? k : 2 * PAGINAS - 1 - k;
            dibujar(d, i, ANCHO, ALTO, hilos, otra);
            COMPROBAR(memcmp(una[i], otra, sizeof(otra)) == 0, "la página %d cambia con %d hilos", i, hilos);
        }
        bp_close(d);
    }
    free(t.b);
    pdf_liberar(&p);
    return resultado("textura_lista");
}
