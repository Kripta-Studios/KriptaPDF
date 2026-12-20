/* SPDX-License-Identifier: AGPL-3.0-only
 * Kripta Studios, 2026-12-18. K20 optimization contribution to Kret-PDF-Engine
 * (derived from v0.1.0 5b32cff, AGPL-3.0-only). Included only from bp_pdf.c
 * under -DKRIPTA_K20.
 *
 * K20: right-sized first read of each ObjStm in worker_scan_objstm_pread.
 * K0/K7 always pread min(256 KiB, rest of file) to parse the stream header,
 * even though a typical ObjStm (dictionary + data) is far smaller. That copies
 * several times more bytes from the page cache than the decoder consumes.
 * K20 reads a per-worker learned prefix instead (previous object size rounded
 * up + slack, at least 16 KiB, never more than the original prefix). The rest
 * of the stream is already fetched exactly by the existing second pread.
 *
 * Equivalence: the header parser only consults bytes below its length bound.
 * Every way of reaching the bound ends in a failure of the parse, except the
 * one-byte CR/CRLF lookahead after "stream". K20 therefore accepts a short
 * prefix only if the parse succeeds AND the data offset (eol) lies strictly
 * inside it. Any failure goes back to the ORIGINAL full-length read and
 * parse before anything is decoded or published (K20_HDR_FAIL).
 * -DKRIPTA_K20_CHECK re-parses every accepted short prefix with the original
 * read and aborts on any difference. -DKRIPTA_K20_DIAG prints counters.
 */
#ifndef KRIPTA_K20_INC
#define KRIPTA_K20_INC

#include <stdio.h>
#include <stdlib.h>

#define K20_HEAD_MIN 16384u /* floor of the first read */
#define K20_SLACK     4096u /* margin over the last observed size */

static inline size_t kripta_k20_first_read(const pt_worker_scratch *sc, size_t full_read) {
    size_t want = sc->k20_hint ? sc->k20_hint : (size_t)K20_HEAD_MIN;
    if (want < K20_HEAD_MIN) want = K20_HEAD_MIN;
    return want < full_read ? want : full_read;
}

/* used = header bytes + stream bytes of the ObjStm just read. Only a size
 * hint: it never affects which bytes are parsed, only how many are fetched
 * by the first of the (already existing) two preads. */
static inline void kripta_k20_learn(pt_worker_scratch *sc, size_t used, size_t cap) {
    size_t h;
    if (used >= cap || cap - used <= (size_t)K20_SLACK + 4095u) {
        h = cap;
    } else {
        h = (used + K20_SLACK + 4095u) & ~(size_t)4095u;
        if (h > cap) h = cap;
    }
    if (h < K20_HEAD_MIN) h = K20_HEAD_MIN;
    sc->k20_hint = h;
}

#ifdef KRIPTA_K20_DIAG
#define K20_DIAG_ADD(field, v) ((field) += (unsigned long long)(v))
#else
#define K20_DIAG_ADD(field, v) ((void)0)
#endif

#ifdef KRIPTA_K20_CHECK
typedef struct {
    int64_t n_objs, first_off, slen;
    size_t eol;
    bool has_filter, is_flate;
} kripta_k20_hdr;

static void kripta_k20_check_fail(int stm_num, const char *why) {
    fprintf(stderr, "K20 CHECK MISMATCH stm=%d: %s\n", stm_num, why);
    abort();
}

static void kripta_k20_compare(const kripta_k20_hdr *s, int stm_num,
                               int64_t n_objs, int64_t first_off, int64_t slen,
                               size_t eol, bool has_filter, bool is_flate) {
    if (s->n_objs != n_objs || s->first_off != first_off || s->slen != slen ||
        s->eol != eol || s->has_filter != has_filter || s->is_flate != is_flate) {
        kripta_k20_check_fail(stm_num, "short-prefix header differs from full read");
    }
}
#define K20_CHECK_ON_FAIL() \
    do { if (k20_checking) kripta_k20_check_fail(stm_num, "full read rejected an accepted short prefix"); } while (0)
#else
#define K20_CHECK_ON_FAIL() ((void)0)
#endif

/* Header-parse failure. With a short prefix: retry with the original full
 * read (goto k20_read). Otherwise: exactly the original "return false". */
#define K20_HDR_FAIL() do {                                      \
        if (k20_small) {                                         \
            k20_small = false;                                   \
            init_read = k20_full_read;                           \
            K20_DIAG_ADD(sc->k20_retry, 1);                      \
            goto k20_read;                                       \
        }                                                        \
        K20_CHECK_ON_FAIL();                                     \
        return false;                                            \
    } while (0)

#endif /* KRIPTA_K20_INC */
