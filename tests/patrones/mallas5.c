/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las mallas de tipo 5 (Kripta Studios; ISO 32000-1, 8.7.4.5.6):
 *  - con /Function lo que se interpola es t, y la función se aplica en cada píxel: una rejilla de 2 x 2 con t de 0 a 1 y
 *    una función de tres tramos lisos son tres bandas, rojo, verde y azul. Con sh, de patrón y de máscara suave.
 *  - una malla ya pintada, otra vez con una máscara suave que pinta otra malla: sale la primera (y ASan no ve nada).
 *  - una malla de más de 4 MB, que con 4 hilos o más se pinta mientras se descomprime, sale igual que con menos, con algo encima y sin nada.
 * Cada página, igual con 1 y con 8 hilos. Sale con 0 si todo va bien. */
#include "prueba.h"
#include <zlib.h>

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

/* Vértices al azar en una rejilla que se sale de la página, y unos pocos muy lejos. */
static void grande(void) {
    enum { FILAS = 900, COLUMNAS = 1000, BYTES = 7, L = 512 };
    static const char *const contenido[] = {"/S sh", "/S sh /A gs 0 0 1 rg 20 20 400 440 re f /M gs 1 .5 0 rg 160 0 200 512 re f"};
    static uint8_t a[L * L * 4], b[L * L * 4];
    const size_t n = (size_t)FILAS * COLUMNAS * BYTES;
    char *v = (char *)malloc(n);
    if (!v) exit(2);
    uint32_t s = 12345u;
    for (size_t i = 0; i < n; i++) v[i] = (char)((s = s * 1103515245u + 12345u) >> 16);
    for (int f = 0; f < FILAS; f++) {
        for (int c = 0; c < COLUMNAS; c++) { /* 91 unidades por píxel; en la primera fila, las del azar */
            char *q = v + ((size_t)f * COLUMNAS + (size_t)c) * BYTES;
            const int x = 5000 + c * 55 + (uint8_t)q[0], y = 5000 + f * 61 + (uint8_t)q[2];
            if (f == 0) continue;
            q[0] = (char)(x >> 8), q[1] = (char)x, q[2] = (char)(y >> 8), q[3] = (char)y;
        }
    }
    uLongf m = compressBound((uLong)n);
    char *z = (char *)malloc(m);
    if (!z || compress2((Bytef *)z, &m, (const Bytef *)v, (uLong)n, 1) != Z_OK) exit(2);
    COMPROBAR(m > 4u << 20, "malla grande: solo %lu bytes", (unsigned long)m);
    for (int lejos = 0; lejos < 2; lejos++) {
        pdf p = {0};
        pdf_arbol(&p, 2, 3, 2);
        for (int i = 0; i < 2; i++) {
            pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 512 512] /Contents %d 0 R /Resources << /Shading << /S 7 0 R >>"
                           " /ExtGState << /A << /ca .37 >> /M << /BM /Multiply /ca .8 >> >> >> >>", 4 + 2 * i);
            pdf_contenido(&p, contenido[i]);
        }
        pdf_flujo(&p, z, m, "/Filter /FlateDecode /ShadingType 5 /BitsPerCoordinate 16 /BitsPerComponent 8 /VerticesPerRow %d"
                                " /ColorSpace /DeviceRGB /Decode [%s 0 1 0 1 0 1]", COLUMNAS,
                  lejos ? "-3000000 2999000 -3000000 2999000" : "-100 620 -100 620");
        pdf_acabar(&p);
        for (int i = 0; i < 2; i++) {
            for (int h = 1; h <= 8; h += h < 4 ? 1 : 4) { /* cada vez en un documento nuevo, que la malla pintada se queda en él */
                bp_doc *d = pdf_abrir(&p);
                dibujar(d, i, L, L, h, h == 1 ? a : b);
                bp_close(d);
                COMPROBAR(h == 1 || memcmp(a, b, sizeof(a)) == 0, "malla grande%s, página %d: distinta con 1 hilo y con %d", lejos ? " y lejos" : "", i + 1, h);
            }
        }
        pdf_liberar(&p);
    }
    free(z);
    free(v);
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
    grande();
    return resultado("mallas5");
}
