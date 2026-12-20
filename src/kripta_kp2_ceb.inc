/* SPDX-License-Identifier: AGPL-3.0-only */
/* KP2_CEB (Kripta Studios, 2026-12-19): atajos para los recortes de C1. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). Idea adaptada de kret-pdf-engine, etiqueta arena-5f0974a (commit 5f0974a),
 * src/bp_rast.c (bp_clip_shrink, clip_rows_heavy4_neon, clip_contains_px), (c) no0bie, AGPL-3.0-only:
 *  - con dos aristas activas de sentido contrario que cubren las cuatro subfilas, si la izquierda queda a la
 *    izquierda de la parte viva y la derecha a la derecha, la fila (o la franja entera) no cambia; si no, el tramo
 *    de cada subfila sale de las dos sin la lista general;
 *  - las aristas que acabaron antes de la franja se saltan con una búsqueda binaria.
 * Diferencias con upstream: va dentro de las franjas de C1 (no un intervalo por fila aparte), sin NEON, y compara
 * con la parte viva fraccionaria de cada subfila; el recorte en sí (área exacta en x) es de C1. Exactitud: las
 * decisiones de fila o franja sin cambios llevan un margen KP2_M (1e-3 px), muy por encima del redondeo de x
 * (double y luego float, < 1e-4 a 1000 px) y de las diferencias de contracción FMA entre esta evaluación y la de
 * los tramos; cualquier caso que no encaje (otro número de aristas, sentidos iguales, winding a la izquierda,
 * aristas que se cruzan, NaN) sigue por c1_subfilas.
 * Solo se incluye desde kripta_c1_rast.inc bajo KRIPTA_KP2_CEB. */

#define KP2_M 1e-3

static inline double kp2_ex(const bp_edge *e, double ys) {
    return e->x0 + (ys - e->ymin) * e->dx_dy;
}

/* Dos aristas de sentido contrario activas en todas las subfilas [ys0, ys1] y sin cruzarse: *L izquierda, *R
 * derecha, *pl = máximo de x de L y *qr = mínimo de x de R (aristas rectas: en los extremos); en le y re, las x de
 * L y de R en ys0 y en ys1. */
static inline bool kp2_par(const bp_edge *p, const bp_edge *q, double ys0, double ys1,
                           const bp_edge **L, const bp_edge **R, double *pl, double *qr, double *le, double *re) {
    if (bp_edge_dir(p) == bp_edge_dir(q)) return false;
    if (!(p->ymin <= ys0 && ys1 < bp_edge_ymax(p) && q->ymin <= ys0 && ys1 < bp_edge_ymax(q))) return false;
    double p0 = kp2_ex(p, ys0), p1 = kp2_ex(p, ys1), q0 = kp2_ex(q, ys0), q1 = kp2_ex(q, ys1);
    if (q0 < p0 && q1 < p1) {
        const bp_edge *e = p; p = q; q = e;
        double t = p0; p0 = q0; q0 = t;
        t = p1; p1 = q1; q1 = t;
    } else if (!(p0 < q0 && p1 < q1)) {
        return false;
    }
    *L = p; *R = q;
    *pl = p0 > p1 ? p0 : p1;
    *qr = q0 < q1 ? q0 : q1;
    le[0] = p0; le[1] = p1;
    re[0] = q0; re[1] = q1;
    return true;
}

/* Tramos de las cuatro subfilas con la arista izquierda en a[k] y la derecha en b[k], con los valores de
 * c1_subfilas: x en float, 0 si la izquierda queda a la izquierda de 0, w si la derecha queda a la derecha de w;
 * vacío si no queda nada. false (sin tocar cl ni cr) si en alguna no es a[k] < b[k]. */
static inline bool kp2_tramos(const double *a, const double *b, int w, float *cl, float *cr) {
    for (int k = 0; k < 4; k++) {
        if (!(a[k] < b[k])) return false;
    }
    const c1_v4 cero = c1_v4_todo(0.0f), vw = c1_v4_todo((float)w), vac = c1_v4_todo(C1_VACIO);
    c1_v4 fa = {(float)a[0], (float)a[1], (float)a[2], (float)a[3]};
    c1_v4 fb = {(float)b[0], (float)b[1], (float)b[2], (float)b[3]};
    /* Comparar ya en float da lo mismo que en double: el redondeo es monótono y 0 y w son exactos. */
    fa = c1_v4_sel(fa <= cero, cero, fa);
    fb = c1_v4_sel(fb < vw, fb, vw);
    c1_m4 v = fb > fa;
    fa = c1_v4_sel(v, fa, vac);
    fb = c1_v4_sel(v, fb, -vac);
    memcpy(cl, &fa, sizeof fa);
    memcpy(cr, &fb, sizeof fb);
    return true;
}

/* Recorte de la fila viva y con 2..8 aristas activas y sin left_w, con exactamente dos cortes de sentido contrario
 * en cada subfila. 1: la fila no cambia (dos aristas que cubren las cuatro subfilas, la izquierda a la izquierda de
 * toda la parte viva y la derecha a la derecha, con el margen KP2_M). 2: el tramo de cada subfila en [cl[k], cr[k])
 * (kp2_tramos); el lado que no corta la parte viva no se calcula y queda en 0 o w (no corta). 0: no encaja y la
 * fila va por c1_subfilas. */
static int kp2_subfilas(const c1_fila *f, const bp_edge *edges, const int *act, int act_len, int y, int w,
                        float *cl, float *cr) {
    static const double sub_off[4] = {0.125, 0.375, 0.625, 0.875};
    if (act_len < 2 || act_len > 8) return 0;
    const bp_edge *L, *R;
    double pl, qr, le[2], re[2];
    double a[4], b[4];
    if (act_len == 2 &&
        kp2_par(&edges[act[0]], &edges[act[1]], (double)y + 0.125, (double)y + 0.875, &L, &R, &pl, &qr, le, re)) {
        float hl = c1_v4_min(c1_v4_de(f->xl)), hr = c1_v4_max(c1_v4_de(f->xr));
        bool izq = pl > (double)hl - KP2_M, der = qr < (double)hr + KP2_M;
        if (!izq && !der) return 1;
        /* Las subfilas 0 y 3 ya están en le y re; el lado que no corta queda en 0 o w. */
        for (int k = 0; k < 4; k++) {
            a[k] = 0.0;
            b[k] = (double)w;
        }
        if (izq) {
            a[0] = le[0];
            a[1] = kp2_ex(L, (double)y + sub_off[1]);
            a[2] = kp2_ex(L, (double)y + sub_off[2]);
            a[3] = le[1];
        }
        if (der) {
            b[0] = re[0];
            b[1] = kp2_ex(R, (double)y + sub_off[1]);
            b[2] = kp2_ex(R, (double)y + sub_off[2]);
            b[3] = re[1];
        }
        return kp2_tramos(a, b, w, cl, cr) ? 2 : 0;
    }
    for (int k = 0; k < 4; k++) {
        double ys = (double)y + sub_off[k];
        double x[2];
        int d[2], n = 0;
        for (int i = 0; i < act_len; i++) {
            const bp_edge *e = &edges[act[i]];
            if (!(e->ymin <= ys && ys < bp_edge_ymax(e))) continue;
            if (n == 2) return 0;
            x[n] = kp2_ex(e, ys);
            d[n++] = bp_edge_dir(e);
        }
        if (n != 2 || d[0] == d[1]) return 0;
        bool orden = x[0] < x[1];
        a[k] = orden ? x[0] : x[1];
        b[k] = orden ? x[1] : x[0];   /* iguales o NaN: a[k] < b[k] falla en kp2_tramos */
    }
    return kp2_tramos(a, b, w, cl, cr) ? 2 : 0;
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
 * franja: si la izquierda queda a la izquierda de la parte viva de todas las filas y la derecha a la derecha,
 * ninguna fila cambia. */
static bool kp2_franja_igual(const bp_c1_lote *l, const c1_op *o, const bp_edge *p, const bp_edge *q,
                             int ya, int yb) {
    if (o->left_w) {
        for (int y = ya; y < yb; y++) {
            const int *lw = &o->left_w[(size_t)y * 4u];
            if (lw[0] | lw[1] | lw[2] | lw[3]) return false;
        }
    }
    const bp_edge *L, *R;
    double pl, qr, le[2], re[2];
    if (!kp2_par(p, q, (double)ya + 0.125, (double)(yb - 1) + 0.875, &L, &R, &pl, &qr, le, re)) return false;
    float a = C1_VACIO, z = -C1_VACIO;
    for (int y = ya; y < yb; y++) {
        const c1_fila *f = &l->F[y];
        if (f->lx0 >= f->lx1) continue;
        a = fminf(a, c1_v4_min(c1_v4_de(f->xl)));
        z = fmaxf(z, c1_v4_max(c1_v4_de(f->xr)));
    }
    if (!(a < z)) return true;
    return pl <= (double)a - KP2_M && qr >= (double)z + KP2_M;
}
