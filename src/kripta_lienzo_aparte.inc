/* SPDX-License-Identifier: AGPL-3.0-only */
/* Tramo aparte del lienzo diferido (Kripta Studios, 2026-12-26). Incluido por bp_render.c tras kripta_lienzo_lote.inc.
 *
 * Lo que va dentro de un recorte que no se puede apuntar (con curvas, girado). No escribe fuera de la caja de su
 * trayecto: se pintan antes las filas de esa caja, el contenido sigue por K0 hasta el Q que quita el recorte, y ahí vuelve la
 * lista, que ha estado quieta con todo lo de las demás filas. */

/* ¿Repite path un recorte de fuera que está en vigor y K0 no tiene apuntado? even_odd, como en bp_rs_apuntar. */
static bool bp_ld_omitido(const bp_path *path, const bp_mat *ctm, bool even_odd) {
    for (const bp_ld_recorte *q = bp_ld_aparte_tls ? bp_ld_aparte_tls->aparte.omitido : NULL; q; q = q->fuera) {
        const bool eo = q->even_odd && !bp_rs_misma_regla(&q->ruta, q->ctm);
        if (bp_rs_mismo(&q->ruta, &q->ctm, eo, path, ctm, even_odd)) return true;
        if (eo == even_odd && bp_rs_misma_matriz(&q->ctm, ctm) && bp_rs_mismo_trayecto(&q->ruta, path)) return true;
    }
    return false;
}

/* Aparta el lienzo hasta que se quite el recorte de gs con path, que a continuación hace quien llama, por K0. false si no se puede. */
static bool bp_ld_apartar(bp_bg1_lienzo *ld, bp_gstate *gs, const bp_path *path, int w, int h) {
    const bp_ld_marco *m = bp_ld_marco_tls;
    bp_ld_recorte *f = gs->aplazado, *lote_de = ld->lote_de;
    const bool suyo = bp_ld_lote_suyo(gs);
    if (ld->pagina->con_grande || (suyo && bp_ld_lote_abierto(ld))) return false; /* lo de dentro puede leer otra imagen grande */
    int c[4];
    bp_caja_ruta(path, gs->ctm, w, h, c);
    const bool sobra = !f || (!suyo && bp_ld_caja_en(c, f->entero)); /* los de fuera no cortan nada de lo que se vea */
    if (f) bp_ld_caja_cortar(c, f->vivo);
    if (suyo) ld->lote_de = NULL;
    else bp_ld_cerrar_lote(ld);
    const bool nada = c[0] >= c[2] || c[1] >= c[3];
    if (!bp_bg1_vaciar_filas(ld, nada ? 0 : c[1] - 4, nada ? 0 : c[3] + 4)) {
        if (suyo) ld->lote_de = lote_de;
        return false;
    }
    ld->aparte.marco = m;
    ld->aparte.nivel = *m->tope;
    ld->aparte.omitido = sobra ? f : NULL;
    ld->aparte.fuera = bp_ld_aparte_tls;
    ld->aparte.quieto = bp_ld_quieto_tls;
    bp_ld_aparte_tls = bp_ld_quieto_tls = ld;
    bp_bg1_ld = NULL;
    gs->aplazado = NULL;
    gs->aplazado_suyo = false;
    if (sobra) {
        if (bp_rs_tls) bp_rs_tls->omitidos = f ? f->largo : 0;
        return true;
    }
    /* los de fuera, como bp_ld_hacer_recortes, pero todos en este nivel: los de debajo siguen aplazados. K0 hace la máscara de cada nivel
     * una vez, y la de este sale de ella: aquí es la que guarda el lienzo, hecha solo en las filas de la caja. */
    bp_ld_recorte *v[BP_LD_RECORTES_MAX];
    const int n = f->largo;
    int debajo = 0; /* los de los niveles de debajo */
    for (int i = n - 1; i >= 0; i--, f = f->fuera) {
        v[i] = f;
        if (debajo == 0 && f->nivel < *m->tope) debajo = i + 1;
    }
    if (debajo > 0 && !bp_ld_mano_reservar(ld, v[debajo - 1])) debajo = 0; /* sin memoria: todos aquí */
    bp_puntos_lote *puntos = bp_puntos_tls;
    bp_puntos_tls = NULL;
    const bp_mat ctm = gs->ctm;
    for (int i = 0; i < debajo; i++) {
        gs->ctm = v[i]->ctm;
        bp_rs_apuntar(gs, &v[i]->ruta, v[i]->even_odd, w, h);
    }
    if (debajo > 0) {
        gs->clip_mask = bp_ld_mano_filas(ld, v[debajo - 1], nada || c[1] < 4 ? 0 : c[1] - 4, nada ? 0 : c[3] + 4 < h ? c[3] + 4 : h);
        gs->clip_owned = false; /* es del lienzo, que no la cambia mientras está apartado */
        gs->clip_grupo = NULL;
        bp_ld_caja_k0(v[debajo - 1], w, h, gs->clip_caja);
        gs->clip_caja_de = gs->clip_mask;
    }
    for (int i = debajo; i < n; i++) {
        gs->ctm = v[i]->ctm;
        memcpy(gs->clip_antes, v[i]->antes, sizeof(gs->clip_antes));
        bp_aplicar_recorte(gs, &v[i]->ruta, v[i]->even_odd ? 2 : 1, w, h, ld->num_threads);
        if (v[i]->cerrado) bp_c1_vaciar_ctx(bp_c1_tls);
        else if (v[i]->faltan && bp_c1_tls) bp_c1_faltan(bp_c1_tls->lote, v[i]->faltan, v[i]->falta);
    }
    gs->ctm = ctm;
    bp_puntos_tls = puntos;
    return true;
}
