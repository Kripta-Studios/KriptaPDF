/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los trazos de muchos subtrayectos (Kripta Studios): 6000 en un solo S, que con varios hilos se reparten por
 * bandas de filas, se dibujan igual que con un hilo, que los recorre en orden. Los hay abiertos, cerrados, de un punto, de
 * lado a lado de la página y fuera de ella; translúcidos, para que se vea el orden de la suma, y con grosores de menos de
 * un píxel a muchos, con cada remate y cada unión. En el último, todos cruzan la página: están en todas las bandas. Sale
 * con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 500, BYTES = LADO * LADO * 4, SUBTRAYECTOS = 6000 };

static const struct {
    const char *estado;
    bool cruzan;
} casos[] = {
    {".3 w 1 J 1 j", false},
    {"1 0 0 RG 0 w", false},
    {".02 .3 .9 RG 1.2 w 2 J /A gs", false},
    {"3 w 1 J 1 j /A gs", false},
    {"4 w 0 J 0 j 3 M /A gs", false},
    {"9 w 2 J 2 j .8 .6 -.6 .8 60 -40 cm /A gs", false},
    {".2 w /A gs", true},
};
enum { CASOS = sizeof(casos) / sizeof(casos[0]) };

static uint32_t azar = 7;
static int siguiente(int n) {
    azar = azar * 1103515245u + 12345u;
    return (int)((azar >> 8) % (uint32_t)n);
}

static void contenido(texto *c, int caso) {
    poner(c, "%s\n", casos[caso].estado);
    for (int k = 0; k < SUBTRAYECTOS; k++) {
        const int x = siguiente(2400) - 200, y = siguiente(2400) - 200, l = 1 + siguiente(siguiente(40) ? 40 : 900);
        if (casos[caso].cruzan) {
            poner(c, "%d -10 m %d 210 l\n", x / 10, y / 10);
            continue;
        }
        poner(c, "%.1f %.1f m ", x / 10.0, y / 10.0);
        const int n = siguiente(5);
        for (int i = 0; i < n; i++) poner(c, "%.1f %.1f l ", (x + siguiente(2 * l) - l) / 10.0, (y + siguiente(2 * l) - l) / 10.0);
        poner(c, "%s\n", siguiente(2) ? "h" : "");
    }
    poner(c, "S");
}

int main(void) {
    static const int hilos[] = {2, 3, 5, 8, 16};
    pdf p = {0};
    pdf_arbol(&p, CASOS, 3, 2);
    for (int i = 0; i < CASOS; i++) {
        texto c = {0};
        contenido(&c, i);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents %d 0 R "
                       "/Resources << /ExtGState << /A << /CA .07 >> >> >> >>", 4 + 2 * i);
        pdf_contenido(&p, c.b);
        free(c.b);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    uint8_t *a = (uint8_t *)malloc(BYTES), *b = (uint8_t *)malloc(BYTES);
    if (!a || !b) exit(2);
    for (int i = 0; i < CASOS; i++) {
        dibujar(d, i, LADO, LADO, 1, a);
        int pintados = 0;
        for (int j = 0; j < BYTES; j += 4) pintados += a[j] < 255 || a[j + 1] < 255;
        COMPROBAR(pintados > 10000, "caso %d: %d píxeles pintados", i, pintados);
        for (size_t k = 0; k < sizeof(hilos) / sizeof(hilos[0]); k++) {
            dibujar(d, i, LADO, LADO, hilos[k], b);
            int distintos = 0;
            for (int j = 0; j < BYTES; j += 4) distintos += memcmp(a + j, b + j, 4) != 0;
            COMPROBAR(distintos == 0, "caso %d, %d hilos: %d píxeles distintos", i, hilos[k], distintos);
        }
    }
    free(a);
    free(b);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("trazo_bandas");
}
