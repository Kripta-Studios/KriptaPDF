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

#define BP_OC_AUTO (1 << 18) /* grupos que se miran en /AS */
/* Pasos de evaluación (nodos de /VE y elementos de /OCGs) de una página. Lo que se evalúa por referencia se
 * recuerda (doc->oc_memo) y no vuelve a gastar, así que un documento normal gasta unos pocos por objeto de contenido
 * opcional; agotados, lo que quede se da por visible. Sin memoria ni tope, n expresiones que repiten k veces la referencia
 * a la siguiente costarían k^n. */
#define BP_OC_PASOS ((int64_t)1 << 26)
#define BP_OC_BYTES ((int64_t)1 << 28) /* que se descodifican como mucho en cada página para decidirlas */

static int bp_oc_cmp(const void *a, const void *b) {
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

static int bp_oc_largo(const bp_val *v) { return v && v->type == BP_VAL_ARRAY ? v->u.arr.len : 0; }

/* Pone en out los números de las referencias de la lista arr; devuelve cuántas. */
static int bp_oc_refs(const bp_val *arr, int *out) {
    int n = 0;
    for (int i = 0; i < bp_oc_largo(arr); i++) {
        const bp_val *e = arr->u.arr.items[i];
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

static bool bp_oc_meter(int **v, int *n, int *cap, int x) {
    if (*n == *cap) {
        const int c = *cap ? 2 * *cap : 256;
        int *q = (int *)bp_o_falta(realloc(*v, (size_t)c * sizeof(int)));
        if (!q) return false;
        *v = q;
        *cap = c;
    }
    (*v)[(*n)++] = x;
    return true;
}

/* Aplica /AS a los n OCG apagados de *off, que crece si hace falta; devuelve cuántos quedan. Un grupo que mandan varios se enciende
 * solo si todos lo encienden. */
static int bp_oc_automaticos(bp_doc *doc, bp_arena *ar, const bp_val *d, int **off, int n) {
    const bp_val *as = bp_dict_get_resolved(doc, ar, d, "AS");
    int *manda[2] = {NULL, NULL}, m[2] = {0, 0}, cap[2] = {0, 0};
    int pasos = BP_OC_AUTO;
    for (int i = 0; i < bp_oc_largo(as) && pasos-- > 0; i++) {
        const bp_val *a = bp_resolve(doc, ar, as->u.arr.items[i]);
        if (!a || a->type != BP_VAL_DICT || !bp_val_is_name(bp_dict_get_resolved(doc, ar, a, "Event"), "View")) continue;
        const bp_val *cat = bp_dict_get_resolved(doc, ar, a, "Category"), *g = bp_dict_get_resolved(doc, ar, a, "OCGs");
        for (int j = 0; j < bp_oc_largo(g) && pasos-- > 0; j++) {
            bp_val *e = g->u.arr.items[j];
            if (!e || e->type != BP_VAL_REF || e->u.ref.num <= 0) continue;
            bp_arena t; /* los grupos no se quedan en la del documento */
            bp_arena_init(&t, 1024);
            const int r = bp_oc_recomienda(doc, &t, e, cat);
            bp_arena_free(&t);
            if (r >= 0 && !bp_oc_meter(&manda[r], &m[r], &cap[r], e->u.ref.num)) pasos = 0;
        }
    }
    if (m[1] > 0) {
        qsort(manda[1], (size_t)m[1], sizeof(int), bp_oc_cmp);
        int q = 0;
        for (int i = 0; i < n; i++)
            if (!bp_oc_esta(manda[1], m[1], (*off)[i])) (*off)[q++] = (*off)[i];
        n = q;
    }
    int *todos = m[0] > 0 ? (int *)bp_o_falta(realloc(*off, ((size_t)n + (size_t)m[0]) * sizeof(int))) : NULL;
    if (todos) {
        memcpy(todos + n, manda[0], (size_t)m[0] * sizeof(int));
        *off = todos;
        n += m[0];
    }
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
    const bool base_off = bp_val_is_name(bp_dict_get_resolved(doc, ar, d, "BaseState"), "OFF");
    const bp_val *todos = bp_dict_get_resolved(doc, ar, ocp, "OCGs");
    const bp_val *lista = base_off ? todos : bp_dict_get_resolved(doc, ar, d, "OFF");
    int *off = (int *)bp_o_falta(malloc(((size_t)bp_oc_largo(lista) + 1u) * sizeof(int)));
    if (!off) return;
    int n = bp_oc_refs(lista, off);
    if (base_off) {
        const bp_val *lon = bp_dict_get_resolved(doc, ar, d, "ON");
        int *on = (int *)bp_o_falta(malloc(((size_t)bp_oc_largo(lon) + 1u) * sizeof(int)));
        const int ntodos = n, non = on ? bp_oc_refs(lon, on) : 0;
        n = 0;
        if (on) {
            qsort(on, (size_t)non, sizeof(int), bp_oc_cmp);
            for (int i = 0; i < ntodos; i++)
                if (!bp_oc_esta(on, non, off[i])) off[n++] = off[i];
        }
        free(on);
    }
    n = bp_oc_automaticos(doc, ar, d, &off, n);
    doc->oc_intencion = bp_dict_get_resolved(doc, ar, d, "Intent");
    doc->oc_hay = n > 0 || bp_oc_largo(todos) > 0;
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
    return !bp_dec_agotada(doc) && __atomic_add_fetch(&bp_cuenta_de(doc)->pasos_capas, 1, __ATOMIC_RELAXED) <= BP_OC_PASOS;
}

/* Lo que se sabe de un OCG, un OCMD o una expresión: encendido (o visible), apagado, o que no cuenta. BP_OC_NO_SE: se llama a sí
 * misma, o la página ha gastado los pasos o los bytes que tiene para esto, y entonces lo que lo pregunta se ve entero.
 * BP_OC_BAJA: depende de sus operandos. */
enum { BP_OC_NO_SE, BP_OC_SI, BP_OC_NO, BP_OC_FUERA, BP_OC_BAJA };
/* En oc_memo: bp_oc_revisar, y que lleva a algo que se llama a sí mismo y será siempre BP_OC_NO_SE. */
enum { BP_OC_VISTO = 1 << 6, BP_OC_NUNCA = 1 << 7 };
/* Contextos de lo recordado: lo que pregunta el contenido, un operando de /VE, y el estado de un OCG. */
enum { BP_OC_RAIZ = 0, BP_OC_OPERANDO = 2, BP_OC_GRUPO = 4 };

static int bp_oc_numero(const bp_doc *doc, const bp_val *v) {
    return v && v->type == BP_VAL_REF && v->u.ref.num > 0 && v->u.ref.num < doc->oc_memo_n ? v->u.ref.num : 0;
}

/* Lo recordado de la referencia v en el contexto sh: BP_OC_NO_SE si nada, o uno de los de arriba. */
static int bp_oc_memo(const bp_doc *doc, const bp_val *v, int sh) {
    const int num = bp_oc_numero(doc, v);
    return num ? __atomic_load_n(&doc->oc_memo[num], __ATOMIC_RELAXED) >> sh & 3 : BP_OC_NO_SE;
}

static bool bp_oc_nunca(const bp_doc *doc, const bp_val *v) {
    const int num = bp_oc_numero(doc, v);
    return num && (__atomic_load_n(&doc->oc_memo[num], __ATOMIC_RELAXED) & BP_OC_NUNCA);
}

static void bp_oc_apuntar(bp_doc *doc, const bp_val *v, int bits) {
    const int num = bp_oc_numero(doc, v);
    if (num && !bp_dec_dudar(doc)) __atomic_or_fetch(&doc->oc_memo[num], (uint8_t)bits, __ATOMIC_RELAXED);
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
    const int m = bp_oc_memo(doc, v, BP_OC_GRUPO);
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
    bp_oc_apuntar(doc, v, r << BP_OC_GRUPO);
    return r;
}

/* Lo que vale un OCMD por sus /OCGs y /P. */
static int bp_oc_pertenece(bp_doc *doc, bp_arena *arena, const bp_val *o) {
    const bp_val *ocgs = bp_dict_get(o, "OCGs"), *lista = bp_resolve(doc, arena, (bp_val *)ocgs);
    if (!lista) return BP_OC_SI;
    const bp_val *p = bp_dict_get_resolved(doc, arena, o, "P");
    const bool all_on = bp_val_is_name(p, "AllOn"), any_off = bp_val_is_name(p, "AnyOff"), all_off = bp_val_is_name(p, "AllOff");
    const int n = lista->type == BP_VAL_ARRAY ? lista->u.arr.len : 1;
    int n_on = 0, n_tot = 0;
    for (int i = 0; i < n; i++) {
        if (!bp_oc_paso(doc)) return BP_OC_NO_SE;
        const int e = bp_oc_estado(doc, arena, lista->type == BP_VAL_ARRAY ? lista->u.arr.items[i] : ocgs);
        n_tot += e != BP_OC_FUERA;
        n_on += e == BP_OC_SI;
    }
    if (n_tot == 0) return BP_OC_SI;
    return (all_on ? n_on == n_tot : any_off ? n_on < n_tot : all_off ? n_on == 0 : n_on > 0) ? BP_OC_SI : BP_OC_NO; /* AnyOn */
}

/* Algo que depende de sus operandos: una expresión de visibilidad (/VE: [/And e...], [/Or e...], [/Not e]; e es un OCG u otra
 * expresión) o un OCMD, que vale lo que la suya. */
typedef struct bp_oc_marco {
    const bp_val *v, *e; /* de dónde sale, y la lista o, de un OCMD, su /VE */
    int i, fin;          /* el operando que se mira, y dónde acaban */
    char op;             /* 'A', 'O', 'N' o, de un OCMD, 'M' */
    uint8_t r;           /* lo que va dando */
} bp_oc_marco;

/* Lo que vale v, o BP_OC_BAJA, con sus operandos en m. raiz: lo pregunta el contenido, donde una lista no es una expresión. */
static int bp_oc_abrir(bp_doc *doc, bp_arena *arena, const bp_val *v, bool raiz, bp_oc_marco *m) {
    const bp_val *o = bp_resolve(doc, arena, (bp_val *)v);
    if (!o) return BP_OC_SI;
    if (o->type == BP_VAL_DICT && bp_val_is_name(bp_dict_get_resolved(doc, arena, o, "Type"), "OCMD")) {
        const bp_val *ve = bp_dict_get(o, "VE");
        if (!ve) return bp_oc_pertenece(doc, arena, o);
        *m = (bp_oc_marco){v, ve, 1, 2, 'M', BP_OC_FUERA};
        return BP_OC_BAJA;
    }
    if (o->type != BP_VAL_ARRAY || raiz) return bp_oc_estado(doc, arena, v);
    const bp_val *op = o->u.arr.len > 1 ? bp_resolve(doc, arena, o->u.arr.items[0]) : NULL; /* sin operandos no dice nada */
    const char c = bp_val_is_name(op, "And") ? 'A' : bp_val_is_name(op, "Or") ? 'O' : bp_val_is_name(op, "Not") ? 'N' : 0;
    if (!c) return BP_OC_SI;
    *m = (bp_oc_marco){v, o, 1, c == 'N' ? 2 : o->u.arr.len, c, BP_OC_FUERA};
    return BP_OC_BAJA;
}

/* Lo que vale v. Las expresiones se llaman unas a otras cuanto quieran: lo que está a medias va en una lista, no en la pila del
 * hilo. Cada objeto se evalúa una vez y se recuerda. La lista no tiene tope suyo: ocupa menos que los objetos que se han leído para
 * llegar tan abajo, y si lo tuviera, lo recordado dependería de por dónde se empieza a preguntar. */
static int bp_oc_decidir(bp_doc *doc, bp_arena *arena, const bp_val *v) {
    bp_oc_marco cortos[16], *m = cortos;
    int n = 0, cap = 16, r;
    int testigo = 0, sitio = 0, lim = 0; /* el número de un marco de la lista, cuál es y hasta cuántos vale (Brent): si vuelve, es un ciclo */
    bool nunca = false;
    for (;;) {
        r = v ? bp_oc_memo(doc, v, n ? BP_OC_OPERANDO : BP_OC_RAIZ) : BP_OC_SI;
        if (!r) {
            nunca = bp_oc_nunca(doc, v);
            if (nunca || !bp_oc_paso(doc)) break;
            if (n == cap) {
                bp_oc_marco *q = (bp_oc_marco *)bp_o_falta(malloc(2u * (size_t)cap * sizeof(*q)));
                if (!q) break;
                memcpy(q, m, (size_t)n * sizeof(*q));
                if (m != cortos) free(m);
                m = q;
                cap *= 2;
            }
            r = bp_oc_abrir(doc, arena, v, n == 0, &m[n]);
            if (r == BP_OC_NO_SE) break;
            if (r != BP_OC_BAJA) bp_oc_apuntar(doc, v, n ? r << BP_OC_OPERANDO : r);
        }
        if (r == BP_OC_BAJA) {
            const int num = bp_oc_numero(doc, v);
            nunca = num && num == testigo;
            if (nunca) {
                r = BP_OC_NO_SE;
                break;
            }
            if (num && (!testigo || n >= lim)) {
                testigo = num;
                sitio = n;
                lim = 2 * n + 2;
            }
            n++;
        } else {
            /* r es de un operando del último, y si no le quedan más, el suyo lo es del anterior */
            for (; n > 0; n--) {
                bp_oc_marco *a = &m[n - 1];
                if (a->op == 'N') a->r = (uint8_t)(r == BP_OC_FUERA ? r : r == BP_OC_SI ? BP_OC_NO : BP_OC_SI);
                else if (a->r == BP_OC_FUERA || (r != BP_OC_FUERA && r == (a->op == 'A' ? BP_OC_NO : BP_OC_SI))) a->r = (uint8_t)r;
                if (++a->i < a->fin) break;
                r = a->r;
                bp_oc_apuntar(doc, a->v, n > 1 ? r << BP_OC_OPERANDO : r);
                if (sitio == n - 1) testigo = 0;
            }
            if (n == 0) break;
        }
        const bp_oc_marco *a = &m[n - 1];
        v = a->op == 'M' ? a->e : a->e->u.arr.items[a->i];
    }
    if (nunca) /* tampoco lo sabrán los que lo están preguntando */
        for (int i = 0; i < n; i++) bp_oc_apuntar(doc, m[i].v, BP_OC_NUNCA);
    if (m != cortos) free(m);
    return r;
}

bool bp_oc_visible(bp_doc *doc, bp_arena *arena, const bp_val *v) {
    if (!doc || !doc->oc_hay || !v) return true;
    int r = bp_oc_memo(doc, v, BP_OC_RAIZ);
    if (r || bp_oc_nunca(doc, v)) return r != BP_OC_NO;
    /* Se decide con una cuenta aparte: aunque la página ya no pueda descodificar más, la respuesta es la de siempre y se recuerda.
     * Si se acaba esta otra, se deja de evaluar en seco. */
    bp_cuenta *const cuenta = bp_cuenta_de(doc);
    const int64_t desde = bp_dec_para(doc, BP_OC_BYTES);
    const int64_t dec = desde + __atomic_load_n(&cuenta->dec_capas, __ATOMIC_RELAXED);
    const int64_t pasos = __atomic_load_n(&cuenta->pasos_capas, __ATOMIC_RELAXED);
    bp_cuenta aparte = {.dec_pagina = dec, .pasos_capas = pasos}, *const fuera = bp_cuenta_abrir(&aparte);
    r = bp_oc_decidir(doc, arena, v);
    bp_cuenta_abrir(fuera);
    __atomic_add_fetch(&cuenta->dec_capas, aparte.dec_pagina - dec, __ATOMIC_RELAXED);
    __atomic_add_fetch(&cuenta->pasos_capas, aparte.pasos_capas - pasos, __ATOMIC_RELAXED);
    bp_cuenta_pasar(&aparte);
    return r != BP_OC_NO;
}

void bp_oc_revisar(bp_doc *doc, bp_arena *arena, const bp_val *resources) {
    if (!doc->oc_hay || bp_oc_activo(doc)) return;
    const bp_cuenta *const cuenta = bp_cuenta_de(doc);
#define BP_OC_PUEDE(c) (__atomic_load_n(&(c)->dec_capas, __ATOMIC_RELAXED) < BP_OC_BYTES - 4096 && __atomic_load_n(&(c)->pasos_capas, __ATOMIC_RELAXED) <= BP_OC_PASOS)
    if (!BP_OC_PUEDE(cuenta)) return;
    const bp_val *p = bp_dict_get_resolved(doc, arena, resources, "Properties");
    if (!p || p->type != BP_VAL_DICT) return;
    uint8_t *memo = p->u.dict.obj_num > 0 && p->u.dict.obj_num < doc->oc_memo_n ? &doc->oc_memo[p->u.dict.obj_num] : NULL;
    if (memo && (__atomic_load_n(memo, __ATOMIC_RELAXED) & BP_OC_VISTO)) return;
    for (int i = 0; i < p->u.dict.len; i++) {
        if (bp_oc_visible(doc, arena, p->u.dict.kvs[i].val)) continue;
        __atomic_store_n(&doc->oc_activo, true, __ATOMIC_RELAXED);
        return;
    }
    if (memo && BP_OC_PUEDE(cuenta) && !bp_reserva_a_medias()) __atomic_or_fetch(memo, (uint8_t)BP_OC_VISTO, __ATOMIC_RELAXED);
#undef BP_OC_PUEDE
}
