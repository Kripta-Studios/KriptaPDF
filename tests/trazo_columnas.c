/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las columnas a las que llega un trazo recto en el lienzo por franjas (bp_ld_trazo_columnas; Kripta Studios, ISO 32000-1,
 * 8.4.3). Al final del contenido, de cada franja solo se pintan y se convierten las columnas con algo. Cada página lleva trazos de
 * muchos grosores, remates e inclinaciones, en los bordes y fuera; su pareja añade, donde no hay nada, un mosaico blanco con el que
 * las franjas se pintan enteras. Tienen que salir iguales, y lo mismo con cualquier número de hilos. Las últimas llevan los trazos en un
 * formulario con grupo, que no guarda mosaicos: ahí la pareja junta en un solo relleno dos marcas, una en cada esquina, y ese relleno
 * llega a todas las columnas. */
#include "prueba.h"

enum { ANCHO = 900, ALTO = 600, PAGINAS = 24, EN_GRUPO = 12, TRAZOS = 14 };

static unsigned semilla = 20261226u;
static double azar(double a, double b) {
    semilla = semilla * 1664525u + 1013904223u;
    return a + (b - a) * (double)(semilla >> 8) / 16777216.0;
}

static char grupos[2 * EN_GRUPO][5000];

static pdf pdf_de_prueba(void) {
    static const double grosor[] = {0.2, 0.7, 1.0, 1.4, 1.9, 2.5, 5.0, 18.0};
    pdf p = {0};
    pdf_arbol(&p, 2 * PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        const int grupo = i >= PAGINAS - EN_GRUPO;
        char c[4000];
        int n = snprintf(c, sizeof(c), "/A gs ");
        const int marcas = n;
        for (int k = 0; k < TRAZOS; k++) {
            const double w = grosor[(i + k) % 8], x = azar(-60, 520), y = azar(-40, 640), l = azar(0, 1) < .5 ? azar(0, 3) : azar(3, 90);
            const int que = k % 4; /* horizontal, vertical u oblicuo */
            n += snprintf(c + n, sizeof(c) - (size_t)n, "%d J %.2f %.2f %.2f RG %.2f w %.3f %.3f m %.3f %.3f l S ", (i + k / 3) % 3, azar(0, .8), azar(0, .8),
                          azar(0, .8), w, x, y, x + (que == 1 ? 0 : que == 2 ? -l : l), y + (que == 0 ? 0 : azar(1, 200)));
        }
        for (int par = 0; par < 2; par++) {
            pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 900 600] /Contents %d 0 R /Resources << /ExtGState << /A << /ca 1 /CA %s >> >> /Pattern << /M %d 0 R >> /XObject << /F %d 0 R >> >> >>",
                       4 + 2 * (2 * i + par), i % 3 ? "1" : ".5", 3 + 4 * PAGINAS, grupo ? 4 + 4 * PAGINAS + 2 * (i - PAGINAS + EN_GRUPO) + par : 3 + 4 * PAGINAS);
            if (grupo) {
                char g[5000];
                snprintf(g, sizeof(g), "%.*s0 0 m 3 0 l 3 3 l 0 3 l h %s897 597 m 900 597 l 900 600 l 897 600 l h f %s", marcas, c, par ? "" : "f ", c + marcas);
                pdf_contenido(&p, "/A gs /F Do");
                strcpy(grupos[2 * (i - PAGINAS + EN_GRUPO) + par], g);
                continue;
            }
            if (par) { /* con un mosaico no se saben las columnas */
                snprintf(c + n, sizeof(c) - (size_t)n, "/Pattern cs /M scn 650 0 240 600 re f");
            }
            pdf_contenido(&p, c);
        }
    }
    const char *m = "1 g 0 0 8 8 re f";
    pdf_flujo(&p, m, strlen(m), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 8 8] /XStep 8 /YStep 8 /Resources << >>");
    for (int k = 0; k < 2 * EN_GRUPO; k++) {
        pdf_flujo(&p, grupos[k], strlen(grupos[k]), k / 2 % 3 ? "/Type /XObject /Subtype /Form /BBox [0 0 900 600] /Group << /S /Transparency /I true >> /Resources << /ExtGState << /A << /ca 1 /CA 1 >> >> >>"
                                                           : "/Type /XObject /Subtype /Form /BBox [0 0 900 600] /Group << /S /Transparency >> /Resources << /ExtGState << /A << /ca 1 /CA .5 >> >> >>");
    }
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    static uint8_t una[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    for (int k = 0; k < PAGINAS; k++) {
        const int hilos[] = {1, 2, 8};
        bp_doc *d = pdf_abrir(&doc);
        dibujar(d, 2 * k + 1, ANCHO, ALTO, 1, una);
        size_t pintados = 0;
        for (size_t i = 0; i < sizeof(una); i += 4) pintados += una[i] != 255;
        COMPROBAR(pintados > 300, "página %d: %zu píxeles pintados", k + 1, pintados);
        for (int h = 0; h < 3; h++) {
            dibujar(d, 2 * k, ANCHO, ALTO, hilos[h], otra);
            COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "página %d, %d hilos: no sale como con las franjas enteras", k + 1, hilos[h]);
        }
        bp_close(d);
    }
    pdf_liberar(&doc);
    return resultado("trazo_columnas");
}
