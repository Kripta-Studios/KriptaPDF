/* SPDX-License-Identifier: AGPL-3.0-only */
/* Kripta Studios, 2026-12-18: contribución de optimización K16 (-DKRIPTA_K16):
 * campos opcionales min_sub_chunk / max_chunk_out / chunk_out_init y contrato
 * de vida de punteros de on_chunk documentado. Sin la macro: idéntico al original. */
#include "kripta_profile.h" /* KX: perfil por host (Kripta Studios, 2026-12-18) */
#ifndef BP_PAR_FLATE_H
#define BP_PAR_FLATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Callback invoked IN PARALLEL across worker threads for each resolved chunk in a wave.
 * global_off: exact uncompressed byte offset from the start of the stream.
 * data, len:  resolved uncompressed bytes for this chunk (valid until callback returns).
 * Return 0 on success, non-zero to abort stream. */
/* KRIPTA_K16 lifetime note (used by bp_render.c K16 producer): `data` points into the
 * per-chunk out_buf / spec_buf of the pool. Those buffers are not written, freed or
 * realloc'ed between the CONSUME phase of a wave and the return of on_wave for that
 * same wave (the post-wave shrink realloc runs after on_wave; the next DECODE phase
 * starts after that). Hence a caller may keep (global_off, data, len) from on_chunk
 * and read the bytes inside on_wave of the SAME wave, never later. */
typedef int (*bp_par_flate_chunk_fn)(int thread_idx, uint64_t global_off,
                                     const uint8_t *data, size_t len, void *ctx);

/* Optional callback invoked on the coordinating thread at the end of each wave
 * (after all parallel on_chunk callbacks for that wave have finished).
 * total_out_so_far: exact cumulative uncompressed bytes decoded across all waves so far. */
typedef int (*bp_par_flate_wave_fn)(uint64_t total_out_so_far, void *ctx);

typedef struct bp_par_flate_opts {
    const uint8_t *src;      /* Non-NULL if reading from memory */
    int fd;                  /* >= 0 if reading via pread */
    size_t file_off;         /* Stream start offset in fd */
    size_t src_len;          /* Total compressed zlib stream length */
    bool use_pread;
    bool work_steal;         /* True if on_chunk(tid, ...) may be called multiple times per tid per wave */
    int num_threads;         /* Desired worker threads (clamped to 1..32) */
    size_t chunk_comp_bytes; /* Compressed bytes per thread per wave (0 -> default 2 MiB) */
    bp_par_flate_chunk_fn on_chunk;
    bp_par_flate_wave_fn  on_wave;
    void *ctx;
#ifdef KRIPTA_K25
    /* Kripta Studios K25 (2026-12-18), optimizacion de reparto del CONSUME.
     * 0 (valor por defecto con memset / inicializador designado) = comportamiento K0.
     * != 0: el consumidor declara que on_chunk acepta que un chunk resuelto llegue
     * partido en varias llamadas, en cualquier orden y en paralelo, siempre que todo
     * corte INTERIOR nuevo caiga en un global_off multiplo de este valor (fila).
     * Solo tiene efecto con work_steal. */
    size_t split_row_bytes;
#endif
#ifdef KRIPTA_K16
    /* All three default to the original behaviour when 0 (every other caller memsets
     * or designated-initialises opts, so they keep exactly the original path). */
    size_t min_sub_chunk;    /* Floor for the per-chunk compressed size (0 -> 256 KiB) */
    size_t max_chunk_out;    /* Per-chunk decoded-size ceiling; exceeding it fails the
                              * run with -1 so the caller can degrade (0 -> unlimited) */
    size_t chunk_out_init;   /* First out_buf allocation per chunk (0 -> 2 MiB) */
#endif
} bp_par_flate_opts;

/* Wave-based parallel RFC 1951 DEFLATE decompressor (for standard zlib streams).
 * Returns:
 *   0 on success (entire stream decoded),
 *   1 if stream is not suitable for parallel decode (caller should fallback cleanly),
 *  -1 on error or callback abort. */
int bp_par_flate_run(const bp_par_flate_opts *opts, uint64_t *total_out_bytes);

#endif /* BP_PAR_FLATE_H */
