/* SPDX-License-Identifier: AGPL-3.0-only */
/* Procedencia: copiado de kret-pdf-engine, etiqueta arena-5f0974a (no0bie, AGPL-3.0), src/imagen/bp_fax.c.
 * Cambio de Kripta Studios (2026-12-20): si los datos se acaban o se rompen después de alguna fila buena,
 * se devuelven las filas decodificadas (el resto en blanco) en vez de nada, como hacen otros lectores. */
/* Bounded, self-contained CCITTFaxDecode filter: ITU-T T.4 Group 3
 * (1D and mixed 1D/2D) and ITU-T T.6 Group 4 (pure 2D).
 *
 * The decoder reads a bit stream directly, never looks ahead more than 12
 * bits, and writes each decoded scan line once, in place, into the packed
 * PDF output buffer. No encoded run can exceed the line width, and every
 * code consumes input bits, so malformed data cannot cause unbounded work.
 * See bp_fax.h for the API contract and parameter semantics. */
#include "imagen/bp_fax.h"
#include "sistema/kripta_reserva.h"

/* ------------------------------------------------------------------------- */
/* T.4 white and black run-length Huffman trees.
 *
 * Generated from the standard ITU-T T.4 terminating (0..63), makeup
 * (64..1728 in steps of 64) and extended makeup (1792..2560 in steps of 64)
 * code tables. Each tree is a binary trie stored as child pairs: a
 * non-negative entry is the index of another node pair, a negative entry is a
 * leaf holding -(run + 1). INT16_MIN marks a bit sequence that is not a code.
 * The root is node 0 and the longest code is 13 bits (black table). */
static const int16_t bp_fax_white_tree[208] = {
    1, 4, 14, 2, 17, 3, 21, -3, 5, 8, 6, 7, -4, 11, 12, -5, 9, 10, -6, 13, -7, -8, -129, -9, -10,
    23, 27, -65, 24, 15, 30, 16, 35, -11, 18, 19, -12, 37, 40, 20, 71, -193, 22, 45, -1665, 74,
    -17, -18, 25, 28, 43, 26, 47, -14, -15, -16, 48, 29, 50, -2, 31, 33, -13, 32, 58, -27, 59, 34,
    62, -22, 36, 64, -29, 63, 38, 39, -28, 68, 80, -19, 41, 42, -25, 69, 70, -26, 56, 44, 67, -23,
    77, 46, 88, -257, -24, 79, 49, 52, -21, 51, -20, 55, -34, -35, 53, 54, -36, -37, -38, -39, -32,
    -33, 91, 57, -30, -31, -54, -55, 60, 61, -40, -41, -42, -43, -44, -45, -62, -63, 65, 66, -64,
    -1, -321, -385, -46, -47, -60, -61, -50, -51, -52, -53, 72, 73, -56, -57, -58, -59, 75, 76,
    -449, -513, 83, -641, 78, 85, -577, 84, -48, -49, 81, 82, -1473, -1537, -1601, -1729, -705,
    -769, -833, -897, 86, 87, -961, -1025, -1089, -1153, 89, 90, -1217, -1281, -1345, -1409,
    -32768, 92, 93, 95, 94, 98, -1793, 97, 96, 101, -1857, -1921, -1985, -2049, 99, 100, -2113,
    -2177, -2241, -2305, 102, 103, -2369, -2433, -2497, -2561,
};

static const int16_t bp_fax_black_tree[208] = {
    2, 1, -4, -3, 4, 3, -2, -5, 6, 5, -7, -6, 9, 7, 8, -8, -10, -9, 13, 10, 11, 12, -11, -12, 17,
    -13, 25, 14, 15, 16, -14, 19, 21, -15, 18, 23, -16, 39, 35, 20, 74, -17, 22, 37, -18, 77, 41,
    24, 43, -1, 44, 26, 27, 29, 28, 31, -19, 57, 33, 30, 68, -65, 60, 32, 63, -25, 34, 65, -26, 64,
    36, 71, -24, 70, 80, 38, 83, -23, 84, 40, 87, -20, 42, 89, -21, 88, -22, 92, -32768, 45, 46,
    48, 47, 51, -1793, 50, 49, 54, -1857, -1921, -1985, -2049, 52, 53, -2113, -2177, -2241, -2305,
    55, 56, -2369, -2433, -2497, -2561, 58, 59, -53, 93, 94, -56, 61, 62, -57, 95, 96, -60, -61,
    97, 98, -321, 66, 67, -385, -449, 99, -54, 69, 101, -55, 100, -51, -52, 72, 73, -45, -46, -47,
    -48, 75, 76, -58, -59, -62, -257, 78, 79, -49, -50, -63, -64, 81, 82, -31, -32, -33, -34, -41,
    -42, 85, 86, -129, -193, -27, -28, -29, -30, -35, -36, 90, 91, -37, -38, -39, -40, -43, -44,
    -641, -705, -769, -833, -1281, -1345, -1409, -1473, -1537, -1601, -1665, -1729, -513, -577,
    -897, -961, 102, 103, -1025, -1089, -1153, -1217,
};

#define FAX_OK 0
#define FAX_ERR (-1)
#define FAX_EOF 1

/* ------------------------------------------------------------------------- */
/* Bounded bit reader. Bit 0 of the stream is the most significant bit of
 * data[0]. Reads past the end of the buffer fail; peeks pad with zero bits
 * but are only used after checking the remaining bit count where the
 * difference matters. */
#define FAX_CORTO 9
typedef struct fax_bits {
    const uint8_t *data;
    size_t nbits;
    size_t pos;
    /* Lo que dan los FAX_CORTO bits siguientes si ahí acaba un código de tramo, blanco o negro: tramo << 4 | bits. 0: es más largo o no
     * es código, y lo dice el árbol. Se llena con el primer tramo que se lee. */
    bool cortos;
    uint16_t corto[2][1 << FAX_CORTO];
} fax_bits;

/* Los bits que siguen a b->pos, el primero en el más alto: al menos 57 buenos. false si quedan pocos: se leen de uno en uno. */
static inline bool fax_ventana(const fax_bits *b, uint64_t *v) {
    if (b->nbits < 72 || b->pos > b->nbits - 72) return false;
    const uint8_t *p = b->data + (b->pos >> 3);
    uint64_t x = 0;
    for (int i = 0; i < 8; i++) x = x << 8 | p[i];
    *v = x << (b->pos & 7);
    return true;
}

static int fax_bit_at(const fax_bits *b, size_t i) {
    if (i >= b->nbits) return 0;
    return (b->data[i >> 3] >> (7 - (i & 7))) & 1;
}

static int fax_get_bit(fax_bits *b) {
    if (b->pos >= b->nbits) return -1;
    int v = (b->data[b->pos >> 3] >> (7 - (b->pos & 7))) & 1;
    b->pos++;
    return v;
}

static uint32_t fax_peek12(const fax_bits *b, size_t pos) {
    uint32_t v = 0;
    for (int i = 0; i < 12; i++) v = (v << 1) | (uint32_t)fax_bit_at(b, pos + (size_t)i);
    return v;
}

/* El primer uno desde p, o nbits si no hay (Kripta Studios, 2026-12-26). El relleno entre filas no tiene límite en T.4: se salta de ocho
 * en ocho bytes. */
static size_t fax_uno(const fax_bits *b, size_t p) {
    for (; p < b->nbits && (p & 7u) != 0; p++)
        if (fax_bit_at(b, p)) return p;
    size_t i = p >> 3;
    const size_t n = b->nbits >> 3; /* nbits es de bytes enteros */
    for (uint64_t x; i < n && n - i >= 8; i += 8) {
        memcpy(&x, b->data + i, 8);
        if (x) break;
    }
    while (i < n && b->data[i] == 0) i++;
    if (i >= n) return b->nbits;
    p = i << 3;
    while (!fax_bit_at(b, p)) p++;
    return p;
}

/* Lo mismo que fax_uno, pero de los unos que acaban un EOL: once ceros o más entre p y él. De los 57 bits de la ventana se ven 47
 * sitios donde pueden empezar once ceros: sin ninguno, se pasan todos de una vez. */
static size_t fax_uno_eol(const fax_bits *b, size_t p) {
    for (;;) {
        fax_bits q = *b;
        uint64_t v;
        q.pos = p;
        while (fax_ventana(&q, &v)) {
            uint64_t c = ~v;
            c &= c << 1;
            c &= c << 2;
            c &= c << 4;
            c &= c << 3;
            if (c >> 17) break;
            q.pos += 47;
        }
        const size_t u = fax_uno(b, q.pos);
        if (u >= b->nbits || u - q.pos >= 11) return u;
        p = u + 1;
    }
}

/* ------------------------------------------------------------------------- */
/* Huffman run decoding. */

static void fax_llenar_cortos(fax_bits *b) {
    for (int c = 0; c < 2; c++) {
        const int16_t *tree = c ? bp_fax_black_tree : bp_fax_white_tree;
        for (int v = 0; v < 1 << FAX_CORTO; v++) {
            int node = 0, n = 0;
            while (n < FAX_CORTO && node >= 0) node = tree[node * 2 + ((v >> (FAX_CORTO - 1 - n++)) & 1)];
            b->corto[c][v] = node >= 0 || node == INT16_MIN ? 0 : (uint16_t)((unsigned)(-node - 1) << 4 | (unsigned)n);
        }
    }
    b->cortos = true;
}

static int fax_read_run(fax_bits *b, int black, uint32_t *run) {
    const int16_t *tree = black ? bp_fax_black_tree : bp_fax_white_tree;
    int node = 0;
    uint64_t v;
    if (fax_ventana(b, &v)) {
        if (!b->cortos) fax_llenar_cortos(b);
        const unsigned e = b->corto[black != 0][v >> (64 - FAX_CORTO)];
        if (e) {
            b->pos += e & 15u;
            *run = e >> 4;
            return FAX_OK;
        }
    }
    for (int depth = 0; depth < 13; depth++) {
        int bit = fax_get_bit(b);
        if (bit < 0) return FAX_EOF;
        node = tree[node * 2 + bit];
        if (node < 0) {
            if (node == INT16_MIN) return FAX_ERR;
            *run = (uint32_t)(-node - 1);
            return FAX_OK;
        }
    }
    return FAX_ERR;
}

/* Reads one complete run (any number of makeup codes followed by one
 * terminating code). The sum may not exceed max_len, which bounds both the
 * accumulated value and the number of code words a crafted stream can make us
 * add together. */
static int fax_read_run_len(fax_bits *b, int black, uint32_t max_len, uint32_t *out) {
    uint32_t total = 0;
    for (;;) {
        uint32_t r = 0;
        int rc = fax_read_run(b, black, &r);
        if (rc != FAX_OK) return rc;
        if (r > max_len - total) return FAX_ERR;
        total += r;
        if (r < 64) break; /* terminating code */
    }
    *out = total;
    return FAX_OK;
}

/* ------------------------------------------------------------------------- */
/* Two-dimensional mode codes (T.4 2D / T.6).
 *   1       V(0)        0001     Pass
 *   011     V(R,1)      001      Horizontal
 *   010     V(L,1)
 *   000011  V(R,2)      000010   V(L,2)
 *   0000011 V(R,3)      0000010  V(L,3)
 * Modes are numbered so that V modes are contiguous and their index into
 * fax_v_off gives the signed offset from b1. */
enum {
    FAX_MODE_PASS = 0,
    FAX_MODE_HORIZ,
    FAX_MODE_V0,
    FAX_MODE_VR1,
    FAX_MODE_VL1,
    FAX_MODE_VR2,
    FAX_MODE_VL2,
    FAX_MODE_VR3,
    FAX_MODE_VL3
};

static const int8_t fax_v_off[7] = { 0, 1, -1, 2, -2, 3, -3 };

static int fax_read_2d_mode(fax_bits *b, int *mode) {
    uint64_t v;
    if (fax_ventana(b, &v) && v >> 58) { /* los ceros que lleva delante dicen el código; tras ellos, el signo */
        static const uint8_t bits[6] = {1, 3, 3, 4, 6, 7}, sin_signo[6] = {FAX_MODE_V0, FAX_MODE_VL1, FAX_MODE_HORIZ, FAX_MODE_PASS, FAX_MODE_VL2, FAX_MODE_VL3};
        const int z = __builtin_clzll(v);
        const bool con = z == 1 || z >= 4;
        *mode = sin_signo[z] - (con && (v << (z + 1)) >> 63);
        b->pos += bits[z];
        return FAX_OK;
    }
    int bit = fax_get_bit(b);
    if (bit < 0) return FAX_EOF;
    if (bit) {
        *mode = FAX_MODE_V0;
        return FAX_OK;
    }
    bit = fax_get_bit(b);
    if (bit < 0) return FAX_EOF;
    if (bit) { /* 01x: vertical +/-1 */
        bit = fax_get_bit(b);
        if (bit < 0) return FAX_EOF;
        *mode = bit ? FAX_MODE_VR1 : FAX_MODE_VL1;
        return FAX_OK;
    }
    bit = fax_get_bit(b);
    if (bit < 0) return FAX_EOF;
    if (bit) { /* 001: horizontal */
        *mode = FAX_MODE_HORIZ;
        return FAX_OK;
    }
    bit = fax_get_bit(b);
    if (bit < 0) return FAX_EOF;
    if (bit) { /* 0001: pass */
        *mode = FAX_MODE_PASS;
        return FAX_OK;
    }
    bit = fax_get_bit(b);
    if (bit < 0) return FAX_EOF;
    if (bit) { /* 00001x: vertical +/-2 */
        bit = fax_get_bit(b);
        if (bit < 0) return FAX_EOF;
        *mode = bit ? FAX_MODE_VR2 : FAX_MODE_VL2;
        return FAX_OK;
    }
    bit = fax_get_bit(b);
    if (bit < 0) return FAX_EOF;
    if (bit) { /* 000001x: vertical +/-3 */
        bit = fax_get_bit(b);
        if (bit < 0) return FAX_EOF;
        *mode = bit ? FAX_MODE_VR3 : FAX_MODE_VL3;
        return FAX_OK;
    }
    return FAX_ERR; /* 000000 is not a mode code */
}

/* ------------------------------------------------------------------------- */
/* Changing-element arrays.
 *
 * A decoded line is stored as the positions where the colour changes,
 * starting from white at x = 0: chg[0] is the end of the first white run (the
 * start of black), chg[1] the end of the black run, and so on, so entry k is a
 * change into black when k is even and into white when k is odd. Valid arrays
 * are non-decreasing in [0, columns] and end with columns, because each
 * decoded run terminates at or before the line end. Zero-length runs are
 * allowed and appear as repeated positions. */

static int fax_ref_b1(const int32_t *ref, int ref_n, int a0, int white, int *desde) {
    /* First reference change strictly right of a0 whose colour after the
     * change is opposite to the current run colour (T.4/T.6 definition of
     * b1). At the start of a line a0 sits before the first pixel, so the
     * first change of the wanted parity is already to its right even when it
     * lies at position 0. Returns the index in ref[], or -1 when b1 is past
     * the reference line.
     * a0 no retrocede en una fila: en *desde queda hasta dónde se ha mirado, y todo lo anterior está en a0 o a su izquierda. */
    int k = white ? 0 : 1;
    if (a0 > 0) {
        if (k < *desde) k = *desde + ((*desde ^ k) & 1);
        while (k < ref_n && ref[k] <= a0) k += 2;
        *desde = k > 0 ? k - 1 : 0; /* k - 2 ya no pasaba de a0 */
    }
    return k < ref_n ? k : -1;
}

static int fax_decode_1d(fax_bits *b, int columns, int32_t *cur, size_t cap, int *out_n) {
    int pos = 0;
    int white = 1;
    int n = 0;
    while (pos < columns) {
        uint32_t len = 0;
        int rc = fax_read_run_len(b, !white, (uint32_t)(columns - pos), &len);
        if (rc != FAX_OK) return rc;
        pos += (int)len;
        if ((size_t)n >= cap) return FAX_ERR;
        cur[n++] = pos;
        white ^= 1;
    }
    *out_n = n;
    return FAX_OK;
}

static int fax_decode_2d(fax_bits *b, int columns, const int32_t *ref, int ref_n,
                         int32_t *cur, size_t cap, int *out_n) {
    int index = 0; /* a0: start of the run currently being decoded, in [0, columns] */
    int white = 1;
    int n = 0, desde = 0;
    while (index < columns) {
        int mode = 0;
        int rc = fax_read_2d_mode(b, &mode);
        if (rc != FAX_OK) return rc;
        if (mode == FAX_MODE_PASS) {
            /* a0 moves to b2 (the change after b1); no changing element is
             * produced, the current run colour continues. */
            int k = fax_ref_b1(ref, ref_n, index, white, &desde);
            int next;
            if (k < 0 || k + 1 >= ref_n) next = columns;
            else next = ref[k + 1];
            if (next < index) next = index;
            if (next > columns) next = columns;
            index = next;
        } else if (mode == FAX_MODE_HORIZ) {
            /* Two runs: one in the current colour, one in the other colour.
             * Both code words are always consumed so the bit stream stays
             * positioned at the end of the calling code even if a malformed
             * run overshoots the line. */
            uint32_t r1 = 0, r2 = 0;
            int64_t t;
            int next;
            rc = fax_read_run_len(b, !white, (uint32_t)columns + 3u, &r1);
            if (rc != FAX_OK) return rc;
            t = (int64_t)index + (int64_t)r1;
            next = t > columns ? columns : (int)t;
            if (next < index) next = index;
            index = next;
            if ((size_t)n >= cap) return FAX_ERR;
            cur[n++] = index;
            rc = fax_read_run_len(b, white, (uint32_t)columns + 3u, &r2);
            if (rc != FAX_OK) return rc;
            t = (int64_t)index + (int64_t)r2;
            next = t > columns ? columns : (int)t;
            if (next < index) next = index;
            index = next;
            if ((size_t)n >= cap) return FAX_ERR;
            cur[n++] = index;
        } else {
            /* Vertical mode: a1 sits at b1 plus a signed offset of -3..3. When
             * b1 is past the reference line it is taken at columns. */
            int k = fax_ref_b1(ref, ref_n, index, white, &desde);
            int delta = fax_v_off[mode - FAX_MODE_V0];
            int64_t t;
            int next;
            if (k < 0) t = (int64_t)columns + delta;
            else t = (int64_t)ref[k] + delta;
            next = t > columns ? columns : (t < 0 ? 0 : (int)t);
            if (next < index) next = index;
            index = next;
            if ((size_t)n >= cap) return FAX_ERR;
            cur[n++] = index;
            white ^= 1;
        }
    }
    *out_n = n;
    return FAX_OK;
}

/* ------------------------------------------------------------------------- */
/* Row framing: EOL search and end-of-block detection.
 *
 * T.4 EOL is eleven zero bits followed by a one (0x001 in a 12-bit window).
 * Fill bits before it are zeros. No valid run or mode code contains twelve
 * leading zeros, so twelve zero bits at a row boundary can only be fill or
 * padding; skipping them never eats into the next line's codes. */

/* True when, after skipping zero fill bits, a 12-bit EOL pattern begins at
 * the current position. Does not move the reader. */
static int fax_at_eol_or_after_fill(const fax_bits *b) {
    const size_t u = fax_uno(b, b->pos);
    return u < b->nbits && u - b->pos >= 11;
}

/* ¿Son ceros los bits que quedan hasta el byte siguiente? */
static bool fax_relleno_cero(const fax_bits *b) {
    for (size_t i = b->pos; (i & 7u) != 0 && i < b->nbits; i++)
        if (fax_bit_at(b, i) != 0) return false;
    return true;
}

/* Con EncodedByteAlign y sin haber alineado: ¿viene un EOL de los que acaban en un byte entero? (Kripta Studios, 2026-12-24).
 * Los ceros que completan un byte y los siete del principio de un código de 1792 columnas o más dan los mismos bits que un EOL.
 * Si no se sabe si las filas lo llevan (duda), es un EOL salvo que solo leyéndolo como datos salga una fila entera. */
static bool fax_eol_sin_alinear(const fax_bits *b, bool duda, int columns, int32_t *cur, size_t cap) {
    const size_t u = fax_uno(b, b->pos);
    if (u >= b->nbits || u - b->pos < 11 || ((u + 1u) & 7u) != 0) return false;
    const size_t p = u - 11u;
    const size_t alineado = (b->pos + 7u) & ~(size_t)7u;
    if (!duda || p + 12u - alineado != 8u) return true;
    fax_bits q = *b;
    int n = 0;
    q.pos = p + 12u;
    if (fax_decode_1d(&q, columns, cur, cap, &n) == FAX_OK && fax_relleno_cero(&q)) return true;
    q.pos = alineado;
    return !(fax_decode_1d(&q, columns, cur, cap, &n) == FAX_OK && fax_relleno_cero(&q));
}

/* Consumes an optional EOL (with fill zeros) or, when required is set, scans
 * forward for the next EOL pattern. With required clear, a non-zero 12-bit
 * window that is not an EOL is left untouched so the following row data is
 * not disturbed. Sets *found when an EOL was consumed. */
static int fax_find_eol(fax_bits *b, int required, int *found) {
    *found = 0;
    const size_t u = required ? fax_uno_eol(b, b->pos) : fax_uno(b, b->pos);
    if (u < b->nbits && u - b->pos >= 11) {
        b->pos = u + 1;
        *found = 1;
        return FAX_OK;
    }
    if (required) return FAX_EOF;
    if (u >= b->nbits && b->nbits - b->pos >= 12) b->pos = b->nbits - 11; /* todo era relleno */
    return FAX_OK;
}

/* ------------------------------------------------------------------------- */
/* Packed output helpers. */

static void fax_paint_bits(uint8_t *dst, int x0, int x1) {
    /* Set output bits [x0, x1) to 1, most significant bit of each byte first.
     * The destination row is zeroed before painting; x0 < x1. */
    const int first = x0 >> 3, last = (x1 - 1) >> 3;
    const uint8_t a = (uint8_t)(0xFFu >> (x0 & 7)), b = (uint8_t)(0xFFu << (7 - ((x1 - 1) & 7)));
    if (first == last) {
        dst[first] |= a & b;
        return;
    }
    dst[first] |= a;
    if (last - first > 1) memset(dst + first + 1, 0xFF, (size_t)(last - first - 1));
    dst[last] |= b;
}

static void fax_emit_row(uint8_t *dst, int width, int columns, const int32_t *chg, int n,
                         int black1) {
    int pos = 0;
    int white = 1;
    int limit = columns < width ? columns : width;
    for (int i = 0; i < n; i++) {
        int end = chg[i];
        int fill_end;
        if (end < pos) end = pos;
        if (end > columns) end = columns;
        fill_end = end < width ? end : width;
        if (fill_end > pos) {
            int out_bit = black1 ? !white : white;
            if (out_bit) fax_paint_bits(dst, pos, fill_end);
            pos = fill_end;
        }
        white ^= 1;
    }
    /* Pixels still inside the coded line keep the colour of the current run
     * (reachable when the line ends in Pass mode, which adds no change). */
    if (pos < limit) {
        int out_bit = black1 ? !white : white;
        if (out_bit) fax_paint_bits(dst, pos, limit);
        pos = limit;
    }
    /* If Columns is narrower than the image, the remaining pixels are white. */
    if (pos < width) {
        int out_bit = black1 ? 0 : 1;
        if (out_bit) fax_paint_bits(dst, pos, width);
    }
}

/* ------------------------------------------------------------------------- */
/* Parameter helpers. */

static int fax_bool_arg(const bp_val *dict, const char *key, int def) {
    const bp_val *v = bp_dict_get(dict, key);
    if (!v) return def;
    if (v->type == BP_VAL_BOOL) return v->u.b != 0;
    if (v->type == BP_VAL_INT) return v->u.i != 0;
    return def;
}

uint8_t *bp_fax_decode(const uint8_t *data, size_t len, int width, int height,
                       const bp_val *params) {
    uint8_t *out = NULL;
    int32_t *ref = NULL, *cur = NULL;
    const bp_val *dict;
    int64_t k_val, columns_val, rows_val;
    int k, columns, decode_rows;
    int black1, byte_align, eol_required, eob;
    int row = 0, ref_n = 0, cur_n = 0, failed = 0;
    int32_t *tmp;
    size_t row_bytes, total, cap, nbits;
    fax_bits bits;

    if (!data) return NULL;
    if (width <= 0 || height <= 0) return NULL;
    if ((unsigned)width > BP_FAX_MAX_COLUMNS || (unsigned)height > BP_FAX_MAX_ROWS) return NULL;
    if (len > SIZE_MAX / 8) return NULL;

    dict = (params && params->type == BP_VAL_DICT) ? params : NULL;

    k_val = bp_val_int(bp_dict_get(dict, "K"), 0);
    k = k_val < 0 ? -1 : (k_val > 0 ? 1 : 0);

    columns_val = bp_val_int(bp_dict_get(dict, "Columns"), 0);
    columns = width;
    if (columns_val > 0) {
        if (columns_val > (int64_t)BP_FAX_MAX_COLUMNS) return NULL;
        columns = (int)columns_val;
    }

    rows_val = bp_val_int(bp_dict_get(dict, "Rows"), 0);
    decode_rows = height;
    if (rows_val > 0 && rows_val < (int64_t)height) decode_rows = (int)rows_val;

    black1 = fax_bool_arg(dict, "BlackIs1", 0);
    byte_align = fax_bool_arg(dict, "EncodedByteAlign", 0);
    eol_required = fax_bool_arg(dict, "EndOfLine", 0);
    eob = fax_bool_arg(dict, "EndOfBlock", 1);

    row_bytes = ((size_t)width + 7u) >> 3;
    if ((size_t)height > BP_FAX_MAX_BYTES / row_bytes) return NULL;
    total = row_bytes * (size_t)height;

    out = (uint8_t *)malloc(total);
    if (!out) return NULL;
    /* Start every row white; decoded rows are overwritten below and unused
     * rows keep this background. */
    memset(out, black1 ? 0x00 : 0xFF, total);

    cap = (size_t)columns + 2u;
    ref = (int32_t *)malloc(cap * sizeof(*ref));
    cur = (int32_t *)malloc(cap * sizeof(*cur));
    if (!ref || !cur) goto fail;

    nbits = len * 8u;
    bits.data = data;
    bits.nbits = nbits;
    bits.pos = 0;
    bits.cortos = false;
    int sin_ref = 0;
    int con_eol = eol_required; /* las filas llevan EOL: lo dice /EndOfLine o ya se ha leído alguno */
    bool alguna_con = false, alguna_sin = false; /* de las filas que siguen a la primera, las que empiezan con EOL y sin él */

    while (row < decode_rows) {
        int dim_2d = 0;
        int rc = FAX_OK;

        const size_t inicio = bits.pos;
        bool sin_retomar = false;

        /* EncodedByteAlign: each encoded line begins on a byte boundary; any
         * zero bits left in the previous byte are skipped. Con EOL (Kripta Studios,
         * 2026-12-24), los ceros van delante de él y es su final lo que cae en un byte
         * entero (tabla 11 de ISO 32000-1): se busca antes de saltarse nada, porque
         * puede empezar en el byte a medias. */
        if (byte_align && !(k >= 0 && con_eol && !alguna_sin &&
                            fax_eol_sin_alinear(&bits, k == 0 && !alguna_con, columns, cur, cap))) {
            size_t np = (bits.pos + 7u) & ~(size_t)7u;
            bits.pos = np <= bits.nbits ? np : bits.nbits;
        }

        if (k < 0) {
            /* Group 4: no per-line EOL. Two EOLs at a row boundary are the
             * end-of-facsimile-block marker (possibly RTC); an earlier row
             * start can never begin with the EOL pattern. */
            if (eob && fax_at_eol_or_after_fill(&bits)) break;
            dim_2d = 1;
        } else {
            /* Group 3: an EOL may precede each line. When EndOfLine is set
             * (and lines are not byte-aligned) resynchronise by scanning for
             * the next EOL on every line after the first, mirroring the
             * format's guaranteed line terminator; the first line may omit a
             * leading EOL. */
            int required = eol_required && !byte_align && row > 0;
            int found = 0;
            rc = fax_find_eol(&bits, required, &found);
            if (rc != FAX_OK) {
                failed = 1;
                break;
            }
            if (found) con_eol = 1;
            if (row > 0) *(found ? &alguna_con : &alguna_sin) = true;
            sin_retomar = !found;
            if (k > 0) {
                int tag = fax_get_bit(&bits);
                if (tag < 0) {
                    failed = 1;
                    break;
                }
                dim_2d = (tag == 0);
            }
            /* Another EOL right after this one is T.4 return-to-control;
             * only possible here if it follows the optional EOL. */
            if (eob && found && fax_at_eol_or_after_fill(&bits)) break;
        }

        if (dim_2d && sin_ref) rc = FAX_ERR;
        else if (dim_2d) rc = fax_decode_2d(&bits, columns, ref, ref_n, cur, cap, &cur_n);
        else rc = fax_decode_1d(&bits, columns, cur, cap, &cur_n);
        if (rc != FAX_OK) {
            /* Una fila dañada (Kripta Studios, 2026-12-24; tabla 11, /DamagedRowsBeforeError): en el grupo 3 se retoma en el
             * EOL siguiente y la fila repite la anterior, igual que las de dos dimensiones que la siguen: les falta su
             * referencia. El código roto pudo comerse hasta 13 bits del EOL. */
            if (k < 0 || !con_eol || sin_retomar || row == 0) {
                failed = 1;
                break;
            }
            const size_t vuelta = bits.pos > 13 ? bits.pos - 13 : 0;
            bits.pos = vuelta > inicio + 12 ? vuelta : inicio + 12;
            memcpy(out + (size_t)row * row_bytes, out + (size_t)(row - 1) * row_bytes, row_bytes);
            row++;
            int hay = 0;
            if (bits.pos > bits.nbits || fax_find_eol(&bits, 1, &hay) != FAX_OK) { /* era la última */
                failed = 1;
                break;
            }
            bits.pos -= 12;
            sin_ref = 1;
            continue;
        }
        sin_ref = 0;

        {
            uint8_t *dst = out + (size_t)row * row_bytes;
            memset(dst, 0, row_bytes);
            fax_emit_row(dst, width, columns, cur, cur_n, black1);
        }
        tmp = ref;
        ref = cur;
        cur = tmp;
        ref_n = cur_n;
        row++;
    }

    if (failed && row == 0) goto fail;

    /* Unused bits at the end of the last byte of each row are zero. */
    if ((width & 7) != 0) {
        uint8_t mask = (uint8_t)(0xFFu << (8 - (width & 7)));
        for (int y = 0; y < height; y++) out[(size_t)y * row_bytes + row_bytes - 1] &= mask;
    }

    free(ref);
    free(cur);
    return out;

fail:
    free(ref);
    free(cur);
    free(out);
    return NULL;
}

/* Las h filas T.6 de una región MMR de JBIG2 (Kripta Studios, 2026-12-23; ITU-T T.88, 6.2.6): 1 = negro, en out
 * (a cero, filas de paso bytes). Un código roto deja en blanco las filas que faltan. Devuelve los bytes leídos, con el
 * EOFB si lo hay. */
size_t bp_fax_t6(const uint8_t *data, size_t len, int w, int h, uint8_t *out, size_t paso) {
    if (!data || w <= 0 || h <= 0 || len > SIZE_MAX / 8) return 0;
    const size_t cap = (size_t)w + 2u;
    int32_t *ref = (int32_t *)malloc(cap * sizeof(*ref)), *cur = (int32_t *)malloc(cap * sizeof(*cur));
    int ref_n = 0, cur_n = 0;
    fax_bits b = {.data = data, .nbits = len * 8u};
    for (int y = 0; ref && cur && y < h; y++) {
        if (fax_decode_2d(&b, w, ref, ref_n, cur, cap, &cur_n) != FAX_OK) break;
        fax_emit_row(out + (size_t)y * paso, w, w, cur, cur_n, 1);
        int32_t *t = ref;
        ref = cur;
        cur = t;
        ref_n = cur_n;
    }
    free(ref);
    free(cur);
    if (b.nbits - b.pos >= 24 && fax_peek12(&b, b.pos) == 1 && fax_peek12(&b, b.pos + 12) == 1) b.pos += 24;
    return (b.pos + 7u) >> 3;
}
