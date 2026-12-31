/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las anotaciones de dibujo sin apariencia (Kripta Studios; ISO 32000-1, 12.5.6.7 a 12.5.6.10 y 12.5.6.13), cada una contra
 * lo mismo puesto a mano en el contenido de la página. Sale con 0 si va bien. */
#include "prueba.h"

#define PAPEL "1 0.8 0 rg 0 0 100 100 re f "
#define ROJO "0.8 0 0 RG "
#define VERDE "0 0.5 0 rg "
#define C " /C [0.8 0 0] "
#define IC " /IC [0 0.5 0] "

static const struct caso {
    const char *nombre, *anot, *pagina, *dibujo; /* la anotación, más entradas de la página y lo que tiene que salir */
} casos[] = {
    {"Square", "/Subtype /Square /Rect [90 80 10 20]" C IC "/BS << /W 8 >>", "", ROJO VERDE "8 w 14 24 72 52 re B"},
    {"Square con /Border, /RD y guiones", "/Subtype /Square /Rect [10 20 90 80]" C "/Border [0 0 4 [6 3]] /RD [5 6 7 8]", "",
     ROJO "4 w [6 3] 0 d 17 30 64 42 re S"},
    {"Square sin borde", "/Subtype /Square /Rect [10 20 90 80]" C IC "/BS << /W 0 >>", "", VERDE "10 20 80 60 re f"},
    {"Square sin colores", "/Subtype /Square /Rect [10 20 90 80]", "", ""},
    {"Circle", "/Subtype /Circle /Rect [10 20 90 80]" IC, "",
     VERDE "90 50 m 90 66.568542 72.09139 80 50 80 c 27.90861 80 10 66.568542 10 50 c 10 33.431458 27.90861 20 50 20 c"
           " 72.09139 20 90 33.431458 90 50 c f"},
    {"Circle translúcido", "/Subtype /Circle /CA 0.5 /Rect [10 10 90 90]" C IC "/BS << /W 10 >>", "",
     "/M gs " ROJO VERDE "10 w 85 50 m 85 69.329966 69.329966 85 50 85 c 30.670034 85 15 69.329966 15 50 c"
     " 15 30.670034 30.670034 15 50 15 c 69.329966 15 85 30.670034 85 50 c h B"},
    {"Line", "/Subtype /Line /Rect [0 0 100 100] /L [10 20 90 60] /BS << /W 6 >>" C, "", ROJO "6 w 10 20 m 90 60 l S"},
    {"Line con puntas", "/Subtype /Line /Rect [0 0 100 100] /L [20 50 80 50] /LE [/Butt /Square] /BS << /W 4 >>" C IC, "",
     ROJO VERDE "4 w 20 50 m 80 50 l S 20 38 m 20 62 l S 68 38 24 24 re B"},
    {"Line con líneas de referencia", "/Subtype /Line /Rect [0 0 100 100] /L [20 70 80 70] /LL 30 /LLE 10 /LLO 5 /BS << /W 4 >>" C, "",
     ROJO "4 w 20 65 m 20 25 l S 80 65 m 80 25 l S 20 35 m 80 35 l S"},
    {"Polygon", "/Subtype /Polygon /Rect [0 0 100 100] /Vertices [10 10 90 20 50 90] /BS << /W 6 >>" C IC, "",
     ROJO VERDE "6 w 10 10 m 90 20 l 50 90 l b"},
    {"PolyLine", "/Subtype /PolyLine /Rect [0 0 100 100] /Vertices [10 10 90 20 50 90] /BS << /W 6 >>" C, "",
     ROJO "6 w 10 10 m 90 20 l 50 90 l S"},
    {"Ink", "/Subtype /Ink /Rect [0 0 100 100] /InkList [[10 10 50 80 90 10] [20 90] [80 80 90 90]] /BS << /W 8 >>" C, "",
     ROJO "8 w 1 J 1 j 10 10 m 50 80 l 90 10 l 20 90 m 20 90 l 80 80 m 90 90 l S"},
    {"Highlight", "/Subtype /Highlight /Rect [0 0 100 100] /QuadPoints [10 80 90 80 10 40 90 40 10 30 50 30 10 10 50 10] /C [0 0.8 0.8]", "",
     "/X gs 0 0.8 0.8 rg 10 40 80 40 re 10 10 40 20 re f"},
    {"Highlight en el orden de la norma", "/Subtype /Highlight /Rect [0 0 100 100] /QuadPoints [10 40 90 40 90 80 10 80] /C [0 0.8 0.8]", "",
     "/X gs 0 0.8 0.8 rg 10 40 80 40 re f"},
    {"Underline", "/Subtype /Underline /Rect [0 0 100 100] /QuadPoints [10 80 90 80 10 16 90 16]" C, "", ROJO "4 w 10 20 m 90 20 l S"},
    {"Underline en el orden de la norma", "/Subtype /Underline /Rect [0 0 100 100] /QuadPoints [10 16 90 16 90 80 10 80]" C, "",
     ROJO "4 w 10 20 m 90 20 l S"},
    {"StrikeOut", "/Subtype /StrikeOut /Rect [0 0 100 100] /QuadPoints [10 80 90 80 10 16 90 16]" C, "", ROJO "4 w 10 44 m 90 44 l S"},
    {"NoRotate", "/Subtype /Square /F 16 /Rect [40 40 80 60]" IC, "/Rotate 90", VERDE "40 60 20 40 re f"},
    {"Hidden", "/Subtype /Square /F 2 /Rect [40 40 80 60]" IC, "", ""},
    {"con su apariencia", "/Subtype /Square /AP << /N 3 0 R >> /Rect [40 40 80 60]" C IC, "", "0 0 1 rg 40 40 40 20 re f"},
    {"estado sin apariencia", "/Subtype /Square /AP << /N << /Si 3 0 R >> >> /AS /Off /Rect [40 40 80 60]" C IC, "", ""},
    {"estados sin /AS", "/Subtype /Square /AP << /N << /Si 3 0 R >> >> /Rect [40 40 80 60]" C IC, "", ""},
};

int main(void) {
    const int n = (int)(sizeof(casos) / sizeof(casos[0]));
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < 2 * n; i++) poner(&hijas, " %d 0 R", 4 + 2 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 100 100] /Resources << /ExtGState << /M << /ca .5 /CA .5 >>"
                   " /X << /BM /Multiply >> >> >> /Kids [%s ] >>", 2 * n, hijas.b);
    free(hijas.b);
    pdf_flujo(&o, "0 0 1 rg 0 0 1 1 re f", 21, "/Type /XObject /Subtype /Form /BBox [0 0 1 1]");
    for (int i = 0; i < 2 * n; i++) {
        const struct caso *c = &casos[i / 2];
        char cont[1024];
        snprintf(cont, sizeof(cont), PAPEL "%s", i & 1 ? c->dibujo : "");
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R %s /Contents %d 0 R %s%s%s >>", c->pagina, 5 + 2 * i,
                   i & 1 ? "" : "/Annots [<< /Type /Annot ", i & 1 ? "" : c->anot, i & 1 ? "" : " >>]");
        pdf_contenido(&o, cont);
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
        COMPROBAR(peor <= 2, "%s: diferencia máxima %d", casos[i].nombre, peor);
    }
    bp_close(d);
    pdf_liberar(&o);
    printf("anot_dibujadas: %s\n", fallos ? "FALLA" : "ok");
    return fallos != 0;
}
