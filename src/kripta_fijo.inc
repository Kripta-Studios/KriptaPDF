/* SPDX-License-Identifier: AGPL-3.0-only */
/* FIJO (Kripta Studios, 2026-12-19; fijo_f1/RESULTADO_FIJO.md): QoS del hilo que abre y reutilización de bloques grandes.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/bp_pdf.c lo incluye solo con KRIPTA_FIJO_QOS o KRIPTA_FIJO_REUSO.
 *   KRIPTA_FIJO_QOS  al abrir, el hilo que abre pasa a QoS USER_INTERACTIVE (macOS). Los hilos que
 *                    se creen después (grupo de V4P y los de cada reparto) la heredan.
 * Las otras piezas de la capa FIJO van en sus unidades (ver fijo_f1/capa_fijo.py):
 *   KRIPTA_FIJO_F1WS  memoria de trabajo de F1 por hilo y reutilizada (kripta_f1_exec.inc).
 *   KRIPTA_FIJO_FONDO relleno del fondo por trozos pequeños con contador atómico (kripta_v4_pool.inc).
 * Nada de esto mira el contenido del PDF. */
#ifndef KRIPTA_FIJO_INC
#define KRIPTA_FIJO_INC

#if defined(KRIPTA_FIJO_QOS) && defined(__APPLE__)
#include <pthread/qos.h>
#endif

#if defined(KRIPTA_FIJO_QOS)
static void bp_fijo_abrir(void) {
#if defined(__APPLE__)
    (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
}
#endif

#if defined(KRIPTA_FIJO_REUSO)
/* KRIPTA_FIJO_REUSO: bp_internal.h redirige malloc/calloc/realloc/free del motor a estas funciones. Los bloques de al
 * menos BP_FIJO_GRANDE bytes que se sueltan no vuelven al sistema: quedan en una reserva (hasta KRIPTA_FIJO_REUSO_MIB
 * MiB) y el siguiente malloc/calloc grande que quepa los reutiliza, ya con sus páginas tocadas. Un calloc reutilizado se
 * pone a cero (en el grupo de V4P si es grande), así que el contenido es el de calloc: mismos píxeles. El resto pasa
 * tal cual. Los nombres entre paréntesis llaman a las funciones de la biblioteca, no a las macros. */
#include <malloc/malloc.h>
#define BP_FIJO_GRANDE (1024u * 1024u)
#define BP_FIJO_VIVOS 1024
#define BP_FIJO_RESERVA 32
static pthread_mutex_t bp_fijo_mu = PTHREAD_MUTEX_INITIALIZER;
static struct { void *p; size_t n; } bp_fijo_vivo[BP_FIJO_VIVOS];      /* bloques grandes en uso (tabla abierta) */
static struct { void *p; size_t n; } bp_fijo_res[BP_FIJO_RESERVA];     /* bloques grandes soltados */
static int bp_fijo_nres;
static size_t bp_fijo_bytes_res;

static size_t bp_fijo_h(const void *p) { return (size_t)(((uintptr_t)p >> 14) * 0x9E3779B97F4A7C15ull) % BP_FIJO_VIVOS; }
static void bp_fijo_apuntar(void *p, size_t n) {     /* con bp_fijo_mu */
    size_t i = bp_fijo_h(p);
    for (int k = 0; k < BP_FIJO_VIVOS; k++, i = (i + 1) % BP_FIJO_VIVOS) {
        if (bp_fijo_vivo[i].p == NULL || bp_fijo_vivo[i].p == p) { bp_fijo_vivo[i].p = p; bp_fijo_vivo[i].n = n; return; }
    }
}
static size_t bp_fijo_quitar(void *p) {              /* con bp_fijo_mu; 0 si no estaba */
    size_t i = bp_fijo_h(p);
    for (int k = 0; k < BP_FIJO_VIVOS; k++, i = (i + 1) % BP_FIJO_VIVOS) {
        if (bp_fijo_vivo[i].p == NULL) return 0;
        if (bp_fijo_vivo[i].p == p) {
            size_t n = bp_fijo_vivo[i].n;
            /* borrado en tabla abierta: recolocar el resto del racimo */
            bp_fijo_vivo[i].p = NULL;
            size_t j = (i + 1) % BP_FIJO_VIVOS;
            while (bp_fijo_vivo[j].p) {
                void *q = bp_fijo_vivo[j].p; size_t m = bp_fijo_vivo[j].n;
                bp_fijo_vivo[j].p = NULL;
                bp_fijo_apuntar(q, m);
                j = (j + 1) % BP_FIJO_VIVOS;
            }
            return n;
        }
    }
    return 0;
}
/* Saca de la reserva el bloque más pequeño que quepa (y no más del doble). Con bp_fijo_mu. */
static void *bp_fijo_tomar(size_t n, size_t *cap) {
    int mejor = -1;
    for (int i = 0; i < bp_fijo_nres; i++) {
        if (bp_fijo_res[i].n >= n && bp_fijo_res[i].n <= 2 * n && (mejor < 0 || bp_fijo_res[i].n < bp_fijo_res[mejor].n)) mejor = i;
    }
    if (mejor < 0) return NULL;
    void *p = bp_fijo_res[mejor].p; *cap = bp_fijo_res[mejor].n;
    bp_fijo_bytes_res -= *cap;
    bp_fijo_res[mejor] = bp_fijo_res[--bp_fijo_nres];
    return p;
}
typedef struct bp_fijo_cero { char *p; size_t n; int m; int sig; } bp_fijo_cero;
static void *bp_fijo_cero_tarea(void *arg) {
    bp_fijo_cero *c = (bp_fijo_cero *)arg;
    for (;;) {
        int k = __atomic_fetch_add(&c->sig, 1, __ATOMIC_RELAXED);
        if (k >= c->m) break;
        size_t a = (size_t)k * (512u * 1024u), z = a + 512u * 1024u > c->n ? c->n : a + 512u * 1024u;
        memset(c->p + a, 0, z - a);
    }
    return NULL;
}
static int bp_fijo_ncpu;
static void bp_fijo_a_cero(void *p, size_t n) {
#if defined(KRIPTA_V4P)
    if (n >= 4u * 1024u * 1024u) {
        if (bp_fijo_ncpu <= 0) { long c = sysconf(_SC_NPROCESSORS_ONLN); bp_fijo_ncpu = (c >= 1 && c <= 16) ? (int)c : (c > 16 ? 16 : 1); }
        bp_fijo_cero c = {(char *)p, n, (int)((n + 512u * 1024u - 1u) / (512u * 1024u)), 0};
        int nt = bp_fijo_ncpu < c.m ? bp_fijo_ncpu : c.m;
        if (nt > 1) { bp_v4_lanzar(bp_fijo_cero_tarea, &c, 0, nt); return; }
    }
#endif
    memset(p, 0, n);
}
static void *bp_fijo_grande(size_t n, bool cero) {
    size_t cap = 0;
    pthread_mutex_lock(&bp_fijo_mu);
    void *p = bp_fijo_tomar(n, &cap);
    if (p) bp_fijo_apuntar(p, cap);
    pthread_mutex_unlock(&bp_fijo_mu);
    if (p) {
        if (cero) bp_fijo_a_cero(p, n);
        return p;
    }
    p = cero ? (calloc)(n, 1) : (malloc)(n);
    if (p) {
        pthread_mutex_lock(&bp_fijo_mu);
        bp_fijo_apuntar(p, n);
        pthread_mutex_unlock(&bp_fijo_mu);
    }
    return p;
}
void *bp_fijo_malloc(size_t n) { return n >= BP_FIJO_GRANDE ? bp_fijo_grande(n, false) : (malloc)(n); }
void *bp_fijo_calloc(size_t a, size_t b) {
    if (b && a > SIZE_MAX / b) return NULL;
    return a * b >= BP_FIJO_GRANDE ? bp_fijo_grande(a * b, true) : (calloc)(a, b);
}
void bp_fijo_free(void *p) {
    if (!p) return;
    if (malloc_size(p) < BP_FIJO_GRANDE) { (free)(p); return; }
    pthread_mutex_lock(&bp_fijo_mu);
    size_t n = bp_fijo_quitar(p);
    if (n > 0 && n <= malloc_size(p) && bp_fijo_nres < BP_FIJO_RESERVA &&
        bp_fijo_bytes_res + n <= (size_t)KRIPTA_FIJO_REUSO_MIB * 1024u * 1024u) {
        bp_fijo_res[bp_fijo_nres].p = p; bp_fijo_res[bp_fijo_nres].n = n; bp_fijo_nres++;
        bp_fijo_bytes_res += n;
        pthread_mutex_unlock(&bp_fijo_mu);
        return;
    }
    pthread_mutex_unlock(&bp_fijo_mu);
    (free)(p);
}
void *bp_fijo_realloc(void *p, size_t n) {
    if (!p) return bp_fijo_malloc(n);
    if (malloc_size(p) >= BP_FIJO_GRANDE) {
        pthread_mutex_lock(&bp_fijo_mu);
        (void)bp_fijo_quitar(p);
        pthread_mutex_unlock(&bp_fijo_mu);
    }
    void *q = (realloc)(p, n);
    if (q && n >= BP_FIJO_GRANDE) {
        pthread_mutex_lock(&bp_fijo_mu);
        bp_fijo_apuntar(q, n);
        pthread_mutex_unlock(&bp_fijo_mu);
    }
    return q;
}
#endif

#if defined(KRIPTA_FIJO_OBJSTM)
/* KRIPTA_FIJO_OBJSTM (fijo_f1, 2026-12-19): al empezar a dibujar una página, un hilo explorador recorre el grafo de
 * objetos alcanzable desde su /Resources (diccionarios y matrices, sin /Parent) por oleadas, y en cada oleada infla en
 * paralelo los object streams que hacen falta y no están en la caché (BP_OBJSTM_CACHE_SLOTS pasa a 32). El hilo que
 * dibuja hace lo mismo que en K0: si su object stream ya está en la caché, lo usa; si no, lo infla él. La caché solo
 * cambia cuándo se infla cada flujo, no lo que se lee de él: mismos objetos y mismos píxeles. bp_render_page espera al
 * explorador antes de volver (y le pide que pare). Nada mira el contenido de la página: solo sus referencias. */
#define BP_FIJO_EXP_MAXOBJ 4096
#define BP_FIJO_EXP_HASH 16384
#define BP_FIJO_EXP_MAXSTM 32
#define BP_FIJO_EXP_AYUD 8
typedef struct bp_fijo_exp {
    bp_doc *doc;
    const bp_val *res;
    int nt;
    pthread_t th;
    int parar;                       /* atómico */
    int *vis;                        /* conjunto de objetos vistos (tabla abierta, 0 = libre) */
    int nvis;
    int *fr, nfr, *sig, nsig;        /* oleada actual y siguiente */
    int stm[BP_FIJO_EXP_MAXSTM], nstm, k;
} bp_fijo_exp;

static void bp_fijo_exp_ver(bp_fijo_exp *x, int num) {
    if (num <= 0 || x->nvis >= BP_FIJO_EXP_MAXOBJ || x->nsig >= BP_FIJO_EXP_MAXOBJ) return;
    size_t i = ((size_t)(unsigned)num * 2654435761u) % BP_FIJO_EXP_HASH;
    while (x->vis[i]) {
        if (x->vis[i] == num) return;
        i = (i + 1) % BP_FIJO_EXP_HASH;
    }
    x->vis[i] = num;
    x->nvis++;
    x->sig[x->nsig++] = num;
}
static void bp_fijo_exp_andar(bp_fijo_exp *x, const bp_val *v, int prof) {
    if (!v || prof > 8) return;
    switch (v->type) {
    case BP_VAL_REF: bp_fijo_exp_ver(x, v->u.ref.num); break;
    case BP_VAL_ARRAY:
        for (int i = 0; i < v->u.arr.len; i++) bp_fijo_exp_andar(x, v->u.arr.items[i], prof + 1);
        break;
    case BP_VAL_DICT:
        for (int i = 0; i < v->u.dict.len; i++) {
            const char *k = v->u.dict.kvs[i].key;
            if (k && strcmp(k, "Parent") == 0) continue;
            bp_fijo_exp_andar(x, v->u.dict.kvs[i].val, prof + 1);
        }
        break;
    case BP_VAL_STREAM: bp_fijo_exp_andar(x, v->u.stream.dict, prof + 1); break;
    default: break;
    }
}
static bool bp_fijo_en_cache(bp_doc *doc, int stm) {     /* con cache_mu */
    for (int i = 0; i < BP_OBJSTM_CACHE_SLOTS; i++)
        if (doc->objstm_cache[i].stm_obj_num == stm) return true;
    return false;
}
/* Infla el object stream stm y lo mete en la caché, con la misma política que load_from_objstm. */
static void bp_fijo_meter(bp_doc *doc, int stm) {
    pthread_mutex_lock(&doc->cache_mu);
    bool ya = bp_fijo_en_cache(doc, stm);
    pthread_mutex_unlock(&doc->cache_mu);
    if (ya) return;
    bp_objstm_slot ns;
    if (!decode_objstm(doc, stm, 0, &ns)) return;
    pthread_mutex_lock(&doc->cache_mu);
    int max_slots = BP_OBJSTM_CACHE_SLOTS;
    if (doc->mem_budget_bytes > 0) {
        if (doc->mem_budget_bytes <= 48u * 1024u * 1024u) max_slots = 2;
        else if (doc->mem_budget_bytes <= 128u * 1024u * 1024u) max_slots = 4;
    }
    bp_objstm_slot *hit = NULL;
    for (int i = 0; i < max_slots; i++)
        if (doc->objstm_cache[i].stm_obj_num == stm) { hit = &doc->objstm_cache[i]; break; }
    if (hit) {
        free_objstm_slot(&ns);
    } else {
        int evict = 0;
        uint64_t best = UINT64_MAX;
        for (int i = 0; i < max_slots; i++) {
            if (doc->objstm_cache[i].stm_obj_num < 0) { evict = i; break; }
            if (doc->objstm_cache[i].lru_tick < best) { best = doc->objstm_cache[i].lru_tick; evict = i; }
        }
        free_objstm_slot(&doc->objstm_cache[evict]);
        doc->objstm_cache[evict] = ns;
        hit = &doc->objstm_cache[evict];
    }
    hit->lru_tick = ++doc->objstm_tick;
    pthread_mutex_unlock(&doc->cache_mu);
}
static void *bp_fijo_ayudante(void *arg) {
    bp_fijo_exp *x = (bp_fijo_exp *)arg;
    for (;;) {
        if (__atomic_load_n(&x->parar, __ATOMIC_RELAXED)) break;
        int k = __atomic_fetch_add(&x->k, 1, __ATOMIC_RELAXED);
        if (k >= x->nstm) break;
        bp_fijo_meter(x->doc, x->stm[k]);
    }
    return NULL;
}
static void *bp_fijo_explorador(void *arg) {
    bp_fijo_exp *x = (bp_fijo_exp *)arg;
    bp_doc *doc = x->doc;
    bp_arena a;
    bp_arena_init(&a, 64 * 1024);
    bp_fijo_exp_andar(x, x->res, 0);
    for (int ola = 0; ola < 64 && x->nsig > 0 && !__atomic_load_n(&x->parar, __ATOMIC_RELAXED); ola++) {
        int *t = x->fr; x->fr = x->sig; x->sig = t;
        x->nfr = x->nsig; x->nsig = 0;
        /* object streams de esta oleada que faltan en la caché */
        x->nstm = 0; x->k = 0;
        pthread_mutex_lock(&doc->cache_mu);
        for (int i = 0; i < x->nfr && x->nstm < BP_FIJO_EXP_MAXSTM; i++) {
            int num = x->fr[i];
            if (num <= 0 || num >= doc->xref_cap) continue;
            bp_xref_entry e = bp_xref_get(doc, num);
            if (BP_XREF_TYPE(e) != 2) continue;
            int s = (int)BP_XREF_HIGH(e);
            if (s <= 0 || bp_fijo_en_cache(doc, s)) continue;
            bool rep = false;
            for (int j = 0; j < x->nstm; j++) if (x->stm[j] == s) { rep = true; break; }
            if (!rep) x->stm[x->nstm++] = s;
        }
        pthread_mutex_unlock(&doc->cache_mu);
#if defined(KRIPTA_FIJO_SONDA)
        fprintf(stderr, "FIJO_EXP t=%.4f ola=%d nfr=%d nstm=%d\n", bp_sonda_ms(mach_absolute_time()), ola, x->nfr, x->nstm);
#endif
        if (x->nstm > 0) {
            pthread_t ay[BP_FIJO_EXP_AYUD];
            bool ok[BP_FIJO_EXP_AYUD] = {false};
            int na = x->nstm - 1;
            if (na > x->nt - 1) na = x->nt - 1;
            if (na > BP_FIJO_EXP_AYUD) na = BP_FIJO_EXP_AYUD;
            for (int i = 0; i < na; i++) ok[i] = bp_pthread_create_small(&ay[i], bp_fijo_ayudante, x) == 0;
            bp_fijo_ayudante(x);
            for (int i = 0; i < na; i++) if (ok[i]) pthread_join(ay[i], NULL);
        }
        /* cargar (ya en caché) y seguir sus referencias */
        for (int i = 0; i < x->nfr && !__atomic_load_n(&x->parar, __ATOMIC_RELAXED); i++) {
            bp_val *v = load_obj_depth(doc, &a, x->fr[i], 0);
            bp_fijo_exp_andar(x, v, 0);
        }
    }
    bp_arena_free(&a);
#if defined(KRIPTA_FIJO_SONDA)
    fprintf(stderr, "FIJO_EXP t=%.4f fin\n", bp_sonda_ms(mach_absolute_time()));
#endif
    return NULL;
}
/* ¿Alguna referencia de los recursos (dos niveles, sin resolver nada) vive en un object stream? Si no, no hay cadena
 * de object streams que adelantar y el explorador no arranca. */
static bool bp_fijo_hay_objstm(bp_doc *doc, const bp_val *v, int prof) {
    if (!v) return false;
    if (v->type == BP_VAL_REF) {
        int num = v->u.ref.num;
        return num > 0 && num < doc->xref_cap && BP_XREF_TYPE(bp_xref_get(doc, num)) == 2;
    }
    if (prof >= 2 || v->type != BP_VAL_DICT) return false;
    for (int i = 0; i < v->u.dict.len; i++)
        if (bp_fijo_hay_objstm(doc, v->u.dict.kvs[i].val, prof + 1)) return true;
    return false;
}

void *bp_fijo_explorar_ini(bp_doc *doc, const bp_val *resources, int num_threads) {
#if defined(KRIPTA_FIJO_SONDA)
    fprintf(stderr, "FIJO_EXP t=%.4f ini nt=%d\n", bp_sonda_ms(mach_absolute_time()), num_threads);
#endif
    if (!doc || !resources || num_threads < 2) return NULL;
    pthread_mutex_lock(&doc->cache_mu); /* como el explorador al leer la xref */
    bool hay = bp_fijo_hay_objstm(doc, resources, 0);
    pthread_mutex_unlock(&doc->cache_mu);
    if (!hay) return NULL;
    bp_fijo_exp *x = (bp_fijo_exp *)calloc(1, sizeof(*x));
    if (!x) return NULL;
    x->vis = (int *)calloc(BP_FIJO_EXP_HASH, sizeof(int));
    x->fr = (int *)malloc(BP_FIJO_EXP_MAXOBJ * sizeof(int));
    x->sig = (int *)malloc(BP_FIJO_EXP_MAXOBJ * sizeof(int));
    x->doc = doc;
    x->res = resources;
    x->nt = num_threads;
    if (!x->vis || !x->fr || !x->sig || bp_pthread_create_small(&x->th, bp_fijo_explorador, x) != 0) {
        free(x->vis); free(x->fr); free(x->sig); free(x);
        return NULL;
    }
    return x;
}
void bp_fijo_explorar_fin(void *p) {
    bp_fijo_exp *x = (bp_fijo_exp *)p;
    if (!x) return;
    __atomic_store_n(&x->parar, 1, __ATOMIC_RELAXED);
    pthread_join(x->th, NULL);
    free(x->vis); free(x->fr); free(x->sig); free(x);
}
#endif

#endif /* KRIPTA_FIJO_INC */
