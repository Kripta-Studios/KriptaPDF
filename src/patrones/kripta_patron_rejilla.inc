/* SPDX-License-Identifier: AGPL-3.0-only */
/* Qué figuras de una celda hay cerca de un punto (Kripta Studios, 2026-12-25). Obra derivada de Kret-PDF-Engine v0.1.0
 * (no0bie). src/patrones/bp_mesh_pat.c lo incluye.
 *
 * Cada muestra de un patrón recorre las figuras de su celda de la última a la primera. Con miles, el relleno cuesta sus
 * píxeles por todas ellas. Lo que ocupan dentro de la /BBox se parte en n x n cuadros y cada uno apunta, en orden, las que
 * lo tocan: la muestra solo mira las de su cuadro. Las que se salta no contienen el punto, así que el dibujo es el mismo.
 * Lo de fuera de los cuadros cae en los del borde. */

#define BP_PAT_REJ_MIN 64  /* figuras desde las que se hace */
#define BP_PAT_REJ_LADO 256
#define BP_PAT_REJ_VECES 16 /* veces que se apunta cada figura, de media, a lo más */
#define BP_PAT_REJ_CUADROS 32 /* de una caja, a lo más: con más se miran todas */

struct bp_pat_rej {
    double fx0, fy0, fx1, fy1; /* la caja de todas las figuras */
    double x0, y0, x1, y1, ix, iy; /* la de los cuadros */
    int n;
    const int *primera; /* las del cuadro k son cual[primera[k], primera[k + 1]) */
    const int *cual;
};

static inline int bp_pat_rej_cuadro(double v, double v0, double inv, int n) {
    const double k = (v - v0) * inv;
    return k >= n ? n - 1 : k > 0.0 ? (int)k : 0;
}

/* Lados de op que se miran en un punto: los de su franja, de media, o todos los de un trazo. */
static double bp_pat_op_lados(const bp_pat_op *op) {
    if (op->kind == BP_PAT_OP_POLY_STROKE) return op->n_pts;
    return op->n_franjas > 0 ? (double)op->franja[op->n_franjas] / op->n_franjas : 0.0;
}

/* Deja en node la rejilla de sus figuras (NULL si son pocas o no compensa) y en node->peso, las figuras y lados que se
 * miran en un punto de su celda, a lo más: la media no vale, que las figuras pueden estar amontonadas en un cuadro. */
static void bp_pat_rej_hacer(bp_pat_node *node, bp_arena *arena) {
    node->rej = NULL;
    node->peso = 0.0;
    for (int i = 0; i < node->n_ops; i++) node->peso += 1.0 + bp_pat_op_lados(&node->ops[i]);
    if (node->n_ops < BP_PAT_REJ_MIN) return;
    struct bp_pat_rej r = {.fx0 = 1e300, .fy0 = 1e300, .fx1 = -1e300, .fy1 = -1e300};
    for (int i = 0; i < node->n_ops; i++) {
        const bp_pat_op *op = &node->ops[i];
        if (!isfinite(op->x0) || !isfinite(op->y0) || !isfinite(op->x1) || !isfinite(op->y1) ||
            op->x0 > op->x1 || op->y0 > op->y1) {
            return;
        }
        r.fx0 = fmin(r.fx0, op->x0);
        r.fy0 = fmin(r.fy0, op->y0);
        r.fx1 = fmax(r.fx1, op->x1);
        r.fy1 = fmax(r.fy1, op->y1);
    }
    /* Una figura lejos de la /BBox no agranda los cuadros. */
    r.x0 = fmax(r.fx0, node->bx0);
    r.y0 = fmax(r.fy0, node->by0);
    r.x1 = fmin(r.fx1, node->bx1);
    r.y1 = fmin(r.fy1, node->by1);
    const double ancho = r.x1 - r.x0, alto = r.y1 - r.y0;
    if (!(ancho > 0.0 && alto > 0.0 && isfinite(ancho) && isfinite(alto))) return;
    double veces = 0.0, peso = 0.0;
    for (r.n = (int)fmin(ceil(sqrt(node->n_ops)), BP_PAT_REJ_LADO); r.n > 1; r.n /= 2) {
        r.ix = r.n / ancho;
        r.iy = r.n / alto;
        if (!isfinite(r.ix) || !isfinite(r.iy)) return;
        veces = peso = 0.0;
        for (int i = 0; i < node->n_ops; i++) {
            const bp_pat_op *op = &node->ops[i];
            const double c = (1.0 + bp_pat_rej_cuadro(op->x1, r.x0, r.ix, r.n) - bp_pat_rej_cuadro(op->x0, r.x0, r.ix, r.n)) *
                             (1.0 + bp_pat_rej_cuadro(op->y1, r.y0, r.iy, r.n) - bp_pat_rej_cuadro(op->y0, r.y0, r.iy, r.n));
            veces += c;
            peso += c * (1.0 + bp_pat_op_lados(op));
        }
        if (veces <= (double)BP_PAT_REJ_VECES * node->n_ops && veces < 1e9) break;
    }
    /* Buscar la siguiente cuesta más que pasar a la de al lado: si no se quita casi todo, no compensa. */
    if (r.n <= 1 || peso / ((double)r.n * r.n) > node->peso / 8.0) return;
    const size_t cuadros = (size_t)r.n * (size_t)r.n;
    int *primera = (int *)bp_arena_alloc(arena, (cuadros + 1) * sizeof(int));
    int *cual = (int *)bp_arena_alloc(arena, (size_t)fmax(veces, 1.0) * sizeof(int));
    struct bp_pat_rej *o = (struct bp_pat_rej *)bp_arena_alloc(arena, sizeof(*o));
    if (!primera || !cual || !o) return;
    memset(primera, 0, (cuadros + 1) * sizeof(int));
    /* Dos vueltas: contar y apuntar. Al apuntar, primera[k + 1] es donde va la siguiente del cuadro k. */
    for (int vuelta = 0; vuelta < 2; vuelta++) {
        for (int i = 0; i < node->n_ops; i++) {
            const bp_pat_op *op = &node->ops[i];
            const int cx0 = bp_pat_rej_cuadro(op->x0, r.x0, r.ix, r.n), cx1 = bp_pat_rej_cuadro(op->x1, r.x0, r.ix, r.n);
            const int cy0 = bp_pat_rej_cuadro(op->y0, r.y0, r.iy, r.n), cy1 = bp_pat_rej_cuadro(op->y1, r.y0, r.iy, r.n);
            for (int cy = cy0; cy <= cy1; cy++) {
                for (int cx = cx0; cx <= cx1; cx++) {
                    const size_t k = (size_t)cy * (size_t)r.n + (size_t)cx;
                    if (vuelta) cual[primera[k + 1]++] = i;
                    else if (k + 2 <= cuadros) primera[k + 2]++;
                }
            }
        }
        for (size_t k = 2; !vuelta && k <= cuadros; k++) primera[k] += primera[k - 1];
    }
    r.primera = primera;
    r.cual = cual;
    *o = r;
    node->rej = o;
    node->peso = 0.0;
    for (size_t k = 0; k < cuadros; k++) {
        double p = 0.0;
        for (int c = primera[k]; c < primera[k + 1]; c++) p += 1.0 + bp_pat_op_lados(&node->ops[cual[c]]);
        node->peso = fmax(node->peso, p);
    }
}

/* Recorrido de la última a la primera de las figuras que pueden tocar una caja o un punto. */
typedef struct {
    const int *cual; /* NULL: todas, de la i para abajo */
    int i, n;
    int a[BP_PAT_REJ_CUADROS], b[BP_PAT_REJ_CUADROS]; /* de cada cuadro quedan cual[a, b) */
} bp_pat_rec;

/* Empieza por la figura i, o la anterior que valga, en la caja [x0, x1] x [y0, y1] (un punto, si no tiene lados). */
static inline void bp_pat_rec_desde(bp_pat_rec *t, const bp_pat_node *node, int i, double x0, double y0, double x1, double y1) {
    const struct bp_pat_rej *r = node->rej;
    t->cual = NULL;
    t->n = 0; /* sin cual no se lee, pero GCC avisa */
    t->i = i;
    if (!r || i < 0) return;
    if (x1 < r->fx0 || x0 > r->fx1 || y1 < r->fy0 || y0 > r->fy1) {
        t->i = -1;
        return;
    }
    if (!(x0 <= x1 && y0 <= y1)) return; /* no es una caja (NaN) */
    const int cx0 = bp_pat_rej_cuadro(x0, r->x0, r->ix, r->n), cx1 = bp_pat_rej_cuadro(x1, r->x0, r->ix, r->n);
    const int cy0 = bp_pat_rej_cuadro(y0, r->y0, r->iy, r->n), cy1 = bp_pat_rej_cuadro(y1, r->y0, r->iy, r->n);
    const int nc = (cx1 - cx0 + 1) * (cy1 - cy0 + 1);
    if (nc > BP_PAT_REJ_CUADROS) return;
    t->n = 0;
    double quedan = 0.0;
    for (int cy = cy0; cy <= cy1; cy++) {
        for (int cx = cx0; cx <= cx1; cx++) {
            const int k = cy * r->n + cx;
            int a = r->primera[k], b = r->primera[k + 1];
            t->a[t->n] = a;
            if (i < node->n_ops - 1) { /* al volver de una figura: cuántas del cuadro no pasan de i */
                while (a < b) {
                    const int m = a + (b - a) / 2;
                    if (r->cual[m] <= i) a = m + 1;
                    else b = m;
                }
            }
            t->b[t->n] = b;
            quedan += b - t->a[t->n++];
        }
    }
    if (nc > 1 && quedan * nc > i) return; /* cuesta menos mirarlas de una en una */
    t->cual = r->cual;
}

/* La siguiente, o -1. */
static inline int bp_pat_rec_sigue(bp_pat_rec *t) {
    if (!t->cual) return t->i >= 0 ? t->i-- : -1;
    if (t->n == 1) return t->b[0] > t->a[0] ? t->cual[--t->b[0]] : -1;
    int mejor = -1;
    for (int c = 0; c < t->n; c++) {
        if (t->b[c] > t->a[c] && t->cual[t->b[c] - 1] > mejor) mejor = t->cual[t->b[c] - 1];
    }
    for (int c = 0; c < t->n; c++) t->b[c] -= t->b[c] > t->a[c] && t->cual[t->b[c] - 1] == mejor;
    return mejor;
}
