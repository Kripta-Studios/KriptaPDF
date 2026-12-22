/* SPDX-License-Identifier: AGPL-3.0-only */
/* Máscaras de recorte reutilizables (Kripta Studios, 2026-12-22). Un recorte que solo deja viva una caja pequeña de la
 * página toma una máscara que ya está entera a 0: basta escribir la caja, y al soltarla se vuelve a poner a 0 solo la
 * caja. Los bytes son los de una máscara nueva, así que quien la lee no distingue una de otra. El grupo es del
 * intérprete de más fuera del hilo (los anidados toman del suyo) y tiene como mucho BP_MASCARAS_MAX máscaras; sin
 * ninguna libre, o con otra superficie, la máscara sale de malloc.
 *
 * Con A70 el grupo de la página queda vacío y todas salen de malloc: lo encolado puede leer una máscara después de su
 * Q, y A70 las libera cuando ya nadie la lee. */

enum { BP_MASCARAS_MAX = 8 };

typedef struct bp_mascara {
    uint8_t *px;     /* w * h bytes; fuera de caja, 0 */
    int w;
    int caja[4];     /* [x0, y0, x1, y1): lo único que puede no ser 0 mientras está tomada */
    bool tomada;     /* sin tomar está entera a 0 */
} bp_mascara;

typedef struct bp_mascaras {
    int w, h;
    bp_mascara m[BP_MASCARAS_MAX];
} bp_mascaras;

/* El grupo del intérprete que se ejecuta en este hilo (NULL: ninguno). */
static _Thread_local bp_mascaras *bp_mascaras_tls;

static void bp_mascaras_iniciar(bp_mascaras *g, const bp_surface *surf) {
    memset(g, 0, sizeof(*g));
    g->w = surf->w;
    g->h = surf->h;
}

static void bp_mascaras_liberar(bp_mascaras *g) {
    for (int i = 0; i < BP_MASCARAS_MAX; i++) free(g->m[i].px);
    memset(g, 0, sizeof(*g));
}

/* ¿Hay grupo en este hilo para una superficie de w x h? */
static inline bool bp_mascaras_sirven(int w, int h) {
    return bp_mascaras_tls && bp_mascaras_tls->w == w && bp_mascaras_tls->h == h;
}

/* Una máscara del grupo del hilo (bp_mascaras_sirven) entera a 0, en la que quien llama solo escribirá dentro de caja;
 * NULL si no queda ninguna. */
static bp_mascara *bp_mascara_tomar(const int caja[4]) {
    bp_mascaras *g = bp_mascaras_tls;
    for (int i = 0; i < BP_MASCARAS_MAX; i++) {
        bp_mascara *m = &g->m[i];
        if (m->tomada) continue;
        if (!m->px) m->px = (uint8_t *)calloc((size_t)g->w * (size_t)g->h, 1);
        if (!m->px) return NULL;
        m->w = g->w;
        memcpy(m->caja, caja, sizeof(m->caja));
        m->tomada = true;
        return m;
    }
    return NULL;
}

static void bp_mascara_soltar(bp_mascara *m) {
    for (int y = m->caja[1]; y < m->caja[3]; y++) {
        memset(m->px + (size_t)y * (size_t)m->w + m->caja[0], 0, (size_t)(m->caja[2] - m->caja[0]));
    }
    m->tomada = false;
}
