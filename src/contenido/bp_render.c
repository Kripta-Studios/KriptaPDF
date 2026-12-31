/* SPDX-License-Identifier: AGPL-3.0-only */
/* Pintado de páginas: estado gráfico, formularios y máscaras suaves, intérprete de contenido (en serie y por trozos,
 * pbin), conversión a RGBA8, y texto y búsqueda. Las capas KRIPTA_* están en los .inc que incluye.
 * K5, la ruta pbin con Flate paralelo para un /Contents de uno o varios streams es contribución de
 * Kripta Studios (2026-12-18), bajo la misma licencia AGPL-3.0-only. */
#include "kripta_profile.h" /* perfil por host; siempre lo primero */
#define _POSIX_C_SOURCE 200809L
#include "bp_internal.h"
#include "flujos/kripta_inflado.h"
#include "kripta_fuentes.h"
#if defined(KRIPTA_P6)
#include "sistema/kripta_hilos_trozos.h"
#endif
#include "flujos/bp_par_flate.h"
#include <ctype.h>
#include <limits.h>
#include <stdatomic.h>
#include "imagen/kripta_conversion_8bits.inc"
#if defined(KRIPTA_P6)
#include "dibujo/kripta_bucles_pixel.inc"
#else
/* bp_caja_poner de kripta_bucles_pixel.inc, en un solo hilo. */
static void bp_caja_poner(float *rgba, size_t n, int w, const int caja[4], const float v[4], int num_threads) {
    (void)num_threads;
    if (caja[0] >= caja[2]) return;
    for (int y = caja[1]; y < caja[3]; y++) {
        size_t a, b;
        bp_caja_tramo(n, w, caja, y, &a, &b);
        for (size_t i = a; i < b; i++) memcpy(rgba + i * 4u, v, 4u * sizeof(float));
    }
}
#endif

/* ==================== Color Space Helpers ==================== */

typedef enum bp_cs_kind {
    BP_CS_GRAY = 0,
    BP_CS_RGB,
    BP_CS_CMYK,
    BP_CS_PATTERN,
    BP_CS_INDEXED,
    BP_CS_SEPARATION,
    BP_CS_DEVICEN,
    BP_CS_LAB,
    BP_CS_CALGRAY,
    BP_CS_CALRGB
} bp_cs_kind;

static inline void bp_cmyk_to_rgb(float c, float m, float y, float k, float rgb[3]) {
    const float tintas[4] = {c, m, y, k};
    kripta_cmyk_rgb(tintas, rgb);
}

static inline void bp_lab_to_rgb(float L, float a, float b, float rgb[3]) {
    double fy = (L + 16.0) / 116.0;
    double fx = a / 500.0 + fy;
    double fz = fy - b / 200.0;
    double xr = (fx * fx * fx > 0.008856) ? fx * fx * fx : (fx - 16.0 / 116.0) / 7.787;
    double yr = (L > 7.9996) ? fy * fy * fy : L / 903.3;
    double zr = (fz * fz * fz > 0.008856) ? fz * fz * fz : (fz - 16.0 / 116.0) / 7.787;
    /* D65 reference white */
    double X = xr * 0.95047;
    double Y = yr * 1.00000;
    double Z = zr * 1.08883;
    double r =  3.2406 * X - 1.5372 * Y - 0.4986 * Z;
    double g = -0.9689 * X + 1.8758 * Y + 0.0415 * Z;
    double bl = 0.0557 * X - 0.2040 * Y + 1.0570 * Z;
    rgb[0] = bp_clampf((float)(r > 0.0031308 ? 1.055 * pow(r > 0 ? r : 0, 1.0 / 2.4) - 0.055 : 12.92 * r), 0.0f, 1.0f);
    rgb[1] = bp_clampf((float)(g > 0.0031308 ? 1.055 * pow(g > 0 ? g : 0, 1.0 / 2.4) - 0.055 : 12.92 * g), 0.0f, 1.0f);
    rgb[2] = bp_clampf((float)(bl > 0.0031308 ? 1.055 * pow(bl > 0 ? bl : 0, 1.0 / 2.4) - 0.055 : 12.92 * bl), 0.0f, 1.0f);
}

/* ==================== Function Cache for PS / Separation ==================== */

#define BP_FUNC_CACHE_SLOTS 32

typedef struct bp_func_cache_slot {
    const bp_val *key;
    bp_ps_func *fn;
} bp_func_cache_slot;

/* Una máscara suave que ya ha salido en el intérprete en curso (bp_mascara_suave): lum es la de toda la superficie, desde
 * la segunda vez; NULL si lista y no hay máscara. */
typedef struct bp_mascara_vista {
    const bp_val *dic, *recursos;
    bp_mat ctm;
    int w, h, depth;
    float muestras;
    bool lista, de_pagina; /* de_pagina: gasta presupuestos de la página (bp_cupo.usos) */
    bool grabada;          /* solo la ha usado la lista de dibujo, que no la guarda */
    uint8_t calculos;      /* los que llevaría hechos sin lista de dibujo (bp_mascara_calcular) */
    float *lum;
} bp_mascara_vista;
#define BP_MASCARAS_VISTAS 4

/* Lo que un intérprete de contenido recuerda mientras dura. */
typedef struct bp_func_cache {
    bp_func_cache_slot slots[BP_FUNC_CACHE_SLOTS];
    int next_evict;
    bp_mascara_vista mascaras[BP_MASCARAS_VISTAS];
    int mascara_sig;
    struct bp_cs_defecto *defecto; /* espacios por defecto de los recursos (kripta_cs_defecto.inc) */
    struct bp_cs_cambios *mascaras_gs; /* la /SMask de cada nombre de ExtGState que la lleva dentro (bp_gs_mascara) */
    bp_tiras tiras;
    struct bp_t3_fuente *t3; /* las fuentes Type 3 de este contenido, preparadas (kripta_fuente_type3.inc) */
} bp_func_cache;

static bp_ps_func *bp_func_cache_get(bp_func_cache *fc, bp_doc *doc, bp_arena *arena, bp_val *fn_val) {
    if (!fn_val) return NULL;
    for (int i = 0; i < BP_FUNC_CACHE_SLOTS; i++) {
        if (fc->slots[i].key == fn_val) return fc->slots[i].fn;
    }
    bp_ps_func *fn = bp_func_compile(doc, arena, fn_val);
    if (!fn) return NULL;
    int idx = fc->next_evict;
    fc->next_evict = (fc->next_evict + 1) % BP_FUNC_CACHE_SLOTS;
    if (fc->slots[idx].fn) bp_func_free(fc->slots[idx].fn);
    fc->slots[idx].key = fn_val;
    fc->slots[idx].fn = fn;
    return fn;
}

static void bp_t3_fuentes_soltar(struct bp_t3_fuente *f);
static void bp_func_cache_destroy(bp_func_cache *fc) {
    bp_t3_fuentes_soltar(fc->t3);
    fc->t3 = NULL;
    for (int i = 0; i < BP_FUNC_CACHE_SLOTS; i++) {
        if (fc->slots[i].fn) {
            bp_func_free(fc->slots[i].fn);
            fc->slots[i].fn = NULL;
            fc->slots[i].key = NULL;
        }
    }
    for (int i = 0; i < BP_MASCARAS_VISTAS; i++) free(fc->mascaras[i].lum);
    memset(fc->mascaras, 0, sizeof(fc->mascaras));
}

/* ==================== Resource Lookup Cache ==================== */

#define BP_RES_CACHE_SLOTS 64

typedef struct bp_res_cache_slot {
    const bp_val *dict;
    char key[KF_NOMBRE_MAX + 1];
    bp_val *val;
} bp_res_cache_slot;

/* El hueco de un recurso sale de su tipo y su nombre, nunca de una dirección: el que choca con otro se vuelve a leer, y lo que se
 * reconoce por el objeto leído (bp_mascara_buscar) saldría distinto según el programa, los hilos o la página de antes. */
typedef struct bp_res_cache {
    bp_res_cache_slot slots[BP_RES_CACHE_SLOTS];
    struct { const bp_val *dict; const char *tipo; bp_val *val; } tipos[8]; /* los subdiccionarios; tipo, un literal */
    int n_tipos;
    struct bp_guiones_vistos *guiones; /* patrones de guiones largos de este contenido */
    const bp_val *tk_gs; /* el último ExtGState que se ha mirado y no puede dejar translúcida una letra */
    const bp_val *tk_de; /* los recursos de los que son los dos que siguen (kripta_texto_junto.inc) */
    int tk_veces;        /* objetos de texto en los que se ha buscado un gs translúcido */
    bool tk_nada;        /* no lo hay en ningún ExtGState */
} bp_res_cache;

/* El subdiccionario de los recursos de ese tipo (un literal), o NULL. */
static bp_val *bp_res_tipo(bp_res_cache *rc, bp_doc *doc, bp_arena *arena, const bp_val *resources, const char *tipo) {
    int t = 0;
    while (t < rc->n_tipos && !(rc->tipos[t].dict == resources && strcmp(rc->tipos[t].tipo, tipo) == 0)) t++;
    if (t < rc->n_tipos) return rc->tipos[t].val;
    bp_val *sub = bp_dict_get_resolved(doc, arena, resources, tipo);
    if (t < (int)(sizeof(rc->tipos) / sizeof(rc->tipos[0]))) {
        rc->tipos[t].dict = resources;
        rc->tipos[t].tipo = tipo;
        rc->tipos[t].val = sub;
        rc->n_tipos++;
    }
    return sub;
}

static bp_val *bp_res_lookup(bp_res_cache *rc, bp_doc *doc, bp_arena *arena,
                             const bp_val *resources, const char *subdict_name, const char *name) {
    if (!resources || resources->type != BP_VAL_DICT || !name) return NULL;
    bp_val *sub = bp_res_tipo(rc, doc, arena, resources, subdict_name);
    if (!sub || sub->type != BP_VAL_DICT) return NULL;

    char corto[KF_NOMBRE_MAX + 1]; /* con qué se guarda: un nombre que no cabe, con su huella */
    const char *clave = name;
    if (strlen(name) > KF_NOMBRE_MAX) {
        bp_kf_nombre(corto, name);
        clave = corto;
    }
    uint32_t h2 = 2166136261u ^ (uint8_t)subdict_name[0]; /* cada tipo empieza por otra letra */
    for (const char *p = clave; *p; p++) h2 = (h2 ^ (uint8_t)*p) * 16777619u;
    bp_res_cache_slot *s2 = &rc->slots[h2 & (BP_RES_CACHE_SLOTS - 1)];
    if (s2->dict == sub && strcmp(s2->key, clave) == 0) {
        return s2->val;
    }
    bp_val *res = bp_dict_get_resolved(doc, arena, sub, name);
    s2->dict = sub;
    strcpy(s2->key, clave);
    s2->val = res;
    return res;
}

/* ==================== Color Space Resolution ==================== */

enum { BP_CS_TINTAS = BP_CS_ESPECIAL_MAX }; /* las que lee scn: las que admite un DeviceN */

static bp_cs_kind bp_classify_cs(bp_doc *doc, bp_arena *arena, bp_val *cs_val, bp_val **out_obj) {
    *out_obj = NULL;
    if (!cs_val) return BP_CS_RGB;
    cs_val = bp_resolve(doc, arena, cs_val);
    if (!cs_val) return BP_CS_RGB;

    if (cs_val->type == BP_VAL_NAME) {
        const char *s = cs_val->u.str.s;
        if (strcmp(s, "DeviceGray") == 0 || strcmp(s, "G") == 0) return BP_CS_GRAY;
        if (strcmp(s, "DeviceRGB") == 0 || strcmp(s, "RGB") == 0) return BP_CS_RGB;
        if (strcmp(s, "DeviceCMYK") == 0 || strcmp(s, "CMYK") == 0) return BP_CS_CMYK;
        if (strcmp(s, "Pattern") == 0) return BP_CS_PATTERN;
        return BP_CS_RGB;
    }
    if (cs_val->type == BP_VAL_ARRAY && cs_val->u.arr.len > 0) {
        bp_val *tag = bp_resolve(doc, arena, cs_val->u.arr.items[0]);
        if (bp_val_is_name(tag, "CalGray")) { *out_obj = cs_val; return BP_CS_CALGRAY; }
        if (bp_val_is_name(tag, "CalRGB")) { *out_obj = cs_val; return BP_CS_CALRGB; }
        if (bp_val_is_name(tag, "Lab")) { *out_obj = cs_val; return BP_CS_LAB; }
        if (bp_val_is_name(tag, "Pattern")) { *out_obj = cs_val; return BP_CS_PATTERN; }
        if (bp_val_is_name(tag, "Indexed")) { *out_obj = cs_val; return BP_CS_INDEXED; }
        if (bp_val_is_name(tag, "Separation")) { *out_obj = cs_val; return BP_CS_SEPARATION; }
        if (bp_val_is_name(tag, "DeviceN")) { *out_obj = cs_val; return BP_CS_DEVICEN; }
        if (bp_val_is_name(tag, "ICCBased") && cs_val->u.arr.len >= 2) {
            bp_val *stm = bp_resolve(doc, arena, cs_val->u.arr.items[1]);
            if (stm && stm->type == BP_VAL_STREAM) {
                bp_val *nv = bp_dict_get_resolved(doc, arena, stm->u.stream.dict, "N");
                int64_t n = bp_val_int(nv, 3);
                if (n == 4) {
                    if (kripta_icc_tintas_rgb(doc, arena, cs_val, NULL, NULL)) *out_obj = cs_val;
                    return BP_CS_CMYK;
                }
                if (kripta_icc_cal(doc, arena, cs_val)) { *out_obj = cs_val; return n == 1 ? BP_CS_CALGRAY : BP_CS_CALRGB; }
                if (n == 1) return BP_CS_GRAY;
            }
            return BP_CS_RGB;
        }
    }
    return BP_CS_RGB;
}

/* profundidad acotada en Separation/DeviceN/Indexed, hival en [0, 255] e índice en size_t,
 * adaptados de kret-pdf-engine arena-5f0974a (commit 5f0974a), © no0bie, AGPL-3.0-only, src/contenido/bp_render.c (bp_eval_color_depth). */
static void bp_eval_color_depth(bp_doc *doc, bp_arena *arena, bp_func_cache *fc,
                                bp_cs_kind cs, bp_val *cs_obj,
                                const double *comps, int n_comps, float out_rgb[3], int depth) {
    if (n_comps <= 0 || depth > 8) return;
    switch (cs) {
    case BP_CS_GRAY: {
        float g = bp_clampf((float)comps[0], 0.0f, 1.0f);
        out_rgb[0] = out_rgb[1] = out_rgb[2] = g;
        break;
    }
    case BP_CS_RGB: {
        if (n_comps >= 3) {
            out_rgb[0] = bp_clampf((float)comps[0], 0.0f, 1.0f);
            out_rgb[1] = bp_clampf((float)comps[1], 0.0f, 1.0f);
            out_rgb[2] = bp_clampf((float)comps[2], 0.0f, 1.0f);
        } else {
            float g = bp_clampf((float)comps[0], 0.0f, 1.0f);
            out_rgb[0] = out_rgb[1] = out_rgb[2] = g;
        }
        break;
    }
    case BP_CS_CMYK: {
        if (n_comps >= 4) {
            const float tintas[4] = {(float)comps[0], (float)comps[1], (float)comps[2], (float)comps[3]};
            if (!cs_obj || !kripta_icc_tintas_rgb(doc, arena, cs_obj, tintas, out_rgb))
                bp_cmyk_to_rgb((float)comps[0], (float)comps[1], (float)comps[2], (float)comps[3], out_rgb);
        }
        break;
    }
    case BP_CS_LAB: {
        if (n_comps >= 3) { /* lo que se sale de /Range se ajusta (8.6.5.4) */
            double r[4];
            bp_lab_rango(doc, arena, cs_obj, r);
            bp_lab_to_rgb((float)bp_clampd(comps[0], 0.0, 100.0), (float)bp_clampd(comps[1], r[0], r[1]),
                          (float)bp_clampd(comps[2], r[2], r[3]), out_rgb);
        }
        break;
    }
    case BP_CS_CALGRAY:
    case BP_CS_CALRGB: {
        kripta_cal cal;
        kripta_cal_leer(doc, arena, cs_obj, &cal);
        for (int k = 0; k < 3; k++) {
            out_rgb[k] = bp_clampf((float)comps[cs == BP_CS_CALRGB && n_comps >= 3 ? k : 0], 0.0f, 1.0f);
        }
        if (cal.hay) kripta_cal_rgb(&cal, out_rgb);
        break;
    }
    case BP_CS_SEPARATION:
    case BP_CS_DEVICEN: {
        if (!cs_obj || cs_obj->type != BP_VAL_ARRAY || cs_obj->u.arr.len < 4) {
            float g = 1.0f - bp_clampf((float)comps[0], 0.0f, 1.0f);
            out_rgb[0] = out_rgb[1] = out_rgb[2] = g;
            break;
        }
        bp_val *alt_val = bp_resolve(doc, arena, cs_obj->u.arr.items[2]);
        bp_val *fn_val = bp_resolve(doc, arena, cs_obj->u.arr.items[3]);
        bp_val *alt_obj = NULL;
        bp_cs_kind alt_kind = bp_classify_cs(doc, arena, alt_val, &alt_obj);
        int n_out = (alt_kind == BP_CS_CMYK) ? 4 : ((alt_kind == BP_CS_GRAY || alt_kind == BP_CS_CALGRAY) ? 1 : 3);
        double out_c[8] = {0};
        bp_ps_func *fn = bp_func_cache_get(fc, doc, arena, fn_val);
        if (fn) {
            bp_func_eval(fn, comps, n_comps, out_c, n_out);
            bp_eval_color_depth(doc, arena, fc, alt_kind, alt_obj, out_c, n_out, out_rgb, depth + 1);
        } else {
            float g = 1.0f - bp_clampf((float)comps[0], 0.0f, 1.0f);
            out_rgb[0] = out_rgb[1] = out_rgb[2] = g;
        }
        break;
    }
    case BP_CS_INDEXED: {
        if (!cs_obj || cs_obj->type != BP_VAL_ARRAY || cs_obj->u.arr.len < 4) break;
        bp_val *base_val = bp_resolve(doc, arena, cs_obj->u.arr.items[1]);
        int hival = (int)bp_val_int(bp_resolve(doc, arena, cs_obj->u.arr.items[2]), 255);
        bp_val *lut_val = bp_resolve(doc, arena, cs_obj->u.arr.items[3]);
        bp_val *base_obj = NULL;
        bp_cs_kind base_kind = bp_classify_cs(doc, arena, base_val, &base_obj);
        int n_base = (base_kind == BP_CS_CMYK) ? 4 : ((base_kind == BP_CS_GRAY || base_kind == BP_CS_CALGRAY || base_kind == BP_CS_SEPARATION) ? 1 : 3);
        if (base_kind == BP_CS_DEVICEN) {
            const bp_val *tintas = base_obj->u.arr.len > 1 ? bp_resolve(doc, arena, base_obj->u.arr.items[1]) : NULL;
            n_base = tintas && tintas->type == BP_VAL_ARRAY ? tintas->u.arr.len : 0;
        }
        int idx = (int)(bp_clampd(comps[0], 0.0, 255.0) + 0.5);
        if (idx < 0) idx = 0;
        if (hival < 0) hival = 0;
        if (hival > 255) hival = 255;
        if (idx > hival) idx = hival;

        const uint8_t *lut = NULL;
        size_t lut_len = 0;
        uint8_t *decoded = NULL;
        if (lut_val && lut_val->type == BP_VAL_STR) {
            lut = (const uint8_t *)lut_val->u.str.s;
            lut_len = lut_val->u.str.len;
        } else if (lut_val && lut_val->type == BP_VAL_STREAM) {
            decoded = bp_decode_stream(doc, arena, lut_val, &lut_len);
            lut = decoded;
        }
        if (lut && n_base > 0 && n_base <= BP_CS_TINTAS &&
            (size_t)idx * (size_t)n_base + (size_t)n_base <= lut_len) {
            double bc[BP_CS_TINTAS] = {0};
            for (int k = 0; k < n_base; k++) bc[k] = lut[(size_t)idx * (size_t)n_base + (size_t)k] / 255.0;
            if (base_kind == BP_CS_LAB) { /* de 0 a 255 es el intervalo de cada componente (8.6.6.3) */
                double r[4];
                bp_lab_rango(doc, arena, base_obj, r);
                bc[0] *= 100.0;
                bc[1] = r[0] + bc[1] * (r[1] - r[0]);
                bc[2] = r[2] + bc[2] * (r[3] - r[2]);
            }
            bp_eval_color_depth(doc, arena, fc, base_kind, base_obj, bc, n_base, out_rgb, depth + 1);
        }
        free(decoded);
        break;
    }
    case BP_CS_PATTERN:
    default:
        break;
    }
}

static void bp_eval_color(bp_doc *doc, bp_arena *arena, bp_func_cache *fc,
                          bp_cs_kind cs, bp_val *cs_obj,
                          const double *comps, int n_comps, float out_rgb[3]) {
    bp_eval_color_depth(doc, arena, fc, cs, cs_obj, comps, n_comps, out_rgb, 0);
}

/* El color con el que empieza el espacio que ponen cs y CS (ISO 32000-1, 8.6.3 a 8.6.6): 0 en todas las componentes o lo
 * más cercano que admita, negro en DeviceCMYK y la tinta entera en Separation y DeviceN. Un patrón no tiene ninguno. */
static void bp_color_inicial(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, bp_cs_kind cs, bp_val *cs_obj, bool icc, float out_rgb[3]) {
    double c[BP_CS_TINTAS] = {0};
    int n = 4;
    if (cs == BP_CS_PATTERN) return;
    out_rgb[0] = out_rgb[1] = out_rgb[2] = 0.0f;
    if (cs == BP_CS_GRAY || cs == BP_CS_RGB || cs == BP_CS_CALGRAY || cs == BP_CS_CALRGB) return;
    if (cs == BP_CS_CMYK && !icc) c[3] = 1.0;
    if (cs == BP_CS_SEPARATION || cs == BP_CS_DEVICEN) {
        const bp_val *t = cs == BP_CS_DEVICEN && cs_obj->u.arr.len >= 2 ? bp_resolve(doc, arena, cs_obj->u.arr.items[1]) : NULL;
        n = t && t->type == BP_VAL_ARRAY ? (int)bp_clampd((double)t->u.arr.len, 1.0, BP_CS_TINTAS) : 1;
        for (int k = 0; k < n; k++) c[k] = 1.0;
    }
    bp_eval_color(doc, arena, fc, cs, cs_obj, c, n, out_rgb);
}

/* Color de `c1 … cn /P scn` para un patrón incoloro (ISO 32000-1, 8.7.3.3): el del espacio de base de [/Pattern base]. */
static void bp_eval_color_incoloro(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, bp_cs_kind cs, const bp_val *cs_obj,
                                   const double *comps, int n_comps, float out_rgb[3]) {
    if (cs != BP_CS_PATTERN || n_comps <= 0 || !cs_obj || cs_obj->type != BP_VAL_ARRAY || cs_obj->u.arr.len < 2) return;
    bp_val *base_obj = NULL;
    bp_cs_kind base = bp_classify_cs(doc, arena, cs_obj->u.arr.items[1], &base_obj);
    bp_eval_color(doc, arena, fc, base, base_obj, comps, n_comps, out_rgb);
}

#include "color/kripta_cs_defecto.inc" /* DefaultGray, DefaultRGB y DefaultCMYK */

/* ==================== Graphics State ==================== */

#define BP_MAX_GSTATE 64
/* Los de lo que pinta en la página, que aplaza trabajo apuntando a su nivel: así un q de más no lo corta. */
#define BP_PAGINA_GSTATE 1024
#define BP_MAX_OPS    64

#include "dibujo/kripta_mascaras_recorte.inc" /* máscaras de recorte reutilizables */

typedef struct bp_gstate {
    bp_mat ctm;
    float fill_rgb[3];
    float stroke_rgb[3];
    bp_cs_kind fill_cs;
    bp_cs_kind stroke_cs;
    bp_val *fill_cs_obj;
    bp_val *stroke_cs_obj;
    char fill_pat_name[64];
    char stroke_pat_name[64];
    /* Patrones de relleno y de trazo heredados del contenido que pinta este formulario: los recursos donde están y su
     * espacio base en la superficie. Con los recursos NULL, es de este contenido (kripta_herencia.inc). */
    const bp_val *pat_res, *trz_res;
    bp_mat pat_ctm, trz_ctm;
    bool sin_color; /* celda de un patrón incoloro, y lo que usa: los operadores de color no cuentan (8.7.3.3) */

    float fill_alpha;
    float stroke_alpha;
    bp_blend_mode bm;
    bool alfa_forma; /* /AIS, inicialmente false (ISO 32000-1, 11.6.4) */
    bool tk_no;      /* /TK false; inicialmente /TK es true (9.3.8, kripta_texto_junto.inc) */
    bp_val *smask_dict;
    bp_mat smask_ctm;
    /* Lo que diría el contenido, si se está pintando sin su opacidad (bp_ko_solo_forma). */
    bool sin_opacidad;
    struct bp_gs_opacidad { float ca, CA; bp_blend_mode bm; bp_val *smask; } suya;

    double line_width;
    int line_cap;
    int line_join;
    double miter_limit;
    double dash_arr[BP_GUIONES_CORTO];
    int dash_len;
    double dash_phase;
    const bp_guiones_largo *dash_largo; /* con más longitudes de las que caben en dash_arr */

    uint8_t *clip_mask;
    bool clip_owned;
    bool ko_partes; /* el objeto en curso lo pinta bp_ko_relleno_trazo (kripta_grupos.inc) */
    bp_mascara *clip_grupo; /* si clip_owned: la máscara del grupo que es clip_mask; NULL: es de malloc */
    /* Caja [x0, y0, x1, y1) con todos los píxeles vivos de la máscara clip_caja_de; vale si es clip_mask. Los
     * recortes solo quitan píxeles, así que sigue valiendo después de cualquiera. */
    int clip_caja[4];
    const uint8_t *clip_caja_de;
    /* Con el lienzo diferido pendiente: el recorte que aún no tiene máscara (kripta_lienzo_recortes.inc); entonces clip_mask es
     * NULL. suyo: se ha hecho en este nivel de la pila. */
    struct bp_ld_recorte *aplazado;
    bool aplazado_suyo;
    double clip_ruta[4]; /* donde dejan pintar los recortes rectangulares, y la celda de un mosaico, sin cortarlos a la superficie (bp_patron_una) */
    int clip_antes[2]; /* clip_px a lo ancho, antes del último recorte; vacío: no se sabe */
    int clip_px[4];  /* los píxeles que dejan vivos los rectangulares, y los que toca el que no deja ninguno (bp_recorte_vivos) */
    bool clip_fino;  /* hay alguno de esos */
    bool clip_otro;  /* y alguno que no es rectangular, o la máscara viene de fuera: no se sabe */
    bool clip_ajeno; /* clip_ruta no los dice todos: hay alguno que no es un rectángulo en los ejes */
    bool clip_solo;  /* en una ventana: es solo uno, y clip_suya es su caja, sin cortarla a la superficie */
    double clip_suya[4];

    /* Text state */
    char font_name[KF_NOMBRE_MAX + 1];
    const bp_val *font_res_dict;
    double font_size;
    bp_mat tm;
    bp_mat tlm;
    double leading;
    double char_space;
    double word_space;
    double h_scale;
    double text_rise;
    int render_mode;
    /* Fuente Type3 elegida con Tf (kripta_fuente_type3.inc): diccionario, recursos donde se eligió,
     * y profundidad del intérprete. NULL con cualquier otra fuente. */
    const bp_val *t3_font;
    const bp_val *t3_res;
    int t3_depth;
    /* fuente de (font_res_dict, font_name), resuelta al dibujar; NULL = no se dibuja */
    const struct bp_kf_fuente *kf;
    const bp_val *kf_res;
    char kf_nombre[KF_NOMBRE_MAX + 1];
} bp_gstate;

/* Deja en a lo que tienen en común a y b, [x0, y0, x1, y1]. */
static inline void bp_caja_comun(double a[4], const double b[4]) {
    for (int i = 0; i < 2; i++) {
        if (a[i] < b[i]) a[i] = b[i];
        if (a[i + 2] > b[i + 2]) a[i + 2] = b[i + 2];
    }
}

#define BP_PX_LEJOS (1 << 28)
static void bp_gstate_init_default(bp_gstate *gs, bp_mat base_ctm) {
    memset(gs, 0, sizeof(*gs));
    gs->clip_ruta[0] = gs->clip_ruta[1] = -1e30;
    gs->clip_ruta[2] = gs->clip_ruta[3] = 1e30;
    gs->clip_px[0] = gs->clip_px[1] = -BP_PX_LEJOS;
    gs->clip_px[2] = gs->clip_px[3] = BP_PX_LEJOS;
    gs->ctm = base_ctm;
    gs->fill_cs = BP_CS_GRAY;
    gs->stroke_cs = BP_CS_GRAY;
    gs->fill_alpha = 1.0f;
    gs->stroke_alpha = 1.0f;
    gs->bm = BP_BM_NORMAL;
    gs->line_width = 1.0;
    gs->miter_limit = 10.0;
    gs->tm = bp_mat_identity();
    gs->tlm = bp_mat_identity();
    gs->h_scale = 100.0;
}

/* La máscara que llevan operaciones del lienzo diferido sin pintar, o NULL (kripta_lienzo.inc): antes de que cambie o se suelte hay
 * que pintarlas. */
static _Thread_local const uint8_t *bp_ld_mascara_tls;
static _Thread_local bool bp_tk_pinta; /* se pinta una cadena que lee la superficie (kripta_texto_junto.inc): el lienzo no se vuelve a abrir */
static void bp_ld_ante_mascara(void);

/* La máscara de gs, que es suya, va a cambiar: si era de un recorte guardado, ya no lo es. */
static inline void bp_gstate_clip_cambia(const bp_gstate *gs) {
    if (bp_ld_mascara_tls && bp_ld_mascara_tls == gs->clip_mask) bp_ld_ante_mascara();
    if (gs->clip_grupo && gs->clip_grupo->fija) gs->clip_grupo->fija->e.estado = BP_FIJA_ROTA;
}

/* Lo que distingue el recorte de gs del de otro estado: su máscara, o el recorte aplazado. */
static inline const uint8_t *bp_gs_recorte(const bp_gstate *gs) {
    return gs->clip_mask ? gs->clip_mask : (const uint8_t *)gs->aplazado;
}

/* ¿Lo ha hecho este nivel de la pila? */
static inline bool bp_gs_recorte_suyo(const bp_gstate *gs) {
    return gs->clip_mask ? gs->clip_owned : gs->aplazado && gs->aplazado_suyo;
}

/* Una máscara de w x h que empieza como de o, sin ella, toda viva. Si es grande, por trozos de filas en varios hilos. */
typedef struct bp_mascara_copia {
    uint8_t *px;
    const uint8_t *de;
    size_t n, trozo;
} bp_mascara_copia;
static void bp_mascara_copiar_trozo(void *arg, int k) {
    const bp_mascara_copia *c = (const bp_mascara_copia *)arg;
    const size_t i = (size_t)k * c->trozo, n = c->n - i < c->trozo ? c->n - i : c->trozo;
    if (c->de) memcpy(c->px + i, c->de + i, n);
    else memset(c->px + i, 255, n);
}
static void bp_mascara_copiar(uint8_t *px, const uint8_t *de, size_t n, int nt) {
    bp_mascara_copia c = {px, de, n, (size_t)1 << 18};
    if (n < 8u * c.trozo) nt = 1;
    if (nt > 1) bp_memoria_partir(px, n);
    bp_p_repartir(bp_mascara_copiar_trozo, &c, (int)((n + c.trozo - 1u) / c.trozo), nt);
}

static bool bp_gstate_clip_propia(bp_gstate *gs, int w, int h, int nt) {
    if (gs->clip_owned && gs->clip_mask) {
        bp_gstate_clip_cambia(gs);
        return true;
    }
    size_t sz = (size_t)w * (size_t)h;
    uint8_t *buf = (uint8_t *)malloc(sz);
    if (!buf) { /* se vería lo que el recorte quita, o una capa oculta */
        bp_pintura_perdida();
        return false;
    }
    bool caja = gs->clip_mask && gs->clip_caja_de == gs->clip_mask;
    bp_mascara_copiar(buf, gs->clip_mask, sz, nt);
    if (!gs->clip_mask) {
        gs->clip_caja[0] = gs->clip_caja[1] = 0;
        gs->clip_caja[2] = w;
        gs->clip_caja[3] = h;
        caja = true;
    }
    gs->clip_caja_de = caja ? buf : NULL;
    gs->clip_mask = buf;
    gs->clip_owned = true;
    gs->clip_grupo = NULL;
    return true;
}
static bool bp_gstate_ensure_clip_owned(bp_gstate *gs, int w, int h) { return bp_gstate_clip_propia(gs, w, h, 1); }

#include "dibujo/kripta_recorte_suave.inc"

/* Suelta la máscara propia de gs, si tiene. */
static void bp_gstate_clip_soltar(bp_gstate *gs) {
    if (!gs->clip_owned || !gs->clip_mask) return;
    if (gs->clip_mask == bp_ld_mascara_tls) bp_ld_ante_mascara();
    if (gs->clip_grupo) bp_mascara_soltar(gs->clip_grupo);
    else free(gs->clip_mask);
}

/* ==================== Form & Shading Helpers ==================== */

/* Lado de la textura de un formulario: el primero de 64 · 2^(k/4) que llega a dim, sin pasar de tope (por encima
 * de 1024, el de dim). Entre dos lados seguidos hay menos de 1,21 de diferencia, así que la textura llega a su sitio
 * con una sola muestra bilineal por píxel (bp_tex_muestras) y formas de tamaño parecido comparten textura. */
static int bp_tex_lado(double dim, int tope) {
    if (tope < 64) tope = 64;
    int b = 64;
    for (int k = 1; (double)b + 0.5 < dim && b < 2048; k++) b = (int)ceil(64.0 * pow(2.0, (double)k / 4.0));
    if (dim > 2048.5) b = dim < (double)tope ? (int)ceil(dim) : tope;
    return b > tope ? tope : b;
}

/* Cómo llena un lienzo de w × h un formulario de /BBox caja (x0, y0, x1, y1 crecientes) con la matriz ctm. Si lo llena
 * salvo menos de medio píxel por lado (una página de lado no entero), su textura puede abarcar justo el lienzo: con
 * *tw × *th téxeles sobre region (en el espacio del formulario), cada téxel es un píxel y no hay que remuestrear.
 * BP_FORM_IGUAL: además sin girar, la textura es el propio lienzo. BP_FORM_GIRADO: girado un número entero de cuartos
 * de vuelta o reflejado. */
enum { BP_FORM_OTRO, BP_FORM_IGUAL, BP_FORM_GIRADO };
static int bp_form_llena_lienzo(const double caja[4], bp_mat ctm, int w, int h, double region[4], int *tw, int *th) {
    *tw = w;
    *th = h;
    memcpy(region, caja, 4 * sizeof(double));
    bp_mat px_a_caja = {(caja[2] - caja[0]) / (double)w, 0.0, 0.0, -(caja[3] - caja[1]) / (double)h, caja[0], caja[3]};
    bp_mat m = bp_mat_mul(px_a_caja, ctm);
    if (fabs(m.a - 1.0) < 1e-4 && fabs(m.d - 1.0) < 1e-4 && fabs(m.b) < 1e-4 && fabs(m.c) < 1e-4 &&
        fabs(m.e) < 1e-2 && fabs(m.f) < 1e-2) {
        return BP_FORM_IGUAL;
    }
    bool tumbado = ctm.a == 0.0 && ctm.d == 0.0;
    bp_mat inv;
    if (!(tumbado || (ctm.b == 0.0 && ctm.c == 0.0)) || !bp_mat_invert(ctm, &inv)) return BP_FORM_OTRO;
    double dx0, dy0, dx1, dy1, fx0, fy0, fx1, fy1;
    bp_mat_apply(ctm, caja[0], caja[1], &dx0, &dy0);
    bp_mat_apply(ctm, caja[2], caja[3], &dx1, &dy1);
    if (!(fabs(fmin(dx0, dx1)) <= 0.5 && fabs(fmax(dx0, dx1) - w) <= 0.5 && fabs(fmin(dy0, dy1)) <= 0.5 &&
          fabs(fmax(dy0, dy1) - h) <= 0.5)) {
        return BP_FORM_OTRO;
    }
    bp_mat_apply(inv, 0.0, 0.0, &fx0, &fy0);
    bp_mat_apply(inv, (double)w, (double)h, &fx1, &fy1);
    region[0] = fmin(fx0, fx1);
    region[1] = fmin(fy0, fy1);
    region[2] = fmax(fx0, fx1);
    region[3] = fmax(fy0, fy1);
    if (tumbado) {
        *tw = h;
        *th = w;
    }
    return ctm.a > 0.0 && ctm.d < 0.0 ? BP_FORM_IGUAL : BP_FORM_GIRADO;
}

/* La misma región de un formulario, a menos de una millonésima de su tamaño: la matriz de cada página llega a ella por
 * sus propias operaciones y no da los mismos bits. */
static bool bp_form_misma_region(const double a[4], const double b[4]) {
    const double tx = 1e-6 * (a[2] - a[0]), ty = 1e-6 * (a[3] - a[1]);
    return fabs(a[0] - b[0]) <= tx && fabs(a[2] - b[2]) <= tx && fabs(a[1] - b[1]) <= ty && fabs(a[3] - b[3]) <= ty;
}

/* De qué /Resources depende un formulario (bp_form_cache_entry.recursos): de ninguno de fuera si trae los suyos,
 * propios; si no, de los del contenido que lo llama, parent_res, donde los mismos nombres pueden ser otra cosa en cada
 * página. */
static int bp_form_recursos(bool propios, const bp_val *parent_res) {
    if (propios) return 0;
    return parent_res && parent_res->type == BP_VAL_DICT && parent_res->u.dict.obj_num != 0 ? parent_res->u.dict.obj_num : BP_FORM_AJENOS;
}

/* clave: lo que el formulario heredó al dibujarse (bp_herencia), vacía si nada. */
static bool bp_form_misma_clave(const bp_form_cache_entry *e, const uint8_t *clave, int n_clave) {
    return e->n_clave == n_clave && (n_clave == 0 || memcmp(e->clave, clave, (size_t)n_clave) == 0);
}

/* Presupuesto de rellenos con trazo (kripta_relleno_trazo.inc) de la página que dibuja este hilo: los píxeles gastados y su
 * tope. Todo el contenido de una página se interpreta en el hilo que la dibuja, así que lo gastado entre dos lecturas es de
 * lo que se ha dibujado en medio, sin nada de otros hilos ni de otras páginas. */
static _Thread_local struct { int64_t pintura, tope; } bp_rt_cupo;

/* De qué depende lo que se guarda para reutilizar: de nada (0); de que quepa lo que gastó (> 0), que se vuelve a gastar;
 * de que el presupuesto esté agotado, como lo estaba al empezar; o, si se acabó a la mitad, no se puede reutilizar. Así
 * reutilizar es siempre lo mismo que volver a dibujar, haya lo que haya guardado. */
#define BP_RT_AGOTADO (-1)
#define BP_RT_A_MEDIAS (-2)

/* Lo que se guarda con lo dibujado desde que bp_rt_cupo.pintura valía antes. */
static inline int64_t bp_rt_gasto(int64_t antes) {
    if (bp_rt_cupo.pintura == antes) return 0;
    if (antes > bp_rt_cupo.tope) return BP_RT_AGOTADO;
    return bp_rt_cupo.pintura > bp_rt_cupo.tope ? BP_RT_A_MEDIAS : bp_rt_cupo.pintura - antes;
}

/* ¿Vale ahora lo guardado con ese gasto? Si vale, lo descuenta. */
static inline bool bp_rt_reutilizar(int64_t gasto) {
    if (gasto == 0) return true;
    if (gasto == BP_RT_A_MEDIAS || (gasto == BP_RT_AGOTADO) != (bp_rt_cupo.pintura > bp_rt_cupo.tope)) return false;
    if (gasto > 0 && gasto > bp_rt_cupo.tope - bp_rt_cupo.pintura) return false;
    bp_rt_cupo.pintura += gasto > 0 ? gasto : 1; /* algo, para que lo que lo contiene también dependa */
    return true;
}

/* Formularios dibujados directos por el intérprete de este hilo en la página en curso (los vacía el contenido de
 * profundidad 0). Lleno, los nuevos cuentan como dibujados. */
#define BP_FORM_DIRECTOS 256
static _Thread_local int bp_form_directos[BP_FORM_DIRECTOS];
static _Thread_local int bp_form_n_directos;
/* Los que no caben en la caché ni a su tamaño se dibujan directos siempre, hasta este número de repeticiones en la
 * página; después, por la textura más grande que quepa. Los del tamaño del lienzo con bordes de recortes o de imágenes
 * se componen con ellos, también hasta aquí. */
#define BP_FORM_REPETICIONES 256
static _Thread_local int bp_form_n_repetidos;

/* Dentro de una textura, los que tienen más de estos niveles de formularios, con el suyo, van siempre por la suya: con sus bordes, cada
 * copia volvería a dibujar todos los de debajo. */
#define BP_FORM_ALTO 3
static _Thread_local int bp_form_alto; /* los niveles de lo dibujado hasta ahora en el formulario en curso */

static void bp_form_subir_alto(int niveles) { if (niveles > bp_form_alto) bp_form_alto = niveles; }

/* Lo que pasa mientras se calcula una máscara suave que quizá se guarde (kripta_mascara_guardada.inc). */
enum { BP_MG_FORMULARIOS = 16 };
typedef struct bp_mg_apuntado {
    bool mal;   /* algo ha dependido de lo que ya había salido en la página, o de algo que no se sabe repetir sin dibujarlo */
    int marcas; /* cuántas veces se ha apuntado un formulario como directo, contando las de las pasadas que se saltan */
    int n, obj[BP_MG_FORMULARIOS]; /* y cuáles */
    int64_t una_vez; /* lo descodificado para mirar si uno compone o se sobremuestrea (bp_fj_compone, bp_fj_sobremuestrear): la próxima vez ya no se mira */
} bp_mg_apuntado;
static _Thread_local bp_mg_apuntado bp_mg_libro;
static void bp_mg_apuntar(int obj, int marcas) {
    int i = 0;
    while (i < bp_mg_libro.n && bp_mg_libro.obj[i] != obj) i++;
    if (i == BP_MG_FORMULARIOS) bp_mg_libro.mal = true;
    else if (i == bp_mg_libro.n) bp_mg_libro.obj[bp_mg_libro.n++] = obj;
    bp_mg_libro.marcas += marcas;
}
static void bp_mg_sumar(const bp_mg_apuntado *m) {
    if (m->mal) bp_mg_libro.mal = true;
    for (int i = 0; i < m->n; i++) bp_mg_apuntar(m->obj[i], 0);
    bp_mg_libro.marcas += m->marcas;
    bp_mg_libro.una_vez += m->una_vez;
}

static bool bp_form_ya_directo(int obj_num) {
    for (int i = 0; i < bp_form_n_directos; i++) {
        if (bp_form_directos[i] == obj_num) return true;
    }
    return bp_form_n_directos == BP_FORM_DIRECTOS;
}

static void bp_form_marcar_directo(int obj_num) {
    bp_mg_apuntar(obj_num, 1);
    if (bp_form_ya_directo(obj_num)) bp_form_n_repetidos++;
    else bp_form_directos[bp_form_n_directos++] = obj_num;
}

static int bp_form_veces_directo(int obj_num) {
    int veces = 0;
    for (int i = 0; i < bp_form_n_directos; i++) veces += bp_form_directos[i] == obj_num;
    return veces;
}

/* Uno que ya ha salido directo una vez, directo otra: queda apuntado dos. */
static void bp_form_marcar_otra(int obj_num) {
    bp_mg_libro.mal = true;
    if (bp_form_n_directos < BP_FORM_DIRECTOS) bp_form_directos[bp_form_n_directos++] = obj_num;
}

/* El contenido que interpreta el hilo, de la página, de un formulario, de una máscara o de una celda, y cuántas veces pinta cada formulario
 * (kripta_patron_usos.inc). */
struct bp_patron_uso;
struct bp_content_reader;
typedef struct bp_contenido {
    const bp_val *res;
    const uint8_t *datos; /* sin comprimir, n bytes; NULL: lo que lee cr */
    size_t n;
    const struct bp_content_reader *cr;
    struct bp_patron_uso *usos; /* por objeto, de cap sitios; NULL si no se sabe */
    uint32_t cap;
    bool hecho;
} bp_contenido;
static _Thread_local bp_contenido *bp_contenido_tls;
static bool bp_form_dos_directas(bp_doc *doc, bp_arena *arena, const bp_val *resources, int obj, double mayor, double tope);
static bool bp_form_dos_veces(bp_doc *doc, bp_arena *arena, const bp_val *resources, int obj, double mayor, double tope);

#include "contenido/kripta_formulario_memo.inc"

/* ¿Vale la textura en la página en curso? Si es solo de ella, lo que se dibuje con ella también lo será. */
static bool bp_form_misma_pagina(const bp_form_cache_entry *e) {
    if (e->pagina == 0) return true;
    if (e->pagina != bp_cupo.pagina) return false;
    bp_cupo.usos++;
    return true;
}

#include "contenido/kripta_herencia_cuenta.inc"
struct bp_fj_rec;
static int bp_fj_aplazada_recursos(const struct bp_fj_rec *R, int i);

static void bp_form_pagar(bp_doc *doc, bp_form_cache_entry *e);
static int bp_ib_fuera_recta(const bp_rs_marco *f); /* kripta_imagen_borde.inc */
static bool bp_vt_hay(void); /* kripta_ventana.inc */
static _Thread_local bool bp_t3_sin_color; /* tras d1, el glifo se pinta con el color del texto (9.6.5) */
static _Thread_local int bp_t3_nivel;

static bool bp_ko_solo_forma(void);
static bool bp_ko_con_forma(void);
static void bp_ko_letras(const bp_surface *surf, const bp_gstate *gs, const bp_path *ruta, bool traza, double grosor);

#define BP_T3_PRESUPUESTO 4096u
#define BP_T3_BYTES       (16u << 20)
/* Presupuesto de los glifos anidados (texto Type3 dentro de un CharProc, también a través de formularios) de un
 * operador de texto de nivel 0: glifos y bytes de CharProc. Los glifos del nivel 0 no lo gastan (su número
 * es proporcional al contenido); cada glifo gasta además de la pintura de texto de la página (bp_t3_gastar). */
typedef struct { uint32_t glifos; size_t bytes; } bp_t3_cupo;
static _Thread_local bp_t3_cupo *bp_t3_presupuesto;

/* Lo que no está en la clave de una textura ni en los recursos y cambia cómo sale: con una ventana de la página se deciden de otra forma
 * su región y sus bordes; dentro de un grupo knockout, las imágenes giradas van sin borde, y sin cupo no hay juntas; en un glifo de una
 * fuente Type3 no todos los trazos van por el mismo camino, y tras d1 no valen los colores; la de una forma va sin opacidad; y en un knockout
 * con la forma de lo de dentro, los recortes se miran de otra manera. */
static int bp_form_contexto(void) {
    return (bp_vt_hay() ? 1 : 0) | (bp_rs_sin_imagenes ? 2 : 0) | (bp_jt_sin_cupo ? 4 : 0) | (bp_t3_nivel > 0 ? 8 : 0) | (bp_t3_sin_color ? 16 : 0) |
           (bp_ko_solo_forma() ? 32 : 0) | (bp_ko_con_forma() ? 64 : 0);
}

/* Una textura que valdría, pero se ha expulsado (id 0: no la hay). repetir: ya valía en la página, y ahora podría salir de otra forma.
 * bordes: está, pero esta copia se compone con sus bordes y hay que dibujarla; igual que ella, o lo de dentro iría por otro camino. */
typedef struct { unsigned id, huella; bool repetir, bordes; bp_form_memo memo; } bp_form_falta;

/* De lo que tiene que ser igual bit a bit para que valga una textura. */
static unsigned bp_form_huella(int obj_num, int contexto, int w, int h, const uint8_t *clave, int n_clave) {
    uint64_t r = bp_hc_mezcla(bp_hc_resumen(clave, n_clave), (uint64_t)(uint32_t)obj_num << 32 | (uint32_t)contexto);
    r = bp_hc_mezcla(r, (uint64_t)(uint32_t)w << 32 | (uint32_t)h);
    return (unsigned)(r >> 32);
}

static inline int bp_form_cubo_px(const uint8_t *rgba) {
    return BP_FORM_CUBOS + (int)((bp_hc_mezcla(0, (uint64_t)(uintptr_t)rgba) >> 32) % BP_FORM_CUBOS);
}

/* La primera de form_cache con esa huella, o -1; las demás, por sig. */
static inline int bp_form_primera(const bp_doc *doc, unsigned huella) { return doc->form_indice ? doc->form_indice->ini[huella % BP_FORM_CUBOS] : -1; }

/* La que tiene rgba, o NULL. */
static bp_form_cache_entry *bp_form_de(bp_doc *doc, const uint8_t *rgba) {
    int i = doc->form_indice && rgba ? doc->form_indice->ini[bp_form_cubo_px(rgba)] : -1;
    while (i >= 0 && doc->form_cache[i].rgba != rgba) i = doc->form_cache[i].sig_px;
    return i >= 0 ? &doc->form_cache[i] : NULL;
}

/* n lectores más, o menos, de la textura de e, con doc->cache_mu. */
static void bp_form_leer(bp_doc *doc, bp_form_cache_entry *e, int n) {
    const bool leida = e->usos > 0;
    e->usos += n;
    if (leida == (e->usos > 0)) return;
    if (leida) doc->form_leidas_bytes -= bp_form_bytes(e);
    else doc->form_leidas_bytes += bp_form_bytes(e);
    doc->form_leidas += leida ? -1 : 1;
}

/* La entrada i acaba de recibir su rgba. */
static void bp_form_indice_px(bp_doc *doc, int i) {
    bp_form_indice *x = doc->form_indice;
    const int c = bp_form_cubo_px(doc->form_cache[i].rgba);
    doc->form_cache[i].sig_px = -1;
    if (x->ini[c] < 0) x->ini[c] = i;
    else doc->form_cache[x->fin[c]].sig_px = i;
    x->fin[c] = i;
    doc->form_llenas++;
    if (i < doc->form_llena) doc->form_llena = i;
}

/* La entrada i va a perder su rgba. */
static void bp_form_indice_px_quitar(bp_doc *doc, int i) {
    bp_form_indice *x = doc->form_indice;
    const int c = bp_form_cubo_px(doc->form_cache[i].rgba);
    int antes = -1;
    for (int k = x->ini[c]; k != i; k = doc->form_cache[k].sig_px) antes = k;
    if (antes < 0) x->ini[c] = doc->form_cache[i].sig_px;
    else doc->form_cache[antes].sig_px = doc->form_cache[i].sig_px;
    if (x->fin[c] == i) x->fin[c] = antes;
    doc->form_llenas--;
}

/* La entrada i es la última de form_cache. */
static void bp_form_indice_poner(bp_doc *doc, int i) {
    bp_form_indice *x = doc->form_indice;
    const unsigned c = doc->form_cache[i].huella % BP_FORM_CUBOS;
    doc->form_cache[i].sig = doc->form_cache[i].sig_px = -1;
    if (x->ini[c] < 0) x->ini[c] = i;
    else doc->form_cache[x->fin[c]].sig = i;
    x->fin[c] = i;
    if (doc->form_cache[i].rgba) bp_form_indice_px(doc, i);
}

/* Las entradas se han movido, o alguna ha perdido su textura. */
void bp_form_indice_rehacer(bp_doc *doc) {
    doc->form_llenas = doc->form_llena = 0;
    if (!doc->form_indice) return;
    memset(doc->form_indice, 0xff, sizeof(*doc->form_indice)); /* -1 */
    for (int i = 0; i < doc->form_cache_len; i++) {
        if (doc->form_cache[i].obj_num != 0) bp_form_indice_poner(doc, i);
    }
}

/* La entrada i, que no tiene textura ni la lee nadie, pasa a ser la más nueva: si se quedara donde está sería la primera que se expulsa, y con
 * formularios unos dentro de otros se reharía por cada copia, y con ella todas las de dentro. En su sitio queda un hueco, para no mover las
 * demás ni rehacer el índice cada vez. Devuelve dónde queda. */
static int bp_form_al_final(bp_doc *doc, int i) {
    const int n = doc->form_cache_len;
    bp_form_cache_entry *const c = doc->form_cache;
    if (i == n - 1) return i;
    const bp_form_cache_entry e = c[i];
    if (n < doc->form_cache_cap && doc->form_huecos <= n / 8) {
        int *k = &doc->form_indice->ini[e.huella % BP_FORM_CUBOS], antes = -1;
        for (; *k != i; k = &c[*k].sig) antes = *k;
        *k = e.sig;
        if (e.sig < 0) doc->form_indice->fin[e.huella % BP_FORM_CUBOS] = antes;
        memset(&c[i], 0, sizeof(c[i]));
        doc->form_huecos++;
        c[doc->form_cache_len++] = e;
        bp_form_indice_poner(doc, n);
        return n;
    }
    int quedan = 0;
    for (int k = 0; k < n; k++) {
        if (k != i && c[k].obj_num != 0) c[quedan++] = c[k];
    }
    c[quedan++] = e;
    doc->form_cache_len = quedan;
    doc->form_huecos = 0;
    bp_form_indice_rehacer(doc);
    return quedan - 1;
}

/* La textura guardada de w × h del formulario obj_num, con esos recursos y esa clave, que abarca bbox (en su espacio), en uso hasta
 * bp_form_cache_soltar, o NULL. Con con_bordes a 1, solo si se sabe que no los tiene; a 2, o si no se componen. Si la que vale se ha
 * expulsado, NULL y su ficha en falta. */
static uint8_t *bp_form_cache_lookup(bp_doc *doc, int obj_num, int recursos, int cw, int ch, float muestras,
                                     const double bbox[4], const uint8_t *clave, int n_clave, int con_bordes, bp_form_falta *falta) {
    if (falta) {
        falta->id = 0;
        falta->bordes = false;
    }
    if (obj_num <= 0) return NULL;
    pthread_mutex_lock(&doc->cache_mu);
    bp_form_cache_entry *vale = NULL;
    bool bordes = false;
    const int contexto = bp_form_contexto();
    const unsigned huella = bp_form_huella(obj_num, contexto, cw, ch, clave, n_clave);
    for (int vuelta = 0; vuelta < 2 && !vale; vuelta++) { /* primero, las que ya han valido en esta página: la que valió antes */
        unsigned desde = 0;
        for (int i = bp_form_primera(doc, huella); i >= 0; i = doc->form_cache[i].sig) {
            bp_form_cache_entry *e = &doc->form_cache[i];
            if (e->huella != huella || e->obj_num != obj_num || e->contexto != contexto || !bp_hc_toca(e) || e->w != cw || e->h != ch || e->muestras != muestras ||
                (e->recursos != 0 && e->recursos != recursos) || !bp_form_misma_region(e->bbox, bbox) || !bp_form_misma_clave(e, clave, n_clave)) {
                continue;
            }
            const bool con = con_bordes && (e->sin_bordes == 0 || e->sin_bordes > con_bordes); /* tiene bordes */
            if (con && (!falta || vuelta != 0 || e->memo.id == 0 || e->rt_gasto != 0 || !bp_memo_directos(&e->memo))) continue;
            if ((!e->rgba || con) && (!falta || bp_memo.rehechas >= BP_MEMO_REPETIR)) continue;
            if (e->fuera != 0 && e->fuera != bp_ib_fuera_recta(bp_rs_tls)) continue;
            const int k = vuelta == 0 && e->memo.id != 0 ? bp_memo_valida(e->memo.id) : 0;
            if (vuelta == 0 ? k < 0 : !bp_memo_cumple(&e->memo)) continue;
            const unsigned orden = vuelta == 0 && e->memo.id != 0 ? bp_memo_texturas()[k].orden : bp_memo.ini - 0x40000000u;
            if ((vale && (int)(orden - desde) >= 0 && (vuelta == 0 || vale->rgba || !e->rgba)) || !bp_form_misma_pagina(e)) continue;
            vale = e;
            desde = orden;
            bordes = con;
        }
        if (vale && (!vale->rgba || bordes)) {
            const size_t n = (size_t)(vale->memo.n + 2 * (vale->memo.nd + vale->memo.nu)) * sizeof(int);
            falta->memo = vale->memo;
            falta->memo.lista = (int *)malloc(n + 1u);
            if (falta->memo.lista) {
                if (n) memcpy(falta->memo.lista, vale->memo.lista, n);
                falta->id = vale->memo.id;
                falta->huella = huella;
                falta->repetir = vuelta == 0;
                falta->bordes = bordes;
                if (!bordes && vuelta == 0) doc->form_cache_amplia = true;
            }
            break;
        }
    }
    if (vale && vale->rgba && !bordes && bp_hc_vale(vale) && bp_rt_reutilizar(vale->rt_gasto)) {
        bp_memo_usar(&vale->memo);
        bp_hc_pagar(vale);
        bp_form_leer(doc, vale, 1);
        bp_form_subir_alto(vale->alto);
        bp_form_pagar(doc, vale);
        uint8_t *rgba = vale->rgba;
        pthread_mutex_unlock(&doc->cache_mu);
        return rgba;
    }
    pthread_mutex_unlock(&doc->cache_mu);
    return NULL;
}

#define BP_FORM_CACHE_MAX_ENTRY_BYTES (16u * 1024u * 1024u)
#define BP_FORM_CACHE_MAX_TOTAL_BYTES (32u * 1024u * 1024u)
#define BP_FORM_CACHE_AMPLIA (128u * 1024u * 1024u) /* cuando ya se ha rehecho alguna: rehacer una puede ser rehacer todas las de dentro */
#define BP_FORM_CACHE_ENTRADAS 8192
#define BP_FORM_CACHE_FICHAS 16384 /* con las expulsadas */
#define BP_FORM_CACHE_TANDA 512 /* con más, se expulsa de golpe una de cada ocho: cada vez se recorren todas */
/* Muestras por píxel de la página, en cada eje, con que se dibuja la textura de un formulario. */
#define BP_FORM_MUESTRAS 2.0
/* Los grupos cuyo contenido funde otros formularios, colocados sobre la página, se componen a BP_FORM_SOBRE muestras por
 * píxel en cada eje y después se promedian (bp_fj_sobremuestrear): las fusiones no son lineales, así que fundir las medias
 * de cada píxel no da la media de lo fundido. Las texturas que se colocan ahí llevan BP_FORM_HOLGURA texels por muestra
 * (con uno justo, la muestra bilineal de una copia girada suaviza), hasta BP_FORM_SOBRE_LADO de lado; en los grupos de
 * BP_FORM_DENSOS copias o menos, BP_FORM_HOLGURA_DENSA, y cada muestra lee el área que cubre (bp_tex_reduccion). Eso, si lo
 * que lleva la copia no gasta de nada que esté contado para la página o el documento (bp_fj_sencillo): se cobra por píxel, y
 * más texels dejarían sin ello a lo que viene detrás. */
#define BP_FORM_SOBRE 4
#define BP_FORM_HOLGURA 1.25
#define BP_FORM_HOLGURA_DENSA 1.75
#define BP_FORM_DENSOS 8
#define BP_FORM_SOBRE_LADO 2048.0
/* Trabajo de los grupos sobremuestreados de una página (sus muestras y las que componen sus copias); el que lo pase, y
 * los siguientes, se dibujan sin sobremuestrear. */
#define BP_FORM_SOBRE_PAGINA (128.0 * 1024.0 * 1024.0)

/* Las máscaras suaves que se están calculando, unas dentro de otras (bp_render_smask_lum). */
#define BP_SMASK_NIVELES 8
static __thread int bp_smask_pila[BP_SMASK_NIVELES];
static __thread int bp_smask_n;
/* Para kripta_formulario_bordes.inc: de bp_cupo.usos, los de máscaras de dentro de otras; y cuántas
 * texturas que se quedan en la caché han gastado en ellas, que no vuelven a gastar. */
static _Thread_local unsigned bp_smask_usos, bp_smask_texturas;
/* Y cuántas han gastado en grupos o en formularios que heredan (bp_grupo_sobra_pasada). */
static _Thread_local unsigned bp_grupos_texturas;
static void bp_cortar(bp_doc *doc) { __atomic_store_n(&doc->cortado, true, __ATOMIC_RELAXED); }

/* La página al empezar a dibujar una textura: bp_cupo.usos, cuántos son de kripta_formulario_memo.inc y de kripta_herencia_cuenta.inc, que
 * se guardan con ella, y bp_rt_cupo.pintura. */
typedef struct { unsigned usos, usos_memo, usos_her, orden; int64_t rt; unsigned usos_smask, texturas; } bp_form_antes;
static inline bp_form_antes bp_form_empezar(void) {
    return (bp_form_antes){bp_cupo.usos, bp_memo.usos, bp_hc.veces, bp_memo_orden(), bp_rt_cupo.pintura,
                           bp_smask_usos, bp_smask_texturas};
}

static void bp_form_cache_soltar(bp_doc *doc, const uint8_t *rgba) {
    pthread_mutex_lock(&doc->cache_mu);
    bp_form_cache_entry *e = bp_form_de(doc, rgba);
    if (e) bp_form_leer(doc, e, -1);
    pthread_mutex_unlock(&doc->cache_mu);
}

/* Lo que ocupa una entrada llena. */
size_t bp_form_bytes(const bp_form_cache_entry *e) { return bp_tex_bytes(e->w, e->h) + bp_hc_bytes(e->lista); }

/* La entrada e, que se acaba de llenar, se queda con lo de c. */
static void bp_form_con_pagos(bp_form_cache_entry *e, bp_hc_cierre *c) {
    e->lista = c->lista;
    e->agotada = c->agotada;
    c->lista = NULL;
}

/* Hace sitio en la caché para bytes y nuevas entradas más, con doc->cache_mu. Se expulsan las más antiguas que nadie está leyendo; de las que
 * dependen de lo que haya salido en la página queda la ficha. false: ni aun así. */
static bool bp_form_hacer_sitio(bp_doc *doc, size_t bytes, int nuevas) {
    size_t max_total = doc->form_cache_amplia && doc->mem_budget_bytes == 0 ? BP_FORM_CACHE_AMPLIA : BP_FORM_CACHE_MAX_TOTAL_BYTES;
    if (doc->mem_budget_bytes > 0) {
        if (doc->mem_budget_bytes <= 40u * 1024u * 1024u) {
            max_total = 1u * 1024u * 1024u;
        } else if (doc->mem_budget_bytes <= 80u * 1024u * 1024u) {
            max_total = 2u * 1024u * 1024u;
        } else if (doc->mem_budget_bytes <= 160u * 1024u * 1024u) {
            max_total = 4u * 1024u * 1024u;
        }
    }
    if (bytes > max_total) return false;
    const int hay = doc->form_cache_len - doc->form_huecos;
    if (hay + nuevas <= BP_FORM_CACHE_FICHAS && doc->form_llenas + nuevas <= BP_FORM_CACHE_ENTRADAS &&
        doc->form_cache_bytes + bytes <= max_total) return true;
    int sobran = hay + nuevas - BP_FORM_CACHE_FICHAS, llenas = nuevas - BP_FORM_CACHE_ENTRADAS; /* de más */
    /* Las que alguien lee no se pueden echar, y no cuentan: el lienzo diferido las tiene hasta que pinta, y si llenaran la caché ninguna otra
     * se guardaría; con formularios unos dentro de otros, cada nivel dibujaría otra vez todos los de dentro. Su tope es bp_form_en_uso_llenan. */
    int n_libres = hay - doc->form_leidas, n_llenas = doc->form_llenas - doc->form_leidas;
    max_total += doc->form_leidas_bytes;
    llenas += n_llenas;
    if (sobran <= 0 && llenas <= 0 && doc->form_cache_bytes + bytes <= max_total) return true;
    if (n_libres < sobran || n_llenas < llenas || doc->form_leidas_bytes + bytes > max_total) return false;
    if (n_libres > BP_FORM_CACHE_TANDA) {
        if (sobran > 0) sobran = sobran + n_libres / 8 < n_libres ? sobran + n_libres / 8 : n_libres;
        if (n_llenas > BP_FORM_CACHE_TANDA) {
            if (llenas > 0) llenas = llenas + n_llenas / 8 < n_llenas ? llenas + n_llenas / 8 : n_llenas;
            if (doc->form_cache_bytes + bytes > max_total) max_total -= max_total / 8 < max_total - bytes - doc->form_leidas_bytes ? max_total / 8 : 0;
        }
    }
    bp_form_cache_entry *const c = doc->form_cache;
    int i = sobran > 0 ? 0 : doc->form_llena, quedan = i, llena = -1;
    for (; i < doc->form_cache_len && (sobran > 0 || llenas > 0 || doc->form_cache_bytes + bytes > max_total); i++) {
        bp_form_cache_entry *e = &c[i];
        if (e->obj_num == 0 && (sobran > 0 || quedan != i)) {
            doc->form_huecos--;
            continue;
        }
        const bool sobra = e->usos == 0 && sobran > 0;
        bool vaciada = false;
        if (e->rgba && e->usos == 0) {
            if (quedan == i) bp_form_indice_px_quitar(doc, i); /* si no, ya hay que rehacerlo entero */
            llenas--;
            doc->form_cache_bytes -= bp_form_bytes(e);
            free(e->rgba);
            bp_her_lista_soltar(e->lista);
            e->rgba = NULL;
            e->lista = NULL;
            vaciada = true;
        }
        if (sobra || (vaciada && (e->memo.id == 0 || e->rt_gasto != 0))) {
            free(e->clave);
            free(e->directos);
            free(e->memo.lista);
            sobran--;
            continue;
        }
        if (e->rgba && llena < 0) llena = quedan;
        if (quedan != i) c[quedan] = *e;
        quedan++;
    }
    if (quedan != i) {
        memmove(&c[quedan], &c[i], (size_t)(doc->form_cache_len - i) * sizeof(*c));
        doc->form_cache_len -= i - quedan;
        bp_form_indice_rehacer(doc);
    }
    doc->form_llena = llena >= 0 ? llena : quedan;
    return true;
}

/* ¿Ocupan demasiado las texturas en uso? El lienzo diferido pinta entonces lo que tiene, y las suelta. */
#define BP_FORM_EN_USO_MAX (64u * 1024u * 1024u)
static bool bp_form_en_uso_llenan(bp_doc *doc) {
    size_t tope = BP_FORM_EN_USO_MAX;
    if (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes / 4u < tope) tope = doc->mem_budget_bytes / 4u;
    pthread_mutex_lock(&doc->cache_mu);
    const bool llenan = doc->form_leidas_bytes > tope;
    pthread_mutex_unlock(&doc->cache_mu);
    return llenan;
}

/* Dónde está la que falta, o -1. */
static int bp_form_ficha(const bp_doc *doc, const bp_form_falta *f) {
    int i = bp_form_primera(doc, f->huella);
    while (i >= 0 && doc->form_cache[i].memo.id != f->id) i = doc->form_cache[i].sig;
    return i;
}

#define BP_FORM_NIVELES 48 /* lo que hay a más profundidad no se dibuja... */
/* ...salvo si no es un ciclo: la norma no pone tope a los formularios dentro de otros (8.10.1), y lo que falta es pila. Entonces la página
 * se dibuja otra vez con pila de sobra (bp_render_page) y hasta estos niveles. En un ciclo se corta donde siempre: con más niveles costaría
 * más y no estaría mejor. Los de más de BP_FORM_NIVELES no llevan superficie propia, que con cientos serían varios GB: sus objetos se pintan
 * uno a uno donde están (bp_form_por_objetos), que es lo que pide la norma si no son un grupo; si lo son, se parece. */
#define BP_FORM_NIVELES_HONDA 512
#define BP_PILA_HONDA ((size_t)256 << 20)
/* Lo que pueden costar entre todos, en píxeles, y lo que cuesta cada uno además de los suyos: si cada uno pinta dos veces el siguiente, se
 * doblan con cada nivel. El tope da para dos mil páginas enteras. */
#define BP_FORM_HONDO 50000.0
#define BP_FORM_HONDOS(px) fmax(4294967296.0, 2048.0 * (px))
static _Thread_local double bp_form_hondos;

/* Los formularios abiertos en este hilo, por profundidad; 0 donde no se sabe cuál es (un patrón, una letra Type 3). */
static _Thread_local int bp_form_abiertos[BP_FORM_NIVELES_HONDA + 1];
static inline void bp_form_entrar(int depth, int num) {
    if (depth < 0 || depth >= BP_FORM_NIVELES_HONDA) return;
    bp_form_abiertos[depth] = num > 0 ? num : 0;
    bp_form_abiertos[depth + 1] = 0;
}

/* ¿Son los n primeros todos formularios, y distintos? */
static bool bp_form_sin_ciclo(int n) {
    if (n <= 0 || n > BP_FORM_NIVELES_HONDA) return false;
    for (int i = n <= BP_FORM_NIVELES + 1 ? 0 : n - 1; i < n; i++) { /* de los de antes ya se sabe */
        if (bp_form_abiertos[i] == 0) return false;
        for (int k = 0; k < i; k++)
            if (bp_form_abiertos[k] == bp_form_abiertos[i]) return false;
    }
    return true;
}

/* ¿Se dibuja lo que está a esa profundidad, dentro de los n formularios abiertos? Si no, deja dicho si cabría con más pila. */
static bool bp_form_cabe(bp_doc *doc, int depth, int n) {
    if (depth < BP_FORM_NIVELES) return true;
    if (!bp_form_sin_ciclo(n)) return false;
    bp_cuenta *const c = bp_cuenta_de(doc);
    if (c->honda) return depth < BP_FORM_NIVELES_HONDA;
    __atomic_store_n(&c->hondo, true, __ATOMIC_RELAXED);
    return false;
}

/* Algo no se dibuja por lo que tiene por fuera: está a esa profundidad, o es un patrón, una máscara o una letra Type 3 que se lleva a sí mismo. La
 * textura del formulario que lo lleva depende de dónde se dibujó, y no lo dice: con las rehechas entre las más nuevas quedaban otras al volver a la
 * página, y salía distinta. Desde aquí, en ese documento se quedan en su sitio. Cuando se guarda una de esas ya está marcado: se acaba después de lo
 * que lleva dentro. Y las que lo llevan dentro solo valen para esta página (bp_cupo.usos): en otra, o al repetirla, saldrían de otro nivel. */
static void bp_form_cortar(bp_doc *doc) {
    bp_cupo.usos++;
    __atomic_store_n(&doc->form_cortados, true, __ATOMIC_RELAXED);
}

/* rgba es la textura expulsada f, dibujada otra vez: se queda en su ficha, en uso, y la más nueva. NULL si no cabe o si ya no lo tiene (*ficha, false). */
static uint8_t *bp_form_cache_llenar(bp_doc *doc, const bp_form_falta *f, int cw, int ch, uint8_t *rgba, bp_hc_cierre *her, bool *ficha) {
    const size_t bytes = bp_tex_bytes(cw, ch) + bp_hc_bytes(her->lista);
    uint8_t *hay = NULL;
    pthread_mutex_lock(&doc->cache_mu);
    int i = bp_form_ficha(doc, f);
    if (i >= 0 && !doc->form_cache[i].rgba && bp_form_hacer_sitio(doc, bytes, 0)) {
        i = bp_form_ficha(doc, f); /* las de antes se han podido mover */
        if (i >= 0) {
            if (!__atomic_load_n(&doc->form_cortados, __ATOMIC_RELAXED)) i = bp_form_al_final(doc, i);
            doc->form_cache[i].rgba = rgba;
            bp_form_indice_px(doc, i);
            bp_form_con_pagos(&doc->form_cache[i], her);
            doc->form_cache_bytes += bytes;
            hay = rgba;
        }
    } else if (i >= 0 && doc->form_cache[i].rgba) { /* otro hilo se ha adelantado */
        hay = doc->form_cache[i].rgba;
        free(rgba);
    }
    if (hay) bp_form_leer(doc, &doc->form_cache[i], 1);
    *ficha = i >= 0;
    pthread_mutex_unlock(&doc->cache_mu);
    return hay;
}

/* Guarda rgba (de bp_tex_bytes(cw, ch)) y la devuelve en uso, como bp_form_cache_lookup (o la que otro hilo guardó
 * antes); si no se guarda, con *owns_out a true: es del llamador. antes: cómo estaba la página al empezar a dibujarla. */
static uint8_t *bp_form_cache_insert(bp_doc *doc, int obj_num, int recursos, int cw, int ch, float muestras,
                                     const double bbox[4], const uint8_t *clave, int n_clave, bp_form_antes antes,
                                     uint8_t *rgba, int sin_bordes, int fuera, bp_hc_cierre *her, bool *owns_out) {
    *owns_out = false;
    const int64_t gasto = bp_rt_gasto(antes.rt);
    if (obj_num <= 0 || recursos == BP_FORM_AJENOS || gasto == BP_RT_A_MEDIAS || !her->guardar) {
        *owns_out = true;
        return rgba;
    }
    size_t bytes = bp_tex_bytes(cw, ch) + bp_hc_bytes(her->lista);
    if ((size_t)cw * (size_t)ch * 4u > BP_FORM_CACHE_MAX_ENTRY_BYTES) {
        *owns_out = true;
        return rgba;
    }
    bp_form_memo memo = {.desde = antes.orden, .hasta = bp_memo_orden()};
    const bool en_todas = bp_cupo.usos - antes.usos == bp_memo.usos - antes.usos_memo + (bp_hc.veces - antes.usos_her) && !bp_dec_a_medias(doc) &&
                          bp_memo_resumir(antes.orden, &memo);
    const int contexto = bp_form_contexto();
    const unsigned huella = bp_form_huella(obj_num, contexto, cw, ch, clave, n_clave);
    pthread_mutex_lock(&doc->cache_mu);
    /* Check if another thread inserted while we rendered; una que depende de la página, solo si ya ha valido en esta */
    for (int i = bp_form_primera(doc, huella); i >= 0; i = doc->form_cache[i].sig) {
        bp_form_cache_entry *e = &doc->form_cache[i];
        if (e->rgba && e->huella == huella && e->obj_num == obj_num && e->contexto == contexto && e->w == cw && e->h == ch && e->muestras == muestras &&
            (e->recursos == 0 || e->recursos == recursos) && bp_form_misma_region(e->bbox, bbox) &&
            bp_form_misma_clave(e, clave, n_clave) && e->rt_gasto == gasto && e->sin_bordes == sin_bordes && e->fuera == fuera && e->agotada == her->agotada &&
            (e->memo.id == 0 ? memo.id == 0 : bp_memo_valida(e->memo.id) >= 0) && bp_form_misma_pagina(e)) {
            uint8_t *existing = e->rgba;
            bp_memo_usar(&e->memo);
            bp_form_leer(doc, e, 1);
            pthread_mutex_unlock(&doc->cache_mu);
            free(memo.lista);
            free(rgba);
            return existing;
        }
    }
    /* Si no cabe, queda la ficha: la próxima copia saldrá como esta. */
    const bool cabe = bp_form_hacer_sitio(doc, bytes, 1);
    if (!cabe && (memo.id == 0 || gasto != 0 || !bp_form_hacer_sitio(doc, 0, 1))) {
        pthread_mutex_unlock(&doc->cache_mu);
        free(memo.lista);
        *owns_out = true;
        return rgba;
    }
    if (doc->form_cache_len >= doc->form_cache_cap) {
        int new_cap = doc->form_cache_cap ? doc->form_cache_cap * 2 : 64;
        bp_form_cache_entry *na = (bp_form_cache_entry *)realloc(
            doc->form_cache, (size_t)new_cap * sizeof(bp_form_cache_entry));
        if (!na) {
            pthread_mutex_unlock(&doc->cache_mu);
            free(memo.lista);
            *owns_out = true;
            return rgba;
        }
        doc->form_cache = na;
        doc->form_cache_cap = new_cap;
    }
    uint8_t *copia = n_clave > 0 ? (uint8_t *)malloc((size_t)n_clave) : NULL;
    if (!doc->form_indice && (doc->form_indice = (bp_form_indice *)malloc(sizeof(bp_form_indice))) != NULL) bp_form_indice_rehacer(doc);
    if (!doc->form_indice || (n_clave > 0 && !copia)) {
        free(copia);
        pthread_mutex_unlock(&doc->cache_mu);
        free(memo.lista);
        *owns_out = true;
        return rgba;
    }
    if (copia) memcpy(copia, clave, (size_t)n_clave);
    bp_form_cache_entry *e = &doc->form_cache[doc->form_cache_len++];
    memset(e, 0, sizeof(*e));
    e->clave = copia;
    e->n_clave = n_clave;
    e->obj_num = obj_num;
    e->recursos = recursos;
    e->w = cw;
    e->h = ch;
    e->muestras = muestras;
    e->sin_bordes = sin_bordes;
    e->alto = bp_form_alto + 1;
    e->contexto = contexto;
    e->huella = huella;
    e->fuera = fuera;
    e->pagina = en_todas ? 0u : bp_cupo.pagina;
    memo.huella = huella;
    e->memo = memo;
    if (memo.id) bp_memo_validar(memo.id, huella, bp_memo_apunta(&memo) || memo.n > 0 || memo.nu > 0);
    e->rt_gasto = gasto;
    memcpy(e->bbox, bbox, 4 * sizeof(double));
    e->agotada = her->agotada;
    if (cabe) {
        e->rgba = rgba;
        bp_form_con_pagos(e, her);
        doc->form_cache_bytes += bytes;
        bp_form_leer(doc, e, 1);
    } else {
        *owns_out = true;
    }
    bp_form_indice_poner(doc, doc->form_cache_len - 1);
    pthread_mutex_unlock(&doc->cache_mu);
    return rgba;
}

/* La malla de la caché, en uso hasta bp_sh_cache_soltar: otra página puede estar dibujándose a la vez. */
static float *bp_sh_cache_lookup(bp_doc *doc, int obj_num, int w, int h, bp_mat ctm) {
    if (obj_num <= 0) return NULL;
    pthread_mutex_lock(&doc->cache_mu);
    for (int i = 0; i < doc->sh_cache_len; i++) {
        bp_shading_cache_entry *e = &doc->sh_cache[i];
        if (e->obj_num == obj_num && e->w == w && e->h == h &&
            fabs(e->ctm.a - ctm.a) < 1e-6 && fabs(e->ctm.b - ctm.b) < 1e-6 &&
            fabs(e->ctm.c - ctm.c) < 1e-6 && fabs(e->ctm.d - ctm.d) < 1e-6 &&
            fabs(e->ctm.e - ctm.e) < 1e-4 && fabs(e->ctm.f - ctm.f) < 1e-4) {
            float *rgba = e->rgba;
            e->usos++;
            pthread_mutex_unlock(&doc->cache_mu);
            return rgba;
        }
    }
    pthread_mutex_unlock(&doc->cache_mu);
    return NULL;
}

static void bp_sh_cache_soltar(bp_doc *doc, const float *rgba) {
    pthread_mutex_lock(&doc->cache_mu);
    for (int i = 0; i < doc->sh_cache_len; i++) {
        if (doc->sh_cache[i].rgba == rgba) doc->sh_cache[i].usos--;
    }
    pthread_mutex_unlock(&doc->cache_mu);
}

/* Guarda la malla, que queda en uso; con *owns_out a true no se ha podido y sigue siendo del llamador. */
static float *bp_sh_cache_insert(bp_doc *doc, int obj_num, int w, int h, bp_mat ctm, float *rgba, bool *owns_out) {
    *owns_out = obj_num <= 0;
    if (obj_num <= 0) return rgba;
    pthread_mutex_lock(&doc->cache_mu);
    for (int i = 0; i < doc->sh_cache_len; i++) {
        bp_shading_cache_entry *e = &doc->sh_cache[i];
        if (e->obj_num == obj_num && e->w == w && e->h == h &&
            fabs(e->ctm.a - ctm.a) < 1e-6 && fabs(e->ctm.b - ctm.b) < 1e-6 &&
            fabs(e->ctm.c - ctm.c) < 1e-6 && fabs(e->ctm.d - ctm.d) < 1e-6 &&
            fabs(e->ctm.e - ctm.e) < 1e-4 && fabs(e->ctm.f - ctm.f) < 1e-4) {
            float *existing = e->rgba;
            e->usos++;
            pthread_mutex_unlock(&doc->cache_mu);
            free(rgba);
            return existing;
        }
    }
    /* Keep at most 1 shading entry cached so sh_cache never grows unbounded */
    if (doc->sh_cache_len >= 1) {
        for (int i = 0; i < doc->sh_cache_len; i++) {
            if (doc->sh_cache[i].usos > 0) *owns_out = true;
        }
        if (*owns_out) {
            pthread_mutex_unlock(&doc->cache_mu);
            return rgba;
        }
        for (int i = 0; i < doc->sh_cache_len; i++) {
            free(doc->sh_cache[i].rgba);
        }
        doc->sh_cache_len = 0;
    }
    if (doc->sh_cache_len >= doc->sh_cache_cap) {
        int new_cap = doc->sh_cache_cap ? doc->sh_cache_cap * 2 : 4;
        bp_shading_cache_entry *na = (bp_shading_cache_entry *)realloc(
            doc->sh_cache, (size_t)new_cap * sizeof(bp_shading_cache_entry));
        if (!na) {
            *owns_out = true;
            pthread_mutex_unlock(&doc->cache_mu);
            return rgba;
        }
        doc->sh_cache = na;
        doc->sh_cache_cap = new_cap;
    }
    bp_shading_cache_entry *e = &doc->sh_cache[doc->sh_cache_len++];
    e->obj_num = obj_num;
    e->w = w;
    e->h = h;
    e->ctm = ctm;
    e->rgba = rgba;
    e->usos = 1;
    pthread_mutex_unlock(&doc->cache_mu);
    return rgba;
}

static bool bp_form_bbox_screen_bounds(bp_doc *doc, bp_arena *arena, const bp_val *fdict,
                                       bp_mat ctm, int surf_w, int surf_h,
                                       double *out_sx0, double *out_sy0,
                                       double *out_sx1, double *out_sy1) {
    double raw_bbox[4] = {0.0, 0.0, 1000.0, 1000.0};
    bp_val *bbox_val = bp_dict_get_resolved(doc, arena, fdict, "BBox");
    if (bbox_val) bp_read_rect(doc, arena, bbox_val, raw_bbox);
    double bx0 = raw_bbox[0] < raw_bbox[2] ? raw_bbox[0] : raw_bbox[2];
    double bx1 = raw_bbox[0] > raw_bbox[2] ? raw_bbox[0] : raw_bbox[2];
    double by0 = raw_bbox[1] < raw_bbox[3] ? raw_bbox[1] : raw_bbox[3];
    double by1 = raw_bbox[1] > raw_bbox[3] ? raw_bbox[1] : raw_bbox[3];
    if (bx1 - bx0 <= 1e-9 || by1 - by0 <= 1e-9) return false;

    bp_mat form_matrix = bp_mat_identity();
    bp_val *mat_val = bp_dict_get_resolved(doc, arena, fdict, "Matrix");
    if (mat_val) bp_read_matrix(doc, arena, mat_val, &form_matrix);
    bp_mat form_ctm = bp_mat_mul(form_matrix, ctm);

    double cx[4] = {bx0, bx1, bx0, bx1};
    double cy[4] = {by0, by0, by1, by1};
    double sx0 = 1e30, sy0 = 1e30, sx1 = -1e30, sy1 = -1e30;
    for (int i = 0; i < 4; i++) {
        double px, py;
        bp_mat_apply(form_ctm, cx[i], cy[i], &px, &py);
        if (px < sx0) sx0 = px;
        if (px > sx1) sx1 = px;
        if (py < sy0) sy0 = py;
        if (py > sy1) sy1 = py;
    }
    if (out_sx0) *out_sx0 = sx0;
    if (out_sy0) *out_sy0 = sy0;
    if (out_sx1) *out_sx1 = sx1;
    if (out_sy1) *out_sy1 = sy1;
    return !(sx1 < -1.0 || sx0 > (double)surf_w + 1.0 ||
             sy1 < -1.0 || sy0 > (double)surf_h + 1.0);
}

/* La caja a está dentro de b; entonces los tramos de a (bp_caja_tramo) también están en los de b. */
static bool bp_caja_dentro(const int a[4], const int b[4]) {
    return a[0] >= b[0] && a[1] >= b[1] && a[2] <= b[2] && a[3] <= b[3];
}

/* Caja [x0, y0, x1, y1) de w × h fuera de la cual bp_render_form_xobject_ex no escribe con esta ctm: la de la /BBox
 * en el dispositivo, donde compone (con 1 píxel de margen; bp_form_lum_caja lee la máscara con 3), con un margen de
 * 3 píxeles más 1 por cada 1000 del lado mayor, que cubre su ruta de identidad (compone toda la superficie cuando la
 * /BBox la cubre con escala 1 ± 1e-4 y desplazamiento < 0,01). Vacía si no pinta nada; toda la superficie si las
 * esquinas no son finitas. Devuelve si llega a la superficie, como bp_form_bbox_screen_bounds; en t, si no es NULL, sus esquinas. */
static bool bp_caja_formulario(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, bp_mat ctm, int w, int h,
                               int caja[4], double t[4]) {
    double sx0 = INFINITY, sy0 = INFINITY, sx1 = -INFINITY, sy1 = -INFINITY;
    caja[0] = caja[1] = caja[2] = caja[3] = 0;
    if (!form_stm || form_stm->type != BP_VAL_STREAM ||
        !bp_form_bbox_screen_bounds(doc, arena, form_stm->u.stream.dict, ctm, w, h, &sx0, &sy0, &sx1, &sy1)) {
        if (t) memcpy(t, (double[4]){sx0, sy0, sx1, sy1}, 4 * sizeof(*t));
        return false;
    }
    if (!isfinite(sx0) || !isfinite(sy0) || !isfinite(sx1) || !isfinite(sy1)) {
        caja[2] = w;
        caja[3] = h;
        return true;
    }
    int m = 3 + (w > h ? w : h) / 1000;
    caja[0] = (int)floor(bp_clampd(sx0, -4.0, w + 4.0)) - m;
    caja[1] = (int)floor(bp_clampd(sy0, -4.0, h + 4.0)) - m;
    caja[2] = (int)ceil(bp_clampd(sx1, -4.0, w + 4.0)) + m;
    caja[3] = (int)ceil(bp_clampd(sy1, -4.0, h + 4.0)) + m;
    if (caja[0] < 0) caja[0] = 0;
    if (caja[1] < 0) caja[1] = 0;
    if (caja[2] > w) caja[2] = w;
    if (caja[3] > h) caja[3] = h;
    if (caja[0] >= caja[2] || caja[1] >= caja[3]) caja[0] = caja[1] = caja[2] = caja[3] = 0;
    return true;
}

#if defined(KRIPTA_FIJO_FRANJAS)
/* FRANJAS: textura de formulario por franjas; ver src/contenido/kripta_formulario_franjas.inc. Grabación de composiciones: hijos
 * directos del contenido que se graba (profundidad depth) y su máscara suave. */
#define BP_FJ_FILAS 16
#define BP_FJ_TAREAS 16
/* Lo grabado se queda con sus texturas hasta componerlas; pasado este tope se descarta y cada una se compone y se libera
 * antes de dibujar la siguiente. */
#define BP_FJ_PROPIAS_MAX ((size_t)256u * 1024u * 1024u)
typedef struct bp_fj_op {
    bp_surface tex;
    bool own_f, own_u8, ident; /* own_u8 false: tex.rgba8_direct es de la caché, en uso hasta bp_fj_op_liberar */
    bp_mat s2d;
    float alpha;
    bp_blend_mode bm;
    int lum;
    int x0, y0, x1, y1; /* píxeles a los que llega (bp_fj_op_caja) */
    struct bp_fj_sobre *sobre; /* en lugar de tex: el contenido de un formulario, sobremuestreado, o NULL */
    int aplazada; /* si no es 0, los píxeles de tex son los de aplazadas[aplazada - 1] y aún no están */
    bool poco;    /* tex es transparente fuera de una caja (bp_pintado): y0, y1 son sus filas, y px0, px1, sus columnas */
    int px0, px1;
} bp_fj_op;
typedef struct bp_fj_lum {
    void *token;
    int tipo;        /* 0: rama general (composición de un formulario); 1: rama alineada (sombreados) */
    int nsh;
    void **sh;
    bp_fj_op mask;
    bool has_mask_op, is_alpha, has_bc, has_lut;
    float bc[3];
    float lut[256];
    bool recortado;     /* 1: recorte a la /BBox del formulario, si no es la superficie */
    bp_recorte recorte;
} bp_fj_lum;
struct bp_her_quien;
typedef struct bp_fj_rec {
    int depth, modo; /* modo 1: máscara (una sola composición) */
    bool ok;
    int nops, cap_ops, nlum, cap_lum, nsh, cap_sh;
    bp_fj_op *ops;
    bp_fj_lum *lums;
    void **sh;       /* modo 2: sombreados preparados (bp_fijo_sh23_preparar) */
    size_t propias;  /* bytes de las texturas que no son de la caché, hasta BP_FJ_PROPIAS_MAX */
    double area, area_max; /* píxeles que componen ops sobre todo: si area_max > 0, hasta area_max */
    double todo[4];  /* lo que abarcaría la superficie con la página entera, x0 y0 x1 y1 en la suya; ceros si no hace falta */
    int lado;        /* el mayor de los dos con la página entera, si se dibuja una ventana */
    int ancho, alto; /* lo que mide la superficie; solo si aplaza (bp_fj_resolver) */
    bool densas;     /* sus copias pueden llevar BP_FORM_HOLGURA_DENSA texels por muestra, y no BP_FORM_HOLGURA */
    bool densa;      /* la que se está grabando los lleva */
    bool aplaza;     /* quien graba llama a bp_fj_resolver antes de componer */
    int naplazadas;
    struct bp_fj_textura *aplazadas; /* las texturas de un objeto que faltan por dibujar */
    /* LD1: grabación de un Do para la lista de dibujo de BG1 (bp_ld_meter_formulario). En la ruta ajustada,
     * capturar convierte el formulario en un lienzo hijo de lienzo (bp_ld_capturar_grupo); capturado: hecho. */
    struct bp_bg1_lienzo *lienzo;
    bool hoja; /* el que se captura es una hoja directa (bp_form_hoja_directa) */
    bool cobrar; /* lo que capturar dibuje gasta de BP_HER_TRABAJO */
    bool (*capturar)(struct bp_fj_rec *R, bp_doc *doc, bp_arena *arena, const bp_val *form_stm,
                     const bp_val *form_res, bp_mat form_ctm, const double caja[4], int ix0, int iy0, int tw, int th,
                     float alpha, bp_blend_mode bm, const struct bp_her_quien *quien, int num_threads, int depth);
    /* Vacía lienzo y da su superficie, para componer ya en ella lo que no se guarda (bp_ld_abrir); capturado: hecho. */
    bp_surface *(*abrir)(struct bp_fj_rec *R);
    bool capturado;
    bool mascara_vista; /* la máscara del Do que se graba ya está en bp_mascara_suave (bp_fj_mascara) */
} bp_fj_rec;
/* Un formulario colocado sobre la página cuyo contenido son composiciones de otros (bp_fj_sobremuestrear): su caja
 * x0, y0, w, h en píxeles del destino, y su contenido grabado para una superficie de w·s × h·s muestras. */
typedef struct bp_fj_sobre {
    bp_fj_rec R;
    int s, x0, y0, w, h;
    bool no_aislado;    /* un grupo de transparencia que se funde con lo que tiene debajo */
    bp_recorte recorte; /* la /BBox, en muestras */
} bp_fj_sobre;
static __thread bp_fj_rec *bp_fj_r;
/* grabaciones en curso en todo el proceso: los ganchos miran esto (lectura simple) antes que la variable del hilo */
static int bp_fj_activos;
#define BP_FJ_HAY() (__atomic_load_n(&bp_fj_activos, __ATOMIC_RELAXED) != 0)
/* Este hilo está grabando y prof es la profundidad del contenido que graba. */
#define BP_FJ_GRABA(prof) (BP_FJ_HAY() && bp_fj_r && bp_fj_r->depth == (prof))
#define BP_FJ_LADO(prof) (BP_FJ_GRABA(prof) ? bp_fj_r->lado : 0)
/* Superficie de una grabación: el tamaño del destino sin sus píxeles. Lo que no se graba no puede pintarse en
 * ella: bp_fj_sin_pixeles lo detecta, descarta la grabación (el contenido sigue por K0) y el llamador no pinta. */
static float bp_fj_nada[16];
static bool bp_fj_sin_pixeles(const bp_surface *surf, bool grabable) {
    if (surf->rgba != bp_fj_nada || grabable) return false;
    if (bp_fj_r) {
        bp_fj_r->ok = false;
    }
    return true;
}
/* ¿Se graba en surf un formulario que en ella abarca t y se vería con la página entera? En una ventana que no lo ve puede ser el que
 * descarte la grabación. */
static bool bp_fj_dentro(const bp_surface *surf, const double t[4]) {
    if (surf->rgba != bp_fj_nada || !bp_fj_r) return false;
    const double *v = bp_fj_r->todo;
    return v[2] > v[0] && t[2] >= v[0] - 1.0 && t[0] <= v[2] + 1.0 && t[3] >= v[1] - 1.0 && t[1] <= v[3] + 1.0;
}
static void bp_fj_grabar(bp_doc *doc, bp_fj_rec *R, int cw, int ch, float *temp_f32, bool is_premul,
                         uint8_t *cached_u8, bool owns_u8, int aplazada, bool is_identity, bp_mat src_to_dst,
                         const float *eff_lum, float alpha, bp_blend_mode bm, const int *solo);
static float *bp_fj_mascara(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, bp_fj_rec *R,
                            const bp_val *smask_dict, const bp_val *g_stm, const bp_val *parent_res,
                            bp_mat smask_ctm, const uint8_t *clip_mask, int nb, bool is_alpha, bool has_bc,
                            const float bc_rgb[3], const bp_surface *surf, int num_threads, int depth);
static uint8_t *bp_fj_franjas(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res,
                              bp_mat f_base, int cw, int ch, float muestras, int num_threads, int depth, int pintada[4], bool *poco);
static bool bp_fj_compone(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res);
static bool bp_fj_sencillo(bp_doc *doc, const bp_val *stm, unsigned *usa);
/* El grupo de la página que se está pintando, si se compone con media y varianza, por su objeto. libro: cada formulario y escala, con lo que
 * cuesta. orden: de los son formularios que coloca el contenido, cuál del libro es cada uno; NULL, sin decidir. En esta vuelta han salido van;
 * sigue: lo que viene son las anotaciones. otros: los que ya se sabe que no son de estos. entera: de los puntos de la página a los píxeles de toda
 * ella; tope: lo que pueden costar entre todos. */
static _Thread_local struct {
    struct bp_mom *toca;
    int num, n, van, son, no, otros[64];
    uint8_t *orden;
    bool sigue;
    bp_mat entera;
    double tope;
    struct { int num; bool se_ve; bp_mat matriz, m; double caja[4], trabajo, probar; } libro[64];
} bp_mom_pagina;
static void bp_mom_empezar(void);
static void bp_mom_pagina_nueva(void);
static uint8_t *bp_load_page_contents(bp_doc *doc, bp_arena *arena, const bp_val *page_dict, size_t *out_len);
static void bp_mom_seguir(bool si);
static void bp_mom_desde(bp_mat pagina);
static void bp_mom_ver(bp_doc *doc, const bp_val *stm, const bp_val *resources, const bp_gstate *gs, const bp_surface *surf, int num_threads, int depth);
static void bp_mom_pintar(bp_doc *doc, struct bp_mom *M, const float *smask_lum, const uint8_t *clip_mask, float alpha,
                          bp_blend_mode bm, bp_surface *surf, int num_threads);
static bool bp_fj_sobremuestrear(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res,
                                 bp_mat form_ctm, const double caja[4], const int px[4], const int entera[4], bool no_aislado, int num_threads,
                                 int depth, bp_fj_op *o);
struct bp_herencia;
static bool bp_form_sobre_pagina(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res, bp_mat form_ctm,
                                 const double caja[4], double sx0, double sy0, double sx1, double sy1,
                                 const struct bp_herencia *her, bool no_aislado, const float *smask_lum, const uint8_t *clip_mask,
                                 float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads, int depth);
static void bp_fj_op_meter(bp_doc *doc, bp_fj_rec *R, bp_fj_op o, const float *eff_lum);
static int bp_fj_aplazar(bp_doc *doc, bp_arena *arena, bp_fj_rec *R, const bp_val *form_stm, const bp_val *form_res, int num,
                         int recursos, int cw, int ch, float muestras, const double region[4],
                         const struct bp_herencia *her, int depth);
static void bp_fj_op_pintar(bp_surface *surf, bp_fj_op *o, const float *lum, int num_threads);
static void bp_fj_op_liberar(bp_doc *doc, bp_fj_op *o);
static void bp_fj_sombra(bp_doc *doc, bp_arena *arena, bp_fj_rec *R, const bp_val *sh_dict, int sh_type, bp_mat ctm,
                         const bp_val *smask_dict, const uint8_t *clip_mask, float alpha, bp_blend_mode bm);
static float *bp_fj_mascara_alineada(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, bp_fj_rec *R,
                                     const bp_val *smask_dict, const uint8_t *fdata, size_t flen,
                                     const bp_val *fres, bp_mat form_ctm, const bp_recorte *recorte,
                                     const uint8_t *clip_mask, bool is_alpha,
                                     const bp_surface *surf, int num_threads, int depth);
static int bp_fj_solo_ops(bp_doc *doc, bp_arena *arena, const uint8_t *d, size_t n, const bp_val *res, bool sombras);
/* El Do que se graba a esa profundidad es para la lista de dibujo de una superficie (R->abrir). */
#define BP_FJ_LISTA(prof) (BP_FJ_GRABA(prof) && bp_fj_r->abrir)
#define BP_FJ_ABRIR() (bp_fj_r->ok = false, bp_fj_r->abrir(bp_fj_r))
#define BP_FJ_DESCARTAR() ((void)(bp_fj_r->ok = false))
static unsigned bp_fj_objetos(bp_doc *doc, bp_arena *arena, const bp_val *stm);
#else
#define BP_FJ_LISTA(prof) false
#define BP_FJ_ABRIR() NULL
#define BP_FJ_DESCARTAR() ((void)0)
#define bp_fj_sin_pixeles(surf, grabable) false
#define bp_fj_dentro(surf, t) false
#define bp_mom_empezar() ((void)0)
#define bp_mom_pagina_nueva() ((void)0)
#define bp_mom_seguir(si) ((void)0)
#define bp_mom_desde(pagina) ((void)(pagina))
#define bp_mom_ver(doc, stm, resources, gs, surf, num_threads, depth) ((void)0)
#define BP_FJ_GRABA(prof) false
#define BP_FJ_LADO(prof) 0
/* sin FRANJAS no hay texturas densas ni fichas: los objetos, los de siempre */
#define bp_fj_objetos(doc, arena, stm) (bp_her_usa_pagina(doc, arena, stm) >> 16)
#endif

/* Máscara de composición de un formulario con recorte: smask_lum × clip_mask (o solo el recorte) en
 * la caja [x0, x1) x [y0, y1) que el compositor recorre (y en los píxeles que la redondean, bp_caja_tramo);
 * el resto del búfer no se escribe. */
static float *bp_form_lum_caja(const float *smask_lum, const uint8_t *clip_mask, int w, int h,
                               int x0, int y0, int x1, int y1, int num_threads) {
    float *lum = (float *)malloc((size_t)w * (size_t)h * sizeof(float));
    if (!lum) {
        bp_pintura_perdida();
        return NULL;
    }
    bp_filas_partir(lum, w, y0, y1, sizeof(float));
#if defined(KRIPTA_P6_FM)
    bp_p6_arg pa = {lum, smask_lum, clip_mask, NULL, NULL};
    const int caja[4] = {x0, y0, x1, y1};
    bp_p6_mapa_caja(smask_lum ? bp_p6_k_comb_smask : bp_p6_k_clip, &pa, (size_t)w * (size_t)h, w, caja,
                    num_threads);
#else
    (void)num_threads;
    for (int y = y0; y < y1; y++) {
        size_t i0 = (size_t)y * (size_t)w + (size_t)x0, i1 = (size_t)y * (size_t)w + (size_t)x1;
        if (smask_lum) {
            for (size_t i = i0; i < i1; i++) {
                lum[i] = smask_lum[i] * ((float)clip_mask[i] * (1.0f / 255.0f));
            }
        } else {
            for (size_t i = i0; i < i1; i++) {
                lum[i] = (float)clip_mask[i] * (1.0f / 255.0f);
            }
        }
    }
#endif
    return lum;
}

/* Grupos de transparencia no aislados y knockout (kripta_grupos.inc). */
enum { BP_GRUPO_NO_AISLADO = 1, BP_GRUPO_KNOCKOUT = 2 }; /* de bp_grupo_modo */
/* El objeto en curso de un knockout se está pintando otra vez, por los mismos caminos pero sin su opacidad: lo que sale es su forma
 * (bp_ko_silueta_empezar). También en las celdas de mosaico y los glifos Type 3. Una máscara que siga activa (/AIS true)
 * se calcula con su opacidad normal: su valor, con ella, es parte de la forma. */
typedef struct bp_ko_sin {
    bool en;
    int smask;
} bp_ko_sin;
static _Thread_local bp_ko_sin bp_ko_solo;
static bool bp_ko_solo_forma(void) {
    return bp_ko_solo.en && bp_smask_n == bp_ko_solo.smask;
}
/* Antes y después de que un gs cambie g. Con /AIS, el alfa y la máscara son forma (11.6.4). */
static void bp_ko_opacidad_poner(bp_gstate *g) {
    if (!g->sin_opacidad) return;
    g->fill_alpha = g->suya.ca;
    g->stroke_alpha = g->suya.CA;
    g->bm = g->suya.bm;
    g->smask_dict = g->suya.smask;
    g->sin_opacidad = false;
}
static void bp_ko_opacidad_quitar(bp_gstate *g) {
    g->suya = (struct bp_gs_opacidad){g->fill_alpha, g->stroke_alpha, g->bm, g->smask_dict};
    g->sin_opacidad = true;
    g->bm = BP_BM_NORMAL;
    if (g->alfa_forma) return;
    g->fill_alpha = g->stroke_alpha = 1.0f;
    g->smask_dict = NULL;
}
/* Lo que el contenido dice de su opacidad: con ello se elige por dónde va un formulario, y su forma tiene que ir por el mismo sitio. */
static struct bp_gs_opacidad bp_gs_suya(const bp_gstate *g) {
    return g->sin_opacidad ? g->suya : (struct bp_gs_opacidad){g->fill_alpha, g->stroke_alpha, g->bm, g->smask_dict};
}
static const float *bp_ko_debajo(const bp_surface *surf);
static int bp_grupo_modo(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res);
static bool bp_grupo_knockout_sobra(bp_doc *doc, const bp_val *form_stm);
static _Thread_local bool bp_ko_dentro; /* se está pintando el contenido de un grupo como knockout */
/* La página que dibuja este hilo, y si los grupos knockout llevan en ella la forma de lo de dentro (bp_cota_formas): 1, sí; -1, no; 0, aún no se
 * ha mirado. caben: se ha acotado el trabajo de los grupos de toda la página, también si no hay knockout.
 * Quien dibuja otra cosa no lo sabe, y es que no. */
static _Thread_local struct bp_cota_de { bp_doc *doc; int pagina, formas; bool tramas, sin_directas, caben; } bp_cota_pagina;
static bool bp_cota_formas(void);
static bool bp_ko_con_forma(void) { return bp_ko_dentro && bp_cota_pagina.formas > 0; }
static _Thread_local bool bp_grupo_en_pasada; /* en una de las dos pasadas de un grupo no aislado */
static _Thread_local int bp_her_leido; /* lo que suman los formularios leídos para saber qué heredan (kripta_herencia.inc) */
static int bp_grupo_sin_fondo(const bp_surface *surf, double sx0, double sy0, double sx1, double sy1, int modo);
static inline void bp_grupo_quitar_fondo_px(float g[4], const float fondo[4], float a);
struct bp_her_quien;
static bool bp_grupo_pintar(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res,
                            bp_mat form_ctm, const double caja[4], double sx0, double sy0, double sx1, double sy1,
                            const struct bp_her_quien *quien, const float *smask_lum, const uint8_t *clip_mask,
                            float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads, int depth, int modo);

static _Thread_local double bp_form_trabajo; /* de los grupos sobremuestreados de la página (BP_FORM_SOBRE_PAGINA) */

/* Los recursos de la página en curso son de un nodo del árbol de páginas, no suyos: sus formularios (un marco, un
 * membrete) los dibujan más páginas, y los de tamaño de página sí pasan por la caché, que los guarda para la
 * siguiente. */
static _Thread_local bool bp_form_de_varias;

/* ¿Se dibuja sin su /K el grupo knockout form_stm, que mide mayor píxeles y hereda el estado de (o nada)? Con todo opaco da lo mismo que un grupo
 * corriente a la escala de la página, que es donde este lo pintaría si no cabe en una textura; con ella cambiarían sus muestras. Sus
 * demás copias en la página van igual, con los bordes suavizados de la textura. Un patrón o una Type 3 heredados pueden no ser opacos, y
 * dentro de un knockout que hace falta todo sigue como estaba. */
static bool bp_form_sobra_k(bp_doc *doc, const bp_val *form_stm, const bp_gstate *de, double mayor) {
    bp_mg_libro.mal = true;
    return !bp_ko_dentro && (mayor > 1024.5 || bp_form_ya_directo(form_stm->u.stream.obj_num)) && bp_form_n_repetidos < BP_FORM_REPETICIONES &&
           !(de && (de->fill_cs == BP_CS_PATTERN || de->stroke_cs == BP_CS_PATTERN || de->t3_font)) && bp_grupo_knockout_sobra(doc, form_stm);
}

/* Herencia del estado gráfico en los formularios (kripta_herencia.inc). */
enum { BP_HER_CLAVE = 512, BP_HER_CAPAS = 8 }; /* objetos con una textura cada uno; con más, bp_form_por_objetos */
/* Quién ejecuta el Do. */
typedef struct bp_her_quien {
    const bp_gstate *gs;
    const bp_val *resources;
    bp_mat base_ctm; /* la de sus patrones */
    int capa;        /* positivo para el objeto de ese orden, negativo para todos con su opacidad */
    bool hoja;      /* el Do coloca una hoja que va directa (bp_form_hoja_directa) */
} bp_her_quien;

typedef struct bp_herencia {
    bp_gstate gs;    /* el estado con que empieza el formulario, sin la matriz */
    bp_mat patron, patron_trz; /* si se rellena o se traza con un patrón heredado, de su espacio base al del formulario */
    int n;           /* bytes de la clave */
    bool guardable;  /* la clave lo describe entero: la textura se puede guardar */
    int capa;        /* como en bp_her_quien, 0 para la ruta común */
    bool cobrar;     /* se heredan también colores, trazos u otros atributos */
    struct bp_capas_trazos *otros; /* dónde se dibuja también ese objeto, si es un trazo (kripta_formulario_capas.inc) */
    uint8_t clave[BP_HER_CLAVE];
} bp_herencia;

/* El estado con que empieza el siguiente bp_exec_content_stream, el de un CharProc, una celda de patrón
 * (kripta_patron_mosaico.inc) o un formulario pintado objeto a objeto; lo recoge y lo borra el intérprete. */
static _Thread_local const bp_gstate *bp_t3_semilla;
/* El formulario cuyo contenido se ejecuta donde está (kripta_en_sitio.inc); lo recoge y lo borra el intérprete. */
static _Thread_local const struct bp_sitio *bp_sitio_semilla;
/* El intérprete en marcha pinta en la superficie de la página, con lo que solo tiene ella (el lote de recortes, el lienzo). */
static _Thread_local bool bp_en_pagina;
/* El Do que va a dibujar un formulario; lo recoge y lo borra el que lo dibuja. */
static _Thread_local const bp_her_quien *bp_her_do;
/* El estado del siguiente bp_exec_content_stream; lo recoge y lo borra el intérprete, como bp_t3_semilla. */
static _Thread_local const bp_herencia *bp_her_semilla;

/* Lo gastado de los presupuestos de la página, los formularios directos que han salido y la hora, en un momento de su dibujo. */
typedef struct bp_form_cuenta {
    bp_form_gasto gasto;
    int directos;
    unsigned memo; /* bp_memo_orden */
    uint64_t hora;
    bp_hc_estado her;
    int marcas; /* bp_mg_apuntado */
} bp_form_cuenta;
/* Avanza con cada textura que se guarda o se paga en este hilo. */
static _Thread_local uint64_t bp_form_reloj;

static bp_form_cuenta bp_form_cuenta_abrir(void) {
    return (bp_form_cuenta){{bp_cupo.grupos, bp_cupo.heredados, bp_cupo.smask, bp_cupo.smask_tope, bp_cupo.inl, bp_cupo.patrones,
                             bp_cupo.guiones, bp_form_trabajo, bp_form_n_repetidos, bp_cupo.formas}, bp_form_n_directos, bp_memo_orden(), bp_form_reloj, bp_hc_ahora(),
                             bp_mg_libro.marcas};
}

/* Deja los presupuestos en g; con mas, les suma g. */
static void bp_form_gasto_poner(const bp_form_gasto *g, bool mas) {
    const bp_form_gasto a = mas ? bp_form_cuenta_abrir().gasto : (bp_form_gasto){0};
    bp_cupo.grupos = a.grupos + g->grupos;
    bp_cupo.heredados = a.heredados + g->heredados;
    bp_cupo.formas = a.formas + g->formas;
    bp_cupo.smask = a.smask + g->smask;
    bp_cupo.smask_tope = a.smask_tope + g->smask_tope;
    bp_cupo.inl = a.inl + g->inl;
    bp_cupo.patrones = a.patrones + g->patrones;
    bp_cupo.guiones = a.guiones + g->guiones;
    bp_form_trabajo = a.trabajo + g->trabajo;
    bp_form_n_repetidos = a.repetidos + g->repetidos;
}

/* ¿Se dibujó o se pagó e en esta página mientras se dibujaba la que va de desde a hasta? Su gasto está en el de ella. */
static bool bp_form_entre(const bp_form_cache_entry *e, uint64_t desde, uint64_t hasta) {
    return e->de_pagina == bp_cupo.pagina && e->hasta > desde && e->hasta < hasta;
}

/* La textura rgba, que se ha empezado a dibujar en c, se ha quedado en la caché: se apunta lo que ha gastado. Las que se dibujaron en
 * medio y aún deben, por haberse descartado, no están en su gasto: pasan a después de ella. */
static void bp_form_apuntar(bp_doc *doc, const uint8_t *rgba, const bp_form_cuenta *c) {
    const bp_form_cuenta ya = bp_form_cuenta_abrir();
    const bp_form_gasto *a = &ya.gasto, *b = &c->gasto;
    pthread_mutex_lock(&doc->cache_mu);
    bp_form_cache_entry *e = bp_form_de(doc, rgba);
    if (e && !(e->debe && e->de_pagina != bp_cupo.pagina)) { /* la de otra página que la debe es suya */
        e->gasto = (bp_form_gasto){a->grupos - b->grupos, a->heredados - b->heredados, a->smask - b->smask, a->smask_tope - b->smask_tope,
                                   a->inl - b->inl, a->patrones - b->patrones, a->guiones - b->guiones, a->trabajo - b->trabajo,
                                   a->repetidos - b->repetidos, a->formas - b->formas};
        if (e->gasto.smask != 0 || e->gasto.smask_tope != 0) bp_smask_texturas++;
        if (e->gasto.grupos != 0 || e->gasto.heredados != 0 || e->gasto.formas != 0) bp_grupos_texturas++;
        const int n = ya.directos > c->directos ? ya.directos - c->directos : 0;
        free(e->directos);
        e->directos = n ? (int *)malloc((size_t)n * sizeof(int)) : NULL;
        e->n_directos = e->directos ? n : 0;
        if (e->directos) memcpy(e->directos, bp_form_directos + c->directos, (size_t)n * sizeof(int));
        e->de_pagina = bp_cupo.pagina;
        e->debe = false;
        e->desde = c->hora;
        e->hasta = ++bp_form_reloj;
        const uint64_t largo = e->hasta - e->desde;
        for (int i = 0; doc->form_deben && i < doc->form_cache_len; i++) {
            bp_form_cache_entry *x = &doc->form_cache[i];
            if (!x->debe || !bp_form_entre(x, e->desde, e->hasta)) continue;
            x->desde += largo;
            x->hasta += largo;
            bp_form_reloj = e->hasta + largo;
        }
    }
    pthread_mutex_unlock(&doc->cache_mu);
}

/* Se vuelve a usar e, con doc->cache_mu: si debe lo que costó a esta página, lo gasta ahora, como si se dibujara, y con ella quedan
 * pagadas las que se dibujaron dentro. */
static void bp_form_pagar(bp_doc *doc, bp_form_cache_entry *e) {
    if (!e->debe || e->de_pagina != bp_cupo.pagina) return;
    bp_form_gasto gasto = e->gasto;
    if (e->pagina == 0) gasto.repetidos = 0; /* las repeticiones y los directos, con bp_memo_usar */
    bp_form_gasto_poner(&gasto, true);
    if (gasto.smask != 0 || gasto.smask_tope != 0) bp_smask_texturas++;
    if (gasto.grupos != 0 || gasto.heredados != 0 || gasto.formas != 0) bp_grupos_texturas++;
    for (int i = 0; e->pagina != 0 && i < e->n_directos; i++) {
        if (!bp_form_ya_directo(e->directos[i])) bp_form_directos[bp_form_n_directos++] = e->directos[i];
    }
    if (e->pagina != 0) bp_memo_recuperar(&e->memo);
    const uint64_t desde = e->desde, hasta = e->hasta, pasa = bp_form_reloj - desde;
    for (int i = 0; i < doc->form_cache_len; i++) {
        bp_form_cache_entry *x = &doc->form_cache[i];
        if (x != e && !bp_form_entre(x, desde, hasta)) continue;
        x->desde += pasa;
        x->hasta += pasa;
        x->debe = false;
    }
    bp_form_reloj = e->hasta;
}

/* Al acabar de dibujar una textura que faltaba, f: si se ha rehecho, la página queda como estaba, con ella usada una vez más. */
static void bp_form_reponer(bp_memo_estado *s, const bp_form_cuenta *c, bp_form_falta *f) {
    if (s) {
        bp_form_gasto_poner(&c->gasto, false);
        bp_memo_reponer(s);
        bp_memo_usar(&f->memo);
    }
    if (f->id) free(f->memo.lista);
    f->id = 0;
}

/* Guarda la textura t recién dibujada: en su ficha, si faltaba, o en una nueva. */
static uint8_t *bp_form_guardar(bp_doc *doc, const bp_form_falta *f, bool repetida, int obj_num, int recursos, int cw, int ch, float muestras,
                                const double bbox[4], const uint8_t *clave, int n_clave, bp_form_antes antes, uint8_t *t, int sin_bordes,
                                int fuera, bp_hc_cierre *her, bool *owns_out) {
    __atomic_add_fetch(&doc->form_dibujadas, 1u, __ATOMIC_RELAXED);
    bool ficha = false;
    uint8_t *hay = f->id && her->guardar && !bp_dec_a_medias(doc) ? bp_form_cache_llenar(doc, f, cw, ch, t, her, &ficha) : NULL;
    *owns_out = !hay && (repetida || ficha);
    if (ficha && !repetida) {
        bp_memo_validar_dentro(&f->memo);
        bp_memo_validar(f->id, f->huella, bp_memo_apunta(&f->memo) || f->memo.n > 0 || f->memo.nu > 0);
    }
    if (hay || ficha || repetida) return hay ? hay : t;
    return bp_form_cache_insert(doc, obj_num, recursos, cw, ch, muestras, bbox, clave, n_clave, antes, t, sin_bordes, fuera, her, owns_out);
}
static unsigned bp_her_usa_pagina(bp_doc *doc, bp_arena *arena, const bp_val *stm);
static unsigned bp_her_distinto(const bp_gstate *g);
static _Thread_local bool bp_fj_en_densa; /* se está dibujando una textura densa (bp_fj_objetos) */
static const bp_herencia *bp_heredar(bp_doc *doc, bp_arena *arena, const bp_val *stm, bp_mat form_ctm,
                                     const bp_her_quien *q, bp_herencia *h);
/* El contenido que bp_heredar acaba de descomprimir, para no volver a hacerlo al dibujar ese formulario: es de quien lo
 * toma con bp_her_contenido, y bp_render_form_xobject libera el que no ha tomado nadie. */
static _Thread_local struct { const bp_doc *doc; int num; uint8_t *d; size_t n; } bp_her_abierto;

static void bp_her_soltar(void) {
    free(bp_her_abierto.d);
    bp_her_abierto.d = NULL;
}

static uint8_t *bp_her_contenido(bp_doc *doc, bp_arena *arena, const bp_val *stm, size_t *n) {
    uint8_t *d = bp_her_abierto.d;
    if (!d || bp_her_abierto.doc != doc || bp_her_abierto.num != stm->u.stream.obj_num) return bp_decode_contenido(doc, arena, stm, n);
    bp_her_abierto.d = NULL;
    *n = bp_her_abierto.n;
    return d;
}

static uint8_t *bp_sitio_leer(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_herencia *her, size_t *n);
static void bp_sitio_grupo(bp_doc *doc, bp_arena *arena, const bp_val *stm, const uint8_t *datos, size_t n, const bp_val *res,
                           bp_mat ctm, bp_surface *surf, const bp_surface *fuera, int x0, int y0, int num_threads, int depth);
#include "contenido/kripta_formulario_capas.inc"
static void *bp_grupo_tabla(bp_doc *doc, void **tabla, int *n, size_t tam);
/* La caja visible de la página que dibuja el hilo, [x0, y0, x1, y1) en píxeles de la superficie: con una tesela se sale de
 * ella. Vacía, no se sabe. */
static _Thread_local double bp_c1_pagina[4];
/* La superficie entera, en píxeles de ésta: la de la página sin ventana ni bandas, o la del grupo si no la cortaran. */
static _Thread_local double bp_c1_entera[4];
/* Lo que mide la página entera de la que es lo que se pinta, según lo que se ha pedido, y con su matriz (bp_page_entera). */
static _Thread_local double bp_page_pedida[2], bp_page_lados[2];
/* La caja [x0, x1] x [y0, y1], en píxeles, no se ve en surf. ¿Está en el borde de la superficie entera? Allí la pinta K0, que cierra el
 * lote de recortes (bp_c1_admite): un relleno así no se salta. Sin ventana ni bandas no lo hay. */
static inline bool bp_c1_en_la_orilla(double x0, double y0, double x1, double y1) {
    const double *e = bp_c1_entera;
    return x1 > e[0] && x0 < e[2] && y1 > e[1] && y0 < e[3] &&
           (x1 <= e[0] + 1.0 || x0 >= e[2] - 1.0 || y1 <= e[1] + 1.0 || y0 >= e[3] - 1.0);
}
/* Lo que se ha mirado en vano buscando dónde acaban las imágenes en línea de un contenido, de principio a fin (kripta_imagen_inline.inc). */
typedef struct bp_inl_saldo {
    size_t vano, da, imagenes, inflado;
    struct bp_inl_finales *finales; /* o NULL */
} bp_inl_saldo;
/* Los del contenido que va a leer el siguiente bp_exec_content_stream_impl; los recoge y los borra él. */
static _Thread_local struct bp_inl_finales *bp_inl_finales_semilla;
static void bp_saltar_imagen_linea(bp_doc *doc, bp_arena *arena, const bp_val *resources, bp_inl_saldo *saldo, const uint8_t **pp, const uint8_t *end);
#include "contenido/kripta_ventana.inc" /* las decisiones de un formulario, con la página entera aunque se dibuje por ventanas */
#include "contenido/kripta_formulario_hoja.inc"

/* El recorte para componer en surf un formulario dibujado aparte. Si dentro hay una imagen con su borde, los recortes girados de
 * quien lo pinta también llevan su cobertura: pueden ser su marco. */
static const uint8_t *bp_form_clip_de(bp_surface *surf, const bp_rs_memoria *bordes, const bp_her_quien *quien, const uint8_t *clip_mask) {
    if (bordes->imagen && quien && bp_rs_imagen_dentro(quien->gs, surf) && clip_mask) clip_mask = quien->gs->clip_mask;
    return clip_mask;
}

/* bp_composite_surface_recorte. Con máscara suave además del recorte, antes su producto, con la cuenta de los demás formularios: son
 * tres factores, y con -ffast-math otro bucle los puede multiplicar en otro orden y redondear distinto. */
static void bp_form_poner(bp_surface *surf, const bp_surface *t, int x0, int y0, const float *smask_lum, const uint8_t *clip_mask,
                          float alpha, bp_blend_mode bm, int num_threads) {
    float *lum = smask_lum && clip_mask ? bp_form_lum_caja(smask_lum, clip_mask, surf->w, surf->h, x0, y0, x0 + t->w, y0 + t->h, num_threads) : NULL;
    bp_composite_surface_recorte(surf, t, x0, y0, lum ? lum : smask_lum, lum ? NULL : clip_mask, alpha, bm, num_threads);
    free(lum);
}

/* Compone en (x0, y0) de surf un formulario dibujado a su tamaño, sin textura, con los bordes de sus recortes; los suelta. */
static void bp_form_componer(bp_surface *surf, bp_surface *t, int x0, int y0, bp_rs_memoria *bordes, const bp_her_quien *quien,
                             const float *smask_lum,
                             const uint8_t *clip_mask, float alpha, bp_blend_mode bm, int num_threads) {
    clip_mask = bp_form_clip_de(surf, bordes, quien, clip_mask);
    const bool suave = bp_rs_componer(bordes, t->rgba, t, surf, x0, y0);
    int f0 = y0, f1 = y0 + t->h;
    bp_utiles_de(surf, &f0, &f1);
    if (f0 < f1) {
        bp_surface parte = *t;
        parte.rgba += (size_t)(f0 - y0) * (size_t)t->w * 4u;
        parte.h = f1 - f0;
        bp_form_poner(surf, &parte, x0, f0, smask_lum, clip_mask, alpha, bm, num_threads);
    }
    if (suave) bp_rs_patron_acabar();
    bp_rs_memoria_soltar(bordes);
}
#include "contenido/kripta_formulario_bordes.inc"

/* bp_form_componer en (0, 0) con lo guardado en c, que se queda como estaba: bp_rs_componer cambia la opacidad de los bordes. */
static void bp_fb_componer(bp_surface *surf, bp_fb_copia *c, const bp_her_quien *quien, const float *smask_lum, const uint8_t *clip_mask,
                           float alpha, bp_blend_mode bm, int num_threads) {
    bp_surface t = {c->w, c->h, c->rgba, false, NULL, c->muestras};
    const size_t n = c->bordes.n;
    float *a = (float *)malloc(n * sizeof(float) + 1u);
    bp_rs_memoria b = c->bordes;
    b.v = (bp_rs_pieza *)malloc(n * sizeof(*b.v) + 1u);
    if (!a || !b.v) b.n = 0; /* sin memoria, sin suavizar */
    else memcpy(b.v, c->bordes.v, n * sizeof(*b.v));
    for (size_t i = 0; i < b.n; i++) a[i] = c->rgba[4 * (size_t)b.v[i].i + 3];
    const size_t hay = b.n;
    bp_form_componer(surf, &t, 0, 0, &b, quien, smask_lum, clip_mask, alpha, bm, num_threads);
    for (size_t i = hay; i-- > 0;) c->rgba[4 * (size_t)c->bordes.v[i].i + 3] = a[i];
    free(a);
}

/* En kripta_lienzo_grabar.inc. */
static struct bp_bg1_lienzo *bp_ld_suelto_abrir(bp_doc *doc, const bp_surface *dst, int w, int h, float muestras, int num_threads, int depth);
static bp_surface *bp_ld_suelto_surf(struct bp_bg1_lienzo *c);
static bool bp_ld_suelto_cerrar(struct bp_bg1_lienzo *c, bp_surface *dst, int x0, int y0, bool bordes, const bp_recorte *rec, const float *lum,
                                const uint8_t *clip, float alpha, bp_blend_mode bm, int num_threads);
static void bp_ld_suelto_liberar(struct bp_bg1_lienzo *c);
static struct bp_bg1_lienzo *bp_ld_textura_abrir(bp_doc *doc, const bp_surface *textura, size_t contenido, int num_threads, int prof);
static bool bp_ld_textura_cerrar(struct bp_bg1_lienzo *c);

/* Lo que se pinta en la textura en curso de este hilo, rgba (kripta_formulario_pintado.inc). */
typedef struct bp_pintado {
    const float *rgba;
    int caja[4];
    int vistos; /* los Do de formulario de su contenido que han llegado a ella */
    int nivel;  /* la profundidad de su contenido: los de dentro de otro formulario o de un patrón no cuentan */
    bool todo;  /* no se sabe: puede ser toda */
} bp_pintado;
static _Thread_local bp_pintado *bp_pintado_tls;
static bool bp_pintado_leer(bp_doc *doc, bp_arena *arena, const bp_val *res, const uint8_t *d, size_t n, bp_mat base, int w, int h,
                            int caja[4], int *formularios);

static bp_pintado *bp_pintado_en(const bp_surface *surf) {
    return bp_pintado_tls && bp_pintado_tls->rgba == surf->rgba ? bp_pintado_tls : NULL;
}

/* Un formulario compuesto en ella solo ha tocado c; todo, lo que se sabía antes de él. */
static void bp_pintado_sumar(bp_pintado *p, bool todo, const int c[4]) {
    p->todo = todo;
    if (c[0] >= c[2] || c[1] >= c[3]) return;
    if (c[0] < p->caja[0]) p->caja[0] = c[0];
    if (c[1] < p->caja[1]) p->caja[1] = c[1];
    if (c[2] > p->caja[2]) p->caja[2] = c[2];
    if (c[3] > p->caja[3]) p->caja[3] = c[3];
}

static void bp_form_xobject_dibujar(bp_doc *doc, bp_arena *arena, const bp_val *form_stm,
                                    const bp_val *parent_res, bp_mat ctm,
                                    const float *smask_lum, const uint8_t *clip_mask,
                                    float alpha, bp_blend_mode bm,
                                    bp_surface *surf, int num_threads, int depth,
                                    bool allow_cache) {
    const bp_her_quien *quien = bp_her_do;
    bp_her_do = NULL;
    const bool hoja = quien && quien->hoja && !quien->capa && allow_cache && !bp_form_de_varias;
    bp_pintado *const en = bp_pintado_en(surf);
    if (!form_stm || form_stm->type != BP_VAL_STREAM) return;
    bp_form_entrar(depth, form_stm->u.stream.obj_num);
    if (depth >= BP_FORM_NIVELES) {
        bp_form_cortar(doc);
        bp_cortar(doc);
        return;
    }
    bp_val *fdict = form_stm->u.stream.dict;

    /* Antes de cobrar el grupo: la textura que lo sustituye cuando ya no cabe en el presupuesto es solo de esta página. */
    bp_form_antes antes = bp_form_empezar();
    double raw_bbox[4] = {0.0, 0.0, 1000.0, 1000.0};
    bp_val *bbox_val = bp_dict_get_resolved(doc, arena, fdict, "BBox");
    if (bbox_val) bp_read_rect(doc, arena, bbox_val, raw_bbox);
    double bx0 = raw_bbox[0] < raw_bbox[2] ? raw_bbox[0] : raw_bbox[2];
    double bx1 = raw_bbox[0] > raw_bbox[2] ? raw_bbox[0] : raw_bbox[2];
    double by0 = raw_bbox[1] < raw_bbox[3] ? raw_bbox[1] : raw_bbox[3];
    double by1 = raw_bbox[1] > raw_bbox[3] ? raw_bbox[1] : raw_bbox[3];
    double bw = bx1 - bx0;
    double bh = by1 - by0;
    if (bw <= 1e-9 || bh <= 1e-9) return;

    bp_mat form_matrix = bp_mat_identity();
    bp_val *mat_val = bp_dict_get_resolved(doc, arena, fdict, "Matrix");
    if (mat_val) bp_read_matrix(doc, arena, mat_val, &form_matrix);

    bp_mat form_ctm = bp_vt_mul(form_matrix, ctm, false);
    double edge_w = hypot(form_ctm.a * bw, form_ctm.b * bw);
    double edge_h = hypot(form_ctm.c * bh, form_ctm.d * bh);
    if (edge_w <= 0.0 || edge_h <= 0.0) return;
    if (depth > 8 && edge_w < 0.05 && edge_h < 0.05) {
        bp_cortar(doc);
        return;
    }

    /* Exact viewport culling: a Form XObject is clipped to its /BBox per ISO 32000-2,
     * so if its transformed /BBox misses [0, surf->w] x [0, surf->h] it contributes nothing. */
    double cx[4] = {bx0, bx1, bx0, bx1};
    double cy[4] = {by0, by0, by1, by1};
    double sx0 = 1e30, sy0 = 1e30, sx1 = -1e30, sy1 = -1e30;
    for (int i = 0; i < 4; i++) {
        double px, py;
        bp_mat_apply(form_ctm, cx[i], cy[i], &px, &py);
        if (px < sx0) sx0 = px;
        if (px > sx1) sx1 = px;
        if (py < sy0) sy0 = py;
        if (py > sy1) sy1 = py;
    }
    if ((sx1 < -1.0 || sx0 > (double)surf->w + 1.0 || sy1 < -1.0 || sy0 > (double)surf->h + 1.0) &&
        !bp_fj_dentro(surf, ((const double[4]){sx0, sy0, sx1, sy1}))) return;
    const bool en_todo = en && en->todo;
    if (en) en->todo = true; /* si no acaba componiendo su textura */
    int entera[4]; /* desde aquí, lo que se decide por el tamaño de la superficie, con el de la página */
    const bool ventana = bp_vt_entera(surf, entera);
    if (ventana && bp_vt_en_tramo) bp_vt_anotar(bp_vt_empieza(surf, entera, sy0));
    const int ent_w = entera[2], ent_h = entera[3];

    const bp_val *form_res = bp_dict_get_resolved(doc, arena, fdict, "Resources");
    const bool propios = form_res && form_res->type == BP_VAL_DICT;
    if (!propios) form_res = parent_res;
    int grupo = quien && quien->capa ? 0 : bp_grupo_modo(doc, arena, form_stm, form_res);
    /* bp_rs_sin_imagenes: sus imágenes, como en el otro. */
    if ((grupo & BP_GRUPO_KNOCKOUT) && bp_rs_sin_imagenes && !(surf->muestras > 0.0f) &&
        bp_form_sobra_k(doc, form_stm, quien ? quien->gs : NULL, fmax(edge_w, edge_h))) {
        grupo &= ~BP_GRUPO_KNOCKOUT;
    }
    static _Thread_local bool ya; /* es la llamada de aquí abajo */
    /* Igual con cupo para el grupo que sin él: sin él, lo suyo va sin juntas, pero lo de los formularios de dentro sí las lleva. Al acabar,
     * todo como estaba. */
    if (((grupo & BP_GRUPO_KNOCKOUT) || bp_jt_sin_cupo) && !ya) {
        const bool sin_imagenes = bp_rs_sin_imagenes, sin_cupo = bp_jt_sin_cupo;
        bp_rs_sin_imagenes = sin_imagenes || (grupo & BP_GRUPO_KNOCKOUT);
        bp_jt_sin_cupo = false;
        ya = true;
        bp_her_do = quien;
        bp_form_xobject_dibujar(doc, arena, form_stm, parent_res, ctm, smask_lum, clip_mask, alpha, bm, surf, num_threads, depth, allow_cache);
        ya = false;
        bp_rs_sin_imagenes = sin_imagenes;
        bp_jt_sin_cupo = sin_cupo;
        return;
    }
    ya = false;
    bp_herencia her_datos;
    const bp_herencia *her = bp_heredar(doc, arena, form_stm, form_ctm, quien, &her_datos);

    const double caja[4] = {bx0, by0, bx1, by1};
    double holgura = BP_FORM_HOLGURA; /* con en_sobre */
#if defined(KRIPTA_FIJO_FRANJAS)
    if (bp_fj_sin_pixeles(surf, bp_fj_r && bp_fj_r->depth == depth)) return; /* solo se graba a su profundidad */
    if (BP_FJ_GRABA(depth) && !bp_fj_r->ok) return; /* ya descartada */
    if (depth == 0 && bp_mom_pagina.toca && bp_mom_pagina.num == form_stm->u.stream.obj_num && !(surf->muestras > 0.0f)) {
        if (BP_FJ_GRABA(depth)) bp_fj_r->ok = false; /* no se graba: K0 */
        else bp_mom_pintar(doc, bp_mom_pagina.toca, smask_lum, clip_mask, alpha, bm, surf, num_threads);
        return;
    }
    if (BP_FJ_GRABA(depth) && (clip_mask || grupo)) { bp_fj_r->ok = false; return; } /* FRANJAS: con recorte o con un grupo no aislado o knockout, K0 */
    if (BP_FJ_GRABA(depth)) { /* con una textura para todos sus objetos y sin heredar nada, según su ficha: her puede llevar de más */
        const bp_gstate *g = quien ? quien->gs : NULL;
        unsigned usa = 0;
        bp_fj_r->densa = bp_fj_r->densas && allow_cache && !(g && (quien->capa || g->sin_color || g->alfa_forma)) &&
                         bp_fj_sencillo(doc, form_stm, &usa) && !(g && (bp_her_distinto(g) & usa));
        if (bp_fj_r->densa) {
            her = NULL;
            holgura = BP_FORM_HOLGURA_DENSA;
        }
    }
    if (grupo && bp_fj_compone(doc, arena, form_stm, form_res)) {
        /* Sobre la página, con fondo o sin él, se sobremuestrea: lo que haya debajo no lo decide, porque en esta ventana puede
         * faltar. La textura de otro formulario lo abarca entero. */
        if (surf->muestras > 0.0f) {
            grupo = bp_grupo_sin_fondo(surf, sx0, sy0, sx1, sy1, grupo);
        } else if (grupo == BP_GRUPO_NO_AISLADO && allow_cache && !bp_ko_debajo(surf) &&
                   bp_form_sobre_pagina(doc, arena, form_stm, form_res, form_ctm, caja, sx0, sy0, sx1, sy1, her, true,
                                        smask_lum, clip_mask, alpha, bm, surf, num_threads, depth)) {
            return;
        }
    }
#endif
    const int num_cache = her && !her->guardable ? 0 : form_stm->u.stream.obj_num;
    const uint8_t *clave = her ? her->clave : NULL;
    const int n_clave = her ? her->n : 0;
    /* Con recorte, la máscara del compositor es smask_lum × clip_mask (bp_form_lum_caja). */
    float *combined_lum = NULL;
    const float *eff_lum = smask_lum;

    if (grupo) {
        bp_her_semilla = her;
        bool hecho = bp_grupo_pintar(doc, arena, form_stm, form_res, form_ctm, caja, sx0, sy0, sx1, sy1,
                                     quien, smask_lum, clip_mask, alpha, bm, surf, num_threads, depth, grupo);
        bp_her_semilla = NULL;
        if (hecho) return;
        bp_mg_libro.mal = true;
        if (grupo & BP_GRUPO_KNOCKOUT) bp_jt_sin_cupo = true;
    }

    int max_dim = ent_w > ent_h ? ent_w : ent_h;
    if (max_dim < 64) max_dim = 64;
    if (max_dim < BP_FJ_LADO(depth)) max_dim = BP_FJ_LADO(depth);

    /* Whenever the projected form exceeds the 512px cache tier (or the target surface / tight budget),
     * render directly into the viewport-clipped sub-rectangle [ix0..ix1] x [iy0..iy1].
     * This preserves exact 1:1 native pixel sharpness at any zoom level (no half-res downscale blur)
     * and avoids allocating or rasterizing offscreen pixels or uncacheable >4 MiB temporary buffers. */
    bool tight_crop_to_surf = (doc->mem_budget_bytes > 0 &&
                               doc->mem_budget_bytes <= 80u * 1024u * 1024u &&
                               edge_w * edge_h > (double)ent_w * (double)ent_h * 1.15 &&
                               edge_w * edge_h > 256.0 * 256.0);
    double cache_tier_max = bp_form_tope_textura(doc);
    /* La textura lleva al menos BP_FORM_MUESTRAS muestras por píxel de la página en cada eje: sobre la página se
     * sobremuestrea; sobre la textura de otro formulario, que ya las tiene, basta un texel por píxel suyo. Si así no
     * cabe en el tramo de la caché, se dibuja directo, a la densidad de la superficie y sin remuestrear; también si es
     * del tamaño de la página y solo suyo, que una textura de 8 bits redondearía dos veces. Eso, la primera vez en la
     * página: las siguientes, por una textura con las muestras que quepan (en una cadena de formularios así, cada nivel
     * puede dibujar varias veces el siguiente, y sin textura el trabajo crece en exponencial).
     * Antes que nada, si funde otros formularios, sobremuestreado (en_sobre: esto es uno de esos otros). */
    const int obj_num = form_stm->u.stream.obj_num;
    const double dens = surf->muestras > 0.0f ? (double)surf->muestras : 1.0;
    const bool en_sobre = dens > BP_FORM_MUESTRAS;
    /* La textura de uno de esos otros, si pasa del tope de las demás, lleva más de 2 · BP_FORM_MUESTRAS por píxel: lo que
     * se coloca en ella tiene las que hacen falta con el tope de siempre. */
    const bool en_grande = surf->muestras > 0.0f && !en_sobre && max_dim > 1024;
    const bool del_tamano = !en_sobre && !en_grande && fabs(edge_w - (double)ent_w) <= 1.5 && fabs(edge_h - (double)ent_h) <= 1.5;
    if (en_sobre) cache_tier_max = BP_FORM_SOBRE_LADO + 0.5;
    const double sobre = en_sobre ? holgura
                         : dens < BP_FORM_MUESTRAS && !del_tamano ? BP_FORM_MUESTRAS / dens : 1.0;
    const double mayor = fmax(edge_w, edge_h);
    const double minimo = en_sobre ? 1.0 : sobre; /* la holgura, si cabe */
    const bool is_full_identity = del_tamano && (size_t)ent_w * (size_t)ent_h <= 512u * 512u;
    const bool conviene_directo = (mayor * minimo > cache_tier_max && !en_grande) ||
                                  (del_tamano && !(surf->muestras > 0.0f) && !bp_form_de_varias);
    const bool en_textura = surf->muestras > 0.0f;
    if (!en_textura) bp_memo_olvidar();
    /* Va por un camino u otro según lo que ya haya salido en la página, y deja dicho que ha salido. */
    const bool primera = !bp_memo_mirar(obj_num, en_textura && conviene_directo);
#if defined(KRIPTA_FIJO_FRANJAS)
    if (ventana && primera && del_tamano && !conviene_directo && bp_vt_llena(caja, form_ctm, entera) != BP_FORM_IGUAL) bp_vt_mover(obj_num);
    if (!(surf->muestras > 0.0f) && allow_cache && obj_num > 0 && !(her && her->capa) && !bp_form_ya_directo(obj_num)) {
        if (bp_form_sobre_pagina(doc, arena, form_stm, form_res, form_ctm, caja, sx0, sy0, sx1, sy1, her, false, smask_lum,
                                 clip_mask, alpha, bm, surf, num_threads, depth)) {
            bp_mg_libro.mal = true;
            return;
        }
        if (!conviene_directo) bp_form_marcar_directo(obj_num); /* irá siempre por su textura: no se vuelve a intentar */
    }
#endif
    const double caja_form[4] = {bx0, by0, bx1, by1};
    /* La textura de uno que llena la página tiene un téxel por píxel: en una ventana, lo mismo es dibujar solo su trozo. Unas cuantas
     * veces: si se pintan unos dentro de otros, sin textura el trabajo crece en exponencial. Girado no es lo mismo, que las
     * subfilas de la textura van por el otro eje: como la página. */
    const int en_entera = ventana ? bp_vt_llena(caja_form, form_ctm, entera) : BP_FORM_OTRO;
    const bool a_trozos = en_entera == BP_FORM_IGUAL && bp_vt_trozos < BP_VT_TROZOS;
    const bool otro_trozo = a_trozos && !primera;
    if (otro_trozo) bp_vt_trozos++;
    const int movido = otro_trozo ? bp_vt_movido(obj_num) : -1; /* no se graba: va con otro estado */
    const bool como_movido = movido >= 0 && movido < bp_form_n_directos;
    const bool sin_textura = (mayor > cache_tier_max && !is_full_identity && !en_grande) ||
                             mayor > (double)max_dim + 1.5 || tight_crop_to_surf;
    const bool acotada = sin_textura && !en_sobre && bp_memo_repetidos(en_textura);
    /* Cada capa se muestrea igual en todas las apariciones que caben. Si los recortes de dos copias
     * no se solapan, da igual el orden en que se pinten. */
    const bool por_textura = her && her->capa && !sin_textura;
    /* Sin caché solo vienen los grupos de máscaras suaves grandes. Donde la textura lleva más muestras que píxeles: lo que alguna vez va
     * directo depende de lo que ya ha salido, y en una ventana puede no ser lo mismo. */
    double lados[4];
    const bool foto = !allow_cache && !en_textura && !her && !conviene_directo && !sin_textura && !del_tamano &&
                      bp_form_una_foto(doc, arena, form_stm, form_res, form_ctm, lados);
    const bool dos = !primera && conviene_directo && !por_textura && !sin_textura && !del_tamano && !en_textura && quien &&
                     bp_form_dos_directas(doc, arena, parent_res, obj_num, mayor, cache_tier_max);
    if (dos) bp_form_marcar_otra(obj_num);
    /* Directo por su tamaño, haya salido ya o no, y sin pagar por haber salido. */
    if (!sin_textura || acotada || en_textura || (her && her->cobrar)) bp_mg_libro.mal = true;
    if (a_trozos || (sin_textura && !acotada) || (conviene_directo && !por_textura && (dos || !bp_form_ya_directo(obj_num))) || (hoja && !por_textura && !del_tamano) || foto) {
        int ix0 = (int)floor(bp_clampd(sx0, -2.0, surf->w + 2.0)) - 1;
        int iy0 = (int)floor(bp_clampd(sy0, -2.0, surf->h + 2.0)) - 1;
        int ix1 = (int)ceil(bp_clampd(sx1, -2.0, surf->w + 2.0)) + 1;
        int iy1 = (int)ceil(bp_clampd(sy1, -2.0, surf->h + 2.0)) + 1;
        if (ix0 < 0) ix0 = 0;
        if (iy0 < 0) iy0 = 0;
        if (ix1 > surf->w) ix1 = surf->w;
        if (iy1 > surf->h) iy1 = surf->h;
        int tw = ix1 - ix0;
        int th = iy1 - iy0;
#if defined(KRIPTA_FIJO_FRANJAS)
        if (BP_FJ_GRABA(depth)) {
            /* FRANJAS: ruta ajustada, K0. Si el Do es para la lista de dibujo (LD1), el formulario pasa a ser un
             * lienzo hijo (sin superficie que componer, K0 no pinta nada). */
            bp_fj_rec *R = bp_fj_r;
            R->ok = false;
            R->hoja = hoja && !her;
            R->cobrar = her && her->cobrar && !primera;
            if (R->capturar && !eff_lum && !(her && her->capa) && !como_movido) {
                bp_her_semilla = her;
                R->capturado = tw <= 0 || th <= 0 ||
                               R->capturar(R, doc, arena, form_stm, form_res, form_ctm, caja, ix0, iy0, tw, th, alpha, bm, quien,
                                           num_threads, depth);
                bp_her_semilla = NULL;
            }
            if (otro_trozo && !R->capturado) bp_vt_trozos--; /* K0 vuelve a pasar por aquí */
            free(combined_lum);
            return;
        }
#endif
        size_t flen = 0;
        uint8_t *fdata = tw > 0 && th > 0 ? bp_sitio_leer(doc, arena, form_stm, her, &flen) : NULL;
        if (flen > 0) { /* sin contenido no hay nada que componer */
            /* La foto, con un píxel más donde la corta surf: su orilla puede estar ahí, y toma la muestra de al lado. */
            const int visto[4] = {ix0, iy0, ix1, iy1};
            if (foto) {
                ix0 -= ix0 == 0;
                iy0 -= iy0 == 0;
                tw = ix1 + (ix1 == surf->w) - ix0;
                th = iy1 + (iy1 == surf->h) - iy0;
            }
            size_t sz = (size_t)tw * (size_t)th * 4u;
            const float muestras = hoja && !her ? BP_MUESTRAS_HOJA : surf->muestras;
            struct bp_bg1_lienzo *suelto = foto || (her && her->capa) ? NULL : bp_ld_suelto_abrir(doc, surf, tw, th, muestras, num_threads, depth);
            float *tmp_rgba = suelto ? NULL : (float *)bp_calloc_grande(sz, sizeof(float));
            if (suelto || tmp_rgba) {
                bp_surface propia = {tw, th, tmp_rgba, false, NULL, muestras}, *tmp = suelto ? bp_ld_suelto_surf(suelto) : &propia;
                /* las filas de tmp que caen en las que cuentan de surf */
                const bp_filas_utiles fuera = bp_utiles;
                int f0 = iy0, f1 = iy1;
                bp_utiles_de(surf, &f0, &f1);
                f0 -= iy0;
                f1 = f1 > f0 + iy0 ? f1 - iy0 : f0;
                bp_mat sub_ctm = form_ctm;
                sub_ctm.e -= (double)ix0;
                sub_ctm.f -= (double)iy0;
                bp_rs_memoria bordes = {.en_sitio = true, .x0 = ix0, .y0 = iy0, .bbox = caja, .bbox_ctm = sub_ctm};
                const int directos = bp_form_n_directos, repetidos = bp_form_n_repetidos;
                int *const antes_de = como_movido ? (int *)malloc(sizeof(bp_form_directos)) : NULL;
                if (antes_de) { /* como la copia movida (bp_vt_movidos) */
                    bp_mg_libro.mal = true;
                    memcpy(antes_de, bp_form_directos, sizeof(bp_form_directos));
                    bp_form_n_directos = movido;
                } else {
                    bp_memo_marcar(obj_num, en_textura);
                }
                if (her && her->cobrar && !primera) bp_her_cobrar(BP_HER_COSTE(flen), (double)tw * th);
                const int alto = bp_form_alto;
                bp_form_alto = 0;
                bp_her_semilla = her;
                bp_rs_prestada = &bordes;
                if (f1 - f0 < th && bp_rs_pocas(doc, fdata, flen)) bp_utiles = (bp_filas_utiles){tmp->rgba, tw, th, f0, f1};
                bp_sitio_grupo(doc, arena, form_stm, fdata, flen, form_res, sub_ctm, tmp, surf, ix0, iy0, num_threads, depth + 1);
                bp_utiles = fuera;
                bp_rs_prestada = NULL;
                if (antes_de) {
                    memcpy(bp_form_directos, antes_de, sizeof(bp_form_directos));
                    bp_form_n_directos = directos;
                    bp_form_n_repetidos = repetidos;
                    free(antes_de);
                    bp_memo_marcar(obj_num, en_textura);
                }
                bp_form_alto++;
                bp_form_subir_alto(alto);
                bp_recorte rec;
                double borde[4];
                memcpy(borde, caja, sizeof(borde));
                if (bordes.imagen && quien) bp_ib_ensanchar_bbox(quien->gs, &bordes, surf, borde);
                bp_mat borde_ctm = sub_ctm;
                if (foto) { /* a lo que se ve de ella: sus lados y los de la /BBox suelen ser los mismos, y contarían dos veces */
                    const double suya[4] = {sx0, sy0, sx1, sy1};
                    for (int i = 0; i < 4; i++) {
                        const double org = i & 1 ? iy0 : ix0;
                        borde[i] = (i < 2 ? fmax(lados[i], suya[i]) : fmin(lados[i], suya[i])) - org;
                        lados[i] -= org;
                    }
                    bp_form_foto_orilla(tmp, lados);
                    borde_ctm = bp_mat_identity();
                }
                const bool recorta = bp_recorte_de_caja(borde, borde_ctm, tw, th, &rec);
                if (recorta) rec.junto = hoja && !her; /* lo que hereda, una opacidad por ejemplo, puede cruzar la caja sin ser opaco */
                if (suelto && bp_ld_suelto_cerrar(suelto, surf, ix0, iy0, bordes.imagen || bordes.n > 0, recorta ? &rec : NULL, smask_lum,
                                                  clip_mask, alpha, bm, num_threads)) {
                    bp_rs_memoria_soltar(&bordes);
                } else {
                    if (recorta) bp_recorte_filas(tmp, &rec, 0, tw, f0, f1);
                    if (foto) {
                        bp_form_foto_cortar(tmp, (const int[4]){visto[0] - ix0, visto[1] - iy0, visto[2] - ix0, visto[3] - iy0});
                        ix0 = visto[0];
                        iy0 = visto[1];
                        bordes.n = 0; /* recta y sin recortes dentro: no los hay */
                    }
                    bp_form_componer(surf, tmp, ix0, iy0, &bordes, quien, smask_lum, clip_mask, alpha, bm, num_threads);
                }
                if (suelto) bp_ld_suelto_liberar(suelto);
                free(tmp_rgba);
            } else {
                bp_pintura_perdida();
            }
        }
        free(fdata);
        free(combined_lum);
        return;
    }

    /* Quantize cache size (cw, ch) preserving aspect ratio, >= 64 on major axis; region: lo que abarca la textura en el
     * espacio del formulario, su /BBox o, si llena el lienzo, el lienzo (con el sobremuestreo de arriba). */
    double region[4];
    double mtex = dens;
    int cw, ch;
    bp_mat ent_ctm = form_ctm;
    ent_ctm.e -= entera[0];
    ent_ctm.f -= entera[1];
    int llena = bp_form_llena_lienzo(caja_form, ent_ctm, ent_w, ent_h, region, &cw, &ch);
    if (en_sobre || en_grande || acotada || (ventana && llena == BP_FORM_IGUAL)) { /* su textura no es la del lienzo */
        llena = BP_FORM_OTRO;
        memcpy(region, caja_form, sizeof(region));
    }
    const bool is_identity = llena == BP_FORM_IGUAL;
    if (llena != BP_FORM_OTRO) {
        bw = region[2] - region[0];
        bh = region[3] - region[1];
    } else if (del_tamano && !acotada) {
        cw = ent_w;
        ch = ent_h;
    } else {
        double major = edge_w >= edge_h ? edge_w : edge_h;
        int B;
        if (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 96u * 1024u * 1024u && major > 512.0) {
            B = (int)ceil(major);
            const int tope = !ventana || !acotada ? max_dim : surf->w > surf->h ? surf->w : surf->h; /* no se guarda: se rehace cada vez */
            if (B > tope) B = tope;
        } else {
            B = bp_tex_lado(major * sobre, sobre > 1.0 || en_grande || acotada ? (int)cache_tier_max : max_dim);
        }
        mtex = en_grande ? dens : dens * (double)B / major;
        if (edge_w >= edge_h) {
            cw = B;
            ch = (int)(B * (edge_h / edge_w) + 0.5);
            if (ch < 1) ch = 1;
        } else {
            ch = B;
            cw = (int)(B * (edge_w / edge_h) + 0.5);
            if (cw < 1) cw = 1;
        }
    }

    bp_mat px_to_bbox = {
        bw / (double)cw, 0.0,
        0.0, -bh / (double)ch,
        region[0], region[3]
    };
    bp_mat src_to_dst = bp_mat_mul(px_to_bbox, form_ctm);

    /* Lo que ven los hijos (y la clave de la caché): con BP_FORM_MUESTRAS o más, ya no se sobremuestrea. */
    /* Dentro de otra textura, dos copias con el mismo tamaño entero y la misma región pueden diferir
     * en la última cifra de la escala por el redondeo de sus matrices. Al llegar al tope de muestras
     * se usa la tolerancia de bp_form_misma_region. Se normaliza antes de dibujar a los hijos, para
     * que el contenido de la textura tampoco dependa de qué copia se encuentre primero. */
    if (surf->muestras > 0.0f && mtex >= BP_FORM_MUESTRAS * (1.0 - 1e-6)) mtex = BP_FORM_MUESTRAS;
    const float muestras = mtex >= BP_FORM_MUESTRAS ? (float)BP_FORM_MUESTRAS : (float)mtex;
    int recursos = bp_form_recursos(propios, parent_res);
    antes.rt = bp_rt_cupo.pintura;
    const int64_t trabajo_antes = bp_cupo.trabajo;
    /* A su tamaño y hasta BP_FORM_REPETICIONES en la página, si tiene bordes de recortes se compone con ellos y no se
     * guarda: con la textura, dos formularios contiguos dejarían ver lo de debajo en la junta. Otra copia de ese tamaño, un poco
     * movida, sí guarda la suya: aquí no vale, o el dibujo cambiaría con lo que se haya dibujado antes. Si el
     * Do es para la lista de dibujo, igual, y se compone ya; con una máscara suave, que está grabada, va por K0 antes de dibujar nada. En las
     * demás grabaciones de la página no se puede: K0, o saldría distinto con varios hilos que con uno. */
    const bool graba = BP_FJ_GRABA(depth);
    const bool quiza = is_identity && !(her && her->capa) && !(graba && en_textura) && !bp_memo_repetidos(en_textura);
    const bool en_lista = BP_FJ_LISTA(depth), con_bordes = quiza && (en_lista || !graba);
    const bp_form_cuenta cuenta = bp_form_cuenta_abrir();
    bp_form_falta falta;
    /* Si no se va a guardar, tampoco se busca (como la máscara alineada de bp_render_smask_lum_g): la guardada está cuantizada a u8 y esta
     * no, y que siga en la caché depende de lo dibujado antes y del número de hilos. */
    uint8_t *cached_u8 = bp_form_cache_lookup(doc, allow_cache ? num_cache : 0, recursos, cw, ch, muestras, region, clave, n_clave,
                                              !quiza ? 0 : en_textura ? 2 : 1, &falta);
    if (graba && quiza && (!en_lista || smask_lum) && !cached_u8) { /* FRANJAS: con sus bordes, si los tiene, K0 */
        BP_FJ_DESCARTAR();
        if (falta.id) free(falta.memo.lista);
        free(combined_lum);
        return;
    }
    if (con_bordes && en_textura && !cached_u8 && !graba && (!falta.id || !falta.repetir || falta.bordes)) {
        bp_fb_copia *c = bp_fb_buscar(doc, falta.bordes ? falta.id : 0, num_cache, recursos, cw, ch, muestras, region, clave, n_clave, depth);
        if (c) {
            if (falta.bordes) bp_memo_usar(&falta.memo);
            bp_form_reponer(NULL, &cuenta, &falta);
            bp_form_subir_alto(c->alto);
            if (primera == !bp_form_ya_directo(obj_num)) bp_memo_marcar(obj_num, en_textura);
            bp_fb_componer(surf, c, quien, smask_lum, clip_mask, alpha, bm, num_threads);
            return;
        }
    }
    bp_memo_estado *ahora = falta.id && falta.repetir ? bp_memo_repetir(&falta.memo) : NULL;
    const int alto = bp_form_alto;
    const bool hecha = !cached_u8;
    if (hecha) bp_form_alto = 0;
    /* Lo que se herede desde aquí es de esta textura (kripta_herencia_cuenta.inc). */
    bp_her_pago pago = {num_cache, recursos, cw, ch, bp_form_contexto(), muestras, {region[0], region[1], region[2], region[3]}, 0, 0, 0, 0, 0};
    if (hecha) pago.clave = bp_hc_resumen(clave, n_clave);
    const bool abierta = hecha && bp_hc_abrir(&pago);
    bp_hc_cierre cierre = {NULL, -1, true};
    antes.orden = bp_memo_orden(); /* lo que se ha mirado de él mismo es de quien lo lleva dentro */
    float *temp_f32 = NULL;
    bool owns_u8 = false;
    bool is_premul = true;
    int pintada[4] = {0, 0, cw, ch};
    bool poco = false; /* la textura, transparente fuera de pintada */

    const bool en_densa = bp_fj_en_densa;
    int aplazada = 0; /* no 0: la textura se dibuja al acabar de grabar (bp_fj_resolver) */
#if defined(KRIPTA_FIJO_FRANJAS)
    if (BP_FJ_GRABA(depth) && bp_fj_r->densa) bp_fj_en_densa = true;
    /* FRANJAS: la misma textura u8 que el bloque de abajo, por franjas y sin superficie float completa;
     * NULL si el contenido no es solo q Q cm gs Do de formularios o algo no encaja: entonces, K0. */
    if (!cached_u8 && allow_cache && num_cache > 0 && !(her && her->capa) &&
        (size_t)cw * (size_t)ch * 4u <= BP_FORM_CACHE_MAX_ENTRY_BYTES) {
        bp_mat fj_base = {
            (double)cw / bw, 0.0,
            0.0, -(double)ch / bh,
            -region[0] * (double)cw / bw, region[3] * (double)ch / bh
        };
        const bp_hc_estado sin_franjas = bp_hc_ahora();
        bp_her_semilla = her;
        uint8_t *fj_u8 = bp_fj_franjas(doc, arena, form_stm, form_res, fj_base, cw, ch, muestras,
                                       num_threads, depth + 1, pintada, &poco);
        bp_her_semilla = NULL;
        if (!fj_u8) {
            bp_hc_volver(&sin_franjas);
        } else {
            if (abierta) cierre = bp_hc_cerrar(recursos);
            cached_u8 = bp_form_guardar(doc, &falta, ahora != NULL, num_cache, recursos, cw, ch, muestras, region, clave, n_clave,
                                        antes, fj_u8, true, 0, &cierre, &owns_u8);
            if (!owns_u8 && !ahora) bp_form_apuntar(doc, cached_u8, &cuenta);
        }
    }
    if (!cached_u8 && !ahora && her && her->capa && !bp_ko_solo_forma() && allow_cache && num_threads > 1 && BP_FJ_GRABA(depth) && bp_fj_r->aplaza) {
        aplazada = bp_fj_aplazar(doc, arena, bp_fj_r, form_stm, form_res, num_cache, recursos, cw, ch, muestras, region, her,
                                 depth);
        if (aplazada && abierta) cierre = bp_hc_cerrar(bp_fj_aplazada_recursos(bp_fj_r, aplazada));
    }
#endif
    if (cached_u8 || aplazada) bp_fj_en_densa = en_densa;
    if (!cached_u8 && !aplazada) {
        size_t fpx = (size_t)cw * (size_t)ch;
        if (her && her->cobrar) bp_her_cobrar(BP_HER_COSTE(0), (double)fpx);
        float *frgba = bp_ceros_tomar(fpx * 4u);
        if (!frgba) {
            bp_pintura_perdida();
            if (abierta) cierre = bp_hc_cerrar(recursos);
            bp_hc_tirar(&cierre);
            bp_form_reponer(ahora, &cuenta, &falta);
            bp_form_subir_alto(alto);
            bp_fj_en_densa = en_densa;
            free(combined_lum);
            return;
        }
        bp_surface fsurf = {cw, ch, frgba, false, NULL, muestras};
        bp_mat f_base = {
            (double)cw / bw, 0.0,
            0.0, -(double)ch / bh,
            -region[0] * (double)cw / bw, region[3] * (double)ch / bh
        };
        bp_pintado aqui = {frgba, {0, 0, cw, ch}, 0, depth + 1, true}, *const fuera_de = bp_pintado_tls;
        bp_rs_memoria bordes = {.en_sitio = con_bordes};
        int sin_bordes = con_bordes;
        size_t flen = 0;
        uint8_t *fdata = bp_her_contenido(doc, arena, form_stm, &flen);
        if (fdata && flen > 0) {
            if (her && her->cobrar) bp_her_cobrar(BP_HER_COSTE(flen), 0.0);
            const bp_vt_cajas cajas = bp_vt_aparte(&fsurf);
            if (!(her && her->capa < 0) ||
                !bp_capas_dibujar(doc, arena, fdata, flen, form_res, f_base, her, bp_fj_objetos(doc, arena, form_stm),
                                  &fsurf, num_threads, depth + 1)) {
                const bool abre = bp_fb_abrir();
                int dentro = 0;
                aqui.todo = her || bp_tex_con_piramide(cw, ch) ||
                            !bp_pintado_leer(doc, arena, form_res, fdata, flen, f_base, cw, ch, aqui.caja, &dentro);
                bp_pintado_tls = &aqui;
                bp_her_semilla = her;
                bp_rs_prestada = &bordes;
                struct bp_bg1_lienzo *lista = bp_ld_textura_abrir(doc, &fsurf, flen, num_threads, depth + 1);
                bp_exec_content_stream(doc, arena, fdata, flen, form_res,
                                       f_base, lista ? bp_ld_suelto_surf(lista) : &fsurf, num_threads, depth + 1);
                if (lista) {
                    if (!bp_ld_textura_cerrar(lista)) allow_cache = false; /* a medias: esta página ya sale mal, y no vale para otra */
                    aqui.todo = true;
                }
                bp_rs_prestada = NULL;
                bp_pintado_tls = fuera_de;
                if (aqui.vistos != dentro) aqui.todo = true;
                if (abre) bp_fb_cerrar(doc);
                sin_bordes = bordes.imagen || bordes.fuera != 0 ? 0 : bordes.n == 0 ? 1 : bp_form_alto + 1 > BP_FORM_ALTO ? 2 : 0;
            }
            bp_vt_volver(&cajas);
            if (!memchr(fdata, '/', flen)) recursos = 0; /* no nombra ninguno: vale para todas las páginas */
        }
        free(fdata);
        bp_fj_en_densa = en_densa;
        if (abierta) cierre = bp_hc_cerrar(recursos);
        if (con_bordes && (bordes.n > 0 || bordes.imagen) && !(en_textura && sin_bordes == 2)) {
            bp_surface *destino = en_lista ? BP_FJ_ABRIR() : surf;
            bp_fb_copia *c = en_textura && !graba && (!ahora || falta.bordes) && allow_cache && num_cache > 0 && cierre.agotada < 0
                                 ? bp_fb_guardar(doc, falta.bordes ? falta.id : 0, num_cache, bp_form_recursos(propios, parent_res), cw, ch,
                                                 muestras, region, clave, n_clave, antes, &cuenta, trabajo_antes, frgba, &bordes, depth)
                                 : NULL;
            bp_hc_tirar(&cierre);
            bp_form_reponer(ahora, &cuenta, &falta);
            bp_form_alto++;
            bp_form_subir_alto(alto);
            if (primera == !bp_form_ya_directo(obj_num)) bp_memo_marcar(obj_num, en_textura);
            if (c) {
                bp_fb_componer(destino, c, quien, smask_lum, clip_mask, alpha, bm, num_threads);
                return;
            }
            bp_form_componer(destino, &fsurf, 0, 0, &bordes, quien, smask_lum, clip_mask, alpha, bm, num_threads);
            free(frgba);
            return;
        }
        bp_rs_memoria_soltar(&bordes);

        size_t u8_bytes = fpx * 4u;
        bool will_try_cache = (allow_cache && num_cache > 0 && u8_bytes <= BP_FORM_CACHE_MAX_ENTRY_BYTES);
        if (will_try_cache) {
            uint8_t *u8 = (uint8_t *)(aqui.todo ? malloc(bp_tex_bytes(cw, ch)) : calloc(bp_tex_bytes(cw, ch), 1));
            if (u8) {
#if defined(KRIPTA_P6_FM)
                bp_p6_arg pa = {NULL, frgba, NULL, u8, NULL};
                if (aqui.todo) bp_p6_mapa(BP_X86_FN(bp_p6_k_u8), &pa, fpx, num_threads);
                else bp_p6_mapa_caja(BP_X86_FN(bp_p6_k_u8), &pa, fpx, cw, aqui.caja, num_threads);
                memcpy(pintada, aqui.caja, sizeof(pintada));
                poco = !aqui.todo;
#else
                for (size_t i = 0; i < fpx; i++) {
                    float a = bp_clampf(frgba[i * 4u + 3u], 0.0f, 1.0f);
                    float pr = bp_clampf(frgba[i * 4u + 0u] * a, 0.0f, 1.0f);
                    float pg = bp_clampf(frgba[i * 4u + 1u] * a, 0.0f, 1.0f);
                    float pb = bp_clampf(frgba[i * 4u + 2u] * a, 0.0f, 1.0f);
                    u8[i * 4u + 0u] = (uint8_t)(pr * 255.0f + 0.5f);
                    u8[i * 4u + 1u] = (uint8_t)(pg * 255.0f + 0.5f);
                    u8[i * 4u + 2u] = (uint8_t)(pb * 255.0f + 0.5f);
                    u8[i * 4u + 3u] = (uint8_t)(a  * 255.0f + 0.5f);
                }
#endif
                if (aqui.todo) free(frgba);
                else bp_ceros_dejar(frgba, cw, ch, aqui.caja[0] < aqui.caja[2] ? aqui.caja : (const int[4]){0, 0, 0, 0});
                if (bp_tex_con_piramide(cw, ch)) bp_tex_piramide(u8, cw, ch);
                bp_tex_marcar(u8, cw, ch, aqui.todo ? NULL : aqui.caja);
                owns_u8 = con_bordes && bordes.fuera != 0; /* solo vale con estos recortes y en este sitio */
                cached_u8 = owns_u8 ? u8 : bp_form_guardar(doc, &falta, ahora != NULL, num_cache, recursos, cw, ch, muestras, region, clave,
                                                           n_clave, antes, u8, sin_bordes, bordes.fuera, &cierre, &owns_u8);
                if (!owns_u8 && !ahora) bp_form_apuntar(doc, cached_u8, &cuenta);
            } else {
                temp_f32 = frgba;
                is_premul = false;
            }
        } else if (!is_identity) {
#if defined(KRIPTA_P6)
            bp_p6_arg pa = {frgba, NULL, NULL, NULL, NULL};
            bp_p6_mapa(bp_p6_k_premul, &pa, fpx, num_threads);
#else
            for (size_t i = 0; i < fpx; i++) {
                float a = frgba[i * 4u + 3u];
                frgba[i * 4u + 0u] *= a;
                frgba[i * 4u + 1u] *= a;
                frgba[i * 4u + 2u] *= a;
            }
#endif
            temp_f32 = frgba;
        } else {
            temp_f32 = frgba;
            is_premul = false;
        }
    }
    bp_hc_tirar(&cierre);
    bp_form_reponer(ahora, &cuenta, &falta);
    if (hecha) bp_form_alto++;
    bp_form_subir_alto(alto);

    if (!poco && cached_u8 && !aplazada) poco = bp_tex_caja(cached_u8, cw, ch, pintada);
    int solo[4] = {0, 0, surf->w, surf->h};
    if (is_identity && (cw != surf->w || ch != surf->h)) poco = false;
    if (poco && is_identity) memcpy(solo, pintada, sizeof(solo));
    else if (poco && pintada[0] < pintada[2]) bp_textura_caja(src_to_dst, pintada, surf->w, surf->h, solo);
    else if (poco) solo[2] = 0;
#if defined(KRIPTA_FIJO_FRANJAS)
    if (BP_FJ_GRABA(depth)) { /* FRANJAS: se graba la composición (y se queda la textura) */
        bp_fj_grabar(doc, bp_fj_r, cw, ch, temp_f32, is_premul, cached_u8, owns_u8, aplazada, is_identity, src_to_dst,
                     eff_lum, alpha, bm, poco ? solo : NULL);
        free(combined_lum);
        return;
    }
#endif
    if (cached_u8 && !owns_u8) bp_cupo.trabajo = trabajo_antes; /* se queda guardada */
    bp_surface cached_surf = {cw, ch, temp_f32, is_premul, cached_u8, 0.0f};
    if (en) bp_pintado_sumar(en, en_todo || !poco, solo);
    if (poco && (solo[0] >= solo[2] || solo[1] >= solo[3])) { /* no se ve */
        if (owns_u8) free(cached_u8);
        else bp_form_cache_soltar(doc, cached_u8);
        free(combined_lum);
        return;
    }
    if (clip_mask) {
        /* bp_composite_surface_affine solo recorre la caja de las esquinas transformadas con un píxel de
         * margen; aquí, con tres, por si su redondeo difiere del de este cálculo. */
        int lx0 = 0, ly0 = 0, lx1 = surf->w, ly1 = surf->h;
        if (!is_identity && sx0 >= -1e9 && sy0 >= -1e9 && sx1 <= 1e9 && sy1 <= 1e9) { /* y no NaN */
            lx0 = (int)floor(sx0) - 3;
            ly0 = (int)floor(sy0) - 3;
            lx1 = (int)ceil(sx1) + 3;
            ly1 = (int)ceil(sy1) + 3;
            if (lx0 < 0) lx0 = 0;
            if (ly0 < 0) ly0 = 0;
            if (lx1 > surf->w) lx1 = surf->w;
            if (ly1 > surf->h) ly1 = surf->h;
        }
        if (solo[1] > ly0) ly0 = solo[1];
        if (solo[3] < ly1) ly1 = solo[3];
        combined_lum = bp_form_lum_caja(smask_lum, clip_mask, surf->w, surf->h, lx0, ly0, lx1, ly1, num_threads);
        if (combined_lum) eff_lum = combined_lum;
    }
    if (is_identity) {
        if (poco) bp_composite_surface_caja(surf, &cached_surf, solo, eff_lum, alpha, bm, num_threads);
        else bp_composite_surface(surf, &cached_surf, eff_lum, alpha, bm, num_threads);
    } else {
        bp_composite_surface_affine(surf, &cached_surf, src_to_dst, eff_lum, alpha, bm, poco ? solo : NULL, num_threads);
    }

    if (owns_u8) free(cached_u8);
    else if (cached_u8) bp_form_cache_soltar(doc, cached_u8);
    free(temp_f32);
    free(combined_lum);
}

/* Y al acabar, lo que se gaste vuelve a ser de quien lo pinta (bp_vt_anotar). */
static void bp_render_form_xobject_ex(bp_doc *doc, bp_arena *arena, const bp_val *form_stm,
                                      const bp_val *parent_res, bp_mat ctm,
                                      const float *smask_lum, const uint8_t *clip_mask,
                                      float alpha, bp_blend_mode bm,
                                      bp_surface *surf, int num_threads, int depth,
                                      bool allow_cache) {
    const bool suyo = bp_vt_libro.suyo;
    bp_form_xobject_dibujar(doc, arena, form_stm, parent_res, ctm, smask_lum, clip_mask, alpha, bm, surf, num_threads, depth, allow_cache);
    bp_vt_anotar(suyo);
}

static bool bp_form_asociativo(bp_blend_mode bm) {
    return bm == BP_BM_NORMAL || bm == BP_BM_MULTIPLY || bm == BP_BM_SCREEN;
}

/* Con la misma opacidad de relleno, opacidad de trazo y modo asociativo basta una textura. En premultiplicado
 * (P, a), Multiply multiplica por separado 1 - a + P y 1 - a. Screen multiplica 1 - P y 1 - a. Normal también
 * es asociativo. Una textura por estado cuesta menos si hay pocos estados en los recursos de quien llama.
 * Si no, conservamos por separado los objetos para reutilizarlos con cualquier opacidad. */
static bool bp_form_tinta_unica(bp_doc *doc, bp_arena *arena, const bp_her_quien *q, unsigned objetos) {
    const struct bp_gs_opacidad g = bp_gs_suya(q->gs);
    const bp_val *res = q->resources;
    if (!res || res->type != BP_VAL_DICT) return false;
    const bp_val *d = bp_dict_get_resolved(doc, arena, res, "ExtGState");
    if (!d || d->type != BP_VAL_DICT || d->u.dict.len > BP_HER_CAPAS) return false;
    int n = 0;
    for (; objetos > 1; objetos >>= 1) n++;
    bool coincide = false;
    for (int i = 0; i < d->u.dict.len; i++) {
        const bp_val *s = bp_resolve(doc, arena, d->u.dict.kvs[i].val);
        if (!s || s->type != BP_VAL_DICT || bp_dict_get(s, "SMask")) continue;
        const bp_val *bm = bp_dict_get_resolved(doc, arena, s, "BM");
        if (bm && bm->type != BP_VAL_NAME) continue;
        const bp_blend_mode modo = bm ? bp_parse_blend_mode(bm) : BP_BM_NORMAL;
        if (!bp_form_asociativo(modo)) continue;
        if (--n < 0) return false;
        if (modo != g.bm) continue;
        const bp_val *ca = bp_dict_get_resolved(doc, arena, s, "ca"), *CA = bp_dict_get_resolved(doc, arena, s, "CA");
        if ((float)bp_val_num(ca, 1.0) == g.ca && (float)bp_val_num(CA, 1.0) == g.CA) coincide = true;
    }
    return coincide;
}

#include "contenido/kripta_en_sitio.inc"
/* Pinta en surf, uno a uno, los objetos de un formulario sin /Group, que empieza con el estado de quien lo llama (8.10.1):
 * cada uno se compone con la opacidad, la fusión y la máscara del Do. false, sin pintar nada, sin memoria o si la página ya
 * ha gastado BP_HER_TRABAJO, y entonces se compone el formulario entero. Es un límite conocido: aquí no queda textura que
 * reutilizar y, sin tope, un árbol de formularios de pocos bytes costaría el doble con cada nivel. */
static bool bp_form_por_objetos(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *parent_res,
                                const bp_her_quien *q, bp_surface *surf, int num_threads, int depth) {
    if (bp_fj_sin_pixeles(surf, false)) return true; /* FRANJAS: aquí no se graba */
    const bool honda = depth >= BP_FORM_NIVELES; /* con su propia cuenta: la otra es para los que además se componen aparte */
    if (!surf->rgba || (honda ? bp_form_hondos >= BP_FORM_HONDOS((double)surf->w * surf->h) : !bp_her_queda())) return false;
    const bp_val *dic = form_stm->u.stream.dict;
    double c[4] = {0.0, 0.0, 1000.0, 1000.0};
    bp_val *v = bp_dict_get_resolved(doc, arena, dic, "BBox");
    if (v) bp_read_rect(doc, arena, v, c);
    const bp_val *res = bp_dict_get_resolved(doc, arena, dic, "Resources");
    if (!res || res->type != BP_VAL_DICT) res = parent_res;
    const bp_gstate g = bp_sitio_estado(doc, arena, dic, q->gs, q->resources, q->base_ctm, depth);
    double zona[4];
    bp_sitio sitio = bp_sitio_de(&g, c, res, surf, zona);
    const double px = fmax(zona[2] - zona[0], 0.0) * fmax(zona[3] - zona[1], 0.0);
    if (honda) bp_form_hondos += BP_FORM_HONDO + px;
    else bp_her_cobrar(BP_HER_COSTE(0) - 4.5e4, px); /* sin textura */
    sitio.cobra = !honda;
    sitio.lote = sitio.en_pagina && bp_sitio_pesa_pagina(doc, arena, form_stm);
    bp_pintado *const en = bp_pintado_en(surf);
    if (en) en->todo = true; /* pinta en ella sin pasar por su textura */
    bp_sitio_ejecutar(doc, arena, &form_stm, 1, form_stm->u.stream.data_len, &sitio, surf, num_threads, depth + 1);
    return true;
}

static void bp_render_form_xobject(bp_doc *doc, bp_arena *arena, const bp_val *form_stm,
                                   const bp_val *parent_res, bp_mat ctm,
                                   const float *smask_lum, const uint8_t *clip_mask,
                                   float alpha, bp_blend_mode bm,
                                   bp_surface *surf, int num_threads, int depth) {
    bp_pintado *const en = bp_pintado_en(surf);
    if (en && depth == en->nivel) en->vistos++;
    /* Sin /Group cada objeto hereda la opacidad, la máscara y el modo de fusión del Do. */
    const bp_her_quien *q = bp_her_do;
    const struct bp_gs_opacidad suya = q ? bp_gs_suya(q->gs) : (struct bp_gs_opacidad){1.0f, 1.0f, BP_BM_NORMAL, NULL};
    unsigned objetos = 0;
    if (form_stm && form_stm->type == BP_VAL_STREAM) bp_form_entrar(depth, form_stm->u.stream.obj_num);
    if (depth >= BP_FORM_NIVELES && q && form_stm && form_stm->type == BP_VAL_STREAM && bp_form_cabe(doc, depth, depth + 1)) {
        bp_her_do = NULL;
        if (!bp_form_por_objetos(doc, arena, form_stm, parent_res, q, surf, num_threads, depth)) {
            bp_form_cortar(doc);
            bp_cortar(doc);
        }
        bp_her_soltar();
        return;
    }
    if (q && form_stm && form_stm->type == BP_VAL_STREAM && depth < BP_FORM_NIVELES &&
        (suya.ca != 1.0f || suya.CA != 1.0f || (q->gs->sin_opacidad ? suya.smask != NULL : smask_lum != NULL) || suya.bm != BP_BM_NORMAL) &&
        !bp_dict_get(form_stm->u.stream.dict, "Group")) {
        /* Los de pocos objetos sencillos se guardan en la caché, con una textura por objeto; los demás se pintan sin ella. */
        if (q->gs->fill_cs != BP_CS_PATTERN && q->gs->stroke_cs != BP_CS_PATTERN)
            objetos = bp_fj_objetos(doc, arena, form_stm);
        if (!objetos) {
            bp_her_do = NULL;
            const bool hecho = bp_form_por_objetos(doc, arena, form_stm, parent_res, q, surf, num_threads, depth);
            bp_her_soltar();
            if (hecho) return;
            bp_her_do = q;
        }
    }
    bp_her_quien uno;
    if (objetos == 3) alpha = q->gs->stroke_alpha; /* un solo trazo */
    if (objetos >= 4) {
        uno = *q;
        if (!smask_lum && !suya.smask && bp_form_asociativo(suya.bm) &&
            bp_form_tinta_unica(doc, arena, q, objetos)) {
            uno.capa = -1;
            bp_her_do = &uno;
            alpha = 1.0f;
            objetos = 0;
        }
    }
    if (objetos >= 4) {
        while (objetos > 1) {
            ++uno.capa;
            bp_her_do = &uno;
            bp_render_form_xobject_ex(doc, arena, form_stm, parent_res, ctm, smask_lum, clip_mask,
                                       (objetos & 1) ? q->gs->stroke_alpha : alpha, bm, surf, num_threads, depth, true);
            if (clip_mask) clip_mask = q->gs->clip_mask; /* componer una capa puede rehacerla y soltar la de antes (bp_form_clip_de) */
            objetos >>= 1;
        }
    } else {
        bp_render_form_xobject_ex(doc, arena, form_stm, parent_res, ctm,
                                  smask_lum, clip_mask, alpha, bm, surf, num_threads, depth, true);
    }
    bp_her_soltar();
}

/* Luminancia por alfa de una superficie RGBA de 8 bits. */
static inline __attribute__((always_inline)) void bp_lum_rgba8(float *restrict lum, const uint8_t *restrict mrgba8, size_t npx) {
    const float inv255 = 1.0f / 255.0f;
    for (size_t i = 0; i < npx; i++) {
        float a = (float)mrgba8[i * 4u + 3u] * inv255;
        float l = BP_LUMF((float)mrgba8[i * 4u + 0u], (float)mrgba8[i * 4u + 1u], (float)mrgba8[i * 4u + 2u]) * inv255 * a;
        lum[i] = bp_clampf(l, 0.0f, 1.0f);
    }
}
BP_X86_VERSION(void, bp_lum_rgba8, (float *restrict lum, const uint8_t *restrict mrgba8, size_t npx), (lum, mrgba8, npx))

/* Luminancia (/Luminosity) o alfa (/Alpha) de la máscara suave smask_dict, de grupo g_stm, por el recorte clip_mask,
 * en un vector del tamaño de surf; NULL si no hay ni máscara (g_stm NULL) ni recorte. Solo se calcula en la caja
 * [x0, y0, x1, y1) (y en los píxeles que la redondean, bp_caja_tramo), con los mismos valores que en toda la
 * superficie: el llamador no lee fuera. */
_Thread_local bp_filas_utiles bp_utiles;
#define BP_SMASK_VECINAS 16
#define BP_SMASK_AHORRO ((size_t)1 << 20)

static float *bp_render_smask_lum_g(bp_doc *doc, bp_arena *arena, bp_func_cache *fc,
                                    const bp_val *smask_dict, const bp_val *g_stm, const bp_val *parent_res,
                                    bp_mat smask_ctm, const uint8_t *clip_mask,
                                    const bp_surface *surf, const int caja[4], int num_threads, int depth) {
    const int w = surf->w, h = surf->h;
    if (!g_stm) {
        if (!clip_mask) return NULL;
        size_t n = (size_t)w * (size_t)h;
        float *lum = (float *)malloc(n * sizeof(float));
        if (!lum) {
            bp_pintura_perdida();
            return NULL;
        }
#if defined(KRIPTA_P6)
        bp_p6_arg pa = {lum, NULL, clip_mask, NULL, NULL};
        bp_p6_mapa_caja(bp_p6_k_clip, &pa, n, w, caja, num_threads);
#else
        for (int y = caja[1]; y < caja[3]; y++) {
            for (int x = caja[0]; x < caja[2]; x++) {
                size_t i = (size_t)y * (size_t)w + (size_t)x;
                lum[i] = (float)clip_mask[i] * (1.0f / 255.0f);
            }
        }
#endif
        return lum;
    }

    bp_val *s_val = bp_dict_get_resolved(doc, arena, smask_dict, "S");
    bool is_alpha = bp_val_is_name(s_val, "Alpha");

    size_t npx = (size_t)w * (size_t)h;
    float *lum = NULL;

    /* Optional backdrop color /BC */
    bool has_bc = false;
    float bc_rgb[3] = {0.0f, 0.0f, 0.0f};
    bp_val *bc_val = bp_dict_get_resolved(doc, arena, smask_dict, "BC");
    if (!is_alpha && bc_val && bc_val->type == BP_VAL_ARRAY && bc_val->u.arr.len > 0) {
        int n = bc_val->u.arr.len;
        if (n == 1) {
            float g = bp_clampf((float)bp_val_num(bp_resolve(doc, arena, bc_val->u.arr.items[0]), 0.0), 0.0f, 1.0f);
            bc_rgb[0] = bc_rgb[1] = bc_rgb[2] = g;
        } else if (n == 3) {
            for (int k = 0; k < 3; k++) {
                bc_rgb[k] = bp_clampf((float)bp_val_num(bp_resolve(doc, arena, bc_val->u.arr.items[k]), 0.0), 0.0f, 1.0f);
            }
        } else if (n >= 4) {
            bp_cmyk_to_rgb(
                (float)bp_val_num(bp_resolve(doc, arena, bc_val->u.arr.items[0]), 0.0),
                (float)bp_val_num(bp_resolve(doc, arena, bc_val->u.arr.items[1]), 0.0),
                (float)bp_val_num(bp_resolve(doc, arena, bc_val->u.arr.items[2]), 0.0),
                (float)bp_val_num(bp_resolve(doc, arena, bc_val->u.arr.items[3]), 0.0),
                bc_rgb);
        }
        has_bc = true;
    }

    /* Fast path when !has_bc and g_stm aligns 1:1 with w x h */
    if (!has_bc && depth + 1 < 48) {
        bp_val *fdict = g_stm->u.stream.dict;
        double raw_bbox[4] = {0.0, 0.0, 1000.0, 1000.0};
        bp_val *bbox_val = bp_dict_get_resolved(doc, arena, fdict, "BBox");
        if (bbox_val) bp_read_rect(doc, arena, bbox_val, raw_bbox);
        double bx0 = raw_bbox[0] < raw_bbox[2] ? raw_bbox[0] : raw_bbox[2];
        double bx1 = raw_bbox[0] > raw_bbox[2] ? raw_bbox[0] : raw_bbox[2];
        double by0 = raw_bbox[1] < raw_bbox[3] ? raw_bbox[1] : raw_bbox[3];
        double by1 = raw_bbox[1] > raw_bbox[3] ? raw_bbox[1] : raw_bbox[3];
        double bw = bx1 - bx0, bh = by1 - by0;
        if (bw > 1e-9 && bh > 1e-9) {
            bp_mat fmat = bp_mat_identity();
            bp_val *mval = bp_dict_get_resolved(doc, arena, fdict, "Matrix");
            if (mval) bp_read_matrix(doc, arena, mval, &fmat);
            bp_mat form_ctm = bp_mat_mul(fmat, smask_ctm);
            const double caja_form[4] = {bx0, by0, bx1, by1};
            double region[4];
            int tw, th;
            if (bp_form_llena_lienzo(caja_form, form_ctm, w, h, region, &tw, &th) == BP_FORM_IGUAL) {
                const bp_val *fres = bp_dict_get_resolved(doc, arena, fdict, "Resources");
                const bool propios = fres && fres->type == BP_VAL_DICT;
                if (!propios) fres = parent_res;
                const bool directa = bp_vt_area(surf) > 256u * 256u || surf->muestras > 0.0f; /* no se guarda: tampoco se busca, que la guardada está cuantizada */
                uint8_t *cached = directa ? NULL
                                          : bp_form_cache_lookup(doc, g_stm->u.stream.obj_num, bp_form_recursos(propios, parent_res), w, h,
                                                                 surf->muestras, region, NULL, 0, false, NULL);
                if (cached) {
                    lum = (float *)malloc(npx * sizeof(float));
                    if (!lum) {
                        bp_pintura_perdida();
                        bp_form_cache_soltar(doc, cached);
                        return NULL;
                    }
#if defined(KRIPTA_P6_FM)
                    bp_p6_arg pa = {lum, NULL, cached, NULL, NULL};
                    bp_p6_mapa(is_alpha ? bp_p6_k_cache_alpha : BP_X86_FN(bp_p6_k_cache_lum), &pa, npx, num_threads);
#else
                    const float inv255 = 1.0f / 255.0f;
                    if (is_alpha) {
                        for (size_t i = 0; i < npx; i++) {
                            lum[i] = (float)cached[i * 4u + 3u] * inv255;
                        }
                    } else {
                        for (size_t i = 0; i < npx; i++) {
                            float l = BP_LUMF((float)cached[i * 4u + 0u], (float)cached[i * 4u + 1u], (float)cached[i * 4u + 2u]) * inv255;
                            lum[i] = bp_clampf(l, 0.0f, 1.0f);
                        }
                    }
#endif
                    bp_form_cache_soltar(doc, cached);
                } else if (directa) {
                    /* En la página y pequeña, por la caché de formularios: el siguiente objeto con la misma máscara
                     * la reutiliza. La textura de un formulario se dibuja una vez: directa, sin cuantizar a u8. */
                    size_t flen = 0;
                    uint8_t *fdata = bp_decode_contenido(doc, arena, g_stm, &flen);
                    bool tight_sm = (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 64u * 1024u * 1024u);

                    /* Fast low-RAM path: if SMask Form is a single Type 5 shading (optional q..Q/cm),
                     * render directly into a 4 MiB uint8_t buffer instead of a 16 MiB float surface. */
                    if (tight_sm && fdata && flen > 0 && flen <= 256) {
                        const uint8_t *p = fdata, *end = fdata + flen;
                        char sh_name[64] = {0};
                        bp_mat local_ctm = form_ctm;
                        double nums[6];
                        int nnums = 0;
                        bool simple_sh = true;
                        bool saw_sh = false;
                        while (p < end) {
                            while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '\f' || *p == 0)) p++;
                            if (p < end && *p == '%') { while (p < end && *p != '\r' && *p != '\n') p++; continue; }
                            if (p >= end) break;
                            if (*p == '/') {
                                p++;
                                const uint8_t *s0 = p;
                                while (p < end && *p > 32 && *p != '/' && *p != '[' && *p != ']' && *p != '(' && *p != ')' && *p != '<' && *p != '>' && *p != '%') p++;
                                if (bp_nombre_pdf(s0, (size_t)(p - s0), sh_name, sizeof(sh_name)) <= 0) {
                                    simple_sh = false;
                                    break;
                                }
                            } else if ((*p >= '0' && *p <= '9') || *p == '+' || *p == '-' || *p == '.') {
                                char nbuf[48];
                                const uint8_t *s0 = p;
                                while (p < end && *p > 32 && *p != '/' && *p != '[' && *p != ']' && *p != '(' && *p != ')' && *p != '<' && *p != '>' && *p != '%') p++;
                                size_t nl = (size_t)(p - s0);
                                if (nl == 0 || nl >= sizeof(nbuf) || nnums >= 6) { simple_sh = false; break; }
                                memcpy(nbuf, s0, nl);
                                nbuf[nl] = '\0';
                                char *ep = NULL;
                                nums[nnums++] = strtod(nbuf, &ep);
                                if (!ep || *ep != '\0') { simple_sh = false; break; }
                            } else {
                                const uint8_t *s0 = p;
                                while (p < end && *p > 32 && *p != '/' && *p != '[' && *p != ']' && *p != '(' && *p != ')' && *p != '<' && *p != '>' && *p != '%') p++;
                                size_t ol = (size_t)(p - s0);
                                if (ol == 1 && (s0[0] == 'q' || s0[0] == 'Q')) {
                                    nnums = 0;
                                } else if (ol == 2 && s0[0] == 'c' && s0[1] == 'm' && nnums == 6 && !saw_sh) {
                                    bp_mat cm = {nums[0], nums[1], nums[2], nums[3], nums[4], nums[5]};
                                    local_ctm = bp_mat_mul(cm, local_ctm);
                                    nnums = 0;
                                } else if (ol == 2 && s0[0] == 's' && s0[1] == 'h' && sh_name[0] && !saw_sh) {
                                    saw_sh = true;
                                    nnums = 0;
                                } else {
                                    simple_sh = false;
                                    break;
                                }
                            }
                        }
                        if (simple_sh && saw_sh && fres && fres->type == BP_VAL_DICT) {
                            bp_val *sh_dict_res = bp_dict_get_resolved(doc, arena, fres, "Shading");
                            bp_val *sh_obj = (sh_dict_res && sh_dict_res->type == BP_VAL_DICT)
                                ? bp_dict_get_resolved(doc, arena, sh_dict_res, sh_name) : NULL;
                            if (sh_obj && sh_obj->type == BP_VAL_STREAM && sh_obj->u.stream.dict &&
                                !bp_dict_get_resolved(doc, arena, sh_obj->u.stream.dict, "BBox") &&
                                bp_val_int(bp_dict_get_resolved(doc, arena, sh_obj->u.stream.dict, "ShadingType"), 0) == 5) {
                                uint8_t *mrgba8 = (uint8_t *)bp_calloc_grande(npx * 4u, 1);
                                if (mrgba8) {
                                    bp_render_shading_type5_rgba8(doc, arena, sh_obj, local_ctm, w, h, mrgba8, num_threads);
                                    lum = (float *)malloc(npx * sizeof(float));
                                    if (lum) {
                                        const float inv255 = 1.0f / 255.0f;
                                        if (is_alpha) {
                                            for (size_t i = 0; i < npx; i++) lum[i] = (float)mrgba8[i * 4u + 3u] * inv255;
                                        } else {
                                            BP_X86_FN(bp_lum_rgba8)(lum, mrgba8, npx);
                                        }
                                    }
                                    free(mrgba8);
                                }
                            }
                        }
                    }

#if defined(KRIPTA_FIJO_FRANJAS)
                    if (!lum && !tight_sm && BP_FJ_GRABA(depth) && bp_fj_r->modo == 0) {
                        /* FRANJAS: se graba la máscara alineada (sus sombreados) */
                        float *fj_l = bp_fj_mascara_alineada(doc, arena, fc, bp_fj_r, smask_dict, fdata, flen, fres, form_ctm,
                                                             NULL, clip_mask, is_alpha, surf, num_threads, depth);
                        free(fdata);
                        return fj_l;
                    }
#endif
                    if (!lum && !tight_sm) {
                        float *mrgba = (float *)bp_calloc_grande(npx * 4u, sizeof(float));
                        if (!mrgba) {
                            bp_pintura_perdida();
                            free(fdata);
                            return NULL;
                        }
                        bp_surface msurf = {w, h, mrgba, false, NULL, surf->muestras};
                        if (fdata && flen > 0) {
                            bp_exec_content_stream(doc, arena, fdata, flen, fres,
                                                   form_ctm, &msurf, num_threads, depth + 2);
                        }
                        lum = (float *)malloc(npx * sizeof(float));
                        if (!lum) bp_pintura_perdida();
                        if (lum) {
#if defined(KRIPTA_P6_FM)
                            if (is_alpha || BP_P6_LUM_SUP) {
                                bp_p6_arg pa = {lum, mrgba, NULL, NULL, NULL};
                                bp_p6_mapa(is_alpha ? bp_p6_k_f_alpha : BP_X86_FN(bp_p6_k_f_lum_sup), &pa, npx, num_threads);
                            } else
#endif
                            if (is_alpha) {
                                for (size_t i = 0; i < npx; i++) lum[i] = bp_clampf(mrgba[i * 4u + 3u], 0.0f, 1.0f);
                            } else {
                                for (size_t i = 0; i < npx; i++) {
                                    float a = mrgba[i * 4u + 3u];
                                    float l = BP_LUMF(mrgba[i * 4u + 0u], mrgba[i * 4u + 1u], mrgba[i * 4u + 2u]) * a;
                                    lum[i] = bp_clampf(l, 0.0f, 1.0f);
                                }
                            }
                        }
                        free(mrgba);
                    }
                    free(fdata);
                }
            }
#if defined(KRIPTA_FIJO_FRANJAS)
            else if (surf->muestras > BP_FORM_MUESTRAS && BP_FJ_GRABA(depth) &&
                     bp_fj_r->modo == 0 && g_stm->u.stream.data_len <= 4096u) {
                /* FRANJAS: en una superficie sobremuestreada, una máscara hecha solo de sombreados se graba igual que
                 * la alineada con cualquier matriz, recortada a su /BBox: no hay textura que remuestrear. */
                const bp_val *fres = bp_dict_get_resolved(doc, arena, fdict, "Resources");
                if (!fres || fres->type != BP_VAL_DICT) fres = parent_res;
                size_t flen = 0;
                uint8_t *fdata = bp_decode_contenido(doc, arena, g_stm, &flen);
                const double cb[4] = {bx0, by0, bx1, by1};
                bp_recorte rec;
                if (fdata && flen > 0 && bp_fj_solo_ops(doc, arena, fdata, flen, fres, true) > 0 &&
                    bp_recorte_de(cb, form_ctm, &rec)) {
                    lum = bp_fj_mascara_alineada(doc, arena, fc, bp_fj_r, smask_dict, fdata, flen, fres, form_ctm, &rec,
                                                 clip_mask, is_alpha, surf, num_threads, depth);
                    free(fdata);
                    return lum;
                }
                free(fdata);
            }
#endif
        }
    }

    /* Caja donde se calcula: la pedida; con bandas, toda la superficie (sus tramos se alinean desde cada banda). */
    int cj[4] = {caja[0], caja[1], caja[2], caja[3]};
    if (!lum) {
        int nb = (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 64u * 1024u * 1024u && h >= 256) ? 4 : 1;
        if (nb > 1) {
            cj[0] = cj[1] = 0;
            cj[2] = w;
            cj[3] = h;
        }
#if defined(KRIPTA_FIJO_FRANJAS)
        if (BP_FJ_GRABA(depth) && bp_fj_r->modo == 0) /* FRANJAS: se graba la máscara */
            return bp_fj_mascara(doc, arena, fc, bp_fj_r, smask_dict, g_stm, parent_res, smask_ctm, clip_mask, nb,
                                 is_alpha, has_bc, bc_rgb, surf, num_threads, depth);
#endif
        int max_bh = (h + nb - 1) / nb;
        /* Las filas que cuentan: las de la caja y otras BP_SMASK_VECINAS a cada lado, por si un borde suave mira las de al lado. Si se
         * ahorra algo, la superficie sale a cero del sistema: donde no se pinta, no cuesta. */
        const size_t bytes = (size_t)w * (size_t)max_bh * 4u * sizeof(float);
        const int u0 = cj[1] > BP_SMASK_VECINAS ? cj[1] - BP_SMASK_VECINAS : 0, u1 = h - cj[3] > BP_SMASK_VECINAS ? cj[3] + BP_SMASK_VECINAS : h;
        const bool pocas = nb == 1 && !has_bc && cj[1] < cj[3] && (size_t)(h - (u1 - u0)) * (size_t)w * 4u * sizeof(float) >= BP_SMASK_AHORRO;
        float *mrgba = (float *)(pocas ? bp_ceros_pedir(bytes) : malloc(bytes));
        lum = (float *)malloc(npx * sizeof(float));
        if (!mrgba || !lum) {
            bp_pintura_perdida();
            if (pocas && mrgba) bp_ceros_soltar(mrgba, bytes);
            else free(mrgba);
            free(lum);
            return NULL;
        }
        const bp_filas_utiles fuera = bp_utiles;
        bp_utiles = pocas ? (bp_filas_utiles){mrgba, w, h, u0, u1} : (bp_filas_utiles){NULL, 0, 0, 0, 0};
        bp_filas_partir(lum, w, cj[1], cj[3], sizeof(float));
        /* Cada banda se pinta entera, pero la superficie de la máscara solo se prepara (el fondo /BC, o transparente)
         * en la caja pedida y en la del formulario G, donde escribe, y la luminancia solo se calcula en la caja. */
        const float fondo[4] = {has_bc ? bc_rgb[0] : 0.0f, has_bc ? bc_rgb[1] : 0.0f, has_bc ? bc_rgb[2] : 0.0f,
                                has_bc ? 1.0f : 0.0f};
        for (int b = 0; b < nb; b++) {
            int by0 = (h * b) / nb;
            int by1 = (h * (b + 1)) / nb;
            int bh = by1 - by0;
            if (bh <= 0) continue;
            size_t bpx = (size_t)w * (size_t)bh;
            int cb[4] = {cj[0], (cj[1] > by0 ? cj[1] : by0) - by0, cj[2], (cj[3] < by1 ? cj[3] : by1) - by0};
            if (cb[1] >= cb[3]) cb[0] = cb[1] = cb[2] = cb[3] = 0;
            bp_mat bctm = smask_ctm;
            bctm.f -= (double)by0;
            int cg[4];
            bp_caja_formulario(doc, arena, g_stm, bctm, w, bh, cg, NULL);
            bool cb_en_cg = bp_caja_dentro(cb, cg); /* si una caja contiene a la otra, basta con prepararla */
            if (pocas) cb_en_cg = true, memset(cg, 0, sizeof(cg)); /* ya está */
            if (!cb_en_cg) bp_caja_poner(mrgba, bpx, w, cb, fondo, num_threads);
            if (cb_en_cg || !bp_caja_dentro(cg, cb)) bp_caja_poner(mrgba, bpx, w, cg, fondo, num_threads);
            bp_surface msurf = {w, bh, mrgba, false, NULL, surf->muestras};
            bp_render_form_xobject_ex(doc, arena, g_stm, parent_res, bctm,
                                      NULL, NULL, 1.0f, BP_BM_NORMAL, &msurf, num_threads, depth + 1,
                                      bp_vt_area(&msurf) <= 256u * 256u);
            float *ldst = lum + (size_t)by0 * (size_t)w;
#if defined(KRIPTA_P6_FM)
            bp_p6_arg pa = {ldst, mrgba, NULL, NULL, NULL};
            bp_p6_mapa_caja(is_alpha ? bp_p6_k_f_alpha : has_bc ? BP_X86_FN(bp_p6_k_f_lum_bc) : BP_X86_FN(bp_p6_k_f_lum),
                            &pa, bpx, w, cb, num_threads);
#else
            for (int y = cb[1]; y < cb[3]; y++) {
                for (size_t i = (size_t)y * (size_t)w + (size_t)cb[0]; i < (size_t)y * (size_t)w + (size_t)cb[2]; i++) {
                    if (is_alpha) {
                        ldst[i] = bp_clampf(mrgba[i * 4u + 3u], 0.0f, 1.0f);
                    } else if (has_bc) {
                        float l = BP_LUMF(mrgba[i * 4u + 0u], mrgba[i * 4u + 1u], mrgba[i * 4u + 2u]);
                        ldst[i] = bp_clampf(l, 0.0f, 1.0f);
                    } else {
                        float a = mrgba[i * 4u + 3u];
                        float l = BP_LUMF(mrgba[i * 4u + 0u], mrgba[i * 4u + 1u], mrgba[i * 4u + 2u]) * a;
                        ldst[i] = bp_clampf(l, 0.0f, 1.0f);
                    }
                }
            }
#endif
        }
        bp_utiles = fuera;
        if (pocas) bp_ceros_soltar(mrgba, bytes);
        else free(mrgba);
    }

    /* Optional transfer function /TR */
    bp_val *tr_val = bp_dict_get_resolved(doc, arena, smask_dict, "TR");
    if (tr_val && !bp_val_is_name(tr_val, "Identity")) {
        bp_ps_func *tfn = bp_func_cache_get(fc, doc, arena, tr_val);
        if (tfn) {
            float lut[256];
            for (int k = 0; k < 256; k++) {
                double in = k / 255.0, out = in;
                bp_func_eval(tfn, &in, 1, &out, 1);
                lut[k] = bp_clampf((float)out, 0.0f, 1.0f);
            }
#if defined(KRIPTA_P6_FM)
            bp_p6_arg pa = {lum, NULL, NULL, NULL, lut};
            bp_p6_mapa_caja(bp_p6_k_lut, &pa, npx, w, cj, num_threads);
#else
            for (int y = cj[1]; y < cj[3]; y++) {
                for (size_t i = (size_t)y * (size_t)w + (size_t)cj[0]; i < (size_t)y * (size_t)w + (size_t)cj[2]; i++) {
                    int idx = (int)(bp_clampf(lum[i], 0.0f, 1.0f) * 255.0f + 0.5f);
                    if (idx < 0) idx = 0;
                    if (idx > 255) idx = 255;
                    lum[i] = lut[idx];
                }
            }
#endif
        }
    }

    if (clip_mask) {
#if defined(KRIPTA_P6_FM)
        bp_p6_arg pa = {lum, NULL, clip_mask, NULL, NULL};
        bp_p6_mapa_caja(bp_p6_k_mul_clip, &pa, npx, w, cj, num_threads);
#else
        for (int y = cj[1]; y < cj[3]; y++) {
            for (size_t i = (size_t)y * (size_t)w + (size_t)cj[0]; i < (size_t)y * (size_t)w + (size_t)cj[2]; i++) {
                lum[i] *= (float)clip_mask[i] * (1.0f / 255.0f);
            }
        }
#endif
    }
    return lum;
}

/* Máscaras suaves dentro de máscaras suaves. Una cuyo /G ya se está calculando en este hilo (un ciclo, que no
 * tiene fin) o más allá de BP_SMASK_NIVELES anidadas (cada nivel puede pedir varias veces la máscara del
 * siguiente: el coste crece en exponencial) no se calcula: lo que la usa se pinta sin ella, solo con el recorte. Tampoco
 * las anidadas que ya no caben en el tope de la página: BP_SMASK_PAGINAS veces la página (o BP_SMASK_PINTURA_MIN píxeles,
 * si es más) y, por cada máscara que no está dentro de otra, BP_SMASK_SUYAS superficies. Así una página con muchas máscaras
 * que llevan otras pocas dentro las tiene todas, y el tope corta el crecimiento exponencial. */
#define BP_SMASK_PAGINAS 64
#define BP_SMASK_SUYAS 16
#define BP_SMASK_PINTURA_MIN (1LL << 28)

static inline int64_t bp_smask_coste(const bp_surface *surf) {
    const int64_t npx = (int64_t)surf->w * (int64_t)surf->h;
    return npx > 16384 ? npx : 16384;
}

#include "dibujo/kripta_mascara_guardada.inc"

/* ampliar: si no está dentro de otra, sube el tope de las que lleve dentro. */
static float *bp_render_smask_lum_ampliar(bp_doc *doc, bp_arena *arena, bp_func_cache *fc,
                                          const bp_val *smask_dict, const bp_val *parent_res,
                                          bp_mat smask_ctm, const uint8_t *clip_mask,
                                          const bp_surface *surf, const int caja[4], int num_threads, int depth, bool ampliar) {
    const bp_val *g_stm = (smask_dict && smask_dict->type == BP_VAL_DICT)
                              ? bp_dict_get_resolved(doc, arena, smask_dict, "G") : NULL;
    if (g_stm && g_stm->type != BP_VAL_STREAM) g_stm = NULL;
    const int obj = g_stm ? g_stm->u.stream.obj_num : 0;
    bool cabe = bp_smask_n < BP_SMASK_NIVELES;
    for (int i = 0; i < bp_smask_n && cabe && obj > 0; i++) cabe = bp_smask_pila[i] != obj;
    if (g_stm && !cabe) {
        bp_form_cortar(doc);
        bp_cortar(doc);
        g_stm = NULL;
    }
    if (g_stm && bp_smask_n == 0) {
        if (ampliar) bp_cupo.smask_tope += BP_SMASK_SUYAS * bp_smask_coste(surf);
    } else if (g_stm) {
        bp_cupo.usos++;
        bp_smask_usos++;
        if ((bp_cupo.smask += bp_smask_coste(surf)) > bp_cupo.smask_tope) {
            g_stm = NULL;
            bp_cortar(doc);
        }
    }
    if (g_stm) bp_smask_pila[bp_smask_n++] = obj;
    /* Los recortes de quien la usa no son del grupo, y puede servir luego sin ellos: sus imágenes giradas, con su borde entero. */
    bp_rs_marco *const fuera = bp_rs_tls;
    bp_rs_tls = NULL;
    float *lum = bp_mg_lum(doc, arena, fc, smask_dict, g_stm, parent_res, smask_ctm, clip_mask, surf, caja, num_threads, depth);
    bp_rs_tls = fuera;
    if (g_stm) bp_smask_n--;
    return lum;
}

static float *bp_render_smask_lum(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *smask_dict, const bp_val *parent_res,
                                  bp_mat smask_ctm, const uint8_t *clip_mask, const bp_surface *surf, const int caja[4], int num_threads,
                                  int depth) {
    return bp_render_smask_lum_ampliar(doc, arena, fc, smask_dict, parent_res, smask_ctm, clip_mask, surf, caja, num_threads, depth, true);
}

/* La que se pidió antes con ese diccionario, esa matriz y esos recursos para una superficie como surf, o NULL. */
static bp_mascara_vista *bp_mascara_buscar(bp_func_cache *fc, const bp_val *dic, const bp_mat *ctm, const bp_val *recursos,
                                           const bp_surface *surf, int depth) {
    for (int i = 0; i < BP_MASCARAS_VISTAS; i++) {
        bp_mascara_vista *v = &fc->mascaras[i];
        if (v->dic == dic && v->recursos == recursos && v->w == surf->w && v->h == surf->h && v->depth == depth &&
            v->muestras == surf->muestras && memcmp(&v->ctm, ctm, sizeof(bp_mat)) == 0) return v;
    }
    return NULL;
}

/* ¿Se guarda una de toda la superficie? */
static inline bool bp_mascara_cabe(const bp_doc *doc, const bp_surface *surf) {
    return doc->mem_budget_bytes == 0 || (size_t)surf->w * (size_t)surf->h <= doc->mem_budget_bytes / 32u / sizeof(float);
}

/* Una nueva, en el sitio de la que lleva más. */
static bp_mascara_vista *bp_mascara_apuntar(bp_func_cache *fc, const bp_val *dic, const bp_mat *ctm, const bp_val *recursos,
                                            const bp_surface *surf, int depth) {
    bp_mascara_vista *m = &fc->mascaras[fc->mascara_sig];
    fc->mascara_sig = (fc->mascara_sig + 1) % BP_MASCARAS_VISTAS;
    free(m->lum);
    *m = (bp_mascara_vista){dic, recursos, *ctm, surf->w, surf->h, depth, surf->muestras, false, false, false, 0, NULL};
    return m;
}

/* ¿Se calcula de una vez la de toda la superficie, para un objeto en esa caja? Si no, la primera vez solo la caja. */
static inline bool bp_mascara_entera(const bp_surface *surf, const int caja[4]) {
    return bp_smask_n != 0 || (int64_t)(caja[2] - caja[0]) * (int64_t)(caja[3] - caja[1]) >= (int64_t)surf->w * (int64_t)surf->h / 2;
}

/* Un objeto usa la vista m: ¿la calcularía sin lista de dibujo? Es lo que sube el tope de las anidadas: usar la que ya está no cuesta nada, y la
 * lista, que no las guarda, no puede llevar otra cuenta. */
static inline bool bp_mascara_calcular(bp_mascara_vista *m, bool entera) {
    const bool calcula = m->calculos < 2;
    m->calculos = m->calculos == 0 && !entera ? 1 : 2;
    return calcula;
}

/* La máscara con la que se compone un objeto en la caja: la suave de dic y ctm por el recorte clip, como la de
 * bp_render_smask_lum. Muchos objetos seguidos suelen llevar la misma: desde la segunda vez se guarda la de toda la
 * superficie, que en la caja tiene los mismos valores. Ya desde la primera si la caja es media superficie, o dentro de otra
 * máscara: calcularla dos veces en cada nivel sería el doble por nivel. En *propia, lo que el llamador ha de liberar. */
static const float *bp_mascara_suave(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *dic,
                                     bp_mat ctm, const bp_val *recursos, const uint8_t *clip,
                                     const bp_surface *surf, const int caja[4], int num_threads, int depth, float **propia) {
    const int w = surf->w, h = surf->h;
    bool guardar = dic && bp_mascara_cabe(doc, surf);
#if defined(KRIPTA_FIJO_FRANJAS)
    if (BP_FJ_GRABA(depth)) guardar = false; /* FRANJAS: lo que vuelve es la ficha de una máscara grabada */
#endif
    *propia = NULL;
    bp_mascara_vista *m = guardar ? bp_mascara_buscar(fc, dic, &ctm, recursos, surf, depth) : NULL;
    const bool nueva = !m, entera = bp_mascara_entera(surf, caja);
    if (nueva && guardar) m = bp_mascara_apuntar(fc, dic, &ctm, recursos, surf, depth);
    const bool ampliar = !m || bp_mascara_calcular(m, entera);
    if (!m || (nueva && !entera))
        return *propia = bp_render_smask_lum_ampliar(doc, arena, fc, dic, recursos, ctm, clip, surf, caja, num_threads, depth, ampliar);
    m->grabada = false;
    if (!m->lista) {
        const int toda[4] = {0, 0, w, h};
        const unsigned usos = bp_cupo.usos;
        m->lum = bp_render_smask_lum_ampliar(doc, arena, fc, dic, recursos, ctm, NULL, surf, toda, num_threads, depth, ampliar);
        m->de_pagina = usos != bp_cupo.usos;
        m->lista = true;
    } else if (m->de_pagina) {
        bp_cupo.usos++;
        bp_smask_usos++;
    }
    if (!clip) return m->lum;
    return *propia = bp_form_lum_caja(m->lum, clip, w, h, caja[0], caja[1], caja[2], caja[3], num_threads);
}

/* Caja [x0, y0, x1, y1) de w × h con los píxeles que deja vivos el recorte clip; toda la superficie si no hay. */
static void bp_caja_recorte(const uint8_t *clip, int w, int h, int caja[4]) {
    caja[0] = caja[1] = 0;
    caja[2] = w;
    caja[3] = h;
    if (!clip) return;
    int x0 = w, y0 = h, x1 = 0, y1 = 0;
    for (int y = 0; y < h; y++) {
        const uint8_t *f = clip + (size_t)y * (size_t)w;
        if (f[0] == 0 && memcmp(f, f + 1, (size_t)w - 1u) == 0) continue;
        int a = 0, b = w;
        while (f[a] == 0) a++;
        while (f[b - 1] == 0) b--;
        if (a < x0) x0 = a;
        if (b > x1) x1 = b;
        if (y < y0) y0 = y;
        y1 = y + 1;
    }
    caja[0] = x0 < x1 ? x0 : 0;
    caja[1] = x0 < x1 ? y0 : 0;
    caja[2] = x1;
    caja[3] = y1;
}

/* La última malla del tipo 5 que pintó este hilo en la página, y dónde. Lo que cuesta repetirla se cuenta con
 * esto y no con la caché, que tiene un solo hueco: la malla de otra página dibujada a la vez cambiaría la cuenta. */
typedef struct { unsigned pagina; int obj, w, h; bp_mat m; } bp_malla5_id;
static _Thread_local bp_malla5_id bp_malla5_ultima;
/* La primera de la celda que se mide: si también es la última, la celda siguiente la encuentra hecha (bp_patron_fundido). */
typedef struct { bool espera; bp_malla5_id id; int64_t coste; } bp_malla5_medida;
static _Thread_local bp_malla5_medida bp_malla5_primera;
static bool bp_malla5_misma(const bp_malla5_id *u, const bp_malla5_id *v) {
    return u->pagina == v->pagina && u->obj == v->obj && u->w == v->w && u->h == v->h &&
           fabs(u->m.a - v->m.a) < 1e-6 && fabs(u->m.b - v->m.b) < 1e-6 && fabs(u->m.c - v->m.c) < 1e-6 &&
           fabs(u->m.d - v->m.d) < 1e-6 && fabs(u->m.e - v->m.e) < 1e-4 && fabs(u->m.f - v->m.f) < 1e-4;
}
/* Lo que cuesta repetirla. */
static int64_t bp_malla5_repetir(int obj, const bp_surface *surf, bp_mat m, size_t bytes) {
    const bp_malla5_id v = {bp_cupo.pagina, obj, surf->w, surf->h, m};
    const int64_t coste = bp_malla5_misma(&bp_malla5_ultima, &v) ? 0 : (int64_t)bytes + (int64_t)surf->w * surf->h;
    bp_malla5_ultima = v;
    bp_mg_libro.mal = true;
    if (bp_malla5_primera.espera) {
        bp_malla5_primera.espera = false;
        bp_malla5_primera.id = v;
        bp_malla5_primera.coste = coste;
    }
    return coste;
}

/* limite: caja [x0, y0, x1, y1) fuera de la cual los tipos 4, 6 y 7 sin máscara suave no pintan ni miran clip_mask. viva: otra con
 * todos los píxeles vivos de clip_mask, si se sabe; con ella, un degradado pequeño no recorre la página. */
static void bp_sombrear(bp_doc *doc, bp_arena *arena, bp_func_cache *fc,
                        const bp_val *sh_val, const bp_val *resources,
                        bp_mat ctm, bp_mat smask_ctm, const bp_val *smask_dict,
                        const uint8_t *clip_mask, const int limite[4], const int *viva, float alpha, bp_blend_mode bm,
                        bp_surface *surf, int num_threads, int depth) {
    if (!sh_val) return;
    const bp_val *sh_dict = (sh_val->type == BP_VAL_STREAM) ? sh_val->u.stream.dict : sh_val;
    if (!sh_dict || sh_dict->type != BP_VAL_DICT) return;

    if (bp_cs_sin_marca(doc, arena, bp_dict_get_resolved(doc, arena, sh_dict, "ColorSpace"))) return;
    int sh_type = (int)bp_val_int(bp_dict_get_resolved(doc, arena, sh_dict, "ShadingType"), 0);
#if defined(KRIPTA_FIJO_FRANJAS)
    if (BP_FJ_HAY() && bp_fj_r && bp_fj_r->modo == 2 && bp_fj_r->depth == depth) { /* FRANJAS: se graba el sombreado */
        bp_fj_sombra(doc, arena, bp_fj_r, sh_dict, sh_type, ctm, smask_dict, clip_mask, alpha, bm);
        return;
    }
    if (bp_fj_sin_pixeles(surf, false)) return;
#endif
    int caja[4] = {0, 0, surf->w, surf->h}; /* con máscara suave, lo que deja ver el recorte */
    float *propia = NULL;
    if (smask_dict) {
        bp_caja_recorte(clip_mask, surf->w, surf->h, caja);
        if (caja[0] >= caja[2]) return;
    }
    if (sh_type == 5 && sh_val->type == BP_VAL_STREAM) {
        int obj_num = sh_val->u.stream.obj_num;
        const int64_t repetir = bp_malla5_repetir(obj_num, surf, ctm, sh_val->u.stream.data_len);
        /* con máscara suave se busca después de hacerla: su grupo puede pintar otra malla, que echa a esta de la caché */
        float *cached = smask_dict ? NULL : bp_sh_cache_lookup(doc, obj_num, surf->w, surf->h, ctm);
        bool tight_mem = (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 192u * 1024u * 1024u);
        if (!cached && !smask_dict && !clip_mask && alpha >= 0.9999f && bm == BP_BM_NORMAL && tight_mem) {
            bp_render_shading_type5(doc, arena, sh_val, ctm, NULL, 1.0f, BP_BM_NORMAL, surf, num_threads);
            return;
        }
        /* Evaluate SMask BEFORE allocating shading buffer so mrgba shrinks to lum first */
        const float *lum = bp_mascara_suave(doc, arena, fc, smask_dict, smask_ctm, resources, clip_mask, surf, caja,
                                            num_threads, depth, &propia);
        const int64_t trabajo = bp_cupo.trabajo + repetir; /* con lo que ha costado la máscara, que no se queda guardada */
        if (smask_dict) cached = bp_sh_cache_lookup(doc, obj_num, surf->w, surf->h, ctm);
        if (!cached && tight_mem) {
            size_t npx = (size_t)surf->w * (size_t)surf->h;
            uint8_t *srgba8 = (uint8_t *)bp_calloc_grande(npx * 4u, 1);
            if (!srgba8) {
                bp_pintura_perdida();
                free(propia);
                return;
            }
            bp_render_shading_type5_rgba8(doc, arena, sh_val, ctm, surf->w, surf->h, srgba8, num_threads);
            const float inv255 = 1.0f / 255.0f;
            for (size_t i = 0; i < npx; i++) {
                const int px = (int)(i % (size_t)surf->w), py = (int)(i / (size_t)surf->w);
                if (px < caja[0] || px >= caja[2] || py < caja[1] || py >= caja[3]) continue;
                uint8_t sa8 = srgba8[i * 4u + 3u];
                if (sa8 == 0u) continue;
                float a = alpha * ((float)sa8 * inv255);
                if (lum) a *= lum[i];
                if (a <= 1e-6f) continue;
                bp_composite_pixel(surf, (int)i,
                                   (float)srgba8[i * 4u + 0u] * inv255,
                                   (float)srgba8[i * 4u + 1u] * inv255,
                                   (float)srgba8[i * 4u + 2u] * inv255,
                                   a, bm);
            }
            free(srgba8);
            free(propia);
            return;
        }
        bool owns = false;
        if (!cached) {
            size_t npx = (size_t)surf->w * (size_t)surf->h;
            float *srgba = (float *)bp_calloc_grande(npx * 4u, sizeof(float));
            if (!srgba) {
                bp_pintura_perdida();
                free(propia);
                return;
            }
            bp_surface ts = {surf->w, surf->h, srgba, false, NULL, surf->muestras};
            const unsigned reservas = bp_reserva_faltas();
            bp_render_shading_type5(doc, arena, sh_val, ctm, NULL, 1.0f, BP_BM_NORMAL, &ts, num_threads);
            if (obj_num > 0 && !tight_mem && !bp_dec_agotada(doc) && bp_reserva_faltas() == reservas) {
                cached = bp_sh_cache_insert(doc, obj_num, surf->w, surf->h, ctm, srgba, &owns);
            } else {
                cached = srgba;
                owns = true;
            }
        }
        bp_surface ts = {surf->w, surf->h, cached, false, NULL, surf->muestras};
        bp_composite_surface_caja(surf, &ts, caja, lum, alpha, bm, num_threads);
        bp_cupo.trabajo = trabajo;
        free(propia);
        if (owns) free(cached);
        else bp_sh_cache_soltar(doc, cached);
        return;
    }

    if ((sh_type == 4 || sh_type == 6 || sh_type == 7) && sh_val->type == BP_VAL_STREAM) {
        /* Mallas de triángulos y de parches (kripta_mallas_4_6_7.inc). */
        if (smask_dict != NULL) {
            size_t npx = (size_t)surf->w * (size_t)surf->h;
            float *srgba = (float *)bp_calloc_grande(npx * 4u, sizeof(float));
            if (!srgba) {
                bp_pintura_perdida();
                return;
            }
            bp_surface ts = {surf->w, surf->h, srgba, false, NULL, surf->muestras};
            bp_render_shading_mesh(doc, arena, sh_val, ctm, NULL, NULL, 1.0f, BP_BM_NORMAL, &ts, num_threads);
            const float *lum = bp_mascara_suave(doc, arena, fc, smask_dict, smask_ctm, resources, clip_mask, surf, caja,
                                                num_threads, depth, &propia);
            bp_composite_surface_caja(surf, &ts, caja, lum, alpha, bm, num_threads);
            free(propia);
            free(srgba);
        } else {
            bp_render_shading_mesh(doc, arena, sh_val, ctm, clip_mask, limite, alpha, bm, surf, num_threads);
        }
        return;
    }

    /* La función se evalúa en cada píxel del tipo 1, y en una tabla en los demás: unos ocho bytes de su programa, un paso. De la
     * superficie solo cuenta la caja que deja ver el recorte. */
    const bp_val *fn = bp_dict_get_resolved(doc, arena, sh_dict, "Function");
    const int64_t npasos = fn && fn->type == BP_VAL_STREAM ? (int64_t)(fn->u.stream.data_len / 8u) : 0;
    int vista[4] = {0, 0, surf->w, surf->h};
    if (bp_cupo.midiendo) bp_caja_recorte(clip_mask, surf->w, surf->h, vista);
    const int64_t area = vista[0] < vista[2] && vista[1] < vista[3] ? (int64_t)(vista[2] - vista[0]) * (vista[3] - vista[1]) : 0;
    bp_cupo.trabajo += area + (sh_type == 1 ? area : 256) * npasos;

    if (smask_dict != NULL) {
        /* El sombreado se pinta aparte, sin el recorte pero solo en su caja: dentro es 255, que no cambia el alfa. */
        size_t npx = (size_t)surf->w * (size_t)surf->h;
        float *srgba = (float *)malloc(npx * 4u * sizeof(float));
        uint8_t *dentro = clip_mask ? (uint8_t *)calloc(npx, 1) : NULL;
        if (!srgba || (clip_mask && !dentro)) {
            bp_pintura_perdida();
            free(srgba);
            free(dentro);
            return;
        }
        for (int y = caja[1]; dentro && y < caja[3]; y++)
            memset(dentro + (size_t)y * (size_t)surf->w + (size_t)caja[0], 255, (size_t)(caja[2] - caja[0]));
        static const float transparente[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        bp_caja_poner(srgba, npx, surf->w, caja, transparente, num_threads);
        bp_surface ts = {surf->w, surf->h, srgba, false, NULL, surf->muestras};
        if (sh_type == 1) {
            bp_render_shading_type1(doc, arena, sh_dict, ctm, dentro, surf->w, surf->h,
                                    1.0f, BP_BM_NORMAL, &ts, num_threads);
        } else if (sh_type == 2 || sh_type == 3) {
            bp_render_shading_type2_3(doc, arena, sh_dict, ctm, dentro, caja,
                                      1.0f, BP_BM_NORMAL, &ts, num_threads);
        }
        free(dentro);
        const float *lum = bp_mascara_suave(doc, arena, fc, smask_dict, smask_ctm, resources, clip_mask, surf, caja,
                                            num_threads, depth, &propia);
        bp_composite_surface_caja(surf, &ts, caja, lum, alpha, bm, num_threads);
        free(propia);
        free(srgba);
    } else {
        if (sh_type == 1) {
            bp_render_shading_type1(doc, arena, sh_dict, ctm, clip_mask, surf->w, surf->h,
                                    alpha, bm, surf, num_threads);
        } else if (sh_type == 2 || sh_type == 3) {
            (bp_ko_solo_forma() ? bp_shading23_forma : bp_render_shading_type2_3)(doc, arena, sh_dict, ctm, clip_mask, viva, alpha, bm, surf,
                                                                                             num_threads);
        }
    }
}

/* Un sombreado con su /BBox, que recorta mientras se pinta, además del recorte en curso (ISO 32000-1, tabla 78). Los
 * tipos 1 a 3 la miran en cada píxel; las mallas (4 a 7), con la caja como una ruta más del recorte. */
static void bp_render_shading(bp_doc *doc, bp_arena *arena, bp_func_cache *fc,
                              const bp_val *sh_val, const bp_val *resources,
                              bp_mat ctm, bp_mat smask_ctm, const bp_val *smask_dict,
                              const uint8_t *clip_mask, const int *viva, float alpha, bp_blend_mode bm,
                              bp_surface *surf, int num_threads, int depth) {
    uint8_t *dentro = NULL;
    int limite[4] = {0, 0, surf->w, surf->h};
    double b[4];
    if (sh_val && sh_val->type == BP_VAL_STREAM &&
        bp_read_rect(doc, arena, bp_dict_get_resolved(doc, arena, sh_val->u.stream.dict, "BBox"), b)) {
        const int tipo = (int)bp_val_int(bp_dict_get_resolved(doc, arena, sh_val->u.stream.dict, "ShadingType"), 0);
        if (tipo >= 4 && tipo <= 7) {
            const size_t w = (size_t)surf->w, npx = w * (size_t)surf->h;
            /* Las esquinas tal cual, sin restar y volver a sumar (con coordenadas enormes se perdería la otra), y finitas. */
            for (int i = 0; i < 4; i++) b[i] = b[i] < -1e15 ? -1e15 : b[i] > 1e15 ? 1e15 : b[i];
            bp_path caja;
            bp_path_init(&caja);
            bp_path_move(&caja, b[0], b[1]);
            bp_path_line(&caja, b[2], b[1]);
            bp_path_line(&caja, b[2], b[3]);
            bp_path_line(&caja, b[0], b[3]);
            bp_path_close(&caja);
            /* Los tipos 4, 6 y 7 sin máscara suave no miran nada fuera de la caja: el coste es el de ella, no el de la
             * página. El tipo 5 y la máscara suave recorren la superficie entera. */
            const bool parcial = tipo != 5 && !smask_dict && bp_rast_recorte_caja(&caja, ctm, surf->w, surf->h, limite);
            if (!parcial) {
                limite[0] = limite[1] = 0;
                limite[2] = surf->w;
                limite[3] = surf->h;
            } else if (limite[0] >= limite[2] || limite[1] >= limite[3]) {
                bp_path_free(&caja);
                return;
            }
            dentro = (uint8_t *)malloc(npx);
            if (!dentro) {
                bp_pintura_perdida();
                bp_path_free(&caja);
                return;
            }
            const size_t f0 = (size_t)limite[1] * w, nf = (size_t)(limite[3] - limite[1]) * w;
            if (clip_mask) memcpy(dentro + f0, clip_mask + f0, nf);
            else memset(dentro + f0, 255, nf);
            bp_rast_clip_filas(&caja, ctm, false, dentro, surf->w, surf->h, limite[1], limite[3], num_threads);
            bp_path_free(&caja);
            clip_mask = dentro;
        }
    }
    int y0 = limite[1], y1 = limite[3];
    bp_utiles_de(surf, &y0, &y1);
    if (y0 < y1) {
        limite[1] = y0;
        limite[3] = y1;
    }
    bp_sombrear(doc, arena, fc, sh_val, resources, ctm, smask_ctm, smask_dict, clip_mask, limite, viva, alpha, bm, surf,
                num_threads, depth);
    free(dentro);
}

/* ==================== Streaming Content Stream Tokenizer ==================== */

enum {
    BP_CC_NORMAL = 0x00u,
    BP_CC_WS     = 0x01u,
    BP_CC_DELIM  = 0x02u,
    BP_CC_STOP   = 0x03u, /* WS | DELIM */
    BP_CC_DIGIT  = 0x04u,
    BP_CC_SIGN   = 0x08u,
    BP_CC_DOT    = 0x10u,
    BP_CC_NUM0   = 0x1Cu  /* DIGIT | SIGN | DOT */
};

static const uint8_t bp_cc[256] = {
    /* 0x00 NUL */ BP_CC_WS,    0, 0, 0, 0, 0, 0, 0,
    /* 0x08 BS  */ 0, BP_CC_WS /* \t */, BP_CC_WS /* \n */, 0, BP_CC_WS /* \f */, BP_CC_WS /* \r */, 0, 0,
    /* 0x10     */ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    /* 0x20 SP  */ BP_CC_WS, 0, 0, 0, 0, BP_CC_DELIM /* % */, 0, 0,
    /* 0x28 (   */ BP_CC_DELIM, BP_CC_DELIM /* ) */, 0, BP_CC_SIGN /* + */, 0, BP_CC_SIGN /* - */, BP_CC_DOT /* . */, BP_CC_DELIM /* / */,
    /* 0x30 0-7 */ BP_CC_DIGIT, BP_CC_DIGIT, BP_CC_DIGIT, BP_CC_DIGIT, BP_CC_DIGIT, BP_CC_DIGIT, BP_CC_DIGIT, BP_CC_DIGIT,
    /* 0x38 8-9 */ BP_CC_DIGIT, BP_CC_DIGIT, 0, 0, BP_CC_DELIM /* < */, 0, BP_CC_DELIM /* > */, 0,
    /* 0x40     */ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    /* 0x50     */ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, BP_CC_DELIM /* [ */, 0, BP_CC_DELIM /* ] */, 0, 0,
    /* 0x60     */ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    /* 0x70     */ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, BP_CC_DELIM /* { */, 0, BP_CC_DELIM /* } */, 0, 0
};

#define BP_OP1(a)       ((uint32_t)(uint8_t)(a))
#define BP_OP2(a, b)    ((uint32_t)(uint8_t)(a) | ((uint32_t)(uint8_t)(b) << 8))
#define BP_OP3(a, b, c) ((uint32_t)(uint8_t)(a) | ((uint32_t)(uint8_t)(b) << 8) | ((uint32_t)(uint8_t)(c) << 16))

typedef enum bp_tok_kind {
    TOK_NONE = 0,
    TOK_NUM,
    TOK_NAME,
    TOK_STR,
    TOK_BOOL,
    TOK_NULL,
    TOK_ARRAY,
    TOK_DICT,
    TOK_OP
} bp_tok_kind;

typedef struct bp_op_val {
    uint32_t kind;
    uint32_t op_code;
    union {
        double num;
        int64_t b;
        struct { size_t off; size_t len; } str;
        struct { size_t start; size_t count; } arr;
    } u;
} bp_op_val;

typedef struct bp_tok_buf {
    uint8_t *str_buf;
    size_t str_len;
    size_t str_cap;

    bp_op_val *arr_buf;
    size_t arr_len;
    size_t arr_cap;
} bp_tok_buf;

static inline const char *bp_op_name(const bp_tok_buf *tb, const bp_op_val *v) {
    return v->u.str.off < tb->str_len ? (const char *)(tb->str_buf + v->u.str.off) : ""; /* sin memoria no se guardó */
}

static void bp_tok_buf_init(bp_tok_buf *tb) {
    tb->str_cap = 4096;
    tb->str_buf = (uint8_t *)malloc(tb->str_cap);
    if (!tb->str_buf) tb->str_cap = 0; /* sin memoria: se vuelve a pedir al añadir */
    tb->str_len = 0;

    tb->arr_cap = 256;
    tb->arr_buf = (bp_op_val *)malloc(tb->arr_cap * sizeof(bp_op_val));
    if (!tb->arr_buf) tb->arr_cap = 0;
    tb->arr_len = 0;
}

static void bp_tok_buf_free(bp_tok_buf *tb) {
    free(tb->str_buf);
    free(tb->arr_buf);
}

static inline void bp_tok_buf_reset(bp_tok_buf *tb) {
    tb->str_len = 0;
    tb->arr_len = 0;
}

static bool bp_tok_append_byte(bp_tok_buf *tb, uint8_t c) {
    if (tb->str_len >= tb->str_cap) {
        size_t nc = tb->str_cap ? tb->str_cap * 2 : 4096;
        uint8_t *nb = (uint8_t *)realloc(tb->str_buf, nc);
        if (!nb) return false;
        tb->str_buf = nb;
        tb->str_cap = nc;
    }
    tb->str_buf[tb->str_len++] = c;
    return true;
}

static bool bp_tok_append_arr(bp_tok_buf *tb, const bp_op_val *v) {
    if (tb->arr_len >= tb->arr_cap) {
        size_t nc = tb->arr_cap ? tb->arr_cap * 2 : 256;
        bp_op_val *nb = (bp_op_val *)realloc(tb->arr_buf, nc * sizeof(bp_op_val));
        if (!nb) return false;
        tb->arr_buf = nb;
        tb->arr_cap = nc;
    }
    tb->arr_buf[tb->arr_len++] = *v;
    return true;
}

static inline bool bp_is_ws(uint8_t c) {
    return (bp_cc[c] & BP_CC_WS) != 0;
}

static inline bool bp_is_delim(uint8_t c) {
    return (bp_cc[c] & BP_CC_DELIM) != 0;
}

static inline int bp_hex_val(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

#include "contenido/kripta_lectura_adelantada.inc"

/* ==================== Streaming Content Reader (Zero-Copy Double-Buffer) ==================== */

#define BP_CR_PROD_SIZE     (1024u * 1024u)
#define BP_CR_REFILL_THRESH (65536u)
#define BP_CR_BUF_SIZE      (BP_CR_REFILL_THRESH + BP_CR_PROD_SIZE)
/* El primer trozo es corto, para empezar enseguida, y el segundo acaba el que sería el primero: nunca se espera más que con él. */
#define BP_CR_PRIMERO       (2u * BP_CR_REFILL_THRESH)
/* Los demás, también cortos: el hilo que infla lee cada uno por adelantado (kripta_lectura_adelantada.inc) antes de entregarlo. */
#define BP_CR_TROZO         (4u * BP_CR_REFILL_THRESH)

typedef enum bp_cr_mode {
    BP_CR_NONE = 0,
    BP_CR_RAW,
    BP_CR_FLATE,
    BP_CR_MEM
} bp_cr_mode;

typedef struct bp_cr_seg {
    bp_cr_mode mode;
    size_t off;
    size_t len;
    uint8_t *mem_buf;
    size_t mem_len;
} bp_cr_seg;

typedef struct bp_content_reader {
    bp_doc *doc;
    const bp_val **stms; /* los n_stms que lee, de quien lo abre */
    int n_stms;
    bp_cr_seg *segs;
    int n_segs;
    int cur_idx;

    uint8_t *bufs[2];
    int active_idx;
    uint8_t *buf; /* points to bufs[active_idx] */
    size_t cap;
    bool eof;
    bool need_sep;

    bp_cr_mode mode;
    size_t raw_off;
    size_t raw_rem;
    bp_flate_stream *flate;
    size_t queda; /* lo que aún se puede inflar, entre todos (bp_dec_otro) */
    size_t tope;  /* lo que se podía al empezar; 0 si ya se ha ampliado (bp_largo_medir) */
    uint8_t *mem_buf;
    size_t mem_pos;
    size_t mem_len;

    /* Background producer thread */
    int prod_idx;
    size_t prod_len;
    bool prod_ready;
    bool prod_eof;
    bool prod_stop;
    bool has_thread;
    pthread_t prod_tid;
    pthread_mutex_t mu;
    pthread_cond_t cv_prod;
    pthread_cond_t cv_cons;

    /* Lectura adelantada: el hilo que infla deja la del trozo b en la[b % 3]; el intérprete tiene dos, la que acaba y la que empieza. */
    bp_la la[3];
    unsigned leidos; /* trozos ya en manos del intérprete */
    bp_la_cola cola;
    bool cola_nueva; /* ha cambiado la cola: hay que volver a mirarla */
    bool rota;       /* los búferes ya no van a la par de los trozos */
} bp_content_reader;


static void bp_cr_close_cur(bp_content_reader *cr) {
    if (cr->flate) {
        bp_flate_stream_close(cr->flate);
        cr->flate = NULL;
    }
    if (cr->mem_buf) {
        free(cr->mem_buf);
        cr->mem_buf = NULL;
    }
    cr->mem_pos = 0;
    cr->mem_len = 0;
    cr->raw_rem = 0;
    cr->mode = BP_CR_NONE;
}

static bool bp_cr_open_next(bp_content_reader *cr) {
    bp_cr_close_cur(cr);
    while (cr->cur_idx < cr->n_segs) {
        bp_cr_seg *seg = &cr->segs[cr->cur_idx++];
        if (seg->mode == BP_CR_RAW) {
            cr->mode = BP_CR_RAW;
            cr->raw_off = seg->off;
            cr->raw_rem = seg->len;
            return true;
        }
        if (seg->mode == BP_CR_FLATE) {
            cr->flate = bp_flate_stream_open(cr->doc, seg->off, seg->len);
            if (cr->flate) {
                bp_flate_stream_tope(cr->flate, cr->queda);
                cr->mode = BP_CR_FLATE;
                return true;
            }
        }
        if (seg->mode == BP_CR_MEM && seg->mem_buf && seg->mem_len > 0) {
            cr->mode = BP_CR_MEM;
            cr->mem_buf = seg->mem_buf;
            seg->mem_buf = NULL;
            cr->mem_pos = 0;
            cr->mem_len = seg->mem_len;
            return true;
        }
        free(seg->mem_buf);
        seg->mem_buf = NULL;
    }
    return false;
}

struct bp_largo_copia;
static size_t bp_largo_medir(bp_doc *doc, const bp_cr_seg *segs, int n, size_t tope, struct bp_largo_copia *copia);

static size_t bp_cr_fill_chunk(bp_content_reader *cr, uint8_t *dst, size_t dst_cap, bool *eof_out) {
    size_t pos = 0;
    bool hit_eof = false;
    while (pos < dst_cap) {
        if (cr->need_sep) {
            dst[pos++] = ' ';
            cr->need_sep = false;
            continue;
        }
        if (cr->mode == BP_CR_NONE) {
            if (!bp_cr_open_next(cr)) {
                hit_eof = true;
                break;
            }
        }
        size_t want = dst_cap - pos;
        if (cr->mode == BP_CR_RAW) {
            size_t chunk = want < cr->raw_rem ? want : cr->raw_rem;
            if (chunk > 0) {
                int64_t r = bp_doc_read_bytes(cr->doc, dst + pos, chunk, cr->raw_off);
                if (r > 0) {
                    pos += (size_t)r;
                    cr->raw_off += (size_t)r;
                    cr->raw_rem -= (size_t)r;
                } else {
                    cr->raw_rem = 0;
                }
            }
            if (cr->raw_rem == 0) {
                bp_cr_close_cur(cr);
                if (cr->cur_idx < cr->n_segs) cr->need_sep = true;
            }
        } else if (cr->mode == BP_CR_FLATE) {
            bool seof = false;
            if (want >= cr->queda && cr->tope > 0) { /* se llega al tope: ¿cuánto era de blancos y comentarios? */
                cr->queda += bp_largo_medir(cr->doc, cr->segs, cr->n_segs, cr->tope, NULL) - cr->tope;
                cr->tope = 0;
                bp_flate_stream_tope(cr->flate, cr->queda);
            }
            int64_t r = bp_flate_stream_read(cr->flate, dst + pos, want, &seof);
            if (r > 0) {
                pos += (size_t)r;
                cr->queda -= (size_t)r;
            }
            if (seof || r <= 0) {
                bp_cr_close_cur(cr);
                if (cr->cur_idx < cr->n_segs) cr->need_sep = true;
            }
        } else if (cr->mode == BP_CR_MEM) {
            size_t avail = cr->mem_len - cr->mem_pos;
            size_t chunk = want < avail ? want : avail;
            if (chunk > 0) {
                memcpy(dst + pos, cr->mem_buf + cr->mem_pos, chunk);
                pos += chunk;
                cr->mem_pos += chunk;
            }
            if (cr->mem_pos >= cr->mem_len) {
                bp_cr_close_cur(cr);
                if (cr->cur_idx < cr->n_segs) cr->need_sep = true;
            }
        }
    }
    *eof_out = hit_eof;
    return pos;
}

static void *bp_cr_producer_worker(void *arg) {
    bp_content_reader *cr = (bp_content_reader *)arg;
    unsigned turno = 0;
    for (;;) {
        pthread_mutex_lock(&cr->mu);
        while (cr->prod_ready && !cr->prod_stop) {
            pthread_cond_wait(&cr->cv_prod, &cr->mu);
        }
        if (cr->prod_stop) {
            pthread_mutex_unlock(&cr->mu);
            break;
        }
        int target_idx = cr->prod_idx;
        pthread_mutex_unlock(&cr->mu);

        bool eof = false;
        const size_t pide = turno == 0 ? BP_CR_PRIMERO : BP_CR_TROZO;
        size_t got = bp_cr_fill_chunk(cr, cr->bufs[target_idx] + BP_CR_REFILL_THRESH, pide, &eof);
        bp_la *const l = &cr->la[turno % 3u];
        l->n_tirada = 0;
        if (got >= BP_LA_TROZO && bp_la_compensa(cr->bufs[target_idx] + BP_CR_REFILL_THRESH, got) && bp_la_reservar(l, BP_CR_TROZO))
            bp_la_leer(l, cr->bufs[target_idx], BP_CR_REFILL_THRESH, BP_CR_REFILL_THRESH + got, turno == 0);
        turno++;

        pthread_mutex_lock(&cr->mu);
        cr->prod_len = got;
        cr->prod_eof = eof;
        cr->prod_ready = true;
        pthread_cond_signal(&cr->cv_cons);
        pthread_mutex_unlock(&cr->mu);
        if (eof) break;
    }
    return NULL;
}

/* Cómo se lee el flujo stm de un contenido: tal cual, inflándolo a trozos o, con otros filtros, entero (BP_CR_MEM). */
static bp_cr_mode bp_cr_modo(bp_doc *doc, bp_arena *arena, const bp_val *stm) {
    const bp_val *dict = stm->u.stream.dict;
    bp_val *filter_val = dict ? bp_dict_get_resolved(doc, arena, dict, "Filter") : NULL;
    bp_val *dp_val = dict ? bp_dict_get_resolved(doc, arena, dict, "DecodeParms") : NULL;
    if (!dp_val && dict) dp_val = bp_dict_get_resolved(doc, arena, dict, "DP");

    bool is_raw = false;
    bool is_flate = false;
    if (!filter_val) {
        is_raw = true;
    } else if (filter_val->type == BP_VAL_NAME) {
        if (strcmp(filter_val->u.str.s, "FlateDecode") == 0 ||
            strcmp(filter_val->u.str.s, "Fl") == 0) {
            is_flate = true;
        }
    } else if (filter_val->type == BP_VAL_ARRAY && filter_val->u.arr.len == 0) {
        is_raw = true;
    } else if (filter_val->type == BP_VAL_ARRAY && filter_val->u.arr.len == 1) {
        bp_val *fv = bp_resolve(doc, arena, filter_val->u.arr.items[0]);
        if (fv && fv->type == BP_VAL_NAME &&
            (strcmp(fv->u.str.s, "FlateDecode") == 0 || strcmp(fv->u.str.s, "Fl") == 0)) {
            is_flate = true;
        }
        if (dp_val && dp_val->type == BP_VAL_ARRAY && dp_val->u.arr.len > 0) {
            dp_val = bp_resolve(doc, arena, dp_val->u.arr.items[0]);
        }
    }

    if (is_flate && dp_val && dp_val->type == BP_VAL_DICT) {
        int pred = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dp_val, "Predictor"), 1);
        if (pred > 1) is_flate = false;
    }
    return is_raw ? BP_CR_RAW : is_flate ? BP_CR_FLATE : BP_CR_MEM;
}

static bool bp_cr_init(bp_content_reader *cr, bp_doc *doc, bp_arena *arena,
                       const bp_val **streams, int n_streams) {
    memset(cr, 0, sizeof(*cr));
    cr->doc = doc;
    cr->stms = streams;
    cr->n_stms = n_streams;
    cr->cap = BP_CR_BUF_SIZE;
    cr->bufs[0] = (uint8_t *)malloc(cr->cap);
    cr->bufs[1] = (uint8_t *)malloc(cr->cap);
    cr->buf = cr->bufs[0];
    cr->active_idx = 0;
    cr->prod_idx = 1;
    cr->segs = (bp_cr_seg *)calloc((size_t)(n_streams > 0 ? n_streams : 1), sizeof(bp_cr_seg));
    if (!cr->bufs[0] || !cr->bufs[1] || !cr->segs) {
        free(cr->bufs[0]);
        free(cr->bufs[1]);
        free(cr->segs);
        cr->bufs[0] = cr->bufs[1] = cr->buf = NULL;
        cr->segs = NULL;
        return false;
    }

    /* Pre-resolve stream descriptors on main thread so producer never touches arena */
    uint64_t flate_bytes = 0;
    for (int i = 0; i < n_streams; i++) {
        const bp_val *stm = streams[i];
        if (!stm || stm->type != BP_VAL_STREAM) continue;
        size_t off = stm->u.stream.data_off;
        size_t len = stm->u.stream.data_len;
        if (off > doc->data_len || len > doc->data_len - off) continue;

        const bp_cr_mode modo = bp_cr_modo(doc, arena, stm);
        bp_cr_seg *seg = &cr->segs[cr->n_segs];
        if (modo == BP_CR_RAW) {
            seg->mode = BP_CR_RAW;
            seg->off = off;
            seg->len = len;
            cr->n_segs++;
        } else if (modo == BP_CR_FLATE) {
            seg->mode = BP_CR_FLATE;
            seg->off = off;
            seg->len = len;
            flate_bytes += len;
            cr->n_segs++;
        } else {
            size_t mlen = 0;
            uint8_t *mbuf = bp_decode_stream(doc, arena, stm, &mlen);
            if (mbuf && mlen > 0) {
                seg->mode = BP_CR_MEM;
                seg->mem_buf = mbuf;
                seg->mem_len = mlen;
                cr->n_segs++;
            } else {
                free(mbuf);
            }
        }
    }

    cr->queda = cr->tope = bp_dec_otro(flate_bytes);

    if (cr->n_segs == 0) {
        cr->eof = true;
        return true;
    }

    pthread_mutex_init(&cr->mu, NULL);
    pthread_cond_init(&cr->cv_prod, NULL);
    pthread_cond_init(&cr->cv_cons, NULL);
    if (bp_hilo_crear(&cr->prod_tid, NULL, bp_cr_producer_worker, cr) == 0) {
        cr->has_thread = true;
    } else {
        pthread_cond_destroy(&cr->cv_cons);
        pthread_cond_destroy(&cr->cv_prod);
        pthread_mutex_destroy(&cr->mu);
    }
    return true;
}

static void bp_cr_destroy(bp_content_reader *cr) {
    if (!cr) return;
    if (cr->has_thread) {
        pthread_mutex_lock(&cr->mu);
        cr->prod_stop = true;
        pthread_cond_signal(&cr->cv_prod);
        pthread_mutex_unlock(&cr->mu);
        pthread_join(cr->prod_tid, NULL);
        pthread_cond_destroy(&cr->cv_cons);
        pthread_cond_destroy(&cr->cv_prod);
        pthread_mutex_destroy(&cr->mu);
        cr->has_thread = false;
    }
    for (int i = 0; i < 3; i++) bp_la_liberar(&cr->la[i]);
    bp_cr_close_cur(cr);
    if (cr->segs) {
        for (int i = 0; i < cr->n_segs; i++) free(cr->segs[i].mem_buf);
        free(cr->segs);
        cr->segs = NULL;
    }
    free(cr->bufs[0]);
    free(cr->bufs[1]);
    cr->bufs[0] = cr->bufs[1] = cr->buf = NULL;
}

static void bp_cr_refill(bp_content_reader *cr, const uint8_t **pp, const uint8_t **pend) {
    if (!cr || cr->eof) return;
    size_t rem = (size_t)(*pend - *pp);

    if (cr->has_thread) {
        pthread_mutex_lock(&cr->mu);
        while (!cr->prod_ready) {
            pthread_cond_wait(&cr->cv_cons, &cr->mu);
        }
        int new_idx = cr->prod_idx;
        size_t got = cr->prod_len;
        bool peof = cr->prod_eof;
        int old_idx = cr->active_idx;

        if (rem <= BP_CR_REFILL_THRESH) {
            uint8_t *dst_start = cr->bufs[new_idx] + BP_CR_REFILL_THRESH - rem;
            if (!cr->rota) { /* lo que queda del trozo anterior se muda, y con ello su base */
                bp_la_cola *c = &cr->cola;
                c->n = c->i = 0;
                c->t = 0;
                if (rem > 0 && cr->leidos > 0) {
                    c->l[0] = &cr->la[(cr->leidos - 1u) % 3u];
                    c->base[c->n++] = dst_start - (*pp - cr->buf);
                }
                c->l[c->n] = &cr->la[cr->leidos++ % 3u];
                c->base[c->n++] = cr->bufs[new_idx];
                cr->cola_nueva = true;
            }
            if (rem > 0) memcpy(dst_start, *pp, rem);
            cr->active_idx = new_idx;
            cr->buf = cr->bufs[new_idx];
            if (!peof) {
                cr->prod_idx = old_idx;
                cr->prod_ready = false;
                pthread_cond_signal(&cr->cv_prod);
            }
            pthread_mutex_unlock(&cr->mu);
            cr->eof = peof;
            *pp = dst_start;
            *pend = cr->bufs[new_idx] + BP_CR_REFILL_THRESH + got;
            return;
        }
        /* Rare case: rem > BP_CR_REFILL_THRESH (e.g. inside huge token) */
        cr->cola.n = 0; /* hasta el final lee el intérprete */
        cr->cola_nueva = cr->rota = true;
        if (rem > 0 && *pp != cr->buf) memmove(cr->buf, *pp, rem);
        size_t space = cr->cap - rem;
        size_t take = got < space ? got : space;
        if (take > 0) memcpy(cr->buf + rem, cr->bufs[new_idx] + BP_CR_REFILL_THRESH, take);
        if (take < got) {
            memmove(cr->bufs[new_idx] + BP_CR_REFILL_THRESH,
                    cr->bufs[new_idx] + BP_CR_REFILL_THRESH + take, got - take);
            cr->prod_len = got - take;
            peof = false;
        } else if (!peof) {
            cr->prod_ready = false;
            pthread_cond_signal(&cr->cv_prod);
        }
        pthread_mutex_unlock(&cr->mu);
        cr->eof = peof;
        *pp = cr->buf;
        *pend = cr->buf + rem + take;
        return;
    }

    if (rem > 0 && *pp != cr->buf) {
        memmove(cr->buf, *pp, rem);
    }
    bool peof = false;
    size_t got = bp_cr_fill_chunk(cr, cr->buf + rem, cr->cap - rem, &peof);
    cr->eof = peof;
    *pp = cr->buf;
    *pend = cr->buf + rem + got;
}

/* Una racha larga de blancos, de 64 en 64 (el compilador vectoriza el bucle de dentro). Aparte, para no cargar con ella
 * el salto de siempre, que es de uno o dos. */
static __attribute__((noinline)) const uint8_t *bp_saltar_racha_ws(const uint8_t *p, const uint8_t *end) {
    while (end - p >= 64) {
        uint8_t otro = 0;
        for (int i = 0; i < 64; i++) {
            const uint8_t c = p[i];
            otro |= (uint8_t)!((c == ' ') | (c == '\0') | (c == '\n') | (c == '\r') | (c == '\t') | (c == '\f'));
        }
        if (otro) break;
        p += 64;
    }
    while (p < end && (bp_cc[*p] & BP_CC_WS)) p++;
    return p;
}

#include "contenido/kripta_contenido_largo.inc"

static inline void bp_skip_ws_comments_cr(const uint8_t **pp, const uint8_t **pend, bp_content_reader *cr) {
    const uint8_t *p = *pp;
    const uint8_t *end = *pend;
    for (;;) {
        const uint8_t *racha = end - p > 16 ? p + 16 : end;
        while (p < racha && (bp_cc[*p] & BP_CC_WS)) p++;
        if (p == racha && p < end) p = bp_saltar_racha_ws(p, end);
        if (p < end && *p == '%') {
            p++;
            for (;;) {
                while (p < end && *p != '\n' && *p != '\r') p++;
                if (p < end || !cr || cr->eof) break;
                bp_cr_refill(cr, &p, &end);
                if (p >= end) break;
            }
            continue;
        }
        if (p >= end && cr && !cr->eof) {
            bp_cr_refill(cr, &p, &end);
            if (p < end) continue;
        }
        break;
    }
    *pp = p;
    *pend = end;
}

/* Salta lo que queda de un diccionario en línea, desde después de `<<` hasta después de su `>>`. Dentro de una cadena, de
 * una cadena hexadecimal o de un comentario (ISO 32000-1, 7.2.3) no cuentan los delimitadores. */
static void bp_saltar_dict_cr(const uint8_t **pp, const uint8_t **pend, bp_content_reader *cr) {
    const uint8_t *p = *pp;
    const uint8_t *end = *pend;
    int dic = 1, cad = 0; /* diccionarios y paréntesis abiertos */
    bool hex = false, com = false;
    while (dic > 0) {
        if (p + 1 >= end && cr && !cr->eof) bp_cr_refill(cr, &p, &end);
        if (p >= end) break;
        const uint8_t c = *p, d = p + 1 < end ? p[1] : 0;
        p++;
        if (com) {
            com = c != '\n' && c != '\r';
        } else if (cad > 0) {
            if (c == '\\' && p < end) p++;
            else if (c == '(') cad++;
            else if (c == ')') cad--;
        } else if (hex) {
            hex = c != '>';
        } else if (c == '%') {
            com = true;
        } else if (c == '(') {
            cad = 1;
        } else if (c == '<' && d == '<') {
            dic++;
            p++;
        } else if (c == '<') {
            hex = true;
        } else if (c == '>' && d == '>') {
            dic--;
            p++;
        }
    }
    *pp = p;
    *pend = end;
}

/* Arrays anidados en un flujo de contenido: los operandos de PDF anidan como mucho un nivel ([..] TJ, [..] d), y
 * los arrays interiores no se guardan. Pasado este nivel, un '[' se salta y su contenido se aplana, sin recursión:
 * cientos de miles de '[' seguidos desbordarían la pila. */
#define BP_CONTENT_ARRAY_MAX_DEPTH 32

static bp_op_val bp_next_token_cr_n(const uint8_t **pp, const uint8_t **pend,
                                    bp_content_reader *cr, bp_tok_buf *tb, char op_out[32], int nivel) {
    bp_op_val tok;
    tok.kind = TOK_NONE;
    op_out[0] = '\0';

retry:
    bp_skip_ws_comments_cr(pp, pend, cr);
    const uint8_t *p = *pp;
    const uint8_t *end = *pend;
    if (p >= end) return tok;

    if (cr && !cr->eof && (size_t)(end - p) < BP_CR_REFILL_THRESH) {
        bp_cr_refill(cr, &p, &end);
        *pp = p;
        *pend = end;
        if (p >= end) return tok;
    }

    uint8_t c = *p;

    /* Name: /... */
    if (c == '/') {
        p++;
        size_t start = tb->str_len;
        while (p < end && !(bp_cc[*p] & BP_CC_STOP)) {
            uint8_t ch = *p++;
            if (ch == '#' && p + 1 < end) {
                int h1 = bp_hex_val(p[0]), h2 = bp_hex_val(p[1]);
                if (h1 >= 0 && h2 >= 0) {
                    ch = (uint8_t)((h1 << 4) | h2);
                    p += 2;
                }
            }
            bp_tok_append_byte(tb, ch);
        }
        size_t n = tb->str_len - start;
        const bool entero = bp_tok_append_byte(tb, '\0');
        if (!entero) n = 0;
        tok.kind = TOK_NAME;
        tok.u.str.off = entero ? start : SIZE_MAX; /* sin memoria, el nombre vacío (bp_op_name) */
        tok.u.str.len = n;
        *pp = p;
        *pend = end;
        return tok;
    }

    /* Literal string: (...) */
    if (c == '(') {
        p++;
        size_t start = tb->str_len;
        int depth = 1;
        while (depth > 0) {
            if (p >= end) {
                if (cr && !cr->eof) {
                    bp_cr_refill(cr, &p, &end);
                    if (p < end) continue;
                }
                break;
            }
            uint8_t ch = *p++;
            if (ch == '(') {
                depth++;
                bp_tok_append_byte(tb, ch);
            } else if (ch == ')') {
                depth--;
                if (depth > 0) bp_tok_append_byte(tb, ch);
            } else if (ch == '\\') {
                if (p >= end && cr && !cr->eof) bp_cr_refill(cr, &p, &end);
                if (p >= end) break;
                uint8_t esc = *p++;
                if (esc == 'n') bp_tok_append_byte(tb, '\n');
                else if (esc == 'r') bp_tok_append_byte(tb, '\r');
                else if (esc == 't') bp_tok_append_byte(tb, '\t');
                else if (esc == 'b') bp_tok_append_byte(tb, '\b');
                else if (esc == 'f') bp_tok_append_byte(tb, '\f');
                else if (esc == '\r') {
                    if (p >= end && cr && !cr->eof) bp_cr_refill(cr, &p, &end);
                    if (p < end && *p == '\n') p++;
                } else if (esc == '\n') {
                    /* line continuation */
                } else if (esc >= '0' && esc <= '7') {
                    int oct = esc - '0';
                    if (p >= end && cr && !cr->eof) bp_cr_refill(cr, &p, &end);
                    if (p < end && *p >= '0' && *p <= '7') {
                        oct = (oct << 3) | (*p++ - '0');
                        if (p >= end && cr && !cr->eof) bp_cr_refill(cr, &p, &end);
                        if (p < end && *p >= '0' && *p <= '7') {
                            oct = (oct << 3) | (*p++ - '0');
                        }
                    }
                    bp_tok_append_byte(tb, (uint8_t)oct);
                } else {
                    bp_tok_append_byte(tb, esc);
                }
            } else if (ch == '\r') {
                bp_tok_append_byte(tb, '\n');
                if (p >= end && cr && !cr->eof) bp_cr_refill(cr, &p, &end);
                if (p < end && *p == '\n') p++;
            } else {
                bp_tok_append_byte(tb, ch);
            }
        }
        tok.kind = TOK_STR;
        tok.u.str.off = start;
        tok.u.str.len = tb->str_len - start;
        *pp = p;
        *pend = end;
        return tok;
    }

    /* Dict << ... >> or Hex string < ... > */
    if (c == '<') {
        if (p + 1 < end && p[1] == '<') {
            p += 2;
            bp_saltar_dict_cr(&p, &end, cr);
            tok.kind = TOK_DICT;
            *pp = p;
            *pend = end;
            return tok;
        }
        /* Hex string */
        p++;
        size_t start = tb->str_len;
        int hi = -1;
        for (;;) {
            if (p >= end) {
                if (cr && !cr->eof) {
                    bp_cr_refill(cr, &p, &end);
                    if (p < end) continue;
                }
                break;
            }
            uint8_t ch = *p++;
            if (ch == '>') break;
            int hv = bp_hex_val(ch);
            if (hv >= 0) {
                if (hi < 0) hi = hv;
                else {
                    bp_tok_append_byte(tb, (uint8_t)((hi << 4) | hv));
                    hi = -1;
                }
            }
        }
        if (hi >= 0) bp_tok_append_byte(tb, (uint8_t)(hi << 4));
        tok.kind = TOK_STR;
        tok.u.str.off = start;
        tok.u.str.len = tb->str_len - start;
        *pp = p;
        *pend = end;
        return tok;
    }

    /* Array: [ ... ] */
    if (c == '[') {
        p++;
        size_t start = tb->arr_len;
        size_t count = 0;
        for (;;) {
            bp_skip_ws_comments_cr(&p, &end, cr);
            if (p >= end) break;
            if (*p == ']') { p++; break; }
            if (*p == '[' && nivel >= BP_CONTENT_ARRAY_MAX_DEPTH) { p++; continue; }
            char sub_op[32];
            bp_op_val item = bp_next_token_cr_n(&p, &end, cr, tb, sub_op, nivel + 1);
            if (item.kind == TOK_NONE) break;
            if (item.kind != TOK_OP && item.kind != TOK_ARRAY) {
                if (bp_tok_append_arr(tb, &item)) count++;
            }
        }
        tok.kind = TOK_ARRAY;
        tok.u.arr.start = start;
        tok.u.arr.count = count;
        *pp = p;
        *pend = end;
        return tok;
    }

    /* Unexpected closing delimiter or procedure braces */
    if (c == ']' || c == '>' || c == ')' || c == '{' || c == '}') {
        p++;
        *pp = p;
        *pend = end;
        goto retry;
    }

    /* Single-pass Number: starts with +, -, ., or digit */
    if (bp_cc[c] & BP_CC_NUM0) {
        double val;
        bool has_digit;
        const uint8_t *q = bp_leer_numero(p, end, &val, &has_digit);
        if (has_digit) {
            q = bp_numero_resto(q, end);
            if (q == end || (bp_cc[*q] & BP_CC_STOP)) {
                tok.kind = TOK_NUM;
                tok.u.num = val;
                *pp = q;
                *pend = end;
                return tok;
            }
        }
    }

    /* Operator or keyword (true/false/null) */
    uint32_t code = 0;
    size_t n = 0;
    while (p < end && !(bp_cc[*p] & BP_CC_STOP)) {
        if (n < 4) code |= ((uint32_t)*p) << (n * 8u);
        if (n + 1 < 32) op_out[n] = (char)*p;
        n++;
        p++;
    }
    if (n < 32) op_out[n] = '\0';
    else op_out[31] = '\0';
    *pp = p;
    *pend = end;

    if (n == 4 && memcmp(op_out, "true", 4) == 0) {
        tok.kind = TOK_BOOL; tok.u.b = 1;
    } else if (n == 5 && memcmp(op_out, "false", 5) == 0) {
        tok.kind = TOK_BOOL; tok.u.b = 0;
    } else if (n == 4 && memcmp(op_out, "null", 4) == 0) {
        tok.kind = TOK_NULL;
    } else {
        tok.kind = TOK_OP;
        tok.op_code = (n <= 4) ? code : 0u;
    }
    return tok;
}

static bp_op_val bp_next_token_cr(const uint8_t **pp, const uint8_t **pend,
                                    bp_content_reader *cr, bp_tok_buf *tb, char op_out[32]) {
    return bp_next_token_cr_n(pp, pend, cr, tb, op_out, 0);
}

static inline double bp_op_num(const bp_op_val *ops, int n_ops, int idx, double def) {
    if (idx < 0 || idx >= n_ops) return def;
    return ops[idx].kind == TOK_NUM ? ops[idx].u.num : def;
}

/* La ruta que su dueño no va a usar después del trazo en curso: quien lo pinte puede quedársela (a70_ceder_trazo). */
static _Thread_local const bp_path *bp_ruta_suelta;

#ifdef KRIPTA_A70 /* A70 */
/* A70 (Kripta Studios, 2026-12-18): row-band painting of the pbin replay. Definitions in
 * kripta_pagina_franjas.inc, included after kripta_rects_franjas.inc. a70_tls is non-NULL only on the coordinating
 * thread while a registry is active and outside its direct (drained) sections. */
typedef struct a70_reg a70_reg;
static _Thread_local a70_reg *a70_tls;
struct bp_rect_batch;
static bool a70_try_fill(a70_reg *r, const bp_gstate *gs, const bp_path *path, bool even_odd,
                         bp_surface *surf, int num_threads);
static bool a70_try_stroke(a70_reg *r, const bp_gstate *gs, const bp_path *path, bp_surface *surf);
static void a70_drain(a70_reg *r);
static bool a70_try_rects(a70_reg *r, const struct bp_rect_batch *rb, const bp_gstate *gs,
                          bp_surface *surf, bool stroke);
static void a70_direct_begin(a70_reg *r);
static bool a70_ceder_trazo(a70_reg *r, const bp_gstate *gs, bp_path *path, bp_surface *surf);
static void a70_direct_end(a70_reg *r);
static void a70_clip_cow(a70_reg *r, bp_gstate *gs, int w, int h);
/* Antes de recortar la máscara de un estado que no es el de quien pinta: una copia propia y nada encolado. */
static inline void a70_recorte_aparte(bp_gstate *gs, int w, int h) {
    if (!a70_tls) return;
    a70_clip_cow(a70_tls, gs, w, h);
    a70_drain(a70_tls);
}
static inline void a70_saldar(void) {
    if (a70_tls) a70_drain(a70_tls);
}
/* Con lo encolado ya pintado, lo que sigue se pinta directamente hasta bp_bandas_volver con lo que devuelve. */
static inline void *bp_bandas_apartar(void) {
    a70_reg *const r = a70_tls;
    if (r) a70_direct_begin(r);
    return r;
}
static inline void bp_bandas_volver(void *r) {
    if (r) a70_direct_end((a70_reg *)r);
}
static inline bool bp_bandas_hay(void) { return a70_tls != NULL; }
#else
static inline void a70_saldar(void) {}
static inline void *bp_bandas_apartar(void) { return NULL; }
static inline void bp_bandas_volver(void *r) { (void)r; }
static inline bool bp_bandas_hay(void) { return false; }
static inline void a70_recorte_aparte(bp_gstate *gs, int w, int h) { (void)gs, (void)w, (void)h; }
#endif /* A70 */
/* ==================== Path & Paint Helpers ==================== */

static void bp_path_bbox_dev(const bp_path *p, bp_mat ctm, double *ox0, double *oy0, double *ox1, double *oy1) {
    double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
    for (int i = 0; i < p->pt_len; i++) {
        double dx, dy;
        bp_mat_apply(ctm, p->pts[i].x, p->pts[i].y, &dx, &dy);
        if (dx < x0) x0 = dx;
        if (dy < y0) y0 = dy;
        if (dx > x1) x1 = dx;
        if (dy > y1) y1 = dy;
    }
    *ox0 = x0; *oy0 = y0; *ox1 = x1; *oy1 = y1;
}

/* Caja [x0, y0, x1, y1) de w × h con los puntos de esta ruta y ctm en el dispositivo y margen + 2 píxeles alrededor; toda la
 * superficie si algún punto, o el margen, no es finito. */
static void bp_caja_ruta_margen(const bp_path *p, bp_mat ctm, double margen, int w, int h, int caja[4]) {
    double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
    bool finita = isfinite(margen);
    for (int i = 0; i < p->pt_len; i++) {
        double dx, dy;
        bp_mat_apply(ctm, p->pts[i].x, p->pts[i].y, &dx, &dy);
        if (!isfinite(dx) || !isfinite(dy)) {
            finita = false;
            break;
        }
        if (dx < x0) x0 = dx;
        if (dy < y0) y0 = dy;
        if (dx > x1) x1 = dx;
        if (dy > y1) y1 = dy;
    }
    caja[0] = caja[1] = 0;
    caja[2] = w;
    caja[3] = h;
    if (!finita) return;
    if (x0 > x1 || y0 > y1) {
        caja[2] = caja[3] = 0;
        return;
    }
    int bx0 = (int)floor(bp_clampd(x0 - margen, -4.0, w + 4.0)) - 2;
    int by0 = (int)floor(bp_clampd(y0 - margen, -4.0, h + 4.0)) - 2;
    int bx1 = (int)floor(bp_clampd(x1 + margen, -4.0, w + 4.0)) + 3;
    int by1 = (int)floor(bp_clampd(y1 + margen, -4.0, h + 4.0)) + 3;
    if (bx0 > caja[0]) caja[0] = bx0;
    if (by0 > caja[1]) caja[1] = by0;
    if (bx1 < caja[2]) caja[2] = bx1;
    if (by1 < caja[3]) caja[3] = by1;
    if (caja[0] >= caja[2] || caja[1] >= caja[3]) caja[0] = caja[1] = caja[2] = caja[3] = 0;
}

/* Caja fuera de la cual no escribe bp_rast_fill_path con esta ruta y ctm. */
static void bp_caja_ruta(const bp_path *p, bp_mat ctm, int w, int h, int caja[4]) {
    bp_caja_ruta_margen(p, ctm, 0.0, w, h, caja);
}

/* Caja fuera de la cual no escribe bp_rast_stroke_path con esta ruta y gs: los remates cuadrados llegan a raíz de 2
 * veces medio grosor, y los ingletes, a miter_limit veces. */
static void bp_caja_trazo(const bp_path *p, const bp_gstate *gs, const bp_surface *surf, int caja[4]) {
    const bp_mat m = gs->ctm;
    const double escala = sqrt(m.a * m.a + m.b * m.b + m.c * m.c + m.d * m.d); /* no menos que ninguna dirección */
    const double inglete = gs->miter_limit > 0.0 ? gs->miter_limit : 10.0;
    const double medio = 0.5 * fmax(bp_trazo_minimo(gs->line_width, surf->muestras), gs->line_width * escala);
    bp_caja_ruta_margen(p, m, medio * (gs->line_join == 0 ? fmax(1.5, inglete) : 1.5) + 2.0, surf->w, surf->h, caja);
}

/* La pila de estados del intérprete en curso, que hace los recortes aplazados si el lienzo se vacía. */
typedef struct bp_ld_marco {
    bp_gstate *pila;
    const int *tope;
    const bp_surface *surf;
    int depth;
} bp_ld_marco;
static _Thread_local const bp_ld_marco *bp_ld_marco_tls;
enum { BP_LD_LISO,   /* relleno liso de un trayecto o de un lote de rectángulos: con C1 abierto, va a su lote */
       BP_LD_DURO }; /* con la máscara: texto, trazos y el polígono de un píxel */
#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
/* BG1: lienzo diferido de la página. */
#include "dibujo/kripta_lienzo.inc"
/* Vuelve a la lista apartada, con lo que el intérprete tenga a medias ya pintado. */
#define BP_LD_VOLVER() (bp_v4_lote_vaciar(&v4l, surf, num_threads), bp_c1_vaciar_ctx(bp_c1_tls), bp_ld_volver())
#else
static void bp_ld_ante_mascara(void) {}
static inline bool bp_sitio_lienzo(const bp_surface *surf, int de, int a) { return (void)surf, (void)de, (void)a, false; }
static inline struct bp_bg1_lienzo *bp_sitio_sin_lienzo(const bp_surface *surf) { return (void)surf, NULL; }
static inline void bp_sitio_con_lienzo(struct bp_bg1_lienzo *ld) { (void)ld; }
/* Sin lienzo diferido, el texto se pinta siempre en su sitio. */
static inline void bp_ld_texto(const bp_gstate *gs, const bp_path *ruta, bool *rellena, bool *traza, double grosor,
                               bool recorta, bp_surface *surf, int depth, const bp_pt *extremos) {
    (void)extremos;
    (void)gs; (void)ruta; (void)rellena; (void)traza; (void)grosor; (void)recorta; (void)surf; (void)depth;
}
static inline void bp_ld_leer(const bp_surface *surf, int depth) { (void)surf; (void)depth; }
static inline struct bp_bg1_lienzo *bp_ld_para_texto(const bp_gstate *gs, const bp_surface *surf, int depth, int *n) {
    return (void)gs, (void)surf, (void)depth, (void)n, NULL;
}
static inline bool bp_ld_hasta(struct bp_bg1_lienzo *ld, int n, int f0, int f1) { return (void)ld, (void)n, (void)f0, (void)f1, true; }
static inline bool bp_ld_leer_filas(const bp_surface *surf, int depth, int f0, int f1) { return (void)surf, (void)depth, (void)f0, (void)f1, true; }
static inline bool bp_ld_lote_suyo(const bp_gstate *gs) { return (void)gs, false; }
/* Ni hay lienzo suelto que abrir: el formulario va a su superficie. */
static struct bp_bg1_lienzo *bp_ld_suelto_abrir(bp_doc *doc, const bp_surface *dst, int w, int h, float muestras, int num_threads, int depth) {
    return (void)doc, (void)dst, (void)w, (void)h, (void)muestras, (void)num_threads, (void)depth, NULL;
}
static bp_surface *bp_ld_suelto_surf(struct bp_bg1_lienzo *c) { return (void)c, NULL; }
static bool bp_ld_suelto_cerrar(struct bp_bg1_lienzo *c, bp_surface *dst, int x0, int y0, bool bordes, const bp_recorte *rec, const float *lum,
                                const uint8_t *clip, float alpha, bp_blend_mode bm, int num_threads) {
    (void)c; (void)dst; (void)x0; (void)y0; (void)bordes; (void)rec; (void)lum; (void)clip; (void)alpha; (void)bm; (void)num_threads;
    return false;
}
static void bp_ld_suelto_liberar(struct bp_bg1_lienzo *c) { (void)c; }
static struct bp_bg1_lienzo *bp_ld_textura_abrir(bp_doc *doc, const bp_surface *textura, size_t contenido, int num_threads, int prof) {
    return (void)doc, (void)textura, (void)contenido, (void)num_threads, (void)prof, NULL;
}
static bool bp_ld_textura_cerrar(struct bp_bg1_lienzo *c) { return (void)c, true; }
static inline void bp_ld_sin_aplazar(const bp_gstate *gs, const bp_surface *surf, int depth) { (void)gs; (void)surf; (void)depth; }
static inline bool bp_ld_ante(const bp_gstate *gs, const bp_surface *surf, int depth, const int c[4], int que) {
    return (void)gs, (void)surf, (void)depth, (void)c, (void)que, false;
}
static inline bool bp_ld_ante_relleno(const bp_gstate *gs, const bp_path *path, bool even_odd, const bp_surface *surf, int depth) {
    return (void)gs, (void)path, (void)even_odd, (void)surf, (void)depth, false;
}
static inline bool bp_ld_pendiente(void) { return false; }
static inline bool bp_ld_ante_patron(const bp_surface *surf, int depth, const bp_gstate *gs, const bp_path *p, const int c[4]) {
    return (void)surf, (void)depth, (void)gs, (void)p, (void)c, false;
}
static inline bool bp_ld_omitido(const bp_path *path, const bp_mat *ctm, bool even_odd) { return (void)path, (void)ctm, (void)even_odd, false; }
static inline void bp_ld_sin_lote(const bp_surface *surf, int depth) { (void)surf; (void)depth; }
static inline bool bp_ld_toca_volver(const bp_ld_marco *m, bool fin) { return (void)m, (void)fin, false; }
#define BP_LD_VOLVER() ((void)0)
typedef struct bp_ld_mano { int nada; } bp_ld_mano;
static inline bool bp_ld_mano_empezar(bp_ld_mano *a, const bp_gstate *gs, const bp_surface *surf, int depth, const int c[4]) {
    return a->nada = 0, (void)gs, (void)surf, (void)depth, (void)c, false;
}
static inline void bp_ld_mano_acabar(const bp_ld_mano *a) { (void)a; }
static inline bool bp_ld_trazo(const bp_gstate *gs, bp_path *path, bp_surface *surf, int num_threads, int depth) {
    return (void)gs, (void)path, (void)surf, (void)num_threads, (void)depth, false;
}
static inline bool bp_ld_imagen(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *resources, const bp_gstate *gs, const bp_val *xobj,
                                bp_surface *surf, int num_threads, int depth, bp_mat base_ctm, bp_res_cache *rc, bp_mascara_imagen *mascara) {
    (void)base_ctm; (void)rc;
    (void)doc; (void)arena; (void)fc; (void)resources; (void)gs; (void)xobj; (void)surf; (void)num_threads; (void)depth; (void)mascara;
    return false;
}
static inline bool bp_ld_contenido_leido(bool anotaciones) { return (void)anotaciones, false; }
static inline void bp_ld_soltar_grande(bp_doc *doc, bp_arena *arena, const bp_val *o, const bp_gstate *gs, const bp_surface *surf, int depth) {
    (void)doc; (void)arena; (void)o; (void)gs; (void)surf; (void)depth;
}
struct bp_patron_filas;
static inline bool bp_patron_guardar(const bp_surface *surf, int depth, bool por_filas, const struct bp_patron_filas *z, const uint8_t *clip,
                                     float alfa, bp_blend_mode bm) {
    return (void)surf, (void)depth, (void)por_filas, (void)z, (void)clip, (void)alfa, (void)bm, false;
}
static inline bool bp_ld_recortar(bp_gstate *gs, const bp_path *path, bool even_odd, int w, int h, bool oculta) {
    return (void)gs, (void)path, (void)even_odd, (void)w, (void)h, (void)oculta, false;
}
#endif
/* Vértices de un polígono de n <= 16 puntos en píxeles (dx, dy) y su caja; xs e ys, de paso en paso. Con ejes, si la
 * matriz no gira no se suman sus términos nulos. */
static inline __attribute__((always_inline)) void bp_poli_px(const bp_mat *m, const double *xs, const double *ys,
                                                             int paso, int n, bool ejes, double *dx, double *dy,
                                                             double *x0, double *y0, double *x1, double *y1) {
    const bp_mat cm = *m;
    double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
    if (ejes && cm.b == 0.0 && cm.c == 0.0) {
        for (int k = 0; k < n; k++) {
            double px = BP_MAS(cm.a, xs[k * paso], cm.e);
            double py = BP_MAS(cm.d, ys[k * paso], cm.f);
            dx[k] = px; dy[k] = py;
            if (px < minx) minx = px;
            if (px > maxx) maxx = px;
            if (py < miny) miny = py;
            if (py > maxy) maxy = py;
        }
    } else {
        for (int k = 0; k < n; k++) {
            double px = BP_AFIN(cm.a, xs[k * paso], cm.c, ys[k * paso], cm.e);
            double py = BP_AFIN(cm.b, xs[k * paso], cm.d, ys[k * paso], cm.f);
            dx[k] = px; dy[k] = py;
            if (px < minx) minx = px;
            if (px > maxx) maxx = px;
            if (py < miny) miny = py;
            if (py > maxy) maxy = py;
        }
    }
    *x0 = minx;
    *y0 = miny;
    *x1 = maxx;
    *y1 = maxy;
}
BP_X86_VERSION(void, bp_poli_px, (const bp_mat *m, const double *xs, const double *ys, int paso, int n, bool ejes,
                                  double *dx, double *dy, double *x0, double *y0, double *x1, double *y1),
               (m, xs, ys, paso, n, ejes, dx, dy, x0, y0, x1, y1))

#if defined(KRIPTA_C1)
/* C1: contexto del lote diferido de recortes. */
#include "dibujo/kripta_recortes_lote.inc"
#include "dibujo/kripta_lienzo_recortes.inc" /* recortes rectangulares sin máscara */
#include "dibujo/kripta_lienzo_imagen.inc"
#else
static inline void bp_c1_cerrar(const bp_gstate *gs) { (void)gs; }
static inline bool bp_c1_hay(void) { return false; }
static inline void bp_relleno_sin_ver(const bp_gstate *gs, const bp_surface *surf, int depth, const bp_path *path, int cajas) {
    (void)gs; (void)surf; (void)depth; (void)path; (void)cajas;
}
static inline bool bp_relleno_en_lote(const bp_gstate *gs, const bp_surface *surf, int depth) {
    return (void)gs, (void)surf, (void)depth, false;
}
static inline void bp_poli_sin_ver(const bp_gstate *gs, const bp_surface *surf, int depth, double x0, double y0, double x1, double y1) {
    (void)gs; (void)surf; (void)depth; (void)x0; (void)y0; (void)x1; (void)y1;
}
static bool bp_rs_en_c1(const bp_gstate *gs) { (void)gs; return false; }
static bool bp_rs_c1_vale(bp_rs_entrada *e) { (void)e; return false; }
static bool bp_rs_misma_regla(const bp_path *path, bp_mat ctm) { (void)path; (void)ctm; return false; }
static bool bp_rs_c1_lleva(bp_rs_marco *m, const bp_gstate *gs) { (void)m; (void)gs; return false; }
static void bp_rs_c1_ante_otro(bp_rs_marco *m, const bp_gstate *gs) { (void)m; (void)gs; }
static void bp_rs_c1_repite(bp_rs_marco *m, const bp_gstate *gs, bp_rs_entrada *e, bool oculta) {
    (void)m; (void)gs; (void)e; (void)oculta;
}
static void bp_rs_c1_ajeno(bp_rs_marco *m, const bp_gstate *gs) { (void)m; (void)gs; }
static void bp_rs_c1_abrir(const bp_rs_marco *m) { (void)m; }
static bool bp_rs_activar_en_c1(bp_rs_marco *m, int j) { (void)m; (void)j; return false; }
static bool bp_rs_ante_junta(const bp_gstate *gs) { (void)gs; return true; }
#endif
/* Puntos: rachas de puntos opacos compuestas como su unión. */
struct bp_rect_batch;
static inline int bp_rect_batch_sin_puntos(const struct bp_rect_batch *rb);
#include "dibujo/kripta_puntos_racha.inc"
/* Anidamiento de CharProcs Type3 en este hilo (kripta_fuente_type3.inc). Lo que pinta un CharProc gasta de la pintura
 * de texto de la página como una cadena más: un glifo de cien mil puntos repetido en cada byte de una cadena no
 * puede rellenarse millones de veces. */
static inline bool bp_t3_gastar(bp_doc *doc, const bp_gstate *gs, const bp_path *path, double margen,
                                const bp_surface *surf) {
    return bp_t3_nivel <= 0 || !surf || bp_kf_gastar(doc, bp_kf_coste(gs->ctm, path, NULL, margen, surf->w, surf->h));
}

/* Patrón de sombreado cuyo sombreado tiene /Background (ISO 32000-1, 8.7.4.3, tabla 78): el fondo llena lo que el
 * sombreado no pinta de la zona del relleno, dentro de la /BBox del sombreado si la tiene (como los lectores de
 * referencia), y el sombreado va encima; el conjunto se compone una sola vez con el recorte `clip`, el alfa, el modo
 * de fusión y la máscara suave del relleno. Con `sh` el fondo no se pinta (no se llama desde ahí). false si el
 * sombreado no tiene un /Background utilizable. */
static bool bp_patron_con_fondo(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *sh_val,
                                const bp_val *resources, bp_mat sh_ctm, const bp_gstate *gs, const uint8_t *clip,
                                bp_surface *surf, int num_threads, int depth) {
    const bp_val *sh_dict = (sh_val && sh_val->type == BP_VAL_STREAM) ? sh_val->u.stream.dict : sh_val;
    if (!sh_dict || sh_dict->type != BP_VAL_DICT) return false;
    bp_val *bg = bp_dict_get_resolved(doc, arena, sh_dict, "Background");
    if (!bg || bg->type != BP_VAL_ARRAY || bg->u.arr.len <= 0) return false;
    double comps[32];
    int nc = 0;
    for (int i = 0; i < bg->u.arr.len && nc < 32; i++) {
        bp_val *c = bp_resolve(doc, arena, bg->u.arr.items[i]);
        if (!c || (c->type != BP_VAL_INT && c->type != BP_VAL_REAL)) return false;
        comps[nc++] = bp_val_num(c, 0.0);
    }
    bp_val *cs_obj = NULL;
    bp_cs_kind cs = bp_classify_cs(doc, arena, bp_dict_get(sh_dict, "ColorSpace"), &cs_obj);
    if (cs == BP_CS_PATTERN) return false;
    float rgb[3] = {0.0f, 0.0f, 0.0f};
    bp_eval_color(doc, arena, fc, cs, cs_obj, comps, nc, rgb);

    size_t npx = (size_t)surf->w * (size_t)surf->h;
    float *trgba = (float *)bp_calloc_grande(npx * 4u, sizeof(float));
    if (!trgba) {
        bp_pintura_perdida();
        return true;
    }
    bp_surface ts = {surf->w, surf->h, trgba, false, NULL, surf->muestras};
    double bb[4];
    if (bp_read_rect(doc, arena, bp_dict_get_resolved(doc, arena, sh_dict, "BBox"), bb)) {
        bp_path caja;
        bp_path_init(&caja);
        bp_path_rect(&caja, bb[0], bb[1], bb[2] - bb[0], bb[3] - bb[1]);
        bp_rast_fill_path(&caja, sh_ctm, false, rgb[0], rgb[1], rgb[2], 1.0f, BP_BM_NORMAL, NULL, &ts, num_threads);
        bp_path_free(&caja);
    } else {
        for (size_t i = 0; i < npx; i++) {
            trgba[i * 4u + 0u] = rgb[0];
            trgba[i * 4u + 1u] = rgb[1];
            trgba[i * 4u + 2u] = rgb[2];
            trgba[i * 4u + 3u] = 1.0f;
        }
    }
    bp_render_shading(doc, arena, fc, sh_val, resources, sh_ctm, gs->smask_ctm, NULL, NULL, NULL, 1.0f, BP_BM_NORMAL,
                      &ts, num_threads, depth);
    const int toda[4] = {0, 0, surf->w, surf->h};
    float *lum = bp_render_smask_lum(doc, arena, fc, gs->smask_dict, resources, gs->smask_ctm, clip,
                                     surf, toda, num_threads, depth);
    if (lum || !clip) bp_composite_surface(surf, &ts, lum, gs->fill_alpha, gs->bm, num_threads);
    free(lum);
    free(trgba);
    return true;
}

/* bp_render_tiling_pattern_fill dentro de caja y con la máscara suave de gs (11.6.4.3): el mosaico, ya recortado, va a una
 * superficie aparte que se compone una vez. Los recursos de la máscara son los del contenido en curso. */
static int bp_mosaico_con_mascara(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *pat_stm,
                                  const bp_val *resources, bp_mat base_ctm, const bp_gstate *gs, const uint8_t *clip,
                                  const int caja[4], bp_surface *surf, int num_threads, int depth) {
    const size_t npx = (size_t)surf->w * (size_t)surf->h;
    float *rgba = (float *)malloc(npx * 4u * sizeof(float));
    if (!rgba) {
        bp_pintura_perdida();
        return 0;
    }
    static const float transparente[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bp_caja_poner(rgba, npx, surf->w, caja, transparente, num_threads);
    bp_surface ts = {surf->w, surf->h, rgba, false, NULL, surf->muestras};
    const int r = bp_render_tiling_pattern_fill(doc, arena, pat_stm, gs->fill_rgb, base_ctm, gs->ctm, caja[0], caja[1],
                                                caja[2], caja[3], clip, 1.0f, BP_BM_NORMAL, &ts, num_threads);
    if (r == 0) {
        float *propia;
        const float *lum = bp_mascara_suave(doc, arena, fc, gs->smask_dict, gs->smask_ctm, resources, NULL, surf, caja,
                                            num_threads, depth, &propia);
        bp_composite_surface_caja(surf, &ts, caja, lum, gs->fill_alpha, gs->bm, num_threads);
        free(propia);
    }
    free(rgba);
    return r;
}

/* Un patrón que no existe: no pinta nada en ninguna de las vías. */
static void bp_sin_patron(bool trazo, bp_gstate *gs) {
    snprintf(trazo ? gs->stroke_pat_name : gs->fill_pat_name, sizeof(gs->fill_pat_name), "%s", "\001None");
    *(trazo ? &gs->trz_res : &gs->pat_res) = NULL;
}

/* Si el espacio *cs no deja marca (bp_cs_sin_marca), el relleno o el trazo de gs queda con un patrón que no existe, que es lo
 * que no pinta nada en ninguna de las vías; los sc y scn siguientes no lo cambian. */
static void bp_cs_no_pinta(bp_doc *doc, bp_arena *arena, bool trazo, bp_gstate *gs) {
    bp_cs_kind *cs = trazo ? &gs->stroke_cs : &gs->fill_cs;
    bp_val **obj = trazo ? &gs->stroke_cs_obj : &gs->fill_cs_obj;
    if ((*cs != BP_CS_SEPARATION && *cs != BP_CS_DEVICEN) || !bp_cs_sin_marca(doc, arena, *obj)) return;
    *cs = BP_CS_PATTERN;
    bp_mg_libro.mal = true;
    *obj = NULL;
    bp_sin_patron(trazo, gs);
}

/* cs y CS (8.6.8): el espacio de ese nombre y su color inicial. */
static void bp_cs_operador(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc, const bp_val *resources,
                           const char *nombre, bool trazo, bp_gstate *gs) {
    bp_val *obj = NULL;
    bp_cs_kind cs;
    bool icc = false;
    if (strcmp(nombre, "DeviceRGB") == 0) cs = BP_CS_RGB;
    else if (strcmp(nombre, "DeviceGray") == 0) cs = BP_CS_GRAY;
    else if (strcmp(nombre, "DeviceCMYK") == 0) cs = BP_CS_CMYK;
    else if (strcmp(nombre, "Pattern") == 0) cs = BP_CS_PATTERN;
    else {
        bp_val *v = bp_res_lookup(rc, doc, arena, resources, "ColorSpace", nombre);
        cs = bp_classify_cs(doc, arena, v, &obj);
        icc = !bp_val_is_name(bp_resolve(doc, arena, v), "DeviceCMYK");
    }
    *(trazo ? &gs->stroke_cs : &gs->fill_cs) = cs;
    *(trazo ? &gs->stroke_cs_obj : &gs->fill_cs_obj) = obj;
    if (cs == BP_CS_PATTERN) { /* el patrón inicial no pinta nada (8.6.6.2) */
        bp_sin_patron(trazo, gs);
        return;
    }
    bp_color_inicial(doc, arena, fc, cs, obj, icc, trazo ? gs->stroke_rgb : gs->fill_rgb);
    bp_cs_no_pinta(doc, arena, trazo, gs);
}

static bool bp_patron_rectangulo(const bp_path *path, bp_mat m, double c[4]);
/* Cuántos rellenos de la página que dibuja el hilo usan cada patrón (kripta_patron_usos.inc). */
typedef struct bp_patron_uso {
    int obj, n;
} bp_patron_uso;
typedef struct bp_patron_usos_de {
    const bp_val *dicc, *res; /* la página y sus recursos */
    bp_patron_uso *t;         /* por objeto, de cap sitios; NULL si no se sabe */
    uint32_t cap;
    bool hecho;
} bp_patron_usos_de;
static _Thread_local bp_patron_usos_de bp_patron_usos;
static bool bp_patron_uso_unico(bp_doc *doc, bp_arena *arena, const bp_val *resources, int obj);
/* La ruta que se rellena no es del contenido: la caja de lo que se ve de una máscara. */
static _Thread_local bool bp_patron_de_mascara;
static void bp_patron_general(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *pat_stm,
                              const bp_val *resources, bp_mat base_ctm, const bp_gstate *gs, const uint8_t *clip,
                              const int caja[4], const double *rect, bp_surface *surf, int num_threads, int depth); /* kripta_patron_mosaico.inc */

/* Ajusta la caja c [x0, y0, x1, y1) a los píxeles vivos de la máscara. La caja sabida de un recorte puede ser más ancha, o no
 * saberse, según cómo se haya pintado la página, y el mosaico elige su camino con ella: con esta, el dibujo es siempre el mismo.
 * Sin ninguno vivo, la deja vacía. */
static void bp_caja_viva(const uint8_t *m, int w, int c[4]) {
    int x0 = c[2], x1 = c[0], y0 = c[3], y1 = c[1];
    for (int y = c[1]; y < c[3]; y++) {
        const uint8_t *f = m + (size_t)y * (size_t)w;
        int x = c[0];
        uint64_t v;
        while (x + 8 <= c[2] && (memcpy(&v, f + x, 8), v == 0)) x += 8;
        while (x < c[2] && !f[x]) x++;
        if (x == c[2]) continue;
        if (x < x0) x0 = x;
        int fin = c[2];
        while (fin > x1 && !f[fin - 1]) fin--;
        if (fin > x1) x1 = fin;
        if (y < y0) y0 = y;
        y1 = y + 1;
    }
    c[0] = x0;
    c[1] = y0;
    c[2] = x1;
    c[3] = y1;
}

#include "dibujo/kripta_relleno_junta.inc"

static void bp_paint_fill_fino(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc,
                               const bp_val *resources, const bp_gstate *gs, bp_path *path,
                               bool even_odd, bp_mat base_ctm, bp_surface *surf, int lineas, int num_threads, int depth);

/* El relleno de la orden en curso, si junta con el anterior. */
static bool bp_pintar_junta(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc,
                                                      const bp_val *resources, const bp_gstate *gs, const bp_path *path,
                                                      bp_mat base_ctm, bp_surface *surf, int num_threads, int depth) {
    bp_path mas, orilla;
    bp_path_init(&mas);
    bp_path_init(&orilla);
    float rgb[3];
    const bool junta = bp_jt_relleno(gs, path, surf, &mas, &orilla, rgb) && bp_rs_ante_junta(gs);
    if (junta) { /* con el mismo estado, que está en la pila: por su sitio en ella se saben sus recortes */
        bp_gstate *g = (bp_gstate *)gs;
        const bp_mat ctm = g->ctm;
        float suyo[3];
        memcpy(suyo, g->fill_rgb, sizeof(suyo));
        g->ctm = bp_mat_identity();
        bp_paint_fill_fino(doc, arena, rc, fc, resources, g, &mas, false, base_ctm, surf, 0, num_threads, depth);
        memcpy(g->fill_rgb, rgb, sizeof(rgb));
        bp_paint_fill_fino(doc, arena, rc, fc, resources, g, &orilla, false, base_ctm, surf, 0, num_threads, depth);
        memcpy(g->fill_rgb, suyo, sizeof(suyo));
        g->ctm = ctm;
    }
    bp_path_free(&mas);
    bp_path_free(&orilla);
    return junta;
}

static void bp_paint_fill_fino(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc,
                               const bp_val *resources, const bp_gstate *gs, bp_path *path,
                               bool even_odd, bp_mat base_ctm, bp_surface *surf, int lineas, int num_threads, int depth) {
    bp_path_asentar(path);
    if (path->pt_len <= 0) {
        /* Solo cajas que no se ven. Si en la página entera la pinta K0, que cierra el lote de recortes, aquí también se cierra; si va al
         * lote, cuenta en él. */
        if (path->caja_cierra && gs->fill_alpha > 1e-7f && (even_odd || gs->bm != BP_BM_NORMAL)) {
            bp_ld_sin_lote(surf, depth);
            bp_c1_cerrar(gs);
        } else if (path->faltan_cajas) {
            bp_relleno_sin_ver(gs, surf, depth, NULL, 1);
        }
        return;
    }
    const bool con_patron = gs->fill_cs == BP_CS_PATTERN && gs->fill_pat_name[0];
    if (con_patron) bp_mg_libro.mal = true;
    bool interior = false;
    if (bp_ld_pendiente() && (gs->smask_dict || (con_patron && gs->aplazado))) {
        bp_ld_mano mano;
        int caja[4];
        bp_caja_ruta(path, gs->ctm, surf->w, surf->h, caja);
        bp_ld_sin_lote(surf, depth); /* como K0 con lo que no va al lote de C1 */
        interior = bp_ld_ante_patron(surf, depth, gs, path, caja);
        if (!interior && bp_ld_mano_empezar(&mano, gs, surf, depth, caja)) {
            bp_paint_fill_fino(doc, arena, rc, fc, resources, gs, path, even_odd, base_ctm, surf, lineas, num_threads, depth);
            bp_ld_mano_acabar(&mano);
            return;
        }
    }
    if (!bp_t3_gastar(doc, gs, path, 0.0, surf)) return;
    bp_rs_ante_liso(gs);
    if (gs->fill_cs != BP_CS_PATTERN && bp_rs_de_recorte(path, gs->ctm, even_odd)) {
        bp_gstate g = *gs;
        bp_path toda;
        bp_path_init(&toda);
        bp_path_rect(&toda, 0.0, 0.0, surf->w, surf->h);
        g.ctm = bp_mat_identity();
        bp_paint_fill_fino(doc, arena, rc, fc, resources, &g, &toda, false, base_ctm, surf, 0, num_threads, depth);
        bp_path_free(&toda);
        return;
    }
    if ((bp_jt.que & BP_JT_ESPERA) && bp_pintar_junta(doc, arena, rc, fc, resources, gs, path, base_ctm, surf, num_threads, depth)) return;
    if (gs->aplazado && !interior && bp_ld_ante_relleno(gs, path, even_odd, surf, depth)) return;
#if defined(KRIPTA_C1)
    if (bp_c1_relleno(gs, path, even_odd)) return;
#endif
    bp_rs_ante(gs);
#ifdef KRIPTA_A70 /* A70 */
    if (a70_tls) {
        a70_reg *a70r = a70_tls;
        if (a70_try_fill(a70r, gs, path, even_odd, surf, num_threads)) return;
        a70_direct_begin(a70r);
        bp_paint_fill_fino(doc, arena, rc, fc, resources, gs, path, even_odd, base_ctm, surf, lineas, num_threads, depth);
        a70_direct_end(a70r);
        return;
    }
#endif /* A70 */
#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
    /* LD1: con el lienzo pendiente, el relleno sólido va a la lista de dibujo; si no se puede, antes se vacía. */
    if (!(gs->fill_cs == BP_CS_PATTERN && gs->fill_pat_name[0])) {
        bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
        if (ld) {
            if (bp_ld_meter_relleno(ld, gs, path, even_odd, num_threads, NULL)) return;
            bp_ld_mano mano;
            int caja[4];
            bp_caja_ruta(path, gs->ctm, surf->w, surf->h, caja);
            if (!gs->smask_dict && bp_ld_mano_empezar(&mano, gs, surf, depth, caja)) { /* uno que solo sabe pintar bp_rast_fill_path */
                bp_rast_fill_path_fino(path, gs->ctm, even_odd, gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2], gs->fill_alpha, gs->bm,
                                  gs->clip_mask, surf, lineas, num_threads);
                bp_ld_mano_acabar(&mano);
                return;
            }
            bp_ld_vaciar_para(ld, gs);
            if (bp_c1_relleno(gs, path, even_odd)) return; /* con los recortes hechos, el lote puede estar abierto */
        }
    }
#endif
    if (gs->fill_cs == BP_CS_PATTERN && gs->fill_pat_name[0]) {
        if (gs->pat_res) { /* heredado de quien pinta este formulario */
            resources = gs->pat_res;
            base_ctm = gs->pat_ctm;
        }
        bp_val *pat_val = bp_res_lookup(rc, doc, arena, resources, "Pattern", gs->fill_pat_name);
        if (!pat_val) return;
        if (pat_val->type == BP_VAL_STREAM) bp_ld_soltar_grande(doc, arena, pat_val, gs, surf, depth);
        double rx0, ry0, rx1, ry1, de_ruta[4];
        const double *const rect = !bp_patron_de_mascara && bp_patron_rectangulo(path, gs->ctm, de_ruta) ? de_ruta : NULL;
        if (rect) bp_caja_comun(de_ruta, gs->clip_ruta);
        bp_path_bbox_dev(path, gs->ctm, &rx0, &ry0, &rx1, &ry1);
        bp_pat_pagina entera;
        /* Con un recorte (interior: el patrón sigue siendo el de un relleno con él, aunque se ahorre la máscara), la caja de una figura en los
         * ejes es solo lo que deja vivo, y en una ventana se sabe si todos son rectángulos, o todos menos uno. La de las demás figuras no depende de él. */
        const bool de_ejes = bp_rs_de_ejes(path, gs->ctm), sabida = !de_ejes || !gs->clip_ajeno || gs->clip_solo || (!interior && !gs->clip_mask);
        double vivo[4];
        memcpy(vivo, gs->clip_ruta, sizeof(vivo));
        if (gs->clip_solo) bp_caja_comun(vivo, gs->clip_suya);
        const double *f = path->fuera; /* lo que en la página entera tiene de más */
        const bool mas = path->con_fuera;
        const double suyos[4] = {mas ? fmin(rx0, f[0]) : rx0, mas ? fmin(ry0, f[1]) : ry0, mas ? fmax(rx1, f[2]) : rx1, mas ? fmax(ry1, f[3]) : ry1};
        const bool en_ventana = sabida && (mas || !path->resumida) &&
            bp_vt_patron(surf, suyos[0], suyos[1], suyos[2], suyos[3], de_ejes ? vivo : NULL, &entera);
        if (rx0 < 0.0) rx0 = 0.0;
        if (ry0 < 0.0) ry0 = 0.0;
        if (rx1 > surf->w) rx1 = (double)surf->w;
        if (ry1 > surf->h) ry1 = (double)surf->h;
        if (rx0 >= rx1 || ry0 >= ry1) return;
        /* Con un borde inclinado, el relleno lleva su cobertura y necesita la máscara entera. */
        const bool en_caja = gs->clip_mask && de_ejes;
        bool suave = false;
        if (en_caja) { /* fuera de su caja no se pinta nada */
            int cj[4] = {(int)floor(rx0), (int)floor(ry0), (int)ceil(rx1), (int)ceil(ry1)};
            if (gs->clip_caja_de == gs->clip_mask) {
                for (int i = 0; i < 2; i++) {
                    if (cj[i] < gs->clip_caja[i]) cj[i] = gs->clip_caja[i];
                    if (cj[i + 2] > gs->clip_caja[i + 2]) cj[i + 2] = gs->clip_caja[i + 2];
                }
            }
            bp_caja_viva(gs->clip_mask, surf->w, cj);
            if (rx0 < cj[0]) rx0 = cj[0];
            if (ry0 < cj[1]) ry0 = cj[1];
            if (rx1 > cj[2]) rx1 = cj[2];
            if (ry1 > cj[3]) ry1 = cj[3];
        }
        if (rx0 >= rx1 || ry0 >= ry1) return;

        /* La máscara solo se escribe en cj: fuera, el recorte la dejaría a 0 y ya lo está. Miles de rellenos pequeños no cuestan miles de
         * páginas. Sin saber qué deja vivo el recorte (muchos puntos), entera. */
        int cj[4] = {(int)floor(rx0), (int)floor(ry0), (int)ceil(rx1), (int)ceil(ry1)}, suya[4], viva[4];
        if (!en_caja) {
            const bool sabe = bp_rast_recorte_caja(path, gs->ctm, surf->w, surf->h, viva);
            for (int i = 0; i < 2; i++) { /* con margen para el borde suave */
                const int lado = i ? surf->h : surf->w;
                cj[i] = !sabe ? 0 : cj[i] - 2 < viva[i] ? (cj[i] > 2 ? cj[i] - 2 : 0) : viva[i];
                cj[i + 2] = !sabe ? lado : cj[i + 2] + 2 > viva[i + 2] ? (cj[i + 2] + 2 < lado ? cj[i + 2] + 2 : lado) : viva[i + 2];
            }
        }
        const size_t npx = (size_t)surf->w * (size_t)surf->h;
        bp_mascara *prestada = NULL;
        if (bp_mascaras_sirven(surf->w, surf->h) && (size_t)(cj[2] - cj[0]) * (size_t)(cj[3] - cj[1]) <= npx / 4u)
            prestada = bp_mascara_tomar(cj);
        uint8_t *pat_clip = prestada ? prestada->px : (uint8_t *)calloc(npx, 1);
        if (!pat_clip) {
            bp_pintura_perdida();
            return;
        }
        for (int y = cj[1]; y < cj[3]; y++) {
            const size_t i = (size_t)y * (size_t)surf->w + (size_t)cj[0], n = (size_t)(cj[2] - cj[0]);
            if (gs->clip_mask) memcpy(pat_clip + i, gs->clip_mask + i, n);
            else memset(pat_clip + i, 255, n);
        }
        memcpy(suya, cj, sizeof(suya));
        if (bp_rs_patron_en(path, gs->ctm, even_odd, true, pat_clip, surf, suya)) {
            rx0 = floor(rx0); /* el borde ya lleva su parte: el mosaico, en píxeles enteros */
            ry0 = floor(ry0);
            rx1 = ceil(rx1);
            ry1 = ceil(ry1);
            suave = true;
        } else {
            bp_rast_clip_filas(path, gs->ctm, even_odd, pat_clip, surf->w, surf->h, cj[1], cj[3], num_threads);
            /* Sin su cobertura, el mosaico solo suaviza los lados de la caja del trayecto. En una ventana es la de la página: los de una
             * figura que allí quedan dentro van enteros. */
            if (bp_vt.w > 0 && (mas || !path->resumida)) {
                rx0 = fmax(floor(rx0), suyos[0]);
                ry0 = fmax(floor(ry0), suyos[1]);
                rx1 = fmin(ceil(rx1), suyos[2]);
                ry1 = fmin(ceil(ry1), suyos[3]);
            }
        }

        bp_ld_mano mano;
        bool a_mano = false;
#if defined(KRIPTA_B1)
        /* B1: con el lienzo pendiente, el relleno con patrón de mosaico se prepara y se guarda; si no se puede, y
         * con un patrón de sombreado (que pinta en su sitio), se pinta en sus filas o se vacía el lienzo. */
        bp_bg1_lienzo *bg1 = bp_bg1_activo(surf, depth);
        if (bg1) {
            bp_pat_entera = en_ventana ? &entera : NULL;
            int bg1r = pat_val->type != BP_VAL_STREAM || gs->smask_dict ? -1 :
                       bp_bg1_meter_patron(bg1, doc, arena, pat_val, gs->fill_rgb, base_ctm, gs->ctm,
                                           rx0, ry0, rx1, ry1, pat_clip, prestada,
                                           gs->fill_alpha, gs->bm, surf);
            bp_pat_entera = NULL;
            if (bg1r > 0) return; /* pat_clip es ahora del lienzo */
            if (bg1r == -2) {
                bp_pat_entera = en_ventana ? &entera : NULL;
                const int caja[4] = {(int)floor(rx0), (int)floor(ry0), (int)ceil(rx1), (int)ceil(ry1)};
                bp_patron_general(doc, arena, fc, pat_val, resources, base_ctm, gs, pat_clip, caja, rect, surf, num_threads, depth);
            }
            if (bg1r == 0 || bg1r == -2) {
                bp_mascara_dejar(prestada, pat_clip);
                return;
            }
            const int caja[4] = {(int)floor(rx0), (int)floor(ry0), (int)ceil(rx1), (int)ceil(ry1)};
            a_mano = bp_ld_mano_empezar(&mano, gs, surf, depth, caja);
            if (!a_mano) bp_bg1_vaciar(bg1, false);
        }
#endif
        if (pat_val->type == BP_VAL_STREAM) {
            const int caja[4] = {(int)floor(rx0), (int)floor(ry0), (int)ceil(rx1), (int)ceil(ry1)};
            int no;
            if (gs->smask_dict) {
                no = bp_mosaico_con_mascara(doc, arena, fc, pat_val, resources, base_ctm, gs, pat_clip, caja, surf,
                                            num_threads, depth);
            } else {
                bp_pat_entera = en_ventana ? &entera : NULL;
                no = bp_render_tiling_pattern_fill(doc, arena, pat_val, gs->fill_rgb, base_ctm, gs->ctm, rx0, ry0, rx1, ry1,
                                                   pat_clip, gs->fill_alpha, gs->bm, surf, num_threads);
                bp_pat_entera = NULL;
            }
            if (no > 0) {
                bp_pat_entera = en_ventana ? &entera : NULL;
                bp_patron_general(doc, arena, fc, pat_val, resources, base_ctm, gs, pat_clip, caja, rect, surf, num_threads, depth);
            }
        } else if (pat_val->type == BP_VAL_DICT) {
            int ptype = (int)bp_val_int(bp_dict_get_resolved(doc, arena, pat_val, "PatternType"), 0);
            if (ptype == 2) {
                bp_val sh_cs;
                const bp_val *sh_val = bp_objeto_con_defecto(doc, arena, fc, resources,
                                                             bp_dict_get_resolved(doc, arena, pat_val, "Shading"), &sh_cs);
                bp_mat pmat = bp_mat_identity();
                bp_val *mval = bp_dict_get_resolved(doc, arena, pat_val, "Matrix");
                if (mval) bp_read_matrix(doc, arena, mval, &pmat);
                bp_mat sh_ctm = bp_vt_mul(pmat, base_ctm, false);
                const int caja[4] = {(int)floor(rx0), (int)floor(ry0), (int)ceil(rx1), (int)ceil(ry1)};
                if (!bp_patron_con_fondo(doc, arena, fc, sh_val, resources, sh_ctm, gs, pat_clip, surf,
                                         num_threads, depth))
                    bp_render_shading(doc, arena, fc, sh_val, resources, sh_ctm, gs->smask_ctm,
                                      gs->smask_dict, pat_clip, caja, gs->fill_alpha, gs->bm, surf, num_threads, depth);
            }
        }
        if (suave) bp_rs_patron_acabar();
        bp_mascara_dejar(prestada, pat_clip);
        if (a_mano) bp_ld_mano_acabar(&mano);
        return;
    }

    if (gs->smask_dict != NULL) {
        /* El relleno va a una superficie aparte que se compone con la máscara; las dos, y la composición, solo
         * en la caja de la ruta, fuera de la cual el relleno no escribe. */
        size_t npx = (size_t)surf->w * (size_t)surf->h;
        float *srgba = (float *)malloc(npx * 4u * sizeof(float));
        if (!srgba) {
            bp_pintura_perdida();
            return;
        }
        int caja[4];
        bp_caja_ruta(path, gs->ctm, surf->w, surf->h, caja);
        if (caja[0] >= caja[2]) {
            free(srgba);
            return;
        }
        static const float transparente[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        bp_caja_poner(srgba, npx, surf->w, caja, transparente, num_threads);
        bp_surface ts = {surf->w, surf->h, srgba, false, NULL, surf->muestras};
        bp_rast_fill_path_fino(path, gs->ctm, even_odd,
                          gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2], 1.0f,
                          BP_BM_NORMAL, gs->clip_mask, &ts, lineas, num_threads);
        float *propia;
        const float *lum = bp_mascara_suave(doc, arena, fc, gs->smask_dict, gs->smask_ctm, resources, NULL, surf, caja,
                                            num_threads, depth, &propia);
        bp_composite_surface_caja(surf, &ts, caja, lum, gs->fill_alpha, gs->bm, num_threads);
        free(propia);
        free(srgba);
    } else {
        bp_rast_fill_path_fino(path, gs->ctm, even_odd,
                          gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2], gs->fill_alpha,
                          gs->bm, gs->clip_mask, surf, lineas, num_threads);
    }
}

/* Las líneas por fila de un relleno muy denso se deciden aquí, antes de nada, solo en el contenido de la página: se interpreta en orden y
 * una vez, y los formularios, los patrones, las máscaras y el texto se guardan y se reutilizan. Con el trazado y la página enteros, se vea
 * lo que se vea: así no dependen de los hilos, de lo guardado, de la ventana ni de las páginas anteriores. */
static void bp_paint_fill(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc,
                          const bp_val *resources, const bp_gstate *gs, bp_path *path,
                          bool even_odd, bp_mat base_ctm, bp_surface *surf, int num_threads, int depth) {
    int lineas = 0;
    if (depth == 0 && gs->fill_cs != BP_CS_PATTERN && gs->fill_alpha > 1e-7f) {
        bp_path_asentar(path);
        lineas = bp_rast_lineas(path, gs->ctm, even_odd, bp_c1_entera[1], bp_c1_entera[3], num_threads);
        path->caro = lineas > 0;
    }
    bp_paint_fill_fino(doc, arena, rc, fc, resources, gs, path, even_odd, base_ctm, surf, lineas, num_threads, depth);
    path->caro = false; /* el mismo trazado como recorte, como siempre */
}

/* Las filas [y0, y1) de la máscara clip de un patrón: el alfa de rgba, que empieza en la fila y0, con lo que deja el recorte. En lim, la
 * caja de lo que no se queda a cero. */
static void bp_patron_mascara_filas(const bp_gstate *gs, const float *rgba, int w, int xa, int xb, int y0, int y1, uint8_t *clip, int lim[4]) {
    for (int y = y0; y < y1; y++) {
        for (int x = xa; x < xb; x++) {
            const size_t i = (size_t)y * (size_t)w + (size_t)x;
            const float cubre = rgba[((size_t)(y - y0) * (size_t)w + (size_t)x) * 4u + 3u];
            if (!(cubre > 0.0f)) continue; /* casi toda la caja de un trazo */
            float a = bp_clampf(cubre, 0.0f, 1.0f);
            clip[i] = (uint8_t)(a * (gs->clip_mask ? gs->clip_mask[i] : 255) + 0.5f);
            if (!clip[i]) continue;
            if (x < lim[0]) lim[0] = x;
            if (x >= lim[2]) lim[2] = x + 1;
            if (y < lim[1]) lim[1] = y;
            if (y >= lim[3]) lim[3] = y + 1;
        }
    }
}

/* Un trazo que se puede pintar por filas (bp_trazo_diferir), a la máscara de su patrón: cada hilo, de BP_TRAZO_FILAS en BP_TRAZO_FILAS en una
 * superficie que solo tiene esas. */
enum { BP_TRAZO_FILAS = 32 };
typedef struct bp_trazo_mascara {
    const bp_trazo_plan *plan;
    const bp_gstate *gs;
    const bp_surface *surf;
    const int *caja;
    uint8_t *clip;
    int sig, hilo;
    bool mal;
    int lim[64][4];
} bp_trazo_mascara;

static void *bp_trazo_mascara_obrero(void *arg) {
    bp_trazo_mascara *t = (bp_trazo_mascara *)arg;
    const int w = t->surf->w, xa = t->caja[0], xb = t->caja[2];
    int *lim = t->lim[__atomic_fetch_add(&t->hilo, 1, __ATOMIC_RELAXED)];
    const int alto = t->caja[3] - t->caja[1] < BP_TRAZO_FILAS ? t->caja[3] - t->caja[1] : BP_TRAZO_FILAS;
    float *px = (float *)malloc((size_t)alto * (size_t)w * 4u * sizeof(float));
    for (int y0; px && (y0 = __atomic_fetch_add(&t->sig, BP_TRAZO_FILAS, __ATOMIC_RELAXED)) < t->caja[3];) {
        const int y1 = t->caja[3] - y0 < BP_TRAZO_FILAS ? t->caja[3] : y0 + BP_TRAZO_FILAS;
        for (int y = 0; y < y1 - y0; y++) memset(px + ((size_t)y * (size_t)w + (size_t)xa) * 4u, 0, (size_t)(xb - xa) * 4u * sizeof(float));
        bp_surface vista = {w, t->surf->h, (float *)((uintptr_t)px - (uintptr_t)y0 * (uintptr_t)w * 4u * sizeof(float)), false, NULL, t->surf->muestras};
        if (!bp_trazo_plan_filas(t->plan, &vista, NULL, y0, y1)) __atomic_store_n(&t->mal, true, __ATOMIC_RELAXED);
        bp_patron_mascara_filas(t->gs, px, w, xa, xb, y0, y1, t->clip, lim);
    }
    if (!px) __atomic_store_n(&t->mal, true, __ATOMIC_RELAXED);
    free(px);
    return NULL;
}

/* La imagen plantilla, o el trazo, delimita dónde se pinta: toda es la caja, en píxeles, de lo escrito en rgba, o a lo que llega plan. El
 * patrón conserva su espacio base y su transparencia se aplica una sola vez. false, sin pintar nada, si plan no tuvo memoria. */
static bool bp_patron_mascara(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc,
                              const bp_val *resources,
                              const bp_gstate *gs, bp_mat base_ctm, const float *rgba, const bp_trazo_plan *plan,
                              const int toda[4], bp_surface *surf, int num_threads, int depth) {
    size_t n = (size_t)surf->w * (size_t)surf->h;
    /* Como en bp_paint_fill: miles de trazos pequeños no piden ni borran miles de máscaras del tamaño de la página. */
    const bool cabe = toda[0] < toda[2] && toda[1] < toda[3] && (size_t)(toda[2] - toda[0]) * (size_t)(toda[3] - toda[1]) <= n / 4u;
    bp_mascara *prestada = cabe && bp_mascaras_sirven(surf->w, surf->h) ? bp_mascara_tomar(toda) : NULL;
    uint8_t *clip = prestada ? prestada->px : (uint8_t *)calloc(n, 1);
    if (!clip) {
        if (!plan) bp_pintura_perdida(); /* con plan, quien llama lo pinta de la otra manera */
        return !plan;
    }
    int lim[4] = {surf->w, surf->h, 0, 0};
    bool bien = true;
    if (plan) {
        const int alto = toda[3] - toda[1];
        int nt = (size_t)(toda[2] - toda[0]) * (size_t)alto < 65536u ? 1 : num_threads;
        if (nt > (alto + BP_TRAZO_FILAS - 1) / BP_TRAZO_FILAS) nt = (alto + BP_TRAZO_FILAS - 1) / BP_TRAZO_FILAS;
        nt = nt > 64 ? 64 : nt < 1 ? 1 : nt;
        bp_trazo_mascara t = {.plan = plan, .gs = gs, .surf = surf, .caja = toda, .clip = clip, .sig = toda[1]};
        for (int k = 0; k < nt; k++) memcpy(t.lim[k], lim, sizeof(lim));
        if (nt > 1) bp_lanzar(bp_trazo_mascara_obrero, &t, 0, nt);
        else (void)bp_trazo_mascara_obrero(&t);
        bien = !t.mal;
        for (int k = 0; k < nt; k++) {
            for (int e = 0; e < 2; e++) {
                if (t.lim[k][e] < lim[e]) lim[e] = t.lim[k][e];
                if (t.lim[k][e + 2] > lim[e + 2]) lim[e + 2] = t.lim[k][e + 2];
            }
        }
    } else {
        bp_patron_mascara_filas(gs, rgba + (size_t)toda[1] * (size_t)surf->w * 4u, surf->w, toda[0], toda[2], toda[1], toda[3], clip, lim);
    }
    if (bien && lim[0] < lim[2] && lim[1] < lim[3]) {
        bp_path caja;
        bp_path_init(&caja);
        bp_path_rect(&caja, lim[0], lim[1], lim[2] - lim[0], lim[3] - lim[1]);
        bp_gstate g = *gs;
        g.ctm = bp_mat_identity();
        g.clip_mask = clip;
        g.clip_owned = false;
        g.clip_caja_de = NULL;
        g.clip_grupo = NULL;
        g.clip_solo = false;
        g.clip_ajeno = true; /* caja es lo que cae en la superficie, y no lo que ocuparía en la página */
        bp_patron_de_mascara = true;
        bp_paint_fill(doc, arena, rc, fc, resources, &g, &caja, false, base_ctm, surf, num_threads, depth);
        bp_patron_de_mascara = false;
        bp_path_free(&caja);
    }
    bp_mascara_dejar(prestada, clip);
    return bien;
}

static void bp_paint_stroke(bp_doc *doc, bp_arena *arena, bp_func_cache *fc,
                            const bp_val *resources, const bp_gstate *gs, bp_path *path,
                            bp_surface *surf, int num_threads, int depth) {
    bp_path_asentar(path);
    if (path->pt_len <= 0 ||
        !bp_t3_gastar(doc, gs, path, 0.5 * fmin(fabs(gs->line_width) * bp_mat_scale(gs->ctm), 1e6) + 1.0, surf))
        return;
    if (bp_puntos_tls && bp_puntos_tomar(bp_puntos_tls, gs, path, surf)) return;
#ifdef KRIPTA_A70 /* A70 */
    if (a70_tls) {
        a70_reg *a70r = a70_tls;
        if (a70_try_stroke(a70r, gs, path, surf) || a70_ceder_trazo(a70r, gs, path, surf)) return;
        a70_direct_begin(a70r);
        bp_paint_stroke(doc, arena, fc, resources, gs, path, surf, num_threads, depth);
        a70_direct_end(a70r);
        return;
    }
#endif /* A70 */
    if (gs->smask_dict != NULL) {
        /* Como el relleno, solo en la caja del trazo. */
        int caja[4];
        bp_caja_trazo(path, gs, surf, caja);
        if (caja[0] >= caja[2]) return;
        size_t npx = (size_t)surf->w * (size_t)surf->h;
        float *srgba = (float *)malloc(npx * 4u * sizeof(float));
        if (!srgba) {
            bp_pintura_perdida();
            return;
        }
        static const float transparente[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        bp_caja_poner(srgba, npx, surf->w, caja, transparente, num_threads);
        bp_surface ts = {surf->w, surf->h, srgba, false, NULL, surf->muestras};
        bp_rast_stroke_path(path, gs->ctm,
                            gs->line_width, gs->line_cap, gs->line_join, gs->miter_limit,
                            gs->dash_arr, gs->dash_len, gs->dash_phase, gs->dash_largo,
                            gs->stroke_rgb[0], gs->stroke_rgb[1], gs->stroke_rgb[2], 1.0f,
                            BP_BM_NORMAL, gs->clip_mask, &ts, num_threads);
        float *propia;
        const float *lum = bp_mascara_suave(doc, arena, fc, gs->smask_dict, gs->smask_ctm, resources, NULL, surf, caja,
                                            num_threads, depth, &propia);
        bp_composite_surface_caja(surf, &ts, caja, lum, gs->stroke_alpha, gs->bm, num_threads);
        free(propia);
        free(srgba);
    } else {
        bp_rast_stroke_path(path, gs->ctm,
                            gs->line_width, gs->line_cap, gs->line_join, gs->miter_limit,
                            gs->dash_arr, gs->dash_len, gs->dash_phase, gs->dash_largo,
                            gs->stroke_rgb[0], gs->stroke_rgb[1], gs->stroke_rgb[2], gs->stroke_alpha,
                            gs->bm, gs->clip_mask, surf, num_threads);
    }
}

/* Un trazo con patrón tiene dos matrices: la de la línea y la base del
 * patrón. Para un segmento de remates rectos se puede obtener el contorno
 * antes de aplicar la primera, incluso con una escala distinta en cada eje. */
static bool bp_segmento_patron(bp_path *caja, const bp_path *p, const bp_gstate *gs) {
    if (p->sub_len != 1 || BP_SUB_CLOSED(&p->subs[0]) || BP_SUB_COUNT(&p->subs[0]) != 2 ||
        gs->dash_len || gs->line_width <= 0.0 || (gs->line_cap != 0 && gs->line_cap != 2)) return false;
    const bp_pt a = p->pts[p->subs[0].start], b = p->pts[p->subs[0].start + 1];
    double dx = b.x - a.x, dy = b.y - a.y, len = hypot(dx, dy);
    if (!(len > 0.0) || !isfinite(len)) return false;
    double r = gs->line_width * 0.5;
    double u = (dx / len) * r, v = (dy / len) * r;
    double s = gs->line_cap == 2 ? u : 0.0, t = gs->line_cap == 2 ? v : 0.0;
    if (!isfinite(a.x - s - v) || !isfinite(a.y - t + u) || !isfinite(b.x + s - v) || !isfinite(b.y + t + u) ||
        !isfinite(b.x + s + v) || !isfinite(b.y + t - u) || !isfinite(a.x - s + v) || !isfinite(a.y - t - u))
        return false;
    bp_path_move(caja, a.x - s - v, a.y - t + u);
    bp_path_line(caja, b.x + s - v, b.y + t + u);
    bp_path_line(caja, b.x + s + v, b.y + t - u);
    bp_path_line(caja, a.x - s + v, a.y - t - u);
    bp_path_close(caja);
    return true;
}

static void bp_trazo_patron(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc,
                            const bp_val *resources, const bp_gstate *gs, bp_path *path, bp_mat base_ctm,
                            bp_surface *surf, int num_threads, int depth) {
    bp_path_asentar(path);
    if (!path->pt_len || !gs->stroke_pat_name[0] || gs->stroke_alpha <= 1e-7f) return;
    if (bp_puntos_tls) bp_puntos_cerrar(bp_puntos_tls);
    bp_gstate g = *gs;
    g.fill_cs = BP_CS_PATTERN;
    g.fill_cs_obj = gs->stroke_cs_obj;
    g.fill_alpha = gs->stroke_alpha;
    memcpy(g.fill_rgb, gs->stroke_rgb, sizeof(g.fill_rgb));
    memcpy(g.fill_pat_name, gs->stroke_pat_name, sizeof(g.fill_pat_name));
    g.pat_res = gs->trz_res;
    g.pat_ctm = gs->trz_ctm;
    bp_path caja;
    bp_path_init(&caja);
    if (bp_segmento_patron(&caja, path, gs)) {
        bp_paint_fill(doc, arena, rc, fc, resources, &g, &caja, false, base_ctm, surf, num_threads, depth);
        bp_path_free(&caja);
        return;
    }
    bp_path_free(&caja);
    if (!bp_t3_gastar(doc, gs, path, 0.5 * fmin(fabs(gs->line_width) * bp_mat_scale(gs->ctm), 1e6) + 1.0, surf))
        return;
    /* En el rasterizador los extremos y biseles no salen del grosor más dos
     * píxeles. La punta de un inglete llega a su límite por el semigrosor.
     * Se amplía antes de recortar: el eje puede quedar fuera de la página. */
    const double punta = gs->miter_limit > 0.0 ? gs->miter_limit : 10.0;
    double ancho = fmax(bp_trazo_minimo(gs->line_width, surf->muestras), gs->line_width * fmax(1e-12, bp_mat_scale(gs->ctm)));
    if (bp_trazo_deformado(gs->ctm, gs->line_width, surf->muestras)) /* en ninguna dirección es más grueso */
        ancho = gs->line_width * hypot(hypot(gs->ctm.a, gs->ctm.b), hypot(gs->ctm.c, gs->ctm.d));
    double margen = ancho * (gs->line_join == 0 ? fmax(1.0, punta * 0.5) : 1.0) + 2.0;
    double x0, y0, x1, y1;
    bp_path_bbox_dev(path, gs->ctm, &x0, &y0, &x1, &y1);
    int caja_px[4] = {(int)floor(bp_clampd(x0 - margen, 0.0, surf->w)),
                      (int)floor(bp_clampd(y0 - margen, 0.0, surf->h)),
                      (int)ceil(bp_clampd(x1 + margen, 0.0, surf->w)),
                      (int)ceil(bp_clampd(y1 + margen, 0.0, surf->h))};
    if (caja_px[0] >= caja_px[2] || caja_px[1] >= caja_px[3]) return;
    /* Casi todos se pueden preparar y pintar por filas, sin una superficie del tamaño de la página. */
    float ninguna[4];
    bp_surface ts = {surf->w, surf->h, ninguna, false, NULL, surf->muestras};
    bool cabe;
    const double guiones = bp_cupo.guiones;
    bp_trazo_plan *plan = bp_trazo_diferir(path, gs->ctm, gs->line_width, gs->line_cap, gs->line_join, gs->miter_limit, gs->dash_arr, gs->dash_len,
                                           gs->dash_phase, gs->dash_largo, 0.0f, 0.0f, 0.0f, 1.0f, BP_BM_NORMAL, &ts, num_threads, &cabe);
    if (cabe && !plan) return; /* no pinta nada */
    float rgba_plan[4];
    bp_blend_mode bm_plan;
    if (plan && bp_trazo_plan_relleno(plan, rgba_plan, &bm_plan)) { /* solo un contorno, que se rellena entero: por filas saldría rayado */
        bp_trazo_plan_liberar(plan);
        plan = NULL;
    }
    if (plan) {
        int suya[4];
        bp_trazo_plan_caja(plan, suya);
        for (int k = 0; k < 2; k++) {
            if (suya[k] < caja_px[k]) suya[k] = caja_px[k];
            if (suya[k + 2] > caja_px[k + 2]) suya[k + 2] = caja_px[k + 2];
        }
        const bool hecho = suya[0] >= suya[2] || suya[1] >= suya[3] ||
                           bp_patron_mascara(doc, arena, rc, fc, resources, &g, base_ctm, NULL, plan, suya, surf, num_threads, depth);
        bp_trazo_plan_liberar(plan);
        if (hecho) return;
    }
    bp_cupo.guiones = guiones; /* se vuelven a cobrar al pintarlo */
    size_t npx = (size_t)surf->w * (size_t)surf->h;
    float *rgba = (float *)malloc(npx * 4u * sizeof(float));
    if (!rgba) {
        bp_pintura_perdida();
        return;
    }
    static const float transparente[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bp_caja_poner(rgba, npx, surf->w, caja_px, transparente, num_threads);
    ts.rgba = rgba;
    bp_rast_stroke_path(path, gs->ctm, gs->line_width, gs->line_cap, gs->line_join, gs->miter_limit,
                        gs->dash_arr, gs->dash_len, gs->dash_phase, gs->dash_largo,
                        0.0f, 0.0f, 0.0f, 1.0f, BP_BM_NORMAL, NULL, &ts, num_threads);
    (void)bp_patron_mascara(doc, arena, rc, fc, resources, &g, base_ctm, rgba, NULL, caja_px, surf, num_threads, depth);
    free(rgba);
}

static inline void bp_trazo_color(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc,
                                  const bp_val *resources, const bp_gstate *gs, bp_path *path, const bp_mat *base,
                                  bp_surface *surf, int num_threads, int depth) {
    bp_rs_ante(gs);
    if (gs->stroke_cs == BP_CS_PATTERN) bp_mg_libro.mal = true;
    if (gs->stroke_cs == BP_CS_PATTERN)
        bp_trazo_patron(doc, arena, rc, fc, resources, gs, path, *base, surf, num_threads, depth);
    else bp_paint_stroke(doc, arena, fc, resources, gs, path, surf, num_threads, depth);
}

#include "dibujo/kripta_relleno_trazo.inc" /* relleno y trazo como un solo objeto */

/* Como bp_gstate_ensure_clip_owned, para recortar a continuación con path: si el recorte solo puede dejar viva una
 * caja pequeña, la máscara sale del grupo del hilo con esa caja copiada y el resto, que el recorte mataría, ya a 0. */
static bool bp_gstate_clip_para(bp_gstate *gs, bp_path *path, bool par_impar, int w, int h, int nt) {
    if (gs->clip_owned && gs->clip_mask) return bp_gstate_ensure_clip_owned(gs, w, h);
    int c[4];
    bp_mascara *m = NULL;
    if (bp_mascaras_sirven(w, h)) {
        bp_path_asentar(path);
        if (!gs->clip_mask) m = bp_mascara_fija_tomar(path, gs->ctm, par_impar, false);
        if (!m && bp_rast_recorte_caja(path, gs->ctm, w, h, c) && bp_rs_caja_viva(gs, c) &&
            (size_t)(c[2] - c[0]) * (size_t)(c[3] - c[1]) <= (size_t)w * (size_t)h / 4u) {
            m = bp_mascara_tomar(c);
        }
        if (!m && !gs->clip_mask) m = bp_mascara_fija_tomar(path, gs->ctm, par_impar, true);
    }
    if (!m) return bp_gstate_clip_propia(gs, w, h, nt);
    if (m->fija) { /* mientras no se recorte, su caja es toda */
        c[0] = c[1] = c[3] = 0;
        c[2] = w;
    }
    for (int y = c[1]; y < c[3]; y++) {
        size_t i = (size_t)y * (size_t)w + (size_t)c[0], n = (size_t)(c[2] - c[0]);
        if (gs->clip_mask) memcpy(m->px + i, gs->clip_mask + i, n);
        else memset(m->px + i, 255, n);
    }
    if (m->fija) c[3] = h;
    memcpy(gs->clip_caja, c, sizeof(c));
    gs->clip_caja_de = m->px;
    gs->clip_mask = m->px;
    gs->clip_owned = true;
    gs->clip_grupo = m;
    return true;
}

/* Recorte de K0 sobre la máscara propia de gs; con su caja, por bp_rast_clip_caja si aplica (los mismos bytes). */
static void bp_recortar_mascara(bp_gstate *gs, bp_path *path, bool even_odd, int w, int h, int num_threads) {
    bp_path_asentar(path);
    bp_c1_fija *f = gs->clip_owned && gs->clip_grupo && gs->clip_grupo->fija ? &gs->clip_grupo->fija->e : NULL;
    if (f && f->estado == BP_FIJA_HECHA) {
        memcpy(gs->clip_caja, f->caja, sizeof(f->caja));
        return;
    }
    if (gs->clip_caja_de != gs->clip_mask ||
        bp_rast_clip_caja(path, gs->ctm, even_odd, gs->clip_mask, w, h, gs->clip_caja, true) < 0) {
        bool caja = gs->clip_caja_de == gs->clip_mask;
        bp_rast_clip_filas(path, gs->ctm, even_odd, gs->clip_mask, w, h, caja ? gs->clip_caja[1] : 0,
                           caja ? gs->clip_caja[3] : h, num_threads);
    }
    if (f && f->estado == BP_FIJA_PENDIENTE) {
        f->estado = BP_FIJA_HECHA;
        memcpy(f->caja, gs->clip_caja, sizeof(f->caja));
    }
}

typedef struct bp_mc_estado {
    int mc;       /* secuencias de contenido marcado abiertas */
    int oc_mc;    /* 0, o la profundidad de la secuencia que oculta */
    int oc_nivel; /* nivel de estado gráfico abierto al ocultar */
    bp_gstate *oc_gs; /* el estado de ese nivel; el de debajo es el que queda tras el EMC */
    unsigned cierres; /* los EMC que han quitado niveles de la pila */
    int64_t hondos;   /* q abiertos que no caben en la pila (bp_gs_hondos): con alguno, gs no es de ese nivel */
    uint8_t *tapa;    /* la máscara de ese nivel (bp_oc_tapar) */
    size_t tapa_n;
} bp_mc_estado;
static _Thread_local bp_mc_estado bp_mc;

/* Una máscara toda a cero, del hilo, para lo que se oculta: recortarla la deja igual, y ponerla a cero en cada secuencia, con una
 * página grande y cien mil capas, son minutos. Dura lo que el intérprete de más fuera. */
typedef struct bp_oc_cero {
    uint8_t *px;
    size_t n;
    int interpretes;
} bp_oc_cero;
static _Thread_local bp_oc_cero bp_cero;

/* Que nada de lo que se pinte en gs, que no tiene máscara suya, se vea. */
static void bp_oc_tapar(bp_gstate *gs, const bp_surface *surf) {
    const size_t n = (size_t)surf->w * (size_t)surf->h;
    bp_mc.tapa = NULL;
    if (!bp_cero.px || bp_cero.n < n) {
        uint8_t *px = (uint8_t *)calloc(n, 1);
        if (!px) {
            bp_pintura_perdida(); /* se vería */
            return;
        }
        free(bp_cero.px);
        bp_cero.px = px;
        bp_cero.n = n;
    }
    bp_mc.tapa = bp_cero.px;
    bp_mc.tapa_n = bp_cero.n;
    bp_cero.px = NULL;
    gs->clip_mask = bp_mc.tapa;
    gs->clip_owned = true;
    gs->clip_grupo = NULL;
    memset(gs->clip_caja, 0, sizeof(gs->clip_caja));
    gs->clip_caja_de = gs->clip_mask;
}

/* Un intérprete empieza con lo suyo y, al acabar, deja lo del que lo llama como estaba. Siempre: las capas pueden activarse a mitad, y lo
 * que quedara oculto en una secuencia sin cerrar taparía lo de fuera. */
static bp_mc_estado bp_mc_entrar(void) {
    const bp_mc_estado antes = bp_mc;
    bp_mc = (bp_mc_estado){0};
    bp_cero.interpretes++;
    return antes;
}
static void bp_mc_salir(bp_mc_estado antes) {
    bp_mc = antes;
    if (--bp_cero.interpretes > 0) return;
    free(bp_cero.px);
    bp_cero.px = NULL;
}

/* Lo que hay que hacer en vez de op: en una secuencia oculta, los trayectos solo se acaban (y recortan), y Do y sh no hacen nada (0). El
 * texto y las imágenes en línea se ejecutan igual: el primero avanza, y las otras llevan sus datos detrás. */
static inline uint32_t bp_oc_op(uint32_t op) {
    switch (op) {
    case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'): case BP_OP1('S'): case BP_OP1('s'):
    case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'):
        return BP_OP1('n');
    case BP_OP2('s', 'h'): case BP_OP2('D', 'o'):
        return 0;
    default:
        return op;
    }
}

/* Se deja de ocultar: la máscara de gs, si es la de bp_oc_tapar, para la siguiente. */
static void bp_oc_destapar(bp_gstate *gs) {
    if (!bp_mc.tapa || gs->clip_mask != bp_mc.tapa || !gs->clip_owned || gs->clip_grupo) return;
    if (gs->clip_mask == bp_ld_mascara_tls) bp_ld_ante_mascara(); /* lo que espera en el lienzo la lee, y puede pintarse ya soltada */
    gs->clip_mask = NULL;
    gs->clip_owned = false;
    if (bp_cero.px && bp_cero.n >= bp_mc.tapa_n) {
        free(bp_mc.tapa);
    } else {
        free(bp_cero.px);
        bp_cero.px = bp_mc.tapa;
        bp_cero.n = bp_mc.tapa_n;
    }
    bp_mc.tapa = NULL;
}

static inline void bp_oc_vaciar_lote(void) {
#if defined(KRIPTA_C1)
    bp_c1_vaciar_ctx(bp_c1_tls);
#endif
}

/* Un recorte hecho dentro de una capa oculta, en su mismo nivel de q, sigue tras el EMC: lo que no se ve no se pinta, pero
 * el estado gráfico cambia igual (ISO 32000-1, 8.11.3.2). La máscara de gs está a cero; se recorta la de debajo. */
static void bp_oc_recortar(const bp_gstate *gs, bp_path *path, bool even_odd, int w, int h, int num_threads) {
    bp_gstate *f = bp_mc.oc_gs - 1;
    bp_oc_vaciar_lote();
    if (bp_puntos_tls) bp_puntos_cortar(bp_puntos_tls);
    const bp_mat ctm = f->ctm;
    f->ctm = gs->ctm;
    if (bp_rs_apuntar_debajo(f, path, even_odd, w, h)) {
        a70_recorte_aparte(f, w, h);
        if (bp_gstate_clip_para(f, path, even_odd, w, h, num_threads)) bp_recortar_mascara(f, path, even_odd, w, h, num_threads);
    }
    f->ctm = ctm;
}

/* Los píxeles que deja vivos en la máscara el recorte de caja r: los que cubre a medias o más, a lo ancho, y en dos de sus cuatro subfilas, a lo
 * alto. Uno más estrecho puede no cubrir así ninguno: entonces, los que toca, y gs queda con clip_fino. Repetirlo no cambia nada. Los lados
 * caen a menudo justo en una subfila, y mover el origen, en una ventana, cambia su último bit: con float sale lo mismo que en la página. */
static void bp_recorte_vivos(bp_gstate *gs, const double r[4]) {
    for (int k = 0; k < 2; k++) {
        const float a = (float)bp_clampd(r[k], -1e8, 1e8), b = (float)bp_clampd(r[k + 2], -1e8, 1e8); /* como las aristas de la máscara */
        const double e = 1e-3;
        int p0 = (int)ceil(a - (k ? 0.625 : 0.5)), p1 = k ? (int)ceil(b - 0.375) : (int)floor(b + 0.5);
        if (b - a < 1.0) {
            const int i0 = (int)floor(a);
            p0 = p1 = i0;
            for (int i = i0; i < i0 + 2 && b - a > e; i++) {
                int subfilas = 0;
                for (int j = 0; j < 4; j++) subfilas += a <= i + 0.125 + 0.25 * j && i + 0.125 + 0.25 * j < b;
                if (!(k ? subfilas >= 2 : fmin(b, i + 1.0) - fmax(a, i) >= 0.5)) continue;
                if (p0 == p1) p0 = i;
                p1 = i + 1;
            }
            if (p0 == p1 && b - a > e) {
                gs->clip_fino = true;
                p0 = (int)floor(a + e);
                p1 = (int)ceil(b - e);
                if (p1 <= p0) p1 = p0 + 1;
            }
        }
        if (gs->clip_px[k] < p0) gs->clip_px[k] = p0;
        if (gs->clip_px[k + 2] > p1) gs->clip_px[k + 2] = p1;
    }
}

/* Una recta de los ejes dentro de un recorte tan estrecho que no deja vivo ningún píxel de la máscara: el borde de una celda de una tabla,
 * recortado a la mitad de su grosor, no se vería. Un recorte deja pintar en todo píxel que toca (ISO 32000-1, 10.6.5): path pasa a ser la parte
 * de la recta que cae en ellos, y el estado, g, que ya no recorta. Devuelve g, o gs si no es el caso; tampoco lo es en una capa oculta, que no
 * pinta porque su máscara está a cero (bp_oc_marca). */
static const bp_gstate *bp_raya_en_fino(const bp_gstate *gs, bp_path *path, bp_gstate *g) {
    const bp_mat m = gs->ctm;
    if (!gs->clip_fino || gs->clip_otro || bp_mc.oc_mc != 0 || gs->dash_len > 0 || path->sub_len != 1 || path->pt_len != 2 || path->faltan_cajas ||
        path->falta || path->por_aplanar || BP_SUB_CLOSED(&path->subs[0]) || !((m.b == 0.0 && m.c == 0.0) || (m.a == 0.0 && m.d == 0.0))) return gs;
    double c[4];
    bp_path_bbox_dev(path, m, &c[0], &c[1], &c[2], &c[3]);
    const bool vertical = c[0] == c[2];
    if (vertical == (c[1] == c[3])) return gs;
    const double lado[2] = {fabs(m.a) + fabs(m.c), fabs(m.b) + fabs(m.d)};
    for (int k = 0; k < 2; k++) {
        const double medio = gs->line_width > 0.0 ? 0.5 * gs->line_width * lado[k] : 0.5;
        const double sale = (k == 0) == vertical ? medio : gs->line_cap == 2 ? medio : gs->line_cap == 1 ? 0.25 * M_PI * medio : 0.0;
        c[k] = fmax(c[k] - sale, (double)gs->clip_px[k]);
        c[k + 2] = fmin(c[k + 2] + sale, (double)gs->clip_px[k + 2]);
        if (!(c[k] < c[k + 2])) return gs;
    }
    *g = *gs;
    g->clip_mask = NULL;
    g->clip_owned = g->clip_fino = g->aplazado_suyo = false;
    g->clip_grupo = NULL;
    g->clip_caja_de = NULL;
    g->aplazado = NULL;
    g->ctm = bp_mat_identity();
    g->line_cap = 0;
    g->line_width = vertical ? c[2] - c[0] : c[3] - c[1];
    const double x = 0.5 * (c[0] + c[2]), y = 0.5 * (c[1] + c[3]);
    bp_path_reset(path);
    bp_path_move(path, vertical ? x : c[0], vertical ? c[1] : y);
    bp_path_line(path, vertical ? x : c[2], vertical ? c[3] : y);
    return g;
}

/* bp_apply_pending_clip con gs->clip_antes ya puesto: también para rehacer un recorte aplazado, que clip_px ya cuenta. */
static void bp_aplicar_recorte(bp_gstate *gs, bp_path *path, int pending_clip, int w, int h, int num_threads) {
    double r[4];
    if (bp_patron_rectangulo(path, gs->ctm, r)) {
        bp_caja_comun(gs->clip_ruta, r);
        bp_recorte_vivos(gs, r);
    } else {
        /* La caja de lo que deja vivo, que en la página se mira en la máscara: con dos, la de lo que tienen en común no se sabe. */
        gs->clip_solo = bp_vt.w > 0 && !gs->clip_ajeno && !path->resumida && !path->faltan_cajas && !path->por_aplanar;
        if (gs->clip_solo) bp_path_bbox_dev(path, gs->ctm, &gs->clip_suya[0], &gs->clip_suya[1], &gs->clip_suya[2], &gs->clip_suya[3]);
        gs->clip_otro = gs->clip_ajeno = true;
    }
    if (bp_ld_pendiente()) {
        if (bp_puntos_tls) bp_puntos_ante_recorte(bp_puntos_tls, gs);
        bp_path_asentar(path);
        if (bp_ld_recortar(gs, path, pending_clip == 2, w, h, bp_mc.oc_mc != 0)) return;
    }
    if (!bp_rs_apuntar(gs, path, pending_clip == 2, w, h)) return;
    if (bp_mc.oc_mc != 0 && gs == bp_mc.oc_gs && bp_mc.hondos == 0) bp_oc_recortar(gs, path, pending_clip == 2, w, h, num_threads);
    if (gs->clip_mask && gs->clip_mask == bp_mc.tapa) return; /* ya no deja ver nada */
    if (bp_puntos_tls) bp_puntos_ante_recorte(bp_puntos_tls, gs); /* la racha se compone con el recorte de antes */
#ifdef KRIPTA_A70 /* A70 */
    /* Con el lote de C1 abierto A70 no tiene nada encolado y la máscara la escribe C1. Si no, un recorte que no quita
     * ningún píxel vivo deja la máscara como está, sin copiarla para los rellenos encolados; si quita, la copia y,
     * como C1 abrirá su lote y pintará la superficie en sus hilos, A70 acaba antes lo encolado. */
    if (a70_tls && !(bp_c1_tls && bp_c1_abierto(bp_c1_tls->lote, NULL, NULL))) {
        bp_path_asentar(path);
        if (gs->clip_mask && gs->clip_caja_de == gs->clip_mask &&
            bp_rast_clip_caja(path, gs->ctm, pending_clip == 2, gs->clip_mask, w, h, gs->clip_caja, false) == 0) {
            return;
        }
        a70_clip_cow(a70_tls, gs, w, h);
        if (bp_c1_tls) a70_drain(a70_tls);
    }
#endif /* A70 */
#if defined(KRIPTA_C1)
    {
        bp_c1_ctx *cx = bp_c1_tls;
        if (cx && bp_c1_es_de(cx, gs) && cx->surf->w == w && cx->surf->h == h) {
            if (cx->lote && bp_c1_abierto(cx->lote, NULL, NULL)) {
                if (gs->clip_owned && bp_c1_abierto(cx->lote, gs, gs->clip_mask) &&
                    bp_c1_meter_recorte(cx->lote, path, gs->ctm, pending_clip == 2)) {
                    bp_rs_en_lote(gs, cx->lote);
                    return;
                }
                bp_c1_vaciar(cx->lote);
            }
            if (bp_gstate_clip_para(gs, path, pending_clip == 2, w, h, num_threads)) {
                if (!cx->lote) cx->lote = bp_c1_lote_crear();
                const int *caja = gs->clip_caja_de == gs->clip_mask ? gs->clip_caja : NULL;
                if (cx->lote && bp_c1_abrir(cx->lote, gs, gs->clip_mask, caja, bp_c1_pagina, bp_c1_entera, cx->surf, cx->nt) &&
                    bp_c1_mascara_de(cx->lote, gs->clip_antes) && bp_c1_meter_recorte(cx->lote, path, gs->ctm, pending_clip == 2)) {
                    if (gs->clip_grupo && gs->clip_grupo->fija && gs->clip_grupo->fija->e.estado != BP_FIJA_ROTA)
                        bp_c1_sobre_fija(cx->lote, &gs->clip_grupo->fija->e);
                    bp_rs_en_lote(gs, cx->lote);
                    return;
                }
                if (cx->lote) bp_c1_vaciar(cx->lote);
                bp_recortar_mascara(gs, path, pending_clip == 2, w, h, num_threads);
            }
            return;
        }
    }
#endif
    if (bp_gstate_clip_para(gs, path, pending_clip == 2, w, h, num_threads)) {
        bp_recortar_mascara(gs, path, pending_clip == 2, w, h, num_threads);
    }
}

/* Una ruta vacía (también la de un rectángulo que el intérprete descarta por caer fuera de la página) recorta todo. */
static void bp_apply_pending_clip(bp_gstate *gs, bp_path *path, int pending_clip, int w, int h, int num_threads) {
    if (pending_clip == 0) return;
    const bool sabe = !gs->clip_otro && !gs->clip_ajeno;
    gs->clip_antes[0] = sabe ? gs->clip_px[0] : 0;
    gs->clip_antes[1] = sabe ? gs->clip_px[2] : 0;
    bp_aplicar_recorte(gs, path, pending_clip, w, h, num_threads);
}

/* Lo que necesita bp_paint_fill para rellenar el texto con un patrón: el intérprete que lo dibuja. */
typedef struct bp_relleno_ctx {
    bp_arena *arena;
    bp_res_cache *rc;
    bp_func_cache *fc;
    const bp_val *resources;
    bp_mat base_ctm;
    int num_threads;
} bp_relleno_ctx;

#include "fuentes/kripta_texto_junto.inc" /* /TK: letras translúcidas que se pisan */
#include "fuentes/kripta_texto.inc" /* texto con fuentes que no son Type3 */

/* El texto demasiado bajo para verse (bp_text_is_subpixel) no se lee si lo siguiente es ET: nada usa ya la
 * posición en que lo dejaría. */
static inline bool bp_next_op_is_ET(const uint8_t *p, const uint8_t *end) {
    while (p < end && (bp_cc[*p] & BP_CC_WS)) p++;
    return (p + 2 <= end && p[0] == 'E' && p[1] == 'T' &&
            (p + 2 == end || (bp_cc[p[2]] & BP_CC_STOP)));
}

/* Lo mismo sobre el lector: si el búfer se acaba antes de saberlo, se rellena (*pp salta el blanco). */
static bool bp_next_op_is_ET_cr(const uint8_t **pp, const uint8_t **pend, bp_content_reader *cr) {
    for (;;) {
        while (*pp < *pend && (bp_cc[**pp] & BP_CC_WS)) (*pp)++;
        if (*pend - *pp >= 3 || !cr || cr->eof) return bp_next_op_is_ET(*pp, *pend);
        bp_cr_refill(cr, pp, pend);
    }
}

static inline bool bp_texto_subpixel(const bp_mat *tm, const bp_mat *ctm, double font_size) {
    if (font_size == 0.0) return true;
    double c = tm->c * ctm->a + tm->d * ctm->c;
    double d = tm->c * ctm->b + tm->d * ctm->d;
    return (c * c + d * d) * (font_size * font_size) < BP_KF_ALTO_MINIMO * BP_KF_ALTO_MINIMO;
}

static inline bool bp_text_is_subpixel(const bp_gstate *gs) {
    if (gs->t3_font) return false; /* un CharProc puede pintar fuera del cuerpo nominal */
    if (gs->render_mode >= 4) return false; /* aunque no se vea, recorta */
    /* Un cuerpo negativo invierte ambos ejes al dibujar los glifos (ISO 32000-1, 9.4.4). */
    if (gs->render_mode >= 4) return false; /* aunque no deje tinta, recorta lo que sigue a su ET (9.3.6) */
    return bp_texto_subpixel(&gs->tm, &gs->ctm, gs->font_size);
}

static void bp_t3_show(bp_doc *doc, bp_gstate *gs, const bp_relleno_ctx *rel, const uint8_t *bytes, size_t len, bp_surface *surf);
/* Estado con que arranca el próximo intérprete (lo consume y lo borra), y anchura d0/d1 del CharProc en curso. */
static _Thread_local double *bp_t3_ancho;
/* Un contenido ya troceado (kripta_fuente_type3.inc): sus órdenes, con cuántos números lleva cada una en los 8 bits altos, y los números. */
typedef struct bp_t3_prog {
    int usos; /* con cache_mu */
    uint32_t n, nums, clen;
    const uint32_t *orden;
    double num[];
} bp_t3_prog;
/* Lo que apunta el próximo intérprete mientras ejecuta su contenido. */
typedef struct bp_t3_toma {
    uint32_t n, nums, cabe_n, cabe_nums;
    uint32_t *orden;
    double *num;
    bool entera; /* ha llegado al final */
    bool no;     /* lleva algo que no se puede repetir */
} bp_t3_toma;
static _Thread_local const bp_t3_prog *bp_t3_prog_semilla;
static _Thread_local bp_t3_toma *bp_t3_toma_semilla;
static bool bp_t3_apuntar(bp_t3_toma *t, uint32_t op_code, const bp_op_val *ops, int n_ops);
static void bp_t3_tf(bp_doc *doc, bp_arena *arena, bp_gstate *gs, const bp_val *fdict,
                     const bp_val *resources, int depth);

static void bp_draw_text_bytes(bp_doc *doc, bp_gstate *gs, const bp_relleno_ctx *rel, const uint8_t *bytes,
                               size_t len, bp_surface *surf, int depth) {
    if (!bytes || len == 0) return;
    if (gs->render_mode != 3) bp_rs_ante(gs);
    if (gs->t3_font) { /* Type3: cada glifo es un flujo de contenido (kripta_fuente_type3.inc) */
        bp_t3_show(doc, gs, rel, bytes, len, surf);
        return;
    }
    bp_kf_dibujar(doc, gs, rel, bytes, len, surf, depth);
}

#include "imagen/kripta_imagen_borde.inc"

/* Pinta un XObject imagen (o una imagen en línea) como Do: con recorte o máscara suave, en una superficie
 * aparte que luego se compone; si no, directamente. Una ImageMask pinta con el color de relleno.
 * Devuelve qué máscara de la imagen se usó. Si la hay, se omite la del estado gráfico, también
 * al componer el objeto de un grupo knockout (ISO 32000-1, tabla 89 y 11.6.4.3). */
static bp_mascara_imagen bp_pintar_imagen(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *resources,
                             const bp_gstate *gs, const bp_val *xobj, bp_surface *surf, int num_threads,
                             int depth, bp_mat base_ctm, bp_res_cache *rc) {
    bp_val xobj_cs;
    xobj = bp_objeto_con_defecto(doc, arena, fc, resources, xobj, &xobj_cs);
    const bp_val *im = gs->fill_cs == BP_CS_PATTERN && gs->fill_pat_name[0] ?
                       bp_dict_get_resolved(doc, arena, xobj->u.stream.dict, "ImageMask") : NULL;
    bool patron = im && im->type == BP_VAL_BOOL && im->u.b;
    const bool forma = bp_ko_solo_forma() && !gs->alfa_forma;
    bp_mascara_imagen mascara = forma ? BP_IM_SOLO_FORMA : BP_IM_SIN_MASCARA;
    const bool opaca = gs->fill_alpha >= 1.0f && gs->bm == BP_BM_NORMAL && !gs->smask_dict;
    /* antes de mirar si se ve: en una ventana en la que no cae, lo de después tiene que salir como en la página */
    if (!opaca || !bp_mat_de_cuartos(gs->ctm)) bp_tiras_olvidar(&fc->tiras);
    bp_ib_borde borde = {0};
    const bool suave = bp_ib_empezar(doc, arena, gs, xobj, surf, &borde);
    if (borde.vacio) return BP_IM_SIN_MASCARA;
    if (!suave) bp_rs_ante_imagen(gs);
    const bp_mat ctm = opaca && !suave ? bp_imagen_fina(doc, arena, xobj, gs->ctm, &fc->tiras) : gs->ctm;
    int caja[4];
    if (suave) {
        memcpy(caja, borde.caja, sizeof(caja));
    } else if (patron || gs->clip_mask || gs->smask_dict) {
        bp_path cuadro;
        bp_path_init(&cuadro);
        bp_path_rect(&cuadro, 0.0, 0.0, 1.0, 1.0);
        bp_caja_ruta(&cuadro, ctm, surf->w, surf->h, caja);
        bp_path_free(&cuadro);
        /* fuera de la caja del recorte no se vería: un trozo de una imagen grande cuesta lo que el trozo */
        if (gs->clip_mask && gs->clip_caja_de == gs->clip_mask) {
            for (int i = 0; i < 2; i++) {
                if (caja[i] < gs->clip_caja[i]) caja[i] = gs->clip_caja[i];
                if (caja[i + 2] > gs->clip_caja[i + 2]) caja[i + 2] = gs->clip_caja[i + 2];
            }
        }
        if (caja[0] >= caja[2] || caja[1] >= caja[3]) return BP_IM_SIN_MASCARA;
    }
    if (patron) {
        size_t npx = (size_t)surf->w * (size_t)surf->h;
        float *irgba = (float *)malloc(npx * 4u * sizeof(float));
        if (!irgba) {
            bp_pintura_perdida();
            return BP_IM_SIN_MASCARA;
        }
        static const float transparente[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        bp_caja_poner(irgba, npx, surf->w, caja, transparente, num_threads);
        bp_surface isurf = {surf->w, surf->h, irgba, false, NULL, surf->muestras};
        bp_render_image_xobject_fill(doc, arena, xobj, ctm, 1.0f, BP_BM_NORMAL, &isurf, num_threads, gs->fill_rgb, NULL,
                                     caja, borde.dentro);
        (void)bp_patron_mascara(doc, arena, rc, fc, resources, gs, base_ctm, irgba, NULL, caja, surf, num_threads, depth);
        free(irgba);
    } else if (gs->clip_mask && !gs->smask_dict && surf->rgba && gs->fill_alpha > 1e-7f) {
        const bp_capa capa = {gs->clip_mask, gs->fill_alpha, gs->bm};
        bp_render_image_xobject_capa(doc, arena, xobj, ctm, &capa, surf, num_threads, gs->fill_rgb, &mascara, caja,
                                     borde.dentro);
    } else if (gs->clip_mask || gs->smask_dict) {
        size_t npx = (size_t)surf->w * (size_t)surf->h;
        float *irgba = (float *)malloc(npx * 4u * sizeof(float));
        if (irgba) {
            static const float transparente[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            bp_caja_poner(irgba, npx, surf->w, caja, transparente, num_threads);
            bp_surface isurf = {surf->w, surf->h, irgba, false, NULL, surf->muestras};
            bp_render_image_xobject_fill(doc, arena, xobj, ctm, 1.0f, BP_BM_NORMAL, &isurf, num_threads,
                                         gs->fill_rgb, &mascara, caja, borde.dentro);
            float *propia;
            const bp_val *dic = mascara == BP_IM_FORMA || mascara == BP_IM_ALFA ? NULL : gs->smask_dict;
            const float *lum = bp_mascara_suave(doc, arena, fc, dic, gs->smask_ctm, resources, gs->clip_mask, surf,
                                                caja, num_threads, depth, &propia);
            bp_composite_surface_caja(surf, &isurf, caja, lum, gs->fill_alpha, gs->bm, num_threads);
            free(propia);
            free(irgba);
        } else {
            bp_pintura_perdida();
        }
    } else {
        bp_render_image_xobject_fill(doc, arena, xobj, ctm, gs->fill_alpha, gs->bm, surf, num_threads,
                                     gs->fill_rgb, &mascara, suave ? caja : NULL, borde.dentro);
    }
    if (suave) bp_rs_patron_acabar();
    return mascara == BP_IM_SOLO_FORMA ? BP_IM_SIN_MASCARA : forma && mascara == BP_IM_ALFA ? BP_IM_FORMA : mascara;
}

#include "imagen/kripta_imagen_inline.inc" /* imágenes en línea BI/ID/EI */
#include "contenido/kripta_herencia.inc" /* lo que un formulario hereda de quien lo pinta */
#include "contenido/kripta_formulario_pintado.inc"

/* Contenido opcional (kripta_contenido_opcional.inc): con algún OCG apagado en el documento, BMC/BDC/EMC llevan la
 * cuenta del contenido marcado de este intérprete (bp_mc, por hilo; cada intérprete guarda y repone la del que lo
 * llamó). /OC /nombre BDC con una capa no visible abre un nivel de estado gráfico con el recorte vacío, así
 * que nada de lo que siga pinta, pero los operadores de estado se ejecutan (8.11.3.2). Su EMC cierra el nivel
 * y conserva el estado que se cambió dentro, recorte incluido (bp_oc_recortar). Sin OCG apagados, estos operadores no hacen
 * nada. */

/* bp_gstate_clip_soltar, o a la espera si los rellenos encolados de A70 aún usan la máscara. */
static void bp_gstate_clip_retirar(bp_gstate *gs);

static void bp_oc_marca(bp_doc *doc, bp_arena *arena, const bp_val *resources, bp_surface *surf,
                        bp_gstate *gs_stack, int *gs_top_io, const bp_op_val *ops, int n_ops,
                        const bp_tok_buf *tb, uint32_t op_code) {
    int gs_top = *gs_top_io;
    if (op_code == BP_OP3('B', 'M', 'C')) {
        bp_mc.mc++;
        return;
    }
    if (op_code == BP_OP3('B', 'D', 'C')) {
        bp_mc.mc++;
        if (bp_mc.oc_mc != 0 || n_ops < 2 || ops[n_ops - 2].kind != TOK_NAME || ops[n_ops - 1].kind != TOK_NAME)
            return;
        if (strcmp(bp_op_name(tb, &ops[n_ops - 2]), "OC") != 0) return;
        bp_val *props = bp_dict_get_resolved(doc, arena, resources, "Properties");
        bp_val *pv = bp_dict_get(props, bp_op_name(tb, &ops[n_ops - 1]));
        if (!pv || bp_oc_visible(doc, arena, pv) || gs_top + 1 >= BP_MAX_GSTATE) return;
        bp_oc_vaciar_lote();
        gs_stack[gs_top + 1] = gs_stack[gs_top];
        gs_stack[gs_top + 1].clip_owned = false;
        gs_top++;
        bp_rs_romper(&gs_stack[gs_top]);
        bp_oc_tapar(&gs_stack[gs_top], surf);
        bp_mc.oc_mc = bp_mc.mc;
        bp_mc.oc_nivel = gs_top;
        bp_mc.oc_gs = &gs_stack[gs_top];
        *gs_top_io = gs_top;
        return;
    }
    /* EMC */
    if (bp_mc.mc <= 0) return;
    if (bp_mc.oc_mc == bp_mc.mc) {
        int lvl = bp_mc.oc_nivel;
        if (lvl >= 1 && gs_top >= lvl) {
            bp_oc_vaciar_lote(); /* puede apuntar a las máscaras que se liberan */
            if (bp_puntos_tls) bp_puntos_cortar(bp_puntos_tls); /* y la racha */
            bp_gstate dentro = gs_stack[lvl];
            bp_mc.cierres++;
            bp_mc.hondos = 0; /* los que hubiera eran de dentro (bp_gs_hondos_podar) */
            if (bp_rs_tls) bp_rs_cerrar_desde(bp_rs_tls, lvl);
            for (; gs_top >= lvl; gs_top--) {
                if (gs_top == lvl) bp_oc_destapar(&gs_stack[lvl]);
                bp_gstate_clip_soltar(&gs_stack[gs_top]);
            }
            const bp_gstate fuera = gs_stack[lvl - 1];
            bp_gstate *g = &gs_stack[lvl - 1];
            *g = dentro;
            g->clip_mask = fuera.clip_mask;
            g->clip_owned = fuera.clip_owned;
            g->clip_grupo = fuera.clip_grupo;
            memcpy(g->clip_caja, fuera.clip_caja, sizeof(g->clip_caja));
            g->clip_caja_de = fuera.clip_caja_de;
            *gs_top_io = gs_top;
        }
        bp_mc.tapa = NULL; /* si es de un q que no cupo en la pila, la suelta bp_gs_hondos_podar */
        bp_mc.oc_mc = 0;
        bp_mc.oc_nivel = 0;
        bp_mc.oc_gs = NULL;
    }
    bp_mc.mc--;
}

/* Q con una capa oculta abierta: si cierra el nivel que abrió su BDC, lo que hay que quitar es el estado de debajo, y lo
 * que quede sigue oculto hasta el EMC. Devuelve false si es un Q corriente. */
static bool bp_oc_restaurar(bp_gstate *gs_stack, int *gs_top_io, const bp_surface *surf) {
    int lvl = bp_mc.oc_nivel;
    if (bp_mc.oc_mc == 0 || *gs_top_io != lvl) return false;
    if (lvl < 2) return true; /* sin q: no hay nada que restaurar */
    bp_oc_vaciar_lote();
    if (bp_puntos_tls) bp_puntos_cerrar(bp_puntos_tls);
    bp_rs_cerrar(&gs_stack[lvl - 1]);
    bp_rs_romper(&gs_stack[lvl - 1]); /* oculto hasta el EMC */
    a70_saldar(); /* puede leer la que se guarda para otra vez */
    bp_oc_destapar(&gs_stack[lvl]);
    bp_gstate_clip_retirar(&gs_stack[lvl]);
    bp_gstate_clip_retirar(&gs_stack[lvl - 1]);
    gs_stack[lvl - 1] = gs_stack[lvl - 2];
    gs_stack[lvl - 1].clip_owned = false;
    bp_oc_tapar(&gs_stack[lvl - 1], surf);
    bp_mc.oc_nivel = *gs_top_io = lvl - 1;
    bp_mc.oc_gs = &gs_stack[lvl - 1];
    return true;
}

/* Los q que no caben en la pila de BP_MAX_GSTATE niveles: su estado se guarda aquí y se sigue en el último nivel, y Q lo
 * devuelve a él. Los seguidos que guardan el mismo estado comparten uno, y van contados: miles de q sin nada en medio no ocupan
 * más que el primero. Pasados BP_GS_HONDOS_MAX distintos, o sin memoria, solo se cuentan, para que cada Q cierre su q. Tampoco se
 * guardan más de BP_MAX_GSTATE con recorte propio, que es una máscara de toda la superficie: así no ocupan más que los de la pila. */
enum { BP_GS_HONDOS_MAX = 1024 };
typedef struct bp_gs_hondo {
    bp_gstate gs;
    uint64_t veces; /* los q que lo comparten */
} bp_gs_hondo;
typedef struct bp_gs_hondos {
    bp_gs_hondo *v;
    int n, cap, mascaras;
    int nivel; /* con alguno, el nivel de la pila que comparten */
    uint64_t sobran;
    unsigned cierres; /* bp_mc.cierres al abrir el primero */
} bp_gs_hondos;

/* Lo aplazado puede apuntar al nivel que va a cambiar. */
static void bp_gs_hondos_vaciar(void) {
    bp_oc_vaciar_lote();
    if (bp_puntos_tls) bp_puntos_cerrar(bp_puntos_tls);
}

/* El EMC que cierra una capa oculta quita los niveles que se abrieron dentro, y con ellos estos. */
static void bp_gs_hondos_podar(bp_gs_hondos *h) {
    if ((h->n == 0 && h->sobran == 0) || h->cierres == bp_mc.cierres) return;
    bp_gs_hondos_vaciar();
    while (h->n > 0) bp_gstate_clip_soltar(&h->v[--h->n].gs);
    h->mascaras = 0;
    h->sobran = 0;
    bp_mc.hondos = 0;
    bp_rs_podar(h->nivel);
}

/* Los bytes de dos estados. Sin pararse en el primero distinto, que así el compilador lo hace a bloques: casi siempre son iguales. */
static bool bp_gs_mismos(const bp_gstate *a, const bp_gstate *b) {
    enum { PALABRAS = sizeof(bp_gstate) / sizeof(uint64_t) };
    _Static_assert(sizeof(bp_gstate) % sizeof(uint64_t) == 0, "bp_gstate a palabras");
    uint64_t d = 0;
    for (size_t i = 0; i < PALABRAS; i++) {
        uint64_t x, y;
        memcpy(&x, (const char *)a + i * sizeof(x), sizeof(x));
        memcpy(&y, (const char *)b + i * sizeof(y), sizeof(y));
        d |= x ^ y;
    }
    return d == 0;
}

/* ¿Sigue gs como lo guardó el último q, sin nada que quitar al cerrarlo? El de la máscara es quien la guardó. */
static bool bp_gs_hondos_igual(const bp_gs_hondos *h, const bp_gstate *gs, bool seguido) {
    if (h->n == 0 || h->sobran > 0 || gs->clip_owned || bp_rs_en_nivel(gs)) return false;
    if (seguido) return true;
    bp_gstate *const v = &h->v[h->n - 1].gs;
    const bool suya = v->clip_owned;
    v->clip_owned = false;
    const bool igual = bp_gs_mismos(v, gs);
    v->clip_owned = suya;
    return igual;
}

/* seguido: lo último que se ha ejecutado es otro q, así que gs no ha cambiado y no hace falta compararlo. */
static void bp_gs_hondos_q(bp_gs_hondos *h, bp_gstate *gs, bool seguido) {
    if (h->n == 0 && h->sobran == 0) h->cierres = bp_mc.cierres;
    bp_mc.hondos++;
    if (bp_gs_hondos_igual(h, gs, seguido)) {
        h->v[h->n - 1].veces++;
        return;
    }
    if (h->sobran == 0 && h->n == h->cap && h->cap < BP_GS_HONDOS_MAX) {
        const int cap = h->cap ? 2 * h->cap : 64;
        bp_gs_hondo *v = (bp_gs_hondo *)realloc(h->v, (size_t)cap * sizeof(bp_gs_hondo));
        if (v) {
            h->v = v;
            h->cap = cap;
        }
    }
    if (h->sobran > 0 || h->n == h->cap || (gs->clip_owned && h->mascaras == BP_MAX_GSTATE)) {
        h->sobran++;
        return;
    }
    bp_gs_hondos_vaciar();
    memcpy(&h->v[h->n].gs, gs, sizeof(*gs)); /* con su relleno: se compara entero */
    h->v[h->n++].veces = 1;
    h->mascaras += gs->clip_owned;
    gs->clip_owned = false;
}

/* El Q de uno de esos q; false si no hay ninguno abierto. */
static bool bp_gs_hondos_Q(bp_gs_hondos *h, bp_gstate *gs) {
    bp_gs_hondos_podar(h);
    if (h->sobran > 0) {
        bp_mc.hondos--;
        h->sobran--;
        return true;
    }
    if (h->n == 0) return false;
    bp_mc.hondos--;
    bp_gs_hondos_vaciar();
    bp_rs_cerrar(gs);
    bp_gstate_clip_retirar(gs);
    bp_gs_hondo *const v = &h->v[h->n - 1];
    memcpy(gs, &v->gs, sizeof(*gs));
    if (--v->veces > 0) { /* queda otro q con él, que es quien tiene la máscara */
        gs->clip_owned = false;
        return true;
    }
    h->n--;
    h->mascaras -= gs->clip_owned;
    return true;
}

/* ¿Cabe otro q en la pila? Desde BP_MAX_GSTATE, con no más de otros tantos recortes propios, que son máscaras enteras. */
static bool bp_gs_cabe(const bp_gstate *pila, int tope, int niveles) {
    if (tope + 1 < BP_MAX_GSTATE) return true;
    if (tope + 1 >= niveles) return false;
    int n = 0;
    if (pila[tope].clip_owned) {
        for (int i = BP_MAX_GSTATE - 1; i <= tope; i++) n += pila[i].clip_owned;
    }
    return n <= BP_MAX_GSTATE;
}

/* q, con una pila de tantos niveles. */
static inline void bp_gs_q(bp_gstate *pila, int *tope, int niveles, bp_gs_hondos *h, bool seguido) {
    bp_gs_hondos_podar(h); /* antes de mirar si hay: tras el EMC se vuelve a la pila */
    const bool hay = h->n > 0 || h->sobran > 0;
    if (hay || !bp_gs_cabe(pila, *tope, niveles)) {
        if (!hay) h->nivel = *tope;
        bp_gs_hondos_q(h, &pila[*tope], seguido);
        return;
    }
    pila[*tope + 1] = pila[*tope];
    pila[++*tope].clip_owned = false;
    pila[*tope].aplazado_suyo = false;
}

static void bp_gs_hondos_liberar(bp_gs_hondos *h) {
    while (h->n > 0) bp_gstate_clip_soltar(&h->v[--h->n].gs);
    free(h->v);
    h->v = NULL;
}

/* Tolerancia (BP_APLANADO_PX) y, con surf, vista de las curvas del contenido con el estado gs en la superficie surf: la de surf
 * ampliada 2 px por el antialias más lo que el trazo puede sobresalir de la ruta (media anchura por el límite de
 * inglete, o 1,5 por las puntas cuadradas). Con guiones, con todos los vértices: la longitud de lo que cae fuera mueve los guiones
 * de dentro. Las filas de la página, solo en su contenido (depth 0): lo demás no lleva más líneas (bp_paint_fill). */
static double bp_curva_parametros(const bp_gstate *gs, const bp_surface *surf, int depth, double px, bool *con_vista, bp_vista *v) {
    *con_vista = surf != NULL;
    if (*con_vista) {
        const double trazo = 0.5 * fabs(gs->line_width) * bp_mat_norma(gs->ctm) * fmax(gs->miter_limit, 1.5), m = 2.0 + trazo;
        *v = (bp_vista){gs->ctm, -m, -m, (double)surf->w + m, (double)surf->h + m, trazo, gs->dash_len > 0,
                        bp_vt.w > 0 && gs->fill_cs == BP_CS_PATTERN, depth ? 0.0 : bp_c1_entera[1], depth ? 0.0 : bp_c1_entera[3], {0.0, 0.0, 0.0, 0.0}};
        const double *e = bp_c1_entera;
        if (e[0] < 0.0 || e[1] < 0.0 || e[2] > surf->w || e[3] > surf->h) memcpy(v->pagina, e, sizeof(v->pagina));
    }
    return bp_aplanado(gs->ctm, px);
}

/* Anota en path->curvas la curva que sigue al punto actual, sin aplanarla. false si la ruta no es solo un `m` y curvas
 * por aplanar, si ya hay BP_CURVAS_MAX o si el estado ha cambiado desde la primera: va como siempre. */
static bool bp_curva_anotar(bp_path *path, const bp_gstate *gs, const bp_surface *surf, int depth, double x1, double y1, double x2,
                            double y2, double x3, double y3) {
    bp_curvas *q = path->curvas;
    if (!q || path->sub_len != 1 || path->pt_len != 1 || BP_SUB_CLOSED(&path->subs[0])) return false;
    if (!path->por_aplanar) {
        q->n = 0;
        q->pt_len = 1;
        q->p[0] = path->pts[0];
        q->tol = bp_curva_parametros(gs, surf, depth, BP_APLANADO_PX, &q->con_vista, &q->vista);
        q->ctm = gs->ctm;
        q->grosor = gs->line_width;
        q->inglete = gs->miter_limit;
        q->guiones = gs->dash_len;
        path->por_aplanar = true;
    } else if (q->n == BP_CURVAS_MAX || q->grosor != gs->line_width || q->inglete != gs->miter_limit ||
               q->guiones != gs->dash_len || memcmp(&q->ctm, &gs->ctm, sizeof(bp_mat)) != 0) {
        return false;
    }
    bp_pt *d = &q->p[3 * q->n + 1];
    d[0] = (bp_pt){x1, y1};
    d[1] = (bp_pt){x2, y2};
    d[2] = (bp_pt){x3, y3};
    q->n++;
    path->cur_x = x3;
    path->cur_y = y3;
    return true;
}

/* ¿Pasa por la página entera la curva de path que va por x e y desde el punto actual, y no se ve entera en la ventana? Ahí saldrá
 * resumida en su cuerda, que puede hacer pasar el trayecto por un rectángulo. */
static bool bp_curva_en_pagina(const bp_path *path, const bp_gstate *gs, const bp_surface *surf, const double x[3], const double y[3]) {
    const double *e = bp_c1_entera;
    if (!(e[0] < e[2] && e[1] < e[3]) || !surf || !path->has_cur) return false;
    bp_pt p[4];
    bp_mat_apply(gs->ctm, path->cur_x, path->cur_y, &p[0].x, &p[0].y);
    for (int i = 0; i < 3; i++) bp_mat_apply(gs->ctm, x[i], y[i], &p[i + 1].x, &p[i + 1].y);
    bool dentro = true;
    for (int i = 0; i < 4; i++) dentro = dentro && p[i].x >= 0.0 && p[i].x <= surf->w && p[i].y >= 0.0 && p[i].y <= surf->h;
    for (int k = 0; !dentro && k <= 32; k++) {
        const double t = k / 32.0, s = 1.0 - t, a = s * s * s, b = 3.0 * s * s * t, c = 3.0 * s * t * t, d = t * t * t;
        const double px = a * p[0].x + b * p[1].x + c * p[2].x + d * p[3].x, py = a * p[0].y + b * p[1].y + c * p[2].y + d * p[3].y;
        if (px > e[0] && px < e[2] && py > e[1] && py < e[3]) return true;
    }
    return false;
}

/* Bézier del contenido (c, v, y) en la ruta, con la CTM de gs y para la superficie surf: tolerancia BP_APLANADO_PX,
 * o BP_APLANADO_PX_HOLGADO si la ruta ya tiene BP_RUTA_PUNTOS_FINOS puntos. */
static void bp_contenido_cubica(bp_path *path, const bp_gstate *gs, const bp_surface *surf, int depth, double x1, double y1,
                                double x2, double y2, double x3, double y3) {
    if (!path->curva_fuera) path->curva_fuera = bp_curva_en_pagina(path, gs, surf, (const double[3]){x1, x2, x3}, (const double[3]){y1, y2, y3});
    if (!path->ondula) {
        const bp_mat *m = &gs->ctm;
        const double a = m->b * path->cur_x + m->d * path->cur_y, b = m->b * x1 + m->d * y1, c = m->b * x2 + m->d * y2, d = m->b * x3 + m->d * y3;
        path->ondula = !((a <= b && b <= c && c <= d) || (a >= b && b >= c && c >= d));
    }
    if (bp_curva_anotar(path, gs, surf, depth, x1, y1, x2, y2, x3, y3)) return;
    bool con_vista;
    bp_vista v;
    double px = path->pt_len < BP_RUTA_PUNTOS_FINOS ? BP_APLANADO_PX : BP_APLANADO_PX_HOLGADO;
    double tol = bp_curva_parametros(gs, surf, depth, px, &con_vista, &v);
    bp_path_cubic(path, x1, y1, x2, y2, x3, y3, tol, con_vista ? &v : NULL);
}

/* Los últimos patrones largos de un contenido, que se comparten: repetir `d` o `gs` no gasta más memoria. Entre todos no
 * pasan de BP_GUIONES_MAX tramos; agotados, el trazo sale continuo. */
#define BP_GUIONES_MAX (4 << 20)
enum { BP_GUIONES_VISTOS = 16 };
typedef struct bp_guiones_vistos {
    const bp_guiones_largo *g[BP_GUIONES_VISTOS];
    const bp_val *origen[BP_GUIONES_VISTOS]; /* el /D de donde salió, o NULL si es de `d` */
    int turno, usados;
} bp_guiones_vistos;

/* Longitud k del patrón que se está leyendo: de los operandos de `d` o del array de /D. */
typedef struct bp_guiones_fuente {
    bp_doc *doc;
    bp_arena *arena;
    const bp_op_val *ops;
    const bp_val *array;
} bp_guiones_fuente;

/* Los de toda la página: un formulario que se dibuja miles de veces lee el suyo en cada una. */
typedef struct bp_guiones_nota {
    struct bp_guiones_nota *sig;
    const bp_guiones_largo *g;
    bp_val *const *lista; /* la lista de donde salió, que no cambia de sitio, o NULL si es de `d` */
    uint64_t huella;      /* de sus longitudes, si es de `d` */
} bp_guiones_nota;
typedef struct bp_guiones_pagina {
    unsigned n, cubos; /* una potencia de dos */
    bp_guiones_nota **cubo;
    bp_guiones_nota *pocos[16];
} bp_guiones_pagina;

static bp_guiones_nota **bp_guiones_cubo(const bp_guiones_pagina *t, const bp_guiones_nota *a) {
    const uint64_t h = (a->lista ? (uint64_t)(uintptr_t)a->lista : a->huella) * 0x9E3779B97F4A7C15ull;
    return &t->cubo[(h >> 32) & (t->cubos - 1u)];
}

/* Cuatro veces más cubos cuando hay dos notas en cada uno. Sin memoria, se queda como está. */
static void bp_guiones_crecer(bp_arena *arena, bp_guiones_pagina *t) {
    if (t->n < 2u * t->cubos || t->cubos >= 1u << 24) return;
    bp_guiones_pagina m = {t->n, 4u * t->cubos, NULL, {NULL}};
    if (!(m.cubo = (bp_guiones_nota **)bp_arena_alloc(arena, m.cubos * sizeof(*m.cubo)))) return;
    memset(m.cubo, 0, m.cubos * sizeof(*m.cubo));
    for (unsigned i = 0; i < t->cubos; i++) {
        for (bp_guiones_nota *q = t->cubo[i], *sig; q; q = sig) {
            bp_guiones_nota **c = bp_guiones_cubo(&m, q);
            sig = q->sig;
            q->sig = *c;
            *c = q;
        }
    }
    t->cubo = m.cubo;
    t->cubos = m.cubos;
}

static double bp_guiones_leer(const bp_guiones_fuente *f, int k) {
    const double v = f->ops ? (f->ops[k].kind == TOK_NUM ? f->ops[k].u.num : 0.0)
                            : bp_val_num(bp_resolve(f->doc, f->arena, f->array->u.arr.items[k]), 0.0);
    return v > 0.0 && bp_finito(v) ? v : 0.0;
}

/* Si las n longitudes de f son una vuelta de BP_GUIONES_CORTO o menos repetida, cuántas tiene la más corta; si no, 0. */
static int bp_guiones_vuelta(const bp_guiones_fuente *f, size_t n) {
    double ult[BP_GUIONES_CORTO];
    uint32_t vale = 0; /* bit p - 1: hasta aquí se repiten de p en p */
    for (size_t p = 1; p <= BP_GUIONES_CORTO; p++) vale |= n % p == 0 ? 1u << (p - 1) : 0u;
    for (size_t k = 0; k < n && vale; k++) {
        const double l = bp_guiones_leer(f, (int)k);
        for (size_t p = 1; p <= BP_GUIONES_CORTO && p <= k; p++) {
            if (ult[(k - p) % BP_GUIONES_CORTO] != l) vale &= ~(1u << (p - 1));
        }
        ult[k % BP_GUIONES_CORTO] = l;
    }
    for (int p = 1; p <= BP_GUIONES_CORTO; p++) {
        if (vale >> (p - 1) & 1u) return p;
    }
    return 0;
}

/* ¿Son de g las n longitudes de f? */
static bool bp_guiones_iguales(const bp_guiones_largo *g, const bp_guiones_fuente *f, size_t n) {
    if ((size_t)g->n != n * (1 + (n & 1))) return false;
    double suma = 0.0;
    size_t k = 0;
    while (k < n && g->suma[k] == suma) suma += bp_guiones_leer(f, (int)k++);
    return k == n && g->suma[n] == suma;
}

/* Las n longitudes de f preparadas para trazar, o NULL sin memoria o si no se pueden sumar. Quedan en la arena una sola vez. */
static const bp_guiones_largo *bp_guiones_preparar(const bp_guiones_fuente *f, size_t n) {
    bp_guiones_pagina *t = f->arena->guiones;
    if (!t && (t = (bp_guiones_pagina *)bp_arena_alloc(f->arena, sizeof(*t)))) {
        memset(t, 0, sizeof(*t));
        t->cubos = sizeof(t->pocos) / sizeof(t->pocos[0]);
        t->cubo = t->pocos;
        f->arena->guiones = t;
    }
    bp_guiones_nota a = {.lista = f->array ? f->array->u.arr.items : NULL, .huella = n};
    for (size_t k = 0; !a.lista && k < n; k++) {
        const double l = bp_guiones_leer(f, (int)k);
        uint64_t b;
        memcpy(&b, &l, sizeof(b));
        a.huella = (a.huella ^ b) * 0x9E3779B97F4A7C15ull;
        a.huella ^= a.huella >> 29;
    }
    for (const bp_guiones_nota *q = t ? *bp_guiones_cubo(t, &a) : NULL; q; q = q->sig)
        if (q->lista == a.lista && q->huella == a.huella && (a.lista || bp_guiones_iguales(q->g, f, n))) return q->g;
    const size_t tramos = n * (1 + (n & 1));
    bp_guiones_largo *v = (bp_guiones_largo *)bp_arena_alloc(f->arena, sizeof(*v));
    double *m = (double *)bp_arena_alloc(f->arena, 2u * (tramos + 1u) * sizeof(double));
    if (!v || !m) return NULL;
    *v = (bp_guiones_largo){(int)tramos, m, m + tramos + 1u};
    m[0] = v->tinta[0] = 0.0;
    for (size_t k = 0; k < tramos; k++) {
        const double l = bp_guiones_leer(f, (int)(k < n ? k : k - n));
        v->suma[k + 1] = v->suma[k] + l;
        v->tinta[k + 1] = v->tinta[k] + ((k & 1) == 0 ? l : 0.0);
    }
    bp_guiones_nota *nota = t ? (bp_guiones_nota *)bp_arena_alloc(f->arena, sizeof(*nota)) : NULL;
    if (nota) {
        bp_guiones_crecer(f->arena, t);
        bp_guiones_nota **cubo = bp_guiones_cubo(t, &a);
        a.sig = *cubo;
        a.g = v;
        *nota = a;
        *cubo = nota;
        t->n++;
    }
    return v;
}

/* Pone en gs las n longitudes de f, más de BP_GUIONES_CORTO. Si repiten un patrón corto, son ese: quien llama copia las
 * primeras en dash_arr. */
static void bp_guiones_largos(bp_res_cache *rc, bp_gstate *gs, const bp_guiones_fuente *f, size_t n, const bp_val *origen) {
    gs->dash_len = bp_guiones_vuelta(f, n);
    gs->dash_largo = NULL;
    if (gs->dash_len > 0) return;
    bp_guiones_vistos *c = rc->guiones;
    if (!c) {
        if (!(c = (bp_guiones_vistos *)bp_arena_alloc(f->arena, sizeof(*c)))) return;
        memset(c, 0, sizeof(*c));
        rc->guiones = c;
    }
    const size_t tramos = n * (1 + (n & 1));
    const bp_guiones_largo *g = NULL;
    for (int i = 0; i < BP_GUIONES_VISTOS && origen && !g; i++) {
        if (c->origen[i] == origen) g = c->g[i];
    }
    for (int i = 0; i < BP_GUIONES_VISTOS && !g; i++) {
        if (c->g[i] && bp_guiones_iguales(c->g[i], f, n)) g = c->g[i];
    }
    if (!g) {
        if (tramos > (size_t)(BP_GUIONES_MAX - c->usados)) return;
        const bp_guiones_largo *v = bp_guiones_preparar(f, n);
        if (!v) return;
        c->usados += (int)tramos;
        if (!bp_finito(v->suma[tramos])) return;
        c->g[c->turno] = g = v;
        c->origen[c->turno] = origen;
        c->turno = (c->turno + 1) % BP_GUIONES_VISTOS;
    }
    gs->dash_largo = g;
    gs->dash_len = BP_GUIONES_CORTO + 1;
}

/* /D de un ExtGState: [[guiones] fase], lo mismo que `d` (ISO 32000-1, tabla 58). */
static void bp_gs_guiones(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_gstate *gs, const bp_val *d) {
    if (!d || d->type != BP_VAL_ARRAY || d->u.arr.len < 2) return;
    const bp_val *g = bp_resolve(doc, arena, d->u.arr.items[0]);
    if (!g || g->type != BP_VAL_ARRAY) return;
    gs->dash_largo = NULL;
    if (g->u.arr.len > BP_GUIONES_CORTO) {
        const bp_guiones_fuente f = {doc, arena, NULL, g};
        bp_guiones_largos(rc, gs, &f, (size_t)g->u.arr.len, g);
    } else gs->dash_len = g->u.arr.len;
    for (int k = 0; k < gs->dash_len && !gs->dash_largo; k++) gs->dash_arr[k] = bp_val_num(bp_resolve(doc, arena, g->u.arr.items[k]), 0.0);
    gs->dash_phase = bp_val_num(bp_resolve(doc, arena, d->u.arr.items[1]), 0.0);
}

/* /Font de un ExtGState: [fuente tamaño], lo mismo que Tf con esa fuente. El diccionario hace de /Resources de la fuente
 * (bp_kf_buscar), así que un Tf posterior nunca la confunde con una de las suyas. */
static void bp_gs_fuente(bp_doc *doc, bp_arena *arena, bp_gstate *gs, const bp_val *gsd, const bp_val *resources,
                         int depth) {
    const bp_val *f = bp_dict_get_resolved(doc, arena, gsd, "Font");
    if (!f || f->type != BP_VAL_ARRAY || f->u.arr.len < 2) return;
    gs->font_size = bp_val_num(bp_resolve(doc, arena, f->u.arr.items[1]), gs->font_size);
    gs->font_res_dict = gsd;
    snprintf(gs->font_name, sizeof(gs->font_name), "Font");
    bp_t3_tf(doc, arena, gs, bp_resolve(doc, arena, f->u.arr.items[0]), resources, depth);
}

/* Tras pintar (o n): aplica el recorte que pidió W o W*, si lo hay, y vacía el trayecto. */
static inline __attribute__((always_inline)) void bp_cerrar_trayecto(bp_gstate *gs, bp_path *path, int *pending_clip, const bp_surface *surf,
                               int num_threads) {
    if (*pending_clip != 0) {
        bp_apply_pending_clip(gs, path, *pending_clip, surf->w, surf->h, num_threads);
        *pending_clip = 0;
    }
    bp_path_reset(path);
}

/* El Do del formulario xobj con el estado gs, por su textura o su superficie. t: su caja en surf, si no llega a ella (bp_caja_formulario); si
 * no, NULL. */
static void bp_do_formulario(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *xobj, const bp_val *resources, const bp_gstate *gs,
                             bp_mat base_ctm, bool hoja, const double *t, bp_surface *surf, int num_threads, int depth) {
    if (t && bp_vt_fuera(doc, arena, xobj, resources, gs, hoja, surf, t)) return;
    bp_rs_ante_rectos(gs, false); /* un recorte girado también lleva su cobertura */
    float *propia = NULL;
    const float *lum = NULL;
    if (gs->smask_dict) {
        /* La composición del formulario solo lee la máscara en su caja. */
        int caja[4];
        bp_caja_formulario(doc, arena, xobj, gs->ctm, surf->w, surf->h, caja, NULL);
        lum = bp_mascara_suave(doc, arena, fc, gs->smask_dict, gs->smask_ctm, resources, NULL, surf, caja, num_threads, depth, &propia);
    }
    const bp_her_quien quien = {gs, resources, base_ctm, 0, hoja};
    bp_her_do = &quien;
    bp_render_form_xobject(doc, arena, xobj, resources, gs->ctm, lum, gs->clip_mask, gs->fill_alpha, gs->bm, surf, num_threads, depth);
    free(propia);
}

/* Antes de cada operador: entre dos tiras de una figura solo van los de colocar la imagen. Con cualquier otro, o con un Q que puede
 * deshacer un recorte, no se sabe si lo que pintó la anterior sigue a la vista. */
static inline void bp_tiras_op(bp_tiras *t, uint32_t op) {
    if (op == BP_OP1('q')) t->nivel++;
    else if (!t->hay && t->nivel == 0) return; /* nada que olvidar: lo normal, y son millones de órdenes */
    else if (op == BP_OP1('Q') && t->nivel > 0) t->nivel--;
    else if (op != BP_OP2('c', 'm') && op != BP_OP2('D', 'o') && op != BP_OP2('g', 's') && op != BP_OP2('B', 'I')) bp_tiras_olvidar(t);
}

/* Cold operator handler (kept out-of-line so hot interpreter loop keeps locals in registers).
 * Devuelve el tipo de máscara propia de un Do de imagen para bp_ko_componer. */
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#endif
static bp_mascara_imagen bp_exec_cold_op(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc,
                            const bp_val *resources, bp_mat base_ctm, bp_surface *surf,
                            int num_threads, int depth,
                            bp_gstate *gs_stack, int *gs_top_io,
                            bp_path *path, int *pending_clip_io,
                            const bp_op_val *ops, int n_ops, const bp_tok_buf *tb,
                            uint32_t op_code) {
#ifdef KRIPTA_A70 /* A70 */
    /* The only cold operators that reach the surface without bp_paint_fill/_stroke or the
     * text painting, or that read it (kripta_relleno_trazo.inc): run them on the coordinator after a
     * drain, with the registry cleared. */
    if (a70_tls && (op_code == BP_OP2('s', 'h') || op_code == BP_OP2('D', 'o') ||
                    (bp_rt_op(op_code) && bp_rt_aparte(&gs_stack[*gs_top_io])))) {
        a70_reg *a70r = a70_tls;
        a70_direct_begin(a70r);
        const bp_mascara_imagen mascara = bp_exec_cold_op(doc, arena, rc, fc, resources, base_ctm, surf, num_threads, depth,
                                               gs_stack, gs_top_io, path, pending_clip_io, ops, n_ops, tb, op_code);
        a70_direct_end(a70r);
        return mascara;
    }
#endif /* A70 */
    int gs_top = *gs_top_io;
    bp_gstate *gs = &gs_stack[gs_top];

    switch (op_code) {
    case BP_OP1('c'):
        if (n_ops >= 6) {
            bp_contenido_cubica(path, gs, surf, depth,
                                bp_op_num(ops, n_ops, n_ops - 6, 0.0),
                                bp_op_num(ops, n_ops, n_ops - 5, 0.0),
                                bp_op_num(ops, n_ops, n_ops - 4, 0.0),
                                bp_op_num(ops, n_ops, n_ops - 3, 0.0),
                                bp_op_num(ops, n_ops, n_ops - 2, 0.0),
                                bp_op_num(ops, n_ops, n_ops - 1, 0.0));
        }
        break;
    case BP_OP1('v'):
        if (n_ops >= 4) {
            bp_contenido_cubica(path, gs, surf, depth,
                                path->cur_x, path->cur_y,
                                bp_op_num(ops, n_ops, n_ops - 4, 0.0),
                                bp_op_num(ops, n_ops, n_ops - 3, 0.0),
                                bp_op_num(ops, n_ops, n_ops - 2, 0.0),
                                bp_op_num(ops, n_ops, n_ops - 1, 0.0));
        }
        break;
    case BP_OP1('y'):
        if (n_ops >= 4) {
            double x3 = bp_op_num(ops, n_ops, n_ops - 2, 0.0);
            double y3 = bp_op_num(ops, n_ops, n_ops - 1, 0.0);
            bp_contenido_cubica(path, gs, surf, depth,
                                bp_op_num(ops, n_ops, n_ops - 4, 0.0),
                                bp_op_num(ops, n_ops, n_ops - 3, 0.0),
                                x3, y3, x3, y3);
        }
        break;
    case BP_OP2('f', '*'):
        if (gs->fill_alpha > 1e-7f || gs->fill_cs == BP_CS_PATTERN) {
            bp_jt_rellenar(*pending_clip_io);
            bp_paint_fill(doc, arena, rc, fc, resources, gs, path, true, base_ctm, surf, num_threads, depth);
        }
        bp_cerrar_trayecto(gs, path, pending_clip_io, surf, num_threads);
        break;
    case BP_OP1('s'):
        if (!path->oculta) bp_path_close(path);
        if (gs->stroke_alpha > 1e-7f && !bp_ld_trazo(gs, path, surf, num_threads, depth)) {
            bp_trazo_color(doc, arena, rc, fc, resources, gs, path, &base_ctm, surf, num_threads, depth);
        }
        bp_cerrar_trayecto(gs, path, pending_clip_io, surf, num_threads);
        break;
    case BP_OP1('B'):
        bp_relleno_trazo(doc, arena, rc, fc, resources, gs, path, false, base_ctm, surf, num_threads, depth);
        bp_cerrar_trayecto(gs, path, pending_clip_io, surf, num_threads);
        break;
    case BP_OP2('B', '*'):
        bp_relleno_trazo(doc, arena, rc, fc, resources, gs, path, true, base_ctm, surf, num_threads, depth);
        bp_cerrar_trayecto(gs, path, pending_clip_io, surf, num_threads);
        break;
    case BP_OP1('b'):
        if (!path->oculta) bp_path_close(path);
        bp_relleno_trazo(doc, arena, rc, fc, resources, gs, path, false, base_ctm, surf, num_threads, depth);
        bp_cerrar_trayecto(gs, path, pending_clip_io, surf, num_threads);
        break;
    case BP_OP2('b', '*'):
        if (!path->oculta) bp_path_close(path);
        bp_relleno_trazo(doc, arena, rc, fc, resources, gs, path, true, base_ctm, surf, num_threads, depth);
        bp_cerrar_trayecto(gs, path, pending_clip_io, surf, num_threads);
        break;
    case BP_OP1('n'):
        bp_cerrar_trayecto(gs, path, pending_clip_io, surf, num_threads);
        break;
    case BP_OP1('W'):
        *pending_clip_io = 1;
        break;
    case BP_OP2('W', '*'):
        *pending_clip_io = 2;
        break;
    /* q, Q, cm, w, g, G, rg, RG, Td handled directly in hot switch below */
    case BP_OP2('T', 'D'):
        if (n_ops >= 2) {
            double tx = bp_op_num(ops, n_ops, n_ops - 2, 0.0);
            double ty = bp_op_num(ops, n_ops, n_ops - 1, 0.0);
            gs->leading = -ty;
            bp_mat t = {1.0, 0.0, 0.0, 1.0, tx, ty};
            gs->tlm = bp_mat_mul(t, gs->tlm);
            gs->tm = gs->tlm;
        }
        break;
    case BP_OP2('T', '*'): {
        bp_mat t = {1.0, 0.0, 0.0, 1.0, 0.0, -gs->leading};
        gs->tlm = bp_mat_mul(t, gs->tlm);
        gs->tm = gs->tlm;
        break;
    }
    case BP_OP2('T', 'c'):
        gs->char_space = bp_op_num(ops, n_ops, n_ops - 1, 0.0);
        break;
    case BP_OP2('T', 'w'):
        gs->word_space = bp_op_num(ops, n_ops, n_ops - 1, 0.0);
        break;
    case BP_OP2('T', 'z'):
        gs->h_scale = bp_op_num(ops, n_ops, n_ops - 1, 100.0);
        break;
    case BP_OP2('T', 'L'):
        gs->leading = bp_op_num(ops, n_ops, n_ops - 1, 0.0);
        break;
    case BP_OP2('T', 'r'):
        gs->render_mode = (int)bp_clampd(bp_op_num(ops, n_ops, n_ops - 1, 0.0), -1.0, 8.0);
        break;
    case BP_OP2('T', 's'):
        gs->text_rise = bp_op_num(ops, n_ops, n_ops - 1, 0.0);
        break;
    case BP_OP1('\''): {
        bp_mat t = {1.0, 0.0, 0.0, 1.0, 0.0, -gs->leading};
        gs->tlm = bp_mat_mul(t, gs->tlm);
        gs->tm = gs->tlm;
        if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_STR) {
            const bp_relleno_ctx rel = {arena, rc, fc, resources, base_ctm, num_threads};
            bp_draw_text_bytes(doc, gs, &rel,
                               tb->str_buf + ops[n_ops - 1].u.str.off,
                               ops[n_ops - 1].u.str.len, surf, depth);
        }
        break;
    }
    case BP_OP1('"'):
        if (n_ops >= 3) {
            gs->word_space = bp_op_num(ops, n_ops, n_ops - 3, 0.0);
            gs->char_space = bp_op_num(ops, n_ops, n_ops - 2, 0.0);
            bp_mat t = {1.0, 0.0, 0.0, 1.0, 0.0, -gs->leading};
            gs->tlm = bp_mat_mul(t, gs->tlm);
            gs->tm = gs->tlm;
            if (ops[n_ops - 1].kind == TOK_STR) {
                const bp_relleno_ctx rel = {arena, rc, fc, resources, base_ctm, num_threads};
                bp_draw_text_bytes(doc, gs, &rel,
                                   tb->str_buf + ops[n_ops - 1].u.str.off,
                                   ops[n_ops - 1].u.str.len, surf, depth);
            }
        }
        break;
    /* q, Q, cm, w handled in hot switch */
    case BP_OP1('J'):
        gs->line_cap = (int)bp_clampd(bp_op_num(ops, n_ops, n_ops - 1, 0.0), -1.0, 3.0);
        break;
    case BP_OP1('j'):
        gs->line_join = (int)bp_clampd(bp_op_num(ops, n_ops, n_ops - 1, 0.0), -1.0, 3.0);
        break;
    case BP_OP1('M'):
        gs->miter_limit = bp_op_num(ops, n_ops, n_ops - 1, 10.0);
        break;
    case BP_OP1('d'):
        if (n_ops >= 2 && ops[n_ops - 2].kind == TOK_ARRAY) {
            size_t st = ops[n_ops - 2].u.arr.start;
            size_t cnt = ops[n_ops - 2].u.arr.count;
            gs->dash_largo = NULL;
            if (cnt > BP_GUIONES_CORTO) {
                const bp_guiones_fuente f = {doc, arena, tb->arr_buf + st, NULL};
                bp_guiones_largos(rc, gs, &f, cnt, NULL);
            } else gs->dash_len = (int)cnt;
            for (size_t k = 0; k < cnt && k < BP_GUIONES_CORTO; k++) {
                gs->dash_arr[k] = (tb->arr_buf[st + k].kind == TOK_NUM) ? tb->arr_buf[st + k].u.num : 0.0;
            }
            gs->dash_phase = bp_op_num(ops, n_ops, n_ops - 1, 0.0);
        }
        break;
    case BP_OP2('g', 's'):
        if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) {
            bp_val *gsd = bp_res_lookup(rc, doc, arena, resources, "ExtGState", bp_op_name(tb, &ops[n_ops - 1]));
            if (gsd && gsd->type == BP_VAL_DICT) {
                bp_val *v;
                bp_ko_opacidad_poner(gs);
                if ((v = bp_dict_get_resolved(doc, arena, gsd, "ca")) != NULL) {
                    gs->fill_alpha = (float)bp_clampd(bp_val_num(v, gs->fill_alpha), 0.0, 1.0);
                }
                if ((v = bp_dict_get_resolved(doc, arena, gsd, "CA")) != NULL) {
                    gs->stroke_alpha = (float)bp_clampd(bp_val_num(v, gs->stroke_alpha), 0.0, 1.0);
                }
                if ((v = bp_dict_get_resolved(doc, arena, gsd, "BM")) != NULL) {
                    if (v->type == BP_VAL_ARRAY) {
                        for (int k = 0; k < v->u.arr.len; k++) {
                            bp_val *item = bp_resolve(doc, arena, v->u.arr.items[k]);
                            bp_blend_mode cand = bp_parse_blend_mode(item);
                            if (cand != BP_BM_NORMAL || bp_val_is_name(item, "Normal") || bp_val_is_name(item, "Compatible")) {
                                gs->bm = cand;
                                break;
                            }
                        }
                    } else {
                        gs->bm = bp_parse_blend_mode(v);
                    }
                }
                if ((v = bp_dict_get_resolved(doc, arena, gsd, "AIS")) != NULL && v->type == BP_VAL_BOOL)
                    gs->alfa_forma = v->u.b;
                if ((v = bp_dict_get_resolved(doc, arena, gsd, "TK")) != NULL && v->type == BP_VAL_BOOL)
                    gs->tk_no = !v->u.b;
                if ((v = bp_dict_get_resolved(doc, arena, gsd, "SMask")) != NULL) {
                    if (bp_val_is_name(v, "None")) {
                        gs->smask_dict = NULL;
                    } else if (v->type == BP_VAL_DICT) {
                        gs->smask_dict = bp_gs_mascara(arena, fc, bp_dict_get(bp_res_tipo(rc, doc, arena, resources, "ExtGState"),
                                                                              bp_op_name(tb, &ops[n_ops - 1])), gsd, v);
                        gs->smask_ctm = gs->ctm;
                    }
                }
                if (bp_ko_solo_forma()) bp_ko_opacidad_quitar(gs);
                if ((v = bp_dict_get_resolved(doc, arena, gsd, "LW")) != NULL) {
                    gs->line_width = bp_val_num(v, gs->line_width);
                }
                if ((v = bp_dict_get_resolved(doc, arena, gsd, "LC")) != NULL) {
                    gs->line_cap = (int)bp_val_int(v, gs->line_cap);
                }
                if ((v = bp_dict_get_resolved(doc, arena, gsd, "LJ")) != NULL) {
                    gs->line_join = (int)bp_val_int(v, gs->line_join);
                }
                if ((v = bp_dict_get_resolved(doc, arena, gsd, "ML")) != NULL) {
                    gs->miter_limit = bp_val_num(v, gs->miter_limit);
                }
                bp_gs_guiones(doc, arena, rc, gs, bp_dict_get_resolved(doc, arena, gsd, "D"));
                bp_gs_fuente(doc, arena, gs, gsd, resources, depth);
            }
        }
        break;
    /* g, G, rg, RG handled in hot switch */
    case BP_OP1('k'):
        if (n_ops >= 4) {
            gs->fill_cs = BP_CS_CMYK;
            gs->fill_cs_obj = NULL;
            bp_cmyk_to_rgb(
                (float)bp_op_num(ops, n_ops, n_ops - 4, 0.0),
                (float)bp_op_num(ops, n_ops, n_ops - 3, 0.0),
                (float)bp_op_num(ops, n_ops, n_ops - 2, 0.0),
                (float)bp_op_num(ops, n_ops, n_ops - 1, 0.0),
                gs->fill_rgb);
        }
        break;
    case BP_OP1('K'):
        if (n_ops >= 4) {
            gs->stroke_cs = BP_CS_CMYK;
            gs->stroke_cs_obj = NULL;
            bp_cmyk_to_rgb(
                (float)bp_op_num(ops, n_ops, n_ops - 4, 0.0),
                (float)bp_op_num(ops, n_ops, n_ops - 3, 0.0),
                (float)bp_op_num(ops, n_ops, n_ops - 2, 0.0),
                (float)bp_op_num(ops, n_ops, n_ops - 1, 0.0),
                gs->stroke_rgb);
        }
        break;
    case BP_OP2('c', 's'):
    case BP_OP2('C', 'S'):
        if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) {
            bp_cs_operador(doc, arena, rc, fc, resources, bp_op_name(tb, &ops[n_ops - 1]), op_code == BP_OP2('C', 'S'), gs);
        }
        break;
    case BP_OP2('s', 'c'):
    case BP_OP3('s', 'c', 'n'):
        if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) {
            snprintf(gs->fill_pat_name, sizeof(gs->fill_pat_name), "%s", bp_op_name(tb, &ops[n_ops - 1]));
            gs->pat_res = NULL;
            double comps[BP_MAX_OPS];
            for (int k = 0; k < n_ops - 1; k++) comps[k] = bp_op_num(ops, n_ops, k, 0.0);
            bp_eval_color_incoloro(doc, arena, fc, gs->fill_cs, gs->fill_cs_obj, comps, n_ops - 1, gs->fill_rgb);
        } else {
            double comps[BP_CS_TINTAS];
            int nc = 0;
            for (int k = 0; k < n_ops && nc < BP_CS_TINTAS; k++) {
                if (ops[k].kind == TOK_NUM) comps[nc++] = ops[k].u.num;
            }
            bp_eval_color(doc, arena, fc, gs->fill_cs, gs->fill_cs_obj, comps, nc, gs->fill_rgb);
        }
        break;
    case BP_OP2('S', 'C'):
    case BP_OP3('S', 'C', 'N'):
        if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) {
            snprintf(gs->stroke_pat_name, sizeof(gs->stroke_pat_name), "%s", bp_op_name(tb, &ops[n_ops - 1]));
            gs->trz_res = NULL;
            double comps[BP_MAX_OPS];
            for (int k = 0; k < n_ops - 1; k++) comps[k] = bp_op_num(ops, n_ops, k, 0.0);
            bp_eval_color_incoloro(doc, arena, fc, gs->stroke_cs, gs->stroke_cs_obj, comps, n_ops - 1, gs->stroke_rgb);
        } else {
            double comps[BP_CS_TINTAS];
            int nc = 0;
            for (int k = 0; k < n_ops && nc < BP_CS_TINTAS; k++) {
                if (ops[k].kind == TOK_NUM) comps[nc++] = ops[k].u.num;
            }
            bp_eval_color(doc, arena, fc, gs->stroke_cs, gs->stroke_cs_obj, comps, nc, gs->stroke_rgb);
        }
        break;
    case BP_OP3('B', 'M', 'C'):
    case BP_OP3('B', 'D', 'C'):
    case BP_OP3('E', 'M', 'C'):
        if (bp_oc_activo(doc))
            bp_oc_marca(doc, arena, resources, surf, gs_stack, gs_top_io, ops, n_ops, tb, op_code);
        break;
    case BP_OP2('d', '0'):
    case BP_OP2('d', '1'):
        /* Anchura del glifo de un CharProc de Type3 (se usa si /Widths no la da). */
        if (bp_t3_ancho && n_ops >= (op_code == BP_OP2('d', '0') ? 2 : 6)) {
            double wx = bp_op_num(ops, n_ops, op_code == BP_OP2('d', '0') ? n_ops - 2 : n_ops - 6, 0.0);
            if (bp_finito(wx)) *bp_t3_ancho = wx;
            bp_t3_sin_color = op_code == BP_OP2('d', '1');
            bp_t3_ancho = NULL;
        }
        break;
    case BP_OP2('s', 'h'):
        if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) {
            bp_val sh_cs;
            const bp_val *sh_val = bp_objeto_con_defecto(
                doc, arena, fc, resources, bp_res_lookup(rc, doc, arena, resources, "Shading", bp_op_name(tb, &ops[n_ops - 1])), &sh_cs);
            bp_ld_mano mano;
            const int toda[4] = {0, 0, surf->w, surf->h};
            if (surf->muestras > 1.0f) bp_ld_sin_aplazar(gs, surf, depth); /* desde él, el recorte lleva su borde (bp_rs_ante_sombreado) */
            const bool a_mano = bp_ld_mano_empezar(&mano, gs, surf, depth, toda);
            if (!a_mano) bp_ld_leer(surf, depth);
            bp_rs_ante_sombreado(gs);
            bp_render_shading(doc, arena, fc, sh_val, resources, gs->ctm, gs->smask_ctm,
                              gs->smask_dict, gs->clip_mask, gs->clip_caja_de == gs->clip_mask ? gs->clip_caja : NULL,
                              gs->fill_alpha, gs->bm, surf, num_threads, depth);
            if (a_mano) bp_ld_mano_acabar(&mano);
        }
        break;
    case BP_OP2('D', 'o'):
        if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) {
            bp_val *xobj = bp_res_lookup(rc, doc, arena, resources, "XObject", bp_op_name(tb, &ops[n_ops - 1]));
            if (xobj && xobj->type == BP_VAL_STREAM && doc->oc_hay &&
                !bp_oc_visible(doc, arena, bp_dict_get(xobj->u.stream.dict, "OC"))) {
                break; /* XObject en una capa apagada */
            }
            if (xobj && xobj->type == BP_VAL_STREAM) {
                bp_val *sub = bp_dict_get_resolved(doc, arena, xobj->u.stream.dict, "Subtype");
                const bool forma = bp_val_is_name(sub, "Form"), imagen = !forma && bp_val_is_name(sub, "Image");
                bp_mascara_imagen guardada = BP_IM_SIN_MASCARA;
                if (forma) bp_mom_ver(doc, xobj, resources, gs, surf, num_threads, depth);
                if (!imagen) {
                    bp_tiras_olvidar(&fc->tiras);
                    bp_ld_soltar_grande(doc, arena, xobj, gs, surf, depth);
                }
                if (surf->muestras > 1.0f && forma) bp_ld_sin_aplazar(gs, surf, depth); /* puede llevar un sombreado */
                if (imagen && !bp_ko_solo_forma() &&
                    bp_ld_imagen(doc, arena, fc, resources, gs, xobj, surf, num_threads, depth, base_ctm, rc, &guardada)) return guardada;
                const bool hoja = forma && bp_form_hoja_directa(doc, arena, xobj, gs, surf);
                bp_ld_mano mano;
                int zona[4] = {0, 0, 0, 0};
                double t[4];
                const bool llega = !forma || bp_caja_formulario(doc, arena, xobj, gs->ctm, surf->w, surf->h, zona, t);
                const double *const lejos = llega ? NULL : t;
                if (!llega) bp_form_entrar(depth, xobj->u.stream.obj_num); /* bp_form_en_sitio, que solo hace eso */
                /* un formulario no se guarda con un recorte aplazado */
                if (gs->aplazado && forma && bp_ld_mano_empezar(&mano, gs, surf, depth, zona)) {
                    if (hoja || lejos || !bp_form_en_sitio(doc, arena, xobj, resources, gs, base_ctm, surf, num_threads, depth))
                        bp_do_formulario(doc, arena, fc, xobj, resources, gs, base_ctm, hoja, lejos, surf, num_threads, depth);
                    bp_ld_mano_acabar(&mano);
                    break;
                }
                bp_ld_sin_aplazar(gs, surf, depth);
                if (!hoja && forma && llega &&
                    bp_form_en_sitio(doc, arena, xobj, resources, gs, base_ctm, surf, num_threads, depth)) {
                    break;
                }
#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
                /* LD1: con el lienzo pendiente, un formulario va a la lista de dibujo si se puede (o K0 no
                 * pinta nada); si no, y con una imagen, antes se vacía el lienzo. */
                if (forma) bp_ld_reabrir_formulario(gs, surf, depth, zona);
                bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
                if (ld) {
                    if (forma &&
                        ((lejos && bp_vt_fuera(doc, arena, xobj, resources, gs, hoja, surf, t)) ||
                         bp_ld_meter_formulario(ld, doc, arena, fc, xobj, resources, base_ctm, gs, hoja, num_threads, depth))) {
                        break;
                    }
                    if (forma && bp_ld_mano_empezar(&mano, gs, surf, depth, zona)) {
                        bp_do_formulario(doc, arena, fc, xobj, resources, gs, base_ctm, hoja, lejos, surf, num_threads, depth);
                        bp_ld_mano_acabar(&mano);
                        break;
                    }
                    bp_bg1_vaciar(ld, false);
                }
                if (imagen && bp_fj_sin_pixeles(surf, false)) break;
#endif
                if (imagen) {
                    return bp_pintar_imagen(doc, arena, fc, resources, gs, xobj, surf, num_threads, depth, base_ctm, rc);
                } else if (forma) {
                    bp_do_formulario(doc, arena, fc, xobj, resources, gs, base_ctm, hoja, lejos, surf, num_threads, depth);
                }
            }
        }
        break;
    default:
        break;
    }
    return BP_IM_SIN_MASCARA;
}

#if defined(KRIPTA_FIJO_FRANJAS)
#include "contenido/kripta_formulario_franjas.inc"
#endif

/* ==================== Compact Axis-Aligned Rectangle Batch ==================== */

typedef struct bp_dev_rect {
    float x0, y0, x1, y1;
} bp_dev_rect;

typedef struct bp_dev_rect16 {
    uint16_t x0, y0, x1, y1; /* Q12.4 fixed-point with +64.0f bias: [-64, 4031.9375] */
} bp_dev_rect16;

#define BP_RB_BIAS 64.0f
#define BP_RB_SCALE 16.0f
#define BP_RB_INV_SCALE (1.0f / 16.0f)

typedef struct bp_rect_batch {
    bp_dev_rect *rects;
    bp_dev_rect16 *rects16;
    bool use_f32;
    int surf_h;
    int len;
    int cap;
    /* Rectángulos de anchura y altura 0 (bp_rect_batch_push), en su orden: índice en el lote y punto exacto. */
    struct bp_rect_deg {
        int i;
        double x, y;
    } *deg;
    int degenerados, deg_cap;
    bp_mat ctm;
    int8_t *recorridos; /* de cada caja, en el espacio de usuario: bp_recorrido */
    int rec_cap;
    double exacta[4];  /* la primera caja, sin redondear, en el espacio de usuario: x y w h */
    double fin_x, fin_y; /* el punto actual que deja la última: el primero de los suyos, sin redondear */
    bool mixto;        /* hay cajas de los dos sentidos: con la regla no nula, su unión no es el relleno */
    bool ventana;      /* se pinta una ventana: van en f32, con el redondeo que tendrían en la página entera, vt (bp_vt_entera) */
    bool vt_exactas;   /* en ella ya irían sin redondear */
    uint64_t vt_huella; /* en ella, la de todas las del trayecto que guardaría la página entera, se vean o no (bp_caja_huella) */
    int vt_sentido;    /* en ella, el de la primera del trayecto que guardaría la página entera, se vea o no; 0 si no ha habido ninguna */
    int tirada;        /* la última no cabe en el lote de la ventana: bp_caja_en_pagina, hasta que la cuenta bp_caja_al_lote */
    int vt[4];
} bp_rect_batch;

static inline void bp_rect_batch_iniciar(bp_rect_batch *rb, const bp_surface *surf) {
    rb->surf_h = surf->h;
    rb->ventana = rb->use_f32 = bp_vt_entera(surf, rb->vt);
}

/* Añade a la huella f la caja p, en píxeles de la página entera, con su recorrido. Va en dieciseisavos, se guarde redondeada o no: un
 * recorte que se repite es el mismo aunque entre los dos una caja que se sale mucho haya quitado el redondeo (bp_rect_batch_promote_f32). */
static inline uint64_t bp_caja_huella(uint64_t f, const float p[4], int recorrido) {
    float q[4];
    for (int i = 0; i < 4; i++) q[i] = floorf((p[i] + BP_RB_BIAS) * BP_RB_SCALE + 0.5f);
    return bp_huella(f ^ (uint64_t)(recorrido + 8), q, sizeof(q));
}

/* En una ventana, va a contarse una caja que la página entera guardaría, en ese sentido: si el lote es mixto allí, aquí también, aunque
 * las de uno de los dos no se vean. */
static inline void bp_caja_sentido(bp_rect_batch *rb, int recorrido) {
    const int s = recorrido < 0 ? -1 : 1;
    if (rb->vt_sentido == 0) rb->vt_sentido = s;
    rb->mixto = rb->mixto || s != rb->vt_sentido;
}
/* Antes de contar una: si es la primera del trayecto, lo de antes no cuenta. */
static inline void bp_caja_primera(bp_rect_batch *rb, const bp_path *path) {
    if (!rb->ventana || rb->len + path->cajas_fuera > 0) return;
    rb->vt_huella = 0;
    rb->vt_sentido = 0;
    rb->mixto = false;
}

/* La caja d, en píxeles de la ventana, tal como se guarda con la página entera, en c: una que se sale mucho va sin redondear, y desde
 * ella todas (bp_rect_batch_push). El recorte de una columna de píxeles depende de ese redondeo, y también del que da pasarla a float
 * desde la esquina de la página. */
static void bp_rect_batch_ventana(bp_rect_batch *rb, const double d[4], int recorrido, float c[4]) {
    const float dx = (float)rb->vt[0], dy = (float)rb->vt[1];
    const float p[4] = {(float)(d[0] - rb->vt[0]), (float)(d[1] - rb->vt[1]), (float)(d[2] - rb->vt[0]), (float)(d[3] - rb->vt[1])};
    for (int i = 0; i < 4; i++) c[i] = (float)((double)p[i] + rb->vt[i & 1]);
    if (p[3] < -64.0f || p[1] > (float)rb->vt[3] + 64.0f) return;
    bp_caja_sentido(rb, recorrido);
    rb->vt_huella = bp_caja_huella(rb->vt_huella, p, recorrido);
    if (p[0] < -63.0f || p[1] < -63.0f || p[2] > 4030.0f || p[3] > 4030.0f) rb->vt_exactas = true;
    if (rb->vt_exactas) return;
    /* con BP_RB_BIAS, como bp_rect_batch_push: sin él, en un casi empate el float se va al otro dieciseisavo */
    for (int i = 0; i < 4; i++) c[i] = floorf((p[i] + BP_RB_BIAS) * BP_RB_SCALE + 0.5f) * BP_RB_INV_SCALE - BP_RB_BIAS + ((i & 1) ? dy : dx);
}

/* Los rectángulos del lote si ninguno es degenerado; 0 si hay alguno, porque entonces el trazo va a K0. */
static inline int bp_rect_batch_sin_puntos(const bp_rect_batch *rb) {
    return rb->degenerados > 0 ? 0 : rb->len;
}

static void bp_rect_batch_promote_f32(bp_rect_batch *rb) {
    if (rb->use_f32) return;
    int cap = rb->cap > 0 ? rb->cap : 64;
    bp_dev_rect *nr = (bp_dev_rect *)malloc((size_t)cap * sizeof(bp_dev_rect));
    if (!nr) return;
    for (int i = 0; i < rb->len; i++) {
        bp_dev_rect16 q = rb->rects16[i];
        nr[i] = (bp_dev_rect){
            (float)q.x0 * BP_RB_INV_SCALE - BP_RB_BIAS,
            (float)q.y0 * BP_RB_INV_SCALE - BP_RB_BIAS,
            (float)q.x1 * BP_RB_INV_SCALE - BP_RB_BIAS,
            (float)q.y1 * BP_RB_INV_SCALE - BP_RB_BIAS
        };
    }
    free(rb->rects16);
    rb->rects16 = NULL;
    rb->rects = nr;
    rb->cap = cap;
    rb->use_f32 = true;
}

/* ¿Los cuatro vértices de un rectángulo detectado en `m l l l h` son el mismo punto? */
static inline bool bp_cuatro_iguales(const double *x, const double *y) {
    return x[1] == x[0] && x[2] == x[0] && x[3] == x[0] && y[1] == y[0] && y[2] == y[0] && y[3] == y[0];
}

/* ¿Son los cuatro vértices de un subtrayecto cerrado un rectángulo de lados paralelos a los ejes? */
static inline bool bp_cuatro_de_ejes(const double *x, const double *y) {
    if (fabs(y[0] - y[1]) < 1e-9 && fabs(x[1] - x[2]) < 1e-9 && fabs(y[2] - y[3]) < 1e-9 && fabs(x[3] - x[0]) < 1e-9) {
        return true;
    }
    return fabs(x[0] - x[1]) < 1e-9 && fabs(y[1] - y[2]) < 1e-9 && fabs(x[2] - x[3]) < 1e-9 && fabs(y[3] - y[0]) < 1e-9;
}

/* Una caja más baja que lo que hay entre dos de las cuatro alturas por píxel que mira K0: puede caer entre ellas y no pintar nada. */
#define BP_CAJA_BAJA 0.25f
static inline bool bp_caja_es_baja(float y0, float y1) { return y1 > y0 && y1 - y0 < BP_CAJA_BAJA; }

/* En una ventana, la caja de altura [y0, y1] que no se queda en su lote: ¿la guardaría el de la página entera? 0: no; 1: sí; 2: sí, y es
 * baja. Con las cajas que bp_caja_sin_ver deja pasar: a lo ancho, las guarda todas. */
static inline int bp_caja_en_pagina(const bp_rect_batch *rb, float y0, float y1) {
    const float dy = (float)rb->vt[1];
    if (!rb->ventana || y1 - dy < -64.0f || y0 - dy > (float)rb->vt[3] + 64.0f) return 0;
    return bp_caja_es_baja(y0, y1) ? 2 : 1;
}
static inline void bp_caja_contar(bp_path *path, int donde) {
    if (donde) path->cajas_fuera++;
    if (donde == 2) path->caja_baja = true;
}

/* punto: si no es NULL, el subcamino que sustituye tiene sus cuatro puntos en esas coordenadas del espacio de usuario
 * (bp_sub_degenerado). Pinta como relleno o recorte (área nula), pero no como trazo: con alguno en el lote, el trazo
 * va a K0, con las coordenadas exactas y no las redondeadas de la caja. */
static void bp_rect_batch_push(bp_rect_batch *rb, double dx0, double dy0, double dx1, double dy1, int recorrido,
                               const double *punto) {
    float x0 = (float)dx0, y0 = (float)dy0, x1 = (float)dx1, y1 = (float)dy1;
    if (isnan(x0) || isnan(y0) || isnan(x1) || isnan(y1)) return; /* no cubre nada (bp_rect_batch_add_box_cov) */
    if (rb->len == rb->rec_cap) {
        int ncap = rb->rec_cap ? rb->rec_cap * 2 : 64;
        int8_t *ns = (int8_t *)realloc(rb->recorridos, (size_t)ncap);
        if (!ns) return;
        rb->recorridos = ns;
        rb->rec_cap = ncap;
    }
    if (rb->ventana) {
        float c[4];
        bp_rect_batch_ventana(rb, (double[4]){dx0, dy0, dx1, dy1}, recorrido, c);
        x0 = c[0];
        y0 = c[1];
        x1 = c[2];
        y1 = c[3];
    }
    if (rb->surf_h > 0 && (y1 < -64.0f || y0 > (float)rb->surf_h + 64.0f)) {
        rb->tirada = bp_caja_en_pagina(rb, y0, y1);
        return;
    }
    if (punto && rb->degenerados == rb->deg_cap) {
        int ncap = rb->deg_cap ? rb->deg_cap * 2 : 64;
        struct bp_rect_deg *nd = (struct bp_rect_deg *)realloc(rb->deg, (size_t)ncap * sizeof(*nd));
        if (!nd) return;
        rb->deg = nd;
        rb->deg_cap = ncap;
    }
    if (!rb->use_f32 &&
        (x0 < -63.0f || y0 < -63.0f || x1 > 4030.0f || y1 > 4030.0f)) {
        bp_rect_batch_promote_f32(rb);
    }
    if (rb->len == rb->cap) {
        int ncap = rb->cap ? (rb->cap >= 262144 ? rb->cap + (rb->cap >> 2) : rb->cap * 2) : 64;
        if (rb->use_f32) {
            bp_dev_rect *nr = (bp_dev_rect *)realloc(rb->rects, (size_t)ncap * sizeof(bp_dev_rect));
            if (!nr) return;
            rb->rects = nr;
        } else {
            bp_dev_rect16 *nr = (bp_dev_rect16 *)realloc(rb->rects16, (size_t)ncap * sizeof(bp_dev_rect16));
            if (!nr) return;
            rb->rects16 = nr;
        }
        rb->cap = ncap;
    }
    if (!rb->ventana) rb->mixto = rb->len > 0 && (rb->mixto || (recorrido < 0) != (rb->recorridos[0] < 0));
    rb->recorridos[rb->len] = (int8_t)recorrido;
    if (rb->use_f32) {
        rb->rects[rb->len++] = (bp_dev_rect){x0, y0, x1, y1};
    } else {
        rb->rects16[rb->len++] = (bp_dev_rect16){
            (uint16_t)((x0 + BP_RB_BIAS) * BP_RB_SCALE + 0.5f),
            (uint16_t)((y0 + BP_RB_BIAS) * BP_RB_SCALE + 0.5f),
            (uint16_t)((x1 + BP_RB_BIAS) * BP_RB_SCALE + 0.5f),
            (uint16_t)((y1 + BP_RB_BIAS) * BP_RB_SCALE + 0.5f)
        };
    }
    if (punto) rb->deg[rb->degenerados++] = (struct bp_rect_deg){rb->len - 1, punto[0], punto[1]};
}

static inline void bp_rect_batch_get(const bp_rect_batch *rb, int i,
                                     float *x0, float *y0, float *x1, float *y1) {
    if (rb->use_f32) {
        const bp_dev_rect *r = &rb->rects[i];
        *x0 = r->x0; *y0 = r->y0; *x1 = r->x1; *y1 = r->y1;
    } else {
        bp_dev_rect16 q = rb->rects16[i];
        *x0 = (float)q.x0 * BP_RB_INV_SCALE - BP_RB_BIAS;
        *y0 = (float)q.y0 * BP_RB_INV_SCALE - BP_RB_BIAS;
        *x1 = (float)q.x1 * BP_RB_INV_SCALE - BP_RB_BIAS;
        *y1 = (float)q.y1 * BP_RB_INV_SCALE - BP_RB_BIAS;
    }
}

/* Cómo se recorre una caja de ejes en el espacio de usuario: el signo es el sentido, positivo el antihorario; el valor
 * absoluto, 1 más la esquina en la que empieza (bit 0: en la x mayor; bit 1: en la y mayor). La esquina solo cuenta con
 * guiones (gs), que arrancan en ella; si no, es la de x menor desde la que se sale en horizontal. */
static inline int bp_recorrido(const bp_gstate *gs, bool horario, bool x_mayor, bool y_mayor) {
    if (gs->dash_len <= 0) return horario ? -3 : 1;
    const int e = 1 + (x_mayor ? 1 : 0) + (y_mayor ? 2 : 0);
    return horario ? -e : e;
}

/* El de `x y w h re` (ISO 32000-1, 8.5.2.1): de (x, y) a (x + w, y). */
static inline int bp_recorrido_re(const bp_gstate *gs, double w, double h) {
    return bp_recorrido(gs, w * h < 0.0, w < 0.0, h < 0.0);
}

/* El doble del área con signo de cuatro vértices: positiva en sentido antihorario. */
static inline double bp_area_cuadrilatero(const double *x, const double *y) {
    double a = 0.0;
    for (int i = 0; i < 4; i++) a += x[i] * y[(i + 1) & 3] - x[(i + 1) & 3] * y[i];
    return a;
}

/* El de cuatro vértices. */
static inline int bp_recorrido_cuadrilatero(const bp_gstate *gs, const double *x, const double *y) {
    return bp_recorrido(gs, bp_area_cuadrilatero(x, y) < 0.0, x[0] > x[2], y[0] > y[2]);
}

/* La caja [x0, x1] x [y0, y1] (x0 <= x1, y0 <= y1) como subtrayecto cerrado, con ese recorrido. */
static void bp_path_caja(bp_path *path, double x0, double y0, double x1, double y1, int recorrido) {
    const int antes = path->pt_len, e = abs(recorrido) - 1;
    if (recorrido < 0) bp_path_rect(path, x0, y1, x1 - x0, y0 - y1);
    else bp_path_rect(path, x0, y0, x1 - x0, y1 - y0);
    if (recorrido == 1 || recorrido == -3 || path->pt_len == antes) return;
    const double x[4] = {x0, x1, x1, x0}, y[4] = {y0, y0, y1, y1};
    bp_pt *p = path->pts + antes;
    int k = e ^ (e >> 1); /* las esquinas, en sentido antihorario desde (x0, y0) */
    for (int i = 0; i < 4; i++, k = (k + (recorrido < 0 ? 3 : 1)) & 3) p[i] = (bp_pt){x[k], y[k]};
    path->cur_x = p[0].x;
    path->cur_y = p[0].y;
}

/* ¿Puede ir al lote una caja con esta matriz? Lo vacío la admite y la toma. */
static inline bool bp_rect_batch_admite(bp_rect_batch *rb, const bp_mat *ctm) {
    if (rb->len == 0) {
        rb->ctm = *ctm;
        return true;
    }
    return memcmp(&rb->ctm, ctm, sizeof(bp_mat)) == 0;
}

static void bp_rect_batch_flush_to_path(bp_rect_batch *rb, bp_path *path);
/* Se ha acabado un trayecto que no estaba en path, sin bp_path_reset: lo que faltara era suyo, no del siguiente. */
static inline void bp_path_sin_cajas(bp_path *path) {
    path->falta = false;
    path->caja_baja = false;
    path->cajas_fuera = 0;
    if (path->faltan_cajas == 0) return;
    path->faltan_cajas = 0;
    path->cajas_sin_ver = 0;
    path->sin_ver_len = 0;
    path->caja_cierra = false;
    path->con_fuera = false;
}
/* La caja que se acaba de contar en faltan_cajas, con las otras. */
static void bp_caja_guardar(bp_path *path, double x0, double y0, double x1, double y1) {
    if (path->sin_ver_len + 1 != path->faltan_cajas || path->faltan_cajas > BP_SIN_VER) return;
    if (path->sin_ver_len == path->sin_ver_cap) {
        const int cap = path->sin_ver_cap ? 2 * path->sin_ver_cap : 16;
        double (*q)[4] = (double (*)[4])realloc(path->sin_ver, (size_t)cap * sizeof(*q));
        if (!q) {
            bp_pintura_dudosa();
            return;
        }
        path->sin_ver = q;
        path->sin_ver_cap = cap;
    }
    memcpy(path->sin_ver[path->sin_ver_len++], (double[4]){x0, y0, x1, y1}, sizeof(*path->sin_ver));
}
/* ¿Se ve la caja, con su margen, en la superficie entera? */
static inline bool bp_caja_en_entera(double x0, double y0, double x1, double y1, double pad) {
    const double *e = bp_c1_entera;
    return e[0] < e[2] && e[1] < e[3] && x1 >= e[0] - pad && x0 <= e[2] + pad && y1 >= e[1] - pad && y0 <= e[3] + pad;
}
/* La caja [dx0, dx1] x [dy0, dy1], en píxeles, no se ve en surf ni con su margen: no se añade al trazado; detrás, bp_caja_fuera. Si en la
 * superficie entera (bp_c1_entera) sí se añadiría, se apunta: allí tiene un subtrayecto más (bp_c1_admite). u es la caja como la escribe el contenido, con
 * ese recorrido: la matriz se compara aparte, y con margen (bp_rs_misma_matriz). */
static inline bool bp_caja_sin_ver(bp_path *path, const bp_surface *surf, double dx0, double dy0, double dx1, double dy1, double pad,
                                   const double u[4], int recorrido) {
    if (!(dx1 < -pad || dx0 > (double)surf->w + pad || dy1 < -pad || dy0 > (double)surf->h + pad)) return false;
    path->falta = true;
    const double *e = bp_c1_entera;
    if (bp_caja_en_entera(dx0, dy0, dx1, dy1, pad)) {
        const bool menuda = dx1 - dx0 <= 2.0 && dy1 - dy0 <= 2.0;
        path->caja_cierra = !path->faltan_cajas && path->pt_len == 0 &&
                            (menuda ? dx1 > e[0] && dx0 < e[2] && dy1 > e[1] && dy0 < e[3] : bp_c1_en_la_orilla(dx0, dy0, dx1, dy1));
        double *b = path->cajas_borde;
        const double x0 = bp_clampd(dx0, e[0], e[2]), y0 = bp_clampd(dy0, e[1], e[3]), x1 = bp_clampd(dx1, e[0], e[2]), y1 = bp_clampd(dy1, e[1], e[3]);
        const bool una = path->faltan_cajas == 0, lejos = !(fmax(fmax(-dx0, dx1), fmax(-dy0, dy1)) <= BP_RS_LEJOS);
        b[0] = una ? x0 : fmin(b[0], x0);
        b[1] = una ? y0 : fmin(b[1], y0);
        b[2] = una ? x1 : fmax(b[2], x1);
        b[3] = una ? y1 : fmax(b[3], y1);
        /* con guiones puede empezar en vertical (bp_path_caja): entonces recorre sus dos lados altos, y el que cierra no cuenta */
        const int k = abs(recorrido) - 1;
        const double altos = recorrido != 1 && recorrido != -3 && ((k ^ (k >> 1)) & 1) != (recorrido < 0) ? 2.0 : 1.0;
        b[4] = (una ? 0.0 : b[4]) + (lejos ? INFINITY : altos * (y1 - y0));
        path->cajas_largo = (una ? 0.0 : path->cajas_largo) + 2.0 * (dx1 - dx0 + dy1 - dy0);
        path->cajas_alto = (una ? 0.0 : path->cajas_alto) + 2.0 * (y1 - y0);
        path->cajas_lado = (!una && path->cajas_lado) || (dy1 > 0.0 && dy0 < (double)surf->h);
        path->faltan_cajas++;
        bp_caja_guardar(path, dx0, dy0, dx1, dy1);
        path->cajas_sin_ver = bp_huella(path->cajas_sin_ver ^ (uint64_t)path->sub_len ^ (uint64_t)(recorrido + 8) << 32, u, 4 * sizeof(*u));
    }
    return true;
}
/* Una caja que no se ve en la ventana, a más de pad píxeles, y que iría al lote: si con la página entera sí se ve, cuenta para el
 * redondeo de las siguientes, y la de path se queda como allí. */
static inline void bp_caja_fuera(bp_rect_batch *rb, bp_path *path, double x0, double y0, double x1, double y1, double pad, int recorrido) {
    const bool cuenta = bp_caja_en_entera(x0, y0, x1, y1, pad);
    const double px = rb->vt[0], py = rb->vt[1];
    if (!rb->ventana || path->pt_len > 0 || x1 < px - pad || x0 > px + rb->vt[2] + pad || y1 < py - pad || y0 > py + rb->vt[3] + pad) {
        if (cuenta) bp_path_fuera(path, x0, y0, x1, y1);
        return;
    }
    float c[4];
    bp_caja_primera(rb, path);
    bp_rect_batch_ventana(rb, (double[4]){x0, y0, x1, y1}, recorrido, c);
    if (path->sin_ver_len > 0 && path->sin_ver_len == path->faltan_cajas) for (int i = 0; i < 4; i++) path->sin_ver[path->sin_ver_len - 1][i] = c[i];
    if (cuenta) bp_path_fuera(path, c[0], c[1], c[2], c[3]); /* con el redondeo de la página, que es el de las que se ven */
    bp_caja_contar(path, bp_caja_en_pagina(rb, c[1], c[3]));
}
/* Una caja que empieza en (x, y) no se ve (o el lote no la guarda por lo alta o baja que queda): no se añade ni al lote ni a la ruta, pero deja ahí el punto actual. */
static inline void bp_caja_oculta(bp_path *path, const bp_rect_batch *rb, double x, double y) {
    path->oculta_x = x;
    path->oculta_y = y;
    path->oculta_puntos = path->pt_len;
    path->oculta_cajas = rb->len;
    path->oculta = true;
}
/* Tras ofrecer al lote una caja que empieza en (x, y). Aunque no la guarde, es la última: la oculta de antes ya no cuenta. Con otras
 * cajas en el lote, su punto lo lleva fin_x, fin_y. */
static inline void bp_caja_al_lote(bp_path *path, bp_rect_batch *rb, double x, double y) {
    bp_caja_contar(path, rb->tirada);
    rb->tirada = 0;
    path->oculta = false;
    if (rb->len == 0) bp_caja_oculta(path, rb, x, y);
}
/* Antes de op, con path->oculta. Si lo último del trazado es esa caja, `l` y las curvas siguen desde ella; `h`, `s`, `b` y `b*` no
 * cierran nada, porque ella ya lo está. Devuelve si op está hecho. */
static bool bp_oculta_antes_op(bp_path *path, bp_rect_batch *rb, int stag_n, uint32_t op) {
    const bool ultima = stag_n == 0 && path->oculta_puntos == path->pt_len && path->oculta_cajas == rb->len;
    switch (op) {
    case BP_OP1('l'): case BP_OP1('c'): case BP_OP1('v'): case BP_OP1('y'):
        path->oculta = false;
        if (ultima && rb->len > 0) bp_rect_batch_flush_to_path(rb, path);
        if (ultima) bp_path_move(path, path->oculta_x, path->oculta_y);
        return false;
    case BP_OP1('h'): case BP_OP1('s'): case BP_OP1('b'): case BP_OP2('b', '*'):
        path->oculta = ultima; /* bp_exec_cold_op la mira antes de cerrar */
        if (!ultima) return false;
        if (rb->len > 0) bp_rect_batch_flush_to_path(rb, path);
        path->oculta_puntos = path->pt_len;
        path->oculta_cajas = 0;
        return op == BP_OP1('h');
    case BP_OP1('S'): case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'): case BP_OP1('B'): case BP_OP2('B', '*'):
    case BP_OP1('n'):
        path->oculta = false;
    }
    return false;
}

/* Una caja del lote, antes de meterla: la primera, entera, y de todas, el punto (px, py) en el que empieza. */
static inline void bp_rect_batch_exacta(bp_rect_batch *rb, const bp_path *path, double x, double y, double w, double h, double px, double py) {
    rb->fin_x = px;
    rb->fin_y = py;
    if (rb->len > 0) return;
    bp_caja_primera(rb, path);
    rb->exacta[0] = x;
    rb->exacta[1] = y;
    rb->exacta[2] = w;
    rb->exacta[3] = h;
}

/* La última caja de la ruta empieza en (x, y): de ahí sale lo que siga sin `m` (ISO 32000-1, 8.5.2.1). */
static inline void bp_path_sigue_en(bp_path *path, double x, double y) {
    if (!path->has_cur) return;
    path->cur_x = x;
    path->cur_y = y;
}

/* Pasa el lote al trayecto en el espacio de usuario y lo vacía. */
static inline __attribute__((always_inline)) void bp_rect_batch_al_trayecto(bp_rect_batch *rb, bp_path *path,
                                                                            bool con_recorrido) {
    if (rb->len <= 0) return;
    bp_mat inv;
    uint64_t f = path->pt_len > 0 ? bp_path_sello(path) : 0u;
    if (rb->ventana) f = bp_huella(f, &rb->vt_huella, sizeof(rb->vt_huella));
    else for (int i = 0; i < rb->len; i++) {
        float c[4];
        bp_rect_batch_get(rb, i, &c[0], &c[1], &c[2], &c[3]);
        f = bp_caja_huella(f, c, rb->recorridos[i]);
    }
    if (bp_mat_invert(rb->ctm, &inv)) {
        for (int i = 0, k = 0; i < rb->len; i++) {
            if (k < rb->degenerados && rb->deg[k].i == i) {
                bp_path_rect(path, rb->deg[k].x, rb->deg[k].y, 0.0, 0.0);
                k++;
                continue;
            }
            float rx0, ry0, rx1, ry1;
            bp_rect_batch_get(rb, i, &rx0, &ry0, &rx1, &ry1);
            double ux0, uy0, ux1, uy1;
            bp_mat_apply(inv, (double)rx0, (double)ry0, &ux0, &uy0);
            bp_mat_apply(inv, (double)rx1, (double)ry1, &ux1, &uy1);
            if (con_recorrido) {
                bp_path_caja(path, fmin(ux0, ux1), fmin(uy0, uy1), fmax(ux0, ux1), fmax(uy0, uy1), rb->recorridos[i]);
            } else {
                bp_path_rect(path, ux0, uy0, ux1 - ux0, uy1 - uy0);
            }
        }
        bp_path_sigue_en(path, rb->fin_x, rb->fin_y);
        path->sello = f;
        path->sello_pts = path->pt_len;
        path->sello_subs = path->sub_len;
    }
    rb->len = 0;
    rb->degenerados = 0;
}

/* Las cajas del lote son del dispositivo; su recorrido va aparte. Al pasarlas al trayecto, cada una vuelve con el suyo
 * en el espacio de usuario: con el de la caja del dispositivo, en una página con el eje y invertido saldrían al revés
 * y, con la regla del número de vueltas, anularían a los subtrayectos que se les superponen (ISO 32000-1,
 * 8.5.3.3.2). */
static void bp_rect_batch_flush_to_path(bp_rect_batch *rb, bp_path *path) {
    bp_rect_batch_al_trayecto(rb, path, true);
}

/* W y W* solo anotan la regla. Si el trayecto es una sola caja, se puede esperar al operador siguiente sin
 * alterar el orden de los subcaminos. Con n se recupera la caja original para intersectarla con el recorte de C1,
 * sin el redondeo del lote a dieciseisavos de píxel. Si se pinta, se procesa el lote como en cualquier otra pintura. */
static void bp_rect_batch_antes_op(bp_rect_batch *rb, bp_path *path, uint32_t op, const bp_gstate *gs,
                                   int pendiente, int stag_n) {
#if defined(KRIPTA_C1)
    if (rb->len == 1 && !stag_n && !path->pt_len && !path->faltan_cajas && /* en la página entera, también una sola */
        (op == BP_OP1('W') || op == BP_OP2('W', '*') || (op == BP_OP1('n') && pendiente)) &&
        bp_c1_tls && ((gs->clip_owned && bp_c1_abierto(bp_c1_tls->lote, gs, gs->clip_mask)) || bp_ld_lote_suyo(gs))) {
        if (op != BP_OP1('n')) return;
        const double *r = rb->exacta;
        double x = r[0] + r[2], y = r[1] + r[3];
        bp_mat inv;
        if (isfinite(r[0]) && isfinite(r[1]) && isfinite(x) && isfinite(y) && bp_mat_invert(rb->ctm, &inv)) {
            bp_path_caja(path, fmin(x, r[0]), fmin(y, r[1]), fmax(x, r[0]), fmax(y, r[1]), rb->recorridos[0]);
            rb->len = rb->degenerados = 0;
            return;
        }
    }
#else
    (void)op;
    (void)gs;
    (void)pendiente;
    (void)stag_n;
#endif
    bp_rect_batch_flush_to_path(rb, path);
}

/* Antes de trazar. El recorrido solo cuenta con un recorte pendiente (el sentido) o con guiones, que empiezan en la
 * primera esquina y siguen el orden de los vértices (ISO 32000-1, 8.4.3.6); si no, las cajas vuelven desde la esquina de
 * arriba a la izquierda del dispositivo. */
static void bp_rect_batch_flush_trazo(bp_rect_batch *rb, bp_path *path, bool con_recorrido) {
    if (rb->len <= 0) return;
    if (con_recorrido) bp_rect_batch_flush_to_path(rb, path);
    else bp_rect_batch_al_trayecto(rb, path, false);
}

/* Las comparaciones van negadas para que un NaN en cualquier límite descarte la caja: convertirlo a int es
 * indefinido. */
static inline void bp_rect_batch_add_box_cov(uint16_t *cov, int w, int h, float x0, float y0, float x1, float y1) {
    if (!(x1 > 0.0f) || !(x0 < (float)w) || !(y1 > 0.0f) || !(y0 < (float)h)) return;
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
        uint16_t *cell = cov + (size_t)iy0 * (size_t)w + (size_t)ix0;
        if (*cell < 65535u) {
            uint32_t add = bp_caja_celda(x1 - x0, y1 - y0);
            uint32_t sum = (uint32_t)*cell + add;
            *cell = sum > 65535u ? 65535u : (uint16_t)sum;
        }
        return;
    }
    for (int py = iy0; py < iy1; py++) {
        float cy0 = (float)py;
        float cy1 = cy0 + 1.0f;
        float oy = (y1 < cy1 ? y1 : cy1) - (y0 > cy0 ? y0 : cy0);
        if (oy <= 0.0f) continue;
        float wy = bp_caja_fila(oy);
        bp_caja_sumar_fila(cov + (size_t)py * (size_t)w, 0, x0, x1, ix0, ix1, ix0, ix1, wy);
    }
}

static void bp_rect_batch_composite(bp_surface *surf, const uint8_t *clip_mask,
                                    const uint16_t *cov, float r, float g, float b, float alpha) {
    size_t npx = (size_t)surf->w * (size_t)surf->h;
    float *dst = surf->rgba;
    const float inv65535 = 1.0f / 65535.0f;
    const bool opaco = alpha >= 0.99995f; /* con holgura: la cuenta de abajo pasa de 0.9999 con cobertura y recorte llenos */
    for (size_t i = 0; i < npx;) {
        /* De cuatro en cuatro. Los vacíos, y los llenos y opacos, sin cuentas: en una caja son casi todos. */
        const size_t e = npx - i > 4u ? i + 4u : npx;
        if (e == i + 4u) {
            uint64_t v;
            uint32_t m = UINT32_MAX;
            memcpy(&v, cov + i, sizeof(v));
            if (v == 0u) {
                i = e;
                continue;
            }
            if (v == UINT64_MAX && opaco && clip_mask) memcpy(&m, clip_mask + i, sizeof(m));
            if (v == UINT64_MAX && opaco && m == UINT32_MAX) {
                for (; i < e; i++) {
                    dst[i * 4u] = r;
                    dst[i * 4u + 1u] = g;
                    dst[i * 4u + 2u] = b;
                    dst[i * 4u + 3u] = 1.0f;
                }
                continue;
            }
        }
        for (; i < e; i++) {
            uint16_t cv = cov[i];
            if (cv == 0u) continue;
            float c = BP_FIJOF((float)cv * inv65535); /* si no, GCC multiplica antes inv65535 por alpha */
            if (clip_mask) {
                uint8_t cm = clip_mask[i];
                if (cm == 0) continue;
                if (BP_CLANG_A64) c = BP_FIJOF((float)cv * (inv65535 * (1.0f / 255.0f))) * (float)cm; /* clang en arm64 */
                else c *= BP_FIJOF((float)cm * (1.0f / 255.0f)); /* y así 255 es como no llevar máscara */
            }
            float sa = c * alpha;
            if (sa <= 0.0f) continue;
            float *d = dst + i * 4u;
            float da = d[3];
            if (sa >= 0.9999f) {
                d[0] = r; d[1] = g; d[2] = b; d[3] = 1.0f;
            } else {
                float inv = 1.0f - sa;
                float oa = sa + da * inv;
                if (oa > 1e-7f) {
                    float inv_oa = BP_FIJOF(1.0f / oa);
                    d[0] = BP_SP23F(r, sa, d[0], da, inv) * inv_oa;
                    d[1] = BP_SP23F(g, sa, d[1], da, inv) * inv_oa;
                    d[2] = BP_SP23F(b, sa, d[2], da, inv) * inv_oa;
                    d[3] = oa;
                }
            }
        }
    }
}
BP_X86_VERSION(void, bp_rect_batch_composite, (bp_surface *surf, const uint8_t *clip_mask, const uint16_t *cov, float r,
                                               float g, float b, float alpha), (surf, clip_mask, cov, r, g, b, alpha))

/* Píxeles que toca un lote. La cobertura se guarda y se compone solo ahí: hay páginas con un lote por pieza, y lotes de
 * dos motas en esquinas opuestas. */
typedef struct bp_lote_px {
    int x0, y0, w, h; /* la caja, en la superficie; h = 0 si no toca nada */
    int *fila;        /* de cada fila de la caja, la suya en cov, o -1; NULL: están todas */
    int n_filas;
    uint16_t *cov;
} bp_lote_px;

/* Abre la caja de rb, con mas a cada lado. false si no hay memoria. */
static bool bp_lote_px_abrir(bp_lote_px *z, const bp_rect_batch *rb, const bp_surface *surf, float mas) {
    const float w = (float)surf->w, h = (float)surf->h;
    float c[4] = {w, h, 0.0f, 0.0f}, alto = 0.0f;
    for (int i = 0; i < rb->len; i++) {
        float x0, y0, x1, y1;
        bp_rect_batch_get(rb, i, &x0, &y0, &x1, &y1);
        if (x0 - mas < c[0]) c[0] = x0 - mas;
        if (y0 - mas < c[1]) c[1] = y0 - mas;
        if (x1 + mas > c[2]) c[2] = x1 + mas;
        if (y1 + mas > c[3]) c[3] = y1 + mas;
        alto += y1 - y0 + 2.0f * mas + 2.0f;
    }
    memset(z, 0, sizeof(*z));
    if (!(c[2] > 0.0f) || !(c[3] > 0.0f) || !(c[0] < w) || !(c[1] < h)) return true;
    z->x0 = c[0] > 0.0f ? (int)c[0] : 0;
    z->y0 = c[1] > 0.0f ? (int)c[1] : 0;
    z->w = (c[2] < w ? (int)ceilf(c[2]) : surf->w) - z->x0;
    z->h = (c[3] < h ? (int)ceilf(c[3]) : surf->h) - z->y0;
    if (z->w <= 0 || z->h <= 0) {
        z->h = 0;
        return true;
    }
    z->n_filas = z->h;
    if (alto < 0.5f * (float)z->h && (z->fila = (int *)calloc((size_t)z->h, sizeof(int))) != NULL) {
        for (int i = 0; i < rb->len; i++) {
            float x0, y0, x1, y1;
            bp_rect_batch_get(rb, i, &x0, &y0, &x1, &y1);
            y0 -= mas;
            y1 += mas;
            if (!(y1 > 0.0f) || !(y0 < h)) continue;
            const int a = y0 > 0.0f ? (int)y0 : 0, b = y1 < h ? (int)ceilf(y1) : surf->h;
            for (int y = a; y < b; y++) z->fila[y - z->y0] = 1;
        }
        z->n_filas = 0;
        for (int y = 0; y < z->h; y++) z->fila[y] = z->fila[y] ? z->n_filas++ : -1;
    }
    z->cov = (uint16_t *)calloc((size_t)z->w * (size_t)z->n_filas + 1, sizeof(uint16_t));
    if (!z->cov) free(z->fila);
    return z->cov != NULL;
}

/* Lo que se resta son enteros que no pasan de las coordenadas: es exacto, y la cobertura, la de la superficie entera. */
static inline void bp_lote_px_caja(bp_lote_px *z, float x0, float y0, float x1, float y1) {
    const float ox = (float)z->x0, oy = (float)z->y0, h = (float)z->h;
    bp_caja_fijar(&x0, &y0, &x1, &y1);
    y0 -= oy;
    y1 -= oy;
    if (!(y1 > 0.0f) || !(y0 < h)) return;
    if (z->fila) {
        if (y0 < 0.0f) y0 = 0.0f;
        if (y1 > h) y1 = h;
        const int y = (int)y0;
        if (z->fila[y] < 0) return;
        y0 -= (float)(y - z->fila[y]);
        y1 -= (float)(y - z->fila[y]);
    }
    bp_rect_batch_add_box_cov(z->cov, z->w, z->n_filas, x0 - ox, y0, x1 - ox, y1);
}

typedef struct bp_lote_px_tajo {
    const bp_lote_px *z;
    const uint8_t *clip_mask;
    const bp_surface *surf;
    const float *rgb;
    float alpha;
} bp_lote_px_tajo;

#define BP_LOTE_PX_FILAS 64
/* Compone las filas del trozo k. */
static void bp_lote_px_trozo(void *arg, int k) {
    const bp_lote_px_tajo *t = (const bp_lote_px_tajo *)arg;
    const bp_lote_px *z = t->z;
    const bp_surface *surf = t->surf;
    const uint8_t *clip_mask = t->clip_mask;
    const float *rgb = t->rgb, alpha = t->alpha;
    const int fin = (k + 1) * BP_LOTE_PX_FILAS < z->h ? (k + 1) * BP_LOTE_PX_FILAS : z->h;
    const int paso = z->w == surf->w && !z->fila ? fin - k * BP_LOTE_PX_FILAS : 1;
    for (int y = k * BP_LOTE_PX_FILAS; y < fin; y += paso) {
        const int f = z->fila ? z->fila[y] : y;
        if (f < 0) continue;
        const size_t off = (size_t)(z->y0 + y) * (size_t)surf->w + (size_t)z->x0;
        bp_surface filas = *surf;
        filas.w = z->w;
        filas.h = paso;
        filas.rgba = surf->rgba + off * 4u;
        BP_X86_FN(bp_rect_batch_composite)(&filas, clip_mask ? clip_mask + off : NULL, z->cov + (size_t)f * (size_t)z->w,
                                           rgb[0], rgb[1], rgb[2], alpha);
    }
}

static void bp_lote_px_cerrar(bp_lote_px *z, const uint8_t *clip_mask, const bp_surface *surf, const float rgb[3], float alpha, int nt) {
    bp_lote_px_tajo t = {z, clip_mask, surf, rgb, alpha};
    if ((int64_t)z->w * z->n_filas < 1 << 18) nt = 1;
    bp_p_repartir(bp_lote_px_trozo, &t, (z->h + BP_LOTE_PX_FILAS - 1) / BP_LOTE_PX_FILAS, nt);
    free(z->cov);
    free(z->fila);
}

static bool bp_lote_px_rellenar(const bp_rect_batch *rb, const uint8_t *clip_mask, const bp_surface *surf, const float rgb[3],
                                float alpha, int nt) {
    bp_lote_px z;
    if (!bp_lote_px_abrir(&z, rb, surf, 0.0f)) return false;
    for (int i = 0; i < rb->len && z.h > 0; i++) {
        float x0, y0, x1, y1;
        bp_rect_batch_get(rb, i, &x0, &y0, &x1, &y1);
        bp_lote_px_caja(&z, x0, y0, x1, y1);
    }
    bp_lote_px_cerrar(&z, clip_mask, surf, rgb, alpha, nt);
    return true;
}
BP_X86_VERSION(bool, bp_lote_px_rellenar,
               (const bp_rect_batch *rb, const uint8_t *clip_mask, const bp_surface *surf, const float rgb[3], float alpha, int nt),
               (rb, clip_mask, surf, rgb, alpha, nt))

static bool bp_lote_px_trazar(const bp_rect_batch *rb, const uint8_t *clip_mask, const bp_surface *surf, const float rgb[3],
                              float alpha, float half_w, int nt) {
    bp_lote_px z;
    if (!bp_lote_px_abrir(&z, rb, surf, half_w)) return false;
    for (int i = 0; i < rb->len && z.h > 0; i++) {
        float x0, y0, x1, y1;
        bp_rect_batch_get(rb, i, &x0, &y0, &x1, &y1);
        /* Top and bottom horizontal bars (full width + half_w miter corners) */
        bp_lote_px_caja(&z, x0 - half_w, y0 - half_w, x1 + half_w, y0 + half_w);
        bp_lote_px_caja(&z, x0 - half_w, y1 - half_w, x1 + half_w, y1 + half_w);
        /* Left and right vertical bars (between top/bottom bars to avoid corner double-count) */
        if (y1 - y0 > 2.0f * half_w) {
            bp_lote_px_caja(&z, x0 - half_w, y0 + half_w, x0 + half_w, y1 - half_w);
            bp_lote_px_caja(&z, x1 - half_w, y0 + half_w, x1 + half_w, y1 - half_w);
        }
    }
    bp_lote_px_cerrar(&z, clip_mask, surf, rgb, alpha, nt);
    return true;
}
BP_X86_VERSION(bool, bp_lote_px_trazar,
               (const bp_rect_batch *rb, const uint8_t *clip_mask, const bp_surface *surf, const float rgb[3], float alpha, float half_w, int nt),
               (rb, clip_mask, surf, rgb, alpha, half_w, nt))

#if defined(KRIPTA_C1)
/* C1: relleno del lote de rectángulos al lote diferido (mismas condiciones que
 * bp_rect_batch_paint_fill; si no se cumplen, K0 lo pasa a ruta y lo ve bp_paint_fill). */
static bool bp_c1_rects(const bp_rect_batch *rb, const bp_gstate *gs) {
    bp_rs_ante_liso(gs);
    bp_c1_lote *c1 = bp_c1_lote_de(gs);
    if (!c1) return false;
    if (rb->len <= 0 || gs->fill_cs == BP_CS_PATTERN || gs->smask_dict != NULL || gs->bm != BP_BM_NORMAL) {
        return false;
    }
    float *R = bp_c1_rects_reservar(c1, rb->len);
    if (R) {
        for (int i = 0; i < rb->len; i++) {
            bp_rect_batch_get(rb, i, &R[i * 4], &R[i * 4 + 1], &R[i * 4 + 2], &R[i * 4 + 3]);
        }
        bp_c1_vivo_de(c1, gs);
        if (bp_c1_meter_rects(c1, rb->len, gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2], gs->fill_alpha)) {
            return true;
        }
    }
    bp_c1_vaciar(c1);
    return false;
}
#endif
static bool bp_rect_batch_paint_fill(const bp_rect_batch *rb, const bp_gstate *gs, bp_surface *surf) {
#if defined(KRIPTA_C1)
    if (bp_c1_rects(rb, gs)) return true; /* antes que A70, como en bp_paint_fill */
#endif
    bp_rs_ante(gs);
#ifdef KRIPTA_A70 /* A70 */
    if (a70_tls) return a70_try_rects(a70_tls, rb, gs, surf, false);
#endif /* A70 */
    if (rb->len <= 0 || gs->fill_cs == BP_CS_PATTERN || gs->smask_dict != NULL || gs->bm != BP_BM_NORMAL) {
        return false;
    }
    return BP_X86_FN(bp_lote_px_rellenar)(rb, gs->clip_mask, surf, gs->fill_rgb, gs->fill_alpha, 1);
}

/* Mitad del grosor en píxeles y opacidad de un trazo: por debajo de medio píxel, medio píxel con menos opacidad. */
static inline __attribute__((always_inline)) void bp_trazo_grosor(const bp_gstate *gs, float *half_w, float *alpha) {
    double scale = bp_mat_scale(gs->ctm);
    double lw_px = gs->line_width * scale;
    if (lw_px <= 0.0) lw_px = 0.5;
    *alpha = gs->stroke_alpha;
    *half_w = (float)(lw_px * 0.5);
    if (*half_w < 0.25f) {
        *alpha *= (float)(lw_px / 0.5);
        *half_w = 0.25f;
    }
}

static bool bp_rect_batch_paint_stroke(const bp_rect_batch *rb, const bp_gstate *gs, bp_surface *surf) {
    if (gs->stroke_cs == BP_CS_PATTERN) return false;
    if (bp_rect_batch_sin_puntos(rb) <= 0) return false; /* 8.5.3.2: K0 decide qué pinta cada subcamino degenerado */
    bp_rs_ante(gs);
#ifdef KRIPTA_A70 /* A70 */
    if (a70_tls) return a70_try_rects(a70_tls, rb, gs, surf, true);
#endif /* A70 */
    if (gs->dash_len > 0 || gs->smask_dict != NULL || gs->bm != BP_BM_NORMAL ||
        bp_trazo_deformado(gs->ctm, gs->line_width, surf->muestras)) {
        return false;
    }
    float half_w, eff_alpha;
    bp_trazo_grosor(gs, &half_w, &eff_alpha);
    if (eff_alpha <= 1e-6f) return true;

    return BP_X86_FN(bp_lote_px_trazar)(rb, gs->clip_mask, surf, gs->stroke_rgb, eff_alpha, half_w, 1);
}
#ifdef KRIPTA_K42 /* K42 */
/* Row-band flush of the rectangle batch for the serial interpreter. */
#include "dibujo/kripta_rects_franjas.inc"
#endif /* K42 */
#if defined(KRIPTA_V4G)
/* V4G: lote de trazos diferidos. */
#include "dibujo/kripta_trazos_lote.inc"
#else
typedef struct bp_v4_lote { int n; } bp_v4_lote; /* siempre vacío */
static inline bool bp_op_corta(uint32_t op, int rects) { return (void)op, (void)rects, false; }
static inline void bp_v4_lote_vaciar(bp_v4_lote *l, bp_surface *surf, int num_threads) {
    (void)l, (void)surf, (void)num_threads;
}
static inline void bp_v4_lote_liberar(bp_v4_lote *l) { (void)l; }
static inline bool bp_v4_lote_recorte(const bp_v4_lote *l, const bp_gstate *gs, uint32_t op) {
    return (void)l, (void)gs, (void)op, false;
}
static inline bool bp_v4_lote_serie(bp_v4_lote *l, const bp_gstate *gs, const bp_path *path, bp_surface *surf,
                                    int num_threads) {
    return (void)l, (void)gs, (void)path, (void)surf, (void)num_threads, false;
}
#endif

#ifdef KRIPTA_A70 /* A70 */
/* Row-band painting of the pbin replay. */
#include "contenido/kripta_pagina_franjas.inc"
#else /* A70 */
static void bp_gstate_clip_retirar(bp_gstate *gs) {
    bp_gstate_clip_soltar(gs);
}
/* Sin bandas no se guarda ningún contorno. */
static inline bool bp_bandas_en(const bp_surface *surf) { return (void)surf, false; }
static inline size_t bp_bandas_contorno_bytes(const bp_path *ruta) { return (void)ruta, SIZE_MAX; }
static inline void bp_bandas_contorno_guardar(uint8_t *d, const bp_path *ruta, bp_mat ctm, int h, int *y0, int *y1) {
    (void)d, (void)ruta, (void)ctm, (void)h, (void)y0, (void)y1;
}
static inline bool bp_bandas_contorno_pintar(bp_doc *doc, const bp_gstate *gs, const uint8_t *d, double coste, int y0, int y1) {
    return (void)doc, (void)gs, (void)d, (void)coste, (void)y0, (void)y1, false;
}
static inline void bp_bandas_soltar(void *p, size_t bytes) {
    (void)bytes;
    free(p);
}
#endif /* A70 */

#include "dibujo/kripta_recorte_suave_pinta.inc"

#include "dibujo/kripta_tiras.inc"

/* ---- Piezas subpíxel: el trayecto construido, al pintarlo (kripta_puntos_racha.inc) ---- */

static inline bool bp_op_de_color(uint32_t op) {
    switch (op) {
    case BP_OP1('g'): case BP_OP1('G'): case BP_OP2('r', 'g'): case BP_OP2('R', 'G'): case BP_OP1('k'): case BP_OP1('K'):
    case BP_OP2('c', 's'): case BP_OP2('C', 'S'): case BP_OP2('s', 'c'): case BP_OP2('S', 'C'):
    case BP_OP3('s', 'c', 'n'): case BP_OP3('S', 'C', 'N'): return true;
    default: return false;
    }
}

/* g, rg, k y cs (y los de trazo) con espacios por defecto en los recursos; false si es otro operador, que va como
 * siempre: sc y scn ya encuentran en el estado el espacio cambiado. */
__attribute__((noinline))
static bool bp_cs_defecto_op(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc, const bp_val *resources,
                             bp_gstate *gs, const bp_op_val *ops, int n_ops, const bp_tok_buf *tb,
                             uint32_t op) {
    bp_cs_defecto *d = bp_cs_defecto_de(doc, arena, fc, resources);
    const bool trazo = op == BP_OP1('G') || op == BP_OP2('R', 'G') || op == BP_OP1('K') || op == BP_OP2('C', 'S');
    bp_cs_kind *kind = trazo ? &gs->stroke_cs : &gs->fill_cs;
    bp_val **obj = trazo ? &gs->stroke_cs_obj : &gs->fill_cs_obj;
    float *rgb = trazo ? gs->stroke_rgb : gs->fill_rgb;
    if (op == BP_OP2('c', 's') || op == BP_OP2('C', 'S')) {
        if (n_ops < 1 || ops[n_ops - 1].kind != TOK_NAME) return false;
        const char *nombre = bp_op_name(tb, &ops[n_ops - 1]);
        const bp_val por_nombre = {.type = BP_VAL_NAME, .u.str = {nombre, strlen(nombre)}};
        const int i = bp_cs_dispositivo(&por_nombre);
        bp_val *cs = i >= 0 && nombre[0] == 'D' ? d->v[i] :
                     strcmp(nombre, "Pattern") == 0 ? NULL :
                     bp_cs_defecto_operador(doc, arena, d, bp_res_lookup(rc, doc, arena, resources, "ColorSpace", nombre));
        if (!cs) return false;
        *kind = bp_classify_cs(doc, arena, cs, obj);
        bp_color_inicial(doc, arena, fc, *kind, *obj, bp_cs_dispositivo(bp_resolve(doc, arena, cs)) != 2, rgb);
        bp_cs_no_pinta(doc, arena, trazo, gs);
        return true;
    }
    const int i = op == BP_OP1('g') || op == BP_OP1('G') ? 0 : op == BP_OP2('r', 'g') || op == BP_OP2('R', 'G') ? 1 :
                  op == BP_OP1('k') || op == BP_OP1('K') ? 2 : -1;
    const int nc = i == 0 ? 1 : i + 2;
    if (i < 0 || !d->v[i] || n_ops < nc) return false;
    double c[4];
    for (int k = 0; k < nc; k++) c[k] = bp_op_num(ops, n_ops, n_ops - nc + k, 0.0);
    *kind = bp_classify_cs(doc, arena, d->v[i], obj);
    bp_eval_color(doc, arena, fc, *kind, *obj, c, nc, rgb);
    bp_cs_no_pinta(doc, arena, trazo, gs);
    return true;
}

static inline bool bp_op_de_pieza(uint32_t op) {
    return op == BP_OP1('S') || op == BP_OP1('f') || op == BP_OP1('F') || op == BP_OP2('f', '*');
}

/* ¿Están los vértices 1 y 2 (si n > 2) a la distancia del primero que pueden tener en una pieza? Descarta casi todo lo que
 * no lo es, y los puntos, sin mirar más. */
static inline bool bp_pieza_cerca(const bp_mat *m, bool trazo, int n, double x1, double y1, double x2, double y2) {
    if (trazo && x1 == 0.0 && y1 == 0.0) return false;
    if (!(fabs(m->a * x1 + m->c * y1) <= BP_PIEZA_LADO && fabs(m->b * x1 + m->d * y1) <= BP_PIEZA_LADO)) return false;
    return n <= 2 || (fabs(m->a * x2 + m->c * y2) <= BP_PIEZA_LADO && fabs(m->b * x2 + m->d * y2) <= BP_PIEZA_LADO);
}

/* ¿Es todo lo construido un solo subcamino que puede ser una pieza? 1, está en stag; 2, es la caja del lote; 3, está en
 * path; 0, no lo es. */
static inline int bp_pieza_construida(const bp_mat *m, bool trazo, int stag_n, bool stag_closed, const double *stag_x,
                                      const double *stag_y, const bp_rect_batch *rb, const bp_path *path) {
    if (path->faltan_cajas > 0) return 0; /* y las que no se ven */
    if (stag_n > 0) {
        if (rb->len > 0 || path->pt_len > 0 ||
            !(trazo ? stag_n == 2 && !stag_closed : stag_n > 2 && stag_n <= BP_PIEZA_VERT)) {
            return 0;
        }
        return bp_pieza_cerca(m, trazo, stag_n, stag_x[1] - stag_x[0], stag_y[1] - stag_y[0],
                              trazo ? 0.0 : stag_x[2] - stag_x[0], trazo ? 0.0 : stag_y[2] - stag_y[0]) ? 1 : 0;
    }
    if (trazo) return 0;
    if (path->pt_len == 0) {
        return rb->len == 1 && bp_pieza_cerca(m, false, 4, rb->exacta[2], 0.0, rb->exacta[2], rb->exacta[3]) ? 2 : 0;
    }
    if (rb->len > 0 || path->por_aplanar || path->sub_len != 1 || path->pt_len < 3 || path->pt_len > BP_PIEZA_VERT) return 0;
    const bp_pt *p = path->pts;
    return bp_pieza_cerca(m, false, 3, p[1].x - p[0].x, p[1].y - p[0].y, p[2].x - p[0].x, p[2].y - p[0].y) ? 3 : 0;
}

/* Lo construido, que se va a pintar con gs sin recorte pendiente y sin nada pendiente en l: si puede ser la primera pieza
 * de una serie, la empieza. Lo pinta K0. */
static inline void bp_piezas_empezar(bp_puntos_lote *l, const bp_gstate *gs, bool trazo, int stag_n, bool stag_closed,
                                     const double *stag_x, const double *stag_y, const bp_rect_batch *rb,
                                     const bp_path *path, const bp_surface *surf) {
    if (bp_pieza_construida(&gs->ctm, trazo, stag_n, stag_closed, stag_x, stag_y, rb, path) != 0 && bp_t3_nivel <= 0 &&
        bp_piezas_pintura(l, gs, trazo, surf)) {
        bp_pieza_primera(l, gs, trazo ? gs->stroke_rgb : gs->fill_rgb);
    }
}

/* Con lo construido donde dice donde, y algo pendiente: true si es una pieza a la que le toca ir a la racha; queda en pz. */
__attribute__((noinline))
static bool bp_pieza_mirar(bp_puntos_lote *l, const bp_gstate *gs, bool trazo, int donde, int stag_n, const double *stag_x,
                           const double *stag_y, const bp_rect_batch *rb, const bp_path *path, const bp_surface *surf,
                           bp_pieza *pz) {
    if (!bp_piezas_pintura(l, gs, trazo, surf) || bp_pieza_primera(l, gs, trazo ? gs->stroke_rgb : gs->fill_rgb)) {
        return false;
    }
    pz->trazo = trazo;
    pz->dx[0] = pz->dy[0] = 0.0;
    if (donde == 2) {
        pz->n = 4;
        pz->x = rb->exacta[0];
        pz->y = rb->exacta[1];
        pz->dy[1] = pz->dx[3] = 0.0;
        pz->dx[1] = pz->dx[2] = rb->exacta[2];
        pz->dy[2] = pz->dy[3] = rb->exacta[3];
    } else {
        pz->n = donde == 1 ? stag_n : path->pt_len;
        pz->x = donde == 1 ? stag_x[0] : path->pts[0].x;
        pz->y = donde == 1 ? stag_y[0] : path->pts[0].y;
        for (int k = 1; k < pz->n; k++) {
            pz->dx[k] = (donde == 1 ? stag_x[k] : path->pts[k].x) - pz->x;
            pz->dy[k] = (donde == 1 ? stag_y[k] : path->pts[k].y) - pz->y;
        }
    }
    return bp_pieza_toca(l, gs, pz);
}

/* bp_piezas_empezar con algo pendiente: true si es una pieza a la que le toca ir a la racha; queda en pz. */
static inline bool bp_pieza_al_pintar(bp_puntos_lote *l, const bp_gstate *gs, bool trazo, int stag_n, bool stag_closed,
                                      const double *stag_x, const double *stag_y, const bp_rect_batch *rb,
                                      const bp_path *path, const bp_surface *surf, bp_pieza *pz) {
    l->propia = false;
    const int donde = bp_pieza_construida(&gs->ctm, trazo, stag_n, stag_closed, stag_x, stag_y, rb, path);
    return donde != 0 && bp_t3_nivel <= 0 &&
           bp_pieza_mirar(l, gs, trazo, donde, stag_n, stag_x, stag_y, rb, path, surf, pz);
}

/* ==================== Content Stream Interpreter ==================== */

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
static inline bool bp_swar_is_4_digits(const uint8_t *q, uint32_t *sub_out) {
    uint32_t w;
    memcpy(&w, q, 4);
    uint32_t sub = w - 0x30303030u;
    uint32_t add = w + 0x46464646u;
    if (((w | sub | add) & 0x80808080u) != 0u) return false;
    *sub_out = sub;
    return true;
}

static inline uint32_t bp_swar_val_4_digits(uint32_t sub) {
    uint32_t t = ((sub & 0x00FF00FFu) * 10u) + ((sub >> 8) & 0x00FF00FFu);
    return ((t & 0xFFFFu) * 100u) + (t >> 16);
}
#endif

#if defined(KRIPTA_A2)
/* A2: Bézier rectas y vértices colineales. */
#include "contenido/kripta_path_normalizar.inc"
#endif
#include "contenido/kripta_grupos.inc" /* grupos de transparencia no aislados y knockout */
#include "contenido/kripta_grupos_cota.inc"

static inline bool bp_op_acaba_ruta(uint32_t op) {
    return op == BP_OP1('n') || op == BP_OP1('f') || op == BP_OP1('F') || op == BP_OP2('f', '*') || op == BP_OP1('S');
}

/* En un grupo knockout, la caja de lo que pinta op si es un trayecto: lo que hay en path, en rb y en los n vértices (x, y). */
static void bp_ko_caja_ruta(bp_ko *ko, uint32_t op, const bp_gstate *gs, const bp_path *path, const bp_rect_batch *rb, const double *x, const double *y, int n) {
    if ((!bp_op_acaba_ruta(op) && !bp_rt_op(op) && op != BP_OP1('s')) || path->por_aplanar) return;
    if (rb->len > 0 && memcmp(&rb->ctm, &gs->ctm, sizeof(bp_mat)) != 0) return; /* re, cm y pintar: se dibujan con la de ahora */
    double t[4], m = 3.0; /* de los bordes, en píxeles */
    bp_path_bbox_dev(path, gs->ctm, &t[0], &t[1], &t[2], &t[3]);
    for (int i = 0; i < path->pt_len; i++) {
        if (!isfinite(path->pts[i].x + path->pts[i].y)) return;
    }
    for (int i = 0; i < n + 2 * rb->len; i++) {
        double p[2];
        if (i < n) {
            bp_mat_apply(gs->ctm, x[i], y[i], &p[0], &p[1]);
        } else {
            float r[4];
            bp_rect_batch_get(rb, (i - n) / 2, &r[0], &r[1], &r[2], &r[3]);
            p[0] = r[(i - n) % 2 * 2];
            p[1] = r[(i - n) % 2 * 2 + 1];
        }
        if (!isfinite(p[0] + p[1])) return;
        t[0] = fmin(t[0], p[0]);
        t[1] = fmin(t[1], p[1]);
        t[2] = fmax(t[2], p[0]);
        t[3] = fmax(t[3], p[1]);
    }
    if (op != BP_OP1('f') && op != BP_OP1('F') && op != BP_OP2('f', '*')) { /* como bp_caja_trazo */
        const bp_mat c = gs->ctm;
        const double inglete = gs->miter_limit > 0.0 ? gs->miter_limit : 10.0;
        m += 0.5 * fmax(bp_trazo_minimo(gs->line_width, ko->elem.muestras), gs->line_width * sqrt(c.a * c.a + c.b * c.b + c.c * c.c + c.d * c.d)) * (gs->line_join == 0 ? fmax(1.5, inglete) : 1.5) + 2.0;
    }
    bp_ko_acotar(ko, t, m);
}

/* Lo que se sabe de los formularios de una página, y lo gastado en ellos, no pasa a la siguiente. */
static void bp_formularios_pagina(void) {
    bp_form_n_directos = bp_form_n_repetidos = 0;
    bp_form_hondos = 0.0;
    bp_memo_pagina();
    memset(bp_sitio_vistos, 0, sizeof(bp_sitio_vistos));
    bp_form_trabajo = bp_form_hojas = 0.0;
    bp_mom_empezar();
    bp_form_hojas_tramos = bp_form_hojas_cruces = bp_form_hojas_copias = 0;
    bp_her_pagina_nueva();
}

/* Tras el Do de ops, que ya se ha dibujado en ko: si su alfa no es su forma, el mismo Do otra vez, por ella. Aparte, para que su marco no lo
 * pague todo el que interpreta. */
__attribute__((noinline)) static void bp_ko_silueta(bp_ko *ko, bp_res_cache *rc, const bp_val *resources, bp_mat base_ctm, bp_gstate *gs_stack, int *gs_top,
                                                    bp_path *path, int *pending_clip, const bp_op_val *ops, int n_ops, const bp_tok_buf *tb) {
    bp_ko_otra otra;
    if (!bp_ko_silueta_formulario(ko, rc, resources, bp_op_name(tb, &ops[n_ops - 1]), &gs_stack[*gs_top], &otra)) return;
    bp_exec_cold_op(ko->doc, ko->arena, rc, ko->fc, resources, base_ctm, &otra.surf, ko->num_threads, ko->depth, gs_stack, gs_top, path, pending_clip,
                    ops, n_ops, tb, BP_OP2('D', 'o'));
    bp_ko_silueta_acabar(ko, &otra);
}

static int bp_exec_contenido(bp_doc *doc, bp_arena *arena,
                             bp_content_reader *cr,
                             const uint8_t *stream_data, size_t stream_len,
                             const bp_val *resources, bp_mat base_ctm,
                             bp_surface *surf, int num_threads, int depth) {
    const bp_herencia *heredado = bp_her_semilla; /* antes de volver por nada: está en la pila de quien llama */
    bp_her_semilla = NULL;
    const bp_sitio *const sitio = bp_sitio_semilla;
    bp_sitio_semilla = NULL;
    const bp_t3_prog *const prog = bp_t3_prog_semilla;
    bp_t3_prog_semilla = NULL;
    bp_t3_toma *toma = bp_t3_toma_semilla;
    bp_t3_toma_semilla = NULL;
    struct bp_inl_finales *const finales = bp_inl_finales_semilla;
    bp_inl_finales_semilla = NULL;
    if (!doc || !surf || !surf->rgba) return -1;
    if (!bp_form_cabe(doc, depth, depth) || !bp_pila_para_otro(doc, BP_PILA_NIVEL)) {
        bp_form_cortar(doc);
        bp_cortar(doc);
        return 0;
    }
    if (!cr && !prog && (!stream_data || stream_len == 0)) return 0;
    if (depth == 0) bp_formularios_pagina();
    bp_cupo.trabajo += (int64_t)stream_len;
    bp_oc_revisar(doc, arena, resources);
    const bp_kf_recorte recorte_fuera = bp_kf_recorte_apartar();
    const bp_tk tk_fuera = bp_tk_apartar();
    bp_tk *const tk = &bp_tk_tls;

    const bool en_pagina_antes = bp_en_pagina;
    bp_en_pagina = depth == 0 || (sitio && sitio->en_pagina);
    bp_gstate gs_propia[BP_MAX_GSTATE];
    bp_gstate *const gs_grande = bp_en_pagina ? (bp_gstate *)malloc(BP_PAGINA_GSTATE * sizeof(bp_gstate)) : NULL;
    bp_gstate *const gs_stack = gs_grande ? gs_grande : gs_propia;
    const int niveles = gs_grande ? BP_PAGINA_GSTATE : BP_MAX_GSTATE;
    int gs_top = 0;
    bp_inl_saldo saldo_inl = {.finales = finales};
    bp_gs_hondos hondos = {0};
    unsigned n_orden = 1, q_orden = 0; /* las órdenes que van, y la del último q que se ha ejecutado */
    bp_gstate_init_default(&gs_stack[0], base_ctm);
    if (bp_t3_semilla) { /* CharProc de Type3: hereda el estado del texto (kripta_fuente_type3.inc) */
        gs_stack[0] = *bp_t3_semilla;
        bp_t3_semilla = NULL;
    }
    if (heredado) bp_her_empezar(&gs_stack[0], heredado, base_ctm, depth);
    if (sitio) gs_stack[0] = *sitio->gs;
    const int capa = heredado && heredado->capa > 0 ? heredado->capa : 0;
    bp_capas_trazos *otros = capa ? heredado->otros : NULL;
    int ordinal = 0;
    const bool incoloro = gs_stack[0].sin_color;
    const bool en_glifo = bp_t3_ancho != NULL || incoloro; /* es un CharProc: tras d1 no cambia de color */
    bp_ko *ko = bp_ko_semilla; /* contenido de un grupo knockout (kripta_grupos.inc) */
    bp_ko_semilla = NULL;
    const bp_mc_estado mc_prev = bp_mc_entrar(); /* contenido marcado del intérprete que llama (bp_oc_marca) */
    /* la máscara que hereda es la vacía de una capa oculta; sin ella pinta en su propia superficie, que se guarda y puede verse después */
    if (mc_prev.oc_mc != 0 && gs_stack[0].clip_mask) {
        gs_stack[0].clip_otro = gs_stack[0].clip_ajeno = true;
        gs_stack[0].clip_solo = false;
    }
#if defined(KRIPTA_C1)
    /* C1: el lote es de lo que pinta en la página; los demás intérpretes anidados no lo ven. */
    bp_c1_ctx c1x;
    memset(&c1x, 0, sizeof(c1x));
    c1x.surf = surf;
    c1x.base = gs_stack;
    c1x.niveles = niveles;
    c1x.nt = num_threads;
    bp_c1_ctx *c1_prev = bp_c1_tls;
    bp_c1_tls = depth == 0 || (sitio && sitio->lote) ? &c1x : NULL;
#endif

    bp_path path;
    bp_curvas curvas; /* C1 las usa en los recortes de la página */
    curvas.n = 0;
    bp_path_init(&path);
    if (depth == 0 || (sitio && sitio->lote)) path.curvas = &curvas;
    bp_rect_batch rbatch;
    memset(&rbatch, 0, sizeof(rbatch));
    bp_rect_batch_iniciar(&rbatch, surf);
    bp_puntos_lote puntos;
    bp_puntos_iniciar(&puntos, surf);
    bp_puntos_lote *puntos_prev = bp_puntos_tls;
    bp_puntos_tls = &puntos;
    bp_pieza pieza;
    bp_mascaras mascaras; /* sin uso si el hilo ya tiene grupo */
    bp_mascaras *mascaras_prev = bp_mascaras_tls;
    if (!mascaras_prev) {
        bp_mascaras_iniciar(&mascaras, surf);
        mascaras.hilos = num_threads;
        bp_mascaras_tls = &mascaras;
    }
    double stag_x[16], stag_y[16];
    int stag_n = 0;
    bool stag_closed = false;
    int pending_clip = 0;
    bp_rs_marco suaves;
    bp_rs_marco *const suaves_prev = bp_rs_tls;
    bp_rs_iniciar(&suaves, gs_stack, niveles, &hondos, surf, NULL, num_threads, depth, doc->mem_budget_bytes);
    bp_jt_estado *const jt = &bp_jt;
    jt->que = 0u;
#if defined(KRIPTA_V4G)
    bp_v4_lote v4l;
    bp_v4_lote_init(&v4l);
    suaves.rectas = &v4l;
#endif
    bp_rs_tls = ko || otros ? NULL : &suaves; /* pintan en varias superficies */
    const bp_ld_marco ld_marco = {gs_stack, &gs_top, surf, depth};
    const bp_ld_marco *const ld_marco_prev = bp_ld_marco_tls;
    bp_ld_marco_tls = &ld_marco;
    if (sitio && sitio->recorta) {
        bp_sitio_lienzo(surf, depth, -1); /* como delante de un W */
        bp_path_rect(&path, sitio->caja[0], sitio->caja[1], sitio->caja[2], sitio->caja[3]);
        bp_apply_pending_clip(&gs_stack[0], &path, 1, surf->w, surf->h, num_threads);
        bp_path_reset(&path);
    }

#define BP_FLUSH_STAG() do { \
    if (stag_n > 0) { \
        bp_path_move(&path, stag_x[0], stag_y[0]); \
        for (int _sk = 1; _sk < stag_n; _sk++) bp_path_line(&path, stag_x[_sk], stag_y[_sk]); \
        if (stag_closed) bp_path_close(&path); \
        stag_n = 0; \
        stag_closed = false; \
    } \
} while (0)

    bp_op_val ops[BP_MAX_OPS];
    int n_ops = 0;

    bp_tok_buf tb;
    bp_tok_buf_init(&tb);

    bp_res_cache rc;
    memset(&rc, 0, sizeof(rc));

    bp_func_cache fc;
    memset(&fc, 0, sizeof(fc));

    const bool con_defecto = bp_cs_defecto_de(doc, arena, &fc, resources)->hay;

    const uint8_t *p;
    const uint8_t *end;
    if (cr) {
        p = cr->buf;
        end = cr->buf;
        bp_cr_refill(cr, &p, &end);
    } else {
        p = prog ? (const uint8_t *)"" : stream_data;
        end = prog ? p : stream_data + stream_len;
    }
    uint32_t prog_i = 0;
    const double *prog_num = prog ? prog->num : NULL;
    /* Hasta fast_end se lee sin mirar el final: quedan más de 64 bytes, y más de BP_CR_REFILL_THRESH si aún hay que
     * rellenar el búfer. Se recalcula cada vez que otro mueve p o end. */
#define BP_TOPES()                                                                                       \
    do {                                                                                                 \
        const uint8_t *safe_end = (cr && !cr->eof && (size_t)(end - p) > BP_CR_REFILL_THRESH)            \
                                  ? (end - BP_CR_REFILL_THRESH) : end;                                   \
        fast_end = ((size_t)(safe_end - p) > 64u) ? (safe_end - 64u) : p;                                \
        if (cr && cr->cola_nueva) {                                                                      \
            cr->cola_nueva = false;                                                                      \
            la_sig = bp_la_siguiente(&cr->cola, p);                                                      \
        }                                                                                                \
    } while (0)
    const uint8_t *fast_end;
    /* Lectura adelantada: la tirada en curso (de la_o a la_fin) y dónde empieza la siguiente. */
    const uint8_t *la_sig = BP_LA_NUNCA, *la_base = NULL;
    const bp_la_orden *la_o = NULL, *la_fin = NULL;
    const double *la_num = NULL;
    uint64_t la_van = 0;
    bp_la_cola la_cola, *const la_c = cr ? &cr->cola : &la_cola;
    bp_la *const la_mem = cr || prog ? NULL : bp_la_contenido(&la_cola, stream_data, stream_len, num_threads);
    if (la_mem) la_sig = bp_la_siguiente(&la_cola, stream_data);
    BP_TOPES();
    char op[32];

    for (;;) {
        uint32_t op_code = 0;
        if (la_o != la_fin) {
        tirada:
            p = la_base + la_o->fin;
            op_code = la_o->op & 0xffffffu;
            n_ops = (int)(la_o++->op >> 24);
            for (int k = 0; k < n_ops; k++) {
                ops[k].kind = TOK_NUM;
                ops[k].u.num = *la_num++;
            }
            goto dispatch_op;
        }
        if (p < fast_end && (*p == ' ' || *p == '\n')) p++;
        while (p < fast_end && (bp_cc[*p] & BP_CC_WS)) p++;
        if (p >= la_sig) {
            la_sig = bp_la_siguiente(la_c, p);
            if (p == la_sig) {
                if (n_ops == 0) {
                    const bp_la *l = la_c->l[la_c->i];
                    const bp_la_tirada *t = &l->tirada[la_c->t];
                    la_base = la_c->base[la_c->i];
                    la_o = l->orden + t->orden;
                    la_fin = la_o + t->n;
                    la_num = l->num + t->num;
                    la_van += t->n;
                }
                la_c->t++;
                la_sig = bp_la_siguiente(la_c, p + 1);
                if (la_o != la_fin) goto tirada;
            }
        }
        if (p < fast_end) {
            uint8_t c = *p;
            if (bp_cc[c] & BP_CC_NUM0) {
                static const double p10[16] = {
                    1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15
                };
                static const uint64_t pow10_u64[16] = {
                    1ULL, 10ULL, 100ULL, 1000ULL, 10000ULL, 100000ULL, 1000000ULL, 10000000ULL,
                    100000000ULL, 1000000000ULL, 10000000000ULL, 100000000000ULL,
                    1000000000000ULL, 10000000000000ULL, 100000000000000ULL, 1000000000000000ULL
                };
                /* p < fast_end guarantees >= 65 bytes remain before end */
                const uint8_t *q = p;
                int neg = 0;
                if (*q == '-') { neg = 1; q++; }
                else if (*q == '+') { q++; }
                const uint8_t *istart = q;
                uint64_t int_part = 0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                uint32_t sw_sub;
                if (bp_swar_is_4_digits(q, &sw_sub)) {
                    int_part = bp_swar_val_4_digits(sw_sub);
                    q += 4;
                }
#endif
                const uint8_t *ilim = istart + 19;
                while ((unsigned)(*q - '0') < 10u && q < ilim) {
                    int_part = int_part * 10u + (uint64_t)(*q - '0');
                    q++;
                }
                size_t idig = (size_t)(q - istart);
                if (idig <= 18u) {
                    double val;
                    size_t fdig = 0;
                    if (*q == '.') {
                        q++;
                        const uint8_t *fstart = q;
                        uint64_t frac_int = 0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                        if (bp_swar_is_4_digits(q, &sw_sub)) {
                            frac_int = bp_swar_val_4_digits(sw_sub);
                            q += 4;
                        }
#endif
                        const uint8_t *flim = fstart + 19;
                        while ((unsigned)(*q - '0') < 10u && q < flim) {
                            frac_int = frac_int * 10u + (uint64_t)(*q - '0');
                            q++;
                        }
                        fdig = (size_t)(q - fstart);
                        if (fdig > 18u) goto slow_tok;
                        if (idig + fdig <= 15u) {
                            uint64_t mant = int_part * pow10_u64[fdig] + frac_int;
                            val = (double)mant / p10[fdig]; /* las dos exactas: el más cercano */
                        } else {
                            bp_leer_numero(istart, q, &val, NULL);
                        }
                    } else {
                        val = (double)int_part;
                    }
                    if ((idig + fdig) > 0 && (bp_cc[*q] & BP_CC_STOP)) {
                        if (n_ops < BP_MAX_OPS) {
                            ops[n_ops].kind = TOK_NUM;
                            ops[n_ops].u.num = neg ? -val : val;
                            n_ops++;
                        }
                        p = q;
                        continue;
                    }
                }
            } else if (!(bp_cc[c] & BP_CC_DELIM)) {
                uint8_t c1 = p[1];
                if (bp_cc[c1] & BP_CC_STOP) {
                    p += 1;
                    op_code = (uint32_t)c;
                    goto dispatch_op;
                }
                uint8_t c2 = p[2];
                if (bp_cc[c2] & BP_CC_STOP) {
                    p += 2;
                    op_code = (uint32_t)c | ((uint32_t)c1 << 8);
                    goto dispatch_op;
                }
                if (bp_cc[p[3]] & BP_CC_STOP) {
                    p += 3;
                    op_code = (uint32_t)c | ((uint32_t)c1 << 8) | ((uint32_t)c2 << 16);
                    goto dispatch_op;
                }
            } else if (c == '/') {
                const uint8_t *q = p + 1;
                const uint8_t *qlim = p + 48;
                while (q < qlim && !(bp_cc[*q] & BP_CC_STOP) && *q != '#') q++;
                if (q < qlim && *q != '#') {
                    size_t n = (size_t)(q - (p + 1));
                    if (tb.str_len + n + 1 <= tb.str_cap && n_ops < BP_MAX_OPS) {
                        size_t off = tb.str_len;
                        memcpy(tb.str_buf + off, p + 1, n);
                        tb.str_buf[off + n] = '\0';
                        tb.str_len += n + 1;
                        ops[n_ops].kind = TOK_NAME;
                        ops[n_ops].u.str.off = off;
                        ops[n_ops].u.str.len = n;
                        n_ops++;
                        p = q;
                        continue;
                    }
                }
            } else if (c == '(') {
                const uint8_t *q = p + 1;
                const uint8_t *qlim = p + 56;
                while (q < qlim && *q != ')' && *q != '(' && *q != '\\' && *q != '\r') q++;
                if (q < qlim && *q == ')') {
                    size_t n = (size_t)(q - (p + 1));
                    if (tb.str_len + n <= tb.str_cap && n_ops < BP_MAX_OPS) {
                        size_t off = tb.str_len;
                        if (n > 0) memcpy(tb.str_buf + off, p + 1, n);
                        tb.str_len += n;
                        ops[n_ops].kind = TOK_STR;
                        ops[n_ops].u.str.off = off;
                        ops[n_ops].u.str.len = n;
                        n_ops++;
                        p = q + 1;
                        continue;
                    }
                }
            } else if (c == '[') {
                /* Fast path for simple single-string arrays like [(text)] */
                const uint8_t *q = p + 1;
                const uint8_t *qlim = p + 62;
                while (q < qlim && (bp_cc[*q] & BP_CC_WS)) q++;
                if (q < qlim && *q == '(') {
                    const uint8_t *s0 = q + 1;
                    const uint8_t *s1 = s0;
                    while (s1 < qlim && *s1 != ')' && *s1 != '(' && *s1 != '\\' && *s1 != '\r') s1++;
                    if (s1 < qlim && *s1 == ')') {
                        const uint8_t *r = s1 + 1;
                        while (r < qlim && (bp_cc[*r] & BP_CC_WS)) r++;
                        if (r < qlim && *r == ']') {
                            size_t n = (size_t)(s1 - s0);
                            if (tb.str_len + n <= tb.str_cap && tb.arr_len + 1 <= tb.arr_cap && n_ops < BP_MAX_OPS) {
                                size_t soff = tb.str_len;
                                if (n > 0) memcpy(tb.str_buf + soff, s0, n);
                                tb.str_len += n;
                                size_t aidx = tb.arr_len++;
                                tb.arr_buf[aidx].kind = TOK_STR;
                                tb.arr_buf[aidx].u.str.off = soff;
                                tb.arr_buf[aidx].u.str.len = n;
                                ops[n_ops].kind = TOK_ARRAY;
                                ops[n_ops].u.arr.start = aidx;
                                ops[n_ops].u.arr.count = 1;
                                n_ops++;
                                p = r + 1;
                                continue;
                            }
                        }
                    }
                }
            }
        }

    slow_tok:;
        if (prog) { /* sin bytes que leer, siempre se llega aquí: mirarlo arriba lo pagaría cada número de los demás contenidos */
            if (prog_i == prog->n) break;
            op_code = prog->orden[prog_i] & 0xffffffu;
            n_ops = (int)(prog->orden[prog_i++] >> 24);
            for (int k = 0; k < n_ops; k++) {
                ops[k].kind = TOK_NUM;
                ops[k].u.num = *prog_num++;
            }
            goto dispatch_op;
        }
        bp_op_val tok = bp_next_token_cr(&p, &end, cr, &tb, op);
        BP_TOPES();
        if (tok.kind == TOK_NONE) {
            if (toma) toma->entera = true;
            break;
        }
        if (tok.kind != TOK_OP) {
            if (n_ops < BP_MAX_OPS) {
                ops[n_ops++] = tok;
            }
            continue;
        }
        op_code = tok.op_code;

    dispatch_op:;
        if (toma && !bp_t3_apuntar(toma, op_code, ops, n_ops)) toma = NULL;
        if (capa && bp_ko_pinta(op_code) && ++ordinal != capa) {
            /* n termina un trayecto y aplica W aunque no se pinte. sh deja el trayecto intacto. */
            if (op_code == BP_OP2('s', 'h')) {
                n_ops = 0;
                bp_tok_buf_reset(&tb);
                continue;
            }
            op_code = BP_OP1('n');
        }
        bp_tiras_op(&fc.tiras, op_code);
        bp_tk_orden(tk, op_code);
        n_orden++;
        if (bp_mc.tapa && (op_code = bp_oc_op(op_code)) == 0) {
            n_ops = 0;
            bp_tok_buf_reset(&tb);
            continue;
        }
        if (en_glifo && (incoloro || bp_t3_sin_color) && bp_op_de_color(op_code)) {
            n_ops = 0;
            bp_tok_buf_reset(&tb);
            continue;
        }
        if (path.oculta && bp_oculta_antes_op(&path, &rbatch, stag_n, op_code)) {
            n_ops = 0;
            bp_tok_buf_reset(&tb);
            continue;
        }
        bp_gstate *gs = &gs_stack[gs_top];
        if (bp_ld_toca_volver(&ld_marco, false)) {
            bp_puntos_cerrar(&puntos);
            BP_LD_VOLVER();
        }
#if defined(KRIPTA_A2)
        /* A2 (kripta_path_normalizar.inc): una Bézier recta es exactamente `x3 y3 l`. */
        if (a2_es_curva(op_code)) {
            double a2x, a2y;
            if (a2_punto_actual(stag_n, stag_closed, stag_x, stag_y, rbatch.len, &path, &a2x, &a2y) &&
                a2_curva_recta_ops(op_code, ops, n_ops, a2x, a2y)) {
                op_code = BP_OP1('l');
            }
        }
#endif
        bool es_pieza = false; /* va a la racha, después de vaciar lo que haya aplazado */
        if (bp_puntos_pendiente(&puntos) && op_code != BP_OP1('l') && op_code != BP_OP1('m')) {
            es_pieza = bp_op_de_pieza(op_code) && !ko && pending_clip == 0 &&
                       bp_pieza_al_pintar(&puntos, gs, op_code == BP_OP1('S'), stag_n, stag_closed, stag_x, stag_y, &rbatch,
                                          &path, surf, &pieza);
            if (!es_pieza) {
                bp_puntos_antes_op(&puntos, op_code, &rbatch, rbatch.len == 0 && stag_n == 0 && path.pt_len == 0, gs,
                                   gs_top);
            }
        }
        if (jt->que != 0u) {
            if (es_pieza) jt->que = 0u;
            else bp_jt_orden(jt, doc, op_code, gs_stack, gs_top, !ko && pending_clip == 0);
        }
#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
        /* En la superficie de una grabación (FIJO_FRANJAS, que BG1 requiere) solo caben los operadores de
         * bp_fj_solo_ops; con cualquier otro la grabación se descarta y no se sigue leyendo. */
        if (surf->rgba == bp_fj_nada &&
            bp_fj_sin_pixeles(surf, op_code == BP_OP1('q') || op_code == BP_OP1('Q') || op_code == BP_OP2('c', 'm') ||
                                        op_code == BP_OP2('g', 's') || op_code == BP_OP2('D', 'o') ||
                                        op_code == BP_OP2('s', 'h'))) {
            break;
        }
        /* Un recorte sin nada a medias vuelve a abrir el lienzo, que lo apunta (bp_ld_recortar). */
        if (pending_clip != 0 && !es_pieza && !ko && bp_op_acaba_ruta(op_code) && v4l.n == 0 && !bp_puntos_pendiente(&puntos) && jt->que == 0u)
            bp_ld_reabrir(gs, surf, depth);
        /* BG1: con el lienzo pendiente, todo operador que no sea diferible lo vacía antes. */
        {
            bp_bg1_lienzo *bg1 = bp_bg1_activo(surf, depth);
            if (bg1) bg1->rec = bg1->visto = NULL;
            if (bg1 && (es_pieza || !bp_bg1_diferible(gs, op_code) || (bp_ld_mascara_tls && bp_ld_pinta_figura(op_code)) ||
                        (gs->aplazado && op_code == BP_OP1('q') && gs_top + 2 >= BP_MAX_GSTATE) || bp_ld_harto(bg1))) {
                bp_bg1_vaciar(bg1, false);
            } else if (bg1) {
                /* con recorte, lo mismo que corta el lote de V4G (bp_v4_lote_recorte) */
                if (bp_op_corta(op_code, bp_rect_batch_sin_puntos(&rbatch)) ||
                    (gs->aplazado && ((op_code == BP_OP1('Q') && gs->aplazado_suyo) || op_code == BP_OP2('E', 'T')))) bg1->corta = true;
                bp_ld_lote_antes_op(bg1, op_code, gs, stag_n, stag_x, stag_y, path.pt_len, rbatch.len, pending_clip);
            }
        }
#endif
#if defined(KRIPTA_V4G)
        /* V4G: los trazos diferidos se pintan antes de cualquier operador no inocuo. */
        /* BG1: `S` con rectángulos en rbatch pinta en su caso (K42) antes de
         * llegar al lote, así que también vacía el lote antes (orden de K0). */
        if (v4l.n > 0 && (es_pieza || bp_v4_lote_recorte(&v4l, gs, op_code) ||
                          bp_op_corta(op_code, bp_rect_batch_sin_puntos(&rbatch))))
            bp_v4_lote_vaciar(&v4l, surf, num_threads);
#endif
#if defined(KRIPTA_C1)
        /* C1: todo operador que no sea diferible vacía antes el lote. */
        if (es_pieza) bp_c1_vaciar_ctx(&c1x);
        else if (c1x.lote) bp_c1_antes_op(&c1x, op_code, gs, stag_n, stag_x, stag_y, path.pt_len, rbatch.len, pending_clip);
#endif
        if (es_pieza) { /* lo construido para K0 sobra */
            bp_pieza_meter(&puntos, gs, &pieza, surf);
            rbatch.len = rbatch.degenerados = 0;
            stag_n = 0;
            stag_closed = false;
            bp_path_reset(&path);
            n_ops = 0;
            if (tb.str_len || tb.arr_len) bp_tok_buf_reset(&tb);
            continue;
        }
        if (con_defecto && bp_op_de_color(op_code) &&
            bp_cs_defecto_op(doc, arena, &rc, &fc, resources, gs, ops, n_ops, &tb, op_code)) {
            n_ops = 0;
            bp_tok_buf_reset(&tb);
            continue;
        }
        /* Grupo knockout: cada objeto se pinta solo, con forma, en ko->elem, y luego se compone en el grupo. */
        bp_surface *ko_grupo = NULL;
        bp_mascara_imagen mascara = BP_IM_SIN_MASCARA;
        if (ko && bp_ko_pinta(op_code)) {
            ko_grupo = surf;
            surf = &ko->elem;
            bp_ko_forma(ko, gs, op_code, ko_grupo, &fc, num_threads, depth);
            bp_ko_caja_ruta(ko, op_code, gs, &path, &rbatch, stag_x, stag_y, stag_n);
            if (op_code == BP_OP2('D', 'o') && n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) bp_ko_caja_do(ko, &rc, resources, bp_op_name(&tb, &ops[n_ops - 1]), gs);
        }

        switch (op_code) {
        /* ---- Path Construction (hottest ops first) ---- */
        case BP_OP1('m'):
            if (n_ops >= 2) {
                double x = (ops[n_ops - 2].kind == TOK_NUM) ? ops[n_ops - 2].u.num : 0.0;
                double y = (ops[n_ops - 1].kind == TOK_NUM) ? ops[n_ops - 1].u.num : 0.0;
                if (path.pt_len == 0 && stag_n == 0 &&
                    (rbatch.len == 0 ||
                     (fabs(gs->ctm.b) < 1e-12 && fabs(gs->ctm.c) < 1e-12 &&
                      memcmp(&rbatch.ctm, &gs->ctm, sizeof(bp_mat)) == 0))) {
                    stag_x[0] = x;
                    stag_y[0] = y;
                    stag_n = 1;
                    stag_closed = false;
                    break;
                }
                if (rbatch.len > 0) bp_rect_batch_flush_to_path(&rbatch, &path);
                BP_FLUSH_STAG();
                bp_path_move(&path, x, y);
            }
            break;
        case BP_OP1('l'):
            if (n_ops >= 2) {
                double x = (ops[n_ops - 2].kind == TOK_NUM) ? ops[n_ops - 2].u.num : 0.0;
                double y = (ops[n_ops - 1].kind == TOK_NUM) ? ops[n_ops - 1].u.num : 0.0;
                if (stag_n > 0 && stag_n < 16 && !stag_closed && path.pt_len == 0) {
                    stag_x[stag_n] = x;
                    stag_y[stag_n] = y;
                    stag_n++;
                    break;
                }
                if (rbatch.len > 0) bp_rect_batch_flush_to_path(&rbatch, &path);
                BP_FLUSH_STAG();
                bp_path_line(&path, x, y);
            }
            break;
        case BP_OP2('r', 'e'):
            if (n_ops >= 4) {
                double x = (ops[n_ops - 4].kind == TOK_NUM) ? ops[n_ops - 4].u.num : 0.0;
                double y = (ops[n_ops - 3].kind == TOK_NUM) ? ops[n_ops - 3].u.num : 0.0;
                double w = (ops[n_ops - 2].kind == TOK_NUM) ? ops[n_ops - 2].u.num : 0.0;
                double h = (ops[n_ops - 1].kind == TOK_NUM) ? ops[n_ops - 1].u.num : 0.0;
                /* dentro de un CharProc no hay lote: cada lote recorre el lienzo entero al pintarse, y un glifo
                 * repetido miles de veces son miles de lienzos sin pasar por bp_t3_gastar */
                if (stag_n == 0 && bp_t3_nivel <= 0 && fabs(gs->ctm.b) < 1e-12 && fabs(gs->ctm.c) < 1e-12) {
                    double dx0 = gs->ctm.a * x + gs->ctm.e;
                    double dx1 = gs->ctm.a * (x + w) + gs->ctm.e;
                    double dy0 = gs->ctm.d * y + gs->ctm.f;
                    double dy1 = gs->ctm.d * (y + h) + gs->ctm.f;
                    if (dx0 > dx1) { double t = dx0; dx0 = dx1; dx1 = t; }
                    if (dy0 > dy1) { double t = dy0; dy0 = dy1; dy1 = t; }
                    double pad = gs->line_width * bp_mat_scale(gs->ctm) * 2.0 + 4.0;
                    if (pad < 8.0) pad = 8.0;
                    const double u[4] = {w < 0.0 ? x + w : x, h < 0.0 ? y + h : y, w < 0.0 ? x : x + w, h < 0.0 ? y : y + h};
                    if (bp_caja_sin_ver(&path, surf, dx0, dy0, dx1, dy1, pad, u, bp_recorrido_re(gs, w, h))) {
                        bp_caja_fuera(&rbatch, &path, dx0, dy0, dx1, dy1, pad, bp_recorrido_re(gs, w, h));
                        bp_caja_oculta(&path, &rbatch, x, y);
                        break;
                    }
                    if (path.pt_len == 0 && bp_rect_batch_admite(&rbatch, &gs->ctm)) {
                        bp_rect_batch_exacta(&rbatch, &path, x, y, w, h, x, y);
                        bp_rect_batch_push(&rbatch, dx0, dy0, dx1, dy1,
                                           bp_recorrido_re(gs, w, h), w == 0.0 && h == 0.0 ? (const double[2]){x, y} : NULL);
                        bp_caja_al_lote(&path, &rbatch, x, y);
                        break;
                    }
                }
                if (rbatch.len > 0) bp_rect_batch_flush_to_path(&rbatch, &path);
                BP_FLUSH_STAG();
                bp_path_rect(&path, x, y, w, h);
            }
            break;
        case BP_OP1('h'): {
            const double px = stag_n ? stag_x[0] : 0.0, py = stag_n ? stag_y[0] : 0.0; /* A2 puede quitar el primer vértice */
#if defined(KRIPTA_A2)
            /* A2: vértices colineales de un rectángulo de ejes fuera; queda el de 4 vértices de K0. */
            if (stag_n > 4 && !stag_closed && path.pt_len == 0 &&
                (gs->dash_len <= 0 || !a2_empieza_en_lado(stag_x, stag_y, stag_n)) &&
                fabs(gs->ctm.b) < 1e-12 && fabs(gs->ctm.c) < 1e-12 &&
                a2_rect_colineal(stag_x, stag_y, stag_n, stag_x, stag_y)) {
                stag_n = 4;
            }
#endif
            if (stag_n == 4 && bp_t3_nivel <= 0 && !stag_closed && path.pt_len == 0 &&
                fabs(gs->ctm.b) < 1e-12 && fabs(gs->ctm.c) < 1e-12) {
                /* Check if 4 staged vertices form an axis-aligned rectangle */
                bool e01_h = fabs(stag_y[0] - stag_y[1]) < 1e-9;
                bool e01_v = fabs(stag_x[0] - stag_x[1]) < 1e-9;
                bool is_rect = false;
                if (e01_h && fabs(stag_x[1] - stag_x[2]) < 1e-9 &&
                    fabs(stag_y[2] - stag_y[3]) < 1e-9 && fabs(stag_x[3] - stag_x[0]) < 1e-9) {
                    is_rect = true;
                } else if (e01_v && fabs(stag_y[1] - stag_y[2]) < 1e-9 &&
                           fabs(stag_x[2] - stag_x[3]) < 1e-9 && fabs(stag_y[3] - stag_y[0]) < 1e-9) {
                    is_rect = true;
                }
                if (is_rect) {
                    int recorrido = bp_recorrido_cuadrilatero(gs, stag_x, stag_y);
                    double ux0 = stag_x[0] < stag_x[2] ? stag_x[0] : stag_x[2];
                    double ux1 = stag_x[0] > stag_x[2] ? stag_x[0] : stag_x[2];
                    double uy0 = stag_y[0] < stag_y[2] ? stag_y[0] : stag_y[2];
                    double uy1 = stag_y[0] > stag_y[2] ? stag_y[0] : stag_y[2];
                    double dx0 = gs->ctm.a * ux0 + gs->ctm.e;
                    double dx1 = gs->ctm.a * ux1 + gs->ctm.e;
                    double dy0 = gs->ctm.d * uy0 + gs->ctm.f;
                    double dy1 = gs->ctm.d * uy1 + gs->ctm.f;
                    if (dx0 > dx1) { double t = dx0; dx0 = dx1; dx1 = t; }
                    if (dy0 > dy1) { double t = dy0; dy0 = dy1; dy1 = t; }
                    stag_n = 0;
                    stag_closed = false;
                    double pad = gs->line_width * bp_mat_scale(gs->ctm) * 2.0 + 4.0;
                    if (pad < 8.0) pad = 8.0;
                    if (bp_caja_sin_ver(&path, surf, dx0, dy0, dx1, dy1, pad, (const double[4]){ux0, uy0, ux1, uy1}, recorrido)) {
                        bp_caja_fuera(&rbatch, &path, dx0, dy0, dx1, dy1, pad, recorrido);
                        bp_caja_oculta(&path, &rbatch, px, py);
                        break;
                    }
                    if (bp_rect_batch_admite(&rbatch, &gs->ctm)) {
                        bp_rect_batch_exacta(&rbatch, &path, ux0, uy0, ux1 - ux0, uy1 - uy0, px, py);
                        bp_rect_batch_push(&rbatch, dx0, dy0, dx1, dy1,
                                           recorrido,
                                           bp_cuatro_iguales(stag_x, stag_y) ? (const double[2]){ux0, uy0} : NULL);
                        bp_caja_al_lote(&path, &rbatch, px, py);
                        break;
                    }
                    bp_rect_batch_flush_to_path(&rbatch, &path);
                    bp_path_caja(&path, ux0, uy0, ux1, uy1, recorrido);
                    bp_path_sigue_en(&path, px, py);
                    break;
                }
            }
            if (stag_n >= 3 && !stag_closed && path.pt_len == 0 && rbatch.len == 0) {
                stag_closed = true;
                break;
            }
            if (rbatch.len > 0) bp_rect_batch_flush_to_path(&rbatch, &path);
            BP_FLUSH_STAG();
            bp_path_close(&path);
            break;
        }

        /* ---- Hot Path Painting ---- */
        case BP_OP1('f'):
        case BP_OP1('F'):
            if (!bp_puntos_pendiente(&puntos) && pending_clip == 0) {
                bp_piezas_empezar(&puntos, gs, false, stag_n, stag_closed, stag_x, stag_y, &rbatch, &path, surf);
            }
            if (stag_n == 0 && rbatch.len > 0 && path.pt_len == 0 && pending_clip == 0 &&
                (bp_cajas_de_orilla(&rbatch, &path, gs, surf, false, num_threads, depth) ||
                 (!rbatch.mixto && (gs->fill_alpha <= 1e-7f || bp_rellenar_cajas(&rbatch, gs, surf, false, num_threads, depth))))) {
                rbatch.len = 0;
                rbatch.degenerados = 0;
                bp_path_sin_cajas(&path);
                break;
            }
            if (stag_n >= 3 && path.pt_len == 0 && path.faltan_cajas == 0 && rbatch.len == 0 && pending_clip == 0 &&
                !gs->smask_dict && gs->fill_cs != BP_CS_PATTERN) {
                if (gs->fill_alpha <= 1e-7f) {
                    stag_n = 0;
                    stag_closed = false;
                    path.falta = false;
                    break;
                }
                double dx[16], dy[16];
                double minx, miny, maxx, maxy;
                BP_X86_FN(bp_poli_px)(&gs->ctm, stag_x, stag_y, 1, stag_n, false, dx, dy, &minx, &miny, &maxx, &maxy);
                const bool fuera = maxx <= 0.0 || minx >= (double)surf->w || maxy <= 0.0 || miny >= (double)surf->h;
                if (fuera && !bp_c1_en_la_orilla(minx, miny, maxx, maxy)) {
                    bp_poli_sin_ver(gs, surf, depth, minx, miny, maxx, maxy);
                    stag_n = 0;
                    stag_closed = false;
                    path.falta = false;
                    break;
                }
                if (!fuera && maxx - minx <= 1.2 && maxy - miny <= 1.2) {
                    double area2 = 0.0;
                    for (int k = 0; k < stag_n; k++) {
                        int j = (k + 1 == stag_n) ? 0 : (k + 1);
                        area2 += dx[k] * dy[j] - dx[j] * dy[k];
                    }
                    double area = 0.5 * fabs(area2);
                    int ix = (int)floor(0.5 * (minx + maxx));
                    int iy = (int)floor(0.5 * (miny + maxy));
                    if (ix >= 0 && ix < surf->w && iy >= 0 && iy < surf->h) {
                        int idx = iy * surf->w + ix;
                        const bool tapado = bp_ld_ante(gs, surf, depth, (const int[4]){ix, iy, ix + 1, iy + 1}, BP_LD_DURO);
                        if (!tapado && (!gs->clip_mask || gs->clip_mask[idx])) {
                            float cov = (float)(area > 1.0 ? 1.0 : area);
                            if (cov > 1e-6f) {
#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
                                /* LD1: con el lienzo pendiente, el píxel va a la lista de dibujo; si no cabe,
                                 * antes se vacía. */
                                bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
                                bool pinta = !ld;
                                if (ld && !bp_ld_meter_pixel(ld, idx, gs->fill_rgb[0], gs->fill_rgb[1],
                                                             gs->fill_rgb[2], gs->fill_alpha * cov, gs->bm)) {
                                    bp_ld_vaciar_para(ld, gs);
                                    pinta = !gs->clip_mask || gs->clip_mask[idx]; /* la que se acaba de hacer */
                                }
                                if (pinta)
#endif
                                bp_composite_pixel(surf, idx,
                                                   gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2],
                                                   gs->fill_alpha * cov, gs->bm);
                            }
                        }
                    }
                    stag_n = 0;
                    stag_closed = false;
                    path.falta = false;
                    break;
                }
            }
            if (rbatch.len > 0) bp_rect_batch_flush_to_path(&rbatch, &path);
            BP_FLUSH_STAG();
            if (gs->fill_alpha > 1e-7f || gs->fill_cs == BP_CS_PATTERN) {
                bp_jt_rellenar(pending_clip);
                bp_paint_fill(doc, arena, &rc, &fc, resources, gs, &path, false, base_ctm, surf, num_threads, depth);
            }
            if (pending_clip != 0) {
                bp_apply_pending_clip(gs, &path, pending_clip, surf->w, surf->h, num_threads);
                pending_clip = 0;
            }
            bp_path_reset(&path);
            break;
        case BP_OP1('S'):
            if (!bp_puntos_pendiente(&puntos) && pending_clip == 0) {
                bp_piezas_empezar(&puntos, gs, true, stag_n, stag_closed, stag_x, stag_y, &rbatch, &path, surf);
            }
            if (stag_n == 0 && rbatch.len > 0 && path.pt_len == 0 && pending_clip == 0 &&
                gs->stroke_cs != BP_CS_PATTERN &&
#ifdef KRIPTA_K42 /* K42 */
                (gs->stroke_alpha <= 1e-7f || bp_k42_paint_stroke(&rbatch, gs, surf, num_threads, depth))) {
#else /* K42 */
                (gs->stroke_alpha <= 1e-7f || bp_rect_batch_paint_stroke(&rbatch, gs, surf))) {
#endif /* K42 */
                rbatch.len = 0;
                rbatch.degenerados = 0;
                bp_path_sin_cajas(&path);
                break;
            }
            bp_rect_batch_flush_trazo(&rbatch, &path, pending_clip != 0 || gs->dash_len > 0);
            bp_path_asentar(&path);
            BP_FLUSH_STAG();
            bp_gstate suyo;
            const bp_gstate *const tg = pending_clip == 0 ? bp_raya_en_fino(gs, &path, &suyo) : gs;
            if (bp_puntos_pendiente(&puntos)) { /* el criterio de cierre, antes de que V4G o GU1 tomen el trazo */
                bp_punto_forma pf;
                bp_puntos_ante_trazo(&puntos, tg, &path, surf, &pf);
            }
            bool hecho = tg->stroke_alpha <= 1e-7f;
#if defined(KRIPTA_GU1)
            bp_bg1_lienzo *bg1 = hecho ? NULL : bp_bg1_activo(surf, depth);
            if (bg1) {
                if (tg != gs) { /* ya está cortada a su recorte: con él aplazado, a la lista sin él (bp_ld_ante) */
                    bg1->rec = NULL;
                    bg1->visto = gs->aplazado;
                }
                /* GU1: con el lienzo pendiente, el trazo que V4G aceptaría va al lienzo; si no, se vacía y sigue como sin él: en un
                 * formulario, que no guarda trazos, el primero puede empezar una serie de rectas (kripta_trazo_trama.inc). */
                hecho = (pending_clip == 0 && !tg->smask_dict && path.pt_len > 0 &&
                         tg->stroke_cs != BP_CS_PATTERN && bp_bg1_meter_trazo(bg1, tg, &path, surf)) ||
                        bp_trazo_nada(&puntos, tg, &path, surf) ||
                        (pending_clip == 0 && bp_ld_meter_linea(bg1, tg, &path, surf, num_threads, depth));
                if (!hecho) bp_bg1_vaciar(bg1, false);
            }
#endif
#if defined(KRIPTA_V4G)
            /* V4G: recta sin suavizar y sin recortes al lote; si no, K0 tras vaciarlo. */
            if (!hecho && !(!ko && pending_clip == 0 && !tg->smask_dict && path.pt_len > 0 &&
                            tg->stroke_cs != BP_CS_PATTERN && bp_v4_lote_meter(&v4l, tg, &path, surf))) {
                if (v4l.n > 0 && !bp_trazo_nada(&puntos, tg, &path, surf)) bp_v4_lote_vaciar(&v4l, surf, num_threads);
                bp_trazo_color(doc, arena, &rc, &fc, resources, tg, &path, &base_ctm, surf, num_threads, depth);
                if (otros) bp_capas_trazar(otros, tg, &path, num_threads);
            }
#else
            if (!hecho) bp_trazo_color(doc, arena, &rc, &fc, resources, tg, &path, &base_ctm, surf, num_threads, depth);
#endif
            if (pending_clip != 0) {
                bp_apply_pending_clip(gs, &path, pending_clip, surf->w, surf->h, num_threads);
                pending_clip = 0;
            }
            bp_path_reset(&path);
            break;

        /* ---- Hot GState Operators ---- */
        case BP_OP1('q'):
            bp_gs_q(gs_stack, &gs_top, niveles, &hondos, n_orden == q_orden + 1u);
            q_orden = n_orden;
            break;
        case BP_OP1('Q'):
            if (bp_gs_hondos_Q(&hondos, gs)) break;
            if (gs_top > 0 && !(bp_oc_activo(doc) && bp_oc_restaurar(gs_stack, &gs_top, surf))) {
                bp_rs_cerrar(gs);
                bp_gstate_clip_soltar(gs);
                gs_top--;
            }
            break;
        case BP_OP2('c', 'm'):
            if (n_ops >= 6) {
                bp_mat m = {
                    bp_op_num(ops, n_ops, n_ops - 6, 1.0),
                    bp_op_num(ops, n_ops, n_ops - 5, 0.0),
                    bp_op_num(ops, n_ops, n_ops - 4, 0.0),
                    bp_op_num(ops, n_ops, n_ops - 3, 1.0),
                    bp_op_num(ops, n_ops, n_ops - 2, 0.0),
                    bp_op_num(ops, n_ops, n_ops - 1, 0.0)
                };
                gs->ctm = bp_cm(m, gs->ctm);
            }
            break;
        case BP_OP1('w'): {
            double lw = bp_op_num(ops, n_ops, n_ops - 1, 1.0);
            gs->line_width = lw >= 0.0 ? lw : 0.0;
            break;
        }
        case BP_OP1('g'): {
            float g = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 1, 0.0), 0.0f, 1.0f);
            gs->fill_cs = BP_CS_GRAY;
            gs->fill_cs_obj = NULL;
            gs->fill_rgb[0] = gs->fill_rgb[1] = gs->fill_rgb[2] = g;
            break;
        }
        case BP_OP1('G'): {
            float g = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 1, 0.0), 0.0f, 1.0f);
            gs->stroke_cs = BP_CS_GRAY;
            gs->stroke_cs_obj = NULL;
            gs->stroke_rgb[0] = gs->stroke_rgb[1] = gs->stroke_rgb[2] = g;
            break;
        }
        case BP_OP2('r', 'g'):
            if (n_ops >= 3) {
                gs->fill_cs = BP_CS_RGB;
                gs->fill_cs_obj = NULL;
                gs->fill_rgb[0] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 3, 0.0), 0.0f, 1.0f);
                gs->fill_rgb[1] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 2, 0.0), 0.0f, 1.0f);
                gs->fill_rgb[2] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 1, 0.0), 0.0f, 1.0f);
            }
            break;
        case BP_OP2('R', 'G'):
            if (n_ops >= 3) {
                gs->stroke_cs = BP_CS_RGB;
                gs->stroke_cs_obj = NULL;
                gs->stroke_rgb[0] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 3, 0.0), 0.0f, 1.0f);
                gs->stroke_rgb[1] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 2, 0.0), 0.0f, 1.0f);
                gs->stroke_rgb[2] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 1, 0.0), 0.0f, 1.0f);
            }
            break;
        case BP_OP2('c', 's'):
        case BP_OP2('C', 'S'):
            if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) {
                bp_cs_operador(doc, arena, &rc, &fc, resources, bp_op_name(&tb, &ops[n_ops - 1]),
                               op_code == BP_OP2('C', 'S'), gs);
            }
            break;
        case BP_OP2('s', 'c'):
        case BP_OP3('s', 'c', 'n'):
            if (gs->fill_cs == BP_CS_RGB && n_ops >= 3 && ops[n_ops - 1].kind == TOK_NUM) {
                gs->fill_rgb[0] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 3, 0.0), 0.0f, 1.0f);
                gs->fill_rgb[1] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 2, 0.0), 0.0f, 1.0f);
                gs->fill_rgb[2] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 1, 0.0), 0.0f, 1.0f);
            } else if (gs->fill_cs == BP_CS_GRAY && n_ops >= 1 && ops[n_ops - 1].kind == TOK_NUM) {
                float gv = bp_clampf((float)ops[n_ops - 1].u.num, 0.0f, 1.0f);
                gs->fill_rgb[0] = gs->fill_rgb[1] = gs->fill_rgb[2] = gv;
            } else if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) {
                snprintf(gs->fill_pat_name, sizeof(gs->fill_pat_name), "%s", bp_op_name(&tb, &ops[n_ops - 1]));
                gs->pat_res = NULL;
                double comps[BP_MAX_OPS];
                for (int k = 0; k < n_ops - 1; k++) comps[k] = bp_op_num(ops, n_ops, k, 0.0);
                bp_eval_color_incoloro(doc, arena, &fc, gs->fill_cs, gs->fill_cs_obj, comps, n_ops - 1, gs->fill_rgb);
            } else {
                double comps[BP_CS_TINTAS];
                int nc = 0;
                for (int k = 0; k < n_ops && nc < BP_CS_TINTAS; k++) {
                    if (ops[k].kind == TOK_NUM) comps[nc++] = ops[k].u.num;
                }
                bp_eval_color(doc, arena, &fc, gs->fill_cs, gs->fill_cs_obj, comps, nc, gs->fill_rgb);
            }
            break;
        case BP_OP2('S', 'C'):
        case BP_OP3('S', 'C', 'N'):
            if (gs->stroke_cs == BP_CS_RGB && n_ops >= 3 && ops[n_ops - 1].kind == TOK_NUM) {
                gs->stroke_rgb[0] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 3, 0.0), 0.0f, 1.0f);
                gs->stroke_rgb[1] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 2, 0.0), 0.0f, 1.0f);
                gs->stroke_rgb[2] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 1, 0.0), 0.0f, 1.0f);
            } else if (gs->stroke_cs == BP_CS_GRAY && n_ops >= 1 && ops[n_ops - 1].kind == TOK_NUM) {
                float gv = bp_clampf((float)ops[n_ops - 1].u.num, 0.0f, 1.0f);
                gs->stroke_rgb[0] = gs->stroke_rgb[1] = gs->stroke_rgb[2] = gv;
            } else if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) {
                snprintf(gs->stroke_pat_name, sizeof(gs->stroke_pat_name), "%s", bp_op_name(&tb, &ops[n_ops - 1]));
                gs->trz_res = NULL;
                double comps[BP_MAX_OPS];
                for (int k = 0; k < n_ops - 1; k++) comps[k] = bp_op_num(ops, n_ops, k, 0.0);
                bp_eval_color_incoloro(doc, arena, &fc, gs->stroke_cs, gs->stroke_cs_obj, comps, n_ops - 1, gs->stroke_rgb);
            } else {
                double comps[BP_CS_TINTAS];
                int nc = 0;
                for (int k = 0; k < n_ops && nc < BP_CS_TINTAS; k++) {
                    if (ops[k].kind == TOK_NUM) comps[nc++] = ops[k].u.num;
                }
                bp_eval_color(doc, arena, &fc, gs->stroke_cs, gs->stroke_cs_obj, comps, nc, gs->stroke_rgb);
            }
            break;

        /* ---- Hot Text Operators ---- */
        case BP_OP2('B', 'T'):
            gs->tm = bp_mat_identity();
            gs->tlm = bp_mat_identity();
            bp_tk_objeto(tk, !gs->tk_no && !ko);
            bp_tk_vendra(tk, gs, doc, arena, &rc, resources, p, end);
            break;
        case BP_OP2('E', 'T'):
            bp_tk_objeto(tk, false);
            bp_kf_fin_texto(gs, surf, num_threads); /* recorte de texto pendiente (Tr 4..7) */
            break;
        case BP_OP2('T', 'd'):
            if (n_ops >= 2) {
                gs->tlm = bp_td(bp_op_num(ops, n_ops, n_ops - 2, 0.0), bp_op_num(ops, n_ops, n_ops - 1, 0.0), gs->tlm);
                gs->tm = gs->tlm;
            }
            break;
        case BP_OP2('T', 'f'):
            if (n_ops >= 2 && ops[n_ops - 2].kind == TOK_NAME) {
                const char *fname = bp_op_name(&tb, &ops[n_ops - 2]);
                gs->font_size = bp_op_num(ops, n_ops, n_ops - 1, 12.0);
                if (gs->font_res_dict != resources || strcmp(gs->font_name, fname) != 0) {
                    bp_kf_nombre(gs->font_name, fname);
                    gs->font_res_dict = resources;
                    bp_val *fdict = bp_res_lookup(&rc, doc, arena, resources, "Font", fname);
                    bp_t3_tf(doc, arena, gs, fdict, resources, depth);
                }
            }
            break;
        case BP_OP2('T', 'm'):
            if (n_ops >= 6) {
                bp_mat t = {
                    bp_op_num(ops, n_ops, n_ops - 6, 1.0),
                    bp_op_num(ops, n_ops, n_ops - 5, 0.0),
                    bp_op_num(ops, n_ops, n_ops - 4, 0.0),
                    bp_op_num(ops, n_ops, n_ops - 3, 1.0),
                    bp_op_num(ops, n_ops, n_ops - 2, 0.0),
                    bp_op_num(ops, n_ops, n_ops - 1, 0.0)
                };
                gs->tm = t;
                gs->tlm = t;
            }
            break;
        case BP_OP2('T', 'j'):
        case BP_OP2('T', 'J'):
            if (bp_text_is_subpixel(gs)) {
                bool sigue_et = bp_next_op_is_ET_cr(&p, &end, cr);
                BP_TOPES();
                if (sigue_et) break;
            }
            if (bp_tk_mira(tk, gs, true, true) && !tk->vivo) { /* con una sola cadena no hay qué pisar */
                int cadenas = 1;
                if (op_code == BP_OP2('T', 'J') && n_ops >= 1 && ops[n_ops - 1].kind == TOK_ARRAY) {
                    cadenas = 0;
                    for (size_t k = 0; k < ops[n_ops - 1].u.arr.count; k++) cadenas += tb.arr_buf[ops[n_ops - 1].u.arr.start + k].kind == TOK_STR;
                }
                if (cadenas < 2) {
                    tk->sola = bp_next_op_is_ET_cr(&p, &end, cr);
                    BP_TOPES();
                }
            }
            if (op_code == BP_OP2('T', 'j') && n_ops >= 1 && ops[n_ops - 1].kind == TOK_STR) {
                const bp_relleno_ctx rel = {arena, &rc, &fc, resources, base_ctm, num_threads};
                bp_draw_text_bytes(doc, gs, &rel,
                                   tb.str_buf + ops[n_ops - 1].u.str.off,
                                   ops[n_ops - 1].u.str.len, surf, depth);
            } else if (op_code == BP_OP2('T', 'J') && n_ops >= 1 && ops[n_ops - 1].kind == TOK_ARRAY) {
                size_t st = ops[n_ops - 1].u.arr.start;
                size_t cnt = ops[n_ops - 1].u.arr.count;
                const bp_relleno_ctx rel = {arena, &rc, &fc, resources, base_ctm, num_threads};
                for (size_t k = 0; k < cnt; k++) {
                    bp_op_val *it = &tb.arr_buf[st + k];
                    if (it->kind == TOK_STR) {
                        bp_draw_text_bytes(doc, gs, &rel,
                                           tb.str_buf + it->u.str.off,
                                           it->u.str.len, surf, depth);
                    } else if (it->kind == TOK_NUM) {
                        double tx = -(it->u.num / 1000.0) * gs->font_size * (gs->h_scale / 100.0);
                        bp_mat m_adv = {1.0, 0.0, 0.0, 1.0, tx, 0.0};
                        if (bp_kf_vertical(doc, gs)) { /* en escritura vertical el ajuste va en y */
                            m_adv.e = 0.0;
                            m_adv.f = -(it->u.num / 1000.0) * gs->font_size;
                        }
                        gs->tm = bp_mat_mul(m_adv, gs->tm);
                    }
                }
            }
            break;
        case BP_OP2('B', 'I'):
            if (rbatch.len > 0) bp_rect_batch_flush_to_path(&rbatch, &path);
            BP_FLUSH_STAG();
            bp_inline_image_op(doc, arena, &rc, &fc, resources, gs, surf, num_threads, depth, base_ctm, &saldo_inl, &p, &end, cr);
            BP_TOPES();
            break;
        case BP_OP3('B', 'M', 'C'): case BP_OP3('B', 'D', 'C'): case BP_OP3('E', 'M', 'C'):
            if (!bp_oc_activo(doc)) { /* sin capas, bp_exec_cold_op no hace nada con ellas, y puede haber millones */
                if (rbatch.len > 0) bp_rect_batch_antes_op(&rbatch, &path, op_code, gs, pending_clip, stag_n);
                BP_FLUSH_STAG();
                break;
            }
            /* fallthrough */
        default:
            if (op_code == BP_OP2('f', '*') && !bp_puntos_pendiente(&puntos) && pending_clip == 0) {
                bp_piezas_empezar(&puntos, gs, false, stag_n, stag_closed, stag_x, stag_y, &rbatch, &path, surf);
            }
            if (op_code == BP_OP2('f', '*') && bp_rellenar_par_impar(&rbatch, &path, gs, surf, pending_clip, stag_n, num_threads, depth)) break;
            if (rbatch.len > 0) bp_rect_batch_antes_op(&rbatch, &path, op_code, gs, pending_clip, stag_n);
            BP_FLUSH_STAG();
            mascara = bp_exec_cold_op(doc, arena, &rc, &fc, resources, base_ctm, surf,
                                         num_threads, depth, gs_stack, &gs_top,
                                         &path, &pending_clip, ops, n_ops, &tb, op_code);
            if (ko && op_code == BP_OP2('D', 'o') && n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME)
                bp_ko_silueta(ko, &rc, resources, base_ctm, gs_stack, &gs_top, &path, &pending_clip, ops, n_ops, &tb);
            break;
        }
        if (ko_grupo) {
            surf = ko_grupo;
            if (!bp_ko_componer(ko, &gs_stack[gs_top], resources, mascara)) break;
        }

        n_ops = 0;
        if (tb.str_len || tb.arr_len) bp_tok_buf_reset(&tb);
    }

#undef BP_FLUSH_STAG
    jt->que = 0u;
    bp_rs_cerrar(gs_stack);
    bp_rs_tls = suaves_prev;
    bp_rs_liberar(&suaves);
    bp_puntos_liberar(&puntos); /* compone la racha abierta */
    bp_puntos_tls = puntos_prev;
    if (bp_ld_toca_volver(&ld_marco, true)) BP_LD_VOLVER();
#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
    /* BG1: final del contenido de la página: fondo, operaciones guardadas y conversión. El de un lienzo hijo
     * sigue pendiente: lo pinta su padre (bp_ld_capturar_grupo). */
    {
        bp_bg1_lienzo *bg1 = bp_bg1_activo(surf, depth);
        if (bg1 && !bg1->hijo && !sitio && !bg1->sigue) bp_bg1_vaciar(bg1, true);
    }
#endif
    bp_ld_marco_tls = ld_marco_prev;
#if defined(KRIPTA_V4G)
    bp_v4_lote_vaciar(&v4l, surf, num_threads);
    bp_v4_lote_liberar(&v4l);
#endif

#if defined(KRIPTA_C1)
    /* C1: final del contenido: se ejecuta lo guardado antes de liberar las máscaras. */
    bp_c1_cerrar_ctx(&c1x);
    bp_c1_tls = c1_prev;
#endif
    bp_en_pagina = en_pagina_antes;
    bp_gs_hondos_liberar(&hondos);
    if (bp_mc.oc_mc != 0 && bp_mc.oc_nivel <= gs_top) bp_oc_destapar(&gs_stack[bp_mc.oc_nivel]);
    while (gs_top >= 0) {
        bp_gstate_clip_soltar(&gs_stack[gs_top]);
        gs_top--;
    }
    free(gs_grande);
    if (!mascaras_prev) bp_mascaras_liberar(&mascaras);
    bp_mascaras_tls = mascaras_prev;

    bp_mc_salir(mc_prev);
    bp_kf_recorte_volver(recorte_fuera);
    bp_tk_volver(tk_fuera);

    if (la_mem) bp_la_soltar(la_mem, la_cola.n);
    if (la_van) __atomic_add_fetch(&doc->leidas_antes, la_van, __ATOMIC_RELAXED);
    bp_func_cache_destroy(&fc);
    free(rbatch.rects);
    free(rbatch.rects16);
    free(rbatch.recorridos);
    free(rbatch.deg);
    bp_path_free(&path);
    bp_tok_buf_free(&tb);
    return 0;
}

static int bp_exec_content_stream_impl(bp_doc *doc, bp_arena *arena,
                                       bp_content_reader *cr,
                                       const uint8_t *stream_data, size_t stream_len,
                                       const bp_val *resources, bp_mat base_ctm,
                                       bp_surface *surf, int num_threads, int depth) {
    bp_contenido suyo = {.res = resources, .datos = stream_data, .n = stream_len, .cr = cr}, *const fuera = bp_contenido_tls;
    bp_contenido_tls = &suyo;
    bp_vt_quieto.veces = 0;
    const int r = bp_exec_contenido(doc, arena, cr, stream_data, stream_len, resources, base_ctm, surf, num_threads, depth);
    bp_contenido_tls = fuera;
    bp_vt_quieto.veces = 0;
    return r;
}

#include "fuentes/kripta_fuente_type3.inc" /* Type3 (procedencia: kret-pdf-engine arena-5f0974a) */
#include "patrones/kripta_patron_mosaico.inc" /* celdas de patrón de mosaico que el árbol de bp_mesh_pat.c no representa */
#include "contenido/kripta_anotaciones.inc" /* apariencias de anotaciones */

int bp_exec_content_stream(bp_doc *doc, bp_arena *arena,
                           const uint8_t *stream_data, size_t stream_len,
                           const bp_val *resources, bp_mat base_ctm,
                           bp_surface *surf, int num_threads, int depth) {
    return bp_exec_content_stream_impl(doc, arena, NULL, stream_data, stream_len,
                                       resources, base_ctm, surf, num_threads, depth);
}

/* ==================== Page Geometry & Contents Loader ==================== */

/* La caja visible de la página, en puntos y sin girar. */
static void bp_caja_visible(const bp_page_resolved *page, double *x0, double *y0, double *x1, double *y1) {
    const double *box = page->has_crop_box ? page->crop_box : page->media_box;
    *x0 = box[0] < box[2] ? box[0] : box[2];
    *y0 = box[1] < box[3] ? box[1] : box[3];
    *x1 = box[0] > box[2] ? box[0] : box[2];
    *y1 = box[1] > box[3] ? box[1] : box[3];
}

/* Matriz de los puntos de la página a un lienzo donde la página girada ocupa wpx × hpx (con ventana, la parte pedida). */
static bp_mat bp_page_ctm_medidas(const bp_page_resolved *page, double wpx, double hpx, const bp_render_opts *opts) {
    double x0, y0, x1, y1;
    bp_caja_visible(page, &x0, &y0, &x1, &y1);
    double bw = x1 - x0;
    double bh = y1 - y0;
    if (bw <= 1e-9) bw = 612.0;
    if (bh <= 1e-9) bh = 792.0;

    int rot = ((page->rotate % 360) + 360) % 360;
    bp_mat pdf_to_norm;
    if (rot == 90) {
        pdf_to_norm = (bp_mat){0.0, 1.0 / bw, 1.0 / bh, 0.0, -y0 / bh, -x0 / bw};
    } else if (rot == 180) {
        pdf_to_norm = (bp_mat){-1.0 / bw, 0.0, 0.0, 1.0 / bh, x1 / bw, -y0 / bh};
    } else if (rot == 270) {
        pdf_to_norm = (bp_mat){0.0, -1.0 / bw, -1.0 / bh, 0.0, y1 / bh, x1 / bw};
    } else {
        pdf_to_norm = (bp_mat){1.0 / bw, 0.0, 0.0, -1.0 / bh, -x0 / bw, y1 / bh};
    }

    double vx0 = 0.0, vy0 = 0.0, vx1 = 1.0, vy1 = 1.0;
    if (opts && opts->use_viewport && opts->vx1 > opts->vx0 && opts->vy1 > opts->vy0) {
        vx0 = opts->vx0;
        vy0 = opts->vy0;
        vx1 = opts->vx1;
        vy1 = opts->vy1;
    }
    double vw = vx1 - vx0;
    double vh = vy1 - vy0;
    bp_mat norm_to_px = {
        wpx / vw, 0.0,
        0.0, hpx / vh,
        -vx0 * wpx / vw, -vy0 * hpx / vh
    };
    return bp_mat_mul(pdf_to_norm, norm_to_px);
}

/* Matriz de los puntos de la página a una imagen de wpx × hpx píxeles. Si la imagen tiene la proporción de la página
 * salvo el redondeo a píxeles enteros (el lado menor, a menos de un píxel del que toca con la escala del mayor), la
 * escala es la misma en los dos ejes: la del lado mayor, y la página acaba a una fracción de píxel del borde derecho o
 * inferior. Estirarla para llenar esa fracción correría hasta medio píxel lo que está lejos del origen. Con otra
 * proporción, o con ventana, la página se ajusta a la imagen en cada eje, como se pide. */
static bp_mat bp_compute_page_ctm(const bp_page_resolved *page, double wpx, double hpx, const bp_render_opts *opts) {
    double x0, y0, x1, y1, mw = wpx, mh = hpx;
    bp_caja_visible(page, &x0, &y0, &x1, &y1);
    bool tumbada = page->rotate % 180 != 0;
    double pw = tumbada ? y1 - y0 : x1 - x0;
    double ph = tumbada ? x1 - x0 : y1 - y0;
    if (!(opts && opts->use_viewport) && pw > 1e-9 && ph > 1e-9) {
        double *menor = pw >= ph ? &mh : &mw;
        double justo = pw >= ph ? mw * ph / pw : mh * pw / ph;
        double resto = fabs(justo - *menor);
        if (resto > 1e-9 * *menor && resto < 1.0) *menor = justo;
    }
    return bp_page_ctm_medidas(page, mw, mh, opts);
}

/* Apunta la caja de la página para los recortes en serie (c1_abre_serie), y la superficie entera, de la que se pinta la ventana de
 * opts en w x h, desde la fila y. */
static void bp_patron_usos_pagina(const bp_page_resolved *page);
static void bp_c1_pagina_de(const bp_page_resolved *page, bp_mat m, const bp_render_opts *opts, int w, int h, int y) {
    bp_patron_usos_pagina(page);
    double vx = 0.0, vy = 0.0, tw = w, th = h;
    if (opts && opts->use_viewport && opts->vx1 > opts->vx0 && opts->vy1 > opts->vy0) {
        tw = w / (opts->vx1 - opts->vx0);
        th = h / (opts->vy1 - opts->vy0);
        vx = opts->vx0 * tw;
        vy = opts->vy0 * th;
    }
    vx = floor(vx + 0.5 + 1e-6); /* medio píxel, siempre hacia el mismo lado: todas las ventanas ven la página en el mismo sitio */
    vy = floor(vy + 0.5 + 1e-6);
    bp_c1_entera[0] = -vx;
    bp_c1_entera[1] = -vy - y;
    bp_c1_entera[2] = nearbyint(tw) - vx;
    bp_c1_entera[3] = nearbyint(th) - vy - y;
    bp_page_pedida[0] = tw;
    bp_page_pedida[1] = th;
    double x0, y0, x1, y1;
    bp_caja_visible(page, &x0, &y0, &x1, &y1);
    const double ax = BP_AFIN(m.a, x0, m.c, y0, m.e), ay = BP_AFIN(m.b, x0, m.d, y0, m.f);
    const double bx = BP_AFIN(m.a, x1, m.c, y1, m.e), by = BP_AFIN(m.b, x1, m.d, y1, m.f);
    bp_c1_pagina[0] = ax < bx ? ax : bx;
    bp_c1_pagina[1] = ay < by ? ay : by;
    bp_c1_pagina[2] = ax < bx ? bx : ax;
    bp_c1_pagina[3] = ay < by ? by : ay;
}

/* La matriz de la página entera de la que es lo que se pinta, y en bp_page_lados, lo que mide con ella; 0 si no se puede. La cuenta de una
 * ventana no da justo el entero: a menos de 2^-10 píxeles, es él; si no, es una página de esa medida, y se deja en múltiplos de 2^-20 para que
 * dos ventanas de la misma digan lo mismo. Así queda también en bp_page_pedida. */
static bp_mat bp_page_entera(const bp_page_resolved *page) {
    double l[2];
    for (int k = 0; k < 2; k++) {
        l[k] = bp_page_pedida[k];
        const bool vale = bp_finito(l[k]) && l[k] > 0.5 && l[k] < 2e6;
        if (vale) l[k] = fabs(l[k] - rint(l[k])) < 0x1p-10 ? rint(l[k]) : rint(l[k] * 0x1p20) * 0x1p-20;
        if (!vale || l[k] < 1.0 || l[k] >= 1e6) {
            bp_page_lados[0] = bp_page_lados[1] = 0.0;
            return bp_mat_identity();
        }
        bp_page_pedida[k] = l[k];
    }
    const bp_mat m = bp_compute_page_ctm(page, l[0], l[1], NULL);
    double x0, y0, x1, y1;
    bp_caja_visible(page, &x0, &y0, &x1, &y1);
    bp_page_lados[0] = fabs(m.a) * (x1 - x0) + fabs(m.c) * (y1 - y0);
    bp_page_lados[1] = fabs(m.b) * (x1 - x0) + fabs(m.d) * (y1 - y0);
    return m;
}

/* La matriz con que empieza la ventana de la página page, que es m: la de la página entera, bit a bit en la escala, movida los píxeles
 * que toque. Si el último bit no es el mismo, una comparación justa cae al otro lado. m, si no son la misma escala. */
static bp_mat bp_vt_matriz(const bp_page_resolved *page, bp_mat m) {
    const double *e = bp_c1_entera, ancho = e[2] - e[0], alto = e[3] - e[1];
    if (bp_vt.w <= 0 || !(ancho >= 1.0 && ancho < 1e6 && alto >= 1.0 && alto < 1e6)) return m;
    bp_mat p = bp_compute_page_ctm(page, (int)ancho, (int)alto, NULL);
    bp_vt_base.pagina = p;
    p.e += e[0];
    p.f += e[1];
    if (!(fabs(p.a - m.a) + fabs(p.b - m.b) + fabs(p.c - m.c) + fabs(p.d - m.d) < 1e-9 && fabs(p.e - m.e) + fabs(p.f - m.f) < 1e-6)) return m;
    bp_vt_base.ventana = p;
    bp_vt_base.uso = 1;
    return p;
}

/* Los flujos de un contenido partido en varios, inflados a la vez, por tandas de los que van seguidos. De cada uno se aparta lo que da un
 * contenido corriente, y una tanda no aparta más de BP_UNIR_TODOS: eso es lo que puede ocupar esto por encima de leerlos de uno en uno.
 * Cada uno, con una cuenta a la que le queda lo apartado y leyendo solo lo que ya está leído (como kripta_imagen_adelantada.inc): lo que
 * cuesta se cobra al cogerlo, en orden. Si uno no sale así, o no cabría en lo que le queda a la página, se suelta lo adelantado y desde
 * él se leen como siempre. */
#define BP_UNIR_MIN   ((size_t)48 * 1024) /* bytes comprimidos en una tanda: con menos no compensa repartir */
#define BP_UNIR_MAX   64
#define BP_UNIR_POR   16u                 /* veces lo que ocupa: lo que se aparta para lo que da */
#define BP_UNIR_UNO   ((size_t)8 << 20)
#define BP_UNIR_TODOS ((size_t)32 << 20)
typedef struct bp_unir_trozo {
    uint8_t *d;
    size_t n, puede; /* puede: lo apartado; 0 si no se adelanta */
    bp_cuenta coste;
} bp_unir_trozo;
typedef struct bp_unir {
    bp_doc *doc;
    const bp_val **stms;
    int desde, hasta; /* la tanda */
    bp_unir_trozo t[BP_UNIR_MAX];
} bp_unir;

static void bp_unir_uno(void *arg, int i) {
    bp_unir *u = (bp_unir *)arg;
    bp_unir_trozo *t = &u->t[i];
    if (t->puede == 0) return;
    const int64_t desde = bp_dec_para(u->doc, (int64_t)t->puede);
    bp_cuenta cuenta = {.dec_pagina = desde}, *const antes = bp_cuenta_abrir(&cuenta);
    bp_arena arena;
    bp_arena_init(&arena, 4 * 1024);
    bp_leer_leido();
    t->d = bp_decode_contenido(u->doc, &arena, u->stms[u->desde + i], &t->n);
    t->coste.dec_pagina = cuenta.dec_pagina - desde;
    if (!bp_leer_todo() || t->coste.dec_pagina >= (int64_t)t->puede) {
        free(t->d);
        t->d = NULL;
    }
    bp_cuenta_abrir(antes);
    bp_arena_free(&arena);
}

/* Los de un solo filtro, Flate, escrito en el propio flujo: de los demás no se sabe cuánto pueden ocupar. */
static bool bp_unir_vale(const bp_val *stm) {
    const bp_val *f = stm->u.stream.en_memoria || !stm->u.stream.dict ? NULL : bp_dict_get(stm->u.stream.dict, "Filter");
    if (f && f->type == BP_VAL_ARRAY) f = f->u.arr.len == 1 ? f->u.arr.items[0] : NULL;
    return f && (bp_val_is_name(f, "FlateDecode") || bp_val_is_name(f, "Fl")) && stm->u.stream.data_len <= BP_UNIR_UNO;
}

static void bp_unir_tanda(bp_unir *u, int i, int n, int hilos) {
    size_t crudo = 0, todos = 0;
    int j = i, van = 0;
    for (; j < n && j - i < BP_UNIR_MAX; j++) {
        bp_unir_trozo *t = &u->t[j - i];
        memset(t, 0, sizeof(*t));
        if (!bp_unir_vale(u->stms[j])) continue;
        const size_t len = u->stms[j]->u.stream.data_len;
        const size_t puede = len * BP_UNIR_POR + 65536u < BP_UNIR_UNO ? len * BP_UNIR_POR + 65536u : BP_UNIR_UNO;
        if (todos + puede + len > BP_UNIR_TODOS) break;
        t->puede = puede;
        todos += puede + len;
        crudo += len;
        van++;
    }
    u->desde = i;
    u->hasta = j;
    if (van > 1 && crudo >= BP_UNIR_MIN) bp_p_repartir(bp_unir_uno, u, j - i, hilos < van ? hilos : van);
    else for (int k = 0; k < j - i; k++) u->t[k].puede = 0;
}

static void bp_unir_soltar(bp_unir *u) {
    for (int k = 0; u && k < u->hasta - u->desde; k++) free(u->t[k].d);
    free(u);
}

/* bp_decode_contenido, que en una ventana guarda lo que da para las siguientes. */
static uint8_t *bp_unir_leer(bp_doc *doc, bp_arena *arena, const bp_val *stm, size_t *n) {
    const unsigned faltas = bp_releido_faltas();
    uint8_t *d = bp_decode_contenido(doc, arena, stm, n);
    if (bp_vt_movida && faltas == bp_releido_faltas()) bp_releido_guardar(doc, stm, d, *n);
    return d;
}

static uint8_t *bp_unir_flujos(bp_doc *doc, bp_arena *arena, const bp_val **stms, int n_stms, int hilos, size_t *out_len) {
    *out_len = 0;
    if (n_stms == 1) {
        uint8_t *d = bp_vt_movida ? bp_releido_tomar(doc, stms[0], out_len) : NULL;
        return d ? d : bp_unir_leer(doc, arena, stms[0], out_len);
    }
    bp_unir *u = hilos > 1 && n_stms > 1 ? (bp_unir *)(calloc)(1, sizeof(*u)) : NULL;
    if (u) {
        u->doc = doc;
        u->stms = stms;
    }
    size_t total = 0, cap = 0;
    uint8_t *buf = NULL;
    for (int i = 0; i < n_stms; i++) {
        size_t clen = 0;
        uint8_t *const ya = bp_vt_movida && (!u || i >= u->hasta) ? bp_releido_tomar(doc, stms[i], &clen) : NULL;
        if (!ya && u && i >= u->hasta) bp_unir_tanda(u, i, n_stms, hilos);
        bp_unir_trozo *const t = !ya && u && u->t[i - u->desde].puede > 0 ? &u->t[i - u->desde] : NULL;
        uint8_t *chunk = NULL;
        if (ya) {
            chunk = ya;
        } else if (t && t->d && bp_dec_queda(doc, t->coste.dec_pagina)) {
            chunk = t->d;
            clen = t->n;
            t->d = NULL;
            bp_dec_cobrar(doc, &t->coste);
            if (bp_vt_movida) bp_releido_guardar(doc, stms[i], chunk, clen);
        } else {
            if (t) {
                bp_unir_soltar(u);
                u = NULL;
            }
            chunk = bp_unir_leer(doc, arena, stms[i], &clen);
        }
        if (!chunk || clen == 0) { free(chunk); continue; }
        size_t need = total + clen + 2u;
        if (need > cap) {
            size_t ncap = cap ? cap * 2 : 4096;
            while (ncap < need) ncap *= 2;
            uint8_t *nb = (uint8_t *)(realloc)(buf, ncap); /* si falla, aún no cuenta como falta */
            if (!nb) {
                bp_unir_soltar(u);
                u = NULL;
                nb = (uint8_t *)realloc(buf, ncap);
                if (!nb) { free(chunk); free(buf); return NULL; }
            }
            buf = nb;
            cap = ncap;
        }
        if (total > 0) buf[total++] = ' ';
        memcpy(buf + total, chunk, clen);
        total += clen;
        free(chunk);
    }
    bp_unir_soltar(u);
    *out_len = total;
    return buf;
}

static uint8_t *bp_load_page_contents(bp_doc *doc, bp_arena *arena, const bp_val *page_dict, size_t *out_len) {
    *out_len = 0;
    const bp_val *contents = bp_dict_get_resolved(doc, arena, page_dict, "Contents");
    if (!contents) return NULL;
    if (contents->type == BP_VAL_STREAM) return bp_unir_flujos(doc, arena, &contents, 1, 1, out_len);
    if (contents->type != BP_VAL_ARRAY || contents->u.arr.len <= 0) return NULL;
    const bp_val **stms = (const bp_val **)malloc((size_t)contents->u.arr.len * sizeof(*stms));
    if (!stms) return NULL;
    int n = 0;
    for (int i = 0; i < contents->u.arr.len; i++) {
        const bp_val *item = bp_resolve(doc, arena, contents->u.arr.items[i]);
        if (item && item->type == BP_VAL_STREAM) stms[n++] = item;
    }
    uint8_t *buf = bp_unir_flujos(doc, arena, stms, n, 1, out_len);
    free(stms);
    return buf;
}

#include "patrones/kripta_patron_usos.inc"

/* ==================== Float -> RGBA8888 Conversion ==================== */

typedef struct bp_conv_job {
    const float *src;
    uint8_t *dst;
    size_t start_px;
    size_t end_px;
} bp_conv_job;

/* Fuera de línea: integrada en bp_bg1_tub_franjas, la frena. */
static __attribute__((noinline)) void *bp_conv_worker(void *arg) {
    bp_conv_job *j = (bp_conv_job *)arg;
    const float *s = j->src + j->start_px * 4u;
    uint8_t *d = j->dst + j->start_px * 4u;
    size_t n = j->end_px - j->start_px;
    size_t i = bp_conv_bloques(s, d, n);
    s += i * 4u;
    d += i * 4u;
    for (; i < n; i++) {
        d[0] = bp_canal8(s[0]);
        d[1] = bp_canal8(s[1]);
        d[2] = bp_canal8(s[2]);
        d[3] = bp_canal8(s[3]);
        s += 4;
        d += 4;
    }
    return NULL;
}
BP_X86_VERSION(void *, bp_conv_worker, (void *arg), (arg))

#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
/* BG1: lo que graba la lista de dibujo (LD1) y la tubería por franjas del lienzo. */
#include "dibujo/kripta_lienzo_grabar.inc"
#include "dibujo/kripta_lienzo_lote.inc"
#include "dibujo/kripta_lienzo_aparte.inc" /* recortes que no se pueden apuntar */
#include "dibujo/kripta_lienzo_franjas.inc"
#endif

/* bp_pagina_papel de toda la superficie, repartida por filas; con salida, cada fila queda además convertida en ella. */
typedef struct bp_papel_job {
    const bp_surface *surf;
    const float *papel;
    uint8_t *salida;
} bp_papel_job;

static void bp_papel_fila(void *ctx, int y) {
    const bp_papel_job *j = (const bp_papel_job *)ctx;
    const size_t w = (size_t)j->surf->w, i0 = (size_t)y * w, i1 = i0 + w;
    bp_pagina_papel(j->surf->rgba, j->papel, i0, i1);
    if (j->salida) {
        bp_conv_job c = {j->surf->rgba, j->salida, i0, i1};
        BP_X86_FN(bp_conv_worker)(&c);
    }
}

#if defined(KRIPTA_P6)
static void bp_poner_papel(const bp_surface *surf, const float papel[4], uint8_t *salida, int num_threads) {
    bp_papel_job j = {surf, papel, salida};
    bp_p_repartir(bp_papel_fila, &j, surf->h, num_threads > 16 ? 16 : num_threads);
}

/* P6: el bp_conv_worker de K0 sobre los píxeles del trozo k. */
typedef struct bp_p_conv {
    const float *src;
    uint8_t *dst;
    size_t npx;
    int m;
} bp_p_conv;

static void bp_p_conv_trozo(void *ctx, int k) {
    const bp_p_conv *c = (const bp_p_conv *)ctx;
    size_t trozo = (c->npx + (size_t)c->m - 1u) / (size_t)c->m;
    size_t st = (size_t)k * trozo;
    if (st >= c->npx) return;
    size_t en = st + trozo > c->npx ? c->npx : st + trozo;
    bp_conv_job j = {c->src, c->dst, st, en};
    BP_X86_FN(bp_conv_worker)(&j);
}
#else
static void bp_poner_papel(const bp_surface *surf, const float papel[4], uint8_t *salida, int num_threads) {
    bp_papel_job j = {surf, papel, salida};
    (void)num_threads;
    for (int y = 0; y < surf->h; y++) bp_papel_fila(&j, y);
}
#endif

/* ==================== Parallel Content Stream Engine (Large FlateDecode) ==================== */

#if defined(KRIPTA_BAO_SLOTS)
/* las que pide la ventana de AO_TUB (KRIPTA_AO_VENT) */
#define BP_PBIN_MAX_SLOTS KRIPTA_BAO_SLOTS
#else
#define BP_PBIN_MAX_SLOTS 16
#endif

enum {
    BP_PBIN_NUMS       = 0,
    BP_PBIN_NAME       = 1,
    BP_PBIN_STR        = 2,
    BP_PBIN_STR_ARR    = 3,
    BP_PBIN_RAW_SEQ    = 4,
    BP_PBIN_POLY_FILL  = 5,
    BP_PBIN_TEXT_BLOCK = 6,
    BP_PBIN_CAJA       = 7, /* m l.. l h que es una caja de ejes: en nums, sus n_args vértices y, desde arg_off, la
                             * caja (x0 y0 x1 y1); en str_len, BP_CAJA_* */
    BP_PBIN_PUNTOS     = 8, /* kripta_puntos_paralelo.inc */
    BP_PBIN_PIEZAS     = 9  /* kripta_piezas_paralelo.inc */
};
enum { BP_PBIN_PUNTOS_CIERRA = 4 }; /* en n_args de BP_PBIN_PUNTOS: alguno acababa en s, que corta la serie de rectas */
#define BP_CAJA_HORARIA    1u /* recorrida en sentido horario en el espacio de usuario */
#define BP_CAJA_DEGENERADA 2u /* sus cuatro esquinas son el mismo punto */
#define BP_POLI_ABIERTO    1u /* en str_len de una BP_PBIN_POLY_FILL: escrita sin h */

typedef struct bp_pbin_cmd {
    uint32_t op_code;
    uint32_t arg_off;
    uint32_t str_off;
    uint16_t str_len;
    uint8_t  n_args; /* con BP_PBIN_STR y BP_PBIN_STR_ARR en Tj y TJ: 1 si lo que sigue es ET */
    uint8_t  kind;
} bp_pbin_cmd;

/* Cómo se ve el texto que solo se rellena (kripta_texto_adelantado.inc), sin bytes de relleno a medio escribir. */
typedef struct bp_texto_vista {
    const struct bp_kf_fuente *kf;
    bp_mat ctm;
    double tc, tw, th, subida;
    uint64_t pagina; /* la que dibuja (bp_cuenta.pagina) */
} bp_texto_vista;
/* Lo que comparten la repetición y quien adelanta texto. */
typedef struct bp_textos {
    pthread_mutex_t m;
    pthread_cond_t c;         /* la repetición espera una pieza */
    bool espera;
    bp_texto_vista v;         /* la que se supone, si hay */
    bool hay;
    bool no;                  /* no ha compensado: no se adelanta más */
    _Atomic int pendientes;   /* trozos con piezas por tomar */
    _Atomic bool abierto;     /* hay y no no, para mirarlo sin m */
    _Atomic size_t bytes;     /* de contornos de trozos sin repetir */
    size_t hechos, usados;    /* rótulos de los trozos ya repetidos (solo de la repetición) */
} bp_textos;

typedef struct bp_pbin_slot {
    bp_pbin_cmd *cmds;
    size_t cmds_len;
    size_t cmds_cap;
    double *nums;
    size_t nums_len;
    size_t nums_cap;
    const uint8_t *raw;
    size_t raw_len;
    size_t head_off;
    size_t tail_off;
    uint64_t global_off;
    bool active;
    bool ok;
    bool con_puntos;     /* hay órdenes BP_PBIN_PUNTOS */
    /* Lo que pintan los puntos vistos así (ao_adelantar) */
    float *centros;
    bp_punto_tramo *tramos;
    size_t adelanto_cap;
    bp_punto_tramo *pz_tramos; /* los de las piezas */
    size_t pz_len, pz_cap;
    int pz_salto, pz_saltar; /* bp_pbin_tras_pintar */
    bp_puntos_vista vista;
    bool anotado; /* bp_pbin_anotar */
    struct bp_poli_visto *polis; /* de atrás adelante */
    size_t polis_len, polis_cap;
    bp_mat ctm; /* con la que se han visto */
    bool con_rotulos; /* con anotado: tiene algún BP_PBIN_TEXT_BLOCK */
    struct bp_texto_pieza *piezas; /* su texto adelantado; piezas_n, piezas_de y piezas_curso, bajo bp_textos.m */
    size_t piezas_n, piezas_cap;
    size_t piezas_de;  /* la primera que no ha tomado nadie */
    int piezas_curso;  /* las que se están haciendo */
    uint64_t piezas_j; /* el número del trozo: van antes las del primero */
} bp_pbin_slot;

typedef struct bp_pbin_ctx {
    bp_doc *doc;
    bp_arena *arena;
    const bp_val *resources;
    bp_mat base_ctm;
    bp_surface *surf;
    int num_threads;
    int depth;

    bp_gstate gs_stack[BP_PAGINA_GSTATE]; /* el contexto se pide a cero: solo ocupa memoria lo que se usa */
    int gs_top;
    bp_gs_hondos hondos; /* los q que no caben en ella */
    bp_path path;
    bp_curvas curvas; /* de path */
    bp_rect_batch rbatch;
    double stag_x[16], stag_y[16];
    int stag_n;
    bool stag_closed;
    int pending_clip;

    bp_tok_buf tb;
    bp_res_cache rc;
    bp_func_cache fc;

    bp_pbin_slot slots[BP_PBIN_MAX_SLOTS];
    int n_slots;
    bool en_pagina; /* como bp_en_pagina */

    uint8_t *seam_buf;
    size_t seam_len;
    size_t seam_cap;
#if defined(KRIPTA_C1)
    bp_c1_ctx c1; /* C1: lote diferido de la página */
#endif
    bp_puntos_lote puntos; /* racha de puntos (kripta_puntos_racha.inc) */
    bp_v4_lote serie;      /* rectas seguidas que se pintan juntas (kripta_trazos_lote.inc) */
    bp_mascaras mascaras;  /* máscaras de recorte reutilizables (kripta_mascaras_recorte.inc) */
    bp_rs_marco suaves;    /* recortes con su cobertura (kripta_recorte_suave.inc) */
    bp_puntos_vista vista; /* cómo se veían los últimos que ha llevado a la racha bp_pbin_puntos */
    bool hay_vista;        /* la ha puesto el trozo que se reproduce */
    bool vista_firme;      /* AO_TUB: dos trozos seguidos han dejado la misma */
    bp_path ruta_texto;    /* bp_kf_ruta_tls */
    bp_textos textos;
    bp_inl_saldo saldo_inl;
} bp_pbin_ctx;

static inline bp_relleno_ctx bp_pbin_relleno(bp_pbin_ctx *ctx) {
    return (bp_relleno_ctx){ctx->arena, &ctx->rc, &ctx->fc, ctx->resources, ctx->base_ctm, ctx->num_threads};
}

static inline bool bp_pbin_ensure_cmd(bp_pbin_slot *s, size_t need) {
    if (s->cmds_len + need <= s->cmds_cap) return true;
    size_t ncap = s->cmds_cap ? s->cmds_cap * 2u : 65536u;
    while (ncap < s->cmds_len + need) ncap *= 2u;
    bp_pbin_cmd *nc = (bp_pbin_cmd *)realloc(s->cmds, ncap * sizeof(bp_pbin_cmd));
    if (!nc) return false;
    s->cmds = nc;
    s->cmds_cap = ncap;
    return true;
}

static inline bool bp_pbin_ensure_num(bp_pbin_slot *s, size_t need) {
    if (s->nums_len + need <= s->nums_cap) return true;
    size_t ncap = s->nums_cap ? s->nums_cap * 2u : 131072u;
    while (ncap < s->nums_len + need) ncap *= 2u;
    double *nn = (double *)realloc(s->nums, ncap * sizeof(double));
    if (!nn) return false;
    s->nums = nn;
    s->nums_cap = ncap;
    return true;
}

static bool bp_pbin_seam_reserve(bp_pbin_ctx *ctx, size_t need) {
    if (need <= ctx->seam_cap) return true;
    size_t ncap = ctx->seam_cap ? ctx->seam_cap * 2u : 4096u;
    while (ncap < need) ncap *= 2u;
    uint8_t *nb = (uint8_t *)realloc(ctx->seam_buf, ncap);
    if (!nb) return false;
    ctx->seam_buf = nb;
    ctx->seam_cap = ncap;
    return true;
}

static inline bool bp_pbin_is_non_op_word(const uint8_t *s, size_t n) {
    if (n == 4 && (memcmp(s, "true", 4) == 0 || memcmp(s, "null", 4) == 0)) return true;
    if (n == 5 && memcmp(s, "false", 5) == 0) return true;
    return false;
}

/* Tj y TJ miran qué operador les sigue (bp_next_op_is_ET), así que el contenido nunca se corta justo detrás. */
static inline bool bp_pbin_es_texto(uint8_t c0, uint8_t c1) {
    return c0 == 'T' && (c1 == 'j' || c1 == 'J');
}

/* Scan a raw PDF content slice to find the last clean top-level operator boundary
 * and determine whether the entire slice ended cleanly at top-level with no pending operands.
 * The point right after a text-showing operator is neither.
 * En *cola, los blancos y comentarios seguidos con los que acaba. */
typedef struct bp_pbin_cola {
    size_t ini;      /* dónde empiezan; len si no acaba así */
    bool comentario; /* hay alguno */
    bool abierto;    /* el último sigue más allá de len */
} bp_pbin_cola;

static size_t bp_pbin_scan_seam_cola(const uint8_t *buf, size_t len, bool *ended_clean, bp_pbin_cola *cola) {
    size_t p = 0;
    size_t last_safe = 0;
    int arr_depth = 0;
    int dict_depth = 0;
    bool saw_tok = false;
    bool last_was_op = false;
    bool clean = true;
    bp_pbin_cola racha = {0};
    bool sigue = false; /* la racha, detrás de un comentario */

    *cola = (bp_pbin_cola){.ini = len};
    while (p < len) {
        if (!sigue) racha = (bp_pbin_cola){.ini = p};
        sigue = false;
        while (p < len && (bp_cc[buf[p]] & BP_CC_WS)) p++;
        if (p >= len) { *cola = racha; break; }
        uint8_t c = buf[p];
        if (c == '%') {
            p++;
            while (p < len && buf[p] != '\n' && buf[p] != '\r') p++;
            racha.comentario = sigue = true;
            if (p < len) continue;
            racha.abierto = true;
            *cola = racha;
            clean = false;
            break;
        }
        if (c == ')' || c == '{' || c == '}' || (c == ']' && arr_depth == 0) ||
            (c == '>' && !(dict_depth > 0 && p + 1 < len && buf[p + 1] == '>'))) {
            p++; /* un cierre suelto no es nada, como en bp_next_token_cr */
            continue;
        }
        saw_tok = true;
        if (c == '(') {
            p++;
            int depth = 1;
            while (p < len && depth > 0) {
                uint8_t ch = buf[p++];
                if (ch == '\\') {
                    if (p >= len) { clean = false; goto done; }
                    p++;
                } else if (ch == '(') {
                    depth++;
                } else if (ch == ')') {
                    depth--;
                }
            }
            if (depth != 0) { clean = false; break; }
            last_was_op = false;
        } else if (c == '<') {
            if (p + 1 < len && buf[p + 1] == '<') {
                dict_depth++;
                p += 2;
                last_was_op = false;
            } else {
                p++;
                while (p < len && buf[p] != '>') p++;
                if (p >= len) { clean = false; break; }
                p++;
                last_was_op = false;
            }
        } else if (c == '>') {
            dict_depth--;
            p += 2;
            last_was_op = false;
        } else if (c == '[') {
            arr_depth++;
            p++;
            last_was_op = false;
        } else if (c == ']') {
            arr_depth--;
            p++;
            last_was_op = false;
        } else if (c == '/') {
            p++;
            while (p < len && !(bp_cc[buf[p]] & BP_CC_STOP)) p++;
            if (p >= len) { clean = false; break; }
            last_was_op = false;
        } else {
            size_t t0 = p;
            while (p < len && !(bp_cc[buf[p]] & BP_CC_STOP)) p++;
            if (p >= len) { clean = false; break; }
            size_t tn = p - t0;
            if ((bp_cc[buf[t0]] & BP_CC_NUM0) || bp_pbin_is_non_op_word(buf + t0, tn)) {
                last_was_op = false;
            } else if (tn == 2 && buf[t0] == 'B' && buf[t0 + 1] == 'I') {
                clean = false;
                break;
            } else if (arr_depth == 0 && dict_depth == 0 && !(tn == 2 && bp_pbin_es_texto(buf[t0], buf[t0 + 1]))) {
                last_was_op = true;
                last_safe = p;
            } else {
                last_was_op = false;
            }
        }
    }
done:
    *ended_clean = clean && arr_depth == 0 && dict_depth == 0 && (!saw_tok || last_was_op);
    return last_safe;
}

static inline size_t bp_pbin_scan_seam(const uint8_t *buf, size_t len, bool *ended_clean) {
    bp_pbin_cola cola;
    return bp_pbin_scan_seam_cola(buf, len, ended_clean, &cola);
}

static inline void bp_pbin_flush_stag(bp_pbin_ctx *ctx) {
    if (ctx->stag_n > 0) {
        bp_path_move(&ctx->path, ctx->stag_x[0], ctx->stag_y[0]);
        for (int k = 1; k < ctx->stag_n; k++) bp_path_line(&ctx->path, ctx->stag_x[k], ctx->stag_y[k]);
        if (ctx->stag_closed) bp_path_close(&ctx->path);
        ctx->stag_n = 0;
        ctx->stag_closed = false;
    }
}

static inline bool bp_pbin_sin_trayecto(const bp_pbin_ctx *ctx) {
    return ctx->rbatch.len == 0 && ctx->stag_n == 0 && ctx->path.pt_len == 0;
}

static inline void bp_pbin_c1_vaciar(bp_pbin_ctx *ctx);

/* Pinta la serie de rectas pendiente, si la hay: antes de cualquier otra pintura o de un operador que la corte. */
static inline void bp_pbin_serie_vaciar(bp_pbin_ctx *ctx) {
    if (ctx->serie.n > 0) bp_v4_lote_vaciar(&ctx->serie, ctx->surf, ctx->num_threads);
}

/* Con algo pendiente en la racha, antes de pintar con op lo construido: true si era una pieza y ya está en ella. */
static bool bp_pbin_pieza(bp_pbin_ctx *ctx, const bp_gstate *gs, uint32_t op) {
    bp_puntos_lote *l = &ctx->puntos;
    bp_pieza pz;
    if (!bp_op_de_pieza(op) || ctx->pending_clip != 0 ||
        !bp_pieza_al_pintar(l, gs, op == BP_OP1('S'), ctx->stag_n, ctx->stag_closed, ctx->stag_x, ctx->stag_y, &ctx->rbatch,
                            &ctx->path, ctx->surf, &pz)) {
        return false;
    }
    bp_pbin_serie_vaciar(ctx);
    bp_pbin_c1_vaciar(ctx);
    bp_pieza_meter(l, gs, &pz, ctx->surf);
    ctx->rbatch.len = ctx->rbatch.degenerados = 0;
    ctx->stag_n = 0;
    ctx->stag_closed = false;
    bp_path_reset(&ctx->path);
    return true;
}

/* Sin nada pendiente: lo que se va a pintar puede ser la primera pieza de una serie. */
static inline void bp_pbin_empezar(bp_pbin_ctx *ctx, const bp_gstate *gs, bool trazo) {
    if (bp_puntos_pendiente(&ctx->puntos) || ctx->pending_clip != 0) return;
    bp_piezas_empezar(&ctx->puntos, gs, trazo, ctx->stag_n, ctx->stag_closed, ctx->stag_x, ctx->stag_y, &ctx->rbatch,
                      &ctx->path, ctx->surf);
}

/* m, l, h y f del contenido por trozos, con los mismos pasos que el intérprete en serie. */
static inline void bp_pbin_m(bp_pbin_ctx *ctx, const bp_gstate *gs, double x, double y) {
    if (ctx->path.pt_len == 0 && ctx->stag_n == 0 &&
        (ctx->rbatch.len == 0 ||
         (fabs(gs->ctm.b) < 1e-12 && fabs(gs->ctm.c) < 1e-12 &&
          memcmp(&ctx->rbatch.ctm, &gs->ctm, sizeof(bp_mat)) == 0))) {
        ctx->stag_x[0] = x;
        ctx->stag_y[0] = y;
        ctx->stag_n = 1;
        ctx->stag_closed = false;
        return;
    }
    if (ctx->rbatch.len > 0) bp_rect_batch_flush_to_path(&ctx->rbatch, &ctx->path);
    bp_pbin_flush_stag(ctx);
    bp_path_move(&ctx->path, x, y);
}

static inline void bp_pbin_l(bp_pbin_ctx *ctx, double x, double y) {
    if (ctx->stag_n > 0 && ctx->stag_n < 16 && !ctx->stag_closed && ctx->path.pt_len == 0) {
        ctx->stag_x[ctx->stag_n] = x;
        ctx->stag_y[ctx->stag_n] = y;
        ctx->stag_n++;
        return;
    }
    if (ctx->rbatch.len > 0) bp_rect_batch_flush_to_path(&ctx->rbatch, &ctx->path);
    bp_pbin_flush_stag(ctx);
    bp_path_line(&ctx->path, x, y);
}

/* Subtrayecto cerrado que es la caja de ejes [ux0, ux1] x [uy0, uy1] y empieza en (px, py): al lote de rectángulos. admitida: ya se ha
 * comprobado que el lote la admite. */
static inline void bp_pbin_caja(bp_pbin_ctx *ctx, const bp_gstate *gs, double ux0, double uy0, double ux1, double uy1,
                                int recorrido, bool degenerada, bool admitida, double px, double py) {
    double dx0 = gs->ctm.a * ux0 + gs->ctm.e;
    double dx1 = gs->ctm.a * ux1 + gs->ctm.e;
    double dy0 = gs->ctm.d * uy0 + gs->ctm.f;
    double dy1 = gs->ctm.d * uy1 + gs->ctm.f;
    if (dx0 > dx1) { double t = dx0; dx0 = dx1; dx1 = t; }
    if (dy0 > dy1) { double t = dy0; dy0 = dy1; dy1 = t; }
    double pad = gs->line_width * bp_mat_scale(gs->ctm) * 2.0 + 4.0;
    if (pad < 8.0) pad = 8.0;
    if (bp_caja_sin_ver(&ctx->path, ctx->surf, dx0, dy0, dx1, dy1, pad, (const double[4]){ux0, uy0, ux1, uy1}, recorrido)) {
        bp_caja_fuera(&ctx->rbatch, &ctx->path, dx0, dy0, dx1, dy1, pad, recorrido);
        bp_caja_oculta(&ctx->path, &ctx->rbatch, px, py);
        return;
    }
    if (admitida || bp_rect_batch_admite(&ctx->rbatch, &gs->ctm)) {
        bp_rect_batch_exacta(&ctx->rbatch, &ctx->path, ux0, uy0, ux1 - ux0, uy1 - uy0, px, py);
        bp_rect_batch_push(&ctx->rbatch, dx0, dy0, dx1, dy1, recorrido,
                           degenerada ? (const double[2]){ux0, uy0} : NULL);
        bp_caja_al_lote(&ctx->path, &ctx->rbatch, px, py);
        return;
    }
    bp_rect_batch_flush_to_path(&ctx->rbatch, &ctx->path);
    bp_path_caja(&ctx->path, ux0, uy0, ux1, uy1, recorrido);
    bp_path_sigue_en(&ctx->path, px, py);
}

static void bp_pbin_h(bp_pbin_ctx *ctx, const bp_gstate *gs) {
    double *x = ctx->stag_x, *y = ctx->stag_y;
    const double px = ctx->stag_n ? x[0] : 0.0, py = ctx->stag_n ? y[0] : 0.0; /* A2 puede quitar el primer vértice */
    if (!ctx->stag_closed && ctx->path.pt_len == 0 && fabs(gs->ctm.b) < 1e-12 && fabs(gs->ctm.c) < 1e-12) {
#if defined(KRIPTA_A2)
        /* A2: vértices colineales de un rectángulo de ejes fuera; queda el de 4 vértices de K0. */
        if (ctx->stag_n > 4 && (gs->dash_len <= 0 || !a2_empieza_en_lado(x, y, ctx->stag_n)) &&
            a2_rect_colineal(x, y, ctx->stag_n, x, y)) ctx->stag_n = 4;
#endif
        if (ctx->stag_n == 4 && bp_cuatro_de_ejes(x, y)) {
            ctx->stag_n = 0;
            bp_pbin_caja(ctx, gs, x[0] < x[2] ? x[0] : x[2], y[0] < y[2] ? y[0] : y[2], x[0] > x[2] ? x[0] : x[2],
                         y[0] > y[2] ? y[0] : y[2], bp_recorrido_cuadrilatero(gs, x, y), bp_cuatro_iguales(x, y), false, px, py);
            return;
        }
    }
    if (ctx->stag_n >= 3 && !ctx->stag_closed && ctx->path.pt_len == 0 && ctx->rbatch.len == 0) {
        ctx->stag_closed = true;
        return;
    }
    if (ctx->rbatch.len > 0) bp_rect_batch_flush_to_path(&ctx->rbatch, &ctx->path);
    bp_pbin_flush_stag(ctx);
    bp_path_close(&ctx->path);
}

static void bp_pbin_f(bp_pbin_ctx *ctx, bp_gstate *gs) {
    bp_pbin_empezar(ctx, gs, false);
    if (ctx->stag_n == 0 && ctx->rbatch.len > 0 && ctx->path.pt_len == 0 && ctx->pending_clip == 0 &&
        (bp_cajas_de_orilla(&ctx->rbatch, &ctx->path, gs, ctx->surf, false, 0, ctx->depth) ||
         (!ctx->rbatch.mixto && (gs->fill_alpha <= 1e-7f || bp_rellenar_cajas(&ctx->rbatch, gs, ctx->surf, false, 0, ctx->depth))))) {
        ctx->rbatch.len = 0;
        ctx->rbatch.degenerados = 0;
        bp_path_sin_cajas(&ctx->path);
        return;
    }
    if (ctx->stag_n >= 3 && ctx->path.pt_len == 0 && ctx->path.faltan_cajas == 0 && ctx->rbatch.len == 0 && ctx->pending_clip == 0 &&
        !gs->smask_dict && gs->fill_cs != BP_CS_PATTERN) {
        if (gs->fill_alpha <= 1e-7f) {
            ctx->stag_n = 0;
            ctx->stag_closed = false;
            ctx->path.falta = false;
            return;
        }
        double dx[16], dy[16];
        double minx, miny, maxx, maxy;
        BP_X86_FN(bp_poli_px)(&gs->ctm, ctx->stag_x, ctx->stag_y, 1, ctx->stag_n, false, dx, dy, &minx, &miny, &maxx, &maxy);
        const bool fuera = maxx <= 0.0 || minx >= (double)ctx->surf->w || maxy <= 0.0 || miny >= (double)ctx->surf->h;
        if (fuera && !bp_c1_en_la_orilla(minx, miny, maxx, maxy)) {
            bp_poli_sin_ver(gs, ctx->surf, ctx->depth, minx, miny, maxx, maxy);
            ctx->stag_n = 0;
            ctx->stag_closed = false;
            ctx->path.falta = false;
            return;
        }
        if (!fuera && maxx - minx <= 1.2 && maxy - miny <= 1.2) {
            double area2 = 0.0;
            for (int k = 0; k < ctx->stag_n; k++) {
                int j = (k + 1 == ctx->stag_n) ? 0 : (k + 1);
                area2 += dx[k] * dy[j] - dx[j] * dy[k];
            }
            double area = 0.5 * fabs(area2);
            int ix = (int)floor(0.5 * (minx + maxx));
            int iy = (int)floor(0.5 * (miny + maxy));
            if (ix >= 0 && ix < ctx->surf->w && iy >= 0 && iy < ctx->surf->h) {
                int idx = iy * ctx->surf->w + ix;
                if (!gs->clip_mask || gs->clip_mask[idx]) {
                    float cov = (float)(area > 1.0 ? 1.0 : area);
                    if (cov > 1e-6f) {
#ifdef KRIPTA_A70 /* A70 */
                        if (a70_tls) {
                            a70_pix(a70_tls, idx, gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2],
                                    gs->fill_alpha * cov, gs->bm);
                        } else
#endif /* A70 */
                        bp_composite_pixel(ctx->surf, idx,
                                           gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2],
                                           gs->fill_alpha * cov, gs->bm);
                    }
                }
            }
            ctx->stag_n = 0;
            ctx->stag_closed = false;
            ctx->path.falta = false;
            return;
        }
    }
    if (ctx->rbatch.len > 0) bp_rect_batch_flush_to_path(&ctx->rbatch, &ctx->path);
    bp_pbin_flush_stag(ctx);
    if (gs->fill_alpha > 1e-7f || gs->fill_cs == BP_CS_PATTERN) {
        bp_jt_rellenar(ctx->pending_clip);
        bp_paint_fill(ctx->doc, ctx->arena, &ctx->rc, &ctx->fc, ctx->resources, gs,
                      &ctx->path, false, ctx->base_ctm, ctx->surf, ctx->num_threads, ctx->depth);
    }
    if (ctx->pending_clip != 0) {
        bp_apply_pending_clip(gs, &ctx->path, ctx->pending_clip, ctx->surf->w, ctx->surf->h, ctx->num_threads);
        ctx->pending_clip = 0;
    }
    bp_path_reset(&ctx->path);
}

/* true si el trazo construido ha quedado en la serie pendiente, con las condiciones del intérprete general. */
static inline bool bp_pbin_en_serie(bp_pbin_ctx *ctx, const bp_gstate *gs) {
    if (ctx->pending_clip != 0 || gs->smask_dict || ctx->path.pt_len == 0 || gs->stroke_cs == BP_CS_PATTERN) return false;
    if (!bp_v4_lote_serie(&ctx->serie, gs, &ctx->path, ctx->surf, ctx->num_threads)) return false;
    bp_punto_forma pf;
    bp_puntos_ante_trazo(&ctx->puntos, gs, &ctx->path, ctx->surf, &pf); /* cierra la racha */
    return true;
}

/* `S`, fuera del lote de rectángulos: traza lo construido y aplica el recorte pendiente. */
static void bp_pbin_trazar(bp_pbin_ctx *ctx) {
    bp_gstate *gs = &ctx->gs_stack[ctx->gs_top];
    bp_rect_batch_flush_trazo(&ctx->rbatch, &ctx->path, ctx->pending_clip != 0 || gs->dash_len > 0);
    bp_pbin_flush_stag(ctx);
    bp_path_asentar(&ctx->path);
    bp_gstate suyo;
    const bp_gstate *const tg = ctx->pending_clip == 0 ? bp_raya_en_fino(gs, &ctx->path, &suyo) : gs;
    if (tg->stroke_alpha > 1e-7f && !bp_pbin_en_serie(ctx, tg)) {
        if (ctx->serie.n > 0 && !bp_trazo_nada(&ctx->puntos, tg, &ctx->path, ctx->surf)) bp_pbin_serie_vaciar(ctx);
        if (ctx->pending_clip == 0) bp_ruta_suelta = &ctx->path; /* con W o W*, aún hay que recortar con ella */
        bp_trazo_color(ctx->doc, ctx->arena, &ctx->rc, &ctx->fc, ctx->resources, tg,
                       &ctx->path, &ctx->base_ctm, ctx->surf, ctx->num_threads, ctx->depth);
        bp_ruta_suelta = NULL;
    }
    if (ctx->pending_clip != 0) {
        bp_apply_pending_clip(gs, &ctx->path, ctx->pending_clip, ctx->surf->w, ctx->surf->h, ctx->num_threads);
        ctx->pending_clip = 0;
    }
    bp_path_reset(&ctx->path);
}

/* Execute a single parsed operator (used for seams and fallback/raw slices). The bytes up to vista tell what follows
 * it; they may go past end, where the slice stops. */
static void bp_pbin_exec_one_op(bp_pbin_ctx *ctx, uint32_t op_code,
                                const bp_op_val *ops, int n_ops,
                                const uint8_t **pp, const uint8_t *end, const uint8_t *vista) {
    bp_tiras_op(&ctx->fc.tiras, op_code);
    bp_tk_orden(&bp_tk_tls, op_code);
    if (bp_mc.tapa && (op_code = bp_oc_op(op_code)) == 0) return;
    if (ctx->path.oculta && bp_oculta_antes_op(&ctx->path, &ctx->rbatch, ctx->stag_n, op_code)) return;
    bp_gstate *gs = &ctx->gs_stack[ctx->gs_top];
#if defined(KRIPTA_A2)
    /* A2 (kripta_path_normalizar.inc): una Bézier recta es exactamente `x3 y3 l`. */
    if (a2_es_curva(op_code)) {
        double a2x, a2y;
        if (a2_punto_actual(ctx->stag_n, ctx->stag_closed, ctx->stag_x, ctx->stag_y, ctx->rbatch.len, &ctx->path, &a2x, &a2y) &&
        a2_curva_recta_ops(op_code, ops, n_ops, a2x, a2y)) {
        op_code = BP_OP1('l');
        }
    }
#endif
    if (ctx->serie.n > 0 && (bp_v4_lote_recorte(&ctx->serie, gs, op_code) ||
                             bp_op_corta(op_code, bp_rect_batch_sin_puntos(&ctx->rbatch)))) bp_pbin_serie_vaciar(ctx);
    if (bp_jt.que != 0u) bp_jt_orden(&bp_jt, ctx->doc, op_code, ctx->gs_stack, ctx->gs_top, ctx->pending_clip == 0);
    if (bp_puntos_pendiente(&ctx->puntos) && bp_pbin_pieza(ctx, gs, op_code)) {
        bp_jt.que = 0u;
        return;
    }
    bp_puntos_antes_op(&ctx->puntos, op_code, &ctx->rbatch, bp_pbin_sin_trayecto(ctx), gs, ctx->gs_top);
#if defined(KRIPTA_C1)
    if (ctx->en_pagina && ctx->c1.lote) {
        bp_c1_antes_op(&ctx->c1, op_code, gs, ctx->stag_n, ctx->stag_x, ctx->stag_y, ctx->path.pt_len,
                       ctx->rbatch.len, ctx->pending_clip);
    }
#endif
    switch (op_code) {
    case BP_OP1('m'):
    case BP_OP1('l'):
        if (n_ops >= 2) {
            double x = (ops[n_ops - 2].kind == TOK_NUM) ? ops[n_ops - 2].u.num : 0.0;
            double y = (ops[n_ops - 1].kind == TOK_NUM) ? ops[n_ops - 1].u.num : 0.0;
            if (op_code == BP_OP1('m')) bp_pbin_m(ctx, gs, x, y);
            else bp_pbin_l(ctx, x, y);
        }
        return;
    case BP_OP2('r', 'e'):
        if (n_ops >= 4) {
            double x = (ops[n_ops - 4].kind == TOK_NUM) ? ops[n_ops - 4].u.num : 0.0;
            double y = (ops[n_ops - 3].kind == TOK_NUM) ? ops[n_ops - 3].u.num : 0.0;
            double w = (ops[n_ops - 2].kind == TOK_NUM) ? ops[n_ops - 2].u.num : 0.0;
            double h = (ops[n_ops - 1].kind == TOK_NUM) ? ops[n_ops - 1].u.num : 0.0;
            if (ctx->stag_n == 0 && fabs(gs->ctm.b) < 1e-12 && fabs(gs->ctm.c) < 1e-12) {
                double dx0 = gs->ctm.a * x + gs->ctm.e;
                double dx1 = gs->ctm.a * (x + w) + gs->ctm.e;
                double dy0 = gs->ctm.d * y + gs->ctm.f;
                double dy1 = gs->ctm.d * (y + h) + gs->ctm.f;
                if (dx0 > dx1) { double t = dx0; dx0 = dx1; dx1 = t; }
                if (dy0 > dy1) { double t = dy0; dy0 = dy1; dy1 = t; }
                double pad = gs->line_width * bp_mat_scale(gs->ctm) * 2.0 + 4.0;
                if (pad < 8.0) pad = 8.0;
                const double u[4] = {w < 0.0 ? x + w : x, h < 0.0 ? y + h : y, w < 0.0 ? x : x + w, h < 0.0 ? y : y + h};
                if (bp_caja_sin_ver(&ctx->path, ctx->surf, dx0, dy0, dx1, dy1, pad, u, bp_recorrido_re(gs, w, h))) {
                    bp_caja_fuera(&ctx->rbatch, &ctx->path, dx0, dy0, dx1, dy1, pad, bp_recorrido_re(gs, w, h));
                    bp_caja_oculta(&ctx->path, &ctx->rbatch, x, y);
                    return;
                }
                if (ctx->path.pt_len == 0 && bp_rect_batch_admite(&ctx->rbatch, &gs->ctm)) {
                    bp_rect_batch_exacta(&ctx->rbatch, &ctx->path, x, y, w, h, x, y);
                    bp_rect_batch_push(&ctx->rbatch, dx0, dy0, dx1, dy1,
                                       bp_recorrido_re(gs, w, h), w == 0.0 && h == 0.0 ? (const double[2]){x, y} : NULL);
                    bp_caja_al_lote(&ctx->path, &ctx->rbatch, x, y);
                    return;
                }
            }
            if (ctx->rbatch.len > 0) bp_rect_batch_flush_to_path(&ctx->rbatch, &ctx->path);
            bp_pbin_flush_stag(ctx);
            bp_path_rect(&ctx->path, x, y, w, h);
        }
        return;
    case BP_OP1('h'):
        bp_pbin_h(ctx, gs);
        return;
    case BP_OP1('f'):
    case BP_OP1('F'):
        bp_pbin_f(ctx, gs);
        return;
    case BP_OP1('S'):
        bp_pbin_empezar(ctx, gs, true);
        if (ctx->stag_n == 0 && ctx->rbatch.len > 0 && ctx->path.pt_len == 0 && ctx->pending_clip == 0 &&
            (gs->stroke_alpha <= 1e-7f || bp_rect_batch_paint_stroke(&ctx->rbatch, gs, ctx->surf))) {
            ctx->rbatch.len = 0;
            ctx->rbatch.degenerados = 0;
            bp_path_sin_cajas(&ctx->path);
            return;
        }
        bp_pbin_trazar(ctx);
        return;
    case BP_OP1('q'):
        bp_gs_q(ctx->gs_stack, &ctx->gs_top, BP_PAGINA_GSTATE, &ctx->hondos, false);
        return;
    case BP_OP1('Q'):
        if (bp_gs_hondos_Q(&ctx->hondos, gs)) return;
        if (ctx->gs_top > 0 &&
            !(bp_oc_activo(ctx->doc) && bp_oc_restaurar(ctx->gs_stack, &ctx->gs_top, ctx->surf))) {
            bp_rs_cerrar(gs);
            bp_gstate_clip_retirar(gs);
            ctx->gs_top--;
        }
        return;
    case BP_OP2('c', 'm'):
        if (n_ops >= 6) {
            bp_mat m = {
                bp_op_num(ops, n_ops, n_ops - 6, 1.0), bp_op_num(ops, n_ops, n_ops - 5, 0.0),
                bp_op_num(ops, n_ops, n_ops - 4, 0.0), bp_op_num(ops, n_ops, n_ops - 3, 1.0),
                bp_op_num(ops, n_ops, n_ops - 2, 0.0), bp_op_num(ops, n_ops, n_ops - 1, 0.0)
            };
            gs->ctm = bp_cm(m, gs->ctm);
        }
        return;
    case BP_OP1('w'): {
        double lw = bp_op_num(ops, n_ops, n_ops - 1, 1.0);
        gs->line_width = lw >= 0.0 ? lw : 0.0;
        return;
    }
    case BP_OP1('g'): {
        float g = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 1, 0.0), 0.0f, 1.0f);
        gs->fill_cs = BP_CS_GRAY; gs->fill_cs_obj = NULL;
        gs->fill_rgb[0] = gs->fill_rgb[1] = gs->fill_rgb[2] = g;
        return;
    }
    case BP_OP1('G'): {
        float g = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 1, 0.0), 0.0f, 1.0f);
        gs->stroke_cs = BP_CS_GRAY; gs->stroke_cs_obj = NULL;
        gs->stroke_rgb[0] = gs->stroke_rgb[1] = gs->stroke_rgb[2] = g;
        return;
    }
    case BP_OP2('r', 'g'):
        if (n_ops >= 3) {
            gs->fill_cs = BP_CS_RGB; gs->fill_cs_obj = NULL;
            gs->fill_rgb[0] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 3, 0.0), 0.0f, 1.0f);
            gs->fill_rgb[1] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 2, 0.0), 0.0f, 1.0f);
            gs->fill_rgb[2] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 1, 0.0), 0.0f, 1.0f);
        }
        return;
    case BP_OP2('R', 'G'):
        if (n_ops >= 3) {
            gs->stroke_cs = BP_CS_RGB; gs->stroke_cs_obj = NULL;
            gs->stroke_rgb[0] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 3, 0.0), 0.0f, 1.0f);
            gs->stroke_rgb[1] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 2, 0.0), 0.0f, 1.0f);
            gs->stroke_rgb[2] = bp_clampf((float)bp_op_num(ops, n_ops, n_ops - 1, 0.0), 0.0f, 1.0f);
        }
        return;
    case BP_OP2('B', 'T'):
        gs->tm = bp_mat_identity();
        gs->tlm = bp_mat_identity();
        bp_tk_objeto(&bp_tk_tls, !gs->tk_no);
        bp_tk_vendra(&bp_tk_tls, gs, ctx->doc, ctx->arena, &ctx->rc, ctx->resources, pp ? *pp : NULL, pp ? vista : NULL);
        return;
    case BP_OP2('E', 'T'):
        bp_tk_objeto(&bp_tk_tls, false);
        bp_kf_fin_texto(gs, ctx->surf, ctx->num_threads);
        return;
    case BP_OP2('T', 'd'):
        if (n_ops >= 2) {
            gs->tlm = bp_td(bp_op_num(ops, n_ops, n_ops - 2, 0.0), bp_op_num(ops, n_ops, n_ops - 1, 0.0), gs->tlm);
            gs->tm = gs->tlm;
        }
        return;
    case BP_OP2('T', 'f'):
        if (n_ops >= 2 && ops[n_ops - 2].kind == TOK_NAME) {
            const char *fname = bp_op_name(&ctx->tb, &ops[n_ops - 2]);
            gs->font_size = bp_op_num(ops, n_ops, n_ops - 1, 12.0);
            if (gs->font_res_dict != ctx->resources || strcmp(gs->font_name, fname) != 0) {
                bp_kf_nombre(gs->font_name, fname);
                gs->font_res_dict = ctx->resources;
                bp_val *fdict = bp_res_lookup(&ctx->rc, ctx->doc, ctx->arena, ctx->resources, "Font", fname);
                bp_t3_tf(ctx->doc, ctx->arena, gs, fdict, ctx->resources, ctx->depth);
            }
        }
        return;
    case BP_OP2('T', 'm'):
        if (n_ops >= 6) {
            bp_mat t = {
                bp_op_num(ops, n_ops, n_ops - 6, 1.0), bp_op_num(ops, n_ops, n_ops - 5, 0.0),
                bp_op_num(ops, n_ops, n_ops - 4, 0.0), bp_op_num(ops, n_ops, n_ops - 3, 1.0),
                bp_op_num(ops, n_ops, n_ops - 2, 0.0), bp_op_num(ops, n_ops, n_ops - 1, 0.0)
            };
            gs->tm = t;
            gs->tlm = t;
        }
        return;
    case BP_OP2('T', 'j'):
        if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_STR) {
            if (bp_text_is_subpixel(gs) && bp_next_op_is_ET(*pp, vista)) return;
            if (bp_tk_mira(&bp_tk_tls, gs, true, true) && !bp_tk_tls.vivo) bp_tk_tls.sola = bp_next_op_is_ET(*pp, vista);
            const bp_relleno_ctx rel = bp_pbin_relleno(ctx);
            bp_draw_text_bytes(ctx->doc, gs, &rel, ctx->tb.str_buf + ops[n_ops - 1].u.str.off,
                               ops[n_ops - 1].u.str.len, ctx->surf, ctx->depth);
        }
        return;
    case BP_OP2('T', 'J'):
        if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_ARRAY) {
            if (bp_text_is_subpixel(gs) && bp_next_op_is_ET(*pp, vista)) return;
            size_t st = ops[n_ops - 1].u.arr.start;
            size_t cnt = ops[n_ops - 1].u.arr.count;
            const bp_relleno_ctx rel = bp_pbin_relleno(ctx);
            for (size_t k = 0; k < cnt; k++) {
                bp_op_val *it = &ctx->tb.arr_buf[st + k];
                if (it->kind == TOK_STR) {
                    bp_draw_text_bytes(ctx->doc, gs, &rel, ctx->tb.str_buf + it->u.str.off,
                                       it->u.str.len, ctx->surf, ctx->depth);
                } else if (it->kind == TOK_NUM) {
                    double tx = -(it->u.num / 1000.0) * gs->font_size * (gs->h_scale / 100.0);
                    bp_mat m_adv = {1.0, 0.0, 0.0, 1.0, tx, 0.0};
                    if (bp_kf_vertical(ctx->doc, gs)) {
                        m_adv.e = 0.0;
                        m_adv.f = -(it->u.num / 1000.0) * gs->font_size;
                    }
                    gs->tm = bp_mat_mul(m_adv, gs->tm);
                }
            }
        }
        return;
    case BP_OP2('B', 'I'):
        if (ctx->rbatch.len > 0) bp_rect_batch_flush_to_path(&ctx->rbatch, &ctx->path);
        bp_pbin_flush_stag(ctx);
        bp_inline_image_op(ctx->doc, ctx->arena, &ctx->rc, &ctx->fc, ctx->resources, gs, ctx->surf,
                           ctx->num_threads, ctx->depth, ctx->base_ctm, &ctx->saldo_inl, pp, &end, NULL);
        return;
    default:
        if (op_code == BP_OP2('f', '*')) {
            bp_pbin_empezar(ctx, gs, false);
            if (bp_rellenar_par_impar(&ctx->rbatch, &ctx->path, gs, ctx->surf, ctx->pending_clip, ctx->stag_n, 0, ctx->depth)) return;
        }
        if (ctx->rbatch.len > 0) bp_rect_batch_antes_op(&ctx->rbatch, &ctx->path, op_code, gs, ctx->pending_clip, ctx->stag_n);
        bp_pbin_flush_stag(ctx);
        bp_exec_cold_op(ctx->doc, ctx->arena, &ctx->rc, &ctx->fc, ctx->resources,
                        ctx->base_ctm, ctx->surf, ctx->num_threads, ctx->depth,
                        ctx->gs_stack, &ctx->gs_top, &ctx->path, &ctx->pending_clip,
                        ops, n_ops, &ctx->tb, op_code);
        return;
    }
}

#if defined(KRIPTA_C1)
/* C1 solo trabaja con lo que pinta en la página. Devuelve el contexto anterior del hilo. */
static inline bp_c1_ctx *bp_pbin_c1_poner(bp_pbin_ctx *ctx) {
    bp_c1_ctx *previo = bp_c1_tls;
    bp_en_pagina = ctx->en_pagina;
    if (ctx->en_pagina) {
        ctx->c1.surf = ctx->surf;
        ctx->c1.base = ctx->gs_stack;
        ctx->c1.niveles = BP_PAGINA_GSTATE;
        ctx->c1.nt = ctx->num_threads;
        bp_c1_tls = &ctx->c1;
    } else {
        bp_c1_tls = NULL;
    }
    return previo;
}
static inline void bp_pbin_c1_vaciar(bp_pbin_ctx *ctx) {
    if (ctx->en_pagina) bp_c1_vaciar_ctx(&ctx->c1);
}
#else
static inline void bp_pbin_c1_vaciar(bp_pbin_ctx *ctx) { (void)ctx; }
#endif

/* Ejecuta buf[0, len). buf se puede leer hasta vista (>= buf + len) para saber qué sigue al último operador. */
static void bp_pbin_exec_raw_slice(bp_pbin_ctx *ctx, const uint8_t *buf, size_t len, const uint8_t *vista) {
    if (!buf || len == 0) return;
    bp_puntos_lote *puntos_prev = bp_puntos_tls;
    bp_puntos_tls = &ctx->puntos;
    bp_mascaras *mascaras_prev = bp_mascaras_tls;
    bp_mascaras_tls = &ctx->mascaras;
    bp_rs_marco *const suaves_prev = bp_rs_tls;
    bp_rs_tls = &ctx->suaves;
#if defined(KRIPTA_C1)
    bp_c1_ctx *c1_prev = bp_pbin_c1_poner(ctx);
#endif
    const uint8_t *p = buf;
    const uint8_t *end = buf + len;
    bp_op_val ops[BP_MAX_OPS];
    int n_ops = 0;
    char op[32];
#if defined(KRIPTA_K5) && defined(KRIPTA_K5C) /* K5c */
    /* Scalar fast number conversion for raw slices. Use the
     * existing slow parser at the last 64 bytes, for nonnumeric tokens and whenever the
     * original fast path declines. */
    const uint8_t *fast_end = len > 64u ? end - 64u : buf;
#endif /* K5c */
    for (;;) {
#if defined(KRIPTA_K5) && defined(KRIPTA_K5C) /* K5c */
        if (p < fast_end && (*p == ' ' || *p == '\n')) p++;
        while (p < fast_end && (bp_cc[*p] & BP_CC_WS)) p++;
        if (p < fast_end) {
            uint8_t c = *p;
            if (bp_cc[c] & BP_CC_NUM0) {
                static const double p10[16] = {
                    1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15
                };
                static const uint64_t pow10_u64[16] = {
                    1ULL, 10ULL, 100ULL, 1000ULL, 10000ULL, 100000ULL, 1000000ULL, 10000000ULL,
                    100000000ULL, 1000000000ULL, 10000000000ULL, 100000000000ULL,
                    1000000000000ULL, 10000000000000ULL, 100000000000000ULL, 1000000000000000ULL
                };
                /* p < fast_end guarantees >= 65 bytes remain before end */
                const uint8_t *q = p;
                int neg = 0;
                if (*q == '-') { neg = 1; q++; }
                else if (*q == '+') { q++; }
                const uint8_t *istart = q;
                uint64_t int_part = 0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                uint32_t sw_sub;
                if (bp_swar_is_4_digits(q, &sw_sub)) {
                    int_part = bp_swar_val_4_digits(sw_sub);
                    q += 4;
                }
#endif
                const uint8_t *ilim = istart + 19;
                while ((unsigned)(*q - '0') < 10u && q < ilim) {
                    int_part = int_part * 10u + (uint64_t)(*q - '0');
                    q++;
                }
                size_t idig = (size_t)(q - istart);
                if (idig <= 18u) {
                    double val;
                    size_t fdig = 0;
                    if (*q == '.') {
                        q++;
                        const uint8_t *fstart = q;
                        uint64_t frac_int = 0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                        if (bp_swar_is_4_digits(q, &sw_sub)) {
                            frac_int = bp_swar_val_4_digits(sw_sub);
                            q += 4;
                        }
#endif
                        const uint8_t *flim = fstart + 19;
                        while ((unsigned)(*q - '0') < 10u && q < flim) {
                            frac_int = frac_int * 10u + (uint64_t)(*q - '0');
                            q++;
                        }
                        fdig = (size_t)(q - fstart);
                        if (fdig > 18u) goto slow_tok;
                        if (idig + fdig <= 15u) {
                            uint64_t mant = int_part * pow10_u64[fdig] + frac_int;
                            val = (double)mant / p10[fdig]; /* las dos exactas: el más cercano */
                        } else {
                            bp_leer_numero(istart, q, &val, NULL);
                        }
                    } else {
                        val = (double)int_part;
                    }
                    if ((idig + fdig) > 0 && (bp_cc[*q] & BP_CC_STOP)) {
                        if (n_ops < BP_MAX_OPS) {
                            ops[n_ops].kind = TOK_NUM;
                            ops[n_ops].u.num = neg ? -val : val;
                            n_ops++;
                        }
                        p = q;
                        continue;
                    }
                }
            }
        }
    slow_tok:;
#endif /* K5c */
        bp_op_val tok = bp_next_token_cr(&p, &end, NULL, &ctx->tb, op);
        if (tok.kind == TOK_NONE) break;
        if (tok.kind != TOK_OP) {
            if (n_ops < BP_MAX_OPS) ops[n_ops++] = tok;
            continue;
        }
        bp_pbin_exec_one_op(ctx, tok.op_code, ops, n_ops, &p, end, vista);
        n_ops = 0;
        if (ctx->tb.str_len || ctx->tb.arr_len) bp_tok_buf_reset(&ctx->tb);
    }
#if defined(KRIPTA_C1)
    bp_c1_tls = c1_prev;
#endif
    bp_puntos_tls = puntos_prev;
    bp_mascaras_tls = mascaras_prev;
    bp_rs_tls = suaves_prev;
}

/* Ejecuta los n primeros bytes de la costura y los quita de ella. */
static void bp_pbin_exec_seam(bp_pbin_ctx *ctx, size_t n) {
    if (n == 0) return;
    bp_pbin_exec_raw_slice(ctx, ctx->seam_buf, n, ctx->seam_buf + n);
    ctx->seam_len -= n;
    if (ctx->seam_len > 0) memmove(ctx->seam_buf, ctx->seam_buf + n, ctx->seam_len);
}

/* ¿Sigue ET a un operador de texto que acaba en p? -1 si el trozo se acaba antes de saberlo: el operador va a la cola. */
static int bp_pbin_sigue_et(const uint8_t *p, const uint8_t *end) {
    while (p < end && (bp_cc[*p] & BP_CC_WS)) p++;
    return end - p < 3 ? -1 : bp_next_op_is_ET(p, end);
}

/* Con un h detrás de las órdenes de s: si acaban en m + 3..15 l y son una caja de ejes (con más de 4 vértices, sin los
 * colineales), las funde en una BP_PBIN_CAJA. Hay sitio para 4 números más. */
static bool bp_pbin_fundir_caja(bp_pbin_slot *s) {
    size_t im = s->cmds_len;
    int nl = 0;
    while (im > 0 && nl < 15 && s->cmds[im - 1].op_code == BP_OP1('l') && s->cmds[im - 1].kind == BP_PBIN_NUMS &&
           s->cmds[im - 1].n_args == 2) {
        im--;
        nl++;
    }
    if (nl < 3 || im == 0) return false;
    im--;
    bp_pbin_cmd *m = &s->cmds[im];
    if (m->op_code != BP_OP1('m') || m->kind != BP_PBIN_NUMS || m->n_args != 2 ||
        m->arg_off + (uint32_t)(2 * (nl + 1)) != (uint32_t)s->nums_len) {
        return false;
    }
    if (im > 0) { /* el subtrayecto anterior sigue abierto */
        uint32_t antes = s->cmds[im - 1].op_code;
        if (antes == BP_OP1('m') || antes == BP_OP1('l') || antes == BP_OP1('c') || antes == BP_OP1('v') ||
            antes == BP_OP1('y')) {
            return false;
        }
    }
    const double *v = s->nums + m->arg_off;
    double x[16], y[16];
    for (int k = 0; k <= nl; k++) {
        x[k] = v[2 * k];
        y[k] = v[2 * k + 1];
    }
#if defined(KRIPTA_A2)
    if (nl > 3 ? !a2_rect_colineal(x, y, nl + 1, x, y) : !bp_cuatro_de_ejes(x, y)) return false;
#else
    if (nl > 3 || !bp_cuatro_de_ejes(x, y)) return false;
#endif
    double *caja = s->nums + s->nums_len;
    caja[0] = x[0] < x[2] ? x[0] : x[2];
    caja[1] = y[0] < y[2] ? y[0] : y[2];
    caja[2] = x[0] > x[2] ? x[0] : x[2];
    caja[3] = y[0] > y[2] ? y[0] : y[2];
    m->op_code = BP_OP2('r', 'e');
    m->kind = BP_PBIN_CAJA;
    m->arg_off = (uint32_t)s->nums_len;
    m->n_args = (uint8_t)(nl + 1);
    m->str_len = (uint16_t)((bp_area_cuadrilatero(x, y) < 0.0 ? BP_CAJA_HORARIA : 0u) |
                            (bp_cuatro_iguales(x, y) ? BP_CAJA_DEGENERADA : 0u));
    s->nums_len += 4;
    s->cmds_len = im + 1;
    return true;
}

/* Con un f o F (op) detrás de las órdenes de s: funde m + 2..15 l + h, detrás de un color o de una pintura, en una
 * BP_PBIN_POLY_FILL. Sin el h, que el relleno da por puesto (ISO 32000-1, 8.5.3.3), también, con BP_POLI_ABIERTO. */
static bool bp_pbin_fundir_poli(bp_pbin_slot *s, uint32_t op) {
    if (s->cmds_len < 4) return false;
    size_t im = s->cmds_len - 1;
    const bool abierto = s->cmds[im].op_code == BP_OP1('l');
    if (s->cmds[im].kind != BP_PBIN_NUMS) return false;
    if (abierto) im++;
    else if (s->cmds[im].op_code != BP_OP1('h')) return false;
    int nl = 0;
    while (im > 0 && nl < 15 && s->cmds[im - 1].op_code == BP_OP1('l') && s->cmds[im - 1].kind == BP_PBIN_NUMS &&
           s->cmds[im - 1].n_args == 2) {
        im--;
        nl++;
    }
    if (nl < 2 || im < 2) return false;
    im--;
    bp_pbin_cmd *m = &s->cmds[im];
    if (m->op_code != BP_OP1('m') || m->kind != BP_PBIN_NUMS || m->n_args != 2 ||
        m->arg_off + (uint32_t)(2 * (nl + 1)) != (uint32_t)s->nums_len) {
        return false;
    }
    uint32_t antes = s->cmds[im - 1].op_code;
    if (antes != BP_OP2('r', 'g') && antes != BP_OP1('g') && antes != BP_OP2('s', 'c') && antes != BP_OP3('s', 'c', 'n') &&
        antes != BP_OP1('f') && antes != BP_OP1('F') && antes != BP_OP1('S') && antes != BP_OP2('E', 'T')) {
        return false;
    }
    m->op_code = op;
    m->kind = BP_PBIN_POLY_FILL;
    m->n_args = (uint8_t)(nl + 1); /* vertex count (3..16), 2*n_args doubles */
    m->str_len = abierto ? BP_POLI_ABIERTO : 0;
    s->cmds_len = im + 1;
    return true;
}

/* Con un ET detrás de las órdenes de s: funde BT, Tf con la fuente vigente (su nombre, en tf_off y tf_len), Tm o Td, y
 * Tj o TJ en una BP_PBIN_TEXT_BLOCK. */
static bool bp_pbin_fundir_texto(bp_pbin_slot *s, uint32_t tf_off, uint16_t tf_len) {
    if (s->cmds_len < 4) return false;
    bp_pbin_cmd *bt = &s->cmds[s->cmds_len - 4];
    const bp_pbin_cmd *tf = bt + 1, *tm = bt + 2, *tj = bt + 3;
    if (bt->op_code != BP_OP2('B', 'T') || bt->kind != BP_PBIN_NUMS || bt->n_args != 0 ||
        tf->op_code != BP_OP2('T', 'f') || tf->kind != BP_PBIN_NAME || tf->n_args != 1 ||
        tf->str_off == tf_off || tf->str_len != tf_len || memcmp(s->raw + tf->str_off, s->raw + tf_off, tf_len) != 0 ||
        !((tm->op_code == BP_OP2('T', 'm') && tm->n_args == 6) || (tm->op_code == BP_OP2('T', 'd') && tm->n_args == 2)) ||
        tm->kind != BP_PBIN_NUMS || tf->arg_off + 1u != tm->arg_off ||
        !((tj->op_code == BP_OP2('T', 'j') && tj->kind == BP_PBIN_STR) ||
          (tj->op_code == BP_OP2('T', 'J') && tj->kind == BP_PBIN_STR_ARR)) || !tj->n_args) {
        return false;
    }
    bt->op_code = tm->op_code;
    bt->kind = BP_PBIN_TEXT_BLOCK;
    bt->arg_off = tf->arg_off;
    bt->n_args = (uint8_t)(1u + tm->n_args);
    bt->str_off = tj->str_off;
    bt->str_len = tj->str_len;
    s->cmds_len -= 3u;
    return true;
}

/* Los n < 8 caracteres desde q, con las cifras en su valor. */
static inline uint64_t bp_num_grupo(const uint8_t *q, size_t n) {
    uint64_t w;
    memcpy(&w, q, 8);
    return ((w ^ 0x3030303030303030u) << 8) << (56u - 8u * n);
}

/* El valor de las 8 cifras de w. */
static inline uint32_t bp_num_natural(uint64_t w) {
    w = w * 10u + (w >> 8);
    return (uint32_t)(((w & 0x000000FF000000FFu) * 0x000F424000000064u +
                       ((w >> 16) & 0x000000FF000000FFu) * 0x0000271000000001u) >> 32);
}

/* Cuántas cifras (0 a 8) empiezan en q. Se cuentan con saltos a propósito: el largo se repite de un número a otro y el
 * predictor lo acierta, así que el número siguiente se va leyendo sin esperar a este. Con una máscara y un ctz, el
 * principio de cada uno dependería de las cuentas del anterior, y es más lento. */
static inline __attribute__((always_inline)) unsigned bp_num_cuenta(const uint8_t *q) {
#define BP_ES_CIFRA(k) ((unsigned)(q[k] - (unsigned)48) < 10u)
    if (!BP_ES_CIFRA(0)) return 0;
    if (!BP_ES_CIFRA(1)) return 1;
    if (!BP_ES_CIFRA(2)) return 2;
    if (!BP_ES_CIFRA(3)) return 3;
    if (!BP_ES_CIFRA(4)) return 4;
    if (!BP_ES_CIFRA(5)) return 5;
    if (!BP_ES_CIFRA(6)) return 6;
    return BP_ES_CIFRA(7) ? 8 : 7;
#undef BP_ES_CIFRA
}

/* El número de menos de 8 cifras a cada lado del punto que empieza en p, con el valor que le da el camino general de
 * bp_pbin_on_chunk; NULL si no es de esos. Devuelve lo que le sigue. Lee hasta 18 bytes. */
static inline __attribute__((always_inline)) const uint8_t *bp_num_corto(const uint8_t *p, double *v) {
    static const uint32_t e10[8] = {1u, 10u, 100u, 1000u, 10000u, 100000u, 1000000u, 10000000u};
    static const double d10[8] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7};
    const uint8_t *q = p;
    bool neg = false;
    if (*q == '-' || *q == '+') neg = *q++ == '-';
    double x;
    const unsigned ne = bp_num_cuenta(q);
    if (ne == 8) return NULL;
    const uint32_t ent = bp_num_natural(bp_num_grupo(q, ne));
    q += ne;
    if (*q == '.') {
        q++;
        const unsigned nd = bp_num_cuenta(q);
        if (nd == 8 || ne + nd == 0) return NULL;
        /* el numerador y el denominador son exactos: el cociente es el double más cercano */
        x = (double)((uint64_t)ent * e10[nd] + bp_num_natural(bp_num_grupo(q, nd))) / d10[nd];
        q += nd;
    } else if (ne == 0) {
        return NULL;
    } else {
        x = (double)ent;
    }
    *v = neg ? -x : x;
    return q;
}

static void bp_pbin_replay_slot(bp_pbin_ctx *ctx, const bp_pbin_slot *s);
#if defined(KRIPTA_PUNTOS)
#include "dibujo/kripta_puntos_paralelo.inc" /* trayectos hechos solo de puntos en la ruta pbin */
#include "dibujo/kripta_piezas_paralelo.inc" /* y los que son una pieza subpíxel */
#else
static inline const uint8_t *bp_pbin_tras_pintar(const bp_pbin_slot *s, uint32_t op, const uint8_t *p, const uint8_t *fin) {
    (void)s, (void)op, (void)fin;
    return p;
}
static inline void bp_pbin_juntar_puntos(bp_pbin_slot *s, bool marcas) { (void)s, (void)marcas; }
static inline void bp_pbin_piezas(bp_pbin_ctx *ctx, const bp_pbin_slot *s, const bp_pbin_cmd *cmd) {
    (void)ctx, (void)s, (void)cmd;
}
#endif

#include "contenido/kripta_plantillas_contenido.inc"

/* Lee el trozo data, que empieza en global_off, en la ranura tid. Sin plantillas da lo mismo, byte a byte: es lo que comprueba
 * tests/contenido/plantillas_contenido.c. */
static int bp_pbin_leer_trozo(int tid, uint64_t global_off, const uint8_t *data, size_t len, bp_pbin_ctx *ctx,
                              bool con_plantillas) {
    if (tid < 0 || tid >= BP_PBIN_MAX_SLOTS) return -1;
    bp_pbin_slot *s = &ctx->slots[tid];
    s->raw = data;
    s->raw_len = len;
    s->global_off = global_off;
    s->cmds_len = 0;
    s->nums_len = 0;
    s->head_off = 0;
    s->tail_off = 0;
    s->active = true;
    s->ok = false;
    s->anotado = false;

    if (len < 128u) return 0;

    static const double p10[16] = {
        1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15
    };
    static const uint64_t pow10_u64[16] = {
        1ULL, 10ULL, 100ULL, 1000ULL, 10000ULL, 100000ULL, 1000000ULL, 10000000ULL,
        100000000ULL, 1000000000ULL, 10000000000ULL, 100000000000ULL,
        1000000000000ULL, 10000000000000ULL, 100000000000000ULL, 1000000000000000ULL
    };

    const uint8_t *p = data;
    const uint8_t *end = data + len;
    const uint8_t *fast_end = end - 64u;

    /* For chunks after byte 0, advance head_off to right after the first likely top-level operator (never a
     * text-showing one: the seam would end before what follows it).
     * on_wave verifies the combined seam rigorously with bp_pbin_scan_seam and falls back if unclean. */
    if (global_off > 0) {
        const uint8_t *lim = data + (len < 4096u ? len - 64u : 4096u);
        /* Skip potential partial token at byte 0 */
        while (p < lim && !(bp_cc[*p] & BP_CC_WS)) p++;
        bool found_op = false;
        while (p < lim) {
            while (p < lim && (bp_cc[*p] & BP_CC_WS)) p++;
            if (p >= lim) break;
            uint8_t c = *p;
            if (c == '(' || c == '<' || c == '[' || c == '%' || c == '/' || (bp_cc[c] & BP_CC_NUM0)) {
                /* Skip token coarsely */
                if (c == '(') {
                    p++;
                    int dp = 1;
                    while (p < lim && dp > 0) {
                        if (*p == '\\') { p += 2; continue; }
                        if (*p == '(') dp++;
                        else if (*p == ')') dp--;
                        p++;
                    }
                } else if (c == '%') {
                    while (p < lim && *p != '\n' && *p != '\r') p++;
                } else if (c == '<') {
                    p++;
                    while (p < lim && *p != '>') p++;
                    if (p < lim) p++;
                } else if (c == '[') {
                    p++;
                    while (p < lim && *p != ']') p++;
                    if (p < lim) p++;
                } else {
                    p++;
                    while (p < lim && !(bp_cc[*p] & BP_CC_STOP)) p++;
                }
                continue;
            }
            if (!(bp_cc[c] & BP_CC_DELIM)) {
                const uint8_t *t0 = p;
                while (p < lim && !(bp_cc[*p] & BP_CC_STOP)) p++;
                size_t tn = (size_t)(p - t0);
                if (tn >= 1 && tn <= 3 && !bp_pbin_is_non_op_word(t0, tn) &&
                    !(tn == 2 && bp_pbin_es_texto(t0[0], t0[1])) &&
                    !(tn == 2 && t0[0] == 'B' && t0[1] == 'I') &&
                    !(tn == 2 && t0[0] == 'I' && t0[1] == 'D') &&
                    !(tn == 2 && t0[0] == 'E' && t0[1] == 'I') &&
                    p < lim && (bp_cc[*p] & BP_CC_WS)) {
                    p++;
                    s->head_off = (size_t)(p - data);
                    found_op = true;
                    break;
                }
            } else {
                p++;
            }
        }
        if (!found_op) return 0;
    }

    p = data + s->head_off;
    const uint8_t *op_start = p;
    size_t last_good_end = s->head_off;

    double tmp_nums[BP_CS_TINTAS] = {0};
    int tmp_n = 0;
    uint32_t tmp_str_off = 0;
    uint16_t tmp_str_len = 0;
    uint8_t tmp_kind = BP_PBIN_NUMS;
    bool tmp_complex = false;
    uint32_t last_tf_off = 0;
    uint16_t last_tf_len = 0;
    bool have_last_tf = false;

    bp_plantillas plant;
    bp_plant_iniciar(&plant, con_plantillas ? p : end);
    /* El registro que encaja en una plantilla: dónde empieza y las órdenes que faltan. */
    const bp_plantilla *pl = NULL;
    const bp_plant_orden *pl_o = NULL, *pl_fin = NULL;
    const uint8_t *pl_p = NULL;

    while (p < fast_end) {
        if (*p == ' ' || *p == '\n') p++;
        while (p < fast_end && (bp_cc[*p] & BP_CC_WS)) p++;
        if (p >= fast_end) break;

        uint8_t c = *p;
        if (bp_cc[c] & BP_CC_NUM0) {
            const uint8_t *q = p;
            if (tmp_n < BP_CS_TINTAS && tmp_kind <= BP_PBIN_NAME && (q = bp_num_corto(p, &tmp_nums[tmp_n])) != NULL &&
                (bp_cc[*q] & BP_CC_STOP)) {
                tmp_n++;
                p = q;
                continue;
            }
            q = p;
            int neg = 0;
            if (*q == '-') { neg = 1; q++; }
            else if (*q == '+') { q++; }
            const uint8_t *istart = q;
            uint64_t int_part = 0;
            const uint8_t *ilim = istart + 19;
            while (q + 4 <= ilim) {
                uint32_t w4;
                memcpy(&w4, q, 4);
                uint32_t d4 = w4 - 0x30303030u;
                if (((d4 | (w4 + 0x46464646u)) & 0x80808080u) != 0u) break;
                uint32_t lo = (d4 & 0xFFu) * 1000u + ((d4 >> 8) & 0xFFu) * 100u
                            + ((d4 >> 16) & 0xFFu) * 10u + (d4 >> 24);
                int_part = int_part * 10000u + (uint64_t)lo;
                q += 4;
            }
            while ((unsigned)(*q - '0') < 10u && q < ilim) {
                int_part = int_part * 10u + (uint64_t)(*q - '0');
                q++;
            }
            size_t idig = (size_t)(q - istart);
            if (idig <= 18u) {
                double val;
                size_t fdig = 0;
                if (*q == '.') {
                    q++;
                    const uint8_t *fstart = q;
                    uint64_t frac_int = 0;
                    const uint8_t *flim = fstart + 19;
                    while (q + 4 <= flim) {
                        uint32_t w4;
                        memcpy(&w4, q, 4);
                        uint32_t d4 = w4 - 0x30303030u;
                        if (((d4 | (w4 + 0x46464646u)) & 0x80808080u) != 0u) break;
                        uint32_t lo = (d4 & 0xFFu) * 1000u + ((d4 >> 8) & 0xFFu) * 100u
                                    + ((d4 >> 16) & 0xFFu) * 10u + (d4 >> 24);
                        frac_int = frac_int * 10000u + (uint64_t)lo;
                        q += 4;
                    }
                    while ((unsigned)(*q - '0') < 10u && q < flim) {
                        frac_int = frac_int * 10u + (uint64_t)(*q - '0');
                        q++;
                    }
                    fdig = (size_t)(q - fstart);
                    if (fdig > 18u) { tmp_complex = true; goto skip_complex_tok; }
                    if (idig + fdig <= 15u) {
                        uint64_t mant = int_part * pow10_u64[fdig] + frac_int;
                        val = (double)mant / p10[fdig]; /* las dos exactas: el más cercano */
                    } else {
                        bp_leer_numero(istart, q, &val, NULL);
                    }
                } else {
                    val = (double)int_part;
                }
                if ((idig + fdig) > 0 && (bp_cc[*q] & BP_CC_STOP)) {
                    if (tmp_n < BP_CS_TINTAS && tmp_kind <= BP_PBIN_NAME) {
                        tmp_nums[tmp_n++] = neg ? -val : val;
                    } else {
                        tmp_complex = true;
                    }
                    p = q;
                    continue;
                }
            }
            tmp_complex = true;
            goto skip_complex_tok;
        } else if (!(bp_cc[c] & BP_CC_DELIM)) {
            uint8_t c1 = p[1];
            if ((c == 'l' || c == 'm') && tmp_n == 2 && tmp_kind == BP_PBIN_NUMS && !tmp_complex && (bp_cc[c1] & BP_CC_STOP)) {
                /* casi todo el contenido de un plano: lo mismo que hace el camino general */
                if (!bp_pbin_ensure_cmd(s, 1) || !bp_pbin_ensure_num(s, 2)) return -1;
                s->nums[s->nums_len] = tmp_nums[0];
                s->nums[s->nums_len + 1] = tmp_nums[1];
                s->cmds[s->cmds_len++] = (bp_pbin_cmd){c, (uint32_t)s->nums_len, 0, 0, 2, BP_PBIN_NUMS};
                s->nums_len += 2;
                tmp_n = 0;
                op_start = ++p;
                last_good_end = (size_t)(p - data);
                continue;
            }
            uint32_t op_code = 0;
            size_t oplen = 0;
            if (bp_cc[c1] & BP_CC_STOP) {
                op_code = (uint32_t)c;
                oplen = 1;
            } else {
                uint8_t c2 = p[2];
                if (bp_cc[c2] & BP_CC_STOP) {
                    op_code = (uint32_t)c | ((uint32_t)c1 << 8);
                    oplen = 2;
                } else if (bp_cc[p[3]] & BP_CC_STOP) {
                    op_code = (uint32_t)c | ((uint32_t)c1 << 8) | ((uint32_t)c2 << 16);
                    oplen = 3;
                }
            }
            if (oplen == 0) {
                /* Longer word like true/false/null or rare >3-char op */
                const uint8_t *t0 = p;
                while (p < fast_end && !(bp_cc[*p] & BP_CC_STOP)) p++;
                if (bp_pbin_is_non_op_word(t0, (size_t)(p - t0))) {
                    tmp_complex = true;
                    continue;
                }
                return 0; /* bail to sequential */
            }
            if (op_code == BP_OP2('B', 'I')) return 0; /* bail on inline image */
            p += oplen;

        orden:
            if (!bp_pbin_ensure_cmd(s, 1)) return -1;
            if (tmp_complex) {
                size_t raw_span = (size_t)(p - op_start);
                if (raw_span > 65535u) return 0;
                if ((op_code == BP_OP2('T', 'j') || op_code == BP_OP2('T', 'J')) &&
                    bp_pbin_sigue_et(p, fast_end + 64u) < 0) {
                    break;
                }
                s->cmds[s->cmds_len++] = (bp_pbin_cmd){op_code, 0, (uint32_t)(op_start - data), (uint16_t)raw_span, 0,
                                                       BP_PBIN_RAW_SEQ};
                have_last_tf = false;
                goto cmd_emitted;
            }
            switch (op_code) {
            case BP_OP1('q'):
            case BP_OP1('Q'):
            case BP_OP2('D', 'o'):
            case BP_OP2('g', 's'): /* gs también puede cambiar la fuente */
                have_last_tf = false;
                break;
            case BP_OP2('T', 'f'):
                if (tmp_kind == BP_PBIN_NAME && tmp_n == 1 &&
                    (!have_last_tf || tmp_str_len != last_tf_len ||
                     memcmp(data + tmp_str_off, data + last_tf_off, tmp_str_len) != 0)) {
                    /* Only update after emitting this Tf so the first use loads gs->font_name */
                    last_tf_off = tmp_str_off;
                    last_tf_len = tmp_str_len;
                    have_last_tf = true;
                }
                break;
            case BP_OP2('E', 'T'):
                if (tmp_n == 0 && tmp_kind == BP_PBIN_NUMS && have_last_tf &&
                    bp_pbin_fundir_texto(s, last_tf_off, last_tf_len)) {
                    goto cmd_emitted;
                }
                break;
#if defined(KRIPTA_A2)
            case BP_OP1('c'):
            case BP_OP1('v'):
            case BP_OP1('y'):
                /* A2 (kripta_path_normalizar.inc): una Bézier recta tras m/l se guarda como `x3 y3 l`. */
                if (tmp_kind == BP_PBIN_NUMS && s->cmds_len > 0) {
                    const bp_pbin_cmd *a2p = &s->cmds[s->cmds_len - 1];
                    if ((a2p->op_code == BP_OP1('m') || a2p->op_code == BP_OP1('l')) &&
                        a2p->kind == BP_PBIN_NUMS && a2p->n_args == 2 &&
                        a2p->arg_off + 2u == (uint32_t)s->nums_len &&
                        a2_curva_recta(op_code, tmp_nums, tmp_n, s->nums[a2p->arg_off], s->nums[a2p->arg_off + 1])) {
                        tmp_nums[0] = tmp_nums[tmp_n - 2];
                        tmp_nums[1] = tmp_nums[tmp_n - 1];
                        tmp_n = 2;
                        op_code = BP_OP1('l');
                    }
                }
                break;
#endif
            case BP_OP1('h'):
                if (tmp_n == 0 && tmp_kind == BP_PBIN_NUMS) {
                    if (!bp_pbin_ensure_num(s, 4)) return -1;
                    if (bp_pbin_fundir_caja(s)) goto cmd_emitted;
                }
                break;
            case BP_OP1('f'):
            case BP_OP1('F'):
                if (tmp_n == 0 && tmp_kind == BP_PBIN_NUMS && bp_pbin_fundir_poli(s, op_code)) goto cmd_emitted;
                break;
            case BP_OP2('T', 'j'):
            case BP_OP2('T', 'J'):
                if (tmp_kind >= BP_PBIN_STR) {
                    tmp_n = bp_pbin_sigue_et(p, fast_end + 64u); /* tras una cadena no hay números: era 0 */
                    if (tmp_n < 0) goto fin_trozo;
                }
                break;
            default:
                break;
            }
            uint32_t aoff = (uint32_t)s->nums_len;
            if (tmp_kind <= BP_PBIN_NAME && tmp_n > 0) {
                if (!bp_pbin_ensure_num(s, BP_CS_TINTAS)) return -1;
                memcpy(s->nums + s->nums_len, tmp_nums, 16 * sizeof(double)); /* de largo fijo: sin llamada */
                if (tmp_n > 16) memcpy(s->nums + s->nums_len + 16, tmp_nums + 16, sizeof(tmp_nums) - 16 * sizeof(double));
                s->nums_len += (size_t)tmp_n;
            }
            s->cmds[s->cmds_len++] = (bp_pbin_cmd){op_code, aoff, tmp_str_off, tmp_str_len, (uint8_t)tmp_n, tmp_kind};
        cmd_emitted:
            tmp_n = 0;
            tmp_str_off = 0;
            tmp_str_len = 0;
            tmp_kind = BP_PBIN_NUMS;
            tmp_complex = false;
            if (bp_op_pinta(op_code)) p = bp_pbin_tras_pintar(s, op_code, p, fast_end);
            for (;;) {
                last_good_end = (size_t)(p - data);
                op_start = p;
                if (pl_o == pl_fin) {
                    if (!(pl = bp_plant_buscar(&plant, op_code, p, fast_end))) break;
                    /* con lo que añadan sus cajas y el número que se escribe de más */
                    if (!bp_pbin_ensure_cmd(s, (size_t)pl->no) || !bp_pbin_ensure_num(s, (size_t)(pl->nn + 4 * pl->no + 1))) return -1;
                    pl_p = p;
                    pl_o = pl->orden;
                    pl_fin = pl_o + pl->no;
                }
                if (pl_o->seguidas == 0) { /* como la dejaría el bucle */
                    op_code = pl_o->cmd.op_code;
                    tmp_n = pl_o->cmd.n_args;
                    bp_plant_numeros(pl, pl_p, pl_o->cmd.arg_off, (size_t)tmp_n, tmp_nums);
                    tmp_kind = pl_o->cmd.kind;
                    if (tmp_kind != BP_PBIN_NUMS) tmp_str_off = (uint32_t)(pl_p - data) + pl_o->cmd.str_off;
                    tmp_str_len = pl_o->cmd.str_len;
                    p = pl_p + pl_o++->fin;
                    goto orden;
                }
                const bp_plant_orden *const o = pl_o;
                pl_o += o->seguidas;
                const size_t n = pl_o[-1].cmd.arg_off + pl_o[-1].cmd.n_args - o->cmd.arg_off;
                bp_plant_numeros(pl, pl_p, o->cmd.arg_off, n, s->nums + s->nums_len);
                for (const bp_plant_orden *q = o; q < pl_o; q++) {
                    bp_pbin_cmd cmd = q->cmd;
                    cmd.arg_off += (uint32_t)s->nums_len - o->cmd.arg_off;
                    if (cmd.kind != BP_PBIN_NUMS) cmd.str_off += (uint32_t)(pl_p - data);
                    s->cmds[s->cmds_len++] = cmd;
                }
                s->nums_len += n;
                op_code = pl_o[-1].cmd.op_code;
                p = pl_p + pl_o[-1].fin;
            }
            continue;
        } else if (c == '/') {
            const uint8_t *q = p + 1;
            const uint8_t *qlim = p + 48;
            while (q < qlim && !(bp_cc[*q] & BP_CC_STOP) && *q != '#') q++;
            if (q < qlim && *q != '#' && tmp_kind == BP_PBIN_NUMS && tmp_n == 0) {
                tmp_str_off = (uint32_t)((p + 1) - data);
                tmp_str_len = (uint16_t)(q - (p + 1));
                tmp_kind = BP_PBIN_NAME;
                p = q;
                continue;
            }
            tmp_complex = true;
            p++;
            while (p < fast_end && !(bp_cc[*p] & BP_CC_STOP)) p++;
            continue;
        } else if (c == '(') {
            const uint8_t *q = p + 1;
            const uint8_t *qlim = (p + 56 < fast_end) ? (p + 56) : fast_end;
            while (q < qlim && *q != ')' && *q != '(' && *q != '\\' && *q != '\r') q++;
            if (q < qlim && *q == ')' && tmp_kind == BP_PBIN_NUMS && tmp_n == 0) {
                tmp_str_off = (uint32_t)((p + 1) - data);
                tmp_str_len = (uint16_t)(q - (p + 1));
                tmp_kind = BP_PBIN_STR;
                p = q + 1;
                continue;
            }
            /* General literal string */
            tmp_complex = true;
            p++;
            int dp = 1;
            while (p < fast_end && dp > 0) {
                uint8_t ch = *p++;
                if (ch == '\\') { if (p < fast_end) p++; }
                else if (ch == '(') dp++;
                else if (ch == ')') dp--;
            }
            if (dp != 0) break;
            continue;
        } else if (c == '[') {
            const uint8_t *q = p + 1;
            const uint8_t *qlim = (p + 62 < fast_end) ? (p + 62) : fast_end;
            while (q < qlim && (bp_cc[*q] & BP_CC_WS)) q++;
            if (q < qlim && *q == '(' && tmp_kind == BP_PBIN_NUMS && tmp_n == 0) {
                const uint8_t *s0 = q + 1;
                const uint8_t *s1 = s0;
                while (s1 < qlim && *s1 != ')' && *s1 != '(' && *s1 != '\\' && *s1 != '\r') s1++;
                if (s1 < qlim && *s1 == ')') {
                    const uint8_t *r = s1 + 1;
                    while (r < qlim && (bp_cc[*r] & BP_CC_WS)) r++;
                    if (r < qlim && *r == ']') {
                        tmp_str_off = (uint32_t)(s0 - data);
                        tmp_str_len = (uint16_t)(s1 - s0);
                        tmp_kind = BP_PBIN_STR_ARR;
                        p = r + 1;
                        continue;
                    }
                }
            }
            /* General array */
            tmp_complex = true;
            p++;
            int ad = 1;
            while (p < fast_end && ad > 0) {
                uint8_t ch = *p++;
                if (ch == '[') ad++;
                else if (ch == ']') ad--;
                else if (ch == '(') {
                    int dp = 1;
                    while (p < fast_end && dp > 0) {
                        uint8_t sc = *p++;
                        if (sc == '\\') { if (p < fast_end) p++; }
                        else if (sc == '(') dp++;
                        else if (sc == ')') dp--;
                    }
                } else if (ch == '<') {
                    if (*p == '<') return 0; /* un diccionario: que lo lea el intérprete en secuencia */
                    while (p < fast_end && *p != '>') p++;
                    if (p < fast_end) p++;
                } else if (ch == '%') {
                    while (p < fast_end && *p != '\n' && *p != '\r') p++;
                }
            }
            if (ad != 0) break;
            continue;
        } else if (c == '<') {
            tmp_complex = true;
            if (p[1] == '<') { /* las propiedades de BDC o DP */
                const uint8_t *lim = fast_end;
                p += 2;
                bp_saltar_dict_cr(&p, &lim, NULL);
                continue; /* sin cerrar, p queda en fast_end: el operador va a la cola */
            }
            p++;
            while (p < fast_end && *p != '>') p++;
            if (p >= fast_end) break;
            p++;
            continue;
        } else if (c == '%') {
            p++;
            while (p < fast_end && *p != '\n' && *p != '\r') p++;
            continue;
        } else {
            return 0; /* unexpected delimiter (e.g. stray ')', ']', '>') -> bail */
        }

    skip_complex_tok:
        while (p < fast_end && !(bp_cc[*p] & BP_CC_STOP)) p++;
    }

fin_trozo:
    s->tail_off = last_good_end;
    s->ok = true;
    bp_pbin_juntar_puntos(s, !bp_oc_activo(ctx->doc));
    return 0;
}

/* Worker callback: runs IN PARALLEL across 4..12 threads on decoded wave chunks. */
static int bp_pbin_on_chunk(int tid, uint64_t global_off, const uint8_t *data, size_t len, void *vctx) {
    return bp_pbin_leer_trozo(tid, global_off, data, len, (bp_pbin_ctx *)vctx, true);
}

/* La matriz de texto de cmd, BP_PBIN_TEXT_BLOCK, con sus números v. */
static inline bp_mat bp_pbin_tm(const bp_pbin_cmd *cmd, const double *v) {
    return cmd->op_code == BP_OP2('T', 'm') ? (bp_mat){v[1], v[2], v[3], v[4], v[5], v[6]} : (bp_mat){1.0, 0.0, 0.0, 1.0, v[1], v[2]};
}

#include "contenido/kripta_ordenes_anotadas.inc"
#include "fuentes/kripta_texto_adelantado.inc"

/* Las BP_PBIN_CAJA seguidas desde cmds[*ci] detrás de una ruta ya empezada (la rejilla de un plano girado, en un solo
 * trayecto): cada una, el subtrayecto cerrado que dejarían bp_pbin_m, bp_pbin_l y bp_pbin_h, copiado entero. No cambia nada
 * más que la ruta, así que lo que se mira antes de cada orden sigue igual para la siguiente. false, sin hacer nada, si la
 * primera no puede ir así; si no, *ci es la última puesta. */
static bool bp_pbin_cajas_a_ruta(bp_pbin_ctx *ctx, const bp_pbin_cmd *cmds, size_t *ci, size_t n_cmds, const double *nums) {
    bp_path *p = &ctx->path;
    if (p->pt_len == 0 || p->sub_len == 0 || p->por_aplanar || ctx->stag_n != 0 || ctx->rbatch.len != 0 ||
        p->subs[p->sub_len - 1].count_closed == 1u || bp_puntos_pendiente(&ctx->puntos)) {
        return false;
    }
#if defined(KRIPTA_C1)
    if (ctx->en_pagina && ctx->c1.lote && bp_c1_abierto(ctx->c1.lote, NULL, NULL)) return false;
#endif
    _Static_assert(sizeof(bp_pt) == 2 * sizeof(double), "un punto son dos números seguidos");
    size_t i = *ci;
    for (; i < n_cmds && cmds[i].kind == BP_PBIN_CAJA; i++) {
        const int nv = cmds[i].n_args;
        if ((p->pt_len + nv > p->pt_cap && !bp_path_grow_pts(p, nv)) ||
            (p->sub_len + 1 > p->sub_cap && !bp_path_grow_subs(p, 1))) {
            break;
        }
        const double *v = nums + cmds[i].arg_off - 2 * nv;
        memcpy(p->pts + p->pt_len, v, (size_t)nv * sizeof(bp_pt));
        p->subs[p->sub_len++] = (bp_subpath){.start = p->pt_len, .count_closed = (uint32_t)nv | BP_SUB_CLOSED_BIT};
        p->pt_len += nv;
        p->cur_x = v[0];
        p->cur_y = v[1];
    }
    if (i == *ci) return false;
    p->has_cur = true;
    *ci = i - 1;
    return true;
}

/* ¿Corta la orden la serie de rectas? Las cajas solo construyen; las piezas y la secuencia cruda deciden operador a
 * operador. */
static bool bp_pbin_corta(const bp_pbin_ctx *ctx, const bp_pbin_cmd *cmd) {
    switch (cmd->kind) {
    case BP_PBIN_TEXT_BLOCK: case BP_PBIN_POLY_FILL: return true;
    case BP_PBIN_CAJA: case BP_PBIN_PIEZAS: case BP_PBIN_RAW_SEQ: return false;
    case BP_PBIN_PUNTOS: { /* con remate que no es redondo no pintan */
        const bp_gstate *gs = &ctx->gs_stack[ctx->gs_top];
        return (cmd->n_args & BP_PBIN_PUNTOS_CIERRA) || (gs->stroke_alpha > 1e-7f && gs->line_cap == 1);
    }
    default: return bp_v4_lote_recorte(&ctx->serie, &ctx->gs_stack[ctx->gs_top], cmd->op_code) ||
                    bp_op_corta(cmd->op_code, bp_rect_batch_sin_puntos(&ctx->rbatch));
    }
}

/* bp_tk_vendra con las órdenes de s desde la i. */
static void bp_pbin_tk_vendra(bp_pbin_ctx *ctx, const bp_pbin_slot *s, size_t i, bp_tk *t, const bp_gstate *gs) {
    bool modo = false;
    int d = bp_tk_dudas(false, t, gs, ctx->doc, ctx->arena, &ctx->rc, ctx->resources, &modo);
    if (d > 0) {
        for (d = -1; d < 0 && i < s->cmds_len; i++) {
            const bp_pbin_cmd *const c = &s->cmds[i];
            const bool cruda = c->kind == BP_PBIN_RAW_SEQ;
            if (c->kind == BP_PBIN_TEXT_BLOCK) d = 0;
            if (!cruda && c->kind > BP_PBIN_STR_ARR) continue;
            if (c->op_code == BP_OP2('E', 'T') || c->op_code == BP_OP2('B', 'T') || c->op_code == BP_OP1('Q')) d = 0;
            else if (modo && c->op_code == BP_OP2('T', 'r')) d = 1;
            else if (c->op_code == BP_OP2('g', 's') && !cruda) {
                char nombre[KF_NOMBRE_MAX + 1];
                const bool cabe = c->kind == BP_PBIN_NAME && c->str_len <= KF_NOMBRE_MAX;
                if (cabe) {
                    memcpy(nombre, s->raw + c->str_off, c->str_len);
                    nombre[c->str_len] = '\0';
                }
                if (!cabe || bp_tk_gs(ctx->doc, ctx->arena, &ctx->rc, ctx->resources, nombre)) d = 1;
            } else if (c->op_code == BP_OP2('g', 's')) d = 1;
        }
        if (d < 0) d = bp_tk_dudas(true, t, gs, ctx->doc, ctx->arena, &ctx->rc, ctx->resources, &modo);
    }
    if (d != 0) t->empezado = true;
}

/* Replay pre-parsed binary commands on main thread (zero ASCII / zero float parsing). */
static void bp_pbin_replay_slot(bp_pbin_ctx *ctx, const bp_pbin_slot *s) {
    const bp_pbin_cmd *cmds = s->cmds;
    size_t n_cmds = s->cmds_len;
    const double *nums = s->nums;
    const uint8_t *raw = s->raw;
    bp_puntos_lote *puntos_prev = bp_puntos_tls;
    bp_puntos_tls = &ctx->puntos;
    bp_mascaras *mascaras_prev = bp_mascaras_tls;
    bp_mascaras_tls = &ctx->mascaras;
    bp_rs_marco *const suaves_prev = bp_rs_tls;
    bp_rs_tls = &ctx->suaves;
    bp_path *const ruta_prev = bp_kf_ruta_tls;
    bp_kf_ruta_tls = &ctx->ruta_texto;
    bp_texto_lector lector = {0};
#if defined(KRIPTA_C1)
    bp_c1_ctx *c1_prev = bp_pbin_c1_poner(ctx);
#endif

    bp_jt_estado *const jt = &bp_jt;
    bp_tk *const tk = &bp_tk_tls;
    for (size_t ci = 0; ci < n_cmds; ci++) {
        const bp_pbin_cmd *cmd = &cmds[ci];
        bp_tk_orden(tk, cmd->kind == BP_PBIN_PUNTOS || cmd->kind == BP_PBIN_PIEZAS ? BP_OP1('f') : cmd->op_code); /* las series pintan */
        if (bp_mc.tapa && (cmd->kind == BP_PBIN_NUMS || cmd->kind == BP_PBIN_NAME) && bp_oc_op(cmd->op_code) != cmd->op_code) {
            bp_pbin_exec_one_op(ctx, cmd->op_code, NULL, 0, NULL, NULL, NULL);
            continue;
        }
        if (cmd->kind != BP_PBIN_RAW_SEQ) bp_tiras_op(&ctx->fc.tiras, cmd->op_code);
        if (ctx->path.oculta && cmd->kind != BP_PBIN_RAW_SEQ && /* la secuencia cruda lo mira orden a orden */
            bp_oculta_antes_op(&ctx->path, &ctx->rbatch, ctx->stag_n, cmd->op_code)) continue;
        if (ctx->serie.n > 0 && bp_pbin_corta(ctx, cmd)) bp_pbin_serie_vaciar(ctx);
        /* Las cajas solo construyen, la secuencia cruda lo mira orden a orden y el texto, los puntos y las piezas pintan. */
        const unsigned jt_antes = jt->que;
        if (jt_antes != 0u && cmd->kind != BP_PBIN_CAJA && cmd->kind != BP_PBIN_RAW_SEQ) jt->que = 0u;
#if defined(KRIPTA_PUNTOS)
        if (ctx->puntos.vigila && ctx->serie.n == 0 && cmd->op_code == BP_OP1('q')) {
            const size_t sig = bp_pbin_puntos(ctx, s, ci);
            if (sig > ci) {
                bp_tiras_olvidar(&ctx->fc.tiras);
                ci = sig - 1;
                continue;
            }
        }
#endif
        if (cmd->kind == BP_PBIN_PIEZAS) {
            bp_pbin_piezas(ctx, s, cmd);
            continue;
        }
        if (bp_puntos_pendiente(&ctx->puntos)) {
            const bp_gstate *gs = &ctx->gs_stack[ctx->gs_top];
            if (cmd->kind == BP_PBIN_POLY_FILL && bp_pbin_sin_trayecto(ctx) && cmd->n_args <= BP_PIEZA_VERT) {
                const double *v = nums + cmd->arg_off;
                for (int k = 0; k < cmd->n_args; k++) {
                    ctx->stag_x[k] = v[2 * k];
                    ctx->stag_y[k] = v[2 * k + 1];
                }
                ctx->stag_n = cmd->n_args;
                ctx->stag_closed = true;
                if (bp_pbin_pieza(ctx, gs, cmd->op_code)) continue;
                ctx->stag_n = 0;
                ctx->stag_closed = false;
            } else if (cmd->kind == BP_PBIN_NUMS && bp_pbin_pieza(ctx, gs, cmd->op_code)) {
                continue;
            }
            /* El texto pinta; un polígono diminuto es un f con su trayecto; una secuencia cruda decide operador a
             * operador. */
            if (cmd->kind == BP_PBIN_TEXT_BLOCK) {
                bp_puntos_cortar(&ctx->puntos);
            } else if (cmd->kind != BP_PBIN_RAW_SEQ) {
                bp_puntos_antes_op(&ctx->puntos, cmd->op_code, &ctx->rbatch,
                                   cmd->kind != BP_PBIN_POLY_FILL && bp_pbin_sin_trayecto(ctx),
                                   &ctx->gs_stack[ctx->gs_top], ctx->gs_top);
            }
        }
        if (jt_antes != 0u && cmd->kind != BP_PBIN_CAJA && cmd->kind != BP_PBIN_RAW_SEQ && cmd->kind != BP_PBIN_TEXT_BLOCK) {
            jt->que = jt_antes;
            bp_jt_orden(jt, ctx->doc, cmd->op_code, ctx->gs_stack, ctx->gs_top, ctx->pending_clip == 0);
        }
#if defined(KRIPTA_C1)
        /* C1: texto, polígono diminuto u operador no diferible vacían antes el lote. */
        if (ctx->en_pagina && ctx->c1.lote && bp_c1_abierto(ctx->c1.lote, NULL, NULL)) {
            const bp_gstate *c1gs = &ctx->gs_stack[ctx->gs_top];
            if (cmd->kind == BP_PBIN_TEXT_BLOCK) {
                if (c1gs->render_mode != 3) bp_rs_ante(c1gs);
                bp_c1_vaciar(ctx->c1.lote);
            } else if (cmd->kind == BP_PBIN_POLY_FILL) {
                if (ctx->path.pt_len == 0 && ctx->stag_n == 0 && ctx->rbatch.len == 0 &&
                    ctx->pending_clip == 0 && !c1gs->smask_dict && c1gs->fill_cs != BP_CS_PATTERN &&
                    c1gs->fill_alpha > 1e-7f) {
                    const double *c1v = nums + cmd->arg_off;
                    if (bp_c1_poli_pequeno(c1gs->ctm, c1v, c1v + 1, 2, cmd->n_args)) bp_c1_vaciar(ctx->c1.lote);
                }
            } else if (cmd->kind != BP_PBIN_RAW_SEQ) {
                bp_c1_antes_op(&ctx->c1, cmd->op_code, c1gs, ctx->stag_n, ctx->stag_x, ctx->stag_y,
                               ctx->path.pt_len, ctx->rbatch.len, ctx->pending_clip);
            }
        }
#endif
        if (cmd->kind == BP_PBIN_TEXT_BLOCK) {
            bp_gstate *gs = &ctx->gs_stack[ctx->gs_top];
            const double *v = nums + cmd->arg_off;
            gs->font_size = v[0];
            gs->tm = bp_pbin_tm(cmd, v);
            gs->tlm = gs->tm;
            bp_tk_objeto(tk, !gs->tk_no); /* el bloque es un BT entero, de una cadena */
            tk->sola = true;
            if (s->piezas_n > 0 && !bp_text_is_subpixel(gs) && bp_texto_usar(ctx, (bp_pbin_slot *)s, gs, ci, &lector)) {
                bp_tk_objeto(tk, false);
                bp_kf_fin_texto(gs, ctx->surf, ctx->num_threads);
                continue;
            }
            if (!bp_text_is_subpixel(gs)) {
                const bp_relleno_ctx rel = bp_pbin_relleno(ctx);
                bp_draw_text_bytes(ctx->doc, gs, &rel, raw + cmd->str_off, cmd->str_len, ctx->surf, ctx->depth);
            } else if (s->anotado && cmd->n_args > 0) { /* los que siguen tampoco se ven */
                ci += cmd->n_args;
                v = nums + cmds[ci].arg_off;
                if (cmd->op_code == BP_OP2('T', 'm')) v += 4;
                gs->tm.e = v[1];
                gs->tm.f = v[2];
                gs->tlm = gs->tm;
            }
            bp_tk_objeto(tk, false);
            bp_kf_fin_texto(gs, ctx->surf, ctx->num_threads); /* el bloque lleva su ET */
            continue;
        }
        if (cmd->kind == BP_PBIN_CAJA) {
            const bp_gstate *gs = &ctx->gs_stack[ctx->gs_top];
            const double *v = nums + cmd->arg_off;
            if (gs->dash_len <= 0 && ctx->path.pt_len == 0 && ctx->stag_n == 0 && fabs(gs->ctm.b) < 1e-12 &&
                fabs(gs->ctm.c) < 1e-12 && bp_rect_batch_admite(&ctx->rbatch, &gs->ctm)) {
                bp_pbin_caja(ctx, gs, v[0], v[1], v[2], v[3],
                             bp_recorrido(gs, (cmd->str_len & BP_CAJA_HORARIA) != 0, false, false),
                             (cmd->str_len & BP_CAJA_DEGENERADA) != 0, true, v[-2 * cmd->n_args], v[1 - 2 * cmd->n_args]);
            } else { /* sus vértices, como están escritos (el discontinuo empieza en el primero) */
                if (bp_pbin_cajas_a_ruta(ctx, cmds, &ci, n_cmds, nums)) continue;
                v -= 2 * cmd->n_args;
                bp_pbin_m(ctx, gs, v[0], v[1]);
                for (int k = 1; k < cmd->n_args; k++) bp_pbin_l(ctx, v[2 * k], v[2 * k + 1]);
                bp_pbin_h(ctx, gs);
            }
            continue;
        }
        if (cmd->kind == BP_PBIN_POLY_FILL) {
            bp_gstate *gs = &ctx->gs_stack[ctx->gs_top];
            const double *v = nums + cmd->arg_off;
            int nv = cmd->n_args;
            const bool cerrado = !(cmd->str_len & BP_POLI_ABIERTO);
            /* lo que se ha visto al leerlo, si la CTM es la que se suponía */
            const bp_poli_visto *visto = s->anotado && cmd->str_off != 0 && memcmp(&gs->ctm, &s->ctm, sizeof(bp_mat)) == 0
                                             ? &s->polis[cmd->str_off - 1] : NULL;
            if (!bp_puntos_pendiente(&ctx->puntos) && bp_pbin_sin_trayecto(ctx) && ctx->pending_clip == 0 && bp_t3_nivel <= 0 &&
                (visto ? (cmd->str_len & BP_POLI_CERCA) != 0 : bp_poli_cerca(&gs->ctm, v, nv)) &&
                bp_piezas_pintura(&ctx->puntos, gs, false, ctx->surf)) {
                bp_pieza_primera(&ctx->puntos, gs, gs->fill_rgb);
            }
            if (ctx->path.pt_len == 0 && ctx->path.faltan_cajas == 0 && ctx->stag_n == 0 && ctx->rbatch.len == 0 &&
                ctx->pending_clip == 0 && !gs->smask_dict && gs->fill_cs != BP_CS_PATTERN) {
                if (gs->fill_alpha <= 1e-7f) continue;
                const bp_poli_visto pv = visto ? *visto : bp_poli_ver(&gs->ctm, v, nv, cerrado, ctx->surf);
                if (pv.idx >= 0 && (!gs->clip_mask || gs->clip_mask[pv.idx])) {
#ifdef KRIPTA_A70 /* A70 */
                    if (a70_tls) {
                        a70_pix(a70_tls, pv.idx, gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2],
                                gs->fill_alpha * pv.cov, gs->bm);
                    } else
#endif /* A70 */
                    bp_composite_pixel(ctx->surf, pv.idx,
                                       gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2],
                                       gs->fill_alpha * pv.cov, gs->bm);
                }
                if (pv.idx != BP_POLI_GRANDE && !(pv.idx == BP_POLI_FUERA && bp_poli_en_la_orilla(&gs->ctm, v, nv, cerrado, ctx->surf))) {
                    if (pv.idx == BP_POLI_FUERA && bp_c1_hay()) {
                        double dx[16], dy[16], x0, y0, x1, y1;
                        BP_X86_FN(bp_poli_px)(&gs->ctm, v, v + 1, 2, nv, cerrado, dx, dy, &x0, &y0, &x1, &y1);
                        bp_poli_sin_ver(gs, ctx->surf, ctx->depth, x0, y0, x1, y1);
                    }
                    continue;
                }
            }
            if (ctx->rbatch.len > 0) bp_rect_batch_flush_to_path(&ctx->rbatch, &ctx->path);
            bp_pbin_flush_stag(ctx);
            bp_path_move(&ctx->path, v[0], v[1]);
            for (int k = 1; k < nv; k++) bp_path_line(&ctx->path, v[k * 2], v[k * 2 + 1]);
            if (cerrado) bp_path_close(&ctx->path);
            if (!bp_mc.tapa && (gs->fill_alpha > 1e-7f || gs->fill_cs == BP_CS_PATTERN)) {
                bp_jt_rellenar(ctx->pending_clip);
                bp_paint_fill(ctx->doc, ctx->arena, &ctx->rc, &ctx->fc, ctx->resources, gs,
                              &ctx->path, false, ctx->base_ctm, ctx->surf, ctx->num_threads, ctx->depth);
            }
            if (ctx->pending_clip != 0) {
                bp_apply_pending_clip(gs, &ctx->path, ctx->pending_clip, ctx->surf->w, ctx->surf->h, ctx->num_threads);
                ctx->pending_clip = 0;
            }
            bp_path_reset(&ctx->path);
            continue;
        }
#if defined(KRIPTA_PUNTOS)
        if (cmd->kind == BP_PBIN_PUNTOS) {
            const size_t sig = bp_pbin_puntos(ctx, s, ci);
            if (sig > ci) ci = sig - 1;
            else bp_pbin_trazar_puntos(ctx, cmd, nums);
            continue;
        }
#endif
        if (cmd->kind == BP_PBIN_RAW_SEQ) {
            bp_pbin_exec_raw_slice(ctx, raw + cmd->str_off, cmd->str_len, raw + s->raw_len);
            continue;
        }
        bp_gstate *gs = &ctx->gs_stack[ctx->gs_top];
        const double *a = nums ? nums + cmd->arg_off : NULL; /* NULL: un tramo sin ningún número */
        int na = cmd->n_args;

#if defined(KRIPTA_A2)
        /* A2: una Bézier recta es exactamente `x3 y3 l` (kripta_path_normalizar.inc). */
        uint32_t a2_op = cmd->op_code;
        if (a2_es_curva(a2_op) && cmd->kind == BP_PBIN_NUMS) {
            double a2x, a2y;
            if (a2_punto_actual(ctx->stag_n, ctx->stag_closed, ctx->stag_x, ctx->stag_y, ctx->rbatch.len,
                                &ctx->path, &a2x, &a2y) &&
                a2_curva_recta(a2_op, a, na, a2x, a2y)) {
                a2_op = BP_OP1('l');
            }
        }
        switch (a2_op) {
#else
        switch (cmd->op_code) {
#endif
        case BP_OP1('m'):
            if (na >= 2) bp_pbin_m(ctx, gs, a[na - 2], a[na - 1]);
            break;
        case BP_OP1('l'):
            if (na >= 2) bp_pbin_l(ctx, a[na - 2], a[na - 1]);
            break;
        case BP_OP2('r', 'e'):
            if (na >= 4) {
                double x = a[na - 4], y = a[na - 3], w = a[na - 2], h = a[na - 1];
                if (ctx->stag_n == 0 && fabs(gs->ctm.b) < 1e-12 && fabs(gs->ctm.c) < 1e-12) {
                    double dx0 = gs->ctm.a * x + gs->ctm.e;
                    double dx1 = gs->ctm.a * (x + w) + gs->ctm.e;
                    double dy0 = gs->ctm.d * y + gs->ctm.f;
                    double dy1 = gs->ctm.d * (y + h) + gs->ctm.f;
                    if (dx0 > dx1) { double t = dx0; dx0 = dx1; dx1 = t; }
                    if (dy0 > dy1) { double t = dy0; dy0 = dy1; dy1 = t; }
                    double pad = gs->line_width * bp_mat_scale(gs->ctm) * 2.0 + 4.0;
                    if (pad < 8.0) pad = 8.0;
                    const double u[4] = {w < 0.0 ? x + w : x, h < 0.0 ? y + h : y, w < 0.0 ? x : x + w, h < 0.0 ? y : y + h};
                    if (bp_caja_sin_ver(&ctx->path, ctx->surf, dx0, dy0, dx1, dy1, pad, u, bp_recorrido_re(gs, w, h))) {
                        bp_caja_fuera(&ctx->rbatch, &ctx->path, dx0, dy0, dx1, dy1, pad, bp_recorrido_re(gs, w, h));
                        bp_caja_oculta(&ctx->path, &ctx->rbatch, x, y);
                        break;
                    }
                    if (ctx->path.pt_len == 0 && bp_rect_batch_admite(&ctx->rbatch, &gs->ctm)) {
                        bp_rect_batch_exacta(&ctx->rbatch, &ctx->path, x, y, w, h, x, y);
                        bp_rect_batch_push(&ctx->rbatch, dx0, dy0, dx1, dy1,
                                           bp_recorrido_re(gs, w, h), w == 0.0 && h == 0.0 ? (const double[2]){x, y} : NULL);
                        bp_caja_al_lote(&ctx->path, &ctx->rbatch, x, y);
                        break;
                    }
                }
                if (ctx->rbatch.len > 0) bp_rect_batch_flush_to_path(&ctx->rbatch, &ctx->path);
                bp_pbin_flush_stag(ctx);
                bp_path_rect(&ctx->path, x, y, w, h);
            }
            break;
        case BP_OP1('h'):
            bp_pbin_h(ctx, gs);
            break;
        case BP_OP1('f'):
        case BP_OP1('F'):
            bp_pbin_f(ctx, gs);
            break;
        case BP_OP1('S'):
            bp_pbin_empezar(ctx, gs, true);
            if (ctx->stag_n == 0 && ctx->rbatch.len > 0 && ctx->path.pt_len == 0 && ctx->pending_clip == 0 &&
                (gs->stroke_alpha <= 1e-7f || bp_rect_batch_paint_stroke(&ctx->rbatch, gs, ctx->surf))) {
                ctx->rbatch.len = 0;
                ctx->rbatch.degenerados = 0;
                bp_path_sin_cajas(&ctx->path);
                break;
            }
            bp_pbin_trazar(ctx);
            break;
        case BP_OP1('q'):
            bp_gs_q(ctx->gs_stack, &ctx->gs_top, BP_PAGINA_GSTATE, &ctx->hondos, false);
            break;
        case BP_OP1('Q'):
            if (bp_gs_hondos_Q(&ctx->hondos, gs)) break;
            if (ctx->gs_top > 0 &&
                !(bp_oc_activo(ctx->doc) && bp_oc_restaurar(ctx->gs_stack, &ctx->gs_top, ctx->surf))) {
                bp_rs_cerrar(gs);
                bp_gstate_clip_retirar(gs);
                ctx->gs_top--;
            }
            break;
        case BP_OP2('c', 'm'):
            if (na >= 6) {
                bp_mat m = {a[na - 6], a[na - 5], a[na - 4], a[na - 3], a[na - 2], a[na - 1]};
                gs->ctm = bp_cm(m, gs->ctm);
            }
            break;
        case BP_OP1('w'):
            if (na >= 1) gs->line_width = a[na - 1] >= 0.0 ? a[na - 1] : 0.0;
            break;
        case BP_OP1('g'):
            if (na >= 1) {
                float gv = bp_clampf((float)a[na - 1], 0.0f, 1.0f);
                gs->fill_cs = BP_CS_GRAY; gs->fill_cs_obj = NULL;
                gs->fill_rgb[0] = gs->fill_rgb[1] = gs->fill_rgb[2] = gv;
            }
            break;
        case BP_OP1('G'):
            if (na >= 1) {
                float gv = bp_clampf((float)a[na - 1], 0.0f, 1.0f);
                gs->stroke_cs = BP_CS_GRAY; gs->stroke_cs_obj = NULL;
                gs->stroke_rgb[0] = gs->stroke_rgb[1] = gs->stroke_rgb[2] = gv;
            }
            break;
        case BP_OP2('r', 'g'):
            if (na >= 3) {
                gs->fill_cs = BP_CS_RGB; gs->fill_cs_obj = NULL;
                gs->fill_rgb[0] = bp_clampf((float)a[na - 3], 0.0f, 1.0f);
                gs->fill_rgb[1] = bp_clampf((float)a[na - 2], 0.0f, 1.0f);
                gs->fill_rgb[2] = bp_clampf((float)a[na - 1], 0.0f, 1.0f);
            }
            break;
        case BP_OP2('R', 'G'):
            if (na >= 3) {
                gs->stroke_cs = BP_CS_RGB; gs->stroke_cs_obj = NULL;
                gs->stroke_rgb[0] = bp_clampf((float)a[na - 3], 0.0f, 1.0f);
                gs->stroke_rgb[1] = bp_clampf((float)a[na - 2], 0.0f, 1.0f);
                gs->stroke_rgb[2] = bp_clampf((float)a[na - 1], 0.0f, 1.0f);
            }
            break;
        case BP_OP2('c', 's'):
        case BP_OP2('C', 'S'):
            if (cmd->kind == BP_PBIN_NAME && s->anotado && cmd->arg_off != 0) { /* como bp_cs_operador */
                const bool trazo = cmd->op_code == BP_OP2('C', 'S');
                *(trazo ? &gs->stroke_cs : &gs->fill_cs) = (bp_cs_kind)(cmd->arg_off - 1u);
                *(trazo ? &gs->stroke_cs_obj : &gs->fill_cs_obj) = NULL;
                float *const rgb = trazo ? gs->stroke_rgb : gs->fill_rgb;
                rgb[0] = rgb[1] = rgb[2] = 0.0f;
            } else if (cmd->kind == BP_PBIN_NAME) {
                char nombre[64];
                const size_t n = cmd->str_len < sizeof(nombre) - 1 ? cmd->str_len : sizeof(nombre) - 1;
                memcpy(nombre, raw + cmd->str_off, n);
                nombre[n] = '\0';
                bp_cs_operador(ctx->doc, ctx->arena, &ctx->rc, &ctx->fc, ctx->resources, nombre,
                               cmd->op_code == BP_OP2('C', 'S'), gs);
            }
            break;
        case BP_OP2('s', 'c'):
        case BP_OP3('s', 'c', 'n'):
            if (cmd->kind == BP_PBIN_NAME) {
                size_t cp = cmd->str_len < sizeof(gs->fill_pat_name) - 1 ? cmd->str_len : sizeof(gs->fill_pat_name) - 1;
                memcpy(gs->fill_pat_name, raw + cmd->str_off, cp);
                gs->fill_pat_name[cp] = '\0';
                bp_eval_color_incoloro(ctx->doc, ctx->arena, &ctx->fc, gs->fill_cs, gs->fill_cs_obj, a, na, gs->fill_rgb);
            } else if (gs->fill_cs == BP_CS_RGB && na >= 3) {
                gs->fill_rgb[0] = bp_clampf((float)a[na - 3], 0.0f, 1.0f);
                gs->fill_rgb[1] = bp_clampf((float)a[na - 2], 0.0f, 1.0f);
                gs->fill_rgb[2] = bp_clampf((float)a[na - 1], 0.0f, 1.0f);
            } else if (gs->fill_cs == BP_CS_GRAY && na >= 1) {
                float gv = bp_clampf((float)a[na - 1], 0.0f, 1.0f);
                gs->fill_rgb[0] = gs->fill_rgb[1] = gs->fill_rgb[2] = gv;
            } else {
                bp_eval_color(ctx->doc, ctx->arena, &ctx->fc, gs->fill_cs, gs->fill_cs_obj, a, na, gs->fill_rgb);
            }
            break;
        case BP_OP2('S', 'C'):
        case BP_OP3('S', 'C', 'N'):
            if (cmd->kind == BP_PBIN_NAME) {
                size_t cp = cmd->str_len < sizeof(gs->stroke_pat_name) - 1 ? cmd->str_len : sizeof(gs->stroke_pat_name) - 1;
                memcpy(gs->stroke_pat_name, raw + cmd->str_off, cp);
                gs->stroke_pat_name[cp] = '\0';
                bp_eval_color_incoloro(ctx->doc, ctx->arena, &ctx->fc, gs->stroke_cs, gs->stroke_cs_obj, a, na, gs->stroke_rgb);
            } else if (gs->stroke_cs == BP_CS_RGB && na >= 3) {
                gs->stroke_rgb[0] = bp_clampf((float)a[na - 3], 0.0f, 1.0f);
                gs->stroke_rgb[1] = bp_clampf((float)a[na - 2], 0.0f, 1.0f);
                gs->stroke_rgb[2] = bp_clampf((float)a[na - 1], 0.0f, 1.0f);
            } else if (gs->stroke_cs == BP_CS_GRAY && na >= 1) {
                float gv = bp_clampf((float)a[na - 1], 0.0f, 1.0f);
                gs->stroke_rgb[0] = gs->stroke_rgb[1] = gs->stroke_rgb[2] = gv;
            } else {
                bp_eval_color(ctx->doc, ctx->arena, &ctx->fc, gs->stroke_cs, gs->stroke_cs_obj, a, na, gs->stroke_rgb);
            }
            break;
        case BP_OP2('B', 'T'):
            gs->tm = bp_mat_identity();
            gs->tlm = bp_mat_identity();
            bp_tk_objeto(tk, !gs->tk_no);
            bp_pbin_tk_vendra(ctx, s, ci + 1, tk, gs);
            break;
        case BP_OP2('E', 'T'):
            bp_tk_objeto(tk, false);
            bp_kf_fin_texto(gs, ctx->surf, ctx->num_threads);
            break;
        case BP_OP2('T', 'd'):
            if (na >= 2) {
                gs->tlm = bp_td(a[na - 2], a[na - 1], gs->tlm);
                gs->tm = gs->tlm;
            }
            break;
        case BP_OP2('T', 'f'):
            if (cmd->kind == BP_PBIN_NAME && na >= 1) {
                gs->font_size = a[na - 1];
                const uint8_t *fn = raw + cmd->str_off;
                size_t fl = cmd->str_len;
                if (gs->font_res_dict != ctx->resources ||
                    fl >= sizeof(gs->font_name) ||
                    memcmp(gs->font_name, fn, fl) != 0 ||
                    gs->font_name[fl] != '\0') {
                    char *largo = NULL;
                    if (fl <= KF_NOMBRE_MAX) {
                        memcpy(gs->font_name, fn, fl);
                        gs->font_name[fl] = '\0';
                    } else {
                        if (!(largo = (char *)malloc(fl + 1))) break;
                        memcpy(largo, fn, fl);
                        largo[fl] = '\0';
                        bp_kf_nombre(gs->font_name, largo);
                    }
                    gs->font_res_dict = ctx->resources;
                    bp_val *fdict = bp_res_lookup(&ctx->rc, ctx->doc, ctx->arena, ctx->resources, "Font",
                                                  largo ? largo : gs->font_name);
                    free(largo);
                    bp_t3_tf(ctx->doc, ctx->arena, gs, fdict, ctx->resources, ctx->depth);
                }
            }
            break;
        case BP_OP2('T', 'm'):
            if (na >= 6) {
                bp_mat t = {a[na - 6], a[na - 5], a[na - 4], a[na - 3], a[na - 2], a[na - 1]};
                gs->tm = t;
                gs->tlm = t;
            }
            break;
        case BP_OP2('T', 'j'):
        case BP_OP2('T', 'J'):
            if (cmd->kind == (cmd->op_code == BP_OP2('T', 'j') ? BP_PBIN_STR : BP_PBIN_STR_ARR)) {
                if (na && bp_text_is_subpixel(gs)) break;
                tk->sola = na != 0;
                const bp_relleno_ctx rel = bp_pbin_relleno(ctx);
                bp_draw_text_bytes(ctx->doc, gs, &rel, raw + cmd->str_off, cmd->str_len, ctx->surf, ctx->depth);
            }
            break;
        default: {
            if (cmd->op_code == BP_OP2('f', '*')) {
                bp_pbin_empezar(ctx, gs, false);
                if (bp_rellenar_par_impar(&ctx->rbatch, &ctx->path, gs, ctx->surf, ctx->pending_clip, ctx->stag_n, 0, ctx->depth)) break;
            }
            if (ctx->rbatch.len > 0) bp_rect_batch_antes_op(&ctx->rbatch, &ctx->path, cmd->op_code, gs, ctx->pending_clip, ctx->stag_n);
            bp_pbin_flush_stag(ctx);
            bp_op_val cops[20];
            int cn = 0;
            if (cmd->kind == BP_PBIN_NAME) {
                size_t off = ctx->tb.str_len;
                if (off + cmd->str_len + 1 <= ctx->tb.str_cap) {
                    memcpy(ctx->tb.str_buf + off, raw + cmd->str_off, cmd->str_len);
                    ctx->tb.str_buf[off + cmd->str_len] = '\0';
                    ctx->tb.str_len += cmd->str_len + 1;
                    cops[cn].kind = TOK_NAME;
                    cops[cn].u.str.off = off;
                    cops[cn].u.str.len = cmd->str_len;
                    cn++;
                }
            } else if (cmd->kind == BP_PBIN_STR) {
                size_t off = ctx->tb.str_len;
                if (off + cmd->str_len <= ctx->tb.str_cap) {
                    if (cmd->str_len > 0) memcpy(ctx->tb.str_buf + off, raw + cmd->str_off, cmd->str_len);
                    ctx->tb.str_len += cmd->str_len;
                    cops[cn].kind = TOK_STR;
                    cops[cn].u.str.off = off;
                    cops[cn].u.str.len = cmd->str_len;
                    cn++;
                }
            }
            for (int k = 0; k < na && cn < 20; k++) {
                cops[cn].kind = TOK_NUM;
                cops[cn].u.num = a[k];
                cn++;
            }
            bp_exec_cold_op(ctx->doc, ctx->arena, &ctx->rc, &ctx->fc, ctx->resources,
                            ctx->base_ctm, ctx->surf, ctx->num_threads, ctx->depth,
                            ctx->gs_stack, &ctx->gs_top, &ctx->path, &ctx->pending_clip,
                            cops, cn, &ctx->tb, cmd->op_code);
            if (ctx->tb.str_len || ctx->tb.arr_len) bp_tok_buf_reset(&ctx->tb);
            break;
        }
        }
    }
#if defined(KRIPTA_C1)
    bp_c1_tls = c1_prev;
#endif
    bp_puntos_tls = puntos_prev;
    bp_mascaras_tls = mascaras_prev;
    bp_rs_tls = suaves_prev;
    bp_kf_ruta_tls = ruta_prev;
}

/* Lo que ctx tiene en memoria, salvo sus ranuras y él mismo. */
static inline __attribute__((always_inline)) void bp_pbin_soltar(bp_pbin_ctx *ctx) {
    free(ctx->seam_buf);
    bp_rs_cerrar_desde(&ctx->suaves, 0);
    bp_rs_liberar(&ctx->suaves);
    bp_gs_hondos_liberar(&ctx->hondos);
    while (ctx->gs_top >= 0) {
        bp_gstate_clip_soltar(&ctx->gs_stack[ctx->gs_top]);
        ctx->gs_top--;
    }
    bp_mascaras_liberar(&ctx->mascaras);
    bp_func_cache_destroy(&ctx->fc);
    free(ctx->rbatch.rects);
    free(ctx->rbatch.rects16);
    free(ctx->rbatch.recorridos);
    free(ctx->rbatch.deg);
    bp_path_free(&ctx->path);
    bp_path_free(&ctx->ruta_texto);
    bp_tok_buf_free(&ctx->tb);
}

#ifndef KRIPTA_K5
/* Coordinating-thread wave callback: verifies seams and replays all pre-parsed chunks in order. */
static int bp_pbin_on_wave(uint64_t total_out_so_far, void *vctx) {
    (void)total_out_so_far;
    bp_pbin_ctx *ctx = (bp_pbin_ctx *)vctx;
    for (int t = 0; t < ctx->n_slots; t++) {
        bp_pbin_slot *s = &ctx->slots[t];
        if (!s->active) continue;
        s->active = false;

        if (s->ok) {
            /* Combine previous tail + this chunk's head_off into seam_buf */
            if (s->head_off > 0) {
                if (!bp_pbin_seam_reserve(ctx, ctx->seam_len + s->head_off)) return -1;
                memcpy(ctx->seam_buf + ctx->seam_len, s->raw, s->head_off);
                ctx->seam_len += s->head_off;
            }
            bool seam_clean = false;
            bp_pbin_scan_seam(ctx->seam_buf, ctx->seam_len, &seam_clean);
            if (seam_clean) {
                bp_pbin_exec_seam(ctx, ctx->seam_len);
                bp_pbin_replay_slot(ctx, s);
                size_t tlen = s->raw_len - s->tail_off;
                if (tlen > 0) {
                    if (!bp_pbin_seam_reserve(ctx, tlen)) return -1;
                    memcpy(ctx->seam_buf, s->raw + s->tail_off, tlen);
                    ctx->seam_len = tlen;
                }
                continue;
            }
            /* Seam was not clean (e.g. split inside string/comment/array): append remainder and execute sequentially */
            size_t rem_len = s->raw_len - s->head_off;
            if (rem_len > 0) {
                if (!bp_pbin_seam_reserve(ctx, ctx->seam_len + rem_len)) return -1;
                memcpy(ctx->seam_buf + ctx->seam_len, s->raw + s->head_off, rem_len);
                ctx->seam_len += rem_len;
            }
        } else {
            if (s->raw_len > 0) {
                if (!bp_pbin_seam_reserve(ctx, ctx->seam_len + s->raw_len)) return -1;
                memcpy(ctx->seam_buf + ctx->seam_len, s->raw, s->raw_len);
                ctx->seam_len += s->raw_len;
            }
        }

        bool dummy_clean = false;
        size_t safe_end = bp_pbin_scan_seam(ctx->seam_buf, ctx->seam_len, &dummy_clean);
        bp_pbin_exec_seam(ctx, safe_end);
    }
    return 0;
}

static int bp_try_exec_content_stream_parallel(bp_doc *doc, bp_arena *arena,
                                               const bp_val *stm, const bp_val *resources,
                                               bp_mat base_ctm, bp_surface *surf,
                                               int num_threads, int depth) {
    if (!doc || !stm || stm->type != BP_VAL_STREAM || !surf || !surf->rgba) return 1;
    size_t off = stm->u.stream.data_off;
    size_t len = stm->u.stream.data_len;
    if (off > doc->data_len || len > doc->data_len - off || len < 4u * 1024u * 1024u) return 1;

    const bp_val *dict = stm->u.stream.dict;
    bp_val *filter_val = dict ? bp_dict_get_resolved(doc, arena, dict, "Filter") : NULL;
    bp_val *dp_val = dict ? bp_dict_get_resolved(doc, arena, dict, "DecodeParms") : NULL;
    if (!dp_val && dict) dp_val = bp_dict_get_resolved(doc, arena, dict, "DP");

    bool is_flate = false;
    if (filter_val && filter_val->type == BP_VAL_NAME) {
        if (strcmp(filter_val->u.str.s, "FlateDecode") == 0 || strcmp(filter_val->u.str.s, "Fl") == 0) {
            is_flate = true;
        }
    } else if (filter_val && filter_val->type == BP_VAL_ARRAY && filter_val->u.arr.len == 1) {
        bp_val *fv = bp_resolve(doc, arena, filter_val->u.arr.items[0]);
        if (fv && fv->type == BP_VAL_NAME &&
            (strcmp(fv->u.str.s, "FlateDecode") == 0 || strcmp(fv->u.str.s, "Fl") == 0)) {
            is_flate = true;
        }
        if (dp_val && dp_val->type == BP_VAL_ARRAY && dp_val->u.arr.len > 0) {
            dp_val = bp_resolve(doc, arena, dp_val->u.arr.items[0]);
        }
    }
    if (!is_flate) return 1;
    if (dp_val && dp_val->type == BP_VAL_DICT) {
        int pred = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dp_val, "Predictor"), 1);
        if (pred > 1) return 1;
    }

    int nt = num_threads;
    if (nt > 14) nt = 14;
    if (nt < 4) return 1;

    bp_pbin_ctx *ctx = (bp_pbin_ctx *)calloc(1, sizeof(bp_pbin_ctx));
    if (!ctx) return 1;
    ctx->doc = doc;
    ctx->arena = arena;
    ctx->resources = resources;
    ctx->base_ctm = base_ctm;
    ctx->surf = surf;
    ctx->num_threads = num_threads;
    ctx->depth = depth;
    ctx->en_pagina = depth == 0;
    ctx->n_slots = nt;
    bp_gstate_init_default(&ctx->gs_stack[0], base_ctm);
    bp_path_init(&ctx->path);
    ctx->path.curvas = &ctx->curvas;
    bp_rect_batch_iniciar(&ctx->rbatch, surf);
    bp_tok_buf_init(&ctx->tb);
    bp_puntos_iniciar(&ctx->puntos, surf);
    bp_mascaras_iniciar(&ctx->mascaras, surf);
    bp_rs_iniciar(&ctx->suaves, ctx->gs_stack, BP_PAGINA_GSTATE, &ctx->hondos, surf, &ctx->serie, num_threads, ctx->depth, doc->mem_budget_bytes);
    bp_jt.que = 0u;

    bp_par_flate_opts o;
    memset(&o, 0, sizeof(o));
    if (doc->owns_mmap && doc->fd >= 0) {
        o.use_pread = true;
        o.fd = doc->fd;
        o.file_off = off;
    } else {
        o.src = doc->data + off;
    }
    o.src_len = len;
    o.num_threads = nt;
    o.chunk_comp_bytes = (doc->mem_budget_bytes >= 512u * 1024u * 1024u) ? (320u * 1024u) : (256u * 1024u);
    o.on_chunk = bp_pbin_on_chunk;
    o.on_wave = bp_pbin_on_wave;
    o.ctx = ctx;

    uint64_t total_out = 0;
    int rc = bp_par_flate_run(&o, &total_out);
    if (rc == 0) bp_pbin_exec_seam(ctx, ctx->seam_len);
    bp_pbin_serie_vaciar(ctx);
    bp_v4_lote_liberar(&ctx->serie);
    bp_puntos_liberar(&ctx->puntos); /* compone la racha abierta */

    for (int t = 0; t < BP_PBIN_MAX_SLOTS; t++) {
        free(ctx->slots[t].cmds);
        free(ctx->slots[t].nums);
    }
    bp_pbin_soltar(ctx);
    free(ctx);
    return rc;
}
#else /* KRIPTA_K5 */
/* ==================== K5: large /Contents (one or more streams) through pbin ====================
 * Kripta Studios optimisation contribution, 2026-12-18.
 *
 * Reference semantics (bp_content_reader): the page content is the concatenation, in
 * array order, of the segments bp_cr_init accepts (raw / Flate / other-decoded; invalid
 * descriptors dropped), with exactly one ' ' emitted after every segment that opened
 * successfully when more segments follow. Tokens never merge across streams; strings,
 * arrays, operands, paths, BT/ET, q/Q and clips DO carry across streams.
 *
 * K5 reproduces that byte sequence for one persistent bp_pbin_ctx (gstate stack, path,
 * rect batch, staged polygon, pending clip, token buffer, seam buffer). Large Flate
 * segments run through bp_par_flate_run with the unchanged bp_pbin_on_chunk; a K5 copy
 * of on_wave additionally tracks how many uncompressed bytes were absorbed, reserves
 * seam memory before executing anything, and checks chunk contiguity. Small, raw or
 * rejected segments are fed sequentially into the same seam + bp_pbin_exec_raw_slice
 * interpreter. If the parallel decoder fails mid-segment, the segment is resumed with
 * the sequential inflater from the exact absorbed byte, so nothing is painted twice and
 * control never returns to the original interpreter once drawing has started.
 * Preflight declines (nothing painted, original path used) for other filters/predictors
 * or when the parallel share is too small to pay off. */

#define BP_K5_SEQ_BLOCK (256u * 1024u)

typedef struct bp_k5_ctx {
    bp_pbin_ctx base;      /* MUST stay first: pbin callbacks receive &base */
    uint64_t consumed;     /* bytes of the current segment absorbed by the interpreter */
    uint64_t queda;        /* lo que se podía inflar al empezar el segmento: como en bp_content_reader */
    bool cortado;          /* el segmento ha llegado ahí */
    size_t tope;           /* también como en bp_content_reader */
    const bp_cr_seg *segs; /* los n_segs que se leen */
    int n_segs;
    size_t scan_gate;      /* amortises seam rescans while feeding sequentially */
    size_t wave_gate;      /* K5_TOPE: lo mismo en las olas */
    bool fatal;            /* allocation failure: conservative stop, no repaint */
} bp_k5_ctx;


#if defined(KRIPTA_K5_TOPE)
/* K5_TOPE: una costura sin punto seguro de más de 1 MiB (flujo corrupto)
 * no se vuelve a explorar en cada ola hasta que doble, como en bp_k5_drain; mientras, la ranura entera va a la
 * costura (mismos bytes y orden: misma secuencia de operadores, ejecutada en serie). */
static inline bool bp_k5_tope_salta(const bp_k5_ctx *k) {
    return k->base.seam_len > (1u << 20) && k->base.seam_len < k->wave_gate;
}
static inline void bp_k5_tope_fija(bp_k5_ctx *k) {
    size_t n = k->base.seam_len;
    k->wave_gate = n > (1u << 20) ? (n <= SIZE_MAX / 2u ? n * 2u : SIZE_MAX) : 0;
}
#else
#define bp_k5_tope_salta(k) false
#define bp_k5_tope_fija(k) ((void)0)
#endif /* KRIPTA_K5_TOPE */
static void bp_k5_feed(bp_k5_ctx *k, const uint8_t *data, size_t len);
/* Ejecuta la costura hasta su último operador. Los blancos y comentarios que queden detrás, si son muchos, se cambian por lo
 * mínimo que se lee igual: megas de ellos se quedarían en memoria hasta el operador siguiente. */
#define BP_K5_COLA (64u * 1024u)
static void bp_k5_ejecutar(bp_pbin_ctx *ctx) {
    bool clean = false;
    bp_pbin_cola cola;
    const size_t safe_end = bp_pbin_scan_seam_cola(ctx->seam_buf, ctx->seam_len, &clean, &cola);
    const bool muchos = ctx->seam_len - cola.ini > BP_K5_COLA;
    bp_pbin_exec_seam(ctx, safe_end);
    if (!muchos) return;
    ctx->seam_len = cola.ini - safe_end;
    ctx->seam_buf[ctx->seam_len++] = cola.comentario ? '%' : ' ';
    if (cola.comentario && !cola.abierto) ctx->seam_buf[ctx->seam_len++] = '\n';
}
/* Al llegar a queda, la primera vez: lo que era de blancos y comentarios no se cuenta. Desde ahí ya no se infla con varios hilos. */
static __attribute__((noinline)) void bp_k5_ampliar(bp_k5_ctx *k) {
    k->queda += bp_largo_medir(k->base.doc, k->segs, k->n_segs, k->tope, NULL) - k->tope;
    k->tope = 0;
}
/* Absorbe una ranura contigua a lo consumido: costura, y sus órdenes si la costura queda cerrada. -1: sin memoria
 * (k->fatal), o no se puede inflar más (k->cortado). La costura se reserva entera antes de ejecutar nada. */
static inline __attribute__((always_inline)) int bp_k5_absorbe(bp_k5_ctx *k, const bp_pbin_slot *s) {
    bp_pbin_ctx *ctx = &k->base;
    if (s->raw_len > k->queda - k->consumed) {
        if (k->tope > 0) {
            bp_k5_ampliar(k);
            if (s->raw_len <= k->queda - k->consumed) return -1; /* sigue en serie: aquí ocuparía lo que infla cada hilo */
        }
        bp_k5_feed(k, s->raw, (size_t)(k->queda - k->consumed));
        k->consumed = k->queda;
        k->cortado = true;
        return -1;
    }
    size_t need = ctx->seam_len + s->raw_len;
    if (need < ctx->seam_len || !bp_pbin_seam_reserve(ctx, need)) {
        k->fatal = true;
        return -1;
    }
    bool tope = bp_k5_tope_salta(k); /* K5_TOPE */
    if (s->ok && !tope) {
        if (s->head_off > 0) {
            memcpy(ctx->seam_buf + ctx->seam_len, s->raw, s->head_off);
            ctx->seam_len += s->head_off;
        }
        bool seam_clean = false;
        bp_pbin_scan_seam(ctx->seam_buf, ctx->seam_len, &seam_clean);
        if (seam_clean) {
            bp_pbin_exec_seam(ctx, ctx->seam_len);
            bp_pbin_replay_slot(ctx, s);
            size_t tlen = s->raw_len - s->tail_off;
            if (tlen > 0) memcpy(ctx->seam_buf, s->raw + s->tail_off, tlen);
            ctx->seam_len = tlen;
            k->consumed += s->raw_len;
            return 0;
        }
        size_t rem_len = s->raw_len - s->head_off;
        if (rem_len > 0) {
            memcpy(ctx->seam_buf + ctx->seam_len, s->raw + s->head_off, rem_len);
            ctx->seam_len += rem_len;
        }
    } else {
        if (s->raw_len > 0) {
            memcpy(ctx->seam_buf + ctx->seam_len, s->raw, s->raw_len);
            ctx->seam_len += s->raw_len;
        }
    }
    if (!tope) {
        bp_k5_ejecutar(ctx);
        bp_k5_tope_fija(k); /* K5_TOPE */
    }
    k->consumed += s->raw_len;
    return 0;
}

/* Same algorithm as bp_pbin_on_wave, plus: contiguity check, worst-case seam reservation
 * before any execution of a slot, and exact accounting of absorbed bytes for resume. */
static int bp_k5_on_wave(uint64_t total_out_so_far, void *vctx) {
    (void)total_out_so_far;
    bp_k5_ctx *k = (bp_k5_ctx *)vctx; /* vctx == &k->base, first member */
    bp_pbin_ctx *ctx = &k->base;
    int rc = 0;
    for (int t = 0; t < ctx->n_slots; t++) {
        bp_pbin_slot *s = &ctx->slots[t];
        if (!s->active) continue;
        s->active = false;
        if (rc != 0) continue;
        if (s->global_off != k->consumed || s->head_off > s->raw_len ||
            s->tail_off > s->raw_len || s->head_off > s->tail_off) {
            rc = -1;
            continue;
        }
        rc = bp_k5_absorbe(k, s);
    }
    return rc;
}

/* Execute the seam up to its last clean top-level operator; the rest stays pending. */
static void bp_k5_drain(bp_k5_ctx *k, bool force) {
    bp_pbin_ctx *ctx = &k->base;
    if (ctx->seam_len == 0) { k->scan_gate = 0; return; }
    if (!force && ctx->seam_len < k->scan_gate) return;
    bp_k5_ejecutar(ctx);
    /* Long unclean tails (huge string, inline image) are rescanned only after doubling,
     * which keeps sequential feeding O(n) without changing what gets executed. */
    if (ctx->seam_len > (1u << 20)) {
        k->scan_gate = (ctx->seam_len <= SIZE_MAX / 2u) ? ctx->seam_len * 2u : SIZE_MAX;
    } else {
        k->scan_gate = 0;
    }
}

static void bp_k5_feed(bp_k5_ctx *k, const uint8_t *data, size_t len) {
    bp_pbin_ctx *ctx = &k->base;
    if (k->fatal || len == 0) return;
    size_t need = ctx->seam_len + len;
    if (need < ctx->seam_len || !bp_pbin_seam_reserve(ctx, need)) {
        k->fatal = true;
        return;
    }
    memcpy(ctx->seam_buf + ctx->seam_len, data, len);
    ctx->seam_len = need;
    bp_k5_drain(k, false);
}

/* Sequential feeding of one segment, skipping the first `skip` decoded bytes (already
 * absorbed by a failed parallel attempt). Returns the bp_cr_open_next "opened" status. */
static bool bp_k5_seq_segment(bp_k5_ctx *k, const bp_cr_seg *seg, uint8_t *blk,
                              uint64_t skip, bool opened_already) {
    bp_doc *doc = k->base.doc;
    if (seg->mode == BP_CR_RAW) {
        size_t off = seg->off;
        size_t rem = seg->len;
        while (rem > 0 && !k->fatal) {
            size_t want = rem < BP_K5_SEQ_BLOCK ? rem : BP_K5_SEQ_BLOCK;
            int64_t r = bp_doc_read_bytes(doc, blk, want, off);
            if (r <= 0) break;
            size_t got = ((uint64_t)r > (uint64_t)want) ? want : (size_t)r;
            bp_k5_feed(k, blk, got);
            off += got;
            rem -= got;
        }
        return true;
    }
    bp_flate_stream *fs = bp_flate_stream_open(doc, seg->off, seg->len);
    if (!fs) {
        return opened_already;
    }
    bp_flate_stream_tope(fs, (size_t)k->queda);
    uint64_t leido = 0;
    while (!k->fatal) {
        bool seof = false;
        if (k->tope > 0 && leido + BP_K5_SEQ_BLOCK >= k->queda) {
            bp_k5_ampliar(k);
            bp_flate_stream_tope(fs, (size_t)(k->queda - leido));
        }
        int64_t r = bp_flate_stream_read(fs, blk, BP_K5_SEQ_BLOCK, &seof);
        if (r > 0) {
            size_t got = ((uint64_t)r > (uint64_t)BP_K5_SEQ_BLOCK) ? BP_K5_SEQ_BLOCK : (size_t)r;
            const uint8_t *src = blk;
            leido += got;
            if (skip > 0) {
                size_t d = (skip < (uint64_t)got) ? (size_t)skip : got;
                skip -= d;
                src += d;
                got -= d;
            }
            if (got > 0) bp_k5_feed(k, src, got);
        }
        if (seof || r <= 0) break;
    }
    bp_flate_stream_close(fs);
    if (leido > k->consumed) k->consumed = leido;
    return true;
}

#if defined(KRIPTA_AO_TUB)
/* AO_TUB: tubería G60 + trozos fijos + reproducción solapada. */
#include "contenido/kripta_contenido_tuberia.inc"
#endif
/* Returns 1 if declined before drawing anything (caller runs the original path),
 * 0 once it has taken ownership of the page content (success or conservative stop). */
static int bp_k5_exec_contenido(bp_doc *doc, bp_arena *arena, const bp_val **stms, int n_stms,
                                const bp_sitio *sitio, bp_surface *surf, int num_threads, int depth) {
    if (!doc || !stms || n_stms < 1 || !surf || !surf->rgba) return 1;
# if KRIPTA_K5B_SLOTS < 4 || KRIPTA_K5B_SLOTS > 14 || KRIPTA_K5B_CHUNK_KIB < 128 || KRIPTA_K5B_CHUNK_KIB > 320
#  error "Unsupported K5b scheduling limits"
# endif
    int nt = num_threads > KRIPTA_K5B_SLOTS ? KRIPTA_K5B_SLOTS : num_threads;
    if (nt < 4) return 1;
    size_t chunk = (doc->mem_budget_bytes >= 512u * 1024u * 1024u) ? (320u * 1024u) : (256u * 1024u);

    bp_cr_seg *segs = (bp_cr_seg *)calloc((size_t)n_stms, sizeof(bp_cr_seg));
    if (!segs) return 1;
    int nseg = 0;
    size_t par_bytes = 0;
    uint64_t flate_bytes = 0;
    bool vale = true;
    /* Preflight: mirror of bp_cr_init's segment classification, without decoding. */
    for (int i = 0; i < n_stms; i++) {
        const bp_val *stm = stms[i];
        if (!stm || stm->type != BP_VAL_STREAM) continue;
        size_t off = stm->u.stream.data_off;
        size_t len = stm->u.stream.data_len;
        if (off > doc->data_len || len > doc->data_len - off) continue;
        const bp_val *dict = stm->u.stream.dict;
        bp_val *filter_val = dict ? bp_dict_get_resolved(doc, arena, dict, "Filter") : NULL;
        bp_val *dp_val = dict ? bp_dict_get_resolved(doc, arena, dict, "DecodeParms") : NULL;
        if (!dp_val && dict) dp_val = bp_dict_get_resolved(doc, arena, dict, "DP");
        bool is_raw = false, is_flate = false;
        if (!filter_val) {
            is_raw = true;
        } else if (filter_val->type == BP_VAL_NAME) {
            if (strcmp(filter_val->u.str.s, "FlateDecode") == 0 ||
                strcmp(filter_val->u.str.s, "Fl") == 0) is_flate = true;
        } else if (filter_val->type == BP_VAL_ARRAY && filter_val->u.arr.len == 0) {
            is_raw = true;
        } else if (filter_val->type == BP_VAL_ARRAY && filter_val->u.arr.len == 1) {
            bp_val *fv = bp_resolve(doc, arena, filter_val->u.arr.items[0]);
            if (fv && fv->type == BP_VAL_NAME &&
                (strcmp(fv->u.str.s, "FlateDecode") == 0 || strcmp(fv->u.str.s, "Fl") == 0)) {
                is_flate = true;
            }
            if (dp_val && dp_val->type == BP_VAL_ARRAY && dp_val->u.arr.len > 0) {
                dp_val = bp_resolve(doc, arena, dp_val->u.arr.items[0]);
            }
        }
        if (is_flate && dp_val && dp_val->type == BP_VAL_DICT) {
            int pred = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dp_val, "Predictor"), 1);
            if (pred > 1) is_flate = false;
        }
        if (!is_raw && !is_flate) { vale = false; break; }
        segs[nseg].mode = is_raw ? BP_CR_RAW : BP_CR_FLATE;
        segs[nseg].off = off;
        segs[nseg].len = len;
        nseg++;
        if (is_flate) flate_bytes += len;
        if (is_flate && len >= 2u * chunk) par_bytes += len;
    }
    if (!vale || nseg == 0 || par_bytes < 2u * 1024u * 1024u) {
        free(segs);
        return 1;
    }

    uint8_t *blk = (uint8_t *)malloc(BP_K5_SEQ_BLOCK);
    bp_k5_ctx *k = (bp_k5_ctx *)calloc(1, sizeof(bp_k5_ctx));
    if (!blk || !k) {
        free(blk);
        free(k);
        free(segs);
        return 1;
    }
    k->queda = k->tope = bp_dec_otro(flate_bytes);
    k->segs = segs;
    k->n_segs = nseg;
    bp_pbin_ctx *ctx = &k->base;
    ctx->doc = doc;
    ctx->arena = arena;
    ctx->resources = sitio->resources;
    ctx->base_ctm = sitio->gs->ctm;
    ctx->surf = surf;
    ctx->num_threads = num_threads;
    ctx->depth = depth;
    ctx->en_pagina = true;
    ctx->n_slots = nt;
    ctx->gs_stack[0] = *sitio->gs;
    bp_path_init(&ctx->path);
    ctx->path.curvas = &ctx->curvas;
    bp_rect_batch_iniciar(&ctx->rbatch, surf);
    bp_tok_buf_init(&ctx->tb);
    uint64_t a70_bytes = 0;
    for (int i = 0; i < nseg; i++) a70_bytes += segs[i].len;
    a70_reg *a70r = a70_start(doc, surf, num_threads, a70_bytes);
    bp_puntos_iniciar(&ctx->puntos, surf);
    bp_mascaras_iniciar(&ctx->mascaras, surf);
    bp_rs_iniciar(&ctx->suaves, ctx->gs_stack, BP_PAGINA_GSTATE, &ctx->hondos, surf, &ctx->serie, num_threads, ctx->depth, doc->mem_budget_bytes);
    bp_jt.que = 0u;
    a70_puntos_destino(&ctx->puntos, a70r);
    a70_series_destino(&ctx->serie, a70r);
    if (a70r) bp_mascaras_liberar(&ctx->mascaras); /* lo encolado puede leer una máscara después de su Q */

    if (sitio->recorta) {
        char recorte[256];
        const int n = bp_sitio_recorte(sitio, recorte, sizeof(recorte));
        bp_k5_feed(k, (const uint8_t *)recorte, (size_t)n);
    }
    ao_tub *tub = ao_tub_abrir(k, doc, segs, 0, nseg, num_threads);
    for (int i = 0; i < nseg && !k->fatal; i++) {
        const bp_cr_seg *sg = &segs[i];
        bool opened = false;
        bool need_seq = true;
        uint64_t skip = 0;
        k->consumed = 0;
        /* AO_TUB: 0 completo; 1 no aplicable (sigue K5); 2 parcial: se reanuda en serie desde consumed. */
        bool ao_hecho = false;
        if (sg->mode == BP_CR_FLATE) {
            int ao = tub ? ao_tub_segmento(tub, i) : 1;
            if (ao != 0 && ao_admite(doc, sg)) { /* sin la tubería hasta acabar con este */
                ao_tub_cerrar(tub);
                tub = NULL;
            }
            if (ao == 0) {
                opened = true;
                need_seq = false;
                ao_hecho = true;
            } else if (ao == 2) {
                opened = (k->consumed > 0);
                skip = k->consumed;
                ao_hecho = true;
            }
        }
        if (!ao_hecho)
        if (sg->mode == BP_CR_FLATE && sg->len >= 2u * chunk && k->tope > 0) {
            for (int t = 0; t < BP_PBIN_MAX_SLOTS; t++) ctx->slots[t].active = false;
            k->consumed = 0;
            bp_par_flate_opts o;
            memset(&o, 0, sizeof(o));
            if (doc->owns_mmap && doc->fd >= 0) {
                o.use_pread = true;
                o.fd = doc->fd;
                o.file_off = sg->off;
            } else {
                o.src = doc->data + sg->off;
            }
            o.src_len = sg->len;
            o.num_threads = nt;
            o.chunk_comp_bytes = KRIPTA_K5B_CHUNK_KIB * 1024u; /* menos que chunk */
            o.on_chunk = bp_pbin_on_chunk;
            o.on_wave = bp_k5_on_wave;
            o.ctx = ctx;
            uint64_t tot = 0;
            int rc = bp_par_flate_run(&o, &tot);
            /* Slots of an aborted wave point into freed decoder memory: never replay them. */
            for (int t = 0; t < BP_PBIN_MAX_SLOTS; t++) ctx->slots[t].active = false;
            if (rc == 0) {
                opened = true;
                need_seq = false;
            } else if (rc == 1 && k->consumed == 0) {
                /* rechazado antes de consumir nada: va entero por la ruta secuencial */
            } else {
                opened = (k->consumed > 0);
                skip = k->consumed;
            }
        }
        if (k->cortado) {
            opened = true;
            need_seq = false;
            k->cortado = false;
        }
        if (need_seq && !k->fatal) {
            opened = bp_k5_seq_segment(k, sg, blk, skip, opened);
        }
        k->queda -= k->consumed;
        if (opened && i + 1 < nseg) {
            static const uint8_t sep = ' ';
            bp_k5_feed(k, &sep, 1);
        }
        bp_k5_drain(k, true);
        if (k->tope == 0) {
            ao_tub_cerrar(tub);
            tub = NULL;
        } else if (!tub && ao_admite(doc, sg)) {
            tub = ao_tub_abrir(k, doc, segs, i + 1, nseg, num_threads);
        }
    }
    ao_tub_cerrar(tub);
    bp_pbin_exec_seam(ctx, ctx->seam_len);
    bp_pbin_serie_vaciar(ctx);
    bp_v4_lote_liberar(&ctx->serie);
    bp_puntos_liberar(&ctx->puntos); /* compone la racha abierta */
    a70_stop(a70r);

    bp_c1_cerrar_ctx(&ctx->c1); /* C1: antes de liberar las máscaras */
    for (int t = 0; t < BP_PBIN_MAX_SLOTS; t++) {
        free(ctx->slots[t].cmds);
        free(ctx->slots[t].nums);
        free(ctx->slots[t].centros);
        free(ctx->slots[t].tramos);
        free(ctx->slots[t].pz_tramos);
        free(ctx->slots[t].polis);
    }
    bp_pbin_soltar(ctx);
    free(k);
    free(blk);
    free(segs);
    return 0;
}
#endif /* KRIPTA_K5 */

#include "contenido/kripta_en_sitio_do.inc"

/* ==================== Public Render API ==================== */

/* Carpeta de fuentes del sistema pedida por quien llama; vale la primera que se pida. */
static void bp_pedir_font_dir(bp_doc *doc, const bp_render_opts *opts) {
    if (!opts || !opts->font_dir || !opts->font_dir[0] || __atomic_load_n(&doc->font_dir, __ATOMIC_ACQUIRE)) return;
    pthread_mutex_lock(&doc->cache_mu);
    if (!doc->font_dir) {
        char *dir = strdup(opts->font_dir);
        if (!dir) bp_reserva_falto(); /* serían otras fuentes */
        __atomic_store_n(&doc->font_dir, dir, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&doc->cache_mu);
}

/* En 32 bits, la superficie (16 bytes por píxel) y el cuadrado de su lado mayor tienen que caber en un size_t. */
#define BP_MEDIDAS_CABEN(w, h) (sizeof(size_t) > 4u || ((w) <= 65535 && (h) <= 65535 && (uint64_t)(w) * (uint64_t)(h) <= (uint64_t)1 << 26))

#if defined(KRIPTA_FIJO_OBJSTM) || defined(KRIPTA_FIJO_FRANJAS) /* La envoltura, con el bp_render_page de verdad, va al final. */
#define bp_render_page bp_render_page_k0
int bp_render_page_k0(bp_doc *doc, int page_idx, int wpx, int hpx,
                      const bp_render_opts *opts, uint8_t *rgba_out);
#endif
/* Banded low-RAM rendering for worst-case Android / tight memory budgets (<= 80 MiB).
 * Cuts float surface & group RAM by 2x-8x with bit-exact pixel parity. */
static int bp_n_franjas(const bp_doc *doc, int n_stms, int hpx, size_t total_raw) {
    int n = 1;
    if (doc->mem_budget_bytes > 0 && n_stms > 0 && hpx >= 512) {
        if (doc->mem_budget_bytes <= 40u * 1024u * 1024u) {
            if (total_raw <= 64u * 1024u && (doc->xref_cap > 500000 || doc->data_len <= 2u * 1024u * 1024u)) {
                n = 8;
            } else if (total_raw <= 12u * 1024u * 1024u && doc->data_len <= 16u * 1024u * 1024u) {
                n = 4;
            } else if (doc->mem_budget_bytes <= 28u * 1024u * 1024u &&
                       total_raw > 12u * 1024u * 1024u && doc->data_len <= 200u * 1024u * 1024u) {
                n = 4;
            }
        } else if (doc->mem_budget_bytes <= 80u * 1024u * 1024u &&
                   total_raw <= 64u * 1024u &&
                   (doc->xref_cap > 500000 || doc->data_len <= 1024u * 1024u)) {
            n = (doc->xref_cap > 500000 || doc->mem_budget_bytes <= 56u * 1024u * 1024u) ? 4 : 2;
        }
    }
    return n;
}

int bp_render_page(bp_doc *doc, int page_idx, int wpx, int hpx,
                   const bp_render_opts *opts, uint8_t *rgba_out) {
    if (!doc || !rgba_out || wpx <= 0 || hpx <= 0 || !BP_MEDIDAS_CABEN(wpx, hpx)) return -1;
    if (page_idx < 0 || page_idx >= doc->page_count) return -1;
    if (!bp_fichero_entero(doc)) return -1;
    bp_kf_pagina(doc, wpx, hpx);
    bp_inl_pagina();
    bp_grupos_pagina(doc, page_idx, wpx, hpx);
    bp_rt_pagina(wpx, hpx);
    bp_patron_pagina();
    bp_dec_pagina(doc);
    bp_formularios_pagina(); /* el contenido por trozos no pasa por bp_exec_content_stream_impl */

    bp_pedir_font_dir(doc, opts);

    bp_arena arena;
    bp_arena_init(&arena, 64 * 1024);

    bp_page_resolved page;
    if (bp_resolve_page(doc, &arena, page_idx, &page) != 0) {
        bp_arena_free(&arena);
        return -1;
    }
    bp_form_de_varias = !bp_dict_get(page.page_dict, "Resources");
    bp_her_medida(doc, &arena, &page, opts, wpx, hpx);

    bp_mat base_ctm = bp_compute_page_ctm(&page, wpx, hpx, opts);
    bp_c1_pagina_de(&page, base_ctm, opts, wpx, hpx, 0);
    bp_vt_empezar(opts, wpx, hpx);
    base_ctm = bp_vt_matriz(&page, base_ctm);
    bp_mom_desde(bp_page_entera(&page));

    float bg[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    if (opts && opts->bg_rgba != 0) {
        bg[0] = ((opts->bg_rgba >> 24) & 0xFFu) / 255.0f;
        bg[1] = ((opts->bg_rgba >> 16) & 0xFFu) / 255.0f;
        bg[2] = ((opts->bg_rgba >> 8) & 0xFFu) / 255.0f;
        bg[3] = (opts->bg_rgba & 0xFFu) / 255.0f;
    }

    int num_threads = bp_get_num_threads(doc, opts);

    /* apariencias de anotaciones: se dibujan tras el contenido (NULL si no hay ninguna) */
    const bp_val *an_res = NULL;
    size_t an_len = 0;
    uint8_t *an_data = bp_anot_preparar(doc, &arena, &page, &an_res, &an_len);

    bp_val *contents = bp_dict_get_resolved(doc, &arena, page.page_dict, "Contents");
    const bp_val *stm_stack[64];
    const bp_val **stm_list = stm_stack;
    const bp_val **stm_heap = NULL;
    int n_stms = 0;
    size_t total_raw = 0;

    if (contents) {
        if (contents->type == BP_VAL_STREAM) {
            stm_stack[0] = contents;
            n_stms = 1;
            total_raw = contents->u.stream.data_len;
        } else if (contents->type == BP_VAL_ARRAY) {
            int cap = contents->u.arr.len;
            if (cap > 64) {
                stm_heap = (const bp_val **)malloc((size_t)cap * sizeof(const bp_val *));
                if (stm_heap) stm_list = stm_heap;
                else cap = 64;
            }
            for (int i = 0; i < contents->u.arr.len && n_stms < cap; i++) {
                bp_val *it = bp_resolve(doc, &arena, contents->u.arr.items[i]);
                if (it && it->type == BP_VAL_STREAM) {
                    stm_list[n_stms++] = it;
                    total_raw += it->u.stream.data_len;
                }
            }
        }
    }

    /* Ultra-low-RAM direct-to-RGBA8888 fast path for single giant Image XObject pages
     * (e.g. scanned posters / gigapixel images on 16-32 MiB Android-class budgets):
     * skips allocating the 16 MiB float intermediate surface completely. */
    if (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 40u * 1024u * 1024u && !an_data &&
        n_stms > 0 && total_raw > 0 && total_raw <= 1024u && page.resources && page.resources->type == BP_VAL_DICT) {
        size_t slen = 0;
        uint8_t *sdata = bp_load_page_contents(doc, &arena, page.page_dict, &slen);
        if (sdata && slen > 0 && slen <= 512) {
            const uint8_t *p = sdata, *end = sdata + slen;
            char im_name[64] = {0};
            bp_mat im_ctm = base_ctm;
            double nums[6];
            int nnums = 0;
            bool simple_im = true;
            bool saw_do = false;
            while (p < end) {
                while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '\f' || *p == 0)) p++;
                if (p < end && *p == '%') { while (p < end && *p != '\r' && *p != '\n') p++; continue; }
                if (p >= end) break;
                if (*p == '/') {
                    p++;
                    const uint8_t *s0 = p;
                    while (p < end && *p > 32 && *p != '/' && *p != '[' && *p != ']' && *p != '(' && *p != ')' && *p != '<' && *p != '>' && *p != '%') p++;
                    if (bp_nombre_pdf(s0, (size_t)(p - s0), im_name, sizeof(im_name)) <= 0) {
                        simple_im = false;
                        break;
                    }
                } else if ((*p >= '0' && *p <= '9') || *p == '+' || *p == '-' || *p == '.') {
                    char nbuf[48];
                    const uint8_t *s0 = p;
                    while (p < end && *p > 32 && *p != '/' && *p != '[' && *p != ']' && *p != '(' && *p != ')' && *p != '<' && *p != '>' && *p != '%') p++;
                    size_t nl = (size_t)(p - s0);
                    if (nl == 0 || nl >= sizeof(nbuf) || nnums >= 6) { simple_im = false; break; }
                    memcpy(nbuf, s0, nl);
                    nbuf[nl] = '\0';
                    char *ep = NULL;
                    nums[nnums++] = strtod(nbuf, &ep);
                    if (!ep || *ep != '\0') { simple_im = false; break; }
                } else {
                    const uint8_t *s0 = p;
                    while (p < end && *p > 32 && *p != '/' && *p != '[' && *p != ']' && *p != '(' && *p != ')' && *p != '<' && *p != '>' && *p != '%') p++;
                    size_t ol = (size_t)(p - s0);
                    if (ol == 1 && (s0[0] == 'q' || s0[0] == 'Q')) {
                        nnums = 0;
                    } else if (ol == 2 && s0[0] == 'c' && s0[1] == 'm' && nnums == 6 && !saw_do) {
                        bp_mat cm = {nums[0], nums[1], nums[2], nums[3], nums[4], nums[5]};
                        im_ctm = bp_mat_mul(cm, im_ctm);
                        nnums = 0;
                    } else if (ol == 2 && s0[0] == 'D' && s0[1] == 'o' && im_name[0] && !saw_do) {
                        saw_do = true;
                        nnums = 0;
                    } else {
                        simple_im = false;
                        break;
                    }
                }
            }
            if (simple_im && saw_do && !bp_oc_activo(doc) && !bp_cs_hay_defecto(doc, &arena, page.resources)) {
                bp_val *xdict = bp_dict_get_resolved(doc, &arena, page.resources, "XObject");
                bp_val *xobj = (xdict && xdict->type == BP_VAL_DICT)
                    ? bp_dict_get_resolved(doc, &arena, xdict, im_name) : NULL;
                if (xobj && xobj->type == BP_VAL_STREAM && xobj->u.stream.dict &&
                    bp_val_is_name(bp_dict_get_resolved(doc, &arena, xobj->u.stream.dict, "Subtype"), "Image") &&
                    bp_oc_visible(doc, &arena, bp_dict_get(xobj->u.stream.dict, "OC")) &&
                    !bp_dict_get_resolved(doc, &arena, xobj->u.stream.dict, "SMask") &&
                    !bp_dict_get_resolved(doc, &arena, xobj->u.stream.dict, "Mask")) {
                    uint8_t bg8[4] = {
                        bp_canal8(bg[0]),
                        bp_canal8(bg[1]),
                        bp_canal8(bg[2]),
                        bp_canal8(bg[3])
                    };
                    size_t npx_d = (size_t)wpx * (size_t)hpx;
                    for (size_t i = 0; i < npx_d; i++) {
                        rgba_out[i * 4u + 0u] = bg8[0];
                        rgba_out[i * 4u + 1u] = bg8[1];
                        rgba_out[i * 4u + 2u] = bg8[2];
                        rgba_out[i * 4u + 3u] = bg8[3];
                    }
                    bp_surface dsurf = {wpx, hpx, NULL, false, rgba_out, 0.0f};
                    if (bp_render_image_xobject(doc, &arena, xobj, im_ctm, 1.0f, BP_BM_NORMAL, &dsurf, num_threads) == 0) {
                        free(sdata);
                        free(stm_heap);
                        bp_arena_free(&arena);
                        bp_trim_caches(doc);
                        return 0;
                    }
                }
            }
        }
        free(sdata);
    }

    const int n_bands = bp_n_franjas(doc, n_stms, hpx, total_raw);
    /* Si la página entera iría por franjas, cada formulario se decide con la suya: aquí, con la ventana. */
    if (bp_vt.w > 0 && bp_n_franjas(doc, n_stms, (int)(bp_c1_entera[3] - bp_c1_entera[1]), total_raw) > 1) bp_vt.w = 0;

    /* Con modos de fusión, el contenido se pinta sobre transparente y el papel se pone después (bp_pagina_funde). */
    const bool funde = n_stms > 0 && bp_pagina_funde(doc, &arena, page.resources);
    const float papel[4] = {bg[0], bg[1], bg[2], bg[3]};
    if (funde) memset(bg, 0, sizeof(bg));

    int max_band_h = (hpx + n_bands - 1) / n_bands;
    bp_lienzo lienzo;
    if (!bp_lienzo_tomar(doc, wpx, max_band_h, &lienzo)) {
        bp_pintura_perdida();
        free(stm_heap);
        bp_arena_free(&arena);
        return -1;
    }

    float *rgba_f = lienzo.px;
    if (n_bands > 1) {
        bp_lienzo_estrenar(&lienzo);
        bool use_stream_cr = (total_raw > 512u * 1024u);
        size_t stream_len = 0;
        uint8_t *stream_data = use_stream_cr ? NULL : bp_load_page_contents(doc, &arena, page.page_dict, &stream_len);
        for (int b = 0; b < n_bands; b++) {
            int y0 = (hpx * b) / n_bands;
            int y1 = (hpx * (b + 1)) / n_bands;
            int bh = y1 - y0;
            if (bh <= 0) continue;
            size_t bpx = (size_t)wpx * (size_t)bh;
            for (size_t i = 0; i < bpx; i++) {
                rgba_f[i * 4u + 0u] = bg[0];
                rgba_f[i * 4u + 1u] = bg[1];
                rgba_f[i * 4u + 2u] = bg[2];
                rgba_f[i * 4u + 3u] = bg[3];
            }
            bp_mat band_ctm = base_ctm;
            band_ctm.f -= (double)y0;
            bp_c1_pagina_de(&page, band_ctm, opts, wpx, hpx, y0);
            bp_cupo.densos = bp_densos_pagina; /* cada banda interpreta la página entera */
            bp_vt.w = 0;
            bp_mom_desde(bp_page_entera(&page));
            bp_surface bsurf = {wpx, bh, rgba_f, false, NULL, 0.0f};
            bp_arena band_arena;
            bp_arena_init(&band_arena, 16 * 1024);
            if (use_stream_cr) {
                bp_content_reader cr;
                if (bp_cr_init(&cr, doc, &band_arena, stm_list, n_stms)) {
                    bp_exec_content_stream_impl(doc, &band_arena, &cr, NULL, 0,
                                                page.resources, band_ctm, &bsurf, num_threads, 0);
                    bp_cr_destroy(&cr);
                }
            } else if (stream_data && stream_len > 0) {
                bp_exec_content_stream_impl(doc, &band_arena, NULL, stream_data, stream_len,
                                            page.resources, band_ctm, &bsurf, num_threads, 0);
            }
            if (funde) bp_poner_papel(&bsurf, papel, NULL, num_threads);
            bp_mom_seguir(true);
            if (an_data)
                bp_exec_content_stream_impl(doc, &band_arena, NULL, an_data, an_len, an_res, band_ctm, &bsurf, num_threads, 0);
            bp_mom_seguir(false);
            bp_arena_free(&band_arena);
            bp_conv_job job = {rgba_f, rgba_out + (size_t)y0 * (size_t)wpx * 4u, 0, bpx};
            BP_X86_FN(bp_conv_worker)(&job);
        }
        free(stream_data);
        free(stm_heap);
        bp_arena_free(&arena);
        bp_lienzo_dejar(doc, &lienzo);
        if (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 48u * 1024u * 1024u) {
            bp_trim_caches(doc);
        }
        return 0;
    }

    size_t npx = (size_t)wpx * (size_t)hpx;
#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
    /* BG1: lienzo diferido (sin fondo todavía) si la página va entera por el intérprete general:
     * contenido de menos de 4 MiB (no entra en las rutas paralelas), presupuesto de memoria como el
     * de esas rutas (nulo o de 192 MiB o más), con hilos y 2^18 píxeles o más. Si no, el fondo
     * se escribe ahora. */
    bp_bg1_lienzo bg1ld;
    memset(&bg1ld, 0, sizeof(bg1ld));
    bool bg1_on = (n_stms > 0 && total_raw < 4u * 1024u * 1024u && num_threads >= 2 &&
                   npx >= 262144u &&
                   (doc->mem_budget_bytes == 0 || doc->mem_budget_bytes >= 192u * 1024u * 1024u));
    if (!bg1_on) bp_lienzo_estrenar(&lienzo); /* se escribe ya */
    if (bg1_on) {
        bg1ld.pendiente = bg1ld.fondo = true;
        memcpy(bg1ld.bg, bg, sizeof(bg1ld.bg));
        bg1ld.rgba_out = rgba_out;
        bg1ld.num_threads = num_threads;
        bg1ld.doc = doc;
        bg1ld.pagina = &bg1ld;
        bg1ld.sigue = an_data || funde;
        bg1ld.papel = funde ? papel : NULL;
        bg1ld.estreno = &lienzo;
    } else
#endif
#if defined(KRIPTA_V4P)
    /* V4P: el fondo, por tramos en el grupo persistente. */
    bp_v4_rellenar_fondo(rgba_f, npx, bg, num_threads);
#else
    for (size_t i = 0; i < npx; i++) {
        rgba_f[i * 4u + 0u] = bg[0];
        rgba_f[i * 4u + 1u] = bg[1];
        rgba_f[i * 4u + 2u] = bg[2];
        rgba_f[i * 4u + 3u] = bg[3];
    }
#endif

    bp_surface surf = {wpx, hpx, rgba_f, false, NULL, 0.0f};
#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
    bg1ld.surf = &surf;
    bp_bg1_ld = bp_bg1_pagina = bg1_on ? &bg1ld : NULL;
#endif

    if (n_stms > 0) {
        bp_gstate g;
        bp_gstate_init_default(&g, base_ctm);
        const bp_sitio sitio = {&g, page.resources, {0.0, 0.0, 0.0, 0.0}, false, true, true, false};
        /* Las cadenas del contenido comparten la memoria de trabajo. Mientras se pinta una,
         * bp_kf_dibujar retira el préstamo. La lista conserva su propia copia de los puntos. */
        bp_path ruta_texto = {0};
        bp_path *const previa = bp_kf_ruta_tls;
        bp_kf_ruta_tls = &ruta_texto;
        bp_sitio_ejecutar(doc, &arena, stm_list, n_stms, total_raw, &sitio, &surf, num_threads, 0);
        bp_kf_ruta_tls = previa;
        bp_path_free(&ruta_texto);
    }
    free(stm_heap);
    const bool en_lista = bp_ld_contenido_leido(an_data != NULL); /* el papel, detrás del contenido */
    const bool convertida = funde && !an_data && !en_lista;
    if (funde && !en_lista) bp_poner_papel(&surf, papel, convertida ? rgba_out : NULL, num_threads);
    bp_mom_seguir(true);
    if (an_data)
        bp_exec_content_stream_impl(doc, &arena, NULL, an_data, an_len, an_res, base_ctm, &surf, num_threads, 0);
    bp_mom_seguir(false);
#if defined(KRIPTA_B1) || defined(KRIPTA_GU1)
    /* BG1: si las anotaciones no llegaron a vaciar el lienzo (vacías, o sin intérprete), ahora. */
    bp_bg1_ld = bp_bg1_pagina = NULL;
    bp_ceros_soltar(bg1ld.otra, bg1ld.otra_n);
    if (bg1_on && bg1ld.pendiente) bp_bg1_vaciar(&bg1ld, true);
    free(bg1ld.it);
    if (bg1ld.sin_memoria) bp_pintura_perdida(); /* alguna franja no tuvo memoria de trabajo: la página no está entera */
    if (bg1ld.convertido) {
        /* BG1: la última franja ya dejó la página en rgba_out. */
    } else
#endif
    if (convertida) {
        /* ya está en rgba_out, con su papel */
    } else if (num_threads > 1 && npx >= 262144u) {
        int nt = num_threads > 16 ? 16 : num_threads;
#if defined(KRIPTA_P6)
        bp_p_conv c = {rgba_f, rgba_out, npx, 4 * nt}; /* trozos de sobra: los núcleos no son iguales */
        bp_p_repartir(bp_p_conv_trozo, &c, c.m, nt);
#else
        pthread_t tids[16];
        bool tok[16] = {0};
        bp_conv_job jobs[16];
        size_t chunk = (npx + (size_t)nt - 1u) / (size_t)nt;
        int n_jobs = 0;
        for (int t = 0; t < nt; t++) {
            size_t st = (size_t)t * chunk;
            if (st >= npx) break;
            size_t en = st + chunk;
            if (en > npx) en = npx;
            jobs[n_jobs++] = (bp_conv_job){rgba_f, rgba_out, st, en};
        }
        for (int t = 1; t < n_jobs; t++) {
            if (bp_pthread_create_small(&tids[t], BP_X86_FN(bp_conv_worker), &jobs[t]) == 0) {
                tok[t] = true;
            } else {
                BP_X86_FN(bp_conv_worker)(&jobs[t]);
            }
        }
        if (n_jobs > 0) BP_X86_FN(bp_conv_worker)(&jobs[0]);
        for (int t = 1; t < n_jobs; t++) {
            if (tok[t]) pthread_join(tids[t], NULL);
        }
#endif
    } else {
        bp_conv_job job = {rgba_f, rgba_out, 0, npx};
        BP_X86_FN(bp_conv_worker)(&job);
    }

    bp_arena_free(&arena);
    bp_lienzo_dejar(doc, &lienzo);
    if (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 48u * 1024u * 1024u) {
        bp_trim_caches(doc);
    }
    return 0;
}

/* ==================== Text Extraction & Search ==================== */

typedef struct bp_span_vec {
    bp_text_span *items;
    int len;
    int cap;
} bp_span_vec;

static void bp_span_vec_push(bp_span_vec *v, const char *utf8, size_t utf8_len,
                             double x0, double y0, double x1, double y1, double fs) {
    if (!utf8 || utf8_len == 0) return;
    if (v->len >= v->cap) {
        int nc = v->cap ? v->cap * 2 : 64;
        bp_text_span *ni = (bp_text_span *)realloc(v->items, (size_t)nc * sizeof(bp_text_span));
        if (!ni) return;
        v->items = ni;
        v->cap = nc;
    }
    char *copy = (char *)malloc(utf8_len + 1u);
    if (!copy) return;
    memcpy(copy, utf8, utf8_len);
    copy[utf8_len] = '\0';

    bp_text_span *sp = &v->items[v->len++];
    sp->text = copy;
    sp->x0 = bp_clampd(x0 < x1 ? x0 : x1, 0.0, 1.0);
    sp->y0 = bp_clampd(y0 < y1 ? y0 : y1, 0.0, 1.0);
    sp->x1 = bp_clampd(x0 > x1 ? x0 : x1, 0.0, 1.0);
    sp->y1 = bp_clampd(y0 > y1 ? y0 : y1, 0.0, 1.0);
    sp->font_size = fs;
}

static size_t bp_pdf_str_to_utf8(const uint8_t *src, size_t len, char *dst, size_t dst_cap) {
    size_t out = 0;
    if (len >= 2 && src[0] == 0xFE && src[1] == 0xFF) {
        /* UTF-16BE */
        for (size_t i = 2; i + 1 < len && out + 4 < dst_cap; i += 2) {
            uint32_t cp = ((uint32_t)src[i] << 8) | src[i + 1];
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 3 < len) {
                uint32_t lo = ((uint32_t)src[i + 2] << 8) | src[i + 3];
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                    i += 2;
                }
            }
            if (cp < 0x80) dst[out++] = (char)cp;
            else if (cp < 0x800) {
                dst[out++] = (char)(0xC0 | (cp >> 6));
                dst[out++] = (char)(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                dst[out++] = (char)(0xE0 | (cp >> 12));
                dst[out++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                dst[out++] = (char)(0x80 | (cp & 0x3F));
            } else {
                dst[out++] = (char)(0xF0 | (cp >> 18));
                dst[out++] = (char)(0x80 | ((cp >> 12) & 0x3F));
                dst[out++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                dst[out++] = (char)(0x80 | (cp & 0x3F));
            }
        }
        return out;
    }
    /* PDFDocEncoding / Latin-1 -> UTF-8 */
    for (size_t i = 0; i < len && out + 3 < dst_cap; i++) {
        uint8_t c = src[i];
        if (c < 0x80) {
            if (c >= 0x20 || c == '\t' || c == '\n' || c == '\r') {
                dst[out++] = (char)c;
            }
        } else {
            dst[out++] = (char)(0xC0 | (c >> 6));
            dst[out++] = (char)(0x80 | (c & 0x3F));
        }
    }
    return out;
}

#define BP_TEXT_MAX_FORMS 256
#define BP_TEXT_MAX_OPS   500000
#define BP_TEXT_MAX_SPANS 20000
#define BP_TEXT_NO_TEXT_CACHE 64

typedef struct bp_text_ctx {
    int forms_visited;
    int ops_seen;
    bool budget_hit;
    int no_text_forms[BP_TEXT_NO_TEXT_CACHE];
    int n_no_text;
    bp_kf_lector *lector;
} bp_text_ctx;

/* Lo que se va leyendo de un Tj o un TJ: un trozo sale con su caja al acabar o cuando no cabe más. */
typedef struct bp_tramo {
    char b[4096];
    size_t n;
    bp_mat ini;    /* espacio de texto -> página, donde empieza */
    double dx, dy; /* lo que ha avanzado, en espacio de texto */
} bp_tramo;

static void bp_tramo_empezar(bp_tramo *t, const bp_gstate *gs) {
    t->n = 0;
    t->ini = bp_mat_mul(gs->tm, gs->ctm);
    t->dx = t->dy = 0.0;
}

static double bp_tramo_cuerpo(const bp_gstate *gs) { return fabs(gs->font_size) > 1e-6 ? gs->font_size : 12.0; }

static void bp_tramo_soltar(bp_tramo *t, const bp_gstate *gs, bp_span_vec *vec) {
    if (t->n > 0) {
        const double fs = bp_tramo_cuerpo(gs);
        double nx0, ny0, nx1, ny1;
        if (bp_kf_es_vertical(gs->kf)) { /* las letras, centradas en la línea, y de arriba abajo */
            bp_mat_apply(t->ini, -0.5 * fs, 0.0, &nx0, &ny0);
            bp_mat_apply(t->ini, 0.5 * fs, t->dy, &nx1, &ny1);
        } else {
            bp_mat_apply(t->ini, 0.0, gs->text_rise + fs * 0.85, &nx0, &ny0);
            bp_mat_apply(t->ini, t->dx, gs->text_rise - fs * 0.2, &nx1, &ny1);
        }
        bp_span_vec_push(vec, t->b, t->n, nx0, ny0, nx1, ny1, fabs(fs) * bp_mat_scale(gs->tm));
    }
    bp_tramo_empezar(t, gs);
}

/* Avanza d por la línea: a lo largo o, si la fuente es vertical, hacia abajo. */
static void bp_tramo_avanzar(bp_tramo *t, bp_gstate *gs, double d) {
    const bool vertical = bp_kf_es_vertical(gs->kf);
    const double dx = vertical ? 0.0 : d * (gs->h_scale / 100.0), dy = vertical ? d : 0.0;
    gs->tm = bp_mat_mul((bp_mat){1.0, 0.0, 0.0, 1.0, dx, dy}, gs->tm);
    t->dx += dx;
    t->dy += dy;
}

static void bp_tramo_cadena(bp_tramo *t, bp_gstate *gs, const uint8_t *s, size_t n, bp_span_vec *vec, bp_text_ctx *tctx) {
    const double fs = bp_tramo_cuerpo(gs);
    if (!gs->kf) { /* no se sabe la fuente: los bytes, como texto, y medio cuerpo por letra */
        t->n += bp_pdf_str_to_utf8(s, n, t->b + t->n, sizeof(t->b) - t->n);
        bp_tramo_avanzar(t, gs, 0.5 * fs * (double)n);
        return;
    }
    for (size_t pos = 0; pos < n && vec->len < BP_TEXT_MAX_SPANS;) {
        if (t->n + BP_KF_LEER_SITIO > sizeof(t->b)) bp_tramo_soltar(t, gs, vec);
        bp_kf_avance av = {0};
        t->n += bp_kf_leer(tctx->lector, gs->kf, s, n, &pos, t->b + t->n, sizeof(t->b) - t->n, &av);
        bp_tramo_avanzar(t, gs, av.em * fs + (double)av.letras * gs->char_space + (double)av.espacios * gs->word_space);
        if (bp_kf_lector_agotado(tctx->lector)) {
            tctx->budget_hit = true;
            return;
        }
    }
}

static bool bp_text_form_known_empty(const bp_text_ctx *tctx, int obj_num) {
    if (obj_num <= 0) return false;
    for (int i = 0; i < tctx->n_no_text; i++) {
        if (tctx->no_text_forms[i] == obj_num) return true;
    }
    return false;
}

static void bp_text_form_mark_empty(bp_text_ctx *tctx, int obj_num) {
    if (obj_num <= 0 || tctx->n_no_text >= BP_TEXT_NO_TEXT_CACHE) return;
    if (!bp_text_form_known_empty(tctx, obj_num)) {
        tctx->no_text_forms[tctx->n_no_text++] = obj_num;
    }
}

static void bp_extract_stream_text(bp_doc *doc, bp_arena *arena,
                                   const uint8_t *stream_data, size_t stream_len,
                                   const bp_val *resources, bp_mat base_ctm,
                                   bp_span_vec *vec, int depth, bp_text_ctx *tctx) {
    if (!stream_data || stream_len == 0 || depth >= 16 || !bp_pila_para_otro(doc, BP_PILA_NIVEL)) return;
    if (tctx->budget_hit || vec->len >= BP_TEXT_MAX_SPANS) return;

    bp_gstate gs_stack[BP_MAX_GSTATE];
    int gs_top = 0;
    bp_gs_hondos hondos = {0};
    bp_gstate_init_default(&gs_stack[0], base_ctm);

    bp_op_val ops[BP_MAX_OPS];
    int n_ops = 0;
    bp_inl_saldo saldo_inl = {0};
    bp_tok_buf tb;
    bp_tok_buf_init(&tb);
    bp_res_cache rc;
    memset(&rc, 0, sizeof(rc));

    const uint8_t *p = stream_data;
    const uint8_t *end = stream_data + stream_len;
    char op[32];
    bp_tramo tramo;

    for (;;) {
        bp_op_val tok = bp_next_token_cr(&p, &end, NULL, &tb, op);
        if (tok.kind == TOK_NONE || tctx->budget_hit) break;
        if (tok.kind != TOK_OP) {
            if (n_ops < BP_MAX_OPS) ops[n_ops++] = tok;
            continue;
        }
        if (++tctx->ops_seen > BP_TEXT_MAX_OPS || vec->len >= BP_TEXT_MAX_SPANS) {
            tctx->budget_hit = true;
            break;
        }
        bp_gstate *gs = &gs_stack[gs_top];

        if (strcmp(op, "q") == 0) {
            if (gs_top + 1 < BP_MAX_GSTATE) { gs_stack[gs_top + 1] = *gs; gs_top++; }
            else bp_gs_hondos_q(&hondos, gs, false);
        } else if (strcmp(op, "Q") == 0) {
            if (!bp_gs_hondos_Q(&hondos, gs) && gs_top > 0) gs_top--;
        } else if (strcmp(op, "cm") == 0 && n_ops >= 6) {
            bp_mat m = {
                bp_op_num(ops, n_ops, n_ops - 6, 1.0), bp_op_num(ops, n_ops, n_ops - 5, 0.0),
                bp_op_num(ops, n_ops, n_ops - 4, 0.0), bp_op_num(ops, n_ops, n_ops - 3, 1.0),
                bp_op_num(ops, n_ops, n_ops - 2, 0.0), bp_op_num(ops, n_ops, n_ops - 1, 0.0)
            };
            gs->ctm = bp_vt_mul(m, gs->ctm, true);
        } else if (strcmp(op, "BT") == 0) {
            gs->tm = bp_mat_identity();
            gs->tlm = bp_mat_identity();
        } else if (strcmp(op, "Tc") == 0) {
            gs->char_space = bp_op_num(ops, n_ops, n_ops - 1, 0.0);
        } else if (strcmp(op, "Tw") == 0) {
            gs->word_space = bp_op_num(ops, n_ops, n_ops - 1, 0.0);
        } else if (strcmp(op, "Tz") == 0) {
            gs->h_scale = bp_op_num(ops, n_ops, n_ops - 1, 100.0);
        } else if (strcmp(op, "TL") == 0) {
            gs->leading = bp_op_num(ops, n_ops, n_ops - 1, 0.0);
        } else if (strcmp(op, "Tf") == 0 && n_ops >= 2) {
            gs->font_size = bp_op_num(ops, n_ops, n_ops - 1, 12.0);
            gs->kf = ops[n_ops - 2].kind == TOK_NAME ? bp_kf_lector_fuente(tctx->lector, doc, arena, resources, bp_op_name(&tb, &ops[n_ops - 2])) : NULL;
            if (bp_kf_lector_agotado(tctx->lector)) tctx->budget_hit = true;
        } else if (strcmp(op, "Ts") == 0) {
            gs->text_rise = bp_op_num(ops, n_ops, n_ops - 1, 0.0);
        } else if (strcmp(op, "Td") == 0 && n_ops >= 2) {
            bp_mat t = {1.0, 0.0, 0.0, 1.0,
                        bp_op_num(ops, n_ops, n_ops - 2, 0.0),
                        bp_op_num(ops, n_ops, n_ops - 1, 0.0)};
            gs->tlm = bp_mat_mul(t, gs->tlm);
            gs->tm = gs->tlm;
        } else if (strcmp(op, "TD") == 0 && n_ops >= 2) {
            double tx = bp_op_num(ops, n_ops, n_ops - 2, 0.0);
            double ty = bp_op_num(ops, n_ops, n_ops - 1, 0.0);
            gs->leading = -ty;
            bp_mat t = {1.0, 0.0, 0.0, 1.0, tx, ty};
            gs->tlm = bp_mat_mul(t, gs->tlm);
            gs->tm = gs->tlm;
        } else if (strcmp(op, "Tm") == 0 && n_ops >= 6) {
            bp_mat t = {
                bp_op_num(ops, n_ops, n_ops - 6, 1.0), bp_op_num(ops, n_ops, n_ops - 5, 0.0),
                bp_op_num(ops, n_ops, n_ops - 4, 0.0), bp_op_num(ops, n_ops, n_ops - 3, 1.0),
                bp_op_num(ops, n_ops, n_ops - 2, 0.0), bp_op_num(ops, n_ops, n_ops - 1, 0.0)
            };
            gs->tm = t;
            gs->tlm = t;
        } else if (strcmp(op, "T*") == 0) {
            bp_mat t = {1.0, 0.0, 0.0, 1.0, 0.0, -gs->leading};
            gs->tlm = bp_mat_mul(t, gs->tlm);
            gs->tm = gs->tlm;
        } else if (strcmp(op, "Tj") == 0 || strcmp(op, "'") == 0 || strcmp(op, "\"") == 0) {
            if (strcmp(op, "\"") == 0 && n_ops >= 3) {
                gs->word_space = bp_op_num(ops, n_ops, n_ops - 3, 0.0);
                gs->char_space = bp_op_num(ops, n_ops, n_ops - 2, 0.0);
            }
            if (strcmp(op, "'") == 0 || strcmp(op, "\"") == 0) {
                bp_mat t = {1.0, 0.0, 0.0, 1.0, 0.0, -gs->leading};
                gs->tlm = bp_mat_mul(t, gs->tlm);
                gs->tm = gs->tlm;
            }
            if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_STR) {
                bp_tramo_empezar(&tramo, gs);
                bp_tramo_cadena(&tramo, gs, tb.str_buf + ops[n_ops - 1].u.str.off, ops[n_ops - 1].u.str.len, vec, tctx);
                bp_tramo_soltar(&tramo, gs, vec);
            }
        } else if (strcmp(op, "TJ") == 0) {
            if (n_ops >= 1 && ops[n_ops - 1].kind == TOK_ARRAY) {
                size_t st = ops[n_ops - 1].u.arr.start;
                size_t cnt = ops[n_ops - 1].u.arr.count;
                const double fs = bp_tramo_cuerpo(gs);
                bp_tramo_empezar(&tramo, gs);
                for (size_t k = 0; k < cnt && !tctx->budget_hit; k++) {
                    const bp_op_val *it = &tb.arr_buf[st + k];
                    if (it->kind == TOK_STR) {
                        bp_tramo_cadena(&tramo, gs, tb.str_buf + it->u.str.off, it->u.str.len, vec, tctx);
                    } else if (it->kind == TOK_NUM) {
                        /* un hueco así es un espacio, si no lo había ya */
                        if (it->u.num < -150.0 && tramo.n + 2 < sizeof(tramo.b) && (tramo.n == 0 || tramo.b[tramo.n - 1] != ' ')) tramo.b[tramo.n++] = ' ';
                        bp_tramo_avanzar(&tramo, gs, -(it->u.num / 1000.0) * fs);
                    }
                }
                bp_tramo_soltar(&tramo, gs, vec);
            }
        } else if (strcmp(op, "Do") == 0 && n_ops >= 1 && ops[n_ops - 1].kind == TOK_NAME) {
            if (tctx->forms_visited >= BP_TEXT_MAX_FORMS) {
                tctx->budget_hit = true;
                break;
            }
            bp_val *xobj = bp_res_lookup(&rc, doc, arena, resources, "XObject", bp_op_name(&tb, &ops[n_ops - 1]));
            if (xobj && xobj->type == BP_VAL_STREAM && xobj->u.stream.data_len <= 4u * 1024u * 1024u) {
                bp_val *sub = bp_dict_get_resolved(doc, arena, xobj->u.stream.dict, "Subtype");
                if (bp_val_is_name(sub, "Form")) {
                    int fobj = xobj->u.stream.obj_num;
                    if (bp_text_form_known_empty(tctx, fobj)) {
                        /* Already scanned this Form XObject and proved it contains zero text. */
                    } else {
                        const bp_val *own_res = bp_dict_get_resolved(doc, arena, xobj->u.stream.dict, "Resources");
                        const bp_val *fres = (own_res && own_res->type == BP_VAL_DICT) ? own_res : resources;
                        bool f_has_font_or_xobj = false;
                        if (fres && fres->type == BP_VAL_DICT) {
                            if (bp_dict_get_resolved(doc, arena, fres, "Font") ||
                                bp_dict_get_resolved(doc, arena, fres, "XObject")) {
                                f_has_font_or_xobj = true;
                            }
                        }
                        if (!f_has_font_or_xobj) {
                            bp_text_form_mark_empty(tctx, fobj);
                        } else {
                            tctx->forms_visited++;
                            bp_mat fm = bp_mat_identity();
                            bp_val *mv = bp_dict_get_resolved(doc, arena, xobj->u.stream.dict, "Matrix");
                            if (mv) bp_read_matrix(doc, arena, mv, &fm);
                            size_t flen = 0;
                            uint8_t *fdata = bp_decode_contenido(doc, arena, xobj, &flen);
                            int before_len = vec->len;
                            bool before_hit = tctx->budget_hit;
                            if (fdata && flen > 0) {
                                bp_extract_stream_text(doc, arena, fdata, flen, fres,
                                                       bp_mat_mul(fm, gs->ctm), vec, depth + 1, tctx);
                            }
                            free(fdata);
                            if (vec->len == before_len && !tctx->budget_hit && !before_hit) {
                                bp_text_form_mark_empty(tctx, fobj);
                            }
                        }
                    }
                }
            }
        } else if (strcmp(op, "BI") == 0) {
            bp_saltar_imagen_linea(doc, arena, resources, &saldo_inl, &p, end);
        }

        n_ops = 0;
        bp_tok_buf_reset(&tb);
    }
    bp_gs_hondos_liberar(&hondos);
    bp_tok_buf_free(&tb);
}

static int bp_extraer_texto(bp_doc *doc, bp_kf_lector *lector, int page_idx, bp_text_span **out_spans, int *out_count) {
    bp_arena arena;
    bp_arena_init(&arena, 32 * 1024);

    bp_page_resolved page;
    if (bp_resolve_page(doc, &arena, page_idx, &page) != 0) {
        bp_arena_free(&arena);
        return -1;
    }

    /* Guard against decompressing massive multi-hundred-MB vector-only streams (e.g. CAD/quadtree
     * sheets) into RAM during text extraction: skip if no fonts/XObjects exist or stream > 4 MiB raw. */
    bp_val *contents = bp_dict_get_resolved(doc, &arena, page.page_dict, "Contents");
    size_t total_raw = 0;
    if (contents) {
        if (contents->type == BP_VAL_STREAM) {
            total_raw = contents->u.stream.data_len;
        } else if (contents->type == BP_VAL_ARRAY) {
            for (int i = 0; i < contents->u.arr.len; i++) {
                bp_val *it = bp_resolve(doc, &arena, contents->u.arr.items[i]);
                if (it && it->type == BP_VAL_STREAM) total_raw += it->u.stream.data_len;
            }
        }
    }
    bool has_font_or_xobj = false;
    if (page.resources && page.resources->type == BP_VAL_DICT) {
        if (bp_dict_get_resolved(doc, &arena, page.resources, "Font") ||
            bp_dict_get_resolved(doc, &arena, page.resources, "XObject")) {
            has_font_or_xobj = true;
        }
    }
    if (total_raw == 0 || !has_font_or_xobj || total_raw > 4u * 1024u * 1024u) {
        bp_arena_free(&arena);
        return 0;
    }

    bp_mat norm_ctm = bp_page_ctm_medidas(&page, 1.0, 1.0, NULL);
    size_t slen = 0;
    uint8_t *sdata = bp_load_page_contents(doc, &arena, page.page_dict, &slen);

    bp_span_vec vec = {NULL, 0, 0};
    if (sdata && slen > 0) {
        bp_text_ctx tctx;
        memset(&tctx, 0, sizeof(tctx));
        tctx.lector = lector;
        bp_kf_lector_pagina(lector);
        bp_extract_stream_text(doc, &arena, sdata, slen, page.resources, norm_ctm, &vec, 0, &tctx);
    }
    free(sdata);
    bp_arena_free(&arena);

    *out_spans = vec.items;
    *out_count = vec.len;
    return 0;
}

typedef struct { bp_doc *doc; bp_kf_lector *lector; int pagina; bp_text_span **spans; int *n, r; } bp_lectura_pedido;
static void *bp_texto_leer(void *arg) {
    bp_lectura_pedido *t = arg;
    bp_cuenta cuenta = {0}, *const fuera = bp_cuenta_abrir(&cuenta);
    const bp_reserva reserva = bp_reserva_pagina();
    bp_kf_reintentar(t->doc);
    t->r = bp_extraer_texto(t->doc, t->lector, t->pagina, t->spans, t->n);
    const bool falto = bp_reserva_a_medias(); /* un /ToUnicode sin leer, por ejemplo: saldría otro texto */
    bp_reserva_hilo = reserva;
    bp_cuenta_abrir(fuera);
    if (cuenta.sin_pila || falto) { /* a medias, no */
        bp_free_text_spans(*t->spans, *t->n);
        *t->spans = NULL;
        *t->n = 0;
        t->r = -1;
    }
    return NULL;
}

/* lector: lo leído de las fuentes en otras páginas, si es de una búsqueda. */
static int bp_extraer_con(bp_doc *doc, bp_kf_lector *lector, int page_idx, bp_text_span **out_spans, int *out_count) {
    *out_spans = NULL;
    *out_count = 0;
    if (!lector || page_idx < 0 || page_idx >= doc->page_count) return -1;
    bp_lectura_pedido t = {doc, lector, page_idx, out_spans, out_count, -1};
    (void)bp_con_pila(BP_PILA_DIBUJO, bp_texto_leer, &t); /* sin memoria, t.r queda en -1 */
    return t.r;
}

int bp_extract_text(bp_doc *doc, int page_idx, bp_text_span **out_spans, int *out_count) {
    if (!doc || !out_spans || !out_count) return -1;
    bp_kf_lector *lector = bp_kf_lector_nuevo();
    const int r = bp_extraer_con(doc, lector, page_idx, out_spans, out_count);
    bp_kf_lector_liberar(lector);
    return r;
}

void bp_free_text_spans(bp_text_span *spans, int count) {
    if (!spans) return;
    for (int i = 0; i < count; i++) free(spans[i].text);
    free(spans);
}

static const char *bp_strcasestr_ascii(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return hay;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return p;
    }
    return NULL;
}

/* false sin memoria para el lector o para los aciertos: una lista corta parecería entera. */
static bool bp_buscar_texto(bp_doc *doc, const char *query, bp_search_hit **out_hits, int *out_count, int max_hits) {
    int page_limit = doc->page_count;
    if (page_limit > 5000) page_limit = 5000;

    struct timespec ts0;
    clock_gettime(CLOCK_MONOTONIC, &ts0);

    bp_kf_lector *const lector = bp_kf_lector_nuevo();
    bool cabe = lector != NULL;
    bp_search_hit *hits = NULL;
    int hit_len = 0, hit_cap = 0;

    for (int p = 0; cabe && p < page_limit && hit_len < max_hits; p++) {
        if ((p & 31) == 31) {
            struct timespec ts1;
            clock_gettime(CLOCK_MONOTONIC, &ts1);
            double elapsed = (double)(ts1.tv_sec - ts0.tv_sec) + (double)(ts1.tv_nsec - ts0.tv_nsec) * 1e-9;
            if (elapsed > 2.5) break;
        }
        bp_text_span *spans = NULL;
        int n_spans = 0;
        if (bp_extraer_con(doc, lector, p, &spans, &n_spans) != 0) continue;

        for (int i = 0; i < n_spans && hit_len < max_hits; i++) {
            const char *m = bp_strcasestr_ascii(spans[i].text, query);
            if (m) {
                if (hit_len >= hit_cap) {
                    int nc = hit_cap ? hit_cap * 2 : 16;
                    bp_search_hit *nh = (bp_search_hit *)realloc(hits, (size_t)nc * sizeof(bp_search_hit));
                    if (!nh) {
                        cabe = false;
                        break;
                    }
                    hits = nh;
                    hit_cap = nc;
                }
                bp_search_hit *h = &hits[hit_len++];
                h->page_idx = p;
                h->x0 = spans[i].x0;
                h->y0 = spans[i].y0;
                h->x1 = spans[i].x1;
                h->y1 = spans[i].y1;
                size_t offset = (size_t)(m - spans[i].text);
                size_t start = offset > 40 ? offset - 40 : 0;
                snprintf(h->snippet, sizeof(h->snippet), "%s", spans[i].text + start);
            }
        }
        bp_free_text_spans(spans, n_spans);
    }
    bp_kf_lector_liberar(lector);
    if (!cabe) {
        free(hits);
        return false;
    }

    *out_hits = hits;
    *out_count = hit_len;
    return true;
}

typedef struct { bp_doc *doc; const char *que; bp_search_hit **hits; int *n, max; bool bien; } bp_busca_pedido;
static void *bp_busca_hacer(void *arg) {
    bp_busca_pedido *b = arg;
    b->bien = bp_buscar_texto(b->doc, b->que, b->hits, b->n, b->max);
    return NULL;
}

int bp_search_text(bp_doc *doc, const char *query, bp_search_hit **out_hits,
                   int *out_count, int max_hits) {
    if (!doc || !query || !*query || !out_hits || !out_count || max_hits <= 0) return -1;
    *out_hits = NULL;
    *out_count = 0;
    bp_busca_pedido b = {doc, query, out_hits, out_count, max_hits, false};
    return bp_con_pila(BP_PILA_DIBUJO, bp_busca_hacer, &b) && b.bien ? 0 : -1; /* todas las páginas en el mismo hilo */
}

void bp_free_search_hits(bp_search_hit *hits) {
    free(hits);
}

#if defined(KRIPTA_FIJO_OBJSTM) || defined(KRIPTA_FIJO_FRANJAS)
/* FIJO: bp_render_page de K0 (bp_render_page_k0) con, alrededor, el explorador de object streams (OBJSTM) y
 * la página por franjas (FRANJAS). */
#undef bp_render_page
static void bp_fj_conv_filas(const float *src, uint8_t *dst, size_t i0, size_t i1) {
    bp_conv_job j = {src, dst, i0, i1};
    BP_X86_FN(bp_conv_worker)(&j);
}

/* FRANJAS de página. Si el contenido de la página (hasta 4 KiB comprimidos) es solo q Q cm gs y Do de formularios, y
 * el dibujo iría por la ruta general de K0 (con hilos, sin presupuesto de memoria ajustado), se graba como un
 * formulario más (texturas hechas por K0 o por FRANJAS, composiciones guardadas) y cada franja hace fondo,
 * composiciones y bp_conv_worker sobre sus filas de la salida: sin la superficie float de la página. Devuelve 0 si
 * dibujó; 1 si no (entonces, K0). */
static int bp_fj_pagina(bp_doc *doc, int page_idx, int wpx, int hpx, const bp_render_opts *opts, uint8_t *rgba_out) {
    int num_threads = bp_get_num_threads(doc, opts);
    size_t npx = (size_t)wpx * (size_t)hpx;
    if (num_threads < 2 || npx < 262144u ||
        !(doc->mem_budget_bytes == 0 || doc->mem_budget_bytes >= 192u * 1024u * 1024u)) return 1;
    bp_arena arena;
    bp_arena_init(&arena, 64 * 1024);
    bp_page_resolved page;
    if (bp_resolve_page(doc, &arena, page_idx, &page) != 0 || !page.resources || page.resources->type != BP_VAL_DICT) {
        bp_arena_free(&arena);
        return 1;
    }
    bp_form_de_varias = !bp_dict_get(page.page_dict, "Resources");
    /* antes de descomprimir nada: flujos de contenido (uno o una matriz de hasta 8) que sumen poco; si no, K0 los
     * descomprimiría dos veces */
    bp_val *cv = bp_dict_get_resolved(doc, &arena, page.page_dict, "Contents");
    size_t bruto = 0;
    bool cabe = cv && (cv->type == BP_VAL_STREAM || cv->type == BP_VAL_ARRAY);
    if (cabe && cv->type == BP_VAL_STREAM) {
        bruto = cv->u.stream.data_len;
    } else if (cabe) {
        cabe = cv->u.arr.len >= 1 && cv->u.arr.len <= 8;
        for (int i = 0; cabe && i < cv->u.arr.len; i++) {
            bp_val *e = bp_resolve(doc, &arena, cv->u.arr.items[i]);
            if (!e || e->type != BP_VAL_STREAM) cabe = false;
            else bruto += e->u.stream.data_len;
        }
    }
    if (!cabe || bruto > 4096u) {
        bp_arena_free(&arena);
        return 1;
    }
    {   /* con apariencias de anotaciones que dibujar, K0, que las vuelve a leer: solo si lo de arriba no ha bastado */
        const bp_val *ar = NULL;
        size_t al = 0;
        if (bp_anot_preparar(doc, &arena, &page, &ar, &al)) {
            bp_arena_free(&arena);
            return 1;
        }
    }
    size_t len = 0;
    uint8_t *data = bp_load_page_contents(doc, &arena, page.page_dict, &len);
    if (!data || len == 0 || len > 4096u || !bp_fj_solo_ops(doc, &arena, data, len, page.resources, false) ||
        bp_pagina_funde(doc, &arena, page.resources)) {
        free(data);
        bp_arena_free(&arena);
        return 1;
    }
    /* el prólogo de bp_render_page: fuentes si se pidió carpeta, matriz y fondo */
    bp_pedir_font_dir(doc, opts);
    bp_mat base_ctm = bp_compute_page_ctm(&page, wpx, hpx, opts);
    bp_c1_pagina_de(&page, base_ctm, opts, wpx, hpx, 0);
    bp_vt_empezar(opts, wpx, hpx);
    base_ctm = bp_vt_matriz(&page, base_ctm);
    bp_mom_desde(bp_page_entera(&page));
    float bg[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    if (opts && opts->bg_rgba != 0) {
        bg[0] = ((opts->bg_rgba >> 24) & 0xFFu) / 255.0f;
        bg[1] = ((opts->bg_rgba >> 16) & 0xFFu) / 255.0f;
        bg[2] = ((opts->bg_rgba >> 8) & 0xFFu) / 255.0f;
        bg[3] = (opts->bg_rgba & 0xFFu) / 255.0f;
    }
    bp_fj_rec R;
    memset(&R, 0, sizeof(R));
    R.depth = 0;
    R.ok = true;
    bp_fj_rec *prev = bp_fj_r;
    bp_fj_r = &R;
    __atomic_add_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    bp_surface fs = {wpx, hpx, bp_fj_nada, false, NULL, 0.0f};
    bp_exec_content_stream_impl(doc, &arena, NULL, data, len, page.resources, base_ctm, &fs, num_threads, 0);
    bp_fj_r = prev;
    __atomic_sub_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    free(data);
    bool hecho = R.ok && bp_fj_pagina_franjas(&R, wpx, hpx, num_threads, bg, rgba_out, bp_fj_conv_filas);
    bp_fj_rec_liberar(doc, &R);
    bp_arena_free(&arena);
    return hecho ? 0 : 1;
}

/* En *falta, si ha faltado memoria o pila: 2, algo no se ha pintado, y es un error; 1, algo se ha pintado de otra manera. *momentos: si se
 * puede componer con media y varianza y, a la vuelta, si se ha hecho. *honda: si hay pila para BP_FORM_NIVELES_HONDA y, a la vuelta, si
 * ha faltado algo por no haberla. */
static int bp_pagina_dibujar(bp_doc *doc, int page_idx, int wpx, int hpx,
                             const bp_render_opts *opts, uint8_t *rgba_out, int *falta, int *momentos, bool *honda) {
    bool valida = (doc && rgba_out && wpx > 0 && hpx > 0 && page_idx >= 0 && page_idx < doc->page_count &&
                   BP_MEDIDAS_CABEN(wpx, hpx));
    const bp_hilo_antes antes = bp_hilo_subir();
    void *ex = NULL;
    bp_arena fa;
    bp_cuenta cuenta = {.lista = true, .sin_momentos = !*momentos, .honda = *honda};
    bp_cuenta *const fuera = bp_cuenta_abrir(&cuenta);
    const unsigned faltas = bp_faltas;
    const bp_reserva reserva = bp_reserva_pagina();
    const bp_kf_recorte recorte_fuera = bp_kf_recorte_apartar();
    const bp_tk tk_fuera = bp_tk_apartar();
    if (valida) {
        bp_kf_pagina(doc, wpx, hpx);
        bp_inl_pagina();
        bp_grupos_pagina(doc, page_idx, wpx, hpx);
        bp_rt_pagina(wpx, hpx);
        bp_patron_pagina();
        bp_dec_pagina(doc);
        bp_formularios_pagina();
        bp_mg_pagina();
        bp_arena_init(&fa, 16 * 1024);
        bp_page_resolved pg;
        const bool hay = bp_resolve_page(doc, &fa, page_idx, &pg) == 0;
        if (hay) bp_her_medida(doc, &fa, &pg, opts, wpx, hpx);
        if (hay && pg.resources && pg.resources->type == BP_VAL_DICT)
            ex = bp_fijo_explorar_ini(doc, pg.resources, bp_get_num_threads(doc, opts));
    }
    int r;
    if (valida) bp_patron_abrir();
    bp_mom_pagina_nueva();
    if (valida && bp_fj_pagina(doc, page_idx, wpx, hpx, opts, rgba_out) == 0) r = 0;
    else {
        bp_mom_empezar(); /* bp_fj_pagina puede haber decidido ya, pero no ha pintado */
        cuenta.con_momentos = false;
        r = bp_render_page_k0(doc, page_idx, wpx, hpx, opts, rgba_out);
    }
    bp_mom_pagina_nueva();
    bp_fijo_explorar_fin(ex);
    if (valida) bp_patron_cerrar();
    if (valida) bp_arena_free(&fa);
    bp_hilo_volver(antes);
    bp_her_soltar(); /* este hilo puede no volver a dibujar */
    bp_hc_soltar();
    bp_mg_soltar();
    bp_memo_pagina();
    bp_kf_recorte_volver(recorte_fuera);
    bp_tk_volver(tk_fuera);
    bp_cuenta_abrir(fuera);
    free(cuenta.letras);
    bp_img_pagadas_soltar(&cuenta);
    *falta = cuenta.sin_pila || bp_faltas != faltas ? 2
           : cuenta.dudosa || bp_reserva_a_medias() ? 1 : 0;
    *momentos = cuenta.con_momentos;
    *honda = cuenta.hondo;
    bp_reserva_hilo = reserva;
    return *falta == 2 ? -1 : r;
}

/* Lo que puede costar repetirla con un hilo, en segundos: lo que tardó la primera vez, por sus hilos, o la CPU que gastó el proceso, lo
 * menor (con la máquina cargada, el reloj cuenta también lo que esperó). Si es más, o si tardó diez veces eso, se queda como está y se
 * dice: un documento hecho para tardar no cuesta el doble. */
#define BP_REPETIR_HASTA 2.0
static double bp_reloj(clockid_t cual) { /* -1 si no se sabe */
    struct timespec t;
    return clock_gettime(cual, &t) ? -1 : (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
static bool bp_repetir_vale(double tardo, double cpu, double cpu_ya) {
    return tardo <= BP_REPETIR_HASTA || (tardo <= 10 * BP_REPETIR_HASTA && cpu >= 0 && cpu_ya >= cpu && cpu_ya - cpu <= BP_REPETIR_HASTA);
}
typedef struct { bp_doc *doc; int pagina, wpx, hpx; const bp_render_opts *opts; uint8_t *rgba; int r, falta; bool honda; } bp_pagina_pedido;
static void *bp_pagina_hacer(void *arg) {
    bp_pagina_pedido *p = arg;
    const double empieza = bp_reloj(CLOCK_MONOTONIC), cpu = bp_reloj(CLOCK_PROCESS_CPUTIME_ID);
    const bool honda = p->honda;
    int momentos = 1;
    p->r = bp_pagina_dibujar(p->doc, p->pagina, p->wpx, p->hpx, p->opts, p->rgba, &p->falta, &momentos, &p->honda);
    const int hilos = p->falta ? bp_get_num_threads(p->doc, p->opts) : 1;
    if (hilos > 1 && bp_repetir_vale((bp_reloj(CLOCK_MONOTONIC) - empieza) * hilos, cpu, bp_reloj(CLOCK_PROCESS_CPUTIME_ID))) { /* cada hilo pide lo suyo: con uno puede caber */
        bp_render_opts uno = {0};
        if (p->opts) uno = *p->opts;
        uno.num_threads = 1;
        momentos = 1;
        p->honda = honda;
        p->r = bp_pagina_dibujar(p->doc, p->pagina, p->wpx, p->hpx, &uno, p->rgba, &p->falta, &momentos, &p->honda);
    }
    if (momentos && p->falta) { /* sin varianza pide menos; si faltaba algo ya no es lo mismo, y se dice (bp_render_incomplete) */
        momentos = 0;
        p->honda = honda;
        p->r = bp_pagina_dibujar(p->doc, p->pagina, p->wpx, p->hpx, p->opts, p->rgba, &p->falta, &momentos, &p->honda);
        if (!p->falta) p->falta = 1;
    }
    return NULL;
}

static _Thread_local bool bp_a_medias; /* bp_render_incomplete */
int bp_render_incomplete(void) { return bp_a_medias; }

int bp_render_page(bp_doc *doc, int page_idx, int wpx, int hpx,
                   const bp_render_opts *opts, uint8_t *rgba_out) {
    bp_pagina_pedido p = {doc, page_idx, wpx, hpx, opts, rgba_out, -1, 0, false};
    const size_t bytes = wpx > 0 && hpx > 0 ? (size_t)wpx * (size_t)hpx * 4u : 0u;
    bp_estreno e;
    bp_memoria_partir(rgba_out, bytes);
    bp_memoria_entera(rgba_out, bytes);
    const bool hay_pagina = doc && page_idx >= 0 && page_idx < doc->page_count; /* si no la hay, la memoria ni se pide */
    bp_estreno_empezar(&e, rgba_out, hay_pagina && bp_get_num_threads(doc, opts) > 1 ? bytes : 0u);
    bool hecha = bp_con_pila(BP_PILA_DIBUJO, bp_pagina_hacer, &p); /* sin memoria, p.r queda en -1 */
    if (hecha && p.honda) { /* más de BP_FORM_NIVELES formularios, uno dentro de otro */
        const int r = p.r;
        bool cabe = bp_en_pila(BP_PILA_HONDA, bp_pagina_hacer, &p);
        if (cabe && p.falta == 2) { /* no ha cabido: como sin ella */
            cabe = false;
            p.honda = false;
            hecha = bp_con_pila(BP_PILA_DIBUJO, bp_pagina_hacer, &p);
        } else if (p.r != 0) {
            p.r = r;
        }
        if (!cabe) { /* falta lo de más adentro, y es por memoria: un error */
            p.falta = 2;
            p.r = -1;
        }
    }
    bp_estreno_acabar(&e);
    bp_a_medias = !hecha || p.falta != 0;
    return p.r;
}
#endif
