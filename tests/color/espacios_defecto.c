/* SPDX-License-Identifier: AGPL-3.0-only */
/* Espacios de color por defecto (Kripta Studios; ISO 32000-1, 8.6.5.6): DefaultGray, DefaultRGB y DefaultCMYK valen para
 * todo lo que se pinta con los recursos que los llevan, y para nada más. La página los tiene y los formularios de
 * referencia no. */
#include "pares.h"

#define TODO "0 0 100 100 re f"
#define FORM "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << >>"
#define IMAGEN "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 "
#define CELDA "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20 "
/* 0.2 0.4 0.8 en DeviceRGB, y con cualquier K en DeviceCMYK, es 0.8 0.2 0.4; 0.5 en DeviceGray, 0.5 0.3 0.6 */
#define DEFECTO "/ColorSpace << /DefaultGray [/Separation /Gris /DeviceRGB 3 0 R] /DefaultRGB [/DeviceN [/R /G /B] /DeviceRGB 4 0 R]" \
    " /DefaultCMYK [/DeviceN [/C /M /Y /K] /DeviceRGB 5 0 R] /I [/Indexed /DeviceRGB 1 <0000003366CC>] /S [/Separation /Tinta /DeviceRGB 6 0 R]" \
    " /N [/DeviceN [/Tinta] /DeviceCMYK 7 0 R] /P [/Pattern /DeviceRGB] >>"

int main(void) {
    static const char recursos[] = DEFECTO
        " /XObject << /Rosa 8 0 R /Gris 9 0 R /Ir 10 0 R /Ic 11 0 R /Ig 12 0 R /Fd 13 0 R /Claro 14 0 R >> /Shading << /X 15 0 R /Y 16 0 R >>"
        " /Pattern << /Ps 17 0 R /Pc 18 0 R /Pi 19 0 R /Px 20 0 R >> /ExtGState << /M << /SMask << /S /Luminosity /G 21 0 R >> >> >>";
    static const par_objeto objetos[] = {
        /*  3 */ {"/FunctionType 2 /Domain [0 1] /C0 [1 0 0.2] /C1 [0 0.6 1] /N 1", NULL},
        /*  4 */ {"/FunctionType 4 /Domain [0 1 0 1 0 1] /Range [0 1 0 1 0 1]", "{ 3 1 roll }"},
        /*  5 */ {"/FunctionType 4 /Domain [0 1 0 1 0 1 0 1] /Range [0 1 0 1 0 1]", "{ pop 3 1 roll }"},
        /*  6 */ {"/FunctionType 2 /Domain [0 1] /C0 [1 1 1] /C1 [0.2 0.4 0.8] /N 1", NULL},
        /*  7 */ {"/FunctionType 2 /Domain [0 1] /C0 [0 0 0 0] /C1 [0.2 0.4 0.8 0.1] /N 1", NULL},
        /*  8 Rosa */ {FORM, "0.8 0.2 0.4 rg 0.8 0.2 0.4 RG " TODO},
        /*  9 Gris */ {FORM, "0.5 0.3 0.6 rg " TODO},
        /* 10 Ir */ {IMAGEN "/ColorSpace /DeviceRGB", "\x33\x66\xCC"},
        /* 11 Ic */ {IMAGEN "/ColorSpace /DeviceCMYK", "\x33\x66\xCC\x10"},
        /* 12 Ig */ {IMAGEN "/ColorSpace /DeviceGray", "\x80"},
        /* 13 Fd: los suyos no los tienen */ {FORM, "0.8 0.2 0.4 rg " TODO},
        /* 14 Claro: sin recursos, los de la página */ {"/Type /XObject /Subtype /Form /BBox [0 0 100 100]", "0.2 0.4 0.8 rg " TODO},
        /* 15 X */ {"/ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 100 0] /Extend [true true] /Function 6 0 R /Domain [1 1]", NULL},
        /* 16 Y */ {"/ShadingType 2 /ColorSpace /DeviceRGB /Coords [200 0 300 0] /Background [0.2 0.4 0.8] /Function 6 0 R", NULL},
        /* 17 Ps */ {"/PatternType 2 /Shading 16 0 R", NULL},
        /* 18 Pc */ {CELDA "/Resources << " DEFECTO " >>", "0.2 0.4 0.8 rg 0 0 20 20 re f"},
        /* 19 Pi */ {"/Type /Pattern /PatternType 1 /PaintType 2 /TilingType 1 /BBox [0 0 20 20] /XStep 20 /YStep 20 /Resources << >>", "0 0 20 20 re f"},
        /* 20 Px: los suyos no los tienen */ {CELDA "/Resources << >>", "0.8 0.2 0.4 rg 0 0 20 20 re f"},
        /* 21 */ {FORM " /Group << /S /Transparency /CS /DeviceGray >>", "1 g " TODO},
    };
    char *largo = pares_largo("0 g 1 0 0 RG 5 w 0 J ", "0.2 0.4 0.8 rg " TODO);
    const par pares[] = {
        {"rg", "/Rosa Do", "0.2 0.4 0.8 rg " TODO, 100, 1},
        {"RG", "/Rosa Do", "0.2 0.4 0.8 RG 200 w 0 0 m 100 100 l S", 100, 1},
        {"k", "/Rosa Do", "0.2 0.4 0.8 0 k " TODO, 100, 1},
        {"K", "/Rosa Do", "0.2 0.4 0.8 1 K 200 w 0 0 m 100 100 l S", 100, 1},
        {"g", "/Gris Do", "0.5 g " TODO, 100, 1},
        {"cs y sc", "/Rosa Do", "/DeviceRGB cs 0.2 0.4 0.8 sc " TODO, 100, 1},
        {"CS y SCN", "/Rosa Do", "/DeviceCMYK CS 0.2 0.4 0.8 0.5 SCN 200 w 0 0 m 100 100 l S", 100, 1},
        {"base de Indexed", "/Rosa Do", "/I cs 1 sc " TODO, 100, 1},
        {"alternativa de Separation", "/Rosa Do", "/S cs 1 scn " TODO, 100, 1},
        {"alternativa de DeviceN", "/Rosa Do", "/N cs 1 scn " TODO, 100, 1},
        {"base de Pattern", "/Rosa Do", "/P cs 0.2 0.4 0.8 /Pi scn " TODO, 100, 1},
        {"imagen RGB", "/Rosa Do", "100 0 0 100 0 0 cm /Ir Do", 100, 1},
        {"imagen CMYK", "/Rosa Do", "100 0 0 100 0 0 cm /Ic Do", 100, 1},
        {"imagen gris", "/Gris Do", "100 0 0 100 0 0 cm /Ig Do", 100, 1},
        {"imagen en línea", "/Rosa Do", "100 0 0 100 0 0 cm BI /W 1 /H 1 /BPC 8 /CS /RGB /F /AHx ID 3366CC> EI", 100, 1},
        {"sh", "/Rosa Do", "/X sh", 100, 1},
        {"fondo de un sombreado", "/Rosa Do", "/Pattern cs /Ps scn " TODO, 100, 1},
        {"celda de un mosaico", "/Rosa Do", "/Pattern cs /Pc scn " TODO, 100, 1},
        {"celda con otros recursos", "/Rosa Do", "/Pattern cs /Px scn " TODO, 100, 1},
        {"formulario con otros recursos", "/Rosa Do", "0.1 g " TODO " /Fd Do", 100, 1},
        {"formulario sin recursos", "/Rosa Do", "/Claro Do", 100, 1},
        {"con máscara suave", "/Rosa Do", "/M gs 0.2 0.4 0.8 rg " TODO, 100, 1},
        {"contenido largo", "/Rosa Do", largo, 100, 1},
    };
    pares_correr("espacios_defecto", recursos, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    free(largo);
    return fallos != 0;
}
