/* SPDX-License-Identifier: AGPL-3.0-only */
/* P6 (Kripta Studios, 2026-12-18). Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). Lo incluye src/contenido/bp_render.c, solo con KRIPTA_P6.
 *
 * Bucles por píxel de formularios y máscaras suaves, repartidos entre hilos. Cada núcleo es el cuerpo
 * del bucle de K0 sin cambiar ni una operación, en una función noinline sobre [i0, i1): todos los
 * trozos (y la llamada en serie cuando no compensa repartir) ejecutan el mismo código máquina, sea
 * cual sea el corte, y no hay reducciones entre píxeles.
 * Dos grupos:
 *  - KRIPTA_P6: núcleos con una sola operación redondeada por valor de salida (clip, premul). Ni
 *    -ffast-math (reasociación) ni la contracción FMA pueden darles otro resultado: son iguales a K0
 *    por construcción.
 *  - KRIPTA_P6_FM (exige P6): sitios cuyos núcleos tienen dos o más operaciones (a*(b*c), sumas de tres
 *    productos, x*255+0.5): con -ffast-math el compilador puede reasociar o contraer distinto en la
 *    copia noinline que en el bucle de K0 en línea. Su igualdad no se demuestra leyendo: un cambio aquí
 *    se comprueba comparando el RGB byte a byte. */

/* Con P6_FM, las pasadas por píxel de las máscaras y de la caché de formularios van por los núcleos bp_p6_k_*. La
 * luminosidad de una máscara alineada con la página, solo en x86-64: allí las sumas de tres productos van fundidas a
 * mano (BP_LUMF) y salen iguales en el núcleo y en el bucle; en arm64 se queda el bucle. */
#if defined(__x86_64__)
#define BP_P6_LUM_SUP 1
#else
#define BP_P6_LUM_SUP 0
#endif

#if (defined(__GNUC__) || defined(__clang__)) && !defined(BP_X86_ELEGIR) /* BP_X86_VERSION copia el cuerpo */
#define BP_P6_NOINLINE __attribute__((noinline))
#else
#define BP_P6_NOINLINE
#endif

#define BP_P6_MIN_PX 131072u   /* por debajo, en serie (misma función) */
#define BP_P6_TROZO_PX 16384u
#if (BP_P6_TROZO_PX % 64u) != 0
#error "BP_P6_TROZO_PX debe ser múltiplo de 64"
#endif

typedef struct bp_p6_arg {
    float *f;              /* salida float (lum, combined, frgba...) */
    const float *fa;       /* entrada float */
    const uint8_t *ua;     /* entrada u8 (clip_mask, caché u8, mrgba8) */
    uint8_t *uo;           /* salida u8 */
    const float *lut;      /* LUT de /TR (256) */
} bp_p6_arg;

typedef void (*bp_p6_nucleo)(const bp_p6_arg *a, size_t i0, size_t i1);

/* bp_form_lum_caja: smask_lum × clip */
static BP_P6_NOINLINE void bp_p6_k_comb_smask(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *combined_lum = p->f;
    const float *smask_lum = p->fa;
    const uint8_t *clip_mask = p->ua;
    for (size_t i = i0; i < i1; i++) {
        combined_lum[i] = smask_lum[i] * ((float)clip_mask[i] * (1.0f / 255.0f));
    }
}


/* El recorte solo: bp_form_lum_caja y bp_render_smask_lum_g, sin máscara suave */
static BP_P6_NOINLINE void bp_p6_k_clip(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *combined_lum = p->f;
    const uint8_t *clip_mask = p->ua;
    for (size_t i = i0; i < i1; i++) {
        combined_lum[i] = (float)clip_mask[i] * (1.0f / 255.0f);
    }
}

/* Caché u8 premultiplicada del formulario */
static BP_P6_NOINLINE void bp_p6_k_u8(const bp_p6_arg *p, size_t i0, size_t i1) {
    const float *frgba = p->fa;
    uint8_t *u8 = p->uo;
    i0 += bp_conv_premul_bloques(frgba + i0 * 4u, u8 + i0 * 4u, i1 - i0);
    for (size_t i = i0; i < i1; i++) {
        float a = bp_clampf(frgba[i * 4u + 3u], 0.0f, 1.0f);
        float pr = bp_clampf(frgba[i * 4u + 0u] * a, 0.0f, 1.0f);
        float pg = bp_clampf(frgba[i * 4u + 1u] * a, 0.0f, 1.0f);
        float pb = bp_clampf(frgba[i * 4u + 2u] * a, 0.0f, 1.0f);
        u8[i * 4u + 0u] = (uint8_t)(pr * 255.0f + 0.5f);
        u8[i * 4u + 1u] = (uint8_t)(pg * 255.0f + 0.5f);
        u8[i * 4u + 2u] = (uint8_t)(pb * 255.0f + 0.5f);
        u8[i * 4u + 3u] = (uint8_t)(a  * 255.0f + 0.5f);
    }
}
BP_X86_VERSION(void, bp_p6_k_u8, (const bp_p6_arg *p, size_t i0, size_t i1), (p, i0, i1))


/* Premultiplicación en sitio (formulario sin caché, no identidad) */
static BP_P6_NOINLINE void bp_p6_k_premul(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *frgba = p->f;
    for (size_t i = i0; i < i1; i++) {
        float a = frgba[i * 4u + 3u];
        frgba[i * 4u + 0u] *= a;
        frgba[i * 4u + 1u] *= a;
        frgba[i * 4u + 2u] *= a;
    }
}

/* bp_render_smask_lum, desde la caché u8: /Alpha (sitio mixto con /Luminosity) */
static BP_P6_NOINLINE void bp_p6_k_cache_alpha(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *lum = p->f;
    const uint8_t *cached = p->ua;
    const float inv255 = 1.0f / 255.0f;
    for (size_t i = i0; i < i1; i++) {
        lum[i] = (float)cached[i * 4u + 3u] * inv255;
    }
}

/* bp_render_smask_lum, desde la caché u8: /Luminosity */
static BP_P6_NOINLINE void bp_p6_k_cache_lum(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *lum = p->f;
    const uint8_t *cached = p->ua;
    const float inv255 = 1.0f / 255.0f;
    for (size_t i = i0; i < i1; i++) {
        float l = BP_LUMF((float)cached[i * 4u + 0u], (float)cached[i * 4u + 1u], (float)cached[i * 4u + 2u]) * inv255;
        lum[i] = bp_clampf(l, 0.0f, 1.0f);
    }
}
BP_X86_VERSION(void, bp_p6_k_cache_lum, (const bp_p6_arg *p, size_t i0, size_t i1), (p, i0, i1))

/* bp_render_smask_lum, desde la superficie float: /Alpha (dos sitios, misma expresión) */
static BP_P6_NOINLINE void bp_p6_k_f_alpha(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *lum = p->f;
    const float *mrgba = p->fa;
    for (size_t i = i0; i < i1; i++) lum[i] = bp_clampf(mrgba[i * 4u + 3u], 0.0f, 1.0f);
}

/* bp_render_smask_lum, desde la superficie float: /Luminosity sin /BC (dos sitios) */
static BP_P6_NOINLINE void bp_p6_k_f_lum(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *lum = p->f;
    const float *mrgba = p->fa;
    for (size_t i = i0; i < i1; i++) {
        float a = mrgba[i * 4u + 3u];
        float l = BP_LUMF(mrgba[i * 4u + 0u], mrgba[i * 4u + 1u], mrgba[i * 4u + 2u]) * a;
        lum[i] = bp_clampf(l, 0.0f, 1.0f);
    }
}
BP_X86_VERSION(void, bp_p6_k_f_lum, (const bp_p6_arg *p, size_t i0, size_t i1), (p, i0, i1))

/* /Luminosity sin /BC de una máscara alineada con la página: elemento a elemento y en el orden del código, sin
 * vectorizar ni reasociar. bp_p6_k_f_lum, como el bucle por bandas, sí puede reasociar la suma, y no siempre
 * redondea igual. En clang lo fijan los pragmas; en gcc, el atributo optimize, que en x86-64 no hace falta porque
 * BP_LUMF ya fija el orden. */
#if defined(__clang__) || defined(__x86_64__)
#define BP_P6_ORDEN_FUENTE
#elif defined(__GNUC__)
#define BP_P6_ORDEN_FUENTE __attribute__((optimize("no-tree-vectorize", "no-associative-math")))
#else
#define BP_P6_ORDEN_FUENTE
#endif
static BP_P6_NOINLINE BP_P6_ORDEN_FUENTE void bp_p6_k_f_lum_sup(const bp_p6_arg *p, size_t i0, size_t i1) {
#if defined(__clang__)
#pragma clang fp reassociate(off)
#endif
    float *lum = p->f;
    const float *mrgba = p->fa;
#if defined(__clang__)
#pragma clang loop vectorize(disable) interleave(disable)
#endif
    for (size_t i = i0; i < i1; i++) {
        float a = mrgba[i * 4u + 3u];
        float l = BP_LUMF(mrgba[i * 4u + 0u], mrgba[i * 4u + 1u], mrgba[i * 4u + 2u]) * a;
        lum[i] = bp_clampf(l, 0.0f, 1.0f);
    }
}
BP_X86_VERSION(void, bp_p6_k_f_lum_sup, (const bp_p6_arg *p, size_t i0, size_t i1), (p, i0, i1))

/* bp_render_smask_lum por bandas: /Luminosity con /BC */
static BP_P6_NOINLINE void bp_p6_k_f_lum_bc(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *ldst = p->f;
    const float *mrgba = p->fa;
    for (size_t i = i0; i < i1; i++) {
        float l = BP_LUMF(mrgba[i * 4u + 0u], mrgba[i * 4u + 1u], mrgba[i * 4u + 2u]);
        ldst[i] = bp_clampf(l, 0.0f, 1.0f);
    }
}
BP_X86_VERSION(void, bp_p6_k_f_lum_bc, (const bp_p6_arg *p, size_t i0, size_t i1), (p, i0, i1))

/* /TR: LUT de 256 */
static BP_P6_NOINLINE void bp_p6_k_lut(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *lum = p->f;
    const float *lut = p->lut;
    for (size_t i = i0; i < i1; i++) {
        int idx = (int)(bp_clampf(lum[i], 0.0f, 1.0f) * 255.0f + 0.5f);
        if (idx < 0) idx = 0;
        if (idx > 255) idx = 255;
        lum[i] = lut[idx];
    }
}

/* lum ×= clip */
static BP_P6_NOINLINE void bp_p6_k_mul_clip(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *lum = p->f;
    const uint8_t *clip_mask = p->ua;
    for (size_t i = i0; i < i1; i++) {
        lum[i] *= (float)clip_mask[i] * (1.0f / 255.0f);
    }
}


typedef struct bp_p6_reparto {
    bp_p6_nucleo k;
    const bp_p6_arg *a;
    size_t n, trozo;
} bp_p6_reparto;

static void bp_p6_trozo(void *ctx, int t) {
    const bp_p6_reparto *r = (const bp_p6_reparto *)ctx;
    size_t i0 = (size_t)t * r->trozo;
    size_t i1 = i0 + r->trozo;
    if (i1 > r->n) i1 = r->n;
    r->k(r->a, i0, i1);
}

/* k sobre [0, n): en serie por debajo de BP_P6_MIN_PX o con un hilo; si no, por trozos de
 * BP_P6_TROZO_PX en el reparto de kripta_hilos_trozos.inc (grupo persistente). */
static void bp_p6_mapa(bp_p6_nucleo k, const bp_p6_arg *a, size_t n, int num_threads) {
    if (n == 0) return;
    if (num_threads < 2 || n < BP_P6_MIN_PX) {
        k(a, 0, n);
        return;
    }
    /* Trozos múltiplos de 64 píxeles desde 0: cada píxel cae en la misma posición relativa al
     * cuerpo vectorial y a la cola del bucle que en la llamada en serie. */
    bp_p6_reparto r = {k, a, n, BP_P6_TROZO_PX};
    size_t m = (n + BP_P6_TROZO_PX - 1u) / BP_P6_TROZO_PX;
    int nt = num_threads > 16 ? 16 : num_threads;
    bp_p_repartir(bp_p6_trozo, &r, (int)m, nt);
}

typedef struct bp_p6_caja {
    bp_p6_nucleo k;
    const bp_p6_arg *a;
    size_t n;
    int w, filas;
    const int *caja;
} bp_p6_caja;

static void bp_p6_caja_trozo(void *ctx, int t) {
    const bp_p6_caja *c = (const bp_p6_caja *)ctx;
    int y0 = c->caja[1] + t * c->filas;
    int y1 = y0 + c->filas < c->caja[3] ? y0 + c->filas : c->caja[3];
    for (int y = y0; y < y1; y++) {
        size_t i0, i1;
        bp_caja_tramo(c->n, c->w, c->caja, y, &i0, &i1);
        if (i0 < i1) c->k(c->a, i0, i1);
    }
}

/* k sobre los tramos de la caja [x0, y0, x1, y1) de un vector de n píxeles de ancho w (bp_caja_tramo): da en esos
 * píxeles lo mismo que bp_p6_mapa(k, a, n, ...). Mismo umbral que bp_p6_mapa y trozos de filas enteras de la caja. */
static void bp_p6_mapa_caja(bp_p6_nucleo k, const bp_p6_arg *a, size_t n, int w, const int caja[4],
                            int num_threads) {
    if (caja[0] >= caja[2] || caja[1] >= caja[3]) return;
    size_t bw = (size_t)(caja[2] - caja[0]);
    size_t filas = BP_P6_TROZO_PX / bw;
    if (filas < 1u) filas = 1u;
    bp_p6_caja c = {k, a, n, w, (int)filas, caja};
    if (num_threads < 2 || bw * (size_t)(caja[3] - caja[1]) < BP_P6_MIN_PX) {
        c.filas = caja[3] - caja[1];
        bp_p6_caja_trozo(&c, 0);
        return;
    }
    int m = (int)(((size_t)(caja[3] - caja[1]) + filas - 1u) / filas);
    int nt = num_threads > 16 ? 16 : num_threads;
    bp_p_repartir(bp_p6_caja_trozo, &c, m, nt);
}

/* Un color en cada píxel RGBA float */
static BP_P6_NOINLINE void bp_p6_k_color(const bp_p6_arg *p, size_t i0, size_t i1) {
    const float *v = p->lut;
    if (v[0] == 0.0f && v[1] == 0.0f && v[2] == 0.0f && v[3] == 0.0f) {
        memset(p->f + i0 * 4u, 0, (i1 - i0) * 4u * sizeof(float));
        return;
    }
    for (size_t i = i0; i < i1; i++) memcpy(p->f + i * 4u, v, 4u * sizeof(float));
}

/* Pone v en los píxeles RGBA float de los tramos de la caja (bp_caja_tramo) de un vector de n píxeles de ancho w. Suele
 * ser lo primero que se escribe en una superficie recién pedida, y a mucho aumento es de lo que más cuesta de una imagen con
 * máscara: va repartido. */
static void bp_caja_poner(float *rgba, size_t n, int w, const int caja[4], const float v[4], int num_threads) {
    const bp_p6_arg pa = {rgba, NULL, NULL, NULL, v};
    if (caja[0] < caja[2]) bp_filas_partir(rgba, w, caja[1], caja[3], 4u * sizeof(float));
    bp_p6_mapa_caja(bp_p6_k_color, &pa, n, w, caja, num_threads);
}
