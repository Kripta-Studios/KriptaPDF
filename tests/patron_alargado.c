/* SPDX-License-Identifier: AGPL-3.0-only */
/* Mosaicos de celda mucho más estrecha que un píxel y muy larga (Kripta Studios; ISO 32000-1, 8.7.3). Repetida, la celda da bandas de
 * 20 píxeles, y se tienen que ver: a la media de la celda solo se llega si ninguno de sus dos lados se ve. Con varios giros, con la celda
 * de pie y tumbada, justa y pisando a sus vecinas, y hecha con un rectángulo, con un polígono y con una raya. Y lo mismo si es otro mosaico
 * el que se pinta con ella. Dos celdas miden 10.000 y 20.000 píxeles de largo: la segunda no cabe
 * en ninguna superficie y sale con su media, pero igual en una ventana que en la página. */
#include "prueba.h"

#include <math.h>

enum { LADO = 200, GIROS = 5, CELDAS = 9, TROZO = 50 };

static const struct { const char *caja, *pasos, *dibujo; int tumbada; double paso, ini, fin; } celda[CELDAS] = {
    {"-.3 0 .6 40", "/XStep .3 /YStep 40", "0 0 1 rg -.3 0 .9 20 re f", 0, 40, 0, 20},
    {"0 0 .02 40", "/XStep .02 /YStep 40", "0 0 1 rg 0 0 .02 20 re f", 0, 40, 0, 20},
    {"0 -.3 40 .6", "/XStep 40 /YStep .3", "0 0 1 rg 0 -.3 20 .9 re f", 1, 40, 0, 20},
    {"-.3 0 .6 40", "/XStep .3 /YStep 40", "0 0 1 rg -.3 0 m .6 0 l .6 19 l .3 20 l -.3 20 l h f", 0, 40, 0, 20},
    {"-.3 0 .6 40", "/XStep .3 /YStep 40", "0 0 1 RG 20 w -.3 10 m .6 10 l S", 0, 40, 0, 20},
    {"-.6 0 1.2 40", "/XStep .6 /YStep 40", "0 0 1 rg -.6 0 .9 20 re f 0 0 .9 20 re f", 0, 40, 0, 20},
    {"-.3 0 .6 40", "/XStep .3 /YStep 40", "0 0 1 rg -.3 0 .9 20 re f", 0, 40, 0, 20}, /* dentro de otro: DENTRO */
    {"0 0 .3 10000", "/XStep .3 /YStep 10000", "0 0 1 rg -.3 60 .9 5000 re f", 0, 10000, 60, 5060},
    {"0 0 .3 20000", "/XStep .3 /YStep 20000", "0 0 1 rg -.3 60 .9 9000 re f", 0, 20000, -1, -1},
};
enum { DENTRO = 6 };
static const double giro[GIROS] = {0, 30, 45, 90, 123};

int main(void) {
    pdf p = {0};
    const int n = GIROS * CELDAS;
    pdf_arbol(&p, n, 3, 1);
    for (int i = 0; i < n; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /Pattern << /P %d 0 R >> >> >>",
                   LADO, LADO, 3 + n, i / GIROS == DENTRO ? 4 + 2 * n + i % GIROS : 4 + n + i);
    }
    pdf_contenido(&p, "1 1 0 rg 0 0 200 200 re f /Pattern cs /P scn 0 0 200 200 re f");
    for (int i = 0; i < n; i++) {
        const int c = i / GIROS;
        const double r = giro[i % GIROS] * acos(-1.0) / 180.0;
        char dic[400];
        snprintf(dic, sizeof(dic), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [%s] %s /Resources << >>"
                 " /Matrix [%.7f %.7f %.7f %.7f 0 0]", celda[c].caja, celda[c].pasos, cos(r), sin(r), -sin(r), cos(r));
        pdf_flujo(&p, celda[c].dibujo, strlen(celda[c].dibujo), "%s", dic);
    }
    for (int i = 0; i < GIROS; i++) {
        const char *fuera = "/Pattern cs /Q scn 0 0 250 250 re f";
        char dic[400];
        snprintf(dic, sizeof(dic), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 250 250] /XStep 250 /YStep 250"
                 " /Resources << /Pattern << /Q %d 0 R >> >>", 4 + n + DENTRO * GIROS + i);
        pdf_flujo(&p, fuera, strlen(fuera), "%s", dic);
    }
    pdf_acabar(&p);

    bp_doc *doc = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    for (int i = 0; i < n; i++) {
        const int c = i / GIROS;
        const double r = giro[i % GIROS] * acos(-1.0) / 180.0;
        dibujar_igual(doc, i, LADO, px);
        int banda = 0, hueco = 0;
        for (int y = 0; y < LADO; y++) {
            for (int x = 0; x < LADO; x++) {
                const double a = x + 0.5, b = LADO - y - 0.5;
                double t = fmod(celda[c].tumbada ? cos(r) * a + sin(r) * b : cos(r) * b - sin(r) * a, celda[c].paso);
                if (t < 0.0) t += celda[c].paso;
                const uint8_t *q = px + (y * LADO + x) * 4;
                if (t > celda[c].ini + 2.0 && t < celda[c].fin - 2.0) banda += q[0] > 2 || q[1] > 2 || q[2] < 253;
                if ((t > 2.0 && t < celda[c].ini - 2.0) || (celda[c].fin > 0.0 && t > celda[c].fin + 2.0 && t < celda[c].paso - 2.0)) hueco += q[0] < 253 || q[1] < 253 || q[2] > 2;
            }
        }
        COMPROBAR(banda == 0 && hueco == 0, "celda %d, giro %g: %d píxeles mal en las bandas y %d entre ellas", c, giro[i % GIROS], banda, hueco);
        int distintos = 0;
        for (int k = 0; k < LADO / TROZO * (LADO / TROZO); k++) {
            const int x = k % (LADO / TROZO), y = k / (LADO / TROZO);
            static uint8_t v[TROZO * TROZO * 4];
            bp_render_opts o = {0};
            o.num_threads = 1;
            o.use_viewport = 1;
            o.vx0 = (double)(x * TROZO) / LADO; o.vx1 = (double)((x + 1) * TROZO) / LADO;
            o.vy0 = (double)(y * TROZO) / LADO; o.vy1 = (double)((y + 1) * TROZO) / LADO;
            bp_render_page(doc, i, TROZO, TROZO, &o, v);
            for (int f = 0; f < TROZO; f++) {
                distintos += memcmp(v + f * TROZO * 4, px + ((y * TROZO + f) * LADO + x * TROZO) * 4, TROZO * 4) != 0;
            }
        }
        COMPROBAR(distintos == 0, "celda %d, giro %g: por trozos, %d filas distintas", c, giro[i % GIROS], distintos);
    }
    bp_close(doc);
    pdf_liberar(&p);
    return resultado("patron_alargado");
}
