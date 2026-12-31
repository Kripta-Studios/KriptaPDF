/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo ya hecho para otra ventana (Kripta Studios, 2026-12-30). Lo incluye bp_stream.c.
 *
 * Una página que se ve por ventanas se interpreta entera en cada una: se infla otra vez su contenido y se vuelven a mirar los formularios
 * que quedan fuera (bp_vt_mirar). Aquí quedan, en el documento, los últimos contenidos inflados, y de qué formularios se sabe ya que no
 * llevan dentro otros, ni imágenes en línea, ni sombreados. Solo con un filtro, Flate, escrito en el propio flujo y sin parámetros: de
 * esos se sabe lo que cobran a la página (bp_dec_repetir), y se cobra igual. La página entera ni lo usa ni lo llena.
 *
 * También las mallas de los sombreados que se pintan solas en una superficie vacía, como las de una máscara, que es entera en cada
 * ventana (bp_malla_de_otra): desde la segunda vez que sale una que cuesta más que copiarla. */

#define BP_RELEIDO_BYTES ((size_t)8 << 20) /* entre todos, y no más de 1/64 de la memoria */
#define BP_RELEIDO_N 64
#define BP_RELEIDO_MUDOS 512
#define BP_RELEIDO_CARAS 16

struct bp_releidos { /* bajo cache_mu */
    bp_releido *e[BP_RELEIDO_N];
    uint64_t uso[BP_RELEIDO_N], reloj;
    size_t bytes;
    struct { bp_releido_id id; size_t n; } mudos[BP_RELEIDO_MUDOS]; /* n: lo que dan */
    bp_releido_id caras[BP_RELEIDO_CARAS]; /* las últimas mallas que han costado */
    unsigned n_caras;
};

/* ¿Puede estar a medias lo que ha averiguado o pintado la página? Si le ha fallado una reserva, aunque fuera antes de empezar con esto, no
 * se guarda: la que falla lo dice, pero las ventanas que lo tomaran después no. */
static bool bp_releido_dudar(bp_doc *doc) { return bp_dec_dudar(doc) || bp_pagina_a_medias(); }

static size_t bp_releido_tope(const bp_doc *doc) {
    return doc->mem_budget_bytes > 0 && doc->mem_budget_bytes / 64u < BP_RELEIDO_BYTES ? doc->mem_budget_bytes / 64u : BP_RELEIDO_BYTES;
}

bool bp_releido_id_de(const bp_val *stm, int que, bp_releido_id *k) {
    memset(k, 0, sizeof(*k)); /* se comparan byte a byte */
    if (stm->u.stream.en_memoria || stm->u.stream.obj_num <= 0) return false;
    k->que = que;
    k->num = stm->u.stream.obj_num;
    k->off = stm->u.stream.data_off;
    k->len = stm->u.stream.data_len;
    return true;
}

void bp_releido_soltar(bp_releido *x) {
    if (x && __atomic_sub_fetch(&x->usan, 1, __ATOMIC_ACQ_REL) == 0) free(x);
}

bp_releido *bp_releido_buscar(bp_doc *doc, const bp_releido_id *k) {
    bp_releido *x = NULL;
    pthread_mutex_lock(&doc->cache_mu);
    struct bp_releidos *const l = doc->releidos;
    for (int i = 0; l && i < BP_RELEIDO_N && !x; i++) {
        if (!l->e[i] || memcmp(&l->e[i]->id, k, sizeof(*k)) != 0) continue;
        x = l->e[i];
        l->uso[i] = ++l->reloj;
        __atomic_add_fetch(&x->usan, 1, __ATOMIC_RELAXED);
    }
    pthread_mutex_unlock(&doc->cache_mu);
    return x;
}

bp_releido *bp_releido_nuevo(bp_doc *doc, const bp_releido_id *k, size_t n) {
    bp_releido *x = n > 0 && n <= bp_releido_tope(doc) ? (bp_releido *)(malloc)(sizeof(*x) + n) : NULL;
    if (!x) return NULL;
    x->usan = 1;
    x->n = n;
    x->id = *k;
    return x;
}

static struct bp_releidos *bp_releidos_de(bp_doc *doc) { /* con cache_mu */
    if (!doc->releidos) doc->releidos = (struct bp_releidos *)(calloc)(1, sizeof(struct bp_releidos));
    return doc->releidos;
}

void bp_releido_poner(bp_doc *doc, bp_releido *x) {
    if (bp_releido_dudar(doc)) {
        bp_releido_soltar(x);
        return;
    }
    bp_releido *fuera[BP_RELEIDO_N];
    const size_t tope = bp_releido_tope(doc);
    int k = 0;
    pthread_mutex_lock(&doc->cache_mu);
    struct bp_releidos *const l = bp_releidos_de(doc);
    bool esta = !l || x->n > tope;
    for (int i = 0; i < BP_RELEIDO_N && !esta; i++) esta = l->e[i] && memcmp(&l->e[i]->id, &x->id, sizeof(x->id)) == 0;
    while (!esta) { /* en un sitio libre; si no lo hay o no caben, fuera el que lleva más sin usarse */
        int libre = -1, viejo = -1;
        for (int i = 0; i < BP_RELEIDO_N; i++) {
            if (!l->e[i]) libre = i;
            else if (viejo < 0 || l->uso[i] < l->uso[viejo]) viejo = i;
        }
        if (libre >= 0 && l->bytes + x->n <= tope) {
            l->e[libre] = x;
            l->uso[libre] = ++l->reloj;
            l->bytes += x->n;
            x = NULL;
            break;
        }
        if (viejo < 0) break;
        l->bytes -= l->e[viejo]->n;
        fuera[k++] = l->e[viejo];
        l->e[viejo] = NULL;
    }
    pthread_mutex_unlock(&doc->cache_mu);
    bp_releido_soltar(x);
    while (k > 0) bp_releido_soltar(fuera[--k]);
}

/* El flujo stm, si es de los que se guardan. */
static bool bp_releido_flujo(const bp_val *stm, bp_releido_id *k) {
    const bp_val *const dic = stm->u.stream.dict;
    if (!dic || dic->type != BP_VAL_DICT || bp_dict_get(dic, "DecodeParms") || bp_dict_get(dic, "DP")) return false;
    const bp_val *f = bp_dict_get(dic, "Filter"), *const s = bp_dict_get(dic, "Subtype");
    if (f && f->type == BP_VAL_ARRAY) f = f->u.arr.len == 1 ? f->u.arr.items[0] : NULL;
    return f && (bp_val_is_name(f, "FlateDecode") || bp_val_is_name(f, "Fl")) && (!s || bp_val_is_name(s, "Form")) &&
           bp_releido_id_de(stm, BP_RELEIDO_FLUJO, k);
}

uint8_t *bp_releido_tomar(bp_doc *doc, const bp_val *stm, size_t *n) {
    bp_releido_id k;
    bp_releido *const x = bp_releido_flujo(stm, &k) ? bp_releido_buscar(doc, &k) : NULL;
    if (!x) return NULL;
    uint8_t *d = (uint8_t *)(malloc)(x->n); /* si falla, se lee como siempre */
    if (d && !bp_dec_repetir(doc, x->n)) {
        free(d);
        d = NULL;
    }
    if (d) {
        memcpy(d, x->d, x->n);
        *n = x->n;
    }
    bp_releido_soltar(x);
    return d;
}

void bp_releido_guardar(bp_doc *doc, const bp_val *stm, const uint8_t *d, size_t n) {
    bp_releido_id k;
    bp_releido *const x = d && bp_releido_flujo(stm, &k) ? bp_releido_nuevo(doc, &k, n) : NULL;
    if (!x) return;
    memcpy(x->d, d, n);
    bp_releido_poner(doc, x);
}

bool bp_releido_mudo(bp_doc *doc, const bp_val *stm, size_t *n) {
    bp_releido_id k;
    if (!bp_releido_flujo(stm, &k)) return false;
    pthread_mutex_lock(&doc->cache_mu);
    const struct bp_releidos *const l = doc->releidos;
    const unsigned i = (unsigned)k.num % BP_RELEIDO_MUDOS;
    const bool hay = l && memcmp(&l->mudos[i].id, &k, sizeof(k)) == 0;
    if (hay) *n = l->mudos[i].n;
    pthread_mutex_unlock(&doc->cache_mu);
    return hay;
}

void bp_releido_es_mudo(bp_doc *doc, const bp_val *stm, size_t n) {
    bp_releido_id k;
    if (bp_releido_dudar(doc) || !bp_releido_flujo(stm, &k)) return;
    pthread_mutex_lock(&doc->cache_mu);
    struct bp_releidos *const l = bp_releidos_de(doc);
    if (l) {
        l->mudos[(unsigned)k.num % BP_RELEIDO_MUDOS].id = k;
        l->mudos[(unsigned)k.num % BP_RELEIDO_MUDOS].n = n;
    }
    pthread_mutex_unlock(&doc->cache_mu);
}

bool bp_releido_cara(bp_doc *doc, const bp_releido_id *k, bool apuntar) {
    pthread_mutex_lock(&doc->cache_mu);
    struct bp_releidos *const l = apuntar ? bp_releidos_de(doc) : doc->releidos;
    bool esta = false;
    for (int i = 0; l && i < BP_RELEIDO_CARAS && !esta; i++) esta = memcmp(&l->caras[i], k, sizeof(*k)) == 0;
    if (l && apuntar && !esta) l->caras[l->n_caras++ % BP_RELEIDO_CARAS] = *k;
    pthread_mutex_unlock(&doc->cache_mu);
    return esta;
}

void bp_releido_vaciar(bp_doc *doc) {
    pthread_mutex_lock(&doc->cache_mu);
    struct bp_releidos *const l = doc->releidos;
    doc->releidos = NULL;
    pthread_mutex_unlock(&doc->cache_mu);
    for (int i = 0; l && i < BP_RELEIDO_N; i++) bp_releido_soltar(l->e[i]);
    free(l);
}
