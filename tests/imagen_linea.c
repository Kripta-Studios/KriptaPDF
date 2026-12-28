/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes en línea (Kripta Studios; ISO 32000-1, 8.9.7). Con una clave entera y abreviada a la vez vale la abreviada, vaya
 * antes o después (ISO 32000-2, 8.9.7). EI puede ir pegado al fin de los datos con filtro, y en ASCII85 un «EI» de los
 * datos no lo es. Lo que va detrás de EI puede llevar bytes que no son texto dentro de cadenas, nombres y comentarios (7.2 y 7.3); un « EI »
 * dentro de lo que el filtro da por datos no los acaba, pero si el filtro
 * dice ocupar más de lo que hay, sí; y con una /L que no llega a EI se busca. */
#include "pares.h"

#define DATOS " ID FF0000 00FF00 0000FF 204060>\nEI Q"
#define PON "q 100 0 0 100 0 0 cm BI "
#define DOS PON "/W 2 /H 2 /BPC 8 /CS /RGB "
#define LUEGO "EI Q 0 0 1 rg 0 0 30 30 re f"
#define GRIS PON "/W 8 /H 1 /BPC 8 /CS /G "
#define OCHO GRIS "ID \xe1 EI Q\xf0\x91\nEI Q "
#define AZUL " 0 0 1 rg 0 0 30 30 re f"
#define RESTO(x) GRIS "/F /RL ID \x07\xe1 EI Q\xf0\x91\x80\n" x AZUL
#define L257 PON "/W 257 /H 1 /BPC 8 /CS /G "
#define D64 "\xe1 EI Q BT /F1 9 Tf ET q Q n W q Q EI Q 1 0 0 rg 9 9 9 re f q Q z"
#define D257 D64 D64 D64 D64 "k"
#define L78 PON "/W 78 /H 1 /BPC 8 /CS /G "
#define D70 "I q Q 1 0 0 rg 9 9 9 re f q Q q Q q Q q Q q Q q Q q Q q Q q Q q Q q Q " /* 70 es la E */
#define TAPA " 0 0 1 rg 0 0 100 100 re f"
#define BIEN PON "/W 2 /H 2 /BPC 8 /CS /RGB /F /AHx" DATOS

int main(void) {
    static const par pares[] = {
        {"nombres enteros", BIEN, PON "/Width 2 /Height 2 /BitsPerComponent 8 /ColorSpace /DeviceRGB /Filter /ASCIIHexDecode" DATOS, 100, 0},
        {"abreviadas después", BIEN, PON "/Width 1 /Height 4 /BitsPerComponent 1 /ColorSpace /DeviceGray /Filter /DCTDecode"
                                         " /W 2 /H 2 /BPC 8 /CS /RGB /F /AHx" DATOS, 100, 0},
        {"abreviadas antes", BIEN, PON "/W 2 /H 2 /BPC 8 /CS /RGB /F /AHx"
                                       " /Width 1 /Height 4 /BitsPerComponent 1 /ColorSpace /DeviceGray /Filter /DCTDecode" DATOS, 100, 0},
        {"una sí y otra no", BIEN, PON "/W 2 /Height 2 /Width 1 /BPC 8 /D [0 1 0 1 0 1] /Decode [1 0 1 0 1 0] /CS /RGB /F /AHx" DATOS, 100, 0},
        {"la última repetida", BIEN, PON "/W 5 /W 2 /H 2 /BPC 8 /CS /G /CS /RGB /F /AHx" DATOS, 100, 0},
        {"hexadecimal pegado", DOS "/F /AHx ID FF000000FF000000FF204060>\n" LUEGO, DOS "/F /AHx ID FF000000FF000000FF204060>" LUEGO, 100, 0},
        {"ASCII85 pegado", DOS "/F /A85 ID s8W-!EI(!!5sdq,~>\n" LUEGO, DOS "/F [/A85] ID s8W-!EI(!!5sdq,~>" LUEGO, 100, 0},
        {"EI( en ASCII85", DOS "/F /A85 ID s8W-!EI(!!5sdq,~>\n" LUEGO, DOS "/F /A85 ID s8W-!\nEI(!!5sdq,\n~>\n" LUEGO, 100, 0},
        {"ASCII85 sin fin", DOS "/F /A85 ID s8W-!EI(!!5sdq,~>\n" LUEGO, DOS "/F /A85 ID s8W-!EI(!!5sdq,\n" LUEGO, 100, 0},
        {"RunLength pegado", DOS "/F /RL ID \x0b" "a EIxghij!~l\x80\n" LUEGO, DOS "/F /RL ID \x0b" "a EIxghij!~l\x80" LUEGO, 100, 0},
        {"EI en RunLength", OCHO AZUL, RESTO("EI Q"), 100, 0},
        {"cadena detrás", OCHO AZUL, RESTO("EI Q BT (\200\201\376) Tj ET"), 100, 0},
        {"EI en RunLength, sin fin", OCHO AZUL, GRIS "/F /RL ID \x07\xe1 EI Q\xf0\x91\nEI Q BT (\200) Tj ET" AZUL, 100, 0},
        {"cadena tras LZW", GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q" AZUL, GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q BT (\200\201\376) Tj ET" AZUL, 100, 0},
        {"comentario tras LZW", GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q" AZUL, GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q %\342\343\317\323\n" AZUL, 100, 0},
        {"nombre tras LZW", GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q" AZUL, GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q /Cap\351 BMC EMC" AZUL, 100, 0},
        {"otra tras LZW", GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q q 9 0 0 9 50 50 cm BI /W 1 /H 1 /IM true /BPC 1 ID \x01\nEI Q" AZUL,
         GRIS "/F /LZW ID \x80\x0b\x60\x50\x22\x0c\x0d\x8f\nEI Q q 9 0 0 9 50 50 cm BI/W 1/H 1/IM true ID \x01\nEI Q" AZUL, 100, 0},
        {"Flate sin comprimir", L257 "ID " D257 "\nEI Q" AZUL, L257 "/F /Fl ID \x78\x01\x01\x01\x01\xfe\xfe" D257 "\xbc\xf1\x3e\xe4\nEI Q" AZUL, 100, 0},
        {"RunLength cortada", "q Q" TAPA, GRIS "/F /RL ID \x07\xe1\xf0\x91\nEI Q" TAPA, 100, 0},
        {"RunLength cortada, delante de otra", "q Q" TAPA, GRIS "/F /RL ID \x07\xe1\xf0\x91\nEI Q" TAPA " " GRIS "/F /RL ID \x07\xe1\xf0\x91\nEI Q" TAPA, 100, 0},
        {"Flate sin comprimir, cortada", "q Q" TAPA, L257 "/F /Fl ID \x78\x01\x01\x01\x01\xfe\xfe\xe1\xf0\x91\nEI Q" TAPA, 100, 0},
        {"Flate sin comprimir, sin su suma", L257 "ID " D257 "\nEI Q" AZUL, L257 "/F /Fl ID \x78\x01\x01\x01\x01\xfe\xfe" D257 "\nEI Q" AZUL, 100, 0},
        {"RunLength, tramo de 70 tras un blanco", L78 "ID abcdefg " D70 "\nEI Q" AZUL, L78 "/F /RL ID \x07" "abcdefg E" D70 "\x80\nEI Q" AZUL, 100, 0},
        {"DCT cortada", "q Q" TAPA, GRIS "/F /DCT ID \xff\xd8\xff\xe0\x01\x90JFIF\nEI Q" TAPA, 100, 0},
        {"/L corta", RESTO("EI Q"), GRIS "/L 4 /F /RL ID \x07\xe1 EI Q\xf0\x91\x80\nEI Q" AZUL, 100, 0},
        {"/L larga", RESTO("EI Q"), GRIS "/L 90 /F /RL ID \x07\xe1 EI Q\xf0\x91\x80\nEI Q" AZUL, 100, 0},
        {"/L corta, hexadecimal", DOS "/F /AHx ID FF000000FF000000FF204060>\n" LUEGO, DOS "/L 9 /F /AHx ID FF000000FF000000FF204060>\n" LUEGO, 100, 0},
        {"/L larga, ASCII85", DOS "/F /A85 ID s8W-!EI(!!5sdq,~>\n" LUEGO, DOS "/L 40 /F /A85 ID s8W-!EI(!!5sdq,~>\n" LUEGO, 100, 0},
    };
    pares_correr("imagen_linea", "", NULL, 0, pares, (int)(sizeof(pares) / sizeof(pares[0])));
    return fallos != 0;
}
