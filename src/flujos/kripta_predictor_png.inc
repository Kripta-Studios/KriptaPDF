/* SPDX-License-Identifier: AGPL-3.0-only */
/* Los filtros de fila de los predictores PNG, 10 a 15 (Kripta Studios). bp_stream.c lo incluye.
 * Sustituye a bp_unfilter_png_row de kret-pdf-engine arena-5f0974a (© no0bie, AGPL-3.0-only), del que conserva el bucle de
 * Izquierda con 3 bytes por píxel y el poder deshacer en el mismo búfer.
 *
 * Los bucles anchos usan los vectores del compilador (vector_size) y solo operaciones enteras: el mismo texto da NEON en
 * arm64 y SSE2 en x86-64, y los mismos bytes que las definiciones de la norma, que son los bucles de un byte que
 * acaban cada tramo.
 *
 * Media y Paeth dependen del píxel de la izquierda ya deshecho, así que van píxel a píxel; con 3, 4, 6 y 8 bytes por
 * píxel, sus bytes van a la vez, uno por carril. */

typedef uint8_t bp_png_16 __attribute__((vector_size(16)));
typedef uint8_t bp_png_8 __attribute__((vector_size(8)));
typedef uint16_t bp_png_u16 __attribute__((vector_size(16)));
typedef int16_t bp_png_i16 __attribute__((vector_size(16)));

/* Paeth elige, de a, b y c, el más cercano a a + b - c (con empate, en ese orden). Con t = 3c - (a + b): si t llega al
 * mayor de a y b, es el menor; si no pasa del menor, es el mayor; entre los dos, es c. */
static inline uint8_t bp_paeth(uint8_t a, uint8_t b, uint8_t c) {
    const int t = 3 * (int)c - ((int)a + (int)b);
    const int lo = a < b ? a : b, hi = a < b ? b : a;
    const int r = hi <= t ? lo : c;
    return (uint8_t)(t <= lo ? hi : r);
}

/* bp_png_leer: un píxel de bpp bytes (3, 4, 6 u 8) en los primeros carriles; lee BP_PNG_ANCHO(bpp) bytes.
 * bp_png_poner: los bpp primeros bytes de v. bp_png_abrir: los 8 carriles, a 16 bits.
 * GCC hace por la pila las copias que no llenan el vector (y leer a trozos lo que se acaba de escribir entero espera a la
 * memoria en cada píxel) y ensancha carril a carril: con él, las copias pasan por un entero y ensanchar es intercalar
 * ceros. bp_png_elegir: x donde m es todo unos, y donde es cero; en arm64 GCC lo reparte en tres operaciones seguidas, y en
 * Paeth cada una alarga la cadena de un píxel al siguiente. */
#define BP_PNG_ANCHO(bpp) ((bpp) <= 4 ? (size_t)4 : (size_t)8)
#if defined(__GNUC__) && !defined(__clang__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
typedef uint64_t bp_png_u64 __attribute__((vector_size(16)));
typedef uint32_t bp_png_u32 __attribute__((vector_size(8)));
static inline __attribute__((always_inline)) bp_png_8 bp_png_leer(const uint8_t *p, size_t bpp) {
    bp_png_u32 v = {0, 0};
    uint32_t x;
    if (BP_PNG_ANCHO(bpp) == sizeof(v)) memcpy(&v, p, sizeof(v));
    else { memcpy(&x, p, sizeof(x)); v = (bp_png_u32){x, 0}; }
    return (bp_png_8)v;
}
static inline __attribute__((always_inline)) void bp_png_poner(uint8_t *p, bp_png_8 v, size_t bpp) {
    const uint32_t x = ((bp_png_u32)v)[0], y = ((bp_png_u32)v)[1];
    if (bpp == 3) {
        const uint16_t dos = (uint16_t)x;
        memcpy(p, &dos, 2);
        p[2] = (uint8_t)(x >> 16);
    } else if (bpp == 8) {
        memcpy(p, &v, 8);
    } else {
        memcpy(p, &x, 4);
        if (bpp == 6) memcpy(p + 4, &y, 2);
    }
}
static inline __attribute__((always_inline)) bp_png_i16 bp_png_abrir(bp_png_8 v) {
    const bp_png_16 cero = {0}, x = (bp_png_16)(bp_png_u64){(uint64_t)v, 0};
    return (bp_png_i16)__builtin_shuffle(x, cero, (bp_png_16){0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23});
}
#if KRIPTA_NEON
#include "sistema/kripta_neon_wasm.h"
#define bp_png_elegir(m, x, y) ((bp_png_i16)vbslq_s16((uint16x8_t)(m), (int16x8_t)(x), (int16x8_t)(y)))
#define bp_png_mitad(a, b) ((bp_png_8)vhadd_u8((uint8x8_t)(a), (uint8x8_t)(b)))
#endif
#else
static inline __attribute__((always_inline)) bp_png_8 bp_png_leer(const uint8_t *p, size_t bpp) {
    bp_png_8 v = {0};
    memcpy(&v, p, BP_PNG_ANCHO(bpp));
    return v;
}
#define bp_png_poner(p, v, bpp) memcpy((p), &(v), (bpp))
#define bp_png_abrir(v) __builtin_convertvector((v), bp_png_i16)
#endif
#ifndef bp_png_elegir
#define bp_png_elegir(m, x, y) (((x) & (m)) | ((y) & ~(m)))
/* (a + b) >> 1 en cada carril */
#define bp_png_mitad(a, b) \
    __builtin_convertvector((bp_png_u16)((bp_png_u16)bp_png_abrir(a) + (bp_png_u16)bp_png_abrir(b)) >> 1, bp_png_8)
#endif

/* Media (f = 3) o Paeth (f = 4) desde el byte i, principio de un píxel, mientras quepa una lectura ancha antes de i1.
 * Devuelve por dónde va. */
static inline __attribute__((always_inline)) size_t bp_png_pixeles(uint8_t f, const uint8_t *src, const uint8_t *prev,
                                                                   uint8_t *dst, size_t i, size_t i1, size_t bpp) {
    const bp_png_8 cero = {0};
    if (i1 - i < BP_PNG_ANCHO(bpp)) return i;
    bp_png_8 a8 = cero, c8 = cero;
    if (i >= bpp) {
        memcpy(&a8, dst + i - bpp, bpp);
        memcpy(&c8, prev + i - bpp, bpp);
    }
    if (f == 3) {
        for (; i1 - i >= BP_PNG_ANCHO(bpp); i += bpp) {
            a8 = bp_png_leer(src + i, bpp) + bp_png_mitad(a8, bp_png_leer(prev + i, bpp));
            bp_png_poner(dst + i, a8, bpp);
        }
        return i;
    }
    /* De la vuelta anterior solo llega a, y pasa por pocas operaciones seguidas: lo que sale de b y de c se calcula aparte.
     * Con l = 3c - 2b, Paeth da a si a no está entre b y l (sin contarlos), y si está, el menor de b y c hasta la mitad de
     * 3c - b y el mayor desde ella; en la mitad justa, b. El byte del flujo se suma ya a los tres candidatos. */
    bp_png_i16 a = bp_png_abrir(a8), c = bp_png_abrir(c8);
    for (; i1 - i >= BP_PNG_ANCHO(bpp); i += bpp) {
        const bp_png_i16 b = bp_png_abrir(bp_png_leer(prev + i, bpp));
        const bp_png_i16 x = bp_png_abrir(bp_png_leer(src + i, bpp));
        const bp_png_i16 e = c - b, l = c + e + e, mitad = (c + c + e + (b >= c)) >> 1;
        const bp_png_i16 mb = b < l, mc = b < c;
        const bp_png_i16 desde = bp_png_elegir(mb, b, l), hasta = bp_png_elegir(mb, l, b);
        const bp_png_i16 menor = (bp_png_elegir(mc, b, c) + x) & 255, mayor = (bp_png_elegir(mc, c, b) + x) & 255;
        const bp_png_i16 entre = (a > desde) & (a < hasta), baja = a <= mitad;
        a = bp_png_elegir(entre, bp_png_elegir(baja, menor, mayor), (a + x) & 255);
        c = b;
        a8 = __builtin_convertvector(a, bp_png_8);
        bp_png_poner(dst + i, a8, bpp);
    }
    return i;
}

/* Un bucle para cada filtro y cada tamaño de píxel. */
#define BP_PNG_PIXELES(n) (f == 3 ? bp_png_pixeles(3, src, prev, dst, i, i1, n) : bp_png_pixeles(4, src, prev, dst, i, i1, n))

/* Izquierda (f = 1), media (3) o Paeth (4) con un byte por píxel: el de la izquierda no pasa por la memoria. */
static inline __attribute__((always_inline)) void bp_png_bytes(uint8_t f, const uint8_t *src, const uint8_t *prev,
                                                               uint8_t *dst, size_t i, size_t i1) {
    uint8_t a = i ? dst[i - 1] : 0, c = i && prev ? prev[i - 1] : 0;
    for (; i < i1; i++) {
        const uint8_t b = prev ? prev[i] : 0;
        a = (uint8_t)(src[i] + (f == 1 ? a : f == 3 ? (a + b) >> 1 : bp_paeth(a, b, c)));
        c = b;
        dst[i] = a;
    }
}

/* Deshace el filtro f en los bytes [i, i1) de una fila; los de antes ya están en dst, e i es principio de un píxel (de bpp
 * bytes). prev es la fila de arriba ya deshecha, o NULL en la primera, donde cuenta como ceros. src y dst pueden
 * solaparse si dst no va por delante: se lee antes de escribir y se escribe solo [i, i1). */
static void bp_png_tramo(uint8_t f, const uint8_t *src, const uint8_t *prev, uint8_t *dst, size_t i, size_t i1,
                         size_t bpp) {
    if (i >= i1) return;
    /* Con ceros arriba, Paeth da siempre el de la izquierda. */
    if (!prev && f == 2) f = 0;
    if (!prev && f == 4) f = 1;
    if (bpp == 1 && (f == 1 || f == 3 || f == 4)) {
        if (f == 1) bp_png_bytes(1, src, NULL, dst, i, i1);
        else if (f == 3) bp_png_bytes(3, src, prev, dst, i, i1);
        else bp_png_bytes(4, src, prev, dst, i, i1);
        return;
    }
    switch (f) {
        default:
        case 0: /* Ninguno */
            if (dst != src) memmove(dst + i, src + i, i1 - i);
            break;
        case 1: /* Izquierda */
            for (; i < bpp && i < i1; i++) dst[i] = src[i];
            if (bpp == 3 && i < i1) {
                uint8_t r = dst[i - 3], g = dst[i - 2], b = dst[i - 1];
                for (; i1 - i >= 3; i += 3) {
                    r = (uint8_t)(r + src[i]);
                    g = (uint8_t)(g + src[i + 1]);
                    b = (uint8_t)(b + src[i + 2]);
                    dst[i] = r;
                    dst[i + 1] = g;
                    dst[i + 2] = b;
                }
            } else if (bpp == 4 && i < i1) {
                bp_png_8 a = {0};
                memcpy(&a, dst + i - 4, 4);
                for (; i1 - i >= 4; i += 4) {
                    a += bp_png_leer(src + i, 4);
                    bp_png_poner(dst + i, a, 4);
                }
            }
            for (; i < i1; i++) dst[i] = (uint8_t)(src[i] + dst[i - bpp]);
            break;
        case 2: /* Arriba */
            for (; i1 - i >= sizeof(bp_png_16); i += sizeof(bp_png_16)) {
                bp_png_16 x, b;
                memcpy(&x, src + i, sizeof(x));
                memcpy(&b, prev + i, sizeof(b));
                x += b;
                memcpy(dst + i, &x, sizeof(x));
            }
            for (; i < i1; i++) dst[i] = (uint8_t)(src[i] + prev[i]);
            break;
        case 3: /* Media */
        case 4: /* Paeth */
            if (prev && bpp == 3) i = BP_PNG_PIXELES(3);
            else if (prev && bpp == 4) i = BP_PNG_PIXELES(4);
            else if (prev && bpp == 6) i = BP_PNG_PIXELES(6);
            else if (prev && bpp == 8) i = BP_PNG_PIXELES(8);
            for (; i < i1; i++) {
                const uint8_t a = i >= bpp ? dst[i - bpp] : 0, b = prev ? prev[i] : 0;
                if (f == 3) dst[i] = (uint8_t)(src[i] + ((a + b) >> 1));
                else dst[i] = (uint8_t)(src[i] + bp_paeth(a, b, i >= bpp ? prev[i - bpp] : 0));
            }
            break;
    }
}
