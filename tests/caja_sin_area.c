/* SPDX-License-Identifier: AGPL-3.0-only */
/* Cajas de página sin área (Kripta Studios). /MediaBox es obligatoria y es un rectángulo (ISO 32000-1, 7.7.3.3 y
 * 7.9.5); /CropBox, si no está, vale lo que la /MediaBox (14.11.2.1).
 *  - Una /MediaBox con un lado nulo, propia o heredada, no dice ni el tamaño ni el origen del papel: la página es una
 *    carta (612 x 792) desde el origen, como cuando falta, también girada.
 *  - Una /CropBox con un lado nulo, propia o heredada, no recorta nada: se ve la /MediaBox entera.
 *  - Una /CropBox con área dentro de la /MediaBox sigue recortando.
 * En cada página hay un cuadro negro de 40 x 40 puntos: tiene que salir en su sitio y con su tamaño. Sale con 0 si
 * todo va bien. */
#include <math.h>

#include "prueba.h"

typedef struct caso {
    const char *nombre;
    double caja[4]; /* la que se tiene que ver */
    int giro;
    double cx, cy; /* el centro del cuadro, en puntos de la página */
} caso;

static const caso casos[] = {
    {"MediaBox [0 0 0 0]", {0, 0, 612, 792}, 0, 120, 620},
    {"MediaBox sin ancho y lejos del origen", {0, 0, 612, 792}, 0, 120, 620},
    {"MediaBox [0 0 0 0] heredada", {0, 0, 612, 792}, 0, 120, 620},
    {"CropBox [0 0 0 0]", {100, 200, 500, 800}, 0, 140, 240},
    {"CropBox sin alto heredada", {100, 200, 500, 800}, 0, 140, 240},
    {"CropBox con área", {100, 200, 300, 500}, 0, 140, 240},
    {"MediaBox [0 0 0 0] girada", {0, 0, 612, 792}, 90, 120, 620},
};
enum { CASOS = sizeof(casos) / sizeof(casos[0]), MAX_LADO = 400 };

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count %d /Kids [5 0 R 6 0 R 7 0 R 9 0 R 10 0 R 12 0 R 13 0 R] >>", (int)CASOS);
    pdf_contenido(&p, "0 g 100 600 40 40 re f\n");
    pdf_contenido(&p, "0 g 120 220 40 40 re f\n");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 0 0] /Contents 3 0 R >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [300 300 300 700] /Contents 3 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Parent 2 0 R /Count 1 /MediaBox [0 0 0 0] /Kids [8 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 7 0 R /Contents 3 0 R >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [100 200 500 800] /CropBox [0 0 0 0] /Contents 4 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Parent 2 0 R /Count 1 /MediaBox [100 200 500 800] /CropBox [150 300 450 300]"
                   " /Kids [11 0 R] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 10 0 R /Contents 4 0 R >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 600] /CropBox [100 200 300 500] /Contents 4 0 R >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 0 0] /Rotate 90 /Contents 3 0 R >>");
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf p = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[MAX_LADO * MAX_LADO * 4];
    COMPROBAR(bp_page_count(d) == CASOS, "el documento tiene %d páginas y no %d", bp_page_count(d), (int)CASOS);
    for (int i = 0; i < CASOS; i++) {
        const caso *c = &casos[i];
        bp_page_box b = {0};
        COMPROBAR(bp_page_info(d, i, &b) == 0, "%s: bp_page_info", c->nombre);
        COMPROBAR(b.x0 == c->caja[0] && b.y0 == c->caja[1] && b.x1 == c->caja[2] && b.y1 == c->caja[3] && b.rotate == c->giro,
                  "%s: la caja es [%g %g %g %g] con giro %d y no [%g %g %g %g] con giro %d", c->nombre, b.x0, b.y0, b.x1,
                  b.y1, b.rotate, c->caja[0], c->caja[1], c->caja[2], c->caja[3], c->giro);
        /* a medio píxel por punto, con el tamaño de la caja esperada */
        const double an = c->caja[2] - c->caja[0], al = c->caja[3] - c->caja[1];
        const int w = (int)((c->giro ? al : an) / 2), h = (int)((c->giro ? an : al) / 2);
        /* el centro del cuadro desde la esquina de arriba a la izquierda de la página ya girada, en píxeles */
        const double dx = (c->cx - c->caja[0]) / 2, dy = (c->caja[3] - c->cy) / 2;
        const double ex = c->giro ? (double)w - dy : dx, ey = c->giro ? dx : dy;
        dibujar(d, i, w, h, 1, px);
        double n = 0.0, sx = 0.0, sy = 0.0;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                const double v = (255 - px[((size_t)y * (size_t)w + (size_t)x) * 4]) / 255.0;
                n += v;
                sx += v * (x + 0.5);
                sy += v * (y + 0.5);
            }
        }
        COMPROBAR(fabs(n - 400.0) <= 4.0, "%s: hay %.1f píxeles de tinta y no 400", c->nombre, n);
        if (n > 0.0) {
            COMPROBAR(fabs(sx / n - ex) <= 0.25 && fabs(sy / n - ey) <= 0.25, "%s: el cuadro está en (%.2f, %.2f) y no en (%.2f, %.2f)",
                      c->nombre, sx / n, sy / n, ex, ey);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("caja_sin_area");
}
