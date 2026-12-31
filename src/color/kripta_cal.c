/* SPDX-License-Identifier: AGPL-3.0-only */
/* CalGray, CalRGB e ICCBased a RGB (Kripta Studios, 2026-12-23; ISO 32000-1, 8.6.5.2, 8.6.5.3 y 8.6.5.5): cada componente se eleva a su
 * /Gamma, /Matrix la lleva a XYZ, el /WhitePoint se adapta al blanco D65 de la pantalla (Bradford) y de ahí a sRGB.
 * El /BlackPoint no se usa, como en los demás lectores. */
#include "bp_internal.h"

/* Los n números de una clave del diccionario; false si falta o no los tiene. */
static bool kripta_cal_numeros(bp_doc *doc, bp_arena *arena, const bp_val *dic, const char *clave, double *v, int n) {
    const bp_val *a = bp_dict_get_resolved(doc, arena, dic, clave);
    if (!a || a->type != BP_VAL_ARRAY || a->u.arr.len < n) return false;
    for (int i = 0; i < n; i++) {
        v[i] = bp_val_num(bp_resolve(doc, arena, a->u.arr.items[i]), 0.0);
        if (!isfinite(v[i])) return false;
    }
    return true;
}

void kripta_cal_leer(bp_doc *doc, bp_arena *arena, const bp_val *cs, kripta_cal *cal) {
    memset(cal, 0, sizeof(*cal));
    if (!cs || cs->type != BP_VAL_ARRAY || cs->u.arr.len < 2) return;
    if (bp_val_is_name(bp_resolve(doc, arena, cs->u.arr.items[0]), "ICCBased")) {
        const kripta_cal *p = kripta_icc_cal(doc, arena, cs);
        if (p) *cal = *p;
        else cal->tintas = kripta_icc_tintas(doc, arena, cs);
        return;
    }
    const bool gris = bp_val_is_name(bp_resolve(doc, arena, cs->u.arr.items[0]), "CalGray");
    const bp_val *dic = bp_resolve(doc, arena, cs->u.arr.items[1]);
    double w[3], g[3] = {1.0, 1.0, 1.0}, m[9] = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    if (!dic || dic->type != BP_VAL_DICT || !kripta_cal_numeros(doc, arena, dic, "WhitePoint", w, 3) ||
        !(w[0] > 0.0 && w[1] > 0.0 && w[2] > 0.0)) return; /* es obligatorio: sin él, como el espacio del dispositivo */
    if (gris) {
        g[0] = bp_val_num(bp_dict_get_resolved(doc, arena, dic, "Gamma"), 1.0);
    } else {
        double v[9];
        if (kripta_cal_numeros(doc, arena, dic, "Gamma", v, 3)) memcpy(g, v, sizeof(g));
        if (kripta_cal_numeros(doc, arena, dic, "Matrix", v, 9)) memcpy(m, v, sizeof(m));
    }
    for (int i = 0; i < 3; i++) {
        if (!(g[i] > 0.0) || !isfinite(g[i])) return;
        cal->gamma[i] = (float)g[i];
    }
    cal->gris = gris;
    cal->hay = true;
    if (gris) return; /* el neutro del blanco del espacio es el neutro de la pantalla */

    static const double cono[3][3] = {{0.8951, 0.2664, -0.1614}, {-0.7502, 1.7135, 0.0367}, {0.0389, -0.0685, 1.0296}};
    static const double inverso[3][3] = {{0.9869929, -0.1470543, 0.1599627}, {0.4323053, 0.5183603, 0.0492912},
                                         {-0.0085287, 0.0400428, 0.9684867}};
    static const double a_rgb[3][3] = {{3.2404542, -1.5371385, -0.4985314}, {-0.9692660, 1.8760108, 0.0415560},
                                       {0.0556434, -0.2040259, 1.0572252}};
    static const double d65[3] = {0.95047, 1.0, 1.08883};
    double k[3];
    for (int i = 0; i < 3; i++) {
        const double de = cono[i][0] * w[0] + cono[i][1] * w[1] + cono[i][2] * w[2];
        const double a = cono[i][0] * d65[0] + cono[i][1] * d65[1] + cono[i][2] * d65[2];
        k[i] = fabs(de) > 1e-6 ? a / de : 1.0;
    }
    for (int c = 0; c < 3; c++) { /* la columna c: el RGB lineal del primario c */
        const double *x = m + 3 * c;
        double y[3], z[3];
        for (int i = 0; i < 3; i++) y[i] = k[i] * (cono[i][0] * x[0] + cono[i][1] * x[1] + cono[i][2] * x[2]);
        for (int i = 0; i < 3; i++) z[i] = inverso[i][0] * y[0] + inverso[i][1] * y[1] + inverso[i][2] * y[2];
        for (int i = 0; i < 3; i++) cal->m[i][c] = (float)(a_rgb[i][0] * z[0] + a_rgb[i][1] * z[1] + a_rgb[i][2] * z[2]);
    }
}

static float kripta_cal_srgb(float v) {
    v = bp_clampf(v, 0.0f, 1.0f);
    return v <= 0.0031308f ? 12.92f * v : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f;
}

/* t en v, de 0 a 1, a trozos lineales en n tramos iguales; t tiene n + 2 valores. */
static inline float kripta_cal_leer_tabla(const float *t, int n, float v) {
    v = bp_clampf(v, 0.0f, 1.0f) * (float)n;
    const int i = (int)v;
    return t[i] + (t[i + 1] - t[i]) * (v - (float)i);
}

enum { CAL_CURVA = 1024 }; /* tramos de la curva de un perfil ICC */

static inline float kripta_cal_lineal(const kripta_cal *cal, int c, float v) {
    return cal->curva[c] ? kripta_cal_leer_tabla(cal->curva[c], CAL_CURVA, v) : powf(bp_clampf(v, 0.0f, 1.0f), cal->gamma[c]);
}

static void icc_tablas_lineal(const struct kripta_icc_tablas *t, const float rgb[3], float lineal[3]);

void kripta_cal_rgb(const kripta_cal *cal, float rgb[3]) {
    float v[3];
    if (cal->tablas) {
        icc_tablas_lineal(cal->tablas, rgb, v);
        for (int i = 0; i < 3; i++) rgb[i] = kripta_cal_srgb(v[i]);
        return;
    }
    if (cal->gris) {
        rgb[0] = rgb[1] = rgb[2] = kripta_cal_srgb(kripta_cal_lineal(cal, 0, rgb[0]));
        return;
    }
    for (int i = 0; i < 3; i++) v[i] = kripta_cal_lineal(cal, i, rgb[i]);
    for (int i = 0; i < 3; i++) rgb[i] = kripta_cal_srgb(cal->m[i][0] * v[0] + cal->m[i][1] * v[1] + cal->m[i][2] * v[2]);
}

/* Las curvas, a trozos lineales. Una gamma menor que 1 crece sin límite junto al 0: esa se calcula. */
enum { CAL_TRAMOS = BP_CAL_TRAMOS };
/* Un color de un perfil de tablas cuesta mucho más que los demás, y en una imagen los vecinos se parecen: el que se convierte se guarda en
 * el sitio que dicen los bits bajos de sus tres canales de 8 bits, y los altos son su marca. Lo comparten los hilos sin cerrojos: el
 * color va en dos palabras de 64 bits, cada una con la marca entera, que con el sitio dice qué color es. Como un color sale siempre igual,
 * dos palabras con la marca que se busca valen aunque las escribieran hilos distintos. */
enum { CAL_SITIOS = 1 << 14 };
struct kripta_cal_tabla {
    kripta_cal cal;
    uint64_t *sabidos; /* 2 * CAL_SITIOS, detrás, con perfil de tablas; o NULL */
    float de8[256];    /* lo que vale una muestra de 8 bits */
    bool curva[3];
    float gamma[3][CAL_TRAMOS + 2], srgb[CAL_TRAMOS + 2];
};

static size_t cal_tabla_mide(const kripta_cal *cal) {
    return sizeof(kripta_cal_tabla) + (cal->tablas ? 2u * CAL_SITIOS * sizeof(uint64_t) : 0u);
}

size_t kripta_cal_tabla_bytes(const kripta_cal_tabla *t) { return cal_tabla_mide(&t->cal); }

kripta_cal_tabla *kripta_cal_tabla_nueva(const kripta_cal *cal) {
    kripta_cal_tabla *t = (kripta_cal_tabla *)calloc(1, cal_tabla_mide(cal));
    if (!t) return NULL;
    t->cal = *cal;
    t->sabidos = cal->tablas ? (uint64_t *)(void *)(t + 1) : NULL;
    for (int i = 0; i < 256; i++) t->de8[i] = (float)((double)i / 255.0);
    for (int i = 0; i <= CAL_TRAMOS + 1; i++) t->srgb[i] = kripta_cal_srgb((float)i / CAL_TRAMOS);
    for (int c = 0; c < (cal->gris ? 1 : 3); c++) {
        t->curva[c] = !cal->tablas && !cal->curva[c] && cal->gamma[c] >= 1.0f;
        for (int i = 0; t->curva[c] && i <= CAL_TRAMOS + 1; i++) t->gamma[c][i] = powf((float)i / CAL_TRAMOS, cal->gamma[c]);
    }
    return t;
}

static inline float kripta_cal_gamma(const kripta_cal_tabla *t, int c, float v) {
    return t->curva[c] ? kripta_cal_leer_tabla(t->gamma[c], CAL_TRAMOS, v) : kripta_cal_lineal(&t->cal, c, v);
}

/* La cuenta, en un solo sitio: guardada o no, sale igual. */
static __attribute__((noinline)) void cal_de_tablas(const kripta_cal_tabla *t, const float en[3], float rgb[3]) {
    float v[3];
    icc_tablas_lineal(t->cal.tablas, en, v);
    for (int i = 0; i < 3; i++) rgb[i] = kripta_cal_leer_tabla(t->srgb, CAL_TRAMOS, v[i]);
}

void kripta_cal_tabla_de8(const kripta_cal_tabla *t, unsigned r, unsigned g, unsigned b, float rgb[3]) {
    const uint64_t marca = (uint64_t)((r >> 5) + ((g >> 5) << 3) + ((b >> 4) << 6) + 1u) << 48; /* cero, vacío */
    uint64_t *s = t->sabidos + 2u * ((r & 31u) + ((g & 31u) << 5) + ((b & 15u) << 10));
    const uint64_t s0 = __atomic_load_n(&s[0], __ATOMIC_RELAXED), s1 = __atomic_load_n(&s[1], __ATOMIC_RELAXED);
    uint32_t c[3];
    if ((s0 ^ marca) >> 48 == 0 && (s1 ^ marca) >> 48 == 0) {
        c[0] = (uint32_t)(s0 >> 16);
        c[1] = (uint32_t)(s0 << 16) | (uint32_t)(s1 >> 32 & 0xffffu);
        c[2] = (uint32_t)s1;
        memcpy(rgb, c, sizeof(c));
        return;
    }
    const float en[3] = {t->de8[r], t->de8[g], t->de8[b]};
    cal_de_tablas(t, en, rgb);
    memcpy(c, rgb, sizeof(c));
    __atomic_store_n(&s[0], marca | (uint64_t)c[0] << 16 | c[1] >> 16, __ATOMIC_RELAXED);
    __atomic_store_n(&s[1], marca | (uint64_t)(c[1] & 0xffffu) << 32 | c[2], __ATOMIC_RELAXED);
}

void kripta_cal_tabla_rgb(const kripta_cal_tabla *t, float rgb[3]) {
    float v[3];
    if (t->cal.tablas) {
        cal_de_tablas(t, rgb, rgb);
        return;
    }
    if (t->cal.gris) {
        rgb[0] = rgb[1] = rgb[2] = kripta_cal_leer_tabla(t->srgb, CAL_TRAMOS, kripta_cal_gamma(t, 0, rgb[0]));
        return;
    }
    for (int i = 0; i < 3; i++) v[i] = kripta_cal_gamma(t, i, rgb[i]);
    kripta_cal_tabla_de_lineal(t, v, rgb);
}

float kripta_cal_tabla_lineal(const kripta_cal_tabla *t, int c, float v) { return kripta_cal_gamma(t, c, v); }

void kripta_cal_tabla_de_lineal(const kripta_cal_tabla *t, const float v[3], float rgb[3]) {
    for (int i = 0; i < 3; i++) {
        const float *m = t->cal.m[i];
        rgb[i] = kripta_cal_leer_tabla(t->srgb, CAL_TRAMOS, m[0] * v[0] + m[1] * v[1] + m[2] * v[2]);
    }
}

const float *kripta_cal_tabla_srgb(const kripta_cal_tabla *t) { return t->srgb; }

#include "color/kripta_icc.inc" /* el perfil de un ICCBased */
