/* SPDX-License-Identifier: AGPL-3.0-only */
/* La cobertura de un recorte, igual en la página y en sus ventanas (Kripta Studios; bp_rs_cobertura). Cada ventana la calculaba desde su
 * esquina, y con otro redondeo salía un nivel distinta aquí y allá: con ella se decide qué cubre entero, qué es fino y hacia dónde crece un
 * borde, y un nivel bastaba para que un píxel saliera pintado en la página y en blanco en la ventana. Lo pintado dentro tiene que salir
 * igual, byte a byte, por ventanas y con cualquier número de hilos. */
#include "prueba.h"

enum { LADO = 400, ESCENAS = 24 };

static double azar(uint32_t *s) { /* entre 0 y 1 */
    *s = *s * 1664525u + 1013904223u;
    return (double)(*s >> 8) / 16777216.0;
}

/* Rayas onduladas: lados oblicuos que se cruzan con cualquier ángulo. */
static void ondas(texto *t, uint32_t *s, int n, double grueso) {
    for (int i = 0; i < n; i++) {
        const double x = 180 * azar(s), y = 200 * azar(s), l = 20 + 60 * azar(s), d = 25 * azar(s) - 12, g = grueso * (0.2 + azar(s));
        poner(t, "%.4f %.4f m %.4f %.4f %.4f %.4f %.4f %.4f c %.4f %.4f l %.4f %.4f %.4f %.4f %.4f %.4f c h ", x, y, x + l / 3, y + d, x + 2 * l / 3,
              y - d, x + l, y, x + l, y + g, x + 2 * l / 3, y - d + g, x + l / 3, y + d + g, x, y + g);
    }
}

/* Círculos de menos de un píxel a varios. */
static void circulos(texto *t, uint32_t *s, int n) {
    for (int i = 0; i < n; i++) {
        const double x = 200 * azar(s), y = 200 * azar(s), r = i % 2 ? 0.2 + 0.4 * azar(s) : 2 + 7 * azar(s), k = 0.5523 * r;
        poner(t, "%.3f %.3f m %.3f %.3f %.3f %.3f %.3f %.3f c %.3f %.3f %.3f %.3f %.3f %.3f c ", x + r, y, x + r, y + k, x + k, y + r, x, y + r, x - k, y + r,
              x - r, y + k, x - r, y);
        poner(t, "%.3f %.3f %.3f %.3f %.3f %.3f c %.3f %.3f %.3f %.3f %.3f %.3f c h ", x - r, y - k, x - k, y - r, x, y - r, x + k, y - r, x + r, y - k, x + r, y);
    }
}

static void escena(texto *t, int e) {
    uint32_t s = 7919u * (uint32_t)(e + 1);
    const char *const regla = e % 2 ? "W* n" : "W n";
    if (e % 4 == 3) {
        poner(t, "q ");
        circulos(t, &s, e % 8 == 3 ? 60 : 900);
        poner(t, "%s 0 0 200 200 re f Q ", regla);
        return;
    }
    for (int k = 0; k < 3; k++) { /* varios seguidos: cada uno mira lo que dejó el de antes en el mismo píxel */
        poner(t, "q %.2f %.2f %.2f rg ", azar(&s), azar(&s), azar(&s));
        ondas(t, &s, 12 + 4 * e, e % 4 == 2 ? 0.5 : 6.0);
        poner(t, "%s 0 0 200 200 re f Q ", regla);
    }
}

int main(void) {
    static uint8_t px[LADO * LADO * 4], trozo[LADO * LADO * 4];
    for (int e = 0; e < ESCENAS; e++) {
        texto t = {0};
        escena(&t, e);
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R /Resources << >> >>");
        pdf_contenido(&p, t.b);
        free(t.b);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        dibujar_igual(d, 0, LADO, px);
        for (int n = 2; n <= 5; n++) { /* en n x n ventanas */
            const int c = LADO / n;
            int malas = 0, peor = 0;
            for (int k = 0; k < n * n; k++) {
                const int x0 = k % n * c, y0 = k / n * c;
                bp_render_opts o;
                memset(&o, 0, sizeof(o));
                o.num_threads = 1 << k % 4;
                o.use_viewport = 1;
                o.vx0 = (double)x0 / LADO;
                o.vx1 = (double)(x0 + c) / LADO;
                o.vy0 = (double)y0 / LADO;
                o.vy1 = (double)(y0 + c) / LADO;
                COMPROBAR(bp_render_page(d, 0, c, c, &o, trozo) == 0, "escena %d: ventana %d de %d", e, k, n);
                for (int y = 0; y < c; y++) {
                    for (int i = 0; i < 4 * c; i++) {
                        const int z = abs(trozo[4 * y * c + i] - px[4 * ((y0 + y) * LADO + x0) + i]);
                        malas += z != 0;
                        if (z > peor) peor = z;
                    }
                }
            }
            COMPROBAR(malas == 0, "escena %d, %d x %d ventanas: %d bytes distintos, hasta %d niveles", e, n, n, malas, peor);
        }
        bp_close(d);
        pdf_liberar(&p);
    }
    return resultado("recorte_empates");
}
