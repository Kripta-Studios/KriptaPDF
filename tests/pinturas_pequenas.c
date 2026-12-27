/* SPDX-License-Identifier: AGPL-3.0-only */
/* Miles de cosas pequeñas con patrón o recortadas (Kripta Studios; bp_paint_fill y bp_k42_run): cuestan lo que ocupan, no una página cada
 * una. Las mismas, del mismo tamaño en píxeles, en una página pequeña y en una con 36 veces más píxeles: sin contar lo que cuesta la
 * página vacía, no pueden tardar mucho más. Además, un relleno con patrón de más puntos de los que se miran para saber su caja se pinta
 * entero, y con 1, 2, 4 y 8 hilos sale lo mismo.
 * Y al revés: unas líneas largas y separadas que asoman del recorte no cuestan toda su caja. Con glibc se cuenta la memoria que piden. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include <math.h>
#include <time.h>

#include "prueba.h"

static size_t pedido;
#if defined(__GLIBC__) && !defined(ANALIZADOR)
#define MIDE 1
void *__libc_calloc(size_t a, size_t b);
void *calloc(size_t a, size_t b) {
    __atomic_add_fetch(&pedido, a * b, __ATOMIC_RELAXED);
    return __libc_calloc(a, b);
}
#else
#define MIDE 0
#endif

/* Cuántas veces más pueden costar los trazos en la página grande. Si cada uno trabaja solo en su caja, 1,3-1,7 en macOS y 3,4-4,3 en Linux,
 * donde la memoria de cada trazo se pide y se devuelve al sistema; si trabaja en toda la página, 4,5-6,7 y más de 10. */
#ifdef __APPLE__
#define TRAZOS 3.0
#else
#define TRAZOS 7.0
#endif

/* Con un analizador no se compara lo que cuestan: solo que se dibujan sin fallo, en una página menos grande. */
#ifdef ANALIZADOR
enum { MIDE_CPU = 0, VUELTAS = 1, GRANDE = 1200 };
#else
enum { MIDE_CPU = 1, VUELTAS = 3, GRANDE = 3600 };
#endif

enum { CHICA = 600, CLASES = 6, MUCHOS = 1500 };
static const char *const clase[CLASES] = {"vacía", "mosaico con imagen", "mosaico de trayectos", "degradado", "fondo recortado en un formulario",
                                           "trazos con patrón"};

static double cpu(bp_doc *d, int pagina, int lado, uint8_t *px) {
    double menor = 1e9;
    for (int i = 0; i < VUELTAS; i++) {
        const clock_t antes = clock();
        dibujar(d, pagina, lado, lado, 1, px);
        menor = fmin(menor, (double)(clock() - antes) / CLOCKS_PER_SEC);
    }
    return menor;
}

/* Lotes de dos líneas, una arriba y otra abajo, en un formulario recortado: a 30 puntos del borde, y asomando del recorte. */
static void lineas(uint8_t *una, uint8_t *otra) {
    enum { LOTES = 200 };
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 2);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents %d 0 R /Resources << /XObject << /F %d 0 R >> >> >>", 4 + 2 * i, 7 + i);
        pdf_contenido(&p, "/F Do");
    }
    for (int i = 0; i < 2; i++) {
        texto t = {0};
        poner(&t, "20 20 m 300 5 580 25 580 25 c 575 580 l 22 575 l h W n\n");
        for (int j = 0; j < LOTES; j++)
            poner(&t, ".%d .3 .%d rg %d %d %d .6 re %d %d %d .6 re f\n", j % 10, j % 7, i ? 0 : 30, 30 + j % 40, i ? 600 : 540, i ? 0 : 30, 530 + j % 40,
                  i ? 600 : 540);
        pdf_flujo(&p, t.b, t.n, "%s", "/Type /XObject /Subtype /Form /BBox [0 0 600 600] /Resources << >>");
        free(t.b);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    size_t pide[2];
    for (int i = 0; i < 2; i++) {
        const size_t antes = pedido;
        dibujar(d, i, CHICA, CHICA, 1, una);
        pide[i] = pedido - antes;
        for (int h = 2; h <= 8; h *= 2) {
            dibujar(d, i, CHICA, CHICA, h, otra);
            COMPROBAR(memcmp(una, otra, CHICA * CHICA * 4) == 0, "líneas %d distintas con %d hilos", i, h);
        }
    }
    if (getenv("PRUEBA_VER")) printf("líneas: %zu y %zu KB\n", pide[0] >> 10, pide[1] >> 10);
    COMPROBAR(!MIDE || pide[1] < pide[0] + (size_t)20 * CHICA * CHICA, "las líneas que asoman del recorte piden %zu KB; las de dentro, %zu", pide[1] >> 10,
              pide[0] >> 10);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    static uint8_t px[GRANDE * GRANDE * 4], una[CHICA * CHICA * 4], otra[CHICA * CHICA * 4];
    enum { PAGINAS = 2 * CLASES + 3 };
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    const int base = 3 + 2 * PAGINAS;
    for (int i = 0; i < PAGINAS; i++) {
        const int k = i < 2 * CLASES ? i / 2 : 0, lado = i < 2 * CLASES && i % 2 ? GRANDE : CHICA;
        texto t = {0};
        for (int j = 0; j < MUCHOS && k > 0 && k < 4; j++) {
            const int x = 10 + 13 * (j * 7 % 43), y = 10 + 13 * (j % 41);
            if (k == 1) poner(&t, "/U cs .%d .%d .5 /P1 scn ", j % 10, j / 10 % 10);
            else poner(&t, "/Pattern cs /P%d scn ", k);
            poner(&t, "%d %d m %d.3 %d l %d %d.7 l h f\n", x, y, x + 14, y + 3, x + 5, y + 12);
        }
        if (k == 4) poner(&t, "/F%d Do\n", i % 2);
        for (int j = 0; j < 4 * MUCHOS && k == 5; j++) {
            const int x = 10 + 13 * (j * 7 % 43), y = 10 + 13 * (j % 41);
            if (j % 3 == 0) poner(&t, "/U CS .%d .%d .5 /P1 SCN ", j % 10, j / 10 % 10);
            else poner(&t, "/Pattern CS /P%d SCN ", 1 + j % 3);
            poner(&t, "%d w %d %d m %d.3 %d l %d %d.7 l S\n", 1 + j % 4, x, y, x + 14, y + 3, x + 5, y + 12);
        }
        if (i >= 2 * CLASES) { /* un lado partido en 1.500 */
            if (i == 2 * CLASES) poner(&t, "/U cs 1 0 0 /P1 scn 100 100 m 480 130 l\n");
            else poner(&t, "/Pattern cs /P%d scn 100 100 m 480 130 l\n", i - 2 * CLASES + 1);
            for (int j = 1; j <= 1500; j++) poner(&t, "%.3f %.3f l\n", 480 - 20.0 * j / 1500, 130 + 370.0 * j / 1500);
            poner(&t, "120 460 l h f\n");
        }
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /ColorSpace << /U [/Pattern /DeviceRGB] >> "
                       "/Pattern << /P1 %d 0 R /P2 %d 0 R /P3 << /PatternType 2 /Shading << /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 600 600] "
                       "/Extend [true true] /Function << /FunctionType 2 /Domain [0 1] /C0 [1 0 0] /C1 [0 0 1] /N 1 >> >> >> >> "
                       "/XObject << /F0 %d 0 R /F1 %d 0 R >> >> >>", lado, lado, 4 + 2 * i, base, base + 1, base + 3, base + 4);
        pdf_contenido(&p, t.b ? t.b : "");
        free(t.b);
    }
    const char *m = "q 9.3 0 0 9.3 0 0 cm /I Do Q", *c = ".2 .6 .3 rg 0 0 7.3 7.3 re f 1 .8 0 rg 1 1 3 2 re f";
    pdf_flujo(&p, m, strlen(m), "/Type /Pattern /PatternType 1 /PaintType 2 /TilingType 1 /BBox [0 0 9.3 9.3] /XStep 9.1 /YStep 9.1 "
                                "/Resources << /XObject << /I %d 0 R >> >>", base + 2);
    pdf_flujo(&p, c, strlen(c), "%s", "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 7.3 7.3] /XStep 7.3 /YStep 7.3 /Resources << >>");
    pdf_flujo(&p, "\x11\x22\x04\x48\x90\x21\x02\x44", 8, "%s", "/Type /XObject /Subtype /Image /ImageMask true /Width 8 /Height 8 /BitsPerComponent 1");
    for (int g = 0; g < 2; g++) {
        const int lado = g ? GRANDE : CHICA;
        texto t = {0};
        for (int j = 0; j < 300; j++) {
            const int x = 10 + 27 * (j * 7 % 20), y = 10 + 27 * (j % 19);
            poner(&t, "q %d %d m %d %d %d %d %d %d c h W n .%d .5 .7 rg 0 0 %d %d re f Q\n", x, y, x + 30, y + 2, x + 20, y + 25, x + 2, y + 22, j % 10, lado, lado);
        }
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Resources << >>", lado, lado);
        free(t.b);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    double vacia[2] = {0};
    for (int k = 0; k < CLASES; k++) {
        const double a = cpu(d, 2 * k, CHICA, px), b = cpu(d, 2 * k + 1, GRANDE, px);
        if (k == 0) vacia[0] = a, vacia[1] = b;
        const double chica = fmax(a - vacia[0], 0.0), grande = fmax(b - vacia[1], 0.0);
        if (getenv("PRUEBA_VER")) printf("%s: %.1f y %.1f ms de CPU\n", clase[k], 1e3 * chica, 1e3 * grande);
        const double tope = k == 5 ? TRAZOS * chica : 4.0 * chica + 0.4;
        COMPROBAR(!MIDE_CPU || grande <= tope, "%s: %.0f ms de CPU en la página pequeña y %.0f en la grande", clase[k], 1e3 * chica, 1e3 * grande);
    }
    for (int i = 2 * CLASES; i < PAGINAS; i++) {
        dibujar(d, i, CHICA, CHICA, 1, una);
        int tinta = 0;
        for (int y = 200; y < 400; y++)
            for (int x = 200; x < 400; x++) tinta += memcmp(una + 4 * (y * CHICA + x), "\xff\xff\xff", 3) != 0;
        COMPROBAR(tinta > 2000, "relleno de muchos puntos, patrón %d: %d píxeles pintados", i - 2 * CLASES + 1, tinta);
    }
    for (int i = 0; i < PAGINAS; i++) {
        if (i < 2 * CLASES && i % 2) continue;
        dibujar(d, i, CHICA, CHICA, 1, una);
        for (int h = 2; h <= 8; h *= 2) {
            dibujar(d, i, CHICA, CHICA, h, otra);
            COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "página %d distinta con %d hilos", i + 1, h);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
    lineas(una, otra);
    return resultado("pinturas_pequenas");
}
