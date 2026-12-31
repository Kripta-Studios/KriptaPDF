/* SPDX-License-Identifier: AGPL-3.0-only */
/* La media por área de un píxel, bajando por los patrones (Kripta Studios, 2026-12-21). Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). src/patrones/kripta_patron_media_area.inc lo incluye dos veces: para los patrones que solo tienen rectángulos y
 * para los demás. Antes hay que definir BP_PA_N(x), el nombre de la función x; BP_PA_N_VERT y BP_PA_N_TOPE, los topes de
 * vértices y de trabajo; BP_PA_N_PIEZAS, si alguna celda puede tener piezas, y con qué se suman: BP_PA_N_MIXTA y
 * BP_PA_N_INTEGRAL. */

static void BP_PA_N(nodo)(const bp_pa_est *e, const BP_PA_N(pol) *q, bp_pa_acum *ac);

/* ¿Compensa la tabla de e, si la hay, para una pieza de caja c que toca esas celdas? Los nodos del árbol que toca son,
 * más o menos, los de la parte de celda que ocupa. */
static inline bool BP_PA_N(renta)(const bp_pa_est *e, const double c[4], double celdas) {
    const bp_pat_node *p = e->p;
    if (BP_PA_N_PIEZAS && p->pa_piezas && celdas > 1.0) return e->tabla != NULL;
    return e->tabla && celdas + (c[2] - c[0]) * p->inv_xstep * (c[3] - c[1]) * p->inv_ystep * p->n_pa >= BP_PA_RENTA;
}

/* La integral de la pieza q, con el origen de una celda en (ox, oy), por la tabla de e; varias: toca más celdas. */
static void BP_PA_N(por_lados)(const bp_pa_est *e, const BP_PA_N(pol) *q, double ox, double oy, bool varias, bp_pa_acum *ac) {
    double s[4];
    int enteras = 0;
    const struct bp_pz_celda *z = BP_PA_N_PIEZAS ? e->p->pa_piezas : NULL;
    double c[4];
    if (BP_PA_N_PIEZAS && !(z && z->lisa)) ac->coste += BP_PA_COSTE_TABLA;
    if (z && z->lisa) { /* el fondo, en toda la pieza, y lo que cambian las piezas */
        BP_PA_N(caja)(q, c);
        const double nx = floor((c[2] - ox) * e->p->inv_xstep) + 1.0, ny = floor((c[3] - oy) * e->p->inv_ystep) + 1.0;
        ac->trabajo += (int)fmin(nx * ny * (2 + z->peso), BP_PA_N_TOPE);
        const double signo = BP_PA_N(area)(q);
        for (int k = 0; k < 4; k++) s[k] = fabs(signo) * z->fondo[k];
        if (ac->trabajo >= BP_PA_N_TOPE || !BP_PA_N_INTEGRAL(e->p, q, signo, c, ox - e->p->bx0, oy - e->p->by0, s, &ac->coste)) {
            ac->dudoso = true;
            return;
        }
        for (int k = 0; k < 4; k++) ac->s[k] += e->jac * s[k];
        return;
    }
    double p[BP_PA_N_VERT][2];
    bp_pl_lugar l[BP_PA_N_VERT][2];
    int esquina[BP_PA_N_VERT];
    ac->trabajo += bp_pl_integral(e->tabla, p, l, esquina, q->n, q->x, q->y, ox, oy, varias ? &enteras : NULL,
                                  BP_PA_N_TOPE - ac->trabajo, s);
    if (z) {
        BP_PA_N(caja)(q, c);
        if (z->peso > 0) {
            const double nx = floor((c[2] - ox) * e->p->inv_xstep) + 1.0, ny = floor((c[3] - oy) * e->p->inv_ystep) + 1.0;
            ac->trabajo += (int)fmin(nx * ny * z->peso, BP_PA_N_TOPE);
        }
    }
    if (ac->trabajo >= BP_PA_N_TOPE) {
        ac->dudoso = true;
        return;
    }
    const double w = e->D[0] * e->D[3] - e->D[1] * e->D[2] < 0.0 ? -e->jac : e->jac;
    for (int k = 0; k < 4; k++) ac->s[k] += w * s[k];
    if (enteras > 0) { /* cada una vale pa_media, que en float no es del todo la media de la tabla */
        const double area = e->p->xstep * e->p->ystep;
        const double *total = bp_pl_total(e->tabla);
        for (int k = 0; k < 4; k++) {
            ac->s[k] += e->jac * enteras * (area * e->p->pa_media[k] - total[k] - (z ? z->suma[k] : 0.0));
        }
    }
    if (z) {
        double mas[4] = {0.0, 0.0, 0.0, 0.0};
        if (!BP_PA_N_INTEGRAL(e->p, q, BP_PA_N(area)(q), c, ox - e->p->bx0, oy - e->p->by0, mas, &ac->coste)) ac->dudoso = true;
        for (int k = 0; k < 4; k++) ac->s[k] += e->jac * mas[k];
    }
}

/* La pieza q (dentro de la celda del origen de e->p) por el árbol de cortes, desde el nodo k. q es del que
 * llama, que no la vuelve a usar: aquí se parte y, en una hoja con patrón hijo, se lleva a su espacio. */
static void BP_PA_N(kd)(const bp_pa_est *e, int k, BP_PA_N(pol) *q, bp_pa_acum *ac) {
    const bp_pat_node *p = e->p;
    const double jac = e->jac;
    BP_PA_N(pol) buf[3];
    double c[4];
    BP_PA_N(caja)(q, c);
    const struct bp_pa_kd *nd = &p->pa[k];
    while (nd->eje >= 0) {
        const int eje = nd->eje;
        if (c[eje + 2] <= nd->corte) { nd = &p->pa[nd->bajo]; continue; }
        if (c[eje] >= nd->corte) { nd = &p->pa[nd->alto]; continue; }
        if (ac->rapido && BP_PA_N(renta)(e, c, 1.0)) {
            BP_PA_N(por_lados)(e, q, p->bx0, p->by0, false, ac);
            return;
        }
        if (++ac->trabajo >= BP_PA_N_TOPE || (BP_PA_N_PIEZAS && ac->pila >= BP_PA_PILA)) {
            ac->dudoso = true;
            bp_pa_sumar(ac, nd->pm, nd->a, fabs(BP_PA_N(area)(q)) * jac);
            return;
        }
        /* lo y hi en los búferes que no son q (q puede ser del que llama) */
        const int iq = q == &buf[0] ? 0 : q == &buf[1] ? 1 : q == &buf[2] ? 2 : -1;
        BP_PA_N(pol) *lo = &buf[iq == 0 ? 1 : 0];
        BP_PA_N(pol) *hi = &buf[iq == 2 ? 1 : 2];
        BP_PA_N(partir)(q, eje == 1, nd->corte, lo, hi);
        /* La llamada recursiva va al subárbol más pequeño y el bucle sigue por el otro: la pila crece a lo sumo
         * log2(nodos), sea cual sea la profundidad del árbol. */
        if (BP_PA_N_PIEZAS) ac->pila++;
        if (p->pa[nd->bajo].nodos <= p->pa[nd->alto].nodos) {
            if (lo->n >= 3) BP_PA_N(kd)(e, nd->bajo, lo, ac);
            if (BP_PA_N_PIEZAS) ac->pila--;
            if (hi->n < 3) return;
            q = hi;
            c[eje] = nd->corte;
            nd = &p->pa[nd->alto];
        } else {
            if (hi->n >= 3) BP_PA_N(kd)(e, nd->alto, hi, ac);
            if (BP_PA_N_PIEZAS) ac->pila--;
            if (lo->n < 3) return;
            q = lo;
            c[eje + 2] = nd->corte;
            nd = &p->pa[nd->bajo];
        }
    }
    ac->trabajo++;
    if (BP_PA_N_PIEZAS && nd->mixta) {
        BP_PA_N_MIXTA(e, nd, q, ac);
        return;
    }
    if (!nd->hijo && nd->a <= 0.0f) return;
    const double area = fabs(BP_PA_N(area)(q));
    if (!(area > 0.0)) return;
    const bp_pat_node *ch = nd->hijo;
    if (!ch) {
        bp_pa_sumar(ac, nd->pm, nd->a, area * jac);
        return;
    }
    /* Al hijo: la pieza por la inversa de su /Matrix (si su celda es menuda, basta su media). */
    bp_pa_est propio;
    const bp_pa_est *h = &propio;
    if (e->hijos) h = e + e->hijos + nd->rama;
    else bp_pa_bajar(e, ch, &propio);
    if (!h->menuda && fabs(area * jac - e->pieza) <= BP_PA_ERROR_MAX) ac->dudoso = true;
    if (h->menuda || area * jac <= e->pieza) {
        float a;
        const float *pm = bp_pa_color_hoja(e, nd, &a);
        bp_pa_sumar(ac, pm, a, area * jac);
        return;
    }
    const bp_mat im = ch->inv_matrix;
    for (int i = 0; i < q->n; i++) {
        const double u = q->x[i], v = q->y[i];
        q->x[i] = im.a * u + im.c * v + im.e;
        q->y[i] = im.b * u + im.d * v + im.f;
    }
    BP_PA_N(nodo)(h, q, ac);
}

/* Lo mismo que bp_pa_nodo si q toca las celdas [fi0, fi1] x [fj0, fj1], más de una. Aparte: sus polígonos ocupan mucha pila. */
static __attribute__((noinline)) void BP_PA_N(por_celdas)(const bp_pa_est *e, const BP_PA_N(pol) *q, double fi0, double fi1,
                                                          double fj0, double fj1, bp_pa_acum *ac) {
    const bp_pat_node *p = e->p;
    const double jac = e->jac, area_celda = p->xstep * p->ystep;
    BP_PA_N(pol) celda;
    /* Columnas de la red: se va separando de q la franja de cada una; luego, de cada franja, cada celda. */
    BP_PA_N(pol) col[2], fila[2], franja;
    const BP_PA_N(pol) *resto = q;
    int rc = 0;
    /* Se cuentan con enteros, que son pocas (BP_PA_N_TOPE): lejos del origen, sumarle uno a una celda no la cambia. */
    const int nfi = (int)(fi1 - fi0) + 1, nfj = (int)(fj1 - fj0) + 1;
    for (int i = 0; i < nfi; i++) {
        const double ox = (fi0 + i) * p->xstep;
        if (i + 1 < nfi) {
            BP_PA_N(partir)(resto, false, p->bx0 + ox + p->xstep, &franja, &col[rc]);
            resto = &col[rc];
            rc ^= 1;
        } else {
            BP_PA_N(copiar)(&franja, resto, 0.0, 0.0);
        }
        if (franja.n >= 3) {
            const BP_PA_N(pol) *resto2 = &franja;
            int rf = 0;
            for (int j = 0; j < nfj; j++) {
                const double oy = (fj0 + j) * p->ystep;
                if (j + 1 < nfj) {
                    BP_PA_N(partir)(resto2, true, p->by0 + oy + p->ystep, &celda, &fila[rf]);
                    resto2 = &fila[rf];
                    rf ^= 1;
                } else {
                    BP_PA_N(copiar)(&celda, resto2, 0.0, 0.0);
                }
                if (celda.n >= 3) {
                    if (fabs(BP_PA_N(area)(&celda)) >= area_celda * (1.0 - 1e-12)) { /* la celda entera */
                        if (BP_PA_N_PIEZAS && p->pa_piezas && p->pa_piezas->lisa) { /* sin pasar por float, como por_lados */
                            for (int k = 0; k < 4; k++) ac->s[k] += jac * p->pa_piezas->entera[k];
                            continue;
                        }
                        bp_pa_sumar(ac, p->pa_media, p->pa_media[3], area_celda * jac);
                    } else {
                        BP_PA_N(copiar)(&celda, &celda, -ox, -oy);
                        BP_PA_N(kd)(e, 0, &celda, ac);
                    }
                }
                if (resto2->n < 3) break;
            }
        }
        if (resto->n < 3) break;
    }
}

/* Suma en ac la integral de lo que pinta e->p sobre el polígono convexo q (en su espacio). */
static void BP_PA_N(nodo)(const bp_pa_est *e, const BP_PA_N(pol) *q, bp_pa_acum *ac) {
    const bp_pat_node *p = e->p;
    const double jac = e->jac;
    double cq[4];
    BP_PA_N(caja)(q, cq);
    const double fi0 = floor((cq[0] - p->bx0) * p->inv_xstep), fi1 = floor((cq[2] - p->bx0) * p->inv_xstep);
    const double fj0 = floor((cq[1] - p->by0) * p->inv_ystep), fj1 = floor((cq[3] - p->by0) * p->inv_ystep);
    const double celdas = (fi1 - fi0 + 1.0) * (fj1 - fj0 + 1.0);
    const bool caben = celdas <= (double)(BP_PA_N_TOPE - ac->trabajo);
    if (e->menuda || e->prof >= BP_PA_PROF || q->n > BP_PA_N_VERT - 4 || !caben) {
        if (!caben || e->prof >= BP_PA_PROF) ac->dudoso = true;
        bp_pa_sumar(ac, p->pa_media, p->pa_media[3], fabs(BP_PA_N(area)(q)) * jac);
        return;
    }
    if (celdas > 1.0 && ac->rapido && BP_PA_N(renta)(e, cq, celdas)) {
        BP_PA_N(por_lados)(e, q, p->bx0 + fi0 * p->xstep, p->by0 + fj0 * p->ystep, true, ac);
        return;
    }
    ac->trabajo += (int)celdas;
    if (fi0 == fi1 && fj0 == fj1) { /* una sola celda */
        BP_PA_N(pol) celda;
        BP_PA_N(copiar)(&celda, q, -fi0 * p->xstep, -fj0 * p->ystep);
        BP_PA_N(kd)(e, 0, &celda, ac);
        return;
    }
    BP_PA_N(por_celdas)(e, q, fi0, fi1, fj0, fj1, ac);
}

/* El rectángulo [X0, X1] x [Y0, Y1] del dispositivo en el espacio de m. */
static inline void BP_PA_N(huella)(const bp_pa_marco *m, double X0, double Y0, double X1, double Y1, BP_PA_N(pol) *q) {
    const double xs[4] = {X0, X1, X1, X0}, ys[4] = {Y0, Y0, Y1, Y1};
    q->n = 4;
    for (int k = 0; k < 4; k++) {
        const double dx = xs[k] - m->cx, dy = ys[k] - m->cy;
        q->x[k] = m->u + dx * m->ux + dy * m->vx;
        q->y[k] = m->v + dx * m->uy + dy * m->vy;
    }
}

/* Color (r, g, b) y cobertura del rectángulo [X0, X1] x [Y0, Y1] del dispositivo: su media por área, bajando desde el
 * patrón solo por los árboles de cortes. Sin incrustar: con -ffast-math cada copia incrustada puede asociar las sumas
 * de la huella a su manera (GCC en arm64 lo hace), y la referencia tiene que ser una sola. */
static __attribute__((noinline)) void BP_PA_N(exacta)(const bp_pa_plan *pl, double X0, double Y0, double X1, double Y1, float out[4]) {
    BP_PA_N(pol) q;
    BP_PA_N(huella)(&pl->marco, X0, Y0, X1, Y1, &q);
    bp_pa_acum ac = {.rapido = false};
    BP_PA_N(nodo)(&pl->est[0], &q, &ac);
    bp_pa_color(ac.s, 0.0, out);
}

/* Lo mismo, para un rectángulo que cae en v, con las tablas: la integral es la misma con otro redondeo, y donde podría
 * verse en el resultado, o si se llega a un tope, se calcula con BP_PA_N(exacta). fallos sube BP_PA_FALLO cada vez que
 * pasa y baja uno cuando no: si pasa a menudo, desde BP_PA_FALLOS no se vuelve a probar. */
static void BP_PA_N(media)(const bp_pa_plan *pl, const bp_pa_vista *v, double X0, double Y0, double X1, double Y1,
                        int *fallos, float out[4]) {
    if (pl->error > 0.0 && *fallos < BP_PA_FALLOS) {
        BP_PA_N(pol) q;
        BP_PA_N(huella)(&v->m, X0, Y0, X1, Y1, &q);
        bp_pa_acum ac = {.trabajo = v->trabajo, .rapido = true};
        if (v->k < 0) BP_PA_N(nodo)(v->e, &q, &ac);
        else BP_PA_N(kd)(v->e, v->k, &q, &ac);
        if (!ac.dudoso && bp_pa_color(ac.s, pl->error, out)) {
            if (*fallos > 0) --*fallos;
            return;
        }
        *fallos += BP_PA_FALLO;
    }
    BP_PA_N(exacta)(pl, X0, Y0, X1, Y1, out);
}
