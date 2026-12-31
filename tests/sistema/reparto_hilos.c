/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del grupo de hilos (Kripta Studios, src/sistema/kripta_hilos_grupo.inc). Miles de repartos seguidos, de tareas muy cortas y
 * de números distintos: cada tarea se hace una vez, y al volver están todas acabadas. Lo mismo con cuatro hilos repartiendo a
 * la vez y con repartos dentro de una tarea, que van por hilos nuevos. Y tras un fork, donde los hilos del grupo no están, el
 * hijo reparte y acaba. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "sistema/kripta_hilos_trozos.h"
#include <stdio.h>
#include <string.h>
#if !defined(_WIN32)
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

enum { MAX = 64 };

typedef struct tarea { unsigned da, pone; int dentro; } tarea; /* sin atómicos: TSan ve si alguna se cruza */

static void *hacer(void *arg) {
    tarea *t = arg;
    unsigned x = t->da;
    for (unsigned k = 0; k < t->da % 97u; k++) x = x * 1664525u + 1013904223u;
    t->pone += x | 1u;
    if (t->dentro) {
        tarea d[3] = {{t->da + 1u, 0, 0}, {t->da + 2u, 0, 0}, {t->da + 3u, 0, 0}};
        bp_v4_lanzar(hacer, d, sizeof d[0], 3);
        for (int i = 0; i < 3; i++) if (!d[i].pone) t->pone = 0;
    }
    return NULL;
}

static unsigned toca(unsigned da) {
    unsigned x = da;
    for (unsigned k = 0; k < da % 97u; k++) x = x * 1664525u + 1013904223u;
    return x | 1u;
}

/* Los repartos que salen mal de `veces` seguidos. */
static int repartos(unsigned semilla, int veces, int dentro) {
    int mal = 0;
    for (int v = 0; v < veces; v++) {
        tarea t[MAX];
        semilla = semilla * 1103515245u + 12345u;
        const int n = 1 + (int)((semilla >> 16) % (dentro ? 6u : v % 50 ? 14u : (unsigned)MAX));
        for (int i = 0; i < n; i++) t[i] = (tarea){semilla + (unsigned)i * 7919u, 0, dentro && i % 3 == 0};
        bp_v4_lanzar(hacer, t, sizeof t[0], n);
        bool bien = true;
        for (int i = 0; i < n; i++) bien = bien && t[i].pone == toca(t[i].da);
        mal += !bien;
    }
    return mal;
}

typedef struct varios { unsigned semilla; int mal; } varios;
static void *uno_de_varios(void *arg) {
    varios *q = arg;
    q->mal = repartos(q->semilla, 1500, 0);
    return NULL;
}

/* Los trozos que cubren las filas [a, a + len), sin huecos ni repetir. */
static int bandas(void) {
    int mal = 0;
    for (int len = 1; len < 300; len++) {
        for (int nt = 1; nt <= 64; nt++) {
            const int m = bp_p_trozos_finos(len, nt);
            int sigue = 5, y0, y1;
            for (int k = 0; k < m; k++) {
                bp_p_banda(5, len, m, k, &y0, &y1);
                mal += y0 != sigue || y1 <= y0;
                sigue = y1;
            }
            mal += sigue != 5 + len || m > 2 * nt;
        }
    }
    return mal;
}

int main(void) {
    int mal = 0, k;
    if ((k = bandas())) { printf("FALLO: %d trozos mal partidos\n", k); mal++; }
    if ((k = repartos(1u, 20000, 0))) { printf("FALLO: %d repartos seguidos\n", k); mal++; }
    if ((k = repartos(2u, 300, 1))) { printf("FALLO: %d repartos con otros dentro\n", k); mal++; }
    varios q[4];
    pthread_t h[4];
    bool ok[4];
    for (int i = 0; i < 4; i++) {
        q[i] = (varios){10u + (unsigned)i, 0};
        ok[i] = pthread_create(&h[i], NULL, uno_de_varios, &q[i]) == 0;
        if (!ok[i]) uno_de_varios(&q[i]);
    }
    for (int i = 0; i < 4; i++) {
        if (ok[i]) pthread_join(h[i], NULL);
        if (q[i].mal) { printf("FALLO: %d repartos a la vez que otros\n", q[i].mal); mal++; }
    }
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define CON_TSAN 1
#endif
#endif
#if !defined(_WIN32) && !defined(__SANITIZE_THREAD__) && !defined(CON_TSAN)
    nanosleep(&(struct timespec){.tv_nsec = 50000000}, NULL); /* que los trabajadores se duerman */
    fflush(stdout);
    const pid_t hijo = fork();
    if (hijo == 0) {
        alarm(60);
        _exit(repartos(3u, 200, 0) ? 1 : 0);
    }
    int st = 0;
    if (hijo > 0 && (waitpid(hijo, &st, 0) != hijo || st != 0)) { printf("FALLO: el hijo de fork acaba con %d\n", st); mal++; }
    if ((k = repartos(4u, 200, 0))) { printf("FALLO: %d repartos del padre tras el fork\n", k); mal++; }
#endif
    printf(mal ? "reparto_hilos: MAL\n" : "reparto_hilos: bien\n");
    return mal != 0;
}
