/* SPDX-License-Identifier: AGPL-3.0-only */
/* Inflado por trozos con el contrato de zlib 1.3 (kripta_inflado.h). Kripta Studios, 2026-12-24.
 *
 * Dos partes que comparten estado y tablas:
 *   - inf_rapido, con entrada y salida de sobra: reserva de 64 bits que se rellena sin saltos y tablas cuyas entradas
 *     llevan ya la base y los bits de más. La forma de las tablas y del bucle es la de libdeflate (MIT, third_party/).
 *   - bp_inflate, símbolo a símbolo, en los bordes: pide los bytes de uno en uno y se para donde se para zlib, con los
 *     mismos estados y en el mismo orden de comprobaciones (RFC 1950 y 1951). */
#include "kripta_profile.h"
#ifdef KRIPTA_INFLADO
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "kripta_inflado.h"
#ifdef KRIPTA_K7
#include <libdeflate.h>
#define INF_ADLER(a, p, n) libdeflate_adler32((a), (p), (n))
#else
#define INF_ADLER(a, p, n) (uint32_t)adler32_z((a), (p), (n))
#endif

#define INF_VENT 32768u
#define INF_BITS_L 11
#define INF_BITS_D 8
#define INF_BITS_C 7
/* Lo más que ocupan las tablas con sus subtablas: 288 símbolos y 11 bits, 32 y 8, 19 y 7 (códigos de 15, 15 y 7 bits). */
#define INF_TAM_L 2342
#define INF_TAM_D 402
#define INF_TAM_C 128

/* Entrada: bits 0-7, los que gasta (código y de más); 8-11, los del código; 16-30, literal, base de la longitud o de la
 * distancia, o comienzo de la subtabla (que lleva en 8-11 los bits con los que se entra en ella). */
#define INF_LIT 0x80000000u
#define INF_SUB 0x1000u
#define INF_FIN 0x2000u
#define INF_MAL 0x4000u
#define INF_RARO (INF_SUB | INF_FIN | INF_MAL)
#define INF_COD(e) (((e) >> 8) & 15u)
#define INF_VAL(e) (((e) >> 16) & 0x7FFFu)

/* TIPO0 es TIPO sin la parada de Z_BLOCK: al principio y al volver a entrar. */
enum { CABECERA, IDDIC, DIC, TIPO, TIPO0, GUARDADO, COPIA, TABLAS, LONGC, LONGS, SIMBOLO, EXTRAL, DIST, EXTRAD, REPITE,
       LITERAL, SUMA, HECHO, ROTO };

typedef struct inf_estado {
    int modo;
    bool envuelto, ultimo, con_dic;
    uint64_t res;            /* reserva: los bits leídos y sin gastar, el primero abajo */
    unsigned bits;
    uint32_t adler;
    unsigned largo, dist;    /* lo que falta de un bloque guardado o de una repetición, y su distancia */
    uint32_t entrada;        /* la del símbolo a medias, para sus bits de más */
    unsigned nlen, ndist, ncod, van;
    unsigned hay, sig;       /* ventana circular: bytes válidos y dónde va el siguiente */
    const uint32_t *tl, *td;
    const uint64_t *tp;      /* NULL: el bloque va sin ella */
    unsigned falta;          /* bytes que ha de gastar aún el bloque para que compense hacer dp; 0: hecha o sin ella */
    uint16_t pri[289];       /* de inf_tabla, para hacerla */
    uint8_t lon[320];
    uint32_t dl[INF_TAM_L], dd[INF_TAM_D], dc[INF_TAM_C];
    uint64_t dp[1u << INF_BITS_L];
    uint8_t vent[INF_VENT];
} inf_estado;

/* ==================== Tablas ==================== */

#define L_(base, mas) ((uint32_t)(base) << 16 | (mas))
static const uint32_t inf_long[31] = {
    L_(3, 0), L_(4, 0), L_(5, 0), L_(6, 0), L_(7, 0), L_(8, 0), L_(9, 0), L_(10, 0), L_(11, 1), L_(13, 1), L_(15, 1),
    L_(17, 1), L_(19, 2), L_(23, 2), L_(27, 2), L_(31, 2), L_(35, 3), L_(43, 3), L_(51, 3), L_(59, 3), L_(67, 4),
    L_(83, 4), L_(99, 4), L_(115, 4), L_(131, 5), L_(163, 5), L_(195, 5), L_(227, 5), L_(258, 0), INF_MAL, INF_MAL
};
static const uint32_t inf_dist[32] = {
    L_(1, 0), L_(2, 0), L_(3, 0), L_(4, 0), L_(5, 1), L_(7, 1), L_(9, 2), L_(13, 2), L_(17, 3), L_(25, 3), L_(33, 4),
    L_(49, 4), L_(65, 5), L_(97, 5), L_(129, 6), L_(193, 6), L_(257, 7), L_(385, 7), L_(513, 8), L_(769, 8), L_(1025, 9),
    L_(1537, 9), L_(2049, 10), L_(3073, 10), L_(4097, 11), L_(6145, 11), L_(8193, 12), L_(12289, 12), L_(16385, 13),
    L_(24577, 13), INF_MAL, INF_MAL
};
#undef L_
static const uint8_t inf_orden[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

enum { T_COD, T_LIT, T_DIST };

static inline uint32_t inf_valor(int tipo, unsigned sim) {
    if (tipo == T_DIST) return inf_dist[sim];
    if (tipo == T_COD) return (uint32_t)sim << 16;
    return sim < 256u ? INF_LIT | (uint32_t)sim << 16 : sim == 256u ? INF_FIN : inf_long[sim - 257u];
}

/* Tabla de un código canónico; false si no vale. Como zlib: un código incompleto solo se admite, fuera de los de las
 * longitudes, si es uno de un bit; uno vacío se admite siempre y falla al usarlo.
 * Con pri, deja ahí, desde pri[1], la primera posición de cada código (o principio de código largo), y en pri[0], cuántas. */
static bool inf_tabla(uint32_t *t, const uint8_t *lon, unsigned n, unsigned tb, int tipo, uint16_t *pri) {
    unsigned num[16] = {0}, pos[16], max = 15;
    uint16_t orden[288], nada[290], *pr = pri ? pri + 1 : nada;
    for (unsigned i = 0; i < n; i++) num[lon[i]]++;
    while (max > 0 && num[max] == 0) max--;
    if (max == 0) {
        for (unsigned i = 0; i < 1u << tb; i++) t[i] = (tipo == T_COD ? 0u : INF_MAL) | 0x101u;
        return true;
    }
    int libre = 1;
    for (unsigned l = 1; l <= 15; l++) {
        libre = libre * 2 - (int)num[l];
        if (libre < 0) return false;
    }
    if (libre > 0 && (tipo == T_COD || max != 1)) return false;
    pos[1] = 0;
    for (unsigned l = 1; l < 15; l++) pos[l + 1] = pos[l] + num[l];
    for (unsigned i = 0; i < n; i++) if (lon[i]) orden[pos[lon[i]]++] = (uint16_t)i;
    if (libre > 0) {
        const uint32_t v = inf_valor(tipo, orden[0]);
        for (unsigned i = 0; i < 1u << tb; i += 2u) {
            t[i] = v + 0x101u;
            t[i + 1u] = INF_MAL | 0x101u;
        }
        pr[0] = 0;
        pr[1] = 1;
        if (pri) pri[0] = 2;
        return true;
    }
    /* cod: el código, con el primer bit abajo. La tabla se escribe para los códigos de l bits y se dobla al crecer l. */
    const uint16_t *s = orden;
    unsigned cod = 0, l = 1, quedan;
    while ((quedan = num[l]) == 0) l++;
    unsigned fin = 1u << l;
    while (l <= tb) {
        do {
            t[cod] = inf_valor(tipo, *s++) + (l << 8 | l);
            *pr++ = (uint16_t)cod;
            if (cod == fin - 1u) {
                if (pri) pri[0] = (uint16_t)(pr - pri - 1);
                for (; l < tb; l++, fin *= 2u) memcpy(t + fin, t, fin * sizeof(*t));
                return true;
            }
            const unsigned b = 1u << (31 - __builtin_clz(cod ^ (fin - 1u)));
            cod = (cod & (b - 1u)) | b;
        } while (--quedan);
        do {
            if (++l <= tb) {
                memcpy(t + fin, t, fin * sizeof(*t));
                fin *= 2u;
            }
        } while ((quedan = num[l]) == 0);
    }
    unsigned pref = ~0u, ini = 0;
    fin = 1u << tb;
    for (;;) {
        if ((cod & ((1u << tb) - 1u)) != pref) {
            pref = cod & ((1u << tb) - 1u);
            ini = fin;
            unsigned sb = l - tb, usado = quedan;
            while (usado < 1u << sb) {
                sb++;
                usado = usado * 2u + num[tb + sb];
            }
            fin = ini + (1u << sb);
            t[pref] = (uint32_t)ini << 16 | INF_SUB | sb << 8 | tb;
            *pr++ = (uint16_t)pref;
        }
        const uint32_t e = inf_valor(tipo, *s++) + ((l - tb) << 8 | (l - tb));
        for (unsigned i = ini + (cod >> tb); i < fin; i += 1u << (l - tb)) t[i] = e;
        const unsigned todo = (1u << l) - 1u;
        if (cod == todo) {
            if (pri) pri[0] = (uint16_t)(pr - pri - 1);
            return true;
        }
        const unsigned b = 1u << (31 - __builtin_clz(cod ^ todo));
        cod = (cod & (b - 1u)) | b;
        quedan--;
        while (quedan == 0) quedan = num[++l];
    }
}

/* Lo que dan los próximos INF_BITS_L bits cuando bastan: uno o dos literales, o una repetición entera menos los bits de más
 * de la distancia. Bits 0-7, los que gasta; 8-12, dónde empiezan esos bits de más; 15, literales; 16-24, cuántos bytes;
 * 32-46, base de la distancia (0 con literales); 48-63, los literales. 0: no bastan. La idea es la de
 * kripta_deflate_tuberia.inc (Quijote 2, MIT). */
#define INF_P_LIT 0x8000u

/* La tabla de pares no compensa si casi todo son literales y nunca caben dos en INF_BITS_L bits. */
static bool inf_conviene(const uint8_t *lon) {
    unsigned masa = 0, corto = 0;
    for (unsigned i = 0; i < 256; i++) {
        masa += (0x8000u >> lon[i]) & 0x7FFFu;
        corto |= lon[i] - 1u < INF_BITS_L / 2u;
    }
    return corto || masa < 0x6000u;
}

/* pri: las posiciones que da inf_tabla con tl. Se llena por primer símbolo: lo que añade el segundo depende solo de los
 * bits que quedan, y se calcula una vez para cada número de bits. */
static void inf_pares(uint64_t *t, const uint32_t *tl, const uint32_t *td, const uint16_t *pri) {
    const unsigned N = 1u << INF_BITS_L;
    uint64_t lit[1u << INF_BITS_L], rep[1u << INF_BITS_L]; /* con k bits por mirar, en [2^k, 2^(k + 1)) */
    for (unsigned k = 0; k < INF_BITS_L; k++)
        for (unsigned j = 0; j < 1u << k; j++) {
            const uint32_t y = tl[j], d = td[j & ((1u << INF_BITS_D) - 1u)];
            const uint64_t cy = INF_COD(y), cd = INF_COD(d);
            const uint64_t a = (uint64_t)INF_VAL(y) << 56 | 1u << 16 | cy << 8 | cy;
            const uint64_t b = (uint64_t)INF_VAL(d) << 32 | cd << 8 | (d & 0xFFu);
            lit[(1u << k) + j] = (y & INF_LIT) && cy <= k ? a : 0u;
            rep[(1u << k) + j] = !(d & INF_RARO) && cd <= k ? b : 0u;
        }
    lit[0] = rep[0] = 0;
    for (unsigned q = 1; q <= pri[0]; q++) {
        const unsigned i = pri[q];
        const uint32_t x = tl[i];
        const unsigned c = INF_COD(x), n = x & 0xFFu;
        if (x & INF_LIT) {
            const uint64_t uno = (uint64_t)INF_VAL(x) << 48 | 1u << 16 | INF_P_LIT | c << 8 | c;
            const uint64_t *const a = lit + (N >> c);
            for (unsigned j = 0; j < N >> c; j++) t[i + (j << c)] = uno + a[j];
        } else if (x & INF_SUB) {
            t[i] = 0;
        } else if ((x & INF_RARO) || n > INF_BITS_L) {
            for (unsigned j = i; j < N; j += 1u << c) t[j] = 0;
        } else {
            const uint64_t *const b = rep + (N >> n);
            for (unsigned v = 0; v < 1u << (n - c); v++) {
                const uint64_t uno = (uint64_t)(INF_VAL(x) + v) << 16 | n << 8 | n;
                for (unsigned j = 0; j < N >> n; j++) t[i + (v << c) + (j << n)] = b[j] ? uno + b[j] : 0u;
            }
        }
    }
}

/* ==================== Bucle rápido ==================== */

#define INF_ENTRA 23  /* hasta tres rellenos en una vuelta */
#define INF_SALE 300  /* tres literales, 258 bytes y los que se escriben de más */
#define INF_PRIMERO 1024u /* entrada de un bloque dinámico que va sin tabla de pares */

/* Los 8 bytes de p, el primero abajo (KRIPTA_KX es siempre little-endian). */
static inline uint64_t inf_lee64(const uint8_t *p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

/* Copia n bytes de d atrás cuando parte está en la ventana (d ya comprobada). */
static __attribute__((noinline)) uint8_t *inf_de_ventana(const inf_estado *e, uint8_t *out, size_t dados, size_t d,
                                                         size_t n) {
    size_t atras = d - dados, m = atras < n ? atras : n, p = (e->sig + INF_VENT - atras) & (INF_VENT - 1u);
    n -= m;
    while (m > 0) {
        const size_t k = m < INF_VENT - p ? m : INF_VENT - p;
        memcpy(out, e->vent + p, k);
        out += k;
        m -= k;
        p = 0;
    }
    for (const uint8_t *q = out - d; n > 0; n--) *out++ = *q++;
    return out;
}

/* Desde un símbolo nuevo hasta el fin del bloque (TIPO), un error (ROTO) o hasta que falte holgura (SIMBOLO). Con pares,
 * por la tabla tp; sin ella, símbolo a símbolo, hasta tres literales por relleno. */
static inline __attribute__((always_inline)) void inf_bucle(inf_estado *e, z_stream *s, const uint8_t *out_ini,
                                                            const bool pares) {
    const uint8_t *in = s->next_in, *const in_ini = in, *const in_tope = in + s->avail_in - INF_ENTRA;
    uint8_t *out = s->next_out, *const out_tope = out + s->avail_out - INF_SALE;
    const uint32_t *const tl = e->tl, *const td = e->td;
    const uint64_t *const tp = e->tp;
    static const uint8_t ceros[16] = {0};
    const size_t hay = e->hay;
    uint64_t r = e->res;
    uint32_t b = e->bits; /* solo valen los 8 bits de abajo */
    int modo = SIMBOLO;
#define RELLENA() (r |= inf_lee64(in) << (b & 63u), in += 7, in -= (b >> 3) & 7u, b |= 56u)
#define GASTA(x) (r >>= (x) & 63u, b -= (x))
#define MASC(n) (((uint64_t)1 << (n)) - 1u)
#define CON_EXTRA(x, r0) (INF_VAL(x) + (size_t)(((r0) & MASC((x) & 63u)) >> INF_COD(x)))
/* La consulta siguiente se adelanta al relleno: siempre quedan bits de sobra para ella. */
#define SIGUE() do { if (pares) p = tp[r & MASC(INF_BITS_L)]; else x = tl[r & MASC(INF_BITS_L)]; } while (0)
    uint64_t p = 0;
    uint32_t x = 0;
    RELLENA();
    SIGUE();
    do {
        RELLENA();
        size_t n, d;
        if (pares && __builtin_expect(p != 0, 1)) {
            /* Los literales son una repetición a distancia 0 de una fuente de ceros, con ellos encima: sin saltos. */
            const uint64_t r0 = r, p0 = p;
            GASTA((uint32_t)p0);
            SIGUE();
            n = p0 >> 16 & 0x1FFu;
            d = (p0 >> 32 & 0x7FFFu) + (size_t)((r0 & MASC(p0 & 63u)) >> (p0 >> 8 & 31u));
            const bool lit = p0 & INF_P_LIT;
            if (__builtin_expect(d <= (size_t)(out - out_ini), 1)) {
                const uint8_t *q = lit ? ceros : out - d;
                uint64_t v[2];
                memcpy(v, q, 16);
                v[0] |= lit ? p0 >> 48 : 0u;
                memcpy(out, v, 16);
                if (__builtin_expect(n <= (lit || d > 16u ? 16u : d), 1)) {
                    out += n;
                    continue;
                }
            }
        } else {
            if (pares) {
                x = tl[r & MASC(INF_BITS_L)];
            } else if (x & INF_LIT) {
                GASTA(x);
                *out++ = (uint8_t)(x >> 16);
                SIGUE();
                if (x & INF_LIT) {
                    GASTA(x);
                    *out++ = (uint8_t)(x >> 16);
                    SIGUE();
                    if (x & INF_LIT) {
                        GASTA(x);
                        *out++ = (uint8_t)(x >> 16);
                        SIGUE();
                        continue;
                    }
                }
            }
            if (x & INF_SUB) {
                GASTA(INF_BITS_L);
                x = tl[INF_VAL(x) + (r & MASC(INF_COD(x)))];
            }
            const uint64_t r0 = r;
            GASTA(x);
            if (x & INF_LIT) {
                *out++ = (uint8_t)(x >> 16);
                SIGUE();
                continue;
            }
            if (__builtin_expect(x & INF_RARO, 0)) {
                modo = x & INF_FIN ? TIPO : ROTO;
                break;
            }
            n = CON_EXTRA(x, r0);
            RELLENA();
            x = td[r & MASC(INF_BITS_D)];
            if (x & INF_SUB) {
                GASTA(INF_BITS_D);
                x = td[INF_VAL(x) + (r & MASC(INF_COD(x)))];
            }
            if (__builtin_expect(x & INF_MAL, 0)) {
                modo = ROTO;
                break;
            }
            d = CON_EXTRA(x, r);
            GASTA(x);
            SIGUE();
        }
        const size_t dados = (size_t)(out - out_ini);
        if (__builtin_expect(d > dados, 0)) {
            if (d - dados > hay) {
                modo = ROTO;
                break;
            }
            out = inf_de_ventana(e, out, dados, d, n);
            continue;
        }
        const uint8_t *q = out - d;
        uint8_t *const fin = out + n;
        if (d >= 16u) {
            do {
                memcpy(out, q, 16);
                out += 16;
                q += 16;
            } while (out < fin);
        } else if (d == 1u) {
            const uint8_t v = *q;
            do {
                memset(out, v, 16);
                out += 16;
            } while (out < fin);
        } else {
            const size_t paso = d < 8u ? d : 8u;
            do {
                const uint64_t v = inf_lee64(q); /* se pisan: con una copia por medio */
                memcpy(out, &v, 8);
                out += paso;
                q += paso;
            } while (out < fin);
        }
        out = fin;
    } while (in <= in_tope && out <= out_tope);
    /* Los bytes enteros que sobran en la reserva vuelven a la entrada. */
    b &= 0xFFu;
    size_t k = b >> 3;
    if (k > (size_t)(in - in_ini)) k = (size_t)(in - in_ini);
    in -= k;
    b -= (uint32_t)k * 8u;
    e->res = r & MASC(b);
    e->bits = b;
    e->modo = modo;
    s->avail_in -= (uInt)(in - in_ini);
    s->next_in = (Bytef *)(uintptr_t)in;
    s->avail_out -= (uInt)(out - s->next_out);
    s->next_out = out;
#undef RELLENA
#undef GASTA
#undef MASC
#undef CON_EXTRA
#undef SIGUE
}

static void inf_rapido(inf_estado *e, z_stream *s, const uint8_t *out_ini) {
    if (e->tp) inf_bucle(e, s, out_ini, true);
    else inf_bucle(e, s, out_ini, false);
}
#if defined(__x86_64__) && !defined(__BMI2__)
/* Con BMI2, los desplazamientos variables cuestan una instrucción y no tres. */
__attribute__((target("bmi,bmi2"))) static void inf_rapido_bmi2(inf_estado *e, z_stream *s, const uint8_t *out_ini) {
    if (e->tp) inf_bucle(e, s, out_ini, true);
    else inf_bucle(e, s, out_ini, false);
}
#define INF_RAPIDO(e, s, o) (__builtin_cpu_supports("bmi2") ? inf_rapido_bmi2 : inf_rapido)((e), (s), (o))
#else
#define INF_RAPIDO(e, s, o) inf_rapido((e), (s), (o))
#endif

/* ==================== Contrato de zlib ==================== */

static void inf_a_cero(inf_estado *e) {
    e->modo = e->envuelto ? CABECERA : TIPO0;
    e->ultimo = e->con_dic = false;
    e->res = 0;
    e->bits = 0;
    e->hay = e->sig = 0;
}

int bp_inflateInit2(z_stream *s, int window_bits) {
    if (window_bits != 15 && window_bits != -15) return Z_STREAM_ERROR;
    inf_estado *e = (inf_estado *)malloc(sizeof(*e));
    if (!e) return Z_MEM_ERROR;
    e->envuelto = window_bits > 0;
    inf_a_cero(e);
    s->state = (struct internal_state *)e;
    return Z_OK;
}

int bp_inflateReset(z_stream *s) {
    if (!s->state) return Z_STREAM_ERROR;
    inf_a_cero((inf_estado *)s->state);
    return Z_OK;
}

int bp_inflateEnd(z_stream *s) {
    if (!s->state) return Z_STREAM_ERROR;
    free(s->state);
    s->state = NULL;
    return Z_OK;
}

int bp_inflatePrime(z_stream *s, int bits, int valor) {
    inf_estado *e = (inf_estado *)s->state;
    if (!e || bits < 0 || bits > 16 || e->bits + (unsigned)bits > 32u) return Z_STREAM_ERROR;
    e->res |= (uint64_t)((unsigned)valor & ((1u << bits) - 1u)) << e->bits;
    e->bits += (unsigned)bits;
    return Z_OK;
}

/* Guarda en la ventana los n bytes que acaban en fin. */
static void inf_guarda(inf_estado *e, const uint8_t *fin, size_t n) {
    if (n >= INF_VENT) {
        memcpy(e->vent, fin - INF_VENT, INF_VENT);
        e->sig = 0;
        e->hay = INF_VENT;
        return;
    }
    const size_t k = n < INF_VENT - e->sig ? n : INF_VENT - e->sig;
    memcpy(e->vent + e->sig, fin - n, k);
    memcpy(e->vent, fin - n + k, n - k);
    e->sig = (e->sig + (unsigned)n) & (INF_VENT - 1u);
    e->hay = e->hay + n < INF_VENT ? e->hay + (unsigned)n : INF_VENT;
}

int bp_inflateSetDict(z_stream *s, const uint8_t *dic, unsigned len) {
    inf_estado *e = (inf_estado *)s->state;
    if (!e || e->envuelto) return Z_STREAM_ERROR;
    inf_guarda(e, dic + len, len);
    e->con_dic = true;
    return Z_OK;
}

/* El símbolo que empieza en la reserva; *n, los bits de su código, que pueden ser más de los que hay. */
static inline uint32_t inf_busca(const uint32_t *t, unsigned tb, uint64_t r, unsigned *n) {
    uint32_t x = t[r & ((1u << tb) - 1u)];
    *n = 0;
    if (x & INF_SUB) {
        *n = tb;
        x = t[INF_VAL(x) + ((r >> tb) & ((1u << INF_COD(x)) - 1u))];
    }
    *n += INF_COD(x);
    return x;
}

static pthread_once_t inf_fijas_una = PTHREAD_ONCE_INIT;
static uint32_t inf_fija_l[1u << INF_BITS_L], inf_fija_d[1u << INF_BITS_D];
static uint64_t inf_fija_p[1u << INF_BITS_L];

static void inf_fijas(void) {
    uint8_t lon[288];
    uint16_t pri[289];
    memset(lon, 8, 144);
    memset(lon + 144, 9, 112);
    memset(lon + 256, 7, 24);
    memset(lon + 280, 8, 8);
    inf_tabla(inf_fija_l, lon, 288, INF_BITS_L, T_LIT, pri);
    memset(lon, 5, 32);
    inf_tabla(inf_fija_d, lon, 32, INF_BITS_D, T_DIST, NULL);
    inf_pares(inf_fija_p, inf_fija_l, inf_fija_d, pri);
}

int bp_inflate(z_stream *s, int flush) {
    inf_estado *e = (inf_estado *)s->state;
    if (!e || !s->next_out || (!s->next_in && s->avail_in != 0) || (flush != Z_NO_FLUSH && flush != Z_BLOCK))
        return Z_STREAM_ERROR;
    if (e->modo == TIPO) e->modo = TIPO0;
    const uint8_t *const out_ini = s->next_out;
    const uInt in0 = s->avail_in, out0 = s->avail_out;
    uint32_t x;
    unsigned n;
    int ret = Z_OK;
/* Al menos k bits en la reserva, o fuera: la entrada se ha acabado. */
#define PIDE(k)                                               \
    while (e->bits < (k)) {                                   \
        if (s->avail_in == 0) goto fuera;                     \
        s->avail_in--;                                        \
        e->res |= (uint64_t)*s->next_in++ << e->bits;         \
        e->bits += 8u;                                        \
    }
#define VE(k) ((unsigned)(e->res & ((1u << (k)) - 1u)))
#define SUELTA(k) (e->res >>= (k), e->bits -= (k))
#define ROMPE() { e->modo = ROTO; break; }
#define BUSCA(t, tb)                                          \
    for (;;) {                                                \
        x = inf_busca((t), (tb), e->res, &n);                 \
        if (n <= e->bits) break;                              \
        const unsigned otro = e->bits + 1u;                   \
        PIDE(otro);                                           \
    }
    for (;;) switch (e->modo) {
    case CABECERA:
        PIDE(16u);
        if ((VE(8) << 8 | (unsigned)(e->res >> 8 & 0xFFu)) % 31u || VE(4) != 8u || (e->res >> 4 & 15u) > 7u) ROMPE();
        e->adler = 1;
        e->modo = e->res & 0x2000u ? IDDIC : TIPO;
        SUELTA(16u);
        break;
    case IDDIC:
        PIDE(32u);
        SUELTA(32u);
        e->modo = DIC;
        break;
    case DIC: /* un flujo con diccionario no se puede leer sin él: bp_inflateSetDict es solo para los crudos */
        return Z_NEED_DICT;
    case TIPO:
        if (flush == Z_BLOCK) goto fuera;
        /* fallthrough */
    case TIPO0:
        if (e->ultimo) {
            SUELTA(e->bits & 7u);
            e->modo = SUMA;
            break;
        }
        PIDE(3u);
        e->ultimo = VE(1);
        n = VE(3) >> 1;
        SUELTA(3u);
        if (n == 1u) {
            pthread_once(&inf_fijas_una, inf_fijas);
            e->tl = inf_fija_l;
            e->td = inf_fija_d;
            e->tp = inf_fija_p;
            e->falta = 0;
        }
        e->modo = n == 0u ? GUARDADO : n == 1u ? SIMBOLO : n == 2u ? TABLAS : ROTO;
        break;
    case GUARDADO:
        SUELTA(e->bits & 7u);
        PIDE(32u);
        if ((e->res & 0xFFFFu) != ((e->res >> 16 & 0xFFFFu) ^ 0xFFFFu)) ROMPE();
        e->largo = (unsigned)(e->res & 0xFFFFu);
        SUELTA(32u);
        e->modo = COPIA;
        /* fallthrough */
    case COPIA:
        if (e->largo) {
            n = e->largo;
            if (n > s->avail_in) n = s->avail_in;
            if (n > s->avail_out) n = s->avail_out;
            if (n == 0) goto fuera;
            memcpy(s->next_out, s->next_in, n);
            s->next_in += n;
            s->avail_in -= n;
            s->next_out += n;
            s->avail_out -= n;
            e->largo -= n;
            break;
        }
        e->modo = TIPO;
        break;
    case TABLAS:
        PIDE(14u);
        e->nlen = VE(5) + 257u;
        e->ndist = (unsigned)(e->res >> 5 & 31u) + 1u;
        e->ncod = (unsigned)(e->res >> 10 & 15u) + 4u;
        SUELTA(14u);
        if (e->nlen > 286u || e->ndist > 30u) ROMPE();
        e->van = 0;
        memset(e->lon, 0, 19);
        e->modo = LONGC;
        /* fallthrough */
    case LONGC:
        while (e->van < e->ncod) {
            PIDE(3u);
            e->lon[inf_orden[e->van++]] = (uint8_t)VE(3);
            SUELTA(3u);
        }
        if (!inf_tabla(e->dc, e->lon, 19, INF_BITS_C, T_COD, NULL)) ROMPE();
        e->van = 0;
        e->modo = LONGS;
        /* fallthrough */
    case LONGS:
        while (e->van < e->nlen + e->ndist) {
            BUSCA(e->dc, INF_BITS_C);
            const unsigned v = INF_VAL(x);
            if (v < 16u) {
                SUELTA(n);
                e->lon[e->van++] = (uint8_t)v;
                continue;
            }
            const unsigned mas = v == 16u ? 2u : v == 17u ? 3u : 7u;
            PIDE(n + mas);
            SUELTA(n);
            unsigned veces = (v == 18u ? 11u : 3u) + VE(mas);
            if (v == 16u && e->van == 0) ROMPE();
            SUELTA(mas);
            if (e->van + veces > e->nlen + e->ndist) ROMPE();
            const uint8_t l = v == 16u ? e->lon[e->van - 1u] : 0u;
            while (veces--) e->lon[e->van++] = l;
        }
        if (e->modo == ROTO) break;
        if (e->lon[256] == 0 || !inf_tabla(e->dl, e->lon, e->nlen, INF_BITS_L, T_LIT, e->pri) ||
            !inf_tabla(e->dd, e->lon + e->nlen, e->ndist, INF_BITS_D, T_DIST, NULL)) ROMPE();
        e->tp = NULL;
        e->falta = inf_conviene(e->lon) ? INF_PRIMERO : 0u;
        e->tl = e->dl;
        e->td = e->dd;
        e->modo = SIMBOLO;
        /* fallthrough */
    case SIMBOLO:
        if (s->avail_in >= INF_ENTRA && s->avail_out >= INF_SALE) {
            if (e->falta == 0) {
                INF_RAPIDO(e, s, out_ini);
                break;
            }
            /* Hacer la tabla de pares cuesta como leer cerca de un KiB: el primero de cada bloque va sin ella. Si no, un
             * flujo de bloques vacíos (11 bytes cada uno) tardaría ocho veces lo que con zlib. */
            const uInt habia = s->avail_in, tramo = habia < e->falta + INF_ENTRA ? habia : e->falta + INF_ENTRA;
            s->avail_in = tramo;
            INF_RAPIDO(e, s, out_ini);
            const uInt gastado = tramo - s->avail_in;
            s->avail_in = habia - gastado;
            e->falta = gastado + 8u < e->falta ? e->falta - gastado : 0u; /* 8: los que vuelven de la reserva */
            if (e->falta == 0 && e->modo == SIMBOLO) {
                inf_pares(e->dp, e->dl, e->dd, e->pri);
                e->tp = e->dp;
            }
            break;
        }
        BUSCA(e->tl, INF_BITS_L);
        SUELTA(n);
        e->entrada = x;
        if (x & INF_LIT) {
            e->modo = LITERAL;
            break;
        }
        if (x & (INF_FIN | INF_MAL)) {
            e->modo = x & INF_FIN ? TIPO : ROTO;
            break;
        }
        e->modo = EXTRAL;
        /* fallthrough */
    case EXTRAL:
        n = (e->entrada & 0xFFu) - INF_COD(e->entrada);
        PIDE(n);
        e->largo = INF_VAL(e->entrada) + VE(n);
        SUELTA(n);
        e->modo = DIST;
        /* fallthrough */
    case DIST:
        BUSCA(e->td, INF_BITS_D);
        SUELTA(n);
        if (x & INF_MAL) ROMPE();
        e->entrada = x;
        e->modo = EXTRAD;
        /* fallthrough */
    case EXTRAD:
        n = (e->entrada & 0xFFu) - INF_COD(e->entrada);
        PIDE(n);
        e->dist = INF_VAL(e->entrada) + VE(n);
        SUELTA(n);
        e->modo = REPITE;
        /* fallthrough */
    case REPITE: {
        if (s->avail_out == 0) goto fuera;
        const size_t dados = (size_t)(s->next_out - out_ini);
        if (e->dist > dados + e->hay) ROMPE();
        n = e->largo < s->avail_out ? e->largo : s->avail_out;
        s->next_out = inf_de_ventana(e, s->next_out, dados < e->dist ? dados : e->dist, e->dist, n);
        s->avail_out -= n;
        e->largo -= n;
        if (e->largo == 0) e->modo = SIMBOLO;
        break;
    }
    case LITERAL:
        if (s->avail_out == 0) goto fuera;
        *s->next_out++ = (uint8_t)(e->entrada >> 16);
        s->avail_out--;
        e->modo = SIMBOLO;
        break;
    case SUMA:
        if (e->envuelto) {
            PIDE(32u);
            e->adler = INF_ADLER(e->adler, out_ini, (size_t)(s->next_out - out_ini));
            if (__builtin_bswap32((uint32_t)e->res) != e->adler) ROMPE();
            SUELTA(32u);
        }
        e->modo = HECHO;
        /* fallthrough */
    case HECHO:
        ret = Z_STREAM_END;
        goto fuera;
    default:
        ret = Z_DATA_ERROR;
        goto fuera;
    }
#undef PIDE
#undef VE
#undef SUELTA
#undef ROMPE
#undef BUSCA
fuera:
    n = out0 - s->avail_out;
    if (n > 0 && e->modo < HECHO) {
        if (e->envuelto) e->adler = INF_ADLER(e->adler, out_ini, n);
        inf_guarda(e, s->next_out, n);
    }
    s->data_type = (int)e->bits + (e->ultimo ? 64 : 0) + (e->modo == TIPO ? 128 : 0);
    if (ret == Z_OK && in0 == s->avail_in && n == 0) ret = Z_BUF_ERROR;
    return ret;
}
#endif /* KRIPTA_INFLADO */
