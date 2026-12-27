/* SPDX-License-Identifier: AGPL-3.0-only */
/* Contenido opcional (ISO 32000-1, 8.11). Kripta Studios, 2026. Solo lo incluye src/bp_pdf.c.
 *
 * Al abrir: de /OCProperties /D se sacan los OCG apagados (BaseState /OFF apaga todos los de /OCGs salvo los
 * de /ON; si no, los de /OFF), se les aplica lo que mandan los diccionarios de /AS del suceso View (8.11.4.4) y se
 * guardan ordenados en doc->oc_off. Después, bp_oc_visible decide un OCG (por número de objeto) o un OCMD (/VE, o /OCGs
 * con /P: AllOn, AnyOn —por omisión—, AnyOff, AllOff). Un OCG sin ninguna intención de las de la configuración (/Intent,
 * 8.11.2.3) no cuenta para nada: lo suyo se ve, y un OCMD hace como si no lo nombrara. El intérprete (bp_render.c)
 * oculta las secuencias /OC ... BDC ... EMC y los XObject con /OC que no sean visibles; lo primero, solo si
 * doc->oc_activo: hay algún OCG apagado, o en unos recursos un OCMD que se oculta aun con todos encendidos (AllOff,
 * AnyOff, /Not), que es lo que mira bp_oc_revisar.
 *
 * De /Usage se miran las categorías que dicen un estado (View, Print y Export). Zoom, User y Language dependen de quien
 * mira, y aquí no hay nadie: esos grupos se quedan como diga la configuración. */

#define BP_OC_MAX 65536
#define BP_OC_PROF 16
/* Pasos de evaluación (nodos de /VE y elementos de /OCGs) de una página. Lo que se evalúa por referencia se
 * recuerda (doc->oc_memo) y no vuelve a gastar, así que un documento normal gasta unos pocos por objeto de contenido
 * opcional; agotados, lo que quede se da por visible. Sin memoria ni tope, un /VE cuyo nivel repite k veces la
 * referencia al siguiente costaría k^16. */
#define BP_OC_PASOS ((int64_t)1 << 26)
#define BP_OC_BYTES ((int64_t)1 << 28) /* que se descodifican como mucho en cada página para decidirlas */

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

/* Lo que recomienda para el OCG ref un diccionario de /AS con las categorías cat: 1 encendido, 0 apagado, -1 nada. */
static int bp_oc_recomienda(bp_doc *doc, bp_arena *ar, bp_val *ref, const bp_val *cat) {
    static const char *const clases[3][2] = {{"View", "ViewState"}, {"Print", "PrintState"}, {"Export", "ExportState"}};
    bp_val *uso = bp_dict_get_resolved(doc, ar, bp_resolve(doc, ar, ref), "Usage");
    if (!uso || !cat || cat->type != BP_VAL_ARRAY) return -1;
    int r = -1;
    for (int i = 0; i < cat->u.arr.len && i < 16; i++) {
        const bp_val *c = bp_resolve(doc, ar, cat->u.arr.items[i]);
        for (int k = 0; k < 3; k++) {
            if (!bp_val_is_name(c, clases[k][0])) continue;
            const bp_val *e = bp_dict_get_resolved(doc, ar, bp_dict_get_resolved(doc, ar, uso, clases[k][0]), clases[k][1]);
            if (bp_val_is_name(e, "OFF")) r = 0;
            else if (bp_val_is_name(e, "ON") && r < 0) r = 1;
        }
    }
    return r;
}

/* Aplica /AS a los n OCG apagados de off; devuelve cuántos quedan. Un grupo que mandan varios se enciende solo si todos
 * lo encienden. */
static int bp_oc_automaticos(bp_doc *doc, bp_arena *ar, const bp_val *d, int *off, int n) {
    const bp_val *as = bp_dict_get_resolved(doc, ar, d, "AS");
    if (!as || as->type != BP_VAL_ARRAY) return n;
    int *manda[2] = {(int *)malloc(BP_OC_MAX * sizeof(int)), (int *)malloc(BP_OC_MAX * sizeof(int))}, m[2] = {0, 0};
    int pasos = BP_OC_MAX;
    for (int i = 0; manda[0] && manda[1] && i < as->u.arr.len && pasos-- > 0; i++) {
        const bp_val *a = bp_resolve(doc, ar, as->u.arr.items[i]);
        if (!a || a->type != BP_VAL_DICT || !bp_val_is_name(bp_dict_get_resolved(doc, ar, a, "Event"), "View")) continue;
        const bp_val *cat = bp_dict_get_resolved(doc, ar, a, "Category"), *g = bp_dict_get_resolved(doc, ar, a, "OCGs");
        for (int j = 0; g && g->type == BP_VAL_ARRAY && j < g->u.arr.len && pasos-- > 0; j++) {
            bp_val *e = g->u.arr.items[j];
            const int r = e && e->type == BP_VAL_REF && e->u.ref.num > 0 ? bp_oc_recomienda(doc, ar, e, cat) : -1;
            if (r >= 0) manda[r][m[r]++] = e->u.ref.num;
        }
    }
    if (m[1] > 0) {
        qsort(manda[1], (size_t)m[1], sizeof(int), bp_oc_cmp);
        int q = 0;
        for (int i = 0; i < n; i++)
            if (!bp_oc_esta(manda[1], m[1], off[i])) off[q++] = off[i];
        n = q;
    }
    for (int i = 0; i < m[0] && n < BP_OC_MAX; i++) off[n++] = manda[0][i];
    free(manda[0]);
    free(manda[1]);
    return n;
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
    n = bp_oc_automaticos(doc, ar, d, off, n);
    doc->oc_intencion = bp_dict_get_resolved(doc, ar, d, "Intent");
    const bp_val *todos = bp_dict_get_resolved(doc, ar, ocp, "OCGs");
    doc->oc_hay = n > 0 || (todos && todos->type == BP_VAL_ARRAY && todos->u.arr.len > 0);
    doc->oc_activo = n > 0;
    if (n > 0) {
        qsort(off, (size_t)n, sizeof(int), bp_oc_cmp);
        int *v = (int *)bp_arena_alloc(ar, (size_t)n * sizeof(int));
        if (v) {
            memcpy(v, off, (size_t)n * sizeof(int));
            doc->oc_off = v;
            doc->oc_n_off = n;
        }
    }
    if (doc->oc_hay) {
        uint32_t *m = doc->xref_cap > 0 ? (uint32_t *)bp_arena_alloc(ar, (size_t)doc->xref_cap * sizeof(uint32_t)) : NULL;
        if (m) {
            memset(m, 0, (size_t)doc->xref_cap * sizeof(uint32_t));
            doc->oc_memo = m;
            doc->oc_memo_n = doc->xref_cap;
        }
    }
    free(off);
}

static bool bp_oc_paso(bp_doc *doc) {
    return !bp_dec_agotada(doc) && __atomic_add_fetch(&bp_cuenta_de(doc)->pasos_capas, 1, __ATOMIC_RELAXED) <= BP_OC_PASOS;
}

/* Lo que se sabe de un OCG, un OCMD o una expresión: encendido (o visible), apagado, o que no cuenta. BP_OC_NO_SE: pasa de
 * BP_OC_PROF niveles o la página ha gastado los pasos o los bytes que tiene para esto, y entonces lo que lo pregunta se ve entero. */
enum { BP_OC_NO_SE, BP_OC_SI, BP_OC_NO, BP_OC_FUERA };
enum { BP_OC_VISTO = 1 << 6, BP_OC_HONDO = 1 << 7 }; /* en oc_memo: bp_oc_revisar, y que bp_oc_vis pasa del tope de niveles */

/* Lo recordado de la referencia v en el contexto sh (0: bp_oc_vis, 2: bp_oc_ve, 4: bp_oc_estado): BP_OC_NO_SE si nada, o uno de los
 * de arriba, con los niveles que tiene debajo (bits 8-12 o 13-17). Con ellos la respuesta es la misma se llegue por donde se
 * llegue, y no depende de qué página se dibujó antes. */
static int bp_oc_memo(const bp_doc *doc, const bp_val *v, int sh, int *alto) {
    if (!v || v->type != BP_VAL_REF || v->u.ref.num <= 0 || v->u.ref.num >= doc->oc_memo_n) return BP_OC_NO_SE;
    const uint32_t m = __atomic_load_n(&doc->oc_memo[v->u.ref.num], __ATOMIC_RELAXED);
    *alto = sh == 4 ? 0 : sh == 0 && (m & BP_OC_HONDO) ? BP_OC_PROF + 1 : (int)(m >> (sh ? 13 : 8) & 31u);
    return sh == 0 && (m & BP_OC_HONDO) ? BP_OC_SI : (int)(m >> sh & 3u);
}

static int bp_oc_recordar(bp_doc *doc, const bp_val *v, int sh, int r, int alto) {
    if (v && v->type == BP_VAL_REF && v->u.ref.num > 0 && v->u.ref.num < doc->oc_memo_n && !bp_dec_agotada(doc))
        __atomic_or_fetch(&doc->oc_memo[v->u.ref.num], (uint32_t)r << sh | (sh == 4 ? 0u : (uint32_t)alto << (sh ? 13 : 8)),
                          __ATOMIC_RELAXED);
    return r;
}

/* ¿Está el nombre s en /Intent, que es un nombre o una lista? Si falta, es /View. */
static bool bp_oc_intencion(bp_doc *doc, bp_arena *arena, const bp_val *v, const char *s) {
    if (!v || v->type == BP_VAL_NULL) return strcmp(s, "View") == 0;
    if (v->type == BP_VAL_NAME) return bp_val_is_name(v, s);
    if (v->type != BP_VAL_ARRAY) return strcmp(s, "View") == 0;
    for (int i = 0; i < v->u.arr.len && i < 16; i++)
        if (bp_val_is_name(bp_resolve(doc, arena, v->u.arr.items[i]), s)) return true;
    return false;
}

/* El estado del OCG v, que es una referencia. */
static int bp_oc_estado(bp_doc *doc, bp_arena *arena, const bp_val *v) {
    if (!v || v->type == BP_VAL_NULL) return BP_OC_FUERA;
    if (v->type != BP_VAL_REF) return BP_OC_SI;
    int alto;
    const int m = bp_oc_memo(doc, v, 4, &alto);
    if (m) return m;
    int r = bp_oc_esta(doc->oc_off, doc->oc_n_off, v->u.ref.num) ? BP_OC_NO : BP_OC_SI;
    const bp_val *o = bp_resolve(doc, arena, (bp_val *)v), *conf = doc->oc_intencion;
    if (!o || o->type == BP_VAL_NULL) {
        r = BP_OC_FUERA; /* un objeto borrado */
    } else if (o->type == BP_VAL_DICT && !bp_oc_intencion(doc, arena, conf, "All")) { /* All: de ISO 32000-2 */
        const bp_val *suya = bp_dict_get_resolved(doc, arena, o, "Intent");
        bool alguna = false;
        if (!suya || suya->type != BP_VAL_ARRAY) {
            alguna = bp_oc_intencion(doc, arena, conf, suya && suya->type == BP_VAL_NAME ? suya->u.str.s : "View");
        } else {
            for (int i = 0; i < suya->u.arr.len && i < 16 && !alguna; i++) {
                const bp_val *e = bp_resolve(doc, arena, suya->u.arr.items[i]);
                alguna = e && e->type == BP_VAL_NAME && bp_oc_intencion(doc, arena, conf, e->u.str.s);
            }
        }
        if (!alguna) r = BP_OC_FUERA;
    }
    return bp_oc_recordar(doc, v, 4, r, 0);
}

/* Lo que está prof niveles por debajo de lo que se pregunta; en *alto, cuántos tiene debajo. */
static int bp_oc_vis(bp_doc *doc, bp_arena *arena, const bp_val *v, int prof, int *alto);

/* Expresión de visibilidad /VE: [/And e...], [/Or e...], [/Not e]; e es un OCG o otra expresión. */
static int bp_oc_ve_eval(bp_doc *doc, bp_arena *arena, bp_val *ve, int prof, int *alto);
static int bp_oc_ve(bp_doc *doc, bp_arena *arena, bp_val *ve, int prof, int *alto) {
    *alto = 0;
    if (prof > BP_OC_PROF) return BP_OC_NO_SE;
    if (!ve) return BP_OC_SI;
    int r = bp_oc_memo(doc, ve, 2, alto);
    if (r) return prof + *alto > BP_OC_PROF ? BP_OC_NO_SE : r;
    *alto = 0;
    if (!bp_oc_paso(doc)) return BP_OC_NO_SE;
    r = bp_oc_ve_eval(doc, arena, ve, prof, alto);
    return r ? bp_oc_recordar(doc, ve, 2, r, *alto) : r;
}

static int bp_oc_ve_eval(bp_doc *doc, bp_arena *arena, bp_val *ve, int prof, int *alto) {
    bp_val *res = bp_resolve(doc, arena, ve);
    int n;
    if (!res) return BP_OC_SI;
    if (res->type != BP_VAL_ARRAY) { /* el OCG, con su número */
        const int e = bp_oc_vis(doc, arena, ve, prof + 1, &n);
        *alto = n + 1;
        return e;
    }
    ve = res;
    if (ve->u.arr.len < 1) return BP_OC_SI;
    bp_val *op = bp_resolve(doc, arena, ve->u.arr.items[0]);
    if (!op || op->type != BP_VAL_NAME) return BP_OC_SI;
    if (bp_val_is_name(op, "Not")) {
        if (ve->u.arr.len < 2) return BP_OC_SI;
        const int e = bp_oc_ve(doc, arena, ve->u.arr.items[1], prof + 1, &n);
        *alto = n + 1;
        return e == BP_OC_FUERA || e == BP_OC_NO_SE ? e : e == BP_OC_SI ? BP_OC_NO : BP_OC_SI;
    }
    const bool y = bp_val_is_name(op, "And");
    if (!y && !bp_val_is_name(op, "Or")) return BP_OC_SI;
    int r = BP_OC_FUERA;
    for (int i = 1; i < ve->u.arr.len; i++) {
        const int e = bp_oc_ve(doc, arena, ve->u.arr.items[i], prof + 1, &n);
        if (e == BP_OC_NO_SE) return e;
        if (*alto < n + 1) *alto = n + 1;
        if (e == BP_OC_FUERA) continue;
        if (r == BP_OC_FUERA || e == (y ? BP_OC_NO : BP_OC_SI)) r = e;
    }
    return ve->u.arr.len > 1 ? r : BP_OC_SI; /* sin operandos no dice nada */
}

static int bp_oc_vis_eval(bp_doc *doc, bp_arena *arena, const bp_val *v, int prof, int *alto) {
    bp_val *o = bp_resolve(doc, arena, (bp_val *)v);
    if (!o || o->type != BP_VAL_DICT || !bp_val_is_name(bp_dict_get_resolved(doc, arena, o, "Type"), "OCMD"))
        return bp_oc_estado(doc, arena, v);
    bp_val *ve = bp_dict_get(o, "VE");
    if (ve) {
        int n;
        const int e = bp_oc_ve(doc, arena, ve, prof + 1, &n);
        *alto = n + 1;
        return e;
    }
    bp_val *ocgs = bp_dict_get(o, "OCGs");
    bp_val *ocgs_r = bp_resolve(doc, arena, ocgs);
    if (!ocgs_r) return BP_OC_SI;
    bp_val *p = bp_dict_get_resolved(doc, arena, o, "P");
    bool all_on = bp_val_is_name(p, "AllOn"), any_off = bp_val_is_name(p, "AnyOff"),
         all_off = bp_val_is_name(p, "AllOff");
    int n_on = 0, n_tot = 0;
    if (ocgs_r->type == BP_VAL_ARRAY) {
        for (int i = 0; i < ocgs_r->u.arr.len; i++) {
            if (!bp_oc_paso(doc)) return BP_OC_NO_SE;
            const int e = bp_oc_estado(doc, arena, ocgs_r->u.arr.items[i]);
            n_tot += e != BP_OC_FUERA;
            n_on += e == BP_OC_SI;
        }
    } else {
        const int e = bp_oc_estado(doc, arena, ocgs);
        n_tot = e != BP_OC_FUERA;
        n_on = e == BP_OC_SI;
    }
    if (n_tot == 0) return BP_OC_SI;
    const bool r = all_on ? n_on == n_tot : any_off ? n_on < n_tot : all_off ? n_on == 0 : n_on > 0; /* AnyOn */
    return r ? BP_OC_SI : BP_OC_NO;
}

static int bp_oc_vis(bp_doc *doc, bp_arena *arena, const bp_val *v, int prof, int *alto) {
    *alto = 0;
    if (prof > BP_OC_PROF) return BP_OC_NO_SE;
    if (!v) return BP_OC_SI;
    int r = bp_oc_memo(doc, v, 0, alto);
    if (r) return prof + *alto > BP_OC_PROF ? BP_OC_NO_SE : r;
    *alto = 0;
    if (!bp_oc_paso(doc)) return BP_OC_NO_SE;
    r = bp_oc_vis_eval(doc, arena, v, prof, alto);
    if (r) return bp_oc_recordar(doc, v, 0, r, *alto);
    if (prof == 0 && bp_oc_paso(doc)) /* es por los niveles, y lo será siempre */
        (void)bp_oc_recordar(doc, v, 0, BP_OC_HONDO, 0);
    return r;
}

bool bp_oc_visible(bp_doc *doc, bp_arena *arena, const bp_val *v) {
    if (!doc || !doc->oc_hay || !v) return true;
    int alto;
    int r = bp_oc_memo(doc, v, 0, &alto);
    if (r) return r != BP_OC_NO;
    /* Se decide con una cuenta aparte: aunque la página ya no pueda descodificar más, la respuesta es la de siempre y se recuerda.
     * Si se acaba esta otra, se deja de evaluar en seco. */
    bp_cuenta *const cuenta = bp_cuenta_de(doc);
    const int64_t desde = bp_dec_para(doc, BP_OC_BYTES);
    const int64_t dec = desde + __atomic_load_n(&cuenta->dec_capas, __ATOMIC_RELAXED);
    const int64_t pasos = __atomic_load_n(&cuenta->pasos_capas, __ATOMIC_RELAXED);
    bp_cuenta aparte = {.dec_pagina = dec, .pasos_capas = pasos}, *const fuera = bp_cuenta_abrir(&aparte);
    r = bp_oc_vis(doc, arena, v, 0, &alto);
    bp_cuenta_abrir(fuera);
    __atomic_add_fetch(&cuenta->dec_capas, aparte.dec_pagina - dec, __ATOMIC_RELAXED);
    __atomic_add_fetch(&cuenta->pasos_capas, aparte.pasos_capas - pasos, __ATOMIC_RELAXED);
    return r != BP_OC_NO;
}

void bp_oc_revisar(bp_doc *doc, bp_arena *arena, const bp_val *resources) {
    if (!doc->oc_hay || bp_oc_activo(doc)) return;
    const bp_cuenta *const cuenta = bp_cuenta_de(doc);
#define BP_OC_PUEDE(c) (__atomic_load_n(&(c)->dec_capas, __ATOMIC_RELAXED) < BP_OC_BYTES - 4096 && __atomic_load_n(&(c)->pasos_capas, __ATOMIC_RELAXED) <= BP_OC_PASOS)
    if (!BP_OC_PUEDE(cuenta)) return;
    const bp_val *p = bp_dict_get_resolved(doc, arena, resources, "Properties");
    if (!p || p->type != BP_VAL_DICT) return;
    uint32_t *memo = p->u.dict.obj_num > 0 && p->u.dict.obj_num < doc->oc_memo_n ? &doc->oc_memo[p->u.dict.obj_num] : NULL;
    if (memo && (__atomic_load_n(memo, __ATOMIC_RELAXED) & BP_OC_VISTO)) return;
    for (int i = 0; i < p->u.dict.len; i++) {
        if (bp_oc_visible(doc, arena, p->u.dict.kvs[i].val)) continue;
        __atomic_store_n(&doc->oc_activo, true, __ATOMIC_RELAXED);
        return;
    }
    if (memo && BP_OC_PUEDE(cuenta)) __atomic_or_fetch(memo, (uint32_t)BP_OC_VISTO, __ATOMIC_RELAXED);
#undef BP_OC_PUEDE
}
