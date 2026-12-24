/* SPDX-License-Identifier: AGPL-3.0-only */
/* Texto con fuentes que no son Type3, lado del estado gráfico. Kripta Studios, 2026-12-20.
 * Se incluye desde bp_render.c, tras bp_apply_pending_clip. El contorno de cada cadena (Tj, o cada cadena
 * de un TJ) sale de bp_kf_trazar en el espacio de usuario y se pinta de una vez con los rasterizadores de
 * cobertura del motor según el modo de texto (ISO 32000-1, 9.3.6):
 *   0 relleno · 1 trazo · 2 relleno y trazo · 3 invisible · 4..7 lo mismo y además recorte.
 * Con relleno y trazo de colores distintos, letra a letra: el relleno de cada una va encima del trazo de la anterior.
 * Los modos 4..7 acumulan el contorno (ya en píxeles) y lo intersecan con el recorte al llegar ET: todos los del objeto
 * de texto son un solo trayecto, con la regla no nula. Donde se solapan dos glifos de sentidos opuestos no queda nada
 * (9.3.6, nota 2 de ISO 32000-2), y eso es cosa de las fuentes del PDF; en las que no trae, el sentido lo pone la cara
 * sustituta, y se les da a todas el mismo (bp_kf_antihoraria). */
typedef struct bp_kf_recorte {
    bp_path ruta; /* en píxeles */
    bool activo;
    int w, h;
} bp_kf_recorte;
static _Thread_local bp_kf_recorte bp_kf_rec_tls;

/* ET: aplica el recorte de texto que haya quedado pendiente. */
static void bp_kf_fin_texto(bp_gstate *gs, bp_surface *surf, int num_threads) {
    bp_kf_recorte *r = &bp_kf_rec_tls;
    if (!r->activo) return;
    r->activo = false;
    if (surf && surf->w == r->w && surf->h == r->h && surf->w > 0 && surf->h > 0) {
        /* si ningún glifo tocaba el lienzo, el recorte queda vacío: un rectángulo fuera de él */
        if (r->ruta.pt_len <= 0) bp_path_rect(&r->ruta, -16.0, -16.0, 1.0, 1.0);
        bp_mat ctm = gs->ctm;
        gs->ctm = bp_mat_identity();
        bp_apply_pending_clip(gs, &r->ruta, 1, surf->w, surf->h, num_threads);
        gs->ctm = ctm;
    }
    bp_path_free(&r->ruta);
}

/* Pinta el contorno de una cadena (en el espacio de usuario) con el relleno y el trazo del estado. Con A70
 * activo se encola en sus bandas como cualquier trayecto; lo que no quepa se pinta aquí tras vaciar la cola.
 * Con el lienzo de BG1 pendiente, van a su lista de dibujo (bp_ld_texto). Un relleno con patrón
 * (de mosaico o de sombreado) lo pinta bp_paint_fill con el contorno de los glifos como zona, igual que un
 * trayecto (9.3.6: el texto es un trayecto que se rellena), y un trazo con patrón, bp_trazo_patron. Con relleno y trazo
 * que hay que pintar como un solo objeto (bp_rt_aparte), lo hace bp_relleno_trazo, como B. Con máscara suave (11.6.4.3),
 * lo que sigue también va como un trayecto. */
static void bp_kf_pintar(bp_doc *doc, const bp_gstate *gs, const bp_relleno_ctx *rel, bp_path *ruta,
                         bool rellena, bool traza, double grosor, bp_surface *surf, int depth) {
    const bool objeto = rellena && traza && bp_rt_aparte(gs);
    if (!objeto && rellena && gs->fill_cs == BP_CS_PATTERN && gs->fill_pat_name[0]) {
        bp_paint_fill(doc, rel->arena, rel->rc, rel->fc, rel->resources, gs, ruta, false, rel->base_ctm, surf,
                      rel->num_threads, depth);
        rellena = false;
        if (!traza) return;
    }
    if (!objeto && traza && gs->stroke_cs == BP_CS_PATTERN) {
        if (rellena) bp_kf_pintar(doc, gs, rel, ruta, true, false, grosor, surf, depth);
        bp_gstate g = *gs; /* el trazo con el grosor de glifo */
        g.line_width = grosor;
        bp_trazo_patron(doc, rel->arena, rel->rc, rel->fc, rel->resources, &g, ruta, rel->base_ctm, surf,
                        rel->num_threads, depth);
        return;
    }
#ifdef KRIPTA_A70
    if (a70_tls) {
        a70_reg *r = a70_tls;
        if (rellena && !objeto && a70_try_fill(r, gs, ruta, false, surf, 1)) rellena = false;
        if (traza && !rellena) {
            bp_gstate g = *gs; /* el trazo con el grosor de glifo */
            g.line_width = grosor;
            if (a70_try_stroke(r, &g, ruta, surf)) traza = false;
        }
        if (!rellena && !traza) return;
        a70_direct_begin(r);
        bp_kf_pintar(doc, gs, rel, ruta, rellena, traza, grosor, surf, depth);
        a70_direct_end(r);
        return;
    }
#endif
    if (objeto || gs->smask_dict) {
        bp_gstate g = *gs; /* el trazo con el grosor de glifo */
        g.line_width = grosor;
        /* como abajo, los colores en un hilo; los patrones, que cubren más, en todos */
        const bool simple = gs->fill_cs != BP_CS_PATTERN && gs->stroke_cs != BP_CS_PATTERN;
        bp_ld_leer(surf, depth);
        const int nt = simple ? 1 : rel->num_threads;
        if (rellena && traza) {
            bp_relleno_trazo(doc, rel->arena, rel->rc, rel->fc, rel->resources, &g, ruta, false, rel->base_ctm, surf, nt, depth);
        } else if (rellena) {
            bp_paint_fill(doc, rel->arena, rel->rc, rel->fc, rel->resources, &g, ruta, false, rel->base_ctm, surf, nt, depth);
        } else {
            bp_trazo_color(doc, rel->arena, rel->rc, rel->fc, rel->resources, &g, ruta, &rel->base_ctm, surf, nt, depth);
        }
        return;
    }
    const bool recorta = bp_kf_rec_tls.activo || (gs->render_mode >= 4 && gs->render_mode <= 7);
    bp_ld_texto(gs, ruta, &rellena, &traza, grosor, recorta, surf, depth);
    if (rellena) {
        bp_rast_fill_path(ruta, gs->ctm, false, gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2], gs->fill_alpha,
                          gs->bm, gs->clip_mask, surf, 1);
    }
    if (traza) {
        bp_rast_stroke_path(ruta, gs->ctm, grosor, gs->line_cap, gs->line_join, gs->miter_limit, gs->dash_arr,
                            gs->dash_len, gs->dash_phase, gs->dash_largo, gs->stroke_rgb[0], gs->stroke_rgb[1], gs->stroke_rgb[2],
                            gs->stroke_alpha, gs->bm, gs->clip_mask, surf, 1);
    }
}

/* Fuente de la fuente actual del estado gráfico (búsqueda perezosa): su programa o una cara del sistema; NULL
 * si no se puede dibujar con este módulo. */
static inline const bp_kf_fuente *bp_kf_actual(bp_doc *doc, bp_gstate *gs) {
    if (gs->kf_res != gs->font_res_dict || strcmp(gs->kf_nombre, gs->font_name) != 0) {
        gs->kf = bp_kf_buscar(doc, gs->font_res_dict, gs->font_name);
        gs->kf_res = gs->font_res_dict;
        memcpy(gs->kf_nombre, gs->font_name, sizeof(gs->kf_nombre));
    }
    return gs->kf;
}

/* ¿La fuente actual es de escritura vertical? (los ajustes de TJ van entonces en y) */
static inline bool bp_kf_vertical(bp_doc *doc, bp_gstate *gs) {
    const bp_kf_fuente *f = bp_kf_actual(doc, gs);
    return f && bp_kf_es_vertical(f);
}

/* ¿Giran los contornos de la cadena, en el espacio de sus glifos, en sentido antihorario, como los de un Type 1? Los de
 * una TrueType van al revés. Lo dice el área con signo de todos, en la que los huecos restan menos que lo de fuera. */
static bool bp_kf_antihoraria(const bp_path *ruta, const bp_kf_estado *e) {
    double area = 0.0;
    for (int si = 0; si < ruta->sub_len; si++) {
        const bp_pt *p = ruta->pts + ruta->subs[si].start;
        for (int k = 2; k < BP_SUB_COUNT(&ruta->subs[si]); k++) {
            area += (p[k - 1].x - p[0].x) * (p[k].y - p[0].y) - (p[k].x - p[0].x) * (p[k - 1].y - p[0].y);
        }
    }
    const bool espejo = (e->tm.a * e->tm.d - e->tm.b * e->tm.c < 0.0) != (e->th < 0.0);
    return espejo ? area < 0.0 : area > 0.0;
}

/* ¿Se ve si el relleno de una letra va antes o después del trazo de la anterior? No, si son del mismo color; y lo que se
 * compone como un solo objeto (bp_rt_aparte) es toda la cadena. */
static inline bool bp_kf_letra_a_letra(const bp_gstate *gs) {
    return (gs->fill_cs == BP_CS_PATTERN || gs->stroke_cs == BP_CS_PATTERN ||
            memcmp(gs->fill_rgb, gs->stroke_rgb, sizeof(gs->fill_rgb)) != 0) && !bp_rt_aparte(gs);
}

/* Dibuja la cadena con la fuente actual (su programa incrustado o una cara del sistema) y avanza Tm. */
static void bp_kf_dibujar(bp_doc *doc, bp_gstate *gs, const bp_relleno_ctx *rel, const uint8_t *bytes,
                          size_t len, bp_surface *surf, int depth) {
    if (!bp_kf_actual(doc, gs)) return;

    int modo = gs->render_mode;
    if (modo < 0 || modo > 7) modo = 0;
    bool rellena = (modo == 0 || modo == 2 || modo == 4 || modo == 6) && gs->fill_alpha > 1e-7f;
    bool traza = (modo == 1 || modo == 2 || modo == 5 || modo == 6) && gs->stroke_alpha > 1e-7f;
    bool recorta = modo >= 4;
    bool lienzo = surf && surf->rgba && surf->w > 0 && surf->h > 0;

    if (rellena && traza && bp_kf_letra_a_letra(gs)) {
        const size_t una = bp_kf_primer_codigo(gs->kf, bytes, len);
        if (una < len && ((gs->fill_cs != BP_CS_PATTERN && gs->stroke_cs != BP_CS_PATTERN) || bp_kf_sueltas(doc, len / una))) {
            for (size_t n = una; len > 0; bytes += n, len -= n) {
                n = bp_kf_primer_codigo(gs->kf, bytes, len);
                bp_kf_dibujar(doc, gs, rel, bytes, n, surf, depth);
            }
            return;
        }
    }

    bp_kf_estado e;
    e.tm = gs->tm;
    e.ctm = gs->ctm;
    e.tam = gs->font_size;
    e.tc = gs->char_space;
    e.tw = gs->word_space;
    e.th = gs->h_scale / 100.0;
    e.subida = gs->text_rise;
    e.w = lienzo ? surf->w : 0;
    e.h = lienzo ? surf->h : 0;
    e.margen = 0.0;
    double grosor = gs->line_width;
    if (traza) {
        /* el contorno de un glifo nunca se traza más fino que un píxel de dispositivo, como hace PDFium (con
         * todo trazo): a 0,3 pt y 96 ppp, la cobertura exacta deja letras huecas casi invisibles. Por arriba,
         * un millón de píxeles ya cubre cualquier lienzo (y descarta grosores no finitos). */
        double esc = bp_mat_scale(gs->ctm);
        if (esc > 1e-12) {
            double px = fabs(grosor) * esc;
            if (px < 1.0) grosor = 1.0 / esc;
            else if (!(px <= 1e6)) grosor = 1e6 / esc;
        }
        double m = 0.5 * fabs(grosor) * esc * (gs->miter_limit > 1.0 ? gs->miter_limit : 1.0);
        e.margen = (m < 1e6) ? m : 1e6;
    }

    /* agotada la pintura de texto de la página, la cadena solo avanza la pluma (y recorta, si toca) */
    if ((rellena || traza) && !bp_kf_queda(doc)) rellena = traza = false;

    bp_path ruta;
    bp_path_init(&ruta);
    double dx = 0.0, dy = 0.0;
    bool hubo = false;
    bp_kf_trazar(gs->kf, bytes, len, &e, (lienzo && (rellena || traza || recorta)) ? &ruta : NULL, &dx, &dy, &hubo);

    if (ruta.pt_len > 0 && (rellena || traza)) {
        /* se pintan los subcaminos que caben en la pintura que queda: todos, los primeros o ninguno */
        bp_path parte = ruta;
        parte.sub_len = bp_kf_gastar_ruta(doc, gs->ctm, &ruta, traza ? e.margen : 0.0, surf->w, surf->h);
        if (parte.sub_len < ruta.sub_len) parte.pt_len = ruta.subs[parte.sub_len].start;
        if (parte.sub_len > 0) bp_kf_pintar(doc, gs, rel, &parte, rellena, traza, grosor, surf, depth);
    }
    if (recorta && lienzo && hubo) {
        bp_kf_recorte *r = &bp_kf_rec_tls;
        if (!r->activo || r->w != surf->w || r->h != surf->h) {
            bp_path_free(&r->ruta);
            bp_path_init(&r->ruta);
            r->activo = true;
            r->w = surf->w;
            r->h = surf->h;
        }
        const bool reves = bp_kf_es_sustituta(gs->kf) && bp_kf_antihoraria(&ruta, &e);
        for (int si = 0; si < ruta.sub_len && r->ruta.pt_len < BP_KF_MAX_PUNTOS; si++) {
            const bp_subpath *sp = &ruta.subs[si];
            int n = BP_SUB_COUNT(sp);
            for (int k = 0; k < n; k++) {
                double px, py;
                const bp_pt *p = &ruta.pts[sp->start + (reves && k > 0 ? n - k : k)];
                bp_mat_apply(gs->ctm, p->x, p->y, &px, &py);
                if (k == 0) bp_path_move(&r->ruta, px, py);
                else bp_path_line(&r->ruta, px, py);
            }
            if (n > 0) bp_path_close(&r->ruta);
        }
    }
    bp_path_free(&ruta);

    bp_mat avance = {1.0, 0.0, 0.0, 1.0, dx, dy};
    gs->tm = bp_mat_mul(avance, gs->tm);
}
