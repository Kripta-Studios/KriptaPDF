/* SPDX-License-Identifier: AGPL-3.0-only */
/* Media exacta por área de los patrones de mosaico hechos de rectángulos (Kripta Studios, 2026-12-21). Obra
 * derivada de Kret-PDF-Engine v0.1.0 (no0bie): trabaja sobre sus nodos de patrón (bp_pat_node, bp_pat_op).
 * src/bp_mesh_pat.c lo incluye antes de bp_pat_worker.
 *
 * El color de un píxel es la integral de lo que pinta el patrón sobre su huella, dividida por su área (filtro
 * de caja). Las celdas se repiten con XStep e YStep y cada una pinta su contenido en orden, recortado a la BBox
 * (ISO 32000-1, 8.7.3.3). La huella (el cuadrado del píxel, recortado al rectángulo del relleno) es en el
 * espacio del patrón un polígono convexo, que se parte por las líneas de la red en una pieza por celda:
 *   - si la pieza es la celda entera, suma la media exacta de la celda por su área;
 *   - si no, baja por el árbol de cortes de la celda (bp_pa_preparar), partiendo la pieza por cada corte que la
 *     cruza, hasta las hojas, rectángulos en los que se ve una sola cosa: un color (suma color por área), un
 *     patrón hijo (baja al hijo con la pieza llevada a su espacio por la inversa de su /Matrix) o nada.
 * Una celda cuyos dos lados miden en el dispositivo menos de BP_PA_CELDA px vale su media (que ya pondera lo
 * que se ve de cada hijo): solo cambia lo que cae en las celdas que corta un borde de la pieza, con errores de
 * signo cualquiera que casi se anulan. Una pieza de menos de BP_PA_PIEZA px² que cae en un patrón hijo vale la
 * media del hijo: su error es a lo sumo BP_PA_PIEZA por el rango de color del hijo (1/16 de ese rango en un
 * píxel). Los topes (profundidad, vértices de una pieza y trabajo por píxel: celdas,
 * cortes y hojas) hacen lo mismo con lo que quede, con la media de la celda o del subárbol de cortes en el que
 * esté la pieza, así que el coste por píxel y la pila están acotados.
 *
 * Condiciones (bp_pa_preparar): la celda solo tiene rectángulos rellenos de color o de un patrón hijo que
 * también las cumpla, todos dentro de la celda, y bajo un hijo con transparencia no hay nada. Si no se
 * cumplen, el patrón va por el camino de muestras de K0. */

#define BP_PA_CELDA (1.0 / 8.0) /* lado de celda (px) por debajo del cual vale su media */
#define BP_PA_PROF 8            /* niveles de patrón por píxel */
#define BP_PA_MAXV 24           /* vértices de una pieza */
#define BP_PA_TRABAJO 256       /* celdas, cortes y hojas por píxel */
#define BP_PA_MAX_OPS 200       /* figuras de una celda */
#define BP_PA_MAX_REJILLA 4096  /* rectángulos elementales de la partición */
#define BP_PA_KD_PROF 48        /* profundidad del árbol de cortes */
#define BP_PA_PIEZA (1.0 / 16.0) /* pieza (px²) por debajo de la cual un patrón hijo vale su media */

/* Nodo del árbol de cortes de una celda. Interno (eje 0: corte en x; 1: en y): bajo y alto son los índices de
 * las dos mitades. Hoja (eje -1): lo que se ve (un color o el patrón hijo). pm (color premultiplicado) y a
 * (cobertura) son la media del rectángulo del nodo. */
struct bp_pa_kd {
    double corte;
    int eje;
    int bajo, alto;
    int nodos;          /* nodos del subárbol, con él */
    float pm[3];
    float a;
    const bp_pat_node *hijo;
};

typedef struct bp_pa_pol {
    int n;
    double x[BP_PA_MAXV], y[BP_PA_MAXV];
} bp_pa_pol;

typedef struct bp_pa_arbol {
    const double *xs, *ys;
    const short *dueno; /* figura que se ve en cada rectángulo elemental, o -1 */
    int ex;
    const bp_pat_node *node;
    struct bp_pa_kd *kd;
    int n;
} bp_pa_arbol;

/* Subárbol de los elementos [i0, i1) x [j0, j1); devuelve su índice, o -1 si es demasiado hondo. Corta por la
 * línea de la rejilla con más frontera (fracción de su largo entre dueños distintos), la más centrada si empatan. */
static int bp_pa_kd_hacer(bp_pa_arbol *A, int i0, int i1, int j0, int j1, int prof) {
    const short *du = A->dueno;
    const int ex = A->ex;
    const int d0 = du[j0 * ex + i0];
    bool uno = true;
    for (int j = j0; j < j1 && uno; j++) {
        for (int i = i0; i < i1 && uno; i++) uno = du[j * ex + i] == d0;
    }
    const int k = A->n++;
    struct bp_pa_kd *nd = &A->kd[k];
    memset(nd, 0, sizeof(*nd));
    double suma[4] = {0.0, 0.0, 0.0, 0.0};
    for (int j = j0; j < j1; j++) {
        for (int i = i0; i < i1; i++) {
            const int d = du[j * ex + i];
            if (d < 0) continue;
            const bp_pat_op *op = &A->node->ops[d];
            const float *c = op->kind == BP_PAT_OP_RECT_PAT ? op->child->pa_media : op->rgb;
            const double ar = (A->xs[i + 1] - A->xs[i]) * (A->ys[j + 1] - A->ys[j]);
            suma[0] += ar * c[0]; suma[1] += ar * c[1]; suma[2] += ar * c[2];
            suma[3] += ar * (op->kind == BP_PAT_OP_RECT_PAT ? c[3] : 1.0f);
        }
    }
    const double inv = 1.0 / ((A->xs[i1] - A->xs[i0]) * (A->ys[j1] - A->ys[j0]));
    for (int c = 0; c < 3; c++) nd->pm[c] = (float)(suma[c] * inv);
    nd->a = (float)(suma[3] * inv);
    if (uno) {
        nd->eje = -1;
        if (d0 >= 0 && A->node->ops[d0].kind == BP_PAT_OP_RECT_PAT) nd->hijo = A->node->ops[d0].child;
        nd->nodos = 1;
        return k;
    }
    if (prof >= BP_PA_KD_PROF) return -1;
    int mejor_eje = -1, mejor = 0;
    double mejor_frac = -1.0, mejor_centro = 0.0;
    for (int eje = 0; eje < 2; eje++) {
        const int a0 = eje ? j0 : i0, a1 = eje ? j1 : i1, b0 = eje ? i0 : j0, b1 = eje ? i1 : j1;
        const double *bs = eje ? A->xs : A->ys;
        for (int c = a0 + 1; c < a1; c++) {
            double frontera = 0.0;
            for (int b = b0; b < b1; b++) {
                const int u = eje ? du[(c - 1) * ex + b] : du[b * ex + c - 1];
                const int v = eje ? du[c * ex + b] : du[b * ex + c];
                if (u != v) frontera += bs[b + 1] - bs[b];
            }
            const double frac = frontera / (bs[b1] - bs[b0]);
            const double centro = fabs((double)(c - a0) / (double)(a1 - a0) - 0.5);
            if (frac > mejor_frac || (frac == mejor_frac && centro < mejor_centro)) {
                mejor_frac = frac;
                mejor_centro = centro;
                mejor_eje = eje;
                mejor = c;
            }
        }
    }
    nd->eje = mejor_eje;
    nd->corte = mejor_eje ? A->ys[mejor] : A->xs[mejor];
    const int bajo = mejor_eje ? bp_pa_kd_hacer(A, i0, i1, j0, mejor, prof + 1)
                               : bp_pa_kd_hacer(A, i0, mejor, j0, j1, prof + 1);
    if (bajo < 0) return -1;
    const int alto = mejor_eje ? bp_pa_kd_hacer(A, i0, i1, mejor, j1, prof + 1)
                               : bp_pa_kd_hacer(A, mejor, i1, j0, j1, prof + 1);
    if (alto < 0) return -1;
    A->kd[k].bajo = bajo;
    A->kd[k].alto = alto;
    A->kd[k].nodos = 1 + A->kd[bajo].nodos + A->kd[alto].nodos;
    return k;
}

/* Árbol de cortes de la celda [bx0, bx0 + XStep] x [by0, by0 + YStep], con lo que se ve en cada hoja, y la media
 * de la celda. Deja node->pa_ok a false si el nodo no cumple las condiciones de la cabecera o no hay memoria. */
static void bp_pa_preparar(bp_pat_node *node, bp_arena *arena) {
    node->pa_ok = false;
    const int n = node->n_ops;
    if (!node->all_rects || !node->ops_within_cell || n <= 0 || n > BP_PA_MAX_OPS) return;
    const double cx0 = node->bx0, cy0 = node->by0;
    const double cx2 = cx0 + node->xstep, cy2 = cy0 + node->ystep;
    const double cx1 = fmin(node->bx1, cx2), cy1 = fmin(node->by1, cy2); /* lo que deja ver la BBox */
    if (!(isfinite(cx0) && isfinite(cy0) && isfinite(cx2) && isfinite(cy2) && cx1 > cx0 && cy1 > cy0)) return;
    for (int i = 0; i < n; i++) {
        const bp_pat_op *op = &node->ops[i];
        if (op->kind == BP_PAT_OP_RECT_FILL) continue;
        if (op->kind != BP_PAT_OP_RECT_PAT || !op->child || !op->child->pa_ok || !op->child->has_inv) return;
    }

    double *xs = (double *)malloc((size_t)(3 + 2 * n) * sizeof(double));
    double *ys = (double *)malloc((size_t)(3 + 2 * n) * sizeof(double));
    short *dueno = NULL;
    int nx = 0, ny = 0;
    if (!xs || !ys) goto fin;
    xs[nx++] = cx0; xs[nx++] = cx1; xs[nx++] = cx2;
    ys[ny++] = cy0; ys[ny++] = cy1; ys[ny++] = cy2;
    for (int i = 0; i < n; i++) {
        const bp_pat_op *op = &node->ops[i];
        xs[nx++] = bp_clampd(op->x0, cx0, cx1); xs[nx++] = bp_clampd(op->x1, cx0, cx1);
        ys[ny++] = bp_clampd(op->y0, cy0, cy1); ys[ny++] = bp_clampd(op->y1, cy0, cy1);
    }
    nx = bp_dedup_coords(xs, nx, 1e-12 * (cx1 - cx0));
    ny = bp_dedup_coords(ys, ny, 1e-12 * (cy1 - cy0));
    if (nx < 2 || ny < 2 || (size_t)(nx - 1) * (size_t)(ny - 1) > BP_PA_MAX_REJILLA) goto fin;
    const int ex = nx - 1, ey = ny - 1;
    dueno = (short *)malloc((size_t)ex * (size_t)ey * sizeof(short));
    if (!dueno) goto fin;

    /* Lo que se ve en cada rectángulo elemental: la figura de más arriba que lo contiene, dentro de la BBox (la
     * rejilla hace que cada uno esté entero dentro o fuera de cada figura). */
    for (int jy = 0; jy < ey; jy++) {
        const double my = 0.5 * (ys[jy] + ys[jy + 1]);
        for (int ix = 0; ix < ex; ix++) {
            const double mx = 0.5 * (xs[ix] + xs[ix + 1]);
            int arriba = -1;
            for (int i = n - 1; i >= 0; i--) {
                const bp_pat_op *op = &node->ops[i];
                if (mx < bp_clampd(op->x0, cx0, cx1) || mx > bp_clampd(op->x1, cx0, cx1) ||
                    my < bp_clampd(op->y0, cy0, cy1) || my > bp_clampd(op->y1, cy0, cy1)) {
                    continue;
                }
                if (arriba >= 0) goto fin; /* algo bajo un hijo con transparencia */
                arriba = i;
                if (op->kind == BP_PAT_OP_RECT_FILL || op->child->pa_media[3] >= 1.0f) break;
            }
            dueno[jy * ex + ix] = (short)arriba;
        }
    }

    bp_pa_arbol A = {xs, ys, dueno, ex, node, NULL, 0};
    A.kd = (struct bp_pa_kd *)bp_arena_alloc(arena, (size_t)(2 * ex * ey) * sizeof(struct bp_pa_kd));
    if (!A.kd || bp_pa_kd_hacer(&A, 0, ex, 0, ey, 0) != 0) goto fin;
    for (int k = 0; k < 3; k++) node->pa_media[k] = A.kd[0].pm[k];
    node->pa_media[3] = A.kd[0].a;
    node->pa = A.kd;
    node->n_pa = A.n;
    node->pa_ok = true;
fin:
    free(xs);
    free(ys);
    free(dueno);
}

static double bp_pa_area(const bp_pa_pol *q) {
    double s = 0.0;
    for (int i = 0, k = q->n - 1; i < q->n; k = i++) s += q->x[k] * q->y[i] - q->x[i] * q->y[k];
    return 0.5 * s;
}

/* Parte q por la recta eje = c (eje y si eje_y): lo que queda en eje <= c va a lo, lo de eje >= c, a hi. */
static void bp_pa_partir(const bp_pa_pol *q, bool eje_y, double c, bp_pa_pol *lo, bp_pa_pol *hi) {
    const double *a = eje_y ? q->y : q->x, *b = eje_y ? q->x : q->y;
    double *la = eje_y ? lo->y : lo->x, *lb = eje_y ? lo->x : lo->y;
    double *ha = eje_y ? hi->y : hi->x, *hb = eje_y ? hi->x : hi->y;
    int nl = 0, nh = 0;
    for (int i = 0, k = q->n - 1; i < q->n; k = i++) {
        if ((a[k] < c && a[i] > c) || (a[k] > c && a[i] < c)) {
            const double t = (c - a[k]) / (a[i] - a[k]);
            const double v = b[k] + t * (b[i] - b[k]);
            la[nl] = c; lb[nl++] = v;
            ha[nh] = c; hb[nh++] = v;
        }
        if (a[i] <= c) { la[nl] = a[i]; lb[nl++] = b[i]; }
        if (a[i] >= c) { ha[nh] = a[i]; hb[nh++] = b[i]; }
    }
    lo->n = nl;
    hi->n = nh;
}

static inline void bp_pa_copiar(bp_pa_pol *d, const bp_pa_pol *q, double dx, double dy) {
    d->n = q->n;
    for (int k = 0; k < q->n; k++) {
        d->x[k] = q->x[k] + dx;
        d->y[k] = q->y[k] + dy;
    }
}

static inline void bp_pa_caja(const bp_pa_pol *q, double c[4]) {
    c[0] = c[2] = q->x[0];
    c[1] = c[3] = q->y[0];
    for (int k = 1; k < q->n; k++) {
        c[0] = fmin(c[0], q->x[k]); c[2] = fmax(c[2], q->x[k]);
        c[1] = fmin(c[1], q->y[k]); c[3] = fmax(c[3], q->y[k]);
    }
}

typedef struct bp_pa_acum {
    double s[4];   /* integral del color premultiplicado y de la cobertura, en px² */
    int trabajo;   /* celdas, cortes y hojas visitados */
} bp_pa_acum;

static inline void bp_pa_sumar(bp_pa_acum *ac, const float *pm, float a, double w) {
    ac->s[0] += w * pm[0];
    ac->s[1] += w * pm[1];
    ac->s[2] += w * pm[2];
    ac->s[3] += w * a;
}

/* ¿La celda de p, con D (del espacio de p al dispositivo), vale ya su media? */
static inline bool bp_pa_menuda(const bp_pat_node *p, const double D[4]) {
    const double t2 = BP_PA_CELDA * BP_PA_CELDA;
    return p->xstep * p->xstep * (D[0] * D[0] + D[2] * D[2]) <= t2 &&
           p->ystep * p->ystep * (D[1] * D[1] + D[3] * D[3]) <= t2;
}

static void bp_pa_nodo(const bp_pat_node *p, const bp_pa_pol *q, const double D[4], int prof, bp_pa_acum *ac);

/* La pieza q (dentro de la celda del origen de p) por el árbol de cortes de p, desde el nodo k. q es del que
 * llama, que no la vuelve a usar: aquí se parte y, en una hoja con patrón hijo, se lleva a su espacio. */
static void bp_pa_kd(const bp_pat_node *p, int k, bp_pa_pol *q, const double D[4], double jac, int prof,
                     bp_pa_acum *ac) {
    bp_pa_pol buf[3];
    double c[4];
    bp_pa_caja(q, c);
    const struct bp_pa_kd *nd = &p->pa[k];
    while (nd->eje >= 0) {
        const int e = nd->eje;
        if (c[e + 2] <= nd->corte) { nd = &p->pa[nd->bajo]; continue; }
        if (c[e] >= nd->corte) { nd = &p->pa[nd->alto]; continue; }
        if (++ac->trabajo >= BP_PA_TRABAJO) {
            bp_pa_sumar(ac, nd->pm, nd->a, fabs(bp_pa_area(q)) * jac);
            return;
        }
        /* lo y hi en los búferes que no son q (q puede ser del que llama) */
        const int iq = q == &buf[0] ? 0 : q == &buf[1] ? 1 : q == &buf[2] ? 2 : -1;
        bp_pa_pol *lo = &buf[iq == 0 ? 1 : 0];
        bp_pa_pol *hi = &buf[iq == 2 ? 1 : 2];
        bp_pa_partir(q, e == 1, nd->corte, lo, hi);
        /* La llamada recursiva va al subárbol más pequeño y el bucle sigue por el otro: la pila crece a lo sumo
         * log2(nodos), sea cual sea la profundidad del árbol. */
        if (p->pa[nd->bajo].nodos <= p->pa[nd->alto].nodos) {
            if (lo->n >= 3) bp_pa_kd(p, nd->bajo, lo, D, jac, prof, ac);
            if (hi->n < 3) return;
            q = hi;
            c[e] = nd->corte;
            nd = &p->pa[nd->alto];
        } else {
            if (hi->n >= 3) bp_pa_kd(p, nd->alto, hi, D, jac, prof, ac);
            if (lo->n < 3) return;
            q = lo;
            c[e + 2] = nd->corte;
            nd = &p->pa[nd->bajo];
        }
    }
    ac->trabajo++;
    if (!nd->hijo && nd->a <= 0.0f) return;
    const double area = fabs(bp_pa_area(q));
    if (!(area > 0.0)) return;
    const bp_pat_node *ch = nd->hijo;
    if (!ch) {
        bp_pa_sumar(ac, nd->pm, nd->a, area * jac);
        return;
    }
    /* Al hijo: la pieza por la inversa de su /Matrix (si su celda es menuda, basta su media). */
    const bp_mat im = ch->inv_matrix, mm = ch->matrix;
    const double Dh[4] = {D[0] * mm.a + D[1] * mm.b, D[0] * mm.c + D[1] * mm.d,
                          D[2] * mm.a + D[3] * mm.b, D[2] * mm.c + D[3] * mm.d};
    if (bp_pa_menuda(ch, Dh) || area * jac <= BP_PA_PIEZA) {
        bp_pa_sumar(ac, nd->pm, nd->a, area * jac);
        return;
    }
    for (int i = 0; i < q->n; i++) {
        const double u = q->x[i], v = q->y[i];
        q->x[i] = im.a * u + im.c * v + im.e;
        q->y[i] = im.b * u + im.d * v + im.f;
    }
    bp_pa_nodo(ch, q, Dh, prof + 1, ac);
}

/* Suma en ac la integral de lo que pinta el nodo p sobre el polígono convexo q (en el espacio de p). D lleva
 * vectores del espacio de p al dispositivo (columnas: imagen de (1, 0) y de (0, 1)). */
static void bp_pa_nodo(const bp_pat_node *p, const bp_pa_pol *q, const double D[4], int prof, bp_pa_acum *ac) {
    const double jac = fabs(D[0] * D[3] - D[1] * D[2]);
    double cq[4];
    bp_pa_caja(q, cq);
    const double fi0 = floor((cq[0] - p->bx0) * p->inv_xstep), fi1 = floor((cq[2] - p->bx0) * p->inv_xstep);
    const double fj0 = floor((cq[1] - p->by0) * p->inv_ystep), fj1 = floor((cq[3] - p->by0) * p->inv_ystep);
    const double celdas = (fi1 - fi0 + 1.0) * (fj1 - fj0 + 1.0);
    if (bp_pa_menuda(p, D) || prof >= BP_PA_PROF || q->n > BP_PA_MAXV - 4 ||
        !(celdas <= (double)(BP_PA_TRABAJO - ac->trabajo))) {
        bp_pa_sumar(ac, p->pa_media, p->pa_media[3], fabs(bp_pa_area(q)) * jac);
        return;
    }
    ac->trabajo += (int)celdas;
    const double area_celda = p->xstep * p->ystep;
    bp_pa_pol celda;
    if (fi0 == fi1 && fj0 == fj1) { /* una sola celda */
        bp_pa_copiar(&celda, q, -fi0 * p->xstep, -fj0 * p->ystep);
        bp_pa_kd(p, 0, &celda, D, jac, prof, ac);
        return;
    }
    /* Columnas de la red: se va separando de q la franja de cada una; luego, de cada franja, cada celda. */
    bp_pa_pol col[2], fila[2], franja;
    const bp_pa_pol *resto = q;
    int rc = 0;
    for (double fi = fi0; fi <= fi1; fi += 1.0) {
        const double ox = fi * p->xstep;
        if (fi < fi1) {
            bp_pa_partir(resto, false, p->bx0 + ox + p->xstep, &franja, &col[rc]);
            resto = &col[rc];
            rc ^= 1;
        } else {
            bp_pa_copiar(&franja, resto, 0.0, 0.0);
        }
        if (franja.n >= 3) {
            const bp_pa_pol *resto2 = &franja;
            int rf = 0;
            for (double fj = fj0; fj <= fj1; fj += 1.0) {
                const double oy = fj * p->ystep;
                if (fj < fj1) {
                    bp_pa_partir(resto2, true, p->by0 + oy + p->ystep, &celda, &fila[rf]);
                    resto2 = &fila[rf];
                    rf ^= 1;
                } else {
                    bp_pa_copiar(&celda, resto2, 0.0, 0.0);
                }
                if (celda.n >= 3) {
                    if (fabs(bp_pa_area(&celda)) >= area_celda * (1.0 - 1e-12)) { /* la celda entera */
                        bp_pa_sumar(ac, p->pa_media, p->pa_media[3], area_celda * jac);
                    } else {
                        bp_pa_copiar(&celda, &celda, -ox, -oy);
                        bp_pa_kd(p, 0, &celda, D, jac, prof, ac);
                    }
                }
                if (resto2->n < 3) break;
            }
        }
        if (resto->n < 3) break;
    }
}

/* Estado de bajada: el nodo, la imagen (u, v) del punto de referencia (cx, cy) del dispositivo, las imágenes de
 * los ejes del píxel y D (del espacio del nodo al dispositivo). */
typedef struct bp_pa_est {
    const bp_pat_node *p;
    double cx, cy, u, v;
    double ux, uy, vx, vy;
    double D[4];
} bp_pa_est;

/* El estado de cur_pat. false si los ejes del trabajo no se pueden invertir. */
static bool bp_pa_raiz(const bp_pat_job *j, bp_pa_est *e) {
    const double det = j->ux * j->vy - j->vx * j->uy;
    if (!isfinite(det) || det == 0.0) return false;
    e->p = j->cur_pat;
    e->cx = j->scx; e->cy = j->scy;
    e->u = j->wx; e->v = j->wy;
    e->ux = j->ux; e->uy = j->uy; e->vx = j->vx; e->vy = j->vy;
    e->D[0] = j->vy / det;
    e->D[1] = -j->vx / det;
    e->D[2] = -j->uy / det;
    e->D[3] = j->ux / det;
    return isfinite(e->D[0]) && isfinite(e->D[1]) && isfinite(e->D[2]) && isfinite(e->D[3]);
}

/* Color (r, g, b) y cobertura del rectángulo [X0, X1] x [Y0, Y1] del dispositivo: su media por área. */
static void bp_pa_media(const bp_pa_est *e, double X0, double Y0, double X1, double Y1, float out[4]) {
    const double xs[4] = {X0, X1, X1, X0}, ys[4] = {Y0, Y0, Y1, Y1};
    bp_pa_pol q;
    q.n = 4;
    for (int k = 0; k < 4; k++) {
        const double dx = xs[k] - e->cx, dy = ys[k] - e->cy;
        q.x[k] = e->u + dx * e->ux + dy * e->vx;
        q.y[k] = e->v + dx * e->uy + dy * e->vy;
    }
    bp_pa_acum ac = {{0.0, 0.0, 0.0, 0.0}, 0};
    out[0] = out[1] = out[2] = out[3] = 0.0f;
    bp_pa_nodo(e->p, &q, e->D, 0, &ac);
    if (!(ac.s[3] > 1e-6)) return;
    const double inv = 1.0 / ac.s[3];
    out[0] = bp_clampf((float)(ac.s[0] * inv), 0.0f, 1.0f);
    out[1] = bp_clampf((float)(ac.s[1] * inv), 0.0f, 1.0f);
    out[2] = bp_clampf((float)(ac.s[2] * inv), 0.0f, 1.0f);
    out[3] = bp_clampf((float)ac.s[3], 0.0f, 1.0f);
}

/* Las filas [y0, y1) del trabajo, salvo los píxeles de [sx0, sx1) x [sy0, sy1) (ya pintados con el periodo de
 * B2). La huella de cada píxel es su cuadrado, recortado al rectángulo del relleno si no es entero. */
static void bp_pa_pintar(const bp_pat_job *j, const bp_pa_est *raiz, int sx0, int sx1, int sy0, int sy1) {
    const bool fast_norm = j->bm == BP_BM_NORMAL && !j->surf->premul;
    for (int py = j->y0; py < j->y1; py++) {
        const bool y_saltar = py >= sy0 && py < sy1;
        for (int px = j->ix0; px < j->ix1; px++) {
            if (y_saltar && px >= sx0 && px < sx1) continue;
            const int idx = py * j->surf->w + px;
            float ca = j->alpha;
            if (j->clip_mask) {
                if (j->clip_mask[idx] == 0) continue;
                ca *= (float)j->clip_mask[idx] * (1.0f / 255.0f);
            }
            double X0 = (double)px, X1 = X0 + 1.0, Y0 = (double)py, Y1 = Y0 + 1.0;
            if (!j->exact_int_rect) {
                X0 = fmax(X0, j->rx0); X1 = fmin(X1, j->rx1);
                Y0 = fmax(Y0, j->ry0); Y1 = fmin(Y1, j->ry1);
                if (!(X1 > X0 && Y1 > Y0)) continue;
            }
            float v[4];
            bp_pa_media(raiz, X0, Y0, X1, Y1, v);
            if (v[3] > 0.0f) bp_pat_write_px(j->surf, idx, v[0], v[1], v[2], ca * v[3], j->bm, fast_norm);
        }
    }
}
