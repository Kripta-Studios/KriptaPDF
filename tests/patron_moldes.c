/* SPDX-License-Identifier: AGPL-3.0-only */
/* Celdas de patrón con las mismas figuras (Kripta Studios; ISO 32000-1, 8.7.3): dentro de otro patrón comparten la
 * partición en piezas. Cada página se dibuja dos veces: las dos mitades con un patrón que lleva dentro los dos de la
 * pareja, y cada mitad con el suyo. Tienen que salir iguales. */
#include "prueba.h"

enum { LADO = 120 };

#define CIRCULO "16 10 m 16 13.3 13.3 16 10 16 c 6.7 16 4 13.3 4 10 c 4 6.7 6.7 4 10 4 c 13.3 4 16 6.7 16 10 c h "
#define TRIANGULO "20 6 m 28 9 l 23 17 l h "
/* los mismos, desde otro vértice o al revés */
#define TRIANGULO_GIRADO "28 9 m 23 17 l 20 6 l h "
#define TRIANGULO_VUELTO "23 17 m 28 9 l 20 6 l h "
#define FUERA "4 4 m 26 5 l 25 27 l 5 25 l h "
#define DENTRO "10 10 m 20 11 l 19 20 l 11 19 l h "
#define DENTRO_VUELTO "11 19 m 19 20 l 20 11 l 10 10 l h "
#define FONDO "0 0 30 30 re f "

static const char *const parejas[][2] = {
    {".9 g " FONDO "1 0 0 rg " CIRCULO TRIANGULO "f", ".2 g " FONDO "0 0 1 rg " CIRCULO TRIANGULO "f"},
    {".9 g " FONDO "1 0 0 rg " CIRCULO TRIANGULO "f", ".2 g " FONDO "0 0 1 rg " TRIANGULO_GIRADO CIRCULO "f"},
    {".9 g " FONDO "1 0 0 rg " CIRCULO TRIANGULO "f", ".2 g " FONDO "0 .7 0 rg " TRIANGULO_VUELTO CIRCULO "f"},
    /* uno dentro del otro: el sentido decide si hay hueco */
    {".9 g " FONDO "1 0 0 rg " FUERA DENTRO "f", ".2 g " FONDO "0 0 1 rg " FUERA DENTRO_VUELTO "f"},
    {".9 g " FONDO "1 0 0 rg " FUERA DENTRO_VUELTO "f", ".2 g " FONDO "0 0 1 rg " DENTRO FUERA "f"},
    {".9 g " FONDO "1 0 0 rg " FUERA DENTRO "f*", ".2 g " FONDO "0 0 1 rg " DENTRO_VUELTO FUERA "f*"},
    {".9 g " FONDO "1 0 0 rg " FUERA DENTRO "f", ".2 g " FONDO "0 0 1 rg " FUERA DENTRO "f*"},
    /* las mismas figuras en otro orden */
    {".9 g " FONDO "1 0 0 rg " FUERA "f 0 1 0 rg " DENTRO "f", ".2 g " FONDO "0 0 1 rg " DENTRO "f 1 1 0 rg " FUERA "f"},
};

#define CELDA(caja) "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 " caja

int main(void) {
    enum { N = sizeof(parejas) / sizeof(parejas[0]) };
    pdf p = {0};
    pdf_arbol(&p, 2 * N, 3, 2);
    /* páginas y contenidos: 3 a 4 N + 2; después, tres patrones por pareja */
    for (int i = 0; i < 2 * N; i++) {
        const int pat = 4 * N + 3 + 3 * (i / 2);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents %d 0 R"
                       " /Resources << /Pattern << /A %d 0 R /B %d 0 R /Los2 %d 0 R >> >> >>",
                   4 + 2 * i, pat, pat + 1, pat + 2);
        pdf_contenido(&p, i & 1 ? "/Pattern cs /A scn 0 0 60 120 re f /B scn 60 0 60 120 re f"
                                : "/Pattern cs /Los2 scn 0 0 120 120 re f");
    }
    for (int i = 0; i < N; i++) {
        for (int k = 0; k < 2; k++) {
            pdf_flujo(&p, parejas[i][k], strlen(parejas[i][k]),
                      CELDA("/BBox [0 0 30 30] /XStep 30 /YStep 30 /Matrix [.5 0 0 .5 0 0] /Resources << >>"));
        }
        const char *dos = "/Pattern cs /A scn 0 0 60 120 re f /B scn 60 0 60 120 re f";
        pdf_flujo(&p, dos, strlen(dos), CELDA("/BBox [0 0 120 120] /XStep 120 /YStep 120"
                  " /Resources << /Pattern << /A %d 0 R /B %d 0 R >> >>"), 4 * N + 3 + 3 * i, 4 * N + 4 + 3 * i);
    }
    pdf_acabar(&p);

    static uint8_t a[3 * LADO * 3 * LADO * 4], b[3 * LADO * 3 * LADO * 4];
    bp_doc *doc = pdf_abrir(&p);
    for (int i = 0; i < N; i++) {
        for (int e = 1; e <= 3; e++) {
            const int lado = e * LADO;
            int mal = 0;
            dibujar_igual(doc, 2 * i, lado, a);
            dibujar_igual(doc, 2 * i + 1, lado, b);
            for (int k = 0; k < lado * lado * 4; k++) mal += abs(a[k] - b[k]) > 1;
            COMPROBAR(mal == 0, "pareja %d a %d px: %d valores distintos", i, lado, mal);
        }
    }
    bp_close(doc);
    pdf_liberar(&p);
    return resultado("patron_moldes");
}
