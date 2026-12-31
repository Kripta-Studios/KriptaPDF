/* SPDX-License-Identifier: AGPL-3.0-only */
/* Objetos que se leen más de una vez. Kripta Studios, 2026-12-23. Incluido por bp_pdf.c.
 *
 * Lo leído se queda en la arena de quien lo pide, casi siempre la de la página, hasta que acaba. Si mil anotaciones o mil Do piden la
 * misma lista, ahí tiene que estar una vez: cada arena recuerda los objetos que tiene y no los vuelve a analizar. De los que
 * no se dejan leer no queda nada. Lo que sigue es para lo que se lee desde varias arenas.
 *
 * bp_load_obj analiza el objeto cada vez que se pide. Con uno de cientos de miles de elementos (los /Resources de un
 * formulario que se dibuja mil veces, por ejemplo) eso es casi todo el trabajo de la página. A la segunda lectura, un
 * objeto de BP_OG_MIN bytes o más se analiza en memoria del documento y desde ahí vale para todas: nadie cambia un
 * valor después de cargarlo. Se guardan hasta BP_OG_SITIOS objetos y BP_OG_BYTES bytes; los demás siguen como antes.
 *
 * La clave es la entrada del xref (dónde está), además del número y del descifrado. Si la tabla se rehace al reparar el fichero,
 * bp_rep_vaciar olvida lo guardado. */
#define BP_OG_MIN ((size_t)16 << 10)

enum { BP_OG_VISTO = 1, BP_OG_LISTO, BP_OG_NO };

static bp_val *cargar_objeto_en(bp_doc *doc, bp_arena *arena, int obj_num, bool numero, size_t *largo);

static size_t bp_og_bytes(const bp_arena *a) {
    size_t n = 0;
    for (const bp_arena_block *b = a->head; b; b = b->next) n += b->cap;
    return n;
}

/* El objeto guardado, o NULL. */
static bp_val *bp_og_buscar(bp_doc *doc, int obj_num, bp_xref_entry e) {
    const int n = __atomic_load_n(&doc->og_n, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++) {
        const bp_objeto_grande *g = &doc->og[i];
        if (g->obj_num == obj_num && g->donde == e && g->cifra == doc->cifra)
            return __atomic_load_n(&g->estado, __ATOMIC_ACQUIRE) == BP_OG_LISTO ? g->val : NULL;
    }
    return NULL;
}

/* Tras analizar un objeto de largo bytes: la primera vez lo apunta; la segunda lo analiza en memoria propia. */
static void bp_og_anotar(bp_doc *doc, int obj_num, bp_xref_entry e, size_t largo) {
    if (largo < BP_OG_MIN) return;
    int i;
    pthread_mutex_lock(&doc->og_mu);
    for (i = 0; i < doc->og_n; i++)
        if (doc->og[i].obj_num == obj_num && doc->og[i].donde == e && doc->og[i].cifra == doc->cifra) break;
    if (i == doc->og_n) {
        if (i < BP_OG_SITIOS) {
            doc->og[i] = (bp_objeto_grande){.obj_num = obj_num, .estado = BP_OG_VISTO, .donde = e, .cifra = doc->cifra};
            __atomic_store_n(&doc->og_n, i + 1, __ATOMIC_RELEASE);
        }
        pthread_mutex_unlock(&doc->og_mu);
        return;
    }
    bp_objeto_grande *g = &doc->og[i];
    const bool mio = g->estado == BP_OG_VISTO;
    if (mio) __atomic_store_n(&g->estado, BP_OG_NO, __ATOMIC_RELAXED); /* lo analiza este hilo, sin el cerrojo */
    pthread_mutex_unlock(&doc->og_mu);
    if (!mio) return;

    bp_arena a;
    size_t n;
    size_t tope = BP_OG_BYTES;
    if (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes / 16u < tope) tope = doc->mem_budget_bytes / 16u;
    bp_arena_init(&a, 64 * 1024);
    a.tope = tope; /* el que no va a caber se deja a medias: no hace falta analizarlo entero para saberlo */
    const unsigned faltas = bp_faltas;
    bp_val *v = cargar_objeto_en(doc, &a, obj_num, false, &n);
    const bool entero = v && !a.lleno && bp_faltas == faltas;
    n = bp_og_bytes(&a);
    pthread_mutex_lock(&doc->og_mu);
    const bool cabe = entero && n <= tope && doc->og_bytes <= tope - n;
    if (cabe) {
        doc->og_bytes += n;
        g->arena = a;
        g->val = v;
        __atomic_store_n(&g->estado, BP_OG_LISTO, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&doc->og_mu);
    if (!cabe) bp_arena_free(&a);
}

static void bp_og_liberar(bp_doc *doc) {
    for (int i = 0; i < doc->og_n; i++)
        if (doc->og[i].estado == BP_OG_LISTO) bp_arena_free(&doc->og[i].arena);
    pthread_mutex_destroy(&doc->og_mu);
}

/* Un objeto que está en la arena, y todos los suyos, por número. Viven en ella: nadie más los usa y se van con ella. */
typedef struct bp_leido {
    struct bp_leido *sig[2];
    bp_val *val;
    bp_xref_entry donde;
    const struct bp_cifra *cifra;
    int obj_num;
} bp_leido;

struct bp_leidos {
    unsigned n;
    bp_leido *cubo[64];
};

/* Donde está un objeto, o donde iría. Los últimos bits de su número dicen el cubo, y los demás, por qué rama se sigue en cada paso: sean
 * cuales sean los números, a ninguno se tarda más pasos que bits tiene. */
static bp_leido **bp_leido_sitio(struct bp_leidos *t, const bp_doc *doc, int obj_num, bp_xref_entry e) {
    unsigned r = (unsigned)obj_num / 64u;
    bp_leido **a = &t->cubo[(unsigned)obj_num % 64u];
    for (; *a && !((*a)->obj_num == obj_num && (*a)->donde == e && (*a)->cifra == doc->cifra); r /= 2u) a = &(*a)->sig[r % 2u];
    return a;
}

/* Cada lectura de un diccionario es otro valor, con su dirección, y comparte con las demás lo que lleva dentro: hay código que distingue
 * por ella dos lecturas (la máscara suave de otro gs) y dibuja por caminos distintos. */
static bp_val *bp_leido_buscar(const bp_doc *doc, bp_arena *arena, int obj_num, bp_xref_entry e) {
    struct bp_leidos *t = (arena->lee ? arena->lee : arena)->leidos;
    const bp_leido *q = t ? *bp_leido_sitio(t, doc, obj_num, e) : NULL;
    if (!q || (q->val->type != BP_VAL_DICT && q->val->type != BP_VAL_STREAM)) return q ? q->val : NULL;
    bp_val *v = (bp_val *)bp_arena_alloc(arena->lee ? arena->sueltos : arena, sizeof(*v));
    if (v) *v = *q->val;
    return v;
}

/* Sin memoria no se apunta, y se volverá a leer. */
static void bp_leido_apuntar(const bp_doc *doc, bp_arena *arena, int obj_num, bp_xref_entry e, bp_val *v) {
    struct bp_leidos *t = arena->leidos;
    if (!t) {
        if (!(t = (struct bp_leidos *)bp_arena_alloc(arena, sizeof(*t)))) return;
        memset(t, 0, sizeof(*t));
        arena->leidos = t;
    }
    bp_leido **a = bp_leido_sitio(t, doc, obj_num, e);
    if (!*a) {
        bp_leido *q = (bp_leido *)bp_arena_alloc(arena, sizeof(*q));
        if (!q) return;
        *q = (bp_leido){.donde = e, .cifra = doc->cifra, .obj_num = obj_num};
        *a = q;
    }
    (*a)->val = v;
    t->n++;
}

/* La arena, como estaba con la cabeza en b y usado en ella. */
static void bp_arena_volver(bp_arena *a, bp_arena_block *b, size_t usado) {
    while (a->head != b) {
        bp_arena_block *q = a->head;
        a->head = q->next;
        a->total -= q->cap;
        free(q);
    }
    if (b) b->used = usado;
}

/* Lo que puede quedar en una arena de lo que lee otra (bp_arena.lee): miles de mosaicos usados una vez no dejan todo lo suyo. */
#define BP_LEIDO_MAX ((size_t)32 << 20)

static bp_val *cargar_objeto(bp_doc *doc, bp_arena *arena, int obj_num, bool numero) {
    if (!doc || !arena || obj_num <= 0 || obj_num >= doc->xref_cap) return NULL;
    const bp_xref_entry e = bp_xref_get(doc, obj_num);
    bp_val *v = bp_leido_buscar(doc, arena, obj_num, e);
    if (!v && !numero && !bp_lee_propia) v = bp_og_buscar(doc, obj_num, e);
    if (v) return v;
    if (arena->lee) {
        bp_arena *const lee = arena->lee;
        if (numero || lee->leido > BP_LEIDO_MAX) return cargar_objeto(doc, arena->sueltos, obj_num, numero);
        const size_t total = lee->total;
        v = cargar_objeto(doc, lee, obj_num, false);
        if (lee->total > total) lee->leido += lee->total - total;
        return v;
    }
    bp_arena_block *const cabeza = arena->head;
    const size_t usado = cabeza ? cabeza->used : 0;
    const struct bp_leidos *const antes = arena->leidos;
    const unsigned n = antes ? antes->n : 0;
    size_t largo = 0;
    v = cargar_objeto_en(doc, arena, obj_num, numero, &largo);
    if (!v || bp_lee == BP_LEE_FALTA) {
        if (arena->leidos == antes && (!antes || antes->n == n)) bp_arena_volver(arena, cabeza, usado);
        return NULL;
    }
    if (!numero) bp_leido_apuntar(doc, arena, obj_num, e, v);
    if (bp_lee == BP_LEE_TODO && !bp_lee_propia) bp_og_anotar(doc, obj_num, e, largo);
    return v;
}
