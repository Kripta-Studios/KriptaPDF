/* SPDX-License-Identifier: AGPL-3.0-only */
/* Celdas de patrón con las mismas figuras (Kripta Studios, 2026-12-23). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * src/patrones/kripta_patron_piezas.inc lo incluye.
 *
 * Partir una celda en piezas depende de sus figuras, no de lo que se pinta en ellas. Si en el mismo relleno ya se ha
 * preparado otra con las mismas, en el mismo sitio y en el mismo orden, sus piezas valen: solo cambian el color o el
 * patrón hijo de cada una. Los subcaminos de una figura pueden ir en otro orden y empezar en otro vértice: lo que hay dentro
 * no depende de eso. */

#define BP_PZ_MOLDES 8       /* celdas distintas que se recuerdan en un relleno */
#define BP_PZ_MOLDE_SUBS 64  /* subcaminos de una figura, a lo más */
#define BP_PZ_MOLDE_VECES 32 /* veces que se mira cada vértice de una celda al buscarle molde, de media y a lo más */

typedef struct bp_pz_molde {
    const bp_pat_node *node;
    const short *dueno;      /* lo que se ve en cada rectángulo elemental de node->pa_rejilla */
    const int *fondos;
    const int (*de)[2];
} bp_pz_molde;

struct bp_pz_moldes {
    int n;
    bp_pz_molde m[BP_PZ_MOLDES];
};

static struct bp_pz_moldes *bp_pz_moldes_nuevos(bp_arena *arena) {
    struct bp_pz_moldes *T = (struct bp_pz_moldes *)bp_arena_alloc(arena, sizeof(*T));
    if (T) T->n = 0;
    return T;
}

/* ¿Es el subcamino i de a el j de b, empezando en cualquiera de sus vértices? 1, en el mismo sentido; -1, en el otro; 0, no.
 * Descuenta de *quedan los vértices comparados; agotado, 0. */
static int bp_pz_mismo_sub(const bp_pat_op *a, int i, const bp_pat_op *b, int j, int64_t *quedan) {
    const int n = a->subs[i].count;
    const bp_pt *u = a->pts + a->subs[i].start, *v = b->pts + b->subs[j].start;
    if (b->subs[j].count != n) return 0;
    if (n == 0) return 1;
    for (int k = 0; k < n && *quedan > 0; k++) {
        int al = 0, reves = 0;
        while (al < n && u[al].x == v[(k + al) % n].x && u[al].y == v[(k + al) % n].y) al++;
        *quedan -= al + 1;
        if (al == n) return 1;
        while (al > 0 && reves < n && u[reves].x == v[(k + n - reves) % n].x &&
               u[reves].y == v[(k + n - reves) % n].y) {
            reves++;
        }
        *quedan -= reves;
        if (reves == n) return -1;
    }
    return 0;
}

static void bp_pz_sub_caja(const bp_pat_op *a, int i, double c[4]) {
    const bp_pt *p = a->pts + a->subs[i].start;
    c[0] = c[1] = DBL_MAX;
    c[2] = c[3] = -DBL_MAX;
    for (int k = 0; k < a->subs[i].count; k++) {
        c[0] = fmin(c[0], p[k].x); c[2] = fmax(c[2], p[k].x);
        c[1] = fmin(c[1], p[k].y); c[3] = fmax(c[3], p[k].y);
    }
}

/* ¿Está el subcamino i de a aparte de los demás? Entonces su sentido no cambia lo que se rellena. */
static bool bp_pz_sub_aparte(const bp_pat_op *a, int i) {
    double c[4], d[4];
    bp_pz_sub_caja(a, i, c);
    for (int k = 0; k < a->n_subs; k++) {
        if (k == i) continue;
        bp_pz_sub_caja(a, k, d);
        if (c[0] < d[2] && d[0] < c[2] && c[1] < d[3] && d[1] < c[3]) return false;
    }
    return true;
}

/* ¿Ocupan lo mismo a y b, y tapan igual lo de debajo? */
static bool bp_pz_misma_figura(const bp_pat_op *a, const bp_pat_op *b, int64_t *quedan) {
    if (a->kind != b->kind || a->x0 != b->x0 || a->y0 != b->y0 || a->x1 != b->x1 || a->y1 != b->y1 ||
        a->even_odd != b->even_odd || a->n_subs != b->n_subs || a->n_pts != b->n_pts || !a->pts != !b->pts ||
        !a->child != !b->child || (a->child && (a->child->pa_media[3] >= 1.0f) != (b->child->pa_media[3] >= 1.0f))) {
        return false;
    }
    if (!a->pts) return true;
    if (a->n_subs > BP_PZ_MOLDE_SUBS) return false;
    uint64_t usados = 0;
    for (int i = 0; i < a->n_subs; i++) {
        int j = 0, sentido = 0;
        for (; j < b->n_subs; j++) {
            if (!(usados >> j & 1u) && (sentido = bp_pz_mismo_sub(a, i, b, j, quedan)) != 0) break;
        }
        if (j == b->n_subs) return false;
        if (sentido < 0 && !a->even_odd) {
            *quedan -= a->n_pts;
            if (!bp_pz_sub_aparte(a, i)) return false;
        }
        usados |= UINT64_C(1) << j;
    }
    return true;
}

/* El molde de una celda como node, o NULL si no hay o si buscarlo cuesta demasiado: con muchos vértices iguales, cada
 * comienzo recorre medio contorno. */
static const bp_pz_molde *bp_pz_molde_de(const bp_pat_node *node) {
    const struct bp_pz_moldes *T = node->pa_moldes;
    int64_t quedan = 0;
    for (int i = 0; i < node->n_ops; i++) quedan += (int64_t)BP_PZ_MOLDE_VECES * node->ops[i].n_pts;
    for (int k = 0; T && k < T->n; k++) {
        const bp_pat_node *o = T->m[k].node;
        bool igual = o->n_ops == node->n_ops && o->bx0 == node->bx0 && o->by0 == node->by0 && o->bx1 == node->bx1 &&
                     o->by1 == node->by1 && o->xstep == node->xstep && o->ystep == node->ystep;
        for (int i = 0; i < node->n_ops && igual; i++) {
            igual = node->ops[i].igual == o->ops[i].igual && bp_pz_misma_figura(&node->ops[i], &o->ops[i], &quedan);
        }
        if (igual) return &T->m[k];
    }
    return NULL;
}

/* Las piezas del molde M con los colores y los hijos de node. */
static struct bp_pz_celda *bp_pz_molde_usar(const bp_pz_molde *M, const bp_pat_node *node, bp_arena *arena) {
    const struct bp_pz_celda *o = M->node->pa_piezas;
    struct bp_pz_celda *z = (struct bp_pz_celda *)bp_arena_alloc(arena, sizeof(*z));
    bp_pz_mixta *m = (bp_pz_mixta *)bp_arena_alloc(arena, (size_t)o->n_mixtas * sizeof(*m));
    bp_pz_pieza *p = (bp_pz_pieza *)bp_arena_alloc(arena, (size_t)o->n * sizeof(*p));
    if (!z || !m || !p) return NULL;
    memcpy(m, o->mixtas, (size_t)o->n_mixtas * sizeof(*m));
    memcpy(p, o->piezas, (size_t)o->n * sizeof(*p));
    *z = *o;
    z->mixtas = m;
    z->piezas = p;
    for (int i = 0; i < o->n; i++) bp_pz_pieza_color(&p[i], node, M->de[i]);
    for (int i = 0; i < o->n_mixtas; i++) {
        bp_pz_mixta_color(&m[i], node, M->fondos[i]);
        bp_pz_mixta_media(&m[i], p);
    }
    bp_pz_celda_sumar(z);
    return z;
}

/* Recuerda node, ya preparado con la lista L y los dueños de sus ex x ey rectángulos. */
static void bp_pz_molde_guardar(const bp_pat_node *node, const bp_pz_lista *L, const short *dueno, int rects,
                                bp_arena *arena) {
    struct bp_pz_moldes *T = node->pa_moldes;
    if (!T || T->n >= BP_PZ_MOLDES || L->n_mixtas == 0) return;
    short *d = (short *)bp_arena_alloc(arena, (size_t)rects * sizeof(*d));
    int *f = (int *)bp_arena_alloc(arena, (size_t)L->n_mixtas * sizeof(*f));
    int (*de)[2] = (int (*)[2])bp_arena_alloc(arena, (size_t)L->n * sizeof(*de));
    if (!d || !f || !de) return;
    memcpy(d, dueno, (size_t)rects * sizeof(*d));
    memcpy(f, L->fondos, (size_t)L->n_mixtas * sizeof(*f));
    memcpy(de, L->de, (size_t)L->n * sizeof(*de));
    T->m[T->n++] = (bp_pz_molde){node, d, f, (const int (*)[2])de};
}
