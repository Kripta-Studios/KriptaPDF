/* SPDX-License-Identifier: AGPL-3.0-only */
/* Curvas de las celdas de patrón a la escala del dispositivo (Kripta Studios, 2026-12-23). Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). src/patrones/bp_mesh_pat.c lo incluye.
 *
 * Al leer una celda, sus curvas se aplanan con un error de hasta BP_PAT_TOL pasos, sin saber a qué escala se va a ver. En
 * una celda de cientos de píxeles eso ya se nota. Cuando se sabe la escala, las curvas de las celdas grandes que se ven
 * se vuelven a aplanar desde sus puntos de control, con un error de hasta BP_PAT_TOL_PX píxeles. Los trazos no: en cada
 * muestra se miran todos sus tramos, y con más tramos costarían otro tanto más. Tampoco pasa una celda de BP_PAT_FINO_PUNTOS
 * puntos, los que se pueden partir en piezas: si no caben, se aplana con más error. */

#define BP_PAT_TOL_PX 0.2 /* en un círculo se separan unos 0,03; con la mitad se ve igual y cuesta casi el doble */
#define BP_PAT_FINO_MAX 16  /* mitades del error que se prueban a lo más */
#define BP_PAT_FINO_HONDO 5 /* divisiones de más que se permiten a una curva */
#define BP_PAT_FINO_PUNTOS 4096 /* de una celda afinada: los lados que puede tener para partirla (BP_PZ_LADOS) */

/* op con sus curvas aplanadas con un error de tol. Descuenta sus puntos de *caben; false si no caben o no hay memoria. */
static bool bp_pat_op_afinar(bp_pat_op *op, bp_arena *arena, double tol, int *caben) {
    bp_pat_path t;
    memset(&t, 0, sizeof(t));
    int c = 0;
    for (int s = 0; s < op->n_subs; s++) {
        const bp_pat_subpath sub = op->subs[s];
        const int fin = sub.start + sub.count;
        for (int i = sub.start; i < fin && t.pt_len <= *caben;) {
            while (c < op->n_curvas && op->curvas[c].p0 < i) c++;
            const bp_pat_curva *q = c < op->n_curvas ? &op->curvas[c] : NULL;
            if (i == sub.start) {
                bp_pp_move(&t, op->pts[i].x, op->pts[i].y);
                i++;
            } else if (q && q->p0 == i && q->n > 0 && i + q->n <= fin) {
                bp_pp_cubic_rec(&t, q->c[0].x, q->c[0].y, q->c[1].x, q->c[1].y, q->c[2].x, q->c[2].y, q->c[3].x, q->c[3].y,
                                tol * tol, -BP_PAT_FINO_HONDO);
                i += q->n;
            } else {
                bp_pp_line(&t, op->pts[i].x, op->pts[i].y);
                i++;
            }
        }
        if (t.sub_len > 0) t.subs[t.sub_len - 1].closed = sub.closed;
    }
    bool bien = t.sub_len == op->n_subs && t.pt_len >= op->n_pts && t.pt_len <= *caben;
    *caben -= t.pt_len;
    op->pts = bien ? (bp_pt *)bp_arena_alloc(arena, (size_t)t.pt_len * sizeof(*op->pts)) : NULL;
    op->subs = bien ? (bp_pat_subpath *)bp_arena_alloc(arena, (size_t)t.sub_len * sizeof(*op->subs)) : NULL;
    bien = op->pts && op->subs;
    if (bien) {
        memcpy(op->pts, t.pts, (size_t)t.pt_len * sizeof(*op->pts));
        memcpy(op->subs, t.subs, (size_t)t.sub_len * sizeof(*op->subs));
        op->n_pts = t.pt_len;
        op->x0 = op->y0 = DBL_MAX;
        op->x1 = op->y1 = -DBL_MAX;
        for (int i = 0; i < op->n_pts; i++) {
            op->x0 = fmin(op->x0, op->pts[i].x); op->x1 = fmax(op->x1, op->pts[i].x);
            op->y0 = fmin(op->y0, op->pts[i].y); op->y1 = fmax(op->y1, op->pts[i].y);
        }
        op->curvas = NULL;
        op->n_curvas = 0;
        bien = bp_pat_poly_franjas(op, arena);
    }
    bp_pp_free(&t);
    return bien;
}

/* node con las curvas aplanadas con un error de tol; NULL si no puede ser igual que él en lo demás. */
static bp_pat_node *bp_pat_nodo_afinar(const bp_pat_node *node, double tol) {
    bp_arena *arena = node->pa_arena;
    int caben = BP_PAT_FINO_PUNTOS;
    for (int i = 0; i < node->n_ops; i++) caben -= node->ops[i].n_curvas == 0 ? node->ops[i].n_pts : 0;
    bp_pat_node *o = (bp_pat_node *)bp_arena_alloc(arena, sizeof(*o));
    bp_pat_op *ops = (bp_pat_op *)bp_arena_alloc(arena, (size_t)node->n_ops * sizeof(*ops));
    if (!o || !ops) return NULL;
    memcpy(ops, node->ops, (size_t)node->n_ops * sizeof(*ops));
    *o = *node;
    o->ops = ops;
    o->cap_ops = node->n_ops;
    for (int i = 0; i < node->n_ops; i++) {
        bp_pat_op *op = &ops[i];
        if (op->n_curvas == 0) continue;
        if (!bp_pat_op_afinar(op, arena, tol, &caben)) return NULL;
        if (node->ops_within_cell && (op->x0 < node->bx0 - 1e-6 || op->x1 > node->bx0 + node->xstep + 1e-6 ||
                                      op->y0 < node->by0 - 1e-6 || op->y1 > node->by0 + node->ystep + 1e-6)) {
            return NULL;
        }
        o->tx0 = fmin(o->tx0, fmax(op->x0, node->bx0));
        o->ty0 = fmin(o->ty0, fmax(op->y0, node->by0));
        o->tx1 = fmax(o->tx1, fmin(op->x1, node->bx1));
        o->ty1 = fmax(o->ty1, fmin(op->y1, node->by1));
    }
    const double peso = o->peso;
    bp_pat_rej_hacer(o, arena); /* las cajas pueden haber cambiado */
    o->peso = peso;
    memset(o->pa_ligero, 0, sizeof(o->pa_ligero));
    memset(o->pa_mirado, 0, sizeof(o->pa_mirado));
    o->fino = NULL;
    if (!node->pa_ok) return o;
    o->pa = NULL;
    o->pa_rejilla = NULL;
    o->pa_piezas = NULL;
    o->pa_hijos = NULL;
    o->n_pa_hijos = 0;
    o->pv_queda = NULL;
    bp_pa_preparar(o, arena);
    return o->pa_ok ? o : NULL;
}

/* El nodo con el que se pinta p si una unidad de su espacio mide px píxeles. */
static const bp_pat_node *bp_pat_afinar(const bp_pat_node *p, double px) {
    const double tol = BP_PAT_TOL * fmax(p->xstep, p->ystep);
    int k = 0;
    if (!p->pa_arena || !(tol * px > BP_PAT_TOL_PX * (1.0 + 1e-6))) return p;
    int curvas = 0;
    for (int i = 0; i < p->n_ops && curvas <= BP_PAT_FINO_PUNTOS; i++) curvas += p->ops[i].n_curvas;
    if (curvas == 0 || curvas > BP_PAT_FINO_PUNTOS) return p;
    while (k < BP_PAT_FINO_MAX && ldexp(tol, -k) * px > BP_PAT_TOL_PX) k++;
    if (p->fino_k < k) { /* como en bp_pa_a_escala: el nodo es del relleno que lo pinta */
        bp_pat_node *n = (bp_pat_node *)p, *o = NULL;
        n->fino_k = k;
        for (; k > 0 && !o; k -= 2) o = bp_pat_nodo_afinar(p, ldexp(tol, -k)); /* si no cabe, con la mitad de puntos */
        if (o) n->fino = o;
    }
    return p->fino ? p->fino : p;
}

/* Píxeles por unidad del patrón, lo más, si un píxel mide (ux, uy) y (vx, vy) en él. */
static double bp_pat_px(double ux, double uy, double vx, double vy) {
    return fmax(hypot(ux, vx), hypot(uy, vy)) / fabs(ux * vy - vx * uy);
}

/* p, afinado si en la caja [x0, x1] x [y0, y1] de la celda se puede ver el error de alguna curva. */
static const bp_pat_node *bp_pat_afinar_cerca(const bp_pat_node *p, double x0, double y0, double x1, double y1, double ux,
                                              double uy, double vx, double vy) {
    const double tol = BP_PAT_TOL * fmax(p->xstep, p->ystep);
    for (int i = 0; i < p->n_ops; i++) {
        const bp_pat_op *op = &p->ops[i];
        if (op->n_curvas == 0 || x1 + tol < op->x0 || x0 - tol > op->x1 || y1 + tol < op->y0 || y0 - tol > op->y1) continue;
        if (bp_pat_caja_en_poly(op, x0 - tol, y0 - tol, x1 + tol, y1 + tol) < 0) {
            return bp_pat_afinar(p, bp_pat_px(ux, uy, vx, vy));
        }
    }
    return p;
}

/* Lo mismo para la vista de un relleno: rw x rh píxeles a cada lado de (wx, wy). */
static const bp_pat_node *bp_pat_afinar_vista(const bp_pat_node *p, double wx, double wy, double rw, double rh, double ux,
                                              double uy, double vx, double vy) {
    const double hx = fabs(ux) * rw + fabs(vx) * rh, hy = fabs(uy) * rw + fabs(vy) * rh;
    if (wx - hx < p->bx0 || wx + hx > p->cell_x1 || wy - hy < p->by0 || wy + hy > p->cell_y1) {
        return bp_pat_afinar(p, bp_pat_px(ux, uy, vx, vy)); /* se ve más de una celda */
    }
    return bp_pat_afinar_cerca(p, wx - hx, wy - hy, wx + hx, wy + hy, ux, uy, vx, vy);
}
