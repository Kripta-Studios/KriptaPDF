/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las fichas de la tubería Deflate (Kripta Studios): una zona separada en símbolos y aplicada en bytes con la
 * ventana real da lo mismo que con marcadores de 16 bits resueltos después, y para en el mismo bit y por lo mismo.
 *  - zona a zona, desde cada comienzo de bloque: con bloques dinámicos, fijos y almacenados, copias a todas las distancias,
 *    tiradas largas de literales, la entrada cargada a medias y bits cambiados;
 *  - el flujo entero por la tubería, con 2, 5 y 8 hilos: entero, cortado y dañado. Lo que se entrega de uno completo es lo
 *    que da zlib. Sale con 0 si todo va bien. */
#include <unistd.h>
#include <zlib.h>

#include "prueba.h"
#include "kripta_profile.h"

/* La capa solo existe en las plataformas que tienen la tubería. */
#if defined(KRIPTA_G60)
static int64_t leer_fd(int fd, void *d, size_t n, uint64_t pos) { return pread(fd, d, n, (off_t)pos); }
#define G60_PREAD(fd, dst, n, off) leer_fd((fd), (dst), (n), (off))
#include "sistema/kripta_prioridad.h"
#include "flujos/kripta_deflate_tuberia.inc"

enum { N = 3 << 20, TOPE_ZONA = 1 << 20 };

static uint32_t semilla;
static uint32_t azar(uint32_t n) {
    semilla = semilla * 1664525u + 1013904223u;
    return (uint32_t)(((uint64_t)semilla * n) >> 32);
}

/* clase 0, números y operadores; 1, ruido; 2, repeticiones a cualquier distancia; 3, de todo por tramos. */
static void datos(uint8_t *x, int clase) {
    for (size_t i = 0; i < N;) {
        const int q = clase == 3 ? (int)azar(3) : clase;
        size_t n = 1 + azar(q == 1 ? 3000 : 60);
        if (n > N - i) n = N - i;
        if (q == 0) {
            char t[24];
            const int k = snprintf(t, sizeof(t), "%u.%u %s", azar(1000), azar(100), azar(4) ? "" : "l\n");
            for (int j = 0; j < k && i < N; j++) x[i++] = (uint8_t)t[j];
            continue;
        }
        const size_t d = 1 + azar(azar(3) ? G60_VENT : 20);
        for (size_t j = 0; j < n; j++, i++) x[i] = q == 1 || i < d ? (uint8_t)azar(256) : x[i - d];
    }
}

static size_t comprimir(const uint8_t *x, uint8_t *z, size_t cap, int nivel, int estrategia, int memoria) {
    z_stream q = {0};
    if (deflateInit2(&q, nivel, Z_DEFLATED, 15, memoria, estrategia) != Z_OK) exit(2);
    q.next_in = (Bytef *)(uintptr_t)x;
    q.avail_in = N;
    q.next_out = z;
    q.avail_out = (uInt)cap;
    if (deflate(&q, Z_FINISH) != Z_STREAM_END) exit(2);
    const size_t n = q.total_out;
    deflateEnd(&q);
    return n;
}

/* ---- zona a zona */

typedef struct banco {
    g60_inf *a, *b;
    uint16_t *d16;
    uint8_t *de16, *de8, *tabla, *vent;
    g60_fichas f;
} banco;

static void zona(banco *k, const uint8_t *z, size_t nz, uint64_t bit, int bloques, const char *caso) {
    g60_inf *par[2] = {k->a, k->b};
    for (int i = 0; i < 2; i++) {
        memset(par[i], 0, offsetof(g60_inf, lit));
        par[i]->saltar = 1;
        g60_situar(par[i], z, nz, 0, bit, 0);
    }
    uint16_t *o = k->d16 + G60_VENT;
    k->f.nt = k->f.nl = k->f.sueltos = k->f.sal = 0;
    int ra = G60_R_BLOQUE, rb = G60_R_BLOQUE;
    for (int i = 0; i < bloques && ra == G60_R_BLOQUE; i++) ra = g60_nucleo16(k->a, &o, k->d16 + G60_VENT + TOPE_ZONA, k->d16, 0);
    for (int i = 0; i < bloques && rb == G60_R_BLOQUE; i++) {
        while ((rb = g60_leer_fichas(k->b, &k->f, TOPE_ZONA)) == G60_R_LLENO && k->f.sal < TOPE_ZONA) {
            if (!g60_crecer_fichas(&k->f, k->f.cap + k->f.cap / 2)) exit(2);
        }
    }
    g60_fichas_soltar(&k->f);
    const size_t n = (size_t)(o - (k->d16 + G60_VENT)), m = n < k->f.sal ? n : k->f.sal;
    if (ra != G60_R_LLENO || rb != G60_R_LLENO) { /* llenos, cada uno para cerca del tope */
        COMPROBAR(ra == rb && n == k->f.sal, "%s, bit %llu: acaba con %d y %zu bytes, y con fichas, con %d y %zu", caso,
                  (unsigned long long)bit, ra, n, rb, k->f.sal);
        COMPROBAR(ra == G60_R_ERR || g60_posicion(k->a) == g60_posicion(k->b), "%s, bit %llu: paran en bits distintos", caso,
                  (unsigned long long)bit);
    }
    g63_resolver(k->d16 + G60_VENT, k->tabla, k->de16, m);
    memcpy(k->de8, k->vent, G60_VENT);
    g60_aplicar_fichas(&k->f, k->de8 + G60_VENT);
    COMPROBAR(memcmp(k->de16, k->de8 + G60_VENT, m) == 0, "%s, bit %llu: los bytes no son los mismos", caso,
              (unsigned long long)bit);
}

static void zonas(banco *k, uint8_t *z, size_t nz, const char *caso) {
    uint64_t comienzo[64] = {16};
    int n = 1;
    memset(k->a, 0, offsetof(g60_inf, lit));
    k->a->saltar = 1;
    g60_situar(k->a, z, nz, 0, 16, 0);
    for (;;) {
        uint16_t *o = k->d16 + G60_VENT;
        const int r = g60_nucleo16(k->a, &o, k->d16 + G60_VENT + TOPE_ZONA, k->d16, 0);
        if (r != G60_R_BLOQUE && r != G60_R_LLENO) break;
        if (r == G60_R_BLOQUE) comienzo[n < 64 ? n++ : 1 + (int)azar(63)] = g60_posicion(k->a);
    }
    for (int i = 0; i < n; i++) {
        zona(k, z, nz, comienzo[i], 1 + (int)azar(4), caso);
        const size_t p = (size_t)(comienzo[i] / 8) + azar(20000), q = p < nz ? p : nz - 1;
        const uint8_t antes = z[q];
        z[q] ^= (uint8_t)(1u << azar(8));
        zona(k, z, nz, comienzo[i], 1 + (int)azar(4), caso);
        z[q] = antes;
    }
}

/* ---- el flujo entero */

typedef struct destino {
    uint8_t *d;
    _Atomic size_t n;
} destino;

static int recibir(void *c, int hilo, uint64_t pos, const uint8_t *p, size_t n) {
    destino *s = (destino *)c;
    (void)hilo;
    if (pos + n > N) return -1;
    memcpy(s->d + pos, p, n);
    s->n += n;
    return 0;
}

static void flujo(const uint8_t *x, const uint8_t *z, size_t nz, uint8_t *sal, bool entero, const char *caso) {
    static const int hilos[] = {2, 5, 8};
    for (int h = 0; h < 3; h++) {
        int rc[2];
        for (int f = 0; f < 2; f++) {
            destino s = {.d = sal};
            uint64_t total = 0;
            const g60_cfg cfg = {.fd = -1, .src = z, .len = (int64_t)nz, .hilos = hilos[h], .zona = 32768, .fichas = f,
                                 .mapa8 = recibir, .ctx = &s};
            memset(sal, 0, N);
            rc[f] = g60_flujo(&cfg, &total);
            if (entero) {
                COMPROBAR(rc[f] == 0 && total == N && s.n == N && memcmp(sal, x, N) == 0,
                          "%s, %d hilos, fichas %d: el flujo no sale igual (%d, %llu bytes)", caso, hilos[h], f, rc[f],
                          (unsigned long long)total);
            }
        }
        COMPROBAR(rc[0] == rc[1], "%s, %d hilos: acaba con %d, y con fichas, con %d", caso, hilos[h], rc[0], rc[1]);
    }
}

int main(void) {
    static const struct { const char *nombre; int clase, nivel, estrategia, memoria; } casos[] = {
        {"números", 0, 6, Z_DEFAULT_STRATEGY, 8},   {"números, nivel 9", 0, 9, Z_DEFAULT_STRATEGY, 9},
        {"ruido", 1, 6, Z_DEFAULT_STRATEGY, 8},     {"repeticiones", 2, 6, Z_DEFAULT_STRATEGY, 4},
        {"de todo", 3, 1, Z_DEFAULT_STRATEGY, 6},   {"códigos fijos", 3, 6, Z_FIXED, 6},
        {"solo literales", 0, 6, Z_HUFFMAN_ONLY, 8}, {"almacenado", 3, 0, Z_DEFAULT_STRATEGY, 8},
    };
    const size_t cap = 2 * (size_t)N + 65536;
    uint8_t *x = (uint8_t *)malloc(N), *z = (uint8_t *)malloc(cap), *sal = (uint8_t *)malloc(N);
    banco k = {.a = (g60_inf *)malloc(sizeof(g60_inf)), .b = (g60_inf *)malloc(sizeof(g60_inf)),
               .d16 = (uint16_t *)malloc((G60_VENT + TOPE_ZONA + G60_HOLGURA) * sizeof(uint16_t)),
               .de16 = (uint8_t *)malloc(TOPE_ZONA + G60_HOLGURA),
               .de8 = (uint8_t *)malloc(G60_VENT + TOPE_ZONA + 2 * G60_HOLGURA),
               .tabla = (uint8_t *)calloc(65536, 1), .vent = (uint8_t *)malloc(G60_VENT)};
    if (!x || !z || !sal || !k.a || !k.b || !k.d16 || !k.de16 || !k.de8 || !k.tabla || !k.vent) return 2;
    if (!g60_crecer_fichas(&k.f, 1000)) return 2;
    for (unsigned i = 0; i < 256; i++) k.tabla[i] = (uint8_t)i;
    for (unsigned i = 0; i < G60_VENT; i++) {
        k.d16[i] = (uint16_t)(0x8000u + i);
        k.vent[i] = k.tabla[0x8000u + i] = (uint8_t)azar(256);
    }
    for (size_t i = 0; i < sizeof(casos) / sizeof(casos[0]); i++) {
        semilla = 7u + (uint32_t)i;
        datos(x, casos[i].clase);
        const size_t nz = comprimir(x, z, cap - G60_RELLENO, casos[i].nivel, casos[i].estrategia, casos[i].memoria);
        memset(z + nz, 0, G60_RELLENO);
        zonas(&k, z, nz, casos[i].nombre);
        flujo(x, z, nz, sal, true, casos[i].nombre);
        flujo(x, z, nz * 3 / 5, sal, false, casos[i].nombre);
        z[nz / 2] ^= 0x24;
        flujo(x, z, nz, sal, false, casos[i].nombre);
    }
    g60_fichas_liberar(&k.f);
    free(k.a);
    free(k.b);
    free(k.d16);
    free(k.de16);
    free(k.de8);
    free(k.tabla);
    free(k.vent);
    free(x);
    free(z);
    free(sal);
    return resultado("fichas");
}
#else
int main(void) { return resultado("fichas"); }
#endif
