/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del borde de la /BBox de un formulario dibujado por su textura (Kripta Studios; bp_tex_borde y q1t_borde).
 * La /BBox recorta como un trayecto (ISO 32000-1, 8.10.1 y 8.5.4): un formulario que se sale de ella tiene que verse como el relleno
 * de su rectángulo, con la parte de cada píxel que cubre. Antes el píxel entraba entero o no entraba. Sale con 0 si va bien. */
#include "prueba.h"

enum { LADO = 300 };
#define LLENO "0.1 0.3 0.8 rg -50 -50 300 300 re f"
#define MARCO "0.5 0.5 99 59 re S"

/* contenido, tal cual o con cada /H Do cambiado por hoja escrita en su sitio. */
static void colocar(const char *const *lugar, int n, const char *hoja, const char *en_sitio, const char *dic, uint8_t *px) {
    char c[2048] = "";
    for (int i = 0; i < n; i++) {
        const size_t l = strlen(c);
        snprintf(c + l, sizeof c - l, "q %s cm %s Q ", lugar[i], en_sitio ? en_sitio : "/H Do");
    }
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /H 5 0 R >> >> >>",
               LADO, LADO);
    pdf_contenido(&p, c);
    pdf_flujo(&p, hoja, strlen(hoja), "/Type /XObject /Subtype /Form /BBox [0 0 100 60] %s /Resources << >>", dic);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    bp_close(d);
    pdf_liberar(&p);
}

/* Píxeles que se apartan más de tope niveles, y la mayor diferencia. */
static int distintos(const uint8_t *a, const uint8_t *b, int tope, int *peor) {
    int n = 0;
    *peor = 0;
    for (int i = 0; i < LADO * LADO * 4; i++) {
        const int d = abs(a[i] - b[i]);
        if (d > *peor) *peor = d;
        n += d > tope;
    }
    return n;
}

/* Dos copias de la hoja en cada lugar, dentro de un grupo: la primera con una máscara suave negra, que no pinta nada, y la segunda con
 * otra blanca, que la deja como está; o sin ella, si no con_mascara. */
static void colocar_con_mascara(const char *const *lugar, int n, bool con_mascara, uint8_t *px) {
    char c[2048] = "";
    for (int i = 0; i < n; i++) {
        const size_t l = strlen(c);
        snprintf(c + l, sizeof c - l, "q /N gs %s cm /H Do Q q /%s gs %s cm /H Do Q ", lugar[i], con_mascara ? "B" : "T", lugar[i]);
    }
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /G 6 0 R >> >> >>",
               LADO, LADO);
    pdf_contenido(&p, "/G Do");
    pdf_flujo(&p, LLENO, strlen(LLENO), "/Type /XObject /Subtype /Form /BBox [0 0 100 60] /Resources << >>");
    pdf_flujo(&p, c, strlen(c), "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Group << /S /Transparency /I true >> /Resources <<"
              " /XObject << /H 5 0 R >> /ExtGState << /N << /SMask << /S /Luminosity /G 7 0 R >> >>"
              " /B << /SMask << /S /Luminosity /G 8 0 R >> >> /T << /SMask /None >> >> >>", LADO, LADO);
    for (int g = 0; g < 2; g++) {
        pdf_flujo(&p, "/L sh", 5, "/Type /XObject /Subtype /Form /BBox [-900 -900 900 900] /Group << /S /Transparency /CS /DeviceGray >>"
                  " /Resources << /Shading << /L << /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 100 0] /Extend [true true]"
                  " /Function << /FunctionType 2 /Domain [0 1] /C0 [%d] /C1 [%d] /N 1 >> >> >> >>", g, g);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    static uint8_t A[LADO * LADO * 4], B[LADO * LADO * 4];
    static const char *const rectos[] = {"1 0 0 1 20.3 20.6", "1 0 0 1 150.5 20.25", "0.63 0 0 0.71 20.8 120.4", "0.4 0 0 -0.45 150.1 190.7",
                                         "0 0.8 -0.8 0 90.35 200.15"};
    static const char *const girados[] = {"0.9553 0.2955 -0.2955 0.9553 40 20", "0.5 -0.35 0.35 0.5 170 120",
                                          "0.7 0.7 -0.7 0.7 90 150"};
    /* Un giro de nada: cada borde recorre cientos de píxeles con el centro fuera de la caja y parte de su superficie dentro. Los
     * dos últimos son reglas de 0,6 px. */
    static const char *const casi[] = {"1 0.0035 -0.0035 1 20.3 20.6", "1 0.000001 -0.000001 1 150.5 20.5",
                                       "2.5 0.0087 -0.000035 0.01 20.2 130.3", "0.000035 2.5 -0.01 0.000035 270.4 20.3"};
    static const char *const justos[] = {"1 0 0 1 20 20", "1 0 0 1 150 20", "0.5 0 0 0.5 20 120", "2 0 0 2 90 150"};
    static const char *const dics[] = {"", "/Group << /S /Transparency /I true >>"};
    int peor;
    for (int g = 0; g < 2; g++) {
        colocar(rectos, 5, LLENO, NULL, dics[g], A);
        colocar(rectos, 5, LLENO, "0.1 0.3 0.8 rg 0 0 100 60 re f", dics[g], B);
        int n = distintos(A, B, 24, &peor);
        COMPROBAR(n == 0, "sin girar: %d muestras fuera de sitio, la peor por %d niveles", n, peor);

        colocar(girados, 3, LLENO, NULL, dics[g], A);
        colocar(girados, 3, LLENO, "0.1 0.3 0.8 rg 0 0 100 60 re f", dics[g], B);
        n = distintos(A, B, 72, &peor);
        COMPROBAR(n == 0, "girados: %d muestras fuera de sitio, la peor por %d niveles", n, peor);

        colocar(casi, 4, LLENO, NULL, dics[g], A);
        colocar(casi, 4, LLENO, "0.1 0.3 0.8 rg 0 0 100 60 re f", dics[g], B);
        n = distintos(A, B, 40, &peor);
        COMPROBAR(n == 0, "casi sin girar: %d muestras fuera de sitio, la peor por %d niveles", n, peor);

        /* Con el borde justo entre dos píxeles no hay nada que repartir. */
        colocar(justos, 4, LLENO, NULL, dics[g], A);
        colocar(justos, 4, LLENO, "0.1 0.3 0.8 rg 0 0 100 60 re f", dics[g], B);
        n = distintos(A, B, 1, &peor);
        COMPROBAR(n == 0, "en su sitio justo: %d muestras distintas, la peor por %d niveles", n, peor);

        /* Los cuatro lados de un marco pegado a la caja pesan casi lo mismo que dibujado sin formulario (dentro se lee una sola muestra por píxel). */
        colocar(rectos, 1, MARCO, NULL, dics[g], A);
        colocar(rectos, 1, MARCO, MARCO, dics[g], B);
        long ta[4] = {0}, tb[4] = {0};
        for (int y = 0; y < LADO; y++) {
            for (int x = 0; x < LADO; x++) {
                const int i = 4 * (y * LADO + x), yy = LADO - 1 - y;
                const int lado = yy > 25 && yy < 75 ? (x < 60 ? 0 : 1) : x > 30 && x < 110 ? (yy < 50 ? 2 : 3) : -1;
                if (lado < 0) continue;
                ta[lado] += 255 - A[i];
                tb[lado] += 255 - B[i];
            }
        }
        for (int l = 0; l < 4; l++) {
            COMPROBAR(labs(ta[l] - tb[l]) <= tb[l] / 5, "marco, lado %d: tinta %ld, y sin formulario %ld", l, ta[l], tb[l]);
        }
    }
    /* La máscara suave se calcula en todas las columnas que se pintan. Si faltan las del borde, ahí queda lo que hubiera en la
     * memoria: la máscara negra de la primera copia. */
    colocar_con_mascara(girados, 3, true, A);
    colocar_con_mascara(girados, 3, false, B);
    int n = distintos(A, B, 1, &peor), pintados = 0;
    for (int i = 0; i < LADO * LADO; i++) pintados += B[i * 4] < 128;
    COMPROBAR(pintados > 5000, "con máscara: solo %d píxeles pintados", pintados);
    COMPROBAR(n == 0, "con máscara: %d muestras distintas, la peor por %d niveles", n, peor);
    return resultado("borde_caja");
}
