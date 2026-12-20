/* SPDX-License-Identifier: AGPL-3.0-only */
/* BG1 (Kripta Studios, 2026-12-18; babel_guiones_bg1/RESULTADO.md): tubería por franjas del lienzo
 * diferido. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/bp_render.c lo incluye solo con
 * KRIPTA_B1 o KRIPTA_GU1, después de bp_conv_worker.
 *
 * Cada franja de KRIPTA_BG1_FILAS filas: (1) el fondo, con el mismo valor en cada píxel que el
 * bucle de bp_render_page; (2) las operaciones guardadas, en su orden, restringidas a sus filas
 * (los trazos con bp_rast_bg1_franja, los patrones con bp_pat_worker); (3) si es el final del
 * contenido, bp_conv_worker sobre sus píxeles. Las franjas son disjuntas y las toma el primer hilo
 * libre del grupo de V4P (contador atómico), así que la franja cabe en la caché mientras se pinta y
 * los núcleos lentos no retrasan a los rápidos. Ningún paso lee filas de otra franja. */
#ifndef BP_BG1_TUB_INC
#define BP_BG1_TUB_INC

#if defined(KRIPTA_BG1_DIAG)
#include <time.h>
static double bp_bg1_diag_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec * 1e-6;
}
#endif

typedef struct bp_bg1_tub {
    bp_bg1_lienzo *ld;
    int filas, nb;
    bool fondo, final;
    int sig;   /* siguiente franja (atómico) */
    int sig_t; /* siguiente trazo de las sumas previas (atómico) */
#if defined(KRIPTA_BG1_DIAG)
    double t_lanz;
#endif
} bp_bg1_tub;

static void *bp_bg1_tub_snap(void *arg) {
#if defined(KRIPTA_GU1)
    bp_bg1_tub *tb = (bp_bg1_tub *)arg;
    bp_bg1_lienzo *ld = tb->ld;
    for (;;) {
        int i0 = __atomic_fetch_add(&tb->sig_t, 16, __ATOMIC_RELAXED);
        if (i0 >= ld->n) break;
        int i1 = i0 + 16 < ld->n ? i0 + 16 : ld->n;
        for (int i = i0; i < i1; i++) {
            if (ld->it[i].tipo == 1) bp_rast_bg1_snap(&ld->it[i].g, tb->filas);
        }
    }
#else
    (void)arg;
#endif
    return NULL;
}

#if defined(KRIPTA_B2) && defined(KRIPTA_B1)
static void bp_b2_conv8(const float *src, uint8_t *dst, size_t npx) {
    bp_conv_job job = {src, dst, 0, npx};
    bp_conv_worker(&job);
}

/* B2 (Kripta Studios, 2026-12-19): franja directa. Si la última operación que toca la franja es un
 * relleno con periodo que escribe todos sus píxeles opacos (bp_b2_patron_opaco), lo anterior (fondo y
 * operaciones) queda tapado y cada píxel termina en bp_conv_worker(r, g, b, 1) de su fase: se copian
 * las filas del periodo ya convertido a la salida, sin pasar por float. Mismos bytes. */
static bool bp_b2_franja_directa(bp_bg1_tub *tb, int Y0, int Y1) {
    bp_bg1_lienzo *ld = tb->ld;
    const bp_surface *surf = ld->surf;
    int k = ld->n - 1;
    while (k >= 0 && (ld->it[k].y1 <= Y0 || ld->it[k].y0 >= Y1)) k--;
    if (k < 0 || ld->it[k].tipo != 2) return false;
    int px0, py0, P, Q;
    const uint8_t *per8 = bp_b2_patron_opaco(ld->it[k].pj, surf, Y0, Y1, &px0, &py0, &P, &Q);
    if (!per8) return false;
    const int w = surf->w;
    int fx = (0 - px0) % P;
    if (fx < 0) fx += P;
    for (int y = Y0; y < Y1; y++) {
        int fy = (y - py0) % Q;
        if (fy < 0) fy += Q;
        const uint8_t *fila = per8 + (size_t)fy * (size_t)P * 4u;
        uint8_t *d = ld->rgba_out + (size_t)y * (size_t)w * 4u;
        int x = 0, q = fx;
        while (x < w) {
            int n = P - q;
            if (n > w - x) n = w - x;
            memcpy(d + (size_t)x * 4u, fila + (size_t)q * 4u, (size_t)n * 4u);
            x += n;
            q = 0;
        }
    }
    return true;
}
#endif

static void *bp_bg1_tub_franjas(void *arg) {
    bp_bg1_tub *tb = (bp_bg1_tub *)arg;
    bp_bg1_lienzo *ld = tb->ld;
    bp_surface *surf = ld->surf;
    const int w = surf->w, h = surf->h;
    /* Al final del contenido nadie más va a leer la superficie de la página: cada hilo pinta sus
     * franjas en un teselo propio de filas x w píxeles (en la caché), y la superficie de la página
     * (16 MiB a 1000 px) no se llega a tocar, ni a fallar sus páginas de memoria. El teselo se ve
     * con las coordenadas de la página: ts.rgba apunta filas*Y0 píxeles antes del teselo (aritmética
     * de enteros: el motor solo indexa las filas [Y0, Y1) de la franja). Sin memoria, la página. */
#if defined(KRIPTA_BG1_DIAG)
    double bg1_ti = bp_bg1_diag_ms();
    int bg1_nb = 0;
#endif
    float *tile = NULL;
    if (tb->final) tile = (float *)malloc((size_t)tb->filas * (size_t)w * 4u * sizeof(float));
    for (;;) {
        int b = __atomic_fetch_add(&tb->sig, 1, __ATOMIC_RELAXED);
        if (b >= tb->nb) break;
#if defined(KRIPTA_BG1_DIAG)
        bg1_nb++;
#endif
        int Y0 = b * tb->filas;
        int Y1 = Y0 + tb->filas < h ? Y0 + tb->filas : h;
#if defined(KRIPTA_B2) && defined(KRIPTA_B1)
        if (tb->final && bp_b2_franja_directa(tb, Y0, Y1)) continue;
#endif
        bp_surface ts = *surf;
        if (tile) {
            ts.rgba = (float *)(void *)((uintptr_t)tile - (uintptr_t)((size_t)Y0 * (size_t)w * 4u * sizeof(float)));
        }
        if (tb->fondo) {
            float *rgba_f = ts.rgba;
            const float *bg = ld->bg;
            size_t i0 = (size_t)Y0 * (size_t)w, i1 = (size_t)Y1 * (size_t)w;
            for (size_t i = i0; i < i1; i++) {
                rgba_f[i * 4u + 0u] = bg[0];
                rgba_f[i * 4u + 1u] = bg[1];
                rgba_f[i * 4u + 2u] = bg[2];
                rgba_f[i * 4u + 3u] = bg[3];
            }
        }
        for (int k = 0; k < ld->n; k++) {
            bp_bg1_item *it = &ld->it[k];
            if (it->y1 <= Y0 || it->y0 >= Y1) continue;
#if defined(KRIPTA_GU1)
            if (it->tipo == 1) bp_rast_bg1_franja(&ts, &it->t, &it->g, tb->filas, Y0, Y1);
#endif
#if defined(KRIPTA_B1)
            if (it->tipo == 2) bp_bg1_patron_franja(it->pj, &ts, Y0, Y1);
#endif
        }
        if (tb->final) {
            bp_conv_job job = {ts.rgba, ld->rgba_out, (size_t)Y0 * (size_t)w, (size_t)Y1 * (size_t)w};
            bp_conv_worker(&job);
        }
    }
    free(tile);
#if defined(KRIPTA_BG1_DIAG)
    fprintf(stderr, "[BG1] hilo arranca=%.3f termina=%.3f franjas=%d\n", bg1_ti - tb->t_lanz, bp_bg1_diag_ms() - tb->t_lanz, bg1_nb);
#endif
    return NULL;
}


static void bp_bg1_vaciar(bp_bg1_lienzo *ld, bool final) {
#if defined(KRIPTA_BG1_DIAG)
    double bg1_t0 = bp_bg1_diag_ms(), bg1_t1 = bg1_t0;
    int bg1_n = ld->n;
#endif
    bp_surface *surf = ld->surf;
    const int filas = KRIPTA_BG1_FILAS;
    bp_bg1_tub tb;
    memset(&tb, 0, sizeof(tb));
    tb.ld = ld;
    tb.filas = filas;
    tb.nb = (surf->h + filas - 1) / filas;
    tb.fondo = ld->pendiente;
    tb.final = final && ld->rgba_out != NULL;
    int nt = ld->num_threads;
    if (nt > 64) nt = 64; /* el tope de bp_v4_lanzar */
    if (nt > tb.nb) nt = tb.nb;
    if (nt < 1) nt = 1;

    double *snaps = NULL;
#if defined(KRIPTA_GU1)
    /* Geometría de cada trazo (en serie, es poco) y sus sumas por fila (en paralelo por trazos). */
    size_t nsnap = 0;
    for (int k = 0; k < ld->n; k++) {
        bp_bg1_item *it = &ld->it[k];
        if (it->tipo != 1) continue;
        int ns = bp_rast_bg1_geo(surf, &it->t, filas, &it->g);
        if (it->g.tipo == 2) {
            it->y0 = it->g.by0;
            it->y1 = it->g.by1;
        } else if (it->g.tipo == 0) {
            it->y0 = it->y1 = 0;
        }
        nsnap += (size_t)ns * 2u;
    }
    if (nsnap > 0) {
        /* Sin memoria para las sumas, snap queda a NULL y cada franja repite las sumas como V4G
         * (bp_v4g_segmento): la misma salida, más lenta. */
        snaps = (double *)malloc(nsnap * sizeof(double));
        if (snaps) {
            size_t off = 0;
            for (int k = 0; k < ld->n; k++) {
                bp_bg1_item *it = &ld->it[k];
                if (it->tipo != 1 || it->g.tipo != 2) continue;
                it->g.snap = snaps + off;
                off += (size_t)(((it->g.by1 - 1) / filas - it->g.by0 / filas + 1) * 2);
            }
            bp_v4_lanzar(bp_bg1_tub_snap, &tb, 0, nt);
        }
    }
#endif
#if defined(KRIPTA_BG1_DIAG)
    bg1_t1 = bp_bg1_diag_ms();
    tb.t_lanz = bg1_t1;
#endif
    bp_v4_lanzar(bp_bg1_tub_franjas, &tb, 0, nt);
#if defined(KRIPTA_BG1_DIAG)
    fprintf(stderr, "[BG1] vaciar final=%d fondo=%d items=%d franjas=%d hilos=%d prep=%.3f franjas_ms=%.3f\n",
            (int)tb.final, (int)tb.fondo, bg1_n, tb.nb, nt, bg1_t1 - bg1_t0, bp_bg1_diag_ms() - bg1_t1);
#endif

    free(snaps);
    for (int k = 0; k < ld->n; k++) {
#if defined(KRIPTA_B1)
        if (ld->it[k].tipo == 2) {
            bp_bg1_patron_liberar(ld->it[k].pj);
            free(ld->it[k].clip);
        }
#endif
    }
    ld->n = 0;
    ld->clip_bytes = 0;
    ld->pendiente = false;
    if (tb.final) ld->convertido = true;
}

#endif /* BP_BG1_TUB_INC */
