/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un patrón de mosaico que la página usa en un solo relleno, dentro de una celda (el fondo degradado de una diapositiva, por ejemplo), se pinta a la resolución de
 * la página (bp_patron_una, Kripta Studios): sale como su contenido puesto directamente, con 1 y con 8 hilos, y no cuesta mucho más.
 * En letras y zonas pequeñas, con más rellenos o si se ven dos celdas, sigue saliendo el mismo dibujo, y nueve ventanas de media página, donde puede
 * verse solo un trozo de la celda, son como en la página entera. Sale con 0 si todo va bien. */
#include <stdlib.h>
#include <time.h>

#include "prueba.h"

enum { LADO = 200, GRANDE = 1000, PAGINAS = 12 };

/* Un degradado, encima otro con una máscara suave, y una figura oblicua. El paso, 211,3, no cae en píxeles. */
#define DIBUJO "/S1 sh /M gs /S2 sh /N gs 0.1 0.6 0.3 rg 40.2 50.7 m 150.9 71.3 l 90.4 160.1 l h f"
#define RECURSOS "/Shading << /S1 5 0 R /S2 6 0 R >> /ExtGState << /M << /SMask << /Type /Mask /S /Luminosity /G 7 0 R >> >> /N << /SMask /None >> >>"

/* Sobre un degradado, rectángulos de lados sueltos: se redondean según lo lejos que caen de la superficie, que en una ventana corta la celda. */
#define CAJAS "/S1 sh 0.1 0.3 0.8 rg 11.13 20.27 33.41 17.73 re 60.38 9.91 0.83 140.2 re f 0.8 0.2 0.1 rg 30.71 61.03 90.17 0.71 re " \
              "71.56 80.44 41.9 38.35 re f 0.2 0.7 0.2 rg 18.84 131.47 121.3 9.09 re 126.22 24.6 7.31 88.88 re f"

static bp_doc *documento(pdf *p) {
    static const char *const orden[PAGINAS] = {
        "/Pattern cs /P scn 12 14 170 160 re f",
        "12 14 170 160 re W n " DIBUJO,
        "/Pattern cs /P scn 60 60 20 30 re f 100 90 8 9 re f",
        "60 60 20 30 re 100 90 8 9 re W n " DIBUJO,
        "/Pattern cs /Q scn 0 0 200 200 re f",
        "q 3 5 112 118 re W n /Pattern cs /Q scn -50 -50 400 400 re f Q",
        /* un solo relleno, aunque el patrón se nombre en una cadena y en un comentario y haya otro relleno entre q y Q */
        "/Span << /ActualText (f \\) /P scn f) >> BDC /Pattern cs /P scn q 0 g 2 3 5 6 re f Q 12 14 170 160 re f EMC % /P scn f\n",
        "q 0 g 2 3 5 6 re f Q 12 14 170 160 re W n " DIBUJO,
        "/Pattern cs /R scn 12 14 170 160 re f",
        "12 14 170 160 re W n q 1 0 0 1 9.3 11.6 cm " CAJAS " Q",
        /* el lado de arriba es el de la celda y, a GRANDE px, cae en el canto de una fila */
        "/Pattern cs /T scn 19.68906 34.03393 165.17437 97.35966 re f",
        "19.68906 34.03393 165.17437 97.35966 re W n q 1 0 0 1 19.66801 33.82426 cm " CAJAS " Q"};
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(p, "<< /Type /Pages /Count 12 /Kids [11 0 R 13 0 R 15 0 R 17 0 R 19 0 R 21 0 R 23 0 R 25 0 R 27 0 R 29 0 R 31 0 R 33 0 R] >>");
    pdf_objeto(p, "<< /FunctionType 2 /Domain [0 1] /C0 [0.9 0.7 0.1] /C1 [0.1 0.2 0.8] /N 1 >>");
    pdf_objeto(p, "<< /FunctionType 2 /Domain [0 1] /C0 [0.05] /C1 [0.95] /N 1 >>");
    pdf_objeto(p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 200 130] /Function 3 0 R /Extend [true true] >>");
    pdf_objeto(p, "<< /ShadingType 3 /ColorSpace /DeviceRGB /Coords [100 100 0 100 100 140] /Function 3 0 R /Extend [true true] >>");
    pdf_flujo(p, "/G sh", 5, "/Type /XObject /Subtype /Form /BBox [0 0 211.3 211.3] /Group << /S /Transparency /CS /DeviceGray >> /Resources"
                             " << /Shading << /G << /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 0 200] /Function 4 0 R /Extend"
                             " [true true] >> >> >>%s", "");
    pdf_flujo(p, DIBUJO, strlen(DIBUJO), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 211.3 211.3] /XStep 211.3 /YStep"
                                         " 211.3 /Resources << " RECURSOS " >>%s", "");
    pdf_flujo(p, DIBUJO, strlen(DIBUJO), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 121.3 121.3] /XStep 121.3 /YStep"
                                         " 121.3 /Matrix [1 0 0 1 -5.3 -2.1] /Resources << " RECURSOS " >>%s", "");
    pdf_flujo(p, CAJAS, strlen(CAJAS), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 181.7 181.7] /XStep 181.7 /YStep 181.7"
                                       " /Matrix [1 0 0 1 9.3 11.6] /Resources << " RECURSOS " >>%s", "");
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /Pattern << /P 8 0 R /Q 9 0 R /R 10 0 R /T 35 0 R >> " RECURSOS
                      " >> >>", i < 10 ? LADO : 300, i < 10 ? LADO : 300, 12 + 2 * i);
        pdf_contenido(p, orden[i]);
    }
    pdf_flujo(p, CAJAS, strlen(CAJAS), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 165.48222 97.56933] /XStep 165.48222"
                                         " /YStep 97.56933 /Matrix [1 0 0 1 19.66801 33.82426] /Resources << " RECURSOS " >>%s", "");
    pdf_acabar(p);
    return pdf_abrir(p);
}

static double cpu(bp_doc *d, int pagina, uint8_t *px) {
    double menos = 1e9;
    for (int i = 0; i < 3; i++) {
        const clock_t antes = clock();
        dibujar(d, pagina, GRANDE, GRANDE, 1, px);
        const double s = (double)(clock() - antes) / CLOCKS_PER_SEC;
        if (s < menos) menos = s;
    }
    return menos;
}

int main(void) {
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    pdf p = {0};
    bp_doc *d = documento(&p);
    for (int k = 0; k < PAGINAS; k += 2) {
        if (k == 4) continue;
        dibujar_igual(d, k, LADO, una);
        dibujar_igual(d, k + 1, LADO, otra);
        int peor = 0, borde = 0;
        for (size_t i = 0; i < sizeof(una); i++) {
            const int dif = abs((int)una[i] - (int)otra[i]);
            if (dif > peor) peor = dif;
            borde += dif > 2;
        }
        /* con la celda ampliada, los lados de la figura salen de 4 x 4 muestras */
        COMPROBAR(peor <= (k == 2 ? 24 : 2), "página %d: a %d niveles de su contenido puesto directamente (%d valores)", k, peor, borde);
    }
    for (int k = 0; k < PAGINAS; k++) {
        dibujar_igual(d, k, LADO, una);
        for (int v = 0; v < 9; v++) {
            enum { M = LADO / 2 };
            const int vx = v % 3 * (M / 2), vy = v / 3 * (M / 2);
            const bp_render_opts o = {.num_threads = 3, .use_viewport = 1, .vx0 = (double)vx / LADO, .vy0 = (double)vy / LADO,
                                      .vx1 = (double)(vx + M) / LADO, .vy1 = (double)(vy + M) / LADO};
            COMPROBAR(bp_render_page(d, k, M, M, &o, otra) == 0, "página %d, ventana %d: no se dibuja", k, v);
            int peor = 0;
            for (int y = 0; y < M; y++) {
                for (int x = 0; x < M * 4; x++) {
                    const int dif = abs((int)otra[y * M * 4 + x] - (int)una[((y + vy) * LADO + vx) * 4 + x]);
                    if (dif > peor) peor = dif;
                }
            }
            COMPROBAR(peor <= 1, "página %d, ventana %d: a %d niveles de la página", k, v, peor);
        }
    }
    /* En una ventana, el redondeo puede dejar ese lado justo por encima del canto. */
    enum { VX = 1, VY = 68, VW = 977, VH = 775 };
    uint8_t *px = (uint8_t *)malloc((size_t)GRANDE * GRANDE * 4u), *trozo = (uint8_t *)malloc((size_t)VW * VH * 4u);
    if (!px || !trozo) return 2;
    dibujar(d, 10, GRANDE, GRANDE, 4, px);
    const bp_render_opts o = {.num_threads = 4, .use_viewport = 1, .vx0 = (double)VX / GRANDE, .vy0 = (double)VY / GRANDE,
                              .vx1 = (double)(VX + VW) / GRANDE, .vy1 = (double)(VY + VH) / GRANDE};
    COMPROBAR(bp_render_page(d, 10, VW, VH, &o, trozo) == 0, "la ventana grande no se dibuja");
    int peor = 0;
    for (int y = 0; y < VH; y++) {
        for (int x = 0; x < VW * 4; x++) {
            const int dif = abs((int)trozo[y * VW * 4 + x] - (int)px[((y + VY) * GRANDE + VX) * 4 + x]);
            if (dif > peor) peor = dif;
        }
    }
    COMPROBAR(peor <= 1, "un lado en el canto de una fila: la ventana, a %d niveles de la página", peor);
    free(trozo);
    const double patron = cpu(d, 0, px), directo = cpu(d, 1, px);
    COMPROBAR(patron < 4.0 * directo + 0.01, "%.1f ms de CPU con el patrón y %.1f sin él", 1000.0 * patron, 1000.0 * directo);
    free(px);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("patron_una_celda");
}
