/* SPDX-License-Identifier: AGPL-3.0-only */
/* Toda reserva del motor que falla se cuenta en la página para la que trabaja el hilo (Kripta Studios). Casi todas tienen recambio, pero
 * no siempre pinta lo mismo: si a una página le ha fallado alguna, bp_render_page la repite con un hilo y, si vuelve a pasar, lo dice en
 * bp_render_incomplete. Donde el recambio da siempre los mismos píxeles se llama a (malloc)(n), con paréntesis, que no se cuenta.
 *
 * Cada página que se dibuja toma una casilla, y los hilos que crea o a los que reparte la heredan (bp_hilo_lanzar, bp_v4_lanzar). Son
 * casillas fijas, y no un puntero a la página, para que un hilo que la sobreviva no escriba donde ya no hay nada. Con más de 255 páginas
 * a la vez se comparten, y un aviso puede ser de otra. Se incluye después de las cabeceras del sistema. */
#pragma once
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

extern unsigned bp_reservas_falladas[256];      /* por casilla; con __atomic */
typedef struct bp_reserva {
    unsigned casilla; /* 0: la de todos los hilos que no trabajan para ninguna página */
    unsigned desde;   /* lo que llevaba la casilla al empezar la página */
    unsigned pagina;  /* un número distinto cada vez que se empieza una; 0 si no hay */
} bp_reserva;
extern _Thread_local bp_reserva bp_reserva_hilo;
static inline void bp_reserva_falto(void) { __atomic_add_fetch(&bp_reservas_falladas[bp_reserva_hilo.casilla], 1u, __ATOMIC_RELAXED); }
/* Quien guarda algo en el documento lo compara antes y después de construirlo: si ha cambiado, puede estar a medias, y no se guarda. */
static inline unsigned bp_reserva_faltas(void) { return __atomic_load_n(&bp_reservas_falladas[bp_reserva_hilo.casilla], __ATOMIC_RELAXED); }
/* ¿Le ha fallado ya alguna a la página de este hilo? */
static inline bool bp_reserva_a_medias(void) { return bp_reserva_hilo.casilla && bp_reserva_faltas() != bp_reserva_hilo.desde; }
/* Pone en este hilo la casilla de una página nueva y devuelve la que tenía. */
bp_reserva bp_reserva_pagina(void);
/* pthread_create, y el hilo nuevo hereda la casilla. */
int bp_hilo_lanzar(pthread_t *th, const pthread_attr_t *attr, void *(*fn)(void *), void *arg);

__attribute__((__malloc__)) static inline void *bp_malloc(size_t n) {
    void *p = malloc(n < PTRDIFF_MAX ? n : PTRDIFF_MAX); /* más no puede haber: sin el tope, GCC avisa donde cree que podría pedirse */
    if (__builtin_expect(!p, 0) && n) bp_reserva_falto();
    return p;
}
__attribute__((__malloc__)) static inline void *bp_calloc(size_t a, size_t b) {
    void *p = calloc(a, b);
    if (__builtin_expect(!p, 0) && a && b) bp_reserva_falto();
    return p;
}
static inline void *bp_realloc(void *v, size_t n) {
    void *p = realloc(v, n);
    if (__builtin_expect(!p, 0) && n) bp_reserva_falto();
    return p;
}
#undef malloc /* algunas pruebas ponen las suyas, y las de arriba ya las llaman */
#undef calloc
#undef realloc
#define malloc(n) bp_malloc(n)
#define calloc(a, b) bp_calloc(a, b)
#define realloc(p, n) bp_realloc(p, n)
