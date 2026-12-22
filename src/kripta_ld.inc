/* SPDX-License-Identifier: AGPL-3.0-only */
/* LD1 (Kripta Studios, 2026-12-20): lo que la lista de dibujo de BG1 (kripta_bg1.inc) graba a través de los
 * lotes de rectángulos y de la grabadora de FRANJAS. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/bp_render.c lo incluye justo antes de kripta_bg1_tub.inc.
 *
 * Cada operación guarda los argumentos con los que K0 la pintaría en ese momento (copias de los rectángulos;
 * texturas de la caché en uso, que nadie expulsa hasta pintarlas). kripta_bg1_tub.inc las pinta con las mismas funciones de fila que K0. */
static bool bp_ld_meter_rects(bp_bg1_lienzo *ld, const bp_rect_batch *rb, const uint8_t *clip_mask, bool trazo,
                              float half_w, float r, float g, float b, float alpha);
static void bp_bg1_item_liberar(bp_bg1_lienzo *ld, bp_bg1_item *it);

/* El fondo de una página de lado no entero: el rectángulo opaco (x0, y0, x1, y1), la primera operación sobre el fondo
 * liso, tapa la página salvo una fracción de la última columna. Se guarda como un rectángulo que la tapa entera, y así
 * nada lee el fondo (cubre), y la última columna con su mezcla. false: no es eso, o no hay memoria. */
static bool bp_ld_meter_fondo(bp_bg1_lienzo *ld, float x0, float y0, float x1, float y1, float r, float g, float b,
                              float alpha) {
    const float w = (float)ld->surf->w, *f = ld->bg;
    if (ld->n != 0 || !ld->fondo || alpha < 0.9999f || f[3] != 1.0f || x0 > 0.0f || y0 > 0.0f ||
        y1 < (float)ld->surf->h || !(x1 > w - 1.0f && x1 < w)) {
        return false;
    }
    const float c = (x1 - (w - 1.0f)) * alpha;
    bp_dev_rect todo = {x0, y0, w, y1}, columna = {w - 1.0f, y0, w, y1};
    bp_rect_batch rb;
    memset(&rb, 0, sizeof(rb));
    rb.use_f32 = true;
    rb.len = rb.cap = 1;
    rb.surf_h = ld->surf->h;
    rb.rects = &todo;
    if (!bp_ld_meter_rects(ld, &rb, NULL, false, 0.0f, r, g, b, 1.0f)) return false;
    rb.rects = &columna;
    if (bp_ld_meter_rects(ld, &rb, NULL, false, 0.0f, f[0] + (r - f[0]) * c, f[1] + (g - f[1]) * c,
                          f[2] + (b - f[2]) * c, 1.0f)) {
        return true;
    }
    bp_bg1_item_liberar(ld, &ld->it[0]);
    ld->n = ld->cubiertas = 0;
    return false;
}

/* El lote de rectángulos que bp_k42_run pintaría con estos argumentos (relleno o trazo, sin recorte). */
static bool bp_ld_meter_rects(bp_bg1_lienzo *ld, const bp_rect_batch *rb, const uint8_t *clip_mask, bool trazo,
                              float half_w, float r, float g, float b, float alpha) {
    if (clip_mask) return false;
    if (!trazo && rb->len == 1) {
        float x0, y0, x1, y1;
        bp_rect_batch_get(rb, 0, &x0, &y0, &x1, &y1);
        if (bp_ld_meter_fondo(ld, x0, y0, x1, y1, r, g, b, alpha)) return true;
    }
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
    if (!trazo && rb->len == 1) {
        /* Cobertura 65535 en cada píxel que tapa entero, y alfa como en bp_rect_batch_composite: escribe
         * (r, g, b, 1) sin leer el destino en las filas [cy0, cy1] si cubre toda la anchura. */
        float x0, y0, x1, y1;
        bp_rect_batch_get(rb, 0, &x0, &y0, &x1, &y1);
        it->u.rects.cubre = ((float)65535u * (1.0f / 65535.0f)) * alpha >= 0.9999f &&
                            x0 <= 0.0f && x1 >= (float)ld->surf->w && y0 < y1;
        it->u.rects.cy0 = y0;
        it->u.rects.cy1 = y1;
        if (it->u.rects.cubre) ld->cubiertas++;
    }
    ld->n++;
    return true;
}

static void bp_ld_hijo_liberar(bp_bg1_lienzo *c) {
    for (int k = 0; k < c->n; k++) bp_bg1_item_liberar(c, &c->it[k]);
    free(c->it);
    free(c->superficie_hijo.rgba);
    free(c);
}

static void bp_bg1_item_liberar(bp_bg1_lienzo *ld, bp_bg1_item *it) {
    switch (it->tipo) {
    case BP_BG1_PATRON:
        bp_bg1_patron_liberar(it->u.patron.pj);
        free(it->u.patron.clip);
        break;
    case BP_LD_RELLENO: bp_ld_relleno_liberar(it->u.relleno); break;
    case BP_LD_CONTORNO: free(it->u.contorno); break;
    case BP_LD_RECTS: free(it->u.rects.rects); break;
    case BP_LD_FORMULARIO:
        bp_fj_rec_liberar(ld->doc, it->u.formulario);
        free(it->u.formulario);
        break;
    case BP_LD_GRUPO: bp_ld_hijo_liberar(it->u.grupo.hijo); break;
    case BP_LD_SUPERFICIE: free(it->u.superficie.rgba); break;
    default: break;
    }
    it->tipo = 0;
}

/* R->capturar: desde la ruta ajustada de bp_render_form_xobject_ex, cuando la grabadora R graba un Do para
 * el lienzo R->lienzo: en lugar de pintar el formulario en una superficie float de tw x th y componerla en (ix0, iy0)
 * con alpha y bm, su contenido llena un lienzo hijo, recortado a su /BBox (caja). La superficie se reserva como en K0 (sin tocarla: solo
 * se escribe si el hijo se vacía). false: sin memoria o demasiados niveles (K0). */
static bool bp_ld_capturar_grupo(bp_fj_rec *R, bp_doc *doc, bp_arena *arena, const bp_val *form_stm,
                                 const bp_val *form_res, bp_mat form_ctm, const double caja[4], int ix0, int iy0,
                                 int tw, int th, float alpha, bp_blend_mode bm, int num_threads, int depth) {
    bp_bg1_lienzo *padre = R->lienzo;
    if (depth + 1 >= BP_LD_NIVELES || !bp_bg1_hueco(padre) ||
        !bp_ld_cabe(padre, (size_t)tw * (size_t)th * 4u * sizeof(float))) {
        return false;
    }
    float *rgba = (float *)calloc((size_t)tw * (size_t)th * 4u, sizeof(float));
    bp_bg1_lienzo *c = (bp_bg1_lienzo *)calloc(1, sizeof(*c));
    if (!rgba || !c) {
        free(rgba);
        free(c);
        return false;
    }
    c->superficie_hijo = (bp_surface){tw, th, rgba, false, NULL, padre->surf->muestras};
    c->surf = &c->superficie_hijo;
    c->num_threads = num_threads;
    c->pendiente = true;
    c->doc = doc;
    c->prof = depth + 1;
    c->hijo = true;
    c->pagina = padre->pagina;
    bp_mat sub_ctm = form_ctm;
    sub_ctm.e -= (double)ix0;
    sub_ctm.f -= (double)iy0;
    size_t flen = 0;
    uint8_t *fdata = bp_decode_stream(doc, arena, form_stm, &flen);
    if (fdata && flen > 0) {
        bp_form_marcar_directo(form_stm->u.stream.obj_num);
        bp_bg1_lienzo *ld_antes = bp_bg1_ld;
        bp_bg1_ld = c;
        bp_exec_content_stream(doc, arena, fdata, flen, form_res, sub_ctm, c->surf, num_threads, depth + 1);
        bp_bg1_ld = ld_antes;
    }
    free(fdata);
    c->recortado = bp_recorte_de_caja(caja, sub_ctm, tw, th, &c->recorte);
    /* El hueco de padre se reservó antes: el contenido del hijo no añade nada a padre. */
    bp_bg1_item *it = &padre->it[padre->n];
    memset(it, 0, sizeof(*it));
    it->x0 = ix0; it->x1 = ix0 + tw;
    it->y0 = iy0; it->y1 = iy0 + th;
    it->a = alpha;
    it->bm = bm;
    if (c->pendiente) {
        it->tipo = BP_LD_GRUPO;
        it->u.grupo.hijo = c;
        it->u.grupo.dx0 = ix0;
        it->u.grupo.dy0 = iy0;
    } else { /* el hijo se vació: su superficie ya está pintada, como la de K0 */
        if (c->recortado) bp_recorte_filas(c->surf, &c->recorte, 0, tw, 0, th);
        it->tipo = BP_LD_SUPERFICIE;
        it->u.superficie.rgba = rgba;
        it->u.superficie.w = tw;
        it->u.superficie.h = th;
        it->u.superficie.dx0 = ix0;
        it->u.superficie.dy0 = iy0;
        c->superficie_hijo.rgba = NULL;
        bp_ld_hijo_liberar(c);
    }
    padre->n++;
    return true;
}

/* Do de un formulario con el lienzo pendiente (bp_exec_cold_op). Se graba con FRANJAS lo que haría K0: si son
 * composiciones de texturas, con su máscara suave o sin ella, van a la lista (con sus texturas en uso); si el
 * formulario va por la ruta ajustada, bp_ld_capturar_grupo lo ha convertido en un lienzo hijo (solo sin máscara). true si ha quedado guardado o K0
 * no pintaría nada; false: el llamador vacía el lienzo y sigue la ruta de K0. */
static bool bp_ld_meter_formulario(bp_bg1_lienzo *ld, bp_doc *doc, bp_arena *arena, bp_func_cache *fc,
                                   const bp_val *xobj, const bp_val *resources, bp_mat base_ctm, const bp_gstate *gs,
                                   int num_threads, int depth) {
    if (gs->clip_mask) return false;
    bp_fj_rec *R = (bp_fj_rec *)calloc(1, sizeof(*R));
    if (!R) return false;
    R->depth = depth;
    R->ok = true;
    R->lienzo = ld;
    R->capturar = bp_ld_capturar_grupo;
    bp_fj_rec *rec_antes = bp_fj_r;
    bp_bg1_lienzo *ld_antes = bp_bg1_ld;
    bp_fj_r = R;
    bp_bg1_ld = NULL;
    __atomic_add_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    bp_surface fs = {ld->surf->w, ld->surf->h, bp_fj_nada, false, NULL, ld->surf->muestras};
    float *lum = NULL; /* la ficha de la máscara grabada (bp_fj_mascara) */
    if (gs->smask_dict) {
        const int toda[4] = {0, 0, fs.w, fs.h};
        lum = bp_render_smask_lum(doc, arena, fc, gs->smask_dict, resources, gs->smask_ctm, NULL, &fs, toda,
                                  num_threads, depth);
        if (!lum && R->nlum == 0) R->ok = false;
    }
    if (R->ok) {
        const bp_her_quien quien = {gs, resources, base_ctm};
        bp_her_do = &quien;
        bp_render_form_xobject(doc, arena, xobj, resources, gs->ctm, lum, NULL, gs->fill_alpha, gs->bm,
                               &fs, num_threads, depth);
    }
    free(lum);
    __atomic_sub_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    bp_fj_r = rec_antes;
    bp_bg1_ld = ld_antes;
    bool hecho = R->capturado;
    if (!hecho && R->ok && R->nsh == 0) {
        if (R->nops == 0) {
            hecho = true; /* K0 no compone nada */
        } else {
            bp_bg1_item *it = bp_bg1_hueco(ld);
            if (it && bp_ld_cabe(ld, bp_fj_rec_propias(R)) /* las que K0 liberaría al componer */) {
                it->tipo = BP_LD_FORMULARIO;
                it->u.formulario = R;
                it->y0 = INT_MAX;
                it->y1 = 0;
                for (int i = 0; i < R->nops; i++) {
                    if (R->ops[i].y0 < it->y0) it->y0 = R->ops[i].y0;
                    if (R->ops[i].y1 > it->y1) it->y1 = R->ops[i].y1;
                }
                ld->n++;
                return true;
            }
        }
    }
    bp_fj_rec_liberar(doc, R);
    free(R);
    return hecho;
}

