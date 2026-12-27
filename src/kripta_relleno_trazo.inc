/* SPDX-License-Identifier: AGPL-3.0-only */
/* Relleno y trazo de un mismo objeto (B, B*, b, b* y el texto con Tr 2 y 6). Kripta Studios, 2026-12-23.
 * Incluido por bp_render.c detrás de bp_trazo_color.
 *
 * ISO 32000-1, 11.7.4.4: los dos se tratan como un grupo knockout no aislado, compuesto con alfa 1 y Normal, y dentro
 * cada uno lleva su alfa constante (/ca y /CA), la máscara suave y el modo de fusión. Donde se solapan solo queda el
 * trazo sobre lo que había antes del objeto. Con fs la forma del trazo (su cobertura con el recorte), B el fondo,
 * R1 el fondo con el relleno ya pintado y K el trazo, con su opacidad q y su modo, sobre B:
 *     R = (1 - fs) * R1 + fs * K     (en premultiplicado).
 * K no depende del relleno, así que se calcula antes de pintarlo, solo en la caja del trazo: fuera de ella R = R1 y el
 * relleno se pinta como siempre. El alfa propio de un patrón cuenta como forma, igual que en kripta_grupos.inc. Con /AIS
 * true, el alfa constante y la máscara suave son forma y no opacidad (11.6.4.3): multiplican a fs, y q es 1.
 *
 * Con un trazo opaco (q = 1) y Normal, K es su color y la cuenta es la de pintarlo encima del relleno: siguen el camino
 * de siempre. También si uno de los dos no pinta por tener alfa 0. El apartado trata aparte la sobreimpresión (/OP, /op),
 * que este motor no hace.
 *
 * Coste: los píxeles de la caja del trazo, que en un trazo fino son muchos más que los que pinta. Se descuentan de un
 * presupuesto de la página (bp_rt_pagina); los objetos que ya no caben, o cuya caja pasa de la cuarta parte de la memoria
 * del documento, se pintan rellenando y trazando encima. Las texturas de los formularios y las celdas de los patrones que se
 * guardan recuerdan lo que gastaron, y lo vuelven a descontar cada vez que se reutilizan (bp_rt_reutilizar); y lo gastado
 * al grabar algo que después no se aprovecha se devuelve. Así, dónde se acaba depende solo del contenido, y no de los
 * hilos, de lo que quede en las cachés ni de las páginas que se hayan visto antes. */

#define BP_RT_PAGINAS 64              /* presupuesto, en páginas... */
#define BP_RT_PINTURA_MIN (1LL << 26) /* ...y al menos estos píxeles */
#define BP_RT_OBJETO 1024             /* lo que cuesta un objeto además de sus píxeles */

static void bp_rt_pagina(int wpx, int hpx) {
    const int64_t tope = (int64_t)wpx * (int64_t)hpx * BP_RT_PAGINAS;
    bp_rt_cupo.tope = tope > BP_RT_PINTURA_MIN ? tope : BP_RT_PINTURA_MIN;
    bp_rt_cupo.pintura = 0;
}

/* Descuenta n píxeles; false si ya no caben. */
static bool bp_rt_cobrar(size_t n) {
    bp_rt_cupo.pintura += (int64_t)n;
    return bp_rt_cupo.pintura <= bp_rt_cupo.tope;
}

/* Operadores que rellenan y trazan un trayecto. */
static inline bool bp_rt_op(uint32_t op) {
    return op == BP_OP1('B') || op == BP_OP2('B', '*') || op == BP_OP1('b') || op == BP_OP2('b', '*');
}

/* ¿Hay que tratar como un solo objeto el relleno y el trazo de gs? */
static inline bool bp_rt_aparte(const bp_gstate *gs) {
    if (gs->stroke_alpha >= 0.9999f && gs->bm == BP_BM_NORMAL && !gs->smask_dict && !gs->ko_partes) return false;
    if (gs->ko_partes) return true;
    if (gs->alfa_forma && gs->bm == BP_BM_NORMAL) return false;
    return gs->fill_alpha > 1e-7f && gs->stroke_alpha > 1e-7f;
}

/* El píxel recto r se sustituye por k en proporción a fs. */
static inline void bp_rt_sustituir(float *r, const float *k, float fs) {
    if (r[3] >= 0.9999f && k[3] >= 0.9999f) {
        for (int c = 0; c < 3; c++) r[c] += (k[c] - r[c]) * fs;
        return;
    }
    const float ra = r[3] * (1.0f - fs) + k[3] * fs;
    if (ra <= 1e-7f) {
        r[0] = r[1] = r[2] = r[3] = 0.0f;
        return;
    }
    const float wr = r[3] * (1.0f - fs) / ra, wk = k[3] * fs / ra;
    for (int c = 0; c < 3; c++) r[c] = r[c] * wr + k[c] * wk;
    r[3] = ra;
}

/* El trazo sobre el fondo, en su caja: px es K (RGBA recto), fs su forma y tramo, entre qué columnas de la caja llega en
 * cada fila (dos por fila). */
typedef struct bp_rt_trazo {
    int caja[4];
    float *px, *fs;
    int *tramo;
} bp_rt_trazo;

/* Una fila de lo pintado con alfa 1: k pasa a ser K, el trazo con opacidad q (por lum, si hay) y modo bm sobre el fondo b,
 * y fs, su forma; con ais, q y lum van a la forma. La caja cuenta con el inglete más largo posible y suele sobrar por los lados: se saltan. */
static void bp_rt_fila(float *k, float *fs, int tramo[2], const float *b, const float *lum, float q, bool ais,
                       bp_blend_mode bm, int w) {
    int x0 = 0, x1 = w;
    while (x0 < x1 && k[4 * x0 + 3] <= 0.0f) x0++;
    while (x1 > x0 && k[4 * x1 - 1] <= 0.0f) x1--;
    tramo[0] = x0;
    tramo[1] = x1;
    for (int x = x0; x < x1; x++) {
        float *d = k + 4 * x;
        const float *f = b + 4 * x;
        if (d[3] <= 0.0f) continue;
        float qx = lum ? q * bp_clampf(lum[x], 0.0f, 1.0f) : q;
        fs[x] = d[3] < 1.0f ? d[3] : 1.0f;
        if (ais) {
            fs[x] *= qx;
            qx = 1.0f;
        }
        if (bm == BP_BM_NORMAL && f[3] >= 0.9999f) {
            for (int c = 0; c < 3; c++) d[c] = f[c] + (d[c] - f[c]) * qx;
            d[3] = 1.0f;
            continue;
        }
        const float s[3] = {d[0], d[1], d[2]};
        memcpy(d, f, 4u * sizeof(float));
        bp_surface uno = {1, 1, d, false, NULL, 0.0f};
        bp_composite_pixel(&uno, 0, s[0], s[1], s[2], qx, bm);
    }
}

/* Prepara en t el trazo de path sobre lo que hay en surf. false si no pinta nada o no cabe.
 * En surf ya tiene que estar pintado todo lo anterior. Con el lienzo pendiente lo hace bp_relleno_trazo. Lo demás, en B, B*, b y b*, lo
 * asegura quien los despacha: no están entre los operadores que pueden esperar con trazos en su lote (bp_op_inocuo) ni con el
 * lote de recortes abierto (bp_c1_op_diferible), cierran la racha de puntos y piezas (bp_puntos_antes_op) y, con A70,
 * bp_exec_cold_op espera a las bandas. El texto sí puede esperar con el lienzo pendiente: bp_kf_pintar lo vacía antes
 * (bp_ld_leer). */
static bool bp_rt_preparar(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc, const bp_val *resources,
                           const bp_gstate *gs, bp_path *path, bp_mat base_ctm, const bp_surface *surf,
                           int num_threads, int depth, bp_rt_trazo *t) {
    bp_path_asentar(path);
    if (path->pt_len <= 0 || !surf->rgba || surf->premul) return false;
    int *cj = t->caja;
    bp_caja_trazo(path, gs, surf->w, surf->h, cj);
    if (gs->clip_mask && gs->clip_caja_de == gs->clip_mask) {
        for (int i = 0; i < 2; i++) {
            if (cj[i] < gs->clip_caja[i]) cj[i] = gs->clip_caja[i];
            if (cj[i + 2] > gs->clip_caja[i + 2]) cj[i + 2] = gs->clip_caja[i + 2];
        }
    }
    if (cj[0] >= cj[2] || cj[1] >= cj[3]) return false;
    const int w = cj[2] - cj[0], h = cj[3] - cj[1];
    const size_t n = (size_t)w * (size_t)h, bytes = n * 5u * sizeof(float) + (size_t)h * 2u * sizeof(int);
    if (doc->mem_budget_bytes > 0 && bytes > doc->mem_budget_bytes / 4u) return false;
    if (!bp_rt_cobrar(n + BP_RT_OBJETO)) return false;
    t->px = (float *)calloc(bytes, 1);
    uint8_t *clip = gs->clip_mask ? (uint8_t *)malloc(n) : NULL;
    if (!t->px || (gs->clip_mask && !clip)) {
        bp_pintura_dudosa();
        free(t->px);
        free(clip);
        return false;
    }
    t->fs = t->px + n * 4u;
    t->tramo = (int *)(void *)(t->fs + n);
    for (int y = 0; clip && y < h; y++) {
        memcpy(clip + (size_t)y * (size_t)w,
               gs->clip_mask + (size_t)(cj[1] + y) * (size_t)surf->w + (size_t)cj[0], (size_t)w);
    }
    /* Con alfa 1, Normal y sin máscara, el alfa de lo pintado es la forma. */
    bp_gstate g = *gs;
    g.ctm.e -= cj[0];
    g.ctm.f -= cj[1];
    g.stroke_alpha = 1.0f;
    g.bm = BP_BM_NORMAL;
    g.smask_dict = NULL;
    g.clip_mask = clip;
    g.clip_owned = false;
    g.clip_grupo = NULL;
    g.clip_caja_de = NULL;
    base_ctm.e -= cj[0];
    base_ctm.f -= cj[1];
    bp_surface e = {w, h, t->px, false, NULL, surf->muestras};
    bp_trazo_color(doc, arena, rc, fc, resources, &g, path, &base_ctm, &e, num_threads, depth);
    free(clip);

    float *propia = NULL;
    const float *lum = gs->smask_dict ? bp_mascara_suave(doc, arena, fc, gs->smask_dict, gs->smask_ctm, resources, NULL,
                                                         surf, cj, num_threads, depth, &propia) : NULL;
    for (int y = 0; y < h; y++) {
        const size_t fila = (size_t)(cj[1] + y) * (size_t)surf->w + (size_t)cj[0], i = (size_t)y * (size_t)w;
        bp_rt_fila(t->px + i * 4u, t->fs + i, t->tramo + 2 * y, surf->rgba + fila * 4u, lum ? lum + fila : NULL,
                   gs->stroke_alpha, gs->alfa_forma, gs->bm, w);
    }
    free(propia);
    return true;
}

/* El trazo preparado, encima del relleno. */
static void bp_rt_componer(bp_rt_trazo *t, bp_surface *surf) {
    const int w = t->caja[2] - t->caja[0];
    for (int y = 0; y < t->caja[3] - t->caja[1]; y++) {
        const size_t i = (size_t)y * (size_t)w;
        float *r = surf->rgba + ((size_t)(t->caja[1] + y) * (size_t)surf->w + (size_t)t->caja[0]) * 4u;
        for (int x = t->tramo[2 * y]; x < t->tramo[2 * y + 1]; x++) {
            if (t->fs[i + (size_t)x] > 0.0f) bp_rt_sustituir(r + 4 * x, t->px + (i + (size_t)x) * 4u, t->fs[i + (size_t)x]);
        }
    }
    free(t->px);
}

/* Dentro de un grupo knockout, con opacidades distintas (kripta_grupos.inc). */
static void bp_ko_relleno_trazo(bp_res_cache *rc, const bp_val *resources, const bp_gstate *gs, bp_path *path,
                                bool even_odd, bp_mat base_ctm);

/* Rellena y traza path como un solo objeto. Con A70 activo, solo desde una sección directa; con un lienzo pendiente,
 * van a su lista, o a la superficie si leen lo que hay en ella. */
static void bp_relleno_trazo(bp_doc *doc, bp_arena *arena, bp_res_cache *rc, bp_func_cache *fc, const bp_val *resources,
                             const bp_gstate *gs, bp_path *path, bool even_odd, bp_mat base_ctm, bp_surface *surf,
                             int num_threads, int depth) {
    if (bp_ld_pendiente() && bp_rt_aparte(gs)) { /* lee lo que hay debajo */
        bp_ld_mano mano;
        int c[4], r[4];
        bp_path_asentar(path);
        bp_caja_trazo(path, gs, surf->w, surf->h, c);
        bp_caja_ruta(path, gs->ctm, surf->w, surf->h, r);
        for (int i = 0; i < 2; i++) {
            if (r[i] < c[i]) c[i] = r[i];
            if (r[i + 2] > c[i + 2]) c[i + 2] = r[i + 2];
        }
        if (bp_ld_mano_empezar(&mano, gs, surf, depth, c)) {
            bp_relleno_trazo(doc, arena, rc, fc, resources, gs, path, even_odd, base_ctm, surf, num_threads, depth);
            bp_ld_mano_acabar(&mano);
            return;
        }
        bp_ld_leer(surf, depth);
    }
    bp_rs_ante(gs);
    bp_rt_trazo t;
    const bool aparte = bp_rt_aparte(gs);
    if (aparte && gs->ko_partes) {
        bp_ko_relleno_trazo(rc, resources, gs, path, even_odd, base_ctm);
        return;
    }
    const bool listo = aparte && bp_rt_preparar(doc, arena, rc, fc, resources, gs, path, base_ctm, surf, num_threads,
                                                depth, &t);
    bp_paint_fill(doc, arena, rc, fc, resources, gs, path, even_odd, base_ctm, surf, num_threads, depth);
    if (listo) bp_rt_componer(&t, surf);
    else if (!bp_ld_trazo(gs, path, surf, num_threads, depth)) bp_trazo_color(doc, arena, rc, fc, resources, gs, path, &base_ctm, surf, num_threads, depth);
}
