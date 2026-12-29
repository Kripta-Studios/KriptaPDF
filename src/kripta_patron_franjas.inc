/* SPDX-License-Identifier: AGPL-3.0-only */
/* B1 (Kripta Studios, 2026-12-18): relleno con patrón de mosaico
 * por franjas del lienzo diferido. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * src/bp_mesh_pat.c lo incluye solo con KRIPTA_B1, después de bp_render_tiling_pattern_fill.
 *
 * bp_bg1_patron_preparar repite el cuerpo de bp_render_tiling_pattern_fill hasta el reparto de filas (análisis
 * del árbol de patrones, descenso de la vista y trabajo base): lo que cambie en uno va también en el otro. Se
 * diferencian en que aquí los límites del relleno se convierten con bp_ent, que los acota, y en lo que
 * devuelven (kripta_lienzo.h).
 * bp_bg1_patron_franja pinta las filas de una franja con el mismo bp_pat_worker. El valor de cada píxel solo
 * depende del trabajo base y de (px, py), no de qué filas se piden juntas, así que cada píxel recibe la misma
 * escritura que con el relleno pintado de una vez. */
#ifndef BP_BG1_PAT_INC
#define BP_BG1_PAT_INC

struct bp_bg1_patron {
    bp_pat_job base_job;
    int iy0, iy1;
    bp_arena arena; /* la celda y su árbol */
};

static int bp_bg1_montar(bp_doc *doc, bp_bg1_patron *pj, const bp_val *pat_stm, const float color[3],
                         bp_mat page_ctm,
                         double rx0, double ry0, double rx1, double ry1,
                         const uint8_t *clip_mask, float alpha, bp_blend_mode bm,
                         bp_surface *surf, int num_threads) {
    bp_arena *arena = &pj->arena;
    if (!doc || !pat_stm || !surf || !surf->rgba || surf->w <= 0 || surf->h <= 0) {
        return 0;
    }

    if (rx0 > rx1) { double t = rx0; rx0 = rx1; rx1 = t; }
    if (ry0 > ry1) { double t = ry0; ry0 = ry1; ry1 = t; }

    int ix0 = bp_ent(floor(rx0));
    int iy0 = bp_ent(floor(ry0));
    int ix1 = bp_ent(ceil(rx1));
    int iy1 = bp_ent(ceil(ry1));
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 > surf->w) ix1 = surf->w;
    if (iy1 > surf->h) iy1 = surf->h;
    if (ix0 >= ix1 || iy0 >= iy1) return 0;

    bp_pat_cache cache;
    memset(&cache, 0, sizeof(cache));
    bp_pat_node *root = bp_parse_pattern_node(doc, arena, pat_stm, color, &cache, 0);
    if (cache.rechazado) return -2;
    if (!root || !root->has_inv) return 0;

    bp_mat inv_page;
    double scx, scy, rw, rh, page_x, page_y;
    if (!bp_pat_ancla(page_ctm, ix0, iy0, ix1, iy1, &inv_page, &scx, &scy, &rw, &rh, &page_x, &page_y)) return 0;
    double ox, oy;
    bp_mat_apply(root->inv_matrix, page_x, page_y, &ox, &oy);

    bp_mat dev_to_pat = bp_mat_mul(inv_page, root->inv_matrix);
    double ux = dev_to_pat.a, uy = dev_to_pat.b;
    double vx = dev_to_pat.c, vy = dev_to_pat.d;
    bp_pat_medias(root, ux, uy, vx, vy);

    const bp_pat_node *cur_pat = root;
    double wx = bp_wrap_cell(ox, cur_pat->bx0, cur_pat->cell_x1, cur_pat->xstep, cur_pat->inv_xstep);
    double wy = bp_wrap_cell(oy, cur_pat->by0, cur_pat->cell_y1, cur_pat->ystep, cur_pat->inv_ystep);

    bool solid_fill = false;
    float solid_rgb[3] = {0.0f, 0.0f, 0.0f};

    /* Viewport Fast-Descent for extreme zoom (e.g. 10^20x) */
    for (int depth = 0; depth < 256; depth++) {
        if (!cur_pat->ops_within_cell) break;

        double hx = fabs(ux) * rw + fabs(vx) * rh;
        double hy = fabs(uy) * rw + fabs(vy) * rh;
        if (hx >= 0.25 * cur_pat->xstep || hy >= 0.25 * cur_pat->ystep) break;

        double mx = hx + 4e-15 * (fabs(wx) + cur_pat->xstep);
        double my = hy + 4e-15 * (fabs(wy) + cur_pat->ystep);

        double vx0 = wx - mx, vx1 = wx + mx;
        double vy0 = wy - my, vy1 = wy + my;

        if (vx0 <= cur_pat->bx0 || vx1 >= cur_pat->cell_x1 ||
            vy0 <= cur_pat->by0 || vy1 >= cur_pat->cell_y1) {
            break;
        }
        if (vx1 > cur_pat->bx1 || vy1 > cur_pat->by1) break;
        cur_pat = bp_pat_afinar_cerca(cur_pat, vx0, vy0, vx1, vy1, ux, uy, vx, vy);

        bool matched_descent = false;
        bool blocked = false;
        for (int i = cur_pat->n_ops - 1; i >= 0; i--) {
            const bp_pat_op *op = &cur_pat->ops[i];
            if (bp_box_fuera_op(op, vx0, vy0, vx1, vy1)) continue;

            if (bp_box_inside_op(op, vx0, vy0, vx1, vy1)) {
                if (op->child) {
                    const bp_pat_node *ch = op->child;
                    if (ch->has_inv) {
                        bool can_descend = !ch->has_transparency;
                        if (!can_descend) {
                            can_descend = true;
                            for (int j = i - 1; j >= 0; j--) {
                                const bp_pat_op *below = &cur_pat->ops[j];
                                if (!bp_box_fuera_op(below, vx0, vy0, vx1, vy1)) {
                                    can_descend = false;
                                    break;
                                }
                            }
                        }
                        if (can_descend) {
                            bp_mat im = ch->inv_matrix;
                            double nox = im.a * wx + im.c * wy + im.e;
                            double noy = im.b * wx + im.d * wy + im.f;
                            double nux = im.a * ux + im.c * uy;
                            double nuy = im.b * ux + im.d * uy;
                            double nvx = im.a * vx + im.c * vy;
                            double nvy = im.b * vx + im.d * vy;
                            cur_pat = ch;
                            ux = nux; uy = nuy; vx = nvx; vy = nvy;
                            wx = bp_wrap_cell(nox, cur_pat->bx0, cur_pat->cell_x1, cur_pat->xstep, cur_pat->inv_xstep);
                            wy = bp_wrap_cell(noy, cur_pat->by0, cur_pat->cell_y1, cur_pat->ystep, cur_pat->inv_ystep);
                            matched_descent = true;
                            break;
                        }
                    }
                } else {
                    solid_fill = true;
                    solid_rgb[0] = op->rgb[0];
                    solid_rgb[1] = op->rgb[1];
                    solid_rgb[2] = op->rgb[2];
                    break;
                }
            }
            blocked = true;
            break;
        }

        if (solid_fill || blocked || !matched_descent) break;
    }

    bool exact_int_rect = (fabs(rx0 - (double)ix0) < 1e-6 && fabs(rx1 - (double)ix1) < 1e-6 &&
                           fabs(ry0 - (double)iy0) < 1e-6 && fabs(ry1 - (double)iy1) < 1e-6);

    bp_pat_job base_job;
    memset(&base_job, 0, sizeof(base_job));
    base_job.ix0 = ix0; base_job.ix1 = ix1;
    base_job.rx0 = rx0; base_job.ry0 = ry0;
    base_job.rx1 = rx1; base_job.ry1 = ry1;
    base_job.exact_int_rect = exact_int_rect;
    base_job.solid_fill = solid_fill;
    memcpy(base_job.solid_rgb, solid_rgb, sizeof(solid_rgb));
    base_job.cur_pat = solid_fill ? cur_pat : bp_pat_afinar_vista(cur_pat, wx, wy, rw, rh, ux, uy, vx, vy);
    base_job.scx = scx; base_job.scy = scy;
    base_job.wx = wx; base_job.wy = wy;
    base_job.ux = ux; base_job.uy = uy;
    base_job.vx = vx; base_job.vy = vy;
    base_job.clip_mask = clip_mask;
    base_job.alpha = alpha;
    base_job.bm = bm;
    base_job.surf = surf;
    base_job.hilos = num_threads;
    base_job.pa = bp_pa_elegir(&base_job, iy0, iy1, (size_t)(ix1 - ix0) * (size_t)(iy1 - iy0));
    pj->base_job = base_job;
    pj->iy0 = iy0;
    pj->iy1 = iy1;
    return bp_pat_vale(&base_job, root) ? 1 : -2;
}

int bp_bg1_patron_preparar(bp_doc *doc, bp_arena *arena, const bp_val *pat_stm, const float color[3],
                           bp_mat page_ctm, bp_mat fill_ctm,
                           double rx0, double ry0, double rx1, double ry1,
                           const uint8_t *clip_mask, float alpha, bp_blend_mode bm,
                           bp_surface *surf, int num_threads, bp_bg1_patron **out, int *oy0, int *oy1) {
    (void)fill_ctm;
    *out = NULL;
    bp_bg1_patron *pj = (bp_bg1_patron *)calloc(1, sizeof(*pj));
    if (!pj) return -1;
    bp_arena_init(&pj->arena, BP_PAT_ARENA);
    bp_arena sueltos; /* el árbol no apunta a nada de lo que lee: no hace falta para pintarlo */
    bp_arena_init(&sueltos, BP_PAT_ARENA);
    pj->arena.lee = arena;
    pj->arena.sueltos = &sueltos;
    const int r = bp_bg1_montar(doc, pj, pat_stm, color, page_ctm, rx0, ry0, rx1, ry1, clip_mask, alpha, bm, surf, num_threads);
    pj->arena.lee = pj->arena.sueltos = NULL;
    bp_arena_free(&sueltos);
    if (r != 1) {
        bp_bg1_patron_liberar(pj);
        return r;
    }
    *out = pj;
    *oy0 = pj->iy0;
    *oy1 = pj->iy1;
    return 1;
}

void bp_bg1_patron_franja(bp_bg1_patron *pj, bp_surface *surf, int Y0, int Y1) {
    bp_pat_job job = pj->base_job;
    job.surf = surf; /* la de la página o su teselo, con las mismas coordenadas */
    job.y0 = Y0 > pj->iy0 ? Y0 : pj->iy0;
    job.y1 = Y1 < pj->iy1 ? Y1 : pj->iy1;
    if (job.y0 >= job.y1) return;
    bp_pat_worker(&job);
}

/* B2 (Kripta Studios, 2026-12-19): periodo del relleno (kripta_patron_periodo.inc). Se
 * prepara al guardar el relleno y se calcula por trozos al pintar las franjas. conv8 es la conversión
 * de la página, para tener también el periodo opaco en RGBA8. */
void bp_b2_patron_periodo(bp_bg1_patron *pj, void (*conv8)(const float *, uint8_t *, size_t)) {
    bp_b2_periodo(&pj->base_job, pj->iy0, pj->iy1);
    if (pj->base_job.b2) pj->base_job.b2->conv8 = conv8;
}

/* Si el relleno tiene periodo y, en las filas [Y0, Y1), escribe todos los píxeles de la superficie
 * por la escritura directa de bp_pat_write_px (normal, sin premultiplicar, alfa por máscara 255 por
 * cobertura >= 1 - 1e-6), cada píxel queda (r, g, b, 1) del periodo, sea lo que fuera lo de debajo:
 * devuelve el periodo en RGBA8 (calculando los trozos que falten) y su fase; si no, NULL. */
const uint8_t *bp_b2_patron_opaco(bp_bg1_patron *pj, const bp_surface *surf, int Y0, int Y1,
                                  int *px0, int *py0, int *P, int *Q) {
    const bp_pat_job *j = &pj->base_job;
    bp_b2_per *pr = j->b2;
    if (!pr || !pr->conv8 || j->bm != BP_BM_NORMAL || surf->premul) return NULL;
    if (pr->ax0 != 0 || pr->ax1 != surf->w || Y0 < pr->ay0 || Y1 > pr->ay1 || Y0 >= Y1) return NULL;
    if (j->clip_mask) {
        const uint8_t *m = j->clip_mask + (size_t)Y0 * (size_t)surf->w;
        const size_t n = (size_t)(Y1 - Y0) * (size_t)surf->w;
        for (size_t i = 0; i < n; i++) {
            if (m[i] != 255) return NULL;
        }
    }
    float ca = j->alpha;
    if (j->clip_mask) ca *= (float)255 * (1.0f / 255.0f);
    for (int y = Y0; y < Y1; y++) {
        const int t = bp_b2_fase_y(pr, y) / BP_B2_TROZO;
        bp_b2_trozo(j, pr, t);
        if (__atomic_load_n(&pr->estado[t], __ATOMIC_ACQUIRE) != 2) return NULL;
        if (!(ca * pr->covmin[t] >= 1.0f - 1e-6f)) return NULL;
    }
    *px0 = pr->px0; *py0 = pr->py0; *P = pr->P; *Q = pr->Q;
    return pr->b8;
}

size_t bp_bg1_patron_bytes(const bp_bg1_patron *pj) {
    size_t n = pj->base_job.pa ? pj->base_job.pa->bytes : 0;
    for (const bp_arena_block *b = pj->arena.head; b; b = b->next) n += b->cap;
    return n;
}

/* Los mismos bytes en otro sitio. */
void bp_bg1_patron_recorte(bp_bg1_patron *pj, const uint8_t *clip_mask) {
    pj->base_job.clip_mask = clip_mask;
}

void bp_bg1_patron_liberar(bp_bg1_patron *pj) {
    if (!pj) return;
    bp_b2_per_liberar(pj->base_job.b2);
    bp_pa_plan_liberar(pj->base_job.pa);
    bp_arena_free(&pj->arena);
    free(pj);
}

#endif /* BP_BG1_PAT_INC */
