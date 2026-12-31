/* SPDX-License-Identifier: AGPL-3.0-only */
/* Diccionarios anchos: claves repetidas y búsqueda por nombre sin comparar todas con todas. Kripta Studios, 2026-12-23.
 * Incluido por bp_pdf.c.
 *
 * Hasta BP_DIC_CORTO claves, lo de siempre: cada clave nueva se compara con las anteriores y bp_dict_get las recorre.
 * Un diccionario más ancho es válido (los recursos de una página pueden llevar cientos de miles de nombres) y así
 * costaría un tiempo cuadrático al leerlo, y otro tanto al dibujar cada nombre. Los suyos se juntan sin comparar y se
 * ordenan al cerrarlo: de cada clave repetida queda el último valor en el sitio de la primera, como en los cortos, y
 * el orden se guarda en u.dict.orden para buscar por bisección. Se ordena por texto y sitio, sin tablas de
 * dispersión: ningún juego de nombres lo empeora. */

typedef struct bp_dic_clave {
    const char *key;
    int sitio;
} bp_dic_clave;

static int bp_dic_comparar(const void *a, const void *b) {
    const bp_dic_clave *x = (const bp_dic_clave *)a, *y = (const bp_dic_clave *)b;
    const int c = strcmp(x->key, y->key);
    return c ? c : (x->sitio > y->sitio) - (x->sitio < y->sitio);
}

/* Quita las claves repetidas de las n de kvs y devuelve cuántas quedan, con su orden en *orden (de arena; NULL si no
 * hay sitio para él: entonces se busca recorriéndolas). -1 sin memoria: kvs queda como estaba. */
int bp_dict_juntar(bp_arena *arena, bp_dict_kv *kvs, int n, int **orden) {
    *orden = NULL;
    if (n <= 0) return 0;
    bp_dic_clave *c = (bp_dic_clave *)bp_o_falta(malloc((size_t)n * sizeof(*c)));
    int *nuevo = (int *)bp_o_falta(malloc((size_t)n * sizeof(*nuevo))); /* sitio final de cada clave, o -1 si sobra */
    if (!c || !nuevo) {
        free(c);
        free(nuevo);
        return -1;
    }
    for (int i = 0; i < n; i++) c[i] = (bp_dic_clave){kvs[i].key, i};
    qsort(c, (size_t)n, sizeof(*c), bp_dic_comparar);
    int m = 0; /* claves distintas: c[0..m) */
    for (int i = 0, j; i < n; i = j) {
        for (j = i + 1; j < n && strcmp(c[j].key, c[i].key) == 0; j++) nuevo[c[j].sitio] = -1;
        nuevo[c[i].sitio] = 0;
        kvs[c[i].sitio].val = kvs[c[j - 1].sitio].val;
        c[m++] = c[i];
    }
    int q = 0;
    for (int i = 0; i < n; i++) {
        if (nuevo[i] < 0) continue;
        kvs[q] = kvs[i];
        nuevo[i] = q++;
    }
    int *o = (int *)bp_arena_alloc(arena, (size_t)m * sizeof(*o));
    for (int i = 0; o && i < m; i++) o[i] = nuevo[c[i].sitio];
    *orden = o;
    free(c);
    free(nuevo);
    return m;
}

/* bp_dict_get de un diccionario con u.dict.orden. */
bp_val *bp_dict_buscar(const bp_val *d, const char *key) {
    int bajo = 0, alto = d->u.dict.len;
    while (bajo < alto) {
        const int medio = bajo + (alto - bajo) / 2;
        const bp_dict_kv *kv = &d->u.dict.kvs[d->u.dict.orden[medio]];
        const int c = strcmp(kv->key, key);
        if (c == 0) return kv->val;
        if (c < 0) bajo = medio + 1;
        else alto = medio;
    }
    return NULL;
}
