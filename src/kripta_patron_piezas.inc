/* SPDX-License-Identifier: AGPL-3.0-only */
/* Piezas de lados cualesquiera en las celdas de los patrones de mosaico (Kripta Studios, 2026-12-23). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/kripta_patron_media_area.inc lo incluye.
 *
 * La rejilla de una celda la hacen sus rectángulos. Un rectángulo elemental por cuyo interior pasa algún lado de un
 * polígono (o de una curva, ya aplanada) es mixto: tiene un fondo (lo que más ocupa) y, encima, piezas convexas disjuntas
 * en las que se ve otra cosa. Salen de partirlo por las rectas de esos lados hasta que no quede ninguno dentro
 * (partición binaria del plano): lo que se ve en cada trozo se mira en un punto, así que da igual que el path se corte a
 * sí mismo, tenga agujeros, qué regla de relleno use o qué lo tape, y dos trozos hermanos en los que se ve lo mismo se
 * quedan en uno. La integral en un polígono convexo q es la del fondo más, por cada pieza, lo que cambia en su parte
 * común con q, que también es convexa. */

#define BP_PZ_VERT 36          /* vértices de una pieza */
#define BP_PZ_MAX 512          /* piezas de una celda */
#define BP_PZ_LADOS 4096       /* lados de los polígonos de una celda */
#define BP_PZ_TRABAJO 400000   /* lados mirados al partir una celda */
#define BP_PZ_CORTES 48        /* cortes de la rejilla en un eje, con los de los polígonos de lados rectos */
#define BP_PZ_PROF 400         /* cortes seguidos */
#define BP_PZ_FINO 1e-10       /* en celdas: lo que mide menos no cuenta */
#define BP_PZ_CUALQUIERA (-3)  /* trozo sin área: en él se ve lo que en el de al lado */
#define BP_PZ_VARIOS (-2)      /* trozo en el que no se ve una sola cosa */
#define BP_PZ_NADA (-1)

/* Una pieza, en el espacio del patrón: sus vértices, en sentido positivo desde v0 (y tras ellos el primero otra vez), y
 * el círculo que la contiene, con su centro. */
typedef struct bp_pz_pieza {
    double caja[4];
    double cx, cy, r2;
    double area;
    double cambio[4];          /* lo que se ve en ella menos el fondo, premultiplicado */
    int v0, n;
    int rama;                  /* como en bp_pa_kd */
    const bp_pat_node *hijo;
    float pm[3], a;
} bp_pz_pieza;

/* Un vértice de una pieza, desde su centro. s: el doble del área que barre el contorno desde el primero hasta él. */
typedef struct bp_pz_vert {
    double x, y, s;
} bp_pz_vert;

/* Un rectángulo elemental mixto: su fondo y sus piezas, [p0, p0 + n). */
typedef struct bp_pz_mixta {
    int p0, n;
    int rama;
    const bp_pat_node *hijo;
    float pm[3], a;
    double media[4];
} bp_pz_mixta;

/* Las piezas de una celda. suma: la integral de lo que cambian todas. peso: lo que cuentan, a lo más, en el trabajo. */
struct bp_pz_celda {
    const bp_pz_mixta *mixtas;
    const bp_pz_pieza *piezas;
    const bp_pz_vert *v;
    int n_mixtas, n;
    int peso;
    double suma[4];
};

static inline int bp_pz_peso(const bp_pz_mixta *m) {
    return m->n / 8;
}

/* El primer vértice como origen evita restar dos productos del tamaño de
 * las coordenadas al cuadrado cuando se mide una pieza pequeña y lejana. */
static double bp_pa_area(const bp_pa_pol *q) {
    double s = 0.0;
    for (int i = 2; i < q->n; i++) {
        const double ax = q->x[i - 1] - q->x[0], ay = q->y[i - 1] - q->y[0];
        const double bx = q->x[i] - q->x[0], by = q->y[i] - q->y[0];
        s += ax * by - bx * ay;
    }
    return 0.5 * s;
}

/* ==================== Preparación ==================== */

typedef struct bp_pz_trozo {
    int dueno;
    bp_pa_pol q;
} bp_pz_trozo;

typedef struct bp_pz_obra {
    const bp_pat_node *node;
    double fino;               /* longitud que no cuenta */
    double limite[2];          /* hasta dónde deja ver la BBox */
    int trabajo;
    bool mal;                  /* tope, sin memoria o algo bajo un hijo con transparencia */
    bp_pz_trozo *t;
    int n, cap;
} bp_pz_obra;

/* La figura que se ve en (x, y): la de más arriba que lo contiene, o BP_PZ_NADA. mal: hay algo bajo un hijo con
 * transparencia. */
static int bp_pz_visto(const bp_pat_node *node, const double limite[2], double x, double y, bool *mal) {
    int arriba = BP_PZ_NADA;
    if (x > limite[0] || y > limite[1]) return arriba;
    for (int i = node->n_ops - 1; i >= 0; i--) {
        const bp_pat_op *op = &node->ops[i];
        if (!bp_pat_op_hits(op, x, y)) continue;
        if (arriba >= 0) {
            *mal = true;
            break;
        }
        arriba = i;
        if (!op->child || op->child->pa_media[3] >= 1.0f) break;
    }
    return arriba;
}

/* Parte q por la recta nx x + ny y = c, con (nx, ny) unitario: lo de menos va a lo y lo de más, a hi. Un vértice a menos
 * de fino de la recta está en ella. */
static void bp_pz_partir(const bp_pa_pol *q, double nx, double ny, double c, double fino, bp_pa_pol *lo, bp_pa_pol *hi) {
    double d[BP_PA_MAXV];
    int nl = 0, nh = 0;
    for (int i = 0; i < q->n; i++) {
        d[i] = nx * q->x[i] + ny * q->y[i] - c;
        if (fabs(d[i]) <= fino) d[i] = 0.0;
    }
    for (int i = 0, k = q->n - 1; i < q->n; k = i++) {
        if ((d[k] < 0.0 && d[i] > 0.0) || (d[k] > 0.0 && d[i] < 0.0)) {
            const double t = d[k] / (d[k] - d[i]);
            const double x = q->x[k] + t * (q->x[i] - q->x[k]), y = q->y[k] + t * (q->y[i] - q->y[k]);
            lo->x[nl] = hi->x[nh] = x;
            lo->y[nl++] = hi->y[nh++] = y;
        }
        if (d[i] <= 0.0) { lo->x[nl] = q->x[i]; lo->y[nl++] = q->y[i]; }
        if (d[i] >= 0.0) { hi->x[nh] = q->x[i]; hi->y[nh++] = q->y[i]; }
    }
    lo->n = nl;
    hi->n = nh;
}

static void bp_pz_guardar(bp_pz_obra *B, const bp_pa_pol *q, int dueno) {
    if (dueno == BP_PZ_VARIOS || dueno == BP_PZ_CUALQUIERA || B->mal) return;
    if (B->n >= B->cap) {
        const int cap = B->cap ? 2 * B->cap : 32;
        bp_pz_trozo *t = cap <= 8 * BP_PZ_MAX ? (bp_pz_trozo *)realloc(B->t, (size_t)cap * sizeof(*t)) : NULL;
        if (!t) {
            B->mal = true;
            return;
        }
        B->t = t;
        B->cap = cap;
    }
    B->t[B->n].dueno = dueno;
    B->t[B->n++].q = *q;
}

/* Un hueco entre los lados en el eje e: una coordenada que ninguno cruza, con lados a los dos lados. orden, de n sitios. */
static bool bp_pz_hueco(const double (*l)[4], int n, int e, double fino, int *orden, double *c) {
    for (int i = 0; i < n; i++) { /* por su principio; por inserción: son pocos y casi en orden */
        const double v = fmin(l[i][e], l[i][e + 2]);
        int k = i;
        for (; k > 0 && fmin(l[orden[k - 1]][e], l[orden[k - 1]][e + 2]) > v; k--) orden[k] = orden[k - 1];
        orden[k] = i;
    }
    double hasta = fmax(l[orden[0]][e], l[orden[0]][e + 2]);
    for (int i = 1; i < n; i++) {
        const double *s = l[orden[i]];
        const double desde = fmin(s[e], s[e + 2]);
        if (desde > hasta + 4.0 * fino) {
            *c = 0.5 * (desde + hasta);
            return true;
        }
        hasta = fmax(hasta, fmax(s[e], s[e + 2]));
    }
    return false;
}

/* De qué lado de la recta están los extremos del lado s: bit 0, alguno por debajo; bit 1, alguno por encima. */
static inline int bp_pz_lado_de(const double s[4], double nx, double ny, double c, double fino, double d[2]) {
    d[0] = nx * s[0] + ny * s[1] - c;
    d[1] = nx * s[2] + ny * s[3] - c;
    return ((d[0] < -fino || d[1] < -fino) ? 1 : 0) | ((d[0] > fino || d[1] > fino) ? 2 : 0);
}

/* Parte el trozo convexo q, por cuyo interior pasan los n lados l. Devuelve lo que se ve en él; si son varias cosas,
 * BP_PZ_VARIOS, y deja guardados sus trozos. */
static int bp_pz_repartir(bp_pz_obra *B, const bp_pa_pol *q, const double (*l)[4], int n, int prof) {
    if (B->mal) return BP_PZ_VARIOS;
    const double area = q->n >= 3 ? bp_pa_area(q) : 0.0;
    if (!(area > B->fino * B->fino)) return BP_PZ_CUALQUIERA;
    if (n == 0) {
        double x = 0.0, y = 0.0;
        for (int i = 0; i < q->n; i++) {
            x += q->x[i];
            y += q->y[i];
        }
        return bp_pz_visto(B->node, B->limite, x / q->n, y / q->n, &B->mal);
    }
    B->trabajo += n;
    if (n <= 256) B->trabajo += n * n / 16;
    /* en un bloque, para no llenar la pila: los dos trozos, los lados de cada uno y sitio para ordenarlos */
    bp_pa_pol *trozo = (bp_pa_pol *)malloc(2 * sizeof(*trozo) + (size_t)n * (2 * sizeof(double[4]) + sizeof(int)));
    double (*parte)[4] = (double (*)[4])(trozo + 2);
    if (!trozo || B->trabajo > BP_PZ_TRABAJO || prof > BP_PZ_PROF) {
        free(trozo);
        B->mal = true;
        return BP_PZ_VARIOS;
    }
    double nx = 0.0, ny = 0.0, c = 0.0, d[2];
    if (q->n > BP_PA_MAXV - 4) { /* demasiados vértices: por la mitad */
        double a[2] = {DBL_MAX, DBL_MAX}, b[2] = {-DBL_MAX, -DBL_MAX};
        for (int i = 0; i < q->n; i++) {
            a[0] = fmin(a[0], q->x[i]); b[0] = fmax(b[0], q->x[i]);
            a[1] = fmin(a[1], q->y[i]); b[1] = fmax(b[1], q->y[i]);
        }
        const int e = b[1] - a[1] > b[0] - a[0];
        nx = e ? 0.0 : 1.0;
        ny = e ? 1.0 : 0.0;
        c = 0.5 * (a[e] + b[e]);
    } else if (n > 1 && n <= 256 && bp_pz_hueco(l, n, 0, B->fino, (int *)(parte + 2 * n), &c)) {
        nx = 1.0;
    } else if (n > 1 && n <= 256 && bp_pz_hueco(l, n, 1, B->fino, (int *)(parte + 2 * n), &c)) {
        ny = 1.0;
    } else { /* de unos cuantos lados, el que menos corta a los demás */
        int menos = n + 1;
        const int pasos = n < 8 ? n : 8;
        for (int k = 0; k < pasos && menos > 0; k++) {
            const double *s = l[(size_t)k * (size_t)n / (size_t)pasos];
            const double dx = s[2] - s[0], dy = s[3] - s[1], inv = 1.0 / sqrt(dx * dx + dy * dy);
            const double mx = -dy * inv, my = dx * inv, mc = mx * s[0] + my * s[1];
            int cortes = 0;
            for (int i = 0; i < n && cortes < menos; i++) cortes += bp_pz_lado_de(l[i], mx, my, mc, B->fino, d) == 3;
            if (cortes >= menos) continue;
            menos = cortes;
            nx = mx;
            ny = my;
            c = mc;
        }
        B->trabajo += pasos * n;
    }
    double (*lo)[4] = parte, (*hi)[4] = parte + n;
    int nl = 0, nh = 0;
    for (int i = 0; i < n; i++) {
        const double *s = l[i];
        const int lado = bp_pz_lado_de(s, nx, ny, c, B->fino, d);
        if (lado == 1) memcpy(lo[nl++], s, sizeof(*lo));
        if (lado == 2) memcpy(hi[nh++], s, sizeof(*hi));
        if (lado != 3) continue;
        const double t = d[0] / (d[0] - d[1]);
        const double x = s[0] + t * (s[2] - s[0]), y = s[1] + t * (s[3] - s[1]);
        const double u[4] = {s[0], s[1], x, y}, v[4] = {x, y, s[2], s[3]};
        memcpy(lo[nl++], d[0] < 0.0 ? u : v, sizeof(*lo));
        memcpy(hi[nh++], d[0] < 0.0 ? v : u, sizeof(*hi));
    }
    bp_pz_partir(q, nx, ny, c, B->fino, &trozo[0], &trozo[1]);
    const int desde = B->n;
    const int a = bp_pz_repartir(B, &trozo[0], (const double (*)[4])lo, nl, prof + 1);
    const int b = bp_pz_repartir(B, &trozo[1], (const double (*)[4])hi, nh, prof + 1);
    int visto = BP_PZ_VARIOS;
    if (a == BP_PZ_CUALQUIERA && B->n == desde) visto = b;
    else if (b == BP_PZ_CUALQUIERA && B->n == desde) visto = a;
    else if (a == b) visto = a;
    if (visto == BP_PZ_VARIOS) {
        bp_pz_guardar(B, &trozo[0], a);
        bp_pz_guardar(B, &trozo[1], b);
    }
    free(trozo);
    return visto;
}

/* El trozo del lado s dentro del rectángulo r (x0, y0, x1, y1), en t; false si no pasa por su interior. */
static bool bp_pz_dentro(const double s[4], const double r[4], double fino, double t[4]) {
    double a = 0.0, b = 1.0;
    for (int e = 0; e < 2; e++) {
        const double d = s[e + 2] - s[e], lo = r[e] + fino, hi = r[e + 2] - fino;
        if (fabs(d) <= fino) {
            if (!(0.5 * (s[e] + s[e + 2]) > lo && 0.5 * (s[e] + s[e + 2]) < hi)) return false;
            continue;
        }
        const double u = (lo - s[e]) / d, v = (hi - s[e]) / d;
        a = fmax(a, fmin(u, v));
        b = fmin(b, fmax(u, v));
    }
    const double dx = s[2] - s[0], dy = s[3] - s[1];
    if (!(b > a) || !((b - a) * (b - a) * (dx * dx + dy * dy) > 16.0 * fino * fino)) return false;
    t[0] = s[0] + a * dx;
    t[1] = s[1] + a * dy;
    t[2] = s[0] + b * dx;
    t[3] = s[1] + b * dy;
    return true;
}

/* ¿Van todos los lados del subcamino en los ejes? Entonces sus vértices dan cortes para la rejilla y no hay que partir. */
static bool bp_pz_recto(const bp_pt *v, int n, double fino) {
    for (int i = 0, k = n - 1; i < n; k = i++) {
        if (!(fabs(v[i].x - v[k].x) <= fino || fabs(v[i].y - v[k].y) <= fino)) return false;
    }
    return true;
}

/* Los cortes que añaden a la rejilla los polígonos de lados rectos de la celda, en xs y ys si no son NULL. Devuelve
 * cuántos en cada eje, a lo más. */
static int bp_pz_cortes(const bp_pat_node *node, double fino, const double caja[4], double *xs, double *ys) {
    int n = 0;
    for (int i = 0; i < node->n_ops; i++) {
        const bp_pat_op *op = &node->ops[i];
        for (int s = 0; op->pts && s < op->n_subs; s++) {
            const bp_pat_subpath sub = op->subs[s];
            if (sub.count < 3 || !bp_pz_recto(op->pts + sub.start, sub.count, fino)) continue;
            for (int j = 0; j < sub.count && n < BP_PZ_LADOS; j++, n++) {
                if (!xs) continue;
                xs[n] = bp_clampd(op->pts[sub.start + j].x, caja[0], caja[2]);
                ys[n] = bp_clampd(op->pts[sub.start + j].y, caja[1], caja[3]);
            }
        }
    }
    return n;
}

/* Todos los lados de las figuras de la celda, en *l (de malloc); -1 si son demasiados, no hay memoria o alguno no es
 * finito. */
static int bp_pz_lados(const bp_pat_node *node, double fino, double (**l)[4]) {
    size_t n = 0;
    *l = NULL;
    for (int i = 0; i < node->n_ops; i++) {
        const bp_pat_op *op = &node->ops[i];
        if (!op->pts) n += 4;
        for (int s = 0; op->pts && s < op->n_subs; s++) n += op->subs[s].count >= 3 ? (size_t)op->subs[s].count : 0;
    }
    if (n > BP_PZ_LADOS) return -1;
    if (n == 0) return 0;
    double (*v)[4] = (double (*)[4])malloc(n * sizeof(*v));
    if (!v) return -1;
    int k = 0;
    for (int i = 0; i < node->n_ops; i++) {
        const bp_pat_op *op = &node->ops[i];
        if (!op->pts) {
            const double r[4][4] = {{op->x0, op->y0, op->x1, op->y0}, {op->x1, op->y0, op->x1, op->y1},
                                    {op->x1, op->y1, op->x0, op->y1}, {op->x0, op->y1, op->x0, op->y0}};
            memcpy(v[k], r, sizeof(r));
            k += 4;
        }
        for (int s = 0; op->pts && s < op->n_subs; s++) {
            const bp_pat_subpath sub = op->subs[s];
            for (int j = 0; j < sub.count && sub.count >= 3; j++) {
                const bp_pt a = op->pts[sub.start + j], b = op->pts[sub.start + (j + 1) % sub.count];
                if (!(isfinite(a.x) && isfinite(a.y) && isfinite(b.x) && isfinite(b.y))) {
                    free(v);
                    return -1;
                }
                if (fabs(a.x - b.x) <= fino && fabs(a.y - b.y) <= fino) continue;
                v[k][0] = a.x; v[k][1] = a.y; v[k][2] = b.x; v[k][3] = b.y;
                k++;
            }
        }
    }
    *l = v;
    return k;
}

/* Lo que se ve de la figura d (o nada): su color premultiplicado y su cobertura y, si es un patrón, el hijo y su rama. */
static void bp_pz_color(const bp_pat_node *node, int d, float pm[3], float *a, const bp_pat_node **hijo, int *rama) {
    pm[0] = pm[1] = pm[2] = *a = 0.0f;
    *hijo = NULL;
    *rama = 0;
    if (d < 0) return;
    const bp_pat_op *op = &node->ops[d];
    const float *c = op->child ? op->child->pa_media : op->rgb;
    memcpy(pm, c, 3 * sizeof(float));
    *a = op->child ? c[3] : 1.0f;
    if (!op->child) return;
    *hijo = op->child;
    while (node->pa_hijos[*rama] != op->child) ++*rama;
}

/* Las mixtas y las piezas de una celda mientras se hacen. */
typedef struct bp_pz_lista {
    bp_pz_mixta *mixtas;
    bp_pz_pieza *piezas;
    bp_pz_vert *v;
    int n_mixtas, n, nv;
} bp_pz_lista;

static bool bp_pz_pieza_nueva(bp_pz_lista *L, const bp_pz_mixta *m, const bp_pat_node *node, const bp_pa_pol *q, int dueno,
                              double fino, int prof) {
    if (q->n > BP_PZ_VERT && prof < 16) { /* por la mitad */
        double a[2] = {DBL_MAX, DBL_MAX}, b[2] = {-DBL_MAX, -DBL_MAX};
        for (int i = 0; i < q->n; i++) {
            a[0] = fmin(a[0], q->x[i]); b[0] = fmax(b[0], q->x[i]);
            a[1] = fmin(a[1], q->y[i]); b[1] = fmax(b[1], q->y[i]);
        }
        const int e = b[1] - a[1] > b[0] - a[0];
        bp_pa_pol lo, hi;
        bp_pz_partir(q, e ? 0.0 : 1.0, e ? 1.0 : 0.0, 0.5 * (a[e] + b[e]), fino, &lo, &hi);
        return bp_pz_pieza_nueva(L, m, node, &lo, dueno, fino, prof + 1) &&
               bp_pz_pieza_nueva(L, m, node, &hi, dueno, fino, prof + 1);
    }
    if (q->n > BP_PZ_VERT || L->n >= BP_PZ_MAX) return false;
    bp_pz_pieza *p = &L->piezas[L->n];
    memset(p, 0, sizeof(*p));
    p->v0 = L->nv;
    p->caja[0] = p->caja[1] = DBL_MAX;
    p->caja[2] = p->caja[3] = -DBL_MAX;
    bp_pa_pol limpio;
    limpio.n = 0;
    for (int i = 0; i < q->n; i++) {
        const int k = limpio.n - 1;
        if (k >= 0 && fabs(q->x[i] - limpio.x[k]) <= fino && fabs(q->y[i] - limpio.y[k]) <= fino) continue;
        limpio.x[k + 1] = q->x[i];
        limpio.y[k + 1] = q->y[i];
        limpio.n++;
    }
    if (limpio.n < 3) return true;
    p->n = limpio.n;
    for (int i = 0; i < p->n; i++) {
        p->caja[0] = fmin(p->caja[0], limpio.x[i]); p->caja[2] = fmax(p->caja[2], limpio.x[i]);
        p->caja[1] = fmin(p->caja[1], limpio.y[i]); p->caja[3] = fmax(p->caja[3], limpio.y[i]);
    }
    p->cx = 0.5 * (p->caja[0] + p->caja[2]);
    p->cy = 0.5 * (p->caja[1] + p->caja[3]);
    double s = 0.0;
    for (int i = 0; i <= p->n; i++) {
        const int k = i < p->n ? i : 0;
        const double dx = limpio.x[k] - p->cx, dy = limpio.y[k] - p->cy;
        if (i > 0) s += L->v[L->nv - 1].x * dy - dx * L->v[L->nv - 1].y;
        L->v[L->nv++] = (bp_pz_vert){dx, dy, s};
        p->r2 = fmax(p->r2, dx * dx + dy * dy);
    }
    p->area = 0.5 * s;
    bp_pz_color(node, dueno, p->pm, &p->a, &p->hijo, &p->rama);
    for (int k = 0; k < 3; k++) p->cambio[k] = (double)p->pm[k] - (double)m->pm[k];
    p->cambio[3] = (double)p->a - (double)m->a;
    L->n++;
    return true;
}

/* Lo que se ve en el rectángulo r, por cuyo interior pasan los n lados l: una figura, BP_PZ_NADA o, si son varias cosas,
 * node->n_ops más el índice de la mixta que añade a L. BP_PZ_VARIOS si no puede ser. */
static int bp_pz_rectangulo(bp_pz_obra *B, bp_pz_lista *L, const double r[4], const double (*l)[4], int n) {
    const bp_pat_node *node = B->node;
    const bp_pa_pol q = {4, {r[0], r[2], r[2], r[0]}, {r[1], r[1], r[3], r[3]}};
    B->n = 0;
    const int uno = bp_pz_repartir(B, &q, l, n, 0);
    if (B->mal) return BP_PZ_VARIOS;
    if (uno == BP_PZ_CUALQUIERA) return BP_PZ_NADA;
    if (uno != BP_PZ_VARIOS) return uno;
    /* El fondo: lo que más ocupa. */
    double *ocupa = (double *)calloc((size_t)node->n_ops + 1, sizeof(double));
    if (!ocupa) return BP_PZ_VARIOS;
    int fondo = BP_PZ_NADA;
    for (int i = 0; i < B->n; i++) ocupa[B->t[i].dueno + 1] += bp_pa_area(&B->t[i].q);
    for (int d = 0; d < node->n_ops; d++) {
        if (ocupa[d + 1] > ocupa[fondo + 1]) fondo = d;
    }
    free(ocupa);
    bp_pz_mixta *m = &L->mixtas[L->n_mixtas];
    memset(m, 0, sizeof(*m));
    m->p0 = L->n;
    bp_pz_color(node, fondo, m->pm, &m->a, &m->hijo, &m->rama);
    for (int i = 0; i < B->n; i++) {
        if (B->t[i].dueno == fondo) continue;
        if (!bp_pz_pieza_nueva(L, m, node, &B->t[i].q, B->t[i].dueno, B->fino, 0)) return BP_PZ_VARIOS;
    }
    m->n = L->n - m->p0;
    if (m->n == 0) return fondo;
    const double inv = 1.0 / ((r[2] - r[0]) * (r[3] - r[1]));
    for (int k = 0; k < 4; k++) {
        m->media[k] = k < 3 ? m->pm[k] : m->a;
        for (int i = m->p0; i < L->n; i++) m->media[k] += L->piezas[i].cambio[k] * L->piezas[i].area * inv;
    }
    return node->n_ops + L->n_mixtas++;
}

/* Lo mismo para cada rectángulo elemental de la rejilla. lados son los de la celda. */
typedef struct bp_pz_rejilla {
    const double *xs, *ys;
    int ex, ey;
    short *dueno;
    const double (*lados)[4];
    double (*suyos)[4];        /* sitio para los de un rectángulo */
    int n;
} bp_pz_rejilla;

/* Lo que se ve en los rectángulos elementales [i0, i1) x [j0, j1), juntos. */
static int bp_pz_mirar(bp_pz_obra *B, bp_pz_lista *L, const bp_pz_rejilla *g, int i0, int j0, int i1, int j1) {
    const double r[4] = {g->xs[i0], g->ys[j0], g->xs[i1], g->ys[j1]};
    int m = 0;
    if (r[0] + r[2] > 2.0 * B->limite[0] || r[1] + r[3] > 2.0 * B->limite[1]) return BP_PZ_NADA;
    for (int i = 0; i < g->n; i++) m += bp_pz_dentro(g->lados[i], r, B->fino, g->suyos[m]);
    return bp_pz_rectangulo(B, L, r, (const double (*)[4])g->suyos, m);
}

/* Los cortes de la rejilla atraviesan la celda entera y parten también las figuras por las que solo pasan. Si en los
 * rectángulos elementales [i0, i1) x [j0, j1), que ocupa una figura, salen menos piezas mirándolos juntos, una mixta por
 * todos ellos. hecho marca los que ya son de una así. */
static void bp_pz_juntar(bp_pz_obra *B, bp_pz_lista *L, const bp_pz_rejilla *g, int i0, int j0, int i1, int j1,
                         bool *hecho) {
    const int figuras = B->node->n_ops, ex = g->ex;
    int piezas = 0, mixtas = 0;
    for (int y = j0; y < j1; y++) {
        for (int x = i0; x < i1; x++) {
            const int d = g->dueno[y * ex + x];
            if (hecho[y * ex + x]) return;
            if (d < figuras) continue;
            piezas += L->mixtas[d - figuras].n;
            mixtas++;
        }
    }
    if (mixtas < 2 || L->n_mixtas >= 2 * ex * g->ey) return;
    if (g->xs[i1] > B->limite[0] + B->fino || g->ys[j1] > B->limite[1] + B->fino) return; /* la BBox no es un lado */
    const bp_pz_lista antes = *L;
    const int trabajo = B->trabajo, d = bp_pz_mirar(B, L, g, i0, j0, i1, j1);
    if (B->mal || d < figuras || L->mixtas[d - figuras].n >= piezas) { /* se queda como estaba */
        B->mal = false;
        B->trabajo = trabajo;
        *L = antes;
        return;
    }
    for (int y = j0; y < j1; y++) {
        for (int x = i0; x < i1; x++) {
            hecho[y * ex + x] = true;
            g->dueno[y * ex + x] = (short)d;
        }
    }
}

/* Los rectángulos elementales de un eje, [*a, *b), que toca [lo, hi]. */
static void bp_pz_tramo(const double *c, int n, double lo, double hi, double fino, int *a, int *b) {
    *a = 0;
    *b = n;
    while (*a < n - 1 && c[*a + 1] <= lo + fino) ++*a;
    while (*b > *a + 1 && c[*b - 1] >= hi - fino) --*b;
}

/* Quita de L las mixtas que ya no son de ningún rectángulo, y sus piezas. */
static bool bp_pz_compactar(bp_pz_lista *L, const bp_pz_rejilla *g, int figuras) {
    int *nueva = (int *)calloc((size_t)L->n_mixtas + 1, sizeof(int));
    if (!nueva) return false;
    for (int k = 0; k < g->ex * g->ey; k++) {
        if (g->dueno[k] >= figuras) nueva[g->dueno[k] - figuras] = 1;
    }
    int m = 0, n = 0;
    for (int i = 0; i < L->n_mixtas; i++) { /* van en orden, así que no se pisan */
        bp_pz_mixta x = L->mixtas[i];
        if (!nueva[i]) continue;
        memmove(&L->piezas[n], &L->piezas[x.p0], (size_t)x.n * sizeof(*L->piezas));
        x.p0 = n;
        n += x.n;
        nueva[i] = m;
        L->mixtas[m++] = x;
    }
    L->n_mixtas = m;
    L->n = n;
    for (int k = 0; k < g->ex * g->ey; k++) {
        if (g->dueno[k] >= figuras) g->dueno[k] = (short)(figuras + nueva[g->dueno[k] - figuras]);
    }
    free(nueva);
    return true;
}

/* Llena g->dueno y L. false si no puede ser. */
static bool bp_pz_celda_mirar(bp_pz_obra *B, bp_pz_lista *L, const bp_pz_rejilla *g) {
    const int total = g->ex * g->ey, figuras = B->node->n_ops;
    for (int k = 0; k < total; k++) {
        const int d = bp_pz_mirar(B, L, g, k % g->ex, k / g->ex, k % g->ex + 1, k / g->ex + 1);
        if (d == BP_PZ_VARIOS || B->mal) return false;
        g->dueno[k] = (short)d;
    }
    if (L->n_mixtas < 2) return true;
    bool *hecho = (bool *)calloc((size_t)total, sizeof(bool));
    for (int i = 0; hecho && i < figuras; i++) {
        const bp_pat_op *op = &B->node->ops[i];
        for (int s = 0; op->pts && s < op->n_subs; s++) {
            const bp_pt *v = op->pts + op->subs[s].start;
            const int n = op->subs[s].count;
            if (n < 3 || bp_pz_recto(v, n, B->fino)) continue;
            double a[2] = {v[0].x, v[0].y}, b[2] = {v[0].x, v[0].y};
            for (int k = 1; k < n; k++) {
                a[0] = fmin(a[0], v[k].x); b[0] = fmax(b[0], v[k].x);
                a[1] = fmin(a[1], v[k].y); b[1] = fmax(b[1], v[k].y);
            }
            int i0, i1, j0, j1;
            bp_pz_tramo(g->xs, g->ex, a[0], b[0], B->fino, &i0, &i1);
            bp_pz_tramo(g->ys, g->ey, a[1], b[1], B->fino, &j0, &j1);
            bp_pz_juntar(B, L, g, i0, j0, i1, j1, hecho);
        }
    }
    free(hecho);
    return bp_pz_compactar(L, g, figuras);
}

/* Pasa la lista a la memoria de la página. */
static struct bp_pz_celda *bp_pz_celda_hacer(const bp_pz_lista *L, bp_arena *arena) {
    struct bp_pz_celda *z = (struct bp_pz_celda *)bp_arena_alloc(arena, sizeof(*z));
    bp_pz_mixta *m = (bp_pz_mixta *)bp_arena_alloc(arena, (size_t)L->n_mixtas * sizeof(*m));
    bp_pz_pieza *p = (bp_pz_pieza *)bp_arena_alloc(arena, (size_t)L->n * sizeof(*p));
    bp_pz_vert *v = (bp_pz_vert *)bp_arena_alloc(arena, (size_t)L->nv * sizeof(*v));
    if (!z || !m || !p || !v) return NULL;
    memcpy(m, L->mixtas, (size_t)L->n_mixtas * sizeof(*m));
    memcpy(p, L->piezas, (size_t)L->n * sizeof(*p));
    memcpy(v, L->v, (size_t)L->nv * sizeof(*v));
    *z = (struct bp_pz_celda){m, p, v, L->n_mixtas, L->n, 0, {0.0, 0.0, 0.0, 0.0}};
    for (int i = 0; i < z->n_mixtas; i++) z->peso += bp_pz_peso(&m[i]);
    for (int i = 0; i < z->n; i++) {
        for (int k = 0; k < 4; k++) z->suma[k] += p[i].cambio[k] * p[i].area;
    }
    return z;
}

/* ==================== Lo común a un polígono y una pieza ==================== */

/* Un polígono convexo por sus lados: dentro es nx x + ny y >= c en todos. */
typedef struct bp_pz_corte {
    int n;
    bool reves; /* q va en sentido negativo */
    double nx[BP_PA_MAXV], ny[BP_PA_MAXV], c[BP_PA_MAXV], n2[BP_PA_MAXV];
} bp_pz_corte;

/* Los lados de q, de área (con signo) area. Los que no miden nada se saltan: no tienen dirección. */
static void bp_pz_corte_hacer(const bp_pa_pol *q, double area, bp_pz_corte *C) {
    const double s = area < 0.0 ? -1.0 : 1.0, nada = 1e-18 * fabs(area);
    C->n = 0;
    C->reves = area < 0.0;
    for (int i = 0, k = q->n - 1; i < q->n; k = i++) {
        const double dx = s * (q->x[i] - q->x[k]), dy = s * (q->y[i] - q->y[k]), n2 = dx * dx + dy * dy;
        if (!(n2 > nada)) continue;
        C->nx[C->n] = -dy;
        C->ny[C->n] = dx;
        C->c[C->n] = dx * q->y[k] - dy * q->x[k];
        C->n2[C->n++] = n2;
    }
}

/* Dónde está respecto a C el círculo de centro (x, y) y radio al cuadrado r2: -1, fuera; si no, cuántos lados de C lo
 * cruzan, en cruza. */
static inline int bp_pz_circulo(const bp_pz_corte *C, double x, double y, double r2, int cruza[BP_PA_MAXV]) {
    int n = 0;
    for (int k = 0; k < C->n; k++) {
        const double d = C->nx[k] * x + C->ny[k] * y - C->c[k];
        if (d * d < r2 * C->n2[k]) cruza[n++] = k;
        else if (d < 0.0) return -1;
    }
    return n;
}

/* La parte de q en la que nx x + ny y >= c. */
static inline void bp_pz_recortar(const bp_pa_pol *q, double nx, double ny, double c, bp_pa_pol *o) {
    int n = 0, k = q->n - 1;
    double dk = nx * q->x[k] + ny * q->y[k] - c;
    for (int i = 0; i < q->n; k = i++) {
        const double di = nx * q->x[i] + ny * q->y[i] - c;
        if ((dk < 0.0) != (di < 0.0)) {
            const double t = dk / (dk - di);
            o->x[n] = q->x[k] + t * (q->x[i] - q->x[k]);
            o->y[n++] = q->y[k] + t * (q->y[i] - q->y[k]);
        }
        if (di >= 0.0) {
            o->x[n] = q->x[i];
            o->y[n++] = q->y[i];
        }
        dk = di;
    }
    o->n = n;
}

/* Los vértices de p (de los que da el centro) con nx x + ny y < c, un bit cada uno, y las distancias en d. */
static inline uint64_t bp_pz_fuera(const bp_pz_vert *v, int n, double nx, double ny, double c, double d[BP_PZ_VERT]) {
    uint64_t m = 0;
    for (int i = 0; i < n; i++) {
        d[i] = nx * v[i].x + ny * v[i].y - c;
        m |= (uint64_t)(d[i] < 0.0) << i;
    }
    return m;
}

/* Un corte de una pieza: los vértices de dentro van seguidos, de a a b, y el contorno sale por s y vuelve por e. */
typedef struct bp_pz_trozado {
    int a, b;
    double sx, sy, ex, ey;
} bp_pz_trozado;

/* El de distancias d, con fuera los vértices de los bits de m (ni todos ni ninguno). */
static inline bp_pz_trozado bp_pz_trozar(const bp_pz_vert *v, int n, uint64_t m, const double d[BP_PZ_VERT]) {
    const uint64_t todos = (UINT64_C(1) << n) - 1;
    const uint64_t antes = ((m << 1) | (m >> (n - 1))) & todos; /* bit i: el vértice de antes de i está fuera */
    const int a = __builtin_ctzll(~m & antes), z = __builtin_ctzll(m & ~antes); /* el primero de dentro y el de fuera */
    const int a1 = a > 0 ? a - 1 : n - 1, b = z > 0 ? z - 1 : n - 1;
    const double ta = d[a] / (d[a] - d[a1]), tb = d[b] / (d[b] - d[z]);
    return (bp_pz_trozado){a, b, v[b].x + tb * (v[z].x - v[b].x), v[b].y + tb * (v[z].y - v[b].y),
                           v[a].x + ta * (v[a1].x - v[a].x), v[a].y + ta * (v[a1].y - v[a].y)};
}

static inline double bp_pz_trozo_area(const bp_pz_vert *v, int n, const bp_pz_trozado *t) {
    const int a = t->a, b = t->b;
    const double s = v[b].s - v[a].s + (b < a ? v[n].s : 0.0);
    return 0.5 * (s + (v[b].x * t->sy - t->sx * v[b].y) + (t->sx * t->ey - t->ex * t->sy) +
                  (t->ex * v[a].y - v[a].x * t->ey));
}

static void bp_pz_trozo_poligono(const bp_pz_vert *v, int n, const bp_pz_trozado *t, bp_pa_pol *o) {
    int m = 0;
    for (int i = t->a;; i = i + 1 < n ? i + 1 : 0) {
        o->x[m] = v[i].x;
        o->y[m++] = v[i].y;
        if (i == t->b) break;
    }
    o->x[m] = t->sx; o->y[m++] = t->sy;
    o->x[m] = t->ex; o->y[m++] = t->ey;
    o->n = m;
}

/* Lo común a C y a la pieza p movida (ox, oy): su área y, si t no es NULL, el polígono, en *t (en buf, de dos).
 * Negativa si no caben sus vértices. */
static double bp_pz_comun(const bp_pz_corte *C, const struct bp_pz_celda *z, const bp_pz_pieza *p, double ox, double oy,
                          bp_pa_pol buf[2], const bp_pa_pol **t) {
    int cruza[BP_PA_MAXV];
    double d[BP_PZ_VERT];
    const double cx = p->cx + ox, cy = p->cy + oy;
    const int posibles = bp_pz_circulo(C, cx, cy, p->r2, cruza), nv = p->n;
    const bp_pz_vert *v = z->v + p->v0;
    if (posibles < 0) return 0.0;
    bp_pz_trozado uno;
    int n = 0, b = 0;
    for (int k = 0; k < posibles; k++) { /* el círculo cruza más lados que la pieza */
        const int j = cruza[k];
        const double nx = C->nx[j], ny = C->ny[j], c = C->c[j] - nx * cx - ny * cy;
        const uint64_t m = bp_pz_fuera(v, nv, nx, ny, c, d);
        if (m == 0) continue;
        if (m == (UINT64_C(1) << nv) - 1) return 0.0;
        if (n++ == 0) {
            uno = bp_pz_trozar(v, nv, m, d);
            continue;
        }
        if (n == 2) bp_pz_trozo_poligono(v, nv, &uno, &buf[0]);
        if (buf[b].n >= BP_PA_MAXV) return -1.0; /* cada corte añade un vértice a lo más */
        bp_pz_recortar(&buf[b], nx, ny, c, &buf[b ^ 1]);
        b ^= 1;
        if (buf[b].n < 3) return 0.0;
    }
    const double area = n == 0 ? p->area : n == 1 ? bp_pz_trozo_area(v, nv, &uno) : bp_pa_area(&buf[b]);
    if (t && n == 1) bp_pz_trozo_poligono(v, nv, &uno, &buf[0]);
    if (t && n == 0) {
        buf[0].n = nv;
        for (int i = 0; i < nv; i++) {
            buf[0].x[i] = v[i].x;
            buf[0].y[i] = v[i].y;
        }
    }
    if (t) { /* en el espacio de q y en su sentido */
        const int m = buf[b].n;
        for (int i = 0; i < m; i++) {
            const int j = C->reves ? m - 1 - i : i;
            buf[b ^ 1].x[j] = buf[b].x[i] + cx;
            buf[b ^ 1].y[j] = buf[b].y[i] + cy;
        }
        buf[b ^ 1].n = m;
        *t = &buf[b ^ 1];
    }
    return fmax(area, 0.0);
}

/* false si alguna no cabe. out += la integral en q, de área (con signo) area, de lo que cambian las piezas de todas las celdas que toca su caja c;
 * (ox, oy): origen de la primera menos el de la celda. */
static bool bp_pz_integral(const bp_pat_node *p, const bp_pa_pol *q, double area, const double c[4], double ox, double oy,
                           double out[4]) {
    const struct bp_pz_celda *z = p->pa_piezas;
    bp_pz_corte C;
    bp_pa_pol buf[2];
    int cruza[BP_PA_MAXV];
    bp_pz_corte_hacer(q, area, &C);
    const double r2 = 0.25 * (p->xstep * p->xstep + p->ystep * p->ystep);
    const bool muchas = c[2] - c[0] > 1.5 * p->xstep || c[3] - c[1] > 1.5 * p->ystep;
    for (double y = oy; p->by0 + y < c[3]; y += p->ystep) {
        for (double x = ox; p->bx0 + x < c[2]; x += p->xstep) {
            if (muchas) { /* la celda entera, dentro o fuera */
                const int n = bp_pz_circulo(&C, p->bx0 + x + 0.5 * p->xstep, p->by0 + y + 0.5 * p->ystep, r2, cruza);
                if (n == 0) for (int k = 0; k < 4; k++) out[k] += z->suma[k];
                if (n <= 0) continue;
            }
            for (int i = 0; i < z->n; i++) {
                const bp_pz_pieza *pz = &z->piezas[i];
                if (pz->caja[0] + x >= c[2] || pz->caja[2] + x <= c[0] || pz->caja[1] + y >= c[3] ||
                    pz->caja[3] + y <= c[1]) {
                    continue;
                }
                const double w = bp_pz_comun(&C, z, pz, x, y, buf, NULL);
                if (w < 0.0) return false;
                for (int k = 0; k < 4; k++) out[k] += w * pz->cambio[k];
            }
        }
    }
    return true;
}

/* Dónde está el rectángulo de centro (u, v) y semilados (ru, rv) respecto a la pieza p: 1, dentro; 0, fuera; -1, a
 * medias. */
static int bp_pz_caja_en(const struct bp_pz_celda *z, const bp_pz_pieza *p, double u, double v, double ru, double rv) {
    if (p->caja[0] >= u + ru || p->caja[2] <= u - ru || p->caja[1] >= v + rv || p->caja[3] <= v - rv) return 0;
    const bp_pz_vert *w = z->v + p->v0;
    int donde = 1;
    u -= p->cx;
    v -= p->cy;
    for (int k = 0; k < p->n; k++) {
        const double dx = w[k + 1].x - w[k].x, dy = w[k + 1].y - w[k].y;
        const double d = dx * (v - w[k].y) - dy * (u - w[k].x), r = fabs(dx) * rv + fabs(dy) * ru;
        if (d <= -r) return 0;
        if (d < r) donde = -1;
    }
    return donde;
}
