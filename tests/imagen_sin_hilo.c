/* SPDX-License-Identifier: AGPL-3.0-only */
/* Si no se puede crear un hilo, la página sale igual (Kripta Studios). Las imágenes de más de 16 MiB las infla un hilo aparte: sin él,
 * las infla el que llama, y si la memoria no da para tenerlas enteras se quedan sin pintar y bp_render_incomplete lo dice. Las que no
 * vienen comprimidas salen siempre. Falla crear uno, o todos desde uno. Sale con 0 si todo va bien, y con 77 si aquí
 * no se puede probar. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE /* RTLD_NEXT */
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include "bp_internal.h"
#include "prueba.h"

#if !defined(_WIN32) && !defined(ANALIZADOR)
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>

enum { LADO = 600 };

static int (*de_verdad)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
static int activo, cuenta, cual, seguidas;

int pthread_create(pthread_t *h, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
    if (!de_verdad) *(void **)&de_verdad = dlsym(RTLD_NEXT, "pthread_create"); /* la primera, con un solo hilo */
    if (__atomic_load_n(&activo, __ATOMIC_RELAXED)) {
        const int i = __atomic_fetch_add(&cuenta, 1, __ATOMIC_RELAXED);
        if (i == cual || (seguidas && i > cual)) return EAGAIN;
    }
    return de_verdad(h, a, fn, arg);
}

static int dibuja(bp_doc *d, int hilos, uint8_t *px) {
    bp_render_opts o = {0};
    o.num_threads = hilos;
    return bp_render_page(d, 0, LADO, LADO, &o, px);
}

typedef enum { NORMAL, CRUDA, PNG, TIFF, AL_REVES, CORTADA, REPETIDA } clase; /* REPETIDA: a trozos, que la página acaba teniendo entera */

/* memoria: la que se le dice al documento que hay; 0, sin tope. cabe: ¿da para la imagen entera? */
static void con(clase que, int ancho, int alto, const char *matriz, size_t memoria, bool cabe) {
    static uint8_t bueno[LADO * LADO * 4], px[LADO * LADO * 4];
    const size_t n = (size_t)ancho * (size_t)alto;
    char *gris = (char *)malloc(n);
    if (!gris) exit(2);
    for (size_t i = 0; i < n; i++) gris[i] = (char)(20 + (i % (size_t)ancho * 14 / (size_t)ancho + i / (size_t)ancho * 14 / (size_t)alto * 5) % 12 * 18);
    size_t son = n;
    if (que == PNG) { /* cada fila, con el filtro Up y su byte delante */
        char *f = (char *)malloc(n + (size_t)alto);
        if (!f) exit(2);
        for (size_t y = 0; y < (size_t)alto; y++) {
            f[y * ((size_t)ancho + 1u)] = 2;
            for (size_t x = 0; x < (size_t)ancho; x++)
                f[y * ((size_t)ancho + 1u) + 1u + x] = (char)(gris[y * (size_t)ancho + x] - (y ? gris[(y - 1) * (size_t)ancho + x] : 0));
        }
        free(gris);
        gris = f;
        son += (size_t)alto;
    }
    for (size_t i = n; que == TIFF && i-- > 0;) /* cada muestra, menos la de su izquierda */
        if (i % (size_t)ancho) gris[i] = (char)(gris[i] - gris[i - 1]);
    texto z = {0};
    if (que == CRUDA) anadir(&z, gris, son);
    else z = zlib_sin_comprimir(gris, son);
    if (que == CORTADA) z.n = z.n / 3 * 2;
    free(gris);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>");
    texto c = {0};
    poner(&c, "%s", "0.9 0.2 0.1 rg 0 0 100 100 re f ");
    for (int i = 0; i < (que == REPETIDA ? 5 : 1); i++)
        poner(&c, "q %d 0 %d 100 re W n %s cm /I Do Q ", que == REPETIDA ? 20 * i : 0, que == REPETIDA ? 20 : 100, matriz);
    char filtro[120] = "/Filter /FlateDecode";
    if (que == PNG || que == TIFF)
        snprintf(filtro, sizeof(filtro), "/Filter /FlateDecode /DecodeParms << /Predictor %d /Colors 1 /Columns %d >>", que == PNG ? 15 : 2, ancho);
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, z.b, z.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8 %s",
              ancho, alto, que == CRUDA ? "" : que == AL_REVES ? "/Filter /FlateDecode /Decode [1 0]" : filtro);
    free(z.b);
    free(c.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    d->mem_budget_bytes = memoria;
    COMPROBAR(dibuja(d, 1, bueno) == 0 && !bp_render_incomplete(), "%s: con hilos, la página no se dibuja", matriz);
    COMPROBAR(bueno[4 * (LADO / 2 * LADO + LADO / 2)] == bueno[4 * (LADO / 2 * LADO + LADO / 2) + 1], "%s: no se ve la imagen", matriz);
    bp_close(d);
    int dichos = 0;
    for (int hilos = 1; hilos <= 4; hilos += 3) {
        for (seguidas = 0; seguidas < 2; seguidas++) {
            for (cual = 0; cual < 40; cual++) {
                d = pdf_abrir(&p);
                d->mem_budget_bytes = memoria;
                cuenta = 0;
                __atomic_store_n(&activo, 1, __ATOMIC_RELAXED);
                const int r = dibuja(d, hilos, px), dicho = bp_render_incomplete();
                __atomic_store_n(&activo, 0, __ATOMIC_RELAXED);
                const bool igual = r == 0 && !dicho && memcmp(px, bueno, sizeof(px)) == 0;
                COMPROBAR(cabe ? igual : igual || dicho, "clase %d, %d x %d, %s, %d hilos, %zu bytes: sin %s %d.º, rc %d, aviso %d y %s dibujo", que, ancho, alto, matriz, hilos,
                          memoria, seguidas ? "ninguno desde el" : "el", cual + 1, r, dicho,
                          memcmp(px, bueno, sizeof(px)) == 0 ? "el mismo" : "otro");
                dichos += dicho;
                const bool llega = cuenta > cual;
                COMPROBAR(dibuja(d, hilos, px) == 0 && !bp_render_incomplete() && memcmp(px, bueno, sizeof(px)) == 0,
                          "%s, %d hilos: después, ya con hilos, sale otro dibujo", matriz, hilos);
                bp_close(d);
                if (!llega) break;
            }
        }
    }
    COMPROBAR(cabe || dichos > 0, "%s: con %zu bytes no se ha quedado ninguna vez sin la imagen", matriz, memoria);
    pdf_liberar(&p);
}

int main(void) {
    con(NORMAL, 4200, 4100, "80 0 0 80 10 10", 0, true);            /* reducida */
    con(NORMAL, 4200, 4100, "0 80 -80 0 90 10", 0, true);           /* a un cuarto de vuelta */
    con(NORMAL, 4200, 4100, "2000 0 0 2000 -500 -500", 0, true);    /* ampliada */
    con(NORMAL, 300, 60000, "80 0 0 80 10 10", 0, true);
    con(NORMAL, 2, 9000000, "80 0 0 80 10 10", 0, true); /* muchas más filas que las que caben en una vuelta */
    con(NORMAL, 4200, 4100, "80 0 0 80 10 10", 100u << 20, true);
    con(CRUDA, 4200, 4100, "80 0 0 80 10 10", 0, true);
    con(CRUDA, 4200, 4100, "300 0 0 300 -100 -100", 64u << 20, true); /* solo las filas que se ven, y sin tenerlas enteras */
    con(CRUDA, 4200, 4100, "0 80 -80 0 90 10", 0, true);
    con(CRUDA, 2, 9000000, "80 0 0 80 10 10", 0, true);
    con(PNG, 4200, 4100, "80 0 0 80 10 10", 0, true);
    con(PNG, 2, 9000000, "2000 0 0 2000 -500 -500", 0, true);
    con(TIFF, 4200, 4100, "56 56 -56 56 50 -6", 0, true);
    con(AL_REVES, 4200, 4100, "80 0 0 80 10 10", 0, true);
    con(CORTADA, 4200, 4100, "80 0 0 80 10 10", 0, true);
    con(REPETIDA, 4200, 4100, "80 0 0 80 10 10", 0, true);
    con(NORMAL, 4200, 4100, "80 0 0 80 10 10", 64u << 20, false);
    return resultado("imagen_sin_hilo");
}
#else
int main(void) {
    fprintf(stderr, "imagen_sin_hilo: aquí no se puede hacer fallar un hilo\n");
    return 77;
}
#endif
