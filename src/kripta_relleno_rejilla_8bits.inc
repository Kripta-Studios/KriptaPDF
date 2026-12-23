/* SPDX-License-Identifier: AGPL-3.0-only */
/* KR, la fila con celdas de 8 bits (Kripta Studios, 2026-12-22). kripta_relleno_rejilla.inc lo incluye detrás de sus
 * núcleos de cortes.
 *
 * Qué es. La rejilla en anillo de KR, con un octeto por celda. Una celda sin cortes vale 128, y así la suma de 1 que no
 * cabe se ve en el acarreo (bit 8 del resultado).
 *
 * Exactitud. El número de vueltas es exacto. Al sembrar se vigila cada suma: el lote que desborda alguna celda se
 * deshace (las sumas módulo 256 son reversibles) y sus cortes van a la lista de su tesela, que se resuelve con celdas
 * de 32 bits si tampoco así caben. Al resolver, por bloques de 64 celdas: si la suma de |celda| del bloque no
 * pasa de 127, su prefijo cabe en 8 bits y una subcolumna está fuera solo si vale -vueltas; si pasa, celda a celda.
 *
 * Anillo y teselas. Se siembran los bloques que empiezan en una tesela (1 << KR8_TESELA_LOG2 píxeles) y se resuelve la
 * tesela. Los bloques más anchos que el anillo van antes, a las listas. Si faltara memoria para una lista, la fila se
 * hace sin ellas, despacio (kr8_fila_lenta): una vez empezado a pintar no hay vuelta atrás a K0. */

#define KR8_ANILLO (1 << 17)      /* celdas del anillo, por subfila (potencia de dos): 4 subfilas en media L2 de 1 MB */
#define KR8_TESELA_LOG2 4         /* píxeles que se resuelven de una vez */

/* ------------------------------------------------------------------------------------------ resolver */

/* Prefijo XOR de 64 bits: el bit q queda con la paridad de los bits 0..q. */
static inline uint64_t kr_prefijo_xor(uint64_t m) {
    m ^= m << 1; m ^= m << 2; m ^= m << 4; m ^= m << 8; m ^= m << 16;
    return m ^ (m << 32);
}

typedef uint32_t (*kr8_tramo_fn)(uint8_t *c, int np, int ls, uint32_t wnd, bool par_impar, uint16_t *cnt);

static uint32_t kr8_lento(const uint8_t *c, int n, uint32_t wnd, bool par_impar, uint32_t *dentro) {
    uint32_t k = 0;
    for (int q = 0; q < n; q++) { wnd += (uint32_t)(c[q] - 128); k += par_impar ? wnd & 1u : wnd != 0; }
    *dentro += k;
    return wnd;
}
static uint32_t kr8_tramo_esc(uint8_t *c, int np, int ls, uint32_t wnd, bool par_impar, uint16_t *cnt) {
    for (int px = 0; px < np; px++, c += (size_t)1 << ls) {
        uint32_t k = 0;
        wnd = kr8_lento(c, 1 << ls, wnd, par_impar, &k);
        cnt[px] = (uint16_t)(cnt[px] + k);
        memset(c, 128, (size_t)1 << ls);
    }
    return wnd;
}

#if defined(__x86_64__)
#define KR8_V4 __attribute__((target("avx512f,avx512bw,popcnt")))
#define KR8_V3 __attribute__((target("avx2,popcnt")))

KR8_V4 static uint32_t kr8_tramo_avx512(uint8_t *c, int np, int ls, uint32_t wnd, bool par_impar, uint16_t *cnt) {
    const __m512i cero = _mm512_setzero_si512(), ult = _mm512_set1_epi8(15), sesgo = _mm512_set1_epi8((char)128);
    const int nb = 1 << (ls - 6);
    for (int px = 0; px < np; px++) {
        uint32_t k = 0;
        for (int b = 0; b < nb; b++, c += 64) {
            __m512i x = _mm512_xor_si512(_mm512_loadu_si512(c), sesgo);
            const __mmask64 nz = _mm512_test_epi8_mask(x, x);
            if (nz == 0) { k += (par_impar ? wnd & 1u : wnd != 0) ? 64 : 0; continue; }
            if (par_impar) {
                const uint64_t m = kr_prefijo_xor(_mm512_movepi8_mask(_mm512_slli_epi16(x, 7))) ^ (0u - (uint64_t)(wnd & 1u));
                k += (uint32_t)_mm_popcnt_u64(m);
                wnd = (uint32_t)(m >> 63);
                _mm512_storeu_si512(c, sesgo);
                continue;
            }
            /* suma de las positivas y de todos los valores absolutos (el de -128 vale 128 sin signo), en las mitades de 64 bits */
            const __m512i sp = _mm512_sad_epu8(_mm512_max_epi8(x, cero), cero);
            const __m512i sn = _mm512_sad_epu8(_mm512_abs_epi8(x), cero);
            const __m512i s = _mm512_or_si512(sp, _mm512_slli_epi64(sn, 32));
            const __m256i s4 = _mm256_add_epi64(_mm512_castsi512_si256(s), _mm512_extracti64x4_epi64(s, 1));
            const __m128i s2 = _mm_add_epi64(_mm256_castsi256_si128(s4), _mm256_extracti128_si256(s4, 1));
            const uint64_t pn = (uint64_t)_mm_cvtsi128_si64(_mm_add_epi64(s2, _mm_unpackhi_epi64(s2, s2)));
            const uint32_t po = (uint32_t)pn, ne = (uint32_t)(pn >> 32) - po, obj = 0u - wnd;
            if (po + ne > 127u) wnd = kr8_lento(c, 64, wnd, false, &k);
            else {
                x = _mm512_add_epi8(x, _mm512_bslli_epi128(x, 1));
                x = _mm512_add_epi8(x, _mm512_bslli_epi128(x, 2));
                x = _mm512_add_epi8(x, _mm512_bslli_epi128(x, 4));
                x = _mm512_add_epi8(x, _mm512_bslli_epi128(x, 8));
                __m512i a = _mm512_shuffle_epi8(x, ult);
                a = _mm512_alignr_epi64(a, cero, 6);        /* un carril de 128 hacia arriba */
                a = _mm512_add_epi8(a, _mm512_alignr_epi64(a, cero, 6));
                a = _mm512_add_epi8(a, _mm512_alignr_epi64(a, cero, 4));
                x = _mm512_add_epi8(x, a);
                const uint32_t f = (uint32_t)_mm_popcnt_u64(_mm512_cmpeq_epi8_mask(x, _mm512_set1_epi8((char)obj)));
                k += 64u - (obj + ne > po + ne ? 0u : f);   /* -vueltas fuera de [-ne, po]: ninguna queda a cero */
                wnd += po - ne;
            }
            _mm512_storeu_si512(c, sesgo);
        }
        cnt[px] = (uint16_t)(cnt[px] + k);
    }
    return wnd;
}

KR8_V3 static inline __attribute__((always_inline)) __m256i kr8_pref_avx2(__m256i x) {
    x = _mm256_add_epi8(x, _mm256_slli_epi64(x, 8));
    x = _mm256_add_epi8(x, _mm256_slli_epi64(x, 16));
    x = _mm256_add_epi8(x, _mm256_slli_epi64(x, 32));
    x = _mm256_add_epi8(x, _mm256_shuffle_epi8(x, _mm256_setr_epi8(-1, -1, -1, -1, -1, -1, -1, -1, 7, 7, 7, 7, 7, 7, 7, 7,
                                                                   -1, -1, -1, -1, -1, -1, -1, -1, 7, 7, 7, 7, 7, 7, 7, 7)));
    return _mm256_add_epi8(x, _mm256_shuffle_epi8(_mm256_permute2x128_si256(x, x, 0x08), _mm256_set1_epi8(15)));
}
KR8_V3 static uint32_t kr8_tramo_avx2(uint8_t *c, int np, int ls, uint32_t wnd, bool par_impar, uint16_t *cnt) {
    const __m256i cero = _mm256_setzero_si256(), sesgo = _mm256_set1_epi8((char)128);
    const int nb = 1 << (ls - 6);
    for (int px = 0; px < np; px++) {
        uint32_t k = 0;
        for (int b = 0; b < nb; b++, c += 64) {
            __m256i *q = (__m256i *)(void *)c;
            __m256i x = _mm256_xor_si256(_mm256_loadu_si256(q), sesgo), y = _mm256_xor_si256(_mm256_loadu_si256(q + 1), sesgo);
            const __m256i o = _mm256_or_si256(x, y);
            if (_mm256_testz_si256(o, o)) { k += (par_impar ? wnd & 1u : wnd != 0) ? 64 : 0; continue; }
            if (par_impar) {
                const uint64_t m = kr_prefijo_xor((uint64_t)(uint32_t)_mm256_movemask_epi8(_mm256_slli_epi16(y, 7)) << 32 |
                                                  (uint32_t)_mm256_movemask_epi8(_mm256_slli_epi16(x, 7))) ^ (0u - (uint64_t)(wnd & 1u));
                k += (uint32_t)_mm_popcnt_u64(m);
                wnd = (uint32_t)(m >> 63);
                _mm256_storeu_si256(q, sesgo); _mm256_storeu_si256(q + 1, sesgo);
                continue;
            }
            const __m256i p2 = _mm256_add_epi64(_mm256_sad_epu8(_mm256_max_epi8(x, cero), cero), _mm256_sad_epu8(_mm256_max_epi8(y, cero), cero));
            const __m256i n2 = _mm256_add_epi64(_mm256_sad_epu8(_mm256_abs_epi8(x), cero), _mm256_sad_epu8(_mm256_abs_epi8(y), cero));
            const __m256i s4 = _mm256_or_si256(p2, _mm256_slli_epi64(n2, 32));
            const __m128i s2 = _mm_add_epi64(_mm256_castsi256_si128(s4), _mm256_extracti128_si256(s4, 1));
            const uint64_t pn = (uint64_t)_mm_cvtsi128_si64(_mm_add_epi64(s2, _mm_unpackhi_epi64(s2, s2)));
            const uint32_t po = (uint32_t)pn, ne = (uint32_t)(pn >> 32) - po, obj = 0u - wnd;
            if (po + ne > 127u) wnd = kr8_lento(c, 64, wnd, false, &k);
            else {
                x = kr8_pref_avx2(x);
                y = kr8_pref_avx2(y);
                y = _mm256_add_epi8(y, _mm256_permute4x64_epi64(_mm256_shuffle_epi8(x, _mm256_set1_epi8(15)), 0xFF));
                const __m256i t = _mm256_set1_epi8((char)obj);
                const uint32_t f = (uint32_t)_mm_popcnt_u64((uint64_t)(uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(y, t)) << 32 |
                                                            (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(x, t)));
                k += 64u - (obj + ne > po + ne ? 0u : f);
                wnd += po - ne;
            }
            _mm256_storeu_si256(q, sesgo); _mm256_storeu_si256(q + 1, sesgo);
        }
        cnt[px] = (uint16_t)(cnt[px] + k);
    }
    return wnd;
}
static kr8_tramo_fn kr8_tramo_elegir(void) {
    if (__builtin_cpu_supports("avx512bw")) return kr8_tramo_avx512;
    if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("popcnt")) return kr8_tramo_avx2;
    return kr8_tramo_esc;
}
#else
/* Un píxel entero sin salir de los registros vectoriales: las vueltas también en 8 bits. false (y nada tocado) si
 * podrían no caber: las que llegan a algún bloque de 64, o la suma de |celda| de alguno (acotada por carriles). */
static inline bool kr8_pixel_neon(uint8_t *c, int nb, uint32_t *wnd, uint32_t *fuera) {
    const uint8x16_t cero = vdupq_n_u8(0), sesgo = vdupq_n_u8(128);
    if (*wnd + 127u > 254u) return false;
    int8x16_t w = vdupq_n_s8((int8_t)*wnd);
    uint8x16_t f = cero, mal = cero, peor = cero;
    for (int b = 0; b < nb; b++, c += 64) {
        uint8x16_t u[4], s1[2], o1[2], z[2];
        for (int i = 0; i < 4; i++) u[i] = vld1q_u8(c + 16 * i);
        z[0] = vqaddq_u8(vabdq_u8(u[0], sesgo), vabdq_u8(u[1], sesgo));
        z[1] = vqaddq_u8(vabdq_u8(u[2], sesgo), vabdq_u8(u[3], sesgo));
        peor = vmaxq_u8(peor, vqaddq_u8(z[0], z[1]));
        /* con el sesgo puesto: 128 + 128 = 0, así que las sumas de dos ya salen sin él; las celdas sueltas, no */
        for (int i = 0; i < 2; i++) { s1[i] = vpaddq_u8(u[2 * i], u[2 * i + 1]); o1[i] = veorq_u8(vuzp2q_u8(u[2 * i], u[2 * i + 1]), sesgo); }
        uint8x16_t p = vpaddq_u8(s1[0], s1[1]);
        const uint8x16_t o2 = vuzp2q_u8(s1[0], s1[1]);
        p = vaddq_u8(p, vextq_u8(cero, p, 15));
        p = vaddq_u8(p, vextq_u8(cero, p, 14));
        p = vaddq_u8(p, vextq_u8(cero, p, 12));
        p = vaddq_u8(p, vextq_u8(cero, p, 8));
        const int8x16_t t = vreinterpretq_s8_u8(vdupq_laneq_u8(p, 15));
        p = vaddq_u8(p, vreinterpretq_u8_s8(w));
        const int8x16_t w2 = vreinterpretq_s8_u8(vaddq_u8(vreinterpretq_u8_s8(w), vreinterpretq_u8_s8(t)));   /* módulo 256 */
        mal = vorrq_u8(mal, veorq_u8(vreinterpretq_u8_s8(w2), vreinterpretq_u8_s8(vqaddq_s8(w, t))));
        w = w2;
        const uint8x16_t q = vsubq_u8(p, o2), a = vzip1q_u8(q, p), d = vzip2q_u8(q, p);
        f = vsubq_u8(vsubq_u8(f, vceqzq_u8(a)), vceqq_u8(a, o1[0]));
        f = vsubq_u8(vsubq_u8(f, vceqzq_u8(d)), vceqq_u8(d, o1[1]));
    }
    /* w = -128 no se da por bueno: su opuesta no cabe */
    if (vaddlvq_u8(peor) > 127u || vmaxvq_u8(mal) != 0) return false;
    c -= (size_t)nb * 64;
    for (int i = 0; i < 4 * nb; i++) vst1q_u8(c + 16 * i, sesgo);
    *fuera = vaddlvq_u8(f);
    *wnd = (uint32_t)(int32_t)vgetq_lane_s8(w, 0);
    return true;
}

/* El prefijo de un bloque: suma las celdas por parejas y las parejas por parejas, hace el prefijo de esas 16 sumas y
 * vuelve a las celdas restando las impares. */
static uint32_t kr8_tramo_neon(uint8_t *c, int np, int ls, uint32_t wnd, bool par_impar, uint16_t *cnt) {
    static const uint8_t pesos[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
    const uint8x16_t cero = vdupq_n_u8(0), sesgo = vdupq_n_u8(128);
    const int nb = 1 << (ls - 6);
    for (int px = 0; px < np; px++) {
        uint32_t k = 0;
        if (!par_impar && kr8_pixel_neon(c, nb, &wnd, &k)) {
            cnt[px] = (uint16_t)(cnt[px] + (1u << ls) - k);
            c += (size_t)nb * 64;
            continue;
        }
        for (int b = 0; b < nb; b++, c += 64) {
            int8x16x4_t v;
            for (int i = 0; i < 4; i++) v.val[i] = vreinterpretq_s8_u8(veorq_u8(vld1q_u8(c + 16 * i), sesgo));
            const uint8x16_t o = vreinterpretq_u8_s8(vorrq_s8(vorrq_s8(v.val[0], v.val[1]), vorrq_s8(v.val[2], v.val[3])));
            if (vmaxvq_u8(o) == 0) { k += (par_impar ? wnd & 1u : wnd != 0) ? 64 : 0; continue; }
            if (par_impar) {
                const uint8x16_t p = vld1q_u8(pesos), uno = vdupq_n_u8(1);
                uint8x16_t t[4];
                for (int i = 0; i < 4; i++) t[i] = vandq_u8(vtstq_u8(vreinterpretq_u8_s8(v.val[i]), uno), p);
                const uint8x16_t s = vpaddq_u8(vpaddq_u8(t[0], t[1]), vpaddq_u8(t[2], t[3]));
                const uint64_t m = kr_prefijo_xor(vgetq_lane_u64(vreinterpretq_u64_u8(vpaddq_u8(s, s)), 0)) ^ (0u - (uint64_t)(wnd & 1u));
                k += vaddv_u8(vcnt_u8(vcreate_u8(m)));
                wnd = (uint32_t)(m >> 63);
            } else {
                const uint8x16_t z01 = vqaddq_u8(vreinterpretq_u8_s8(vabsq_s8(v.val[0])), vreinterpretq_u8_s8(vabsq_s8(v.val[1])));
                const uint8x16_t z23 = vqaddq_u8(vreinterpretq_u8_s8(vabsq_s8(v.val[2])), vreinterpretq_u8_s8(vabsq_s8(v.val[3])));
                const uint32_t mod = vaddlvq_u8(vqaddq_u8(z01, z23)), obj = 0u - wnd;
                if (mod > 127u) wnd = kr8_lento(c, 64, wnd, false, &k);
                else {
                    uint8x16_t u[4], s1[2], o1[2];
                    for (int i = 0; i < 4; i++) u[i] = vreinterpretq_u8_s8(v.val[i]);
                    for (int i = 0; i < 2; i++) { s1[i] = vpaddq_u8(u[2 * i], u[2 * i + 1]); o1[i] = vuzp2q_u8(u[2 * i], u[2 * i + 1]); }
                    uint8x16_t p = vpaddq_u8(s1[0], s1[1]);
                    const uint8x16_t o2 = vuzp2q_u8(s1[0], s1[1]);
                    p = vaddq_u8(p, vextq_u8(cero, p, 15));
                    p = vaddq_u8(p, vextq_u8(cero, p, 14));
                    p = vaddq_u8(p, vextq_u8(cero, p, 12));
                    p = vaddq_u8(p, vextq_u8(cero, p, 8));
                    const uint8x16_t t = vdupq_n_u8((uint8_t)obj), q = vsubq_u8(p, o2);
                    const uint8x16_t a = vzip1q_u8(q, p), d = vzip2q_u8(q, p);     /* prefijo en las celdas impares */
                    uint8x16_t f = vaddq_u8(vceqq_u8(a, t), vceqq_u8(vsubq_u8(a, o1[0]), t));
                    f = vaddq_u8(f, vaddq_u8(vceqq_u8(d, t), vceqq_u8(vsubq_u8(d, o1[1]), t)));
                    k += 64u - (obj + mod > 2u * mod ? 0u : (uint32_t)vaddvq_u8(vsubq_u8(cero, f)));   /* -vueltas fuera de [-mod, mod]: ninguna */
                    wnd += (uint32_t)(int32_t)vgetq_lane_s8(vreinterpretq_s8_u8(p), 15);
                }
            }
            for (int i = 0; i < 4; i++) vst1q_u8(c + 16 * i, sesgo);
        }
        cnt[px] = (uint16_t)(cnt[px] + k);
    }
    return wnd;
}
static kr8_tramo_fn kr8_tramo_elegir(void) { return kr8_tramo_neon; }
#endif

/* ------------------------------------------------------------------------------------------- índices */

/* Las celdas (módulo masc + 1) de los dos lados de las parejas de b en las subfilas t, t + 1..., con todas activas y
 * dentro de la superficie. En x86 y con SVE, el núcleo de cortes, que deja solo las que no se anulan. Con NEON
 * separarlas cuesta más que sembrarlas (suman y restan en la misma celda): salen las KR_BLQ, y el compilador lo hace
 * vectorial. */
static inline void kr8_celdas(kr_cortes_fn cortes, const kr_bloque *restrict b, float t, float ws, uint32_t masc, uint8_t (*lut)[16],
                              kr_corte *restrict o) {
#if defined(__aarch64__)
    if (cortes == kr_cortes_neon) {
        for (int s = 0; s < KR_NSUB; s++) {
            const float ts = t + (float)s;
            uint32_t *restrict ia = o->a[s], *restrict ib = o->b[s];
            for (int i = 0; i < KR_BLQ; i++) {
                const float dt = ts - b->ta[i];
                ia[i] = (uint32_t)(int32_t)__builtin_fmaf(dt, b->da[i], b->xa[i]) & masc;
                ib[i] = (uint32_t)(int32_t)__builtin_fmaf(dt, b->db[i], b->xb[i]) & masc;
            }
            o->n[s] = KR_BLQ;
        }
        return;
    }
#endif
    cortes(b, t, ws, masc, true, true, lut, o);
}

/* ---------------------------------------------------------------------------------------- escritura */

/* Suma o resta 1 a una celda y anota en acc si se ha salido de [0, 255] (KR8_FUERA). En x86, con el acarreo de la propia
 * suma en memoria: mirarlo en el resultado cuesta el doble. */
#if defined(__x86_64__)
#define KR8_MAS(acc, celda) __asm__("addb $1,%1\n\tadcl $0,%0" : "+r"(acc), "+m"(celda) : : "cc")
#define KR8_MENOS(acc, celda) __asm__("subb $1,%1\n\tadcl $0,%0" : "+r"(acc), "+m"(celda) : : "cc")
#define KR8_FUERA(acc) ((acc) != 0)
#else
#define KR8_MAS(acc, celda) do { const uint32_t x_ = (celda) + 1u; (celda) = (uint8_t)x_; (acc) |= x_; } while (0)
#define KR8_MENOS(acc, celda) do { const uint32_t x_ = (celda) - 1u; (celda) = (uint8_t)x_; (acc) |= x_; } while (0)
#define KR8_FUERA(acc) ((acc) > 255u)
#endif

/* true si alguna celda no ha cabido. Lo contrario de sumar es restar (y el de a y b, b y a): así se deshace. */
static inline bool kr8_sumar(uint8_t *restrict c, const uint32_t *restrict ia, int n, bool resta) {
    uint32_t acc = 0;
    if (resta) for (int i = 0; i < n; i++) KR8_MENOS(acc, c[ia[i]]);
    else for (int i = 0; i < n; i++) KR8_MAS(acc, c[ia[i]]);
    return KR8_FUERA(acc);
}
static inline bool kr8_dos(uint8_t *restrict c, const uint32_t *restrict ia, const uint32_t *restrict ib, int n) {
    uint32_t acc = 0;
    for (int i = 0; i < n; i++) {
        KR8_MAS(acc, c[ia[i]]);
        KR8_MENOS(acc, c[ib[i]]);
    }
    return KR8_FUERA(acc);
}

/* Igual que kr8_dos, con el número de copias de la pareja. */
static inline bool kr8_dos_peso(uint8_t *restrict c, const uint32_t *restrict ia, const uint32_t *restrict ib, int n,
                                uint32_t peso) {
    uint32_t acc = 0;
    for (int i = 0; i < n; i++) {
        const uint32_t a = c[ia[i]] + peso;
        c[ia[i]] = (uint8_t)a;
        const uint32_t b = c[ib[i]] - peso;
        c[ib[i]] = (uint8_t)b;
        acc |= a | b;
    }
    return acc > 255u;
}

/* Los cortes de un bloque del borde: ni las vueltas de la izquierda (celda 0 tras acotar) ni el tope de la derecha (ws) van
 * a la rejilla, que se acumularían en una celda. */
static inline uint32_t kr8_borde(uint8_t *c, uint32_t masc, const uint32_t *ia, int n, uint32_t v, uint32_t ws, uint32_t *vueltas) {
    uint32_t acc = 0, izq = 0;
    for (int i = 0; i < n; i++) {
        if (ia[i] - 1u >= ws - 1u) { izq += ia[i] == 0; continue; }
        const uint32_t x = c[ia[i] & masc] + v;
        c[ia[i] & masc] = (uint8_t)x;
        acc |= x;
    }
    *vueltas += izq * v;
    return acc & ~255u;
}

/* -------------------------------------------------------------------------------------------- la fila */

/* Cortes de una tesela: celda << 3 | subfila << 1 | resta. */
typedef struct kr8_lista { uint32_t *v; int n, cap; } kr8_lista;

/* Lo de un hilo. */
typedef struct kr8_puesto {
    uint8_t *c[KR_NSUB];          /* el anillo, a 128 entre filas */
    int32_t anillo;
    int32_t *c32;                 /* una tesela, para cuando no bastan 8 bits */
    kr8_lista *lista;             /* una por tesela */
    int nl;
    kr_sitio *fila, *orden;       /* los bloques de la fila; los mismos, por el píxel en que empiezan */
    int *cuenta;                  /* cuántos empiezan en cada píxel; después, dónde va el siguiente */
    uint16_t *cnt;
    kr_corte *o;
    kr8_tramo_fn tramo;
    kr_cortes_fn cortes;
} kr8_puesto;

/* Reparte el puesto (mem, a cero) y devuelve lo que ocupa; con mem NULL, solo mide. Al acabar, kr8_cerrar. */
static size_t kr8_puesto_de(const kr_ctx *c, char *mem, kr8_puesto *p) {
    size_t u = 0;
    p->anillo = KR8_ANILLO;
    while (p->anillo > 2 * c->ws && p->anillo > 2 << (KR8_TESELA_LOG2 + c->ls)) p->anillo >>= 1;
    p->nl = (c->w + (1 << KR8_TESELA_LOG2) - 1) >> KR8_TESELA_LOG2;
#define KR8_TOMAR(dst, tipo, cuantos) do { \
        if (mem) (dst) = (tipo *)(void *)(mem + u); \
        u += (((size_t)(cuantos) * sizeof(tipo) + 63u) & ~(size_t)63u) + 64u; \
    } while (0)
    for (int s = 0; s < KR_NSUB; s++) {
        KR8_TOMAR(p->c[s], uint8_t, p->anillo);
        if (mem) memset(p->c[s], 128, (size_t)p->anillo);
    }
    KR8_TOMAR(p->c32, int32_t, (size_t)1 << (KR8_TESELA_LOG2 + c->ls));
    KR8_TOMAR(p->lista, kr8_lista, p->nl);
    KR8_TOMAR(p->fila, kr_sitio, c->nblq);
    KR8_TOMAR(p->orden, kr_sitio, c->nblq);
    KR8_TOMAR(p->cuenta, int, c->w + 1);
    KR8_TOMAR(p->cnt, uint16_t, c->w);
    KR8_TOMAR(p->o, kr_corte, 1);
#undef KR8_TOMAR
    p->tramo = c->ls >= 6 ? kr8_tramo_elegir() : kr8_tramo_esc;
    p->cortes = kr_cortes_elegir();
    return (u + 4095u) & ~(size_t)4095u;
}
static void kr8_cerrar(kr8_puesto *p) { for (int k = 0; k < p->nl; k++) free(p->lista[k].v); }

/* Los cortes ia a las listas de su tesela: la celda es base + (ia - base) mod (masc + 1). Con borde, las celdas vienen
 * acotadas: la 0 son vueltas a la izquierda. Las de la derecha (ws) no cuentan nunca. false: sin memoria. */
static bool kr8_apuntar(const kr_ctx *c, kr8_puesto *p, const uint32_t *ia, int n, int s, bool resta, uint32_t base, uint32_t masc,
                        bool borde, uint32_t *vueltas) {
    for (int i = 0; i < n; i++) {
        const uint32_t x = base + ((ia[i] - base) & masc);
        if (borde && x == 0) { *vueltas += resta ? ~0u : 1u; continue; }
        if (x >= (uint32_t)c->ws) continue;
        kr8_lista *l = &p->lista[x >> (c->ls + KR8_TESELA_LOG2)];
        if (l->n == l->cap) {
            const int cap = l->cap ? 2 * l->cap : 4096;
            uint32_t *v = (uint32_t *)realloc(l->v, (size_t)cap * sizeof(uint32_t));
            if (!v) return false;
            l->v = v;
            l->cap = cap;
        }
        l->v[l->n++] = x << 3 | (uint32_t)s << 1 | (uint32_t)resta;
    }
    return true;
}

/* La lista l al anillo; v = 1 la pone, -1 la quita. */
static uint32_t kr8_poner(const kr8_puesto *p, const kr8_lista *l, uint32_t v) {
    uint32_t acc = 0;
    for (int i = 0; i < l->n; i++) {
        const uint32_t e = l->v[i];
        uint8_t *d = &p->c[e >> 1 & (KR_NSUB - 1)][e >> 3 & ((uint32_t)p->anillo - 1u)];
        const uint32_t x = *d + (e & 1u ? 0u - v : v);
        *d = (uint8_t)x;
        acc |= x;
    }
    return acc & ~255u;
}

/* np píxeles con las celdas de 32 bits de p->c32. */
static uint32_t kr8_resolver32(const kr8_puesto *p, int np, int ls, uint32_t wnd, bool par_impar, uint16_t *cnt) {
    const int32_t *d = p->c32;
    for (int px = 0; px < np; px++) {
        uint32_t k = 0;
        for (int q = 0; q < 1 << ls; q++) {
            wnd += (uint32_t)*d++;
            k += par_impar ? wnd & 1u : (uint32_t)(wnd != 0);
        }
        cnt[px] = (uint16_t)(cnt[px] + k);
    }
    return wnd;
}

/* Los bloques que tocan la fila de t0, con el píxel en que empiezan y la última celda que tocan. */
static int kr8_bloques(const kr_ctx *c, kr8_puesto *p, int t0) {
    const double ws = (double)c->ws;
    int n = 0;
    for (int j = 0; j < c->nblq; j++) {
        const kr_tramo *m = &c->tm[j];
        if (t0 + KR_NSUB <= m->lo || t0 >= m->hi) continue;
        const int ta = t0 > m->lo ? t0 : m->lo, tb = t0 + KR_NSUB < m->hi ? t0 + KR_NSUB - 1 : m->hi - 1;
        const double a0 = m->x0 + m->m0 * (double)(ta - m->lo), a1 = m->x0 + m->m0 * (double)(tb - m->lo);
        const double b0 = m->x1 + m->m1 * (double)(ta - m->lo), b1 = m->x1 + m->m1 * (double)(tb - m->lo);
        const double a = a0 < a1 ? a0 : a1, b = b0 > b1 ? b0 : b1;
        if (a >= ws) continue;                        /* todo cae a la derecha */
        /* a >= 1: en la celda 0 caen también las acotadas por la izquierda */
        p->fila[n++] = (kr_sitio){j, a > 0.0 ? (int)a >> c->ls : 0, b < ws ? (int)b : c->ws, a >= 1.0 && b < ws};
    }
    return n;
}

/* La fila sin listas ni anillo, tesela a tesela y subfila a subfila (sin memoria: no debería pasar). */
static void kr8_fila_lenta(const kr_ctx *c, kr8_puesto *p, int y) {
    const int t0 = y * KR_NSUB, ls = c->ls, n = kr8_bloques(c, p, t0);
    memset(p->cnt, 0, (size_t)c->w * sizeof(uint16_t));
    for (int s = 0; s < KR_NSUB; s++) {
        uint32_t vueltas = (uint32_t)c->izq[t0 + s];
        for (int k = 0; k < p->nl; k++) {
            const int a = k << KR8_TESELA_LOG2, np = c->w - a < 1 << KR8_TESELA_LOG2 ? c->w - a : 1 << KR8_TESELA_LOG2;
            const uint32_t ini = (uint32_t)a << ls, cel = (uint32_t)np << ls;
            memset(p->c32, 0, (size_t)cel * sizeof(int32_t));
            for (int i = 0; i < n; i++) {
                const kr_sitio *v = &p->fila[i];
                const kr_tramo *m = &c->tm[v->j];
                if (v->px >= a + np || v->fin < (int)ini) continue;
                p->cortes(&c->blq[v->j], (float)t0, (float)c->ws, ~0u, false, false, c->lut, p->o);
                for (int q = 0; q < p->o->n[s]; q++) {
                    const uint32_t ia = p->o->a[s][q] - ini, ib = p->o->b[s][q] - ini;
                    if (ia < cel) p->c32[ia] += m->tipo == KR_RESTA ? -1 : m->peso;
                    if (m->tipo == KR_DOS && ib < cel) p->c32[ib] -= m->peso;
                }
            }
            vueltas = kr8_resolver32(p, np, ls, vueltas, c->par_impar, p->cnt + a);
        }
    }
}

/* Un bloque a sus celdas del anillo; ini: primera celda de la tesela en curso. false: sin memoria. */
static bool kr8_sembrar(const kr_ctx *c, kr8_puesto *p, const kr_sitio *v, int t0, uint32_t ini, uint32_t *vueltas) {
    const kr_tramo *m = &c->tm[v->j];
    const bool todas = t0 >= m->lo2 && t0 + KR_NSUB <= m->hi2, dos = m->tipo == KR_DOS;
    const uint32_t masc = (uint32_t)p->anillo - 1u, ws = (uint32_t)c->ws, va = m->tipo == KR_RESTA ? ~0u : 1u;
    kr_corte *o = p->o;
    if (dos && todas && v->dentro) kr8_celdas(p->cortes, &c->blq[v->j], (float)t0, (float)c->ws, masc, c->lut, o);
    else p->cortes(&c->blq[v->j], (float)t0, (float)c->ws, v->dentro ? masc : ~0u, todas, v->dentro, c->lut, o);
    for (int s = 0; s < KR_NSUB; s++) {
        uint8_t *d = p->c[s];
        const uint32_t *ia = o->a[s], *ib = o->b[s];
        const int n = o->n[s];
        if (m->peso > 1) {
            if (v->dentro) {
                if (!kr8_dos_peso(d, ia, ib, n, (uint32_t)m->peso)) continue;
                kr8_dos_peso(d, ib, ia, n, (uint32_t)m->peso);
            }
            else {
                const uint32_t antes = vueltas[s];
                const uint32_t peso = (uint32_t)m->peso;
                const uint32_t fa = kr8_borde(d, masc, ia, n, peso, ws, &vueltas[s]);
                const uint32_t fb = kr8_borde(d, masc, ib, n, 0u - peso, ws, &vueltas[s]);
                if (!(fa | fb)) continue;
                kr8_borde(d, masc, ib, n, peso, ws, &vueltas[s]);
                kr8_borde(d, masc, ia, n, 0u - peso, ws, &vueltas[s]);
                vueltas[s] = antes;
            }
            const uint32_t base = v->dentro ? ini : 0, mask = v->dentro ? masc : ~0u;
            for (int i = 0; i < m->peso; i++) {
                if (!kr8_apuntar(c, p, ia, n, s, false, base, mask, !v->dentro, &vueltas[s]) ||
                    !kr8_apuntar(c, p, ib, n, s, true, base, mask, !v->dentro, &vueltas[s])) return false;
            }
        } else if (!v->dentro) {
            for (int lado = 0; lado < (dos ? 2 : 1); lado++) {
                const uint32_t *x = lado ? ib : ia, q = lado ? ~0u : va, antes = vueltas[s];
                if (kr8_borde(d, masc, x, n, q, ws, &vueltas[s]) == 0) continue;
                kr8_borde(d, masc, x, n, 0u - q, ws, &vueltas[s]);
                vueltas[s] = antes;
                if (!kr8_apuntar(c, p, x, n, s, q != 1u, 0, ~0u, true, &vueltas[s])) return false;
            }
        } else if (dos) {
            if (!kr8_dos(d, ia, ib, n)) continue;
            kr8_dos(d, ib, ia, n);
            if (!kr8_apuntar(c, p, ia, n, s, false, ini, masc, false, NULL) || !kr8_apuntar(c, p, ib, n, s, true, ini, masc, false, NULL))
                return false;
        } else {
            if (!kr8_sumar(d, ia, n, va != 1u)) continue;
            kr8_sumar(d, ia, n, va == 1u);
            if (!kr8_apuntar(c, p, ia, n, s, va != 1u, ini, masc, false, NULL)) return false;
        }
    }
    return true;
}

/* cnt[px] de la fila y: subcolumnas de dentro, sumadas las KR_NSUB subfilas. */
static void kr8_fila(const kr_ctx *c, kr8_puesto *p, int y) {
    const int t0 = y * KR_NSUB, w = c->w, ls = c->ls, tes = KR8_TESELA_LOG2 + ls;
    const uint32_t masc = (uint32_t)p->anillo - 1u;
    uint32_t vueltas[KR_NSUB];
    for (int s = 0; s < KR_NSUB; s++) vueltas[s] = (uint32_t)c->izq[t0 + s];
    memset(p->cnt, 0, (size_t)w * sizeof(uint16_t));
    memset(p->cuenta, 0, (size_t)(w + 1) * sizeof(int));
    const int nb = kr8_bloques(c, p, t0);
    int n = 0;
    bool ok = true;
    for (int i = 0; i < nb && ok; i++) {
        const kr_sitio v = p->fila[i];
        if (v.fin - (v.px >> KR8_TESELA_LOG2 << tes) < p->anillo) {
            p->fila[n++] = v;
            p->cuenta[v.px + 1]++;
            continue;
        }
        const kr_tramo *m = &c->tm[v.j];
        kr_corte *o = p->o;
        p->cortes(&c->blq[v.j], (float)t0, (float)c->ws, ~0u, t0 >= m->lo2 && t0 + KR_NSUB <= m->hi2, false, c->lut, o);
        for (int s = 0; s < KR_NSUB && ok; s++)
            for (int r = 0; r < m->peso && ok; r++)
                ok = kr8_apuntar(c, p, o->a[s], o->n[s], s, m->tipo == KR_RESTA, 0, ~0u, true, &vueltas[s]) &&
                     (m->tipo != KR_DOS || kr8_apuntar(c, p, o->b[s], o->n[s], s, true, 0, ~0u, true, &vueltas[s]));
    }
    for (int px = 0; px < w; px++) p->cuenta[px + 1] += p->cuenta[px];
    for (int i = 0; i < n; i++) p->orden[p->cuenta[p->fila[i].px]++] = p->fila[i];
    for (int k = 0, i = 0; k < p->nl && ok; k++) {
        const uint32_t ini = (uint32_t)k << tes, base = ini & masc;
        for (; i < n && p->orden[i].px >> KR8_TESELA_LOG2 == k && ok; i++) ok = kr8_sembrar(c, p, &p->orden[i], t0, ini, vueltas);
        if (!ok) break;
        kr8_lista *l = &p->lista[k];
        const bool ancha = l->n > 0 && kr8_poner(p, l, 1u) != 0;      /* ni así caben: la tesela, con 32 bits */
        if (ancha) kr8_poner(p, l, ~0u);
        const int a = k << KR8_TESELA_LOG2, np = w - a < 1 << KR8_TESELA_LOG2 ? w - a : 1 << KR8_TESELA_LOG2;
        for (int s = 0; s < KR_NSUB; s++) {
            uint8_t *d = p->c[s] + base;
            if (!ancha) {
                vueltas[s] = p->tramo(d, np, ls, vueltas[s], c->par_impar, p->cnt + a);
                continue;
            }
            for (int q = 0; q < np << ls; q++) p->c32[q] = d[q] - 128;
            memset(d, 128, (size_t)np << ls);
            for (int q = 0; q < l->n; q++)
                if ((l->v[q] >> 1 & (KR_NSUB - 1)) == (uint32_t)s) p->c32[(l->v[q] >> 3) - ini] += l->v[q] & 1u ? -1 : 1;
            vueltas[s] = kr8_resolver32(p, np, ls, vueltas[s], c->par_impar, p->cnt + a);
        }
        l->n = 0;
    }
    if (ok) return;
    for (int s = 0; s < KR_NSUB; s++) memset(p->c[s], 128, (size_t)p->anillo);
    for (int k = 0; k < p->nl; k++) p->lista[k].n = 0;
    kr8_fila_lenta(c, p, y);
}
