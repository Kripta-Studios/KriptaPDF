/* SPDX-License-Identifier: AGPL-3.0-only */
/* Contenido opcional (ISO 32000-1, 8.11). Kripta Studios, 2026-12-20. Incluido por bp_pdf.c.
 *
 * Al abrir: de /OCProperties /D se sacan los OCG apagados (BaseState /OFF apaga todos los de /OCGs salvo los
 * de /ON; si no, los de /OFF) y se guardan ordenados en doc->oc_off. Si no hay ninguno, nada cambia en el
 * dibujo. Después, bp_oc_visible decide un OCG (por número de objeto) o un OCMD (/VE, o /OCGs con /P:
 * AllOn, AnyOn —por omisión—, AnyOff, AllOff). El intérprete (bp_render.c) oculta las secuencias
 * /OC ... BDC ... EMC y los XObject con /OC que no sean visibles. */

#define BP_OC_MAX 65536
#define BP_OC_PROF 16
/* Pasos de evaluación (nodos de /VE y elementos de /OCGs) de todo el documento. Lo que se evalúa por referencia se
 * recuerda (doc->oc_memo), así que un documento normal gasta unos pocos por objeto de contenido opcional y uno por
 * BDC; agotados, lo que quede se da por visible. Sin memoria ni tope, un /VE cuyo nivel repite k veces la
 * referencia al siguiente costaba k^16. */
#define BP_OC_PASOS ((int64_t)1 << 26)

static int bp_oc_cmp(const void *a, const void *b) {
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

static int bp_oc_refs(bp_doc *doc, bp_val *arr, int *out, int n, int cap) {
    arr = bp_resolve(doc, &doc->meta_arena, arr);
    if (!arr || arr->type != BP_VAL_ARRAY) return n;
    for (int i = 0; i < arr->u.arr.len && n < cap; i++) {
        bp_val *e = arr->u.arr.items[i];
        if (e && e->type == BP_VAL_REF && e->u.ref.num > 0) out[n++] = e->u.ref.num;
    }
    return n;
}

static bool bp_oc_esta(const int *v, int n, int num) {
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (v[mid] == num) return true;
        if (v[mid] < num) lo = mid + 1;
        else hi = mid;
    }
    return false;
}

static void bp_oc_cargar(bp_doc *doc, bp_val *catalog) {
    doc->oc_off = NULL;
    doc->oc_n_off = 0;
    bp_arena *ar = &doc->meta_arena;
    bp_val *ocp = bp_dict_get_resolved(doc, ar, catalog, "OCProperties");
    if (!ocp || ocp->type != BP_VAL_DICT) return;
    bp_val *d = bp_dict_get_resolved(doc, ar, ocp, "D");
    if (!d || d->type != BP_VAL_DICT) return;
    int *off = (int *)malloc(BP_OC_MAX * sizeof(int));
    if (!off) return;
    int n = 0;
    if (bp_val_is_name(bp_dict_get_resolved(doc, ar, d, "BaseState"), "OFF")) {
        int *on = (int *)malloc(BP_OC_MAX * sizeof(int));
        if (on) {
            int non = bp_oc_refs(doc, bp_dict_get(d, "ON"), on, 0, BP_OC_MAX);
            qsort(on, (size_t)non, sizeof(int), bp_oc_cmp);
            int ntodos = bp_oc_refs(doc, bp_dict_get(ocp, "OCGs"), off, 0, BP_OC_MAX);
            for (int i = 0; i < ntodos; i++)
                if (!bp_oc_esta(on, non, off[i])) off[n++] = off[i];
            free(on);
        }
    } else {
        n = bp_oc_refs(doc, bp_dict_get(d, "OFF"), off, 0, BP_OC_MAX);
    }
    if (n > 0) {
        qsort(off, (size_t)n, sizeof(int), bp_oc_cmp);
        int *v = (int *)bp_arena_alloc(ar, (size_t)n * sizeof(int));
        if (v) {
            memcpy(v, off, (size_t)n * sizeof(int));
            doc->oc_off = v;
            doc->oc_n_off = n;
        }
        uint8_t *m = doc->xref_cap > 0 ? (uint8_t *)bp_arena_alloc(ar, (size_t)doc->xref_cap) : NULL;
        if (m) {
            memset(m, 0, (size_t)doc->xref_cap);
            doc->oc_memo = m;
            doc->oc_memo_n = doc->xref_cap;
        }
    }
    free(off);
}

static bool bp_oc_paso(bp_doc *doc) {
    return __atomic_add_fetch(&doc->oc_pasos, 1, __ATOMIC_RELAXED) <= BP_OC_PASOS;
}

/* Lo recordado de la referencia v en el contexto sh (0: bp_oc_vis, 2: bp_oc_ve): 0 nada, 1 visible, 2 oculto (3, dos
 * evaluaciones distintas por el límite de profundidad: visible). */
static int bp_oc_memo(const bp_doc *doc, const bp_val *v, int sh) {
    if (!v || v->type != BP_VAL_REF || v->u.ref.num <= 0 || v->u.ref.num >= doc->oc_memo_n) return 0;
    return (__atomic_load_n(&doc->oc_memo[v->u.ref.num], __ATOMIC_RELAXED) >> sh) & 3;
}

static bool bp_oc_recordar(bp_doc *doc, const bp_val *v, int sh, bool vis) {
    if (v && v->type == BP_VAL_REF && v->u.ref.num > 0 && v->u.ref.num < doc->oc_memo_n)
        __atomic_or_fetch(&doc->oc_memo[v->u.ref.num], (uint8_t)((vis ? 1 : 2) << sh), __ATOMIC_RELAXED);
    return vis;
}

static bool bp_oc_vis(bp_doc *doc, bp_arena *arena, const bp_val *v, int prof);

/* Expresión de visibilidad /VE: [/And e...], [/Or e...], [/Not e]; e es un OCG o otra expresión. */
static bool bp_oc_ve_eval(bp_doc *doc, bp_arena *arena, bp_val *ve, int prof);
static bool bp_oc_ve(bp_doc *doc, bp_arena *arena, bp_val *ve, int prof) {
    if (!ve || prof > BP_OC_PROF || !bp_oc_paso(doc)) return true;
    int m = bp_oc_memo(doc, ve, 2);
    if (m) return m != 2;
    return bp_oc_recordar(doc, ve, 2, bp_oc_ve_eval(doc, arena, ve, prof));
}

static bool bp_oc_ve_eval(bp_doc *doc, bp_arena *arena, bp_val *ve, int prof) {
    bp_val *res = bp_resolve(doc, arena, ve);
    if (!res) return true;
    if (res->type != BP_VAL_ARRAY) return bp_oc_vis(doc, arena, ve, prof + 1); /* el OCG, con su número */
    ve = res;
    if (ve->u.arr.len < 1) return true;
    bp_val *op = bp_resolve(doc, arena, ve->u.arr.items[0]);
    if (!op || op->type != BP_VAL_NAME) return true;
    if (bp_val_is_name(op, "Not")) {
        if (ve->u.arr.len < 2) return true;
        return !bp_oc_ve(doc, arena, ve->u.arr.items[1], prof + 1);
    }
    bool y = bp_val_is_name(op, "And");
    if (!y && !bp_val_is_name(op, "Or")) return true;
    bool r = y;
    for (int i = 1; i < ve->u.arr.len; i++) {
        bool e = bp_oc_ve(doc, arena, ve->u.arr.items[i], prof + 1);
        r = y ? (r && e) : (r || e);
    }
    return r;
}

static bool bp_oc_vis_eval(bp_doc *doc, bp_arena *arena, const bp_val *v, int prof);
static bool bp_oc_vis(bp_doc *doc, bp_arena *arena, const bp_val *v, int prof) {
    if (!v || prof > BP_OC_PROF || !bp_oc_paso(doc)) return true;
    int m = bp_oc_memo(doc, v, 0);
    if (m) return m != 2;
    return bp_oc_recordar(doc, v, 0, bp_oc_vis_eval(doc, arena, v, prof));
}

static bool bp_oc_vis_eval(bp_doc *doc, bp_arena *arena, const bp_val *v, int prof) {
    int num = (v->type == BP_VAL_REF) ? v->u.ref.num : -1;
    bp_val *o = bp_resolve(doc, arena, (bp_val *)v);
    if (!o || o->type != BP_VAL_DICT) return num < 0 || !bp_oc_esta(doc->oc_off, doc->oc_n_off, num);
    if (!bp_val_is_name(bp_dict_get_resolved(doc, arena, o, "Type"), "OCMD"))
        return num < 0 || !bp_oc_esta(doc->oc_off, doc->oc_n_off, num);
    bp_val *ve = bp_dict_get(o, "VE");
    if (ve) return bp_oc_ve(doc, arena, ve, prof + 1);
    bp_val *ocgs = bp_dict_get(o, "OCGs");
    bp_val *ocgs_r = bp_resolve(doc, arena, ocgs);
    if (!ocgs_r) return true;
    bp_val *p = bp_dict_get_resolved(doc, arena, o, "P");
    bool all_on = bp_val_is_name(p, "AllOn"), any_off = bp_val_is_name(p, "AnyOff"),
         all_off = bp_val_is_name(p, "AllOff");
    int n_on = 0, n_tot = 0;
    if (ocgs_r->type == BP_VAL_ARRAY) {
        for (int i = 0; i < ocgs_r->u.arr.len; i++) {
            if (!bp_oc_paso(doc)) return true;
            bp_val *e = ocgs_r->u.arr.items[i];
            if (!e || e->type == BP_VAL_NULL) continue;
            n_tot++;
            if (e->type != BP_VAL_REF || !bp_oc_esta(doc->oc_off, doc->oc_n_off, e->u.ref.num)) n_on++;
        }
    } else {
        n_tot = 1;
        if (!ocgs || ocgs->type != BP_VAL_REF || !bp_oc_esta(doc->oc_off, doc->oc_n_off, ocgs->u.ref.num)) n_on = 1;
    }
    if (n_tot == 0) return true;
    if (all_on) return n_on == n_tot;
    if (any_off) return n_on < n_tot;
    if (all_off) return n_on == 0;
    return n_on > 0; /* AnyOn */
}

bool bp_oc_visible(bp_doc *doc, bp_arena *arena, const bp_val *v) {
    if (!doc || doc->oc_n_off <= 0) return true;
    return bp_oc_vis(doc, arena, v, 0);
}
