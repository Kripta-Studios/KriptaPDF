/* SPDX-License-Identifier: AGPL-3.0-only */
/* Puntos (Kripta Studios, 2026-12-21): cobertura real de los puntos de menos de un píxel. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/bp_rast.c lo incluye después de raster_aa_disk (usa stroke_put_px).
 *
 * ISO 32000-1, 8.5.3.2: un subcamino degenerado con remate redondo se pinta como un círculo de diámetro igual
 * al grosor (en el espacio de usuario; en el dispositivo, una elipse si la CTM no es una semejanza). Para
 * grosores de un píxel o más, K0 lo pinta con raster_aa_disk. Por debajo, K0 pintaba un disco de un píxel con
 * el alfa multiplicado por el grosor, la compensación de las líneas (área proporcional al grosor), que en un
 * punto (área proporcional al cuadrado del grosor) sobrepinta. Aquí la cobertura de cada píxel es la fracción
 * de sus 8 x 8 muestras regulares, en (i + 1/2) / 8, que caen dentro de la elipse: una máscara de 64 bits por
 * píxel (bit 8 j + i para la muestra de la columna i y la fila j) y cobertura popcount / 64. Las muestras de un
 * punto las calcula una sola función (punto_muestras_de), con el centro redondeado a float, en todas las rutas: el
 * mismo punto da los mismos bits pintado solo, en una racha (bp_puntos_plano) o por bandas. */

/* Lado, en píxeles, de la caja de un punto: la elipse mide menos de 2 px en cada eje (ex, ey < 1). */
#define BP_PUNTO_LADO 3

typedef struct punto_mascara {
    int x0, y0;                                /* píxel de la esquina de la caja */
    uint64_t m[BP_PUNTO_LADO][BP_PUNTO_LADO];  /* [fila][columna] */
} punto_mascara;

bool bp_punto_forma_de(bp_mat ctm, double line_width, bp_punto_forma *f) {
    /* u = M^-1 (d - c) con M la parte lineal de la CTM: |u|² <= r² es (d - c)^T M^-T M^-1 (d - c) <= r². */
    double r = 0.5 * line_width;
    double det = ctm.a * ctm.d - ctm.b * ctm.c;
    double k = 1.0 / (det * det * r * r);
    f->qa = (ctm.d * ctm.d + ctm.b * ctm.b) * k;
    f->qb = -(ctm.c * ctm.d + ctm.a * ctm.b) * k;
    f->qc = (ctm.c * ctm.c + ctm.a * ctm.a) * k;
    f->ex = r * hypot(ctm.a, ctm.c);
    f->ey = r * hypot(ctm.b, ctm.d);
    return r > 0.0 && isfinite(k) && isfinite(f->qa) && isfinite(f->qb) && isfinite(f->qc) && f->qa > 0.0 &&
           f->qc > 0.0 && isfinite(f->ex) && isfinite(f->ey);
}

/* Las muestras de un punto: en la fila de muestras s0 + i (i < n), las columnas [k0[i], k1[i]] (ninguna si
 * k0[i] > k1[i]). La fila s tiene sus muestras en y = (s + 1/2) / 8, y la columna k en x = (k + 1/2) / 8. */
typedef struct punto_muestras {
    int64_t px0, py0; /* píxel de la esquina de la caja */
    int64_t s0;
    int n;
    int64_t k0[8 * BP_PUNTO_LADO], k1[8 * BP_PUNTO_LADO];
} punto_muestras;

/* Muestras del punto de centro (fx, fy), limitadas a su caja, a las columnas [0, w) y a las filas [y0, y1). El
 * llamador garantiza un centro finito a menos de 2 px de esas columnas y filas. false si no cubre ninguna.
 * Fuera de línea: el mismo código, y así las mismas muestras, para todos los llamadores. */
__attribute__((noinline))
static bool punto_muestras_de(const bp_punto_forma *f, float fx, float fy, int w, int y0, int y1,
                              punto_muestras *pt) {
    const double cx = fx, cy = fy;
    const int64_t px0 = (int64_t)floor(cx - f->ex);
    const int64_t py0 = (int64_t)floor(cy - f->ey);
    pt->px0 = px0;
    pt->py0 = py0;
    int64_t s0 = (int64_t)ceil((cy - f->ey) * 8.0 - 0.5);
    int64_t s1 = (int64_t)floor((cy + f->ey) * 8.0 - 0.5);
    if (s0 < py0 * 8) s0 = py0 * 8;
    if (s0 < (int64_t)y0 * 8) s0 = (int64_t)y0 * 8;
    if (s1 > py0 * 8 + 8 * BP_PUNTO_LADO - 1) s1 = py0 * 8 + 8 * BP_PUNTO_LADO - 1;
    if (s1 > (int64_t)y1 * 8 - 1) s1 = (int64_t)y1 * 8 - 1;
    pt->s0 = s0;
    pt->n = s1 >= s0 ? (int)(s1 - s0 + 1) : 0;
    const int64_t kmin = px0 * 8 > 0 ? px0 * 8 : 0;
    int64_t kmax = px0 * 8 + 8 * BP_PUNTO_LADO - 1;
    if (kmax > (int64_t)w * 8 - 1) kmax = (int64_t)w * 8 - 1;
    bool algo = false;
    for (int64_t s = s0; s <= s1; s++) {
        pt->k0[s - s0] = 1;
        pt->k1[s - s0] = 0;
        /* La fila de muestras y = (s + 1/2) / 8 corta la elipse en [xl, xr]. */
        double dy = ((double)s + 0.5) * 0.125 - cy;
        double bq = f->qb * dy;
        double disc = bq * bq - f->qa * (f->qc * dy * dy - 1.0);
        if (!(disc >= 0.0)) continue;
        double sq = sqrt(disc);
        double xl = cx + (-bq - sq) / f->qa;
        double xr = cx + (-bq + sq) / f->qa;
        int64_t k0 = (int64_t)ceil(xl * 8.0 - 0.5);
        int64_t k1 = (int64_t)floor(xr * 8.0 - 0.5);
        if (k0 < kmin) k0 = kmin;
        if (k1 > kmax) k1 = kmax;
        if (k0 > k1) continue;
        pt->k0[s - s0] = k0;
        pt->k1[s - s0] = k1;
        algo = true;
    }
    return algo;
}

/* Bits de las columnas de muestras [k0, k1] que caen en la columna de píxeles c (k0 y k1 la tocan). */
static inline uint64_t punto_bits(int64_t k0, int64_t k1, int64_t c) {
    int lo = (int)((k0 > c * 8 ? k0 : c * 8) - c * 8);
    int hi = (int)((k1 < c * 8 + 7 ? k1 : c * 8 + 7) - c * 8);
    return (uint64_t)((0xFFu >> (7 - hi)) & (0xFFu << lo) & 0xFFu);
}

/* Máscaras del punto de centro (fx, fy) (las muestras de punto_muestras_de). false si no cubre ninguna muestra. */
static bool punto_mascaras(const bp_punto_forma *f, float fx, float fy, int w, int y0, int y1,
                           punto_mascara *pm) {
    punto_muestras pt;
    if (!punto_muestras_de(f, fx, fy, w, y0, y1, &pt)) return false;
    pm->x0 = (int)pt.px0;
    pm->y0 = (int)pt.py0;
    memset(pm->m, 0, sizeof(pm->m));
    for (int i = 0; i < pt.n; i++) {
        const int64_t s = pt.s0 + i, k0 = pt.k0[i], k1 = pt.k1[i];
        if (k0 > k1) continue;
        uint64_t *fila = pm->m[s / 8 - pt.py0];
        for (int64_t c = k0 / 8; c <= k1 / 8; c++) fila[c - pt.px0] |= punto_bits(k0, k1, c) << (8 * (s & 7));
    }
    return true;
}

/* Un punto suelto, compuesto con su cobertura en las filas [band_y0, band_y1). */
static void raster_punto(bp_surface *surf, const uint8_t *clip_mask, double cx, double cy,
                         const bp_punto_forma *f, int band_y0, int band_y1,
                         float r, float g, float b, float a, bp_blend_mode bm) {
    if (!bp_punto_cerca(cx, cy, surf->w, band_y0, band_y1)) return;
    punto_mascara pm;
    if (!punto_mascaras(f, (float)cx, (float)cy, surf->w, band_y0, band_y1, &pm)) return;
    for (int fy = 0; fy < BP_PUNTO_LADO; fy++) {
        for (int fx = 0; fx < BP_PUNTO_LADO; fx++) {
            uint64_t m = pm.m[fy][fx];
            if (m == 0) continue;
            stroke_put_px(surf, clip_mask, NULL, 0, 0, 0, pm.x0 + fx, pm.y0 + fy,
                          (float)__builtin_popcountll(m) * (1.0f / 64.0f), r, g, b, a, bm);
        }
    }
}

/* ---- Plano de máscaras de una racha de puntos (unión) ----
 * Una racha de puntos opacos con la misma pintura se acumula aquí (OR de las máscaras) y se compone una sola
 * vez: pintar A y luego B del mismo color opaco es pintar A ∪ B (8.5.3.2 y el modelo de pintura de 11.3), y la
 * cobertura de cada píxel es la de la unión, sin la saturación de los bordes que da componer cada punto. Las
 * máscaras van en teselas de BP_PUNTOS_TESELA x BP_PUNTOS_TESELA píxeles que se piden al tocarlas y se reciclan al
 * componer. El número de teselas de una racha lo acota quien la lleva (kripta_puntos_lote.inc). */

void bp_puntos_plano_iniciar(bp_puntos_plano *p, int w, int y0, int y1) {
    memset(p, 0, sizeof(*p));
    p->w = w;
    p->y0 = y0;
    p->y1 = y1;
}

void bp_puntos_plano_abrir(bp_puntos_plano *p, bp_surface *surf, const uint8_t *clip_mask, float r, float g,
                           float b) {
    p->surf = surf;
    p->clip = clip_mask;
    p->r = r;
    p->g = g;
    p->b = b;
}

/* Directorio de las teselas de las filas [y0, y1), al poner el primer punto. */
static bool plano_directorio(bp_puntos_plano *p) {
    if (p->tes) return true;
    if (p->w <= 0 || p->y0 >= p->y1) return false;
    p->tw = (p->w - 1) / BP_PUNTOS_TESELA + 1;
    p->ty0 = p->y0 / BP_PUNTOS_TESELA;
    p->th = (p->y1 - 1) / BP_PUNTOS_TESELA - p->ty0 + 1;
    size_t n = (size_t)p->tw * (size_t)p->th;
    p->tes = (uint64_t **)calloc(n, sizeof(uint64_t *));
    p->usadas = (int *)malloc(n * sizeof(int));
    p->libres = (uint64_t **)malloc(n * sizeof(uint64_t *));
    if (!p->tes || !p->usadas || !p->libres) {
        free(p->tes);
        free(p->usadas);
        free(p->libres);
        p->tes = NULL;
        p->usadas = NULL;
        p->libres = NULL;
        return false;
    }
    return true;
}

/* La palabra del píxel (px, py) del plano, con su tesela pedida; NULL sin memoria para ella. */
static uint64_t *plano_palabra(bp_puntos_plano *p, int px, int py) {
    if (!plano_directorio(p)) return NULL;
    int ti = (py / BP_PUNTOS_TESELA - p->ty0) * p->tw + px / BP_PUNTOS_TESELA;
    uint64_t *t = p->tes[ti];
    if (!t) {
        t = p->n_libres > 0 ? p->libres[--p->n_libres]
                            : (uint64_t *)calloc(BP_PUNTOS_TESELA * BP_PUNTOS_TESELA, sizeof(uint64_t));
        if (!t) return NULL;
        p->tes[ti] = t;
        p->usadas[p->n_usadas++] = ti;
    }
    return &t[(py % BP_PUNTOS_TESELA) * BP_PUNTOS_TESELA + px % BP_PUNTOS_TESELA];
}

/* OR de n tramos en el plano, los de sus filas (sin memoria para una tesela, esas muestras se componen en su sitio). */
void bp_puntos_plano_sumar(bp_puntos_plano *p, const bp_punto_tramo *v, size_t n) {
    for (; n > 0; v++, n--) {
        const int py = v->s / 8;
        if (py < p->y0 || py >= p->y1) continue;
        for (int c = v->k0 / 8; c <= v->k1 / 8; c++) {
            const uint64_t m = punto_bits(v->k0, v->k1, c) << (8 * (v->s & 7));
            uint64_t *q = plano_palabra(p, c, py);
            if (q) {
                *q |= m;
            } else {
                stroke_put_px(p->surf, p->clip, NULL, 0, 0, 0, c, py, (float)__builtin_popcountll(m) * (1.0f / 64.0f),
                              p->r, p->g, p->b, 1.0f, BP_BM_NORMAL);
            }
        }
    }
}

enum {
    TRAMOS_FILAS = 8 * BP_PUNTO_LADO + 8, /* filas de muestras abiertas: la caja de un punto y un píxel más */
    TRAMOS_MAX = 1024                     /* tramos que salen de una vez */
};

/* En v[TRAMOS_MAX], los tramos en las columnas [0, w) y las filas [y0, y1) de los primeros de los n puntos de centros c;
 * en hechos, cuántos puntos son (todos, si caben). Los puntos seguidos suelen solaparse: en cada fila de muestras, los
 * tramos que se tocan se juntan en uno (su unión), que sale cuando llega uno que no lo toca o las filas se alejan. */
__attribute__((noinline))
static size_t puntos_reducir(const bp_punto_forma *f, const float *c, size_t n, int w, int y0, int y1,
                             bp_punto_tramo *v, size_t *hechos) {
    int64_t base = 0, ta[TRAMOS_FILAS], tb[TRAMOS_FILAS];
    bool hay = false;
    size_t nv = 0, i = 0;
    /* Un punto saca a lo sumo los tramos abiertos y uno por fila de su caja, y al final salen los abiertos. */
    for (; i < n && nv + 2 * TRAMOS_FILAS + 8 * BP_PUNTO_LADO <= TRAMOS_MAX; i++) {
        const float fx = c[2 * i], fy = c[2 * i + 1];
        if (!bp_punto_cerca(fx, fy, w, y0, y1)) continue;
        punto_muestras pt;
        if (!punto_muestras_de(f, fx, fy, w, y0, y1, &pt)) continue;
        if (hay && (pt.s0 < base || pt.s0 + pt.n > base + TRAMOS_FILAS)) {
            for (int r = 0; r < TRAMOS_FILAS; r++) {
                if (ta[r] <= tb[r]) v[nv++] = (bp_punto_tramo){(int32_t)(base + r), (int32_t)ta[r], (int32_t)tb[r]};
            }
            hay = false;
        }
        if (!hay) {
            base = pt.s0;
            for (int r = 0; r < TRAMOS_FILAS; r++) {
                ta[r] = 1;
                tb[r] = 0;
            }
            hay = true;
        }
        for (int k = 0; k < pt.n; k++) {
            const int64_t k0 = pt.k0[k], k1 = pt.k1[k];
            if (k0 > k1) continue;
            const int r = (int)(pt.s0 + k - base);
            if (ta[r] <= tb[r] && (k0 > tb[r] + 1 || k1 < ta[r] - 1)) {
                v[nv++] = (bp_punto_tramo){(int32_t)(base + r), (int32_t)ta[r], (int32_t)tb[r]};
                ta[r] = 1;
                tb[r] = 0;
            }
            if (ta[r] > tb[r]) {
                ta[r] = k0;
                tb[r] = k1;
            } else {
                if (k0 < ta[r]) ta[r] = k0;
                if (k1 > tb[r]) tb[r] = k1;
            }
        }
    }
    if (hay) {
        for (int r = 0; r < TRAMOS_FILAS; r++) {
            if (ta[r] <= tb[r]) v[nv++] = (bp_punto_tramo){(int32_t)(base + r), (int32_t)ta[r], (int32_t)tb[r]};
        }
    }
    *hechos = i;
    return nv;
}

size_t bp_puntos_tramos(const bp_punto_forma *f, const float *c, size_t n, int w, int h, bp_punto_tramo *v) {
    bp_punto_tramo t[TRAMOS_MAX];
    size_t nv = 0;
    for (size_t i = 0, k; i < n;) {
        const size_t nt = puntos_reducir(f, c + 2 * i, n - i, w, 0, h, t, &k);
        i += k;
        if (nv + nt > i) return 0;
        memcpy(v + nv, t, nt * sizeof(*t));
        nv += nt;
    }
    return nv;
}

void bp_puntos_plano_poner(bp_puntos_plano *p, const bp_punto_forma *f, const float *c, size_t n) {
    bp_punto_tramo t[TRAMOS_MAX];
    for (size_t i = 0, k; i < n; i += k) {
        bp_puntos_plano_sumar(p, t, puntos_reducir(f, c + 2 * i, n - i, p->w, p->y0, p->y1, t, &k));
    }
}

void bp_puntos_plano_componer(bp_puntos_plano *p) {
    for (int k = 0; k < p->n_usadas; k++) {
        int ti = p->usadas[k];
        uint64_t *t = p->tes[ti];
        int px0 = (ti % p->tw) * BP_PUNTOS_TESELA;
        int py0 = (ti / p->tw + p->ty0) * BP_PUNTOS_TESELA;
        for (int i = 0; i < BP_PUNTOS_TESELA * BP_PUNTOS_TESELA; i++) {
            uint64_t m = t[i];
            if (m == 0) continue;
            t[i] = 0;
            stroke_put_px(p->surf, p->clip, NULL, 0, 0, 0, px0 + i % BP_PUNTOS_TESELA, py0 + i / BP_PUNTOS_TESELA,
                          (float)__builtin_popcountll(m) * (1.0f / 64.0f), p->r, p->g, p->b, 1.0f, BP_BM_NORMAL);
        }
        p->tes[ti] = NULL;
        p->libres[p->n_libres++] = t;
    }
    p->n_usadas = 0;
}

void bp_puntos_plano_liberar(bp_puntos_plano *p) {
    for (int k = 0; k < p->n_usadas; k++) free(p->tes[p->usadas[k]]);
    for (int k = 0; k < p->n_libres; k++) free(p->libres[k]);
    free(p->tes);
    free(p->usadas);
    free(p->libres);
    bp_puntos_plano_iniciar(p, p->w, p->y0, p->y1);
}
