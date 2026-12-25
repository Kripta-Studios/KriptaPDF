/* SPDX-License-Identifier: AGPL-3.0-only */
/* Reparación de la estructura del fichero. Kripta Studios, 2026. Solo lo incluye src/bp_pdf.c.
 *
 * Solo si el documento no se puede abrir como dice su tabla de referencias (startxref perdido o equivocado, tabla
 * rota, posiciones que no son las de los objetos): se recorre el fichero una vez buscando «n g obj» y se hace otra
 * tabla, en la que manda la última definición de cada objeto, como en las actualizaciones incrementales. Los datos de
 * los flujos se saltan, para no tomar por objetos los de un PDF adjunto. De los object streams se sacan después los
 * objetos que llevan dentro. El catálogo es el del tráiler (o flujo XRef) más nuevo que sirva o, si no hay ninguno, el
 * último objeto con /Catalog. El recorrido es lineal en el tamaño del fichero, sea lo que sea. 
 *
 * Aparte, para cualquier documento, bp_rep_corregir_largo: la /Length de un flujo que no lleva a su endstream; y
 * bp_rep_rescatar: una entrada de la tabla que no lleva a su objeto. */

#define BP_REP_MAX_OBJ 8388607 /* objetos de un PDF (ISO 32000-1, anexo C) */
#define BP_REP_TRAILERS 32     /* los tráilers que se recuerdan: los últimos */
#define BP_REP_DIC 65536       /* bytes que se leen, como mucho, de cada uno */

typedef struct bp_rep_flujo {
    int num;
    size_t pos;                 /* de su «n g obj» */
    size_t dic, fin_dic, datos; /* de su diccionario y de lo que sigue a su stream */
} bp_rep_flujo;

typedef struct bp_rep {
    xref_state st;
    size_t tr[BP_REP_TRAILERS]; /* dónde empieza el diccionario de cada tráiler, en anillo */
    size_t n_tr;
    bp_rep_flujo *os; /* los object streams, en el orden del fichero */
    size_t n_os, cap_os;
    int catalogo; /* el último objeto con /Catalog, o 0 */
    uint64_t *rescate; /* si no es NULL, solo se apunta aquí dónde está cada objeto (doc->rescate) */
    int rescate_n;
} bp_rep;

/* La primera aparición de la palabra s (de n bytes) en [desde, hasta), o hasta. */
static size_t bp_rep_buscar(const uint8_t *buf, size_t desde, size_t hasta, const char *s, size_t n) {
    while (hasta - desde >= n) {
        const uint8_t *q = (const uint8_t *)memchr(buf + desde, s[0], hasta - desde - n + 1);
        if (!q) break;
        desde = (size_t)(q - buf);
        if (memcmp(q, s, n) == 0) return desde;
        desde++;
    }
    return hasta;
}

static bool bp_rep_es(const uint8_t *buf, size_t len, size_t p, const char *s, size_t n) {
    return len - p >= n && memcmp(buf + p, s, n) == 0 && (len - p == n || is_pdf_sep(buf[p + n]));
}

/* Con obj en p: el número del objeto y dónde empieza, leyendo hacia atrás «n g ». */
static bool bp_rep_numero(const uint8_t *buf, size_t p, int *num, size_t *ini) {
    size_t fin = p;
    for (int k = 0; k < 2; k++) {
        fin = p;
        while (fin > 0 && is_pdf_ws(buf[fin - 1])) fin--;
        if (fin == p) return false;
        p = fin;
        while (p > 0 && (unsigned)buf[p - 1] - '0' < 10u) p--;
        if (p == fin) return false;
    }
    int64_t n = 0;
    *ini = p;
    if (!parse_uint_token(buf, fin, &p, &n) || n <= 0 || n > BP_REP_MAX_OBJ) return false;
    *num = (int)n;
    return true;
}

/* ¿Hay un endstream detrás de los n bytes que empiezan en datos, con pocos blancos en medio? */
static bool bp_rep_largo_bien(const uint8_t *buf, size_t len, size_t datos, size_t n) {
    if (n > len - datos) return false;
    size_t f = datos + n;
    for (int k = 0; k < 16 && f < len && is_pdf_ws(buf[f]); k++) f++;
    return bp_rep_es(buf, len, f, "endstream", 9);
}

/* La /Length *n de los datos que empiezan en datos, si no los sigue un endstream, pasa a ser la distancia al primero que
 * haya. Con un endobj antes que ese endstream se deja como está: al flujo le falta el suyo. */
static void bp_rep_corregir_largo(const uint8_t *buf, size_t len, size_t datos, size_t *n) {
    if (datos > len || bp_rep_largo_bien(buf, len, datos, *n)) return;
    size_t f = bp_rep_buscar(buf, datos, len, "end", 3);
    while (f < len && !bp_rep_es(buf, len, f, "endstream", 9) && !bp_rep_es(buf, len, f, "endobj", 6)) {
        f = bp_rep_buscar(buf, f + 1, len, "end", 3);
    }
    if (f == len || buf[f + 3] == 'o') return;
    if (f > datos && buf[f - 1] == '\n') f--;
    if (f > datos && buf[f - 1] == '\r') f--;
    *n = f - datos;
}

/* Dónde acaban los datos que empiezan en datos: según la /Length del diccionario [dic, fin_dic) si detrás hay un
 * endstream, o en el primer endstream. Sin ninguno, datos. */
static size_t bp_rep_fin_flujo(const uint8_t *buf, size_t len, size_t dic, size_t fin_dic, size_t datos, bool *sin_fin) {
    for (size_t p = dic; (p = bp_rep_buscar(buf, p, fin_dic, "/Length", 7)) < fin_dic;) {
        p += 7;
        if (!is_pdf_sep(buf[p])) continue; /* /Length1 */
        int64_t n = 0;
        skip_ws_comments(buf, fin_dic, &p);
        if (parse_uint_token(buf, fin_dic, &p, &n) && bp_rep_largo_bien(buf, len, datos, (size_t)n)) return datos + (size_t)n;
        break;
    }
    if (*sin_fin) return datos;
    size_t f = bp_rep_buscar(buf, datos, len, "endstream", 9);
    *sin_fin = f == len;
    return *sin_fin ? datos : f;
}

/* La pasada por el fichero: apunta en la tabla los objetos sueltos y en r lo demás. false: sin memoria. */
static bool bp_rep_recorrer(bp_doc *doc, bp_rep *r) {
    const uint8_t *buf = doc->data;
    const size_t len = doc->data_len;
    int num = 0;          /* el objeto en que estamos */
    size_t pos = 0;       /* dónde empieza su «n g obj» */
    size_t dic = 0;       /* y su contenido; 0 si ya se ha visto su flujo */
    bool sin_fin = false; /* no queda ningún endstream */
    for (size_t i = 0; i < len; i++) {
        switch (buf[i]) {
            case 'o': {
                int n;
                size_t ini;
                if (!bp_rep_es(buf, len, i, "obj", 3) || !bp_rep_numero(buf, i, &n, &ini)) break;
                i += 2;
                num = n;
                pos = ini;
                dic = i + 1;
                if (r->rescate) {
                    if (n < r->rescate_n) r->rescate[n] = (uint64_t)pos + 1u;
                    break;
                }
                if (!ensure_xref_cap(doc, &r->st, num + 1, false) || !bp_xref_set(doc, &r->st, num, 1, pos, 0)) return false;
                break;
            }
            case '/':
                if (num > 0 && bp_rep_es(buf, len, i, "/Catalog", 8)) r->catalogo = num;
                break;
            case 's': {
                if (dic == 0 || len - i < 7 || memcmp(buf + i, "stream", 6) != 0) break;
                size_t f = i, datos = i + 6;
                while (f > dic && is_pdf_ws(buf[f - 1])) f--;
                if (f < dic + 4 || buf[f - 1] != '>' || buf[f - 2] != '>') break;
                while (datos < len && (buf[datos] == ' ' || buf[datos] == '\t')) datos++;
                if (datos < len && buf[datos] == '\r') datos++;
                if (datos < len && buf[datos] == '\n') datos++;
                const size_t fin = bp_rep_fin_flujo(buf, len, dic, f, datos, &sin_fin);
                if (r->rescate) {
                    i = fin - 1;
                    dic = 0;
                    break;
                }
                if (bp_rep_buscar(buf, dic, f, "/XRef", 5) < f) r->tr[r->n_tr++ % BP_REP_TRAILERS] = dic;
                if (fin > datos && bp_rep_buscar(buf, dic, f, "/ObjStm", 7) < f) {
                    if (r->n_os == r->cap_os) {
                        size_t nc = r->cap_os ? r->cap_os * 2 : 64;
                        bp_rep_flujo *no = (bp_rep_flujo *)realloc(r->os, nc * sizeof(*no));
                        if (!no) return false;
                        r->os = no;
                        r->cap_os = nc;
                    }
                    r->os[r->n_os++] = (bp_rep_flujo){num, pos, dic, f, i + 6};
                }
                i = fin - 1;
                dic = 0;
                break;
            }
            case 't':
                if (!bp_rep_es(buf, len, i, "trailer", 7)) break;
                i += 6;
                r->tr[r->n_tr++ % BP_REP_TRAILERS] = i + 1;
                num = 0;
                dic = 0;
                break;
            default: break;
        }
    }
    return true;
}

/* Dónde está la última cabecera del objeto num, buscando en el fichero, que se recorre una sola vez por documento;
 * SIZE_MAX si no está. En uno cifrado no se busca: lo que se descifra es lo que dice la tabla. Tampoco al abrirlo: si lo
 * que falta es el catálogo o el /Encrypt, la tabla no vale y la rehace bp_reparar. */
static size_t bp_rep_rescatar(bp_doc *doc, int num) {
    static pthread_mutex_t uno = PTHREAD_MUTEX_INITIALIZER;
    if (doc->cifra || !doc->abierto) return SIZE_MAX;
    pthread_mutex_lock(&uno);
    if (!doc->rescatado) {
        doc->rescatado = true;
        bp_rep r = {0};
        r.rescate = (uint64_t *)calloc((size_t)doc->xref_cap, sizeof(uint64_t));
        r.rescate_n = doc->xref_cap;
        if (r.rescate) {
            bp_rep_recorrer(doc, &r);
            doc->rescate = r.rescate;
            doc->rescate_n = r.rescate_n;
        }
    }
    const uint64_t v = num < doc->rescate_n ? doc->rescate[num] : 0u;
    pthread_mutex_unlock(&uno);
    return v ? (size_t)(v - 1u) : SIZE_MAX;
}

static bool bp_rep_sin_refs(const bp_val *v) {
    if (v->type == BP_VAL_REF) return false;
    if (v->type == BP_VAL_ARRAY) {
        for (int i = 0; i < v->u.arr.len; i++)
            if (!bp_rep_sin_refs(v->u.arr.items[i])) return false;
    } else if (v->type == BP_VAL_DICT) {
        for (int i = 0; i < v->u.dict.len; i++)
            if (!bp_rep_sin_refs(v->u.dict.kvs[i].val)) return false;
    }
    return true;
}

/* ¿Es el objeto num, suelto, un entero sin nada raro delante? */
static bool bp_rep_entero(const bp_doc *doc, int num) {
    if (num <= 0 || num >= doc->xref_cap) return false;
    const bp_xref_entry e = bp_xref_get(doc, num);
    if (BP_XREF_TYPE(e) != 1) return false;
    size_t p = (size_t)BP_XREF_HIGH(e);
    const size_t fin = doc->data_len - p < 64 ? doc->data_len : p + 64;
    int64_t n;
    for (int k = 0; k < 2; k++) {
        if (!parse_uint_token(doc->data, fin, &p, &n)) return false;
        skip_ws_comments(doc->data, fin, &p);
    }
    p += 3; /* obj */
    if (p >= fin) return false;
    skip_ws_comments(doc->data, fin, &p);
    return parse_uint_token(doc->data, fin, &p, &n);
}

/* ¿Se puede leer ese object stream sin salir de él? Su diccionario tiene que cerrarse justo antes de stream (uno sin
 * cerrar se lo lleva por delante) y no llevar más referencias que /Extends (no se usa) y /Length, a un entero. Si no,
 * leer cada uno de los muchos que quepan en un fichero hostil podría costar recorrerlo entero. */
static bool bp_rep_flujo_sano(bp_doc *doc, const bp_rep_flujo *f) {
    bp_arena t;
    bp_arena_init(&t, 4096);
    size_t p = f->dic;
    const bp_val *d = bp_parse_obj_at(doc, &t, doc->data, f->datos, &p);
    bool sano = d && d->type == BP_VAL_DICT && p == f->fin_dic;
    for (int i = 0; sano && i < d->u.dict.len; i++) {
        const bp_val *v = d->u.dict.kvs[i].val;
        const char *k = d->u.dict.kvs[i].key;
        if (strcmp(k, "Extends") == 0) continue;
        sano = (v->type == BP_VAL_REF && strcmp(k, "Length") == 0) ? bp_rep_entero(doc, v->u.ref.num) : bp_rep_sin_refs(v);
    }
    bp_arena_free(&t);
    return sano;
}

/* Los objetos de los object streams, en el orden del fichero: uno suelto que esté detrás del flujo es más nuevo. */
static bool bp_rep_comprimidos(bp_doc *doc, bp_rep *r) {
    for (size_t k = 0; k < r->n_os; k++) {
        const bp_rep_flujo f = r->os[k];
        bp_xref_entry e = bp_xref_get(doc, f.num);
        if (BP_XREF_TYPE(e) != 1 || (size_t)BP_XREF_HIGH(e) != f.pos) continue; /* hay otro más nuevo */
        if (!bp_rep_flujo_sano(doc, &f)) continue;
        bp_objstm_slot s;
        if (!decode_objstm(doc, f.num, -1, &s)) continue;
        bool ok = true;
        for (int i = 0; ok && i < s.n_objs; i++) {
            const int n = s.obj_nums[i];
            if (n <= 0 || n > BP_REP_MAX_OBJ || n == f.num) continue;
            ok = ensure_xref_cap(doc, &r->st, n + 1, false);
            if (!ok) break;
            e = bp_xref_get(doc, n);
            if (BP_XREF_TYPE(e) == 1 && (size_t)BP_XREF_HIGH(e) > f.pos) continue;
            ok = bp_xref_set(doc, &r->st, n, 2, (uint64_t)f.num, (uint64_t)i);
        }
        free_objstm_slot(&s);
        if (!ok) return false;
    }
    return true;
}

/* Olvida lo leído con la tabla mala. */
static void bp_rep_vaciar(bp_doc *doc) {
    free(doc->xref);
    free(doc->xref32);
    free(doc->xref32_stms);
    doc->xref = NULL;
    doc->xref32 = NULL;
    doc->xref32_stms = NULL;
    doc->xref32_n_stms = 0;
    doc->xref32_stm_cap = 0;
    doc->xref_cap = 0;
    doc->outlines_obj_num = 0;
    doc->cifra_tr = 0;
    doc->tabla++;
    for (int i = 0; i < BP_OBJSTM_CACHE_SLOTS; i++) free_objstm_slot(&doc->objstm_cache[i]);
}

static bool bp_abrir_raiz(bp_doc *doc, char *err_buf, size_t err_cap);

/* Rehace la tabla de referencias y abre el documento con ella. */
static bool bp_reparar(bp_doc *doc) {
    if (doc->cifra) return false; /* ya se ha descifrado con la tabla que hay */
    bp_rep_vaciar(doc);
    bp_rep r = {0};
    bool ok = bp_rep_recorrer(doc, &r) && doc->xref_cap > 0;

    int raiz[BP_REP_TRAILERS + 1], n_raiz = 0;
    for (size_t k = 0; ok && k < r.n_tr && k < BP_REP_TRAILERS; k++) { /* del más nuevo al más viejo */
        const size_t ini = r.tr[(r.n_tr - 1 - k) % BP_REP_TRAILERS];
        size_t p = ini;
        bp_arena t;
        bp_arena_init(&t, 4096);
        const size_t fin = doc->data_len - p < BP_REP_DIC ? doc->data_len : p + BP_REP_DIC;
        const bp_val *tr = bp_parse_obj_at(doc, &t, doc->data, fin, &p);
        if (tr && tr->type == BP_VAL_STREAM) tr = tr->u.stream.dict;
        const bp_val *root = bp_dict_get(tr, "Root");
        if (root && root->type == BP_VAL_REF) raiz[n_raiz++] = root->u.ref.num;
        if (!doc->cifra_tr && bp_dict_get(tr, "Encrypt")) doc->cifra_tr = ini + 1;
        bp_arena_free(&t);
    }
    if (r.catalogo > 0) raiz[n_raiz++] = r.catalogo;

    if (ok) bp_cifra_abrir(doc); /* antes de leer los object streams, que van cifrados */
    ok = ok && bp_rep_comprimidos(doc, &r);
    bool abierto = false;
    for (int k = 0; ok && !abierto && k < n_raiz; k++) {
        bool repetida = false;
        for (int j = 0; j < k; j++) repetida = repetida || raiz[j] == raiz[k];
        if (repetida) continue;
        doc->root_obj_num = raiz[k];
        abierto = bp_abrir_raiz(doc, NULL, 0);
    }
    free(r.os);
    free(r.st.seen);
    free(r.st.ht_keys);
    free(r.st.ht_vals);
    return abierto;
}
