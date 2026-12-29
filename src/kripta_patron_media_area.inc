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
 * media del hijo: su error es a lo sumo BP_PA_PIEZA por el rango de color del hijo, menos de un nivel de 8 bits. Los
 * topes (profundidad, vértices de una pieza y trabajo por píxel: celdas, cortes y hojas) hacen lo mismo con lo que
 * quede, con la media de la celda o del subárbol de cortes en el que esté la pieza, así que el coste por píxel y la
 * pila están acotados.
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
 * cumplen, o si salen demasiadas piezas, el patrón va por el camino de muestras de K0. También un relleno con piezas al
 * que la media por área le saldría bastante más cara (kripta_patron_coste.inc). */

#define BP_PA_CELDA (1.0 / 8.0) /* lado de celda (px) por debajo del cual vale su media */
#define BP_PA_PROF 8            /* niveles de patrón por píxel */
#define BP_PA_VERT 24           /* vértices de una pieza, si todo son rectángulos */
#define BP_PA_MAXV 60           /* si no */
#define BP_PA_TRABAJO 256       /* celdas, cortes y hojas por píxel, si todo son rectángulos */
#define BP_PA_TRABAJO_PZ 1024   /* si no */
#define BP_PA_MAX_OPS 200       /* figuras de una celda */
#define BP_PA_MAX_REJILLA 4096  /* rectángulos elementales de la partición */
#define BP_PA_PILA 40           /* tope de bp_pa_acum.pila: los polígonos de las celdas con piezas ocupan más */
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
/* Lo que cuesta cada cosa en un píxel, en instrucciones más o menos (kripta_patron_coste.inc) */
#define BP_PA_COSTE_LISO 70     /* cae entero donde se ve una sola cosa */
#define BP_PA_COSTE_PIXEL 690   /* no */
#define BP_PA_COSTE_MIXTA 2200  /* una hoja mixta */
#define BP_PA_COSTE_TABLA 1030  /* la integral por los lados de una celda con más de un rectángulo */
#define BP_PA_COSTE_CELDA 100   /* una celda, en la suma por celdas */
#define BP_PA_COSTE_PIEZA 185   /* una pieza que podría tocar la huella */
#define BP_PA_COSTE_RECORTE 365 /* y que hay que recortar */
#define BP_PA_COSTE_CUNA 1080   /* o que se recorta por unos pocos de sus lados */
#define BP_PA_PIEZA (1.0 / 256.0) /* pieza (px²) por debajo de la cual un patrón hijo vale su media */
#define BP_PA_PIEZA_COSTE (1.0 / 16.0) /* lo mismo, mientras se elige el plan (bp_pa_elegir) */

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
    float lx, ly;       /* hoja en la que se ve un hijo vario: sus lados; si no, 0 */
};

/* La rejilla de una celda: sus cortes (ex + 1 y ey + 1) y, en cada rectángulo elemental, la hoja del árbol de cortes
 * en la que está. */
struct bp_pa_rejilla {
    const double *xs, *ys;
    const short *hoja;
    int ex, ey;
};

/* Los polígonos: bp_pr_pol y sus funciones, si todo son rectángulos; bp_pa_pol y las suyas, si no. */
#define BP_PA_N(x) bp_pr_##x
#define BP_PA_N_VERT BP_PA_VERT
#include "kripta_patron_poligono.inc"
#undef BP_PA_N
#undef BP_PA_N_VERT
#define BP_PA_N(x) bp_pa_##x
#define BP_PA_N_VERT BP_PA_MAXV
#include "kripta_patron_poligono.inc"
#undef BP_PA_N
#undef BP_PA_N_VERT

/* Lo que no son rectángulos. */
#include "kripta_patron_piezas.inc"

/* Los hijos de una celda, integrados donde se ven (kripta_patron_vista.inc). suma: de cada figura, la integral de lo que se
 * ve de su hijo y el área en la que se ve. */
typedef struct bp_pv_obra {
    const bp_pat_node *node;
    double (*suma)[5];
    int queda;
} bp_pv_obra;
static void bp_pv_hoja(bp_pv_obra *V, int d, double x0, double y0, double x1, double y1, float c[4]);
static void bp_pv_mixtas(bp_pv_obra *V, bp_pz_mixta *m, int nm, bp_pz_pieza *p, const double *v, const int *fondos,
                         const int (*de)[2]);
static int bp_pv_queda(const bp_pat_node *node);
static void bp_pv_acabar(bp_pv_obra *V);

typedef struct bp_pa_arbol {
    const double *xs, *ys;
    const short *dueno; /* figura que se ve en cada rectángulo elemental, o -1 */
    int ex;
    const bp_pat_node *node;
    struct bp_pa_kd *kd;
    short *hoja;        /* por rectángulo elemental, su hoja */
    int n;
    const bp_pz_mixta *mixtas; /* dueno, desde node->n_ops, es una de estas */
    bp_pv_obra *vistas; /* si algún hijo no se ve igual en todas partes; si no, NULL */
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
    for (int j = j0; j < j1 && (uno || !A->vistas); j++) {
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
            if (nd->hijo->vario) {
                float c[4];
                bp_pv_hoja(A->vistas, d0, A->xs[i0], A->ys[j0], A->xs[i1], A->ys[j1], c);
                memcpy(nd->pm, c, sizeof(nd->pm));
                nd->a = c[3];
                nd->lx = (float)(A->xs[i1] - A->xs[i0]);
                nd->ly = (float)(A->ys[j1] - A->ys[j0]);
            }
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
    if (A->vistas) { /* la suma de sus mitades */
        const double *cs = mejor_eje ? A->ys : A->xs;
        const int c0 = mejor_eje ? j0 : i0, c1 = mejor_eje ? j1 : i1;
        const double f = (cs[mejor] - cs[c0]) / (cs[c1] - cs[c0]);
        const struct bp_pa_kd *b = &A->kd[bajo], *a = &A->kd[alto];
        for (int c = 0; c < 3; c++) A->kd[k].pm[c] = (float)(f * b->pm[c] + (1.0 - f) * a->pm[c]);
        A->kd[k].a = (float)(f * b->a + (1.0 - f) * a->a);
    }
    A->kd[k].bajo = bajo;
    A->kd[k].alto = alto;
    A->kd[k].nodos = 1 + A->kd[bajo].nodos + A->kd[alto].nodos;
    return k;
}

/* dueno de una celda con polígonos: lo que se ve en cada rectángulo elemental o, si son varias cosas, node->n_ops más el
 * índice de la mixta que añade a L. */
static bool bp_pa_mezclas(bp_pz_obra *B, bp_pz_lista *L, const double *xs, int ex, const double *ys, int ey, bool rectos,
                          short *dueno) {
    double (*lados)[4];
    int *de;
    bp_pz_lazos Z = {0};
    const int n = bp_pz_lados(B->node, B->fino, &lados, &de);
    bp_pz_rejilla g = {.xs = xs, .ys = ys, .ex = ex, .ey = ey, .dueno = dueno, .de = de, .n = n, .lazos = &Z};
    g.lados = (const double (*)[4])lados;
    bool bien = n >= 0 && (double)n * ex * ey <= 8.0 * BP_PZ_TRABAJO;
    if (bien) {
        bp_pz_lazos_hacer(B->node, B->fino, rectos, g.lados, de, n, &Z);
        B->primero = Z.primero;
        B->quitado = (bool *)malloc((size_t)(2 * Z.n + 1) * sizeof(bool));
        g.aqui = B->quitado ? B->quitado + Z.n : NULL;
        g.suyos = (double (*)[4])malloc((size_t)(n + 1) * sizeof(*g.suyos));
        L->mixtas = (bp_pz_mixta *)malloc((size_t)(2 * ex * ey) * sizeof(*L->mixtas));
        L->piezas = (bp_pz_pieza *)malloc(BP_PZ_MAX * sizeof(*L->piezas));
        L->v = (double *)malloc((size_t)4 * BP_PZ_MAX * (BP_PZ_VERT + 1) * sizeof(*L->v));
        L->fondos = (int *)malloc((size_t)(2 * ex * ey) * sizeof(*L->fondos));
        L->de = (int (*)[2])malloc(BP_PZ_MAX * sizeof(*L->de));
        bien = B->quitado && g.suyos && L->mixtas && L->piezas && L->v && L->fondos && L->de && bp_pz_celda_mirar(B, L, &g);
        free(B->quitado);
        B->quitado = NULL;
    }
    bp_pz_lazos_soltar(&Z);
    free(lados);
    free(de);
    free(g.suyos);
    return bien;
}

/* Árbol de cortes de la celda [bx0, bx0 + XStep] x [by0, by0 + YStep], con lo que se ve en cada hoja, y la media
 * de la celda. Deja node->pa_ok a false si el nodo no cumple las condiciones de la cabecera o no hay memoria. */
static void bp_pa_preparar(bp_pat_node *node, bp_arena *arena) {
    node->pa_ok = false;
    node->pa_arena = arena;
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
    const bp_pz_molde *M = node->all_rects ? NULL : bp_pz_molde_de(node);
    struct bp_pz_celda *z = NULL;
    bp_pv_obra V = {node, NULL, 0};
    if (!xs || !ys) goto fin;
    if (node->hijos_varios) {
        V.queda = bp_pv_queda(node);
        V.suma = (double (*)[5])calloc((size_t)n, sizeof(*V.suma));
        if (!V.suma) goto fin;
    }
    if (M) {
        const struct bp_pa_rejilla *o = M->node->pa_rejilla;
        nx = o->ex + 1;
        ny = o->ey + 1;
        memcpy(xs, o->xs, (size_t)nx * sizeof(double));
        memcpy(ys, o->ys, (size_t)ny * sizeof(double));
        z = bp_pz_molde_usar(M, node, arena);
        if (!z) goto fin;
        goto cortada;
    }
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
cortada:;
    const int ex = nx - 1, ey = ny - 1;
    dueno = (short *)malloc((size_t)ex * (size_t)ey * sizeof(short));
    if (!dueno) goto fin;
    if (M) memcpy(dueno, M->dueno, (size_t)(ex * ey) * sizeof(short));
    else if (!node->all_rects && !bp_pa_mezclas(&B, &L, xs, ex, ys, ey, mas == 0, dueno)) goto fin;

    if (V.suma && z) {
        bp_pv_mixtas(&V, (bp_pz_mixta *)z->mixtas, z->n_mixtas, (bp_pz_pieza *)z->piezas, z->v, M->fondos, M->de);
        bp_pz_celda_sumar(z);
    } else if (V.suma && L.n_mixtas > 0) {
        bp_pv_mixtas(&V, L.mixtas, L.n_mixtas, L.piezas, L.v, L.fondos, (const int (*)[2])L.de);
    }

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
                if (arriba >= 0 && op->child && op->child == node->ops[arriba].child) continue; /* pinta lo mismo */
                if (arriba >= 0) goto fin; /* algo bajo un hijo con transparencia */
                arriba = i;
                if (op->kind == BP_PAT_OP_RECT_FILL || op->child->pa_media[3] >= 1.0f) break;
            }
            dueno[jy * ex + ix] = (short)arriba;
        }
    }

    kd = (struct bp_pa_kd *)malloc((size_t)(2 * ex * ey) * sizeof(struct bp_pa_kd));
    short *hoja = (short *)bp_arena_alloc(arena, (size_t)(ex * ey) * sizeof(short));
    bp_pa_arbol A = {xs, ys, dueno, ex, node, kd, hoja, 0, z ? z->mixtas : L.mixtas, V.suma ? &V : NULL};
    if (!kd || !hoja || bp_pa_kd_hacer(&A, 0, ex, 0, ey, 0) != 0) goto fin;
    struct bp_pa_rejilla *g = (struct bp_pa_rejilla *)bp_arena_alloc(arena, sizeof(*g));
    double *cortes = (double *)bp_arena_alloc(arena, (size_t)(nx + ny) * sizeof(double));
    struct bp_pa_kd *arbol = (struct bp_pa_kd *)bp_arena_alloc(arena, (size_t)A.n * sizeof(*arbol));
    if (!g || !cortes || !arbol) goto fin;
    if (L.n_mixtas > 0 && !(z = bp_pz_celda_hacer(&L, arena))) goto fin;
    if (z) {
        node->pa_piezas = z;
        z->lisa = ex == 1 && ey == 1;
        for (int k = 0; k < 4 && z->lisa; k++) {
            z->fondo[k] = k < 3 ? z->mixtas[0].pm[k] : z->mixtas[0].a;
            z->entera[k] = node->xstep * node->ystep * z->fondo[k] + z->suma[k];
        }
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
    bp_pz_molde_guardar(node, &L, dueno, ex * ey, arena);
    if (V.suma) bp_pv_acabar(&V);
    V.suma = NULL;
fin:
    free(V.suma);
    free(xs);
    free(ys);
    free(dueno);
    free(kd);
    bp_pz_lista_soltar(&L);
    free(B.t);
}

/* La media de la celda, para el camino de muestras (bp_pat_compute_mean sin muestras). */
static void bp_pa_dar_media(bp_pat_node *node) {
    const float a = bp_clampf(node->pa_media[3], 0.0f, 1.0f);
    node->mean_a = a;
    for (int k = 0; k < 3 && a > 1e-6f; k++) node->mean_rgb[k] = bp_clampf(node->pa_media[k] / a, 0.0f, 1.0f);
    node->has_transparency = a < 0.9999f;
}

/* La misma celda con menos vértices. */
#include "kripta_patron_ligero.inc"

/* Un nodo visto desde el dispositivo por un camino de hojas desde el patrón del relleno. */
typedef struct bp_pa_est {
    const bp_pat_node *p;
    double D[4];     /* lleva vectores del espacio de p al dispositivo (columnas: imagen de (1, 0) y de (0, 1)) */
    double jac;      /* |det D| */
    int prof;        /* niveles por encima */
    double corta;    /* lado (px) de celda, al cuadrado, por debajo del cual un hijo vale su media: el del plan */
    double pieza;    /* pieza (px²) por debajo de la cual un hijo vale su media: el del plan */
    bool menuda;     /* los dos lados de la celda miden menos que corta (el patrón del relleno, que BP_PA_CELDA) */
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
    bool piezas;       /* alguna celda no es solo de rectángulos */
    size_t bytes;      /* lo que ocupa, con las tablas */
    double error;      /* lo más (px²) que se separan los redondeos de la ruta rápida y del árbol, o -1: solo el árbol */
    bp_pa_est est[];
} bp_pa_plan;

typedef struct bp_pa_acum {
    double s[4];   /* integral del color premultiplicado y de la cobertura, en px² */
    int trabajo;   /* celdas, cortes y hojas visitados */
    int coste;     /* con piezas: lo que se ha hecho, en instrucciones más o menos (kripta_patron_coste.inc) */
    int pila;      /* con piezas: llamadas de bp_pa_kd a sí misma sin terminar, entre todos los niveles */
    bool rapido;   /* se pueden usar las tablas */
    bool dudoso;   /* rapido: se ha llegado a un tope, o cerca de bp_pa_est.pieza, y lo sumado no vale */
} bp_pa_acum;

static inline void bp_pa_sumar(bp_pa_acum *ac, const float *pm, float a, double w) {
    ac->s[0] += w * pm[0];
    ac->s[1] += w * pm[1];
    ac->s[2] += w * pm[2];
    ac->s[3] += w * a;
}

/* e, con D ya puesta, para el nodo p; lejos es el del nodo del que se viene, y (u, v), su origen en el espacio de p. */
static void bp_pa_est_iniciar(bp_pa_est *e, const bp_pat_node *p, int prof, double lejos, double u, double v) {
    const double t2 = prof > 0 ? e->corta : BP_PA_CELDA * BP_PA_CELDA;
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
    h->corta = e->corta;
    h->pieza = e->pieza;
    bp_pa_est_iniciar(h, ch, e->prof + 1, e->lejos, ch->inv_matrix.e, ch->inv_matrix.f);
}

static void bp_pa_nodo(const bp_pa_est *e, const bp_pa_pol *q, bp_pa_acum *ac);

/* El color (con su cobertura en *a) de la hoja nd de e->p cuando no se baja a su hijo. Si la hoja cabe en un píxel, la media
 * de lo que se ve en ella; en una mayor, cada píxel ve celdas enteras del hijo, y no las que cortan sus orillas: la suya. */
static inline const float *bp_pa_color_hoja(const bp_pa_est *e, const struct bp_pa_kd *nd, float *a) {
    const double *D = e->D, lx = nd->lx, ly = nd->ly;
    if (lx > 0.0 && lx * lx * (D[0] * D[0] + D[2] * D[2]) > 1.0 && ly * ly * (D[1] * D[1] + D[3] * D[3]) > 1.0) {
        *a = nd->hijo->pa_media[3];
        return nd->hijo->pa_media;
    }
    *a = nd->a;
    return nd->pm;
}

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
    if (!h->menuda && fabs(w - e->pieza) <= BP_PA_ERROR_MAX) ac->dudoso = true;
    if (h->menuda || w <= e->pieza) {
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

/* La pieza q en la hoja mixta nd: en su parte de cada pieza de la hoja, lo que se ve en ella menos lo que se ve justo
 * fuera, y el fondo en toda q. */
static void bp_pa_mixta(const bp_pa_est *e, const struct bp_pa_kd *nd, const bp_pa_pol *q, bp_pa_acum *ac) {
    const struct bp_pz_celda *z = e->p->pa_piezas;
    const bp_pz_mixta *m = &z->mixtas[nd->mixta - 1];
    const double signo = bp_pa_area(q), area = fabs(signo);
    if (!(area > 0.0)) return;
    double c[4], fondo = area; /* donde se ve el fondo */
    bool debajo = true;        /* el fondo cuenta en toda q */
    bp_pa_caja(q, c);
    bp_pz_corte C;
    C.n = 0;
    /* lo que se quita, y lo mismo con lo del fondo, que puede no hacer falta: [0], lo que se suma; [1], lo que se quita */
    const bp_pa_acum cero = {.rapido = ac->rapido};
    bp_pa_acum menos = cero, del_fondo[2] = {cero, cero};
    ac->trabajo += bp_pz_peso(m);
    uint64_t bits[BP_PZ_MAX / 64];
    bp_pz_cerca(z, m, c, bits);
    ac->coste += BP_PA_COSTE_MIXTA;
    for (int i = bp_pz_siguiente(bits, m->palabras); i >= 0; i = bp_pz_siguiente(bits, m->palabras)) {
        const bp_pz_pieza *p = &z->piezas[m->p0 + i];
        if (p->caja[0] >= c[2] || p->caja[2] <= c[0] || p->caja[1] >= c[3] || p->caja[3] <= c[1]) continue;
        bp_pa_pol buf[2];
        const bp_pa_pol *t = NULL;
        const bool hijos = p->hijo || p->hijo_fuera;
        const double w = bp_pz_comun(q, signo, &C, NULL, 0, z, p, 0.0, 0.0, buf, hijos ? &t : NULL, &ac->coste);
        if (w < 0.0) {
            ac->dudoso = true;
            continue;
        }
        if (!(w > 0.0)) continue;
        if (w >= area * (1.0 - 1e-12)) { /* q entera: lo de fuera, las que la tienen dentro y el fondo no se ven */
            if (p->fondo == 1) break;
            fondo -= area;
            debajo = false;
            bp_pa_vista_en(e, p->hijo, p->rama, p->pm, p->a, q, area, ac);
            break;
        }
        fondo += p->fondo * w;
        if (p->fondo != 1 || m->hijo) {
            bp_pa_acum *a = p->fondo == 1 ? &del_fondo[0] : ac;
            a->trabajo = ac->trabajo;
            a->pila = ac->pila;
            a->coste = ac->coste;
            bp_pa_vista_en(e, p->hijo, p->rama, p->pm, p->a, t, w, a);
            ac->trabajo = a->trabajo;
            ac->coste = a->coste;
        }
        if (p->fondo != -1 || m->hijo) {
            bp_pa_acum *a = p->fondo == -1 ? &del_fondo[1] : &menos;
            a->trabajo = ac->trabajo;
            a->pila = ac->pila;
            a->coste = ac->coste;
            bp_pa_vista_en(e, p->hijo_fuera, p->rama_fuera, p->pm_fuera, p->a_fuera, t, w, a);
            ac->trabajo = a->trabajo;
            ac->coste = a->coste;
        }
    }
    for (int k = 0; k < 4; k++) ac->s[k] -= menos.s[k];
    ac->dudoso = ac->dudoso || menos.dudoso;
    if (fondo * e->jac <= e->pieza || !m->hijo) { /* poco: su media, como en una pieza suelta */
        if (m->hijo && fabs(fondo * e->jac - e->pieza) <= BP_PA_ERROR_MAX) ac->dudoso = true;
        bp_pa_sumar(ac, m->pm, m->a, fondo * e->jac);
        return;
    }
    if (debajo) bp_pa_vista_en(e, m->hijo, m->rama, m->pm, m->a, q, area, ac);
    for (int k = 0; k < 4; k++) ac->s[k] += del_fondo[0].s[k] - del_fondo[1].s[k];
    ac->dudoso = ac->dudoso || del_fondo[0].dudoso || del_fondo[1].dudoso;
}

static bp_pl_tabla *bp_pa_tabla(const bp_pa_est *e) {
    const bp_pat_node *p = e->p;
    const struct bp_pa_rejilla *g = p->pa_rejilla;
    const double paso[2] = {p->xstep, p->ystep};
    float (*color)[4] = (float (*)[4])malloc((size_t)(g->ex * g->ey) * sizeof(*color));
    if (!color) return NULL;
    for (int i = 0; i < g->ex * g->ey; i++) {
        const struct bp_pa_kd *nd = &p->pa[g->hoja[i]];
        const bp_pz_mixta *m = nd->mixta ? &p->pa_piezas->mixtas[nd->mixta - 1] : NULL; /* sin sus piezas */
        float a = 0.0f;
        const float *pm = m ? m->pm : bp_pa_color_hoja(e, nd, &a);
        memcpy(color[i], pm, sizeof(nd->pm));
        color[i][3] = m ? m->a : a;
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

/* Los píxeles de un relleno entero, [x0, x1) x [y0, y1), y el ancho más el alto de su lienzo. Si se pinta una ventana, los de la página,
 * aunque caigan fuera de ella: el plan se elige con ellos, y así el trozo de la ventana sale como en la página. */
typedef struct bp_pa_todo {
    int x0, y0, x1, y1;
    size_t npx;
    double lienzo;
} bp_pa_todo;

/* El plan del relleno de j, de los píxeles T, o NULL si su patrón no va por la media por área, sus ejes no se pueden
 * invertir o no hay memoria. Los nodos se recorren por niveles, hasta BP_PA_MAX_EST; si no caben todos, sin ruta
 * rápida. */
static bp_pa_plan *bp_pa_planear(const bp_pat_job *j, const bp_pa_todo *T, double celda) {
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
    est[0].corta = celda * celda;
    est[0].pieza = BP_PA_PIEZA_COSTE;
    bp_pa_est_iniciar(&est[0], j->cur_pat, 0, T->lienzo, j->wx, j->wy);
    int n = 1;
    plan->piezas = false;
    double lejos = 0.0;
    size_t en_tablas = 0;
    for (int i = 0; i < n; i++) {
        bp_pa_est *e = &est[i];
        const bool hondo = e->prof >= BP_PA_PROF;
        /* Si al agotar la pila aún se ve el dibujo, la media de la celda lo borraría, y las muestras bajan con su propia pila.
         * Pero si a ellas les cuesta demasiado, no hay otro camino mejor: cada nivel leería otra vez todos los de debajo. */
        if (!e->menuda && hondo && bp_pat_ligera(j->cur_pat)) {
            plan->n = n;
            bp_pa_plan_liberar(plan);
            return NULL;
        }
        if (!e->menuda && !hondo) {
            e->p = bp_pa_a_escala(bp_pat_afinar(e->p, fmax(hypot(e->D[0], e->D[2]), hypot(e->D[1], e->D[3]))), e->jac);
        }
        const bp_pat_node *p = e->p;
        lejos = fmax(lejos, e->lejos);
        plan->piezas = plan->piezas || p->pa_piezas;
        if (e->menuda || hondo) continue;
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
            /* la de una celda con hijos varios depende de la escala (bp_pa_color_hoja) */
            if (est[k].p == p && (!p->hijos_varios || memcmp(est[k].D, e->D, sizeof(e->D)) == 0)) e->tabla = est[k].tabla;
        }
        /* Las tablas, si entre todas no tienen más rectángulos que píxeles el relleno: con menos no salen a cuenta. */
        const size_t rejilla = (size_t)(p->pa_rejilla->ex * p->pa_rejilla->ey);
        if (e->tabla || en_tablas + rejilla > T->npx || en_tablas + rejilla > BP_PA_MAX_TABLAS) continue;
        e->tabla = bp_pa_tabla(e);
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

/* Hasta dónde se ha bajado con un bloque de píxeles que cae entero en una hoja de cada nivel: el nodo, en su árbol de
 * cortes el nodo k (con el marco en la celda del origen) o, si k < 0, toda su red. */
typedef struct bp_pa_vista {
    const bp_pa_est *e;
    int k;
    int trabajo;       /* de cada píxel hasta aquí */
    bp_pa_marco m;
} bp_pa_vista;

/* Lo que cuesta un píxel va dos veces, para que el que solo tiene rectángulos no pague lo de las piezas. */
#define BP_PA_N(x) bp_pr_##x
#define BP_PA_N_VERT BP_PA_VERT
#define BP_PA_N_TOPE BP_PA_TRABAJO
#define BP_PA_N_PIEZAS false
#define BP_PA_N_MIXTA(e, nd, q, ac) ((void)0)
#define BP_PA_N_INTEGRAL(p, q, area, c, ox, oy, out, coste) ((void)(c), true)
#include "kripta_patron_bajada.inc"
#undef BP_PA_N
#undef BP_PA_N_VERT
#undef BP_PA_N_TOPE
#undef BP_PA_N_PIEZAS
#undef BP_PA_N_MIXTA
#undef BP_PA_N_INTEGRAL
#define BP_PA_N(x) bp_pa_##x
#define BP_PA_N_VERT BP_PA_MAXV
#define BP_PA_N_TOPE BP_PA_TRABAJO_PZ
#define BP_PA_N_PIEZAS true
#define BP_PA_N_MIXTA bp_pa_mixta
#define BP_PA_N_INTEGRAL bp_pz_integral
#include "kripta_patron_bajada.inc"
#undef BP_PA_N
#undef BP_PA_N_VERT
#undef BP_PA_N_TOPE
#undef BP_PA_N_PIEZAS
#undef BP_PA_N_MIXTA
#undef BP_PA_N_INTEGRAL

#include "kripta_patron_vista.inc"

/* v, que cae entera en el hijo de la rama dada de su nodo, en el espacio del hijo. */
static inline void bp_pa_vista_al_hijo(bp_pa_vista *v, const bp_pat_node *hijo, int rama) {
    bp_pa_marco *m = &v->m;
    const bp_mat im = hijo->inv_matrix;
    *m = (bp_pa_marco){m->cx, m->cy, im.a * m->u + im.c * m->v + im.e, im.b * m->u + im.d * m->v + im.f,
                       im.a * m->ux + im.c * m->uy, im.b * m->ux + im.d * m->uy,
                       im.a * m->vx + im.c * m->vy, im.b * m->vx + im.d * m->vy};
    v->e += v->e->hijos + rama;
    v->k = -1;
    v->trabajo++;
}

/* v, de caja c, en la hoja mixta i de su nodo: 1 si vale lo mismo en todas partes (en liso, su color premultiplicado y su
 * cobertura), 0 si cae entera en un hijo, al que baja, o -1 si no cae entera en una pieza o en el fondo. */
static __attribute__((noinline)) int bp_pa_vista_mixta(bp_pa_vista *v, int i, const double c[4], double liso[4]) {
    const bp_pa_est *e = v->e;
    const struct bp_pz_celda *z = e->p->pa_piezas;
    const bp_pz_mixta *x = &z->mixtas[i];
    const bp_pat_node *hijo = x->hijo;
    const float *pm = x->pm, *a = &x->a;
    int rama = x->rama;
    uint64_t bits[BP_PZ_MAX / 64];
    bp_pz_cerca(z, x, c, bits);
    for (int k = bp_pz_siguiente(bits, x->palabras); k >= 0; k = bp_pz_siguiente(bits, x->palabras)) {
        const bp_pz_pieza *p = &z->piezas[x->p0 + k];
        const int donde = bp_pz_caja_en(z, p, 0.5 * (c[0] + c[2]), 0.5 * (c[1] + c[3]), 0.5 * (c[2] - c[0]), 0.5 * (c[3] - c[1]));
        if (donde == 0) continue;
        if (donde < 0) return -1;
        hijo = p->hijo; pm = p->pm; a = &p->a; rama = p->rama;
        break;
    }
    if (!hijo || !e->hijos || e[e->hijos + rama].menuda) {
        for (int k = 0; k < 3; k++) liso[k] = pm[k];
        liso[3] = *a;
        return 1;
    }
    bp_pa_vista_al_hijo(v, hijo, rama);
    v->trabajo += bp_pz_peso(x);
    return 0;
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
        if (nd->mixta) {
            const int donde = bp_pa_vista_mixta(v, nd->mixta - 1, c, liso);
            if (donde < 0) return false;
            if (donde > 0) return true;
            continue;
        }
        if (!nd->hijo || !e->hijos || e[e->hijos + nd->rama].menuda) {
            float a;
            const float *pm = bp_pa_color_hoja(e, nd, &a);
            for (int k = 0; k < 3; k++) liso[k] = pm[k];
            liso[3] = a;
            return true;
        }
        bp_pa_vista_al_hijo(v, nd->hijo, nd->rama);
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
        (pl->piezas ? bp_pa_media : bp_pr_media)(pl, &v, x0, y0, x1, y1, &z->fallos, out);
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

/* Si sale más caro que con muestras. */
#include "kripta_patron_coste.inc"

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
            (j->pa->piezas ? bp_pa_media : bp_pr_media)(j->pa, &raiz, X0, Y0, X1, Y1, &fallos, c);
            bp_pa_escribir(j, px, py, c, fast_norm);
        }
    }
}
