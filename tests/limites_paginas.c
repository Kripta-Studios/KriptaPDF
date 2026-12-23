/* SPDX-License-Identifier: AGPL-3.0-only */
/* Páginas válidas que repiten mucho lo mismo (Kripta Studios): ni la memoria crece con las veces ni un tope quita nada.
 *  1. Con DefaultRGB, 20.000 `cs` y 20.000 `Do` por turnos entre nueve espacios Indexed de 20.000 elementos: cada uno se
 *     cambia una vez y vale para todas (ISO 32000-1, 8.6.5.6).
 *  2. Una imagen JBIG2 de 1000 x 1000 con 120 regiones a toda página, vacías, y un cuadro negro detrás de todas.
 * Sale con 0 si todo va bien. */
#include "prueba.h"
#include <sys/resource.h>

enum { LADO = 40, ESPACIOS = 9, ELEMENTOS = 20000, VECES = 20000, CAPAS = 120, MB = 1000 };

static size_t pico_mb(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#ifdef __APPLE__
    return (size_t)r.ru_maxrss >> 20;
#else
    return (size_t)r.ru_maxrss >> 10;
#endif
}

static void ver(pdf *p, int caso, const uint8_t color[3]) {
    pdf_acabar(p);
    bp_doc *d = pdf_abrir(p);
    static uint8_t px[LADO * LADO * 4];
    dibujar_igual(d, 0, LADO, px);
    comprobar_punto(px, LADO, caso, 20, 20, color, 1);
    bp_close(d);
    pdf_liberar(p);
}

static void por_defecto(void) {
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    poner(&t, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 40 40] /Contents 4 0 R /Resources << /ColorSpace << "
              "/DefaultRGB [/DeviceN [/R /G /B] /DeviceRGB 5 0 R]");
    for (int i = 0; i < ESPACIOS; i++) {
        poner(&t, " /C%d [/Indexed /DeviceRGB 1 <0000003366CC>", i);
        for (int k = 4; k < ELEMENTOS; k++) poner(&t, " 0");
        poner(&t, "]");
    }
    poner(&t, " >> /XObject << /I 6 0 R >> >> >>");
    pdf_objeto(&p, "%s", t.b);
    t.n = 0;
    for (int i = 0; i < VECES; i++) poner(&t, "/C%d cs /I Do\n", i % ESPACIOS);
    poner(&t, "1 sc 0 0 40 40 re f");
    pdf_contenido(&p, t.b);
    static const char gira[] = "{ 3 1 roll }";
    pdf_flujo(&p, gira, strlen(gira), "/FunctionType 4 /Domain [0 1 0 1 0 1] /Range [0 1 0 1 0 1]%s", "");
    t.n = 0;
    poner(&t, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 /ColorSpace [/Indexed /DeviceRGB 0 <3366CC>");
    for (int k = 4; k < ELEMENTOS; k++) poner(&t, " 0");
    poner(&t, "]");
    pdf_flujo(&p, "\0", 1, "%s", t.b);
    free(t.b);
    ver(&p, 1, (const uint8_t[3]){204, 51, 102});
    COMPROBAR(pico_mb() < MB, "DefaultRGB: %zu MB", pico_mb());
}

static void capas_jbig2(void) {
    static const char pagina[] = "00000000300001" "00000013" "000003e8000003e80000000000000000000000";
    static const char vacia[] = "00000001260001" "0000001c" "000003e8000003e80000000000000000020003fffdff02fefefeffac";
    static const char cuadro[] = "00000002260001" "00000022"
                                 "00000008000000080000000000000000000003fffdff02fefefefe72fb57ff7fffac";
    texto j = {0};
    uint8_t b[64];
    anadir(&j, b, de_hex(pagina, b, sizeof(b)));
    for (int i = 0; i < CAPAS; i++) anadir(&j, b, de_hex(vacia, b, sizeof(b)));
    anadir(&j, b, de_hex(cuadro, b, sizeof(b)));
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 40 40] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>");
    pdf_contenido(&p, "q 5000 0 0 5000 0 -4960 cm /I Do Q"); /* la esquina de arriba, a 5 puntos por píxel */
    pdf_flujo(&p, j.b, j.n, "/Type /XObject /Subtype /Image /Width 1000 /Height 1000 /ColorSpace /DeviceGray "
              "/BitsPerComponent 1 /Filter /JBIG2Decode%s", "");
    free(j.b);
    ver(&p, 2, (const uint8_t[3]){0, 0, 0});
}

int main(void) {
    por_defecto();
    capas_jbig2();
    return resultado("limites_paginas");
}
