/* SPDX-License-Identifier: AGPL-3.0-only */
/* El lote de C1 en el lienzo diferido (Kripta Studios, 2026-12-25). bp_render.c lo incluye tras kripta_lienzo_grabar.inc.
 *
 * Con un recorte aplazado y el lote de C1 que K0 tendría abierto (lote_de), un relleno liso que toca el borde del recorte se corta
 * con cobertura de área, y su mezcla depende de los demás rellenos del lote. Se guarda entonces el lote (BP_LD_LOTE): sus recortes,
 * ese relleno y los que vengan hasta que K0 lo cerraría. Los de antes, que no llegan al borde, ya van sueltos en la lista. Mientras
 * está abierto es la última operación de la lista (bp_bg1_hueco no da otra). Si hay que vaciar el lienzo antes de que se cierre,
 * no se pinta: sus rellenos pasan al lote de K0, que se abre al hacer los recortes (bp_ld_hacer_recortes). */

static bool bp_ld_lote_abierto(const bp_bg1_lienzo *ld) { return ld->lote_de && ld->lote == ld->lote_de; }

/* El lote abierto de gs, que se empieza si no lo hay. NULL sin memoria. */
static bp_c1_lote *bp_ld_lote(bp_bg1_lienzo *ld, const bp_gstate *gs) {
    if (bp_ld_lote_abierto(ld)) return ld->it[ld->n - 1].u.lote.lote;
    bp_ld_recorte *r = gs->aplazado, *v[BP_LD_RECORTES_MAX];
    int n = 0;
    for (bp_ld_recorte *q = r; ; q = q->fuera) {
        v[n++] = q;
        if (q == r->base) break;
    }
    ld->rec = r->base->fuera ? bp_ld_usar(r->base->fuera) : NULL;
    ld->visto = r;
    bp_bg1_item *it = bp_bg1_hueco(ld);
    if (!it || !bp_ld_cabe(ld, bp_c1_guardado_bytes(-1, 0, 0) + (size_t)n * bp_c1_guardado_bytes(5, 1, 0))) return NULL;
    bp_c1_lote *l = bp_c1_guardar(ld->surf->w, ld->surf->h, bp_c1_tls->nt);
    if (!l) return NULL;
    (void)bp_c1_mascara_de(l, r->base->antes);
    while (n > 0) {
        bp_ld_recorte *q = v[--n];
        if (bp_c1_meter_recorte(l, &q->ruta, q->ctm, q->even_odd)) continue;
        bp_c1_guardado_liberar(l);
        return NULL;
    }
    it->tipo = BP_LD_LOTE;
    it->u.lote.lote = l;
    memcpy(it->u.lote.caja, r->base->vivo, sizeof(it->u.lote.caja));
    it->x0 = ld->surf->w;
    it->y0 = ld->surf->h;
    it->x1 = it->y1 = 0;
    ld->lote = r;
    ld->n++;
    return l;
}

/* Con toda la fila ya de un color, un relleno que la tapa queda pendiente en el lote de K0, que lo reparte por áreas cuando otro recorte
 * la corta. Pintado antes desde la lista, el reparto sale de otro color: la misma cuenta, con otro redondeo. Por eso los que van
 * sueltos desde el primero de lado a lado se guardan también en sombra, y si el lienzo se vacía con el lote abierto no se pintan:
 * pasan a él. Los recortes de ese lote son todos anteriores (bp_ld_recortar no apunta otro con lote_lleno). */
static void bp_ld_sombra_quitada(bp_bg1_lienzo *ld) {
    ld->sombra_ini = ld->suelta_n = -1;
    if (ld->sombra) bp_c1_guardado_dejar(ld->sombra, 0);
    ld->pagina->copias -= ld->sombra_bytes < ld->pagina->copias ? ld->sombra_bytes : ld->pagina->copias;
    ld->sombra_bytes = 0;
}

/* El relleno de gs, al lote guardado l. */
static bool bp_ld_meter_en(bp_c1_lote *l, const bp_gstate *gs, const bp_path *path, bool even_odd, const bp_rect_batch *rb) {
    bp_c1_vivo_de(l, gs);
    if (path) return bp_c1_meter_ruta(l, path, gs->ctm, even_odd, gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2], gs->fill_alpha, gs->bm);
    float *R = bp_c1_rects_reservar(l, rb->len);
    for (int i = 0; R && i < rb->len; i++) bp_rect_batch_get(rb, i, &R[i * 4], &R[i * 4 + 1], &R[i * 4 + 2], &R[i * 4 + 3]);
    return R && bp_c1_meter_rects(l, rb->len, gs->fill_rgb[0], gs->fill_rgb[1], gs->fill_rgb[2], gs->fill_alpha);
}

/* Un relleno de lote_de de caja c. suelto: irá también a la lista. false sin memoria, y no está. */
static bool bp_ld_a_la_sombra(bp_bg1_lienzo *ld, const bp_gstate *gs, const int c[4], const bp_path *path, bool even_odd,
                              const bp_rect_batch *rb, bool suelto) {
    ld->suelta_sombra = false;
    if (ld->sombra_ini < 0) {
        if (!suelto || !bp_ld_de_lado_a_lado(gs->aplazado, c)) return true;
        ld->sombra_ini = ld->n;
        ld->sombra_faltan = ld->lote_de->faltan;
        ld->sombra_falta = ld->lote_de->falta;
    }
    const size_t bytes = (path ? bp_c1_guardado_bytes(path->pt_len, path->sub_len, 0) : bp_c1_guardado_bytes(0, 0, rb->len)) +
                         (ld->sombra ? 0 : bp_c1_guardado_bytes(-1, 0, 0));
    if (!bp_ld_cabe(ld, bytes)) return false;
    ld->sombra_bytes += bytes;
    if (!ld->sombra) ld->sombra = bp_c1_guardar(ld->surf->w, ld->surf->h, bp_c1_tls->nt);
    if (!ld->sombra) return false;
    (void)bp_c1_mascara_de(ld->sombra, ld->lote_de->base->antes);
    const int antes = bp_c1_guardado_n(ld->sombra);
    if (!bp_ld_meter_en(ld->sombra, gs, path, even_odd, rb)) return false;
    ld->suelta_sombra = suelto && bp_c1_guardado_n(ld->sombra) > antes;
    return true;
}

/* Antes de vaciar ld, sin su lote abierto si lo había (n: las operaciones que tenía con él): quita de la lista lo que está en sombra.
 * false: no lo hay, o K0 no tendría abierto ese lote. El relleno que lo vacía, si no ha entrado en la lista, se queda sin contar ni
 * guardar: lo mete en el lote quien lo pinta. */
static bool bp_ld_sombra_quitar(bp_bg1_lienzo *ld, int n) {
    if (ld->lote_de && ld->suelta_n == n) {
        ld->lote_de->faltan--;
        ld->lote_de->falta -= ld->suelta_falta;
        if (ld->suelta_sombra) bp_c1_guardado_dejar(ld->sombra, bp_c1_guardado_n(ld->sombra) - 1);
    }
    ld->suelta_n = -1;
    const bp_ld_marco *m = bp_ld_marco_tls;
    if (ld->sombra_ini < 0 || !ld->sombra || !ld->lote_de || !m || m->surf != ld->surf || m->depth != ld->prof ||
        m->pila[*m->tope].aplazado != ld->lote_de) return false;
    for (int k = ld->sombra_ini; k < ld->n; k++) {
        const bp_bg1_item *it = &ld->it[k];
        if (it->tipo != BP_LD_RELLENO && it->tipo != BP_LD_PIXEL && (it->tipo != BP_LD_RECTS || it->u.rects.trazo)) return false;
    }
    while (ld->n > ld->sombra_ini) {
        bp_bg1_item *it = &ld->it[--ld->n];
        ld->cubiertas -= it->tipo == BP_LD_RECTS && it->u.rects.cubre;
        bp_bg1_item_liberar(ld, it);
    }
    return true;
}

/* El relleno liso de gs que solo escribe en la caja c: el trayecto path, o los rectángulos rb. entra: K0 lo mete en su lote. true si
 * queda en el lote, o si el recorte lo tapa entero; false si va suelto a la lista (bp_ld_ante) o si se ha vaciado el lienzo. */
static bool bp_ld_al_lote(const bp_gstate *gs, const bp_surface *surf, int depth, const int c[4], const bp_path *path, bool even_odd,
                          const bp_rect_batch *rb, bool entra) {
    bp_bg1_lienzo *ld = gs->aplazado ? bp_bg1_activo(surf, depth) : NULL;
    if (!ld || !ld->lote_de) return false;
    ld->suelta_n = -1;
    int v[4];
    memcpy(v, c, sizeof(v));
    bp_ld_caja_cortar(v, gs->aplazado->vivo);
    const bool tapado = v[0] >= v[2];
    /* al llegar una ruta a una fila, C1 pinta lo que ésta tenga pendiente, aunque el recorte tape la ruta: también cuenta */
    const bool fuera = tapado && (!path || !bp_ld_lote_abierto(ld) || c[3] <= gs->aplazado->vivo[1] || c[1] >= gs->aplazado->vivo[3]);
    if (fuera || (!bp_ld_lote_abierto(ld) && bp_ld_caja_en(c, gs->aplazado->entero))) {
        if (entra) { /* si hay que hacer el recorte, K0 los cuenta (bp_c1_sueltos) */
            if (!bp_ld_a_la_sombra(ld, gs, c, path, even_odd, rb, !fuera)) {
                bp_ld_vaciar_para(ld, gs);
                return false;
            }
            ld->suelta_falta = bp_c1_arena_de(path, path ? 0 : rb->len);
            ld->lote_de->faltan++;
            ld->lote_de->falta += ld->suelta_falta;
            if (!fuera) ld->suelta_n = ld->n;
        }
        return fuera;
    }
    /* las franjas de un lienzo hijo no empiezan en múltiplos de KRIPTA_C1_FILAS de su superficie */
    bool ok = !ld->hijo && ld->lote_de == gs->aplazado &&
              bp_ld_cabe(ld, path ? bp_c1_guardado_bytes(path->pt_len, path->sub_len, 0) : bp_c1_guardado_bytes(0, 0, rb->len));
    bp_c1_lote *l = ok ? bp_ld_lote(ld, gs) : NULL;
    if (l) ok = bp_ld_meter_en(l, gs, path, even_odd, rb);
    if (!l || !ok) {
        bp_ld_vaciar_para(ld, gs);
        return false;
    }
    if (tapado) return true;
    bp_bg1_item *it = &ld->it[ld->n - 1];
    if (v[0] < it->x0) it->x0 = v[0];
    if (v[1] < it->y0) it->y0 = v[1];
    if (v[2] > it->x1) it->x1 = v[2];
    if (v[3] > it->y1) it->y1 = v[3];
    return true;
}

/* Quita de la lista el lote que sigue abierto, si lo hay: no se va a pintar en ella. */
static bp_c1_lote *bp_ld_lote_sacar(bp_bg1_lienzo *ld) {
    if (!bp_ld_lote_abierto(ld)) return NULL;
    ld->lote = NULL;
    return ld->it[--ld->n].u.lote.lote;
}

/* Sus rellenos, al lote que K0 tiene abierto ya con los recortes hechos. */
static void bp_ld_lote_pasar(bp_bg1_lienzo *ld, bp_c1_lote *l) {
    if (!l) return;
    const bp_ld_marco *m = bp_ld_marco_tls;
    bp_c1_guardado_pasar(l, bp_c1_tls ? bp_c1_tls->lote : NULL, m->pila[*m->tope].clip_mask, ld->surf, ld->num_threads);
    bp_c1_guardado_liberar(l);
}

/* Las aristas de los lotes de ld, repartidas: los pequeños, de uno en uno; los grandes, por operaciones. */
enum { BP_LD_LOTE_GRANDE = 64 };
typedef struct bp_ld_lotes_rep {
    bp_bg1_lienzo *ld;
    bp_c1_lote *uno;
    int n, sig;
} bp_ld_lotes_rep;

static void *bp_ld_lotes_tarea(void *arg) {
    bp_ld_lotes_rep *rep = (bp_ld_lotes_rep *)arg;
    for (int i; (i = __atomic_fetch_add(&rep->sig, 1, __ATOMIC_RELAXED)) < rep->n;) {
        if (rep->uno) {
            bp_c1_guardado_aristas(rep->uno, i);
            continue;
        }
        const bp_bg1_item *it = &rep->ld->it[i];
        const int n = it->tipo == BP_LD_LOTE && !it->listo ? bp_c1_guardado_preparar(it->u.lote.lote) : 0;
        for (int k = 0; k < n && n < BP_LD_LOTE_GRANDE; k++) bp_c1_guardado_aristas(it->u.lote.lote, k);
    }
    return NULL;
}

static void bp_ld_lotes_aristas(bp_bg1_lienzo *ld) {
    int lotes = 0;
    for (int k = 0; k < ld->n; k++) {
        lotes += ld->it[k].tipo == BP_LD_LOTE && !ld->it[k].listo;
        if (ld->it[k].tipo == BP_LD_GRUPO) bp_ld_lotes_aristas(ld->it[k].u.grupo.hijo);
    }
    if (lotes == 0) return;
    const int nt = ld->num_threads < 16 ? ld->num_threads : 16;
    bp_ld_lotes_rep rep = {ld, NULL, ld->n, 0};
    if (lotes < 8) (void)bp_ld_lotes_tarea(&rep);
    else bp_v4_lanzar(bp_ld_lotes_tarea, &rep, 0, nt);
    for (int k = 0; k < ld->n; k++) {
        if (ld->it[k].tipo != BP_LD_LOTE || ld->it[k].listo) continue;
        ld->it[k].listo = true;
        rep = (bp_ld_lotes_rep){ld, ld->it[k].u.lote.lote, bp_c1_guardado_preparar(ld->it[k].u.lote.lote), 0};
        if (rep.n >= BP_LD_LOTE_GRANDE) bp_v4_lanzar(bp_ld_lotes_tarea, &rep, 0, nt);
    }
}
