/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes en línea con una clave entera y abreviada a la vez: vale la abreviada, vaya antes o después (Kripta Studios;
 * ISO 32000-2, 8.9.7). */
#include "pares.h"

#define DATOS " ID FF0000 00FF00 0000FF 204060>\nEI Q"
#define PON "q 100 0 0 100 0 0 cm BI "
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
    };
    pares_correr("imagen_linea", "", NULL, 0, pares, (int)(sizeof(pares) / sizeof(pares[0])));
    return fallos != 0;
}
