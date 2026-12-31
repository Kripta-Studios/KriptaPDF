/* SPDX-License-Identifier: AGPL-3.0-only */
/* DeviceCMYK a RGB (Kripta Studios, 2026-12-23): la misma conversión para rellenos, trazos, sombreados, mallas e imágenes.
 *
 * DeviceCMYK son las cuatro tintas del dispositivo (ISO 32000-1, 8.6.4.4), y su color en pantalla depende de cómo imprime:
 * la resta de 10.3.5 da un azul puro donde el papel lleva un azul grisáceo. Aquí es el de una imprenta offset SWOP, como en
 * los demás lectores, con las tablas de un perfil ICC de CMYK a Lab: cada tinta pasa por su curva, se interpola en una
 * rejilla de 6 nodos por tinta y el Lab (blanco D50) se lleva a sRGB. El papel es blanco y las cuatro tintas enteras, negro.
 *
 * Un ICCBased de cuatro tintas pasa por la misma cuenta con las tablas de su perfil (kripta_cmyk_perfil, que llena
 * kripta_icc.inc). */
#ifndef KRIPTA_CMYK_H
#define KRIPTA_CMYK_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { CMYK_CURVA = 48, CMYK_NODOS = 6 * 6 * 6 * 6, CMYK_SRGB = 737, CMYK_BITS = 5, CMYK_BITS_IMAGEN = 10 };

typedef float kripta_cmyk4 __attribute__((vector_size(16)));
typedef int32_t kripta_cmyk4i __attribute__((vector_size(16)));

extern const float kripta_cmyk_lugar8[4][256];               /* kripta_cmyk_lugar de cada muestra de 8 bits */
extern const float kripta_cmyk_curvas[4][CMYK_CURVA]; /* de 0 a 65535 */
extern const float kripta_cmyk_nodos[CMYK_NODOS][4];  /* f(X), f(Y) y f(Z) de Lab, y un relleno */
extern const float kripta_cmyk_srgb[CMYK_SRGB];

/* Dónde cae una tinta de 0 a 1 (lo que se salga, y NaN, se recorta) en los nodos, de 0 a 5. */
static inline float kripta_cmyk_lugar(int d, float x) {
    x = x > 0.0f ? (x < 1.0f ? x * (CMYK_CURVA - 1) : CMYK_CURVA - 1) : 0.0f;
    const int j = x < (float)(CMYK_CURVA - 2) ? (int)x : CMYK_CURVA - 2;
    const float *c = kripta_cmyk_curvas[d];
    return (c[j] + (c[j + 1] - c[j]) * (x - (float)j)) * (5.0f / 65535.0f);
}

static inline kripta_cmyk4 kripta_cmyk_nodo(int i) {
    kripta_cmyk4 v;
    memcpy(&v, kripta_cmyk_nodos[i], sizeof(v));
    return v;
}

static inline kripta_cmyk4 kripta_cmyk_si(kripta_cmyk4i c, kripta_cmyk4 a, kripta_cmyk4 b) {
    return (kripta_cmyk4)((c & (kripta_cmyk4i)a) | (~c & (kripta_cmyk4i)b));
}

/* El tramo i de una tabla, hasta el último. Hace falta aunque i ya venga bien: con -ffast-math, el (int)q y el q >= N de quien lo
 * calcula pueden no hablar del mismo q (uno redondeado y otro no), y se leía un valor más allá de la tabla. */
static inline int kripta_cmyk_tope(int i, int ultimo) { return i < ultimo ? i : ultimo; }

/* El RGB, de 0 a 1, de las tintas que caen en esos lugares. Sin saltos: en una imagen no se pueden predecir. */
static inline void kripta_cmyk_nodos_rgb(const float lugar[4], float rgb[3]) {
    int n[4];
    float t[4];
    for (int d = 0; d < 4; d++) {
        n[d] = kripta_cmyk_tope((int)lugar[d] - (lugar[d] >= 5.0f), 4);
        t[d] = lugar[d] - (float)n[d];
    }
    /* Lineal en C y, en las otras tres, en el tetraedro de la celda: de su origen a su extremo por la parte mayor, la
     * mediana y la menor. */
    const float m = t[1], y = t[2], k = t[3], c1 = t[0], c0 = 1.0f - c1;
    const float my = m > y ? m : y, ny = m > y ? y : m;
    const float mayor = my > k ? my : k, menor = ny < k ? ny : k, media = m + y + k - mayor - menor;
    const int my_antes = -(m >= y), k_no_mayor = -(my >= k), k_mayor_que_ny = -(ny < k);
    const int d1 = (((36 & my_antes) | (6 & ~my_antes)) & k_no_mayor) | (1 & ~k_no_mayor);
    const int d3 = (((6 & my_antes) | (36 & ~my_antes)) & k_mayor_que_ny) | (1 & ~k_mayor_que_ny);
    const int p = 216 * n[0] + 36 * n[1] + 6 * n[2] + n[3];
    const int de[4] = {p, p + d1, p + 43 - d3, p + 43};
    const float w[4] = {1.0f - mayor, mayor - media, media - menor, menor};
    kripta_cmyk4 a = {0}, b = {0};
    for (int i = 0; i < 4; i++) {
        a += kripta_cmyk_nodo(de[i]) * w[i];
        b += kripta_cmyk_nodo(de[i] + 216) * w[i];
    }
    const kripta_cmyk4 f = a * c0 + b * c1;
    /* XYZ entre el blanco D50, y a sRGB lineal con la adaptación de Bradford a D65. */
    const kripta_cmyk4 xyz = kripta_cmyk_si(f > 6.0f / 29.0f, f * f * f, (f - 4.0f / 29.0f) * (108.0f / 841.0f));
    const kripta_cmyk4 cero = {0}, uno = {1.0f, 1.0f, 1.0f, 1.0f};
    kripta_cmyk4 v = (kripta_cmyk4){3.0219825f, -0.9437093f, 0.0693876f} * xyz[0] +
                     (kripta_cmyk4){-1.6172090f, 1.9161301f, -0.2289939f} * xyz[1] +
                     (kripta_cmyk4){-0.4047735f, 0.0275792f, 1.1596063f} * xyz[2];
    v = kripta_cmyk_si(v > cero, v, cero);
    v = kripta_cmyk_si(v < uno, v, uno);
    /* La curva de sRGB. */
    const kripta_cmyk4 fino = v * 4096.0f, grueso = v * 512.0f + 224.0f, q = kripta_cmyk_si(fino < grueso, fino, grueso);
    for (int j = 0; j < 3; j++) {
        const int i = kripta_cmyk_tope((int)q[j] - (q[j] >= (float)(CMYK_SRGB - 1)), CMYK_SRGB - 2);
        rgb[j] = kripta_cmyk_srgb[i] + (kripta_cmyk_srgb[i + 1] - kripta_cmyk_srgb[i]) * (q[j] - (float)i);
    }
}

/* Tintas de 0 a 1 a RGB de 0 a 1. */
static inline void kripta_cmyk_rgb(const float cmyk[4], float rgb[3]) {
    float lugar[4];
    for (int d = 0; d < 4; d++) lugar[d] = kripta_cmyk_lugar(d, cmyk[d]);
    kripta_cmyk_nodos_rgb(lugar, rgb);
}

/* Lo mismo con muestras de 8 bits, en 0x1BBGGRR. */
static __attribute__((noinline, unused)) uint32_t kripta_cmyk8_convertir(const uint8_t p[4]) {
    float lugar[4], rgb[3];
    for (int d = 0; d < 4; d++) lugar[d] = kripta_cmyk_lugar8[d][p[d]];
    kripta_cmyk_nodos_rgb(lugar, rgb);
    uint32_t a = 1u << 24;
    for (int j = 0; j < 3; j++) a |= (uint32_t)(rgb[j] * 255.0f + 0.5f) << 8 * j;
    return a;
}

/* Las tablas de un perfil: lado nodos por tinta, la primera la que menos cambia. */
typedef struct kripta_cmyk_perfil {
    int lado;
    float negro;          /* la luz, de 0 a 1, del negro que da el perfil: se lleva a 0, y el blanco se queda */
    float lugar8[4][256]; /* dónde cae cada muestra de 8 bits en los nodos, de 0 a lado - 1 */
    float nodos[][4];     /* como kripta_cmyk_nodos */
} kripta_cmyk_perfil;

/* kripta_cmyk_lugar en los nodos de t. */
static inline float kripta_cmyk_perfil_lugar(const kripta_cmyk_perfil *t, int d, float x) {
    x = x > 0.0f ? (x < 1.0f ? x * 255.0f : 255.0f) : 0.0f;
    const int j = x < 254.0f ? (int)x : 254;
    const float *c = t->lugar8[d];
    return c[j] + (c[j + 1] - c[j]) * (x - (float)j);
}

/* kripta_cmyk_nodos_rgb en los nodos de t, y con su negro. Va aparte: con una sola función para los dos, -ffast-math ordena la
 * cuenta de otra manera y DeviceCMYK cambia de bytes. */
static __attribute__((noinline, unused)) void kripta_cmyk_perfil_nodos_rgb(const kripta_cmyk_perfil *t, const float lugar[4], float rgb[3]) {
    const int lado = t->lado, salto[4] = {lado * lado * lado, lado * lado, lado, 1};
    int p = 0, orden[3] = {1, 2, 3}; /* las tres últimas tintas, de mayor a menor parte */
    float parte[4];
    for (int d = 0; d < 4; d++) {
        const int n = kripta_cmyk_tope((int)lugar[d] - (lugar[d] >= (float)(lado - 1)), lado - 2);
        parte[d] = lugar[d] - (float)n;
        p += salto[d] * n;
    }
    for (int i = 0; i < 3; i++) { /* burbuja: 1-2, 2-3 y 1-2 */
        const int a = orden[i & 1], b = orden[(i & 1) + 1], cambia = -(parte[a] < parte[b]);
        orden[i & 1] = (b & cambia) | (a & ~cambia);
        orden[(i & 1) + 1] = (a & cambia) | (b & ~cambia);
    }
    kripta_cmyk4 f = {0};
    float queda = 1.0f;
    for (int i = 0; i < 4; i++) {
        const float w = i < 3 ? queda - parte[orden[i]] : queda;
        kripta_cmyk4 a, b;
        memcpy(&a, t->nodos[p], sizeof(a));
        memcpy(&b, t->nodos[p + salto[0]], sizeof(b));
        f += (a * (1.0f - parte[0]) + b * parte[0]) * w;
        if (i < 3) {
            queda = parte[orden[i]];
            p += salto[orden[i]];
        }
    }
    kripta_cmyk4 xyz = kripta_cmyk_si(f > 6.0f / 29.0f, f * f * f, (f - 4.0f / 29.0f) * (108.0f / 841.0f));
    xyz = (xyz - t->negro) * (1.0f / (1.0f - t->negro));
    const kripta_cmyk4 v = (kripta_cmyk4){3.0219825f, -0.9437093f, 0.0693876f} * xyz[0] +
                           (kripta_cmyk4){-1.6172090f, 1.9161301f, -0.2289939f} * xyz[1] +
                           (kripta_cmyk4){-0.4047735f, 0.0275792f, 1.1596063f} * xyz[2];
    for (int j = 0; j < 3; j++) { /* la curva de sRGB */
        const float x = v[j] > 0.0f ? (v[j] < 1.0f ? v[j] : 1.0f) : 0.0f, fino = x * 4096.0f, grueso = x * 512.0f + 224.0f;
        const float q = fino < grueso ? fino : grueso;
        const int i = kripta_cmyk_tope((int)q - (q >= (float)(CMYK_SRGB - 1)), CMYK_SRGB - 2);
        rgb[j] = kripta_cmyk_srgb[i] + (kripta_cmyk_srgb[i + 1] - kripta_cmyk_srgb[i]) * (q - (float)i);
    }
}

/* kripta_cmyk_rgb y kripta_cmyk8_convertir con el perfil t. */
static __attribute__((noinline, unused)) void kripta_cmyk_perfil_rgb(const kripta_cmyk_perfil *t, const float cmyk[4], float rgb[3]) {
    float lugar[4];
    for (int d = 0; d < 4; d++) lugar[d] = kripta_cmyk_perfil_lugar(t, d, cmyk[d]);
    kripta_cmyk_perfil_nodos_rgb(t, lugar, rgb);
}

static __attribute__((noinline, unused)) uint32_t kripta_cmyk8_perfil_convertir(const kripta_cmyk_perfil *t, const uint8_t p[4]) {
    float lugar[4], rgb[3];
    for (int d = 0; d < 4; d++) lugar[d] = t->lugar8[d][p[d]];
    kripta_cmyk_perfil_nodos_rgb(t, lugar, rgb);
    uint32_t a = 1u << 24;
    for (int j = 0; j < 3; j++) a |= (uint32_t)(rgb[j] * 255.0f + 0.5f) << 8 * j;
    return a;
}

/* Los últimos colores convertidos, que en una imagen se repiten: cada uno en el sitio que le toca. Se empieza con el perfil
 * (NULL, las tintas del dispositivo) y lo demás a cero, que no es ningún resultado. */
typedef struct kripta_cmyk8_visto {
    uint32_t de, a;
} kripta_cmyk8_visto;
typedef struct kripta_cmyk8 {
    const kripta_cmyk_perfil *perfil;
    kripta_cmyk8_visto visto[1 << CMYK_BITS];
} kripta_cmyk8;

/* Los bytes 0, 1 y 2 son r, g y b. visto tiene 1 << bits sitios. */
static inline uint32_t kripta_cmyk8_en(const kripta_cmyk_perfil *t, kripta_cmyk8_visto *visto, int bits, const uint8_t p[4]) {
    uint32_t de;
    memcpy(&de, p, 4);
    kripta_cmyk8_visto *v = &visto[de * 2654435769u >> (32 - bits)];
    if (v->de != de || !v->a) {
        v->de = de;
        v->a = t ? kripta_cmyk8_perfil_convertir(t, p) : kripta_cmyk8_convertir(p);
    }
    return v->a;
}

static inline uint32_t kripta_cmyk8_rgb(kripta_cmyk8 *m, const uint8_t p[4]) { return kripta_cmyk8_en(m->perfil, m->visto, CMYK_BITS, p); }

#endif /* KRIPTA_CMYK_H */
