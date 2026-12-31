/* SPDX-License-Identifier: AGPL-3.0-only */
/* Sombreados axial, radial y de malla (ISO 32000-1, 8.7.4.5.3 a 8.7.4.5.8) y patrones de mosaico (8.7.3).
 *
 * Contribuciones de optimización de Kripta Studios, 2026-12-18, a la malla tipo 5:
 *   - K31: descompresión paralela con work_steal; cada tramo toma un ticket atómico y on_wave los ordena por
 *     global_off y comprueba que no falte ninguno.
 *   - K36: la descompresión se solapa con el rasterizado por una cola acotada en los slots de ring_mem
 *     (kripta_malla5_cola_solape.inc). Solo cuando no arranca G2_FUSION (kripta_malla5_fusion_inflado.inc).
 * Las activa kripta_profile.h; sin ellas la malla va por el código original. */
#include "bp_internal.h"
#if defined(KRIPTA_P6)
#include "sistema/kripta_hilos_trozos.h" /* P6 */
#endif /* sin P6, bp_p_repartir es el bucle en serie de bp_internal.h */
#include "flujos/bp_par_flate.h"
#include <limits.h>
#include <float.h>
#include <sched.h> /* sched_yield: en MinGW, pthread.h no la trae */
#if defined(__x86_64__)
#include <immintrin.h>
#elif defined(__aarch64__)
#include <arm_neon.h>
#endif

/* ==================== Common Color Space & Function Helpers ==================== */

typedef enum bp_cs_kind {
    BP_CS_GRAY = 0,
    BP_CS_RGB  = 1,
    BP_CS_CMYK = 2,
    BP_CS_TINT = 3,
    BP_CS_INDEXED = 4,
    BP_CS_LAB = 5
} bp_cs_kind;

enum { BP_CS_MAX_COMPS = BP_CS_ESPECIAL_MAX }; /* las tintas que admite un DeviceN (ISO 32000-1, anexo C) */

typedef struct bp_cs_info {
    bp_cs_kind kind;
    int n_comps;
    bp_cs_kind alt_kind;
    int alt_comps;
    bp_ps_func *tint_fn;
    int hival;
    uint8_t *lookup;
    size_t lookup_len;
    kripta_cal cal; /* si él, su alternativo o su base son CalGray o CalRGB, o un ICCBased con perfil */
    double lab[4]; /* el /Range de Lab, si lo es él, su alternativo o su base */
} bp_cs_info;

static void bp_cs_destroy(bp_cs_info *cs) {
    if (!cs) return;
    if (cs->tint_fn) {
        bp_func_free(cs->tint_fn);
        cs->tint_fn = NULL;
    }
    if (cs->lookup) {
        free(cs->lookup);
        cs->lookup = NULL;
    }
}

static bool bp_cs_parse_basic(bp_doc *doc, bp_arena *arena, bp_val *cs_val,
                              bp_cs_kind *kind_out, int *comps_out, kripta_cal *cal, int depth) {
    if (depth > 8) return false;
    cs_val = bp_resolve(doc, arena, cs_val);
    if (!cs_val) return false;

    if (cs_val->type == BP_VAL_NAME) {
        const char *name = cs_val->u.str.s;
        if (strcmp(name, "DeviceGray") == 0 || strcmp(name, "CalGray") == 0 ||
            strcmp(name, "G") == 0) {
            *kind_out = BP_CS_GRAY;
            *comps_out = 1;
            return true;
        }
        if (strcmp(name, "DeviceRGB") == 0 || strcmp(name, "CalRGB") == 0 ||
            strcmp(name, "RGB") == 0) {
            *kind_out = BP_CS_RGB;
            *comps_out = 3;
            return true;
        }
        if (strcmp(name, "DeviceCMYK") == 0 || strcmp(name, "CMYK") == 0) {
            *kind_out = BP_CS_CMYK;
            *comps_out = 4;
            return true;
        }
        return false;
    }

    if (cs_val->type == BP_VAL_ARRAY && cs_val->u.arr.len >= 1) {
        bp_val *tag = bp_resolve(doc, arena, cs_val->u.arr.items[0]);
        if (!tag || tag->type != BP_VAL_NAME) return false;
        const char *t = tag->u.str.s;
        if (strcmp(t, "CalGray") == 0 || strcmp(t, "CalRGB") == 0) kripta_cal_leer(doc, arena, cs_val, cal);
        if (strcmp(t, "DeviceGray") == 0 || strcmp(t, "CalGray") == 0) {
            *kind_out = BP_CS_GRAY;
            *comps_out = 1;
            return true;
        }
        if (strcmp(t, "DeviceRGB") == 0 || strcmp(t, "CalRGB") == 0) {
            *kind_out = BP_CS_RGB;
            *comps_out = 3;
            return true;
        }
        if (strcmp(t, "DeviceCMYK") == 0) {
            *kind_out = BP_CS_CMYK;
            *comps_out = 4;
            return true;
        }
        if (strcmp(t, "ICCBased") == 0 && cs_val->u.arr.len >= 2) {
            bp_val *icc = bp_resolve(doc, arena, cs_val->u.arr.items[1]);
            if (icc && icc->type == BP_VAL_STREAM) {
                const kripta_cal *perfil = kripta_icc_cal(doc, arena, cs_val);
                if (perfil) {
                    *cal = *perfil;
                    *kind_out = perfil->gris ? BP_CS_GRAY : BP_CS_RGB;
                    *comps_out = perfil->gris ? 1 : 3;
                    return true;
                }
                cal->tintas = kripta_icc_tintas(doc, arena, cs_val);
                if (cal->tintas) { *kind_out = BP_CS_CMYK; *comps_out = 4; return true; }
                bp_val *alt = bp_dict_get_resolved(doc, arena, icc->u.stream.dict, "Alternate");
                if (alt && bp_cs_parse_basic(doc, arena, alt, kind_out, comps_out, cal, depth + 1)) {
                    return true;
                }
                int n = (int)bp_val_int(bp_dict_get_resolved(doc, arena, icc->u.stream.dict, "N"), 3);
                if (n == 1) { *kind_out = BP_CS_GRAY; *comps_out = 1; return true; }
                if (n == 4) { *kind_out = BP_CS_CMYK; *comps_out = 4; return true; }
                *kind_out = BP_CS_RGB; *comps_out = 3; return true;
            }
        }
    }
    return false;
}

/* bp_cs_parse_basic, y también Lab con su /Range. */
static bool bp_cs_parse_base(bp_doc *doc, bp_arena *arena, bp_val *cs_val, bp_cs_kind *kind, int *comps, bp_cs_info *cs) {
    if (bp_cs_parse_basic(doc, arena, cs_val, kind, comps, &cs->cal, 0)) return true;
    cs_val = bp_resolve(doc, arena, cs_val);
    if (!cs_val || cs_val->type != BP_VAL_ARRAY || cs_val->u.arr.len < 2 ||
        !bp_val_is_name(bp_resolve(doc, arena, cs_val->u.arr.items[0]), "Lab")) return false;
    bp_lab_rango(doc, arena, cs_val, cs->lab);
    *kind = BP_CS_LAB;
    *comps = 3;
    return true;
}

/* Un espacio que no se entiende queda en DeviceRGB. */
static void bp_cs_init(bp_doc *doc, bp_arena *arena, bp_val *cs_val, bp_cs_info *out) {
    memset(out, 0, sizeof(*out));
    cs_val = bp_resolve(doc, arena, cs_val);
    if (!cs_val) {
        out->kind = BP_CS_RGB;
        out->n_comps = 3;
        return;
    }

    if (bp_cs_parse_base(doc, arena, cs_val, &out->kind, &out->n_comps, out)) return;

    if (cs_val->type == BP_VAL_ARRAY && cs_val->u.arr.len >= 1) {
        bp_val *tag = bp_resolve(doc, arena, cs_val->u.arr.items[0]);
        if (tag && tag->type == BP_VAL_NAME) {
            if ((strcmp(tag->u.str.s, "Separation") == 0 || strcmp(tag->u.str.s, "DeviceN") == 0) &&
                cs_val->u.arr.len >= 4) {
                int n_in = 1;
                if (strcmp(tag->u.str.s, "DeviceN") == 0) {
                    bp_val *names = bp_resolve(doc, arena, cs_val->u.arr.items[1]);
                    if (names && names->type == BP_VAL_ARRAY && names->u.arr.len > 0) {
                        n_in = names->u.arr.len < BP_CS_MAX_COMPS ? names->u.arr.len : BP_CS_MAX_COMPS;
                    }
                }
                bp_val *alt = cs_val->u.arr.items[2];
                bp_val *tint = cs_val->u.arr.items[3];
                if (!bp_cs_parse_base(doc, arena, alt, &out->alt_kind, &out->alt_comps, out)) {
                    out->alt_kind = BP_CS_RGB;
                    out->alt_comps = 3;
                }
                out->tint_fn = bp_func_compile(doc, arena, tint);
                if (out->tint_fn) {
                    out->kind = BP_CS_TINT;
                    out->n_comps = n_in;
                    return;
                }
            } else if (strcmp(tag->u.str.s, "Indexed") == 0 && cs_val->u.arr.len >= 4) {
                bp_val *base = cs_val->u.arr.items[1];
                int hival = (int)bp_val_int(bp_resolve(doc, arena, cs_val->u.arr.items[2]), 255);
                if (hival < 0) hival = 0;
                if (hival > 255) hival = 255;
                if (!bp_cs_parse_base(doc, arena, base, &out->alt_kind, &out->alt_comps, out)) {
                    out->alt_kind = BP_CS_RGB;
                    out->alt_comps = 3;
                }
                bp_val *lut = bp_resolve(doc, arena, cs_val->u.arr.items[3]);
                if (lut && lut->type == BP_VAL_STREAM) {
                    out->lookup = bp_decode_stream(doc, arena, lut, &out->lookup_len);
                } else if (lut && lut->type == BP_VAL_STR && lut->u.str.len > 0) {
                    out->lookup_len = lut->u.str.len;
                    out->lookup = (uint8_t *)malloc(out->lookup_len);
                    if (out->lookup) memcpy(out->lookup, lut->u.str.s, out->lookup_len);
                }
                out->hival = hival;
                out->kind = BP_CS_INDEXED;
                out->n_comps = 1;
                return;
            }
        }
    }

    out->kind = BP_CS_RGB;
    out->n_comps = 3;
}

static inline void bp_basic_to_rgb(bp_cs_kind kind, const double *c,
                                   float *r, float *g, float *b) {
    switch (kind) {
        case BP_CS_GRAY: {
            float v = bp_clampf((float)c[0], 0.0f, 1.0f);
            *r = v; *g = v; *b = v;
            break;
        }
        case BP_CS_CMYK: {
            const float tintas[4] = {(float)c[0], (float)c[1], (float)c[2], (float)c[3]};
            float rgb[3];
            kripta_cmyk_rgb(tintas, rgb);
            *r = rgb[0]; *g = rgb[1]; *b = rgb[2];
            break;
        }
        default: {
            *r = bp_clampf((float)c[0], 0.0f, 1.0f);
            *g = bp_clampf((float)c[1], 0.0f, 1.0f);
            *b = bp_clampf((float)c[2], 0.0f, 1.0f);
            break;
        }
    }
}

/* L*a*b* a sRGB, con la misma cuenta que bp_render.c. */
static void bp_cs_lab(const bp_cs_info *cs, const double *c, float *r, float *g, float *b) {
    const double L = bp_clampd(c[0], 0.0, 100.0), fy = (L + 16.0) / 116.0;
    const double f[3] = {fy + bp_clampd(c[1], cs->lab[0], cs->lab[1]) / 500.0, fy, fy - bp_clampd(c[2], cs->lab[2], cs->lab[3]) / 200.0};
    double t[3];
    for (int i = 0; i < 3; i++) t[i] = f[i] * f[i] * f[i] > 0.008856 ? f[i] * f[i] * f[i] : (f[i] - 16.0 / 116.0) / 7.787;
    const double X = t[0] * 0.95047, Y = t[1], Z = t[2] * 1.08883;
    const double v[3] = {3.2406 * X - 1.5372 * Y - 0.4986 * Z, -0.9689 * X + 1.8758 * Y + 0.0415 * Z,
                         0.0557 * X - 0.2040 * Y + 1.0570 * Z};
    float *const sal[3] = {r, g, b};
    for (int i = 0; i < 3; i++)
        *sal[i] = bp_clampf((float)(v[i] > 0.0031308 ? 1.055 * pow(v[i], 1.0 / 2.4) - 0.055 : 12.92 * v[i]), 0.0f, 1.0f);
}

/* Un color del propio espacio, o del alternativo, o de la base. */
static inline void bp_cs_base_rgb(const bp_cs_info *cs, bp_cs_kind kind, const double *c, float *r, float *g, float *b) {
    if (kind == BP_CS_LAB) {
        bp_cs_lab(cs, c, r, g, b);
    } else if (kind == BP_CS_CMYK && cs->cal.tintas) {
        const float tintas[4] = {(float)c[0], (float)c[1], (float)c[2], (float)c[3]};
        float rgb[3];
        kripta_cmyk_perfil_rgb(cs->cal.tintas, tintas, rgb);
        *r = rgb[0]; *g = rgb[1]; *b = rgb[2];
    } else {
        bp_basic_to_rgb(kind, c, r, g, b);
    }
}

/* La entrada v de la paleta de un Indexed, en componentes de su base. */
static void bp_cs_indice(const bp_cs_info *cs, double v, double base[4]) {
    int idx = (int)lrint(v);
    if (idx < 0) idx = 0;
    if (idx > cs->hival) idx = cs->hival;
    size_t off = (size_t)idx * (size_t)cs->alt_comps;
    memset(base, 0, 4 * sizeof(double));
    if (cs->lookup && off + (size_t)cs->alt_comps <= cs->lookup_len) {
        for (int k = 0; k < cs->alt_comps && k < 4; k++) {
            base[k] = (double)cs->lookup[off + (size_t)k] / 255.0;
        }
    }
    if (cs->alt_kind == BP_CS_LAB) {
        base[0] *= 100.0;
        for (int k = 0; k < 2; k++) base[1 + k] = cs->lab[2 * k] + base[1 + k] * (cs->lab[2 * k + 1] - cs->lab[2 * k]);
    }
}

static inline void bp_cs_a_rgb_sin_cal(const bp_cs_info *cs, const double *c,
                                float *r, float *g, float *b) {
    if (cs->kind == BP_CS_TINT && cs->tint_fn) {
        double alt[8] = {0};
        bp_func_eval(cs->tint_fn, c, cs->n_comps, alt, cs->alt_comps);
        bp_cs_base_rgb(cs, cs->alt_kind, alt, r, g, b);
        return;
    }
    if (cs->kind == BP_CS_INDEXED && cs->lookup) {
        double base[4];
        bp_cs_indice(cs, c[0], base);
        bp_cs_base_rgb(cs, cs->alt_kind, base, r, g, b);
        return;
    }
    bp_cs_base_rgb(cs, cs->kind, c, r, g, b);
}

static inline void bp_cs_to_rgb(const bp_cs_info *cs, const double *c, float *r, float *g, float *b) {
    bp_cs_a_rgb_sin_cal(cs, c, r, g, b);
    if (cs->cal.hay) {
        float rgb[3] = {*r, *g, *b};
        kripta_cal_rgb(&cs->cal, rgb);
        *r = rgb[0]; *g = rgb[1]; *b = rgb[2];
    }
}

struct bp_cs_info *bp_cs_especial(bp_doc *doc, bp_arena *arena, bp_val *cs, int *comps) {
    bp_cs_info *esp = (bp_cs_info *)malloc(sizeof(*esp));
    if (!esp) return NULL;
    bp_cs_init(doc, arena, cs, esp);
    bp_func_por_pixel(esp->tint_fn);
    if (esp->kind == BP_CS_TINT || esp->kind == BP_CS_INDEXED || esp->kind == BP_CS_LAB) {
        *comps = esp->n_comps;
        return esp;
    }
    bp_cs_especial_liberar(esp);
    return NULL;
}

void bp_cs_especial_rgb(const struct bp_cs_info *cs, const double *comps, float rgb[3]) {
    bp_cs_to_rgb(cs, comps, &rgb[0], &rgb[1], &rgb[2]);
}

void bp_cs_especial_liberar(struct bp_cs_info *cs) {
    bp_cs_destroy(cs);
    free(cs);
}

typedef struct bp_sh_func_set {
    bp_ps_func *single;
    bp_ps_func *arr[BP_CS_MAX_COMPS];
    int n_arr;
    bool identity;
} bp_sh_func_set;

static void bp_sh_func_destroy(bp_sh_func_set *fs) {
    if (!fs) return;
    if (fs->single) {
        bp_func_free(fs->single);
        fs->single = NULL;
    }
    for (int i = 0; i < fs->n_arr; i++) {
        if (fs->arr[i]) {
            bp_func_free(fs->arr[i]);
            fs->arr[i] = NULL;
        }
    }
    fs->n_arr = 0;
}

/* La /Function de un sombreado axial, radial o de malla: una de una entrada, o una por componente (ISO 32000-1, tablas 80 a
 * 84). Con otro número de entradas no vale, y el sombreado no se pinta. */
static bool bp_sh_func_init(bp_doc *doc, bp_arena *arena, bp_val *fn_val, bp_sh_func_set *out) {
    memset(out, 0, sizeof(*out));
    fn_val = bp_resolve(doc, arena, fn_val);
    if (!fn_val) return false;
    if (bp_val_is_name(fn_val, "Identity")) {
        out->identity = true;
        return true;
    }
    if (fn_val->type == BP_VAL_ARRAY) {
        int n = fn_val->u.arr.len;
        if (n <= 0 || n > BP_CS_MAX_COMPS) return false;
        out->n_arr = n;
        for (int i = 0; i < n; i++) {
            bp_val *item = bp_resolve(doc, arena, fn_val->u.arr.items[i]);
            if (!item) { bp_sh_func_destroy(out); return false; }
            out->arr[i] = bp_func_compile(doc, arena, item);
            if (!out->arr[i] || bp_func_entradas(out->arr[i]) != 1) { bp_sh_func_destroy(out); return false; }
        }
        return true;
    }
    out->single = bp_func_compile(doc, arena, fn_val);
    if (out->single && bp_func_entradas(out->single) != 1) bp_sh_func_destroy(out);
    return out->single != NULL;
}

/* Entre qué valores de t cambia: fuera de /Domain vale lo que en el borde. No es /Identity. */
static void bp_sh_func_dominio(const bp_sh_func_set *fs, double d[2]) {
    bp_func_dominio(fs->n_arr > 0 ? fs->arr[0] : fs->single, d);
    for (int i = 1; i < fs->n_arr; i++) {
        double o[2];
        bp_func_dominio(fs->arr[i], o);
        d[0] = fmin(d[0], o[0]);
        d[1] = fmax(d[1], o[1]);
    }
}

static inline void bp_sh_func_eval(const bp_sh_func_set *fs, double t,
                                   double *out, int n_out) {
    if (fs->identity) {
        for (int i = 0; i < n_out; i++) out[i] = t;
        return;
    }
    if (fs->n_arr > 0) {
        int n = n_out < fs->n_arr ? n_out : fs->n_arr;
        for (int i = 0; i < n; i++) {
            bp_func_eval(fs->arr[i], &t, 1, &out[i], 1);
        }
        return;
    }
    if (fs->single) {
        bp_func_eval(fs->single, &t, 1, out, n_out);
    }
}

/* Lo que falte, o no sea un booleano o un entero, queda en false. */
static void bp_read_bool_pair(bp_doc *doc, bp_arena *arena, bp_val *arr, bool out[2]) {
    out[0] = false;
    out[1] = false;
    arr = bp_resolve(doc, arena, arr);
    if (!arr || arr->type != BP_VAL_ARRAY || arr->u.arr.len < 2) return;
    for (int i = 0; i < 2; i++) {
        bp_val *v = bp_resolve(doc, arena, arr->u.arr.items[i]);
        if (!v) continue;
        if (v->type == BP_VAL_BOOL) out[i] = (v->u.b != 0);
        else if (v->type == BP_VAL_INT) out[i] = (v->u.i != 0);
    }
}

static bool bp_read_num_array(bp_doc *doc, bp_arena *arena, bp_val *arr,
                              double *out, int max_n, int *len_out) {
    arr = bp_resolve(doc, arena, arr);
    if (!arr || arr->type != BP_VAL_ARRAY) return false;
    int n = arr->u.arr.len;
    if (n > max_n) n = max_n;
    for (int i = 0; i < n; i++) {
        bp_val *v = bp_resolve(doc, arena, arr->u.arr.items[i]);
        out[i] = bp_val_num(v, 0.0);
    }
    if (len_out) *len_out = n;
    return true;
}

/* ==================== 1. Shading Type 2 (Axial) & Type 3 (Radial) ==================== */

#define BP_SH23_LUT_N 1024

typedef struct bp_sh23_job {
    int y0, y1;
    int px0, px1; /* las columnas que deja ver el recorte; las dos a cero, todas */
    int sh_type;
    bp_mat inv_ctm;
    bool has_bbox;
    double bbox[4];
    double x0, y0_c, r0;
    double x1, y1_c, r1;
    double dx, dy, dr, denom_axial, A_rad;
    double dom0, dom_span;
    bool ext0, ext1;
    const bp_sh_func_set *fn;
    const bp_cs_info *cs;
    const float (*rgb_lut)[3];
    const uint8_t *clip_mask;
    float alpha;
    bp_blend_mode bm;
    bp_surface *surf;
} bp_sh23_job;

static inline void bp_sh23_lut_sample(const float (*lut)[3], double sv,
                                      float *cr, float *cg, float *cb) {
    float f = (float)(sv * (double)(BP_SH23_LUT_N - 1));
    if (isnan(f)) f = 0.0f; /* una matriz infinita da NaN en el parámetro */
    int k = f >= (float)(BP_SH23_LUT_N - 1) ? BP_SH23_LUT_N - 1 : (f > 0.0f ? (int)f : 0);
    if (k >= BP_SH23_LUT_N - 1) {
        *cr = lut[BP_SH23_LUT_N - 1][0];
        *cg = lut[BP_SH23_LUT_N - 1][1];
        *cb = lut[BP_SH23_LUT_N - 1][2];
        return;
    }
    float t = f - (float)k;
    *cr = lut[k][0] + (lut[k + 1][0] - lut[k][0]) * t;
    *cg = lut[k][1] + (lut[k + 1][1] - lut[k][1]) * t;
    *cb = lut[k][2] + (lut[k + 1][2] - lut[k][2]) * t;
}

static void *bp_sh23_worker(void *arg) {
    const bp_sh23_job *j = (const bp_sh23_job *)arg;
    bp_surface *surf = j->surf;
    const int w = surf->w;
    const bp_mat inv = j->inv_ctm;
    const bool has_bbox = j->has_bbox;
    const double *bbox = j->bbox;
    const double dom0 = j->dom0;
    const double dom_span = j->dom_span;
    const int n_comps = j->cs->n_comps;
    const float (*lut)[3] = j->rgb_lut;
    const bool opaque_normal = (!j->clip_mask && j->alpha >= 0.9999f && j->bm == BP_BM_NORMAL);
    const bool directo = j->alpha >= 0.9999f && j->bm == BP_BM_NORMAL && !surf->premul; /* donde el recorte deja pasar todo, es poner su color */
    const int ini = j->px1 > 0 ? j->px0 : 0, fin = j->px1 > 0 ? j->px1 : w;

    if (j->sh_type == 0) { /* solo la forma: lo cubre todo */
        for (int py = j->y0; py < j->y1; py++) {
            for (int idx = py * w + ini; idx < py * w + fin; idx++) {
                const float ca = j->clip_mask ? j->alpha * ((float)j->clip_mask[idx] * (1.0f / 255.0f)) : j->alpha;
                if (directo && ca >= 0.9999f) surf->rgba[(size_t)idx * 4u + 3u] = 1.0f;
                else if (!j->clip_mask || j->clip_mask[idx] != 0) bp_composite_pixel(surf, idx, 0.0f, 0.0f, 0.0f, ca, j->bm);
            }
        }
        return NULL;
    }
    if (j->sh_type == 2) {
        const double inv_den = 1.0 / j->denom_axial;
        const double ds_dx = (inv.a * j->dx + inv.b * j->dy) * inv_den;
        const double ds_dy = (inv.c * j->dx + inv.d * j->dy) * inv_den;
        const double s_base = ((inv.e - j->x0) * j->dx + (inv.f - j->y0_c) * j->dy) * inv_den;

        for (int py = j->y0; py < j->y1; py++) {
            const double cy = (double)py + 0.5;
            double sx = inv.a * 0.5 + inv.c * cy + inv.e;
            double sy = inv.b * 0.5 + inv.d * cy + inv.f;
            double s = s_base + 0.5 * ds_dx + cy * ds_dy;
            int idx = py * w + ini;
            const int tope = py * w + fin;

            if (ini > 0) { /* hasta donde no se ve, solo las sumas: así llegan con el mismo redondeo */
                double v[3] = {sx, sy, s};
                bp_sumar_veces(v, (const double[3]){inv.a, inv.b, ds_dx}, ini);
                sx = v[0], sy = v[1], s = v[2];
            }
            for (; idx < tope; idx++, sx += inv.a, sy += inv.b, s += ds_dx) {
                float ca = j->alpha;
                if (j->clip_mask) {
                    uint8_t cm = j->clip_mask[idx];
                    if (cm == 0) continue;
                    ca *= (float)cm * (1.0f / 255.0f);
                }
                if (has_bbox) {
                    if (sx < bbox[0] || sx > bbox[2] || sy < bbox[1] || sy > bbox[3]) continue;
                }

                double sv = s;
                if (sv < 0.0) {
                    if (!j->ext0) continue;
                    sv = 0.0;
                } else if (sv > 1.0) {
                    if (!j->ext1) continue;
                    sv = 1.0;
                }

                float cr, cg, cb;
                if (lut) {
                    bp_sh23_lut_sample(lut, sv, &cr, &cg, &cb);
                } else {
                    double t = dom0 + sv * dom_span;
                    double comps[BP_CS_MAX_COMPS] = {0};
                    bp_sh_func_eval(j->fn, t, comps, n_comps);
                    bp_cs_to_rgb(j->cs, comps, &cr, &cg, &cb);
                }
                if (opaque_normal || (directo && ca >= 0.9999f)) {
                    float *dp = &surf->rgba[(size_t)idx * 4u];
                    dp[0] = cr; dp[1] = cg; dp[2] = cb; dp[3] = 1.0f;
                } else {
                    bp_composite_pixel(surf, idx, cr, cg, cb, ca, j->bm);
                }
            }
        }
    } else {
        /* ShadingType 3: Radial (exact ISO 32000-2 quadratic solver) */
        const double dx = j->dx, dy = j->dy, dr = j->dr;
        const double r0 = j->r0;
        const bool concentric = (fabs(dx) < 1e-12 && fabs(dy) < 1e-12 && dr > 1e-12 && r0 >= 0.0);

        if (concentric && lut) {
            const double inv_dr = 1.0 / dr;
            for (int py = j->y0; py < j->y1; py++) {
                const double cy = (double)py + 0.5;
                double qx = inv.a * 0.5 + inv.c * cy + inv.e - j->x0;
                double qy = inv.b * 0.5 + inv.d * cy + inv.f - j->y0_c;
                int idx = py * w + ini;
                const int tope = py * w + fin;
                if (ini > 0) {
                    double v[3] = {qx, qy, 0.0};
                    bp_sumar_veces(v, (const double[3]){inv.a, inv.b, 0.0}, ini);
                    qx = v[0], qy = v[1];
                }
                for (; idx < tope; idx++, qx += inv.a, qy += inv.b) {
                    float ca = j->alpha;
                    if (j->clip_mask) {
                        uint8_t cm = j->clip_mask[idx];
                        if (cm == 0) continue;
                        ca *= (float)cm * (1.0f / 255.0f);
                    }
                    if (has_bbox) {
                        double sx = qx + j->x0, sy = qy + j->y0_c;
                        if (sx < bbox[0] || sx > bbox[2] || sy < bbox[1] || sy > bbox[3]) continue;
                    }
                    double dist = sqrt(qx * qx + qy * qy);
                    double sv = (dist - r0) * inv_dr;
                    if (sv < 0.0) {
                        if (!j->ext0) continue;
                        sv = 0.0;
                    } else if (sv > 1.0) {
                        if (!j->ext1) continue;
                        sv = 1.0;
                    }
                    float cr, cg, cb;
                    bp_sh23_lut_sample(lut, sv, &cr, &cg, &cb);
                    if (opaque_normal || (directo && ca >= 0.9999f)) {
                        float *dp = &surf->rgba[(size_t)idx * 4u];
                        dp[0] = cr; dp[1] = cg; dp[2] = cb; dp[3] = 1.0f;
                    } else {
                        bp_composite_pixel(surf, idx, cr, cg, cb, ca, j->bm);
                    }
                }
            }
            return NULL;
        }

        const double A = j->A_rad;
        const double r0_sq = r0 * r0;
        const double r0_dr = r0 * dr;
        const double a_scale = dx * dx + dy * dy + dr * dr + 1e-12;
        const bool is_linear = (fabs(A) < 1e-12 * a_scale);

        for (int py = j->y0; py < j->y1; py++) {
            const double cy = (double)py + 0.5;
            double sx = inv.a * 0.5 + inv.c * cy + inv.e;
            double sy = inv.b * 0.5 + inv.d * cy + inv.f;
            int idx = py * w + ini;
            const int tope = py * w + fin;

            if (ini > 0) {
                double v[3] = {sx, sy, 0.0};
                bp_sumar_veces(v, (const double[3]){inv.a, inv.b, 0.0}, ini);
                sx = v[0], sy = v[1];
            }
            for (; idx < tope; idx++, sx += inv.a, sy += inv.b) {
                float ca = j->alpha;
                if (j->clip_mask) {
                    uint8_t cm = j->clip_mask[idx];
                    if (cm == 0) continue;
                    ca *= (float)cm * (1.0f / 255.0f);
                }
                if (has_bbox) {
                    if (sx < bbox[0] || sx > bbox[2] || sy < bbox[1] || sy > bbox[3]) continue;
                }

                double qx = sx - j->x0;
                double qy = sy - j->y0_c;
                double b = qx * dx + qy * dy + r0_dr;
                double C = qx * qx + qy * qy - r0_sq;

                double sv = 0.0;
                bool valid = false;

                if (is_linear) {
                    if (fabs(b) > 1e-15) {
                        double s = C / (2.0 * b);
                        if (r0 + s * dr >= -1e-9) {
                            if (s >= 0.0 && s <= 1.0) { sv = s; valid = true; }
                            else if (s < 0.0 && j->ext0) { sv = 0.0; valid = true; }
                            else if (s > 1.0 && j->ext1) { sv = 1.0; valid = true; }
                        }
                    }
                } else {
                    double disc4 = b * b - A * C;
                    if (disc4 < 0.0) {
                        double tol = 1e-12 * (b * b + fabs(A * C) + 1.0);
                        if (disc4 < -tol) continue;
                        disc4 = 0.0;
                    }
                    double sq = sqrt(disc4);
                    double s1, s2;
                    if (b >= 0.0) {
                        double q = b + sq;
                        s1 = (q != 0.0) ? (q / A) : 0.0;
                        s2 = (q != 0.0) ? (C / q) : 0.0;
                    } else {
                        double q = b - sq;
                        s1 = (q != 0.0) ? (q / A) : 0.0;
                        s2 = (q != 0.0) ? (C / q) : 0.0;
                    }
                    double s_hi = s1 >= s2 ? s1 : s2;
                    double s_lo = s1 >= s2 ? s2 : s1;

                    if (r0 + s_hi * dr >= -1e-9) {
                        if (s_hi >= 0.0 && s_hi <= 1.0) { sv = s_hi; valid = true; }
                        else if (s_hi < 0.0 && j->ext0) { sv = 0.0; valid = true; }
                        else if (s_hi > 1.0 && j->ext1) { sv = 1.0; valid = true; }
                    }
                    if (!valid && r0 + s_lo * dr >= -1e-9) {
                        if (s_lo >= 0.0 && s_lo <= 1.0) { sv = s_lo; valid = true; }
                        else if (s_lo < 0.0 && j->ext0) { sv = 0.0; valid = true; }
                        else if (s_lo > 1.0 && j->ext1) { sv = 1.0; valid = true; }
                    }
                }

                if (!valid) continue;

                float cr, cg, cb;
                if (lut) {
                    bp_sh23_lut_sample(lut, sv, &cr, &cg, &cb);
                } else {
                    double t = dom0 + sv * dom_span;
                    double comps[BP_CS_MAX_COMPS] = {0};
                    bp_sh_func_eval(j->fn, t, comps, n_comps);
                    bp_cs_to_rgb(j->cs, comps, &cr, &cg, &cb);
                }
                if (opaque_normal || (directo && ca >= 0.9999f)) {
                    float *dp = &surf->rgba[(size_t)idx * 4u];
                    dp[0] = cr; dp[1] = cg; dp[2] = cb; dp[3] = 1.0f;
                } else {
                    bp_composite_pixel(surf, idx, cr, cg, cb, ca, j->bm);
                }
            }
        }
    }
    return NULL;
}
BP_X86_VERSION(void *, bp_sh23_worker, (void *arg), (arg))

#if defined(KRIPTA_P6)
/* P6: el trabajo de K0 con las filas del trozo k (cada fila parte de py; nada se acumula
 * entre filas). */
typedef struct bp_p_sh23 {
    bp_sh23_job base;
    int h, m;
} bp_p_sh23;

static void bp_p_sh23_trozo(void *ctx, int k) {
    const bp_p_sh23 *c = (const bp_p_sh23 *)ctx;
    bp_sh23_job j = c->base;
    bp_p_banda(c->base.y0, c->h, c->m, k, &j.y0, &j.y1);
    BP_X86_FN(bp_sh23_worker)(&j);
}
#endif

/* Un sombreado que solo se ve por el recorte puede ocupar unas pocas filas.
 * Con el primer byte a cero, comparar con la fila desplazada una posición
 * comprueba que todos son cero. El paso de una fila no depende de la anterior. */
static bool bp_fila_sin_tinta(const uint8_t *clip, int w, int x0, int x1, int y) {
    const uint8_t *fila = clip + (size_t)y * (size_t)w + (size_t)x0;
    return !fila[0] && memcmp(fila, fila + 1, (size_t)(x1 - x0) - 1) == 0;
}

static int bp_sh23_pintar(bp_doc *doc, bp_arena *arena, const bp_val *sh_dict,
                          bp_mat ctm, const uint8_t *clip_mask, const int *viva,
                              float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads, bool solo_forma) {
    if (!doc || !arena || !sh_dict || !surf || !surf->rgba || surf->w <= 0 || surf->h <= 0) {
        return -1;
    }

    int y0 = 0, y1 = surf->h, x0 = 0, x1 = surf->w;
    bp_utiles_de(surf, &y0, &y1);
    if (y0 >= y1) return 0;
    if (clip_mask) {
        if (viva) {
            if (viva[0] > x0) x0 = viva[0];
            if (viva[1] > y0) y0 = viva[1];
            if (viva[2] < x1) x1 = viva[2];
            if (viva[3] < y1) y1 = viva[3];
            if (x0 >= x1 || y0 >= y1) return 0;
        }
        while (y0 < y1 && bp_fila_sin_tinta(clip_mask, surf->w, x0, x1, y0)) y0++;
        while (y0 < y1 && bp_fila_sin_tinta(clip_mask, surf->w, x0, x1, y1 - 1)) y1--;
        if (y0 == y1) return 0;
    }
    bp_val *resolved = bp_resolve(doc, arena, (bp_val *)sh_dict);
    if (!resolved) return -1;
    if (resolved->type == BP_VAL_STREAM) resolved = resolved->u.stream.dict;
    if (!resolved || resolved->type != BP_VAL_DICT) return -1;

    int sh_type = (int)bp_val_int(bp_dict_get_resolved(doc, arena, resolved, "ShadingType"), 0);
    if (sh_type != 2 && sh_type != 3) return -1;

    bp_mat inv_ctm;
    if (!bp_mat_invert(ctm, &inv_ctm)) return 0;

    double coords[6] = {0};
    int coords_len = 0;
    bp_val *coords_val = bp_dict_get_resolved(doc, arena, resolved, "Coords");
    if (!bp_read_num_array(doc, arena, coords_val, coords, 6, &coords_len)) return -1;
    if ((sh_type == 2 && coords_len < 4) || (sh_type == 3 && coords_len < 6)) return -1;

    double domain[2] = {0.0, 1.0};
    int dom_len = 0;
    bp_val *dom_val = bp_dict_get_resolved(doc, arena, resolved, "Domain");
    if (dom_val && bp_read_num_array(doc, arena, dom_val, domain, 2, &dom_len) && dom_len < 2) {
        domain[0] = 0.0; domain[1] = 1.0;
    }

    bool ext[2] = {false, false};
    bp_val *ext_val = bp_dict_get_resolved(doc, arena, resolved, "Extend");
    if (ext_val) bp_read_bool_pair(doc, arena, ext_val, ext);

    double bbox[4] = {0};
    bool has_bbox = false;
    bp_val *bbox_val = bp_dict_get_resolved(doc, arena, resolved, "BBox");
    if (bbox_val && bp_read_rect(doc, arena, bbox_val, bbox)) {
        if (bbox[0] > bbox[2]) { double tmp = bbox[0]; bbox[0] = bbox[2]; bbox[2] = tmp; }
        if (bbox[1] > bbox[3]) { double tmp = bbox[1]; bbox[1] = bbox[3]; bbox[3] = tmp; }
        has_bbox = true;
    }

    bp_cs_info cs;
    bp_val *cs_val = bp_dict_get_resolved(doc, arena, resolved, "ColorSpace");
    bp_cs_init(doc, arena, cs_val, &cs);

    bp_sh_func_set fn;
    bp_val *fn_val = bp_dict_get_resolved(doc, arena, resolved, "Function");
    if (!bp_sh_func_init(doc, arena, fn_val, &fn)) {
        bp_cs_destroy(&cs);
        return -1;
    }

    /* Con los dos /Extend y sin /BBox, un axial y un radial de círculos concéntricos pintan en todas partes: de su forma no hace falta el color. */
    const double ex = coords[2] - coords[0], ey = coords[3] - coords[1];
    solo_forma = solo_forma && ext[0] && ext[1] && !has_bbox &&
                 (sh_type == 2 ? ex * ex + ey * ey >= 1e-30
                               : fabs(coords[3] - coords[0]) < 1e-12 && fabs(coords[4] - coords[1]) < 1e-12 && coords[5] - coords[2] > 1e-12 && coords[2] >= 0.0);
    float rgb_lut[BP_SH23_LUT_N][3];
    /* Miles de degradados recortados a dos o tres píxeles no pagan cada uno la tabla entera. */
    bool usa[BP_SH23_LUT_N + 1];
    const bool parte = sh_type == 2 && !solo_forma && (size_t)surf->w * (size_t)(y1 - y0) < 65536u &&
                       kripta_axial_entradas(coords, ctm, clip_mask, surf->w, y0, y1, BP_SH23_LUT_N, usa);
    for (int i = 0; !solo_forma && i < BP_SH23_LUT_N; i++) {
        if (parte && !usa[i]) continue;
        double sv = (double)i / (double)(BP_SH23_LUT_N - 1);
        double t = domain[0] + sv * (domain[1] - domain[0]);
        double comps[BP_CS_MAX_COMPS] = {0};
        bp_sh_func_eval(&fn, t, comps, cs.n_comps);
        bp_cs_to_rgb(&cs, comps, &rgb_lut[i][0], &rgb_lut[i][1], &rgb_lut[i][2]);
    }

    bp_sh23_job base_job;
    memset(&base_job, 0, sizeof(base_job));
    base_job.sh_type = sh_type;
    base_job.inv_ctm = inv_ctm;
    base_job.has_bbox = has_bbox;
    if (has_bbox) memcpy(base_job.bbox, bbox, sizeof(bbox));
    base_job.dom0 = domain[0];
    base_job.dom_span = domain[1] - domain[0];
    base_job.ext0 = ext[0];
    base_job.ext1 = ext[1];
    base_job.fn = &fn;
    base_job.cs = &cs;
    base_job.rgb_lut = rgb_lut;
    base_job.clip_mask = clip_mask;
    base_job.alpha = alpha;
    base_job.bm = bm;
    base_job.surf = surf;

    if (sh_type == 2) {
        base_job.x0 = coords[0];
        base_job.y0_c = coords[1];
        base_job.x1 = coords[2];
        base_job.y1_c = coords[3];
        base_job.dx = base_job.x1 - base_job.x0;
        base_job.dy = base_job.y1_c - base_job.y0_c;
        base_job.denom_axial = base_job.dx * base_job.dx + base_job.dy * base_job.dy;
        if (base_job.denom_axial < 1e-30) {
            bp_sh_func_destroy(&fn);
            bp_cs_destroy(&cs);
            return 0;
        }
    } else {
        base_job.x0 = coords[0];
        base_job.y0_c = coords[1];
        base_job.r0 = coords[2];
        base_job.x1 = coords[3];
        base_job.y1_c = coords[4];
        base_job.r1 = coords[5];
        base_job.dx = base_job.x1 - base_job.x0;
        base_job.dy = base_job.y1_c - base_job.y0_c;
        base_job.dr = base_job.r1 - base_job.r0;
        base_job.A_rad = base_job.dx * base_job.dx + base_job.dy * base_job.dy - base_job.dr * base_job.dr;
    }

    if (solo_forma) base_job.sh_type = 0;

    int nt = num_threads > 0 ? num_threads : 1;
    int alto = y1 - y0;
    if ((size_t)surf->w * (size_t)alto < 65536u) nt = 1;
    if (nt > alto) nt = alto;
    if (nt > 64) nt = 64;

    base_job.y0 = y0;
    base_job.y1 = y1;
    base_job.px0 = x0;
    base_job.px1 = x1;
    if (nt <= 1) {
        BP_X86_FN(bp_sh23_worker)(&base_job);
    } else {
#if defined(KRIPTA_P6)
        bp_p_sh23 c = {base_job, alto, bp_p_trozos_finos(alto, nt)};
        bp_p_repartir(bp_p_sh23_trozo, &c, c.m, nt);
#else
        bp_sh23_job jobs[64];
        pthread_t threads[64];
        bool thread_ok[64];
        memset(thread_ok, 0, sizeof(thread_ok));
        for (int t = 0; t < nt; t++) {
            jobs[t] = base_job;
            jobs[t].y0 = y0 + (alto * t) / nt;
            jobs[t].y1 = y0 + (alto * (t + 1)) / nt;
        }
        for (int t = 1; t < nt; t++) {
            if (bp_hilo_crear(&threads[t], NULL, BP_X86_FN(bp_sh23_worker), &jobs[t]) == 0) {
                thread_ok[t] = true;
            } else {
                BP_X86_FN(bp_sh23_worker)(&jobs[t]);
            }
        }
        BP_X86_FN(bp_sh23_worker)(&jobs[0]);
        for (int t = 1; t < nt; t++) {
            if (thread_ok[t]) pthread_join(threads[t], NULL);
        }
#endif
    }

    bp_sh_func_destroy(&fn);
    bp_cs_destroy(&cs);
    return 0;
}

int bp_render_shading_type2_3(bp_doc *doc, bp_arena *arena, const bp_val *sh_dict, bp_mat ctm, const uint8_t *clip_mask, const int *viva,
                              float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads) {
    return bp_sh23_pintar(doc, arena, sh_dict, ctm, clip_mask, viva, alpha, bm, surf, num_threads, false);
}
int bp_shading23_forma(bp_doc *doc, bp_arena *arena, const bp_val *sh_dict, bp_mat ctm, const uint8_t *clip_mask, const int *viva,
                       float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads) {
    return bp_sh23_pintar(doc, arena, sh_dict, ctm, clip_mask, viva, alpha, bm, surf, num_threads, true);
}

#if defined(KRIPTA_FIJO_FRANJAS)
/* FRANJAS (Kripta Studios, 2026-12-19): bp_render_shading_type2_3 partida en preparar (lo mismo que K0 antes de repartir
 * filas: inversa, Coords, Domain, Extend, BBox, espacio de color, función y su LUT) y filas [y0, y1) con
 * bp_sh23_worker, el trabajador de K0 (cada fila parte de py). La preparación no toca la superficie. */
typedef struct bp_fijo_sh23 {
    bp_sh23_job job;
    bool nada;       /* K0 vuelve sin dibujar */
    bool con_fn;
    bp_sh_func_set fn;
    bp_cs_info cs;
    float lut[BP_SH23_LUT_N][3];
} bp_fijo_sh23;

void *bp_fijo_sh23_preparar(bp_doc *doc, bp_arena *arena, const bp_val *sh_dict, bp_mat ctm,
                            float alpha, bp_blend_mode bm) {
    bp_fijo_sh23 *p = (bp_fijo_sh23 *)calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->nada = true;
    if (!doc || !arena || !sh_dict) return p;
    bp_val *resolved = bp_resolve(doc, arena, (bp_val *)sh_dict);
    if (!resolved) return p;
    if (resolved->type == BP_VAL_STREAM) resolved = resolved->u.stream.dict;
    if (!resolved || resolved->type != BP_VAL_DICT) return p;
    int sh_type = (int)bp_val_int(bp_dict_get_resolved(doc, arena, resolved, "ShadingType"), 0);
    if (sh_type != 2 && sh_type != 3) return p;
    bp_mat inv_ctm;
    if (!bp_mat_invert(ctm, &inv_ctm)) return p;
    double coords[6] = {0};
    int coords_len = 0;
    bp_val *coords_val = bp_dict_get_resolved(doc, arena, resolved, "Coords");
    if (!bp_read_num_array(doc, arena, coords_val, coords, 6, &coords_len)) return p;
    if ((sh_type == 2 && coords_len < 4) || (sh_type == 3 && coords_len < 6)) return p;
    double domain[2] = {0.0, 1.0};
    int dom_len = 0;
    bp_val *dom_val = bp_dict_get_resolved(doc, arena, resolved, "Domain");
    if (dom_val && bp_read_num_array(doc, arena, dom_val, domain, 2, &dom_len) && dom_len < 2) {
        domain[0] = 0.0; domain[1] = 1.0;
    }
    bool ext[2] = {false, false};
    bp_val *ext_val = bp_dict_get_resolved(doc, arena, resolved, "Extend");
    if (ext_val) bp_read_bool_pair(doc, arena, ext_val, ext);
    double bbox[4] = {0};
    bool has_bbox = false;
    bp_val *bbox_val = bp_dict_get_resolved(doc, arena, resolved, "BBox");
    if (bbox_val && bp_read_rect(doc, arena, bbox_val, bbox)) {
        if (bbox[0] > bbox[2]) { double tmp = bbox[0]; bbox[0] = bbox[2]; bbox[2] = tmp; }
        if (bbox[1] > bbox[3]) { double tmp = bbox[1]; bbox[1] = bbox[3]; bbox[3] = tmp; }
        has_bbox = true;
    }
    bp_val *cs_val = bp_dict_get_resolved(doc, arena, resolved, "ColorSpace");
    bp_cs_init(doc, arena, cs_val, &p->cs);
    bp_val *fn_val = bp_dict_get_resolved(doc, arena, resolved, "Function");
    if (!bp_sh_func_init(doc, arena, fn_val, &p->fn)) {
        bp_cs_destroy(&p->cs);
        memset(&p->cs, 0, sizeof(p->cs));
        return p;
    }
    p->con_fn = true;
    for (int i = 0; i < BP_SH23_LUT_N; i++) {
        double sv = (double)i / (double)(BP_SH23_LUT_N - 1);
        double t = domain[0] + sv * (domain[1] - domain[0]);
        double comps[BP_CS_MAX_COMPS] = {0};
        bp_sh_func_eval(&p->fn, t, comps, p->cs.n_comps);
        bp_cs_to_rgb(&p->cs, comps, &p->lut[i][0], &p->lut[i][1], &p->lut[i][2]);
    }
    bp_sh23_job *j = &p->job;
    j->sh_type = sh_type;
    j->inv_ctm = inv_ctm;
    j->has_bbox = has_bbox;
    if (has_bbox) memcpy(j->bbox, bbox, sizeof(bbox));
    j->dom0 = domain[0];
    j->dom_span = domain[1] - domain[0];
    j->ext0 = ext[0];
    j->ext1 = ext[1];
    j->fn = &p->fn;
    j->cs = &p->cs;
    j->rgb_lut = (const float (*)[3])p->lut;
    j->clip_mask = NULL;
    j->alpha = alpha;
    j->bm = bm;
    if (sh_type == 2) {
        j->x0 = coords[0];
        j->y0_c = coords[1];
        j->x1 = coords[2];
        j->y1_c = coords[3];
        j->dx = j->x1 - j->x0;
        j->dy = j->y1_c - j->y0_c;
        j->denom_axial = j->dx * j->dx + j->dy * j->dy;
        if (j->denom_axial < 1e-30) return p;
    } else {
        j->x0 = coords[0];
        j->y0_c = coords[1];
        j->r0 = coords[2];
        j->x1 = coords[3];
        j->y1_c = coords[4];
        j->r1 = coords[5];
        j->dx = j->x1 - j->x0;
        j->dy = j->y1_c - j->y0_c;
        j->dr = j->r1 - j->r0;
        j->A_rad = j->dx * j->dx + j->dy * j->dy - j->dr * j->dr;
    }
    p->nada = false;
    return p;
}

/* surf empieza en la columna x0 de la superficie para la que se preparó pv. */
void bp_fijo_sh23_filas(const void *pv, bp_surface *surf, int x0, int y0, int y1) {
    const bp_fijo_sh23 *p = (const bp_fijo_sh23 *)pv;
    if (!p || p->nada || !surf || !surf->rgba || surf->w <= 0 || surf->h <= 0) return;
    if (y0 < 0) y0 = 0;
    if (y1 > surf->h) y1 = surf->h;
    if (y0 >= y1) return;
    bp_sh23_job j = p->job;
    j.inv_ctm.e += j.inv_ctm.a * (double)x0;
    j.inv_ctm.f += j.inv_ctm.b * (double)x0;
    j.surf = surf;
    j.y0 = y0;
    j.y1 = y1;
    BP_X86_FN(bp_sh23_worker)(&j);
}

void bp_fijo_sh23_liberar(void *pv) {
    bp_fijo_sh23 *p = (bp_fijo_sh23 *)pv;
    if (!p) return;
    if (p->con_fn) {
        bp_sh_func_destroy(&p->fn);
        bp_cs_destroy(&p->cs);
    }
    free(p);
}
#endif

/* ==================== 2. Shading Type 5 (Lattice-Form Gouraud Mesh) ==================== */

#ifdef KRIPTA_G2_FIJO
typedef struct bp_mesh_vert {
    float dx, dy;
    float r, g, b;
    int32_t fx, fy;     /* G2_FIJO: posición en 1/256 px */
    uint8_t c8[4];      /* G2_FIJO: c8[3] = 1 si va por el camino de K0; los demás no se usan */
} bp_mesh_vert;
#include "patrones/kripta_malla5_punto_fijo.inc"
#else
typedef struct bp_mesh_vert {
    float dx, dy;
    float r, g, b;
} bp_mesh_vert;
#endif /* KRIPTA_G2_FIJO */

#define BP_SH5_BLK_W 64

typedef struct bp_sh5_ctx {
    const uint8_t *stm_data;
    size_t stm_len;
    int bpc;
    int bpcomp;
    int vpr;
    int nrows;
    int n_stream_comps;
    size_t bytes_per_vert;
    bp_mat ctm;
    double xmin, xmax, ymin, ymax;
    double x_scale, y_scale;
    double m_ax, m_cx, m_ex;
    double m_by, m_dy, m_fy;
    double cmin[8], c_scale[8];
    bool fast_rgb8;
    float lut0[256], lut1[256], lut2[256];
    float *row_ymin;
    float *row_ymax;
    bp_mesh_vert *chunk_verts;
    float *chunk_dx;
    float *chunk_dy;
    float *blk_ymin;
    float *blk_ymax;
    float *blk_xmin;
    float *blk_xmax;
    int n_blks;
    bool direct_surf;
    uint8_t *out_rgba8;
    float *band_rgba[64];
    bool has_func;
    const bp_sh_func_set *fn;
    const bp_cs_info *cs;
    const uint8_t *clip_mask;
    float alpha;
    bp_blend_mode bm;
#ifdef KRIPTA_G2_FUSION
    void *g2_fus;           /* G2_FUSION: bp_g2_fus activo (fases 3 a 5 del pool) */
#endif /* KRIPTA_G2_FUSION */
#ifdef KRIPTA_G4_OCLU
    bool g4_veto;           /* G4_OCLU: la shading tiene /BBox o /Background: sin oclusión inversa */
#endif /* KRIPTA_G4_OCLU */
    bp_surface *surf;
} bp_sh5_ctx;

typedef struct bp_sh5_bounds_job {
    const bp_sh5_ctx *ctx;
    int r0, r1;
} bp_sh5_bounds_job;

typedef struct bp_sh5_job {
    const bp_sh5_ctx *ctx;
    int tid;
    int band_y0;
    int band_y1;
} bp_sh5_job;

static inline uint32_t bp_read_uint_be(const uint8_t *p, int nbytes) {
    uint32_t v = 0;
    for (int i = 0; i < nbytes; i++) {
        v = (v << 8) | (uint32_t)p[i];
    }
    return v;
}

static inline uint32_t bp_read_bits(const uint8_t *base, size_t *bit_pos, int nbits) {
    uint32_t v = 0;
    size_t pos = *bit_pos;
    for (int i = 0; i < nbits; i++) {
        uint8_t byte = base[pos >> 3];
        uint32_t bit = (byte >> (7 - (int)(pos & 7))) & 1u;
        v = (v << 1) | bit;
        pos++;
    }
    *bit_pos = pos;
    return v;
}

static void *bp_sh5_bounds_worker(void *arg) {
    const bp_sh5_bounds_job *job = (const bp_sh5_bounds_job *)arg;
    const bp_sh5_ctx *ctx = job->ctx;
    const int vpr = ctx->vpr;
    const int bpc = ctx->bpc;
    const int bpcomp = ctx->bpcomp;
    const size_t bpv = ctx->bytes_per_vert;
    const size_t row_bytes = (size_t)vpr * bpv;
    const double m_by = ctx->m_by, m_dy = ctx->m_dy, m_fy = ctx->m_fy;

    if (bpc == 16 && (bpcomp == 8 || bpcomp == 16)) {
        if (m_by == 0.0) {
            for (int r = job->r0; r < job->r1; r++) {
                const uint8_t *vp = ctx->stm_data + (size_t)r * row_bytes;
                float ymin = FLT_MAX, ymax = -FLT_MAX;
                for (int c = 0; c < vpr; c++, vp += bpv) {
                    uint32_t ry = ((uint32_t)vp[2] << 8) | (uint32_t)vp[3];
                    float dy = (float)(m_dy * (double)ry + m_fy);
                    if (dy < ymin) ymin = dy;
                    if (dy > ymax) ymax = dy;
                }
                ctx->row_ymin[r] = ymin;
                ctx->row_ymax[r] = ymax;
            }
        } else {
            for (int r = job->r0; r < job->r1; r++) {
                const uint8_t *vp = ctx->stm_data + (size_t)r * row_bytes;
                float ymin = FLT_MAX, ymax = -FLT_MAX;
                for (int c = 0; c < vpr; c++, vp += bpv) {
                    uint32_t rx = ((uint32_t)vp[0] << 8) | (uint32_t)vp[1];
                    uint32_t ry = ((uint32_t)vp[2] << 8) | (uint32_t)vp[3];
                    float dy = (float)(m_by * (double)rx + m_dy * (double)ry + m_fy);
                    if (dy < ymin) ymin = dy;
                    if (dy > ymax) ymax = dy;
                }
                ctx->row_ymin[r] = ymin;
                ctx->row_ymax[r] = ymax;
            }
        }
        return NULL;
    }

    const bool byte_aligned = (bpc == 8 || bpc == 16 || bpc == 24 || bpc == 32) &&
                              (bpcomp == 8 || bpcomp == 16);
    const int cb = bpc >> 3;
    for (int r = job->r0; r < job->r1; r++) {
        const uint8_t *p = ctx->stm_data + (size_t)r * row_bytes;
        float ymin = FLT_MAX, ymax = -FLT_MAX;
        for (int c = 0; c < vpr; c++) {
            const uint8_t *vp = p + (size_t)c * bpv;
            uint32_t rx, ry;
            if (byte_aligned) {
                rx = bp_read_uint_be(vp, cb);
                ry = bp_read_uint_be(vp + cb, cb);
            } else {
                size_t bit_pos = 0;
                rx = bp_read_bits(vp, &bit_pos, bpc);
                ry = bp_read_bits(vp, &bit_pos, bpc);
            }
            float dy = (float)(m_by * (double)rx + m_dy * (double)ry + m_fy);
            if (dy < ymin) ymin = dy;
            if (dy > ymax) ymax = dy;
        }
        ctx->row_ymin[r] = ymin;
        ctx->row_ymax[r] = ymax;
    }
    return NULL;
}

static void bp_unpack_mesh_row(const bp_sh5_ctx *ctx, int row_idx, bp_mesh_vert *out) {
    const size_t row_off = (size_t)row_idx * (size_t)ctx->vpr * ctx->bytes_per_vert;
    const uint8_t *p = ctx->stm_data + row_off;
    const int vpr = ctx->vpr;
    const double m_ax = ctx->m_ax, m_cx = ctx->m_cx, m_ex = ctx->m_ex;
    const double m_by = ctx->m_by, m_dy = ctx->m_dy, m_fy = ctx->m_fy;

    if (ctx->fast_rgb8) {
        const float *lut0 = ctx->lut0;
        const float *lut1 = ctx->lut1;
        const float *lut2 = ctx->lut2;
        const uint8_t *vp = p;
        for (int c = 0; c < vpr; c++, vp += 7) {
            uint32_t rx = ((uint32_t)vp[0] << 8) | (uint32_t)vp[1];
            uint32_t ry = ((uint32_t)vp[2] << 8) | (uint32_t)vp[3];
            out[c].dx = (float)BP_AFIN(m_ax, (double)rx, m_cx, (double)ry, m_ex);
            out[c].dy = (float)BP_AFIN(m_by, (double)rx, m_dy, (double)ry, m_fy);
            out[c].r = lut0[vp[4]];
            out[c].g = lut1[vp[5]];
            out[c].b = lut2[vp[6]];
#ifdef KRIPTA_G2_FIJO
            bp_g2_fijar(&out[c]);
#endif /* KRIPTA_G2_FIJO */
        }
        return;
    }

    const int bpc = ctx->bpc;
    const int bpcomp = ctx->bpcomp;
    const int n_sc = ctx->n_stream_comps;
    const bool byte_aligned = (bpc == 8 || bpc == 16 || bpc == 24 || bpc == 32) &&
                              (bpcomp == 8 || bpcomp == 16);
    const int cb = bpc >> 3;
    const int compb = bpcomp >> 3;

    for (int c = 0; c < vpr; c++) {
        uint32_t rx, ry;
        double comps[8] = {0};

        if (byte_aligned) {
            const uint8_t *vp = p + (size_t)c * ctx->bytes_per_vert;
            rx = bp_read_uint_be(vp, cb);
            vp += cb;
            ry = bp_read_uint_be(vp, cb);
            vp += cb;
            for (int k = 0; k < n_sc; k++) {
                uint32_t rc = bp_read_uint_be(vp, compb);
                vp += compb;
                comps[k] = ctx->cmin[k] + (double)rc * ctx->c_scale[k];
            }
        } else {
            const uint8_t *vp = p + (size_t)c * ctx->bytes_per_vert;
            size_t bit_pos = 0;
            rx = bp_read_bits(vp, &bit_pos, bpc);
            ry = bp_read_bits(vp, &bit_pos, bpc);
            for (int k = 0; k < n_sc; k++) {
                uint32_t rc = bp_read_bits(vp, &bit_pos, bpcomp);
                comps[k] = ctx->cmin[k] + (double)rc * ctx->c_scale[k];
            }
        }

        float dx = (float)BP_AFIN(m_ax, (double)rx, m_cx, (double)ry, m_ex);
        float dy = (float)BP_AFIN(m_by, (double)rx, m_dy, (double)ry, m_fy);

        float cr, cg, cb_col;
        if (ctx->has_func) {
            double cs_vals[BP_CS_MAX_COMPS] = {0};
            bp_sh_func_eval(ctx->fn, comps[0], cs_vals, ctx->cs->n_comps);
            bp_cs_to_rgb(ctx->cs, cs_vals, &cr, &cg, &cb_col);
        } else {
            bp_cs_to_rgb(ctx->cs, comps, &cr, &cg, &cb_col);
        }

        out[c].dx = dx;
        out[c].dy = dy;
        out[c].r = cr;
        out[c].g = cg;
        out[c].b = cb_col;
#ifdef KRIPTA_G2_FIJO
        bp_g2_fijar(&out[c]);
#endif /* KRIPTA_G2_FIJO */
    }
}
BP_X86_VERSION(void, bp_unpack_mesh_row, (const bp_sh5_ctx *ctx, int row_idx, bp_mesh_vert *out), (ctx, row_idx, out))

static inline int bp_fast_floorf(float x) {
    int i = (int)x;
    return i - (x < (float)i);
}

static inline void bp_sh5_write_px(float *out_f, uint8_t *out_u8, size_t px_idx,
                                   float r, float g, float b) {
    if (out_f) {
        float *p = out_f + px_idx * 4u;
        p[0] = r; p[1] = g; p[2] = b; p[3] = 1.0f;
    } else {
        uint8_t *p = out_u8 + px_idx * 4u;
        p[0] = (uint8_t)BP_MASF(r, 255.0f, 0.5f);
        p[1] = (uint8_t)BP_MASF(g, 255.0f, 0.5f);
        p[2] = (uint8_t)BP_MASF(b, 255.0f, 0.5f);
        p[3] = 255u;
    }
}

/* ¿Queda toda la banda al otro lado de una arista del triángulo, que ya va orientado como en bp_rasterize_tri_band? Pasa con los vértices muy
 * lejos: la caja tapa la página y el triángulo no la toca. El margen, 2 px y lo que se equivocan allí las cuentas en float, que crece con la
 * coordenada: lo que descarta no lo habría pintado. */
static bool bp_tri_banda_fuera(const bp_mesh_vert *a, const bp_mesh_vert *b, const bp_mesh_vert *c, int w, int band_y0, int band_y1) {
    const bp_mesh_vert *const v[4] = {a, b, c, a};
    double m = 0.0;
    for (int i = 0; i < 3; i++) m = fmax(m, fmax(fabs((double)v[i]->dx), fabs((double)v[i]->dy)));
    m = 2.0 + m * (1.0 / 524288.0);
    const double x[2] = {-m, (double)w + m}, y[2] = {(double)band_y0 - m, (double)band_y1 + m};
    for (int i = 0; i < 3; i++) {
        const double px = v[i]->dx, py = v[i]->dy, dx = (double)v[i + 1]->dx - px, dy = (double)v[i + 1]->dy - py;
        int fuera = 0;
        for (int k = 0; k < 4; k++) fuera += dx * (y[k >> 1] - py) - dy * (x[k & 1] - px) < 0.0;
        if (fuera == 4) return true;
    }
    return false;
}

static inline void bp_rasterize_tri_band(const bp_mesh_vert *pa,
                                         const bp_mesh_vert *pb,
                                         const bp_mesh_vert *pc,
                                         int w, int band_y0, int band_y1,
                                         int out_y_base, float *out_rgba, uint8_t *out_rgba8) {
    float area2 = BP_RESTAF((pb->dx - pa->dx) * (pc->dy - pa->dy), pb->dy - pa->dy, pc->dx - pa->dx);
    if (fabsf(area2) < 1e-8f) return;
    if (area2 < 0.0f) {
        const bp_mesh_vert *tmp = pb;
        pb = pc;
        pc = tmp;
        area2 = -area2;
    }

    const bp_mesh_vert a = *pa, b = *pb, c = *pc;
    float fxmin = fminf(a.dx, fminf(b.dx, c.dx));
    float fxmax = fmaxf(a.dx, fmaxf(b.dx, c.dx));
    float fymin = fminf(a.dy, fminf(b.dy, c.dy));
    float fymax = fmaxf(a.dy, fmaxf(b.dy, c.dy));

    if (fxmax < 0.499f || fxmin > (float)w - 0.499f) return;
    if (fymax < (float)band_y0 + 0.499f || fymin > (float)band_y1 - 0.499f) return;

    float cxmin = fxmin > -1.0f ? fxmin : -1.0f;
    float cxmax = fxmax < (float)w + 1.0f ? fxmax : (float)w + 1.0f;
    float cymin = fymin > (float)band_y0 - 1.0f ? fymin : (float)band_y0 - 1.0f;
    float cymax = fymax < (float)band_y1 + 1.0f ? fymax : (float)band_y1 + 1.0f;

    int ix0 = bp_fast_floorf(cxmin - 0.5005f) + 1;
    int ix1 = bp_fast_floorf(cxmax - 0.4995f);
    int iy0 = bp_fast_floorf(cymin - 0.5005f) + 1;
    int iy1 = bp_fast_floorf(cymax - 0.4995f);

    if (ix0 < 0) ix0 = 0;
    if (ix1 >= w) ix1 = w - 1;
    if (iy0 < band_y0) iy0 = band_y0;
    if (iy1 >= band_y1) iy1 = band_y1 - 1;
    if (ix0 > ix1 || iy0 > iy1) return;
    if ((int64_t)(ix1 - ix0 + 1) * (iy1 - iy0 + 1) > 256 && bp_tri_banda_fuera(&a, &b, &c, w, band_y0, band_y1)) return;

    const float a0_dx = -(c.dy - b.dy), a0_dy = (c.dx - b.dx);
    const float a1_dx = -(a.dy - c.dy), a1_dy = (a.dx - c.dx);
    const float a2_dx = -(b.dy - a.dy), a2_dy = (b.dx - a.dx);

    /* Fast path for sub-pixel 1x1 bounding box (vast majority of dense meshes) */
    if (ix0 == ix1 && iy0 == iy1) {
        const float cx = (float)ix0 + 0.5f;
        const float cy = (float)iy0 + 0.5f;
        const float eps0 = -1e-4f * (fabsf(a0_dx) + fabsf(a0_dy));
        float e0 = BP_SP2F(a0_dy, cy - b.dy, a0_dx, cx - b.dx);
        if (e0 < eps0) return;
        const float eps1 = -1e-4f * (fabsf(a1_dx) + fabsf(a1_dy));
        float e1 = BP_SP2F(a1_dy, cy - c.dy, a1_dx, cx - c.dx);
        if (e1 < eps1) return;
        const float eps2 = -1e-4f * (fabsf(a2_dx) + fabsf(a2_dy));
        float e2 = BP_SP2F(a2_dy, cy - a.dy, a2_dx, cx - a.dx);
        if (e2 < eps2) return;

        const float inv_area2 = 1.0f / area2;
        float w0 = e0 * inv_area2;
        float w1 = e1 * inv_area2;
        size_t px_idx = (size_t)(iy0 - out_y_base) * (size_t)w + (size_t)ix0;
        bp_sh5_write_px(out_rgba, out_rgba8, px_idx,
                        bp_clampf(BP_SUMAF(BP_SUMAF(c.r, w0, a.r - c.r), w1, b.r - c.r), 0.0f, 1.0f),
                        bp_clampf(BP_SUMAF(BP_SUMAF(c.g, w0, a.g - c.g), w1, b.g - c.g), 0.0f, 1.0f),
                        bp_clampf(BP_SUMAF(BP_SUMAF(c.b, w0, a.b - c.b), w1, b.b - c.b), 0.0f, 1.0f));
        return;
    }

    const float eps0 = -1e-4f * (fabsf(a0_dx) + fabsf(a0_dy));
    const float eps1 = -1e-4f * (fabsf(a1_dx) + fabsf(a1_dy));
    const float eps2 = -1e-4f * (fabsf(a2_dx) + fabsf(a2_dy));
    const float inv_area2 = 1.0f / area2;
    const float dr0 = (a.r - c.r) * inv_area2, dr1 = (b.r - c.r) * inv_area2;
    const float dg0 = (a.g - c.g) * inv_area2, dg1 = (b.g - c.g) * inv_area2;
    const float db0 = (a.b - c.b) * inv_area2, db1 = (b.b - c.b) * inv_area2;
    const float start_x = (float)ix0 + 0.5f;

#if defined(__x86_64__)
    const bool en_cuatro = ix1 - ix0 >= 3;
#elif defined(__aarch64__)
    const bool use_neon = (ix1 - ix0 >= 3);
    static const float s_step4[4] = {0.0f, 1.0f, 2.0f, 3.0f};
    static const uint32_t s_bits4[4] = {1u, 2u, 4u, 8u};
    const float32x4_t v_step = vld1q_f32(s_step4);
    const uint32x4_t v_bits = vld1q_u32(s_bits4);
    const float32x4_t va0_dx = vdupq_n_f32(a0_dx);
    const float32x4_t va1_dx = vdupq_n_f32(a1_dx);
    const float32x4_t va2_dx = vdupq_n_f32(a2_dx);
    const float32x4_t va0_step4 = vdupq_n_f32(a0_dx * 4.0f);
    const float32x4_t va1_step4 = vdupq_n_f32(a1_dx * 4.0f);
    const float32x4_t va2_step4 = vdupq_n_f32(a2_dx * 4.0f);
    const float32x4_t veps0 = vdupq_n_f32(eps0);
    const float32x4_t veps1 = vdupq_n_f32(eps1);
    const float32x4_t veps2 = vdupq_n_f32(eps2);
    const float32x4_t vcr = vdupq_n_f32(c.r), vcg = vdupq_n_f32(c.g), vcb = vdupq_n_f32(c.b);
    const float32x4_t vdr0 = vdupq_n_f32(dr0), vdr1 = vdupq_n_f32(dr1);
    const float32x4_t vdg0 = vdupq_n_f32(dg0), vdg1 = vdupq_n_f32(dg1);
    const float32x4_t vdb0 = vdupq_n_f32(db0), vdb1 = vdupq_n_f32(db1);
    const float32x4_t vzero = vdupq_n_f32(0.0f);
    const float32x4_t vone  = vdupq_n_f32(1.0f);
#endif

    for (int py = iy0; py <= iy1; py++) {
        const float cy = (float)py + 0.5f;
        float e0 = BP_SP2F(a0_dy, cy - b.dy, a0_dx, start_x - b.dx);
        float e1 = BP_SP2F(a1_dy, cy - c.dy, a1_dx, start_x - c.dx);
        float e2 = BP_SP2F(a2_dy, cy - a.dy, a2_dx, start_x - a.dx);
        size_t px_idx = (size_t)(py - out_y_base) * (size_t)w + (size_t)ix0;
        int px = ix0;

#if defined(__x86_64__)
        if (en_cuatro) { /* las mismas cuentas que en arm64; el compilador las hace de cuatro en cuatro */
            float v0[4], v1[4], v2[4];
            for (int k = 0; k < 4; k++) {
                v0[k] = BP_MASF((float)k, a0_dx, e0);
                v1[k] = BP_MASF((float)k, a1_dx, e1);
                v2[k] = BP_MASF((float)k, a2_dx, e2);
            }
            for (; px + 3 <= ix1; px += 4, px_idx += 4) {
                unsigned um = 0;
                for (int k = 0; k < 4; k++) um |= (unsigned)((v0[k] >= eps0) & (v1[k] >= eps1) & (v2[k] >= eps2)) << k;
                if (um) {
                    float rb[4], gb[4], bb[4];
                    for (int k = 0; k < 4; k++) {
                        rb[k] = bp_clampf(BP_MASF(v1[k], dr1, BP_MASF(v0[k], dr0, c.r)), 0.0f, 1.0f);
                        gb[k] = bp_clampf(BP_MASF(v1[k], dg1, BP_MASF(v0[k], dg0, c.g)), 0.0f, 1.0f);
                        bb[k] = bp_clampf(BP_MASF(v1[k], db1, BP_MASF(v0[k], db0, c.b)), 0.0f, 1.0f);
                    }
                    for (; um; um &= um - 1u) {
                        const int k = __builtin_ctz(um);
                        bp_sh5_write_px(out_rgba, out_rgba8, px_idx + (size_t)k, rb[k], gb[k], bb[k]);
                    }
                }
                for (int k = 0; k < 4; k++) {
                    v0[k] = BP_FIJOF(v0[k] + a0_dx * 4.0f);
                    v1[k] = BP_FIJOF(v1[k] + a1_dx * 4.0f);
                    v2[k] = BP_FIJOF(v2[k] + a2_dx * 4.0f);
                }
            }
            const float adv = (float)(px - ix0);
            e0 = BP_SUMAF(e0, a0_dx, adv);
            e1 = BP_SUMAF(e1, a1_dx, adv);
            e2 = BP_SUMAF(e2, a2_dx, adv);
        }
#elif defined(__aarch64__)
        if (use_neon) {
            float32x4_t ve0 = vfmaq_f32(vdupq_n_f32(e0), v_step, va0_dx);
            float32x4_t ve1 = vfmaq_f32(vdupq_n_f32(e1), v_step, va1_dx);
            float32x4_t ve2 = vfmaq_f32(vdupq_n_f32(e2), v_step, va2_dx);
            for (; px + 3 <= ix1; px += 4, px_idx += 4) {
                uint32x4_t m0 = vcgeq_f32(ve0, veps0);
                uint32x4_t m1 = vcgeq_f32(ve1, veps1);
                uint32x4_t m2 = vcgeq_f32(ve2, veps2);
                uint32x4_t mall = vandq_u32(vandq_u32(m0, m1), m2);
                if (vmaxvq_u32(mall) != 0u) {
                    float32x4_t vr = vminq_f32(vone, vmaxq_f32(vzero, vfmaq_f32(vfmaq_f32(vcr, ve0, vdr0), ve1, vdr1)));
                    float32x4_t vg = vminq_f32(vone, vmaxq_f32(vzero, vfmaq_f32(vfmaq_f32(vcg, ve0, vdg0), ve1, vdg1)));
                    float32x4_t vb = vminq_f32(vone, vmaxq_f32(vzero, vfmaq_f32(vfmaq_f32(vcb, ve0, vdb0), ve1, vdb1)));
                    if (vminvq_u32(mall) != 0u && out_rgba) {
                        float32x4x4_t rgba4;
                        rgba4.val[0] = vr;
                        rgba4.val[1] = vg;
                        rgba4.val[2] = vb;
                        rgba4.val[3] = vone;
                        vst4q_f32(out_rgba + px_idx * 4u, rgba4);
                    } else {
                        float rb[4], gb[4], bb[4];
                        vst1q_f32(rb, vr);
                        vst1q_f32(gb, vg);
                        vst1q_f32(bb, vb);
                        unsigned um = vaddvq_u32(vandq_u32(mall, v_bits));
                        while (um) {
                            int k = __builtin_ctz(um);
                            um &= um - 1u;
                            bp_sh5_write_px(out_rgba, out_rgba8, px_idx + (size_t)k, rb[k], gb[k], bb[k]);
                        }
                    }
                }
                ve0 = vaddq_f32(ve0, va0_step4);
                ve1 = vaddq_f32(ve1, va1_step4);
                ve2 = vaddq_f32(ve2, va2_step4);
            }
            int adv = px - ix0;
            e0 += a0_dx * (float)adv;
            e1 += a1_dx * (float)adv;
            e2 += a2_dx * (float)adv;
        }
#endif

        for (; px <= ix1; px++, px_idx++) {
            if (e0 >= eps0 && e1 >= eps1 && e2 >= eps2) {
                bp_sh5_write_px(out_rgba, out_rgba8, px_idx,
                                bp_clampf(BP_SUMAF(BP_SUMAF(c.r, e0, dr0), e1, dr1), 0.0f, 1.0f),
                                bp_clampf(BP_SUMAF(BP_SUMAF(c.g, e0, dg0), e1, dg1), 0.0f, 1.0f),
                                bp_clampf(BP_SUMAF(BP_SUMAF(c.b, e0, db0), e1, db1), 0.0f, 1.0f));
            }
            e0 += a0_dx;
            e1 += a1_dx;
            e2 += a2_dx;
        }
    }
}

static inline bool bp_tri_hit_1px(const bp_mesh_vert * restrict a,
                                  const bp_mesh_vert * restrict b,
                                  const bp_mesh_vert * restrict c,
                                  float cx, float cy,
                                  float * restrict out_f, uint8_t * restrict out_u8, size_t px_idx) {
    float area2 = BP_RESTAF((b->dx - a->dx) * (c->dy - a->dy), b->dy - a->dy, c->dx - a->dx);
    if (fabsf(area2) < 1e-8f) return false;
    float sign = (area2 > 0.0f) ? 1.0f : -1.0f;

    float a0_dx = b->dy - c->dy, a0_dy = c->dx - b->dx;
    float e0 = sign * BP_SP2F(a0_dy, cy - b->dy, a0_dx, cx - b->dx);
    if (e0 < -1e-4f * (fabsf(a0_dx) + fabsf(a0_dy))) return false;

    float a1_dx = c->dy - a->dy, a1_dy = a->dx - c->dx;
    float e1 = sign * BP_SP2F(a1_dy, cy - c->dy, a1_dx, cx - c->dx);
    if (e1 < -1e-4f * (fabsf(a1_dx) + fabsf(a1_dy))) return false;

    float a2_dx = a->dy - b->dy, a2_dy = b->dx - a->dx;
    float e2 = sign * BP_SP2F(a2_dy, cy - a->dy, a2_dx, cx - a->dx);
    if (e2 < -1e-4f * (fabsf(a2_dx) + fabsf(a2_dy))) return false;

    float inv_abs_area2 = 1.0f / fabsf(area2);
    float w0 = e0 * inv_abs_area2;
    float w1 = e1 * inv_abs_area2;
    float w2 = 1.0f - w0 - w1;
    bp_sh5_write_px(out_f, out_u8, px_idx,
                    bp_clampf(BP_SP3F(w0, a->r, w1, b->r, w2, c->r), 0.0f, 1.0f),
                    bp_clampf(BP_SP3F(w0, a->g, w1, b->g, w2, c->g), 0.0f, 1.0f),
                    bp_clampf(BP_SP3F(w0, a->b, w1, b->b, w2, c->b), 0.0f, 1.0f));
    return true;
}

static inline void bp_quad_raster_band(const bp_mesh_vert * restrict v00,
                                       const bp_mesh_vert * restrict v10,
                                       const bp_mesh_vert * restrict v01,
                                       const bp_mesh_vert * restrict v11,
                                       int w, int band_y0, int band_y1,
                                       float f_by0, float f_by1, float fw,
                                       int out_y_base, float * restrict out_rgba, uint8_t * restrict out_rgba8) {
#ifdef KRIPTA_G2_FIJO
    /* G2_FIJO: camino entero (kripta_malla5_punto_fijo.inc); false = fuera de rango, sigue K0. */
    if (bp_g2_cuadro(v00, v10, v01, v11, w, band_y0, band_y1, out_y_base, out_rgba, out_rgba8)) return;
#endif /* KRIPTA_G2_FIJO */
    float qymin = fminf(fminf(v00->dy, v10->dy), fminf(v01->dy, v11->dy));
    float qymax = fmaxf(fmaxf(v00->dy, v10->dy), fmaxf(v01->dy, v11->dy));
    if (qymax < f_by0 + 0.499f || qymin > f_by1 - 0.499f) return;

    float qxmin = fminf(fminf(v00->dx, v10->dx), fminf(v01->dx, v11->dx));
    float qxmax = fmaxf(fmaxf(v00->dx, v10->dx), fmaxf(v01->dx, v11->dx));
    if (qxmax < 0.499f || qxmin > fw - 0.499f) return;

    float cxmin = qxmin > -1.0f ? qxmin : -1.0f;
    float cxmax = qxmax < fw + 1.0f ? qxmax : fw + 1.0f;
    float cymin = qymin > f_by0 - 1.0f ? qymin : f_by0 - 1.0f;
    float cymax = qymax < f_by1 + 1.0f ? qymax : f_by1 + 1.0f;

    int px0 = bp_fast_floorf(cxmin - 0.5005f) + 1;
    int px1 = bp_fast_floorf(cxmax - 0.4995f);
    if (px0 < 0) px0 = 0;
    if (px1 >= w) px1 = w - 1;
    if (px0 > px1) return;

    int py0 = bp_fast_floorf(cymin - 0.5005f) + 1;
    int py1 = bp_fast_floorf(cymax - 0.4995f);
    if (py0 < band_y0) py0 = band_y0;
    if (py1 >= band_y1) py1 = band_y1 - 1;
    if (py0 > py1) return;

    if (px0 == px1 && py0 == py1) {
        float cx = (float)px0 + 0.5f;
        float cy = (float)py0 + 0.5f;
        size_t px_idx = (size_t)(py0 - out_y_base) * (size_t)w + (size_t)px0;
        /* Draw tri 2 first: in painter's order tri 2 overwrites tri 1, so skip tri 1 if tri 2 hits */
        if (!bp_tri_hit_1px(v10, v11, v01, cx, cy, out_rgba, out_rgba8, px_idx)) {
            bp_tri_hit_1px(v00, v10, v01, cx, cy, out_rgba, out_rgba8, px_idx);
        }
        return;
    }

    bp_rasterize_tri_band(v00, v10, v01, w, band_y0, band_y1, out_y_base, out_rgba, out_rgba8);
    bp_rasterize_tri_band(v10, v11, v01, w, band_y0, band_y1, out_y_base, out_rgba, out_rgba8);
}

#if defined(__x86_64__)
/* De los ocho cuadriláteros que empiezan en cada columna (dx0, dy0: fila de arriba; dx1, dy1: la de abajo), los que
 * tocan algún centro de píxel de las filas [y0, y1) y las columnas [0, w), un bit por cuadrilátero; en py0 y py1, si
 * no son NULL, la primera y la última fila de cada uno. Con AVX2: quien llama mira bp_x86_v3(). */
__attribute__((target("avx2"))) static unsigned bp_sh5_tocan8(const float *dx0, const float *dx1, const float *dy0,
                                                             const float *dy1, float y0, float y1, float w,
                                                             float *py0, float *py1) {
    const __m256 v_half_hi = _mm256_set1_ps(0.5005f), v_half_lo = _mm256_set1_ps(0.4995f), v_one = _mm256_set1_ps(1.0f);
    __m256 y00 = _mm256_loadu_ps(dy0), y10 = _mm256_loadu_ps(dy0 + 1);
    __m256 y01 = _mm256_loadu_ps(dy1), y11 = _mm256_loadu_ps(dy1 + 1);
    __m256 qymin = _mm256_min_ps(_mm256_min_ps(y00, y10), _mm256_min_ps(y01, y11));
    __m256 qymax = _mm256_max_ps(_mm256_max_ps(y00, y10), _mm256_max_ps(y01, y11));
    __m256 miss_y = _mm256_or_ps(_mm256_cmp_ps(qymax, _mm256_set1_ps(y0 + 0.499f), _CMP_LT_OQ),
                                 _mm256_cmp_ps(qymin, _mm256_set1_ps(y1 - 0.499f), _CMP_GT_OQ));
    __m256 vy0 = _mm256_add_ps(_mm256_floor_ps(_mm256_sub_ps(qymin, v_half_hi)), v_one);
    __m256 vy1 = _mm256_floor_ps(_mm256_sub_ps(qymax, v_half_lo));
    __m256 fuera = _mm256_or_ps(miss_y, _mm256_cmp_ps(vy0, vy1, _CMP_GT_OQ));
    if (_mm256_movemask_ps(fuera) == 0xFF) return 0u;

    __m256 x00 = _mm256_loadu_ps(dx0), x10 = _mm256_loadu_ps(dx0 + 1);
    __m256 x01 = _mm256_loadu_ps(dx1), x11 = _mm256_loadu_ps(dx1 + 1);
    __m256 qxmin = _mm256_min_ps(_mm256_min_ps(x00, x10), _mm256_min_ps(x01, x11));
    __m256 qxmax = _mm256_max_ps(_mm256_max_ps(x00, x10), _mm256_max_ps(x01, x11));
    __m256 miss_x = _mm256_or_ps(_mm256_cmp_ps(qxmax, _mm256_set1_ps(0.499f), _CMP_LT_OQ),
                                 _mm256_cmp_ps(qxmin, _mm256_set1_ps(w - 0.499f), _CMP_GT_OQ));
    __m256 vx0 = _mm256_add_ps(_mm256_floor_ps(_mm256_sub_ps(qxmin, v_half_hi)), v_one);
    __m256 vx1 = _mm256_floor_ps(_mm256_sub_ps(qxmax, v_half_lo));
    fuera = _mm256_or_ps(fuera, _mm256_or_ps(miss_x, _mm256_cmp_ps(vx0, vx1, _CMP_GT_OQ)));
    if (py0) {
        _mm256_storeu_ps(py0, vy0);
        _mm256_storeu_ps(py1, vy1);
    }
    return ~(unsigned)_mm256_movemask_ps(fuera) & 0xFFu;
}
#endif

static void bp_sh5_raster_band_chunk_verts(const bp_sh5_ctx *ctx, int band_y0, int band_y1,
                                           int out_y_base, float *out_rgba, uint8_t *out_rgba8) {
    const int w = ctx->surf->w;
    const int vpr = ctx->vpr;
    const int n_blks = ctx->n_blks;
    const float f_by0 = (float)band_y0;
    const float f_by1 = (float)band_y1;
    const float fw = (float)w;
    const float *row_ymin = ctx->row_ymin;
    const float *row_ymax = ctx->row_ymax;
#if defined(__aarch64__)
    static const uint32_t s_qbits4[4] = {1u, 2u, 4u, 8u};
    const uint32x4_t v_qbits = vld1q_u32(s_qbits4);
    const float32x4_t v_y0_lo   = vdupq_n_f32(f_by0 + 0.499f);
    const float32x4_t v_y1_hi   = vdupq_n_f32(f_by1 - 0.499f);
    const float32x4_t v_x0_lo   = vdupq_n_f32(0.499f);
    const float32x4_t v_x1_hi   = vdupq_n_f32(fw - 0.499f);
    const float32x4_t v_half_hi = vdupq_n_f32(0.5005f);
    const float32x4_t v_half_lo = vdupq_n_f32(0.4995f);
    const float32x4_t v_one     = vdupq_n_f32(1.0f);
#endif

    for (int r = 0; r < ctx->nrows - 1; r++) {
        float pair_ymin = row_ymin[r] < row_ymin[r + 1] ? row_ymin[r] : row_ymin[r + 1];
        float pair_ymax = row_ymax[r] > row_ymax[r + 1] ? row_ymax[r] : row_ymax[r + 1];
        if (pair_ymax < f_by0 + 0.499f || pair_ymin > f_by1 - 0.499f) continue;

        const bp_mesh_vert *vrow0 = ctx->chunk_verts + (size_t)r * (size_t)vpr;
        const bp_mesh_vert *vrow1 = vrow0 + (size_t)vpr;
        const float *bymin0 = ctx->blk_ymin + (size_t)r * (size_t)n_blks;
        const float *bymax0 = ctx->blk_ymax + (size_t)r * (size_t)n_blks;
        const float *bymin1 = bymin0 + (size_t)n_blks;
        const float *bymax1 = bymax0 + (size_t)n_blks;
        const float *bxmin0 = ctx->blk_xmin + (size_t)r * (size_t)n_blks;
        const float *bxmax0 = ctx->blk_xmax + (size_t)r * (size_t)n_blks;
        const float *bxmin1 = bxmin0 + (size_t)n_blks;
        const float *bxmax1 = bxmax0 + (size_t)n_blks;
#if defined(__x86_64__) || defined(__aarch64__)
        const float *dx0 = ctx->chunk_dx ? (ctx->chunk_dx + (size_t)r * (size_t)vpr) : NULL;
        const float *dx1 = dx0 ? (dx0 + (size_t)vpr) : NULL;
        const float *dy0 = ctx->chunk_dy ? (ctx->chunk_dy + (size_t)r * (size_t)vpr) : NULL;
        const float *dy1 = dy0 ? (dy0 + (size_t)vpr) : NULL;
#endif

        for (int b = 0; b < n_blks; b++) {
            float b_ymin = bymin0[b] < bymin1[b] ? bymin0[b] : bymin1[b];
            float b_ymax = bymax0[b] > bymax1[b] ? bymax0[b] : bymax1[b];
            if (b_ymax < f_by0 + 0.499f || b_ymin > f_by1 - 0.499f) continue;

            float b_xmin = bxmin0[b] < bxmin1[b] ? bxmin0[b] : bxmin1[b];
            float b_xmax = bxmax0[b] > bxmax1[b] ? bxmax0[b] : bxmax1[b];
            if (b_xmax < 0.499f || b_xmin > fw - 0.499f) continue;

            int c0 = b * BP_SH5_BLK_W;
            int c1 = c0 + BP_SH5_BLK_W;
            if (c1 > vpr - 1) c1 = vpr - 1;

            int c = c0;
#if defined(__x86_64__)
            if (dy0 && dx0 && bp_x86_v3()) {
                for (; c + 8 <= c1; c += 8) {
                    unsigned hit_mask = bp_sh5_tocan8(dx0 + c, dx1 + c, dy0 + c, dy1 + c, f_by0, f_by1, fw, NULL, NULL);
                    while (hit_mask) {
                        int qc = c + __builtin_ctz(hit_mask);
                        hit_mask &= hit_mask - 1u;
                        bp_quad_raster_band(&vrow0[qc], &vrow0[qc + 1], &vrow1[qc], &vrow1[qc + 1],
                                            w, band_y0, band_y1, f_by0, f_by1, fw, out_y_base, out_rgba, out_rgba8);
                    }
                }
            }
#elif defined(__aarch64__)
            if (dy0 && dx0) {
                for (; c + 4 <= c1; c += 4) {
                    float32x4_t y00 = vld1q_f32(dy0 + c);
                    float32x4_t y10 = vld1q_f32(dy0 + c + 1);
                    float32x4_t y01 = vld1q_f32(dy1 + c);
                    float32x4_t y11 = vld1q_f32(dy1 + c + 1);
                    float32x4_t qymin = vminq_f32(vminq_f32(y00, y10), vminq_f32(y01, y11));
                    float32x4_t qymax = vmaxq_f32(vmaxq_f32(y00, y10), vmaxq_f32(y01, y11));
                    uint32x4_t miss_y = vorrq_u32(vcltq_f32(qymax, v_y0_lo), vcgtq_f32(qymin, v_y1_hi));
                    float32x4_t py0 = vaddq_f32(vrndmq_f32(vsubq_f32(qymin, v_half_hi)), v_one);
                    float32x4_t py1 = vrndmq_f32(vsubq_f32(qymax, v_half_lo));
                    uint32x4_t hit_y = vmvnq_u32(vorrq_u32(miss_y, vcgtq_f32(py0, py1)));
                    if (vmaxvq_u32(hit_y) == 0u) continue;

                    float32x4_t x00 = vld1q_f32(dx0 + c);
                    float32x4_t x10 = vld1q_f32(dx0 + c + 1);
                    float32x4_t x01 = vld1q_f32(dx1 + c);
                    float32x4_t x11 = vld1q_f32(dx1 + c + 1);
                    float32x4_t qxmin = vminq_f32(vminq_f32(x00, x10), vminq_f32(x01, x11));
                    float32x4_t qxmax = vmaxq_f32(vmaxq_f32(x00, x10), vmaxq_f32(x01, x11));
                    uint32x4_t miss_x = vorrq_u32(vcltq_f32(qxmax, v_x0_lo), vcgtq_f32(qxmin, v_x1_hi));
                    float32x4_t px0 = vaddq_f32(vrndmq_f32(vsubq_f32(qxmin, v_half_hi)), v_one);
                    float32x4_t px1 = vrndmq_f32(vsubq_f32(qxmax, v_half_lo));
                    uint32x4_t hit_xy = vbicq_u32(hit_y, vorrq_u32(miss_x, vcgtq_f32(px0, px1)));
                    unsigned hit_mask = vaddvq_u32(vandq_u32(hit_xy, v_qbits));
                    while (hit_mask) {
                        int lane = __builtin_ctz(hit_mask);
                        hit_mask &= hit_mask - 1u;
                        int qc = c + lane;
                        bp_quad_raster_band(&vrow0[qc], &vrow0[qc + 1], &vrow1[qc], &vrow1[qc + 1],
                                            w, band_y0, band_y1, f_by0, f_by1, fw, out_y_base, out_rgba, out_rgba8);
                    }
                }
            }
#endif
            for (; c < c1; c++) {
                bp_quad_raster_band(&vrow0[c], &vrow0[c + 1], &vrow1[c], &vrow1[c + 1],
                                    w, band_y0, band_y1, f_by0, f_by1, fw, out_y_base, out_rgba, out_rgba8);
            }
        }
    }
}

static void bp_sh5_unpack_rows_range(const bp_sh5_ctx *ctx, int r0, int r1) {
    const int vpr = ctx->vpr;
    const int n_blks = ctx->n_blks;
    for (int r = r0; r < r1; r++) {
        bp_mesh_vert *row = ctx->chunk_verts + (size_t)r * (size_t)vpr;
        BP_X86_FN(bp_unpack_mesh_row)(ctx, r, row);
        float *dx_row = ctx->chunk_dx ? (ctx->chunk_dx + (size_t)r * (size_t)vpr) : NULL;
        float *dy_row = ctx->chunk_dy ? (ctx->chunk_dy + (size_t)r * (size_t)vpr) : NULL;
        if (dx_row && dy_row) {
            for (int c = 0; c < vpr; c++) {
                dx_row[c] = row[c].dx;
                dy_row[c] = row[c].dy;
            }
        }
        float rymin = FLT_MAX, rymax = -FLT_MAX;
        float *bymin = ctx->blk_ymin + (size_t)r * (size_t)n_blks;
        float *bymax = ctx->blk_ymax + (size_t)r * (size_t)n_blks;
        float *bxmin = ctx->blk_xmin + (size_t)r * (size_t)n_blks;
        float *bxmax = ctx->blk_xmax + (size_t)r * (size_t)n_blks;
        for (int b = 0; b < n_blks; b++) {
            int c0 = b * BP_SH5_BLK_W;
            int c1 = c0 + BP_SH5_BLK_W + 1; /* inclusive of c0 + BP_SH5_BLK_W for right vertex */
            if (c1 > vpr) c1 = vpr;
            float ymin = FLT_MAX, ymax = -FLT_MAX;
            float xmin = FLT_MAX, xmax = -FLT_MAX;
            for (int c = c0; c < c1; c++) {
                float dx = row[c].dx;
                float dy = row[c].dy;
                if (dy < ymin) ymin = dy;
                if (dy > ymax) ymax = dy;
                if (dx < xmin) xmin = dx;
                if (dx > xmax) xmax = dx;
            }
            bymin[b] = ymin;
            bymax[b] = ymax;
            bxmin[b] = xmin;
            bxmax[b] = xmax;
            if (ymin < rymin) rymin = ymin;
            if (ymax > rymax) rymax = ymax;
        }
        ctx->row_ymin[r] = rymin;
        ctx->row_ymax[r] = rymax;
    }
}

static void bp_sh5_raster_band_chunk(const bp_sh5_ctx *ctx, int band_y0, int band_y1,
                                     int out_y_base, float *out_rgba, uint8_t *out_rgba8,
                                     bp_mesh_vert *row0, bp_mesh_vert *row1) {
    const int w = ctx->surf->w;
    const float f_by0 = (float)band_y0;
    const float f_by1 = (float)band_y1;
    const float fw = (float)w;
    const float *row_ymin = ctx->row_ymin;
    const float *row_ymax = ctx->row_ymax;
    int loaded_row0 = -1;

    for (int r = 0; r < ctx->nrows - 1; r++) {
        float pair_ymin = row_ymin[r] < row_ymin[r + 1] ? row_ymin[r] : row_ymin[r + 1];
        float pair_ymax = row_ymax[r] > row_ymax[r + 1] ? row_ymax[r] : row_ymax[r + 1];
        if (pair_ymax < f_by0 + 0.499f || pair_ymin > f_by1 - 0.499f) continue;

        if (loaded_row0 != r) {
            BP_X86_FN(bp_unpack_mesh_row)(ctx, r, row0);
        }
        BP_X86_FN(bp_unpack_mesh_row)(ctx, r + 1, row1);

        for (int c = 0; c < ctx->vpr - 1; c++) {
            bp_quad_raster_band(&row0[c], &row0[c + 1], &row1[c], &row1[c + 1],
                                w, band_y0, band_y1, f_by0, f_by1, fw, out_y_base, out_rgba, out_rgba8);
        }

        bp_mesh_vert *tmp = row0;
        row0 = row1;
        row1 = tmp;
        loaded_row0 = r + 1;
    }
}

static void bp_sh5_composite_band(const bp_sh5_ctx *ctx, int band_y0, int band_y1,
                                  const float *band_rgba) {
    bp_surface *surf = ctx->surf;
    const int w = surf->w;
    const bool fast_opaque = (ctx->bm == BP_BM_NORMAL && ctx->alpha >= 1.0f - 1e-6f && !surf->premul);
    for (int py = band_y0; py < band_y1; py++) {
        const float *bp = band_rgba + (size_t)(py - band_y0) * (size_t)w * 4u;
        int idx = py * w;
        if (fast_opaque && !ctx->clip_mask) {
            float *dst = &surf->rgba[(size_t)idx * 4u];
            for (int px = 0; px < w; px++, bp += 4, dst += 4) {
                if (bp[3] <= 0.0f) continue;
                dst[0] = bp[0];
                dst[1] = bp[1];
                dst[2] = bp[2];
                dst[3] = 1.0f;
            }
        } else {
            for (int px = 0; px < w; px++, idx++, bp += 4) {
                if (bp[3] <= 0.0f) continue;
                float ca = ctx->alpha;
                if (ctx->clip_mask) {
                    uint8_t cm = ctx->clip_mask[idx];
                    if (cm == 0) continue;
                    ca *= (float)cm * (1.0f / 255.0f);
                }
                if (fast_opaque && ca >= 1.0f - 1e-6f) {
                    float *dst = &surf->rgba[(size_t)idx * 4u];
                    dst[0] = bp[0];
                    dst[1] = bp[1];
                    dst[2] = bp[2];
                    dst[3] = 1.0f;
                } else {
                    bp_composite_pixel(surf, idx, bp[0], bp[1], bp[2], ca, ctx->bm);
                }
            }
        }
    }
}

static void *bp_sh5_worker(void *arg) {
    const bp_sh5_job *job = (const bp_sh5_job *)arg;
    const bp_sh5_ctx *ctx = job->ctx;
    bp_surface *surf = ctx->surf;
    const int w = surf->w;
    const int band_y0 = job->band_y0;
    const int band_y1 = job->band_y1;
    const int band_h = band_y1 - band_y0;
    if (band_h <= 0) return NULL;

    bp_mesh_vert *row0 = (bp_mesh_vert *)malloc((size_t)ctx->vpr * sizeof(bp_mesh_vert));
    bp_mesh_vert *row1 = (bp_mesh_vert *)malloc((size_t)ctx->vpr * sizeof(bp_mesh_vert));
    float *band_rgba = ctx->direct_surf ? NULL
                                        : (float *)calloc((size_t)band_h * (size_t)w * 4u, sizeof(float));
    if (!row0 || !row1 || (!ctx->direct_surf && !band_rgba)) {
        free(row0);
        free(row1);
        free(band_rgba);
        return NULL;
    }

    int out_y_base = ctx->direct_surf ? 0 : band_y0;
    float *out_rgba = ctx->out_rgba8 ? NULL : (ctx->direct_surf ? surf->rgba : band_rgba);
    bp_sh5_raster_band_chunk(ctx, band_y0, band_y1, out_y_base, out_rgba, ctx->out_rgba8, row0, row1);

    if (!ctx->direct_surf) {
        bp_sh5_composite_band(ctx, band_y0, band_y1, band_rgba);
        free(band_rgba);
    }
    free(row0);
    free(row1);
    return NULL;
}

#define BP_SH5_RING_SLOTS 4

typedef struct bp_sh5_ring {
    pthread_mutex_t mu;
    pthread_cond_t cv_data;
    pthread_cond_t cv_space;
    bp_flate_stream *fs;
    uint8_t *slots[BP_SH5_RING_SLOTS];
    size_t got[BP_SH5_RING_SLOTS];
    size_t row_bytes;
    size_t chunk_bytes;
    int head;
    int tail;
    int count;
    bool prod_done;
    bool prod_error;
    bool stop;
} bp_sh5_ring;

static void *bp_sh5_ring_prod(void *arg) {
    bp_sh5_ring *rg = (bp_sh5_ring *)arg;
    for (;;) {
        pthread_mutex_lock(&rg->mu);
        while (!rg->stop && rg->count == BP_SH5_RING_SLOTS) {
            pthread_cond_wait(&rg->cv_space, &rg->mu);
        }
        if (rg->stop) {
            pthread_mutex_unlock(&rg->mu);
            break;
        }
        int slot = rg->tail;
        pthread_mutex_unlock(&rg->mu);

        bool eof = false;
        int64_t r = bp_flate_stream_read(rg->fs, rg->slots[slot] + rg->row_bytes, rg->chunk_bytes, &eof);

        pthread_mutex_lock(&rg->mu);
        if (r < 0) {
            rg->prod_error = true;
            rg->prod_done = true;
        } else {
            rg->got[slot] = (size_t)r;
            if (r > 0) {
                rg->tail = (slot + 1) % BP_SH5_RING_SLOTS;
                rg->count++;
            }
            if (eof || r == 0) {
                rg->prod_done = true;
            }
        }
        pthread_cond_signal(&rg->cv_data);
        bool done = rg->prod_done || rg->stop;
        pthread_mutex_unlock(&rg->mu);
        if (done) break;
    }
    return NULL;
}

#define BP_SH5_MAX_BINS 32

typedef struct bp_sh5_bin {
    uint32_t *items;
    uint32_t len;
    uint32_t cap;
} bp_sh5_bin;

static inline void bp_sh5_bin_push(bp_sh5_bin *bin, uint32_t val) {
    if (bin->len >= bin->cap) {
        uint32_t ncap = bin->cap ? (bin->cap * 2u) : 1024u;
        uint32_t *ni = (uint32_t *)realloc(bin->items, (size_t)ncap * sizeof(uint32_t));
        if (!ni) return;
        bin->items = ni;
        bin->cap = ncap;
    }
    bin->items[bin->len++] = val;
}

typedef struct bp_sh5_pool {
    pthread_mutex_t mu;
    pthread_cond_t cv_start;
    pthread_cond_t cv_done;
    int gen;
    int active;
    int phase; /* 0 = unpack + bounds, 1 = raster jobs, 2 = single-pass quad binning, 3 a 5: G2_FUSION */
    bool stop;
    int n_workers;
    const bp_sh5_ctx *ctx;
    int band_y0[64];
    int band_y1[64];
    int n_jobs;
    int next_job;
    int job_y0[128];
    int job_y1[128];
    bool use_bins;
    int bin_cy0;
    int bin_cy1;
    int bin_band_h;
    bp_sh5_bin bins[64][BP_SH5_MAX_BINS];
    bp_mesh_vert *row0[64];
    bp_mesh_vert *row1[64];
    float *band_rgba[64];
    pthread_t threads[64];
    bool thread_ok[64];
} bp_sh5_pool;

typedef struct bp_sh5_pool_slot {
    bp_sh5_pool *pool;
    int tid;
} bp_sh5_pool_slot;

static void bp_sh5_bin_rows_range(bp_sh5_pool *pool, const bp_sh5_ctx *ctx, int tid) {
    const int n_qrows = ctx->nrows - 1;
    const int r0 = (n_qrows * tid) / pool->n_workers;
    const int r1 = (n_qrows * (tid + 1)) / pool->n_workers;
    const int nj = pool->n_jobs;
    const int cy0 = pool->bin_cy0;
    const int cy1 = pool->bin_cy1;
    const int band_h = pool->bin_band_h;
    const int w = ctx->surf->w;
    const int vpr = ctx->vpr;
    const int n_blks = ctx->n_blks;
    const float f_cy0 = (float)cy0;
    const float f_cy1 = (float)cy1;
    const float fw = (float)w;
    const float *row_ymin = ctx->row_ymin;
    const float *row_ymax = ctx->row_ymax;
    bp_sh5_bin *my_bins = pool->bins[tid];

    for (int jb = 0; jb < nj; jb++) my_bins[jb].len = 0;

#if defined(__aarch64__)
    static const uint32_t s_qbits4[4] = {1u, 2u, 4u, 8u};
    const uint32x4_t v_qbits = vld1q_u32(s_qbits4);
    const float32x4_t v_y0_lo   = vdupq_n_f32(f_cy0 + 0.499f);
    const float32x4_t v_y1_hi   = vdupq_n_f32(f_cy1 - 0.499f);
    const float32x4_t v_x0_lo   = vdupq_n_f32(0.499f);
    const float32x4_t v_x1_hi   = vdupq_n_f32(fw - 0.499f);
    const float32x4_t v_half_hi = vdupq_n_f32(0.5005f);
    const float32x4_t v_half_lo = vdupq_n_f32(0.4995f);
    const float32x4_t v_one     = vdupq_n_f32(1.0f);
#endif

    for (int r = r0; r < r1; r++) {
        float pair_ymin = row_ymin[r] < row_ymin[r + 1] ? row_ymin[r] : row_ymin[r + 1];
        float pair_ymax = row_ymax[r] > row_ymax[r + 1] ? row_ymax[r] : row_ymax[r + 1];
        if (pair_ymax < f_cy0 + 0.499f || pair_ymin > f_cy1 - 0.499f) continue;

        const float *bymin0 = ctx->blk_ymin + (size_t)r * (size_t)n_blks;
        const float *bymax0 = ctx->blk_ymax + (size_t)r * (size_t)n_blks;
        const float *bymin1 = bymin0 + (size_t)n_blks;
        const float *bymax1 = bymax0 + (size_t)n_blks;
        const float *bxmin0 = ctx->blk_xmin + (size_t)r * (size_t)n_blks;
        const float *bxmax0 = ctx->blk_xmax + (size_t)r * (size_t)n_blks;
        const float *bxmin1 = bxmin0 + (size_t)n_blks;
        const float *bxmax1 = bxmax0 + (size_t)n_blks;
        const float *dx0 = ctx->chunk_dx ? (ctx->chunk_dx + (size_t)r * (size_t)vpr) : NULL;
        const float *dx1 = dx0 ? (dx0 + (size_t)vpr) : NULL;
        const float *dy0 = ctx->chunk_dy ? (ctx->chunk_dy + (size_t)r * (size_t)vpr) : NULL;
        const float *dy1 = dy0 ? (dy0 + (size_t)vpr) : NULL;
        (void)dx1, (void)dy1; /* solo los usan los vectores */
        const bp_mesh_vert *vrow0 = ctx->chunk_verts + (size_t)r * (size_t)vpr;
        const bp_mesh_vert *vrow1 = vrow0 + (size_t)vpr;
        const uint32_t r_packed = (uint32_t)r << 20;

        for (int b = 0; b < n_blks; b++) {
            float b_ymin = bymin0[b] < bymin1[b] ? bymin0[b] : bymin1[b];
            float b_ymax = bymax0[b] > bymax1[b] ? bymax0[b] : bymax1[b];
            if (b_ymax < f_cy0 + 0.499f || b_ymin > f_cy1 - 0.499f) continue;

            float b_xmin = bxmin0[b] < bxmin1[b] ? bxmin0[b] : bxmin1[b];
            float b_xmax = bxmax0[b] > bxmax1[b] ? bxmax0[b] : bxmax1[b];
            if (b_xmax < 0.499f || b_xmin > fw - 0.499f) continue;

            int c0 = b * BP_SH5_BLK_W;
            int c1 = c0 + BP_SH5_BLK_W;
            if (c1 > vpr - 1) c1 = vpr - 1;
            int c = c0;

#if defined(__x86_64__)
            if (dy0 && dx0 && bp_x86_v3()) {
                for (; c + 8 <= c1; c += 8) {
                    float py0_a[8], py1_a[8];
                    unsigned hit_mask = bp_sh5_tocan8(dx0 + c, dx1 + c, dy0 + c, dy1 + c, f_cy0, f_cy1, fw, py0_a, py1_a);
                    while (hit_mask) {
                        int lane = __builtin_ctz(hit_mask);
                        hit_mask &= hit_mask - 1u;
                        int py0 = (int)py0_a[lane];
                        int py1 = (int)py1_a[lane];
                        if (py0 < cy0) py0 = cy0;
                        if (py1 >= cy1) py1 = cy1 - 1;
                        if (py0 > py1) continue;
                        int jb0 = (py0 - cy0) / band_h;
                        int jb1 = (py1 - cy0) / band_h;
                        if (jb1 >= nj) jb1 = nj - 1;
                        uint32_t packed = r_packed | (uint32_t)(c + lane);
                        for (int jb = jb0; jb <= jb1; jb++) bp_sh5_bin_push(&my_bins[jb], packed);
                    }
                }
            }
#elif defined(__aarch64__)
            if (dy0 && dx0) {
                for (; c + 4 <= c1; c += 4) {
                    float32x4_t y00 = vld1q_f32(dy0 + c);
                    float32x4_t y10 = vld1q_f32(dy0 + c + 1);
                    float32x4_t y01 = vld1q_f32(dy1 + c);
                    float32x4_t y11 = vld1q_f32(dy1 + c + 1);
                    float32x4_t qymin = vminq_f32(vminq_f32(y00, y10), vminq_f32(y01, y11));
                    float32x4_t qymax = vmaxq_f32(vmaxq_f32(y00, y10), vmaxq_f32(y01, y11));
                    uint32x4_t miss_y = vorrq_u32(vcltq_f32(qymax, v_y0_lo), vcgtq_f32(qymin, v_y1_hi));
                    float32x4_t py0_v = vaddq_f32(vrndmq_f32(vsubq_f32(qymin, v_half_hi)), v_one);
                    float32x4_t py1_v = vrndmq_f32(vsubq_f32(qymax, v_half_lo));
                    uint32x4_t hit_y = vmvnq_u32(vorrq_u32(miss_y, vcgtq_f32(py0_v, py1_v)));
                    if (vmaxvq_u32(hit_y) == 0u) continue;

                    float32x4_t x00 = vld1q_f32(dx0 + c);
                    float32x4_t x10 = vld1q_f32(dx0 + c + 1);
                    float32x4_t x01 = vld1q_f32(dx1 + c);
                    float32x4_t x11 = vld1q_f32(dx1 + c + 1);
                    float32x4_t qxmin = vminq_f32(vminq_f32(x00, x10), vminq_f32(x01, x11));
                    float32x4_t qxmax = vmaxq_f32(vmaxq_f32(x00, x10), vmaxq_f32(x01, x11));
                    uint32x4_t miss_x = vorrq_u32(vcltq_f32(qxmax, v_x0_lo), vcgtq_f32(qxmin, v_x1_hi));
                    float32x4_t px0_v = vaddq_f32(vrndmq_f32(vsubq_f32(qxmin, v_half_hi)), v_one);
                    float32x4_t px1_v = vrndmq_f32(vsubq_f32(qxmax, v_half_lo));
                    uint32x4_t hit_xy = vbicq_u32(hit_y, vorrq_u32(miss_x, vcgtq_f32(px0_v, px1_v)));
                    unsigned hit_mask = vaddvq_u32(vandq_u32(hit_xy, v_qbits));
                    if (!hit_mask) continue;

                    float py0_a[4], py1_a[4];
                    vst1q_f32(py0_a, py0_v);
                    vst1q_f32(py1_a, py1_v);
                    while (hit_mask) {
                        int lane = __builtin_ctz(hit_mask);
                        hit_mask &= hit_mask - 1u;
                        int py0 = (int)py0_a[lane];
                        int py1 = (int)py1_a[lane];
                        if (py0 < cy0) py0 = cy0;
                        if (py1 >= cy1) py1 = cy1 - 1;
                        if (py0 > py1) continue;
                        int jb0 = (py0 - cy0) / band_h;
                        int jb1 = (py1 - cy0) / band_h;
                        if (jb1 >= nj) jb1 = nj - 1;
                        uint32_t packed = r_packed | (uint32_t)(c + lane);
                        for (int jb = jb0; jb <= jb1; jb++) bp_sh5_bin_push(&my_bins[jb], packed);
                    }
                }
            }
#endif
            for (; c < c1; c++) {
                const bp_mesh_vert *v00 = &vrow0[c], *v10 = &vrow0[c + 1], *v01 = &vrow1[c], *v11 = &vrow1[c + 1];
                float qymin = fminf(fminf(v00->dy, v10->dy), fminf(v01->dy, v11->dy));
                float qymax = fmaxf(fmaxf(v00->dy, v10->dy), fmaxf(v01->dy, v11->dy));
                if (qymax < f_cy0 + 0.499f || qymin > f_cy1 - 0.499f) continue;
                float qxmin = fminf(fminf(v00->dx, v10->dx), fminf(v01->dx, v11->dx));
                float qxmax = fmaxf(fmaxf(v00->dx, v10->dx), fmaxf(v01->dx, v11->dx));
                if (qxmax < 0.499f || qxmin > fw - 0.499f) continue;
                int px0 = bp_fast_floorf((qxmin > -1.0f ? qxmin : -1.0f) - 0.5005f) + 1;
                int px1 = bp_fast_floorf((qxmax < fw + 1.0f ? qxmax : fw + 1.0f) - 0.4995f);
                if (px0 < 0) px0 = 0;
                if (px1 >= w) px1 = w - 1;
                if (px0 > px1) continue;
                int py0 = bp_fast_floorf((qymin > f_cy0 - 1.0f ? qymin : f_cy0 - 1.0f) - 0.5005f) + 1;
                int py1 = bp_fast_floorf((qymax < f_cy1 + 1.0f ? qymax : f_cy1 + 1.0f) - 0.4995f);
                if (py0 < cy0) py0 = cy0;
                if (py1 >= cy1) py1 = cy1 - 1;
                if (py0 > py1) continue;
                int jb0 = (py0 - cy0) / band_h;
                int jb1 = (py1 - cy0) / band_h;
                if (jb1 >= nj) jb1 = nj - 1;
                uint32_t packed = r_packed | (uint32_t)c;
                for (int jb = jb0; jb <= jb1; jb++) bp_sh5_bin_push(&my_bins[jb], packed);
            }
        }
    }
}

#ifdef KRIPTA_G2_FUSION
static void bp_g2_fus_fase(bp_sh5_pool *pool, const bp_sh5_ctx *ctx, int tid);
#endif
static void bp_sh5_run_worker_phase(bp_sh5_pool *pool, const bp_sh5_ctx *ctx, int tid) {
#ifdef KRIPTA_G2_FUSION
    if (pool->phase >= 3) { /* G2_FUSION: trabajos (3), volcado (4) y pasada inversa (5) */
        bp_g2_fus_fase(pool, ctx, tid);
        return;
    }
#endif /* KRIPTA_G2_FUSION */
    if (pool->phase == 0) {
        int r0 = (ctx->nrows * tid) / pool->n_workers;
        int r1 = (ctx->nrows * (tid + 1)) / pool->n_workers;
        bp_sh5_unpack_rows_range(ctx, r0, r1);
        return;
    }
    if (pool->phase == 2) {
        bp_sh5_bin_rows_range(pool, ctx, tid);
        return;
    }

    if (ctx->chunk_verts && ctx->direct_surf) {
        float *out_rgba = ctx->out_rgba8 ? NULL : ctx->surf->rgba;
        const int w = ctx->surf->w;
        const float fw = (float)w;
        const int vpr = ctx->vpr;
        for (;;) {
            pthread_mutex_lock(&pool->mu);
            int j = pool->next_job++;
            pthread_mutex_unlock(&pool->mu);
            if (j >= pool->n_jobs) break;
            if (pool->use_bins) {
                int by0 = pool->job_y0[j];
                int by1 = pool->job_y1[j];
                float f_by0 = (float)by0;
                float f_by1 = (float)by1;
                for (int src_t = 0; src_t < pool->n_workers; src_t++) {
                    const bp_sh5_bin *bin = &pool->bins[src_t][j];
                    const uint32_t *items = bin->items;
                    uint32_t n = bin->len;
                    for (uint32_t i = 0; i < n; i++) {
                        uint32_t p = items[i];
                        int r = (int)(p >> 20);
                        int qc = (int)(p & 0xFFFFFu);
                        const bp_mesh_vert *vrow0 = ctx->chunk_verts + (size_t)r * (size_t)vpr;
                        const bp_mesh_vert *vrow1 = vrow0 + (size_t)vpr;
                        bp_quad_raster_band(&vrow0[qc], &vrow0[qc + 1], &vrow1[qc], &vrow1[qc + 1],
                                            w, by0, by1, f_by0, f_by1, fw, 0, out_rgba, ctx->out_rgba8);
                    }
                }
            } else {
                bp_sh5_raster_band_chunk_verts(ctx, pool->job_y0[j], pool->job_y1[j], 0, out_rgba, ctx->out_rgba8);
            }
        }
    } else if (ctx->chunk_verts) {
        int by0 = pool->band_y0[tid];
        int by1 = pool->band_y1[tid];
        bp_sh5_raster_band_chunk_verts(ctx, by0, by1, by0, pool->band_rgba[tid], NULL);
    } else {
        int by0 = pool->band_y0[tid];
        int by1 = pool->band_y1[tid];
        int out_base = ctx->direct_surf ? 0 : by0;
        float *out_rgba = ctx->out_rgba8 ? NULL : (ctx->direct_surf ? ctx->surf->rgba : pool->band_rgba[tid]);
        bp_sh5_raster_band_chunk(ctx, by0, by1, out_base, out_rgba, ctx->out_rgba8, pool->row0[tid], pool->row1[tid]);
    }
}
BP_X86_VERSION(void, bp_sh5_run_worker_phase, (bp_sh5_pool *pool, const bp_sh5_ctx *ctx, int tid), (pool, ctx, tid))

static void *bp_sh5_pool_worker(void *arg) {
    bp_sh5_pool_slot *slot = (bp_sh5_pool_slot *)arg;
    bp_sh5_pool *pool = slot->pool;
    const int tid = slot->tid;
    int my_gen = 0;

    for (;;) {
        pthread_mutex_lock(&pool->mu);
        while (!pool->stop && pool->gen == my_gen) {
            pthread_cond_wait(&pool->cv_start, &pool->mu);
        }
        if (pool->stop) {
            pthread_mutex_unlock(&pool->mu);
            break;
        }
        my_gen = pool->gen;
        const bp_sh5_ctx *ctx = pool->ctx;
        pthread_mutex_unlock(&pool->mu);

        BP_X86_FN(bp_sh5_run_worker_phase)(pool, ctx, tid);

        pthread_mutex_lock(&pool->mu);
        pool->active--;
        if (pool->active == 0) pthread_cond_signal(&pool->cv_done);
        pthread_mutex_unlock(&pool->mu);
    }
    return NULL;
}

static bool bp_stream_is_pure_flate(bp_doc *doc, bp_arena *arena, const bp_val *dict) {
    if (!dict) return false;
    bp_val *dp = bp_dict_get_resolved(doc, arena, dict, "DecodeParms");
    if (!dp) dp = bp_dict_get_resolved(doc, arena, dict, "DP");
    if (dp) return false;
    bp_val *fv = bp_dict_get_resolved(doc, arena, dict, "Filter");
    if (!fv) return false;
    if (fv->type == BP_VAL_NAME) {
        return strcmp(fv->u.str.s, "FlateDecode") == 0 || strcmp(fv->u.str.s, "Fl") == 0;
    }
    if (fv->type == BP_VAL_ARRAY && fv->u.arr.len == 1) {
        bp_val *f0 = bp_resolve(doc, arena, fv->u.arr.items[0]);
        return f0 && f0->type == BP_VAL_NAME &&
               (strcmp(f0->u.str.s, "FlateDecode") == 0 || strcmp(f0->u.str.s, "Fl") == 0);
    }
    return false;
}

static void bp_sh5_process_chunk(bp_sh5_pool *pool, bp_sh5_ctx *ctx,
                                 const uint8_t *cur_buf, int cur_rows, int n_bg, int nt) {
    if (cur_rows < 2) return;
    ctx->stm_data = cur_buf;
    ctx->nrows = cur_rows;

    /* Phase 0: parallel unpack + row/block bounds */
    pthread_mutex_lock(&pool->mu);
    pool->phase = 0;
    pool->active = n_bg;
    pool->gen++;
    pthread_cond_broadcast(&pool->cv_start);
    pthread_mutex_unlock(&pool->mu);

    BP_X86_FN(bp_sh5_run_worker_phase)(pool, ctx, 0);
    for (int t = 1; t < nt; t++) {
        if (!pool->thread_ok[t]) BP_X86_FN(bp_sh5_run_worker_phase)(pool, ctx, t);
    }
    pthread_mutex_lock(&pool->mu);
    while (pool->active > 0) {
        pthread_cond_wait(&pool->cv_done, &pool->mu);
    }
    pthread_mutex_unlock(&pool->mu);

    float cy_min = FLT_MAX, cy_max = -FLT_MAX;
    for (int r = 0; r < cur_rows; r++) {
        if (ctx->row_ymin[r] < cy_min) cy_min = ctx->row_ymin[r];
        if (ctx->row_ymax[r] > cy_max) cy_max = ctx->row_ymax[r];
    }
    int cy0 = bp_fast_floorf((cy_min > -1.0f ? cy_min : -1.0f) - 0.5005f) + 1;
    int cy1 = bp_fast_floorf((cy_max < (float)ctx->surf->h + 1.0f ? cy_max : (float)ctx->surf->h + 1.0f) - 0.4995f) + 1;
    if (cy0 < 0) cy0 = 0;
    if (cy1 > ctx->surf->h) cy1 = ctx->surf->h;

    if (cy0 < cy1) {
        pool->use_bins = false;
        if (ctx->direct_surf) {
            int ch = cy1 - cy0;
            int nj = nt * 2;
            if (nj > BP_SH5_MAX_BINS) nj = BP_SH5_MAX_BINS;
            if (nj > ch / 2) nj = ch / 2;
            if (nj < 1) nj = 1;
            int band_h = (ch + nj - 1) / nj;
            int actual_nj = (ch + band_h - 1) / band_h;
            if (actual_nj > BP_SH5_MAX_BINS) actual_nj = BP_SH5_MAX_BINS;
            pool->n_jobs = actual_nj;
            pool->next_job = 0;
            for (int j = 0; j < actual_nj; j++) {
                int y0 = cy0 + j * band_h;
                int y1 = y0 + band_h;
                if (y1 > cy1) y1 = cy1;
                pool->job_y0[j] = y0;
                pool->job_y1[j] = y1;
            }
            if (ctx->chunk_verts && actual_nj > 1 && ctx->nrows <= 1024 && ctx->vpr <= (1 << 20)) {
                pool->use_bins = true;
                pool->bin_cy0 = cy0;
                pool->bin_cy1 = cy1;
                pool->bin_band_h = band_h;

                pthread_mutex_lock(&pool->mu);
                pool->phase = 2;
                pool->active = n_bg;
                pool->gen++;
                pthread_cond_broadcast(&pool->cv_start);
                pthread_mutex_unlock(&pool->mu);

                BP_X86_FN(bp_sh5_run_worker_phase)(pool, ctx, 0);
                for (int t = 1; t < nt; t++) {
                    if (!pool->thread_ok[t]) BP_X86_FN(bp_sh5_run_worker_phase)(pool, ctx, t);
                }
                pthread_mutex_lock(&pool->mu);
                while (pool->active > 0) {
                    pthread_cond_wait(&pool->cv_done, &pool->mu);
                }
                pthread_mutex_unlock(&pool->mu);
            }
        }

        pthread_mutex_lock(&pool->mu);
        pool->phase = 1;
        pool->active = n_bg;
        pool->gen++;
        pthread_cond_broadcast(&pool->cv_start);
        pthread_mutex_unlock(&pool->mu);

        BP_X86_FN(bp_sh5_run_worker_phase)(pool, ctx, 0);
        for (int t = 1; t < nt; t++) {
            if (!pool->thread_ok[t]) BP_X86_FN(bp_sh5_run_worker_phase)(pool, ctx, t);
        }

        pthread_mutex_lock(&pool->mu);
        while (pool->active > 0) {
            pthread_cond_wait(&pool->cv_done, &pool->mu);
        }
        pthread_mutex_unlock(&pool->mu);
    }
}

#ifdef KRIPTA_K31
/* K31: con work_steal un hilo puede consumir varios tramos por ola, así que los
 * slots van por ticket y no por tid. Cada on_chunk no vacío toma un ticket
 * atómico único (relaxed: solo da unicidad; la visibilidad de los slots hacia
 * el coordinador la da el mutex de fin de fase de bp_par_flate). Los punteros
 * son de búferes por tramo (out_buf/spec_buf de chunks[k]), que no se tocan
 * hasta después de on_wave. */
#include <stdatomic.h>

/* El doble de los tramos que puede tener una ola (PF_MAX_CHUNKS, en
 * bp_par_flate.c); un exceso la aborta (on_chunk != 0). */
#define BP_K31_MAX_SLOTS 128

typedef struct bp_k31_slot {
    const uint8_t *data;
    size_t len;
    uint64_t off;
} bp_k31_slot;

typedef struct bp_k31_set {
    atomic_int ticket;      /* tickets emitidos en la ola en curso */
    uint64_t consumed;      /* bytes ya entregados a la malla (olas previas) */
    bp_k31_slot s[BP_K31_MAX_SLOTS];
} bp_k31_set;

static void bp_k31_init(bp_k31_set *ks) {
    atomic_init(&ks->ticket, 0);
    ks->consumed = 0;
}

/* Hilos trabajadores, en paralelo. */
static int bp_k31_put(bp_k31_set *ks, uint64_t off, const uint8_t *data, size_t len) {
    if (len == 0) return 0;            /* K0 tampoco aporta bytes con len 0 */
    if (!data) return -1;
    int tk = atomic_fetch_add_explicit(&ks->ticket, 1, memory_order_relaxed);
    if (tk < 0 || tk >= BP_K31_MAX_SLOTS) return -1;
    ks->s[tk].data = data;
    ks->s[tk].len = len;
    ks->s[tk].off = off;
    return 0;
}

/* Coordinador, tras la barrera de la ola. Ordena por off (insercion, n<=128)
 * y exige continuidad estricta [consumed, total) sin huecos ni duplicados.
 * Devuelve n de slots listos o -1. Reinicia el ticket para la ola siguiente. */
static int bp_k31_seal(bp_k31_set *ks, uint64_t total) {
    int n = atomic_load_explicit(&ks->ticket, memory_order_relaxed);
    atomic_store_explicit(&ks->ticket, 0, memory_order_relaxed);
    if (n < 0 || n > BP_K31_MAX_SLOTS) return -1;
    for (int i = 1; i < n; i++) {
        bp_k31_slot key = ks->s[i];
        int j = i - 1;
        while (j >= 0 && ks->s[j].off > key.off) {
            ks->s[j + 1] = ks->s[j];
            j--;
        }
        ks->s[j + 1] = key;
    }
    uint64_t expect = ks->consumed;
    for (int i = 0; i < n; i++) {
        if (ks->s[i].off != expect) return -1;                 /* hueco/duplicado */
        if ((uint64_t)ks->s[i].len > UINT64_MAX - expect) return -1;
        expect += (uint64_t)ks->s[i].len;
    }
    if (expect != total) return -1;
    ks->consumed = expect;
    return n;
}

#endif /* KRIPTA_K31 */

typedef struct bp_sh5_pf_slot {
    const uint8_t *data;
    size_t len;
    bool active;
} bp_sh5_pf_slot;

typedef struct bp_sh5_pf_ctx {
    bp_sh5_pool *pool;
    bp_sh5_ctx *ctx;
    int n_bg;
    int nt;
    int n_slots;
    size_t row_bytes;
    size_t chunk_bytes;
    uint8_t *stage_buf;
    size_t stage_got;
    uint8_t *prev_row;
    bool has_prev;
    bp_sh5_pf_slot slots[32];
#ifdef KRIPTA_K31
    bool k31_on;            /* los tramos llegan por ticket (pfo.work_steal) */
    bp_k31_set k31;
    struct bp_k36_q *k36;   /* != NULL: los flush ceden el tramo a la cola */
    struct bp_g2_fus *g2;   /* G2_FUSION: != NULL, on_chunk/on_wave pintan (kripta_malla5_fusion_inflado.inc) */
#endif
} bp_sh5_pf_ctx;

#ifdef KRIPTA_K31 /* el perfil activa K31, K36 y G2_FUSION a la vez */
#include "patrones/kripta_malla5_cola_solape.inc"
#include "patrones/kripta_malla5_fusion_inflado.inc"
#endif

static int bp_sh5_pf_on_chunk(int tid, uint64_t global_off,
                              const uint8_t *data, size_t len, void *vctx) {
    (void)global_off;
    bp_sh5_pf_ctx *pc = (bp_sh5_pf_ctx *)vctx;
#ifdef KRIPTA_K31
    if (pc->g2) return bp_g2_fus_chunk(global_off, data, len, pc);
    if (pc->k31_on) return bp_k31_put(&pc->k31, global_off, data, len);
#endif
    if (tid < 0 || tid >= 32) return -1;
    pc->slots[tid].data = data;
    pc->slots[tid].len = len;
    pc->slots[tid].active = true;
    return 0;
}

static void bp_sh5_pf_flush_stage(bp_sh5_pf_ctx *pc) {
#ifdef KRIPTA_K36
    if (pc->k36) {
        bp_k36_flush_stage(pc, pc->k36);
        return;
    }
#endif
    size_t row_bytes = pc->row_bytes;
    int new_rows = (int)(pc->stage_got / row_bytes);
    if (new_rows <= 0) return;
    size_t used = (size_t)new_rows * row_bytes;
    size_t rem = pc->stage_got - used;

    uint8_t *cur_buf = pc->stage_buf;
    int cur_rows = 0;
    if (pc->has_prev) {
        memcpy(cur_buf, pc->prev_row, row_bytes);
        cur_rows = 1 + new_rows;
    } else {
        cur_buf += row_bytes;
        cur_rows = new_rows;
    }
    memcpy(pc->prev_row, cur_buf + (size_t)(cur_rows - 1) * row_bytes, row_bytes);
    pc->has_prev = true;

    bp_sh5_process_chunk(pc->pool, pc->ctx, cur_buf, cur_rows, pc->n_bg, pc->nt);

    if (rem > 0) {
        memmove(pc->stage_buf + row_bytes, pc->stage_buf + row_bytes + used, rem);
    }
    pc->stage_got = rem;
}

/* Añade un tramo del flujo a stage_buf; cada vez que se llenan chunk_bytes, se pintan. */
static inline void bp_sh5_pf_juntar(bp_sh5_pf_ctx *pc, const uint8_t *src, size_t rem) {
    while (rem > 0) {
        size_t space = pc->chunk_bytes - pc->stage_got;
        size_t take = rem < space ? rem : space;
        memcpy(pc->stage_buf + pc->row_bytes + pc->stage_got, src, take);
        pc->stage_got += take;
        src += take;
        rem -= take;
        if (pc->stage_got == pc->chunk_bytes) bp_sh5_pf_flush_stage(pc);
    }
}

#ifdef KRIPTA_K31
/* Como el resto de bp_sh5_pf_on_wave, con los tramos sellados y en orden de
 * global_off en vez de slots[tid]. */
static int bp_sh5_k31_on_wave(uint64_t total_out_so_far, bp_sh5_pf_ctx *pc) {
    int n = bp_k31_seal(&pc->k31, total_out_so_far);
    if (n < 0) return -1;
    for (int t = 0; t < n; t++) {
        bp_sh5_pf_juntar(pc, pc->k31.s[t].data, pc->k31.s[t].len);
    }
    if (pc->stage_got >= pc->row_bytes) {
        bp_sh5_pf_flush_stage(pc);
    }
    return 0;
}
#endif /* KRIPTA_K31 */

static int bp_sh5_pf_on_wave(uint64_t total_out_so_far, void *vctx) {
#ifdef KRIPTA_K31
    if (((bp_sh5_pf_ctx *)vctx)->g2) return bp_g2_fus_wave(total_out_so_far, (bp_sh5_pf_ctx *)vctx);
    if (((bp_sh5_pf_ctx *)vctx)->k31_on) {
        return bp_sh5_k31_on_wave(total_out_so_far, (bp_sh5_pf_ctx *)vctx);
    }
#endif
    (void)total_out_so_far;
    bp_sh5_pf_ctx *pc = (bp_sh5_pf_ctx *)vctx;
    for (int t = 0; t < pc->n_slots; t++) {
        if (!pc->slots[t].active) continue;
        pc->slots[t].active = false;
        bp_sh5_pf_juntar(pc, pc->slots[t].data, pc->slots[t].len);
    }
    if (pc->stage_got >= pc->row_bytes) {
        bp_sh5_pf_flush_stage(pc);
    }
    return 0;
}

static bool bp_malla5_no_rgb(const bp_cs_info *cs, bool has_func);
static bool bp_malla5_exacta(bp_doc *doc, bp_arena *arena, const bp_val *sh_stm, bp_mat ctm, const uint8_t *clip_mask,
                             float alpha, bp_blend_mode bm, bp_surface *surf, uint8_t *out_rgba8);

static int bp_render_shading_type5_impl(bp_doc *doc, bp_arena *arena, const bp_val *sh_stm,
                                        bp_mat ctm, const uint8_t *clip_mask,
                                        float alpha, bp_blend_mode bm, bp_surface *surf,
                                        uint8_t *out_rgba8, int num_threads) {
    if (!doc || !arena || !sh_stm || !surf || (!surf->rgba && !out_rgba8) || surf->w <= 0 || surf->h <= 0) {
        return -1;
    }

    bp_val *resolved = bp_resolve(doc, arena, (bp_val *)sh_stm);
    if (!resolved || resolved->type != BP_VAL_STREAM) return -1;
    bp_val *dict = resolved->u.stream.dict;
    if (!dict || dict->type != BP_VAL_DICT) return -1;

    int bpc = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "BitsPerCoordinate"), 0);
    int bpcomp = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "BitsPerComponent"), 0);
    int vpr = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "VerticesPerRow"), 0);
    if (vpr < 2) return -1;
    if (bpc != 1 && bpc != 2 && bpc != 4 && bpc != 8 && bpc != 12 && bpc != 16 && bpc != 24 && bpc != 32) {
        return -1;
    }
    if (bpcomp != 1 && bpcomp != 2 && bpcomp != 4 && bpcomp != 8 && bpcomp != 12 && bpcomp != 16) {
        return -1;
    }

    bp_cs_info cs;
    bp_cs_init(doc, arena, bp_dict_get_resolved(doc, arena, dict, "ColorSpace"), &cs);
    bp_func_por_pixel(cs.tint_fn);

    bp_sh_func_set fn;
    bool has_func = false;
    bp_val *fn_val = bp_dict_get_resolved(doc, arena, dict, "Function");
    if (fn_val) {
        if (!bp_sh_func_init(doc, arena, fn_val, &fn)) {
            bp_cs_destroy(&cs);
            return -1;
        }
        has_func = true;
    }

    if (bp_malla5_no_rgb(&cs, has_func) &&
        bp_malla5_exacta(doc, arena, resolved, ctm, clip_mask, alpha, bm, surf, out_rgba8)) {
        if (has_func) bp_sh_func_destroy(&fn);
        bp_cs_destroy(&cs);
        return 0;
    }

    int n_stream_comps = has_func ? 1 : cs.n_comps;
    if (n_stream_comps <= 0 || n_stream_comps > 8) {
        if (has_func) bp_sh_func_destroy(&fn);
        bp_cs_destroy(&cs);
        return -1;
    }

    double decode[20];
    for (int i = 0; i < 10; i++) {
        decode[2 * i] = 0.0;
        decode[2 * i + 1] = 1.0;
    }
    int dec_len = 0;
    bp_val *dec_val = bp_dict_get_resolved(doc, arena, dict, "Decode");
    if (dec_val) {
        bp_read_num_array(doc, arena, dec_val, decode, 4 + 2 * n_stream_comps, &dec_len);
    }

    size_t bits_per_vert = (size_t)(2 * bpc + n_stream_comps * bpcomp);
    size_t bytes_per_vert = (bits_per_vert + 7u) / 8u;
    if (bytes_per_vert == 0) {
        if (has_func) bp_sh_func_destroy(&fn);
        bp_cs_destroy(&cs);
        return -1;
    }

    double max_coord = (bpc == 32) ? 4294967295.0 : (double)((1ULL << bpc) - 1ULL);
    double max_comp = (double)((1ULL << bpcomp) - 1ULL);

    bp_sh5_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.bpc = bpc;
    ctx.bpcomp = bpcomp;
    ctx.vpr = vpr;
    ctx.n_stream_comps = n_stream_comps;
    ctx.bytes_per_vert = bytes_per_vert;
    ctx.ctm = ctm;
    ctx.xmin = decode[0];
    ctx.xmax = decode[1];
    ctx.ymin = decode[2];
    ctx.ymax = decode[3];
    ctx.x_scale = (ctx.xmax - ctx.xmin) / max_coord;
    ctx.y_scale = (ctx.ymax - ctx.ymin) / max_coord;
    ctx.m_ax = ctm.a * ctx.x_scale;
    ctx.m_cx = ctm.c * ctx.y_scale;
    ctx.m_ex = ctm.a * ctx.xmin + ctm.c * ctx.ymin + ctm.e;
    ctx.m_by = ctm.b * ctx.x_scale;
    ctx.m_dy = ctm.d * ctx.y_scale;
    ctx.m_fy = ctm.b * ctx.xmin + ctm.d * ctx.ymin + ctm.f;
    for (int k = 0; k < n_stream_comps; k++) {
        ctx.cmin[k] = decode[4 + 2 * k];
        ctx.c_scale[k] = (decode[4 + 2 * k + 1] - ctx.cmin[k]) / max_comp;
    }
    ctx.fast_rgb8 = (bpc == 16 && bpcomp == 8 && n_stream_comps == 3 && !has_func && cs.kind == BP_CS_RGB && !cs.cal.hay);
    if (ctx.fast_rgb8) {
        for (int i = 0; i < 256; i++) {
            ctx.lut0[i] = bp_clampf((float)(ctx.cmin[0] + (double)i * ctx.c_scale[0]), 0.0f, 1.0f);
            ctx.lut1[i] = bp_clampf((float)(ctx.cmin[1] + (double)i * ctx.c_scale[1]), 0.0f, 1.0f);
            ctx.lut2[i] = bp_clampf((float)(ctx.cmin[2] + (double)i * ctx.c_scale[2]), 0.0f, 1.0f);
        }
    }
    ctx.out_rgba8 = out_rgba8;
    ctx.direct_surf = (out_rgba8 != NULL) ||
                      (bm == BP_BM_NORMAL && !clip_mask && alpha >= 1.0f - 1e-6f && !surf->premul);
    ctx.has_func = has_func;
    ctx.fn = has_func ? &fn : NULL;
    ctx.cs = &cs;
    ctx.clip_mask = clip_mask;
    ctx.alpha = alpha;
    ctx.bm = bm;
    ctx.surf = surf;

    const size_t row_bytes = (size_t)vpr * bytes_per_vert;
    const bool use_streaming = (resolved->u.stream.data_len > 262144u) &&
                               bp_stream_is_pure_flate(doc, arena, dict);

    if (use_streaming) {
        bool tight_mem = (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 128u * 1024u * 1024u);
        size_t max_chunk_bytes = tight_mem ? (1u * 1024u * 1024u) : (6u * 1024u * 1024u);
        size_t max_verts_bytes = tight_mem ? (2u * 1024u * 1024u) : (20u * 1024u * 1024u);
        int chunk_rows = tight_mem ? 32 : 224;
        if (row_bytes > 0 && (size_t)chunk_rows * row_bytes > max_chunk_bytes) {
            chunk_rows = (int)(max_chunk_bytes / row_bytes);
            if (chunk_rows < 8) chunk_rows = 8;
        }
        /* Lo que ocupan dx, dy, r, g, b y las copias de dx y dy, sin los campos de G2_FIJO: el reparto en tramos no
         * depende de ellos. */
        size_t vert_stride = 5u * sizeof(float) + 2u * sizeof(float);
        if ((size_t)chunk_rows * (size_t)vpr * vert_stride > max_verts_bytes) {
            int max_r = (int)(max_verts_bytes / ((size_t)vpr * vert_stride));
            if (max_r < chunk_rows) chunk_rows = max_r;
            if (chunk_rows < 8) chunk_rows = 8;
        }
        int n_blks = (vpr - 1 + BP_SH5_BLK_W - 1) / BP_SH5_BLK_W;
        if (n_blks < 1) n_blks = 1;
        size_t chunk_bytes = (size_t)chunk_rows * row_bytes;
        size_t buf_bytes = (size_t)(chunk_rows + 1) * row_bytes;
        int ring_slots = (num_threads <= 1 || tight_mem) ? 1 : BP_SH5_RING_SLOTS;

        uint8_t *ring_mem = (uint8_t *)malloc((size_t)ring_slots * buf_bytes);
        uint8_t *prev_row = (uint8_t *)malloc(row_bytes);
        float *row_ymin = (float *)malloc((size_t)(chunk_rows + 1) * sizeof(float));
        float *row_ymax = (float *)malloc((size_t)(chunk_rows + 1) * sizeof(float));
        bp_mesh_vert *chunk_verts = (bp_mesh_vert *)malloc((size_t)(chunk_rows + 1) * (size_t)vpr * sizeof(bp_mesh_vert));
        float *chunk_dx = (float *)malloc((size_t)(chunk_rows + 1) * (size_t)vpr * sizeof(float));
        float *chunk_dy = (float *)malloc((size_t)(chunk_rows + 1) * (size_t)vpr * sizeof(float));
        float *blk_ymin = (float *)malloc((size_t)(chunk_rows + 1) * (size_t)n_blks * sizeof(float));
        float *blk_ymax = (float *)malloc((size_t)(chunk_rows + 1) * (size_t)n_blks * sizeof(float));
        float *blk_xmin = (float *)malloc((size_t)(chunk_rows + 1) * (size_t)n_blks * sizeof(float));
        float *blk_xmax = (float *)malloc((size_t)(chunk_rows + 1) * (size_t)n_blks * sizeof(float));
        bp_flate_stream *fs = bp_flate_stream_open(doc, resolved->u.stream.data_off, resolved->u.stream.data_len);

        if (ring_mem && prev_row && row_ymin && row_ymax && chunk_verts && chunk_dx && chunk_dy &&
            blk_ymin && blk_ymax && blk_xmin && blk_xmax && fs) {
            ctx.row_ymin = row_ymin;
            ctx.row_ymax = row_ymax;
            ctx.chunk_verts = chunk_verts;
            ctx.chunk_dx = chunk_dx;
            ctx.chunk_dy = chunk_dy;
            ctx.blk_ymin = blk_ymin;
            ctx.blk_ymax = blk_ymax;
            ctx.blk_xmin = blk_xmin;
            ctx.blk_xmax = blk_xmax;
            ctx.n_blks = n_blks;

            int nt = num_threads > 0 ? num_threads : 1;
            if (nt > surf->h) nt = surf->h;
            if (nt > 64) nt = 64;

            bp_sh5_pool pool;
            memset(&pool, 0, sizeof(pool));
            pthread_mutex_init(&pool.mu, NULL);
            pthread_cond_init(&pool.cv_start, NULL);
            pthread_cond_init(&pool.cv_done, NULL);
            pool.n_workers = nt;
            pool.ctx = &ctx;

            bp_sh5_pool_slot slots[64];
            bool pool_ok = true;
            for (int t = 0; t < nt; t++) {
                pool.band_y0[t] = (surf->h * t) / nt;
                pool.band_y1[t] = (surf->h * (t + 1)) / nt;
                if (!ctx.direct_surf) {
                    size_t bh = (size_t)(pool.band_y1[t] - pool.band_y0[t]);
                    pool.band_rgba[t] = (float *)calloc(bh * (size_t)surf->w * 4u, sizeof(float));
                    if (!pool.band_rgba[t]) pool_ok = false;
                }
                slots[t].pool = &pool;
                slots[t].tid = t;
            }

            if (pool_ok) {
                for (int t = 1; t < nt; t++) {
                    if (bp_pthread_create_small(&pool.threads[t], bp_sh5_pool_worker, &slots[t]) == 0) {
                        pool.thread_ok[t] = true;
                    }
                }

                int n_bg_total = 0;
                for (int t = 1; t < nt; t++) {
                    if (pool.thread_ok[t]) n_bg_total++;
                }

                bool done_pf = false;
                if (!tight_mem && nt >= 4 && resolved->u.stream.data_len >= 4u * 1024u * 1024u) {
                    int pf_nt = nt > 16 ? 16 : nt;
                    bp_sh5_pf_ctx pc;
                    memset(&pc, 0, sizeof(pc));
                    pc.pool = &pool;
                    pc.ctx = &ctx;
                    pc.n_bg = n_bg_total;
                    pc.nt = nt;
                    pc.n_slots = pf_nt;
                    pc.row_bytes = row_bytes;
                    pc.chunk_bytes = chunk_bytes;
                    pc.stage_buf = ring_mem; /* reuse first slot buffer of size (chunk_rows + 1) * row_bytes */
                    pc.prev_row = prev_row;

                    bp_par_flate_opts pfo;
                    memset(&pfo, 0, sizeof(pfo));
                    if (doc->owns_mmap && doc->fd >= 0) {
                        pfo.use_pread = true;
                        pfo.fd = doc->fd;
                        pfo.file_off = resolved->u.stream.data_off;
                    } else {
                        pfo.src = doc->data + resolved->u.stream.data_off;
                    }
                    pfo.src_len = resolved->u.stream.data_len;
                    pfo.num_threads = pf_nt;
                    pfo.chunk_comp_bytes = (doc->mem_budget_bytes >= 512u * 1024u * 1024u) ? (512u * 1024u) : (256u * 1024u);
                    pfo.on_chunk = bp_sh5_pf_on_chunk;
                    pfo.on_wave = bp_sh5_pf_on_wave;
                    pfo.ctx = &pc;
#ifdef KRIPTA_K31
                    /* Varios tramos por hilo y ola. Con on_wave, work_steal
                     * habilita también los carriles dobles de K4. Si
                     * bp_par_flate decide no usarlo (menos de 4 hilos), los
                     * tickets valen igual, con un tramo por hilo. */
                    bp_k31_init(&pc.k31);
                    pc.k31_on = true;
                    pfo.work_steal = true;

                    uint64_t pf_tot = 0;
                    /* G2_FUSION: si arranca, los tramos se pintan en on_chunk/on_wave y K36 no se usa. */
                    bp_g2_fus g2fus;
                    ctx.g4_veto = bp_dict_get_resolved(doc, arena, dict, "BBox") != NULL ||
                                  bp_dict_get_resolved(doc, arena, dict, "Background") != NULL;
                    if (bp_g2_fus_abrir(&g2fus, &pool, &ctx, n_bg_total, nt, row_bytes,
                                        doc->mem_budget_bytes > 0 ? doc->mem_budget_bytes / 4u : SIZE_MAX)) pc.g2 = &g2fus;
                    /* K36: el consumidor es un hilo nuevo, que coordina el
                     * pool del ráster (tid 0); este queda como productor
                     * (on_wave). Si no se puede crear, pc.k36 queda NULL y
                     * cada tramo se pinta en on_wave. */
                    bp_k36_q k36q;
                    pthread_t k36_th;
                    if (!pc.g2 && bp_k36_start(&k36q, &k36_th, ring_mem, buf_bytes, ring_slots,
                                     &pool, &ctx, n_bg_total, nt)) {
                        pc.k36 = &k36q;
                    }

                    int k31_rc = bp_par_flate_run(&pfo, &pf_tot);
                    if (pc.g2) { /* drena los trabajos y, si todo ha ido bien, vuelca el búfer a la superficie */
                        k31_rc = bp_g2_fus_cerrar(pc.g2, k31_rc);
                        pc.g2 = NULL;
                    }
                    /* on_wave ya ha comprobado en cada ola que no falta ningún tramo. */
                    if (k31_rc == 0) {
                        if (pc.stage_got >= row_bytes) bp_sh5_pf_flush_stage(&pc);
                        done_pf = true;
                    }
                    /* Se drena siempre, también si ha fallado: tras el join,
                     * pool, ctx y ring_mem vuelven a ser exclusivos de este
                     * hilo, y la vía serie (!done_pf) los reutiliza. */
                    if (pc.k36) {
                        bp_k36_finish(&k36q, k36_th);
                        pc.k36 = NULL;
                    }
#else
                    uint64_t pf_tot = 0;
                    if (bp_par_flate_run(&pfo, &pf_tot) == 0) {
                        if (pc.stage_got >= row_bytes) bp_sh5_pf_flush_stage(&pc);
                        done_pf = true;
                    }
#endif
                }

                if (!done_pf) {
                    bp_sh5_ring rg;
                    memset(&rg, 0, sizeof(rg));
                    pthread_mutex_init(&rg.mu, NULL);
                    pthread_cond_init(&rg.cv_data, NULL);
                    pthread_cond_init(&rg.cv_space, NULL);
                    rg.fs = fs;
                    rg.row_bytes = row_bytes;
                    rg.chunk_bytes = chunk_bytes;
                    for (int s = 0; s < ring_slots; s++) {
                        rg.slots[s] = ring_mem + (size_t)s * buf_bytes;
                    }

                    pthread_t prod_th;
                    bool prod_ok = false;
                    if (ring_slots >= 2) {
                        prod_ok = (bp_pthread_create_small(&prod_th, bp_sh5_ring_prod, &rg) == 0);
                    }

                    bool has_prev = false;
                    bool sync_eof = false;
                    for (;;) {
                        int slot = 0;
                        size_t got = 0;
                        if (prod_ok) {
                            pthread_mutex_lock(&rg.mu);
                            while (rg.count == 0 && !rg.prod_done) {
                                pthread_cond_wait(&rg.cv_data, &rg.mu);
                            }
                            if (rg.count == 0 && rg.prod_done) {
                                pthread_mutex_unlock(&rg.mu);
                                break;
                            }
                            slot = rg.head;
                            got = rg.got[slot];
                            pthread_mutex_unlock(&rg.mu);
                        } else {
                            if (sync_eof) break;
                            uint8_t *dst = rg.slots[0] + row_bytes;
                            while (got < chunk_bytes && !sync_eof) {
                                bool eof = false;
                                int64_t r = bp_flate_stream_read(fs, dst + got, chunk_bytes - got, &eof);
                                if (r > 0) got += (size_t)r;
                                if (eof || r <= 0) { sync_eof = true; break; }
                            }
                            if (got < row_bytes) break;
                        }

                        int new_rows = (int)(got / row_bytes);
                        uint8_t *cur_buf = rg.slots[slot];
                        int cur_rows = 0;
                        if (has_prev) {
                            memcpy(cur_buf, prev_row, row_bytes);
                            cur_rows = 1 + new_rows;
                        } else {
                            cur_buf += row_bytes;
                            cur_rows = new_rows;
                        }

                        if (cur_rows >= 1) {
                            memcpy(prev_row, cur_buf + (size_t)(cur_rows - 1) * row_bytes, row_bytes);
                            has_prev = true;
                        }

                        bp_sh5_process_chunk(&pool, &ctx, cur_buf, cur_rows, n_bg_total, nt);

                        if (prod_ok) {
                            pthread_mutex_lock(&rg.mu);
                            rg.head = (slot + 1) % BP_SH5_RING_SLOTS;
                            rg.count--;
                            pthread_cond_signal(&rg.cv_space);
                            pthread_mutex_unlock(&rg.mu);
                        }
                    }

                    pthread_mutex_lock(&rg.mu);
                    rg.stop = true;
                    pthread_cond_signal(&rg.cv_space);
                    pthread_mutex_unlock(&rg.mu);
                    if (prod_ok) pthread_join(prod_th, NULL);
                    pthread_cond_destroy(&rg.cv_space);
                    pthread_cond_destroy(&rg.cv_data);
                    pthread_mutex_destroy(&rg.mu);
                }

                if (!ctx.direct_surf) {
                    for (int t = 0; t < nt; t++) {
                        bp_sh5_composite_band(&ctx, pool.band_y0[t], pool.band_y1[t], pool.band_rgba[t]);
                    }
                }
            }

            pthread_mutex_lock(&pool.mu);
            pool.stop = true;
            pthread_cond_broadcast(&pool.cv_start);
            pthread_mutex_unlock(&pool.mu);
            for (int t = 1; t < nt; t++) {
                if (pool.thread_ok[t]) pthread_join(pool.threads[t], NULL);
            }
            for (int t = 0; t < nt; t++) {
                free(pool.row0[t]);
                free(pool.row1[t]);
                free(pool.band_rgba[t]);
                for (int jb = 0; jb < BP_SH5_MAX_BINS; jb++) {
                    free(pool.bins[t][jb].items);
                }
            }
            pthread_cond_destroy(&pool.cv_done);
            pthread_cond_destroy(&pool.cv_start);
            pthread_mutex_destroy(&pool.mu);

            bp_flate_stream_close(fs);
            free(blk_xmin);
            free(blk_xmax);
            free(blk_ymin);
            free(blk_ymax);
            free(chunk_dx);
            free(chunk_dy);
            free(chunk_verts);
            free(row_ymin);
            free(row_ymax);
            free(prev_row);
            free(ring_mem);
            if (has_func) bp_sh_func_destroy(&fn);
            bp_cs_destroy(&cs);
            return 0;
        }

        if (fs) bp_flate_stream_close(fs);
        free(blk_xmin);
        free(blk_xmax);
        free(blk_ymin);
        free(blk_ymax);
        free(chunk_dx);
        free(chunk_dy);
        free(chunk_verts);
        free(row_ymin);
        free(row_ymax);
        free(prev_row);
        free(ring_mem);
        ctx.row_ymin = NULL;
        ctx.row_ymax = NULL;
        ctx.chunk_verts = NULL;
        ctx.chunk_dx = NULL;
        ctx.chunk_dy = NULL;
        ctx.blk_ymin = NULL;
        ctx.blk_ymax = NULL;
        ctx.blk_xmin = NULL;
        ctx.blk_xmax = NULL;
    }

    size_t stm_len = 0;
    uint8_t *stm_data = bp_decode_stream(doc, arena, resolved, &stm_len);
    if (!stm_data) {
        if (has_func) bp_sh_func_destroy(&fn);
        bp_cs_destroy(&cs);
        return -1;
    }

    bp_cupo.trabajo += (int64_t)stm_len + (int64_t)surf->w * (int64_t)surf->h;
    size_t total_verts = stm_len / bytes_per_vert;
    int nrows = (int)(total_verts / (size_t)vpr);
    if (nrows < 2) {
        free(stm_data);
        if (has_func) bp_sh_func_destroy(&fn);
        bp_cs_destroy(&cs);
        return 0;
    }

    float *row_ymin = (float *)malloc((size_t)nrows * sizeof(float));
    float *row_ymax = (float *)malloc((size_t)nrows * sizeof(float));
    if (!row_ymin || !row_ymax) {
        free(row_ymin);
        free(row_ymax);
        free(stm_data);
        if (has_func) bp_sh_func_destroy(&fn);
        bp_cs_destroy(&cs);
        return -1;
    }

    ctx.stm_data = stm_data;
    ctx.stm_len = stm_len;
    ctx.nrows = nrows;
    ctx.row_ymin = row_ymin;
    ctx.row_ymax = row_ymax;

    int nt = num_threads > 0 ? num_threads : 1;
    if ((size_t)surf->w * (size_t)surf->h < 16384u && total_verts < 1024u) nt = 1;
    if (nt > 64) nt = 64;

    /* Precompute row_ymin / row_ymax once across threads so raster bands skip non-overlapping rows */
    int bnt = nt;
    if (bnt > nrows) bnt = nrows;
    if (total_verts < 4096u) bnt = 1;
    if (bnt <= 1) {
        bp_sh5_bounds_job bj = {&ctx, 0, nrows};
        bp_sh5_bounds_worker(&bj);
    } else {
        bp_sh5_bounds_job bjobs[64];
        pthread_t bthreads[64];
        bool bthread_ok[64];
        memset(bthread_ok, 0, sizeof(bthread_ok));
        for (int t = 0; t < bnt; t++) {
            bjobs[t].ctx = &ctx;
            bjobs[t].r0 = (nrows * t) / bnt;
            bjobs[t].r1 = (nrows * (t + 1)) / bnt;
        }
#if defined(KRIPTA_V4P)
        /* V4P: mismas tareas y partición, en el grupo persistente. */
        bp_v4_lanzar(bp_sh5_bounds_worker, bjobs, sizeof(bjobs[0]), bnt);
        (void)bthreads;
        (void)bthread_ok;
#else
        for (int t = 1; t < bnt; t++) {
            if (bp_hilo_crear(&bthreads[t], NULL, bp_sh5_bounds_worker, &bjobs[t]) == 0) {
                bthread_ok[t] = true;
            } else {
                bp_sh5_bounds_worker(&bjobs[t]);
            }
        }
        bp_sh5_bounds_worker(&bjobs[0]);
        for (int t = 1; t < bnt; t++) {
            if (bthread_ok[t]) pthread_join(bthreads[t], NULL);
        }
#endif
    }

    if (nt > surf->h) nt = surf->h;
    if (nt <= 1) {
        bp_sh5_job job = {&ctx, 0, 0, surf->h};
        bp_sh5_worker(&job);
    } else {
        bp_sh5_job jobs[64];
        pthread_t threads[64];
        bool thread_ok[64];
        memset(thread_ok, 0, sizeof(thread_ok));
        for (int t = 0; t < nt; t++) {
            jobs[t].ctx = &ctx;
            jobs[t].tid = t;
            jobs[t].band_y0 = (surf->h * t) / nt;
            jobs[t].band_y1 = (surf->h * (t + 1)) / nt;
        }
#if defined(KRIPTA_V4P)
        /* V4P: mismas tareas y partición, en el grupo persistente. */
        bp_v4_lanzar(bp_sh5_worker, jobs, sizeof(jobs[0]), nt);
        (void)threads;
        (void)thread_ok;
#else
        for (int t = 1; t < nt; t++) {
            if (bp_hilo_crear(&threads[t], NULL, bp_sh5_worker, &jobs[t]) == 0) {
                thread_ok[t] = true;
            } else {
                bp_sh5_worker(&jobs[t]);
            }
        }
        bp_sh5_worker(&jobs[0]);
        for (int t = 1; t < nt; t++) {
            if (thread_ok[t]) pthread_join(threads[t], NULL);
        }
#endif
    }

    free(row_ymin);
    free(row_ymax);
    free(stm_data);
    if (has_func) bp_sh_func_destroy(&fn);
    bp_cs_destroy(&cs);
    return 0;
}

int bp_render_shading_type5(bp_doc *doc, bp_arena *arena, const bp_val *sh_stm,
                            bp_mat ctm, const uint8_t *clip_mask,
                            float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads) {
    return bp_render_shading_type5_impl(doc, arena, sh_stm, ctm, clip_mask, alpha, bm, surf, NULL, num_threads);
}

int bp_render_shading_type5_rgba8(bp_doc *doc, bp_arena *arena, const bp_val *sh_stm,
                                  bp_mat ctm, int w, int h, uint8_t *out_rgba8, int num_threads) {
    bp_surface dummy = {w, h, NULL, false, NULL, 0.0f};
    return bp_render_shading_type5_impl(doc, arena, sh_stm, ctm, NULL, 1.0f, BP_BM_NORMAL, &dummy, out_rgba8, num_threads);
}

/* ==================== 3. Tiling Pattern Renderer (DAG + Mean + 4x4 SS) ==================== */

typedef enum bp_pat_op_kind {
    BP_PAT_OP_RECT_FILL = 0,
    BP_PAT_OP_RECT_PAT,
    BP_PAT_OP_RECT_STROKE,
    BP_PAT_OP_POLY_FILL,
    BP_PAT_OP_POLY_PAT,
    BP_PAT_OP_POLY_STROKE
} bp_pat_op_kind;

typedef struct bp_pat_subpath {
    int start;
    int count;
    bool closed;
} bp_pat_subpath;

typedef struct bp_pat_node bp_pat_node;

/* Una curva de un path: sus puntos de control y los n puntos que la aplanan, desde p0 (sin el primero). */
typedef struct bp_pat_curva {
    bp_pt c[4];
    int p0, n;
} bp_pat_curva;

typedef struct bp_pat_op {
    bp_pat_op_kind kind;
    int igual;                 /* la siguiente figura con el mismo child, o -1 (bp_pat_iguales) */
    uint64_t bit;              /* el de child, si tiene huecos, entre los de la celda, o BP_PAT_SUELTO; 0, las demás figuras */
    int abajo;                 /* la figura anterior sin bit, o -1 */
    double x0, y0, x1, y1;     /* Outer bbox (for RECT_STROKE: [xmin-hw, ymin-hw, xmax+hw, ymax+hw]) */
    double ix0, iy0, ix1, iy1; /* Inner hole for RECT_STROKE: [xmin+hw, ymin+hw, xmax-hw, ymax-hw] */
    double hw;                 /* Half line width for strokes */
    float rgb[3];
    const bp_pat_node *child;
    bool con_vista;            /* vista: la media de lo que se ve de child en esta figura, si no es la suya (kripta_patron_vista.inc) */
    float vista[4];
    bp_pt *pts;
    int n_pts;
    bp_pat_subpath *subs;
    int n_subs;
    const bp_pat_curva *curvas; /* para aplanarlas mejor en una celda grande (kripta_patron_curvas.inc) */
    int n_curvas;
    bool even_odd;
    /* Relleno de polígono: sus aristas (x0, y0, x1, y1) por franjas horizontales de [ay0, ay1]
     * (bp_pat_poly_franjas); la franja k tiene las aristas [franja[k], franja[k + 1]). */
    const double *aristas;
    const int *franja;
    int n_franjas;
    double ay0, ay1, inv_alto;
} bp_pat_op;

#define BP_PA_LIGEROS 6
/* Celdas que se miran como mucho en cada punto cuando se pisan: el producto de las de todos los patrones encadenados, que
 * es lo que crece con los niveles. Con más, el patrón va por kripta_patron_mosaico.inc, que pinta cada celda una vez y
 * guarda el resultado: ahí los niveles se suman. Son cinco por eje, las que se miraban antes de pintarlas enteras. Con
 * menos tope, muchos rellenos pequeños de una celda grande la repintarían cada vez y agotarían el presupuesto de pintura. */
#define BP_PAT_PISADAS 25.0
/* Figuras y lados que se miran en cada muestra. Con más, y aun con la rejilla (kripta_patron_rejilla.inc), el patrón va
 * también por kripta_patron_mosaico.inc, que pinta la celda una vez. No depende del relleno ni de lo que se pinta de él: una
 * tesela o una banda tienen que decidir lo mismo que la página. */
#define BP_PAT_MUCHO 1000.0
/* Nodos que recorre una muestra, de media en la celda, sin contar los de bajar una vez hasta el fondo y volver, que cuesta lo mismo que
 * leerlos. Con más, sale mejor pintar la celda una vez. */
#define BP_PAT_VISITAS 64.0
#define BP_PAT_COTA 256     /* con más, no hace falta saber cuántos podrían ser como mucho */
#define BP_PAT_FONDO 16384  /* los que recorre una muestra; en los que le queden por ver, la media de cada uno */
#define BP_PAT_PAREJAS 512
#define BP_PAT_IGUALES 64   /* figuras del mismo hijo que se miran en un punto, y entre las que se buscan repetidas */
#define BP_PAT_SUELTO ((uint64_t)1 << 63) /* no hay bit para tantos hijos: si ya se ha visto se mira en sus otras figuras */
#define BP_PAT_LEJOS 1e6    /* y a cuántos puede estar del origen de su /BBox */

struct bp_pat_node {
    int obj_num;
    double bx0, by0, bx1, by1;
    double xstep, ystep;
    double inv_xstep, inv_ystep;
    double cell_x1, cell_y1;
    double tx0, ty0, tx1, ty1; /* si las celdas se pisan (!ops_within_cell), lo que pinta una, dentro de su /BBox */
    double pisadas; /* celdas en las que cae un punto, de media: las suyas por las del hijo que más tenga */
    double peso;    /* figuras y lados que se miran en un punto, a lo más: los suyos y los del hijo que más tenga */
    int hondo;      /* niveles, con el suyo */
    uint64_t bits;  /* los de sus figuras */
    bool llano;     /* ni en él ni en los de dentro hay un hijo con huecos en dos figuras, y una muestra visita pocos */
    int marca, ultima; /* al leer la celda que lo usa: la vuelta en la que se ha visto, y la figura (bp_pat_marcar) */
    int visitas;    /* nodos que puede recorrer una muestra, contando cada uso de un hijo y a él, hasta BP_PAT_COTA */
    bool vario;     /* no se ve igual en toda la celda */
    bool hijos_varios; /* algún hijo suyo es vario */
    bool tosca;     /* su media, sin mirar qué se ve de sus hijos: bp_pat_medias dirá si hace falta */
    bool hay_toscas; /* él o alguno de los de dentro */
    int *pv_queda;  /* trabajo que le queda al relleno para kripta_patron_vista.inc, o NULL */
    const struct bp_pat_rej *rej; /* qué figuras hay cerca de un punto (kripta_patron_rejilla.inc), o NULL */
    double cutoff_pstep;
    bp_mat matrix;
    bp_mat inv_matrix;
    bool has_inv;
    bp_pat_op *ops;
    int n_ops;
    int cap_ops;
    bool all_rects;
    bool ops_within_cell;
    bool has_transparency;
    float mean_rgb[3];
    float mean_a;
    bool sin_media; /* mean_* y has_transparency, por calcular (bp_pat_vale) */
    bool computing;
    /* Media exacta por área (kripta_patron_media_area.inc): árbol de cortes de la celda y su media premultiplicada. */
    bool pa_ok;
    const struct bp_pa_kd *pa;
    int n_pa;
    float pa_media[4];
    const struct bp_pa_rejilla *pa_rejilla;
    struct bp_pz_celda *pa_piezas; /* lo que no son rectángulos (kripta_patron_piezas.inc), o NULL */
    const bp_pat_node **pa_hijos; /* los patrones hijos, sin repetir */
    int n_pa_hijos;
    bp_arena *pa_arena;
    struct bp_pz_moldes *pa_moldes; /* las celdas ya partidas del relleno (kripta_patron_moldes.inc), o NULL */
    bp_pat_node *pa_ligero[BP_PA_LIGEROS]; /* con menos vértices, para verlo pequeño (kripta_patron_ligero.inc) */
    bool pa_mirado[BP_PA_LIGEROS];
    bp_pat_node *fino;         /* con las curvas aplanadas fino_k veces mejor, o NULL */
    int fino_k;
    bool incoloro;             /* PaintType 2: la celda se pinta con color[] */
    float color[3];
};

typedef struct bp_pat_cache {
    bp_pat_node **nodes;
    int len;
    int cap;
    struct bp_pz_moldes *moldes;
    int *pv_queda;
    int vuelta;       /* de bp_pat_marcar */
    int formularios;  /* formularios leídos dentro de las celdas */
    bool rechazado;   /* alguna celda pinta algo que el árbol no representa: el patrón va por kripta_patron_mosaico.inc */
    bool falta;       /* faltó memoria al leer alguna: si se rechaza, puede ser por eso, y no se recuerda */
} bp_pat_cache;

/* Lo que puede ocupar el árbol de un mosaico. Un formulario citado miles de veces en la celda, o un patrón sin color que se usa con miles
 * de colores, lo multiplican; con más, el patrón va por kripta_patron_mosaico.inc, que pinta la celda una vez. */
#define BP_PAT_ARBOL_MAX ((size_t)64 << 20)

/* ¿Es de este patrón, y no de quien lo usa ni de la memoria que había, el motivo de que el árbol no lo represente? */
static bool bp_pat_culpa(const bp_pat_cache *c, const bp_arena *arena, int depth);

static bp_pat_node *bp_pat_cache_find(const bp_pat_cache *c, int obj_num, const float color[3]) {
    if (obj_num <= 0) return NULL;
    for (int i = 0; i < c->len; i++) {
        const bp_pat_node *n = c->nodes[i];
        if (n->obj_num == obj_num && (!n->incoloro || memcmp(n->color, color, sizeof(n->color)) == 0)) return c->nodes[i];
    }
    return NULL;
}

static void bp_pat_cache_add(bp_pat_cache *c, bp_arena *arena, bp_pat_node *n) {
    if (n->obj_num <= 0) return;
    if (c->len >= c->cap) {
        int new_cap = c->cap ? c->cap * 2 : 32;
        bp_pat_node **arr = (bp_pat_node **)bp_arena_alloc(arena, (size_t)new_cap * sizeof(bp_pat_node *));
        if (!arr) return;
        if (c->nodes && c->len > 0) memcpy(arr, c->nodes, (size_t)c->len * sizeof(bp_pat_node *));
        c->nodes = arr;
        c->cap = new_cap;
    }
    c->nodes[c->len++] = n;
}

static void bp_pat_node_push_op(bp_pat_node *node, bp_arena *arena, const bp_pat_op *op) {
    if (node->n_ops >= node->cap_ops) {
        int new_cap = node->cap_ops ? node->cap_ops * 2 : 16;
        bp_pat_op *arr = (bp_pat_op *)bp_arena_alloc(arena, (size_t)new_cap * sizeof(bp_pat_op));
        if (!arr) return;
        if (node->ops && node->n_ops > 0) memcpy(arr, node->ops, (size_t)node->n_ops * sizeof(bp_pat_op));
        node->ops = arr;
        node->cap_ops = new_cap;
    }
    node->ops[node->n_ops++] = *op;
}

/* Lightweight path accumulator for pattern content streams */
typedef struct bp_pat_path {
    bp_pt *pts;
    int pt_len, pt_cap;
    bp_pat_subpath *subs;
    int sub_len, sub_cap;
    bp_pat_curva *curvas;
    int cur_len, cur_cap;
    double cur_x, cur_y;
    bool has_cur;
    bool falta; /* le falta algo por memoria */
} bp_pat_path;

static void bp_pp_free(bp_pat_path *p) {
    free(p->pts);
    free(p->subs);
    free(p->curvas);
    memset(p, 0, sizeof(*p));
}

static void bp_pp_reset(bp_pat_path *p) {
    p->pt_len = 0;
    p->sub_len = 0;
    p->cur_len = 0;
    p->has_cur = false;
}

static void bp_pp_add_pt(bp_pat_path *p, double x, double y) {
    if (p->sub_len == 0) return;
    if (p->pt_len >= p->pt_cap) {
        int nc = p->pt_cap ? p->pt_cap * 2 : 64;
        bp_pt *np = (bp_pt *)realloc(p->pts, (size_t)nc * sizeof(bp_pt));
        if (!np) {
            p->falta = true;
            return;
        }
        p->pts = np;
        p->pt_cap = nc;
    }
    p->pts[p->pt_len].x = x;
    p->pts[p->pt_len].y = y;
    p->pt_len++;
    p->subs[p->sub_len - 1].count++;
}

static void bp_pp_move(bp_pat_path *p, double x, double y) {
    if (p->sub_len >= p->sub_cap) {
        int nc = p->sub_cap ? p->sub_cap * 2 : 16;
        bp_pat_subpath *ns = (bp_pat_subpath *)realloc(p->subs, (size_t)nc * sizeof(bp_pat_subpath));
        if (!ns) {
            p->falta = true;
            return;
        }
        p->subs = ns;
        p->sub_cap = nc;
    }
    bp_pat_subpath *s = &p->subs[p->sub_len++];
    s->start = p->pt_len;
    s->count = 0;
    s->closed = false;
    bp_pp_add_pt(p, x, y);
    p->cur_x = x;
    p->cur_y = y;
    p->has_cur = true;
}

static void bp_pp_line(bp_pat_path *p, double x, double y) {
    if (!p->has_cur) {
        bp_pp_move(p, x, y);
        return;
    }
    bp_pp_add_pt(p, x, y);
    p->cur_x = x;
    p->cur_y = y;
}

static void bp_pp_cubic_rec(bp_pat_path *p, double x0, double y0,
                            double x1, double y1, double x2, double y2,
                            double x3, double y3, double tol2, int depth) {
    double dx = x3 - x0, dy = y3 - y0;
    double d2 = fabs((x1 - x3) * dy - (y1 - y3) * dx);
    double d3 = fabs((x2 - x3) * dy - (y2 - y3) * dx);
    double len2 = dx * dx + dy * dy;
    if (depth >= 8 || ((d2 + d3) * (d2 + d3) <= tol2 * (len2 + 1e-12))) {
        bp_pp_line(p, x3, y3);
        return;
    }
    double x01 = 0.5 * (x0 + x1), y01 = 0.5 * (y0 + y1);
    double x12 = 0.5 * (x1 + x2), y12 = 0.5 * (y1 + y2);
    double x23 = 0.5 * (x2 + x3), y23 = 0.5 * (y2 + y3);
    double x012 = 0.5 * (x01 + x12), y012 = 0.5 * (y01 + y12);
    double x123 = 0.5 * (x12 + x23), y123 = 0.5 * (y12 + y23);
    double x0123 = 0.5 * (x012 + x123), y0123 = 0.5 * (y012 + y123);
    bp_pp_cubic_rec(p, x0, y0, x01, y01, x012, y012, x0123, y0123, tol2, depth + 1);
    bp_pp_cubic_rec(p, x0123, y0123, x123, y123, x23, y23, x3, y3, tol2, depth + 1);
}

#define BP_PAT_TOL 1e-3  /* lo que se separan, a lo más, la curva y su cuerda al leer una celda, en pasos */

/* Curva desde el punto actual, aplanada para una celda de ese paso. */
static void bp_pp_curva(bp_pat_path *p, double paso, double x1, double y1, double x2, double y2, double x3, double y3) {
    const double tol = BP_PAT_TOL * paso;
    const bp_pat_curva c = {{{p->cur_x, p->cur_y}, {x1, y1}, {x2, y2}, {x3, y3}}, p->pt_len, 0};
    bp_pp_cubic_rec(p, p->cur_x, p->cur_y, x1, y1, x2, y2, x3, y3, tol * tol, 0);
    if (p->cur_len >= p->cur_cap) {
        const int nc = p->cur_cap ? p->cur_cap * 2 : 16;
        bp_pat_curva *n = (bp_pat_curva *)realloc(p->curvas, (size_t)nc * sizeof(*n));
        if (!n) return; /* se queda como está */
        p->curvas = n;
        p->cur_cap = nc;
    }
    p->curvas[p->cur_len] = c;
    p->curvas[p->cur_len++].n = p->pt_len - c.p0;
}

static void bp_pp_close(bp_pat_path *p) {
    if (p->sub_len == 0) return;
    bp_pat_subpath *s = &p->subs[p->sub_len - 1];
    s->closed = true;
    if (s->count > 0) {
        p->cur_x = p->pts[s->start].x;
        p->cur_y = p->pts[s->start].y;
    }
}

/* x y w h re */
static void bp_pp_rect(bp_pat_path *p, bp_mat ctm, double x, double y, double w, double h) {
    double px, py;
    bp_mat_apply(ctm, x, y, &px, &py);
    bp_pp_move(p, px, py);
    bp_mat_apply(ctm, x + w, y, &px, &py);
    bp_pp_line(p, px, py);
    bp_mat_apply(ctm, x + w, y + h, &px, &py);
    bp_pp_line(p, px, py);
    bp_mat_apply(ctm, x, y + h, &px, &py);
    bp_pp_line(p, px, py);
    bp_pp_close(p);
}

static bool bp_detect_axis_rect(const bp_pt *pts, int count, bool closed,
                                double *rx0, double *ry0, double *rx1, double *ry1) {
    if (!closed || count < 4 || count > 5) return false;
    if (count == 5) {
        double dx = pts[4].x - pts[0].x;
        double dy = pts[4].y - pts[0].y;
        double span = fabs(pts[2].x - pts[0].x) + fabs(pts[2].y - pts[0].y) + 1.0;
        if (fabs(dx) > 1e-6 * span || fabs(dy) > 1e-6 * span) return false;
        count = 4;
    }

    double xmin = pts[0].x, xmax = pts[0].x;
    double ymin = pts[0].y, ymax = pts[0].y;
    for (int i = 1; i < 4; i++) {
        if (pts[i].x < xmin) xmin = pts[i].x;
        if (pts[i].x > xmax) xmax = pts[i].x;
        if (pts[i].y < ymin) ymin = pts[i].y;
        if (pts[i].y > ymax) ymax = pts[i].y;
    }
    double sx = xmax - xmin, sy = ymax - ymin;
    if (sx <= 0.0 || sy <= 0.0) return false;
    double tol = 1e-6 * (sx > sy ? sx : sy);

    int prev_orient = -1; /* 0=H, 1=V */
    for (int i = 0; i < 4; i++) {
        int j = (i + 1) & 3;
        double dx = fabs(pts[j].x - pts[i].x);
        double dy = fabs(pts[j].y - pts[i].y);
        int orient;
        if (dy <= tol && dx > tol) orient = 0;
        else if (dx <= tol && dy > tol) orient = 1;
        else return false;
        if (prev_orient == orient) return false;
        prev_orient = orient;
    }

    *rx0 = xmin;
    *ry0 = ymin;
    *rx1 = xmax;
    *ry1 = ymax;
    return true;
}

/* Content stream token types */
typedef enum bp_tok_kind {
    BP_TOK_EOF = 0,
    BP_TOK_NUM,
    BP_TOK_NAME,
    BP_TOK_OP,
    BP_TOK_ARRAY_START,
    BP_TOK_ARRAY_END,
    BP_TOK_OTHER
} bp_tok_kind;

typedef struct bp_tok {
    bp_tok_kind kind;
    double num;
    char text[64];
} bp_tok;

static inline bool bp_is_ws(uint8_t c) {
    return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32;
}

static inline bool bp_is_delim(uint8_t c) {
    return c == '(' || c == ')' || c == '<' || c == '>' ||
           c == '[' || c == ']' || c == '{' || c == '}' ||
           c == '/' || c == '%';
}

static bp_tok bp_next_tok(const uint8_t *buf, size_t len, size_t *pos) {
    bp_tok t;
    t.kind = BP_TOK_EOF;
    t.num = 0.0;
    t.text[0] = '\0';

    size_t p = *pos;
    for (;;) {
        while (p < len && bp_is_ws(buf[p])) p++;
        if (p < len && buf[p] == '%') {
            while (p < len && buf[p] != '\n' && buf[p] != '\r') p++;
            continue;
        }
        break;
    }
    if (p >= len) { *pos = p; return t; }

    uint8_t ch = buf[p];
    if (ch == '[') {
        *pos = p + 1;
        t.kind = BP_TOK_ARRAY_START;
        return t;
    }
    if (ch == ']') {
        *pos = p + 1;
        t.kind = BP_TOK_ARRAY_END;
        return t;
    }
    if (ch == '(') {
        p++;
        int depth = 1;
        while (p < len && depth > 0) {
            if (buf[p] == '\\' && p + 1 < len) { p += 2; continue; }
            if (buf[p] == '(') depth++;
            else if (buf[p] == ')') depth--;
            p++;
        }
        *pos = p;
        t.kind = BP_TOK_OTHER;
        return t;
    }
    if (ch == '<') {
        if (p + 1 < len && buf[p + 1] == '<') {
            /* lo de dentro son otras fichas: ni las cadenas ni los comentarios cuentan como delimitadores */
            p += 2;
            int depth = 1;
            while (p < len && depth > 0) {
                if (p + 1 < len && buf[p] == '<' && buf[p + 1] == '<') {
                    depth++;
                    p += 2;
                } else if (p + 1 < len && buf[p] == '>' && buf[p + 1] == '>') {
                    depth--;
                    p += 2;
                } else if (buf[p] == '%') {
                    while (p < len && buf[p] != '\n' && buf[p] != '\r') p++;
                } else if (buf[p] == '(' || buf[p] == '<') {
                    *pos = p;
                    bp_next_tok(buf, len, pos);
                    p = *pos;
                } else {
                    p++;
                }
            }
            *pos = p;
            t.kind = BP_TOK_OTHER;
            return t;
        } else {
            p++;
            while (p < len && buf[p] != '>') p++;
            if (p < len) p++;
            *pos = p;
            t.kind = BP_TOK_OTHER;
            return t;
        }
    }
    if (ch == '/') {
        p++;
        size_t s0 = p;
        while (p < len && !bp_is_ws(buf[p]) && !bp_is_delim(buf[p])) p++;
        if (bp_nombre_pdf(buf + s0, p - s0, t.text, sizeof(t.text)) < 0) t.text[0] = '\0'; /* no es ninguna clave */
        *pos = p;
        t.kind = BP_TOK_NAME;
        return t;
    }
    if (ch == '{' || ch == '}' || ch == '>') {
        *pos = p + 1;
        t.kind = BP_TOK_OTHER;
        return t;
    }

    size_t start = p;
    while (p < len && !bp_is_ws(buf[p]) && !bp_is_delim(buf[p])) p++;
    size_t tok_len = p - start;
    if (tok_len == 0) { /* un ')' suelto: se salta, o el que llama no avanzaría nunca */
        *pos = p + 1;
        t.kind = BP_TOK_OTHER;
        return t;
    }
    *pos = p;

    char tmp[128];
    size_t cp = tok_len < sizeof(tmp) - 1 ? tok_len : sizeof(tmp) - 1;
    memcpy(tmp, buf + start, cp);
    tmp[cp] = '\0';

    /* Check if numeric */
    if ((tmp[0] >= '0' && tmp[0] <= '9') || tmp[0] == '-' || tmp[0] == '+' || tmp[0] == '.') {
        double v;
        if (bp_numero_resto(bp_leer_numero(buf + start, buf + p, &v, NULL), buf + p) == buf + p) {
            t.kind = BP_TOK_NUM;
            t.num = v;
            return t;
        }
    }

    size_t ocp = tok_len < sizeof(t.text) - 1 ? tok_len : sizeof(t.text) - 1;
    memcpy(t.text, tmp, ocp);
    t.text[ocp] = '\0';
    t.kind = BP_TOK_OP;
    return t;
}

typedef struct bp_pat_gstate {
    bp_mat ctm;
    float fill_rgb[3];
    float stroke_rgb[3];
    const bp_pat_node *fill_pat;
    const bp_pat_node *stroke_pat;
    bool fill_is_pat;
    bool stroke_is_pat;
    double line_width;
    int line_cap, line_join;
    double miter_limit;
    bool guiones;
    double clip[4]; /* recorte [x0, y0, x1, y1], en el espacio de la celda */
    int fill_cs;   /* 0=gray, 1=rgb, 2=cmyk, 3=otro */
    int stroke_cs;
} bp_pat_gstate;

typedef struct bp_pat_operand {
    bool is_name;
    double num;
    char name[64];
} bp_pat_operand;

static bp_pat_node *bp_parse_pattern_node(bp_doc *doc, bp_arena *arena, const bp_val *pat_stm,
                                          const float color[3], bp_pat_cache *cache, int depth);

/* Franja de v en [ay0, ay1] (o una vecina: las aristas se guardan también en las franjas de al lado). */
static inline int bp_pat_franja_de(const bp_pat_op *op, double v) {
    if (op->n_franjas == 1) return 0;
    int k = (int)((v - op->ay0) * op->inv_alto);
    return k < op->n_franjas - 1 ? k : op->n_franjas - 1;
}

#define BP_PAT_FRANJAS_MAX 256

/* Franjas [k0, k1] en las que se guarda la arista a-b: las de sus extremos y una más a cada lado, por si
 * el redondeo de bp_pat_franja_de cae al otro lado de un borde. */
static inline void bp_pat_arista_franjas(const bp_pat_op *op, bp_pt a, bp_pt b, int *k0, int *k1) {
    double lo = a.y < b.y ? a.y : b.y, hi = a.y < b.y ? b.y : a.y;
    if (op->n_franjas > 1 && !(lo >= op->ay0 && hi <= op->ay1)) { /* y NaN: nunca cuenta */
        *k0 = 0;
        *k1 = -1;
        return;
    }
    *k0 = bp_pat_franja_de(op, lo) - 1;
    *k1 = bp_pat_franja_de(op, hi) + 1;
    if (*k0 < 0) *k0 = 0;
    if (*k1 > op->n_franjas - 1) *k1 = op->n_franjas - 1;
}

/* Cuenta en n[k + 1] las aristas de la franja k (n tiene n_franjas + 1 enteros a cero); da el total. */
static size_t bp_pat_franjas_contar(const bp_pat_op *op, int *n) {
    size_t total = 0;
    for (int s = 0; s < op->n_subs; s++) {
        const bp_pat_subpath sub = op->subs[s];
        if (sub.count < 3) continue;
        for (int i = 0; i < sub.count; i++) {
            int k0, k1;
            bp_pat_arista_franjas(op, op->pts[sub.start + i], op->pts[sub.start + (i + 1) % sub.count], &k0, &k1);
            for (int k = k0; k <= k1; k++) n[k + 1]++;
            total += (size_t)(k1 - k0 + 1);
        }
    }
    return total;
}

/* Reparte las aristas que cuenta bp_pat_point_in_poly (las de subcaminos de 3 o más puntos, con la de
 * cierre) en franjas horizontales: una arista solo cambia el número de vueltas en las v de
 * [min(y0, y1), max(y0, y1)), así que basta mirar las de la franja de v. Si las copias pasan de 16 por
 * arista, una sola franja. Falso sin memoria. */
static bool bp_pat_poly_franjas(bp_pat_op *op, bp_arena *arena) {
    int ne = 0;
    bool hay = false;
    double ay0 = 0.0, ay1 = 0.0;
    for (int s = 0; s < op->n_subs; s++) {
        const bp_pat_subpath sub = op->subs[s];
        if (sub.count < 3) continue;
        ne += sub.count;
        for (int i = 0; i < sub.count; i++) {
            double y = op->pts[sub.start + i].y;
            if (y != y) continue;
            if (!hay || y < ay0) ay0 = y;
            if (!hay || y > ay1) ay1 = y;
            hay = true;
        }
    }
    double alto = ay1 - ay0;
    double mag = fabs(ay0) > fabs(ay1) ? fabs(ay0) : fabs(ay1);
    int nf = ne / 2;
    if (nf > BP_PAT_FRANJAS_MAX) nf = BP_PAT_FRANJAS_MAX;
    if (nf < 1 || !(alto > 1e-9 * (mag + 1.0))) nf = 1;
    op->ay0 = ay0;
    op->ay1 = ay1;

    int *franja = (int *)bp_arena_alloc(arena, (size_t)(nf + 1) * sizeof(int));
    if (!franja) return false;
    size_t total;
    for (;;) {
        op->n_franjas = nf;
        op->inv_alto = nf > 1 ? (double)nf / alto : 0.0;
        memset(franja, 0, (size_t)(nf + 1) * sizeof(int));
        total = bp_pat_franjas_contar(op, franja);
        if (nf == 1 || total <= (size_t)ne * 16u) break;
        nf = 1;
    }
    double *aristas = NULL;
    if (total > 0) {
        aristas = (double *)bp_arena_alloc(arena, total * 4u * sizeof(double));
        if (!aristas) return false;
    }
    for (int k = 0; k < nf; k++) franja[k + 1] += franja[k];
    for (int s = 0; s < op->n_subs; s++) {
        const bp_pat_subpath sub = op->subs[s];
        if (sub.count < 3) continue;
        for (int i = 0; i < sub.count; i++) {
            const bp_pt a = op->pts[sub.start + i], b = op->pts[sub.start + (i + 1) % sub.count];
            int k0, k1;
            bp_pat_arista_franjas(op, a, b, &k0, &k1);
            for (int k = k0; k <= k1; k++) {
                double *e = aristas + (size_t)franja[k] * 4u;
                e[0] = a.x; e[1] = a.y; e[2] = b.x; e[3] = b.y;
                franja[k]++;
            }
        }
    }
    for (int k = nf; k > 0; k--) franja[k] = franja[k - 1];
    franja[0] = 0;
    op->aristas = aristas;
    op->franja = franja;
    return true;
}

/* Añade un rectángulo relleno, cortado por el recorte: lo que queda es otro rectángulo. */
static void bp_pat_emitir_rect(bp_pat_node *node, bp_arena *arena, const bp_pat_gstate *gs, bp_pat_op *op) {
    if (op->x0 < gs->clip[0]) op->x0 = gs->clip[0];
    if (op->y0 < gs->clip[1]) op->y0 = gs->clip[1];
    if (op->x1 > gs->clip[2]) op->x1 = gs->clip[2];
    if (op->y1 > gs->clip[3]) op->y1 = gs->clip[3];
    if (op->x0 >= op->x1 || op->y0 >= op->y1) return;
    bp_pat_node_push_op(node, arena, op);
}

/* ¿Está la caja de op dentro del recorte? Lo que no es un rectángulo no se puede cortar. */
static bool bp_pat_sin_cortar(const bp_pat_gstate *gs, const bp_pat_op *op) {
    double tol = 1e-9 * (fabs(op->x0) + fabs(op->y0) + fabs(op->x1) + fabs(op->y1));
    return op->x0 >= gs->clip[0] - tol && op->y0 >= gs->clip[1] - tol &&
           op->x1 <= gs->clip[2] + tol && op->y1 <= gs->clip[3] + tol;
}

/* Guarda en op, un relleno, las curvas de path, si ningún recorte puede tocarlas. */
static void bp_pat_guardar_curvas(bp_pat_op *op, bp_arena *arena, const bp_pat_path *path, const bp_pat_gstate *gs) {
    for (int i = 0; i < path->cur_len; i++) {
        for (int k = 0; k < 4; k++) {
            const bp_pt c = path->curvas[i].c[k];
            if (!(c.x >= gs->clip[0] && c.y >= gs->clip[1] && c.x <= gs->clip[2] && c.y <= gs->clip[3])) {
                return;
            }
        }
    }
    bp_pat_curva *c = path->cur_len ? (bp_pat_curva *)bp_arena_alloc(arena, (size_t)path->cur_len * sizeof(*c)) : NULL;
    if (!c) return;
    memcpy(c, path->curvas, (size_t)path->cur_len * sizeof(*c));
    op->curvas = c;
    op->n_curvas = path->cur_len;
}

/* Las dos bp_emit_pat_* dan false si el árbol no puede representar lo que pintan. */
static bool bp_emit_pat_fill(bp_pat_node *node, bp_arena *arena, const bp_pat_path *path,
                             const bp_pat_gstate *gs, bool even_odd) {
    if (path->sub_len == 0 || path->pt_len == 0) return true;

    if (path->sub_len == 1) {
        double rx0, ry0, rx1, ry1;
        if (bp_detect_axis_rect(path->pts + path->subs[0].start,
                                path->subs[0].count, true, &rx0, &ry0, &rx1, &ry1)) {
            bp_pat_op op;
            memset(&op, 0, sizeof(op));
            op.x0 = rx0; op.y0 = ry0; op.x1 = rx1; op.y1 = ry1;
            if (gs->fill_is_pat && gs->fill_pat) {
                op.kind = BP_PAT_OP_RECT_PAT;
                op.child = gs->fill_pat;
            } else {
                op.kind = BP_PAT_OP_RECT_FILL;
                memcpy(op.rgb, gs->fill_rgb, sizeof(op.rgb));
            }
            bp_pat_emitir_rect(node, arena, gs, &op);
            return true;
        }
    } else if (path->sub_len <= 64) {
        double rbox[64][4];
        bool all_disjoint_rects = true;
        for (int s = 0; s < path->sub_len; s++) {
            if (!bp_detect_axis_rect(path->pts + path->subs[s].start,
                                     path->subs[s].count, true,
                                     &rbox[s][0], &rbox[s][1], &rbox[s][2], &rbox[s][3])) {
                all_disjoint_rects = false;
                break;
            }
            for (int t = 0; t < s; t++) {
                if (!(rbox[s][2] <= rbox[t][0] || rbox[t][2] <= rbox[s][0] ||
                      rbox[s][3] <= rbox[t][1] || rbox[t][3] <= rbox[s][1])) {
                    all_disjoint_rects = false;
                    break;
                }
            }
            if (!all_disjoint_rects) break;
        }
        if (all_disjoint_rects) {
            for (int s = 0; s < path->sub_len; s++) {
                bp_pat_op op;
                memset(&op, 0, sizeof(op));
                op.x0 = rbox[s][0]; op.y0 = rbox[s][1];
                op.x1 = rbox[s][2]; op.y1 = rbox[s][3];
                if (gs->fill_is_pat && gs->fill_pat) {
                    op.kind = BP_PAT_OP_RECT_PAT;
                    op.child = gs->fill_pat;
                } else {
                    op.kind = BP_PAT_OP_RECT_FILL;
                    memcpy(op.rgb, gs->fill_rgb, sizeof(op.rgb));
                }
                bp_pat_emitir_rect(node, arena, gs, &op);
            }
            return true;
        }
    }

    node->all_rects = false;
    bp_pat_op op;
    memset(&op, 0, sizeof(op));
    op.even_odd = even_odd;
    op.n_pts = path->pt_len;
    op.n_subs = path->sub_len;
    op.pts = (bp_pt *)bp_arena_alloc(arena, (size_t)path->pt_len * sizeof(bp_pt));
    op.subs = (bp_pat_subpath *)bp_arena_alloc(arena, (size_t)path->sub_len * sizeof(bp_pat_subpath));
    if (!op.pts || !op.subs) return false;
    memcpy(op.pts, path->pts, (size_t)path->pt_len * sizeof(bp_pt));
    memcpy(op.subs, path->subs, (size_t)path->sub_len * sizeof(bp_pat_subpath));

    double xmin = op.pts[0].x, xmax = op.pts[0].x;
    double ymin = op.pts[0].y, ymax = op.pts[0].y;
    for (int i = 1; i < op.n_pts; i++) {
        if (op.pts[i].x < xmin) xmin = op.pts[i].x;
        if (op.pts[i].x > xmax) xmax = op.pts[i].x;
        if (op.pts[i].y < ymin) ymin = op.pts[i].y;
        if (op.pts[i].y > ymax) ymax = op.pts[i].y;
    }
    op.x0 = xmin; op.y0 = ymin; op.x1 = xmax; op.y1 = ymax;
    if (!bp_pat_sin_cortar(gs, &op) || !bp_pat_poly_franjas(&op, arena)) return false;
    bp_pat_guardar_curvas(&op, arena, path, gs);

    if (gs->fill_is_pat && gs->fill_pat) {
        op.kind = BP_PAT_OP_POLY_PAT;
        op.child = gs->fill_pat;
    } else {
        op.kind = BP_PAT_OP_POLY_FILL;
        memcpy(op.rgb, gs->fill_rgb, sizeof(op.rgb));
    }
    bp_pat_node_push_op(node, arena, &op);
    return true;
}

/* Un trazo se representa como cuatro bandas (un rectángulo con esquinas de inglete) o como los puntos a menos de medio
 * grosor de la ruta (puntas y uniones redondas; un tramo suelto no tiene uniones); en los dos casos, con el mismo grosor en todas las direcciones. */
static bool bp_emit_pat_stroke(bp_pat_node *node, bp_arena *arena, const bp_pat_path *path,
                               const bp_pat_gstate *gs) {
    if (path->sub_len == 0 || path->pt_len == 0) return true;
    double hw = 0.5 * gs->line_width * bp_mat_scale(gs->ctm);
    if (!(hw > 0.0) || gs->guiones || gs->stroke_is_pat) return false;
    const bp_mat m = gs->ctm;
    double s1 = m.a * m.a + m.b * m.b, s2 = m.c * m.c + m.d * m.d;
    if (fabs(s1 - s2) > 1e-9 * (s1 + s2) || fabs(m.a * m.c + m.b * m.d) > 1e-9 * (s1 + s2)) return false;

    if (path->sub_len == 1 && gs->line_join == 0 && gs->miter_limit >= 1.4142135623730951) {
        double rx0, ry0, rx1, ry1;
        if (bp_detect_axis_rect(path->pts + path->subs[0].start,
                                path->subs[0].count, path->subs[0].closed,
                                &rx0, &ry0, &rx1, &ry1)) {
            double ox0 = rx0 - hw, oy0 = ry0 - hw;
            double ox1 = rx1 + hw, oy1 = ry1 + hw;
            double ix0 = rx0 + hw, iy0 = ry0 + hw;
            double ix1 = rx1 - hw, iy1 = ry1 - hw;
            if (ix0 >= ix1 || iy0 >= iy1) {
                bp_pat_op op;
                memset(&op, 0, sizeof(op));
                op.kind = BP_PAT_OP_RECT_FILL;
                op.x0 = ox0; op.y0 = oy0; op.x1 = ox1; op.y1 = oy1;
                memcpy(op.rgb, gs->stroke_rgb, sizeof(op.rgb));
                bp_pat_emitir_rect(node, arena, gs, &op);
            } else {
                /* Split stroked rect into 4 disjoint filled border strips */
                double strips[4][4] = {
                    {ox0, oy0, ox1, iy0},
                    {ox0, iy1, ox1, oy1},
                    {ox0, iy0, ix0, iy1},
                    {ix1, iy0, ox1, iy1}
                };
                for (int k = 0; k < 4; k++) {
                    bp_pat_op op;
                    memset(&op, 0, sizeof(op));
                    op.kind = BP_PAT_OP_RECT_FILL;
                    op.x0 = strips[k][0]; op.y0 = strips[k][1];
                    op.x1 = strips[k][2]; op.y1 = strips[k][3];
                    memcpy(op.rgb, gs->stroke_rgb, sizeof(op.rgb));
                    bp_pat_emitir_rect(node, arena, gs, &op);
                }
            }
            return true;
        }
    }

    for (int s = 0; s < path->sub_len; s++) {
        if (path->subs[s].closed ? gs->line_join != 1 : gs->line_cap != 1) return false;
        if (path->subs[s].count > 2 && gs->line_join != 1) return false;
    }

    node->all_rects = false;
    bp_pat_op op;
    memset(&op, 0, sizeof(op));
    op.kind = BP_PAT_OP_POLY_STROKE;
    op.hw = hw;
    op.n_pts = path->pt_len;
    op.n_subs = path->sub_len;
    op.pts = (bp_pt *)bp_arena_alloc(arena, (size_t)path->pt_len * sizeof(bp_pt));
    op.subs = (bp_pat_subpath *)bp_arena_alloc(arena, (size_t)path->sub_len * sizeof(bp_pat_subpath));
    if (!op.pts || !op.subs) return false;
    memcpy(op.pts, path->pts, (size_t)path->pt_len * sizeof(bp_pt));
    memcpy(op.subs, path->subs, (size_t)path->sub_len * sizeof(bp_pat_subpath));

    double xmin = op.pts[0].x, xmax = op.pts[0].x;
    double ymin = op.pts[0].y, ymax = op.pts[0].y;
    for (int i = 1; i < op.n_pts; i++) {
        if (op.pts[i].x < xmin) xmin = op.pts[i].x;
        if (op.pts[i].x > xmax) xmax = op.pts[i].x;
        if (op.pts[i].y < ymin) ymin = op.pts[i].y;
        if (op.pts[i].y > ymax) ymax = op.pts[i].y;
    }
    op.x0 = xmin - hw; op.y0 = ymin - hw;
    op.x1 = xmax + hw; op.y1 = ymax + hw;
    if (!bp_pat_sin_cortar(gs, &op)) return false;
    memcpy(op.rgb, gs->stroke_rgb, sizeof(op.rgb));
    bp_pat_node_push_op(node, arena, &op);
    return true;
}

/* Fuera de [ay0, ay1] ninguna arista cuenta (y con v NaN tampoco). */
static inline __attribute__((always_inline)) bool bp_pat_point_in_poly(const bp_pat_op *op, double u, double v) {
    if (!(v >= op->ay0 && v <= op->ay1)) return false;
    int k = bp_pat_franja_de(op, v);
    int winding = 0;
    for (int e = op->franja[k]; e < op->franja[k + 1]; e++) {
        const double *a = op->aristas + (size_t)e * 4u;
        double x0 = a[0], y0 = a[1];
        double x1 = a[2], y1 = a[3];
        if (y0 <= v) {
            if (y1 > v) {
                if ((x1 - x0) * (v - y0) - (u - x0) * (y1 - y0) > 0.0) winding++;
            }
        } else {
            if (y1 <= v) {
                if ((x1 - x0) * (v - y0) - (u - x0) * (y1 - y0) < 0.0) winding--;
            }
        }
    }
    return op->even_odd ? ((winding & 1) != 0) : (winding != 0);
}

static inline bool bp_pat_point_in_stroke_poly(const bp_pat_op *op, double u, double v) {
    double hw2 = op->hw * op->hw;
    for (int s = 0; s < op->n_subs; s++) {
        const bp_pat_subpath sub = op->subs[s];
        if (sub.count < 2) continue;
        int n_edges = sub.closed ? sub.count : (sub.count - 1);
        for (int i = 0; i < n_edges; i++) {
            int j = (i + 1) % sub.count;
            double x0 = op->pts[sub.start + i].x, y0 = op->pts[sub.start + i].y;
            double x1 = op->pts[sub.start + j].x, y1 = op->pts[sub.start + j].y;
            double dx = x1 - x0, dy = y1 - y0;
            double len2 = dx * dx + dy * dy;
            double t = len2 > 1e-30 ? ((u - x0) * dx + (v - y0) * dy) / len2 : 0.0;
            if (t < 0.0) t = 0.0;
            if (t > 1.0) t = 1.0;
            double px = x0 + t * dx - u;
            double py = y0 + t * dy - v;
            if (px * px + py * py <= hw2) return true;
        }
    }
    return false;
}

static inline bool bp_pat_op_hits(const bp_pat_op *op, double u, double v) {
    if (u < op->x0 || u > op->x1 || v < op->y0 || v > op->y1) return false;
    switch (op->kind) {
        case BP_PAT_OP_RECT_FILL:
        case BP_PAT_OP_RECT_PAT:
            return true;
        case BP_PAT_OP_RECT_STROKE:
            if (op->ix0 < op->ix1 && op->iy0 < op->iy1) {
                if (u > op->ix0 && u < op->ix1 && v > op->iy0 && v < op->iy1) return false;
            }
            return true;
        case BP_PAT_OP_POLY_FILL:
        case BP_PAT_OP_POLY_PAT:
            return bp_pat_point_in_poly(op, u, v);
        case BP_PAT_OP_POLY_STROKE:
            return bp_pat_point_in_stroke_poly(op, u, v);
    }
    return false;
}

/* Celdas [*k0, *k1], contadas desde la de v, cuya parte pintada [a0, a1] contiene v: las que se pisan ahí. */
static inline void bp_pat_celdas(double v, double a0, double a1, double inv_paso, int *k0, int *k1) {
    *k0 = bp_ent(ceil((v - a1) * inv_paso - 1e-9));
    *k1 = bp_ent(floor((v - a0) * inv_paso + 1e-9));
}

#include "patrones/kripta_patron_rejilla.inc"

/* Un hijo va fijo a la celda que lo usa, no a la figura que rellena (ISO 32000-1, 8.7.3.1): dos figuras de una celda con el
 * mismo hijo pintan lo mismo donde se tocan, huecos incluidos, y la de debajo no añade nada. Mirarla otra vez doblaría en cada
 * nivel los caminos de una muestra. ¿Contiene (u, v) alguna figura posterior a la i de p, de su mismo hijo? */
static bool bp_pat_ya_visto(const bp_pat_node *p, int i, double u, double v) {
    int quedan = BP_PAT_IGUALES;
    for (int k = p->ops[i].igual; k >= 0 && quedan > 0; k = p->ops[k].igual, quedan--) {
        if (bp_pat_op_hits(&p->ops[k], u, v)) return true;
    }
    return false;
}

/* ¿Es la primera vez que sale el hijo de op en esta vuelta? Su número no se repite en un árbol. */
static inline bool bp_pat_marcar(const bp_pat_op *op, int vuelta) {
    bp_pat_node *h = (bp_pat_node *)op->child;
    if (h->marca == vuelta) return false;
    h->marca = vuelta;
    return true;
}

/* Enlaza las figuras con el mismo hijo y reparte los bits. */
static void bp_pat_iguales(bp_pat_node *node, int vuelta) {
    int hijos = 0;
    for (int i = node->n_ops - 1; i >= 0; i--) {
        bp_pat_op *op = &node->ops[i];
        op->igual = -1;
        op->bit = 0;
        if (!op->child) continue;
        const bool nuevo = bp_pat_marcar(op, vuelta);
        if (!nuevo) op->igual = op->child->ultima;
        ((bp_pat_node *)op->child)->ultima = i;
        if (!op->child->has_transparency) continue;
        op->bit = !nuevo ? node->ops[op->igual].bit : hijos < 63 ? (uint64_t)1 << hijos++ : BP_PAT_SUELTO;
    }
    node->bits = 0;
    for (int i = 0, abajo = -1; i < node->n_ops; i++) {
        node->ops[i].abajo = abajo;
        node->bits |= node->ops[i].bit;
        if (node->ops[i].bit == 0) abajo = i;
    }
}

/* ¿Se ha visto ya en (u, v), en esa celda, el hijo de la figura i de p? vistos: BP_PAT_SUELTO y los bits de los que sí. */
static inline __attribute__((always_inline)) bool bp_pat_repetida(const bp_pat_node *p, int i, uint64_t vistos, double u, double v) {
    const uint64_t bit = p->ops[i].bit;
    return __builtin_expect((vistos & bit) != 0, 0) && (bit != BP_PAT_SUELTO || bp_pat_ya_visto(p, i, u, v));
}

/* Los nodos que puede recorrer una muestra en los hijos de node con huecos: vuelve de cada uno para mirar lo de debajo, y puede pasar por
 * todos los distintos que se tocan en un punto. Hasta BP_PAT_COTA. */
static int bp_pat_visitas_hijos(const bp_pat_node *node, int *vuelta) {
    int distintos = 0, todas = 0, mas = 0, con_hijo = 0;
    ++*vuelta;
    for (int i = 0; i < node->n_ops; i++) {
        const bp_pat_op *op = &node->ops[i];
        if (!op->child || !op->child->has_transparency) continue;
        con_hijo++;
        if (!bp_pat_marcar(op, *vuelta)) continue;
        distintos++;
        if (todas < BP_PAT_COTA) todas += op->child->visitas;
        if (mas < op->child->visitas) mas = op->child->visitas;
    }
    if (distintos <= 1) return mas;
    /* con muchos hijos, mirarlos por parejas cuesta más que lo que ahorra: como si se tocaran todos */
    if (con_hijo > BP_PAT_PAREJAS) return todas;
    for (int i = 0; i < node->n_ops && mas < BP_PAT_COTA; i++) {
        const bp_pat_op *a = &node->ops[i];
        if (!a->child || !a->child->has_transparency) continue;
        int v = a->child->visitas, vistos = 1;
        ++*vuelta;
        (void)bp_pat_marcar(a, *vuelta);
        for (int k = i + 1; k < node->n_ops && v < BP_PAT_COTA && vistos < distintos; k++) {
            const bp_pat_op *b = &node->ops[k];
            if (!b->child || !b->child->has_transparency || b->child->marca == *vuelta) continue;
            if (!(a->x0 < b->x1 && b->x0 < a->x1 && a->y0 < b->y1 && b->y0 < a->y1)) continue;
            (void)bp_pat_marcar(b, *vuelta);
            v += b->child->visitas;
            vistos++;
        }
        if (mas < v) mas = v;
    }
    return mas;
}

/* ¿Se puede pintar p con muestras? */
static inline bool bp_pat_ligera(const bp_pat_node *p) {
    return p->peso * p->pisadas <= BP_PAT_MUCHO;
}

/* Lo que se ve de los hijos en su sitio (kripta_patron_vista.inc). */
#define BP_PV_LADO 1024.0          /* píxeles de lado con los que se mira la celda para integrar sus hijos */
#define BP_PV_CELDAS 1000.0        /* celdas del hijo que puede tocar un trozo; con más, ya se reparten por igual */
#define BP_PV_MUESTRAS 8192        /* si no se puede integrar */
#define BP_PV_PASO (1.0 / 90.0)    /* lo que hay de una a otra, en celdas: un hijo mucho menor vale su media */
#define BP_PV_MUESTRAS_MIN 256
#define BP_PV_NODO 32768           /* trabajo por celda: celdas, cortes, hojas y nodos de cada muestra */
#define BP_PV_ARBOL (8 * BP_PV_NODO) /* y por relleno */

static int bp_pat_eval_sample(const bp_pat_node *root, double ox, double oy, double ux, double uy, double vx, double vy,
                              double root_pstep, double huella, float *out_pm_rgb, float *out_a);
static void bp_pa_dar_media(bp_pat_node *node);
static bool bp_pv_vario(const bp_pat_node *node);

/* El trabajo de una muestra: los nodos por los que baja y las figuras que mira en ellos. */
static inline int bp_pv_cuesta(const bp_pat_node *p) {
    return p->visitas + (int)fmin(0.25 * p->peso, BP_PV_NODO);
}

/* El punto i de [0, 1) x [0, 1): la sucesión de razón áurea en dos dimensiones, que los reparte por igual sin ir al paso de
 * ninguna red. */
static inline void bp_pv_punto(int i, double *a, double *b) {
    const double x = 0.5 + 0.7548776662466927 * i, y = 0.5 + 0.5698402909980532 * i;
    *a = x - floor(x);
    *b = y - floor(y);
}

/* Lo que pinta en (u, v) una celda, bajo lo ya acumulado en acc (premultiplicado); true si ya tapa lo de debajo. De un hijo,
 * su media o, con vistas, lo que se ve de él en ese punto, que se suma en la de su figura (y uno más en su quinto número). */
static inline __attribute__((always_inline)) bool bp_pat_eval_celda(const bp_pat_node *node, double u, double v, double (*vistas)[5],
                                                                    float acc[4]) {
    float acc_r = acc[0], acc_g = acc[1], acc_b = acc[2], acc_a = acc[3];
    bp_pat_rec rec;
    uint64_t vistos = BP_PAT_SUELTO;
    bp_pat_rec_desde(&rec, node, node->n_ops - 1, u, v, u, v);
    /* Vistos todos los hijos con huecos, solo quedan las demás figuras. */
    const uint64_t todos = node->rej || (node->bits & BP_PAT_SUELTO) ? 0 : node->bits | BP_PAT_SUELTO;
    for (int i = bp_pat_rec_sigue(&rec); i >= 0; i = vistos == todos ? node->ops[i].abajo : bp_pat_rec_sigue(&rec)) {
        const bp_pat_op *op = &node->ops[i];
        if (u < op->x0 || u > op->x1 || v < op->y0 || v > op->y1) continue;
        if (bp_pat_repetida(node, i, vistos, u, v) || !bp_pat_op_hits(op, u, v)) continue;
        float rem = 1.0f - acc_a;
        if (op->kind == BP_PAT_OP_RECT_PAT || op->kind == BP_PAT_OP_POLY_PAT) {
            const bp_pat_node *ch = op->child;
            vistos |= op->bit;
            if (vistas && ch->vario && ch->has_inv) {
                const bp_mat im = ch->inv_matrix;
                const double dx = BP_PV_PASO * node->xstep, dy = BP_PV_PASO * node->ystep;
                const double paso = 0.5 * (dx * hypot(im.a, im.b) + dy * hypot(im.c, im.d));
                float c[4];
                bp_pat_eval_sample(ch, im.a * u + im.c * v + im.e, im.b * u + im.d * v + im.f, im.a * dx, im.b * dx, im.c * dy,
                                   im.d * dy, paso, 1.0 / BP_PV_PASO, c, &c[3]);
                for (int k = 0; k < 4; k++) vistas[i][k] += c[k];
                vistas[i][4] += 1.0;
                acc_r += rem * c[0];
                acc_g += rem * c[1];
                acc_b += rem * c[2];
                acc_a += rem * c[3];
                if (acc_a >= 0.99999f) { acc_a = 1.0f; break; }
                continue;
            }
            float ca = ch->mean_a;
            acc_r += rem * ch->mean_rgb[0] * ca;
            acc_g += rem * ch->mean_rgb[1] * ca;
            acc_b += rem * ch->mean_rgb[2] * ca;
            acc_a += rem * ca;
            if (acc_a >= 0.99999f) { acc_a = 1.0f; break; }
        } else {
            acc_r += rem * op->rgb[0];
            acc_g += rem * op->rgb[1];
            acc_b += rem * op->rgb[2];
            acc_a = 1.0f;
            break;
        }
    }
    acc[0] = acc_r;
    acc[1] = acc_g;
    acc[2] = acc_b;
    acc[3] = acc_a;
    return acc_a >= 1.0f;
}

static inline __attribute__((always_inline)) void bp_pat_eval_point_in_cell(const bp_pat_node *node, double u, double v, double (*vistas)[5],
                                                                            float *out_pm_rgb, float *out_a) {
    float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (node->ops_within_cell) {
        (void)bp_pat_eval_celda(node, u, v, vistas, acc);
    } else {
        int kx0, kx1, ky0, ky1;
        bp_pat_celdas(u, node->tx0, node->tx1, node->inv_xstep, &kx0, &kx1);
        bp_pat_celdas(v, node->ty0, node->ty1, node->inv_ystep, &ky0, &ky1);
        bool tapa = false;
        for (int ky = ky1; ky >= ky0 && !tapa; ky--) {
            for (int kx = kx1; kx >= kx0 && !tapa; kx--) {
                tapa = bp_pat_eval_celda(node, u - (double)kx * node->xstep, v - (double)ky * node->ystep, vistas, acc);
            }
        }
    }
    memcpy(out_pm_rgb, acc, 3 * sizeof(float));
    *out_a = acc[3];
}

static int bp_cmp_double(const void *a, const void *b) {
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da > db) - (da < db);
}

static int bp_dedup_coords(double *arr, int n, double eps) {
    if (n <= 0) return 0;
    qsort(arr, (size_t)n, sizeof(double), bp_cmp_double);
    int out = 1;
    for (int i = 1; i < n; i++) {
        if (arr[i] - arr[out - 1] > eps) {
            arr[out++] = arr[i];
        }
    }
    return out;
}

/* La media de una celda con hijos que no se ven igual en todas partes, mirándolos en cada punto, y la de lo que se ve de
 * cada uno en su figura. false si ya no queda trabajo o no hay memoria. */
static bool bp_pat_media_puntos(bp_pat_node *node) {
    const int queda = node->pv_queda ? *node->pv_queda : BP_PV_NODO;
    const int cuesta = bp_pv_cuesta(node), n = queda / cuesta < BP_PV_MUESTRAS ? queda / cuesta : BP_PV_MUESTRAS;
    if (n < BP_PV_MUESTRAS_MIN) return false;
    double (*vistas)[5] = (double (*)[5])calloc((size_t)node->n_ops, sizeof(*vistas));
    if (!vistas) return false;
    if (node->pv_queda) *node->pv_queda -= n * cuesta;
    double suma[4] = {0.0, 0.0, 0.0, 0.0};
    for (int i = 0; i < n; i++) {
        double x, y;
        float c[4];
        bp_pv_punto(i, &x, &y);
        x = node->bx0 + x * node->xstep;
        y = node->by0 + y * node->ystep;
        if (node->ops_within_cell && (x > node->bx1 || y > node->by1)) continue;
        bp_pat_eval_point_in_cell(node, x, y, vistas, c, &c[3]);
        for (int k = 0; k < 4; k++) suma[k] += c[k];
    }
    const float a = bp_clampf((float)(suma[3] / n), 0.0f, 1.0f);
    node->mean_a = a;
    for (int k = 0; k < 3; k++) node->mean_rgb[k] = a > 1e-6f ? bp_clampf((float)(suma[k] / n) / a, 0.0f, 1.0f) : 0.0f;
    node->has_transparency = a < 0.9999f;
    for (int i = 0; i < node->n_ops; i++) {
        bp_pat_op *op = &node->ops[i];
        op->con_vista = vistas[i][4] >= 16.0; /* con menos, la del hijo no es peor */
        for (int k = 0; k < 4 && op->con_vista; k++) op->vista[k] = (float)(vistas[i][k] / vistas[i][4]);
    }
    free(vistas);
    return true;
}

static void bp_pat_compute_mean(bp_pat_node *node) {
    const double cx0 = node->bx0;
    const double cy0 = node->by0;
    const double cx1 = cx0 + node->xstep;
    const double cy1 = cy0 + node->ystep;
    const double cell_area = node->xstep * node->ystep;
    if (cell_area <= 1e-30 || node->n_ops == 0) {
        node->mean_rgb[0] = 0.0f;
        node->mean_rgb[1] = 0.0f;
        node->mean_rgb[2] = 0.0f;
        node->mean_a = 0.0f;
        node->has_transparency = true;
        return;
    }

    if (node->hijos_varios) {
        if (node->pa_ok) {
            bp_pa_dar_media(node);
            return;
        }
        if (!node->tosca && bp_pat_media_puntos(node)) return;
    }

    bool used_exact = false;
    if (node->all_rects && node->ops_within_cell && node->n_ops <= 200) {
        int max_c = 3 + node->n_ops * 4;
        double *xs = (double *)malloc((size_t)max_c * sizeof(double));
        double *ys = (double *)malloc((size_t)max_c * sizeof(double));
        if (xs && ys) {
            int nx = 0, ny = 0;
            xs[nx++] = cx0; xs[nx++] = cx1;
            ys[ny++] = cy0; ys[ny++] = cy1;
            if (node->bx1 < cx1) xs[nx++] = node->bx1; /* la /BBox recorta lo que pinta la celda */
            if (node->by1 < cy1) ys[ny++] = node->by1;
            for (int i = 0; i < node->n_ops; i++) {
                const bp_pat_op *op = &node->ops[i];
                double ax0 = bp_clampd(op->x0, cx0, cx1);
                double ax1 = bp_clampd(op->x1, cx0, cx1);
                double ay0 = bp_clampd(op->y0, cy0, cy1);
                double ay1 = bp_clampd(op->y1, cy0, cy1);
                xs[nx++] = ax0; xs[nx++] = ax1;
                ys[ny++] = ay0; ys[ny++] = ay1;
                if (op->kind == BP_PAT_OP_RECT_STROKE && op->ix0 < op->ix1 && op->iy0 < op->iy1) {
                    xs[nx++] = bp_clampd(op->ix0, cx0, cx1);
                    xs[nx++] = bp_clampd(op->ix1, cx0, cx1);
                    ys[ny++] = bp_clampd(op->iy0, cy0, cy1);
                    ys[ny++] = bp_clampd(op->iy1, cy0, cy1);
                }
            }
            nx = bp_dedup_coords(xs, nx, 1e-12 * node->xstep);
            ny = bp_dedup_coords(ys, ny, 1e-12 * node->ystep);

            if ((size_t)(nx - 1) * (size_t)(ny - 1) <= 250000u) {
                double sum_r = 0.0, sum_g = 0.0, sum_b = 0.0, sum_a = 0.0;
                for (int j = 0; j < ny - 1; j++) {
                    double dy = ys[j + 1] - ys[j];
                    double my = 0.5 * (ys[j] + ys[j + 1]);
                    if (my > node->by1) break;
                    for (int i = 0; i < nx - 1; i++) {
                        double dx = xs[i + 1] - xs[i];
                        double mx = 0.5 * (xs[i] + xs[i + 1]);
                        if (mx > node->bx1) break;
                        double area = dx * dy;
                        float pm[3], a;
                        bp_pat_eval_point_in_cell(node, mx, my, NULL, pm, &a);
                        sum_r += area * (double)pm[0];
                        sum_g += area * (double)pm[1];
                        sum_b += area * (double)pm[2];
                        sum_a += area * (double)a;
                    }
                }
                double inv_area = 1.0 / cell_area;
                float ma = bp_clampf((float)(sum_a * inv_area), 0.0f, 1.0f);
                node->mean_a = ma;
                if (ma > 1e-6f) {
                    node->mean_rgb[0] = bp_clampf((float)(sum_r * inv_area) / ma, 0.0f, 1.0f);
                    node->mean_rgb[1] = bp_clampf((float)(sum_g * inv_area) / ma, 0.0f, 1.0f);
                    node->mean_rgb[2] = bp_clampf((float)(sum_b * inv_area) / ma, 0.0f, 1.0f);
                }
                node->has_transparency = (ma < 0.9999f);
                used_exact = true;
            }
        }
        free(xs);
        free(ys);
    }

    if (!used_exact) {
        const int N = 100;
        double sum_r = 0.0, sum_g = 0.0, sum_b = 0.0, sum_a = 0.0;
        for (int j = 0; j < N; j++) {
            double my = cy0 + ((double)j + 0.5) * (node->ystep / (double)N);
            if (my > node->by1) continue;
            for (int i = 0; i < N; i++) {
                double mx = cx0 + ((double)i + 0.5) * (node->xstep / (double)N);
                if (mx > node->bx1) continue;
                float pm[3], a;
                bp_pat_eval_point_in_cell(node, mx, my, NULL, pm, &a);
                sum_r += (double)pm[0];
                sum_g += (double)pm[1];
                sum_b += (double)pm[2];
                sum_a += (double)a;
            }
        }
        double inv_n2 = 1.0 / (double)(N * N);
        float ma = bp_clampf((float)(sum_a * inv_n2), 0.0f, 1.0f);
        node->mean_a = ma;
        if (ma > 1e-6f) {
            node->mean_rgb[0] = bp_clampf((float)(sum_r * inv_n2) / ma, 0.0f, 1.0f);
            node->mean_rgb[1] = bp_clampf((float)(sum_g * inv_n2) / ma, 0.0f, 1.0f);
            node->mean_rgb[2] = bp_clampf((float)(sum_b * inv_n2) / ma, 0.0f, 1.0f);
        }
        node->has_transparency = (ma < 0.9999f);
    }
}

/* Partición de la celda para la media exacta por área (kripta_patron_media_area.inc). */
static struct bp_pz_moldes *bp_pz_moldes_nuevos(bp_arena *arena);
static void bp_pa_preparar(bp_pat_node *node, bp_arena *arena);

/* Lectura de una celda: el nodo que se llena y lo que comparten sus formularios. */
typedef struct bp_pat_lector {
    bp_doc *doc;
    bp_arena *arena;
    bp_pat_cache *cache;
    bp_pat_node *node;
    int depth;
} bp_pat_lector;

#define BP_PAT_FORM_NIVEL 8
#define BP_PAT_FORM_MAX 4096

static inline int bp_pat_ent(double v) {
    return (int)bp_clampd(v, -1.0, 3.0);
}

/* Tras cerrar un subtrayecto, l, c, v e y empiezan otro (ISO 32000-1, 8.5.2.1), que bp_pat_path no abre. */
static inline bool bp_pat_abierta(const bp_pat_path *p) {
    return p->sub_len == 0 || !p->subs[p->sub_len - 1].closed;
}

/* Operadores que acaban la ruta. */
static bool bp_pat_pinta(const char *kw, bool *rellena, bool *par, bool *traza, bool *cierra) {
    static const struct { char op[3]; bool rellena, par, traza, cierra; } t[] = {
        {"f", true, false, false, false}, {"F", true, false, false, false}, {"f*", true, true, false, false},
        {"S", false, false, true, false}, {"s", false, false, true, true},
        {"B", true, false, true, false},  {"B*", true, true, true, false},
        {"b", true, false, true, true},   {"b*", true, true, true, true},
        {"n", false, false, false, false},
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        if (strcmp(kw, t[i].op) != 0) continue;
        *rellena = t[i].rellena;
        *par = t[i].par;
        *traza = t[i].traza;
        *cierra = t[i].cierra;
        return true;
    }
    return false;
}

/* Operadores que no pintan ni cambian nada de lo que el árbol guarda: los de estado del texto (sin los que lo
 * muestran), contenido marcado (si el documento no oculta capas), compatibilidad, planitud y propósito. */
static bool bp_pat_sin_efecto(const bp_doc *doc, const char *kw) {
    static const char ops[][4] = {"BT", "ET", "Tf", "Td", "TD", "Tm", "T*", "Tc", "Tw", "Tz", "TL", "Ts", "Tr",
                                  "MP", "DP", "BX", "EX", "i", "ri"};
    static const char marcas[][4] = {"BMC", "BDC", "EMC"};
    for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
        if (strcmp(kw, ops[i]) == 0) return true;
    }
    for (size_t i = 0; i < sizeof(marcas) / sizeof(marcas[0]); i++) {
        if (strcmp(kw, marcas[i]) == 0) return !bp_oc_activo(doc);
    }
    return false;
}

/* Corta el recorte con la ruta: solo si es un rectángulo de los ejes. */
static bool bp_pat_recortar(const bp_pat_path *path, bp_pat_gstate *gs) {
    double r[4];
    if (path->sub_len != 1 || !bp_detect_axis_rect(path->pts, path->pt_len, true, &r[0], &r[1], &r[2], &r[3])) return false;
    gs->clip[0] = fmax(gs->clip[0], r[0]);
    gs->clip[1] = fmax(gs->clip[1], r[1]);
    gs->clip[2] = fmin(gs->clip[2], r[2]);
    gs->clip[3] = fmin(gs->clip[3], r[3]);
    return true;
}

/* gs: los parámetros del trazo (ISO 32000-1, tabla 58) pasan al estado; false si algo cambia cómo se compone. */
static bool bp_pat_extgstate(const bp_pat_lector *L, bp_val *res, const char *nombre, bp_pat_gstate *gs) {
    bp_val *egs = res ? bp_dict_get_resolved(L->doc, L->arena, res, "ExtGState") : NULL;
    bp_val *d = egs ? bp_dict_get_resolved(L->doc, L->arena, egs, nombre) : NULL;
    if (!d || d->type != BP_VAL_DICT) return true; /* no hay nada que aplicar */
    bp_val *v;
    if ((v = bp_dict_get_resolved(L->doc, L->arena, d, "ca")) != NULL && bp_val_num(v, 1.0) < 1.0) return false;
    if ((v = bp_dict_get_resolved(L->doc, L->arena, d, "CA")) != NULL && bp_val_num(v, 1.0) < 1.0) return false;
    if ((v = bp_dict_get_resolved(L->doc, L->arena, d, "BM")) != NULL && !bp_val_is_name(v, "Normal") &&
        !bp_val_is_name(v, "Compatible")) return false;
    if ((v = bp_dict_get_resolved(L->doc, L->arena, d, "SMask")) != NULL && !bp_val_is_name(v, "None")) return false;
    if ((v = bp_dict_get_resolved(L->doc, L->arena, d, "LW")) != NULL) gs->line_width = bp_val_num(v, gs->line_width);
    if ((v = bp_dict_get_resolved(L->doc, L->arena, d, "LC")) != NULL) gs->line_cap = bp_pat_ent(bp_val_num(v, gs->line_cap));
    if ((v = bp_dict_get_resolved(L->doc, L->arena, d, "LJ")) != NULL) gs->line_join = bp_pat_ent(bp_val_num(v, gs->line_join));
    if ((v = bp_dict_get_resolved(L->doc, L->arena, d, "ML")) != NULL) gs->miter_limit = bp_val_num(v, gs->miter_limit);
    if ((v = bp_dict_get_resolved(L->doc, L->arena, d, "D")) != NULL && v->type == BP_VAL_ARRAY && v->u.arr.len >= 1) {
        const bp_val *g = bp_resolve(L->doc, L->arena, v->u.arr.items[0]);
        gs->guiones = g && g->type == BP_VAL_ARRAY && g->u.arr.len > 0;
    }
    return true;
}

/* scn y SCN con un nombre: el nodo del patrón hijo. Lo que no sea un patrón de mosaico, o lleve además un color (para
 * un patrón incoloro), rechaza la celda. */
static const bp_pat_node *bp_pat_hijo(bp_pat_lector *L, bp_val *res, const bp_pat_operand *ops, int n_ops,
                                      const float rgb[3]) {
    bp_val *pat_res = res ? bp_dict_get_resolved(L->doc, L->arena, res, "Pattern") : NULL;
    bp_val *hijo = pat_res ? bp_dict_get_resolved(L->doc, L->arena, pat_res, ops[n_ops - 1].name) : NULL;
    if (!hijo || hijo->type != BP_VAL_STREAM || n_ops > 1) {
        L->cache->rechazado = true;
        return NULL;
    }
    return bp_parse_pattern_node(L->doc, L->arena, hijo, rgb, L->cache, L->depth + 1);
}

static bool bp_pat_contenido(bp_pat_lector *L, const uint8_t *stm_data, size_t stm_len, bp_val *res,
                             const bp_pat_gstate *ini, int nivel);

/* Do de un formulario: su contenido, con el estado de la celda, es parte de la celda (ISO 32000-1, 8.10.1). Como el
 * árbol solo guarda pintura opaca en modo normal, dibujarlo como grupo da lo mismo. */
static bool bp_pat_formulario(bp_pat_lector *L, bp_val *res, const char *nombre, const bp_pat_gstate *gs, int nivel) {
    bp_doc *doc = L->doc;
    bp_arena *arena = L->arena;
    bp_val *xres = res ? bp_dict_get_resolved(doc, arena, res, "XObject") : NULL;
    bp_val *x = xres ? bp_dict_get_resolved(doc, arena, xres, nombre) : NULL;
    if (!x || x->type != BP_VAL_STREAM || nivel >= BP_PAT_FORM_NIVEL || L->cache->formularios >= BP_PAT_FORM_MAX) return false;
    bp_val *d = x->u.stream.dict;
    double b[4];
    if (!bp_val_is_name(bp_dict_get_resolved(doc, arena, d, "Subtype"), "Form") ||
        !bp_oc_visible(doc, arena, bp_dict_get(d, "OC")) ||
        !bp_read_rect(doc, arena, bp_dict_get_resolved(doc, arena, d, "BBox"), b)) {
        return false;
    }
    L->cache->formularios++;
    bp_pat_gstate dentro = *gs;
    bp_mat m;
    bp_val *mv = bp_dict_get_resolved(doc, arena, d, "Matrix");
    if (mv && bp_read_matrix(doc, arena, mv, &m)) dentro.ctm = bp_mat_mul(m, gs->ctm);

    bp_pat_path caja;
    memset(&caja, 0, sizeof(caja));
    bp_pp_rect(&caja, dentro.ctm, b[0], b[1], b[2] - b[0], b[3] - b[1]);
    bool bien = bp_pat_recortar(&caja, &dentro);
    L->cache->falta |= caja.falta;
    bp_pp_free(&caja);
    if (!bien) return false;

    bp_val *fres = bp_dict_get_resolved(doc, arena, d, "Resources");
    size_t n = 0;
    uint8_t *datos = bp_decode_contenido(doc, arena, x, &n);
    if (datos) bien = bp_pat_contenido(L, datos, n, fres && fres->type == BP_VAL_DICT ? fres : res, &dentro, nivel + 1);
    free(datos);
    return bien;
}

static bool bp_pat_de_color(const char *kw) {
    static const char *const n[] = {"g", "G", "rg", "RG", "k", "K", "cs", "CS", "sc", "SC", "scn", "SCN"};
    for (size_t i = 0; i < sizeof(n) / sizeof(n[0]); i++)
        if (strcmp(kw, n[i]) == 0) return true;
    return false;
}

/* cs y CS: *cs es 0, 1 o 2 en DeviceGray, DeviceRGB y DeviceCMYK, que empiezan en negro, y 3 en Pattern. Los demás los
 * lleva el intérprete: false. */
static bool bp_pat_cs(bp_pat_lector *L, const bp_val *res, const char *nombre, int *cs, float rgb[3], bool *es_patron) {
    static const char *const dispositivo[3] = {"DeviceGray", "DeviceRGB", "DeviceCMYK"};
    for (int i = 0; i < 3; i++) {
        if (strcmp(nombre, dispositivo[i]) != 0) continue;
        *cs = i;
        rgb[0] = rgb[1] = rgb[2] = 0.0f;
        *es_patron = false;
        return true;
    }
    *cs = 3;
    if (strcmp(nombre, "Pattern") == 0) return true;
    const bp_val *todos = res ? bp_dict_get_resolved(L->doc, L->arena, res, "ColorSpace") : NULL;
    const bp_val *v = todos ? bp_dict_get_resolved(L->doc, L->arena, todos, nombre) : NULL;
    if (v && v->type == BP_VAL_ARRAY && v->u.arr.len > 0) v = bp_resolve(L->doc, L->arena, v->u.arr.items[0]);
    return bp_val_is_name(v, "Pattern");
}

/* Lee el contenido de una celda, o de un formulario suyo, en L->node a partir del estado ini. false si pinta algo que
 * el árbol no representa exactamente. */
static bool bp_pat_contenido(bp_pat_lector *L, const uint8_t *stm_data, size_t stm_len, bp_val *res,
                             const bp_pat_gstate *ini, int nivel) {
    bp_doc *doc = L->doc;
    bp_arena *arena = L->arena;
    if (bp_cs_hay_defecto(doc, arena, res)) return false;
    bp_oc_revisar(doc, arena, res);
    /* en el montón: los patrones y formularios anidados llegan a mil niveles */
    struct { bp_pat_gstate gs[64]; bp_pat_operand ops[64]; } *pila = malloc(sizeof(*pila));
    if (!pila) {
        L->cache->falta = true;
        return false;
    }
    bp_pat_gstate *gs_stack = pila->gs;
    int gs_top = 0;
    gs_stack[0] = *ini;

    bp_pat_operand *ops = pila->ops;
    int n_ops = 0;
    bool in_array = false;
    int arr_start = 0;
    int arr_n = 0;          /* elementos del último array */
    bool recorte = false;   /* W o W* pendiente del operador que acaba la ruta */
    bool bien = true;

    bp_pat_path path;
    memset(&path, 0, sizeof(path));

    size_t pos = 0;
    while (bien) {
        bp_tok tok = bp_next_tok(stm_data, stm_len, &pos);
        if (tok.kind == BP_TOK_EOF) break;
        if (tok.kind == BP_TOK_NUM) {
            if (n_ops < 64) {
                ops[n_ops].is_name = false;
                ops[n_ops].num = tok.num;
                n_ops++;
            }
            continue;
        }
        if (tok.kind == BP_TOK_NAME) {
            if (n_ops < 64) {
                ops[n_ops].is_name = true;
                memcpy(ops[n_ops].name, tok.text, sizeof(ops[n_ops].name));
                n_ops++;
            }
            continue;
        }
        if (tok.kind == BP_TOK_ARRAY_START) {
            in_array = true;
            arr_start = n_ops;
            continue;
        }
        if (tok.kind == BP_TOK_ARRAY_END) {
            arr_n = in_array ? n_ops - arr_start : 0;
            if (arr_n > 0) {
                /* Keep only the base name if [/Pattern /DeviceRGB] */
                n_ops = arr_start + 1;
            }
            in_array = false;
            continue;
        }
        if (tok.kind != BP_TOK_OP) continue;

        bp_pat_gstate *gs = &gs_stack[gs_top];
        const char *kw = tok.text;
        bool rellena, par, traza, cierra;

        if (L->node->incoloro && bp_pat_de_color(kw)) {
            /* pinta con el color de quien usa el patrón (8.7.3.3) */
        } else if (strcmp(kw, "q") == 0) {
            if (gs_top < 63) {
                gs_stack[gs_top + 1] = gs_stack[gs_top];
                gs_top++;
            } else {
                bien = false;
            }
        } else if (strcmp(kw, "Q") == 0) {
            if (gs_top > 0) gs_top--;
        } else if (strcmp(kw, "cm") == 0 && n_ops >= 6) {
            bp_mat m = {
                ops[n_ops - 6].num, ops[n_ops - 5].num,
                ops[n_ops - 4].num, ops[n_ops - 3].num,
                ops[n_ops - 2].num, ops[n_ops - 1].num
            };
            gs->ctm = bp_mat_mul(m, gs->ctm);
        } else if (strcmp(kw, "w") == 0 && n_ops >= 1) {
            gs->line_width = ops[n_ops - 1].num;
        } else if (strcmp(kw, "J") == 0 && n_ops >= 1) {
            gs->line_cap = bp_pat_ent(ops[n_ops - 1].num);
        } else if (strcmp(kw, "j") == 0 && n_ops >= 1) {
            gs->line_join = bp_pat_ent(ops[n_ops - 1].num);
        } else if (strcmp(kw, "M") == 0 && n_ops >= 1) {
            gs->miter_limit = ops[n_ops - 1].num;
        } else if (strcmp(kw, "d") == 0 && n_ops >= 1) {
            gs->guiones = arr_n > 0;
        } else if (strcmp(kw, "gs") == 0 && n_ops >= 1 && ops[n_ops - 1].is_name) {
            bien = bp_pat_extgstate(L, res, ops[n_ops - 1].name, gs);
        } else if (strcmp(kw, "Do") == 0 && n_ops >= 1 && ops[n_ops - 1].is_name) {
            bien = bp_pat_formulario(L, res, ops[n_ops - 1].name, gs, nivel);
        } else if (strcmp(kw, "rg") == 0 && n_ops >= 3) {
            gs->fill_rgb[0] = bp_clampf((float)ops[n_ops - 3].num, 0.0f, 1.0f);
            gs->fill_rgb[1] = bp_clampf((float)ops[n_ops - 2].num, 0.0f, 1.0f);
            gs->fill_rgb[2] = bp_clampf((float)ops[n_ops - 1].num, 0.0f, 1.0f);
            gs->fill_is_pat = false;
            gs->fill_cs = 1;
        } else if (strcmp(kw, "RG") == 0 && n_ops >= 3) {
            gs->stroke_rgb[0] = bp_clampf((float)ops[n_ops - 3].num, 0.0f, 1.0f);
            gs->stroke_rgb[1] = bp_clampf((float)ops[n_ops - 2].num, 0.0f, 1.0f);
            gs->stroke_rgb[2] = bp_clampf((float)ops[n_ops - 1].num, 0.0f, 1.0f);
            gs->stroke_is_pat = false;
            gs->stroke_cs = 1;
        } else if (strcmp(kw, "g") == 0 && n_ops >= 1) {
            float v = bp_clampf((float)ops[n_ops - 1].num, 0.0f, 1.0f);
            gs->fill_rgb[0] = v; gs->fill_rgb[1] = v; gs->fill_rgb[2] = v;
            gs->fill_is_pat = false;
            gs->fill_cs = 0;
        } else if (strcmp(kw, "G") == 0 && n_ops >= 1) {
            float v = bp_clampf((float)ops[n_ops - 1].num, 0.0f, 1.0f);
            gs->stroke_rgb[0] = v; gs->stroke_rgb[1] = v; gs->stroke_rgb[2] = v;
            gs->stroke_is_pat = false;
            gs->stroke_cs = 0;
        } else if (strcmp(kw, "k") == 0 && n_ops >= 4) {
            double c[4] = {ops[n_ops-4].num, ops[n_ops-3].num, ops[n_ops-2].num, ops[n_ops-1].num};
            bp_basic_to_rgb(BP_CS_CMYK, c, &gs->fill_rgb[0], &gs->fill_rgb[1], &gs->fill_rgb[2]);
            gs->fill_is_pat = false;
            gs->fill_cs = 2;
        } else if (strcmp(kw, "K") == 0 && n_ops >= 4) {
            double c[4] = {ops[n_ops-4].num, ops[n_ops-3].num, ops[n_ops-2].num, ops[n_ops-1].num};
            bp_basic_to_rgb(BP_CS_CMYK, c, &gs->stroke_rgb[0], &gs->stroke_rgb[1], &gs->stroke_rgb[2]);
            gs->stroke_is_pat = false;
            gs->stroke_cs = 2;
        } else if (strcmp(kw, "cs") == 0 && n_ops >= 1 && ops[n_ops - 1].is_name) {
            bien = bp_pat_cs(L, res, ops[n_ops - 1].name, &gs->fill_cs, gs->fill_rgb, &gs->fill_is_pat);
        } else if (strcmp(kw, "CS") == 0 && n_ops >= 1 && ops[n_ops - 1].is_name) {
            bien = bp_pat_cs(L, res, ops[n_ops - 1].name, &gs->stroke_cs, gs->stroke_rgb, &gs->stroke_is_pat);
        } else if ((strcmp(kw, "scn") == 0 || strcmp(kw, "sc") == 0) && n_ops >= 1) {
            if (ops[n_ops - 1].is_name) {
                gs->fill_pat = bp_pat_hijo(L, res, ops, n_ops, gs->fill_rgb);
                gs->fill_is_pat = (gs->fill_pat != NULL);
                bien = !L->cache->rechazado;
            } else if (gs->fill_cs == 3 || n_ops < (gs->fill_cs == 2 ? 4 : gs->fill_cs == 1 ? 3 : 1)) {
                bien = false;
            } else {
                if (n_ops >= 4 && gs->fill_cs == 2) {
                    double c[4] = {ops[n_ops-4].num, ops[n_ops-3].num, ops[n_ops-2].num, ops[n_ops-1].num};
                    bp_basic_to_rgb(BP_CS_CMYK, c, &gs->fill_rgb[0], &gs->fill_rgb[1], &gs->fill_rgb[2]);
                } else if (n_ops >= 3 && gs->fill_cs == 1) {
                    gs->fill_rgb[0] = bp_clampf((float)ops[n_ops - 3].num, 0.0f, 1.0f);
                    gs->fill_rgb[1] = bp_clampf((float)ops[n_ops - 2].num, 0.0f, 1.0f);
                    gs->fill_rgb[2] = bp_clampf((float)ops[n_ops - 1].num, 0.0f, 1.0f);
                } else {
                    float v = bp_clampf((float)ops[n_ops - 1].num, 0.0f, 1.0f);
                    gs->fill_rgb[0] = v; gs->fill_rgb[1] = v; gs->fill_rgb[2] = v;
                }
                gs->fill_is_pat = false;
            }
        } else if ((strcmp(kw, "SCN") == 0 || strcmp(kw, "SC") == 0) && n_ops >= 1) {
            if (ops[n_ops - 1].is_name) {
                gs->stroke_pat = bp_pat_hijo(L, res, ops, n_ops, gs->stroke_rgb);
                gs->stroke_is_pat = (gs->stroke_pat != NULL);
                bien = !L->cache->rechazado;
            } else if (gs->stroke_cs == 3 || n_ops < (gs->stroke_cs == 2 ? 4 : gs->stroke_cs == 1 ? 3 : 1)) {
                bien = false;
            } else {
                if (n_ops >= 4 && gs->stroke_cs == 2) {
                    double c[4] = {ops[n_ops-4].num, ops[n_ops-3].num, ops[n_ops-2].num, ops[n_ops-1].num};
                    bp_basic_to_rgb(BP_CS_CMYK, c, &gs->stroke_rgb[0], &gs->stroke_rgb[1], &gs->stroke_rgb[2]);
                } else if (n_ops >= 3 && gs->stroke_cs == 1) {
                    gs->stroke_rgb[0] = bp_clampf((float)ops[n_ops - 3].num, 0.0f, 1.0f);
                    gs->stroke_rgb[1] = bp_clampf((float)ops[n_ops - 2].num, 0.0f, 1.0f);
                    gs->stroke_rgb[2] = bp_clampf((float)ops[n_ops - 1].num, 0.0f, 1.0f);
                } else {
                    float v = bp_clampf((float)ops[n_ops - 1].num, 0.0f, 1.0f);
                    gs->stroke_rgb[0] = v; gs->stroke_rgb[1] = v; gs->stroke_rgb[2] = v;
                }
                gs->stroke_is_pat = false;
            }
        } else if (strcmp(kw, "m") == 0 && n_ops >= 2) {
            double x, y;
            bp_mat_apply(gs->ctm, ops[n_ops - 2].num, ops[n_ops - 1].num, &x, &y);
            bp_pp_move(&path, x, y);
        } else if (strcmp(kw, "l") == 0 && n_ops >= 2) {
            double x, y;
            bp_mat_apply(gs->ctm, ops[n_ops - 2].num, ops[n_ops - 1].num, &x, &y);
            bien = bp_pat_abierta(&path);
            bp_pp_line(&path, x, y);
        } else if (strcmp(kw, "c") == 0 && n_ops >= 6 && path.has_cur) {
            bien = bp_pat_abierta(&path);
            double x1, y1, x2, y2, x3, y3;
            bp_mat_apply(gs->ctm, ops[n_ops - 6].num, ops[n_ops - 5].num, &x1, &y1);
            bp_mat_apply(gs->ctm, ops[n_ops - 4].num, ops[n_ops - 3].num, &x2, &y2);
            bp_mat_apply(gs->ctm, ops[n_ops - 2].num, ops[n_ops - 1].num, &x3, &y3);
            bp_pp_curva(&path, fmax(L->node->xstep, L->node->ystep), x1, y1, x2, y2, x3, y3);
        } else if (strcmp(kw, "v") == 0 && n_ops >= 4 && path.has_cur) {
            bien = bp_pat_abierta(&path);
            double x2, y2, x3, y3;
            bp_mat_apply(gs->ctm, ops[n_ops - 4].num, ops[n_ops - 3].num, &x2, &y2);
            bp_mat_apply(gs->ctm, ops[n_ops - 2].num, ops[n_ops - 1].num, &x3, &y3);
            bp_pp_curva(&path, fmax(L->node->xstep, L->node->ystep), path.cur_x, path.cur_y, x2, y2, x3, y3);
        } else if (strcmp(kw, "y") == 0 && n_ops >= 4 && path.has_cur) {
            bien = bp_pat_abierta(&path);
            double x1, y1, x3, y3;
            bp_mat_apply(gs->ctm, ops[n_ops - 4].num, ops[n_ops - 3].num, &x1, &y1);
            bp_mat_apply(gs->ctm, ops[n_ops - 2].num, ops[n_ops - 1].num, &x3, &y3);
            bp_pp_curva(&path, fmax(L->node->xstep, L->node->ystep), x1, y1, x3, y3, x3, y3);
        } else if (strcmp(kw, "h") == 0) {
            bp_pp_close(&path);
        } else if (strcmp(kw, "re") == 0 && n_ops >= 4) {
            bp_pp_rect(&path, gs->ctm, ops[n_ops - 4].num, ops[n_ops - 3].num, ops[n_ops - 2].num, ops[n_ops - 1].num);
        } else if (strcmp(kw, "W") == 0 || strcmp(kw, "W*") == 0) {
            recorte = true; /* en un rectángulo las dos reglas dan lo mismo */
        } else if (bp_pat_pinta(kw, &rellena, &par, &traza, &cierra)) {
            if (cierra) bp_pp_close(&path);
            if (rellena) bien = bp_emit_pat_fill(L->node, arena, &path, gs, par);
            if (bien && traza) bien = bp_emit_pat_stroke(L->node, arena, &path, gs);
            if (bien && recorte) bien = bp_pat_recortar(&path, gs);
            recorte = false;
            bp_pp_reset(&path);
            if (arena->total > BP_PAT_ARBOL_MAX) bien = false;
        } else {
            bien = bp_pat_sin_efecto(doc, kw);
        }

        n_ops = 0;
        arr_n = 0;
    }

    L->cache->falta |= path.falta;
    bp_pp_free(&path);
    free(pila);
    return bien;
}

static bool bp_pat_culpa(const bp_pat_cache *c, const bp_arena *arena, int depth) {
    if (c->falta || arena->falta || (arena->lee && arena->lee->falta) || (arena->sueltos && arena->sueltos->falta)) return false;
    return (c->formularios < BP_PAT_FORM_MAX && arena->total <= BP_PAT_ARBOL_MAX) || depth == 0;
}

/* ¿Tapa b, pintada después con el mismo patrón, todo lo de a? */
static bool bp_pat_repite(const bp_pat_op *a, const bp_pat_op *b) {
    if (a->child != b->child) return false;
    if (b->kind == BP_PAT_OP_RECT_PAT) return b->x0 <= a->x0 && b->y0 <= a->y0 && b->x1 >= a->x1 && b->y1 >= a->y1;
    return a->kind == b->kind && a->x0 == b->x0 && a->y0 == b->y0 && a->x1 == b->x1 && a->y1 == b->y1 && a->even_odd == b->even_odd &&
           a->n_pts == b->n_pts && a->n_subs == b->n_subs && memcmp(a->pts, b->pts, (size_t)a->n_pts * sizeof(*a->pts)) == 0 &&
           (a->n_subs == 0 || memcmp(a->subs, b->subs, (size_t)a->n_subs * sizeof(*a->subs)) == 0);
}

/* Quita las figuras rellenas con un patrón que otra posterior tapa con el mismo. Las dos pintan lo mismo en el mismo sitio,
 * huecos incluidos (bp_pat_ya_visto), así que la de debajo no se ve. */
static void bp_pat_quitar_repetidas(bp_pat_node *node) {
    int n = 0;
    for (int i = 0; i < node->n_ops; i++) {
        bool repetida = false;
        if (node->ops[i].child) {
            const int hasta = node->n_ops - i > BP_PAT_IGUALES ? i + 1 + BP_PAT_IGUALES : node->n_ops;
            for (int k = i + 1; k < hasta && !repetida; k++) repetida = bp_pat_repite(&node->ops[i], &node->ops[k]);
        }
        if (repetida) continue;
        if (n != i) node->ops[n] = node->ops[i];
        n++;
    }
    node->n_ops = n;
}

/* Lo que pinta una celda, dentro de su /BBox, y si se queda en su paso. */
static void bp_pat_tinta(bp_pat_node *node) {
    node->ops_within_cell = true;
    node->tx0 = node->ty0 = 1e300;
    node->tx1 = node->ty1 = -1e300;
    for (int i = 0; i < node->n_ops; i++) {
        const bp_pat_op *op = &node->ops[i];
        if (op->x0 < node->bx0 - 1e-6 || op->x1 > node->bx0 + node->xstep + 1e-6 ||
            op->y0 < node->by0 - 1e-6 || op->y1 > node->by0 + node->ystep + 1e-6) {
            node->ops_within_cell = false;
        }
        node->tx0 = fmin(node->tx0, fmax(op->x0, node->bx0));
        node->ty0 = fmin(node->ty0, fmax(op->y0, node->by0));
        node->tx1 = fmax(node->tx1, fmin(op->x1, node->bx1));
        node->ty1 = fmax(node->ty1, fmin(op->y1, node->by1));
    }
}

/* ¿Está lo que pinta a demasiadas celdas del origen de su /BBox? */
static bool bp_pat_lejos(const bp_pat_node *node) {
    return !node->ops_within_cell && (!(fabs(node->tx0 - node->bx0) * node->inv_xstep <= BP_PAT_LEJOS) ||
                                      !(fabs(node->ty0 - node->by0) * node->inv_ystep <= BP_PAT_LEJOS));
}

/* La /BBox solo recorta: el mosaico es el mismo con la caja de lo que la celda pinta dentro de ella. Con una desmesurada, de
 * otro modo cada punto cae en millones de celdas, casi todas vacías en él. */
static void bp_pat_cenir(bp_pat_node *node) {
    double c[4] = {1e300, 1e300, -1e300, -1e300};
    for (int i = 0; i < node->n_ops; i++) {
        const bp_pat_op *op = &node->ops[i];
        const double x0 = fmax(op->x0, node->bx0), y0 = fmax(op->y0, node->by0);
        const double x1 = fmin(op->x1, node->bx1), y1 = fmin(op->y1, node->by1);
        if (!(x0 <= x1) || !(y0 <= y1)) continue; /* fuera de la /BBox */
        c[0] = fmin(c[0], x0);
        c[1] = fmin(c[1], y0);
        c[2] = fmax(c[2], x1);
        c[3] = fmax(c[3], y1);
    }
    if (!(c[0] <= c[2])) { /* no pinta nada */
        node->n_ops = 0;
        c[0] = c[1] = 0.0;
        c[2] = node->xstep;
        c[3] = node->ystep;
    }
    node->bx0 = c[0];
    node->by0 = c[1];
    node->bx1 = c[2];
    node->by1 = c[3];
    node->cell_x1 = c[0] + node->xstep;
    node->cell_y1 = c[1] + node->ystep;
    bp_pat_tinta(node);
}

static bp_pat_node *bp_parse_pattern_node(bp_doc *doc, bp_arena *arena, const bp_val *pat_stm,
                                          const float color[3], bp_pat_cache *cache, int depth) {
    if (depth > 128 || cache->rechazado) return NULL;
    if (!bp_pila_para_otro(doc, BP_PILA_OBJETOS)) { /* cada nivel, unos 5 KB */
        cache->rechazado = true;
        return NULL;
    }
    bp_val *resolved = bp_resolve(doc, arena, (bp_val *)pat_stm);
    if (!resolved || resolved->type != BP_VAL_STREAM) return NULL;

    int obj_num = resolved->u.stream.obj_num;
    int *rechazado = obj_num > 0 ? &doc->pat_rechazados[obj_num % 4096] : NULL;
    if (rechazado && __atomic_load_n(rechazado, __ATOMIC_RELAXED) == obj_num) { /* ya se leyó, desde aquí o desde otro */
        cache->rechazado = true;
        return NULL;
    }
    bp_pat_node *cached = bp_pat_cache_find(cache, obj_num, color);
    if (cached) {
        if (cached->computing) return NULL;
        return cached;
    }

    bp_val *dict = resolved->u.stream.dict;
    if (!dict || dict->type != BP_VAL_DICT) return NULL;

    int pat_type = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "PatternType"), 1);
    if (pat_type != 1) return NULL;

    double bbox[4] = {0.0, 0.0, 1.0, 1.0};
    bp_val *bbox_val = bp_dict_get_resolved(doc, arena, dict, "BBox");
    if (bbox_val) {
        bp_read_rect(doc, arena, bbox_val, bbox);
        if (bbox[0] > bbox[2]) { double t = bbox[0]; bbox[0] = bbox[2]; bbox[2] = t; }
        if (bbox[1] > bbox[3]) { double t = bbox[1]; bbox[1] = bbox[3]; bbox[3] = t; }
    }

    double xstep = fabs(bp_val_num(bp_dict_get_resolved(doc, arena, dict, "XStep"), bbox[2] - bbox[0]));
    double ystep = fabs(bp_val_num(bp_dict_get_resolved(doc, arena, dict, "YStep"), bbox[3] - bbox[1]));
    if (xstep <= 1e-30) xstep = fabs(bbox[2] - bbox[0]);
    if (ystep <= 1e-30) ystep = fabs(bbox[3] - bbox[1]);
    if (xstep <= 1e-30 || ystep <= 1e-30) return NULL;

    bp_mat mat = bp_mat_identity();
    bp_val *mat_val = bp_dict_get_resolved(doc, arena, dict, "Matrix");
    if (mat_val) bp_read_matrix(doc, arena, mat_val, &mat);
    mat = bp_pat_acercar(mat, xstep, ystep);

    bp_pat_node *node = (bp_pat_node *)bp_arena_alloc(arena, sizeof(bp_pat_node));
    if (!node) return NULL;
    memset(node, 0, sizeof(*node));
    node->obj_num = obj_num;
    node->bx0 = bbox[0]; node->by0 = bbox[1];
    node->bx1 = bbox[2]; node->by1 = bbox[3];
    node->xstep = xstep;
    node->ystep = ystep;
    node->inv_xstep = 1.0 / xstep;
    node->inv_ystep = 1.0 / ystep;
    node->cell_x1 = bbox[0] + xstep;
    node->cell_y1 = bbox[1] + ystep;
    node->cutoff_pstep = 0.6 * (xstep < ystep ? xstep : ystep);
    node->matrix = mat;
    node->has_inv = bp_mat_invert(mat, &node->inv_matrix);
    node->all_rects = true;
    node->ops_within_cell = true;
    node->pisadas = 1.0;
    node->computing = true;
    node->incoloro = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "PaintType"), 1) == 2;
    memcpy(node->color, color, sizeof(node->color));

    bp_pat_cache_add(cache, arena, node);

    bp_val *res = bp_dict_get_resolved(doc, arena, dict, "Resources");

    size_t stm_len = 0;
    uint8_t *stm_data = bp_decode_contenido(doc, arena, resolved, &stm_len);
    if (stm_data) {
        bp_pat_gstate ini;
        memset(&ini, 0, sizeof(ini));
        ini.ctm = bp_mat_identity();
        ini.line_width = 1.0;
        ini.miter_limit = 10.0;
        ini.clip[0] = ini.clip[1] = -1e300;
        ini.clip[2] = ini.clip[3] = 1e300;
        if (node->incoloro) {
            memcpy(ini.fill_rgb, color, sizeof(ini.fill_rgb));
            memcpy(ini.stroke_rgb, color, sizeof(ini.stroke_rgb));
        }
        bp_pat_lector L = {doc, arena, cache, node, depth};
        if (!bp_pat_contenido(&L, stm_data, stm_len, res, &ini, 0)) cache->rechazado = true;
        free(stm_data);
        if (cache->rechazado) {
            if (rechazado && bp_pat_culpa(cache, arena, depth) && !bp_dec_dudar(doc))
                __atomic_store_n(rechazado, obj_num, __ATOMIC_RELAXED);
            return NULL;
        }
    }

    /* Las celdas se pisan si lo que pinta una, y no solo su /BBox, sale del paso. */
    bp_pat_tinta(node);
    if (bp_pat_lejos(node)) bp_pat_cenir(node);
    bp_pat_quitar_repetidas(node);
    bp_pat_iguales(node, ++cache->vuelta);
    double hijo = 0.0;
    int fin = 0; /* de los opacos, a lo sumo uno */
    node->llano = true;
    for (int i = 0; i < node->n_ops; i++) {
        const bp_pat_node *h = node->ops[i].child;
        if (!h) continue;
        hijo = fmax(hijo, h->peso);
        if (node->hondo < h->hondo) node->hondo = h->hondo;
        node->pisadas = fmax(node->pisadas, h->pisadas);
        node->hijos_varios = node->hijos_varios || (h->vario && h->has_inv);
        if (!h->has_transparency && fin < h->visitas) fin = h->visitas;
        node->llano = node->llano && h->llano && (!h->has_transparency || node->ops[i].igual < 0);
    }
    node->hondo++;
    node->visitas = 1 + fin + bp_pat_visitas_hijos(node, &cache->vuelta);
    if (node->visitas > BP_PAT_COTA) node->visitas = BP_PAT_COTA;
    node->llano = node->llano && node->visitas <= BP_PAT_VISITAS;
    bp_pat_rej_hacer(node, arena);
    node->peso += hijo;
    if (!node->ops_within_cell) {
        node->pisadas *= fmax((node->tx1 - node->tx0) * node->inv_xstep, 1.0) *
                         fmax((node->ty1 - node->ty0) * node->inv_ystep, 1.0);
    }
    if (!(node->pisadas <= BP_PAT_PISADAS) || bp_pat_lejos(node)) {
        cache->rechazado = true; /* demasiadas en cada punto, o demasiado lejos: mejor pintarlas una vez */
        if (rechazado && bp_pat_culpa(cache, arena, depth) && !bp_dec_dudar(doc))
            __atomic_store_n(rechazado, obj_num, __ATOMIC_RELAXED);
        return NULL;
    }

    if (!cache->moldes) cache->moldes = bp_pz_moldes_nuevos(arena);
    node->pa_moldes = cache->moldes;
    if (!cache->pv_queda && node->hijos_varios) {
        cache->pv_queda = (int *)bp_arena_alloc(arena, sizeof(int));
        if (cache->pv_queda) *cache->pv_queda = BP_PV_ARBOL;
    }
    node->pv_queda = cache->pv_queda;
    bp_pa_preparar(node, arena);
    node->vario = bp_pv_vario(node);
    node->tosca = node->hijos_varios && !node->pa_ok;
    node->hay_toscas = node->tosca;
    for (int i = 0; i < node->n_ops && !node->hay_toscas; i++) node->hay_toscas = node->ops[i].child && node->ops[i].child->hay_toscas;
    if (node->pa_piezas) bp_pa_dar_media(node);
    else if (depth > 0) bp_pat_compute_mean(node);
    else node->sin_media = true; /* cuesta diez mil muestras, y puede que no se pinte con él */

    node->computing = false;
    return node;
}

static inline double bp_wrap_cell(double u, double bx0, double cell_max,
                                  double period, double inv_period) {
    /* Fast path preserves full precision near 0 (critical for extreme 10^20 zoom!) */
    if (u >= bx0 && u < cell_max) return u;
    double k = floor((u - bx0) * inv_period);
    double r = u - k * period;
    if (r < bx0) r += period;
    if (r >= cell_max) r -= period;
    return r;
}

static inline bool bp_box_inside_rect(double bx0, double by0, double bx1, double by1,
                                      double rx0, double ry0, double rx1, double ry1) {
    return bx0 >= rx0 && bx1 <= rx1 && by0 >= ry0 && by1 <= ry1;
}

/* Dónde está el rectángulo respecto al relleno de polígono op: 1, dentro; 0, fuera; -1 si lo toca algún lado. */
static int bp_pat_caja_en_poly(const bp_pat_op *op, double bx0, double by0, double bx1, double by1) {
    const double lo[2] = {bx0, by0}, hi[2] = {bx1, by1};
    if (bx1 < op->x0 || bx0 > op->x1 || by1 < op->y0 || by0 > op->y1) return 0;
    for (int e = 0; e < op->franja[op->n_franjas]; e++) {
        const double *s = op->aristas + (size_t)e * 4u;
        const double dx = s[2] - s[0], dy = s[3] - s[1];
        bool toca = true;
        for (int k = 0; k < 2 && toca; k++) toca = fmin(s[k], s[k + 2]) <= hi[k] && fmax(s[k], s[k + 2]) >= lo[k];
        const double d = dx * (0.5 * (by0 + by1) - s[1]) - dy * (0.5 * (bx0 + bx1) - s[0]);
        if (toca && fabs(d) <= 0.5 * (fabs(dx) * (by1 - by0) + fabs(dy) * (bx1 - bx0)) * (1.0 + 1e-9)) return -1;
    }
    return bp_pat_point_in_poly(op, 0.5 * (bx0 + bx1), 0.5 * (by0 + by1)) ? 1 : 0;
}

/* ¿No pinta nada op en el rectángulo? (true solo si es seguro) */
static inline bool bp_box_fuera_op(const bp_pat_op *op, double bx0, double by0, double bx1, double by1) {
    if (bx1 < op->x0 || bx0 > op->x1 || by1 < op->y0 || by0 > op->y1) return true;
    return (op->kind == BP_PAT_OP_POLY_FILL || op->kind == BP_PAT_OP_POLY_PAT) &&
           bp_pat_caja_en_poly(op, bx0, by0, bx1, by1) == 0;
}

#include "patrones/kripta_patron_curvas.inc"

static inline bool bp_box_inside_op(const bp_pat_op *op, double bx0, double by0, double bx1, double by1) {
    switch (op->kind) {
        case BP_PAT_OP_RECT_FILL:
        case BP_PAT_OP_RECT_PAT:
            return bp_box_inside_rect(bx0, by0, bx1, by1, op->x0, op->y0, op->x1, op->y1);
        case BP_PAT_OP_RECT_STROKE:
            if (!bp_box_inside_rect(bx0, by0, bx1, by1, op->x0, op->y0, op->x1, op->y1)) return false;
            if (op->ix0 >= op->ix1 || op->iy0 >= op->iy1) return true;
            /* Strictly inside one of the 4 border strips */
            return (bx1 <= op->ix0) || (bx0 >= op->ix1) || (by1 <= op->iy0) || (by0 >= op->iy1);
        case BP_PAT_OP_POLY_FILL:
        case BP_PAT_OP_POLY_PAT:
            return bp_pat_caja_en_poly(op, bx0, by0, bx1, by1) == 1;
        default:
            return false;
    }
}

/* La media con la que se ve p, el hijo de op, si no se baja a él, o NULL si es la suya. La mirada mide huella veces los pasos
 * (ux, uy) y (vx, vy), que van en el espacio de p. Como en bp_pa_color_hoja: si la figura es mayor que ella, dentro se ven
 * celdas enteras del hijo. */
static inline const float *bp_pat_vista(const bp_pat_op *op, const bp_pat_node *p, double ux, double uy, double vx, double vy,
                                        double huella) {
    if (!op || !op->con_vista) return NULL;
    const bp_mat m = p->matrix;
    const double w = op->x1 - op->x0, h = op->y1 - op->y0, k = huella * huella; /* sin raíces: va en cada muestra */
    const double ax = m.a * ux + m.c * uy, ay = m.b * ux + m.d * uy, bx = m.a * vx + m.c * vy, by = m.b * vx + m.d * vy;
    if (w * w > k * (ax * ax + bx * bx) && h * h > k * (ay * ay + by * by)) return NULL;
    return op->vista;
}

static inline bool bp_pat_eval_uniform_box(const bp_pat_node *p,
                                           double u, double v,
                                           double lux, double luy,
                                           double lvx, double lvy,
                                           double pstep,
                                           double hx, double hy,
                                           float *out_pm_rgb, float *out_a) {
    const bp_pat_op *por = NULL; /* la figura por la que se ha llegado a p */
    for (int depth = 0; depth < 128; depth++) {
        if (pstep >= p->cutoff_pstep) {
            const float *vista = bp_pat_vista(por, p, lux, luy, lvx, lvy, 1.0);
            if (vista) {
                memcpy(out_pm_rgb, vista, 3 * sizeof(float));
                *out_a = vista[3];
                return true;
            }
            float ca = p->mean_a;
            out_pm_rgb[0] = p->mean_rgb[0] * ca;
            out_pm_rgb[1] = p->mean_rgb[1] * ca;
            out_pm_rgb[2] = p->mean_rgb[2] * ca;
            *out_a = ca;
            return true;
        }
        if (!p->ops_within_cell) return false;

        double wu = bp_wrap_cell(u, p->bx0, p->cell_x1, p->xstep, p->inv_xstep);
        double wv = bp_wrap_cell(v, p->by0, p->cell_y1, p->ystep, p->inv_ystep);

        double vx0 = wu - hx, vx1 = wu + hx;
        double vy0 = wv - hy, vy1 = wv + hy;
        if (vx0 <= p->bx0 || vx1 >= p->cell_x1 ||
            vy0 <= p->by0 || vy1 >= p->cell_y1 ||
            vx1 > p->bx1 || vy1 > p->by1) {
            return false;
        }

        bool descended = false;
        bp_pat_rec rec;
        bp_pat_rec_desde(&rec, p, p->n_ops - 1, vx0, vy0, vx1, vy1);
        for (int i = bp_pat_rec_sigue(&rec); i >= 0; i = bp_pat_rec_sigue(&rec)) {
            const bp_pat_op *op = &p->ops[i];
            if (vx1 < op->x0 || vx0 > op->x1 || vy1 < op->y0 || vy0 > op->y1) continue;

            if (op->kind == BP_PAT_OP_RECT_FILL) {
                if (vx0 >= op->x0 && vx1 <= op->x1 && vy0 >= op->y0 && vy1 <= op->y1) {
                    out_pm_rgb[0] = op->rgb[0];
                    out_pm_rgb[1] = op->rgb[1];
                    out_pm_rgb[2] = op->rgb[2];
                    *out_a = 1.0f;
                    return true;
                }
                return false;
            }
            if (op->kind == BP_PAT_OP_RECT_PAT) {
                if (vx0 >= op->x0 && vx1 <= op->x1 && vy0 >= op->y0 && vy1 <= op->y1) {
                    const bp_pat_node *ch = op->child;
                    if (ch->has_inv && !ch->has_transparency) {
                        bp_mat im = ch->inv_matrix;
                        por = op;
                        u = im.a * wu + im.c * wv + im.e;
                        v = im.b * wu + im.d * wv + im.f;
                        double nux = im.a * lux + im.c * luy;
                        double nuy = im.b * lux + im.d * luy;
                        double nvx = im.a * lvx + im.c * lvy;
                        double nvy = im.b * lvx + im.d * lvy;
                        lux = nux; luy = nuy; lvx = nvx; lvy = nvy;
                        pstep = 0.5 * (sqrt(lux * lux + luy * luy) + sqrt(lvx * lvx + lvy * lvy));
                        double nhx = fabs(im.a) * hx + fabs(im.c) * hy;
                        double nhy = fabs(im.b) * hx + fabs(im.d) * hy;
                        hx = nhx; hy = nhy;
                        p = ch;
                        descended = true;
                        break;
                    }
                }
                return false;
            }
            return false;
        }

        if (!descended) {
            out_pm_rgb[0] = 0.0f;
            out_pm_rgb[1] = 0.0f;
            out_pm_rgb[2] = 0.0f;
            *out_a = 0.0f;
            return true;
        }
    }
    return false;
}

/* Lo que se ve de root en (ox, oy). llano: el de root, que se ahorra las cuentas de vistos y de visitas. Devuelve los nodos que ha
 * recorrido, o 0 si es llano. */
static inline __attribute__((always_inline)) int bp_pat_muestra(const bp_pat_node *root, double ox, double oy, double ux, double uy,
                                                                double vx, double vy, double root_pstep, double huella,
                                                                float *out_pm_rgb, float *out_a, const bool llano) {
    typedef struct bp_eval_frame {
        const bp_pat_node *pat;
        double u, v;
        double ux, uy, vx, vy;
        double pstep;
        int op_idx, kx, ky;
        uint64_t vistos;
    } bp_eval_frame;

    bp_eval_frame stack[128];
    int sp = 0, visitas = 0;

    const bp_pat_node *p = root;
    double u = ox, v = oy;
    double lux = ux, luy = uy, lvx = vx, lvy = vy;
    double pstep = root_pstep;
    int op_idx = p->n_ops - 1;
    int kx = INT_MAX, ky = 0; /* celda en la que se va, si se pisan; INT_MAX, por empezar */
    uint64_t vistos = BP_PAT_SUELTO; /* los hijos de p que ya se han visto en esa celda */

    float acc_r = 0.0f, acc_g = 0.0f, acc_b = 0.0f, acc_a = 0.0f;
    const bp_pat_op *por = NULL; /* la figura por la que se ha llegado a p */

    for (;;) {
        if (!llano) visitas++;
        if (op_idx == p->n_ops - 1 && (pstep >= p->cutoff_pstep || (!llano && visitas > BP_PAT_FONDO))) {
            const float *vista = bp_pat_vista(por, p, lux, luy, lvx, lvy, huella);
            float rem = 1.0f - acc_a;
            float ca = p->mean_a;
            if (vista) {
                acc_r += rem * vista[0];
                acc_g += rem * vista[1];
                acc_b += rem * vista[2];
                ca = vista[3];
            } else {
                acc_r += rem * p->mean_rgb[0] * ca;
                acc_g += rem * p->mean_rgb[1] * ca;
                acc_b += rem * p->mean_rgb[2] * ca;
            }
            acc_a += rem * ca;
            if (acc_a >= 0.99999f || sp == 0) break;
            sp--;
            p = stack[sp].pat;
            u = stack[sp].u; v = stack[sp].v;
            lux = stack[sp].ux; luy = stack[sp].uy;
            lvx = stack[sp].vx; lvy = stack[sp].vy;
            pstep = stack[sp].pstep;
            op_idx = stack[sp].op_idx;
            kx = stack[sp].kx; ky = stack[sp].ky;
            if (!llano) vistos = stack[sp].vistos;
            continue;
        }

        double wu = bp_wrap_cell(u, p->bx0, p->cell_x1, p->xstep, p->inv_xstep);
        double wv = bp_wrap_cell(v, p->by0, p->cell_y1, p->ystep, p->inv_ystep);

        bool descended = false;
        bool finished_opaque = false;

        if (p->ops_within_cell) {
            if (wu <= p->bx1 && wv <= p->by1) {
                bp_pat_rec rec;
                bp_pat_rec_desde(&rec, p, op_idx, wu, wv, wu, wv);
                for (op_idx = bp_pat_rec_sigue(&rec); op_idx >= 0; op_idx = bp_pat_rec_sigue(&rec)) {
                    const bp_pat_op *op = &p->ops[op_idx];
                    if (wu < op->x0 || wu > op->x1 || wv < op->y0 || wv > op->y1) continue;
                    if (!llano && bp_pat_repetida(p, op_idx, vistos, wu, wv)) continue;
                    if (op->kind == BP_PAT_OP_RECT_FILL) {
                        float rem = 1.0f - acc_a;
                        acc_r += rem * op->rgb[0];
                        acc_g += rem * op->rgb[1];
                        acc_b += rem * op->rgb[2];
                        acc_a = 1.0f;
                        finished_opaque = true;
                        break;
                    }
                    if (op->kind == BP_PAT_OP_RECT_PAT) {
                        const bp_pat_node *ch = op->child;
                        if (ch->has_inv && sp < 127) {
                            if (op_idx > 0 && ch->has_transparency) {
                                stack[sp].pat = p;
                                stack[sp].u = u; stack[sp].v = v;
                                stack[sp].ux = lux; stack[sp].uy = luy;
                                stack[sp].vx = lvx; stack[sp].vy = lvy;
                                stack[sp].pstep = pstep;
                                stack[sp].op_idx = op_idx - 1;
                                stack[sp].kx = INT_MAX; stack[sp].ky = 0;
                                if (!llano) stack[sp].vistos = vistos | op->bit;
                                sp++;
                            }
                            bp_mat im = ch->inv_matrix;
                            double nu = im.a * wu + im.c * wv + im.e;
                            double nv = im.b * wu + im.d * wv + im.f;
                            double nux = im.a * lux + im.c * luy;
                            double nuy = im.b * lux + im.d * luy;
                            double nvx = im.a * lvx + im.c * lvy;
                            double nvy = im.b * lvx + im.d * lvy;
                            p = ch;
                            u = nu; v = nv;
                            lux = nux; luy = nuy; lvx = nvx; lvy = nvy;
                            pstep = 0.5 * (sqrt(lux * lux + luy * luy) + sqrt(lvx * lvx + lvy * lvy));
                            por = op;
                            op_idx = p->n_ops - 1;
                            vistos = BP_PAT_SUELTO;
                            descended = true;
                            break;
                        }
                        continue;
                    }
                    if (!bp_pat_op_hits(op, wu, wv)) continue;
                    if (op->kind == BP_PAT_OP_POLY_PAT) {
                        const bp_pat_node *ch = op->child;
                        if (ch->has_inv && sp < 127) {
                            if (op_idx > 0 && ch->has_transparency) {
                                stack[sp].pat = p;
                                stack[sp].u = u; stack[sp].v = v;
                                stack[sp].ux = lux; stack[sp].uy = luy;
                                stack[sp].vx = lvx; stack[sp].vy = lvy;
                                stack[sp].pstep = pstep;
                                stack[sp].op_idx = op_idx - 1;
                                stack[sp].kx = INT_MAX; stack[sp].ky = 0;
                                if (!llano) stack[sp].vistos = vistos | op->bit;
                                sp++;
                            }
                            bp_mat im = ch->inv_matrix;
                            double nu = im.a * wu + im.c * wv + im.e;
                            double nv = im.b * wu + im.d * wv + im.f;
                            double nux = im.a * lux + im.c * luy;
                            double nuy = im.b * lux + im.d * luy;
                            double nvx = im.a * lvx + im.c * lvy;
                            double nvy = im.b * lvx + im.d * lvy;
                            p = ch;
                            u = nu; v = nv;
                            lux = nux; luy = nuy; lvx = nvx; lvy = nvy;
                            pstep = 0.5 * (sqrt(lux * lux + luy * luy) + sqrt(lvx * lvx + lvy * lvy));
                            por = op;
                            op_idx = p->n_ops - 1;
                            vistos = BP_PAT_SUELTO;
                            descended = true;
                            break;
                        }
                    } else {
                        float rem = 1.0f - acc_a;
                        acc_r += rem * op->rgb[0];
                        acc_g += rem * op->rgb[1];
                        acc_b += rem * op->rgb[2];
                        acc_a = 1.0f;
                        finished_opaque = true;
                        break;
                    }
                }
            }
        } else {
            /* Las celdas se pisan: cada una se pinta entera sobre las anteriores, por filas crecientes y, en cada fila,
             * por columnas crecientes, como en kripta_patron_mosaico.inc. De arriba abajo, al revés. */
            int kx0, kx1, ky0, ky1;
            bp_pat_celdas(wu, p->tx0, p->tx1, p->inv_xstep, &kx0, &kx1);
            bp_pat_celdas(wv, p->ty0, p->ty1, p->inv_ystep, &ky0, &ky1);
            if (kx == INT_MAX) { kx = kx1; ky = ky1; }
            for (; ky >= ky0; ky--, kx = kx1, op_idx = p->n_ops - 1, vistos = BP_PAT_SUELTO) {
                const double tv = wv - (double)ky * p->ystep;
                for (; kx >= kx0; kx--, op_idx = p->n_ops - 1, vistos = BP_PAT_SUELTO) {
                    const double tu = wu - (double)kx * p->xstep;
                    const bp_pat_op *op = NULL;
                    bp_pat_rec rec;
                    bp_pat_rec_desde(&rec, p, op_idx, tu, tv, tu, tv);
                    for (op_idx = bp_pat_rec_sigue(&rec); op_idx >= 0; op_idx = bp_pat_rec_sigue(&rec)) {
                        op = &p->ops[op_idx];
                        if (!llano && bp_pat_repetida(p, op_idx, vistos, tu, tv)) continue;
                        if (bp_pat_op_hits(op, tu, tv) && (!op->child || (op->child->has_inv && sp < 127))) break;
                    }
                    if (op_idx < 0) continue;
                    if (op->kind != BP_PAT_OP_RECT_PAT && op->kind != BP_PAT_OP_POLY_PAT) {
                        float rem = 1.0f - acc_a;
                        acc_r += rem * op->rgb[0];
                        acc_g += rem * op->rgb[1];
                        acc_b += rem * op->rgb[2];
                        acc_a = 1.0f;
                        finished_opaque = true;
                        break;
                    }
                    const bp_pat_node *ch = op->child;
                    if (ch->has_transparency) {
                        stack[sp].pat = p;
                        stack[sp].u = u; stack[sp].v = v;
                        stack[sp].ux = lux; stack[sp].uy = luy;
                        stack[sp].vx = lvx; stack[sp].vy = lvy;
                        stack[sp].pstep = pstep;
                        stack[sp].op_idx = op_idx - 1;
                        stack[sp].kx = kx; stack[sp].ky = ky;
                        if (!llano) stack[sp].vistos = vistos | op->bit;
                        sp++;
                    }
                    bp_mat im = ch->inv_matrix;
                    double nu = im.a * tu + im.c * tv + im.e;
                    double nv = im.b * tu + im.d * tv + im.f;
                    double nux = im.a * lux + im.c * luy;
                    double nuy = im.b * lux + im.d * luy;
                    double nvx = im.a * lvx + im.c * lvy;
                    double nvy = im.b * lvx + im.d * lvy;
                    p = ch;
                    u = nu; v = nv;
                    lux = nux; luy = nuy; lvx = nvx; lvy = nvy;
                    pstep = 0.5 * (sqrt(lux * lux + luy * luy) + sqrt(lvx * lvx + lvy * lvy));
                    por = op;
                    descended = true;
                    break;
                }
                if (descended || finished_opaque) break;
            }
            if (descended) { op_idx = p->n_ops - 1; kx = INT_MAX; vistos = BP_PAT_SUELTO; }
        }

        if (finished_opaque) break;
        if (descended) continue;
        if (sp == 0) break;

        sp--;
        p = stack[sp].pat;
        u = stack[sp].u; v = stack[sp].v;
        lux = stack[sp].ux; luy = stack[sp].uy;
        lvx = stack[sp].vx; lvy = stack[sp].vy;
        pstep = stack[sp].pstep;
        op_idx = stack[sp].op_idx;
        kx = stack[sp].kx; ky = stack[sp].ky;
        if (!llano) vistos = stack[sp].vistos;
    }

    out_pm_rgb[0] = acc_r;
    out_pm_rgb[1] = acc_g;
    out_pm_rgb[2] = acc_b;
    *out_a = acc_a;
    return visitas;
}

static __attribute__((noinline)) int bp_pat_muestra_llana(const bp_pat_node *root, double ox, double oy, double ux, double uy, double vx,
                                                          double vy, double root_pstep, double huella, float *out_pm_rgb, float *out_a) {
    return bp_pat_muestra(root, ox, oy, ux, uy, vx, vy, root_pstep, huella, out_pm_rgb, out_a, true);
}

static __attribute__((noinline)) int bp_pat_muestra_honda(const bp_pat_node *root, double ox, double oy, double ux, double uy, double vx,
                                                          double vy, double root_pstep, double huella, float *out_pm_rgb, float *out_a) {
    return bp_pat_muestra(root, ox, oy, ux, uy, vx, vy, root_pstep, huella, out_pm_rgb, out_a, false);
}

/* Sin integrar en quien la llama: con -ffast-math, sus sumas saldrían en otro orden. */
static __attribute__((noinline)) int bp_pat_eval_sample(const bp_pat_node *root, double ox, double oy, double ux, double uy, double vx,
                                                        double vy, double root_pstep, double huella, float *out_pm_rgb, float *out_a) {
    if (root_pstep >= root->cutoff_pstep) { /* no baja: la media, como en la primera vuelta de bp_pat_muestra, sin apartar su pila */
        for (int k = 0; k < 3; k++) out_pm_rgb[k] = root->mean_rgb[k] * root->mean_a;
        *out_a = root->mean_a;
        return root->llano ? 0 : 1;
    }
    return root->llano ? bp_pat_muestra_llana(root, ox, oy, ux, uy, vx, vy, root_pstep, huella, out_pm_rgb, out_a)
                       : bp_pat_muestra_honda(root, ox, oy, ux, uy, vx, vy, root_pstep, huella, out_pm_rgb, out_a);
}

typedef struct bp_pat_job {
    int y0, y1;
    int ix0, ix1;
    double rx0, ry0, rx1, ry1;
    bool exact_int_rect;
    bool solid_fill;
    float solid_rgb[3];
    const bp_pat_node *cur_pat;
    double scx, scy;
    double wx, wy;
    double ux, uy, vx, vy;
    const uint8_t *clip_mask;
    float alpha;
    bp_blend_mode bm;
    bp_surface *surf;
    int hilos;             /* con los que se pinta */
    struct bp_pa_plan *pa; /* media por área (kripta_patron_media_area.inc), o NULL */
#if defined(KRIPTA_B2)
    /* B2: periodo del relleno (kripta_patron_periodo.inc), compartido por los trabajos, o NULL. */
    struct bp_b2_per *b2;
#endif
} bp_pat_job;

static inline void bp_pat_write_px(bp_surface *surf, int idx,
                                   float sr, float sg, float sb, float sa,
                                   bp_blend_mode bm, bool fast_norm) {
    if (fast_norm && sa >= 1.0f - 1e-6f) {
        float *dst = &surf->rgba[(size_t)idx * 4u];
        dst[0] = sr;
        dst[1] = sg;
        dst[2] = sb;
        dst[3] = 1.0f;
    } else {
        bp_composite_pixel(surf, idx, sr, sg, sb, sa, bm);
    }
}

/* Píxeles enteros dentro del relleno, en las columnas del trabajo y las filas [y0, y1). */
static void bp_pat_dentro(const bp_pat_job *j, int y0, int y1, int *ax0, int *ax1, int *ay0, int *ay1) {
    *ax0 = j->ix0; *ax1 = j->ix1; *ay0 = y0; *ay1 = y1;
    if (!j->exact_int_rect) {
        const double fx0 = ceil(j->rx0), fx1 = floor(j->rx1);
        const double fy0 = ceil(j->ry0), fy1 = floor(j->ry1);
        if (fx0 > (double)*ax0) *ax0 = fx0 < (double)*ax1 ? (int)fx0 : *ax1;
        if (fx1 < (double)*ax1) *ax1 = fx1 > (double)*ax0 ? (int)fx1 : *ax0;
        if (fy0 > (double)*ay0) *ay0 = fy0 < (double)*ay1 ? (int)fy0 : *ay1;
        if (fy1 < (double)*ay1) *ay1 = fy1 > (double)*ay0 ? (int)fy1 : *ay0;
    }
}

#include "patrones/kripta_patron_media_area.inc" /* media exacta por área de los patrones de mosaico (Kripta Studios) */
#if defined(KRIPTA_B2)
/* B2 (Kripta Studios, 2026-12-19): periodo del relleno. */
#include "patrones/kripta_patron_periodo.inc"
#endif

static void *bp_pat_worker(void *arg) {
    const bp_pat_job *j = (const bp_pat_job *)arg;
    bp_surface *surf = j->surf;
    const int w = surf->w;
    const bool fast_norm = (j->bm == BP_BM_NORMAL && !surf->premul);

    if (j->solid_fill) {
        const float sr = j->solid_rgb[0], sg = j->solid_rgb[1], sb = j->solid_rgb[2];
        for (int py = j->y0; py < j->y1; py++) {
            float ycov = 1.0f;
            if (!j->exact_int_rect) {
                double oy0 = fmax((double)py, j->ry0);
                double oy1 = fmin((double)(py + 1), j->ry1);
                if (oy1 <= oy0) continue;
                ycov = (float)(oy1 - oy0);
            }
            int idx = py * w + j->ix0;
            for (int px = j->ix0; px < j->ix1; px++, idx++) {
                float ca = j->alpha * ycov;
                if (!j->exact_int_rect) {
                    double ox0 = fmax((double)px, j->rx0);
                    double ox1 = fmin((double)(px + 1), j->rx1);
                    if (ox1 <= ox0) continue;
                    ca *= (float)(ox1 - ox0);
                }
                if (j->clip_mask) {
                    uint8_t cm = j->clip_mask[idx];
                    if (cm == 0) continue;
                    ca *= (float)cm * (1.0f / 255.0f);
                }
                bp_pat_write_px(surf, idx, sr, sg, sb, ca, j->bm, fast_norm);
            }
        }
        return NULL;
    }

    if (j->pa) {
        int ax0, ax1, ay0, ay1;
        bool hechos = false;
        bp_pat_dentro(j, j->y0, j->y1, &ax0, &ax1, &ay0, &ay1);
#if defined(KRIPTA_B2)
        if (j->b2) {
            bp_b2_copiar(j, ax0, ax1, ay0, ay1);
            hechos = true;
        }
#endif
        bp_pa_pintar(j, ax0, ax1, ay0, ay1, hechos);
        return NULL;
    }

    static const double sub_off[4] = {0.125, 0.375, 0.625, 0.875};
    const double scx = j->scx, scy = j->scy;
    const double wx = j->wx, wy = j->wy;
    const double ux = j->ux, uy = j->uy, vx = j->vx, vy = j->vy;
    const bp_pat_node *cur_pat = j->cur_pat;
    const double root_pstep = 0.5 * (sqrt(ux * ux + uy * uy) + sqrt(vx * vx + vy * vy));

    const double px_hx = 0.3751 * (fabs(ux) + fabs(vx));
    const double px_hy = 0.3751 * (fabs(uy) + fabs(vy));
    const bool try_uniform = cur_pat->ops_within_cell;

    for (int py = j->y0; py < j->y1; py++) {
        const double cy_d = (double)py + 0.5 - scy;
        const double row_u = wx + cy_d * vx;
        const double row_v = wy + cy_d * vy;
        const bool y_inside = j->exact_int_rect || ((double)py >= j->ry0 && (double)(py + 1) <= j->ry1);
        int idx = py * w + j->ix0;

        for (int px = j->ix0; px < j->ix1; px++, idx++) {
            float ca = j->alpha;
            if (j->clip_mask) {
                uint8_t cm = j->clip_mask[idx];
                if (cm == 0) continue;
                ca *= (float)cm * (1.0f / 255.0f);
            }

            if (try_uniform && (y_inside && (j->exact_int_rect || ((double)px >= j->rx0 && (double)(px + 1) <= j->rx1)))) {
                double cx_d = (double)px + 0.5 - scx;
                float pm[3], sa;
                if (bp_pat_eval_uniform_box(cur_pat, row_u + cx_d * ux, row_v + cx_d * uy,
                                            ux, uy, vx, vy, root_pstep, px_hx, px_hy, pm, &sa)) {
                    if (sa > 1e-6f) {
                        float inv_sa = 1.0f / sa;
                        float sr = bp_clampf(pm[0] * inv_sa, 0.0f, 1.0f);
                        float sg = bp_clampf(pm[1] * inv_sa, 0.0f, 1.0f);
                        float sb = bp_clampf(pm[2] * inv_sa, 0.0f, 1.0f);
                        bp_pat_write_px(surf, idx, sr, sg, sb, ca * sa, j->bm, fast_norm);
                    }
                    continue;
                }
            }

            float sum_r = 0.0f, sum_g = 0.0f, sum_b = 0.0f, sum_a = 0.0f;
            int hits = 0;

            if (y_inside && (j->exact_int_rect || ((double)px >= j->rx0 && (double)(px + 1) <= j->rx1))) {
                static const double c_off[2] = {0.125, 0.875};
                float c_pm[4][3];
                float c_a[4];
                int ci = 0;
                for (int sj = 0; sj < 2; sj++) {
                    double dy = (double)py + c_off[sj] - scy;
                    double base_u = wx + dy * vx;
                    double base_v = wy + dy * vy;
                    for (int si = 0; si < 2; si++, ci++) {
                        double dx = (double)px + c_off[si] - scx;
                        bp_pat_eval_sample(cur_pat, base_u + dx * ux, base_v + dx * uy,
                                           ux, uy, vx, vy, root_pstep, 1.0, c_pm[ci], &c_a[ci]);
                    }
                }
                bool same = (fabsf(c_a[0] - c_a[1]) < 1e-4f && fabsf(c_a[0] - c_a[2]) < 1e-4f && fabsf(c_a[0] - c_a[3]) < 1e-4f);
                if (same) {
                    for (int k = 0; k < 3; k++) {
                        if (fabsf(c_pm[0][k] - c_pm[1][k]) > 1e-4f ||
                            fabsf(c_pm[0][k] - c_pm[2][k]) > 1e-4f ||
                            fabsf(c_pm[0][k] - c_pm[3][k]) > 1e-4f) {
                            same = false;
                            break;
                        }
                    }
                }
                if (same) {
                    if (c_a[0] > 1e-6f) {
                        float inv_sa = 1.0f / c_a[0];
                        bp_pat_write_px(surf, idx,
                                        bp_clampf(c_pm[0][0] * inv_sa, 0.0f, 1.0f),
                                        bp_clampf(c_pm[0][1] * inv_sa, 0.0f, 1.0f),
                                        bp_clampf(c_pm[0][2] * inv_sa, 0.0f, 1.0f),
                                        ca * c_a[0], j->bm, fast_norm);
                    }
                    continue;
                }
                /* Reuse the 4 corners and evaluate only the remaining 12 subsamples */
                sum_r = c_pm[0][0] + c_pm[1][0] + c_pm[2][0] + c_pm[3][0];
                sum_g = c_pm[0][1] + c_pm[1][1] + c_pm[2][1] + c_pm[3][1];
                sum_b = c_pm[0][2] + c_pm[1][2] + c_pm[2][2] + c_pm[3][2];
                sum_a = c_a[0] + c_a[1] + c_a[2] + c_a[3];
                hits = 4;
                for (int sj = 0; sj < 4; sj++) {
                    double dy = (double)py + sub_off[sj] - scy;
                    double base_u = wx + dy * vx;
                    double base_v = wy + dy * vy;
                    for (int si = 0; si < 4; si++) {
                        if ((sj == 0 || sj == 3) && (si == 0 || si == 3)) continue;
                        hits++;
                        double dx = (double)px + sub_off[si] - scx;
                        float pm[3], sa;
                        bp_pat_eval_sample(cur_pat, base_u + dx * ux, base_v + dx * uy,
                                           ux, uy, vx, vy, root_pstep, 1.0, pm, &sa);
                        sum_r += pm[0];
                        sum_g += pm[1];
                        sum_b += pm[2];
                        sum_a += sa;
                    }
                }
            } else {
                for (int sj = 0; sj < 4; sj++) {
                    double sy = (double)py + sub_off[sj];
                    if (!j->exact_int_rect && (sy < j->ry0 || sy > j->ry1)) continue;
                    double dy = sy - scy;
                    double base_u = wx + dy * vx;
                    double base_v = wy + dy * vy;

                    for (int si = 0; si < 4; si++) {
                        double sx = (double)px + sub_off[si];
                        if (!j->exact_int_rect && (sx < j->rx0 || sx > j->rx1)) continue;
                        hits++;
                        double dx = sx - scx;
                        float pm[3], sa;
                        bp_pat_eval_sample(cur_pat, base_u + dx * ux, base_v + dx * uy,
                                           ux, uy, vx, vy, root_pstep, 1.0, pm, &sa);
                        sum_r += pm[0];
                        sum_g += pm[1];
                        sum_b += pm[2];
                        sum_a += sa;
                    }
                }
            }

            if (hits == 0 || sum_a <= 1e-6f) continue;
            float inv_16 = 1.0f / 16.0f;
            float cov_a = sum_a * inv_16;
            float inv_sa = 1.0f / sum_a;
            float sr = bp_clampf(sum_r * inv_sa, 0.0f, 1.0f);
            float sg = bp_clampf(sum_g * inv_sa, 0.0f, 1.0f);
            float sb = bp_clampf(sum_b * inv_sa, 0.0f, 1.0f);
            bp_pat_write_px(surf, idx, sr, sg, sb, ca * cov_a, j->bm, fast_norm);
        }
    }
    return NULL;
}

#if defined(KRIPTA_P6)
/* P6: el trabajo de K0 con las filas del trozo k (cada fila parte de py). Los trozos son de BP_PAT_FILAS filas y los
 * toma el primer hilo libre: lo que cuesta un píxel cambia de una parte a otra del patrón, y con una banda por hilo
 * se espera a la más cara o al núcleo más lento. */
#define BP_PAT_FILAS 8

typedef struct bp_p_pat {
    bp_pat_job base;
    int y0, h, m;
} bp_p_pat;

static void bp_p_pat_trozo(void *ctx, int k) {
    const bp_p_pat *c = (const bp_p_pat *)ctx;
    bp_pat_job j = c->base;
    bp_p_banda(c->y0, c->h, c->m, k, &j.y0, &j.y1);
    bp_pat_worker(&j);
}
#endif

/* ¿Se pinta con la media de p, o de alguno de los de dentro, mirado con los pasos de m? Con demasiados nodos, que sí. */
#define BP_PAT_MIRADOS 512
static bool bp_pat_usa_media(const bp_pat_node *p, bp_mat m, int *mirados) {
    if (++*mirados > BP_PAT_MIRADOS) return true;
    if (!(0.5 * (hypot(m.a, m.b) + hypot(m.c, m.d)) < 0.999 * p->cutoff_pstep)) return true;
    for (int i = 0; i < p->n_ops; i++) {
        const bp_pat_node *ch = p->ops[i].child;
        if (!ch || !ch->has_inv || p->ops[i].igual >= 0) continue;
        const bp_mat im = ch->inv_matrix;
        const bp_mat n = {im.a * m.a + im.c * m.b, im.b * m.a + im.d * m.b, im.a * m.c + im.c * m.d, im.b * m.c + im.d * m.d, 0.0, 0.0};
        if (bp_pat_usa_media(ch, n, mirados)) return true;
    }
    return false;
}

/* Primero los de dentro, que los de fuera los miran. El de fuera del todo sigue sin media hasta bp_pat_vale. */
static void bp_pat_afinar_medias(bp_pat_node *p) {
    if (!p->hay_toscas) return;
    p->hay_toscas = false;
    for (int i = 0; i < p->n_ops; i++) {
        if (p->ops[i].child) bp_pat_afinar_medias((bp_pat_node *)p->ops[i].child);
    }
    if (!p->tosca) return;
    p->tosca = false;
    if (!p->sin_media) bp_pat_compute_mean(p);
}

/* Mirar qué se ve de cada hijo cuesta miles de muestras, y si todas las celdas son mayores que el paso (ux, uy), (vx, vy)
 * no se pinta con ninguna media: se deja la de siempre. Va antes de bajar por root o de copiarlo. */
static void bp_pat_medias(bp_pat_node *root, double ux, double uy, double vx, double vy) {
    int mirados = 0;
    if (root->hay_toscas && bp_pat_usa_media(root, (bp_mat){ux, uy, vx, vy, 0.0, 0.0}, &mirados)) bp_pat_afinar_medias(root);
}

/* ¿Cuesta demasiado el relleno de j con muestras? Los nodos que recorren no se saben sin hacerlas: el tope de cada celda (visitas) supone que
 * todos los hijos caen en el mismo punto, y sale miles de veces mayor. Si pasa de BP_PAT_VISITAS se hacen unas cuantas repartidas por una
 * celda, y no por el relleno: así una ventana, o un trazo del que solo se ve una parte, decide lo mismo que la página. */
#define BP_PAT_CATAS 64
static bool bp_pat_demasiado(const bp_pat_job *j) {
    const bp_pat_node *p = j->cur_pat;
    if (j->solid_fill || j->pa) return false;
    if (!bp_pat_ligera(p)) return true;
    if (p->visitas <= BP_PAT_VISITAS) return false;
    const double paso = 0.5 * (hypot(j->ux, j->uy) + hypot(j->vx, j->vy));
    double quedan = (BP_PAT_VISITAS + 2.0 * p->hondo) * BP_PAT_CATAS;
    for (int i = 0; i < BP_PAT_CATAS && quedan >= 0.0; i++) {
        double x, y;
        float c[4];
        bp_pv_punto(i, &x, &y);
        quedan -= bp_pat_eval_sample(p, p->bx0 + x * p->xstep, p->by0 + y * p->ystep, j->ux, j->uy, j->vx, j->vy, paso, 1.0, c, &c[3]);
    }
    return quedan < 0.0;
}

#define BP_PAT_ALARGADA_HONDO 4 /* con más niveles, la media de siempre: cada uno necesita su superficie */
/* ¿Se pintaría p, o alguno de los de dentro, con la media de una celda que se ve? La de las muestras se decide con el paso más corto, y el
 * otro puede medir muchos píxeles: unas bandas anchas hechas con una celda muy estrecha saldrían de un solo color. Esas celdas, por
 * kripta_patron_mosaico.inc, si caben en su superficie: 4096 píxeles de largo, o 16384 las de hasta 8 de ancho (bp_patron_escalas). Con
 * demasiados nodos, que no; los que se ven en menos de un píxel, tampoco se miran. */
static bool bp_pat_alargada(const bp_pat_node *p, bp_mat m, int *mirados) {
    if (++*mirados > BP_PAT_MIRADOS) return false;
    const double det = fabs(m.a * m.d - m.b * m.c);
    if (0.5 * (hypot(m.a, m.b) + hypot(m.c, m.d)) >= p->cutoff_pstep) {
        const double cw = p->xstep * hypot(m.b, m.d), ch = p->ystep * hypot(m.a, m.c), largo = fmax(cw, ch);
        return p->n_ops > 0 && 0.6 * largo > det && (largo <= 4090.0 * det || (largo <= 16360.0 * det && fmin(cw, ch) <= 7.99 * det));
    }
    for (int i = 0; i < p->n_ops; i++) {
        const bp_pat_op *op = &p->ops[i];
        const bp_pat_node *ch = op->child;
        if (!ch || !ch->has_inv || (op->x1 - op->x0) * (op->y1 - op->y0) < det) continue;
        const bp_mat im = ch->inv_matrix;
        const bp_mat n = {im.a * m.a + im.c * m.b, im.b * m.a + im.d * m.b, im.a * m.c + im.c * m.d, im.b * m.c + im.d * m.d, 0.0, 0.0};
        if (bp_pat_alargada(ch, n, mirados)) return true;
    }
    return false;
}

/* ¿Se pinta el relleno de j con el árbol de root? Si es que sí, con su media calculada. */
static bool bp_pat_vale(const bp_pat_job *j, bp_pat_node *root) {
    int mirados = 0;
    if (bp_pat_demasiado(j)) return false;
    if (!j->solid_fill && !j->pa && j->cur_pat->hondo <= BP_PAT_ALARGADA_HONDO &&
        bp_pat_alargada(j->cur_pat, (bp_mat){j->ux, j->uy, j->vx, j->vy, 0.0, 0.0}, &mirados) && bp_patron_holgado()) return false;
    if (!root->sin_media || j->solid_fill) return true;
    bp_pat_compute_mean(root);
    root->sin_media = false;
    if (j->cur_pat->sin_media) { /* root afinado, que se copió antes; es de este relleno */
        bp_pat_node *n = (bp_pat_node *)j->cur_pat;
        memcpy(n->mean_rgb, root->mean_rgb, sizeof(n->mean_rgb));
        n->mean_a = root->mean_a;
        n->has_transparency = root->has_transparency;
        for (int i = 0; i < n->n_ops && n->n_ops == root->n_ops; i++) {
            n->ops[i].con_vista = root->ops[i].con_vista;
            memcpy(n->ops[i].vista, root->ops[i].vista, sizeof(n->ops[i].vista));
        }
        n->sin_media = false;
    }
    return true;
}

_Thread_local const bp_pat_pagina *bp_pat_entera;

/* Desde dónde se mide el patrón: (*scx, *scy), el centro del relleno, que en el espacio de la página es (*page_x, *page_y); *rw y *rh,
 * lo que llega a cada lado. En una ventana, los de la página entera: las muestras que caen justo en la orilla de una celda se van a
 * un lado o al otro según el último bit, y así es el mismo. Map device -> page -> root pattern space in 2 steps to avoid
 * translation cancellation. */
static bool bp_pat_ancla(bp_mat page_ctm, int ix0, int iy0, int ix1, int iy1, bp_mat *inv_page, double *scx, double *scy, double *rw,
                         double *rh, double *page_x, double *page_y) {
    const bp_pat_pagina *p = bp_pat_entera;
    const double ex = p ? p->ex : 0.0, ey = p ? p->ey : 0.0;
    const double x0 = p ? floor(p->x0) - ex : (double)ix0, x1 = p ? ceil(p->x1) - ex : (double)ix1;
    const double y0 = p ? floor(p->y0) - ey : (double)iy0, y1 = p ? ceil(p->y1) - ey : (double)iy1;
    page_ctm.e -= ex;
    page_ctm.f -= ey;
    if (!bp_mat_invert(page_ctm, inv_page)) return false;
    *scx = 0.5 * (x0 + x1);
    *scy = 0.5 * (y0 + y1);
    bp_mat_apply(*inv_page, *scx, *scy, page_x, page_y);
    *scx += ex;
    *scy += ey;
    *rw = 0.5 * (x1 - x0);
    *rh = 0.5 * (y1 - y0);
    return true;
}

#include "patrones/kripta_patron_arbol_ventana.inc"

#define BP_PAT_ARENA ((size_t)16 << 10)
static int bp_pat_pintar(bp_doc *doc, bp_arena *arena, const bp_val *pat_stm, const float color[3],
                         bp_mat page_ctm, bp_mat fill_ctm,
                         double rx0, double ry0, double rx1, double ry1,
                         const uint8_t *clip_mask, float alpha, bp_blend_mode bm,
                         bp_surface *surf, int num_threads, bp_pat_arbol **arbol) {
    (void)fill_ctm;
    if (!doc || !arena || !pat_stm || !surf || !surf->rgba || surf->w <= 0 || surf->h <= 0) {
        return -1;
    }

    if (rx0 > rx1) { double t = rx0; rx0 = rx1; rx1 = t; }
    if (ry0 > ry1) { double t = ry0; ry0 = ry1; ry1 = t; }

    int ix0 = (int)floor(rx0);
    int iy0 = (int)floor(ry0);
    int ix1 = (int)ceil(rx1);
    int iy1 = (int)ceil(ry1);
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 > surf->w) ix1 = surf->w;
    if (iy1 > surf->h) iy1 = surf->h;
    if (ix0 >= ix1 || iy0 >= iy1) return 0;

    bp_pat_cache cache;
    memset(&cache, 0, sizeof(cache));
    bp_pat_node *root = bp_pat_leer(doc, arena, pat_stm, color, &cache, arbol);
    if (cache.rechazado) return 1;
    if (!root || !root->has_inv) return -1;

    bp_mat inv_page;
    double scx, scy, rw, rh, page_x, page_y;
    if (!bp_pat_ancla(page_ctm, ix0, iy0, ix1, iy1, &inv_page, &scx, &scy, &rw, &rh, &page_x, &page_y)) return 0;
    double ox, oy;
    bp_mat_apply(root->inv_matrix, page_x, page_y, &ox, &oy);

    bp_mat dev_to_pat = bp_mat_mul(inv_page, root->inv_matrix);
    double ux = dev_to_pat.a, uy = dev_to_pat.b;
    double vx = dev_to_pat.c, vy = dev_to_pat.d;
    bp_pat_medias(root, ux, uy, vx, vy);

    const bp_pat_node *cur_pat = root;
    double wx = bp_wrap_cell(ox, cur_pat->bx0, cur_pat->cell_x1, cur_pat->xstep, cur_pat->inv_xstep);
    double wy = bp_wrap_cell(oy, cur_pat->by0, cur_pat->cell_y1, cur_pat->ystep, cur_pat->inv_ystep);

    bool solid_fill = false;
    float solid_rgb[3] = {0.0f, 0.0f, 0.0f};

    /* Viewport Fast-Descent for extreme zoom (e.g. 10^20x) */
    for (int depth = 0; depth < 256; depth++) {
        if (!cur_pat->ops_within_cell) break;

        double hx = fabs(ux) * rw + fabs(vx) * rh;
        double hy = fabs(uy) * rw + fabs(vy) * rh;
        if (hx >= 0.25 * cur_pat->xstep || hy >= 0.25 * cur_pat->ystep) break;

        double mx = hx + 4e-15 * (fabs(wx) + cur_pat->xstep);
        double my = hy + 4e-15 * (fabs(wy) + cur_pat->ystep);

        double vx0 = wx - mx, vx1 = wx + mx;
        double vy0 = wy - my, vy1 = wy + my;

        if (vx0 <= cur_pat->bx0 || vx1 >= cur_pat->cell_x1 ||
            vy0 <= cur_pat->by0 || vy1 >= cur_pat->cell_y1) {
            break;
        }
        if (vx1 > cur_pat->bx1 || vy1 > cur_pat->by1) break;
        cur_pat = bp_pat_afinar_cerca(cur_pat, vx0, vy0, vx1, vy1, ux, uy, vx, vy);

        bool matched_descent = false;
        bool blocked = false;
        for (int i = cur_pat->n_ops - 1; i >= 0; i--) {
            const bp_pat_op *op = &cur_pat->ops[i];
            if (bp_box_fuera_op(op, vx0, vy0, vx1, vy1)) continue;

            if (bp_box_inside_op(op, vx0, vy0, vx1, vy1)) {
                if (op->child) {
                    const bp_pat_node *ch = op->child;
                    if (ch->has_inv) {
                        bool can_descend = !ch->has_transparency;
                        if (!can_descend) {
                            can_descend = true;
                            for (int j = i - 1; j >= 0; j--) {
                                const bp_pat_op *below = &cur_pat->ops[j];
                                if (!bp_box_fuera_op(below, vx0, vy0, vx1, vy1)) {
                                    can_descend = false;
                                    break;
                                }
                            }
                        }
                        if (can_descend) {
                            bp_mat im = ch->inv_matrix;
                            double nox = im.a * wx + im.c * wy + im.e;
                            double noy = im.b * wx + im.d * wy + im.f;
                            double nux = im.a * ux + im.c * uy;
                            double nuy = im.b * ux + im.d * uy;
                            double nvx = im.a * vx + im.c * vy;
                            double nvy = im.b * vx + im.d * vy;
                            cur_pat = ch;
                            ux = nux; uy = nuy; vx = nvx; vy = nvy;
                            wx = bp_wrap_cell(nox, cur_pat->bx0, cur_pat->cell_x1, cur_pat->xstep, cur_pat->inv_xstep);
                            wy = bp_wrap_cell(noy, cur_pat->by0, cur_pat->cell_y1, cur_pat->ystep, cur_pat->inv_ystep);
                            matched_descent = true;
                            break;
                        }
                    }
                } else {
                    solid_fill = true;
                    solid_rgb[0] = op->rgb[0];
                    solid_rgb[1] = op->rgb[1];
                    solid_rgb[2] = op->rgb[2];
                    break;
                }
            }
            blocked = true;
            break;
        }

        if (solid_fill || blocked || !matched_descent) break;
    }

    bool exact_int_rect = (fabs(rx0 - (double)ix0) < 1e-6 && fabs(rx1 - (double)ix1) < 1e-6 &&
                           fabs(ry0 - (double)iy0) < 1e-6 && fabs(ry1 - (double)iy1) < 1e-6);

    bp_pat_job base_job;
    memset(&base_job, 0, sizeof(base_job));
    base_job.ix0 = ix0; base_job.ix1 = ix1;
    base_job.rx0 = rx0; base_job.ry0 = ry0;
    base_job.rx1 = rx1; base_job.ry1 = ry1;
    base_job.exact_int_rect = exact_int_rect;
    base_job.solid_fill = solid_fill;
    memcpy(base_job.solid_rgb, solid_rgb, sizeof(solid_rgb));
    base_job.cur_pat = solid_fill ? cur_pat : bp_pat_afinar_vista(cur_pat, wx, wy, rw, rh, ux, uy, vx, vy);
    base_job.scx = scx; base_job.scy = scy;
    base_job.wx = wx; base_job.wy = wy;
    base_job.ux = ux; base_job.uy = uy;
    base_job.vx = vx; base_job.vy = vy;
    base_job.clip_mask = clip_mask;
    base_job.alpha = alpha;
    base_job.bm = bm;
    base_job.surf = surf;
    base_job.hilos = num_threads;
    base_job.pa = bp_pa_elegir(&base_job, iy0, iy1);
    if (!bp_pat_vale(&base_job, root)) return 1;
#if defined(KRIPTA_B2)
    bp_b2_periodo(&base_job, iy0, iy1);
#endif

    int span_h = iy1 - iy0;
    int span_w = ix1 - ix0;
    int nt = num_threads > 0 ? num_threads : 1;
    if ((size_t)span_w * (size_t)span_h < 4096u || solid_fill) nt = 1;
    if (nt > span_h) nt = span_h;
    if (nt > 64) nt = 64;

    if (nt <= 1) {
        base_job.y0 = iy0;
        base_job.y1 = iy1;
        bp_pat_worker(&base_job);
    } else {
#if defined(KRIPTA_P6)
        bp_p_pat c = {base_job, iy0, span_h, (span_h + BP_PAT_FILAS - 1) / BP_PAT_FILAS};
        bp_p_repartir(bp_p_pat_trozo, &c, c.m, nt);
#else
        bp_pat_job jobs[64];
        pthread_t threads[64];
        bool thread_ok[64];
        memset(thread_ok, 0, sizeof(thread_ok));
        for (int t = 0; t < nt; t++) {
            jobs[t] = base_job;
            jobs[t].y0 = iy0 + (span_h * t) / nt;
            jobs[t].y1 = iy0 + (span_h * (t + 1)) / nt;
        }
        for (int t = 1; t < nt; t++) {
            if (bp_hilo_crear(&threads[t], NULL, bp_pat_worker, &jobs[t]) == 0) {
                thread_ok[t] = true;
            } else {
                bp_pat_worker(&jobs[t]);
            }
        }
        bp_pat_worker(&jobs[0]);
        for (int t = 1; t < nt; t++) {
            if (thread_ok[t]) pthread_join(threads[t], NULL);
        }
#endif
    }

#if defined(KRIPTA_B2)
    bp_b2_per_liberar(base_job.b2);
#endif
    bp_pa_plan_liberar(base_job.pa);
    return 0;
}

/* El árbol de la celda dura lo que tarda en pintarse: un mosaico que se usa miles de veces no lo deja en la arena de la página. Los
 * objetos que lee sí se quedan en ella, para no leerlos otra vez. */
int bp_render_tiling_pattern_fill(bp_doc *doc, bp_arena *arena, const bp_val *pat_stm, const float color[3],
                                  bp_mat page_ctm, bp_mat fill_ctm,
                                  double rx0, double ry0, double rx1, double ry1,
                                  const uint8_t *clip_mask, float alpha, bp_blend_mode bm,
                                  bp_surface *surf, int num_threads) {
    bp_arena propia, sueltos, *a = bp_vt_en_ventana() ? (bp_arena *)(malloc)(sizeof(*a)) : &propia;
    if (!a) a = &propia;
    bp_arena_init(a, BP_PAT_ARENA);
    bp_arena_init(&sueltos, BP_PAT_ARENA);
    a->lee = arena;
    a->sueltos = &sueltos;
    bp_pat_arbol *arbol = NULL;
    const int r = bp_pat_pintar(doc, a, pat_stm, color, page_ctm, fill_ctm, rx0, ry0, rx1, ry1, clip_mask, alpha, bm, surf, num_threads,
                                a != &propia ? &arbol : NULL);
    const bool guardada = arbol && arbol->viva == a;
    if (arbol) bp_arbol_devolver(doc, arbol);
    if (!guardada) {
        bp_arena_free(a);
        if (a != &propia) free(a);
    }
    bp_arena_free(&sueltos);
    return r;
}

#if defined(KRIPTA_B1)
/* B1 (Kripta Studios, 2026-12-18): relleno con patrón por franjas. */
#include "patrones/kripta_patron_franjas.inc"
#endif

#include "patrones/kripta_mallas_4_6_7.inc" /* sombreados de malla 4, 6 y 7 (Kripta Studios) */
