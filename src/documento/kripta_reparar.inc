/* SPDX-License-Identifier: AGPL-3.0-only */
/* Reparación de la estructura del fichero. Kripta Studios, 2026. Solo lo incluye src/documento/bp_pdf.c.
 *
 * Solo si el documento no se puede abrir como dice su tabla de referencias (startxref perdido o equivocado, tabla
 * rota, posiciones que no son las de los objetos): se recorre el fichero una vez buscando «n g obj» y se hace otra
 * tabla, en la que manda la última definición de cada objeto, como en las actualizaciones incrementales. Los datos de
 * los flujos se saltan, para no tomar por objetos los de un PDF adjunto. De los object streams se sacan después los
 * objetos que llevan dentro. El catálogo es el del tráiler (o flujo XRef) más nuevo que sirva o, si no hay ninguno, el
 * último objeto con /Catalog. El recorrido es lineal en el tamaño del fichero, sea lo que sea. 
 *
 * Aparte, para cualquier documento, bp_rep_largo: lo que ocupa un flujo cuya /Length falta o no lleva a su endstream; y
 * bp_rep_rescatar: una entrada de la tabla que no lleva a su objeto. */

#define BP_REP_MAX_OBJ 8388607 /* objetos de un PDF (ISO 32000-1, anexo C) */
#define BP_REP_QUEDA ((size_t)32 << 20) /* un object stream mayor no se queda en memoria al reparar */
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
    bp_objstm_slot *queda; /* el último object stream, que ya está en la caché, o NULL; tic, cuándo se dejó */
    uint64_t tic;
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
    bp_trozos_todo(doc->data);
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
        bp_rep r = {0};
        r.rescate = (uint64_t *)bp_o_falta(calloc((size_t)doc->xref_cap, sizeof(uint64_t)));
        r.rescate_n = doc->xref_cap;
        if (r.rescate) {
            bp_rep_recorrer(doc, &r);
            doc->rescatado = true; /* sin memoria, se intenta la próxima vez */
            doc->rescate = r.rescate;
            doc->rescate_n = r.rescate_n;
        }
    }
    const uint64_t v = num < doc->rescate_n ? doc->rescate[num] : 0u;
    pthread_mutex_unlock(&uno);
    return v ? (size_t)(v - 1u) : SIZE_MAX;
}

/* Una lista de posiciones del fichero, en orden. */
typedef struct bp_rep_lista {
    size_t *pos, n, cap;
} bp_rep_lista;

/* Lo que se busca para saber dónde acaba un flujo que no lo dice, y todos los que hay en el fichero. */
struct bp_rep_marcas {
    bp_rep_lista crudo; /* los endstream, los siga lo que los siga */
    bp_rep_lista fin;   /* los endstream y endobj que son una palabra suelta */
};
#define BP_REP_TRAGADOS 8 /* objetos que se dejan pasar dentro de un flujo sin final */

static bool bp_rep_anadir(bp_rep_lista *l, size_t pos) {
    if (l->n == l->cap) {
        const size_t nc = l->cap ? 2 * l->cap : 256;
        size_t *np = (size_t *)realloc(l->pos, nc * sizeof(*np));
        if (!np) return false;
        l->pos = np;
        l->cap = nc;
    }
    l->pos[l->n++] = pos;
    return true;
}

/* El índice de la primera que no está antes de desde. */
static size_t bp_rep_primera(const bp_rep_lista *l, size_t desde) {
    size_t a = 0, b = l->n;
    while (a < b) {
        const size_t c = a + (b - a) / 2;
        if (l->pos[c] < desde) a = c + 1;
        else b = c;
    }
    return a;
}

static void bp_rep_marcas_liberar(struct bp_rep_marcas *m) {
    if (m) {
        free(m->crudo.pos);
        free(m->fin.pos);
    }
    free(m);
}

static void bp_rep_vivos_liberar(struct bp_rep_lista *l) {
    if (l) free(l->pos);
    free(l);
}

/* ¿Empieza en p un endstream o un endobj? *crudo: un endstream, lo siga lo que lo siga. */
static inline bool bp_rep_es_fin(const uint8_t *buf, size_t len, size_t p, bool *crudo) {
    *crudo = len - p >= 9 && memcmp(buf + p, "endstream", 9) == 0;
    return *crudo ? bp_rep_es(buf, len, p, "endstream", 9) : bp_rep_es(buf, len, p, "endobj", 6);
}

/* Las marcas del documento, o NULL mientras no merezca la pena: buscar cada final por su cuenta es más rápido si son pocos,
 * y con miles cuesta el cuadrado. Con ellas o sin ellas se encuentra lo mismo. */
static const struct bp_rep_marcas *bp_rep_indice(bp_doc *doc, const uint8_t *buf, size_t len) {
    static pthread_mutex_t uno = PTHREAD_MUTEX_INITIALIZER;
    if (!doc->abierto || buf != doc->data || len != doc->data_len) return NULL;
    struct bp_rep_marcas *m = __atomic_load_n(&doc->marcas, __ATOMIC_ACQUIRE);
    if (m || __atomic_load_n(&doc->marcas_gasto, __ATOMIC_RELAXED) <= (uint64_t)len + (1u << 20)) return m;
    pthread_mutex_lock(&uno);
    m = __atomic_load_n(&doc->marcas, __ATOMIC_ACQUIRE);
    if (!m && (m = (struct bp_rep_marcas *)calloc(1, sizeof(*m)))) {
        bool bien = true, crudo;
        for (size_t p = 0; bien && (p = bp_rep_buscar(buf, p, len, "end", 3)) < len; p++) {
            const bool fin = bp_rep_es_fin(buf, len, p, &crudo);
            bien = (!crudo || bp_rep_anadir(&m->crudo, p)) && (!fin || bp_rep_anadir(&m->fin, p));
        }
        if (bien) {
            __atomic_store_n(&doc->marcas, m, __ATOMIC_RELEASE);
        } else {
            bp_rep_marcas_liberar(m);
            m = NULL;
        }
    }
    pthread_mutex_unlock(&uno);
    return m;
}

/* El primer endstream desde datos (crudo), o el primer endstream o endobj sueltos; len si no hay. */
static size_t bp_rep_marca(bp_doc *doc, const uint8_t *buf, size_t len, size_t datos, bool crudo) {
    const struct bp_rep_marcas *m = bp_rep_indice(doc, buf, len);
    if (m) {
        const bp_rep_lista *l = crudo ? &m->crudo : &m->fin;
        const size_t k = bp_rep_primera(l, datos);
        return k < l->n ? l->pos[k] : len;
    }
    size_t p = datos;
    bool c;
    while ((p = bp_rep_buscar(buf, p, len, "end", 3)) < len && !(bp_rep_es_fin(buf, len, p, &c) && !crudo) && !(c && crudo)) p++;
    __atomic_fetch_add(&doc->marcas_gasto, (uint64_t)(p - datos), __ATOMIC_RELAXED);
    return p;
}

static int bp_rep_antes(const void *a, const void *b) {
    const size_t x = *(const size_t *)a, y = *(const size_t *)b;
    return x < y ? -1 : x > y;
}

/* Dónde empiezan los objetos sueltos del documento, según su tabla. No cuentan las entradas que no llevan al suyo, ni lo que
 * parezca un objeto sin estar en ella, como los comentarios que pone pdfTeX en sus object streams. NULL: sin memoria. */
static const bp_rep_lista *bp_rep_vivos(bp_doc *doc) {
    static pthread_mutex_t uno = PTHREAD_MUTEX_INITIALIZER;
    bp_rep_lista *l = __atomic_load_n(&doc->vivos, __ATOMIC_ACQUIRE);
    if (l) return l;
    pthread_mutex_lock(&uno);
    l = __atomic_load_n(&doc->vivos, __ATOMIC_ACQUIRE);
    if (!l && (l = (bp_rep_lista *)calloc(1, sizeof(*l)))) {
        bool bien = true;
        for (int num = 1; bien && num < doc->xref_cap; num++) {
            const bp_xref_entry e = bp_xref_get(doc, num);
            if (BP_XREF_TYPE(e) != 1) continue;
            const size_t pos = (size_t)BP_XREF_HIGH(e);
            size_t p = pos;
            int64_t n = 0;
            if (pos >= doc->data_len) continue;
            const size_t cerca = doc->data_len - pos < 64 ? doc->data_len : pos + 64;
            skip_ws_comments(doc->data, cerca, &p);
            if (parse_uint_token(doc->data, cerca, &p, &n) && n == num) bien = bp_rep_anadir(l, pos);
        }
        if (bien) {
            if (l->n > 1) qsort(l->pos, l->n, sizeof(*l->pos), bp_rep_antes);
            size_t k = 0;
            for (size_t i = 0; i < l->n; i++) {
                if (k == 0 || l->pos[i] != l->pos[k - 1]) l->pos[k++] = l->pos[i];
            }
            l->n = k;
            __atomic_store_n(&doc->vivos, l, __ATOMIC_RELEASE);
        } else {
            bp_rep_vivos_liberar(l);
            l = NULL;
        }
    }
    pthread_mutex_unlock(&uno);
    return (const bp_rep_lista *)bp_o_falta(l);
}

/* f sin el salto de línea que tenga justo delante. */
static size_t bp_rep_sin_eol(const uint8_t *buf, size_t datos, size_t f) {
    if (f > datos && buf[f - 1] == '\n') f--;
    if (f > datos && buf[f - 1] == '\r') f--;
    return f;
}

/* Lo que ocupan los datos de un flujo que empiezan en datos. Si su /Length (dado, n) lleva a un endstream, eso. Si no, o si
 * no la tiene, hasta el primer endstream (sin ninguno, hasta casi el final del fichero: el último %%EOF abriría un comentario
 * que se comería el contenido siguiente); con un endobj antes, al flujo le falta el suyo y se queda con su /Length. El que así
 * se mete en más de BP_REP_TRAGADOS objetos del documento acaba donde empieza el primero: con miles, cada uno se
 * llevaría el resto del fichero. Al abrir, sin la tabla entera, eso último no se mira. */
static size_t bp_rep_largo(bp_doc *doc, const uint8_t *buf, size_t len, size_t datos, bool dado, size_t n) {
    if (dado && datos < len && n < len - datos) bp_trozos_pedir(buf + datos, n + BP_TROZOS_COLA);
    if (datos >= len || (dado && bp_rep_largo_bien(buf, len, datos, n))) return n;
    if (bp_lee != BP_LEE_TODO) {
        bp_lee = BP_LEE_FALTA;
        return n;
    }
    bp_trozos_todo(buf + datos);
    size_t fin = bp_rep_marca(doc, buf, len, datos, !dado);
    if (dado && (fin == len || buf[fin + 3] == 'o')) {
        fin = n < len - datos ? datos + n : len;
        size_t p = fin;
        for (int i = 0; i < 16 && p < len && is_pdf_ws(buf[p]); i++) p++;
        if (bp_rep_es(buf, len, p, "endobj", 6)) return n; /* solo le falta el endstream */
    } else {
        if (fin == len) fin = len - datos > 8 ? len - 8 : datos;
        fin = bp_rep_sin_eol(buf, datos, fin);
        n = fin - datos;
    }
    if (!doc->abierto || buf != doc->data || len != doc->data_len || fin - datos < 8 * BP_REP_TRAGADOS) return n;
    const bp_rep_lista *l = bp_rep_vivos(doc);
    const size_t k = l ? bp_rep_primera(l, datos) : 0;
    if (!l || l->n - k <= BP_REP_TRAGADOS || l->pos[k + BP_REP_TRAGADOS] >= fin) return n;
    fin = l->pos[k];
    size_t p = fin;
    while (p > datos && is_pdf_ws(buf[p - 1])) p--;
    if (p - datos >= 6 && memcmp(buf + p - 6, "endobj", 6) == 0) {
        fin = p -= 6;
        while (p > datos && is_pdf_ws(buf[p - 1])) p--;
        if (p - datos >= 9 && memcmp(buf + p - 9, "endstream", 9) == 0) fin = p - 9; /* pegado a lo que lo sigue */
    }
    return bp_rep_sin_eol(buf, datos, fin) - datos;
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
        bool ok = true, pisa = false; /* pisa: cambia de sitio algún objeto suelto, y puede ser su /Length */
        for (int i = 0; ok && i < s.n_objs; i++) {
            const int n = s.obj_nums[i];
            if (n <= 0 || n > BP_REP_MAX_OBJ || n == f.num) continue;
            ok = ensure_xref_cap(doc, &r->st, n + 1, false);
            if (!ok) break;
            e = bp_xref_get(doc, n);
            if (BP_XREF_TYPE(e) == 1 && (size_t)BP_XREF_HIGH(e) > f.pos) continue;
            pisa = pisa || BP_XREF_TYPE(e) == 1;
            ok = bp_xref_set(doc, &r->st, n, 2, (uint64_t)f.num, (uint64_t)i);
        }
        if (ok && !pisa && k + 1 == r->n_os && s.buf_len <= BP_REP_QUEDA) { /* el catálogo suele ir en él: que no se infle otra vez */
            r->queda = objstm_guardar(doc, f.num, &s);
            r->tic = r->queda->lru_tick;
        } else {
            free_objstm_slot(&s);
        }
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
    for (int i = 0; i < BP_OBJSTM_CACHE_SLOTS; i++) free_objstm_slot(&doc->objstm_cache[i]);
    objstm_olvidar_nulos(doc);
    /* La entrada de un objeto comprimido, (flujo, índice), puede ser la misma en la tabla nueva y llevar a otro sitio: lo leído con la
     * vieja no vale. */
    doc->meta_arena.leidos = NULL;
    for (int i = 0; i < doc->og_n; i++) doc->og[i].obj_num = 0; /* su memoria la suelta bp_og_liberar */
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
    if (r.queda && r.queda->lru_tick == r.tic) free_objstm_slot(r.queda); /* no ha hecho falta */
    free(r.os);
    free(r.st.seen);
    free(r.st.ht_keys);
    free(r.st.ht_vals);
    return abierto;
}
