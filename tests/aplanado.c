/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del aplanado de cúbicas, bp_path_cubic (Kripta Studios), compilado como el motor:
 *  1. Error: en curvas al azar (con bucles y cúspides), arcos de círculo y curvas con controles repetidos, ningún
 *     punto de la curva (muestreo denso en long double) dista de la poligonal más que la tolerancia, salvo si llegó
 *     al tope de tramos.
 *  2. Monotonía: en cada eje en que el polígono de control es monótono, los vértices también lo son.
 *  3. Sentido: la misma curva recorrida al revés da exactamente los mismos puntos en orden inverso.
 *  4. Bézier rectas (controles en los extremos, como c, v e y): un solo tramo, exactamente hasta P3.
 *  5. Coordenadas no finitas: un tramo; curvas enormes: no más de BP_CUBICA_MAX_TRAMOS.
 *  6. bp_path_cubic_area (contornos de glifos), en curvas de unos píxeles: con un tramo, devuelve exactamente el
 *     área entre la curva y la cuerda; con más, en arcos de hasta un cuarto de vuelta y en cuadráticas (las de
 *     TrueType) el polígono encierra con la cuerda el área de la curva: con 2 o 3 tramos, en que bp_path_cubic no
 *     corrige nada, error de área a lo sumo 1/10 del suyo más f·cuerda/24, y con más, nunca mayor; en toda curva se
 *     aparta de ella menos de dos tolerancias y da los mismos puntos al revés (y el área devuelta, cambiada de
 *     signo), y una Bézier recta sigue siendo un tramo, sin área (salvo redondeo).
 *  7. Vista (bp_vista): con los puntos de control dentro de su caja, los mismos vértices que sin ella; en curvas al
 *     azar que salen de la caja (con CTM giradas y escaladas), los vértices son un subconjunto de los de sin vista,
 *     en el mismo orden, y el número de vueltas del polígono cerrado con la cuerda es el mismo en una rejilla de
 *     puntos de la caja; al revés, los mismos puntos; y una curva con controles a un millón de unidades que solo
 *     cruza la caja no pasa de 16 tramos.
 *  8. bp_path_grow_pts: una ruta que ya pasa del tope de puntos (aquí, sin memoria detrás) no crece, sin desbordar
 *     la capacidad en int.
 * Sale con 0 si todo va bien. */
#include "bp_internal.h"

static unsigned long long semilla = 0x9e3779b97f4a7c15ULL;

static double azar(void) {
    semilla = semilla * 6364136223846793005ULL + 1442695040888963407ULL;
    return (double)(semilla >> 11) / 9007199254740992.0;
}

/* Aplana c[0..7] (P0..P3) con tolerancia f (con bp_path_cubic_area si `resto`, que recibe lo que devuelve): deja
 * los vértices (P0 incluido) en q y devuelve cuántos tramos. */
static int aplanar_con(const double *c, double f, bp_pt *q, int cap, double *resto) {
    bp_path p;
    bp_path_init(&p);
    bp_path_move(&p, c[0], c[1]);
    if (resto) *resto = bp_path_cubic_area(&p, c[2], c[3], c[4], c[5], c[6], c[7], f);
    else bp_path_cubic(&p, c[2], c[3], c[4], c[5], c[6], c[7], f, NULL);
    int n = p.pt_len - 1;
    if (n >= cap) n = -1;
    else memcpy(q, p.pts, (size_t)p.pt_len * sizeof(bp_pt));
    bp_path_free(&p);
    return n;
}

static int aplanar(const double *c, double f, bp_pt *q, int cap) { return aplanar_con(c, f, q, cap, NULL); }

/* Como aplanar, con la vista v. */
static int aplanar_vista(const double *c, double f, const bp_vista *v, bp_pt *q, int cap) {
    bp_path p;
    bp_path_init(&p);
    bp_path_move(&p, c[0], c[1]);
    bp_path_cubic(&p, c[2], c[3], c[4], c[5], c[6], c[7], f, v);
    int n = p.pt_len - 1;
    if (n >= cap) n = -1;
    else memcpy(q, p.pts, (size_t)p.pt_len * sizeof(bp_pt));
    bp_path_free(&p);
    return n;
}

/* Número de vueltas del polígono cerrado q[0..n] (con la matriz m) alrededor de (x, y) del dispositivo. */
static int vueltas(const bp_pt *q, int n, bp_mat m, double x, double y) {
    int w = 0;
    for (int i = 0; i <= n; i++) {
        double ax, ay, bx, by;
        bp_mat_apply(m, q[i].x, q[i].y, &ax, &ay);
        bp_mat_apply(m, q[i < n ? i + 1 : 0].x, q[i < n ? i + 1 : 0].y, &bx, &by);
        double cr = (bx - ax) * (y - ay) - (by - ay) * (x - ax);
        if (ay <= y && by > y && cr > 0) w++;
        if (ay > y && by <= y && cr < 0) w--;
    }
    return w;
}

/* Área con signo entre la poligonal q[0..n] y la cuerda que la cierra. */
static double area_poligono(const bp_pt *q, int n) {
    long double s = 0.0L;
    for (int i = 0; i <= n; i++) {
        const bp_pt *u = &q[i], *v = &q[i < n ? i + 1 : 0];
        s += (long double)u->x * v->y - (long double)v->x * u->y;
    }
    return (double)(s / 2.0L);
}

/* Área con signo entre la curva y su cuerda, con muestreo denso en long double. */
static double area_curva(const double *c) {
    long double s = 0.0L, px = c[0], py = c[1];
    for (int k = 1; k <= 20000; k++) {
        long double t = k / 20000.0L, u = 1.0L - t;
        long double x = u * u * u * c[0] + 3 * u * u * t * c[2] + 3 * u * t * t * c[4] + t * t * t * c[6];
        long double y = u * u * u * c[1] + 3 * u * u * t * c[3] + 3 * u * t * t * c[5] + t * t * t * c[7];
        s += px * y - x * py;
        px = x;
        py = y;
    }
    s += px * c[1] - (long double)c[0] * py;
    return (double)(s / 2.0L);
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
    /* bp_path_cubic_area: curvas de 0,05 a 3 unidades (glifos de unos píxeles) y tolerancia 0,06 */
    for (int it = 0; it < 4000; it++) {
        double c[8], r[8], f = 0.06, e = 0.05 + 3.0 * azar();
        if (it % 3 == 0) { /* arcos de hasta un cuarto de vuelta, como los de las fuentes (puntos en los extremos) */
            double a0 = 7.0 * azar();
            arco(10.0 * azar(), 10.0 * azar(), e, a0, a0 + 1.5707963 * (2.0 * azar() - 1.0), c);
        } else if (it % 3 == 1) { /* cuadrática P0, C, P2 escrita como cúbica */
            double q[6];
            for (int i = 0; i < 6; i++) q[i] = e * azar();
            c[0] = q[0];
            c[1] = q[1];
            c[2] = q[0] + (2.0 / 3.0) * (q[2] - q[0]);
            c[3] = q[1] + (2.0 / 3.0) * (q[3] - q[1]);
            c[4] = q[4] + (2.0 / 3.0) * (q[2] - q[4]);
            c[5] = q[5] + (2.0 / 3.0) * (q[3] - q[5]);
            c[6] = q[4];
            c[7] = q[5];
        } else {
            for (int i = 0; i < 8; i++) c[i] = e * azar();
        }
        for (int i = 0; i < 4; i++) {
            r[2 * i] = c[6 - 2 * i];
            r[2 * i + 1] = c[7 - 2 * i];
        }
        double ra, rb;
        int na = aplanar_con(c, f, a, CAP, &ra), nb = aplanar_con(r, f, b, CAP, &rb);
        bool igual = na >= 1 && nb == na && ra == -rb && (na == 1 || ra == 0.0);
        for (int i = 0; igual && i <= na; i++) igual = a[i].x == b[na - i].x && a[i].y == b[na - i].y;
        if (!igual) {
            printf("área %d: al revés no da los mismos puntos\n", it);
            fallos++;
            continue;
        }
        double ex = area_curva(c), ea = fabs(area_poligono(a, na) + ra - ex);
        int np = aplanar(c, f, b, CAP);
        double ep = fabs(area_poligono(b, np) - ex), cu = hypot(c[6] - c[0], c[7] - c[1]);
        double tope = na == 1 ? 1e-6 * (1.0 + fabs(ex)) : np <= 3 ? 0.1 * ep + f * cu / 24.0 : ep;
        if ((na == 1 || it % 3 != 2) && ea > tope + 1e-12) {
            printf("área %d: error de área %.3g (sin corregir, %.3g)\n", it, ea, ep);
            fallos++;
        }
        double d = error_max(c, a, na);
        if (d > 2.0 * f) {
            printf("área %d: se aparta %.3g de la curva\n", it, d);
            fallos++;
        }
    }
    for (int it = 0; it < 200; it++) {
        double x0 = 10.0 * azar(), y0 = 10.0 * azar(), x3 = 10.0 * azar(), y3 = 10.0 * azar();
        const double cs[8] = {x0, y0, x0, y0, x3, y3, x3, y3};
        double ra;
        int n = aplanar_con(cs, 0.06, a, CAP, &ra);
        if (n != 1 || a[1].x != x3 || a[1].y != y3 || fabs(ra) > 1e-12) {
            printf("recta con área %d: %d tramos\n", it, n);
            fallos++;
        }
    }
    /* vista: caja de dispositivo [0, 100] x [0, 80] ampliada 2, con CTM de giro y escala al azar */
    for (int it = 0; it < 3000; it++) {
        double ang = 6.2831853 * azar(), esc = 0.2 + 5.0 * azar();
        bp_mat m = {esc * cos(ang), esc * sin(ang), -esc * sin(ang), esc * cos(ang), 50.0, 40.0};
        bp_vista v = {m, -2.0, -2.0, 102.0, 82.0};
        double c[8], r[8], e = it % 4 == 0 ? 1e6 : 10.0 + 400.0 * azar();
        for (int i = 0; i < 8; i++) c[i] = (2.0 * azar() - 1.0) * (i == 0 || i == 1 || i == 6 || i == 7 ? 30.0 : e) / esc;
        for (int i = 0; i < 4; i++) {
            r[2 * i] = c[6 - 2 * i];
            r[2 * i + 1] = c[7 - 2 * i];
        }
        double f = bp_aplanado(m, 0.06);
        int n = aplanar(c, f, a, CAP), nv = aplanar_vista(c, f, &v, b, CAP);
        int j = 0;
        for (int i = 0; i <= nv && n >= 1; i++) {
            while (j <= n && (a[j].x != b[i].x || a[j].y != b[i].y)) j++;
            if (j > n) break;
        }
        if (n < 1 || nv < 1 || j > n || b[nv].x != a[n].x || b[nv].y != a[n].y) {
            printf("vista %d: %d tramos sin vista, %d con ella, no es un subconjunto\n", it, n, nv);
            fallos++;
            continue;
        }
        bool dentro = true;
        for (int k = 0; k < 4; k++) {
            double dx, dy;
            bp_mat_apply(m, c[2 * k], c[2 * k + 1], &dx, &dy);
            dentro = dentro && dx >= v.x0 && dx <= v.x1 && dy >= v.y0 && dy <= v.y1;
        }
        if (dentro && nv != n) {
            printf("vista %d: dentro de la caja y %d tramos en vez de %d\n", it, nv, n);
            fallos++;
        }
        for (int gy = 0; gy <= 40; gy++) {
            for (int gx = 0; gx <= 50; gx++) {
                double x = 2.0 * gx + 0.013, y = 2.0 * gy + 0.017;
                if (vueltas(a, n, m, x, y) != vueltas(b, nv, m, x, y)) {
                    printf("vista %d: otro número de vueltas en (%g, %g)\n", it, x, y);
                    fallos++;
                    gy = 41;
                    break;
                }
            }
        }
        int nr = aplanar_vista(r, f, &v, a, CAP);
        bool igual = nr == nv;
        for (int i = 0; igual && i <= nv; i++) igual = a[i].x == b[nv - i].x && a[i].y == b[nv - i].y;
        if (!igual) {
            printf("vista %d: al revés no da los mismos puntos\n", it);
            fallos++;
        }
    }
    {
        bp_mat m = {5.0, 0.0, 0.0, -5.0, 0.0, 1000.0};
        bp_vista v = {m, -2.0, -2.0, 1002.0, 1002.0};
        const double c[8] = {10.0, 10.0, 1e6, 50.0, -1e6, 120.0, 150.0, 170.0};
        int n = aplanar(c, bp_aplanado(m, 0.06), a, CAP), nv = aplanar_vista(c, bp_aplanado(m, 0.06), &v, b, CAP);
        if (n != BP_CUBICA_MAX_TRAMOS || nv < 1 || nv > 16) {
            printf("vista gigante: %d tramos sin vista, %d con ella\n", n, nv);
            fallos++;
        }
    }
    {
        bp_path p;
        bp_path_init(&p);
        p.pt_cap = 1800000000;
        p.pt_len = p.pt_cap;
        if (bp_path_grow_pts(&p, 1) || p.pt_cap != 1800000000 || p.pts) {
            printf("ruta enorme: creció a %d\n", p.pt_cap);
            fallos++;
        }
    }
    printf("aplanado: %d fallos\n", fallos);
    return fallos ? 1 : 0;
}
