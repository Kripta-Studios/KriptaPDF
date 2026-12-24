/* SPDX-License-Identifier: AGPL-3.0-only */
/* Object streams por adelantado (KRIPTA_FIJO_OBJSTM). Kripta Studios, 2026. Obra derivada de Kret-PDF-Engine v0.1.0
 * (no0bie). Solo lo incluye src/bp_pdf.c.
 *
 * Al empezar a dibujar una página, un hilo explorador recorre el grafo de objetos alcanzable desde su /Resources
 * (diccionarios y matrices, sin /Parent) por oleadas, y en cada oleada infla en paralelo los object streams que hacen
 * falta y no están en la caché. El hilo que dibuja no depende de él: si su object stream ya está en la caché, lo usa;
 * si no, lo infla él. Solo cambia cuándo se infla cada flujo, no lo que se lee de él.
 *
 * bp_fijo_explorar_ini devuelve NULL si no hay nada que adelantar; lo que devuelva hay que cerrarlo con
 * bp_fijo_explorar_fin, que pide al explorador que pare y lo espera. resources tiene que seguir vivo hasta entonces. */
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
    int stm[BP_FIJO_EXP_MAXSTM], hasta[BP_FIJO_EXP_MAXSTM], nstm, k; /* hasta: el índice mayor que se pide de cada uno */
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
/* Infla el object stream stm, al menos hasta su objeto de índice hasta, y lo mete en la caché, con la misma política que
 * load_from_objstm. */
static void bp_fijo_meter(bp_doc *doc, int stm, int hasta) {
    pthread_mutex_lock(&doc->cache_mu);
    bool ya = bp_fijo_en_cache(doc, stm);
    pthread_mutex_unlock(&doc->cache_mu);
    if (ya) return;
    bp_objstm_slot ns;
    if (!decode_objstm(doc, stm, hasta, &ns)) return;
    pthread_mutex_lock(&doc->cache_mu);
    (void)objstm_guardar(doc, stm, &ns);
    pthread_mutex_unlock(&doc->cache_mu);
}
static void *bp_fijo_ayudante(void *arg) {
    bp_fijo_exp *x = (bp_fijo_exp *)arg;
    for (;;) {
        if (__atomic_load_n(&x->parar, __ATOMIC_RELAXED)) break;
        int k = __atomic_fetch_add(&x->k, 1, __ATOMIC_RELAXED);
        if (k >= x->nstm) break;
        bp_fijo_meter(x->doc, x->stm[k], x->hasta[k]);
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
            const int idx = (int)BP_XREF_LOW(e);
            for (int j = 0; j < x->nstm && !rep; j++) {
                if (x->stm[j] != s) continue;
                rep = true;
                if (idx > x->hasta[j]) x->hasta[j] = idx;
            }
            if (!rep) {
                x->hasta[x->nstm] = idx;
                x->stm[x->nstm++] = s;
            }
        }
        pthread_mutex_unlock(&doc->cache_mu);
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
            bp_val *v = cargar_objeto(doc, &a, x->fr[i], false);
            bp_fijo_exp_andar(x, v, 0);
        }
    }
    bp_arena_free(&a);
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
