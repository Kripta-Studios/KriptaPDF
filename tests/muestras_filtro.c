/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las muestras que da un filtro (Kripta Studios): un JPEG de dos componentes (ISO 32000-1, 7.4.8: una, dos, tres o
 * cuatro) y la clave de color de un JPX de 12 bits, que va en sus muestras y no en las de 8 bits (8.9.6.4). Cada imagen llena
 * una página de 40 x 40 puntos:
 *  1. DeviceN de dos tintas: a la izquierda (51, 255) y a la derecha (204, 0); la función da (primera, segunda, 0).
 *  2. Gris de 12 bits: arriba 100 y 4000, abajo 1500 y 300, con /Mask [0 1000].
 * Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 40 };

static const char jpeg2[] =
    "ffd8ffdb00430001010101010101010101010101010101010101010101010101010101010101010101010101010101010101010101010101010101"
    "010101010101010101010101ffc0000e080008001002011100021100ffc4002700010100000000000000000000000000000b0a1001000000000000"
    "00000000000000000000ffda000a0201000200003f009975fc132000efffd9";
static const char jpx12[] =
    "ff4fff5100290000000000080000000800000000000000000000000800000008000000000000000000010b0101ff52000c00000001000004040001"
    "ff5c00044060ff90000a00000000004f0001ff93cfe4f8115047011674d85cc108000017984a00c082a40ca5b05359fec4a0fb9f86079506948fe9"
    "4f0c0b47d893fa53c47dca6890794f8303ca834a47f4a789097fffd9";

int main(void) {
    static const char funcion[] = "{ 0 }";
    uint8_t dct[256], jpx[256];
    const size_t n_dct = de_hex(jpeg2, dct, sizeof(dct)), n_jpx = de_hex(jpx12, jpx, sizeof(jpx));
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 3);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 40 40] /Contents %d 0 R"
                       " /Resources << /XObject << /I %d 0 R >> >> >>", 4 + 3 * i, 5 + 3 * i);
        pdf_contenido(&p, "40 0 0 40 0 0 cm /I Do");
        if (i == 0) pdf_flujo(&p, dct, n_dct, "/Type /XObject /Subtype /Image /Width 16 /Height 8 /BitsPerComponent 8"
                              " /Filter /DCTDecode /ColorSpace [/DeviceN [/A /B] /DeviceRGB 9 0 R]");
        else pdf_flujo(&p, jpx, n_jpx, "/Type /XObject /Subtype /Image /Width 8 /Height 8 /Filter /JPXDecode"
                       " /ColorSpace /DeviceGray /Mask [0 1000]");
    }
    pdf_flujo(&p, funcion, sizeof(funcion) - 1, "/FunctionType 4 /Domain [0 1 0 1] /Range [0 1 0 1 0 1]");
    pdf_acabar(&p);

    static const uint8_t espera[2][4][3] = {{{51, 255, 0}, {204, 0, 0}, {51, 255, 0}, {204, 0, 0}},
                                            {{255, 255, 255}, {249, 249, 249}, {93, 93, 93}, {255, 255, 255}}};
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < 2; i++) {
        dibujar_igual(d, i, LADO, px);
        for (int k = 0; k < 4; k++) comprobar_punto(px, LADO, i, k & 1 ? 30 : 10, k & 2 ? 10 : 30, espera[i][k], 2);
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("muestras_filtro");
}
