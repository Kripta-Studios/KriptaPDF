/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del lector de JPEG de 64 bits (Kripta Studios; third_party/stb_image.h). Los JPEG de base se leen con un búfer
 * de 64 bits y tablas propias, y al llegar a un marcador, a bytes de relleno o al final sigue el lector de siempre; al
 * leer con funciones (stbi_load_from_callbacks) y en las imágenes pequeñas se usa solo este. Los dos tienen que dar lo mismo, también con el
 * archivo cortado o con bytes cambiados. Y los núcleos SIMD, lo mismo que los genéricos con valores de una imagen.
 * Los JPEG se escriben aquí con coeficientes al azar: gris, 4:4:4, 4:2:2, 4:2:0, 4:1:1, RGB y CMYK, con y sin
 * intervalos de reinicio, y con códigos de Huffman de 2 a 16 bits. Sale con 0 si todo va bien. */
#include "prueba.h"
#if defined(__clang__)
#pragma clang diagnostic ignored "-Wunused-function"
#elif defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
static unsigned long long rap_min = 1; /* desde cuántos píxeles se usa el de 64 bits */
#define STBI__RAP_MIN rap_min
#include "../third_party/stb_image.h"

static uint32_t semilla = 20261224;
static uint32_t azar(uint32_t n) {
    semilla ^= semilla << 13; semilla ^= semilla >> 17; semilla ^= semilla << 5;
    return semilla % n;
}

typedef struct { uint8_t *b; size_t n, cap; uint32_t bits; int nbits; } sal;
static void byte(sal *s, int v) {
    if (s->n == s->cap) {
        s->cap = 2 * s->cap + 4096;
        s->b = (uint8_t *)realloc(s->b, s->cap);
        if (!s->b) exit(2);
    }
    s->b[s->n++] = (uint8_t)v;
}
static void meter(sal *s, uint32_t v, int n) {
    while (n-- > 0) {
        s->bits = (s->bits << 1) | ((v >> n) & 1u);
        if (++s->nbits == 8) {
            byte(s, (int)(s->bits & 255u));
            if ((s->bits & 255u) == 255u) byte(s, 0);
            s->nbits = 0;
        }
    }
}
static void llenar(sal *s) { while (s->nbits) meter(s, 1, 1); }

/* Tablas: las longitudes de la tabla AC del estándar, con los símbolos por tamaño, y una DC con códigos de 2 a 9 bits. */
static const uint8_t n_dc[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1}, n_ac[16] = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 125};
static uint8_t sim[2][162];
static uint16_t cod[2][256];
static uint8_t lon[2][256];
static void tablas(void) {
    int n = 0;
    for (int i = 0; i < 12; i++) sim[0][i] = (uint8_t)i;
    sim[1][n++] = 0x01; sim[1][n++] = 0x00; sim[1][n++] = 0x02; sim[1][n++] = 0xf0;
    for (int m = 1; m <= 10; m++) for (int r = 0; r < 16; r++) if (r || m > 2) sim[1][n++] = (uint8_t)(r << 4 | m);
    for (int t = 0; t < 2; t++) {
        const uint8_t *c = t ? n_ac : n_dc;
        unsigned v = 0;
        for (int l = 1, k = 0; l <= 16; l++, v <<= 1)
            for (int i = 0; i < c[l - 1]; i++, k++) { cod[t][sim[t][k]] = (uint16_t)v++; lon[t][sim[t][k]] = (uint8_t)l; }
    }
}
static void simbolo(sal *s, int t, int v) { meter(s, cod[t][v], lon[t][v]); }
static void valor(sal *s, int v, int m) { meter(s, (uint32_t)(v < 0 ? v + (1 << m) - 1 : v), m); }
static int tam(int v) { int m = 0; for (v = abs(v); v; v >>= 1) m++; return m; }

static void bloque(sal *s, int *dc) {
    const int v = (int)azar(200) - 100, d = v - *dc, m = tam(d);
    *dc = v;
    simbolo(s, 0, m);
    if (m) valor(s, d, m);
    if (azar(4) == 0) { simbolo(s, 1, 0); return; } /* solo DC */
    for (int k = 1; k < 64;) {
        int r = azar(6) == 0 ? (int)azar(40) : (int)azar(3);
        if (k + r > 63 || azar(24) == 0) { simbolo(s, 1, 0); return; }
        for (; r > 15; r -= 16, k += 16) simbolo(s, 1, 0xf0);
        const int lim = azar(16) == 0 ? 60 : 6, a = (int)azar((uint32_t)lim) + 1, w = azar(2) ? a : -a;
        simbolo(s, 1, r << 4 | tam(w));
        valor(s, w, tam(w));
        k += r + 1;
    }
}

typedef struct { const char *nombre; int comps, h, v, rgb; } forma;
static sal hacer(const forma *f, int w, int h, int reinicio) {
    sal s = {0};
    byte(&s, 0xff); byte(&s, 0xd8);
    byte(&s, 0xff); byte(&s, 0xdb); byte(&s, 0); byte(&s, 67); byte(&s, 0);
    for (int i = 0; i < 64; i++) byte(&s, 1 + (int)azar(4));
    byte(&s, 0xff); byte(&s, 0xc0); byte(&s, 0); byte(&s, 8 + 3 * f->comps); byte(&s, 8);
    byte(&s, h >> 8); byte(&s, h & 255); byte(&s, w >> 8); byte(&s, w & 255); byte(&s, f->comps);
    for (int c = 0; c < f->comps; c++) {
        byte(&s, f->rgb ? "RGB"[c] : c + 1); byte(&s, c == 0 ? f->h << 4 | f->v : 0x11); byte(&s, 0);
    }
    for (int t = 0; t < 2; t++) {
        const int n = t ? 162 : 12;
        byte(&s, 0xff); byte(&s, 0xc4); byte(&s, 0); byte(&s, 19 + n); byte(&s, t << 4);
        for (int i = 0; i < 16; i++) byte(&s, t ? n_ac[i] : n_dc[i]);
        for (int i = 0; i < n; i++) byte(&s, sim[t][i]);
    }
    if (reinicio) { byte(&s, 0xff); byte(&s, 0xdd); byte(&s, 0); byte(&s, 4); byte(&s, 0); byte(&s, reinicio); }
    byte(&s, 0xff); byte(&s, 0xda); byte(&s, 0); byte(&s, 6 + 2 * f->comps); byte(&s, f->comps);
    for (int c = 0; c < f->comps; c++) { byte(&s, f->rgb ? "RGB"[c] : c + 1); byte(&s, 0); }
    byte(&s, 0); byte(&s, 63); byte(&s, 0);
    const int mw = f->comps == 1 ? 8 : 8 * f->h, mh = f->comps == 1 ? 8 : 8 * f->v;
    const int n = ((w + mw - 1) / mw) * ((h + mh - 1) / mh);
    int dc[4] = {0};
    for (int i = 0; i < n; i++) {
        if (reinicio && i && i % reinicio == 0) {
            llenar(&s); byte(&s, 0xff); byte(&s, 0xd0 + (i / reinicio - 1) % 8);
            memset(dc, 0, sizeof(dc));
        }
        for (int c = 0; c < f->comps; c++)
            for (int b = 0; b < (c || f->comps == 1 ? 1 : f->h * f->v); b++) bloque(&s, &dc[c]);
    }
    llenar(&s); byte(&s, 0xff); byte(&s, 0xd9);
    return s;
}

typedef struct { const uint8_t *b; size_t n, p; } fuente;
static int f_leer(void *u, char *d, int n) {
    fuente *f = (fuente *)u;
    if ((size_t)n > f->n - f->p) n = (int)(f->n - f->p);
    memcpy(d, f->b + f->p, (size_t)n);
    f->p += (size_t)n;
    return n;
}
static void f_saltar(void *u, int n) { fuente *f = (fuente *)u; f->p = (size_t)n > f->n - f->p ? f->n : f->p + (size_t)n; }
static int f_fin(void *u) { return ((fuente *)u)->p >= ((fuente *)u)->n; }

/* modo 0: de memoria; 1: con funciones; 2: de memoria y con los núcleos genéricos; 3: de memoria con el lector de siempre */
static uint8_t *leer(const uint8_t *b, size_t n, int modo, int req, int *w, int *h) {
    int c;
    if (modo == 1) {
        static const stbi_io_callbacks io = {f_leer, f_saltar, f_fin};
        fuente f = {b, n, 0};
        return stbi_load_from_callbacks(&io, &f, w, h, &c, req);
    }
    if (modo == 0) return stbi_load_from_memory(b, (int)n, w, h, &c, req);
    if (modo == 3) {
        rap_min = ~0ull;
        uint8_t *r = stbi_load_from_memory(b, (int)n, w, h, &c, req);
        rap_min = 1;
        return r;
    }
    stbi__context s;
    stbi__start_mem(&s, b, (int)n);
    stbi__jpeg *j = (stbi__jpeg *)calloc(1, sizeof(*j));
    if (!j) exit(2);
    j->s = &s;
    j->idct_block_kernel = stbi__idct_block;
    j->YCbCr_to_RGB_kernel = stbi__YCbCr_to_RGB_row;
    j->resample_row_hv_2_kernel = stbi__resample_row_hv_2;
    uint8_t *r = load_jpeg_image(j, w, h, &c, req);
    free(j);
    return r;
}
/* 1 si dan lo mismo; en *hay, si hay imagen. Con funciones no se acepta una pasada completa sin el EOI, y de memoria sí. */
static int igual(const uint8_t *b, size_t n, int modo, int req, int *hay) {
    int w = 0, h = 0, w2 = 0, h2 = 0;
    uint8_t *x = leer(b, n, 0, req, &w, &h), *y = leer(b, n, modo, req, &w2, &h2);
    const int ok = !x || !y ? !y && (!x || modo == 1) : w == w2 && h == h2 && !memcmp(x, y, (size_t)w * (size_t)h * (size_t)req);
    *hay = x != NULL;
    stbi_image_free(x);
    stbi_image_free(y);
    return ok;
}

int main(void) {
    static const forma formas[] = {{"gris", 1, 1, 1, 0}, {"444", 3, 1, 1, 0}, {"422", 3, 2, 1, 0}, {"420", 3, 2, 2, 0},
                                   {"411", 3, 4, 1, 0}, {"440", 3, 1, 2, 0}, {"rgb", 3, 1, 1, 1}, {"cmyk", 4, 1, 1, 0}};
    int leidos = 0;
    tablas();
    for (size_t f = 0; f < sizeof(formas) / sizeof(formas[0]); f++)
        for (int k = 0; k < 6; k++) {
            const int w = 1 + (int)azar(k ? 180 : 9), h = 1 + (int)azar(90), reinicio = k % 2 ? 1 + (int)azar(9) : 0;
            sal s = hacer(&formas[f], w, h, reinicio);
            for (int req = 1; req <= 4; req++)
                for (int modo = 1; modo <= 3; modo++) {
                    int hay, ok = igual(s.b, s.n, modo, req, &hay);
                    COMPROBAR(ok && hay, "%s de %d x %d, reinicio %d, %d componentes, modo %d", formas[f].nombre, w, h, reinicio, req, modo);
                }
            for (int m = 0; m < 60; m++) {
                const size_t n = m % 3 ? s.n : 1 + azar((uint32_t)s.n);
                uint8_t *t = (uint8_t *)malloc(n); /* justo: que se note leer de más */
                if (!t) return 2;
                memcpy(t, s.b, n);
                for (uint32_t c = m % 3 ? 1 + azar(3) : 0; c > 0; c--) t[azar(4) ? n - 1 - azar((uint32_t)n / 2) : azar((uint32_t)n)] = (uint8_t)(azar(3) ? azar(256) : 255);
                int hay, ok = igual(t, n, 1, 3, &hay) && igual(t, n, 3, 3, &hay);
                COMPROBAR(ok, "%s de %d x %d, reinicio %d, estropeado %d", formas[f].nombre, w, h, reinicio, m);
                leidos += hay;
                free(t);
            }
            free(s.b);
        }
    COMPROBAR(leidos > 200, "solo %d de los estropeados dan imagen", leidos);
    return resultado("jpeg_lectores");
}
