/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un trazo con color de patrón no pide una superficie del tamaño de la página (Kripta Studios): los contornos de un plano, rellenos de una
 * trama, son miles de trazos de unos pocos píxeles. Se cuentan los bytes que se piden al dibujar una página con 60 trazos pequeños y otra con uno.
 * Y uno grande, que se pinta por franjas, sale igual con uno y con ocho hilos. Los guiones finos de cada trazo se cobran una vez del cupo de
 * la página: el último de muchos sale como si estuviera solo. Con glibc y macOS, y sin los analizadores, que traen sus
 * propias reservas. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include "prueba.h"

#if (defined(__GLIBC__) || defined(__APPLE__)) && !defined(ANALIZADOR)
#if defined(__APPLE__)
#include <malloc/malloc.h>
#define PEDIR(n) malloc_zone_malloc(malloc_default_zone(), n)
#define LIMPIO(a, b) malloc_zone_calloc(malloc_default_zone(), a, b)
#else
void *__libc_malloc(size_t n);
void *__libc_calloc(size_t a, size_t b);
#define PEDIR(n) __libc_malloc(n)
#define LIMPIO(a, b) __libc_calloc(a, b)
#endif

static size_t pedidos;

void *malloc(size_t n) {
    __atomic_fetch_add(&pedidos, n, __ATOMIC_RELAXED);
    return PEDIR(n);
}
void *calloc(size_t a, size_t b) {
    __atomic_fetch_add(&pedidos, a * b, __ATOMIC_RELAXED);
    return LIMPIO(a, b);
}

enum { LADO = 1200, TRAZOS = 60, GUIONES = 100 };
static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, 5, 3, 2);
    for (int k = 0; k < 5; k++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /Pattern << /P 13 0 R >> >> >>", LADO, LADO, 4 + 2 * k);
        texto t = {0};
        poner(&t, "/Pattern CS /P SCN 1.7 w 1 j 1 J ");
        for (int i = 0; k < 2 && i < (k ? TRAZOS : 1); i++) {
            const int x = 40 + i % 10 * 110, y = 60 + i / 10 * 170;
            poner(&t, "%d %d m %d %d l %d %d l S ", x, y, x + 5, y + 7, x + 9, y + 1);
        }
        if (k == 2) poner(&t, "9 w 100 90 m 1100 160 l 900 1100 200 900 150 700 c h S 3 w 60 60 m 1150 1130 l 60 1100 l S");
        for (int i = k == 4 ? GUIONES - 1 : 0; k > 2 && i < GUIONES; i++) { /* quebradas de unos 9.500 guiones; la última, aparte */
            poner(&t, "%s", i ? "" : "[.7 .7] 0 d .8 w 0 J ");
            if (i == GUIONES - 1) poner(&t, "[.7 .7] 0 d .8 w 0 J ");
            for (int j = 0; j < 12; j++) poner(&t, "%d %d %c ", j % 2 ? 1150 : 50, i == GUIONES - 1 ? 1100 + 7 * j : 20 + i * 9 + 7 * j, j ? 'l' : 'm');
            poner(&t, "S ");
        }
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    static const char celda[] = ".9 .2 .1 rg 0 0 4 4 re f .1 .3 .9 rg 4 4 4 4 re f";
    pdf_flujo(&p, celda, sizeof(celda) - 1, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 8 8] /XStep 8 /YStep 8 /Resources << >>");
    pdf_acabar(&p);
    size_t bytes[2];
    for (int k = 0; k < 2; k++) {
        bp_doc *d = pdf_abrir(&p);
        const size_t antes = pedidos;
        dibujar(d, k, LADO, LADO, 1, px);
        bytes[k] = pedidos - antes;
        size_t pintados = 0;
        for (size_t i = 0; i < sizeof(px); i += 4) pintados += px[i] != 255 || px[i + 1] != 255 || px[i + 2] != 255;
        COMPROBAR(pintados > (k ? TRAZOS : 1) * 10u, "página %d: solo %zu píxeles pintados", k + 1, pintados);
        bp_close(d);
    }
    const size_t pagina = sizeof(px) * sizeof(float);
    COMPROBAR(bytes[1] < bytes[0] + 2 * pagina, "%d trazos piden %zu MB, y uno, %zu", TRAZOS, bytes[1] >> 20, bytes[0] >> 20);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 2, LADO, LADO, 1, px);
    dibujar(d, 2, LADO, LADO, 8, otra);
    COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "el trazo grande cambia con ocho hilos");
    dibujar(d, 3, LADO, LADO, 8, px);
    dibujar(d, 4, LADO, LADO, 8, otra);
    const size_t franja = (size_t)LADO * 4 * 100; /* arriba, solo está el último */
    size_t pintados = 0;
    for (size_t i = 0; i < franja; i += 4) pintados += otra[i] != 255 || otra[i + 1] != 255;
    COMPROBAR(pintados > 5000, "solo %zu píxeles del trazo de guiones", pintados);
    COMPROBAR(memcmp(px, otra, franja) == 0, "el último de %d trazos de guiones no sale como solo", GUIONES);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("trazo_patron_memoria");
}
#else
int main(void) {
    printf("trazo_patron_memoria: no se puede probar aquí\n");
    return 0;
}
#endif
