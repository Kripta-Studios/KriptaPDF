/* SPDX-License-Identifier: AGPL-3.0-only */
/* Cientos de mosaicos pequeños en una página (Kripta Studios; kripta_lienzo_grabar.inc): cada uno que espera en la lista del lienzo
 * guarda la máscara de su caja, no la de la página. Con 8 hilos sale lo mismo que con 1, y con glibc se mide cuánta memoria hay viva a
 * la vez: como mucho, 48 MB más. Con una máscara entera por mosaico eran 270. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include "prueba.h"

static size_t vivo, tope;

#if defined(__GLIBC__) && !defined(ANALIZADOR)
#include <malloc.h>
#define MIDE 1
void *__libc_malloc(size_t n);
void *__libc_calloc(size_t a, size_t b);
void *__libc_realloc(void *p, size_t n);
void __libc_free(void *p);

static void *mas(void *p) {
    const size_t v = p ? __atomic_add_fetch(&vivo, malloc_usable_size(p), __ATOMIC_RELAXED) : 0;
    size_t t = __atomic_load_n(&tope, __ATOMIC_RELAXED);
    while (v > t && !__atomic_compare_exchange_n(&tope, &t, v, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
    return p;
}
static void menos(void *p) {
    if (p) __atomic_sub_fetch(&vivo, malloc_usable_size(p), __ATOMIC_RELAXED);
}
void *malloc(size_t n) { return mas(__libc_malloc(n)); }
void *calloc(size_t a, size_t b) { return mas(__libc_calloc(a, b)); }
void *realloc(void *p, size_t n) {
    const size_t antes = p ? malloc_usable_size(p) : 0;
    void *q = __libc_realloc(p, n);
    if (q || n == 0) __atomic_sub_fetch(&vivo, antes, __ATOMIC_RELAXED);
    return mas(q);
}
void free(void *p) {
    menos(p);
    __libc_free(p);
}
#else
#define MIDE 0
#endif

enum { LADO = 1000, MOSAICOS = 340 };

int main(void) {
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    texto t = {0};
    poner(&t, "/Pattern cs /P scn\n");
    for (int i = 0; i < MOSAICOS; i++) {
        const int x = i * 379 % 960, y = i * 613 % 960;
        if (i % 3 == 0) poner(&t, "%d %d m %d %d l %d %d l h f\n", x, y, x + 31, y + 4, x + 11, y + 37);
        else poner(&t, "%d.4 %d.7 13.3 11.1 re f\n", x, y);
    }
    const char *celda = "/G gs 1 0 0 rg 0 0 6 6 re f 0 0 1 rg 3 3 7 7 re f";
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 2);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Pattern << /P 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(&p, t.b);
    pdf_flujo(&p, celda, strlen(celda), "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 10 10] /XStep 10 /YStep 10 "
                                        "/Matrix [.9 .3 -.3 .9 0 0] /Resources << /ExtGState << /G << /ca .5 >> >> >>");
    free(t.b);
    pdf_acabar(&p);
    size_t picos[2];
    for (int h = 0; h < 2; h++) {
        bp_doc *d = pdf_abrir(&p);
        const size_t antes = vivo;
        tope = vivo;
        dibujar(d, 0, LADO, LADO, h ? 8 : 1, h ? otra : una);
        picos[h] = tope - antes;
        bp_close(d);
    }
    COMPROBAR(memcmp(una, otra, sizeof(una)) == 0, "con 8 hilos no sale lo mismo que con 1");
    int tinta = 0;
    for (int i = 0; i < LADO * LADO; i++) tinta += una[4 * i + 1] != 255;
    COMPROBAR(tinta > 20000, "solo %d píxeles pintados", tinta);
    COMPROBAR(!MIDE || picos[1] < picos[0] + ((size_t)48 << 20), "con 1 hilo, %zu MB; con 8, %zu MB", picos[0] >> 20, picos[1] >> 20);
    pdf_liberar(&p);
    return resultado("mosaicos_memoria");
}
