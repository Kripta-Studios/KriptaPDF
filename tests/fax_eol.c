/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los EOL de CCITTFaxDecode (Kripta Studios; ISO 32000-1, tabla 11; ITU-T T.4). Una imagen de 32 x 8 cuya fila y
 * es negra desde la columna 4y se codifica aquí en el grupo 3:
 *  1. Sin EOL.                                            2. Con /EndOfLine y /EncodedByteAlign: ceros delante del EOL,
 *  3. Lo mismo sin decir /EndOfLine.                         que acaba en un byte entero.
 *  4. Con un código que no existe en la fila 3 y otro en la 6: cada una repite la anterior y las demás salen bien.
 *  5. K 4, con la fila 5 (de dos dimensiones) rota: las 6 y 7, que dependen de ella, repiten la 4.
 *  6. /EncodedByteAlign sin EOL.
 *  7. Lo mismo diciendo /EndOfLine, con 2304 columnas: los ceros que completan el byte y los siete con que empieza el código de
 *     1792 dan los bits de un EOL, y no lo son. Cada fila es blanca hasta la columna 1792.
 *  8. Igual, sin decirlo y con un EOL solo al principio.
 * Una muestra por píxel. Además, una imagen con 48 MB de relleno entre dos de sus filas: el relleno no tiene límite, y saltarlo
 * bit a bit tardaba segundos. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <time.h>

enum { LADO = 32, FILAS = 8, NPAG = 8, ANCHA = 2304 };

typedef struct bits {
    uint8_t b[256];
    size_t n;
} bits;

static void meter(bits *b, const char *s) {
    for (; *s; s++, b->n++)
        if (*s == '1') b->b[b->n / 8] |= (uint8_t)(0x80 >> (b->n % 8));
}

/* Los códigos de T.4 de las carreras de 0, 4, 8... 32, blancas y negras. */
static const char *const blanca[9] = {"00110101", "1011", "10011", "001000", "101010", "0001000", "0101000", "0011000", "00011011"};
static const char *const negra[9] = {"0000110111", "011", "000101", "0000111", "0000010111", "00001101000", "00000010111",
                                     "000011001100", "000001101010"};
static const char eol[] = "000000000001";

static void alinear(bits *b, size_t resto) {
    while (b->n % 8 != resto) b->n++;
}

static bits codificar(int pag) {
    bits b = {{0}, 0};
    if (pag == 8) {
        alinear(&b, 4);
        meter(&b, eol);
    }
    for (int y = 0; pag > 6 && y < FILAS; y++) {
        alinear(&b, 0);
        meter(&b, "00000001000" "00110101" "0000001101100" "0000110111"); /* 1792 + 0 blancas y 512 + 0 negras */
    }
    for (int y = 0; pag <= 6 && y < FILAS; y++) {
        if (pag == 2 || pag == 3) alinear(&b, 4); /* 4 + 12 */
        if (pag == 6) alinear(&b, 0);
        if (pag >= 2 && pag <= 5) meter(&b, eol);
        const bool dos = pag == 5 && y % 4 != 0;
        if (pag == 5) meter(&b, dos ? "0" : "1");
        if ((pag == 4 && (y == 3 || y == 6)) || (pag == 5 && y == 5)) {
            meter(&b, "00000000");
            continue;
        }
        if (dos) meter(&b, "001");               /* modo horizontal */
        meter(&b, blanca[y]);
        meter(&b, negra[8 - y]);
    }
    alinear(&b, 0);
    return b;
}

static void mucho_relleno(const char *par) {
    enum { RELLENO = 48 << 20 };
    bits b = {{0}, 0};
    meter(&b, eol);
    meter(&b, blanca[2]); /* la fila 0, negra desde la columna 8 */
    meter(&b, negra[6]);
    alinear(&b, 0);
    texto t = {0};
    anadir(&t, b.b, b.n / 8);
    hacer_sitio(&t, RELLENO);
    memset(t.b + t.n, 0, RELLENO);
    t.n += RELLENO;
    b = (bits){{0}, 0};
    alinear(&b, 4);
    meter(&b, eol);
    meter(&b, blanca[4]); /* la 1, desde la 16 */
    meter(&b, negra[4]);
    alinear(&b, 0);
    anadir(&t, b.b, b.n / 8);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 3);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 32 32] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>");
    pdf_contenido(&p, "32 0 0 2 0 0 cm /I Do");
    pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Image /Width 32 /Height 2 /ColorSpace /DeviceGray /BitsPerComponent 1"
              " /Filter /CCITTFaxDecode /DecodeParms << /Columns 32 /Rows 2 /EndOfBlock false %s >>", par);
    pdf_acabar(&p);
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    const clock_t antes = clock();
    dibujar(d, 0, LADO, LADO, 1, px);
    const double s = (double)(clock() - antes) / CLOCKS_PER_SEC;
    COMPROBAR(s < 1.5, "%s: %.2f s para saltar el relleno", par, s);
    static const uint8_t color[2][3] = {{255, 255, 255}, {0, 0, 0}};
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < LADO; x++) comprobar_punto(px, LADO, 0, x, 2 - y, color[x >= 8 + 8 * y], 0);
    bp_close(d);
    pdf_liberar(&p);
    free(t.b);
}

int main(void) {
    static const char *const par[NPAG] = {
        "/K 0", "/K 0 /EndOfLine true /EncodedByteAlign true", "/K 0 /EncodedByteAlign true",
        "/K 0 /EndOfLine true /DamagedRowsBeforeError 2", "/K 4 /EndOfLine true /DamagedRowsBeforeError 3", "/K 0 /EncodedByteAlign true",
        "/K 0 /EndOfLine true /EncodedByteAlign true", "/K 0 /EncodedByteAlign true"};
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 3);
    for (int i = 0; i < NPAG; i++) {
        const bits b = codificar(i + 1);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 32 32] /Contents %d 0 R"
                       " /Resources << /XObject << /I %d 0 R >> >> >>", 4 + 3 * i, 5 + 3 * i);
        pdf_contenido(&p, "32 0 0 8 0 0 cm /I Do");
        pdf_flujo(&p, b.b, b.n / 8, "/Type /XObject /Subtype /Image /Width %d /Height 8 /ColorSpace /DeviceGray"
                  " /BitsPerComponent 1 /Filter /CCITTFaxDecode /DecodeParms << /Columns %d /Rows 8 /EndOfBlock false %s >>", i > 5 ? ANCHA : 32, i > 5 ? ANCHA : 32, par[i]);
    }
    pdf_acabar(&p);
    static const uint8_t color[2][3] = {{255, 255, 255}, {0, 0, 0}};
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < NPAG; i++) {
        dibujar_igual(d, i, LADO, px);
        for (int y = 0; y < FILAS; y++) {
            int f = y;
            if (i == 3 && (y == 3 || y == 6)) f = y - 1;
            if (i == 4 && y > 4) f = 4;
            for (int x = 0; x < LADO; x++) {
                if (i > 5 && x == 24) continue; /* a medias */
                comprobar_punto(px, LADO, i, x, FILAS - y, color[i > 5 ? x > 24 : x >= 4 * f], 0);
            }
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    mucho_relleno("/K 0");
    mucho_relleno("/K 0 /EndOfLine true");
    mucho_relleno("/K 0 /EncodedByteAlign true");
    return resultado("fax_eol");
}
