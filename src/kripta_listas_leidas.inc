/* SPDX-License-Identifier: AGPL-3.0-only */
/* Listas de números que una página lee muchas veces. Kripta Studios, 2026-12-25. Incluido por bp_pdf.c.
 *
 * Cada vez que se pide un objeto se analiza de nuevo, y lo leído se queda en la arena hasta que se acaba. Con una lista de 8.000
 * números (la /BBox de un formulario, el /QuadPoints de un subrayado) citada en cien mil sitios, eso son decenas de GB. La primera
 * lectura se apunta en la propia arena, y las siguientes reciben un bp_val nuevo con los mismos elementos.
 *
 * Solo listas de números: de lo demás (diccionarios, flujos, nombres) hay quien distingue dos lecturas por la dirección. Al
 * vivir en la arena, no hay nada que compartir entre hilos ni entre páginas. Las de BP_OG_MIN bytes o más ya las guarda el
 * documento (kripta_objetos_grandes.inc). */
#define BP_LL_MIN ((size_t)128) /* bytes: en menos no merece la pena */
#define BP_LL_CASILLAS 256u
#define BP_LL_CADENA 16 /* listas distintas por casilla; las que pasen se leen como siempre */

struct bp_lista_leida {
    struct bp_lista_leida *sig;
    int obj_num;
    unsigned tabla; /* doc->tabla: al reparar, un número puede ser otro objeto con la misma entrada */
    bp_xref_entry donde;
    const bp_val *val;
};

/* La lista ya leída en esta arena, en un bp_val nuevo, o NULL. */
static bp_val *bp_ll_buscar(const bp_doc *doc, bp_arena *arena, int obj_num, bp_xref_entry e) {
    if (!arena->listas) return NULL;
    for (const struct bp_lista_leida *l = arena->listas[(unsigned)obj_num % BP_LL_CASILLAS]; l; l = l->sig) {
        if (l->obj_num != obj_num || l->donde != e || l->tabla != doc->tabla) continue;
        bp_val *v = alloc_val(arena, BP_VAL_ARRAY);
        if (v) *v = *l->val;
        return v;
    }
    return NULL;
}

static void bp_ll_apuntar(const bp_doc *doc, bp_arena *arena, int obj_num, bp_xref_entry e, size_t largo, const bp_val *v) {
    if (largo < BP_LL_MIN || largo >= BP_OG_MIN || v->type != BP_VAL_ARRAY) return;
    for (int i = 0; i < v->u.arr.len; i++) {
        const bp_val *x = v->u.arr.items[i];
        if (!x || (x->type != BP_VAL_INT && x->type != BP_VAL_REAL)) return;
    }
    if (!arena->listas) {
        const size_t n = BP_LL_CASILLAS * sizeof(*arena->listas);
        struct bp_lista_leida **t = (struct bp_lista_leida **)bp_arena_alloc(arena, n);
        if (!t) return;
        memset(t, 0, n);
        arena->listas = t;
    }
    struct bp_lista_leida **c = &arena->listas[(unsigned)obj_num % BP_LL_CASILLAS];
    int n = 0;
    for (const struct bp_lista_leida *l = *c; l; l = l->sig) n++;
    struct bp_lista_leida *l = n < BP_LL_CADENA ? (struct bp_lista_leida *)bp_arena_alloc(arena, sizeof(*l)) : NULL;
    if (!l) return;
    *l = (struct bp_lista_leida){*c, obj_num, doc->tabla, e, v};
    *c = l;
}
