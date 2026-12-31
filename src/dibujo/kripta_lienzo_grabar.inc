/* SPDX-License-Identifier: AGPL-3.0-only */
/* LD1 (Kripta Studios, 2026-12-20): lo que la lista de dibujo de BG1 (kripta_lienzo.inc) graba a través de los
 * lotes de rectángulos y de la grabadora de FRANJAS. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/contenido/bp_render.c lo incluye justo antes de kripta_lienzo_franjas.inc.
 *
 * Cada operación guarda los argumentos con los que K0 la pintaría en ese momento (copias de los rectángulos;
 * texturas de la caché en uso, que nadie expulsa hasta pintarlas). kripta_lienzo_franjas.inc las pinta con las mismas
 * funciones de fila que K0. */
static void bp_bg1_item_liberar(bp_bg1_lienzo *ld, bp_bg1_item *it);

static void bp_patron_filas_liberar(bp_patron_filas *q) {
    q->px->en_lienzo--;
    bp_patron_px_soltar(q->px);
    free(q->col);
    free(q->fases);
    free(q);
}

/* Guarda el mosaico z en el lienzo ld, con lo que clip (de toda la superficie) deja en su caja; se queda con z->col. false si no cabe. */
static bool bp_ld_meter_mosaico(bp_bg1_lienzo *ld, const bp_patron_filas *z, const uint8_t *clip, float alfa, bp_blend_mode bm) {
    const size_t ancho = (size_t)(z->x1 - z->x0), alto = (size_t)(z->y1 - z->y0), paso = (size_t)ld->surf->w;
    const uint8_t *esquina = clip + (size_t)z->y0 * paso + (size_t)z->x0;
    unsigned todo = 255;
    for (size_t y = 0; y < alto && todo == 255; y++) {
        for (size_t x = 0; x < ancho; x++) todo &= esquina[y * paso + x];
    }
    const size_t mascara = todo == 255 ? 0 : ancho * alto;
    size_t n = sizeof(*z) + mascara;
    if (z->col) n += ancho * (size_t)z->lado * sizeof(*z->col);
    if (z->fases) n += alto * (size_t)(2 * z->lado * z->lado) * sizeof(*z->fases);
    if (z->px->en_lienzo == 0) n += (size_t)z->w * (size_t)z->h * 4u * sizeof(float);
    bp_bg1_item *it = bp_bg1_hueco(ld);
    bp_patron_filas *q = it && bp_ld_cabe(ld, n) ? (bp_patron_filas *)malloc(sizeof(*q)) : NULL;
    uint8_t *suyo = q && mascara ? (uint8_t *)malloc(mascara) : NULL;
    if (!q || (mascara && !suyo)) {
        free(q);
        return false;
    }
    for (size_t y = 0; y < alto && suyo; y++) memcpy(suyo + y * ancho, esquina + y * paso, ancho);
    *q = *z;
    q->px->usos++;
    q->px->en_lienzo++;
    it->tipo = BP_LD_MOSAICO;
    it->u.mosaico.q = q;
    it->u.mosaico.clip = suyo;
    it->x0 = q->x0;
    it->y0 = q->y0;
    it->x1 = q->x1;
    it->y1 = q->y1;
    it->a = alfa;
    it->bm = bm;
    ld->n++;
    return true;
}

/* Con el lienzo de surf pendiente: guarda en él z, si por_filas (y entonces da true), o lo vacía. */
static bool bp_patron_guardar(const bp_surface *surf, int depth, bool por_filas, const bp_patron_filas *z, const uint8_t *clip, float alfa,
                              bp_blend_mode bm) {
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    if (!ld) return false;
    if (por_filas && bp_ld_meter_mosaico(ld, z, clip, alfa, bm)) return true;
    bp_bg1_vaciar(ld, false);
    return false;
}

/* El fondo de una página de lado no entero: el rectángulo opaco (x0, y0, x1, y1), la primera operación sobre el fondo
 * liso, tapa la página salvo una fracción de la última columna. Se guarda como un rectángulo que la tapa entera, y así
 * nada lee el fondo (cubre), y la última columna con su mezcla. false: no es eso, ya hay algo pintado a mano o no hay memoria. */
static bool bp_ld_meter_fondo(bp_bg1_lienzo *ld, float x0, float y0, float x1, float y1, float r, float g, float b,
                              float alpha) {
    const float w = (float)ld->surf->w, fin = BP_FIJOF(x1), *f = ld->bg;
    if (ld->n != 0 || !ld->fondo || ld->hechas || alpha < 0.9999f || f[3] != 1.0f || x0 > 0.0f || y0 > 0.0f ||
        y1 < (float)ld->surf->h || !(fin > w - 1.0f && fin < w) || ld->surf->w < 2) {
        return false;
    }
    /* el color de la columna, con las cuentas del lote (bp_k42_worker): aproximado, saldría distinto que con un hilo */
    const uint16_t parte = (uint16_t)bp_caja_parte(fin - (w - 1.0f), bp_caja_fila(1.0f));
    float c[4] = {f[0], f[1], f[2], f[3]};
    bp_surface punto = {1, 1, c, false, NULL, 0.0f};
    BP_X86_FN(bp_rect_batch_composite)(&punto, NULL, &parte, r, g, b, alpha);
    bp_dev_rect todo = {x0, y0, w, y1}, columna = {w - 1.0f, y0, w, y1};
    bp_rect_batch rb;
    memset(&rb, 0, sizeof(rb));
    rb.use_f32 = true;
    rb.len = rb.cap = 1;
    rb.surf_h = ld->surf->h;
    rb.rects = &todo;
    if (!bp_ld_meter_rects(ld, &rb, NULL, false, 0.0f, r, g, b, 1.0f)) return false;
    rb.rects = &columna;
    if (bp_ld_meter_rects(ld, &rb, NULL, false, 0.0f, c[0], c[1], c[2], 1.0f)) {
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
    /* Con un recorte que no los corta, y sin lote de C1, K0 los mezcla con su máscara, llena: el producto redondea de otra forma. */
    const bool llena = ld->visto && !ld->lote_de;
    if (!trazo && rb->len == 1 && !ld->rec && (!llena || (r == ld->bg[0] && g == ld->bg[1] && b == ld->bg[2]))) {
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
    it->u.rects.llena = llena;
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
        it->u.rects.cubre = !it->rec && ((float)65535u * (1.0f / 65535.0f)) * alpha >= 0.9999f &&
                            x0 <= 0.0f && x1 >= (float)ld->surf->w && y0 < y1;
        it->u.rects.cy0 = y0;
        it->u.rects.cy1 = y1;
        if (it->u.rects.cubre) ld->cubiertas++;
    }
    ld->n++;
    return true;
}

static size_t bp_ld_bytes(int w, int h) { return (size_t)w * (size_t)h * 4u * sizeof(float); }

static void bp_ld_hijo_liberar(bp_bg1_lienzo *c) {
    for (int k = 0; k < c->n; k++) bp_bg1_item_liberar(c, &c->it[k]);
    free(c->it);
    free(c->hechas);
    bp_tramas_liberar(c->tramas);
    bp_ld_recortes_liberar(c);
    bp_ceros_soltar(c->superficie_hijo.rgba, bp_ld_bytes(c->superficie_hijo.w, c->superficie_hijo.h));
    free(c);
}

static void bp_bg1_item_liberar(bp_bg1_lienzo *ld, bp_bg1_item *it) {
    switch (it->tipo) {
    case BP_BG1_PATRON:
        bp_bg1_patron_liberar(it->u.patron.pj);
        free(it->u.patron.clip);
        break;
    case BP_LD_MOSAICO:
        bp_patron_filas_liberar(it->u.mosaico.q);
        free(it->u.mosaico.clip);
        break;
    case BP_LD_RELLENO: bp_ld_relleno_liberar(it->u.relleno); break;
    case BP_LD_CONTORNO: free(it->u.contorno); break;
    case BP_LD_RECTS: free(it->u.rects.rects); break;
    case BP_LD_FORMULARIO:
        bp_fj_rec_liberar(ld->doc, it->u.formulario);
        free(it->u.formulario);
        break;
    case BP_LD_GRUPO: bp_ld_hijo_liberar(it->u.grupo.hijo); break;
    case BP_LD_LINEA: bp_trazo_plan_liberar(it->u.linea); break;
    case BP_LD_LOTE: bp_c1_guardado_liberar(it->u.lote.lote); break;
    case BP_LD_IMAGEN: bp_imagen_plan_liberar(it->u.imagen.plan); break;
    case BP_LD_SUPERFICIE: bp_ceros_soltar(it->u.superficie.rgba, bp_ld_bytes(it->u.superficie.w, it->u.superficie.h)); break;
    default: break;
    }
    it->tipo = 0;
}

/* Un lienzo hijo sin padre, para un formulario grande que se dibuja en el acto (con recorte, con máscara suave o con la lista
 * cerrada): su contenido va a la lista y se compone en dst por franjas, cada una en su tesela, sin estrenar ni poner a cero su
 * superficie entera. NULL: como siempre. Entre abrir y cerrar solo se ejecuta su contenido, que pinta en bp_ld_suelto_surf. */
static bp_bg1_lienzo *bp_ld_suelto_abrir(bp_doc *doc, const bp_surface *dst, int w, int h, float muestras, int num_threads, int depth) {
    if (KRIPTA_WEB || !bp_bg1_pagina || !dst->rgba || bp_fj_r || (size_t)w * (size_t)h < BP_LD_REABRIR_PX || depth + 1 >= BP_LD_NIVELES) return NULL;
    bp_bg1_lienzo *c = (bp_bg1_lienzo *)calloc(1, sizeof(*c));
    if (!c) return NULL;
    bp_bg1_lienzo *p = bp_bg1_pagina;
    c->sucia = p->otra && p->otra_n == bp_ld_bytes(w, h);
    float *rgba = c->sucia ? p->otra : (float *)bp_ceros_pedir(bp_ld_bytes(w, h));
    if (!rgba) {
        free(c);
        return NULL;
    }
    if (c->sucia) p->otra = NULL;
    c->superficie_hijo = (bp_surface){w, h, rgba, false, NULL, muestras};
    c->surf = &c->superficie_hijo;
    c->num_threads = num_threads;
    c->pendiente = true;
    c->doc = doc;
    c->prof = depth + 1;
    c->hijo = true;
    c->pagina = bp_bg1_pagina;
    c->antes = BP_BG1_LD;
    c->copias = c->pagina->copias; /* al soltarlo se devuelve lo que gasten sus listas */
    bp_bg1_ld = c;
    return c;
}

static bp_surface *bp_ld_suelto_surf(bp_bg1_lienzo *c) { return c->surf; }
static void bp_ld_suelto_liberar(bp_bg1_lienzo *c) {
    bp_bg1_lienzo *p = c->pagina;
    p->copias = c->copias;
    if ((c->escrita || c->sucia) && !p->otra) { /* estrenar otra costaría más que volver a escribir en esta */
        p->otra = c->superficie_hijo.rgba;
        p->otra_n = bp_ld_bytes(c->superficie_hijo.w, c->superficie_hijo.h);
        c->superficie_hijo.rgba = NULL;
    }
    bp_ld_hijo_liberar(c);
}

/* Compone c en (x0, y0) de dst como bp_form_poner, con el recorte rec a su /BBox (o NULL). false: su superficie
 * tiene ya todo su contenido, y la compone quien llama. */
static bool bp_ld_suelto_cerrar(bp_bg1_lienzo *c, bp_surface *dst, int x0, int y0, bool bordes, const bp_recorte *rec, const float *lum,
                                const uint8_t *clip, float alpha, bp_blend_mode bm, int num_threads) {
    bp_bg1_ld = c->antes;
    if (c->pendiente && bordes) bp_bg1_vaciar(c, false);
    if (!c->pendiente || (c->escrita && c->n == 0)) return false;
    if (rec) c->recorte = *rec;
    c->recortado = rec != NULL;
    float *los_dos = lum && clip ? bp_form_lum_caja(lum, clip, dst->w, dst->h, x0, y0, x0 + c->surf->w, y0 + c->surf->h, num_threads) : NULL;
    bp_bg1_item it;
    memset(&it, 0, sizeof(it));
    it.tipo = BP_LD_GRUPO;
    it.x0 = x0; it.x1 = x0 + c->surf->w;
    it.y0 = y0; it.y1 = y0 + c->surf->h;
    bp_utiles_de(dst, &it.y0, &it.y1);
    if (it.y0 >= it.y1) return true;
    it.a = alpha;
    it.bm = bm;
    it.u.grupo.hijo = c;
    it.u.grupo.dx0 = x0;
    it.u.grupo.dy0 = y0;
    it.u.grupo.lum = los_dos ? los_dos : lum; /* como bp_form_poner */
    it.u.grupo.clip = los_dos ? NULL : clip;
    bp_bg1_lienzo p;
    memset(&p, 0, sizeof(p));
    p.surf = dst;
    p.num_threads = num_threads;
    p.pendiente = true;
    p.doc = c->doc;
    p.pagina = c->pagina;
    p.it = &it;
    p.n = p.cap = 1;
    (void)bp_bg1_volcar(&p, false, NULL);
    free(los_dos);
    return true;
}

/* La textura de un formulario con mucho contenido (bytes): va a la lista, y al cerrar se pinta en ella por franjas entre los hilos. Es de quien
 * llama, y está a cero. Dentro no se graba para quien la pide. NULL: como siempre. */
#define BP_LD_TEXTURA_PX (256u * 256u)
#define BP_LD_TEXTURA_BYTES 16384u
static bp_bg1_lienzo *bp_ld_textura_abrir(bp_doc *doc, const bp_surface *textura, size_t contenido, int num_threads, int prof) {
    if (KRIPTA_WEB || num_threads < 2 || !bp_bg1_pagina || contenido < BP_LD_TEXTURA_BYTES || prof >= BP_LD_NIVELES ||
        (size_t)textura->w * (size_t)textura->h < BP_LD_TEXTURA_PX) return NULL;
    bp_bg1_lienzo *c = (bp_bg1_lienzo *)(calloc)(1, sizeof(*c));
    if (!c) return NULL;
    c->superficie_hijo = *textura;
    c->surf = &c->superficie_hijo;
    c->num_threads = num_threads;
    c->pendiente = true;
    c->doc = doc;
    c->prof = prof;
    c->hijo = true;
    c->pagina = bp_bg1_pagina;
    c->antes = BP_BG1_LD;
    c->graba_antes = bp_fj_r;
    c->textura = true;
    c->copias = c->pagina->copias;
    bp_bg1_ld = c;
    bp_fj_r = NULL;
    return c;
}

/* false: faltó memoria y no está entera. */
static bool bp_ld_textura_cerrar(bp_bg1_lienzo *c) {
    if (c->pendiente) bp_bg1_vaciar(c, false);
    bp_bg1_ld = c->antes;
    bp_fj_r = c->graba_antes;
    c->pagina->copias = c->copias;
    c->superficie_hijo.rgba = NULL;
    const bool entera = !c->pagina->sin_memoria;
    bp_ld_hijo_liberar(c);
    return entera;
}

/* R->capturar: desde la ruta ajustada de bp_render_form_xobject_ex, cuando la grabadora R graba un Do para el lienzo
 * R->lienzo: en lugar de pintar el formulario en una superficie float de tw x th y componerla en (ix0, iy0) con alpha
 * y bm, su contenido llena un lienzo hijo, recortado a su /BBox (caja). La superficie se reserva como en K0, pero solo se escribe
 * si el hijo se vacía: si no, se suelta al acabar y no cuenta en el presupuesto de la página (bp_ld_escribir). Si dentro hay recortes o
 * imágenes con su borde (kripta_recorte_suave.inc y kripta_imagen_borde.inc), se compone ya, como en K0, para que casen con lo de al
 * lado. false: sin memoria o demasiados niveles (K0). */
static bool bp_ld_capturar_grupo(bp_fj_rec *R, bp_doc *doc, bp_arena *arena, const bp_val *form_stm,
                                 const bp_val *form_res, bp_mat form_ctm, const double caja[4], int ix0, int iy0,
                                 int tw, int th, float alpha, bp_blend_mode bm, const bp_her_quien *quien, int num_threads,
                                 int depth) {
    bp_bg1_lienzo *padre = R->lienzo;
    if (depth + 1 >= BP_LD_NIVELES || !bp_bg1_hueco(padre) ||
        !bp_ld_quedan(padre, bp_ld_bytes(tw, th))) {
        return false;
    }
    float *rgba = (float *)bp_ceros_pedir(bp_ld_bytes(tw, th));
    bp_bg1_lienzo *c = (bp_bg1_lienzo *)calloc(1, sizeof(*c));
    if (!rgba || !c) {
        bp_ceros_soltar(rgba, bp_ld_bytes(tw, th));
        free(c);
        return false;
    }
    c->superficie_hijo = (bp_surface){tw, th, rgba, false, NULL, R->hoja ? BP_MUESTRAS_HOJA : padre->surf->muestras};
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
    bp_rs_memoria bordes = {.en_sitio = true, .x0 = ix0, .y0 = iy0, .bbox = caja, .bbox_ctm = sub_ctm};
    size_t flen = 0;
    uint8_t *fdata = bp_sitio_leer(doc, arena, form_stm, bp_her_semilla, &flen);
    if (flen > 0) {
        bp_form_marcar_directo(form_stm->u.stream.obj_num);
        if (R->cobrar) bp_her_cobrar(BP_HER_COSTE(flen), (double)tw * th); /* como K0 */
        bp_bg1_lienzo *ld_antes = BP_BG1_LD;
        bp_bg1_ld = c;
        bp_rs_prestada = &bordes;
        bp_sitio_grupo(doc, arena, form_stm, fdata, flen, form_res, sub_ctm, c->surf, padre->surf, ix0, iy0, num_threads, depth + 1);
        bp_rs_prestada = NULL;
        bp_bg1_ld = ld_antes;
    }
    free(fdata);
    /* Con algo ya pintado en su superficie y bordes que casar, el resto también se pinta ahora. O si su lista no cabe en el presupuesto de
     * la página: un formulario con miles de trazos puede usarse cientos de veces. */
    if (c->pendiente && ((c->hechas && (bordes.imagen || bordes.n > 0)) || !bp_ld_cabe(padre, (size_t)c->n * sizeof(*c->it)))) {
        bp_bg1_vaciar(c, false);
    }
    bp_bg1_item *justa = c->pendiente && c->n > 0 ? (bp_bg1_item *)realloc(c->it, (size_t)c->n * sizeof(*c->it)) : NULL;
    if (justa) {
        c->it = justa;
        c->cap = c->n;
    }
    if ((bordes.imagen || bordes.n > 0) && !c->pendiente) {
        double borde[4];
        memcpy(borde, caja, sizeof(borde));
        if (quien && bordes.imagen) bp_ib_ensanchar_bbox(quien->gs, &bordes, padre->surf, borde);
        if (bp_recorte_de_caja(borde, sub_ctm, tw, th, &c->recorte)) {
            c->recorte.junto = R->hoja;
            bp_recorte_filas(c->surf, &c->recorte, 0, tw, 0, th);
        }
        bp_bg1_vaciar(padre, false);
        bp_form_componer(padre->surf, c->surf, ix0, iy0, &bordes, quien, NULL, NULL, alpha, bm, num_threads);
        bp_ld_hijo_liberar(c);
        if (!padre->hijo) padre->pendiente = true; /* sin recorte ni máscara suave: lo que sigue va otra vez a la lista */
        return true;
    }
    bp_rs_memoria_soltar(&bordes);
    c->recortado = bp_recorte_de_caja(caja, sub_ctm, tw, th, &c->recorte);
    c->recorte.junto = R->hoja;
    /* El hueco de padre se reservó antes: el contenido del hijo no añade nada a padre. */
    bp_bg1_item *it = &padre->it[padre->n];
    memset(it, 0, sizeof(*it));
    it->x0 = ix0; it->x1 = ix0 + tw;
    it->y0 = iy0; it->y1 = iy0 + th;
    it->a = alpha;
    it->bm = bm;
    if (c->pendiente) {
        if (!c->escrita) { /* de aquí en adelante solo cuentan sus medidas; si no, tiene lo ya pintado (c->hechas) */
            bp_ceros_soltar(rgba, bp_ld_bytes(tw, th));
            c->superficie_hijo.rgba = NULL;
        }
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

/* R->abrir: el formulario que se graba no se guarda en la lista y ya está dibujado. Se vacía el lienzo, se compone en su superficie
 * y lo que sigue va otra vez a la lista, como tras un grupo con bordes. */
static bp_surface *bp_ld_abrir(bp_fj_rec *R) {
    bp_bg1_lienzo *ld = R->lienzo;
    bp_bg1_vaciar(ld, false);
    if (!ld->hijo) ld->pendiente = true;
    R->capturado = true;
    return ld->surf;
}

/* Lo dibujado desde c se descarta y se va a volver a dibujar: se devuelve lo gastado. Lo que ha quedado en la caché no se dibujará: lo
 * debe, y lo gasta cuando se use (bp_form_pagar). */
static void bp_form_devolver(bp_doc *doc, const bp_form_cuenta *c) {
    bp_form_gasto_poner(&c->gasto, false);
    bp_hc_volver(&c->her);
    bp_form_n_directos = c->directos;
    bp_mg_libro.marcas = c->marcas;
    bp_memo_volver(c->memo);
    pthread_mutex_lock(&doc->cache_mu);
    for (int i = 0; i < doc->form_cache_len; i++) {
        bp_form_cache_entry *e = &doc->form_cache[i];
        if (e->de_pagina == bp_cupo.pagina && e->hasta > c->hora) e->debe = doc->form_deben = true;
    }
    pthread_mutex_unlock(&doc->cache_mu);
}

/* Do de un formulario con el lienzo pendiente (bp_exec_cold_op). Se graba con FRANJAS lo que haría K0: si son
 * composiciones de texturas, con su máscara suave o sin ella, van a la lista (con sus texturas en uso); si el
 * formulario va por la ruta ajustada, bp_ld_capturar_grupo lo ha convertido en un lienzo hijo (solo sin máscara). true
 * si ha quedado guardado o K0 no pintaría nada; false: el llamador vacía el lienzo y sigue la ruta de K0. */
static bool bp_ld_meter_formulario(bp_bg1_lienzo *ld, bp_doc *doc, bp_arena *arena, bp_func_cache *fc,
                                   const bp_val *xobj, const bp_val *resources, bp_mat base_ctm, const bp_gstate *gs,
                                   bool hoja, int num_threads, int depth) {
    if (gs->clip_mask) return false;
    bp_fj_rec *R = (bp_fj_rec *)calloc(1, sizeof(*R));
    if (!R) return false;
    R->depth = depth;
    R->ok = true;
    R->lienzo = ld;
    R->capturar = bp_ld_capturar_grupo;
    R->abrir = bp_ld_abrir;
    /* Lo que gasta de los presupuestos de la página: si no queda hecho se vuelve a dibujar, y tiene que contar una vez, como en K0. */
    const int64_t rt_antes = bp_rt_cupo.pintura;
    const bp_form_cuenta cuenta = bp_form_cuenta_abrir();
    bp_fj_rec *rec_antes = bp_fj_r;
    bp_bg1_lienzo *ld_antes = BP_BG1_LD;
    bp_fj_r = R;
    bp_bg1_ld = NULL;
    __atomic_add_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    bp_surface fs = {ld->surf->w, ld->surf->h, bp_fj_nada, false, NULL, ld->surf->muestras};
    float *lum = NULL; /* la ficha de la máscara grabada (bp_fj_mascara) */
    bp_mascara_vista *vista = NULL;
    bool entera = false;
    const bool guardar = gs->smask_dict && bp_mascara_cabe(doc, &fs);
    if (gs->smask_dict) {
        const int toda[4] = {0, 0, fs.w, fs.h};
        int caja[4];
        bp_caja_formulario(doc, arena, xobj, gs->ctm, fs.w, fs.h, caja, NULL); /* como bp_do_formulario */
        entera = bp_mascara_entera(&fs, caja);
        vista = bp_mascara_buscar(fc, gs->smask_dict, &gs->smask_ctm, resources, &fs, depth);
        R->mascara_vista = vista && !vista->grabada;
        lum = bp_render_smask_lum_ampliar(doc, arena, fc, gs->smask_dict, resources, gs->smask_ctm, NULL, &fs, toda,
                                          num_threads, depth, !guardar || !vista || vista->calculos < 2);
        R->mascara_vista = false;
        if (!lum && R->nlum == 0) R->ok = false;
    }
    if (R->ok) {
        const bp_her_quien quien = {gs, resources, base_ctm, 0, hoja};
        bp_her_do = &quien;
        bp_render_form_xobject(doc, arena, xobj, resources, gs->ctm, lum, NULL, gs->fill_alpha, gs->bm,
                               &fs, num_threads, depth);
    }
    free(lum);
    __atomic_sub_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    bp_fj_r = rec_antes;
    bp_bg1_ld = ld_antes;
    bool hecho = R->capturado, en_lista = false;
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
                hecho = en_lista = true;
            }
        }
    }
    /* Su máscara ocupa un sitio entre las vistas, como pintada a mano, aunque no se componga nada: cuáles hay que volver a calcular, y cobrar, no
     * depende de los hilos. */
    if (hecho && guardar) {
        if (!vista) (vista = bp_mascara_apuntar(fc, gs->smask_dict, &gs->smask_ctm, resources, &fs, depth))->grabada = true;
        (void)bp_mascara_calcular(vista, entera);
    }
    if (en_lista) {
        if (bp_form_en_uso_llenan(doc)) { /* como en bp_ld_abrir */
            bp_bg1_vaciar(ld, false);
            if (!ld->hijo) ld->pendiente = true;
        }
        return true;
    }
    bp_fj_rec_liberar(doc, R);
    free(R);
    if (!hecho) {
        bp_rt_cupo.pintura = rt_antes;
        bp_form_devolver(doc, &cuenta);
    }
    return hecho;
}

