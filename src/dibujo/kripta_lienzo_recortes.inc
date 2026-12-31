/* SPDX-License-Identifier: AGPL-3.0-only */
/* Recortes rectangulares en el lienzo diferido (Kripta Studios, 2026-12-25). Incluido por bp_render.c tras
 * kripta_recortes_lote.inc, con KRIPTA_B1 o KRIPTA_GU1.
 *
 * La máscara de recorte es un byte por píxel de la página: con 4000 px son 12 a 16 MB que hay que escribir por cada W, casi
 * siempre para un rectángulo que no corta nada de lo que se pinta dentro. Con el lienzo pendiente, un recorte con un
 * rectángulo de ejes se apunta (bp_gstate.aplazado) y no hay máscara. De cada uno se saben tres cajas, ya cortadas con las de
 * los recortes de fuera:
 *   - vivo: fuera de ella la máscara de K0 es 0;
 *   - firme: dentro de ella es 255;
 *   - entero: dentro de ella, además, el recorte cubre todo el píxel, y el lote de C1 pinta igual que K0 sin recorte.
 * Lo que cae fuera de vivo no se pinta; lo que cae dentro de firme va a la lista como si no hubiera recorte; lo que toca el borde
 * lleva el recorte, y cada franja hace sus 16 filas de máscara con el mismo barrido de K0 (bp_ld_borde_filas).
 *
 * Los rellenos lisos que siguen a un recorte van en K0 al lote de C1, que los corta con cobertura de área y no con la máscara.
 * lote_de dice si K0 lo tendría abierto: entonces, un relleno que no quede dentro de entero va con el lote (kripta_lienzo_lote.inc).
 *
 * Si el lienzo se vacía, los recortes apuntados se hacen como los habría hecho K0, en su orden y cada uno en su nivel de la
 * pila (bp_ld_hacer_recortes): desde ahí el estado es el de K0. */

/* Recortes seguidos que se apuntan: con más, la máscara. Los mismos que apunta kripta_recorte_suave.inc: desde ahí, bp_rs_ante_junta
 * responde otra cosa. */
#define BP_LD_RECORTES_MAX BP_RS_ENTRADAS

struct bp_ld_recorte {
    struct bp_ld_recorte *fuera; /* el que había al recortar, o NULL */
    struct bp_ld_recorte *base;  /* el primero de los que comparten con él lote de C1, o él mismo */
    struct bp_ld_recorte *otro;  /* lista de los del lienzo, para liberarlos */
    bp_path ruta;
    bp_mat ctm;
    bool even_odd;
    bool con_c1;  /* K0 lo mete en el lote de C1 */
    bool cerrado; /* K0 cerró el lote de C1 después de este recorte y antes del siguiente */
    int faltan;   /* rellenos que K0 metió en ese lote tras este recorte y aquí no están en ninguno, y lo que ocuparían */
    size_t falta;
    bool usado;   /* alguna operación lo lleva: hacen falta sus aristas */
    int nivel;    /* de la pila de estados */
    int largo;    /* cuántos hay hasta el de más fuera */
    int vivo[4], firme[4], entero[4];
    int antes[2]; /* bp_gstate.clip_antes al hacerlo */
    int k0;       /* bp_rast_recorte_caja de su ruta, que no cambia: 0 sin hacer, 1 la caja k0_caja, 2 no la tiene */
    int k0_caja[4];
    bp_ld_borde *borde;
    bp_subpath subs[2];
    bp_pt pts[];  /* los de su ruta, hasta 10 */
};

static bool bp_ld_caja_en(const int c[4], const int en[4]) {
    return c[0] >= en[0] && c[1] >= en[1] && c[2] <= en[2] && c[3] <= en[3];
}

static bool bp_ld_dentro(const bp_ld_recorte *r, const int c[4]) { return c[0] < c[2] && c[1] < c[3] && bp_ld_caja_en(c, r->firme); }

static const bp_ld_recorte *bp_ld_usar(bp_ld_recorte *r) {
    for (bp_ld_recorte *q = r; q && !q->usado; q = q->fuera) q->usado = true;
    return r;
}

static void bp_ld_caja_cortar(int c[4], const int con[4]) {
    for (int i = 0; i < 2; i++) {
        if (c[i] < con[i]) c[i] = con[i];
        if (c[i + 2] > con[i + 2]) c[i + 2] = con[i + 2];
    }
    if (c[0] >= c[2] || c[1] >= c[3]) c[0] = c[1] = c[2] = c[3] = 0;
}

/* ¿Son dos trayectos iguales, punto por punto? Con la regla par-impar no encierran nada (ISO 32000-1, 8.5.3.3.3): lo que cruza uno lo
 * cruza el otro. Muchos escaneos con OCR lo ponen antes del texto que no se ve (re re W* n). */
static bool bp_ld_ruta_doble(const bp_path *path) {
    if (path->sub_len != 2 || path->faltan_cajas || path->por_aplanar || path->resumida || path->pt_len > 10) return false;
    const bp_subpath *s = path->subs;
    const int n = BP_SUB_COUNT(&s[0]);
    return s[0].start == 0 && s[1].start == n && BP_SUB_COUNT(&s[1]) == n && path->pt_len == 2 * n &&
           memcmp(path->pts, path->pts + n, (size_t)n * sizeof(bp_pt)) == 0;
}

/* Las tres cajas del recorte con path, sin contar los de fuera; false si no es un rectángulo de ejes corriente. Una ruta vacía
 * (también la de un rectángulo que el intérprete descarta por caer fuera de la página) lo recorta todo. Los márgenes son para el
 * redondeo de las aristas, que van en float. Con una curva que en la ventana se queda en su cuerda tampoco: en la página no es un
 * rectángulo, y su borde lo hace kripta_recorte_suave.inc. */
static bool bp_ld_recorte_cajas(const bp_path *path, bp_mat m, bool even_odd, int w, int h, struct bp_ld_recorte *r) {
    memset(r->vivo, 0, sizeof(r->vivo));
    memset(r->firme, 0, sizeof(r->firme));
    memset(r->entero, 0, sizeof(r->entero));
    if (path->resumida && path->curva_fuera) return false; /* como bp_rs_de_ejes */
    if (path->sub_len == 0 || (even_odd && bp_ld_ruta_doble(path))) return true;
    if (path->sub_len + path->faltan_cajas != 1 || path->por_aplanar || !((m.b == 0.0 && m.c == 0.0) || (m.a == 0.0 && m.d == 0.0))) return false;
    const bp_pt *p = &path->pts[path->subs[0].start];
    const int n = BP_SUB_COUNT(&path->subs[0]);
    if (path->subs[0].start != 0 || path->pt_len != n || !(n == 4 || (n == 5 && p[4].x == p[0].x && p[4].y == p[0].y))) return false;
    const bool a = p[0].y == p[1].y && p[1].x == p[2].x && p[2].y == p[3].y && p[3].x == p[0].x;
    const bool b = p[0].x == p[1].x && p[1].y == p[2].y && p[2].x == p[3].x && p[3].y == p[0].y;
    if (!a && !b) return false;
    double x0, y0, x1, y1;
    bp_mat_apply(m, p[0].x, p[0].y, &x0, &y0);
    bp_mat_apply(m, p[2].x, p[2].y, &x1, &y1);
    if (x0 > x1) { const double t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { const double t = y0; y0 = y1; y1 = t; }
    if (!(x0 > -1e6 && y0 > -1e6 && x1 < 1e6 && y1 < 1e6 && x1 > x0 && y1 > y0)) return false;
    const double e = 2e-3, W = w, H = h;
    const bool izq = x0 <= 0.0, der = (float)x1 >= (float)w;
    /* filas con las cuatro subfilas (0,125 a 0,875) dentro */
    const int f0 = (int)bp_clampd(ceil(y0 - 0.125 + e), 0.0, H), f1 = (int)bp_clampd(ceil(y1 - 0.875 - e), 0.0, H);
    r->vivo[0] = (int)bp_clampd(floor(x0) - 1.0, 0.0, W);
    r->vivo[1] = (int)bp_clampd(floor(y0) - 1.0, 0.0, H);
    r->vivo[2] = (int)bp_clampd(ceil(x1) + 1.0, 0.0, W);
    r->vivo[3] = (int)bp_clampd(ceil(y1) + 1.0, 0.0, H);
    r->firme[0] = izq ? 0 : (int)bp_clampd(ceil(x0 - 0.5 + e), 0.0, W);
    r->firme[2] = der ? w : (int)bp_clampd(floor(x1 + 0.5 - e), 0.0, W);
    r->entero[0] = izq ? 0 : (int)bp_clampd(floor(x0 + e) + 1.0, 0.0, W);
    r->entero[2] = der ? w : (int)bp_clampd(floor(x1 - e), 0.0, W);
    /* más estrecho que un píxel, el centro puede caer dentro sin que la cobertura llegue a la mitad */
    if (fmin(x1, W) - fmax(x0, 0.0) < 1.0) r->firme[2] = 0;
    r->firme[1] = r->entero[1] = f0;
    r->firme[3] = r->entero[3] = f1;
    bp_ld_caja_cortar(r->vivo, r->vivo);
    bp_ld_caja_cortar(r->firme, r->firme);
    bp_ld_caja_cortar(r->entero, r->entero);
    return true;
}

static bool bp_ld_recorte_caja(bp_ld_recorte *q, int w, int h, int caja[4]) {
    if (!q->k0) q->k0 = bp_rast_recorte_caja(&q->ruta, q->ctm, w, h, q->k0_caja) ? 1 : 2;
    memcpy(caja, q->k0_caja, sizeof(q->k0_caja));
    return q->k0 == 1;
}

/* La caja que tendría en K0 (clip_caja) la máscara de una superficie de w x h con los recortes de r, como en bp_apply_pending_clip:
 * lo que se lee o se cobra según ella tiene que ser lo mismo. */
static void bp_ld_caja_k0(bp_ld_recorte *r, int w, int h, int caja[4]) {
    bp_ld_recorte *v[BP_LD_RECORTES_MAX];
    int n = 0, libres = 0;
    for (; r; r = r->fuera) v[n++] = r;
    for (int i = 0; bp_mascaras_sirven(w, h) && i < BP_MASCARAS_MAX; i++) libres += !bp_mascaras_tls->m[i].tomada;
    caja[0] = caja[1] = 0;
    caja[2] = w;
    caja[3] = h;
    while (n > 0) {
        bp_ld_recorte *q = v[--n];
        int c[4];
        if (!(q->fuera && q->fuera->nivel == q->nivel) && libres > 0 && bp_ld_recorte_caja(q, w, h, c) &&
            (size_t)(c[2] - c[0]) * (size_t)(c[3] - c[1]) <= (size_t)w * (size_t)h / 4u) { /* bp_gstate_clip_para */
            memcpy(caja, c, sizeof(c));
            libres--;
        }
        if (!q->con_c1) bp_rast_clip_queda(&q->ruta, q->ctm, q->even_odd, w, h, caja); /* el lote de C1 no se la dice */
    }
}

/* Vacía el lienzo ld; gs, que puede ser una copia del estado actual, queda con la máscara de este. */
static void bp_ld_vaciar_para(bp_bg1_lienzo *ld, const bp_gstate *gs) {
    bp_bg1_vaciar(ld, false);
    if (!gs->aplazado) return;
    const bp_gstate *s = &bp_ld_marco_tls->pila[*bp_ld_marco_tls->tope];
    bp_gstate *g = (bp_gstate *)gs; /* de quien llama: no está en la pila, y los que lo están ya no tienen nada aplazado */
    g->aplazado = NULL;
    g->aplazado_suyo = false;
    g->clip_mask = s->clip_mask;
    g->clip_owned = false;
    g->clip_grupo = NULL;
    memcpy(g->clip_caja, s->clip_caja, sizeof(g->clip_caja));
    g->clip_caja_de = s->clip_caja_de;
}

/* ¿Puede llevar una imagen grande este formulario o mosaico? Según sus recursos (sin recursos propios usa los de fuera: sí) y, por las que
 * van en línea, lo que ocupa. */
static bool bp_ld_puede_llevar_imagen(bp_doc *doc, bp_arena *arena, const bp_val *o) {
    const bp_val *res = bp_dict_get_resolved(doc, arena, o->u.stream.dict, "Resources");
    return !res || res->type != BP_VAL_DICT || bp_dict_get(res, "XObject") || bp_dict_get(res, "Pattern") || o->u.stream.data_len > 65536u;
}

/* Se va a dibujar el formulario o mosaico o: si en la lista hay una imagen grande (bp_ld_cabe_grande) y él, o la máscara suave de gs, puede
 * leer otra, se vacía antes, que la suelta. */
static void bp_ld_soltar_grande(bp_doc *doc, bp_arena *arena, const bp_val *o, const bp_gstate *gs, const bp_surface *surf, int depth) {
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    if (ld && ld->pagina->con_grande && (gs->smask_dict || bp_ld_puede_llevar_imagen(doc, arena, o))) bp_ld_vaciar_para(ld, gs);
}

/* Lo que sigue no puede ir a la lista con un recorte aplazado. */
static void bp_ld_sin_aplazar(const bp_gstate *gs, const bp_surface *surf, int depth) {
    bp_bg1_lienzo *ld = gs->aplazado ? bp_bg1_activo(surf, depth) : NULL;
    if (ld) bp_ld_vaciar_para(ld, gs);
}


static inline bool bp_ld_de_lado_a_lado(const bp_ld_recorte *r, const int c[4]) { return c[0] <= r->entero[0] && c[2] >= r->entero[2]; }

/* Antes de guardar algo que solo escribe en la caja c con el estado gs. true: el recorte lo tapa entero. Si no se puede guardar
 * con el recorte, vacía el lienzo. */
static bool bp_ld_ante(const bp_gstate *gs, const bp_surface *surf, int depth, const int c[4], int que) {
    bp_ld_recorte *r = gs->aplazado;
    bp_bg1_lienzo *ld = r ? bp_bg1_activo(surf, depth) : NULL;
    if (!ld) return false;
    ld->rec = NULL;
    ld->visto = r;
    int v[4];
    memcpy(v, c, sizeof(v));
    bp_ld_caja_cortar(v, r->vivo);
    if (v[0] >= v[2]) return true;
    if (que == BP_LD_LISO && ld->lote_de) {
        /* una fila tapada de lado a lado es de un color para C1: lo que recorte después en ese lote lo reparte */
        if (bp_ld_de_lado_a_lado(r, c)) ld->lote_lleno = true;
        return false;
    }
    if (bp_ld_caja_en(c, r->firme)) return false;
    ld->rec = bp_ld_usar(r);
    return false;
}

static bool bp_ld_al_lote(const bp_gstate *gs, const bp_surface *surf, int depth, const int c[4], const bp_path *path, bool even_odd,
                          const struct bp_rect_batch *rb, bool entra);

/* gs iba a pintar un relleno que no se ve en surf y en la superficie entera sí: su lote lo cuenta como allí (bp_c1_faltan). */
static void bp_relleno_sin_ver(const bp_gstate *gs, const bp_surface *surf, int depth, const bp_path *path, int cajas) {
    if ((gs->fill_cs == BP_CS_PATTERN && gs->fill_pat_name[0]) || gs->smask_dict || gs->fill_alpha <= 1e-7f) return;
    bp_rs_ante_liso(gs);
    bp_bg1_lienzo *ld = gs->aplazado ? bp_bg1_activo(surf, depth) : NULL;
    if (ld && ld->lote_de) { /* como el que tapa el recorte (bp_ld_al_lote) */
        ld->lote_de->faltan++;
        ld->lote_de->falta += bp_c1_arena_de(path, cajas);
    }
    if (!gs->aplazado) bp_c1_faltan(bp_c1_lote_de(gs), 1, bp_c1_arena_de(path, cajas));
}

/* ¿Está abierto el lote de C1 de gs, donde el recorte corta por áreas? */
static bool bp_relleno_en_lote(const bp_gstate *gs, const bp_surface *surf, int depth) {
    if (!gs->aplazado) return bp_c1_tls && bp_c1_abierto(bp_c1_tls->lote, NULL, gs->clip_mask);
    const bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    return ld && ld->lote_de;
}

/* Lo mismo que bp_relleno_sin_ver, de un polígono con esa caja, en píxeles. Los menudos no van al lote. */
static void bp_poli_sin_ver(const bp_gstate *gs, const bp_surface *surf, int depth, double x0, double y0, double x1, double y1) {
    const double c[4] = {x0, y0, x1, y1};
    const bool menudo = x1 - x0 <= 1.2 && y1 - y0 <= 1.2;
    if (!menudo && bp_c1_fuera(bp_c1_entera, c)) bp_relleno_sin_ver(gs, surf, depth, NULL, 1);
}

/* bp_paint_fill con un recorte aplazado. */
static bool bp_ld_ante_relleno(const bp_gstate *gs, const bp_path *path, bool even_odd, const bp_surface *surf, int depth) {
    if ((gs->fill_cs == BP_CS_PATTERN && gs->fill_pat_name[0]) || gs->smask_dict) {
        bp_ld_sin_aplazar(gs, surf, depth);
        return false;
    }
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    int c[4];
    const bool en_lote = ld && ld->lote_de && gs->fill_alpha > 1e-7f;
    const int va = en_lote ? bp_c1_admite(path, gs->ctm, surf->w, surf->h, bp_c1_entera, bp_c1_tls->nt) : 0;
    if (va < 0) {
        bp_ld_cerrar_lote(ld); /* K0 lo pinta con la máscara, y cierra el lote aunque el recorte lo tape */
    }
    bp_caja_ruta(path, gs->ctm, surf->w, surf->h, c);
    return bp_ld_al_lote(gs, surf, depth, c, path, even_odd, NULL, va > 0) || bp_ld_ante(gs, surf, depth, c, BP_LD_LISO);
}

/* K0 cerraría aquí el lote de C1. */
static void bp_ld_cerrar_lote(bp_bg1_lienzo *ld) {
    if (ld->lote_de) ld->lote_de->cerrado = true;
    ld->lote_de = NULL;
    ld->sombra_ini = -1;
}

/* Antes del operador op: ¿cerraría K0 el lote de C1? (bp_c1_antes_op) */
static inline void bp_ld_lote_antes_op(bp_bg1_lienzo *ld, uint32_t op, const bp_gstate *gs, int stag_n, const double *stag_x,
                                       const double *stag_y, int pt_len, int rb_len, int pending_clip) {
    if (!ld->lote_de) return;
    ld->suelta_n = -1;
    if (op == BP_OP1('Q') ? !gs->aplazado_suyo
                          : bp_c1_op_diferible(op, gs, stag_n, stag_x, stag_y, pt_len, rb_len, pending_clip)) return;
    bp_ld_cerrar_lote(ld);
}

/* ¿Es de este nivel el recorte sobre el que K0 tendría abierto el lote de C1? El siguiente se corta con él por áreas. */
static inline bool bp_ld_lote_suyo(const bp_gstate *gs) {
    const bp_bg1_lienzo *ld = BP_BG1_LD;
    return gs->aplazado && gs->aplazado_suyo && ld && ld->lote_de == gs->aplazado;
}

/* El tramo aparte (kripta_lienzo_aparte.inc): el último lienzo que espera, o NULL. */
static _Thread_local bp_bg1_lienzo *bp_ld_aparte_tls;
static bool bp_ld_apartar(bp_bg1_lienzo *ld, bp_gstate *gs, const bp_path *path, int w, int h);

/* ¿Hay un lienzo apartado por este contenido, y ya se ha quitado su recorte? fin: se acaba el contenido, que los quita todos. */
static inline bool bp_ld_toca_volver(const bp_ld_marco *m, bool fin) {
    const bp_bg1_lienzo *a = bp_ld_aparte_tls;
    return a && a->aparte.marco == m && (fin || *m->tope < a->aparte.nivel);
}

/* Sigue la lista apartada. Lo que K0 tuviera a medias ya está pintado. */
static void bp_ld_volver(void) {
    bp_bg1_lienzo *ld = bp_ld_aparte_tls;
    bp_ld_aparte_tls = ld->aparte.fuera;
    bp_ld_quieto_tls = ld->aparte.quieto;
    if (bp_rs_tls) bp_rs_tls->omitidos = 0;
    ld->corta = true;
    ld->rec = ld->visto = NULL;
    bp_bg1_ld = ld;
}

/* Recorte de gs con path. true si queda apuntado; si no puede ser y el lienzo está pendiente, antes lo aparta o lo vacía. oculta:
 * dentro de una capa que no se ve. */
static bool bp_ld_recortar(bp_gstate *gs, const bp_path *path, bool even_odd, int w, int h, bool oculta) {
    bp_bg1_lienzo *ld = BP_BG1_LD;
    const bp_ld_marco *m = bp_ld_marco_tls;
    if (!ld || !m || !ld->pendiente || ld->prof != m->depth || ld->surf != m->surf || w != m->surf->w || h != m->surf->h) return false;
    if (!oculta && gs == &m->pila[*m->tope] && !gs->clip_mask) /* uno que ya está (bp_rs_repite) */
        for (const bp_ld_recorte *q = gs->aplazado; q; q = q->fuera) if (bp_rs_mismo(&q->ruta, &q->ctm, q->even_odd, path, &gs->ctm, even_odd)) return true;
    bp_ld_recorte r;
    memset(&r, 0, sizeof(r));
    const bool puede = !oculta && gs == &m->pila[*m->tope] && !gs->clip_mask && *m->tope + 1 < BP_MAX_GSTATE &&
                       !a70_tls && (m->surf->muestras <= 1.0f || ld->textura) && !bp_oc_activo(ld->doc) &&
                       (!gs->aplazado || gs->aplazado->largo < BP_LD_RECORTES_MAX);
    const bool vale = puede && bp_ld_recorte_cajas(path, gs->ctm, even_odd, w, h, &r);
    bp_ld_recorte *f = gs->aplazado;
    bool cabe = vale;
    /* En el mismo lote C1 corta por áreas, no con la máscara: es lo mismo solo si los bordes no comparten píxeles. */
    if (cabe && bp_ld_lote_suyo(gs))
        cabe = !ld->lote_lleno && ld->lote != f && (bp_ld_caja_en(r.vivo, f->entero) || bp_ld_caja_en(f->vivo, r.entero));
    const int puntos = path->sub_len > 0 ? path->pt_len : 0;
    bp_ld_recorte *n = cabe && bp_ld_cabe(ld, sizeof(*n) + 10u * sizeof(bp_pt))
                           ? (bp_ld_recorte *)malloc(sizeof(*n) + (size_t)puntos * sizeof(bp_pt)) : NULL;
    ld->suelta_n = -1;
    if (!n) {
        if (!bp_ld_lote_suyo(gs)) ld->sombra_ini = -1; /* K0 cierra su lote antes de recortar: nada queda pendiente en él */
        /* con algo en sombra, a K0 hay que pasarle el lote: no vale dejar la lista quieta */
        if (!puede || ld->textura || ld->sombra_ini >= 0 || !bp_ld_apartar(ld, gs, path, w, h)) bp_bg1_vaciar(ld, false);
        return false;
    }
    if (f) {
        bp_ld_caja_cortar(r.vivo, f->vivo);
        bp_ld_caja_cortar(r.firme, f->firme);
        bp_ld_caja_cortar(r.entero, f->entero);
    }
    *n = r;
    n->ruta = *path;
    n->ruta.curvas = NULL;
    n->ruta.resumidas = NULL; /* es un rectángulo o no hay nada: no hacen falta */
    n->ruta.resumidas_vista = NULL;
    n->ruta.resumidas_len = n->ruta.resumidas_cap = 0;
    n->ruta.sin_ver = NULL; /* es un rectángulo o no hay nada: no hacen falta */
    n->ruta.sin_ver_len = n->ruta.sin_ver_cap = 0;
    n->ruta.pts = n->pts;
    n->ruta.subs = n->subs;
    n->ruta.pt_len = n->ruta.pt_cap = puntos;
    n->ruta.sub_cap = 2;
    n->ruta.pts_mmap_bytes = 0;
    if (path->sub_len > 0) {
        memcpy(n->pts, path->pts, (size_t)path->pt_len * sizeof(bp_pt));
        memcpy(n->subs, path->subs, (size_t)path->sub_len * sizeof(bp_subpath));
    }
    n->ctm = gs->ctm;
    n->even_odd = even_odd;
    n->nivel = *m->tope;
    memcpy(n->antes, gs->clip_antes, sizeof(n->antes));
    n->largo = f ? f->largo + 1 : 1;
    n->fuera = f;
    n->base = bp_ld_lote_suyo(gs) ? f->base : n;
    n->otro = ld->recortes;
    ld->recortes = n;
    ld->recortados++;
    if (ld->lote_de && !bp_ld_lote_suyo(gs)) ld->lote_de->cerrado = true;
    ld->lote_lleno = false;
    n->con_c1 = bp_c1_tls && bp_c1_es_de(bp_c1_tls, gs) && bp_c1_tls->surf->w == w && bp_c1_tls->surf->h == h;
    n->cerrado = !n->con_c1;
    ld->lote_de = n->cerrado ? NULL : n;
    bp_ld_sombra_quitada(ld);
    gs->aplazado = n;
    gs->aplazado_suyo = true;
    return true;
}

/* La máscara de de en las filas [f0, f1), y 0 en las demás. */
typedef struct bp_ld_mano_piso {
    uint8_t *px;
    const bp_ld_recorte *de;
    int f0, f1;
} bp_ld_mano_piso;

static void bp_ld_recortes_liberar(bp_bg1_lienzo *ld) {
    for (int i = 0; ld->mano && i < BP_LD_RECORTES_MAX; i++) free(ld->mano[i].px);
    free(ld->mano);
    ld->mano = NULL;
    bp_ld_sombra_quitada(ld);
    bp_c1_guardado_liberar(ld->sombra);
    ld->sombra = NULL;
    while (ld->recortes) {
        bp_ld_recorte *r = ld->recortes;
        ld->recortes = r->otro;
        bp_ld_borde_liberar(r->borde);
        free(r);
    }
    ld->lote_de = NULL;
    ld->lote = NULL;
    ld->rec = ld->visto = NULL;
    ld->lote_lleno = false;
}

/* Lo que no se puede guardar, pero solo escribe en la caja c, se pinta en la superficie en cuanto llega: antes, lo guardado en sus
 * filas (bp_bg1_vaciar_filas). El lienzo sigue pendiente. Entre empezar y acabar gs es el estado de K0: si tiene recortes
 * aplazados, con su máscara, hecha solo en esas filas; fuera de ellas es 0. Son las de c en la caja que daría K0 a la máscara, que
 * puede ser mayor que lo vivo: lo que quien pinta lea o cobre es lo mismo. */
typedef struct bp_ld_mano {
    bp_bg1_lienzo *ld;
    bp_ld_recorte *aplazado;
    bool suyo;
    uint8_t *mascara;
    int caja[4]; /* las de gs */
    const uint8_t *caja_de;
    int apuntados, roto; /* los de bp_rs_tls */
    bp_bg1_lienzo *quieto; /* el bp_ld_quieto_tls de antes */
} bp_ld_mano;

/* Los recortes aplazados hasta r, apuntados como los habría apuntado K0 (kripta_recorte_suave.inc): la imagen girada y el formulario
 * que comparten un lado con ellos lo miran. Son rectángulos de ejes: van con la máscara y no hay nada que activar. */
static void bp_ld_mano_apuntar(const bp_ld_marco *m, bp_ld_recorte *r) {
    bp_ld_recorte *v[BP_LD_RECORTES_MAX];
    int n = 0;
    for (; r; r = r->fuera) v[n++] = r;
    while (n > 0) {
        bp_ld_recorte *q = v[--n];
        bp_gstate *g = &m->pila[q->nivel];
        const bp_mat ctm = g->ctm;
        g->ctm = q->ctm;
        bp_rs_apuntar(g, &q->ruta, q->even_odd, m->surf->w, m->surf->h);
        g->ctm = ctm;
    }
}

/* El primero, desde r hacia fuera, de un nivel anterior de la pila de estados, o NULL. */
static const bp_ld_recorte *bp_ld_nivel_fuera(const bp_ld_recorte *r) {
    const int nivel = r->nivel;
    while (r && r->nivel == nivel) r = r->fuera;
    return r;
}

/* El piso de la máscara de r: el número de niveles con recortes por fuera del suyo. */
static bp_ld_mano_piso *bp_ld_mano_piso_de(const bp_bg1_lienzo *ld, const bp_ld_recorte *r) {
    int n = 0;
    while ((r = bp_ld_nivel_fuera(r)) != NULL) n++;
    return &ld->mano[n];
}

/* Las máscaras y los bordes de r y de los de fuera. false: sin memoria. */
static bool bp_ld_mano_reservar(bp_bg1_lienzo *ld, bp_ld_recorte *r) {
    const int w = ld->surf->w, h = ld->surf->h;
    for (bp_ld_recorte *q = r; q; q = q->fuera) {
        if (!q->borde) q->borde = bp_ld_borde_crear(&q->ruta, q->ctm, q->even_odd, w, h);
        if (!q->borde) return false;
    }
    if (!ld->mano) ld->mano = (bp_ld_mano_piso *)calloc(BP_LD_RECORTES_MAX, sizeof(*ld->mano));
    if (!ld->mano) return false;
    for (const bp_ld_recorte *q = r; q; q = bp_ld_nivel_fuera(q)) {
        bp_ld_mano_piso *p = bp_ld_mano_piso_de(ld, q);
        if (!p->px) p->px = (uint8_t *)calloc((size_t)w * (size_t)h, 1);
        if (!p->px) return false;
    }
    return true;
}

/* La máscara de r en las filas [f0, f1), sin repetir las que ya tenga. Sale de la del nivel de fuera, que sigue hecha: como en K0, los
 * recortes de cada nivel se hacen una vez aunque se alternen con los de dentro. */
static uint8_t *bp_ld_mano_filas(bp_bg1_lienzo *ld, const bp_ld_recorte *r, int f0, int f1) {
    const size_t w = (size_t)ld->surf->w;
    bp_ld_mano_piso *p = bp_ld_mano_piso_de(ld, r);
    if (p->de != r && p->de && p->de == r->fuera) { /* otro del mismo nivel: encima */
        bp_ld_borde_filas(r->borde, p->px, p->f0, p->f1);
    } else if (p->de != r) {
        if (p->f0 < p->f1) memset(p->px + (size_t)p->f0 * w, 0, (size_t)(p->f1 - p->f0) * w);
        p->f0 = p->f1 = 0;
    }
    p->de = r;
    if (f0 >= f1) return p->px;
    if (p->f0 >= p->f1) p->f0 = p->f1 = f0;
    const int t[2][2] = {{f0, p->f0}, {p->f1, f1}}; /* las de encima y las de debajo, seguidas a las que hay */
    const bp_ld_recorte *fuera = bp_ld_nivel_fuera(r);
    for (int i = 0; i < 2; i++) {
        if (t[i][0] >= t[i][1]) continue;
        const size_t k = (size_t)t[i][0] * w, n = (size_t)(t[i][1] - t[i][0]) * w;
        if (fuera) memcpy(p->px + k, bp_ld_mano_filas(ld, fuera, t[i][0], t[i][1]) + k, n);
        else memset(p->px + k, 255, n);
        for (const bp_ld_recorte *q = r; q != fuera; q = q->fuera) bp_ld_borde_filas(q->borde, p->px, t[i][0], t[i][1]);
    }
    if (f0 < p->f0) p->f0 = f0;
    if (f1 > p->f1) p->f1 = f1;
    return p->px;
}

/* Con gs, ¿se leería otra imagen con una grande en la lista? Un mosaico o una máscara suave pueden llevarla. */
static inline bool bp_ld_estorba_grande(const bp_bg1_lienzo *ld, const bp_gstate *gs) {
    return ld->pagina->con_grande && (gs->smask_dict || gs->fill_cs == BP_CS_PATTERN || gs->stroke_cs == BP_CS_PATTERN);
}

static bool bp_ld_mano_empezar(bp_ld_mano *a, const bp_gstate *actual, const bp_surface *surf, int depth, const int c[4]) {
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    const bp_ld_marco *m = bp_ld_marco_tls;
    if (!ld || a70_tls || !m || m->surf != surf || m->depth != depth || actual != &m->pila[*m->tope]) return false;
    if (bp_ld_estorba_grande(ld, actual)) return false; /* quien llama la vacía entera */
    bp_gstate *gs = &m->pila[*m->tope];
    bp_ld_recorte *r = gs->aplazado;
    const int w = surf->w, h = surf->h;
    int v[4] = {c[0], c[1] - 4, c[2], c[3] + 4}; /* con lo que redondee quien pinta */
    int k0[4];
    bp_ld_caja_k0(r, w, h, k0);
    bp_ld_caja_cortar(v, k0);
    if (!ld->fondo && !ld->hijo && ld->n == 0) return false; /* vuelto a abrir y sin nada: cerrarlo cuesta menos que pintar aparte */
    if (r && !bp_ld_mano_reservar(ld, r)) return false;
    (void)bp_ld_usar(r);
    if (ld->llena && !r && !ld->lote_de) {
        /* Nada más cabe: vaciarla por filas repasaría, con cada formulario que venga, todo lo que hay en ella y en sus hijos. Se vacía entera
         * y lo que sigue va otra vez a la lista. */
        bp_bg1_vaciar(ld, false);
        ld->pendiente = ld->corta = true;
    }
    if (!bp_bg1_vaciar_filas(ld, v[1], v[3])) return false; /* también vacía: quien pinte puede mirar otras filas (bp_ld_leer_filas) */
    uint8_t *mascara = r ? bp_ld_mano_filas(ld, r, v[1], v[3]) : NULL;
    *a = (bp_ld_mano){ld, r, gs->aplazado_suyo, mascara, {0}, gs->clip_caja_de, bp_rs_tls ? bp_rs_tls->n : 0,
                      bp_rs_tls ? bp_rs_tls->roto : 0, bp_ld_quieto_tls};
    memcpy(a->caja, gs->clip_caja, sizeof(a->caja));
    if (r) {
        bp_ld_mano_apuntar(m, r);
        gs->aplazado = NULL;
        gs->aplazado_suyo = false;
        gs->clip_mask = mascara; /* prestada: es del lienzo */
        gs->clip_owned = false;
        gs->clip_grupo = NULL;
        memcpy(gs->clip_caja, k0, sizeof(k0));
        gs->clip_caja_de = mascara;
    }
    bp_ld_quieto_tls = ld;
    bp_bg1_ld = NULL;
    return true;
}

static void bp_ld_mano_acabar(const bp_ld_mano *a) {
    if (a->aplazado && bp_rs_tls) bp_rs_quitar(bp_rs_tls, a->apuntados);
    bp_bg1_ld = a->ld;
    bp_ld_quieto_tls = a->quieto;
    if (!a->aplazado) return;
    bp_gstate *gs = &bp_ld_marco_tls->pila[*bp_ld_marco_tls->tope];
    if (bp_rs_tls) bp_rs_tls->roto = a->roto;
    gs->aplazado = a->aplazado;
    gs->aplazado_suyo = a->suyo;
    /* Los niveles con algún recorte aplazado no tienen máscara: si quien pinta le ha hecho una propia a alguno, se suelta. */
    int k = *bp_ld_marco_tls->tope;
    for (const bp_ld_recorte *q = a->aplazado; q; q = q->fuera) {
        for (; k >= q->nivel; k--) {
            bp_gstate *g = &bp_ld_marco_tls->pila[k];
            bp_gstate_clip_soltar(g);
            g->clip_mask = NULL;
            g->clip_owned = false;
            g->clip_grupo = NULL;
        }
    }
    memcpy(gs->clip_caja, a->caja, sizeof(a->caja));
    gs->clip_caja_de = a->caja_de;
}

/* Vuelve a abrir el lienzo de la página, sobre lo ya pintado, si el estado gs no recorta y C1 no tiene nada sin pintar. */
static void bp_ld_reabrir(const bp_gstate *gs, const bp_surface *surf, int depth) {
    bp_bg1_lienzo *ld = BP_BG1_LD;
    if (!ld || ld->pendiente || ld->hijo || depth != ld->prof || surf != ld->surf || gs->clip_mask || a70_tls || bp_kf_rec_tls.activo ||
        (bp_c1_tls && bp_c1_abierto(bp_c1_tls->lote, NULL, NULL))) return;
    (void)bp_ld_reabre(ld);
}

static inline bool bp_ld_pendiente(void) { return BP_BG1_LD && bp_bg1_ld->pendiente; }

/* Si el lienzo de surf está pendiente, cierra su lote de C1. */
static inline void bp_ld_sin_lote(const bp_surface *surf, int depth) {
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    if (ld) bp_ld_cerrar_lote(ld);
}

/* Un relleno de ejes dentro de la parte firme puede seguir en la lista con su patrón.
 * La máscara del relleno ya es cero fuera de la caja y el recorte no le quitaría nada. */
static bool bp_ld_ante_patron(const bp_surface *surf, int depth, const bp_gstate *gs, const bp_path *p, const int c[4]) {
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    const bp_ld_marco *m = bp_ld_marco_tls;
    if (!ld || gs->smask_dict || gs->clip_mask || !gs->aplazado || a70_tls || !m || m->surf != surf || m->depth != depth ||
        gs != &m->pila[*m->tope] || !bp_ld_dentro(gs->aplazado, c) || !bp_rs_de_ejes(p, gs->ctm)) return false;
    ld->visto = gs->aplazado;
    ld->rec = NULL;
    return true;
}
