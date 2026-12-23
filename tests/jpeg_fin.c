/* SPDX-License-Identifier: AGPL-3.0-only */
/* DCTDecode (ISO 32000-1, 7.4.8). JPEG secuencial de uno o dos MCU de 8 × 8, gris medio.
 * Sin el marcador final EOI solo se recupera una pasada completa. */
#include "prueba.h"

enum { LADO = 32 };

static void caso(const char *nombre, int ancho, bool reinicio, const char *fin, bool completo) {
    /* Cada una de las dos tablas de Huffman da el símbolo cero con un solo bit a cero:
     * diferencia DC nula y fin de bloque. Los tres componentes de un MCU ocupan seis bits. */
    texto jpg = {0};
    uint8_t cab[256];
    const size_t n = de_hex(
        "ffd8ffdb004300"
        "0101010101010101010101010101010101010101010101010101010101010101"
        "0101010101010101010101010101010101010101010101010101010101010101"
        "ffc40026"
        "000100000000000000000000000000000000"
        "100100000000000000000000000000000000", cab, sizeof(cab));
    anadir(&jpg, cab, n);
    uint8_t marco[] = {255,192,0,17,8,0,8,0,(uint8_t)ancho,3,1,17,0,2,17,0,3,17,0};
    anadir(&jpg, marco, sizeof(marco));
    if (reinicio) anadir(&jpg, "\xff\xdd\x00\x04\x00\x01", 6);
    anadir(&jpg, "\xff\xda\x00\x0c\x03\x01\x00\x02\x00\x03\x00\x00\x3f\x00", 14);
    size_t nf = de_hex(fin, cab, sizeof(cab));
    anadir(&jpg, cab, nf);

    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 32 32] /Resources << /XObject << /I 5 0 R >> >>"
                   " /Contents 4 0 R >>");
    pdf_contenido(&p, "32 0 0 32 0 0 cm /I Do");
    pdf_flujo(&p, jpg.b, jpg.n, "/Type /XObject /Subtype /Image /ColorSpace /DeviceRGB /Width %d /Height 8"
              " /BitsPerComponent 8 /Filter /DCTDecode", ancho);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    uint8_t px[LADO * LADO * 4];
    dibujar_igual(d, 0, LADO, px);
    const int v = completo ? 128 : 255;
    for (size_t i = 0; i < sizeof(px); i += 4) {
        if (px[i] == v && px[i + 1] == v && px[i + 2] == v) continue;
        COMPROBAR(false, "%s: píxel %zu = (%u, %u, %u), esperado gris %d", nombre, i / 4, px[i], px[i + 1], px[i + 2], v);
        break;
    }
    bp_close(d);
    pdf_liberar(&p);
    free(jpg.b);
}

int main(void) {
    caso("con EOI", 8, false, "03ffd9", true);
    caso("sin EOI", 8, false, "03", true);
    caso("dos MCU y RST", 16, true, "03ffd003", true);
    caso("datos tras el último MCU", 16, true, "03ffd003010203040506", true);
    caso("faltan bits del segundo MCU", 16, false, "00", false);
    caso("falta un intervalo", 16, true, "03", false);
    return resultado("jpeg_fin");
}
