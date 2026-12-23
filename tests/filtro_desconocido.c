/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una imagen, un formulario o una máscara con un filtro que no existe no se pintan, y el resto de la página sí; /Crypt sin
 * cifrado no cambia los datos (Kripta Studios; ISO 32000-1, 7.4 y 7.4.10). */
#include "pares.h"

#define IMAGEN "/Type /XObject /Subtype /Image /Width 2 /Height 2 "
#define FORM "/Type /XObject /Subtype /Form /BBox [0 0 100 100] "
#define FONDO "0 0.3 0.6 rg 0 0 100 100 re f "
#define PON(x) FONDO "q 100 0 0 100 0 0 cm /" x " Do Q 0 g 40 40 20 20 re f"
#define NADA FONDO "0 g 40 40 20 20 re f"

int main(void) {
    static const char recursos[] = "/XObject << /A 3 0 R /B 4 0 R /C 5 0 R /D 6 0 R /E 7 0 R >>";
    static const par_objeto objetos[] = {
        /* 3 */ {IMAGEN "/ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /XXXDecode", "abcABCdefDEF"},
        /* 4 */ {IMAGEN "/ImageMask true /Filter [/ASCIIHexDecode /XXXDecode]", "8040>"},
        /* 5 */ {FORM "/Filter /XXXDecode", "1 0 0 rg 0 0 1 1 re f"},
        /* 6 */ {IMAGEN "/ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter [/Crypt /ASCIIHexDecode]", "FF0000 00FF00 0000FF 204060>"},
        /* 7 */ {IMAGEN "/ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /ASCIIHexDecode", "FF0000 00FF00 0000FF 204060>"},
    };
    static const par pares[] = {
        {"imagen", NADA, PON("A"), 100, 0},
        {"plantilla", NADA, PON("B"), 100, 0},
        {"formulario", NADA, PON("C"), 100, 0},
        {"Crypt", PON("E"), PON("D"), 100, 0},
    };
    pares_correr("filtro_desconocido", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    return fallos != 0;
}
