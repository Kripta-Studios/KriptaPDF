/* SPDX-License-Identifier: AGPL-3.0-only */
/* Mosaicos por muestras en la lista del lienzo, y recortes con muchos bordes en cada fila (Kripta Studios; kripta_patron_mosaico.inc
 * y kripta_recortes_lote_franjas.inc). Páginas al azar con patrones que pinta el intérprete (texto, imagen, alfa o fusión dentro),
 * rectos, girados o de píxeles enteros, más grandes o más pequeños que la página; rellenos con recortes, alfa, modos de fusión y
 * máscaras suaves, dentro y fuera de formularios, y mezclados con lo que el lienzo aplaza. Con 1 hilo no hay lista y cada cosa se
 * pinta al llegar: con más tiene que salir lo mismo, byte a byte, y también si la página se dibuja dos veces. */
#include "prueba.h"

enum { PAGINAS = 48, PATRONES = 12, ANCHO = 620, ALTO = 560, PASOS = 26 };

static uint32_t semilla = 612251225u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static double entre(double a, double b) { return a + (b - a) * azar(100000) / 100000.0; }

static void figura(texto *t) {
    const double x = entre(-60, ANCHO), y = entre(-60, ALTO), w = entre(5, 500), h = entre(5, 450);
    switch (azar(6)) {
    case 0: poner(t, "0 0 %d %d re\n", ANCHO, ALTO); break;
    case 1: poner(t, "%.2f %.2f %.2f %.2f re\n", x, y, w, h); break;
    case 2: poner(t, "%d %d %d %d re\n", (int)x, (int)y, (int)w, (int)h); break;
    case 3: poner(t, "%.2f %.2f m %.2f %.2f %.2f %.2f %.2f %.2f c h\n", x, y, x + w, y, x + w, y + h, x, y + h); break;
    case 4: poner(t, "%.2f %.2f m %.2f %.2f l %.2f %.2f l h\n", x, y, x + w, y + h / 3, x + w / 2, y + h); break;
    default: for (int i = 0; i < 9; i++) poner(t, "%.2f %.2f %.2f %.2f re\n", x + 31.3 * i, y + 17.7 * i, 25.5, 40.2); break;
    }
}

/* Un peine: n dientes, que son 2n bordes en cada fila. */
static void peine(texto *t, int n, double x, double y, double ancho, double alto) {
    const double p = ancho / n;
    for (int i = 0; i < n; i++) {
        const double a = x + p * i, s = entre(-9, 9);
        poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l %.3f %.3f l h\n", a, y, a + p * entre(.2, 1.3), y, a + s + p * .6, y + alto, a + s, y + alto);
    }
}

static void otra_cosa(texto *t) {
    poner(t, "%.2f %.2f %.2f rg\n", entre(0, 1), entre(0, 1), entre(0, 1));
    switch (azar(6)) {
    case 0: poner(t, "BT /T %d Tf %.2f %.2f Td (Mosaico %d) Tj ET\n", 9 + (int)azar(60), entre(0, 400), entre(0, 500), (int)azar(1000)); break;
    case 1: poner(t, "%.2f w %.2f %.2f m %.2f %.2f l S\n", entre(0, 5), entre(0, ANCHO), entre(0, ALTO), entre(0, ANCHO), entre(0, ALTO)); break;
    case 2: poner(t, "q %.2f 0 0 %.2f %.2f %.2f cm /I Do Q\n", entre(20, 300), entre(20, 300), entre(0, 300), entre(0, 300)); break;
    case 3: poner(t, "/F%d Do\n", (int)azar(2)); break;
    default: figura(t); poner(t, "f\n"); break;
    }
}

static void pagina(texto *t) {
    for (int k = 0; k < PASOS; k++) {
        poner(t, "q\n");
        switch (azar(5)) {
        case 0: figura(t); poner(t, "W n\n"); break;
        case 1: figura(t); poner(t, "W n\n"); figura(t); poner(t, "W* n\n"); break;
        case 2: peine(t, 6 + (int)azar(120), entre(-40, 300), entre(-40, 300), entre(60, 600), entre(20, 500)); poner(t, azar(2) ? "W n\n" : "W* n\n"); break;
        default: break;
        }
        if (azar(3) == 0) poner(t, "/G%d gs\n", (int)azar(4));
        for (int j = 0; j < 1 + (int)azar(3); j++) {
            if (azar(5) < 2) {
                poner(t, "/Pattern cs /P%d scn\n", (int)azar(PATRONES));
                figura(t);
                poner(t, "f\n");
            } else otra_cosa(t);
        }
        poner(t, "Q\n");
    }
}

int main(void) {
    static uint8_t una[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    const int base = 3 + 2 * PAGINAS;
    texto r = {0};
    poner(&r, "/Font << /T %d 0 R >> /XObject << /I %d 0 R /F0 %d 0 R /F1 %d 0 R >> /ExtGState << /G0 << /ca .5 >> /G1 << /BM /Multiply >> "
              "/G2 << /ca .7 /BM /Screen >> /G3 << /SMask << /S /Luminosity /G %d 0 R >> >> >> /Pattern <<", base, base + 1, base + 2, base + 3, base + 4);
    for (int i = 0; i < PATRONES; i++) poner(&r, " /P%d %d 0 R", i, base + 5 + i);
    poner(&r, " >>");
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << %s >> >>", ANCHO, ALTO, 4 + 2 * i, r.b);
        pagina(&t);
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_flujo(&p, "\x10\x80\xF0\x40\xC0\x20", 6, "/Type /XObject /Subtype /Image /Width 3 /Height 2 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    /* un formulario suelto y un grupo con alfa, los dos con un mosaico dentro */
    const char *f = "q 30.3 40.7 300.2 250.6 re W n /Pattern cs /P0 scn 0 0 620 560 re f Q /P3 scn 300 300 200 200 re f";
    for (int k = 0; k < 2; k++)
        pdf_flujo(&p, f, strlen(f), "/Type /XObject /Subtype /Form /BBox [0 0 620 560] %s /Resources << /Pattern << /P0 %d 0 R /P3 %d 0 R >> >>",
                  k ? "/Group << /S /Transparency >>" : "", base + 5, base + 8);
    const char *m = ".3 g 0 0 620 560 re f 1 g 100 80 300 400 re f";
    pdf_flujo(&p, m, strlen(m), "/Type /XObject /Subtype /Form /BBox [0 0 620 560] /Group << /S /Transparency /CS /DeviceGray >>");
    for (int i = 0; i < PATRONES; i++) {
        static const char *const matriz[] = {"1 0 0 1 0 0", "1 0 0 1 7 3", "1.37 0 0 1.37 2.3 5.1", ".9 .35 -.35 .9 3 4", "0 1.1 -1.1 0 9 2", "3.3 0 0 -2.7 -20 11"};
        const int lado = i % 4 == 3 ? 300 : 20 + 9 * i;
        texto t = {0};
        if (i % 3) poner(&t, "%.2f .8 %.2f rg 0 0 %d %d re f\n", entre(0, 1), entre(0, 1), lado, lado);
        if (i % 5 == 4) poner(&t, "/M gs\n");
        poner(&t, ".1 .2 %.2f rg BT /T %d Tf 1 %d Td (Ag%d) Tj ET /A gs 1 0 0 rg %d 2 %d %d re f q %d 0 0 %d 3 3 cm /I Do Q\n", entre(0, 1), lado / 2,
              lado / 3, i, lado / 2, lado / 2, lado / 3, lado / 4, lado / 5);
        pdf_flujo(&p, t.b, t.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 %d %d] /XStep %d /YStep %d /Matrix [%s] /Resources "
                  "<< /Font << /T %d 0 R >> /XObject << /I %d 0 R >> /ExtGState << /A << /ca .4 >> /M << /BM /Multiply >> >> >>",
                  lado, lado, lado + (i % 4 == 1 ? 6 : 0), lado, matriz[i % 6], base, base + 1);
        free(t.b);
    }
    free(r.b);
    pdf_acabar(&p);
    int con_tinta = 0;
    for (int k = 0; k < PAGINAS; k++) {
        static const int hilos[] = {1, 2, 4, 8, 8};
        bp_doc *d = NULL;
        for (int h = 0; h < 5; h++) { /* la última, en el documento de la anterior */
            if (h < 4) {
                if (d) bp_close(d);
                d = pdf_abrir(&p);
            }
            dibujar(d, k, ANCHO, ALTO, hilos[h], h ? otra : una);
            int mal = 0, donde = 0;
            for (int i = 0; h && i < ANCHO * ALTO; i++)
                if (memcmp(una + 4 * i, otra + 4 * i, 4) != 0 && mal++ == 0) donde = i;
            COMPROBAR(mal == 0, "página %d: con %d hilos, %d píxeles distintos; el primero, (%d, %d)", k + 1, hilos[h], mal, donde % ANCHO, donde / ANCHO);
        }
        bp_close(d);
        for (int i = 0; i < ANCHO * ALTO * 4; i++)
            if (una[i] != 255) { con_tinta++; break; }
    }
    COMPROBAR(con_tinta == PAGINAS, "solo %d páginas de %d tienen algo pintado", con_tinta, PAGINAS);
    pdf_liberar(&p);
    return resultado("mosaico_franjas");
}
