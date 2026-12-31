/* SPDX-License-Identifier: AGPL-3.0-only */
/* /ToUnicode con el nombre de un CMap de identidad (Kripta Studios). Una fuente compuesta sin programa se dibuja con
 * una cara del sistema, que no entiende de CID: el glifo sale del Unicode de cada código, y ese lo da /ToUnicode, que
 * es un flujo con un CMap (ISO 32000-1, 9.10.3). Hay productores que ponen en su lugar el nombre de un CMap
 * predefinido, /Identity-H o /Identity-V (9.7.5.2): el código de dos bytes es su Unicode. La cara es la de cara.h.
 * Cada página de 300 x 100 escribe <00414E2D> con cuerpo 100; los anchos son los de la cara, 600 y 1000:
 *  1. /ToUnicode /Identity-H: la A y, en x = 60, la caja ancha y baja de U+4E2D.
 *  2. /ToUnicode /Identity-V: igual.
 *  3. /ToUnicode en un flujo que dice lo mismo: igual.
 * Sale con 0 si todo va bien. */
#include "cara.h"

enum { ANCHO = 300, ALTO = 100, PAGINAS = 3 };

static const char identidad[] = "/CIDInit /ProcSet findresource begin 12 dict begin begincmap /CMapType 2 def\n"
                                "1 begincodespacerange <0000> <FFFF> endcodespacerange\n"
                                "1 beginbfrange <0000> <FFFF> <0000> endbfrange\nendcmap end end\n";

int main(void) {
    static const char *const tounicode[PAGINAS] = {"/Identity-H", "/Identity-V", "6 0 R"};
    cara_escribir("CajaIdentidad.ttf");
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 7, 2);
    pdf_contenido(&p, "BT /F1 100 Tf <00414E2D> Tj ET");
    pdf_objeto(&p, "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /CajaIdentidad /DW %d /W [19999 20013 1000]"
                   " /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> >>", (int)CARA_AVANCE_A);
    pdf_objeto(&p, "[4 0 R]");
    pdf_flujo(&p, identidad, strlen(identidad), "%s", "");
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 3 0 R"
                       " /Resources << /Font << /F1 %d 0 R >> >> >>", (int)ANCHO, (int)ALTO, 8 + 2 * i);
        pdf_objeto(&p, "<< /Type /Font /Subtype /Type0 /BaseFont /CajaIdentidad /Encoding /Identity-H"
                       " /DescendantFonts 5 0 R /ToUnicode %s >>", tounicode[i]);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[PAGINAS][ANCHO * ALTO * 4];
    for (int i = 0; i < PAGINAS; i++) {
        cara_dibujar(d, i, ANCHO, ALTO, px[i]);
        const cara_tinta t = cara_medir(px[i], ANCHO, ALTO);
        const int tinta = CARA_ANCHO_A / 10 * ALTO + 100 * CARA_ALTO_OTRO / 10;
        COMPROBAR(t.n == tinta && t.x0 == 0 && t.x1 == CARA_AVANCE_A / 10 + 100 && t.y1 == ALTO,
                  "/ToUnicode %s: hay %d píxeles de tinta entre x = %d y %d, y no los %d de la A y la caja hasta %d",
                  tounicode[i], t.n, t.x0, t.x1, tinta, CARA_AVANCE_A / 10 + 100);
        COMPROBAR(memcmp(px[i], px[0], sizeof(px[0])) == 0, "/ToUnicode %s no sale como /Identity-H", tounicode[i]);
    }
    bp_close(d);
    pdf_liberar(&p);
    remove("CajaIdentidad.ttf");
    return resultado("tounicode_identidad");
}
