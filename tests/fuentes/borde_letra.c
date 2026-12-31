/* SPDX-License-Identifier: AGPL-3.0-only */
/* El borde de las letras con menos de un píxel (Kripta Studios; ISO 32000-1, 8.4.3.2 y 9.3.6): pinta lo que mide, sin engordar. Así va la
 * negrita que inventa Word, 2 Tr con una línea de un tercio de punto, y a un píxel taparía los huecos de la letra pequeña.
 *  1. Las letras son dos cajas, y sus lados caen en el borde de un píxel: con relleno y borde son esas cajas con medio grosor más por
 *     cada lado, y solo con borde, un marco. Derecha, girada un cuarto, con el tamaño en Tf, en Tm o en cm, sin la misma escala en
 *     los dos ejes, translúcida, recortando, con un patrón, dentro de un formulario y en un contenido largo, que se lee en paralelo.
 *  2. Un grosor de 0 sigue siendo la línea más fina, de un píxel, a cualquier tamaño, y sin relleno el borde no baja de un cuarto de píxel.
 *  3. Mismos bytes con 1, 2, 4 y 8 hilos, y en cada ventana lo mismo que en la página, también con una cadena de miles de letras. */
#include "pares.h"

#define DOS "0 0 0.6 RG 0.8 0.2 0 rg "
#define NEGRO "80 80 10 10 re f " /* pares_correr quiere algo oscuro */
#define NADA "0 g 0 g\n"
#define CAJA(x0, y0, x1, y1) #x0 " " #y0 " m " #x1 " " #y0 " l " #x1 " " #y1 " l " #x0 " " #y1 " l h "
/* La letra a cuerpo 20 en (10, 20): cajas de 10 a 14 y de 16 a 20, de 20 a 40; con un borde de 0,5 */
#define FUERA CAJA(9.75, 19.75, 14.25, 40.25) CAJA(15.75, 19.75, 20.25, 40.25)
#define DENTRO CAJA(10.25, 20.25, 13.75, 39.75) CAJA(16.25, 20.25, 19.75, 39.75)
/* En la esquina se juntan dos lados, y lleva un octavo de píxel en vez de un dieciseisavo. Con el borde a un píxel, todo él se iría
 * 64 niveles. */
#define ESQUINA 16
#define LETRA(tr) "BT /F 20 Tf " tr " Tr 10 20 Td (!) Tj ET "

int main(void) {
    static const char cff_hex[] =
        "01000401" "000101010241" "00010101071d0000002511" "0000" "0000" "000000000000000000000000"
        "00030101020320" "0e" "0e" "bd8b8b15" "f75c06" "fa7c07" "fb5c06" "bdf7c0fe7c15" "f75c06" "fa7c07" "fb5c06" "0e>";
    static const char recursos[] = "/Font << /F 3 0 R >> /Pattern << /P 6 0 R >> /XObject << /X 7 0 R >> /ExtGState << /T << /CA 0.5 /ca 0.5 >> >>";
    static const par_objeto objetos[] = {
        /* 3 */ {"/Type /Font /Subtype /Type1 /BaseFont /A /FirstChar 33 /LastChar 33 /Widths [600] /FontDescriptor 4 0 R", NULL},
        /* 4 */ {"/Type /FontDescriptor /FontName /A /Flags 4 /FontBBox [0 0 500 1000] /ItalicAngle 0 /Ascent 1000 /Descent 0"
                 " /CapHeight 1000 /StemV 200 /FontFile3 5 0 R", NULL},
        /* 5 */ {"/Subtype /Type1C /Filter /ASCIIHexDecode", cff_hex},
        /* 6 */ {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100 /YStep 100 /Resources << >>",
                 "0 0 100 100 re f"},
        /* 7 */ {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /Font << /F 3 0 R >> >>", "0.5 w " LETRA("2")},
    };
#define MIL "!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!"
#define MILES MIL MIL MIL MIL MIL MIL MIL MIL MIL MIL MIL MIL MIL MIL MIL MIL MIL MIL MIL MIL
    char *largo = pares_largo(NADA, "0.5 w " LETRA("2"));
    const par pares[] = {
        {"relleno y borde", FUERA "f", "0.5 w " LETRA("2"), 100, ESQUINA},
        {"relleno y borde que recortan", FUERA "f", "0.5 w " LETRA("6"), 100, ESQUINA},
        {"solo el borde", NEGRO FUERA DENTRO "f*", NEGRO "0.5 w " LETRA("1"), 100, ESQUINA},
        {"el tamaño en Tm", FUERA "f", "0.5 w BT /F 1 Tf 2 Tr 20 0 0 20 10 20 Tm (!) Tj ET", 100, ESQUINA},
        {"unidades diminutas", FUERA "f", "q 0.05 0 0 0.05 0 0 cm 10 w BT /F 400 Tf 2 Tr 200 400 Td (!) Tj ET Q", 100, ESQUINA},
        {"girada un cuarto", "q 0 1 -1 0 100 0 cm " FUERA "f Q", "q 0 1 -1 0 100 0 cm 0.5 w " LETRA("2") "Q", 100, ESQUINA},
        {"otra escala en cada eje", CAJA(9.75, 19.875, 14.25, 40.125) CAJA(15.75, 19.875, 20.25, 40.125) "f",
         "q 1 0 0 0.5 0 0 cm 0.5 w BT /F 1 Tf 2 Tr 20 0 0 40 10 40 Tm (!) Tj ET Q", 100, ESQUINA},
        {"translúcida", NEGRO "/T gs " FUERA "f", NEGRO "/T gs 0.5 w " LETRA("2"), 100, ESQUINA},
        {"con un patrón", FUERA "f", "/Pattern cs /P scn /Pattern CS /P SCN 0.5 w " LETRA("2"), 100, ESQUINA},
        {"en un formulario", FUERA "f", "/X Do", 100, ESQUINA},
        {"contenido largo", FUERA "f", largo, 100, ESQUINA},
        {"solo el borde, casi sin grosor", NEGRO "0.25 w " LETRA("1"), NEGRO "0.001 w " LETRA("1"), 100, 0},
        {"grosor 0", "1 w " LETRA("2"), "0 w " LETRA("2"), 100, 0},
        {"dos colores, y muchas letras pequeñas", DOS "0.3 w BT /F 7 Tf 8 TL 5 90 Td 2 Tr (!!!!!!!!!!!!!!!!!!!!) Tj T* (!!!!!!!!!!!!!!!!!!!!) Tj ET",
         "q 1 0 0 1 0 0 cm " DOS "0.3 w BT /F 7 Tf 8 TL 5 90 Td 2 Tr (!!!!!!!!!!!!!!!!!!!!) Tj T* (!!!!!!!!!!!!!!!!!!!!) Tj ET Q", 300, 0},
        {"miles de letras", "0.02 w BT /F 2 Tf 2 Tr -1.17 Tc 0 1 -1 0 60 3 Tm (" MILES MILES MILES ") Tj ET",
         "q 0.02 w BT /F 2 Tf 2 Tr -1.17 Tc 0 1 -1 0 60 3 Tm (" MILES MILES MILES ") Tj ET Q", 700, 0},
    };
    enum { N = sizeof(pares) / sizeof(pares[0]) };
    /* Con grosor 0, y con un píxel justo, igual a cualquier tamaño, aunque el redondeo de la escala dé un poco menos de uno */
    enum { TAMANOS = 40 };
    static par cero[TAMANOS];
    static char justo[TAMANOS][2][160];
    for (int i = 0; i < TAMANOS; i++) {
        const int lado = 100 + 7 * i;
        if (i & 1) {
            snprintf(justo[i][0], sizeof(justo[i][0]), "%.17g w " LETRA("2"), 100.0 / lado);
            snprintf(justo[i][1], sizeof(justo[i][1]), "%.17g w " LETRA("2"), 100.00001 / lado);
            cero[i] = (par){"un píxel justo", justo[i][0], justo[i][1], lado, 1};
        } else {
            cero[i] = (par){"grosor 0, a varios tamaños", "0 w " LETRA("2"),
                            "q 0.07 0 0 0.07 0 0 cm 0 w BT /F 1 Tf 2 Tr 285.7142857 0 0 285.7142857 142.8571429 285.7142857 Tm (!) Tj ET Q", lado, 3};
        }
    }
    pares_correr("borde_letra, a varios tamaños", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), cero, TAMANOS);
    pares_correr("borde_letra", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, N);

    pdf doc = pares_pdf(recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, N);
    bp_doc *d = pdf_abrir(&doc);
    for (int i = 0; i < N; i++) {
        const int lado = pares[i].lado * 2;
        const size_t bytes = (size_t)lado * (size_t)lado * 4u;
        uint8_t *una = (uint8_t *)malloc(bytes), *otra = (uint8_t *)malloc(bytes);
        if (!una || !otra) exit(2);
        dibujar(d, 2 * i + 1, lado, lado, 1, una);
        for (int hilos = 2; hilos <= 8; hilos *= 2) {
            dibujar(d, 2 * i + 1, lado, lado, hilos, otra);
            COMPROBAR(memcmp(una, otra, bytes) == 0, "%s: distinta con 1 y con %d hilos", pares[i].nombre, hilos);
        }
        free(una);
        free(otra);
        comprobar_ventanas(d, 2 * i + 1, lado / 2, lado / 20);
    }
    bp_close(d);
    pdf_liberar(&doc);
    free(largo);
    return resultado("borde_letra");
}
