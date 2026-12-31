/* SPDX-License-Identifier: AGPL-3.0-only */
/* CCITTFaxDecode, ida y vuelta (Kripta Studios): filas al azar codificadas aquí con T.6 (grupo 4) y con T.4 de una dimensión
 * (K = 0) salen iguales al descodificarlas, con tramos de cualquier longitud y con el flujo en memoria justa; y ningún flujo
 * cortado o estropeado lee fuera. Incluye bp_fax.c, y saca los códigos de sus árboles. Sale con 0 si todo va bien. */
#include "../../src/imagen/bp_fax.c"
#include <stdio.h>

typedef struct { uint32_t v; int n; } codigo;
static codigo tramos[2][2561];
static void sacar(const int16_t *t, codigo *c, int nodo, uint32_t v, int n) {
    for (int b = 0; b < 2; b++) {
        const int h = t[nodo * 2 + b];
        if (h == INT16_MIN) continue;
        if (h < 0) c[-h - 1] = (codigo){v << 1 | (uint32_t)b, n + 1};
        else sacar(t, c, h, v << 1 | (uint32_t)b, n + 1);
    }
}
static uint8_t salida[1 << 20];
static size_t nb;
static void pon(uint32_t v, int n) {
    for (; n > 0; n--, nb++) salida[nb >> 3] = (uint8_t)(salida[nb >> 3] | ((v >> (n - 1)) & 1u) << (7 - (nb & 7)));
}
static void tramo(int negro, int n) {
    for (; n >= 2560; n -= 2560) pon(tramos[negro][2560].v, tramos[negro][2560].n);
    if (n >= 64) pon(tramos[negro][n & ~63].v, tramos[negro][n & ~63].n);
    pon(tramos[negro][n & 63].v, tramos[negro][n & 63].n);
}
static int px(const uint8_t *f, int x, int w) { return x < w && (f[x >> 3] >> (7 - (x & 7)) & 1); }
static int cambio(const uint8_t *f, int x, int w, int color) { /* el primero desde x que no es color */
    while (x < w && px(f, x, w) == color) x++;
    return x;
}
static void fila_2d(const uint8_t *ref, const uint8_t *f, int w) {
    static const codigo vert[7] = {{2, 7}, {2, 6}, {2, 3}, {1, 1}, {3, 3}, {3, 6}, {3, 7}};
    int a0 = -1, color = 0;
    while (a0 < w) {
        const int a1 = cambio(f, a0 < 0 ? 0 : a0, w, color);
        int b1 = a0 + 1; /* el primer cambio a la derecha de a0 que pasa a ser del color contrario */
        while (b1 < w && !(px(ref, b1, w) != color && (b1 == 0 ? 0 : px(ref, b1 - 1, w)) == color)) b1++;
        const int b2 = cambio(ref, b1, w, !color);
        if (b2 < a1) {
            pon(1, 4);
            a0 = b2;
        } else if (a1 - b1 >= -3 && a1 - b1 <= 3) {
            pon(vert[a1 - b1 + 3].v, vert[a1 - b1 + 3].n);
            a0 = a1;
            color ^= 1;
        } else {
            const int a2 = cambio(f, a1, w, !color);
            pon(1, 3);
            tramo(color, a1 - (a0 < 0 ? 0 : a0));
            tramo(!color, a2 - a1);
            a0 = a2;
        }
    }
}

static uint64_t z = 1988;
static uint32_t azar(uint32_t n) {
    z = z * 6364136223846793005u + 1442695040888963407u;
    return (uint32_t)(z >> 33) % n;
}

int main(void) {
    sacar(bp_fax_white_tree, tramos[0], 0, 0, 0);
    sacar(bp_fax_black_tree, tramos[1], 0, 0, 0);
    uint64_t suma = 14695981039346656037u;
    int malas = 0, hechas = 0, con = 0;
    for (int v = 0; v < 1500; v++) {
        const int w = 1 + (int)azar(v % 10 ? 300 : 6000), h = 1 + (int)azar(24), k = v & 1 ? -1 : 0, corto = 2 + (int)azar(v % 7 ? 40 : 3000);
        const size_t paso = ((size_t)w + 7) >> 3;
        uint8_t *img = (uint8_t *)calloc((size_t)h, paso), *blanca = (uint8_t *)calloc(1, paso);
        if (!img || !blanca) return 2;
        for (int y = 0; y < h; y++) {
            uint8_t *f = img + (size_t)y * paso;
            if (y && azar(3)) { /* como la de arriba salvo algún píxel, que es lo que aprovecha T.6 */
                memcpy(f, f - paso, paso);
                for (int d = (int)azar(4); d > 0; d--) {
                    const int x = (int)azar((uint32_t)w);
                    f[x >> 3] ^= (uint8_t)(0x80 >> (x & 7));
                }
                continue;
            }
            for (int x = 0, c = 0; x < w; c ^= 1) {
                const int fin = x + (int)azar((uint32_t)corto);
                for (; x < fin && x < w; x++) f[x >> 3] = (uint8_t)((f[x >> 3] & ~(0x80 >> (x & 7))) | (c ? 0x80 >> (x & 7) : 0));
            }
        }
        memset(salida, 0, (nb >> 3) + 8);
        nb = 0;
        for (int y = 0; y < h; y++) {
            const uint8_t *f = img + (size_t)y * paso;
            if (k) fila_2d(y ? f - paso : blanca, f, w);
            else for (int x = 0, c = 0; x < w; c ^= 1) {
                const int s = cambio(f, x, w, c);
                tramo(c, s - x);
                x = s;
            }
        }
        const size_t n = (nb + 7) >> 3;
        bp_val valk = {.type = BP_VAL_INT}, valc = {.type = BP_VAL_INT}, valb = {.type = BP_VAL_BOOL};
        valk.u.i = k;
        valc.u.i = w;
        valb.u.b = 1;
        bp_dict_kv kvs[3] = {{"K", &valk}, {"Columns", &valc}, {"BlackIs1", &valb}};
        bp_val dic = {.type = BP_VAL_DICT};
        dic.u.dict.kvs = kvs;
        dic.u.dict.len = dic.u.dict.cap = 3;
        for (int m = 0; m < 4; m++) { /* entero, cortado y con bits cambiados, en memoria justa */
            const size_t q = m == 1 ? 1 + azar((uint32_t)n) : n;
            uint8_t *t = (uint8_t *)malloc(q);
            if (!t) return 2;
            memcpy(t, salida, q);
            for (int d = m >= 2 ? 1 + (int)azar(4) : 0; d > 0; d--) t[azar((uint32_t)q)] ^= (uint8_t)(1u << azar(8));
            uint8_t *r = bp_fax_decode(t, q, w, h, &dic);
            hechas++;
            con += r != NULL;
            if (m == 0 && (!r || memcmp(r, img, paso * (size_t)h))) {
                if (malas++ < 5) printf("FALLA %d x %d, K %d\n", w, h, k);
            }
            for (size_t i = 0; i < paso * (size_t)h; i++) suma = (suma ^ (r ? r[i] : 77u)) * 1099511628211u;
            free(r);
            free(t);
        }
        free(img);
        free(blanca);
    }
    printf("%s: %d descodificados, %d con imagen, %d mal, suma %016llx\n", malas ? "FALLA" : "bien", hechas, con, malas, (unsigned long long)suma);
    return malas != 0;
}
