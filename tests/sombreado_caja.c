/* SPDX-License-Identifier: AGPL-3.0-only */
/* La /BBox de un sombreado recorta mientras se pinta, además del recorte en curso (ISO 32000-1, tabla 78), en los siete
 * tipos: con sh y como patrón, girada, con las esquinas en cualquier orden, con otro recorte y con máscara suave. También
 * con una esquina lejísimos, y con miles de mallas en una página grande, que cuestan lo que sus cajas y no la página. */
#include "prueba.h"
#include <math.h>
#include <time.h>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define CON_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(CON_ASAN)
#define VECES 6.0 /* con gcc sale en cuatro: lo que cuesta pedir memoria para cada una */
#else
#define VECES 2.0
#endif

enum { LADO = 64, GRANDE = 3000, MALLAS = 3000 };

static void byte(texto *t, int v) {
    const char c = (char)v;
    anadir(t, &c, 1);
}

/* Punto de la malla: de 0 a 255 en cada eje son de -32 a 32 (/Decode), y un color rojo. */
static void punto(texto *t, int x, int y) {
    byte(t, x);
    byte(t, y);
}
static void rojo(texto *t) {
    byte(t, 255);
    byte(t, 0);
    byte(t, 0);
}

/* El sombreado, rojo de -32 a 32 en los dos ejes. */
static void sombreado(pdf *p, int tipo, const char *caja) {
    static const char *const fun = "<< /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [1 0 0] /N 1 >>";
    if (tipo == 2 || tipo == 3) {
        pdf_objeto(p, "<< /ShadingType %d /ColorSpace /DeviceRGB /Coords [%s] /Extend [true true] /Function %s %s >>", tipo,
                   tipo == 2 ? "-32 0 32 0" : "0 0 0 0 0 90", fun, caja);
        return;
    }
    if (tipo == 1) {
        pdf_objeto(p, "<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [-32 32 -32 32] /Function %d 0 R %s >>", p->n + 2, caja);
        pdf_flujo(p, "{ pop pop 1 0 0 }", 17, "/FunctionType 4 /Domain [-32 32 -32 32] /Range [0 1 0 1 0 1]");
        return;
    }
    texto d = {0};
    static const int esquina[4][2] = {{0, 0}, {255, 0}, {0, 255}, {255, 255}};
    if (tipo == 4 || tipo == 5) {
        for (int i = 0; i < 4; i++) {
            if (tipo == 4) byte(&d, i < 3 ? 0 : 1);
            punto(&d, esquina[i][0], esquina[i][1]);
            rojo(&d);
        }
    } else { /* un parche cuadrado de lados rectos; el 7 lleva además sus cuatro puntos de dentro */
        static const int borde[12][2] = {{0, 0},     {0, 85},   {0, 170}, {0, 255}, {85, 255}, {170, 255},
                                         {255, 255}, {255, 170}, {255, 85}, {255, 0}, {170, 0},  {85, 0}};
        static const int medio[4][2] = {{85, 85}, {85, 170}, {170, 170}, {170, 85}};
        byte(&d, 0);
        for (int i = 0; i < 12; i++) punto(&d, borde[i][0], borde[i][1]);
        for (int i = 0; tipo == 7 && i < 4; i++) punto(&d, medio[i][0], medio[i][1]);
        for (int i = 0; i < 4; i++) rojo(&d);
    }
    pdf_flujo(p, d.b, d.n, "/ShadingType %d /ColorSpace /DeviceRGB /BitsPerCoordinate 8 /BitsPerComponent 8 %s"
              " /Decode [-32 32 -32 32 0 1 0 1 0 1] %s", tipo, tipo == 5 ? "/VerticesPerRow 2" : "/BitsPerFlag 8", caja);
    free(d.b);
}

/* Una página de LADO con el sombreado centrado. modo: 0, sh; 1, patrón; 2, sh con otro recorte; 3, sh con máscara suave. */
static void pagina(int tipo, int modo, bool girado, const char *caja, uint8_t *px) {
    const char *m = girado ? "0.70710678 0.70710678 -0.70710678 0.70710678 32 32" : "1 0 0 1 32 32";
    char c[256];
    if (modo == 1) snprintf(c, sizeof(c), "/Pattern cs /P scn 0 0 %d %d re f", LADO, LADO);
    else snprintf(c, sizeof(c), "%s%s %s cm /S sh", modo == 3 ? "/G gs " : "", modo == 2 ? "0 0 32 64 re W n" : "", m);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Shading << /S 7 0 R >>"
                   " /Pattern << /P 5 0 R >> /ExtGState << /G << /SMask << /S /Luminosity /G 6 0 R >> >> >> >> >>", LADO, LADO);
    pdf_contenido(&p, c);
    pdf_objeto(&p, "<< /PatternType 2 /Matrix [%s] /Shading 7 0 R >>", m);
    pdf_flujo(&p, "1 g 0 0 64 64 re f", 18, "/Type /XObject /Subtype /Form /BBox [0 0 64 64]"
              " /Group << /S /Transparency /CS /DeviceGray >>");
    sombreado(&p, tipo, caja);
    pdf_acabar(&p);
    bp_doc *doc = pdf_abrir(&p);
    dibujar_igual(doc, 0, LADO, px);
    bp_close(doc);
    pdf_liberar(&p);
}

/* MALLAS sombreados de tipo 4 en columnas de 60, cada uno con su caja de 40 por 20 o sin ella. Devuelve su CPU. */
static double muchas(const char *caja, const uint8_t rojo_[3], const uint8_t blanco[3]) {
    double cpu = 0;
    texto c = {0};
    for (int i = 0; i < MALLAS; i++) {
        char o[96];
        const int n = snprintf(o, sizeof(o), "q 1 0 0 1 %d %d cm /S sh Q\n", 32 + 60 * (i % 24), 32 + 30 * (i / 24 % 48));
        anadir(&c, o, (size_t)n);
    }
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Shading << /S 5 0 R >> >> >>",
               GRANDE, GRANDE);
    pdf_flujo(&p, c.b, c.n, "%s", "");
    sombreado(&p, 4, caja);
    pdf_acabar(&p);
    bp_doc *doc = pdf_abrir(&p);
    uint8_t *px = (uint8_t *)malloc((size_t)GRANDE * GRANDE * 4u);
    COMPROBAR(px != NULL, "sin memoria");
    if (px) {
        const clock_t antes = clock();
        dibujar(doc, 0, GRANDE, GRANDE, 1, px);
        cpu = (double)(clock() - antes) / CLOCKS_PER_SEC;
        for (int i = 0; blanco && i < 24 * 48; i++) {
            const int x = 32 + 60 * (i % 24), y = 32 + 30 * (i / 24);
            comprobar_punto(px, GRANDE, 4, x, y, rojo_, 0);
            comprobar_punto(px, GRANDE, 4, x + 18, y - 8, rojo_, 0);
            comprobar_punto(px, GRANDE, 4, x + 23, y, blanco, 0);
            comprobar_punto(px, GRANDE, 4, x, y + 13, blanco, 0);
        }
    }
    free(px);
    bp_close(doc);
    pdf_liberar(&p);
    free(c.b);
    return cpu;
}

int main(void) {
    static const uint8_t ROJO[3] = {255, 0, 0}, BLANCO[3] = {255, 255, 255};
    static uint8_t px[LADO * LADO * 4];
    for (int tipo = 1; tipo <= 7; tipo++) {
        for (int modo = 0; modo < 4; modo++) {
            for (int girado = 0; girado < 2; girado++) {
                /* sin caja: rojo en el centro y cerca del borde */
                pagina(tipo, modo, girado, "", px);
                comprobar_punto(px, LADO, tipo, 30, 32, ROJO, 0);
                comprobar_punto(px, LADO, tipo, 30, 8, ROJO, 0);
                /* la caja, de -20 a 20 por -10 a 10, con las esquinas en los dos órdenes */
                for (int orden = 0; orden < 2; orden++) {
                    pagina(tipo, modo, girado, orden ? "/BBox [20 10 -20 -10]" : "/BBox [-20 -10 20 10]", px);
                    for (int y = 1; y <= LADO; y++) {
                        for (int x = 0; x < LADO; x++) {
                            const double dx = x + 0.5 - 32, dy = y - 0.5 - 32;
                            const double u = girado ? (dx + dy) * 0.70710678 : dx, v = girado ? (dy - dx) * 0.70710678 : dy;
                            if (modo == 2 && x >= 31 && x <= 32) continue; /* el borde del otro recorte */
                            const bool corta = modo == 2 && x > 32;
                            if (fabs(u) < 19 && fabs(v) < 9 && !corta) comprobar_punto(px, LADO, tipo, x, y, ROJO, 0);
                            else if (fabs(u) > 21 || fabs(v) > 11 || corta) comprobar_punto(px, LADO, tipo, x, y, BLANCO, 0);
                        }
                    }
                }
                /* una caja que deja fuera todo el sombreado */
                pagina(tipo, modo, girado, "/BBox [100 100 120 120]", px);
                comprobar_punto(px, LADO, tipo, 30, 32, BLANCO, 0);
                /* con la esquina de abajo a la izquierda lejísimos, la otra sigue en su sitio */
                pagina(tipo, modo, girado, "/BBox [-1000000000000000000000.5 -1000000000000000000000.5 100 10]", px);
                if (modo != 2) comprobar_punto(px, LADO, tipo, 40, 36, ROJO, 0);
                if (!girado) comprobar_punto(px, LADO, tipo, 28, 50, BLANCO, 0);
            }
        }
    }
    /* con caja sale en menos de la mitad que sin ella; recorriendo la página por cada una, en más de seis veces más (con ASan,
     * en muchas más) */
    const double sin = muchas("", ROJO, NULL), con = muchas("/BBox [-20 -10 20 10]", ROJO, BLANCO);
    COMPROBAR(con <= VECES * sin + 0.05, "%.3f s de CPU con caja y %.3f sin ella", con, sin);
    return resultado("sombreado_caja");
}
