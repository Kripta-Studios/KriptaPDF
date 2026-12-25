/* SPDX-License-Identifier: AGPL-3.0-only */
/* Objetos grandes que se leen más de una vez. Kripta Studios, 2026-12-23. Incluido por bp_pdf.c.
 *
 * bp_load_obj analiza el objeto cada vez que se pide. Con uno de cientos de miles de elementos (los /Resources de un
 * formulario que se dibuja mil veces, por ejemplo) eso es casi todo el trabajo de la página. A la segunda lectura, un
 * objeto de BP_OG_MIN bytes o más se analiza en memoria del documento y desde ahí vale para todas: nadie cambia un
 * valor después de cargarlo. Se guardan hasta BP_OG_SITIOS objetos y BP_OG_BYTES bytes; los demás siguen como antes.
 *
 * La clave es la entrada del xref (dónde está), además del número y del descifrado: si la tabla se rehace al reparar
 * el fichero, lo guardado deja de valer solo. */
#define BP_OG_MIN ((size_t)16 << 10)

enum { BP_OG_VISTO = 1, BP_OG_LISTO, BP_OG_NO };

#include "kripta_listas_leidas.inc"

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
    bp_arena_init(&a, 64 * 1024);
    bp_val *v = cargar_objeto_en(doc, &a, obj_num, false, &n);
    n = bp_og_bytes(&a);
    size_t tope = BP_OG_BYTES;
    if (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes / 16u < tope) tope = doc->mem_budget_bytes / 16u;
    pthread_mutex_lock(&doc->og_mu);
    const bool cabe = v && n <= tope && doc->og_bytes <= tope - n;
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

static bp_val *cargar_objeto(bp_doc *doc, bp_arena *arena, int obj_num, bool numero) {
    if (!doc || !arena || obj_num <= 0 || obj_num >= doc->xref_cap) return NULL;
    const bp_xref_entry e = bp_xref_get(doc, obj_num);
    bp_val *v = numero ? NULL : bp_og_buscar(doc, obj_num, e);
    if (!v && !numero) v = bp_ll_buscar(doc, arena, obj_num, e);
    if (v) return v;
    size_t largo = 0;
    v = cargar_objeto_en(doc, arena, obj_num, numero, &largo);
    if (v) bp_og_anotar(doc, obj_num, e, largo);
    if (v) bp_ll_apuntar(doc, arena, obj_num, e, largo, v);
    return v;
}
