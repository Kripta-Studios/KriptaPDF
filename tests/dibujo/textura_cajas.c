/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la textura de un formulario que se dibuja en una página y sirve en otra de otro tamaño, o en una ventana (Kripta Studios;
 * bp_vt_aparte, src/contenido/kripta_ventana.inc). Lleva dentro un recorte en zigzag, un sombreado y rellenos: su borde va suave o a escalones según
 * cuánto borde hay para lo que ocupa, y eso no puede depender de la página que se dibujó antes. Cada dibujo, como en un documento recién
 * abierto; y la ventana, con un formulario o con la celda de un patrón, como el trozo de la página. */
#include "bp_internal.h"
#include "prueba.h"

#define CUENTA(v) ((int)(sizeof(v) / sizeof((v)[0])))
enum { PAGS = 4, ALTO = 560, MAYOR = 600, PUNTAS = 5, BYTES = MAYOR * ALTO * 4 };
static const int ancho[PAGS] = {600, 150, 330, 600};

/* Lo que se dibuja: una página entera, o una ventana de ella. */
static const struct { int pag; double v[4]; } vista[] = {
    {0, {0, 0, 1, 1}}, {1, {0, 0, 1, 1}}, {2, {0, 0, 1, 1}}, {3, {0, 0, 1, 1}},
    {0, {.25, .25, .75, .75}}, {0, {0, .5, .25, 1}}, {2, {0, .25, 1, .5}}, {3, {.25, .25, .75, .75}}, {3, {.5, 0, 1, .5}},
};

static void dibujo(bp_doc *d, int k, int hilos, uint8_t *px, int *w, int *h) {
    const double *v = vista[k].v;
    const int W = ancho[vista[k].pag];
    *w = (int)((v[2] - v[0]) * W + .5);
    *h = (int)((v[3] - v[1]) * ALTO + .5);
    bp_render_opts o;
    memset(&o, 0, sizeof(o));
    o.num_threads = hilos;
    o.use_viewport = *w != W || *h != ALTO;
    o.vx0 = v[0];
    o.vy0 = v[1];
    o.vx1 = v[2];
    o.vy1 = v[3];
    COMPROBAR(bp_render_page(d, vista[k].pag, *w, *h, &o, px) == 0, "no se dibuja la vista %d", k);
}

static void zigzag(texto *t, int puntas, double x, double y, double paso, double alto) {
    poner(t, "%.2f %.2f m ", x, y);
    for (int i = 0; i < puntas; i++)
        poner(t, "%.2f %.2f l %.2f %.2f l ", x + paso * (i + .5), y + alto, x + paso * (i + 1), y + .7 * (i % 3));
    poner(t, "%.2f %.2f l %.2f %.2f l h ", x + paso * puntas, y - 5, x, y - 5);
}

int main(void) {
    pdf p = {0};
    const int obj = 3 + 2 * PAGS, formas = PUNTAS;
    pdf_arbol(&p, PAGS, 3, 2);
    for (int i = 0; i < PAGS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /A %d 0 R /B %d 0 R "
                       "/C %d 0 R /D %d 0 R /E %d 0 R >> /Pattern << /P %d 0 R >> >> >>", ancho[i], ALTO, 4 + 2 * i, obj, obj + 1, obj + 2,
                   obj + 3, obj + 4, obj + formas);
        texto t = {0};
        if (i == 3) poner(&t, "/Pattern cs /P scn 10 10 560 540 re f");
        for (int k = 0; i < 3 && k < 2 * formas; k++) poner(&t, "q 1 0 0 1 %d.3 %d.6 cm /%c Do Q ", 4 + k % 2 * 90, 5 + k * 47, 'A' + k % formas);
        pdf_flujo(&p, t.b, t.n, "%s", "");
        free(t.b);
    }
    for (int k = 0; k <= formas; k++) { /* cada vez con más puntas; la última, la celda */
        texto t = {0};
        poner(&t, "q ");
        zigzag(&t, k == formas ? 14 : 8 + 3 * k, 6.3, 12.4, 180.0 / (k == formas ? 14 : 8 + 3 * k), 180.0);
        poner(&t, "W n /S sh .%d .4 .2 rg 20 60 90 50 re f Q .1 .2 .%d rg 150 20 m 190 25 l 170 60 l f", k, k);
        pdf_flujo(&p, t.b, t.n, "%s /BBox [0 0 200 200] /Resources << /Shading << /S %d 0 R >> >>", k < formas ? "/Type /XObject /Subtype /Form" :
                  "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /XStep 205 /YStep 203 /Matrix [1 0 0 1 3.3 4.7]", obj + formas + 1);
        free(t.b);
    }
    pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 200 60] /Extend [true true] /Function << /FunctionType 2 "
                   "/Domain [0 1] /C0 [.9 .1 .1] /C1 [.1 .2 .9] /N 1 >> >>");
    pdf_acabar(&p);
    static uint8_t sola[CUENTA(vista)][BYTES], otra[BYTES];
    int w, h, distintas = 0;
    for (int k = 0; k < CUENTA(vista); k++) {
        bp_doc *d = pdf_abrir(&p);
        dibujo(d, k, 1, sola[k], &w, &h);
        bp_close(d);
    }
    for (int k = PAGS; k < CUENTA(vista); k++) {
        const int W = ancho[vista[k].pag], x0 = (int)(vista[k].v[0] * W + .5), y0 = (int)(vista[k].v[1] * ALTO + .5);
        w = (int)((vista[k].v[2] - vista[k].v[0]) * W + .5);
        h = (int)((vista[k].v[3] - vista[k].v[1]) * ALTO + .5);
        int mayor = 0;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w * 4; x++) {
                const int e = abs(sola[k][y * w * 4 + x] - sola[vista[k].pag][((y0 + y) * W + x0) * 4 + x]);
                mayor = e > mayor ? e : mayor;
            }
        COMPROBAR(mayor <= 3, "la vista %d se aparta %d niveles de la página", k, mayor);
    }
    for (int hilos = 1; hilos <= 8; hilos *= 8) {
        for (int a = 0; a < CUENTA(vista); a++) {
            for (int b = 0; b < CUENTA(vista); b++) {
                bp_doc *d = pdf_abrir(&p);
                dibujo(d, a, hilos, otra, &w, &h);
                dibujo(d, b, hilos, otra, &w, &h);
                bp_close(d);
                int n = 0;
                for (int i = 0; i < w * h * 4; i++) n += otra[i] != sola[b][i];
                distintas += n > 0;
                COMPROBAR(n == 0, "con %d hilos, la vista %d tras la %d: %d bytes distintos", hilos, b, a, n);
            }
        }
    }
    printf("%d vistas, %d parejas distintas\n", CUENTA(vista), distintas);
    pdf_liberar(&p);
    return resultado("textura_cajas");
}
