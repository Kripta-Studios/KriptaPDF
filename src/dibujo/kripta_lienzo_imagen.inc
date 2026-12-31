/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes en el lienzo diferido (Kripta Studios, 2026-12-25). bp_render.c lo incluye.
 *
 * Una imagen con los ejes en los de la página, sin reducir (también con media por área, bp_nitida_por_area), o reducida con la caja exacta
 * (bp_imagen_caja), o reducida y girada un cuarto de vuelta (bp_cuarto_vale), se lee al llegar su orden y se guarda preparada
 * (bp_imagen_diferir): cada franja pinta sus filas con el bucle de siempre (kripta_imagen_filas.inc), así que los bytes son los mismos. Con un recorte aplazado (kripta_lienzo_recortes.inc), como
 * bp_pintar_imagen: en una superficie aparte, transparente, que se compone con la máscara; aquí, de las filas de la franja. Lo que se
 * descodifica cuenta en la página como si la pintara él: se lee lo que él leería, aunque no se vea, y si al final no se guarda no se
 * cobra dos veces. Una que no cabe en lo que guarda la lista puede entrar si está sola (bp_ld_admite_grande). Las demás vacían antes el
 * lienzo. */

static inline void *bp_fj_virtual(void *t, int y0, int cw, size_t bpp); /* kripta_formulario_franjas.inc */
static void bp_ib_caja(bp_mat m, int w, int h, int caja[4]);            /* kripta_imagen_borde.inc */

/* ¿Tapa toda la superficie surf una imagen con la matriz m, y le sobra? Entonces no se ve ningún borde suyo, ni aunque bp_ib_empezar
 * mueva sus lados. */
static bool bp_ld_imagen_tapa(bp_mat m, const bp_surface *surf) {
    enum { SOBRA = 4 }; /* píxeles; bp_ib_empezar los mueve hasta BP_IB_ALARGA */
    bp_mat inv;
    if (!bp_mat_invert(m, &inv)) return false;
    for (int k = 0; k < 4; k++) {
        double u, v;
        bp_mat_apply(inv, k & 1 ? surf->w + SOBRA : -SOBRA, k & 2 ? surf->h + SOBRA : -SOBRA, &u, &v);
        if (!(u >= 0.0 && u <= 1.0 && v >= 0.0 && v <= 1.0)) return false;
    }
    return true;
}

/* Se va a leer la imagen xobj: las de antes que pesen menos ya sumadas (bp_imagen_plan_sumar) sueltan sus muestras, y no están enteras a
 * la vez todas las de una página. Al sumar una están sus muestras y sus celdas: solo si son menos que lo que va a ocupar xobj, y el pico
 * no sube. Una que va sola, o la última, las suma cada franja al pintar. */
static void bp_ld_sumar_imagenes(bp_bg1_lienzo *ld, bp_doc *doc, bp_arena *arena, const bp_val *xobj, int num_threads) {
    enum { CABEN = sizeof(ld->con_muestras) / sizeof(ld->con_muestras[0]) };
    if (ld->pagina->con_grande) return;
    double tope = -1.0;
    for (int i = 0; i < CABEN; i++) {
        const int k = ld->con_muestras[i] - 1;
        if (k < 0 || k >= ld->n || ld->it[k].tipo != BP_LD_IMAGEN) continue;
        if (tope < 0.0) {
            const bp_val *dict = xobj->u.stream.dict;
            const int64_t bits = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "BitsPerComponent"), 1);
            tope = (double)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Width"), 0) *
                   (double)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Height"), 0) * (double)bits / 8.0;
        }
        const size_t menos = bp_imagen_plan_sumar(ld->it[k].u.imagen.plan, tope, num_threads);
        if (menos == 0) continue;
        ld->pagina->copias -= menos < ld->pagina->copias ? menos : ld->pagina->copias;
        ld->con_muestras[i] = 0;
    }
}

/* ¿Está torcida solo por el redondeo de sus números? Entonces bp_ib_empezar la deja por centros, y ningún recorte comparte con ella un
 * lado oblicuo (bp_rs_lados): se pinta como una con los ejes en los de la página. */
static bool bp_ld_casi_recta(bp_mat m) {
    const double u = fmin(fabs(m.a), fabs(m.b)), v = fmin(fabs(m.c), fabs(m.d));
    return u <= 0.03125 && v <= 0.03125 && u * 8192.0 <= fmax(fabs(m.a), fabs(m.b)) && v * 8192.0 <= fmax(fabs(m.c), fabs(m.d));
}

/* Lo que bp_pintar_imagen pintaría con gs, a la lista. false, sin hacer nada, si no se puede. */
static bool bp_ld_meter_imagen(bp_bg1_lienzo *ld, bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *resources,
                               const bp_gstate *gs, const bp_val *xobj, bp_surface *surf, int num_threads,
                               bp_mascara_imagen *mascara) {
    *mascara = BP_IM_SIN_MASCARA;
    /* aunque sea por muy poco, torcida: puede llevar bordes suaves (bp_ib_empezar), y eso se decide al pintarla */
    const bool torcida = !bp_mat_de_cuartos(gs->ctm), oblicua = torcida && !bp_ld_casi_recta(gs->ctm);
    if (gs->clip_mask || gs->smask_dict) return false;
    if (oblicua && (ld->hijo || gs->aplazado || (bp_rs_tls && bp_rs_tls->n > 0) || !bp_ld_imagen_tapa(gs->ctm, surf))) return false;
    bp_val xobj_cs;
    xobj = bp_objeto_con_defecto(doc, arena, fc, resources, xobj, &xobj_cs);
    if (gs->fill_cs == BP_CS_PATTERN && gs->fill_pat_name[0]) {
        const bp_val *im = bp_dict_get_resolved(doc, arena, xobj->u.stream.dict, "ImageMask");
        if (im && im->type == BP_VAL_BOOL && im->u.b) return false;
    }
    bp_cuenta *const suya = bp_cuenta_de(doc);
    const int64_t pagina = __atomic_load_n(&suya->dec_pagina, __ATOMIC_RELAXED), imagenes = __atomic_load_n(&suya->dec_imagenes, __ATOMIC_RELAXED);
    __attribute__((cleanup(bp_img_pagadas_soltar)))
    bp_cuenta otra = {.dec_pagina = pagina, .dec_imagenes = imagenes, .lista = suya->lista, .de = suya};
    bp_cuenta *const fuera = bp_cuenta_abrir(&otra);
    const bool opaca = gs->fill_alpha >= 1.0f && gs->bm == BP_BM_NORMAL;
    if (!opaca || torcida) bp_tiras_olvidar(&fc->tiras);
    const bp_mat ctm = opaca && !oblicua ? bp_imagen_fina(doc, arena, xobj, gs->ctm, &fc->tiras) : gs->ctm;
    bp_cuenta_abrir(fuera);
    if (!torcida && !bp_mat_de_cuartos(ctm)) return false;
    const bool aparte = gs->aplazado != NULL;
    int caja[4];
    if (aparte) {
        bp_path cuadro;
        bp_path_init(&cuadro);
        bp_path_rect(&cuadro, 0.0, 0.0, 1.0, 1.0);
        bp_caja_ruta(&cuadro, ctm, surf->w, surf->h, caja);
        bp_path_free(&cuadro);
        int k0[4];
        bp_ld_caja_k0(gs->aplazado, surf->w, surf->h, k0);
        bp_ld_caja_cortar(caja, k0);
        if (caja[0] >= caja[2]) {
            otra.dec_pagina -= pagina;
            otra.dec_imagenes -= imagenes;
            bp_dec_cobrar(doc, &otra);
            return true;
        }
    }
    bp_ld_sumar_imagenes(ld, doc, arena, xobj, num_threads);
    const bool grande = bp_ld_admite_grande(ld);
    const size_t queda = ld->pagina->copias < bp_ld_copias_max ? bp_ld_copias_max - ld->pagina->copias : 0u;
    bool cabe;
    bp_cuenta_abrir(&otra);
    bp_imagen_plan *p = bp_imagen_diferir(doc, arena, xobj, ctm, aparte ? 1.0f : gs->fill_alpha, aparte ? BP_BM_NORMAL : gs->bm,
                                          surf, num_threads, gs->fill_rgb, mascara, aparte ? caja : NULL,
                                          grande ? SIZE_MAX : queda, ld->pagina->con_grande, &cabe);
    bp_cuenta_abrir(fuera);
    if (!cabe) return false;
    otra.dec_pagina -= pagina;
    otra.dec_imagenes -= imagenes;
    if (p && aparte) {
        const bool queda = bp_imagen_plan_cortar(p, gs->aplazado->vivo);
        bp_imagen_plan_caja(p, caja);
        if (!queda) {
            bp_imagen_plan_liberar(p);
            p = NULL;
        }
        ld->rec = !queda || bp_ld_dentro(gs->aplazado, caja) ? NULL : bp_ld_usar(gs->aplazado);
        ld->visto = gs->aplazado;
    }
    if (!p) { /* no pinta nada */
        bp_dec_cobrar(doc, &otra);
        return true;
    }
    const bool entra = bp_ld_cabe(ld, bp_imagen_plan_bytes(p));
    if (!entra && grande) bp_ld_cabe_grande(ld);
    bp_bg1_item *it = entra || grande ? bp_bg1_hueco(ld) : NULL;
    if (!it) {
        bp_imagen_plan_liberar(p);
        *mascara = BP_IM_SIN_MASCARA;
        return false;
    }
    bp_dec_cobrar(doc, &otra);
    it->tipo = BP_LD_IMAGEN;
    it->u.imagen.plan = p;
    it->u.imagen.aparte = aparte;
    bp_imagen_plan_caja(p, caja);
    it->x0 = caja[0];
    it->y0 = caja[1];
    it->x1 = caja[2];
    it->y1 = caja[3];
    it->a = gs->fill_alpha;
    it->bm = gs->bm;
    ld->n++;
    if (bp_imagen_plan_se_suma(p)) { /* las pequeñas sin reducir pueden ser miles, y no hay nada que quitarles */
        memmove(ld->con_muestras + 1, ld->con_muestras, sizeof(ld->con_muestras) - sizeof(ld->con_muestras[0]));
        ld->con_muestras[0] = ld->n;
    }
    return true;
}

static bp_mascara_imagen bp_pintar_imagen(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *resources, const bp_gstate *gs,
                                          const bp_val *xobj, bp_surface *surf, int num_threads, int depth, bp_mat base_ctm,
                                          bp_res_cache *rc);

/* Una imagen que va a pintar gs en surf. true si queda guardada en el lienzo pendiente, o pintada en sus filas; si no puede ser, lo
 * vacía. */
static bool bp_ld_imagen(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *resources, const bp_gstate *gs, const bp_val *xobj,
                         bp_surface *surf, int num_threads, int depth, bp_mat base_ctm, bp_res_cache *rc, bp_mascara_imagen *mascara) {
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    if (!ld) return false;
    if (bp_ld_meter_imagen(ld, doc, arena, fc, resources, gs, xobj, surf, num_threads, mascara)) return true;
    int caja[4];
    bp_ib_caja(gs->ctm, surf->w, surf->h, caja);
    bp_ld_mano mano;
    /* con una grande en la lista se vacía entera, que la suelta: no hay que tener las dos a la vez */
    if (!ld->pagina->con_grande && bp_ld_mano_empezar(&mano, gs, surf, depth, caja)) {
        *mascara = bp_pintar_imagen(doc, arena, fc, resources, gs, xobj, surf, num_threads, depth, base_ctm, rc);
        bp_ld_mano_acabar(&mano);
        return true;
    }
    bp_ld_vaciar_para(ld, gs);
    return false;
}

/* Los float de trabajo de una imagen en franjas de esas filas: los suyos y, si va aparte, su superficie y la máscara. */
static size_t bp_ld_imagen_memoria(const bp_bg1_item *it, size_t filas, size_t w) {
    return bp_imagen_plan_memoria(it->u.imagen.plan) + (it->u.imagen.aparte ? filas * w * 5u : 0u);
}

/* Las filas [Y0, Y1) de la imagen it sobre ts, con la máscara clip de sus recortes o NULL. */
static void bp_ld_imagen_filas(const bp_bg1_item *it, bp_surface *ts, const uint8_t *clip, float *mem, int filas, int Y0, int Y1) {
    const bp_imagen_plan *p = it->u.imagen.plan;
    if (!it->u.imagen.aparte) {
        bp_imagen_plan_filas(p, ts, mem, Y0, Y1);
        return;
    }
    const int w = ts->w, caja[4] = {it->x0, it->y0 > Y0 ? it->y0 : Y0, it->x1, it->y1 < Y1 ? it->y1 : Y1};
    const size_t ancho = (size_t)(caja[2] - caja[0]);
    float *solo = (float *)bp_fj_virtual(mem, Y0, w, 16u), *lum = (float *)bp_fj_virtual(mem + (size_t)filas * (size_t)w * 4u, Y0, w, 4u);
    for (int y = caja[1]; y < caja[3]; y++) {
        const size_t i = (size_t)y * (size_t)w + (size_t)caja[0];
        memset(solo + i * 4u, 0, ancho * 4u * sizeof(float));
        for (size_t x = i; clip && x < i + ancho; x++) lum[x] = (float)clip[x] * (1.0f / 255.0f);
    }
    bp_surface s = {w, ts->h, solo, false, NULL, ts->muestras};
    bp_imagen_plan_filas(p, &s, mem + (size_t)filas * (size_t)w * 5u, caja[1], caja[3]);
    bp_composite_surface_caja(ts, &s, caja, clip ? lum : NULL, it->a, it->bm, 1);
}
