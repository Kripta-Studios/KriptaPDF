/* SPDX-License-Identifier: AGPL-3.0-only */
/* P6/P7: reparto por trozos con contador atómico y, con KRIPTA_P6, grupo de hilos persistente
 * (Kripta Studios, 2026-12-18; paralelo_p/PLAN.md §4–§5). Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). Lo incluye src/bp_rast.c, solo con KRIPTA_P6 o KRIPTA_P7; la declaración
 * está en src/kripta_p.h.
 *
 * Exactitud: cada trozo se ejecuta una sola vez y por una sola llamada a fn; qué hilo lo hace y
 * en qué orden no está fijado, igual que en K0 (que ya ejecuta sus bandas concurrentes y, si
 * falla pthread_create, en línea). Los sitios solo reparten trabajo cuyas escrituras son
 * disjuntas entre trozos (filas o píxeles distintos) y cuyos valores no dependen del trozo.
 *
 * El grupo (P6) es de un solo reparto a la vez (trylock): una llamada anidada desde un trozo, o
 * de otro documento en otro hilo, no espera y usa la ruta por llamada. Hilos separados
 * (detached), con los atributos por defecto de pthread (la mayor de las dos pilas que usa K0;
 * en macOS coincide con los 512 KiB de bp_pthread_create_small), hasta BP_P_GRUPO_MAX - 1.
 * Viven hasta el final del proceso. La idea es la de V4P (brecha_v/fuente/src/kripta_v4_pool.inc),
 * aquí con trozos dinámicos en lugar de tareas fijas; las dos no deben activarse juntas. */
#ifndef KRIPTA_P_HILOS_INC
#define KRIPTA_P_HILOS_INC

#include <pthread.h>
#include <stdatomic.h>

#define BP_P_GRUPO_MAX 64

typedef struct bp_p_trabajo {
    bp_p_trozo_fn fn;
    void *ctx;
    int m;
    atomic_int sig;
    int cupo;          /* hilos del grupo que aún pueden unirse (P6) */
} bp_p_trabajo;

static void bp_p_correr(bp_p_trabajo *j) {
    for (;;) {
        int k = atomic_fetch_add_explicit(&j->sig, 1, memory_order_relaxed);
        if (k >= j->m) break;
        j->fn(j->ctx, k);
    }
}

static void *bp_p_hilo_llamada(void *arg) {
    bp_p_correr((bp_p_trabajo *)arg);
    return NULL;
}

/* Ruta por llamada: como K0, nt-1 hilos nuevos y el llamador. */
static void bp_p_por_llamada(bp_p_trabajo *j, int nt) {
    pthread_t th[BP_P_GRUPO_MAX];
    bool ok[BP_P_GRUPO_MAX] = {false};
    for (int t = 1; t < nt; t++) ok[t] = bp_pthread_create_small(&th[t], bp_p_hilo_llamada, j) == 0;
    bp_p_correr(j);
    for (int t = 1; t < nt; t++) if (ok[t]) pthread_join(th[t], NULL);
}

#if defined(KRIPTA_P6) && !defined(KRIPTA_V4P) /* con V4P se usa su grupo (criba_conjunta, ronda 2) */
static pthread_mutex_t bp_p_uso = PTHREAD_MUTEX_INITIALIZER;   /* un reparto a la vez */
static pthread_mutex_t bp_p_mu = PTHREAD_MUTEX_INITIALIZER;    /* estado de abajo */
static pthread_cond_t bp_p_cv_hay = PTHREAD_COND_INITIALIZER;
static pthread_cond_t bp_p_cv_fin = PTHREAD_COND_INITIALIZER;
static int bp_p_hilos;                 /* trabajadores creados */
static unsigned long bp_p_gen;         /* número de reparto */
static bp_p_trabajo *bp_p_actual;      /* NULL fuera de un reparto */
static int bp_p_dentro;                /* trabajadores dentro del reparto actual */

static void *bp_p_trabajador(void *arg) {
    unsigned long visto = (unsigned long)(uintptr_t)arg;
    pthread_mutex_lock(&bp_p_mu);
    for (;;) {
        while (bp_p_gen == visto) pthread_cond_wait(&bp_p_cv_hay, &bp_p_mu);
        visto = bp_p_gen;
        bp_p_trabajo *j = bp_p_actual;
        if (!j || j->cupo <= 0) continue;
        j->cupo--;
        bp_p_dentro++;
        pthread_mutex_unlock(&bp_p_mu);
        bp_p_correr(j);
        pthread_mutex_lock(&bp_p_mu);
        if (--bp_p_dentro == 0) pthread_cond_signal(&bp_p_cv_fin);
    }
    return NULL;
}

/* Con bp_p_mu tomado. */
static int bp_p_asegurar(int quiero) {
    if (quiero > BP_P_GRUPO_MAX - 1) quiero = BP_P_GRUPO_MAX - 1;
    while (bp_p_hilos < quiero) {
        pthread_t th;
        if (pthread_create(&th, NULL, bp_p_trabajador, (void *)(uintptr_t)bp_p_gen) != 0) break;
        pthread_detach(th);
        bp_p_hilos++;
    }
    return bp_p_hilos;
}
#endif

void bp_p_repartir(bp_p_trozo_fn fn, void *ctx, int m, int nt) {
    if (m <= 0) return;
    if (nt > m) nt = m;
    if (nt > BP_P_GRUPO_MAX) nt = BP_P_GRUPO_MAX;
    bp_p_trabajo j;
    j.fn = fn;
    j.ctx = ctx;
    j.m = m;
    atomic_init(&j.sig, 0);
    j.cupo = 0;
    if (nt <= 1) {
        bp_p_correr(&j);
        return;
    }
#if defined(KRIPTA_P6) && defined(KRIPTA_V4P)
    /* P6/P7 + V4P (criba_conjunta/ensamblar_c65.py): un solo grupo persistente, el de V4P. Las nt tareas reciben el
     * mismo trabajo (tam = 0) y toman trozos del mismo contador atómico: cada trozo una sola vez, como arriba. Si el
     * grupo está ocupado (llamada anidada u otro hilo), bp_v4_lanzar hace la ruta de K0 (un hilo por tarea). */
    bp_v4_lanzar(bp_p_hilo_llamada, &j, 0, nt);
    return;
#endif
#if defined(KRIPTA_P6) && !defined(KRIPTA_V4P)
    if (pthread_mutex_trylock(&bp_p_uso) == 0) {
        pthread_mutex_lock(&bp_p_mu);
        int hay = bp_p_asegurar(nt - 1);
        if (hay > 0) {
            j.cupo = nt - 1;
            bp_p_actual = &j;
            bp_p_gen++;
            for (int k = 0; k < nt - 1 && k < hay; k++) pthread_cond_signal(&bp_p_cv_hay);
            pthread_mutex_unlock(&bp_p_mu);
            bp_p_correr(&j);               /* el llamador también toma trozos */
            pthread_mutex_lock(&bp_p_mu);
            bp_p_actual = NULL;            /* nadie más entra en este reparto */
            while (bp_p_dentro > 0) pthread_cond_wait(&bp_p_cv_fin, &bp_p_mu);
            pthread_mutex_unlock(&bp_p_mu);
            pthread_mutex_unlock(&bp_p_uso);
            return;
        }
        pthread_mutex_unlock(&bp_p_mu);
        pthread_mutex_unlock(&bp_p_uso);
    }
#endif
    bp_p_por_llamada(&j, nt);
}

#endif /* KRIPTA_P_HILOS_INC */
