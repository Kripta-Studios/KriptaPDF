/* SPDX-License-Identifier: AGPL-3.0-only */
/* Cuánto cuesta un relleno de patrón con la media por área y con muestras (Kripta Studios, 2026-12-23). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/patrones/kripta_patron_media_area.inc lo incluye.
 *
 * Con muchas figuras de lados cualesquiera en una celda de pocos píxeles, la media por área puede costar bastante más que
 * las muestras. Antes de pintar se hacen las cuentas en unos cuantos píxeles repartidos por el relleno: lo que recorre
 * cada camino, en instrucciones más o menos. Si la media por área sale cara, se prueba con la media de los hijos cuya
 * celda es pequeña, que es lo que toman las muestras; si aún así lo es, el relleno va con muestras. La decisión es del
 * relleno entero y solo depende de él, no de los hilos, de la máquina ni de la ventana de la página que se pida. */

#define BP_PA_CARO 1.25         /* lo más que puede costar la media por área, en veces lo que las muestras */
#define BP_PA_PRUEBA 256        /* píxeles en los que se mira */
#define BP_PA_PRUEBA_TROZO 16
#define BP_PA_CELDA_HIJA (5.0 / 3.0) /* lado de celda (px) por debajo del cual un hijo vale su media si sale caro */

/* El píxel i de los que se miran: van por la sucesión de razón áurea en dos dimensiones, que los reparte por igual. */
static void bp_pa_pixel(const bp_pa_todo *T, int i, int *px, int *py) {
    const double a = 0.5 + 0.7548776662466927 * i, b = 0.5 + 0.5698402909980532 * i;
    *px = T->x0 + (int)((a - floor(a)) * (T->x1 - T->x0));
    *py = T->y0 + (int)((b - floor(b)) * (T->y1 - T->y0));
}

/* Lo que cuesta bp_pat_eval_sample en (u, v) del patrón p. */
static double bp_pa_coste_muestra(const bp_pat_node *p, double u, double v, bp_mat m) {
    double coste = 0.0;
    for (int nivel = 0; nivel < 128; nivel++) {
        coste += 60.0;
        const double paso = 0.5 * (hypot(m.a, m.b) + hypot(m.c, m.d));
        if (paso >= p->cutoff_pstep) break;
        const double x = bp_wrap_cell(u, p->bx0, p->cell_x1, p->xstep, p->inv_xstep);
        const double y = bp_wrap_cell(v, p->by0, p->cell_y1, p->ystep, p->inv_ystep);
        int i = x <= p->bx1 && y <= p->by1 ? p->n_ops - 1 : -1;
        for (; i >= 0; i--) {
            const bp_pat_op *op = &p->ops[i];
            coste += 8.0;
            if (x < op->x0 || x > op->x1 || y < op->y0 || y > op->y1) continue;
            if (op->pts) {
                const int k = bp_pat_franja_de(op, y);
                coste += 30.0 + 10.0 * (op->franja[k + 1] - op->franja[k]);
            }
            if (bp_pat_op_hits(op, x, y)) break;
        }
        if (i < 0 || !p->ops[i].child || !p->ops[i].child->has_inv) break;
        p = p->ops[i].child;
        const bp_mat im = p->inv_matrix;
        u = im.a * x + im.c * y + im.e;
        v = im.b * x + im.d * y + im.f;
        m = (bp_mat){im.a * m.a + im.c * m.b, im.b * m.a + im.d * m.b, im.a * m.c + im.c * m.d, im.b * m.c + im.d * m.d, 0.0, 0.0};
        coste += 40.0;
    }
    return coste;
}

/* Lo que cuesta un píxel con muestras (bp_pat_worker). */
static double bp_pa_coste_muestras(const bp_pat_job *j, int px, int py) {
    const bp_pat_node *p = j->cur_pat;
    const double paso = 0.5 * (hypot(j->ux, j->uy) + hypot(j->vx, j->vy));
    const double hx = 0.3751 * (fabs(j->ux) + fabs(j->vx)), hy = 0.3751 * (fabs(j->uy) + fabs(j->vy));
    const double dx = px + 0.5 - j->scx, dy = py + 0.5 - j->scy;
    float c[4][3], a[4];
    if (bp_pat_eval_uniform_box(p, j->wx + dx * j->ux + dy * j->vx, j->wy + dx * j->uy + dy * j->vy, j->ux, j->uy, j->vx,
                                j->vy, paso, hx, hy, c[0], &a[0])) {
        return 200.0;
    }
    double coste = 0.0;
    bool igual = true;
    for (int i = 0; i < 4; i++) {
        const double x = dx + (i & 1 ? 0.375 : -0.375), y = dy + (i & 2 ? 0.375 : -0.375);
        const double u = j->wx + x * j->ux + y * j->vx, v = j->wy + x * j->uy + y * j->vy;
        bp_pat_eval_sample(p, u, v, j->ux, j->uy, j->vx, j->vy, paso, 1.0, c[i], &a[i]);
        coste += bp_pa_coste_muestra(p, u, v, (bp_mat){j->ux, j->uy, j->vx, j->vy, 0.0, 0.0});
        igual = igual && fabsf(a[i] - a[0]) < 1e-4f;
        for (int k = 0; k < 3; k++) igual = igual && fabsf(c[i][k] - c[0][k]) <= 1e-4f;
    }
    return 200.0 + (igual ? 2.0 : 8.0) * coste;
}

/* Lo que cuesta un píxel con la media por área. */
static double bp_pa_coste_area(const bp_pa_plan *pl, int px, int py) {
    bp_pa_vista v = bp_pa_vista_raiz(pl);
    double liso[4];
    float color[4];
    if (pl->error > 0.0 && bp_pa_bajar_vista(&v, px, py, px + 1, py + 1, liso)) return BP_PA_COSTE_LISO;
    double coste = BP_PA_COSTE_PIXEL;
    for (int k = pl->error > 0.0 ? 0 : 1; k < 2; k++) { /* con las tablas y, si no vale, por los árboles */
        bp_pa_pol q;
        bp_pa_acum ac = {.trabajo = k == 0 ? v.trabajo : 0, .rapido = k == 0};
        bp_pa_huella(k == 0 ? &v.m : &pl->marco, px, py, px + 1, py + 1, &q);
        if (k == 1) bp_pa_nodo(&pl->est[0], &q, &ac);
        else if (v.k < 0) bp_pa_nodo(v.e, &q, &ac);
        else bp_pa_kd(v.e, v.k, &q, &ac);
        coste += ac.coste;
        if (k == 0 && !ac.dudoso && bp_pa_color(ac.s, pl->error, color)) break;
    }
    return coste;
}

/* Las cuentas de los n píxeles, por trozos de BP_PA_PRUEBA_TROZO: se suman luego en orden, así que no dependen de quién
 * las hace. */
typedef struct bp_pa_prueba {
    const bp_pa_plan *pl;
    const bp_pat_job *j;
    const bp_pa_todo *T;
    int n;
    double area[BP_PA_PRUEBA], muestras[BP_PA_PRUEBA];
} bp_pa_prueba;

static void bp_pa_prueba_trozo(void *ctx, int trozo) {
    bp_pa_prueba *P = (bp_pa_prueba *)ctx;
    const int i0 = trozo * BP_PA_PRUEBA_TROZO, i1 = i0 + BP_PA_PRUEBA_TROZO < P->n ? i0 + BP_PA_PRUEBA_TROZO : P->n;
    for (int i = i0; i < i1; i++) {
        int px, py;
        bp_pa_pixel(P->T, i, &px, &py);
        P->area[i] = bp_pa_coste_area(P->pl, px, py);
        P->muestras[i] = bp_pa_coste_muestras(P->j, px, py);
    }
}

/* ¿Cuesta el relleno de j bastante más con el plan que con muestras? */
static bool bp_pa_caro(const bp_pa_plan *pl, const bp_pat_job *j, const bp_pa_todo *T) {
    bp_pa_prueba P;
    P.pl = pl;
    P.j = j;
    P.T = T;
    P.n = T->npx / 64 < BP_PA_PRUEBA ? (int)(T->npx / 64) : BP_PA_PRUEBA;
    bp_p_repartir(bp_pa_prueba_trozo, &P, (P.n + BP_PA_PRUEBA_TROZO - 1) / BP_PA_PRUEBA_TROZO, P.n < BP_PA_PRUEBA ? 1 : j->hilos);
    double area = 0.0, muestras = 0.0;
    for (int i = 0; i < P.n; i++) {
        area += P.area[i];
        muestras += P.muestras[i];
    }
    return area > BP_PA_CARO * muestras;
}

/* El plan más barato para j, o NULL si va con muestras. */
static bp_pa_plan *bp_pa_barato(const bp_pat_job *j, const bp_pa_todo *T) {
    bp_pa_plan *pl = bp_pa_planear(j, T, BP_PA_CELDA);
    if (!pl || !pl->piezas || !bp_pa_caro(pl, j, T)) return pl;
    const bool hijos = pl->est[0].hijos != 0;
    bp_pa_plan_liberar(pl);
    pl = hijos ? bp_pa_planear(j, T, BP_PA_CELDA_HIJA) : NULL;
    if (!pl || !bp_pa_caro(pl, j, T)) return pl;
    bp_pa_plan_liberar(pl);
    return NULL;
}

/* El plan con el que se pinta j, en las filas [y0, y1), o NULL. Se elige con el tope BP_PA_PIEZA_COSTE y se pinta con
 * BP_PA_PIEZA: el dibujo fino cuesta algo más, y contarlo mandaría a las muestras patrones que con la media por área salen mucho
 * mejor. */
static bp_pa_plan *bp_pa_elegir(const bp_pat_job *j, int y0, int y1) {
    const bp_pat_pagina *p = bp_pat_entera;
    bp_pa_todo T = {j->ix0, y0, j->ix1, y1, 0, p ? p->ancho + p->alto : (double)(j->surf->w + j->surf->h)};
    if (p) {
        T.x0 = (int)floor(p->x0);
        T.y0 = (int)floor(p->y0);
        T.x1 = (int)ceil(p->x1);
        T.y1 = (int)ceil(p->y1);
    }
    T.npx = (size_t)(T.x1 - T.x0) * (size_t)(T.y1 - T.y0);
    bp_pa_plan *pl = bp_pa_barato(j, &T);
    for (int i = 0; pl && i < pl->n; i++) pl->est[i].pieza = BP_PA_PIEZA;
    return pl;
}
