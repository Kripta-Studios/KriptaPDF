/* SPDX-License-Identifier: AGPL-3.0-only */
/* Banderas de una anotación (Kripta Studios; ISO 32000-1, 12.5.3). NoRotate: con la página girada, la apariencia se queda
 * derecha y la esquina superior izquierda de su /Rect no se mueve. Invisible: solo oculta los tipos que no son de la norma.
 * Cada anotación, contra la misma apariencia puesta en el contenido de la página con su matriz, salvo lo que cambia un borde
 * por ir en un formulario. Sale con 0 si va bien. */
#include "prueba.h"

#define PAPEL "1 0.8 0 rg 0 0 100 100 re f "
#define DIBUJO "0 0 0.6 rg 0 0 40 20 re f 0.8 0 0 rg 0 10 10 10 re f 0 0.5 0 rg 30 0 10 5 re f"

/* La anotación tiene el /Rect [40 40 80 60]; su esquina es (40, 60). */
static const struct caso {
    const char *nombre, *tipo;
    int banderas, giro;
    const char *cm; /* NULL: no se ve */
} casos[] = {
    {"sin girar", "Stamp", 16, 0, "1 0 0 1 40 40 cm"},
    {"girada con la página", "Stamp", 0, 90, "1 0 0 1 40 40 cm"},
    {"NoRotate a 90", "Stamp", 16, 90, "0 1 -1 0 100 20 cm 1 0 0 1 40 40 cm"},
    {"NoRotate a 180", "Stamp", 16, 180, "-1 0 0 -1 80 120 cm 1 0 0 1 40 40 cm"},
    {"NoRotate a 270", "Text", 16 | 4, 270, "0 -1 1 0 -20 100 cm 1 0 0 1 40 40 cm"},
    {"NoRotate a -90", "Text", 16 | 8, -90, "0 -1 1 0 -20 100 cm 1 0 0 1 40 40 cm"},
    {"Invisible de la norma", "Stamp", 1, 0, "1 0 0 1 40 40 cm"},
    {"Invisible de otro tipo", "Cosa", 1, 0, NULL},
    {"otro tipo", "Cosa", 4, 0, "1 0 0 1 40 40 cm"},
};

int main(void) {
    const int n = (int)(sizeof(casos) / sizeof(casos[0]));
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < 2 * n; i++) poner(&hijas, " %d 0 R", 4 + 3 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 100 100] /Resources << >> /Kids [%s ] >>", 2 * n, hijas.b);
    free(hijas.b);
    pdf_flujo(&o, DIBUJO, strlen(DIBUJO), "/Type /XObject /Subtype /Form /BBox [0 0 40 20]");
    for (int i = 0; i < 2 * n; i++) { /* la página, su contenido y la anotación; en las impares, sin ella */
        const struct caso *c = &casos[i / 2];
        char cont[512];
        snprintf(cont, sizeof(cont), i & 1 && c->cm ? PAPEL "q %s " DIBUJO " Q" : PAPEL, c->cm);
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Rotate %d /Contents %d 0 R /%s [%d 0 R] >>", c->giro, 5 + 3 * i,
                   i & 1 ? "NoAnnots" : "Annots", 6 + 3 * i);
        pdf_contenido(&o, cont);
        pdf_objeto(&o, "<< /Type /Annot /Subtype /%s /F %d /Rect [80 60 40 40] /AP << /N 3 0 R >> >>", c->tipo, c->banderas);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t a[200 * 200 * 4], b[200 * 200 * 4];
    for (int i = 0; i < n; i++) {
        dibujar(d, 2 * i, 200, 200, 1, a);
        dibujar(d, 2 * i + 1, 200, 200, 1, b);
        int peor = 0;
        for (size_t j = 0; j < sizeof(a); j++) {
            const int e = abs((int)a[j] - (int)b[j]);
            if (e > peor) peor = e;
        }
        COMPROBAR(peor <= 8, "%s: diferencia máxima %d", casos[i].nombre, peor);
    }
    bp_close(d);
    pdf_liberar(&o);
    printf("anot_banderas: %s\n", fallos ? "FALLA" : "ok");
    return fallos != 0;
}
