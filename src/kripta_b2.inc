/* SPDX-License-Identifier: AGPL-3.0-only */
/* B2 (Kripta Studios, 2026-12-19): periodo de los rellenos con patrón de mosaico que van por la media exacta por
 * área (kripta_pat_area.inc). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/bp_mesh_pat.c lo incluye
 * solo con KRIPTA_B2, justo antes de bp_pat_worker.
 *   Si los dos vectores de la red del mosaico del nodo de partida son, en el dispositivo, traslaciones enteras
 * de píxeles en los ejes (P, 0) y (0, Q), el color de cada píxel se repite con periodo P x Q (salvo una deriva
 * total < BP_B2_PER_DERIVA px). Se calcula un solo periodo, por trozos de filas y a demanda de los hilos que
 * pintan (bp_b2_trozo), y los demás píxeles lo copian, cada uno con su máscara y su alfa. Con B1, el periodo
 * opaco también se guarda en RGBA8 (con la conversión de la página) para las franjas que el relleno tapa
 * enteras (kripta_bg1_tub.inc, bp_b2_franja_directa). Es una condición geométrica del relleno, no del fichero.
 * Los píxeles del borde del relleno (no enteros dentro del rectángulo) se calculan uno a uno (bp_pa_pintar). */
#ifndef BP_B2_INC
#define BP_B2_INC

#include <sched.h>

/* Periodo: lado máximo y deriva total admitida (en píxeles) entre el periodo y su copia más lejana. */
#define BP_B2_PER_MAX 4096
#define BP_B2_PER_DERIVA 1e-7

typedef struct bp_b2_ctx {
    const bp_pat_job *j;
    bp_surface *surf;
    int w;
    bool fast_norm;
    float *per;   /* si no es NULL, se escribe aquí el periodo (r, g, b, cobertura) y no la superficie */
    int px0, py0, pP;
} bp_b2_ctx;

/* Escribe el píxel (px, py) con color (r, g, b) y cobertura cov (0: no se pinta), como K0. */
static inline void bp_b2_emitir(const bp_b2_ctx *c, int px, int py, float r, float g, float b, float cov) {
    if (c->per) {
        float *q = c->per + ((size_t)(py - c->py0) * (size_t)c->pP + (size_t)(px - c->px0)) * 4u;
        q[0] = r; q[1] = g; q[2] = b; q[3] = cov;
        return;
    }
    if (cov <= 0.0f) return;
    const int idx = py * c->w + px;
    float ca = c->j->alpha;
    if (c->j->clip_mask) {
        uint8_t cm = c->j->clip_mask[idx];
        if (cm == 0) return;
        ca *= (float)cm * (1.0f / 255.0f);
    }
    bp_pat_write_px(c->surf, idx, r, g, b, ca * cov, c->j->bm, c->fast_norm);
}

static void bp_b2_ctx_iniciar(bp_b2_ctx *c, const bp_pat_job *j) {
    c->j = j;
    c->surf = j->surf;
    c->w = j->surf->w;
    c->fast_norm = (j->bm == BP_BM_NORMAL && !j->surf->premul);
    c->per = NULL;
    c->px0 = c->py0 = c->pP = 0;
}

/* Píxeles enteros dentro del relleno, en las columnas del trabajo y las filas [y0, y1). */
static void bp_b2_dentro(const bp_pat_job *j, int y0, int y1, int *ax0, int *ax1, int *ay0, int *ay1) {
    *ax0 = j->ix0; *ax1 = j->ix1; *ay0 = y0; *ay1 = y1;
    if (!j->exact_int_rect) {
        const double fx0 = ceil(j->rx0), fx1 = floor(j->rx1);
        const double fy0 = ceil(j->ry0), fy1 = floor(j->ry1);
        if (fx0 > (double)*ax0) *ax0 = fx0 < (double)*ax1 ? (int)fx0 : *ax1;
        if (fx1 < (double)*ax1) *ax1 = fx1 > (double)*ax0 ? (int)fx1 : *ax0;
        if (fy0 > (double)*ay0) *ay0 = fy0 < (double)*ay1 ? (int)fy0 : *ay1;
        if (fy1 < (double)*ay1) *ay1 = fy1 > (double)*ay0 ? (int)fy1 : *ay0;
    }
}

/* Periodo perezoso: P x Q píxeles en trozos de BP_B2_TROZO filas. Cada trozo lo calcula el primer
 * hilo que lo necesita (estado 0 -> 1 con CAS); los que lo necesitan mientras tanto esperan a que ese
 * hilo, que está calculando, lo marque hecho. Así el periodo se reparte entre los hilos que pintan,
 * sin un reparto aparte. */
#define BP_B2_TROZO 2

typedef struct bp_b2_per bp_b2_per;
struct bp_b2_per {
    float *f;        /* P x Q x (r, g, b, cobertura) */
    uint8_t *b8;     /* P x Q RGBA8: conv8(r, g, b, 1), si conv8 */
    float *covmin;   /* por trozo */
    int *estado;     /* por trozo: 0 libre, 1 calculando, 2 hecho, 3 hecho sin b8 */
    int P, Q, px0, py0;
    int ax0, ax1, ay0, ay1; /* píxeles enteros dentro del relleno */
    int ntrozos;
    void (*conv8)(const float *src, uint8_t *dst, size_t npx); /* bp_conv_worker, desde bp_render.c */
};

static void bp_b2_trozo(const bp_pat_job *j, bp_b2_per *pr, int t) {
    int e = __atomic_load_n(&pr->estado[t], __ATOMIC_ACQUIRE);
    if (e >= 2) return;
    int libre = 0;
    if (e == 0 && __atomic_compare_exchange_n(&pr->estado[t], &libre, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        const int r0 = t * BP_B2_TROZO;
        const int r1 = r0 + BP_B2_TROZO < pr->Q ? r0 + BP_B2_TROZO : pr->Q;
        bp_b2_ctx c;
        bp_b2_ctx_iniciar(&c, j);
        c.per = pr->f;
        c.px0 = pr->px0;
        c.py0 = pr->py0;
        c.pP = pr->P;
        bp_pa_est raiz;
        if (bp_pa_raiz(j, &raiz)) {
            for (int py = pr->py0 + r0; py < pr->py0 + r1; py++) {
                for (int px = pr->px0; px < pr->px0 + pr->P; px++) {
                    float v[4];
                    bp_pa_media(&raiz, (double)px, (double)py, (double)px + 1.0, (double)py + 1.0, v);
                    bp_b2_emitir(&c, px, py, v[0], v[1], v[2], v[3]);
                }
            }
        }
        const size_t i0 = (size_t)r0 * (size_t)pr->P, i1 = (size_t)r1 * (size_t)pr->P;
        float cm = 1.0f;
        for (size_t i = i0; i < i1; i++) cm = pr->f[i * 4u + 3u] < cm ? pr->f[i * 4u + 3u] : cm;
        pr->covmin[t] = cm;
        int fin = 3;
        if (pr->conv8) {
            /* Lo que deja bp_pat_write_px opaco: (r, g, b, 1), convertido como la página. */
            float *op = (float *)malloc((i1 - i0) * 4u * sizeof(float));
            if (op) {
                for (size_t i = i0; i < i1; i++) {
                    op[(i - i0) * 4u + 0u] = pr->f[i * 4u + 0u];
                    op[(i - i0) * 4u + 1u] = pr->f[i * 4u + 1u];
                    op[(i - i0) * 4u + 2u] = pr->f[i * 4u + 2u];
                    op[(i - i0) * 4u + 3u] = 1.0f;
                }
                pr->conv8(op, pr->b8 + i0 * 4u, i1 - i0);
                free(op);
                fin = 2;
            }
        }
        __atomic_store_n(&pr->estado[t], fin, __ATOMIC_RELEASE);
        return;
    }
    while (__atomic_load_n(&pr->estado[t], __ATOMIC_ACQUIRE) < 2) sched_yield();
}

/* Fase del periodo de la fila y (0..Q-1). */
static inline int bp_b2_fase_y(const bp_b2_per *pr, int y) {
    int fy = (y - pr->py0) % pr->Q;
    return fy < 0 ? fy + pr->Q : fy;
}

/* Los píxeles enteros dentro del relleno de las filas del trabajo, [ax0, ax1) x [ay0, ay1), copiados del
 * periodo: el píxel (x, y) vale lo mismo que el del periodo en la misma fase. */
static void bp_b2_copiar(const bp_pat_job *j, int *pax0, int *pax1, int *pay0, int *pay1) {
    bp_b2_dentro(j, j->y0, j->y1, pax0, pax1, pay0, pay1);
    const int ax0 = *pax0, ax1 = *pax1, ay0 = *pay0, ay1 = *pay1;
    if (ax0 >= ax1 || ay0 >= ay1) return;
    bp_b2_ctx c;
    bp_b2_ctx_iniciar(&c, j);
    const bp_b2_per *pr = j->b2;
    const int P = pr->P;
    int fx = (ax0 - pr->px0) % P;
    if (fx < 0) fx += P;
    for (int py = ay0; py < ay1; py++) {
        const int fy = bp_b2_fase_y(pr, py);
        bp_b2_trozo(j, j->b2, fy / BP_B2_TROZO);
        const float *fila = pr->f + (size_t)fy * (size_t)P * 4u;
        int qx = fx;
        for (int px = ax0; px < ax1; px++) {
            const float *q = fila + (size_t)qx * 4u;
            bp_b2_emitir(&c, px, py, q[0], q[1], q[2], q[3]);
            if (++qx == P) qx = 0;
        }
    }
}

/* Periodo: la traslación del dispositivo que lleva el vector (dx, dy) del patrón, si es entera. */
static bool bp_b2_entero(double v, double copias, int *n) {
    const double r = floor(v + 0.5);
    if (fabs(v - r) * copias > BP_B2_PER_DERIVA) return false;
    *n = (int)r;
    return true;
}

static void bp_b2_per_liberar(bp_b2_per *pr) {
    if (!pr) return;
    free(pr->f);
    free(pr->b8);
    free(pr->covmin);
    free(pr->estado);
    free(pr);
}

/* Prepara (sin calcularlo) el periodo del trabajo base, filas del relleno [iy0, iy1). Sin periodo o
 * sin memoria, b2 queda a NULL y cada píxel se calcula. Solo para la media por área sin relleno liso. */
static void bp_b2_periodo(bp_pat_job *j, int iy0, int iy1) {
    j->b2 = NULL;
    if (j->solid_fill || !j->cur_pat || !j->cur_pat->pa_ok) return;
    int ax0, ax1, ay0, ay1;
    bp_b2_dentro(j, iy0, iy1, &ax0, &ax1, &ay0, &ay1);
    const int W = ax1 - ax0, H = ay1 - ay0;
    if (W <= 0 || H <= 0) return;
    const double det = j->ux * j->vy - j->vx * j->uy;
    if (!(fabs(det) > 0.0) || !isfinite(det)) return;
    const double xs = j->cur_pat->xstep, ys = j->cur_pat->ystep;
    /* Imágenes en el dispositivo de (xstep, 0) y (0, ystep) del patrón. */
    const double ax = j->vy * xs / det, ay = -j->uy * xs / det;
    const double bx = -j->vx * ys / det, by = j->ux * ys / det;
    if (!isfinite(ax) || !isfinite(ay) || !isfinite(bx) || !isfinite(by)) return;
    double px_, qy_, cero_a, cero_b;
    if (fabs(ax) >= fabs(ay)) { px_ = ax; cero_a = ay; qy_ = by; cero_b = bx; }
    else { px_ = bx; cero_a = by; qy_ = ay; cero_b = ax; }
    if (fabs(px_) < 1.0 || fabs(qy_) < 1.0 || fabs(px_) > BP_B2_PER_MAX || fabs(qy_) > BP_B2_PER_MAX) return;
    const double copias = (double)W / fabs(px_) + (double)H / fabs(qy_) + 2.0;
    int P, Q, z1, z2;
    if (!bp_b2_entero(px_, copias, &P) || !bp_b2_entero(qy_, copias, &Q) ||
        !bp_b2_entero(cero_a, copias, &z1) || !bp_b2_entero(cero_b, copias, &z2) || z1 != 0 || z2 != 0) {
        return;
    }
    if (P < 0) P = -P;
    if (Q < 0) Q = -Q;
    if (P > W || Q > H || (size_t)P * (size_t)Q * 4u > (size_t)W * (size_t)H) return;
    bp_b2_per *pr = (bp_b2_per *)calloc(1, sizeof(*pr));
    if (!pr) return;
    pr->ntrozos = (Q + BP_B2_TROZO - 1) / BP_B2_TROZO;
    pr->f = (float *)malloc((size_t)P * (size_t)Q * 4u * sizeof(float));
    pr->b8 = (uint8_t *)malloc((size_t)P * (size_t)Q * 4u);
    pr->covmin = (float *)malloc((size_t)pr->ntrozos * sizeof(float));
    pr->estado = (int *)calloc((size_t)pr->ntrozos, sizeof(int));
    if (!pr->f || !pr->b8 || !pr->covmin || !pr->estado) {
        bp_b2_per_liberar(pr);
        return;
    }
    pr->P = P; pr->Q = Q;
    pr->px0 = ax0; pr->py0 = ay0;
    pr->ax0 = ax0; pr->ax1 = ax1; pr->ay0 = ay0; pr->ay1 = ay1;
    j->b2 = pr;
}

#endif /* BP_B2_INC */
