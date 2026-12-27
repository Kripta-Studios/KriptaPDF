/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la geometría de los sombreados de función (tipo 1), bp_ps.c (Kripta Studios).
 *
 * 1. Una función que itera hasta que decide el último bit de su entrada: la página, igual con cualquier número de hilos, y cada
 *    ventana, igual que ese trozo de la página. También con un cm con decimales, dentro de un patrón y con la página estirada.
 * 2. Los bordes de /BBox y de /Domain que pasan justo por centros de píxel se pintan. */
#include "prueba.h"

/* La página estirada, a w x h píxeles: igual con 1, 4 y 8 hilos, y cada ventana, de 61 x 43 y sin empezar en múltiplo de cuatro,
 * igual que ese trozo. */
static void estirada(bp_doc *d, int w, int h) {
    enum { VW = 61, VH = 43 };
    const size_t bytes = (size_t)w * (size_t)h * 4u;
    uint8_t *px = malloc(bytes), *otra = malloc(bytes);
    static uint8_t trozo[VW * VH * 4];
    if (!px || !otra) exit(2);
    dibujar(d, 0, w, h, 1, px);
    for (int hilos = 4; hilos <= 8; hilos += 4) {
        dibujar(d, 0, w, h, hilos, otra);
        COMPROBAR(memcmp(px, otra, bytes) == 0, "a %d x %d, distinta con %d hilos", w, h, hilos);
    }
    int distintas = 0;
    for (int y0 = 5; y0 + VH <= h; y0 += VH + 17)
        for (int x0 = 1; x0 + VW <= w; x0 += VW + 6) {
            bp_render_opts o = {0};
            o.num_threads = 1;
            o.use_viewport = 1;
            o.vx0 = (double)x0 / w, o.vx1 = (double)(x0 + VW) / w;
            o.vy0 = (double)y0 / h, o.vy1 = (double)(y0 + VH) / h;
            COMPROBAR(bp_render_page(d, 0, VW, VH, &o, trozo) == 0, "no dibuja la ventana %d, %d", x0, y0);
            bool igual = true;
            for (int y = 0; igual && y < VH; y++)
                igual = memcmp(trozo + y * VW * 4, px + ((size_t)(y0 + y) * (size_t)w + (size_t)x0) * 4u, VW * 4) == 0;
            distintas += !igual;
        }
    COMPROBAR(distintas == 0, "a %d x %d: %d ventanas distintas", w, h, distintas);
    free(px);
    free(otra);
}

/* z = |z^2| + c, 200 veces, en una página de 301 x 301 puntos: los puntos del borde dependen del último bit. */
static void pagina(int lado, const char *antes, const char *matriz, const char *espacio, const char *rango, const char *fin) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 301 301] /Contents 4 0 R /Resources << /Shading << /S 5 0 R >> "
                  "/Pattern << /P << /PatternType 2 /Shading 5 0 R /Matrix [0.913 0 0 0.913 7.77 3.31] >> >> >> >>");
    pdf_contenido(&p, antes);
    pdf_objeto(&p, "<< /ShadingType 1 /ColorSpace %s /Domain [-2 2 -2 2] /Matrix [%s] /Function 6 0 R >>", espacio, matriz);
    texto t = {0};
    poner(&t, "{ 0 0 0\n");
    for (int i = 0; i < 200; i++)
        poner(&t, "2 copy dup mul exch dup mul add 4 lt {2 copy mul 2.03 mul 3 1 roll dup mul exch dup mul exch sub abs 4 index add "
                  "exch 3 index add 3 -1 roll 1 add 3 1 roll} if\n");
    poner(&t, "pop pop 3 1 roll pop pop %s }", fin);
    pdf_flujo(&p, t.b, t.n, "/FunctionType 4 /Domain [-2 2 -2 2] /Range [%s]", rango);
    pdf_acabar(&p);
    bp_doc *doc = pdf_abrir(&p);
    uint8_t *px = malloc((size_t)lado * (size_t)lado * 4u);
    dibujar_igual(doc, 0, lado, px);
    comprobar_ventanas(doc, 0, lado, 43);
    estirada(doc, lado, lado);
    estirada(doc, lado + 57, lado - 38);
    estirada(doc, lado / 2, lado + 11);
    free(px);
    free(t.b);
    bp_close(doc);
    pdf_liberar(&p);
}

/* Los bordes de /BBox y de /Domain, justo en centros de píxel, son del sombreado: de 10,5 a 40,5 puntos, 31 píxeles por lado. */
static void borde(const char *que, const char *sombreado, int color) {
    static const char *const funcion[] = {"{ pop pop 1 0 0 }", "{ mul sin abs 0 mul 1 exch 0 }", "{ pop pop 1 }"};
    static const char *const roja = "[/Separation /T /DeviceRGB << /FunctionType 2 /Domain [0 1] /C0 [1 1 1] /C1 [1 0 0] /N 1 >>]";
    enum { LADO = 64 };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 64 64] /Contents 4 0 R /Resources << /Shading << /S 5 0 R >> >> >>");
    pdf_contenido(&p, "/S sh");
    pdf_objeto(&p, "<< /ShadingType 1 /ColorSpace %s %s /Function 6 0 R >>", color == 2 ? roja : "/DeviceRGB", sombreado);
    pdf_flujo(&p, funcion[color], strlen(funcion[color]), "/FunctionType 4 /Domain [-1e6 1e6 -1e6 1e6] /Range [%s]",
              color == 2 ? "0 1" : "0 1 0 1 0 1");
    pdf_acabar(&p);
    bp_doc *doc = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    dibujar_igual(doc, 0, LADO, px);
    comprobar_ventanas(doc, 0, LADO, 9);
    int dentro = 0, fuera = 0;
    for (int y = 0; y < LADO; y++)
        for (int x = 0; x < LADO; x++) {
            const uint8_t *c = px + 4 * (y * LADO + x);
            if (c[1] > 127) continue; /* blanco */
            const bool suyo = x >= 10 && x <= 40 && y >= LADO - 41 && y <= LADO - 11;
            dentro += suyo;
            fuera += !suyo;
        }
    if (dentro != 31 * 31 || fuera) {
        printf("borde de %s (%s): %d píxeles de 961, y %d fuera\n", que, sombreado, dentro, fuera);
        fallos++;
    }
    bp_close(doc);
    pdf_liberar(&p);
}

static void bordes(void) {
    static const char *const giro[] = {"%g 0 0 %g", "0 %g -%g 0", "-%g 0 0 -%g"};
    static const double escala[] = {1.0, 3.0, 7.0, 0.3, 110.123, 1.0 / 7.0, 13.77};
    static const char *const origen[] = {"5.3 7.1", "803.3 -457.1", "-90000.7 12345.6"};
    for (size_t g = 0; g < sizeof giro / sizeof *giro; g++)
        for (size_t k = 0; k < sizeof escala / sizeof *escala; k++)
            for (int f = 0; f < 9; f++) {
                char m[80], t[200];
                snprintf(m, sizeof m, giro[g], escala[k], escala[k]);
                snprintf(t, sizeof t, "/Domain [-1e6 1e6 -1e6 1e6] /Matrix [%s %s] /BBox [10.5 10.5 40.5 40.5]", m, origen[f / 3]);
                borde("/BBox", t, f % 3);
            }
    /* 30 puntos partidos en n: el dominio es [0 n] y la matriz, 30 / n, que cabe en un doble */
    static const char *const dominio[] = {
        "/Domain [0 1 0 1] /Matrix [30 0 0 30 10.5 10.5]",      "/Domain [0 1 0 1] /Matrix [0 30 -30 0 40.5 10.5]",
        "/Domain [0 1 0 1] /Matrix [-30 0 0 -30 40.5 40.5]",    "/Domain [0 5 0 5] /Matrix [6 0 0 6 10.5 10.5]",
        "/Domain [-10 0 0 10] /Matrix [3 0 0 3 40.5 10.5]",     "/Domain [1 4 -2 1] /Matrix [10 0 0 10 0.5 30.5]",
        "/Domain [3.5 13.5 3.5 13.5] /Matrix [3 0 0 3 0 0]",    "/Domain [1.5 5.7857142857142857 0 30] /Matrix [7 0 0 1 0 10.5]",
    };
    for (size_t k = 0; k < sizeof dominio / sizeof *dominio; k++)
        for (int color = 0; color < 3; color++) borde("/Domain", dominio[k], color);
}

int main(void) {
    bordes();
    const char *tres = "dup 17 mod 17 div exch dup 5 mod 5 div exch 40 mod 40 div";
    const char *tinta = "[/Separation /T /DeviceRGB << /FunctionType 2 /Domain [0 1] /C0 [1 1 1] /C1 [0 0.3 0.9] /N 1 >>]";
    const char *cm = "0.9371 0.0113 -0.0217 0.9533 3.137 5.713 cm /S sh";
    const char *patron = "/Pattern cs /P scn 11.3 9.1 270.7 281.9 re f";
    pagina(301, "/S sh", "110.123 0 0 110.123 160.7 151.3", "/DeviceRGB", "0 1 0 1 0 1", tres);
    pagina(503, "/S sh", "0 -97.77 97.77 0 151.9 149.1", "/DeviceRGB", "0 1 0 1 0 1", tres);
    pagina(290, "/S sh", "-101.7 0 0 101.7 143.21 151.3", tinta, "0 1", "17 mod 17 div");
    pagina(400, cm, "80.1 33.3 -33.3 80.1 160.7 151.3", "/DeviceRGB", "0 1 0 1 0 1", tres);
    pagina(333, cm, "110.123 0 0 110.123 160.7 151.3", tinta, "0 1", "17 mod 17 div");
    pagina(401, patron, "110.123 0 0 110.123 160.7 151.3", "/DeviceRGB", "0 1 0 1 0 1", tres);
    pagina(277, patron, "80.1 33.3 -33.3 80.1 160.7 151.3", tinta, "0 1", "17 mod 17 div");
    return resultado("sombreado_bordes");
}
