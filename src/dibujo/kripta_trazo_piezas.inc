/* SPDX-License-Identifier: AGPL-3.0-only */
/* Piezas subpíxel (Kripta Studios, 2026-12-23): segmentos cortos de menos de un píxel de grosor, con cualquier remate y en
 * cualquier dirección, y polígonos convexos rellenos que caben en un píxel. src/dibujo/kripta_trazo_puntos.inc lo incluye: van al
 * mismo plano que los puntos y se componen con ellos una sola vez, como su unión.
 *
 * Una pieza en el dispositivo es siempre un polígono convexo (el remate redondo, uno de 16 lados de la misma área), y de
 * él salen dos cosas: las muestras que cubre, como las de un punto, y el área exacta que tiene en cada píxel. Las muestras
 * dicen qué parte de unas piezas tapa a otras, pero de una sola dan una medida muy basta (una raya de una décima de píxel
 * pasa entre dos filas de muestras). El área es exacta, pero no sabe de solapes. Por eso cada píxel lleva, aparte de la
 * máscara de los puntos, la de las piezas y una cuenta: la suma A de las áreas y la H de las muestras tocadas, contando
 * cada una tantas veces como piezas la tocan. La cobertura es la de la unión de las dos máscaras más v (A - H / 64): lo que
 * se equivocan las muestras al medir las piezas, en la parte v en que se ven. v es el producto de dos:
 *   - lo que se ven entre ellas. Con P muestras distintas, 1 si no se solapan (P = H), y entonces queda A, exacta; si no,
 *     (P / H)^2: con piezas al azar y una media de z toques por muestra, P / H = (1 - e^-z) / z y el factor de menor
 *     varianza es e^-z, que se le parece (0,37 y 0,40 con z = 1; 0,14 y 0,19 con z = 2);
 *   - lo que dejan ver los puntos: de las P, las que no son también de un punto (sin ninguna, las que dejan libres).
 *
 * Las sumas son de enteros, y las corta un tope que no depende del orden: el resultado es el mismo se repartan como se
 * repartan las piezas entre llamadas, hilos y bandas. */

/* Cuenta de un píxel: el área en los 32 bits altos, las muestras en los bajos. */
#define CUENTA_LLENA ((uint64_t)1 << 62)                          /* 64 píxeles de área */
#define CUENTA_TOPES (CUENTA_LLENA | (uint64_t)1 << 63 | (uint64_t)1 << 31)

static inline uint64_t cuenta_mas(uint64_t q, const bp_punto_tramo *v) {
    return (q & CUENTA_TOPES) != 0 ? CUENTA_LLENA : q + ((uint64_t)(uint32_t)v->k1 << 32 | (uint32_t)v->k0 >> 16);
}

/* Las piezas del píxel (px, py), con las de su tesela pedidas; NULL sin memoria. */
static bp_pieza_px *plano_pieza(bp_puntos_plano *p, int px, int py) {
    if (!plano_palabra(p, px, py)) return NULL;
    const int ti = (py / BP_PUNTOS_TESELA - p->ty0) * p->tw + px / BP_PUNTOS_TESELA;
    bp_pieza_px *u = p->piezas[ti];
    if (!u) {
        u = p->n_p_libres > 0 ? p->p_libres[--p->n_p_libres]
                              : (bp_pieza_px *)calloc(BP_PUNTOS_TESELA * BP_PUNTOS_TESELA, sizeof(bp_pieza_px));
        if (!u) return NULL;
        p->piezas[ti] = u;
    }
    return &u[(py % BP_PUNTOS_TESELA) * BP_PUNTOS_TESELA + px % BP_PUNTOS_TESELA];
}

/* La cobertura de un píxel con las muestras m de los puntos y las piezas u. */
static float pieza_cobertura(uint64_t m, const bp_pieza_px *u) {
    const int todas = __builtin_popcountll(m | u->m);
    if (u->q == 0 || (u->q & CUENTA_TOPES) != 0 || todas == 64) return (float)todas * (1.0f / 64.0f);
    const int suyas = __builtin_popcountll(u->m), puntos = __builtin_popcountll(m);
    const double h = (double)(uint32_t)u->q, a = (double)(uint32_t)(u->q >> 32) * (1.0 / 16777216.0);
    double v = (double)(64 - puntos) * (1.0 / 64.0);
    if (suyas > 0) v = (double)(todas - puntos) * (double)suyas / (h * h);
    const double cob = (double)todas * (1.0 / 64.0) + v * (a - h * (1.0 / 64.0));
    return cob < 1.0 ? (float)cob : 1.0f;
}

/* Compone la tesela ti, de máscaras t, que lleva piezas, y las deja libres a las dos. */
static void piezas_componer(bp_puntos_plano *p, int ti, uint64_t *t, int px0, int py0) {
    bp_pieza_px *u = p->piezas[ti];
    for (int i = 0; i < BP_PUNTOS_TESELA * BP_PUNTOS_TESELA; i++) {
        if ((t[i] | u[i].m | u[i].q) == 0) continue;
        const float cob = pieza_cobertura(t[i], &u[i]);
        t[i] = u[i].m = u[i].q = 0;
        if (cob <= 0.0f) continue;
        stroke_put_px(p->surf, p->clip, NULL, 0, 0, 0, px0 + i % BP_PUNTOS_TESELA, py0 + i / BP_PUNTOS_TESELA, cob, p->r,
                      p->g, p->b, 1.0f, BP_BM_NORMAL);
    }
    p->tes[ti] = NULL;
    p->piezas[ti] = NULL;
    p->libres[p->n_libres++] = t;
    p->p_libres[p->n_p_libres++] = u;
}

#define PIEZA_UNO 1048576.0 /* 2^20: un píxel en las distancias de la clave */

/* bp_mat_scale, que son dos hypot: las piezas de una racha llegan casi siempre con la misma matriz. */
static double pieza_escala(bp_mat m) {
    static _Thread_local double a, b, c, d, escala;
    if (!(m.a == a && m.b == b && m.c == c && m.d == d)) {
        a = m.a; b = m.b; c = m.c; d = m.d;
        escala = bp_mat_scale(m);
    }
    return escala;
}

__attribute__((noinline))
bool bp_pieza_clave_de(const bp_pieza *pz, bp_mat ctm, double line_width, int line_cap, bp_pieza_clave *k) {
    memset(k, 0, sizeof(*k));
    k->n = pz->n;
    k->remate = -1;
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    for (int i = 1; i < pz->n; i++) {
        const double dx = ctm.a * pz->dx[i] + ctm.c * pz->dy[i], dy = ctm.b * pz->dx[i] + ctm.d * pz->dy[i];
        if (!bp_finito(dx) || !bp_finito(dy) || fabs(dx) > BP_PIEZA_LADO || fabs(dy) > BP_PIEZA_LADO) return false;
        if (dx < x0) x0 = dx;
        if (dx > x1) x1 = dx;
        if (dy < y0) y0 = dy;
        if (dy > y1) y1 = dy;
        k->qx[i] = (int32_t)floor(dx * PIEZA_UNO + 0.5);
        k->qy[i] = (int32_t)floor(dy * PIEZA_UNO + 0.5);
    }
    if (!pz->trazo) return pz->n >= 3 && x1 - x0 <= BP_PIEZA_LADO && y1 - y0 <= BP_PIEZA_LADO;
    const double lw_px = line_width * pieza_escala(ctm);
    const int64_t qx = k->qx[1], qy = k->qy[1];
    if (pz->n != 2 || (qx | qy) == 0 || !bp_finito(lw_px) || !(line_width > 0.0) || lw_px >= 1.0 ||
        (float)lw_px <= 1e-6f || qx * qx + qy * qy > (int64_t)1 << 40) { /* de más de un píxel, PIEZA_UNO al cuadrado */
        return false;
    }
    k->remate = line_cap;
    k->m[0] = ctm.a;
    k->m[1] = ctm.b;
    k->m[2] = ctm.c;
    k->m[3] = ctm.d;
    k->grosor = line_width;
    return true;
}

/* ¿Es convexo, y da una sola vuelta, el polígono de k? En signo, el de su área. */
static bool pieza_convexa(const bp_pieza_clave *k, int *signo) {
    bool mas = false, menos = false;
    int64_t area = 0;
    for (int i = 0; i < k->n; i++) {
        const int j = (i + 1) % k->n, l = (i + 2) % k->n;
        const int64_t e = (int64_t)(k->qx[j] - k->qx[i]) * (k->qy[l] - k->qy[j]) -
                          (int64_t)(k->qy[j] - k->qy[i]) * (k->qx[l] - k->qx[j]);
        const int64_t t = (int64_t)k->qx[i] * k->qy[j] - (int64_t)k->qx[j] * k->qy[i]; /* con el primer vértice */
        mas = mas || e > 0 || t > 0;
        menos = menos || e < 0 || t < 0;
        area += t;
    }
    *signo = area < 0 ? -1 : 1;
    return area != 0 && !(mas && menos);
}

/* En h, la envolvente convexa de los n puntos de p, que ordena; devuelve sus vértices (h: n + 1). */
static int pieza_envolvente(bp_pt *p, int n, bp_pt *h) {
    for (int i = 1; i < n; i++) {
        const bp_pt q = p[i];
        int j = i;
        for (; j > 0 && (p[j - 1].x > q.x || (p[j - 1].x == q.x && p[j - 1].y > q.y)); j--) p[j] = p[j - 1];
        p[j] = q;
    }
    int m = 0;
    for (int vuelta = 0, base = 1; vuelta < 2; vuelta++) {
        for (int i = vuelta; i < n; i++) {
            const bp_pt q = p[vuelta ? n - 1 - i : i];
            while (m > base && (h[m - 1].x - h[m - 2].x) * (q.y - h[m - 2].y) -
                                   (h[m - 1].y - h[m - 2].y) * (q.x - h[m - 2].x) <= 0.0) {
                m--;
            }
            h[m++] = q;
        }
        base = m;
    }
    return m - 1;
}

__attribute__((noinline))
bool bp_pieza_forma_de(const bp_pieza_clave *k, bp_pieza_forma *f) {
    enum { REDONDO = 16 };
    bp_pt p[2 * REDONDO], h[2 * REDONDO + 1];
    int n = 0;
    memset(f, 0, sizeof(*f));
    if (k->remate < 0) {
        int signo;
        if (!pieza_convexa(k, &signo)) return false;
        for (int i = 0; i < k->n; i++) {
            const int j = signo > 0 ? i : k->n - 1 - i;
            h[n++] = (bp_pt){k->qx[j] / PIEZA_UNO, k->qy[j] / PIEZA_UNO};
        }
    } else {
        const double a = k->m[0], b = k->m[1], c = k->m[2], d = k->m[3], r = 0.5 * k->grosor, det = a * d - b * c;
        const double vx = k->qx[1] / PIEZA_UNO, vy = k->qy[1] / PIEZA_UNO; /* de un extremo al otro */
        if (k->remate == 1) {
            /* cos y sen de 22,5° i, por el radio con el que el polígono tiene el área del círculo */
            static const double cs[REDONDO / 4 + 1] = {1.0, 0.92387953251128674, 0.70710678118654752,
                                                       0.38268343236508977, 0.0};
            const double R = r * 1.0130015562559769;
            for (int i = 0; i < REDONDO; i++) {
                const int q = i / 4, s = i % 4;
                const double co = cs[s], si = cs[4 - s];
                const double ux = R * (q == 0 ? co : q == 1 ? -si : q == 2 ? -co : si);
                const double uy = R * (q == 0 ? si : q == 1 ? co : q == 2 ? -si : -co);
                const double ex = a * ux + c * uy, ey = b * ux + d * uy;
                p[2 * i] = (bp_pt){ex, ey};
                p[2 * i + 1] = (bp_pt){ex + vx, ey + vy};
            }
            n = 2 * REDONDO;
        } else {
            /* La dirección, en el espacio de usuario; ahí el ancho le es perpendicular. */
            double ux = (d * vx - c * vy) / det, uy = (a * vy - b * vx) / det;
            const double l = hypot(ux, uy);
            ux *= r / l;
            uy *= r / l;
            const double nx = c * ux - a * uy, ny = d * ux - b * uy;
            const double sx = k->remate == 2 ? a * ux + c * uy : 0.0, sy = k->remate == 2 ? b * ux + d * uy : 0.0;
            p[0] = (bp_pt){-sx - nx, -sy - ny};
            p[1] = (bp_pt){-sx + nx, -sy + ny};
            p[2] = (bp_pt){vx + sx - nx, vy + sy - ny};
            p[3] = (bp_pt){vx + sx + nx, vy + sy + ny};
            n = 4;
        }
        for (int i = 0; i < n; i++) {
            if (!bp_finito(p[i].x) || !bp_finito(p[i].y)) return false;
        }
        n = pieza_envolvente(p, n, h);
        if (n < 3 || n > BP_PIEZA_LADOS) return false;
    }
    double x0 = h[0].x, x1 = h[0].x, y0 = h[0].y, y1 = h[0].y;
    for (int i = 1; i < n; i++) {
        if (h[i].x < x0) x0 = h[i].x;
        if (h[i].x > x1) x1 = h[i].x;
        if (h[i].y < y0) y0 = h[i].y;
        if (h[i].y > y1) y1 = h[i].y;
    }
    f->cx = 0.5 * (x0 + x1);
    f->cy = 0.5 * (y0 + y1);
    f->ex = 0.5 * (x1 - x0);
    f->ey = 0.5 * (y1 - y0);
    f->n = n;
    double area = 0.0;
    for (int i = 0; i < n; i++) {
        f->x[i] = h[i].x - f->cx;
        f->y[i] = h[i].y - f->cy;
    }
    for (int i = 0; i < n; i++) {
        const int j = i + 1 < n ? i + 1 : 0;
        area += 0.5 * (f->x[i] + f->x[j]) * (f->y[j] - f->y[i]);
    }
    if (!(area > 0.0) || !(f->ex <= 1.0) || !(f->ey <= 1.0)) return false;
    f->area = (uint32_t)(area * 16777216.0 + 0.5);
    return true;
}

/* Las piezas de una forma con el centro a la altura cy: sus filas de muestras y, en cada fila de píxeles que tocan, sus
 * lados (los que no son horizontales, cortados a la fila) y su área. */
typedef struct pieza_filas {
    punto_filas pf;
    int py0, np;
    struct pieza_franja {
        int n;
        uint32_t area;
        double x0[BP_PIEZA_LADOS], x1[BP_PIEZA_LADOS], dy[BP_PIEZA_LADOS];
    } fr[BP_PUNTO_LADO];
} pieza_filas;

__attribute__((noinline))
static void pieza_filas_de(const bp_pieza_forma *f, float fy, int h, pieza_filas *t) {
    const double cy = fy;
    int64_t s0 = (int64_t)ceil((cy - f->ey) * 8.0 - 0.5), s1 = (int64_t)floor((cy + f->ey) * 8.0 - 0.5);
    if (s0 < 0) s0 = 0;
    if (s1 > (int64_t)h * 8 - 1) s1 = (int64_t)h * 8 - 1;
    if (s1 > s0 + 8 * BP_PUNTO_LADO - 1) s1 = s0 + 8 * BP_PUNTO_LADO - 1;
    punto_filas *pf = &t->pf;
    pf->s0 = s0;
    pf->n = s1 >= s0 ? (int)(s1 - s0 + 1) : 0;
    pf->ancho = 0.0;
    for (int i = 0; i < pf->n; i++) {
        const double y = ((double)(s0 + i) + 0.5) * 0.125 - cy;
        double a = 4.0, b = -4.0;
        for (int k = 0; k < f->n; k++) {
            const int l = k + 1 < f->n ? k + 1 : 0;
            const double ya = f->y[k], yb = f->y[l], xa = f->x[k], xb = f->x[l];
            if ((ya < y && yb < y) || (ya > y && yb > y) || ya == yb) continue;
            const double x = xa + (xb - xa) * ((y - ya) / (yb - ya));
            if (x < a) a = x;
            if (x > b) b = x;
        }
        pf->a[i] = a;
        pf->b[i] = b;
        if (b - a > pf->ancho) pf->ancho = b - a;
    }
    int p0 = (int)floor(cy - f->ey), p1 = (int)floor(cy + f->ey);
    const bool una = p0 == p1;
    if (p0 < 0) p0 = 0;
    if (p1 > h - 1) p1 = h - 1;
    t->py0 = p0;
    t->np = 0;
    for (int py = p0; py <= p1 && t->np < BP_PUNTO_LADO; py++) {
        struct pieza_franja *r = &t->fr[t->np++];
        const double arriba = una ? -4.0 : py - cy, abajo = una ? 4.0 : py + 1 - cy;
        double area = 0.0;
        r->n = 0;
        for (int k = 0; k < f->n; k++) {
            const int l = k + 1 < f->n ? k + 1 : 0;
            double xa = f->x[k], ya = f->y[k], xb = f->x[l], yb = f->y[l];
            if (ya == yb || (ya <= arriba && yb <= arriba) || (ya >= abajo && yb >= abajo)) continue;
            const double m = (xb - xa) / (yb - ya), x = xa, y = ya;
            if (ya < arriba) xa = x + (arriba - y) * m, ya = arriba;
            else if (ya > abajo) xa = x + (abajo - y) * m, ya = abajo;
            if (yb < arriba) xb = x + (arriba - y) * m, yb = arriba;
            else if (yb > abajo) xb = x + (abajo - y) * m, yb = abajo;
            r->x0[r->n] = xa;
            r->x1[r->n] = xb;
            r->dy[r->n++] = yb - ya;
            area += 0.5 * (xa + xb) * (yb - ya);
        }
        r->area = una ? f->area : area > 0.0 ? (uint32_t)(area * 16777216.0 + 0.5) : 0u;
    }
}

/* El área de la franja a la izquierda de la vertical x = t: la integral de min(x, t) dy por su contorno (lo que cierra
 * la franja por arriba y por abajo es horizontal y no suma). */
__attribute__((noinline))
static uint32_t franja_hasta(const struct pieza_franja *r, double t) {
    double area = 0.0;
    for (int k = 0; k < r->n; k++) {
        const double a = r->x0[k], b = r->x1[k];
        const double lo = a < b ? a : b, hi = a < b ? b : a;
        double media = 0.5 * (a + b);
        if (lo >= t) {
            media = t;
        } else if (hi > t) {
            const double u = (t - lo) / (hi - lo);
            media = u * 0.5 * (lo + t) + (1.0 - u) * t;
        }
        area += media * r->dy[k];
    }
    const uint32_t s = area > 0.0 ? (uint32_t)(area * 16777216.0 + 0.5) : 0u;
    return s < r->area ? s : r->area;
}

__attribute__((noinline))
size_t bp_piezas_reducir(const bp_pieza_forma *f, const float *c, size_t n, int w, int h, bp_punto_tramo *v,
                         size_t *hechas) {
    /* Columnas de píxeles que toca una serie: cada pieza está a menos de su ancho de la anterior. */
    enum { COLS = 2 * TRAMOS_SERIE + 8, APORTES = 9 * TRAMOS_SERIE };
    const bp_punto_forma caja = {0.0, 0.0, 0.0, f->ex, f->ey};
    tramos_abiertos t = {.v = v};
    pieza_filas pz;
    float fy_filas = NAN;
    bool hay_filas = false;
    uint32_t area[BP_PUNTO_LADO][COLS], toca[BP_PUNTO_LADO][COLS];
    size_t i = 0;
    while (i < n && t.nv + 2 * TRAMOS_FILAS + 8 * BP_PUNTO_LADO * TRAMOS_SERIE + APORTES <= BP_PIEZAS_TRAMOS) {
        const float *s = c + 2 * i;
        const float fy = s[1];
        if (!bp_punto_cerca(s[0], fy, w, 0, h)) {
            i++;
            continue;
        }
        if (!hay_filas || fy != fy_filas) {
            pieza_filas_de(f, fy, h, &pz);
            fy_filas = fy;
            hay_filas = true;
        }
        const size_t tope = n - i < TRAMOS_SERIE ? n - i : TRAMOS_SERIE;
        size_t m = 1;
        double cmin = s[0], cmax = s[0], paso = 0.0;
        for (; m < tope && s[2 * m + 1] == fy; m++) {
            const double cx = s[2 * m], d = fabs(cx - s[2 * m - 2]);
            if (!(d < pz.pf.ancho) || !(cx > -2.0 && cx < (double)w + 2.0)) break;
            if (d > paso) paso = d;
            if (cx < cmin) cmin = cx;
            if (cx > cmax) cmax = cx;
        }
        i += m;
        const int col0 = (int)floor(cmin - f->ex) - 1;
        const int cols = (int)floor(cmax + f->ex) + 2 - col0;
        memset(area[0], 0, sizeof(area[0][0]) * (size_t)cols);
        memset(toca[0], 0, sizeof(toca[0][0]) * (size_t)cols);
        for (int r = 1; r < pz.np; r++) {
            memset(area[r], 0, sizeof(area[0][0]) * (size_t)cols);
            memset(toca[r], 0, sizeof(toca[0][0]) * (size_t)cols);
        }
        for (int r = 0; r < pz.np; r++) {
            const struct pieza_franja *fr = &pz.fr[r];
            for (size_t j = 0; j < m; j++) {
                const double cx = s[2 * j];
                const int a = (int)floor(cx - f->ex), b = (int)floor(cx + f->ex);
                uint32_t antes = 0;
                for (int px = a; px < b; px++) {
                    const uint32_t hasta = franja_hasta(fr, px + 1 - cx);
                    if (hasta > antes) {
                        area[r][px - col0] += hasta - antes;
                        antes = hasta;
                    }
                }
                area[r][b - col0] += fr->area - antes;
            }
        }
        if (pz.pf.n > 0) tramos_situar(&t, pz.pf.s0, pz.pf.n);
        for (int k = 0; k < pz.pf.n; k++) {
            const double a = pz.pf.a[k], b = pz.pf.b[k];
            if (a > b) continue;
            const int64_t fila = pz.pf.s0 + k;
            uint32_t *q = toca[(int)(fila / 8) - pz.py0];
            const bool junta = m > 1 && paso < b - a;
            for (size_t j = 0; j < m; j++) {
                int64_t k0, k1;
                punto_corte_suyo(&caja, s[2 * j], a, b, w, &k0, &k1);
                if (k0 > k1) continue;
                for (int64_t px = k0 / 8; px <= k1 / 8; px++) {
                    q[px - col0] += (uint32_t)((k1 < px * 8 + 7 ? k1 : px * 8 + 7) - (k0 > px * 8 ? k0 : px * 8) + 1);
                }
                if (!junta) tramos_unir(&t, fila, k0, k1);
            }
            if (junta) { /* como en puntos_reducir: su unión es un solo corte */
                int64_t k0, k1;
                punto_corte(cmin, a, cmax, b, 0, (int64_t)w * 8 - 1, &k0, &k1);
                tramos_unir(&t, fila, k0, k1);
            }
        }
        for (int r = 0; r < pz.np; r++) {
            for (int q = 0; q < cols; q++) {
                const int px = col0 + q;
                if ((area[r][q] | toca[r][q]) == 0 || px < 0 || px >= w) continue;
                t.v[t.nv++] = (bp_punto_tramo){~(pz.py0 + r), (int32_t)(toca[r][q] << 16 | (uint32_t)px),
                                               (int32_t)area[r][q]};
            }
        }
    }
    tramos_soltar(&t);
    for (size_t k = 0; k < t.nv; k++) {
        if (v[k].s >= 0) v[k].k0 = ~v[k].k0;
    }
    *hechas = i;
    return t.nv;
}
