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
 * margen de kr_fila y las sumas de kr_contar); la subfila que no cabe se rehace con celdas de 32 (kr_subfila32).
 *
 * Parejas. Dos aristas seguidas del path, de sentidos opuestos y cercanas (los dos lados de un contorno fino) van
 * juntas: donde caen en la misma subcolumna se anulan y no hay que tocar la rejilla. La arista suelta va en pareja con
 * el tope de la derecha, fuera de la superficie. Es solo velocidad: la suma es la misma.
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

/* Pareja: x de cada lado, en subcolumnas (+ 1/2, para truncar), en la subfila ta y su paso por subfila. El lado a suma
 * una vuelta y el b la quita, en las subfilas [ta, tb). */
typedef struct kr_par { float xa, da, xb, db, ta, tb; } kr_par;

/* Las parejas, por bloques de vectores. */
typedef struct kr_bloque { float xa[KR_BLQ], da[KR_BLQ], xb[KR_BLQ], db[KR_BLQ], ta[KR_BLQ], tb[KR_BLQ]; } kr_bloque;
typedef struct kr_tramo { int lo, hi, lo2, hi2; } kr_tramo;   /* activa alguna en [lo, hi); todas en [lo2, hi2) */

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
    int nblq;
    int *izq;                     /* vueltas a la izquierda, por subfila */
    bool hay_izq;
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

/* Pareja de a (+1) y b (-1) en [u, v); NULL: el tope de la derecha. */
static inline void kr_poner(const kr_ctx *c, kr_trozo *t, const kr_arista *a, const kr_arista *b, int u, int v) {
    if (u >= v) return;
    const double S = (double)(1 << KRIPTA_KR_LS);
    kr_par *p = &t->p[t->n++];
    p->xa = a ? (float)(kr_fijo(kr_x(a, u) * S) + 0.5) : (float)c->ws;
    p->da = a ? (float)kr_fijo(a->dx * (0.25 * S)) : 0.0f;
    p->xb = b ? (float)(kr_fijo(kr_x(b, u) * S) + 0.5) : (float)c->ws;
    p->db = b ? (float)kr_fijo(b->dx * (0.25 * S)) : 0.0f;
    p->ta = (float)u;
    p->tb = (float)v;
}

static inline void kr_suelta(const kr_ctx *c, kr_trozo *t, const kr_arista *e, int u, int v) {
    if (e->dir > 0) kr_poner(c, t, e, NULL, u, v);
    else kr_poner(c, t, NULL, e, u, v);
}

/* Cada dos aristas dejan como mucho tres parejas: la común y un resto por cada extremo. */
static inline void kr_emparejar(const kr_ctx *c, kr_trozo *t, const kr_arista *e) {
    if (!t->hay) { t->pend = *e; t->hay = true; return; }
    const kr_arista *p = &t->pend;
    const int lp = p->v - p->u, le = e->v - e->u;
    if (le <= 2 && lp > 2) { kr_suelta(c, t, e, e->u, e->v); return; }   /* la base de una aguja: p sigue esperando */
    const int u = p->u > e->u ? p->u : e->u, v = p->v < e->v ? p->v : e->v;
    if (p->dir != e->dir && v > u && (int64_t)(v - u) * 4 >= (int64_t)(lp > le ? lp : le) * 3 &&
        fabs(kr_x(p, (u + v) / 2) - kr_x(e, (u + v) / 2)) <= 1.0) {
        kr_suelta(c, t, p, p->u, u);
        kr_suelta(c, t, e, e->u, u);
        kr_suelta(c, t, p, v, p->v);
        kr_suelta(c, t, e, v, e->v);
        if (p->dir > 0) kr_poner(c, t, p, e, u, v);
        else kr_poner(c, t, e, p, u, v);
        t->hay = false;
        return;
    }
    kr_suelta(c, t, p, p->u, p->v);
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
    if (xu < -w || xv < -w || xu > 2.0 * w || xv > 2.0 * w) {
        /* Solo las subfilas con x en [-w, 2w], para no perder precisión en float: antes de -w son vueltas a la
         * izquierda y después de 2w no cuentan. */
        const double ti = kr_fijo(4.0 * kr_fijo(e.y0 + kr_fijo(kr_fijo(-w - e.x0) / e.dx))) - 0.5;
        const double td = kr_fijo(4.0 * kr_fijo(e.y0 + kr_fijo(kr_fijo(2.0 * w - e.x0) / e.dx))) - 0.5;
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

/* Orden de las parejas: primero por cubo (clase de altura y, en ella, subfila en que empiezan), y así las filas se
 * saltan los bloques que no las tocan; en el cubo, por casilla de una cuadrícula (x donde empieza, x donde acaba) en
 * orden Z, y así las de un bloque van juntas en todas las filas y sus celdas caben en la caché. */
static inline int kr_cubo(const kr_ctx *c, const kr_par *p) {
    const int ta = (int)p->ta, l = (int)p->tb - ta;
    int s = 31 - __builtin_clz((unsigned)l);
    if (s < c->smin) s = c->smin;
    return c->base[s] + (ta >> s);
}

/* Los 8 bits bajos de v, separados por ceros. */
static inline int kr_separar(int v) {
    v = (v | v << 4) & 0x0F0F;
    v = (v | v << 2) & 0x3333;
    return (v | v << 1) & 0x5555;
}

static inline int kr_casilla(const kr_ctx *c, const kr_par *p) {
    const int q = c->cas0[kr_cubo(c, p)], lado = 1 << (q & 15);
    const float dt = p->tb - p->ta, xa1 = p->xa + p->da * dt, xb1 = p->xb + p->db * dt;
    const float x0 = p->xa < p->xb ? p->xa : p->xb, x1 = xa1 < xb1 ? xa1 : xb1;
    int i = (int)(x0 * c->por_ws * (float)lado), j = (int)(x1 * c->por_ws * (float)lado);
    i = i < 0 ? 0 : (i >= lado ? lado - 1 : i);
    j = j < 0 ? 0 : (j >= lado ? lado - 1 : j);
    return (q >> 4) + (kr_separar(i) << 1 | kr_separar(j));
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
    if (t->hay) kr_suelta(c, t, &t->pend, t->pend.u, t->pend.v);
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
    for (int j = 0; j < t->n; j++) cas[kr_casilla(c, &t->p[j])]++;
}

/* Las parejas del trozo k, a su sitio en los bloques. */
static void kr_colocar(void *vctx, int k) {
    kr_ctx *c = (kr_ctx *)vctx;
    const kr_trozo *t = &c->tr[k];
    int *cas = c->casillas + (size_t)k * (size_t)c->ncas;
    for (int j = 0; j < t->n; j++) {
        const kr_par *p = &t->p[j];
        const int s = cas[kr_casilla(c, p)]++, i = s % KR_BLQ;
        kr_bloque *b = &c->blq[s / KR_BLQ];
        b->xa[i] = p->xa; b->da[i] = p->da;
        b->xb[i] = p->xb; b->db[i] = p->db;
        b->ta[i] = p->ta; b->tb[i] = p->tb;
    }
}

/* ---------------------------------------------------------------- de las parejas a la rejilla */

/* Celdas de los dos lados de las parejas de b en la subfila t, solo de las que no se anulan: ia (suma) e ib (resta).
 * Devuelve cuántas. todas: la subfila está en todas las parejas del bloque. */
static inline int kr_cortes_esc_(const kr_bloque *b, float t, float ws, bool todas, uint32_t *ia, uint32_t *ib) {
    int n = 0;
    for (int i = 0; i < KR_BLQ; i++) {
        const float dt = t - b->ta[i];
        float xa = BP_MASF(dt, b->da[i], b->xa[i]), xb = BP_MASF(dt, b->db[i], b->xb[i]);
        xa = xa > 0.0f ? xa : 0.0f;
        xb = xb > 0.0f ? xb : 0.0f;
        ia[n] = (uint32_t)(int32_t)(xa < ws ? xa : ws);
        ib[n] = (uint32_t)(int32_t)(xb < ws ? xb : ws);
        n += (ia[n] != ib[n]) & (todas | ((dt >= 0.0f) & (t < b->tb[i])));
    }
    return n;
}

static int kr_cortes_esc(const kr_bloque *b, float t, float ws, bool todas, uint8_t (*lut)[16], uint32_t *ia,
                         uint32_t *ib) {
    (void)lut;
    return kr_cortes_esc_(b, t, ws, todas, ia, ib);
}

#if defined(__x86_64__) && defined(__GNUC__)
__attribute__((target("avx512f,popcnt")))
static int kr_cortes_avx512(const kr_bloque *b, float t, float ws, bool todas, uint8_t (*lut)[16], uint32_t *ia,
                            uint32_t *ib) {
    (void)lut;
    const __m512 vt = _mm512_set1_ps(t), vw = _mm512_set1_ps(ws), cero = _mm512_setzero_ps();
    int n = 0;
    for (int i = 0; i < KR_BLQ; i += 16) {
        const __m512 dt = _mm512_sub_ps(vt, _mm512_loadu_ps(b->ta + i));
        const __m512 xa = _mm512_fmadd_ps(dt, _mm512_loadu_ps(b->da + i), _mm512_loadu_ps(b->xa + i));
        const __m512 xb = _mm512_fmadd_ps(dt, _mm512_loadu_ps(b->db + i), _mm512_loadu_ps(b->xb + i));
        const __m512i ja = _mm512_cvttps_epi32(_mm512_min_ps(_mm512_max_ps(xa, cero), vw));
        const __m512i jb = _mm512_cvttps_epi32(_mm512_min_ps(_mm512_max_ps(xb, cero), vw));
        __mmask16 m = _mm512_cmpneq_epi32_mask(ja, jb);
        if (!todas)
            m = _mm512_mask_cmp_ps_mask(_mm512_mask_cmp_ps_mask(m, dt, cero, _CMP_GE_OQ), vt,
                                        _mm512_loadu_ps(b->tb + i), _CMP_LT_OQ);
        _mm512_storeu_si512(ia + n, _mm512_maskz_compress_epi32(m, ja));
        _mm512_storeu_si512(ib + n, _mm512_maskz_compress_epi32(m, jb));
        n += (int)_mm_popcnt_u32(m);
    }
    return n;
}

__attribute__((target("avx2,fma,popcnt")))
static int kr_cortes_avx2(const kr_bloque *b, float t, float ws, bool todas, uint8_t (*lut)[16], uint32_t *ia,
                          uint32_t *ib) {
    const __m256 vt = _mm256_set1_ps(t), vw = _mm256_set1_ps(ws), cero = _mm256_setzero_ps();
    int n = 0;
    for (int i = 0; i < KR_BLQ; i += 8) {
        const __m256 dt = _mm256_sub_ps(vt, _mm256_loadu_ps(b->ta + i));
        const __m256 xa = _mm256_fmadd_ps(dt, _mm256_loadu_ps(b->da + i), _mm256_loadu_ps(b->xa + i));
        const __m256 xb = _mm256_fmadd_ps(dt, _mm256_loadu_ps(b->db + i), _mm256_loadu_ps(b->xb + i));
        const __m256i ja = _mm256_cvttps_epi32(_mm256_min_ps(_mm256_max_ps(xa, cero), vw));
        const __m256i jb = _mm256_cvttps_epi32(_mm256_min_ps(_mm256_max_ps(xb, cero), vw));
        unsigned m = 0xFFu ^ (unsigned)_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(ja, jb)));
        if (!todas)
            m &= (unsigned)_mm256_movemask_ps(_mm256_and_ps(_mm256_cmp_ps(dt, cero, _CMP_GE_OQ),
                                              _mm256_cmp_ps(vt, _mm256_loadu_ps(b->tb + i), _CMP_LT_OQ)));
        const __m256i q = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i *)(const void *)lut[m]));
        _mm256_storeu_si256((__m256i *)(void *)(ia + n), _mm256_permutevar8x32_epi32(ja, q));
        _mm256_storeu_si256((__m256i *)(void *)(ib + n), _mm256_permutevar8x32_epi32(jb, q));
        n += (int)_mm_popcnt_u32(m);
    }
    return n;
}
#elif defined(__aarch64__)
static int kr_cortes_neon(const kr_bloque *b, float t, float ws, bool todas, uint8_t (*lut)[16], uint32_t *ia,
                          uint32_t *ib) {
    static const uint32_t pesos[4] = {1, 2, 4, 8};
    const float32x4_t vt = vdupq_n_f32(t), vw = vdupq_n_f32(ws), cero = vdupq_n_f32(0.0f);
    const uint32x4_t vp = vld1q_u32(pesos);
    int n = 0;
    for (int i = 0; i < KR_BLQ; i += 4) {
        const float32x4_t dt = vsubq_f32(vt, vld1q_f32(b->ta + i));
        const float32x4_t xa = vfmaq_f32(vld1q_f32(b->xa + i), dt, vld1q_f32(b->da + i));
        const float32x4_t xb = vfmaq_f32(vld1q_f32(b->xb + i), dt, vld1q_f32(b->db + i));
        const uint32x4_t ja = vcvtq_u32_f32(vminq_f32(vmaxq_f32(xa, cero), vw));
        const uint32x4_t jb = vcvtq_u32_f32(vminq_f32(vmaxq_f32(xb, cero), vw));
        uint32x4_t dist = vmvnq_u32(vceqq_u32(ja, jb));
        if (!todas) dist = vandq_u32(dist, vandq_u32(vcgeq_f32(dt, cero), vcltq_f32(vt, vld1q_f32(b->tb + i))));
        const unsigned m = vaddvq_u32(vandq_u32(dist, vp));
        const uint8x16_t q = vld1q_u8(lut[m]);
        vst1q_u32(ia + n, vreinterpretq_u32_u8(vqtbl1q_u8(vreinterpretq_u8_u32(ja), q)));
        vst1q_u32(ib + n, vreinterpretq_u32_u8(vqtbl1q_u8(vreinterpretq_u8_u32(jb), q)));
        n += __builtin_popcount(m);
    }
    return n;
}
#endif

typedef int (*kr_cortes_fn)(const kr_bloque *, float, float, bool, uint8_t (*)[16], uint32_t *, uint32_t *);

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
static inline uint32_t kr_contar_(const int16_t *d, uint32_t *n, int w) {
    const int S = 1 << KRIPTA_KR_LS;
    uint32_t mayor = 0;
    for (int px = 0; px < w; px++, d += S) {
        int s = 0;
        for (int q = 0; q < S; q++) s += d[q] < 0 ? -d[q] : d[q];
        n[px] = (uint32_t)s;
        mayor = n[px] > mayor ? n[px] : mayor;
    }
    return mayor;
}
BP_X86_VERSION(uint32_t, kr_contar_, (const int16_t *d, uint32_t *n, int w), (d, n, w))

typedef struct kr_puesto {
    int16_t *d[BP_K0_SUBFILAS];
    int32_t *d32;
    uint32_t *n, *ia, *ib;
    uint16_t *cnt;
} kr_puesto;

/* Reparte el puesto k (todo a cero); con mem NULL, solo mide. */
static size_t kr_puesto_de(const kr_ctx *c, char *mem, kr_puesto *p) {
    size_t u = 0;
#define KR_TOMAR(dst, tipo, cuantos) do { \
        if (mem) (dst) = (tipo *)(void *)(mem + u); \
        u += (((size_t)(cuantos) * sizeof(tipo) + 63u) & ~(size_t)63u) + 64u; \
    } while (0)
    for (int s = 0; s < BP_K0_SUBFILAS; s++) KR_TOMAR(p->d[s], int16_t, c->ws + 1);
    KR_TOMAR(p->n, uint32_t, c->w);
    KR_TOMAR(p->cnt, uint16_t, c->w);
    KR_TOMAR(p->ia, uint32_t, KR_BLQ + 16);
    KR_TOMAR(p->ib, uint32_t, KR_BLQ + 16);
    KR_TOMAR(p->d32, int32_t, c->ws + 1);
#undef KR_TOMAR
    return (u + 4095u) & ~(size_t)4095u;
}

/* La subfila t entera con celdas de 32 bits. */
static void kr_subfila32(const kr_ctx *c, const kr_puesto *p, kr_cortes_fn cortes, int t, int32_t izq) {
    for (int j = 0; j < c->nblq; j++) {
        const kr_tramo *m = &c->tm[j];
        if (t < m->lo || t >= m->hi) continue;
        const int n = cortes(&c->blq[j], (float)t, (float)c->ws, t >= m->lo2 && t < m->hi2, c->lut, p->ia, p->ib);
        for (int i = 0; i < n; i++) { p->d32[p->ia[i]]++; p->d32[p->ib[i]]--; }
    }
    p->d32[c->ws] = 0;
    for (int px = 0; px < c->w; px++) p->n[px] = 1;
    kr_resolver32(p->d32, p->n, c->w, KRIPTA_KR_LS, izq, c->par_impar, p->cnt);
}

static void kr_fila(const kr_ctx *c, const kr_puesto *p, kr_cortes_fn cortes, int y) {
    const int t0 = y * BP_K0_SUBFILAS, w = c->w;
    /* margen: cuánto puede crecer aún cualquier celda de la subfila sin pasar de 32767. Cada pareja que se deja cambia
     * una celda en 1 como mucho; cuando se agota, se mira la mayor. */
    int margen[BP_K0_SUBFILAS];
    bool ancha[BP_K0_SUBFILAS] = {false}, tocada[BP_K0_SUBFILAS] = {false};
    for (int s = 0; s < BP_K0_SUBFILAS; s++) margen[s] = 32767;
    for (int j = 0; j < c->nblq; j++) {
        const kr_tramo *m = &c->tm[j];
        if (t0 + BP_K0_SUBFILAS <= m->lo || t0 >= m->hi) continue;
        for (int s = 0; s < BP_K0_SUBFILAS; s++) {
            const int t = t0 + s;
            if (t < m->lo || t >= m->hi || ancha[s]) continue;
            const int n = cortes(&c->blq[j], (float)t, (float)c->ws, t >= m->lo2 && t < m->hi2, c->lut, p->ia, p->ib);
            if (n == 0) continue;
            uint16_t *d = (uint16_t *)p->d[s];
            tocada[s] = true;
            if (margen[s] < n) {
                margen[s] = 32767 - BP_X86_FN(kr_mayor_)(p->d[s], c->ws);
                if (margen[s] < n) { ancha[s] = true; continue; }
            }
            margen[s] -= n;
            for (int i = 0; i < n; i++) { d[p->ia[i]]++; d[p->ib[i]]--; }
        }
    }
    memset(p->cnt, 0, (size_t)w * sizeof(uint16_t));
    for (int s = 0; s < BP_K0_SUBFILAS; s++) {
        const int32_t izq = c->izq[t0 + s];
        p->d[s][c->ws] = 0;
        if (tocada[s] && !ancha[s] && BP_X86_FN(kr_contar_)(p->d[s], p->n, w) > 32767u) ancha[s] = true;
        if (ancha[s]) {
            memset(p->d[s], 0, (size_t)c->ws * sizeof(int16_t));
            kr_subfila32(c, p, cortes, t0 + s, izq);
        } else if (tocada[s] || izq != 0) {
            kr_resolver16(p->d[s], p->n, w, KRIPTA_KR_LS, izq, c->par_impar, p->cnt);
        }
    }
    const float inv = 1.0f / (float)(BP_K0_SUBFILAS << KRIPTA_KR_LS);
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
    for (int b = 0; b < c->ncas; b++) { const int m = sig[b]; sig[b] = n; n += m; }
    for (int k = 0; k < c->ntr; k++)
        for (int b = 0; b < c->ncas; b++) {
            int *q = &c->casillas[(size_t)k * (size_t)c->ncas + (size_t)b];
            const int m = *q;
            *q = sig[b];
            sig[b] += m;
        }
    c->nblq = (n + KR_BLQ - 1) / KR_BLQ;
    *mem_blq = malloc((size_t)c->nblq * sizeof(kr_bloque) + 64);
    c->tm = (kr_tramo *)malloc((size_t)(c->nblq + 1) * sizeof(kr_tramo));
    if (!*mem_blq || !c->tm) return false;
    c->blq = (kr_bloque *)(void *)(((uintptr_t)*mem_blq + 63u) & ~(uintptr_t)63u);
    bp_p_repartir(kr_colocar, c, c->ntr, nt);
    if (n % KR_BLQ) {             /* relleno del último bloque: parejas que siempre se anulan */
        kr_bloque *b = &c->blq[c->nblq - 1];
        for (int i = n % KR_BLQ; i < KR_BLQ; i++) {
            b->xa[i] = b->xb[i] = b->da[i] = b->db[i] = 0.0f;
            b->ta[i] = b->ta[0];
            b->tb[i] = b->tb[0];
        }
    }
    for (int j = 0; j < c->nblq; j++) {
        const kr_bloque *b = &c->blq[j];
        float a0 = b->ta[0], a1 = a0, b0 = b->tb[0], b1 = b0;
        for (int i = 1; i < KR_BLQ; i++) {
            a0 = b->ta[i] < a0 ? b->ta[i] : a0;
            a1 = b->ta[i] > a1 ? b->ta[i] : a1;
            b0 = b->tb[i] < b0 ? b->tb[i] : b0;
            b1 = b->tb[i] > b1 ? b->tb[i] : b1;
        }
        c->tm[j] = (kr_tramo){(int)a0, (int)b1, (int)a1, (int)b0};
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
    atomic_init(&c->fila, lo / BP_K0_SUBFILAS);
    c->y1 = (hi + BP_K0_SUBFILAS - 1) / BP_K0_SUBFILAS;
    return true;
}

/* true si lo ha pintado; false (path barato, coordenadas enormes o sin memoria): lo pinta K0. */
static bool kr_rellenar(const bp_path *path, bp_mat ctm, bool even_odd, float r, float g, float b, float a,
                        bp_blend_mode bm, const uint8_t *clip_mask, bp_surface *surf, int num_threads) {
    const int w = surf->w, h = surf->h;
    if (h > 65535 || ((int64_t)w << KRIPTA_KR_LS) > (1 << 23) || !ov2_caro(path, ctm, h)) return false;
    int64_t total = 0;
    for (int si = 0; si < path->sub_len; si++) {
        const int cnt = BP_SUB_COUNT(&path->subs[si]);
        if (cnt >= 2) total += cnt;
    }
    if (total == 0 || total > (1 << 30)) return false;

    kr_ctx c;
    memset(&c, 0, sizeof(c));
    c.path = path; c.ctm = ctm; c.w = w; c.T = h * BP_K0_SUBFILAS; c.ws = w << KRIPTA_KR_LS;
    c.por_ws = 1.0f / (float)c.ws;
    c.par_impar = even_odd; c.surf = surf; c.clip = clip_mask;
    c.r = r; c.g = g; c.b = b; c.a = a; c.bm = bm;
    atomic_init(&c.fallo, 0);
    while (c.T >> c.smin > 1024) c.smin++;
    for (int s = c.smin; s < KR_CLASES; s++) { c.base[s] = c.ncub; c.ncub += (c.T >> s) + 1; }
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
