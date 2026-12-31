/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de muchos recortes con curvas o girados dentro de otro rectangular que los corta (Kripta Studios;
 * src/dibujo/kripta_lienzo_aparte.inc, ISO 32000-1, 8.5.4): los sectores de un mapa, por ejemplo. El lienzo espera a que se quite cada uno, y
 * la máscara del de fuera se hace una vez, no una por cada uno. Con 1 hilo no hay lienzo: con más tiene que salir lo mismo, byte a
 * byte, y sin gastar varias veces más. */
#include <math.h>
#include <time.h>
#include "prueba.h"

enum { ANCHO = 1500, ALTO = 1300, SECTORES = SEGUN_SANEADOR(500, 60, 60) };
/* El de fuera, en puntos de 100 x 100, y si los que van dentro están en otro nivel de q. */
static const char *const fuera[] = {
    "6.03 7.01 81.3 80.7 re W n q", "3 3 90 90 re W n q 6.03 7.01 81.3 80.7 re W n q", "3 3 90.2 90 re W n 6.4 7.2 81.3 80.7 re W n q",
    "6.03 7.01 81.3 80.7 re W n", "6.03 7.01 81.3 80.7 re W n q 20.2 -5 70 95.5 re W n", "40 40 12.3 11.1 re W n q",
};
static const char *const cierra[] = {"Q", "Q Q", "Q", "", "Q", "Q"};
enum { FUERA = sizeof(fuera) / sizeof(fuera[0]), DENTRO = 6, PAGINAS = FUERA * DENTRO };

/* Un sector de círculo con centro en el lado izquierdo de fuera, o donde toque: casi todos asoman. */
static void sector(texto *t, int i, int n) {
    const double a = 6.283185307 * i / n, b = a + 6.283185307 / 9, r = 5.7;
    const double x = n == SECTORES ? 6.2 - .4 * r * cos(a) : i % 3 ? 6.2 + 13.1 * (i % 7) : 6.2, y = 9.3 + 11.7 * (i % 8);
    poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f %.3f %.3f %.3f %.3f c h ", x, y, x + r * cos(a), y + r * sin(a), x + r * (cos(a) - .23 * sin(a)),
          y + r * (sin(a) + .23 * cos(a)), x + r * (cos(b) + .23 * sin(b)), y + r * (sin(b) - .23 * cos(b)), x + r * cos(b), y + r * sin(b));
}

static void pagina(texto *t, int f, int dentro, int n) {
    poner(t, "0 0 1 rg 2 2 30 40 re f\nq %s\n", fuera[f]);
    for (int i = 0; i < n; i++) {
        poner(t, "q ");
        sector(t, i, n);
        poner(t, "W%s n .%d .%d .2 rg ", i % 4 ? "" : "*", 1 + i % 9, 1 + i % 7);
        switch (dentro) {
        case 0: poner(t, "0 0 100 100 re f"); break;
        case 1: sector(t, i + 1, n); poner(t, "f q 10 0 60 70.3 re W n 0 0 100 100 re f Q 1 0 0 RG .3 w 0 %d m 100 %d l S", i % 90, 90 - i % 90); break;
        case 2: poner(t, "BT /T 7 Tf %.2f %.2f Td (Sector) Tj ET", 13.1 * (i % 7) - 2, 6 + 11.7 * (i % 8)); break;
        case 3: poner(t, "/G gs 0 0 100 100 re f /S sh"); break;
        case 4: poner(t, "/F Do"); break;
        default: poner(t, "%s 0 0 100 100 re f", i % 2 ? "6.03 7.01 81.3 80.7 re W n" : "q 1 0 .2 1 0 0 cm 5 5 80 80 re W n Q"); break;
        }
        poner(t, " Q\n");
        if (i % 5 == 4) poner(t, "0 .5 .%d rg %d %d 4 3 re f\n", i % 10, 3 * (i % 30), 2 * (i % 45)); /* esto va a la lista */
    }
    poner(t, "%s Q 1 0 0 rg 90 90 8 8 re f\n", cierra[f]);
}

static double gasto(bp_doc *d, int k, int hilos, uint8_t *px) {
    double mejor = 1e9;
    for (int v = 0; v < 3; v++) {
        const clock_t t = clock(); /* la CPU de todos los hilos */
        dibujar(d, k, ANCHO, ALTO, hilos, px);
        mejor = fmin(mejor, (double)(clock() - t) / CLOCKS_PER_SEC);
    }
    return mejor;
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS + 1, 6, 2);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_objeto(&p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 100 100] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1] /N 1 "
                   "/C0 [1 .2 0] /C1 [0 .3 1] >> >>");
    pdf_flujo(&p, ".2 .6 .1 rg 0 0 60 100 re f 40 0 m 100 50 l 40 100 l h f", 56, "/Type /XObject /Subtype /Form /BBox [-3 -3 103 103] ");
    for (int k = 0; k <= PAGINAS; k++) {
        texto t = {0};
        if (k < PAGINAS) pagina(&t, k / DENTRO, k % DENTRO, 24);
        else pagina(&t, 0, 0, SECTORES);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources << /Font << /T 3 0 R >> /Shading << /S 4 0 R >> "
                       "/XObject << /F 5 0 R >> /ExtGState << /G << /ca .5 >> >> >> >>", 7 + 2 * k);
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    pdf_acabar(&p);
    static uint8_t una[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    bp_doc *d = pdf_abrir(&p);
    for (int k = 0; k <= PAGINAS; k++) {
        dibujar(d, k, ANCHO, ALTO, 1, una);
        for (int h = 2; h <= 8; h *= 2) {
            dibujar(d, k, ANCHO, ALTO, h, otra);
            COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "fuera %d, dentro %d: con %d hilos no sale como con 1", k / DENTRO, k % DENTRO, h);
        }
    }
    const double solo = gasto(d, PAGINAS, 1, una), varios = gasto(d, PAGINAS, 8, otra);
    printf("%d sectores: %.1f ms de CPU con 1 hilo y %.1f con 8\n", SECTORES, 1e3 * solo, 1e3 * varios);
    COMPROBAR(varios < 6 * solo + .01, "%d sectores: %.1f ms de CPU con 1 hilo y %.1f con 8", SECTORES, 1e3 * solo, 1e3 * varios);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("aparte_mascara");
}
