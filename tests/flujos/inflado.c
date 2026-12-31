/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del inflado propio (Kripta Studios): src/flujos/kripta_inflado.c frente a la zlib del sistema, llamada a llamada. En cada
 * una tienen que coincidir el código devuelto, los bytes dados y, si no es un error, la entrada gastada y los bits que
 * quedan. Flujos zlib y crudos, de todos los niveles y estrategias, y bloques dinámicos con longitudes de código al azar
 * (sin completar, con códigos de más, vacíos y de 15 bits); enteros, cortados en cada byte y con bytes cambiados; con la
 * entrada y la salida en trozos de muchos tamaños, con Z_NO_FLUSH y Z_BLOCK, con diccionario y empezando a mitad de un
 * byte. Lo que el inflado escribe de más no puede salirse de avail_out. Y un flujo de bloques dinámicos vacíos, que solo
 * obliga a hacer tablas, no cuesta mucho más que con zlib. Sale con 0 si todo va bien. */
#include <time.h>

#include "prueba.h"
#include "kripta_profile.h"

#ifndef KRIPTA_INFLADO
int main(void) { return resultado("inflado (no se usa en esta plataforma)"); }
#else
#include "flujos/kripta_inflado.h"

static uint64_t semilla = 0x9E3779B97F4A7C15u;
static uint32_t azar(uint32_t n) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 7;
    semilla ^= semilla << 17;
    return (uint32_t)((semilla >> 24) % n);
}

typedef struct modo {
    bool crudo;
    uint32_t ent, sal;      /* tamaño de los trozos; 0: al azar en cada llamada */
    int bloque;             /* 0, Z_NO_FLUSH; 1, Z_BLOCK; 2, mezclados */
    unsigned bits, valor;   /* bits por delante (inflatePrime) */
    const uint8_t *dic;
    unsigned ldic;
} modo;

static uint8_t *sal_a, *sal_b;
static size_t cap_sal;
static uint64_t llamadas, errores_vistos, enteros;

static uint32_t trozo(uint32_t t, uint32_t max) {
    if (t) return t;
    switch (azar(4)) {
    case 0: return azar(4);
    case 1: return azar(40);
    case 2: return 250 + azar(100);
    default: return azar(max);
    }
}

/* Las dos a la vez, hasta el final, un error o que ninguna avance. La entrada y la salida van en búferes a medida, para que
 * ASan vea cualquier acceso de más. */
static bool iguales(const uint8_t *src, size_t n, const modo *m, const char *que) {
    z_stream a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    const int w = m->crudo ? -15 : 15;
    if (inflateInit2(&a, w) != Z_OK || bp_inflateInit2(&b, w) != Z_OK) exit(2);
    if (m->bits) {
        if (inflatePrime(&a, (int)m->bits, (int)m->valor) != bp_inflatePrime(&b, (int)m->bits, (int)m->valor)) fallos++;
    }
    if (m->ldic && inflateSetDictionary(&a, m->dic, m->ldic) != bp_inflateSetDict(&b, m->dic, m->ldic)) fallos++;
    size_t in = 0, total = 0;
    int quieto = 0, vueltas = 0;
    bool bien = true;
    uint8_t *copia = NULL;
    while (bien && quieto < 3 && vueltas++ < 6000) {
        if (a.avail_in == 0 && in < n) {
            size_t k = trozo(m->ent, 3000);
            if (k > n - in) k = n - in;
            free(copia);
            copia = (uint8_t *)malloc(k ? k : 1);
            memcpy(copia, src + in, k);
            a.next_in = b.next_in = copia;
            a.avail_in = b.avail_in = (uInt)k;
            in += k;
        }
        size_t c = trozo(m->sal, 70000);
        if (c > cap_sal) c = cap_sal;
        uint8_t *const pa = sal_a + cap_sal - c, *const pb = sal_b + cap_sal - c; /* acaban donde acaba el búfer */
        a.next_out = pa;
        b.next_out = pb;
        a.avail_out = b.avail_out = (uInt)c;
        const int f = m->bloque == 1 || (m->bloque == 2 && azar(2)) ? Z_BLOCK : Z_NO_FLUSH;
        const uInt antes = a.avail_in;
        const int ra = inflate(&a, f), rb = bp_inflate(&b, f);
        const size_t da = c - a.avail_out;
        llamadas++;
        const bool error = ra != Z_OK && ra != Z_BUF_ERROR && ra != Z_STREAM_END;
        if (ra != rb || a.avail_out != b.avail_out || memcmp(pa, pb, da) != 0 || b.next_out != pb + da ||
            (!error && (a.avail_in != b.avail_in || a.next_in != b.next_in || (a.data_type & 0xFF) != (b.data_type & 0xFF)))) {
            COMPROBAR(false, "%s (n %zu, trozos %u/%u, crudo %d, bloque %d): %d y %d, dados %zu y %zu, quedan %u y %u, "
                      "data_type %d y %d, tras %zu bytes", que, n, m->ent, m->sal, m->crudo, m->bloque, ra, rb, da,
                      c - b.avail_out, a.avail_in, b.avail_in, a.data_type, b.data_type, total);
            bien = false;
        }
        total += da;
        errores_vistos += error;
        enteros += ra == Z_STREAM_END;
        if (error || ra == Z_STREAM_END) {
            /* Después, las dos siguen diciendo lo mismo. */
            if (inflate(&a, f) != bp_inflate(&b, f)) {
                COMPROBAR(false, "%s: distinto al repetir tras %d", que, ra);
                bien = false;
            }
            break;
        }
        quieto = da == 0 && a.avail_in == antes && (in == n || antes > 0) ? quieto + 1 : 0;
    }
    inflateEnd(&a);
    bp_inflateEnd(&b);
    free(copia);
    return bien;
}

/* ==================== Flujos ==================== */

enum { CLASES = 8 };
static void datos(uint8_t *p, size_t n, int clase) {
    static const char *const pal[] = {" 0 0 m ", " l\n", "0.125 ", " re f ", " rg ", "12.5 ", " c\n", "BT /F1 "};
    for (size_t i = 0; i < n;) {
        switch (clase) {
        case 0: p[i++] = (uint8_t)azar(256); break;
        case 1: p[i++] = 0; break;
        case 2: p[i++] = (uint8_t)("0123456789. \n"[azar(13)]); break;
        case 3:
            for (const char *q = pal[azar(8)]; *q && i < n;) p[i++] = (uint8_t)*q++;
            break;
        case 4: { /* repeticiones de todas las distancias */
            const size_t d = i ? 1 + azar(i < 32768 ? (uint32_t)i : 32768u) : 0;
            for (size_t k = 3 + azar(400); k-- && i < n; i++) p[i] = d ? p[i - d] : (uint8_t)azar(256);
            if (i < n) p[i++] = (uint8_t)azar(256);
            break;
        }
        case 5: { /* periodos cortos */
            const size_t d = 1 + azar(20);
            for (size_t k = 1 + azar(600); k-- && i < n; i++) p[i] = i >= d && k % 97 ? p[i - d] : (uint8_t)azar(256);
            break;
        }
        case 6: /* casi todo literales de 7 u 8 bits: los bloques van sin tabla de pares */
            p[i++] = (uint8_t)azar(180);
            if (i > 40 && azar(60) == 0)
                for (size_t k = 3 + azar(9); k-- && i < n; i++) p[i] = p[i - 37];
            break;
        default: { /* símbolos muy desiguales: códigos largos */
            uint32_t v = 0;
            while (v < 200 && azar(3)) v++;
            p[i++] = (uint8_t)(v * 7u);
        }
        }
    }
}

static size_t comprimir(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, int nivel, int estr, bool crudo, int mem,
                        const uint8_t *dic, unsigned ldic, size_t vaciar) {
    z_stream z;
    memset(&z, 0, sizeof(z));
    if (deflateInit2(&z, nivel, Z_DEFLATED, crudo ? -15 : 15, mem, estr) != Z_OK) exit(2);
    if (ldic) deflateSetDictionary(&z, dic, ldic);
    z.next_out = dst;
    z.avail_out = (uInt)cap;
    z.next_in = (Bytef *)(uintptr_t)src;
    for (size_t i = 0; vaciar && i + vaciar < n; i += vaciar) {
        z.avail_in = (uInt)vaciar;
        deflate(&z, azar(2) ? Z_SYNC_FLUSH : Z_PARTIAL_FLUSH);
    }
    z.avail_in = (uInt)(n - (size_t)(z.next_in - src));
    if (deflate(&z, Z_FINISH) != Z_STREAM_END) exit(2);
    deflateEnd(&z);
    return cap - z.avail_out;
}

typedef struct bits { uint8_t *p; size_t n; } bits; /* n, en bits; p empieza a cero */
static void pon(bits *b, uint32_t v, unsigned k) {
    for (; k--; v >>= 1, b->n++) b->p[b->n >> 3] |= (uint8_t)((v & 1u) << (b->n & 7u));
}

/* Longitudes de un código de n símbolos de hasta max bits: casi siempre completo, si no al azar. */
static void longitudes(uint8_t *l, unsigned n, unsigned max) {
    memset(l, 0, n);
    if (n < 2 || azar(8) == 0) {
        for (unsigned i = azar(4); i--;) l[azar(n)] = (uint8_t)(1 + azar(max));
        return;
    }
    /* Parte hojas de un árbol: siempre completo. */
    uint8_t h[288] = {1, 1};
    unsigned m = 2;
    const unsigned quiero = 2 + azar(n - 1); /* de 2 a n */
    for (unsigned g = 0; m < quiero && g < 4000; g++) {
        const unsigned i = azar(3) ? m - 1 : azar(m);
        if (h[i] >= max) continue;
        h[i]++;
        h[m] = h[i];
        m++;
    }
    for (unsigned i = 0; i < m; i++) {
        unsigned s = azar(n);
        while (l[s]) s = (s + 1) % n;
        l[s] = h[i];
    }
}

/* Un bloque dinámico de longitudes al azar, seguido de bits al azar. */
static size_t bloque_al_azar(uint8_t *p, size_t cap, bool crudo) {
    memset(p, 0, cap);
    bits b = {p, 0};
    if (!crudo) pon(&b, 0x9C78u, 16);
    static const uint8_t orden[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const unsigned nl = 257 + azar(azar(20) ? 30 : 32), nd = 1 + azar(azar(20) ? 30 : 32);
    uint8_t l[320];
    longitudes(l, nl, 15);
    if (azar(16) && l[256] == 0) {
        unsigned k = 0;
        while (k < nl - 1 && l[k] == 0) k++;
        l[256] = l[k];
        if (k != 256) l[k] = 0;
    }
    longitudes(l + nl, nd, 15);
    pon(&b, azar(4) == 0, 1);
    pon(&b, 2, 2);
    pon(&b, nl - 257, 5);
    pon(&b, nd - 1, 5);
    pon(&b, 15, 4);
    /* Código de las longitudes: 0 a 15 con 4 bits (completo), o 13 de 4 y 6 de 5; a veces, uno roto. */
    const bool rep = azar(2);
    uint8_t lc[19];
    for (unsigned i = 0; i < 19; i++) lc[i] = rep ? (i < 13 ? 4 : 5) : (i < 16 ? 4 : 0);
    if (azar(16) == 0) lc[azar(19)] = (uint8_t)azar(8);
    for (unsigned i = 0; i < 19; i++) pon(&b, lc[orden[i]], 3);
    unsigned sig[9] = {0}, num[9] = {0}, cod[19];
    for (unsigned i = 0; i < 19; i++) num[lc[i]]++;
    num[0] = 0;
    for (unsigned k = 1, c = 0; k < 9; k++) sig[k] = c = (c + num[k - 1]) * 2;
    for (unsigned i = 0; i < 19; i++) cod[i] = lc[i] ? sig[lc[i]]++ : 0;
#define SIMB(s) for (unsigned k_ = lc[s]; k_--;) pon(&b, cod[s] >> k_ & 1u, 1)
    if (rep && azar(12) == 0) { /* repetir la longitud anterior cuando no la hay */
        SIMB(16);
        pon(&b, azar(4), 2);
    }
    for (unsigned i = 0; i < nl + nd;) {
        unsigned r = 1;
        while (i + r < nl + nd && l[i + r] == l[i]) r++;
        /* La última repetición, a veces, se pasa en una del final. */
        const unsigned pasa = i + r == nl + nd && azar(4) == 0;
        if (rep && l[i] == 0 && r >= 11) {
            if (r > 137) r = 137;
            SIMB(18);
            pon(&b, r + (pasa && i + r == nl + nd) - 11, 7);
        } else if (rep && l[i] == 0 && r >= 3) {
            SIMB(17);
            pon(&b, r + (pasa && r < 10) - 3, 3);
        } else if (rep && i && l[i] == l[i - 1] && r >= 3) {
            if (r > 5) r = 5;
            SIMB(16);
            pon(&b, r + (pasa && i + r == nl + nd) - 3, 2);
        } else {
            SIMB(l[i]);
            r = 1;
        }
        i += r;
    }
#undef SIMB
    while (b.n < cap * 8 - 32) pon(&b, azar(65536), 16);
    return b.n >> 3;
}

/* CPU, la menor de siete veces, de inflar 80000 bloques dinámicos vacíos: cuatro de 90 bits, que se repiten. */
static double vacios(uint8_t *c, bool propio) {
    static const uint8_t cuatro[45] = {
        0x04, 0xc0, 0x81, 0, 0, 0, 0, 0, 0x90, 0xff, 0x6b, 0x10, 0, 0x07, 0x02, 0, 0, 0, 0, 0x40, 0xfe, 0xaf, 0x41,
        0, 0x1c, 0x08, 0, 0, 0, 0, 0, 0xf9, 0xbf, 0x06, 0x01, 0x70, 0x20, 0, 0, 0, 0, 0, 0xe4, 0xff, 0x1a};
    enum { GRUPOS = 20000 };
    for (int i = 0; i < GRUPOS; i++) memcpy(c + 45 * i, cuatro, 45);
    double menor = 1e9;
    for (int v = 0; v < 7; v++) {
        z_stream z;
        memset(&z, 0, sizeof(z));
        if ((propio ? bp_inflateInit2(&z, -15) : inflateInit2(&z, -15)) != Z_OK) exit(2);
        uint8_t nada[400];
        z.next_in = c;
        z.avail_in = 45 * GRUPOS;
        z.next_out = nada;
        z.avail_out = sizeof(nada);
        const clock_t t0 = clock();
        const int ret = propio ? bp_inflate(&z, Z_NO_FLUSH) : inflate(&z, Z_NO_FLUSH);
        const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
        COMPROBAR(ret == Z_OK && z.avail_in == 0 && z.avail_out == sizeof(nada), "vacíos: %d, quedan %u", ret, z.avail_in);
        if (t < menor) menor = t;
        propio ? bp_inflateEnd(&z) : inflateEnd(&z);
    }
    return menor;
}

/* ==================== Casos ==================== */

static const uint32_t tr_ent[] = {0, 1, 7, 100, 4096, 1u << 24}, tr_sal[] = {0, 1, 257, 300, 1000, 4096, 65536, 1u << 24};
#define N_DE(t) (sizeof(t) / sizeof((t)[0]))

static modo un_modo(bool crudo) {
    modo m = {.crudo = crudo, .ent = tr_ent[azar(N_DE(tr_ent))], .sal = tr_sal[azar(N_DE(tr_sal))], .bloque = (int)azar(3)};
    return m;
}

int main(int argc, char **argv) {
    const unsigned veces = argc > 1 ? (unsigned)atoi(argv[1]) : 1u;
    if (argc > 2) semilla ^= (uint64_t)atoll(argv[2]) * 0x2545F4914F6CDD1Du;
    cap_sal = (size_t)1 << 20;
    sal_a = (uint8_t *)malloc(cap_sal);
    sal_b = (uint8_t *)malloc(cap_sal);
    const size_t cap = (size_t)1 << 20;
    uint8_t *d = (uint8_t *)malloc(cap), *c = (uint8_t *)malloc(cap + 65536), *r = (uint8_t *)malloc(cap + 65536);
    if (!sal_a || !sal_b || !d || !c || !r) return 2;
    static const int niveles[] = {0, 1, 6, 9}, estrs[] = {Z_DEFAULT_STRATEGY, Z_FIXED, Z_HUFFMAN_ONLY, Z_RLE};

    /* Válidos y grandes, con todos los tamaños de trozo. */
    for (int k = 0; k < CLASES && fallos < 10; k++)
        for (unsigned q = 0; q < N_DE(niveles) * N_DE(estrs) && fallos < 10; q++) {
            const bool crudo = azar(2);
            const size_t n = 1 + azar(300000);
            datos(d, n, k);
            const size_t z = comprimir(c, cap, d, n, niveles[q % 4], estrs[q / 4], crudo, 1 + (int)azar(9), NULL, 0,
                                       azar(3) ? 0 : 1 + azar(20000));
            for (unsigned i = 0; i < N_DE(tr_ent); i++) {
                modo m = {.crudo = crudo, .ent = tr_ent[i], .sal = tr_sal[azar(N_DE(tr_sal))], .bloque = (int)azar(3)};
                iguales(c, z, &m, "válido");
                m.sal = tr_sal[N_DE(tr_sal) - 1 - azar(3)];
                iguales(c, z, &m, "válido");
            }
        }
    /* Pequeños: cortados en cada byte, y con un byte cambiado en cada sitio. */
    for (unsigned v = 0; v < 2 * CLASES * veces && fallos < 10; v++) {
        const bool crudo = azar(3) == 0;
        const size_t n = 1 + azar(v % 2 ? 1500 : 12000);
        datos(d, n, (int)(v % CLASES));
        const size_t z = comprimir(c, cap, d, n, niveles[azar(4)], estrs[azar(4)], crudo, 1 + (int)azar(9), NULL, 0,
                                   azar(2) ? 0 : 1 + azar(3000));
        const size_t paso = z / 2000 + 1;
        for (size_t i = 0; i <= z && fallos < 10; i += i < 600 || i + 600 > z ? 1 : paso) {
            modo m = un_modo(crudo);
            if (m.sal == 1 && azar(16)) m.sal = 1u << 24;
            if (m.ent == 1 && azar(16)) m.ent = 1u << 24;
            iguales(c, i, &m, "cortado");
            if (i == z) break;
            const uint8_t era = c[i];
            c[i] ^= (uint8_t)(azar(2) ? 1u << azar(8) : 1u + azar(255));
            iguales(c, z, &m, "cambiado");
            c[i] = era;
        }
    }
    /* Bloques dinámicos al azar y ruido. */
    for (unsigned v = 0; v < 20000 * veces && fallos < 10; v++) {
        const bool crudo = azar(2);
        size_t z = bloque_al_azar(c, 400 + azar(1500), crudo);
        if (v % 16 == 0) datos(c, z = 40, 0);
        modo m = un_modo(crudo);
        iguales(c, z, &m, "bloque al azar");
    }
    /* A mitad de byte y con diccionario, como empieza un tramo de bp_par_flate.c. */
    for (unsigned v = 0; v < 300 * veces && fallos < 10; v++) {
        const size_t n = 1 + azar(60000);
        const unsigned ldic = azar(4) ? 1 + azar(40000) : 0, k = azar(8);
        datos(d, n + ldic, (int)azar(CLASES));
        const size_t z = comprimir(c, cap, d + ldic, n, 6, Z_DEFAULT_STRATEGY, true, 8, d, ldic, 0);
        memset(r, 0, z + 2);
        for (size_t i = 0; i < z; i++) {
            r[i] |= (uint8_t)(c[i] << k);
            r[i + 1] = (uint8_t)(c[i] >> (8 - k));
        }
        modo m = un_modo(true);
        m.dic = d;
        m.ldic = azar(4) ? ldic : ldic / 2; /* con la mitad, distancias que no llegan */
        if (k) {
            m.bits = 8 - k;
            m.valor = r[0] >> k;
        }
        iguales(r + (k ? 1 : 0), z + 1 - (k ? 1 : 0), &m, "a mitad de byte");
    }
    /* Cabeceras zlib: todas. */
    for (unsigned v = 0; v < 65536 && fallos < 10; v++) {
        const uint8_t h[12] = {(uint8_t)v, (uint8_t)(v >> 8), 3, 0, 0, 0, 0, 1};
        const modo m = {.crudo = false, .ent = 1u + (v & 15u), .sal = 100, .bloque = 0};
        iguales(h, 8 - (v >> 4 & 7u) * (v % 5 == 0), &m, "cabecera");
    }
    printf("%llu llamadas, %llu flujos con error, %llu enteros\n", (unsigned long long)llamadas,
           (unsigned long long)errores_vistos, (unsigned long long)enteros);
    COMPROBAR(errores_vistos > 1000 && enteros > 300, "la prueba no ha llegado a los casos que quiere");
    const double con_zlib = vacios(c, false), propio = vacios(c, true);
    printf("bloques vacíos: %.1f ms, y %.1f con zlib\n", 1e3 * propio, 1e3 * con_zlib);
#if SEGUN_SANEADOR(1, 0, 0) && defined(__OPTIMIZE__) /* con un saneador, la zlib del sistema no va instrumentada */
    COMPROBAR(propio <= 4 * con_zlib, "bloques vacíos: %.1f ms, y %.1f con zlib", 1e3 * propio, 1e3 * con_zlib);
#endif
    free(sal_a);
    free(sal_b);
    free(d);
    free(c);
    free(r);
    return resultado("inflado");
}
#endif
