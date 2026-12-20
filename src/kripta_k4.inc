/* SPDX-License-Identifier: AGPL-3.0-only */
#if !defined(KRIPTA_K4_EXTRA_SHIFT) || KRIPTA_K4_EXTRA_SHIFT != 9
#error "K4 Huffman table format mismatch"
#endif
/*
 * kripta_k4.inc - K4: dos carriles DEFLATE especulativos en el mismo nucleo.
 *
 * Obra derivada de Kret-PDF-Engine v0.1.0 (5b32cff), de no0bie, AGPL-3.0-only.
 * Contribucion de optimizacion de Kripta Studios, 2026-12-18.
 * El kernel de dos carriles (PF_K4_REFILL, PF_K4_COPY, PF_K4_STEP,
 * pf_k4_dual_run) se traslada sin cambios de forma desde micro_k4.c
 * (Kripta Studios, 2026-12-18, AGPL-3.0-only, derivado de Kret), donde se
 * midio REF/DUAL ~1,60x con control A/A ~1,00x.
 *
 * Formato GABC/GABC8 (Kripta Studios, 2026-12-18): este fichero exige
 * bp_par_flate.c con pf_encode_litlen/pf_encode_dist de gabc8.patch. Entradas
 * de longitud y distancia: [3:0] longitud del codigo, [8:4] total = longitud +
 * extra, [12:9] extra, [x:16] base. Literales ([15:8] simbolo), EOB, subtablas
 * ([3:0] sb, [29:16] desplazamiento) y flags no cambian. Bucles rapidos (dos
 * carriles y un carril): un unico desplazamiento por el total; bucle generico:
 * desplazamientos separados con sus comprobaciones de cnt, como gabc.patch.
 *
 * Cabecera PRIVADA de src/bp_par_flate.c: solo se incluye alli, con
 * -DKRIPTA_K4, despues de pf_decode_one_spec_chunk. No es una API.
 *
 * Invariante: para cada tramo, spec_buf[0..out_len), end_bit, out_len,
 * spec_prefix_len, used_zng, hit_stream_end y err son identicos a los de
 * pf_spec_and_zng_decode. pf_k4_drive es una transcripcion reanudable de esa
 * funcion (mismas comprobaciones, mismo orden); los dos carriles solo
 * comparten datos de solo lectura (wave_buf, local_stops, pf_fixed_*).
 *
 * Macros:
 *   KRIPTA_K4            activa todo esto (sin ella el fichero no se incluye).
 *   KRIPTA_K4_DENSITY=N  (1 por defecto; 2 o 3) tramos especulativos por ola
 *                        = N*(nthreads-1), mismo volumen de ola y t0_chunk.
 *   KRIPTA_K4_LANES=1    control A/A: mismo plan/geometria, cada par se
 *                        decodifica A y luego B con pf_spec_and_zng_decode.
 *   KRIPTA_K4_PAIR_ALL   experimento: empareja todos los tramos posibles
 *                        (mide s aislado; no es la politica de produccion).
 *   KRIPTA_K4_DIAG       contadores atomicos y un unico resumen en stderr al
 *                        salir del proceso (cambia la forma del kernel: no
 *                        usar para cronometrar).
 *
 * K35 (Kripta Studios, 2026-12-18, AGPL-3.0-only; opcional, -DKRIPTA_K35
 * junto a -DKRIPTA_K4): prologo con marcadores dentro de los carriles. El
 * tramo que aun sigue marcadores (track_markers) deja de pasar simbolo a
 * simbolo por el bucle generico: entra en un carril rapido "con seguimiento"
 * (PF_K35_STEP) que reproduce la semantica del generico (marcadores nuevos si
 * la distancia sale del tramo, last_marker_pos con el mismo valor) y puede
 * entrelazarse con el otro tramo del par. Sin la macro este fichero compila
 * exactamente como G4. Ver K35.md.
 *   KRIPTA_K35_MIN_OUT=N  out_pos minimo para entrar en el carril con
 *                         seguimiento (0 por defecto; 32768 evita la primera
 *                         ventana; SIZE_MAX lo anula: control A/A de K35).
 *   KRIPTA_K35_SINGLES=0  los tramos sueltos siguen por la ruta original
 *                         (1 por defecto: van por pf_k4_drive en solitario).
 */

#ifndef KRIPTA_K4_DENSITY
#define KRIPTA_K4_DENSITY 1
#endif
#ifndef KRIPTA_K4_LANES
#define KRIPTA_K4_LANES 2   /* 1 = control A/A: pares en serie con la ruta original */
#endif
#if KRIPTA_K4_DENSITY < 1 || KRIPTA_K4_DENSITY > 3
#error "KRIPTA_K4_DENSITY debe ser 1, 2 o 3"
#endif
#ifdef KRIPTA_K35
#ifndef KRIPTA_K35_MIN_OUT
#define KRIPTA_K35_MIN_OUT 0
#endif
#ifndef KRIPTA_K35_SINGLES
#define KRIPTA_K35_SINGLES 1
#endif
#endif

#if defined(__GNUC__) || defined(__clang__)
#define PF_K4_NOINLINE __attribute__((noinline))
#else
#define PF_K4_NOINLINE
#endif

/* ============================ telemetria opcional ============================ */

#ifdef KRIPTA_K4_DIAG
#include <stdio.h>
enum {
    PF_K4_D_WAVES = 0,    /* olas con plan K4 */
    PF_K4_D_SPEC,         /* tramos especulativos planificados */
    PF_K4_D_U_PAIR,       /* unidades par ejecutadas */
    PF_K4_D_U_SINGLE,     /* unidades de un tramo (ruta original) */
    PF_K4_D_U_DEGR,       /* pares degradados (algun tramo sin candidato) */
    PF_K4_D_CALLS,        /* llamadas al kernel dual */
    PF_K4_D_ITERS,        /* iteraciones del bucle dual (1 simbolo por carril) */
    PF_K4_D_ELEMS,        /* elementos uint16 emitidos dentro del kernel dual */
    PF_K4_D_INBITS,       /* bits de entrada consumidos dentro del kernel dual */
    PF_K4_D_X_EOB,        /* salidas del kernel por causa */
    PF_K4_D_X_ERR,
    PF_K4_D_X_TAIL,
    PF_K4_D_X_CAP,
    PF_K4_D_PAIR_OUT,     /* out_len total de los tramos emparejados */
    PF_K4_D_SOLO_TAIL,    /* elementos de un carril que sigue solo tras romperse el par */
    PF_K4_D_PAIR_ZNG,     /* tramos emparejados que cedieron a zlib */
    PF_K4_D_PAIR_ERR,     /* tramos emparejados con err != 0 */
    PF_K4_D_SINGLE_OUT,   /* out_len de unidades de un tramo */
#ifdef KRIPTA_K35
    PF_K4_D_K35_CALLS,    /* llamadas al kernel dual con algun carril en seguimiento */
    PF_K4_D_K35_ELEMS,    /* elementos emitidos dentro de ese kernel (ambos carriles) */
#endif
    PF_K4_D_N
};
static _Atomic uint64_t pf_k4_diag[PF_K4_D_N];
static pthread_once_t pf_k4_diag_once = PTHREAD_ONCE_INIT;

#define PF_K4_DADD(i, v) \
    atomic_fetch_add_explicit(&pf_k4_diag[(i)], (uint64_t)(v), memory_order_relaxed)

static double pf_k4_pct(uint64_t a, uint64_t b) { return b ? 100.0 * (double)a / (double)b : 0.0; }
static double pf_k4_div(uint64_t a, uint64_t b) { return b ? (double)a / (double)b : 0.0; }

static void pf_k4_diag_print(void) {
    uint64_t v[PF_K4_D_N];
    for (int i = 0; i < PF_K4_D_N; i++) v[i] = atomic_load_explicit(&pf_k4_diag[i], memory_order_relaxed);
    if (v[PF_K4_D_WAVES] == 0) return;
    uint64_t dual = v[PF_K4_D_ELEMS], pout = v[PF_K4_D_PAIR_OUT], solo = v[PF_K4_D_SOLO_TAIL];
    uint64_t rest = (pout > dual + solo) ? pout - dual - solo : 0;
    fprintf(stderr,
            "[kripta_k4] densidad=%d olas=%llu tramos_spec=%llu | unidades pares=%llu solos=%llu degradados=%llu\n"
            "[kripta_k4] dual: llamadas=%llu iter=%llu elems=%llu (%.3f elem/iter, %.2f bits_in/iter, %.1f elem/llamada)\n"
            "[kripta_k4] salida emparejada=%llu elem: dual=%.2f%% solo_tras_par=%.2f%% resto(prologo+generico)=%.2f%%"
            " | salida en solos=%llu (%.2f%% de lo especulativo)\n"
            "[kripta_k4] causas de salida del kernel: eob=%llu err=%llu cola=%llu capacidad=%llu"
            " | emparejados que cedieron a zlib=%llu con error=%llu\n",
            KRIPTA_K4_DENSITY,
            (unsigned long long)v[PF_K4_D_WAVES], (unsigned long long)v[PF_K4_D_SPEC],
            (unsigned long long)v[PF_K4_D_U_PAIR], (unsigned long long)v[PF_K4_D_U_SINGLE],
            (unsigned long long)v[PF_K4_D_U_DEGR],
            (unsigned long long)v[PF_K4_D_CALLS], (unsigned long long)v[PF_K4_D_ITERS],
            (unsigned long long)dual,
            pf_k4_div(dual, v[PF_K4_D_ITERS]), pf_k4_div(v[PF_K4_D_INBITS], v[PF_K4_D_ITERS]),
            pf_k4_div(dual, v[PF_K4_D_CALLS]),
            (unsigned long long)pout, pf_k4_pct(dual, pout), pf_k4_pct(solo, pout), pf_k4_pct(rest, pout),
            (unsigned long long)v[PF_K4_D_SINGLE_OUT],
            pf_k4_pct(v[PF_K4_D_SINGLE_OUT], v[PF_K4_D_SINGLE_OUT] + pout),
            (unsigned long long)v[PF_K4_D_X_EOB], (unsigned long long)v[PF_K4_D_X_ERR],
            (unsigned long long)v[PF_K4_D_X_TAIL], (unsigned long long)v[PF_K4_D_X_CAP],
            (unsigned long long)v[PF_K4_D_PAIR_ZNG], (unsigned long long)v[PF_K4_D_PAIR_ERR]);
#ifdef KRIPTA_K35
    /* Con K35, "dual" sigue siendo solo pf_k4_dual_run; lo que emite el kernel
     * con seguimiento sale de "resto" y se informa aqui. */
    fprintf(stderr,
            "[kripta_k35] singles=%d | kernel dual con seguimiento: llamadas=%llu elems=%llu"
            " (%.2f%% de la salida emparejada)\n",
            KRIPTA_K35_SINGLES,
            (unsigned long long)v[PF_K4_D_K35_CALLS], (unsigned long long)v[PF_K4_D_K35_ELEMS],
            pf_k4_pct(v[PF_K4_D_K35_ELEMS], pout));
#endif
}
static void pf_k4_diag_register_once(void) { (void)atexit(pf_k4_diag_print); }
static void pf_k4_diag_register(void) { pthread_once(&pf_k4_diag_once, pf_k4_diag_register_once); }
#define PF_K4_DIAG_ONLY(x) x
#else
#define PF_K4_DADD(i, v) ((void)0)
#define PF_K4_DIAG_ONLY(x)
#endif

/* ============================ estado de carril ============================ */

/* Mismo contenido que mk4_lane de micro_k4.c. */
typedef struct pf_k4_lane {
    const uint8_t      *in_p;
    const uint8_t      *in_safe_end;
    uint64_t            bb;
    int                 cnt;
    uint16_t           *out_p;
    uint16_t           *out_safe_end;
    const pf_lit_huff  *lh;
    const pf_dist_huff *dh;
    uint32_t            e;      /* entrada litlen ya cargada, sin consumir */
#ifdef KRIPTA_K4_DIAG
    uint64_t            diag_iters;
#endif
#ifdef KRIPTA_K35
    uint16_t           *base;   /* c->spec_buf (indice 0 del tramo) */
    int64_t             lmp;    /* last_marker_pos mientras el carril sigue marcadores */
    int                 trk;    /* 1 = carril con seguimiento (semantica del bucle generico) */
#endif
} pf_k4_lane;

#define PF_K4_EOB    1
#define PF_K4_ERR    2
#define PF_K4_TAIL   3     /* in_p > in_safe_end: el original pasa al bucle generico */
#define PF_K4_CAP    4     /* out_p >= out_safe_end: el original hace realloc */
#define PF_K4_LANE_B 0x100

/* ============================ kernel de dos carriles (de micro_k4.c) ============================ */

/* Recarga sin rama. Equivale a la condicional de Kret: con cnt >= 56 no cambia
 * (in, cnt) y solo anade a bb bits verdaderos del flujo por encima de cnt. */
#define PF_K4_REFILL(P)                                 \
    do {                                                \
        P##bb |= pf_load_le64(P##in) << P##cnt;         \
        P##in += (63 - P##cnt) >> 3;                    \
        P##cnt |= 56;                                   \
    } while (0)

/* Copia de coincidencia: mismo cuerpo que el bucle rapido de Kret. */
#define PF_K4_COPY(O, DIST, MLEN)                                                 \
    do {                                                                          \
        const uint16_t *src_p = (O) - (DIST);                                     \
        if (PF_LIKELY((DIST) >= 8u)) {                                            \
            memcpy((O), src_p, 16u);                                              \
            if (PF_UNLIKELY((MLEN) > 8u)) {                                       \
                uint32_t k = 8u;                                                  \
                do {                                                              \
                    memcpy((O) + k, src_p + k, 16u);                              \
                    k += 8u;                                                      \
                } while (k < (MLEN));                                             \
            }                                                                     \
        } else if ((DIST) == 3u) {                                                \
            uint16_t v0 = src_p[0], v1 = src_p[1], v2 = src_p[2];                 \
            uint32_t k = 0;                                                       \
            do {                                                                  \
                (O)[k] = v0; (O)[k + 1u] = v1; (O)[k + 2u] = v2;                  \
                k += 3u;                                                          \
            } while (k < (MLEN));                                                 \
        } else if ((DIST) == 1u) {                                                \
            uint16_t v0 = src_p[0];                                               \
            uint64_t v4 = (uint64_t)v0 | ((uint64_t)v0 << 16)                     \
                        | ((uint64_t)v0 << 32) | ((uint64_t)v0 << 48);            \
            uint32_t k = 0;                                                       \
            for (; k + 4u <= (MLEN); k += 4u) memcpy((O) + k, &v4, 8u);           \
            for (; k < (MLEN); k++) (O)[k] = v0;                                  \
        } else if ((DIST) >= 4u) {                                                \
            uint32_t k = 0;                                                       \
            do { memcpy((O) + k, src_p + k, 8u); k += 4u; } while (k < (MLEN));   \
        } else {                                                                  \
            for (uint32_t k = 0; k < (MLEN); k++) (O)[k] = src_p[k];              \
        }                                                                         \
    } while (0)

/* Un simbolo del carril P. Invariante de entrada y salida: P##e =
 * ltab[P##bb & mask], P##cnt >= 56. Toda salida (EOB ya consumido; error sin
 * consumir) deja el carril en frontera de simbolo. */
#define PF_K4_STEP(P, XEOB, XERR)                                                 \
    do {                                                                          \
        uint32_t e_ = P##e;                                                       \
        if ((int32_t)e_ < 0) goto P##_lit;                                        \
        if (PF_UNLIKELY((uint32_t)(e_ - 1u) >= (PF_ENTRY_EOB - 1u))) {            \
            if (e_ & PF_ENTRY_SUB) {                                              \
                uint32_t sb_ = e_ & 15u;                                          \
                uint32_t soff_ = (e_ >> 16) & 0x3FFFu;                            \
                e_ = P##lt[soff_ + ((P##bb >> PF_LIT_BITS) & ((1u << sb_) - 1u))]; \
                if ((int32_t)e_ < 0) goto P##_lit;                                \
            }                                                                     \
            if (PF_UNLIKELY(e_ == 0)) goto XERR;                                  \
            if (PF_UNLIKELY(e_ & PF_ENTRY_EOB)) {                                 \
                P##bb >>= (e_ & 15u);                                             \
                P##cnt -= (int)(e_ & 15u);                                        \
                goto XEOB;                                                        \
            }                                                                     \
        }                                                                         \
        {                                                                         \
            uint32_t llen_ = e_ & 15u;                                            \
            uint32_t lex_ = (e_ >> 9) & 15u;                                      \
            uint32_t mlen_ = ((e_ >> 16) & 511u)                                  \
                + ((uint32_t)(P##bb >> llen_) & ((1u << lex_) - 1u));             \
            uint32_t ltot_ = (e_ >> 4) & 31u;   /* GABC: llen + lex */            \
            uint64_t b_ = P##bb >> ltot_;                                         \
            if (PF_UNLIKELY(P##dh->non_zero == 0)) goto XERR;                     \
            uint32_t de_ = P##dh->table[b_ & PF_DIST_MASK];                       \
            if (PF_UNLIKELY(de_ & PF_ENTRY_LIT)) {                                \
                uint32_t sb_ = de_ & 15u;                                         \
                uint32_t soff_ = (de_ >> 16) & 0x3FFFu;                           \
                de_ = P##dh->table[soff_ + ((b_ >> PF_DIST_BITS) & ((1u << sb_) - 1u))]; \
            }                                                                     \
            if (PF_UNLIKELY(de_ == 0)) goto XERR;                                 \
            uint32_t dlen_ = de_ & 15u;                                           \
            uint32_t dex_ = (de_ >> 9) & 15u;                                     \
            uint32_t dist_ = ((de_ >> 16) & 0x7FFFu)                              \
                + (uint32_t)((b_ >> dlen_) & ((1ULL << dex_) - 1ULL));            \
            uint32_t dtot_ = (de_ >> 4) & 31u;  /* GABC: dlen + dex */            \
            P##bb = b_ >> dtot_;                                                  \
            P##cnt -= (int)(ltot_ + dtot_);                                       \
            PF_K4_REFILL(P);                                                      \
            P##e = P##lt[P##bb & PF_LIT_MASK];                                    \
            PF_K4_COPY(P##out, dist_, mlen_);                                     \
            P##out += mlen_;                                                      \
        }                                                                         \
        goto P##_end;                                                             \
    P##_lit:                                                                      \
        {                                                                         \
            uint32_t n_ = e_ & 15u;                                               \
            P##bb >>= n_;                                                         \
            P##cnt -= (int)n_;                                                    \
            *P##out++ = (uint8_t)(e_ >> 8);                                       \
            PF_K4_REFILL(P);                                                      \
            P##e = P##lt[P##bb & PF_LIT_MASK];                                    \
        }                                                                         \
    P##_end: ;                                                                    \
    } while (0)

/* Avanza A y B alternando un simbolo de cada uno hasta que UNO necesite
 * atencion. Devuelve codigo | (PF_K4_LANE_B si es B). El otro carril queda en
 * frontera de simbolo, reanudable por este kernel o por la ruta de un carril.
 * Las comprobaciones de cabeza son las del while del original, en su orden
 * (in_p <= in_safe_end, luego out_p < out_safe_end); garantizan que cada
 * PF_K4_REFILL lee 8 bytes dentro de wave_buf y que la copia cabe en los 280
 * elementos de margen. */
static PF_K4_NOINLINE int pf_k4_dual_run(pf_k4_lane *A, pf_k4_lane *B) {
    const uint32_t *alt = A->lh->table;
    const pf_dist_huff *adh = A->dh;
    const uint8_t *ain = A->in_p;
    const uint8_t *ainsafe = A->in_safe_end;
    uint64_t abb = A->bb;
    int acnt = A->cnt;
    uint16_t *aout = A->out_p;
    uint16_t *aoutsafe = A->out_safe_end;
    uint32_t ae = A->e;

    const uint32_t *blt = B->lh->table;
    const pf_dist_huff *bdh = B->dh;
    const uint8_t *bin = B->in_p;
    const uint8_t *binsafe = B->in_safe_end;
    uint64_t bbb = B->bb;
    int bcnt = B->cnt;
    uint16_t *bout = B->out_p;
    uint16_t *boutsafe = B->out_safe_end;
    uint32_t be = B->e;
#ifdef KRIPTA_K4_DIAG
    uint64_t iters = 0;
#endif

    int rc;
    for (;;) {
        if (PF_UNLIKELY(ain > ainsafe))    { rc = PF_K4_TAIL; goto save; }
        if (PF_UNLIKELY(aout >= aoutsafe)) { rc = PF_K4_CAP; goto save; }
        if (PF_UNLIKELY(bin > binsafe))    { rc = PF_K4_TAIL | PF_K4_LANE_B; goto save; }
        if (PF_UNLIKELY(bout >= boutsafe)) { rc = PF_K4_CAP | PF_K4_LANE_B; goto save; }
        PF_K4_DIAG_ONLY(iters++;)
        PF_K4_STEP(a, a_eob, a_err);
        PF_K4_STEP(b, b_eob, b_err);
    }
a_eob: rc = PF_K4_EOB; goto save;
a_err: rc = PF_K4_ERR; goto save;
b_eob: rc = PF_K4_EOB | PF_K4_LANE_B; goto save;
b_err: rc = PF_K4_ERR | PF_K4_LANE_B; goto save;
save:
    A->in_p = ain; A->bb = abb; A->cnt = acnt; A->out_p = aout; A->e = ae;
    B->in_p = bin; B->bb = bbb; B->cnt = bcnt; B->out_p = bout; B->e = be;
    PF_K4_DIAG_ONLY(A->diag_iters += iters;)
    return rc;
}

#ifdef KRIPTA_K35
/* ============================ K35: carril con seguimiento de marcadores ============================ */

/* Un simbolo del carril P, como PF_K4_STEP, mas la semantica del bucle
 * generico cuando P##trk != 0 (track_markers == true en el original):
 *  - dist > out_pos (sidx < 0): copia elemento a elemento creando marcadores
 *    PF_MARKER_BIT | (PF_WIN_SIZE + sidx) y fijando lmp en cada marcador
 *    escrito o copiado, igual que el generico; dist > out_pos + PF_WIN_SIZE es
 *    error (mismo `return -1`), detectado antes de consumir.
 *  - sidx >= 0: PF_K4_COPY y despues lmp = out_pos + mlen - 1 si alguno de los
 *    mlen elementos escritos lleva PF_MARKER_BIT. El generico solo examina la
 *    copia si sidx <= lmp; como todo marcador del tramo esta en un indice
 *    <= lmp, con sidx > lmp el examen no encuentra nada y lmp no cambia: el
 *    valor resultante es el mismo en todos los casos.
 * Con P##trk == 0 el paso es el de PF_K4_STEP (las ramas anadidas no se toman).
 * El examen lee 8 elementos desde P##out (dentro de los 280 de margen); los
 * que quedan mas alla de mlen se enmascaran y no influyen. */
#define PF_K35_STEP(P, XEOB, XERR)                                                \
    do {                                                                          \
        uint32_t e_ = P##e;                                                       \
        if ((int32_t)e_ < 0) goto P##_lit;                                        \
        if (PF_UNLIKELY((uint32_t)(e_ - 1u) >= (PF_ENTRY_EOB - 1u))) {            \
            if (e_ & PF_ENTRY_SUB) {                                              \
                uint32_t sb_ = e_ & 15u;                                          \
                uint32_t soff_ = (e_ >> 16) & 0x3FFFu;                            \
                e_ = P##lt[soff_ + ((P##bb >> PF_LIT_BITS) & ((1u << sb_) - 1u))]; \
                if ((int32_t)e_ < 0) goto P##_lit;                                \
            }                                                                     \
            if (PF_UNLIKELY(e_ == 0)) goto XERR;                                  \
            if (PF_UNLIKELY(e_ & PF_ENTRY_EOB)) {                                 \
                P##bb >>= (e_ & 15u);                                             \
                P##cnt -= (int)(e_ & 15u);                                        \
                goto XEOB;                                                        \
            }                                                                     \
        }                                                                         \
        {                                                                         \
            uint32_t llen_ = e_ & 15u;                                            \
            uint32_t lex_ = (e_ >> 9) & 15u;                                      \
            uint32_t mlen_ = ((e_ >> 16) & 511u)                                  \
                + ((uint32_t)(P##bb >> llen_) & ((1u << lex_) - 1u));             \
            uint32_t ltot_ = (e_ >> 4) & 31u;                                     \
            uint64_t b_ = P##bb >> ltot_;                                         \
            if (PF_UNLIKELY(P##dh->non_zero == 0)) goto XERR;                     \
            uint32_t de_ = P##dh->table[b_ & PF_DIST_MASK];                       \
            if (PF_UNLIKELY(de_ & PF_ENTRY_LIT)) {                                \
                uint32_t sb_ = de_ & 15u;                                         \
                uint32_t soff_ = (de_ >> 16) & 0x3FFFu;                           \
                de_ = P##dh->table[soff_ + ((b_ >> PF_DIST_BITS) & ((1u << sb_) - 1u))]; \
            }                                                                     \
            if (PF_UNLIKELY(de_ == 0)) goto XERR;                                 \
            uint32_t dlen_ = de_ & 15u;                                           \
            uint32_t dex_ = (de_ >> 9) & 15u;                                     \
            uint32_t dist_ = ((de_ >> 16) & 0x7FFFu)                              \
                + (uint32_t)((b_ >> dlen_) & ((1ULL << dex_) - 1ULL));            \
            uint32_t dtot_ = (de_ >> 4) & 31u;                                    \
            size_t opos_ = (size_t)(P##out - P##base);                            \
            if (PF_UNLIKELY(P##trk && (size_t)dist_ > opos_ + PF_WIN_SIZE)) goto XERR; \
            P##bb = b_ >> dtot_;                                                  \
            P##cnt -= (int)(ltot_ + dtot_);                                       \
            PF_K4_REFILL(P);                                                      \
            P##e = P##lt[P##bb & PF_LIT_MASK];                                    \
            if (PF_UNLIKELY(P##trk && (size_t)dist_ > opos_)) {                   \
                int64_t si_ = (int64_t)opos_ - (int64_t)dist_;                    \
                for (uint32_t k_ = 0; k_ < mlen_; k_++, si_++) {                  \
                    uint16_t v_;                                                  \
                    if (si_ < 0) {                                                \
                        v_ = (uint16_t)(PF_MARKER_BIT                             \
                             | (uint32_t)((int64_t)PF_WIN_SIZE + si_));           \
                        P##lmp = (int64_t)opos_ + (int64_t)k_;                    \
                    } else {                                                      \
                        v_ = P##base[si_];                                        \
                        if (v_ & PF_MARKER_BIT) P##lmp = (int64_t)opos_ + (int64_t)k_; \
                    }                                                             \
                    P##out[k_] = v_;                                              \
                }                                                                 \
            } else {                                                              \
                PF_K4_COPY(P##out, dist_, mlen_);                                 \
                if (P##trk) {                                                     \
                    uint16_t t_[8];                                               \
                    uint32_t acc_ = 0;                                            \
                    memcpy(t_, P##out, sizeof(t_));                               \
                    for (uint32_t k_ = 0; k_ < 8u; k_++) {                        \
                        acc_ |= (uint32_t)t_[k_] & (0u - (uint32_t)(k_ < mlen_)); \
                    }                                                             \
                    if (PF_UNLIKELY(mlen_ > 8u)) {                                \
                        for (uint32_t k_ = 8u; k_ < mlen_; k_++) acc_ |= P##out[k_]; \
                    }                                                             \
                    if (acc_ & PF_MARKER_BIT) {                                   \
                        P##lmp = (int64_t)opos_ + (int64_t)mlen_ - 1;             \
                    }                                                             \
                }                                                                 \
            }                                                                     \
            P##out += mlen_;                                                      \
        }                                                                         \
        goto P##_end;                                                             \
    P##_lit:                                                                      \
        {                                                                         \
            uint32_t n_ = e_ & 15u;                                               \
            P##bb >>= n_;                                                         \
            P##cnt -= (int)n_;                                                    \
            *P##out++ = (uint8_t)(e_ >> 8);                                       \
            PF_K4_REFILL(P);                                                      \
            P##e = P##lt[P##bb & PF_LIT_MASK];                                    \
        }                                                                         \
    P##_end: ;                                                                    \
    } while (0)

/* Limite de capacidad del carril: sin seguimiento, el del bucle rapido
 * (out_p >= out_safe_end); con seguimiento, el del generico
 * (out_pos + 280 > spec_cap, es decir out_p > out_safe_end). */
#define PF_K35_OUTLIM(L) ((L)->out_safe_end + ((L)->trk ? 1 : 0))

/* Como pf_k4_dual_run, con carriles que pueden ir con seguimiento (trk). Se
 * usa cuando al menos uno de los dos lo lleva. Mismos codigos de retorno y
 * mismas garantias: el carril que sale queda en frontera de simbolo (EOB ya
 * consumido; error, cola y capacidad sin consumir). */
static PF_K4_NOINLINE int pf_k35_dual_run(pf_k4_lane *A, pf_k4_lane *B) {
    const uint32_t *alt = A->lh->table;
    const pf_dist_huff *adh = A->dh;
    const uint8_t *ain = A->in_p;
    const uint8_t *ainsafe = A->in_safe_end;
    uint64_t abb = A->bb;
    int acnt = A->cnt;
    uint16_t *aout = A->out_p;
    uint16_t *aoutlim = PF_K35_OUTLIM(A);
    uint16_t *abase = A->base;
    int64_t almp = A->lmp;
    const int atrk = A->trk;
    uint32_t ae = A->e;

    const uint32_t *blt = B->lh->table;
    const pf_dist_huff *bdh = B->dh;
    const uint8_t *bin = B->in_p;
    const uint8_t *binsafe = B->in_safe_end;
    uint64_t bbb = B->bb;
    int bcnt = B->cnt;
    uint16_t *bout = B->out_p;
    uint16_t *boutlim = PF_K35_OUTLIM(B);
    uint16_t *bbase = B->base;
    int64_t blmp = B->lmp;
    const int btrk = B->trk;
    uint32_t be = B->e;

    int rc;
    for (;;) {
        if (PF_UNLIKELY(ain > ainsafe))   { rc = PF_K4_TAIL; goto save; }
        if (PF_UNLIKELY(aout >= aoutlim)) { rc = PF_K4_CAP; goto save; }
        if (PF_UNLIKELY(bin > binsafe))   { rc = PF_K4_TAIL | PF_K4_LANE_B; goto save; }
        if (PF_UNLIKELY(bout >= boutlim)) { rc = PF_K4_CAP | PF_K4_LANE_B; goto save; }
        PF_K35_STEP(a, a_eob, a_err);
        PF_K35_STEP(b, b_eob, b_err);
    }
a_eob: rc = PF_K4_EOB; goto save;
a_err: rc = PF_K4_ERR; goto save;
b_eob: rc = PF_K4_EOB | PF_K4_LANE_B; goto save;
b_err: rc = PF_K4_ERR | PF_K4_LANE_B; goto save;
save:
    A->in_p = ain; A->bb = abb; A->cnt = acnt; A->out_p = aout; A->e = ae; A->lmp = almp;
    B->in_p = bin; B->bb = bbb; B->cnt = bcnt; B->out_p = bout; B->e = be; B->lmp = blmp;
    return rc;
}

/* Un solo carril (tramo suelto o superviviente de un par roto). */
static PF_K4_NOINLINE int pf_k35_solo_run(pf_k4_lane *A) {
    const uint32_t *alt = A->lh->table;
    const pf_dist_huff *adh = A->dh;
    const uint8_t *ain = A->in_p;
    const uint8_t *ainsafe = A->in_safe_end;
    uint64_t abb = A->bb;
    int acnt = A->cnt;
    uint16_t *aout = A->out_p;
    uint16_t *aoutlim = PF_K35_OUTLIM(A);
    uint16_t *abase = A->base;
    int64_t almp = A->lmp;
    const int atrk = A->trk;
    uint32_t ae = A->e;

    int rc;
    for (;;) {
        if (PF_UNLIKELY(ain > ainsafe))   { rc = PF_K4_TAIL; goto save; }
        if (PF_UNLIKELY(aout >= aoutlim)) { rc = PF_K4_CAP; goto save; }
        PF_K35_STEP(a, a_eob, a_err);
    }
a_eob: rc = PF_K4_EOB; goto save;
a_err: rc = PF_K4_ERR; goto save;
save:
    A->in_p = ain; A->bb = abb; A->cnt = acnt; A->out_p = aout; A->e = ae; A->lmp = almp;
    return rc;
}
#endif /* KRIPTA_K35 */

/* ============================ decodificador reanudable ============================ */

enum {
    PF_K4_ST_HDR = 0,   /* leer cabecera del siguiente bloque en pos */
    PF_K4_ST_FAST,      /* suspendido a la entrada (o dentro) del bucle rapido */
    PF_K4_ST_GEN,       /* dentro de un bloque, en el bucle generico */
    PF_K4_ST_BLKEND,    /* EOB consumido; falta calcular pos y las paradas */
    PF_K4_ST_DONE       /* terminado; rc = valor de retorno del original */
#ifdef KRIPTA_K35
    , PF_K4_ST_TFAST    /* K35: suspendido en frontera de simbolo, dentro de un
                         * bloque, con track_markers == true; L listo para
                         * pf_k35_dual_run / pf_k35_solo_run (L.trk == 1) */
#endif
};

#ifdef KRIPTA_K35
#define PF_K4_ST_IS_LANE(s) ((s) == PF_K4_ST_FAST || (s) == PF_K4_ST_TFAST)
#else
#define PF_K4_ST_IS_LANE(s) ((s) == PF_K4_ST_FAST)
#endif

/* Locales de pf_spec_and_zng_decode hechos persistentes. Los campos de L solo
 * son significativos en los estados FAST, GEN y BLKEND. */
typedef struct pf_k4_dec {
    pf_k4_lane      L;
    pf_chunk_state *c;
    const uint8_t  *buf;
    size_t          buf_len;
    const size_t   *stop_bits;
    int             n_stops;
    bool            is_last_thread;
    bool            track_markers;
    size_t          wave_target_bit;
    int             fd;
    size_t          file_buf_base_off;
    size_t          file_end_off;
    size_t          pos;
    size_t          out_pos;
    int64_t         last_marker_pos;
    int             stop_idx;
    unsigned        bfinal;
    int             st;
    int             rc;
} pf_k4_dec;

/* Mismos argumentos que pf_decode_one_spec_chunk pasa a pf_spec_and_zng_decode,
 * y mismos valores iniciales de sus locales. Requiere c->cand_found. */
static void pf_k4_dec_init(pf_k4_dec *d, pf_pool *pool, int k, const size_t *local_stops) {
    pf_chunk_state *c = &pool->chunks[k];
    int first_stop_idx = k + 1;
    while (first_stop_idx < pool->k_act && local_stops[first_stop_idx] == 0) {
        first_stop_idx++;
    }
    bool is_last_active = (first_stop_idx >= pool->k_act);
    memset(d, 0, sizeof(*d));
    d->c = c;
    d->buf = pool->wave_buf;
    d->buf_len = pool->wave_buf_len;
    d->stop_bits = local_stops;
    d->n_stops = pool->k_act;
    d->is_last_thread = (k == pool->k_act - 1) || is_last_active;
    d->wave_target_bit = pool->wave_target_bit;
    d->fd = pool->fd;
    d->file_buf_base_off = pool->file_buf_base_off;
    d->file_end_off = pool->file_end_off;
    d->pos = c->cand_bit;
    d->out_pos = 0;
    d->last_marker_pos = -1;
    d->track_markers = true;
    d->stop_idx = c->thread_idx + 1;
    d->st = PF_K4_ST_HDR;
    d->rc = 0;
}

/* Transcripcion reanudable de pf_spec_and_zng_decode (mismo orden de
 * comprobaciones, mismos `return -1` -> l_fail, mismas escrituras en *c).
 * solo == false: se suspende en ST_FAST al llegar a la entrada del bucle
 *                rapido (tras la recarga inicial y la carga de e), para que el
 *                conductor de pares lo avance con el kernel dual.
 * solo == true : ejecuta el bucle rapido original de un carril, hasta DONE.
 * Nunca relee entrada: reanuda exactamente desde (in_p, bb, cnt, e, out_p). */
static PF_K4_NOINLINE void pf_k4_drive(pf_k4_dec *d, bool solo) {
    if (d->st == PF_K4_ST_DONE) return;

    pf_chunk_state *c = d->c;
    const uint8_t *buf = d->buf;
    const size_t buf_len = d->buf_len;
    const size_t bit_limit = buf_len * 8u;
    const size_t *stop_bits = d->stop_bits;
    const int n_stops = d->n_stops;
    const bool is_last_thread = d->is_last_thread;
    const size_t wave_target_bit = d->wave_target_bit;
    const uint8_t *in_end = buf + buf_len;
    const uint8_t *in_safe_end = (buf_len >= 16u) ? (in_end - 16u) : buf;

    size_t pos = d->pos;
    size_t out_pos = d->out_pos;
    int64_t last_marker_pos = d->last_marker_pos;
    bool track_markers = d->track_markers;
    int stop_idx = d->stop_idx;
    unsigned bfinal = d->bfinal;
    const pf_lit_huff *lh = d->L.lh;
    const pf_dist_huff *dh = d->L.dh;
    const uint8_t *in_p = d->L.in_p;
    uint64_t bb = d->L.bb;
    int cnt = d->L.cnt;
    uint16_t *out_p = d->L.out_p;
    uint16_t *out_safe_end = d->L.out_safe_end;
    uint32_t e = d->L.e;
    int st = PF_K4_ST_DONE;

    switch (d->st) {
    case PF_K4_ST_FAST:   goto l_fast;
    case PF_K4_ST_GEN:    goto l_gen;
    case PF_K4_ST_BLKEND: goto l_blkend;
#ifdef KRIPTA_K35
    case PF_K4_ST_TFAST:
        /* El kernel dual pudo avanzar este carril sin que saliera por el. */
        last_marker_pos = d->L.lmp;
        goto l_tfast;
#endif
    default:              goto l_hdr;
    }

l_hdr:
    {
        if (pos + 3u > bit_limit) goto l_fail;
        uint32_t hdr = pf_read_bits(buf, buf_len, &pos, bit_limit, 3);
        if (hdr == UINT32_MAX) goto l_fail;
        bfinal = hdr & 1u;
        unsigned btype = (hdr >> 1) & 3u;
        if (btype == 3u) goto l_fail;

        if (btype == 0u) {
            size_t byte_p = (pos + 7u) >> 3;
            if (byte_p + 4u > buf_len) goto l_fail;
            uint16_t slen  = (uint16_t)(buf[byte_p] | ((uint16_t)buf[byte_p + 1] << 8));
            uint16_t snlen = (uint16_t)(buf[byte_p + 2] | ((uint16_t)buf[byte_p + 3] << 8));
            if (slen != (uint16_t)(~snlen)) goto l_fail;
            byte_p += 4u;
            if (byte_p + (size_t)slen > buf_len) goto l_fail;
            if (pf_ensure_spec_cap(c, out_pos + (size_t)slen) != 0) goto l_fail;
            uint16_t *dst_p = c->spec_buf + out_pos;
            const uint8_t *src_p = buf + byte_p;
            for (uint32_t i = 0; i < slen; i++) dst_p[i] = src_p[i];
            out_pos += slen;
            pos = (byte_p + (size_t)slen) * 8u;
            goto l_post;
        }

        lh = &pf_fixed_lit;
        dh = &pf_fixed_dist;
        if (btype == 2u) {
            if (pf_parse_dynamic_trees(buf, buf_len, &pos, bit_limit, &c->lit_h, &c->dist_h) != 0) {
                goto l_fail;
            }
            lh = &c->lit_h;
            dh = &c->dist_h;
        }

        if (pf_ensure_spec_cap(c, out_pos + 65536u) != 0) goto l_fail;

        in_p = buf + (pos >> 3);
        unsigned bit_rem = (unsigned)(pos & 7u);
        bb = 0;
        cnt = 0;
        if (in_p + 8 <= in_end) {
            bb = pf_load_le64(in_p) >> bit_rem;
            in_p += 8;
            cnt = 64 - (int)bit_rem;
        } else {
            size_t rem = (in_p < in_end) ? (size_t)(in_end - in_p) : 0;
            uint64_t w = 0;
            for (size_t i = 0; i < rem; i++) w |= (uint64_t)in_p[i] << (i * 8u);
            bb = w >> bit_rem;
            in_p += rem;
            cnt = (int)(rem * 8u) - (int)bit_rem;
            if (cnt < 0) cnt = 0;
        }

        if (track_markers && out_pos >= 65536u &&
            last_marker_pos >= (int64_t)out_pos - (int64_t)PF_WIN_SIZE) {
            track_markers = false;
        }

        if (track_markers || out_pos < PF_WIN_SIZE) goto l_gen;

        /* Entrada del bucle rapido (original :1047-1055). */
        out_p = c->spec_buf + out_pos;
        out_safe_end = c->spec_buf + ((c->spec_cap >= 280u) ? (c->spec_cap - 280u) : 0u);
        if (in_p <= in_safe_end && cnt < 56) {
            bb |= pf_load_le64(in_p) << cnt;
            in_p += (63 - cnt) >> 3;
            cnt |= 56;
        }
        e = lh->table[bb & PF_LIT_MASK];
        if (!solo) {
            st = PF_K4_ST_FAST;
            goto l_save;
        }
    }

l_fast:
    {
        /* Bucle rapido original de un carril (:1056-1182), sin cambios salvo
         * return -1 -> l_fail y goto block_done -> l_blkend. */
        uint16_t *spec = c->spec_buf;
        const uint32_t * restrict ltab = lh->table;
        const uint32_t * restrict dtab = dh->table;
        while (in_p <= in_safe_end) {
            if (PF_UNLIKELY(out_p >= out_safe_end)) {
                out_pos = (size_t)(out_p - spec);
                if (pf_ensure_spec_cap(c, out_pos + 65536u) != 0) goto l_fail;
                spec = c->spec_buf;
                out_p = spec + out_pos;
                out_safe_end = spec + (c->spec_cap - 280u);
            }
            if ((int32_t)e < 0) {
                int len = (int)(e & 15u);
                bb >>= len;
                cnt -= len;
                *out_p++ = (uint8_t)(e >> 8);
                e = ltab[bb & PF_LIT_MASK];
                if ((int32_t)e < 0) {
                    len = (int)(e & 15u);
                    bb >>= len;
                    cnt -= len;
                    *out_p++ = (uint8_t)(e >> 8);
                    if (cnt < 56) {
                        bb |= pf_load_le64(in_p) << cnt;
                        in_p += (63 - cnt) >> 3;
                        cnt |= 56;
                    }
                    e = ltab[bb & PF_LIT_MASK];
                    continue;
                }
                if (cnt < 56) {
                    bb |= pf_load_le64(in_p) << cnt;
                    in_p += (63 - cnt) >> 3;
                    cnt |= 56;
                }
            }
            if (PF_UNLIKELY(e & PF_ENTRY_SUB)) {
                uint32_t sb = e & 15u;
                uint32_t soff = (e >> 16) & 0x3FFFu;
                e = ltab[soff + ((bb >> PF_LIT_BITS) & ((1u << sb) - 1u))];
                if ((int32_t)e < 0) {
                    int len = (int)(e & 15u);
                    bb >>= len;
                    cnt -= len;
                    *out_p++ = (uint8_t)(e >> 8);
                    if (cnt < 56) {
                        bb |= pf_load_le64(in_p) << cnt;
                        in_p += (63 - cnt) >> 3;
                        cnt |= 56;
                    }
                    e = ltab[bb & PF_LIT_MASK];
                    continue;
                }
            }
            if (PF_UNLIKELY(e == 0)) goto l_fail;
            if (PF_UNLIKELY(e & PF_ENTRY_EOB)) {
                int len = (int)(e & 15u);
                bb >>= len;
                cnt -= len;
                out_pos = (size_t)(out_p - spec);
                goto l_blkend;
            }
            uint32_t llen = e & 15u;
            uint32_t lex = (e >> 9) & 15u;
            uint32_t mlen = (e >> 16) & 511u;
            /* GABC (Kripta Studios, 2026-12-18): un solo desplazamiento por el
             * total [8:4]; los extra solo aportan valor, no posicion. */
            mlen += (uint32_t)(bb >> llen) & ((1u << lex) - 1u);
            uint32_t ltot = (e >> 4) & 31u;
            bb >>= ltot;
            cnt -= (int)ltot;

            if (PF_UNLIKELY(dh->non_zero == 0)) goto l_fail;
            uint32_t de = dtab[bb & PF_DIST_MASK];
            if (PF_UNLIKELY(de & PF_ENTRY_LIT)) {
                uint32_t sb = de & 15u;
                uint32_t soff = (de >> 16) & 0x3FFFu;
                de = dtab[soff + ((bb >> PF_DIST_BITS) & ((1u << sb) - 1u))];
            }
            if (PF_UNLIKELY(de == 0)) goto l_fail;
            uint32_t dlen = de & 15u;
            uint32_t dex = (de >> 9) & 15u;
            uint32_t dbase = (de >> 16) & 0x7FFFu;
            uint32_t dist = dbase + (uint32_t)((bb >> dlen) & ((1ULL << dex) - 1ULL));
            uint32_t dtot = (de >> 4) & 31u;
            bb >>= dtot;
            cnt -= (int)dtot;

            if (PF_LIKELY(cnt < 56)) {
                bb |= pf_load_le64(in_p) << cnt;
                in_p += (63 - cnt) >> 3;
                cnt |= 56;
            }
            e = ltab[bb & PF_LIT_MASK];

            PF_K4_COPY(out_p, dist, mlen);
            out_p += mlen;
        }
        out_pos = (size_t)(out_p - spec);
    }

l_gen:
    {
        /* Bucle generico original (:1185-1285). */
        const uint32_t * restrict ltab = lh->table;
        const uint32_t * restrict dtab = dh->table;
        for (;;) {
#ifdef KRIPTA_K35
            /* Frontera de simbolo con seguimiento activo y entrada de sobra:
             * el resto del bloque va por el carril con seguimiento. Las
             * comprobaciones de capacidad y de error del generico las repite
             * el kernel en el mismo orden. */
            if (track_markers && out_pos >= (size_t)(KRIPTA_K35_MIN_OUT) &&
                buf_len >= 16u && in_p <= in_safe_end && c->spec_cap >= 280u) {
                goto l_tfast_enter;
            }
#endif
            if (PF_UNLIKELY(out_pos + 280u > c->spec_cap)) {
                if (pf_ensure_spec_cap(c, out_pos + 65536u) != 0) goto l_fail;
            }
            if (cnt < 56) {
                if (in_p + 8 <= in_end) {
                    bb |= pf_load_le64(in_p) << cnt;
                    in_p += (63 - cnt) >> 3;
                    cnt |= 56;
                } else {
                    while (cnt <= 56 && in_p < in_end) {
                        bb |= (uint64_t)(*in_p++) << cnt;
                        cnt += 8;
                    }
                }
            }
            uint32_t ge = pf_lookup_lit(ltab, bb);
            if (PF_UNLIKELY(ge == 0)) goto l_fail;
            int len = (int)(ge & 15u);
            if (PF_UNLIKELY(cnt < len)) goto l_fail;
            bb >>= len;
            cnt -= len;
            if (ge & PF_ENTRY_LIT) {
                c->spec_buf[out_pos++] = (uint8_t)(ge >> 8);
            } else if (ge & PF_ENTRY_EOB) {
                goto l_blkend;
            } else {
                uint32_t lex = (ge >> 9) & 15u;   /* GABC: extra en [12:9] */
                uint32_t lbase = (ge >> 16) & 511u;
                if (PF_UNLIKELY(cnt < (int)lex)) goto l_fail;
                uint32_t ex = (uint32_t)(bb & ((1ULL << lex) - 1ULL));
                bb >>= lex;
                cnt -= (int)lex;
                uint32_t mlen = lbase + ex;

                if (PF_UNLIKELY(dh->non_zero == 0)) goto l_fail;
                if (cnt < 28) {
                    if (in_p + 8 <= in_end) {
                        bb |= pf_load_le64(in_p) << cnt;
                        in_p += (63 - cnt) >> 3;
                        cnt |= 56;
                    } else {
                        while (cnt <= 56 && in_p < in_end) {
                            bb |= (uint64_t)(*in_p++) << cnt;
                            cnt += 8;
                        }
                    }
                }
                uint32_t de = pf_lookup_dist(dtab, bb);
                if (PF_UNLIKELY(de == 0)) goto l_fail;
                int dlen = (int)(de & 15u);
                uint32_t dex = (de >> 9) & 15u;   /* GABC: extra en [12:9] */
                uint32_t dbase = (de >> 16) & 0x7FFFu;
                if (PF_UNLIKELY(cnt < dlen + (int)dex)) goto l_fail;
                bb >>= dlen;
                cnt -= dlen;
                uint32_t dist = dbase + (uint32_t)(bb & ((1ULL << dex) - 1ULL));
                bb >>= dex;
                cnt -= (int)dex;

                int64_t sidx = (int64_t)out_pos - (int64_t)dist;
                if (PF_UNLIKELY(sidx < -(int64_t)PF_WIN_SIZE)) goto l_fail;

                uint16_t *dst_p = c->spec_buf + out_pos;
                if (sidx >= 0) {
                    const uint16_t *src_p = c->spec_buf + sidx;
                    if (!track_markers || sidx > last_marker_pos) {
                        if (dist >= 8u && mlen <= 8u) {
                            memcpy(dst_p, src_p, 16u);
                        } else if (dist >= mlen) {
                            memcpy(dst_p, src_p, (size_t)mlen * sizeof(uint16_t));
                        } else {
                            for (uint32_t k = 0; k < mlen; k++) dst_p[k] = src_p[k];
                        }
                    } else {
                        uint16_t or_acc = 0;
                        for (uint32_t k = 0; k < mlen; k++) {
                            uint16_t v = src_p[k];
                            or_acc |= v;
                            dst_p[k] = v;
                        }
                        if (or_acc & PF_MARKER_BIT) {
                            last_marker_pos = (int64_t)(out_pos + mlen - 1u);
                        }
                    }
                    out_pos += mlen;
                } else {
                    for (uint32_t k = 0; k < mlen; k++, sidx++) {
                        uint16_t v;
                        if (sidx < 0) {
                            v = (uint16_t)(PF_MARKER_BIT | (uint32_t)((int64_t)PF_WIN_SIZE + sidx));
                            last_marker_pos = (int64_t)out_pos;
                        } else {
                            v = c->spec_buf[sidx];
                            if (v & PF_MARKER_BIT) last_marker_pos = (int64_t)out_pos;
                        }
                        c->spec_buf[out_pos++] = v;
                    }
                }
            }
        }
    }

#ifdef KRIPTA_K35
l_tfast_enter:
    /* Misma recarga que haria el generico aqui (in_p + 8 <= in_end se cumple
     * porque in_p <= in_safe_end) y carga de e: invariante de entrada del
     * kernel (cnt >= 56, e = ltab[bb & mask]). No se consume nada. */
    out_p = c->spec_buf + out_pos;
    out_safe_end = c->spec_buf + (c->spec_cap - 280u);
    if (cnt < 56) {
        bb |= pf_load_le64(in_p) << cnt;
        in_p += (63 - cnt) >> 3;
        cnt |= 56;
    }
    e = lh->table[bb & PF_LIT_MASK];
    if (!solo) {
        st = PF_K4_ST_TFAST;
        goto l_save;
    }

l_tfast:
    {
        /* Carril con seguimiento en solitario, hasta que el bloque acabe, la
         * entrada se agote (-> generico, como antes) o haya error. */
        pf_k4_lane T;
        memset(&T, 0, sizeof(T));
        T.lh = lh;
        T.dh = dh;
        T.in_p = in_p;
        T.in_safe_end = in_safe_end;
        T.bb = bb;
        T.cnt = cnt;
        T.out_p = out_p;
        T.out_safe_end = out_safe_end;
        T.e = e;
        T.base = c->spec_buf;
        T.lmp = last_marker_pos;
        T.trk = 1;
        for (;;) {
            int krc = pf_k35_solo_run(&T);
            in_p = T.in_p;
            bb = T.bb;
            cnt = T.cnt;
            out_p = T.out_p;
            e = T.e;
            last_marker_pos = T.lmp;
            out_pos = (size_t)(out_p - c->spec_buf);
            if (krc == PF_K4_EOB) goto l_blkend;
            if (krc == PF_K4_TAIL) goto l_gen;
            if (krc != PF_K4_CAP) goto l_fail;
            /* Mismo realloc que el generico (out_pos + 280 > spec_cap). */
            if (pf_ensure_spec_cap(c, out_pos + 65536u) != 0) goto l_fail;
            out_p = c->spec_buf + out_pos;
            out_safe_end = c->spec_buf + (c->spec_cap - 280u);
            T.out_p = out_p;
            T.out_safe_end = out_safe_end;
            T.base = c->spec_buf;
        }
    }
#endif

l_blkend:
    pos = (size_t)(in_p - buf) * 8u - (size_t)cnt;

l_post:
    /* Paradas y fin (:1290-1339), identicas. */
    if (bfinal) {
        c->hit_stream_end = true;
        c->end_bit = pos;
        c->used_zng = false;
        c->spec_prefix_len = out_pos;
        c->out_len = out_pos;
        d->rc = 0;
        st = PF_K4_ST_DONE;
        goto l_save;
    }

    if (!is_last_thread) {
        while (stop_idx < n_stops &&
               (stop_bits[stop_idx] == 0 || pos > stop_bits[stop_idx])) {
            stop_idx++;
        }
        if ((stop_idx < n_stops && pos == stop_bits[stop_idx]) ||
            (stop_idx >= n_stops && pos >= wave_target_bit)) {
            c->end_bit = pos;
            c->used_zng = false;
            c->spec_prefix_len = out_pos;
            c->out_len = out_pos;
            d->rc = 0;
            st = PF_K4_ST_DONE;
            goto l_save;
        }
    } else {
        if (pos >= wave_target_bit) {
            c->end_bit = pos;
            c->used_zng = false;
            c->spec_prefix_len = out_pos;
            c->out_len = out_pos;
            d->rc = 0;
            st = PF_K4_ST_DONE;
            goto l_save;
        }
    }

    if (track_markers && out_pos >= PF_WIN_SIZE &&
        (last_marker_pos < 0 || (int64_t)out_pos - last_marker_pos >= (int64_t)PF_WIN_SIZE)) {
        for (size_t i = 0; i < PF_WIN_SIZE; i++) {
            c->dict_tmp[i] = (uint8_t)c->spec_buf[out_pos - PF_WIN_SIZE + i];
        }
        size_t prefix_len = (last_marker_pos >= 0) ? (size_t)(last_marker_pos + 1) : 0u;
        c->spec_prefix_len = prefix_len;
        if (pf_ensure_out_cap(c, out_pos + 128u * 1024u) != 0) goto l_fail;
        for (size_t i = prefix_len; i < out_pos; i++) {
            c->out_buf[i] = (uint8_t)c->spec_buf[i];
        }
        d->rc = pf_zng_decode_from(c, buf, buf_len, pos, out_pos,
                                   c->dict_tmp, PF_WIN_SIZE,
                                   stop_bits, stop_idx, n_stops,
                                   is_last_thread, wave_target_bit,
                                   d->fd, d->file_buf_base_off, d->file_end_off,
                                   NULL, NULL, 0);
        st = PF_K4_ST_DONE;
        goto l_save;
    }
    goto l_hdr;

l_fail:
    d->rc = -1;
    st = PF_K4_ST_DONE;

l_save:
    d->pos = pos;
    d->out_pos = out_pos;
    d->last_marker_pos = last_marker_pos;
    d->track_markers = track_markers;
    d->stop_idx = stop_idx;
    d->bfinal = bfinal;
    d->L.lh = lh;
    d->L.dh = dh;
    d->L.in_p = in_p;
    d->L.in_safe_end = in_safe_end;
    d->L.bb = bb;
    d->L.cnt = cnt;
    d->L.out_p = out_p;
    d->L.out_safe_end = out_safe_end;
    d->L.e = e;
#ifdef KRIPTA_K35
    d->L.base = c->spec_buf;
    d->L.lmp = last_marker_pos;
    d->L.trk = (st == PF_K4_ST_TFAST) ? 1 : 0;
#endif
    d->st = st;
}

/* Tras una salida del kernel dual por el carril d: el carril esta en frontera
 * de simbolo; se resuelve con el codigo original y vuelve a FAST (siguiente
 * bloque) o termina. El otro carril no se toca. */
static void pf_k4_after_kernel(pf_k4_dec *d, int code) {
    pf_chunk_state *c = d->c;
#ifdef KRIPTA_K35
    /* Carril con seguimiento: EOB -> BLKEND y cola -> GEN siguen con
     * track_markers == true y el last_marker_pos que deja el kernel. */
    if (d->L.trk) d->last_marker_pos = d->L.lmp;
#endif
    switch (code) {
    case PF_K4_EOB:
        PF_K4_DADD(PF_K4_D_X_EOB, 1);
        d->out_pos = (size_t)(d->L.out_p - c->spec_buf);
        d->st = PF_K4_ST_BLKEND;
        pf_k4_drive(d, false);
        break;
    case PF_K4_TAIL:
        PF_K4_DADD(PF_K4_D_X_TAIL, 1);
        d->out_pos = (size_t)(d->L.out_p - c->spec_buf);
        d->st = PF_K4_ST_GEN;
        pf_k4_drive(d, false);
        break;
    case PF_K4_CAP: {
        PF_K4_DADD(PF_K4_D_X_CAP, 1);
        /* Identico al realloc de :1057-1063; despues el carril sigue en FAST. */
        size_t op = (size_t)(d->L.out_p - c->spec_buf);
        if (pf_ensure_spec_cap(c, op + 65536u) != 0) {
            d->rc = -1;
            d->st = PF_K4_ST_DONE;
            break;
        }
        d->L.out_p = c->spec_buf + op;
        d->L.out_safe_end = c->spec_buf + (c->spec_cap - 280u);
#ifdef KRIPTA_K35
        d->L.base = c->spec_buf;
#endif
        break;
    }
    default:
        PF_K4_DADD(PF_K4_D_X_ERR, 1);
        d->rc = -1;
        d->st = PF_K4_ST_DONE;
        break;
    }
}

/* Dos tramos especulativos de la misma ola en un hilo. */
static void pf_k4_decode_pair(pf_pool *pool, int ka, int kb, const size_t *local_stops) {
    pf_chunk_state *ca = &pool->chunks[ka];
    pf_chunk_state *cb = &pool->chunks[kb];
    if (!ca->cand_found || !cb->cand_found) {
        /* Degradacion: el que tenga candidato va por la ruta original. */
        PF_K4_DADD(PF_K4_D_U_DEGR, 1);
        pf_decode_one_spec_chunk(pool, ka, local_stops);
        pf_decode_one_spec_chunk(pool, kb, local_stops);
        return;
    }
    PF_K4_DADD(PF_K4_D_U_PAIR, 1);
#if KRIPTA_K4_LANES < 2
    /* Control A/A del reparto: mismo plan y geometria, sin ILP. */
    pf_decode_one_spec_chunk(pool, ka, local_stops);
    pf_decode_one_spec_chunk(pool, kb, local_stops);
    PF_K4_DADD(PF_K4_D_PAIR_OUT, (ca->err == 0 ? ca->out_len : 0) + (cb->err == 0 ? cb->out_len : 0));
    return;
#endif

    pf_k4_dec A, B;
    pf_k4_dec_init(&A, pool, ka, local_stops);
    pf_k4_dec_init(&B, pool, kb, local_stops);
    /* Prologos (marcadores, primeras ventanas, posible cesion a zlib), en
     * serie: cada uno se detiene en la primera entrada al bucle rapido. */
    pf_k4_drive(&A, false);
    pf_k4_drive(&B, false);

#ifdef KRIPTA_K35 /* STACK: K35 resuelto a mano; sin K35, linea original */
    while (PF_K4_ST_IS_LANE(A.st) && PF_K4_ST_IS_LANE(B.st)) {
#else
    while (A.st == PF_K4_ST_FAST && B.st == PF_K4_ST_FAST) {
#endif
#ifdef KRIPTA_K4_DIAG
        const uint16_t *a0 = A.L.out_p, *b0 = B.L.out_p;
        size_t ab0 = (size_t)(A.L.in_p - A.buf) * 8u - (size_t)A.L.cnt;
        size_t bb0 = (size_t)(B.L.in_p - B.buf) * 8u - (size_t)B.L.cnt;
        A.L.diag_iters = 0;
#endif
#ifdef KRIPTA_K35
        /* Los dos sin seguimiento: kernel K4 intacto. Si alguno sigue
         * marcadores: kernel K35 (el otro carril se comporta como en K4). */
        const bool k35_trk = (A.st == PF_K4_ST_TFAST) || (B.st == PF_K4_ST_TFAST);
        int rc = k35_trk ? pf_k35_dual_run(&A.L, &B.L) : pf_k4_dual_run(&A.L, &B.L);
#else
        int rc = pf_k4_dual_run(&A.L, &B.L);
#endif
#ifdef KRIPTA_K4_DIAG
#ifdef KRIPTA_K35 /* STACK: K35 resuelto a mano; sin K35, bloque original */
        if (k35_trk) {
            PF_K4_DADD(PF_K4_D_K35_CALLS, 1);
            PF_K4_DADD(PF_K4_D_K35_ELEMS, (uint64_t)(A.L.out_p - a0) + (uint64_t)(B.L.out_p - b0));
        } else
        {
            PF_K4_DADD(PF_K4_D_CALLS, 1);
            PF_K4_DADD(PF_K4_D_ITERS, A.L.diag_iters);
            PF_K4_DADD(PF_K4_D_ELEMS, (uint64_t)(A.L.out_p - a0) + (uint64_t)(B.L.out_p - b0));
            PF_K4_DADD(PF_K4_D_INBITS,
                       ((size_t)(A.L.in_p - A.buf) * 8u - (size_t)A.L.cnt - ab0) +
                       ((size_t)(B.L.in_p - B.buf) * 8u - (size_t)B.L.cnt - bb0));
        }
#else
        PF_K4_DADD(PF_K4_D_CALLS, 1);
        PF_K4_DADD(PF_K4_D_ITERS, A.L.diag_iters);
        PF_K4_DADD(PF_K4_D_ELEMS, (uint64_t)(A.L.out_p - a0) + (uint64_t)(B.L.out_p - b0));
        PF_K4_DADD(PF_K4_D_INBITS,
                   ((size_t)(A.L.in_p - A.buf) * 8u - (size_t)A.L.cnt - ab0) +
                   ((size_t)(B.L.in_p - B.buf) * 8u - (size_t)B.L.cnt - bb0));
#endif
#endif
        pf_k4_after_kernel((rc & PF_K4_LANE_B) ? &B : &A, rc & 0xFF);
    }

    /* Par roto: el superviviente sigue solo con el bucle original, sin releer. */
#ifdef KRIPTA_K4_DIAG
    pf_k4_dec *sv = (A.st != PF_K4_ST_DONE) ? &A : ((B.st != PF_K4_ST_DONE) ? &B : NULL);
    size_t sv0 = 0;
#ifdef KRIPTA_K35 /* STACK: K35 resuelto a mano */
    if (sv) sv0 = PF_K4_ST_IS_LANE(sv->st) ? (size_t)(sv->L.out_p - sv->c->spec_buf) : sv->out_pos;
#else
    if (sv) sv0 = (sv->st == PF_K4_ST_FAST) ? (size_t)(sv->L.out_p - sv->c->spec_buf) : sv->out_pos;
#endif
#endif
    pf_k4_drive(&A, true);
    pf_k4_drive(&B, true);
    ca->err = A.rc;
    cb->err = B.rc;
#ifdef KRIPTA_K4_DIAG
    if (sv && sv->rc == 0 && sv->c->out_len >= sv0) PF_K4_DADD(PF_K4_D_SOLO_TAIL, sv->c->out_len - sv0);
    PF_K4_DADD(PF_K4_D_PAIR_OUT, (A.rc == 0 ? ca->out_len : 0) + (B.rc == 0 ? cb->out_len : 0));
    PF_K4_DADD(PF_K4_D_PAIR_ZNG, (uint64_t)(ca->used_zng ? 1 : 0) + (uint64_t)(cb->used_zng ? 1 : 0));
    PF_K4_DADD(PF_K4_D_PAIR_ERR, (uint64_t)(A.rc != 0) + (uint64_t)(B.rc != 0));
#endif
}

#if defined(KRIPTA_K35) && KRIPTA_K35_SINGLES
/* K35: tramo suelto por el decodificador reanudable en solitario (misma
 * transcripcion que ya usa el superviviente de un par), para que su prologo
 * tambien use el carril con seguimiento. Mismo contrato que
 * pf_decode_one_spec_chunk: sin candidato no toca el tramo; c->err recibe el
 * valor de retorno del original. */
static void pf_k35_decode_single(pf_pool *pool, int k, const size_t *local_stops) {
    pf_chunk_state *c = &pool->chunks[k];
    if (!c->cand_found) return;
    pf_k4_dec D;
    pf_k4_dec_init(&D, pool, k, local_stops);
    pf_k4_drive(&D, true);
    c->err = D.rc;
}
#endif

/* ============================ plan y reparto ============================ */

/* Plan por ola (hilo coordinador, antes de pf_dispatch_phase; inmutable
 * durante DECODE). R tramos especulativos (1..k_act-1), W = t_act-1
 * trabajadores. Se emparejan P = clamp(R - W, 0, R/2) tramos: el minimo que
 * deja una sola ronda si R <= 2W; con R <= W no hay pares (ruta original).
 * Pares primero (unidades mas largas antes). */
static void pf_k4_plan(pf_pool *pool) {
    int R = pool->k_act - 1;
    int W = pool->t_act - 1;
    int P = 0;
    if (R >= 2) {
#ifdef KRIPTA_K4_PAIR_ALL
        P = R / 2;
#else
        if (W < 1) W = 1;
        if (R > W) P = R - W;
        if (P > R / 2) P = R / 2;
#endif
    }
    int n = 0, k = 1;
    for (int i = 0; i < P; i++, k += 2) {
        pool->k4_unit_a[n] = k;
        pool->k4_unit_b[n] = k + 1;
        n++;
    }
    for (; k <= R; k++) {
        pool->k4_unit_a[n] = k;
        pool->k4_unit_b[n] = -1;
        n++;
    }
    pool->k4_n_units = n;
    atomic_store_explicit(&pool->k4_next_unit, 0, memory_order_relaxed);
    PF_K4_DADD(PF_K4_D_WAVES, 1);
    PF_K4_DADD(PF_K4_D_SPEC, (uint64_t)(R > 0 ? R : 0));
}

/* Sustituye al bucle `next_dec` de t1..n y de t0 cuando se une. Cada unidad se
 * reclama con un fetch_add: sin carreras ni duplicados; ningun hilo espera a
 * otro fuera de las barreras originales. */
static void pf_k4_claim_loop(pf_pool *pool, const size_t *local_stops) {
    for (;;) {
        int u = atomic_fetch_add_explicit(&pool->k4_next_unit, 1, memory_order_relaxed);
        if (u >= pool->k4_n_units) break;
        int ka = pool->k4_unit_a[u];
        int kb = pool->k4_unit_b[u];
        if (kb < 0) {
            PF_K4_DADD(PF_K4_D_U_SINGLE, 1);
#if defined(KRIPTA_K35) && KRIPTA_K35_SINGLES
            pf_k35_decode_single(pool, ka, local_stops);
#else
            pf_decode_one_spec_chunk(pool, ka, local_stops);
#endif
            PF_K4_DADD(PF_K4_D_SINGLE_OUT, pool->chunks[ka].err == 0 ? pool->chunks[ka].out_len : 0);
        } else {
            pf_k4_decode_pair(pool, ka, kb, local_stops);
        }
    }
}
