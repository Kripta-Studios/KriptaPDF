/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del lienzo diferido que se vuelve a abrir (Kripta Studios; src/dibujo/kripta_lienzo_recortes.inc, bp_ld_reabrir). Una imagen
 * lo vacía; los recortes y el texto de detrás tienen que volver a él. Si no, cada recorte escribe la máscara de la página
 * entera: con la imagen delante la página cuesta mucho más que con ella detrás. Y con cualquier número de hilos, los mismos
 * bytes. */
#include "prueba.h"
#include <sys/resource.h>

enum { ANCHO = 2000, ALTO = 2400, TROZOS = 2000 };

static double cpu(void) {
    struct rusage u;
    getrusage(RUSAGE_SELF, &u);
    return (double)u.ru_utime.tv_sec + (double)u.ru_stime.tv_sec + 1e-6 * ((double)u.ru_utime.tv_usec + (double)u.ru_stime.tv_usec);
}

static void trozos(texto *t, bool grande) {
    for (int i = 0; i < TROZOS; i++) {
        const double x = 20 + 48 * (i % 40), y = 100 + 45 * (i / 40);
        if (grande) poner(t, "q %.2f %.2f %d %d re W* n ", 0.1 * i, 0.05 * i, ANCHO * 7 / 10, ALTO * 7 / 10); /* todos distintos: ninguna máscara se repite */
        else poner(t, "q %.2f %.2f 40.3 30.7 re W n ", x, y);
        poner(t, "0 0 .%d rg BT /T 9 Tf %.2f %.2f Td (T%d) Tj ET Q\n", 1 + i % 9, x, y + 10, i);
    }
}

int main(void) {
    static const char imagen[] = "q 60 0 0 60 1900 20 cm /I Do Q\n";
    pdf p = {0};
    pdf_arbol(&p, 4, 3, 2);
    for (int k = 0; k < 4; k++) {
        texto t = {0};
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /Font << /T 11 0 R >> "
                       "/XObject << /I 12 0 R >> >> >>", ANCHO, ALTO, 4 + 2 * k);
        if (k % 2 == 0) poner(&t, "%s", imagen);
        trozos(&t, k >= 2);
        if (k % 2 == 1) poner(&t, "%s", imagen);
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    pdf_flujo(&p, "\x10\x80\xF0\x40\xC0\x20", 6, "/Type /XObject /Subtype /Image /Width 3 /Height 2 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    pdf_acabar(&p);
    const size_t n = (size_t)ANCHO * ALTO * 4;
    uint8_t *una = malloc(n), *otra = malloc(n);
    COMPROBAR(una && otra, "sin memoria");
    for (int k = 0; k < 4 && una && otra; k++) {
        static const int hilos[] = {1, 2, 4, 8};
        for (int h = 0; h < 4; h++) {
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, k, ANCHO, ALTO, hilos[h], h ? otra : una);
            bp_close(d);
            COMPROBAR(h == 0 || memcmp(una, otra, n) == 0, "página %d: distinta con %d hilos", k + 1, hilos[h]);
        }
    }
    double t[2] = {1e9, 1e9};
    for (int v = 0; v < 6 && una; v++) { /* lo menos de tres, por si la máquina está ocupada */
        bp_doc *d = pdf_abrir(&p);
        const double a = cpu();
        dibujar(d, 2 + v % 2, ANCHO, ALTO, 4, una);
        const double c = cpu() - a;
        if (c < t[v % 2]) t[v % 2] = c;
        bp_close(d);
    }
    COMPROBAR(t[0] < 2.0 * t[1] + 0.05, "con la imagen delante, %.0f ms de CPU; detrás, %.0f", 1e3 * t[0], 1e3 * t[1]);
    free(una);
    free(otra);
    pdf_liberar(&p);
    return resultado("lienzo_reabierto");
}
