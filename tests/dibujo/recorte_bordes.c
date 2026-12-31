/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de un recorte de muchas rayas onduladas, por ventanas (Kripta Studios; bp_rs_encajar, src/dibujo/kripta_recorte_suave_pinta.inc).
 * Con pocos bordes lleva su cobertura, y con muchos, la máscara. En una ventana las curvas que no se ven van resumidas, con menos
 * vértices: si se cuentan ésos, un recorte que en la página pasa del tope en la ventana no llega, y su borde sale de otra manera. Se
 * prueba con cada vez más rayas, a los dos lados del tope, derechas y giradas, y también rellenando con un patrón. Con la máscara, un píxel
 * cubierto justo a medias puede caer a un lado o al otro al mover el origen: se admiten unos pocos (SUELTOS). */
#include "prueba.h"

enum { LADO = 600, PARTES = 4, VENTANA = LADO / PARTES, PRIMERA = 40, PASO = 20, CUANTAS = 14, CLASES = 3, PAGINAS = CUANTAS * CLASES, SUELTOS = 8 };

static void rayas(texto *t, int n) {
    unsigned s = 12345u;
    for (int i = 0; i < n; i++) {
        double v[4];
        for (int k = 0; k < 4; k++) {
            s = s * 1103515245u + 12345u;
            v[k] = (double)(s >> 16 & 0x3fffu) / 16384.0;
        }
        const double x = 500.0 * v[0], y = 60.0 + 480.0 * v[1], w = 90.0 + 90.0 * v[2], h = 60.0 + 70.0 * v[3], g = 0.6 + 0.1 * (i % 9);
        poner(t, "%.3f %.3f m %.3f %.3f %.3f %.3f %.3f %.3f c %.3f %.3f l %.3f %.3f %.3f %.3f %.3f %.3f c h\n", x, y, x + w / 3, y + h,
              x + 2 * w / 3, y - h, x + w, y, x + w, y + g, x + 2 * w / 3, y - h + g, x + w / 3, y + h + g, x, y + g);
    }
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        const int clase = i % CLASES;
        texto t = {0};
        poner(&t, ".95 1 .95 rg 0 0 600 600 re f\nq\n%s", clase == 1 ? "0 1 -1 0 600 0 cm\n" : "");
        rayas(&t, PRIMERA + PASO * (i / CLASES));
        poner(&t, "W n\n%s 0 0 600 600 re f\nQ\n", clase == 2 ? "/Pattern cs /P scn" : ".2 .1 .6 rg");
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents %d 0 R /Resources << /Pattern << /P %d 0 R >> >> >>",
                   4 + 2 * i, 3 + 2 * PAGINAS);
        pdf_flujo(&p, t.b, t.n, "%s", "");
        free(t.b);
    }
    static const char celda[] = ".8 .3 0 rg 0 0 9 9 re f 0 .4 .4 rg 2 2 4 4 re f";
    pdf_flujo(&p, celda, sizeof(celda) - 1, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 9 9] /XStep 9 /YStep 9 "
                                            "/Resources << >>");
    pdf_acabar(&p);
    static uint8_t entera[LADO * LADO * 4], una[VENTANA * VENTANA * 4];
    bp_doc *d = pdf_abrir(&p);
    int mal = 0;
    for (int i = 0; i < PAGINAS; i++) {
        dibujar(d, i, LADO, LADO, 1, entera);
        int distintos = 0, mayor = 0; /* píxeles a más de un nivel, y cuánto */
        for (int v = 0; v < PARTES * PARTES; v++) {
            const int vx = v % PARTES * VENTANA, vy = v / PARTES * VENTANA;
            bp_render_opts o;
            memset(&o, 0, sizeof(o));
            o.num_threads = v % 2 ? 8 : 1;
            o.use_viewport = 1;
            o.vx0 = (double)vx / LADO;
            o.vx1 = (double)(vx + VENTANA) / LADO;
            o.vy0 = (double)vy / LADO;
            o.vy1 = (double)(vy + VENTANA) / LADO;
            COMPROBAR(bp_render_page(d, i, VENTANA, VENTANA, &o, una) == 0, "página %d: no dibuja la ventana %d", i + 1, v);
            for (int y = 0; y < VENTANA; y++) {
                const uint8_t *a = entera + ((size_t)(vy + y) * LADO + (size_t)vx) * 4, *b = una + (size_t)y * VENTANA * 4;
                for (int k = 0; k < VENTANA; k++) {
                    int z = 0;
                    for (int c = 4 * k; c < 4 * k + 4; c++) z = abs(a[c] - b[c]) > z ? abs(a[c] - b[c]) : z;
                    distintos += z > 1;
                    mayor = z > mayor ? z : mayor;
                }
            }
        }
        mal += distintos > SUELTOS;
        COMPROBAR(distintos <= SUELTOS, "página %d (%d rayas, clase %d): %d píxeles distintos por ventanas, hasta %d niveles", i + 1,
                  PRIMERA + PASO * (i / CLASES), i % CLASES, distintos, mayor);
    }
    printf("%d páginas, %d distintas por ventanas\n", PAGINAS, mal);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("recorte_bordes");
}
