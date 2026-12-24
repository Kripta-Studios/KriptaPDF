/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la prioridad de los hilos (Kripta Studios). En macOS pthread_create no pasa la clase QoS del que llama: los
 * hilos del motor tienen que tomarla de él, también los del grupo persistente, que se crean una vez y sirven a repartos de
 * hilos con prioridades distintas, y un reparto dentro de otro. En los demás sistemas solo comprueba que cada tarea se hace
 * una vez. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include <stdio.h>
#include <time.h>

enum { TAREAS = 12 };

typedef struct tarea { int clase, veces, dentro, sube; pthread_t hilo; } tarea;

static void *hacer(void *arg) {
    tarea *t = arg;
    t->clase = bp_hilo_clase();
    t->hilo = pthread_self();
    t->veces++;
    nanosleep(&(struct timespec){.tv_nsec = 3000000}, NULL); /* para que ninguno haga todas */
    if (t->sube) kp16_qos_alta(); /* como las funciones PostScript grandes: no puede quedarse así */
    if (t->dentro) {
        t->dentro = 0;
        tarea d[3] = {{0}};
        bp_v4_lanzar(hacer, d, sizeof d[0], 3); /* el grupo está ocupado: hilos nuevos */
        for (int i = 0; i < 3; i++) if (d[i].veces != 1 || d[i].clase != t->clase) t->veces = 100;
    }
    return NULL;
}

static int mal;

static void probar(const char *que, int clase, int dentro, int sube) {
    bp_hilo_poner_clase(clase);
    const int mia = bp_hilo_clase();
    if (mia != clase) { printf("FALLO: %s: este hilo no toma la clase %d (tiene %d)\n", que, clase, mia); mal++; }
    tarea t[TAREAS] = {{0}};
    for (int i = 0; i < TAREAS; i++) {
        t[i].dentro = dentro;
        t[i].sube = sube;
    }
    bp_v4_lanzar(hacer, t, sizeof t[0], TAREAS);
    int otros = 0, distintos = 0;
    for (int i = 0; i < TAREAS; i++) {
        otros += !pthread_equal(t[i].hilo, pthread_self());
        distintos += t[i].clase != mia;
        if (t[i].veces != 1) { printf("FALLO: %s: la tarea %d, %d veces\n", que, i, t[i].veces); mal++; }
    }
    bp_hilo_poner_clase(clase); /* también este hace tareas, y alguna la sube */
    tarea suelta = {0};
    pthread_t h;
    if (bp_pthread_create_small(&h, hacer, &suelta) == 0) {
        pthread_join(h, NULL);
        distintos += suelta.clase != mia;
    }
    printf("%s: %d de %d tareas en otros hilos, %d con otra prioridad\n", que, otros, TAREAS, distintos);
    if (distintos) { printf("FALLO: %s: hilos con otra prioridad\n", que); mal++; }
}

int main(void) {
#if defined(__APPLE__)
    const int alta = QOS_CLASS_USER_INITIATED, baja = QOS_CLASS_UTILITY, normal = QOS_CLASS_DEFAULT;
#else
    const int alta = 0, baja = 0, normal = 0;
#endif
    probar("alta", alta, 0, 0);
    probar("baja", baja, 0, 1);
    probar("baja, detrás de tareas que suben la suya", baja, 0, 0);
    probar("alta otra vez, con repartos dentro", alta, 1, 0);
    probar("normal", normal, 0, 0);
    return mal != 0;
}
