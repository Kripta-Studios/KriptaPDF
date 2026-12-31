/* SPDX-License-Identifier: AGPL-3.0-only */
/* Modificado por Kripta Studios (2026-12-21): sin la ruta de triángulos finos de kret 0.1.0 (try_fast_thin_fill,
 * «Fast Path 2») ni su raster especulativo K27; esos rellenos van por KR (kripta_relleno_rejilla.inc) o K0. */
#ifdef __linux__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <float.h>

#include "bp_internal.h"
#include "sistema/kripta_arm.h"
#include "sistema/kripta_hilos_trozos.h"
#if defined(KRIPTA_V4P)
/* V4P (Kripta Studios, 2026-12-18): grupo de hilos persistente. */
#include "sistema/kripta_hilos_grupo.inc"
#endif
#if defined(KRIPTA_P6)
#include "sistema/kripta_hilos_trozos.inc"
#endif

/* ============================================================================
 * 1. Path Builder
 * ============================================================================ */

/* Capacidad para extra puntos más; false si no hay memoria o la ruta pasaría de BP_RUTA_MAX_PUNTOS. Las cuentas van
 * en 64 bits: con int, la capacidad siguiente de una ruta de más de ~1 700 M de puntos se desborda. */
bool bp_path_grow_pts(bp_path *p, int extra) {
    int64_t need = (int64_t)p->pt_len + extra;
    if (need <= p->pt_cap) return true;
    if (extra < 0 || need > BP_RUTA_MAX_PUNTOS) return false;
    int64_t ncap = p->pt_cap ? (p->pt_cap >= 262144 ? p->pt_cap + (p->pt_cap >> 2) : (int64_t)p->pt_cap * 2) : 64;
    while (ncap < need) {
        ncap = (ncap >= 262144) ? (ncap + (ncap >> 2)) : (ncap * 2);
    }
    if (ncap > BP_RUTA_MAX_PUNTOS) ncap = BP_RUTA_MAX_PUNTOS;
    size_t new_bytes = (size_t)ncap * sizeof(bp_pt);
#ifdef __linux__
    /* Above 256 KiB, use mmap + mremap so growing million-point paths never
     * temporarily doubles peak RSS via glibc realloc copy. */
    if (new_bytes >= (256u * 1024u)) {
        size_t page_sz = 4096u;
        size_t map_bytes = (new_bytes + page_sz - 1u) & ~(page_sz - 1u);
        if (p->pts_mmap_bytes > 0) {
            void *np = mremap(p->pts, p->pts_mmap_bytes, map_bytes, MREMAP_MAYMOVE);
            if (np == MAP_FAILED) { bp_reserva_falto(); return false; }
            p->pts = (bp_pt *)np;
            p->pts_mmap_bytes = map_bytes;
            p->pt_cap = (int)(map_bytes / sizeof(bp_pt));
            return true;
        } else {
            void *np = mmap(NULL, map_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (np == MAP_FAILED) { bp_reserva_falto(); return false; }
            if (p->pts && p->pt_len > 0) {
                memcpy(np, p->pts, (size_t)p->pt_len * sizeof(bp_pt));
            }
            free(p->pts);
            p->pts = (bp_pt *)np;
            p->pts_mmap_bytes = map_bytes;
            p->pt_cap = (int)(map_bytes / sizeof(bp_pt));
            return true;
        }
    }
#endif
    bp_pt *np = (bp_pt *)realloc(p->pts, new_bytes);
    if (!np) return false;
    p->pts = np;
    p->pt_cap = (int)ncap;
    return true;
}

bool bp_path_grow_subs(bp_path *p, int extra) {
    if (p->sub_len + extra <= p->sub_cap) return true;
    int ncap = p->sub_cap ? p->sub_cap * 2 : 16;
    while (ncap < p->sub_len + extra) ncap *= 2;
    bp_subpath *ns = (bp_subpath *)realloc(p->subs, (size_t)ncap * sizeof(bp_subpath));
    if (!ns) return false;
    p->subs = ns;
    p->sub_cap = ncap;
    return true;
}

void bp_path_init(bp_path *p) {
    memset(p, 0, sizeof(*p));
}

void bp_path_reset(bp_path *p) {
    p->pt_len = 0;
    p->sub_len = 0;
    p->cur_x = 0.0;
    p->cur_y = 0.0;
    p->has_cur = false;
    p->oculta = false;
    p->falta = false;
    p->por_aplanar = false;
    p->resumida = false;
    p->callados = 0;
    p->curva_fuera = false;
    p->ondula = false;
    p->curvas_alto = 0.0;
    p->resumidas_len = 0;
    p->pagina_puntos = 0;
    p->con_pagina = false;
    p->curvas_largo[0] = p->curvas_largo[1] = 0.0;
    p->con_curvas = false;
    p->caro = false;
    p->faltan_cajas = 0;
    p->cajas_sin_ver = 0;
    p->caja_baja = false;
    p->cajas_fuera = 0;
    p->sin_ver_len = 0;
    p->de_texto = false;
    p->borde_fino = false;
    p->caja_cierra = false;
    p->con_fuera = false;
    p->sello = 0;
    p->sello_pts = p->sello_subs = 0;
    if (p->curvas) p->curvas->n = 0;
}

void bp_path_free(bp_path *p) {
#ifdef __linux__
    if (p->pts_mmap_bytes > 0 && p->pts) {
        munmap(p->pts, p->pts_mmap_bytes);
    } else {
        free(p->pts);
    }
#else
    free(p->pts);
#endif
    free(p->subs);
    free(p->resumidas);
    free(p->resumidas_vista);
    free(p->sin_ver);
    memset(p, 0, sizeof(*p));
}

/* ¿Quedan P1 y P2 a no más de f de la cuerda P0-P3 (el segmento)? Entonces toda la curva, que está en la envolvente
 * convexa de sus puntos de control, también, y basta un tramo. Sin raíces: se comparan cuadrados. */
static bool cubica_plana(double x0, double y0, double x1, double y1, double x2, double y2, double x3, double y3,
                         double f) {
    double dx = x3 - x0, dy = y3 - y0, l2 = dx * dx + dy * dy, f2 = f * f;
    const double px[2] = {x1, x2}, py[2] = {y1, y2};
    for (int k = 0; k < 2; k++) {
        double vx = px[k] - x0, vy = py[k] - y0, pr = vx * dx + vy * dy, d2;
        if (!(l2 >= 1e-18) || pr <= 0.0) {
            d2 = vx * vx + vy * vy;
        } else if (pr >= l2) {
            double wx = px[k] - x3, wy = py[k] - y3;
            d2 = wx * wx + wy * wy;
        } else {
            double cr = vx * dy - vy * dx;
            if (!(cr * cr <= f2 * l2)) return false;
            continue;
        }
        if (!(d2 <= f2)) return false;
    }
    return true;
}

/* Cotas de un eje para que la poligonal sea monótona donde la curva lo es: si a <= b <= c <= d, la coordenada crece
 * con t (propiedad de Bernstein) y cada vértice queda entre el anterior y el final; al revés si decrece. */
typedef struct cubica_cota {
    double lo, hi;
    int dir; /* 1 crece, -1 decrece, 0 ninguna de las dos */
} cubica_cota;

static inline cubica_cota cubica_cota_de(double a, double b, double c, double d) {
    cubica_cota k = {-INFINITY, INFINITY, 0};
    if (a <= b && b <= c && c <= d) k = (cubica_cota){a, d, 1};
    else if (a >= b && b >= c && c >= d) k = (cubica_cota){d, a, -1};
    return k;
}

static inline double cubica_acotar(cubica_cota *k, double v) {
    v = fmin(fmax(v, k->lo), k->hi);
    if (k->dir > 0) k->lo = v;
    if (k->dir < 0) k->hi = v;
    return v;
}

/* ¿Va la curva al revés de su sentido canónico? Se aplana siempre desde el extremo con (x, y, control vecino) menor
 * en orden lexicográfico, así que la misma curva recorrida en los dos sentidos hace las mismas cuentas. */
static inline bool cubica_al_reves(double x0, double y0, double x1, double y1, double x2, double y2, double x3,
                                   double y3) {
    if (x3 != x0) return x3 < x0;
    if (y3 != y0) return y3 < y0;
    if (x2 != x1) return x2 < x1;
    return y2 < y1;
}

/* Lo que sube y baja entre las filas v->fila0 y v->fila1 la cúbica de alturas y[0..3], en píxeles: entre sus extremos es monótona. */
static double cubica_alto(const bp_vista *v, const double y[4]) {
    const double a = (y[3] - y[0]) + 3.0 * (y[1] - y[2]), b = (y[0] + y[2]) - 2.0 * y[1], c = y[1] - y[0], d = b * b - a * c;
    double t[4] = {0.0, 1.0, 1.0, 1.0}, alto = 0.0, antes = bp_clampd(y[0], v->fila0, v->fila1); /* y'(t) / 3 = a t² + 2 b t + c */
    int n = 1;
    if (d > 0.0) {
        const double q = -(b + copysign(sqrt(d), b)), r = q / a, s = c / q;
        const double u = r < s ? r : s, w = r < s ? s : r;
        if (u > 0.0 && u < 1.0) t[n++] = u;
        if (w > 0.0 && w < 1.0) t[n++] = w;
    }
    for (int i = 1; i <= n; i++) {
        const double z = i == n ? 1.0 : t[i], h = i == n ? y[3] : ((a * z + 3.0 * b) * z + 3.0 * c) * z + y[0];
        const double k = bp_clampd(h, v->fila0, v->fila1);
        alto += fabs(k - antes);
        antes = k;
    }
    return alto;
}
/* Vértices de una cúbica que asoma fuera de la vista (bp_vista), en orden: se guarda cada uno salvo los de una racha
 * que, con el último guardado y el siguiente que se guarde, cabe en una caja (de dispositivo) que no toca la de la
 * vista. Esa racha y la cuerda que la sustituye están en esa caja, que es convexa: el número de vueltas de la ruta en
 * cualquier punto de la vista no cambia, y el trazo de las dos queda a más de lo que sobresale de la vista. */
typedef struct cubica_vista {
    const bp_vista *v;
    double r[4];     /* caja de dispositivo del último guardado y lo pendiente */
    double lx, ly;   /* último vértice pendiente */
    double ldx, ldy; /* y su punto de dispositivo */
    double ux, uy;   /* último vértice, guardado o pendiente */
    bool pend;
    bp_path *mide;   /* con bp_vista.medir, la ruta en la que se apunta la caja de todos; si no, NULL */
} cubica_vista;

static inline bool cubica_vista_fuera(const bp_vista *v, const double r[4]) {
    return r[2] < v->x0 || r[0] > v->x1 || r[3] < v->y0 || r[1] > v->y1;
}

/* ¿Están los cuatro puntos de control dentro de la caja de la vista, menos borde por cada lado? Entonces la curva entera también. */
static bool cubica_en_vista(const bp_vista *v, double borde, double x0, double y0, double x1, double y1, double x2, double y2,
                            double x3, double y3) {
    const double px[4] = {x0, x1, x2, x3}, py[4] = {y0, y1, y2, y3};
    for (int k = 0; k < 4; k++) {
        double dx, dy;
        bp_mat_apply(v->ctm, px[k], py[k], &dx, &dy);
        if (!(dx >= v->x0 + borde && dx <= v->x1 - borde && dy >= v->y0 + borde && dy <= v->y1 - borde)) return false;
    }
    return true;
}

static inline void cubica_vista_caja(double r[4], double dx, double dy) {
    r[0] = r[2] = dx;
    r[1] = r[3] = dy;
}

/* ¿Sigue fuera de la vista la caja r ampliada con (dx, dy)? Entonces queda ampliada. */
static inline bool cubica_vista_sumar(cubica_vista *g, double dx, double dy) {
    double q[4] = {fmin(g->r[0], dx), fmin(g->r[1], dy), fmax(g->r[2], dx), fmax(g->r[3], dy)};
    if (!cubica_vista_fuera(g->v, q)) return false;
    for (int k = 0; k < 4; k++) g->r[k] = q[k];
    return true;
}

/* El vértice (x, y): pendiente si cabe en la racha, o guardado en d[*m] (antes, el pendiente si lo hay). */
static void cubica_vista_paso(cubica_vista *g, bp_pt *d, int *m, double x, double y) {
    double dx, dy;
    bp_mat_apply(g->v->ctm, x, y, &dx, &dy);
    if (g->mide) bp_path_fuera(g->mide, dx, dy, dx, dy);
    g->ux = x;
    g->uy = y;
    bool cabe = cubica_vista_sumar(g, dx, dy);
    if (!cabe && g->pend) {
        d[(*m)++] = (bp_pt){g->lx, g->ly};
        cubica_vista_caja(g->r, g->ldx, g->ldy);
        g->pend = false;
        cabe = cubica_vista_sumar(g, dx, dy);
    }
    if (!cabe) {
        d[(*m)++] = (bp_pt){x, y};
        cubica_vista_caja(g->r, dx, dy);
        return;
    }
    g->lx = x;
    g->ly = y;
    g->ldx = dx;
    g->ldy = dy;
    g->pend = true;
}

/* Vértices que se prueban de una vez contra la vista (cubica_vista_bloque). */
#define CUBICA_BLOQUE 16

/* Coeficientes de Bernstein del polinomio c0 + c1 t + c2 t² + c3 t³ en [ta, tb]: su menor y su mayor, que acotan el
 * polinomio en el intervalo. */
static void cubica_bernstein(const double c[4], double ta, double tb, double *lo, double *hi) {
    double va = c[0] + ta * (c[1] + ta * (c[2] + ta * c[3])), vb = c[0] + tb * (c[1] + tb * (c[2] + tb * c[3]));
    double w = (tb - ta) / 3.0;
    double b1 = va + w * (c[1] + ta * (2.0 * c[2] + 3.0 * ta * c[3]));
    double b2 = vb - w * (c[1] + tb * (2.0 * c[2] + 3.0 * tb * c[3]));
    *lo = fmin(fmin(va, vb), fmin(b1, b2));
    *hi = fmax(fmax(va, vb), fmax(b1, b2));
}

/* ¿Crece (dir > 0) o decrece (dir < 0) el polinomio en [ta, tb] más de 2·err entre dos vértices seguidos (paso h)?
 * Entonces, con errores de redondeo de a lo sumo err, cada valor calculado pasa del anterior: el de tb es el extremo
 * del bloque, y cubica_acotar le da lo mismo que tras recorrer todos. La derivada se acota por sus coeficientes de
 * Bernstein. */
static bool cubica_monotona(const double c[4], int dir, double ta, double tb, double h, double err) {
    double qa = c[1] + ta * (2.0 * c[2] + 3.0 * ta * c[3]), qb = c[1] + tb * (2.0 * c[2] + 3.0 * tb * c[3]);
    double q1 = qa + 0.5 * (tb - ta) * (2.0 * c[2] + 6.0 * ta * c[3]);
    double mn = dir > 0 ? fmin(qa, fmin(q1, qb)) : -fmax(qa, fmax(q1, qb));
    return mn * h > 2.0 * err;
}

/* Cota del error de redondeo de evaluar el polinomio c en [0, 1]. */
static inline double cubica_err(const double c[4]) {
    return 64.0 * DBL_EPSILON * (fabs(c[0]) + fabs(c[1]) + fabs(c[2]) + fabs(c[3]));
}

/* ¿Amplían la caja apuntada solo los extremos del bloque [ta, tb]? En cada eje del dispositivo, si el polinomio no da la vuelta en él, o
 * si no se sale de lo que ya hay. Si no, hay que mirar sus vértices de uno en uno: pasa en dos bloques de la curva por eje. */
static bool cubica_bloque_medido(const cubica_vista *g, const double cx[4], const double cy[4], double ta, double tb) {
    const bp_mat *m = &g->v->ctm;
    const double *q = g->mide->fuera;
    for (int e = 0; e < 2; e++) {
        const double a = e ? m->b : m->a, b = e ? m->d : m->c;
        const double c[4] = {a * cx[0] + b * cy[0] + (e ? m->f : m->e), a * cx[1] + b * cy[1], a * cx[2] + b * cy[2], a * cx[3] + b * cy[3]};
        const double d[4] = {c[1], 2.0 * c[2], 3.0 * c[3], 0.0};
        double lo, hi;
        cubica_bernstein(d, ta, tb, &lo, &hi);
        if (lo >= 0.0 || hi <= 0.0) continue;
        cubica_bernstein(c, ta, tb, &lo, &hi);
        if (!g->mide->con_fuera || !(lo >= q[e] - 1e-6) || !(hi <= q[e + 2] + 1e-6)) return false;
    }
    return true;
}

/* ¿Caben los vértices de [ta, tb] (polinomios cx, cy, con las cotas kx, ky) en la racha pendiente sin tocar la vista?
 * Su caja: la de Bernstein de cada eje, más el último vértice (al que cubica_acotar puede pegarlos) y el error de
 * redondeo. En un eje acotado (monótono), solo si el bloque también lo es (cubica_monotona). Si caben, r crece. */
static bool cubica_vista_bloque(cubica_vista *g, const double cx[4], const double cy[4], const cubica_cota *kx,
                                const cubica_cota *ky, double ta, double tb, double h) {
    double ex = cubica_err(cx), ey = cubica_err(cy);
    if (g->mide && !cubica_bloque_medido(g, cx, cy, ta, tb)) return false;
    if ((kx->dir && !cubica_monotona(cx, kx->dir, ta, tb, h, ex)) ||
        (ky->dir && !cubica_monotona(cy, ky->dir, ta, tb, h, ey))) {
        return false;
    }
    double x0, x1, y0, y1;
    cubica_bernstein(cx, ta, tb, &x0, &x1);
    cubica_bernstein(cy, ta, tb, &y0, &y1);
    x0 = fmin(x0, g->ux) - ex;
    x1 = fmax(x1, g->ux) + ex;
    y0 = fmin(y0, g->uy) - ey;
    y1 = fmax(y1, g->uy) + ey;
    double q[4] = {g->r[0], g->r[1], g->r[2], g->r[3]};
    const double px[4] = {x0, x1, x0, x1}, py[4] = {y0, y0, y1, y1};
    for (int k = 0; k < 4; k++) {
        double dx, dy;
        bp_mat_apply(g->v->ctm, px[k], py[k], &dx, &dy);
        q[0] = fmin(q[0], dx);
        q[1] = fmin(q[1], dy);
        q[2] = fmax(q[2], dx);
        q[3] = fmax(q[3], dy);
    }
    if (!cubica_vista_fuera(g->v, q)) return false;
    for (int k = 0; k < 4; k++) g->r[k] = q[k];
    return true;
}

/* Al llegar a P3 (de dispositivo (dx, dy)): el pendiente se guarda si la racha con P3 ya toca la vista. */
static void cubica_vista_fin(cubica_vista *g, bp_pt *d, int *m, double dx, double dy) {
    if (g->pend && !cubica_vista_sumar(g, dx, dy)) d[(*m)++] = (bp_pt){g->lx, g->ly};
}

/* ¿Va la curva siempre hacia el mismo lado en [ta, tb], en los dos ejes del dispositivo? Entonces sus vértices abarcan, y suben y bajan, lo
 * mismo que el primero y el último. */
static bool cubica_bloque_recto(const bp_mat *m, const double cx[4], const double cy[4], double ta, double tb) {
    for (int e = 0; e < 2; e++) {
        const double a = e ? m->b : m->a, b = e ? m->d : m->c;
        const double d[4] = {a * cx[1] + b * cy[1], 2.0 * (a * cx[2] + b * cy[2]), 3.0 * (a * cx[3] + b * cy[3]), 0.0};
        double lo, hi;
        cubica_bernstein(d, ta, tb, &lo, &hi);
        if (!(lo >= 0.0 || hi <= 0.0)) return false;
    }
    return true;
}

/* Lo que suben y bajan unos vértices seguidos entre las filas f0 y f1, y su caja, en píxeles. */
typedef struct cubica_cuenta {
    const bp_mat *m;
    double f0, f1, caja[4], alto, antes;
    int n;
} cubica_cuenta;
static void cubica_contar(cubica_cuenta *c, double x, double y) {
    double dx, dy;
    bp_mat_apply(*c->m, x, y, &dx, &dy);
    const double alto = bp_clampd(dy, c->f0, c->f1);
    const bool una = c->n++ == 0;
    c->caja[0] = una ? dx : fmin(c->caja[0], dx);
    c->caja[1] = una ? dy : fmin(c->caja[1], dy);
    c->caja[2] = una ? dx : fmax(c->caja[2], dx);
    c->caja[3] = una ? dy : fmax(c->caja[3], dy);
    c->alto += una ? 0.0 : fabs(alto - c->antes);
    c->antes = alto;
}

/* Los polinomios de los vértices de la cúbica q, con k = h²/2, o 0 si no se mueven (path_cubica). */
static inline void cubica_polinomios(const double q[8], double k, double cx[4], double cy[4]) {
    for (int e = 0; e < 2; e++) {
        const double p0 = q[e], p1 = q[2 + e], p2 = q[4 + e], p3 = q[6 + e], a = (p0 + p2) - 2.0 * p1, b = (p1 + p3) - 2.0 * p2;
        double *c = e ? cy : cx;
        c[0] = p0 - k * a;
        c[1] = 3.0 * (p1 - p0) - k * (b - a);
        c[2] = 3.0 * a;
        c[3] = (p3 - p0) + 3.0 * (p1 - p2);
    }
}

/* La curva r tal como la deja path_cubica en la página entera, contada. Allí le faltan solo los vértices de fuera de la página: se eligen
 * igual, con su caja. */
static void cubica_en_pagina(cubica_cuenta *c, const bp_resumida *r, const bp_vista *vista) {
    const double *q = r->q, margen = -vista->x0;
    const int n = r->n;
    const double h = 1.0 / n;
    double cx[4], cy[4];
    cubica_polinomios(q, n >= 4 ? 0.5 * h * h : 0.0, cx, cy);
    cubica_cota kx = cubica_cota_de(q[0], q[2], q[4], q[6]), ky = cubica_cota_de(q[1], q[3], q[5], q[7]);
    bp_vista v = *vista;
    v.x0 = v.pagina[0] - margen;
    v.y0 = v.pagina[1] - margen;
    v.x1 = v.pagina[2] + margen;
    v.y1 = v.pagina[3] + margen;
    const bool ver = !cubica_en_vista(&v, v.borde, q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7]) &&
                     (v.borde == 0.0 || !cubica_en_vista(&v, 0.0, q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7]));
    cubica_vista g = {&v, {0.0, 0.0, 0.0, 0.0}, 0.0, 0.0, 0.0, 0.0, q[0], q[1], false, NULL};
    bp_pt d[2];
    double dx, dy;
    bp_mat_apply(v.ctm, q[0], q[1], &dx, &dy);
    cubica_vista_caja(g.r, dx, dy);
    cubica_contar(c, q[0], q[1]);
    for (int i = 1; i < n; i++) {
        const int j = i + CUBICA_BLOQUE - 1;
        const bool callan = ver && j < n && cubica_vista_bloque(&g, cx, cy, &kx, &ky, i * h, j * h, h);
        if (callan) i = j;
        double x = cubica_acotar(&kx, cx[0] + i * h * (cx[1] + i * h * (cx[2] + i * h * cx[3])));
        double y = cubica_acotar(&ky, cy[0] + i * h * (cy[1] + i * h * (cy[2] + i * h * cy[3])));
        if (callan) {
            g.lx = g.ux = x;
            g.ly = g.uy = y;
            bp_mat_apply(v.ctm, x, y, &g.ldx, &g.ldy);
            g.pend = true;
        } else if (ver) {
            int m = 0;
            cubica_vista_paso(&g, d, &m, x, y);
            for (int k = 0; k < m; k++) cubica_contar(c, d[k].x, d[k].y);
        } else {
            cubica_contar(c, x, y);
            if (j < n && cubica_bloque_recto(&v.ctm, cx, cy, i * h, j * h)) { /* basta con su último vértice */
                c->n += j - i - 1;
                i = j;
                x = cubica_acotar(&kx, cx[0] + i * h * (cx[1] + i * h * (cx[2] + i * h * cx[3])));
                y = cubica_acotar(&ky, cy[0] + i * h * (cy[1] + i * h * (cy[2] + i * h * cy[3])));
                cubica_contar(c, x, y);
            }
        }
    }
    if (ver) {
        int m = 0;
        bp_mat_apply(v.ctm, q[6], q[7], &dx, &dy);
        cubica_vista_fin(&g, d, &m, dx, dy);
        if (m) cubica_contar(c, d[0].x, d[0].y);
    }
    cubica_contar(c, q[6], q[7]);
}

double bp_path_en_pagina(bp_path *p, bool justo, double caja[4]) {
    double *t = p->pagina_borde, margen = 0.0;
    p->con_pagina = p->resumidas_len > 0;
    p->pagina_puntos = p->resumidas_len > BP_RESUMIDAS_MAX ? BP_RESUMIDAS_MAX : 0;
    for (int k = 0; k < 5; k++) t[k] = 0.0;
    for (int k = 0; k < 4; k++) caja[k] = 0.0;
    if (p->pagina_puntos || !p->con_pagina) return 0.0;
    bp_vista v = *p->resumidas_vista;
    v.fila0 = v.pagina[1];
    v.fila1 = v.pagina[3];
    bp_vista dentro = v;
    dentro.x0 = v.pagina[0];
    dentro.y0 = v.pagina[1];
    dentro.x1 = v.pagina[2];
    dentro.y1 = v.pagina[3];
    for (int i = 0; i < p->resumidas_len; i++) {
        const bp_resumida *r = &p->resumidas[i];
        const double *q = r->q;
        cubica_cuenta suya = {.m = &v.ctm, .f0 = v.fila0, .f1 = v.fila1}, esta = suya;
        double grande[4];
        if (!justo && cubica_en_vista(&dentro, 0.0, q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7])) {
            double y[4], x;
            for (int k = 0; k < 4; k++) {
                bp_mat_apply(v.ctm, q[2 * k], q[2 * k + 1], &x, &y[k]);
                grande[0] = k ? fmin(grande[0], x) : x;
                grande[1] = k ? fmin(grande[1], y[k]) : y[k];
                grande[2] = k ? fmax(grande[2], x) : x;
                grande[3] = k ? fmax(grande[3], y[k]) : y[k];
            }
            cubica_contar(&suya, q[0], q[1]);
            cubica_contar(&suya, q[6], q[7]);
            suya.alto = cubica_alto(&v, y);
            suya.n = r->n + 1;
            margen += 2.0; /* los vértices se apartan de la curva menos que la tolerancia, y da la vuelta dos veces como mucho */
        } else {
            cubica_en_pagina(&suya, r, &v);
            memcpy(grande, suya.caja, sizeof(grande));
        }
        for (int k = 0; k <= r->quedan; k++) cubica_contar(&esta, p->pts[r->desde + k].x, p->pts[r->desde + k].y);
        for (int k = 0; k < 2; k++) {
            t[k] = i ? fmin(t[k], suya.caja[k]) : suya.caja[k];
            t[k + 2] = i ? fmax(t[k + 2], suya.caja[k + 2]) : suya.caja[k + 2];
            caja[k] = i ? fmin(caja[k], grande[k]) : grande[k];
            caja[k + 2] = i ? fmax(caja[k + 2], grande[k + 2]) : grande[k + 2];
        }
        t[4] += suya.alto - esta.alto;
        p->pagina_puntos += suya.n - esta.n;
    }
    return margen;
}

/* Apunta en p la cúbica q de n tramos, a la que le quedan `quedan` puntos detrás del último. */
static void cubica_apuntar(bp_path *p, const double q[8], int n, int quedan, const bp_vista *vista) {
    if (p->resumidas_len > BP_RESUMIDAS_MAX) return;
    if (!p->resumidas_vista) p->resumidas_vista = (bp_vista *)malloc(sizeof(bp_vista));
    if (p->resumidas_len == p->resumidas_cap) {
        const int cap = p->resumidas_cap ? 2 * p->resumidas_cap : 16;
        bp_resumida *r = (bp_resumida *)realloc(p->resumidas, (size_t)cap * sizeof(*r));
        if (r) {
            p->resumidas = r;
            p->resumidas_cap = cap;
        }
    }
    if (!p->resumidas_vista || p->resumidas_len == p->resumidas_cap) {
        bp_reserva_falto();
        return;
    }
    if (p->resumidas_len == 0) *p->resumidas_vista = *vista;
    bp_resumida *r = &p->resumidas[p->resumidas_len++];
    memcpy(r->q, q, sizeof(r->q));
    r->n = n;
    r->desde = p->pt_len - 1;
    r->quedan = quedan;
}

/* Cúbica de Bézier del punto actual P0 a P3 en n tramos de igual paso en t.
 *
 * Número de tramos. Cota de Wang: la poligonal de los puntos B(i/n) dista de la curva a lo sumo 3·2/8 · M / n², con
 * M = max(|P0 − 2P1 + P2|, |P1 − 2P2 + P3|), en cualquier cúbica (bucles y cúspides incluidos). Con
 * n = ceil(sqrt(0,75 M / flatness)) el error no pasa de `flatness` (unidades de la ruta). Si P1 y P2 ya están a no
 * más de `flatness` de la cuerda (cubica_plana), un solo tramo: así una Bézier recta es exactamente `x3 y3 l` (A2 lo
 * da por hecho). Tope de BP_CUBICA_MAX_TRAMOS; por encima, el error crece como M / n² (curvas de cientos de miles
 * de píxeles, casi siempre fuera de la página). Con coordenadas no finitas, un tramo hasta P3.
 *
 * Vértices interiores. La poligonal inscrita queda toda del lado cóncavo y pierde área de forma sistemática. Cada
 * vértice interior se mueve a B(t) − h²/12 · B''(t) (h = 1/n): con B'' casi constante en un tramo, el área entre la
 * curva y la poligonal se anula (la flecha de la cuerda es h²|B''|/8 y su segmento mide 2/3 de flecha por cuerda), y
 * el error máximo baja de h²|B''|/8 a h²|B''|/12. La cota de Wang sigue valiendo: lo que se añade es a lo sumo
 * (1/12)(6M)h² más el cambio de B'' en un tramo, (1/12)(12M)h³, y 0,5 M h² + M h³ <= 0,75 M h² si n >= 4; con
 * n < 4 no se mueve nada. P0 y P3 no se mueven, así que las uniones con otros tramos no cambian.
 *
 * Exactitud. La misma curva recorrida al revés da los mismos puntos en orden inverso (cubica_al_reves). Cada eje en
 * que el polígono de control es monótono da vértices monótonos (cubica_cota).
 *
 * Con `area` (contornos de glifos), el polígono conserva el área también con pocos tramos, donde la poligonal sin
 * corregir pierde hasta 2/3 de flecha por cuerda: de un trazo más fino que la tolerancia (la letra de un par de
 * píxeles), casi todo. Con n >= 2 tramos, los n - 1 vértices interiores se mueven n / (n - 1) veces lo de arriba, lo
 * que compensa el área de las n cuerdas y no solo de n - 1. Con uno, la cuerda sola, y se devuelve el área con signo
 * entre la curva y la cuerda, (3 a×b + 3 a×c + 6 b×c) / 20 con a, b, c los puntos 1, 2 y 3 menos el 0, para que quien
 * llama la reparta entre los vértices del contorno (kf_emitir).
 *
 * Con `vista`, si algún punto de control cae fuera de su caja, los vértices fuera de ella se resumen (cubica_vista):
 * los que quedan son los mismos, con las mismas cuentas, y una curva gigante que apenas cruza la página da unos pocos
 * tramos en vez de BP_CUBICA_MAX_TRAMOS. Los bloques de CUBICA_BLOQUE vértices que caben enteros en una racha ni se
 * calculan (cubica_vista_bloque), salvo el último. */
static double path_cubica(bp_path *p, double x1, double y1, double x2, double y2, double x3, double y3,
                          double flatness, bool area, const bp_vista *vista) {
    bp_path_asentar(p);
    if (!p->has_cur || p->sub_len == 0) {
        bp_path_move(p, x3, y3);
        return 0.0;
    }
    if (BP_SUB_CLOSED(&p->subs[p->sub_len - 1])) {
        bp_path_move(p, p->cur_x, p->cur_y);
    }
    if (!(flatness > 0.0)) flatness = 0.25;
    double ex = x3, ey = y3;
    double x0 = p->cur_x, y0 = p->cur_y;
    bool rev = cubica_al_reves(x0, y0, x1, y1, x2, y2, x3, y3);
    if (rev) {
        double t;
        t = x0; x0 = x3; x3 = t;
        t = y0; y0 = y3; y3 = t;
        t = x1; x1 = x2; x2 = t;
        t = y1; y1 = y2; y2 = t;
    }
    double ax = (x0 + x2) - 2.0 * x1, ay = (y0 + y2) - 2.0 * y1;
    double bx = (x1 + x3) - 2.0 * x2, by = (y1 + y3) - 2.0 * y2;
    double q = 0.75 * sqrt(fmax(ax * ax + ay * ay, bx * bx + by * by)) / flatness;
    int n;
    if (isnan(q) || q <= 1.0 || cubica_plana(x0, y0, x1, y1, x2, y2, x3, y3, flatness)) {
        n = 1;
    } else if (q < (double)BP_CUBICA_MAX_TRAMOS * BP_CUBICA_MAX_TRAMOS) {
        n = (int)ceil(sqrt(q));
    } else {
        n = isfinite(q) ? BP_CUBICA_MAX_TRAMOS : 1;
    }
    if (n == 1) {
        bp_path_line(p, ex, ey);
        if (!area) return 0.0;
        double s = ((x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0)) +
                   ((x1 - x0) * (y3 - y0) - (y1 - y0) * (x3 - x0)) +
                   2.0 * ((x2 - x0) * (y3 - y0) - (y2 - y0) * (x3 - x0));
        return rev ? -0.15 * s : 0.15 * s;
    }
    if (p->pt_len + n > p->pt_cap && !bp_path_grow_pts(p, n)) return 0.0;
    if (vista) p->con_curvas = true;

    double h = 1.0 / n;
    /* V(t) = B(t) − h²/12 · B''(t), con B''(t) = 6((1 − t) a + t b): V(t) = c0 + t (c1 + t (c2 + t c3)) */
    double k = area ? 0.5 * h * h * n / (n - 1) : (n >= 4 ? 0.5 * h * h : 0.0);
    double c0x = x0 - k * ax, c0y = y0 - k * ay;
    double c1x = 3.0 * (x1 - x0) - k * (bx - ax), c1y = 3.0 * (y1 - y0) - k * (by - ay);
    double c2x = 3.0 * ax, c2y = 3.0 * ay;
    double c3x = (x3 - x0) + 3.0 * (x1 - x2), c3y = (y3 - y0) + 3.0 * (y1 - y2);
    cubica_cota kx = cubica_cota_de(x0, x1, x2, x3), ky = cubica_cota_de(y0, y1, y2, y3);
    bp_pt *d = p->pts + p->pt_len;
    cubica_vista g = {vista, {0.0, 0.0, 0.0, 0.0}, 0.0, 0.0, 0.0, 0.0, x0, y0, false, vista && vista->medir ? p : NULL};
    const bool sella = vista && !cubica_en_vista(vista, vista->borde, x0, y0, x1, y1, x2, y2, x3, y3);
    const bool ver = sella && !vista->entera && (vista->borde == 0.0 || !cubica_en_vista(vista, 0.0, x0, y0, x1, y1, x2, y2, x3, y3));
    if (sella) { /* con otro grosor podría tener otros vértices */
        const double de[8] = {x0, y0, x1, y1, x2, y2, x3, y3};
        p->sello = bp_huella(bp_path_sello(p) ^ (uint64_t)rev, de, sizeof(de));
        p->sello_subs = p->sub_len;
    }
    const double cx[4] = {c0x, c1x, c2x, c3x}, cy[4] = {c0y, c1y, c2y, c3y};
    if (ver) {
        double dx, dy;
        bp_mat_apply(vista->ctm, x0, y0, &dx, &dy);
        cubica_vista_caja(g.r, dx, dy);
        if (g.mide) bp_path_fuera(p, dx, dy, dx, dy);
    }
    int m = ver ? 0 : n - 1;
    for (int i = 1; i < n; i++) {
        /* bloque entero en la racha: solo hace falta su último vértice */
        int j = i + CUBICA_BLOQUE - 1;
        bool salta = ver && j < n && cubica_vista_bloque(&g, cx, cy, &kx, &ky, i * h, j * h, h);
        if (salta) i = j;
        double t = i * h;
        double vx = cubica_acotar(&kx, c0x + t * (c1x + t * (c2x + t * c3x)));
        double vy = cubica_acotar(&ky, c0y + t * (c1y + t * (c2y + t * c3y)));
        if (salta) {
            g.lx = g.ux = vx;
            g.ly = g.uy = vy;
            bp_mat_apply(vista->ctm, vx, vy, &g.ldx, &g.ldy);
            if (g.mide) bp_path_fuera(p, g.ldx, g.ldy, g.ldx, g.ldy);
            g.pend = true;
        } else if (ver) {
            cubica_vista_paso(&g, d, &m, vx, vy);
        } else {
            d[rev ? n - 1 - i : i - 1] = (bp_pt){vx, vy};
        }
    }
    if (ver) {
        double dx, dy;
        bp_mat_apply(vista->ctm, x3, y3, &dx, &dy);
        cubica_vista_fin(&g, d, &m, dx, dy);
        if (m < n - 1) p->resumida = true;
        p->callados += n - 1 - m;
        for (int i = 0; rev && i < m / 2; i++) {
            bp_pt t = d[i];
            d[i] = d[m - 1 - i];
            d[m - 1 - i] = t;
        }
    }
    d[m].x = ex;
    d[m].y = ey;
    /* Cuántos quedan depende de la vista; lo que cuesta el trazado, no (ku_lineas): cuenta siempre lo que sube y baja la curva, no sus vértices.
     * Si va siempre hacia el mismo lado, es lo mismo. */
    if (vista && vista->fila1 > vista->fila0 && (ver || !ky.dir || (vista->ctm.b != 0.0 && !(vista->ctm.d == 0.0 && kx.dir)))) {
        const bp_mat *w = &vista->ctm;
        const double de[4] = {BP_AFIN(w->b, x0, w->d, y0, w->f), BP_AFIN(w->b, x1, w->d, y1, w->f), BP_AFIN(w->b, x2, w->d, y2, w->f),
                              BP_AFIN(w->b, x3, w->d, y3, w->f)};
        double alto = cubica_alto(vista, de), antes = bp_clampd(rev ? de[3] : de[0], vista->fila0, vista->fila1);
        for (int i = 0; i <= m; i++) {
            const double y = bp_clampd(BP_AFIN(w->b, d[i].x, w->d, d[i].y, w->f), vista->fila0, vista->fila1);
            alto -= fabs(y - antes);
            antes = y;
        }
        p->curvas_alto += alto;
    }
    if (ver && m < n - 1 && vista->pagina[0] < vista->pagina[2]) {
        const double de[8] = {x0, y0, x1, y1, x2, y2, x3, y3};
        cubica_apuntar(p, de, n, m + 1, vista);
    }
    if (vista && !(kx.dir && ky.dir)) { /* lo mismo para bp_rs_cabe, sin recortar a la página */
        double largo[2] = {fabs(x1 - x0) + fabs(x2 - x1) + fabs(x3 - x2), fabs(y1 - y0) + fabs(y2 - y1) + fabs(y3 - y2)};
        bp_pt antes = {p->cur_x, p->cur_y};
        for (int i = 0; i <= m; antes = d[i++]) {
            largo[0] -= fabs(d[i].x - antes.x);
            largo[1] -= fabs(d[i].y - antes.y);
        }
        p->curvas_largo[0] += largo[0];
        p->curvas_largo[1] += largo[1];
    }
    p->pt_len += m + 1;
    if (sella) p->sello_pts = p->pt_len;
    p->subs[p->sub_len - 1].count_closed += (uint32_t)(m + 1);
    p->cur_x = ex;
    p->cur_y = ey;
    return 0.0;
}

void bp_path_cubic(bp_path *p, double x1, double y1, double x2, double y2, double x3, double y3, double flatness,
                   const bp_vista *vista) {
    path_cubica(p, x1, y1, x2, y2, x3, y3, flatness, false, vista);
}

/* Las curvas pendientes de p (bp_curvas), en orden y con sus parámetros: los vértices que habría dado bp_path_cubic al
 * leer cada una. El cierre y el punto actual, que ya son los de la ruta entera, no cambian. */
void bp_path_aplanar_curvas(bp_path *p) {
    bp_curvas *q = p->curvas;
    double x = p->cur_x, y = p->cur_y;
    uint32_t cierre = p->subs[0].count_closed & BP_SUB_CLOSED_BIT;
    p->por_aplanar = false;
    p->subs[0].count_closed &= ~BP_SUB_CLOSED_BIT;
    p->cur_x = q->p[0].x;
    p->cur_y = q->p[0].y;
    for (int i = 0; i < q->n; i++) {
        const bp_pt *c = &q->p[3 * i + 1];
        bp_path_cubic(p, c[0].x, c[0].y, c[1].x, c[1].y, c[2].x, c[2].y, q->tol, q->con_vista ? &q->vista : NULL);
    }
    p->subs[0].count_closed |= cierre;
    p->cur_x = x;
    p->cur_y = y;
    q->pt_len = p->pt_len;
}

double bp_path_cubic_area(bp_path *p, double x1, double y1, double x2, double y2, double x3, double y3,
                          double flatness) {
    return path_cubica(p, x1, y1, x2, y2, x3, y3, flatness, true, NULL);
}

/* ============================================================================
 * 2. ISO 32000-2 Blend Modes & Compositing
 * ============================================================================ */

static bp_blend_mode parse_single_blend_name(const char *s) {
    if (!s) return BP_BM_NORMAL;
    if (s[0] == '/') s++;
    if (strcmp(s, "Normal") == 0 || strcmp(s, "Compatible") == 0) return BP_BM_NORMAL;
    if (strcmp(s, "Multiply") == 0) return BP_BM_MULTIPLY;
    if (strcmp(s, "Screen") == 0) return BP_BM_SCREEN;
    if (strcmp(s, "Overlay") == 0) return BP_BM_OVERLAY;
    if (strcmp(s, "Darken") == 0) return BP_BM_DARKEN;
    if (strcmp(s, "Lighten") == 0) return BP_BM_LIGHTEN;
    if (strcmp(s, "ColorDodge") == 0) return BP_BM_COLOR_DODGE;
    if (strcmp(s, "ColorBurn") == 0) return BP_BM_COLOR_BURN;
    if (strcmp(s, "HardLight") == 0) return BP_BM_HARD_LIGHT;
    if (strcmp(s, "SoftLight") == 0) return BP_BM_SOFT_LIGHT;
    if (strcmp(s, "Difference") == 0) return BP_BM_DIFFERENCE;
    if (strcmp(s, "Exclusion") == 0) return BP_BM_EXCLUSION;
    if (strcmp(s, "Hue") == 0) return BP_BM_HUE;
    if (strcmp(s, "Saturation") == 0) return BP_BM_SATURATION;
    if (strcmp(s, "Color") == 0) return BP_BM_COLOR;
    if (strcmp(s, "Luminosity") == 0) return BP_BM_LUMINOSITY;
    return (bp_blend_mode)-1;
}

bp_blend_mode bp_parse_blend_mode(const bp_val *v) {
    if (!v) return BP_BM_NORMAL;
    if (v->type == BP_VAL_NAME) {
        bp_blend_mode bm = parse_single_blend_name(v->u.str.s);
        return (int)bm >= 0 ? bm : BP_BM_NORMAL;
    }
    if (v->type == BP_VAL_ARRAY) {
        for (int i = 0; i < v->u.arr.len; i++) {
            const bp_val *it = v->u.arr.items[i];
            if (it && it->type == BP_VAL_NAME) {
                bp_blend_mode bm = parse_single_blend_name(it->u.str.s);
                if ((int)bm >= 0) return bm;
            }
        }
    }
    return BP_BM_NORMAL;
}

BP_X86_INTEGRAR static inline float blend_lum(const float c[3]) {
    return BP_SP3F(0.30f, c[0], 0.59f, c[1], 0.11f, c[2]);
}

/* c = l + (c - l) * m / d, para clang en arm64, que divide y luego suma: en un vector y con el divisor oculto, para que no
 * pase por 1 / d */
static inline void blend_acercar(float c[3], float l, float m, float d) {
    typedef float cuatro __attribute__((vector_size(16)));
    cuatro v = {c[0], c[1], c[2], l}, q = {d, d, d, d};
    BP_PRODUCTO_SUELTO(q);
    v = (v - l) * m / q;
    BP_PRODUCTO_SUELTO(v);
    v += l;
    for (int k = 0; k < 3; k++) c[k] = v[k];
}

BP_X86_INTEGRAR static inline void blend_clip_color(float c[3]) {
    float l = blend_lum(c);
    float n = fminf(c[0], fminf(c[1], c[2]));
    float x = fmaxf(c[0], fmaxf(c[1], c[2]));
    if (n < 0.0f) {
        float d = l - n;
        if (d > 1e-7f) {
            if (BP_CLANG_A64) {
                blend_acercar(c, l, l, d);
            } else {
                c[0] = BP_SUMA_COCF(l, (c[0] - l) * l, d);
                c[1] = BP_SUMA_COCF(l, (c[1] - l) * l, d);
                c[2] = BP_SUMA_COCF(l, (c[2] - l) * l, d);
            }
        } else {
            c[0] = c[1] = c[2] = l;
        }
    }
    if (x > 1.0f) {
        float d = x - l;
        if (d > 1e-7f) {
            if (BP_CLANG_A64) {
                blend_acercar(c, l, 1.0f - l, d);
            } else {
                c[0] = BP_SUMA_COCF(l, (c[0] - l) * (1.0f - l), d);
                c[1] = BP_SUMA_COCF(l, (c[1] - l) * (1.0f - l), d);
                c[2] = BP_SUMA_COCF(l, (c[2] - l) * (1.0f - l), d);
            }
        } else {
            c[0] = c[1] = c[2] = l;
        }
    }
}

BP_X86_INTEGRAR static inline void blend_set_lum(float c[3], const float de[3], bool suelta) {
    float d = suelta ? BP_DIFLUM_SUELTAF(de, c) : BP_DIFLUMF(de, c);
    c[0] += d;
    c[1] += d;
    c[2] += d;
    blend_clip_color(c);
}

static inline float blend_sat(const float c[3]) {
    return fmaxf(c[0], fmaxf(c[1], c[2])) - fminf(c[0], fminf(c[1], c[2]));
}

static inline void blend_set_sat(float c[3], float s) {
    int idx[3] = {0, 1, 2};
    if (c[idx[0]] > c[idx[1]]) { int t = idx[0]; idx[0] = idx[1]; idx[1] = t; }
    if (c[idx[1]] > c[idx[2]]) { int t = idx[1]; idx[1] = idx[2]; idx[2] = t; }
    if (c[idx[0]] > c[idx[1]]) { int t = idx[0]; idx[0] = idx[1]; idx[1] = t; }
    int imin = idx[0], imid = idx[1], imax = idx[2];
    if (c[imax] > c[imin]) {
        c[imid] = (((c[imid] - c[imin]) * s) / (c[imax] - c[imin]));
        c[imax] = s;
    } else {
        c[imid] = 0.0f;
        c[imax] = 0.0f;
    }
    c[imin] = 0.0f;
}

BP_X86_INTEGRAR static inline float blend_sep_chan(bp_blend_mode bm, float cb, float cs) {
    switch (bm) {
    case BP_BM_MULTIPLY:
        return cb * cs;
    case BP_BM_SCREEN:
        return BP_RESTAF(cb + cs, cb, cs);
    case BP_BM_OVERLAY:
        return (cb <= 0.5f) ? (2.0f * cb * cs) : BP_RESTAF(1.0f, 2.0f * (1.0f - cb), 1.0f - cs);
    case BP_BM_DARKEN:
        return fminf(cb, cs);
    case BP_BM_LIGHTEN:
        return fmaxf(cb, cs);
    case BP_BM_COLOR_DODGE:
        if (cb <= 0.0f) return 0.0f;
        if (cs >= 1.0f) return 1.0f;
        return fminf(1.0f, cb / (1.0f - cs));
    case BP_BM_COLOR_BURN:
        if (cb >= 1.0f) return 1.0f;
        if (cs <= 0.0f) return 0.0f;
        return 1.0f - fminf(1.0f, (1.0f - cb) / cs);
    case BP_BM_HARD_LIGHT:
        return (cs <= 0.5f) ? (2.0f * cb * cs) : BP_RESTAF(1.0f, 2.0f * (1.0f - cb), 1.0f - cs);
    case BP_BM_SOFT_LIGHT:
        if (cs <= 0.5f) {
            return BP_SUMAF(cb, (cb - 1.0f) * cb, 1.0f - 2.0f * cs);
        } else {
            const float d = (cb <= 0.25f) ? BP_MASF(BP_MASF(16.0f, cb, -12.0f), cb, 4.0f) * cb : sqrtf(cb);
            return BP_SUMAF(cb, d - cb, 2.0f * cs - 1.0f);
        }
    case BP_BM_DIFFERENCE:
        return fabsf(cb - cs);
    case BP_BM_EXCLUSION:
        return BP_EXCLUSIONF(cb, cs);
    default:
        return cs;
    }
}

BP_X86_INTEGRAR static inline void blend_rgb_inline(bp_blend_mode bm, float br, float bg, float bb,
                                                    float sr, float sg, float sb,
                                                    float *or_, float *og, float *ob) {
    if (bm == BP_BM_NORMAL) {
        *or_ = sr; *og = sg; *ob = sb;
        return;
    }
    br = bp_clampf(br, 0.0f, 1.0f);
    bg = bp_clampf(bg, 0.0f, 1.0f);
    bb = bp_clampf(bb, 0.0f, 1.0f);
    sr = bp_clampf(sr, 0.0f, 1.0f);
    sg = bp_clampf(sg, 0.0f, 1.0f);
    sb = bp_clampf(sb, 0.0f, 1.0f);

    if (bm <= BP_BM_EXCLUSION) {
        *or_ = blend_sep_chan(bm, br, sr);
        *og = blend_sep_chan(bm, bg, sg);
        *ob = blend_sep_chan(bm, bb, sb);
        return;
    }

    float cb[3] = {br, bg, bb};
    float cs[3] = {sr, sg, sb};
    float out[3];

    switch (bm) {
    case BP_BM_HUE:
        out[0] = cs[0]; out[1] = cs[1]; out[2] = cs[2];
        blend_set_sat(out, blend_sat(cb));
        blend_set_lum(out, cb, false);
        break;
    case BP_BM_SATURATION:
        out[0] = cb[0]; out[1] = cb[1]; out[2] = cb[2];
        blend_set_sat(out, blend_sat(cs));
        blend_set_lum(out, cb, false);
        break;
    case BP_BM_COLOR:
        out[0] = cs[0]; out[1] = cs[1]; out[2] = cs[2];
        blend_set_lum(out, cb, true);
        break;
    case BP_BM_LUMINOSITY:
        out[0] = cb[0]; out[1] = cb[1]; out[2] = cb[2];
        blend_set_lum(out, cs, true);
        break;
    default:
        out[0] = sr; out[1] = sg; out[2] = sb;
        break;
    }

    *or_ = bp_clampf(out[0], 0.0f, 1.0f);
    *og = bp_clampf(out[1], 0.0f, 1.0f);
    *ob = bp_clampf(out[2], 0.0f, 1.0f);
}

BP_X86_VERSION(void, blend_rgb_inline, (bp_blend_mode bm, float br, float bg, float bb, float sr, float sg, float sb,
                                        float *or_, float *og, float *ob), (bm, br, bg, bb, sr, sg, sb, or_, og, ob))

void bp_blend_rgb(bp_blend_mode bm, float br, float bg, float bb,
                  float sr, float sg, float sb, float *or_, float *og, float *ob) {
    BP_X86_FN(blend_rgb_inline)(bm, br, bg, bb, sr, sg, sb, or_, og, ob);
}

static inline void composite_recto_px(float *dst, float sr, float sg, float sb,
                                      float sa, bp_blend_mode bm) {
    if (sa <= 1e-7f) return;
    if (sa > 1.0f) sa = 1.0f;
    /* ya redondeados: integrada en quien la llama, GCC reasociaría con las cuentas de fuera */
    BP_FIJARF(sr);
    BP_FIJARF(sg);
    BP_FIJARF(sb);
    BP_FIJARF(sa);

    if (bm == BP_BM_NORMAL) {
        if (sa >= 0.9999f) {
            dst[0] = sr;
            dst[1] = sg;
            dst[2] = sb;
            dst[3] = 1.0f;
            return;
        }
        float ba = dst[3];
        if (ba <= 1e-7f) {
            dst[0] = sr;
            dst[1] = sg;
            dst[2] = sb;
            dst[3] = sa;
            return;
        }
        if (ba >= 0.9999f) {
            float inv_sa = 1.0f - sa;
            dst[0] = BP_MEZCLAF(dst[0], inv_sa, sr, sa);
            dst[1] = BP_MEZCLAF(dst[1], inv_sa, sg, sa);
            dst[2] = BP_MEZCLAF(dst[2], inv_sa, sb, sa);
            dst[3] = 1.0f;
            return;
        }
        float ar = BP_ALFAF(sa, ba);
        if (ar > 1e-7f) {
            float inv_ar = BP_FIJOF(1.0f / ar);
            float bw = ba * (1.0f - sa);
            dst[0] = BP_SOBREF(dst[0], bw, sr, sa) * inv_ar;
            dst[1] = BP_SOBREF(dst[1], bw, sg, sa) * inv_ar;
            dst[2] = BP_SOBREF(dst[2], bw, sb, sa) * inv_ar;
            dst[3] = ar;
        }
        return;
    }

    float ba = dst[3];
    if (ba <= 1e-7f) {
        dst[0] = sr;
        dst[1] = sg;
        dst[2] = sb;
        dst[3] = sa;
        return;
    }
    float ar = BP_ALFAF(sa, ba);
    if (ar > 1e-7f) {
        float bl_r, bl_g, bl_b;
        blend_rgb_inline(bm, dst[0], dst[1], dst[2], sr, sg, sb, &bl_r, &bl_g, &bl_b);
        float wb = (1.0f - sa) * ba;
        float ws = (1.0f - ba) * sa;
        float wbl = sa * ba;
        float inv_ar = BP_FIJOF(1.0f / ar);
        dst[0] = BP_SUMAF(BP_SOBREF(wb, dst[0], ws, sr), wbl, bl_r) * inv_ar;
        dst[1] = BP_SUMAF(BP_SOBREF(wb, dst[1], ws, sg), wbl, bl_g) * inv_ar;
        dst[2] = BP_SUMAF(BP_SOBREF(wb, dst[2], ws, sb), wbl, bl_b) * inv_ar;
        dst[3] = ar;
    }
}
BP_X86_VERSION(void, composite_recto_px, (float *dst, float sr, float sg, float sb, float sa, bp_blend_mode bm),
               (dst, sr, sg, sb, sa, bm))
static inline void composite_straight_px(float *dst, float sr, float sg, float sb,
                                         float sa, bp_blend_mode bm) {
    BP_X86_FN(composite_recto_px)(dst, sr, sg, sb, sa, bm);
}

void bp_composite_pixel(bp_surface *surf, int idx, float sr, float sg, float sb,
                        float sa, bp_blend_mode bm) {
    if (!surf || !surf->rgba || idx < 0 || idx >= surf->w * surf->h) return;
    float *dst = &surf->rgba[(size_t)idx * 4];
    if (!surf->premul) {
        composite_straight_px(dst, sr, sg, sb, sa, bm);
        return;
    }
    /* Premultiplied destination fallback */
    if (sa <= 1e-7f) return;
    if (sa > 1.0f) sa = 1.0f;
    float ba = dst[3];
    float br = (ba > 1e-7f) ? dst[0] / ba : 0.0f;
    float bg = (ba > 1e-7f) ? dst[1] / ba : 0.0f;
    float bb = (ba > 1e-7f) ? dst[2] / ba : 0.0f;
    float tmp[4] = {br, bg, bb, ba};
    composite_straight_px(tmp, sr, sg, sb, sa, bm);
    dst[0] = tmp[0] * tmp[3];
    dst[1] = tmp[1] * tmp[3];
    dst[2] = tmp[2] * tmp[3];
    dst[3] = tmp[3];
}

#if defined(KRIPTA_Q1_TEXBIL)
#include "dibujo/kripta_componer_4px.inc" /* define KRIPTA_COMP4 */
#include "dibujo/kripta_trazo_tramo_corto.inc" /* define BP_TRAMO4, BP_BUCLE4 y BUCLE4_LADOS */
/* componer_fila, de cuatro en cuatro. */
static inline __attribute__((always_inline)) bool componer_fila4(float *d, int n, const float *rgba, float alpha) {
    const float32x4_t eps = vdupq_n_f32(1e-7f), casi = vdupq_n_f32(0.9999f);
    for (int x = 0; x < n; x += 4) {
        const int m = n - x < 4 ? n - x : 4;
        float cola[16] = {0.0f};
        const float *sp = rgba + (size_t)x * 4u;
        if (m < 4) sp = (const float *)memcpy(cola, sp, (size_t)m * 4u * sizeof(float));
        float32x4x4_t f = vld4q_f32(sp);
        const float32x4_t sa = f.val[3] * alpha;
        if (m == 4) { /* lo corriente: todos opacos, o ninguno se ve */
            if (C4_TODOS(vcgeq_f32(sa, casi))) {
                f.val[3] = vdupq_n_f32(1.0f);
                vst4q_f32(d + (size_t)x * 4u, f);
                continue;
            }
            if (!C4_ALGUNO(vcgtq_f32(sa, eps))) continue;
        }
        comp4_px_n(d + (size_t)x * 4u, m, f.val, sa, BP_BM_NORMAL);
    }
    return true;
}
#define BP_FILA4(...) componer_fila4(__VA_ARGS__)
#else
#define BP_TRAMO4(...) false
#define BP_FILA4(...) false
#define BP_BUCLE4(...) false
#define BUCLE4_LADOS 0
#define BP_FIJAR_D2(x) ((void)0)
#endif

typedef struct comp_surf_task {
    bp_surface *dst;
    const bp_surface *src;
    const float *smask_lum;
    float group_alpha;
    bp_blend_mode bm;
    int dx0, dy0;
    int w, y0, y1;
    const uint8_t *clip; /* además de smask_lum y con sus índices: el recorte (comp_surf_filas). NULL: ninguno */
} comp_surf_task;

static void *comp_surf_worker(void *arg) {
    comp_surf_task *t = (comp_surf_task *)arg;
    int w = t->w;
    int dx0 = t->dx0;
    int dy0 = t->dy0;
    bool src_premul = t->src->premul;
    bool dst_premul = t->dst->premul;
    bool src_u8 = (!t->src->rgba && t->src->rgba8_direct != NULL);
    const float inv255 = 1.0f / 255.0f;
    for (int y = t->y0; y < t->y1; y++) {
        size_t row_off = (size_t)(dy0 + y) * (size_t)t->dst->w + (size_t)dx0;
        size_t src_row_off = (size_t)y * (size_t)t->src->w;
#if defined(KRIPTA_COMP4)
        if (t->src->rgba && !src_premul && !dst_premul && comp4_admite(t->bm)) {
            const float32x4_t eps = vdupq_n_f32(1e-7f), cero = vdupq_n_f32(0.0f);
            const float *lum = t->smask_lum ? t->smask_lum + row_off : NULL;
            for (int x = 0; x < w; x += 4) {
                const int n = w - x < 4 ? w - x : 4;
                float cola[16] = {0.0f};
                const float *sp = &t->src->rgba[(src_row_off + (size_t)x) * 4u];
                if (n < 4) sp = (const float *)memcpy(cola, sp, (size_t)n * 4u * sizeof(float));
                const float32x4x4_t f = vld4q_f32(sp);
                float32x4_t sa = vbslq_f32(vcgtq_f32(f.val[3], eps), f.val[3], cero) * t->group_alpha;
                if (lum) sa = sa * comp4_01(comp4_leer(lum + x, n));
                if (n == 4) { /* lo corriente: ninguno se ve, o todos tapan */
                    if (!C4_ALGUNO(vcgtq_f32(sa, eps))) continue;
                    if (t->bm == BP_BM_NORMAL && C4_TODOS(vcgeq_f32(sa, vdupq_n_f32(0.9999f)))) {
                        const float32x4x4_t r = {{f.val[0], f.val[1], f.val[2], vdupq_n_f32(1.0f)}};
                        vst4q_f32(&t->dst->rgba[(row_off + (size_t)x) * 4u], r);
                        continue;
                    }
                }
                comp4_px_n(&t->dst->rgba[(row_off + (size_t)x) * 4u], n, f.val, sa, t->bm);
            }
            continue;
        }
#endif
        for (int x = 0; x < w; x++) {
            size_t di = row_off + (size_t)x;
            size_t si = src_row_off + (size_t)x;
            float sp0, sp1, sp2, sa;
            if (src_u8) {
                const uint8_t *up = &t->src->rgba8_direct[si * 4];
                if (up[3] == 0) continue;
                sp0 = (float)up[0] * inv255;
                sp1 = (float)up[1] * inv255;
                sp2 = (float)up[2] * inv255;
                sa  = (float)up[3] * inv255;
            } else {
                const float *sp = &t->src->rgba[si * 4];
                sa = sp[3];
                if (sa <= 1e-7f) continue;
                sp0 = sp[0]; sp1 = sp[1]; sp2 = sp[2];
            }
            float sr, sg, sb;
            if (src_premul) {
                BP_FIJARF(sa); /* si no, GCC hace de 1 / (u * inv255) otra cosa */
                float inv = BP_FIJOF(1.0f / sa);
                sr = bp_clampf(sp0 * inv, 0.0f, 1.0f);
                sg = bp_clampf(sp1 * inv, 0.0f, 1.0f);
                sb = bp_clampf(sp2 * inv, 0.0f, 1.0f);
            } else {
                sr = sp0;
                sg = sp1;
                sb = sp2;
            }
            sa *= t->group_alpha;
            if (t->smask_lum) {
                sa *= bp_clampf(t->smask_lum[di], 0.0f, 1.0f);
            }
            if (sa <= 1e-7f) continue;
            if (!dst_premul) {
                composite_straight_px(&t->dst->rgba[di * 4], sr, sg, sb, sa, t->bm);
            } else {
                bp_composite_pixel(t->dst, (int)di, sr, sg, sb, sa, t->bm);
            }
        }
    }
    return NULL;
}
BP_X86_VERSION(void *, comp_surf_worker, (void *arg), (arg))

/* Los n píxeles desde la columna x de la fila y de t, con esa máscara (lum[0], la del primero). */
static void comp_surf_trozo(const comp_surf_task *t, int y, int x, int n, const float *lum) {
    const size_t i = ((size_t)(t->dy0 + y) * (size_t)t->dst->w + (size_t)(t->dx0 + x)) * 4u;
    const size_t j = ((size_t)y * (size_t)t->src->w + (size_t)x) * 4u;
    bp_surface dst = {n, 1, t->dst->rgba + i, t->dst->premul, NULL, 0.0f};
    const bp_surface src = {n, 1, t->src->rgba ? t->src->rgba + j : NULL, t->src->premul,
                            t->src->rgba ? NULL : t->src->rgba8_direct + j, 0.0f};
    comp_surf_task u = {&dst, &src, lum, t->group_alpha, t->bm, 0, 0, n, 0, 1, NULL};
    BP_X86_FN(comp_surf_worker)(&u);
}

/* comp_surf_worker con el recorte t->clip. Solo se pasa a float donde corta: lo que tapa entero no se mira, y lo que deja pasar
 * entero va como sin él, porque multiplicar por 1 no cambia nada. */
static void *comp_surf_filas(void *arg) {
    const comp_surf_task *t = (const comp_surf_task *)arg;
    if (!t->clip) return BP_X86_FN(comp_surf_worker)(arg);
    enum { TROZO = 64 }; /* múltiplo de cuatro, como los pasos de comp_surf_worker */
    for (int y = t->y0; y < t->y1; y++) {
        const size_t i = (size_t)(t->dy0 + y) * (size_t)t->dst->w + (size_t)t->dx0;
        const uint8_t *clip = t->clip + i;
        const float *lum = t->smask_lum ? t->smask_lum + i : NULL;
        int llenos = 0; /* cuántos hay seguidos justo antes de x, sin componer todavía */
        for (int x = 0; x < t->w; x += TROZO) {
            const int n = t->w - x < TROZO ? t->w - x : TROZO;
            uint8_t todos = 255, alguno = 0;
            for (int k = 0; k < n; k++) {
                todos &= clip[x + k];
                alguno |= clip[x + k];
            }
            if (todos == 255) {
                llenos += n;
                continue;
            }
            if (llenos > 0) comp_surf_trozo(t, y, x - llenos, llenos, lum ? lum + x - llenos : NULL);
            llenos = 0;
            if (alguno == 0) continue;
            float v[TROZO];
            for (int k = 0; k < n; k++) v[k] = (float)clip[x + k] * (1.0f / 255.0f);
            for (int k = 0; lum && k < n; k++) v[k] = lum[x + k] * v[k];
            comp_surf_trozo(t, y, x, n, v);
        }
        if (llenos > 0) comp_surf_trozo(t, y, t->w - llenos, llenos, lum ? lum + t->w - llenos : NULL);
    }
    return NULL;
}

#if defined(KRIPTA_P6)
/* P6: la misma tarea de K0 con las filas del trozo k. */
typedef struct bp_p_comp_surf {
    comp_surf_task base;
    int h, m;
} bp_p_comp_surf;

static void bp_p_comp_surf_trozo(void *ctx, int k) {
    const bp_p_comp_surf *c = (const bp_p_comp_surf *)ctx;
    comp_surf_task t = c->base;
    bp_p_banda(0, c->h, c->m, k, &t.y0, &t.y1);
    comp_surf_filas(&t);
}
#endif

/* n píxeles RGBA seguidos sobre los de d, sin premultiplicar y en modo Normal: composite_straight_px de cada uno, con su alfa
 * por alpha. */
static void componer_fila(float *d, int n, const float *rgba, float alpha) {
    if (BP_FILA4(d, n, rgba, alpha)) return;
    for (int x = 0; x < n; x++) {
        const float *s = rgba + (size_t)x * 4u;
        const float sa = s[3] * alpha;
        if (sa > 0.0f) composite_straight_px(d + (size_t)x * 4u, s[0], s[1], s[2], sa, BP_BM_NORMAL);
    }
}
BP_X86_VERSION(void, componer_fila, (float *d, int n, const float *rgba, float alpha), (d, n, rgba, alpha))

void bp_componer_fila(float *d, int n, const float *rgba, float alpha) { BP_X86_FN(componer_fila)(d, n, rgba, alpha); }

/* Las filas [0, h) y columnas [0, w) de src sobre dst desde (dx0, dy0), en hilos por bandas de filas. */
static void comp_surf_lanzar(bp_surface *dst, const bp_surface *src, int dx0, int dy0, int w, int h,
                             const float *smask_lum, const uint8_t *clip, float group_alpha, bp_blend_mode bm, int num_threads) {
    int nt = num_threads > 1 ? num_threads : 1;
    if (nt > h) nt = h;
    if (h < 64 || (size_t)w * h < 16384) nt = 1;

    if (nt == 1) {
        comp_surf_task t = {dst, src, smask_lum, group_alpha, bm, dx0, dy0, w, 0, h, clip};
        comp_surf_filas(&t);
        return;
    }

    if (nt > 64) nt = 64;
#if defined(KRIPTA_P6)
    bp_p_comp_surf c = {{dst, src, smask_lum, group_alpha, bm, dx0, dy0, w, 0, h, clip}, h, bp_p_trozos_finos(h, nt)};
    bp_p_repartir(bp_p_comp_surf_trozo, &c, c.m, nt);
#else
    pthread_t threads[64];
    bool thread_ok[64] = {0};
    comp_surf_task tasks[64];
    for (int i = 0; i < nt; i++) {
        int y0 = (int)((int64_t)h * i / nt);
        int y1 = (int)((int64_t)h * (i + 1) / nt);
        tasks[i] = (comp_surf_task){dst, src, smask_lum, group_alpha, bm, dx0, dy0, w, y0, y1, clip};
    }
    for (int i = 1; i < nt; i++) {
        if (bp_pthread_create_small(&threads[i], comp_surf_filas, &tasks[i]) == 0) {
            thread_ok[i] = true;
        } else {
            comp_surf_filas(&tasks[i]);
        }
    }
    comp_surf_filas(&tasks[0]);
    for (int i = 1; i < nt; i++) {
        if (thread_ok[i]) pthread_join(threads[i], NULL);
    }
#endif
}

void bp_composite_surface_offset(bp_surface *dst, const bp_surface *src, int dx0, int dy0,
                                 const float *smask_lum, float group_alpha,
                                 bp_blend_mode bm, int num_threads) {
    bp_composite_surface_recorte(dst, src, dx0, dy0, smask_lum, NULL, group_alpha, bm, num_threads);
}

void bp_composite_surface_recorte(bp_surface *dst, const bp_surface *src, int dx0, int dy0, const float *smask_lum,
                                  const uint8_t *clip, float group_alpha, bp_blend_mode bm, int num_threads) {
    if (!dst || !src || !dst->rgba || (!src->rgba && !src->rgba8_direct) || group_alpha <= 1e-7f) return;
    if (dx0 < 0 || dy0 < 0 || dx0 >= dst->w || dy0 >= dst->h) return;
    int max_w = dst->w - dx0;
    int max_h = dst->h - dy0;
    int w = max_w < src->w ? max_w : src->w;
    int h = max_h < src->h ? max_h : src->h;
    if (w <= 0 || h <= 0) return;
    comp_surf_lanzar(dst, src, dx0, dy0, w, h, smask_lum, clip, group_alpha, bm, num_threads);
}

void bp_composite_surface_caja(bp_surface *dst, const bp_surface *src, const int caja[4], const float *smask_lum,
                               float group_alpha, bp_blend_mode bm, int num_threads) {
    if (!dst || !src || !dst->rgba || (!src->rgba && !src->rgba8_direct) || group_alpha <= 1e-7f) return;
    if (src->w != dst->w || src->h != dst->h) return;
    int x0 = caja[0] > 0 ? caja[0] : 0, y0 = caja[1] > 0 ? caja[1] : 0;
    int x1 = caja[2] < dst->w ? caja[2] : dst->w, y1 = caja[3] < dst->h ? caja[3] : dst->h;
    if (x0 >= x1 || y0 >= y1) return;
    /* src visto desde (x0, y0) con su mismo paso de fila: el trabajador lee src->w como paso. */
    size_t ini = (size_t)y0 * (size_t)src->w + (size_t)x0;
    bp_surface vista = {src->w, y1 - y0, src->rgba ? src->rgba + ini * 4u : NULL, src->premul,
                        src->rgba ? NULL : src->rgba8_direct + ini * 4u, 0.0f};
    comp_surf_lanzar(dst, &vista, x0, y0, x1 - x0, y1 - y0, smask_lum, NULL, group_alpha, bm, num_threads);
}

void bp_capa_componer(bp_surface *surf, int i, int n, const float *fila, const bp_capa *capa) {
    float lum[BP_CAPA_TROZO];
    const uint8_t *clip = capa->clip + i;
    const int corta = bp_capa_corta(clip, n);
    if (corta == 0) return;
    for (int x = 0; corta == 1 && x < n; x++) lum[x] = (float)clip[x] * (1.0f / 255.0f);
    bp_surface dst = {n, 1, surf->rgba + (size_t)i * 4u, surf->premul, NULL, 0.0f};
    const bp_surface src = {n, 1, (float *)(uintptr_t)fila, false, NULL, 0.0f};
    comp_surf_task t = {&dst, &src, corta == 1 ? lum : NULL, capa->alpha, capa->bm, 0, 0, n, 0, 1, NULL};
    BP_X86_FN(comp_surf_worker)(&t);
}

void bp_composite_surface(bp_surface *dst, const bp_surface *src, const float *smask_lum,
                          float group_alpha, bp_blend_mode bm, int num_threads) {
    bp_composite_surface_offset(dst, src, 0, 0, smask_lum, group_alpha, bm, num_threads);
}

/* El recorte a caja (x0, y0, x1, y1) por la matriz m. false si m la degenera. */
bool bp_recorte_de(const double caja[4], bp_mat m, bp_recorte *r) {
    bp_mat inv;
    r->junto = false;
    if (!bp_mat_invert(m, &inv)) return false;
    /* En la caja, x = inv.a·X + inv.c·Y + inv.e e y = inv.b·X + inv.d·Y + inv.f; x - x0 entre el módulo de su
     * gradiente es la distancia en píxeles al lado x = x0. */
    const double lx = hypot(inv.a, inv.c), ly = hypot(inv.b, inv.d);
    if (!(lx > 0.0 && ly > 0.0) || !isfinite(lx) || !isfinite(ly)) return false;
    for (int i = 0; i < 4; i++) {
        const bool en_x = (i & 1) == 0;
        const double sg = i < 2 ? 1.0 : -1.0, l = sg / (en_x ? lx : ly);
        r->nx[i] = l * (en_x ? inv.a : inv.b);
        r->ny[i] = l * (en_x ? inv.c : inv.d);
        r->d[i] = l * ((en_x ? inv.e : inv.f) - caja[i]);
    }
    return true;
}

/* Lo mismo para una superficie de w × h píxeles. Un lado que la deja entera, o que le quita menos de medio
 * píxel (el borde de una página de lado no entero), no recorta. false si no recorta ninguno. */
bool bp_recorte_de_caja(const double caja[4], bp_mat m, int w, int h, bp_recorte *r) {
    if (!bp_recorte_de(caja, m, r)) return false;
    bool recorta = false;
    for (int i = 0; i < 4; i++) {
        if (fmin(r->nx[i] * w, 0.0) + fmin(r->ny[i] * h, 0.0) + r->d[i] > -0.5) {
            r->nx[i] = r->ny[i] = 0.0;
            r->d[i] = 1.0;
        } else {
            recorta = true;
        }
    }
    return recorta;
}

/* Columnas [*a, *b) de la fila y cuyo centro queda a más de dist píxeles hacia dentro de los cuatro lados de r;
 * k: la distancia a cada lado en la columna -0,5. Vacío si *a >= *b. */
static void bp_recorte_tramo(const bp_recorte *r, int y, double dist, double k[4], double *a, double *b) {
    *a = -1e9;
    *b = 1e9;
    for (int i = 0; i < 4; i++) {
        k[i] = r->ny[i] * ((double)y + 0.5) + r->d[i];
        const double n = r->nx[i], corte = n != 0.0 ? (dist - k[i]) / n - 0.5 : 0.0;
        if (n > 0.0) *a = fmax(*a, ceil(corte));
        else if (n < 0.0) *b = fmin(*b, floor(corte) + 1.0);
        else if (k[i] < dist) *b = -1e9;
    }
}

/* Reduce [*x0, *x1) a las columnas a las que llega r en las filas [y0, y1). */
void bp_recorte_columnas(const bp_recorte *r, int y0, int y1, int *x0, int *x1) {
    double k[4], a = 1e9, b = -1e9;
    for (int y = y0; y < y1; y++) {
        double fa, fb;
        bp_recorte_tramo(r, y, -0.5, k, &fa, &fb);
        if (fa < fb) {
            a = fmin(a, fa);
            b = fmax(b, fb);
        }
    }
    *x0 = (int)bp_clampd(a, (double)*x0, (double)*x1);
    *x1 = (int)bp_clampd(b, (double)*x0, (double)*x1);
}

/* Multiplica el alfa de los píxeles [x0, x1) × [y0, y1) de s (float, sin premultiplicar) por lo que r cubre de cada
 * uno: el producto de sus cuatro lados, cada uno por la distancia del centro. Con r->junto, lo deja en esa parte como mucho: lo que
 * acaba en el mismo borde que r (un marco en su caja) ya lleva la suya, y multiplicada contaría dos veces. */
void bp_recorte_filas(bp_surface *s, const bp_recorte *r, int x0, int x1, int y0, int y1) {
    for (int y = y0; y < y1; y++) {
        float *fila = s->rgba + (size_t)y * (size_t)s->w * 4u;
        double k[4], a, b, fa, fb;
        bp_recorte_tramo(r, y, 0.5, k, &a, &b);    /* los de dentro no cambian */
        bp_recorte_tramo(r, y, -0.5, k, &fa, &fb); /* los de fuera quedan transparentes */
        const int f0 = fa < fb ? (int)bp_clampd(fa, (double)x0, (double)x1) : x1;
        const int f1 = fa < fb ? (int)bp_clampd(fb, (double)f0, (double)x1) : x1;
        const int d0 = a < b ? (int)bp_clampd(a, (double)f0, (double)f1) : f1;
        const int d1 = a < b ? (int)bp_clampd(b, (double)d0, (double)f1) : f1;
        for (int x = x0; x < f0; x++) fila[(size_t)x * 4u + 3u] = 0.0f;
        for (int x = f1; x < x1; x++) fila[(size_t)x * 4u + 3u] = 0.0f;
        for (int x = f0; x < f1; x++) {
            if (x == d0) x = d1;
            if (x >= f1) break;
            double cob = 1.0;
            for (int i = 0; i < 4; i++) cob *= bp_clampd(r->nx[i] * ((double)x + 0.5) + k[i] + 0.5, 0.0, 1.0);
            float *alfa = &fila[(size_t)x * 4u + 3u];
            *alfa = r->junto ? fminf(*alfa, (float)cob) : *alfa * (float)cob;
        }
    }
}

/* ¿Deja bp_recorte_filas como están todos los píxeles [x0, x1) x [y0, y1)? Con su misma cuenta: los de dentro no los toca, y a los
 * demás les multiplica el alfa por su cobertura (o lo deja en ella como mucho), que tiene que ser 1 justo. */
bool bp_recorte_dentro(const bp_recorte *r, int x0, int x1, int y0, int y1) {
    for (int y = y0; y < y1; y++) {
        double k[4], a, b;
        bp_recorte_tramo(r, y, 0.5, k, &a, &b);
        for (int x = x0; x < x1; x++) {
            if ((double)x >= a && (double)x < b) {
                if (b >= (double)x1) break;
                x = (int)b - 1;
                continue;
            }
            double cob = 1.0;
            for (int i = 0; i < 4; i++) cob *= bp_clampd(r->nx[i] * ((double)x + 0.5) + k[i] + 0.5, 0.0, 1.0);
            if ((float)cob != 1.0f) return false;
        }
    }
    return true;
}

/* Los píxeles de una superficie de w x h con el centro entre medio píxel hacia dentro de r y dos hacia fuera, y lo que cubre de
 * cada uno (bp_recorte_filas). NULL sin memoria; los suelta quien llama. */
bp_recorte_px *bp_recorte_orilla(const bp_recorte *r, int w, int h, size_t *n) {
    size_t cap = 1024;
    bp_recorte_px *v = (bp_recorte_px *)malloc(cap * sizeof(*v));
    *n = 0;
    for (int y = 0; v && y < h; y++) {
        double k[4], a, b, fa, fb;
        bp_recorte_tramo(r, y, 0.5, k, &a, &b);
        bp_recorte_tramo(r, y, -2.0, k, &fa, &fb);
        if (!(fa < fb)) continue;
        const int f0 = (int)bp_clampd(fa, 0.0, w), f1 = (int)bp_clampd(fb, (double)f0, w);
        const int d0 = a < b ? (int)bp_clampd(a, (double)f0, (double)f1) : f1;
        const int d1 = a < b ? (int)bp_clampd(b, (double)d0, (double)f1) : f1;
        const size_t faltan = (size_t)(d0 - f0) + (size_t)(f1 - d1);
        if (*n + faltan > cap) {
            cap = 2 * (*n + faltan);
            bp_recorte_px *q = (bp_recorte_px *)realloc(v, cap * sizeof(*v));
            if (!q) free(v);
            v = q;
            if (!v) break;
        }
        for (int x = f0; x < f1; x++) {
            if (x == d0) x = d1;
            if (x >= f1) break;
            double cob = 1.0;
            for (int i = 0; i < 4; i++) cob *= bp_clampd(r->nx[i] * ((double)x + 0.5) + k[i] + 0.5, 0.0, 1.0);
            v[*n].i = (uint32_t)((size_t)y * (size_t)w + (size_t)x);
            v[(*n)++].c = (float)cob;
        }
    }
    return v;
}

typedef struct comp_affine_task {
    bp_surface *dst;
    const bp_surface *src;
    bp_mat dst_to_src;
    const float *smask_lum;
    float alpha;
    bp_blend_mode bm;
    int x0, x1, y0, y1;
    const int *solo; /* las únicas columnas en las que src puede no ser transparente, o NULL */
} comp_affine_task;

static inline void fetch_premul_tap(const bp_surface *src, int x, int y, float out[4]) {
    if (!src->rgba && src->rgba8_direct) {
        const uint8_t *p = &src->rgba8_direct[((size_t)y * (size_t)src->w + (size_t)x) * 4];
        const float inv255 = 1.0f / 255.0f;
        if (src->premul) {
            out[0] = (float)p[0] * inv255;
            out[1] = (float)p[1] * inv255;
            out[2] = (float)p[2] * inv255;
            out[3] = (float)p[3] * inv255;
        } else {
            float a = (float)p[3] * inv255;
            out[0] = (float)p[0] * inv255 * a;
            out[1] = (float)p[1] * inv255 * a;
            out[2] = (float)p[2] * inv255 * a;
            out[3] = a;
        }
        return;
    }
    const float *p = &src->rgba[((size_t)y * (size_t)src->w + (size_t)x) * 4];
    if (src->premul) {
        out[0] = p[0];
        out[1] = p[1];
        out[2] = p[2];
        out[3] = p[3];
    } else {
        float a = p[3];
        out[0] = p[0] * a;
        out[1] = p[1] * a;
        out[2] = p[2] * a;
        out[3] = a;
    }
}

/* ---- Texturas que llegan reducidas ----
 * Si a un píxel del destino le corresponde más de un texel, una sola muestra bilineal pierde lo que cae entre una
 * muestra y la siguiente. Entonces el píxel promedia nx × ny muestras bilineales repartidas por su huella, leídas
 * en la textura o, si la huella pasa de 4 texels, en un nivel de su pirámide. Solo la llevan las pequeñas: las demás
 * se eligen con menos de 4 texels por píxel (bp_tex_lado). */

#define BP_TEX_CAJA (4u * sizeof(int))
size_t bp_tex_bytes(int w, int h) {
    if (!bp_tex_con_piramide(w, h)) return (size_t)w * (size_t)h * 4u + BP_TEX_CAJA;
    size_t n = BP_TEX_CAJA;
    for (;;) {
        n += (size_t)w * (size_t)h * 4u;
        if (w <= 1 && h <= 1) return n;
        w = (w + 1) / 2;
        h = (h + 1) / 2;
    }
}

void bp_tex_marcar(uint8_t *tex, int w, int h, const int *caja) {
    int y0 = 0, y1 = caja ? 0 : h, x0 = w, x1 = 0;
    for (int lado = 0; lado < 2; lado++) {
        uint32_t algo = 0;
        while (y0 < y1 && algo == 0) {
            const uint8_t *p = tex + (size_t)(lado ? y1 - 1 : y0) * (size_t)w * 4u;
            for (int x = 0; x < w; x++) {
                uint32_t v;
                memcpy(&v, p + (size_t)x * 4u, 4);
                algo |= v;
            }
            if (algo == 0) lado ? y1-- : y0++;
        }
    }
    for (int y = y0; y < y1; y++) {
        const uint8_t *p = tex + (size_t)y * (size_t)w * 4u;
        uint32_t v = 0;
        for (int x = 0; x < x0; x++) {
            memcpy(&v, p + (size_t)x * 4u, 4);
            if (v) x0 = x;
        }
        for (int x = w - 1; x >= x1; x--) {
            memcpy(&v, p + (size_t)x * 4u, 4);
            if (v) x1 = x + 1;
        }
    }
    const int tiene[4] = {x0, y0, x1, y1};
    memcpy(tex + bp_tex_bytes(w, h) - BP_TEX_CAJA, caja ? caja : tiene, BP_TEX_CAJA);
}

bool bp_tex_caja(const uint8_t *tex, int w, int h, int caja[4]) {
    memcpy(caja, tex + bp_tex_bytes(w, h) - BP_TEX_CAJA, BP_TEX_CAJA);
    return caja[0] > 0 || caja[1] > 0 || caja[2] < w || caja[3] < h;
}

void bp_tex_piramide(uint8_t *tex, int w, int h) {
    const uint8_t *s = tex;
    while (w > 1 || h > 1) {
        int w2 = (w + 1) / 2, h2 = (h + 1) / 2;
        uint8_t *d = tex + (s - tex) + (size_t)w * (size_t)h * 4u;
        for (int y = 0; y < h2; y++) {
            const uint8_t *f0 = s + (size_t)(2 * y) * (size_t)w * 4u;
            const uint8_t *f1 = (2 * y + 1 < h) ? f0 + (size_t)w * 4u : NULL;
            uint8_t *o = d + (size_t)y * (size_t)w2 * 4u;
            int x = 0;
#if defined(KRIPTA_COMP4)
            for (; f1 && 2 * x + 8 <= w; x += 4) { /* de cuatro en cuatro */
                const uint32x4x2_t a = vld2q_u32((const uint32_t *)(const void *)(f0 + 8 * x));
                const uint32x4x2_t b = vld2q_u32((const uint32_t *)(const void *)(f1 + 8 * x));
                const uint8x16_t a0 = vreinterpretq_u8_u32(a.val[0]), a1 = vreinterpretq_u8_u32(a.val[1]);
                const uint8x16_t b0 = vreinterpretq_u8_u32(b.val[0]), b1 = vreinterpretq_u8_u32(b.val[1]);
                const uint16x8_t lo = vaddl_u8(vget_low_u8(a0), vget_low_u8(a1)) +
                                      vaddl_u8(vget_low_u8(b0), vget_low_u8(b1));
                const uint16x8_t hi = vaddl_high_u8(a0, a1) + vaddl_high_u8(b0, b1);
                vst1q_u8(o + 4 * x, vcombine_u8(vrshrn_n_u16(lo, 2), vrshrn_n_u16(hi, 2)));
            }
#endif
            for (; x < w2; x++) {
                bool dos = 2 * x + 1 < w;
                for (int c = 0; c < 4; c++) {
                    unsigned t = f0[8 * x + c] + (dos ? f0[8 * x + 4 + c] : 0u);
                    if (f1) t += f1[8 * x + c] + (dos ? f1[8 * x + 4 + c] : 0u);
                    o[4 * x + c] = (uint8_t)((t + 2u) >> 2);
                }
            }
        }
        s = d;
        w = w2;
        h = h2;
    }
}

#define BP_TEX_MUESTRAS_MAX 16
typedef struct bp_reduccion {
    int nivel, nx, ny; /* nx * ny <= BP_TEX_MUESTRAS_MAX */
    double sx, sy;     /* si no son 0, lo que separa las muestras en cada eje, en píxeles, alrededor del centro */
} bp_reduccion;

/* Muestras por eje para una huella de r texels: n muestras bilineales separadas r / n dan un filtro de varianza
 * (r / n)² (n² − 1) / 12 + 1 / 6; la caja exacta del píxel sobre texels de lado 1, (r² + 1) / 12. La n que más se
 * acerca (1 hasta r = 1,26). */
static int bp_tex_muestras(double r) {
    int mejor = 1;
    double err = 1e300;
    for (int n = 1; n <= 4; n++) {
        double q = r / n;
        double e = fabs(q * q * (double)(n * n - 1) / 12.0 + 1.0 / 6.0 - (r * r + 1.0) / 12.0);
        if (e < err) {
            err = e;
            mejor = n;
        }
    }
    return mejor;
}

/* Con m de destino a textura: el lado de la huella de un píxel en cada eje del destino es |m·(1,0)| y |m·(0,1)|.
 * Cada nivel de la pirámide promedia 2 × 2 texels y su bilineal ensancha el filtro un texel del nivel: solo se sube
 * de nivel mientras la huella mide 4 texels o más, y queda entre 2 y 4 (de 2 a 4 muestras por eje). Solo dentro de
 * una textura sobremuestreada (dst->muestras > 1): sobre la página, la muestra única, que no suma otro
 * filtro al de la textura. En un grupo que se va a promediar (más de 2 muestras por píxel, bp_componer_media) también
 * basta la única mientras la huella mide menos de 2 texels: la media de sus muestras ya cubre los texels de en medio. Las
 * texturas densas se quedan por debajo a propósito: desde BP_TEX_JUNTAS la única se salta texels, y dos por eje repartidas por
 * la huella emborronarían. Van más juntas, lo justo para que su varianza, s² / 4 + 1 / 6 si las separan s texels, sea la de la
 * caja del píxel, (r² + 1) / 12. Con r = 2 es el reparto de siempre. */
#define BP_TEX_JUNTAS 1.5
static double bp_tex_separacion(double r) { return sqrt((r * r - 1.0) / 3.0) / r; }
static bp_reduccion bp_tex_reduccion(const bp_surface *dst, const bp_surface *src, bp_mat m) {
    bp_reduccion q = {0, 1, 1, 0.0, 0.0};
    double rx = hypot(m.a, m.b), ry = hypot(m.c, m.d);
    const bool grupo = dst->muestras > 2.0f, densa = grupo && src->muestras >= BP_TEX_DENSA;
    const double una = densa ? BP_TEX_JUNTAS : 2.0;
    if (!(dst->muestras > 1.0f) || (grupo && rx < una && ry < una)) return q;
    if (!(rx > 1.0 || ry > 1.0) || !(rx < 1e9 && ry < 1e9)) return q;
    const int nx = bp_tex_muestras(rx), ny = bp_tex_muestras(ry);
    if (densa && nx <= 2 && ny <= 2) {
        q.nx = nx;
        q.ny = ny;
        q.sx = nx > 1 ? bp_tex_separacion(rx) : 1.0;
        q.sy = ny > 1 ? bp_tex_separacion(ry) : 1.0;
        return q;
    }
    if (!src->rgba && src->premul && bp_tex_con_piramide(src->w, src->h)) {
        int w = src->w, h = src->h;
        while ((w > 1 || h > 1) && fmax(rx, ry) >= 4.0) {
            w = (w + 1) / 2;
            h = (h + 1) / 2;
            rx *= 0.5;
            ry *= 0.5;
            q.nivel++;
        }
    }
    q.nx = bp_tex_muestras(rx);
    q.ny = bp_tex_muestras(ry);
    return q;
}

/* La /BBox de un formulario recorta como cualquier trayecto (ISO 32000-1, 8.10.1 y 8.5.4): el píxel que cruza su borde lleva la parte
 * de su superficie que cae dentro. Aquí, la mitad de la huella de un píxel en un eje de la textura, con (a, c) lo que avanza
 * ese eje al avanzar un píxel en cada uno del destino. 1/64 menos: el redondeo no convierte en borde un píxel que justo cabe. */
static inline double bp_tex_huella(double a, double c) { return (fabs(a) + fabs(c)) * (0.5 * 63.0 / 64.0); }

/* Columnas [rx0, rx1) de la fila py cuyos centros caen cerca de la textura (con un píxel de margen); con huella, las que la
 * tocan con su superficie: con un giro pequeño, un borde recorre cientos de columnas con el centro fuera y parte de la huella
 * dentro. false: ninguna. */
static inline bool comp_affine_rango(bp_mat m, int sw, int sh, int py, int x0, int x1, bool huella, int *rx0_out, int *rx1_out) {
    double cy = (double)py + 0.5;
    double sx_row = m.c * cy + m.e;
    double sy_row = m.d * cy + m.f;
    const double ru = huella ? bp_tex_huella(m.a, m.c) : 0.0, rv = huella ? bp_tex_huella(m.b, m.d) : 0.0;
    int rx0 = x0, rx1 = x1;
    if (fabs(m.a) > 1e-12) {
        double xa = bp_clampd((-ru - sx_row) / m.a - 0.5, -1e9, 1e9);
        double xb = bp_clampd(((double)sw + ru - sx_row) / m.a - 0.5, -1e9, 1e9);
        int r0 = (m.a > 0.0) ? ((int)floor(xa) - 1) : ((int)floor(xb) - 1);
        int r1 = (m.a > 0.0) ? ((int)ceil(xb) + 1) : ((int)ceil(xa) + 1);
        if (r0 > rx0) rx0 = r0;
        if (r1 < rx1) rx1 = r1;
    }
    if (fabs(m.b) > 1e-12) {
        double ya = bp_clampd((-rv - sy_row) / m.b - 0.5, -1e9, 1e9); /* un giro casi nulo pasa de lo que cabe en un int */
        double yb = bp_clampd(((double)sh + rv - sy_row) / m.b - 0.5, -1e9, 1e9);
        int r0 = (m.b > 0.0) ? ((int)floor(ya) - 1) : ((int)floor(yb) - 1);
        int r1 = (m.b > 0.0) ? ((int)ceil(yb) + 1) : ((int)ceil(ya) + 1);
        if (r0 > rx0) rx0 = r0;
        if (r1 < rx1) rx1 = r1;
    }
    *rx0_out = rx0;
    *rx1_out = rx1;
    return rx0 < rx1;
}

/* La parte de la huella [*s - r, *s + r] que cae dentro de [0, n], y *s en medio de ella. */
static inline float bp_tex_borde(double *s, double r, double n) {
    if (!(r > 0.0)) return *s >= 0.0 && *s < n ? 1.0f : 0.0f;
    const double a = fmax(*s - r, 0.0), b = fmin(*s + r, n);
    if (!(a < b)) return 0.0f;
    *s = 0.5 * (a + b);
    return (float)((b - a) / (2.0 * r));
}

/* Dónde cae, en el píxel, la muestra i de las n de un eje, que separa s (0: repartidas por el píxel). */
static inline double bp_tex_toma(int i, int n, double s) {
    return s > 0.0 ? 0.5 + ((double)i - 0.5 * (double)(n - 1)) * s : ((double)i + 0.5) / (double)n;
}

static inline int bp_tex_lim(int v, int n) { return v < 0 ? 0 : (v >= n ? n - 1 : v); }

#ifdef KRIPTA_Q1_TEXBIL
#include "dibujo/kripta_textura_bilineal.inc"
#endif

/* Una muestra bilineal premultiplicada en (u, v), en texels del nivel (lw × lh) que empieza en t8 (u8) o de la
 * superficie float (nivel 0); los vecinos de fuera se recortan al borde, como en la muestra única. */
static inline void bp_tex_bilineal(const bp_surface *src, const uint8_t *t8, int lw, int lh, double u, double v,
                                   float acc[4]) {
    double fx = u - 0.5, fy = v - 0.5;
    int ix = (int)floor(fx), iy = (int)floor(fy);
    float tx = (float)(fx - (double)ix), ty = (float)(fy - (double)iy);
    int x0 = bp_tex_lim(ix, lw), x1 = bp_tex_lim(ix + 1, lw);
    int y0 = bp_tex_lim(iy, lh), y1 = bp_tex_lim(iy + 1, lh);
    float w00 = (1.0f - tx) * (1.0f - ty), w10 = tx * (1.0f - ty), w01 = (1.0f - tx) * ty, w11 = tx * ty;
    if (t8) {
        const uint8_t *a = t8 + ((size_t)y0 * (size_t)lw + (size_t)x0) * 4u;
        const uint8_t *b = t8 + ((size_t)y0 * (size_t)lw + (size_t)x1) * 4u;
        const uint8_t *c = t8 + ((size_t)y1 * (size_t)lw + (size_t)x0) * 4u;
        const uint8_t *d = t8 + ((size_t)y1 * (size_t)lw + (size_t)x1) * 4u;
        const float k = 1.0f / 255.0f;
        for (int i = 0; i < 4; i++) {
            acc[i] += BP_SP4F((float)a[i], w00, (float)b[i], w10, (float)c[i], w01, (float)d[i], w11) * k;
        }
        return;
    }
    float p00[4], p10[4], p01[4], p11[4];
    fetch_premul_tap(src, x0, y0, p00);
    fetch_premul_tap(src, x1, y0, p10);
    fetch_premul_tap(src, x0, y1, p01);
    fetch_premul_tap(src, x1, y1, p11);
    for (int i = 0; i < 4; i++) acc[i] += BP_SP4F(p00[i], w00, p10[i], w10, p01[i], w01, p11[i], w11);
}

/* La fila py del compuesto afín con la reducción q: cada píxel, la media de sus nx × ny muestras (las que caen
 * fuera de la textura cuentan como transparentes) y la misma composición que la muestra única. */
static void comp_affine_fila_reducida(bp_surface *dst, const bp_surface *src, bp_mat m, const float *smask_lum,
                                      float alpha, bp_blend_mode bm, int py, int x0, int x1, bp_reduccion q) {
    int rx0, rx1;
    const bool juntas = q.sx > 0.0; /* alrededor del centro: en el borde, como la muestra única */
    if (!comp_affine_rango(m, src->w, src->h, py, x0, x1, juntas, &rx0, &rx1)) return;
    const uint8_t *t8 = (!src->rgba && src->premul) ? src->rgba8_direct : NULL;
    int lw = src->w, lh = src->h;
    for (int l = 0; l < q.nivel; l++) {
        t8 += (size_t)lw * (size_t)lh * 4u;
        lw = (lw + 1) / 2;
        lh = (lh + 1) / 2;
    }
    const double esc = ldexp(1.0, -q.nivel);
    const int nt = q.nx * q.ny;
    const size_t row_di = (size_t)py * (size_t)dst->w;
    double tx0[BP_TEX_MUESTRAS_MAX], ty0[BP_TEX_MUESTRAS_MAX];
    for (int j = 0, k = 0; j < q.ny; j++) {
        for (int i = 0; i < q.nx; i++, k++) {
            double cx = (double)rx0 + bp_tex_toma(i, q.nx, q.sx);
            double cy = (double)py + bp_tex_toma(j, q.ny, q.sy);
            tx0[k] = (m.a * cx + m.c * cy + m.e) * esc;
            ty0[k] = (m.b * cx + m.d * cy + m.f) * esc;
        }
    }
    const double sw = (double)src->w * esc, sh = (double)src->h * esc;
    const double du = m.a * esc, dv = m.b * esc;
    const float peso = 1.0f / (float)nt;
    const double ru = juntas ? bp_tex_huella(m.a, m.c) : 0.0, rv = juntas ? bp_tex_huella(m.b, m.d) : 0.0;
    for (int px = rx0; px < rx1; px++) {
        float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        const double paso = (double)(px - rx0);
        float pk = peso;
        double uc = m.a * ((double)px + 0.5) + m.c * ((double)py + 0.5) + m.e, vc = m.b * ((double)px + 0.5) + m.d * ((double)py + 0.5) + m.f;
        if (juntas && !(uc >= ru && uc <= sw - ru && vc >= rv && vc <= sh - rv)) {
            pk = bp_tex_borde(&uc, ru, sw) * bp_tex_borde(&vc, rv, sh);
            if (!(pk > 0.0f)) continue;
            bp_tex_bilineal(src, t8, lw, lh, uc, vc, acc);
        } else {
            for (int k = 0; k < nt; k++) {
                double u = tx0[k] + du * paso, v = ty0[k] + dv * paso;
                if (!(u >= 0.0 && u < sw && v >= 0.0 && v < sh)) continue;
                bp_tex_bilineal(src, t8, lw, lh, u, v, acc);
            }
        }
        float pa = acc[3] * pk;
        if (pa <= 1e-7f) continue;
        float inv_a = BP_FIJOF(1.0f / acc[3]);
        float sr = bp_clampf(acc[0] * inv_a, 0.0f, 1.0f);
        float sg = bp_clampf(acc[1] * inv_a, 0.0f, 1.0f);
        float sb = bp_clampf(acc[2] * inv_a, 0.0f, 1.0f);
        size_t di = row_di + (size_t)px;
        float sa = bp_clampf(pa, 0.0f, 1.0f) * alpha;
        if (smask_lum) sa *= bp_clampf(smask_lum[di], 0.0f, 1.0f);
        if (sa <= 1e-7f) continue;
        if (!dst->premul) {
            composite_straight_px(&dst->rgba[di * 4], sr, sg, sb, sa, bm);
        } else {
            bp_composite_pixel(dst, (int)di, sr, sg, sb, sa, bm);
        }
    }
}

static inline void comp_affine_row_spec(bp_surface *dst, const bp_surface *src,
                                        bp_mat m, const float *smask_lum,
                                        float alpha, bp_blend_mode bm,
                                        int py, int x0, int x1,
                                        bool src_premul, bool dst_premul, bool has_smask) {
    int sw = src->w, sh = src->h, dw = dst->w;
    const float *src_rgba = src->rgba;
    const uint8_t *src_u8 = (!src_rgba) ? src->rgba8_direct : NULL;
    float *dst_rgba = dst->rgba;
    const float inv255 = 1.0f / 255.0f;

    double cy = (double)py + 0.5;
    double sx_row = m.c * cy + m.e;
    double sy_row = m.d * cy + m.f;
    int rx0, rx1;
    if (!comp_affine_rango(m, sw, sh, py, x0, x1, true, &rx0, &rx1)) return;

    const double ru = bp_tex_huella(m.a, m.c), rv = bp_tex_huella(m.b, m.d);
    size_t row_di = (size_t)py * (size_t)dw;
    for (int px = rx0; px < rx1; px++) {
        double cx = (double)px + 0.5;
        double sx = m.a * cx + sx_row;
        double sy = m.b * cx + sy_row;
        float parte = 1.0f;
        if (!(sx >= ru && sx <= (double)sw - ru && sy >= rv && sy <= (double)sh - rv)) {
            parte = bp_tex_borde(&sx, ru, (double)sw) * bp_tex_borde(&sy, rv, (double)sh);
            if (!(parte > 0.0f)) continue;
        }

        double fx = sx - 0.5;
        double fy = sy - 0.5;
        int ix0 = (int)(fx + 1.0) - 1;
        int iy0 = (int)(fy + 1.0) - 1;
        float tx = (float)(fx - (double)ix0);
        float ty = (float)(fy - (double)iy0);

        float w00 = (1.0f - tx) * (1.0f - ty);
        float w10 = tx * (1.0f - ty);
        float w01 = (1.0f - tx) * ty;
        float w11 = tx * ty;

        float pr, pg, pb, pa;
        if (ix0 >= 0 && ix0 + 1 < sw && iy0 >= 0 && iy0 + 1 < sh) {
            if (src_u8) {
                const uint8_t *u00 = src_u8 + ((size_t)iy0 * (size_t)sw + (size_t)ix0) * 4;
                const uint8_t *u10 = u00 + 4;
                const uint8_t *u01 = u00 + (size_t)sw * 4;
                const uint8_t *u11 = u01 + 4;
                if ((u00[3] | u10[3] | u01[3] | u11[3]) == 0) continue;
                pr = BP_SP4F((float)u00[0], w00, (float)u10[0], w10, (float)u01[0], w01, (float)u11[0], w11) * inv255;
                pg = BP_SP4F((float)u00[1], w00, (float)u10[1], w10, (float)u01[1], w01, (float)u11[1], w11) * inv255;
                pb = BP_SP4F((float)u00[2], w00, (float)u10[2], w10, (float)u01[2], w01, (float)u11[2], w11) * inv255;
                pa = BP_SP4F((float)u00[3], w00, (float)u10[3], w10, (float)u01[3], w01, (float)u11[3], w11) * inv255;
            } else {
                const float *p00 = src_rgba + ((size_t)iy0 * (size_t)sw + (size_t)ix0) * 4;
                const float *p10 = p00 + 4;
                const float *p01 = p00 + (size_t)sw * 4;
                const float *p11 = p01 + 4;
                if (src_premul) {
                    pr = BP_SP4F(p00[0], w00, p10[0], w10, p01[0], w01, p11[0], w11);
                    pg = BP_SP4F(p00[1], w00, p10[1], w10, p01[1], w01, p11[1], w11);
                    pb = BP_SP4F(p00[2], w00, p10[2], w10, p01[2], w01, p11[2], w11);
                    pa = BP_SP4F(p00[3], w00, p10[3], w10, p01[3], w01, p11[3], w11);
                } else {
                    float a00 = p00[3], a10 = p10[3], a01 = p01[3], a11 = p11[3];
                    if (a00 >= 0.999999f && a10 >= 0.999999f && a01 >= 0.999999f && a11 >= 0.999999f) {
                        float sr = bp_clampf(BP_SP4F(p00[0], w00, p10[0], w10, p01[0], w01, p11[0], w11), 0.0f, 1.0f);
                        float sg = bp_clampf(BP_SP4F(p00[1], w00, p10[1], w10, p01[1], w01, p11[1], w11), 0.0f, 1.0f);
                        float sb = bp_clampf(BP_SP4F(p00[2], w00, p10[2], w10, p01[2], w01, p11[2], w11), 0.0f, 1.0f);
                        size_t di = row_di + (size_t)px;
                        float sa = alpha;
                        if (has_smask) {
                            sa *= bp_clampf(smask_lum[di], 0.0f, 1.0f);
                            if (sa <= 1e-7f) continue;
                        }
                        if (!dst_premul) {
                            composite_straight_px(&dst_rgba[di * 4], sr, sg, sb, sa, bm);
                        } else {
                            bp_composite_pixel(dst, (int)di, sr, sg, sb, sa, bm);
                        }
                        continue;
                    }
                    pr = BP_SP4F(p00[0], (a00 * w00), p10[0], (a10 * w10), p01[0], (a01 * w01), p11[0], (a11 * w11));
                    pg = BP_SP4F(p00[1], (a00 * w00), p10[1], (a10 * w10), p01[1], (a01 * w01), p11[1], (a11 * w11));
                    pb = BP_SP4F(p00[2], (a00 * w00), p10[2], (a10 * w10), p01[2], (a01 * w01), p11[2], (a11 * w11));
                    pa = a00 * w00 + a10 * w10 + a01 * w01 + a11 * w11;
                }
            }
        } else {
            int cx0 = ix0 < 0 ? 0 : (ix0 >= sw ? sw - 1 : ix0);
            int cx1 = (ix0 + 1) < 0 ? 0 : ((ix0 + 1) >= sw ? sw - 1 : (ix0 + 1));
            int cy0 = iy0 < 0 ? 0 : (iy0 >= sh ? sh - 1 : iy0);
            int cy1 = (iy0 + 1) < 0 ? 0 : ((iy0 + 1) >= sh ? sh - 1 : (iy0 + 1));
            float p00[4], p10[4], p01[4], p11[4];
            fetch_premul_tap(src, cx0, cy0, p00);
            fetch_premul_tap(src, cx1, cy0, p10);
            fetch_premul_tap(src, cx0, cy1, p01);
            fetch_premul_tap(src, cx1, cy1, p11);
            pr = BP_SP4F(p00[0], w00, p10[0], w10, p01[0], w01, p11[0], w11);
            pg = BP_SP4F(p00[1], w00, p10[1], w10, p01[1], w01, p11[1], w11);
            pb = BP_SP4F(p00[2], w00, p10[2], w10, p01[2], w01, p11[2], w11);
            pa = BP_SP4F(p00[3], w00, p10[3], w10, p01[3], w01, p11[3], w11);
        }
        if (pa <= 1e-7f) continue;

        BP_FIJARF(pa);
        float inv_a = BP_FIJOF(1.0f / pa);
        float sr = bp_clampf(pr * inv_a, 0.0f, 1.0f);
        float sg = bp_clampf(pg * inv_a, 0.0f, 1.0f);
        float sb = bp_clampf(pb * inv_a, 0.0f, 1.0f);

        size_t di = row_di + (size_t)px;
        float sa = bp_clampf(pa, 0.0f, 1.0f) * alpha * parte;
        if (has_smask) {
            sa *= bp_clampf(smask_lum[di], 0.0f, 1.0f);
        }
        if (sa <= 1e-7f) continue;

        if (!dst_premul) {
            composite_straight_px(&dst_rgba[di * 4], sr, sg, sb, sa, bm);
        } else {
            bp_composite_pixel(dst, (int)di, sr, sg, sb, sa, bm);
        }
    }
}
BP_X86_VERSION(void, comp_affine_row_spec, (bp_surface *dst, const bp_surface *src, bp_mat m, const float *smask_lum, float alpha,
                                            bp_blend_mode bm, int py, int x0, int x1, bool src_premul, bool dst_premul,
                                            bool has_smask),
               (dst, src, m, smask_lum, alpha, bm, py, x0, x1, src_premul, dst_premul, has_smask))

static void comp_affine_loop(bp_surface *dst, const bp_surface *src,
                             bp_mat m, const float *smask_lum,
                             float alpha, bp_blend_mode bm,
                             int x0, int x1, int y0, int y1,
                             bool src_premul, bool dst_premul, bool has_smask) {
    for (int py = y0; py < y1; py++) {
        BP_X86_FN(comp_affine_row_spec)(dst, src, m, smask_lum, alpha, bm, py, x0, x1,
                             src_premul, dst_premul, has_smask);
    }
}

static void *comp_affine_worker(void *arg) {
    comp_affine_task *t = (comp_affine_task *)arg;
    const bp_surface *src = t->src;
    bp_surface *dst = t->dst;
    bp_mat m = t->dst_to_src;
    const float *smask = t->smask_lum;
    float alpha = t->alpha;
    bp_blend_mode bm = t->bm;
    bool src_premul = src->premul;
    bool dst_premul = dst->premul;
    bool has_smask = (smask != NULL);

    bp_reduccion q = bp_tex_reduccion(dst, src, m);
#ifdef KRIPTA_Q1_TEXBIL
    /* Q1_TEXBIL: texturas u8 con coma fija y pesos de 8 bits (kripta_textura_bilineal.inc); las filas que no caben, por
     * K0. */
    if (!src->rgba && src_premul) {
        for (int py = t->y0; py < t->y1; py++) {
            int rx0, rx1;
            if (!comp_affine_rango(m, src->w, src->h, py, t->x0, t->x1, q.nx * q.ny == 1 || q.sx > 0.0, &rx0, &rx1) ||
                BP_X86_FN(q1_tex_fila)(dst, src, m, smask, alpha, bm, py, rx0, rx1, q, t->solo)) {
                continue;
            }
            comp_affine_fila_reducida(dst, src, m, smask, alpha, bm, py, t->x0, t->x1, q);
        }
        return NULL;
    }
#endif
    if (q.nivel > 0 || q.nx > 1 || q.ny > 1) {
        for (int py = t->y0; py < t->y1; py++) {
            comp_affine_fila_reducida(dst, src, m, smask, alpha, bm, py, t->x0, t->x1, q);
        }
        return NULL;
    }
    if (!has_smask && !dst_premul) {
        if (src_premul) {
            switch (bm) {
            case BP_BM_NORMAL:     comp_affine_loop(dst, src, m, NULL, alpha, BP_BM_NORMAL, t->x0, t->x1, t->y0, t->y1, true, false, false); return NULL;
            case BP_BM_MULTIPLY:   comp_affine_loop(dst, src, m, NULL, alpha, BP_BM_MULTIPLY, t->x0, t->x1, t->y0, t->y1, true, false, false); return NULL;
            case BP_BM_SCREEN:     comp_affine_loop(dst, src, m, NULL, alpha, BP_BM_SCREEN, t->x0, t->x1, t->y0, t->y1, true, false, false); return NULL;
            case BP_BM_DIFFERENCE: comp_affine_loop(dst, src, m, NULL, alpha, BP_BM_DIFFERENCE, t->x0, t->x1, t->y0, t->y1, true, false, false); return NULL;
            case BP_BM_LUMINOSITY: comp_affine_loop(dst, src, m, NULL, alpha, BP_BM_LUMINOSITY, t->x0, t->x1, t->y0, t->y1, true, false, false); return NULL;
            default:               comp_affine_loop(dst, src, m, NULL, alpha, bm, t->x0, t->x1, t->y0, t->y1, true, false, false); return NULL;
            }
        } else {
            switch (bm) {
            case BP_BM_NORMAL:     comp_affine_loop(dst, src, m, NULL, alpha, BP_BM_NORMAL, t->x0, t->x1, t->y0, t->y1, false, false, false); return NULL;
            case BP_BM_MULTIPLY:   comp_affine_loop(dst, src, m, NULL, alpha, BP_BM_MULTIPLY, t->x0, t->x1, t->y0, t->y1, false, false, false); return NULL;
            case BP_BM_SCREEN:     comp_affine_loop(dst, src, m, NULL, alpha, BP_BM_SCREEN, t->x0, t->x1, t->y0, t->y1, false, false, false); return NULL;
            case BP_BM_DIFFERENCE: comp_affine_loop(dst, src, m, NULL, alpha, BP_BM_DIFFERENCE, t->x0, t->x1, t->y0, t->y1, false, false, false); return NULL;
            case BP_BM_LUMINOSITY: comp_affine_loop(dst, src, m, NULL, alpha, BP_BM_LUMINOSITY, t->x0, t->x1, t->y0, t->y1, false, false, false); return NULL;
            default:               comp_affine_loop(dst, src, m, NULL, alpha, bm, t->x0, t->x1, t->y0, t->y1, false, false, false); return NULL;
            }
        }
    }

    comp_affine_loop(dst, src, m, smask, alpha, bm, t->x0, t->x1, t->y0, t->y1,
                     src_premul, dst_premul, has_smask);
    return NULL;
}

#if defined(KRIPTA_P6)
typedef struct bp_p_comp_aff {
    comp_affine_task base;
    int y0, bh, m;
} bp_p_comp_aff;

static void bp_p_comp_aff_trozo(void *ctx, int k) {
    const bp_p_comp_aff *c = (const bp_p_comp_aff *)ctx;
    comp_affine_task t = c->base;
    bp_p_banda(c->y0, c->bh, c->m, k, &t.y0, &t.y1);
    comp_affine_worker(&t);
}
#endif

void bp_textura_caja(bp_mat src_to_dst, const int caja[4], int w, int h, int d[4]) {
    d[0] = d[1] = 0;
    d[2] = w;
    d[3] = h;
    bp_mat inv;
    if (!bp_mat_invert(src_to_dst, &inv)) return;
    /* Lo más lejos que lee un píxel: su huella y el vecino de la muestra bilineal, que en la pirámide mide lo que un texel del nivel
     * (como mucho, media huella: bp_tex_reduccion). */
    const double r = fmax(hypot(inv.a, inv.b), hypot(inv.c, inv.d));
    const double mu = 2.0 + r + 2.0 * (fabs(inv.a) + fabs(inv.c)), mv = 2.0 + r + 2.0 * (fabs(inv.b) + fabs(inv.d));
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (int i = 0; i < 4; i++) {
        double x, y;
        bp_mat_apply(src_to_dst, i & 1 ? caja[2] + mu : caja[0] - mu, i & 2 ? caja[3] + mv : caja[1] - mv, &x, &y);
        x0 = fmin(x0, x);
        y0 = fmin(y0, y);
        x1 = fmax(x1, x);
        y1 = fmax(y1, y);
    }
    if (!(x0 > -1e9 && y0 > -1e9 && x1 < 1e9 && y1 < 1e9)) return;
    d[0] = (int)bp_clampd(floor(x0) - 2.0, 0.0, w);
    d[1] = (int)bp_clampd(floor(y0) - 2.0, 0.0, h);
    d[2] = (int)bp_clampd(ceil(x1) + 2.0, 0.0, w);
    d[3] = (int)bp_clampd(ceil(y1) + 2.0, 0.0, h);
}

void bp_composite_surface_affine(bp_surface *dst, const bp_surface *src, bp_mat src_to_dst, const float *smask_lum,
                                 float alpha, bp_blend_mode bm, const int solo[4], int num_threads) {
    if (!dst || !src || !dst->rgba || (!src->rgba && !src->rgba8_direct) ||
        src->w <= 0 || src->h <= 0 || dst->w <= 0 || dst->h <= 0 || alpha <= 1e-7f) {
        return;
    }
    bp_mat dst_to_src;
    if (!bp_mat_invert(src_to_dst, &dst_to_src)) return;

    double corners[4][2] = {
        {0.0, 0.0},
        {(double)src->w, 0.0},
        {0.0, (double)src->h},
        {(double)src->w, (double)src->h}
    };
    double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
    for (int i = 0; i < 4; i++) {
        double dx, dy;
        bp_mat_apply(src_to_dst, corners[i][0], corners[i][1], &dx, &dy);
        if (dx < minx) minx = dx;
        if (dx > maxx) maxx = dx;
        if (dy < miny) miny = dy;
        if (dy > maxy) maxy = dy;
    }

    int x0 = bp_ent(floor(minx)) - 1;
    int y0 = bp_ent(floor(miny)) - 1;
    int x1 = bp_ent(ceil(maxx)) + 1;
    int y1 = bp_ent(ceil(maxy)) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > dst->w) x1 = dst->w;
    if (y1 > dst->h) y1 = dst->h;
    if (solo && solo[1] > y0) y0 = solo[1];
    if (solo && solo[3] < y1) y1 = solo[3];
    if (x0 >= x1 || y0 >= y1) return;

    int bh = y1 - y0;
    int bw = solo ? solo[2] - solo[0] : x1 - x0;
    int nt = num_threads > 1 ? num_threads : 1;
    if (nt > bh) nt = bh;
    if (bh < 16 || (size_t)bw * bh < 16384) nt = 1;

    if (nt == 1) {
        comp_affine_task t = {dst, src, dst_to_src, smask_lum, alpha, bm, x0, x1, y0, y1, solo};
        comp_affine_worker(&t);
        return;
    }

    if (nt > 64) nt = 64;
#if defined(KRIPTA_P6)
    bp_p_comp_aff c = {{dst, src, dst_to_src, smask_lum, alpha, bm, x0, x1, y0, y1, solo}, y0, bh, bp_p_trozos_finos(bh, nt)};
    bp_p_repartir(bp_p_comp_aff_trozo, &c, c.m, nt);
#else
    pthread_t threads[64];
    bool thread_ok[64] = {0};
    comp_affine_task tasks[64];
    for (int i = 0; i < nt; i++) {
        int ty0 = y0 + (int)((int64_t)bh * i / nt);
        int ty1 = y0 + (int)((int64_t)bh * (i + 1) / nt);
        tasks[i] = (comp_affine_task){dst, src, dst_to_src, smask_lum, alpha, bm, x0, x1, ty0, ty1, solo};
    }
    for (int i = 1; i < nt; i++) {
        if (bp_pthread_create_small(&threads[i], comp_affine_worker, &tasks[i]) == 0) {
            thread_ok[i] = true;
        } else {
            comp_affine_worker(&tasks[i]);
        }
    }
    comp_affine_worker(&tasks[0]);
    for (int i = 1; i < nt; i++) {
        if (thread_ok[i]) pthread_join(threads[i], NULL);
    }
#endif
}

#if defined(KRIPTA_FIJO_FRANJAS)
/* FRANJAS (Kripta Studios, 2026-12-19): filas [r0, r1) de bp_composite_surface_affine y de bp_composite_surface (desplazamiento
 * 0, 0): mismas comprobaciones, misma inversa, mismos límites y el mismo trabajador de fila que K0. */
void bp_fijo_comp_affine_filas(bp_surface *dst, const bp_surface *src, bp_mat src_to_dst,
                               const float *smask_lum, float alpha, bp_blend_mode bm, int r0, int r1) {
    if (!dst || !src || !dst->rgba || (!src->rgba && !src->rgba8_direct) ||
        src->w <= 0 || src->h <= 0 || dst->w <= 0 || dst->h <= 0 || alpha <= 1e-7f) {
        return;
    }
    bp_mat dst_to_src;
    if (!bp_mat_invert(src_to_dst, &dst_to_src)) return;
    double corners[4][2] = {
        {0.0, 0.0},
        {(double)src->w, 0.0},
        {0.0, (double)src->h},
        {(double)src->w, (double)src->h}
    };
    double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
    for (int i = 0; i < 4; i++) {
        double dx, dy;
        bp_mat_apply(src_to_dst, corners[i][0], corners[i][1], &dx, &dy);
        if (dx < minx) minx = dx;
        if (dx > maxx) maxx = dx;
        if (dy < miny) miny = dy;
        if (dy > maxy) maxy = dy;
    }
    int x0 = bp_ent(floor(minx)) - 1;
    int y0 = bp_ent(floor(miny)) - 1;
    int x1 = bp_ent(ceil(maxx)) + 1;
    int y1 = bp_ent(ceil(maxy)) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > dst->w) x1 = dst->w;
    if (y1 > dst->h) y1 = dst->h;
    if (x0 >= x1 || y0 >= y1) return;
    if (y0 < r0) y0 = r0;
    if (y1 > r1) y1 = r1;
    if (y0 >= y1) return;
    comp_affine_task t = {dst, src, dst_to_src, smask_lum, alpha, bm, x0, x1, y0, y1, NULL};
    comp_affine_worker(&t);
}

/* La fila y de dst: el píxel dx0 + x (x en [x0, x1)) se compone con la media, ponderada por el alfa, de las s × s
 * muestras (x·s + i, j) de src, que tiene s filas de sw muestras RGBA sin premultiplicar. */
static void componer_media(bp_surface *dst, const float *src, int sw, int s, int dx0, int y, int x0, int x1,
                           const float *smask_lum, float alpha, bp_blend_mode bm) {
    const float norma = 1.0f / (float)(s * s);
    const size_t fila = (size_t)y * (size_t)dst->w + (size_t)dx0;
    int x = x0;
#if defined(KRIPTA_COMP4)
    if (s == 4 && !dst->premul && comp4_admite(bm)) {
        const float32x4_t uno = vdupq_n_f32(1.0f);
        for (; x < x1; x += 4) {
            const int n = x1 - x < 4 ? x1 - x : 4;
            float32x4_t m[4][4]; /* m[canal][píxel]: la suma por columnas de sus cuatro filas */
            for (int k = 0; k < 4; k++) {
                float32x4_t a[4]; /* el alfa de cada fila; se suman por pares, sin dejar el orden al compilador */
                for (int c = 0; c < 4; c++) m[c][k] = a[c] = vdupq_n_f32(0.0f);
                for (int j = 0; k < n && j < 4; j++) {
                    const float32x4x4_t p = vld4q_f32(src + ((size_t)j * (size_t)sw + (size_t)(x + k) * 4u) * 4u);
                    for (int c = 0; c < 3; c++) m[c][k] = vfmaq_f32(m[c][k], p.val[c], p.val[3]);
                    a[j] = p.val[3];
                }
                m[3][k] = c4_fijo(c4_fijo(a[0] + a[1]) + c4_fijo(a[2] + a[3]));
            }
            float32x4_t t[4];
            for (int c = 0; c < 4; c++) t[c] = vpaddq_f32(vpaddq_f32(m[c][0], m[c][1]), vpaddq_f32(m[c][2], m[c][3]));
            const uint32x4_t hay = vcgtq_f32(t[3], vdupq_n_f32(1e-7f));
            if (!C4_ALGUNO(hay)) continue;
            const float32x4_t inv = C4_FIJO(1.0f / vbslq_f32(hay, t[3], uno));
            const float32x4_t col[3] = {comp4_01(t[0] * inv), comp4_01(t[1] * inv), comp4_01(t[2] * inv)};
            float32x4_t sa = C4_FIJO(vminq_f32(vbslq_f32(hay, t[3], vdupq_n_f32(0.0f)) * norma, uno) * alpha);
            if (smask_lum) sa = sa * comp4_01(comp4_leer(smask_lum + fila + (size_t)x, n));
            comp4_px_n(&dst->rgba[(fila + (size_t)x) * 4u], n, col, sa, bm);
        }
        return;
    }
#endif
    for (; x < x1; x++) {
        float c[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        for (int j = 0; j < s; j++) {
            const float *p = src + ((size_t)j * (size_t)sw + (size_t)x * (size_t)s) * 4u;
            for (int i = 0; i < s; i++, p += 4) {
                c[0] = BP_SUMAF(c[0], p[0], p[3]);
                c[1] = BP_SUMAF(c[1], p[1], p[3]);
                c[2] = BP_SUMAF(c[2], p[2], p[3]);
                c[3] += p[3];
                BP_FIJARF(c[3]); /* en este orden, vectorice o no el compilador */
            }
        }
        if (c[3] <= 1e-7f) continue;
        const float inv = BP_FIJOF(1.0f / c[3]);
        float sa = BP_FIJOF(c[3] * norma) * alpha;
        if (smask_lum) sa *= bp_clampf(smask_lum[fila + (size_t)x], 0.0f, 1.0f);
        bp_composite_pixel(dst, (int)(fila + (size_t)x), bp_clampf(c[0] * inv, 0.0f, 1.0f),
                           bp_clampf(c[1] * inv, 0.0f, 1.0f), bp_clampf(c[2] * inv, 0.0f, 1.0f), sa, bm);
    }
}
BP_X86_VERSION(void, componer_media, (bp_surface *dst, const float *src, int sw, int s, int dx0, int y, int x0, int x1,
                                      const float *smask_lum, float alpha, bp_blend_mode bm),
               (dst, src, sw, s, dx0, y, x0, x1, smask_lum, alpha, bm))

void bp_componer_media(bp_surface *dst, const float *src, int sw, int s, int dx0, int y, int x0, int x1,
                       const float *smask_lum, float alpha, bp_blend_mode bm) {
    BP_X86_FN(componer_media)(dst, src, sw, s, dx0, y, x0, x1, smask_lum, alpha, bm);
}

void bp_fijo_comp_surf_filas(bp_surface *dst, const bp_surface *src, const float *smask_lum,
                             float group_alpha, bp_blend_mode bm, int r0, int r1) {
    if (!dst || !src || !dst->rgba || (!src->rgba && !src->rgba8_direct) || group_alpha <= 1e-7f) return;
    int w = dst->w < src->w ? dst->w : src->w;
    int h = dst->h < src->h ? dst->h : src->h;
    if (w <= 0 || h <= 0) return;
    int y0 = r0 > 0 ? r0 : 0;
    int y1 = r1 < h ? r1 : h;
    if (y0 >= y1) return;
    comp_surf_task t = {dst, src, smask_lum, group_alpha, bm, 0, 0, w, y0, y1, NULL};
    BP_X86_FN(comp_surf_worker)(&t);
}
#endif

/* ============================================================================
 * 3. Analytical AA Fill Rasterizer & Clip
 * ============================================================================ */

/* Standard Scanline Edge Structure (compact 16B pixel-space float; dir packed in sign of ymax_s) */
typedef struct bp_edge {
    float ymin;
    float ymax_s; /* > 0 => dir=+1, < 0 => dir=-1; |ymax_s| == ymax > 0 */
    float x0;
    float dx_dy;
} bp_edge;

static inline float bp_edge_ymax(const bp_edge *e) {
    return fabsf(e->ymax_s);
}

static inline int8_t bp_edge_dir(const bp_edge *e) {
    return (e->ymax_s >= 0.0f) ? 1 : -1;
}

typedef struct bp_act_x {
    float x;
    int dir; /* lo que suma a la vuelta: 1 o -1, o las veces que va (scanline_fill_task.veces) */
    int e; /* índice de la arista: desempata cortes en la misma x */
} bp_act_x;

/* Lista de aristas en orden estable por fila (floor de ymin): el barrido solo necesita eso, porque añade
 * de golpe las que empiezan en cada fila entera, y dentro de la fila quedan en el orden del trayecto (el
 * índice de cada arista desempata los cortes de igual x). Recuento por filas, O(n + filas); si ya venían
 * en orden se devuelve la misma lista. NULL sin memoria (la lista recibida sigue siendo del llamador). */
static bp_edge *ordenar_aristas(bp_edge *a, int n) {
    int f0 = (int)floorf(a[0].ymin), f1 = f0, fa = f0;
    bool ordenada = true;
    for (int i = 1; i < n; i++) {
        int f = (int)floorf(a[i].ymin);
        if (f < fa) ordenada = false;
        fa = f;
        if (f < f0) f0 = f;
        if (f > f1) f1 = f;
    }
    if (ordenada) return a;
    int *inicio = (int *)calloc((size_t)(f1 - f0) + 2, sizeof(int));
    bp_edge *b = (bp_edge *)malloc((size_t)n * sizeof(bp_edge));
    if (!inicio || !b) {
        free(inicio);
        free(b);
        return NULL;
    }
    for (int i = 0; i < n; i++) inicio[(int)floorf(a[i].ymin) - f0 + 1]++;
    for (int f = 1; f <= f1 - f0; f++) inicio[f] += inicio[f - 1];
    for (int i = 0; i < n; i++) b[inicio[(int)floorf(a[i].ymin) - f0]++] = a[i];
    free(inicio);
    free(a);
    return b;
}

/* Los cortes de una subfila se ordenan por (x, arista): un orden total, así que el resultado no depende
 * del orden de entrada ni del algoritmo (con aristas en orden de índice es el de la inserción estable). */
static int cmp_act_x_qsort(const void *a, const void *b) {
    const bp_act_x *pa = (const bp_act_x *)a;
    const bp_act_x *pb = (const bp_act_x *)b;
    if (pa->x < pb->x) return -1;
    if (pa->x > pb->x) return 1;
    return (pa->e > pb->e) - (pa->e < pb->e);
}

static inline bool act_x_antes(const bp_act_x *a, const bp_act_x *b) {
    return a->x < b->x || (a->x == b->x && a->e < b->e);
}

/* Inserción con un presupuesto de movimientos; false si se acaba (la lista queda permutada, sin perder nada). */
static inline bool insercion_act_x(bp_act_x *arr, int n, int64_t presu) {
    for (int i = 1; i < n; i++) {
        bp_act_x key = arr[i];
        int j = i - 1;
        while (j >= 0 && act_x_antes(&key, &arr[j])) {
            arr[j + 1] = arr[j];
            j--;
            if (--presu < 0) {
                arr[j + 1] = key;
                return false;
            }
        }
        arr[j + 1] = key;
    }
    return true;
}

/* Por cubos: n cubos sobre [xmin, xmax] con clave (x - xmin) * n / (xmax - xmin), que no baja al subir x (resta y
 * producto redondeados son monótonos), una pasada de recuento a aux y la inserción, que solo mueve cortes dentro de
 * su cubo. Si los cortes se amontonan en pocos cubos y la inserción se pasa del presupuesto, qsort. aux: n cortes;
 * cub: n + 1 enteros. */
static void sort_act_x_cubos(bp_act_x *arr, int n, bp_act_x *aux, int *cub) {
    double x0 = arr[0].x, x1 = arr[0].x;
    for (int i = 1; i < n; i++) {
        double x = arr[i].x;
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
    }
    if (x1 > x0) {
        double esc = (double)n / (x1 - x0);
        memset(cub, 0, (size_t)(n + 1) * sizeof(int));
        for (int i = 0; i < n; i++) {
            int k = (int)(((double)arr[i].x - x0) * esc);
            cub[(k < n ? k : n - 1) + 1]++;
        }
        for (int k = 1; k < n; k++) cub[k] += cub[k - 1];
        for (int i = 0; i < n; i++) {
            int k = (int)(((double)arr[i].x - x0) * esc);
            aux[cub[k < n ? k : n - 1]++] = arr[i];
        }
        memcpy(arr, aux, (size_t)n * sizeof(bp_act_x));
    }
    if (!insercion_act_x(arr, n, 8 * (int64_t)n + 64)) qsort(arr, (size_t)n, sizeof(bp_act_x), cmp_act_x_qsort);
}

/* Inserción, lineal si la lista ya viene casi ordenada (la de la subfila anterior); si hay que mover más que unas
 * pocas veces n, por cubos si hay aux y cub (como sort_act_x_cubos) o qsort. Con aux y cub, si más de 1 de cada 32
 * vecinos está al revés, directamente por cubos. Todas dan el mismo orden total. */
static inline void sort_act_x_aux(bp_act_x *arr, int n, bp_act_x *aux, int *cub) {
    if (aux && cub && n >= 1024) {
        int rev = 0;
        for (int i = 1; i < n; i++) rev += act_x_antes(&arr[i], &arr[i - 1]);
        if (rev > (n >> 5)) {
            sort_act_x_cubos(arr, n, aux, cub);
            return;
        }
    }
    if (insercion_act_x(arr, n, 8 * (int64_t)n + 64)) return;
    if (aux && cub) {
        sort_act_x_cubos(arr, n, aux, cub);
    } else {
        qsort(arr, (size_t)n, sizeof(bp_act_x), cmp_act_x_qsort);
    }
}

static inline void sort_act_x(bp_act_x *arr, int n) { sort_act_x_aux(arr, n, NULL, NULL); }

/* La primera subfila en y o por debajo: la s está en y = (s + 0,5) / 4, y una arista corta las que caen en
 * [ymin, ymax). */
static inline double arista_subfila(float y) { return ceil(4.0 * (double)y - 0.5); }

/* Aristas de path en las filas [clip_y0, clip_y1): por filas (ordenar_aristas) y sin las que no cortan ninguna subfila,
 * que no cuentan en el barrido, con ARISTAS_FILAS; esas mismas en el orden del trayecto, con ARISTAS_LETRAS, o todas, con
 * ARISTAS_TRAYECTO. Cada arista se recorta a la
 * superficie (surf_w x surf_h) y no a esas filas: así es la misma, bit a bit, con cualquier reparto en bandas, y también
 * lo son sus cortes. */
enum { ARISTAS_TRAYECTO, ARISTAS_FILAS, ARISTAS_LETRAS };

/* Las aristas de ARISTAS_LETRAS de una figura que cae entera dentro de la superficie, con las cuentas de build_clipped_edges_band, que
 * entonces no recorta nada. Sin saltos por vértice: cuál de los dos va arriba y si la arista corta alguna subfila no se pueden predecir.
 * Deja en y las alturas que tocan los vértices. -1 si alguno cae fuera. edges puede ser el sitio de los puntos, si queda delante de cada
 * uno al menos una arista libre: nunca hay más aristas que vértices leídos. */
enum { ARISTAS_BLOQUE = 64 };
typedef double __attribute__((may_alias)) aristas_num; /* de un double: GCC no lo aplica a un struct ya definido */
typedef double aristas_d2 __attribute__((vector_size(16)));
typedef int64_t aristas_i2 __attribute__((vector_size(16)));
/* El vértice (x, y) en la página, con el orden de las sumas fijado: con -ffast-math, GCC elige uno u otro según la CPU de destino, y las
 * aristas de aristas_dentro y las de build_clipped_edges_band tienen que ser las mismas, bit a bit. */
static inline __attribute__((always_inline)) aristas_d2 aristas_vertice(aristas_d2 ab, aristas_d2 cd, aristas_d2 ef, double x, double y) {
    const bool al_reves = BP_SUMA4_ORDEN == 3; /* GCC en arm64 funde a * x sobre c * y */
    aristas_d2 p = al_reves ? cd * y : ab * x;
    BP_FIJAR_D2(p);
    p = p + (al_reves ? ab * x : cd * y);
    BP_FIJAR_D2(p);
    p = p + ef;
    BP_FIJAR_D2(p);
    return p;
}
static int aristas_dentro(const bp_path *path, bp_mat ctm, double dw, double dh, bp_edge *edges, double y[2]) {
    const aristas_d2 ab = {ctm.a, ctm.b}, cd = {ctm.c, ctm.d}, ef = {ctm.e, ctm.f}, menos = {0.0, -1e-300}, mas = {dw, dh};
    int ne = 0;
    double y0 = dh, y1 = 0.0;
    for (int si = 0; si < path->sub_len; si++) {
        const bp_subpath *sub = &path->subs[si];
        const int cnt = BP_SUB_COUNT(sub);
        if (cnt < 2) continue;
        const aristas_num *pts = (const aristas_num *)(path->pts + sub->start); /* x, y */
        aristas_d2 p[ARISTAS_BLOQUE + 1], primero = ef;
        double fila[ARISTAS_BLOQUE + 1];
        float pend[ARISTAS_BLOQUE];
        for (int hechas = 0; hechas < cnt; hechas += ARISTAS_BLOQUE) {
            const int n = cnt - hechas < ARISTAS_BLOQUE ? cnt - hechas : ARISTAS_BLOQUE;
            const bool cierra = hechas + n == cnt;
            const int np = n + !cierra;
            aristas_i2 dentro = {-1, -1};
            for (int i = 0; i < np; i++) {
                p[i] = aristas_vertice(ab, cd, ef, pts[2 * (hechas + i)], pts[2 * (hechas + i) + 1]);
                dentro &= (p[i] > menos) & (p[i] < mas);
            }
            if (!(dentro[0] & dentro[1])) return -1;
            if (hechas == 0) primero = p[0];
            if (cierra) p[n] = primero;
            for (int i = 0; i <= n; i++) {
                const double py = p[i][1];
                fila[i] = arista_subfila((float)py);
                y0 = py < y0 ? py : y0;
                y1 = py > y1 ? py : y1;
            }
            for (int i = 0; i < n; i++) pend[i] = (float)((p[i + 1][0] - p[i][0]) / (p[i + 1][1] - p[i][1]));
            for (int i = 0; i < n; i++) {
                const int sube = p[i][1] >= p[i + 1][1]; /* el de arriba es el i + sube */
                const float abajo = (float)p[i + !sube][1];
                edges[ne] = (bp_edge){(float)p[i + sube][1], sube ? -abajo : abajo, (float)p[i + sube][0], pend[i]};
                ne += (fila[i] != fila[i + 1]) & (fabs(p[i][1] - p[i + 1][1]) >= 1e-12);
            }
        }
    }
    y[0] = y0;
    y[1] = y1;
    return ne;
}

static bp_edge *build_clipped_edges_band(const bp_path *path, bp_mat ctm,
                                         int surf_w, int surf_h, int clip_y0, int clip_y1,
                                         int *out_len, int *out_y0, int *out_y1,
                                         int **out_left_w, int orden) {
    if (out_left_w) *out_left_w = NULL;
    int max_edges = path->pt_len + path->sub_len;
    if (max_edges <= 0 || clip_y0 >= clip_y1 || surf_w <= 0) {
        *out_len = 0;
        *out_y0 = 0;
        *out_y1 = 0;
        return NULL;
    }
    int edge_cap = max_edges;
    if (orden == ARISTAS_LETRAS && clip_y0 == 0 && clip_y1 == surf_h) {
        bp_edge *const todas = (bp_edge *)malloc(((size_t)max_edges + 1) * sizeof(bp_edge));
        double y[2];
        const int n = todas ? aristas_dentro(path, ctm, (double)surf_w, (double)surf_h, todas, y) : -1;
        if (n > 0) {
            *out_len = n;
            *out_y0 = (int)floor(y[0]);
            *out_y1 = (int)ceil(y[1]);
            return todas;
        }
        free(todas);
        if (n == 0) {
            *out_len = *out_y0 = *out_y1 = 0;
            return NULL;
        }
    }
    if (clip_y0 > 0 || (clip_y1 - clip_y0) < 512) {
        int est = max_edges / 4 + 4096;
        if (est < edge_cap) edge_cap = est;
    }
    bp_edge *edges = (bp_edge *)malloc((size_t)edge_cap * sizeof(bp_edge));
    if (!edges) {
        *out_len = 0;
        return NULL;
    }

    int n_sub = (clip_y1 - clip_y0) * 4;
    int *left_diff = NULL;
    bool has_left_edge = false;

    int ne = 0;
    double cy0 = (double)clip_y0;
    double cy1 = (double)clip_y1;
    double dw = (double)surf_w, dh = (double)surf_h;
    const aristas_d2 ab = {ctm.a, ctm.b}, cd = {ctm.c, ctm.d}, ef = {ctm.e, ctm.f};
    double global_ymin = cy1, global_ymax = cy0;

    for (int si = 0; si < path->sub_len; si++) {
        const bp_subpath *sub = &path->subs[si];
        int cnt = BP_SUB_COUNT(sub);
        if (cnt < 2) continue;

        bp_pt sp0 = path->pts[sub->start];
        const aristas_d2 primero = aristas_vertice(ab, cd, ef, sp0.x, sp0.y);
        const double first_x = primero[0], first_y = primero[1];
        double p0x = first_x, p0y = first_y, s0y = arista_subfila((float)first_y);

        for (int i = 0; i < cnt; i++) {
            double p1x, p1y;
            if (i + 1 == cnt) {
                p1x = first_x;
                p1y = first_y;
            } else {
                bp_pt sp1 = path->pts[sub->start + i + 1];
                const aristas_d2 p1 = aristas_vertice(ab, cd, ef, sp1.x, sp1.y);
                p1x = p1[0];
                p1y = p1[1];
            }
            const double s1y = arista_subfila((float)p1y);
            /* Con x <= 0 o y < 0 puede ir a left_diff: esas siguen. */
            const bool sin_cortes = orden != ARISTAS_TRAYECTO && s0y == s1y && p0x > 0.0 && p1x > 0.0 && p0y >= 0.0 && p1y >= 0.0;
            if (!sin_cortes && fabs(p0y - p1y) >= 1e-12) {
                double ymin, ymax, x0, x1;
                int8_t dir;
                if (p0y < p1y) {
                    ymin = p0y; ymax = p1y; x0 = p0x; x1 = p1x; dir = 1;
                } else {
                    ymin = p1y; ymax = p0y; x0 = p1x; x1 = p0x; dir = -1;
                }

                if (ymax > cy0 && ymin < cy1) {
                    double dx_dy = (x1 - x0) / (ymax - ymin);
                    if (ymin < 0.0) {
                        x0 += (0.0 - ymin) * dx_dy;
                        ymin = 0.0;
                    }
                    double x_end = x1;
                    if (ymax > dh) {
                        x_end = x0 + (dh - ymin) * dx_dy;
                        ymax = dh;
                    }
                    if (ymin < ymax) {
                        /* Horizontal culling:
                         * 1. Strictly right of [0, w]: zero contribution to winding in [0, w) -> drop!
                         * 2. Strictly left of 0: folds into O(1) sub-scanline prefix-sum array! */
                        if (x0 >= dw && x_end >= dw) {
                            /* drop */
                        } else if (x0 <= 0.0 && x_end <= 0.0) {
                            /* con el redondeo de las demás: en un rectángulo, los dos lados han de cortar las mismas */
                            int s0 = (int)arista_subfila((float)ymin) - 4 * clip_y0;
                            int s1 = (int)arista_subfila((float)ymax) - 4 * clip_y0;
                            if (s0 < 0) s0 = 0;
                            if (s1 > n_sub) s1 = n_sub;
                            if (s0 < s1) {
                                if (!left_diff) {
                                    left_diff = (int *)calloc((size_t)(n_sub + 1), sizeof(int));
                                }
                                if (left_diff) {
                                    left_diff[s0] += (int)dir;
                                    left_diff[s1] -= (int)dir;
                                    has_left_edge = true;
                                }
                            }
                        } else {
                            if (ne == edge_cap) {
                                int ncap = edge_cap + (edge_cap >> 1) + 4096;
                                if (ncap > max_edges) ncap = max_edges;
                                bp_edge *nb = (bp_edge *)realloc(edges, (size_t)ncap * sizeof(bp_edge));
                                if (!nb) {
                                    free(edges);
                                    free(left_diff);
                                    *out_len = 0;
                                    return NULL;
                                }
                                edges = nb;
                                edge_cap = ncap;
                            }
                            float ym_s = (dir > 0) ? (float)ymax : -(float)ymax;
                            edges[ne++] = (bp_edge){(float)ymin, ym_s, (float)x0, (float)dx_dy};
                            if (ymin < global_ymin) global_ymin = ymin;
                            if (ymax > global_ymax) global_ymax = ymax;
                        }
                    }
                }
            }
            p0x = p1x;
            p0y = p1y;
            s0y = s1y;
        }
    }

    bool any_left_nonzero = false;
    if (has_left_edge && left_diff) {
        int acc = 0;
        int first_nz = n_sub, last_nz = -1;
        for (int s = 0; s < n_sub; s++) {
            acc += left_diff[s];
            left_diff[s] = acc;
            if (acc != 0) {
                if (s < first_nz) first_nz = s;
                last_nz = s;
            }
        }
        if (last_nz >= first_nz) {
            any_left_nonzero = true;
            double ly0 = cy0 + (double)(first_nz >> 2);
            double ly1 = cy0 + (double)((last_nz >> 2) + 1);
            if (ly0 < global_ymin) global_ymin = ly0;
            if (ly1 > global_ymax) global_ymax = ly1;
        } else {
            free(left_diff);
            left_diff = NULL;
        }
    } else {
        free(left_diff);
        left_diff = NULL;
    }

    if (ne == 0 && !any_left_nonzero) {
        free(edges);
        free(left_diff);
        *out_len = 0;
        *out_y0 = 0;
        *out_y1 = 0;
        return NULL;
    }

    if (ne > 1) {
        bp_edge *o = orden == ARISTAS_FILAS ? ordenar_aristas(edges, ne) : edges;
        if (!o) {
            free(edges);
            free(left_diff);
            *out_len = 0;
            return NULL;
        }
        edges = o;
    } else if (ne == 0) {
        free(edges);
        edges = NULL;
    }
    int y0 = (int)floor(global_ymin);
    int y1 = (int)ceil(global_ymax);
    if (y0 < clip_y0) y0 = clip_y0;
    if (y1 > clip_y1) y1 = clip_y1;
    *out_len = ne;
    *out_y0 = y0;
    *out_y1 = y1;
    if (out_left_w) *out_left_w = left_diff;
    else free(left_diff);
    return edges;
}

static bp_edge *build_clipped_edges(const bp_path *path, bp_mat ctm, int w, int h,
                                    int *out_len, int *out_y0, int *out_y1,
                                    int **out_left_w) {
    return build_clipped_edges_band(path, ctm, w, h, 0, h, out_len, out_y0, out_y1, out_left_w, ARISTAS_FILAS);
}

struct relleno_directo;
typedef struct scanline_fill_task {
    const bp_edge *edges;
    int num_edges;
    const int *left_w;
    int left_y0; /* la primera fila de left_w; con cobertura, también la de clip_mask_out */
    bool even_odd;
    int band_y0, band_y1;
    int w;
    /* Either surf != NULL (fill mode) or clip_mask_out != NULL (clip mode) */
    bp_surface *surf;
    const uint8_t *clip_mask;
    uint8_t *clip_mask_out;
    float r, g, b, a;
    bp_blend_mode bm;
    bool trayecto;  /* las aristas, sin ordenar: en el orden del trayecto (kripta_relleno_letras.inc) */
    bool cobertura; /* clip_mask_out recibe la cobertura en vez de quedarse con los píxeles cubiertos a medias o más */
    const struct relleno_directo *directo; /* con trayecto: a la salida de 8 bits (kripta_relleno_directo.inc), o NULL */
    const int *veces; /* cuántas veces va cada arista, con su sentido (kripta_recorte_juntas.inc); NULL: una, con el que tiene */
    int base_x;       /* con cobertura: la x de la primera de las w columnas de clip_mask_out; si no, 0 */
} scanline_fill_task;

/* Listas del barrido en un solo bloque de capacidad *cap (0 la primera vez): xs (cortes de una subfila), aux y cub
 * (sort_act_x_cubos), act (aristas activas) y otras. Lo hace con el doble de capacidad conservando las act_len
 * primeras de act; false si no hay memoria (el bloque anterior sigue valiendo). */
static bool crecer_act(bp_act_x **xs, bp_act_x **aux, int **cub, int **act, int **otras, int *cap, int act_len) {
    int nc = *cap ? *cap * 2 : 256;
    if (nc > (1 << 26)) return false;
    bp_act_x *b = (bp_act_x *)malloc((size_t)nc * (2 * sizeof(bp_act_x) + 3 * sizeof(int)) + sizeof(int));
    if (!b) return false;
    int *a = (int *)(b + 2 * nc);
    if (act_len > 0) memcpy(a, *act, (size_t)act_len * sizeof(int));
    free(*xs);
    *xs = b;
    *aux = b + nc;
    *act = a;
    *otras = a + nc;
    *cub = a + 2 * nc;
    *cap = nc;
    return true;
}

/* Cobertura de una subfila: sus cortes xs, ya en orden (x, arista), con la vuelta winding a la izquierda de x = 0.
 * Suma a row_cov la parte cubierta de cada píxel de [lo, hi) y amplía [*min_tx, *max_tx] con los tocados. */
static inline void barrido_subfila(const bp_act_x *xs, int n_xs, int winding, bool even_odd, int w, int lo, int hi,
                                   float *row_cov, int *min_tx_io, int *max_tx_io) {
    int min_tx = *min_tx_io, max_tx = *max_tx_io;
    bool inside = even_odd ? ((winding & 1) != 0) : (winding != 0);
    if (n_xs == 0) {
        if (inside) {
            min_tx = 0;
            max_tx = w - 1;
            for (int px = lo; px < hi; px++) row_cov[px] += 1.0f;
        }
        *min_tx_io = min_tx;
        *max_tx_io = max_tx;
        return;
    }
    double span_x0 = 0.0;

    for (int i = 0; i <= n_xs; i++) {
        if (i == n_xs) {
            if (!inside) break;
            double sx0 = span_x0 < 0.0 ? 0.0 : span_x0;
            double sx1 = (double)w;
            if (sx1 > sx0) {
                int ix0 = (int)floor(sx0);
                if (ix0 < min_tx) min_tx = ix0;
                max_tx = w - 1;
                if (ix0 >= lo && ix0 < hi) {
                    row_cov[ix0] += (float)((double)(ix0 + 1) - sx0);
                }
                for (int px = ix0 + 1 > lo ? ix0 + 1 : lo; px < hi; px++) {
                    row_cov[px] += 1.0f;
                }
            }
            break;
        }
        winding += xs[i].dir;
        bool now_inside = even_odd ? ((winding & 1) != 0) : (winding != 0);
        if (!inside && now_inside) {
            span_x0 = xs[i].x;
            inside = true;
        } else if (inside && !now_inside) {
            double sx0 = span_x0 < 0.0 ? 0.0 : span_x0;
            double sx1 = xs[i].x > (double)w ? (double)w : xs[i].x;
            if (sx1 > sx0) {
                int ix0 = (int)floor(sx0);
                int ix1 = (int)floor(sx1);
                if (ix0 < min_tx) min_tx = ix0;
                int clamp_x1 = ix1 < w ? ix1 : (w - 1);
                if (clamp_x1 > max_tx) max_tx = clamp_x1;

                if (ix0 == ix1) {
                    if (ix0 >= lo && ix0 < hi) {
                        row_cov[ix0] += (float)(sx1 - sx0);
                    }
                } else {
                    if (ix0 >= lo && ix0 < hi) {
                        row_cov[ix0] += (float)((double)(ix0 + 1) - sx0);
                    }
                    int end_full = ix1 < hi ? ix1 : hi;
                    for (int px = ix0 + 1 > lo ? ix0 + 1 : lo; px < end_full; px++) {
                        row_cov[px] += 1.0f;
                    }
                    if (ix1 >= lo && ix1 < hi) {
                        row_cov[ix1] += (float)(sx1 - (double)ix1);
                    }
                }
            }
            inside = false;
        }
    }
    *min_tx_io = min_tx;
    *max_tx_io = max_tx;
}

/* Los tramos cubiertos de una subfila, con lo mismo que barrido_subfila, en tr; -1 si son más de COB_TRAMOS. */
enum { COB_TRAMOS = 4 };
static int cobertura_tramos(const bp_act_x *xs, int n_xs, int winding, bool even_odd, int w, double tr[COB_TRAMOS][2]) {
    bool dentro = even_odd ? (winding & 1) != 0 : winding != 0;
    double x0 = 0.0;
    int n = 0;
    for (int i = 0; i <= n_xs; i++) {
        if (i < n_xs) winding += xs[i].dir;
        const bool ahora = i < n_xs && (even_odd ? (winding & 1) != 0 : winding != 0);
        const double x = i < n_xs ? xs[i].x : (double)w;
        if (dentro && !ahora && x > x0) {
            if (n == COB_TRAMOS) return -1;
            tr[n][0] = x0;
            tr[n++][1] = x;
        } else if (!dentro) {
            x0 = x;
        }
        dentro = ahora;
    }
    return n;
}

/* Suma a row_cov lo que cubre [x0, x1) en una subfila, sin contar los píxeles [a, b), que cubre enteros. */
static void cobertura_sumar(double x0, double x1, int w, int a, int b, float *row_cov, int *min_tx, int *max_tx) {
    const int i0 = (int)floor(x0), i1 = (int)floor(x1);
    if (i0 < *min_tx) *min_tx = i0;
    if ((i1 < w ? i1 : w - 1) > *max_tx) *max_tx = i1 < w ? i1 : w - 1;
    if (i0 == i1) {
        row_cov[i0] += (float)(x1 - x0);
        return;
    }
    row_cov[i0] += (float)((double)(i0 + 1) - x0);
    for (int px = i0 + 1; px < i1 && px < a; px++) row_cov[px] += 1.0f;
    for (int px = b > i0 ? b : i0 + 1; px < i1; px++) row_cov[px] += 1.0f;
    if (i1 < w) row_cov[i1] += (float)(x1 - (double)i1);
}

/* Subfilas que K0 muestrea por fila y su altura en ella: el paso es 1 / BP_K0_SUBFILAS px. */
#define BP_K0_SUBFILAS 4

/* Con los mismos tramos en las subfilas de una fila, lo de dentro de cada uno, [a, b), está cubierto entero, y no hace falta contarlo: a = b = w
 * si no hay nada así. Suma a row_cov lo demás, en el orden de barrido_subfila. */
static void cobertura_fila(double tr[BP_K0_SUBFILAS][COB_TRAMOS][2], const int n_tr[BP_K0_SUBFILAS], int w, int a[COB_TRAMOS], int b[COB_TRAMOS],
                           float *row_cov, int *min_tx, int *max_tx) {
    const bool iguales = n_tr[0] >= 0 && n_tr[1] == n_tr[0] && n_tr[2] == n_tr[0] && n_tr[3] == n_tr[0];
    for (int i = 0; i < COB_TRAMOS; i++) {
        a[i] = b[i] = w;
        if (!iguales || i >= n_tr[0]) continue;
        const double x0 = fmax(fmax(tr[0][i][0], tr[1][i][0]), fmax(tr[2][i][0], tr[3][i][0]));
        const double x1 = fmin(fmin(tr[0][i][1], tr[1][i][1]), fmin(tr[2][i][1], tr[3][i][1]));
        if ((int)floor(x0) + 1 >= (int)floor(x1)) continue;
        a[i] = (int)floor(x0) + 1;
        b[i] = (int)floor(x1);
    }
    for (int k = 0; k < BP_K0_SUBFILAS; k++) {
        for (int i = 0; i < n_tr[k]; i++) cobertura_sumar(tr[k][i][0], tr[k][i][1], w, a[i], b[i], row_cov, min_tx, max_tx);
    }
}
static const double k0_sub[BP_K0_SUBFILAS] = {0.125, 0.375, 0.625, 0.875};

#include "dibujo/kripta_relleno_directo.inc"
#include "dibujo/kripta_relleno_letras.inc"
#include "dibujo/kripta_relleno_turnos.inc"
/* El orden en que un relleno pide sus aristas. */
static inline int orden_relleno(const bp_path *path) {
    return path->pt_len + path->sub_len <= LETRAS_ARISTAS ? ARISTAS_LETRAS : ARISTAS_FILAS;
}

static void *scanline_fill_worker(void *arg) {
    scanline_fill_task *t = (scanline_fill_task *)arg;
    if (t->trayecto) {
        scanline_fill_task u = *t;
        u.band_y0 = alt_barrer(t);
        if (u.band_y0 >= t->band_y1) return NULL;
        if (t->directo) { /* lo que falta, en la superficie */
            const int y0 = u.band_y0;
            directo_fondo(t, y0, t->band_y1);
            u.directo = NULL;
            scanline_fill_worker(&u);
            directo_salida(t, y0, t->band_y1);
            return NULL;
        }
        u.band_y0 = letras_barrer(&u);
        if (u.band_y0 >= t->band_y1) return NULL;
        bp_edge *copia = (bp_edge *)malloc(((size_t)t->num_edges + 1) * sizeof(*copia));
        if (!copia) return NULL;
        u.num_edges = 0;
        for (int i = 0; i < t->num_edges; i++) { /* las que llegan a las filas que quedan */
            if (bp_edge_ymax(&t->edges[i]) > (float)u.band_y0 && t->edges[i].ymin < (float)t->band_y1) copia[u.num_edges++] = t->edges[i];
        }
        bp_edge *filas = u.num_edges > 1 ? ordenar_aristas(copia, u.num_edges) : copia;
        u.edges = filas;
        u.trayecto = false;
        if (filas) scanline_fill_worker(&u);
        free(filas ? filas : copia);
        return NULL;
    }
    int w = t->w;
    const bp_edge *edges = t->edges;
    int ne = t->num_edges;
    const int *left_w = t->left_w;
    int left_y0 = t->left_y0;
    const double izq = (double)t->base_x, der = izq + (double)w;
    const int *const veces = t->veces;

    float *row_cov = (float *)calloc((size_t)w, sizeof(float));
    if (!row_cov) return NULL;

    /* act: aristas activas, en el orden x de la última subfila (así la ordenación de la siguiente es casi
     * lineal); otras: las activas sin corte en la subfila, que van detrás. */
    int act_cap = 0;
    int *act = NULL, *otras = NULL, *cub = NULL;
    bp_act_x *xs = NULL, *aux = NULL;
    bool ok = crecer_act(&xs, &aux, &cub, &act, &otras, &act_cap, 0);

    /* Seed active edges that cross band_y0 */
    int act_len = 0;
    int next_e = 0;
    while (ok && next_e < ne && edges[next_e].ymin < (double)t->band_y0) {
        if (bp_edge_ymax(&edges[next_e]) > (double)t->band_y0) {
            if (act_len == act_cap) ok = crecer_act(&xs, &aux, &cub, &act, &otras, &act_cap, act_len);
            if (ok) act[act_len++] = next_e;
        }
        next_e++;
    }
    if (!ok) {
        free(row_cov);
        free(xs);
        return NULL;
    }

    for (int y = t->band_y0; y < t->band_y1; y++) {
        /* Add edges starting in [y, y+1) */
        while (next_e < ne && edges[next_e].ymin < (double)(y + 1)) {
            if (act_len == act_cap && !crecer_act(&xs, &aux, &cub, &act, &otras, &act_cap, act_len)) break;
            act[act_len++] = next_e;
            next_e++;
        }

        const int *lw_row = left_w ? &left_w[(y - left_y0) * 4] : NULL;
        bool row_has_left = lw_row && (lw_row[0] | lw_row[1] | lw_row[2] | lw_row[3]);

        if (act_len == 0 && !row_has_left) {
            if (t->clip_mask_out) {
                memset(&t->clip_mask_out[(size_t)(y - (t->cobertura ? left_y0 : 0)) * (size_t)w], 0, (size_t)w);
            }
            continue;
        }

        int min_tx = w, max_tx = -1;
        double tr[BP_K0_SUBFILAS][COB_TRAMOS][2]; /* con clip_mask_out: los tramos de cada subfila */
        int n_tr[BP_K0_SUBFILAS], a[COB_TRAMOS], b[COB_TRAMOS];
        bool por_tramos = t->clip_mask_out != NULL;

        for (int sub = 0; sub < BP_K0_SUBFILAS; sub++) {
            double ys = (double)y + k0_sub[sub];
            int winding = lw_row ? lw_row[sub] : 0;
            int n_xs = 0, n_otras = 0;
            for (int i = 0; i < act_len; i++) {
                const bp_edge *e = &edges[act[i]];
                if (e->ymin <= ys && ys < bp_edge_ymax(e)) {
                    double ex = e->x0 + (ys - e->ymin) * e->dx_dy;
                    const int d = veces ? veces[act[i]] : bp_edge_dir(e);
                    if (ex <= izq) {
                        winding += d;
                    } else if (ex < der) {
                        xs[n_xs].x = ex;
                        xs[n_xs].dir = d;
                        xs[n_xs].e = act[i];
                        n_xs++;
                        continue;
                    }
                }
                otras[n_otras++] = act[i];
            }

            if (n_xs > 0) {
                sort_act_x_aux(xs, n_xs, aux, cub);
                for (int i = 0; i < n_xs; i++) act[i] = xs[i].e;
                memcpy(act + n_xs, otras, (size_t)n_otras * sizeof(int));
            }
            for (int i = 0; t->base_x != 0 && i < n_xs; i++) xs[i].x -= izq; /* exacta: sus bits son los de la superficie entera */
            if (por_tramos || t->cobertura) {
                n_tr[sub] = cobertura_tramos(xs, n_xs, winding, t->even_odd, w, tr[sub]);
                if (n_tr[sub] >= 0) continue;
                /* demasiados: en un recorte, las que van delante se suman ya, porque el orden cambia el último bit */
                for (int k = sub; !t->cobertura && k < BP_K0_SUBFILAS; k++) n_tr[k] = 0;
                if (!t->cobertura) cobertura_fila(tr, n_tr, w, a, b, row_cov, &min_tx, &max_tx);
                por_tramos = false;
            }
            barrido_subfila(xs, n_xs, winding, t->even_odd, w, 0, w, row_cov, &min_tx, &max_tx);
        }

        /* Retire edges ending at or before y + 1 */
        int keep = 0;
        for (int i = 0; i < act_len; i++) {
            if (bp_edge_ymax(&edges[act[i]]) > (double)(y + 1)) {
                act[keep++] = act[i];
            }
        }
        act_len = keep;

        size_t row_off = (size_t)y * (size_t)w;
        if (por_tramos && !t->cobertura) cobertura_fila(tr, n_tr, w, a, b, row_cov, &min_tx, &max_tx);
        if (t->clip_mask_out) {
            uint8_t *cm = &t->clip_mask_out[row_off - (t->cobertura ? (size_t)left_y0 * (size_t)w : 0u)];
            if (t->cobertura) {
                cobertura_fila(tr, n_tr, w, a, b, row_cov, &min_tx, &max_tx);
                memset(cm, 0, (size_t)w);
                for (int px = min_tx, i = 0; px <= max_tx; i++) {
                    while (i < COB_TRAMOS && a[i] == w) i++;
                    const int fin = i < COB_TRAMOS ? a[i] : max_tx + 1;
                    for (; px < fin; px++) {
                        const float cov = row_cov[px] * 0.25f;
                        const int c = (int)((cov > 1.0f ? 1.0f : cov) * 255.0f + 0.5f);
                        row_cov[px] = 0.0f;
                        cm[px] = (uint8_t)(cov < 0.5f && c > 127 ? 127 : c);
                    }
                    if (i == COB_TRAMOS) break;
                    memset(cm + px, 255, (size_t)(b[i] - px));
                    px = b[i];
                }
            } else if (max_tx < min_tx) {
                memset(cm, 0, (size_t)w);
            } else {
                if (min_tx > 0) memset(cm, 0, (size_t)min_tx);
                for (int px = min_tx, i = 0; px <= max_tx;) {
                    while (por_tramos && i < COB_TRAMOS && a[i] == w) i++;
                    const int fin = por_tramos && i < COB_TRAMOS ? a[i] : max_tx + 1;
                    for (; px < fin; px++) {
                        float cov = row_cov[px] * 0.25f;
                        row_cov[px] = 0.0f;
                        if (cov < 0.5f) {
                            cm[px] = 0;
                        }
                    }
                    if (fin <= max_tx) px = b[i++]; /* lo de dentro se queda como está */
                }
                if (max_tx + 1 < w) {
                    memset(&cm[max_tx + 1], 0, (size_t)(w - (max_tx + 1)));
                }
            }
        } else if (max_tx >= min_tx && t->bm == BP_BM_NORMAL && !t->surf->premul) {
            /* la misma función que letras_barrer: un relleno puede empezar allí y acabar aquí, y los bits no dependen de dónde */
            BP_X86_FN(letras_componer)(&t->surf->rgba[row_off * 4], row_cov, t->clip_mask ? t->clip_mask + row_off : NULL,
                                       min_tx, max_tx + 1, t->r, t->g, t->b, t->a);
        } else if (max_tx >= min_tx) {
            for (int px = min_tx; px <= max_tx; px++) {
                float cov = row_cov[px] * 0.25f;
                row_cov[px] = 0.0f;
                if (cov <= 1e-6f) continue;
                if (cov > 1.0f) cov = 1.0f;
                size_t idx = row_off + (size_t)px;
                if (t->clip_mask && !t->clip_mask[idx]) continue;
                if (!t->surf->premul) {
                    composite_straight_px(&t->surf->rgba[idx * 4],
                                          t->r, t->g, t->b, t->a * cov, t->bm);
                } else {
                    bp_composite_pixel(t->surf, (int)idx,
                                       t->r, t->g, t->b, t->a * cov, t->bm);
                }
            }
        }
    }

    free(row_cov);
    free(xs);
    return NULL;
}

#if defined(KRIPTA_P6)
/* P6: la tarea de K0 con las filas del trozo k. El trabajador siembra las aristas activas en
 * la fila inicial de su banda y calcula cada x desde la arista (sin acumular entre filas), así
 * que el contenido de cada fila no depende de dónde empieza la banda. */
typedef struct bp_p_scan {
    scanline_fill_task base;
    int y0, bh, m;
} bp_p_scan;

static void bp_p_scan_trozo(void *ctx, int k) {
    const bp_p_scan *c = (const bp_p_scan *)ctx;
    scanline_fill_task t = c->base;
    bp_p_banda(c->y0, c->bh, c->m, k, &t.band_y0, &t.band_y1);
    scanline_fill_worker(&t);
}
#endif

/* K0: la barrida estándar (BP_K0_SUBFILAS subfilas por fila) de unas aristas ya construidas y ordenadas por fila
 * (build_clipped_edges_band), con las filas de t repartidas entre hilos. */
static void k0_barrer(const scanline_fill_task *t, int num_threads) {
    const int ne = t->num_edges, y0 = t->band_y0, bh = t->band_y1 - y0;
    int nt = num_threads > 1 ? num_threads : 1;
    /* Con pocas aristas, un hilo; salvo si cada fila pesa por sus píxeles (relleno con modo de fusión o alfa constante,
     * recorte de una página grande) y hay muchas. Cada fila sale igual con cualquier reparto (ver bp_p_scan). */
    const bool filas_caras = t->clip_mask_out ? (size_t)bh * (size_t)t->w >= 262144u
                                              : (t->bm != BP_BM_NORMAL || t->a < 0.9999f) && bh >= 256;
    if ((ne <= 256 && !filas_caras) || bh < 32) nt = 1;
    if (nt > bh) nt = bh;
    if (nt > 64) nt = 64;

    if (nt == 1) {
        scanline_fill_task sola = *t;
        scanline_fill_worker(&sola);
    } else {
#if defined(KRIPTA_P6)
        /* Un trozo por hilo: cada uno siembra sus aristas activas recorriendo las anteriores. Con bp_p_trozos,
         * m no pasa de nt y el tope de 2 nt no llega a actuar. */
        int m = bp_p_trozos(bh, nt);
        if (ne > 65536 && m > 2 * nt) m = 2 * nt;
        bp_p_scan c = {*t, y0, bh, m};
        bp_p_repartir(bp_p_scan_trozo, &c, c.m, nt);
#else
        pthread_t threads[64];
        bool thread_ok[64] = {0};
        scanline_fill_task tasks[64];
        for (int i = 0; i < nt; i++) {
            tasks[i] = *t;
            tasks[i].band_y0 = y0 + (int)((int64_t)bh * i / nt);
            tasks[i].band_y1 = y0 + (int)((int64_t)bh * (i + 1) / nt);
        }
        for (int i = 1; i < nt; i++) {
            if (bp_pthread_create_small(&threads[i], scanline_fill_worker, &tasks[i]) == 0) {
                thread_ok[i] = true;
            } else {
                scanline_fill_worker(&tasks[i]);
            }
        }
        scanline_fill_worker(&tasks[0]);
        for (int i = 1; i < nt; i++) {
            if (thread_ok[i]) pthread_join(threads[i], NULL);
        }
#endif
    }
}

#ifdef KRIPTA_KR_LS
#include "dibujo/kripta_relleno_rejilla.inc"
#include "dibujo/kripta_recorte_juntas.inc"
#define BP_V4G_REG "+x" /* para BP_V4G_OPACO; en arm64, "+w" */
#else
#define BP_V4G_REG "+m" /* puede no haber registro de coma flotante */
static inline bool bp_path_caro(const bp_path *path, bp_mat m, int h) { return (void)path, (void)m, (void)h, false; }
static inline int ku_lineas(const bp_path *path, bp_mat m, double y0, double y1, double *cupo, int nt) { return (void)path, (void)m, (void)y0, (void)y1, (void)cupo, (void)nt, 0; }
#endif
/* El polígono de como mucho 1,2 x 1,2 píxeles, que se pinta en un píxel: el del centro de su caja, con su área. 0: no lo es;
 * 1: lo es, o está fuera de la superficie, y no pinta nada; 2: pinta el píxel (*px, *py) con *cov. */
int bp_rast_un_pixel(const bp_path *path, bp_mat ctm, int w, int h, int *px, int *py, float *cov) {
    if (path->sub_len != 1 || path->faltan_cajas > 0 || BP_SUB_COUNT(&path->subs[0]) < 3 || BP_SUB_COUNT(&path->subs[0]) > 16) return 0;
    const int n = BP_SUB_COUNT(&path->subs[0]);
    bp_pt dpts[16];
    double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
    for (int i = 0; i < n; i++) {
        bp_pt sp = path->pts[path->subs[0].start + i];
        bp_mat_apply(ctm, sp.x, sp.y, &dpts[i].x, &dpts[i].y);
        if (dpts[i].x < minx) minx = dpts[i].x;
        if (dpts[i].x > maxx) maxx = dpts[i].x;
        if (dpts[i].y < miny) miny = dpts[i].y;
        if (dpts[i].y > maxy) maxy = dpts[i].y;
    }
    if (maxx <= 0.0 || minx >= (double)w || maxy <= 0.0 || miny >= (double)h) return 1;
    if (!(maxx - minx <= 1.2 && maxy - miny <= 1.2)) return 0;
    double area2 = 0.0;
    for (int i = 0; i < n; i++) {
        int j = (i + 1 == n) ? 0 : (i + 1);
        area2 += dpts[i].x * dpts[j].y - dpts[j].x * dpts[i].y;
    }
    const double area = 0.5 * fabs(area2);
    *px = (int)floor(0.5 * (minx + maxx));
    *py = (int)floor(0.5 * (miny + maxy));
    *cov = (float)(area > 1.0 ? 1.0 : area);
    return *px >= 0 && *px < w && *py >= 0 && *py < h && *cov > 1e-6f ? 2 : 1;
}

bool bp_rast_caro(const bp_path *path, bp_mat ctm, int w, int h) { return h <= 65535 && w <= (1 << 26) && bp_path_caro(path, ctm, h); }

int bp_rast_lineas(const bp_path *path, bp_mat ctm, bool even_odd, double y0, double y1, int num_threads) {
    return even_odd ? 0 : ku_lineas(path, ctm, y0, y1, &bp_cupo.densos, num_threads);
}

void bp_rast_fill_path(const bp_path *path, bp_mat ctm, bool even_odd,
                       float r, float g, float b, float a, bp_blend_mode bm,
                       const uint8_t *clip_mask, bp_surface *surf, int num_threads) {
    bp_rast_fill_path_fino(path, ctm, even_odd, r, g, b, a, bm, clip_mask, surf, 0, num_threads);
}

void bp_rast_fill_path_fino(const bp_path *path, bp_mat ctm, bool even_odd,
                            float r, float g, float b, float a, bp_blend_mode bm,
                            const uint8_t *clip_mask, bp_surface *surf, int lineas, int num_threads) {
    (void)lineas;
    if (!path || path->sub_len == 0 || !surf || !surf->rgba ||
        surf->w <= 0 || surf->h <= 0 || a <= 1e-7f) {
        return;
    }

    /* Fast Path 1: single small/sub-pixel polygon */
    int px, py;
    float cov;
    const int uno = bp_rast_un_pixel(path, ctm, surf->w, surf->h, &px, &py, &cov);
    if (uno) {
        const size_t idx = uno > 1 ? (size_t)py * (size_t)surf->w + (size_t)px : 0u;
        if (uno > 1 && (!clip_mask || clip_mask[idx])) bp_composite_pixel(surf, (int)idx, r, g, b, a * cov, bm);
        return;
    }

#ifdef KRIPTA_KR_LS
    /* Los paths caros: KR, la barrida de K0 sin ordenar los cortes. */
    if (kr_rellenar(path, ctm, even_odd, r, g, b, a, bm, clip_mask, surf, lineas, num_threads)) {
        return;
    }
#endif
    /* Standard Path: analytical 4x scanline AA winding rasterizer.
     * For massive paths on low-core/low-RAM systems, extract & scanline-fill in
     * horizontal bands so peak edge memory stays O(N / n_bands) instead of O(N). */
    int n_edge_bands = 1;
    if (path->pt_len >= 200000 && surf->h >= 256 && num_threads <= 2) {
        n_edge_bands = (path->pt_len >= 400000) ? 8 : 4;
    }

    for (int eb = 0; eb < n_edge_bands; eb++) {
        int clip_y0 = (surf->h * eb) / n_edge_bands;
        int clip_y1 = (surf->h * (eb + 1)) / n_edge_bands;
        int ne = 0, y0 = 0, y1 = 0;
        int *left_w = NULL;
        const int orden = orden_relleno(path);
        bp_edge *edges = build_clipped_edges_band(path, ctm, surf->w, surf->h, clip_y0, clip_y1,
                                                  &ne, &y0, &y1, &left_w, orden);
        if ((!edges && !left_w) || y0 >= y1) {
            free(edges);
            free(left_w);
            continue;
        }

        k0_barrer(&(scanline_fill_task){edges, ne, left_w, clip_y0, even_odd, y0, y1, surf->w,
                                        surf, clip_mask, NULL, r, g, b, a, bm, orden == ARISTAS_LETRAS, false, NULL, NULL, 0}, num_threads);
        free(edges);
        free(left_w);
    }
}

#ifdef KRIPTA_A70
/* A70 (Kripta Studios, 2026-12-18, AGPL-3.0-only). Rows [band_y0, band_y1) of the fill
 * that bp_rast_fill_path would paint for the same arguments, under two preconditions
 * that the caller (kripta_pagina_franjas.inc) checks before queueing:
 *   - path->sub_len < 1000 (paths with more subpaths always go through bp_rast_fill_path);
 *   - K0 would use one edge band (num_threads > 2, or the path/surface is small).
 * Fast path 1 is a textual copy of K0's (one pixel, row floor(cy)); it composites only
 * when that row is in the band. The standard path builds the edges with the unchanged
 * build_clipped_edges_band over [0, h), exactly as K0 does with one edge band, and runs
 * the unchanged scanline_fill_worker on the band rows: K0 itself splits those rows
 * among threads, and every row only depends on the active edges at its sub-scanlines. */
void bp_a70_fill_band(const bp_path *path, bp_mat ctm, bool even_odd,
                      float r, float g, float b, float a, bp_blend_mode bm,
                      const uint8_t *clip_mask, bp_surface *surf, int band_y0, int band_y1) {
    if (!path || path->sub_len == 0 || !surf || !surf->rgba ||
        surf->w <= 0 || surf->h <= 0 || a <= 1e-7f) {
        return;
    }
    if (band_y0 < 0) band_y0 = 0;
    if (band_y1 > surf->h) band_y1 = surf->h;
    if (band_y0 >= band_y1) return;

    int px, py;
    float cov;
    const int uno = bp_rast_un_pixel(path, ctm, surf->w, surf->h, &px, &py, &cov);
    if (uno) {
        const size_t idx = uno > 1 ? (size_t)py * (size_t)surf->w + (size_t)px : 0u;
        if (uno > 1 && py >= band_y0 && py < band_y1 && (!clip_mask || clip_mask[idx])) bp_composite_pixel(surf, (int)idx, r, g, b, a * cov, bm);
        return;
    }
    if (path->sub_len >= 1000) return; /* precondition violated: never queued */

    int ne = 0, y0 = 0, y1 = 0;
    int *left_w = NULL;
    const int orden = orden_relleno(path);
    bp_edge *edges = build_clipped_edges_band(path, ctm, surf->w, surf->h, 0, surf->h,
                                              &ne, &y0, &y1, &left_w, orden);
    if ((!edges && !left_w) || y0 >= y1) {
        free(edges);
        free(left_w);
        return;
    }
    int ty0 = y0 > band_y0 ? y0 : band_y0;
    int ty1 = y1 < band_y1 ? y1 : band_y1;
    if (ty0 < ty1) {
        scanline_fill_task t = {
            edges, ne, left_w, 0, even_odd, ty0, ty1, surf->w,
            surf, clip_mask, NULL, r, g, b, a, bm, orden == ARISTAS_LETRAS, false, NULL, NULL, 0
        };
        scanline_fill_worker(&t);
    }
    free(edges);
    free(left_w);
}

/* LD1 (Kripta Studios, 2026-12-20): el relleno de bp_rast_fill_path partido para la lista de dibujo
 * (kripta_lienzo.h). bp_ld_relleno_preparar repite, sin pintar, las decisiones de ruta de bp_rast_fill_path
 * y copia el path; bp_ld_relleno_aristas construye las aristas como la ruta estándar con una banda de
 * aristas (build_clipped_edges_band sobre [0, h)); bp_ld_relleno_filas pinta unas filas con
 * scanline_fill_worker, como cuando K0 reparte esas filas entre hilos. */
struct bp_ld_relleno {
    /* copia de la ruta, hasta construir las aristas: solo esto, que hay páginas con decenas de miles */
    bp_pt *pts;
    bp_subpath *subs;
    int pt_len, sub_len;
    bp_mat ctm;
    int w, h;
    bool even_odd;
    float r, g, b, a;
    bp_blend_mode bm;
    bp_edge *edges;
    int ne, y0, y1;
    int *left_w;
    bool trayecto; /* edges, en el orden del trayecto */
    bool junto;    /* los puntos, los trayectos y luego las aristas, en el mismo bloque que la ficha: la figura cae entera dentro */
};

/* Blanco, opaco o no, y Normal (bp_ld_quitar_blancos). */
bool bp_ld_relleno_blanco(const bp_ld_relleno *f) {
    return f->r == 1.0f && f->g == 1.0f && f->b == 1.0f && f->a >= 0.0f && f->a <= 1.0f && f->bm == BP_BM_NORMAL;
}

bp_ld_relleno *bp_ld_relleno_preparar(const bp_path *path, bp_mat ctm, bool even_odd,
                                      float r, float g, float b, float a, bp_blend_mode bm,
                                      int w, int h, int num_threads, int *x0, int *x1, bool *nada, const bp_pt *extremos) {
    *nada = false;
    if (path->sub_len == 0 || w <= 0 || h <= 0 || a <= 1e-7f) {
        *nada = true;
        return NULL;
    }
    int px, py;
    float cov;
    const int uno = bp_rast_un_pixel(path, ctm, w, h, &px, &py, &cov); /* si pinta, es de bp_ld_meter_relleno */
    if (uno) {
        *nada = uno == 1;
        return NULL;
    }
    if (path->sub_len >= 1000) return NULL;                       /* 1000 subpaths o más: bp_rast_fill_path */
    if (h <= 65535 && w <= (1 << 26) && bp_path_caro(path, ctm, h)) return NULL; /* lo pinta KR */
    if (path->pt_len >= 200000 && h >= 256 && num_threads <= 2) return NULL;  /* bandas de aristas */
    if (path->pt_len > (1 << 20)) return NULL;
    /* columnas a las que puede llegar: la caja de los puntos con lo que redondeen las aristas, y el píxel de detrás de cada corte; y si todos caen dentro, como en aristas_dentro */
    const aristas_d2 ab = {ctm.a, ctm.b}, cd = {ctm.c, ctm.d}, ef = {ctm.e, ctm.f}, menos = {0.0, -1e-300}, mas = {(double)w, (double)h};
    double bx0 = 1e300, bx1 = -1e300;
    aristas_i2 dentro = {-1, -1};
    const bp_pt *pts = extremos ? extremos : path->pts;
    const int n = extremos ? 2 : path->pt_len;
    for (int i = 0; i < n; i++) {
        const aristas_d2 p = aristas_vertice(ab, cd, ef, pts[i].x, pts[i].y);
        dentro &= (p > menos) & (p < mas);
        bx0 = p[0] < bx0 ? p[0] : bx0;
        bx1 = p[0] > bx1 ? p[0] : bx1;
    }
    bool junto = (dentro[0] & dentro[1]) != 0 && orden_relleno(path) == ARISTAS_LETRAS;
    for (int i = 0, fin = 0; i < path->sub_len; i++) { /* seguidos: ninguna arista pisa un punto por leer */
        junto = junto && path->subs[i].start >= fin;
        fin = path->subs[i].start + BP_SUB_COUNT(&path->subs[i]);
    }
    _Static_assert(sizeof(bp_edge) == sizeof(bp_pt), "las aristas van en el sitio de los puntos");
    const size_t ficha = (sizeof(bp_ld_relleno) + 15u) & ~(size_t)15u, sitio = ((size_t)path->pt_len + (size_t)path->sub_len) * sizeof(bp_pt);
    bp_ld_relleno *f = (bp_ld_relleno *)malloc(junto ? ficha + sitio + (size_t)path->sub_len * sizeof(bp_subpath) : sizeof(*f));
    if (!f) return NULL;
    memset(f, 0, sizeof(*f));
    f->junto = junto;
    f->pts = junto ? (bp_pt *)(void *)((char *)f + ficha) + path->sub_len
                   : (bp_pt *)malloc((size_t)(path->pt_len > 0 ? path->pt_len : 1) * sizeof(bp_pt));
    f->subs = junto ? (bp_subpath *)(void *)((char *)f + ficha + sitio) : (bp_subpath *)malloc((size_t)path->sub_len * sizeof(bp_subpath));
    if (!f->pts || !f->subs) {
        bp_ld_relleno_liberar(f);
        return NULL;
    }
    if (path->pt_len > 0) memcpy(f->pts, path->pts, (size_t)path->pt_len * sizeof(bp_pt));
    memcpy(f->subs, path->subs, (size_t)path->sub_len * sizeof(bp_subpath));
    f->pt_len = path->pt_len;
    f->sub_len = path->sub_len;
    f->ctm = ctm;
    f->w = w;
    f->h = h;
    f->even_odd = even_odd;
    f->r = r; f->g = g; f->b = b; f->a = a;
    f->bm = bm;
    *x0 = 0;
    *x1 = w;
    if (bx0 <= bx1 && bx0 > -1e9 && bx1 < 1e9) {
        /* las aristas llevan x y pendiente en float: el corte se desvía según lo lejos que esté el otro extremo */
        const double m = 0.01 + 1e-6 * (double)w + 2.5e-7 * (fabs(bx0) + fabs(bx1)), c0 = floor(bx0 - m), c1 = floor(bx1 + m) + 2.0;
        if (c0 > 0.0) *x0 = c0 > (double)w ? w : (int)c0;
        if (c1 < (double)w) *x1 = c1 < 0.0 ? 0 : (int)c1;
    }
    return f;
}

/* Las aristas del bloque de la ficha, que no se sueltan aparte. */
static inline bp_edge *relleno_sitio(bp_ld_relleno *f) { return (bp_edge *)(void *)((char *)f + ((sizeof(*f) + 15u) & ~(size_t)15u)); }

void bp_ld_relleno_aristas(bp_ld_relleno *f, int *y0, int *y1) {
    const bp_path ruta = {.pts = f->pts, .pt_len = f->pt_len, .pt_cap = f->pt_len, .subs = f->subs, .sub_len = f->sub_len, .sub_cap = f->sub_len};
    f->trayecto = f->junto || orden_relleno(&ruta) == ARISTAS_LETRAS;
    if (f->junto) {
        double y[2];
        f->ne = aristas_dentro(&ruta, f->ctm, (double)f->w, (double)f->h, relleno_sitio(f), y);
        f->pts = NULL;
        f->subs = NULL;
        if (f->ne > 0) {
            f->edges = relleno_sitio(f);
            f->y0 = (int)floor(y[0]);
            f->y1 = (int)ceil(y[1]);
        }
    } else {
        f->edges = build_clipped_edges_band(&ruta, f->ctm, f->w, f->h, 0, f->h, &f->ne, &f->y0, &f->y1, &f->left_w,
                                            orden_relleno(&ruta));
    }
    if ((!f->edges && !f->left_w) || f->y0 >= f->y1) {
        if (!f->junto) free(f->edges);
        free(f->left_w);
        f->edges = NULL;
        f->left_w = NULL;
        f->y0 = f->y1 = 0;
    }
    float cubre;
    if (f->trayecto && (int64_t)f->ne * (f->y1 - f->y0) > 1 << 15 &&
        (f->left_w || !alt_sonda(f->edges, NULL, NULL, f->ne, f->y0, 4 * (f->y1 - f->y0), f->w, false, (uint64_t)2 << 22, &cubre))) { /* un enredo: por filas, y al barrido general */
        bp_edge *copia = f->junto ? (bp_edge *)malloc((size_t)f->ne * sizeof(*copia)) : f->edges;
        if (copia && f->junto) memcpy(copia, f->edges, (size_t)f->ne * sizeof(*copia));
        bp_edge *filas = copia ? ordenar_aristas(copia, f->ne) : NULL; /* si puede, suelta la que recibe */
        if (filas && !f->junto) f->edges = filas;
        if (filas && f->junto) memcpy(f->edges, filas, (size_t)f->ne * sizeof(*filas));
        if (f->junto) free(filas ? filas : copia);
        f->trayecto = !filas;
    }
    free(f->pts);
    free(f->subs);
    f->pts = NULL;
    f->subs = NULL;
    *y0 = f->y0;
    *y1 = f->y1;
}

static void relleno_filas(const bp_ld_relleno *f, bp_surface *surf, const uint8_t *clip_mask, const relleno_directo *directo, int Y0, int Y1) {
    int ty0 = f->y0 > Y0 ? f->y0 : Y0;
    int ty1 = f->y1 < Y1 ? f->y1 : Y1;
    if (ty0 >= ty1) return;
    scanline_fill_task t = {
        f->edges, f->ne, f->left_w, 0, f->even_odd, ty0, ty1, surf->w,
        surf, clip_mask, NULL, f->r, f->g, f->b, f->a, f->bm, f->trayecto, false, directo, NULL, 0
    };
    /* en el orden del trayecto, las de estas filas están repartidas por toda la lista: se apartan, y en el mismo orden */
    enum { CABEN = 256 };
    bp_edge pila[CABEN + 1], *suyas = NULL;
    if (f->trayecto && f->ne > 16 && 2 * (ty1 - ty0) < f->y1 - f->y0) {
        suyas = f->ne <= CABEN ? pila : (bp_edge *)malloc(((size_t)f->ne + 1) * sizeof(*suyas));
        if (suyas) {
            t.edges = suyas;
            t.num_edges = 0;
            for (int i = 0; i < f->ne; i++) {
                suyas[t.num_edges] = f->edges[i];
                t.num_edges += (bp_edge_ymax(&f->edges[i]) > (float)ty0) & (f->edges[i].ymin < (float)ty1);
            }
        }
    }
    scanline_fill_worker(&t);
    if (suyas != pila) free(suyas);
}

void bp_ld_relleno_filas(const bp_ld_relleno *f, bp_surface *surf, const uint8_t *clip_mask, int Y0, int Y1) {
    relleno_filas(f, surf, clip_mask, NULL, Y0, Y1);
}

/* ¿Puede ir directo a la salida? */
bool bp_ld_relleno_directo(const bp_ld_relleno *f) { return f->trayecto && !f->left_w && f->bm == BP_BM_NORMAL; }

/* bp_ld_relleno_filas a la salida de 8 bits, que en las columnas [x0, x1) y las filas [Y0, Y1), a las que llega lo que clip_mask deja de f,
 * tiene el color fondo. En surf, que son las mismas filas en float, puede escribir ahí. No toca nada más: fuera puede haber otra cosa.
 * salida: donde va el primer píxel de surf, con paso píxeles por fila. */
void bp_ld_relleno_filas8(const bp_ld_relleno *f, bp_surface *surf, const uint8_t *clip_mask, uint8_t *salida, size_t paso, const float fondo[4],
                          int x0, int x1, int Y0, int Y1) {
    relleno_directo v = {.salida = salida, .paso = paso, .x0 = x0, .x1 = x1};
    const float tinta[4] = {f->r, f->g, f->b, 1.0f};
    for (int i = 0; i < 16; i++) {
        v.fondo[i] = fondo[i & 3];
        v.tinta[i] = bp_canal8(tinta[i & 3]);
    }
    relleno_filas(f, surf, clip_mask, &v, Y0, Y1);
}

struct bp_ld_borde {
    bp_edge *edges;
    int *left_w;
    int ne, y0, y1, w;
    bool even_odd;
    int f0, f1, c0, c1; /* en las filas [f0, f1) solo quedan vivas, como estén, las columnas [c0, c1) */
};

static void bp_ld_borde_barrer(const bp_ld_borde *b, uint8_t *mask, int y0, int y1) {
    if (y0 >= y1) return;
    scanline_fill_worker(&(scanline_fill_task){.edges = b->edges, .num_edges = b->ne, .left_w = b->left_w, .even_odd = b->even_odd,
                                               .band_y0 = y0, .band_y1 = y1, .w = b->w, .clip_mask_out = mask, .bm = BP_BM_NORMAL});
}

/* Con todas las aristas verticales, las filas cuyas cuatro subfilas cruzan todas salen iguales: se barre una. */
static void bp_ld_borde_iguales(bp_ld_borde *b) {
    int f0 = b->y0, f1 = b->y1;
    for (int i = 0; i < b->ne; i++) {
        const bp_edge *e = &b->edges[i];
        if (e->dx_dy != 0.0f) return;
        while (f0 < f1 && !(e->ymin <= (double)f0 + 0.125)) f0++;
        while (f0 < f1 && !(bp_edge_ymax(e) > (double)(f1 - 1) + 0.875)) f1--;
    }
    if (b->left_w && f0 < f1) { /* y las que tienen lo mismo a la izquierda que la del medio */
        const int m = f0 + (f1 - f0) / 2;
        const int *v = &b->left_w[(size_t)m * 4u];
        int a = m, z = m + 1;
        while (a > f0 && memcmp(&b->left_w[(size_t)(a - 1) * 4u], v, 4u * sizeof(int)) == 0) a--;
        while (z < f1 && memcmp(&b->left_w[(size_t)z * 4u], v, 4u * sizeof(int)) == 0) z++;
        f0 = a;
        f1 = z;
    }
    if (f1 - f0 < 2) return;
    const size_t w = (size_t)b->w;
    uint8_t *fila = (uint8_t *)malloc(w);
    if (!fila) return;
    memset(fila, 255, w);
    bp_ld_borde_barrer(b, (uint8_t *)((uintptr_t)fila - (uintptr_t)f0 * w), f0, f0 + 1);
    size_t c0 = 0, c1 = w;
    while (c0 < w && !fila[c0]) c0++;
    while (c1 > c0 && !fila[c1 - 1]) c1--;
    if (!memchr(fila + c0, 0, c1 - c0)) {
        b->f0 = f0;
        b->f1 = f1;
        b->c0 = (int)c0;
        b->c1 = (int)c1;
    }
    free(fila);
}

bp_ld_borde *bp_ld_borde_crear(const bp_path *path, bp_mat ctm, bool even_odd, int w, int h) {
    bp_ld_borde *b = (bp_ld_borde *)calloc(1, sizeof(*b));
    if (!b) return NULL;
    b->w = w;
    b->even_odd = even_odd;
    if (path->sub_len > 0) b->edges = build_clipped_edges(path, ctm, w, h, &b->ne, &b->y0, &b->y1, &b->left_w);
    if (!b->edges && !b->left_w) b->y0 = b->y1 = 0; /* nada vivo */
    bp_ld_borde_iguales(b);
    return b;
}

void bp_ld_borde_filas(const bp_ld_borde *b, uint8_t *mask, int Y0, int Y1) {
    const size_t w = (size_t)b->w;
    int y0 = b->y0 > Y0 ? b->y0 : Y0, y1 = b->y1 < Y1 ? b->y1 : Y1;
    if (y0 >= y1) y0 = y1 = Y1;
    memset(mask + (size_t)Y0 * w, 0, (size_t)(y0 - Y0) * w);
    memset(mask + (size_t)y1 * w, 0, (size_t)(Y1 - y1) * w);
    if (y0 >= y1) return;
    const int f0 = b->f0 > y0 ? b->f0 : y0, f1 = b->f1 < y1 ? b->f1 : y1;
    if (f0 >= f1) {
        bp_ld_borde_barrer(b, mask, y0, y1);
        return;
    }
    bp_ld_borde_barrer(b, mask, y0, f0);
    for (int y = f0; y < f1; y++) {
        memset(mask + (size_t)y * w, 0, (size_t)b->c0);
        memset(mask + (size_t)y * w + (size_t)b->c1, 0, w - (size_t)b->c1);
    }
    bp_ld_borde_barrer(b, mask, f1, y1);
}

void bp_ld_borde_liberar(bp_ld_borde *b) {
    if (!b) return;
    free(b->edges);
    free(b->left_w);
    free(b);
}

void bp_ld_relleno_liberar(bp_ld_relleno *f) {
    if (!f) return;
    free(f->left_w);
    if (!f->junto) {
        free(f->edges);
        free(f->pts);
        free(f->subs);
    }
    free(f);
}

/* Filas [r0, r1) del destino de bp_composite_surface_offset(dst, src, dx0, dy0, NULL, alpha, bm) con las
 * mismas comprobaciones y el mismo trabajador de fila, solo en las columnas [c0, c1) de src (float): fuera
 * de ellas la fuente es transparente y el trabajador no haría nada. */
void bp_ld_componer_filas(bp_surface *dst, const bp_surface *src, int dx0, int dy0, const float *lum, const uint8_t *clip,
                          float alpha, bp_blend_mode bm,
                          int r0, int r1, int c0, int c1) {
    if (!dst || !src || !dst->rgba || !src->rgba || alpha <= 1e-7f) return;
    if (dx0 < 0 || dy0 < 0 || dx0 >= dst->w || dy0 >= dst->h) return;
    int max_w = dst->w - dx0;
    int max_h = dst->h - dy0;
    int w = max_w < src->w ? max_w : src->w;
    int h = max_h < src->h ? max_h : src->h;
    int y0 = r0 - dy0, y1 = r1 - dy0; /* filas de la fuente */
    if (y0 < 0) y0 = 0;
    if (y1 > h) y1 = h;
    if (c0 < 0) c0 = 0;
    if (c1 > w) c1 = w;
    if (y0 >= y1 || c0 >= c1) return;
    bp_surface vista = *src;
    vista.rgba = src->rgba + (size_t)c0 * 4u;
    comp_surf_task t = {dst, &vista, lum, alpha, bm, dx0 + c0, dy0, c1 - c0, y0, y1, clip};
    comp_surf_filas(&t);
}
#endif /* KRIPTA_A70 */

void bp_rast_clip_path(const bp_path *path, bp_mat ctm, bool even_odd,
                       uint8_t *clip_mask, int w, int h, int num_threads) {
    bp_rast_clip_filas(path, ctm, even_odd, clip_mask, w, h, 0, h, num_threads);
}

void bp_rast_clip_filas(const bp_path *path, bp_mat ctm, bool even_odd, uint8_t *clip_mask, int w, int h, int f0,
                        int f1, int num_threads) {
    if (!clip_mask || w <= 0 || h <= 0 || f0 >= f1) return;
    int ne = 0, y0 = 0, y1 = 0;
    int *left_w = NULL;
    bp_edge *edges = NULL;
    if (path && path->sub_len > 0) {
        /* Las filas del recorte de un rectángulo de ejes solo cambian en sus extremos.
         * La caja es la banda pedida. Fuera de ella la máscara debe quedar como estaba. */
        if (path->sub_len == 1 && path->pt_len <= 5 && !path->por_aplanar && f1 - f0 >= 16) {
            int caja[4] = {0, f0, w, f1};
            if (bp_rast_clip_caja(path, ctm, even_odd, clip_mask, w, h, caja, true) >= 0) return;
        }
#ifdef KRIPTA_KR_LS
        if (juntas_recortar(path, ctm, even_odd, clip_mask, w, h, f0, f1, num_threads)) return;
        if (kr_recortar(path, ctm, even_odd, clip_mask, w, h, f0, f1, num_threads)) return;
#endif
        edges = build_clipped_edges(path, ctm, w, h, &ne, &y0, &y1, &left_w);
    }
    if (y0 < f0) y0 = f0;
    if (y1 > f1) y1 = f1;
    if ((!edges && !left_w) || y0 >= y1) {
        free(edges);
        free(left_w);
        memset(&clip_mask[(size_t)f0 * (size_t)w], 0, (size_t)(f1 - f0) * (size_t)w);
        return;
    }

    memset(&clip_mask[(size_t)f0 * (size_t)w], 0, (size_t)(y0 - f0) * (size_t)w);
    memset(&clip_mask[(size_t)y1 * (size_t)w], 0, (size_t)(f1 - y1) * (size_t)w);
    k0_barrer(&(scanline_fill_task){edges, ne, left_w, 0, even_odd, y0, y1, w,
                                    NULL, NULL, clip_mask, 0, 0, 0, 0, BP_BM_NORMAL, false, false, NULL, NULL, 0}, num_threads);
    free(edges);
    free(left_w);
}

void bp_rast_cobertura(const bp_path *path, bp_mat ctm, bool even_odd, uint8_t *cob, int w, int h, int num_threads) {
    int ne = 0, y0 = 0, y1 = 0;
    int *left_w = NULL;
    bp_edge *edges = build_clipped_edges(path, ctm, w, h, &ne, &y0, &y1, &left_w);
    if ((edges || left_w) && y0 < y1) {
        k0_barrer(&(scanline_fill_task){.edges = edges, .num_edges = ne, .left_w = left_w, .even_odd = even_odd, .band_y0 = y0,
                                        .band_y1 = y1, .w = w, .clip_mask_out = cob, .bm = BP_BM_NORMAL, .cobertura = true},
                  num_threads);
    }
    free(edges);
    free(left_w);
}

/* Ver bp_internal.h. Con las aristas de la superficie entera: sus cuentas no dependen de las filas que se piden, y las que caen a la
 * derecha del trozo no cambian lo de dentro. */
void bp_rast_cobertura_trozo(const bp_path *path, bp_mat ctm, bool even_odd, uint8_t *cob, const int t[4], int h, int num_threads) {
    const int f0 = t[1] > 0 ? t[1] : 0, f1 = t[3] < h ? t[3] : h, w = t[2] - t[0];
    if (f0 >= f1 || w <= 0 || t[2] <= 0) return;
    int ne = 0, y0 = 0, y1 = 0;
    int *left_w = NULL;
    bp_edge *edges = build_clipped_edges_band(path, ctm, t[2], h, f0, f1, &ne, &y0, &y1, &left_w, ARISTAS_FILAS);
    if ((edges || left_w) && y0 < y1) {
        k0_barrer(&(scanline_fill_task){.edges = edges, .num_edges = ne, .left_w = left_w, .left_y0 = f0, .even_odd = even_odd, .band_y0 = y0,
                                        .band_y1 = y1, .w = w, .clip_mask_out = cob + (size_t)(f0 - t[1]) * (size_t)w, .bm = BP_BM_NORMAL,
                                        .cobertura = true, .base_x = t[0]},
                  num_threads);
    }
    free(edges);
    free(left_w);
}

/* bp_rast_recorte_caja: con más puntos, recorrer la ruta una vez más ya no es despreciable frente a la página. */
#define RECORTE_CAJA_MAX_PTS 1024

/* Ver bp_internal.h. Los cortes salen de las aristas de K0 con su misma cuenta: en una arista la x es monótona en la
 * subfila, así que basta mirar la primera y la última que corta. A la derecha del corte mayor la vuelta es la suma de
 * todas las aristas de la subfila y de left_w; donde no es 0 (aristas que K0 descarta a la derecha de la página, o
 * vértices que el redondeo separa) lo vivo puede llegar hasta w. */
bool bp_rast_recorte_caja(const bp_path *path, bp_mat ctm, int w, int h, int caja[4]) {
    caja[0] = caja[1] = caja[2] = caja[3] = 0;
    if (w <= 0 || h <= 0) return false;
    if (!path || path->sub_len == 0) return true;
    if (path->pt_len > RECORTE_CAJA_MAX_PTS) return false;
    int ne = 0, y0 = 0, y1 = 0;
    int *left_w = NULL;
    bp_edge *edges = build_clipped_edges_band(path, ctm, w, h, 0, h, &ne, &y0, &y1, &left_w, ARISTAS_TRAYECTO);
    if ((!edges && !left_w) || y0 >= y1) {
        free(edges);
        free(left_w);
        return true;
    }
    const int ns = (y1 - y0) * BP_K0_SUBFILAS;
    int *vuelta = (int *)calloc((size_t)ns + 1u, sizeof(int)); /* incrementos de la vuelta total por subfila */
    bool vale = vuelta != NULL;
    double x0 = left_w ? 0.0 : (double)w, x1 = 0.0;
    for (int i = 0; vale && i < ne; i++) {
        const bp_edge *e = &edges[i];
        int s0 = (int)arista_subfila(e->ymin) - y0 * BP_K0_SUBFILAS;
        int s1 = (int)arista_subfila(bp_edge_ymax(e)) - y0 * BP_K0_SUBFILAS;
        if (s0 < 0) s0 = 0;
        if (s1 > ns) s1 = ns;
        if (s0 >= s1) continue;
        /* Con pendientes o coordenadas enormes la x no es fiable al píxel. */
        vale = bp_finito(e->x0) && bp_finito(e->dx_dy) && fabsf(e->x0) < 1e6f && fabsf(e->dx_dy) < 1e6f;
        if (!vale) break;
        double ya = (double)y0 + (s0 + 0.5) * 0.25, yb = (double)y0 + (s1 - 0.5) * 0.25;
        double xa = e->x0 + (ya - e->ymin) * e->dx_dy, xb = e->x0 + (yb - e->ymin) * e->dx_dy;
        x0 = fmin(x0, fmin(xa, xb));
        x1 = fmax(x1, fmax(xa, xb));
        vuelta[s0] += bp_edge_dir(e);
        vuelta[s1] -= bp_edge_dir(e);
    }
    for (int s = 0, v = 0; vale && s < ns; s++) {
        v += vuelta[s];
        if (v + (left_w ? left_w[y0 * BP_K0_SUBFILAS + s] : 0) != 0) {
            x1 = (double)w;
            break;
        }
    }
    free(vuelta);
    free(edges);
    free(left_w);
    if (!vale) return false;
    /* Un píxel de margen a cada lado para el redondeo. */
    x0 = fmax(floor(x0) - 1.0, 0.0);
    x1 = fmin(floor(x1) + 2.0, (double)w);
    if (x0 >= x1) return true;
    caja[0] = (int)x0;
    caja[1] = y0;
    caja[2] = (int)x1;
    caja[3] = y1;
    return true;
}

/* bp_rast_clip_caja: hasta este número de aristas verticales (un rectángulo de ejes deja dos). */
#define CAJA_MAX_ARISTAS 8

/* Añade y, llevado a [lo, hi], a la lista f. */
static void caja_anadir(int *f, int *nf, int y, int lo, int hi) {
    if (y < lo) y = lo;
    if (y > hi) y = hi;
    f[(*nf)++] = y;
}

static int cmp_int(const void *a, const void *b) {
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

/* ¿Tiene path, entre los primeros, un tramo oblicuo que corta la superficie? Con él bp_rast_clip_caja no aplica, y no hace
 * falta construir todas las aristas para saberlo. */
static bool caja_oblicua(const bp_path *path, bp_mat m, int w, int h) {
    const int cnt = BP_SUB_COUNT(&path->subs[0]), n = cnt < 16 ? cnt : 16;
    const bp_pt *p = &path->pts[path->subs[0].start];
    double xa = -1.0, ya = 0.0;
    for (int i = 0; i < n; i++) {
        double x, y;
        bp_mat_apply(m, p[i].x, p[i].y, &x, &y);
        const double alto = fmin(fmax(y, ya), (double)h) - fmax(fmin(y, ya), 0.0);
        if (x > 0.0 && x < (double)w && xa > 0.0 && xa < (double)w && fabs(x - xa) >= 1.0 && alto >= 1.0 && fabs(y - ya) < 1e6)
            return true;
        xa = x;
        ya = y;
    }
    return false;
}

/* Ver bp_internal.h. Los píxeles fuera de la caja ya son 0, así que basta mirar la caja; dentro, la cobertura de un
 * rectángulo de ejes solo cambia en unas pocas filas y columnas. */
static int clip_caja(const bp_path *path, bp_mat ctm, bool even_odd, uint8_t *mask, int w, int h, int caja[4], bool aplicar) {
    int bx0 = caja[0] > 0 ? caja[0] : 0, by0 = caja[1] > 0 ? caja[1] : 0;
    int bx1 = caja[2] < w ? caja[2] : w, by1 = caja[3] < h ? caja[3] : h;
    if (w <= 0 || h <= 0 || bx0 >= bx1 || by0 >= by1) {
        caja[0] = caja[1] = caja[2] = caja[3] = 0;
        return 0;
    }
    if (!path || path->sub_len == 0 || caja_oblicua(path, ctm, w, h)) return -1;
    int ne = 0, y0 = 0, y1 = 0;
    int *left_w = NULL;
    bp_edge *edges = build_clipped_edges(path, ctm, w, h, &ne, &y0, &y1, &left_w);
    if ((!edges && !left_w) || y0 >= y1) ne = y0 = y1 = 0; /* nada vivo: como bp_rast_clip_path, todo a 0 */
    bool vale = ne <= CAJA_MAX_ARISTAS;
    for (int i = 0; vale && i < ne; i++) vale = edges[i].dx_dy == 0.0f;
    float *row_cov = vale ? (float *)calloc((size_t)w, sizeof(float)) : NULL;
    /* Filas donde puede cambiar la cobertura: las de la caja y las del recorte, la de ymin y la de ymax de cada
     * arista (con su siguiente) y las de un cambio de la vuelta a la izquierda. Entre dos seguidas, todas las filas
     * tienen las mismas subfilas activas y la misma vuelta: la cobertura es la misma. */
    int nf_max = 4 + 4 * ne + (left_w ? 2 * (by1 - by0) : 0);
    int *f = vale && row_cov ? (int *)malloc((size_t)nf_max * sizeof(int)) : NULL;
    if (!f) {
        free(row_cov);
        free(edges);
        free(left_w);
        return -1;
    }
    int nf = 0;
    caja_anadir(f, &nf, by0, by0, by1);
    caja_anadir(f, &nf, by1, by0, by1);
    caja_anadir(f, &nf, y0, by0, by1);
    caja_anadir(f, &nf, y1, by0, by1);
    for (int i = 0; i < ne; i++) {
        int a = (int)floorf(edges[i].ymin), b = (int)floorf(bp_edge_ymax(&edges[i]));
        caja_anadir(f, &nf, a, by0, by1);
        caja_anadir(f, &nf, a + 1, by0, by1);
        caja_anadir(f, &nf, b, by0, by1);
        caja_anadir(f, &nf, b + 1, by0, by1);
    }
    if (left_w) {
        for (int y = by0 + 1; y < by1; y++) {
            if (y > y0 && y < y1 && memcmp(&left_w[(y - 1) * 4], &left_w[y * 4], 4 * sizeof(int)) != 0) {
                caja_anadir(f, &nf, y, by0, by1);
            }
        }
    }
    qsort(f, (size_t)nf, sizeof(int), cmp_int);

    bp_act_x xs[4][CAJA_MAX_ARISTAS];
    int nxs[4], wnd[4];
    int cx[4 * 2 * CAJA_MAX_ARISTAS + 4];
    int cambia = 0, kx0 = bx1, kx1 = bx0, ky0 = by1, ky1 = by0;
    for (int k = 0; k + 1 < nf; k++) {
        int ra = f[k], rb = f[k + 1];
        if (ra >= rb) continue;
        /* Cortes de las cuatro subfilas de la fila ra, como en scanline_fill_worker. */
        bool viva = ra >= y0 && ra < y1;
        int nc = 0;
        cx[nc++] = bx0;
        cx[nc++] = bx1;
        for (int sub = 0; viva && sub < 4; sub++) {
            double ys = (double)ra + k0_sub[sub];
            wnd[sub] = left_w ? left_w[ra * 4 + sub] : 0;
            nxs[sub] = 0;
            for (int i = 0; i < ne; i++) {
                const bp_edge *e = &edges[i];
                if (!(e->ymin <= ys && ys < bp_edge_ymax(e))) continue;
                double ex = e->x0; /* dx_dy == 0: el corte de la subfila es x0 */
                if (ex <= 0.0) {
                    wnd[sub] += bp_edge_dir(e);
                } else if (ex < (double)w) {
                    xs[sub][nxs[sub]++] = (bp_act_x){(float)ex, bp_edge_dir(e), i};
                    int c = (int)floor((double)(float)ex);
                    caja_anadir(cx, &nc, c, bx0, bx1);
                    caja_anadir(cx, &nc, c + 1, bx0, bx1);
                }
            }
            sort_act_x(xs[sub], nxs[sub]);
        }
        /* Entre dos cortes seguidos la cobertura es la misma: basta la del primer píxel de cada tramo. Los píxeles
         * con cobertura < 0,5 mueren en las filas [ra, rb). */
        qsort(cx, (size_t)nc, sizeof(int), cmp_int);
        for (int c = 0; c + 1 < nc; c++) {
            int a = cx[c], b = cx[c + 1];
            if (a >= b) continue;
            int mn = w, mx = -1;
            for (int sub = 0; viva && sub < 4; sub++) {
                barrido_subfila(xs[sub], nxs[sub], wnd[sub], even_odd, w, a, a + 1, row_cov, &mn, &mx);
            }
            bool muere = row_cov[a] * 0.25f < 0.5f;
            row_cov[a] = 0.0f;
            if (!muere) {
                if (a < kx0) kx0 = a;
                if (b > kx1) kx1 = b;
                if (ra < ky0) ky0 = ra;
                if (rb > ky1) ky1 = rb;
                continue;
            }
            for (int y = ra; mask && y < rb && (aplicar || !cambia); y++) {
                uint8_t *m = mask + (size_t)y * (size_t)w;
                if (aplicar) {
                    memset(m + a, 0, (size_t)(b - a));
                } else {
                    for (int x = a; x < b && !cambia; x++) cambia = m[x] != 0;
                }
            }
        }
    }
    free(f);
    free(row_cov);
    free(edges);
    free(left_w);
    if (aplicar) cambia = 1;
    else if (cambia) return 1; /* la caja de lo que queda vivo vale cuando se aplique */
    if (kx0 >= kx1 || ky0 >= ky1) kx0 = ky0 = kx1 = ky1 = 0;
    caja[0] = kx0;
    caja[1] = ky0;
    caja[2] = kx1;
    caja[3] = ky1;
    return cambia;
}

int bp_rast_clip_caja(const bp_path *path, bp_mat ctm, bool even_odd, uint8_t *mask, int w, int h, int caja[4], bool aplicar) {
    if (mask) return clip_caja(path, ctm, even_odd, mask, w, h, caja, aplicar);
    caja[0] = caja[1] = caja[2] = caja[3] = 0;
    return 0;
}

void bp_rast_clip_queda(const bp_path *path, bp_mat ctm, bool even_odd, int w, int h, int caja[4]) {
    (void)clip_caja(path, ctm, even_odd, NULL, w, h, caja, true);
}

/* ============================================================================
 * 4. Analytical AA Stroke Rasterizer
 * ============================================================================ */

typedef struct bp_seg {
    bp_pt p0, p1;
    bool sigue; /* de un discontinuo: el mismo guion que el segmento anterior, tras un vértice */
} bp_seg;

static inline void stroke_put_px(bp_surface *surf, const uint8_t *clip_mask,
                                 float *cov_buf, int cov_x0, int cov_y0, int cov_w,
                                 int px, int py, float cov,
                                 float r, float g, float b, float eff_a, bp_blend_mode bm) {
    if (cov <= 1e-6f) return;
    if (cov > 1.0f) cov = 1.0f;
    size_t idx = (size_t)py * (size_t)surf->w + (size_t)px;
    if (clip_mask && !clip_mask[idx]) return;

    if (cov_buf) {
        size_t ci = (size_t)(py - cov_y0) * (size_t)cov_w + (size_t)(px - cov_x0);
        if (cov > cov_buf[ci]) cov_buf[ci] = cov;
        return;
    }

    if (!surf->premul) {
        composite_straight_px(&surf->rgba[idx * 4], r, g, b, eff_a * cov, bm);
    } else {
        bp_composite_pixel(surf, (int)idx, r, g, b, eff_a * cov, bm);
    }
}

/* El radio con el que raster_aa_disk da a un punto de radio r su área: suavizado por la distancia al borde, uno de radio r
 * cubre pi · (r² + 1/12), que en los de uno o dos píxeles es un cuarto o un doceavo de más. Desde ocho píxeles la diferencia
 * es un nivel de 255 en el borde, y se quedan como están. */
static inline double punto_radio(double r) { return r < 8.0 ? sqrt(fmax(r * r - 1.0 / 12.0, 0.0)) : r; }

static void raster_aa_disk(bp_surface *surf, const uint8_t *clip_mask,
                           float *cov_buf, int cov_x0, int cov_y0, int cov_w,
                           double cx, double cy, double rad,
                           int band_y0, int band_y1,
                           float r, float g, float b, float eff_a, bp_blend_mode bm) {
    int bx0 = bp_ent(floor(cx - rad - 1.0));
    int bx1 = bp_ent(ceil(cx + rad + 1.0));
    int by0 = bp_ent(floor(cy - rad - 1.0));
    int by1 = bp_ent(ceil(cy + rad + 1.0));
    if (bx0 < 0) bx0 = 0;
    if (bx1 > surf->w) bx1 = surf->w;
    if (by0 < band_y0) by0 = band_y0;
    if (by1 > band_y1) by1 = band_y1;
    for (int py = by0; py < by1; py++) {
        double dy = ((double)py + 0.5) - cy;
        for (int px = bx0; px < bx1; px++) {
            double dx = ((double)px + 0.5) - cx;
            double sd = hypot(dx, dy) - rad;
            float cov = (float)bp_clampd(0.5 - sd, 0.0, 1.0);
            if (cov > 1e-6f) {
                stroke_put_px(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                              px, py, cov, r, g, b, eff_a, bm);
            }
        }
    }
}

/* Puntos (Kripta Studios, 2026-12-21): cobertura real de los puntos de menos de un píxel. */
#if defined(KRIPTA_PUNTOS)
#include "dibujo/kripta_trazo_puntos.inc"
#else /* ningún punto tiene forma: solo para que compile fino_punto */
#define BP_PUNTO_LADO 3
typedef struct punto_mascara {
    int x0, y0;
    uint64_t m[BP_PUNTO_LADO][BP_PUNTO_LADO];
} punto_mascara;
static inline bool punto_mascaras(const bp_punto_forma *f, float fx, float fy, int w, int y0, int y1, punto_mascara *pm) {
    (void)f, (void)fx, (void)fy, (void)w, (void)y0, (void)y1, (void)pm;
    return false;
}
#endif

static void raster_aa_box(bp_surface *surf, const uint8_t *clip_mask,
                          float *cov_buf, int cov_x0, int cov_y0, int cov_w,
                          double xmin, double ymin, double xmax, double ymax,
                          int band_y0, int band_y1,
                          float r, float g, float b, float eff_a, bp_blend_mode bm) {
    if (xmax <= 0.0 || xmin >= (double)surf->w ||
        ymax <= (double)band_y0 || ymin >= (double)band_y1) {
        return;
    }
    int bx0 = bp_ent(floor(xmin));
    int bx1 = bp_ent(ceil(xmax));
    int by0 = bp_ent(floor(ymin));
    int by1 = bp_ent(ceil(ymax));
    if (bx0 < 0) bx0 = 0;
    if (bx1 > surf->w) bx1 = surf->w;
    if (by0 < band_y0) by0 = band_y0;
    if (by1 > band_y1) by1 = band_y1;

    for (int py = by0; py < by1; py++) {
        double cy = fmax(0.0, fmin((double)(py + 1), ymax) - fmax((double)py, ymin));
        if (cy <= 1e-7) continue;
        for (int px = bx0; px < bx1; px++) {
            double cx = fmax(0.0, fmin((double)(px + 1), xmax) - fmax((double)px, xmin));
            float cov = (float)(cx * cy);
            if (cov > 1e-6f) {
                stroke_put_px(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                              px, py, cov, r, g, b, eff_a, bm);
            }
        }
    }
}

/* Los píxeles [rx0, rx1) de la fila py, con el color entero y en modo Normal. */
static inline __attribute__((always_inline)) void trazo_tramo_liso(bp_surface *surf, int py, int rx0, int rx1, float r, float g, float b,
                                                                   float eff_a) {
    float * restrict dst = &surf->rgba[((size_t)py * (size_t)surf->w + (size_t)rx0) * 4];
    int n = rx1 - rx0;
    if (eff_a >= 0.9999f) {
        for (int i = 0; i < n; i++) {
            dst[0] = r;
            dst[1] = g;
            dst[2] = b;
            dst[3] = 1.0f;
            dst += 4;
        }
    } else {
        float sr_a = r * eff_a;
        float sg_a = g * eff_a;
        float sb_a = b * eff_a;
        float inv_sa = 1.0f - eff_a;
        int i = 0;
        if (n >= 16) {
            for (; i + 4 <= n; i += 4) {
                if (dst[3] >= 0.9999f && dst[7] >= 0.9999f &&
                    dst[11] >= 0.9999f && dst[15] >= 0.9999f) {
                    for (int k = 0; k < 4; k++) {
                        dst[k * 4 + 0] = BP_MASF(dst[k * 4 + 0], inv_sa, sr_a);
                        dst[k * 4 + 1] = BP_MASF(dst[k * 4 + 1], inv_sa, sg_a);
                        dst[k * 4 + 2] = BP_MASF(dst[k * 4 + 2], inv_sa, sb_a);
                    }
                    dst += 16;
                    continue;
                }
                for (int k = 0; k < 4; k++) {
                    float ba = dst[3];
                    if (ba >= 0.9999f) {
                        dst[0] = BP_MASF(dst[0], inv_sa, sr_a);
                        dst[1] = BP_MASF(dst[1], inv_sa, sg_a);
                        dst[2] = BP_MASF(dst[2], inv_sa, sb_a);
                    } else if (ba <= 1e-7f) {
                        dst[0] = r;
                        dst[1] = g;
                        dst[2] = b;
                        dst[3] = eff_a;
                    } else {
                        float bw = ba * inv_sa;
                        float ar = eff_a + bw;
                        float inv_ar = BP_FIJOF(1.0f / ar);
                        dst[0] = BP_MASF(dst[0], bw, sr_a) * inv_ar;
                        dst[1] = BP_MASF(dst[1], bw, sg_a) * inv_ar;
                        dst[2] = BP_MASF(dst[2], bw, sb_a) * inv_ar;
                        dst[3] = ar;
                    }
                    dst += 4;
                }
            }
        }
        for (; i < n; i++) {
            float ba = dst[3];
            if (ba >= 0.9999f) {
                dst[0] = BP_MASF(dst[0], inv_sa, sr_a);
                dst[1] = BP_MASF(dst[1], inv_sa, sg_a);
                dst[2] = BP_MASF(dst[2], inv_sa, sb_a);
            } else if (ba <= 1e-7f) {
                dst[0] = r;
                dst[1] = g;
                dst[2] = b;
                dst[3] = eff_a;
            } else {
                float bw = ba * inv_sa;
                float ar = eff_a + bw;
                float inv_ar = BP_FIJOF(1.0f / ar);
                dst[0] = BP_MASF(dst[0], bw, sr_a) * inv_ar;
                dst[1] = BP_MASF(dst[1], bw, sg_a) * inv_ar;
                dst[2] = BP_MASF(dst[2], bw, sb_a) * inv_ar;
                dst[3] = ar;
            }
            dst += 4;
        }
    }
}

static inline void stroke_span_solid(bp_surface *surf, const uint8_t *clip_mask,
                                     float *cov_buf, int cov_x0, int cov_y0, int cov_w,
                                     int py, int rx0, int rx1,
                                     float r, float g, float b, float eff_a, bp_blend_mode bm) {
    if (!cov_buf && !surf->premul && bm == BP_BM_NORMAL) {
        if (!clip_mask) {
            trazo_tramo_liso(surf, py, rx0, rx1, r, g, b, eff_a);
            return;
        }
        /* Lo que deja la máscara, con la misma cuenta que sin ella: según los hilos, un recorte rectangular va con máscara o sin ella. */
        const uint8_t *const m = clip_mask + (size_t)py * (size_t)surf->w;
        for (int x = rx0; x < rx1;) {
            while (x < rx1 && !m[x]) x++;
            const int de = x;
            while (x < rx1 && m[x]) x++;
            if (x > de) trazo_tramo_liso(surf, py, de, x, r, g, b, eff_a);
        }
        return;
    }

    for (int px = rx0; px < rx1; px++) {
        stroke_put_px(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                      px, py, 1.0f, r, g, b, eff_a, bm);
    }
}
BP_X86_VERSION(void, stroke_span_solid, (bp_surface *surf, const uint8_t *clip_mask, float *cov_buf, int cov_x0, int cov_y0,
                                         int cov_w, int py, int rx0, int rx1, float r, float g, float b, float eff_a,
                                         bp_blend_mode bm),
               (surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w, py, rx0, rx1, r, g, b, eff_a, bm))

/* La composición normal de stroke_span_solid, con eff_a < 0.9999, cuando el alfa del fondo es 1, que se conserva. */
static inline void trazo_tramo_opaco(bp_surface *surf, int py, int rx0, int rx1, float r, float g, float b, float eff_a) {
    const float sr = r * eff_a, sg = g * eff_a, sb = b * eff_a, inv = 1.0f - eff_a;
    float *dst = surf->rgba + ((size_t)py * (size_t)surf->w + (size_t)rx0) * 4u;
    for (int i = rx0; i < rx1; i++, dst += 4) {
        dst[0] = BP_MASF(dst[0], inv, sr);
        dst[1] = BP_MASF(dst[1], inv, sg);
        dst[2] = BP_MASF(dst[2], inv, sb);
    }
}

#include "dibujo/kripta_trazo_recta_area.inc" /* rectas sueltas a tope, por área exacta */

static void raster_solid_rect(bp_surface *surf, const uint8_t *clip_mask,
                              float *cov_buf, int cov_x0, int cov_y0, int cov_w,
                              double xmin, double ymin, double xmax, double ymax,
                              int band_y0, int band_y1,
                              float r, float g, float b, float eff_a, bp_blend_mode bm) {
    if (xmax <= 0.0 || xmin >= (double)surf->w ||
        ymax <= (double)band_y0 || ymin >= (double)band_y1) {
        return;
    }
    int bx0 = bp_ent(ceil(xmin - 0.5));
    int bx1 = bp_ent(floor(xmax - 0.5)) + 1;
    int by0 = bp_ent(ceil(ymin - 0.5));
    int by1 = bp_ent(floor(ymax - 0.5)) + 1;
    if (bx0 < 0) bx0 = 0;
    if (bx1 > surf->w) bx1 = surf->w;
    if (by0 < band_y0) by0 = band_y0;
    if (by1 > band_y1) by1 = band_y1;
    if (bx0 >= bx1 || by0 >= by1) return;

    for (int py = by0; py < by1; py++) {
        BP_X86_FN(stroke_span_solid)(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                          py, bx0, bx1, r, g, b, eff_a, bm);
    }
}

/* Columnas [*rx0, *rx1) de una fila de un trazo oblicuo sin suavizar: los centros entre los dos extremos (xt, de ancho
 * xt_w) y los dos lados (xn, de ancho xn_w), dentro de [min_cx, max_cx]. false: ninguna. */
static inline __attribute__((always_inline)) bool oblicua_columnas(double xt, double xn, double xt_w, double xn_w,
                                                                   double min_cx, double max_cx, int bx0, int bx1,
                                                                   int *rx0_out, int *rx1_out) {
    double x_lo = xt > xn ? xt : xn;
    if (min_cx > x_lo) x_lo = min_cx;
    double xt_hi = xt + xt_w;
    double xn_hi = xn + xn_w;
    double x_hi = xt_hi < xn_hi ? xt_hi : xn_hi;
    if (max_cx < x_hi) x_hi = max_cx;
    if (x_lo > x_hi) return false;
    double v0 = x_lo - 0.5;
    int rx0 = bp_ent(v0);
    if ((double)rx0 < v0) rx0++;
    int rx1 = bp_ent(x_hi + 0.5);
    if (rx0 < bx0) rx0 = bx0;
    if (rx1 > bx1) rx1 = bx1;
    *rx0_out = rx0;
    *rx1_out = rx1;
    return rx0 < rx1;
}

/* Deja x tal cual, pero el compilador no sabe qué vale: no puede reasociar ni vectorizar las sumas. */
#if defined(__aarch64__)
#define BP_V4G_OPACO(x) __asm__ __volatile__("" : "+w"(x))
#else
#define BP_V4G_OPACO(x) __asm__ __volatile__("" : BP_V4G_REG(x))
#endif

/* Avanza xt y xn las filas dadas sin pintar, con una suma por fila, como si se hubieran pintado. Un centro que cae justo
 * en el borde de un trazo entra o no según el redondeo de esas sumas: todas las franjas las cuentan desde la misma fila. */
static inline void oblicua_saltar(double *xt, double *xn, double dxt, double dxn, int filas) {
    double t = *xt, n = *xn;
    for (; filas > 0; filas--) {
        t += dxt;
        n += dxn;
        BP_V4G_OPACO(t);
        BP_V4G_OPACO(n);
    }
    *xt = t;
    *xn = n;
}

/* Un tramo horizontal o vertical, de (x0, y0) a (x1, y1), con sus dos remates redondos: una sola forma, que se compone una
 * vez (la caja y los dos círculos por separado se pisan, y en un guion corto casi enteros). En los lados la cobertura es la
 * del área; en los remates, por la distancia, con el radio de punto_radio, al que se pasa con el ángulo desde el de los lados. */
static void raster_aa_capsula(bp_surface *surf, const uint8_t *clip_mask, float *cov_buf, int cov_x0, int cov_y0, int cov_w,
                              double x0, double y0, double x1, double y1, double half_w, int band_y0, int band_y1,
                              float r, float g, float b, float eff_a, bp_blend_mode bm) {
    const double pad = half_w + 0.5;
    if (!(x1 + pad > 0.0) || !(x0 - pad < (double)surf->w) || !(y1 + pad > (double)band_y0) || !(y0 - pad < (double)band_y1)) return;
    const int bx0 = bp_ent(floor(fmax(x0 - pad, 0.0))), bx1 = bp_ent(ceil(fmin(x1 + pad, (double)surf->w)));
    const int by0 = bp_ent(floor(fmax(y0 - pad, (double)band_y0))), by1 = bp_ent(ceil(fmin(y1 + pad, (double)band_y1)));
    const double mengua = half_w - punto_radio(half_w);
    const bool horizontal = y0 == y1;
    for (int py = by0; py < by1; py++) {
        const double cy = (double)py + 0.5, ey = cy < y0 ? y0 - cy : cy > y1 ? cy - y1 : 0.0;
        for (int px = bx0; px < bx1; px++) {
            const double cx = (double)px + 0.5, ex = cx < x0 ? x0 - cx : cx > x1 ? cx - x1 : 0.0;
            const double fuera = horizontal ? ex : ey; /* lo que se sale por la punta */
            double d = horizontal ? ey : ex;
            if (fuera > 0.0) {
                d = hypot(ex, ey);
                d += mengua * fuera / d;
            }
            const float cov = (float)bp_clampd(0.5 - (d - half_w), 0.0, 1.0);
            if (cov > 1e-6f) stroke_put_px(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w, px, py, cov, r, g, b, eff_a, bm);
        }
    }
}

static void aa_segmento(bp_surface *surf, const uint8_t *clip_mask,
                        float *cov_buf, int cov_x0, int cov_y0, int cov_w,
                        bp_pt p0, bp_pt p1, double half_w, bool fino, int line_cap,
                        int band_y0, int band_y1,
                        float r, float g, float b, float eff_a, bp_blend_mode bm) {
    double dx = p1.x - p0.x;
    double dy = p1.y - p0.y;
    double len2 = dx * dx + dy * dy;

    if (len2 < 1e-18) {
        if (line_cap == 1) {
            raster_aa_disk(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                           p0.x, p0.y, half_w, band_y0, band_y1, r, g, b, eff_a, bm);
        } else if (line_cap == 2) {
            raster_aa_box(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                          p0.x - half_w, p0.y - half_w, p0.x + half_w, p0.y + half_w,
                          band_y0, band_y1, r, g, b, eff_a, bm);
        }
        return;
    }

    bool hard_butt = (line_cap == 0 && half_w >= 1.0);

    /* Fast path for axis-aligned horizontal or vertical segments */
    if (fabs(dy) < 1e-6) {
        double xmin = fmin(p0.x, p1.x);
        double xmax = fmax(p0.x, p1.x);
        double yc = 0.5 * (p0.y + p1.y);
        if (hard_butt) {
            raster_solid_rect(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                              xmin, yc - half_w, xmax, yc + half_w,
                              band_y0, band_y1, r, g, b, eff_a, bm);
            return;
        }
        if (line_cap == 1 && half_w > 0.5) {
            raster_aa_capsula(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w, xmin, yc, xmax, yc, half_w,
                              band_y0, band_y1, r, g, b, eff_a, bm);
            return;
        }
        if (line_cap != 0) { /* con un píxel de grosor, el medio círculo cubre lo mismo que medio píxel */
            xmin -= half_w;
            xmax += half_w;
        }
        raster_aa_box(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                      xmin, yc - half_w, xmax, yc + half_w,
                      band_y0, band_y1, r, g, b, eff_a, bm);
        return;
    }
    if (fabs(dx) < 1e-6) {
        double ymin = fmin(p0.y, p1.y);
        double ymax = fmax(p0.y, p1.y);
        double xc = 0.5 * (p0.x + p1.x);
        if (hard_butt) {
            raster_solid_rect(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                              xc - half_w, ymin, xc + half_w, ymax,
                              band_y0, band_y1, r, g, b, eff_a, bm);
            return;
        }
        if (line_cap == 1 && half_w > 0.5) {
            raster_aa_capsula(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w, xc, ymin, xc, ymax, half_w,
                              band_y0, band_y1, r, g, b, eff_a, bm);
            return;
        }
        if (line_cap != 0) {
            ymin -= half_w;
            ymax += half_w;
        }
        raster_aa_box(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                      xc - half_w, ymin, xc + half_w, ymax,
                      band_y0, band_y1, r, g, b, eff_a, bm);
        return;
    }

    /* General oblique thick segment */
    double pad = (line_cap == 2 ? half_w * 1.41421356237 : half_w) + 1.0;
    double bminx = fmin(p0.x, p1.x) - pad;
    double bmaxx = fmax(p0.x, p1.x) + pad;
    double bminy = fmin(p0.y, p1.y) - pad;
    double bmaxy = fmax(p0.y, p1.y) + pad;

    if (!(bmaxx > 0.0) || !(bminx < (double)surf->w) ||
        !(bmaxy > (double)band_y0) || !(bminy < (double)band_y1)) { /* también NaN */
        return;
    }

    double len = sqrt(len2);
    double inv_len = 1.0 / len;
    double ux = dx * inv_len;
    double uy = dy * inv_len;

    /* El tramo corto de un contorno: las mismas cuentas, de cuatro en cuatro píxeles. */
    if (line_cap == 0 && !hard_butt && !fino && !cov_buf && !surf->premul && bm == BP_BM_NORMAL &&
        BP_TRAMO4(surf, clip_mask, p0, p1, ux, uy, len, half_w, band_y0, band_y1, r, g, b, eff_a)) {
        return;
    }

    /* Coordenadas infinitas o enormes (una cm hostil): recortar antes de convertir a int, que fuera de rango es UB.
     * bx0..by1 salen iguales que recortando después. */
    if (bminx < 0.0) bminx = 0.0;
    if (bmaxx > (double)surf->w) bmaxx = (double)surf->w;
    if (bminy < 0.0) bminy = 0.0;
    const int primera = bp_ent(floor(bminy)); /* la primera fila del trazo, sin la banda */
    if (bminy < (double)band_y0) bminy = (double)band_y0;
    if (bmaxy > (double)band_y1) bmaxy = (double)band_y1;

    int bx0 = bp_ent(floor(bminx));
    int bx1 = bp_ent(ceil(bmaxx));
    int by0 = bp_ent(floor(bminy));
    int by1 = bp_ent(ceil(bmaxy));
    if (bx0 < 0) bx0 = 0;
    if (bx1 > surf->w) bx1 = surf->w;
    if (by0 < band_y0) by0 = band_y0;
    if (by1 > band_y1) by1 = band_y1;
    if (bx0 >= bx1 || by0 >= by1) return;

    double nx = -uy;
    double ny = ux;

    if (hard_butt) {
        double min_cx = (double)bx0 + 0.5;
        double max_cx = (double)(bx1 - 1) + 0.5;
        double inv_ux = (fabs(ux) > 1e-12) ? (1.0 / ux) : 0.0;
        double inv_nx = (fabs(nx) > 1e-12) ? (1.0 / nx) : 0.0;
        double yoff0 = ((double)primera + 0.5) - p0.y;

        if (inv_ux != 0.0 && inv_nx != 0.0) {
            double xt = (ux > 0.0 ? (-yoff0 * uy) : (len - yoff0 * uy)) * inv_ux + p0.x;
            double dxt = -uy * inv_ux;
            double xt_w = fabs(len * inv_ux);

            double xn = (nx > 0.0 ? (-half_w - yoff0 * ny) : (half_w - yoff0 * ny)) * inv_nx + p0.x;
            double dxn = -ny * inv_nx;
            double xn_w = fabs(2.0 * half_w * inv_nx);

            oblicua_saltar(&xt, &xn, dxt, dxn, by0 - primera);
            for (int py = by0; py < by1; py++) {
                int rx0, rx1;
                bool hay = oblicua_columnas(xt, xn, xt_w, xn_w, min_cx, max_cx, bx0, bx1, &rx0, &rx1);
                xt += dxt;
                xn += dxn;
                if (hay) {
                    BP_X86_FN(stroke_span_solid)(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                                      py, rx0, rx1, r, g, b, eff_a, bm);
                }
            }
        } else {
            for (int py = by0; py < by1; py++) {
                double yoff = ((double)py + 0.5) - p0.y;
                double x_lo = min_cx;
                double x_hi = max_cx;
                if (inv_ux != 0.0) {
                    double a = (-yoff * uy) * inv_ux + p0.x;
                    double b_val = (len - yoff * uy) * inv_ux + p0.x;
                    double tlo = ux > 0.0 ? a : b_val;
                    double thi = ux > 0.0 ? b_val : a;
                    if (tlo > x_lo) x_lo = tlo;
                    if (thi < x_hi) x_hi = thi;
                } else {
                    double t = yoff * uy;
                    if (t < 0.0 || t > len) continue;
                }
                if (inv_nx != 0.0) {
                    double a = (-half_w - yoff * ny) * inv_nx + p0.x;
                    double b_val = (half_w - yoff * ny) * inv_nx + p0.x;
                    double nlo = nx > 0.0 ? a : b_val;
                    double nhi = nx > 0.0 ? b_val : a;
                    if (nlo > x_lo) x_lo = nlo;
                    if (nhi < x_hi) x_hi = nhi;
                } else {
                    if (fabs(yoff * ny) > half_w) continue;
                }
                if (x_lo > x_hi) continue;
                double v0 = x_lo - 0.5;
                int rx0 = bp_ent(v0);
                if ((double)rx0 < v0) rx0++;
                int rx1 = bp_ent(x_hi + 0.5);
                if (rx0 < bx0) rx0 = bx0;
                if (rx1 > bx1) rx1 = bx1;
                if (rx0 < rx1) {
                    BP_X86_FN(stroke_span_solid)(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                                      py, rx0, rx1, r, g, b, eff_a, bm);
                }
            }
        }
        return;
    }

    double t_pad = (line_cap != 0 ? half_w : 0.0) + 0.5001;
    double w_pad = half_w + 0.5001;
    double inv_ux = (fabs(ux) > 1e-12) ? (1.0 / ux) : 0.0;
    double inv_nx = (fabs(nx) > 1e-12) ? (1.0 / nx) : 0.0;

    for (int py = by0; py < by1; py++) {
        double yoff = ((double)py + 0.5) - p0.y;
        double x_lo = (double)bx0 + 0.5;
        double x_hi = (double)(bx1 - 1) + 0.5;
        if (inv_ux != 0.0) {
            double a = (-t_pad - yoff * uy) * inv_ux + p0.x;
            double b_val = (len + t_pad - yoff * uy) * inv_ux + p0.x;
            double tlo = ux > 0.0 ? a : b_val;
            double thi = ux > 0.0 ? b_val : a;
            if (tlo > x_lo) x_lo = tlo;
            if (thi < x_hi) x_hi = thi;
        }
        if (inv_nx != 0.0) {
            double a = (-w_pad - yoff * ny) * inv_nx + p0.x;
            double b_val = (w_pad - yoff * ny) * inv_nx + p0.x;
            double nlo = nx > 0.0 ? a : b_val;
            double nhi = nx > 0.0 ? b_val : a;
            if (nlo > x_lo) x_lo = nlo;
            if (nhi < x_hi) x_hi = nhi;
        }
        if (x_lo > x_hi) continue;
        int rx0 = bp_ent(floor(x_lo - 0.5));
        int rx1 = bp_ent(ceil(x_hi - 0.5)) + 1;
        if (rx0 < bx0) rx0 = bx0;
        if (rx1 > bx1) rx1 = bx1;

        for (int px = rx0; px < rx1; px++) {
            double xoff = ((double)px + 0.5) - p0.x;
            double t = xoff * ux + yoff * uy;
            float cov;
            if (line_cap == 1) {
                double tc = t < 0.0 ? 0.0 : (t > len ? len : t);
                double cx = xoff - tc * ux;
                double cy = yoff - tc * uy;
                cov = (float)bp_clampd(0.5 - (hypot(cx, cy) - half_w), 0.0, 1.0);
            } else if (fino) {
                /* Trazo fino (de menos de un píxel, pintado a uno con su alfa por su grosor): la tinta se suma
                 * segmento a segmento, así que cada uno deja su largo por su grosor, como raster_aa_box en los ejes
                 * del segmento, también los de menos de un píxel (las curvas aplanadas). Solo en las texturas
                 * sobremuestreadas, que luego se reducen promediando; en la página, `fino` es false. */
                double d_perp = fabs(xoff * nx + yoff * ny);
                double ext = (line_cap == 2) ? half_w : 0.0;
                double c_along = fmin(t + 0.5, len + ext) - fmax(t - 0.5, -ext);
                double c_across = fmin(d_perp + 0.5, half_w) - fmax(d_perp - 0.5, -half_w);
                cov = (float)(bp_clampd(c_along, 0.0, 1.0) * bp_clampd(c_across, 0.0, 1.0));
            } else {
                double d_perp = fabs(xoff * nx + yoff * ny);
                double d_along = fmax(-t, t - len);
                if (line_cap == 2) d_along -= half_w;
                double d_across = d_perp - half_w;
                double sd = (d_along > 0.0 && d_across > 0.0) ? hypot(d_along, d_across) : fmax(d_along, d_across);
                cov = (float)bp_clampd(0.5 - sd, 0.0, 1.0);
            }
            if (cov > 1e-6f) {
                stroke_put_px(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                              px, py, cov, r, g, b, eff_a, bm);
            }
        }
    }
}
BP_X86_VERSION(void, aa_segmento,
               (bp_surface *surf, const uint8_t *clip_mask, float *cov_buf, int cov_x0, int cov_y0, int cov_w, bp_pt p0,
               bp_pt p1, double half_w, bool fino, int line_cap, int band_y0, int band_y1, float r, float g, float b,
               float eff_a, bp_blend_mode bm),
               (surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w, p0, p1, half_w, fino, line_cap, band_y0, band_y1, r, g, b, eff_a, bm))
static void raster_aa_segment(bp_surface *surf, const uint8_t *clip_mask,
                              float *cov_buf, int cov_x0, int cov_y0, int cov_w,
                              bp_pt p0, bp_pt p1, double half_w, bool fino, int line_cap,
                              int band_y0, int band_y1,
                              float r, float g, float b, float eff_a, bp_blend_mode bm) {
    BP_X86_FN(aa_segmento)(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w, p0, p1, half_w, fino, line_cap,
                                band_y0, band_y1, r, g, b, eff_a, bm);
}

/* Parte de un hueco de largo g entre dos guiones que dejan sin cubrir sus remates, en un trazo de medio grosor h: la
 * media a lo ancho, en las unidades de g. Cada remate alarga su guion h (cuadrado) o sqrt(h² - v²) a la distancia v
 * del eje (redondo). */
static double bp_guion_hueco(double g, double h, int line_cap) {
    if (line_cap == 0 || h <= 0.0) return g;
    if (line_cap == 2) return fmax(0.0, g - 2.0 * h);
    double s = 0.5 * g;
    if (s >= h) return g - 0.5 * M_PI * h;
    return fmax(0.0, g - s * sqrt(h * h - s * s) / h - h * asin(s / h));
}

/* Lo mismo que bp_guion_efectivo con un patrón largo: si hay que trazar sus guiones. Los huecos con remates se miran como
 * mucho en BP_GUIONES_TONO tramos. */
#define BP_GUIONES_TONO 8192
static bool bp_guion_efectivo_largo(const bp_guiones_largo *g, double scale, double lw_px, int line_cap, double *tono) {
    *tono = 1.0;
    const double P = g->suma[g->n];
    if (!(P > 1e-12)) return false;
    if (P * scale >= 0.25) return true;
    const double h = 0.5 * lw_px / scale;
    const int n = g->n < BP_GUIONES_TONO ? g->n : BP_GUIONES_TONO;
    double falta = 0.0;
    if (line_cap == 0) falta = P - g->tinta[g->n];
    else for (int i = 1; i < n; i += 2) {
        const double l = g->suma[i + 1] - g->suma[i];
        if (l > 0.0) falta += bp_guion_hueco(l, h, line_cap);
    }
    falta /= line_cap == 0 || !(g->suma[n] > 0.0) ? P : g->suma[n];
    if (line_cap != 1 || falta * 0.5 * lw_px >= 1.0 / 512.0) *tono = bp_clampd(1.0 - falta, 0.0, 1.0);
    return false;
}

/* Longitud del patrón de guiones con que hay que trazar: 0 si el trazo sale continuo. Un patrón de periodo menor que un
 * cuarto de píxel no se distingue de un tono: el trazo es continuo y *tono es la parte del trazo que cubren sus
 * guiones con sus remates (1 si no hay tono). Lo que falta entre remates redondos está en los bordes del trazo: si no
 * llega a medio nivel de 8 bits del píxel del borde, el trazo es macizo. scale son píxeles por unidad de usuario y
 * lw_px, el grosor en píxeles. */
static int bp_guion_efectivo(const double *dash_arr, int dash_len, double scale, double lw_px, int line_cap,
                             double *tono) {
    *tono = 1.0;
    if (!dash_arr || dash_len <= 0) return 0;
    double P = 0.0;
    for (int i = 0; i < dash_len; i++) {
        if (dash_arr[i] > 0.0) P += dash_arr[i];
    }
    if (P <= 1e-12) return 0;
    if (P * scale >= 0.25) return dash_len;
    int vueltas = dash_len % 2 == 1 ? 2 : 1; /* con un número impar, los guiones de una vuelta son huecos en la otra */
    double h = 0.5 * lw_px / scale, falta = 0.0;
    P *= vueltas;
    for (int i = 1; i < vueltas * dash_len; i += 2) {
        double g = dash_arr[i % dash_len];
        if (g > 0.0) falta += bp_guion_hueco(g, h, line_cap);
    }
    falta /= P;
    if (line_cap != 1 || falta * 0.5 * lw_px >= 1.0 / 512.0) *tono = bp_clampd(1.0 - falta, 0.0, 1.0);
    return 0;
}

/* fn con cada una de las n tareas de base (como mucho 64), a la vez. */
void bp_lanzar(void *(*fn)(void *), void *base, size_t tam, int n) {
#if defined(KRIPTA_V4P)
    bp_v4_lanzar(fn, base, tam, n); /* en el grupo persistente */
#else
    pthread_t threads[64];
    bool thread_ok[64] = {0};
    for (int i = 1; i < n; i++) {
        thread_ok[i] = bp_pthread_create_small(&threads[i], fn, (char *)base + (size_t)i * tam) == 0;
        if (!thread_ok[i]) fn((char *)base + (size_t)i * tam);
    }
    fn(base);
    for (int i = 1; i < n; i++) {
        if (thread_ok[i]) pthread_join(threads[i], NULL);
    }
#endif
}

/* ¿Es surf una textura que se va a remuestrear? Con un téxel por píxel, no. */
static bool bp_trazo_en_textura(const bp_surface *surf) { return surf->muestras > 0.0f && surf->muestras != 1.0f; }

#if defined(KRIPTA_V4G)
/* V4G (Kripta Studios, 2026-12-18): trazos rectos por franjas. */
#include "dibujo/kripta_trazo_guiones_franjas.inc"
#endif
#if defined(KRIPTA_GU1)
/* GU1 (Kripta Studios, 2026-12-18): trazos de V4G por franjas del lienzo diferido. */
#include "dibujo/kripta_trazo_rectas_diferidas.inc"
#endif

static inline double edge_signed_dist(double px, double py, bp_pt a, bp_pt b) {
    double dx = b.x - a.x;
    double dy = b.y - a.y;
    double len = hypot(dx, dy);
    if (len < 1e-12) return 1e9;
    return ((px - a.x) * dy - (py - a.y) * dx) / len;
}

static void raster_aa_convex_tri(bp_surface *surf, const uint8_t *clip_mask,
                                 float *cov_buf, int cov_x0, int cov_y0, int cov_w,
                                 bp_pt a, bp_pt b, bp_pt c,
                                 int band_y0, int band_y1,
                                 float r, float g, float bl, float eff_a, bp_blend_mode bm) {
    /* Orient CCW in current coords so inside has consistent sign */
    double area2 = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (fabs(area2) < 1e-9) return;
    if (area2 < 0.0) { bp_pt tmp = b; b = c; c = tmp; }

    double minx = fmin(a.x, fmin(b.x, c.x)) - 1.0;
    double maxx = fmax(a.x, fmax(b.x, c.x)) + 1.0;
    double miny = fmin(a.y, fmin(b.y, c.y)) - 1.0;
    double maxy = fmax(a.y, fmax(b.y, c.y)) + 1.0;
    int bx0 = bp_ent(floor(minx)); if (bx0 < 0) bx0 = 0;
    int bx1 = bp_ent(ceil(maxx)); if (bx1 > surf->w) bx1 = surf->w;
    int by0 = bp_ent(floor(miny)); if (by0 < band_y0) by0 = band_y0;
    int by1 = bp_ent(ceil(maxy)); if (by1 > band_y1) by1 = band_y1;

    for (int py = by0; py < by1; py++) {
        double cy = (double)py + 0.5;
        for (int px = bx0; px < bx1; px++) {
            double cx = (double)px + 0.5;
            /* With CCW (a, b, c) in screen coords, inside has (p-a) x (b-a) <= 0 */
            double d0 = edge_signed_dist(cx, cy, a, b);
            double d1 = edge_signed_dist(cx, cy, b, c);
            double d2 = edge_signed_dist(cx, cy, c, a);
            double sd = fmax(d0, fmax(d1, d2));
            float cov = (float)bp_clampd(0.5 - sd, 0.0, 1.0);
            if (cov > 1e-6f) {
                stroke_put_px(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                              px, py, cov, r, g, bl, eff_a, bm);
            }
        }
    }
}

/* Unión en p1 de p0→p1 con p1→p2: 0 si no se dibuja (un tramo nulo, o en bisel e inglete los dos tramos
 * alineados); 1 si es redonda o en bisel, con j0 y j1, los extremos de los dos tramos por fuera del giro; 2 si
 * además lleva inglete (line_join 0 y cabe en miter_limit), con su punta m, a half_w / sin(φ/2) de p1, siendo φ el
 * ángulo entre los dos tramos (ISO 32000-1, 8.4.3.5). */
static int line_join_geom(bp_pt p0, bp_pt p1, bp_pt p2, double half_w, int line_join, double miter_limit,
                          bp_pt *j0, bp_pt *j1, bp_pt *m) {
    double dx0 = p1.x - p0.x, dy0 = p1.y - p0.y;
    double dx1 = p2.x - p1.x, dy1 = p2.y - p1.y;
    double l0 = hypot(dx0, dy0), l1 = hypot(dx1, dy1);
    if (l0 < 1e-9 || l1 < 1e-9) return 0;
    if (line_join == 1) return 1;
    double u0x = dx0 / l0, u0y = dy0 / l0;
    double u1x = dx1 / l1, u1y = dy1 / l1;

    double cross = u0x * u1y - u0y * u1x;
    if (fabs(cross) < 1e-7) return 0;
    double dot = u0x * u1x + u0y * u1y;
    double sgn = (cross > 0.0) ? 1.0 : -1.0;

    double n0x = sgn * u0y, n0y = -sgn * u0x;
    double n1x = sgn * u1y, n1y = -sgn * u1x;

    *j0 = (bp_pt){p1.x + half_w * n0x, p1.y + half_w * n0y};
    *j1 = (bp_pt){p1.x + half_w * n1x, p1.y + half_w * n1y};
    if (line_join != 0) return 1;

    double sin_half = sqrt(fmax(0.0, 0.5 * (1.0 + dot)));
    if (!(sin_half > 1e-7 && (1.0 / sin_half) <= miter_limit)) return 1;
    double denom = 1.0 + dot;
    if (!(denom > 1e-9)) return 1;
    *m = (bp_pt){
        p1.x + half_w * (n0x + n1x) / denom,
        p1.y + half_w * (n0y + n1y) / denom
    };
    return 2;
}

static void raster_line_join(bp_surface *surf, const uint8_t *clip_mask,
                             float *cov_buf, int cov_x0, int cov_y0, int cov_w,
                             bp_pt p0, bp_pt p1, bp_pt p2,
                             double half_w, int line_join, double miter_limit,
                             int band_y0, int band_y1,
                             float r, float g, float b, float eff_a, bp_blend_mode bm) {
    bp_pt j0, j1, m;
    int partes = line_join_geom(p0, p1, p2, half_w, line_join, miter_limit, &j0, &j1, &m);
    if (partes == 0) return;
    if (line_join == 1) {
        raster_aa_disk(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                       p1.x, p1.y, half_w, band_y0, band_y1, r, g, b, eff_a, bm);
        return;
    }
    raster_aa_convex_tri(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                         p1, j0, j1, band_y0, band_y1, r, g, b, eff_a, bm);
    if (partes == 2) {
        raster_aa_convex_tri(surf, clip_mask, cov_buf, cov_x0, cov_y0, cov_w,
                             j0, m, j1, band_y0, band_y1, r, g, b, eff_a, bm);
    }
}

/* Cómo pinta un trazo sus puntos. Con grosor de menos de un píxel, la cobertura real
 * (raster_punto, con el alfa sin la compensación de las líneas); si no, forma == NULL: el disco de K0. */
typedef struct stroke_puntos {
    const bp_punto_forma *forma;
    bool vacio; /* la forma no cubre nada (bp_punto_forma_de) */
    float a;
    bp_punto_forma f;
    bp_mat ctm;
    int line_join;
} stroke_puntos;

static void stroke_puntos_de(stroke_puntos *pt, bp_mat ctm, double line_width, double lw_px, int line_cap,
                             int line_join, float a) {
    pt->forma = NULL;
    pt->vacio = false;
    pt->a = a;
    pt->ctm = ctm;
    pt->line_join = line_join;
#if defined(KRIPTA_PUNTOS)
    if (line_cap == 1 && lw_px < 1.0) {
        pt->forma = &pt->f;
        pt->vacio = !bp_punto_forma_de(ctm, line_width, &pt->f);
    }
#else
    (void)line_width, (void)lw_px, (void)line_cap;
#endif
}

/* ¿Es sub un punto? El degenerado (8.5.3.2) y, si los puntos van con su cobertura real, el que casi lo es. */
static bool stroke_es_punto(const stroke_puntos *pt, const bp_path *path, const bp_subpath *sub) {
    return bp_sub_degenerado(path, sub) ||
           (pt->forma && !pt->vacio && bp_sub_casi_punto(path, sub, pt->ctm, pt->line_join));
}

/* Un punto (subcamino degenerado con remate redondo) de centro c en el dispositivo, en las filas [y0, y1). */
static void stroke_punto(const stroke_puntos *pt, bp_surface *surf, const uint8_t *clip_mask, bp_pt c,
                         double half_w, int y0, int y1, float r, float g, float b, float eff_a, bp_blend_mode bm) {
#if defined(KRIPTA_PUNTOS)
    if (pt->forma) {
        if (!pt->vacio) raster_punto(surf, clip_mask, c.x, c.y, pt->forma, y0, y1, r, g, b, pt->a, bm);
        return;
    }
#else
    (void)pt;
#endif
    raster_aa_disk(surf, clip_mask, NULL, 0, 0, 0, c.x, c.y, punto_radio(half_w), y0, y1, r, g, b, eff_a, bm);
}

/* ¿Son puntos todos los subtrayectos? Con el primero que no lo es, se deja de mirar. */
static bool stroke_solo_puntos(const stroke_puntos *pt, const bp_path *path) {
    for (int i = 0; i < path->sub_len; i++) {
        if (!stroke_es_punto(pt, path, &path->subs[i])) return false;
    }
    return true;
}

typedef struct stroke_path_task {
    const bp_path *path;
    const bp_seg *segs;
    int num_segs;
    bp_mat ctm;
    double half_w;
    bool fino;
    int line_cap;
    int line_join;
    double miter_limit;
    bp_surface *surf;
    const uint8_t *clip_mask;
    float r, g, b, eff_a;
    bp_blend_mode bm;
    int band_y0, band_y1;
    const stroke_puntos *pt;
    const uint32_t *lista; /* los subtrayectos que hay que mirar, o NULL: todos */
    int n_lista;
} stroke_path_task;

/* Filas a las que puede llegar un trazo desde los puntos de su trayecto: las esquinas de los remates o, con ingletes, sus
 * puntas (raster_line_join). */
static double stroke_pad(const stroke_path_task *t) {
    const double punta = t->line_join == 0 && t->half_w > 1.0 ? t->miter_limit : 0.0;
    return t->half_w * fmax(1.42, punta) + 2.0;
}

#define GUIONES_RECTA_AREA 4096 /* en un trazo con más, van por los centros, que cuesta un tercio */

static void *stroke_path_worker(void *arg) {
    stroke_path_task *t = (stroke_path_task *)arg;
    if (t->segs) {
        for (int i = 0; i < t->num_segs; i++) {
            const bp_seg *sg = &t->segs[i];
            if (t->line_cap == 1 && sg->p0.x == sg->p1.x && sg->p0.y == sg->p1.y) { /* guion de longitud 0 */
                stroke_punto(t->pt, t->surf, t->clip_mask, sg->p0, t->half_w, t->band_y0, t->band_y1,
                             t->r, t->g, t->b, t->eff_a, t->bm);
                continue;
            }
            bp_pt p0 = sg->p0, p1 = sg->p1;
            const int cap = recta_area_remate(&p0, &p1, t->half_w, t->line_cap);
            if (t->num_segs <= GUIONES_RECTA_AREA && recta_area_vale(p0, p1, t->half_w, cap, 1.0) && !recta_en_rejilla(p0, p1, t->half_w)) {
                /* como la recta suelta */
                recta_area_pintar(t->surf, t->clip_mask, p0, p1, t->half_w, t->band_y0, t->band_y1, t->r, t->g, t->b,
                                  t->eff_a, t->bm, false);
                continue;
            }
            raster_aa_segment(t->surf, t->clip_mask, NULL, 0, 0, 0,
                              sg->p0, sg->p1, t->half_w, t->fino, t->line_cap,
                              t->band_y0, t->band_y1,
                              t->r, t->g, t->b, t->eff_a, t->bm);
        }
        return NULL;
    }

    const bp_path *path = t->path;
    bp_mat m = t->ctm;
    bp_pt stack_pts[128];
    bp_pt *heap_pts = NULL;
    int heap_cap = 0;

    const double pad = stroke_pad(t);
    /* Con esto, un subtrayecto cerrado es solo sus lados, sin remates ni uniones. */
    const bool bucles = t->half_w < 1.0 && !t->fino && !t->surf->premul && t->bm == BP_BM_NORMAL;
    const int n_subs = t->lista ? t->n_lista : path->sub_len;
    for (int k = 0; k < n_subs; k++) {
        const bp_subpath *sub = &path->subs[t->lista ? (int)t->lista[k] : k];
        int cnt = BP_SUB_COUNT(sub);
        bool closed = BP_SUB_CLOSED(sub);
        if (cnt <= 0) continue;

        bp_pt *dpts = stack_pts;
        if (cnt > 128) {
            if (cnt > heap_cap) {
                free(heap_pts);
                heap_pts = (bp_pt *)malloc((size_t)cnt * sizeof(bp_pt));
                if (!heap_pts) continue;
                heap_cap = cnt;
            }
            dpts = heap_pts;
        }

        double miny = 1e300, maxy = -1e300;
        for (int i = 0; i < cnt; i++) {
            bp_pt sp = path->pts[sub->start + i];
            double dx = m.a * sp.x + m.c * sp.y + m.e;
            double dy = m.b * sp.x + m.d * sp.y + m.f;
            dpts[i].x = dx;
            dpts[i].y = dy;
            if (dy < miny) miny = dy;
            if (dy > maxy) maxy = dy;
        }
        if (maxy + pad < (double)t->band_y0 || miny - pad >= (double)t->band_y1) {
            continue;
        }

        if (stroke_es_punto(t->pt, path, sub)) { /* 8.5.3.2: solo con remate redondo, un círculo */
            if (t->line_cap == 1) {
                stroke_punto(t->pt, t->surf, t->clip_mask, dpts[0], t->half_w, t->band_y0, t->band_y1,
                             t->r, t->g, t->b, t->eff_a, t->bm);
            }
            continue;
        }
        if (cnt == 1) continue;
        if (bucles && closed && cnt <= BUCLE4_LADOS &&
            BP_BUCLE4(t->surf, t->clip_mask, dpts, cnt, miny, maxy, t->half_w, t->band_y0, t->band_y1, t->r, t->g, t->b, t->eff_a)) {
            continue;
        }
        if (!closed) { /* un extremo repetido no tiene dirección: el remate es el del primer o el último tramo que la tenga */
            while (cnt > 2 && dpts[cnt - 1].x == dpts[cnt - 2].x && dpts[cnt - 1].y == dpts[cnt - 2].y) cnt--;
            while (cnt > 2 && dpts[0].x == dpts[1].x && dpts[0].y == dpts[1].y) dpts++, cnt--;
        }

        int n_segs = closed ? cnt : (cnt - 1);
        /* For closed paths, suppress end caps at vertices; for open paths, apply caps at endpoints */
        int mid_cap = (t->half_w > 1.5 && t->line_join == 1) ? 1 : 0;
        for (int i = 0; i < n_segs; i++) {
            bp_pt p0 = dpts[i];
            bp_pt p1 = dpts[(i + 1 == cnt) ? 0 : (i + 1)];
            int seg_cap = mid_cap;
            if (!closed && n_segs == 1) {
                seg_cap = t->line_cap;
            } else if (!closed && (i == 0 || i == n_segs - 1)) {
                /* Open multi-segment path: draw end caps at endpoints via zero-len cap if needed */
                if (i == 0 && t->line_cap != 0) {
                    double dx = p1.x - p0.x, dy = p1.y - p0.y;
                    double l = hypot(dx, dy);
                    if (l > 1e-9) {
                        if (t->line_cap == 1) {
                            raster_aa_disk(t->surf, t->clip_mask, NULL, 0, 0, 0,
                                           p0.x, p0.y, t->half_w, t->band_y0, t->band_y1,
                                           t->r, t->g, t->b, t->eff_a, t->bm);
                        } else if (t->line_cap == 2) {
                            bp_pt ext = {p0.x - (dx / l) * t->half_w, p0.y - (dy / l) * t->half_w};
                            raster_aa_segment(t->surf, t->clip_mask, NULL, 0, 0, 0,
                                              ext, p0, t->half_w, t->fino, 0,
                                              t->band_y0, t->band_y1,
                                              t->r, t->g, t->b, t->eff_a, t->bm);
                        }
                    }
                }
                if (i == n_segs - 1 && t->line_cap != 0) {
                    double dx = p1.x - p0.x, dy = p1.y - p0.y;
                    double l = hypot(dx, dy);
                    if (l > 1e-9) {
                        if (t->line_cap == 1) {
                            raster_aa_disk(t->surf, t->clip_mask, NULL, 0, 0, 0,
                                           p1.x, p1.y, t->half_w, t->band_y0, t->band_y1,
                                           t->r, t->g, t->b, t->eff_a, t->bm);
                        } else if (t->line_cap == 2) {
                            bp_pt ext = {p1.x + (dx / l) * t->half_w, p1.y + (dy / l) * t->half_w};
                            raster_aa_segment(t->surf, t->clip_mask, NULL, 0, 0, 0,
                                              p1, ext, t->half_w, t->fino, 0,
                                              t->band_y0, t->band_y1,
                                              t->r, t->g, t->b, t->eff_a, t->bm);
                        }
                    }
                }
            }
            raster_aa_segment(t->surf, t->clip_mask, NULL, 0, 0, 0,
                              p0, p1, t->half_w, t->fino, seg_cap,
                              t->band_y0, t->band_y1,
                              t->r, t->g, t->b, t->eff_a, t->bm);
        }

        if (t->half_w > 1.0 && cnt >= 3) {
            int n_joins = closed ? cnt : (cnt - 2);
            for (int i = 0; i < n_joins; i++) {
                int i0 = i;
                int i1 = (i + 1) % cnt;
                int i2 = (i + 2) % cnt;
                raster_line_join(t->surf, t->clip_mask, NULL, 0, 0, 0,
                                 dpts[i0], dpts[i1], dpts[i2],
                                 t->half_w, t->line_join, t->miter_limit,
                                 t->band_y0, t->band_y1,
                                 t->r, t->g, t->b, t->eff_a, t->bm);
            }
        }
    }

    free(heap_pts);
    return NULL;
}

#include "dibujo/kripta_trazo_bandas.inc"

/* Pasos (trazos y huecos) que da el discontinuo de una ruta. Una ruta con coordenadas enormes (1e30) daría
 * miles de millones de trazos, o un bucle sin fin cuando pos + step ya no cambia pos. 1 << 22 pasos son como
 * mucho 160 MB de segmentos; agotados, el resto de la ruta se traza continuo (un segmento por arista), como
 * cuando el periodo no llega a un cuarto de píxel. */
#define BP_DASH_MAX_PASOS (1 << 22)

/* Añade a segs el segmento de s0 a s1 (espacio de usuario) llevado al dispositivo; sigue: es el mismo guion que el
 * anterior, que dobla en un vértice. false sin memoria. */
static bool bp_dash_poner(bp_seg **segs, int *len, int *cap, bp_mat ctm, bp_pt s0, bp_pt s1, bool sigue) {
    if (*len == *cap) {
        if (*cap > INT32_MAX / 2) return false;
        bp_seg *ns = (bp_seg *)realloc(*segs, (size_t)*cap * 2u * sizeof(bp_seg));
        if (!ns) return false;
        *segs = ns;
        *cap *= 2;
    }
    bp_mat_apply(ctm, s0.x, s0.y, &(*segs)[*len].p0.x, &(*segs)[*len].p0.y);
    bp_mat_apply(ctm, s1.x, s1.y, &(*segs)[*len].p1.x, &(*segs)[*len].p1.y);
    (*segs)[*len].sigue = sigue;
    (*len)++;
    return true;
}

/* Guiones que sus remates juntan (Kripta Studios, 2026-12-25). Con remate cuadrado, dos guiones seguidos de una arista a los
 * que no separa más que el grosor son un solo rectángulo. Con remate redondo queda entre ellos una muesca en cada borde: si
 * no es más honda que 1/256 de píxel, no llega a un nivel de 8 bits. En los dos casos se ponen como uno solo; por separado, un
 * trazo ancho de guiones cortos los pinta todos en los mismos píxeles. El que dobla un vértice va aparte: en él no tiene remate, y
 * el de al lado sí, que puede pasar del vértice. */
typedef struct guion_fusion {
    double hueco; /* el mayor que tapan los remates, en unidades de usuario; negativo, ninguno */
    double fin;   /* dónde acaba en la arista en curso el último guion puesto; -INFINITY, ninguno en ella */
} guion_fusion;

/* lw_px: el grosor en píxeles. Un trazo de menos de uno se pinta a uno con menos alfa, y sus remates no son los suyos, salvo
 * los que rellenan el contorno que deja la pluma (elipse). */
static guion_fusion guion_fusion_de(bp_mat ctm, double line_width, double lw_px, bool elipse, int line_cap) {
    guion_fusion f = {-1.0, -INFINITY};
    if (line_cap == 0 || !(line_width > 0.0) || (lw_px < 1.0 && !elipse)) return f;
    if (line_cap == 2) {
        f.hueco = line_width * (1.0 + 1e-9); /* si son iguales se tocan: el margen es el redondeo de las distancias */
    } else {
        const double e = 1.0 / 256.0 / sqrt(ctm.a * ctm.a + ctm.b * ctm.b + ctm.c * ctm.c + ctm.d * ctm.d); /* la muesca */
        f.hueco = line_width > 2.0 * e ? 2.0 * sqrt(e * (line_width - e)) : -1.0;
    }
    return f;
}

/* Si los remates juntan el guion que va de la distancia desde a la hasta de la arista con el último puesto, lo alarga. dobla: viene
 * de la arista anterior o sigue en la siguiente. */
static bool guion_fundir(guion_fusion *f, bp_seg *segs, int len, bp_mat ctm, bp_pt fin, double desde, double hasta, bool dobla) {
    const bool junta = !dobla && len > 0 && desde - f->fin <= f->hueco;
    if (junta) bp_mat_apply(ctm, fin.x, fin.y, &segs[len - 1].p1.x, &segs[len - 1].p1.y);
    f->fin = dobla ? -INFINITY : hasta;
    return junta;
}

/* Un guion de longitud 0 en el punto t de la arista de u0 a u0 + (dx, dy), con remate redondo (un punto: segmento de
 * extremos iguales) o cuadrado (un segmento de 1/1024 px, que da la dirección del cuadrado). */
static bool bp_dash_poner_punto(bp_seg **segs, int *len, int *cap, bp_mat ctm, bp_pt u0, double dx, double dy, double t,
                                int line_cap) {
    if (t > 1.0) t = 1.0;
    bp_pt c = {u0.x + dx * t, u0.y + dy * t}, d = c;
    if (line_cap == 2) {
        double l = hypot(ctm.a * dx + ctm.c * dy, ctm.b * dx + ctm.d * dy);
        if (!(l > 0.0)) return true;
        double e = 0.5 / 1024.0 / l;
        c.x -= dx * e;
        c.y -= dy * e;
        d.x += dx * e;
        d.y += dy * e;
    }
    return bp_dash_poner(segs, len, cap, ctm, c, d, false);
}

/* Entre qué distancias desde u0 puede verse el trazo de la arista de largo L que va de p0 a p1 en el dispositivo: las que
 * dejan su eje a menos de m de la superficie de w x h y, además, su corte a lo ancho a menos de `remate`, en unidades de
 * usuario, de ella: un trazo muy ancho la alcanza desde muy lejos, pero cada guion solo cubre la franja de sus dos cortes. */
static void bp_arista_visible(bp_pt p0, bp_pt p1, double L, bp_mat ctm, double dx, double dy, double remate, double w, double h,
                              double m, double *desde, double *hasta) {
    double t0 = 0.0, t1 = 1.0;
    const double p[2] = {p0.x, p0.y}, d[2] = {p1.x - p0.x, p1.y - p0.y}, lado[2] = {w, h};
    for (int k = 0; k < 2; k++) {
        if (fabs(d[k]) < 1e-9) {
            if (p[k] < -m || p[k] > lado[k] + m) t1 = -1.0;
            continue;
        }
        const double a = (-m - p[k]) / d[k], b = (lado[k] + m - p[k]) / d[k];
        t0 = fmax(t0, fmin(a, b));
        t1 = fmin(t1, fmax(a, b));
    }
    *desde = t0 < t1 ? t0 * L : L;
    *hasta = t0 < t1 ? t1 * L : L;
    /* El corte pasa por p con la dirección n, la de la normal de usuario: el punto q cae en el de la distancia (q - p0) x n / det. */
    const bp_pt n = {(ctm.c * dx - ctm.a * dy) / L, (ctm.d * dx - ctm.b * dy) / L};
    const double det = ctm.a * ctm.d - ctm.b * ctm.c, ln = hypot(n.x, n.y);
    if (!(t0 < t1) || !(fabs(det) > 1e-9 * ln * hypot(d[0], d[1]) / L) || !bp_finito(p0.x) || !bp_finito(p0.y) || !bp_finito(ln / det)) return;
    double s0 = INFINITY, s1 = -INFINITY;
    for (int k = 0; k < 4; k++) {
        const double s = (((k & 1 ? w : 0.0) - p0.x) * n.y - ((k & 2 ? h : 0.0) - p0.y) * n.x) / det;
        s0 = fmin(s0, s);
        s1 = fmax(s1, s);
    }
    const double pad = remate + (2.0 + 1e-14 * (fabs(p0.x) + fabs(p0.y))) * ln / fabs(det); /* y el redondeo de p0 */
    *desde = fmin(fmax(*desde, s0 - pad), L);
    *hasta = fmax(fmin(*hasta, s1 + pad), 0.0);
    if (!(*desde < *hasta)) *desde = *hasta = L;
}

/* Periodos seguidos fuera de la superficie desde los que se saltan de una vez: por debajo cuesta poco darlos y pos sale
 * de las mismas sumas. */
#define BP_DASH_SALTO 1024

/* Un trazo es un solo objeto (ISO 32000-1, 11.7.4.4): si es translúcido o con otro modo de fusión y dos de sus guiones se
 * pueden pisar, hay que componerlos juntos. Pueden si la ruta tiene más de una arista o si, con remates, algún hueco es
 * más corto que el grosor. a es la opacidad del trazo, sin lo que se le quita por medir menos de un píxel. */
static bool bp_guiones_se_componen(const bp_path *path, const double *dash_arr, int dash_len, const bp_guiones_largo *largo,
                                   double scale, double half_w, int line_cap, float a, bp_blend_mode bm) {
    if (a >= 0.999f && bm == BP_BM_NORMAL) return false;
    if (path->sub_len > 1 || BP_SUB_CLOSED(&path->subs[0]) || BP_SUB_COUNT(&path->subs[0]) > 2) return true;
    if (line_cap == 0) return false;
    const double grosor = 2.0 * half_w / scale;
    const int n = largo ? largo->n : dash_len % 2 == 1 ? 2 * dash_len : dash_len;
    for (int i = 1; i < n; i += 2) {
        if ((largo ? largo->suma[i + 1] - largo->suma[i] : dash_arr[i % dash_len]) < grosor) return true;
    }
    return false;
}

/* Los guiones de una ruta, en píxeles. Los de longitud 0 solo se ven con remate redondo o cuadrado. Los que caen a más de
 * margen píxeles de la superficie de w x h pueden faltar. */
static bp_seg *expand_dashed_segments(const bp_path *path, bp_mat ctm,
                                      const double *dash_arr, int dash_len,
                                      double dash_phase, int line_cap, double line_width, guion_fusion fus,
                                      double w, double h, double margen, int *out_len) {
    int pat_len = (dash_len % 2 == 1) ? (dash_len * 2) : dash_len;
    double *pat = (double *)malloc((size_t)pat_len * sizeof(double));
    if (!pat) { *out_len = 0; return NULL; }

    double period = 0.0;
    for (int i = 0; i < pat_len; i++) {
        double v = dash_arr[i % dash_len];
        pat[i] = v > 0.0 ? v : 0.0;
        period += pat[i];
    }
    bool seguido = fus.hueco > 0.0; /* los remates tapan todos los huecos: en una arista, un solo guion */
    for (int i = 1; i < pat_len; i += 2) seguido = seguido && pat[i] <= fus.hueco;
    if (period <= 1e-12) {
        free(pat);
        *out_len = 0;
        return NULL;
    }

    double phase = fmod(dash_phase, period);
    if (phase < 0.0) phase += period;

    int cap = path->pt_len * 2 + 64;
    int len = 0;
    int pasos = 0;
    bp_seg *segs = (bp_seg *)malloc((size_t)cap * sizeof(bp_seg));
    if (!segs) {
        free(pat);
        *out_len = 0;
        return NULL;
    }

    for (int si = 0; si < path->sub_len; si++) {
        const bp_subpath *sub = &path->subs[si];
        int cnt = BP_SUB_COUNT(sub);
        bool closed = BP_SUB_CLOSED(sub);
        if (cnt < 2) continue;

        int d_idx = 0;
        double rem = phase;
        int guard = 0;
        bool punto = false; /* un guion de longitud 0 justo en el principio */
        while (rem >= pat[d_idx] && guard++ < pat_len * 2) {
            if (line_cap != 0 && rem <= 1e-12 && pat[d_idx] <= 1e-12 && (d_idx & 1) == 0) punto = true;
            rem -= pat[d_idx];
            d_idx = (d_idx + 1) % pat_len;
        }
        double d_left = pat[d_idx] - rem;
        bool d_on = ((d_idx & 1) == 0);
        bool a_medias = false; /* el último segmento puesto es de un guion que aún no ha acabado */

        int n_edges = closed ? cnt : (cnt - 1);
        for (int ei = 0; ei < n_edges; ei++) {
            bp_pt u0 = path->pts[sub->start + ei];
            bp_pt u1 = path->pts[sub->start + ((ei + 1 == cnt) ? 0 : (ei + 1))];
            double dx = u1.x - u0.x;
            double dy = u1.y - u0.y;
            double seg_len = hypot(dx, dy);
            if (seg_len < 1e-12) continue;
            fus.fin = punto ? 0.0 : -INFINITY;
            if (punto && !bp_dash_poner_punto(&segs, &len, &cap, ctm, u0, dx, dy, 0.0, line_cap)) {
                free(segs);
                free(pat);
                *out_len = 0;
                return NULL;
            }
            punto = false;

            double pos = 0.0, desde, hasta;
            bp_pt p0, p1;
            bp_mat_apply(ctm, u0.x, u0.y, &p0.x, &p0.y);
            bp_mat_apply(ctm, u1.x, u1.y, &p1.x, &p1.y);
            bp_arista_visible(p0, p1, seg_len, ctm, dx, dy, line_cap != 0 ? 0.5 * line_width : 0.0, w, h, margen, &desde, &hasta);
            while (pos < seg_len - 1e-12) {
                if ((pos < desde || pos >= hasta) && !a_medias) { /* periodos enteros que no se ven: el patrón queda como estaba */
                    const double vueltas = floor(((pos < desde ? desde : seg_len) - pos) / period) - 1.0;
                    if (vueltas >= BP_DASH_SALTO) pos += vueltas * period;
                    if (!(pos + period > pos)) pasos = BP_DASH_MAX_PASOS; /* coordenadas en las que un periodo no se nota */
                } else if (seguido && fus.fin == pos) { /* lo que se ve, de una vez */
                    const double vueltas = floor((fmin(hasta, seg_len) - pos) / period) - 1.0;
                    if (vueltas >= BP_DASH_SALTO) {
                        const double t = (pos + vueltas * period) / seg_len;
                        (void)guion_fundir(&fus, segs, len, ctm, (bp_pt){u0.x + dx * t, u0.y + dy * t}, pos, pos + vueltas * period, false);
                        pos = fus.fin;
                    }
                }
                if (pasos >= BP_DASH_MAX_PASOS) { /* agotados: lo que queda de la arista, continuo */
                    double t0 = pos / seg_len;
                    bp_pt s0 = {u0.x + dx * t0, u0.y + dy * t0};
                    if (!guion_fundir(&fus, segs, len, ctm, u1, pos, seg_len, true) &&
                        !bp_dash_poner(&segs, &len, &cap, ctm, s0, u1, a_medias)) { free(segs); free(pat); *out_len = 0; return NULL; }
                    a_medias = true;
                    break;
                }
                pasos++;
                double step = d_left < (seg_len - pos) ? d_left : (seg_len - pos);
                if (d_on && step > 1e-12) {
                    double t0 = pos / seg_len;
                    double t1 = (pos + step) / seg_len;
                    bp_pt s0 = {u0.x + dx * t0, u0.y + dy * t0};
                    bp_pt s1 = {u0.x + dx * t1, u0.y + dy * t1};
                    const bool dobla = a_medias || d_left - step > 1e-12;
                    if (!guion_fundir(&fus, segs, len, ctm, s1, pos, pos + step, dobla) &&
                        !bp_dash_poner(&segs, &len, &cap, ctm, s0, s1, a_medias)) { free(segs); free(pat); *out_len = 0; return NULL; }
                    a_medias = true;
                }
                pos += step;
                d_left -= step;
                if (d_left <= 1e-12) {
                    a_medias = false;
                    int zguard = 0;
                    do {
                        d_idx = (d_idx + 1) % pat_len;
                        d_left = pat[d_idx];
                        d_on = ((d_idx & 1) == 0);
                        if (line_cap == 0 || !d_on || d_left > 1e-12) continue;
                        pasos++;
                        const double t = fmin(pos / seg_len, 1.0);
                        if (!guion_fundir(&fus, segs, len, ctm, (bp_pt){u0.x + dx * t, u0.y + dy * t}, pos, pos, false) &&
                            !bp_dash_poner_punto(&segs, &len, &cap, ctm, u0, dx, dy, t, line_cap)) {
                            free(segs);
                            free(pat);
                            *out_len = 0;
                            return NULL;
                        }
                    } while (d_left <= 1e-12 && ++zguard < pat_len);
                }
            }
        }
    }

    free(pat);
    *out_len = len;
    return segs;
}

/* El tramo de g donde cae s, 0 <= s < g->suma[g->n], buscando desde i. */
static int bp_guiones_tramo(const bp_guiones_largo *g, double s, int i) {
    if (s < g->suma[i]) i = 0;
    int salto = 1;
    while (i + salto < g->n && g->suma[i + salto] <= s) {
        i += salto;
        salto *= 2;
    }
    int fin = i + salto < g->n ? i + salto : g->n; /* suma[i] <= s < suma[fin] */
    while (fin - i > 1) {
        const int m = i + (fin - i) / 2;
        if (g->suma[m] <= s) i = m;
        else fin = m;
    }
    return i;
}

/* Los guiones de una ruta con un patrón largo: en *segs_out, los que se distinguen, en píxeles; en tonos[k], de 1 a
 * BP_GUION_TONOS - 1, las partes de la ruta que hay que trazar continuas con k / BP_GUION_TONOS de opacidad. Son aquellas
 * donde los tramos no llegan a un cuarto de píxel, que se juntan en ventanas de un píxel como mucho: su tono es la parte
 * de guion o, con remates (que sobresalen medio píxel o más), todo si hay alguno. Lo que cae a más de margen píxeles de la
 * superficie de w x h se salta. false sin memoria. */
#define BP_GUION_TONOS 64
static bool bp_guiones_largo_tender(const bp_path *path, bp_mat ctm, const bp_guiones_largo *g, double fase, double scale,
                                    int line_cap, double line_width, guion_fusion fus, double w, double h, double margen, bp_seg **segs_out,
                                    int *len_out, bp_path tonos[BP_GUION_TONOS]) {
    const double P = g->suma[g->n], fino = 0.25 / scale, ventana = 1.0 / scale;
    int cap = path->pt_len * 2 + 64, len = 0, pasos = 0;
    bp_seg *segs = (bp_seg *)malloc((size_t)cap * sizeof(bp_seg));
    *segs_out = NULL;
    *len_out = 0;
    if (!segs) return false;
    double inicio = fmod(fase, P);
    if (inicio < 0.0) inicio += P;
    if (!(inicio >= 0.0 && inicio < P)) inicio = 0.0;
    const int i_inicio = bp_guiones_tramo(g, inicio, 0);
    for (int si = 0; si < path->sub_len; si++) {
        const bp_subpath *sub = &path->subs[si];
        const int cnt = BP_SUB_COUNT(sub), aristas = BP_SUB_CLOSED(sub) ? cnt : cnt - 1;
        if (cnt < 2) continue;
        double s = inicio;
        int i = i_inicio, previo = 0; /* previo: el tono (o BP_GUION_TONOS) de lo que acaba justo aquí */
        bool acabado = false;         /* lo que acaba justo aquí es un guion entero: lo siguiente es otro */
        double debe = 0.0;            /* lo que el tono en curso se ha dejado de los guiones que sustituye */
        double tinta_r = 0.0, largo_r = 0.0; /* guiones y longitud desde que se puso, para el siguiente */
        bool fina = false;            /* lo de antes de aquí también iba por ventanas */
        double resto = 0.0, s_fin = 0.0; /* lo que queda de la ventana en curso, que puede seguir en otra arista, y dónde acaba */
        int i_fin = 0, tono_ventana = 0;
        bool punto = line_cap != 0 && (i & 1) == 1 && g->suma[i - 1] == s; /* un guion de longitud 0 justo aquí */
        for (int ei = 0; ei < aristas; ei++) {
            const bp_pt u0 = path->pts[sub->start + ei], u1 = path->pts[sub->start + (ei + 1 == cnt ? 0 : ei + 1)];
            const double dx = u1.x - u0.x, dy = u1.y - u0.y, L = hypot(dx, dy);
            if (L < 1e-12) continue;
            double pos = 0.0, desde, hasta;
            bp_pt p0, p1;
            bp_mat_apply(ctm, u0.x, u0.y, &p0.x, &p0.y);
            bp_mat_apply(ctm, u1.x, u1.y, &p1.x, &p1.y);
            bp_arista_visible(p0, p1, L, ctm, dx, dy, line_cap != 0 ? 0.5 * line_width : 0.0, w, h, margen, &desde, &hasta);
            fus.fin = -INFINITY;
            /* El último píxel antes de un vértice y el primero después no se saltan: el guion que lo dobla lleva en él su unión. */
            const double orilla = fmin(ventana, L);
            for (;;) {
                if ((pos < desde || pos >= hasta) && pos >= orilla && pos < L - orilla) { /* hasta donde se vuelve a ver, o el final */
                    const double fin = fmin(pos < desde ? desde : L, L - orilla);
                    s = fmod(s + (fin - pos), P);
                    if (!(s >= 0.0 && s < P)) s = 0.0;
                    i = bp_guiones_tramo(g, s, 0);
                    pos = fin;
                    previo = 0;
                    resto = 0.0;
                    fina = punto = false;
                }
                if (punto && !guion_fundir(&fus, segs, len, ctm, (bp_pt){u0.x + dx * fmin(pos / L, 1.0), u0.y + dy * fmin(pos / L, 1.0)}, pos, pos, false) &&
                    !bp_dash_poner_punto(&segs, &len, &cap, ctm, u0, dx, dy, pos / L, line_cap)) goto sin_memoria;
                if (punto) previo = 0;
                punto = false;
                if (!(pos < L - 1e-12)) break;
                double paso = L - pos;
                const bool otro = acabado;
                acabado = false;
                const double queda = g->suma[i + 1] - s;
                int tono;
                if (pasos >= BP_DASH_MAX_PASOS) { /* agotados: lo que queda de la arista, continuo */
                    tono = BP_GUION_TONOS;
                } else if (resto <= 0.0 && g->suma[i + 1] - g->suma[i] >= fino) { /* el tramo entero, aunque queden restos */
                    tono = (i & 1) == 0 ? BP_GUION_TONOS : 0;
                    fina = false;
                    acabado = queda <= paso;
                    if (acabado) {
                        paso = queda;
                        s = g->suma[i + 1];
                        if (s >= P) s = 0.0;
                        i = bp_guiones_tramo(g, s, i);
                        punto = line_cap != 0 && (i & 1) == 1 && g->suma[i - 1] == s;
                    } else {
                        s += paso;
                        acabado = s >= g->suma[i + 1];
                        if (acabado) i = bp_guiones_tramo(g, s < P ? s : (s = 0.0), i);
                    }
                } else {
                    if (resto <= 0.0) { /* otra ventana: el tono se decide por lo que hay en toda ella */
                        const double vueltas = floor((s + ventana) / P);
                        resto = ventana;
                        s_fin = s + ventana - vueltas * P;
                        if (!(s_fin >= 0.0 && s_fin < P)) s_fin = 0.0;
                        i_fin = bp_guiones_tramo(g, s_fin, i);
                        const double corte = vueltas * P + g->suma[i_fin] - s;
                        const bool cortada = g->suma[i_fin + 1] - g->suma[i_fin] >= fino && corte > 0.0 && corte < ventana;
                        if (cortada) { /* un tramo que se distingue empieza dentro: hasta él */
                            resto = corte;
                            s_fin = g->suma[i_fin];
                        }
                        if (line_cap != 0) {
                            tono_ventana = (i & 1) == 0 || vueltas > 0.0 || i_fin > i + (cortada ? 1 : 0) ? BP_GUION_TONOS : 0;
                        } else {
                            const double hasta_s = g->tinta[i] + ((i & 1) == 0 ? s - g->suma[i] : 0.0);
                            const double hasta_f = g->tinta[i_fin] + ((i_fin & 1) == 0 ? s_fin - g->suma[i_fin] : 0.0);
                            const double tinta = vueltas * g->tinta[g->n] + hasta_f - hasta_s;
                            if (!fina) debe = tinta_r = largo_r = 0.0;
                            tinta_r += tinta;
                            largo_r += resto;
                            debe += tinta - resto * tono_ventana / BP_GUION_TONOS;
                            /* El tono dura hasta que se aparta un cuarto de píxel. El siguiente es la media desde entonces:
                             * donde los guiones son uniformes, cada vez cambia menos y más tarde. */
                            if (!fina || !(fabs(debe) <= fino)) {
                                tono_ventana = (int)(bp_clampd(tinta_r / largo_r, 0.0, 1.0) * BP_GUION_TONOS + 0.5);
                                debe = tinta_r = largo_r = 0.0;
                            }
                            fina = true;
                        }
                    }
                    tono = tono_ventana;
                    if (resto <= paso) {
                        paso = resto;
                        resto = 0.0;
                        s = s_fin;
                        i = i_fin;
                    } else {
                        resto -= paso;
                        s = fmod(s + paso, P);
                    }
                }
                pasos++;
                if (tono > 0) {
                    const double t0 = pos / L, t1 = (pos + paso) / L;
                    const bp_pt a = {u0.x + dx * t0, u0.y + dy * t0}, b = {u0.x + dx * t1, u0.y + dy * t1};
                    const bool sigue = tono == previo, misma = sigue && pos > 0.0; /* mismo tono: el mismo trazo */
                    if (tono == BP_GUION_TONOS) {
                        if (misma) {
                            bp_mat_apply(ctm, b.x, b.y, &segs[len - 1].p1.x, &segs[len - 1].p1.y);
                            fus.fin = fus.fin == pos && (acabado || pos + paso < L - 1e-12) ? pos + paso : -INFINITY;
                        } else if (!guion_fundir(&fus, segs, len, ctm, b, pos, pos + paso, (sigue && !otro) || (!acabado && pos + paso >= L - 1e-12)) &&
                                   !bp_dash_poner(&segs, &len, &cap, ctm, a, b, sigue && !otro)) goto sin_memoria;
                    } else {
                        bp_path *r = &tonos[tono];
                        if (!sigue) bp_path_move(r, a.x, a.y);
                        if (misma && r->pt_len > 0) r->pts[r->pt_len - 1] = b;
                        else bp_path_line(r, b.x, b.y);
                    }
                }
                previo = tono;
                if (!(pos + paso > pos)) pasos = BP_DASH_MAX_PASOS; /* coordenadas tan grandes que el paso no las cambia */
                pos += paso;
            }
        }
    }
    *segs_out = segs;
    *len_out = len;
    return true;
sin_memoria:
    free(segs);
    return false;
}

#include "dibujo/kripta_trazo_area.inc" /* el relleno del contorno de un trazo, por área exacta */
#include "dibujo/kripta_trazo_diferido.inc"
#include "dibujo/kripta_trazo_elipse.inc" /* trazos con una CTM que deforma la pluma */
#include "dibujo/kripta_trazo_cobertura.inc" /* la cobertura de un trazo que no es opaco, para componerlo de una vez */
#include "dibujo/kripta_trazo_fino.inc" /* lo mismo con los de menos de un píxel, que son su área */

/* Pasa a *doblan, que hay que liberar, los segmentos de los guiones de varios tramos y deja al principio de segs los de
 * uno. Devuelve cuántos quedan. Si no hay ninguno, o no hay memoria, *doblan es NULL y segs no cambia. */
static int bp_guiones_apartar(bp_seg *segs, int num, bp_seg **doblan, int *num_doblan) {
    int siguen = 0, guiones = 0;
    for (int i = 0; i < num; i++) {
        siguen += segs[i].sigue;
        guiones += segs[i].sigue && !segs[i - 1].sigue;
    }
    *num_doblan = siguen + guiones;
    *doblan = siguen > 0 ? (bp_seg *)malloc((size_t)*num_doblan * sizeof(bp_seg)) : NULL;
    if (!*doblan) return num;
    int rectos = 0, k = 0;
    for (int i = 0; i < num; i++) {
        if (segs[i].sigue || (i + 1 < num && segs[i + 1].sigue)) (*doblan)[k++] = segs[i];
        else segs[rectos++] = segs[i];
    }
    return rectos;
}

/* ¿Cubre el guion de p0 a p1, él solo, toda la superficie de w x h? Entonces los demás no cambian nada. */
static bool guion_cubre_todo(bp_pt p0, bp_pt p1, double half_w, int line_cap, double w, double h) {
    const double dx = p1.x - p0.x, dy = p1.y - p0.y, len = hypot(dx, dy);
    if (!bp_finito(len) || (len < 1e-9 && line_cap != 1)) return false;
    const double ux = len < 1e-9 ? 1.0 : dx / len, uy = len < 1e-9 ? 0.0 : dy / len;
    const double r = half_w - 1.0 - 1e-14 * (fabs(p0.x) + fabs(p0.y) + fabs(p1.x) + fabs(p1.y)); /* con un píxel de margen */
    for (int k = 0; k < 4; k++) {
        const double x = (k & 1 ? w : 0.0) - p0.x, y = (k & 2 ? h : 0.0) - p0.y, t = x * ux + y * uy, v = fabs(y * ux - x * uy);
        const double fuera = fmax(fmax(-t, t - len), 0.0);
        if (line_cap == 1 ? !(hypot(fuera, v) <= r) : !(v <= r) || !(line_cap == 2 ? fuera <= r : t >= half_w - r && len - t >= half_w - r)) return false;
    }
    return true;
}

/* ¿Hay algún guion que no sea un punto? */
static bool bp_guiones_con_largo(const bp_seg *segs, int num) {
    for (int i = 0; i < num; i++) {
        if (segs[i].p0.x != segs[i].p1.x || segs[i].p0.y != segs[i].p1.y) return true;
    }
    return false;
}

/* ¿Son todos los tramos de path paralelos a los ejes del dispositivo y caen sus bordes en la rejilla de píxeles? Entonces cada
 * píxel está dentro o fuera, y basta con mirar los centros. El margen, dos centésimas de píxel, es lo que mueven un lado los
 * números de un PDF, que suelen llevar dos decimales. */
static bool bp_trazo_en_rejilla(const bp_path *path, bp_mat ctm, double half_w, int line_cap, int line_join) {
    const double doble = 2.0 * half_w;
    if (fabs(doble - floor(doble + 0.5)) > 0.02) return false;
    for (int i = 0; i < path->sub_len; i++) {
        const bp_subpath *sub = &path->subs[i];
        const int n = BP_SUB_COUNT(sub);
        const bool cerrado = BP_SUB_CLOSED(sub);
        /* un remate redondo, y las esquinas redondas o a bisel, tienen bordes que no son de la rejilla */
        if ((!cerrado && line_cap == 1) || (n > 2 && line_join != 0)) return false;
        const double sale = line_cap == 2 ? half_w : 0.0; /* lo que el remate cuadrado pasa del extremo */
        for (int k = cerrado ? 0 : 1; k < n; k++) {
            const bp_pt a = path->pts[sub->start + (k ? k : n) - 1], b = path->pts[sub->start + k];
            const double x = b.x - a.x, y = b.y - a.y;
            const bool vertical = fabs(ctm.a * x + ctm.c * y) <= 1e-6, horizontal = fabs(ctm.b * x + ctm.d * y) <= 1e-6;
            if (!vertical && !horizontal) return false;
            const double px = ctm.a * b.x + ctm.c * b.y + ctm.e, py = ctm.b * b.x + ctm.d * b.y + ctm.f;
            const double borde = (vertical ? px : py) - half_w;
            if (fabs(borde - floor(borde + 0.5)) > 0.02) return false;
            if (cerrado) continue;
            const double qx = ctm.a * a.x + ctm.c * a.y + ctm.e, qy = ctm.b * a.x + ctm.d * a.y + ctm.f;
            const double p = (vertical ? py : px) - sale, q = (vertical ? qy : qx) - sale; /* sumarlo da lo mismo: 2 half_w es entero */
            if ((k == n - 1 && fabs(p - floor(p + 0.5)) > 0.02) || (k == 1 && fabs(q - floor(q + 0.5)) > 0.02)) return false;
        }
    }
    return true;
}

/* ¿Sale a cuenta pintar path por área? En cada fila se ordenan y suman las aristas que la cruzan una vez por franja, y hay una
 * franja más que vértices, hasta 9; por punto de la ruta salen unas dos aristas y cuatro vértices. El trabajo es la suma de
 * aristas por franjas en las 2048 filas seguidas que más piden, que es más de lo que suele medir una superficie, y a 50 ns
 * por unidad TRAZO_AREA_TRABAJO son dos décimas de segundo. Un trazo normal queda muy por debajo (una trama de 700 rectas que
 * cruzan la página pide 1,5 millones); 100.000 tramos al azar que la cruzan, mil: 13 s, que por tramos son menos de uno.
 * Se cuenta con el trazo entero, no con lo que se ve, para que la ruta no cambie con la ventana.
 * En un trazo ancho de tramos cortos, cada tramo es un rectángulo tan alto como el grosor, no como el tramo: con margen (medio
 * grosor, en píxeles) se cuentan esas filas de más, con un tope TRAZO_AREA_ANCHO veces mayor. */
#define TRAZO_AREA_TRABAJO 4194304.0
#define TRAZO_AREA_ANCHO 16.0
enum { TRAZO_AREA_FILAS = 2048, TRAZO_AREA_CAJAS = 1024 };

static inline int trazo_area_caja(double y, double y0, double filas) {
    return (int)bp_clampd((y - y0) / filas, 0.0, TRAZO_AREA_CAJAS - 1);
}

static bool bp_trazo_area_cabe(const bp_path *path, bp_mat ctm, double margen) {
    if (margen > 1.0 && !bp_trazo_area_cabe(path, ctm, 0.0)) return false;
    if (!(margen > 1.0)) margen = 0.0;
    const double tope = margen > 0.0 ? TRAZO_AREA_TRABAJO * TRAZO_AREA_ANCHO : TRAZO_AREA_TRABAJO;
    if ((double)path->pt_len * 2.0 * 9.0 * (TRAZO_AREA_FILAS + 2) <= TRAZO_AREA_TRABAJO) return true;
    double y0 = 1e300, y1 = -1e300;
    for (int i = 0; i < path->pt_len; i++) {
        const double y = ctm.b * path->pts[i].x + ctm.d * path->pts[i].y;
        y0 = fmin(y0, y);
        y1 = fmax(y1, y);
    }
    y0 -= margen;
    y1 += margen;
    /* El alto, en cajas de una fila o más: vértices en cada una y tramos que empiezan (menos los que han acabado). */
    int vertices[TRAZO_AREA_CAJAS] = {0}, tramos[TRAZO_AREA_CAJAS + 1] = {0};
    const double filas = fmax((y1 - y0) / TRAZO_AREA_CAJAS, 1.0);
    for (int i = 0; i < path->sub_len; i++) {
        const bp_subpath *sub = &path->subs[i];
        const int n = BP_SUB_COUNT(sub);
        double xa = 0.0, ya = 0.0;
        for (int k = 0; k < n + (BP_SUB_CLOSED(sub) ? 1 : 0); k++) {
            const bp_pt p = path->pts[sub->start + (k < n ? k : 0)];
            const double x = ctm.a * p.x + ctm.c * p.y, y = ctm.b * p.x + ctm.d * p.y;
            double e = 0.0; /* lo que el rectángulo del tramo sube y baja de sus dos puntos */
            if (margen > 0.0 && k > 0) {
                const double largo = hypot(x - xa, y - ya);
                e = largo > 0.0 ? margen * fabs(x - xa) / largo : 0.0;
            }
            if (k < n) vertices[trazo_area_caja(y, y0, filas)]++;
            if (k > 0) {
                tramos[trazo_area_caja(fmin(y, ya) - e, y0, filas)]++;
                tramos[trazo_area_caja(fmax(y, ya) + e, y0, filas) + 1]--;
            }
            xa = x;
            ya = y;
        }
    }
    const int cajas = (int)fmax(TRAZO_AREA_FILAS / filas, 1.0);
    const double alto = fmin(filas, TRAZO_AREA_FILAS);
    double pide[TRAZO_AREA_CAJAS], suma = 0.0;
    int activos = 0;
    for (int c = 0; c < TRAZO_AREA_CAJAS; c++) {
        activos += tramos[c];
        pide[c] = alto * 2.0 * activos * (1.0 + fmin(4.0 * vertices[c] / filas, 8.0));
        suma += pide[c] - (c >= cajas ? pide[c - cajas] : 0.0);
        if (suma > tope) return false;
    }
    return true;
}

/* Una línea de miles de puntos más juntos que un píxel (una curva muestreada de más, una gráfica) pinta lo mismo sin casi todos
 * ellos, y con un trazo ancho cada uno es un rectángulo que cruza todas las filas del grosor. En out, el subtrayecto con los que
 * se notan: ninguno de los que faltan se aparta TRAZO_JUNTOS píxeles de la cuerda que lo sustituye, y la dirección de la línea,
 * medida cada cuarto de píxel, no gira en cada cuerda más de lo que movería el borde, a h píxeles, eso mismo. El primer
 * tramo y el último, que orientan los extremos, quedan como están. Donde la línea da la vuelta poco a poco en menos de un píxel,
 * se dejan todos los de alrededor: en una sola esquina, la unión sería otra (un inglete, por ejemplo). Se cuenta desde el primer
 * punto, para que dé igual la ventana. */
#define TRAZO_JUNTOS (1.0 / 256.0)
static void trazo_sin_juntos_uno(const bp_path *path, const bp_subpath *sub, bp_mat ctm, double h, uint8_t *queda, bp_path *out) {
    const bp_pt *p = path->pts + sub->start;
    const int n = BP_SUB_COUNT(sub);
    const bool cerrado = BP_SUB_CLOSED(sub);
    const double giro = fmin(sqrt(8.0 * TRAZO_JUNTOS / fmax(h, 1.0)), 0.5), tan_giro = tan(0.5 * giro);
    bp_path_move(out, p[0].x, p[0].y);
    if (n < 16) {
        for (int i = 1; i < n; i++) bp_path_line(out, p[i].x, p[i].y);
        if (cerrado) bp_path_close(out);
        return;
    }
#define TRAZO_PUNTO(q) (bp_pt){ctm.a * ((q).x - p[0].x) + ctm.c * ((q).y - p[0].y), ctm.b * ((q).x - p[0].x) + ctm.d * ((q).y - p[0].y)}
    memset(queda, 0, (size_t)n);
    queda[0] = queda[1] = queda[n - 2] = queda[n - 1] = 1;
    int a = 1; /* el último que ha quedado */
    while (a < n - 2) {
        const bp_pt o = TRAZO_PUNTO(p[a]);
        bp_pt antes = o, izq = {0.0, 0.0}, der = {0.0, 0.0}; /* de dónde sale la medida de la dirección, y los lados del cono */
        bp_pt giros[2] = {{0.0, 0.0}, {0.0, 0.0}};           /* las direcciones medidas más a un lado y más al otro */
        bool cono = false, medida = false;
        double lejos = 0.0;
        int b = a + 1, vale = a + 1;
        for (; b <= n - 2; b++) {
            const bp_pt q = TRAZO_PUNTO(p[b]);
            const bp_pt v = {q.x - o.x, q.y - o.y};
            const double d = hypot(v.x, v.y);
            if (d < lejos - TRAZO_JUNTOS) break; /* vuelve hacia atrás */
            lejos = fmax(lejos, d);
            if (cono && (izq.x * v.y - izq.y * v.x > 0.0 || der.x * v.y - der.y * v.x < 0.0)) break;
            const bp_pt u = {q.x - antes.x, q.y - antes.y};
            if (hypot(u.x, u.y) >= 0.25) { /* otra medida de la dirección */
                if (!medida || giros[0].x * u.y - giros[0].y * u.x > 0.0) giros[0] = u;
                if (!medida || giros[1].x * u.y - giros[1].y * u.x < 0.0) giros[1] = u;
                medida = true;
                antes = q;
            }
            bool recta = true;
            for (int k = 0; k < 2 && medida; k++) {
                const double e = giros[k].x * v.x + giros[k].y * v.y;
                recta = recta && e > 0.0 && fabs(giros[k].x * v.y - giros[k].y * v.x) <= tan_giro * e;
            }
            if (!recta) break;
            vale = b;
            if (d > TRAZO_JUNTOS) { /* la cuerda pasa a menos de TRAZO_JUNTOS de este punto */
                const double s = TRAZO_JUNTOS / d, c = sqrt(1.0 - s * s);
                const bp_pt i = {c * v.x - s * v.y, s * v.x + c * v.y}, r = {c * v.x + s * v.y, -s * v.x + c * v.y};
                if (!cono || i.x * izq.y - i.y * izq.x > 0.0) izq = i;
                if (!cono || r.x * der.y - r.y * der.x < 0.0) der = r;
                cono = true;
            }
        }
        a = vale;
        queda[a] = 1;
    }
    for (int i = 0, j = 1; j < n - 1; ) { /* i, j y k, tres seguidos de los que quedan */
        int k = j + 1;
        while (!(queda[k] & 1)) k++;
        const bp_pt o = TRAZO_PUNTO(p[j]), x = TRAZO_PUNTO(p[i]), y = TRAZO_PUNTO(p[k]);
        const bp_pt u = {o.x - x.x, o.y - x.y}, v = {y.x - o.x, y.y - o.y};
        if (k - i > 2 && fabs(atan2(u.x * v.y - u.y * v.x, u.x * v.x + u.y * v.y)) > 1.5 * giro) {
            for (int paso = -1; paso <= 1; paso += 2) {
                for (int m = j + paso; m > i && m < k; m += paso) {
                    const bp_pt q = TRAZO_PUNTO(p[m]);
                    queda[m] |= 2;
                    if (hypot(q.x - o.x, q.y - o.y) > 0.5) break;
                }
            }
        }
        i = j;
        j = k;
    }
#undef TRAZO_PUNTO
    for (int i = 1; i < n; i++) {
        if (queda[i]) bp_path_line(out, p[i].x, p[i].y);
    }
    if (cerrado) bp_path_close(out);
}

/* path sin los puntos que no se notan, si con eso queda en menos de la mitad; si no, el mismo. */
static const bp_path *trazo_sin_juntos(const bp_path *path, bp_mat ctm, double line_width, bp_path *out) {
    if (path->pt_len < 1024) return path;
    const double h = line_width < 0.0 ? -0.5 * line_width : 0.5 * line_width * fmax(hypot(ctm.a, ctm.b), hypot(ctm.c, ctm.d));
    uint8_t *queda = (uint8_t *)malloc((size_t)path->pt_len);
    if (!queda) return path;
    for (int i = 0; i < path->sub_len && out->pt_len <= path->pt_len / 2; i++) {
        if (BP_SUB_COUNT(&path->subs[i]) > 0) trazo_sin_juntos_uno(path, &path->subs[i], ctm, h, queda, out);
    }
    free(queda);
    return out->pt_len > 0 && out->pt_len <= path->pt_len / 2 ? out : path;
}

/* ¿Tiene path algún subtrayecto abierto de más de un tramo? No se mira si sus extremos se ven: la ruta de un trazo depende
 * solo del trazo, para que salga igual entero, por bandas y en cualquier ventana. */
static bool bp_trazo_con_extremos(const bp_path *path) {
    for (int i = 0; i < path->sub_len; i++) {
        if (!BP_SUB_CLOSED(&path->subs[i]) && BP_SUB_COUNT(&path->subs[i]) >= 3) return true;
    }
    return false;
}

/* ¿Tiene el patrón algún guion o hueco de menos de un píxel? Entonces un píxel toca varios guiones y lo que lleva es la
 * suma de sus partes: ni el centro del píxel ni un guion solo la dan. Los de un píxel justo, con el redondeo de los números del
 * PDF, no cuentan; los guiones de longitud 0, sin remate, tampoco: no pintan nada, y sus dos huecos son uno. */
static bool bp_guiones_finos(const double *dash_arr, int dash_len, const bp_guiones_largo *largo, double scale) {
    const int n = largo ? largo->n : dash_len;
    for (int i = 0; i < n; i++) {
        const double l = largo ? largo->suma[i + 1] - largo->suma[i] : dash_arr[i];
        if (l * scale < 0.98 && !(l < 1e-9 && n % 2 == 0 && i % 2 == 0)) return true;
    }
    return false;
}

/* La parte del patrón que son guiones, y lo que mide. */
static double bp_guiones_parte(const double *dash_arr, int dash_len, const bp_guiones_largo *largo, double *periodo) {
    double suma = 0.0, tinta = 0.0;
    if (largo) {
        suma = largo->suma[largo->n];
        tinta = largo->tinta[largo->n];
    } else {
        for (int i = 0; i < dash_len; i++) {
            suma += fmax(dash_arr[i], 0.0);
            if ((i & 1) == 0) tinta += fmax(dash_arr[i], 0.0);
        }
        if (dash_len % 2 == 1) tinta = 0.5 * suma; /* los de una vuelta son los huecos de la otra */
    }
    *periodo = suma;
    return suma > 0.0 ? tinta / suma : 1.0;
}

/* Guiones por filas que se pintan por área, como mucho: a unos 3 us, una décima de segundo. Con más, el camino de siempre. */
#define GUIONES_AREA_TRABAJO 32768.0
#define GUIONES_AREA_PAGINA  4194304.0 /* entre todos los de la página: unos segundos */

_Thread_local bp_cupo_pagina bp_cupo;

/* ¿Queda sitio en la página para pintar por área n guiones por filas? */
static bool guiones_area_caben(double n) {
    if (bp_cupo.guiones + n <= GUIONES_AREA_PAGINA) {
        bp_cupo.guiones += n;
        return true;
    }
    bp_cupo.usos++; /* lo que se guarde sin ellos es solo de esta página */
    return false;
}

/* ¿Va por su área exacta un trazo continuo de menos de dos píxeles? Por tramos (raster_aa_segment), uno de menos de un píxel se
 * pinta de un píxel de ancho con la opacidad por su grosor, y uno algo mayor pierde los picos: la tinta es la suya, pero no cae
 * donde le toca. Solo en la página: la textura de un formulario se vuelve a leer, y ahí conviene el borde ancho, salvo que lleve un téxel
 * por píxel, que es del tamaño de la página y se copia (bp_trazo_en_textura). Van así las rectas
 * sueltas, que cuestan lo mismo de las dos formas, y dentro de las hojas directas (bp_form_hoja_directa), que son pocas, también
 * los demás: montar el contorno de los miles de polilíneas de un plano cuesta más que todo lo otro. */
#define TRAZO_FINO_PUNTOS 16384
static bool bp_trazo_fino_por_area(const bp_path *path, bp_mat ctm, double half_w, const bp_surface *surf) {
    return half_w < 1.0 && surf->muestras < 0.0f && path->pt_len <= TRAZO_FINO_PUNTOS && bp_trazo_area_cabe(path, ctm, 0.0);
}

/* Si ese trazo es una recta suelta: sus extremos y su medio grosor, en el dispositivo. Su contorno es un rectángulo, y
 * recta_area_pintar da la misma área sin montarlo; en dibujos técnicos, casi todos son así. Un remate redondo de medio píxel de
 * radio o menos cuenta como el rectángulo de su misma área: a esa escala solo mueve unas centésimas de un píxel a otro. */
static bool bp_trazo_recta_fina(const bp_path *path, bp_mat ctm, double ancho, int line_cap, const bp_surface *surf, bp_pt *p0,
                                bp_pt *p1, double *medio) {
    if (bp_trazo_en_textura(surf) || path->sub_len != 1 || BP_SUB_CLOSED(&path->subs[0]) || BP_SUB_COUNT(&path->subs[0]) != 2) return false;
    if (bp_trazo_deformado(ctm, ancho, 0.0f)) return false;
    const bp_pt a = path->pts[path->subs[0].start], b = path->pts[path->subs[0].start + 1];
    bp_mat_apply(ctm, a.x, a.y, &p0->x, &p0->y);
    bp_mat_apply(ctm, b.x, b.y, &p1->x, &p1->y);
    *medio = 0.5 * ancho * bp_mat_scale(ctm);
    if (line_cap == 1) {
        if (*medio > 0.5 + 1e-9) return false; /* grosor 0 da medio píxel, salvo el redondeo de la escala */
        const double x = p1->x - p0->x, y = p1->y - p0->y, l = sqrt(x * x + y * y);
        if (!(l >= 1e-9)) return false;
        const double k = 0.25 * M_PI * *medio / l;
        *p0 = (bp_pt){p0->x - x * k, p0->y - y * k};
        *p1 = (bp_pt){p1->x + x * k, p1->y + y * k};
        line_cap = 0;
    }
    line_cap = recta_area_remate(p0, p1, *medio, line_cap); /* mueve los extremos */
    return *medio > 0.0 && recta_area_vale(*p0, *p1, *medio, line_cap, 0.0);
}

/* Las filas [y0, y1) de esa recta. Si va por un eje, que es lo normal, la parte de cada píxel es el producto de lo que cubre en cada
 * uno. */
static void recta_fina_pintar(bp_surface *surf, const uint8_t *clip_mask, bp_pt p0, bp_pt p1, double medio, int y0, int y1, float r,
                              float g, float b, float a, bp_blend_mode bm) {
    const bool vertical = p0.x == p1.x;
    if (!vertical && p0.y != p1.y) {
        recta_area_pintar(surf, clip_mask, p0, p1, medio, y0, y1, r, g, b, a, bm, false);
        return;
    }
    const double w = (double)surf->w, mx = vertical ? medio : 0.0, my = vertical ? 0.0 : medio;
    const double xa = bp_clampd(fmin(p0.x, p1.x) - mx, 0.0, w), xb = bp_clampd(fmax(p0.x, p1.x) + mx, 0.0, w);
    const double ya = fmax(fmin(p0.y, p1.y) - my, (double)y0), yb = fmin(fmax(p0.y, p1.y) + my, (double)y1);
    if (!(xb > xa) || !(yb > ya)) return;
    const int c0 = (int)xa, c1 = (int)ceil(xb), f1 = (int)ceil(yb);
    const int s0 = (double)c0 < xa ? c0 + 1 : c0, s1 = (int)xb; /* las columnas enteras */
    for (int y = (int)ya; y < f1; y++) {
        const double alto = fmin(yb, (double)y + 1.0) - fmax(ya, (double)y);
        if (alto <= RECTA_AREA_NADA) continue;
        for (int x = c0; x < c1; x++) {
            if (x == s0 && s1 - s0 > 1) {
                recta_area_tramo(surf, clip_mask, y, s0, s1, r, g, b, alto >= 1.0 - RECTA_AREA_NADA ? a : a * (float)alto, bm, false);
                x = s1 - 1;
                continue;
            }
            const double cob = alto * (fmin(xb, (double)x + 1.0) - fmax(xa, (double)x));
            if (cob > RECTA_AREA_NADA) {
                stroke_put_px(surf, clip_mask, NULL, 0, 0, 0, x, y, cob >= 1.0 - RECTA_AREA_NADA ? 1.0f : (float)cob, r, g, b, a, bm);
            }
        }
    }
}

/* Los picos de la línea más fina: las esquinas rectas llevan su punta, y las agudas no. Por tramos, como va casi siempre, no tiene
 * uniones, y con el inglete de los demás saldría de ella una raya de varios píxeles según el camino. */
#define TRAZO_MINIMO_INGLETE 1.5

static void trazo_pintar(const bp_path *path, bp_mat ctm,
                         double line_width, int line_cap, int line_join, double miter_limit,
                         const double *dash_arr, int dash_len, double dash_phase, const bp_guiones_largo *largo,
                         float r, float g, float b, float a, bp_blend_mode bm,
                         const uint8_t *clip_mask, bp_surface *surf, int num_threads) {
    if (!path || path->sub_len == 0 || !surf || !surf->rgba ||
        surf->w <= 0 || surf->h <= 0 || a <= 1e-7f) {
        return;
    }

    double scale = bp_mat_scale(ctm);
    if (scale < 1e-12) scale = 1e-12;
    if (miter_limit <= 0.0) miter_limit = 10.0;

    const bool elipse = bp_trazo_deformado(ctm, line_width, surf->muestras);
    const double pedido = line_width;
    line_width = bp_trazo_ancho(line_width, ctm, surf->muestras);
    double lw_px = (line_width <= 0.0) ? 1.0 : (line_width * scale);
    double eff_w = (lw_px < 1.0) ? 1.0 : lw_px;
    float eff_a = (lw_px < 1.0 && !elipse) ? (a * (float)bp_clampd(lw_px, 0.0, 1.0)) : a;
    if (eff_a <= 1e-6f) return;

    double half_w = 0.5 * eff_w;
    /* Para trazo_elipse_pintar: la línea más fina, en píxeles y con signo menos. */
    const bool minima = pedido <= 0.0;
    const double pluma = minima ? -eff_w : line_width;
    if (minima) miter_limit = fmin(miter_limit, TRAZO_MINIMO_INGLETE);
    float punto_a = a;
    const bool fino = lw_px < 1.0 && surf->muestras > 1.0f;

    double tono;
    int eff_dash_len = largo ? (bp_guion_efectivo_largo(largo, scale, lw_px, line_cap, &tono) ? dash_len : 0)
                             : bp_guion_efectivo(dash_arr, dash_len, scale, lw_px, line_cap, &tono);
    eff_a *= (float)tono;
    punto_a *= (float)tono;
    if (eff_a <= 1e-6f) return;
    stroke_puntos pt;
    stroke_puntos_de(&pt, ctm, line_width, lw_px, line_cap, line_join, punto_a);

    bp_seg *dash_segs = NULL;
    int num_dash_segs = 0;
    if (eff_dash_len > 0) {
        const guion_fusion fus = guion_fusion_de(ctm, minima ? 0.0 : line_width, lw_px, elipse, line_cap);
        const double margen = elipse ? trazo_elipse_margen(ctm, line_width, line_join, miter_limit) : 2.0 * half_w + 2.0;
        if (largo) {
            bp_path tonos[BP_GUION_TONOS];
            for (int k = 0; k < BP_GUION_TONOS; k++) bp_path_init(&tonos[k]);
            if (bp_guiones_largo_tender(path, ctm, largo, dash_phase, scale, line_cap, line_width, fus, surf->w, surf->h, margen,
                                        &dash_segs, &num_dash_segs, tonos)) {
                int partes = num_dash_segs;
                for (int k = 1; k < BP_GUION_TONOS; k++) partes += tonos[k].sub_len;
                const int union_ = partes > 1 ? 2 : line_join; /* las otras sobresalen y pisarían la parte de al lado */
                for (int k = 1; k < BP_GUION_TONOS; k++) {
                    for (int i = 0; i < tonos[k].sub_len; i++) { /* uno a uno: el trazo entero compondría la caja de todos */
                        bp_subpath sub = tonos[k].subs[i];
                        bp_path tramo = tonos[k];
                        tramo.pts += sub.start;
                        tramo.pt_len = BP_SUB_COUNT(&sub);
                        sub.start = 0;
                        tramo.subs = &sub;
                        tramo.sub_len = 1;
                        trazo_pintar(&tramo, ctm, pedido, 0, union_, miter_limit, NULL, 0, 0.0, NULL, r, g, b,
                                     a * (float)k / (float)BP_GUION_TONOS, bm, clip_mask, surf, num_threads);
                    }
                }
            }
            for (int k = 0; k < BP_GUION_TONOS; k++) bp_path_free(&tonos[k]);
        } else {
            dash_segs = expand_dashed_segments(path, ctm, dash_arr, eff_dash_len, dash_phase, line_cap, line_width, fus,
                                               surf->w, surf->h, margen, &num_dash_segs);
        }
        if (!dash_segs || num_dash_segs == 0) {
            free(dash_segs);
            return;
        }
        for (int i = 0; i < num_dash_segs && !elipse && half_w > 4.0; i++) {
            const bool dobla = dash_segs[i].sigue || (i + 1 < num_dash_segs && dash_segs[i + 1].sigue); /* en el vértice no hay remate */
            if (!guion_cubre_todo(dash_segs[i].p0, dash_segs[i].p1, half_w, dobla ? 0 : line_cap, surf->w, surf->h)) continue;
            if (!trazo_no_captura()) raster_solid_rect(surf, clip_mask, NULL, 0, 0, 0, 0.0, 0.0, surf->w, surf->h, 0, surf->h, r, g, b, eff_a, bm);
            free(dash_segs);
            return;
        }
    }

    bool finos = dash_segs && line_cap == 0 && bp_guiones_finos(dash_arr, dash_len, largo, scale);
    const double filas = finos ? (double)num_dash_segs * fmin(2.0 * half_w + 2.0, surf->h) : 0.0;
    const bool muchos = filas > GUIONES_AREA_TRABAJO, agotados = finos && !muchos && !guiones_area_caben(filas);
    if (muchos || agotados) {
        finos = false;
        double periodo;
        const double parte = bp_guiones_parte(dash_arr, dash_len, largo, &periodo);
        if (agotados || periodo * scale < 1.0) { /* demasiados: su tono, que es la media de cada píxel */
            free(dash_segs);
            trazo_pintar(path, ctm, pedido, line_cap, line_join, miter_limit, NULL, 0, 0.0, NULL, r, g, b, a * (float)parte, bm,
                         clip_mask, surf, num_threads);
            return;
        }
    }

    if (elipse) {
        trazo_elipse_pintar(path, dash_segs, num_dash_segs, ctm, pluma, line_cap, line_join, miter_limit,
                            r, g, b, eff_a, bm, clip_mask, surf, num_threads, finos ? AREA_CORTES_GUIONES : 0);
        free(dash_segs);
        return;
    }

    /* Los finos comparten píxeles: cada uno solo mira su parte, y compuestos por separado no suman. */
    if (finos ||
        (dash_segs && num_dash_segs > 1 &&
         bp_guiones_se_componen(path, dash_arr, eff_dash_len, largo, scale, half_w, line_cap, punto_a, bm))) {
        if (trazo_cap && lw_px < 1.0 && num_dash_segs <= TRAZO_TRAMOS) {
            const stroke_path_task t = {.path = path, .segs = dash_segs, .num_segs = num_dash_segs, .ctm = ctm, .half_w = lw_px, .line_cap = line_cap,
                                        .surf = surf, .r = r, .g = g, .b = b, .eff_a = punto_a, .bm = bm, .pt = &pt};
            trazo_capturar_tramos(&t, dash_segs, true, 3.0);
            return;
        }
        if (!(lw_px < 1.0) || !(trazo_no_captura() || trazo_fino_pintar(path, dash_segs, num_dash_segs, ctm, lw_px, line_cap, &pt, r, g, b, punto_a, bm, clip_mask,
                                                                         surf, 0, surf->h, num_threads))) {
            trazo_elipse_pintar(path, dash_segs, num_dash_segs, ctm, minima ? pluma : fmax(line_width, 1.0 / scale), line_cap, line_join, miter_limit,
                                r, g, b, eff_a, bm, clip_mask, surf, num_threads, finos ? AREA_CORTES_GUIONES : half_w <= 1.0 ? AREA_CORTES : 0);
        }
        free(dash_segs);
        return;
    }
    if (dash_segs && half_w > 1.0) {
        if (line_cap == 1 && num_dash_segs <= GUIONES_RECTA_AREA && bp_guiones_con_largo(dash_segs, num_dash_segs)) {
            /* Con remate redondo, el contorno de todos por su área. Los puntos solos siguen con stroke_punto. */
            trazo_elipse_pintar(path, dash_segs, num_dash_segs, ctm, pluma, line_cap, line_join, miter_limit,
                                r, g, b, eff_a, bm, clip_mask, surf, num_threads, AREA_CORTES);
            free(dash_segs);
            return;
        }
        /* Los guiones que doblan un vértice llevan en él la unión de /LJ, y los remates solo en sus extremos (ISO 32000-1,
         * 8.4.3.6): se rellena su contorno. Los rectos se quedan en la lista. */
        bp_seg *doblan = NULL;
        int num_doblan = 0;
        const int rectos = bp_guiones_apartar(dash_segs, num_dash_segs, &doblan, &num_doblan);
        if (doblan) {
            trazo_elipse_pintar(path, doblan, num_doblan, ctm, pluma, line_cap, line_join, miter_limit,
                                r, g, b, eff_a, bm, clip_mask, surf, num_threads,
                                num_doblan <= GUIONES_RECTA_AREA ? AREA_CORTES : 0);
            free(doblan);
            num_dash_segs = rectos;
            if (rectos == 0) {
                free(dash_segs);
                return;
            }
        }
    }

    if (!dash_segs && half_w < 1.0 && !stroke_solo_puntos(&pt, path)) {
        const double ancho = line_width > 0.0 ? line_width : 1.0 / scale;
        bp_pt p0, p1;
        double medio;
        if (bp_trazo_recta_fina(path, ctm, ancho, line_cap, surf, &p0, &p1, &medio)) {
            if (!trazo_no_captura()) recta_fina_pintar(surf, clip_mask, p0, p1, medio, 0, surf->h, r, g, b, punto_a, bm);
            return;
        }
    }
    if (!dash_segs && !stroke_solo_puntos(&pt, path) && bp_trazo_fino_por_area(path, ctm, half_w, surf)) {
        trazo_elipse_pintar(path, NULL, 0, ctm, pluma, line_cap, line_join, miter_limit,
                            r, g, b, punto_a, bm, clip_mask, surf, num_threads, AREA_CORTES);
        return;
    }

    /* Fast path for single open straight segment (cannot self-overlap: zero allocation!) */
    if (!dash_segs && path->sub_len == 1 && !BP_SUB_CLOSED(&path->subs[0]) && BP_SUB_COUNT(&path->subs[0]) == 2) {
        bp_pt sp0 = path->pts[path->subs[0].start];
        bp_pt sp1 = path->pts[path->subs[0].start + 1];
        bp_pt p0, p1;
        bp_mat_apply(ctm, sp0.x, sp0.y, &p0.x, &p0.y);
        bp_mat_apply(ctm, sp1.x, sp1.y, &p1.x, &p1.y);
        if (stroke_es_punto(&pt, path, &path->subs[0])) {
            if (line_cap == 1 && trazo_cap) trazo_capturar_punto(surf, &pt, p0, half_w, r, g, b, eff_a, bm);
            else if (line_cap == 1) stroke_punto(&pt, surf, clip_mask, p0, half_w, 0, surf->h, r, g, b, eff_a, bm);
            return;
        }
        bp_pt q0 = p0, q1 = p1;
        const int cap = recta_area_remate(&q0, &q1, half_w, line_cap);
        if (recta_area_vale(q0, q1, half_w, cap, 1.0)) {
            if (trazo_cap) trazo_capturar_recta(surf, q0, q1, half_w, r, g, b, eff_a, bm);
            else recta_area_pintar(surf, clip_mask, q0, q1, half_w, 0, surf->h, r, g, b, eff_a, bm, false);
            return;
        }
        if (line_cap == 1 && half_w >= 1.0) { /* con remate redondo, su contorno */
            trazo_elipse_pintar(path, NULL, 0, ctm, pluma, line_cap, line_join, miter_limit,
                                r, g, b, eff_a, bm, clip_mask, surf, num_threads, AREA_CORTES);
            return;
        }
        if (trazo_cap) { /* como un guion suelto */
            bp_seg *uno = (bp_seg *)malloc(sizeof(*uno));
            if (!uno) {
                trazo_cap->no = true;
                return;
            }
            *uno = (bp_seg){p0, p1, false};
            const stroke_path_task t = {path, uno, 1, ctm, half_w, fino, line_cap, line_join, miter_limit, surf, NULL, r, g, b, eff_a, bm, 0, 0, &pt, NULL, 0};
            trazo_capturar_tramos(&t, uno, false, stroke_pad(&t));
            return;
        }
        raster_aa_segment(surf, clip_mask, NULL, 0, 0, 0,
                          p0, p1, half_w, fino, line_cap, 0, surf->h,
                          r, g, b, eff_a, bm);
        return;
    }

    bp_path sin_juntos;
    bp_path_init(&sin_juntos);
    const bp_path *contorno = !dash_segs && half_w >= 1.0 ? trazo_sin_juntos(path, ctm, pluma, &sin_juntos) : path;
    if (!dash_segs && half_w >= 1.0 && !(half_w > 1.0 && bp_trazo_en_rejilla(path, ctm, half_w, line_cap, line_join)) &&
        !stroke_solo_puntos(&pt, path) && bp_trazo_area_cabe(contorno, ctm, half_w)) {
        /* El trazo es el relleno de su contorno: los bordes llevan la cobertura de su área, como los de
         * cualquier relleno, y sus tramos y uniones se componen de una vez (ISO 32000-1, 8.5.3.2 y 11.7.4.4). */
        trazo_elipse_pintar(contorno, NULL, 0, ctm, pluma, line_cap, line_join, miter_limit,
                            r, g, b, eff_a, bm, clip_mask, surf, num_threads, AREA_CORTES);
        bp_path_free(&sin_juntos);
        return;
    }

    if (!dash_segs && line_join == 1 && line_cap != 1 && half_w > 1.0 && bp_trazo_con_extremos(path)) {
        /* Con unión redonda, los tramos llevan un círculo en cada punto, que en un extremo sin remate redondo sobresale del
         * corte (ISO 32000-1, 8.4.3.3): se rellena el contorno. */
        trazo_elipse_pintar(contorno, NULL, 0, ctm, pluma, line_cap, line_join, miter_limit,
                            r, g, b, eff_a, bm, clip_mask, surf, num_threads, 0);
        bp_path_free(&sin_juntos);
        return;
    }
    bp_path_free(&sin_juntos);

    bool single_pt = (path->sub_len == 1 && BP_SUB_COUNT(&path->subs[0]) <= 1);

    /* Un trazo es un solo objeto (ISO 32000-1, 8.5.3.1 y 11.7.4.4): si es translúcido o lleva otro modo de fusión, lo que
     * sus tramos, uniones y remates se pisan no se compone dos veces. Se junta la cobertura de todos y se compone una vez,
     * tenga los puntos que tenga. Cuenta la opacidad del trazo, no la que se le quita por medir menos de un píxel. */
    if (!dash_segs && lw_px < 1.0) {
        const bool junto = trazo_fino_junto(path, punto_a, bm);
        if (junto && trazo_cap && path->pt_len <= TRAZO_TRAMOS) {
            const stroke_path_task t = {.path = path, .ctm = ctm, .half_w = lw_px, .line_cap = line_cap, .surf = surf, .r = r, .g = g, .b = b,
                                        .eff_a = punto_a, .bm = bm, .pt = &pt};
            trazo_capturar_tramos(&t, NULL, true, 3.0);
            return;
        }
        if (junto && (trazo_no_captura() || trazo_fino_pintar(path, NULL, 0, ctm, lw_px, line_cap, &pt, r, g, b, punto_a, bm, clip_mask, surf, 0, surf->h, num_threads))) {
            return;
        }
    } else if (!dash_segs && !single_pt && (punto_a < 0.999f || bm != BP_BM_NORMAL)) {
        if (half_w <= 1.0 && bp_trazo_area_cabe(path, ctm, 0.0)) { /* su contorno, con las uniones y los extremos que le tocan */
            trazo_elipse_pintar(path, NULL, 0, ctm, minima ? pluma : eff_w / scale, line_cap, line_join, miter_limit,
                                r, g, b, eff_a, bm, clip_mask, surf, num_threads, AREA_CORTES);
            return;
        }
        if (trazo_no_captura() || trazo_cobertura_pintar(path, ctm, half_w, fino, line_cap, line_join, miter_limit, r, g, b, eff_a, bm, clip_mask, surf,
                                   num_threads)) return;
    }

    if (trazo_cap && (dash_segs ? num_dash_segs : path->pt_len) > TRAZO_TRAMOS) {
        trazo_cap->no = true;
        free(dash_segs);
        return;
    }
    if (trazo_cap) {
        const stroke_path_task t = {path, dash_segs, num_dash_segs, ctm, half_w, fino, line_cap, line_join, miter_limit,
                                    surf, NULL, r, g, b, eff_a, bm, 0, 0, &pt, NULL, 0};
        trazo_capturar_tramos(&t, dash_segs, false, stroke_pad(&t));
        return;
    }
    int h = surf->h;
    int nt = num_threads > 1 ? num_threads : 1;
    bool many = dash_segs ? (num_dash_segs >= 512)
                          : (path->sub_len >= 512 || path->pt_len >= 2048);
    if (!many || h < 32) nt = 1;
    if (nt > h) nt = h;
    if (nt > 64) nt = 64;

    {
        stroke_path_task t = {
            path, dash_segs, num_dash_segs, ctm,
            half_w, fino, line_cap, line_join, miter_limit,
            surf, clip_mask, r, g, b, eff_a, bm, 0, h, &pt, NULL, 0
        };
        if (nt > 1 && !dash_segs && trazo_bandas_todo(&t, nt)) return;
        if (nt == 1) stroke_path_worker(&t);
    }
    if (nt > 1) {
        stroke_path_task tasks[64];
        for (int i = 0; i < nt; i++) {
            int y0 = (int)((int64_t)h * i / nt);
            int y1 = (int)((int64_t)h * (i + 1) / nt);
            tasks[i] = (stroke_path_task){
                path, dash_segs, num_dash_segs, ctm,
                half_w, fino, line_cap, line_join, miter_limit,
                surf, clip_mask, r, g, b, eff_a, bm, y0, y1, &pt, NULL, 0
            };
        }
        bp_lanzar(stroke_path_worker, tasks, sizeof(tasks[0]), nt);
    }

    free(dash_segs);
}

/* Lo que un vértice puede apartarse, en píxeles, de la recta que une a sus vecinos y seguir en ella: sobra para el redondeo
 * de los números del PDF y no llega a nada que se vea, tampoco sumando miles de vértices. */
#define TRAZO_RECTO_PX 1e-6

/* ¿Está b entre a y c, en la misma recta, o en el mismo sitio que a? */
static inline bool trazo_vertice_sobra(bp_mat m, bp_pt a, bp_pt b, bp_pt c) {
    const double ux = m.a * (b.x - a.x) + m.c * (b.y - a.y), uy = m.b * (b.x - a.x) + m.d * (b.y - a.y);
    const double vx = m.a * (c.x - b.x) + m.c * (c.y - b.y), vy = m.b * (c.x - b.x) + m.d * (c.y - b.y);
    if (b.x == a.x && b.y == a.y) return true;
    const double cruz = ux * vy - uy * vx, x = ux + vx, y = uy + vy;
    return ux * vx + uy * vy > 0.0 && cruz * cruz <= TRAZO_RECTO_PX * TRAZO_RECTO_PX * (x * x + y * y);
}

/* Deja en out la ruta de path sin los vértices que parten una recta ni los repetidos: el trazo es el mismo (ISO 32000-1,
 * 8.5.3.2), y así va por la misma ruta. Con guiones, el primer vértice de un subtrayecto cerrado se queda: ahí arranca el
 * patrón. false, sin tocar out, si no sobra ninguno. */
static bool trazo_enderezar(const bp_path *path, bp_mat ctm, bool guiones, bp_path *out) {
    bool sobra = false;
    for (int s = 0; s < path->sub_len && !sobra; s++) {
        const bp_subpath *sub = &path->subs[s];
        const bp_pt *p = path->pts + sub->start;
        const int n = BP_SUB_COUNT(sub);
        const bool vuelta = BP_SUB_CLOSED(sub) && n > 2;
        for (int i = 1; i + 1 < n && !sobra; i++) sobra = trazo_vertice_sobra(ctm, p[i - 1], p[i], p[i + 1]);
        /* el último punto repetido: su tramo no tiene dirección, y el remate se perdería */
        sobra = sobra || (n > 2 && p[n - 1].x == p[n - 2].x && p[n - 1].y == p[n - 2].y);
        sobra = sobra || (vuelta && (trazo_vertice_sobra(ctm, p[n - 2], p[n - 1], p[0]) ||
                                     (!guiones && trazo_vertice_sobra(ctm, p[n - 1], p[0], p[1]))));
    }
    if (!sobra) return false;
    bp_path_init(out);
    for (int s = 0; s < path->sub_len; s++) {
        const bp_subpath *sub = &path->subs[s];
        const bp_pt *p = path->pts + sub->start;
        const int n = BP_SUB_COUNT(sub);
        const bool cerrado = BP_SUB_CLOSED(sub);
        bp_pt *q = (bp_pt *)malloc((size_t)(n > 0 ? n : 1) * sizeof(*q));
        if (!q) {
            bp_path_free(out);
            return false;
        }
        int k = 0, ini = 0;
        for (int i = 0; i < n; i++) {
            if (k > 0 && p[i].x == q[k - 1].x && p[i].y == q[k - 1].y) continue;
            while (k > 1 && trazo_vertice_sobra(ctm, q[k - 2], q[k - 1], p[i])) k--;
            q[k++] = p[i];
        }
        while (cerrado && k > 2 && trazo_vertice_sobra(ctm, q[k - 2], q[k - 1], q[0])) k--;
        while (cerrado && !guiones && k - ini > 2 && trazo_vertice_sobra(ctm, q[k - 1], q[ini], q[ini + 1])) ini++;
        const bool punto = k < 2; /* todos en el mismo sitio: se queda como estaba */
        const bp_pt *v = punto ? p : q + ini;
        for (int i = 0, m = punto ? n : k - ini; i < m; i++) {
            if (i == 0) bp_path_move(out, v[i].x, v[i].y);
            else bp_path_line(out, v[i].x, v[i].y);
        }
        if (cerrado) bp_path_close(out);
        free(q);
    }
    return true;
}

void bp_rast_stroke_path(const bp_path *path, bp_mat ctm,
                         double line_width, int line_cap, int line_join, double miter_limit,
                         const double *dash_arr, int dash_len, double dash_phase, const bp_guiones_largo *largo,
                         float r, float g, float b, float a, bp_blend_mode bm,
                         const uint8_t *clip_mask, bp_surface *surf, int num_threads) {
    /* Con menos de dos píxeles de grosor da igual: de los vértices solo cuentan los extremos, y de esos se ocupan
     * stroke_path_worker, que es también quien pinta en bp_a70_stroke_band, y trazo_cob_filas. */
    bp_path recta;
    const bool otra = path && line_width * bp_mat_scale(ctm) >= 2.0 && trazo_enderezar(path, ctm, dash_len > 0, &recta);
    trazo_pintar(otra ? &recta : path, ctm, line_width, line_cap, line_join, miter_limit, dash_arr, dash_len, dash_phase,
                 largo, r, g, b, a, bm, clip_mask, surf, num_threads);
    if (otra) bp_path_free(&recta);
}

#ifdef KRIPTA_A70
/* A70 (Kripta Studios, 2026-12-18, AGPL-3.0-only). Rows [band_y0, band_y1) of the stroke
 * that bp_rast_stroke_path would paint, restricted to the routes whose per-pixel result
 * does not depend on where a row band starts:
 *   - half_w < 1 (line width below 2 device px): no hard_butt span stepping (xt += dxt),
 *     no joins, no middle caps; every primitive (box, disk, AA segment) evaluates each
 *     pixel from its own row and column;
 *   - not the coverage-union route (the coverage mask of a stroke that is translucent or has a blend mode), unless
 *     its line width is below 1 device px: trazo_fino_pintar takes any rows.
 * The preamble (scale, width, alpha, sub-pixel dash collapse) is a textual copy of K0's.
 * check_only: returns whether the stroke may be queued (true also when K0 draws nothing)
 * and the half width, without drawing. Otherwise draws the band with the unchanged
 * expand_dashed_segments, raster_aa_segment and stroke_path_worker. */
bool bp_a70_stroke_band(const bp_path *path, bp_mat ctm,
                        double line_width, int line_cap, int line_join, double miter_limit,
                        const double *dash_arr, int dash_len, double dash_phase,
                        float r, float g, float b, float a, bp_blend_mode bm,
                        const uint8_t *clip_mask, bp_surface *surf, int band_y0, int band_y1,
                        bool check_only, double *half_w_out) {
    if (half_w_out) *half_w_out = 0.0;
    if (!path || path->sub_len == 0 || !surf || !surf->rgba ||
        surf->w <= 0 || surf->h <= 0 || a <= 1e-7f) {
        return true;
    }
    if (bp_trazo_deformado(ctm, line_width, surf->muestras)) return false;
    const bool minima = line_width <= 0.0;
    line_width = bp_trazo_ancho(line_width, ctm, surf->muestras);

    double scale = bp_mat_scale(ctm);
    if (scale < 1e-12) scale = 1e-12;
    if (miter_limit <= 0.0) miter_limit = 10.0;
    if (minima) miter_limit = fmin(miter_limit, TRAZO_MINIMO_INGLETE);

    double lw_px = (line_width <= 0.0) ? 1.0 : (line_width * scale);
    double eff_w = (lw_px < 1.0) ? 1.0 : lw_px;
    float eff_a = (lw_px < 1.0) ? (a * (float)bp_clampd(lw_px, 0.0, 1.0)) : a;
    if (eff_a <= 1e-6f) return true;

    double half_w = 0.5 * eff_w;
    const bool fino = lw_px < 1.0 && surf->muestras > 1.0f;
    if (!(half_w < 1.0)) return false;
    float punto_a = a;

    double tono;
    int eff_dash_len = bp_guion_efectivo(dash_arr, dash_len, scale, lw_px, line_cap, &tono);
    eff_a *= (float)tono;
    punto_a *= (float)tono;
    if (eff_a <= 1e-6f) return true;

    stroke_puntos pt;
    stroke_puntos_de(&pt, ctm, line_width, lw_px, line_cap, line_join, punto_a);
    if (eff_dash_len == 0 && !stroke_solo_puntos(&pt, path)) { /* como K0 */
        const double ancho = line_width > 0.0 ? line_width : 1.0 / scale, pluma = minima ? -eff_w : line_width; /* como en trazo_pintar */
        bp_pt p0, p1;
        double medio;
        const bool recta = bp_trazo_recta_fina(path, ctm, ancho, line_cap, surf, &p0, &p1, &medio);
        if (recta || bp_trazo_fino_por_area(path, ctm, half_w, surf)) {
            if (half_w_out) *half_w_out = recta ? half_w : fmax(half_w, 0.5 * trazo_elipse_margen(ctm, pluma, line_join, miter_limit)); /* con los picos */
            if (check_only) return true;
            if (band_y0 < 0) band_y0 = 0;
            if (band_y1 > surf->h) band_y1 = surf->h;
            if (band_y0 >= band_y1) return true;
            if (recta) {
                recta_fina_pintar(surf, clip_mask, p0, p1, medio, band_y0, band_y1, r, g, b, punto_a, bm);
                return true;
            }
            if (trazo_elipse_filas(path, NULL, 0, ctm, pluma, line_cap, line_join, miter_limit, r, g, b, punto_a, bm, clip_mask, surf,
                                   band_y0, band_y1, 1, AREA_CORTES)) return true;
            /* sin memoria, por tramos */
        }
    }

    bool single_pt = (path->sub_len == 1 && BP_SUB_COUNT(&path->subs[0]) <= 1);
    bool single_seg = (eff_dash_len == 0 && path->sub_len == 1 && !BP_SUB_CLOSED(&path->subs[0]) &&
                       BP_SUB_COUNT(&path->subs[0]) == 2);
    const bool junto = lw_px < 1.0 && eff_dash_len == 0 && trazo_fino_junto(path, punto_a, bm);
    if (check_only && !single_seg && eff_dash_len == 0 && !single_pt && (punto_a < 0.999f || bm != BP_BM_NORMAL) && !junto) {
        return false; /* coverage-union route */
    }
    if (eff_dash_len > 0 && bp_guiones_se_componen(path, dash_arr, eff_dash_len, NULL, scale, half_w, line_cap, punto_a, bm)) {
        return false;
    }
    if (line_cap == 0 && eff_dash_len > 0 && bp_guiones_finos(dash_arr, eff_dash_len, NULL, scale)) return false; /* todos a la vez */
    if (half_w_out) *half_w_out = half_w;
    if (check_only) return true;

    if (band_y0 < 0) band_y0 = 0;
    if (band_y1 > surf->h) band_y1 = surf->h;
    if (band_y0 >= band_y1) return true;

    if (junto && trazo_fino_pintar(path, NULL, 0, ctm, lw_px, line_cap, &pt, r, g, b, punto_a, bm, clip_mask, surf, band_y0, band_y1, 1)) return true;

    bp_seg *dash_segs = NULL;
    int num_dash_segs = 0;
    if (eff_dash_len > 0) {
        dash_segs = expand_dashed_segments(path, ctm, dash_arr, eff_dash_len, dash_phase, line_cap, line_width,
                                               guion_fusion_de(ctm, line_width, lw_px, false, line_cap), surf->w, surf->h, 2.0 * half_w + 2.0, &num_dash_segs);
        if (!dash_segs || num_dash_segs == 0) {
            free(dash_segs);
            return true;
        }
    }

    if (single_seg) {
        bp_pt sp0 = path->pts[path->subs[0].start];
        bp_pt sp1 = path->pts[path->subs[0].start + 1];
        bp_pt p0, p1;
        bp_mat_apply(ctm, sp0.x, sp0.y, &p0.x, &p0.y);
        bp_mat_apply(ctm, sp1.x, sp1.y, &p1.x, &p1.y);
        if (stroke_es_punto(&pt, path, &path->subs[0])) {
            if (line_cap == 1) {
                stroke_punto(&pt, surf, clip_mask, p0, half_w, band_y0, band_y1, r, g, b, eff_a, bm);
            }
            return true;
        }
        raster_aa_segment(surf, clip_mask, NULL, 0, 0, 0,
                          p0, p1, half_w, fino, line_cap, band_y0, band_y1,
                          r, g, b, eff_a, bm);
        return true;
    }

    stroke_path_task t = {
        path, dash_segs, num_dash_segs, ctm,
        half_w, fino, line_cap, line_join, miter_limit,
        surf, clip_mask, r, g, b, eff_a, bm, band_y0, band_y1, &pt, NULL, 0
    };
    stroke_path_worker(&t);
    free(dash_segs);
    return true;
}
#endif /* KRIPTA_A70 */
#if defined(KRIPTA_C1)
/* C1 (Kripta Studios, 2026-12-19): lote diferido de recortes y rellenos. */
#include "dibujo/kripta_recortes_lote_franjas.inc"
#endif
