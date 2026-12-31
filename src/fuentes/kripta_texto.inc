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
typedef struct bp_kf_giro { double x0, y0, x1, y1, area; } bp_kf_giro; /* caja y área con signo de un contorno */

/* El recorte pendiente es del contenido que lo empezó: si acaba sin ET, no pasa al que lo llama ni a la página siguiente, y lo
 * que se dibuja dentro (un glifo Type3) no toca el de fuera. */
static bp_kf_recorte bp_kf_recorte_apartar(void) {
    const bp_kf_recorte fuera = bp_kf_rec_tls;
    memset(&bp_kf_rec_tls, 0, sizeof(bp_kf_rec_tls));
    return fuera;
}
static void bp_kf_recorte_volver(bp_kf_recorte fuera) {
    bp_path_free(&bp_kf_rec_tls.ruta);
    bp_kf_rec_tls = fuera;
}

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
        r->ruta.de_texto = true;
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
                         bool rellena, bool traza, double grosor, bp_surface *surf, int depth, bp_pt *extremos) {
    const bool objeto = rellena && traza && bp_rt_aparte(gs);
    ruta->de_texto = true;
    if (gs->aplazado && (objeto || gs->smask_dict || (rellena && gs->fill_cs == BP_CS_PATTERN) ||
                         (traza && gs->stroke_cs == BP_CS_PATTERN))) {
        bp_ld_sin_aplazar(gs, surf, depth);
    } else if (gs->aplazado && (rellena || traza)) {
        int c[4];
        const bp_path corta = {.pts = extremos, .pt_len = 2};
        const bp_path *para_caja = extremos ? &corta : ruta;
        if (traza) {
            const bp_mat m = gs->ctm;
            const double inglete = gs->miter_limit > 0.0 ? gs->miter_limit : 10.0;
            const double medio = 0.5 * fmax(1.0, grosor * sqrt(m.a * m.a + m.b * m.b + m.c * m.c + m.d * m.d));
            bp_caja_ruta_margen(para_caja, m, medio * fmax(1.5, inglete) + 2.0, surf->w, surf->h, c);
        } else {
            bp_caja_ruta(para_caja, gs->ctm, surf->w, surf->h, c);
        }
        if (bp_ld_ante(gs, surf, depth, c, BP_LD_DURO)) {
            if (!traza || gs->dash_len <= 0) return;
            rellena = false; /* sus guiones se cobran aunque no se vean (bp_ld_meter_linea) */
        }
    }
    if (!objeto && rellena && gs->fill_cs == BP_CS_PATTERN && gs->fill_pat_name[0]) {
        bp_paint_fill_fino(doc, rel->arena, rel->rc, rel->fc, rel->resources, gs, ruta, false, rel->base_ctm, surf,
                      0, rel->num_threads, depth);
        rellena = false;
        if (!traza) return;
    }
    if (!objeto && traza && gs->stroke_cs == BP_CS_PATTERN) {
        if (rellena) bp_kf_pintar(doc, gs, rel, ruta, true, false, grosor, surf, depth, extremos);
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
        bp_kf_pintar(doc, gs, rel, ruta, rellena, traza, grosor, surf, depth, extremos);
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
            bp_paint_fill_fino(doc, rel->arena, rel->rc, rel->fc, rel->resources, &g, ruta, false, rel->base_ctm, surf, 0, nt, depth);
        } else {
            bp_trazo_color(doc, rel->arena, rel->rc, rel->fc, rel->resources, &g, ruta, &rel->base_ctm, surf, nt, depth);
        }
        return;
    }
    const bool recorta = bp_kf_rec_tls.activo || (gs->render_mode >= 4 && gs->render_mode <= 7);
    bp_ld_texto(gs, ruta, &rellena, &traza, grosor, recorta, surf, depth, extremos);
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

/* ¿Hay algún contorno que gira al revés que los demás, sin ser el hueco de otro, y que se pueda pisar con uno de ellos? La cadena
 * se pinta como un solo trayecto con la regla no nula, y donde se pisen no quedaría nada, cuando cada glifo se pinta aparte
 * (9.4). Un hueco no da problemas: lo que otra letra tenga encima suma. Hueco es el que cae en la caja de otro del sentido
 * contrario, y se pueden pisar los que tienen cajas que se cortan. */
static bool bp_kf_del_reves(const bp_path *ruta, const bp_kf_resumen *res) {
    enum { CERCA = 64 };
    const int n = ruta->sub_len;
    if (bp_kf_solo_huecos(res, ruta)) return false;
    int mas = 0, menos = 0;
    double total = 0.0;
    bp_kf_giro *g = NULL, corto[CERCA];
    if (n < 2) return false;
    g = n <= CERCA ? corto : (bp_kf_giro *)malloc((size_t)n * sizeof(*g));
    if (!g) return false;
    for (int si = 0; si < n; si++) {
        const bp_pt *p = ruta->pts + ruta->subs[si].start;
        const int m = BP_SUB_COUNT(&ruta->subs[si]);
        bp_kf_giro c = {0.0, 0.0, 0.0, 0.0, 0.0};
        if (m > 0) {
            c.x0 = c.x1 = p[0].x;
            c.y0 = c.y1 = p[0].y;
        }
        for (int k = 1; k < m; k++) {
            if (p[k].x < c.x0) c.x0 = p[k].x;
            if (p[k].x > c.x1) c.x1 = p[k].x;
            if (p[k].y < c.y0) c.y0 = p[k].y;
            if (p[k].y > c.y1) c.y1 = p[k].y;
            c.area += (p[k - 1].x - p[0].x) * (p[k].y - p[0].y) - (p[k].x - p[0].x) * (p[k - 1].y - p[0].y);
        }
        total += c.area;
        if (c.area > 0.0) mas++;
        else if (c.area < 0.0) menos++;
        g[si] = c;
    }
    bool hay = false;
    if (mas && menos) {
        for (int si = 0; si < n && !hay; si++) {
            const bp_kf_giro *c = &g[si];
            if (c->area == 0.0 || (c->area > 0.0) == (total > 0.0)) continue;
            bool hueco = false, pisa = false;
            for (int d = 1; d < CERCA && !hueco && (si - d >= 0 || si + d < n); d++) {
                for (int s = -1; s <= 1 && !hueco; s += 2) {
                    const int j = si + s * d;
                    if (j < 0 || j >= n || (g[j].area > 0.0) == (c->area > 0.0) || g[j].area == 0.0) continue;
                    hueco = c->x0 >= g[j].x0 && c->x1 <= g[j].x1 && c->y0 >= g[j].y0 && c->y1 <= g[j].y1;
                    pisa = pisa || (c->x0 < g[j].x1 && c->x1 > g[j].x0 && c->y0 < g[j].y1 && c->y1 > g[j].y0);
                }
            }
            hay = pisa && !hueco;
        }
    }
    if (g != corto) free(g);
    return hay;
}

/* ¿Se ve si el relleno de una letra va antes o después del trazo de la anterior? No, si son del mismo color; y lo que se
 * compone como un solo objeto (bp_rt_aparte) es toda la cadena. */
static inline bool bp_kf_letra_a_letra(const bp_gstate *gs) {
    return (gs->fill_cs == BP_CS_PATTERN || gs->stroke_cs == BP_CS_PATTERN ||
            memcmp(gs->fill_rgb, gs->stroke_rgb, sizeof(gs->fill_rgb)) != 0) && !bp_rt_aparte(gs);
}

/* Memoria para el contorno entre cadenas. La presta la página o el intérprete por trozos.
 * Se retienen a lo sumo 65.536 puntos y otros tantos subtrayectos (1,5 MiB). */
static _Thread_local bp_path *bp_kf_ruta_tls;

static void bp_kf_ruta_soltar(bp_path *prestada, bp_path *ruta) {
    enum { GUARDAR = 1 << 16 }; /* puntos */
    if (!prestada || ruta->pt_cap > GUARDAR || ruta->sub_cap > GUARDAR) {
        bp_path_free(ruta);
    } else {
        bp_path_reset(ruta);
    }
    if (prestada) {
        *prestada = *ruta;
        bp_kf_ruta_tls = prestada;
    }
}

/* ¿Llega el subtrayecto sp de ruta a la caja c? */
static bool bp_kf_toca(const bp_path *ruta, const bp_subpath *sp, bp_mat m, const double c[4]) {
    double x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
    for (int k = 0; k < BP_SUB_COUNT(sp); k++) {
        double x, y;
        bp_mat_apply(m, ruta->pts[sp->start + k].x, ruta->pts[sp->start + k].y, &x, &y);
        x0 = fmin(x0, x), x1 = fmax(x1, x), y0 = fmin(y0, y), y1 = fmax(y1, y);
    }
    return x1 >= c[0] - 1.0 && x0 <= c[2] + 1.0 && y1 >= c[1] - 1.0 && y0 <= c[3] + 1.0;
}

/* bp_tk_empezar con lo que sale el trazo de una cadena. */
static bool bp_tk_cadena(bp_tk_obra *o, const bp_gstate *gs, const bp_path *ruta, bool traza, double grosor, bp_surface *surf, int depth, bool translucida) {
    const bp_mat m = gs->ctm;
    const double inglete = gs->miter_limit > 0.0 ? gs->miter_limit : 10.0;
    const double medio = 0.5 * fmax(1.0, grosor * sqrt(m.a * m.a + m.b * m.b + m.c * m.c + m.d * m.d));
    return bp_tk_empezar(o, gs, ruta, traza ? medio * fmax(1.5, inglete) + 2.0 : 0.0, surf, depth, translucida);
}

/* ¿Se cortan las cajas de dos letras de la cadena, con grosor de margen? Sin mirar qué cae en la superficie: en una ventana, lo mismo que en la
 * página. Las cajas van en el espacio de usuario: con la letra girada sobra algo. */
static bool bp_kf_se_pisan(const bp_gstate *gs, const uint8_t *bytes, size_t len, double grosor) {
    enum { CERCA = 64 };
    double v[CERCA][4];
    int n = 0;
    bp_path una;
    bp_path_init(&una);
    bp_kf_resumen res;
    bp_kf_estado e = {.tm = gs->tm, .ctm = gs->ctm, .tam = gs->font_size, .tc = gs->char_space, .tw = gs->word_space, .th = gs->h_scale / 100.0,
                      .subida = gs->text_rise, .w = 1, .h = 1, .margen = 1e7, .pagina = bp_cuenta_hilo ? bp_cuenta_hilo->pagina : 0u, .res = &res};
    bool pisan = false;
    for (size_t de; len > 0 && !pisan; bytes += de, len -= de) {
        double dx = 0.0, dy = 0.0;
        bool hubo;
        de = bp_kf_primer_codigo(gs->kf, bytes, len);
        bp_path_reset(&una);
        bp_kf_trazar(gs->kf, bytes, de, &e, &una, &dx, &dy, &hubo);
        e.tm = bp_mat_mul((bp_mat){1.0, 0.0, 0.0, 1.0, dx, dy}, e.tm);
        if (!(res.x0 <= res.x1)) continue;
        const double c[4] = {res.x0 - grosor, res.y0 - grosor, res.x1 + grosor, res.y1 + grosor};
        for (int k = n > CERCA ? n - CERCA : 0; k < n && !pisan; k++) {
            const double *o = v[k % CERCA];
            pisan = c[0] < o[2] && c[2] > o[0] && c[1] < o[3] && c[3] > o[1];
        }
        memcpy(v[n++ % CERCA], c, sizeof(c));
    }
    bp_path_free(&una);
    return pisan;
}

/* Dibuja la cadena con la fuente actual (su programa incrustado o una cara del sistema) y avanza Tm. */
static void bp_kf_dibujar(bp_doc *doc, bp_gstate *gs, const bp_relleno_ctx *rel, const uint8_t *bytes,
                          size_t len, bp_surface *surf, int depth) {
    if (!bp_kf_actual(doc, gs)) return;

    int modo = gs->render_mode;
    if (modo < 0 || modo > 7) modo = 0;
    bp_tk *const tk = &bp_tk_tls;
    const bool quita = bp_tk_quita(tk, gs);
    bool rellena = (modo == 0 || modo == 2 || modo == 4 || modo == 6) && (gs->fill_alpha > 1e-7f || (quita && gs->fill_cs != BP_CS_PATTERN));
    /* Un trazo sin opacidad no le quita el borde al relleno de su letra, como en B: con relleno, no cuenta. */
    bool traza = ((modo == 1 || modo == 5) && (gs->stroke_alpha > 1e-7f || (quita && gs->stroke_cs != BP_CS_PATTERN))) ||
                 ((modo == 2 || modo == 6) && gs->stroke_alpha > 1e-7f);
    bool recorta = modo >= 4;
    bool lienzo = surf && surf->rgba && surf->w > 0 && surf->h > 0;
    const bool translucida = bp_tk_translucido(gs, rellena, traza);
    /* Con un patrón, o dentro de una letra Type3, como si no hubiera /TK. */
    const bool lisa = bp_t3_nivel == 0 && !(rellena && gs->fill_cs == BP_CS_PATTERN) && !(traza && gs->stroke_cs == BP_CS_PATTERN);
    if (!lisa) tk->vivo = false;
    else if (translucida) tk->empezado = true;
    if (translucida && lisa && lienzo && (gs->tk_no || (tk->abierto && rellena && traza))) { /* cada letra, un elemento (9.3.8) */
        const size_t una = bp_kf_primer_codigo(gs->kf, bytes, len);
        if (una < len && bp_kf_se_pisan(gs, bytes, len, traza ? fabs(gs->line_width) : 0.0)) {
            tk->sola = false;
            for (size_t n = una; len > 0; bytes += n, len -= n) {
                n = bp_kf_primer_codigo(gs->kf, bytes, len);
                bp_kf_dibujar(doc, gs, rel, bytes, n, surf, depth);
            }
            return;
        }
    }

    if (quita && !tk->vivo) { /* no hay qué quitar: sin opacidad no pinta */
        rellena = rellena && gs->fill_alpha > 1e-7f;
        traza = traza && gs->stroke_alpha > 1e-7f;
    }

    if (rellena && traza && bp_kf_letra_a_letra(gs)) {
        const size_t una = bp_kf_primer_codigo(gs->kf, bytes, len);
        if (una < len && ((gs->fill_cs != BP_CS_PATTERN && gs->stroke_cs != BP_CS_PATTERN) || bp_kf_sueltas(doc, len / una))) {
            tk->sola = false;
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
    e.memo = NULL;
    e.pagina = bp_cuenta_hilo ? bp_cuenta_hilo->pagina : 0u;
    e.falta = NULL;
    bp_kf_resumen res;
    e.res = &res;
    double grosor = gs->line_width;
    bool fino = false;
    if (traza) {
        /* El borde de una letra pinta lo que mide, también con menos de un píxel: el de la negrita que inventa Word (Tr 2 con
         * un tercio de punto) engordado a un píxel tapa los huecos de la letra pequeña. Sin relleno debajo no baja de un cuarto
         * de píxel: la letra se perdería. Con grosor 0 es la línea más fina, de un píxel (8.4.3.2), y con un píxel justo va igual, lo
         * diga como lo diga el redondeo de la escala. Por arriba, un millón de píxeles ya cubre cualquier lienzo (y descarta grosores
         * no finitos). */
        double esc = bp_mat_scale(gs->ctm);
        if (esc > 1e-12) {
            double px = fabs(grosor) * esc;
            fino = px > 0.0 && px < 1.0 - 1e-6;
            if (!fino && !(px > 1.0)) grosor = 1.0 / esc;
            else if (!rellena && px < 0.25) grosor = 0.25 / esc;
            else if (!(px <= 1e6)) grosor = 1e6 / esc;
        }
        double m = 0.5 * fabs(grosor) * esc * (gs->miter_limit > 1.0 ? gs->miter_limit : 1.0);
        e.margen = (m < 1e6) ? m : 1e6;
    }

    /* En una ventana, el recorte lleva también las letras que solo se ven en la página entera: sin ninguna sería otro, un rectángulo. En
     * una celda o una textura no: su superficie no es un trozo de la página, y la caja de ésta no dice qué letras se ven en ella. */
    int trozo[4];
    const double margen = e.margen, *const toda = bp_c1_entera;
    const bool aparte = recorta && lienzo && bp_vt_entera(surf, trozo);
    if (aparte) e.margen = fmax(margen, fmin(1e6, fmax(fmax(-toda[0], -toda[1]), fmax(toda[2] - surf->w, toda[3] - surf->h))));

    /* agotada la pintura de texto de la página, la cadena solo avanza la pluma (y recorta, si toca) */
    if ((rellena || traza) && !bp_kf_queda(doc)) rellena = traza = false;

    bp_path *const prestada = bp_kf_ruta_tls; /* mientras se pinta esta, otra no la tiene */
    bp_path ruta;
    bp_kf_ruta_tls = NULL;
    if (prestada) ruta = *prestada;
    else bp_path_init(&ruta);
    double dx = 0.0, dy = 0.0;
    bool hubo = false;
    bp_kf_trazar(gs->kf, bytes, len, &e, (lienzo && (rellena || traza || recorta)) ? &ruta : NULL, &dx, &dy, &hubo);

    if (ruta.pt_len > 0 && rellena) {
        const size_t una = bp_kf_primer_codigo(gs->kf, bytes, len);
        if (una < len && ((!gs->smask_dict && gs->bm == BP_BM_NORMAL) || (tk->abierto && lisa)) && !(traza && bp_rt_aparte(gs)) && bp_kf_del_reves(&ruta, &res) &&
            (gs->fill_cs != BP_CS_PATTERN || bp_kf_sueltas(doc, len / una))) { /* letra a letra */
            bp_kf_ruta_soltar(prestada, &ruta);
            tk->sola = false;
            for (size_t n = una; len > 0; bytes += n, len -= n) {
                n = bp_kf_primer_codigo(gs->kf, bytes, len);
                bp_kf_dibujar(doc, gs, rel, bytes, n, surf, depth);
            }
            return;
        }
    }
    if (ruta.pt_len > 0 && (rellena || traza)) {
        /* se pintan los subcaminos que caben en la pintura que queda: todos, los primeros o ninguno */
        bp_path parte = ruta;
        parte.borde_fino = fino;
        parte.sub_len = bp_kf_gastar_ruta(doc, gs->ctm, &ruta, &res, traza ? margen : 0.0, surf->w, surf->h);
        if (parte.sub_len < ruta.sub_len) parte.pt_len = ruta.subs[parte.sub_len].start;
        if (parte.sub_len > 0) {
            /* Cuando cada eje depende solo de una coordenada, los extremos de la caja de la cadena
             * dan los de los puntos ya colocados, también si se invierten o se intercambian los ejes. */
            const bp_mat m = gs->ctm;
            const bool recta = (m.b == 0.0 && m.c == 0.0) || (m.a == 0.0 && m.d == 0.0);
            const bool entera = parte.sub_len == ruta.sub_len && res.puntos == ruta.pt_len && !res.suelto && isfinite(res.area);
            bp_pt extremos[2] = {{res.x0, res.y0}, {res.x1, res.y1}};
            bp_ko_letras(surf, gs, &parte, traza, grosor);
            bp_tk_obra obra;
            const bool junta = lisa && bp_tk_mira(tk, gs, rellena, traza) && !(tk->sola && !tk->vivo) && bp_tk_cadena(&obra, gs, &parte, traza, grosor, surf, depth, translucida);
            bp_kf_pintar(doc, gs, rel, &parte, rellena, traza, grosor, surf, depth, recta && entera ? extremos : NULL);
            if (junta && obra.malas > 0) {
                bp_gstate g = *gs;
                bp_surface forma = bp_tk_forma(surf, &g);
                bp_kf_pintar(doc, &g, rel, &parte, rellena, traza, grosor, &forma, depth, NULL);
            }
            if (junta) bp_tk_acabar(&obra, surf);
        }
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
        const double propia[4] = {0.0, 0.0, surf->w, surf->h};
        const bool reves = bp_kf_es_sustituta(gs->kf) && bp_kf_antihoraria(&ruta, &e);
        for (int si = 0; si < ruta.sub_len && r->ruta.pt_len < BP_KF_MAX_PUNTOS; si++) {
            const bp_subpath *sp = &ruta.subs[si];
            int n = BP_SUB_COUNT(sp);
            if (aparte && !bp_kf_toca(&ruta, sp, gs->ctm, toda) && !bp_kf_toca(&ruta, sp, gs->ctm, propia)) continue;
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
    bp_kf_ruta_soltar(prestada, &ruta);

    bp_mat avance = {1.0, 0.0, 0.0, 1.0, dx, dy};
    gs->tm = bp_mat_mul(avance, gs->tm);
}
