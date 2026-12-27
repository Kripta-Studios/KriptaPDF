/* SPDX-License-Identifier: AGPL-3.0-only */
/* Decodificador aritmético adaptativo MQ (Kripta Studios), el mismo en JPEG 2000 (ITU-T T.800, anexo C) y en JBIG2
 * (ITU-T T.88, anexo E). Lo incluyen kripta_jpx.c y kripta_jbig2.c. Un contexto es un byte: el índice de la tabla de
 * estados por dos, más el símbolo más probable. Pasado el final de los datos se leen unos, como dice la norma: no
 * lee fuera ni falla, y quien llama acota cuántos símbolos pide. */

typedef struct mq_estado {
    uint16_t qe;
    uint8_t mps, lps; /* el contexto siguiente (índice por dos y símbolo) si sale el más probable o el menos */
} mq_estado;

/* Fila de la tabla C.2/E.1 (Qe, NMPS, NLPS, SWITCH) para los símbolos más probables 0 y 1. */
#define MQ(qe, nm, nl, sw) {qe, (nm) * 2, (nl) * 2 + (sw)}, {qe, (nm) * 2 + 1, (nl) * 2 + 1 - (sw)}
static const mq_estado mq_tabla[94] = {
    MQ(0x5601, 1, 1, 1),    MQ(0x3401, 2, 6, 0),    MQ(0x1801, 3, 9, 0),    MQ(0x0AC1, 4, 12, 0),
    MQ(0x0521, 5, 29, 0),   MQ(0x0221, 38, 33, 0),  MQ(0x5601, 7, 6, 1),    MQ(0x5401, 8, 14, 0),
    MQ(0x4801, 9, 14, 0),   MQ(0x3801, 10, 14, 0),  MQ(0x3001, 11, 17, 0),  MQ(0x2401, 12, 18, 0),
    MQ(0x1C01, 13, 20, 0),  MQ(0x1601, 29, 21, 0),  MQ(0x5601, 15, 14, 1),  MQ(0x5401, 16, 14, 0),
    MQ(0x5101, 17, 15, 0),  MQ(0x4801, 18, 16, 0),  MQ(0x3801, 19, 17, 0),  MQ(0x3401, 20, 18, 0),
    MQ(0x3001, 21, 19, 0),  MQ(0x2801, 22, 19, 0),  MQ(0x2401, 23, 20, 0),  MQ(0x2201, 24, 21, 0),
    MQ(0x1C01, 25, 22, 0),  MQ(0x1801, 26, 23, 0),  MQ(0x1601, 27, 24, 0),  MQ(0x1401, 28, 25, 0),
    MQ(0x1201, 29, 26, 0),  MQ(0x1101, 30, 27, 0),  MQ(0x0AC1, 31, 28, 0),  MQ(0x09C1, 32, 29, 0),
    MQ(0x08A1, 33, 30, 0),  MQ(0x0521, 34, 31, 0),  MQ(0x0441, 35, 32, 0),  MQ(0x02A1, 36, 33, 0),
    MQ(0x0221, 37, 34, 0),  MQ(0x0141, 38, 35, 0),  MQ(0x0111, 39, 36, 0),  MQ(0x0085, 40, 37, 0),
    MQ(0x0049, 41, 38, 0),  MQ(0x0025, 42, 39, 0),  MQ(0x0015, 43, 40, 0),  MQ(0x0009, 44, 41, 0),
    MQ(0x0005, 45, 42, 0),  MQ(0x0001, 45, 43, 0),  MQ(0x5601, 46, 46, 0),
};
#undef MQ

typedef struct mq_dec {
    const uint8_t *p, *fin; /* p: el byte que ya está en c (B en la norma) */
    uint32_t c, a;
    int ct;
} mq_dec;

static inline uint32_t mq_byte(const mq_dec *m, size_t i) {
    return (size_t)(m->fin - m->p) > i ? m->p[i] : 0xFFu;
}

static inline void mq_bytein(mq_dec *m) {
    if (mq_byte(m, 0) == 0xFFu) {
        const uint32_t b1 = mq_byte(m, 1);
        if (b1 > 0x8Fu) { /* un marcador, o el final: unos sin avanzar */
            m->c += 0xFF00u;
            m->ct = 8;
        } else {
            m->p++;
            m->c += b1 << 9;
            m->ct = 7;
        }
    } else {
        m->p++;
        m->c += mq_byte(m, 0) << 8;
        m->ct = 8;
    }
}

static inline void mq_iniciar(mq_dec *m, const uint8_t *p, size_t n) {
    m->p = p;
    m->fin = p + n;
    m->c = mq_byte(m, 0) << 16;
    m->ct = 0;
    mq_bytein(m);
    m->c <<= 7;
    m->ct -= 7;
    m->a = 0x8000u;
}

static inline uint32_t mq_bit(mq_dec *m, uint8_t *cx) {
    const mq_estado *e = &mq_tabla[*cx];
    uint32_t d = *cx & 1u;
    m->a -= e->qe;
    if ((m->c >> 16) < e->qe) {
        if (m->a < e->qe) {
            *cx = e->mps;
        } else {
            d ^= 1u;
            *cx = e->lps;
        }
        m->a = e->qe;
    } else {
        m->c -= (uint32_t)e->qe << 16;
        if (m->a & 0x8000u) return d;
        if (m->a < e->qe) {
            d ^= 1u;
            *cx = e->lps;
        } else {
            *cx = e->mps;
        }
    }
    for (int n = __builtin_clz(m->a) - 16; n > 0;) { /* hasta que A vuelva a 0x8000 */
        if (m->ct == 0) mq_bytein(m);
        const int k = n < m->ct ? n : m->ct;
        m->a <<= k;
        m->c <<= k;
        m->ct -= k;
        n -= k;
    }
    return d;
}
