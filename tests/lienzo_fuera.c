/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de un lienzo que se pinta a medias con un formulario que se sale por arriba y por abajo (Kripta Studios; ISO 32000-1,
 * 8.10). El contenido de la página es un formulario con un rectángulo que se sale por los cuatro lados, otro formulario que
 * solo coloca a un tercero, con textura, y empieza muy por encima de la página o acaba muy por debajo, y un trazo que obliga a
 * pintar lo pendiente. Solo se pueden tocar las filas del lienzo: antes se escribía delante de su memoria. Con cualquier
 * número de hilos sale lo mismo que con 1, y el rectángulo se ve donde no llega nada más. */
#include "prueba.h"

enum { LADO = 1000, CASOS = 4 };

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, CASOS, 3, 2);
    static const int baja[CASOS] = {800, 900, -200, -300};
    for (int i = 0; i < CASOS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1000 1000] /Contents %d 0 R "
                       "/Resources << /XObject << /G %d 0 R >> >> >>",
                   4 + 2 * i, 3 + 2 * CASOS + i);
        pdf_contenido(&p, "/G Do");
    }
    for (int i = 0; i < CASOS; i++) {
        char dentro[300];
        snprintf(dentro, sizeof(dentro), "0 0 1 rg -600 -600 2200 2200 re f "
                 "q .9 .4 -.4 .9 250 %d cm /F Do Q q .9 .4 -.4 .9 460 %d cm /F Do Q 6 w 1 J 1 j 0 .5 0 RG 100 480 m 300 520 l 500 480 l 700 520 l S", baja[i], baja[i]);
        pdf_flujo(&p, dentro, strlen(dentro),
                  "/Type /XObject /Subtype /Form /BBox [0 0 1000 1000] "
                  "/Resources << /XObject << /F %d 0 R >> >>", 3 + 3 * CASOS);
    }
    const char *coloca = "q /H Do Q";
    pdf_flujo(&p, coloca, strlen(coloca), "/Type /XObject /Subtype /Form /BBox [0 0 360 360] /Resources << /XObject << /H %d 0 R >> >>",
              4 + 3 * CASOS);
    const char *hoja = "1 0 0 rg 0 0 360 360 re f 1 1 0 rg 40 40 80 280 re f";
    pdf_flujo(&p, hoja, strlen(hoja), "/Type /XObject /Subtype /Form /BBox [0 0 360 360]");
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    for (int k = 0; k < CASOS; k++) {
        const int hilos[] = {1, 3, 8};
        for (size_t h = 0; h < sizeof(hilos) / sizeof(hilos[0]); h++) {
            bp_doc *d = pdf_abrir(&doc);
            dibujar(d, k, LADO, LADO, hilos[h], h ? otra : una);
            bp_close(d);
            if (h) COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "caso %d: con %d hilos no sale como con 1", k + 1, hilos[h]);
        }
        const uint8_t *px = una + ((size_t)500 * LADO + 980) * 4; /* a la derecha del formulario */
        COMPROBAR(px[0] == 0 && px[1] == 0 && px[2] == 255, "caso %d: fondo %d %d %d", k + 1, px[0], px[1], px[2]);
    }
    pdf_liberar(&doc);
    return resultado("lienzo_fuera");
}
