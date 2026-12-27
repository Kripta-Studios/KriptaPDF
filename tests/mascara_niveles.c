/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de máscaras de luminosidad con cualquier nivel de instrucciones (Kripta Studios): la máscara es una foto de colores
 * al azar y encima va un relleno liso o una foto con cada modo de fusión. La luminosidad se suma con cuentas fundidas, y si
 * una copia del bucle no las funde, algún píxel sale un nivel distinto. Sale con 0 si va bien. */
#include "prueba.h"

enum { LADO = 600, FOTO = 300 };

static void prueba(const char *modo, const char *espacio, uint32_t semilla) {
    static uint8_t px[LADO * LADO * 4], foto[FOTO * FOTO * 3];
    uint64_t g = 0x9E3779B97F4A7C15ULL * semilla;
    for (size_t i = 0; i < sizeof(foto); i++) {
        g ^= g >> 12;
        g ^= g << 25;
        g ^= g >> 27;
        foto[i] = (uint8_t)((g * 0x2545F4914F6CDD1DULL) >> 56);
    }
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /ExtGState << /G << /BM /%s"
                   " /SMask << /Type /Mask /S /Luminosity /G 5 0 R >> >> >> /XObject << /I 6 0 R >> >> >>", LADO, LADO, modo);
    pdf_contenido(&p, "0.9 0.8 0.3 rg 0 0 600 300 re f /G gs 0.2 0.5 0.7 rg 0 0 600 600 re f q 300 0 0 300 150 150 cm /I Do Q");
    static const char masc[] = "q 600 0 0 600 0 0 cm /I Do Q";
    pdf_flujo(&p, masc, sizeof(masc) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Resources << /XObject << /I 6 0 R >> >>"
                                         " /Group << /S /Transparency /CS /%s >>", LADO, LADO, espacio);
    pdf_flujo(&p, foto, sizeof(foto), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceRGB",
              FOTO, FOTO);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    static const char *modo[] = {"Normal", "Multiply", "Screen", "Overlay", "SoftLight", "Luminosity"};
    for (uint32_t i = 0; i < 12; i++) prueba(modo[i % 6], i & 1 ? "DeviceGray" : "DeviceRGB", i + 1);
    return resultado("mascara_niveles");
}
