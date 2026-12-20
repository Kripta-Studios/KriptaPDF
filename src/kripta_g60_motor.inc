/* SPDX-License-Identifier: AGPL-3.0-only */
/* G60/G61/G62 (Kripta Studios, 2026-12-18): enganche de la tubería continua en la ruta de la
 * imagen gigante de bp_stream.c. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * bp_stream.c lo incluye solo con KRIPTA_G60, justo antes de bp_render_giant_par_flate, que lo
 * llama en lugar de bp_par_flate_run cuando aplica (y si no, devuelve 1 sin haber tocado nada).
 *
 * G60: decodifica con kripta_g60_flujo.inc y suma por cajas en piezas de 8 KiB resueltas.
 * G61: igual, pero suma directamente los símbolos de 16 bits con la tabla de la ventana.
 * G62: G60 con filtro de área exacta (solo si la imagen cae en una rejilla entera del destino).
 * Las cajas de G60/G61 son los tramos [span_s, span_e) que ya calculó bp_compute_axis_spans
 * para este ctx, y la fila de salida de cada fila fuente se calcula con la misma expresión
 * que bp_par_process_row; la celda se compone con el mismo bp_composite_accum_row. */
#ifndef BP_G60_MOTOR_INC
#define BP_G60_MOTOR_INC

#if defined(KRIPTA_G61) && !defined(KRIPTA_G60)
#error "KRIPTA_G61 requiere KRIPTA_G60"
#endif
#if defined(KRIPTA_G62) && !defined(KRIPTA_G60)
#error "KRIPTA_G62 requiere KRIPTA_G60"
#endif
#if defined(KRIPTA_G61) && defined(KRIPTA_G62)
#error "KRIPTA_G61 y KRIPTA_G62 son variantes excluyentes"
#endif

#define G60_PREAD(fd, dst, n, off) bp_pread_fd((fd), (dst), (n), (off))
#include "kripta_g60_flujo.inc"
#include "kripta_g60_caja.inc"

static void bp_g60_componer(void *user, int dy, const uint64_t *celdas) {
    bp_par_render_ctx *c = (bp_par_render_ctx *)user;
    bp_composite_accum_row(c->surf, c->dy0 + dy, c->dx0, c->dst_w, celdas, c->info, c->alpha, c->bm,
                           c->apply_decode);
}

/* Misma expresión, mismos operandos y mismos tipos que bp_par_process_row (single_row_accum),
 * fila a fila y fuera de línea para que el compilador no la reescriba dentro de un bucle. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static int bp_g60_dy_fila(const bp_par_render_ctx *c, int64_t r) {
    double v = 1.0 - ((double)r + 0.5) / (double)c->info->img_h;
    double py = c->ctm.d * v + c->ctm.f;
    int dy = (int)floor(py) - c->dy0;
    return (dy >= 0 && dy < c->dst_h) ? dy : -1;
}

#if defined(KRIPTA_G62)
static int bp_g62_entero(double x, int64_t *out) {
    double r = floor(x + 0.5);
    if (!(fabs(x - r) <= 1e-6 * (fabs(x) > 1.0 ? fabs(x) : 1.0))) return 0;
    *out = (int64_t)r;
    return 1;
}
#endif

/* 0 hecho, -1 error, 1 no aplica (no se ha leído ni compuesto nada). */
static int bp_g60_intentar(bp_par_render_ctx *ctx, bp_doc *doc, size_t off, size_t src_len, bool use_pread,
                           int nthreads) {
    const bp_image_info *info = ctx->info;
    if (!ctx->single_row_accum || !ctx->span_s || !ctx->span_e) return 1;
    if (info->bpc != 8) return 1;
    if (!((info->cs_type == BP_CS_RGB && info->comps == 3) || (info->cs_type == BP_CS_GRAY && info->comps == 1)))
        return 1;
    if (nthreads < 2 || ctx->dst_w <= 0 || ctx->dst_h <= 0) return 1;
    if (info->img_w <= 0 || info->img_h <= 0 || info->img_w >= INT32_MAX || info->img_h >= INT32_MAX) return 1;
    if (nthreads > G60_MAX_HILOS) nthreads = G60_MAX_HILOS;
    const int64_t W = info->img_w, H = info->img_h;

    g60_caja caja;
    memset(&caja, 0, sizeof(caja));
    caja.modo = G60_CAJA_KRET;
    caja.comps = info->comps;
    caja.hilos = 0;
    caja.row_bytes = ctx->row_bytes;
    caja.img_w = W;
    caja.img_h = H;
    caja.dst_w = ctx->dst_w;
    caja.dst_h = ctx->dst_h;
    caja.componer = bp_g60_componer;
    caja.ctx = ctx;

    int32_t *box_of = (int32_t *)malloc((size_t)W * sizeof(int32_t));
    int32_t *run_end = (int32_t *)malloc((size_t)W * sizeof(int32_t));
    int32_t *dyt = (int32_t *)malloc((size_t)H * sizeof(int32_t));
    uint32_t *ancho = (uint32_t *)malloc((size_t)ctx->dst_w * sizeof(uint32_t));
    uint32_t *wa = NULL, *wy = NULL;
    uint8_t *valida = NULL;
    int rc = 1;
    uint64_t parar = ctx->stop_out_bytes;
    int64_t filas_lim = ctx->r_vis_max;
    if (!box_of || !run_end || !dyt || !ancho) {
        rc = -1;
        goto fin;
    }

#if defined(KRIPTA_G62)
    {
        /* Rejilla entera: la imagen cubre [e, e + a) x [f + d, f) con a, -d, e, f enteros,
         * a > 0, d < 0 (fila 0 arriba), reducción en los dos ejes y sin /Decode. Si no, G60. */
        int64_t a, d, e, f;
        if (!ctx->apply_decode && bp_g62_entero(ctx->ctm.a, &a) && bp_g62_entero(ctx->ctm.d, &d) &&
            bp_g62_entero(ctx->ctm.e, &e) && bp_g62_entero(ctx->ctm.f, &f) && a > 0 && d < 0 && a <= W && -d <= H &&
            (uint64_t)W * (uint64_t)H <= (UINT64_MAX / 2u - 1u) / 255u / (uint64_t)a) {
            wa = (uint32_t *)malloc((size_t)W * sizeof(uint32_t));
            wy = (uint32_t *)malloc((size_t)H * sizeof(uint32_t));
            valida = (uint8_t *)malloc((size_t)ctx->dst_w);
            if (!wa || !wy || !valida) {
                rc = -1;
                goto fin;
            }
            const int64_t ow = a, oh = -d;
            const int64_t base_x = e - ctx->dx0, base_y = f + d - ctx->dy0;
            g60_caja_eje_area(W, ow, (int)base_x, box_of, wa);
            g60_caja_tramos_area(W, (uint32_t)ow, box_of, wa, run_end);
            g60_caja_eje_area(H, oh, (int)base_y, dyt, wy);
            for (int dx = 0; dx < ctx->dst_w; dx++) {
                int64_t X = (int64_t)dx - base_x;
                valida[dx] = (uint8_t)(X >= 0 && X < ow);
            }
            /* filas que tocan alguna fila de salida visible */
            int64_t i_hi = (int64_t)ctx->dst_h - base_y;
            if (i_hi > oh) i_hi = oh;
            int64_t jmax = i_hi <= 0 ? 0 : (i_hi * H + oh - 1) / oh;
            if (jmax > H) jmax = H;
            filas_lim = jmax;
            parar = (uint64_t)jmax * (uint64_t)ctx->row_bytes;
            caja.modo = G60_CAJA_AREA;
            caja.ow = (uint32_t)ow;
            caja.oh = (uint32_t)oh;
            caja.wa = wa;
            caja.wy = wy;
            caja.valida = valida;
            if (parar == 0) {
                rc = 0; /* nada visible */
                goto fin;
            }
        }
    }
#endif
    if (caja.modo == G60_CAJA_KRET) {
        if (!g60_caja_columnas_kret(W, ctx->dst_w, ctx->span_s, ctx->span_e, box_of, run_end, ancho)) goto fin;
        for (int64_t r = 0; r < H; r++) dyt[r] = r < filas_lim ? bp_g60_dy_fila(ctx, r) : -1;
        caja.ancho = ancho;
    }
    caja.box_of = box_of;
    caja.run_end = run_end;
    caja.dyt = dyt;
    caja.filas_lim = filas_lim;
    caja.hilos = nthreads;
    if (g60_caja_iniciar(&caja) != 0) {
        rc = -1;
        goto fin;
    }

    g60_cfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.fd = use_pread ? doc->fd : -1;
    cfg.src = use_pread ? NULL : doc->data + off;
    cfg.pos = use_pread ? (int64_t)off : 0;
    cfg.len = (int64_t)src_len;
    cfg.hilos = nthreads;
    cfg.parar = parar;
    cfg.mapa8 = g60_caja_mapa8;
#if defined(KRIPTA_G61)
    cfg.mapa16 = g60_caja_mapa16;
#endif
    cfg.fin_parte = g60_caja_fin_parte;
    cfg.ctx = &caja;
    uint64_t total = 0;
    rc = g60_flujo(&cfg, &total);
    if (rc == 0) {
        /* Un flujo válido más corto que la imagen deja filas de salida incompletas: se componen
         * con lo recibido (K0 compone también las suyas; ver PLAN.md, diferencia conocida). */
        (void)g60_caja_terminar(&caja, 1);
        if (atomic_load(&caja.error)) rc = -1;
    } else if (rc < 0) {
        (void)g60_caja_terminar(&caja, 0);
    }
#ifdef KRIPTA_G60_DIAG
    fprintf(stderr, "G60: modo=%s total=%llu parar=%llu rc=%d\n", caja.modo == G60_CAJA_AREA ? "area" : "kret",
            (unsigned long long)total, (unsigned long long)parar, rc);
#endif
fin:
    g60_caja_liberar(&caja);
    free(box_of);
    free(run_end);
    free(dyt);
    free(ancho);
    free(wa);
    free(wy);
    free(valida);
    return rc;
}

#endif /* BP_G60_MOTOR_INC */
