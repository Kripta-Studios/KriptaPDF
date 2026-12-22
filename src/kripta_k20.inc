/* SPDX-License-Identifier: AGPL-3.0-only
 * K20: right-sized first read of each ObjStm in worker_scan_objstm_pread.
 * Kripta Studios, 2026. Derived work of Kret-PDF-Engine v0.1.0 (5b32cff,
 * no0bie), AGPL-3.0-only. Included only from bp_pdf.c.
 *
 * The full prefix to parse the stream header is min(256 KiB, rest of file), or
 * 64 KiB with a small memory budget, far more than a typical ObjStm (dictionary
 * + data) takes. K20 reads a per-worker learned prefix instead (previous object
 * size rounded up + slack, at least 16 KiB, never more than the full prefix).
 * The second pread fetches whatever is left of the stream.
 *
 * Equivalence: the header parser only consults bytes below its length bound.
 * Every way of reaching the bound ends in a failure of the parse, except the
 * one-byte CR/CRLF lookahead after "stream". K20 therefore accepts a short
 * prefix only if the parse succeeds AND the data offset (eol) lies strictly
 * inside it. Any failure goes back to the full-length read and
 * parse before anything is decoded or published (K20_HDR_FAIL).
 */

#define K20_HEAD_MIN 16384u /* floor of the first read */
#define K20_SLACK     4096u /* margin over the last observed size */

static inline size_t kripta_k20_first_read(const pt_worker_scratch *sc, size_t full_read) {
    size_t want = sc->k20_hint ? sc->k20_hint : (size_t)K20_HEAD_MIN;
    if (want < K20_HEAD_MIN) want = K20_HEAD_MIN;
    return want < full_read ? want : full_read;
}

/* used = header bytes + stream bytes of the ObjStm just read. Only a size
 * hint: it never affects which bytes are parsed, only how many are fetched
 * by the first of the two preads. */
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

/* Header-parse failure. With a short prefix, retry with the full read
 * (goto k20_read); otherwise, return false. */
#define K20_HDR_FAIL() do {                                      \
        if (k20_small) {                                         \
            k20_small = false;                                   \
            init_read = k20_full_read;                           \
            goto k20_read;                                       \
        }                                                        \
        return false;                                            \
    } while (0)
