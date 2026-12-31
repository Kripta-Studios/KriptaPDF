/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las imágenes de 1 bit reducidas en el lienzo diferido (Kripta Studios; bp_bits_plan_filas). Con 1 hilo cada una se pinta
 * entera al llegar; con más, va a la lista con sus sumas y cada franja pinta sus filas. Tiene que salir lo mismo, byte a byte: en
 * gris, con /Decode, con paletas (también una cuyas sumas no son exactas, que se pinta muestra a muestra), con el flujo cortado, con
 * muchas o pocas muestras por píxel, al derecho y reflejadas, giradas, translúcidas, fundidas, cortadas por la página o por recortes, y
 * debajo y encima de otras cosas. Y la lista no se vacía al llegar una: la superficie de la página, de 16 bytes por píxel, no se
 * llega a escribir. */
#include "prueba.h"

#if !defined(_WIN32)
#include <sys/resource.h>
#endif

enum { PAGINAS = 30, ANCHO = 800, ALTO = 620, CLASES = 7, PASOS = 6, GRANDE = 2600 };

static uint32_t semilla = 20261227u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static double entre(double a, double b) { return a + (b - a) * azar(100001) / 100000.0; }

static const struct { int w, h, tanto; const char *resto; } clases[CLASES] = {
    {1700, 2200, 100, "/ColorSpace /DeviceGray"},
    {2479, 3508, 100, "/ColorSpace /DeviceGray /Decode [1 0]"},
    {1203, 901, 100, "/ColorSpace [/Indexed /DeviceRGB 1 <000000FF0033>]"},
    {1500, 1100, 100, "/ColorSpace [/Indexed /DeviceRGB 1 <123456E9D8C7>]"}, /* sumas que dependen del orden */
    {1600, 1300, 55, "/ColorSpace /DeviceGray"},
    {9001, 700, 100, "/ColorSpace /DeviceGray"},
    {6000, 6000, 100, "/ColorSpace /DeviceGray"},
};

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define CON_SANEADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define CON_SANEADOR 1
#endif
#endif

/* 0 con un saneador, que pone su propia memoria: ahí no se mira. */
static double pico_mib(void) {
#if defined(_WIN32) || defined(CON_SANEADOR)
    return 0.0;
#else
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#if defined(__APPLE__)
    return (double)r.ru_maxrss / 1048576.0;
#else
    return (double)r.ru_maxrss / 1024.0;
#endif
#endif
}

static void imagen(pdf *p, int k) {
    const size_t fila = ((size_t)clases[k].w + 7u) / 8u, n = fila * (size_t)clases[k].h;
    uint8_t *m = (uint8_t *)malloc(n);
    if (!m) exit(2);
    for (size_t i = 0; i < n; i++) { /* papel, letras y trama */
        const size_t y = i / fila, x = i % fila, zona = (y / 160u + x / 30u) % 3u;
        m[i] = zona == 0 ? 0xFF : zona == 1 ? (uint8_t)((x * 73u + y / 9u * 179u) * 2654435761u >> 24) : y & 1u ? 0xAA : 0x55;
    }
    pdf_flujo(p, m, n / 100u * (size_t)clases[k].tanto, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 1 %s", clases[k].w,
              clases[k].h, clases[k].resto);
    free(m);
}

static void pagina(texto *t, int k) {
    if (k == 0) { /* la de la memoria */
        poner(t, "%d 0 0 %d 0 0 cm /I%d Do", ANCHO, ALTO, CLASES - 1);
        return;
    }
    poner(t, ".9 .95 .8 rg 0 0 %d %d re f\n", ANCHO, k % 3 == 0 ? ALTO / 2 : ALTO);
    for (int i = 0; i < PASOS; i++) {
        const int cual = (int)azar(CLASES), gira = (int)azar(9), al_reves = (int)azar(4);
        const double por = entre(1.6, azar(4) ? 6.0 : 20.0), w = clases[cual].w / por, h = clases[cual].h / por * entre(0.9, 1.0);
        const double x = entre(-0.4 * w, ANCHO - 0.5 * w), y = entre(-0.4 * h, ALTO - 0.5 * h);
        poner(t, "q\n");
        if (azar(3) == 0) poner(t, "/%c gs\n", "ABC"[azar(3)]);
        for (int r = (int)azar(3); r > 0; r--)
            poner(t, "%.3f %.3f %.3f %.3f re W n\n", x + entre(-20, 0.6 * w), y + entre(-20, 0.6 * h), entre(1, w), entre(1, h));
        if (gira == 0) poner(t, "q 0 %.4f %.4f 0 %.4f %.4f cm /I%d Do Q\n", h, w, x, y, cual);
        else if (gira == 1) poner(t, "q %.4f 9 -7 %.4f %.4f %.4f cm /I%d Do Q\n", w, h, x, y, cual);
        else
            poner(t, "q %.4f 0 0 %.4f %.4f %.4f cm /I%d Do Q\n", al_reves & 1 ? -w : w, al_reves & 2 ? -h : h, al_reves & 1 ? x + w : x,
                  al_reves & 2 ? y + h : y, cual);
        poner(t, "%.2f .3 .6 rg %.3f %.3f %.3f %.3f re f 1.5 w %.2f %.2f m %.2f %.2f l S Q\n", entre(0, 1), x, y, entre(1, 60), entre(1, 60), x, y,
              x + w, y + h);
    }
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    texto r = {0};
    for (int k = 0; k < CLASES; k++) poner(&r, "/I%d %d 0 R ", k, 3 + 2 * PAGINAS + k);
    for (int k = 0; k < PAGINAS; k++) {
        texto t = {0};
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject << %.*s>> "
                       "/ExtGState << /A << /ca .4 >> /B << /ca .99 >> /C << %s >> >> >> >>",
                   ANCHO, ALTO, 4 + 2 * k, (int)r.n, (const char *)r.b, k % 4 == 1 ? "/BM /Multiply" : "/ca .7");
        pagina(&t, k);
        pdf_flujo(&p, t.b, t.n, "%s", "");
        free(t.b);
    }
    free(r.b);
    for (int k = 0; k < CLASES; k++) imagen(&p, k);
    pdf_acabar(&p);

    const int alto = GRANDE * ALTO / ANCHO; /* lo primero, que el pico es el de todo el proceso */
    uint8_t *g = (uint8_t *)malloc((size_t)GRANDE * (size_t)alto * 4u);
    if (!g) exit(2);
    memset(g, 255, (size_t)GRANDE * (size_t)alto * 4u);
    const double antes = pico_mib();
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, GRANDE, alto, 4, g);
    bp_close(d);
    const double mas = pico_mib() - antes;
    COMPROBAR(mas < 50.0, "la imagen de 1 bit pide %.0f MiB", mas);
    free(g);

    static uint8_t una[ANCHO * ALTO * 4], otra[ANCHO * ALTO * 4];
    for (int k = 0; k < PAGINAS; k++) {
        static const int hilos[] = {1, 2, 4, 8};
        for (size_t h = 0; h < sizeof(hilos) / sizeof(hilos[0]); h++) {
            d = pdf_abrir(&p);
            dibujar(d, k, ANCHO, ALTO, hilos[h], h ? otra : una);
            bp_close(d);
            int mal = 0, donde = 0;
            for (int i = 0; h && i < ANCHO * ALTO; i++)
                if (memcmp(una + 4 * i, otra + 4 * i, 4) != 0 && mal++ == 0) donde = i;
            COMPROBAR(mal == 0, "página %d: con %d hilos, %d píxeles distintos; el primero, (%d, %d)", k + 1, hilos[h], mal, donde % ANCHO, donde / ANCHO);
        }
    }
    pdf_liberar(&p);
    return resultado("imagen_bits_lista");
}
