/* SPDX-License-Identifier: AGPL-3.0-only */
/* Texturas de un formulario sin /Group con la opacidad de sus objetos incorporada (Kripta Studios; ISO 32000-1, 11.3 y
 * 11.7.4.4). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). Incluido por bp_render.c antes de bp_render_form_xobject_ex.
 *
 * Un relleno o un sombreado, dibujado opaco en un lienzo vacío, deja su color y su cobertura, y componer ese lienzo con la
 * opacidad y el modo de fusión del Do es lo mismo que dibujarlo con ellos. Ese lienzo es el de la textura de ese solo
 * objeto: si ya está hecha, vale para todas las opacidades. Un trazo fino se compone arista a arista y se dibuja con su
 * opacidad sobre lo anterior; si lo piden varias texturas, se dibuja en todas al leerlo una vez
 * (kripta_formulario_franjas.inc). */

/* Los lienzos en los que se dibuja también el trazo de una textura de un objeto. */
enum { BP_CAPAS_OTROS = 16, BP_CAPAS_VERTICES = 64, BP_CAPAS_OBJETOS = 3 };
typedef struct bp_capas_trazos {
    int n;
    bool hecho;
    struct {
        bp_surface s;
        float alfa;
        bp_blend_mode bm;
    } a[BP_CAPAS_OTROS];
} bp_capas_trazos;

/* El trazo que el intérprete acaba de dibujar, en los demás lienzos. Solo una línea larga: las cortas pueden ir por rutas
 * que dependen de lo que hay alrededor, y leerlas otra vez cuesta poco. */
static _Thread_local int bp_t3_nivel;
static void bp_capas_trazar(bp_capas_trazos *o, const bp_gstate *gs, const bp_path *path, int num_threads) {
    if (bp_t3_nivel > 0 || o->hecho || gs->smask_dict || gs->stroke_cs == BP_CS_PATTERN || path->sub_len != 1 ||
        path->pt_len < BP_CAPAS_VERTICES) return;
    for (int i = 0; i < o->n; i++) {
        if (o->a[i].alfa <= 1e-7f) continue;
        bp_rast_stroke_path(path, gs->ctm, gs->line_width, gs->line_cap, gs->line_join, gs->miter_limit, gs->dash_arr,
                            gs->dash_len, gs->dash_phase, gs->dash_largo, gs->stroke_rgb[0], gs->stroke_rgb[1],
                            gs->stroke_rgb[2], o->a[i].alfa, o->a[i].bm, gs->clip_mask, &o->a[i].s, num_threads);
    }
    o->hecho = true;
}

/* Los objetos que pinta un formulario, como en bp_her_usa_pagina(...) >> 16: cuántos son. */
static int bp_capas_cuantas(unsigned objetos) {
    int n = 0;
    for (; objetos > 1; objetos >>= 1) n++;
    return n;
}

/* El orden del primer trazo, o cuántos objetos hay si no tiene. */
static int bp_capas_trazo(unsigned objetos) {
    const int n = bp_capas_cuantas(objetos);
    int k = 0;
    while (k < n && !(objetos >> k & 1u)) k++;
    return k;
}

/* Si se dibuja por capas: algún relleno o sombreado y un trazo como mucho. Con pocos objetos, porque sin las texturas de cada
 * uno hay que leer el contenido una vez por objeto. */
static bool bp_capas_conviene(unsigned objetos) {
    const int n = bp_capas_cuantas(objetos), trazo = bp_capas_trazo(objetos);
    return n > 1 && n <= BP_CAPAS_OBJETOS && (trazo == n || (objetos & ((1u << n) - 1u)) == 1u << trazo);
}

typedef struct bp_capas_componer {
    bp_surface *s;
    const float *capa;
    float alfa;
    bp_blend_mode bm;
    size_t n;
} bp_capas_componer;

#define BP_CAPAS_TROZO 16384u /* píxeles */
static void bp_capas_trozo(void *ctx, int t) {
    const bp_capas_componer *c = (const bp_capas_componer *)ctx;
    const size_t i0 = (size_t)t * BP_CAPAS_TROZO, i1 = i0 + BP_CAPAS_TROZO < c->n ? i0 + BP_CAPAS_TROZO : c->n;
    const float *p = c->capa + i0 * 4u;
    for (size_t i = i0; i < i1; i++, p += 4) {
        if (p[3] > 0.0f) bp_composite_pixel(c->s, (int)i, p[0], p[1], p[2], p[3] * c->alfa, c->bm);
    }
}

/* Compone en s el lienzo de un relleno o un sombreado con la opacidad y la fusión de g. */
static void bp_capas_poner(bp_surface *s, const float *lienzo, const bp_gstate *g, int num_threads) {
    bp_capas_componer c = {s, lienzo, g->fill_alpha, g->bm, (size_t)s->w * (size_t)s->h};
    const int m = (int)((c.n + BP_CAPAS_TROZO - 1u) / BP_CAPAS_TROZO);
    if (num_threads > 1 && m > 1) {
        bp_p_repartir(bp_capas_trozo, &c, m, num_threads > 16 ? 16 : num_threads);
        return;
    }
    for (int t = 0; t < m; t++) bp_capas_trozo(&c, t);
}

/* En una, el estado her de todos los objetos para dibujar solo el de orden k: un trazo, con su opacidad y su fusión. */
static void bp_capas_una(bp_herencia *una, const bp_herencia *her, int k, bool trazo) {
    *una = *her;
    una->capa = k + 1;
    una->otros = NULL;
    una->gs.fill_alpha = 1.0f;
    una->gs.stroke_alpha = trazo ? her->gs.stroke_alpha : 1.0f;
    una->gs.bm = trazo ? her->gs.bm : BP_BM_NORMAL;
}

/* Dibuja en s, vacía y sin premultiplicar, el formulario de contenido datos con el estado her, de capa negativa. false, sin
 * tocar s, si no conviene o falta memoria. */
static bool bp_capas_dibujar(bp_doc *doc, bp_arena *arena, const uint8_t *datos, size_t n, const bp_val *res, bp_mat base,
                             const bp_herencia *her, unsigned objetos, bp_surface *s, int num_threads, int depth) {
    if (!bp_capas_conviene(objetos)) return false;
    const size_t bytes = (size_t)s->w * (size_t)s->h * 4u * sizeof(float);
    bp_herencia *una = (bp_herencia *)malloc(sizeof(*una));
    float *lienzo = (float *)malloc(bytes);
    if (!una || !lienzo) {
        free(una);
        free(lienzo);
        return false;
    }
    const int capas = bp_capas_cuantas(objetos), trazo = bp_capas_trazo(objetos);
    for (int k = 0; k < capas; k++) {
        bp_surface t = *s;
        if (k != trazo) {
            memset(lienzo, 0, bytes);
            t.rgba = lienzo;
        }
        bp_capas_una(una, her, k, k == trazo);
        bp_her_semilla = una;
        bp_exec_content_stream(doc, arena, datos, n, res, base, &t, num_threads, depth);
        if (k != trazo) bp_capas_poner(s, lienzo, &her->gs, num_threads);
    }
    free(una);
    free(lienzo);
    return true;
}
