/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del /Background de los sombreados (Kripta Studios; ISO 32000-1, 8.7.4.3, tabla 78). Cada página de
 * 100 x 100 se pinta de rojo y luego se rellena entera con un patrón de sombreado (o se pinta con `sh`); la función
 * del sombreado da verde y el /Background es azul. Se mira el color en dos puntos:
 *  1. Axial sin /Extend con el eje en x = 0..20, como patrón: verde en x = 10, azul en x = 75.
 *  2. El mismo con /BBox [0 0 50 100]: el fondo solo dentro de la caja (azul en x = 25, rojo en x = 75).
 *  3. Radial de radio 10 en el centro: verde en el centro, azul fuera.
 *  4. El axial de 1 pintado con `sh`: sin fondo (rojo en x = 75).
 *  5. Tipo 1 (función de x e y) con /Domain hasta x = 20, con `sh`: sin fondo (rojo en x = 75).
 *  6. Malla tipo 4 de un triángulo en la esquina de abajo a la izquierda, como patrón: verde dentro, azul fuera.
 *  7. El patrón de 1 con /ca 0.5: el fondo se compone una sola vez (mitad rojo, mitad azul en x = 75).
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 100 };

#define VERDE "<< /FunctionType 2 /Domain [0 1] /C0 [0 1 0] /C1 [0 1 0] /N 1 >>"
#define AXIAL "/ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 20 0] /Function " VERDE " /Background [0 0 1]"
#define PATRON(sh) "<< /Pattern << /P << /Type /Pattern /PatternType 2 /Shading " sh " >> >> >>"
#define RELLENO "1 0 0 rg 0 0 100 100 re f /Pattern cs /P scn 0 0 100 100 re f"

typedef struct pagina {
    const char *recursos, *contenido;
    int x[2], y[2];          /* puntos que se miran, en el espacio de la página */
    uint8_t rgb[2][3];       /* color esperado en cada uno */
} pagina;

static const pagina paginas[] = {
    {PATRON("<< " AXIAL " >>"), RELLENO, {10, 75}, {50, 50}, {{0, 255, 0}, {0, 0, 255}}},
    {PATRON("<< " AXIAL " /BBox [0 0 50 100] >>"), RELLENO, {25, 75}, {50, 50}, {{0, 0, 255}, {255, 0, 0}}},
    {PATRON("<< /ShadingType 3 /ColorSpace /DeviceRGB /Coords [50 50 0 50 50 10] /Function " VERDE
            " /Background [0 0 1] >>"), RELLENO, {50, 10}, {50, 10}, {{0, 255, 0}, {0, 0, 255}}},
    {"<< /Shading << /S << " AXIAL " >> >> >>", "1 0 0 rg 0 0 100 100 re f /S sh", {10, 75}, {50, 50},
     {{0, 255, 0}, {255, 0, 0}}},
    {"<< /Shading << /S << /ShadingType 1 /ColorSpace /DeviceRGB /Domain [0 20 0 100] /Function 17 0 R"
     " /Background [0 0 1] >> >> >>", "1 0 0 rg 0 0 100 100 re f /S sh", {10, 75}, {50, 50},
     {{0, 255, 0}, {255, 0, 0}}},
    {PATRON("18 0 R"), RELLENO, {10, 75}, {10, 75}, {{0, 255, 0}, {0, 0, 255}}},
    {"<< /ExtGState << /G << /ca 0.5 >> >> /Pattern << /P << /Type /Pattern /PatternType 2 /Shading << " AXIAL
     " >> >> >> >>", "1 0 0 rg 0 0 100 100 re f /G gs /Pattern cs /P scn 0 0 100 100 re f", {10, 75}, {50, 50},
     {{128, 128, 0}, {128, 0, 128}}},
};
enum { NPAG = sizeof(paginas) / sizeof(paginas[0]) };

/* Flujos (no pueden ir directos), numerados a partir de 3 + 2 * NPAG = 17 */
static const char *const flujos[] = {
    "<< /FunctionType 4 /Domain [0 20 0 100] /Range [0 1 0 1 0 1] /Length 17 >>\nstream\n{ pop pop 0 1 0 }\nendstream",
    "<< /ShadingType 4 /ColorSpace /DeviceRGB /BitsPerCoordinate 8 /BitsPerComponent 8 /BitsPerFlag 8"
    " /Decode [0 255 0 255 0 1 0 1 0 1] /Background [0 0 1] /Filter /ASCIIHexDecode /Length 42 >>\nstream\n"
    "000000 00FF00 003200 00FF00 000032 00FF00>\nendstream",
};
enum { NFLUJOS = sizeof(flujos) / sizeof(flujos[0]) };
_Static_assert(3 + 2 * NPAG == 17, "las páginas citan los flujos como 17 0 R y 18 0 R");

static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 2);
    for (int i = 0; i < NPAG; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources %s /Contents %d 0 R >>",
                   paginas[i].recursos, 4 + 2 * i);
        pdf_contenido(&p, paginas[i].contenido);
    }
    for (int i = 0; i < NFLUJOS; i++) pdf_objeto(&p, "%s", flujos[i]);
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t a[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar_igual(d, p, LADO, a);
        for (int k = 0; k < 2; k++) {
            comprobar_punto(a, LADO, p, paginas[p].x[k], paginas[p].y[k], paginas[p].rgb[k], 2);
        }
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("fondo");
}
