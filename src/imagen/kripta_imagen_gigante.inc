/* SPDX-License-Identifier: AGPL-3.0-only */
/* G60 (Kripta Studios, 2026-12-18): enganche de la tubería continua en la ruta de la
 * imagen gigante de bp_stream.c. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * bp_stream.c lo incluye solo con KRIPTA_G60, justo antes de bp_render_giant_par_flate, que lo
 * llama en lugar de bp_par_flate_run cuando aplica (y si no, devuelve 1 sin haber tocado nada).
 *
 * Decodifica con kripta_deflate_tuberia.inc y suma por cajas con kripta_imagen_gigante_caja.inc lo que va llegando; si la
 * imagen tiene predictor, entre los dos kripta_imagen_predictor.inc deshace las filas. Las columnas y las filas se reparten
 * entre las celdas con el mismo bp_reparto que bp_par_process_row y la celda se compone con el mismo bp_composite_accum_row. */
#ifndef BP_G60_MOTOR_INC
#define BP_G60_MOTOR_INC

#define G60_PREAD(fd, dst, n, off) bp_pread_fd((fd), (dst), (n), (off))
#include "flujos/kripta_deflate_tuberia.inc"
#include "imagen/kripta_imagen_gigante_caja.inc"

static void bp_g60_componer(void *user, int dy, const uint64_t *celdas) {
    bp_par_render_ctx *c = (bp_par_render_ctx *)user;
    if (c->info->predictor <= 1) c->pintadas[dy] = true; /* con predictor, lo que no sale se deshace (bp_pred_restaurar) */
    bp_composite_accum_row(c->surf, c->dy0 + dy, c->dx0, c->dst_w, celdas, c->info, c->alpha, c->bm,
                           c->apply_decode, c->reparto.cob);
}

#include "imagen/kripta_imagen_predictor.inc"

/* Las tablas de columnas de la caja a partir de las celdas del reparto. 0 si alguna columna entera cae en más de una
 * celda (ampliación horizontal): el llamador usa la ruta original. */
static int bp_g60_columnas(const bp_reparto *rp, int64_t img_w, int dst_w, g60_columna *col, uint64_t *ancho) {
    const bool al_reves = rp->ctm.a < 0.0;   /* de una columna partida se lee antes la celda de la derecha */
    const uint32_t uno = 1u << rp->bits;
    for (int64_t i = 0; i < img_w; i++) col[i] = (g60_columna){-1, 0, 0};
    for (int dx = 0; dx < dst_w; dx++) {
        const bp_reparto_col *c = &rp->cols[dx];
        ancho[dx] = (c->s < c->e ? (uint64_t)(c->e - c->s) << rp->bits : 0) + c->peso_izq + c->peso_der;
        for (int i = c->s; i < c->e; i++) {
            if (col[i].celda != -1) return 0;
            col[i].celda = dx;
        }
        if (c->izq >= 0) col[c->izq] = (g60_columna){al_reves ? dx : dx - 1, 0, al_reves ? uno - c->peso_izq : c->peso_izq};
        if (c->der >= 0) col[c->der] = (g60_columna){al_reves ? dx + 1 : dx, 0, al_reves ? c->peso_der : uno - c->peso_der};
    }
    for (int64_t i = img_w - 1; i >= 0; i--) {
        const bool sigue = i + 1 < img_w && !col[i].sig && col[i + 1].celda == col[i].celda;
        col[i].fin = sigue ? col[i + 1].fin : (int32_t)(i + 1);
    }
    return 1;
}

/* 0 hecho, -1 error, 1 no aplica (no se ha leído ni compuesto nada). Con predictor no hay error: lo que no sale deja la
 * superficie como estaba y devuelve 1. */
static int bp_g60_intentar(bp_par_render_ctx *ctx, bp_doc *doc, size_t off, size_t src_len, bool use_pread,
                           int nthreads) {
    const bp_image_info *info = ctx->info;
    const bool con_pred = info->predictor > 1, con_caja = ctx->single_row_accum;
    if (!con_caja && !(con_pred && ctx->transposed)) return 1;
    if (info->bpc != 8) return 1;
    const bool rgb = info->cs_type == BP_CS_RGB && info->comps == 3, gris = info->cs_type == BP_CS_GRAY && info->comps == 1;
    /* Con predictor las filas llegan enteras y las CMYK e indexadas pasan antes a RGB. */
    if (!rgb && !gris && !con_pred) return 1;
    if (con_pred && !bp_pred_dinamico(doc, off, src_len, use_pread)) return 1;
    if (con_pred) nthreads = bp_pred_hilos(info, ctx->row_bytes, nthreads);
    if (nthreads < 2 || ctx->dst_w <= 0 || ctx->dst_h <= 0) return 1;
    if (info->img_w <= 0 || info->img_h <= 0 || info->img_w >= INT32_MAX || info->img_h >= INT32_MAX) return 1;
    if (nthreads > G60_MAX_HILOS) nthreads = G60_MAX_HILOS;
    const int64_t W = info->img_w, H = info->img_h;

    g60_caja caja;
    memset(&caja, 0, sizeof(caja));
    caja.comps = gris ? 1 : 3;
    caja.row_bytes = (size_t)W * (size_t)caja.comps;
    caja.img_w = W;
    caja.img_h = H;
    caja.dst_w = ctx->dst_w;
    caja.dst_h = ctx->dst_h;
    caja.componer = bp_g60_componer;
    caja.bits = ctx->reparto.bits;
    caja.ctx = ctx;

    g60_columna *col = (g60_columna *)malloc((size_t)W * sizeof(g60_columna));
    int32_t *dyt = (int32_t *)malloc((size_t)H * sizeof(int32_t));
    uint32_t *sig = (uint32_t *)calloc((size_t)H, sizeof(uint32_t));
    uint64_t *ancho = (uint64_t *)malloc((size_t)ctx->dst_w * sizeof(uint64_t));
    bp_pred *pred = NULL;
    int rc = 1;
    uint64_t parar = ctx->stop_out_bytes;
    int64_t filas_lim = ctx->r_vis_max;
    if (!col || !dyt || !sig || !ancho) {
        rc = -1;
        goto fin;
    }

    if (con_caja && !bp_g60_columnas(&ctx->reparto, W, ctx->dst_w, col, ancho)) goto fin;
    for (int64_t r = 0; con_caja && r < H; r++) dyt[r] = r < filas_lim ? bp_reparto_fila(&ctx->reparto, r, &sig[r]) : -1;
    caja.ancho = ancho;
    caja.col = col;
    caja.paso = ctx->ctm.a < 0.0 ? -1 : 1;
    caja.dyt = dyt;
    caja.sig = sig;
    caja.filas_lim = filas_lim;
    caja.hilos = nthreads;
    if (con_caja && g60_caja_iniciar(&caja) != 0) {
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
    cfg.fin_parte = g60_caja_fin_parte;
    cfg.ctx = &caja;
    if (con_pred) {
        pred = (bp_pred *)malloc(sizeof(bp_pred));
        if (!pred) goto fin;
        if (!bp_pred_iniciar(pred, ctx, con_caja ? &caja : NULL, nthreads, filas_lim, doc->mem_budget_bytes)) goto fin;
        caja.componer = bp_pred_componer;
        caja.ctx = pred;
        parar = (uint64_t)filas_lim * pred->paso;
        cfg.parar = parar;
        cfg.zona = bp_pred_zona(src_len, nthreads);
        cfg.mapa8 = NULL;
        cfg.parte = bp_pred_parte;
        cfg.fin_parte = bp_pred_fin_parte;
        cfg.ctx = pred;
    }
    uint64_t total = 0;
    rc = g60_flujo(&cfg, &total);
    if (con_pred) {
        if (con_caja) g60_caja_terminar(&caja, 0, 0);
        else bp_pred_entregar(pred, nthreads);
        const bool bien = rc == 0 && total >= parar && !atomic_load(&caja.error);
        if (!bien) bp_pred_restaurar(pred);
        rc = bien ? 0 : 1;
    } else if (rc == 0) {
        /* Un flujo válido más corto que la imagen deja filas de salida incompletas: se componen
         * con lo recibido. */
        g60_caja_terminar(&caja, 1, (int64_t)(total / ctx->row_bytes));
        if (atomic_load(&caja.error)) rc = -1;
    } else if (rc < 0) {
        g60_caja_terminar(&caja, 0, 0);
    }
fin:
    if (con_pred && rc < 0) rc = 1;
    if (pred) bp_pred_liberar(pred);
    free(pred);
    g60_caja_liberar(&caja);
    free(col);
    free(dyt);
    free(sig);
    free(ancho);
    return rc;
}

#endif /* BP_G60_MOTOR_INC */
