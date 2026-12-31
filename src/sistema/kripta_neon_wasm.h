/* SPDX-License-Identifier: AGPL-3.0-only */
/* arm_neon.h, y en WebAssembly con las operaciones que el de Emscripten hace elemento a elemento, escritas con las
 * suyas de 128 bits. Dan los mismos bits; vfmaq_f32, los de arm64, porque el de Emscripten no funde. */
#pragma once
#include <arm_neon.h>
#if defined(__wasm_simd128__) && !defined(__aarch64__)
#include <wasm_simd128.h>
#define NW static inline __attribute__((always_inline, unused))
#define NW_V(x) ((v128_t)(x))

NW float32x4x4_t nw_vld4q_f32(const float *p) {
    const v128_t a = wasm_v128_load(p), b = wasm_v128_load(p + 4), c = wasm_v128_load(p + 8), d = wasm_v128_load(p + 12);
    const v128_t ab0 = wasm_i32x4_shuffle(a, b, 0, 4, 1, 5), ab1 = wasm_i32x4_shuffle(a, b, 2, 6, 3, 7);
    const v128_t cd0 = wasm_i32x4_shuffle(c, d, 0, 4, 1, 5), cd1 = wasm_i32x4_shuffle(c, d, 2, 6, 3, 7);
    float32x4x4_t r;
    r.val[0] = (float32x4_t)wasm_i64x2_shuffle(ab0, cd0, 0, 2);
    r.val[1] = (float32x4_t)wasm_i64x2_shuffle(ab0, cd0, 1, 3);
    r.val[2] = (float32x4_t)wasm_i64x2_shuffle(ab1, cd1, 0, 2);
    r.val[3] = (float32x4_t)wasm_i64x2_shuffle(ab1, cd1, 1, 3);
    return r;
}
NW void nw_vst4q_f32(float *p, float32x4x4_t v) {
    const v128_t r = NW_V(v.val[0]), g = NW_V(v.val[1]), b = NW_V(v.val[2]), a = NW_V(v.val[3]);
    const v128_t rg0 = wasm_i32x4_shuffle(r, g, 0, 4, 1, 5), rg1 = wasm_i32x4_shuffle(r, g, 2, 6, 3, 7);
    const v128_t ba0 = wasm_i32x4_shuffle(b, a, 0, 4, 1, 5), ba1 = wasm_i32x4_shuffle(b, a, 2, 6, 3, 7);
    wasm_v128_store(p, wasm_i64x2_shuffle(rg0, ba0, 0, 2));
    wasm_v128_store(p + 4, wasm_i64x2_shuffle(rg0, ba0, 1, 3));
    wasm_v128_store(p + 8, wasm_i64x2_shuffle(rg1, ba1, 0, 2));
    wasm_v128_store(p + 12, wasm_i64x2_shuffle(rg1, ba1, 1, 3));
}
NW uint8x16x3_t nw_vld3q_u8(const uint8_t *p) {
    const v128_t a = wasm_v128_load(p), b = wasm_v128_load(p + 16), c = wasm_v128_load(p + 32);
    uint8x16x3_t r;
    r.val[0] = (uint8x16_t)wasm_i8x16_shuffle(wasm_i8x16_shuffle(a, b, 0, 3, 6, 9, 12, 15, 18, 21, 24, 27, 30, 0, 0, 0, 0, 0), c,
                                              0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 17, 20, 23, 26, 29);
    r.val[1] = (uint8x16_t)wasm_i8x16_shuffle(wasm_i8x16_shuffle(a, b, 1, 4, 7, 10, 13, 16, 19, 22, 25, 28, 31, 0, 0, 0, 0, 0), c,
                                              0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 18, 21, 24, 27, 30);
    r.val[2] = (uint8x16_t)wasm_i8x16_shuffle(wasm_i8x16_shuffle(a, b, 2, 5, 8, 11, 14, 17, 20, 23, 26, 29, 0, 0, 0, 0, 0, 0), c,
                                              0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 16, 19, 22, 25, 28, 31);
    return r;
}
NW uint32x4x2_t nw_vtrnq_u32(uint32x4_t a, uint32x4_t b) {
    uint32x4x2_t r;
    r.val[0] = (uint32x4_t)wasm_i32x4_shuffle(NW_V(a), NW_V(b), 0, 4, 2, 6);
    r.val[1] = (uint32x4_t)wasm_i32x4_shuffle(NW_V(a), NW_V(b), 1, 5, 3, 7);
    return r;
}
NW uint32_t nw_vmaxvq_u32(uint32x4_t v) {
    const v128_t m = wasm_u32x4_max(NW_V(v), wasm_i32x4_shuffle(NW_V(v), NW_V(v), 2, 3, 0, 1));
    return (uint32_t)wasm_i32x4_extract_lane(wasm_u32x4_max(m, wasm_i32x4_shuffle(m, m, 1, 0, 3, 2)), 0);
}
NW uint32_t nw_vminvq_u32(uint32x4_t v) {
    const v128_t m = wasm_u32x4_min(NW_V(v), wasm_i32x4_shuffle(NW_V(v), NW_V(v), 2, 3, 0, 1));
    return (uint32_t)wasm_i32x4_extract_lane(wasm_u32x4_min(m, wasm_i32x4_shuffle(m, m, 1, 0, 3, 2)), 0);
}
NW uint16_t nw_vmaxvq_u16(uint16x8_t v) {
    v128_t m = wasm_u16x8_max(NW_V(v), wasm_i64x2_shuffle(NW_V(v), NW_V(v), 1, 0));
    m = wasm_u16x8_max(m, wasm_i32x4_shuffle(m, m, 1, 0, 3, 2));
    return (uint16_t)wasm_u16x8_extract_lane(wasm_u16x8_max(m, wasm_u32x4_shr(m, 16)), 0);
}
NW uint32_t nw_vaddvq_u32(uint32x4_t v) {
    const v128_t m = wasm_i32x4_add(NW_V(v), wasm_i32x4_shuffle(NW_V(v), NW_V(v), 2, 3, 0, 1));
    return (uint32_t)wasm_i32x4_extract_lane(wasm_i32x4_add(m, wasm_i32x4_shuffle(m, m, 1, 0, 3, 2)), 0);
}
NW uint32_t nw_vaddlvq_u16(uint16x8_t v) {
    return nw_vaddvq_u32((uint32x4_t)wasm_u32x4_extadd_pairwise_u16x8(NW_V(v)));
}
NW uint16_t nw_vaddlvq_u8(uint8x16_t v) {
    return (uint16_t)nw_vaddlvq_u16((uint16x8_t)wasm_u16x8_extadd_pairwise_u8x16(NW_V(v)));
}
NW uint16x8_t nw_vpaddlq_u8(uint8x16_t v) { return (uint16x8_t)wasm_u16x8_extadd_pairwise_u8x16(NW_V(v)); }
NW uint32x4_t nw_vpaddlq_u16(uint16x8_t v) { return (uint32x4_t)wasm_u32x4_extadd_pairwise_u16x8(NW_V(v)); }
NW uint16x8_t nw_vpadalq_u8(uint16x8_t a, uint8x16_t v) { return a + nw_vpaddlq_u8(v); }
NW uint32x4_t nw_vpadalq_u16(uint32x4_t a, uint16x8_t v) { return a + nw_vpaddlq_u16(v); }
NW uint8x16_t nw_vpaddq_u8(uint8x16_t a, uint8x16_t b) {
    return (uint8x16_t)wasm_i8x16_shuffle(NW_V(a), NW_V(b), 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30) +
           (uint8x16_t)wasm_i8x16_shuffle(NW_V(a), NW_V(b), 1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31);
}
NW float32x4_t nw_vpaddq_f32(float32x4_t a, float32x4_t b) {
    return (float32x4_t)wasm_i32x4_shuffle(NW_V(a), NW_V(b), 0, 2, 4, 6) +
           (float32x4_t)wasm_i32x4_shuffle(NW_V(a), NW_V(b), 1, 3, 5, 7);
}
NW float32x4_t nw_vrndmq_f32(float32x4_t v) { return (float32x4_t)wasm_f32x4_floor(NW_V(v)); }
NW float64x2_t nw_vsqrtq_f64(float64x2_t v) { return (float64x2_t)wasm_f64x2_sqrt(NW_V(v)); }
NW int16x8_t nw_vqrdmulhq_s16(int16x8_t a, int16x8_t b) { return (int16x8_t)wasm_i16x8_q15mulr_sat(NW_V(a), NW_V(b)); }
NW float64x2_t nw_vmaxnmq_f64(float64x2_t a, float64x2_t b) { return (float64x2_t)wasm_f64x2_pmax(NW_V(a), NW_V(b)); }
/* a + b * c fundidos: en double el producto es exacto */
NW float32x4_t nw_vfmaq_f32(float32x4_t a, float32x4_t b, float32x4_t c) {
#define NW_ALTO(x) wasm_i64x2_shuffle(NW_V(x), NW_V(x), 1, 1)
    const v128_t bajo = wasm_f64x2_add(wasm_f64x2_mul(wasm_f64x2_promote_low_f32x4(NW_V(b)), wasm_f64x2_promote_low_f32x4(NW_V(c))),
                                       wasm_f64x2_promote_low_f32x4(NW_V(a)));
    const v128_t alto = wasm_f64x2_add(wasm_f64x2_mul(wasm_f64x2_promote_low_f32x4(NW_ALTO(b)), wasm_f64x2_promote_low_f32x4(NW_ALTO(c))),
                                       wasm_f64x2_promote_low_f32x4(NW_ALTO(a)));
    v128_t r = wasm_i64x2_shuffle(wasm_f32x4_demote_f64x2_zero(bajo), wasm_f32x4_demote_f64x2_zero(alto), 0, 2);
#undef NW_ALTO
    __asm__("" : "+r"(r));
    return (float32x4_t)r;
}
/* n, constante */
#define nw_vextq_u8(a, b, n) \
    ((uint8x16_t)wasm_i8x16_shuffle(NW_V(a), NW_V(b), (n), (n) + 1, (n) + 2, (n) + 3, (n) + 4, (n) + 5, (n) + 6, (n) + 7, \
                                    (n) + 8, (n) + 9, (n) + 10, (n) + 11, (n) + 12, (n) + 13, (n) + 14, (n) + 15))

#undef vld4q_f32
#undef vst4q_f32
#undef vld3q_u8
#undef vtrnq_u32
#undef vmaxvq_u32
#undef vminvq_u32
#undef vmaxvq_u16
#undef vaddvq_u32
#undef vaddlvq_u16
#undef vaddlvq_u8
#undef vpaddlq_u8
#undef vpaddlq_u16
#undef vpadalq_u8
#undef vpadalq_u16
#undef vpaddq_u8
#undef vpaddq_f32
#undef vrndmq_f32
#undef vsqrtq_f64
#undef vqrdmulhq_s16
#undef vextq_u8
#undef vfmaq_f32
#define vld4q_f32 nw_vld4q_f32
#define vst4q_f32 nw_vst4q_f32
#define vld3q_u8 nw_vld3q_u8
#define vtrnq_u32 nw_vtrnq_u32
#define vmaxvq_u32 nw_vmaxvq_u32
#define vminvq_u32 nw_vminvq_u32
#define vmaxvq_u16 nw_vmaxvq_u16
#define vaddvq_u32 nw_vaddvq_u32
#define vaddlvq_u16 nw_vaddlvq_u16
#define vaddlvq_u8 nw_vaddlvq_u8
#define vpaddlq_u8 nw_vpaddlq_u8
#define vpaddlq_u16 nw_vpaddlq_u16
#define vpadalq_u8 nw_vpadalq_u8
#define vpadalq_u16 nw_vpadalq_u16
#define vpaddq_u8 nw_vpaddq_u8
#define vpaddq_f32 nw_vpaddq_f32
#define vrndmq_f32 nw_vrndmq_f32
#define vsqrtq_f64 nw_vsqrtq_f64
#define vqrdmulhq_s16 nw_vqrdmulhq_s16
#define vextq_u8 nw_vextq_u8
#define vfmaq_f32 nw_vfmaq_f32
#undef vmaxnmq_f64
#define vmaxnmq_f64 nw_vmaxnmq_f64
#undef NW
#endif
