/* SPDX-License-Identifier: AGPL-3.0-only */
/* Recortes con pocas operaciones dentro y mucha superficie (Kripta Studios; c1_sin_grupo, kripta_recortes_lote_franjas.inc): lo que
 * escribe un navegador, que recorta a la hoja y la pinta varias veces. Las franjas del lote van entonces entre varios hilos, y con
 * cualquier número tiene que salir lo mismo, byte a byte. Páginas al azar con recortes rectos, redondeados, girados o de varios
 * trayectos, anidados o no, y de 1 a 12 rellenos detrás, casi todos más grandes que el recorte. */
#include "prueba.h"
#include <math.h>

enum { PAGINAS = 24, ANCHO = 1200, ALTO = 1000 };

static uint32_t semilla = 261220261u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static double entre(double a, double b) { return a + (b - a) * azar(100000) / 100000.0; }

static void caja(texto *t, double x, double y, double w, double h) {
    poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l %.3f %.3f l h\n", x, y, x + w, y, x + w, y + h, x, y + h);
}

/* Un rectángulo con las esquinas redondas de radio r. */
static void redonda(texto *t, double x, double y, double w, double h, double r) {
    const double k = r * 0.4477;
    poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f %.3f %.3f %.3f %.3f c\n", x + r, y, x + w - r, y, x + w - k, y, x + w, y + k, x + w, y + r);
    poner(t, "%.3f %.3f l %.3f %.3f %.3f %.3f %.3f %.3f c\n", x + w, y + h - r, x + w, y + h - k, x + w - k, y + h, x + w - r, y + h);
    poner(t, "%.3f %.3f l %.3f %.3f %.3f %.3f %.3f %.3f c\n", x + r, y + h, x + k, y + h, x, y + h - k, x, y + h - r);
    poner(t, "%.3f %.3f l %.3f %.3f %.3f %.3f %.3f %.3f c h\n", x, y + r, x, y + k, x + k, y, x + r, y);
}

static void figura(texto *t, bool grande) {
    const double w = grande ? entre(700, 1300) : entre(3, 500), h = grande ? entre(600, 1100) : entre(3, 400);
    const double x = grande ? entre(-60, ANCHO - 700) : entre(-30, ANCHO), y = grande ? entre(-60, ALTO - 600) : entre(-30, ALTO);
    switch (azar(5)) {
    case 0: caja(t, x, y, w, h); break;
    case 1: redonda(t, x, y, w, h, entre(0.5, fmin(w, h) / 3)); break;
    case 2: poner(t, "%.2f %.2f m %.2f %.2f l %.2f %.2f l %.2f %.2f l h\n", x, y, x + w, y + 9.3, x + w - 7.1, y + h, x - 8.2, y + h - 11.4); break;
    case 3: caja(t, x, y, w, h); redonda(t, x + w / 4, y + h / 4, w / 2, h / 2, fmin(w, h) / 9); break;
    default: poner(t, "%.3f %.3f %.3f %.3f re\n", x, y, w, h); break;
    }
}

static void pagina(texto *t) {
    for (int k = 0; k < 7; k++) {
        poner(t, "q\n");
        for (int j = 0; j < 1 + (int)azar(2); j++) {
            figura(t, azar(4) != 0);
            poner(t, azar(3) ? "W n\n" : "W* n\n");
            if (azar(3) == 0) poner(t, "q\nQ\n");
        }
        for (int j = 0, n = 1 + (int)azar(12); j < n; j++) {
            poner(t, "%.2f %.2f %.2f rg\n", entre(0, 1), entre(0, 1), entre(0, 1));
            if (azar(4) == 0) poner(t, "/G%d gs\n", (int)azar(2));
            if (azar(3)) poner(t, "%.2f %.2f %.2f %.2f re\n", entre(-90, 200), entre(-90, 200), entre(600, 1400), entre(400, 1200));
            else figura(t, azar(2));
            poner(t, azar(4) ? "f\n" : "f*\n");
        }
        poner(t, "Q\n");
    }
}

int main(void) {
    static uint8_t uno[ANCHO * ALTO * 4], varios[ANCHO * ALTO * 4];
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < PAGINAS; i++) poner(&hijas, " %d 0 R", 3 + 2 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 %d %d] /Resources << /ExtGState << /G0 << /ca 0.5 >> /G1 << /ca 1 >> >> >> "
                   "/Kids [%s ] >>", PAGINAS, ANCHO, ALTO, hijas.b);
    free(hijas.b);
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        pagina(&t);
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", 4 + 2 * i);
        pdf_contenido(&o, t.b);
        free(t.b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    for (int i = 0; i < PAGINAS; i++) {
        dibujar(d, i, ANCHO, ALTO, 1, uno);
        for (int h = 2; h <= 8; h *= 2) {
            dibujar(d, i, ANCHO, ALTO, h, varios);
            size_t j = 0;
            while (j < sizeof(uno) && uno[j] == varios[j]) j++;
            COMPROBAR(j == sizeof(uno), "página %d, %d hilos: primer píxel distinto en (%d, %d)", i, h, (int)(j / 4 % ANCHO), (int)(j / 4 / ANCHO));
        }
    }
    bp_close(d);
    pdf_liberar(&o);
    printf("lote_superficie: %s\n", fallos ? "FALLA" : "ok");
    return fallos != 0;
}
