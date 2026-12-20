/* SPDX-License-Identifier: AGPL-3.0-only */
/* B2 (Kripta Studios, 2026-12-19; babel_guiones_bg1/RESULTADO_BG2.md): muestreo por bloques de los
 * patrones de mosaico de semejanzas (sim_tree). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * src/bp_mesh_pat.c lo incluye solo con KRIPTA_B2, justo antes de bp_pat_worker.
 *
 * Técnica de bloques (la idea es la de Quijote 2; reimplementada aquí, sin código suyo). Las 4x4
 * muestras de cada píxel (desplazamientos 0,125 + k/4, las de K0 y las de referencia.py) se agrupan
 * en regiones rectangulares. Para cada región se calcula la caja (y el radio) que contiene todas sus
 * muestras en el espacio del patrón y se baja por el árbol con bp_pat_eval_sim_uniform de K0. Si la
 * caja cae entera en una sola figura de color, o llega a un nivel por debajo del umbral de detalle
 * (la media del nodo), todas sus muestras valen ese color, igual que si se evaluaran una a una con
 * bp_pat_eval_sim_rects. Si no, la región se parte en cuatro, hasta el píxel, y cada parte sigue
 * bajando desde el nodo donde se paró su madre, con el centro trasladado: su caja está dentro de la
 * de la madre, así que las decisiones por encima de ese nodo son las mismas.
 *   Píxel que no es uniforme (bp_b2_activas): si su caja cae en una sola celda del nodo, las 16
 * muestras se resuelven con geometría exacta, con las figuras que la tocan (de arriba abajo, hasta la
 * primera que la contiene entera): a qué figura cae cada muestra, sin saltos, y el color de cada
 * figura una sola vez. Si no, cuartos de 2x2 muestras y, si hace falta, muestra a muestra.
 *   Periodo (bp_b2_periodo): si los dos vectores de la red del mosaico del nodo de partida son, en el
 * dispositivo, traslaciones enteras de píxeles en los ejes (P, 0) y (0, Q), el color de cada píxel
 * se repite con periodo P x Q (salvo una deriva total < BP_B2_PER_DERIVA px). Se calcula un solo
 * periodo, por trozos de filas y a demanda de los hilos que pintan (bp_b2_trozo), y los demás píxeles
 * lo copian, cada uno con su máscara y su alfa. Con B1, el periodo opaco también se guarda en RGBA8
 * (con la conversión de la página) para las franjas que el relleno tapa enteras
 * (kripta_bg1_tub.inc, bp_b2_franja_directa). Es una condición geométrica del relleno, no del fichero.
 *
 * Diferencia con K0: sin el atajo de las cuatro esquinas (si las 4 muestras de esquina coinciden,
 * K0 no mira las otras 12). Aquí se usan siempre las 16 muestras, como referencia.py; los píxeles
 * cambian donde ese atajo se equivocaba, y en el último bit por el orden de las sumas. Genérico: solo
 * mira la geometría del árbol (los frects de K0), nunca nombres, semillas ni la forma del fichero.
 * Los píxeles del borde del relleno (no enteros dentro del rectángulo) siguen la ruta de K0. */
#ifndef BP_B2_INC
#define BP_B2_INC

#include <sched.h>

#ifndef KRIPTA_B2_LADO
#define KRIPTA_B2_LADO 16
#endif
#if KRIPTA_B2_LADO < 1 || KRIPTA_B2_LADO > 4096
#error "KRIPTA_B2_LADO fuera de [1, 4096]"
#endif

/* Margen relativo de las cajas: cubre el redondeo de trasladar el centro de nivel en nivel. */
#define BP_B2_MARGEN (1.0 + 1e-9)
/* Periodo: lado máximo y deriva total admitida (en píxeles) entre el periodo y su copia más lejana. */
#define BP_B2_PER_MAX 4096
#define BP_B2_PER_DERIVA 1e-7

/* Estado de bajada: nodo y centro de la región en su espacio, con los ejes de un píxel. */
typedef struct bp_b2_est {
    const bp_pat_node *p;
    double u, v;
    double ux, uy, vx, vy;
    double pstep;
    double cx, cy; /* centro en el dispositivo (píxeles) */
} bp_b2_est;

typedef struct bp_b2_ctx {
    const bp_pat_job *j;
    bp_surface *surf;
    int w;
    bool fast_norm;
    bool orto;    /* ejes del píxel ortogonales y de igual largo: el radio acota las muestras */
    float *per;   /* si no es NULL, se escribe aquí el periodo (r, g, b, cobertura) y no la superficie */
    int px0, py0, pP;
} bp_b2_ctx;

/* Caja de las muestras con centro (cx, cy) y semiancho (ex, ey) en píxeles, bajando desde e. */
static inline bool bp_b2_prueba(const bp_b2_ctx *c, const bp_b2_est *e, double cx, double cy,
                                double ex, double ey, bp_b2_est *h, float *pm, float *sa) {
    const double dx = cx - e->cx, dy = cy - e->cy;
    const double u = e->u + dx * e->ux + dy * e->vx;
    const double v = e->v + dx * e->uy + dy * e->vy;
    const double hx = (ex * fabs(e->ux) + ey * fabs(e->vx)) * BP_B2_MARGEN;
    const double hy = (ex * fabs(e->uy) + ey * fabs(e->vy)) * BP_B2_MARGEN;
    double rad = hx + hy + 1.0;
    if (c->orto) rad = sqrt(ex * ex + ey * ey) * sqrt(e->ux * e->ux + e->uy * e->uy) * BP_B2_MARGEN;
    h->cx = cx;
    h->cy = cy;
    return bp_pat_eval_sim_uniform(e->p, u, v, e->ux, e->uy, e->vx, e->vy, e->pstep, hx, hy, rad,
                                   &h->p, &h->u, &h->v, &h->ux, &h->uy, &h->vx, &h->vy, &h->pstep,
                                   pm, sa);
}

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

/* ¿Hay que calcular el píxel? (en el periodo, siempre; en la superficie, si la máscara no es 0) */
static inline bool bp_b2_vivo(const bp_b2_ctx *c, int px, int py) {
    return c->per || !c->j->clip_mask || c->j->clip_mask[py * c->w + px] != 0;
}

/* Muestra suelta: (ox, oy) en píxeles respecto al centro del estado e. */
static inline void bp_b2_muestra(const bp_b2_est *e, double ox, double oy, float *acc) {
    float pm[3], a;
    bp_pat_eval_sim_rects(e->p, e->u + ox * e->ux + oy * e->vx, e->v + ox * e->uy + oy * e->vy,
                          e->pstep, pm, &a);
    acc[0] += pm[0];
    acc[1] += pm[1];
    acc[2] += pm[2];
    acc[3] += a;
}

/* Geometría exacta en el nodo del estado (ver la cabecera). Devuelve false si la caja del píxel
 * cruza la celda o toca más de 16 figuras. */
static inline bool bp_b2_activas(const bp_b2_est *e, float *acc) {
    const bp_pat_node *p = e->p;
    const double wu = bp_wrap_cell(e->u, p->bx0, p->cell_x1, p->xstep, p->inv_xstep);
    const double wv = bp_wrap_cell(e->v, p->by0, p->cell_y1, p->ystep, p->inv_ystep);
    const double eu = 0.375 * (fabs(e->ux) + fabs(e->vx)) * BP_B2_MARGEN;
    const double ev = 0.375 * (fabs(e->uy) + fabs(e->vy)) * BP_B2_MARGEN;
    const double u0 = wu - eu, u1 = wu + eu, v0 = wv - ev, v1 = wv + ev;
    if (!(u0 >= p->bx0 && u1 < p->cell_x1 && v0 >= p->by0 && v1 < p->cell_y1 &&
          u1 <= p->bx1 && v1 <= p->by1)) {
        return false;
    }
    const bp_pat_frect *act[16];
    int n = 0;
    for (int i = p->n_frects - 1; i >= 0; i--) {
        const bp_pat_frect *r = &p->frects[i];
        if (u1 < r->x0 || u0 > r->x1 || v1 < r->y0 || v0 > r->y1) continue;
        if (n == 16) return false;
        act[n++] = r;
        if (u0 >= r->x0 && u1 <= r->x1 && v0 >= r->y0 && v1 <= r->y1) break;
    }
    double su[16], sv[16];
    int qui[16];
    for (int sj = 0; sj < 4; sj++) {
        const double dy = -0.375 + 0.25 * (double)sj;
        const double bu = wu + dy * e->vx, bv = wv + dy * e->vy;
        for (int si = 0; si < 4; si++) {
            const double dx = -0.375 + 0.25 * (double)si;
            su[sj * 4 + si] = bu + dx * e->ux;
            sv[sj * 4 + si] = bv + dx * e->uy;
            qui[sj * 4 + si] = n;
        }
    }
    for (int k = n - 1; k >= 0; k--) { /* de abajo arriba: gana la de más arriba que contiene */
        const bp_pat_frect *r = act[k];
        const double x0 = r->x0, x1 = r->x1, y0 = r->y0, y1 = r->y1;
        for (int s = 0; s < 16; s++) {
            const int dentro = (su[s] >= x0) & (su[s] <= x1) & (sv[s] >= y0) & (sv[s] <= y1);
            qui[s] = dentro ? k : qui[s];
        }
    }
    int cuenta[17] = {0};
    for (int s = 0; s < 16; s++) cuenta[qui[s]]++;
    for (int k = 0; k < n; k++) {
        if (cuenta[k] == 0) continue;
        const bp_pat_frect *r = act[k];
        const float f = (float)cuenta[k];
        if (!r->child) {
            acc[0] += f * r->r; acc[1] += f * r->g; acc[2] += f * r->b; acc[3] += f;
            continue;
        }
        const bp_pat_node *ch = r->child;
        const double next_pstep = e->pstep * ch->inv_scale;
        if (next_pstep >= ch->cutoff_pstep) {
            acc[0] += f * ch->mean_rgb[0]; acc[1] += f * ch->mean_rgb[1]; acc[2] += f * ch->mean_rgb[2];
            acc[3] += f;
            continue;
        }
        const bp_mat im = ch->inv_matrix;
        for (int s = 0; s < 16; s++) {
            if (qui[s] != k) continue;
            float pm[3], a;
            bp_pat_eval_sim_rects(ch, im.a * su[s] + im.c * sv[s] + im.e, im.b * su[s] + im.d * sv[s] + im.f,
                                  next_pstep, pm, &a);
            acc[0] += pm[0]; acc[1] += pm[1]; acc[2] += pm[2]; acc[3] += a;
        }
    }
    return true; /* las de qui == n no caen en ninguna figura: transparentes */
}

/* Un píxel cuya caja entera no es uniforme; e: estado con centro en el del píxel. */
static void bp_b2_pixel(const bp_b2_ctx *c, const bp_b2_est *e, int px, int py) {
    float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (!bp_b2_activas(e, acc)) {
        for (int qy = 0; qy < 2; qy++) {
            for (int qx = 0; qx < 2; qx++) {
                const double ox = qx ? 0.25 : -0.25, oy = qy ? 0.25 : -0.25;
                bp_b2_est h;
                float pm[3], sa;
                if (bp_b2_prueba(c, e, e->cx + ox, e->cy + oy, 0.125, 0.125, &h, pm, &sa)) {
                    acc[0] += 4.0f * pm[0];
                    acc[1] += 4.0f * pm[1];
                    acc[2] += 4.0f * pm[2];
                    acc[3] += 4.0f * sa;
                    continue;
                }
                bp_b2_muestra(&h, -0.125, -0.125, acc);
                bp_b2_muestra(&h, 0.125, -0.125, acc);
                bp_b2_muestra(&h, -0.125, 0.125, acc);
                bp_b2_muestra(&h, 0.125, 0.125, acc);
            }
        }
    }
    if (acc[3] <= 1e-6f) {
        bp_b2_emitir(c, px, py, 0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    const float inv_sa = 1.0f / acc[3];
    bp_b2_emitir(c, px, py,
                 bp_clampf(acc[0] * inv_sa, 0.0f, 1.0f),
                 bp_clampf(acc[1] * inv_sa, 0.0f, 1.0f),
                 bp_clampf(acc[2] * inv_sa, 0.0f, 1.0f),
                 acc[3] * (1.0f / 16.0f));
}

/* Región de píxeles [x0, x1) x [y0, y1), bajando desde e. */
static void bp_b2_region(const bp_b2_ctx *c, const bp_b2_est *e, int x0, int y0, int x1, int y1) {
    const double cx = 0.5 * ((double)x0 + (double)x1), cy = 0.5 * ((double)y0 + (double)y1);
    const double ex = 0.5 * (double)(x1 - x0) - 0.125, ey = 0.5 * (double)(y1 - y0) - 0.125;
    bp_b2_est h;
    float pm[3], sa;
    if (bp_b2_prueba(c, e, cx, cy, ex, ey, &h, pm, &sa)) {
        const float cov = sa > 1e-6f ? sa : 0.0f;
        for (int py = y0; py < y1; py++) {
            for (int px = x0; px < x1; px++) bp_b2_emitir(c, px, py, pm[0], pm[1], pm[2], cov);
        }
        return;
    }
    const int w = x1 - x0, hh = y1 - y0;
    if (w == 1 && hh == 1) {
        if (bp_b2_vivo(c, x0, y0)) bp_b2_pixel(c, &h, x0, y0);
        return;
    }
    const int xm = w > 1 ? x0 + w / 2 : x1;
    const int ym = hh > 1 ? y0 + hh / 2 : y1;
    bp_b2_region(c, &h, x0, y0, xm, ym);
    if (xm < x1) bp_b2_region(c, &h, xm, y0, x1, ym);
    if (ym < y1) {
        bp_b2_region(c, &h, x0, ym, xm, y1);
        if (xm < x1) bp_b2_region(c, &h, xm, ym, x1, y1);
    }
}

static void bp_b2_ctx_iniciar(bp_b2_ctx *c, const bp_pat_job *j) {
    c->j = j;
    c->surf = j->surf;
    c->w = j->surf->w;
    c->fast_norm = (j->bm == BP_BM_NORMAL && !j->surf->premul);
    const double lu = j->ux * j->ux + j->uy * j->uy, lv = j->vx * j->vx + j->vy * j->vy;
    const double dot = j->ux * j->vx + j->uy * j->vy;
    c->orto = lu > 0.0 && fabs(lu - lv) <= 1e-12 * (lu + lv) && fabs(dot) <= 1e-12 * (lu + lv);
    c->per = NULL;
    c->px0 = c->py0 = c->pP = 0;
}

static void bp_b2_raiz(const bp_pat_job *j, double root_pstep, bp_b2_est *r) {
    r->p = j->cur_pat;
    r->u = j->wx;
    r->v = j->wy;
    r->ux = j->ux; r->uy = j->uy;
    r->vx = j->vx; r->vy = j->vy;
    r->pstep = root_pstep;
    r->cx = j->scx;
    r->cy = j->scy;
}

static inline double bp_b2_root_pstep(const bp_pat_job *j) {
    return 0.5 * (sqrt(j->ux * j->ux + j->uy * j->uy) + sqrt(j->vx * j->vx + j->vy * j->vy));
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

/* Recorre en bloques de LADO x LADO las filas [ay0, ay1) y columnas [ax0, ax1). */
static void bp_b2_bloques(const bp_b2_ctx *c, const bp_b2_est *raiz, int ax0, int ax1, int ay0, int ay1) {
    const int L = KRIPTA_B2_LADO;
    for (int ty = ay0; ty < ay1; ty += L) {
        const int ty1 = ty + L < ay1 ? ty + L : ay1;
        for (int tx = ax0; tx < ax1; tx += L) {
            const int tx1 = tx + L < ax1 ? tx + L : ax1;
            bp_b2_region(c, raiz, tx, ty, tx1, ty1);
        }
    }
}

/* Periodo perezoso: P x Q píxeles en trozos de BP_B2_TROZO filas. Cada trozo lo calcula el primer
 * hilo que lo necesita (estado 0 -> 1 con CAS); los que lo necesitan mientras tanto esperan a que ese
 * hilo, que está calculando, lo marque hecho. Así el periodo se reparte entre los hilos que pintan,
 * sin un reparto aparte. */
#define BP_B2_TROZO 8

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
        bp_b2_est raiz;
        bp_b2_raiz(j, bp_b2_root_pstep(j), &raiz);
        bp_b2_bloques(&c, &raiz, pr->px0, pr->px0 + pr->P, pr->py0 + r0, pr->py0 + r1);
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

#if defined(KRIPTA_BZ_TRAMOS)
/* BZ_TRAMOS (Kripta Studios, 2026-12-19; bao_b1): tramos por subfila (kripta_bz_tramos.inc). */
#include "kripta_bz_tramos.inc"
#endif

/* Lo que bp_pat_worker pinta en la ruta sim_tree para los píxeles enteros dentro del relleno. */
static void bp_b2_sim(const bp_pat_job *j, double root_pstep) {
    int ax0, ax1, ay0, ay1;
    bp_b2_dentro(j, j->y0, j->y1, &ax0, &ax1, &ay0, &ay1);
    if (ax0 >= ax1 || ay0 >= ay1) return;
    bp_b2_ctx c;
    bp_b2_ctx_iniciar(&c, j);
    bp_b2_per *pr = j->b2;
    if (pr) {
        /* Copia del periodo: el píxel (x, y) vale lo mismo que el del periodo en la misma fase. */
        const int P = pr->P;
        int fx = (ax0 - pr->px0) % P;
        if (fx < 0) fx += P;
        for (int py = ay0; py < ay1; py++) {
            const int fy = bp_b2_fase_y(pr, py);
            bp_b2_trozo(j, pr, fy / BP_B2_TROZO);
            const float *fila = pr->f + (size_t)fy * (size_t)P * 4u;
            int qx = fx;
            for (int px = ax0; px < ax1; px++) {
                const float *q = fila + (size_t)qx * 4u;
                bp_b2_emitir(&c, px, py, q[0], q[1], q[2], q[3]);
                if (++qx == P) qx = 0;
            }
        }
        return;
    }
#if defined(KRIPTA_BZ_TRAMOS)
    /* BZ_TRAMOS: sin periodo, fila a fila por tramos. */
    bp_bz_sim_tramos(&c, j, root_pstep, ax0, ax1, ay0, ay1);
    return;
#endif
    bp_b2_est raiz;
    bp_b2_raiz(j, root_pstep, &raiz);
    bp_b2_bloques(&c, &raiz, ax0, ax1, ay0, ay1);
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
 * sin memoria, b2 queda a NULL y cada píxel se calcula. Solo para sim_tree sin relleno liso. */
static void bp_b2_periodo(bp_pat_job *j, int iy0, int iy1) {
    j->b2 = NULL;
    if (j->solid_fill || !j->cur_pat || !j->cur_pat->sim_tree) return;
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
