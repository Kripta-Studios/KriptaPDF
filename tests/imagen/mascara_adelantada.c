/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una imagen JPEG con la máscara en JBIG2 y grande, que con varios hilos se descodifica a la vez que la imagen (Kripta
 * Studios; ISO 32000-1, 7.4.7 y 8.9.6). Con cualquier número de hilos tiene que salir como con la máscara sin comprimir:
 * /SMask y /Mask, con y sin /JBIG2Globals, dos imágenes con la misma máscara, una máscara que agota su trabajo y una
 * imagen rota con la máscara buena, que no quita lo que se pinta después. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 200, W = 1104, H = 1000, FILA = W / 8, BW = 40, BH = 32 };

/* El dibujo de tests/imagen/jbig2.c, de 40 x 32: el diccionario de símbolos, la imagen que lo usa y otra que no necesita ninguno. */
static const char hex_globales[] =
    "000000020000000000002d000003fffdff02fefefe00000004000000044a7f4065ce8cc89ce6f176a4fa5a6591d295a035733dded39440b0";
static const char hex_local[] =
    "0000000130000100000013000000280000002000000000000000000000000000000306200201000000260000002800000020000000000000"
    "00000000100000000fa95a2a8559988622404a02b47ae2d7";
static const char hex_entera[] =
    "0000000130000100000013000000280000002000000000000000000000000000000226000100000073000000280000002000000000000000"
    "00000003fffdff02fefefefe954ceaac20d4ab293c980e7f2c136afd21cd2564f22a70fd4c6833044375c6e35bcf7146d4e8374342404cd5"
    "558809d4e5f706da06baf82904eaf7f3fef3db1f7fff7fff7fff70c86757fa143790a2fdbfc3e8e440d0e152";
static const char *const simbolos[4][8] = {
    {"00000000", "00000000", "00000000", "00000000", "00000000", "00000000", "00000000", "00000000"},
    {"11111111", "10000001", "10111101", "10100101", "10100101", "10111101", "10000001", "11111111"},
    {"00011000", "00111100", "01111110", "11111111", "00011000", "00011000", "00011000", "00011000"},
    {"10000000", "11000000", "11100000", "11110000", "11111000", "11111100", "11111110", "11111111"}};
static const int rejilla[4][5] = {{1, 2, 0, 3, 1}, {0, 3, 2, 2, 0}, {3, 1, 0, 1, 2}, {2, 2, 3, 0, 1}};

/* Dos bloques de 8 x 8 de gris medio (tests/imagen/jpeg_fin.c). */
static const char hex_jpeg[] =
    "ffd8ffdb0043000101010101010101010101010101010101010101010101010101010101010101"
    "0101010101010101010101010101010101010101010101010101010101010101ffc40026"
    "000100000000000000000000000000000000100100000000000000000000000000000000"
    "ffc00011080008001003011100021100031100ffdd00040001ffda000c03010002000300003f0003ffd003ffd9";

/* Las esquinas de la máscara, donde está el dibujo, a tamaño de página; y debajo, un rectángulo que se tiene que ver. */
#define FONDO "0 0.4 0.8 rg 0 0 200 200 re f "
#define IM(n) "q 5400 0 0 6000 5 -5805 cm /" n " Do Q "
#define DOS(a, b) "q 2700 0 0 3000 5 -2805 cm /" a " Do Q q 2700 0 0 3000 105 -2905 cm /" b " Do Q "
#define FIN "1 0 0 rg 150 0 20 20 re f"
static const struct { const char *nombre, *contenido; int como; } paginas[] = {
    {"/SMask sin comprimir", FONDO IM("I0") FIN, 0},
    {"/SMask", FONDO IM("I1") FIN, 0},
    {"/SMask con globales", FONDO IM("I2") FIN, 0},
    {"/Mask sin comprimir", FONDO IM("I3") FIN, 3},
    {"/Mask", FONDO IM("I4") FIN, 3},
    {"/Mask con globales y el filtro en una lista", FONDO IM("I5") FIN, 3},
    {"dos sin comprimir", FONDO DOS("I0", "I3") FIN, 6},
    {"dos con los mismos globales", FONDO DOS("I2", "I5") FIN, 6},
    {"imagen rota", FONDO IM("I6") FIN, 8},
    {"imagen rota y otra buena con la misma máscara", FONDO IM("I6") IM("I1") FIN, 0},
    {"máscara que agota su trabajo, y otra buena", FONDO "q 0 0 1 1 re W n " IM("I7") "Q " IM("I1") FIN, 10},
};
enum { N = sizeof(paginas) / sizeof(paginas[0]), IMAGENES = 3 + 2 * N + 1, N_IM = 8, MASCARAS = IMAGENES + N_IM };

int main(void) {
    pdf p = {0};
    texto rec = {0};
    uint8_t g[128], loc[128], ent[256], jpg[256];
    const size_t ng = de_hex(hex_globales, g, sizeof(g)), nl = de_hex(hex_local, loc, sizeof(loc)),
                 ne = de_hex(hex_entera, ent, sizeof(ent)), nj = de_hex(hex_jpeg, jpg, sizeof(jpg));
    static uint8_t cruda[FILA * H];
    memset(cruda, 0xFF, sizeof(cruda));
    for (int y = 0; y < BH; y++)
        for (int x = 0; x < BW; x++)
            if (simbolos[rejilla[y / 8][x / 8]][y % 8][x % 8] != '0') cruda[y * FILA + x / 8] &= (uint8_t)~(0x80 >> (x % 8));

    pdf_arbol(&p, N, 3, 2);
    for (int i = 0; i < N_IM; i++) poner(&rec, "/I%d %d 0 R ", i, IMAGENES + i);
    for (int i = 0; i < N; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents %d 0 R /Resources << /XObject << %s >> >> >>",
                   4 + 2 * i, rec.b);
        pdf_contenido(&p, paginas[i].contenido);
    }
    pdf_objeto(&p, "null");
#define JPEG "/Type /XObject /Subtype /Image /ColorSpace /DeviceRGB /Width 16 /Height 8 /BitsPerComponent 8 /Filter /DCTDecode "
    enum { CRUDA = MASCARAS, CRUDA_F, ENTERA, ENTERA_F, CON, CON_F, AGOTA, GLOB };
    pdf_flujo(&p, jpg, nj, JPEG "/SMask %d 0 R", CRUDA);
    pdf_flujo(&p, jpg, nj, JPEG "/SMask %d 0 R", ENTERA);
    pdf_flujo(&p, jpg, nj, JPEG "/SMask %d 0 R", CON);
    pdf_flujo(&p, jpg, nj, JPEG "/Mask %d 0 R", CRUDA_F);
    pdf_flujo(&p, jpg, nj, JPEG "/Mask %d 0 R", ENTERA_F);
    pdf_flujo(&p, jpg, nj, JPEG "/Mask %d 0 R", CON_F);
    pdf_flujo(&p, jpg, 20, JPEG "/SMask %d 0 R", ENTERA);
    pdf_flujo(&p, jpg, nj, JPEG "/SMask %d 0 R", AGOTA);
#define MASC "/Type /XObject /Subtype /Image /Width 1104 /Height 1000 /BitsPerComponent 1 "
#define SUAVE MASC "/ColorSpace /DeviceGray "
#define FORMA MASC "/ImageMask true "
#define GLOBALES "/DecodeParms << /JBIG2Globals %d 0 R >>"
    pdf_flujo(&p, cruda, sizeof(cruda), SUAVE "%s", "");
    pdf_flujo(&p, cruda, sizeof(cruda), FORMA "%s", "");
    pdf_flujo(&p, ent, ne, SUAVE "/Filter /JBIG2Decode%s", "");
    pdf_flujo(&p, ent, ne, FORMA "/Filter /JBIG2Decode%s", "");
    pdf_flujo(&p, loc, nl, SUAVE "/Filter /JBIG2Decode " GLOBALES, GLOB);
    pdf_flujo(&p, loc, nl, FORMA "/Filter [/JBIG2Decode] /DecodeParms [<< /JBIG2Globals %d 0 R >>]", GLOB);
    static const uint8_t medidas[8] = {0, 0, 0, 64, 0, 0xFF, 0xFF, 0xFF}; /* la región dice medir 64 x 16777215 */
    memcpy(ent + 41, medidas, sizeof(medidas));
    pdf_flujo(&p, ent, ne, SUAVE "/Filter /JBIG2Decode%s", "");
    pdf_flujo(&p, g, ng, "%s", "");
    pdf_acabar(&p);

    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[N][LADO * LADO * 4];
    for (int i = 0; i < N; i++) {
        dibujar_igual(d, i, LADO, px[i]);
        COMPROBAR(memcmp(px[i], px[paginas[i].como], sizeof(px[i])) == 0, "%s (página %d): no sale como la página %d",
                  paginas[i].nombre, i + 1, paginas[i].como + 1);
        comprobar_punto(px[i], LADO, i, 160, 10, (const uint8_t[3]){255, 0, 0}, 0);
    }
    COMPROBAR(memcmp(px[0], px[3], sizeof(px[0])) != 0, "/SMask y /Mask salen iguales");
    COMPROBAR(memcmp(px[0], px[8], sizeof(px[0])) != 0, "con la imagen rota sale lo mismo");
    bp_close(d);
    pdf_liberar(&p);
    free(rec.b);
    return resultado("mascara_adelantada");
}
