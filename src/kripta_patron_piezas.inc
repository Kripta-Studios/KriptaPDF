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

#define BP_PZ_VERT 46          /* vértices de una pieza */
#define BP_PZ_MAX 512          /* piezas de una celda */
#define BP_PZ_LADOS 4096       /* lados de los polígonos de una celda */
#define BP_PZ_TRABAJO 400000   /* lados mirados al partir una celda */
#define BP_PZ_CORTES 48        /* cortes de la rejilla en un eje, con los de los polígonos de lados rectos */
#define BP_PZ_PROF 400         /* cortes seguidos */
#define BP_PZ_FINO 1e-10       /* en celdas: lo que mide menos no cuenta */
#define BP_PZ_CUALQUIERA (-3)  /* trozo sin área: en él se ve lo que en el de al lado */
#define BP_PZ_VARIOS (-2)      /* trozo en el que no se ve una sola cosa */
#define BP_PZ_NADA (-1)
#define BP_PZ_POCOS 7          /* con estos vértices o menos, una pieza se recorta lado a lado */
#define BP_PZ_CORTES_PIEZA 12  /* lados que pueden cortar una pieza en bp_pz_comun_area */
#define BP_PZ_SECTORES 16      /* del índice por ángulo de una pieza */
#define BP_PZ_CUNA 6           /* lados de una pieza con los que se recorta un polígono pequeño */
#define BP_PZ_POCAS 6          /* con estas piezas o menos, una mixta no usa su índice */
#define BP_PZ_CELDAS 4         /* celdas que toca en cada eje, a lo más, un polígono de celda y media */
#define BP_PZ_CUADROS 8        /* cuadros del índice de una mixta en cada eje */
#define BP_PZ_HIJO 8.0         /* lo que cuesta un hijo en una pieza, en piezas de un color */

/* Una pieza, en el espacio del patrón: sus vértices, en sentido positivo desde v0 (y tras ellos el primero otra vez), y
 * el círculo que la contiene, con su centro. */
typedef struct bp_pz_pieza {
    double caja[4];
    double cx, cy, r2;
    double dentro;             /* radio del círculo de ese centro que cabe en ella */
    signed char sector[BP_PZ_SECTORES]; /* con muchos vértices y el centro dentro: el lado por el que empezar a buscar en
                                         * cada sector; si no, sector[0] es -1 */
    double area;
    double cambio[4];          /* lo que se ve en ella menos lo que se ve justo fuera, premultiplicado */
    int v0, n;
    int rama;                  /* como en bp_pa_kd */
    const bp_pat_node *hijo;
    float pm[3], a;
    int rama_fuera;            /* lo que se ve justo fuera */
    const bp_pat_node *hijo_fuera;
    float pm_fuera[3], a_fuera;
    int fondo;                 /* 1: en ella se ve el fondo de su mixta; -1: se ve justo fuera; 0: ni una cosa ni otra */
} bp_pz_pieza;

/* Los n + 1 vértices de una pieza, desde su centro. s: el doble del área que barre el contorno desde el primero hasta
 * cada uno. g: su ángulo (bp_pz_angulo), si la pieza tiene sectores. Van seguidos en z->v: las x, las y, las s y las g. */
typedef struct bp_pz_verts {
    const double *x, *y, *s, *g;
} bp_pz_verts;

/* Un rectángulo elemental mixto: su fondo y sus piezas, [p0, p0 + n), cada una después de las que tiene dentro. */
typedef struct bp_pz_mixta {
    int p0, n;
    int rama;
    const bp_pat_node *hijo;
    float pm[3], a;
    double media[4];
    double inv;                /* 1 entre su área */
    double x0, y0, ix, iy;     /* su índice: el origen y los cuadros por unidad de cada eje */
    int cubo, palabras;        /* las piezas que tocan el cuadro k, un bit cada una: palabras desde cubo + k * palabras */
} bp_pz_mixta;

/* Las piezas de una celda. suma: la integral de lo que cambian todas. peso: lo que cuentan, a lo más, en el trabajo. */
struct bp_pz_celda {
    const bp_pz_mixta *mixtas;
    const bp_pz_pieza *piezas;
    const double *v;
    const uint64_t *cubos;
    int n_mixtas, n;
    int peso;
    double suma[4];
    bool lisa;                 /* la celda es una sola mixta */
    double fondo[4];           /* lisa: su fondo */
    double entera[4];          /* lisa: la integral de la celda */
};

/* El ángulo de (x, y), de 0 a 4 por vuelta: crece con él, y media vuelta son 2. */
static inline double bp_pz_angulo(double x, double y) {
    const double r = y / (fabs(x) + fabs(y));
    return x < 0.0 ? 2.0 - r : y < 0.0 ? 4.0 + r : r;
}

static inline bp_pz_verts bp_pz_vertices(const double *v, const bp_pz_pieza *p) {
    return (bp_pz_verts){v + p->v0, v + p->v0 + p->n + 1, v + p->v0 + 2 * (p->n + 1), v + p->v0 + 3 * (p->n + 1)};
}

static inline int bp_pz_peso(const bp_pz_mixta *m) {
    return m->n / 8;
}

/* ==================== Preparación ==================== */

static bool bp_pz_recto(const bp_pt *v, int n, double fino);

/* Los subcaminos que no hace falta partir. */
#include "kripta_patron_lazos.inc"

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
    const int *primero;        /* el primer lazo de cada figura */
    bool *quitado;             /* lazos que no se cuentan, si hay alguno; si no, NULL */
    bp_pz_trozo *t;
    int n, cap;
} bp_pz_obra;

/* La figura que se ve en (x, y), sin los lazos quitados: la de más arriba que lo contiene, o BP_PZ_NADA. Pone mal si hay
 * algo bajo un hijo con transparencia. */
static int bp_pz_visto(bp_pz_obra *B, double x, double y) {
    const bp_pat_node *node = B->node;
    int arriba = BP_PZ_NADA;
    if (x > B->limite[0] || y > B->limite[1]) return arriba;
    for (int i = node->n_ops - 1; i >= 0; i--) {
        const bp_pat_op *op = &node->ops[i];
        bool sin = false;
        for (int s = 0; B->quitado && op->pts && s < op->n_subs && !sin; s++) sin = B->quitado[B->primero[i] + s];
        if (!(sin ? bp_pz_dentro_sin(op, B->quitado + B->primero[i], x, y) : bp_pat_op_hits(op, x, y))) continue;
        if (arriba >= 0 && op->child && op->child == node->ops[arriba].child) continue; /* pinta lo mismo */
        if (arriba >= 0) {
            B->mal = true;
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
        return bp_pz_visto(B, x / q->n, y / q->n);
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

/* Todos los lados de las figuras de la celda, en *l, y en *de el lazo de cada uno (-1: de un rectángulo), de malloc; -1 si son demasiados, no hay memoria o alguno no es
 * finito. */
static int bp_pz_lados(const bp_pat_node *node, double fino, double (**l)[4], int **de) {
    size_t n = 0;
    *l = NULL;
    *de = NULL;
    for (int i = 0; i < node->n_ops; i++) {
        const bp_pat_op *op = &node->ops[i];
        if (!op->pts) n += 4;
        for (int s = 0; op->pts && s < op->n_subs; s++) n += op->subs[s].count >= 3 ? (size_t)op->subs[s].count : 0;
    }
    if (n > BP_PZ_LADOS) return -1;
    if (n == 0) return 0;
    double (*v)[4] = (double (*)[4])malloc(n * sizeof(*v));
    int *d = (int *)malloc(n * sizeof(*d));
    if (!v || !d) {
        free(v);
        free(d);
        return -1;
    }
    int k = 0, lazo = 0;
    for (int i = 0; i < node->n_ops; i++) {
        const bp_pat_op *op = &node->ops[i];
        if (!op->pts) {
            const double r[4][4] = {{op->x0, op->y0, op->x1, op->y0}, {op->x1, op->y0, op->x1, op->y1},
                                    {op->x1, op->y1, op->x0, op->y1}, {op->x0, op->y1, op->x0, op->y0}};
            memcpy(v[k], r, sizeof(r));
            for (int j = 0; j < 4; j++) d[k++] = -1;
        }
        for (int s = 0; op->pts && s < op->n_subs; s++, lazo++) {
            const bp_pat_subpath sub = op->subs[s];
            for (int j = 0; j < sub.count && sub.count >= 3; j++) {
                const bp_pt a = op->pts[sub.start + j], b = op->pts[sub.start + (j + 1) % sub.count];
                if (!(isfinite(a.x) && isfinite(a.y) && isfinite(b.x) && isfinite(b.y))) {
                    free(v);
                    free(d);
                    return -1;
                }
                if (fabs(a.x - b.x) <= fino && fabs(a.y - b.y) <= fino) continue;
                v[k][0] = a.x; v[k][1] = a.y; v[k][2] = b.x; v[k][3] = b.y;
                d[k++] = lazo;
            }
        }
    }
    *l = v;
    *de = d;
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
    double *v;
    int *fondos;               /* de cada mixta, la figura del fondo */
    int (*de)[2];              /* de cada pieza, la figura que se ve en ella y la de justo fuera */
    int n_mixtas, n, nv;
} bp_pz_lista;

static void bp_pz_lista_soltar(bp_pz_lista *L) {
    free(L->mixtas);
    free(L->piezas);
    free(L->v);
    free(L->fondos);
    free(L->de);
}

/* El fondo de una mixta, por su figura. */
static void bp_pz_mixta_color(bp_pz_mixta *m, const bp_pat_node *node, int fondo) {
    bp_pz_color(node, fondo, m->pm, &m->a, &m->hijo, &m->rama);
}

/* La media de una mixta, de sus piezas (p, las de la celda). */
static void bp_pz_mixta_media(bp_pz_mixta *m, const bp_pz_pieza *p) {
    for (int k = 0; k < 4; k++) {
        m->media[k] = k < 3 ? m->pm[k] : m->a;
        for (int i = m->p0; i < m->p0 + m->n; i++) m->media[k] += p[i].cambio[k] * p[i].area * m->inv;
    }
}

static inline void bp_pz_pieza_cambio(bp_pz_pieza *p) {
    for (int k = 0; k < 3; k++) p->cambio[k] = (double)p->pm[k] - (double)p->pm_fuera[k];
    p->cambio[3] = (double)p->a - (double)p->a_fuera;
}

/* Lo que se ve en la pieza p y justo fuera, por sus figuras. */
static void bp_pz_pieza_color(bp_pz_pieza *p, const bp_pat_node *node, const int de[2]) {
    bp_pz_color(node, de[0], p->pm, &p->a, &p->hijo, &p->rama);
    bp_pz_color(node, de[1], p->pm_fuera, &p->a_fuera, &p->hijo_fuera, &p->rama_fuera);
    bp_pz_pieza_cambio(p);
}

/* Añade la pieza q, en la que se ve dueno y justo fuera, fuera. */
static bool bp_pz_pieza_nueva(bp_pz_lista *L, int fondo, const bp_pat_node *node, const bp_pa_pol *q, int dueno, int fuera,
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
        return bp_pz_pieza_nueva(L, fondo, node, &lo, dueno, fuera, fino, prof + 1) &&
               bp_pz_pieza_nueva(L, fondo, node, &hi, dueno, fuera, fino, prof + 1);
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
    double s = 0.0, *vx = L->v + L->nv, *vy = vx + p->n + 1, *vs = vy + p->n + 1, *vg = vs + p->n + 1;
    int primero = 0; /* el de menor ángulo */
    for (int i = 0; i < p->n; i++) {
        vg[i] = bp_pz_angulo(limpio.x[i] - p->cx, limpio.y[i] - p->cy);
        if (vg[i] < vg[primero]) primero = i;
    }
    for (int i = 0; i <= p->n; i++) {
        const int k = (primero + i) % p->n;
        vx[i] = limpio.x[k] - p->cx;
        vy[i] = limpio.y[k] - p->cy;
        if (i > 0) s += vx[i - 1] * vy[i] - vx[i] * vy[i - 1];
        vs[i] = s;
        p->r2 = fmax(p->r2, vx[i] * vx[i] + vy[i] * vy[i]);
    }
    L->nv += 4 * (p->n + 1);
    p->dentro = DBL_MAX;
    for (int i = 0; i < p->n; i++) {
        const double l = hypot(vx[i + 1] - vx[i], vy[i + 1] - vy[i]);
        p->dentro = fmin(p->dentro, fmax((vs[i + 1] - vs[i]) / l, 0.0));
    }
    for (int i = 0; i <= p->n; i++) vg[i] = bp_pz_angulo(vx[i], vy[i]) + (i < p->n ? 0.0 : 4.0);
    bool sectores = p->n > BP_PZ_POCOS && p->dentro * p->dentro > 1e-6 * p->r2;
    for (int i = 0; i < p->n; i++) sectores = sectores && vg[i + 1] > vg[i];
    memset(p->sector, -1, sizeof(p->sector));
    for (int k = 0, i = -1; sectores && k < BP_PZ_SECTORES; k++) {
        while (i + 1 < p->n && vg[i + 1] <= 4.0 * k / BP_PZ_SECTORES) i++;
        p->sector[k] = (signed char)(i < 0 ? 0 : i);
    }
    p->area = 0.5 * s;
    L->de[L->n][0] = dueno;
    L->de[L->n][1] = fuera;
    bp_pz_pieza_color(p, node, L->de[L->n]);
    p->fondo = dueno == fondo ? 1 : fuera == fondo ? -1 : 0;
    L->n++;
    return true;
}

/* Las piezas de los lazos quitados, de más hondo a menos. */
static bool bp_pz_piezas_de_lazos(bp_pz_obra *B, bp_pz_lista *L, const bp_pz_lazos *Z, int fondo, const bool *aqui) {
    int hondo = 0;
    for (int k = 0; k < Z->n; k++) hondo = aqui[k] && Z->l[k].hondo > hondo ? Z->l[k].hondo : hondo;
    for (; hondo >= 0; hondo--) {
        for (int k = 0; k < Z->n; k++) {
            const bp_pz_lazo *z = &Z->l[k];
            const bp_pt *v = Z->v + z->v0;
            if (!aqui[k] || z->hondo != hondo) continue;
            double x = 0.0, y = 0.0;
            for (int i = 0; i < z->n; i++) {
                x += v[i].x;
                y += v[i].y;
            }
            for (int i = 0; i < Z->n; i++) B->quitado[i] = aqui[i] && !Z->dentro[i * Z->n + k];
            const int fuera = bp_pz_visto(B, x / z->n, y / z->n);
            B->quitado[k] = false;
            const int dueno = bp_pz_visto(B, x / z->n, y / z->n);
            memcpy(B->quitado, aqui, (size_t)Z->n * sizeof(*aqui));
            if (B->mal) return false;
            if (dueno == fuera) continue;
            for (int i = 1; i + 1 < z->n; i += BP_PZ_VERT - 2) { /* en abanico, si tiene demasiados vértices */
                bp_pa_pol q = {1, {v[0].x}, {v[0].y}};
                for (int j = i; j < z->n && q.n < BP_PZ_VERT; j++) {
                    q.x[q.n] = v[j].x;
                    q.y[q.n++] = v[j].y;
                }
                if (!bp_pz_pieza_nueva(L, fondo, B->node, &q, dueno, fuera, B->fino, 0)) return false;
            }
        }
    }
    return true;
}

/* Lo que se ve en el rectángulo r, por cuyo interior pasan los n lados l, sin los de los lazos quitados (los de aqui, si
 * no es NULL): una figura, BP_PZ_NADA o, si son varias cosas, node->n_ops más el índice de la mixta que añade a L.
 * BP_PZ_VARIOS si no puede ser. */
static int bp_pz_rectangulo(bp_pz_obra *B, bp_pz_lista *L, const double r[4], const double (*l)[4], int n,
                            const bp_pz_lazos *Z, const bool *aqui) {
    const bp_pat_node *node = B->node;
    const bp_pa_pol q = {4, {r[0], r[2], r[2], r[0]}, {r[1], r[1], r[3], r[3]}};
    B->n = 0;
    const int uno = bp_pz_repartir(B, &q, l, n, 0);
    if (B->mal) return BP_PZ_VARIOS;
    int fondo = uno == BP_PZ_CUALQUIERA ? BP_PZ_NADA : uno;
    if (uno != BP_PZ_VARIOS && !aqui) return fondo;
    if (uno == BP_PZ_VARIOS) { /* El fondo: lo que deja menos trabajo a las piezas; a igualdad, lo que más ocupa. */
        double *ocupa = (double *)calloc(2 * ((size_t)node->n_ops + 1), sizeof(double));
        if (!ocupa) return BP_PZ_VARIOS;
        double *trozos = ocupa + node->n_ops + 1;
        double menos = DBL_MAX, total = 0.0;
        for (int i = 0; i < B->n; i++) {
            const int d = B->t[i].dueno;
            const double cuesta = d >= 0 && node->ops[d].child ? 1.0 + BP_PZ_HIJO : 1.0;
            ocupa[d + 1] += bp_pa_area(&B->t[i].q);
            trozos[d + 1] += cuesta;
            total += cuesta;
        }
        for (int d = BP_PZ_NADA; d < node->n_ops; d++) {
            if (!(ocupa[d + 1] > 0.0)) continue;
            double cuesta = total - trozos[d + 1];
            if (d >= 0 && node->ops[d].child) cuesta += BP_PZ_HIJO * (1.0 + cuesta); /* se quita en cada pieza */
            if (cuesta > menos || (cuesta == menos && ocupa[d + 1] <= ocupa[fondo + 1])) continue;
            menos = cuesta;
            fondo = d;
        }
        free(ocupa);
    }
    bp_pz_mixta *m = &L->mixtas[L->n_mixtas];
    memset(m, 0, sizeof(*m));
    m->p0 = L->n;
    L->fondos[L->n_mixtas] = fondo;
    bp_pz_mixta_color(m, node, fondo);
    if (aqui && !bp_pz_piezas_de_lazos(B, L, Z, fondo, aqui)) return BP_PZ_VARIOS;
    for (int i = 0; i < B->n; i++) {
        if (B->t[i].dueno == fondo) continue;
        if (!bp_pz_pieza_nueva(L, fondo, node, &B->t[i].q, B->t[i].dueno, fondo, B->fino, 0)) return BP_PZ_VARIOS;
    }
    m->n = L->n - m->p0;
    if (m->n == 0) return fondo;
    m->x0 = r[0];
    m->y0 = r[1];
    m->ix = BP_PZ_CUADROS / (r[2] - r[0]);
    m->iy = BP_PZ_CUADROS / (r[3] - r[1]);
    m->inv = 1.0 / ((r[2] - r[0]) * (r[3] - r[1]));
    bp_pz_mixta_media(m, L->piezas);
    return node->n_ops + L->n_mixtas++;
}

/* Lo mismo para cada rectángulo elemental de la rejilla. lados son los de la celda. */
typedef struct bp_pz_rejilla {
    const double *xs, *ys;
    int ex, ey;
    short *dueno;
    const double (*lados)[4];
    double (*suyos)[4];        /* sitio para los de un rectángulo */
    const int *de;             /* el lazo de cada lado */
    int n;
    const bp_pz_lazos *lazos;
    bool *aqui;                /* sitio para marcar los que caen enteros en un rectángulo */
} bp_pz_rejilla;

/* Lo que se ve en los rectángulos elementales [i0, i1) x [j0, j1), juntos. */
static int bp_pz_mirar(bp_pz_obra *B, bp_pz_lista *L, const bp_pz_rejilla *g, int i0, int j0, int i1, int j1) {
    const double r[4] = {g->xs[i0], g->ys[j0], g->xs[i1], g->ys[j1]};
    int m = 0;
    if (r[0] + r[2] > 2.0 * B->limite[0] || r[1] + r[3] > 2.0 * B->limite[1]) return BP_PZ_NADA;
    bool alguno = false;
    for (int k = 0; k < g->lazos->n; k++) {
        const bp_pz_lazo *z = &g->lazos->l[k];
        g->aqui[k] = B->quitado[k] = z->suelto && z->caja[0] >= r[0] - B->fino && z->caja[1] >= r[1] - B->fino &&
                                     z->caja[2] <= r[2] + B->fino && z->caja[3] <= r[3] + B->fino;
        alguno = alguno || g->aqui[k];
    }
    for (int i = 0; i < g->n; i++) {
        if (alguno && g->de[i] >= 0 && g->aqui[g->de[i]]) continue;
        m += bp_pz_dentro(g->lados[i], r, B->fino, g->suyos[m]);
    }
    bool *quitado = B->quitado;
    if (!alguno) B->quitado = NULL;
    const int d = bp_pz_rectangulo(B, L, r, (const double (*)[4])g->suyos, m, g->lazos, alguno ? g->aqui : NULL);
    B->quitado = quitado;
    return d;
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
        memmove(&L->de[n], &L->de[x.p0], (size_t)x.n * sizeof(*L->de));
        L->fondos[m] = L->fondos[i];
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

/* Los cuadros del índice de m que toca [lo, hi], en un eje de origen o. */
static inline void bp_pz_cuadros(double o, double i, double lo, double hi, int *a, int *b) {
    *a = (int)fmin(fmax((lo - o) * i - 1e-6, 0.0), BP_PZ_CUADROS - 1);
    *b = (int)fmin(fmax((hi - o) * i + 1e-6, 0.0), BP_PZ_CUADROS - 1);
}

/* Las piezas de m que pueden tocar la caja c, un bit cada una, en bits. */
static inline void bp_pz_cerca(const struct bp_pz_celda *z, const bp_pz_mixta *m, const double c[4],
                               uint64_t bits[BP_PZ_MAX / 64]) {
    const int w = m->palabras;
    if (m->n <= BP_PZ_POCAS) { /* se miran todas */
        bits[0] = (UINT64_C(1) << m->n) - 1;
        return;
    }
    int i0, i1, j0, j1;
    bp_pz_cuadros(m->x0, m->ix, c[0], c[2], &i0, &i1);
    bp_pz_cuadros(m->y0, m->iy, c[1], c[3], &j0, &j1);
    for (int k = 0; k < w; k++) bits[k] = 0;
    for (int j = j0; j <= j1; j++) {
        const uint64_t *u = z->cubos + m->cubo + (j * BP_PZ_CUADROS + i0) * w;
        for (int i = i0; i <= i1; i++) {
            for (int k = 0; k < w; k++) bits[k] |= *u++;
        }
    }
}

/* Quita de bits el primero y dice cuál era; -1 si no queda ninguno. */
static inline int bp_pz_siguiente(uint64_t *bits, int palabras) {
    for (int k = 0; k < palabras; k++) {
        if (!bits[k]) continue;
        const int i = __builtin_ctzll(bits[k]);
        bits[k] &= bits[k] - 1;
        return 64 * k + i;
    }
    return -1;
}

static void bp_pz_celda_sumar(struct bp_pz_celda *z) {
    memset(z->suma, 0, sizeof(z->suma));
    for (int i = 0; i < z->n; i++) {
        for (int k = 0; k < 4; k++) z->suma[k] += z->piezas[i].cambio[k] * z->piezas[i].area;
    }
}

/* Pasa la lista a la memoria de la página. */
static struct bp_pz_celda *bp_pz_celda_hacer(const bp_pz_lista *L, bp_arena *arena) {
    size_t cubos = 0;
    for (int i = 0; i < L->n_mixtas; i++) {
        L->mixtas[i].palabras = (L->mixtas[i].n + 63) / 64;
        L->mixtas[i].cubo = (int)cubos;
        cubos += (size_t)L->mixtas[i].palabras * BP_PZ_CUADROS * BP_PZ_CUADROS;
    }
    struct bp_pz_celda *z = (struct bp_pz_celda *)bp_arena_alloc(arena, sizeof(*z));
    bp_pz_mixta *m = (bp_pz_mixta *)bp_arena_alloc(arena, (size_t)L->n_mixtas * sizeof(*m));
    bp_pz_pieza *p = (bp_pz_pieza *)bp_arena_alloc(arena, (size_t)L->n * sizeof(*p));
    double *v = (double *)bp_arena_alloc(arena, (size_t)L->nv * sizeof(*v));
    uint64_t *u = (uint64_t *)bp_arena_alloc(arena, cubos * sizeof(*u));
    if (!z || !m || !p || !v || !u) return NULL;
    memcpy(m, L->mixtas, (size_t)L->n_mixtas * sizeof(*m));
    memcpy(p, L->piezas, (size_t)L->n * sizeof(*p));
    memcpy(v, L->v, (size_t)L->nv * sizeof(*v));
    memset(u, 0, cubos * sizeof(*u));
    *z = (struct bp_pz_celda){m, p, v, u, L->n_mixtas, L->n, 0, {0.0, 0.0, 0.0, 0.0},
                                false, {0.0, 0.0, 0.0, 0.0}, {0.0, 0.0, 0.0, 0.0}};
    for (int i = 0; i < z->n_mixtas; i++) {
        z->peso += bp_pz_peso(&m[i]);
        for (int k = 0; k < m[i].n; k++) {
            const double *c = p[m[i].p0 + k].caja;
            int i0, i1, j0, j1;
            bp_pz_cuadros(m[i].x0, m[i].ix, c[0], c[2], &i0, &i1);
            bp_pz_cuadros(m[i].y0, m[i].iy, c[1], c[3], &j0, &j1);
            for (int b = j0 * BP_PZ_CUADROS; b <= j1 * BP_PZ_CUADROS; b += BP_PZ_CUADROS) {
                for (int a = i0; a <= i1; a++) u[m[i].cubo + (b + a) * m[i].palabras + k / 64] |= UINT64_C(1) << (k % 64);
            }
        }
    }
    bp_pz_celda_sumar(z);
    return z;
}

#include "kripta_patron_moldes.inc"

/* ==================== Lo común a un polígono y una pieza ==================== */

/* Un polígono convexo por sus lados: dentro es nx x + ny y >= c en todos. El lado va, en sentido positivo, de u0 a u1 de
 * ny x - nx y. */
typedef struct bp_pz_corte {
    int n;
    bool reves; /* q va en sentido negativo */
    double nx[BP_PA_MAXV], ny[BP_PA_MAXV], c[BP_PA_MAXV], n2[BP_PA_MAXV], u0[BP_PA_MAXV], u1[BP_PA_MAXV];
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
        const double a = dx * q->x[k] + dy * q->y[k], b = dx * q->x[i] + dy * q->y[i];
        C->u0[C->n] = fmin(a, b);
        C->u1[C->n] = fmax(a, b);
        C->n2[C->n++] = n2;
    }
}

/* Dónde está respecto a C el círculo de centro (x, y) y radio al cuadrado r2: -1, fuera; si no, cuántos lados de C lo
 * cruzan, en cruza. Solo se miran n lados: los de mira o, si es NULL, los primeros. */
static inline int bp_pz_circulo(const bp_pz_corte *C, const int *mira, int n, double x, double y, double r2,
                                int cruza[BP_PA_MAXV]) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        const int k = mira ? mira[i] : i;
        const double d = C->nx[k] * x + C->ny[k] * y - C->c[k];
        if (d * d < r2 * C->n2[k]) cruza[m++] = k;
        else if (d < 0.0) return -1;
    }
    return m;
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

typedef double bp_pz_dos __attribute__((vector_size(16)));
typedef int64_t bp_pz_dos_bits __attribute__((vector_size(16)));

/* Los vértices de p (de los que da el centro) con nx x + ny y < c, un bit cada uno, y las distancias en d. */
static inline uint64_t bp_pz_fuera(bp_pz_verts v, int n, double nx, double ny, double c, double d[BP_PZ_VERT]) {
    const bp_pz_dos x = {nx, nx}, y = {ny, ny}, z = {c, c}, cero = {0.0, 0.0};
    bp_pz_dos_bits bit = {1, 2}, m = {0, 0};
    for (int i = 0; i < n; i += 2) { /* con n impar el último es el primero otra vez, y su bit sobra */
        bp_pz_dos a, b;
        memcpy(&a, v.x + i, sizeof(a));
        memcpy(&b, v.y + i, sizeof(b));
        a = x * a + y * b - z;
        memcpy(d + i, &a, sizeof(a));
        m |= (bp_pz_dos_bits)(a < cero) & bit;
        bit += bit;
        bit += bit;
    }
    return (uint64_t)(m[0] | m[1]) & ((UINT64_C(1) << n) - 1);
}

/* Un corte de una pieza: los vértices de dentro van seguidos, de a a b, y el contorno sale por s y vuelve por e. */
typedef struct bp_pz_trozado {
    int a, b;
    double sx, sy, ex, ey;
} bp_pz_trozado;

/* El de distancias d, con fuera los vértices de los bits de m (ni todos ni ninguno). */
static inline bp_pz_trozado bp_pz_trozar(bp_pz_verts v, int n, uint64_t m, const double d[BP_PZ_VERT]) {
    const uint64_t todos = (UINT64_C(1) << n) - 1;
    const uint64_t antes = ((m << 1) | (m >> (n - 1))) & todos; /* bit i: el vértice de antes de i está fuera */
    const int a = __builtin_ctzll(~m & antes), z = __builtin_ctzll(m & ~antes); /* el primero de dentro y el de fuera */
    const int a1 = a > 0 ? a - 1 : n - 1, b = z > 0 ? z - 1 : n - 1;
    const double ta = d[a] / (d[a] - d[a1]), tb = d[b] / (d[b] - d[z]);
    return (bp_pz_trozado){a, b, v.x[b] + tb * (v.x[z] - v.x[b]), v.y[b] + tb * (v.y[z] - v.y[b]),
                           v.x[a] + ta * (v.x[a1] - v.x[a]), v.y[a] + ta * (v.y[a1] - v.y[a])};
}

static inline double bp_pz_trozo_area(bp_pz_verts v, int n, const bp_pz_trozado *t) {
    const int a = t->a, b = t->b;
    const double s = v.s[b] - v.s[a] + (b < a ? v.s[n] : 0.0);
    return 0.5 * (s + (v.x[b] * t->sy - t->sx * v.y[b]) + (t->sx * t->ey - t->ex * t->sy) +
                  (t->ex * v.y[a] - v.x[a] * t->ey));
}

static void bp_pz_trozo_poligono(bp_pz_verts v, int n, const bp_pz_trozado *t, bp_pa_pol *o) {
    int m = 0;
    for (int i = t->a;; i = i + 1 < n ? i + 1 : 0) {
        o->x[m] = v.x[i];
        o->y[m++] = v.y[i];
        if (i == t->b) break;
    }
    o->x[m] = t->sx; o->y[m++] = t->sy;
    o->x[m] = t->ex; o->y[m++] = t->ey;
    o->n = m;
}

/* El área de lo común a C y a la pieza p, de vértices v y con el centro en (cx, cy), si la pueden cortar los lados cruza de
 * C. Es la integral de x dy - y dx por el contorno: los lados de p que están enteros dentro, por sus sumas, los que cruzan
 * algún lado de C, por la parte que queda dentro, y de cada lado de C, la que está dentro de p. */
static __attribute__((noinline)) double bp_pz_comun_area(const bp_pz_corte *C, const bp_pz_pieza *p, bp_pz_verts v, double cx, double cy,
                               const int *cruza, int posibles) {
    const int n = p->n;
    const uint64_t todos = (UINT64_C(1) << n) - 1;
    uint64_t m[BP_PZ_CORTES_PIEZA], fuera = 0, lado_fuera = 0;
    double d[BP_PZ_CORTES_PIEZA][BP_PZ_VERT], s = 0.0;
    int k = 0;
    for (int i = 0; i < posibles; i++) {
        const int j = cruza[i];
        const double nx = C->nx[j], ny = C->ny[j], c = C->c[j] - nx * cx - ny * cy, u = ny * cx - nx * cy;
        const uint64_t b = bp_pz_fuera(v, n, nx, ny, c, d[k]);
        if (b == 0) continue;
        if (b == todos) return 0.0;
        const uint64_t luego = (b >> 1) | (b & 1) << (n - 1); /* bit i: el vértice de después de i está fuera */
        fuera |= b;
        lado_fuera |= b & luego;
        m[k] = b;
        /* lo que la recta tiene dentro de p: de donde sale el contorno a donde vuelve */
        double x[2];
        for (int e = 0; e < 2; e++) {
            const int a = __builtin_ctzll(e ? b & ~luego : ~b & luego);
            const double t = d[k][a] / (d[k][a] - d[k][a + 1 < n ? a + 1 : 0]);
            x[e] = ny * (v.x[a] + t * (v.x[a + 1] - v.x[a])) - nx * (v.y[a] + t * (v.y[a + 1] - v.y[a]));
        }
        const double largo = fmin(C->u1[j] - u, x[1]) - fmax(C->u0[j] - u, x[0]);
        if (largo > 0.0) s -= largo * c / C->n2[j];
        k++;
    }
    if (k == 0) return p->area;
    const uint64_t alguno = fuera | (fuera >> 1) | (fuera & 1) << (n - 1);
    uint64_t enteros = ~alguno & todos, partidos = alguno & ~lado_fuera;
    while (enteros) { /* por tramos seguidos */
        const int a = __builtin_ctzll(enteros), b = __builtin_ctzll(~(enteros >> a)) + a;
        s += v.s[b] - v.s[a];
        enteros &= ~((UINT64_C(1) << b) - 1);
    }
    for (; partidos; partidos &= partidos - 1) {
        const int a = __builtin_ctzll(partidos), b = a + 1 < n ? a + 1 : 0;
        double t0 = 0.0, t1 = 1.0;
        for (int i = 0; i < k; i++) {
            const int fa = (int)(m[i] >> a & 1), fb = (int)(m[i] >> b & 1);
            if (fa == fb) continue;
            const double t = d[i][a] / (d[i][a] - d[i][b]);
            if (fa) t0 = fmax(t0, t);
            else t1 = fmin(t1, t);
        }
        if (t1 > t0) s += (t1 - t0) * (v.s[a + 1] - v.s[a]);
    }
    return fmax(0.5 * s, 0.0);
}

/* Los lados de p, de centro (cx, cy), que se ven desde él detrás de q: con el centro fuera de q son los únicos que la
 * pueden cortar. Devuelve cuántos, en lados, o -1 si son demasiados o no se sabe. */
static int bp_pz_cuna(const bp_pz_pieza *p, bp_pz_verts v, const bp_pa_pol *q, double cx, double cy, int lados[BP_PZ_CUNA]) {
    double g0 = 0.0, a = 0.0, b = 0.0;
    for (int i = 0; i < q->n; i++) {
        const double x = q->x[i] - cx, y = q->y[i] - cy;
        if (!(fabs(x) + fabs(y) > 0.0)) return -1;
        double g = bp_pz_angulo(x, y);
        if (i == 0) {
            g0 = g;
            continue;
        }
        g -= g0;
        g += g > 2.0 ? -4.0 : g < -2.0 ? 4.0 : 0.0;
        a = fmin(a, g);
        b = fmax(b, g);
    }
    if (!(b - a < 1.9)) return -1;
    a += g0 - 1e-9;
    b += g0 + 1e-9;
    if (a < 0.0) {
        a += 4.0;
        b += 4.0;
    }
    if (a >= 4.0) {
        a -= 4.0;
        b -= 4.0;
    }
    int k = p->sector[(int)fmin(a * (BP_PZ_SECTORES / 4), BP_PZ_SECTORES - 1)], n = 0;
    double vuelta = a < v.g[0] ? -4.0 : 0.0;
    if (vuelta < 0.0) k = p->n - 1;
    while (v.g[k + 1] + vuelta <= a) {
        if (++k == p->n) {
            k = 0;
            vuelta += 4.0;
        }
    }
    for (;;) {
        if (n == BP_PZ_CUNA) return -1;
        lados[n++] = k;
        if (v.g[k + 1] + vuelta >= b) return n;
        if (++k == p->n) {
            k = 0;
            vuelta += 4.0;
        }
    }
}

/* Lo común a q y a p, de centro (cx, cy), por los lados de p que se ven detrás de q: en *t (q misma o en buf) y su área.
 * Negativa si así no se puede. */
static __attribute__((noinline)) double bp_pz_por_cuna(const bp_pz_pieza *p, bp_pz_verts v, const bp_pa_pol *q, double cx,
                                                       double cy, bp_pa_pol buf[2], const bp_pa_pol **t) {
    int lados[BP_PZ_CUNA], b = 0;
    const int n = bp_pz_cuna(p, v, q, cx, cy, lados);
    if (n < 0) return -1.0;
    for (int i = 0; i < n; i++) {
        const int k = lados[i];
        const double nx = v.y[k] - v.y[k + 1], ny = v.x[k + 1] - v.x[k], c = nx * (v.x[k] + cx) + ny * (v.y[k] + cy);
        int fuera = 0;
        for (int j = 0; j < q->n; j++) fuera += nx * q->x[j] + ny * q->y[j] < c;
        if (fuera == 0) continue;
        if (fuera == q->n) return 0.0;
        bp_pz_recortar(q, nx, ny, c, &buf[b]);
        q = &buf[b];
        b ^= 1;
        if (q->n < 3) return 0.0;
    }
    if (t) *t = q;
    return fabs(bp_pa_area(q));
}

/* bp_pz_comun, recortando la pieza por los lados cruza de C. */
static __attribute__((noinline)) double bp_pz_recortada(const bp_pz_corte *C, bp_pz_verts v, const bp_pz_pieza *p, double cx,
                                                        double cy, const int *cruza, int posibles, bp_pa_pol buf[2],
                                                        const bp_pa_pol **t) {
    double d[BP_PZ_VERT];
    const int nv = p->n;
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
            buf[0].x[i] = v.x[i];
            buf[0].y[i] = v.y[i];
        }
    }
    if (!t) return fmax(area, 0.0);
    const int m = buf[b].n; /* en el espacio de q y en su sentido */
    for (int i = 0; i < m; i++) {
        const int j = C->reves ? m - 1 - i : i;
        buf[b ^ 1].x[j] = buf[b].x[i] + cx;
        buf[b ^ 1].y[j] = buf[b].y[i] + cy;
    }
    buf[b ^ 1].n = m;
    *t = &buf[b ^ 1];
    return fmax(area, 0.0);
}

/* Lo común a q, de área (con signo) signo, y a la pieza p movida (ox, oy): su área y, si t no es NULL, el polígono, en *t
 * (q o en buf, de dos). Negativa si no caben sus vértices. C son los lados de q; con C->n = 0, aún no se han hecho. Si
 * mira no es NULL, solo pueden cortarla los n_mira lados que dice. */
static inline double bp_pz_comun(const bp_pa_pol *q, double signo, bp_pz_corte *C, const int *mira, int n_mira,
                                 const struct bp_pz_celda *z, const bp_pz_pieza *p, double ox, double oy, bp_pa_pol buf[2],
                                 const bp_pa_pol **t, int *coste) {
    const double cx = p->cx + ox, cy = p->cy + oy;
    const bp_pz_verts v = bp_pz_vertices(z->v, p);
    if (p->sector[0] >= 0 && q->n <= 8) {
        const double area = bp_pz_por_cuna(p, v, q, cx, cy, buf, t);
        *coste += BP_PA_COSTE_CUNA;
        if (area >= 0.0) return area;
    }
    if (C->n == 0) bp_pz_corte_hacer(q, signo, C);
    int cruza[BP_PA_MAXV];
    const int posibles = bp_pz_circulo(C, mira, mira ? n_mira : C->n, cx, cy, p->r2, cruza);
    *coste += BP_PA_COSTE_PIEZA;
    if (posibles < 0) return 0.0;
    if (posibles == 0 && !t) return p->area;
    *coste += BP_PA_COSTE_RECORTE;
    if (!t && p->n > BP_PZ_POCOS && posibles <= BP_PZ_CORTES_PIEZA) return bp_pz_comun_area(C, p, v, cx, cy, cruza, posibles);
    return bp_pz_recortada(C, v, p, cx, cy, cruza, posibles, buf, t);
}

/* bp_pz_integral con pocas piezas y un polígono que toca pocas celdas: cada pieza, en las celdas en las que su caja toca la
 * de q. Las cuentas y el coste son los mismos que celda a celda. */
static bool bp_pz_integral_pocas(const bp_pat_node *p, const bp_pa_pol *q, double area, const double c[4], double ox,
                                 double oy, double out[4], int *coste) {
    const struct bp_pz_celda *z = p->pa_piezas;
    double xs[BP_PZ_CELDAS], ys[BP_PZ_CELDAS];
    int nx = 0, ny = 0;
    for (double x = ox; p->bx0 + x < c[2] && nx < BP_PZ_CELDAS; x += p->xstep) xs[nx++] = x;
    for (double y = oy; p->by0 + y < c[3] && ny < BP_PZ_CELDAS; y += p->ystep) ys[ny++] = y;
    *coste += nx * ny * BP_PA_COSTE_CELDA;
    bp_pz_corte C;
    bp_pa_pol buf[2];
    C.n = 0;
    for (int i = 0; i < z->n; i++) {
        const bp_pz_pieza *pz = &z->piezas[i];
        for (int j = 0; j < ny; j++) {
            if (pz->caja[1] >= c[3] - ys[j] || pz->caja[3] <= c[1] - ys[j]) continue;
            for (int k = 0; k < nx; k++) {
                if (pz->caja[0] >= c[2] - xs[k] || pz->caja[2] <= c[0] - xs[k]) continue;
                const double w = bp_pz_comun(q, area, &C, NULL, 0, z, pz, xs[k], ys[j], buf, NULL, coste);
                if (w < 0.0) return false;
                for (int e = 0; e < 4; e++) out[e] += w * pz->cambio[e];
            }
        }
    }
    return true;
}

/* out += la integral en q, de área (con signo) area, de lo que cambian las piezas de todas las celdas que toca su caja c;
 * (ox, oy): origen de la primera menos el de la celda. A coste le suma lo que cuesta. false si alguna no cabe. */
static bool bp_pz_integral(const bp_pat_node *p, const bp_pa_pol *q, double area, const double c[4], double ox, double oy,
                           double out[4], int *coste) {
    const struct bp_pz_celda *z = p->pa_piezas;
    bp_pz_corte C;
    bp_pa_pol buf[2];
    int cruza[BP_PA_MAXV];
    C.n = 0;
    const double r2 = 0.25 * (p->xstep * p->xstep + p->ystep * p->ystep);
    const bool muchas = c[2] - c[0] > 1.5 * p->xstep || c[3] - c[1] > 1.5 * p->ystep;
    if (!muchas && z->n <= BP_PZ_POCAS) return bp_pz_integral_pocas(p, q, area, c, ox, oy, out, coste);
    for (double y = oy; p->by0 + y < c[3]; y += p->ystep) {
        for (double x = ox; p->bx0 + x < c[2]; x += p->xstep) {
            int n = 0; /* los lados que llegan a la celda, si son muchas */
            *coste += BP_PA_COSTE_CELDA;
            if (muchas) { /* la celda entera, dentro o fuera */
                if (C.n == 0) bp_pz_corte_hacer(q, area, &C);
                n = bp_pz_circulo(&C, NULL, C.n, p->bx0 + x + 0.5 * p->xstep, p->by0 + y + 0.5 * p->ystep, r2, cruza);
                if (n == 0) for (int k = 0; k < 4; k++) out[k] += z->suma[k];
                if (n <= 0) continue;
            }
            const double e[4] = {c[0] - x, c[1] - y, c[2] - x, c[3] - y};
            for (int j = 0; j < z->n_mixtas; j++) {
                const bp_pz_mixta *m = &z->mixtas[j];
                const bp_pz_pieza *pz = &z->piezas[m->p0];
                uint64_t bits[BP_PZ_MAX / 64];
                bp_pz_cerca(z, m, e, bits);
                for (int i = bp_pz_siguiente(bits, m->palabras); i >= 0; i = bp_pz_siguiente(bits, m->palabras)) {
                    if (pz[i].caja[0] >= e[2] || pz[i].caja[2] <= e[0] || pz[i].caja[1] >= e[3] || pz[i].caja[3] <= e[1]) {
                        continue;
                    }
                    const double w = bp_pz_comun(q, area, &C, muchas ? cruza : NULL, n, z, &pz[i], x, y, buf, NULL, coste);
                    if (w < 0.0) return false;
                    for (int k = 0; k < 4; k++) out[k] += w * pz[i].cambio[k];
                }
            }
        }
    }
    return true;
}

/* Dónde está el rectángulo de centro (u, v) y semilados (ru, rv) respecto a la pieza p: 1, dentro; 0, fuera; -1, a
 * medias o no se sabe. */
static int bp_pz_caja_en(const struct bp_pz_celda *z, const bp_pz_pieza *p, double u, double v, double ru, double rv) {
    if (p->caja[0] >= u + ru || p->caja[2] <= u - ru || p->caja[1] >= v + rv || p->caja[3] <= v - rv) return 0;
    const bp_pz_verts w = bp_pz_vertices(z->v, p);
    u -= p->cx;
    v -= p->cy;
    /* el rectángulo entero en el círculo de dentro o, sin tocarlo, fuera del que la contiene */
    const double lejos = (fabs(u) + ru) * (fabs(u) + ru) + (fabs(v) + rv) * (fabs(v) + rv);
    if (lejos < p->dentro * p->dentro) return 1;
    const double x = fmax(fabs(u) - ru, 0.0), y = fmax(fabs(v) - rv, 0.0);
    if (x * x + y * y > p->r2) return 0;
    if (p->n > BP_PZ_POCOS && p->dentro * p->dentro > 0.7 * p->r2) return -1; /* casi un círculo: no se mira más */
    int donde = 1;
    for (int k = 0; k < p->n; k++) {
        const double dx = w.x[k + 1] - w.x[k], dy = w.y[k + 1] - w.y[k];
        const double d = dx * (v - w.y[k]) - dy * (u - w.x[k]), r = fabs(dx) * rv + fabs(dy) * ru;
        if (d <= -r) return 0;
        if (d < r) donde = -1;
    }
    return donde;
}
