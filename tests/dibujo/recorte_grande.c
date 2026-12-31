/* SPDX-License-Identifier: AGPL-3.0-only */
/* Recortes curvos u oblicuos grandes (Kripta Studios; bp_rs_barrer, kripta_recorte_suave_pinta.inc): con varios hilos, su borde se busca,
 * se guarda y se prepara por trozos. Páginas al azar con uno o varios, repetidos, unos dentro de otros, pegados como los sectores de un
 * abanico, fuera de la página en parte y en peines de cintas casi tumbadas, con pocos píxeles de borde o con más de los que se admiten.
 * Con 2, 4 y 8 hilos tiene que salir lo mismo que con uno, byte a byte. */
#include <math.h>

#include "prueba.h"

enum { PAGINAS = 24, PX = 2200, PY = 2068 }; /* más de BP_RS_REPARTE píxeles */

static uint32_t semilla = 27122612u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static double entre(double a, double b) { return a + (b - a) * azar(100000) / 100000.0; }

static void mancha(texto *t, double cx, double cy, double r) {
    const double k = 0.5523 * r, g = entre(-0.2, 0.2) * r;
    poner(t, "%.3f %.3f m %.3f %.3f %.3f %.3f %.3f %.3f c %.3f %.3f %.3f %.3f %.3f %.3f c ", cx + r, cy, cx + r, cy + k, cx + k, cy + r, cx + g,
          cy + r, cx - k, cy + r, cx - r, cy + k, cx - r, cy);
    poner(t, "%.3f %.3f %.3f %.3f %.3f %.3f c %.3f %.3f %.3f %.3f %.3f %.3f c h\n", cx - r, cy - k, cx - k, cy - r, cx - g, cy - r, cx + k,
          cy - r, cx + r, cy - k, cx + r, cy);
}

/* n cintas de lado a lado que suben muy poco. */
static void peine(texto *t, int n) {
    const double paso = 940.0 / n, sube = entre(1, 5);
    for (int i = 0; i < n; i++) {
        const double y = i * paso;
        poner(t, "-5 %.3f m 1005 %.3f l 1005 %.3f l -5 %.3f l h\n", y, y + sube, y + sube + 0.45 * paso, y + 0.45 * paso);
    }
}

static void pintar(texto *t) {
    for (int i = 0; i < 1 + (int)azar(4); i++) {
        poner(t, "%.2f %.2f %.2f rg\n", entre(0, 1), entre(0, 1), entre(0, 1));
        switch (azar(5)) {
        case 0: poner(t, "/G%d gs\n", (int)azar(3)); break;
        case 1: poner(t, "BT /T %d Tf %.1f %.1f Td (Dentro) Tj ET\n", 40 + (int)azar(200), entre(0, 700), entre(0, 800)); break;
        case 2: mancha(t, entre(0, 1000), entre(0, 940), entre(50, 600)); poner(t, "f\n"); break;
        default: poner(t, "%.2f %.2f %.2f %.2f re f\n", entre(-20, 500), entre(-20, 500), entre(100, 1000), entre(100, 900)); break;
        }
    }
}

static void pagina(texto *t, int n) {
    poner(t, ".9 .95 1 rg 0 0 1000 940 re f\n");
    if (n % 6 == 4) { /* un abanico: cada sector, su recorte */
        const double cx = entre(200, 800), cy = entre(200, 740);
        for (int i = 0; i < 7; i++) {
            const double a = i * 0.8976, b = a + 0.8976;
            poner(t, "q %.3f %.3f m %.3f %.3f l %.3f %.3f l h W n\n", cx, cy, cx + 1500 * cos(a), cy + 1500 * sin(a), cx + 1500 * cos(b),
                  cy + 1500 * sin(b));
            pintar(t);
            poner(t, "Q\n");
        }
        return;
    }
    for (int k = 0; k < 3; k++) {
        const int dentro = 1 + (int)azar(3);
        for (int j = 0; j < dentro; j++) {
            texto r = {0};
            if (n % 6 == 5) peine(&r, k == 0 ? 300 : 20 + (int)azar(40));
            else mancha(&r, entre(300, 700), entre(300, 640), entre(300, 700));
            poner(t, "q %s %s n\n", r.b, azar(2) ? "W" : "W*");
            if (azar(3) == 0) poner(t, "q %s W n Q\n", r.b);
            if (azar(3) == 0) poner(t, "%s W n\n", r.b);
            free(r.b);
            pintar(t);
        }
        for (int j = 0; j < dentro; j++) {
            poner(t, "Q\n");
            if (azar(2)) pintar(t);
        }
    }
}

int main(void) {
    static uint8_t uno[PX * PY * 4], varios[PX * PY * 4];
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        pagina(&t, i);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 1000 940] /Contents %d 0 R /Resources << /Font << /T << /Type /Font "
                       "/Subtype /Type1 /BaseFont /Helvetica >> >> /ExtGState << /G0 << /ca 1 /BM /Normal >> /G1 << /ca .4 >> "
                       "/G2 << /BM /Multiply >> >> >> >>", 4 + 2 * i);
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < PAGINAS; i++) {
        dibujar(d, i, PX, PY, 1, uno);
        size_t tinta = 0;
        for (size_t j = 0; j < sizeof(uno); j += 4) tinta += uno[j] != uno[0] || uno[j + 1] != uno[1];
        COMPROBAR(tinta > 10000, "página %d: casi vacía", i);
        for (int h = 2; h <= 8; h *= 2) {
            dibujar(d, i, PX, PY, h, varios);
            COMPROBAR(memcmp(uno, varios, sizeof(uno)) == 0, "página %d: distinta con 1 y con %d hilos", i, h);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("recorte_grande");
}
