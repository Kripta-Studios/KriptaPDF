/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes reducidas en el lienzo diferido (Kripta Studios). Con 1 hilo cada imagen se pinta entera al llegar; con más
 * va a la lista y cada franja pinta sus filas. Tiene que salir lo mismo, byte a byte: en gris, RGB, CMYK e indexada, con /Decode,
 * con máscara de la misma medida, más fina, más gruesa o de plantilla, con un número de muestras por píxel que cambia, al derecho y
 * reflejadas, giradas un cuarto de vuelta a un lado y a otro, translúcidas, con un modo de fusión, cortadas por el borde de la página o
 * por recortes, debajo y encima de otras cosas. */
#include "prueba.h"

enum { PAGINAS = 40, DERECHAS = 24, ANCHO = 800, ALTO = 620, CLASES = 11, MASCARAS = 4, PASOS = 9 };

static uint32_t semilla = 20261226u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static double entre(double a, double b) { return a + (b - a) * azar(100001) / 100000.0; }

static const struct { int w, h, comps; const char *resto; } clases[CLASES] = {
    {700, 900, 1, "/ColorSpace /DeviceGray"},
    {640, 480, 3, "/ColorSpace /DeviceRGB"},
    {333, 257, 4, "/ColorSpace /DeviceCMYK"},
    {500, 700, 1, "/ColorSpace [/Indexed /DeviceRGB 3 <FF2000 00A0FF 104010 F0F0F0>]"},
    {400, 401, 3, "/ColorSpace /DeviceRGB /Decode [1 0 0.2 0.9 0 1]"},
    {401, 300, 1, "/ColorSpace /DeviceGray /Decode [0.9 0.1]"},
    {1600, 130, 3, "/ColorSpace /DeviceRGB"},
    /* con máscara: de estas, la k usa la máscara k - (CLASES - MASCARAS) */
    {420, 310, 3, "/ColorSpace /DeviceRGB /SMask"},
    {300, 300, 1, "/ColorSpace /DeviceGray /SMask"},
    {600, 500, 3, "/ColorSpace /DeviceRGB /SMask"},
    {500, 700, 1, "/ColorSpace [/Indexed /DeviceRGB 3 <FF2000 00A0FF 104010 F0F0F0>] /Mask"},
};
static const struct { int w, h, bits; } mascaras[MASCARAS] = {{420, 310, 8}, {750, 620, 8}, {80, 90, 8}, {500, 700, 1}};

static void mascara(pdf *p, int k) {
    const int w = mascaras[k].w, h = mascaras[k].h;
    const size_t n = ((size_t)w * (size_t)mascaras[k].bits + 7u) / 8u * (size_t)h;
    uint8_t *m = (uint8_t *)malloc(n);
    if (!m) exit(2);
    for (size_t i = 0; i < n; i++) m[i] = i / 900u % 3u == 0 ? 0 : i / 900u % 3u == 1 ? 255 : (uint8_t)(i * 37u);
    pdf_flujo(p, m, n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent %d %s", w, h, mascaras[k].bits,
              mascaras[k].bits == 1 ? "/ImageMask true" : "/ColorSpace /DeviceGray");
    free(m);
}

static void imagen(pdf *p, int k, int primera) {
    const size_t n = (size_t)clases[k].w * (size_t)clases[k].h * (size_t)clases[k].comps;
    uint8_t *m = (uint8_t *)malloc(n);
    if (!m) exit(2);
    char de[24] = "";
    if (k >= CLASES - MASCARAS) snprintf(de, sizeof(de), " %d 0 R", primera + k - (CLASES - MASCARAS));
    uint32_t r = 12345u + (uint32_t)k;
    for (size_t i = 0; i < n; i++) {
        r = r * 1664525u + 1013904223u;
        m[i] = k == 3 || k == CLASES - 1 ? (uint8_t)((i / 37u) & 3u) : (uint8_t)((r >> 24) / 2u + (i / 11u) % 128u);
    }
    pdf_flujo(p, m, n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 %s%s", clases[k].w, clases[k].h, clases[k].resto, de);
    free(m);
}

static void pagina(char *c, size_t cap, int k) {
    size_t n = 0;
#define PONER(...) n += (size_t)snprintf(c + n, n < cap ? cap - n : 0, __VA_ARGS__)
    PONER(".9 .95 .8 rg 0 0 %d %d re f\n", ANCHO, k % 3 == 0 ? ALTO / 2 : ALTO);
    for (int i = 0; i < PASOS; i++) {
        const int cual = (int)azar(CLASES);
        const double por = entre(1.0, azar(4) ? 4.0 : 15.0), w = clases[cual].w / por, h = clases[cual].h / por * entre(0.93, 1.0);
        const double x = entre(-0.4 * w, ANCHO - 0.5 * w), y = entre(-0.4 * h, ALTO - 0.5 * h);
        const int al_reves = (int)azar(4);
        PONER("q\n");
        if (azar(3) == 0) PONER("/%c gs\n", "ABC"[azar(3)]);
        for (int r = (int)azar(3); r > 0; r--)
            PONER("%.3f %.3f %.3f %.3f re W n\n", x + entre(-20, 0.6 * w), y + entre(-20, 0.6 * h), entre(1, w), entre(1, h));
        if (k >= DERECHAS) /* girada un cuarto de vuelta: el ancho de la imagen va a lo alto */
            PONER("q 0 %.4f %.4f 0 %.4f %.4f cm /I%d Do Q\n", al_reves & 1 ? -h : h, al_reves & 2 ? -w : w, al_reves & 2 ? x + w : x,
                  al_reves & 1 ? y + h : y, cual);
        else
            PONER("q %.4f 0 0 %.4f %.4f %.4f cm /I%d Do Q\n", al_reves & 1 ? -w : w, al_reves & 2 ? -h : h, al_reves & 1 ? x + w : x,
                  al_reves & 2 ? y + h : y, cual);
        PONER("%.2f .3 .6 rg %.3f %.3f %.3f %.3f re f 1.5 w %.2f %.2f m %.2f %.2f l S Q\n", entre(0, 1), x, y, entre(1, 60), entre(1, 60), x, y,
              x + w, y + h);
    }
    COMPROBAR(n < cap, "página %d: %zu bytes no caben", k + 1, n);
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    const int im = 3 + 2 * PAGINAS;
    char recursos[200];
    size_t n = 0;
    for (int k = 0; k < CLASES; k++) n += (size_t)snprintf(recursos + n, sizeof(recursos) - n, "/I%d %d 0 R ", k, im + k);
    for (int k = 0; k < PAGINAS; k++) {
        static char c[16384];
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << %s>> "
                       "/ExtGState << /A << /ca .4 >> /B << /ca .99 >> /C << %s >> >> >> >>",
                   ANCHO, ALTO, 4 + 2 * k, recursos, k % 4 == 1 ? "/BM /Multiply" : "/ca .7");
        pagina(c, sizeof(c), k);
        pdf_contenido(&p, c);
    }
    for (int k = 0; k < CLASES; k++) imagen(&p, k, im + CLASES);
    for (int k = 0; k < MASCARAS; k++) mascara(&p, k);
    pdf_acabar(&p);
    static uint8_t una[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    for (int k = 0; k < PAGINAS; k++) {
        static const int hilos[] = {1, 2, 4, 8};
        for (size_t h = 0; h < sizeof(hilos) / sizeof(hilos[0]); h++) {
            bp_doc *d = pdf_abrir(&p);
            dibujar(d, k, ANCHO, ALTO, hilos[h], h ? otra : una);
            bp_close(d);
            int mal = 0, donde = 0;
            for (int i = 0; h && i < ANCHO * ALTO; i++)
                if (memcmp(una + 4 * i, otra + 4 * i, 4) != 0 && mal++ == 0) donde = i;
            COMPROBAR(mal == 0, "página %d: con %d hilos, %d píxeles distintos; el primero, (%d, %d)", k + 1, hilos[h], mal, donde % ANCHO, donde / ANCHO);
        }
    }
    pdf_liberar(&p);
    return resultado("imagen_lista");
}
