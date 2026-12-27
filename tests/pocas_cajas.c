/* SPDX-License-Identifier: AGPL-3.0-only */
/* Pocas cajas y grandes, fuera de la lista del lienzo (Kripta Studios; bp_lote_px_cerrar y bp_mascara_copiar, bp_render.c): se
 * componen por trozos de filas en varios hilos, y la máscara de su recorte también se empieza así. Grupos con recortes curvos o rectos, unos
 * dentro de otros, y dentro cajas rellenas o trazadas, opacas o no, a veces con curvas, juntas o en las dos puntas de la página, que es cuando el lote
 * guarda solo sus filas. Con 2, 4 y 8 hilos tiene que salir lo mismo que con uno, byte a byte. */
#include "prueba.h"

enum { PAGINAS = 14, PX = 1700, PY = 1500 };

static uint32_t semilla = 26121226u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static double entre(double a, double b) { return a + (b - a) * azar(100000) / 100000.0; }

static void recorte(texto *t, bool recto) {
    if (recto) {
        poner(t, "%.2f %.2f %.2f %.2f re W n\n", entre(-20, 300), entre(-20, 60), entre(1100, 1700), entre(1100, 1500));
        return;
    }
    const double cx = entre(500, 1200), cy = entre(500, 1000), a = entre(500, 1100), b = entre(500, 1000), k = 0.5523;
    poner(t, "%.3f %.3f m %.3f %.3f %.3f %.3f %.3f %.3f c %.3f %.3f %.3f %.3f %.3f %.3f c ", cx + a, cy, cx + a, cy + k * b, cx + k * a,
          cy + b, cx, cy + b, cx - k * a, cy + b, cx - a, cy + k * b, cx - a, cy);
    poner(t, "%.3f %.3f %.3f %.3f %.3f %.3f c %.3f %.3f %.3f %.3f %.3f %.3f c h %s n\n", cx - a, cy - k * b, cx - k * a, cy - b, cx, cy - b,
          cx + k * a, cy - b, cx + a, cy - k * b, cx + a, cy, azar(2) ? "W" : "W*");
}

static void cajas(texto *t) {
    const bool traza = azar(4) == 0, puntas = azar(3) == 0;
    poner(t, "%.2f %.2f %.2f %s /G%d gs\n", entre(0, 1), entre(0, 1), entre(0, 1), traza ? "RG" : "rg", (int)azar(3));
    if (traza) poner(t, "%.2f w\n", entre(2, 90));
    for (int i = 0; i < 2 + (int)azar(3); i++) {
        if (puntas) poner(t, "%.2f %.2f %.2f %.2f re ", entre(-20, 200), i % 2 ? entre(1100, 1200) : entre(-20, 60), entre(1200, 1700), entre(150, 280));
        else poner(t, "%.2f %.2f %.2f %.2f re ", entre(-20, 300), entre(-20, 300), entre(900, 1700), entre(600, 1500));
    }
    poner(t, "%s\n", traza ? "S" : "f");
}

/* Lo que no son cajas lee la máscara del recorte, sobre todo si es un rectángulo: un triángulo de lado a lado y un trazo en arco. */
static void curvas(texto *t) {
    poner(t, "%.2f %.2f %.2f rg /G%d gs %.2f %.2f m %.2f %.2f l %.2f %.2f l f\n", entre(0, 1), entre(0, 1), entre(0, 1), (int)azar(3),
          entre(-100, 300), entre(-100, 60), entre(1400, 1800), entre(-100, 60), entre(300, 1400), entre(1200, 1600));
    poner(t, "%.2f %.2f %.2f RG %.2f w %.2f %.2f m %.2f %.2f %.2f %.2f %.2f %.2f c S\n", entre(0, 1), entre(0, 1), entre(0, 1), entre(3, 60),
          entre(0, 300), entre(0, 200), entre(0, 600), entre(900, 1800), entre(1100, 1700), entre(900, 1800), entre(1400, 1700), entre(0, 200));
}

static void grupo(texto *t, bool con_curvas) {
    if (azar(2)) cajas(t);
    const int dentro = 1 + (int)azar(3);
    for (int i = 0; i < dentro; i++) {
        poner(t, "q ");
        recorte(t, con_curvas && azar(2));
        cajas(t);
        if (con_curvas) curvas(t);
        if (azar(2)) cajas(t);
    }
    for (int i = 0; i < dentro; i++) poner(t, "Q ");
    cajas(t);
}

int main(void) {
    const size_t n = (size_t)PX * PY * 4;
    uint8_t *uno = malloc(n), *varios = malloc(n);
    static const char gs[] = "/ExtGState << /G0 << /ca 1 /CA 1 >> /G1 << /ca .4 /CA .6 >> /G2 << /ca 1 /CA 1 >> /M << /BM /Multiply >> >>";
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 3);
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << %s /XObject << /F %d 0 R >> >> >>", PX,
                   PY, 4 + 3 * i, gs, 5 + 3 * i);
        pdf_contenido(&p, i % 3 == 0 ? ".9 .95 1 rg 0 0 1700 1500 re f /M gs /F Do" : ".9 .95 1 rg 0 0 1700 1500 re f /F Do");
        texto t = {0}, d = {0};
        grupo(&t, i % 2);
        poner(&d, "<< /Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Group << /S /Transparency /I %s >> /Resources << %s >> /Length %d >>\n"
                  "stream\n%s\nendstream", PX, PY, i % 2 ? "true" : "false", gs, (int)strlen(t.b), t.b);
        pdf_objeto(&p, "%s", d.b);
        free(t.b);
        free(d.b);
    }
    pdf_acabar(&p);
    bp_doc *doc = pdf_abrir(&p);
    for (int i = 0; i < PAGINAS; i++) {
        dibujar(doc, i, PX, PY, 1, uno);
        size_t tinta = 0;
        for (size_t j = 0; j < n; j += 4) tinta += uno[j] != 230 || uno[j + 1] != 242;
        COMPROBAR(tinta > n / 40, "página %d: casi vacía", i);
        for (int h = 2; h <= 8; h *= 2) {
            dibujar(doc, i, PX, PY, h, varios);
            COMPROBAR(memcmp(uno, varios, n) == 0, "página %d: distinta con 1 y con %d hilos", i, h);
        }
    }
    bp_close(doc);
    pdf_liberar(&p);
    free(uno);
    free(varios);
    return resultado("pocas_cajas");
}
