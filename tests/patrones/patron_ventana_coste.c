/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una ventana que cae dentro de una sola repetición de la celda de un mosaico pinta lo que ve de ella, y no la celda entera: pedir la página
 * por ventanas pequeñas no puede costar como pintarla entera en cada una. Y sale como en la página. La celda, de 490 píxeles, lleva un degradado
 * y su /BBox es mucho mayor que el paso, así que en cada punto se pisan decenas de celdas. Hay dos rellenos distintos con el mismo patrón. */
#include "prueba.h"
#include <time.h>

enum { LADO = 512, N = 16, PARTE = LADO / N, VECES = 5 };

static double cpu(void) { return (double)clock() / CLOCKS_PER_SEC; }

/* Lo menos que cuesta de VECES dibujar la página, o su ventana v si v >= 0. Se abre cada vez: nada queda hecho de antes. */
static double coste(const pdf *p, int v, uint8_t *px) {
    double menos = 1e9;
    for (int i = 0; i < VECES; i++) {
        bp_doc *d = pdf_abrir(p);
        bp_render_opts o = {0};
        o.num_threads = 1;
        if (v >= 0) {
            o.use_viewport = 1;
            o.vx0 = (double)(v % N) / N;
            o.vy0 = (double)(v / N) / N;
            o.vx1 = o.vx0 + 1.0 / N;
            o.vy1 = o.vy0 + 1.0 / N;
        }
        const int lado = v >= 0 ? PARTE : LADO;
        const double t = cpu();
        COMPROBAR(bp_render_page(d, 0, lado, lado, &o, px) == 0, "ventana %d: no se dibuja", v);
        const double e = cpu() - t;
        if (e < menos) menos = e;
        bp_close(d);
    }
    return menos;
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Pattern << /P 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, "/Pattern cs /P scn 0 0 512 512 re f 3 5 500 501 re f");
    pdf_flujo(&p, "/S sh", 5, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 3400 3400] /XStep 490 /YStep 490 /Resources << /Shading"
              " << /S << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 3400 1700] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1]"
              " /C0 [1 0 0] /C1 [0 1 1] /N 1 >> >> >> >>");
    pdf_acabar(&p);
    uint8_t *px = (uint8_t *)malloc((size_t)LADO * LADO * 4u), *trozo = (uint8_t *)malloc((size_t)PARTE * PARTE * 4u);
    const double toda = coste(&p, -1, px);
    /* en el centro; cerca de una esquina; y en la última columna, que lleva dentro la junta de dos celdas, x = 490 */
    const int cuales[3] = {N / 2 * N + N / 2, 3 * N + 2, N / 2 * N + N - 1};
    for (int i = 0; i < 3; i++) {
        const int v = cuales[i], x0 = v % N * PARTE, y0 = v / N * PARTE;
        const double una = coste(&p, v, trozo);
        int mayor = 0;
        for (int y = 0; y < PARTE; y++) {
            for (int k = 0; k < PARTE * 4; k++) {
                const int e = abs((int)trozo[y * PARTE * 4 + k] - (int)px[((y0 + y) * LADO + x0) * 4 + k]);
                if (e > mayor) mayor = e;
            }
        }
        COMPROBAR(mayor <= 1, "ventana %d: hasta %d niveles distinta de la página", v, mayor);
        COMPROBAR(una * 3.0 < toda, "ventana %d: %.2f ms, y la página entera, %.2f", v, una * 1e3, toda * 1e3);
    }
    free(px);
    free(trozo);
    pdf_liberar(&p);
    return resultado("patron_ventana_coste");
}
