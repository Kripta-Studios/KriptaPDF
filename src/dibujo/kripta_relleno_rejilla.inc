/* SPDX-License-Identifier: AGPL-3.0-only */
/* KR, relleno por rejilla de vueltas (Kripta Studios, 2026-12-22). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie),
 * AGPL-3.0-only. bp_rast.c lo incluye justo antes de bp_rast_fill_path.
 *
 * Qué es. La barrida de K0 sin ordenar los cortes. En las mismas BP_K0_SUBFILAS subfilas por fila, cada corte suma el
 * sentido de su arista en una rejilla de S = 1 << KRIPTA_KR_LS subcolumnas por píxel; el prefijo de la subfila es el
 * número de vueltas en el centro de cada subcolumna, y la regla de relleno se aplica muestra a muestra. La cobertura
 * es la fracción de muestras de dentro: como la de K0, con los extremos de cada tramo redondeados a 1/S de píxel.
 *
 * Cuándo. Solo por coste (bp_path_caro: KRIPTA_KR_MIN_ACT aristas activas de media por fila), con cualquier regla, alfa
 * y modo de fusión. Los demás paths los pinta K0.
 *
 * Recortes. kr_recortar hace lo mismo sobre una máscara: el píxel vive si tiene dentro la mitad de sus muestras o más,
 * la regla de K0 con esta cobertura, y con más subcolumnas (KR_LS_RECORTE). Junto a la mitad justa pueden decidir
 * distinto.
 *
 * Exactitud. El número de vueltas de cada muestra es exacto. Las celdas son de 8 bits; donde no caben, la tesela se
 * resuelve con celdas de 32 (kripta_relleno_rejilla_8bits.inc).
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
 * bloque pendiente puede tocarlos, así que basta una rejilla en anillo que cabe en la caché. Los cortes de los pocos
 * bloques más anchos se apuntan antes, por teselas, y entran al resolver la suya.
 *
 * Determinismo. Los trozos de path y el orden de las parejas no dependen de los hilos, la posición de cada corte sale
 * de su pareja y de su subfila, y lo demás son sumas de enteros: el mismo dibujo con cualquier número de hilos. En
 * x86-64 las cuentas en coma flotante van fundidas o fijadas (kripta_x86.h): el mismo con cualquier -march. */
#ifndef BP_KR_INC
#define BP_KR_INC

#include <stdatomic.h>
#if defined(__x86_64__)
#include <immintrin.h>
#else
#include <arm_neon.h>
#endif

#define KR_BLQ 256                /* parejas por bloque (múltiplo de 16) */
#define KR_TROZO 32768            /* tramos del path por trozo (más si pasaran de KR_TROZOS_MAX trozos) */
#define KR_TROZOS_MAX 256
#define KR_CLASES 23              /* clases de altura de las parejas: potencias de dos de subfilas */
#define KR_CASILLAS_LOG2 6        /* tope de la cuadrícula de cada cubo: 64 x 64 casillas */
#define KR_NSUB BP_K0_SUBFILAS
#define KR_PASO (1.0 / KR_NSUB)
#define KR_LS_MIN 6               /* lo que piden los núcleos vectoriales del resolver */
#define KR_LS_RECORTE 10          /* un recorte decide el píxel entero: más subcolumnas para fallar menos junto a la mitad */
#define KR_CELDAS_MAX (1 << 20)   /* (ancho + 2) << ls: ver «Precisión» */
#if KRIPTA_KR_LS < KR_LS_MIN || KRIPTA_KR_LS > 10
#error "KR: KRIPTA_KR_LS fuera de rango"
#endif

/* Path caro para K0: la suma de las alturas de sus aristas, recortadas a las h filas, da una media de al menos
 * KRIPTA_KR_MIN_ACT aristas activas por fila. Solo mira el coste, nunca la forma. Sale en cuanto lo alcanza. */
static bool bp_path_caro(const bp_path *path, bp_mat m, int h) {
    if (h > 0 && path->caro) return true;
    if (h <= 0 || path->pt_len < KRIPTA_KR_MIN_ACT) return false;
    const double lim = (double)KRIPTA_KR_MIN_ACT * (double)h, fh = (double)h;
    double suma = 0.0;
    for (int si = 0; si < path->sub_len; si++) {
        const bp_subpath *sub = &path->subs[si];
        int cnt = BP_SUB_COUNT(sub);
        if (cnt < 2) continue;
        const bp_pt *p = &path->pts[sub->start];
        double y0 = m.b * p[0].x + m.d * p[0].y + m.f;
        double yp = y0 < 0.0 ? 0.0 : (y0 > fh ? fh : y0), yf = yp;
        for (int i = 1; i < cnt; i++) {
            double y = m.b * p[i].x + m.d * p[i].y + m.f;
            y = y < 0.0 ? 0.0 : (y > fh ? fh : y);
            suma += fabs(y - yp);
            yp = y;
        }
        suma += fabs(yf - yp);
        if (suma >= lim) return true;
    }
    return false;
}

/* De qué son los lados a y b: dos aristas de sentidos opuestos (a suma y b resta) o una suelta (a), que suma o resta. */
enum { KR_DOS, KR_SUMA, KR_RESTA, KR_TIPOS };

/* Pareja: x de cada lado, en subcolumnas (+ 1/2, para truncar), en la subfila ta y su paso por subfila; cuenta en las
 * subfilas [ta, tb). En la suelta, b es el tope de la derecha. cas: su casilla (kr_casilla). */
typedef struct kr_par {
    float xa, da, xb, db, ta, tb;
    union {
        int tipo;
        struct { int desfase : 28; unsigned gorda : 1; };   /* en la unión, el tipo sale del desfase de los cortes */
    };
    int cas;
} kr_par;

/* Las parejas, por bloques de vectores de un solo tipo. */
typedef struct kr_bloque { float xa[KR_BLQ], da[KR_BLQ], xb[KR_BLQ], db[KR_BLQ], ta[KR_BLQ], tb[KR_BLQ]; } kr_bloque;
typedef struct kr_tramo {
    int lo, hi, lo2, hi2;         /* activa alguna en [lo, hi); todas en [lo2, hi2) */
    int tipo, peso, cuantos;      /* peso de cada pareja y número de parejas sin relleno */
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
    int *izq;                     /* vueltas a la izquierda, por subfila */
    bool es_union;                /* las parejas son bandas de kripta_relleno_union.inc... */
    int nsub;                     /* ... con estas subfilas por fila... */
    double paso;                  /* ... a esta distancia, en píxeles */
    int *desfases;                /* unión: diferencia de subfila inicial de los dos lados de una banda */
    struct ku_resto *resto;       /* unión: lo que no son bandas, ya en tiras; o NULL */
    int y0, y1;                   /* filas que toca el path */
    char *mem;                    /* un puesto de tam bytes por hilo */
    size_t tam;
    uint8_t (*lut)[16];
    bool par_impar;
    uint8_t *mascara;             /* recorte: la máscara en la que apaga píxeles; NULL: pinta surf */
    bp_surface *surf;
    const uint8_t *clip;
    float r, g, b, a;
    bp_blend_mode bm;
    atomic_int fila, fallo;
} kr_ctx;

/* El valor ya redondeado, sin fundir ni reasociar. */
static inline double kr_fijo(double x) { BP_FIJARF(x); return x; }

/* ---------------------------------------------------------------- del path a las parejas */

/* paso: píxeles de una subfila a la siguiente (KR_PASO; la unión tiene el suyo). */
static inline double kr_x_paso(const kr_arista *e, int t, double paso) {
    return BP_SUMA(e->x0, kr_fijo(kr_fijo(((double)t + 0.5) * paso) - e->y0), e->dx);
}
static inline double kr_x(const kr_arista *e, int t) { return kr_x_paso(e, t, KR_PASO); }

static void kr_izquierda(const kr_ctx *c, kr_trozo *t, int dir, int u, int v) {
    if (u >= v) return;
    if (!t->izq) t->izq = (int *)calloc((size_t)c->T + 1, sizeof(int));
    if (!t->izq) { t->fallo = true; return; }
    t->izq[u] += dir;
    t->izq[v] -= dir;
}

/* La pareja de e y f (NULL: e va suelta), que cortan las mismas subfilas. */
static inline void kr_poner(const kr_ctx *c, kr_trozo *t, const kr_arista *e, const kr_arista *f) {
    const double S = (double)(1 << c->ls);
    const kr_arista *a = f && e->dir < 0 ? f : e, *b = a == e ? f : e;
    kr_par *p = &t->p[t->n++];
    p->xa = (float)(kr_fijo(kr_x(a, a->u) * S) + 0.5);
    p->da = (float)kr_fijo(a->dx * (0.25 * S));
    p->xb = b ? (float)(kr_fijo(kr_x(b, a->u) * S) + 0.5) : (float)c->ws;
    p->db = b ? (float)kr_fijo(b->dx * (0.25 * S)) : 0.0f;
    p->ta = (float)a->u;
    p->tb = (float)a->v;
    p->tipo = b ? KR_DOS : (a->dir > 0 ? KR_SUMA : KR_RESTA);
}

/* Dos aristas van en pareja solo si cortan las mismas subfilas: así la x de cada una se cuenta siempre desde su propio
 * comienzo, y dos aristas iguales dan los mismos cortes vayan con quien vayan (piezas que comparten un lado no dejan
 * costura ni mancha). */
static inline void kr_emparejar(const kr_ctx *c, kr_trozo *t, const kr_arista *e) {
    const kr_arista *p = &t->pend;
    if (t->hay && e->v - e->u <= 2 && p->v - p->u > 2) {     /* la base de una aguja: p sigue esperando */
        kr_poner(c, t, e, NULL);
        return;
    }
    if (t->hay && p->dir != e->dir && p->u == e->u && p->v == e->v &&
        fabs(kr_x(p, (p->u + p->v) / 2) - kr_x(e, (p->u + p->v) / 2)) <= 1.0) {
        kr_poner(c, t, p, e);
        t->hay = false;
        return;
    }
    if (t->hay) kr_poner(c, t, p, NULL);
    t->pend = *e;
    t->hay = true;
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
    const int tipo = c->es_union ? (p->desfase ? KR_SUMA : KR_DOS) : p->tipo;
    return tipo * (c->ncub / KR_TIPOS) + c->base[s] + (ta >> s);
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
    if (t->hay) kr_poner(c, t, &t->pend, NULL);
    if (t->fallo) atomic_store(&c->fallo, 1);
    int *cub = c->cubos + (size_t)k * (size_t)c->ncub;
    for (int j = 0; j < t->n; j++) cub[kr_cubo(c, &t->p[j])]++;
}
BP_X86_VERSION(void, kr_extraer_, (kr_ctx *c, int k), (c, k))
static void kr_extraer(void *vctx, int k) { BP_X86_FN(kr_extraer_)((kr_ctx *)vctx, k); }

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
        if (c->es_union && p->desfase) c->desfases[s - c->fin[KR_DOS] * KR_BLQ] = p->desfase;
    }
}

/* Parejas de verdad del bloque j; las demás son relleno. */
static inline int kr_llenas(const kr_ctx *c, int j, int tipo) {
    const int n = c->npar[tipo] - (j - (tipo ? c->fin[tipo - 1] : 0)) * KR_BLQ;
    return n < KR_BLQ ? n : KR_BLQ;
}

#include "dibujo/kripta_relleno_repeticiones.inc"

/* Rellena el bloque j con parejas que siempre se anulan y mide sus filas y dónde cae. El mínimo de unas rectas es
 * cóncavo y el máximo convexo: entre dos subfilas, la recta que une sus valores en ellas los acota. */
static void kr_medir(void *vctx, int j) {
    kr_ctx *c = (kr_ctx *)vctx;
    kr_bloque *b = &c->blq[j];
    kr_tramo *m = &c->tm[j];
    m->tipo = 0;
    while (j >= c->fin[m->tipo]) m->tipo++;
    if (c->es_union || m->tipo != KR_DOS) {
        m->peso = 1;
        m->cuantos = kr_llenas(c, j, m->tipo);
    }
    const int n = m->cuantos;
    if (!n) { m->lo = c->T; m->hi = 0; return; }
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
typedef struct kr_corte { uint32_t a[KR_NSUB][KR_BLQ + 64], b[KR_NSUB][KR_BLQ + 64]; int n[KR_NSUB]; } kr_corte;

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

#if defined(__x86_64__)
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

/* Suma en cnt las muestras marcadas en cada uno de los w píxeles, de np octetos (16 por lo menos), en nsub subfilas, para la unión
 * de intervalos (kripta_relleno_union.inc). */
static void ku_contar(const uint8_t *d, size_t salto, int w, int np, int nsub, uint32_t *cnt) {
    for (int s = 0; s < nsub; s++) {
        const uint8_t *q = d + (size_t)s * salto;
        for (int x = 0; x < w; x++, q += np) {
            unsigned sum = 0;
            for (int i = 0; i < np; i += 8) {
                uint64_t mask;
                memcpy(&mask, q + i, sizeof(mask));
                sum += (unsigned)__builtin_popcountll(mask);
            }
            cnt[x] += sum;
        }
    }
}
BP_X86_VERSION_512(void, ku_contar, (const uint8_t *d, size_t salto, int w, int np, int nsub, uint32_t *cnt), (d, salto, w, np, nsub, cnt))

#else
/* Lo mismo que en x86-64, 16 octetos de una vez. */
static void ku_contar(const uint8_t *d, size_t salto, int w, int np, int nsub, uint32_t *cnt) {
    for (int x = 0; x < w; x++, d += np) {
        unsigned sum = 0;
        for (int s = 0; s < nsub; s++) {
            const uint8_t *q = d + (size_t)s * salto;
            uint8x16_t v = vcntq_u8(vld1q_u8(q));         /* 16 vectores de 8 bits por octeto, como mucho */
            for (int i = 16; i < np; i += 16) v = vaddq_u8(v, vcntq_u8(vld1q_u8(q + i)));
            sum += vaddlvq_u8(v);
        }
        cnt[x] += sum;
    }
}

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

#if defined(__linux__) && !defined(__clang__)
/* SVE (Graviton 3 y siguientes): junta de una instrucción las parejas que no se anulan. Vale con vectores de hasta 64 celdas. */
#define KR_SVE 1
#pragma GCC push_options
#pragma GCC target("+sve")
#include <arm_sve.h>
static inline __attribute__((always_inline)) void kr_cortes_sve_(KR_PARAMS) {
    (void)lut;
    const svbool_t pg = svptrue_b32();
    const svfloat32_t vt = svdup_n_f32(t);
    int n[KR_NSUB] = {0};
    for (int i = 0; i < KR_BLQ; i += (int)svcntw()) {
        const svfloat32_t xa = svld1_f32(pg, b->xa + i), da = svld1_f32(pg, b->da + i);
        const svfloat32_t xb = svld1_f32(pg, b->xb + i), db = svld1_f32(pg, b->db + i);
        const svfloat32_t d0 = svsub_f32_x(pg, vt, svld1_f32(pg, b->ta + i));
        for (int s = 0; s < KR_NSUB; s++) {
            const svfloat32_t dt = svadd_n_f32_x(pg, d0, (float)s);
            svfloat32_t ya = svmla_f32_x(pg, xa, dt, da), yb = svmla_f32_x(pg, xb, dt, db);
            if (!dentro) {
                ya = svmin_n_f32_x(pg, svmax_n_f32_x(pg, ya, 0.0f), ws);
                yb = svmin_n_f32_x(pg, svmax_n_f32_x(pg, yb, 0.0f), ws);
            }
            const svuint32_t ja = svcvt_u32_f32_x(pg, ya), jb = svcvt_u32_f32_x(pg, yb);
            svbool_t m = svcmpne_u32(pg, ja, jb);
            if (!todas) m = svcmpgt_n_f32(svcmpge_n_f32(m, dt, 0.0f), svld1_f32(pg, b->tb + i), t + (float)s);
            svst1_u32(pg, o->a[s] + n[s], svand_n_u32_x(pg, svcompact_u32(m, ja), masc));
            svst1_u32(pg, o->b[s] + n[s], svand_n_u32_x(pg, svcompact_u32(m, jb), masc));
            n[s] += (int)svcntp_b32(pg, m);
        }
    }
    memcpy(o->n, n, sizeof(n));
}
KR_NUCLEO(, kr_cortes_sve)
#pragma GCC pop_options
#endif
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
#if defined(__x86_64__)
    if (bp_x86_v4()) return kr_cortes_avx512;
    if (bp_x86_v3()) return kr_cortes_avx2;
#else
#if defined(KR_SVE)
    if (bp_arm_nivel >= 1) return kr_cortes_sve;
#endif
    return kr_cortes_neon;
#endif
    return kr_cortes_esc;
}

/* Un bloque en la fila en curso: sus cortes caen en las celdas [px << ls, fin]. */
typedef struct kr_sitio { int j, px, fin; bool dentro; } kr_sitio;

#include "dibujo/kripta_relleno_rejilla_8bits.inc"

/* cnt: muestras de dentro de cada píxel, de nsub << ls. */
static void kr_pintar_fila(const kr_ctx *c, const uint16_t *cnt, int nsub, int y) {
    const int w = c->w;
    const size_t fila = (size_t)y * (size_t)w;
    if (c->mascara) {
        uint8_t *m = c->mascara + fila;
        const int mitad = nsub << c->ls >> 1;
        for (int px = 0; px < w; px++) m[px] = cnt[px] < mitad ? 0 : m[px];
        return;
    }
    const float inv = 1.0f / (float)(nsub << c->ls);
    for (int px = 0; px < w; px++) {
        const size_t idx = fila + (size_t)px;
        if (cnt[px] == 0 || (c->clip && !c->clip[idx])) continue;
        const float cov = (float)cnt[px] * inv;
        if (!c->surf->premul) composite_straight_px(&c->surf->rgba[idx * 4], c->r, c->g, c->b, c->a * cov, c->bm);
        else bp_composite_pixel(c->surf, (int)idx, c->r, c->g, c->b, c->a * cov, c->bm);
    }
}

static void kr_obrero(void *vctx, int k) {
    kr_ctx *c = (kr_ctx *)vctx;
    kr8_puesto p = {0};
    kr8_puesto_de(c, c->mem + (size_t)k * c->tam, &p);
    for (;;) {
        const int y = atomic_fetch_add_explicit(&c->fila, 1, memory_order_relaxed);
        if (y >= c->y1) break;
        kr8_fila(c, &p, y);
        kr_pintar_fila(c, p.cnt, KR_NSUB, y);
    }
    kr8_cerrar(&p);
}

/* ---------------------------------------------------------------- enganche */

/* Trozos de n tramos seguidos del path (no dependen de los hilos). */
static bool kr_trocear(kr_ctx *c, int64_t total, kr_par **parejas) {
    const bp_path *path = c->path;
    const int64_t n = total / KR_TROZOS_MAX > KR_TROZO ? total / KR_TROZOS_MAX : KR_TROZO;
    c->tr = (kr_trozo *)calloc((size_t)(total / n) + 1, sizeof(kr_trozo));
    *parejas = (kr_par *)malloc((size_t)total * sizeof(kr_par));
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
            p += t->n_tramos;             /* cada tramo deja una pareja como mucho */
        }
        hechos += cnt;
    }
    return true;
}

/* Tras kr_extraer: el sitio de cada pareja, los bloques y las vueltas a la izquierda. nsub: subfilas por fila.
 * false sin memoria. */
static bool kr_ordenar(kr_ctx *c, int nsub, int nt, void **mem_blq) {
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
    if (!c->es_union && c->fin[KR_DOS]) bp_p_repartir(kr_agrupar, c, (c->fin[KR_DOS] + KR_GRUPO - 1) / KR_GRUPO, nt);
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
    c->y0 = lo / nsub;
    c->y1 = (hi + nsub - 1) / nsub;
    return true;
}

/* Las medidas de una rejilla de T subfilas y 1 << ls subcolumnas por píxel. */
static void kr_medidas(kr_ctx *c, int T, int ls) {
    c->T = T; c->ls = ls; c->ws = c->w << ls;
    c->por_ws = 1.0f / (float)c->ws;
    while (c->T >> c->smin > 512) c->smin++;
    for (int s = c->smin; s < KR_CLASES; s++) { c->base[s] = c->ncub; c->ncub += (c->T >> s) + 1; }
    c->ncub *= KR_TIPOS;
}

#include "dibujo/kripta_relleno_union.inc"

/* Barre las filas [f0, f1) del path: pinta c.surf o recorta c.mascara, de w x h, y c no trae nada más. false (path barato,
 * coordenadas enormes o sin memoria) sin haber tocado nada: lo hace K0. */
static bool kr_barrer(kr_ctx c, const bp_path *path, bp_mat ctm, bool even_odd, int w, int h, int f0, int f1,
                      int num_threads) {
    if (h > 65535 || w + 2 > KR_CELDAS_MAX >> KR_LS_MIN || !bp_path_caro(path, ctm, h)) return false;
    int ls = c.mascara ? KR_LS_RECORTE : KRIPTA_KR_LS;
    while (w + 2 > KR_CELDAS_MAX >> ls) ls--;
    int64_t total = 0;
    for (int si = 0; si < path->sub_len; si++) {
        const int cnt = BP_SUB_COUNT(&path->subs[si]);
        if (cnt >= 2) total += cnt;
    }
    if (total == 0 || total > (1 << 30)) return false;

    c.path = path; c.ctm = ctm; c.w = w;
    c.par_impar = even_odd;
    atomic_init(&c.fallo, 0);
    int nt = num_threads > 1 ? num_threads : 1;
    if (nt > 64) nt = 64;
    if (!even_odd && !c.mascara && ku_barrer(c, h, total, nt, f0, f1)) return true;
    kr_medidas(&c, h * KR_NSUB, ls);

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
        ok = !atomic_load(&c.fallo) && kr_ordenar(&c, KR_NSUB, nt, &mem_blq);
    }
    if (ok) {
        c.y0 = c.y0 > f0 ? c.y0 : f0;
        c.y1 = c.y1 < f1 ? c.y1 : f1;
        if (c.y0 >= c.y1) c.y0 = c.y1 = f0;
        atomic_init(&c.fila, c.y0);
        const int filas = c.y1 - c.y0;
        if (nt > filas) nt = filas > 0 ? filas : 1;
        kr8_puesto p = {0};
        c.tam = kr8_puesto_de(&c, NULL, &p);
        mem = (char *)calloc((size_t)nt * c.tam + 64, 1);
        ok = mem != NULL;
        if (ok) {
            c.mem = (char *)(((uintptr_t)mem + 63u) & ~(uintptr_t)63u);
            bp_p_repartir(kr_obrero, &c, nt, nt);
            if (c.mascara) {      /* las filas que el path no toca */
                memset(c.mascara + (size_t)f0 * (size_t)w, 0, (size_t)(c.y0 - f0) * (size_t)w);
                memset(c.mascara + (size_t)c.y1 * (size_t)w, 0, (size_t)(f1 - c.y1) * (size_t)w);
            }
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

static bool kr_rellenar(const bp_path *path, bp_mat ctm, bool even_odd, float r, float g, float b, float a,
                        bp_blend_mode bm, const uint8_t *clip_mask, bp_surface *surf, int subfilas, int num_threads) {
    const kr_ctx c = {.surf = surf, .clip = clip_mask, .r = r, .g = g, .b = b, .a = a, .bm = bm, .nsub = subfilas};
    return kr_barrer(c, path, ctm, even_odd, surf->w, surf->h, 0, surf->h, num_threads);
}

/* El recorte de bp_rast_clip_filas. */
static bool kr_recortar(const bp_path *path, bp_mat ctm, bool even_odd, uint8_t *mascara, int w, int h, int f0, int f1,
                        int num_threads) {
    const kr_ctx c = {.mascara = mascara};
    return kr_barrer(c, path, ctm, even_odd, w, h, f0, f1, num_threads);
}
#endif /* BP_KR_INC */
