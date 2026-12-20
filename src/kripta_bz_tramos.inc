/* SPDX-License-Identifier: AGPL-3.0-only */
/* BZ_TRAMOS (Kripta Studios, 2026-12-19; bao_b1/RESULTADO_BAO.md): patrones de mosaico de semejanzas
 * (sim_tree) resueltos por tramos a lo largo de cada subfila de muestras. Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). src/kripta_b2.inc lo incluye solo con KRIPTA_BZ_TRAMOS; también lo incluye el
 * microbanco bao_b1/banco/banco_tramos.c.
 *
 * Las muestras son las de K0, B2 y referencia.py: 4x4 por píxel, en x = px + 0,125 + 0,25·i e
 * y = py + 0,125 + 0,25·j. Las 4·W muestras de una subfila (j fijo) están en una recta del espacio de cada
 * nodo: u(k) = ua + k·du, v(k) = va + k·dv. bz_tramo recorre la recta celda a celda (un corte por cada borde
 * de celda que cruza) y en cada celda calcula, para cada figura de arriba abajo, el intervalo de índices k
 * con x0 <= u <= x1 e y0 <= v <= y1 (cerrado, como bp_pat_eval_sim_rects), y se queda con lo que no ha
 * tomado una figura de más arriba. Un tramo de figura de color o de un patrón por debajo del umbral de
 * detalle suma su color a los píxeles que toca; un tramo de un patrón por encima del umbral baja a ese
 * patrón con la recta transformada. Lo que queda fuera de la caja del patrón (u > bx1 o v > by1) o de toda
 * figura es transparente. Es la misma regla que bp_pat_eval_sim_rects aplica muestra a muestra; la única
 * diferencia es el redondeo de la posición de cada muestra (desde el principio del tramo, no desde el
 * píxel), que solo cambia la figura de una muestra que cae a menos de un redondeo de un borde.
 *
 * Cada píxel cuenta cuántas de sus muestras caen en cada color (hasta BZ_FUENTES colores distintos, con un
 * identificador de un byte por fila; si hay más, suma directamente) y al final suma cuenta·color una vez por color, en el orden de bp_b2_activas (de
 * arriba abajo en el nivel más alto que toca el píxel): un píxel con las 16 muestras en un color vale ese
 * color exacto, y uno que mezcla figuras de una celda suma igual que B2. */
#ifndef KRIPTA_BZ_TRAMOS_INC
#define KRIPTA_BZ_TRAMOS_INC

#include <math.h>

#include <stdint.h>
#include <string.h>

#define BZ_FUENTES 8

/* Por píxel: hasta 8 fuentes (identificador de fila + 1 en cada byte de ids; 0 libre) y sus cuentas. */
typedef struct bz_px {
    uint64_t ids;
    uint8_t n[BZ_FUENTES];
    uint32_t nf;
    float extra[4]; /* sumas directas si hay más de BZ_FUENTES fuentes o más de BZ_MAXID en la fila */
} bz_px;

#define BZ_MAXID 96
#define BZ_HASH 128
/* Por fila: los colores distintos que aparecen (identificador 0..BZ_MAXID-1), con su clave de orden. */
typedef struct bz_fila {
    bz_px *px;
    int nsrc;
    const float *src[BZ_MAXID];
    int clave[BZ_MAXID];
    const float *hk[BZ_HASH];
    uint8_t hv[BZ_HASH];
    const float *dk[256]; /* caché directa por clave */
    uint8_t dv[256];
} bz_fila;

static inline void bz_fila_vaciar(bz_fila *f, int W) {
    memset(f->px, 0, (size_t)W * sizeof(bz_px));
    memset(f->hk, 0, sizeof f->hk);
    memset(f->dk, 0, sizeof f->dk);
    f->nsrc = 0;
}

/* Identificador del color c en la fila (-1 si no caben más). */
static inline int bz_id(bz_fila *f, const float *c, int clave) {
    unsigned h = (unsigned)((((uint64_t)(uintptr_t)c >> 2) * 0x9E3779B97F4A7C15ull) >> 57);
    for (;;) {
        if (f->hk[h] == c) return f->hv[h];
        if (!f->hk[h]) break;
        h = (h + 1u) & (BZ_HASH - 1u);
    }
    if (f->nsrc >= BZ_MAXID) return -1;
    const int id = f->nsrc++;
    f->src[id] = c;
    f->clave[id] = clave;
    f->hk[h] = c;
    f->hv[h] = (uint8_t)id;
    return id;
}

/* Suma n muestras del color c (identificador id) al píxel q. */
static inline void bz_fuente(bz_px *q, int id, const float *c, int n) {
    if (id >= 0) {
        const uint64_t x = q->ids ^ (0x0101010101010101ull * (uint64_t)(id + 1));
        const uint64_t z = (x - 0x0101010101010101ull) & ~x & 0x8080808080808080ull;
        if (z) { q->n[__builtin_ctzll(z) >> 3] += (uint8_t)n; return; }
        if (q->nf < BZ_FUENTES) {
            q->ids |= (uint64_t)(id + 1) << (8u * q->nf);
            q->n[q->nf++] = (uint8_t)n;
            return;
        }
    }
    const float f = (float)n;
    q->extra[0] += f * c[0]; q->extra[1] += f * c[1]; q->extra[2] += f * c[2]; q->extra[3] += f;
}

/* Muestras ka..kb (inclusive) del color c a los píxeles k >> 2. */
static inline void bz_sumar(bz_fila *fl, int ka, int kb, const float *c, int clave) {
    bz_px *px = fl->px;
    const unsigned dm = ((unsigned)clave * 2654435761u) >> 24;
    int id;
    if (fl->dk[dm] == c) {
        id = fl->dv[dm];
    } else {
        id = bz_id(fl, c, clave);
        if (id >= 0) { fl->dk[dm] = c; fl->dv[dm] = (uint8_t)id; }
    }
    int pa = ka >> 2;
    const int pb = kb >> 2;
    if (pa == pb) { bz_fuente(&px[pa], id, c, kb - ka + 1); return; }
    bz_fuente(&px[pa], id, c, 4 - (ka & 3));
    for (pa++; pa < pb; pa++) bz_fuente(&px[pa], id, c, 4);
    bz_fuente(&px[pb], id, c, (kb & 3) + 1);
}

/* Índices k en [ka, kb] con lo <= w0 + (k - ka)·d <= hi (id = 1/d). Vacío si *a > *b. */
static inline void bz_intervalo(double lo, double hi, double w0, double d, double id, int ka, int kb, int *a, int *b) {
    if (d > 0.0) {
        const double ta = ceil((lo - w0) * id), tb = floor((hi - w0) * id);
        *a = ta <= 0.0 ? ka : (ta >= (double)(kb - ka + 1) ? kb + 1 : ka + (int)ta);
        *b = tb < 0.0 ? ka - 1 : (tb >= (double)(kb - ka) ? kb : ka + (int)tb);
    } else if (d < 0.0) {
        const double ta = ceil((hi - w0) * id), tb = floor((lo - w0) * id);
        *a = ta <= 0.0 ? ka : (ta >= (double)(kb - ka + 1) ? kb + 1 : ka + (int)ta);
        *b = tb < 0.0 ? ka - 1 : (tb >= (double)(kb - ka) ? kb : ka + (int)tb);
    } else if (w0 >= lo && w0 <= hi) {
        *a = ka; *b = kb;
    } else {
        *a = kb + 1; *b = kb;
    }
}

static void bz_tramo(const bp_pat_node *p, double ua, double va, double du, double dv, double pstep,
                     int k0, int k1, bz_fila *px, int prof);

/* Como bz_intervalo con d != 0, sin saltos: índices relativos j en [0, n] con lo <= w0 + j·d <= hi. */
static inline void bz_iv(double lo, double hi, double w0, double id, double n, double *a, double *b) {
    const double t0 = (lo - w0) * id, t1 = (hi - w0) * id;
    const double ta = ceil(t0 < t1 ? t0 : t1), tb = floor(t0 < t1 ? t1 : t0);
    *a = ta > 0.0 ? ta : 0.0;
    *b = tb < n ? tb : n;
}

/* Muestra a muestra (nodos de más de 63 figuras): la regla de bp_pat_eval_sim_rects en este nivel. */
static void bz_muestras(const bp_pat_node *p, double wu, double wv, double du, double dv, double pstep,
                        int ks, int ke, bz_fila *px, int prof) {
    for (int k = ks; k <= ke; k++) {
        const double u = wu + (double)(k - ks) * du, v = wv + (double)(k - ks) * dv;
        if (u > p->bx1 || v > p->by1) continue;
        for (int i = p->n_frects - 1; i >= 0; i--) {
            const bp_pat_frect *r = &p->frects[i];
            if (u < r->x0 || u > r->x1 || v < r->y0 || v > r->y1) continue;
            if (!r->child) { bz_sumar(px, k, k, &r->r, prof * 4096 + (p->n_frects - 1 - i)); break; }
            const bp_pat_node *ch = r->child;
            const double np = pstep * ch->inv_scale;
            if (np >= ch->cutoff_pstep) { bz_sumar(px, k, k, ch->mean_rgb, prof * 4096 + (p->n_frects - 1 - i)); break; }
            const bp_mat im = ch->inv_matrix;
            bz_tramo(ch, im.a * u + im.c * v + im.e, im.b * u + im.d * v + im.f, 0.0, 0.0, np, k, k, px, prof + 1);
            break;
        }
    }
}

/* Muestras ks..ke dentro de una sola celda de p; (wu, wv): la muestra ks, envuelta. */
static void bz_celda(const bp_pat_node *p, double wu, double wv, double du, double dv, double idu, double idv,
                     double pstep, int ks, int ke, bz_fila *px, int prof) {
#ifdef BZ_CONTAR
    BZ_CONTAR;
#endif
    int fa, fb;
    const bool oblicua = du != 0.0 && dv != 0.0;
    const double nrel = (double)(ke - ks);
    /* Dentro de la caja del patrón: u <= bx1 y v <= by1 (u >= bx0 y v >= by0 por la envoltura). */
    if (oblicua) {
        double xa, xb, ya, yb;
        bz_iv(-1e300, p->bx1, wu, idu, nrel, &xa, &xb);
        bz_iv(-1e300, p->by1, wv, idv, nrel, &ya, &yb);
        const double ta = xa > ya ? xa : ya, tb = xb < yb ? xb : yb;
        if (!(ta <= tb)) return;
        fa = ks + (int)ta;
        fb = ks + (int)tb;
    } else {
        int ga, gb;
        bz_intervalo(-INFINITY, p->bx1, wu, du, idu, ks, ke, &fa, &fb);
        bz_intervalo(-INFINITY, p->by1, wv, dv, idv, ks, ke, &ga, &gb);
        if (ga > fa) fa = ga;
        if (gb < fb) fb = gb;
        if (fa > fb) return;
    }
    if (p->n_frects > 63) { bz_muestras(p, wu, wv, du, dv, pstep, ks, ke, px, prof); return; }
    int la[64], lb[64], nl = 1; /* a lo sumo n_frects + 1 libres */
    la[0] = fa; lb[0] = fb;
    /* Caja de la recta en la celda, para descartar figuras sin calcular su intervalo. */
    const double ue = wu + (double)(fb - ks) * du, ve = wv + (double)(fb - ks) * dv;
    const double us = wu + (double)(fa - ks) * du, vs = wv + (double)(fa - ks) * dv;
    const double cu0 = us < ue ? us : ue, cu1 = us < ue ? ue : us;
    const double cv0 = vs < ve ? vs : ve, cv1 = vs < ve ? ve : vs;
    for (int i = p->n_frects - 1; i >= 0 && nl > 0; i--) {
        const bp_pat_frect *r = &p->frects[i];
        if (cu1 < r->x0 || cu0 > r->x1 || cv1 < r->y0 || cv0 > r->y1) continue;
        int a, b;
        if (oblicua) {
            double xa, xb, ya, yb;
            bz_iv(r->x0, r->x1, wu, idu, nrel, &xa, &xb);
            bz_iv(r->y0, r->y1, wv, idv, nrel, &ya, &yb);
            const double ta = xa > ya ? xa : ya, tb = xb < yb ? xb : yb;
            if (!(ta <= tb)) continue;
            a = ks + (int)ta;
            b = ks + (int)tb;
        } else {
            int a2, b2;
            bz_intervalo(r->x0, r->x1, wu, du, idu, ks, ke, &a, &b);
            if (a > b) continue;
            bz_intervalo(r->y0, r->y1, wv, dv, idv, ks, ke, &a2, &b2);
            if (a2 > a) a = a2;
            if (b2 < b) b = b2;
            if (a > b) continue;
        }
        for (int q = 0; q < nl; q++) {
            const int ca = a > la[q] ? a : la[q], cb = b < lb[q] ? b : lb[q];
            if (ca > cb) continue;
            /* Tramo [ca, cb] de la figura r. */
            if (!r->child) {
                bz_sumar(px, ca, cb, &r->r, prof * 4096 + (p->n_frects - 1 - i));
            } else {
                const bp_pat_node *ch = r->child;
                const double np = pstep * ch->inv_scale;
                if (np >= ch->cutoff_pstep) {
                    bz_sumar(px, ca, cb, ch->mean_rgb, prof * 4096 + (p->n_frects - 1 - i));
                } else {
                    const double ul = wu + (double)(ca - ks) * du, vl = wv + (double)(ca - ks) * dv;
                    const bp_mat im = ch->inv_matrix;
                    bz_tramo(ch, im.a * ul + im.c * vl + im.e, im.b * ul + im.d * vl + im.f,
                             im.a * du + im.c * dv, im.b * du + im.d * dv, np, ca, cb, px, prof + 1);
                }
            }
            /* Quitar [ca, cb] de los libres. */
            if (ca > la[q] && cb < lb[q]) {
                la[nl] = cb + 1; lb[nl] = lb[q]; nl++;
                lb[q] = ca - 1;
            } else if (ca > la[q]) {
                lb[q] = ca - 1;
            } else if (cb < lb[q]) {
                la[q] = cb + 1;
            } else {
                la[q] = la[nl - 1]; lb[q] = lb[nl - 1]; nl--; q--;
            }
        }
    }
}

/* Muestras k0..k1 de la recta u = ua + (k - k0)·du, v = va + (k - k0)·dv en el espacio de p. */
static void bz_tramo(const bp_pat_node *p, double ua, double va, double du, double dv, double pstep,
                     int k0, int k1, bz_fila *px, int prof) {
    if (pstep >= p->cutoff_pstep || prof > 120) {
        bz_sumar(px, k0, k1, p->mean_rgb, prof * 4096);
        return;
    }
    const double idu = du != 0.0 ? 1.0 / du : 0.0, idv = dv != 0.0 ? 1.0 / dv : 0.0;
    int k = k0;
    while (k <= k1) {
        const double u = ua + (double)(k - k0) * du, v = va + (double)(k - k0) * dv;
        const double wu = bp_wrap_cell(u, p->bx0, p->cell_x1, p->xstep, p->inv_xstep);
        const double wv = bp_wrap_cell(v, p->by0, p->cell_y1, p->ystep, p->inv_ystep);
        /* Última muestra en la misma celda: wu + j·du en [bx0, cell_x1) y lo mismo en v. */
        double jm = (double)(k1 - k);
        if (du > 0.0) { const double t = ceil((p->cell_x1 - wu) * idu) - 1.0; if (t < jm) jm = t; }
        else if (du < 0.0) { const double t = floor((p->bx0 - wu) * idu); if (t < jm) jm = t; }
        if (dv > 0.0) { const double t = ceil((p->cell_y1 - wv) * idv) - 1.0; if (t < jm) jm = t; }
        else if (dv < 0.0) { const double t = floor((p->by0 - wv) * idv); if (t < jm) jm = t; }
        const int ke = jm < 0.0 ? k : k + (int)jm;
        bz_celda(p, wu, wv, du, dv, idu, idv, pstep, k, ke, px, prof);
        k = ke + 1;
    }
}

/* Suma de las fuentes del píxel, como bp_b2_activas (cuenta·color, una vez por color, en orden de clave). */
static inline void bz_px_total(const bz_fila *fl, const bz_px *q, float *acc) {
    int ord[BZ_FUENTES];
    for (unsigned i = 0; i < q->nf; i++) {
        const int ci = fl->clave[((q->ids >> (8u * i)) & 0xFFu) - 1u];
        unsigned j = i;
        while (j > 0 && fl->clave[((q->ids >> (8u * (unsigned)ord[j - 1])) & 0xFFu) - 1u] > ci) { ord[j] = ord[j - 1]; j--; }
        ord[j] = (int)i;
    }
    acc[0] = 0.0f; acc[1] = 0.0f; acc[2] = 0.0f; acc[3] = 0.0f;
    for (unsigned m = 0; m < q->nf; m++) {
        const unsigned i = (unsigned)ord[m];
        const float *c = fl->src[((q->ids >> (8u * i)) & 0xFFu) - 1u];
        const float f = (float)q->n[i];
        acc[0] += f * c[0]; acc[1] += f * c[1]; acc[2] += f * c[2]; acc[3] += f;
    }
    acc[0] += q->extra[0]; acc[1] += q->extra[1]; acc[2] += q->extra[2]; acc[3] += q->extra[3];
}

#if defined(BP_B2_INC)
/* Motor: lo que bp_b2_sim pinta sin periodo (píxeles enteros dentro del relleno, [ax0, ax1) x [ay0, ay1)),
 * fila a fila por tramos. El punto de partida de cada subfila es el de bp_b2_prueba desde la raíz
 * (u = wx + (x - scx)·ux + (y - scy)·vx). */
static void bp_bz_sim_tramos(const bp_b2_ctx *c, const bp_pat_job *j, double root_pstep,
                             int ax0, int ax1, int ay0, int ay1) {
    const int W = ax1 - ax0;
    bz_fila *fl = (bz_fila *)malloc(sizeof(bz_fila));
    bz_px *px = (bz_px *)malloc((size_t)W * sizeof(bz_px));
    bp_b2_est raiz;
    bp_b2_raiz(j, root_pstep, &raiz);
    if (!px || !fl) {
        free(px);
        free(fl);
        bp_b2_bloques(c, &raiz, ax0, ax1, ay0, ay1);
        return;
    }
    fl->px = px;
    const double du = 0.25 * raiz.ux, dv = 0.25 * raiz.uy;
    for (int py = ay0; py < ay1; py++) {
        bz_fila_vaciar(fl, W);
        for (int sj = 0; sj < 4; sj++) {
            const double dx = (double)ax0 + 0.125 - raiz.cx, dy = (double)py + 0.125 + 0.25 * (double)sj - raiz.cy;
            const double ua = raiz.u + dx * raiz.ux + dy * raiz.vx, va = raiz.v + dx * raiz.uy + dy * raiz.vy;
            bz_tramo(raiz.p, ua, va, du, dv, root_pstep, 0, 4 * W - 1, fl, 0);
        }
        for (int i = 0; i < W; i++) {
            if (!bp_b2_vivo(c, ax0 + i, py)) continue;
            float acc[4];
            bz_px_total(fl, &px[i], acc);
            if (acc[3] <= 1e-6f) {
                bp_b2_emitir(c, ax0 + i, py, 0.0f, 0.0f, 0.0f, 0.0f);
                continue;
            }
            const float inv_sa = 1.0f / acc[3];
            bp_b2_emitir(c, ax0 + i, py,
                         bp_clampf(acc[0] * inv_sa, 0.0f, 1.0f),
                         bp_clampf(acc[1] * inv_sa, 0.0f, 1.0f),
                         bp_clampf(acc[2] * inv_sa, 0.0f, 1.0f),
                         acc[3] * (1.0f / 16.0f));
        }
    }
    free(px);
    free(fl);
}
#endif

#endif /* KRIPTA_BZ_TRAMOS_INC */
