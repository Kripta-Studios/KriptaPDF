/* SPDX-License-Identifier: AGPL-3.0-only */
/* pthread.h de esta carpeta sobre Windows (Kripta Studios). clock_gettime es la del compilador: mingw-w64 con hilos POSIX. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include "pthread.h"

_Static_assert(sizeof(pthread_mutex_t) == sizeof(SRWLOCK), "SRWLOCK es un puntero");
_Static_assert(sizeof(((pthread_cond_t *)0)->condicion) == sizeof(CONDITION_VARIABLE), "CONDITION_VARIABLE es un puntero");
_Static_assert(sizeof(pthread_once_t) == sizeof(INIT_ONCE), "INIT_ONCE es un puntero");

#define PILA ((size_t)8 << 20)

struct kw_hilo {
    HANDLE h;
    void *(*fn)(void *);
    void *arg, *valor;
    atomic_int quedan; /* el que lo creó y él mismo: el último que lo suelta lo libera */
};

int pthread_mutex_lock(pthread_mutex_t *m) { AcquireSRWLockExclusive((PSRWLOCK)m); return 0; }
int pthread_mutex_trylock(pthread_mutex_t *m) { return TryAcquireSRWLockExclusive((PSRWLOCK)m) ? 0 : EBUSY; }
int pthread_mutex_unlock(pthread_mutex_t *m) { ReleaseSRWLockExclusive((PSRWLOCK)m); return 0; }

int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) {
    SleepConditionVariableSRW((PCONDITION_VARIABLE)&c->condicion, (PSRWLOCK)m, INFINITE, 0);
    return 0;
}

int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *hasta) {
    struct timespec t;
    clock_gettime(c->monotona ? CLOCK_MONOTONIC : CLOCK_REALTIME, &t);
    const double ms = (double)(hasta->tv_sec - t.tv_sec) * 1e3 + (double)(hasta->tv_nsec - t.tv_nsec) * 1e-6;
    const DWORD espera = ms <= 0.0 ? 0 : ms >= 1e9 ? 1000000000u : (DWORD)ms + 1u; /* hacia arriba: nunca vuelve antes */
    return SleepConditionVariableSRW((PCONDITION_VARIABLE)&c->condicion, (PSRWLOCK)m, espera, 0) ? 0 : ETIMEDOUT;
}

int pthread_cond_signal(pthread_cond_t *c) { WakeConditionVariable((PCONDITION_VARIABLE)&c->condicion); return 0; }
int pthread_cond_broadcast(pthread_cond_t *c) { WakeAllConditionVariable((PCONDITION_VARIABLE)&c->condicion); return 0; }

static BOOL CALLBACK una_vez(PINIT_ONCE o, void *fn, void **nada) {
    (void)o;
    (void)nada;
    (*(void (**)(void))fn)();
    return TRUE;
}
int pthread_once(pthread_once_t *o, void (*fn)(void)) {
    return InitOnceExecuteOnce((PINIT_ONCE)o, una_vez, &fn, NULL) ? 0 : EINVAL;
}

static void soltar(struct kw_hilo *t) {
    if (atomic_fetch_sub(&t->quedan, 1) == 1) free(t);
}

/* Cada hilo, el suyo. En los que no ha creado pthread_create, su número, que nunca es una dirección válida. */
static DWORD yo = TLS_OUT_OF_INDEXES;
static INIT_ONCE yo_una = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK yo_crear(PINIT_ONCE o, void *a, void **b) {
    (void)o, (void)a, (void)b;
    yo = TlsAlloc();
    return TRUE;
}
pthread_t pthread_self(void) {
    InitOnceExecuteOnce(&yo_una, yo_crear, NULL, NULL);
    struct kw_hilo *t = yo == TLS_OUT_OF_INDEXES ? NULL : TlsGetValue(yo);
    return t ? t : (struct kw_hilo *)(uintptr_t)GetCurrentThreadId();
}

static unsigned __stdcall correr(void *arg) {
    struct kw_hilo *t = arg;
    if (yo != TLS_OUT_OF_INDEXES) TlsSetValue(yo, t);
    t->valor = t->fn(t->arg);
    soltar(t);
    return 0;
}

int pthread_create(pthread_t *h, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
    InitOnceExecuteOnce(&yo_una, yo_crear, NULL, NULL);
    struct kw_hilo *t = malloc(sizeof(*t));
    if (!t) return EAGAIN;
    t->fn = fn;
    t->arg = arg;
    t->valor = NULL;
    atomic_init(&t->quedan, 2);
    const size_t pila = a && a->pila ? a->pila : PILA;
    /* Parado hasta que t->h y *h estén puestos: como en POSIX, el hilo nuevo puede leer *h si quien lo crea lo publica. */
    t->h = (HANDLE)_beginthreadex(NULL, pila > UINT32_MAX ? UINT32_MAX : (unsigned)pila, correr, t,
                                  STACK_SIZE_PARAM_IS_A_RESERVATION | CREATE_SUSPENDED, NULL);
    if (!t->h) {
        free(t);
        return EAGAIN;
    }
    *h = t;
    ResumeThread(t->h);
    return 0;
}

int pthread_join(pthread_t t, void **valor) {
    WaitForSingleObject(t->h, INFINITE);
    if (valor) *valor = t->valor;
    CloseHandle(t->h);
    soltar(t);
    return 0;
}

int pthread_detach(pthread_t t) {
    CloseHandle(t->h);
    soltar(t);
    return 0;
}
