/* SPDX-License-Identifier: AGPL-3.0-only */
/* Trazos que se pintan tramo a tramo: guiones de cualquier grosor, rectas sueltas y líneas quebradas (Kripta Studios;
 * kripta_trazo_diferido.inc, trazo_capturar_tramos; ISO 32000-1, 8.4.3 y 8.5.3.2). Van a la lista del lienzo y cada franja pinta
 * sus filas. Páginas al azar con todos los remates y uniones, grosores de 0 a 40, transparencia, modos de fusión, matrices giradas y
 * estiradas, recortes, y trazos de más y de menos tramos que TRAZO_TRAMOS. Con 1 hilo no hay lista: con 2, 4 y 8 tiene que salir lo
 * mismo, byte a byte, y las ventanas con 4 hilos, como con 1. */
#include "prueba.h"

enum { PAGINAS = 16, ANCHO = 600, ALTO = 560, GRANDE = 3 };

static uint32_t semilla = 261220267u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static double entre(double a, double b) { return a + (b - a) * azar(100000) / 100000.0; }

static void guiones(texto *t) {
    static const char *const v[] = {"[] 0", "[3 2] 0", "[3 2] 1.5", "[7 3 1 3] 0", "[0 4] 0", "[5] 2", "[.4 .3] 0", "[20 .5] 7", "[.05 .05] 0", "[60 30] 11"};
    poner(t, "%s d\n", v[azar(10)]);
}

static void trazo(texto *t) {
    static const double grosor[] = {0, 0.1, 0.25, 0.5, 0.75, 1, 1.5, 2, 4, 9, 20, 40};
    guiones(t);
    poner(t, "%.2f w %d J %d j %.1f M %.2f %.2f %.2f RG\n", grosor[azar(12)], (int)azar(3), (int)azar(3), azar(3) ? 10.0 : 1.4, entre(0, .9), entre(0, .9), entre(0, .9));
    const double x = entre(-20, 500), y = entre(-20, 500);
    switch (azar(8)) {
    case 0: case 1: poner(t, "%.2f %.2f m %.2f %.2f l S\n", x, y, entre(0, 600), y); break;
    case 2: poner(t, "%.2f %.2f m %.2f %.2f l S\n", x, y, x, entre(0, 560)); break;
    case 3: poner(t, "%.2f %.2f m %.2f %.2f l S\n", x, y, entre(0, 600), entre(0, 560)); break;
    case 4: poner(t, "%.2f %.2f %.2f %.2f re S\n", x, y, entre(1, 300), entre(1, 300)); break;
    case 5: poner(t, "%.2f %.2f m %.2f %.2f %.2f %.2f %.2f %.2f c %s\n", x, y, entre(0, 600), entre(0, 560), entre(0, 600), entre(0, 560), entre(0, 600), entre(0, 560), azar(2) ? "S" : "s"); break;
    case 6: poner(t, "%.2f %.2f m %.2f %.2f l S\n", x, y, x, y); break; /* un punto */
    default: {
        const bool larga = azar(9) == 0;
        if (larga) poner(t, "[] 0 d %s w ", azar(2) ? ".3" : "1");
        poner(t, "%.2f %.2f m ", x, y);
        for (int i = larga ? 5000 : 2 + (int)azar(40); i > 0; i--)
            poner(t, "%.2f %.2f l%s", larga ? x + entre(0, 60) : entre(0, 600), larga ? y + entre(0, 60) : entre(0, 560), i % 20 ? " " : "\n");
        poner(t, "S\n");
        break;
    }
    }
}

int main(void) {
    static uint8_t uno[GRANDE * ANCHO * GRANDE * ALTO * 4], varios[GRANDE * ANCHO * GRANDE * ALTO * 4];
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] %s /Contents %d 0 R /Resources << /ExtGState << /G0 << /CA .5 >> "
                       "/G1 << /BM /Multiply >> /G2 << /CA 1 /BM /Normal >> >> >> >>", ANCHO, ALTO, i % 8 == 5 ? "/Rotate 90" : "", 4 + 2 * i);
        poner(&t, ".9 .95 .8 rg 40 40 380 400 re f\n");
        for (int k = 0; k < 30; k++) {
            poner(&t, "q\n");
            if (azar(4) == 0) poner(&t, "%.2f %.2f %.2f %.2f re W n\n", entre(0, 300), entre(0, 300), entre(20, 300), entre(20, 300));
            if (azar(4) == 0) poner(&t, "/G%d gs\n", (int)azar(3));
            switch (azar(6)) {
            case 0: poner(&t, "%.3f %.3f %.3f %.3f 40 -20 cm\n", entre(.5, 1.5), entre(-.5, .5), entre(-.5, .5), entre(.5, 1.5)); break;
            case 1: poner(&t, "2.5 0 0 .4 0 100 cm\n"); break;
            }
            for (int j = 1 + (int)azar(3); j > 0; j--) trazo(&t);
            poner(&t, "Q\n");
        }
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    pdf_acabar(&p);
    static const int hilos[] = {1, 2, 4, 8};
    for (int k = 0; k < PAGINAS; k++) {
        const int f = k % 4 == 3 ? GRANDE : 1, w = f * (k % 8 == 5 ? ALTO : ANCHO), h = f * (k % 8 == 5 ? ANCHO : ALTO);
        bp_doc *d = pdf_abrir(&p);
        for (int j = 0; j < 4; j++) {
            dibujar(d, k, w, h, hilos[j], j ? varios : uno);
            int mal = 0, donde = 0;
            for (int i = 0; j && i < w * h; i++)
                if (memcmp(uno + 4 * i, varios + 4 * i, 4) != 0 && mal++ == 0) donde = i;
            COMPROBAR(mal == 0, "página %d: con %d hilos, %d píxeles distintos; el primero, (%d, %d)", k + 1, hilos[j], mal, donde % w, donde / w);
        }
        const int alto = h / 3 - 5; /* empiezan en filas que no son múltiplo de 16 */
        for (int v = 0; v < 3; v++) {
            for (int j = 0; j < 2; j++) {
                bp_render_opts o = {0};
                o.num_threads = j ? 4 : 1;
                o.use_viewport = 1;
                o.vx1 = 1.0;
                o.vy0 = (double)(v * alto + 7) / h;
                o.vy1 = (double)(v * alto + 7 + alto) / h;
                COMPROBAR(bp_render_page(d, k, w, alto, &o, j ? varios : uno) == 0, "página %d: no dibuja la ventana %d", k + 1, v);
            }
            COMPROBAR(memcmp(uno, varios, (size_t)w * (size_t)alto * 4u) == 0, "página %d, ventana %d: con 4 hilos no sale como con 1", k + 1, v);
        }
        bp_close(d);
    }
    pdf_liberar(&p);
    return resultado("trazos_tramos");
}
