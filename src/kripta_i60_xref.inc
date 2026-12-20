/* SPDX-License-Identifier: AGPL-3.0-only */
/* I60_XREF (Kripta Studios, 2026-12-18): el stream XRef grande se descomprime con la tubería
 * continua de G60 (src/kripta_g60_flujo.inc) en lugar de bp_par_flate_run, y sus partes se
 * entregan, en cualquier orden y desde cualquier hilo, al mismo bp_xref_par_on_chunk de K0.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie), AGPL-3.0-only. src/bp_pdf.c lo incluye
 * solo con KRIPTA_I60_XREF (src/kripta_profile.h, rama Mac arm64).
 *
 * Procedencia. Kret ya lee la XRef por partes en paralelo (bp_xref_par_*, con cosido de las
 * entradas partidas en bp_xref_par_submit_frag). Lo que se toma de Quijote 2 v2.0.0
 * (github.com/DVerdeV/quijote@76eb41b, src/fichero.c, xref_stream()/mapa_xref(); MIT,
 * Copyright (c) 2026 Damián Verde (DVerdeV)) es la idea de alimentar ese reparto con la
 * tubería sin oleadas; el código de la tubería es el de G60 (reimplementación propia).
 *
 * Igualdad con K0. El flujo descomprimido es único, bp_xref_par_on_chunk no depende del orden
 * ni del tamaño de las partes (las entradas partidas se cosen por índice de entrada) y el
 * llamador decide con prc y total_out exactamente igual que con bp_par_flate_run:
 *   1  no aplica (cabecera zlib con FDICT, ventana > 32 KiB, menos de 2 hilos): no se ha
 *      llamado a nada y el llamador usa bp_par_flate_run como siempre;
 *   0  flujo completo hasta el bloque final; total_out = bytes descomprimidos;
 *  -1  datos no válidos o una entrada rechazada por on_chunk: el llamador sigue por la ruta
 *      en serie de K0, igual que cuando bp_par_flate_run devuelve -1. */
#ifndef BP_I60_XREF_INC
#define BP_I60_XREF_INC

#ifndef G60_PREAD
#define G60_PREAD(fd, dst, n, off) bp_pread_fd((fd), (dst), (n), (off))
#endif
#include "kripta_g60_flujo.inc"

static int bp_i60_xref_mapa(void *ctx, int hilo, uint64_t pos, const uint8_t *p, size_t n) {
    return bp_xref_par_on_chunk(hilo, pos, p, n, ctx) == 0 ? 0 : -1;
}

static int bp_i60_xref_flujo(const bp_par_flate_opts *o, bp_xref_par_ctx *xc, uint64_t *total_out) {
    g60_cfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    if (o->use_pread) {
        cfg.fd = o->fd;
        cfg.pos = (int64_t)o->file_off;
    } else {
        cfg.fd = -1;
        cfg.src = o->src;
        cfg.pos = 0;
    }
    cfg.len = (int64_t)o->src_len;
    cfg.hilos = o->num_threads;
    cfg.mapa8 = bp_i60_xref_mapa;
    cfg.ctx = xc;
#if defined(KRIPTA_I60_ZONA_KIB)
    /* Ronda 2 (Kripta Studios, 2026-12-18; ronda2/PLAN.md §2): sobre G64 la zona por defecto de
     * g60_flujo es KRIPTA_G60_ZONA_KIB = 1024 (G63); I60_XREF se midió con la de G61 (256). Esta
     * macro fija la zona solo para el stream XRef. Solo cambia el reparto: el flujo y lo que recibe
     * bp_xref_par_on_chunk son los mismos. */
#if KRIPTA_I60_ZONA_KIB < 64 || KRIPTA_I60_ZONA_KIB > 4096
#error "KRIPTA_I60_ZONA_KIB fuera de [64, 4096]"
#endif
    cfg.zona = (size_t)KRIPTA_I60_ZONA_KIB * 1024u;
#endif
    return g60_flujo(&cfg, total_out);
}

#endif /* BP_I60_XREF_INC */
