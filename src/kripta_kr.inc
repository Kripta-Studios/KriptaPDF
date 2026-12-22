/* SPDX-License-Identifier: AGPL-3.0-only */
/* KR, relleno por rejilla de vueltas (Kripta Studios, 2026-12-22). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie),
 * AGPL-3.0-only. bp_rast.c lo incluye justo antes de bp_rast_fill_path.
 *
 * Qué es. La barrida de K0 sin ordenar los cortes. En las mismas BP_K0_SUBFILAS subfilas por fila, cada corte suma el
 * sentido de su arista en una rejilla de S = 1 << KRIPTA_KR_LS subcolumnas por píxel; el prefijo de la subfila es el
 * número de vueltas en el centro de cada subcolumna, y la regla de relleno se aplica muestra a muestra. La cobertura
 * es la fracción de muestras de dentro: como la de K0, con los extremos de cada tramo redondeados a 1/S de píxel.
 *
 * Cuándo. Solo por coste (ov2_caro: KRIPTA_OV2_MIN_ACT aristas activas de media por fila), con cualquier regla, alfa y
 * modo de fusión. Los demás paths los pinta K0.
 *
 * Exactitud. El número de vueltas de cada muestra es exacto. Las celdas son de 16 bits y se vigila que quepan (el
 * margen de kr_curso y las sumas de kr_contar_); la fila que no cabe se rehace con celdas de 32 (kr_fila32).
 *
 * Precisión. La x de un corte se cuenta en float y en subcolumnas: x en el comienzo de la pareja más paso por
 * subfilas. Las aristas se recortan a [-1, w + 1] px, así que con (w + 2) S <= 2^20 el redondeo de la x inicial no
 * pasa de 1/32 de subcolumna, el del paso de 1/16 y el del resultado de 1/32: en total, 1/8. Si la superficie es más
 * ancha se baja S hasta cumplirlo, y si ni con 64 subcolumnas cabe (más de 16 382 px), la pinta K0.
 *
 * Parejas. Dos aristas seguidas del path, de sentidos opuestos y cercanas (los dos lados de un contorno fino) van
 * juntas: donde caen en la misma subcolumna se anulan y no hay que tocar la rejilla. Es solo velocidad: la suma es
 * la misma.
 *
 * Anillo. Cada fila recorre los bloques de parejas de izquierda a derecha y resuelve los píxeles en cuanto ningún
 * bloque pendiente puede tocarlos, así que basta una rejilla de KR_ANILLO píxeles, reutilizada en anillo, que cabe en
 * la caché. Los cortes de los pocos bloques más anchos se apuntan antes, por píxeles, y entran al resolver el suyo.
 *
 * Determinismo. Los trozos de path y el orden de las parejas no dependen de los hilos, la posición de cada corte sale
 * de su pareja y de su subfila, y lo demás son sumas de enteros: el mismo dibujo con cualquier número de hilos. En
 * x86-64 las cuentas en coma flotante van fundidas o fijadas (kripta_x86.h): el mismo con cualquier -march. */
#ifndef BP_KR_INC
#define BP_KR_INC

#include <stdatomic.h>

#include "kripta_kr_resolver.inc"

#define KR_BLQ 256                /* parejas por bloque (múltiplo de 16) */
#define KR_TROZO 32768            /* tramos del path por trozo (más si pasaran de KR_TROZOS_MAX trozos) */
#define KR_TROZOS_MAX 256
#define KR_CLASES 20              /* clases de altura de las parejas: potencias de dos de subfilas */
#define KR_CASILLAS_LOG2 6        /* tope de la cuadrícula de cada cubo: 64 x 64 casillas */
#define KR_ANILLO 128             /* píxeles de la rejilla en anillo (potencia de dos)... */
#define KR_ANILLO_CELDAS (1 << 16)   /* ...y tope de sus celdas por subfila */
#define KR_ANCHOS 1024            /* bloques más anchos que el anillo que caben en la lista de una fila */
#define KR_NSUB BP_K0_SUBFILAS
#define KR_LS_MIN 6               /* lo que piden los núcleos vectoriales del resolver */
#define KR_CELDAS_MAX (1 << 20)   /* (ancho + 2) << ls: ver «Precisión» */
#if KRIPTA_KR_LS < KR_LS_MIN || KRIPTA_KR_LS > 10
#error "KR: KRIPTA_KR_LS fuera de rango"
#endif

/* De qué son los lados a y b: dos aristas de sentidos opuestos (a suma y b resta) o una suelta (a), que suma o resta. */
enum { KR_DOS, KR_SUMA, KR_RESTA, KR_TIPOS };

/* Pareja: x de cada lado, en subcolumnas (+ 1/2, para truncar), en la subfila ta y su paso por subfila; cuenta en las
 * subfilas [ta, tb). En la suelta, b es el tope de la derecha. cas: su casilla (kr_casilla). */
typedef struct kr_par { float xa, da, xb, db, ta, tb; int tipo, cas; } kr_par;

/* Las parejas, por bloques de vectores de un solo tipo. */
typedef struct kr_bloque { float xa[KR_BLQ], da[KR_BLQ], xb[KR_BLQ], db[KR_BLQ], ta[KR_BLQ], tb[KR_BLQ]; } kr_bloque;
typedef struct kr_tramo {
    int lo, hi, lo2, hi2;         /* activa alguna en [lo, hi); todas en [lo2, hi2) */
    int tipo;
    double x0, m0, x1, m1;        /* en la subfila t, todos los lados caen en [x0 + m0 (t - lo), x1 + m1 (t - lo)] */
} kr_tramo;

typedef struct kr_arista { double x0, y0, dx; int u, v, dir; } kr_arista;   /* corta las subfilas [u, v) */

typedef struct kr_trozo {
    int si, i, n_tramos;          /* primer tramo del trozo (subpath y punto) y cuántos */
    kr_par *p;
    int n;
    int *izq;                     /* vueltas a la izquierda de x = 0: diferencias por subfila (NULL: ninguna) */
    kr_arista pend;               /* arista a la espera de pareja */
    bool hay, fallo;              /* fallo: sin memoria o con coordenadas enormes */
} kr_trozo;

typedef struct kr_ctx {
    const bp_path *path;
    bp_mat ctm;
    int w, T;                     /* ancho; subfilas de la superficie */
    int ls;                       /* log2 de las subcolumnas por píxel */
    int32_t ws;                   /* celdas por subfila; la celda ws recoge lo que cae a la derecha */
    kr_trozo *tr;
    int ntr;
    int *cubos;                   /* parejas de cada trozo en cada cubo (kr_cubo) */
    int ncub, smin, base[KR_CLASES];
    int *cas0;                    /* primera casilla del cubo << 4 | log2 del lado de su cuadrícula */
    int *casillas;                /* parejas de cada trozo en cada casilla; después, dónde va la primera */
    int ncas;
    float por_ws;
    kr_bloque *blq;
    kr_tramo *tm;
    int nblq, fin[KR_TIPOS];      /* fin: primer bloque tras los de cada tipo */
    int npar[KR_TIPOS];
    int32_t anillo;               /* celdas de la rejilla en anillo, por subfila */
    int *izq;                     /* vueltas a la izquierda, por subfila */
    int y1;
    char *mem;                    /* un puesto de tam bytes por hilo */
    size_t tam;
    uint8_t (*lut)[16];
    bool par_impar;
    bp_surface *surf;
    const uint8_t *clip;
    float r, g, b, a;
    bp_blend_mode bm;
    atomic_int fila, fallo;
} kr_ctx;

/* El valor ya redondeado, sin fundir ni reasociar. */
static inline double kr_fijo(double x) { BP_FIJARF(x); return x; }

/* ---------------------------------------------------------------- del path a las parejas */

static inline double kr_x(const kr_arista *e, int t) {
    return BP_SUMA(e->x0, kr_fijo(kr_fijo(((double)t + 0.5) * 0.25) - e->y0), e->dx);
}

static void kr_izquierda(const kr_ctx *c, kr_trozo *t, int dir, int u, int v) {
    if (u >= v) return;
    if (!t->izq) t->izq = (int *)calloc((size_t)c->T + 1, sizeof(int));
    if (!t->izq) { t->fallo = true; return; }
    t->izq[u] += dir;
    t->izq[v] -= dir;
}

/* La pareja de e y f (NULL: e va suelta) en [u, v). */
static inline void kr_poner(const kr_ctx *c, kr_trozo *t, const kr_arista *e, const kr_arista *f, int u, int v) {
    if (u >= v) return;
    const double S = (double)(1 << c->ls);
    const kr_arista *a = f && e->dir < 0 ? f : e, *b = a == e ? f : e;
    kr_par *p = &t->p[t->n++];
    p->xa = (float)(kr_fijo(kr_x(a, u) * S) + 0.5);
    p->da = (float)kr_fijo(a->dx * (0.25 * S));
    p->xb = b ? (float)(kr_fijo(kr_x(b, u) * S) + 0.5) : (float)c->ws;
    p->db = b ? (float)kr_fijo(b->dx * (0.25 * S)) : 0.0f;
    p->ta = (float)u;
    p->tb = (float)v;
    p->tipo = b ? KR_DOS : (a->dir > 0 ? KR_SUMA : KR_RESTA);
}

/* Cada dos aristas dejan como mucho tres parejas: la común y un resto por cada extremo. */
static inline void kr_emparejar(const kr_ctx *c, kr_trozo *t, const kr_arista *e) {
    if (!t->hay) { t->pend = *e; t->hay = true; return; }
    const kr_arista *p = &t->pend;
    const int lp = p->v - p->u, le = e->v - e->u;
    if (le <= 2 && lp > 2) { kr_poner(c, t, e, NULL, e->u, e->v); return; }   /* la base de una aguja: p sigue esperando */
    const int u = p->u > e->u ? p->u : e->u, v = p->v < e->v ? p->v : e->v;
    if (p->dir != e->dir && v > u && (int64_t)(v - u) * 4 >= (int64_t)(lp > le ? lp : le) * 3 &&
        fabs(kr_x(p, (u + v) / 2) - kr_x(e, (u + v) / 2)) <= 1.0) {
        kr_poner(c, t, p, NULL, p->u, u);
        kr_poner(c, t, e, NULL, e->u, u);
        kr_poner(c, t, p, NULL, v, p->v);
        kr_poner(c, t, e, NULL, v, e->v);
        kr_poner(c, t, p, e, u, v);
        t->hay = false;
        return;
    }
    kr_poner(c, t, p, NULL, p->u, p->v);
    t->pend = *e;
}

static inline int kr_acotar(double x, int lo, int hi) { return x <= (double)lo ? lo : (x >= (double)hi ? hi : (int)x); }

/* |x| >= 2^40, infinito o NaN, por los bits: con -ffast-math las comparaciones no los ven. */
static inline bool kr_enorme(double x) {
    uint64_t u;
    memcpy(&u, &x, sizeof(u));
    return (u >> 52 & 0x7FFu) >= 1023u + 40u;
}

/* El tramo (xp, yp)-(xq, yq), en píxeles. */
static inline void kr_tramo_path(const kr_ctx *c, kr_trozo *t, double xp, double yp, double xq, double yq) {
    if (!(fabs(yp - yq) >= 1e-12)) return;
    kr_arista e;
    e.dir = yp < yq ? 1 : -1;
    const double x1 = e.dir > 0 ? xq : xp, y1 = e.dir > 0 ? yq : yp;
    e.x0 = e.dir > 0 ? xp : xq;
    e.y0 = e.dir > 0 ? yp : yq;
    e.u = kr_acotar(ceil(4.0 * e.y0 - 0.5), 0, c->T);
    e.v = kr_acotar(ceil(4.0 * y1 - 0.5), 0, c->T);
    if (e.u >= e.v) return;
    e.dx = kr_fijo(kr_fijo(x1 - e.x0) / kr_fijo(y1 - e.y0));
    const double w = (double)c->w, xu = kr_x(&e, e.u), xv = kr_x(&e, e.v - 1);
    if (xu <= 0.0 && xv <= 0.0) { kr_izquierda(c, t, e.dir, e.u, e.v); return; }
    if (xu >= w && xv >= w) return;
    if (xu < -1.0 || xv < -1.0 || xu > w + 1.0 || xv > w + 1.0) {
        /* Solo las subfilas con x en [-1, w + 1] («Precisión»): antes son vueltas a la izquierda y después no cuentan. */
        const double ti = kr_fijo(4.0 * kr_fijo(e.y0 + kr_fijo(kr_fijo(-1.0 - e.x0) / e.dx))) - 0.5;
        const double td = kr_fijo(4.0 * kr_fijo(e.y0 + kr_fijo(kr_fijo(kr_fijo(w + 1.0) - e.x0) / e.dx))) - 0.5;
        const int u = e.u, v = e.v;
        if (e.dx > 0.0) {
            e.u = kr_acotar(ceil(ti), u, v);
            e.v = kr_acotar(floor(td) + 1.0, u, v);
            kr_izquierda(c, t, e.dir, u, e.u);
        } else {
            e.u = kr_acotar(ceil(td), u, v);
            e.v = kr_acotar(floor(ti) + 1.0, u, v);
            kr_izquierda(c, t, e.dir, e.v, v);
        }
        if (e.u >= e.v) return;
    }
    kr_emparejar(c, t, &e);
}

/* Orden de las parejas: por tipo; luego por cubo (clase de altura y, en ella, subfila en que empiezan), y así las filas se
 * saltan los bloques que no las tocan; en el cubo, por casilla de una cuadrícula (x donde empieza, x donde acaba) por una
 * curva de Hilbert, y así las de un bloque van juntas en todas las filas y sus celdas caben en la caché. */
static inline int kr_cubo(const kr_ctx *c, const kr_par *p) {
    const int ta = (int)p->ta, l = (int)p->tb - ta;
    int s = 31 - __builtin_clz((unsigned)l);
    if (s < c->smin) s = c->smin;
    return p->tipo * (c->ncub / KR_TIPOS) + c->base[s] + (ta >> s);
}

/* Puesto de la casilla (x, y) en la curva de Hilbert de lado x lado casillas (lado, potencia de dos): casillas seguidas
 * son vecinas, y así un bloque de varias nunca salta de una punta a otra. */
static inline int kr_hilbert(int lado, int x, int y) {
    int d = 0;
    for (int s = lado >> 1; s > 0; s >>= 1) {
        const int rx = (x & s) != 0, ry = (y & s) != 0;
        d += s * s * ((3 * rx) ^ ry);
        x &= s - 1;
        y &= s - 1;
        if (!ry) {
            const int v = rx ? s - 1 - x : x;
            x = rx ? s - 1 - y : y;
            y = v;
        }
    }
    return d;
}

static inline int kr_casilla(const kr_ctx *c, const kr_par *p) {
    const int q = c->cas0[kr_cubo(c, p)], lado = 1 << (q & 15);
    const float dt = p->tb - p->ta, xa1 = p->xa + p->da * dt, xb1 = p->xb + p->db * dt;
    const float x0 = p->xa < p->xb ? p->xa : p->xb, x1 = xa1 < xb1 ? xa1 : xb1;
    int i = (int)(x0 * c->por_ws * (float)lado), j = (int)(x1 * c->por_ws * (float)lado);
    i = i < 0 ? 0 : (i >= lado ? lado - 1 : i);
    j = j < 0 ? 0 : (j >= lado ? lado - 1 : j);
    return (q >> 4) + kr_hilbert(lado, i, j);
}

static inline void kr_extraer_(kr_ctx *c, int k) {
    kr_trozo *t = &c->tr[k];
    const bp_path *path = c->path;
    const bp_mat m = c->ctm;
    int quedan = t->n_tramos, i = t->i;
    for (int si = t->si; quedan > 0 && !t->fallo && si < path->sub_len; si++, i = 0) {
        const int cnt = BP_SUB_COUNT(&path->subs[si]);
        if (cnt < 2) continue;
        const bp_pt *p = &path->pts[path->subs[si].start];
        double x0 = BP_AFIN(m.a, p[i].x, m.c, p[i].y, m.e), y0 = BP_AFIN(m.b, p[i].x, m.d, p[i].y, m.f);
        if (kr_enorme(x0) || kr_enorme(y0)) { t->fallo = true; break; }
        for (; i < cnt && quedan > 0; i++, quedan--) {
            const bp_pt *q = &p[i + 1 == cnt ? 0 : i + 1];
            const double x1 = BP_AFIN(m.a, q->x, m.c, q->y, m.e), y1 = BP_AFIN(m.b, q->x, m.d, q->y, m.f);
            if (kr_enorme(x1) || kr_enorme(y1)) { t->fallo = true; break; }
            kr_tramo_path(c, t, x0, y0, x1, y1);
            x0 = x1;
            y0 = y1;
        }
    }
    if (t->hay) kr_poner(c, t, &t->pend, NULL, t->pend.u, t->pend.v);
    if (t->fallo) atomic_store(&c->fallo, 1);
    int *cub = c->cubos + (size_t)k * (size_t)c->ncub;
    for (int j = 0; j < t->n; j++) cub[kr_cubo(c, &t->p[j])]++;
}
BP_X86_VERSION(void, kr_extraer_, (kr_ctx *c, int k), (c, k))
static void kr_extraer(void *vctx, int k) { BP_X86_LLAMAR(kr_extraer_, ((kr_ctx *)vctx, k)); }

static void kr_contar_casillas(void *vctx, int k) {
    kr_ctx *c = (kr_ctx *)vctx;
    const kr_trozo *t = &c->tr[k];
    int *cas = c->casillas + (size_t)k * (size_t)c->ncas;
    for (int j = 0; j < t->n; j++) cas[t->p[j].cas = kr_casilla(c, &t->p[j])]++;
}

/* Las parejas del trozo k, a su sitio en los bloques. */
static void kr_colocar(void *vctx, int k) {
    kr_ctx *c = (kr_ctx *)vctx;
    const kr_trozo *t = &c->tr[k];
    int *cas = c->casillas + (size_t)k * (size_t)c->ncas;
    for (int j = 0; j < t->n; j++) {
        const kr_par *p = &t->p[j];
        const int s = cas[p->cas]++, i = s % KR_BLQ;
        kr_bloque *b = &c->blq[s / KR_BLQ];
        b->xa[i] = p->xa; b->da[i] = p->da;
        b->xb[i] = p->xb; b->db[i] = p->db;
        b->ta[i] = p->ta; b->tb[i] = p->tb;
    }
}

/* Parejas de verdad del bloque j; las demás son relleno. */
static inline int kr_llenas(const kr_ctx *c, int j, int tipo) {
    const int n = c->npar[tipo] - (j - (tipo ? c->fin[tipo - 1] : 0)) * KR_BLQ;
    return n < KR_BLQ ? n : KR_BLQ;
}

/* Rellena el bloque j con parejas que siempre se anulan y mide sus filas y dónde cae. El mínimo de unas rectas es
 * cóncavo y el máximo convexo: entre dos subfilas, la recta que une sus valores en ellas los acota. */
static void kr_medir(void *vctx, int j) {
    kr_ctx *c = (kr_ctx *)vctx;
    kr_bloque *b = &c->blq[j];
    kr_tramo *m = &c->tm[j];
    m->tipo = 0;
    while (j >= c->fin[m->tipo]) m->tipo++;
    const int n = kr_llenas(c, j, m->tipo);
    float a0 = b->ta[0], a1 = a0, b0 = b->tb[0], b1 = b0;
    for (int i = 1; i < n; i++) {
        a0 = b->ta[i] < a0 ? b->ta[i] : a0;
        a1 = b->ta[i] > a1 ? b->ta[i] : a1;
        b0 = b->tb[i] < b0 ? b->tb[i] : b0;
        b1 = b->tb[i] > b1 ? b->tb[i] : b1;
    }
    m->lo = (int)a0; m->hi = (int)b1; m->lo2 = (int)a1; m->hi2 = (int)b0;
    double x[2][2] = {{1e300, 1e300}, {-1e300, -1e300}};
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 2; k++) {
            const double dt = (double)(k ? b1 : a0) - (double)b->ta[i];
            const double xa = (double)b->xa[i] + dt * (double)b->da[i], xb = (double)b->xb[i] + dt * (double)b->db[i];
            const double mn = m->tipo == KR_DOS && xb < xa ? xb : xa, mx = m->tipo == KR_DOS && xb > xa ? xb : xa;
            x[0][k] = mn < x[0][k] ? mn : x[0][k];
            x[1][k] = mx > x[1][k] ? mx : x[1][k];
        }
    /* el margen cubre el redondeo de los núcleos, que cuentan en float */
    const double alto = (double)(m->hi - m->lo), mas = 2.0 + (double)c->ws * (1.0 / 1048576.0);
    m->x0 = x[0][0] - mas; m->m0 = (x[0][1] - x[0][0]) / alto;
    m->x1 = x[1][0] + mas; m->m1 = (x[1][1] - x[1][0]) / alto;
    for (int i = n; i < KR_BLQ; i++) {
        b->xa[i] = b->xb[i] = (float)c->ws;
        b->da[i] = b->db[i] = 0.0f;
        b->ta[i] = a0;
        b->tb[i] = b1;
    }
}

/* ---------------------------------------------------------------- de las parejas a la rejilla */

/* Cortes de un bloque en KR_NSUB subfilas: las celdas de a y de b y cuántas. */
typedef struct kr_corte { uint32_t a[KR_NSUB][KR_BLQ + 16], b[KR_NSUB][KR_BLQ + 16]; int n[KR_NSUB]; } kr_corte;

/* Las celdas de los dos lados de las parejas de b en las subfilas t, t + 1..., módulo masc + 1; solo de las parejas
 * activas (todas: lo están todas) que no se anulan. dentro: ningún lado se sale de [0, ws], no hace falta acotar. */
#define KR_PARAMS const kr_bloque *b, float t, float ws, uint32_t masc, bool todas, bool dentro, \
                  uint8_t (*lut)[16], kr_corte *o

static void kr_cortes_esc(KR_PARAMS) {
    (void)lut;
    (void)dentro;
    for (int s = 0; s < KR_NSUB; s++) {
        const float ts = t + (float)s;
        uint32_t *ia = o->a[s], *ib = o->b[s];
        int n = 0;
        for (int i = 0; i < KR_BLQ; i++) {
            const float dt = ts - b->ta[i];
            float xa = BP_MASF(dt, b->da[i], b->xa[i]), xb = BP_MASF(dt, b->db[i], b->xb[i]);
            xa = xa > 0.0f ? xa : 0.0f;
            xb = xb > 0.0f ? xb : 0.0f;
            const uint32_t ja = (uint32_t)(int32_t)(xa < ws ? xa : ws), jb = (uint32_t)(int32_t)(xb < ws ? xb : ws);
            ia[n] = ja & masc;
            ib[n] = jb & masc;
            n += (ja != jb) & (todas | ((dt >= 0.0f) & (ts < b->tb[i])));
        }
        o->n[s] = n;
    }
}

/* El caso común de los vectoriales, todas y dentro, va aparte y sin sus cuentas. */
#define KR_NUCLEO(ATR, NOMBRE) \
ATR static void NOMBRE(KR_PARAMS) { \
    if (todas && dentro) NOMBRE##_(b, t, ws, masc, true, true, lut, o); \
    else NOMBRE##_(b, t, ws, masc, false, false, lut, o); \
}

#if defined(__x86_64__) && defined(__GNUC__)
#define KR_V4 __attribute__((target("avx512f,popcnt")))
#define KR_V3 __attribute__((target("avx2,fma,popcnt")))

KR_V4 static inline __attribute__((always_inline)) void kr_cortes_avx512_(KR_PARAMS) {
    (void)lut;
    const __m512 vt = _mm512_set1_ps(t), vw = _mm512_set1_ps(ws), cero = _mm512_setzero_ps();
    const __m512i vm = _mm512_set1_epi32((int)masc);
    int n[KR_NSUB] = {0};
    for (int i = 0; i < KR_BLQ; i += 16) {
        const __m512 xa = _mm512_loadu_ps(b->xa + i), da = _mm512_loadu_ps(b->da + i);
        const __m512 xb = _mm512_loadu_ps(b->xb + i), db = _mm512_loadu_ps(b->db + i);
        const __m512 d0 = _mm512_sub_ps(vt, _mm512_loadu_ps(b->ta + i));
        for (int s = 0; s < KR_NSUB; s++) {
            const __m512 vs = _mm512_set1_ps((float)s), dt = _mm512_add_ps(d0, vs);
            __m512 ya = _mm512_fmadd_ps(dt, da, xa), yb = _mm512_fmadd_ps(dt, db, xb);
            if (!dentro) {
                ya = _mm512_min_ps(_mm512_max_ps(ya, cero), vw);
                yb = _mm512_min_ps(_mm512_max_ps(yb, cero), vw);
            }
            const __m512i ja = _mm512_cvttps_epi32(ya), jb = _mm512_cvttps_epi32(yb);
            __mmask16 m = _mm512_cmpneq_epi32_mask(ja, jb);
            if (!todas)
                m = _mm512_mask_cmp_ps_mask(_mm512_mask_cmp_ps_mask(m, dt, cero, _CMP_GE_OQ), _mm512_add_ps(vt, vs),
                                            _mm512_loadu_ps(b->tb + i), _CMP_LT_OQ);
            _mm512_storeu_si512(o->a[s] + n[s], _mm512_and_si512(_mm512_maskz_compress_epi32(m, ja), vm));
            _mm512_storeu_si512(o->b[s] + n[s], _mm512_and_si512(_mm512_maskz_compress_epi32(m, jb), vm));
            n[s] += (int)_mm_popcnt_u32(m);
        }
    }
    memcpy(o->n, n, sizeof(n));
}
KR_NUCLEO(KR_V4, kr_cortes_avx512)

KR_V3 static inline __attribute__((always_inline)) void kr_cortes_avx2_(KR_PARAMS) {
    const __m256 vt = _mm256_set1_ps(t), vw = _mm256_set1_ps(ws), cero = _mm256_setzero_ps();
    const __m256i vm = _mm256_set1_epi32((int)masc);
    int n[KR_NSUB] = {0};
    for (int i = 0; i < KR_BLQ; i += 8) {
        const __m256 xa = _mm256_loadu_ps(b->xa + i), da = _mm256_loadu_ps(b->da + i);
        const __m256 xb = _mm256_loadu_ps(b->xb + i), db = _mm256_loadu_ps(b->db + i);
        const __m256 d0 = _mm256_sub_ps(vt, _mm256_loadu_ps(b->ta + i));
        for (int s = 0; s < KR_NSUB; s++) {
            const __m256 vs = _mm256_set1_ps((float)s), dt = _mm256_add_ps(d0, vs);
            __m256 ya = _mm256_fmadd_ps(dt, da, xa), yb = _mm256_fmadd_ps(dt, db, xb);
            if (!dentro) {
                ya = _mm256_min_ps(_mm256_max_ps(ya, cero), vw);
                yb = _mm256_min_ps(_mm256_max_ps(yb, cero), vw);
            }
            const __m256i ja = _mm256_cvttps_epi32(ya), jb = _mm256_cvttps_epi32(yb);
            unsigned m = 0xFFu ^ (unsigned)_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(ja, jb)));
            if (!todas)
                m &= (unsigned)_mm256_movemask_ps(_mm256_and_ps(_mm256_cmp_ps(dt, cero, _CMP_GE_OQ),
                         _mm256_cmp_ps(_mm256_add_ps(vt, vs), _mm256_loadu_ps(b->tb + i), _CMP_LT_OQ)));
            const __m256i q = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i *)(const void *)lut[m]));
            _mm256_storeu_si256((__m256i *)(void *)(o->a[s] + n[s]), _mm256_and_si256(_mm256_permutevar8x32_epi32(ja, q), vm));
            _mm256_storeu_si256((__m256i *)(void *)(o->b[s] + n[s]), _mm256_and_si256(_mm256_permutevar8x32_epi32(jb, q), vm));
            n[s] += (int)_mm_popcnt_u32(m);
        }
    }
    memcpy(o->n, n, sizeof(n));
}
KR_NUCLEO(KR_V3, kr_cortes_avx2)

#elif defined(__aarch64__)
static inline __attribute__((always_inline)) void kr_cortes_neon_(KR_PARAMS) {
    static const uint32_t pesos[4] = {1, 2, 4, 8};
    const float32x4_t vt = vdupq_n_f32(t), vw = vdupq_n_f32(ws), cero = vdupq_n_f32(0.0f);
    const uint32x4_t vp = vld1q_u32(pesos), vm = vdupq_n_u32(masc);
    int n[KR_NSUB] = {0};
    for (int i = 0; i < KR_BLQ; i += 4) {
        const float32x4_t xa = vld1q_f32(b->xa + i), da = vld1q_f32(b->da + i);
        const float32x4_t xb = vld1q_f32(b->xb + i), db = vld1q_f32(b->db + i);
        const float32x4_t d0 = vsubq_f32(vt, vld1q_f32(b->ta + i));
        for (int s = 0; s < KR_NSUB; s++) {
            const float32x4_t vs = vdupq_n_f32((float)s), dt = vaddq_f32(d0, vs);
            float32x4_t ya = vfmaq_f32(xa, dt, da), yb = vfmaq_f32(xb, dt, db);
            if (!dentro) {
                ya = vminq_f32(vmaxq_f32(ya, cero), vw);
                yb = vminq_f32(vmaxq_f32(yb, cero), vw);
            }
            const uint32x4_t ja = vcvtq_u32_f32(ya), jb = vcvtq_u32_f32(yb);
            uint32x4_t dist = vmvnq_u32(vceqq_u32(ja, jb));
            if (!todas)
                dist = vandq_u32(dist, vandq_u32(vcgeq_f32(dt, cero), vcltq_f32(vaddq_f32(vt, vs), vld1q_f32(b->tb + i))));
            const unsigned m = vaddvq_u32(vandq_u32(dist, vp));
            const uint8x16_t q = vld1q_u8(lut[m]);
            vst1q_u32(o->a[s] + n[s], vandq_u32(vreinterpretq_u32_u8(vqtbl1q_u8(vreinterpretq_u8_u32(ja), q)), vm));
            vst1q_u32(o->b[s] + n[s], vandq_u32(vreinterpretq_u32_u8(vqtbl1q_u8(vreinterpretq_u8_u32(jb), q)), vm));
            n[s] += __builtin_popcount(m);
        }
    }
    memcpy(o->n, n, sizeof(n));
}
KR_NUCLEO(, kr_cortes_neon)
#endif

typedef void (*kr_cortes_fn)(KR_PARAMS);

/* lut[m]: los carriles con su bit a 1 en m, juntos al principio (índices de carril en AVX2, de byte en NEON). */
static void kr_tabla(uint8_t (*lut)[16]) {
    for (int m = 0; m < 256; m++) {
        int n = 0;
        memset(lut[m], 0, 16);
        for (int i = 0; i < 8; i++) {
            if (!(m >> i & 1)) continue;
#if defined(__aarch64__)
            for (int b = 0; i < 4 && b < 4; b++) lut[m][n++] = (uint8_t)(4 * i + b);
#else
            lut[m][n++] = (uint8_t)i;
#endif
        }
    }
}

static kr_cortes_fn kr_cortes_elegir(void) {
#if defined(__x86_64__) && defined(__GNUC__)
    if (__builtin_cpu_supports("avx512f")) return kr_cortes_avx512;
    if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma")) return kr_cortes_avx2;
#elif defined(__aarch64__)
    return kr_cortes_neon;
#endif
    return kr_cortes_esc;
}

/* La celda de mayor valor absoluto. */
static inline int kr_mayor_(const int16_t *d, int n) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        const int v = d[i] < 0 ? -d[i] : d[i];
        m = v > m ? v : m;
    }
    return m;
}
BP_X86_VERSION(int, kr_mayor_, (const int16_t *d, int n), (d, n))

/* n[px] = suma de |d| en el píxel: acota toda suma parcial (y 0 si no hay nada). Devuelve el mayor. */
static inline uint32_t kr_contar_(const int16_t *d, uint32_t *n, int w, int ls) {
    const int S = 1 << ls;
    uint32_t mayor = 0;
    for (int px = 0; px < w; px++, d += S) {
        int s = 0;
        for (int q = 0; q < S; q++) s += d[q] < 0 ? -d[q] : d[q];
        n[px] = (uint32_t)s;
        mayor = n[px] > mayor ? n[px] : mayor;
    }
    return mayor;
}
BP_X86_VERSION(uint32_t, kr_contar_, (const int16_t *d, uint32_t *n, int w, int ls), (d, n, w, ls))

/* Un bloque en la fila en curso: sus cortes caen en las celdas [px << ls, fin]. */
typedef struct kr_sitio { int j, px, fin; bool dentro; } kr_sitio;

/* Lo de un hilo. Las rejillas y n están a cero entre filas. */
typedef struct kr_puesto {
    int16_t *d[KR_NSUB];          /* en anillo */
    uint32_t *lista, *anchos;     /* cortes de los bloques anchos (kr_apuntar); los mismos, por píxel */
    int *hasta;                   /* cuántos hay hasta cada píxel */
    int32_t *d32;                 /* la fila que no cabe en 16 bits, subfila a subfila */
    uint32_t *n;
    uint16_t *cnt;
    kr_sitio *fila, *orden;       /* los bloques de la fila; los mismos, por el píxel en que empiezan */
    int *cuenta;                  /* cuántos empiezan en cada píxel; después, dónde va el siguiente */
    kr_corte *o;
} kr_puesto;

/* Reparte el puesto (todo a cero) y devuelve lo que ocupa; con mem NULL, solo mide. */
static size_t kr_puesto_de(const kr_ctx *c, char *mem, kr_puesto *p) {
    size_t u = 0;
#define KR_TOMAR(dst, tipo, cuantos) do { \
        if (mem) (dst) = (tipo *)(void *)(mem + u); \
        u += (((size_t)(cuantos) * sizeof(tipo) + 63u) & ~(size_t)63u) + 64u; \
    } while (0)
    for (int s = 0; s < KR_NSUB; s++) KR_TOMAR(p->d[s], int16_t, c->anillo);
    KR_TOMAR(p->n, uint32_t, c->w);
    KR_TOMAR(p->cnt, uint16_t, c->w);
    KR_TOMAR(p->fila, kr_sitio, c->nblq);
    KR_TOMAR(p->orden, kr_sitio, c->nblq);
    KR_TOMAR(p->cuenta, int, c->w + 1);
    KR_TOMAR(p->o, kr_corte, 1);
    KR_TOMAR(p->hasta, int, c->w + 1);
    KR_TOMAR(p->lista, uint32_t, (size_t)(c->nblq < KR_ANCHOS ? c->nblq : KR_ANCHOS) * (2 * KR_NSUB * KR_BLQ));
    KR_TOMAR(p->anchos, uint32_t, (size_t)(c->nblq < KR_ANCHOS ? c->nblq : KR_ANCHOS) * (2 * KR_NSUB * KR_BLQ));
    KR_TOMAR(p->d32, int32_t, c->ws + 1);
#undef KR_TOMAR
    return (u + 4095u) & ~(size_t)4095u;
}

/* La fila entera con celdas de 32 bits. */
static void kr_fila32(const kr_ctx *c, const kr_puesto *p, kr_cortes_fn cortes, int y) {
    const int t0 = y * KR_NSUB;
    memset(p->cnt, 0, (size_t)c->w * sizeof(uint16_t));
    for (int s = 0; s < KR_NSUB; s++) {
        for (int j = 0; j < c->nblq; j++) {
            const kr_tramo *m = &c->tm[j];
            if (t0 + s < m->lo || t0 + s >= m->hi) continue;
            cortes(&c->blq[j], (float)t0, (float)c->ws, ~0u, false, false, c->lut, p->o);
            const uint32_t *ia = p->o->a[s], *ib = p->o->b[s];
            const int va = m->tipo == KR_RESTA ? -1 : 1, vb = m->tipo == KR_DOS ? 1 : 0;
            for (int i = 0; i < p->o->n[s]; i++) { p->d32[ia[i]] += va; p->d32[ib[i]] -= vb; }
        }
        p->d32[c->ws] = 0;
        for (int px = 0; px < c->w; px++) p->n[px] = 1;
        kr_resolver32(p->d32, p->n, c->w, c->ls, c->izq[t0 + s], c->par_impar, p->cnt);
    }
}

/* La fila en curso. margen: cuánto puede crecer aún cualquier celda de la subfila sin pasar de 32767, descontados los
 * cortes apuntados; cada pareja cambia una celda en 1 como mucho, y cuando se agota se mira la mayor. */
typedef struct kr_curso {
    int px;                       /* resueltos los píxeles [0, px) */
    int margen[KR_NSUB];
    uint32_t vueltas[KR_NSUB];    /* las que llegan a px */
    int reserva;                  /* cortes apuntados que caben en una celda, como mucho */
    int nl, na;                   /* cortes apuntados; de ellos, los que ya están en la rejilla */
} kr_curso;

/* Resuelve los píxeles [q->px, hasta) de las KR_NSUB subfilas. false: alguna suma no cabe en 16 bits. */
static bool kr_avanzar(const kr_ctx *c, const kr_puesto *p, kr_curso *q, int hasta) {
    const int vuelta = c->anillo >> c->ls;
    while (q->px < hasta) {
        const int a = q->px, pa = a & (vuelta - 1);
        const int np = hasta - a < vuelta - pa ? hasta - a : vuelta - pa;
        for (const int fin = q->nl ? p->hasta[a + np - 1] : 0; q->na < fin; q->na++) {
            const uint32_t v = p->anchos[q->na];
            uint16_t *g = (uint16_t *)p->d[v >> 1 & (KR_NSUB - 1)] + (v >> 3 & ((uint32_t)c->anillo - 1u));
            *g = (uint16_t)(v & 1u ? *g - 1u : *g + 1u);
        }
        for (int s = 0; s < KR_NSUB; s++) {
            int16_t *d = p->d[s] + ((size_t)pa << c->ls);
            if (BP_X86_FN(kr_contar_)(d, p->n, np, c->ls) > 32767u) return false;
            q->vueltas[s] = kr_resolver16(d, p->n, np, c->ls, (int32_t)q->vueltas[s], c->par_impar, p->cnt + a);
        }
        q->px += np;
    }
    return true;
}

/* Los cortes del bloque j, a la lista: celda << 3 | subfila << 1 | resta. Los que caen a la derecha no cuentan. */
static void kr_apuntar(const kr_ctx *c, const kr_puesto *p, kr_curso *q, kr_cortes_fn cortes, int j, int t0) {
    const kr_tramo *m = &c->tm[j];
    const uint32_t ws = (uint32_t)c->ws, resta = m->tipo == KR_RESTA;
    cortes(&c->blq[j], (float)t0, (float)c->ws, ~0u, false, false, c->lut, p->o);
    for (uint32_t s = 0; s < KR_NSUB; s++)
        for (int i = 0; i < p->o->n[s]; i++) {
            const uint32_t a = p->o->a[s][i], b = p->o->b[s][i];
            if (a < ws) { p->lista[q->nl++] = a << 3 | s << 1 | resta; p->hasta[a >> c->ls]++; }
            if (m->tipo == KR_DOS && b < ws) { p->lista[q->nl++] = b << 3 | s << 1 | 1u; p->hasta[b >> c->ls]++; }
        }
}

/* Los cortes del bloque j, al anillo. false: alguna celda podría no caber. */
static inline bool kr_sembrar(const kr_ctx *c, const kr_puesto *p, kr_curso *q, kr_cortes_fn cortes, int j, int t0,
                              bool dentro) {
    const kr_tramo *m = &c->tm[j];
    kr_corte *o = p->o;
    const bool todas = t0 >= m->lo2 && t0 + KR_NSUB <= m->hi2;
    cortes(&c->blq[j], (float)t0, (float)c->ws, (uint32_t)c->anillo - 1u, todas, dentro, c->lut, o);
    for (int s = 0; s < KR_NSUB; s++) {
        const int n = o->n[s];
        if (q->margen[s] < n) {
            q->margen[s] = 32767 - q->reserva - BP_X86_FN(kr_mayor_)(p->d[s], c->anillo);
            if (q->margen[s] < n) return false;
        }
        q->margen[s] -= n;
        uint16_t *g = (uint16_t *)p->d[s];
        const uint32_t *ia = o->a[s], *ib = o->b[s];
        if (m->tipo == KR_DOS) for (int i = 0; i < n; i++) { g[ia[i]]++; g[ib[i]]--; }
        else if (m->tipo == KR_SUMA) for (int i = 0; i < n; i++) g[ia[i]]++;
        else for (int i = 0; i < n; i++) g[ia[i]]--;
    }
    return true;
}

/* cnt de la fila y con celdas de 16 bits. false: algo no cabe (la rejilla queda sucia). */
static bool kr_fila16(const kr_ctx *c, const kr_puesto *p, kr_cortes_fn cortes, int y) {
    const int t0 = y * KR_NSUB, w = c->w;
    kr_curso q = {0};
    for (int s = 0; s < KR_NSUB; s++) q.vueltas[s] = (uint32_t)c->izq[t0 + s];
    memset(p->cnt, 0, (size_t)w * sizeof(uint16_t));
    memset(p->cuenta, 0, (size_t)(w + 1) * sizeof(int));
    memset(p->hasta, 0, (size_t)(w + 1) * sizeof(int));
    int n = 0, anchos = 0;
    const double ws = (double)c->ws;
    for (int j = 0; j < c->nblq; j++) {
        const kr_tramo *m = &c->tm[j];
        if (t0 + KR_NSUB <= m->lo || t0 >= m->hi) continue;
        const int ta = t0 > m->lo ? t0 : m->lo, tb = t0 + KR_NSUB < m->hi ? t0 + KR_NSUB - 1 : m->hi - 1;
        const double a0 = m->x0 + m->m0 * (double)(ta - m->lo), a1 = m->x0 + m->m0 * (double)(tb - m->lo);
        const double b0 = m->x1 + m->m1 * (double)(ta - m->lo), b1 = m->x1 + m->m1 * (double)(tb - m->lo);
        const double a = a0 < a1 ? a0 : a1, b = b0 > b1 ? b0 : b1;
        if (a >= ws) continue;                        /* todo cae a la derecha */
        const int px = a > 0.0 ? (int)a >> c->ls : 0;
        const bool dentro = a >= 0.0 && b < ws;
        const int fin = b < ws ? (int)b : c->ws;
        if (fin - (px << c->ls) >= c->anillo) {
            if (++anchos > KR_ANCHOS) return false;
            kr_apuntar(c, p, &q, cortes, j, t0);
            continue;
        }
        p->fila[n++] = (kr_sitio){j, px, fin, dentro};
        p->cuenta[px + 1]++;
    }
    for (int px = 0; px < w; px++) p->cuenta[px + 1] += p->cuenta[px];
    for (int i = 0; i < n; i++) p->orden[p->cuenta[p->fila[i].px]++] = p->fila[i];
    if (q.nl) {                   /* los cortes apuntados, por píxel; quedan en hasta[px] los de [0, px] */
        int suma = 0;
        for (int px = 0; px < w; px++) {
            const int k = p->hasta[px];
            q.reserva = k > q.reserva ? k : q.reserva;
            p->hasta[px] = suma;
            suma += k;
        }
        for (int i = 0; i < q.nl; i++) p->anchos[p->hasta[p->lista[i] >> 3 >> c->ls]++] = p->lista[i];
        if (q.reserva > 32767) return false;
    }
    for (int s = 0; s < KR_NSUB; s++) q.margen[s] = 32767 - q.reserva;
    for (int i = 0; i < n; i++) {
        const kr_sitio *v = &p->orden[i];
        if (v->fin - (q.px << c->ls) >= c->anillo && !kr_avanzar(c, p, &q, v->px)) return false;
        if (!kr_sembrar(c, p, &q, cortes, v->j, t0, v->dentro)) return false;
    }
    if (n == 0 && q.nl == 0) {    /* solo vueltas que llegan de la izquierda: n está a cero */
        for (int s = 0; s < KR_NSUB; s++)
            kr_resolver16(p->d[s], p->n, w, c->ls, (int32_t)q.vueltas[s], c->par_impar, p->cnt);
        return true;
    }
    if (!kr_avanzar(c, p, &q, w)) return false;
    for (int s = 0; s < KR_NSUB; s++) p->d[s][c->ws & (c->anillo - 1)] = 0;
    return true;
}

static void kr_fila(const kr_ctx *c, const kr_puesto *p, kr_cortes_fn cortes, int y) {
    const int w = c->w;
    if (!kr_fila16(c, p, cortes, y)) {
        for (int s = 0; s < KR_NSUB; s++) memset(p->d[s], 0, (size_t)c->anillo * sizeof(int16_t));
        kr_fila32(c, p, cortes, y);
    }
    const float inv = 1.0f / (float)(KR_NSUB << c->ls);
    const size_t fila = (size_t)y * (size_t)w;
    for (int px = 0; px < w; px++) {
        const size_t idx = fila + (size_t)px;
        if (p->cnt[px] == 0 || (c->clip && !c->clip[idx])) continue;
        const float cov = (float)p->cnt[px] * inv;
        if (!c->surf->premul) composite_straight_px(&c->surf->rgba[idx * 4], c->r, c->g, c->b, c->a * cov, c->bm);
        else bp_composite_pixel(c->surf, (int)idx, c->r, c->g, c->b, c->a * cov, c->bm);
    }
}

static void kr_obrero(void *vctx, int k) {
    kr_ctx *c = (kr_ctx *)vctx;
    const kr_cortes_fn cortes = kr_cortes_elegir();
    kr_puesto p = {0};
    kr_puesto_de(c, c->mem + (size_t)k * c->tam, &p);
    for (;;) {
        const int y = atomic_fetch_add_explicit(&c->fila, 1, memory_order_relaxed);
        if (y >= c->y1) break;
        kr_fila(c, &p, cortes, y);
    }
}

/* ---------------------------------------------------------------- enganche */

/* Trozos de n tramos seguidos del path (no dependen de los hilos). */
static bool kr_trocear(kr_ctx *c, int64_t total, kr_par **parejas) {
    const bp_path *path = c->path;
    const int64_t n = total / KR_TROZOS_MAX > KR_TROZO ? total / KR_TROZOS_MAX : KR_TROZO;
    c->tr = (kr_trozo *)calloc((size_t)(total / n) + 1, sizeof(kr_trozo));
    *parejas = (kr_par *)malloc((size_t)(total + total / 2 + 2 * (total / n + 1)) * sizeof(kr_par));
    if (!c->tr || !*parejas) return false;
    int64_t hechos = 0;
    kr_par *p = *parejas;
    for (int si = 0; si < path->sub_len; si++) {
        const int cnt = BP_SUB_COUNT(&path->subs[si]);
        if (cnt < 2) continue;
        for (int64_t k = (hechos + n - 1) / n * n; k < hechos + cnt; k += n) {
            kr_trozo *t = &c->tr[c->ntr++];
            t->si = si;
            t->i = (int)(k - hechos);
            t->n_tramos = (int)(total - k < n ? total - k : n);
            t->p = p;
            p += t->n_tramos + t->n_tramos / 2 + 2;
        }
        hechos += cnt;
    }
    return true;
}

/* Tras kr_extraer: el sitio de cada pareja, los bloques y las vueltas a la izquierda. false sin memoria. */
static bool kr_ordenar(kr_ctx *c, int nt, void **mem_blq) {
    int n = 0, lo = c->T, hi = 0;
    c->cas0 = (int *)malloc((size_t)c->ncub * sizeof(int));
    if (!c->cas0) return false;
    for (int b = 0; b < c->ncub; b++) {      /* casillas de menos de medio bloque de media, hasta el tope */
        int m = 0, l = 0;
        for (int k = 0; k < c->ntr; k++) m += c->cubos[(size_t)k * (size_t)c->ncub + (size_t)b];
        while (l < KR_CASILLAS_LOG2 && m >> (2 * l) > KR_BLQ / 2) l++;
        c->cas0[b] = c->ncas << 4 | l;
        c->ncas += 1 << (2 * l);
    }
    c->casillas = (int *)calloc((size_t)(c->ntr + 1) * (size_t)c->ncas, sizeof(int));
    if (!c->casillas) return false;
    bp_p_repartir(kr_contar_casillas, c, c->ntr, nt);
    int *sig = c->casillas + (size_t)c->ntr * (size_t)c->ncas;
    for (int k = 0; k < c->ntr; k++)
        for (int b = 0; b < c->ncas; b++) sig[b] += c->casillas[(size_t)k * (size_t)c->ncas + (size_t)b];
    for (int tipo = 0, b = 0; tipo < KR_TIPOS; tipo++) {     /* cada tipo empieza en un bloque nuevo */
        const int fin = tipo + 1 < KR_TIPOS ? c->cas0[(tipo + 1) * (c->ncub / KR_TIPOS)] >> 4 : c->ncas, n0 = n;
        for (; b < fin; b++) { const int m = sig[b]; sig[b] = n; n += m; }
        c->npar[tipo] = n - n0;
        n = (n + KR_BLQ - 1) / KR_BLQ * KR_BLQ;
        c->fin[tipo] = n / KR_BLQ;
    }
    for (int k = 0; k < c->ntr; k++)
        for (int b = 0; b < c->ncas; b++) {
            int *q = &c->casillas[(size_t)k * (size_t)c->ncas + (size_t)b];
            const int m = *q;
            *q = sig[b];
            sig[b] += m;
        }
    c->nblq = n / KR_BLQ;
    *mem_blq = malloc((size_t)c->nblq * sizeof(kr_bloque) + 64);
    c->tm = (kr_tramo *)malloc((size_t)(c->nblq + 1) * sizeof(kr_tramo));
    if (!*mem_blq || !c->tm) return false;
    c->blq = (kr_bloque *)(void *)(((uintptr_t)*mem_blq + 63u) & ~(uintptr_t)63u);
    bp_p_repartir(kr_colocar, c, c->ntr, nt);
    bp_p_repartir(kr_medir, c, c->nblq, nt);
    for (int j = 0; j < c->nblq; j++) {
        if (c->tm[j].lo < lo) lo = c->tm[j].lo;
        if (c->tm[j].hi > hi) hi = c->tm[j].hi;
    }
    for (int k = 0; k < c->ntr; k++)
        for (int t = 0; c->tr[k].izq && t <= c->T; t++) c->izq[t] += c->tr[k].izq[t];
    for (int t = 0, v = 0; t < c->T; t++) {
        v += c->izq[t];
        c->izq[t] = v;
        if (v == 0) continue;
        if (t < lo) lo = t;
        if (t >= hi) hi = t + 1;
    }
    atomic_init(&c->fila, lo / KR_NSUB);
    c->y1 = (hi + KR_NSUB - 1) / KR_NSUB;
    return true;
}

/* true si lo ha pintado; false (path barato, coordenadas enormes o sin memoria): lo pinta K0. */
static bool kr_rellenar(const bp_path *path, bp_mat ctm, bool even_odd, float r, float g, float b, float a,
                        bp_blend_mode bm, const uint8_t *clip_mask, bp_surface *surf, int num_threads) {
    const int w = surf->w, h = surf->h;
    if (h > 65535 || w + 2 > KR_CELDAS_MAX >> KR_LS_MIN || !ov2_caro(path, ctm, h)) return false;
    int ls = KRIPTA_KR_LS;
    while (w + 2 > KR_CELDAS_MAX >> ls) ls--;
    int64_t total = 0;
    for (int si = 0; si < path->sub_len; si++) {
        const int cnt = BP_SUB_COUNT(&path->subs[si]);
        if (cnt >= 2) total += cnt;
    }
    if (total == 0 || total > (1 << 30)) return false;

    kr_ctx c;
    memset(&c, 0, sizeof(c));
    c.path = path; c.ctm = ctm; c.w = w; c.T = h * KR_NSUB; c.ls = ls; c.ws = w << ls;
    c.por_ws = 1.0f / (float)c.ws;
    c.par_impar = even_odd; c.surf = surf; c.clip = clip_mask;
    c.r = r; c.g = g; c.b = b; c.a = a; c.bm = bm;
    atomic_init(&c.fallo, 0);
    while (c.T >> c.smin > 512) c.smin++;
    for (int s = c.smin; s < KR_CLASES; s++) { c.base[s] = c.ncub; c.ncub += (c.T >> s) + 1; }
    c.ncub *= KR_TIPOS;
    c.anillo = KR_ANILLO << ls < KR_ANILLO_CELDAS ? KR_ANILLO << ls : KR_ANILLO_CELDAS;
    while (c.anillo > 2 * c.ws) c.anillo >>= 1;
    int nt = num_threads > 1 ? num_threads : 1;
    if (nt > 64) nt = 64;

    uint8_t lut[256][16];
    kr_tabla(lut);
    c.lut = lut;
    kr_par *parejas = NULL;
    void *mem_blq = NULL;
    char *mem = NULL;
    bool ok = kr_trocear(&c, total, &parejas);
    if (ok) {
        c.cubos = (int *)calloc((size_t)c.ntr * (size_t)c.ncub, sizeof(int));
        c.izq = (int *)calloc((size_t)c.T + 1, sizeof(int));
        ok = c.cubos && c.izq;
    }
    if (ok) {
        bp_p_repartir(kr_extraer, &c, c.ntr, nt);
        ok = !atomic_load(&c.fallo) && kr_ordenar(&c, nt, &mem_blq);
    }
    if (ok) {
        const int filas = c.y1 - atomic_load(&c.fila);
        if (nt > filas) nt = filas > 0 ? filas : 1;
        kr_puesto p = {0};
        c.tam = kr_puesto_de(&c, NULL, &p);
        mem = (char *)calloc((size_t)nt * c.tam + 64, 1);
        ok = mem != NULL;
        if (ok) {
            c.mem = (char *)(((uintptr_t)mem + 63u) & ~(uintptr_t)63u);
            bp_p_repartir(kr_obrero, &c, nt, nt);
        }
    }
    for (int k = 0; c.tr && k < c.ntr; k++) free(c.tr[k].izq);
    free(mem);
    free(mem_blq);
    free(c.tm);
    free(c.izq);
    free(c.cubos);
    free(c.cas0);
    free(c.casillas);
    free(c.tr);
    free(parejas);
    return ok;
}
#endif /* BP_KR_INC */
