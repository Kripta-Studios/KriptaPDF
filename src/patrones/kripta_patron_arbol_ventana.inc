/* SPDX-License-Identifier: AGPL-3.0-only */
/* El árbol de un mosaico que ya se ha preparado para otra ventana (Kripta Studios, 2026-12-30). Lo incluye bp_mesh_pat.c.
 *
 * Preparar el árbol (bp_parse_pattern_node) depende solo del patrón, del color y de si hay capas apagadas, y en uno de muchos niveles
 * cuesta más que pintar con él una ventana pequeña. Al pintar se le añaden cosas que sí dependen del relleno (medias, vistas, moldes, el
 * trabajo que le queda), así que se guarda con una copia de cómo estaba recién hecho: quien lo toma lo tiene para él solo, y antes lo
 * deja así, en las mismas direcciones. El árbol no apunta más que a lo que hay en su arena y a ella, que por eso no va en la pila. Lo que
 * gastó en leerlo se cobra igual. */

#define BP_ARBOLES 16
#define BP_ARBOLES_BYTES ((size_t)8 << 20) /* entre todos, con su copia, y no más de 1/64 de la memoria */

typedef struct bp_pat_arbol {
    struct bp_pat_arbol *sig;
    bp_releido_id id;
    float color[3];
    bool capas;
    bp_arena *viva; /* la suya */
    bp_arena arena; /* cómo estaba viva recién hecho; lo que se le añada va en bloques de delante, o detrás de lo usado */
    bp_pat_node *root;
    int64_t cobra;
    size_t bytes;
    uint8_t copia[]; /* por cada bloque, lo que lleva usado y sus bytes */
} bp_pat_arbol;

static size_t bp_arboles_tope(const bp_doc *doc) {
    return doc->mem_budget_bytes > 0 && doc->mem_budget_bytes / 64u < BP_ARBOLES_BYTES ? doc->mem_budget_bytes / 64u : BP_ARBOLES_BYTES;
}

static void bp_arbol_soltar(bp_pat_arbol *x) {
    if (!x) return;
    bp_arena_free(&x->arena);
    free(x->viva);
    free(x);
}

/* El de stm con ese color, si está y a la página le cabe lo que costó leerlo; leerá donde a. Deja de estar hasta bp_arbol_devolver. */
static bp_pat_arbol *bp_arbol_tomar(bp_doc *doc, const bp_val *stm, const float color[3], const bp_arena *a) {
    bp_releido_id id;
    if (!bp_releido_id_de(stm, BP_RELEIDO_ARBOL, &id)) return NULL;
    const bool capas = bp_oc_activo(doc);
    pthread_mutex_lock(&doc->cache_mu);
    bp_pat_arbol **p = (bp_pat_arbol **)&doc->arboles;
    while (*p && !(memcmp(&(*p)->id, &id, sizeof(id)) == 0 && memcmp((*p)->color, color, sizeof((*p)->color)) == 0 && (*p)->capas == capas)) p = &(*p)->sig;
    bp_pat_arbol *const x = *p;
    if (x) *p = x->sig;
    pthread_mutex_unlock(&doc->cache_mu);
    if (!x) return NULL;
    if (!bp_dec_repetir(doc, (size_t)x->cobra)) {
        bp_arbol_soltar(x);
        return NULL;
    }
    const uint8_t *c = x->copia;
    for (bp_arena_block *b = x->arena.head; b; b = b->next) {
        memcpy(&b->used, c, sizeof(b->used));
        memcpy(b->data, c + sizeof(b->used), b->used);
        c += sizeof(b->used) + b->used;
    }
    *x->viva = x->arena;
    x->viva->lee = a->lee;
    x->viva->sueltos = a->sueltos;
    return x;
}

/* root, recién hecho en a: lo que hace falta para guardarlo al acabar, con a, o NULL si no se guarda. antes: lo que había gastado la página. */
static bp_pat_arbol *bp_arbol_copiar(bp_doc *doc, const bp_val *stm, const float color[3], bp_arena *a, bp_pat_node *root,
                                     const bp_cuenta *antes, unsigned faltas) {
    bp_releido_id id;
    const bp_cuenta *const c = bp_cuenta_de(doc);
    if (a->falta || a->lleno || faltas != bp_releido_faltas() || bp_dec_dudar(doc) || bp_pagina_a_medias() ||
        c->dec_capas != antes->dec_capas || c->pasos_capas != antes->pasos_capas || c->dec_imagenes != antes->dec_imagenes ||
        c->dec_objstm != antes->dec_objstm || !bp_releido_id_de(stm, BP_RELEIDO_ARBOL, &id)) return NULL;
    size_t n = 0;
    for (const bp_arena_block *b = a->head; b; b = b->next) n += sizeof(b->used) + b->used;
    if (n + a->total > bp_arboles_tope(doc)) return NULL;
    bp_pat_arbol *const x = (bp_pat_arbol *)(malloc)(sizeof(*x) + n);
    if (!x) return NULL;
    x->sig = NULL;
    x->id = id;
    memcpy(x->color, color, sizeof(x->color));
    x->capas = bp_oc_activo(doc);
    x->viva = a;
    x->arena = *a;
    x->arena.lee = x->arena.sueltos = NULL;
    x->root = root;
    x->cobra = c->dec_pagina - antes->dec_pagina;
    x->bytes = n + a->total;
    uint8_t *p = x->copia;
    for (const bp_arena_block *b = a->head; b; b = b->next) {
        memcpy(p, &b->used, sizeof(b->used));
        memcpy(p + sizeof(b->used), b->data, b->used);
        p += sizeof(b->used) + b->used;
    }
    return x;
}

/* Ya no se usa: se guarda, sin los bloques que se le hayan añadido. */
static void bp_arbol_devolver(bp_doc *doc, bp_pat_arbol *x) {
    while (x->viva->head != x->arena.head) {
        bp_arena_block *const b = x->viva->head;
        x->viva->head = b->next;
        free(b);
    }
    pthread_mutex_lock(&doc->cache_mu);
    x->sig = (bp_pat_arbol *)doc->arboles;
    doc->arboles = x;
    size_t bytes = 0;
    int n = 0;
    bp_pat_arbol **p = (bp_pat_arbol **)&doc->arboles;
    while (*p && n < BP_ARBOLES && bytes + (*p)->bytes <= bp_arboles_tope(doc)) { /* delante, los últimos que se han usado */
        bytes += (*p)->bytes;
        n++;
        p = &(*p)->sig;
    }
    bp_pat_arbol *fuera = *p;
    *p = NULL;
    pthread_mutex_unlock(&doc->cache_mu);
    while (fuera) {
        bp_pat_arbol *const s = fuera->sig;
        bp_arbol_soltar(fuera);
        fuera = s;
    }
}

void bp_arboles_vaciar(bp_doc *doc) {
    pthread_mutex_lock(&doc->cache_mu);
    bp_pat_arbol *x = (bp_pat_arbol *)doc->arboles;
    doc->arboles = NULL;
    pthread_mutex_unlock(&doc->cache_mu);
    while (x) {
        bp_pat_arbol *const s = x->sig;
        bp_arbol_soltar(x);
        x = s;
    }
}

/* bp_parse_pattern_node de un relleno: el árbol de otra ventana, si está. En *x, el que hay que devolver; x, NULL si no se guardan. */
static bp_pat_node *bp_pat_leer(bp_doc *doc, bp_arena *arena, const bp_val *pat_stm, const float color[3], bp_pat_cache *cache, bp_pat_arbol **x) {
    const bp_val *const stm = x ? bp_resolve(doc, arena, (bp_val *)pat_stm) : NULL;
    if (!stm || stm->type != BP_VAL_STREAM) return bp_parse_pattern_node(doc, arena, pat_stm, color, cache, 0);
    *x = bp_arbol_tomar(doc, stm, color, arena);
    if (*x) return (*x)->root;
    const bp_cuenta antes = *bp_cuenta_de(doc);
    const unsigned faltas = bp_releido_faltas();
    bp_pat_node *const root = bp_parse_pattern_node(doc, arena, pat_stm, color, cache, 0);
    if (root && !cache->rechazado && !cache->falta) *x = bp_arbol_copiar(doc, stm, color, arena, root, &antes, faltas);
    return root;
}
