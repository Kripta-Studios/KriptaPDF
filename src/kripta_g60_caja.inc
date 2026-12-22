/* SPDX-License-Identifier: AGPL-3.0-only */
/* G60/G61 (Kripta Studios, 2026-12-18): suma por cajas sobre las piezas de la tubería G60.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie), AGPL-3.0-only. Solo con KRIPTA_G60.
 *
 * Idea (sumas privadas por hilo de la fila de salida en curso, volcado con contador de bytes
 * pendientes por fila, bytes sueltos de un píxel partido entre piezas tratados uno a uno)
 * reimplementada a partir de Quijote 2 v2.0.0, src/imagen.c (MIT, (c) 2026 Damián Verde,
 * github.com/DVerdeV/quijote@76eb41b). Sin código copiado: aquí las fronteras de caja, la
 * correspondencia fila -> fila de salida y el redondeo los decide el llamador (los de Kret).
 *
 * Cada columna y cada fila pesan 1 << bits y son de una celda (col, dyt) o se parten entre esa y la siguiente (sig:
 * lo que va a la siguiente; en las columnas, la siguiente en el orden de lectura). Se suman enteros sin signo de 64 bits: el resultado no depende del orden ni del reparto
 * en piezas. Al cerrar una fila de salida el peso de la celda es alto(dy) * ancho(celda).
 *
 * Cada hilo tiene dos ranuras privadas de fila de salida. Se vuelcan al cambiar de fila, al acabar cada parte de la tubería y
 * al final. Al volcar se resta del contador de bytes pendientes de la fila; a cero, la fila
 * está completa y se compone (una sola vez) con el callback componer. */
#ifndef BP_G60_CAJA_INC
#define BP_G60_CAJA_INC

typedef struct g60_ranura_fila {
    int dy;          /* -1 libre */
    int lo, hi;      /* celdas tocadas [lo, hi) */
    uint64_t bytes;  /* bytes fuente de esta fila de salida ya sumados */
    uint64_t *s;     /* dst_w * 3 */
} g60_ranura_fila;

typedef struct g60_priv {
    uint64_t *h;     /* dst_w * 3: suma horizontal del segmento en curso */
    int lo, hi;
    g60_ranura_fila f[2];
    int turno;
} g60_priv;

typedef struct g60_columna {
    int32_t celda;   /* celda de la columna, o la primera que se lee si está partida; puede no estar en [0, dst_w) */
    int32_t fin;     /* fin del tramo de columnas de la misma celda; solo la última puede estar partida */
    uint32_t sig;    /* peso que va a celda + paso; 0: columna entera */
} g60_columna;

typedef struct g60_caja {
    int comps, hilos;
    int bits;                /* peso de una fila o columna entera: 1 << bits */
    size_t row_bytes;
    int64_t img_w, img_h;
    int dst_w, dst_h;
    const g60_columna *col;
    int paso;                /* 1, o -1 si la imagen se dibuja de derecha a izquierda */
    const int32_t *dyt;      /* por fila: fila de salida, o la primera de dos (puede estar fuera de [0, dst_h)) */
    const uint32_t *sig;     /* por fila: peso que va a la fila de salida siguiente */
    const uint64_t *ancho;   /* peso de las columnas de cada celda */
    int64_t filas_lim;       /* filas >= filas_lim no cuentan (parada anticipada) */
    uint64_t *faltan;        /* por fila de salida */
    uint64_t *alto;          /* peso de las filas fuente de cada fila de salida */
    uint64_t **acc;          /* por fila de salida: dst_w * 4 compartidas */
    uint8_t *cerrada;
    pthread_mutex_t mu[64];
    pthread_mutex_t comp_mu;
    void (*componer)(void *ctx, int dy, const uint64_t *celdas);
    void *ctx;
    g60_priv priv[G60_MAX_HILOS];
    int listo;               /* cerrojos iniciados */
    _Atomic int error;
} g60_caja;

/* ---------------------------------------------------------------- núcleos de suma */

#if G60_X86
static inline __m128i g60_x86_lee(const void *p, int t) { return _mm_loadu_si128((const __m128i *)p + t); }
static inline uint64_t g60_x86_total(__m128i a) {
    return (uint64_t)_mm_cvtsi128_si64(a) + (uint64_t)_mm_cvtsi128_si64(_mm_unpackhi_epi64(a, a));
}
/* Suma en a[k] el canal k de tres vectores seguidos de muestras entrelazadas menores que 256. m[r]: las posiciones j con
 * j % 3 = r; las del canal k en el vector t son las de r = (k + paso * t) % 3 (paso 2 si las muestras son bytes, y 1 si
 * son de 16 bits). Cada canal se junta en un vector con máscaras disjuntas y psadbw lo suma (enteros exactos). */
#define G60_X86_CANAL(k, paso) a[k] = _mm_add_epi64(a[k], _mm_sad_epu8(_mm_or_si128(_mm_or_si128( \
        _mm_and_si128(v0, m[k]), _mm_and_si128(v1, m[((k) + (paso)) % 3])), \
        _mm_and_si128(v2, m[((k) + 2 * (paso)) % 3])), _mm_setzero_si128()))
#define G60_X86_CANALES(paso) do { G60_X86_CANAL(0, paso); G60_X86_CANAL(1, paso); G60_X86_CANAL(2, paso); } while (0)
#endif

/* Suma n píxeles RGB de 8 bits (n >= 0). */
static inline void g60_sumar_rgb8(const uint8_t *p, size_t n, uint64_t *s) {
    size_t i = 0;
#if defined(BP_K40_NEON)
    if (n >= 16) {
        bp_k40_sum_rgb_neon(p, (int)n, &s[0], &s[1], &s[2]);
        return;
    }
#elif G60_X86
    if (n >= 16) {
        /* 16 píxeles son 3 vectores. Los n % 16 del final, con los 16 últimos y los ya sumados a cero (sin_sumar + 3 * r:
         * solo los r últimos píxeles). */
        static const uint8_t sin_sumar[96] = {
            [48] = 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
            255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
            255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
        const __m128i m0 = _mm_setr_epi8(-1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1);
        const __m128i m[3] = {m0, _mm_slli_si128(m0, 1), _mm_slli_si128(m0, 2)};
        __m128i a[3] = {_mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_si128()};
        for (; n - i >= 16; i += 16) {
            const uint8_t *q = p + 3 * i;
            const __m128i v0 = g60_x86_lee(q, 0), v1 = g60_x86_lee(q, 1), v2 = g60_x86_lee(q, 2);
            G60_X86_CANALES(2);
        }
        if (i < n) {
            const uint8_t *q = p + 3 * (n - 16), *t = sin_sumar + 3 * (n - i);
            const __m128i v0 = _mm_and_si128(g60_x86_lee(q, 0), g60_x86_lee(t, 0)),
                          v1 = _mm_and_si128(g60_x86_lee(q, 1), g60_x86_lee(t, 1)),
                          v2 = _mm_and_si128(g60_x86_lee(q, 2), g60_x86_lee(t, 2));
            G60_X86_CANALES(2);
        }
        for (int k = 0; k < 3; k++) s[k] += g60_x86_total(a[k]);
        return;
    }
#endif
    uint64_t r = 0, g = 0, b = 0;
    for (; i < n; i++) {
        r += p[3 * i];
        g += p[3 * i + 1];
        b += p[3 * i + 2];
    }
    s[0] += r;
    s[1] += g;
    s[2] += b;
}

static inline void g60_sumar_gris8(const uint8_t *p, size_t n, uint64_t *s) {
    size_t i = 0;
#if G60_NEON
    while (n - i >= 16) {
        uint32x4_t a = vdupq_n_u32(0);
        size_t tope = n - i;
        if (tope > ((size_t)1 << 20)) tope = (size_t)1 << 20;
        tope = i + (tope & ~(size_t)15);
        while (i < tope) {
            size_t fin = tope - i > 16u * 128u ? i + 16u * 128u : tope;
            uint16x8_t v16 = vdupq_n_u16(0);
            for (; i < fin; i += 16) v16 = vpadalq_u8(v16, vld1q_u8(p + i));
            a = vpadalq_u16(a, v16);
        }
        s[0] += vaddlvq_u32(a);
    }
#elif G60_X86
    if (n >= 16) {
        const __m128i z = _mm_setzero_si128();
        __m128i a = z;
        for (; n - i >= 16; i += 16)
            a = _mm_add_epi64(a, _mm_sad_epu8(_mm_loadu_si128((const __m128i *)(const void *)(p + i)), z));
        s[0] += (uint64_t)_mm_cvtsi128_si64(a) + (uint64_t)_mm_cvtsi128_si64(_mm_unpackhi_epi64(a, a));
    }
#endif
    uint64_t r = 0;
    for (; i < n; i++) r += p[i];
    s[0] += r;
}

/* G61: los mismos núcleos sobre símbolos de 16 bits sin resolver (tabla[s] = byte real;
 * s < 256 es el propio byte). Los grupos sin marcadores se suman directamente. */
static inline void g60_sumar_rgb16(const uint16_t *p, size_t n, uint64_t *s, const uint8_t *tabla) {
    uint64_t r = 0, g = 0, b = 0;
    size_t i = 0;
#if G60_NEON
    /* sin_sumar + m: solo los m últimos carriles */
    static const uint16_t sin_sumar[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    const size_t enteros = n & ~(size_t)7;
    while (n >= 8 && i < n) {
        uint32x4_t a0 = vdupq_n_u32(0), a1 = vdupq_n_u32(0), a2 = vdupq_n_u32(0);
        size_t tope = enteros - i;
        if (tope > ((size_t)1 << 20)) tope = (size_t)1 << 20; /* carriles de 32 bits: sin desborde */
        tope += i;
        for (; i < tope; i += 8) {
            uint16x8x3_t v = vld3q_u16(p + 3 * i);
            uint16x8_t o = vorrq_u16(vorrq_u16(v.val[0], v.val[1]), v.val[2]);
            if (G60_PROB(vmaxvq_u16(o) < 256u)) {
                a0 = vpadalq_u16(a0, v.val[0]);
                a1 = vpadalq_u16(a1, v.val[1]);
                a2 = vpadalq_u16(a2, v.val[2]);
            } else {
                for (size_t k = i; k < i + 8; k++) {
                    r += tabla[p[3 * k]];
                    g += tabla[p[3 * k + 1]];
                    b += tabla[p[3 * k + 2]];
                }
            }
        }
        if (i == enteros && i < n) {
            /* Los n - i del final, con los 8 últimos y los ya sumados a cero. */
            const uint16x8_t m = vld1q_u16(sin_sumar + (n - i));
            uint16x8x3_t v = vld3q_u16(p + 3 * (n - 8));
            for (int k = 0; k < 3; k++) v.val[k] = vandq_u16(v.val[k], m);
            uint16x8_t o = vorrq_u16(vorrq_u16(v.val[0], v.val[1]), v.val[2]);
            if (G60_PROB(vmaxvq_u16(o) < 256u)) {
                a0 = vpadalq_u16(a0, v.val[0]);
                a1 = vpadalq_u16(a1, v.val[1]);
                a2 = vpadalq_u16(a2, v.val[2]);
                i = n;
            }
        }
        s[0] += vaddlvq_u32(a0);
        s[1] += vaddlvq_u32(a1);
        s[2] += vaddlvq_u32(a2);
        if (i == enteros) break;
    }
#elif G60_X86
    if (n >= 8) {
        /* 8 píxeles son 3 vectores de muestras de 16 bits; el resto, como en g60_sumar_rgb8. */
        static const uint16_t sin_sumar[48] = {
            [24] = 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535,
            65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535};
        const __m128i m0 = _mm_setr_epi16(-1, 0, 0, -1, 0, 0, -1, 0), z = _mm_setzero_si128();
        const __m128i m[3] = {m0, _mm_slli_si128(m0, 2), _mm_slli_si128(m0, 4)};
        __m128i a[3] = {z, z, z};
        while (i < n) {
            const size_t q = n - i >= 8 ? i : n - 8, fin = q + 8;       /* se suman los píxeles [i, fin) */
            const uint16_t *t = sin_sumar + 3 * (fin - i);
            const __m128i v0 = _mm_and_si128(g60_x86_lee(p + 3 * q, 0), g60_x86_lee(t, 0)),
                          v1 = _mm_and_si128(g60_x86_lee(p + 3 * q, 1), g60_x86_lee(t, 1)),
                          v2 = _mm_and_si128(g60_x86_lee(p + 3 * q, 2), g60_x86_lee(t, 2));
            const __m128i alto = _mm_srli_epi16(_mm_or_si128(_mm_or_si128(v0, v1), v2), 8);
            if (G60_PROB(_mm_movemask_epi8(_mm_cmpeq_epi16(alto, z)) == 0xFFFF)) {
                G60_X86_CANALES(1);
                i = fin;
            } else {
                for (; i < fin; i++) {
                    r += tabla[p[3 * i]];
                    g += tabla[p[3 * i + 1]];
                    b += tabla[p[3 * i + 2]];
                }
            }
        }
        for (int k = 0; k < 3; k++) s[k] += g60_x86_total(a[k]);
    }
#endif
    for (; i < n; i++) {
        r += tabla[p[3 * i]];
        g += tabla[p[3 * i + 1]];
        b += tabla[p[3 * i + 2]];
    }
    s[0] += r;
    s[1] += g;
    s[2] += b;
}

static inline void g60_sumar_gris16(const uint16_t *p, size_t n, uint64_t *s, const uint8_t *tabla) {
    size_t i = 0;
#if G60_NEON
    while (n - i >= 8) {
        uint32x4_t a = vdupq_n_u32(0);
        size_t tope = n - i;
        if (tope > ((size_t)1 << 20)) tope = (size_t)1 << 20;
        tope = i + (tope & ~(size_t)7);
        uint64_t r = 0;
        for (; i < tope; i += 8) {
            uint16x8_t v = vld1q_u16(p + i);
            if (G60_PROB(vmaxvq_u16(v) < 256u)) {
                a = vpadalq_u16(a, v);
            } else {
                for (size_t k = i; k < i + 8; k++) r += tabla[p[k]];
            }
        }
        s[0] += vaddlvq_u32(a) + r;
    }
#endif
    uint64_t r = 0;
    for (; i < n; i++) r += tabla[p[i]];
    s[0] += r;
}

/* ---------------------------------------------------------------- filas de salida */

static void g60_caja_cerrar(g60_caja *c, int dy, uint64_t *celdas) {
    const int w = c->dst_w;
    const uint64_t alto = c->alto[dy];
    for (int dx = 0; dx < w; dx++) {
        uint64_t *e = celdas + (size_t)dx * 4u;
        if (c->comps == 1) e[1] = e[2] = e[0];
        e[3] = alto * c->ancho[dx];
    }
    pthread_mutex_lock(&c->comp_mu);
    c->componer(c->ctx, dy, celdas);
    pthread_mutex_unlock(&c->comp_mu);
}

static void g60_caja_volcar(g60_caja *c, g60_ranura_fila *f) {
    if (f->dy < 0) return;
    const int dy = f->dy;
    uint64_t *cerrar = NULL;
    pthread_mutex_lock(&c->mu[dy & 63]);
    uint64_t *a = c->acc[dy];
    if (!a && !c->cerrada[dy]) {
        a = (uint64_t *)calloc((size_t)c->dst_w * 4u, sizeof(uint64_t));
        c->acc[dy] = a;
        if (!a) atomic_store(&c->error, 1);
    }
    if (a) {
        for (int dx = f->lo; dx < f->hi; dx++)
            for (int k = 0; k < 3; k++) a[(size_t)dx * 4u + (size_t)k] += f->s[(size_t)dx * 3u + (size_t)k];
        if (c->faltan[dy] >= f->bytes) c->faltan[dy] -= f->bytes;
        else atomic_store(&c->error, 1);
        if (c->faltan[dy] == 0) {
            cerrar = a;
            c->acc[dy] = NULL;
            c->cerrada[dy] = 1;
        }
    } else if (c->cerrada[dy]) {
        atomic_store(&c->error, 1); /* bytes de una fila ya compuesta: no debe pasar */
    }
    pthread_mutex_unlock(&c->mu[dy & 63]);
    if (f->lo < f->hi) memset(f->s + (size_t)f->lo * 3u, 0, (size_t)(f->hi - f->lo) * 3u * sizeof(uint64_t));
    f->dy = -1;
    f->lo = c->dst_w;
    f->hi = 0;
    f->bytes = 0;
    if (cerrar) {
        g60_caja_cerrar(c, dy, cerrar);
        free(cerrar);
    }
}

static g60_ranura_fila *g60_caja_ranura(g60_caja *c, g60_priv *v, int dy, int otra) {
    if (v->f[0].dy == dy) return &v->f[0];
    if (v->f[1].dy == dy) return &v->f[1];
    int i = v->f[0].dy < 0 ? 0 : v->f[1].dy < 0 ? 1 : -1;
    if (i < 0) {
        /* las dos ocupadas: se vuelca la que no es la otra fila de esta fila fuente */
        i = v->f[0].dy == otra ? 1 : v->f[1].dy == otra ? 0 : v->turno;
        v->turno ^= 1;
        g60_caja_volcar(c, &v->f[i]);
    }
    v->f[i].dy = dy;
    return &v->f[i];
}

/* Suma la parte `peso` del segmento en la fila de salida dy; `otra` es la otra fila de salida de esta fila fuente. */
static void g60_caja_llevar(g60_caja *c, g60_priv *v, int dy, int otra, uint32_t peso, size_t bytes) {
    if (peso == 0 || dy < 0 || dy >= c->dst_h) return;
    g60_ranura_fila *f = g60_caja_ranura(c, v, dy, otra);
    if (v->lo < f->lo) f->lo = v->lo;
    if (v->hi > f->hi) f->hi = v->hi;
    uint64_t *d = f->s, *h = v->h;
    const size_t k0 = (size_t)v->lo * 3u, k1 = (size_t)v->hi * 3u;
    if (peso == 1u << c->bits) {
        for (size_t k = k0; k < k1; k++) d[k] += h[k] << c->bits;
    } else {
        for (size_t k = k0; k < k1; k++) d[k] += h[k] * peso;
    }
    f->bytes += bytes;
}

/* Lleva la suma horizontal del segmento a sus filas de salida. */
static void g60_caja_repartir(g60_caja *c, g60_priv *v, int64_t r, size_t bytes) {
    const int dy = c->dyt[r];
    const uint32_t sig = c->sig[r];
    g60_caja_llevar(c, v, dy, sig ? dy + 1 : -2, (1u << c->bits) - sig, bytes);
    g60_caja_llevar(c, v, dy + 1, dy, sig, bytes);
    if (v->lo < v->hi) memset(v->h + (size_t)v->lo * 3u, 0, (size_t)(v->hi - v->lo) * 3u * sizeof(uint64_t));
    v->lo = c->dst_w;
    v->hi = 0;
}

static inline int g60_caja_fila_util(const g60_caja *c, int64_t r) {
    if (r >= c->filas_lim) return 0;
    const int dy = c->dyt[r];
    return (dy >= 0 && dy < c->dst_h) || (c->sig[r] && dy + 1 >= 0 && dy + 1 < c->dst_h);
}

static inline void g60_caja_tocar(g60_priv *v, int dx) {
    if (dx < v->lo) v->lo = dx;
    if (dx + 1 > v->hi) v->hi = dx + 1;
}

static inline int g60_caja_celda_util(const g60_caja *c, int dx) { return dx >= 0 && dx < c->dst_w; }

/* Un byte suelto (canal k de la columna col). */
static inline void g60_caja_byte(const g60_caja *c, g60_priv *v, int64_t col, int k, uint64_t x) {
    const g60_columna *q = &c->col[col];
    const int b = q->celda, b2 = b + c->paso;
    if (g60_caja_celda_util(c, b)) {
        v->h[(size_t)b * 3u + (size_t)k] += x * ((1u << c->bits) - q->sig);
        g60_caja_tocar(v, b);
    }
    if (q->sig && g60_caja_celda_util(c, b2)) {
        v->h[(size_t)b2 * 3u + (size_t)k] += x * q->sig;
        g60_caja_tocar(v, b2);
    }
}

/* Píxeles enteros [c0, c1) de la fila, con p el byte de la columna c0 (8 o 16 bits). comps llega como constante para
 * que cada formato tenga su bucle. */
static inline void g60_caja_pixeles(const g60_caja *c, g60_priv *v, const int comps, int64_t c0, int64_t c1,
                                    const uint8_t *p8, const uint16_t *p16, const uint8_t *tabla) {
    int lo = v->lo, hi = v->hi;
    int64_t col = c0;
    while (col < c1) {
        const int b = c->col[col].celda;
        int64_t fin = c->col[col].fin;
        if (fin > c1) fin = c1;
        const size_t off = (size_t)(col - c0) * (size_t)comps, n = (size_t)(fin - col);
        /* Lo que la última columna, si está partida, pasa de esta celda a la siguiente. */
        const uint32_t sig = c->col[fin - 1].sig;
        uint64_t pasa[3] = {0, 0, 0};
        if (sig) {
            const size_t u = (size_t)(fin - 1 - c0) * (size_t)comps;
            for (int k = 0; k < comps; k++)
                pasa[k] = (uint64_t)(p16 ? tabla[p16[u + (size_t)k]] : p8[u + (size_t)k]) * sig;
            const int b2 = b + c->paso;
            if (g60_caja_celda_util(c, b2)) {
                uint64_t *h = v->h + (size_t)b2 * 3u;
                for (int k = 0; k < comps; k++) h[k] += pasa[k];
                if (b2 < lo) lo = b2;
                if (b2 >= hi) hi = b2 + 1;
            }
        }
        if (g60_caja_celda_util(c, b)) {
            uint64_t s[3] = {0, 0, 0};
            if (comps == 3) {
                if (p16) g60_sumar_rgb16(p16 + off, n, s, tabla);
                else g60_sumar_rgb8(p8 + off, n, s);
            } else {
                if (p16) g60_sumar_gris16(p16 + off, n, s, tabla);
                else g60_sumar_gris8(p8 + off, n, s);
            }
            uint64_t *h = v->h + (size_t)b * 3u;
            for (int k = 0; k < comps; k++) h[k] += (s[k] << c->bits) - pasa[k];
            if (b < lo) lo = b;
            if (b >= hi) hi = b + 1;
        }
        col = fin;
    }
    v->lo = lo;
    v->hi = hi;
}

/* Bytes [pos, pos + n) del flujo decodificado (p8 o p16 + tabla). */
static int g60_caja_tramo(g60_caja *c, int hilo, uint64_t pos, const uint8_t *p8, const uint16_t *p16,
                          const uint8_t *tabla, size_t n) {
    g60_priv *v = &c->priv[hilo];
    const size_t rb = c->row_bytes;
    const int comps = c->comps;
    while (n) {
        int64_t r = (int64_t)(pos / rb);
        if (r >= c->img_h || r >= c->filas_lim) return 0; /* sobrante tras la imagen o la parada */
        size_t o = (size_t)(pos % rb);
        size_t m = rb - o < n ? rb - o : n;
        if (g60_caja_fila_util(c, r)) {
            size_t i = 0;
            int64_t col = (int64_t)(o / (size_t)comps);
            /* bytes sueltos del píxel partido al principio */
            for (int k = (int)(o % (size_t)comps); k && k < comps && i < m; k++, i++)
                g60_caja_byte(c, v, col, k, p16 ? tabla[p16[i]] : p8[i]);
            if (o % (size_t)comps) col++;
            size_t enteros = (m - i) / (size_t)comps;
            const int64_t hasta = col + (int64_t)enteros;
            const uint8_t *q8 = p8 ? p8 + i : NULL;
            const uint16_t *q16 = p16 ? p16 + i : NULL;
            if (comps == 3) g60_caja_pixeles(c, v, 3, col, hasta, q8, q16, tabla);
            else g60_caja_pixeles(c, v, 1, col, hasta, q8, q16, tabla);
            i += enteros * (size_t)comps;
            col += (int64_t)enteros;
            /* bytes sueltos del píxel partido al final */
            for (int k = 0; i < m; k++, i++) g60_caja_byte(c, v, col, k, p16 ? tabla[p16[i]] : p8[i]);
            g60_caja_repartir(c, v, r, m);
        }
        pos += m;
        n -= m;
        if (p8) p8 += m;
        else p16 += m;
    }
    return atomic_load(&c->error) ? -1 : 0;
}

static int g60_caja_mapa8(void *ctx, int hilo, uint64_t pos, const uint8_t *p, size_t n) {
    return g60_caja_tramo((g60_caja *)ctx, hilo, pos, p, NULL, NULL, n);
}

static int g60_caja_mapa16(void *ctx, int hilo, uint64_t pos, const uint16_t *s, size_t n, const uint8_t *tabla) {
    return g60_caja_tramo((g60_caja *)ctx, hilo, pos, NULL, s, tabla, n);
}

static void g60_caja_fin_parte(void *ctx, int hilo) {
    g60_caja *c = (g60_caja *)ctx;
    g60_priv *v = &c->priv[hilo];
    g60_caja_volcar(c, &v->f[0]);
    g60_caja_volcar(c, &v->f[1]);
}

/* Prepara contadores. Devuelve 0 o -1 (memoria). Tablas de columnas y filas a cargo del llamador. */
static int g60_caja_iniciar(g60_caja *c) {
    const int w = c->dst_w, h = c->dst_h;
    for (int i = 0; i < 64; i++) pthread_mutex_init(&c->mu[i], NULL);
    pthread_mutex_init(&c->comp_mu, NULL);
    c->listo = 1;
    atomic_store(&c->error, 0);
    c->faltan = (uint64_t *)calloc((size_t)h, sizeof(uint64_t));
    c->alto = (uint64_t *)calloc((size_t)h, sizeof(uint64_t));
    c->acc = (uint64_t **)calloc((size_t)h, sizeof(uint64_t *));
    c->cerrada = (uint8_t *)calloc((size_t)h, 1);
    if (!c->faltan || !c->alto || !c->acc || !c->cerrada) return -1;
    const int64_t lim = c->filas_lim < c->img_h ? c->filas_lim : c->img_h;
    for (int64_t r = 0; r < lim; r++) {
        const int dy = c->dyt[r];
        if (dy >= 0 && dy < h) {
            c->faltan[dy] += c->row_bytes;
            c->alto[dy] += (1u << c->bits) - c->sig[r];
        }
        if (c->sig[r] && dy + 1 >= 0 && dy + 1 < h) {
            c->faltan[dy + 1] += c->row_bytes;
            c->alto[dy + 1] += c->sig[r];
        }
    }
    for (int t = 0; t < c->hilos; t++) {
        g60_priv *v = &c->priv[t];
        v->h = (uint64_t *)calloc((size_t)w * 3u, sizeof(uint64_t));
        v->lo = w;
        v->hi = 0;
        for (int k = 0; k < 2; k++) {
            v->f[k].dy = -1;
            v->f[k].lo = w;
            v->f[k].hi = 0;
            v->f[k].s = (uint64_t *)calloc((size_t)w * 3u, sizeof(uint64_t));
            if (!v->f[k].s) return -1;
        }
        if (!v->h) return -1;
    }
    return 0;
}

/* Tras g60_flujo: vuelca lo que quede y, si el flujo acabó antes de tiempo, compone las filas
 * incompletas con lo recibido, `filas` filas enteras de la imagen (como K0 compone las filas de
 * salida con datos). Devuelve las filas que quedaron incompletas. */
static int g60_caja_terminar(g60_caja *c, int componer_incompletas, int64_t filas) {
    for (int t = 0; t < c->hilos; t++)
        if (c->priv[t].h) g60_caja_fin_parte(c, t);
    /* Las filas que no llegaron no pesan. */
    const int64_t lim = c->filas_lim < c->img_h ? c->filas_lim : c->img_h;
    for (int64_t r = filas; componer_incompletas && r < lim; r++) {
        const int dy = c->dyt[r];
        if (dy >= 0 && dy < c->dst_h) c->alto[dy] -= (1u << c->bits) - c->sig[r];
        if (c->sig[r] && dy + 1 >= 0 && dy + 1 < c->dst_h) c->alto[dy + 1] -= c->sig[r];
    }
    int incompletas = 0;
    for (int dy = 0; dy < c->dst_h; dy++) {
        uint64_t *a = c->acc[dy];
        if (!a) continue;
        incompletas++;
        c->acc[dy] = NULL;
        if (componer_incompletas && c->alto[dy]) g60_caja_cerrar(c, dy, a);
        free(a);
    }
    return incompletas;
}

static void g60_caja_liberar(g60_caja *c) {
    if (c->acc)
        for (int dy = 0; dy < c->dst_h; dy++) free(c->acc[dy]);
    for (int t = 0; t < G60_MAX_HILOS; t++) {
        free(c->priv[t].h);
        free(c->priv[t].f[0].s);
        free(c->priv[t].f[1].s);
    }
    free(c->faltan);
    free(c->alto);
    free(c->acc);
    free(c->cerrada);
    if (c->listo) {
        for (int i = 0; i < 64; i++) pthread_mutex_destroy(&c->mu[i]);
        pthread_mutex_destroy(&c->comp_mu);
    }
}

#endif /* BP_G60_CAJA_INC */
