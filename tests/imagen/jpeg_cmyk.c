/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los JPEG de cuatro componentes (Kripta Studios; ISO 32000-1, 7.4.8 y 8.9.5.2). Cada página de 100 x 100
 * es una imagen /DeviceCMYK /DCTDecode de 16 x 16 de un solo color, en una de las formas en que llegan a un PDF:
 * con el APP14 de Adobe en YCCK (transformación 2) o CMYK (transformación 0), o sin él; con los valores invertidos
 * (convención de Adobe) y /Decode [1 0 1 0 1 0 1 0], o tal cual y sin /Decode. El decodificador da los valores tal
 * cual (YCCK pasado a CMYK) y el /Decode del diccionario es el único que invierte, como en MuPDF, PDFium y Poppler:
 * todas salen del mismo color salvo la invertida sin /Decode, que sale invertida. El color esperado es el CMYK
 * (0,19, 0,58, 0,07, 0,12), o su inverso, en el perfil de tests/color/cmyk.c; los JPEG se escribieron con el codificador de
 * conforme.py de PDF Arena. Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 100 };

typedef struct caso {
    const char *nombre;
    const char *decode; /* NULL: sin /Decode */
    uint8_t rgb[3];
    const char *hex;    /* el JPEG */
} caso;

static const caso casos[] = {
    /* YCCK (APP14 2) invertido, con /Decode [1 0 ...] (como los mete Acrobat) */
    {"ycck_inv_decode", "/Decode [1 0 1 0 1 0 1 0]", {180, 115, 156},
     "ffd8ffee000e41646f626500640000000002ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c39"
     "33383740485c4e404457453738506d51575f626768673e4d71797064785c656763ffc000140800100010040111000211000311000411"
     "00ffc40014100100000000000000000000000000000000ffc40017000101010100000000000000000000000000050604ffda000e0401"
     "00020003000400003f00e4474b6c0000001fffd9"},
    /* YCCK sin invertir y sin /Decode */
    {"ycck_crudo", NULL, {180, 115, 156},
     "ffd8ffee000e41646f626500640000000002ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c39"
     "33383740485c4e404457453738506d51575f626768673e4d71797064785c656763ffc000140800100010040111000211000311000411"
     "00ffc40014100100000000000000000000000000000000ffc40017000101010100000000000000000000000000050604ffda000e0401"
     "00020003000400003f00eb5854638000001fffd9"},
    /* YCCK con solo K invertido y /Decode que invierte solo K */
    {"ycck_decode_k", "/Decode [0 1 0 1 0 1 1 0]", {180, 115, 156},
     "ffd8ffee000e41646f626500640000000002ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c39"
     "33383740485c4e404457453738506d51575f626768673e4d71797064785c656763ffc000140800100010040111000211000311000411"
     "00ffc40014100100000000000000000000000000000000ffc40017000101010100000000000000000000000000050604ffda000e0401"
     "00020003000400003f00eb58546c0000001fffd9"},
    /* CMYK (APP14 0) sin invertir */
    {"cmyk0_crudo", NULL, {180, 115, 156},
     "ffd8ffee000e41646f626500640000000000ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c39"
     "33383740485c4e404457453738506d51575f626768673e4d71797064785c656763ffc000140800100010040111000211000311000411"
     "00ffc40014100100000000000000000000000000000000ffc400160001010100000000000000000000000000000604ffda000e040100"
     "020003000400003f00986b44a38000001fffd9"},
    /* CMYK (APP14 0) invertido, con /Decode */
    {"cmyk0_inv_decode", "/Decode [1 0 1 0 1 0 1 0]", {180, 115, 156},
     "ffd8ffee000e41646f626500640000000000ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c39"
     "33383740485c4e404457453738506d51575f626768673e4d71797064785c656763ffc000140800100010040111000211000311000411"
     "00ffc40014100100000000000000000000000000000000ffc400160001010100000000000000000000000000000604ffda000e040100"
     "020003000400003f00a6635b2c0000001fffd9"},
    /* CMYK sin APP14 */
    {"sin_app14_crudo", NULL, {180, 115, 156},
     "ffd8ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c3933383740485c4e404457453738506d51"
     "575f626768673e4d71797064785c656763ffc00014080010001004011100021100031100041100ffc400141001000000000000000000"
     "00000000000000ffc400160001010100000000000000000000000000000604ffda000e040100020003000400003f00986b44a3800000"
     "1fffd9"},
    /* CMYK sin APP14 invertido y sin /Decode: sale invertido, como en todos los lectores */
    {"sin_app14_inv_sin_decode", NULL, {0, 28, 4},
     "ffd8ffdb004300100b0c0e0c0a100e0d0e1211101318281a181616183123251d283a333d3c3933383740485c4e404457453738506d51"
     "575f626768673e4d71797064785c656763ffc00014080010001004011100021100031100041100ffc400141001000000000000000000"
     "00000000000000ffc400160001010100000000000000000000000000000604ffda000e040100020003000400003f00a6635b2c000000"
     "1fffd9"},
};
enum { NPAG = sizeof(casos) / sizeof(casos[0]) };

/* Objetos: 1 catálogo, 2 páginas, y por página i: 3 + 3i la página, 4 + 3i el contenido, 5 + 3i la imagen. */
static pdf pdf_de_prueba(void) {
    static const char cont[] = "q 100 0 0 100 0 0 cm /I Do Q";
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 3);
    for (int i = 0; i < NPAG; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /I %d 0 R >> >>"
                       " /Contents %d 0 R >>", 5 + 3 * i, 4 + 3 * i);
        pdf_contenido(&p, cont);
        uint8_t jpg[512];
        const size_t nj = de_hex(casos[i].hex, jpg, sizeof(jpg));
        pdf_flujo(&p, jpg, nj, "/Type /XObject /Subtype /Image /Width 16 /Height 16 /BitsPerComponent 8 /ColorSpace"
                               " /DeviceCMYK /Filter /DCTDecode %s", casos[i].decode ? casos[i].decode : "");
    }
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t a[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar_igual(d, p, LADO, a);
        const uint8_t *c = a + ((size_t)(LADO / 2) * LADO + LADO / 2) * 4u;
        int ok = 1;
        for (int j = 0; j < 3; j++) ok &= abs((int)c[j] - (int)casos[p].rgb[j]) <= 3;
        COMPROBAR(ok, "%s: (%d, %d, %d), se esperaba (%d, %d, %d)", casos[p].nombre, c[0], c[1], c[2], casos[p].rgb[0],
                  casos[p].rgb[1], casos[p].rgb[2]);
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("jpeg_cmyk");
}
