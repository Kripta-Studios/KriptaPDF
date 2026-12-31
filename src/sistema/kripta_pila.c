/* SPDX-License-Identifier: AGPL-3.0-only */
/* La pila de quien llama (Kripta Studios).
 *
 * Cada formulario, patrón o glifo Type3 metido en otro es un intérprete más en la pila: unos 100 KB por nivel, hasta 48
 * niveles, 5 MB. Un hilo secundario de macOS tiene 512 KB (128 KB con musl): con cinco o seis formularios
 * anidados, que son un PDF correcto, el programa se caía. Si a quien llama le queda poca, el trabajo se hace en un hilo con
 * pila de sobra, con su misma prioridad, y se le espera. Con pila suficiente no cambia nada, y el dibujo es el mismo.
 *
 * Sin memoria puede no haber ni para ese hilo, ni para que crezca la pila del hilo principal de Linux, que con tope de memoria virtual
 * (ulimit -v) se para antes de su límite. Por eso cada nivel pregunta si cabe otro (bp_pila_para_otro), y si no, la página da error. */

#define _GNU_SOURCE /* pthread_getattr_np */
#include "bp_internal.h"

enum { BP_PILA_PROPIA = 16 << 20, BP_PILA_FINAL = 16 << 10 }; /* lo último de la pila no se usa: puede ser la página de guarda */

/* bp_pila_limites: los de la pila del hilo que llama; si no se saben, los deja como están. bp_pila_crecer: hace que los n bytes de
 * debajo, que están dentro de los límites, existan; true si no hacía falta. bp_pila_mirar: al empezar cada llamada, si hará falta. */
#if defined(__APPLE__)
static void bp_pila_limites(uintptr_t *fondo, uintptr_t *alto) {
    *alto = (uintptr_t)pthread_get_stackaddr_np(pthread_self());
    *fondo = *alto - pthread_get_stacksize_np(pthread_self());
}
static void bp_pila_mirar(void) {}
static bool bp_pila_crecer(size_t n) { return n > 0; }
#elif defined(__linux__)
#include <signal.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

static void bp_pila_limites(uintptr_t *fondo, uintptr_t *alto) {
    pthread_attr_t a;
    void *base = NULL;
    size_t n = 0;
    if (pthread_getattr_np(pthread_self(), &a) != 0) return;
    if (pthread_attr_getstack(&a, &base, &n) == 0) {
        *fondo = (uintptr_t)base;
        *alto = *fondo + n;
    }
    pthread_attr_destroy(&a);
}

/* Lo que queda hasta el tope de memoria virtual (ulimit -v): SIZE_MAX si no hay tope, y 0 si no se sabe. */
size_t bp_sitio_libre(void) {
    struct rlimit r;
    if (getrlimit(RLIMIT_AS, &r) != 0 || r.rlim_cur == RLIM_INFINITY) return SIZE_MAX;
    unsigned long long paginas = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f) return 0;
    const bool leido = fscanf(f, "%llu", &paginas) == 1;
    fclose(f);
    const unsigned long long ocupa = paginas * (unsigned long long)sysconf(_SC_PAGESIZE), tope = (unsigned long long)r.rlim_cur;
    return leido && tope > ocupa ? (size_t)(tope - ocupa) : 0;
}

static _Thread_local bool bp_pila_tope; /* es el hilo principal y hay tope de memoria virtual */
static void bp_pila_mirar(void) {
    struct rlimit r;
    bp_pila_tope = getrlimit(RLIMIT_AS, &r) == 0 && r.rlim_cur != RLIM_INFINITY && syscall(SYS_gettid) == (long)getpid();
}

/* Solo puede faltar en el hilo principal y con tope de memoria virtual: los demás la tienen entera desde que se crean. Si es el programa
 * quien toca lo que no puede crecer, se cae. Si es el sistema, al escribir ahí lo que se le ha preguntado, la pila crece igual y, si no
 * puede, la llamada da error. No hay nada entre comprobarlo y tenerlo: otro hilo no puede gastar ese sitio. */
static bool bp_pila_crecer(size_t n) {
    static _Thread_local uintptr_t hasta; /* hasta dónde ha crecido ya: no vuelve atrás */
    const uintptr_t aqui = (uintptr_t)__builtin_frame_address(0);
    if (!bp_pila_tope || (hasta != 0 && aqui - n >= hasta)) return true;
    const uintptr_t pagina = (uintptr_t)sysconf(_SC_PAGESIZE), abajo = (aqui - n) & ~(pagina - 1u);
    if (syscall(SYS_rt_sigprocmask, SIG_BLOCK, NULL, (void *)abajo, (size_t)(_NSIG / 8)) != 0) { /* qué señales están paradas; no cambia nada */
        bp_reserva_falto();
        return false;
    }
    hasta = abajo;
    return true;
}
#elif KRIPTA_WEB
#include <emscripten/stack.h>
static void bp_pila_limites(uintptr_t *fondo, uintptr_t *alto) { *fondo = emscripten_stack_get_end(), *alto = emscripten_stack_get_base(); }
static void bp_pila_mirar(void) {}
static bool bp_pila_crecer(size_t n) { return n > 0; }
#else
static void bp_pila_limites(uintptr_t *fondo, uintptr_t *alto) { *fondo = *alto = 0; }
static void bp_pila_mirar(void) {}
static bool bp_pila_crecer(size_t n) { return n > 0; }
#endif

/* Lo que le queda por debajo de este marco al hilo que llama; 0 si no se sabe. El límite del hilo se pregunta una vez. */
static size_t bp_pila_queda(void) {
    static _Thread_local uintptr_t fondo, alto;
    const uintptr_t aqui = (uintptr_t)__builtin_frame_address(0);
    if (alto == 0) bp_pila_limites(&fondo, &alto);
    /* fuera de sus límites: una corrutina, con una pila que no se sabe cuánto mide */
    return aqui > fondo && aqui <= alto ? (size_t)(aqui - fondo) : 0;
}

static _Thread_local bool bp_pila_falta; /* bp_pila_falto */
static bool bp_pila_cabe(size_t n) {
    const size_t queda = bp_pila_queda();
    return queda == 0 || (queda >= n + (size_t)BP_PILA_FINAL && bp_pila_crecer(n));
}

bool bp_pila_para_objetos(void) {
    if (bp_pila_cabe(BP_PILA_HOJA)) return true;
    bp_pila_falta = true;
    bp_faltas++;
    if (bp_cuenta_hilo) __atomic_store_n(&bp_cuenta_hilo->sin_pila, true, __ATOMIC_RELAXED);
    return false;
}

bool bp_pila_falto(void) {
    const bool si = bp_pila_falta;
    bp_pila_falta = false;
    return si;
}

bool bp_pila_para_otro(bp_doc *doc, size_t n) {
    if (bp_pila_cabe(n)) return true;
    __atomic_store_n(&bp_cuenta_de(doc)->sin_pila, true, __ATOMIC_RELAXED);
    return false;
}

bool bp_en_pila(size_t n, void *(*f)(void *), void *arg) {
    pthread_attr_t a;
    pthread_t h;
    if (pthread_attr_init(&a) != 0) return false;
    const bool creado = pthread_attr_setstacksize(&a, n) == 0 && bp_hilo_crear(&h, &a, f, arg) == 0;
    pthread_attr_destroy(&a);
    if (creado) pthread_join(h, NULL);
    return creado;
}

/* Hace f(arg) aquí o, si quedan menos de minimo bytes de pila, en un hilo propio, con menos si no hay memoria para tanta. Si tampoco se
 * puede crear, aquí, si hay para empezar: para leer objetos basta con lo de uno sin nada dentro, que casi siempre existe ya. */
bool bp_con_pila(size_t minimo, void *(*f)(void *), void *arg) {
    const size_t queda = bp_pila_queda();
    for (size_t n = (size_t)BP_PILA_PROPIA; queda < minimo && n > queda && n >= (size_t)1 << 20; n /= 4) {
        if (bp_en_pila(n, f, arg)) return true;
    }
    bp_pila_mirar();
    if (!bp_pila_cabe(minimo > BP_PILA_OBJETOS ? BP_PILA_OBJETOS : BP_PILA_HOJA)) return false;
    f(arg);
    return true;
}
