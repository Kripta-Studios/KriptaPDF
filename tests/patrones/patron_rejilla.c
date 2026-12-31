/* SPDX-License-Identifier: AGPL-3.0-only */
/* Celdas con miles de figuras (Kripta Studios; kripta_patron_rejilla.inc): cada muestra mira solo las de cerca, y el dibujo no
 * cambia.
 *  - Una pieza partida en miles de cuadros a tope sale como la pieza entera, sin rejilla entre ellos.
 *  - Las figuras que tapa una de encima no cambian nada, sean unas pocas o las que hacen falta para que haya rejilla.
 *  - La página sale igual con poca memoria (por bandas), y no cuesta sus píxeles por todas las figuras.
 *  - Una figura lejos de la celda no cambia nada ni la hace más lenta, y tampoco acaba tarde con todas amontonadas en una
 *    esquina o en una tira.
 * Sale con 0 si todo va bien. */
#include <math.h>
#include <time.h>

#include "prueba.h"

enum { LADO = 500 };
static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];

/* Todo lleno con el patrón de esa celda de 100 x 100; mib: memoria que se le deja (0, sin tope). */
static double relleno(const texto *celda, const char *matriz, int mib, uint8_t *px) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Pattern << /P 5 0 R >> >> >>",
               LADO, LADO);
    pdf_flujo(&p, "/Pattern cs /P scn 0 0 500 500 re f", 35, "%s", "");
    pdf_flujo(&p, celda->b, celda->n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100"
              " /YStep 100 /Matrix [%s] /Resources << >>", matriz);
    pdf_acabar(&p);
    char tope[16];
    snprintf(tope, sizeof(tope), "%d", mib);
#if defined(_WIN32)
    _putenv_s("KRET_PDF_MEM_MB", mib ? tope : "");
#else
    if (mib) setenv("KRET_PDF_MEM_MB", tope, 1);
    else unsetenv("KRET_PDF_MEM_MB");
#endif
    bp_doc *d = pdf_abrir(&p);
    const clock_t t0 = clock();
    dibujar(d, 0, LADO, LADO, 4, px);
    const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    bp_close(d);
    pdf_liberar(&p);
    return t;
}

static int peor(void) {
    int m = 0;
    for (int i = 0; i < LADO * LADO * 4; i++) {
        const int d = una[i] > otra[i] ? una[i] - otra[i] : otra[i] - una[i];
        if (d > m) m = d;
    }
    return m;
}

static double azar(unsigned *s) {
    *s = *s * 1103515245u + 12345u;
    return (double)(*s >> 16 & 0x7fff) / 32768.0;
}

/* n figuras al azar: triángulos, cuadros y rectas, unas con forma de aguja y otras grandes. */
static void figuras(texto *t, int n, unsigned s) {
    for (int i = 0; i < n; i++) {
        const double x = 90.0 * azar(&s), y = 90.0 * azar(&s), l = i % 40 == 0 ? 60.0 : 1.0 + 6.0 * azar(&s);
        const double w = fmin(l, 99.0 - x), h = fmin(l * (0.1 + azar(&s)), 99.0 - y);
        poner(t, "%.2f %.2f %.2f %s ", azar(&s), azar(&s), azar(&s), i % 3 == 2 ? "RG 0.7 w 1 J" : "rg");
        if (i % 3 == 0) poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l f ", x, y, x + w, y, x + w * azar(&s), y + h);
        else if (i % 3 == 1) poner(t, "%.3f %.3f %.3f %.3f re f ", x, y, w, h);
        else poner(t, "%.3f %.3f m %.3f %.3f l S ", x + 0.5, y + 0.5, x + 0.5 + 0.9 * w, y + 0.5 + 0.9 * h);
    }
}

int main(void) {
    static const char *matrices[] = {"1 0 0 1 0 0", "1.7 0 0 1.7 13.3 5.1", "0.9 0.35 -0.35 0.9 3 4", "0.31 0 0 0.31 0 0"};
    for (int m = 0; m < 4; m++) {
        texto entera = {0}, partida = {0};
        poner(&entera, "0 g 0 0 100 50 re f 25 50 25 25 re f");
        poner(&partida, "0 g ");
        for (int i = 0; i < 80 * 80; i++) {
            const double x = i % 80 * 1.25, y = i / 80 * 1.25;
            if (y < 50.0 || (y < 75.0 && x >= 25.0 && x < 50.0)) poner(&partida, "%g %g 1.25 1.25 re f ", x, y);
        }
        relleno(&entera, matrices[m], 0, una);
        const double t = relleno(&partida, matrices[m], 0, otra);
        /* por dentro: el borde de la pieza entera puede llevar su área y el de los cuadros, la de las muestras */
        int mal = 0, dentro = 0;
        for (int y = 1; y < LADO - 1; y++) {
            for (int x = 1; x < LADO - 1; x++) {
                int s = 0;
                for (int k = 0; k < 9; k++) s += una[4 * ((y + k / 3 - 1) * LADO + x + k % 3 - 1)];
                dentro += s == 0;
                mal += s == 0 && otra[4 * (y * LADO + x)] > 1;
            }
        }
        COMPROBAR(dentro > LADO * LADO / 3, "cuadros a tope, matriz %d: solo %d píxeles por dentro", m, dentro);
        COMPROBAR(mal == 0, "cuadros a tope, matriz %d: %d píxeles dejan ver el fondo", m, mal);
        COMPROBAR(t < 3.0, "cuadros a tope, matriz %d: %.2f s de CPU", m, t);
        memcpy(una, otra, sizeof(una));
        relleno(&partida, matrices[m], 20, otra);
        COMPROBAR(peor() == 0, "cuadros a tope, matriz %d: con poca memoria cambia hasta %d niveles", m, peor());
        free(entera.b);
        free(partida.b);

        texto pocas = {0}, muchas = {0};
        figuras(&pocas, 900, 7u);
        poner(&pocas, "1 1 0.5 rg 0 0 100 100 re f ");
        figuras(&muchas, 9000, 7u);
        poner(&muchas, "1 1 0.5 rg 0 0 100 100 re f ");
        figuras(&pocas, 400, 99u);
        figuras(&muchas, 400, 99u);
        relleno(&pocas, matrices[m], 0, una);
        relleno(&muchas, matrices[m], 0, otra);
        COMPROBAR(peor() == 0, "figuras tapadas, matriz %d: cambian hasta %d niveles", m, peor());
        free(pocas.b);
        free(muchas.b);
    }
    texto cerca = {0}, lejos = {0};
    figuras(&cerca, 2000, 5u);
    poner(&lejos, "0 g 900000 900000 5 5 re f ");
    figuras(&lejos, 2000, 5u);
    relleno(&cerca, matrices[0], 0, una);
    const double t_lejos = relleno(&lejos, matrices[0], 0, otra);
    COMPROBAR(peor() == 0, "una figura lejos: cambian hasta %d niveles", peor());
    COMPROBAR(t_lejos < 3.0, "una figura lejos: %.2f s de CPU", t_lejos);
    free(cerca.b);
    free(lejos.b);
    for (int c = 0; c < 2; c++) { /* cada figura gira en su sitio: ninguna tapa a todas */
        texto juntas = {0};
        unsigned s = 3u;
        poner(&juntas, "0 g 0 0 1 1 re 99 99 1 1 re f ");
        for (int i = 0; i < 3000; i++) {
            const double a = 6.2831853 * azar(&s), r = 1.5 + azar(&s), x = c ? 50.0 : 95.0, y = c ? 3.0 + 94.0 * azar(&s) : 95.0;
            const double largo = c ? 40.0 : 1.0;
            poner(&juntas, "%.2f 0.5 %.2f rg %.3f %.3f m %.3f %.3f l %.3f %.3f l f ", azar(&s), azar(&s), x + largo * r * cos(a) / 2.5,
                  y + r * sin(a), x - largo * r * cos(a) / 2.5, y - r * sin(a) * 0.9, x + 0.2 * cos(a + 1.5), y + 0.2 * sin(a + 1.5));
        }
        const double t = relleno(&juntas, matrices[1], 0, una);
        COMPROBAR(t < 3.0, "figuras amontonadas, %s: %.2f s de CPU", c ? "tiras" : "esquina", t);
        free(juntas.b);
    }
    return resultado("patron_rejilla");
}
