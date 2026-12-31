/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un degradado axial o radial dentro de un recorte (Kripta Studios): solo se recorre la caja que deja ver el recorte. Dentro ha de
 * ser byte a byte el de la página sin recortar, y fuera, el papel: con sh y como patrón, derecho y girado, con /BBox y sin ella, con
 * recortes pegados a los bordes, con forma y dentro de otro, y con máscara suave. Y sin /Extend, con los dos extremos justo en el
 * centro de un píxel: que se pinte o no lo decide la última cifra del parámetro. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 200, RECORTES = 6, DEGRADADOS = 4 };

static const char *const degradado[DEGRADADOS] = {
    "/ShadingType 2 /Coords [20 30 170 140] /Extend [true true]",
    "/ShadingType 2 /Coords [20 30 170 140] /Extend [false true] /BBox [15 25 150 190]",
    "/ShadingType 3 /Coords [90 100 0 90 100 80] /Extend [true true]",
    "/ShadingType 3 /Coords [60 70 10 120 130 50] /Extend [true false] /BBox [5 5 180 170]",
};
/* La ruta, su caja en puntos y si es un rectángulo. */
static const struct { const char *ruta; int x0, y0, x1, y1; bool recta; } recorte[RECORTES] = {
    {"30 40 25 17 re W n", 30, 40, 55, 57, true},
    {"0 0 9 200 re W n", 0, 0, 9, 200, true},
    {"191 150 9 50 re W n", 191, 150, 200, 200, true},
    {"100 120 1 1 re W n", 100, 120, 101, 121, true},
    {"20 20 150 90 re W n 90 5 60 60 re W n", 90, 20, 150, 65, true},
    {"60 60 m 140 70 l 100 150 l h W n", 60, 60, 140, 150, false},
};

/* modo: 0, sh; 1, patrón; 2, sh con máscara suave. Sin recorte (r < 0), la página entera. */
static void pagina(int g, int r, int modo, bool girado, uint8_t *px) {
    const char *m = girado ? "0.9 0.35 -0.35 0.9 30 -20" : "1 0 0 1 0 0";
    char c[256];
    snprintf(c, sizeof(c), "%s %s %s", r < 0 ? "" : recorte[r].ruta, modo == 1 ? "/Pattern cs /P scn 0 0 200 200 re f" : modo == 2 ? "/G gs" : "",
             modo == 1 ? "" : girado ? "0.9 0.35 -0.35 0.9 30 -20 cm /S sh" : "/S sh");
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Shading << /S 7 0 R >>"
                   " /Pattern << /P 5 0 R >> /ExtGState << /G << /SMask << /S /Luminosity /G 6 0 R >> >> >> >> >>", LADO, LADO);
    pdf_contenido(&p, c);
    pdf_objeto(&p, "<< /PatternType 2 /Matrix [%s] /Shading 7 0 R >>", m);
    static const char gris[] = "0.6 g 0 0 200 200 re f";
    pdf_flujo(&p, gris, sizeof(gris) - 1, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Group << /S /Transparency /CS /DeviceGray >>");
    pdf_objeto(&p, "<< %s /ColorSpace /DeviceRGB /Function << /FunctionType 3 /Domain [0 1] /Bounds [0.4] /Encode [0 1 0 1] /Functions ["
                   "<< /FunctionType 2 /Domain [0 1] /C0 [0.9 0 0.2] /C1 [0 0.7 0.1] /N 1 >>"
                   "<< /FunctionType 2 /Domain [0 1] /C0 [0 0.7 0.1] /C1 [0.1 0.2 0.8] /N 1.7 >>] >> >>", degradado[g]);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    bp_close(d);
    pdf_liberar(&p);
}

/* Un degradado sin /Extend del centro de la columna a al de la b, con un recorte desde la columna x (x < 0, sin él). */
static void bordes(int a, int b, int x, uint8_t *px) {
    char c[64];
    snprintf(c, sizeof(c), x < 0 ? "/S sh" : "%d 0 %d 200 re W n /S sh", x, LADO - x);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Shading << /S 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, c);
    pdf_objeto(&p, "<< /ShadingType 2 /Coords [%d.5 0 %d.5 0] /ColorSpace /DeviceGray /Function << /FunctionType 2 /Domain [0 1] /C0 [0]"
                   " /C1 [0.4] /N 1 >> >>", a, b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    static uint8_t toda[LADO * LADO * 4], px[LADO * LADO * 4];
    for (int g = 0; g < DEGRADADOS; g++)
        for (int modo = 0; modo < 3; modo++)
            for (int girado = 0; girado < 2; girado++) {
                pagina(g, -1, modo, girado, toda);
                for (int r = 0; r < RECORTES; r++) {
                    pagina(g, r, modo, girado, px);
                    int dentro_mal = 0, fuera_mal = 0, tinta = 0;
                    for (int y = 0; y < LADO; y++)
                        for (int x = 0; x < LADO; x++) {
                            const uint8_t *a = px + (y * LADO + x) * 4, *b = toda + (y * LADO + x) * 4;
                            const int py = LADO - 1 - y;
                            const bool dentro = x >= recorte[r].x0 && x < recorte[r].x1 && py >= recorte[r].y0 && py < recorte[r].y1;
                            const bool papel = a[0] == 255 && a[1] == 255 && a[2] == 255, igual = memcmp(a, b, 4) == 0;
                            tinta += dentro && !papel;
                            if (!dentro) fuera_mal += !papel;
                            else if (recorte[r].recta) dentro_mal += !igual;
                        }
                    if (!recorte[r].recta) dentro_mal = memcmp(px + ((LADO - 85) * LADO + 98) * 4, toda + ((LADO - 85) * LADO + 98) * 4, 16) != 0;
                    COMPROBAR(dentro_mal == 0 && fuera_mal == 0, "degradado %d, recorte %d, modo %d%s: %d píxeles mal dentro y %d fuera", g, r, modo,
                              girado ? ", girado" : "", dentro_mal, fuera_mal);
                    /* el cono del último no llega a los recortes 0 y 4 */
                    if (r == 5 || (g < 3 && (r == 0 || r == 4))) COMPROBAR(tinta > 100, "degradado %d, recorte %d, modo %d: no se ve", g, r, modo);
                }
            }
    int distintos = 0;
    for (int a = 40; a < 100; a++) {
        const int b = a + 31 + 7 * (a % 13), x = 9 + a % 29;
        bordes(a, b, -1, toda);
        bordes(a, b, x, px);
        distintos += memcmp(toda, px, sizeof(px)) != 0;
    }
    COMPROBAR(distintos == 0, "%d degradados de 60 acaban en otra columna con recorte", distintos);
    return resultado("degradado_recorte");
}
