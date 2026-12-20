/* SPDX-License-Identifier: AGPL-3.0-only */
/* G60/G61/G62 (Kripta Studios, 2026-12-18): suma por cajas sobre las piezas de la tubería G60.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie), AGPL-3.0-only. Solo con KRIPTA_G60.
 *
 * Idea (sumas privadas por hilo de la fila de salida en curso, volcado con contador de bytes
 * pendientes por fila, bytes sueltos de un píxel partido entre piezas tratados uno a uno)
 * reimplementada a partir de Quijote 2 v2.0.0, src/imagen.c (MIT, (c) 2026 Damián Verde,
 * github.com/DVerdeV/quijote@76eb41b). Sin código copiado: aquí las fronteras de caja, la
 * correspondencia fila -> fila de salida y el redondeo los decide el llamador (los de Kret
 * para G60/G61; área exacta de calidad/gigapixel/area.py para G62).
 *
 * Modo KRET (G60, G61). Cada columna pertenece a lo sumo a una caja (box_of) y cada fila a lo
 * sumo a una fila de salida (dyt). Se suman enteros sin signo de 64 bits: el resultado no
 * depende del orden ni del reparto en piezas. Al cerrar una fila de salida el número de
 * muestras de la celda es filas(dy) * ancho(caja), lo mismo que cuenta bp_accum_span_rgb.
 * Modo AREA (G62). Columna c: caja box_of[c] con peso wa[c] (ow = entera) y, si wa < ow, la
 * caja siguiente con peso ow - wa. Fila r: dyt[r] con peso wy[r] y, si wy < oh, dyt[r] + 1
 * con oh - wy. Valor final (2S + T) / (2T), T = w * h, el de area.redondear.
 *
 * Cada hilo tiene dos ranuras privadas de fila de salida (en KRET basta una; en AREA una fila
 * fuente puede tocar dos). Se vuelcan al cambiar de fila, al acabar cada parte de la tubería y
 * al final. Al volcar se resta del contador de bytes pendientes de la fila; a cero, la fila
 * está completa y se compone (una sola vez) con el callback componer. */
#ifndef BP_G60_CAJA_INC
#define BP_G60_CAJA_INC

enum { G60_CAJA_KRET = 0, G60_CAJA_AREA = 1 };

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

typedef struct g60_caja {
    int modo, comps, hilos;
    size_t row_bytes;
    int64_t img_w, img_h;
    int dst_w, dst_h;
    const int32_t *box_of;   /* por columna: celda (puede estar fuera de [0, dst_w)) o -1 */
    const int32_t *run_end;  /* por columna: fin del tramo de columnas enteras de la misma celda */
    const uint32_t *wa;      /* AREA: peso de la columna en su celda primaria (ow = entera) */
    const int32_t *dyt;      /* por fila: fila de salida (puede estar fuera de [0, dst_h)) */
    const uint32_t *wy;      /* AREA */
    uint32_t ow, oh;         /* AREA: pesos completos de columna y de fila */
    const uint32_t *ancho;   /* KRET: muestras por fila en cada celda */
    const uint8_t *valida;   /* AREA: celdas con cobertura */
    int64_t filas_lim;       /* filas >= filas_lim no cuentan (parada anticipada) */
    uint64_t *faltan;        /* por fila de salida */
    uint32_t *nfilas;        /* KRET: filas fuente por fila de salida */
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

/* Suma n píxeles RGB de 8 bits (n >= 0). */
static inline void g60_sumar_rgb8(const uint8_t *p, size_t n, uint64_t *s) {
    size_t i = 0;
#if G60_NEON
    while (n - i >= 16) {
        uint32x4_t a0 = vdupq_n_u32(0), a1 = vdupq_n_u32(0), a2 = vdupq_n_u32(0);
        size_t tope = n - i;
        if (tope > ((size_t)1 << 20)) tope = (size_t)1 << 20; /* carriles de 32 bits: sin desborde */
        tope = i + (tope & ~(size_t)15);
        while (i < tope) {
            size_t fin = tope - i > 16u * 128u ? i + 16u * 128u : tope; /* <= 128 pasos en 16 bits */
            uint16x8_t r = vdupq_n_u16(0), g = vdupq_n_u16(0), b = vdupq_n_u16(0);
            for (; i < fin; i += 16) {
                uint8x16x3_t v = vld3q_u8(p + 3 * i);
                r = vpadalq_u8(r, v.val[0]);
                g = vpadalq_u8(g, v.val[1]);
                b = vpadalq_u8(b, v.val[2]);
            }
            a0 = vpadalq_u16(a0, r);
            a1 = vpadalq_u16(a1, g);
            a2 = vpadalq_u16(a2, b);
        }
        s[0] += vaddlvq_u32(a0);
        s[1] += vaddlvq_u32(a1);
        s[2] += vaddlvq_u32(a2);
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
#endif
    uint64_t r = 0;
    for (; i < n; i++) r += p[i];
    s[0] += r;
}

/* G61: los mismos núcleos sobre símbolos de 16 bits sin resolver (tabla[s] = byte real;
 * s < 256 es el propio byte). Los grupos sin marcadores se suman directamente. */
static inline void g60_sumar_rgb16(const uint16_t *p, size_t n, uint64_t *s, const uint8_t *tabla) {
    size_t i = 0;
#if G60_NEON
    while (n - i >= 8) {
        uint32x4_t a0 = vdupq_n_u32(0), a1 = vdupq_n_u32(0), a2 = vdupq_n_u32(0);
        size_t tope = n - i;
        if (tope > ((size_t)1 << 20)) tope = (size_t)1 << 20;
        tope = i + (tope & ~(size_t)7);
        uint64_t r = 0, g = 0, b = 0;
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
        s[0] += vaddlvq_u32(a0) + r;
        s[1] += vaddlvq_u32(a1) + g;
        s[2] += vaddlvq_u32(a2) + b;
    }
#endif
    uint64_t r = 0, g = 0, b = 0;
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
    if (c->modo == G60_CAJA_KRET) {
        const uint64_t nf = c->nfilas[dy];
        for (int dx = 0; dx < w; dx++) {
            uint64_t *e = celdas + (size_t)dx * 4u;
            if (c->comps == 1) e[1] = e[2] = e[0];
            e[3] = nf * (uint64_t)c->ancho[dx];
        }
    } else {
        const uint64_t t = (uint64_t)c->img_w * (uint64_t)c->img_h;
        for (int dx = 0; dx < w; dx++) {
            uint64_t *e = celdas + (size_t)dx * 4u;
            if (!c->valida[dx]) {
                e[3] = 0;
                continue;
            }
            for (int k = 0; k < 3; k++) e[k] = (2u * e[k] + t) / (2u * t);
            if (c->comps == 1) e[1] = e[2] = e[0];
            e[3] = 1;
        }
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

/* Lleva la suma horizontal del segmento a sus filas de salida. */
static void g60_caja_repartir(g60_caja *c, g60_priv *v, int64_t r, size_t bytes) {
    const int dy0 = c->dyt[r];
    const int dos = c->modo == G60_CAJA_AREA && c->wy[r] < c->oh;
    for (int t = 0; t < 1 + dos; t++) {
        const int dy = dy0 + t;
        if (dy < 0 || dy >= c->dst_h) continue;
        const uint64_t peso = c->modo == G60_CAJA_AREA ? (t ? c->oh - c->wy[r] : c->wy[r]) : 1u;
        g60_ranura_fila *f = g60_caja_ranura(c, v, dy, dos ? dy0 + 1 - t : -2);
        if (v->lo < f->lo) f->lo = v->lo;
        if (v->hi > f->hi) f->hi = v->hi;
        uint64_t *d = f->s, *h = v->h;
        if (peso == 1u) {
            for (size_t k = (size_t)v->lo * 3u; k < (size_t)v->hi * 3u; k++) d[k] += h[k];
        } else {
            for (size_t k = (size_t)v->lo * 3u; k < (size_t)v->hi * 3u; k++) d[k] += h[k] * peso;
        }
        f->bytes += bytes;
    }
    if (v->lo < v->hi) memset(v->h + (size_t)v->lo * 3u, 0, (size_t)(v->hi - v->lo) * 3u * sizeof(uint64_t));
    v->lo = c->dst_w;
    v->hi = 0;
}

static inline int g60_caja_fila_util(const g60_caja *c, int64_t r) {
    if (r >= c->filas_lim) return 0;
    const int dy = c->dyt[r];
    if (dy >= 0 && dy < c->dst_h) return 1;
    return c->modo == G60_CAJA_AREA && c->wy[r] < c->oh && dy + 1 >= 0 && dy + 1 < c->dst_h;
}

static inline void g60_caja_tocar(g60_priv *v, int dx) {
    if (dx < v->lo) v->lo = dx;
    if (dx + 1 > v->hi) v->hi = dx + 1;
}

/* Un byte suelto (canal k de la columna col). */
static inline void g60_caja_byte(const g60_caja *c, g60_priv *v, int64_t col, int k, uint64_t x) {
    const int b = c->box_of[col];
    if (c->modo == G60_CAJA_KRET) {
        if (b < 0) return;
        v->h[(size_t)b * 3u + (size_t)k] += x;
        g60_caja_tocar(v, b);
        return;
    }
    const uint32_t wa = c->wa[col];
    if (b >= 0 && b < c->dst_w) {
        v->h[(size_t)b * 3u + (size_t)k] += x * wa;
        g60_caja_tocar(v, b);
    }
    if (wa < c->ow && b + 1 >= 0 && b + 1 < c->dst_w) {
        v->h[(size_t)(b + 1) * 3u + (size_t)k] += x * (c->ow - wa);
        g60_caja_tocar(v, b + 1);
    }
}

/* Píxeles enteros [c0, c1) de la fila, con p el byte de la columna c0 (8 o 16 bits). */
static void g60_caja_pixeles(const g60_caja *c, g60_priv *v, int64_t c0, int64_t c1, const uint8_t *p8,
                             const uint16_t *p16, const uint8_t *tabla) {
    const int comps = c->comps;
    int64_t col = c0;
    while (col < c1) {
        const int b = c->box_of[col];
        int64_t fin = c->run_end[col];
        if (fin > c1) fin = c1;
        if (fin <= col) fin = col + 1;
        const size_t off = (size_t)(col - c0) * (size_t)comps;
        if (c->modo == G60_CAJA_AREA && c->wa[col] < c->ow) {
            /* columna partida entre dos celdas */
            for (int k = 0; k < comps; k++) {
                uint64_t x = p16 ? tabla[p16[off + (size_t)k]] : p8[off + (size_t)k];
                g60_caja_byte(c, v, col, k, x);
            }
            col++;
            continue;
        }
        if (b >= 0 && b < c->dst_w) {
            uint64_t s[3] = {0, 0, 0};
            const size_t n = (size_t)(fin - col);
            if (comps == 3) {
                if (p16) g60_sumar_rgb16(p16 + off, n, s, tabla);
                else g60_sumar_rgb8(p8 + off, n, s);
            } else {
                if (p16) g60_sumar_gris16(p16 + off, n, s, tabla);
                else g60_sumar_gris8(p8 + off, n, s);
            }
            uint64_t *h = v->h + (size_t)b * 3u;
            if (c->modo == G60_CAJA_AREA) {
                for (int k = 0; k < comps; k++) h[k] += s[k] * c->ow;
            } else {
                for (int k = 0; k < comps; k++) h[k] += s[k];
            }
            g60_caja_tocar(v, b);
        }
        col = fin;
    }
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
            if (enteros)
                g60_caja_pixeles(c, v, col, col + (int64_t)enteros, p8 ? p8 + i : NULL, p16 ? p16 + i : NULL, tabla);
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
    c->nfilas = (uint32_t *)calloc((size_t)h, sizeof(uint32_t));
    c->acc = (uint64_t **)calloc((size_t)h, sizeof(uint64_t *));
    c->cerrada = (uint8_t *)calloc((size_t)h, 1);
    if (!c->faltan || !c->nfilas || !c->acc || !c->cerrada) return -1;
    const int64_t lim = c->filas_lim < c->img_h ? c->filas_lim : c->img_h;
    for (int64_t r = 0; r < lim; r++) {
        const int dy = c->dyt[r];
        if (dy >= 0 && dy < h) {
            c->faltan[dy] += c->row_bytes;
            c->nfilas[dy]++;
        }
        if (c->modo == G60_CAJA_AREA && c->wy[r] < c->oh && dy + 1 >= 0 && dy + 1 < h) c->faltan[dy + 1] += c->row_bytes;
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
 * incompletas con lo recibido (como K0 compone las filas de salida con datos). Devuelve las
 * filas que quedaron incompletas. */
static int g60_caja_terminar(g60_caja *c, int componer_incompletas) {
    for (int t = 0; t < c->hilos; t++)
        if (c->priv[t].h) g60_caja_fin_parte(c, t);
    int incompletas = 0;
    for (int dy = 0; dy < c->dst_h; dy++) {
        uint64_t *a = c->acc[dy];
        if (!a) continue;
        incompletas++;
        c->acc[dy] = NULL;
        if (componer_incompletas && c->modo == G60_CAJA_KRET) {
            const uint64_t falta_filas = (c->faltan[dy] + c->row_bytes - 1) / c->row_bytes;
            c->nfilas[dy] = c->nfilas[dy] > falta_filas ? c->nfilas[dy] - (uint32_t)falta_filas : 0;
            if (c->nfilas[dy]) g60_caja_cerrar(c, dy, a);
        }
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
    free(c->nfilas);
    free(c->acc);
    free(c->cerrada);
    if (c->listo) {
        for (int i = 0; i < 64; i++) pthread_mutex_destroy(&c->mu[i]);
        pthread_mutex_destroy(&c->comp_mu);
    }
}

/* ---------------------------------------------------------------- geometría */

/* KRET: tablas de columnas a partir de los tramos [span_s, span_e) de cada celda. 0 si dos
 * tramos se solapan (ampliación horizontal): el llamador usa la ruta original. */
static int g60_caja_columnas_kret(int64_t img_w, int dst_w, const int *span_s, const int *span_e, int32_t *box_of,
                                  int32_t *run_end, uint32_t *ancho) {
    for (int64_t col = 0; col < img_w; col++) box_of[col] = -1;
    for (int dx = 0; dx < dst_w; dx++) {
        int s = span_s[dx], e = span_e[dx];
        ancho[dx] = 0;
        if (s < 0 || e > img_w) return 0;
        if (s >= e) continue;
        ancho[dx] = (uint32_t)(e - s);
        for (int col = s; col < e; col++) {
            if (box_of[col] != -1) return 0;
            box_of[col] = dx;
        }
    }
    for (int64_t col = img_w - 1; col >= 0; col--)
        run_end[col] = (col + 1 < img_w && box_of[col + 1] == box_of[col]) ? run_end[col + 1] : (int32_t)(col + 1);
    return 1;
}

/* AREA en un eje: n fuente, m salida (1 <= m <= n), celda de la imagen 0 en el destino = base.
 * Elemento j (cubre [j*m, (j+1)*m) en unidades de 1/m; la celda i cubre [i*n, (i+1)*n)):
 * celda base + floor(j*m/n) con peso min((j+1)m, (i+1)n) - j*m (m si es entero) y, si el peso
 * es menor que m, la celda siguiente con el resto. */
static void g60_caja_eje_area(int64_t n, int64_t m, int base, int32_t *celda, uint32_t *peso) {
    for (int64_t j = 0; j < n; j++) {
        int64_t i = (j * m) / n;
        int64_t fin = (i + 1) * n;
        int64_t hasta = (j + 1) * m;
        celda[j] = (int32_t)(base + i);
        peso[j] = hasta <= fin ? (uint32_t)m : (uint32_t)(fin - j * m);
    }
}

/* AREA: tramos de columnas enteras de la misma celda (las partidas forman tramo de una). */
static void g60_caja_tramos_area(int64_t img_w, uint32_t ow, const int32_t *box_of, const uint32_t *wa,
                                 int32_t *run_end) {
    for (int64_t col = img_w - 1; col >= 0; col--)
        run_end[col] = (wa[col] == ow && col + 1 < img_w && wa[col + 1] == ow && box_of[col + 1] == box_of[col])
                           ? run_end[col + 1]
                           : (int32_t)(col + 1);
}

#endif /* BP_G60_CAJA_INC */
