/* SPDX-License-Identifier: AGPL-3.0-only */
/* P3 (Kripta Studios, 2026-12-18; paralelo_p/PLAN.md §3). Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). Lo incluye src/bp_pdf.c justo después de k3_index, solo con KRIPTA_P3 y
 * KRIPTA_K3. Partes en serie del índice de páginas con K3 (perfil del PC, §3.1 del plan):
 *
 *  1. Verificación K3 sin cambios: las mismas preguntas de k3_index (raíz en el rango 0, sin
 *     rechazos, arranques suficientes) y el mismo k3_check por rangos. El bucle final que recorre
 *     las n posiciones para encontrar las que llevan atributos se hace por rangos en paralelo;
 *     el registro de los atributos (pocos) sigue en serie y en el mismo orden de página.
 *  2. Si la propuesta por /Count no sirve (rechazo, arranques insuficientes o k3_check falla),
 *     antes de ir al DFS en serie se calcula el rango de cada nodo /Pages SIN /Count: el árbol
 *     de una sola rama es una lista enlazada (nodo -> último hijo) y su rango es la suma de
 *     hojas de los nodos anteriores. Se calcula con un conjunto de jefes (nodos cuyo número de
 *     objeto es múltiplo de BP_P3_PASO, más la raíz): cada hilo recorre los tramos entre jefes,
 *     un paso en serie suma los tramos (unos n/PASO) y otro paso en paralelo escribe los rangos.
 *     Esos rangos pasan por el MISMO k3_check y el mismo registro de atributos: /Count no se
 *     usa para nada y la verificación es la de K0+K3. Si algo no cuadra se devuelve false y el
 *     llamador hace el DFS de K0.
 * Ninguna de las dos partes modifica ctx->nodes. */
#ifndef BP_P3_INC
#define BP_P3_INC

#ifndef BP_P3_PASO
#define BP_P3_PASO 64
#endif

typedef struct bp_p3_attr_rango {
    k3_range chk;      /* el rango de k3_check, sin cambios */
    int *pos;          /* posiciones con K3_ATTR, en orden */
    int len, cap;
    bool ok;
} bp_p3_attr_rango;

/* En el mismo hilo: k3_check de K3 sobre el rango y, si pasa, la lista de posiciones con
 * atributos del mismo rango (una sola tanda de hilos, como k3_index). */
static void *bp_p3_attr_worker(void *arg) {
    bp_p3_attr_rango *r = (bp_p3_attr_rango *)arg;
    k3_check(&r->chk);
    if (!r->chk.ok) return NULL;
    for (int i = r->chk.begin; i < r->chk.end; i++) {
        if (!(k3_get(r->chk.ctx, i) & K3_ATTR)) continue;
        if (r->len == r->cap) {
            int nc = r->cap ? r->cap * 2 : 64;
            int *np = (int *)realloc(r->pos, (size_t)nc * sizeof(int));
            if (!np) return NULL;
            r->pos = np;
            r->cap = nc;
        }
        r->pos[r->len++] = i;
    }
    r->ok = true;
    return NULL;
}

/* Lanza fn sobre nt argumentos de tamaño tam: 1..nt-1 en hilos (en línea si falla la creación),
 * 0 en el llamador. Es el esquema de k3_index. */
static void bp_p3_lanzar(void *(*fn)(void *), void *base, size_t tam, int nt) {
    pthread_t th[64];
    bool ok[64] = {false};
    char *b = (char *)base;
    for (int t = 1; t < nt; t++) {
        ok[t] = bp_pthread_create_small(&th[t], fn, b + (size_t)t * tam) == 0;
        if (!ok[t]) fn(b + (size_t)t * tam);
    }
    fn(b);
    for (int t = 1; t < nt; t++) if (ok[t]) pthread_join(th[t], NULL);
}

/* Verificación y construcción del índice a partir de ctx->k3_rank, sea cual sea el origen de los
 * rangos. Es k3_index sin las comprobaciones de la propuesta por /Count, con el bucle de
 * atributos repartido por rangos. */
static bool bp_p3_verificar(pt_scan_ctx *ctx, int *pages, bp_page_tree_index *idx,
                            const mb_rec *mb, int nm, const rot_rec *rot, int nr,
                            const res_rec *res, int ns) {
    const int n = ctx->doc->page_count, nt = ctx->num_workers;
    if ((int)(k3_get(ctx, 0) & K3_ID) != ctx->doc->pages_root_obj_num) return false;
    bp_p3_attr_rango ar[64];
    for (int t = 0; t < nt; t++) {
        memset(&ar[t], 0, sizeof(ar[t]));
        ar[t].chk = (k3_range){ctx, pages, (int)((int64_t)n * t / nt),
                               (int)((int64_t)n * (t + 1) / nt), false};
    }
    bp_p3_lanzar(bp_p3_attr_worker, ar, sizeof(ar[0]), nt);
    bool todo = true;
    for (int t = 0; t < nt; t++) todo = todo && ar[t].chk.ok && ar[t].ok;

    bp_page_tree_index out;
    memset(&out, 0, sizeof(out));
    int cm = nm + 1, cr = nr + 1, cs = ns + 1;
    if (!todo) goto reject;
    if (nm) {
        out.mb_pages = malloc((size_t)cm * sizeof(*out.mb_pages));
        out.mb_rects = malloc((size_t)cm * sizeof(*out.mb_rects));
        if (!out.mb_pages || !out.mb_rects) goto reject;
    }
    if (nr) {
        out.rot_pages = malloc((size_t)cr * sizeof(*out.rot_pages));
        out.rot_vals = malloc((size_t)cr * sizeof(*out.rot_vals));
        if (!out.rot_pages || !out.rot_vals) goto reject;
    }
    if (ns) {
        out.res_pages = malloc((size_t)cs * sizeof(*out.res_pages));
        out.res_objs = malloc((size_t)cs * sizeof(*out.res_objs));
        out.res_node_objs = malloc((size_t)cs * sizeof(*out.res_node_objs));
        if (!out.res_pages || !out.res_objs || !out.res_node_objs) goto reject;
    }
    /* Mismo cuerpo que el bucle final de k3_index, solo sobre las posiciones con K3_ATTR (las
     * demás no hacían nada), en orden creciente de página. */
    for (int t = 0; t < nt; t++) {
        for (int q = 0; q < ar[t].len; q++) {
            const int i = ar[t].pos[q];
            uint32_t slot = k3_get(ctx, i);
            int obj = (int)(slot & K3_ID);
            const uint8_t attr = pt_node_attr(ctx->nodes[obj]);
            if (attr & PT_ATTR_MB) {
                const mb_rec *m = find_mb_rec(mb, nm, obj);
                if (!m || out.mb_count >= nm) goto reject;
                record_mb_override(&out, &cm, i, m->rect);
            }
            if (attr & PT_ATTR_ROT) {
                const rot_rec *r = find_rot_rec(rot, nr, obj);
                if (!r || out.rot_count >= nr) goto reject;
                record_rot_override(&out, &cr, i, r->rot);
            }
            if (attr & PT_ATTR_RES) {
                const res_rec *s = find_res_rec(res, ns, obj);
                if (!s || out.res_count >= ns) goto reject;
                record_res_override(&out, &cs, i, s->res_obj, obj);
            }
        }
    }
    if (out.mb_count != nm || out.rot_count != nr || out.res_count != ns) goto reject;
    if (nm > 1) record_mb_override(&out, &cm, n, out.mb_rects[0]);
    if (nr > 1) record_rot_override(&out, &cr, n, out.rot_vals[0]);
    if (ns > 1) record_res_override(&out, &cs, n, out.res_objs[0], out.res_node_objs[0]);
    for (int t = 0; t < nt; t++) free(ar[t].pos);
    *idx = out;
    return true;
reject:
    for (int t = 0; t < nt; t++) free(ar[t].pos);
    free(out.mb_pages); free(out.mb_rects);
    free(out.rot_pages); free(out.rot_vals);
    free(out.res_pages); free(out.res_objs); free(out.res_node_objs);
    return false;
}

/* ---- Rangos sin /Count: lista enlazada nodo -> último hijo, por conjunto de jefes ---- */

#define BP_P3_FIN   (-1)
#define BP_P3_MALO  (-2)

typedef struct bp_p3_lista {
    pt_scan_ctx *ctx;
    int n, cap, root, ncand;      /* candidatos: k = 0..ncand-1 -> objeto k*PASO; raíz aparte */
    int32_t *sig;                 /* por candidato: siguiente jefe, BP_P3_FIN o BP_P3_MALO */
    int32_t *suma;                /* hojas del tramo */
    int32_t *base;                /* rango del jefe; -1 si no es alcanzable desde la raíz */
    int32_t raiz_sig, raiz_suma;
    atomic_int prox;
    atomic_bool fallo;
} bp_p3_lista;

static inline bool bp_p3_es_jefe(const bp_p3_lista *L, int v) {
    return v == L->root || (v % BP_P3_PASO) == 0;
}

/* Un paso de la lista desde v (nodo /Pages). Devuelve las hojas de v y deja en *next el último
 * hijo si es /Pages, o BP_P3_FIN si es hoja. -1 si v no tiene la forma de una rama única. Solo lee. */
static inline int bp_p3_paso(const bp_p3_lista *L, int v, int *next) {
    const pt_scan_ctx *ctx = L->ctx;
    const uint64_t nv = ctx->nodes[v];
    if (pt_node_kind(nv) != 1) return -1;
    const int kids = pt_node_klen(nv);
    if (kids < 1 || kids > L->n) return -1;
    const int tail = pt_node_kid(ctx, nv, kids - 1);
    if (tail < 1 || tail >= L->cap) return -1;
    const int kt = pt_node_kind(ctx->nodes[tail]);
    if (kt == 1) {
        if (kids < 2) return -1;   /* k3_check exige al menos una hoja por nodo */
        *next = tail;
        return kids - 1;
    }
    if (kt != 2) return -1;
    *next = BP_P3_FIN;
    return kids;
}

/* Recorre el tramo que empieza en el jefe v hasta el siguiente jefe o el final. Con escribir,
 * pone los rangos a partir de r0 en ctx->k3_rank (misma codificación que k3_propose). */
static bool bp_p3_tramo(bp_p3_lista *L, int v, int64_t r0, bool escribir,
                        int32_t *sig_out, int32_t *suma_out) {
    int64_t suma = 0;
    for (;;) {
        int next = 0;
        int hojas = bp_p3_paso(L, v, &next);
        if (hojas < 1) return false;
        if (escribir) {
            const int64_t r = r0 + suma;
            if (r < 0 || r >= L->n) return false;
            const uint8_t attr = pt_node_attr(L->ctx->nodes[v]);
            atomic_store_explicit(&L->ctx->k3_rank[r], (uint32_t)v | (attr ? K3_ATTR : 0u),
                                  memory_order_relaxed);
        }
        suma += hojas;
        if (suma > L->n) return false;
        if (next == BP_P3_FIN) { *sig_out = BP_P3_FIN; break; }
        v = next;
        if (bp_p3_es_jefe(L, v)) { *sig_out = v; break; }
    }
    *suma_out = (int32_t)suma;
    return true;
}

static void *bp_p3_medir_worker(void *arg) {
    bp_p3_lista *L = (bp_p3_lista *)arg;
    for (;;) {
        int k = atomic_fetch_add_explicit(&L->prox, 1, memory_order_relaxed);
        if (k >= L->ncand) break;
        const int v = k * BP_P3_PASO;
        L->sig[k] = BP_P3_MALO;
        if (v <= 0 || v >= L->cap || v == L->root) continue;
        if (pt_node_kind(L->ctx->nodes[v]) != 1) continue;
        int32_t s = 0, z = 0;
        if (bp_p3_tramo(L, v, 0, false, &s, &z)) { L->sig[k] = s; L->suma[k] = z; }
    }
    return NULL;
}

static void *bp_p3_escribir_worker(void *arg) {
    bp_p3_lista *L = (bp_p3_lista *)arg;
    for (;;) {
        int k = atomic_fetch_add_explicit(&L->prox, 1, memory_order_relaxed);
        if (k >= L->ncand) break;
        if (L->base[k] < 0) continue;
        int32_t s = 0, z = 0;
        if (!bp_p3_tramo(L, k * BP_P3_PASO, L->base[k], true, &s, &z))
            atomic_store_explicit(&L->fallo, true, memory_order_relaxed);
    }
    return NULL;
}

/* Rellena ctx->k3_rank (que se pone a cero) con los rangos de la rama única desde la raíz, sin
 * mirar /Count. false si el árbol no tiene esa forma o no cuadra con page_count. */
static bool bp_p3_rangos(pt_scan_ctx *ctx) {
    const int n = ctx->doc->page_count, cap = ctx->doc->xref_cap, nt = ctx->num_workers;
    const int root = ctx->doc->pages_root_obj_num;
    if (!ctx->k3_rank || n < 1 || root <= 0 || root >= cap || nt < 2 || nt > 64) return false;
    bp_p3_lista L;
    memset(&L, 0, sizeof(L));
    L.ctx = ctx; L.n = n; L.cap = cap; L.root = root;
    L.ncand = (cap + BP_P3_PASO - 1) / BP_P3_PASO;
    L.sig = (int32_t *)malloc((size_t)L.ncand * sizeof(int32_t));
    L.suma = (int32_t *)malloc((size_t)L.ncand * sizeof(int32_t));
    L.base = (int32_t *)malloc((size_t)L.ncand * sizeof(int32_t));
    bool ok = false;
    if (!L.sig || !L.suma || !L.base) goto fin;
    memset(ctx->k3_rank, 0, (size_t)n * sizeof(*ctx->k3_rank));
    for (int k = 0; k < L.ncand; k++) L.base[k] = -1;

    /* 1. Tramos entre jefes, en paralelo (solo lectura). */
    atomic_init(&L.prox, 0);
    atomic_init(&L.fallo, false);
    {
        bp_p3_lista *args[64];
        for (int t = 0; t < nt; t++) args[t] = &L;
        pthread_t th[64];
        bool lan[64] = {false};
        for (int t = 1; t < nt; t++) lan[t] = bp_pthread_create_small(&th[t], bp_p3_medir_worker, args[t]) == 0;
        bp_p3_medir_worker(&L);
        for (int t = 1; t < nt; t++) if (lan[t]) pthread_join(th[t], NULL);
    }
    if (!bp_p3_tramo(&L, root, 0, false, &L.raiz_sig, &L.raiz_suma)) goto fin;

    /* 2. Suma de tramos desde la raíz, en serie (un tramo por jefe). Cada tramo suma >= 1, así
     *    que un ciclo hace pasar de n y se rechaza. */
    int64_t base = L.raiz_suma;
    int32_t v = L.raiz_sig;
    while (v != BP_P3_FIN) {
        if (base >= n) goto fin;
        const int k = v / BP_P3_PASO;
        if (v % BP_P3_PASO != 0 || k >= L.ncand || L.sig[k] == BP_P3_MALO || L.base[k] >= 0) goto fin;
        L.base[k] = (int32_t)base;
        base += L.suma[k];
        v = L.sig[k];
    }
    if (base != n) goto fin;

    /* 3. Escritura de rangos, en paralelo: tramos disjuntos que cubren [0, n). */
    {
        int32_t s = 0, z = 0;
        if (!bp_p3_tramo(&L, root, 0, true, &s, &z)) goto fin;
    }
    atomic_store(&L.prox, 0);
    {
        pthread_t th[64];
        bool lan[64] = {false};
        for (int t = 1; t < nt; t++) lan[t] = bp_pthread_create_small(&th[t], bp_p3_escribir_worker, &L) == 0;
        bp_p3_escribir_worker(&L);
        for (int t = 1; t < nt; t++) if (lan[t]) pthread_join(th[t], NULL);
    }
    ok = !atomic_load(&L.fallo);
fin:
    free(L.sig);
    free(L.suma);
    free(L.base);
    return ok;
}

/* Sustituto de k3_index con P3: primero la propuesta por /Count de K3 (mismas condiciones),
 * luego los rangos sin /Count. Ambos pasan por bp_p3_verificar (k3_check). */
static bool bp_p3_index(pt_scan_ctx *ctx, int *pages, bp_page_tree_index *idx,
                        const mb_rec *mb, int nm, const rot_rec *rot, int nr,
                        const res_rec *res, int ns) {
    if (!ctx->k3_rank || !pages || !idx) return false;
    const int n = ctx->doc->page_count, nt = ctx->num_workers;
    if (nt < 2 || nt > 64 || n < 1 || nm < 0 || nr < 0 || ns < 0 ||
        nm > n || nr > n || ns > n || (nm && !mb) || (nr && !rot) || (ns && !res))
        return false;
    bool propuesta = ((int)(k3_get(ctx, 0) & K3_ID) == ctx->doc->pages_root_obj_num);
    int starts = 0;
    for (int t = 0; t < nt && propuesta; t++) {
        if (ctx->workers[t].k3_reject) propuesta = false;
        starts += ctx->workers[t].k3_starts;
    }
    if (propuesta && starts >= nt &&
        bp_p3_verificar(ctx, pages, idx, mb, nm, rot, nr, res, ns))
        return true;
    if (!bp_p3_rangos(ctx)) return false;
    return bp_p3_verificar(ctx, pages, idx, mb, nm, rot, nr, res, ns);
}

#if defined(KRIPTA_P3_FONDO)
/* P3_FONDO: las liberaciones grandes del final del índice (la tabla de nodos y los kids_pool)
 * se hacen en un hilo separado. No cambian ningún valor: esas zonas ya no se leen. */
typedef struct bp_p3_basura {
    void *nodes;
    size_t nodes_sz;
    int n;
    void *pool[64];
    size_t pool_sz[64];
} bp_p3_basura;

static void *bp_p3_basura_main(void *arg) {
    bp_p3_basura *b = (bp_p3_basura *)arg;
    for (int t = 0; t < b->n; t++) bp_vm_free(b->pool[t], b->pool_sz[t]);
    bp_vm_free(b->nodes, b->nodes_sz);
    free(b);
    return NULL;
}

/* Devuelve true si se ha encargado de todo (el llamador ya no libera nada de eso). */
static bool bp_p3_liberar_fondo(pt_scan_ctx *ctx, size_t nodes_sz) {
    if (nodes_sz < (4u << 20) || ctx->num_workers > 64) return false;
    bp_p3_basura *b = (bp_p3_basura *)calloc(1, sizeof(*b));
    if (!b) return false;
    b->nodes = ctx->nodes;
    b->nodes_sz = nodes_sz;
    b->n = ctx->num_workers;
    for (int t = 0; t < b->n; t++) {
        b->pool[t] = ctx->workers[t].kids_pool;
        b->pool_sz[t] = (size_t)ctx->workers[t].kids_cap * sizeof(int32_t);
    }
    pthread_t th;
    if (bp_pthread_create_small(&th, bp_p3_basura_main, b) != 0) {
        free(b);
        return false;
    }
    pthread_detach(th);
    return true;
}
#endif

#endif /* BP_P3_INC */
