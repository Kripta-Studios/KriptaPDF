/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * K32 — superficie float de vista completa: relleno inicial (primera escritura)
 * y conversión float->RGBA8 sobre un pool reutilizado.
 * Contribución de optimización de Kripta Studios, 2026-12-18. Derivado de
 * Kret-PDF-Engine v0.1.0 (5b32cff, no0bie), AGPL-3.0-only.
 *
 * Se incluye textualmente desde src/bp_render.c justo antes de bp_render_page.
 * Con todas las macros apagadas no genera código: bp_render_page queda como K0.
 *
 *   -DKRIPTA_K32               libdispatch (dispatch_apply_f, cola global por
 *                              defecto) en Apple con <dispatch/dispatch.h>.
 *                              En otras plataformas no hace nada (K0).
 *   -DKRIPTA_K32_MASK=1|2|3    1 = solo relleno, 2 = solo conversión, 3 = ambos
 *                              (por defecto 3).
 *   -DKRIPTA_K32_PTHREAD       alternativa portátil: solo el relleno, repartido
 *                              con bp_pthread_create_small; la conversión es K0.
 *                              Si KRIPTA_K32 también está activo y hay GCD,
 *                              GCD tiene prioridad para el relleno.
 *   -DKRIPTA_K32_DIAG          una línea por vista en stderr con los tiempos
 *                              monotónicos de init / contenido / conversión
 *                              (también funciona en K0, sin otras macros).
 *   -DKRIPTA_K32_SELFTEST      exporta int bp_k32_selftest(void) (0 = OK).
 *
 * Invariantes: los valores float del fondo y los bytes de salida son idénticos
 * a K0. La conversión usa los mismos bp_conv_job (mismos cortes, tope de 16) y
 * la propia bp_conv_worker, invocada a través de un puntero, sin copiarla.
 * No hay estado global: todo el contexto vive en la pila de una llamada síncrona.
 */

#include <stdio.h>
#include <time.h>
#include <unistd.h>

#if defined(KRIPTA_K32) || defined(KRIPTA_K32_PTHREAD)
#  ifndef KRIPTA_K32_MASK
#    define KRIPTA_K32_MASK 3
#  endif
#else
#  undef KRIPTA_K32_MASK
#  define KRIPTA_K32_MASK 0
#endif

#define BP_K32_GCD 0
#if defined(KRIPTA_K32) && defined(__APPLE__) && defined(__has_include)
#  if __has_include(<dispatch/dispatch.h>)
#    include <dispatch/dispatch.h>
#    undef BP_K32_GCD
#    define BP_K32_GCD 1
#  endif
#endif

#if defined(KRIPTA_K32_PTHREAD)
#  define BP_K32_PT 1
#else
#  define BP_K32_PT 0
#endif

#define BP_K32_FILL_ON ((BP_K32_GCD || BP_K32_PT) && ((KRIPTA_K32_MASK) & 1))
#define BP_K32_CONV_ON (BP_K32_GCD && ((KRIPTA_K32_MASK) & 2))

/* Valores del arm que realmente se ejecutó (para el diagnóstico). */
enum { BP_K32_ARM_K0 = 0, BP_K32_ARM_GCD = 1, BP_K32_ARM_PT = 2 };

#if BP_K32_FILL_ON || BP_K32_CONV_ON || defined(KRIPTA_K32_SELFTEST)

#if defined(__GNUC__) || defined(__clang__)
#  define BP_K32_MAYBE_UNUSED __attribute__((unused))
#else
#  define BP_K32_MAYBE_UNUSED
#endif

/* Mismo umbral de carga útil que la conversión paralela de K0. */
#define BP_K32_MIN_PX        262144u
/* Mínimo por tarea de relleno: 64 Ki px = 1 MiB de float RGBA. */
#define BP_K32_FILL_TASK_PX  65536u
/* Cortes de relleno en múltiplos de 1024 px = 16 KiB (página arm64 de Darwin;
 * en x86 equivale a 4 páginas de 4 KiB): dos tareas nunca tocan la misma página. */
#define BP_K32_FILL_ALIGN_PX 1024u

/* CPU en línea. Sin caché global: se consulta en cada vista (es barato). */
static long bp_k32_online_cpus(void) {
#if defined(_SC_NPROCESSORS_ONLN)
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? n : 1;
#else
    return 2; /* sin dato: se confía en num_threads, igual que K0 */
#endif
}

static void bp_k32_fill_range(float *dst, size_t st, size_t en, const float bg[4]) {
    const float b0 = bg[0], b1 = bg[1], b2 = bg[2], b3 = bg[3];
    for (size_t i = st; i < en; i++) {
        dst[i * 4u + 0u] = b0;
        dst[i * 4u + 1u] = b1;
        dst[i * 4u + 2u] = b2;
        dst[i * 4u + 3u] = b3;
    }
}

/* Plan de relleno: devuelve número de tareas (0 = no paralelizar) y tamaño de corte. */
static size_t bp_k32_fill_plan(size_t npx, int num_threads, size_t *chunk_out) {
    if (num_threads <= 1 || npx < BP_K32_MIN_PX) return 0;
    if (bp_k32_online_cpus() <= 1) return 0;
    size_t nt = (size_t)(num_threads > 16 ? 16 : num_threads);
    size_t by_load = npx / BP_K32_FILL_TASK_PX;
    if (by_load < nt) nt = by_load;
    if (nt < 2) return 0;
    size_t chunk = (npx + nt - 1u) / nt;
    chunk = ((chunk + BP_K32_FILL_ALIGN_PX - 1u) / BP_K32_FILL_ALIGN_PX) * BP_K32_FILL_ALIGN_PX;
    size_t n = (npx + chunk - 1u) / chunk;
    if (n < 2) return 0;
    *chunk_out = chunk;
    return n;
}

typedef struct bp_k32_fill_ctx {
    float *dst;
    size_t npx;
    size_t chunk;
    float bg[4];
} bp_k32_fill_ctx;

BP_K32_MAYBE_UNUSED static void bp_k32_fill_task(const bp_k32_fill_ctx *c, size_t i) {
    size_t st = i * c->chunk;
    if (st >= c->npx) return;
    size_t en = st + c->chunk;
    if (en > c->npx) en = c->npx;
    bp_k32_fill_range(c->dst, st, en, c->bg);
}

#if BP_K32_GCD
static void bp_k32_fill_apply(void *ctx, size_t i) {
    bp_k32_fill_task((const bp_k32_fill_ctx *)ctx, i);
}

typedef struct bp_k32_conv_ctx {
    void *(*fn)(void *);   /* siempre bp_conv_worker */
    bp_conv_job *jobs;
} bp_k32_conv_ctx;

static void bp_k32_conv_apply(void *ctx, size_t i) {
    bp_k32_conv_ctx *c = (bp_k32_conv_ctx *)ctx;
    (void)c->fn(&c->jobs[i]);
}

/* Cola global concurrente por defecto. Nunca dispatch_sync. dispatch_apply_f es
 * síncrono, el hilo llamante participa y es seguro anidarlo (libdispatch reduce
 * el ancho si ya se está dentro de un apply). */
static dispatch_queue_t bp_k32_queue(void) {
    return dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0);
}
#endif

#if BP_K32_PT
typedef struct bp_k32_fill_pt_job {
    const bp_k32_fill_ctx *ctx;
    size_t idx;
} bp_k32_fill_pt_job;

static void *bp_k32_fill_pt_worker(void *arg) {
    bp_k32_fill_pt_job *j = (bp_k32_fill_pt_job *)arg;
    bp_k32_fill_task(j->ctx, j->idx);
    return NULL;
}
#endif

/* Relleno del fondo float. Devuelve el arm usado; 0 = no hizo nada (el
 * llamante ejecuta el bucle original de K0). */
BP_K32_MAYBE_UNUSED static int bp_k32_fill_bg(float *dst, size_t npx, const float bg[4], int num_threads) {
    size_t chunk = 0;
    size_t n = bp_k32_fill_plan(npx, num_threads, &chunk);
    if (n == 0) return BP_K32_ARM_K0;
    bp_k32_fill_ctx ctx = {dst, npx, chunk, {bg[0], bg[1], bg[2], bg[3]}};
#if BP_K32_GCD
    {
        dispatch_queue_t q = bp_k32_queue();
        if (q) {
            dispatch_apply_f(n, q, &ctx, bp_k32_fill_apply);
            return BP_K32_ARM_GCD;
        }
    }
#endif
#if BP_K32_PT
    {
        pthread_t tids[16];
        bool tok[16] = {0};
        bp_k32_fill_pt_job jobs[16];
        for (size_t t = 0; t < n; t++) jobs[t] = (bp_k32_fill_pt_job){&ctx, t};
        for (size_t t = 1; t < n; t++) {
            if (bp_pthread_create_small(&tids[t], bp_k32_fill_pt_worker, &jobs[t]) == 0) {
                tok[t] = true;
            } else {
                bp_k32_fill_task(&ctx, t);
            }
        }
        bp_k32_fill_task(&ctx, 0);
        for (size_t t = 1; t < n; t++) {
            if (tok[t]) pthread_join(tids[t], NULL);
        }
        return BP_K32_ARM_PT;
    }
#else
    (void)ctx;
    return BP_K32_ARM_K0;
#endif
}

/* Conversión float->RGBA8: mismos trabajos que K0 y la misma bp_conv_worker.
 * Devuelve 0 si no aplica (el llamante sigue con el código K0 intacto). */
BP_K32_MAYBE_UNUSED static int bp_k32_convert(float *src, uint8_t *dst, size_t npx, int num_threads) {
#if BP_K32_GCD
    if (!(num_threads > 1 && npx >= 262144u)) return BP_K32_ARM_K0;
    if (bp_k32_online_cpus() <= 1) return BP_K32_ARM_K0;
    dispatch_queue_t q = bp_k32_queue();
    if (!q) return BP_K32_ARM_K0;
    int nt = num_threads > 16 ? 16 : num_threads;
    bp_conv_job jobs[16];
    size_t chunk = (npx + (size_t)nt - 1u) / (size_t)nt;
    int n_jobs = 0;
    for (int t = 0; t < nt; t++) {
        size_t st = (size_t)t * chunk;
        if (st >= npx) break;
        size_t en = st + chunk;
        if (en > npx) en = npx;
        jobs[n_jobs++] = (bp_conv_job){src, dst, st, en};
    }
    if (n_jobs < 2) return BP_K32_ARM_K0;
    bp_k32_conv_ctx ctx = {bp_conv_worker, jobs};
    dispatch_apply_f((size_t)n_jobs, q, &ctx, bp_k32_conv_apply);
    return BP_K32_ARM_GCD;
#else
    (void)src; (void)dst; (void)npx; (void)num_threads;
    return BP_K32_ARM_K0;
#endif
}

#endif /* BP_K32_FILL_ON || BP_K32_CONV_ON || KRIPTA_K32_SELFTEST */

/* ---- Variables de arm para los ganchos de bp_render_page ---- */
#if BP_K32_FILL_ON
#  define BP_K32_FILL_ARM k32_fill_arm
#else
#  define BP_K32_FILL_ARM BP_K32_ARM_K0
#endif
#if BP_K32_CONV_ON
#  define BP_K32_CONV_ARM k32_conv_arm
#else
#  define BP_K32_CONV_ARM BP_K32_ARM_K0
#endif

/* ---- Diagnóstico (solo con -DKRIPTA_K32_DIAG) ---- */
#if defined(KRIPTA_K32_DIAG)
static double bp_k32_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec * 1e-6;
}

static const char *bp_k32_arm_name(int arm, bool k0_parallel) {
    if (arm == BP_K32_ARM_GCD) return "gcd";
    if (arm == BP_K32_ARM_PT) return "pthread";
    return k0_parallel ? "k0-par" : "k0-serie";
}

static void bp_k32_diag_report(int wpx, int hpx, int nt, int fill_arm, int conv_arm,
                               double t0, double t1, double t2, double t3) {
    size_t npx = (size_t)wpx * (size_t)hpx;
    const char *build =
#if BP_K32_GCD
        "K32-gcd";
#elif BP_K32_PT
        "K32-pthread";
#else
        "K0";
#endif
    /* K0 rellena siempre en serie; convierte en paralelo con el criterio original. */
    fprintf(stderr,
            "K32_DIAG build=%s mask=%d w=%d h=%d npx=%zu nt=%ld cpus=%ld "
            "fill=%s conv=%s init_ms=%.3f exec_ms=%.3f conv_ms=%.3f total_ms=%.3f\n",
            build, (int)(KRIPTA_K32_MASK), wpx, hpx, npx, (long)nt,
#if defined(_SC_NPROCESSORS_ONLN)
            sysconf(_SC_NPROCESSORS_ONLN),
#else
            -1L,
#endif
            bp_k32_arm_name(fill_arm, false),
            bp_k32_arm_name(conv_arm, nt > 1 && npx >= 262144u),
            t1 - t0, t2 - t1, t3 - t2, t3 - t0);
}
#  define BP_K32_DIAG_T(var) double var = bp_k32_now_ms()
#  define BP_K32_DIAG_REPORT(w, h, nt, t0, t1, t2, t3) \
        bp_k32_diag_report((w), (h), (nt), BP_K32_FILL_ARM, BP_K32_CONV_ARM, (t0), (t1), (t2), (t3))
#else
#  define BP_K32_DIAG_T(var) ((void)0)
#  define BP_K32_DIAG_REPORT(w, h, nt, t0, t1, t2, t3) ((void)0)
#endif

/* ---- Autoprueba sin dependencias (solo con -DKRIPTA_K32_SELFTEST) ---- */
#if defined(KRIPTA_K32_SELFTEST)
int bp_k32_selftest(void);
int bp_k32_selftest(void) {
    static const size_t sizes[] = {262143u, 262144u, 262145u, 300007u, 1048576u,
                                   1000003u, 2480u * 3508u};
    static const float bgs[][4] = {
        {1.0f, 1.0f, 1.0f, 1.0f},
        {0.0f, 0.0f, 0.0f, 0.0f},
        {0.5f / 255.0f, 127.5f / 255.0f, 254.5f / 255.0f, 0.2f},
        {-0.0f, 1.5f, -3.0f, 0.99999994f},
    };
    static const int threads[] = {1, 2, 3, 8, 16, 64};
    const size_t guard = 4096u;
    int fails = 0;
    for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        size_t npx = sizes[si];
        float *ref = (float *)malloc(npx * 16u);
        float *got = (float *)malloc((npx + guard) * 16u);
        uint8_t *o_ref = (uint8_t *)malloc(npx * 4u);
        uint8_t *o_got = (uint8_t *)malloc((npx + guard) * 4u);
        if (!ref || !got || !o_ref || !o_got) {
            free(ref); free(got); free(o_ref); free(o_got);
            return -1;
        }
        for (size_t bi = 0; bi < sizeof(bgs) / sizeof(bgs[0]); bi++) {
            for (size_t ti = 0; ti < sizeof(threads) / sizeof(threads[0]); ti++) {
                /* Relleno: K0 serie vs K32 (cobertura + guarda + bits exactos). */
                for (size_t i = 0; i < npx; i++) {
                    ref[i * 4u + 0u] = bgs[bi][0];
                    ref[i * 4u + 1u] = bgs[bi][1];
                    ref[i * 4u + 2u] = bgs[bi][2];
                    ref[i * 4u + 3u] = bgs[bi][3];
                }
                memset(got, 0xA5, (npx + guard) * 16u);
                if (bp_k32_fill_bg(got, npx, bgs[bi], threads[ti]) == BP_K32_ARM_K0) {
                    bp_k32_fill_range(got, 0, npx, bgs[bi]);
                }
                if (memcmp(ref, got, npx * 16u) != 0) fails++;
                for (size_t i = npx * 16u; i < (npx + guard) * 16u; i++) {
                    if (((const uint8_t *)got)[i] != 0xA5u) { fails++; break; }
                }
                /* Conversión: datos reproducibles (LCG, semilla fija) en [-0.25, 1.25]
                 * más fronteras de redondeo; K0 serie vs K32. */
                uint32_t s = 0x2545F491u + (uint32_t)(si * 131u + bi * 7u + ti);
                for (size_t i = 0; i < npx * 4u; i++) {
                    s = s * 1664525u + 1013904223u;
                    float v = ((float)(s >> 8) / 16777216.0f) * 1.5f - 0.25f;
                    if ((i & 63u) == 0u) v = ((float)((s >> 3) & 255u) + 0.5f) / 255.0f;
                    ref[i] = v;
                }
                bp_conv_job j0 = {ref, o_ref, 0, npx};
                (void)bp_conv_worker(&j0);
                memset(o_got, 0x5A, (npx + guard) * 4u);
                if (bp_k32_convert(ref, o_got, npx, threads[ti]) == BP_K32_ARM_K0) {
                    bp_conv_job j1 = {ref, o_got, 0, npx};
                    (void)bp_conv_worker(&j1);
                }
                if (memcmp(o_ref, o_got, npx * 4u) != 0) fails++;
                for (size_t i = npx * 4u; i < (npx + guard) * 4u; i++) {
                    if (o_got[i] != 0x5Au) { fails++; break; }
                }
            }
        }
        free(ref); free(got); free(o_ref); free(o_got);
    }
    return fails;
}
#endif
