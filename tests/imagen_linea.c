/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes en línea (Kripta Studios; ISO 32000-1, 8.9.7). Con una clave entera y abreviada a la vez vale la abreviada, vaya
 * antes o después (ISO 32000-2, 8.9.7). EI puede ir pegado al fin de los datos con filtro, y en ASCII85 un «EI» de los
 * datos no lo es. */
#include "pares.h"

#define DATOS " ID FF0000 00FF00 0000FF 204060>\nEI Q"
#define PON "q 100 0 0 100 0 0 cm BI "
#define DOS PON "/W 2 /H 2 /BPC 8 /CS /RGB "
#define LUEGO "EI Q 0 0 1 rg 0 0 30 30 re f"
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
    };
    pares_correr("imagen_linea", "", NULL, 0, pares, (int)(sizeof(pares) / sizeof(pares[0])));
    return fallos != 0;
}
