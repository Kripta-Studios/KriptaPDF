/* SPDX-License-Identifier: AGPL-3.0-only */
/* P6 (Kripta Studios, 2026-12-18; paralelo_p/PLAN.md §4). Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). Lo incluye src/bp_render.c, solo con KRIPTA_P6.
 *
 * Bucles por píxel que K0 hace en serie en formularios, máscaras suaves y fondo de página. Cada
 * núcleo es el cuerpo del bucle de K0 copiado sin cambiar ni una operación, en una función
 * noinline sobre [i0, i1): todos los trozos (y la llamada en serie cuando no compensa repartir)
 * ejecutan el mismo código máquina, sea cual sea el corte. No hay pragmas de coma flotante: el
 * núcleo se compila en la misma unidad y con las mismas opciones que el bucle de K0 (con
 * -ffast-math, -ffp-contract=fast en los dos), y no hay reducciones entre píxeles, así que la
 * única libertad del compilador (contraer a*b+c en FMA) se aplica a la misma expresión.
 * Dos grupos (PLAN §4):
 *  - KRIPTA_P6: núcleos con una sola operación redondeada por valor de salida (copia, un producto,
 *    un clamp): clip, premul, fondo. Ni -ffast-math (reasociación) ni la contracción FMA pueden
 *    darles otro resultado, así que son iguales a K0 por construcción.
 *  - KRIPTA_P6_FM (exige P6): núcleos con dos o más operaciones (a*(b*c), sumas de tres
 *    productos, x*255+0.5): con -ffast-math el compilador puede reasociar o contraer distinto en
 *    la copia noinline que en el bucle de K0 en línea (gcc lo hace: banco/prueba_p6.sh, nucleo 0
 *    con -march=native). Su igualdad no se demuestra leyendo: la decide la puerta RGB del Mac.
 * La puerta RGB del Mac (PLAN §7) y banco/prueba_p6.c comprueban el resultado frente a K0. */
#ifndef KRIPTA_P6_INC
#define KRIPTA_P6_INC

#if defined(KRIPTA_P6_FM) && !defined(KRIPTA_P6)
#error "KRIPTA_P6_FM exige KRIPTA_P6"
#endif

/* Ronda 2 (Kripta Studios, 2026-12-18; ronda2/PLAN.md §4): sitios de P6_FM. El bit k de
 * BP_P6_FM_MASCARA decide si el sitio k usa su núcleo; con el bit a 0 ese sitio ejecuta el bucle
 * de K0 en su sitio, como sin P6_FM. 0 comb (smask × clip), 1 caché u8, 2 caché /Alpha,
 * 3 caché /Luminosity, 4 superficie /Alpha, 5 superficie /Luminosity, 6 bandas /Alpha,
 * 7 bandas /Luminosity con /BC, 8 bandas /Luminosity, 9 LUT de /TR, 10 lum × clip.
 * El perfil no la fija (todos los sitios); solo la cambian los bancos del PC para aislar. */
#if defined(KRIPTA_P6_FM)
#ifndef BP_P6_FM_MASCARA
#define BP_P6_FM_MASCARA 0x7FFu
#endif
#if defined(KRIPTA_Q1_MASK5)
/* Q1_MASK5 (Kripta Studios, 2026-12-19; contra_q2_q1/RESULTADO_Q2.md §2): también el sitio 5 (luminosidad de
 * una superficie float) se reparte entre hilos, aunque el perfil lo deje en serie. */
#define BP_P6_FM(k) (((((unsigned)(BP_P6_FM_MASCARA)) | 0x20u) >> (k)) & 1u)
#else
#define BP_P6_FM(k) ((((unsigned)(BP_P6_FM_MASCARA)) >> (k)) & 1u)
#endif
#endif

#if defined(__GNUC__) || defined(__clang__)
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

#if defined(KRIPTA_P6_FM)
/* bp_render_form_xobject_ex: combined_lum = smask_lum × clip */
static BP_P6_NOINLINE void bp_p6_k_comb_smask(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *combined_lum = p->f;
    const float *smask_lum = p->fa;
    const uint8_t *clip_mask = p->ua;
    for (size_t i = i0; i < i1; i++) {
        combined_lum[i] = smask_lum[i] * ((float)clip_mask[i] * (1.0f / 255.0f));
    }
}

#endif

/* combined_lum = clip (y los dos lum = clip de bp_render_smask_lum) */
static BP_P6_NOINLINE void bp_p6_k_clip(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *combined_lum = p->f;
    const uint8_t *clip_mask = p->ua;
    for (size_t i = i0; i < i1; i++) {
        combined_lum[i] = (float)clip_mask[i] * (1.0f / 255.0f);
    }
}

#if defined(KRIPTA_P6_FM)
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

#endif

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

#if defined(KRIPTA_P6_FM)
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
        float l = (0.30f * (float)cached[i * 4u + 0u] +
                   0.59f * (float)cached[i * 4u + 1u] +
                   0.11f * (float)cached[i * 4u + 2u]) * inv255;
        lum[i] = bp_clampf(l, 0.0f, 1.0f);
    }
}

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
        float l = (0.30f * mrgba[i * 4u + 0u] + 0.59f * mrgba[i * 4u + 1u] + 0.11f * mrgba[i * 4u + 2u]) * a;
        lum[i] = bp_clampf(l, 0.0f, 1.0f);
    }
}

/* Ronda 2 (ronda2/PLAN.md §4): /Luminosity sin /BC desde la superficie float de vista completa
 * (sitio 5). Es el único sitio de P6_FM que dio otro RGB en el PC: gcc 15 (-O3 -ffast-math,
 * x86-64-v2) deja ese bucle de K0 escalar y en el orden del código, ((0.30 r + 0.59 g) + 0.11 b) × a,
 * mientras que bp_p6_k_f_lum (como el bucle de bandas del sitio 8, que sí coincide) se vectoriza y
 * reasocia la suma a (0.11 b + 0.59 g) + 0.30 r. Aquí: la misma expresión, elemento a elemento, sin
 * vectorizar y sin reasociar; la contracción a FMA se deja como en K0 (mismas opciones). En gcc,
 * atributo optimize; en clang, los pragmas equivalentes. */
#if defined(KRIPTA_P6_FM)
#if defined(__clang__)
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
        float l = (0.30f * mrgba[i * 4u + 0u] + 0.59f * mrgba[i * 4u + 1u] + 0.11f * mrgba[i * 4u + 2u]) * a;
        lum[i] = bp_clampf(l, 0.0f, 1.0f);
    }
}
#endif

/* bp_render_smask_lum por bandas: /Luminosity con /BC */
static BP_P6_NOINLINE void bp_p6_k_f_lum_bc(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *ldst = p->f;
    const float *mrgba = p->fa;
    for (size_t i = i0; i < i1; i++) {
        float l = 0.30f * mrgba[i * 4u + 0u] + 0.59f * mrgba[i * 4u + 1u] + 0.11f * mrgba[i * 4u + 2u];
        ldst[i] = bp_clampf(l, 0.0f, 1.0f);
    }
}

/* /TR: LUT de 256 */
static BP_P6_NOINLINE void bp_p6_k_lut(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *lum = p->f;
    const float *lut = p->lut;
    for (size_t i = i0; i < i1; i++) {
        int idx = (int)(lum[i] * 255.0f + 0.5f);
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

#endif /* KRIPTA_P6_FM */

/* Fondo de la página (bp_render_page) */
static BP_P6_NOINLINE void bp_p6_k_fondo(const bp_p6_arg *p, size_t i0, size_t i1) {
    float *rgba_f = p->f;
    const float *bg = p->bg;
    for (size_t i = i0; i < i1; i++) {
        rgba_f[i * 4u + 0u] = bg[0];
        rgba_f[i * 4u + 1u] = bg[1];
        rgba_f[i * 4u + 2u] = bg[2];
        rgba_f[i * 4u + 3u] = bg[3];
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

#endif /* KRIPTA_P6_INC */
