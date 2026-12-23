/* SPDX-License-Identifier: AGPL-3.0-only */
/* Media exacta por área de los patrones de mosaico (Kripta Studios, 2026-12-21). Obra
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
 *     patrón hijo (baja al hijo con la pieza llevada a su espacio por la inversa de su /Matrix) o nada. Una hoja por
 *     la que pasa algún lado que no es de un rectángulo es mixta: un fondo y, encima, piezas convexas
 *     (kripta_patron_piezas.inc).
 * Una celda cuyos dos lados miden en el dispositivo menos de BP_PA_CELDA px vale su media (que ya pondera lo
 * que se ve de cada hijo): solo cambia lo que cae en las celdas que corta un borde de la pieza, con errores de
 * signo cualquiera que casi se anulan. Una pieza de menos de BP_PA_PIEZA px² que cae en un patrón hijo vale la
 * media del hijo: su error es a lo sumo BP_PA_PIEZA por el rango de color del hijo (1/16 de ese rango en un
 * píxel). Los topes (profundidad, vértices de una pieza y trabajo por píxel: celdas,
 * cortes y hojas) hacen lo mismo con lo que quede, con la media de la celda o del subárbol de cortes en el que
 * esté la pieza, así que el coste por píxel y la pila están acotados.
 *
 * Eso es bp_pa_exacta. La ruta rápida da el mismo color bit a bit con menos trabajo:
 *   - los nodos que se ven desde el relleno, con su escala, se calculan una vez (bp_pa_planear);
 *   - los píxeles bajan juntos, por bloques, mientras el bloque caiga entero en una hoja (bp_pa_bloque);
 *   - en un nodo con todos los hijos menudos la celda es una función constante a trozos, y su integral en la pieza sale
 *     de recorrer los lados de la pieza (kripta_patron_integral_lados.inc) en vez de partirla por cada corte.
 * Es la misma integral con otro redondeo: el píxel cuyo color en float podría depender de él se repite con
 * bp_pa_exacta, igual que el que llega a un tope.
 *
 * Condiciones (bp_pa_preparar): la celda solo tiene rellenos (rectángulos o paths cualesquiera) de color o de un
 * patrón hijo que también las cumpla, todos dentro de la celda, y bajo un hijo con transparencia no hay nada. Si no se
 * cumplen, o si salen demasiadas piezas, el patrón va por el camino de muestras de K0. */

#define BP_PA_CELDA (1.0 / 8.0) /* lado de celda (px) por debajo del cual vale su media */
#define BP_PA_PROF 8            /* niveles de patrón por píxel */
#define BP_PA_VERT 24           /* vértices de una pieza, si todo son rectángulos */
#define BP_PA_MAXV 56           /* si no */
#define BP_PA_TRABAJO 256       /* celdas, cortes y hojas por píxel, si todo son rectángulos */
#define BP_PA_TRABAJO_PZ 1024   /* si no */
#define BP_PA_MAX_OPS 200       /* figuras de una celda */
#define BP_PA_MAX_REJILLA 4096  /* rectángulos elementales de la partición */
#define BP_PA_KD_PROF 48        /* profundidad del árbol de cortes */
#define BP_PA_BLOQUE 16         /* lado (potencia de 2) de los bloques de píxeles que bajan juntos */
#define BP_PA_TRAMO 64          /* columnas que se calculan de una vez */
#define BP_PA_MAX_EST 256       /* nodos del plan de un relleno */
#define BP_PA_FALLO 4           /* lo que cuenta un píxel repetido frente a los que no */
#define BP_PA_FALLOS 32         /* cuenta con la que se deja la ruta rápida */
#define BP_PA_LADO_TABLA 128.0  /* celda (ancho más alto, en px) hasta la que se hace tabla */
#define BP_PA_MAX_TABLAS 16384  /* rectángulos elementales en las tablas de un relleno (unos 7 MB) */
#define BP_PA_RENTA 12.0        /* si se esperan menos celdas y nodos en la pieza, el árbol sale mejor que la tabla */
#define BP_PA_ERROR 1e-11       /* error (px²) que se le supone como poco a la ruta rápida */
#define BP_PA_ERROR_MAX 1e-9    /* con más, casi todos los píxeles se repetirían */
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
    int rama;           /* el hijo, en pa_hijos del nodo de patrón */
    int mixta;          /* hoja mixta: su índice en pa_piezas más uno; si no, 0 */
    const bp_pat_node *hijo;
};

/* La rejilla de una celda: sus cortes (ex + 1 y ey + 1) y, en cada rectángulo elemental, la hoja del árbol de cortes
 * en la que está. */
struct bp_pa_rejilla {
    const double *xs, *ys;
    const short *hoja;
    int ex, ey;
};

typedef struct bp_pa_pol {
    int n;
    double x[BP_PA_MAXV], y[BP_PA_MAXV];
} bp_pa_pol;

static inline void bp_pa_caja(const bp_pa_pol *q, double c[4]) {
    c[0] = c[2] = q->x[0];
    c[1] = c[3] = q->y[0];
    for (int k = 1; k < q->n; k++) {
        c[0] = fmin(c[0], q->x[k]); c[2] = fmax(c[2], q->x[k]);
        c[1] = fmin(c[1], q->y[k]); c[3] = fmax(c[3], q->y[k]);
    }
}

/* Lo que no son rectángulos. */
#include "kripta_patron_piezas.inc"

typedef struct bp_pa_arbol {
    const double *xs, *ys;
    const short *dueno; /* figura que se ve en cada rectángulo elemental, o -1 */
    int ex;
    const bp_pat_node *node;
    struct bp_pa_kd *kd;
    short *hoja;        /* por rectángulo elemental, su hoja */
    int n;
    const bp_pz_mixta *mixtas; /* dueno, desde node->n_ops, es una de estas */
} bp_pa_arbol;

/* La integral de una celda por los lados de la pieza. */
#include "kripta_patron_integral_lados.inc"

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
            if (d >= A->node->n_ops) {
                const double *m = A->mixtas[d - A->node->n_ops].media;
                const double am = (A->xs[i + 1] - A->xs[i]) * (A->ys[j + 1] - A->ys[j]);
                for (int c = 0; c < 4; c++) suma[c] += am * m[c];
                continue;
            }
            const bp_pat_op *op = &A->node->ops[d];
            const float *c = op->child ? op->child->pa_media : op->rgb;
            const double ar = (A->xs[i + 1] - A->xs[i]) * (A->ys[j + 1] - A->ys[j]);
            suma[0] += ar * c[0]; suma[1] += ar * c[1]; suma[2] += ar * c[2];
            suma[3] += ar * (op->child ? c[3] : 1.0f);
        }
    }
    const double inv = 1.0 / ((A->xs[i1] - A->xs[i0]) * (A->ys[j1] - A->ys[j0]));
    for (int c = 0; c < 3; c++) nd->pm[c] = (float)(suma[c] * inv);
    nd->a = (float)(suma[3] * inv);
    if (uno) {
        nd->eje = -1;
        if (d0 >= A->node->n_ops) {
            nd->mixta = 1 + d0 - A->node->n_ops;
        } else if (d0 >= 0 && A->node->ops[d0].child) {
            nd->hijo = A->node->ops[d0].child;
            while (A->node->pa_hijos[nd->rama] != nd->hijo) nd->rama++;
        }
        nd->nodos = 1;
        for (int j = j0; j < j1; j++) {
            for (int i = i0; i < i1; i++) A->hoja[j * ex + i] = (short)k;
        }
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

/* dueno de una celda con polígonos: lo que se ve en cada rectángulo elemental o, si son varias cosas, node->n_ops más el
 * índice de la mixta que añade a L. */
static bool bp_pa_mezclas(bp_pz_obra *B, bp_pz_lista *L, const double *xs, int ex, const double *ys, int ey, short *dueno) {
    bp_pz_rejilla g = {xs, ys, ex, ey, dueno, NULL, NULL, 0};
    double (*lados)[4];
    g.n = bp_pz_lados(B->node, B->fino, &lados);
    g.lados = (const double (*)[4])lados;
    if (g.n < 0 || (double)g.n * ex * ey > 8.0 * BP_PZ_TRABAJO) {
        free(lados);
        return false;
    }
    g.suyos = (double (*)[4])malloc((size_t)(g.n + 1) * sizeof(*g.suyos));
    L->mixtas = (bp_pz_mixta *)malloc((size_t)(2 * ex * ey) * sizeof(*L->mixtas));
    L->piezas = (bp_pz_pieza *)malloc(BP_PZ_MAX * sizeof(*L->piezas));
    L->v = (bp_pz_vert *)malloc((size_t)BP_PZ_MAX * (BP_PZ_VERT + 1) * sizeof(*L->v));
    const bool bien = g.suyos && L->mixtas && L->piezas && L->v && bp_pz_celda_mirar(B, L, &g);
    free(lados);
    free(g.suyos);
    return bien;
}

/* Árbol de cortes de la celda [bx0, bx0 + XStep] x [by0, by0 + YStep], con lo que se ve en cada hoja, y la media
 * de la celda. Deja node->pa_ok a false si el nodo no cumple las condiciones de la cabecera o no hay memoria. */
static void bp_pa_preparar(bp_pat_node *node, bp_arena *arena) {
    node->pa_ok = false;
    const int n = node->n_ops;
    if (!node->ops_within_cell || n <= 0 || n > BP_PA_MAX_OPS) return;
    node->pa_hijos = (const bp_pat_node **)bp_arena_alloc(arena, (size_t)n * sizeof(*node->pa_hijos));
    if (!node->pa_hijos) return;
    const double cx0 = node->bx0, cy0 = node->by0;
    const double cx2 = cx0 + node->xstep, cy2 = cy0 + node->ystep;
    const double cx1 = fmin(node->bx1, cx2), cy1 = fmin(node->by1, cy2); /* lo que deja ver la BBox */
    if (!(isfinite(cx0) && isfinite(cy0) && isfinite(cx2) && isfinite(cy2) && cx1 > cx0 && cy1 > cy0)) return;
    for (int i = 0; i < n; i++) {
        const bp_pat_op *op = &node->ops[i];
        if (op->kind == BP_PAT_OP_RECT_FILL || op->kind == BP_PAT_OP_POLY_FILL) continue;
        if ((op->kind != BP_PAT_OP_RECT_PAT && op->kind != BP_PAT_OP_POLY_PAT) || !op->child || !op->child->pa_ok ||
            !op->child->has_inv) {
            return;
        }
        int k = 0;
        while (k < node->n_pa_hijos && node->pa_hijos[k] != op->child) k++;
        node->pa_hijos[k] = op->child;
        if (k == node->n_pa_hijos) node->n_pa_hijos++;
    }

    const double caja[4] = {cx0, cy0, cx1, cy1}, fino = BP_PZ_FINO * fmin(node->xstep, node->ystep);
    int mas = node->all_rects ? 0 : bp_pz_cortes(node, fino, caja, NULL, NULL);
    double *xs = (double *)malloc((size_t)(3 + 2 * n + mas) * sizeof(double));
    double *ys = (double *)malloc((size_t)(3 + 2 * n + mas) * sizeof(double));
    short *dueno = NULL;
    struct bp_pa_kd *kd = NULL;
    bp_pz_lista L = {0};
    bp_pz_obra B = {.node = node, .fino = fino, .limite = {cx1, cy1}};
    int nx, ny;
    if (!xs || !ys) goto fin;
rejilla:
    nx = ny = 0;
    xs[nx++] = cx0; xs[nx++] = cx1; xs[nx++] = cx2;
    ys[ny++] = cy0; ys[ny++] = cy1; ys[ny++] = cy2;
    for (int i = 0; i < n; i++) {
        const bp_pat_op *op = &node->ops[i];
        if (op->pts) continue;
        xs[nx++] = bp_clampd(op->x0, cx0, cx1); xs[nx++] = bp_clampd(op->x1, cx0, cx1);
        ys[ny++] = bp_clampd(op->y0, cy0, cy1); ys[ny++] = bp_clampd(op->y1, cy0, cy1);
    }
    if (mas > 0) {
        bp_pz_cortes(node, fino, caja, xs + nx, ys + ny);
        nx += mas;
        ny += mas;
    }
    nx = bp_dedup_coords(xs, nx, mas > 0 ? fino : 1e-12 * (cx1 - cx0));
    ny = bp_dedup_coords(ys, ny, mas > 0 ? fino : 1e-12 * (cy1 - cy0));
    if (mas > 0 && (nx > BP_PZ_CORTES || ny > BP_PZ_CORTES)) { /* demasiados: que se partan como los demás */
        mas = 0;
        goto rejilla;
    }
    if (nx < 2 || ny < 2 || (size_t)(nx - 1) * (size_t)(ny - 1) > BP_PA_MAX_REJILLA) goto fin;
    const int ex = nx - 1, ey = ny - 1;
    dueno = (short *)malloc((size_t)ex * (size_t)ey * sizeof(short));
    if (!dueno) goto fin;
    if (!node->all_rects && !bp_pa_mezclas(&B, &L, xs, ex, ys, ey, dueno)) goto fin;

    /* Lo que se ve en cada rectángulo elemental: la figura de más arriba que lo contiene, dentro de la BBox (la
     * rejilla hace que cada uno esté entero dentro o fuera de cada figura). */
    for (int jy = 0; jy < ey && node->all_rects; jy++) {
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

    kd = (struct bp_pa_kd *)malloc((size_t)(2 * ex * ey) * sizeof(struct bp_pa_kd));
    short *hoja = (short *)bp_arena_alloc(arena, (size_t)(ex * ey) * sizeof(short));
    bp_pa_arbol A = {xs, ys, dueno, ex, node, kd, hoja, 0, L.mixtas};
    if (!kd || !hoja || bp_pa_kd_hacer(&A, 0, ex, 0, ey, 0) != 0) goto fin;
    struct bp_pa_rejilla *g = (struct bp_pa_rejilla *)bp_arena_alloc(arena, sizeof(*g));
    double *cortes = (double *)bp_arena_alloc(arena, (size_t)(nx + ny) * sizeof(double));
    struct bp_pa_kd *arbol = (struct bp_pa_kd *)bp_arena_alloc(arena, (size_t)A.n * sizeof(*arbol));
    if (!g || !cortes || !arbol) goto fin;
    if (L.n_mixtas > 0) {
        node->pa_piezas = bp_pz_celda_hacer(&L, arena);
        if (!node->pa_piezas) goto fin;
    }
    memcpy(cortes, xs, (size_t)nx * sizeof(double));
    memcpy(cortes + nx, ys, (size_t)ny * sizeof(double));
    memcpy(arbol, kd, (size_t)A.n * sizeof(*arbol));
    *g = (struct bp_pa_rejilla){cortes, cortes + nx, hoja, ex, ey};
    for (int k = 0; k < 3; k++) node->pa_media[k] = kd[0].pm[k];
    node->pa_media[3] = kd[0].a;
    node->pa = arbol;
    node->n_pa = A.n;
    node->pa_rejilla = g;
    node->pa_ok = true;
fin:
    free(xs);
    free(ys);
    free(dueno);
    free(kd);
    free(L.mixtas);
    free(L.piezas);
    free(L.v);
    free(B.t);
}

/* La media de la celda, para el camino de muestras (bp_pat_compute_mean sin muestras). */
static void bp_pa_dar_media(bp_pat_node *node) {
    const float a = bp_clampf(node->pa_media[3], 0.0f, 1.0f);
    node->mean_a = a;
    for (int k = 0; k < 3 && a > 1e-6f; k++) node->mean_rgb[k] = bp_clampf(node->pa_media[k] / a, 0.0f, 1.0f);
    node->has_transparency = a < 0.9999f;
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

/* Un nodo visto desde el dispositivo por un camino de hojas desde el patrón del relleno. */
typedef struct bp_pa_est {
    const bp_pat_node *p;
    double D[4];     /* lleva vectores del espacio de p al dispositivo (columnas: imagen de (1, 0) y de (0, 1)) */
    double jac;      /* |det D| */
    int prof;        /* niveles por encima */
    bool menuda;     /* los dos lados de la celda miden BP_PA_CELDA px o menos: vale su media */
    int hijos;       /* dónde están, detrás de este en el plan, los de p->pa_hijos; 0: no están */
    double lejos;    /* tamaño, en px, de las coordenadas con las que se ha llegado hasta la celda */
    bp_pl_tabla *tabla; /* si todos los hijos son menudos, la de la celda (de quien la hizo antes en el plan), o NULL */
} bp_pa_est;

/* Dónde cae el dispositivo en el espacio de un nodo: (cx, cy) en (u, v), y las imágenes de los ejes del píxel. */
typedef struct bp_pa_marco {
    double cx, cy, u, v;
    double ux, uy, vx, vy;
} bp_pa_marco;

/* Lo que hace falta para pintar un relleno: su marco y los nodos que se ven desde él (el primero, su patrón). Solo se
 * lee mientras se pinta. */
typedef struct bp_pa_plan {
    bp_pa_marco marco;
    int n;             /* nodos en est */
    int tope, vertices; /* los de bp_pa_acum: BP_PA_TRABAJO y BP_PA_VERT o, si alguna celda tiene piezas, BP_PA_TRABAJO_PZ
                         * y BP_PA_MAXV */
    size_t bytes;      /* lo que ocupa, con las tablas */
    double error;      /* lo más (px²) que se separan los redondeos de la ruta rápida y del árbol, o -1: solo el árbol */
    bp_pa_est est[];
} bp_pa_plan;

typedef struct bp_pa_acum {
    double s[4];   /* integral del color premultiplicado y de la cobertura, en px² */
    int trabajo;   /* celdas, cortes y hojas visitados */
    int tope;      /* de trabajo */
    int vertices;  /* tope de los de una pieza */
    bool rapido;   /* se pueden usar las tablas */
    bool dudoso;   /* rapido: se ha llegado a un tope, o cerca de BP_PA_PIEZA, y lo sumado no vale */
} bp_pa_acum;

static inline void bp_pa_sumar(bp_pa_acum *ac, const float *pm, float a, double w) {
    ac->s[0] += w * pm[0];
    ac->s[1] += w * pm[1];
    ac->s[2] += w * pm[2];
    ac->s[3] += w * a;
}

/* e, con D ya puesta, para el nodo p; lejos es el del nodo del que se viene, y (u, v), su origen en el espacio de p. */
static void bp_pa_est_iniciar(bp_pa_est *e, const bp_pat_node *p, int prof, double lejos, double u, double v) {
    const double t2 = BP_PA_CELDA * BP_PA_CELDA;
    const double *D = e->D;
    e->lejos = lejos + (fabs(u) + fabs(p->bx0) + p->xstep) * (fabs(D[0]) + fabs(D[2])) +
               (fabs(v) + fabs(p->by0) + p->ystep) * (fabs(D[1]) + fabs(D[3]));
    e->p = p;
    e->jac = fabs(D[0] * D[3] - D[1] * D[2]);
    e->prof = prof;
    e->menuda = p->xstep * p->xstep * (D[0] * D[0] + D[2] * D[2]) <= t2 &&
                p->ystep * p->ystep * (D[1] * D[1] + D[3] * D[3]) <= t2;
    e->hijos = 0;
    e->tabla = NULL;
}

/* El hijo ch de e->p. */
static void bp_pa_bajar(const bp_pa_est *e, const bp_pat_node *ch, bp_pa_est *h) {
    const bp_mat mm = ch->matrix;
    const double *D = e->D;
    h->D[0] = D[0] * mm.a + D[1] * mm.b;
    h->D[1] = D[0] * mm.c + D[1] * mm.d;
    h->D[2] = D[2] * mm.a + D[3] * mm.b;
    h->D[3] = D[2] * mm.c + D[3] * mm.d;
    bp_pa_est_iniciar(h, ch, e->prof + 1, e->lejos, ch->inv_matrix.e, ch->inv_matrix.f);
}

/* ¿Compensa la tabla de e, si la hay, para una pieza de caja c que toca esas celdas? Los nodos del árbol que toca son,
 * más o menos, los de la parte de celda que ocupa. */
static inline bool bp_pa_renta(const bp_pa_est *e, const double c[4], double celdas) {
    const bp_pat_node *p = e->p;
    return e->tabla && celdas + (c[2] - c[0]) * p->inv_xstep * (c[3] - c[1]) * p->inv_ystep * p->n_pa >= BP_PA_RENTA;
}

/* La integral de la pieza q, con el origen de una celda en (ox, oy), por la tabla de e; varias: toca más celdas. */
static void bp_pa_por_lados(const bp_pa_est *e, const bp_pa_pol *q, double ox, double oy, bool varias, bp_pa_acum *ac) {
    double s[4];
    int enteras = 0;
    const struct bp_pz_celda *z = e->p->pa_piezas;
    ac->trabajo += bp_pl_integral(e->tabla, q->n, q->x, q->y, ox, oy, varias ? &enteras : NULL,
                                  ac->tope - ac->trabajo, s);
    double c[4];
    if (z) {
        bp_pa_caja(q, c);
        if (z->peso > 0) {
            const double nx = floor((c[2] - ox) * e->p->inv_xstep) + 1.0, ny = floor((c[3] - oy) * e->p->inv_ystep) + 1.0;
            ac->trabajo += (int)fmin(nx * ny * z->peso, ac->tope);
        }
    }
    if (ac->trabajo >= ac->tope) {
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
        if (!bp_pz_integral(e->p, q, bp_pa_area(q), c, ox - e->p->bx0, oy - e->p->by0, mas)) ac->dudoso = true;
        for (int k = 0; k < 4; k++) ac->s[k] += e->jac * mas[k];
    }
}

static void bp_pa_nodo(const bp_pa_est *e, const bp_pa_pol *q, bp_pa_acum *ac);

/* Suma la pieza q, de área area, en la que se ve (pm, a) o, si no es NULL, el patrón hijo. */
static void bp_pa_vista_en(const bp_pa_est *e, const bp_pat_node *hijo, int rama, const float *pm, float a,
                           const bp_pa_pol *q, double area, bp_pa_acum *ac) {
    const double w = area * e->jac;
    if (!hijo) {
        bp_pa_sumar(ac, pm, a, w);
        return;
    }
    bp_pa_est propio;
    const bp_pa_est *h = &propio;
    if (e->hijos) h = e + e->hijos + rama;
    else bp_pa_bajar(e, hijo, &propio);
    if (!h->menuda && fabs(w - BP_PA_PIEZA) <= BP_PA_ERROR_MAX) ac->dudoso = true;
    if (h->menuda || w <= BP_PA_PIEZA) {
        bp_pa_sumar(ac, pm, a, w);
        return;
    }
    const bp_mat im = hijo->inv_matrix;
    bp_pa_pol s;
    s.n = q->n;
    for (int i = 0; i < q->n; i++) {
        s.x[i] = im.a * q->x[i] + im.c * q->y[i] + im.e;
        s.y[i] = im.b * q->x[i] + im.d * q->y[i] + im.f;
    }
    bp_pa_nodo(h, &s, ac);
}

/* La pieza q en la hoja mixta nd: lo que se ve en su parte de cada pieza de la hoja, y el fondo en lo demás (en q, menos
 * en esas partes). */
static void bp_pa_mixta(const bp_pa_est *e, const struct bp_pa_kd *nd, const bp_pa_pol *q, bp_pa_acum *ac) {
    const struct bp_pz_celda *z = e->p->pa_piezas;
    const bp_pz_mixta *m = &z->mixtas[nd->mixta - 1];
    const double signo = bp_pa_area(q), area = fabs(signo);
    if (!(area > 0.0)) return;
    double c[4], resto = area;
    bp_pa_caja(q, c);
    bp_pz_corte C;
    C.n = 0;
    bp_pa_acum menos = {.tope = ac->tope, .vertices = ac->vertices, .rapido = ac->rapido}; /* el fondo donde no se ve */
    ac->trabajo += bp_pz_peso(m);
    for (int i = m->p0; i < m->p0 + m->n; i++) {
        const bp_pz_pieza *p = &z->piezas[i];
        if (p->caja[0] >= c[2] || p->caja[2] <= c[0] || p->caja[1] >= c[3] || p->caja[3] <= c[1]) continue;
        if (C.n == 0) bp_pz_corte_hacer(q, signo, &C);
        bp_pa_pol buf[2];
        const bp_pa_pol *t = NULL;
        const double w = bp_pz_comun(&C, z, p, 0.0, 0.0, buf, &t);
        if (w < 0.0) {
            ac->dudoso = true;
            continue;
        }
        if (!(w > 0.0)) continue;
        bp_pa_vista_en(e, p->hijo, p->rama, p->pm, p->a, t, w, ac);
        resto -= w;
        if (!m->hijo) continue;
        menos.trabajo = ac->trabajo;
        bp_pa_vista_en(e, m->hijo, m->rama, m->pm, m->a, t, w, &menos);
        ac->trabajo = menos.trabajo;
    }
    if (resto * e->jac <= BP_PA_PIEZA || !m->hijo) { /* poco: su media, como en una pieza suelta */
        if (m->hijo && fabs(resto * e->jac - BP_PA_PIEZA) <= BP_PA_ERROR_MAX) ac->dudoso = true;
        bp_pa_sumar(ac, m->pm, m->a, resto * e->jac);
        return;
    }
    bp_pa_vista_en(e, m->hijo, m->rama, m->pm, m->a, q, area, ac);
    for (int k = 0; k < 4; k++) ac->s[k] -= menos.s[k];
    ac->dudoso = ac->dudoso || menos.dudoso;
}

/* La pieza q (dentro de la celda del origen de e->p) por el árbol de cortes, desde el nodo k. q es del que
 * llama, que no la vuelve a usar: aquí se parte y, en una hoja con patrón hijo, se lleva a su espacio. */
static void bp_pa_kd(const bp_pa_est *e, int k, bp_pa_pol *q, bp_pa_acum *ac) {
    const bp_pat_node *p = e->p;
    const double jac = e->jac;
    bp_pa_pol buf[3];
    double c[4];
    bp_pa_caja(q, c);
    const struct bp_pa_kd *nd = &p->pa[k];
    while (nd->eje >= 0) {
        const int eje = nd->eje;
        if (c[eje + 2] <= nd->corte) { nd = &p->pa[nd->bajo]; continue; }
        if (c[eje] >= nd->corte) { nd = &p->pa[nd->alto]; continue; }
        if (ac->rapido && bp_pa_renta(e, c, 1.0)) {
            bp_pa_por_lados(e, q, p->bx0, p->by0, false, ac);
            return;
        }
        if (++ac->trabajo >= ac->tope) {
            ac->dudoso = true;
            bp_pa_sumar(ac, nd->pm, nd->a, fabs(bp_pa_area(q)) * jac);
            return;
        }
        /* lo y hi en los búferes que no son q (q puede ser del que llama) */
        const int iq = q == &buf[0] ? 0 : q == &buf[1] ? 1 : q == &buf[2] ? 2 : -1;
        bp_pa_pol *lo = &buf[iq == 0 ? 1 : 0];
        bp_pa_pol *hi = &buf[iq == 2 ? 1 : 2];
        bp_pa_partir(q, eje == 1, nd->corte, lo, hi);
        /* La llamada recursiva va al subárbol más pequeño y el bucle sigue por el otro: la pila crece a lo sumo
         * log2(nodos), sea cual sea la profundidad del árbol. */
        if (p->pa[nd->bajo].nodos <= p->pa[nd->alto].nodos) {
            if (lo->n >= 3) bp_pa_kd(e, nd->bajo, lo, ac);
            if (hi->n < 3) return;
            q = hi;
            c[eje] = nd->corte;
            nd = &p->pa[nd->alto];
        } else {
            if (hi->n >= 3) bp_pa_kd(e, nd->alto, hi, ac);
            if (lo->n < 3) return;
            q = lo;
            c[eje + 2] = nd->corte;
            nd = &p->pa[nd->bajo];
        }
    }
    ac->trabajo++;
    if (nd->mixta) {
        bp_pa_mixta(e, nd, q, ac);
        return;
    }
    if (!nd->hijo && nd->a <= 0.0f) return;
    const double area = fabs(bp_pa_area(q));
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
    if (!h->menuda && fabs(area * jac - BP_PA_PIEZA) <= BP_PA_ERROR_MAX) ac->dudoso = true;
    if (h->menuda || area * jac <= BP_PA_PIEZA) {
        bp_pa_sumar(ac, nd->pm, nd->a, area * jac);
        return;
    }
    const bp_mat im = ch->inv_matrix;
    for (int i = 0; i < q->n; i++) {
        const double u = q->x[i], v = q->y[i];
        q->x[i] = im.a * u + im.c * v + im.e;
        q->y[i] = im.b * u + im.d * v + im.f;
    }
    bp_pa_nodo(h, q, ac);
}

/* Suma en ac la integral de lo que pinta e->p sobre el polígono convexo q (en su espacio). */
static void bp_pa_nodo(const bp_pa_est *e, const bp_pa_pol *q, bp_pa_acum *ac) {
    const bp_pat_node *p = e->p;
    const double jac = e->jac;
    double cq[4];
    bp_pa_caja(q, cq);
    const double fi0 = floor((cq[0] - p->bx0) * p->inv_xstep), fi1 = floor((cq[2] - p->bx0) * p->inv_xstep);
    const double fj0 = floor((cq[1] - p->by0) * p->inv_ystep), fj1 = floor((cq[3] - p->by0) * p->inv_ystep);
    const double celdas = (fi1 - fi0 + 1.0) * (fj1 - fj0 + 1.0);
    const bool caben = celdas <= (double)(ac->tope - ac->trabajo);
    if (e->menuda || e->prof >= BP_PA_PROF || q->n > ac->vertices - 4 || !caben) {
        if (!caben) ac->dudoso = true;
        bp_pa_sumar(ac, p->pa_media, p->pa_media[3], fabs(bp_pa_area(q)) * jac);
        return;
    }
    if (celdas > 1.0 && ac->rapido && bp_pa_renta(e, cq, celdas)) {
        bp_pa_por_lados(e, q, p->bx0 + fi0 * p->xstep, p->by0 + fj0 * p->ystep, true, ac);
        return;
    }
    ac->trabajo += (int)celdas;
    const double area_celda = p->xstep * p->ystep;
    bp_pa_pol celda;
    if (fi0 == fi1 && fj0 == fj1) { /* una sola celda */
        bp_pa_copiar(&celda, q, -fi0 * p->xstep, -fj0 * p->ystep);
        bp_pa_kd(e, 0, &celda, ac);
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
                        bp_pa_kd(e, 0, &celda, ac);
                    }
                }
                if (resto2->n < 3) break;
            }
        }
        if (resto->n < 3) break;
    }
}

static bp_pl_tabla *bp_pa_tabla(const bp_pat_node *p) {
    const struct bp_pa_rejilla *g = p->pa_rejilla;
    const double paso[2] = {p->xstep, p->ystep};
    float (*color)[4] = (float (*)[4])malloc((size_t)(g->ex * g->ey) * sizeof(*color));
    if (!color) return NULL;
    for (int i = 0; i < g->ex * g->ey; i++) {
        const struct bp_pa_kd *nd = &p->pa[g->hoja[i]];
        const bp_pz_mixta *m = nd->mixta ? &p->pa_piezas->mixtas[nd->mixta - 1] : NULL; /* sin sus piezas */
        memcpy(color[i], m ? m->pm : nd->pm, sizeof(nd->pm));
        color[i][3] = m ? m->a : nd->a;
    }
    bp_pl_tabla *T = bp_pl_tabla_hacer(g->xs, g->ex, g->ys, g->ey, paso, (const float (*)[4])color, g->hoja);
    free(color);
    return T;
}

static void bp_pa_plan_liberar(bp_pa_plan *pl) {
    if (!pl) return;
    for (int i = 0; i < pl->n; i++) {
        bool propia = true;
        for (int k = 0; k < i && propia; k++) propia = pl->est[k].tabla != pl->est[i].tabla;
        if (propia) free(pl->est[i].tabla);
    }
    free(pl);
}

/* El plan del relleno de j, de npx píxeles, o NULL si su patrón no va por la media por área, sus ejes no se pueden
 * invertir o no hay memoria. Los nodos se recorren por niveles, hasta BP_PA_MAX_EST; si no caben todos, sin ruta
 * rápida. */
static bp_pa_plan *bp_pa_planear(const bp_pat_job *j, size_t npx) {
    const double det = j->ux * j->vy - j->vx * j->uy;
    if (j->solid_fill || !j->cur_pat->pa_ok || !isfinite(det) || det == 0.0) return NULL;
    const double D[4] = {j->vy / det, -j->vx / det, -j->uy / det, j->ux / det};
    if (!(isfinite(D[0]) && isfinite(D[1]) && isfinite(D[2]) && isfinite(D[3]))) return NULL;
    const size_t bytes = sizeof(bp_pa_plan) + BP_PA_MAX_EST * sizeof(bp_pa_est);
    bp_pa_plan *plan = (bp_pa_plan *)malloc(bytes);
    if (!plan) return NULL;
    plan->bytes = bytes;
    plan->marco = (bp_pa_marco){j->scx, j->scy, j->wx, j->wy, j->ux, j->uy, j->vx, j->vy};
    bp_pa_est *est = plan->est;
    memcpy(est[0].D, D, sizeof(D));
    bp_pa_est_iniciar(&est[0], j->cur_pat, 0, (double)(j->surf->w + j->surf->h), j->wx, j->wy);
    int n = 1;
    plan->tope = BP_PA_TRABAJO;
    plan->vertices = BP_PA_VERT;
    double lejos = 0.0;
    size_t en_tablas = 0;
    for (int i = 0; i < n; i++) {
        bp_pa_est *e = &est[i];
        const bp_pat_node *p = e->p;
        lejos = fmax(lejos, e->lejos);
        if (p->pa_piezas) {
            plan->tope = BP_PA_TRABAJO_PZ;
            plan->vertices = BP_PA_MAXV;
        }
        if (e->menuda || e->prof >= BP_PA_PROF) continue;
        const int hijos = n;
        if (hijos + p->n_pa_hijos > BP_PA_MAX_EST) {
            lejos = DBL_MAX;
            break;
        }
        bool menudos = true;
        for (int k = 0; k < p->n_pa_hijos; k++) {
            bp_pa_bajar(e, p->pa_hijos[k], &est[n]);
            if (!est[n++].menuda) menudos = false;
        }
        if (!menudos) {
            e->hijos = hijos - i;
            continue;
        }
        n = hijos; /* de hijos menudos basta la media, que ya está en las hojas */
        /* Las sumas de la tabla son del orden del área de la celda, y su redondeo crece con ella. */
        const double lado = p->xstep * (fabs(e->D[0]) + fabs(e->D[2])) + p->ystep * (fabs(e->D[1]) + fabs(e->D[3]));
        if (lado > BP_PA_LADO_TABLA) continue;
        lejos = fmax(lejos, lado * lado);
        for (int k = 0; k < i && !e->tabla; k++) {
            if (est[k].p == p) e->tabla = est[k].tabla;
        }
        /* Las tablas, si entre todas no tienen más rectángulos que píxeles el relleno: con menos no salen a cuenta. */
        const size_t rejilla = (size_t)(p->pa_rejilla->ex * p->pa_rejilla->ey);
        if (e->tabla || en_tablas + rejilla > npx || en_tablas + rejilla > BP_PA_MAX_TABLAS) continue;
        e->tabla = bp_pa_tabla(p);
        if (e->tabla) plan->bytes += e->tabla->bytes;
        en_tablas += rejilla;
    }
    plan->n = n;
    /* Cada coordenada se redondea a su tamaño por DBL_EPSILON, y la integral de un píxel, a unas cuantas veces eso. */
    plan->error = fmax(BP_PA_ERROR, 16.0 * DBL_EPSILON * lejos);
    if (!(plan->error <= BP_PA_ERROR_MAX)) plan->error = -1.0;
    return plan;
}

/* Color sin premultiplicar y cobertura de lo sumado en un píxel. Con error > 0, false si un error así en cada suma
 * podría cambiar algún bit del resultado; lo que no se distingue de cero vale cero. */
static bool bp_pa_color(const double s[4], double error, float out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0.0f;
    if (!(s[3] > 1e-6)) return fabs(s[3]) <= error || error == 0.0;
    const double inv = 1.0 / s[3];
    bool firme = s[3] - error > 1e-6;
    for (int k = 0; k < 4; k++) {
        const double v = k < 3 ? s[k] * inv : s[3], d = k < 3 ? error * inv * (1.0 + fabs(v)) : error;
        if (fabs(v) <= d) continue;
        out[k] = bp_clampf((float)v, 0.0f, 1.0f);
        firme = firme && bp_clampf((float)(v - d), 0.0f, 1.0f) == bp_clampf((float)(v + d), 0.0f, 1.0f);
    }
    return firme;
}

/* El rectángulo [X0, X1] x [Y0, Y1] del dispositivo en el espacio de m. */
static inline void bp_pa_huella(const bp_pa_marco *m, double X0, double Y0, double X1, double Y1, bp_pa_pol *q) {
    const double xs[4] = {X0, X1, X1, X0}, ys[4] = {Y0, Y0, Y1, Y1};
    q->n = 4;
    for (int k = 0; k < 4; k++) {
        const double dx = xs[k] - m->cx, dy = ys[k] - m->cy;
        q->x[k] = m->u + dx * m->ux + dy * m->vx;
        q->y[k] = m->v + dx * m->uy + dy * m->vy;
    }
}

/* Hasta dónde se ha bajado con un bloque de píxeles que cae entero en una hoja de cada nivel: el nodo, en su árbol de
 * cortes el nodo k (con el marco en la celda del origen) o, si k < 0, toda su red. */
typedef struct bp_pa_vista {
    const bp_pa_est *e;
    int k;
    int trabajo;       /* de cada píxel hasta aquí */
    bp_pa_marco m;
} bp_pa_vista;

/* Color (r, g, b) y cobertura del rectángulo [X0, X1] x [Y0, Y1] del dispositivo: su media por área, bajando desde el
 * patrón solo por los árboles de cortes. Sin incrustar: con -ffast-math cada copia incrustada puede asociar las sumas
 * de la huella a su manera (GCC en arm64 lo hace), y la referencia tiene que ser una sola. */
static __attribute__((noinline)) void bp_pa_exacta(const bp_pa_plan *pl, double X0, double Y0, double X1, double Y1, float out[4]) {
    bp_pa_pol q;
    bp_pa_huella(&pl->marco, X0, Y0, X1, Y1, &q);
    bp_pa_acum ac = {.tope = pl->tope, .vertices = pl->vertices, .rapido = false};
    bp_pa_nodo(&pl->est[0], &q, &ac);
    bp_pa_color(ac.s, 0.0, out);
}

/* Lo mismo, para un rectángulo que cae en v, con las tablas: la integral es la misma con otro redondeo, y donde podría
 * verse en el resultado, o si se llega a un tope, se calcula con bp_pa_exacta. fallos sube BP_PA_FALLO cada vez que
 * pasa y baja uno cuando no: si pasa a menudo, desde BP_PA_FALLOS no se vuelve a probar. */
static void bp_pa_media(const bp_pa_plan *pl, const bp_pa_vista *v, double X0, double Y0, double X1, double Y1,
                        int *fallos, float out[4]) {
    if (pl->error > 0.0 && *fallos < BP_PA_FALLOS) {
        bp_pa_pol q;
        bp_pa_huella(&v->m, X0, Y0, X1, Y1, &q);
        bp_pa_acum ac = {.trabajo = v->trabajo, .tope = pl->tope, .vertices = pl->vertices, .rapido = true};
        if (v->k < 0) bp_pa_nodo(v->e, &q, &ac);
        else bp_pa_kd(v->e, v->k, &q, &ac);
        if (!ac.dudoso && bp_pa_color(ac.s, pl->error, out)) {
            if (*fallos > 0) --*fallos;
            return;
        }
        *fallos += BP_PA_FALLO;
    }
    bp_pa_exacta(pl, X0, Y0, X1, Y1, out);
}

/* Baja v mientras el rectángulo [X0, X1] x [Y0, Y1] caiga entero en una celda y en una hoja. true si termina en una
 * hoja que vale lo mismo en todas partes: su color premultiplicado y su cobertura, en liso. */
static bool bp_pa_bajar_vista(bp_pa_vista *v, double X0, double Y0, double X1, double Y1, double liso[4]) {
    bp_pa_marco *m = &v->m;
    const double cx = 0.5 * (X0 + X1), cy = 0.5 * (Y0 + Y1), rx = 0.5 * (X1 - X0), ry = 0.5 * (Y1 - Y0);
    m->u += (cx - m->cx) * m->ux + (cy - m->cy) * m->vx;
    m->v += (cx - m->cx) * m->uy + (cy - m->cy) * m->vy;
    m->cx = cx;
    m->cy = cy;
    for (;;) {
        const bp_pa_est *e = v->e;
        const bp_pat_node *p = e->p;
        const double ru = rx * fabs(m->ux) + ry * fabs(m->vx), rv = rx * fabs(m->uy) + ry * fabs(m->vy);
        if (v->k < 0) {
            const double fi = floor((m->u - ru - p->bx0) * p->inv_xstep);
            const double fj = floor((m->v - rv - p->by0) * p->inv_ystep);
            if (e->menuda || e->prof >= BP_PA_PROF || fi != floor((m->u + ru - p->bx0) * p->inv_xstep) ||
                fj != floor((m->v + rv - p->by0) * p->inv_ystep)) {
                return false;
            }
            m->u -= fi * p->xstep;
            m->v -= fj * p->ystep;
            v->k = 0;
            v->trabajo++;
        }
        const double c[4] = {m->u - ru, m->v - rv, m->u + ru, m->v + rv};
        const struct bp_pa_kd *nd = &p->pa[v->k];
        while (nd->eje >= 0) {
            if (c[nd->eje + 2] <= nd->corte) v->k = nd->bajo;
            else if (c[nd->eje] >= nd->corte) v->k = nd->alto;
            else return false;
            nd = &p->pa[v->k];
        }
        const bp_pat_node *hijo = nd->hijo;
        const float *pm = nd->pm, *a = &nd->a;
        int rama = nd->rama, de_mas = 0;
        if (nd->mixta) { /* entero en una pieza o en el fondo */
            const struct bp_pz_celda *z = p->pa_piezas;
            const bp_pz_mixta *x = &z->mixtas[nd->mixta - 1];
            hijo = x->hijo; pm = x->pm; a = &x->a; rama = x->rama;
            de_mas = bp_pz_peso(x);
            for (int i = x->p0; i < x->p0 + x->n; i++) {
                const bp_pz_pieza *z1 = &z->piezas[i];
                const int donde = bp_pz_caja_en(z, z1, m->u, m->v, ru, rv);
                if (donde == 0) continue;
                if (donde < 0) return false;
                hijo = z1->hijo; pm = z1->pm; a = &z1->a; rama = z1->rama;
                break;
            }
        }
        if (!hijo || !e->hijos || e[e->hijos + rama].menuda) {
            for (int k = 0; k < 3; k++) liso[k] = pm[k];
            liso[3] = *a;
            return true;
        }
        const bp_mat im = hijo->inv_matrix;
        *m = (bp_pa_marco){cx, cy, im.a * m->u + im.c * m->v + im.e, im.b * m->u + im.d * m->v + im.f,
                           im.a * m->ux + im.c * m->uy, im.b * m->ux + im.d * m->uy,
                           im.a * m->vx + im.c * m->vy, im.b * m->vx + im.d * m->vy};
        v->e = e + e->hijos + rama;
        v->k = -1;
        v->trabajo += 1 + de_mas;
    }
}

/* Píxeles enteros [x0, x1) x [y0, y1) y dónde va su color (r, g, b, cobertura): el de (x, y), en
 * out + ((y - y0) * ancho + x - x0) * 4. Con máscara (de paso w), los que valen cero no se calculan. */
typedef struct bp_pa_zona {
    int x0, y0, x1, y1;
    const uint8_t *mascara;
    int w;
    float *out;
    int ancho;
    int fallos;    /* de bp_pa_media */
} bp_pa_zona;

static bool bp_pa_tapado(const bp_pa_zona *z, int x0, int y0, int x1, int y1) {
    if (!z->mascara) return false;
    for (int y = y0; y < y1; y++) {
        const uint8_t *m = z->mascara + (size_t)y * (size_t)z->w;
        for (int x = x0; x < x1; x++) {
            if (m[x]) return false;
        }
    }
    return true;
}

/* El bloque de lado x lado con esquina en (x0, y0), recortado a la zona, desde la vista de su padre. */
static void bp_pa_bloque(const bp_pa_plan *pl, const bp_pa_vista *padre, bp_pa_zona *z, int x0, int y0, int lado) {
    const int x1 = x0 + lado < z->x1 ? x0 + lado : z->x1, y1 = y0 + lado < z->y1 ? y0 + lado : z->y1;
    if (bp_pa_tapado(z, x0, y0, x1, y1)) return;
    float *out = z->out + ((size_t)(y0 - z->y0) * (size_t)z->ancho + (size_t)(x0 - z->x0)) * 4u;
    bp_pa_vista v = *padre;
    double liso[4];
    float color[4];
    if (pl->error > 0.0 && bp_pa_bajar_vista(&v, x0, y0, x1, y1, liso) && bp_pa_color(liso, pl->error, color)) {
        for (int y = y0; y < y1; y++, out += (size_t)z->ancho * 4u) {
            for (int x = 0; x < x1 - x0; x++) memcpy(out + x * 4, color, sizeof(color));
        }
        return;
    }
    if (lado == 1) {
        bp_pa_media(pl, &v, x0, y0, x1, y1, &z->fallos, out);
        return;
    }
    const int medio = lado / 2;
    for (int y = y0; y < y1; y += medio) {
        for (int x = x0; x < x1; x += medio) bp_pa_bloque(pl, &v, z, x, y, medio);
    }
}

static bp_pa_vista bp_pa_vista_raiz(const bp_pa_plan *pl) {
    return (bp_pa_vista){&pl->est[0], -1, 0, pl->marco};
}

static void bp_pa_colores(const bp_pa_plan *pl, bp_pa_zona *z) {
    const bp_pa_vista raiz = bp_pa_vista_raiz(pl);
    for (int y = z->y0; y < z->y1; y += BP_PA_BLOQUE) {
        for (int x = z->x0; x < z->x1; x += BP_PA_BLOQUE) bp_pa_bloque(pl, &raiz, z, x, y, BP_PA_BLOQUE);
    }
}

/* Escribe el píxel (px, py) de color c con el alfa y la máscara de j. */
static inline void bp_pa_escribir(const bp_pat_job *j, int px, int py, const float c[4], bool fast_norm) {
    const int idx = py * j->surf->w + px;
    float ca = j->alpha;
    if (j->clip_mask) {
        if (j->clip_mask[idx] == 0) return;
        ca *= (float)j->clip_mask[idx] * (1.0f / 255.0f);
    }
    if (c[3] > 0.0f) bp_pat_write_px(j->surf, idx, c[0], c[1], c[2], ca * c[3], j->bm, fast_norm);
}

/* Las filas [y0, y1) del trabajo. Los píxeles enteros dentro del rectángulo del relleno, [ax0, ax1) x [ay0, ay1), se
 * calculan por bloques, salvo que ya estén pintados (hechos: con el periodo de B2); la huella de los demás es su
 * cuadrado recortado al rectángulo. */
static void bp_pa_pintar(const bp_pat_job *j, int ax0, int ax1, int ay0, int ay1, bool hechos) {
    const bool fast_norm = j->bm == BP_BM_NORMAL && !j->surf->premul;
    const bp_pa_vista raiz = bp_pa_vista_raiz(j->pa);
    float colores[BP_PA_BLOQUE * BP_PA_TRAMO * 4];
    for (int y = ay0; y < ay1 && !hechos; y += BP_PA_BLOQUE) {
        const int y1 = y + BP_PA_BLOQUE < ay1 ? y + BP_PA_BLOQUE : ay1;
        for (int x = ax0; x < ax1; x += BP_PA_TRAMO) {
            const int x1 = x + BP_PA_TRAMO < ax1 ? x + BP_PA_TRAMO : ax1;
            bp_pa_zona z = {x, y, x1, y1, j->clip_mask, j->surf->w, colores, BP_PA_TRAMO, 0};
            bp_pa_colores(j->pa, &z);
            for (int py = y; py < y1; py++) {
                const float *c = colores + (py - y) * BP_PA_TRAMO * 4;
                for (int px = x; px < x1; px++, c += 4) bp_pa_escribir(j, px, py, c, fast_norm);
            }
        }
    }
    int fallos = 0;
    for (int py = j->y0; py < j->y1; py++) {
        const bool dentro = py >= ay0 && py < ay1;
        for (int px = j->ix0; px < j->ix1; px++) {
            if (dentro && px >= ax0 && px < ax1) {
                px = ax1 - 1;
                continue;
            }
            if (j->clip_mask && j->clip_mask[py * j->surf->w + px] == 0) continue;
            const double X0 = fmax((double)px, j->rx0), X1 = fmin((double)px + 1.0, j->rx1);
            const double Y0 = fmax((double)py, j->ry0), Y1 = fmin((double)py + 1.0, j->ry1);
            if (!(X1 > X0 && Y1 > Y0)) continue;
            float c[4];
            bp_pa_media(j->pa, &raiz, X0, Y0, X1, Y1, &fallos, c);
            bp_pa_escribir(j, px, py, c, fast_norm);
        }
    }
}
