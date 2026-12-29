/* SPDX-License-Identifier: AGPL-3.0-only */
/* Los cuartos de una página con mosaicos dentro de mosaicos, pedidos por ventana, salen como en la página entera (ISO 32000-1, 8.7.3: el
 * dibujo de un patrón depende de la página y no de qué parte se mire). Lo que decide cómo se pinta (por áreas o por muestras, qué celda se
 * repite, con qué superficie) tiene que salir de la página:
 *   - una celda de polígonos con huecos, en la que las dos maneras de pintarla no dan lo mismo;
 *   - una celda mayor que la página, que solo se pinta en parte y lleva dentro otras con muchas figuras;
 *   - otra menor que la página, que se repite en ella, y mayor que la ventana. */
#include "prueba.h"

enum { LADO = 200, MEDIO = LADO / 2, DESDE = 5 };
#define CELDA "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1"
#define H "/Pattern cs /H scn "

static unsigned azar;
static int al(int n) { /* de 0 a n - 1, siempre los mismos */
    azar = azar * 1103515245u + 12345u;
    return (int)((azar >> 16) % (unsigned)n);
}

/* Las tres celdas de una página: la de la página usa la segunda, y esta, la tercera. */
static void celdas(pdf *p, int yo, const char *const c[3], const int lado[3], const char *paso, const char *m1, const char *m2) {
    const char *const matriz[3] = {"1 0 0 1 0 0", m1, m2};
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /Pattern << /P %d 0 R >> >> >>",
               LADO, LADO, yo + 1, yo + 2);
    pdf_contenido(p, "/Pattern cs /P scn 0 0 200 200 re f");
    for (int i = 0; i < 3; i++) {
        pdf_flujo(p, c[i], strlen(c[i]), CELDA " /BBox [0 0 %d %d] /XStep %s /YStep %d /Matrix [%s] /Resources << /Pattern << /H %d 0 R >> >>",
                  lado[i], lado[i], i < 2 ? (lado[i] == 34 ? "34" : lado[i] == 90 ? "90" : lado[i] == 180 ? "180" : "400") : paso, lado[i],
                  matriz[i], yo + 3 + (i < 2 ? i : 1));
    }
}

static void figuras(texto *t, int n, int lado) {
    for (int i = 0; i < n; i++) {
        const int x = al(2 * lado / 3), y = al(2 * lado / 3), w = lado / 5 + al(4 * lado / 5), h = lado / 5 + al(4 * lado / 5);
        poner(t, H "%d %d %d %d re f ", x, y, w, h);
    }
}

int main(void) {
    enum { GRANDES = 16, PAGINAS = 1 + GRANDES };
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, DESDE);
    const char *const huecos[3] = {H "11 25 m 19 9 l 8 9 l f " H "5 16 m 16 31 l 19 25 l f .4 0 0 rg 17 2 10 19 re f",
                                   H "7 21 m 33 13 l 9 11 l 14 26 l 9 22 l f .8 .2 .6 rg 0 5 m 26 3 l 1 7 l 8 11 l f",
                                   ".8 .3 0 rg 8 1 5 10 re f"};
    celdas(&p, 3, huecos, (const int[3]){34, 34, 20}, "22.6", "1 0 0 1 0 0", ".9 .3 -.3 .9 0 3");
    for (int i = 0; i < GRANDES; i++) {
        texto fuera = {0}, medio = {0};
        azar = (unsigned)i + 1u;
        const int lado = i % 2 ? 180 : 400;
        figuras(&fuera, 6, lado == 180 ? 180 : 200);
        figuras(&medio, i % 4 < 2 ? 40 : 200, 90);
        poner(&medio, ".1 .6 .3 rg 20 30 30 25 re f");
        const char *const c[3] = {fuera.b, medio.b, ".4 .7 .5 rg 6 2 15 8 re f .5 .8 .9 rg 2 18 22 7 re f"};
        celdas(&p, 3 + DESDE * (i + 1), c, (const int[3]){lado, 90, 30}, "33", ".9 .3 -.3 .9 4 3", "1.1 0 0 .8 4 2");
        free(fuera.b);
        free(medio.b);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4], trozo[MEDIO * MEDIO * 4];
    for (int i = 0; i < PAGINAS; i++) {
        dibujar_hilos(d, i, LADO, px);
        for (int v = 0; v < 4; v++) {
            const int x0 = (v & 1) * MEDIO, y0 = (v >> 1) * MEDIO;
            bp_render_opts o = {0};
            o.num_threads = v + 1;
            o.use_viewport = 1;
            o.vx0 = 0.5 * (v & 1);
            o.vy0 = 0.5 * (v >> 1);
            o.vx1 = o.vx0 + 0.5;
            o.vy1 = o.vy0 + 0.5;
            COMPROBAR(bp_render_page(d, i, MEDIO, MEDIO, &o, trozo) == 0, "página %d, ventana %d: no se dibuja", i + 1, v);
            int mayor = 0, cuantos = 0;
            for (int y = 0; y < MEDIO; y++) {
                const uint8_t *a = trozo + y * MEDIO * 4, *b = px + ((y0 + y) * LADO + x0) * 4;
                for (int k = 0; k < MEDIO * 4; k++) {
                    const int e = abs((int)a[k] - (int)b[k]);
                    cuantos += e > 1;
                    if (e > mayor) mayor = e;
                }
            }
            COMPROBAR(mayor <= 1, "página %d, ventana %d: %d valores distintos de los de la página, hasta %d niveles", i + 1, v, cuantos, mayor);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("patron_ventana");
}
