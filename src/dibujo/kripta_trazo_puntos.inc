/* SPDX-License-Identifier: AGPL-3.0-only */
/* Puntos (Kripta Studios, 2026-12-21): cobertura real de los puntos de menos de un píxel. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/dibujo/bp_rast.c lo incluye después de raster_aa_disk (usa stroke_put_px).
 *
 * ISO 32000-1, 8.5.3.2: un subcamino degenerado con remate redondo se pinta como un círculo de diámetro igual
 * al grosor (en el espacio de usuario; en el dispositivo, una elipse si la CTM no es una semejanza). Para
 * grosores de un píxel o más, K0 lo pinta con raster_aa_disk. Por debajo, K0 pinta un disco de un píxel con
 * el alfa multiplicado por el grosor, la compensación de las líneas (área proporcional al grosor), que en un
 * punto (área proporcional al cuadrado del grosor) sobrepinta. Aquí la cobertura de cada píxel es la fracción
 * de sus 8 x 8 muestras regulares, en (i + 1/2) / 8, que caen dentro de la elipse: una máscara de 64 bits por
 * píxel (bit 8 j + i para la muestra de la columna i y la fila j) y cobertura popcount / 64. Las muestras de un
 * punto las calculan las mismas funciones (punto_filas_de y punto_corte), con el centro redondeado a float, en todas
 * las rutas: el mismo punto da los mismos bits pintado solo, en una racha (bp_puntos_plano) o por bandas. */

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

/* Las filas de muestras [s0, s0 + n) que toca un punto con el centro a la altura cy: la s, con sus muestras en
 * y = (s + 1/2) / 8, corta la elipse en [cx + a, cx + b] (a > b si no la toca). Solo depende de la forma y de cy. */
typedef struct punto_filas {
    int64_t s0;
    int n;
    double a[8 * BP_PUNTO_LADO], b[8 * BP_PUNTO_LADO];
    double ancho; /* el mayor b - a, si la caja de un punto no recorta sus cortes: ninguno pasa de ex más 1/32, y ex <= 1.
                   * Si no, 0 */
} punto_filas;

/* Las filas de los puntos de forma f a la altura fy, limitadas a su caja y a las filas [y0, y1). El llamador garantiza
 * una altura finita a menos de 2 px de ellas. Fuera de línea: el mismo código, y así las mismas muestras, para todos los
 * llamadores (lo que queda por punto, punto_corte, no tiene productos inexactos que el compilador pueda fundir). */
__attribute__((noinline))
static void punto_filas_de(const bp_punto_forma *f, float fy, int y0, int y1, punto_filas *pf) {
    const double cy = fy;
    const int64_t py0 = (int64_t)floor(cy - f->ey);
    int64_t s0 = (int64_t)ceil((cy - f->ey) * 8.0 - 0.5);
    int64_t s1 = (int64_t)floor((cy + f->ey) * 8.0 - 0.5);
    if (s0 < py0 * 8) s0 = py0 * 8;
    if (s0 < (int64_t)y0 * 8) s0 = (int64_t)y0 * 8;
    if (s1 > py0 * 8 + 8 * BP_PUNTO_LADO - 1) s1 = py0 * 8 + 8 * BP_PUNTO_LADO - 1;
    if (s1 > (int64_t)y1 * 8 - 1) s1 = (int64_t)y1 * 8 - 1;
    pf->s0 = s0;
    pf->n = s1 >= s0 ? (int)(s1 - s0 + 1) : 0;
    double ancho = 0.0;
    bool dentro = f->ex <= 1.0;
    for (int i = 0; i < pf->n; i++) {
        pf->a[i] = 1.0;
        pf->b[i] = 0.0;
        double dy = ((double)(s0 + i) + 0.5) * 0.125 - cy;
        double bq = f->qb * dy;
        double disc = bq * bq - f->qa * (f->qc * dy * dy - 1.0);
        if (!(disc >= 0.0)) continue;
        double sq = sqrt(disc);
        const double a = (-bq - sq) / f->qa, b = (-bq + sq) / f->qa;
        pf->a[i] = a;
        pf->b[i] = b;
        if (b - a > ancho) ancho = b - a;
        dentro = dentro && a >= -f->ex - 0.03125 && b <= f->ex + 0.03125;
    }
    pf->ancho = dentro ? ancho : 0.0;
}

/* Las muestras [k0, k1] del corte [xa + a, xb + b] que caen en [kmin, kmax]; ninguna si k0 > k1. */
static inline void punto_corte(double xa, double a, double xb, double b, int64_t kmin, int64_t kmax, int64_t *k0,
                               int64_t *k1) {
    const double xl = xa + a, xr = xb + b;
    *k0 = (int64_t)ceil(xl * 8.0 - 0.5);
    *k1 = (int64_t)floor(xr * 8.0 - 0.5);
    if (*k0 < kmin) *k0 = kmin;
    if (*k1 > kmax) *k1 = kmax;
}

/* Las del punto de centro fx, limitadas a su caja y a las columnas [0, w), de las que está a menos de 2 px. */
static inline void punto_corte_suyo(const bp_punto_forma *f, float fx, double a, double b, int w, int64_t *k0,
                                  int64_t *k1) {
    *k0 = 1;
    *k1 = 0;
    if (a > b) return;
    const int64_t px0 = (int64_t)floor(fx - f->ex);
    const int64_t kmin = px0 * 8 > 0 ? px0 * 8 : 0;
    int64_t kmax = px0 * 8 + 8 * BP_PUNTO_LADO - 1;
    if (kmax > (int64_t)w * 8 - 1) kmax = (int64_t)w * 8 - 1;
    punto_corte(fx, a, fx, b, kmin, kmax, k0, k1);
}

/* Bits de las columnas de muestras [k0, k1] que caen en la columna de píxeles c (k0 y k1 la tocan). */
static inline uint64_t punto_bits(int64_t k0, int64_t k1, int64_t c) {
    int lo = (int)((k0 > c * 8 ? k0 : c * 8) - c * 8);
    int hi = (int)((k1 < c * 8 + 7 ? k1 : c * 8 + 7) - c * 8);
    return (uint64_t)((0xFFu >> (7 - hi)) & (0xFFu << lo) & 0xFFu);
}

/* Máscaras del punto de centro (fx, fy), a menos de 2 px de las columnas [0, w) y las filas [y0, y1), en ellas. false si
 * no cubre ninguna muestra. */
static bool punto_mascaras(const bp_punto_forma *f, float fx, float fy, int w, int y0, int y1,
                           punto_mascara *pm) {
    punto_filas pf;
    punto_filas_de(f, fy, y0, y1, &pf);
    pm->x0 = (int)floor(fx - f->ex);
    pm->y0 = (int)floor(fy - f->ey);
    memset(pm->m, 0, sizeof(pm->m));
    bool algo = false;
    for (int i = 0; i < pf.n; i++) {
        const int64_t s = pf.s0 + i;
        int64_t k0, k1;
        punto_corte_suyo(f, fx, pf.a[i], pf.b[i], w, &k0, &k1);
        if (k0 > k1) continue;
        uint64_t *fila = pm->m[s / 8 - pm->y0];
        for (int64_t c = k0 / 8; c <= k1 / 8; c++) fila[c - pm->x0] |= punto_bits(k0, k1, c) << (8 * (s & 7));
        algo = true;
    }
    return algo;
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
 * componer. El número de teselas de una racha lo acota quien la lleva (kripta_puntos_racha.inc). */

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
    p->piezas = (bp_pieza_px **)calloc(n, sizeof(bp_pieza_px *));
    p->p_libres = (bp_pieza_px **)malloc(n * sizeof(bp_pieza_px *));
    if (!p->tes || !p->usadas || !p->libres || !p->piezas || !p->p_libres) {
        free(p->tes);
        free(p->usadas);
        free(p->libres);
        free(p->piezas);
        free(p->p_libres);
        p->tes = p->libres = NULL;
        p->piezas = p->p_libres = NULL;
        p->usadas = NULL;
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

enum {
    TRAMOS_FILAS = 8 * BP_PUNTO_LADO + 8, /* filas de muestras abiertas: la caja de un punto y un píxel más */
    TRAMOS_SERIE = 32,                    /* puntos seguidos a la misma altura que se miran de una vez */
    TRAMOS_MAX = 1024                     /* tramos que salen de una vez */
};

/* Los tramos que salen (v, nv) y, en cada fila de muestras desde base, el que sigue abierto (ninguno si ta > tb). */
typedef struct tramos_abiertos {
    bp_punto_tramo *v;
    size_t nv;
    int64_t base, ta[TRAMOS_FILAS], tb[TRAMOS_FILAS];
    bool hay;
} tramos_abiertos;

static void tramos_soltar(tramos_abiertos *t) {
    if (!t->hay) return;
    for (int r = 0; r < TRAMOS_FILAS; r++) {
        if (t->ta[r] <= t->tb[r]) {
            t->v[t->nv++] = (bp_punto_tramo){(int32_t)(t->base + r), (int32_t)t->ta[r], (int32_t)t->tb[r]};
        }
    }
    t->hay = false;
}

/* Las filas de muestras [s0, s0 + n), n <= 8 * BP_PUNTO_LADO, pasan a estar entre las abiertas. */
static void tramos_situar(tramos_abiertos *t, int64_t s0, int n) {
    if (t->hay && (s0 < t->base || s0 + n > t->base + TRAMOS_FILAS)) tramos_soltar(t);
    if (t->hay) return;
    t->base = s0;
    for (int r = 0; r < TRAMOS_FILAS; r++) {
        t->ta[r] = 1;
        t->tb[r] = 0;
    }
    t->hay = true;
}

/* Las muestras [k0, k1] (ninguna si k0 > k1) de la fila s, que está entre las abiertas. */
static inline void tramos_unir(tramos_abiertos *t, int64_t s, int64_t k0, int64_t k1) {
    if (k0 > k1) return;
    int64_t *ta = &t->ta[s - t->base], *tb = &t->tb[s - t->base];
    if (*ta <= *tb && (k0 > *tb + 1 || k1 < *ta - 1)) {
        t->v[t->nv++] = (bp_punto_tramo){(int32_t)s, (int32_t)*ta, (int32_t)*tb};
        *ta = 1;
        *tb = 0;
    }
    if (*ta > *tb) {
        *ta = k0;
        *tb = k1;
    } else {
        if (k0 < *ta) *ta = k0;
        if (k1 > *tb) *tb = k1;
    }
}

#include "dibujo/kripta_trazo_piezas.inc" /* las piezas subpíxel, en el mismo plano */

/* OR de n tramos en el plano, los de sus filas (sin memoria para una tesela, esas muestras se componen en su sitio). */
static void plano_sumar(bp_puntos_plano *p, const bp_punto_tramo *v, size_t n) {
    for (; n > 0; v++, n--) {
        const int py = bp_tramo_fila(v);
        if (py < p->y0 || py >= p->y1) continue;
        if (v->s < 0) {
            bp_pieza_px *u = plano_pieza(p, v->k0 & 65535, py);
            if (u) u->q = cuenta_mas(u->q, v);
            continue;
        }
        const bool de_pieza = v->k0 < 0;
        const int32_t k0 = de_pieza ? ~v->k0 : v->k0;
        for (int c = k0 / 8; c <= v->k1 / 8; c++) {
            const uint64_t m = punto_bits(k0, v->k1, c) << (8 * (v->s & 7));
            bp_pieza_px *u = de_pieza ? plano_pieza(p, c, py) : NULL;
            uint64_t *q = u ? &u->m : plano_palabra(p, c, py);
            if (q) {
                *q |= m;
            } else {
                stroke_put_px(p->surf, p->clip, NULL, 0, 0, 0, c, py, (float)__builtin_popcountll(m) * (1.0f / 64.0f),
                              p->r, p->g, p->b, 1.0f, BP_BM_NORMAL);
            }
        }
    }
}
BP_X86_VERSION(void, plano_sumar, (bp_puntos_plano *p, const bp_punto_tramo *v, size_t n), (p, v, n))
void bp_puntos_plano_sumar(bp_puntos_plano *p, const bp_punto_tramo *v, size_t n) { BP_X86_FN(plano_sumar)(p, v, n); }

/* En v[TRAMOS_MAX], los tramos en las columnas [0, w) y las filas [y0, y1) de los primeros de los n puntos de centros c;
 * en hechos, cuántos puntos son (todos, si caben). Los puntos seguidos suelen solaparse: en cada fila de muestras, los
 * tramos que se tocan se juntan en uno (su unión), que sale cuando llega uno que no lo toca o las filas se alejan. */
__attribute__((noinline))
static size_t puntos_reducir(const bp_punto_forma *f, const float *c, size_t n, int w, int y0, int y1,
                             bp_punto_tramo *v, size_t *hechos) {
    tramos_abiertos t = {.v = v};
    punto_filas pf;
    float fy_filas = NAN; /* la altura de pf */
    size_t i = 0;
    /* Una serie saca a lo sumo los tramos abiertos y uno por punto y fila de su caja, y al final salen los abiertos. */
    while (i < n && t.nv + 2 * TRAMOS_FILAS + 8 * BP_PUNTO_LADO * TRAMOS_SERIE <= TRAMOS_MAX) {
        const float *s = c + 2 * i;
        const float fy = s[1];
        if (!bp_punto_cerca(s[0], fy, w, y0, y1)) {
            i++;
            continue;
        }
        if (fy != fy_filas) {
            punto_filas_de(f, fy, y0, y1, &pf);
            fy_filas = fy;
        }
        /* La serie: puntos a la misma altura, cada uno a menos de pf.ancho del anterior. */
        const size_t tope = n - i < TRAMOS_SERIE ? n - i : TRAMOS_SERIE;
        size_t m = 1;
        double cmin = s[0], cmax = s[0], paso = 0.0;
        for (; m < tope && s[2 * m + 1] == fy; m++) {
            const double cx = s[2 * m], d = fabs(cx - s[2 * m - 2]);
            if (!(d < pf.ancho)) break;
            if (d > paso) paso = d;
            if (cx < cmin) cmin = cx;
            if (cx > cmax) cmax = cx;
        }
        i += m;
        if (pf.n == 0) continue;
        tramos_situar(&t, pf.s0, pf.n);
        for (int k = 0; k < pf.n; k++) {
            const double a = pf.a[k], b = pf.b[k];
            int64_t k0, k1;
            if (a > b) continue;
            if (m > 1 && paso < b - a) {
                /* Cada corte [cx + a, cx + b] toca al del punto anterior (y redondear no cambia el orden): su unión va del
                 * primero por la izquierda al último por la derecha. Las cajas no los recortan (pf.ancho > 0). */
                punto_corte(cmin, a, cmax, b, 0, (int64_t)w * 8 - 1, &k0, &k1);
                tramos_unir(&t, pf.s0 + k, k0, k1);
                continue;
            }
            for (size_t j = 0; j < m; j++) {
                punto_corte_suyo(f, s[2 * j], a, b, w, &k0, &k1);
                tramos_unir(&t, pf.s0 + k, k0, k1);
            }
        }
    }
    tramos_soltar(&t);
    *hechos = i;
    return t.nv;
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

static void plano_componer(bp_puntos_plano *p) {
    for (int k = 0; k < p->n_usadas; k++) {
        int ti = p->usadas[k];
        uint64_t *t = p->tes[ti];
        int px0 = (ti % p->tw) * BP_PUNTOS_TESELA;
        int py0 = (ti / p->tw + p->ty0) * BP_PUNTOS_TESELA;
        if (p->piezas[ti]) {
            piezas_componer(p, ti, t, px0, py0);
            continue;
        }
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
BP_X86_VERSION(void, plano_componer, (bp_puntos_plano *p), (p))
void bp_puntos_plano_componer(bp_puntos_plano *p) { BP_X86_FN(plano_componer)(p); }

void bp_puntos_plano_liberar(bp_puntos_plano *p) {
    for (int k = 0; k < p->n_usadas; k++) free(p->tes[p->usadas[k]]);
    for (int k = 0; k < p->n_libres; k++) free(p->libres[k]);
    for (int k = 0; k < p->n_usadas; k++) free(p->piezas[p->usadas[k]]);
    for (int k = 0; k < p->n_p_libres; k++) free(p->p_libres[k]);
    free(p->tes);
    free(p->usadas);
    free(p->libres);
    free(p->piezas);
    free(p->p_libres);
    bp_puntos_plano_iniciar(p, p->w, p->y0, p->y1);
}

/* Los mismos discos de stroke_punto, en orden. Los centros vienen directamente del intérprete,
 * en el espacio de usuario. La transformación de cada uno es la del primer vértice del trazo. */
void bp_rast_discos(bp_surface *surf, const uint8_t *clip, const bp_mat *ctm, const double *centros,
                    size_t n, double radio, const float rgb[3]) {
    radio = punto_radio(radio);
    for (size_t i = 0; i < n; i++) {
        double x, y;
        bp_mat_apply(*ctm, centros[2 * i], centros[2 * i + 1], &x, &y);
        raster_aa_disk(surf, clip, NULL, 0, 0, 0, x, y, radio, 0, surf->h,
                       rgb[0], rgb[1], rgb[2], 1.0f, BP_BM_NORMAL);
    }
}
