/* SPDX-License-Identifier: AGPL-3.0-only */
/* P6: reparto por trozos con contador atómico sobre el grupo de hilos persistente de V4P
 * (Kripta Studios, 2026-12-18). Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). Lo incluye src/bp_rast.c, solo con KRIPTA_P6; la declaración
 * está en src/kripta_p.h.
 *
 * Exactitud: cada trozo se ejecuta una sola vez y por una sola llamada a fn; qué hilo lo hace y
 * en qué orden no está fijado, igual que en K0 (que ya ejecuta sus bandas concurrentes y, si
 * falla pthread_create, en línea). Los sitios solo reparten trabajo cuyas escrituras son
 * disjuntas entre trozos (filas o píxeles distintos) y cuyos valores no dependen del trozo.
 *
 * Las nt tareas de bp_v4_lanzar reciben el mismo trabajo y toman trozos del mismo contador. */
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
    /* P6 + V4P: un solo grupo persistente, el de V4P. Las nt tareas reciben el
     * mismo trabajo (tam = 0) y toman trozos del mismo contador atómico: cada trozo una sola vez, como arriba. Si el
     * grupo está ocupado (llamada anidada u otro hilo), bp_v4_lanzar hace la ruta de K0 (un hilo por tarea). */
    bp_v4_lanzar(bp_p_hilo_llamada, &j, 0, nt);
    return;
#endif
    bp_p_por_llamada(&j, nt);
}

#endif /* KRIPTA_P_HILOS_INC */
