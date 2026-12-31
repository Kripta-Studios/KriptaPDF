/* SPDX-License-Identifier: AGPL-3.0-only */
/* V4P (Kripta Studios, 2026-12-18): grupo de hilos persistente.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/dibujo/bp_rast.c lo incluye solo con
 * KRIPTA_V4P; las demás unidades lo usan a través de src/sistema/kripta_hilos.h.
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
 * las hace todas el llamador, que es lo más rápido, y las tareas se toman sin mutex (más abajo).
 * Hilos: separados (detached), con los atributos por defecto de la plataforma (la pila de
 * pthread_create(NULL), la mayor de las dos que usa K0: en macOS coincide con los 512 KiB de
 * bp_pthread_create_small), hasta BP_V4P_MAX. La ruta de reserva también usa los atributos por
 * defecto. Viven hasta el final del proceso (no hay destructor de biblioteca en K0). */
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

#if defined(__APPLE__)
/* Sin mutex para las tareas. Con él, los once trabajadores de un reparto de doce despiertan a la vez, hacen cola en el
 * mutex para tomar la suya y otra vez para darla por acabada: 60 us de espera con tareas de 10. Aquí se toman con una suma
 * atómica y solo se duerme en los semáforos. */
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#include <stdatomic.h>
#include <unistd.h>
enum { BP_V4P_MIRA_US = 50 }; /* lo que mira el llamador, antes de dormir, si acaban los demás */
static pthread_mutex_t bp_v4p_uso = PTHREAD_MUTEX_INITIALIZER; /* un reparto a la vez */
static int bp_v4p_hilos;              /* trabajadores creados; con bp_v4p_uso tomado */
static pid_t bp_v4p_de;               /* el proceso que los creó: tras un fork no están */
static uint64_t bp_v4p_mira;          /* BP_V4P_MIRA_US en la unidad de mach_absolute_time */
static dispatch_semaphore_t bp_v4p_hay, bp_v4p_fin; /* se crean con el primer reparto */
static _Atomic uint64_t bp_v4p_turno; /* tareas del reparto (32 bits altos) y las ya tomadas (32 bajos) */
static atomic_int bp_v4p_dormidos;    /* trabajadores que esperan en bp_v4p_hay, o van a hacerlo */
static atomic_int bp_v4p_pend;        /* tareas sin acabar, más una hasta que el llamador se va a dormir */
/* El reparto: lo escribe el llamador antes de publicar bp_v4p_turno y lo lee quien toma una tarea, que lo mantiene
 * vivo hasta que descuenta la suya de bp_v4p_pend. */
static void *(*bp_v4p_fn)(void *);
static char *bp_v4p_base;
static size_t bp_v4p_tam;
static bp_reserva bp_v4p_reserva; /* la página de quien reparte (kripta_reserva.h) */
static int bp_v4p_clase;          /* prioridad del hilo que reparte (bp_hilo_clase) */

/* La siguiente tarea del reparto en curso, o -1. Si el valor leído es de un reparto anterior, la suma solo sale si el de
 * ahora va por el mismo sitio, y entonces la tarea es de este. */
static int bp_v4p_tomar(void) {
    uint64_t v = atomic_load_explicit(&bp_v4p_turno, memory_order_seq_cst);
    while ((uint32_t)v < (uint32_t)(v >> 32)) {
        if (atomic_compare_exchange_weak_explicit(&bp_v4p_turno, &v, v + 1u, memory_order_acq_rel, memory_order_acquire)) {
            return (int)(uint32_t)v;
        }
    }
    return -1;
}

static void *bp_v4p_trabajador(void *arg) {
    (void)arg;
    for (;;) {
        int i = bp_v4p_tomar();
        if (i < 0) {
            /* Se apunta y vuelve a mirar: o ve el reparto nuevo o el llamador lo ve apuntado y lo despierta. */
            atomic_fetch_add_explicit(&bp_v4p_dormidos, 1, memory_order_seq_cst);
            i = bp_v4p_tomar();
            if (i < 0) dispatch_semaphore_wait(bp_v4p_hay, DISPATCH_TIME_FOREVER);
            atomic_fetch_sub_explicit(&bp_v4p_dormidos, 1, memory_order_seq_cst);
            if (i < 0) continue;
        }
        bp_reserva_hilo = bp_v4p_reserva;
        /* Cada reparto corre con la prioridad de quien lo pide, sea más alta o más baja. Se mira la que tiene el hilo: una
         * tarea anterior puede haberla subido (kp16_qos_alta). */
        if (bp_v4p_clase != bp_hilo_clase()) bp_hilo_poner_clase(bp_v4p_clase);
        bp_v4p_fn(bp_v4p_base + (size_t)i * bp_v4p_tam);
        if (atomic_fetch_sub_explicit(&bp_v4p_pend, 1, memory_order_acq_rel) == 1) dispatch_semaphore_signal(bp_v4p_fin);
    }
    return NULL;
}

/* Con bp_v4p_uso tomado: crea los trabajadores que falten hasta `quiero`. Devuelve cuántos hay (puede quedarse corto). */
static int bp_v4p_asegurar(int quiero) {
    if (quiero > BP_V4P_MAX - 1) quiero = BP_V4P_MAX - 1;
    if (bp_v4p_de != getpid()) { /* el primer reparto, o el primero tras un fork: los semáforos del padre no se tocan */
        mach_timebase_info_data_t u;
        bp_v4p_hilos = 0;
        atomic_store(&bp_v4p_dormidos, 0);
        bp_v4p_hay = dispatch_semaphore_create(0);
        bp_v4p_fin = dispatch_semaphore_create(0);
        if (!bp_v4p_hay || !bp_v4p_fin) return 0;
        bp_v4p_mira = mach_timebase_info(&u) == 0 && u.numer ? (uint64_t)BP_V4P_MIRA_US * 1000u * u.denom / u.numer : 0;
        bp_v4p_de = getpid();
    }
    while (bp_v4p_hilos < quiero) {
        pthread_t th;
        if (bp_hilo_crear(&th, NULL, bp_v4p_trabajador, NULL) != 0) break;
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
    if (bp_v4p_asegurar(n - 1) <= 0) {
        pthread_mutex_unlock(&bp_v4p_uso);
        bp_v4p_k0(fn, b, tam, n);
        return;
    }
    bp_v4p_clase = bp_hilo_clase();
    bp_v4p_reserva = bp_reserva_hilo;
    bp_v4p_fn = fn;
    bp_v4p_base = b;
    bp_v4p_tam = tam;
    atomic_store_explicit(&bp_v4p_pend, n + 1, memory_order_relaxed);
    atomic_store_explicit(&bp_v4p_turno, (uint64_t)n << 32 | 1u, memory_order_seq_cst); /* la 0, para el llamador */
    int avisos = atomic_load_explicit(&bp_v4p_dormidos, memory_order_seq_cst);
    if (avisos > n - 1) avisos = n - 1;
    while (avisos-- > 0) dispatch_semaphore_signal(bp_v4p_hay);
    int hechas = 0;
    for (int i = 0; i >= 0; i = bp_v4p_tomar()) { /* el llamador también toma tareas */
        fn(b + (size_t)i * tam);
        hechas++;
    }
    /* Descuenta las suyas. Lo que falta lo acaban los trabajadores, casi siempre en microsegundos: mira un poco antes de
     * dormir. Si al quitar la de más aún falta alguna, avisa quien la acabe. */
    if (atomic_fetch_sub_explicit(&bp_v4p_pend, hechas, memory_order_acq_rel) != hechas + 1) {
        const uint64_t desde = mach_absolute_time();
        while (atomic_load_explicit(&bp_v4p_pend, memory_order_acquire) != 1 && mach_absolute_time() - desde < bp_v4p_mira) {}
    }
    if (atomic_fetch_sub_explicit(&bp_v4p_pend, 1, memory_order_acq_rel) != 1) {
        dispatch_semaphore_wait(bp_v4p_fin, DISPATCH_TIME_FOREVER);
    }
    pthread_mutex_unlock(&bp_v4p_uso);
}

#else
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

/* Con bp_v4p_mu tomado. Pide `quiero` trabajadores. Con cadena crea solo el primero que falte y los demás los
 * crean los propios trabajadores al arrancar, para que el llamador no pague todas las creaciones; sin ella
 * los crea todos. Devuelve cuántos hay ya (puede quedarse corto). */
static int bp_v4p_asegurar(int quiero) {
    if (quiero > BP_V4P_MAX - 1) quiero = BP_V4P_MAX - 1;
    if (bp_v4p_quiero < quiero) bp_v4p_quiero = quiero;
    bp_v4p_crecer(BP_V4P_CADENA ? 1 : BP_V4P_MAX);
    return bp_v4p_hilos;
}

/* En el hijo de un fork no están los trabajadores, y avisar a una condición en la que esperaban puede no volver nunca: todo de nuevo. */
static void bp_v4p_hijo(void) {
    pthread_mutex_init(&bp_v4p_uso, NULL);
    pthread_mutex_init(&bp_v4p_mu, NULL);
    pthread_cond_init(&bp_v4p_cv_hay, NULL);
    pthread_cond_init(&bp_v4p_cv_fin, NULL);
    bp_v4p_hilos = bp_v4p_quiero = bp_v4p_dormidos = bp_v4p_n = bp_v4p_sig = bp_v4p_pend = 0;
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
    static bool avisado; /* con bp_v4p_uso tomado */
    if (!avisado) avisado = pthread_atfork(NULL, NULL, bp_v4p_hijo) == 0;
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
#endif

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
