/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes de 1 bit, de paleta y las plantillas en el lienzo diferido (Kripta Studios). Ampliadas o algo reducidas, cada
 * píxel lleva la media de las muestras que pisa (bp_nitida_por_area, bp_stream.c). Con 1 hilo cada imagen se pinta entera al llegar;
 * con más va a la lista y cada franja pinta sus filas. Tiene que salir lo mismo, byte a byte, la página y sus ventanas: con
 * /Decode, con máscara de la misma medida, más fina, más gruesa o de plantilla, con clave de color, al derecho y reflejadas,
 * translúcidas, con un modo de fusión, cortadas por el borde de la página o por recortes, debajo y encima de otras cosas. Giradas e
 * inclinadas, con y sin máscara, las de 1 y 8 bits, que miran antes si todo lo que pisa el píxel es igual, salen como la de 4. Las de 1,
 * apenas inclinadas, por tramos de píxeles que solo pisan muestras iguales, también ampliadas. */
#include "prueba.h"

enum { PAGINAS = 24, ANCHO = 800, ALTO = 620, CLASES = 16, IMAGENES = 11, PASOS = 8, VENTANAS = 3 };

static uint32_t semilla = 1261226u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static double entre(double a, double b) { return a + (b - a) * azar(100001) / 100000.0; }

#define PALETA2 "/ColorSpace [/Indexed /DeviceRGB 1 <FFF0E0 102040>]"
#define PALETA4 "/ColorSpace [/Indexed /DeviceRGB 3 <FF2000 00A0FF 104010 F0F0F0>]"
/* de las que llevan /SMask o /Mask, su máscara es la clase que se dice; desde IMAGENES, solo son máscaras */
static const struct { int w, h, bits, mascara; const char *resto; } clases[CLASES] = {
    {500, 700, 1, -1, "/ImageMask true"},
    {811, 640, 1, -1, "/ImageMask true /Decode [1 0]"},
    {640, 480, 1, -1, PALETA2},
    {1200, 90, 1, -1, PALETA2 " /Decode [1 0]"},
    {333, 257, 2, -1, PALETA4},
    {90, 70, 8, -1, PALETA4},
    {400, 401, 8, 11, PALETA4 " /SMask"},
    {300, 300, 2, 12, PALETA4 " /SMask"},
    {400, 401, 8, 13, PALETA4 " /Mask"},
    {480, 360, 1, 14, PALETA2 " /Mask"},
    {500, 420, 2, 15, PALETA4 " /Mask"},
    {400, 401, 8, -1, "/ColorSpace /DeviceGray"},
    {750, 620, 8, -1, "/ColorSpace /DeviceGray"},
    {400, 401, 1, -1, "/ImageMask true"},
    {1200, 900, 1, -1, "/ImageMask true"},
    {170, 140, 1, -1, "/ImageMask true"},
};

static void imagen(pdf *p, int k, int primera) {
    const int w = clases[k].w, h = clases[k].h, bits = clases[k].bits;
    const size_t fila = ((size_t)w * (size_t)bits + 7u) / 8u, n = fila * (size_t)h;
    uint8_t *m = (uint8_t *)calloc(n, 1);
    if (!m) exit(2);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) { /* rayas de una muestra, bloques y puntos sueltos */
            const uint32_t v = (uint32_t)((x % 17 == 0) + (y % 23 == 0) * 2 + ((x / 40 + y / 30) % 3 == 0 ? (x * 7 + y * 13) % 11 < 4 : 0));
            const uint32_t s = k == 11 || k == 12 ? (y / 50 % 3 == 0 ? 255u : y / 50 % 3 == 1 ? 0u : (uint32_t)(x * 3 + y) & 255u) : v & (bits == 1 ? 1u : 3u);
            m[(size_t)y * fila + (size_t)x * (size_t)bits / 8u] |= (uint8_t)(s << (8 - bits - x * bits % 8));
        }
    char de[24] = "";
    if (clases[k].mascara >= 0) snprintf(de, sizeof(de), " %d 0 R", primera + clases[k].mascara);
    pdf_flujo(p, m, n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent %d %s%s%s", w, h, bits, clases[k].resto, de,
              k == 4 ? " /Mask [1 1]" : "");
    free(m);
}

static void pagina(texto *t, int k) {
    poner(t, ".9 .95 .8 rg 0 0 %d %d re f\n", ANCHO, k % 3 == 0 ? ALTO / 2 : ALTO);
    for (int i = 0; i < PASOS; i++) {
        const int cual = (int)azar(IMAGENES);
        const double por = azar(3) ? entre(0.68, 1.6) : entre(1.6, 7.0); /* píxeles por muestra */
        const double w = clases[cual].w * por, h = clases[cual].h * por * entre(0.98, 1.0);
        const double x = entre(-0.7 * w, ANCHO - 0.3 * w), y = entre(-0.7 * h, ALTO - 0.3 * h);
        const int al_reves = (int)azar(4);
        poner(t, "q\n");
        if (azar(3) == 0) poner(t, "/%c gs\n", "ABC"[azar(3)]);
        for (int r = (int)azar(3); r > 0; r--)
            poner(t, "%.3f %.3f %.3f %.3f re W n\n", x + entre(-20, 0.6 * w), y + entre(-20, 0.6 * h), entre(1, w), entre(1, h));
        poner(t, "%.2f .3 .6 rg q %.4f 0 0 %.4f %.4f %.4f cm /I%d Do Q\n", entre(0, 1), al_reves & 1 ? -w : w, al_reves & 2 ? -h : h,
              al_reves & 1 ? x + w : x, al_reves & 2 ? y + h : y, cual);
        poner(t, "%.3f %.3f %.3f %.3f re f 1.5 w %.2f %.2f m %.2f %.2f l S Q\n", x, y, entre(1, 60), entre(1, 60), x, y, x + w, y + h);
    }
}

enum { GL = 500, GW = 301, GH = 223, FORMAS = 9, TIPOS = 4 };
static int trozo(int x, int y) { return ((x / 23 + y / 17) % 3 == 0) ^ (x % 37 == 5) ^ (y % 41 < 2 && x > 90); }
static int velo(int x, int y) { return (x / 31 + y / 29) % 3 * 127 + (x % 43 == 7); }

static void giradas(void) {
    static const int bits[3] = {4, 1, 8};
    static const char *const en[FORMAS] = {"0 420.3 -311.7 0 391.2 21.4 cm", "0 -420.3 311.7 0 61.3 455.9 cm", "-330.9 0 0 -245.1 401.7 377.3 cm",
                                           "409.4 23.7 -17.6 303.2 31.3 27.7 cm", "211.3 209.9 -155.5 156.6 221.7 31.1 cm",
                                           "245.3 1.1 -.8 182.1 33.3 41.7 cm", "231.9 -2.3 1.7 171.3 -40.4 390.6 cm",
                                           "905.3 -3.9 2.8 668.7 -130.2 -88.4 cm", "3011.7 9.4 -7.1 2213.9 -1204.6 -903.3 cm"};
    static uint8_t una[GL * GL * 4], otra[GL * GL * 4], d[GW * GH];
    pdf p = {0};
    pdf_arbol(&p, 3 * FORMAS * TIPOS, 4, 3);
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) d[y * GW + x] = (uint8_t)velo(x, y);
    pdf_flujo(&p, d, sizeof(d), "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceGray", GW, GH);
    for (int k = 0; k < 3 * FORMAS * TIPOS; k++) {
        const int b = bits[k % 3], tipo = k / 3 % TIPOS; /* sola, con máscara, translúcida, y las dos cosas */
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << /I %d 0 R >>"
                       " /ExtGState << /G << /ca .6 >> >> >> >>", GL, GL, 5 + 3 * k, 6 + 3 * k);
        char t[200];
        const int n = snprintf(t, sizeof(t), ".7 .9 .8 rg 0 0 %d 300 re f %s %s /I Do", GL, tipo & 2 ? "/G gs" : "", en[k / 3 / TIPOS]);
        pdf_flujo(&p, t, (size_t)n, "%s", "");
        const size_t fila = ((size_t)GW * (size_t)b + 7u) / 8u;
        memset(d, 0, sizeof(d));
        for (int y = 0; y < GH; y++)
            for (int x = 0; x < GW; x++) d[(size_t)y * fila + (size_t)x * (size_t)b / 8u] |= (uint8_t)(trozo(x, y) << (8 - b - x * b % 8));
        pdf_flujo(&p, d, fila * GH, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent %d " PALETA2 "%s", GW, GH, b,
                  tipo & 1 ? " /SMask 3 0 R" : "");
    }
    pdf_acabar(&p);
    bp_doc *doc = pdf_abrir(&p);
    for (int k = 0; k < 3 * FORMAS * TIPOS; k++) {
        dibujar(doc, k, GL, GL, k % 2 ? 4 : 1, k % 3 ? otra : una);
        COMPROBAR(k % 3 == 0 || memcmp(una, otra, sizeof(una)) == 0, "forma %d, tipo %d: la de %d bits no sale como la de 4", k / 3 / TIPOS,
                  k / 3 % TIPOS, bits[k % 3]);
    }
    bp_close(doc);
    pdf_liberar(&p);
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    const int im = 3 + 2 * PAGINAS;
    texto r = {0};
    for (int k = 0; k < CLASES; k++) poner(&r, "/I%d %d 0 R ", k, im + k);
    for (int k = 0; k < PAGINAS; k++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << %s>> "
                       "/ExtGState << /A << /ca .4 >> /B << /ca .99 >> /C << %s >> >> >> >>",
                   ANCHO, ALTO, 4 + 2 * k, r.b, k % 4 == 1 ? "/BM /Multiply" : "/ca .7");
        texto t = {0};
        pagina(&t, k);
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    free(r.b);
    for (int k = 0; k < CLASES; k++) imagen(&p, k, im);
    pdf_acabar(&p);
    static uint8_t una[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    static const int hilos[] = {1, 2, 4, 8};
    for (int k = 0; k < PAGINAS; k++) {
        for (int h = 0; h < 4; h++) {
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, k, ANCHO, ALTO, hilos[h], h ? otra : una);
            int mal = 0, donde = 0;
            for (int i = 0; h && i < ANCHO * ALTO; i++)
                if (memcmp(una + 4 * i, otra + 4 * i, 4) != 0 && mal++ == 0) donde = i;
            COMPROBAR(mal == 0, "página %d: con %d hilos, %d píxeles distintos; el primero, (%d, %d)", k + 1, hilos[h], mal, donde % ANCHO, donde / ANCHO);
            for (int v = 0; v < VENTANAS; v++) { /* de columnas y filas enteras, contra la página con un hilo */
                const int x = v * 97, y = 40 + v * 151, w = ANCHO - x - 50 * v, alto = 211;
                bp_render_opts o = {0};
                o.num_threads = hilos[h];
                o.use_viewport = 1;
                o.vx0 = (double)x / ANCHO;
                o.vx1 = (double)(x + w) / ANCHO;
                o.vy0 = (double)y / ALTO;
                o.vy1 = (double)(y + alto) / ALTO;
                COMPROBAR(bp_render_page(d, k, w, alto, &o, otra) == 0, "página %d: no dibuja la ventana %d", k + 1, v);
                mal = 0;
                for (int j = 0; j < alto; j++)
                    mal += memcmp(otra + (size_t)j * (size_t)w * 4u, una + ((size_t)(y + j) * ANCHO + (size_t)x) * 4u, (size_t)w * 4u) != 0;
                COMPROBAR(mal == 0, "página %d, ventana %d, %d hilos: %d filas distintas de las de la página", k + 1, v, hilos[h], mal);
            }
            bp_close(d);
        }
    }
    pdf_liberar(&p);
    giradas();
    return resultado("imagen_area");
}
