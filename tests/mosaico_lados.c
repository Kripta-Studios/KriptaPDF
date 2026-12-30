/* SPDX-License-Identifier: AGPL-3.0-only */
/* Los lados de un relleno con mosaico, iguales en la página y en sus ventanas (Kripta Studios). Sin cobertura propia, el mosaico solo
 * suaviza los lados de la caja del trayecto: en la página, la de todas sus figuras; en una ventana era la de las que se ven, y los lados
 * que en la página van enteros salían a medias. Tiene que salir igual, byte a byte, por ventanas y con cualquier número de hilos. */
#include "prueba.h"

enum { LADO = 400 };

static const char *const ESCENAS[] = {
    "60 60 80 100 re 180 200 50 40 re f",                                              /* dos rectángulos, cada uno en su ventana */
    "60 60 80 100 re 180 200 50 40 re f*",
    "20.3 20.4 41.7 30.2 re 130.6 60.3 50.1 33.3 re 230.2 240.7 40.4 31.9 re f",       /* tres */
    "30 250 200 .2 re 30 100 200 .2 re f",                                             /* rayas de menos de un píxel */
    "60 60 80 100 re 30 250 200 .2 re f",
    "60.4 60.3 80.3 100.1 re 60.7 200.2 80.3 40.4 re f",                               /* los dos empiezan en el mismo píxel */
    "q 20.3 20.3 200.2 230.2 re W n 10 60.4 80.3 100.2 re 180.2 200.3 90 40.4 re f Q", /* y con un recorte */
    "q 150 10 m 290 150 l 150 290 l 10 150 l h W n 60.2 60.2 80 100 re 180.2 200.2 50 40 re f Q",
    "18.4603 36.5172 3.2 5.485 re 98.7 36.5172 3.2 5.485 re 178.93 36.5172 3.2 5.485 re 259.16 36.5172 3.2 5.485 re f", /* con el mismo borde */
    "36.5172 18.4603 5.485 3.2 re 36.5172 98.7 5.485 3.2 re 36.5172 178.93 5.485 3.2 re 36.5172 259.16 5.485 3.2 re f*",
    "20.3 40.4 70.5 60.6 re f 180.3 190.4 70.5 60.6 re f",                             /* de uno en uno */
};

int main(void) {
    static uint8_t px[LADO * LADO * 4];
    const int n = (int)(sizeof(ESCENAS) / sizeof(*ESCENAS));
    pdf p = {0};
    pdf_arbol(&p, n, 4, 2);
    pdf_flujo(&p, "0 0 3 3 re f 1 0 0 rg 3 3 4 4 re f", 34,
              "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 7 7] /XStep 7.3 /YStep 7.1 /Resources << >>");
    for (int e = 0; e < n; e++) {
        texto t = {0};
        poner(&t, "/Pattern cs /P scn %s", ESCENAS[e]);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents %d 0 R /Resources << /Pattern << /P 3 0 R >> >> >>", 5 + 2 * e);
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t trozo[LADO * LADO * 4];
    for (int e = 0; e < n; e++) {
        dibujar_igual(d, e, LADO, px);
        for (int v = 2; v <= 8; v *= 2) { /* en v x v ventanas */
            const int c = LADO / v;
            int malas = 0, peor = 0;
            for (int k = 0; k < v * v; k++) {
                const int x0 = k % v * c, y0 = k / v * c;
                bp_render_opts o;
                memset(&o, 0, sizeof(o));
                o.num_threads = 1 << k % 4;
                o.use_viewport = 1;
                o.vx0 = (double)x0 / LADO;
                o.vx1 = (double)(x0 + c) / LADO;
                o.vy0 = (double)y0 / LADO;
                o.vy1 = (double)(y0 + c) / LADO;
                COMPROBAR(bp_render_page(d, e, c, c, &o, trozo) == 0, "escena %d: ventana %d de %d", e, k, v);
                for (int y = 0; y < c; y++) {
                    for (int i = 0; i < 4 * c; i++) {
                        const int z = abs(trozo[4 * y * c + i] - px[4 * ((y0 + y) * LADO + x0) + i]);
                        malas += z != 0;
                        if (z > peor) peor = z;
                    }
                }
            }
            COMPROBAR(malas == 0, "escena %d, %d x %d ventanas: %d bytes distintos, hasta %d niveles", e, v, v, malas, peor);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("mosaico_lados");
}
