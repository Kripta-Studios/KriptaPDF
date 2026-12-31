/* SPDX-License-Identifier: AGPL-3.0-only */
/* Cajas de sentidos contrarios en un mismo relleno, por ventanas (Kripta Studios; bp_caja_sentido, src/contenido/bp_render.c). Con la regla no nula,
 * donde se pisan dos de sentidos contrarios no se pinta: van por el trayecto y no por el lote de cajas, que redondea a dieciseisavos de
 * píxel. Una ventana en la que solo se ven las de un sentido tiene que ir por donde va la página. */
#include "prueba.h"

enum { LADO = 600, PARTES = 4, VENTANA = LADO / PARTES, PAGINAS = 48, HILERAS = 9 };

/* La clase da los sentidos: todas iguales, una contraria (la primera, la última) o alternas. Con `re` o con m y l. */
static void escribir(texto *t, int i) {
    unsigned s = 977u * (unsigned)i + 5u;
    const int clase = i % 4, manera = i / 4 % 2, cuantas = 2 + i / 8;
    poner(t, "1 g 0 0 600 600 re f %s", i % 3 == 2 ? "0 1 -1 0 600 0 cm " : "");
    for (int f = 0; f < HILERAS; f++) {
        poner(t, ".%d .2 .7 rg ", f);
        for (int k = 0; k < cuantas; k++) {
            double v[4];
            for (int j = 0; j < 4; j++) {
                s = s * 1103515245u + 12345u;
                v[j] = (double)(s >> 16 & 0x3fffu) / 16384.0;
            }
            const bool contraria = clase == 1 ? k == 0 : clase == 2 ? k == cuantas - 1 : clase == 3 && k % 2;
            const double x = 560.0 * v[0], y = 12.0 + 64.0 * f + 20.0 * v[1], w = 0.3 + 30.0 * v[2], h = 0.3 + 30.0 * v[3];
            if (!manera) poner(t, "%.4f %.4f %.4f %.4f re ", contraria ? x + w : x, y, contraria ? -w : w, h);
            else if (contraria) poner(t, "%.4f %.4f m %.4f %.4f l %.4f %.4f l %.4f %.4f l h ", x, y, x, y + h, x + w, y + h, x + w, y);
            else poner(t, "%.4f %.4f m %.4f %.4f l %.4f %.4f l %.4f %.4f l h ", x, y, x + w, y, x + w, y + h, x, y + h);
        }
        poner(t, "f ");
    }
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        escribir(&t, i);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents %d 0 R /Resources << >> >>", 4 + 2 * i);
        pdf_flujo(&p, t.b, t.n, "%s", "");
        free(t.b);
    }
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
        mal += distintos > 0;
        COMPROBAR(distintos == 0, "página %d (clase %d): %d píxeles distintos por ventanas, hasta %d niveles", i + 1, i % 4, distintos, mayor);
    }
    printf("%d páginas, %d distintas por ventanas\n", PAGINAS, mal);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("cajas_sentidos");
}
