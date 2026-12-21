/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del aplanado de cúbicas, bp_path_cubic (Kripta Studios), compilado como el motor:
 *  1. Error: en curvas al azar (con bucles y cúspides), arcos de círculo y curvas con controles repetidos, ningún
 *     punto de la curva (muestreo denso en long double) dista de la poligonal más que la tolerancia, salvo si llegó
 *     al tope de tramos.
 *  2. Monotonía: en cada eje en que el polígono de control es monótono, los vértices también lo son.
 *  3. Sentido: la misma curva recorrida al revés da exactamente los mismos puntos en orden inverso.
 *  4. Bézier rectas (controles en los extremos, como c, v e y): un solo tramo, exactamente hasta P3.
 *  5. Coordenadas no finitas: un tramo; curvas enormes: no más de BP_CUBICA_MAX_TRAMOS.
 * Sale con 0 si todo va bien. */
#include "bp_internal.h"

static unsigned long long semilla = 0x9e3779b97f4a7c15ULL;

static double azar(void) {
    semilla = semilla * 6364136223846793005ULL + 1442695040888963407ULL;
    return (double)(semilla >> 11) / 9007199254740992.0;
}

/* Aplana c[0..7] (P0..P3) con tolerancia f: deja los vértices (P0 incluido) en q y devuelve cuántos tramos. */
static int aplanar(const double *c, double f, bp_pt *q, int cap) {
    bp_path p;
    bp_path_init(&p);
    bp_path_move(&p, c[0], c[1]);
    bp_path_cubic(&p, c[2], c[3], c[4], c[5], c[6], c[7], f);
    int n = p.pt_len - 1;
    if (n >= cap) n = -1;
    else memcpy(q, p.pts, (size_t)p.pt_len * sizeof(bp_pt));
    bp_path_free(&p);
    return n;
}

static double dist_tramo(long double px, long double py, bp_pt a, bp_pt b) {
    long double dx = (long double)b.x - a.x, dy = (long double)b.y - a.y, l2 = dx * dx + dy * dy, t = 0.0L;
    if (l2 > 0.0L) {
        t = ((px - a.x) * dx + (py - a.y) * dy) / l2;
        t = t < 0.0L ? 0.0L : (t > 1.0L ? 1.0L : t);
    }
    long double ex = a.x + t * dx - px, ey = a.y + t * dy - py;
    return (double)sqrtl(ex * ex + ey * ey);
}

/* Distancia máxima de la curva a la poligonal q[0..n]. */
static double error_max(const double *c, const bp_pt *q, int n) {
    double peor = 0.0;
    for (int k = 0; k <= 1000; k++) {
        long double t = k / 1000.0L, s = 1.0L - t;
        long double x = s * s * s * c[0] + 3 * s * s * t * c[2] + 3 * s * t * t * c[4] + t * t * t * c[6];
        long double y = s * s * s * c[1] + 3 * s * s * t * c[3] + 3 * s * t * t * c[5] + t * t * t * c[7];
        double b = INFINITY;
        for (int i = 0; i < n; i++) {
            double d = dist_tramo(x, y, q[i], q[i + 1]);
            if (d < b) b = d;
        }
        if (b > peor) peor = b;
    }
    return peor;
}

static bool monotona(const double *c, const bp_pt *q, int n, int eje) {
    double v[4] = {c[eje], c[2 + eje], c[4 + eje], c[6 + eje]};
    bool sube = v[0] <= v[1] && v[1] <= v[2] && v[2] <= v[3];
    bool baja = v[0] >= v[1] && v[1] >= v[2] && v[2] >= v[3];
    for (int i = 0; i < n; i++) {
        double a = eje ? q[i].y : q[i].x, b = eje ? q[i + 1].y : q[i + 1].x;
        if ((sube && b < a) || (baja && b > a)) return false;
    }
    return true;
}

static void arco(double cx, double cy, double r, double a0, double a1, double *c) {
    double k = 4.0 / 3.0 * tan((a1 - a0) / 4.0) * r;
    c[0] = cx + r * cos(a0);
    c[1] = cy + r * sin(a0);
    c[6] = cx + r * cos(a1);
    c[7] = cy + r * sin(a1);
    c[2] = c[0] - k * sin(a0);
    c[3] = c[1] + k * cos(a0);
    c[4] = c[6] + k * sin(a1);
    c[5] = c[7] - k * cos(a1);
}

enum { CAP = BP_CUBICA_MAX_TRAMOS + 2 };

int main(void) {
    static bp_pt a[CAP], b[CAP];
    int fallos = 0;
    for (int it = 0; it < 4000; it++) {
        double c[8], r[8];
        double f = (it % 3 == 0) ? 0.05 : (it % 3 == 1 ? 0.25 : 1e-3);
        switch (it % 5) {
        case 0:
            arco(500.0 * azar(), 500.0 * azar(), 0.5 + 800.0 * azar(), 7.0 * azar(), 7.0 * azar(), c);
            break;
        case 1: /* coordenadas en cuartos de unidad: muchos empates entre controles */
            for (int i = 0; i < 8; i++) c[i] = floor(azar() * 400.0) / 4.0;
            break;
        case 2: /* controles repetidos: cúspides */
            for (int i = 0; i < 4; i++) c[i] = 300.0 * azar();
            c[4] = c[2];
            c[5] = c[3];
            c[6] = 300.0 * azar();
            c[7] = 300.0 * azar();
            break;
        default:
            for (int i = 0; i < 8; i++) c[i] = 300.0 * azar();
            break;
        }
        for (int i = 0; i < 4; i++) {
            r[2 * i] = c[6 - 2 * i];
            r[2 * i + 1] = c[7 - 2 * i];
        }
        int na = aplanar(c, f, a, CAP), nb = aplanar(r, f, b, CAP);
        if (na < 1 || nb != na) {
            printf("curva %d: %d y %d tramos\n", it, na, nb);
            fallos++;
            continue;
        }
        for (int i = 0; i <= na; i++) {
            if (a[i].x != b[na - i].x || a[i].y != b[na - i].y) {
                printf("curva %d: al revés, el vértice %d cambia\n", it, i);
                fallos++;
                break;
            }
        }
        if (a[na].x != c[6] || a[na].y != c[7]) {
            printf("curva %d: no acaba en P3\n", it);
            fallos++;
        }
        if (!monotona(c, a, na, 0) || !monotona(c, a, na, 1)) {
            printf("curva %d: vértices no monótonos\n", it);
            fallos++;
        }
        double e = error_max(c, a, na);
        if (na < BP_CUBICA_MAX_TRAMOS && e > f * (1.0 + 1e-9) + 1e-12) {
            printf("curva %d: error %.6g con tolerancia %.6g\n", it, e, f);
            fallos++;
        }
    }
    /* Bézier rectas, como las escriben c, v e y */
    for (int it = 0; it < 1000; it++) {
        double x0 = 1000.0 * azar(), y0 = 1000.0 * azar(), x3 = 1000.0 * azar(), y3 = 1000.0 * azar();
        const double cs[3][8] = {{x0, y0, x0, y0, x3, y3, x3, y3},
                                 {x0, y0, x0, y0, x3, y3, x3, y3},
                                 {x0, y0, x0, y0, x0, y0, x3, y3}};
        for (int k = 0; k < 3; k++) {
            int n = aplanar(cs[k], 1e-6, a, CAP);
            if (n != 1 || a[1].x != x3 || a[1].y != y3) {
                printf("recta %d/%d: %d tramos\n", it, k, n);
                fallos++;
            }
        }
    }
    /* no finitas y enormes */
    const double raras[4][8] = {{NAN, 0, 1, 1, 2, 2, 3, 3},
                                {0, 0, INFINITY, 0, 1, 1, 2, 2},
                                {0, 0, 1e300, 1e300, -1e300, 1e300, 5, 5},
                                {0, 0, 1e9, 0, 1e9, 1e9, 0, 1e9}};
    for (int k = 0; k < 4; k++) {
        int n = aplanar(raras[k], 0.05, a, CAP);
        bool ok = k < 3 ? n == 1 : (n >= 1 && n <= BP_CUBICA_MAX_TRAMOS);
        if (!ok) {
            printf("rara %d: %d tramos\n", k, n);
            fallos++;
        }
    }
    printf("aplanado: %d fallos\n", fallos);
    return fallos ? 1 : 0;
}
