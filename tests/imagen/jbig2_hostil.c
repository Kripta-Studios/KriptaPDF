/* SPDX-License-Identifier: AGPL-3.0-only */
/* Hostil de JBIG2 (Kripta Studios; ITU-T T.88): un diccionario con UN símbolo grande citado mil veces por una región de texto.
 * Un descodificador que copie el símbolo por cada referencia se va de memoria (mil x el símbolo); el nuestro lo descodifica una
 * vez y la región lo lee por puntero, así que la memoria no crece con las referencias, y la cuota j2_mem acota un símbolo gigante.
 * Dos flujos aritméticos, hechos por guiones/hostil_jbig2.py (no se publica) y fijos aquí:
 *   A: símbolo NEGRO 2048x2048 (0,5 MB; mil copias serían 0,5 GB), apilado mil veces en una región 64x64. Se comprueba que la
 *      memoria no pasa de unos MB, que la región sale ENTERA NEGRA (si la región de texto no se leyera, saldría blanca) y que
 *      con la cuota j2_mem por debajo del símbolo tampoco se va de memoria.
 *   B: símbolo NEGRO 1x16 que avanza un píxel por cita, mil veces, en una región 1024x16. Se comprueba que la columna 999 es
 *      negra (solo la pinta la cita número 1000) y la 1000 blanca (no hay cita 1001): exactamente mil citas leídas.
 * Sale con 0 si todo va bien. */
#include "prueba.h"

#define CUOTA ((size_t)64 << 20)
static size_t pedidos, pico;
typedef union cabecera { size_t n; max_align_t a; } cabecera;
static void *cuenta_malloc(size_t n) {
    cabecera *c = (cabecera *)malloc(sizeof(cabecera) + n);
    if (!c) return NULL;
    c->n = n; pedidos += n; if (pedidos > pico) pico = pedidos;
    return c + 1;
}
static void *cuenta_calloc(size_t n, size_t t) { void *p = cuenta_malloc(n * t); if (p) memset(p, 0, n * t); return p; }
static void cuenta_free(void *p) { if (!p) return; cabecera *c = (cabecera *)p - 1; pedidos -= c->n; free(c); }

#define kripta_jbig2 jbig2_de_prueba
#define kripta_jbig2_g jbig2_g_de_prueba
#define kripta_jbig2_glob_vale glob_vale_de_prueba
#define kripta_jbig2_glob_bytes glob_bytes_de_prueba
#define kripta_jbig2_glob_soltar glob_soltar_de_prueba
#define malloc cuenta_malloc
#define calloc cuenta_calloc
#define free cuenta_free
#include "imagen/kripta_jbig2.c"
#undef malloc
#undef calloc
#undef free
/* bp_fax_t6 lo trae la biblioteca; aquí no se usa (el hostil es aritmético). */

static const char hexA[] =
    "000186a13000010000001300000040000000400000000000000000000000000186a200000100000039000003fffdff02fefefe00000001000000"
    "0108822873ff40277098d296d39fff7fff7fff7fff7fff7fff7fff7fff7fff7fff7fff7fff7f9f2f000186a30620000186a2010000002f0000004"
    "0000000400000000000000000000010000003e8a91e37a9d53fff7fff7fff7fff7fff7fff7fff7fff7ed4af";
static const char hexB[] =
    "000186a13000010000001300000400000000100000000000000000000000000186a200000100000016000003fffdff02fefefe00000001000000"
    "01356f0b3f000186a30620000186a2010000001f00000400000000100000000000000000000010000003e8a96cb7efff7adddf";

static size_t de_hex2(const char *h, uint8_t *b) {
    size_t n = 0;
    for (; h[0] && h[1]; h += 2) { unsigned v; sscanf(h, "%2x", &v); b[n++] = (uint8_t)v; }
    return n;
}
/* ¿Es negro el píxel (x, y)? kripta_jbig2 invierte: negro (JBIG2 1) sale como bit 0. */
static int negro(const uint8_t *px, int w, int x, int y) {
    const size_t fila = ((size_t)w + 7u) / 8u;
    return !((px[(size_t)y * fila + (x >> 3)] >> (7 - (x & 7))) & 1u);
}

int main(void) {
    uint8_t buf[512];
    j2_mem = CUOTA;

    /* A: símbolo negro 2048x2048 apilado mil veces en una región 64x64. */
    size_t nA = de_hex2(hexA, buf);
    int64_t trabajo = ((int64_t)1 << 26) + (int64_t)256 * 64 * 64;
    pedidos = pico = 0;
    uint8_t *A = jbig2_de_prueba(buf, nA, NULL, 0, 64, 64, &trabajo);
    COMPROBAR(A != NULL, "A: no devuelve imagen");
    COMPROBAR(pico < (size_t)8 << 20, "A: pico %.1f MB (mil copias de un símbolo de 0,5 MB serían 0,5 GB)", pico / 1048576.0);
    int todos_negros = A != NULL;
    for (int y = 0; A && y < 64; y++) for (int x = 0; x < 64; x++) todos_negros &= negro(A, 64, x, y);
    COMPROBAR(todos_negros, "A: la región no sale entera negra: la región de texto no compuso las mil citas");
    cuenta_free(A);
    COMPROBAR(pedidos == 0, "A: quedan %zu bytes sin soltar", pedidos);

    /* La misma con la cuota por debajo del símbolo: no se va de memoria. */
    j2_mem = (size_t)64 << 10;
    int64_t t2 = ((int64_t)1 << 26) + (int64_t)256 * 64 * 64;
    pedidos = pico = 0;
    cuenta_free(jbig2_de_prueba(buf, nA, NULL, 0, 64, 64, &t2));
    COMPROBAR(pico < (size_t)1 << 20, "A con cuota 64 KiB: pico %.1f MB", pico / 1048576.0);
    COMPROBAR(pedidos == 0, "A con cuota pequeña: quedan %zu bytes sin soltar", pedidos);

    /* B: símbolo 1x16 que avanza un píxel por cita; mil citas en una región 1024x16. */
    j2_mem = CUOTA;
    size_t nB = de_hex2(hexB, buf);
    int64_t t3 = ((int64_t)1 << 26) + (int64_t)256 * 1024 * 16;
    pedidos = pico = 0;
    uint8_t *B = jbig2_de_prueba(buf, nB, NULL, 0, 1024, 16, &t3);
    COMPROBAR(B != NULL, "B: no devuelve imagen");
    if (B) {
        COMPROBAR(negro(B, 1024, 0, 0), "B: la columna 0 no es negra (ninguna cita se dibujó)");
        COMPROBAR(negro(B, 1024, 999, 0), "B: la columna 999 no es negra: la cita 1000 no se leyó");
        COMPROBAR(!negro(B, 1024, 1000, 0), "B: la columna 1000 es negra: hay más de mil citas");
    }
    cuenta_free(B);
    COMPROBAR(pedidos == 0, "B: quedan %zu bytes sin soltar", pedidos);
    return resultado("jbig2_hostil");
}
