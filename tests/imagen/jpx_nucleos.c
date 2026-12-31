/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las cuentas del JPEG 2000 sobre filas enteras (Kripta Studios) dan lo mismo que las de la norma, hechas aquí muestra a
 * muestra (ISO/IEC 15444-1, anexos F y G): con cualquier tamaño y paridad, y con coeficientes corrientes, enormes y en los
 * extremos, que solo salen de un PDF roto. Sale con 0 si todo va bien. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../src/imagen/kripta_jpx_nucleos.inc"

enum { LARGO = 70 };

static uint64_t semilla = 25122026;
static uint32_t azar(void) {
    semilla = semilla * 6364136223846793005u + 1442695040888963407u;
    return (uint32_t)(semilla >> 32);
}

static int32_t coeficiente(int modo) {
    static const int32_t extremos[] = {INT32_MIN, INT32_MIN + 1, -65536, -32768, -1, 0, 1, 32767, 65535, INT32_MAX - 1, INT32_MAX};
    const uint32_t v = azar();
    return modo == 0 ? (int32_t)(v % 4194304u) - 2097152 : modo == 1 ? (int32_t)v : extremos[v % 11u];
}

/* floor(a c / 65536 + 1/2), con los 32 bits bajos. */
static uint32_t por(uint32_t a, int32_t c) {
    const int64_t v = (int64_t)(int32_t)a * c + 32768;
    return (uint32_t)((v - (v % 65536 + 65536) % 65536) / 65536);
}

/* La muestra i de n con extensión simétrica. */
static uint32_t en(const uint32_t *x, int n, int i) { return x[i < 0 ? -i : i >= n ? 2 * (n - 1) - i : i]; }

/* F.3.8: x, intercalada, con las bajas en las posiciones de paridad p. */
static void sintesis(uint32_t *x, int n, int p, bool rev) {
    if (n == 1) {
        if (p) x[0] = (uint32_t)((int32_t)x[0] / 2);
        return;
    }
    if (rev) {
        for (int i = p; i < n; i += 2) x[i] -= (uint32_t)((int32_t)(en(x, n, i - 1) + en(x, n, i + 1) + 2u) >> 2);
        for (int i = 1 - p; i < n; i += 2) x[i] += (uint32_t)((int32_t)(en(x, n, i - 1) + en(x, n, i + 1)) >> 1);
        return;
    }
    static const int32_t pasos[4] = {KJ_DELTA, KJ_GAMMA, KJ_BETA, KJ_ALFA};
    for (int i = 0; i < n; i++) x[i] = por(x[i], (i + p) & 1 ? KJ_K1 : KJ_K);
    for (int k = 0; k < 4; k++)
        for (int i = k & 1 ? 1 - p : p; i < n; i += 2) x[i] -= por(en(x, n, i - 1) + en(x, n, i + 1), pasos[k]);
}

/* Las filas que pide kj_ventana: las de cols, y las que no están en hay, sin tocarlas. */
enum { COLS = KJ_BORDE };
typedef struct filas {
    const int32_t *cols;
    const uint8_t *hay;
} filas;

static bool traer(void *de, int k, int32_t *o) {
    const filas *f = (const filas *)de;
    if (!f->hay[k]) return false;
    memcpy(o, f->cols + k * COLS, COLS * sizeof(int32_t));
    return true;
}

int main(void) {
    int mal = 0;
    for (int modo = 0; modo < 3; modo++) {
        for (int n = 1; n <= LARGO; n++) {
            for (int caso = 0; caso < 4 * 8; caso++) {
                const int p = caso & 1;
                const bool rev = caso & 2;
                static int32_t cols[LARGO * COLS];
                static uint32_t bien[COLS][LARGO];
                for (int i = 0; i < n; i++)
                    for (int j = 0; j < COLS; j++) bien[j][i] = (uint32_t)(cols[i * COLS + j] = coeficiente(modo));
                uint8_t hay[LARGO]; /* en la mitad de los casos, con filas altas a cero, dichas o no */
                memset(hay, 1, sizeof(hay));
                for (int i = 1 - p; i < n; i += 2) {
                    if (caso < 16 || azar() % 4 == 0) continue;
                    for (int j = 0; j < COLS; j++) bien[j][i] = (uint32_t)(cols[i * COLS + j] = 0);
                    hay[i] = !(caso & 8);
                }
                int32_t bajas[LARGO + 1], altas[LARGO + 1], fila[LARGO + 1];
                int nb = 0, na = 0;
                for (int i = 0; i < n; i++) *(((i + p) & 1) ? &altas[na++] : &bajas[nb++]) = (int32_t)bien[0][i];
                kj_sintesis_fila(fila, bajas, nb, altas, na, p, rev);
                int distintas = 0;
                for (int j = 0; j < COLS; j++) {
                    sintesis(bien[j], n, p, rev);
                }
                for (int vez = 0; vez < 4; vez++) { /* desde la primera fila y desde otras */
                    int32_t sitio[8 * COLS] = {0};
                    const int y0 = vez ? (int)(azar() % (uint32_t)n) : 0;
                    filas de = {cols, hay};
                    kj_ventana v;
                    kj_ventana_abrir(&v, n, p, rev, COLS, sitio, y0);
                    v.traer = traer;
                    v.de = &de;
                    for (int i = y0; i < n; i++) {
                        int32_t *f = kj_ventana_dar(&v);
                        for (int j = 0; j < COLS; j++) distintas += (uint32_t)f[j] != bien[j][i];
                        memset(f, 0x55, COLS * sizeof(int32_t)); /* quien la recibe la puede cambiar */
                    }
                }
                for (int i = 0; i < n; i++) distintas += (uint32_t)fila[i] != bien[0][i];
                if (distintas && mal++ < 10) printf("%s, %d muestras, paridad %d, modo %d: %d distintas\n", rev ? "5/3" : "9/7", n, p, modo, distintas);
            }
        }
        for (int caso = 0; caso < 2000; caso++) {
            const size_t n = 1u + azar() % LARGO;
            int32_t c[3][LARGO], d[3][LARGO];
            for (int k = 0; k < 3; k++)
                for (size_t i = 0; i < n; i++) c[k][i] = d[k][i] = coeficiente(modo);
            const bool rev = caso & 1;
            (rev ? kj_rct : kj_ict)(c[0], c[1], c[2], n);
            int distintas = 0;
            for (size_t i = 0; i < n; i++) {
                const uint32_t y = (uint32_t)d[0][i], u = (uint32_t)d[1][i], v = (uint32_t)d[2][i];
                const uint32_t g = rev ? y - (uint32_t)((int32_t)(u + v) >> 2) : y - por(u, KJ_G_CB) - por(v, KJ_G_CR);
                distintas += (uint32_t)c[0][i] != (rev ? v + g : y + por(v, KJ_R_CR));
                distintas += (uint32_t)c[1][i] != g;
                distintas += (uint32_t)c[2][i] != (rev ? u + g : y + por(u, KJ_B_CB));
            }
            const int f = (int)(azar() % 14u), prec = 1 + (int)(azar() % 24u);
            uint16_t o[LARGO];
            kj_muestras(o, d[0], n, f, prec);
            for (size_t i = 0; i < n; i++) {
                const int64_t escala = (int64_t)1 << f, tope = ((int64_t)1 << prec) - 1, a = d[0][i] + escala / 2;
                int64_t m = (a - (a % escala + escala) % escala) / escala + ((int64_t)1 << (prec - 1));
                m = m < 0 ? 0 : m > tope ? tope : m;
                distintas += o[i] != (prec > 16 ? m >> (prec - 16) : m);
            }
            if (distintas && mal++ < 10) printf("color y muestras, modo %d, f %d, prec %d: %d distintas\n", modo, f, prec, distintas);
        }
    }
    for (int nk = 1; nk <= 4; nk++) { /* filas de 8 bits, juntas por píxel */
        static uint16_t p[4][LARGO];
        static uint8_t o[4 * LARGO + 1];
        const uint16_t *const f[4] = {p[0], p[1], p[2], p[3]};
        if (nk == 2) continue;
        for (int n = 0; n <= LARGO; n++) {
            for (int i = 0; i < 4 * LARGO; i++) p[i / LARGO][i % LARGO] = (uint16_t)(azar() & 255u);
            memset(o, 7, sizeof(o));
            kj_octetos(o, f, nk, (size_t)n);
            for (int i = 0; i < nk * n; i++) mal += o[i] != p[i % nk][i / nk];
            mal += o[nk * n] != 7;
        }
    }
    printf("jpx_nucleos: %d fallos\n", mal);
    return mal != 0;
}
