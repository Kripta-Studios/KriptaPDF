/* SPDX-License-Identifier: AGPL-3.0-only */
/* La pila de quien llama (Kripta Studios).
 *
 * Cada formulario, patrón o glifo Type3 metido en otro es un intérprete más en la pila: unos 85 KB por nivel, hasta 48
 * niveles, algo más de 4 MB. Un hilo secundario de macOS tiene 512 KB (128 KB con musl): con cinco o seis formularios
 * anidados, que son un PDF correcto, el programa se caía. Si a quien llama le queda poca, el trabajo se hace en un hilo con
 * pila de sobra, con su misma prioridad, y se le espera. Con pila suficiente no cambia nada, y el dibujo es el mismo. */

#define _GNU_SOURCE /* pthread_getattr_np */
#include "bp_internal.h"

enum { BP_PILA_PROPIA = 16 << 20 };

/* Lo que le queda por debajo de este marco al hilo que llama; 0 si no se sabe. El límite del hilo se pregunta una vez. */
static size_t bp_pila_queda(void) {
    static _Thread_local uintptr_t fondo, alto;
    const uintptr_t aqui = (uintptr_t)__builtin_frame_address(0);
    if (alto == 0) {
#if defined(__APPLE__)
        alto = (uintptr_t)pthread_get_stackaddr_np(pthread_self());
        fondo = alto - pthread_get_stacksize_np(pthread_self());
#elif defined(__linux__)
        pthread_attr_t a;
        void *base = NULL;
        size_t n = 0;
        if (pthread_getattr_np(pthread_self(), &a) == 0) {
            if (pthread_attr_getstack(&a, &base, &n) == 0) {
                fondo = (uintptr_t)base;
                alto = fondo + n;
            }
            pthread_attr_destroy(&a);
        }
#endif
    }
    /* fuera de sus límites: una corrutina, con una pila que no se sabe cuánto mide */
    return aqui > fondo && aqui <= alto ? (size_t)(aqui - fondo) : 0;
}

/* Hace f(arg) aquí o, si quedan menos de minimo bytes de pila, en un hilo propio. Si no se puede crear, aquí. */
void bp_con_pila(size_t minimo, void *(*f)(void *), void *arg) {
    pthread_attr_t a;
    pthread_t h;
    if (bp_pila_queda() < minimo && pthread_attr_init(&a) == 0) {
        const bool creado = pthread_attr_setstacksize(&a, (size_t)BP_PILA_PROPIA) == 0 && bp_hilo_crear(&h, &a, f, arg) == 0;
        pthread_attr_destroy(&a);
        if (creado) {
            pthread_join(h, NULL);
            return;
        }
    }
    f(arg);
}
