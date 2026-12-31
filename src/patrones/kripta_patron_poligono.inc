/* SPDX-License-Identifier: AGPL-3.0-only */
/* Polígonos convexos de la media por área (Kripta Studios, 2026-12-23). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * src/patrones/kripta_patron_media_area.inc lo incluye dos veces: con BP_PA_N(x) y BP_PA_N_VERT vértices para los patrones que solo
 * tienen rectángulos y para los demás, que necesitan más sitio. */

typedef struct {
    int n;
    double x[BP_PA_N_VERT], y[BP_PA_N_VERT];
} BP_PA_N(pol);

static inline void BP_PA_N(caja)(const BP_PA_N(pol) *q, double c[4]) {
    c[0] = c[2] = q->x[0];
    c[1] = c[3] = q->y[0];
    for (int k = 1; k < q->n; k++) {
        c[0] = fmin(c[0], q->x[k]); c[2] = fmax(c[2], q->x[k]);
        c[1] = fmin(c[1], q->y[k]); c[3] = fmax(c[3], q->y[k]);
    }
}

/* El área de q, positiva si va en sentido positivo. El primer vértice como origen evita restar dos productos del tamaño de
 * las coordenadas al cuadrado cuando se mide una pieza pequeña y lejana. */
static double BP_PA_N(area)(const BP_PA_N(pol) *q) {
    double s = 0.0;
    for (int i = 2; i < q->n; i++) {
        const double ax = q->x[i - 1] - q->x[0], ay = q->y[i - 1] - q->y[0];
        const double bx = q->x[i] - q->x[0], by = q->y[i] - q->y[0];
        s += ax * by - bx * ay;
    }
    return 0.5 * s;
}

/* Parte q por la recta eje = c (eje y si eje_y): lo que queda en eje <= c va a lo, lo de eje >= c, a hi. */
static void BP_PA_N(partir)(const BP_PA_N(pol) *q, bool eje_y, double c, BP_PA_N(pol) *lo, BP_PA_N(pol) *hi) {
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

static inline void BP_PA_N(copiar)(BP_PA_N(pol) *d, const BP_PA_N(pol) *q, double dx, double dy) {
    d->n = q->n;
    for (int k = 0; k < q->n; k++) {
        d->x[k] = q->x[k] + dx;
        d->y[k] = q->y[k] + dy;
    }
}
