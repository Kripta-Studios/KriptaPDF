/* SPDX-License-Identifier: AGPL-3.0-only */
/* KR, resolver: de la rejilla de vueltas a la cobertura (Kripta Studios).
 *
 * Cada subfila trae w << ls celdas con la suma de sentidos de los cortes de cada subcolumna. El prefijo de esas celdas
 * es el número de vueltas en cada subcolumna; aquí se cuenta, píxel a píxel, cuántas quedan dentro según la regla.
 *
 * Un solo recorrido (kr_resolver16) salta los tramos sin cortes y entrega los demás a un núcleo: escalar, AVX2,
 * AVX-512BW (elegidos al ejecutar) o NEON (siempre en arm64). Todo es entero: los cuatro dan exactamente lo mismo.
 *
 * Por qué bastan 16 bits: con n[px] <= 32767 cortes, toda suma parcial P de un píxel cabe en ±32767. Una subcolumna
 * está fuera (regla no nula) si P == -wnd. Si -wnd no cabe en ±32767 no hay ninguna fuera; si cabe, P y -wnd distan
 * menos de 65536 y compararlos módulo 2^16 es exacto, aunque las sumas intermedias den la vuelta. En par-impar solo
 * cuenta el bit bajo de cada celda: el prefijo es un XOR sobre 64 bits. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#if defined(__x86_64__) && defined(__GNUC__)
#include <immintrin.h>
#elif defined(__aarch64__)
#include <arm_neon.h>
#endif

/* Núcleo: np píxeles seguidos, todos con cortes. Suma a cnt, pone d a cero y devuelve las vueltas que salen por la
 * derecha (en par-impar, solo su bit bajo es válido). Los vectoriales piden ls >= 6 (bloques de 64 celdas). */
typedef uint32_t (*kr_tramo_fn)(int16_t *d, int np, int ls, uint32_t wnd, bool par_impar, uint16_t *cnt);

static uint32_t kr_tramo_esc(int16_t *d, int np, int ls, uint32_t wnd, bool par_impar, uint16_t *cnt) {
    const size_t S = (size_t)1 << ls;
    for (int px = 0; px < np; px++, d += S) {
        uint32_t c = 0;
        if (par_impar)
            for (size_t q = 0; q < S; q++) { wnd += (uint32_t)(int32_t)d[q]; c += wnd & 1u; }
        else
            for (size_t q = 0; q < S; q++) { wnd += (uint32_t)(int32_t)d[q]; c += wnd != 0; }
        cnt[px] = (uint16_t)(cnt[px] + c);
        memset(d, 0, S * sizeof *d);
    }
    return wnd;
}

/* -wnd cabe en ±32767: puede haber subcolumnas fuera. */
static inline bool kr_cabe16(uint32_t menos_wnd) { return menos_wnd + 32767u <= 65534u; }

/* Prefijo XOR de 64 bits: el bit q queda con la paridad de los bits 0..q. */
static inline uint64_t kr_prefijo_xor(uint64_t m) {
    m ^= m << 1; m ^= m << 2; m ^= m << 4; m ^= m << 8; m ^= m << 16;
    return m ^ (m << 32);
}

#if defined(__x86_64__) && defined(__GNUC__)
#define KR_AVX2 __attribute__((target("avx2,popcnt")))
#define KR_AVX512 __attribute__((target("avx512f,avx512bw,popcnt")))

/* Prefijo de 8 celdas dentro de cada carril de 128 bits. */
KR_AVX2 static inline __attribute__((always_inline)) __m256i kr_pref_avx2(__m256i x) {
    const __m256i p3 = _mm256_setr_epi8(-1, -1, -1, -1, -1, -1, -1, -1, 6, 7, 6, 7, 6, 7, 6, 7,
                                        -1, -1, -1, -1, -1, -1, -1, -1, 6, 7, 6, 7, 6, 7, 6, 7);
    x = _mm256_add_epi16(x, _mm256_slli_epi64(x, 16));
    x = _mm256_add_epi16(x, _mm256_slli_epi64(x, 32));
    return _mm256_add_epi16(x, _mm256_shuffle_epi8(x, p3));
}

/* Celdas 8j..8j+7 en el carril bajo y 32+8j.. en el alto: las dos mitades del bloque avanzan a la vez. */
KR_AVX2 static inline __attribute__((always_inline)) __m256i kr_dos_avx2(const int16_t *d, int j) {
    return _mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128((const __m128i *)(const void *)(d + 8 * j))),
                                   _mm_loadu_si128((const __m128i *)(const void *)(d + 32 + 8 * j)), 1);
}

KR_AVX2 static inline __attribute__((always_inline)) void kr_cero_avx2(int16_t *d) {
    for (int i = 0; i < 4; i++) _mm256_storeu_si256((__m256i *)(void *)(d + 16 * i), _mm256_setzero_si256());
}

KR_AVX2 static uint32_t kr_tramo_avx2(int16_t *d, int np, int ls, uint32_t wnd, bool par_impar, uint16_t *cnt) {
    const int nb = 1 << (ls - 6);
    if (par_impar) {
        uint64_t par = 0u - (uint64_t)(wnd & 1u);
        for (int px = 0; px < np; px++) {
            uint32_t c = 0;
            for (int b = 0; b < nb; b++, d += 64) {
                uint64_t m = 0;
                for (int i = 0; i < 2; i++) {
                    __m256i u = _mm256_loadu_si256((const __m256i *)(const void *)(d + 32 * i));
                    __m256i v = _mm256_loadu_si256((const __m256i *)(const void *)(d + 32 * i + 16));
                    u = _mm256_packs_epi16(_mm256_slli_epi16(u, 15), _mm256_slli_epi16(v, 15));
                    m |= (uint64_t)(uint32_t)_mm256_movemask_epi8(_mm256_permute4x64_epi64(u, 0xD8)) << (32 * i);
                }
                kr_cero_avx2(d);
                m = kr_prefijo_xor(m) ^ par;
                par = 0u - (m >> 63);
                c += (uint32_t)_mm_popcnt_u64(m);
            }
            cnt[px] = (uint16_t)(cnt[px] + c);
        }
        return (uint32_t)(par & 1u);
    }
    const __m256i p7 = _mm256_set1_epi16(0x0F0E);
    for (int px = 0; px < np; px++) {
        uint32_t fuera = 0, suma = 0;
        const uint32_t obj = 0u - wnd;
        for (int b = 0; b < nb; b++, d += 64) {
            __m256i a0 = kr_pref_avx2(kr_dos_avx2(d, 0)), a1 = kr_pref_avx2(kr_dos_avx2(d, 1));
            __m256i a2 = kr_pref_avx2(kr_dos_avx2(d, 2)), a3 = kr_pref_avx2(kr_dos_avx2(d, 3));
            kr_cero_avx2(d);
            a1 = _mm256_add_epi16(a1, _mm256_shuffle_epi8(a0, p7));
            a2 = _mm256_add_epi16(a2, _mm256_shuffle_epi8(a1, p7));
            a3 = _mm256_add_epi16(a3, _mm256_shuffle_epi8(a2, p7));
            /* La mitad alta se compara con el objetivo menos lo que suma la baja. */
            const __m256i tot = _mm256_shuffle_epi8(a3, p7);
            const __m256i t = _mm256_sub_epi16(_mm256_set1_epi16((short)(obj - suma)),
                                               _mm256_permute2x128_si256(tot, tot, 0x08));
            const __m256i e0 = _mm256_packs_epi16(_mm256_cmpeq_epi16(a0, t), _mm256_cmpeq_epi16(a1, t));
            const __m256i e1 = _mm256_packs_epi16(_mm256_cmpeq_epi16(a2, t), _mm256_cmpeq_epi16(a3, t));
            fuera += (uint32_t)_mm_popcnt_u64((uint64_t)(uint32_t)_mm256_movemask_epi8(e0) << 32 |
                                              (uint32_t)_mm256_movemask_epi8(e1));
            suma += (uint32_t)_mm_cvtsi128_si32(_mm_add_epi16(_mm256_castsi256_si128(tot),
                                                              _mm256_extracti128_si256(tot, 1)));
        }
        cnt[px] = (uint16_t)(cnt[px] + (1u << ls) - (kr_cabe16(obj) ? fuera : 0u));
        wnd += (uint32_t)(int32_t)(int16_t)suma;
    }
    return wnd;
}

/* Prefijo de 32 celdas. */
KR_AVX512 static inline __attribute__((always_inline)) __m512i kr_pref_avx512(__m512i x) {
    const __m512i c3 = _mm512_set1_epi16(3), c7 = _mm512_set1_epi64(0x0007000700070007);
    const __m512i i3 = _mm512_add_epi16(c3, _mm512_set_epi64(0x0018001800180018, 0, 0x0010001000100010, 0,
                                                             0x0008000800080008, 0, 0, 0));
    const __m512i i7 = _mm512_mask_add_epi16(c7, 0xFF000000u, c7, _mm512_set1_epi16(16));
    x = _mm512_add_epi16(x, _mm512_slli_epi64(x, 16));
    x = _mm512_add_epi16(x, _mm512_slli_epi64(x, 32));
    x = _mm512_mask_add_epi16(x, 0xF0F0F0F0u, x, _mm512_permutexvar_epi16(i3, x));
    x = _mm512_mask_add_epi16(x, 0xFF00FF00u, x, _mm512_permutexvar_epi16(i7, x));
    return _mm512_mask_add_epi16(x, 0xFFFF0000u, x, _mm512_permutexvar_epi16(_mm512_set1_epi16(15), x));
}

KR_AVX512 static uint32_t kr_tramo_avx512(int16_t *d, int np, int ls, uint32_t wnd, bool par_impar, uint16_t *cnt) {
    const int nb = 1 << (ls - 6);
    const __m512i cero = _mm512_setzero_si512();
    if (par_impar) {
        const __m512i uno = _mm512_set1_epi16(1);
        uint64_t par = 0u - (uint64_t)(wnd & 1u);
        for (int px = 0; px < np; px++) {
            uint32_t c = 0;
            for (int b = 0; b < nb; b++, d += 64) {
                const uint32_t m0 = _mm512_test_epi16_mask(_mm512_loadu_si512(d), uno);
                const uint32_t m1 = _mm512_test_epi16_mask(_mm512_loadu_si512(d + 32), uno);
                _mm512_storeu_si512(d, cero);
                _mm512_storeu_si512(d + 32, cero);
                const uint64_t m = kr_prefijo_xor((uint64_t)m1 << 32 | m0) ^ par;
                par = 0u - (m >> 63);
                c += (uint32_t)_mm_popcnt_u64(m);
            }
            cnt[px] = (uint16_t)(cnt[px] + c);
        }
        return (uint32_t)(par & 1u);
    }
    const __m512i p31 = _mm512_set1_epi16(31);
    for (int px = 0; px < np; px++) {
        const uint32_t obj = 0u - wnd;
        const __m512i t = _mm512_set1_epi16((short)obj);
        __m512i ac = cero;
        uint32_t fuera = 0;
        for (int b = 0; b < nb; b++, d += 64) {
            const __m512i a0 = _mm512_add_epi16(kr_pref_avx512(_mm512_loadu_si512(d)), ac);
            __m512i a1 = kr_pref_avx512(_mm512_loadu_si512(d + 32));
            _mm512_storeu_si512(d, cero);
            _mm512_storeu_si512(d + 32, cero);
            a1 = _mm512_add_epi16(a1, _mm512_permutexvar_epi16(p31, a0));
            ac = _mm512_permutexvar_epi16(p31, a1);
            fuera += (uint32_t)_mm_popcnt_u64((uint64_t)_mm512_cmpeq_epi16_mask(a0, t) << 32 |
                                              _mm512_cmpeq_epi16_mask(a1, t));
        }
        cnt[px] = (uint16_t)(cnt[px] + (1u << ls) - (kr_cabe16(obj) ? fuera : 0u));
        wnd += (uint32_t)(int32_t)(int16_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(ac));
    }
    return wnd;
}

static inline kr_tramo_fn kr_tramo_elegir(void) {
    if (__builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("popcnt")) return kr_tramo_avx512;
    if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("popcnt")) return kr_tramo_avx2;
    return kr_tramo_esc;
}

#elif defined(__aarch64__)

/* Los 64 bits bajos de 64 celdas, la primera en el bit 0. */
static inline uint64_t kr_bits_neon(const int16_t *d) {
    static const uint8_t pesos[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
    const uint8x16_t p = vld1q_u8(pesos), uno = vdupq_n_u8(1);
    uint8x16_t v[4];
    for (int i = 0; i < 4; i++) {
        const uint8x16_t a = vreinterpretq_u8_s16(vld1q_s16(d + 16 * i));
        const uint8x16_t b = vreinterpretq_u8_s16(vld1q_s16(d + 16 * i + 8));
        v[i] = vandq_u8(vtstq_u8(vuzp1q_u8(a, b), uno), p);
    }
    const uint8x16_t s = vpaddq_u8(vpaddq_u8(v[0], v[1]), vpaddq_u8(v[2], v[3]));
    return vgetq_lane_u64(vreinterpretq_u64_u8(vpaddq_u8(s, s)), 0);
}

static inline void kr_cero_neon(int16_t *d) {
    for (int i = 0; i < 8; i++) vst1q_s16(d + 8 * i, vdupq_n_s16(0));
}

/* Celdas sin signo: con GCC, sumar vectores con signo es el operador + y desbordar sería indefinido. */
static inline uint16x8_t kr_leer_neon(const int16_t *d) { return vreinterpretq_u16_s16(vld1q_s16(d)); }

/* Vueltas (módulo 2^16) de un bloque de 64 celdas, con ac = las que llegan en todos los carriles; devuelve cuántas
 * subcolumnas quedan a cero, por carriles, sumadas a fuera, y deja en ac las que salen.
 * Subiendo, cada nivel suma parejas y guarda la segunda de cada una; arriba quedan 8 totales de 8 celdas, cuyo prefijo
 * cuesta tres sumas. Bajando, el prefijo de una pareja menos su segunda celda es el prefijo de la primera. Son 47
 * operaciones por bloque: ni trasponer 8 x 8 (58) ni el prefijo dentro de cada registro (~80) bajan de ahí. */
static inline uint16x8_t kr_bloque_neon(const int16_t *d, uint16x8_t *ac, uint16x8_t fuera) {
    const uint16x8_t cero = vdupq_n_u16(0);
    uint16x8_t s1[4], o1[4], s2[2], o2[2], v2[2];
    for (int i = 0; i < 4; i++) {
        const uint16x8_t a = kr_leer_neon(d + 16 * i), b = kr_leer_neon(d + 16 * i + 8);
        s1[i] = vpaddq_u16(a, b);
        o1[i] = vuzp2q_u16(a, b);
    }
    for (int i = 0; i < 2; i++) {
        s2[i] = vpaddq_u16(s1[2 * i], s1[2 * i + 1]);
        o2[i] = vuzp2q_u16(s1[2 * i], s1[2 * i + 1]);
    }
    const uint16x8_t o3 = vuzp2q_u16(s2[0], s2[1]);
    uint16x8_t p = vpaddq_u16(s2[0], s2[1]);
    p = vaddq_u16(p, vextq_u16(cero, p, 7));
    p = vaddq_u16(p, vextq_u16(cero, p, 6));
    p = vaddq_u16(p, vextq_u16(cero, p, 4));
    p = vaddq_u16(p, *ac);
    *ac = vdupq_laneq_u16(p, 7);
    const uint16x8_t p0 = vsubq_u16(p, o3);
    v2[0] = vzip1q_u16(p0, p);
    v2[1] = vzip2q_u16(p0, p);
    for (int i = 0; i < 2; i++) {
        const uint16x8_t q = vsubq_u16(v2[i], o2[i]);
        const uint16x8_t a = vzip1q_u16(q, v2[i]), b = vzip2q_u16(q, v2[i]);
        /* Último nivel: la primera de la pareja es cero si el prefijo es igual a la segunda celda. */
        fuera = vsubq_u16(vsubq_u16(fuera, vceqzq_u16(a)), vceqq_u16(a, o1[2 * i]));
        fuera = vsubq_u16(vsubq_u16(fuera, vceqzq_u16(b)), vceqq_u16(b, o1[2 * i + 1]));
    }
    return fuera;
}

static uint32_t kr_tramo_neon(int16_t *d, int np, int ls, uint32_t wnd, bool par_impar, uint16_t *cnt) {
    const int nb = 1 << (ls - 6);
    if (par_impar) {
        uint64_t par = 0u - (uint64_t)(wnd & 1u);
        for (int px = 0; px < np; px++) {
            uint32_t c = 0;
            for (int b = 0; b < nb; b++, d += 64) {
                const uint64_t m = kr_prefijo_xor(kr_bits_neon(d)) ^ par;
                kr_cero_neon(d);
                par = 0u - (m >> 63);
                c += vaddv_u8(vcnt_u8(vcreate_u8(m)));
            }
            cnt[px] = (uint16_t)(cnt[px] + c);
        }
        return (uint32_t)(par & 1u);
    }
    for (int px = 0; px < np; px++) {
        uint16x8_t ac = vdupq_n_u16((uint16_t)wnd), fuera = vdupq_n_u16(0);
        for (int b = 0; b < nb; b++, d += 64) {
            fuera = kr_bloque_neon(d, &ac, fuera);
            kr_cero_neon(d);
        }
        cnt[px] = (uint16_t)(cnt[px] + (1u << ls) - (kr_cabe16(0u - wnd) ? vaddvq_u16(fuera) : 0u));
        wnd += (uint32_t)(int32_t)(int16_t)(uint16_t)(vgetq_lane_u16(ac, 0) - wnd);
    }
    return wnd;
}

static inline kr_tramo_fn kr_tramo_elegir(void) { return kr_tramo_neon; }

#else
static inline kr_tramo_fn kr_tramo_elegir(void) { return kr_tramo_esc; }
#endif

/* Primer píxel de [px, w) con cortes, o w. */
static inline int kr_saltar_vacios(const uint32_t *n, int px, int w) {
    for (; w - px >= 8; px += 8) {
        uint64_t v[4];
        memcpy(v, n + px, sizeof v);
        if (v[0] | v[1] | v[2] | v[3]) break;
    }
    while (px < w && n[px] == 0) px++;
    return px;
}

/* El píxel entero vale la regla de las vueltas que llegan. */
static inline void kr_llenar(uint16_t *cnt, int a, int b, int ls, uint32_t wnd, bool par_impar) {
    if (par_impar ? (wnd & 1u) != 0 : wnd != 0)
        for (int px = a; px < b; px++) cnt[px] = (uint16_t)(cnt[px] + (1u << ls));
}

static inline uint32_t kr_resolver16_con(kr_tramo_fn tramo, int16_t *d, uint32_t *n, int w, int ls, int32_t wnd0,
                                     bool par_impar, uint16_t *cnt) {
    uint32_t wnd = (uint32_t)wnd0;
    for (int px = 0; px < w;) {
        const int a = kr_saltar_vacios(n, px, w);
        kr_llenar(cnt, px, a, ls, wnd, par_impar);
        int b = a;
        while (b < w && n[b] != 0) n[b++] = 0;
        if (b > a) wnd = tramo(d + ((size_t)a << ls), b - a, ls, wnd, par_impar, cnt + a);
        px = b;
    }
    return wnd;
}

/* Una subfila: suma a cnt[px] cuántas de las S = 1 << ls subcolumnas del píxel px quedan dentro según la regla.
 * d: w << ls celdas (suma de sentidos de los cortes de cada subcolumna); n[px]: cortes del píxel (0: no se lee d y
 * el píxel entero vale la regla de las vueltas que llegan; <= 32767); wnd: vueltas a la izquierda de x = 0.
 * Deja a cero d y n en los píxeles tocados y devuelve las vueltas que siguen a la derecha (en par-impar solo es
 * válido el bit bajo). Con ls < 6 va por el núcleo escalar. */
static uint32_t kr_resolver16(int16_t *d, uint32_t *n, int w, int ls, int32_t wnd, bool par_impar, uint16_t *cnt) {
    return kr_resolver16_con(ls >= 6 ? kr_tramo_elegir() : kr_tramo_esc, d, n, w, ls, wnd, par_impar, cnt);
}

/* Lo mismo con celdas de 32 bits, sin tope de cortes por píxel (filas con algún n[px] > 32767: raras, escalar). */
static void kr_resolver32(int32_t *d, uint32_t *n, int w, int ls, int32_t wnd0, bool par_impar, uint16_t *cnt) {
    const size_t S = (size_t)1 << ls;
    uint32_t wnd = (uint32_t)wnd0;
    for (int px = 0; px < w; px++) {
        const int a = kr_saltar_vacios(n, px, w);
        kr_llenar(cnt, px, a, ls, wnd, par_impar);
        px = a;
        if (px == w) break;
        int32_t *c = d + ((size_t)px << ls);
        uint32_t dentro = 0;
        for (size_t q = 0; q < S; q++) {
            wnd += (uint32_t)c[q];
            dentro += par_impar ? (wnd & 1u) : (uint32_t)(wnd != 0);
        }
        cnt[px] = (uint16_t)(cnt[px] + dentro);
        memset(c, 0, S * sizeof *c);
        n[px] = 0;
    }
}
