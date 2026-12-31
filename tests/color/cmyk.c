/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de DeviceCMYK (Kripta Studios; ISO 32000-1, 8.6.4.4): el color es el de las tintas de imprenta (SWOP), no la resta
 * de 10.3.5, y es el mismo se pinte como se pinte. Cada página es un color, en ocho columnas: relleno, trazo, sombreado
 * axial y de función, imagen de 8 bits, imagen indexada, y rellenos de Separation y de ICCBased de cuatro componentes.
 * Los esperados son los del perfil de NOTICE, calculados con LittleCMS (colorimétrica relativa, sin optimizar). Cada
 * página, igual con 1 y con 8 hilos. Y una página con más imágenes pequeñas de las que se
 * reparten en hilos por su color (bp_imagen_hilos_color), igual con cualquier número. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 160, COLUMNAS = 8, ANCHO = LADO / COLUMNAS };

typedef struct color {
    uint8_t cmyk[4], rgb[3];
    int tol;
} color;

static const color colores[] = {
    {{0, 0, 0, 0}, {255, 255, 255}, 0},       /* papel */
    {{255, 255, 255, 255}, {0, 0, 0}, 0},     /* negro rico */
    {{255, 0, 0, 0}, {0, 174, 239}, 1},
    {{0, 255, 0, 0}, {236, 0, 140}, 1},
    {{0, 0, 255, 0}, {255, 242, 0}, 1},
    {{0, 0, 0, 255}, {35, 31, 32}, 1},
    {{255, 255, 0, 0}, {46, 48, 146}, 1},
    {{0, 255, 255, 0}, {237, 28, 36}, 1},
    {{0, 0, 0, 128}, {147, 149, 151}, 1},
    {{0, 0, 13, 0}, {255, 254, 242}, 1},      /* crema */
    {{128, 26, 92, 0}, {130, 187, 173}, 1},
};
enum { NPAG = sizeof(colores) / sizeof(colores[0]), OBJ = 9 };

/* Por página, desde p = 3 + 9i: la página, el contenido, los dos sombreados, la función del segundo, las dos imágenes, la
 * función de la tinta y el perfil (vacío: cuenta su /N). */
static pdf pdf_de_prueba(void) {
    pdf d = {0};
    pdf_arbol(&d, NPAG, 3, OBJ);
    for (int i = 0; i < NPAG; i++) {
        const uint8_t *t = colores[i].cmyk;
        const int p = 3 + OBJ * i;
        char v[64], prog[80];
        snprintf(v, sizeof(v), "%.6f %.6f %.6f %.6f", t[0] / 255.0, t[1] / 255.0, t[2] / 255.0, t[3] / 255.0);
        snprintf(prog, sizeof(prog), "{ pop pop %s }", v);
        pdf_objeto(&d, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 160 160] /Contents %d 0 R /Resources <<"
                       " /Shading << /A %d 0 R /F %d 0 R >> /XObject << /I %d 0 R /J %d 0 R >> /ColorSpace <<"
                       " /T [/Separation /Tinta /DeviceCMYK %d 0 R] /P [/ICCBased %d 0 R] >> >> >>",
                   p + 1, p + 2, p + 3, p + 5, p + 6, p + 7, p + 8);
        texto c = {0};
        poner(&c, "%s k 0 0 20 160 re f %s K 20 w 30 0 m 30 160 l S q 40 0 20 160 re W n /A sh Q q 60 0 20 160 re W n /F sh Q"
                  " q 20 0 0 160 80 0 cm /I Do Q q 20 0 0 160 100 0 cm /J Do Q /T cs 1 scn 120 0 20 160 re f"
                  " /P cs %s scn 140 0 20 160 re f", v, v, v);
        pdf_contenido(&d, c.b);
        free(c.b);
        pdf_objeto(&d, "<< /ShadingType 2 /ColorSpace /DeviceCMYK /Coords [0 0 160 0] /Function"
                       " << /FunctionType 2 /Domain [0 1] /N 1 /C0 [%s] /C1 [%s] >> >>", v, v);
        pdf_objeto(&d, "<< /ShadingType 1 /ColorSpace /DeviceCMYK /Domain [0 160 0 160] /Function %d 0 R >>", p + 4);
        pdf_flujo(&d, prog, strlen(prog), "/FunctionType 4 /Domain [0 160 0 160] /Range [0 1 0 1 0 1 0 1]");
        uint8_t im[4 * 16];
        for (int k = 0; k < 16; k++) memcpy(im + 4 * k, t, 4);
        pdf_flujo(&d, im, sizeof(im), "/Type /XObject /Subtype /Image /Width 4 /Height 4 /BitsPerComponent 8"
                                      " /ColorSpace /DeviceCMYK");
        pdf_flujo(&d, "\0", 1, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8"
                               " /ColorSpace [/Indexed /DeviceCMYK 0 <%02x%02x%02x%02x>]", t[0], t[1], t[2], t[3]);
        pdf_objeto(&d, "<< /FunctionType 2 /Domain [0 1] /N 1 /C0 [0 0 0 0] /C1 [%s] >>", v);
        pdf_flujo(&d, "", 0, "/N 4 /Alternate /DeviceCMYK");
    }
    pdf_acabar(&d);
    return d;
}

/* 45 imágenes, tantas de cada clase: a su tamaño, reducidas (bp_imagen_caja) y con máscara de color. */
static void comprobar_muchas(void) {
    enum { L = 600, CUANTAS = 45, GRANDE = 200 };
    static uint8_t una[L * L * 4], otra[L * L * 4];
    static char px[GRANDE * GRANDE * 4], o[8000];
    static const char *const clase[3] = {"", "", " /Mask [0 40 0 255 0 255 0 255]"};
    static const int lado[3] = {92, GRANDE, 96};
    size_t n = 0;
    for (int i = 0; i < CUANTAS; i++)
        n += (size_t)snprintf(o + n, sizeof(o) - n, "q %d 0 0 %d %d %d cm /I%d Do Q\n", i % 3 == 1 ? 70 : 90, i % 3 == 1 ? 70 : 90,
                              5 + i % 9 * 62, 5 + i / 9 * 100, i % 3);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
               " /Resources << /XObject << /I0 5 0 R /I1 6 0 R /I2 7 0 R >> >> >>", L, L);
    pdf_flujo(&p, o, n, "%s", "");
    for (int i = 0; i < 3; i++) {
        const size_t bytes = (size_t)lado[i] * (size_t)lado[i] * 4u;
        for (size_t k = 0; k < bytes; k++) px[k] = (char)((k * 2654435769u + (size_t)i) >> 13);
        pdf_flujo(&p, px, bytes, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceCMYK%s",
                  lado[i], lado[i], clase[i]);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, L, L, 1, una);
    for (int h = 2; h <= 9; h++) {
        dibujar(d, 0, L, L, h, otra);
        COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "muchas imágenes: distinto con %d hilos", h);
    }
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t a[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        dibujar_igual(d, p, LADO, a);
        const uint8_t *relleno = a + ((size_t)(LADO / 2) * LADO + ANCHO / 2) * 4u;
        for (int k = 0; k < COLUMNAS; k++) {
            const int x = ANCHO * k + ANCHO / 2;
            comprobar_punto(a, LADO, p, x, LADO / 2, colores[p].rgb, colores[p].tol);
            comprobar_punto(a, LADO, p, x, LADO / 2, relleno, 1); /* y como el relleno */
        }
    }
    bp_close(d);
    pdf_liberar(&doc);
    comprobar_muchas();
    return resultado("cmyk");
}
