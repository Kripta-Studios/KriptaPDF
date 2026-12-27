/* SPDX-License-Identifier: AGPL-3.0-only */
/* La memoria de la imagen la da quien llama: nueva, usada o sin alinear. Salga de donde salga, el dibujo es el mismo, no se
 * escribe fuera de ella, y si la página no existe se queda como estaba. También si no se puede crear ningún hilo y con dos páginas
 * a la vez. Quien pide un hilo no tiene otro. (Kripta Studios) */
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE /* RTLD_NEXT */
#endif
#include <pthread.h>

#include "prueba.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define CON_SANEADOR 1
#endif
#endif
#if defined(__APPLE__) && !defined(CON_SANEADOR)
#define CUENTA_HILOS 1
#include <dlfcn.h>
#include <errno.h>
#include <stdatomic.h>
/* El motor va dentro de este programa: sus hilos los crea esta. */
static atomic_int creados;
static atomic_bool negar;
int pthread_create(pthread_t *h, const pthread_attr_t *a, void *(*f)(void *), void *arg) {
    static int (*de_verdad)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
    if (!de_verdad) *(void **)&de_verdad = dlsym(RTLD_NEXT, "pthread_create"); /* la primera, con un solo hilo */
    if (atomic_load(&negar)) return EAGAIN;
    atomic_fetch_add(&creados, 1);
    return de_verdad(h, a, f, arg);
}
#endif

enum { MARGEN = 40000, MARCA = 0xA5 };

static int distintos_de_marca(const uint8_t *p, size_t n) {
    int mal = 0;
    for (size_t i = 0; i < n; i++) mal += p[i] != MARCA;
    return mal;
}

static void comprobar_lado(bp_doc *d, int lado) {
    static const int hilos[] = {1, 2, 4, 8}, desvios[] = {0, 4, 4096, 16380};
    const size_t bytes = (size_t)lado * (size_t)lado * 4u, todo = bytes + 2 * MARGEN;
    uint8_t *base = (uint8_t *)malloc(bytes), *m = (uint8_t *)malloc(todo);
    if (!base || !m) exit(2);
    dibujar(d, 0, lado, lado, 1, base);
    for (int h = 0; h < 4; h++) {
        for (int k = 0; k < 4; k++) {
            const size_t antes = (size_t)(MARGEN - 20000 + desvios[k]);
            memset(m, MARCA, todo);
            bp_render_opts o = {0};
            o.num_threads = hilos[h];
            COMPROBAR(bp_render_page(d, 7, lado, lado, &o, m + antes) != 0, "dibuja una página que no existe");
            COMPROBAR(distintos_de_marca(m, todo) == 0, "a %d, con %d hilos, una página que no existe toca la memoria", lado, hilos[h]);
            dibujar(d, 0, lado, lado, hilos[h], m + antes);
            COMPROBAR(memcmp(m + antes, base, bytes) == 0, "a %d, con %d hilos y desvío %d, otro dibujo", lado, hilos[h], desvios[k]);
            COMPROBAR(distintos_de_marca(m, antes) + distintos_de_marca(m + antes + bytes, todo - antes - bytes) == 0,
                      "a %d, con %d hilos y desvío %d, escribe fuera", lado, hilos[h], desvios[k]);
        }
        uint8_t *nueva = (uint8_t *)malloc(bytes);
        if (!nueva) exit(2);
        dibujar(d, 0, lado, lado, hilos[h], nueva);
        COMPROBAR(memcmp(nueva, base, bytes) == 0, "a %d, con %d hilos y memoria nueva, otro dibujo", lado, hilos[h]);
        free(nueva);
    }
    free(m);
    free(base);
}

static void sin_hilos(bp_doc *d, int lado) {
#if defined(CUENTA_HILOS)
    const size_t bytes = (size_t)lado * (size_t)lado * 4u;
    uint8_t *base = (uint8_t *)malloc(bytes), *m = (uint8_t *)malloc(bytes);
    if (!base || !m) exit(2);
    dibujar(d, 0, lado, lado, 1, base);
    memset(m, MARCA, bytes);
    bp_render_opts o = {0};
    o.num_threads = 8;
    atomic_store(&negar, true);
    COMPROBAR(bp_render_page(d, 7, lado, lado, &o, m) != 0 && distintos_de_marca(m, bytes) == 0, "sin hilos, dibuja una página que no existe");
    dibujar(d, 0, lado, lado, 8, m);
    atomic_store(&negar, false);
    COMPROBAR(memcmp(m, base, bytes) == 0, "sin poder crear hilos, otro dibujo");
    free(m);
    free(base);
#else
    (void)d;
    (void)lado;
#endif
}

static void un_hilo(bp_doc *d, int lado) {
#if defined(CUENTA_HILOS)
    uint8_t *m = (uint8_t *)malloc((size_t)lado * (size_t)lado * 4u);
    if (!m) exit(2);
    atomic_store(&creados, 0);
    dibujar(d, 0, lado, lado, 1, m);
    COMPROBAR(atomic_load(&creados) == 0, "con un hilo pedido se crean %d", atomic_load(&creados));
    dibujar(d, 0, lado, lado, 8, m);
    COMPROBAR(atomic_load(&creados) > 0, "con ocho no se crea ninguno: la cuenta no sirve");
    free(m);
#else
    (void)d;
    (void)lado;
#endif
}

typedef struct { bp_doc *d; int lado, hilos; uint8_t *m; } pagina;
static void *una(void *arg) {
    const pagina *p = (const pagina *)arg;
    dibujar(p->d, 0, p->lado, p->lado, p->hilos, p->m);
    return NULL;
}

/* Dos páginas del mismo documento a la vez, cada una con su memoria. */
static void dos_a_la_vez(bp_doc *d) {
    static const int lados[2] = {1500, 2100};
    uint8_t *base[2];
    for (int i = 0; i < 2; i++) {
        base[i] = (uint8_t *)malloc((size_t)lados[i] * (size_t)lados[i] * 4u);
        if (!base[i]) exit(2);
        dibujar(d, 0, lados[i], lados[i], 1, base[i]);
    }
    for (int v = 0; v < 8; v++) {
        pagina p[2];
        pthread_t h;
        for (int i = 0; i < 2; i++) {
            p[i] = (pagina){d, lados[i], 2 + 2 * (v % 3), (uint8_t *)malloc((size_t)lados[i] * (size_t)lados[i] * 4u)};
            if (!p[i].m) exit(2);
        }
        if (pthread_create(&h, NULL, una, &p[0]) != 0) exit(2);
        una(&p[1]);
        pthread_join(h, NULL);
        for (int i = 0; i < 2; i++) {
            COMPROBAR(memcmp(p[i].m, base[i], (size_t)lados[i] * (size_t)lados[i] * 4u) == 0, "dos a la vez, la de %d: otro dibujo", lados[i]);
            free(p[i].m);
        }
    }
    free(base[0]);
    free(base[1]);
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R >>");
    pdf_contenido(&p, "0.9 0.9 0.2 rg 20 20 160 90 re f 0.1 0.3 0.8 rg 100 180 m 180 60 l 20 60 l h f 3 w 10 10 m 60 190 140 10 190 190 c S");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    comprobar_lado(d, 1440); /* algo menos de 8 MB */
    comprobar_lado(d, 1500); /* algo más */
    comprobar_lado(d, 2500);
    sin_hilos(d, 1500);
    un_hilo(d, 2500);
    dos_a_la_vez(d);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("memoria_estrenada");
}
