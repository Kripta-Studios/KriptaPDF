/* SPDX-License-Identifier: AGPL-3.0-only */
/* Códigos sin nombre en una fuente sin incrustar que no es TrueType (Kripta Studios; ISO 32000-1, 9.6.6.2). El glifo
 * de un código sale del nombre que le da la codificación; un código al que no se lo da es .notdef: no pinta, y sin
 * programa ocupa lo que un espacio. Buscar el código en los 'cmap' de la cara es la regla de las TrueType (9.6.6.4).
 * La cara sustituta es la de cara.h, cuyo 'cmap' de Macintosh lleva 0x9B, que StandardEncoding no nombra, a una caja
 * ancha y baja. Cada página de 300 x 100 escribe con cuerpo 100:
 *  1. <9B41> en una Type 1 sin /Encoding: sale igual que
 *  2. « A»: un hueco de 400 y la A.
 *  3. <0141> con /WinAnsiEncoding, que no nombra los códigos de control: igual.
 *  4. <9B41> con /Widths: el hueco mide lo que dice /Widths para ese código, 700.
 *  5. <9B41> con /Differences que nombran 0x9B como /A: pinta la A.
 *  6. <9B41> en una TrueType: el código se busca en el 'cmap' de Macintosh y pinta la caja ancha y baja.
 *  7. <9B41> en una Type 1 simbólica: su codificación es la del programa, que no está; valen los códigos de la cara.
 * Sale con 0 si todo va bien. */
#include "cara.h"

enum { ANCHO = 300, ALTO = 100, PAGINAS = 7 };

static const struct {
    const char *cadena, *fuente;
} pag[PAGINAS] = {
    {"<9B41>", "/Type1"},
    {"( A)", "/Type1"},
    {"<0141>", "/Type1 /Encoding /WinAnsiEncoding"},
    {"<9B41>", "/Type1 /FirstChar 65 /LastChar 155 /Widths [600 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0"
               " 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0"
               " 0 0 0 0 0 0 0 700]"},
    {"<9B41>", "/Type1 /Encoding << /Type /Encoding /Differences [155 /A] >>"},
    {"<9B41>", "/TrueType"},
    {"<9B41>", "/Type1 /FontDescriptor << /Type /FontDescriptor /FontName /CajaSinNombre /Flags 4 >>"},
};

int main(void) {
    cara_escribir("CajaSinNombre.ttf");
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 3);
    for (int i = 0; i < PAGINAS; i++) {
        char c[64];
        snprintf(c, sizeof(c), "BT /F1 100 Tf %s Tj ET", pag[i].cadena);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R"
                       " /Resources << /Font << /F1 %d 0 R >> >> >>", (int)ANCHO, (int)ALTO, 4 + 3 * i, 5 + 3 * i);
        pdf_contenido(&p, c);
        pdf_objeto(&p, "<< /Type /Font /BaseFont /CajaSinNombre /Subtype %s >>", pag[i].fuente);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[PAGINAS][ANCHO * ALTO * 4];
    cara_tinta t[PAGINAS];
    for (int i = 0; i < PAGINAS; i++) {
        cara_dibujar(d, i, ANCHO, ALTO, px[i]);
        t[i] = cara_medir(px[i], ANCHO, ALTO);
    }
    /* la A sola, detrás de un hueco: la caja de 50 x 100 desde x */
    static const int hueco[] = {CARA_AVANCE_ESPACIO / 10, CARA_AVANCE_ESPACIO / 10, CARA_AVANCE_ESPACIO / 10, 70};
    for (int i = 0; i < 4; i++) {
        COMPROBAR(t[i].n == CARA_ANCHO_A / 10 * ALTO && t[i].x0 == hueco[i] && t[i].x1 == hueco[i] + CARA_ANCHO_A / 10,
                  "página %d: hay %d píxeles de tinta entre x = %d y %d, y no la A sola detrás de un hueco de %d", i + 1,
                  t[i].n, t[i].x0, t[i].x1, hueco[i]);
    }
    COMPROBAR(memcmp(px[0], px[1], sizeof(px[0])) == 0, "el código sin nombre no sale como un espacio");
    /* dos A seguidas: de 0 a 50 y de 60 a 110 */
    COMPROBAR(t[4].n == 2 * CARA_ANCHO_A / 10 * ALTO && t[4].x0 == 0 && t[4].x1 == (CARA_AVANCE_A + CARA_ANCHO_A) / 10,
              "página 5: hay %d píxeles de tinta entre x = %d y %d, y no dos A", t[4].n, t[4].x0, t[4].x1);
    /* la caja ancha y baja, de 100 x 20, y la A detrás, en x = 100 */
    for (int i = 5; i < 7; i++) {
        COMPROBAR(t[i].n == ALTO * CARA_ALTO_OTRO / 10 + CARA_ANCHO_A / 10 * ALTO && t[i].x0 == 0 && t[i].x1 == 100 + CARA_ANCHO_A / 10,
                  "página %d: hay %d píxeles de tinta entre x = %d y %d, y no la caja del código y la A", i + 1, t[i].n,
                  t[i].x0, t[i].x1);
    }
    bp_close(d);
    pdf_liberar(&p);
    remove("CajaSinNombre.ttf");
    return resultado("codigo_sin_nombre");
}
