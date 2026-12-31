/* SPDX-License-Identifier: AGPL-3.0-only */
/* KP2_CEB (Kripta Studios, 2026-12-19): atajos para los recortes de C1. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). Idea adaptada de kret-pdf-engine, etiqueta arena-5f0974a (commit 5f0974a),
 * src/dibujo/bp_rast.c (bp_clip_shrink, clip_rows_heavy4_neon, clip_contains_px), (c) no0bie, AGPL-3.0-only:
 *  - si la cadena de un recorte queda a la izquierda de la parte viva de toda una franja y la otra a la derecha
 *    (con la x extrema de cada cadena en sus subfilas), ninguna fila de la franja cambia;
 *  - en los rellenos, las aristas que acabaron antes de la franja se saltan con una búsqueda binaria.
 * Diferencias con upstream: va dentro de las franjas de C1 (no un intervalo por fila aparte), sin NEON, compara
 * con la parte viva fraccionaria de cada subfila y toma las cadenas de subida y de bajada del recorte (c1_cadenas).
 * Exactitud: la decisión de franja sin cambios lleva un margen KP2_M (1e-3 px), muy por encima del redondeo de x
 * (double y luego float, < 1e-4 a 1000 px) y de las diferencias de contracción FMA entre esta evaluación y la de
 * los tramos; si no encaja (winding a la izquierda, subfilas sin arista, NaN), cada fila sigue su camino en C1.
 * Solo se incluye desde kripta_recortes_lote_franjas.inc bajo KRIPTA_KP2_CEB. */

#define KP2_M 1e-3

static inline double kp2_ex(const bp_edge *e, double ys) {
    return e->x0 + (ys - e->ymin) * e->dx_dy;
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

/* x mínima y máxima de la cadena c[0, n) (c1_cadenas) en las subfilas [ys0, ys1], desde la arista i (la primera que
 * acaba después de ys0): kp2_ex es monótona en ys, así que basta con los extremos de cada arista dentro del tramo.
 * false si alguna subfila del tramo queda sin arista o alguna x no es finita. */
static bool kp2_cadena_rango(const bp_edge *c, int n, int i, double ys0, double ys1, double *mn, double *mx) {
    if (i >= n || !(c[i].ymin <= ys0)) return false;
    double a = DBL_MAX, b = -DBL_MAX;
    for (;;) {
        const bp_edge *e = &c[i];
        double ye = bp_edge_ymax(e);
        double p = kp2_ex(e, ys0 > e->ymin ? ys0 : e->ymin), q = kp2_ex(e, ys1 < ye ? ys1 : ye);
        if (!(isfinite(p) && isfinite(q))) return false;
        a = c1_mind(a, c1_mind(p, q));
        b = c1_maxd(b, c1_maxd(p, q));
        if (ys1 < ye) break;
        if (++i >= n || !(c[i].ymin <= ye)) return false;
    }
    *mn = a;
    *mx = b;
    return true;
}

/* Franja entera [ya, yb) de un recorte con sus cadenas U y D desde las aristas iu e id (las primeras que acaban
 * después de la primera subfila): si una cadena queda a la izquierda de la parte viva de todas las filas y la otra a
 * la derecha, con el margen KP2_M, ninguna fila cambia. */
static bool kp2_franja_igual(const bp_c1_lote *l, const c1_op *o, const bp_edge *U, int nu, int iu, const bp_edge *D,
                             int nd, int id, int ya, int yb) {
    if (o->left_w) {
        for (int y = ya; y < yb; y++) {
            const int *lw = &o->left_w[(size_t)y * 4u];
            if (lw[0] | lw[1] | lw[2] | lw[3]) return false;
        }
    }
    double ys0 = (double)ya + 0.125, ys1 = (double)(yb - 1) + 0.875, umn, umx, dmn, dmx;
    if (!kp2_cadena_rango(U, nu, iu, ys0, ys1, &umn, &umx) || !kp2_cadena_rango(D, nd, id, ys0, ys1, &dmn, &dmx)) {
        return false;
    }
    float a = C1_VACIO, z = -C1_VACIO;
    for (int y = ya; y < yb; y++) {
        const c1_fila *f = &l->F[y];
        if (f->lx0 >= f->lx1) continue;
        a = c1_minf(a, c1_v4_min(c1_v4_de(f->xl)));
        z = c1_maxf(z, c1_v4_max(c1_v4_de(f->xr)));
    }
    if (!(a < z)) return true;
    double ia = (double)a - KP2_M, iz = (double)z + KP2_M;
    return (umx <= ia && dmn >= iz) || (dmx <= ia && umn >= iz);
}
