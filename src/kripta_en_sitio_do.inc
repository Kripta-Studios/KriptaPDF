/* SPDX-License-Identifier: AGPL-3.0-only */
/* Qué se ejecuta donde está y por qué camino (Kripta Studios, 2026-12-25; ver kripta_en_sitio.inc). Lo incluye bp_render.c
 * después de bp_k5_exec_contenido. */

/* Los flujos stms, seguidos, con el estado y el recorte de sitio: los de una página (depth 0) o el de un formulario. */
static void bp_sitio_ejecutar(bp_doc *doc, bp_arena *arena, const bp_val **stms, int n_stms, size_t total_raw,
                              const bp_sitio *sitio, bp_surface *surf, int num_threads, int depth) {
    const bp_val *res = sitio->resources;
    const bp_mat ctm = sitio->gs->ctm;
    if (sitio->cobra && total_raw > BP_SITIO_A_TROZOS) bp_her_cobrar(64.0 * (double)total_raw, 0.0);
    bp_oc_revisar(doc, arena, res); /* los de un formulario aún no se han mirado */
    /* Con capas apagadas (contenido opcional), solo el intérprete en serie sabe ocultarlas; tampoco los otros saben de
     * espacios de color por defecto. */
    if (sitio->lote && total_raw >= BP_SITIO_PARALELO && num_threads >= 4 && !bp_oc_activo(doc) &&
        !bp_cs_hay_defecto(doc, arena, res) &&
        (doc->mem_budget_bytes == 0 || doc->mem_budget_bytes >= 192u * 1024u * 1024u)) {
        const bool en_pagina_antes = bp_en_pagina;
        const bp_mc_estado mc_antes = bp_mc_entrar();
        bp_sitio_lienzo(surf, depth, -1);
        struct bp_bg1_lienzo *const ld = bp_sitio_sin_lienzo(surf);
        bp_contenido *const contenido = bp_contenido_tls;
        bp_contenido_tls = NULL; /* en uno así no se cuentan los formularios, tampoco en serie (bp_form_dos_veces) */
#ifdef KRIPTA_K5
        /* 0: dibujado; 1: rechazado antes de pintar nada. */
        const bool hecho = bp_k5_exec_contenido(doc, arena, stms, n_stms, sitio, surf, num_threads, depth) == 0;
#else
        const bool hecho = n_stms == 1 && depth == 0 &&
                           bp_try_exec_content_stream_parallel(doc, arena, stms[0], res, ctm, surf, num_threads, 0) == 0;
#endif
        bp_contenido_tls = contenido;
        bp_sitio_con_lienzo(ld);
        bp_en_pagina = en_pagina_antes;
        bp_mc_salir(mc_antes);
        if (hecho) return;
    }
    if (total_raw > BP_SITIO_A_TROZOS) {
        bp_content_reader cr;
        if (bp_cr_init(&cr, doc, arena, stms, n_stms)) {
            bp_sitio_semilla = depth > 0 ? sitio : NULL;
            bp_exec_content_stream_impl(doc, arena, &cr, NULL, 0, res, ctm, surf, num_threads, depth);
            bp_cr_destroy(&cr);
        }
        return;
    }
    size_t n = 0;
    uint8_t *datos = depth > 0 ? bp_her_contenido(doc, arena, stms[0], &n) : bp_unir_flujos(doc, arena, stms, n_stms, num_threads, &n);
    if (sitio->cobra) bp_her_cobrar(64.0 * (double)n, 0.0);
    if (datos && n > 0) {
        struct bp_adelanto *antes, *const adl = bp_adelanto_empezar(doc, arena, datos, n, res, num_threads, depth == 0, &antes);
        bp_sitio_semilla = depth > 0 ? sitio : NULL;
        bp_inl_finales finales;
        const bool ventana = depth == 0 && n_stms == 1 && bp_vt_movida && bp_inl_finales_abrir(&finales, doc, stms[0], datos, n);
        bp_inl_finales_semilla = ventana ? &finales : NULL;
        bp_exec_content_stream_impl(doc, arena, NULL, datos, n, res, ctm, surf, num_threads, depth);
        if (ventana) bp_inl_finales_cerrar(&finales, doc);
        bp_adelanto_acabar(adl, antes);
    }
    free(datos);
}

/* ¿Es pesado el formulario stm, o alguno de los que nombran sus recursos? Se miran quedan como mucho. */
static bool bp_sitio_pesa(bp_doc *doc, bp_arena *arena, const bp_val *stm, int *quedan, int nivel) {
    if (stm->u.stream.data_len >= BP_SITIO_PESADO) return true;
    const bp_val *res = nivel < 8 ? bp_dict_get_resolved(doc, arena, stm->u.stream.dict, "Resources") : NULL;
    const bp_val *x = res && res->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, res, "XObject") : NULL;
    if (!x || x->type != BP_VAL_DICT) return false;
    for (int i = 0; i < x->u.dict.len && (*quedan)-- > 0; i++) {
        const bp_val *f = bp_resolve(doc, arena, x->u.dict.kvs[i].val);
        if (f && f->type == BP_VAL_STREAM && bp_val_is_name(bp_dict_get_resolved(doc, arena, f->u.stream.dict, "Subtype"), "Form") &&
            bp_sitio_pesa(doc, arena, f, quedan, nivel + 1)) {
            return true;
        }
    }
    return false;
}

/* Lo mismo, apuntado para las demás veces que la página lo pinte. */
static bool bp_sitio_pesa_pagina(bp_doc *doc, bp_arena *arena, const bp_val *stm) {
    const int num = stm->u.stream.obj_num;
    if (num <= 0) return stm->u.stream.data_len >= BP_SITIO_PESADO;
    bp_sitio_visto *v = &bp_sitio_vistos[(uint32_t)num % BP_SITIO_VISTOS];
    if (v->num != num) {
        int quedan = 64;
        *v = (bp_sitio_visto){num, bp_sitio_pesa(doc, arena, stm, &quedan, 0)};
    }
    return v->pesa;
}

/* El contenido del formulario stm, que va a su propia superficie; NULL y los bytes comprimidos en *n si se leerá a trozos. */
static uint8_t *bp_sitio_leer(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_herencia *her, size_t *n) {
    if (stm->u.stream.data_len <= BP_SITIO_A_TROZOS || (her && her->capa) || bp_her_abierto.d) {
        uint8_t *d = bp_her_contenido(doc, arena, stm, n);
        if (!d) *n = 0;
        return d;
    }
    *n = stm->u.stream.data_len;
    return NULL;
}

/* La superficie entera de un grupo que en la de fuera va de (x0, y0) a (x1, y1), en píxeles suyos: por donde no llega al borde de
 * la de fuera, la suya; por donde llega, hasta donde llegaría su /BBox, a lo sumo la de fuera entera. Se da desde su fila baja, que es en
 * la que empieza lo que se dibuja (rs también). */
static void bp_c1_entera_grupo(const bp_surface *surf, const bp_surface *fuera, int x0, int y0, const bp_rs_memoria *rs, int baja) {
    double b[4] = {-INFINITY, -INFINITY, INFINITY, INFINITY};
    for (int i = 0; rs && rs->bbox && i < 4; i++) {
        double x, y;
        bp_mat_apply(rs->bbox_ctm, rs->bbox[i & 1 ? 2 : 0], rs->bbox[i & 2 ? 3 : 1], &x, &y);
        y += baja;
        b[0] = i ? fmin(b[0], x) : x;
        b[1] = i ? fmin(b[1], y) : y;
        b[2] = i ? fmax(b[2], x) : x;
        b[3] = i ? fmax(b[3], y) : y;
    }
    double *e = bp_c1_entera;
    e[0] = x0 > 0 ? 0.0 : fmin(0.0, fmax(e[0], floor(b[0]) - 1.0));
    e[1] = y0 > 0 ? 0.0 : fmin(0.0, fmax(e[1], floor(b[1]) - 1.0));
    e[2] = x0 + surf->w < fuera->w ? surf->w : fmax(surf->w, fmin(e[2] - x0, ceil(b[2]) + 1.0));
    e[3] = y0 + surf->h < fuera->h ? surf->h : fmax(surf->h, fmin(e[3] - y0, ceil(b[3]) + 1.0));
    e[1] -= baja;
    e[3] -= baja;
}

/* Lo que ha dado bp_sitio_leer, en surf, la superficie del grupo, que empieza en (x0, y0) de la de quien lo pinta y tiene
 * su escala. El fondo transparente no cambia nada para el lote ni para la lectura en paralelo: son los de la página. */
static void bp_sitio_grupo(bp_doc *doc, bp_arena *arena, const bp_val *stm, const uint8_t *datos, size_t n, const bp_val *res,
                           bp_mat ctm, bp_surface *surf, const bp_surface *fuera, int x0, int y0, int num_threads, int depth) {
    const bp_herencia *her = bp_her_semilla;
    const bp_vt_medidas ventana = bp_vt_entrar(surf);
    const bp_vt_filas tramo = bp_vt_tramo;
    const bool movida = bp_vt_movida, en_tramo = bp_vt_en_tramo;
    bp_vt_tramo = (bp_vt_filas){0, 0};
    if (her && her->capa) {
        bp_vt.w = 0;
        bp_exec_content_stream(doc, arena, datos, n, res, ctm, surf, num_threads, depth);
        bp_vt = ventana;
        return;
    }
    bp_her_semilla = NULL;
    bp_gstate g;
    bp_gstate_init_default(&g, ctm);
    if (her) bp_her_empezar(&g, her, ctm, depth);
    const bool como_pagina = bp_en_pagina && !(surf->muestras > 0.0f) && !bp_ko_semilla;
    const bp_sitio sitio = {&g, res, {0.0, 0.0, 0.0, 0.0}, false, como_pagina, como_pagina && bp_sitio_pesa_pagina(doc, arena, stm), false};
    double pagina[4], entera[4];
    memcpy(pagina, bp_c1_pagina, sizeof(pagina));
    memcpy(entera, bp_c1_entera, sizeof(entera));
    if (tramo.y1 > 0) {
        const bp_surface todo = {.w = surf->w, .h = tramo.y1 - tramo.y0};
        bp_c1_entera_grupo(&todo, fuera, x0, tramo.y0, bp_rs_prestada, y0 - tramo.y0);
        if (ventana.w == 0) { /* si no, ya se sabe cuáles son allí las matrices */
            bp_mat m = ctm;
            m.f += (double)(y0 - tramo.y0);
            memset(bp_vt_pares, 0, sizeof(bp_vt_pares));
            bp_vt_base = (bp_vt_par){ctm, m, 1};
            bp_vt_en_tramo = true;
        }
        bp_vt = (bp_vt_medidas){surf->w, surf->h};
        bp_vt_movida = true;
    } else {
        bp_c1_entera_grupo(surf, fuera, x0, y0, bp_rs_prestada, 0);
    }
    bp_c1_pagina[0] -= x0;
    bp_c1_pagina[1] -= y0;
    bp_c1_pagina[2] -= x0;
    bp_c1_pagina[3] -= y0;
    if (datos) {
        struct bp_adelanto *antes, *const adl = bp_adelanto_empezar(doc, arena, datos, n, res, num_threads, false, &antes);
        bp_sitio_semilla = &sitio;
        bp_exec_content_stream_impl(doc, arena, NULL, datos, n, res, ctm, surf, num_threads, depth);
        bp_adelanto_acabar(adl, antes);
    } else {
        bp_sitio_ejecutar(doc, arena, &stm, 1, stm->u.stream.data_len, &sitio, surf, num_threads, depth);
    }
    memcpy(bp_c1_pagina, pagina, sizeof(pagina));
    memcpy(bp_c1_entera, entera, sizeof(entera));
    bp_vt = ventana;
    bp_vt_movida = movida;
    bp_vt_en_tramo = en_tramo;
}

/* Lo pintado desde que se guardó la orilla, con lo que cubre la /BBox de cada píxel: B + c (D - B), como al componer un grupo
 * recortado a ella. Suelta v. */
static void bp_sitio_orilla(bp_surface *surf, bp_recorte_px *v, size_t n) {
    for (size_t j = 0; j < n; j++) {
        float *r = &surf->rgba[4 * (size_t)v[j].i], b[4], d[4];
        if (v[j].c >= 1.0f || memcmp(r, v[j].antes, sizeof(b)) == 0) continue;
        if (v[j].c <= 0.0f) {
            memcpy(r, v[j].antes, sizeof(b));
            continue;
        }
        bp_rs_leer(surf, v[j].antes, b);
        bp_rs_leer(surf, r, d);
        for (int k = 0; k < 4; k++) d[k] = b[k] + v[j].c * (d[k] - b[k]);
        for (int k = 0; k < 3; k++) r[k] = surf->premul ? d[k] : d[3] > 0.0f ? d[k] / d[3] : 0.0f;
        r[3] = d[3];
    }
    free(v);
}

/* ¿Está recortado con un rectángulo girado que va con la máscara? Ese recorte solo lleva su cobertura si dentro hay una imagen con su
 * borde (bp_rs_imagen_dentro), y ejecutándolo donde está se sabría tarde. */
static bool bp_sitio_giro(const bp_surface *surf) {
    const bp_rs_marco *m = bp_rs_tls;
    if (!m || m->surf->rgba != surf->rgba) return false;
    for (int k = 0; k < m->n; k++) if (m->e[k].recto && !m->e[k].activo) return true;
    return false;
}

/* El Do del formulario stm con el estado gs. true si ha quedado pintado donde está; false: va por los demás caminos. */
static bool bp_form_en_sitio(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_val *parent_res, const bp_gstate *gs,
                             bp_mat base_ctm, bp_surface *surf, int num_threads, int depth) {
    const int num = stm->u.stream.obj_num;
    bp_form_entrar(depth, num);
    if (!bp_en_pagina || bp_form_de_varias || depth + 1 >= BP_FORM_NIVELES || num <= 0 || surf->muestras > 0.0f || !surf->rgba ||
        bp_gs_suya(gs).ca != 1.0f || bp_gs_suya(gs).CA != 1.0f || bp_gs_suya(gs).bm != BP_BM_NORMAL || bp_gs_suya(gs).smask ||
        bp_form_ya_directo(num) || bp_sitio_giro(surf)) {
        return false;
    }
    const bp_val *dic = stm->u.stream.dict;
    double c[4] = {0.0, 0.0, 1000.0, 1000.0};
    bp_val *v = bp_dict_get_resolved(doc, arena, dic, "BBox");
    if (v) bp_read_rect(doc, arena, v, c);
    const bp_val *res = bp_dict_get_resolved(doc, arena, dic, "Resources");
    if (!res || res->type != BP_VAL_DICT) res = parent_res;
    bp_gstate g = bp_sitio_estado(doc, arena, dic, gs, parent_res, base_ctm, depth);
    double zona[4];
    bp_sitio sitio = bp_sitio_de(&g, c, res, surf, zona);
    sitio.lote = bp_sitio_pesa_pagina(doc, arena, stm);
    if (!(zona[2] > zona[0] && zona[3] > zona[1]) || sitio.caja[2] <= 1e-9 || sitio.caja[3] <= 1e-9) return false;
    /* Lo ligero, por su lienzo o su textura, que se pintan entre varios hilos; aquí iría en uno, y no compensa. */
    if (!sitio.lote) return false;
    const bp_val *grupo = bp_grupo_dic(doc, arena, dic);
    if (grupo) {
        const bp_val *vi = bp_dict_get_resolved(doc, arena, grupo, "I"), *vk = bp_dict_get_resolved(doc, arena, grupo, "K");
        if (vk && vk->type == BP_VAL_BOOL && vk->u.b) return false;
        int presupuesto = BP_GRUPO_MAX_RECURSOS_SIN;
        if (vi && vi->type == BP_VAL_BOOL && vi->u.b && bp_grupo_funde(doc, arena, res, &presupuesto, 0, NULL) &&
            (BP_FJ_GRABA(depth) || !bp_ld_leer_filas(surf, depth, (int)floor(zona[1]) - 1, (int)ceil(zona[3]) + 1) ||
             bp_grupo_sin_fondo(surf, zona[0], zona[1], zona[2], zona[3], BP_GRUPO_NO_AISLADO) != 0)) {
            return false;
        }
    }
    bp_mg_libro.mal = true; /* solo la primera vez */
    if (bp_fj_sin_pixeles(surf, false)) return true; /* FRANJAS: aquí no se graba */
    /* Se recorta con 1,25 píxeles de más, y a la orilla se le da después lo que la /BBox cubre de ella: así los píxeles que toca le
     * llegan enteros, también girada, y lo que sobra no pasa de los dos píxeles que guarda bp_recorte_orilla. */
    bp_recorte borde;
    bp_mat inv;
    bp_recorte_px *orilla = NULL;
    size_t n_orilla = 0;
    const double caja[4] = {fmin(c[0], c[2]), fmin(c[1], c[3]), fmax(c[0], c[2]), fmax(c[1], c[3])};
    if (!bp_mat_invert(g.ctm, &inv)) return false;
    sitio.recorta = bp_recorte_de_caja(caja, g.ctm, surf->w, surf->h, &borde);
    if (sitio.recorta) {
        orilla = bp_recorte_orilla(&borde, surf->w, surf->h, &n_orilla);
        if (!orilla) return false;
        const double mx = 1.25 * hypot(inv.a, inv.c), my = 1.25 * hypot(inv.b, inv.d);
        sitio.caja[0] -= mx; sitio.caja[2] += 2.0 * mx;
        sitio.caja[1] -= my; sitio.caja[3] += 2.0 * my;
    }
    bp_form_marcar_directo(num);
    bp_rs_ante(gs);
    /* Activar los recortes de fuera cambia su máscara, y puede soltar la de antes. */
    g.clip_mask = gs->clip_mask;
    memcpy(g.clip_caja, gs->clip_caja, sizeof(g.clip_caja));
    memcpy(g.clip_ruta, gs->clip_ruta, sizeof(g.clip_ruta));
    memcpy(g.clip_px, gs->clip_px, sizeof(g.clip_px));
    g.clip_fino = gs->clip_fino;
    g.clip_otro = gs->clip_otro;
    g.clip_ajeno = gs->clip_ajeno;
    g.clip_solo = gs->clip_solo;
    memcpy(g.clip_suya, gs->clip_suya, sizeof(g.clip_suya));
    g.clip_caja_de = gs->clip_caja_de;
    if (orilla) {
        bp_sitio_lienzo(surf, depth, -1);
        for (size_t j = 0; j < n_orilla; j++) memcpy(orilla[j].antes, &surf->rgba[4 * (size_t)orilla[j].i], sizeof(orilla[j].antes));
    }
    bp_sitio_lienzo(surf, depth, depth + 1);
    bp_sitio_ejecutar(doc, arena, &stm, 1, stm->u.stream.data_len, &sitio, surf, num_threads, depth + 1);
    bp_sitio_lienzo(surf, depth + 1, depth);
    if (orilla) bp_sitio_orilla(surf, orilla, n_orilla);
    return true;
}
