/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes y trazos dentro de formularios del tamaño de la página, e imágenes giradas un cuarto de vuelta (Kripta Studios;
 * bp_ld_meter_imagen, bp_ld_meter_linea). Van a la lista del lienzo, también a la de un lienzo hijo, y cada franja pinta sus filas.
 * Páginas al azar: formularios desplazados cualquier número de filas, girados, con su /BBox cortando, en grupo o no, unos dentro de
 * otros, con recortes dentro, y con cosas que la lista no admite en medio, que la vacían a mitad. Con 1 hilo no hay lista y cada cosa
 * se pinta al llegar: con más tiene que salir lo mismo, byte a byte. También las ventanas, contra la misma ventana con 1 hilo.
 * Y una página hostil: formularios anidados que se repiten, llenos de imágenes grandes y distintas y de guiones. Lo que guarda la lista
 * tiene tope (BP_LD_COPIAS_MAX), así que con varios hilos no puede gastar mucha más memoria que con 1. */
#include "prueba.h"
#include <sys/resource.h>

enum { PAGINAS = 32, FORMAS = 9, CLASES = 8, ANCHO = 640, ALTO = 600, PX = 1120, PY = 1050 };

static uint32_t semilla = 261220266u;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (semilla >> 8) % n;
}
static double entre(double a, double b) { return a + (b - a) * azar(100000) / 100000.0; }

static const struct { int w, h, comps; const char *resto; } clases[CLASES] = {
    {300, 200, 3, "/ColorSpace /DeviceRGB"}, /* unas veces ampliada y otras reducida */
    {1500, 900, 1, "/ColorSpace /DeviceGray"},
    {90, 120, 1, "/ColorSpace [/Indexed /DeviceRGB 3 <FF2000 00A0FF 104010 F0F0F0>]"},
    {333, 257, 4, "/ColorSpace /DeviceCMYK"},
    {640, 480, 3, "/ColorSpace /DeviceRGB /Decode [1 0 0.2 0.9 0 1]"},
    {40, 30, 3, "/ColorSpace /DeviceRGB /Interpolate true"},
    {280, 210, 3, "/ColorSpace /DeviceRGB /SMask"},
    {400, 400, 1, "/ColorSpace /DeviceGray /Mask [250 255]"},
};

static void imagen(pdf *p, int k, int mascara) {
    const size_t n = (size_t)clases[k].w * (size_t)clases[k].h * (size_t)clases[k].comps;
    uint8_t *m = (uint8_t *)malloc(n);
    if (!m) exit(2);
    char de[24] = "";
    if (k == 6) snprintf(de, sizeof(de), " %d 0 R", mascara);
    uint32_t r = 777u + (uint32_t)k;
    for (size_t i = 0; i < n; i++) {
        r = r * 1664525u + 1013904223u;
        m[i] = k == 2 ? (uint8_t)((i / 7u) & 3u) : k == 7 && i / 1300u % 3u == 0 ? 255 : (uint8_t)((r >> 24) / 2u + (i / 11u) % 128u);
    }
    pdf_flujo(p, m, n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 %s%s", clases[k].w, clases[k].h, clases[k].resto, de);
    free(m);
}

static void cosa(texto *t, int formas) {
    poner(t, "%.2f %.2f %.2f rg %.2f %.2f %.2f RG\n", entre(0, 1), entre(0, 1), entre(0, 1), entre(0, 1), entre(0, 1), entre(0, 1));
    const double x = entre(-60, 500), y = entre(-60, 500), a = entre(20, 420), b = entre(20, 420);
    switch (azar(formas ? 13 : 12)) {
    case 0: case 1: case 2: poner(t, "q %.3f 0 0 %.3f %.3f %.3f cm /I%d Do Q\n", azar(5) ? a : -a, azar(5) ? b : -b, x, y, (int)azar(CLASES)); break;
    case 3: case 4: poner(t, "q 0 %.3f %.3f 0 %.3f %.3f cm /I%d Do Q\n", azar(2) ? a : -a, azar(2) ? b : -b, x + 100, y + 100, (int)azar(CLASES)); break;
    case 5: poner(t, "q %.3f %.3f %.3f %.3f %.3f %.3f cm /I%d Do Q\n", a, entre(-40, 40), entre(-40, 40), b, x, y, (int)azar(CLASES)); break; /* no entra */
    case 6: poner(t, "[%s] %d d %d J %.2f w %.2f %.2f m %.2f %.2f %.2f %.2f %.2f %.2f c S [] 0 d\n", azar(2) ? "7 3 1 4" : "", (int)azar(5), (int)azar(3), entre(0, 9), x, y,
                  entre(0, 600), entre(0, 560), entre(0, 600), entre(0, 560), entre(0, 600), entre(0, 560)); break;
    case 7: poner(t, "%d j %.2f w %.2f %.2f m %.2f %.2f l %.2f %.2f l h %s\n", (int)azar(3), entre(0, 6), x, y, entre(0, 600), entre(0, 560), entre(0, 600), entre(0, 560),
                  azar(2) ? "B*" : "S"); break;
    case 8: poner(t, "%.2f %.2f %.2f %.2f re f\n", x, y, a, b); break;
    case 9: poner(t, "BT /T %d Tf %.2f %.2f Td (Grupo %d) Tj ET\n", 7 + (int)azar(60), x, y, (int)azar(1000)); break;
    case 10: poner(t, "/G%d gs\n", (int)azar(4)); break;
    case 11: poner(t, "q %.2f %.2f %.2f %.2f re W n /S sh Q\n", x, y, a, b); break;
    default: poner(t, "/F%d Do\n", (int)azar((uint32_t)formas)); break;
    }
}

/* La memoria más alta del proceso hasta ahora, en MiB. */
static double pico(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#ifdef __APPLE__
    return (double)r.ru_maxrss / 1048576.0;
#else
    return (double)r.ru_maxrss / 1024.0;
#endif
}

/* Cuatro niveles; cada uno pinta sus imágenes y sus guiones y dos veces el siguiente. La página, con 1 hilo y luego con 8. */
static void hostil(void) {
    enum { NIVELES = 4, FOTOS = 24, LADO = 1100, GW = 900, GH = 1000 };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    texto r = {0};
    poner(&r, "/ExtGState << /A << /ca .7 /CA .7 >> >> /XObject <<");
    for (int i = 0; i < NIVELES * FOTOS; i++) poner(&r, " /I%d %d 0 R", i, 5 + i);
    for (int i = 0; i < NIVELES; i++) poner(&r, " /N%d %d 0 R", i, 5 + NIVELES * FOTOS + i);
    poner(&r, " >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents 4 0 R /Resources << %s >> >>", r.b);
    pdf_contenido(&p, "/A gs /N0 Do");
    uint8_t *m = (uint8_t *)malloc((size_t)GW * GH * 3u);
    if (!m) exit(2);
    for (int i = 0; i < NIVELES * FOTOS; i++) {
        for (size_t k = 0; k < (size_t)GW * GH * 3u; k++) m[k] = (uint8_t)(k / 97u * 5u + k % 3u * 60u + (size_t)i * 11u);
        pdf_flujo(&p, m, (size_t)GW * GH * 3u, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /ColorSpace /DeviceRGB", GW, GH);
    }
    free(m);
    for (int i = 0; i < NIVELES; i++) {
        texto t = {0};
        for (int k = 0; k < FOTOS; k++)
            poner(&t, "q %d 0 0 %d %d %d cm /I%d Do Q [%d 2] 0 d 3 w %d 5 m %d 590 l S\n", 150 + 9 * k, 420 - 7 * k, 11 * k, 7 * k, i * FOTOS + k, 1 + k % 5,
                  20 * k, 600 - 23 * k);
        if (i + 1 < NIVELES) poner(&t, "/N%d Do 1 0 0 1 9 -7 cm /N%d Do", i + 1, i + 1);
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 600 600] /Group << /S /Transparency >> /Resources << %s >>", r.b);
        free(t.b);
    }
    free(r.b);
    pdf_acabar(&p);
    static uint8_t uno[LADO * LADO * 4], ocho[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, uno);
    bp_close(d);
    const double antes = pico();
    d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 8, ocho);
    bp_close(d);
    const double mas = pico() - antes; /* con TSan, su propia memoria cuenta como del proceso */
    COMPROBAR(memcmp(uno, ocho, sizeof(uno)) == 0, "hostil: con 8 hilos no sale como con 1");
    COMPROBAR(SEGUN_SANEADOR(0, 0, 1) || mas <= 400.0, "hostil: con 8 hilos gasta %.0f MiB más que con 1", mas);
    pdf_liberar(&p);
}

/* Tres trozos de la página, con 1 y con 4 hilos: los mismos bytes. */
static void ventanas(bp_doc *d, int pagina, int w, int h, uint8_t *a, uint8_t *b) {
    const int alto = h / 3 - 5; /* empiezan en filas que no son múltiplo de 16 */
    for (int v = 0; v < 3; v++) {
        for (int j = 0; j < 2; j++) {
            bp_render_opts o = {0};
            o.num_threads = j ? 4 : 1;
            o.use_viewport = 1;
            o.vx1 = 1.0;
            o.vy0 = (double)(v * alto + 7) / h;
            o.vy1 = (double)(v * alto + 7 + alto) / h;
            COMPROBAR(bp_render_page(d, pagina, w, alto, &o, j ? b : a) == 0, "página %d: no dibuja la ventana %d", pagina + 1, v);
        }
        COMPROBAR(memcmp(a, b, (size_t)w * (size_t)alto * 4u) == 0, "página %d, ventana %d: con 4 hilos no sale como con 1", pagina + 1, v);
    }
}

static void contenido(texto *t, int pasos, int formas) {
    for (int k = 0; k < pasos; k++) {
        poner(t, "q\n");
        const double x = entre(-10, 300), y = entre(-10, 300), a = entre(50, 600), b = entre(50, 500);
        switch (azar(6)) {
        case 0: poner(t, "%.2f %.2f %.2f %.2f re W n\n", x, y, a, b); break;
        case 1: poner(t, "%.2f %.2f m %.2f %.2f %.2f %.2f %.2f %.2f c h W n\n", x, y, x, y + b, x + a, y + b, x + a, y); break;
        }
        for (int j = 0; j < 1 + (int)azar(4); j++) cosa(t, formas);
        poner(t, "Q\n");
    }
}

int main(void) {
    static uint8_t uno[PX * PY * 4], varios[PX * PY * 4];
    static const char *const matriz[] = {"1 0 0 1 0 0", "1 0 0 1 0 0", "1 0 0 1 3.3 -7.7", ".98 0 0 .98 5 5", "0 1 -1 0 620 0", ".96 .1 -.1 .96 9 -20"};
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    const int base = 3 + 2 * PAGINAS;
    texto r = {0};
    poner(&r, "/Font << /T %d 0 R >> /Shading << /S << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 600 500] /Extend [true true] /Function "
              "<< /FunctionType 2 /Domain [0 1] /C0 [1 .2 0] /C1 [0 .3 1] /N 1 >> >> >> "
              "/ExtGState << /G0 << /CA .5 /ca .6 >> /G1 << /BM /Multiply >> /G2 << /CA 1 /ca 1 /BM /Normal >> /G3 << /CA .8 >> >> /XObject <<", base);
    for (int i = 0; i < CLASES; i++) poner(&r, " /I%d %d 0 R", i, base + 2 + i);
    for (int i = 0; i < FORMAS; i++) poner(&r, " /F%d %d 0 R", i, base + 2 + CLASES + i);
    poner(&r, " >>");
    for (int i = 0; i < PAGINAS; i++) {
        texto t = {0};
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] %s /Contents %d 0 R /Resources << %s >> >>", ANCHO, ALTO,
                   i % 8 == 5 ? "/Rotate 90" : "", 4 + 2 * i, r.b);
        for (int k = 0; k < 4; k++) {
            if (azar(2)) contenido(&t, 1, 0);
            poner(&t, "q\n%s1 0 0 1 0 %.2f cm /F%d Do\nQ\n", azar(4) ? "" : "/G0 gs\n", azar(2) ? 0.0 : entre(-90, 90), (int)azar(FORMAS));
        }
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    {
        static uint8_t m[280 * 210];
        for (size_t i = 0; i < sizeof(m); i++) m[i] = i / 900u % 3u == 0 ? 0 : i / 900u % 3u == 1 ? 255 : (uint8_t)(i * 37u);
        pdf_flujo(&p, m, sizeof(m), "/Type /XObject /Subtype /Image /Width 280 /Height 210 /BitsPerComponent 8 /ColorSpace /DeviceGray");
    }
    for (int i = 0; i < CLASES; i++) imagen(&p, i, base + 1);
    for (int i = 0; i < FORMAS; i++) { /* cada uno puede llamar a los anteriores */
        texto t = {0};
        contenido(&t, 2 + (int)azar(7), i);
        const bool corta = azar(3) == 0;
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [%s] /Matrix [%s] %s /Resources << %s >>",
                  corta ? "11.4 20.7 600.2 580.9" : "0 0 640 600", matriz[azar(6)],
                  azar(2) ? "" : azar(2) ? "/Group << /S /Transparency >>" : "/Group << /S /Transparency /I true >>", r.b);
        free(t.b);
    }
    free(r.b);
    pdf_acabar(&p);
    int con_tinta = 0, dibujadas = 0;
    for (int k = SEGUN_SANEADOR(0, 0, 5); k < PAGINAS; k += SEGUN_SANEADOR(1, 1, 9)) { /* con TSan, tres: de los dos tamaños, y una girada */
        dibujadas++;
        static const int hilos[] = {1, 2, 4, 8};
        const bool girada = k % 8 == 5;
        int w = k % 2 ? PX : ANCHO, h = k % 2 ? PY : ALTO; /* a su tamaño y más grande que una textura */
        if (girada) { const int z = w; w = h; h = z; }
        bp_doc *d = pdf_abrir(&p);
        for (int j = 0; j < 4; j++) {
            dibujar(d, k, w, h, hilos[j], j ? varios : uno);
            int mal = 0, donde = 0;
            for (int i = 0; j && i < w * h; i++)
                if (memcmp(uno + 4 * i, varios + 4 * i, 4) != 0 && mal++ == 0) donde = i;
            COMPROBAR(mal == 0, "página %d: con %d hilos, %d píxeles distintos; el primero, (%d, %d)", k + 1, hilos[j], mal, donde % w, donde / w);
        }
        for (int i = 0; i < w * h * 4; i++)
            if (uno[i] != 255) { con_tinta++; break; }
        ventanas(d, k, w, h, uno, varios);
        bp_close(d);
    }
    COMPROBAR(con_tinta == dibujadas, "solo %d páginas de %d tienen algo pintado", con_tinta, dibujadas);
    pdf_liberar(&p);
    hostil();
    return resultado("grupo_imagenes");
}
