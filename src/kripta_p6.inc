/* SPDX-License-Identifier: AGPL-3.0-only */
/* P6 (Kripta Studios, 2026-12-18). Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). Lo incluye src/bp_render.c, solo con KRIPTA_P6.
 *
 * Bucles por píxel que K0 hace en serie en formularios, máscaras suaves y fondo de página. Cada
 * núcleo es el cuerpo del bucle de K0 copiado sin cambiar ni una operación, en una función
 * noinline sobre [i0, i1): todos los trozos (y la llamada en serie cuando no compensa repartir)
 * ejecutan el mismo código máquina, sea cual sea el corte. No hay pragmas de coma flotante: el
 * núcleo se compila en la misma unidad y con las mismas opciones que el bucle de K0 (con
 * -ffast-math, -ffp-contract=fast en los dos), y no hay reducciones entre píxeles, así que la
 * única libertad del compilador (contraer a*b+c en FMA) se aplica a la misma expresión.
 * Dos grupos:
 *  - KRIPTA_P6: núcleos con una sola operación redondeada por valor de salida (copia, un producto,
 *    un clamp): clip, premul, fondo. Ni -ffast-math (reasociación) ni la contracción FMA pueden
 *    darles otro resultado, así que son iguales a K0 por construcción.
 *  - KRIPTA_P6_FM (exige P6): núcleos con dos o más operaciones (a*(b*c), sumas de tres
 *    productos, x*255+0.5): con -ffast-math el compilador puede reasociar o contraer distinto en
 *    la copia noinline que en el bucle de K0 en línea (gcc lo hace con el núcleo 0
 *    y -march=native). Su igualdad no se demuestra leyendo: la decide la puerta RGB del Mac.
 * La puerta RGB de Arena comprueba el resultado frente a K0. */
#ifndef KRIPTA_P6_INC
#define KRIPTA_P6_INC

#if defined(KRIPTA_P6_FM) && !defined(KRIPTA_P6)
#error "KRIPTA_P6_FM exige KRIPTA_P6"
#endif

/* Sitios de P6_FM (Kripta Studios, 2026-12-18). El bit k de
 * BP_P6_FM_MASCARA decide si el sitio k usa su núcleo; con el bit a 0 ese sitio ejecuta el bucle
 * de K0 en su sitio, como sin P6_FM. 0 comb (smask × clip), 1 caché u8, 2 caché /Alpha,
 * 3 caché /Luminosity, 4 superficie /Alpha, 5 superficie /Luminosity, 6 bandas /Alpha,
 * 7 bandas /Luminosity con /BC, 8 bandas /Luminosity, 9 LUT de /TR, 10 lum × clip.
 * El perfil la fija a 0x7DF: todos los sitios salvo el 5. */
#if defined(KRIPTA_P6_FM)
#if defined(__x86_64__)
/* Las sumas de tres productos van fundidas a mano (BP_LUMF): salen iguales en el núcleo y en el bucle de K0. */
#define BP_P6_FM(k) 1u
#else
#define BP_P6_FM(k) ((((unsigned)(BP_P6_FM_MASCARA)) >> (k)) & 1u)
#endif
#endif

#if (defined(__GNUC__) || defined(__clang__)) && !defined(BP_X86_ELEGIR) /* BP_X86_VERSION copia el cuerpo */
#define BP_P6_NOINLINE __attribute__((noinline))
#else
#define BP_P6_NOINLINE
#endif

#ifndef BP_P6_MIN_PX
#define BP_P6_MIN_PX 131072u   /* por debajo, en serie (misma función) */
#endif
#ifndef BP_P6_TROZO_PX
#define BP_P6_TROZO_PX 16384u
#endif
#if (BP_P6_TROZO_PX % 64u) != 0
#error "BP_P6_TROZO_PX debe ser múltiplo de 64"
#endif

typedef struct bp_p6_arg {
    float *f;              /* salida float (lum, combined, frgba...) */
    const float *fa;       /* entrada float */
    const uint8_t *ua;     /* entrada u8 (clip_mask, caché u8, mrgba8) */
    uint8_t *uo;           /* salida u8 */
    const float *lut;      /* LUT de /TR (256) */
    float bg[4];           /* fondo de página */
} bp_p6_arg;

typedef void (*bp_p6_nucleo)(const bp_p6_arg *a, size_t i0, size_t i1);

/* bp_render_form_xobject_ex: combined_lum = smask_lum × clip */
static BP_P6_NOINLINE void bp_p6_k_comb_smask(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *combined_lum = p->f;
    const float *smask_lum = p->fa;
    const uint8_t *clip_mask = p->ua;
    for (size_t i = i0; i < i1; i++) {
        combined_lum[i] = smask_lum[i] * ((float)clip_mask[i] * (1.0f / 255.0f));
    }
}


/* combined_lum = clip (y los dos lum = clip de bp_render_smask_lum) */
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

/* Ronda 2: /Luminosity sin /BC desde la superficie float de vista completa
 * (sitio 5). Es el único sitio de P6_FM que dio otro RGB en el PC: gcc 15 (-O3 -ffast-math,
 * x86-64-v2) deja ese bucle de K0 escalar y en el orden del código, ((0.30 r + 0.59 g) + 0.11 b) × a,
 * mientras que bp_p6_k_f_lum (como el bucle de bandas del sitio 8, que sí coincide) se vectoriza y
 * reasocia la suma a (0.11 b + 0.59 g) + 0.30 r. Aquí: la misma expresión, elemento a elemento, sin
 * vectorizar y sin reasociar; la contracción a FMA se deja como en K0 (mismas opciones). En gcc,
 * atributo optimize; en clang, los pragmas equivalentes. */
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
 * BP_P6_TROZO_PX en el reparto de kripta_p_hilos.inc (grupo persistente). */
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

#endif /* KRIPTA_P6_INC */
