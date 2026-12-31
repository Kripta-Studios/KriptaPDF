/* SPDX-License-Identifier: AGPL-3.0-only */
/* Object streams por adelantado (KRIPTA_FIJO_OBJSTM). Kripta Studios, 2026. Obra derivada de Kret-PDF-Engine v0.1.0
 * (no0bie). Solo lo incluye src/documento/bp_pdf.c.
 *
 * Al empezar a dibujar una página, un hilo explorador recorre el grafo de objetos alcanzable desde su /Resources
 * (diccionarios y matrices, sin /Parent) por oleadas, y en cada oleada infla en paralelo los object streams que hacen
 * falta y no están en la caché. El hilo que dibuja no depende de él: si su object stream ya está en la caché, lo usa;
 * si no, lo infla él. Solo cambia cuándo se infla cada flujo, no lo que se lee de él. De paso encarga los programas de las
 * fuentes que encuentra (kripta_fuentes_adelantadas.inc). Si no hay object streams que adelantar pero sí fuentes sin cargar, solo
 * recorre esas fuentes, y no infla nada para llegar a ellas: lo pagaría la página, que quizá no las use.
 *
 * bp_fijo_explorar_ini devuelve NULL si no hay nada que adelantar; lo que devuelva hay que cerrarlo con
 * bp_fijo_explorar_fin, que pide al explorador que pare y lo espera. resources tiene que seguir vivo hasta entonces. */
#define BP_FIJO_EXP_MAXOBJ 4096
#define BP_FIJO_EXP_HASH 16384
#define BP_FIJO_EXP_MAXSTM 32
#define BP_FIJO_EXP_AYUD 8
#define BP_FIJO_EXP_SOLO 256                 /* objetos que mira si solo busca fuentes */
#define BP_FIJO_EXP_BYTES ((size_t)64 << 20)   /* lo que guarda de lo que lee: al llegar ahí, deja de adelantar */
#define BP_FIJO_EXP_SUELTO ((size_t)256 << 10) /* bytes de cada uno, como mucho */
typedef struct bp_fijo_exp {
    bp_doc *doc;
    bp_cuenta *cuenta;               /* la de la página que se dibuja; lo que se infla va en su dec_objstm */
    const bp_val *res;
    int nt;
    pthread_t th;
    int parar;                       /* atómico */
    bool fuentes, solo;              /* encarga los programas de fuente; solo mira fuentes */
    int *vis;                        /* conjunto de objetos vistos (tabla abierta, 0 = libre) */
    int nvis;
    int *fr, nfr, *sig, nsig;        /* oleada actual y siguiente; con signo menos, un programa de fuente */
    int stm[BP_FIJO_EXP_MAXSTM], hasta[BP_FIJO_EXP_MAXSTM], nstm, k; /* hasta: el índice mayor que se pide de cada uno */
} bp_fijo_exp;

static void bp_fijo_exp_ver(bp_fijo_exp *x, int num) {
    if (num <= 0 || x->nvis >= (x->solo ? BP_FIJO_EXP_SOLO : BP_FIJO_EXP_MAXOBJ) || x->nsig >= BP_FIJO_EXP_MAXOBJ) return;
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
            const bp_val *w = v->u.dict.kvs[i].val;
            if (k && strcmp(k, "Parent") == 0) continue;
            if (x->fuentes && k && w && w->type == BP_VAL_REF && strncmp(k, "FontFile", 8) == 0) {
                const int antes = x->nsig;
                bp_fijo_exp_ver(x, w->u.ref.num);
                if (x->nsig > antes) x->sig[antes] = -w->u.ref.num;
                continue;
            }
            if (x->solo && !(k && (strcmp(k, "FontDescriptor") == 0 || strcmp(k, "DescendantFonts") == 0))) continue;
            bp_fijo_exp_andar(x, w, prof + 1);
        }
        break;
    case BP_VAL_STREAM: bp_fijo_exp_andar(x, v->u.stream.dict, prof + 1); break;
    default: break;
    }
}
/* Dónde empieza lo que hay en el objeto num, si no vive en un object stream y la tabla lleva a él; si no, 0. En *fin, hasta dónde se
 * mira. */
static size_t bp_fijo_donde(const bp_doc *doc, int num, size_t *fin) {
    if (num <= 0 || num >= doc->xref_cap) return 0;
    const bp_xref_entry e = bp_xref_get(doc, num);
    const size_t off = (size_t)BP_XREF_HIGH(e);
    size_t p = 0;
    int64_t n = 0, g = 0;
    if (BP_XREF_TYPE(e) != 1 || off >= doc->data_len) return 0;
    *fin = doc->data_len - off < BP_FIJO_EXP_SUELTO ? doc->data_len : off + BP_FIJO_EXP_SUELTO;
    if (!cabecera_objeto(doc, off, *fin, &p, &n, &g) || n != num) return 0;
    skip_ws_comments(doc->data, *fin, &p);
    return p;
}
/* El objeto num sin inflar ni reparar nada ni salir de él más que por la /Length: su diccionario o, si es un flujo que acaba donde
 * dice, el flujo. NULL si no es eso o no cabe en BP_FIJO_EXP_SUELTO. */
static bp_val *bp_fijo_suelto(bp_doc *doc, bp_arena *a, int num, bool flujo) {
    const uint8_t *const b = doc->data;
    size_t fin = 0, ini = bp_fijo_donde(doc, num, &fin), p = ini;
    if (ini == 0) return NULL;
    bp_val *v = parse_obj_depth(NULL, a, b, fin, &p, 0, num); /* sin documento no busca el flujo */
    if (!flujo || !v || v->type != BP_VAL_DICT) return v;
    const bp_val *l = bp_dict_get(v, "Length");
    int64_t n = l && l->type == BP_VAL_INT ? l->u.i : -1;
    if (l && l->type == BP_VAL_REF) {
        size_t hasta = 0, q = bp_fijo_donde(doc, l->u.ref.num, &hasta);
        if (q == 0 || !parse_uint_token(b, hasta, &q, &n)) return NULL;
    }
    skip_ws_comments(b, fin, &p);
    if (n < 0 || fin - p < 8 || memcmp(b + p, "stream", 6) != 0) return NULL;
    p += b[p + 6] == '\r' ? 7 : 6;
    p += b[p] == '\n';
    if (!bp_rep_largo_bien(b, doc->data_len, p, (size_t)n)) return NULL;
    return parse_obj_depth(doc, a, b, doc->data_len, &ini, 0, num);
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
    bp_cuenta_hilo = x->cuenta;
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
    bp_cuenta_hilo = x->cuenta;
    bp_arena a;
    bp_arena_init(&a, 64 * 1024);
    a.tope = BP_FIJO_EXP_BYTES;
    if (!x->solo) bp_fijo_exp_andar(x, x->res, 0);
    for (int ola = 0; ola < 64 && x->nsig > 0 && !a.lleno && !__atomic_load_n(&x->parar, __ATOMIC_RELAXED); ola++) {
        int *t = x->fr; x->fr = x->sig; x->sig = t;
        x->nfr = x->nsig; x->nsig = 0;
        /* object streams de esta oleada que faltan en la caché */
        x->nstm = 0; x->k = 0;
        pthread_mutex_lock(&doc->cache_mu);
        for (int i = 0; !x->solo && i < x->nfr && x->nstm < BP_FIJO_EXP_MAXSTM; i++) {
            int num = abs(x->fr[i]);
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
        for (int i = 0; i < x->nfr && !a.lleno && !__atomic_load_n(&x->parar, __ATOMIC_RELAXED); i++) {
            const int num = abs(x->fr[i]);
            const bool fuente = x->fr[i] < 0;
            bp_val *v = x->solo ? bp_fijo_suelto(doc, &a, num, fuente) : cargar_objeto(doc, &a, num, false);
            if (a.lleno) break; /* puede estar a medias */
            if (fuente) bp_kf_adelantar(doc, v);
            bp_fijo_exp_andar(x, v, 0);
            if (x->solo && a.total > BP_FIJO_EXP_SUELTO) { /* de lo leído solo se guardan los números */
                bp_arena_free(&a);
                bp_arena_init(&a, 64 * 1024);
            }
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
    if (KRIPTA_WEB || !doc || !resources || num_threads < 2) return NULL;
    pthread_mutex_lock(&doc->cache_mu); /* como el explorador al leer la xref */
    bool hay = bp_fijo_hay_objstm(doc, resources, 0);
    pthread_mutex_unlock(&doc->cache_mu);
    int faltan[64];
    int nf = 0;
    if (!hay) {
        const bp_val *fs = bp_dict_get(resources, "Font");
        bp_arena a;
        bp_arena_init(&a, 4 * 1024);
        if (fs && fs->type == BP_VAL_REF) fs = bp_kf_faltan(doc, fs, faltan, 1) == 1 ? bp_fijo_suelto(doc, &a, faltan[0], false) : NULL;
        if (fs && fs->type == BP_VAL_DICT) nf = bp_kf_faltan(doc, fs, faltan, 64);
        bp_arena_free(&a);
        if (nf == 0) return NULL;
    }
    bp_fijo_exp *x = (bp_fijo_exp *)calloc(1, sizeof(*x));
    if (!x) return NULL;
    x->vis = (int *)calloc(BP_FIJO_EXP_HASH, sizeof(int));
    x->fr = (int *)malloc(BP_FIJO_EXP_MAXOBJ * sizeof(int));
    x->sig = (int *)malloc(BP_FIJO_EXP_MAXOBJ * sizeof(int));
    x->doc = doc;
    x->cuenta = bp_cuenta_de(doc);
    x->res = resources;
    x->nt = num_threads;
    x->fuentes = bp_kf_adelanto_abrir(doc, num_threads);
    x->solo = !hay;
    const bool cabe = x->vis && x->fr && x->sig;
    for (int i = 0; cabe && i < nf; i++) bp_fijo_exp_ver(x, faltan[i]);
    if (!cabe || (x->solo && !x->fuentes) || bp_pthread_create_small(&x->th, bp_fijo_explorador, x) != 0) {
        if (x->fuentes) bp_kf_adelanto_cerrar(doc);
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
    if (x->fuentes) bp_kf_adelanto_cerrar(x->doc);
    free(x->vis); free(x->fr); free(x->sig); free(x);
}
