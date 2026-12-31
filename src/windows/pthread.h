/* SPDX-License-Identifier: AGPL-3.0-only */
/* Los hilos POSIX que usa KriptaPDF, sobre los cerrojos y las condiciones de Windows (Kripta Studios). Son una palabra cada
 * uno, no reservan nada y no hacen falta más bibliotecas que las del sistema. Solo está lo que usan el motor y el lector;
 * los cerrojos no son recursivos. En Windows, src/windows va delante en la ruta de cabeceras y esta sustituye a la de
 * winpthreads. No incluye windows.h: sus macros chocan con nombres corrientes. */
#ifndef KRIPTA_PTHREAD_WINDOWS_H
#define KRIPTA_PTHREAD_WINDOWS_H

#include <errno.h>
#include <stddef.h>
#include <time.h>

typedef struct kw_hilo *pthread_t;
typedef struct { void *cerrojo; } pthread_mutex_t;               /* SRWLOCK */
typedef struct { void *condicion; int monotona; } pthread_cond_t; /* CONDITION_VARIABLE */
typedef struct { void *una; } pthread_once_t;                    /* INIT_ONCE */
typedef struct { size_t pila; } pthread_attr_t;
typedef struct { int monotona; } pthread_condattr_t;
typedef int pthread_mutexattr_t;

#define PTHREAD_MUTEX_INITIALIZER {NULL}
#define PTHREAD_COND_INITIALIZER {NULL, 0}
#define PTHREAD_ONCE_INIT {NULL}

/* Con otro nombre al enlazar: libgcc arrastra la biblioteca winpthreads, que trae las suyas, y no tienen que mezclarse. */
#define pthread_mutex_lock kw_pthread_mutex_lock
#define pthread_mutex_trylock kw_pthread_mutex_trylock
#define pthread_mutex_unlock kw_pthread_mutex_unlock
#define pthread_cond_wait kw_pthread_cond_wait
#define pthread_cond_timedwait kw_pthread_cond_timedwait
#define pthread_cond_signal kw_pthread_cond_signal
#define pthread_cond_broadcast kw_pthread_cond_broadcast
#define pthread_once kw_pthread_once
#define pthread_create kw_pthread_create
#define pthread_join kw_pthread_join
#define pthread_detach kw_pthread_detach
#define pthread_self kw_pthread_self

int pthread_mutex_lock(pthread_mutex_t *m);
int pthread_mutex_trylock(pthread_mutex_t *m);
int pthread_mutex_unlock(pthread_mutex_t *m);
int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m);
int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *hasta);
int pthread_cond_signal(pthread_cond_t *c);
int pthread_cond_broadcast(pthread_cond_t *c);
int pthread_once(pthread_once_t *o, void (*fn)(void));

/* La pila, si no se pide otra, reserva 8 MiB, como en Linux: solo ocupa lo que se usa. */
int pthread_create(pthread_t *h, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
int pthread_join(pthread_t h, void **valor);
int pthread_detach(pthread_t h);
pthread_t pthread_self(void);

static inline int pthread_equal(pthread_t a, pthread_t b) { return a == b; }
static inline int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a) { (void)a; m->cerrojo = NULL; return 0; }
static inline int pthread_mutex_destroy(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_condattr_init(pthread_condattr_t *a) { a->monotona = 0; return 0; }
static inline int pthread_condattr_destroy(pthread_condattr_t *a) { (void)a; return 0; }
static inline int pthread_condattr_setclock(pthread_condattr_t *a, clockid_t r) { a->monotona = r == CLOCK_MONOTONIC; return 0; }
static inline int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *a) {
    c->condicion = NULL;
    c->monotona = a ? a->monotona : 0;
    return 0;
}
static inline int pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }
static inline int pthread_attr_init(pthread_attr_t *a) { a->pila = 0; return 0; }
static inline int pthread_attr_destroy(pthread_attr_t *a) { (void)a; return 0; }
static inline int pthread_attr_setstacksize(pthread_attr_t *a, size_t n) { a->pila = n; return 0; }
static inline int pthread_atfork(void (*antes)(void), void (*padre)(void), void (*hijo)(void)) { (void)antes; (void)padre; (void)hijo; return 0; } /* no hay fork */

#endif
