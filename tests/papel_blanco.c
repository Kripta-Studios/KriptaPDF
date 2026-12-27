/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del blanco sobre papel blanco sin tocar, que no se pinta (bp_ld_quitar_blancos; Kripta Studios, ISO 32000-1, 11.3.3).
 * Con ese relleno y sin él sale la misma página, con cualquier recorte, forma y opacidad. Donde ya hay algo pintado, el blanco lo
 * tapa, y con otro modo de fusión no deja de pintarse. Con cualquier número de hilos sale lo mismo. */
#include "prueba.h"

enum { LADO = 700 };

/* Cada caso: antes del blanco, el blanco, después, y dos píxeles con el gris que deben tener. */
static const struct {
    const char *antes, *blanco, *resto;
    bool nada; /* sin el blanco sale lo mismo */
    int x[2], y[2], gris[2];
} casos[] = {
    /* como imprimen los navegadores: un recorte que no cae en píxeles enteros, el fondo y el dibujo */
    {"q 20.3 20.3 m 680.4 20.3 l 680.4 680.6 l 20.3 680.6 l h W* n ", "1 1 1 rg 20.3 20.3 660.1 660.3 re f ", "0 g 100 100 200 50 re f Q", true, {200, 500}, {575, 100}, {0, 255}},
    {"", "1 g /A gs 50.5 50.5 m 600 80 l 300 640 l f /O gs ", "0 g 300 300 100 100 re f", true, {350, 100}, {350, 100}, {0, 255}},
    {"", "1 g 10 10 300 300 re f 350.5 10.5 300 300 re f 40 400 .5 .5 re f ", "0 G 3 w 20 20 m 680 690 l S", true, {600, 350}, {500, 345}, {255, 0}},
    /* negro a la izquierda y blanco en lo que queda libre */
    {"0 g 0 0 200 700 re f ", "1 g 200 0 500 700 re f ", "0 g 400 300 50 50 re f", true, {100, 300}, {300, 300}, {0, 255}},
    /* lo de debajo se tapa */
    {"0 g 100 100 400 400 re f ", "1 g 200.5 200.5 200 200 re f ", "", false, {150, 300}, {400, 400}, {0, 255}},
    {"0 G 40 w 100 350 m 600 350 l S ", "1 g 300 300 100 100 re f ", "", false, {150, 350}, {350, 350}, {0, 255}},
    {"/F Do ", "1 g 200 200 100 100 re f ", "", false, {150, 250}, {450, 450}, {0, 255}},
    {"q 90.5 90.5 m 610 90.5 l 610 610 l 90.5 610 l h W n 0 g 0 0 400 700 re f ", "1 g 0 300 700 100 re f Q ", "", false, {200, 200}, {200, 350}, {0, 255}},
    /* blanco con Difference sobre blanco: negro */
    {"1 g 0 0 700 700 re f /D gs ", "1 g 100 100 200 200 re f ", "/O gs", false, {200, 500}, {500, 200}, {0, 255}},
};
enum { CASOS = sizeof(casos) / sizeof(casos[0]) };

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, 2 * CASOS, 3, 2);
    for (int i = 0; i < 2 * CASOS; i++) {
        char c[600];
        snprintf(c, sizeof(c), "%s%s%s", casos[i / 2].antes, i % 2 ? "" : casos[i / 2].blanco, casos[i / 2].resto);
        if (i % 2 && !casos[i / 2].nada) c[0] = 0;
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 700 700] /Contents %d 0 R /Resources << /XObject << /F %d 0 R >> "
                       "/ExtGState << /A << /ca .4 >> /D << /BM /Difference >> /O << /ca 1 /BM /Normal >> >> >> >>",
                   4 + 2 * i, 3 + 4 * CASOS);
        pdf_contenido(&p, c);
    }
    const char *f = "0 g 100 100 400 400 re f";
    pdf_flujo(&p, f, strlen(f), "/Type /XObject /Subtype /Form /BBox [0 0 700 700]");
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    for (int k = 0; k < CASOS; k++) {
        const int hilos[] = {1, 2, 8};
        for (int h = 0; h < 3; h++) {
            bp_doc *d = pdf_abrir(&doc);
            dibujar(d, 2 * k, LADO, LADO, hilos[h], h ? otra : una);
            if (h) COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "caso %d: con %d hilos no sale como con 1", k + 1, hilos[h]);
            if (casos[k].nada) {
                dibujar(d, 2 * k + 1, LADO, LADO, hilos[h], otra);
                COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "caso %d, %d hilos: el blanco cambia la página", k + 1, hilos[h]);
            }
            bp_close(d);
        }
        for (int i = 0; i < 2; i++) {
            const uint8_t *px = una + ((size_t)casos[k].y[i] * LADO + (size_t)casos[k].x[i]) * 4;
            COMPROBAR(px[0] == casos[k].gris[i] && px[1] == px[0] && px[2] == px[0] && px[3] == 255, "caso %d, píxel %d: %d %d %d %d", k + 1, i, px[0], px[1], px[2], px[3]);
        }
    }
    pdf_liberar(&doc);
    return resultado("papel_blanco");
}
