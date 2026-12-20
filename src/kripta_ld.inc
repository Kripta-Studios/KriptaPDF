/* SPDX-License-Identifier: AGPL-3.0-only */
/* LD1 (Kripta Studios, 2026-12-20): lo que la lista de dibujo de BG1 (kripta_bg1.inc) graba a través de los
 * lotes de rectángulos. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/bp_render.c lo incluye justo antes de kripta_bg1_tub.inc.
 *
 * Cada operación guarda los argumentos con los que K0 la pintaría en ese momento (copias de los rectángulos).
 * kripta_bg1_tub.inc las pinta con las mismas funciones de fila que K0. */
/* El lote de rectángulos que bp_k42_run pintaría con estos argumentos (relleno o trazo, sin recorte). */
static bool bp_ld_meter_rects(bp_bg1_lienzo *ld, const bp_rect_batch *rb, const uint8_t *clip_mask, bool trazo,
                              float half_w, float r, float g, float b, float alpha) {
    if (clip_mask) return false;
    size_t tam = rb->use_f32 ? sizeof(bp_dev_rect) : sizeof(bp_dev_rect16);
    size_t bytes = (size_t)rb->len * tam;
    bp_bg1_item *it = bp_bg1_hueco(ld);
    void *copia = it && bp_ld_cabe(ld, bytes) ? malloc(bytes) : NULL;
    if (!copia) return false;
    memcpy(copia, rb->use_f32 ? (const void *)rb->rects : (const void *)rb->rects16, bytes);
    it->tipo = BP_LD_RECTS;
    it->u.rects.rects = copia;
    it->u.rects.n = rb->len;
    it->u.rects.f32 = rb->use_f32;
    it->u.rects.trazo = trazo;
    it->u.rects.half_w = half_w;
    it->r = r; it->g = g; it->b = b; it->a = alpha;
    it->bm = BP_BM_NORMAL;
    bp_k42_caja caja;
    bp_k42_caja_ini(&caja);
    for (int i = 0; i < rb->len; i++) {
        float x0, y0, x1, y1;
        bp_rect_batch_get(rb, i, &x0, &y0, &x1, &y1);
        bp_k42_caja_mas(&caja, x0, y0, x1, y1);
    }
    if (!bp_k42_caja_px(&caja, half_w, ld->surf->w, ld->surf->h, &it->x0, &it->y0, &it->x1, &it->y1)) {
        it->x0 = it->x1 = it->y0 = it->y1 = 0; /* no llega a ninguna fila */
    }
    ld->n++;
    return true;
}

static void bp_bg1_item_liberar(bp_bg1_item *it) {
    switch (it->tipo) {
    case BP_BG1_PATRON:
        bp_bg1_patron_liberar(it->u.patron.pj);
        free(it->u.patron.clip);
        break;
    case BP_LD_RELLENO: bp_ld_relleno_liberar(it->u.relleno); break;
    case BP_LD_RECTS: free(it->u.rects.rects); break;
    default: break;
    }
    it->tipo = 0;
}
