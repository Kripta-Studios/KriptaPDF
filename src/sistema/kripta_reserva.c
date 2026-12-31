/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las casillas de kripta_reserva.h y el hilo que hereda la de quien lo crea (Kripta Studios). */
#include "kripta_profile.h"
#include "sistema/kripta_reserva.h"

unsigned bp_reservas_falladas[256];
_Thread_local bp_reserva bp_reserva_hilo;
bp_reserva bp_reserva_pagina(void) {
    static unsigned van;
    unsigned n;
    do n = __atomic_add_fetch(&van, 1u, __ATOMIC_RELAXED);
    while (n == 0u);
    const bp_reserva antes = bp_reserva_hilo;
    bp_reserva_hilo.casilla = 1u + n % 255u;
    bp_reserva_hilo.pagina = n;
    bp_reserva_hilo.desde = bp_reserva_faltas();
    return antes;
}

typedef struct { void *(*fn)(void *); void *arg; bp_reserva reserva; } bp_hilo_encargo;
static void *bp_hilo_encargado(void *v) {
    const bp_hilo_encargo e = *(bp_hilo_encargo *)v;
    free(v);
    bp_reserva_hilo = e.reserva;
    return e.fn(e.arg);
}

int bp_hilo_lanzar(pthread_t *th, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
    bp_hilo_encargo *e = bp_reserva_hilo.casilla ? (bp_hilo_encargo *)malloc(sizeof(*e)) : NULL;
    if (!e) return pthread_create(th, attr, fn, arg); /* si faltaba memoria, ya está contado */
    *e = (bp_hilo_encargo){fn, arg, bp_reserva_hilo};
    const int rc = pthread_create(th, attr, bp_hilo_encargado, e);
    if (rc != 0) free(e);
    return rc;
}
