/* SPDX-License-Identifier: AGPL-3.0-only */
/* Máscaras suaves que llevan dentro grupos u otras máscaras y salen otra vez en la página, desde otro diccionario u otro contenido
 * (Kripta Studios, 2026-12-28). Cada intérprete guarda las suyas (bp_mascara_vista), y la de un formulario que se pinta dos veces se
 * calculaba entera cada vez. Aquí quedan las últimas, con lo que ha costado calcularlas. Una sirve si coincide todo lo que decide sus
 * valores (/G, tipo, fondo, matriz, superficie, caja y dónde está) y si, al calcularla ahora, pasaría lo mismo: nada de lo de dentro
 * dependía de lo que ya hubiera salido en la página (bp_mg_apuntado.mal), y cabe en los presupuestos. Entonces la página queda como si
 * se hubiera calculado, así que da igual que esté o no. Solo dentro de una página y en su hilo. */

#define BP_MG_COPIAS 2
#define BP_MG_MEMORIA ((size_t)512u << 20) /* con menos no se guardan */
#define BP_MG_BYTES (16u << 20) /* de cada una */

/* Lo que decide sus valores. Se compara byte a byte: se pone a cero antes de rellenarla. */
typedef struct {
    bp_mat ctm;
    double pagina[4], entera[4]; /* bp_c1_pagina y bp_c1_entera */
    int obj, w, h, caja[4], depth;
    int n_fondo; /* los números de /BC */
    float fondo[4];
    int contexto, n_pila, pila[BP_SMASK_NIVELES]; /* bp_form_contexto, y las que se están calculando, con ella */
    int alfa, en_pagina, en_pasada;
} bp_mg_clave;

typedef struct {
    float *lum; /* las filas de su caja, seguidas; NULL: libre */
    bp_mg_clave clave;
    bp_mg_apuntado hecho;
    bp_form_gasto gasto;
    int64_t trabajo, bytes; /* bytes: los descodificados */
    int64_t her, her_px;    /* lo de los formularios que heredan sin pasar por una textura (bp_her_cobrar) */
    unsigned usos, usos_smask, usos_her, uso;
    int alto;
} bp_mg_copia;

static _Thread_local struct {
    bool abierto;
    unsigned hora;
    bp_mg_copia c[BP_MG_COPIAS];
} bp_mg;

unsigned bp_mg_usadas; /* cuántas han salido de una guardada, para la prueba mascara_guardada */

static void bp_mg_soltar(void) {
    for (int i = 0; i < BP_MG_COPIAS; i++) free(bp_mg.c[i].lum);
    memset(&bp_mg, 0, sizeof(bp_mg));
}

/* Empieza una página, que acaba con bp_mg_soltar. */
static void bp_mg_pagina(void) {
    bp_mg_soltar();
    bp_mg_libro = (bp_mg_apuntado){0};
    bp_mg.abierto = true;
}

static size_t bp_mg_ancho(const bp_mg_clave *k) { return (size_t)(k->caja[2] - k->caja[0]) * sizeof(float); }

/* La clave de una máscara, o false si no se guarda: en una ventana, en una textura, dentro de un mosaico, una letra Type 3 o un knockout, con
 * poca memoria, con función de transferencia, o si hereda los recursos. Así ninguna queda dentro de algo que se guarde para otro nivel, y no
 * hay que apuntar lo honda que es: la clave lleva depth. */
static bool bp_mg_clave_de(bp_doc *doc, bp_arena *arena, const bp_val *dic, const bp_val *g, bp_mat ctm, const uint8_t *clip,
                           const bp_surface *surf, const int caja[4], int depth, bp_mg_clave *k) {
    if (!bp_mg.abierto || !g || g->u.stream.obj_num <= 0 || clip || surf->muestras > 0.0f || caja[0] >= caja[2] || caja[1] >= caja[3] ||
        (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes < BP_MG_MEMORIA) || bp_vt_hay() || bp_vt_movida || bp_vt_en_tramo ||
        bp_fb_dentro() || bp_cupo.midiendo || bp_her_do || bp_her_semilla || bp_t3_semilla || bp_sitio_semilla || bp_rs_prestada ||
        BP_FJ_GRABA(depth)) return false;
    const bp_val *res = bp_dict_get_resolved(doc, arena, g->u.stream.dict, "Resources"), *tr = bp_dict_get_resolved(doc, arena, dic, "TR");
    if (!res || res->type != BP_VAL_DICT || (tr && !bp_val_is_name(tr, "Identity"))) return false;
    memset(k, 0, sizeof(*k));
    k->alfa = bp_val_is_name(bp_dict_get_resolved(doc, arena, dic, "S"), "Alpha");
    const bp_val *bc = k->alfa ? NULL : bp_dict_get_resolved(doc, arena, dic, "BC");
    if (bc && bc->type == BP_VAL_ARRAY) {
        k->n_fondo = bc->u.arr.len;
        if (k->n_fondo > 4) return false;
        for (int i = 0; i < k->n_fondo; i++) k->fondo[i] = (float)bp_val_num(bp_resolve(doc, arena, bc->u.arr.items[i]), 0.0);
    }
    k->ctm = ctm;
    k->obj = g->u.stream.obj_num;
    k->w = surf->w;
    k->h = surf->h;
    memcpy(k->caja, caja, sizeof(k->caja));
    if (bp_mg_ancho(k) * (size_t)(caja[3] - caja[1]) > BP_MG_BYTES) return false;
    k->depth = depth;
    k->contexto = bp_form_contexto();
    k->n_pila = bp_smask_n;
    memcpy(k->pila, bp_smask_pila, (size_t)bp_smask_n * sizeof(int));
    k->en_pagina = bp_en_pagina;
    k->en_pasada = bp_grupo_en_pasada;
    memcpy(k->pagina, bp_c1_pagina, sizeof(k->pagina));
    memcpy(k->entera, bp_c1_entera, sizeof(k->entera));
    return true;
}

/* ¿Está la página entera y con sitio para gastar dos veces eso? Así nada de lo que se decide por lo que queda cambia al calcularla. */
static bool bp_mg_cabe(bp_doc *doc, const bp_form_gasto *g, int64_t her, int64_t her_px) {
    return bp_hc.abiertos == 0 && !bp_hc_pasado(bp_hc.gastado + 2 * her, bp_hc.px + 2 * her_px, bp_hc.rehacer, bp_hc.n, bp_hc.suma) &&
           !__atomic_load_n(&doc->cortado, __ATOMIC_RELAXED) && !bp_dec_a_medias(doc) && !bp_pagina_a_medias() &&
           bp_cupo.grupos + 2 * g->grupos <= bp_cupo.tope && bp_cupo.heredados + 2 * g->heredados <= bp_cupo.tope &&
           bp_cupo.smask + 2 * g->smask <= bp_cupo.smask_tope;
}

/* La guardada con esa clave, en una superficie nueva, y la página como si se hubiera calculado; NULL si no la hay o ahora podría salir otra. */
static float *bp_mg_buscar(bp_doc *doc, const bp_mg_clave *k) {
    for (int i = 0; i < BP_MG_COPIAS; i++) {
        bp_mg_copia *const c = &bp_mg.c[i];
        if (!c->lum || memcmp(&c->clave, k, sizeof(*k)) != 0) continue;
        bool vale = bp_mg_cabe(doc, &c->gasto, c->her, c->her_px) && bp_form_n_repetidos + c->hecho.marcas < BP_FORM_REPETICIONES;
        for (int j = 0; j < c->hecho.n; j++) vale = vale && bp_form_ya_directo(c->hecho.obj[j]); /* contarán como repetidos */
        float *lum = vale ? (float *)malloc((size_t)k->w * (size_t)k->h * sizeof(float)) : NULL;
        if (!lum) return NULL;
        if (!bp_dec_repetir(doc, (size_t)c->bytes)) {
            free(lum);
            return NULL;
        }
        const size_t ancho = bp_mg_ancho(k);
        for (int y = k->caja[1]; y < k->caja[3]; y++)
            memcpy(lum + (size_t)y * (size_t)k->w + (size_t)k->caja[0], (const uint8_t *)c->lum + (size_t)(y - k->caja[1]) * ancho, ancho);
        bp_form_gasto gasto = c->gasto;
        gasto.repetidos = c->hecho.marcas;
        bp_form_gasto_poner(&gasto, true);
        bp_cupo.trabajo += c->trabajo;
        bp_cupo.usos += c->usos;
        bp_smask_usos += c->usos_smask;
        bp_hc.veces += c->usos_her;
        bp_hc_gastar(c->her, c->her_px);
        bp_form_subir_alto(c->alto);
        bp_mg_sumar(&c->hecho);
        __atomic_add_fetch(&bp_mg_usadas, 1u, __ATOMIC_RELAXED);
        c->uso = ++bp_mg.hora;
        return lum;
    }
    return NULL;
}

/* Lo que no puede haber cambiado al calcular una, porque no se sabría repetir. */
typedef struct {
    bp_form_cuenta cuenta;
    int64_t rt, trabajo, bytes, imagenes, objstm, capas, pasos_capas, pintura, sueltas;
    long pasos, baratas;
    uint32_t color_hilos, tramos, cruces, copias;
    double hojas, densos;
    unsigned usos, usos_smask, usos_her, texturas, faltas, reservas;
    int rehechas, leido; /* bp_memo y bp_her_leido */
} bp_mg_antes;

static bp_mg_antes bp_mg_ahora(bp_doc *doc) {
    const bp_cuenta *const c = bp_cuenta_de(doc);
#define LEE(x) __atomic_load_n(&c->x, __ATOMIC_RELAXED)
    return (bp_mg_antes){bp_form_cuenta_abrir(), bp_rt_cupo.pintura, bp_cupo.trabajo, LEE(dec_pagina), LEE(dec_imagenes), LEE(dec_objstm), LEE(dec_capas),
                         LEE(pasos_capas), LEE(pintura), LEE(sueltas), LEE(pasos), LEE(baratas), LEE(color_hilos), bp_form_hojas_tramos,
                         bp_form_hojas_cruces, bp_form_hojas_copias, bp_form_hojas, bp_cupo.densos, bp_cupo.usos, bp_smask_usos, bp_hc.veces, bp_smask_texturas,
                         bp_faltas, bp_reserva_faltas(), bp_memo.rehechas, bp_her_leido};
#undef LEE
}

/* Se ha calculado lum, desde a, y al hacerlo se ha apuntado hecho: se guarda, si ha costado más que copiarla y se puede repetir. */
static void bp_mg_guardar(bp_doc *doc, const bp_mg_clave *k, const bp_mg_antes *a, const bp_mg_apuntado *hecho, int alto, const float *lum) {
    const bp_mg_antes b = bp_mg_ahora(doc);
    const bp_form_gasto *const x = &a->cuenta.gasto, *const y = &b.cuenta.gasto;
    const bp_form_gasto gasto = {.grupos = y->grupos - x->grupos, .heredados = y->heredados - x->heredados, .smask = y->smask - x->smask};
    const int64_t her = b.cuenta.her.gastado - a->cuenta.her.gastado, her_px = b.cuenta.her.px - a->cuenta.her.px;
    if (!lum || hecho->mal || gasto.grupos + gasto.heredados + gasto.smask <= 0 || !bp_mg_cabe(doc, &gasto, her, her_px) || y->repetidos >= BP_FORM_REPETICIONES ||
        x->smask_tope != y->smask_tope || x->inl != y->inl || x->patrones != y->patrones || x->guiones != y->guiones || x->trabajo != y->trabajo ||
        x->formas != y->formas || a->densos != b.densos || a->rehechas != b.rehechas || a->leido != b.leido ||
        a->cuenta.memo != b.cuenta.memo || a->cuenta.hora != b.cuenta.hora ||
        a->cuenta.her.n != b.cuenta.her.n || a->cuenta.her.n_usos != b.cuenta.her.n_usos || a->rt != b.rt || a->imagenes != b.imagenes ||
        a->objstm != b.objstm || a->capas != b.capas || a->pasos_capas != b.pasos_capas || a->pintura != b.pintura || a->sueltas != b.sueltas ||
        a->pasos != b.pasos || a->baratas != b.baratas || a->color_hilos != b.color_hilos || a->tramos != b.tramos || a->cruces != b.cruces ||
        a->copias != b.copias || a->hojas != b.hojas || a->texturas != b.texturas || a->faltas != b.faltas || a->reservas != b.reservas ||
        b.bytes < a->bytes) return;
    const size_t ancho = bp_mg_ancho(k);
    float *copia = (float *)malloc(ancho * (size_t)(k->caja[3] - k->caja[1]));
    if (!copia) return;
    for (int f = k->caja[1]; f < k->caja[3]; f++)
        memcpy((uint8_t *)copia + (size_t)(f - k->caja[1]) * ancho, lum + (size_t)f * (size_t)k->w + (size_t)k->caja[0], ancho);
    bp_mg_copia *c = &bp_mg.c[0]; /* una libre, o la que lleva más sin usarse */
    for (int i = 1; i < BP_MG_COPIAS && c->lum; i++)
        if (!bp_mg.c[i].lum || (int)(bp_mg.c[i].uso - c->uso) < 0) c = &bp_mg.c[i];
    free(c->lum);
    *c = (bp_mg_copia){.lum = copia, .hecho = *hecho, .gasto = gasto, .trabajo = b.trabajo - a->trabajo, .bytes = b.bytes - a->bytes - hecho->una_vez,
                       .usos = b.usos - a->usos, .usos_smask = b.usos_smask - a->usos_smask, .usos_her = b.usos_her - a->usos_her,
                       .her = her, .her_px = her_px, .uso = ++bp_mg.hora, .alto = alto};
    c->hecho.una_vez = 0;
    memcpy(&c->clave, k, sizeof(*k));
}

/* bp_render_smask_lum_g, o lo que dio antes. */
static float *bp_mg_lum(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *dic, const bp_val *g, const bp_val *parent_res, bp_mat ctm,
                        const uint8_t *clip, const bp_surface *surf, const int caja[4], int num_threads, int depth) {
    bp_mg_clave k;
    if (!bp_mg_clave_de(doc, arena, dic, g, ctm, clip, surf, caja, depth, &k))
        return bp_render_smask_lum_g(doc, arena, fc, dic, g, parent_res, ctm, clip, surf, caja, num_threads, depth);
    float *lum = bp_mg_buscar(doc, &k);
    if (lum) return lum;
    const bp_mg_antes antes = bp_mg_ahora(doc);
    const bp_mg_apuntado fuera = bp_mg_libro;
    const int alto = bp_form_alto;
    bp_mg_libro = (bp_mg_apuntado){0};
    bp_form_alto = 0;
    lum = bp_render_smask_lum_g(doc, arena, fc, dic, g, parent_res, ctm, clip, surf, caja, num_threads, depth);
    const bp_mg_apuntado hecho = bp_mg_libro;
    const int suyo = bp_form_alto;
    bp_mg_guardar(doc, &k, &antes, &hecho, suyo, lum);
    bp_form_alto = alto;
    bp_form_subir_alto(suyo);
    bp_mg_libro = fuera;
    bp_mg_sumar(&hecho);
    return lum;
}
