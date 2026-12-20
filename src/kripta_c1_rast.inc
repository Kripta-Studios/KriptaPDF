/* SPDX-License-Identifier: AGPL-3.0-only */
/* C1 (Kripta Studios, 2026-12-19; cebolla_c1/RESULTADO.md): lote diferido de recortes y rellenos
 * sólidos. Se incluye al final de bp_rast.c (usa bp_edge, bp_act_x, build_clipped_edges, sort_act_x,
 * cmp_act_x_qsort y composite_straight_px de K0) solo con KRIPTA_C1.
 *
 * Exactitud. Cada fila ejecuta las operaciones guardadas en el orden del contenido. Para cada fila,
 * el barrido de 4 subfilas es el de scanline_fill_worker (mismas aristas de build_clipped_edges, la
 * misma siembra por banda, el mismo orden de la lista activa y la misma ordenación), y las
 * aportaciones a row_cov se guardan en el orden en que K0 las suma. La suma de un píxel se rehace con
 * esas aportaciones en ese orden (con barrera contra la reasociación), así que la decisión del
 * recorte (cov < 0,5) y la cobertura del relleno son las de K0, bit a bit. Lo que cambia es dónde se
 * trabaja:
 *  - recorte: solo los tramos vivos de la fila [lx0, lx1); fuera de ellos la máscara ya es 0 y K0 la
 *    volvería a poner a 0;
 *  - relleno: si en toda la parte viva de la fila K0 sobrescribiría (normal, alfa efectiva >= 0,9999,
 *    que escribe r, g, b, 1 sin leer el destino), la fila guarda ese color como pendiente; cuando un
 *    recorte mata un píxel vivo, se escribe en él el pendiente (es lo que K0 dejó allí), y al cerrar
 *    el lote se escribe en los que siguen vivos. Si no, se materializa el pendiente y la fila se
 *    compone con el código de K0.
 * Las franjas solo reparten filas: ninguna operación lee otra fila. */

#include <stdatomic.h>
#ifdef KRIPTA_C1_DIAG
#include <time.h>
#endif

#ifndef KRIPTA_C1_OPS
#define KRIPTA_C1_OPS 2048 /* operaciones por tanda */
#endif
#ifndef KRIPTA_C1_FILAS
#define KRIPTA_C1_FILAS 16 /* filas por franja */
#endif
#define C1_ARENA_MAX ((size_t)8u << 20)
#define C1_MAX_PART 16

#if defined(__GNUC__) || defined(__clang__)
#define C1_OPACO(v) __asm__ volatile("" : "+m"(v))
#else
#define C1_OPACO(v) ((void)0)
#endif

enum { C1_RECORTE = 0, C1_RUTA = 1, C1_RECTS = 2 };

typedef struct c1_op {
    long long seq;
    int tipo;
    bool eo;
    bp_mat ctm;
    int npts, nsubs, nrect;
    size_t o_pts, o_subs, o_rect;
    float r, g, b, a;
    bp_blend_mode bm;
    bool rect_opaco;
    /* fase A */
    bp_edge *edges;
    int *left_w;
    int ne, y0, y1;
    bool vacio;
#if defined(KRIPTA_KP2_CEB)
    float kp2_hmax;    /* KP2_CEB: alto máximo de las aristas (fase A); 0: no se sabe */
#endif
} c1_op;

typedef struct { int a, b; float v; int sub; } c1_ent; /* b < 0: parcial v en a; si no, 1.0f en [a, b); sub: subfila */
typedef struct { int s, e; float suma; } c1_seg;

/* Estado de una fila (48 bytes; las franjas tienen 16 filas, así que dos franjas no comparten línea
 * de caché). El relleno pendiente de la fila es el más reciente (por número de operación) entre el de
 * la fila (pseq) y el de su franja (bseq), si es posterior a la última materialización (mseq). */
typedef struct c1_fila {
    int lx0, lx1;      /* vano vivo: fuera de él la máscara de la fila es 0 */
    long long pseq;    /* relleno pendiente propio de la fila */
    long long mseq;    /* última materialización */
    float rgb[3];
    int pad[3];
} c1_fila;

typedef struct c1_banda {
    long long bseq;    /* relleno pendiente de toda la franja */
    float rgb[3];
    int pad[11];
} c1_banda;

typedef struct c1_tmp {
    int *act;
    bp_act_x *xs;
    c1_ent *E;
    int *bp;
    c1_seg *S;
    int cap;           /* act, xs */
    int cap_e;         /* E, bp, S */
    c1_seg *Q;         /* intervalos de [0, w) donde el relleno de ruta sobrescribe */
    int nq;
    bool q_ok;
    float *rc;         /* row_cov de K0 (w) */
    uint16_t *cov;     /* cobertura de rectángulos (w) */
    char relleno[128]; /* que dos participantes no compartan línea de caché */
} c1_tmp;

struct bp_c1_lote {
    bool activo, filas_listas;
    const void *dueno;
    uint8_t *mask;
    float *rgba;
    int w, h, nt;
    /* tanda */
    c1_op *ops;
    int nops, cap_ops;
    uint8_t *arena;
    size_t arena_len, arena_cap;
    size_t rect_pend;
    /* tanda en ejecución (las tareas solo leen estas) */
    c1_op *xops;
    int xnops, xcap_ops;
    uint8_t *xarena;
    size_t xarena_cap;
    /* estado por fila */
    c1_fila *F;
    void *F_mem;
    int filas_cap;
    c1_banda *B;       /* una por franja de KRIPTA_C1_FILAS filas */
    void *B_mem;
    int bandas_cap;
    long long seq;     /* número de la última operación guardada */
    /* grupo de hilos */
    int np;            /* participantes (1 + ayudantes) */
    pthread_t th[C1_MAX_PART];
    bool th_ok[C1_MAX_PART];
    int n_th;
    pthread_mutex_t mu;
    pthread_cond_t cv_ir, cv_fin;
    bool grupo_ok;
    unsigned gen;
    int activos;
    bool salir;
    void (*fn)(struct bp_c1_lote *, int part, int tarea);
    int ntareas;
    atomic_int sig;
    int nb, bh;        /* franjas */
    /* cauce: un hilo coordinador ejecuta la tanda anterior mientras se guarda la siguiente */
    pthread_t coord;
    bool coord_ok, trabajo;
    pthread_cond_t cv_trabajo, cv_hecho;
    c1_tmp tmp[C1_MAX_PART];
#ifdef KRIPTA_C1_DIAG
    atomic_llong d_recortes, d_rutas, d_rects, d_tandas, d_pend, d_compuesta, d_matados;
    long long d_ns_a, d_ns_b, d_ns_mat, d_ns_meter;
#endif
};

typedef struct { bp_c1_lote *l; int part; } c1_arg;

/* ---------------------------------------------------------------- memoria */

static bool c1_tmp_asegurar(c1_tmp *t, int act_need, int w) {
    if (act_need > t->cap) {
        int nc = t->cap ? t->cap : 256;
        while (nc < act_need) nc *= 2;
        int *na = (int *)realloc(t->act, (size_t)nc * sizeof(int));
        if (!na) return false;
        t->act = na;
        bp_act_x *nx = (bp_act_x *)realloc(t->xs, (size_t)nc * sizeof(bp_act_x));
        if (!nx) return false;
        t->xs = nx;
        t->cap = nc;
    }
    int need_e = 8 * t->cap + 64;
    if (need_e > t->cap_e) {
        c1_ent *ne = (c1_ent *)realloc(t->E, (size_t)need_e * sizeof(c1_ent));
        if (!ne) return false;
        t->E = ne;
        int *nb = (int *)realloc(t->bp, (size_t)(2 * need_e + 4) * sizeof(int));
        if (!nb) return false;
        t->bp = nb;
        c1_seg *ns = (c1_seg *)realloc(t->S, (size_t)(2 * need_e + 4) * sizeof(c1_seg));
        if (!ns) return false;
        t->S = ns;
        c1_seg *nq = (c1_seg *)realloc(t->Q, (size_t)(2 * need_e + 4) * sizeof(c1_seg));
        if (!nq) return false;
        t->Q = nq;
        t->cap_e = need_e;
    }
    if (!t->rc) {
        t->rc = (float *)calloc((size_t)w, sizeof(float));
        t->cov = (uint16_t *)malloc((size_t)w * sizeof(uint16_t));
        if (!t->rc || !t->cov) return false;
    }
    return true;
}

static void c1_tmp_liberar(c1_tmp *t) {
    free(t->act); free(t->xs); free(t->E); free(t->bp); free(t->S); free(t->Q); free(t->rc); free(t->cov);
    memset(t, 0, sizeof(*t));
}

static void *c1_arena_reservar(bp_c1_lote *l, size_t n, size_t *off) {
    size_t a = (l->arena_len + 15u) & ~(size_t)15u;
    if (a + n > l->arena_cap) {
        size_t nc = l->arena_cap ? l->arena_cap : ((size_t)1u << 20);
        while (nc < a + n) nc *= 2;
        uint8_t *na = (uint8_t *)realloc(l->arena, nc);
        if (!na) return NULL;
        l->arena = na;
        l->arena_cap = nc;
    }
    *off = a;
    l->arena_len = a + n;
    return l->arena + a;
}

static c1_op *c1_op_nueva(bp_c1_lote *l) {
    if (l->nops == l->cap_ops) {
        int nc = l->cap_ops ? l->cap_ops * 2 : 64;
        c1_op *no = (c1_op *)realloc(l->ops, (size_t)nc * sizeof(c1_op));
        if (!no) return NULL;
        l->ops = no;
        l->cap_ops = nc;
    }
    c1_op *o = &l->ops[l->nops];
    memset(o, 0, sizeof(*o));
    o->seq = l->seq + 1; /* se confirma al guardarla (l->nops++) */
    return o;
}

static bool c1_copiar_ruta(bp_c1_lote *l, c1_op *o, const bp_path *path) {
    size_t op, os;
    void *p = c1_arena_reservar(l, (size_t)path->pt_len * sizeof(bp_pt), &op);
    if (!p) return false;
    memcpy(p, path->pts, (size_t)path->pt_len * sizeof(bp_pt));
    void *s = c1_arena_reservar(l, (size_t)path->sub_len * sizeof(bp_subpath), &os);
    if (!s) return false;
    memcpy(s, path->subs, (size_t)path->sub_len * sizeof(bp_subpath));
    o->npts = path->pt_len;
    o->nsubs = path->sub_len;
    o->o_pts = op;
    o->o_subs = os;
    return true;
}

/* ---------------------------------------------------------------- grupo de hilos */

static void c1_trabajar(bp_c1_lote *l, int part) {
    for (;;) {
        int i = atomic_fetch_add(&l->sig, 1);
        if (i >= l->ntareas) break;
        l->fn(l, part, i);
    }
}

static void *c1_ayudante(void *arg) {
    c1_arg *a = (c1_arg *)arg;
    bp_c1_lote *l = a->l;
    int part = a->part;
    free(a);
    /* El grupo se crea con gen = 0 antes de la primera tanda: el ayudante parte de ahí (si leyera
     * l->gen al arrancar, podría saltarse una tanda ya anunciada y esperar para siempre). */
    unsigned visto = 0;
    pthread_mutex_lock(&l->mu);
    for (;;) {
        while (!l->salir && l->gen == visto) pthread_cond_wait(&l->cv_ir, &l->mu);
        if (l->salir) break;
        visto = l->gen;
        pthread_mutex_unlock(&l->mu);
        c1_trabajar(l, part);
        pthread_mutex_lock(&l->mu);
        if (--l->activos == 0) pthread_cond_signal(&l->cv_fin);
    }
    pthread_mutex_unlock(&l->mu);
    return NULL;
}

static void c1_grupo_crear(bp_c1_lote *l) {
    if (l->grupo_ok || l->np < 2) return;
    if (pthread_mutex_init(&l->mu, NULL) != 0) { l->np = 1; return; }
    pthread_cond_init(&l->cv_ir, NULL);
    pthread_cond_init(&l->cv_fin, NULL);
    l->gen = 0;
    l->salir = false;
    l->n_th = 0;
    l->grupo_ok = true;
    for (int i = 1; i < l->np; i++) {
        c1_arg *a = (c1_arg *)malloc(sizeof(c1_arg));
        if (!a) break;
        a->l = l;
        a->part = l->n_th + 1;
        if (bp_pthread_create_small(&l->th[l->n_th], c1_ayudante, a) != 0) {
            free(a);
            break;
        }
        l->th_ok[l->n_th] = true;
        l->n_th++;
    }
    l->np = 1 + l->n_th;
}

static void c1_grupo_destruir(bp_c1_lote *l) {
    if (!l->grupo_ok) return;
    pthread_mutex_lock(&l->mu);
    while (l->coord_ok && l->trabajo) pthread_cond_wait(&l->cv_hecho, &l->mu);
    l->salir = true;
    pthread_cond_broadcast(&l->cv_ir);
    if (l->coord_ok) pthread_cond_signal(&l->cv_trabajo);
    pthread_mutex_unlock(&l->mu);
    if (l->coord_ok) {
        pthread_join(l->coord, NULL);
        pthread_cond_destroy(&l->cv_trabajo);
        pthread_cond_destroy(&l->cv_hecho);
        l->coord_ok = false;
    }
    for (int i = 0; i < l->n_th; i++) {
        if (l->th_ok[i]) pthread_join(l->th[i], NULL);
        l->th_ok[i] = false;
    }
    pthread_cond_destroy(&l->cv_ir);
    pthread_cond_destroy(&l->cv_fin);
    pthread_mutex_destroy(&l->mu);
    l->grupo_ok = false;
    l->n_th = 0;
}

/* Ejecuta fn(l, part, i) para i en [0, n), repartido; vuelve cuando han acabado todas. */
static void c1_correr(bp_c1_lote *l, void (*fn)(bp_c1_lote *, int, int), int n, bool en_grupo) {
    l->fn = fn;
    l->ntareas = n;
    atomic_store(&l->sig, 0);
    if (!en_grupo || !l->grupo_ok || l->n_th == 0) {
        c1_trabajar(l, 0);
        return;
    }
    pthread_mutex_lock(&l->mu);
    l->activos = l->n_th;
    l->gen++;
    pthread_cond_broadcast(&l->cv_ir);
    pthread_mutex_unlock(&l->mu);
    c1_trabajar(l, 0);
    pthread_mutex_lock(&l->mu);
    while (l->activos > 0) pthread_cond_wait(&l->cv_fin, &l->mu);
    pthread_mutex_unlock(&l->mu);
}

/* ---------------------------------------------------------------- fila: barrido de K0 */

/* Las aportaciones de la fila y a row_cov, en el orden de scanline_fill_worker. */
static int c1_tramos(const bp_edge *edges, const int *act, int act_len, const int *lw_row, bool eo,
                     int y, int w, bp_act_x *xs, c1_ent *E, int *min_tx, int *max_tx) {
    static const double sub_off[4] = {0.125, 0.375, 0.625, 0.875};
    int n = 0, mn = w, mx = -1;
    for (int sub = 0; sub < 4; sub++) {
        double ys = (double)y + sub_off[sub];
        int winding = lw_row ? lw_row[sub] : 0;
        int n_xs = 0;
        for (int i = 0; i < act_len; i++) {
            const bp_edge *e = &edges[act[i]];
            if (e->ymin <= ys && ys < bp_edge_ymax(e)) {
                double ex = e->x0 + (ys - e->ymin) * e->dx_dy;
                int d = bp_edge_dir(e);
                if (ex <= 0.0) {
                    winding += d;
                } else if (ex < (double)w) {
                    xs[n_xs].x = ex;
                    xs[n_xs].dir = d;
                    n_xs++;
                }
            }
        }

        bool inside = eo ? ((winding & 1) != 0) : (winding != 0);
        if (n_xs == 0) {
            if (inside) {
                mn = 0;
                mx = w - 1;
                E[n++] = (c1_ent){0, w, 0.0f, sub};
            }
            continue;
        }

        if (n_xs <= 32) {
            sort_act_x(xs, n_xs);
        } else {
            qsort(xs, (size_t)n_xs, sizeof(bp_act_x), cmp_act_x_qsort);
        }

        double span_x0 = 0.0;
        for (int i = 0; i <= n_xs; i++) {
            if (i == n_xs) {
                if (!inside) break;
                double sx0 = span_x0 < 0.0 ? 0.0 : span_x0;
                double sx1 = (double)w;
                if (sx1 > sx0) {
                    int ix0 = (int)floor(sx0);
                    if (ix0 < mn) mn = ix0;
                    mx = w - 1;
                    if (ix0 >= 0 && ix0 < w) {
                        E[n++] = (c1_ent){ix0, -1, (float)((double)(ix0 + 1) - sx0), sub};
                    }
                    if (ix0 + 1 < w) E[n++] = (c1_ent){ix0 + 1, w, 0.0f, sub};
                }
                break;
            }
            winding += xs[i].dir;
            bool now_inside = eo ? ((winding & 1) != 0) : (winding != 0);
            if (!inside && now_inside) {
                span_x0 = xs[i].x;
                inside = true;
            } else if (inside && !now_inside) {
                double sx0 = span_x0 < 0.0 ? 0.0 : span_x0;
                double sx1 = xs[i].x > (double)w ? (double)w : xs[i].x;
                if (sx1 > sx0) {
                    int ix0 = (int)floor(sx0);
                    int ix1 = (int)floor(sx1);
                    if (ix0 < mn) mn = ix0;
                    int clamp_x1 = ix1 < w ? ix1 : (w - 1);
                    if (clamp_x1 > mx) mx = clamp_x1;

                    if (ix0 == ix1) {
                        if (ix0 >= 0 && ix0 < w) {
                            E[n++] = (c1_ent){ix0, -1, (float)(sx1 - sx0), sub};
                        }
                    } else {
                        if (ix0 >= 0 && ix0 < w) {
                            E[n++] = (c1_ent){ix0, -1, (float)((double)(ix0 + 1) - sx0), sub};
                        }
                        int end_full = ix1 < w ? ix1 : w;
                        if (ix0 + 1 < end_full) E[n++] = (c1_ent){ix0 + 1, end_full, 0.0f, sub};
                        if (ix1 >= 0 && ix1 < w) {
                            E[n++] = (c1_ent){ix1, -1, (float)(sx1 - (double)ix1), sub};
                        }
                    }
                }
                inside = false;
            }
        }
    }
    *min_tx = mn;
    *max_tx = mx;
    return n;
}

/* row_cov[p] de K0: las aportaciones al píxel p, sumadas en el mismo orden. */
static inline float c1_suma(const c1_ent *E, int n, int p) {
    float s = 0.0f;
    for (int i = 0; i < n; i++) {
        if (E[i].b < 0) {
            if (E[i].a == p) {
                s += E[i].v;
                C1_OPACO(s);
            }
        } else if (E[i].a <= p && p < E[i].b) {
            s += 1.0f;
            C1_OPACO(s);
        }
    }
    return s;
}

/* Tramos de [lx0, lx1) con la misma suma en todos sus píxeles. */
static int c1_segmentos(const c1_ent *E, int n, int lx0, int lx1, int *bp, c1_seg *S) {
    int nb = 0;
    bp[nb++] = lx0;
    bp[nb++] = lx1;
    for (int i = 0; i < n; i++) {
        if (E[i].b < 0) {
            int p = E[i].a;
            if (p >= lx0 && p < lx1) {
                bp[nb++] = p;
                bp[nb++] = p + 1;
            }
        } else {
            int a = E[i].a > lx0 ? E[i].a : lx0;
            int b = E[i].b < lx1 ? E[i].b : lx1;
            if (a < b) {
                bp[nb++] = a;
                bp[nb++] = b;
            }
        }
    }
    for (int i = 1; i < nb; i++) {
        int k = bp[i], j = i - 1;
        while (j >= 0 && bp[j] > k) {
            bp[j + 1] = bp[j];
            j--;
        }
        bp[j + 1] = k;
    }
    int ns = 0;
    for (int i = 0; i + 1 < nb; i++) {
        int s = bp[i], e = bp[i + 1];
        if (s >= e || s < lx0 || e > lx1) continue;
        S[ns].s = s;
        S[ns].e = e;
        S[ns].suma = c1_suma(E, n, s);
        ns++;
    }
    return ns;
}

/* ---------------------------------------------------------------- fila: efectos */

static inline void c1_px_opaco(float *d, const float *rgb) {
    d[0] = rgb[0];
    d[1] = rgb[1];
    d[2] = rgb[2];
    d[3] = 1.0f;
}

/* Relleno pendiente de la fila y (NULL: ninguno). */
static inline const float *c1_pend(const bp_c1_lote *l, int y) {
    const c1_fila *f = &l->F[y];
    const c1_banda *b = &l->B[y / KRIPTA_C1_FILAS];
    if (b->bseq > f->mseq && b->bseq > f->pseq) return b->rgb;
    if (f->pseq > f->mseq) return f->rgb;
    return NULL;
}

/* El recorte deja a 0 [x0, x1) de la fila; lo vivo recibe antes el relleno pendiente. */
static void c1_matar(bp_c1_lote *l, int y, int x0, int x1) {
    if (x0 >= x1) return;
    uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    const float *rgb = c1_pend(l, y);
    if (rgb) {
        float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
        for (int px = x0; px < x1; px++) {
            if (m[px]) {
                c1_px_opaco(&d[(size_t)px * 4u], rgb);
                m[px] = 0;
            }
        }
    } else {
        memset(m + x0, 0, (size_t)(x1 - x0));
    }
}

static void c1_matar_fila(bp_c1_lote *l, int y) {
    c1_matar(l, y, l->F[y].lx0, l->F[y].lx1);
    l->F[y].lx0 = l->F[y].lx1 = 0;
}

/* Escribe el pendiente en lo vivo de la fila (lo que K0 ya tendría ahí); seq: operación en curso. */
static void c1_materializar_fila(bp_c1_lote *l, int y, long long seq) {
    const float *rgb = c1_pend(l, y);
    l->F[y].mseq = seq;
    if (!rgb) return;
    const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
    for (int px = l->F[y].lx0; px < l->F[y].lx1; px++) {
        if (m[px]) c1_px_opaco(&d[(size_t)px * 4u], rgb);
    }
}

static void c1_pendiente(bp_c1_lote *l, int y, const c1_op *o) {
    c1_fila *f = &l->F[y];
    f->rgb[0] = o->r;
    f->rgb[1] = o->g;
    f->rgb[2] = o->b;
    f->pseq = o->seq;
}

/* Recorte: K0 deja a 0 los píxeles con cov < 0,5 (cov = row_cov * 0,25) y los demás igual. */
static void c1_fila_recorte_general(bp_c1_lote *l, c1_tmp *t, int y, const c1_ent *E, int n) {
    int lx0 = l->F[y].lx0, lx1 = l->F[y].lx1;
    int ns = c1_segmentos(E, n, lx0, lx1, t->bp, t->S);
    int prim = -1, ult = -1;
    for (int i = 0; i < ns; i++) {
        float cov = t->S[i].suma * 0.25f;
        if (cov < 0.5f) {
            c1_matar(l, y, t->S[i].s, t->S[i].e);
        } else {
            if (prim < 0) prim = t->S[i].s;
            ult = t->S[i].e;
        }
    }
    if (prim < 0) {
        l->F[y].lx0 = l->F[y].lx1 = 0;
        return;
    }
    const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    while (prim < ult && !m[prim]) prim++;
    while (ult > prim && !m[ult - 1]) ult--;
    if (prim >= ult) prim = ult = 0;
    l->F[y].lx0 = prim;
    l->F[y].lx1 = ult;
}

/* Vía rápida (cada subfila con un solo tramo lleno): en I = [max a_s, min b_s) cada píxel recibe
 * exactamente cuatro 1.0f (suma 4, se queda); fuera de O (la envolvente de todas las aportaciones)
 * no recibe nada (suma 0, muere); solo los píxeles de O \ I se evalúan con su suma exacta. */
static void c1_fila_recorte(bp_c1_lote *l, c1_tmp *t, int y, const c1_ent *E, int n) {
    int lx0 = l->F[y].lx0, lx1 = l->F[y].lx1;
    int fa[4] = {0, 0, 0, 0}, fb[4] = {0, 0, 0, 0}, nf[4] = {0, 0, 0, 0};
    int omin = l->w, omax = 0;
    bool rapido = true;
    for (int i = 0; i < n; i++) {
        int lo, hi;
        if (E[i].b < 0) {
            lo = E[i].a;
            hi = E[i].a + 1;
        } else {
            int s = E[i].sub;
            if (nf[s]++) rapido = false;
            fa[s] = E[i].a;
            fb[s] = E[i].b;
            lo = E[i].a;
            hi = E[i].b;
        }
        if (lo < omin) omin = lo;
        if (hi > omax) omax = hi;
    }
    if (n == 0) {
        c1_matar_fila(l, y);
        return;
    }
    int ia = 0, ib = 0;
    if (rapido) {
        ia = fa[0];
        ib = fb[0];
        for (int s = 0; s < 4; s++) {
            if (nf[s] != 1) { rapido = false; break; }
            if (fa[s] > ia) ia = fa[s];
            if (fb[s] < ib) ib = fb[s];
        }
        if (ia >= ib) rapido = false;
    }
    if (!rapido) {
        c1_fila_recorte_general(l, t, y, E, n);
        return;
    }
    uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    /* fuera de O */
    c1_matar(l, y, lx0, lx1 < omin ? lx1 : omin);
    c1_matar(l, y, lx0 > omax ? lx0 : omax, lx1);
    /* O \ I, a la izquierda y a la derecha */
    int za = lx0 > omin ? lx0 : omin, zb = lx1 < ia ? lx1 : ia;
    for (int px = za; px < zb; px++) {
        if (m[px] && c1_suma(E, n, px) * 0.25f < 0.5f) c1_matar(l, y, px, px + 1);
    }
    za = lx0 > ib ? lx0 : ib;
    zb = lx1 < omax ? lx1 : omax;
    for (int px = za; px < zb; px++) {
        if (m[px] && c1_suma(E, n, px) * 0.25f < 0.5f) c1_matar(l, y, px, px + 1);
    }
    int prim = lx0 > omin ? lx0 : omin, ult = lx1 < omax ? lx1 : omax;
    while (prim < ult && !m[prim]) prim++;
    while (ult > prim && !m[ult - 1]) ult--;
    if (prim >= ult) prim = ult = 0;
    l->F[y].lx0 = prim;
    l->F[y].lx1 = ult;
}

/* Relleno de ruta: si K0 sobrescribe toda la parte viva de la fila, queda pendiente; si no, se
 * materializa y se compone la fila con el código de scanline_fill_worker (modo relleno). */
static void c1_fila_ruta(bp_c1_lote *l, c1_tmp *t, const c1_op *o, int y, const c1_ent *E, int n,
                         int mn, int mx) {
    if (n == 0) return;
    int lx0 = l->F[y].lx0, lx1 = l->F[y].lx1;
    if (!t->q_ok) {
        /* Tramos de [0, w) donde composite_straight_px sobrescribiría (r, g, b, 1). */
        t->nq = 0;
        if (o->bm == BP_BM_NORMAL) {
            int ns = c1_segmentos(E, n, 0, l->w, t->bp, t->S);
            for (int i = 0; i < ns; i++) {
                float cov = t->S[i].suma * 0.25f;
                bool sobre = true;
                if (cov <= 1e-6f) {
                    sobre = false;
                } else {
                    if (cov > 1.0f) cov = 1.0f;
                    float sa = o->a * cov;
                    if (sa <= 1e-7f) sobre = false;
                    else {
                        if (sa > 1.0f) sa = 1.0f;
                        if (!(sa >= 0.9999f)) sobre = false;
                    }
                }
                if (!sobre) continue;
                if (t->nq > 0 && t->Q[t->nq - 1].e == t->S[i].s) t->Q[t->nq - 1].e = t->S[i].e;
                else t->Q[t->nq++] = t->S[i];
            }
        }
        t->q_ok = true;
    }
    bool sobre = false;
    for (int i = 0; i < t->nq; i++) {
        if (t->Q[i].s <= lx0 && lx1 <= t->Q[i].e) { sobre = true; break; }
    }
    if (sobre) {
        c1_pendiente(l, y, o);
#ifdef KRIPTA_C1_DIAG
        atomic_fetch_add(&l->d_pend, 1);
#endif
        return;
    }
#ifdef KRIPTA_C1_DIAG
    atomic_fetch_add(&l->d_compuesta, 1);
#endif
    c1_materializar_fila(l, y, o->seq);
    float *row_cov = t->rc;
    for (int i = 0; i < n; i++) {
        if (E[i].b < 0) {
            row_cov[E[i].a] += E[i].v;
        } else {
            for (int px = E[i].a; px < E[i].b; px++) row_cov[px] += 1.0f;
        }
    }
    size_t row_off = (size_t)y * (size_t)l->w;
    if (mx >= mn) {
        for (int px = mn; px <= mx; px++) {
            float cov = row_cov[px] * 0.25f;
            row_cov[px] = 0.0f;
            if (cov <= 1e-6f) continue;
            if (cov > 1.0f) cov = 1.0f;
            size_t idx = row_off + (size_t)px;
            if (!l->mask[idx]) continue;
            composite_straight_px(&l->rgba[idx * 4], o->r, o->g, o->b, o->a * cov, o->bm);
        }
    }
}

/* bp_rect_batch_add_box_cov de K0 (bp_render.c) limitada a la fila py y a las columnas [xa, xb). */
static inline void c1_rect_fila(uint16_t *cov, int xa, int xb, int w, int h, int py,
                                float x0, float y0, float x1, float y1, float weight) {
    if (x1 <= 0.0f || x0 >= (float)w || y1 <= 0.0f || y0 >= (float)h || weight <= 0.0f) return;
    if (x0 < 0.0f) x0 = 0.0f;
    if (x1 > (float)w) x1 = (float)w;
    if (y0 < 0.0f) y0 = 0.0f;
    if (y1 > (float)h) y1 = (float)h;
    int ix0 = (int)x0;
    int iy0 = (int)y0;
    int ix1 = (int)x1;
    if ((float)ix1 < x1) ix1++;
    int iy1 = (int)y1;
    if ((float)iy1 < y1) iy1++;
    if (ix1 > w) ix1 = w;
    if (iy1 > h) iy1 = h;
    if (ix1 == ix0 + 1 && iy1 == iy0 + 1) {
        if (py != iy0 || ix0 < xa || ix0 >= xb) return;
        uint16_t *cell = cov + (ix0 - xa);
        if (*cell < 65535u) {
            uint32_t add = (uint32_t)((x1 - x0) * (y1 - y0) * weight * 65535.0f + 0.5f);
            uint32_t sum = (uint32_t)*cell + add;
            *cell = sum > 65535u ? 65535u : (uint16_t)sum;
        }
        return;
    }
    if (py < iy0 || py >= iy1) return;
    float cy0 = (float)py;
    float cy1 = cy0 + 1.0f;
    float oy = (y1 < cy1 ? y1 : cy1) - (y0 > cy0 ? y0 : cy0);
    if (oy <= 0.0f) return;
    float wy = oy * weight * 65535.0f;
    int pa = ix0 > xa ? ix0 : xa;
    int pb = ix1 < xb ? ix1 : xb;
    for (int px = pa; px < pb; px++) {
        uint16_t *cel = &cov[px - xa];
        if (*cel == 65535u) continue;
        float cx0 = (float)px;
        float cx1 = cx0 + 1.0f;
        float ox = (x1 < cx1 ? x1 : cx1) - (x0 > cx0 ? x0 : cx0);
        if (ox <= 0.0f) continue;
        uint32_t add = (uint32_t)(ox * wy + 0.5f);
        uint32_t sum = (uint32_t)*cel + add;
        *cel = sum > 65535u ? 65535u : (uint16_t)sum;
    }
}

/* ¿Cubre el rectángulo (tras las sujeciones de K0) por completo los píxeles [lx0, lx1) de las filas
 * [y, yz)?
 * Entonces K0 suma 65535 a cada uno (y satura). */
static inline bool c1_rect_cubre(int w, int h, int y, int yz, int lx0, int lx1,
                                 float x0, float y0, float x1, float y1) {
    if (x1 <= 0.0f || x0 >= (float)w || y1 <= 0.0f || y0 >= (float)h) return false;
    if (x0 < 0.0f) x0 = 0.0f;
    if (x1 > (float)w) x1 = (float)w;
    if (y0 < 0.0f) y0 = 0.0f;
    if (y1 > (float)h) y1 = (float)h;
    int ix0 = (int)x0, iy0 = (int)y0, ix1 = (int)x1, iy1 = (int)y1;
    if ((float)ix1 < x1) ix1++;
    if ((float)iy1 < y1) iy1++;
    if (ix1 > w) ix1 = w;
    if (iy1 > h) iy1 = h;
    if (ix1 == ix0 + 1 && iy1 == iy0 + 1) return false;
    if (y < iy0 || yz > iy1 || lx0 < ix0 || lx1 > ix1) return false;
    if (!(y0 <= (float)y && (float)yz <= y1)) return false;
    return x0 <= (float)lx0 && (float)lx1 <= x1;
}

static void c1_fila_rects(bp_c1_lote *l, c1_tmp *t, const c1_op *o, int y) {
    const float *R = (const float *)(l->xarena + o->o_rect);
    int lx0 = l->F[y].lx0, lx1 = l->F[y].lx1;
    if (o->rect_opaco) {
        for (int i = 0; i < o->nrect; i++) {
            if (c1_rect_cubre(l->w, l->h, y, y + 1, lx0, lx1, R[i * 4], R[i * 4 + 1], R[i * 4 + 2], R[i * 4 + 3])) {
                c1_pendiente(l, y, o);
#ifdef KRIPTA_C1_DIAG
                atomic_fetch_add(&l->d_pend, 1);
#endif
                return;
            }
        }
    }
    uint16_t *cov = t->cov;
    memset(cov, 0, (size_t)(lx1 - lx0) * sizeof(uint16_t));
    bool alguno = false;
    for (int i = 0; i < o->nrect; i++) {
        c1_rect_fila(cov, lx0, lx1, l->w, l->h, y, R[i * 4], R[i * 4 + 1], R[i * 4 + 2], R[i * 4 + 3], 1.0f);
    }
    for (int px = lx0; px < lx1; px++) {
        if (cov[px - lx0]) { alguno = true; break; }
    }
    if (!alguno) return;
#ifdef KRIPTA_C1_DIAG
    atomic_fetch_add(&l->d_compuesta, 1);
#endif
    c1_materializar_fila(l, y, o->seq);
    /* bp_rect_batch_composite de K0 sobre la fila. */
    const float inv65535 = 1.0f / 65535.0f;
    size_t row_off = (size_t)y * (size_t)l->w;
    float r = o->r, g = o->g, b = o->b, alpha = o->a;
    for (int px = lx0; px < lx1; px++) {
        size_t i = row_off + (size_t)px;
        uint16_t cv = cov[px - lx0];
        if (cv == 0u) continue;
        float c = (float)cv * inv65535;
        uint8_t cm = l->mask[i];
        if (cm == 0) continue;
        c *= (float)cm * (1.0f / 255.0f);
        float sa = c * alpha;
        if (sa <= 0.0f) continue;
        float *d = l->rgba + i * 4u;
        float da = d[3];
        if (sa >= 0.9999f) {
            d[0] = r; d[1] = g; d[2] = b; d[3] = 1.0f;
        } else {
            float inv = 1.0f - sa;
            float oa = sa + da * inv;
            if (oa > 1e-7f) {
                float inv_oa = 1.0f / oa;
                d[0] = (r * sa + d[0] * da * inv) * inv_oa;
                d[1] = (g * sa + d[1] * da * inv) * inv_oa;
                d[2] = (b * sa + d[2] * da * inv) * inv_oa;
                d[3] = oa;
            }
        }
    }
}

/* ---------------------------------------------------------------- franja */

static void c1_vivas(const bp_c1_lote *l, int b0, int b1, int *lo, int *hi) {
    int a = b0, z = b1;
    while (a < z && l->F[a].lx0 >= l->F[a].lx1) a++;
    while (z > a && l->F[z - 1].lx0 >= l->F[z - 1].lx1) z--;
    *lo = a;
    *hi = z;
}

#if defined(KRIPTA_KP2_CEB)
#include "kripta_kp2_ceb.inc"
#endif

/* Recorte o relleno de ruta sobre las filas vivas [lo, hi) de la franja. */
static void c1_franja_barrido(bp_c1_lote *l, c1_tmp *t, const c1_op *o, int lo, int hi) {
    bool recorte = (o->tipo == C1_RECORTE);
    if (o->vacio) {
        if (recorte) for (int y = lo; y < hi; y++) c1_matar_fila(l, y);
        return;
    }
    if (recorte) {
        for (int y = lo; y < hi && y < o->y0; y++) c1_matar_fila(l, y);
        for (int y = (o->y1 > lo ? o->y1 : lo); y < hi; y++) c1_matar_fila(l, y);
    }
    int ya = lo > o->y0 ? lo : o->y0;
    int yb = hi < o->y1 ? hi : o->y1;
    if (ya >= yb) return;
    const bp_edge *edges = o->edges;
    int ne = o->ne;
    if (!c1_tmp_asegurar(t, ne + 1, l->w)) {
        /* Sin memoria: no puede pasar con ne + 1 <= cap ya reservado; se marca la franja entera. */
        return;
    }
    int *act = t->act;
    int act_len = 0, next_e = 0;
#if defined(KRIPTA_KP2_CEB)
    /* KP2_CEB: se salta (búsqueda binaria) las aristas que acabaron antes de ya; el bucle de abajo las pasaría sin
     * añadirlas. */
    next_e = kp2_primera(edges, ne, o->kp2_hmax, ya);
#endif
    while (next_e < ne && edges[next_e].ymin < (double)ya) {
        if (bp_edge_ymax(&edges[next_e]) > (double)ya) act[act_len++] = next_e;
        next_e++;
    }
#if defined(KRIPTA_KP2_CEB)
    /* KP2_CEB: franja sin cambios (dos aristas que dejan todo lo vivo dentro). */
    if (recorte && act_len == 2 && !(next_e < ne && edges[next_e].ymin < (double)yb) &&
        kp2_franja_igual(l, o, &edges[act[0]], &edges[act[1]], ya, yb)) return;
#endif
    /* Caché: si las aristas activas no cambian, son verticales (dx_dy == 0, así que ex = x0 en
     * todas las subfilas) y cubren las cuatro subfilas de las dos filas, y left_w es igual, las
     * aportaciones de la fila son las mismas que las de la fila guardada. */
    bool cache = false, cambio = true;
    int c_n = 0, c_mn = 0, c_mx = 0;
    const int *c_lw = NULL;
    t->q_ok = false;
    for (int y = ya; y < yb; y++) {
        while (next_e < ne && edges[next_e].ymin < (double)(y + 1)) {
            act[act_len++] = next_e;
            next_e++;
            cambio = true;
        }
        if (l->F[y].lx0 < l->F[y].lx1) {
            const int *lw_row = o->left_w ? &o->left_w[(size_t)y * 4u] : NULL;
            bool row_has_left = lw_row && (lw_row[0] | lw_row[1] | lw_row[2] | lw_row[3]);
            if (act_len == 0 && !row_has_left) {
                if (recorte) c1_matar_fila(l, y);
#if defined(KRIPTA_KP2_CEB)
            } else if (recorte && !row_has_left && kp2_fila(l, edges, act, act_len, y)) {
                /* KP2_CEB: fila resuelta sin c1_tramos (la caché de aportaciones t->E sigue valiendo). */
#endif
            } else {
                bool plena = true;
                for (int i = 0; i < act_len && plena; i++) {
                    const bp_edge *e = &edges[act[i]];
                    if (!(e->dx_dy == 0.0f && e->ymin <= (double)y + 0.125 && bp_edge_ymax(e) > (double)y + 0.875)) plena = false;
                }
                bool igual_lw = (!lw_row && !c_lw) ||
                                (lw_row && c_lw && memcmp(lw_row, c_lw, 4u * sizeof(int)) == 0);
                int n, mn, mx;
                if (cache && plena && !cambio && igual_lw) {
                    n = c_n;
                    mn = c_mn;
                    mx = c_mx;
                } else {
                    n = c1_tramos(edges, act, act_len, lw_row, o->eo, y, l->w, t->xs, t->E, &mn, &mx);
                    t->q_ok = false;
                    cache = plena;
                    cambio = false;
                    c_n = n;
                    c_mn = mn;
                    c_mx = mx;
                    c_lw = lw_row;
                }
                if (recorte) c1_fila_recorte(l, t, y, t->E, n);
                else c1_fila_ruta(l, t, o, y, t->E, n, mn, mx);
            }
        } else {
            cache = false;
        }
        int keep = 0;
        for (int i = 0; i < act_len; i++) {
            if (bp_edge_ymax(&edges[act[i]]) > (double)(y + 1)) act[keep++] = act[i];
        }
        if (keep != act_len) cambio = true;
        act_len = keep;
    }
}

/* Columnas [*bx0, *bx1) que abarcan los vanos vivos de las filas [lo, hi). */
static void c1_caja(const bp_c1_lote *l, int lo, int hi, int *bx0, int *bx1) {
    int a = l->w, z = 0;
    for (int y = lo; y < hi; y++) {
        const c1_fila *f = &l->F[y];
        if (f->lx0 >= f->lx1) continue;
        if (f->lx0 < a) a = f->lx0;
        if (f->lx1 > z) z = f->lx1;
    }
    *bx0 = a;
    *bx1 = z;
}

/* ¿Sobrescribe el relleno de ruta toda la caja [lo, hi) x [bx0, bx1)? Solo cuando las aristas activas
 * son las mismas en todas sus filas, verticales y cubren las cuatro subfilas, y left_w es igual en
 * todas: entonces las aportaciones de cada fila son las de la fila lo (como la caché de filas). */
static bool c1_ruta_caja(bp_c1_lote *l, c1_tmp *t, const c1_op *o, int lo, int hi, int bx0, int bx1) {
    if (o->vacio || o->bm != BP_BM_NORMAL || lo < o->y0 || hi > o->y1 || bx0 >= bx1) return false;
    const bp_edge *edges = o->edges;
    int ne = o->ne;
    int *act = t->act;
    int act_len = 0, next_e = 0;
    while (next_e < ne && edges[next_e].ymin < (double)lo) {
        if (bp_edge_ymax(&edges[next_e]) > (double)lo) act[act_len++] = next_e;
        next_e++;
    }
    while (next_e < ne && edges[next_e].ymin < (double)(lo + 1)) act[act_len++] = next_e++;
    if (next_e < ne && edges[next_e].ymin < (double)hi) return false;
    for (int i = 0; i < act_len; i++) {
        const bp_edge *e = &edges[act[i]];
        if (!(e->dx_dy == 0.0f && e->ymin <= (double)lo + 0.125 &&
              bp_edge_ymax(e) > (double)(hi - 1) + 0.875)) return false;
    }
    const int *lw_lo = o->left_w ? &o->left_w[(size_t)lo * 4u] : NULL;
    if (lw_lo) {
        for (int y = lo + 1; y < hi; y++) {
            if (memcmp(&o->left_w[(size_t)y * 4u], lw_lo, 4u * sizeof(int)) != 0) return false;
        }
    }
    bool row_has_left = lw_lo && (lw_lo[0] | lw_lo[1] | lw_lo[2] | lw_lo[3]);
    if (act_len == 0 && !row_has_left) return false;
    int mn, mx;
    int n = c1_tramos(edges, act, act_len, lw_lo, o->eo, lo, l->w, t->xs, t->E, &mn, &mx);
    if (n == 0) return false;
    int ns = c1_segmentos(t->E, n, bx0, bx1, t->bp, t->S);
    for (int i = 0; i < ns; i++) {
        /* composite_straight_px sobrescribe (r, g, b, 1) */
        float cov = t->S[i].suma * 0.25f;
        if (cov <= 1e-6f) return false;
        if (cov > 1.0f) cov = 1.0f;
        float sa = o->a * cov;
        if (sa <= 1e-7f) return false;
        if (sa > 1.0f) sa = 1.0f;
        if (!(sa >= 0.9999f)) return false;
    }
    return true;
}

static void c1_tarea_franja(bp_c1_lote *l, int part, int bi) {
    int b0 = bi * l->bh;
    int b1 = b0 + l->bh;
    if (b1 > l->h) b1 = l->h;
    if (b0 >= b1) return;
    c1_tmp *t = &l->tmp[part];
    if (!l->filas_listas) {
        /* Primera tanda del lote: los vanos vivos de cada fila, desde la máscara. */
        for (int y = b0; y < b1; y++) {
            const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
            int a = 0, z = l->w;
            while (a < z && !m[a]) a++;
            while (z > a && !m[z - 1]) z--;
            l->F[y].lx0 = a < z ? a : 0;
            l->F[y].lx1 = a < z ? z : 0;
            l->F[y].pseq = 0;
            l->F[y].mseq = 0;
        }
        l->B[bi].bseq = 0;
    }
    int lo, hi, bx0 = 0, bx1 = 0;
    bool caja = false;
    c1_vivas(l, b0, b1, &lo, &hi);
    for (int k = 0; k < l->xnops && lo < hi; k++) {
        const c1_op *o = &l->xops[k];
        if (o->tipo == C1_RECORTE) {
            c1_franja_barrido(l, t, o, lo, hi);
            c1_vivas(l, lo, hi, &lo, &hi);
            caja = false;
            continue;
        }
        if (o->tipo == C1_RECTS ? (o->y1 <= lo || o->y0 >= hi) : (o->vacio || o->y1 <= lo || o->y0 >= hi)) continue;
        if (!caja) {
            c1_caja(l, lo, hi, &bx0, &bx1);
            caja = true;
        }
        bool toda = false;
        if (o->tipo == C1_RECTS) {
            if (o->rect_opaco) {
                const float *R = (const float *)(l->xarena + o->o_rect);
                for (int i = 0; i < o->nrect && !toda; i++) {
                    toda = c1_rect_cubre(l->w, l->h, lo, hi, bx0, bx1, R[i * 4], R[i * 4 + 1], R[i * 4 + 2], R[i * 4 + 3]);
                }
            }
        } else {
            toda = c1_ruta_caja(l, t, o, lo, hi, bx0, bx1);
        }
        if (toda) {
            /* K0 sobrescribe con el mismo color todos los píxeles vivos de la franja. */
            c1_banda *bd = &l->B[bi];
            bd->rgb[0] = o->r;
            bd->rgb[1] = o->g;
            bd->rgb[2] = o->b;
            bd->bseq = o->seq;
#ifdef KRIPTA_C1_DIAG
            atomic_fetch_add(&l->d_pend, hi - lo);
#endif
            continue;
        }
        if (o->tipo == C1_RECTS) {
            int ya = lo > o->y0 ? lo : o->y0;
            int yb = hi < o->y1 ? hi : o->y1;
            for (int y = ya; y < yb; y++) {
                if (l->F[y].lx0 < l->F[y].lx1) c1_fila_rects(l, t, o, y);
            }
        } else {
            c1_franja_barrido(l, t, o, lo, hi);
        }
    }
}

static void c1_tarea_materializar(bp_c1_lote *l, int part, int bi) {
    (void)part;
    int b0 = bi * l->bh;
    int b1 = b0 + l->bh;
    if (b1 > l->h) b1 = l->h;
    for (int y = b0; y < b1; y++) c1_materializar_fila(l, y, l->seq + 1);
}

/* Fase A: aristas de K0 (build_clipped_edges, como bp_rast_clip_path y como la ruta estándar de
 * bp_rast_fill_path con una sola banda) y filas de los rectángulos. */
static void c1_tarea_aristas(bp_c1_lote *l, int part, int k) {
    (void)part;
    c1_op *o = &l->xops[k];
    if (o->tipo == C1_RECTS) {
        const float *R = (const float *)(l->xarena + o->o_rect);
        int y0 = l->h, y1 = 0;
        for (int i = 0; i < o->nrect; i++) {
            float x0 = R[i * 4], fy0 = R[i * 4 + 1], x1 = R[i * 4 + 2], fy1 = R[i * 4 + 3];
            if (x1 <= 0.0f || x0 >= (float)l->w || fy1 <= 0.0f || fy0 >= (float)l->h) continue;
            if (fy0 < 0.0f) fy0 = 0.0f;
            if (fy1 > (float)l->h) fy1 = (float)l->h;
            int iy0 = (int)fy0;
            int iy1 = (int)fy1;
            if ((float)iy1 < fy1) iy1++;
            if (iy1 > l->h) iy1 = l->h;
            if (iy0 < y0) y0 = iy0;
            if (iy1 > y1) y1 = iy1;
        }
        o->y0 = y0;
        o->y1 = y1;
        return;
    }
    if (o->nsubs == 0) {
        o->vacio = true;
        return;
    }
    bp_path p;
    memset(&p, 0, sizeof(p));
    p.pts = (bp_pt *)(l->xarena + o->o_pts);
    p.pt_len = p.pt_cap = o->npts;
    p.subs = (bp_subpath *)(l->xarena + o->o_subs);
    p.sub_len = p.sub_cap = o->nsubs;
    int ne = 0, y0 = 0, y1 = 0;
    int *left_w = NULL;
    bp_edge *edges = build_clipped_edges(&p, o->ctm, l->w, l->h, &ne, &y0, &y1, &left_w);
    if ((!edges && !left_w) || y0 >= y1) {
        free(edges);
        free(left_w);
        o->vacio = true;
        return;
    }
    o->edges = edges;
    o->left_w = left_w;
    o->ne = ne;
#if defined(KRIPTA_KP2_CEB)
    o->kp2_hmax = kp2_hmax(edges, ne);
#endif
    o->y0 = y0;
    o->y1 = y1;
}

/* crear: si aún no hay grupo, se crea (solo para tandas con trabajo suficiente: crear los hilos
 * cuesta más que ejecutar en serie un lote de pocas operaciones). */
#define C1_MIN_GRUPO 32
static void c1_preparar_grupo(bp_c1_lote *l, bool crear) {
    if (!l->grupo_ok && crear && l->nt >= 2) {
        l->np = l->nt > C1_MAX_PART ? C1_MAX_PART : l->nt;
        c1_grupo_crear(l);
    }
    if (!l->grupo_ok) l->np = 1;
    l->bh = KRIPTA_C1_FILAS;
    l->nb = (l->h + l->bh - 1) / l->bh;
}

/* Ejecuta la tanda x (fases A y B) con el grupo; part 0 es quien llama. */
static void c1_ejecutar_x(bp_c1_lote *l, bool grupo) {
    for (int i = 0; i < l->np; i++) {
        if (!c1_tmp_asegurar(&l->tmp[i], 256, l->w)) {
            /* Sin memoria para el trabajo por fila: las operaciones se ejecutan con K0. */
            l->np = i;
            break;
        }
    }
#ifdef KRIPTA_C1_DIAG
    atomic_fetch_add(&l->d_tandas, 1);
    struct timespec c1t0, c1t1, c1t2;
    clock_gettime(CLOCK_MONOTONIC, &c1t0);
#endif
    c1_correr(l, c1_tarea_aristas, l->xnops, grupo && l->xnops >= 8);
#ifdef KRIPTA_C1_DIAG
    clock_gettime(CLOCK_MONOTONIC, &c1t1);
#endif
    for (int k = 0; k < l->xnops; k++) {
        c1_op *o = &l->xops[k];
        if (o->ne + 1 > 0) {
            for (int i = 0; i < l->np; i++) c1_tmp_asegurar(&l->tmp[i], o->ne + 1, l->w);
        }
    }
    c1_correr(l, c1_tarea_franja, l->nb, grupo);
#ifdef KRIPTA_C1_DIAG
    clock_gettime(CLOCK_MONOTONIC, &c1t2);
    l->d_ns_a += (c1t1.tv_sec - c1t0.tv_sec) * 1000000000LL + (c1t1.tv_nsec - c1t0.tv_nsec);
    l->d_ns_b += (c1t2.tv_sec - c1t1.tv_sec) * 1000000000LL + (c1t2.tv_nsec - c1t1.tv_nsec);
#endif
    l->filas_listas = true;
    for (int k = 0; k < l->xnops; k++) {
        free(l->xops[k].edges);
        free(l->xops[k].left_w);
    }
    l->xnops = 0;
}

static void *c1_coordinador(void *arg) {
    bp_c1_lote *l = (bp_c1_lote *)arg;
    pthread_mutex_lock(&l->mu);
    for (;;) {
        while (!l->salir && !l->trabajo) pthread_cond_wait(&l->cv_trabajo, &l->mu);
        if (l->salir) break;
        pthread_mutex_unlock(&l->mu);
        c1_ejecutar_x(l, true);
        pthread_mutex_lock(&l->mu);
        l->trabajo = false;
        pthread_cond_signal(&l->cv_hecho);
    }
    pthread_mutex_unlock(&l->mu);
    return NULL;
}

/* Espera a que acabe la tanda en ejecución (si la hay). */
static void c1_esperar(bp_c1_lote *l) {
    if (!l->coord_ok) return;
    pthread_mutex_lock(&l->mu);
    while (l->trabajo) pthread_cond_wait(&l->cv_hecho, &l->mu);
    pthread_mutex_unlock(&l->mu);
}

static void c1_ejecutar(bp_c1_lote *l) {
    if (l->nops == 0) return;
    c1_esperar(l);
    c1_preparar_grupo(l, l->nops >= C1_MIN_GRUPO);
    bool grupo = l->grupo_ok;
    /* La tanda guardada pasa a ejecutarse; se guarda la siguiente en los búferes de la anterior. */
    c1_op *to = l->ops; l->ops = l->xops; l->xops = to;
    int tc = l->cap_ops; l->cap_ops = l->xcap_ops; l->xcap_ops = tc;
    uint8_t *ta = l->arena; l->arena = l->xarena; l->xarena = ta;
    size_t tac = l->arena_cap; l->arena_cap = l->xarena_cap; l->xarena_cap = tac;
    l->xnops = l->nops;
    l->nops = 0;
    l->arena_len = 0;
    if (grupo && !l->coord_ok && l->grupo_ok) {
        pthread_cond_init(&l->cv_trabajo, NULL);
        pthread_cond_init(&l->cv_hecho, NULL);
        l->trabajo = false;
        if (bp_pthread_create_small(&l->coord, c1_coordinador, l) == 0) {
            l->coord_ok = true;
        } else {
            pthread_cond_destroy(&l->cv_trabajo);
            pthread_cond_destroy(&l->cv_hecho);
        }
    }
    if (!l->coord_ok) {
        c1_ejecutar_x(l, grupo);
        return;
    }
    pthread_mutex_lock(&l->mu);
    l->trabajo = true;
    pthread_cond_signal(&l->cv_trabajo);
    pthread_mutex_unlock(&l->mu);
}

/* ---------------------------------------------------------------- API */

bp_c1_lote *bp_c1_lote_crear(void) {
    bp_c1_lote *l = (bp_c1_lote *)calloc(1, sizeof(bp_c1_lote));
    return l;
}

void bp_c1_lote_destruir(bp_c1_lote *l) {
    if (!l) return;
    bp_c1_vaciar(l);
#ifdef KRIPTA_C1_DIAG
    fprintf(stderr, "[C1] recortes=%lld rutas=%lld rects=%lld tandas=%lld filas_pendientes=%lld "
            "filas_compuestas=%lld matados=%lld hilos=%d | aristas=%.1f franjas=%.1f materializar=%.1f ms\n",
            (long long)l->d_recortes, (long long)l->d_rutas, (long long)l->d_rects, (long long)l->d_tandas,
            (long long)l->d_pend, (long long)l->d_compuesta, (long long)l->d_matados, l->np,
            l->d_ns_a / 1e6, l->d_ns_b / 1e6, l->d_ns_mat / 1e6);
#endif
    c1_grupo_destruir(l);
    for (int i = 0; i < C1_MAX_PART; i++) c1_tmp_liberar(&l->tmp[i]);
    free(l->ops);
    free(l->arena);
    free(l->xops);
    free(l->xarena);
    free(l->F_mem);
    free(l->B_mem);
    free(l);
}

bool bp_c1_abrir(bp_c1_lote *l, const void *dueno, uint8_t *mask, bp_surface *surf, int num_threads) {
    if (!l || !mask || !surf || !surf->rgba || surf->premul || surf->w <= 0 || surf->h <= 0) return false;
    if (l->activo) bp_c1_vaciar(l);
    if (l->tmp[0].rc && l->w != surf->w) {
        for (int i = 0; i < C1_MAX_PART; i++) c1_tmp_liberar(&l->tmp[i]);
    }
    if (surf->h > l->filas_cap) {
        free(l->F_mem);
        l->F_mem = malloc((size_t)surf->h * sizeof(c1_fila) + 64u);
        if (!l->F_mem) {
            l->F = NULL;
            l->filas_cap = 0;
            return false;
        }
        l->F = (c1_fila *)(((uintptr_t)l->F_mem + 63u) & ~(uintptr_t)63u);
        l->filas_cap = surf->h;
    }
    int nb = (surf->h + KRIPTA_C1_FILAS - 1) / KRIPTA_C1_FILAS;
    if (nb > l->bandas_cap) {
        free(l->B_mem);
        l->B_mem = malloc((size_t)nb * sizeof(c1_banda) + 64u);
        if (!l->B_mem) {
            l->B = NULL;
            l->bandas_cap = 0;
            return false;
        }
        l->B = (c1_banda *)(((uintptr_t)l->B_mem + 63u) & ~(uintptr_t)63u);
        l->bandas_cap = nb;
    }
    l->dueno = dueno;
    l->mask = mask;
    l->rgba = surf->rgba;
    l->w = surf->w;
    l->h = surf->h;
    if (l->nt != num_threads) {
        c1_grupo_destruir(l);
        l->nt = num_threads;
    }
    l->nops = 0;
    l->arena_len = 0;
    l->filas_listas = false;
    l->activo = true;
    return true;
}

bool bp_c1_abierto(const bp_c1_lote *l, const void *dueno, const uint8_t *mask) {
    if (!l || !l->activo) return false;
    if (!dueno) return true;
    return l->dueno == dueno && l->mask == mask;
}

static void c1_quizas_ejecutar(bp_c1_lote *l) {
    if (l->nops >= KRIPTA_C1_OPS || l->arena_len >= C1_ARENA_MAX) c1_ejecutar(l);
}

bool bp_c1_meter_recorte(bp_c1_lote *l, const bp_path *path, bp_mat ctm, bool even_odd) {
    if (!l || !l->activo || !path) return false;
    c1_op *o = c1_op_nueva(l);
    if (!o) return false;
    o->tipo = C1_RECORTE;
    o->eo = even_odd;
    o->ctm = ctm;
    if (path->sub_len > 0 && !c1_copiar_ruta(l, o, path)) return false;
    l->nops++;
    l->seq = o->seq;
#ifdef KRIPTA_C1_DIAG
    atomic_fetch_add(&l->d_recortes, 1);
#endif
    c1_quizas_ejecutar(l);
    return true;
}

bool bp_c1_meter_ruta(bp_c1_lote *l, const bp_path *path, bp_mat ctm, bool even_odd,
                      float r, float g, float b, float a, bp_blend_mode bm) {
    if (!l || !l->activo || !path) return false;
    /* bp_rast_fill_path: sin nada que pintar, K0 vuelve sin tocar la superficie. */
    if (path->sub_len == 0 || a <= 1e-7f) return true;
    /* Solo la ruta estándar de K0 (una banda de aristas); las demás, con K0. */
    if (path->sub_len == 1 && BP_SUB_COUNT(&path->subs[0]) >= 3 && BP_SUB_COUNT(&path->subs[0]) <= 16) {
        int n = BP_SUB_COUNT(&path->subs[0]);
        double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
        for (int i = 0; i < n; i++) {
            bp_pt sp = path->pts[path->subs[0].start + i];
            double dx, dy;
            bp_mat_apply(ctm, sp.x, sp.y, &dx, &dy);
            if (dx < minx) minx = dx;
            if (dx > maxx) maxx = dx;
            if (dy < miny) miny = dy;
            if (dy > maxy) maxy = dy;
        }
        /* Margen amplio: cerca de la ruta rápida 1 de K0 (fuera de la página o <= 1,2 px), K0. */
        if (maxx <= 1.0 || minx >= (double)l->w - 1.0 || maxy <= 1.0 || miny >= (double)l->h - 1.0) return false;
        if (maxx - minx <= 2.0 && maxy - miny <= 2.0) return false;
    }
    if (path->sub_len >= 1000) return false;                    /* try_fast_thin_fill */
    if (path->pt_len >= 200000 && l->h >= 256 && l->nt <= 2) return false; /* bandas de aristas */
#ifdef KRIPTA_K27
    if (path->k27) return false;
#endif
    c1_op *o = c1_op_nueva(l);
    if (!o) return false;
    o->tipo = C1_RUTA;
    o->eo = even_odd;
    o->ctm = ctm;
    o->r = r;
    o->g = g;
    o->b = b;
    o->a = a;
    o->bm = bm;
    if (!c1_copiar_ruta(l, o, path)) return false;
    l->nops++;
    l->seq = o->seq;
#ifdef KRIPTA_C1_DIAG
    atomic_fetch_add(&l->d_rutas, 1);
#endif
    c1_quizas_ejecutar(l);
    return true;
}

float *bp_c1_rects_reservar(bp_c1_lote *l, int n) {
    if (!l || !l->activo || n <= 0) return NULL;
    size_t off;
    float *p = (float *)c1_arena_reservar(l, (size_t)n * 4u * sizeof(float), &off);
    if (!p) return NULL;
    l->rect_pend = off;
    return p;
}

bool bp_c1_meter_rects(bp_c1_lote *l, int n, float r, float g, float b, float a) {
    if (!l || !l->activo || n <= 0) return false;
    c1_op *o = c1_op_nueva(l);
    if (!o) return false;
    o->tipo = C1_RECTS;
    o->nrect = n;
    o->o_rect = l->rect_pend;
    o->r = r;
    o->g = g;
    o->b = b;
    o->a = a;
    o->bm = BP_BM_NORMAL;
    {
        /* bp_rect_batch_composite con cobertura y máscara llenas. */
        volatile uint16_t cv_v = 65535u;
        volatile uint8_t cm_v = 255u;
        uint16_t cv = cv_v;
        uint8_t cm = cm_v;
        const float inv65535 = 1.0f / 65535.0f;
        float c = (float)cv * inv65535;
        c *= (float)cm * (1.0f / 255.0f);
        float sa = c * a;
        o->rect_opaco = (sa > 0.0f && sa >= 0.9999f);
    }
    l->nops++;
    l->seq = o->seq;
#ifdef KRIPTA_C1_DIAG
    atomic_fetch_add(&l->d_rects, 1);
#endif
    c1_quizas_ejecutar(l);
    return true;
}

void bp_c1_vaciar(bp_c1_lote *l) {
    if (!l || !l->activo) return;
    if (l->nops > 0) c1_ejecutar(l);
    c1_esperar(l);
    if (l->filas_listas) {
#ifdef KRIPTA_C1_DIAG
        struct timespec c1t0, c1t1;
        clock_gettime(CLOCK_MONOTONIC, &c1t0);
#endif
        c1_preparar_grupo(l, false);
        c1_correr(l, c1_tarea_materializar, l->nb, l->grupo_ok);
#ifdef KRIPTA_C1_DIAG
        clock_gettime(CLOCK_MONOTONIC, &c1t1);
        l->d_ns_mat += (c1t1.tv_sec - c1t0.tv_sec) * 1000000000LL + (c1t1.tv_nsec - c1t0.tv_nsec);
#endif
    }
    l->activo = false;
    l->filas_listas = false;
    l->nops = 0;
    l->arena_len = 0;
    l->mask = NULL;
    l->dueno = NULL;
}
