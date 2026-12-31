/* SPDX-License-Identifier: AGPL-3.0-only */
/* Regiones que el paso cuadrático lleva dentro de sí mismas (Kripta Studios, 2026-12-23). Con abs o con |k| distinto de 2
 * hay órbitas acotadas que no caen en ningún ciclo (atractores caóticos y curvas invariantes): ni se repiten ni las cierra un
 * certificado que pida contracción. Esta prueba no la pide.
 *
 * Se parte el cuadrado [-L, L]² en celdas cerradas. S es un conjunto de celdas tal que
 *   - el estado inicial está en una;
 *   - la imagen de cada una por el paso, con c en cualquier punto de una caja C, cae en celdas de S;
 *   - en todas |z|² < rad.
 * Por inducción, para todo c de C la órbita no sale de S y el paso se cumple en todas las vueltas. S se busca por
 * cierre: desde la celda inicial se añaden las que toca la imagen de cada una, hasta que no hay nuevas (la prueba vale) o
 * se sale del cuadrado o del radio, o son demasiadas (no se sabe). Una caja C cubre a la vez un bloque de píxeles vecinos.
 *
 * La imagen es la del cálculo por intervalos, en unidades de celda, que contiene a la exacta también con los abs. KP3_ORLA
 * cubre el redondeo de esa cuenta y el de la vuelta en coma flotante: en el cuadrado |z|² <= 8, así que ese error es
 * < K·KP2_ERR(8) < 1e3·2^-45 (kp2_con_certificado) y la celda mide 2L/KP3_CELDAS >= 2^-10; los números de la cuenta no
 * pasan de 2^30 celdas. */

#define KP3_CELDAS 128          /* por lado */
#define KP3_ORLA 0x1p-20        /* en celdas */
#define KP3_PASOS_CELDA 64      /* vueltas de un punto que cuestan como una celda, por lo alto */

typedef struct kp3_region {
    uint64_t hay[KP3_CELDAS][KP3_CELDAS / 64];
    uint16_t cola[KP3_CELDAS * KP3_CELDAS];
    /* por columna y por fila: k·X e Y con el abs que les toque, y sus cuadrados, en celdas */
    double x[2][KP3_CELDAS], y[2][KP3_CELDAS], x2[2][KP3_CELDAS], y2[2][KP3_CELDAS];
} kp3_region;

/* Intervalo de |v| con v en [a, b]. */
static inline void kp3_abs_int(double *a, double *b) {
    double lo = *a > 0.0 ? *a : *b < 0.0 ? -*b : 0.0, hi = fmax(fabs(*a), fabs(*b));
    *a = lo;
    *b = hi;
}

/* Rellena las tablas de las celdas; devuelve L. */
static double kp3_region_tablas(const kp2_plan *p, kp3_region *G) {
    const double L = fmin(2.0, sqrt(p->rad)), h = 2.0 * L / KP3_CELDAS, ih = 1.0 / h;
    for (int i = 0; i < KP3_CELDAS; i++) {
        double a = -L + i * h, b = a + h, c = a, d = b;
        kp3_abs_int(&c, &d);
        G->x2[0][i] = G->y2[0][i] = c * c * ih;
        G->x2[1][i] = G->y2[1][i] = d * d * ih;
        G->y[0][i] = p->my ? c : a;
        G->y[1][i] = p->my ? d : b;
        double e = p->k2 * ih * (p->mx ? c : a), f = p->k2 * ih * (p->mx ? d : b);
        G->x[0][i] = fmin(e, f);
        G->x[1][i] = fmax(e, f);
    }
    return L;
}

/* true si la órbita de (x0, y0) cumple siempre el paso para todo c = (U, V) de [u0, u1] x [v0, v1]. tope: celdas como
 * mucho. */
static bool kp3_encierra(const kp2_plan *p, kp3_region *G, double x0, double y0, double u0, double u1, double v0, double v1,
                         int tope) {
    enum { N = KP3_CELDAS };
    const double L = kp3_region_tablas(p, G), ih = N / (2.0 * L), rad = p->rad * ih * (1.0 - 0x1p-30);
    const double cu0 = (u0 + L) * ih - KP3_ORLA, cu1 = (u1 + L) * ih + KP3_ORLA;
    const double cv0 = (v0 + L) * ih - KP3_ORLA, cv1 = (v1 + L) * ih + KP3_ORLA;
    int n = 0, q = 0;
    memset(G->hay, 0, sizeof(G->hay));
    double ix = floor((x0 + L) * ih), iy = floor((y0 + L) * ih);
    if (!(ix >= 0.0 && ix < N && iy >= 0.0 && iy < N)) return false;
    /* La celda inicial y sus vecinas: (x0, y0) puede quedar en un borde. */
    for (int j = (int)iy - 1; j <= (int)iy + 1; j++) for (int i = (int)ix - 1; i <= (int)ix + 1; i++) {
        if (i < 0 || j < 0 || i >= N || j >= N) return false;
        G->hay[j][i >> 6] |= 1ull << (i & 63);
        G->cola[n++] = (uint16_t)(j * N + i);
    }
    while (q < n) {
        int c = G->cola[q++], i = c % N, j = c / N;
        if (!(G->x2[1][i] + G->y2[1][j] < rad)) return false;
        double a = G->x[0][i] * G->y[0][j], b = G->x[0][i] * G->y[1][j];
        double d = G->x[1][i] * G->y[0][j], e = G->x[1][i] * G->y[1][j];
        double ab0 = a < b ? a : b, ab1 = a < b ? b : a, de0 = d < e ? d : e, de1 = d < e ? e : d;
        double t0 = ab0 < de0 ? ab0 : de0, t1 = ab1 > de1 ? ab1 : de1;
        double d0 = G->y2[0][j] - G->x2[1][i], d1 = G->y2[1][j] - G->x2[0][i];     /* Y² − X² */
        if (!p->dyx) { double s = d0; d0 = -d1; d1 = -s; }
        if (p->da) kp3_abs_int(&d0, &d1);
        if (p->dn) { double s = d0; d0 = -d1; d1 = -s; }
        t0 += cu0; t1 += cu1;
        d0 += cv0; d1 += cv1;
        if (!(t0 >= 0.0 && t1 < N && d0 >= 0.0 && d1 < N)) return false;
        int i0 = (int)t0, i1 = (int)t1, j0 = (int)d0, j1 = (int)d1;
        for (int f = j0; f <= j1; f++) {
            for (int w = i0 >> 6; w <= i1 >> 6; w++) {
                uint64_t m = ~0ull;
                if (w == i0 >> 6) m &= ~0ull << (i0 & 63);
                if (w == i1 >> 6) m &= ~0ull >> (63 - (i1 & 63));
                m &= ~G->hay[f][w];
                if (!m) continue;
                G->hay[f][w] |= m;
                for (; m; m &= m - 1) {
                    if (n >= tope) return false;
                    G->cola[n++] = (uint16_t)(f * N + w * 64 + __builtin_ctzll(m));
                }
            }
        }
    }
    return true;
}
