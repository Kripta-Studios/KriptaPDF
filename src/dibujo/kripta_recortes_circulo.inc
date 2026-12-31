/* SPDX-License-Identifier: AGPL-3.0-only */
/* C1 (Kripta Studios, 2026-12-22): recortes que son un círculo y descarte de operaciones por franja. Solo se incluye
 * desde kripta_recortes_lote_franjas.inc. Ideas de Teseo (render/fast/shrink: el recorte que contiene la caja de lo
 * vivo no cambia nada; un círculo escrito con Bézier da el tramo de cada subfila con una raíz); el código y la
 * demostración de que la curva es un círculo son propios. */

/* Lo que la curva puede apartarse del círculo, en píxeles. */
#define C1_CIRC_TOL 0.005

/* ¿Es la ruta de curvas q, con la matriz m, un círculo a menos de C1_CIRC_TOL px al que da una sola vuelta?
 * Centro: el de la circunferencia que pasa por tres uniones. De ahí en adelante es una cota, no un muestreo:
 *  - |B(t) - c|² es un polinomio de grado 6 y queda entre el menor y el mayor de sus coeficientes de Bernstein (los de
 *    las dos mitades de cada curva, que ajustan más); r es el centro del intervalo de radios;
 *  - la curva entera queda en ese anillo, así que todo punto de dentro tiene el mismo número de vueltas que el centro:
 *    si los puntos de control de cada curva están en un semiplano que no toca c, es el del polígono de las uniones, y
 *    se cuenta con los cortes de un rayo. Con una vuelta, dentro y fuera son los del círculo con las dos reglas. */
static bool c1_circulo(const bp_curvas *q, bp_mat m, double *pcx, double *pcy, double *pr) {
    int n = q->n;
    if (n < 3) return false;
    double x[3 * BP_CURVAS_MAX + 1], y[3 * BP_CURVAS_MAX + 1];
    for (int i = 0; i <= 3 * n; i++) {
        x[i] = BP_AFIN(m.a, q->p[i].x, m.c, q->p[i].y, m.e);
        y[i] = BP_AFIN(m.b, q->p[i].x, m.d, q->p[i].y, m.f);
    }
    int i1 = 3 * (n / 3), i2 = 3 * (2 * n / 3);
    double ux = x[i1] - x[0], uy = y[i1] - y[0], vx = x[i2] - x[0], vy = y[i2] - y[0];
    double det = 2.0 * (ux * vy - uy * vx), uu = ux * ux + uy * uy, vv = vx * vx + vy * vy;
    if (!(fabs(det) > 1e-9)) return false;
    double cx = x[0] + (vy * uu - uy * vv) / det, cy = y[0] + (ux * vv - vx * uu) / det;
    for (int i = 0; i <= 3 * n; i++) {
        x[i] -= cx;
        y[i] -= cy;
    }
    double lo = DBL_MAX, hi = 0.0;
    int vueltas = 0;
    for (int k = 0; k < n; k++) {
        const double *a = &x[3 * k], *b = &y[3 * k];
        double sx = a[0] + a[3], sy = b[0] + b[3];
        double c[7] = {
            a[0] * a[0] + b[0] * b[0],
            a[0] * a[1] + b[0] * b[1],
            (2.0 * (a[0] * a[2] + b[0] * b[2]) + 3.0 * (a[1] * a[1] + b[1] * b[1])) / 5.0,
            ((a[0] * a[3] + b[0] * b[3]) + 9.0 * (a[1] * a[2] + b[1] * b[2])) / 10.0,
            (2.0 * (a[1] * a[3] + b[1] * b[3]) + 3.0 * (a[2] * a[2] + b[2] * b[2])) / 5.0,
            a[2] * a[3] + b[2] * b[3],
            a[3] * a[3] + b[3] * b[3],
        };
        bool delante = true;
        for (int i = 0; i < 4; i++) delante &= a[i] * sx + b[i] * sy > 0.0;
        if (!delante) return false;
        /* De Casteljau en t = 1/2: c[0] de cada paso son los coeficientes de la primera mitad, y su último valor vivo,
         * los de la segunda. */
        for (int g = 6; g >= 0; g--) {
            lo = c1_mind(lo, c1_mind(c[0], c[g]));
            hi = c1_maxd(hi, c1_maxd(c[0], c[g]));
            for (int i = 0; i < g; i++) c[i] = 0.5 * (c[i] + c[i + 1]);
        }
        double giro = a[0] * b[3] - b[0] * a[3];
        if (b[0] <= 0.0 && b[3] > 0.0) vueltas += giro > 0.0;
        if (b[0] > 0.0 && b[3] <= 0.0) vueltas -= giro < 0.0;
    }
    /* El cierre recto de la última unión a la primera: como mucho C1_CIRC_TOL, y no baja del radio en más de la mitad. */
    double hx = x[0] - x[3 * n], hy = y[0] - y[3 * n], h2 = hx * hx + hy * hy;
    if (!(h2 <= C1_CIRC_TOL * C1_CIRC_TOL)) return false;
    double giro = x[3 * n] * y[0] - y[3 * n] * x[0];
    if (y[3 * n] <= 0.0 && y[0] > 0.0) vueltas += giro > 0.0;
    if (y[3 * n] > 0.0 && y[0] <= 0.0) vueltas -= giro < 0.0;
    if (vueltas != 1 && vueltas != -1) return false;
    double r0 = sqrt(lo) - 0.5 * sqrt(h2), r1 = sqrt(hi);
    if (!(r0 > 0.0 && r1 - r0 <= 2.0 * C1_CIRC_TOL)) return false;
    *pcx = cx;
    *pcy = cy;
    *pr = 0.5 * (r0 + r1);
    return true;
}
BP_X86_VERSION(bool, c1_circulo,
               (const bp_curvas *q, bp_mat m, double *pcx, double *pcy, double *pr),
               (q, m, pcx, pcy, pr))

/* La elipse de semiejes a y b, encogida KP2_M y el redondeo de c1_breve_contiene y c1_fila_circulos en float. Con
 * semiejes muy distintos encoger los dos lo mismo no basta, y no se usa. */
static void c1_breve_elipse(c1_breve *br, const bp_c1_lote *l, double cx, double cy, double a, double b) {
    double m = KP2_M + 5e-7 * (fabs(cx) + fabs(cy) + a + b + (double)l->w + (double)l->h);
    if (!(a > 2.0 * m && b > 2.0 * m && a > 0.05 * b && b > 0.05 * a)) return;
    br->clase = C1_BR_DENTRO;
    br->cx = (float)cx;
    br->cy = (float)cy;
    br->ix = (float)(1.0 / (a - m));
    br->iy = (float)(1.0 / (b - m));
}

/* Polígono de un solo tramo por subfila (c1_un_tramo): la elipse centrada en su caja, con la proporción de la caja, que
 * no corta ninguna de sus aristas (la recta de cada una queda fuera). Si todas dejan el centro al mismo lado, el
 * polígono le da la vuelta y lo que hay entre el centro y ellas está dentro. */
static void c1_breve_poligono(c1_breve *br, const bp_c1_lote *l, const bp_path *path, bp_mat ctm) {
    if (path->sub_len != 1) return;
    int cnt = BP_SUB_COUNT(&path->subs[0]);
    const bp_pt *p = path->pts + path->subs[0].start;
    double x0 = DBL_MAX, y0 = DBL_MAX, x1 = -DBL_MAX, y1 = -DBL_MAX;
    for (int i = 0; i < cnt; i++) {
        double x = BP_AFIN(ctm.a, p[i].x, ctm.c, p[i].y, ctm.e), y = BP_AFIN(ctm.b, p[i].x, ctm.d, p[i].y, ctm.f);
        x0 = c1_mind(x0, x);
        x1 = c1_maxd(x1, x);
        y0 = c1_mind(y0, y);
        y1 = c1_maxd(y1, y);
    }
    double a = 0.5 * (x1 - x0), b = 0.5 * (y1 - y0), cx = x0 + a, cy = y0 + b;
    if (!(a > 0.0 && b > 0.0 && a < 1e9 && b < 1e9 && fabs(cx) < 1e9 && fabs(cy) < 1e9)) return;
    /* En la escala en que la caja es [-1, 1]²: la menor distancia² del centro a la recta de una arista, num / den. */
    double num = 1.0, den = 1.0, ux = 0.0, uy = 0.0;
    int lado = 0;
    for (int i = 0; i <= cnt; i++) {
        const bp_pt *s = &p[i < cnt ? i : 0];
        double vx = (BP_AFIN(ctm.a, s->x, ctm.c, s->y, ctm.e) - cx) / a;
        double vy = (BP_AFIN(ctm.b, s->x, ctm.d, s->y, ctm.f) - cy) / b;
        double dx = vx - ux, dy = vy - uy, d2 = dx * dx + dy * dy, z = ux * vy - uy * vx;
        ux = vx;
        uy = vy;
        if (i == 0 || d2 == 0.0) continue;
        int de = z > 0.0 ? 1 : -1;
        if (z == 0.0 || (lado != 0 && de != lado)) return;
        lado = de;
        if (z * z * den < num * d2) {
            num = z * z;
            den = d2;
        }
    }
    double k = lado != 0 ? sqrt(num / den) : 0.0;
    c1_breve_elipse(br, l, cx, cy, k * a, k * b);
}

/* Caja de lo vivo en las filas [lo, hi): c[0], c[1] las x extremas de las subfilas; c[2], c[3], sus y. */
static void c1_caja_viva(const bp_c1_lote *l, int lo, int hi, float c[4]) {
    c1_v4 a = c1_v4_todo(C1_VACIO), b = -a;
    for (int y = lo; y < hi; y++) {
        const c1_fila *f = &l->F[y];
        if (f->lx0 >= f->lx1) continue;
        c1_v4 xl = c1_v4_de(f->xl), xr = c1_v4_de(f->xr);
        a = c1_v4_sel(xl < a, xl, a);
        b = c1_v4_sel(xr > b, xr, b);
    }
    c[0] = c1_v4_min(a);
    c[1] = c1_v4_max(b);
    c[2] = (float)lo + 0.125f;
    c[3] = (float)hi - 0.125f;
}

/* ¿Está la caja c (c1_caja_viva) en la elipse de br? Basta con la esquina más lejana. */
static inline bool c1_breve_contiene(const c1_breve *br, const float c[4]) {
    float dx = c1_maxf(br->cx - c[0], c[1] - br->cx) * br->ix, dy = c1_maxf(br->cy - c[2], c[3] - br->cy) * br->iy;
    return dx * dx + dy * dy <= 1.0f;
}

/* Un círculo de una racha y el color de la página que se pintó antes de él. */
typedef struct c1_aro {
    double cx, cy, r2;
    float ex, ey, ix, iy; /* la elipse de c1_breve; ix = 0: no la hay */
    float rgb[3];
    bool pintada; /* rgb vale; si no, el pendiente es el que tenía cada fila antes de la racha */
} c1_aro;
enum { C1_AROS = 64 };

/* Recorte de la fila viva y por los n círculos de A, uno tras otro. La subfila de altura ys corta el círculo en cx ± h,
 * con h² = r² - (ys - cy)²: el tramo que quedaría de sus dos aristas. Un círculo cuya elipse contiene las cuatro subfilas
 * no cambia nada. false si la fila no ha cambiado. */
static bool c1_fila_circulos(bp_c1_lote *l, int y, const c1_aro *A, int n) {
    const c1_v4 off = {0.125f, 0.375f, 0.625f, 0.875f}, uno = c1_v4_todo(1.0f), cero = c1_v4_todo(0.0f);
    const c1_v4 vw = c1_v4_todo((float)l->w), vac = c1_v4_todo(C1_VACIO);
    const c1_d2 o01 = {0.125, 0.375}, o23 = {0.625, 0.875};
    const float *antes = c1_pend(l, y);
    c1_fila *f = &l->F[y];
    const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
    c1_v4 xl = c1_v4_de(f->xl), xr = c1_v4_de(f->xr); /* las de f salvo al llamar a c1_fila_recorte_de */
    c1_v4 vano0 = c1_v4_todo((float)(f->lx0 + 1)), vano1 = c1_v4_todo((float)(f->lx1 - 1));
    bool cambio = false;
    for (int i = 0; i < n; i++) {
        const c1_aro *o = &A[i];
        if (o->ix != 0.0f) {
            c1_v4 dy = (((float)y - o->ey) + off) * o->iy, izq = (xl - o->ex) * o->ix, der = (xr - o->ex) * o->ix;
            c1_v4 q = uno - dy * dy;
            if (c1_m4_todos(((izq * izq <= q) & (der * der <= q)) | ~(xl < xr))) continue;
        }
        double yd = (double)y - o->cy;
        c1_d2 d01 = yd + o01, d23 = yd + o23;
        c1_d2 h01 = c1_d2_raiz((c1_d2){BP_SUMA(o->r2, -d01[0], d01[0]), BP_SUMA(o->r2, -d01[1], d01[1])});
        c1_d2 h23 = c1_d2_raiz((c1_d2){BP_SUMA(o->r2, -d23[0], d23[0]), BP_SUMA(o->r2, -d23[1], d23[1])});
        c1_v4 a = c1_v4_de_d2(o->cx - h01, o->cx - h23), b = c1_v4_de_d2(o->cx + h01, o->cx + h23);
        a = c1_v4_sel(a <= cero, cero, a);
        b = c1_v4_sel(b < vw, b, vw);
        c1_m4 v = b > a;
        const float *rgb = o->pintada ? o->rgb : antes;
        /* Lo corriente: las cuatro subfilas siguen vivas y el vano de la fila no cambia (c1_fila_recorte_de). */
        c1_v4 nl = c1_v4_sel(xl > a, xl, a), nr = c1_v4_sel(xr < b, xr, b);
        c1_m4 ml = nl != xl, mr = nr != xr;
        if (!c1_m4_alguno(ml | mr)) continue;
        if (c1_m4_todos(nl < nr) && !c1_m4_todos(nl >= vano0) && !c1_m4_todos(nr <= vano1) &&
            (f->nv == 0 || c1_huecos_dentro(l, y, nl, nr))) {
            if (rgb) {
                c1_v4 dif = c1_dif(rgb, f->m);
                c1_depositar_trozos(d, m, dif, xl, nl);
                c1_depositar_trozos(d, m, dif, nr, xr);
            }
            xl = nl;
            xr = nr;
            cambio = true;
            continue;
        }
        memcpy(f->xl, &xl, sizeof xl);
        memcpy(f->xr, &xr, sizeof xr);
        if (!c1_m4_alguno(v)) {
            c1_matar_fila_de(l, y, rgb);
            return true;
        }
        cambio |= c1_fila_recorte_de(l, y, c1_v4_sel(v, a, vac), c1_v4_sel(v, b, -vac), rgb);
        if (f->lx0 >= f->lx1) return true;
        xl = c1_v4_de(f->xl);
        xr = c1_v4_de(f->xr);
        vano0 = c1_v4_todo((float)(f->lx0 + 1));
        vano1 = c1_v4_todo((float)(f->lx1 - 1));
    }
    memcpy(f->xl, &xl, sizeof xl);
    memcpy(f->xr, &xr, sizeof xr);
    return cambio;
}

/* Racha de recortes circulares y rellenos de la página entera desde la operación *k, que es un círculo, sobre las filas
 * vivas [lo, hi) de una franja: hasta C1_AROS círculos que no contengan la caja viva (la de antes de la racha). Cada
 * fila los pasa todos antes que la siguiente: ninguna lee de otra, así que da lo mismo que ir operación a operación.
 * *pagina es el último relleno de la página sin apuntar en la franja, antes y después (NULL: la franja no es uniforme, y
 * la racha acaba en el primero). Deja en *k la última operación hecha. false si ninguna fila ha cambiado. */
static bool c1_franja_circulos(bp_c1_lote *l, int *k, int *pagina, const float viva[4], int lo, int hi) {
    c1_aro A[C1_AROS];
    int n = 0, i = *k, pag = pagina ? *pagina : -1;
    for (; i < l->xk1 && n < C1_AROS; i++) {
        const c1_breve *br = &l->x.br[i];
        if (br->clase == C1_BR_PAGINA && pagina) {
            pag = i;
            continue;
        }
        if (br->clase == C1_BR_DENTRO && c1_breve_contiene(br, viva)) continue;
        if (!br->circulo) break;
        const c1_op *o = &l->x.ops[i];
        c1_aro *a = &A[n++];
        *a = (c1_aro){.cx = o->cx, .cy = o->cy, .r2 = o->radio * o->radio, .pintada = pag >= 0};
        if (br->clase == C1_BR_DENTRO) {
            a->ex = br->cx;
            a->ey = br->cy;
            a->ix = br->ix;
            a->iy = br->iy;
        }
        if (pag >= 0) {
            const c1_op *p = &l->x.ops[pag];
            a->rgb[0] = p->r;
            a->rgb[1] = p->g;
            a->rgb[2] = p->b;
        }
    }
    *k = i - 1;
    if (pagina) *pagina = pag;
    bool cambio = false;
    for (int y = lo; y < hi; y++) {
        if (l->F[y].lx0 < l->F[y].lx1) cambio |= c1_fila_circulos(l, y, A, n);
    }
    return cambio;
}

/* ¿Cubre la página la ruta del relleno opaco o, con cuatro vértices (y quizá el primero repetido), uno más allá de cada
 * esquina y en orden? Cada lado tiene entonces sus dos vértices al otro lado del mismo borde: el contorno no entra en la
 * página y le da una vuelta. No hace falta que los lados sean paralelos a los ejes, así que da igual cómo haya redondeado
 * el compilador cada vértice. K0 sobrescribe todos los píxeles: a la cobertura le puede faltar lo que C1_PAG_M, y sigue
 * por encima de 0,9999. */
#define C1_PAG_M 1e-6
static inline bool c1_ruta_cubre(const c1_op *o, const bp_path *path, const double g[4], double m);
static bool c1_ruta_pagina(const bp_c1_lote *l, const c1_op *o, const bp_path *path) {
    const double g[4] = {(double)o->vx0, 0.0, fmax((double)l->w, (double)o->vx1), (double)l->h}; /* vx0 <= 0 */
    return c1_ruta_cubre(o, path, g, C1_PAG_M);
}

/* Lo mismo con la caja g = [x0, y0, x1, y1) y el margen m. */
static inline bool c1_ruta_cubre(const c1_op *o, const bp_path *path, const double g[4], double m) {
    if (o->bm != BP_BM_NORMAL || !(o->a >= 0.99995f) || path->sub_len != 1) return false;
    const bp_pt *p = path->pts + path->subs[0].start;
    int n = BP_SUB_COUNT(&path->subs[0]);
    if (n == 5 && p[4].x == p[0].x && p[4].y == p[0].y) n = 4;
    if (n != 4) return false;
    int esq[4]; /* bit 0: a la derecha de la página (si no, a la izquierda); bit 1: por debajo (si no, por encima) */
    for (int i = 0; i < 4; i++) {
        double x = BP_AFIN(o->ctm.a, p[i].x, o->ctm.c, p[i].y, o->ctm.e);
        double y = BP_AFIN(o->ctm.b, p[i].x, o->ctm.d, p[i].y, o->ctm.f);
        bool der = x >= g[2] - m, aba = y >= g[3] - m;
        if (!(der || x <= g[0] + m) || !(aba || y <= g[1] + m)) return false;
        esq[i] = (der ? 1 : 0) | (aba ? 2 : 0);
    }
    /* Esquinas seguidas: cambia un solo bit, y no el mismo dos veces. */
    int d = esq[0] ^ esq[1];
    return (d == 1 || d == 2) && (esq[1] ^ esq[2]) == 3 - d && (esq[2] ^ esq[3]) == d;
}

/* El relleno o, que cubre todo lo vivo de la franja uniforme b, queda pendiente en ella. */
static inline void c1_banda_pendiente(c1_banda *b, const c1_op *o) {
    b->rgb[0] = o->r;
    b->rgb[1] = o->g;
    b->rgb[2] = o->b;
    b->bseq = o->seq;
}
