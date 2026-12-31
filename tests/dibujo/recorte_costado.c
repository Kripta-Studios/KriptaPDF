/* SPDX-License-Identifier: AGPL-3.0-only */
/* Dos recortes seguidos con el borde oblicuo, por ventanas (Kripta Studios; bp_rs_costado, src/dibujo/kripta_recorte_suave_pinta.inc). Si la
 * cobertura de los dos crece hacia el mismo lado, cubren la misma parte del píxel; si no, son piezas contiguas. En la primera y en la última
 * columna de una ventana hace falta la cobertura de la vecina, que no se ve: si se repite la suya, sale otro lado y otro color. Con ventanas
 * estrechas hay muchas de esas columnas. */
#include "prueba.h"

enum { LADO = 400, ANCHO = 20, PAGINAS = 12 };

static void triangulos(texto *t, int i, double dx, double dy) {
    for (int k = 0; k < 14; k++) {
        const double x = 12.3 + 27.7 * k + dx, y = 20.7 + 3.1 * k + dy, g = 6.0 + 2.3 * (i % 6);
        poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l h ", x, y, x + g, y + 330.0, x + g + 9.0 + k % 4, y + 11.0 * (i % 5));
    }
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        poner(&t, "1 1 .9 rg 0 0 400 400 re f /Pattern cs ");
        for (int k = 0; k < 3; k++) { /* el segundo, junto al primero o casi encima */
            poner(&t, "q ");
            triangulos(&t, i, k * (i % 2 ? 0.27 : 3.4), k * (i % 3 ? 0.0 : 0.4));
            poner(&t, "W n /P%d scn 0 0 400 400 re f Q ", k);
        }
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents %d 0 R /Resources << /Pattern << /P0 %d 0 R /P1 %d 0 R /P2 %d 0 R >> >> >>",
                   4 + 2 * i, 3 + 2 * PAGINAS, 4 + 2 * PAGINAS, 5 + 2 * PAGINAS);
        pdf_flujo(&p, t.b, t.n, "%s", "");
        free(t.b);
    }
    static const char *const color[3] = {".8 .1 0", "0 .2 .8", "0 .5 .1"};
    for (int k = 0; k < 3; k++) {
        texto t = {0};
        poner(&t, "%s rg 0 0 40 40 re f", color[k]);
        pdf_flujo(&p, t.b, t.n, "%s", "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 40 40] /XStep 40 /YStep 40 /Resources << >>");
        free(t.b);
    }
    pdf_acabar(&p);
    static uint8_t entera[LADO * LADO * 4], una[ANCHO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    int mal = 0;
    for (int i = 0; i < PAGINAS; i++) {
        dibujar(d, i, LADO, LADO, 1, entera);
        int distintos = 0, mayor = 0; /* píxeles a más de un nivel, y cuánto */
        for (int v = 0; v < LADO / ANCHO; v++) {
            bp_render_opts o;
            memset(&o, 0, sizeof(o));
            o.num_threads = v % 2 ? 8 : 1;
            o.use_viewport = 1;
            o.vx0 = (double)(v * ANCHO) / LADO;
            o.vx1 = (double)((v + 1) * ANCHO) / LADO;
            o.vy1 = 1.0;
            COMPROBAR(bp_render_page(d, i, ANCHO, LADO, &o, una) == 0, "página %d: no dibuja la ventana %d", i + 1, v);
            for (int y = 0; y < LADO; y++) {
                const uint8_t *a = entera + ((size_t)y * LADO + (size_t)(v * ANCHO)) * 4, *b = una + (size_t)y * ANCHO * 4;
                for (int k = 0; k < ANCHO; k++) {
                    int z = 0;
                    for (int c = 4 * k; c < 4 * k + 4; c++) z = abs(a[c] - b[c]) > z ? abs(a[c] - b[c]) : z;
                    distintos += z > 1;
                    mayor = z > mayor ? z : mayor;
                }
            }
        }
        mal += distintos > 0;
        COMPROBAR(distintos == 0, "página %d: %d píxeles distintos por ventanas, hasta %d niveles", i + 1, distintos, mayor);
    }
    printf("%d páginas, %d distintas por ventanas\n", PAGINAS, mal);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("recorte_costado");
}
