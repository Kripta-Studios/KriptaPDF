/* SPDX-License-Identifier: AGPL-3.0-only */
/* Primitivas del manejador de seguridad estándar del PDF (Kripta Studios, 2026): MD5 (RFC 1321), SHA-256, SHA-384 y
 * SHA-512 (FIPS 180-4), RC4 y AES-128/256 (FIPS 197) con encadenamiento CBC. Escritas a partir de esas normas, con sus
 * constantes; la caja S de AES se calcula (inverso en GF(2^8) y transformación afín) en vez de copiarse. Sin estado
 * global: se pueden usar desde varios hilos. Declaraciones en bp_internal.h. */
#include "bp_internal.h"

/* ==================== MD5 ==================== */

static const uint32_t md5_k[64] = {
    0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u,
    0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu, 0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u,
    0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
    0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au,
    0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u,
    0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
    0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
    0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u,
};
static const uint8_t md5_r[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};

static inline uint32_t rotl32(uint32_t x, unsigned n) { return (x << n) | (x >> (32u - n)); }
static inline uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }
static inline uint64_t rotr64(uint64_t x, unsigned n) { return (x >> n) | (x << (64u - n)); }

static void md5_bloque(uint32_t h[4], const uint8_t *p) {
    uint32_t m[16];
    for (int i = 0; i < 16; i++)
        m[i] = (uint32_t)p[4 * i] | ((uint32_t)p[4 * i + 1] << 8) | ((uint32_t)p[4 * i + 2] << 16) |
               ((uint32_t)p[4 * i + 3] << 24);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f;
        int g;
        if (i < 16) { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (b & d) | (c & ~d); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) & 15; }
        else { f = c ^ (b | ~d); g = (7 * i) & 15; }
        uint32_t t = d;
        d = c;
        c = b;
        b = b + rotl32(a + f + md5_k[i] + m[g], md5_r[(i >> 4) * 4 + (i & 3)]);
        a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
}

void bp_cf_md5_ini(bp_cf_md5_ctx *c) {
    c->h[0] = 0x67452301u; c->h[1] = 0xefcdab89u; c->h[2] = 0x98badcfeu; c->h[3] = 0x10325476u;
    c->n = 0;
}

void bp_cf_md5_mas(bp_cf_md5_ctx *c, const void *datos, size_t n) {
    const uint8_t *p = (const uint8_t *)datos;
    size_t usado = (size_t)(c->n & 63u);
    c->n += n;
    if (usado) {
        size_t k = 64 - usado < n ? 64 - usado : n;
        memcpy(c->b + usado, p, k);
        p += k; n -= k; usado += k;
        if (usado < 64) return;
        md5_bloque(c->h, c->b);
    }
    for (; n >= 64; p += 64, n -= 64) md5_bloque(c->h, p);
    memcpy(c->b, p, n);
}

void bp_cf_md5_fin(bp_cf_md5_ctx *c, uint8_t out[16]) {
    uint64_t bits = c->n * 8u;
    uint8_t relleno[72] = {0x80};
    size_t usado = (size_t)(c->n & 63u), k = (usado < 56 ? 56 : 120) - usado;
    for (int i = 0; i < 8; i++) relleno[k + (size_t)i] = (uint8_t)(bits >> (8 * i));
    bp_cf_md5_mas(c, relleno, k + 8);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) out[4 * i + j] = (uint8_t)(c->h[i] >> (8 * j));
}

void bp_cf_md5(const void *datos, size_t n, uint8_t out[16]) {
    bp_cf_md5_ctx c;
    bp_cf_md5_ini(&c);
    bp_cf_md5_mas(&c, datos, n);
    bp_cf_md5_fin(&c, out);
}

/* ==================== SHA-2 ==================== */

static const uint32_t sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static void sha256_bloque(uint32_t h[8], const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) | ((uint32_t)p[4 * i + 2] << 8) |
               (uint32_t)p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = hh + (rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25)) + ((e & f) ^ (~e & g)) + sha256_k[i] + w[i];
        uint32_t t2 = (rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void bp_cf_sha256(const void *datos, size_t n, uint8_t out[32]) {
    uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                     0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    const uint8_t *p = (const uint8_t *)datos;
    size_t resto = n;
    for (; resto >= 64; p += 64, resto -= 64) sha256_bloque(h, p);
    uint8_t ult[128] = {0};
    memcpy(ult, p, resto);
    ult[resto] = 0x80;
    size_t tot = resto < 56 ? 64 : 128;
    uint64_t bits = (uint64_t)n * 8u;
    for (int i = 0; i < 8; i++) ult[tot - 1 - (size_t)i] = (uint8_t)(bits >> (8 * i));
    for (size_t k = 0; k < tot; k += 64) sha256_bloque(h, ult + k);
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 4; j++) out[4 * i + j] = (uint8_t)(h[i] >> (24 - 8 * j));
}

static const uint64_t sha512_k[80] = {
    0x428a2f98d728ae22u, 0x7137449123ef65cdu, 0xb5c0fbcfec4d3b2fu, 0xe9b5dba58189dbbcu, 0x3956c25bf348b538u,
    0x59f111f1b605d019u, 0x923f82a4af194f9bu, 0xab1c5ed5da6d8118u, 0xd807aa98a3030242u, 0x12835b0145706fbeu,
    0x243185be4ee4b28cu, 0x550c7dc3d5ffb4e2u, 0x72be5d74f27b896fu, 0x80deb1fe3b1696b1u, 0x9bdc06a725c71235u,
    0xc19bf174cf692694u, 0xe49b69c19ef14ad2u, 0xefbe4786384f25e3u, 0x0fc19dc68b8cd5b5u, 0x240ca1cc77ac9c65u,
    0x2de92c6f592b0275u, 0x4a7484aa6ea6e483u, 0x5cb0a9dcbd41fbd4u, 0x76f988da831153b5u, 0x983e5152ee66dfabu,
    0xa831c66d2db43210u, 0xb00327c898fb213fu, 0xbf597fc7beef0ee4u, 0xc6e00bf33da88fc2u, 0xd5a79147930aa725u,
    0x06ca6351e003826fu, 0x142929670a0e6e70u, 0x27b70a8546d22ffcu, 0x2e1b21385c26c926u, 0x4d2c6dfc5ac42aedu,
    0x53380d139d95b3dfu, 0x650a73548baf63deu, 0x766a0abb3c77b2a8u, 0x81c2c92e47edaee6u, 0x92722c851482353bu,
    0xa2bfe8a14cf10364u, 0xa81a664bbc423001u, 0xc24b8b70d0f89791u, 0xc76c51a30654be30u, 0xd192e819d6ef5218u,
    0xd69906245565a910u, 0xf40e35855771202au, 0x106aa07032bbd1b8u, 0x19a4c116b8d2d0c8u, 0x1e376c085141ab53u,
    0x2748774cdf8eeb99u, 0x34b0bcb5e19b48a8u, 0x391c0cb3c5c95a63u, 0x4ed8aa4ae3418acbu, 0x5b9cca4f7763e373u,
    0x682e6ff3d6b2b8a3u, 0x748f82ee5defb2fcu, 0x78a5636f43172f60u, 0x84c87814a1f0ab72u, 0x8cc702081a6439ecu,
    0x90befffa23631e28u, 0xa4506cebde82bde9u, 0xbef9a3f7b2c67915u, 0xc67178f2e372532bu, 0xca273eceea26619cu,
    0xd186b8c721c0c207u, 0xeada7dd6cde0eb1eu, 0xf57d4f7fee6ed178u, 0x06f067aa72176fbau, 0x0a637dc5a2c898a6u,
    0x113f9804bef90daeu, 0x1b710b35131c471bu, 0x28db77f523047d84u, 0x32caab7b40c72493u, 0x3c9ebe0a15c9bebcu,
    0x431d67c49c100d4cu, 0x4cc5d4becb3e42b6u, 0x597f299cfc657e2au, 0x5fcb6fab3ad6faecu, 0x6c44198c4a475817u,
};

static void sha512_bloque(uint64_t h[8], const uint8_t *p) {
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
        uint64_t v = 0;
        for (int j = 0; j < 8; j++) v = (v << 8) | p[8 * i + j];
        w[i] = v;
    }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 80; i++) {
        uint64_t t1 = hh + (rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41)) + ((e & f) ^ (~e & g)) + sha512_k[i] + w[i];
        uint64_t t2 = (rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

/* SHA-512 con el valor inicial h, y los primeros n_out bytes del resumen (64 en SHA-512, 48 en SHA-384) */
static void sha512_con(uint64_t h[8], const void *datos, size_t n, uint8_t *out, int n_out) {
    const uint8_t *p = (const uint8_t *)datos;
    size_t resto = n;
    for (; resto >= 128; p += 128, resto -= 128) sha512_bloque(h, p);
    uint8_t ult[256] = {0};
    memcpy(ult, p, resto);
    ult[resto] = 0x80;
    size_t tot = resto < 112 ? 128 : 256;
    uint64_t bits = (uint64_t)n * 8u; /* la mitad alta de la longitud de 128 bits es 0 para n < 2^61 */
    for (int i = 0; i < 8; i++) ult[tot - 1 - (size_t)i] = (uint8_t)(bits >> (8 * i));
    for (size_t k = 0; k < tot; k += 128) sha512_bloque(h, ult + k);
    for (int i = 0; i < n_out; i++) out[i] = (uint8_t)(h[i >> 3] >> (56 - 8 * (i & 7)));
}

void bp_cf_sha512(const void *datos, size_t n, uint8_t out[64]) {
    uint64_t h[8] = {0x6a09e667f3bcc908u, 0xbb67ae8584caa73bu, 0x3c6ef372fe94f82bu, 0xa54ff53a5f1d36f1u,
                     0x510e527fade682d1u, 0x9b05688c2b3e6c1fu, 0x1f83d9abfb41bd6bu, 0x5be0cd19137e2179u};
    sha512_con(h, datos, n, out, 64);
}

void bp_cf_sha384(const void *datos, size_t n, uint8_t out[48]) {
    uint64_t h[8] = {0xcbbb9d5dc1059ed8u, 0x629a292a367cd507u, 0x9159015a3070dd17u, 0x152fecd8f70e5939u,
                     0x67332667ffc00b31u, 0x8eb44a8768581511u, 0xdb0c2e0d64f98fa7u, 0x47b5481dbefa4fa4u};
    sha512_con(h, datos, n, out, 48);
}

/* ==================== RC4 ==================== */

void bp_cf_rc4(const uint8_t *clave, size_t n_clave, uint8_t *datos, size_t n) {
    if (n_clave == 0) return;
    uint8_t s[256];
    for (int i = 0; i < 256; i++) s[i] = (uint8_t)i;
    for (unsigned i = 0, j = 0; i < 256; i++) {
        j = (j + s[i] + clave[i % n_clave]) & 255u;
        uint8_t t = s[i]; s[i] = s[j]; s[j] = t;
    }
    for (size_t k = 0, i = 0, j = 0; k < n; k++) {
        i = (i + 1) & 255u;
        j = (j + s[i]) & 255u;
        uint8_t t = s[i]; s[i] = s[j]; s[j] = t;
        datos[k] ^= s[(s[i] + s[j]) & 255u];
    }
}

/* ==================== AES ==================== */

static inline uint8_t xtime(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80u) ? 0x1bu : 0u)); }

static uint8_t gmul(uint8_t a, uint8_t b) {
    uint8_t p = 0;
    for (; b; b >>= 1, a = xtime(a))
        if (b & 1u) p ^= a;
    return p;
}

/* Caja S y su inversa (FIPS 197, 5.1.1): inverso multiplicativo en GF(2^8) con las tablas de potencias de 3, y
 * transformación afín b ^ rotl(b,1) ^ rotl(b,2) ^ rotl(b,3) ^ rotl(b,4) ^ 0x63. */
static void aes_cajas(uint8_t sb[256], uint8_t isb[256]) {
    uint8_t pot[255], lg[256] = {0};
    uint8_t x = 1;
    for (int i = 0; i < 255; i++) {
        pot[i] = x;
        lg[x] = (uint8_t)i;
        x ^= xtime(x); /* x * 3 */
    }
    for (int a = 0; a < 256; a++) {
        uint8_t inv = a ? pot[(255 - lg[a]) % 255] : 0;
        uint8_t s = inv;
        for (int k = 1; k <= 4; k++) s ^= (uint8_t)((inv << k) | (inv >> (8 - k)));
        s ^= 0x63u;
        sb[a] = s;
        isb[s] = (uint8_t)a;
    }
}

bool bp_cf_aes_clave(bp_cf_aes *a, const uint8_t *clave, size_t n) {
    if (n != 16 && n != 32) return false;
    aes_cajas(a->sb, a->isb);
    int nk = (int)n / 4;
    a->rondas = nk + 6;
    int total = 4 * (a->rondas + 1);
    memcpy(a->rk, clave, n);
    uint8_t rcon = 1;
    for (int i = nk; i < total; i++) {
        uint8_t t[4];
        memcpy(t, a->rk + 4 * (i - 1), 4);
        if (i % nk == 0) {
            uint8_t t0 = t[0];
            t[0] = (uint8_t)(a->sb[t[1]] ^ rcon);
            t[1] = a->sb[t[2]];
            t[2] = a->sb[t[3]];
            t[3] = a->sb[t0];
            rcon = xtime(rcon);
        } else if (nk > 6 && i % nk == 4) {
            for (int k = 0; k < 4; k++) t[k] = a->sb[t[k]];
        }
        for (int k = 0; k < 4; k++) a->rk[4 * i + k] = (uint8_t)(a->rk[4 * (i - nk) + k] ^ t[k]);
    }
    return true;
}

static inline void aes_suma(uint8_t s[16], const uint8_t *rk) {
    for (int i = 0; i < 16; i++) s[i] ^= rk[i];
}

void bp_cf_aes_cifra(const bp_cf_aes *a, const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16], t[16];
    memcpy(s, in, 16);
    aes_suma(s, a->rk);
    for (int r = 1; r <= a->rondas; r++) {
        for (int c = 0; c < 4; c++)        /* SubBytes y ShiftRows: la fila f se corre f columnas a la izquierda */
            for (int f = 0; f < 4; f++) t[4 * c + f] = a->sb[s[4 * ((c + f) & 3) + f]];
        if (r < a->rondas) {
            for (int c = 0; c < 4; c++) { /* MixColumns */
                uint8_t *q = t + 4 * c, a0 = q[0], a1 = q[1], a2 = q[2], a3 = q[3];
                s[4 * c + 0] = (uint8_t)(xtime(a0) ^ xtime(a1) ^ a1 ^ a2 ^ a3);
                s[4 * c + 1] = (uint8_t)(a0 ^ xtime(a1) ^ xtime(a2) ^ a2 ^ a3);
                s[4 * c + 2] = (uint8_t)(a0 ^ a1 ^ xtime(a2) ^ xtime(a3) ^ a3);
                s[4 * c + 3] = (uint8_t)(xtime(a0) ^ a0 ^ a1 ^ a2 ^ xtime(a3));
            }
        } else {
            memcpy(s, t, 16);
        }
        aes_suma(s, a->rk + 16 * r);
    }
    memcpy(out, s, 16);
}

void bp_cf_aes_descifra(const bp_cf_aes *a, const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16], t[16];
    memcpy(s, in, 16);
    aes_suma(s, a->rk + 16 * a->rondas);
    for (int r = a->rondas - 1; r >= 0; r--) {
        for (int c = 0; c < 4; c++)        /* InvShiftRows e InvSubBytes */
            for (int f = 0; f < 4; f++) t[4 * ((c + f) & 3) + f] = a->isb[s[4 * c + f]];
        aes_suma(t, a->rk + 16 * r);
        if (r > 0) {
            for (int c = 0; c < 4; c++) { /* InvMixColumns */
                uint8_t *q = t + 4 * c, a0 = q[0], a1 = q[1], a2 = q[2], a3 = q[3];
                s[4 * c + 0] = (uint8_t)(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
                s[4 * c + 1] = (uint8_t)(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
                s[4 * c + 2] = (uint8_t)(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
                s[4 * c + 3] = (uint8_t)(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
            }
        } else {
            memcpy(s, t, 16);
        }
    }
    memcpy(out, s, 16);
}

void bp_cf_aes_cbc_cifra(const bp_cf_aes *a, const uint8_t iv[16], uint8_t *datos, size_t n) {
    const uint8_t *prev = iv;
    for (size_t k = 0; k + 16 <= n; k += 16) {
        for (int i = 0; i < 16; i++) datos[k + (size_t)i] ^= prev[i];
        bp_cf_aes_cifra(a, datos + k, datos + k);
        prev = datos + k;
    }
}

/* Descifrado seguido de muchos bloques: la «equivalent inverse cipher» de FIPS 197, 5.3.5 (las claves de ronda, pasadas por
 * InvMixColumns), con las instrucciones de la CPU si las tiene y, si no, con una tabla que junta InvSubBytes e InvMixColumns.
 * Hacen los bloques enteros de datos[0..n) y dejan en prev el último cifrado. */
/* En arm64 son opcionales: en Linux y Android se mira al arrancar (kripta_arm.c); en lo demás, solo si el compilador ya cuenta
 * con ellas. En ensamblador, porque pedirlas para una sola función se escribe distinto en cada compilador y versión. */
#if defined(__aarch64__) && !defined(__AARCH64EB__) && (defined(__linux__) || defined(__ARM_FEATURE_AES))
#include <arm_neon.h>
#include "sistema/kripta_arm.h"
#define AES_CPU() (bp_arm_aes != 0)
static inline uint8x16_t aes_imc(uint8x16_t v) {
    __asm__(".arch_extension aes\n\taesimc %0.16b, %1.16b" : "=w"(v) : "w"(v));
    return v;
}
static inline uint8x16_t aes_d(uint8x16_t v, uint8x16_t k) {
    __asm__(".arch_extension aes\n\taesd %0.16b, %1.16b" : "+w"(v) : "w"(k));
    return v;
}
static inline uint8x16_t aes_d_imc(uint8x16_t v, uint8x16_t k) { /* seguidas: muchas CPU las hacen como una */
    __asm__(".arch_extension aes\n\taesd %0.16b, %1.16b\n\taesimc %0.16b, %0.16b" : "+w"(v) : "w"(k));
    return v;
}
__attribute__((noinline)) static void aes_cbc_cpu(const bp_cf_aes *a, uint8_t prev[16], uint8_t *datos, size_t n) {
    uint8x16_t k[15], ant = vld1q_u8(prev);
    const int nr = a->rondas;
    for (int r = 0; r <= nr; r++) {
        k[r] = vld1q_u8(a->rk + 16 * r);
        if (r > 0 && r < nr) k[r] = aes_imc(k[r]);
    }
    while (n >= 16) {
        const size_t m = n >= 128 ? 8 : 1; /* cada bloque depende del cifrado anterior, no del descifrado: de ocho en ocho */
        uint8x16_t c[8], v[8];
        for (size_t i = 0; i < m; i++) c[i] = v[i] = vld1q_u8(datos + 16 * i);
        for (int r = nr; r > 1; r--)
            for (size_t i = 0; i < m; i++) v[i] = aes_d_imc(v[i], k[r]);
        for (size_t i = 0; i < m; i++) {
            vst1q_u8(datos + 16 * i, veorq_u8(veorq_u8(aes_d(v[i], k[1]), k[0]), ant));
            ant = c[i];
        }
        datos += 16 * m;
        n -= 16 * m;
    }
    vst1q_u8(prev, ant);
}
#elif defined(__x86_64__) && defined(__GNUC__)
#include <immintrin.h>
#define AES_CPU() __builtin_cpu_supports("aes")
__attribute__((target("aes,sse2"))) static void aes_cbc_cpu(const bp_cf_aes *a, uint8_t prev[16], uint8_t *datos, size_t n) {
    __m128i k[15], ant = _mm_loadu_si128((const __m128i *)(const void *)prev);
    const int nr = a->rondas;
    for (int r = 0; r <= nr; r++) {
        k[r] = _mm_loadu_si128((const __m128i *)(const void *)(a->rk + 16 * r));
        if (r > 0 && r < nr) k[r] = _mm_aesimc_si128(k[r]);
    }
    while (n >= 16) {
        const size_t m = n >= 128 ? 8 : 1;
        __m128i c[8], v[8];
        for (size_t i = 0; i < m; i++) {
            c[i] = _mm_loadu_si128((const __m128i *)(const void *)(datos + 16 * i));
            v[i] = _mm_xor_si128(c[i], k[nr]);
        }
        for (int r = nr - 1; r > 0; r--)
            for (size_t i = 0; i < m; i++) v[i] = _mm_aesdec_si128(v[i], k[r]);
        for (size_t i = 0; i < m; i++) {
            _mm_storeu_si128((__m128i *)(void *)(datos + 16 * i), _mm_xor_si128(_mm_aesdeclast_si128(v[i], k[0]), ant));
            ant = c[i];
        }
        datos += 16 * m;
        n -= 16 * m;
    }
    _mm_storeu_si128((__m128i *)(void *)prev, ant);
}
#else
#define AES_CPU() false
static void aes_cbc_cpu(const bp_cf_aes *a, uint8_t prev[16], uint8_t *datos, size_t n) {
    (void)a, (void)prev, (void)datos, (void)n;
}
#endif

static inline uint32_t aes_lee(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint32_t aes_gira(uint32_t v, int n) { return v << n | v >> (32 - n); }

static void aes_cbc_tabla(const bp_cf_aes *a, uint8_t prev[16], uint8_t *datos, size_t n) {
    uint32_t t[256], k[15][4], ant[4];
    const int nr = a->rondas;
    for (int i = 0; i < 256; i++) { /* lo que da a su columna un octeto de la fila 0; en la fila f, girado f octetos */
        const uint8_t b = a->isb[i], b2 = xtime(b), b4 = xtime(b2), b8 = xtime(b4);
        t[i] = (uint32_t)(uint8_t)(b8 ^ b4 ^ b2) | (uint32_t)(uint8_t)(b8 ^ b) << 8 | (uint32_t)(uint8_t)(b8 ^ b4 ^ b) << 16 |
               (uint32_t)(uint8_t)(b8 ^ b2 ^ b) << 24;
    }
    for (int r = 0; r <= nr; r++)
        for (int c = 0; c < 4; c++) {
            const uint8_t *q = a->rk + 16 * r + 4 * c;
            k[r][c] = r == 0 || r == nr ? aes_lee(q)
                                        : t[a->sb[q[0]]] ^ aes_gira(t[a->sb[q[1]]], 8) ^ aes_gira(t[a->sb[q[2]]], 16) ^
                                              aes_gira(t[a->sb[q[3]]], 24);
        }
    for (int c = 0; c < 4; c++) ant[c] = aes_lee(prev + 4 * c);
    for (; n >= 16; datos += 16, n -= 16) {
        uint32_t e[4], s[4], u[4];
        for (int c = 0; c < 4; c++) {
            e[c] = aes_lee(datos + 4 * c);
            s[c] = e[c] ^ k[nr][c];
        }
        for (int r = nr - 1; r > 0; r--) {
            for (int c = 0; c < 4; c++)
                u[c] = t[s[c] & 255u] ^ aes_gira(t[s[(c + 3) & 3] >> 8 & 255u], 8) ^ aes_gira(t[s[(c + 2) & 3] >> 16 & 255u], 16) ^
                       aes_gira(t[s[(c + 1) & 3] >> 24], 24) ^ k[r][c];
            memcpy(s, u, sizeof(s));
        }
        for (int c = 0; c < 4; c++) {
            const uint32_t v = ((uint32_t)a->isb[s[c] & 255u] | (uint32_t)a->isb[s[(c + 3) & 3] >> 8 & 255u] << 8 |
                                (uint32_t)a->isb[s[(c + 2) & 3] >> 16 & 255u] << 16 | (uint32_t)a->isb[s[(c + 1) & 3] >> 24] << 24) ^
                               k[0][c] ^ ant[c];
            for (int f = 0; f < 4; f++) datos[4 * c + f] = (uint8_t)(v >> (8 * f));
        }
        memcpy(ant, e, sizeof(ant));
    }
    for (int c = 0; c < 4; c++)
        for (int f = 0; f < 4; f++) prev[4 * c + f] = (uint8_t)(ant[c] >> (8 * f));
}

#define AES_TABLA_MIN 1024 /* octetos desde los que compensa hacer la tabla */

void bp_cf_aes_cbc_descifra(const bp_cf_aes *a, const uint8_t iv[16], uint8_t *datos, size_t n) {
    uint8_t prev[16], cif[16];
    memcpy(prev, iv, 16);
    if (AES_CPU()) {
        aes_cbc_cpu(a, prev, datos, n);
        return;
    }
    if (n >= AES_TABLA_MIN) {
        aes_cbc_tabla(a, prev, datos, n);
        return;
    }
    for (size_t k = 0; k + 16 <= n; k += 16) {
        memcpy(cif, datos + k, 16);
        bp_cf_aes_descifra(a, cif, datos + k);
        for (int i = 0; i < 16; i++) datos[k + (size_t)i] ^= prev[i];
        memcpy(prev, cif, 16);
    }
}
