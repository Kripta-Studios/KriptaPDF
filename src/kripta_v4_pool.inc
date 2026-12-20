/* SPDX-License-Identifier: AGPL-3.0-only */
/* V4P (Kripta Studios, 2026-12-18; brecha_v/PLAN.md §4): grupo de hilos persistente.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/bp_rast.c lo incluye solo con
 * KRIPTA_V4P; las demás unidades lo usan a través de src/kripta_v4.h.
 *
 * K0 crea y une un pthread por tarea en cada reparto por filas (composición de grupos, conversión
 * a u8, rellenos por bandas, sombreados, patrones...): K50 P2 contó 210 creaciones por página en
 * Fractal. Aquí los hilos se crean una vez por proceso, la primera vez que hacen falta, y se
 * reutilizan. Las tareas son las mismas estructuras que arma K0, con la misma partición: solo cambia
 * qué hilo del sistema ejecuta cada una. Como K0 ya las ejecuta concurrentes y en cualquier orden
 * (y en línea cuando falla pthread_create), cualquier resultado de V4P es uno que K0 puede dar.
 *
 * Exclusión: un único reparto a la vez (trylock). Una llamada anidada (desde una tarea) o
 * concurrente (otro documento en otro hilo) no espera: usa la ruta de K0 tal cual.
 * Hilos: separados (detached), con los atributos por defecto de la plataforma (la pila de
 * pthread_create(NULL), la mayor de las dos que usa K0: en macOS coincide con los 512 KiB de
 * bp_pthread_create_small), hasta BP_V4P_MAX. La ruta de reserva también usa los atributos por
 * defecto. Viven hasta el final del proceso (no hay destructor de biblioteca en K0). */
#ifndef BP_V4P_INC
#define BP_V4P_INC

#include <pthread.h>

#define BP_V4P_MAX 64

static pthread_mutex_t bp_v4p_uso = PTHREAD_MUTEX_INITIALIZER; /* un reparto a la vez */
static pthread_mutex_t bp_v4p_mu = PTHREAD_MUTEX_INITIALIZER;  /* estado de abajo */
static pthread_cond_t bp_v4p_cv_hay = PTHREAD_COND_INITIALIZER;
static pthread_cond_t bp_v4p_cv_fin = PTHREAD_COND_INITIALIZER;
static int bp_v4p_hilos;              /* trabajadores creados */
static unsigned long bp_v4p_gen;      /* número de reparto */
static void *(*bp_v4p_fn)(void *);
static char *bp_v4p_base;
static size_t bp_v4p_tam;
static int bp_v4p_n, bp_v4p_sig, bp_v4p_pend;

static void *bp_v4p_trabajador(void *arg) {
    unsigned long visto = (unsigned long)(uintptr_t)arg;
    pthread_mutex_lock(&bp_v4p_mu);
    for (;;) {
        while (bp_v4p_gen == visto) pthread_cond_wait(&bp_v4p_cv_hay, &bp_v4p_mu);
        visto = bp_v4p_gen;
        while (bp_v4p_sig < bp_v4p_n) {
            int i = bp_v4p_sig++;
            void *(*fn)(void *) = bp_v4p_fn;
            void *a = bp_v4p_base + (size_t)i * bp_v4p_tam;
            pthread_mutex_unlock(&bp_v4p_mu);
            fn(a);
            pthread_mutex_lock(&bp_v4p_mu);
            if (--bp_v4p_pend == 0) pthread_cond_signal(&bp_v4p_cv_fin);
        }
    }
    return NULL;
}

/* Ruta de K0, la de los sitios de llamada: tareas 1..n-1 en hilos nuevos (en línea si falla la
 * creación) y la tarea 0 en el llamador. */
static void bp_v4p_k0(void *(*fn)(void *), char *base, size_t tam, int n) {
    pthread_t th[BP_V4P_MAX];
    bool ok[BP_V4P_MAX] = {0};
    for (int i = 1; i < n; i++) {
        if (pthread_create(&th[i], NULL, fn, base + (size_t)i * tam) == 0) {
            ok[i] = true;
        } else {
            fn(base + (size_t)i * tam);
        }
    }
    fn(base);
    for (int i = 1; i < n; i++) {
        if (ok[i]) pthread_join(th[i], NULL);
    }
}

/* Con bp_v4p_mu tomado. Devuelve cuántos trabajadores hay (puede quedarse corto). */
static int bp_v4p_asegurar(int quiero) {
    if (quiero > BP_V4P_MAX - 1) quiero = BP_V4P_MAX - 1;
    while (bp_v4p_hilos < quiero) {
        pthread_t th;
        int rc = pthread_create(&th, NULL, bp_v4p_trabajador, (void *)(uintptr_t)bp_v4p_gen);
        if (rc != 0) break;
        pthread_detach(th);
        bp_v4p_hilos++;
    }
    return bp_v4p_hilos;
}

void bp_v4_lanzar(void *(*fn)(void *), void *base, size_t tam, int n) {
    char *b = (char *)base;
    if (n <= 0) return;
    if (n > BP_V4P_MAX) n = BP_V4P_MAX; /* los sitios ya acotan a 64 */
    if (n == 1) {
        fn(b);
        return;
    }
    if (pthread_mutex_trylock(&bp_v4p_uso) != 0) {
        bp_v4p_k0(fn, b, tam, n);
        return;
    }
    pthread_mutex_lock(&bp_v4p_mu);
    if (bp_v4p_asegurar(n - 1) <= 0) {
        pthread_mutex_unlock(&bp_v4p_mu);
        pthread_mutex_unlock(&bp_v4p_uso);
        bp_v4p_k0(fn, b, tam, n);
        return;
    }
    bp_v4p_fn = fn;
    bp_v4p_base = b;
    bp_v4p_tam = tam;
    bp_v4p_n = n;
    bp_v4p_sig = 0;
    bp_v4p_pend = n;
    bp_v4p_gen++;
    /* Se despiertan n-1 trabajadores, no todos: el que despierte sin tarea vuelve a esperar, y el
     * llamador también toma tareas, así que el reparto avanza aunque no despierte ninguno. */
    for (int k = 1; k < n && k <= bp_v4p_hilos; k++) pthread_cond_signal(&bp_v4p_cv_hay);
    while (bp_v4p_sig < bp_v4p_n) { /* el llamador también toma tareas */
        int i = bp_v4p_sig++;
        pthread_mutex_unlock(&bp_v4p_mu);
        fn(b + (size_t)i * tam);
        pthread_mutex_lock(&bp_v4p_mu);
        bp_v4p_pend--;
    }
    while (bp_v4p_pend > 0) pthread_cond_wait(&bp_v4p_cv_fin, &bp_v4p_mu);
    pthread_mutex_unlock(&bp_v4p_mu);
    pthread_mutex_unlock(&bp_v4p_uso);
}

typedef struct bp_v4p_fondo {
    float *rgba;
    size_t i0, i1;
    float bg[4];
} bp_v4p_fondo;

static void *bp_v4p_fondo_tarea(void *arg) {
    bp_v4p_fondo *f = (bp_v4p_fondo *)arg;
    float *p = f->rgba;
    for (size_t i = f->i0; i < f->i1; i++) {
        p[i * 4u + 0u] = f->bg[0];
        p[i * 4u + 1u] = f->bg[1];
        p[i * 4u + 2u] = f->bg[2];
        p[i * 4u + 3u] = f->bg[3];
    }
    return NULL;
}

#if defined(KRIPTA_FIJO_FONDO)
/* FIJO FONDO (fijo_f1, 2026-12-19): el fondo por trozos de KRIPTA_FIJO_FONDO_PX píxeles que toma el primer hilo libre
 * (contador atómico), en vez de un tramo fijo por hilo: un hilo en un núcleo lento no retrasa al resto. Cada píxel
 * recibe el mismo valor: mismos píxeles. */
#ifndef KRIPTA_FIJO_FONDO_PX
#define KRIPTA_FIJO_FONDO_PX 16384u
#endif
typedef struct bp_fijo_fondo { float *rgba; size_t npx; float bg[4]; int m; int sig; } bp_fijo_fondo;
static void *bp_fijo_fondo_tarea(void *arg) {
    bp_fijo_fondo *f = (bp_fijo_fondo *)arg;
    for (;;) {
        int k = __atomic_fetch_add(&f->sig, 1, __ATOMIC_RELAXED);
        if (k >= f->m) break;
        size_t a = (size_t)k * KRIPTA_FIJO_FONDO_PX, z = a + KRIPTA_FIJO_FONDO_PX > f->npx ? f->npx : a + KRIPTA_FIJO_FONDO_PX;
        float *p = f->rgba;
        for (size_t i = a; i < z; i++) {
            p[i * 4u + 0u] = f->bg[0];
            p[i * 4u + 1u] = f->bg[1];
            p[i * 4u + 2u] = f->bg[2];
            p[i * 4u + 3u] = f->bg[3];
        }
    }
    return NULL;
}
#endif

/* Mismos valores en las mismas posiciones que el bucle serie de bp_render_page. */
void bp_v4_rellenar_fondo(float *rgba, size_t npx, const float bg[4], int num_threads) {
#if defined(KRIPTA_FIJO_FONDO)
    if (num_threads >= 2 && npx >= 262144u) {
        bp_fijo_fondo ff;
        ff.rgba = rgba;
        ff.npx = npx;
        memcpy(ff.bg, bg, sizeof(ff.bg));
        ff.m = (int)((npx + KRIPTA_FIJO_FONDO_PX - 1u) / KRIPTA_FIJO_FONDO_PX);
        ff.sig = 0;
        bp_v4_lanzar(bp_fijo_fondo_tarea, &ff, 0, num_threads > 16 ? 16 : num_threads);
        return;
    }
#endif
    int nt = num_threads > 16 ? 16 : num_threads;
    if (nt < 2 || npx < 262144u) nt = 1;
    bp_v4p_fondo t[16];
    size_t trozo = (npx + (size_t)nt - 1u) / (size_t)nt;
    int n = 0;
    for (int k = 0; k < nt; k++) {
        size_t a = (size_t)k * trozo;
        if (a >= npx) break;
        size_t z = a + trozo > npx ? npx : a + trozo;
        t[n].rgba = rgba;
        t[n].i0 = a;
        t[n].i1 = z;
        memcpy(t[n].bg, bg, sizeof(t[n].bg));
        n++;
    }
    if (n == 0) return;
    bp_v4_lanzar(bp_v4p_fondo_tarea, t, sizeof(t[0]), n);
}

#endif /* BP_V4P_INC */
