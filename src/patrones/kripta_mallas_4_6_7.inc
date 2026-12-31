/* SPDX-License-Identifier: AGPL-3.0-only */
/* Sombreados de malla tipo 4 (triángulos de Gouraud de forma libre), 6 (parches de Coons) y 7 (parches
 * tensor), y los de tipo 5 cuyo color no se puede interpolar en RGB (bp_malla5_exacta), ISO 32000-1, 8.7.4.5.5, 8.7.4.5.7 y 8.7.4.5.8. Kripta Studios, 2026-12-20. Incluido al final
 * de bp_mesh_pat.c (usa bp_cs_info, bp_sh_func_set y bp_read_num_array de ese fichero).
 *
 * Lectura: el flujo entero con bp_decode_stream y un lector de bits (cada vértice del tipo 4 y cada parche
 * de los tipos 6 y 7 empiezan en un byte, como hacen los demás lectores); coordenadas y componentes con
 * /Decode. En un espacio Indexed cada color pasa a la base al leerlo (8.7.4.4). Con /Function cada vértice lleva un solo valor t y el color sale de la función al pintar.
 * De la bandera solo valen sus dos bits bajos (tablas 82 y 84), ocupe los que ocupe.
 * Tipo 4: banderas 0 (triángulo nuevo, tres vértices), 1 (vb, vc, nuevo) y 2 (va, vc, nuevo).
 * Tipo 5: solo si su color no se puede interpolar en RGB, hasta BP_MALLA5_MAX_TRI triángulos (bp_malla5_exacta) y, sin
 * función, si no pinta la superficie muchas veces (BP_MALLA5_CAPAS). Las demás las pinta bp_render_shading_type5.
 * Tipos 6 y 7: bandera 0, parche completo (12 o 16 puntos y 4 colores); 1, 2 y 3 comparten el borde del
 * parche anterior (puntos 4-7, 7-10 o 10-12 y 1; colores 2-3, 3-4 o 4-1) y traen 8 o 12 puntos y 2 colores.
 * Un parche de Coons se pasa a tensor con los cuatro puntos interiores de 8.7.4.5.8; el parche se evalúa
 * en una retícula de n x n (n según su tamaño en el dispositivo, de 2 a 32) con color bilineal entre las
 * esquinas, y cada celda son dos triángulos de Gouraud. Los puntos de cada borde dependen solo de ese borde, así que dos
 * parches que lo comparten pasan por los mismos y no dejan rendijas aunque su n sea distinto (bp_malla_borde).
 * Si el parche se pliega sobre sí mismo queda encima el punto de mayor v y, a igual v, el de mayor u (8.7.4.5.7): se pinta por
 * filas de v creciente.
 * Pintado: cada triángulo, sin suavizado de bordes, con la regla de arriba a la izquierda (las aristas
 * compartidas no se pintan dos veces) y el centro del píxel; color interpolado en el espacio del sombreado
 * (o t) y pasado a RGB por píxel, salvo si los tres vértices son iguales. Composición con alfa, modo de
 * fusión y recorte: el sombreado es un solo objeto (11.4.2), y donde sus triángulos se pisan solo cuenta el último, así
 * que si no es opaco se pinta aparte y se compone una vez. Topes por sombreado: BP_MALLA_MAX_TRI triángulos, sin los que pidan de más
 * los bordes (BP_MALLA_MAX_FINOS: acabado ese cupo, el resto se parte solo según su tamaño), y BP_MALLA_MAX_VISTOS
 * píxeles recorridos si además los de sus cajas pasan de BP_MALLA_MAX_PIX; lo que no cabe no se pinta, y la página queda señalada (bp_pintura_dudosa).
 * Con /Function (y todas las del tipo 5) se recorre dos veces: la primera cuenta los píxeles y mira entre qué valores va t. Con función, si son muchos, el color sale
 * de una tabla de BP_MALLA_TABLA valores de t que se llena según hace falta: así una malla que se pisa muchas veces no evalúa
 * una función cara en cada píxel. Depende solo de la malla y no de lo que lleve gastado la página. */

#define BP_MALLA_MAX_TRI   (1u << 24) /* 2^13 parches de los que más se parten */
#define BP_MALLA_MAX_FINOS (1u << 24) /* triángulos que se añaden a los parches con un borde que se dobla mucho para lo que miden */
#define BP_MALLA_FINO_PIX  16u        /* y lo que sube cada uno BP_MALLA_MAX_VISTOS */
#define BP_MALLA_MAX_VISTOS (1ull << 27) /* centros de píxel dentro de cada triángulo, y uno por fila que no tenga: nunca más que los de su caja */
#define BP_MALLA_MAX_PIX   (1ull << 28) /* píxeles de las cajas holgadas. En el tipo 5, si no cabe, la pinta otro */
#define BP_MALLA_MAX_COMPS BP_CS_MAX_COMPS
#define BP_MALLA5_MAX_TRI  (1u << 19)
#define BP_MALLA_TABLA     16385 /* si t va de 0 a 1, los saltos en 1/2, 1/4, 3/8... caen en uno de los valores */
#define BP_MALLA_TABLA_PIX (4u * BP_MALLA_TABLA) /* hasta estos píxeles, sin tabla */
#define BP_MALLA5_CAPAS    4 /* veces la superficie que suman las cajas de sus triángulos; una rejilla que la llena, 2 */

typedef struct {
    const uint8_t *d;
    size_t nbits, pos;
} bp_malla_bits;

static inline bool bp_malla_leer(bp_malla_bits *b, int n, uint64_t *out) {
    if (n <= 0 || n > 32 || b->pos + (size_t)n > b->nbits) return false;
    const uint8_t *p = b->d + (b->pos >> 3);
    const int fin = (int)(b->pos & 7u) + n; /* bits desde el principio del primer byte: 39 como mucho */
    uint64_t v = 0;
    for (int i = 0; i < fin; i += 8) v = (v << 8) | *p++;
    b->pos += (size_t)n;
    *out = (v >> (-fin & 7)) & ((1ull << n) - 1u);
    return true;
}

static inline void bp_malla_alinear(bp_malla_bits *b) {
    b->pos = (b->pos + 7u) & ~(size_t)7u;
}

typedef struct {
    double x, y; /* dispositivo */
    double c[BP_MALLA_MAX_COMPS];
} bp_malla_v;

typedef struct {
    bp_doc *doc;
    bp_surface *surf;
    const uint8_t *clip;
    int caja[4];              /* [x0, y0, x1, y1) donde se pinta y vale clip */
    float alpha;
    bp_blend_mode bm;
    const bp_cs_info *cs;
    const bp_sh_func_set *fn; /* NULL: los componentes son el color */
    int nc;                   /* componentes por vértice (1 con función) */
    int n_out;                /* componentes que da la función (los del espacio) */
    uint32_t tri, finos;      /* los triángulos que tendría cada parche según su tamaño, y los que se añaden por sus bordes */
    uint32_t contados;        /* los que quedan del parche que ya están en tri o en finos */
    bool sin_finos;           /* no queda cupo para más */
    uint64_t pix, tope;       /* píxeles de las cajas holgadas de los triángulos, y los que se admiten */
    uint64_t vistos;          /* los de dentro: una tira fina e inclinada tiene una caja grande y casi ninguno */
    bool lleno;
    bool cuenta;              /* no se pinta: solo se cuenta, y t0 y t1 se abren */
    double t0, t1;            /* t va de t0 a t1 */
    float (*tabla)[4];        /* NULL, sin ella; {r, g, b, 1} del valor i, o ceros si no se ha pedido */
    bool aparte;              /* surf es propia: hay que apuntar lo que se pisa */
    int pisado[4];            /* [x0, y0, x1, y1) de lo pisado; esas filas de surf, y solo esas, están limpias */
} bp_malla_ctx;

static void bp_malla_rgb(const bp_malla_ctx *m, const double *c, float *r, float *g, float *b) {
    if (m->fn) {
        double t = c[0], out[BP_CS_MAX_COMPS] = {0};
        float *f = NULL;
        if (m->tabla) {
            const double paso = (m->t1 - m->t0) / (BP_MALLA_TABLA - 1);
            const int i = paso > 0.0 ? (int)(bp_clampd((t - m->t0) / paso, 0.0, BP_MALLA_TABLA - 1) + 0.5) : 0;
            f = m->tabla[i];
            t = i == BP_MALLA_TABLA - 1 ? m->t1 : m->t0 + paso * i;
        }
        if (!f || f[3] == 0.0f) {
            bp_sh_func_eval(m->fn, t, out, m->n_out);
            bp_cs_to_rgb(m->cs, out, r, g, b);
            if (!f) return;
            f[0] = *r;
            f[1] = *g;
            f[2] = *b;
            f[3] = 1.0f;
        }
        *r = f[0];
        *g = f[1];
        *b = f[2];
    } else {
        bp_cs_to_rgb(m->cs, c, r, g, b);
    }
}

/* Rasterizado exacto: los vértices pasan a punto fijo de 1/256 de píxel (enteros de 64 bits, coordenadas
 * limitadas a ±2^20 píxeles) y las funciones de arista se calculan en enteros, siempre con los extremos de la
 * arista en el mismo orden (el menor primero) y con el signo cambiado si hace falta. Así dos triángulos
 * vecinos obtienen valores exactamente opuestos en su arista común (también con -ffast-math), y la regla de
 * arriba a la izquierda pinta cada píxel de la arista una sola vez y no deja grietas. */
#define BP_MALLA_FIJO 256
#define BP_MALLA_LIM  1048576.0

typedef struct {
    int64_t e;    /* valor en el centro del primer píxel de la fila */
    int64_t dx;   /* incremento por píxel en x */
    int64_t dy;   /* incremento por píxel en y */
    bool incl;    /* incluir los centros sobre la arista (arista de arriba a la izquierda) */
} bp_malla_ar;

static inline int64_t bp_malla_fijo(double v) {
    if (!bp_finito(v)) v = 0.0; /* solo llega aquí con una CTM desbocada */
    if (v < -BP_MALLA_LIM) v = -BP_MALLA_LIM;
    if (v > BP_MALLA_LIM) v = BP_MALLA_LIM;
    return (int64_t)llround(v * BP_MALLA_FIJO);
}

/* Arista P->Q del triángulo (orientado con área positiva), evaluada en el centro (cx, cy) en punto fijo. */
static void bp_malla_arista(int64_t px, int64_t py, int64_t qx, int64_t qy, int64_t cx, int64_t cy,
                            bp_malla_ar *a) {
    int64_t s = 1;
    if (!(px < qx || (px == qx && py < qy))) { /* forma canónica: de Q a P, y cambio de signo */
        int64_t tx = px, ty = py;
        px = qx; py = qy; qx = tx; qy = ty;
        s = -1;
    }
    a->e = s * ((qx - px) * (cy - py) - (qy - py) * (cx - px));
    a->dx = s * (-(qy - py)) * BP_MALLA_FIJO;
    a->dy = s * (qx - px) * BP_MALLA_FIJO;
    /* sentido original: (s == 1) ? P->Q : Q->P */
    int64_t ddx = s * (qx - px), ddy = s * (qy - py);
    a->incl = (ddy == 0 && ddx > 0) || ddy < 0;
}

/* Píxeles de la fila que quedan antes del primero que esta arista no deja fuera, si crece con x. */
static inline int64_t bp_malla_salto(const bp_malla_ar *a) {
    const int64_t falta = (a->incl ? 0 : 1) - a->e;
    return a->dx > 0 && falta > 0 ? (falta + a->dx - 1) / a->dx : 0;
}

/* Apunta en pisado la caja [x0, x1) x [y0, y1) y deja a cero las filas de surf que entran con ella. */
static void bp_malla_pisar(bp_malla_ctx *m, int x0, int y0, int x1, int y1) {
    int *p = m->pisado;
    const size_t fila = (size_t)m->surf->w * 4u;
    if (p[1] >= p[3]) {
        memset(m->surf->rgba + (size_t)y0 * fila, 0, (size_t)(y1 - y0) * fila * sizeof(float));
        p[1] = y0;
        p[3] = y1;
    }
    if (y0 < p[1]) {
        memset(m->surf->rgba + (size_t)y0 * fila, 0, (size_t)(p[1] - y0) * fila * sizeof(float));
        p[1] = y0;
    }
    if (y1 > p[3]) {
        memset(m->surf->rgba + (size_t)p[3] * fila, 0, (size_t)(y1 - p[3]) * fila * sizeof(float));
        p[3] = y1;
    }
    if (x0 < p[0]) p[0] = x0;
    if (x1 > p[2]) p[2] = x1;
}

static inline uint64_t bp_malla_max_vistos(const bp_malla_ctx *m) {
    return BP_MALLA_MAX_VISTOS + (uint64_t)m->finos * BP_MALLA_FINO_PIX;
}

static void bp_malla_tri(bp_malla_ctx *m, const bp_malla_v *v0, const bp_malla_v *v1, const bp_malla_v *v2) {
    if (m->lleno) return;
    if (m->contados > 0) {
        m->contados--;
    } else if (++m->tri > BP_MALLA_MAX_TRI) {
        m->lleno = true;
        return;
    }
    const bp_malla_v *a = v0, *b = v1, *c = v2;
    if (!bp_finito(a->x) || !bp_finito(a->y) || !bp_finito(b->x) || !bp_finito(b->y) || !bp_finito(c->x) ||
        !bp_finito(c->y)) return;
    int64_t ax = bp_malla_fijo(a->x), ay = bp_malla_fijo(a->y);
    int64_t bx = bp_malla_fijo(b->x), by = bp_malla_fijo(b->y);
    int64_t cx = bp_malla_fijo(c->x), cy = bp_malla_fijo(c->y);
    int64_t area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if (area == 0) return;
    if (area < 0) { /* orientación fija: área positiva */
        const bp_malla_v *t = b; b = c; c = t;
        int64_t t1 = bx; bx = cx; cx = t1;
        t1 = by; by = cy; cy = t1;
        area = -area;
    }
    int64_t mnx = ax < bx ? (ax < cx ? ax : cx) : (bx < cx ? bx : cx);
    int64_t mxx = ax > bx ? (ax > cx ? ax : cx) : (bx > cx ? bx : cx);
    int64_t mny = ay < by ? (ay < cy ? ay : cy) : (by < cy ? by : cy);
    int64_t mxy = ay > by ? (ay > cy ? ay : cy) : (by > cy ? by : cy);
    const int W = m->surf->w;
    int64_t x0 = mnx / BP_MALLA_FIJO - 1, x1 = mxx / BP_MALLA_FIJO + 2;
    int64_t y0 = mny / BP_MALLA_FIJO - 1, y1 = mxy / BP_MALLA_FIJO + 2;
    if (x0 < m->caja[0]) x0 = m->caja[0];
    if (y0 < m->caja[1]) y0 = m->caja[1];
    if (x1 > m->caja[2]) x1 = m->caja[2];
    if (y1 > m->caja[3]) y1 = m->caja[3];
    if (x0 >= x1 || y0 >= y1) return;
    uint64_t caja = (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0);
    if (m->pix + caja > m->tope) {
        m->lleno = true;
        return;
    }
    m->pix += caja;
    if (m->cuenta) {
        m->t0 = fmin(m->t0, fmin(a->c[0], fmin(b->c[0], c->c[0])));
        m->t1 = fmax(m->t1, fmax(a->c[0], fmax(b->c[0], c->c[0])));
        return;
    }
    /* Se recorren solo los centros de píxel que caben en la del triángulo. */
    const int64_t medio = BP_MALLA_FIJO / 2;
    if (mnx > medio && (mnx - medio + BP_MALLA_FIJO - 1) / BP_MALLA_FIJO > x0) x0 = (mnx - medio + BP_MALLA_FIJO - 1) / BP_MALLA_FIJO;
    if (mny > medio && (mny - medio + BP_MALLA_FIJO - 1) / BP_MALLA_FIJO > y0) y0 = (mny - medio + BP_MALLA_FIJO - 1) / BP_MALLA_FIJO;
    if (mxx < medio || mxy < medio) return;
    if ((mxx - medio) / BP_MALLA_FIJO + 1 < x1) x1 = (mxx - medio) / BP_MALLA_FIJO + 1;
    if ((mxy - medio) / BP_MALLA_FIJO + 1 < y1) y1 = (mxy - medio) / BP_MALLA_FIJO + 1;
    if (x0 >= x1 || y0 >= y1) return;
    if (m->vistos >= bp_malla_max_vistos(m) && m->pix > BP_MALLA_MAX_PIX) {
        m->lleno = true;
        return;
    }
    if (m->aparte) bp_malla_pisar(m, (int)x0, (int)y0, (int)x1, (int)y1);
    int64_t pcx = x0 * BP_MALLA_FIJO + BP_MALLA_FIJO / 2, pcy = y0 * BP_MALLA_FIJO + BP_MALLA_FIJO / 2;
    bp_malla_ar e0, e1, e2; /* frente a a (b->c), frente a b (c->a), frente a c (a->b) */
    bp_malla_arista(bx, by, cx, cy, pcx, pcy, &e0);
    bp_malla_arista(cx, cy, ax, ay, pcx, pcy, &e1);
    bp_malla_arista(ax, ay, bx, by, pcx, pcy, &e2);
    int nc = m->nc;
    bool liso = true;
    for (int k = 0; k < nc; k++)
        if (a->c[k] != b->c[k] || a->c[k] != c->c[k]) liso = false;
    float lr = 0, lg = 0, lb = 0;
    if (liso) bp_malla_rgb(m, a->c, &lr, &lg, &lb);
    double inv = 1.0 / (double)area;
    const int64_t u0 = !e0.incl, u1 = !e1.incl, u2 = !e2.incl; /* desde qué valor está dentro */
    for (int64_t y = y0; y < y1; y++) {
        int64_t w0 = e0.e, w1 = e1.e, w2 = e2.e, x = x0;
        if (x1 - x0 > 16) { /* al primero que no deja fuera ninguna arista de las que crecen */
            int64_t s = bp_malla_salto(&e0);
            if (bp_malla_salto(&e1) > s) s = bp_malla_salto(&e1);
            if (bp_malla_salto(&e2) > s) s = bp_malla_salto(&e2);
            if (s > x1 - x0) s = x1 - x0; /* puede cruzar la fila muy lejos */
            x += s;
            w0 += s * e0.dx;
            w1 += s * e1.dx;
            w2 += s * e2.dx;
        }
        int64_t desde = x;
        bool dentro = x1 - x0 > 16; /* tras el salto, si el primero queda fuera es por una arista que no crece: en la fila no hay ninguno */
        for (; x < x1; x++, w0 += e0.dx, w1 += e1.dx, w2 += e2.dx) {
            if (w0 < u0 || w1 < u1 || w2 < u2) {
                if (dentro) break; /* cada fila de un triángulo es un solo tramo */
                desde = x + 1;
                continue;
            }
            dentro = true;
            int idx = (int)(y * W + x);
            float al = m->alpha;
            if (m->clip) {
                al *= (float)m->clip[idx] * (1.0f / 255.0f);
                if (al <= 0.0f) continue;
            }
            float r = lr, g = lg, bb = lb;
            if (!liso) {
                double l0 = (double)w0 * inv, l1 = (double)w1 * inv, l2 = (double)w2 * inv;
                double cc[BP_MALLA_MAX_COMPS];
                for (int k = 0; k < nc; k++) cc[k] = l0 * a->c[k] + l1 * b->c[k] + l2 * c->c[k];
                bp_malla_rgb(m, cc, &r, &g, &bb);
            }
            bp_composite_pixel(m->surf, idx, r, g, bb, al, m->bm);
        }
        m->vistos += x > desde ? (uint64_t)(x - desde) : 1u;
        e0.e += e0.dy;
        e1.e += e1.dy;
        e2.e += e2.dy;
    }
}

/* Punto de un parche tensor P[i][j] (i sigue a u, j a v) con polinomios de Bernstein cúbicos. */
static void bp_malla_tensor(const double P[4][4][2], double u, double v, double *x, double *y) {
    double bu[4] = {(1 - u) * (1 - u) * (1 - u), 3 * u * (1 - u) * (1 - u), 3 * u * u * (1 - u), u * u * u};
    double bv[4] = {(1 - v) * (1 - v) * (1 - v), 3 * v * (1 - v) * (1 - v), 3 * v * v * (1 - v), v * v * v};
    double sx = 0, sy = 0;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            double w = bu[i] * bv[j];
            sx += w * P[i][j][0];
            sy += w * P[i][j][1];
        }
    *x = sx;
    *y = sy;
}

/* Un borde de un parche: la cúbica de cuatro puntos de control, partida en n. */
typedef struct {
    int n;
    double q[33][2]; /* sus puntos, en el sentido del parche */
} bp_malla_borde;

/* En cuántas partes se divide el borde a, b, c, d: de 2 a 32, de no más de 8 píxeles y separadas de la curva medio píxel como
 * mucho (la cuerda de una de las n partes se aleja de una cúbica hasta 3/4 de su mayor segunda diferencia entre n^2). No depende
 * del sentido ni del resto del parche. */
static int bp_malla_borde_partes(const double *a, const double *b, const double *c, const double *d) {
    double ext = 0.0, dobla[2] = {0.0, 0.0};
    for (int e = 0; e < 2; e++) {
        const double x[4] = {a[e], b[e], c[e], d[e]};
        const double mn = fmin(fmin(x[0], x[3]), fmin(x[1], x[2])), mx = fmax(fmax(x[0], x[3]), fmax(x[1], x[2]));
        ext = fmax(ext, mx - mn);
        dobla[0] += fabs((x[0] - x[1]) + (x[2] - x[1]));
        dobla[1] += fabs((x[3] - x[2]) + (x[1] - x[2]));
    }
    const double n = fmax(ext / 8.0, sqrt(1.5 * fmax(dobla[0], dobla[1]))) - 1e-6; /* lo justo, aunque el redondeo se pase */
    return n > 31.0 ? 32 : n > 2.0 ? (int)ceil(n) : 2;
}

/* En o, los puntos del borde a, b, c, d en o->n partes. Se calculan siempre desde el mismo extremo: los dos parches que lo
 * comparten, cada uno en su sentido, obtienen los mismos números. */
static void bp_malla_borde_puntos(bp_malla_borde *o, const double *a, const double *b, const double *c, const double *d) {
    const bool vuelta = a[0] != d[0] ? a[0] > d[0] : a[1] != d[1] ? a[1] > d[1] : b[0] != c[0] ? b[0] > c[0] : b[1] > c[1];
    if (vuelta) {
        const double *t = a; a = d; d = t;
        t = b; b = c; c = t;
    }
    for (int k = 0; k <= o->n; k++) {
        const double t = (double)k / o->n, s = 1.0 - t;
        const double w0 = s * s * s, w1 = 3 * t * s * s, w2 = 3 * t * t * s, w3 = t * t * t;
        double *q = o->q[vuelta ? o->n - k : k];
        for (int e = 0; e < 2; e++) q[e] = k == 0 ? a[e] : k == o->n ? d[e] : w0 * a[e] + w1 * b[e] + w2 * c[e] + w3 * d[e];
    }
}

/* pts: los 16 puntos del parche en el orden del flujo (ya en el dispositivo): p11 p12 p13 p14 p24 p34 p44
 * p43 p42 p41 p31 p21 y, en el tipo 7, p22 p23 p33 p32. Los deja en P, y en b la caja [x0, y0, x1, y1] que los encierra.
 * Devuelve en cuántas partes se divide cada lado de la retícula, o 0 si no se puede ver nada de él; en partes, las de sus bordes
 * (v = 0, v = 1, u = 0 y u = 1), que no son más. En tri, los triángulos de la retícula que le toca por su tamaño y los que se añaden
 * por sus bordes si queda cupo: estos, también si no se ve, para que una ventana lo acabe en el mismo parche que la página. */
static int bp_malla_puntos(const bp_malla_ctx *m, const double pts[16][2], bool tensor, double P[4][4][2], double b[4],
                           int partes[4], uint32_t tri[2]) {
    static const int pos[16][2] = {{0, 0}, {0, 1}, {0, 2}, {0, 3}, {1, 3}, {2, 3}, {3, 3}, {3, 2},
                                   {3, 1}, {3, 0}, {2, 0}, {1, 0}, {1, 1}, {1, 2}, {2, 2}, {2, 1}};
    for (int k = 0; k < (tensor ? 16 : 12); k++) {
        P[pos[k][0]][pos[k][1]][0] = pts[k][0];
        P[pos[k][0]][pos[k][1]][1] = pts[k][1];
    }
    if (!tensor) {
        for (int e = 0; e < 2; e++) {
#define Q(i, j) P[(i) - 1][(j) - 1][e]
            Q(2, 2) = (-4 * Q(1, 1) + 6 * (Q(1, 2) + Q(2, 1)) - 2 * (Q(1, 4) + Q(4, 1)) + 3 * (Q(4, 2) + Q(2, 4)) - Q(4, 4)) / 9.0;
            Q(2, 3) = (-4 * Q(1, 4) + 6 * (Q(1, 3) + Q(2, 4)) - 2 * (Q(1, 1) + Q(4, 4)) + 3 * (Q(2, 1) + Q(4, 3)) - Q(4, 1)) / 9.0;
            Q(3, 2) = (-4 * Q(4, 1) + 6 * (Q(4, 2) + Q(3, 1)) - 2 * (Q(4, 4) + Q(1, 1)) + 3 * (Q(1, 2) + Q(3, 4)) - Q(1, 4)) / 9.0;
            Q(3, 3) = (-4 * Q(4, 4) + 6 * (Q(4, 3) + Q(3, 4)) - 2 * (Q(4, 1) + Q(1, 4)) + 3 * (Q(1, 3) + Q(3, 1)) - Q(1, 1)) / 9.0;
#undef Q
        }
    }
    double minx = 1e300, maxx = -1e300, miny = 1e300, maxy = -1e300;
    tri[0] = tri[1] = 0;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            if (!bp_finito(P[i][j][0]) || !bp_finito(P[i][j][1])) return 0;
            minx = fmin(minx, P[i][j][0]);
            maxx = fmax(maxx, P[i][j][0]);
            miny = fmin(miny, P[i][j][1]);
            maxy = fmax(maxy, P[i][j][1]);
        }
    double ext = fmax(maxx - minx, maxy - miny);
    int n = ext > 256.0 ? 32 : (int)ceil(ext / 8.0); /* ext puede pasar de INT_MAX o ser infinito */
    if (n < 2) n = 2;
    if (n > 32) n = 32;
    partes[0] = bp_malla_borde_partes(P[0][0], P[1][0], P[2][0], P[3][0]);
    partes[1] = bp_malla_borde_partes(P[0][3], P[1][3], P[2][3], P[3][3]);
    partes[2] = bp_malla_borde_partes(P[0][0], P[0][1], P[0][2], P[0][3]);
    partes[3] = bp_malla_borde_partes(P[3][0], P[3][1], P[3][2], P[3][3]);
    const int justas = n;
    for (int e = 0; e < 4; e++) {
        if (m->sin_finos && partes[e] > justas) partes[e] = justas;
        if (partes[e] > n) n = partes[e];
    }
    tri[1] = 2u * (uint32_t)(n * n - justas * justas);
    if (maxx < 0.0 || maxy < 0.0 || minx > (double)m->surf->w || miny > (double)m->surf->h) return 0;
    tri[0] = 2u * (uint32_t)(justas * justas);
    b[0] = minx;
    b[1] = miny;
    b[2] = maxx;
    b[3] = maxy;
    return n;
}

/* Fuera de la caja donde se pinta, con el margen de bp_malla_tri. */
static inline bool bp_malla_fuera(const bp_malla_ctx *m, const double b[4]) {
    return b[2] < m->caja[0] - 4.0 || b[3] < m->caja[1] - 4.0 || b[0] > m->caja[2] + 4.0 || b[1] > m->caja[3] + 4.0;
}

/* col: colores en p11, p14, p44 y p41. */
static void bp_malla_parche(bp_malla_ctx *m, const double pts[16][2], bool tensor,
                            const double col[4][BP_MALLA_MAX_COMPS]) {
    double P[4][4][2], b[4];
    int partes[4];
    uint32_t tri[2];
    int n = bp_malla_puntos(m, pts, tensor, P, b, partes, tri);
    if (tri[1] > BP_MALLA_MAX_FINOS - m->finos) {
        m->sin_finos = true;
        n = bp_malla_puntos(m, pts, tensor, P, b, partes, tri);
    }
    m->finos += tri[1];
    if (n == 0) return;
    /* Fuera de la caja, ninguno de sus triángulos cuenta más que como triángulo. */
    const bool caben = m->tri + tri[0] <= BP_MALLA_MAX_TRI;
    if (bp_malla_fuera(m, b) && caben) {
        m->tri += tri[0];
        return;
    }
    if (tri[1] > 0) {
        if (!caben) {
            m->lleno = true;
            return;
        }
        m->tri += tri[0];
        m->contados = tri[0] + tri[1];
    }
    bp_malla_borde borde[4];
    for (int e = 0; e < 4; e++) borde[e].n = partes[e];
    bp_malla_borde_puntos(&borde[0], P[0][0], P[1][0], P[2][0], P[3][0]);
    bp_malla_borde_puntos(&borde[1], P[0][3], P[1][3], P[2][3], P[3][3]);
    bp_malla_borde_puntos(&borde[2], P[0][0], P[0][1], P[0][2], P[0][3]);
    bp_malla_borde_puntos(&borde[3], P[3][0], P[3][1], P[3][2], P[3][3]);
    bp_malla_v fila[2][33];
    int nc = m->nc;
    for (int j = 0; j <= n; j++) {
        bp_malla_v *f = fila[j & 1];
        for (int i = 0; i <= n; i++) {
            double u = (double)i / n, v = (double)j / n;
            const int cual = j == 0 ? 0 : j == n ? 1 : i == 0 ? 2 : i == n ? 3 : -1;
            if (cual >= 0) {
                /* El punto del borde más cercano. Tiene n partes o menos: se pasa por todos, y donde se repite uno el triángulo no pinta. */
                const bp_malla_borde *q = &borde[cual];
                const int k = ((cual < 2 ? i : j) * q->n + n / 2) / n;
                *(cual < 2 ? &u : &v) = (double)k / q->n;
                f[i].x = q->q[k][0];
                f[i].y = q->q[k][1];
            } else {
                bp_malla_tensor(P, u, v, &f[i].x, &f[i].y);
            }
            for (int k = 0; k < nc; k++)
                f[i].c[k] = (1 - u) * (1 - v) * col[0][k] + (1 - u) * v * col[1][k] + u * v * col[2][k] +
                            u * (1 - v) * col[3][k];
        }
        if (j == 0) continue;
        const bp_malla_v *g = fila[(j - 1) & 1];
        for (int i = 0; i < n && !m->lleno; i++) {
            bp_malla_tri(m, &g[i], &f[i + 1], &g[i + 1]);
            bp_malla_tri(m, &g[i], &f[i], &f[i + 1]);
        }
    }
}

/* Parches por lotes y franjas (Kripta Studios, 2026-12-29). Se leen BP_MALLA_LOTE parches y se pintan entre varios hilos: cada
 * uno pinta, en el orden del flujo, lo que cae en sus filas, así que en cada píxel se pisan en el mismo orden que con un hilo.
 * Las cuentas de cada franja son las de sus filas y suman las de la caja entera. Los topes cortan en un triángulo que depende
 * de todo lo anterior: un lote que podría llegar a alguno, según lo que como mucho recorre cada parche, va con un hilo; el de vistos, sin
 * lo que suben los finos, que cada franja no cuenta. Un parche
 * se prepara entero en cada franja que toca, así que con muchos altos tampoco compensa (bp_malla_lote_compensa). */
#define BP_MALLA_LOTE       8192
#define BP_MALLA_LOTE_COMPS 4       /* con más componentes, uno a uno */
#define BP_MALLA_LOTE_MIN   200000u /* trabajo desde el que compensa: 40 por triángulo y uno por píxel */
#define BP_MALLA_TROZO      256     /* parches que mide cada tarea */
#define BP_MALLA_FRANJAS    64

typedef struct {
    double pts[16][2], col[4][BP_MALLA_LOTE_COMPS];
} bp_malla_leido;

typedef struct {
    uint64_t tri, finos, pix; /* los triángulos, como en bp_malla_ctx, y los píxeles que recorren como mucho */
    uint64_t area;     /* la de las cajas de los parches */
    int caja[4];
} bp_malla_medida;

typedef struct {
    bp_malla_ctx *m;
    bool tensor;
    int hilos, n;
    bp_malla_leido *p; /* NULL: uno a uno */
    int (*filas)[3];   /* [y0, y1) que puede tocar cada uno, y sus triángulos */
    bp_malla_medida medida[BP_MALLA_LOTE / BP_MALLA_TROZO];
    int y0, y1, franjas;
    uint64_t pix[BP_MALLA_FRANJAS], vistos[BP_MALLA_FRANJAS];
} bp_malla_lote;

static void bp_malla_lote_medir(void *arg, int t) {
    bp_malla_lote *l = (bp_malla_lote *)arg;
    const bp_malla_ctx *m = l->m;
    bp_malla_medida z = {0, 0, 0, 0, {m->caja[2], m->caja[3], m->caja[0], m->caja[1]}};
    const int fin = (t + 1) * BP_MALLA_TROZO < l->n ? (t + 1) * BP_MALLA_TROZO : l->n;
    for (int k = t * BP_MALLA_TROZO; k < fin; k++) {
        double P[4][4][2], b[4], lado[2], orla[4][2];
        int partes[4];
        uint32_t tri[2];
        const int n = bp_malla_puntos(m, (const double (*)[2])l->p[k].pts, l->tensor, P, b, partes, tri);
        l->filas[k][0] = l->filas[k][1] = l->filas[k][2] = 0;
        z.tri += tri[0];
        z.finos += tri[1];
        if (n == 0 || bp_malla_fuera(m, b)) continue;
        int c[4]; /* con el margen de bp_malla_tri */
        for (int e = 0; e < 4; e++) c[e] = (int)bp_clampd(e < 2 ? floor(b[e]) - 2.0 : ceil(b[e]) + 3.0, m->caja[e & 1], m->caja[2 + (e & 1)]);
        if (c[0] >= c[2] || c[1] >= c[3]) continue;
        l->filas[k][0] = c[1];
        l->filas[k][1] = c[3];
        l->filas[k][2] = 2 * n * n;
        z.area += (uint64_t)(c[2] - c[0]) * (uint64_t)(c[3] - c[1]);
        for (int e = 0; e < 2; e++) {
            if (c[e] < z.caja[e]) z.caja[e] = c[e];
            if (c[2 + e] > z.caja[2 + e]) z.caja[2 + e] = c[2 + e];
            /* Entre dos puntos seguidos de la retícula no hay más que 3 / n veces lo que se separan los de control. */
            double du = 0.0, dv = 0.0;
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 4; j++) {
                    du = fmax(du, fabs(P[i + 1][j][e] - P[i][j][e]));
                    dv = fmax(dv, fabs(P[j][i + 1][e] - P[j][i][e]));
                }
            const double todo = c[2 + e] - c[e];
            lado[e] = 3.0 * (du + dv) / n + 6.0;
            if (!(lado[e] < todo)) lado[e] = todo;
            for (int q = 0; q < 4; q++) { /* junto a un borde con menos partes, una de las suyas más */
                orla[q][e] = 3.0 * ((du + dv) / n + (q < 2 ? du : dv) / partes[q]) + 6.0;
                if (!(orla[q][e] < todo)) orla[q][e] = todo;
            }
        }
        double pix = 2.0 * n * n * lado[0] * lado[1];
        for (int q = 0; q < 4; q++) if (partes[q] < n) pix += 2.0 * n * orla[q][0] * orla[q][1];
        z.pix += (uint64_t)pix + 1u;
    }
    l->medida[t] = z;
}

static void bp_malla_lote_uno(bp_malla_ctx *m, const bp_malla_lote *l, int k) {
    double col[4][BP_MALLA_MAX_COMPS];
    for (int e = 0; e < 4; e++) memcpy(col[e], l->p[k].col[e], (size_t)m->nc * sizeof(col[0][0]));
    bp_malla_parche(m, (const double (*)[2])l->p[k].pts, l->tensor, (const double (*)[BP_MALLA_MAX_COMPS])col);
}

static void bp_malla_lote_franja(void *arg, int t) {
    bp_malla_lote *l = (bp_malla_lote *)arg;
    bp_malla_ctx m = *l->m;
    const int64_t alto = l->y1 - l->y0;
    m.caja[1] = l->y0 + (int)(alto * t / l->franjas);
    m.caja[3] = l->y0 + (int)(alto * (t + 1) / l->franjas);
    m.tri = m.finos = 0;
    m.pix = m.vistos = 0;
    m.aparte = false; /* lo que pisa el lote ya está apuntado y limpio */
    for (int k = 0; k < l->n; k++)
        if (l->filas[k][0] < m.caja[3] && l->filas[k][1] > m.caja[1]) bp_malla_lote_uno(&m, l, k);
    l->pix[t] = m.pix;
    l->vistos[t] = m.vistos;
}

/* Deja en l las franjas de las filas [y0, y1) y dice si con ellas se tarda bastante menos que con un hilo: lo que cuesta preparar los
 * triángulos de cada parche, una vez por cada franja que toca, y pintar sus píxeles, entre los hilos. area es la de sus cajas. */
#define BP_MALLA_PIXEL 4u /* lo que cuesta un píxel; un triángulo, 40 */
static bool bp_malla_lote_compensa(bp_malla_lote *l, int y0, int y1, uint64_t area) {
    const int64_t alto = y1 - y0;
    l->y0 = y0;
    l->y1 = y1;
    l->franjas = 3 * l->hilos < BP_MALLA_FRANJAS ? 3 * l->hilos : BP_MALLA_FRANJAS;
    if (l->franjas > alto) l->franjas = (int)alto;
    if (alto <= 0) return true; /* no se ve ninguno: solo se cuentan */
    uint64_t una = 0, todas = 0;
    for (int k = 0; k < l->n; k++) {
        if (l->filas[k][2] == 0) continue;
        const int64_t a = ((l->filas[k][0] - y0 + 1) * (int64_t)l->franjas - 1) / alto, b = ((l->filas[k][1] - y0) * (int64_t)l->franjas - 1) / alto;
        una += (uint64_t)l->filas[k][2];
        todas += (uint64_t)l->filas[k][2] * (uint64_t)(b - a + 1);
    }
    const uint64_t pinta = area * BP_MALLA_PIXEL;
    return (todas * 40u + pinta) * 4u <= (una * 40u + pinta) * 3u * (uint64_t)l->hilos;
}

static void bp_malla_lote_pintar(bp_malla_lote *l) {
    bp_malla_ctx *m = l->m;
    const int trozos = (l->n + BP_MALLA_TROZO - 1) / BP_MALLA_TROZO;
    if (l->n == 0 || m->lleno) return;
    bp_p_repartir(bp_malla_lote_medir, l, trozos, l->hilos);
    bp_malla_medida z = l->medida[0];
    for (int t = 1; t < trozos; t++) {
        const bp_malla_medida *o = &l->medida[t];
        z.tri += o->tri;
        z.finos += o->finos;
        z.pix += o->pix;
        z.area += o->area;
        for (int e = 0; e < 2; e++) {
            if (o->caja[e] < z.caja[e]) z.caja[e] = o->caja[e];
            if (o->caja[2 + e] > z.caja[2 + e]) z.caja[2 + e] = o->caja[2 + e];
        }
    }
    if (m->tri + z.tri > BP_MALLA_MAX_TRI || m->finos + z.finos > BP_MALLA_MAX_FINOS || m->vistos + z.pix > BP_MALLA_MAX_VISTOS ||
        (z.tri + z.finos) * 40u + z.pix < BP_MALLA_LOTE_MIN ||
        !bp_malla_lote_compensa(l, z.caja[1], z.caja[3], z.area)) {
        for (int k = 0; k < l->n && !m->lleno; k++) bp_malla_lote_uno(m, l, k);
    } else {
        m->tri += (uint32_t)z.tri;
        m->finos += (uint32_t)z.finos;
        if (z.caja[0] < z.caja[2] && z.caja[1] < z.caja[3]) {
            if (m->aparte) bp_malla_pisar(m, z.caja[0], z.caja[1], z.caja[2], z.caja[3]);
            bp_p_repartir(bp_malla_lote_franja, l, l->franjas, l->hilos);
            for (int t = 0; t < l->franjas; t++) {
                m->pix += l->pix[t];
                m->vistos += l->vistos[t];
            }
        }
    }
    l->n = 0;
}

/* Una malla que ya se ha pintado igual para otra ventana (kripta_ventana_releido.inc). Con la caja de la superficie a cero, y sin otra que
 * la pise, lo que queda depende solo de la malla, la matriz, la superficie y el recorte: se guardan esos píxeles, con el recorte
 * detrás para compararlo. En lo gastado por la página, es como haberla pintado. */
typedef struct bp_malla_guarda {
    bp_releido_id id;
    bp_releido *x;    /* donde se va a guardar */
    bool vale, cara; /* se puede guardar; ya ha salido una vez */
    unsigned faltas;
} bp_malla_guarda;

static size_t bp_malla_fila(const bp_malla_ctx *m) { return (size_t)(m->caja[2] - m->caja[0]) * 4u * sizeof(float); }

static bool bp_malla_vacia(const bp_malla_ctx *m) {
    const size_t n = bp_malla_fila(m);
    static const uint8_t cero[16];
    for (int y = m->caja[1]; y < m->caja[3]; y++) {
        const uint8_t *f = (const uint8_t *)(m->surf->rgba + ((size_t)y * (size_t)m->surf->w + (size_t)m->caja[0]) * 4u);
        if (memcmp(f, cero, sizeof(cero)) != 0 || memcmp(f, f + sizeof(cero), n - sizeof(cero)) != 0) return false;
    }
    return true;
}

/* De la fila y de la caja, dónde van en x sus píxeles y su recorte. */
static uint8_t *bp_malla_px(const bp_malla_ctx *m, bp_releido *x, int y) {
    return x->d + sizeof(uint64_t) + (size_t)(y - m->caja[1]) * bp_malla_fila(m);
}
static uint8_t *bp_malla_recorte(const bp_malla_ctx *m, bp_releido *x, int y) {
    return bp_malla_px(m, x, m->caja[3]) + (size_t)(y - m->caja[1]) * (size_t)(m->caja[2] - m->caja[0]);
}

/* st, que da len bytes, con ctm en lo que dice m: si está, la pinta. Si no, deja en g lo que hace falta para guardarla después. */
static bool bp_malla_de_otra(const bp_val *st, size_t len, bp_mat ctm, bp_malla_ctx *m, bp_malla_guarda *g) {
    memset(g, 0, sizeof(*g));
    const bp_surface *s = m->surf;
    const int ancho = m->caja[2] - m->caja[0];
    /* con opacidad o fusión va aparte, y si no hay memoria para eso, aquí con ellas */
    if (!bp_vt_en_ventana() || m->aparte || m->alpha != 1.0f || m->bm != BP_BM_NORMAL || s->premul || s->rgba8_direct || ancho <= 0 ||
        m->caja[1] >= m->caja[3] || !bp_releido_id_de(st, BP_RELEIDO_MALLA, &g->id)) return false;
    g->id.len = len;
    g->id.m = ctm;
    g->id.w = s->w;
    g->id.h = s->h;
    memcpy(g->id.caja, m->caja, sizeof(g->id.caja));
    g->id.muestras = s->muestras;
    g->id.recorta = m->clip != NULL;
    g->faltas = bp_releido_faltas();
    bp_releido *x = bp_releido_buscar(m->doc, &g->id);
    if (x) {
        bool es = true;
        for (int y = m->caja[1]; m->clip && y < m->caja[3] && es; y++)
            es = memcmp(bp_malla_recorte(m, x, y), m->clip + (size_t)y * (size_t)s->w + (size_t)m->caja[0], (size_t)ancho) == 0;
        es = es && bp_malla_vacia(m);
        for (int y = m->caja[1]; es && y < m->caja[3]; y++)
            memcpy(s->rgba + ((size_t)y * (size_t)s->w + (size_t)m->caja[0]) * 4u, bp_malla_px(m, x, y), bp_malla_fila(m));
        if (es) memcpy(&m->pix, x->d, sizeof(m->pix));
        bp_releido_soltar(x);
        return es;
    }
    g->vale = true;
    g->cara = bp_releido_cara(m->doc, &g->id, false);
    if (!g->cara || !bp_malla_vacia(m)) return false;
    const size_t alto = (size_t)(m->caja[3] - m->caja[1]);
    g->x = bp_releido_nuevo(m->doc, &g->id, sizeof(uint64_t) + alto * (bp_malla_fila(m) + (m->clip ? (size_t)ancho : 0u)));
    return false;
}

/* m ya está pintada. */
static void bp_malla_a_otra(const bp_malla_ctx *m, bp_malla_guarda *g) {
    const uint64_t area = (uint64_t)(m->caja[2] - m->caja[0]) * (uint64_t)(m->caja[3] - m->caja[1]);
    if (!g->vale || m->lleno || g->faltas != bp_releido_faltas()) {
        bp_releido_soltar(g->x);
    } else if (g->x) {
        const bp_surface *s = m->surf;
        memcpy(g->x->d, &m->pix, sizeof(m->pix));
        for (int y = m->caja[1]; y < m->caja[3]; y++) {
            const size_t i = (size_t)y * (size_t)s->w + (size_t)m->caja[0];
            memcpy(bp_malla_px(m, g->x, y), s->rgba + i * 4u, bp_malla_fila(m));
            if (m->clip) memcpy(bp_malla_recorte(m, g->x, y), m->clip + i, (size_t)(m->caja[2] - m->caja[0]));
        }
        bp_releido_poner(m->doc, g->x);
    } else if (!g->cara && m->tri + m->vistos >= area / 2u) {
        (void)bp_releido_cara(m->doc, &g->id, true);
    }
    g->x = NULL;
}

/* Dibuja un sombreado de malla tipo 4, 5 (con lo dicho arriba), 6 o 7. Devuelve 0 si lo dibujó (aunque sea en parte) y
 * -1 si no. */
int bp_render_shading_mesh(bp_doc *doc, bp_arena *arena, const bp_val *sh_stm, bp_mat ctm,
                           const uint8_t *clip_mask, const int *caja, float alpha, bp_blend_mode bm,
                           bp_surface *surf, int num_threads) {
    if (!doc || !sh_stm || !surf || !surf->rgba || surf->w <= 0 || surf->h <= 0) return -1;
    bp_val *st = bp_resolve(doc, arena, (bp_val *)sh_stm);
    if (!st || st->type != BP_VAL_STREAM) return -1;
    bp_val *dict = st->u.stream.dict;
    if (!dict || dict->type != BP_VAL_DICT) return -1;
    int tipo = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "ShadingType"), 0);
    if (tipo < 4 || tipo > 7) return -1;
    const int64_t por_fila = tipo == 5 ? bp_val_int(bp_dict_get_resolved(doc, arena, dict, "VerticesPerRow"), 0) : 0;
    if (tipo == 5 && (por_fila < 2 || por_fila > (int64_t)BP_MALLA5_MAX_TRI)) return -1;
    const int vpr = (int)por_fila;
    int bcoord = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "BitsPerCoordinate"), 0);
    int bcomp = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "BitsPerComponent"), 0);
    int bflag = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "BitsPerFlag"), 0);
    if (bcoord != 1 && bcoord != 2 && bcoord != 4 && bcoord != 8 && bcoord != 12 && bcoord != 16 &&
        bcoord != 24 && bcoord != 32) return -1;
    if (bcomp != 1 && bcomp != 2 && bcomp != 4 && bcomp != 8 && bcomp != 12 && bcomp != 16) return -1;
    if (tipo != 5 && bflag != 2 && bflag != 4 && bflag != 8) return -1;

    bp_cs_info cs; /* como en el tipo 5: un espacio que no se entiende queda en el de omisión */
    bp_cs_init(doc, arena, bp_dict_get_resolved(doc, arena, dict, "ColorSpace"), &cs);
    bp_func_por_pixel(cs.tint_fn);
    bp_sh_func_set fn;
    bool has_fn = false;
    bp_val *fv = bp_dict_get_resolved(doc, arena, dict, "Function");
    if (fv) {
        if (!bp_sh_func_init(doc, arena, fv, &fn)) {
            bp_cs_destroy(&cs);
            return -1;
        }
        has_fn = true;
    }
    int nc = has_fn ? 1 : cs.n_comps;
    if (nc <= 0 || nc > BP_MALLA_MAX_COMPS) {
        if (has_fn) bp_sh_func_destroy(&fn);
        bp_cs_destroy(&cs);
        return -1;
    }
    double dec[4 + 2 * BP_MALLA_MAX_COMPS];
    for (int i = 0; i < 2 + BP_MALLA_MAX_COMPS; i++) {
        dec[2 * i] = 0.0;
        dec[2 * i + 1] = 1.0;
    }
    int dl = 0;
    bp_val *dv = bp_dict_get_resolved(doc, arena, dict, "Decode");
    if (dv) bp_read_num_array(doc, arena, dv, dec, 4 + 2 * nc, &dl);
    double mc = (bcoord == 32) ? 4294967295.0 : (double)((1ull << bcoord) - 1ull);
    double mk = (double)((1ull << bcomp) - 1ull);

    size_t len = 0;
    uint8_t *data = bp_decode_stream(doc, arena, st, &len);
    const size_t bv = (size_t)(2 * bcoord + nc * bcomp + 7) / 8u; /* bytes por vértice en el tipo 5 */
    if (!data || len == 0 || (tipo == 5 && len / bv / (size_t)vpr > 1 &&
                                (len / bv / (size_t)vpr - 1) * (size_t)(vpr - 1) > BP_MALLA5_MAX_TRI / 2u)) {
        free(data);
        if (has_fn) bp_sh_func_destroy(&fn);
        bp_cs_destroy(&cs);
        return -1;
    }
    bp_malla_v *filas = NULL; /* las dos últimas del tipo 5 */
    bp_malla_bits b = {data, len * 8u, 0};
    bp_malla_ctx m;
    memset(&m, 0, sizeof(m));
    m.doc = doc;
    m.surf = surf;
    m.tope = tipo == 5 ? BP_MALLA_MAX_PIX : UINT64_MAX;
    if (tipo == 5 && !has_fn) { /* una que se repinta muchas veces no vale lo que cuesta el color de cada píxel */
        const uint64_t hoja = (uint64_t)surf->w * (uint64_t)surf->h * BP_MALLA5_CAPAS + BP_MALLA5_MAX_TRI;
        if (hoja < m.tope) m.tope = hoja;
    }
    m.clip = clip_mask;
    m.caja[2] = surf->w;
    m.caja[3] = surf->h;
    if (caja) memcpy(m.caja, caja, sizeof(m.caja));
    m.alpha = alpha;
    m.bm = bm;
    bp_malla_lote *lote = NULL;
    bp_cs_info base = cs; /* el espacio en que se interpola */
    const bool indice = cs.kind == BP_CS_INDEXED && !has_fn;
    if (indice) {
        base.kind = cs.alt_kind;
        base.n_comps = cs.alt_comps;
    }
    m.cs = &base;
    m.fn = has_fn ? &fn : NULL;
    m.nc = indice ? cs.alt_comps : nc;
    m.n_out = cs.n_comps;
    m.cuenta = tipo == 5 || (has_fn && !fn.identity);
    m.t0 = 1e300;
    m.t1 = -1e300;
    bp_surface ts = {surf->w, surf->h, NULL, false, NULL, surf->muestras};
    if (alpha < 0.9999f || bm != BP_BM_NORMAL) {
        ts.rgba = (float *)malloc((size_t)surf->w * (size_t)surf->h * 4u * sizeof(float)); /* la limpia bp_malla_pisar */
        if (ts.rgba) {
            m.aparte = true;
            m.surf = &ts;
            m.clip = NULL;
            m.alpha = 1.0f;
            m.bm = BP_BM_NORMAL;
            m.pisado[0] = surf->w;
            m.pisado[1] = surf->h;
        }
    }
    bp_malla_guarda guarda = {.vale = false};
    if (tipo != 5 && bp_malla_de_otra(st, len, ctm, &m, &guarda)) {
        m.cuenta = false;
        goto fin;
    }

/* Lee un punto (a coordenadas del dispositivo) y un color. */
#define BP_MALLA_PUNTO(px, py) do { \
        uint64_t rx_, ry_; \
        if (!bp_malla_leer(&b, bcoord, &rx_) || !bp_malla_leer(&b, bcoord, &ry_)) goto fin; \
        double ux_ = dec[0] + (double)rx_ * (dec[1] - dec[0]) / mc; \
        double uy_ = dec[2] + (double)ry_ * (dec[3] - dec[2]) / mc; \
        (px) = ctm.a * ux_ + ctm.c * uy_ + ctm.e; \
        (py) = ctm.b * ux_ + ctm.d * uy_ + ctm.f; \
    } while (0)
#define BP_MALLA_COLOR(cv) do { \
        for (int k_ = 0; k_ < nc; k_++) { \
            uint64_t rc_; \
            if (!bp_malla_leer(&b, bcomp, &rc_)) goto fin; \
            (cv)[k_] = dec[4 + 2 * k_] + (double)rc_ * (dec[5 + 2 * k_] - dec[4 + 2 * k_]) / mk; \
        } \
        if (indice) bp_cs_indice(&cs, (cv)[0], (cv)); \
    } while (0)

otra:
    if (tipo == 4) {
        bp_malla_v va, vb, vc, nv;
        int tengo = 0; /* vértices del triángulo actual ya leídos (0..3) */
        while (!m.lleno && b.pos < b.nbits) {
            uint64_t f;
            if (!bp_malla_leer(&b, bflag, &f)) break;
            f &= 3u;
            memset(&nv, 0, sizeof(nv));
            BP_MALLA_PUNTO(nv.x, nv.y);
            BP_MALLA_COLOR(nv.c);
            bp_malla_alinear(&b);
            if (tengo < 3) { /* empezando un triángulo nuevo (bandera del primero, 0) */
                if (tengo == 0) va = nv;
                else if (tengo == 1) vb = nv;
                else vc = nv;
                tengo++;
                if (tengo == 3) bp_malla_tri(&m, &va, &vb, &vc);
                continue;
            }
            if (f == 1) {
                va = vb;
                vb = vc;
                vc = nv;
            } else if (f == 2) {
                vb = vc;
                vc = nv;
            } else { /* 0: triángulo nuevo */
                va = nv;
                tengo = 1;
                continue;
            }
            bp_malla_tri(&m, &va, &vb, &vc);
        }
    } else if (tipo == 5) {
        if (len / bv / 2u < (size_t)vpr) goto fin; /* no llega a dos filas */
        if (!filas) filas = (bp_malla_v *)malloc(2u * (size_t)vpr * sizeof(*filas));
        if (!filas) goto fin;
        const size_t nf = len / bv / (size_t)vpr;
        for (size_t j = 0; j < nf && !m.lleno; j++) {
            bp_malla_v *f = filas + (size_t)(j & 1) * (size_t)vpr;
            const bp_malla_v *g = filas + (size_t)(~j & 1) * (size_t)vpr;
            for (int i = 0; i < vpr; i++) {
                BP_MALLA_PUNTO(f[i].x, f[i].y);
                BP_MALLA_COLOR(f[i].c);
                bp_malla_alinear(&b);
            }
            for (int i = 0; j > 0 && i + 1 < vpr; i++) {
                bp_malla_tri(&m, &g[i], &g[i + 1], &f[i]);
                bp_malla_tri(&m, &g[i + 1], &f[i + 1], &f[i]);
            }
        }
    } else {
        bool tensor = (tipo == 7);
        /* Con función o tinta el color no se puede pedir desde varios hilos. Un parche ocupa como poco lo de uno con borde común. */
        const size_t cada = (size_t)(bflag + (tensor ? 24 : 16) * bcoord + 2 * nc * bcomp + 7) / 8u;
        if (num_threads > 1 && !has_fn && cs.kind != BP_CS_TINT && m.nc <= BP_MALLA_LOTE_COMPS && len / cada > 1) {
            const size_t caben = len / cada + 1u < BP_MALLA_LOTE ? len / cada + 1u : BP_MALLA_LOTE;
            lote = (bp_malla_lote *)calloc(1, sizeof(*lote));
            if (lote) {
                lote->m = &m;
                lote->tensor = tensor;
                lote->hilos = num_threads;
                lote->p = (bp_malla_leido *)malloc(caben * sizeof(*lote->p));
                lote->filas = (int (*)[3])malloc(caben * sizeof(*lote->filas));
                if (!lote->filas) {
                    free(lote->p);
                    lote->p = NULL;
                }
            }
        }
        int npts = tensor ? 16 : 12;
        double pts[16][2], prev[16][2];
        double col[4][BP_MALLA_MAX_COMPS], pcol[4][BP_MALLA_MAX_COMPS];
        bool hay_prev = false;
        memset(col, 0, sizeof(col));
        while (!m.lleno && b.pos < b.nbits) {
            uint64_t f;
            if (!bp_malla_leer(&b, bflag, &f)) break;
            f &= 3u;
            int desde = 0, cdesde = 0;
            if (f != 0) {
                if (!hay_prev) break;
                /* borde compartido del parche anterior: puntos y colores que pasan a ser 1-4 y c1-c2 */
                static const int bp_bordes[3][4] = {{3, 4, 5, 6}, {6, 7, 8, 9}, {9, 10, 11, 0}};
                static const int bp_bcol[3][2] = {{1, 2}, {2, 3}, {3, 0}};
                for (int k = 0; k < 4; k++) {
                    pts[k][0] = prev[bp_bordes[f - 1][k]][0];
                    pts[k][1] = prev[bp_bordes[f - 1][k]][1];
                }
                memcpy(col[0], pcol[bp_bcol[f - 1][0]], sizeof(col[0]));
                memcpy(col[1], pcol[bp_bcol[f - 1][1]], sizeof(col[1]));
                desde = 4;
                cdesde = 2;
            }
            for (int k = desde; k < npts; k++) BP_MALLA_PUNTO(pts[k][0], pts[k][1]);
            for (int k = cdesde; k < 4; k++) BP_MALLA_COLOR(col[k]);
            bp_malla_alinear(&b);
            if (lote && lote->p) {
                bp_malla_leido *p = &lote->p[lote->n++];
                memcpy(p->pts, pts, sizeof(pts));
                for (int k = 0; k < 4; k++) memcpy(p->col[k], col[k], (size_t)m.nc * sizeof(col[0][0]));
                if (lote->n == BP_MALLA_LOTE) bp_malla_lote_pintar(lote);
            } else {
                bp_malla_parche(&m, (const double (*)[2])pts, tensor, (const double (*)[BP_MALLA_MAX_COMPS])col);
            }
            memcpy(prev, pts, sizeof(prev));
            memcpy(pcol, col, sizeof(pcol));
            hay_prev = true;
        }
    }
#undef BP_MALLA_PUNTO
#undef BP_MALLA_COLOR
fin:
    if (lote) {
        bp_malla_lote_pintar(lote);
        free(lote->p);
        free(lote->filas);
        free(lote);
    }
    /* La del tipo 5 que no cabe la pinta entera bp_render_shading_type5, en vez de quedarse a medias. */
    if (m.cuenta && !(tipo == 5 && m.lleno)) {
        if (has_fn && m.pix > BP_MALLA_TABLA_PIX) {
            double lim[2];
            bp_sh_func_dominio(&fn, lim);
            m.t0 = fmax(m.t0, lim[0]);
            m.t1 = fmin(m.t1, lim[1]); /* si t0 >= t1, toda la malla es del color de t0 */
            m.tabla = (float (*)[4])calloc(BP_MALLA_TABLA, sizeof(*m.tabla));
        }
        m.cuenta = false;
        m.lleno = m.sin_finos = false;
        m.tri = m.finos = 0;
        m.pix = 0;
        b.pos = 0;
        goto otra;
    }
    for (int y = m.pisado[1]; m.aparte && y < m.pisado[3]; y++) {
        for (int x = m.pisado[0]; x < m.pisado[2]; x++) {
            const int i = y * surf->w + x;
            const float *q = ts.rgba + (size_t)i * 4u;
            const float al = clip_mask ? alpha * ((float)clip_mask[i] * (1.0f / 255.0f)) : alpha;
            if (q[3] > 0.0f && al > 0.0f) bp_composite_pixel(surf, i, q[0], q[1], q[2], al, bm);
        }
    }
    if (tipo != 5) bp_malla_a_otra(&m, &guarda);
    bp_cupo.trabajo += (int64_t)(len + m.pix);
    if (tipo != 5 && m.lleno) bp_pintura_dudosa();
    free(ts.rgba);
    free(m.tabla);
    free(filas);
    free(data);
    if (has_fn) bp_sh_func_destroy(&fn);
    bp_cs_destroy(&cs);
    return tipo == 5 && m.lleno ? -1 : 0;
}

/* Si el color de una malla de tipo 5 no se puede interpolar en RGB: con /Function lo que se interpola es t, y
 * fuera de los espacios de dispositivo lineales, los componentes (8.7.4.5.5 y 8.7.4.5.6). */
static bool bp_malla5_no_rgb(const bp_cs_info *cs, bool has_func) {
    return has_func || cs->cal.hay || (cs->kind != BP_CS_RGB && cs->kind != BP_CS_GRAY);
}

/* Una malla de tipo 5 con el color interpolado en su espacio o en t, sobre surf o, si hay, sobre out_rgba8.
 * false si no la ha pintado: es tan densa que basta con el color de los vértices. */
static bool bp_malla5_exacta(bp_doc *doc, bp_arena *arena, const bp_val *sh_stm, bp_mat ctm, const uint8_t *clip_mask,
                             float alpha, bp_blend_mode bm, bp_surface *surf, uint8_t *out_rgba8) {
    if (!out_rgba8) return bp_render_shading_mesh(doc, arena, sh_stm, ctm, clip_mask, NULL, alpha, bm, surf, 1) == 0;
    const size_t n = (size_t)surf->w * (size_t)surf->h * 4u;
    bp_surface ts = {surf->w, surf->h, (float *)calloc(n, sizeof(float)), false, NULL, 0.0f};
    if (!ts.rgba) return false;
    const bool hecho = bp_render_shading_mesh(doc, arena, sh_stm, ctm, NULL, NULL, 1.0f, BP_BM_NORMAL, &ts, 1) == 0;
    for (size_t i = 0; hecho && i < n; i++) out_rgba8[i] = (uint8_t)(bp_clampf(ts.rgba[i], 0.0f, 1.0f) * 255.0f + 0.5f);
    free(ts.rgba);
    return hecho;
}
