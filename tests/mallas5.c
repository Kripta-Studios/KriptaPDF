/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las mallas de tipo 5 (Kripta Studios; ISO 32000-1, 8.7.4.5.6):
 *  - con /Function lo que se interpola es t, y la función se aplica en cada píxel: una rejilla de 2 x 2 con t de 0 a 1 y
 *    una función de tres tramos lisos son tres bandas, rojo, verde y azul. Con sh, de patrón y de máscara suave.
 *  - una malla ya pintada, otra vez con una máscara suave que pinta otra malla: sale la primera (y ASan no ve nada).
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 96, NPAG = 4 };

/* La rejilla de 2 x 2 que llena la página; en cada vértice, n bytes de color: los de la izquierda y los de la derecha. */
static void malla(pdf *p, const char *dic, int n, const char *izquierda, const char *derecha) {
    texto t = {0};
    for (int i = 0; i < 4; i++) {
        const char xy[2] = {(char)(i & 1 ? 255 : 0), (char)(i & 2 ? 255 : 0)};
        anadir(&t, xy, 2);
        anadir(&t, i & 1 ? derecha : izquierda, (size_t)n);
    }
    pdf_flujo(p, t.b, t.n, "/ShadingType 5 /BitsPerCoordinate 8 /BitsPerComponent 8 /VerticesPerRow 2 %s", dic);
    free(t.b);
}

int main(void) {
    static const char *const contenido[NPAG] = {
        "/F sh", "/Pattern cs /P scn 0 0 96 96 re f", "/MF gs 1 0 0 rg 0 0 96 96 re f", "/V sh 1 g 0 0 96 96 re f /MB gs /V sh",
    };
    pdf p = {0};
    enum { O = 3 + 2 * NPAG };
    pdf_arbol(&p, NPAG, 3, 2);
    for (int i = 0; i < NPAG; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 96 96] /Contents %d 0 R /Resources << /Shading"
                       " << /F %d 0 R /V %d 0 R >> /Pattern << /P << /PatternType 2 /Shading %d 0 R >> >> /ExtGState"
                       " << /MF << /SMask << /S /Luminosity /G %d 0 R >> >> /MB << /SMask << /S /Luminosity /G %d 0 R >> >>"
                       " >> >> >>", 4 + 2 * i, O, O + 1, O, O + 4, O + 5);
        pdf_contenido(&p, contenido[i]);
    }
#define LISO(c) "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [" c "] /C1 [" c "] >> "
#define TRAMOS(a, b, c) "/Decode [0 96 0 96 0 1] /Function << /FunctionType 3 /Domain [0 1] /Bounds [.3333 .6667]" \
                        " /Encode [0 1 0 1 0 1] /Functions [" LISO(a) LISO(b) LISO(c) "] >>"
    malla(&p, "/ColorSpace /DeviceRGB " TRAMOS("1 0 0", "0 1 0", "0 0 1"), 1, "\0", "\377");
    malla(&p, "/ColorSpace /DeviceRGB /Decode [0 96 0 96 0 1 0 1 0 1]", 3, "\0\377\0", "\0\377\0");
    malla(&p, "/ColorSpace /DeviceGray /Decode [0 96 0 96 0 1]", 1, "\377", "\377");
    malla(&p, "/ColorSpace /DeviceGray " TRAMOS("1", "0", "1"), 1, "\0", "\377");
    static const char *const grupo = "/Type /XObject /Subtype /Form /BBox [0 0 96 96] /Group << /S /Transparency /CS"
                                     " /DeviceGray >> /Resources << /Shading << /S %d 0 R >> >>";
    pdf_flujo(&p, "/S sh", 5, grupo, O + 3);
    pdf_flujo(&p, "/S sh", 5, grupo, O + 2);
    pdf_acabar(&p);

    static const uint8_t R[3] = {255, 0, 0}, V[3] = {0, 255, 0}, A[3] = {0, 0, 255}, B[3] = {255, 255, 255};
    static const uint8_t *const bandas[NPAG][3] = {{R, V, A}, {R, V, A}, {R, B, R}, {V, V, V}};
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < NPAG; i++) {
        dibujar_igual(d, i, LADO, px);
        for (int k = 0; k < 3; k++) {
            for (int j = 0; j < 9; j++) comprobar_punto(px, LADO, i, 32 * k + 4 + 12 * (j % 3), 10 + 35 * (j / 3), bandas[i][k], 1);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("mallas5");
}
