/* SPDX-License-Identifier: AGPL-3.0-only */
/* KP2_CEB (Kripta Studios, kret_port2, 2026-12-19): fila barata para los recortes de C1. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). Idea adaptada de kret-pdf-engine, etiqueta arena-5f0974a (commit 5f0974a),
 * src/bp_rast.c (bp_clip_shrink, clip_rows_heavy4_neon, clip_contains_px), (c) no0bie, AGPL-3.0-only:
 *  - con dos aristas activas de sentido contrario que cubren las cuatro subfilas, si la izquierda queda a la
 *    izquierda de todo lo vivo y la derecha a la derecha, la fila (o la franja entera) no cambia;
 *  - si solo entran como mucho un píxel en cada extremo, solo se evalúan los dos píxeles del borde.
 * Diferencias con upstream: va dentro de las franjas de C1 (no un intervalo por fila aparte), no usa NEON ni la
 * suma aproximada en float de upstream, y no supone nada que no se compruebe. Exactitud (igual bit a bit a C1,
 * y C1 a K0):
 *  - las decisiones geométricas llevan un margen KP2_M (1e-3 px), muy por encima del redondeo de x (double y luego
 *    float, < 1e-4 a 1000 px) y de las diferencias de contracción FMA entre esta evaluación y la de c1_tramos;
 *  - la suma de cada píxel del borde se rehace con los mismos términos que pone c1_tramos (x guardada en float, la
 *    parte (ix0 + 1) - sx0 o sx1 - ix1 en double y luego float, o 1.0f) y en el mismo orden de subfilas, con la
 *    misma barrera que c1_suma; además, si la suma queda a menos de 1e-3 de 2, se va por el camino de siempre;
 *  - cualquier caso que no encaje (más o menos de dos aristas, sentidos iguales, winding a la izquierda, aristas
 *    que se cruzan, NaN) devuelve false y la fila sigue por c1_tramos + c1_fila_recorte.
 * Solo se incluye desde kripta_c1_rast.inc bajo KRIPTA_KP2_CEB. */

#define KP2_M 1e-3

static inline double kp2_ex(const bp_edge *e, double ys) {
    return e->x0 + (ys - e->ymin) * e->dx_dy;
}

/* Dos aristas de sentido contrario activas en todas las subfilas [ys0, ys1] y sin cruzarse: *L izquierda, *R
 * derecha, *pl = máximo de x de L y *qr = mínimo de x de R (aristas rectas: en los extremos). */
static inline bool kp2_par(const bp_edge *p, const bp_edge *q, double ys0, double ys1,
                           const bp_edge **L, const bp_edge **R, double *pl, double *qr) {
    if (bp_edge_dir(p) == bp_edge_dir(q)) return false;
    if (!(p->ymin <= ys0 && ys1 < bp_edge_ymax(p) && q->ymin <= ys0 && ys1 < bp_edge_ymax(q))) return false;
    double p0 = kp2_ex(p, ys0), p1 = kp2_ex(p, ys1), q0 = kp2_ex(q, ys0), q1 = kp2_ex(q, ys1);
    if (p0 < q0 && p1 < q1) {
        *L = p; *R = q;
        *pl = p0 > p1 ? p0 : p1;
        *qr = q0 < q1 ? q0 : q1;
        return true;
    }
    if (q0 < p0 && q1 < p1) {
        *L = q; *R = p;
        *pl = q0 > q1 ? q0 : q1;
        *qr = p0 < p1 ? p0 : p1;
        return true;
    }
    return false;
}

/* Término de c1_tramos para el píxel a (borde izquierdo) en una subfila, con la arista izquierda en ex; < 0: no
 * encaja. ex <= 0: K0 la cuenta como winding y el tramo empieza en 0 (1.0f en el píxel 0 y en los demás). */
static inline float kp2_ta(double ex, int a) {
    if (ex <= 0.0) return 1.0f;
    float xf = (float)ex;
    double sx0 = (double)xf;
    double fl = floor(sx0);
    if (fl < (double)a) return 1.0f;
    if (fl > (double)a) return -1.0f;
    return (float)((double)(a + 1) - sx0);
}

/* Lo mismo para el píxel b1 (borde derecho) con la arista derecha en ex. ex >= w: K0 no la anota y el tramo
 * llega a w (1.0f). */
static inline float kp2_tb(double ex, int b1, int w) {
    if (!(ex < (double)w)) return 1.0f;
    float xf = (float)ex;
    double sx1 = (double)xf > (double)w ? (double)w : (double)xf;
    double fl = floor(sx1);
    if (fl > (double)b1) return 1.0f;
    if (fl < (double)b1) return -1.0f;
    return (float)(sx1 - fl);
}

static inline float kp2_suma4(const float t[4]) {
    float s = 0.0f;
    for (int k = 0; k < 4; k++) {
        s += t[k];
        C1_OPACO(s);
    }
    return s;
}

/* Recorte de la fila viva y con act_len (2..8) aristas activas y sin left_w (como clip_row_fastgen de upstream):
 * en cada subfila tiene que haber exactamente dos cortes, de sentido contrario. true: hecho, con el mismo efecto
 * que c1_tramos + c1_fila_recorte; false: no encaja y la fila va por el camino de siempre (sin haber tocado nada). */
static bool kp2_fila(bp_c1_lote *l, const bp_edge *edges, const int *act, int act_len, int y) {
    static const double sub_off[4] = {0.125, 0.375, 0.625, 0.875};
    if (act_len < 2 || act_len > 8) return false;
    double lk[4], rk[4], pl = -1e300, qr = 1e300;
    int a = l->F[y].lx0, b = l->F[y].lx1;
    const bp_edge *L2, *R2;
    if (act_len == 2 && kp2_par(&edges[act[0]], &edges[act[1]], (double)y + 0.125, (double)y + 0.875, &L2, &R2, &pl, &qr)) {
        /* Dos aristas rectas que cubren la fila: los extremos dan el máximo y el mínimo (el redondeo de las subfilas
         * intermedias, < 1e-12, queda dentro del margen). */
        if (pl <= (double)a - KP2_M && qr >= (double)b + KP2_M) return true;
        for (int k = 0; k < 4; k++) {
            double ys = (double)y + sub_off[k];
            lk[k] = kp2_ex(L2, ys);
            rk[k] = kp2_ex(R2, ys);
        }
    } else for (int k = 0; k < 4; k++) {
        double ys = (double)y + sub_off[k];
        double x[2];
        int d[2], n = 0;
        for (int i = 0; i < act_len; i++) {
            const bp_edge *e = &edges[act[i]];
            if (!(e->ymin <= ys && ys < bp_edge_ymax(e))) continue;
            if (n == 2) return false;
            x[n] = kp2_ex(e, ys);
            d[n++] = bp_edge_dir(e);
        }
        if (n != 2 || d[0] == d[1]) return false;
        if (x[0] < x[1]) { lk[k] = x[0]; rk[k] = x[1]; }
        else if (x[1] < x[0]) { lk[k] = x[1]; rk[k] = x[0]; }
        else return false;   /* iguales o NaN */
        if (lk[k] > pl) pl = lk[k];
        if (rk[k] < qr) qr = rk[k];
    }
    if (pl <= (double)a - KP2_M && qr >= (double)b + KP2_M) return true;   /* todo lo vivo suma 4: no cambia */
    if (b - a < 3 || !(pl <= (double)(a + 1) - KP2_M) || !(qr >= (double)(b - 1) + KP2_M)) return false;
    /* (a, b - 1) recibe 1.0f en las cuatro subfilas (suma 4, se queda); solo a y b - 1 pueden morir. */
    float ta[4], tb[4];
    for (int k = 0; k < 4; k++) {
        ta[k] = kp2_ta(lk[k], a);
        tb[k] = kp2_tb(rk[k], b - 1, l->w);
        if (ta[k] < 0.0f || tb[k] < 0.0f) return false;
    }
    float sa = kp2_suma4(ta), sb = kp2_suma4(tb);
    if (fabsf(sa - 2.0f) < 1e-3f || fabsf(sb - 2.0f) < 1e-3f) return false;
    bool ka = sa * 0.25f < 0.5f, kb = sb * 0.25f < 0.5f;
    if (!ka && !kb) return true;
    if (ka) c1_matar(l, y, a, a + 1);
    if (kb) c1_matar(l, y, b - 1, b);
    const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    int prim = a, ult = b;
    while (prim < ult && !m[prim]) prim++;
    while (ult > prim && !m[ult - 1]) ult--;
    if (prim >= ult) prim = ult = 0;
    l->F[y].lx0 = prim;
    l->F[y].lx1 = ult;
    return true;
}

/* Primera arista que puede estar activa en la fila ya: las aristas van por ymin; ninguna mide más de hmax de alto
 * (fase A), así que las de ymin < ya - hmax - 1 acabaron antes de ya. 0 si no se sabe. */
static int kp2_primera(const bp_edge *edges, int ne, float hmax, int ya) {
    if (!(hmax > 0.0f)) return 0;
    double lim = (double)ya - (double)hmax - 1.0;
    int lo = 0, hi = ne;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if ((double)edges[mid].ymin < lim) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* Fase A: alto máximo de las aristas (0 si hay alguno que no es finito). */
static float kp2_hmax(const bp_edge *edges, int ne) {
    float h = 0.0f;
    for (int i = 0; i < ne; i++) {
        float d = bp_edge_ymax(&edges[i]) - edges[i].ymin;
        if (!(d >= 0.0f && d < 1e30f)) return 0.0f;
        if (d > h) h = d;
    }
    return h;
}

/* Franja entera [ya, yb) de un recorte con exactamente dos aristas activas (act) y ninguna que entre en la
 * franja: si la izquierda queda a la izquierda de todos los vanos vivos y la derecha a la derecha, ninguna fila
 * cambia (todo lo vivo suma 4 en c1_tramos). */
static bool kp2_franja_igual(const bp_c1_lote *l, const c1_op *o, const bp_edge *p, const bp_edge *q,
                             int ya, int yb) {
    if (o->left_w) {
        for (int y = ya; y < yb; y++) {
            const int *lw = &o->left_w[(size_t)y * 4u];
            if (lw[0] | lw[1] | lw[2] | lw[3]) return false;
        }
    }
    const bp_edge *L, *R;
    double pl, qr;
    if (!kp2_par(p, q, (double)ya + 0.125, (double)(yb - 1) + 0.875, &L, &R, &pl, &qr)) return false;
    int a = l->w, z = 0;
    for (int y = ya; y < yb; y++) {
        const c1_fila *f = &l->F[y];
        if (f->lx0 >= f->lx1) continue;
        if (f->lx0 < a) a = f->lx0;
        if (f->lx1 > z) z = f->lx1;
    }
    if (a >= z) return true;
    return pl <= (double)a - KP2_M && qr >= (double)z + KP2_M;
}
