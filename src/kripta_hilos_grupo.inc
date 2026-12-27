/* SPDX-License-Identifier: AGPL-3.0-only */
/* V4P (Kripta Studios, 2026-12-18): grupo de hilos persistente.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/bp_rast.c lo incluye solo con
 * KRIPTA_V4P; las demás unidades lo usan a través de src/kripta_hilos.h.
 *
 * K0 crea y une un pthread por tarea en cada reparto por filas (composición de grupos, conversión
 * a u8, rellenos por bandas, sombreados, patrones...), y una página puede tener cientos. Aquí los
 * hilos se crean una vez por proceso, la primera vez que hacen falta, y se reutilizan. Las tareas son las mismas
 * estructuras que arma K0, con la misma partición: solo cambia qué hilo del sistema ejecuta cada una. Como K0 ya las
 * ejecuta concurrentes y en cualquier orden (y en línea cuando falla pthread_create), cualquier resultado de V4P es uno
 * que K0 puede dar.
 *
 * Exclusión: un único reparto a la vez (trylock). Una llamada anidada (desde una tarea) o
 * concurrente (otro documento en otro hilo) no espera: usa la ruta de K0 tal cual.
 * Arranque y aviso en cadena (Linux): el llamador crea un trabajador y despierta a dos como mucho;
 * cada trabajador crea otros dos al arrancar y, al despertar y tomar una tarea, avisa a otros dos.
 * Crear o despertar un hilo es allí una llamada al sistema de decenas de microsegundos, y todas
 * seguidas desde el llamador pueden costar más que el propio trabajo. Donde son baratas (macOS)
 * las hace todas el llamador, que es lo más rápido.
 * Hilos: separados (detached), con los atributos por defecto de la plataforma (la pila de
 * pthread_create(NULL), la mayor de las dos que usa K0: en macOS coincide con los 512 KiB de
 * bp_pthread_create_small), hasta BP_V4P_MAX. La ruta de reserva también usa los atributos por
 * defecto. Viven hasta el final del proceso (no hay destructor de biblioteca en K0). */
#ifndef BP_V4P_INC
#define BP_V4P_INC

#include <pthread.h>

#define BP_V4P_MAX 64
/* A cuántos trabajadores despierta el llamador en cada reparto, y cuántos crea y despierta cada trabajador
 * (0: sin cadena, el llamador crea y despierta a todos). */
#if defined(__linux__)
#define BP_V4P_LLAMADOR 2
#define BP_V4P_CADENA 2
#else
#define BP_V4P_LLAMADOR BP_V4P_MAX
#define BP_V4P_CADENA 0
#endif

static pthread_mutex_t bp_v4p_uso = PTHREAD_MUTEX_INITIALIZER; /* un reparto a la vez */
static pthread_mutex_t bp_v4p_mu = PTHREAD_MUTEX_INITIALIZER;  /* estado de abajo */
static pthread_cond_t bp_v4p_cv_hay = PTHREAD_COND_INITIALIZER;
static pthread_cond_t bp_v4p_cv_fin = PTHREAD_COND_INITIALIZER;
static int bp_v4p_hilos;              /* trabajadores creados */
static int bp_v4p_quiero;             /* trabajadores pedidos: los que faltan se crean en cadena */
static int bp_v4p_dormidos;           /* trabajadores esperando en bp_v4p_cv_hay */
static void *(*bp_v4p_fn)(void *);
static char *bp_v4p_base;
static size_t bp_v4p_tam;
static int bp_v4p_n, bp_v4p_sig, bp_v4p_pend;
static bp_reserva bp_v4p_reserva; /* la página de quien reparte (kripta_reserva.h) */
static int bp_v4p_clase;              /* prioridad del hilo que reparte (bp_hilo_clase) */

static void *bp_v4p_trabajador(void *arg);

/* Con bp_v4p_mu tomado (lo suelta mientras crea). Crea hasta `tope` trabajadores de los que falten para
 * llegar a bp_v4p_quiero; si pthread_create falla, deja de pedir más. */
static void bp_v4p_crecer(int tope) {
    while (tope-- > 0 && bp_v4p_hilos < bp_v4p_quiero) {
        pthread_t th;
        bp_v4p_hilos++;
        pthread_mutex_unlock(&bp_v4p_mu);
        int rc = bp_hilo_crear(&th, NULL, bp_v4p_trabajador, NULL);
        if (rc == 0) pthread_detach(th);
        pthread_mutex_lock(&bp_v4p_mu);
        if (rc != 0) {
            bp_v4p_hilos--;
            bp_v4p_quiero = bp_v4p_hilos;
        }
    }
}

/* Con bp_v4p_mu tomado: a cuántos dormidos conviene despertar, `tope` como mucho, cuando quedan tareas sin
 * tomar. El llamador avisa una vez por reparto y, con cadena, cada trabajador una vez al despertar: el aviso
 * se propaga en árbol y nadie paga n despertares seguidos. */
static int bp_v4p_avisos(int tope) {
    int libres = bp_v4p_n - bp_v4p_sig;
    int k = libres < bp_v4p_dormidos ? libres : bp_v4p_dormidos;
    return k > tope ? tope : k;
}

static void *bp_v4p_trabajador(void *arg) {
    (void)arg;
    pthread_mutex_lock(&bp_v4p_mu);
    bp_v4p_crecer(BP_V4P_CADENA);
    for (;;) {
        bool despierta = false;
        while (bp_v4p_sig >= bp_v4p_n) {
            bp_v4p_dormidos++;
            pthread_cond_wait(&bp_v4p_cv_hay, &bp_v4p_mu);
            bp_v4p_dormidos--;
            despierta = true;
        }
        int i = bp_v4p_sig++;
        void *(*fn)(void *) = bp_v4p_fn;
        void *a = bp_v4p_base + (size_t)i * bp_v4p_tam;
        int avisos = despierta ? bp_v4p_avisos(BP_V4P_CADENA) : 0;
        const int pide = bp_v4p_clase;
        bp_reserva_hilo = bp_v4p_reserva;
        pthread_mutex_unlock(&bp_v4p_mu);
        while (avisos-- > 0) pthread_cond_signal(&bp_v4p_cv_hay);
        /* Cada reparto corre con la prioridad de quien lo pide, sea más alta o más baja. Se mira la que tiene el hilo: una
         * tarea anterior puede haberla subido (kp16_qos_alta). */
        if (pide != bp_hilo_clase()) bp_hilo_poner_clase(pide);
        fn(a);
        pthread_mutex_lock(&bp_v4p_mu);
        if (--bp_v4p_pend == 0) pthread_cond_signal(&bp_v4p_cv_fin);
    }
    return NULL;
}

/* Ruta de K0, la de los sitios de llamada: tareas 1..n-1 en hilos nuevos (en línea si falla la
 * creación) y la tarea 0 en el llamador. */
static void bp_v4p_k0(void *(*fn)(void *), char *base, size_t tam, int n) {
    pthread_t th[BP_V4P_MAX];
    bool ok[BP_V4P_MAX] = {0};
    for (int i = 1; i < n; i++) {
        if (bp_hilo_crear(&th[i], NULL, fn, base + (size_t)i * tam) == 0) {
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

/* Con bp_v4p_mu tomado. Pide `quiero` trabajadores. Con cadena crea solo el primero que falte y los demás los
 * crean los propios trabajadores al arrancar, para que el llamador no pague todas las creaciones; sin ella
 * los crea todos. Devuelve cuántos hay ya (puede quedarse corto). */
static int bp_v4p_asegurar(int quiero) {
    if (quiero > BP_V4P_MAX - 1) quiero = BP_V4P_MAX - 1;
    if (bp_v4p_quiero < quiero) bp_v4p_quiero = quiero;
    bp_v4p_crecer(BP_V4P_CADENA ? 1 : BP_V4P_MAX);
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
    const int clase = bp_hilo_clase();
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
    bp_v4p_clase = clase;
    bp_v4p_reserva = bp_reserva_hilo;
    bp_v4p_fn = fn;
    bp_v4p_base = b;
    bp_v4p_tam = tam;
    bp_v4p_pend = n;
    bp_v4p_sig = 0;
    bp_v4p_n = n;
    int avisos = -1;
    while (bp_v4p_sig < bp_v4p_n) { /* el llamador también toma tareas */
        int i = bp_v4p_sig++;
        if (avisos < 0) avisos = bp_v4p_avisos(BP_V4P_LLAMADOR);
        pthread_mutex_unlock(&bp_v4p_mu);
        for (; avisos > 0; avisos--) pthread_cond_signal(&bp_v4p_cv_hay);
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

/* Mismos valores en las mismas posiciones que el bucle serie de bp_render_page. */
void bp_v4_rellenar_fondo(float *rgba, size_t npx, const float bg[4], int num_threads) {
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
