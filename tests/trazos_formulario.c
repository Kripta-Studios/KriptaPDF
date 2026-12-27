/* SPDX-License-Identifier: AGPL-3.0-only */
/* Trazos dentro de formularios del tamaño de la página (Kripta Studios; bp_ld_trazos_geo, kripta_lienzo_franjas.inc). El lienzo hijo
 * de un formulario guarda los trazos y sigue por franjas: un subrayado o unas marcas de corte ya no lo cierran. Páginas al azar con
 * formularios que mezclan texto, rellenos, recortes y rectas de todas clases (finas, gruesas, oblicuas, en serie, con guiones, con alfa
 * o fusión), en grupo o no, girados, con su /BBox cortando, y unos dentro de otros. Con 1 hilo no hay lista y cada cosa se pinta al
 * llegar: con más tiene que salir lo mismo, byte a byte. */
#include "prueba.h"

enum { PAGINAS = 32, FORMAS = 10, ANCHO = 640, ALTO = 600, PX = 1120, PY = 1050 };

static uint32_t semilla = 726122025u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static double entre(double a, double b) { return a + (b - a) * azar(100000) / 100000.0; }

static void rectas(texto *t) {
    static const char *const guion[] = {"[] 0 d", "[] 0 d", "[] 0 d", "[7 3] 2 d", "[1 4] 0 d"};
    poner(t, "%.2f %.2f %.2f RG %d J %s %.3f w\n", entre(0, 1), entre(0, 1), entre(0, 1), (int)azar(3), guion[azar(5)],
          azar(3) ? entre(0, 1.2) : entre(1, 14));
    const int n = azar(4) ? 1 + (int)azar(3) : 20 + (int)azar(60);
    double x = entre(-20, ANCHO), y = entre(-20, ALTO);
    const double dx = entre(0.3, 6), dy = azar(2) ? 0.0 : entre(-3, 3), lx = azar(3) ? 0.0 : entre(-200, 200), ly = azar(3) ? entre(10, 500) : 0.0;
    const bool juntas = azar(2);
    for (int i = 0; i < n; i++, x += dx, y += dy) {
        poner(t, "%.3f %.3f m %.3f %.3f l\n", x, y, x + (lx == 0.0 && ly == 0.0 ? entre(5, 400) : lx), y + ly);
        if (azar(9) == 0) poner(t, "%.3f %.3f l\n", x + 30, y + 41);
        if (!juntas) poner(t, "S\n");
    }
    if (juntas) poner(t, "S\n");
}

static void cosa(texto *t, int formas) {
    poner(t, "%.2f %.2f %.2f rg\n", entre(0, 1), entre(0, 1), entre(0, 1));
    switch (azar(formas ? 8 : 7)) {
    case 0: poner(t, "BT /T %d Tf %.2f %.2f Td (Subrayado %d) Tj ET\n", 7 + (int)azar(40), entre(0, 500), entre(0, 560), (int)azar(1000)); break;
    case 1: poner(t, "%.2f %.2f %.2f %.2f re f\n", entre(-20, 600), entre(-20, 560), entre(1, 300), entre(1, 200)); break;
    case 2: poner(t, "%.2f %.2f m %.2f %.2f %.2f %.2f %.2f %.2f c h B\n", entre(0, 600), entre(0, 560), entre(0, 600), entre(0, 560), entre(0, 600),
                  entre(0, 560), entre(0, 600), entre(0, 560)); break;
    case 3: poner(t, "/G%d gs\n", (int)azar(4)); break;
    case 7: poner(t, "/F%d Do\n", (int)azar((uint32_t)formas)); break;
    default: rectas(t); break;
    }
}

static void contenido(texto *t, int pasos, int formas) {
    for (int k = 0; k < pasos; k++) {
        poner(t, "q\n");
        if (azar(4) == 0) poner(t, "%.2f %.2f %.2f %.2f re W n\n", entre(-10, 300), entre(-10, 300), entre(50, 600), entre(50, 500));
        for (int j = 0; j < 1 + (int)azar(4); j++) cosa(t, formas);
        poner(t, "Q\n");
    }
}

int main(void) {
    static uint8_t uno[PX * PY * 4], varios[PX * PY * 4];
    static const char *const matriz[] = {"1 0 0 1 0 0", "1 0 0 1 0 0", "1 0 0 1 3.3 -7.7", ".98 0 0 .98 5 5", "0 1 -1 0 620 0", ".96 .1 -.1 .96 9 -20"};
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    const int base = 3 + 2 * PAGINAS;
    texto r = {0};
    poner(&r, "/Font << /T %d 0 R >> /ExtGState << /G0 << /CA .5 /ca .6 >> /G1 << /BM /Multiply >> /G2 << /CA 1 /ca 1 /BM /Normal >> /G3 << /CA .8 >> >> "
              "/XObject <<", base);
    for (int i = 0; i < FORMAS; i++) poner(&r, " /F%d %d 0 R", i, base + 1 + i);
    poner(&r, " >>");
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << %s >> >>", ANCHO, ALTO, 4 + 2 * i, r.b);
        for (int k = 0; k < 5; k++) {
            if (azar(2)) contenido(&t, 1, 0);
            poner(&t, "q\n%s", azar(4) ? "" : "/G0 gs\n");
            poner(&t, "/F%d Do\nQ\n", (int)azar(FORMAS));
        }
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    for (int i = 0; i < FORMAS; i++) { /* cada uno puede llamar a los anteriores */
        texto t = {0};
        contenido(&t, 3 + (int)azar(9), i);
        const bool corta = azar(3) == 0;
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [%s] /Matrix [%s] %s /Resources << %s >>",
                  corta ? "11.4 20.7 600.2 580.9" : "0 0 640 600", matriz[azar(6)],
                  azar(2) ? "" : azar(2) ? "/Group << /S /Transparency >>" : "/Group << /S /Transparency /I true >>", r.b);
        free(t.b);
    }
    free(r.b);
    pdf_acabar(&p);
    int con_tinta = 0;
    for (int k = 0; k < PAGINAS; k++) {
        static const int hilos[] = {1, 2, 4, 8};
        const int w = k % 2 ? PX : ANCHO, h = k % 2 ? PY : ALTO; /* a su tamaño y más grande que una textura */
        bp_doc *d = pdf_abrir(&p);
        for (int j = 0; j < 4; j++) {
            dibujar(d, k, w, h, hilos[j], j ? varios : uno);
            int mal = 0, donde = 0;
            for (int i = 0; j && i < w * h; i++)
                if (memcmp(uno + 4 * i, varios + 4 * i, 4) != 0 && mal++ == 0) donde = i;
            COMPROBAR(mal == 0, "página %d: con %d hilos, %d píxeles distintos; el primero, (%d, %d)", k + 1, hilos[j], mal, donde % w, donde / w);
        }
        bp_close(d);
        for (int i = 0; i < w * h * 4; i++)
            if (uno[i] != 255) { con_tinta++; break; }
    }
    COMPROBAR(con_tinta == PAGINAS, "solo %d páginas de %d tienen algo pintado", con_tinta, PAGINAS);
    pdf_liberar(&p);
    return resultado("trazos_formulario");
}
