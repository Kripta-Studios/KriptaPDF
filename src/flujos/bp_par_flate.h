/* SPDX-License-Identifier: AGPL-3.0-only */
/* Parallel DEFLATE for zlib streams, decoded in waves of chunks. Derived work of
 * Kret-PDF-Engine v0.1.0 (5b32cff, no0bie), modified by Kripta Studios in 2026. */
#include "kripta_profile.h"
#ifndef BP_PAR_FLATE_H
#define BP_PAR_FLATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Callback invoked IN PARALLEL across worker threads for each resolved chunk in a wave.
 * global_off: exact uncompressed byte offset from the start of the stream.
 * data, len:  resolved uncompressed bytes for this chunk. They stay valid until on_wave
 *             returns for the SAME wave (until this callback returns, if there is no
 *             on_wave), never later: the next wave reuses the buffers.
 * Return 0 on success, non-zero to abort stream. */
typedef int (*bp_par_flate_chunk_fn)(int thread_idx, uint64_t global_off,
                                     const uint8_t *data, size_t len, void *ctx);

/* Optional callback invoked on the coordinating thread at the end of each wave
 * (after all parallel on_chunk callbacks for that wave have finished).
 * total_out_so_far: exact cumulative uncompressed bytes decoded across all waves so far.
 * Return 0 to go on, 2 to stop here (bp_par_flate_run returns 0), anything else to abort. */
typedef int (*bp_par_flate_wave_fn)(uint64_t total_out_so_far, void *ctx);

typedef struct bp_par_flate_opts {
    const uint8_t *src;      /* Non-NULL if reading from memory */
    int fd;                  /* >= 0 if reading via pread */
    size_t file_off;         /* Stream start offset in fd */
    size_t src_len;          /* Total compressed zlib stream length */
    bool use_pread;
    bool work_steal;         /* True if on_chunk(tid, ...) may be called multiple times per tid per wave.
                              * Only used with 4 threads or more. */
    int num_threads;         /* Desired worker threads (at most 32 are used; at least 2 needed) */
    size_t chunk_comp_bytes; /* Compressed bytes per thread per wave (0 -> default 1 MiB) */
    bp_par_flate_chunk_fn on_chunk;
    bp_par_flate_wave_fn  on_wave;
    void *ctx;
#ifdef KRIPTA_K25
    /* 0: cada chunk llega entero, en una sola llamada a on_chunk.
     * != 0: el consumidor declara que on_chunk acepta que un chunk resuelto llegue
     * partido en varias llamadas, en cualquier orden y en paralelo, siempre que todo
     * corte INTERIOR caiga en un global_off múltiplo de este valor (fila).
     * Solo tiene efecto con work_steal. */
    size_t split_row_bytes;
#endif
} bp_par_flate_opts;

/* Wave-based parallel RFC 1951 DEFLATE decompressor (for standard zlib streams).
 * Returns:
 *   0 on success (entire stream decoded, or on_wave asked to stop),
 *   1 if not suitable for parallel decode: fewer than 2 threads, stream shorter than two
 *     chunks, or a header that is not zlib or asks for a dictionary. No callback called,
 *  -1 on error or callback abort. Callbacks may have been called.
 * total_out_bytes may be NULL. The Adler-32 trailer is not checked. */
int bp_par_flate_run(const bp_par_flate_opts *opts, uint64_t *total_out_bytes);

#endif /* BP_PAR_FLATE_H */
