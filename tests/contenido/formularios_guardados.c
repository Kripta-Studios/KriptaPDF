/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la caja que se guarda con cada textura de formulario (Kripta Studios; bp_tex_marcar): colocar una textura casi vacía recorriendo
 * solo lo que tiene pintado da los mismos bytes que recorrerla entera, y cuesta mucho menos. La referencia es el mismo formulario con dos
 * marcas en esquinas opuestas, que hacen que su caja sea toda la textura; el recorte de la página las deja fuera. Sin marcas, ese mismo
 * objeto cae fuera de la /BBox. Con el color heredado, con el propio, dentro de otro formulario, en grupos, giradas, reducidas, y la
 * segunda vez, ya guardadas. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <time.h>

enum { W = 408, H = 576, BYTES = W * H * 4 };
static uint8_t entera[BYTES], caja[BYTES];

static const char *const dentro[] = {
    "150 200 9 7 re f",
    "0 .4 .9 rg 150.3 200.6 60 1 re f 3 w 160 300 m 190 340 l S",
    "/A gs 100 400 30 30 re f 120 180 30 30 re f",
    "q .9 .3 -.3 .9 60 40 cm 100 200 40 6 re f Q",
    "200 288 .4 .4 re f",
    "",
};

static const char *const fuera[] = {
    "70 70 268 436 re W n 1 0 0 rg /F Do 0 .6 0 rg q 1 0 0 1 1.3 2.6 cm /F Do Q q 1 0 0 1 3.9 .4 cm /F Do Q",
    "70 70 268 436 re W n .2 .1 .8 rg q .8 .2 -.2 .8 30 5 cm /F Do Q q 1 0 0 1 2 0 cm q .8 .2 -.2 .8 30 5 cm /F Do Q Q",
    "20 20 90 140 re W n .7 g q .3 0 0 .3 9.4 9.3 cm /F Do Q q .3 0 0 .3 10.1 9.9 cm /F Do Q",
    "1 .5 0 rg q 1.7 0 0 1.7 -80.2 -60.4 cm /F Do /F Do Q",
    "70 70 268 436 re W n .5 0 .5 rg /D Do 1 0 0 1 4 4 cm /D Do 0 0 1 rg /D Do",
    "70 70 268 436 re W n .5 0 .5 rg /A gs /E Do q -1 0 0 1 408 0 cm /E Do Q",
    "20 20 90 140 re W n 0 .3 .9 rg /A gs q .3 0 0 .3 9.4 9.3 cm /D Do 1 0 0 1 2 1 cm /D Do .9 .3 0 rg /D Do Q", /* por franjas */
    "15 15 60 90 re W n 0 .3 .9 rg q .2 0 0 .2 9.4 9.3 cm /H Do 1 0 0 1 2 1 cm /H Do .9 .3 0 rg /H Do Q", /* y con las capas aplazadas */
    /* un formulario alargado que coloca otro más alto, y otro que coloca uno más ancho, con dos hilos o más aplazados */
    "0 .3 .9 rg /P Do .9 .3 0 rg q 1.3 0 0 1.3 20 90 cm /P Do Q q .7 0 0 .7 9.5 300.5 cm /P Do Q",
    ".6 .1 .4 rg /Q Do 0 .5 .1 rg q 1.2 0 0 1.2 90 20 cm /Q Do Q q .6 0 0 .6 300.5 9.5 cm /Q Do Q",
    "20 20 40 60 re W n .1 .5 .2 rg q .17 .02 -.02 .17 9.4 9.3 cm /E Do Q q .17 0 0 .17 9.4 9.3 cm /D Do Q",
};

static void hacer(pdf *p, const char *pagina, const char *c, const char *claves, bool marcas) {
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 408 576] /Contents 4 0 R /Resources 5 0 R >>");
    pdf_contenido(p, pagina);
    pdf_objeto(p, "<< /XObject << /F 6 0 R /D 7 0 R /E 8 0 R /H 9 0 R /P 10 0 R /Q 11 0 R /S 12 0 R >> /ExtGState << /A << /ca .5 /CA .4 /BM /Multiply >> /B << /ca .5 /CA .5 >> >> >>");
    static const char *const otros[] = {"q 1 0 0 1 .7 .2 cm /F Do Q /F Do", "/F Do 0 0 1 rg 200 220 5 5 re f", "/A gs /F Do q 1 0 0 1 2.3 1.6 cm /F Do Q"};
    for (int i = 0; i < 4; i++) {
        texto t = {0};
        if (i > 0) poner(&t, "%s", otros[i - 1]);
        else poner(&t, "%s%s", marcas ? "0 0 3 3 re 405 573 3 3 re f " : "-9 -9 3 3 re 500 700 3 3 re f ", c);
        pdf_flujo(p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 408 576] %s /Resources 5 0 R",
                  i % 2 == 1 ? "/Group << /S /Transparency /I true >>" : i == 2 ? "/Group << /S /Transparency >>" : claves);
        free(t.b);
    }
    /* /S es /F con una /BBox menor; sus marcas caen fuera de /P y de /Q */
    static const char *const largos[][2] = {{"q /B gs .392 .0796 -.0796 .392 7 -80 cm /S Do Q q /B gs .38 0 0 .38 83.4 -66.3 cm /S Do Q", "200 24"},
                                            {"q /B gs .392 .0796 -.0796 .392 -33 -30 cm /S Do Q q /B gs .38 0 0 .38 -45.6 74 cm /S Do Q", "24 200"}};
    for (int i = 0; i < 2; i++) {
        pdf_flujo(p, largos[i][0], strlen(largos[i][0]), "/Type /XObject /Subtype /Form /BBox [0 0 %s] %s /Resources 5 0 R", largos[i][1], claves);
    }
    texto s = {0};
    poner(&s, "%s%s", marcas ? "60 150 3 3 re 217 307 3 3 re f " : "0 0 3 3 re 300 400 3 3 re f ", c);
    pdf_flujo(p, s.b, s.n, "/Type /XObject /Subtype /Form /BBox [60 150 220 310] %s /Resources 5 0 R", claves);
    free(s.b);
    pdf_acabar(p);
}

/* Lo que tarda, en segundos de CPU, una página que coloca 300 veces el formulario con cuatro colores. */
static double coste(bool marcas) {
    texto t = {0};
    poner(&t, "70 70 268 436 re W n ");
    for (int i = 0; i < 300; i++) poner(&t, "%d %d 0 rg q 1 0 0 1 %d %d cm /F Do Q ", i & 1, i >> 1 & 1, i % 40, i / 40);
    pdf p = {0};
    hacer(&p, t.b, dentro[0], "/Group << /S /Transparency >>", marcas);
    bp_doc *d = pdf_abrir(&p);
    double menos = 1e9;
    for (int vez = 0; vez < 4; vez++) {
        const clock_t c = clock();
        dibujar(d, 0, W, H, 1, marcas ? entera : caja);
        const double s = (double)(clock() - c) / CLOCKS_PER_SEC;
        if (s < menos) menos = s;
    }
    bp_close(d);
    pdf_liberar(&p);
    free(t.b);
    return menos;
}

int main(void) {
    static const char *const claves[] = {"", "/Group << /S /Transparency >>", "/Group << /S /Transparency /I true >>"};
    for (size_t c = 0; c < sizeof(dentro) / sizeof(dentro[0]); c++) {
        for (size_t f = 0; f < sizeof(fuera) / sizeof(fuera[0]); f++) {
            for (size_t k = 0; k < 3; k++) {
                pdf a = {0}, b = {0};
                hacer(&a, fuera[f], dentro[c], claves[k], true);
                hacer(&b, fuera[f], dentro[c], claves[k], false);
                for (int hilos = 1; hilos <= 8; hilos *= SEGUN_SANEADOR(2, 2, 8)) { /* con TSan, 1 y 8 */
                    bp_doc *da = pdf_abrir(&a), *db = pdf_abrir(&b);
                    for (int vez = 0; vez < 2; vez++) {
                        dibujar(da, 0, W, H, hilos, entera);
                        dibujar(db, 0, W, H, hilos, caja);
                        int n = 0;
                        for (int i = 0; i < BYTES; i++) n += entera[i] != caja[i];
                        COMPROBAR(n == 0, "«%s» en «%s» (%s), %d hilos, vez %d: %d bytes distintos", dentro[c], fuera[f], claves[k], hilos,
                                  vez + 1, n);
                    }
                    bp_close(da);
                    bp_close(db);
                }
                pdf_liberar(&a);
                pdf_liberar(&b);
            }
        }
    }
    const double e = coste(true), s = coste(false);
    COMPROBAR(memcmp(entera, caja, BYTES) == 0, "las 300 veces no salen iguales con marcas y sin ellas");
    COMPROBAR(s * SEGUN_SANEADOR(2.0, 2.0, 1.5) < e, "colocar una textura casi vacía cuesta %.4f s, y entera, %.4f", s, e);
    return resultado("formularios_guardados");
}
