/* SPDX-License-Identifier: AGPL-3.0-only */
/* FRANJAS (Kripta Studios, 2026-12-19): textura de un formulario por franjas.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/contenido/bp_render.c lo incluye solo con KRIPTA_FIJO_FRANJAS,
 * antes de «Compact Axis-Aligned Rectangle Batch».
 *
 * K0 dibuja la textura de un formulario cacheable (cw × ch) en una superficie float de cw × ch × 16 bytes, la
 * cuantiza a u8 y la mete en la caché; si el contenido usa una máscara suave, la calcula en otra superficie
 * float de cw × ch × 16 más una luminancia de cw × ch × 4. Es memoria nueva que se toca una vez, y sus fallos
 * de página se atienden casi en serie aunque haya muchos hilos.
 *
 * Aquí, si el contenido del formulario es solo q, Q, cm, gs y Do de formularios:
 *  1. Grabación: el intérprete de K0 ejecuta el contenido sobre una superficie que no se toca. Cada Do de un
 *     formulario hace lo mismo que en K0 hasta el punto de componer (tamaño de caché, textura hija dibujada o
 *     leída de la caché, matrices); ahí se guarda la composición en vez de hacerla. Una máscara suave se graba
 *     igual: su formulario hasta el punto de componer sobre la superficie de la máscara, más /BC, /S y /TR.
 *  2. Franjas de BP_FJ_FILAS filas, repartidas por contador atómico en el grupo de V4P, cada hilo con su
 *     tesela: a cero, cada composición grabada restringida a sus filas (con la luminancia de su máscara
 *     calculada solo para esas filas) y la cuantización a u8 de esas filas.
 * Cada píxel recibe las mismas operaciones, con los mismos argumentos y las mismas funciones de fila de K0
 * (comp_affine_worker, comp_surf_worker, núcleos de P6): el resultado u8 es el de K0 bit a bit. Si algo no
 * encaja (recorte, ruta ajustada, imagen, máscara de otra ruta), se descarta lo grabado y sigue la ruta de K0. */

static bool bp_fj_crecer(void **p, int *cap, int n, size_t tam) {
    if (n < *cap) return true;
    int nc = *cap ? *cap * 2 : 16;
    void *q = realloc(*p, (size_t)nc * tam);
    if (!q) return false;
    *p = q;
    *cap = nc;
    return true;
}

static void bp_fj_rec_liberar(bp_doc *doc, bp_fj_rec *R);

static void bp_fj_op_liberar(bp_doc *doc, bp_fj_op *o) {
    if (o->sobre) {
        bp_fj_rec_liberar(doc, &o->sobre->R);
        free(o->sobre);
        o->sobre = NULL;
        return;
    }
    if (o->own_f) free(o->tex.rgba);
    if (o->own_u8) free(o->tex.rgba8_direct);
    else if (o->tex.rgba8_direct) bp_form_cache_soltar(doc, o->tex.rgba8_direct);
    o->tex.rgba8_direct = NULL;
    o->own_f = o->own_u8 = false;
}

static void bp_fj_rec_liberar(bp_doc *doc, bp_fj_rec *R) {
    for (int i = 0; i < R->nops; i++) bp_fj_op_liberar(doc, &R->ops[i]);
    for (int i = 0; i < R->nlum; i++) {
        bp_fj_op_liberar(doc, &R->lums[i].mask);
        for (int k = 0; k < R->lums[i].nsh; k++) bp_fijo_sh23_liberar(R->lums[i].sh[k]);
        free(R->lums[i].sh);
    }
    for (int k = 0; k < R->nsh; k++) bp_fijo_sh23_liberar(R->sh[k]);
    free(R->sh);
    free(R->ops);
    free(R->lums);
    R->ops = NULL;
    R->lums = NULL;
    R->sh = NULL;
    R->nops = R->nlum = R->nsh = 0;
}

/* Píxeles [x0, x1) × [y0, y1) a los que llega la composición o, con el margen de bp_composite_surface_affine. */
static void bp_fj_op_caja(bp_fj_op *o) {
    o->x0 = o->y0 = 0;
    o->x1 = o->y1 = INT_MAX;
    if (o->ident) return;
    const double w = (double)o->tex.w, h = (double)o->tex.h;
    const double a = o->s2d.a * w, b = o->s2d.b * w, c = o->s2d.c * h, d = o->s2d.d * h;
    const double x0 = o->s2d.e + fmin(a, 0.0) + fmin(c, 0.0), x1 = o->s2d.e + fmax(a, 0.0) + fmax(c, 0.0);
    const double y0 = o->s2d.f + fmin(b, 0.0) + fmin(d, 0.0), y1 = o->s2d.f + fmax(b, 0.0) + fmax(d, 0.0);
    if (x0 >= -1e9 && y0 >= -1e9 && x1 <= 1e9 && y1 <= 1e9) { /* y no NaN */
        o->x0 = (int)floor(x0) - 2;
        o->y0 = (int)floor(y0) - 2;
        o->x1 = (int)ceil(x1) + 2;
        o->y1 = (int)ceil(y1) + 2;
    }
}

/* Bytes de las texturas propias (no de la caché) de lo grabado en R. Las densas cuentan como con BP_FORM_HOLGURA: el
 * grupo cabe en BP_FJ_PROPIAS_MAX o no con unas igual que con otras. */
static size_t bp_fj_rec_propias(const bp_fj_rec *R);
static size_t bp_fj_op_propias(const bp_fj_op *o) {
    if (o->sobre) return bp_fj_rec_propias(&o->sobre->R);
    size_t npx = (size_t)o->tex.w * (size_t)o->tex.h;
    if (o->tex.muestras >= BP_TEX_DENSA) npx = (size_t)((double)npx * (BP_FORM_HOLGURA * BP_FORM_HOLGURA) / (BP_FORM_HOLGURA_DENSA * BP_FORM_HOLGURA_DENSA));
    return (o->own_f ? npx * 4u * sizeof(float) : 0u) + (o->own_u8 ? npx * 4u : 0u);
}
static size_t bp_fj_rec_propias(const bp_fj_rec *R) {
    size_t n = 0;
    for (int i = 0; i < R->nops; i++) n += bp_fj_op_propias(&R->ops[i]);
    for (int i = 0; i < R->nlum; i++) n += bp_fj_op_propias(&R->lums[i].mask);
    return n;
}

/* Fuera de la caja solo la textura de o no pinta. */
static void bp_fj_op_solo(bp_fj_op *o, const int solo[4]) {
    const bool nada = solo[0] >= solo[2];
    o->poco = true;
    o->px0 = solo[0];
    o->px1 = solo[2];
    o->y0 = nada ? 0 : solo[1] > o->y0 ? solo[1] : o->y0;
    o->y1 = nada ? 0 : solo[3] < o->y1 ? solo[3] : o->y1;
}

/* Desde bp_render_form_xobject_ex, en lugar de componer (hijo directo del contenido que se graba). */
static void bp_fj_grabar(bp_doc *doc, bp_fj_rec *R, int cw, int ch, float *temp_f32, bool is_premul,
                         uint8_t *cached_u8, bool owns_u8, int aplazada, bool is_identity, bp_mat src_to_dst,
                         const float *eff_lum, float alpha, bp_blend_mode bm, const int *solo) {
    bp_fj_op o;
    memset(&o, 0, sizeof(o));
    o.tex = (bp_surface){cw, ch, temp_f32, is_premul, cached_u8, R->densa ? BP_TEX_DENSA : 0.0f};
    o.own_f = (temp_f32 != NULL);
    o.own_u8 = (cached_u8 != NULL && owns_u8);
    o.ident = is_identity;
    o.aplazada = aplazada;
    o.s2d = src_to_dst;
    o.alpha = alpha;
    o.bm = bm;
    bp_fj_op_caja(&o);
    if (solo) bp_fj_op_solo(&o, solo);
    bp_fj_op_meter(doc, R, o, eff_lum);
}

/* Añade a R la composición o (que pasa a ser suya) con la máscara de ficha eff_lum. */
static void bp_fj_op_meter(bp_doc *doc, bp_fj_rec *R, bp_fj_op o, const float *eff_lum) {
    o.lum = -1;
    if (eff_lum) {
        for (int i = R->nlum - 1; i >= 0; i--) {
            if (R->lums[i].token == (const void *)eff_lum) { o.lum = i; break; }
        }
        if (o.lum < 0) R->ok = false; /* luminancia de otra ruta */
    }
    R->propias += bp_fj_op_propias(&o);
    if (R->propias > BP_FJ_PROPIAS_MAX) R->ok = false;
    if (R->area_max > 0.0) {
        /* lo que cubre la textura y, si lleva una máscara de la rama general, las filas enteras de esta */
        R->area += fabs(o.s2d.a * o.s2d.d - o.s2d.b * o.s2d.c) * (double)o.tex.w * (double)o.tex.h;
        if (o.lum >= 0) {
            const bp_fj_lum *L = &R->lums[o.lum];
            const double y0 = fmax(o.y0, R->todo[1]), y1 = fmin(o.y1, R->todo[3]);
            if (y1 > y0) R->area += (y1 - y0) * (R->todo[2] - R->todo[0]) * (double)(L->tipo == 1 ? L->nsh : 1);
        }
        if (!(R->area <= R->area_max)) R->ok = false;
    }
    if (R->modo == 1 && (R->nops >= 1 || eff_lum)) R->ok = false;
    if (!bp_fj_crecer((void **)&R->ops, &R->cap_ops, R->nops, sizeof(bp_fj_op))) {
        R->ok = false;
        bp_fj_op_liberar(doc, &o);
        return;
    }
    R->ops[R->nops++] = o;
}

/* Desde la rama general de bp_render_smask_lum (nb bandas), en lugar de calcular la luminancia. Devuelve
 * una ficha (memoria propia, que el llamador libera con free como haría con la luminancia). */
static float *bp_fj_mascara(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, bp_fj_rec *R,
                            const bp_val *smask_dict, const bp_val *g_stm, const bp_val *parent_res,
                            bp_mat smask_ctm, const uint8_t *clip_mask, int nb, bool is_alpha, bool has_bc,
                            const float bc_rgb[3], const bp_surface *surf, int num_threads, int depth) {
    /* La que ya se ha pedido al pintar a mano está en bp_mascara_suave. Grabada otra vez, su formulario puede ir ya por otro camino. */
    if (R->mascara_vista || nb != 1 || clip_mask || !bp_fj_crecer((void **)&R->lums, &R->cap_lum, R->nlum, sizeof(bp_fj_lum))) {
        R->ok = false;
        return NULL;
    }
    bp_fj_rec R2;
    memset(&R2, 0, sizeof(R2));
    R2.depth = depth + 1;
    R2.ok = true;
    R2.modo = 1;
    memcpy(R2.todo, R->todo, sizeof(R2.todo));
    bp_fj_rec *prev = bp_fj_r;
    bp_fj_r = &R2;
    __atomic_add_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    bp_surface msurf = {surf->w, surf->h, bp_fj_nada, false, NULL, surf->muestras};
    bp_render_form_xobject_ex(doc, arena, g_stm, parent_res, smask_ctm,
                              NULL, NULL, 1.0f, BP_BM_NORMAL, &msurf, num_threads, depth + 1,
                              bp_vt_area(&msurf) <= 256u * 256u);
    bp_fj_r = prev;
    __atomic_sub_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    if (!R2.ok || R2.nops > 1) {
        R->ok = false;
        bp_fj_rec_liberar(doc, &R2);
        return NULL;
    }
    bp_fj_lum *L = &R->lums[R->nlum];
    memset(L, 0, sizeof(*L));
    if (R2.nops == 1) {
        L->mask = R2.ops[0];
        L->has_mask_op = true;
    }
    free(R2.ops);
    free(R2.lums);
    L->is_alpha = is_alpha;
    L->has_bc = has_bc;
    memcpy(L->bc, bc_rgb, sizeof(L->bc));
    bp_val *tr_val = bp_dict_get_resolved(doc, arena, smask_dict, "TR");
    if (tr_val && !bp_val_is_name(tr_val, "Identity")) {
        bp_ps_func *tfn = bp_func_cache_get(fc, doc, arena, tr_val);
        if (tfn) {
            for (int k = 0; k < 256; k++) {
                double in = k / 255.0, out = in;
                bp_func_eval(tfn, &in, 1, &out, 1);
                L->lut[k] = bp_clampf((float)out, 0.0f, 1.0f);
            }
            L->has_lut = true;
        }
    }
    L->token = malloc(16);
    if (!L->token) {
        bp_fj_op_liberar(doc, &L->mask);
        R->ok = false;
        return NULL;
    }
    R->nlum++;
    return (float *)L->token;
}

/* Desde bp_render_shading (modo 2, contenido de una máscara alineada): se prepara el sombreado en vez de pintarlo. */
static void bp_fj_sombra(bp_doc *doc, bp_arena *arena, bp_fj_rec *R, const bp_val *sh_dict, int sh_type, bp_mat ctm,
                         const bp_val *smask_dict, const uint8_t *clip_mask, float alpha, bp_blend_mode bm) {
    if (smask_dict || clip_mask || (sh_type != 2 && sh_type != 3) ||
        !bp_fj_crecer((void **)&R->sh, &R->cap_sh, R->nsh, sizeof(void *))) {
        R->ok = false;
        return;
    }
    void *p = bp_fijo_sh23_preparar(doc, arena, sh_dict, ctm, alpha, bm);
    if (!p) {
        R->ok = false;
        return;
    }
    R->sh[R->nsh++] = p;
}

/* Desde la rama alineada de bp_render_smask_lum (formulario de la máscara 1:1 con la superficie, sin caché): su
 * contenido (solo q Q cm sh) se graba como sombreados preparados; la luminancia se hará por filas. */
static float *bp_fj_mascara_alineada(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, bp_fj_rec *R,
                                     const bp_val *smask_dict, const uint8_t *fdata, size_t flen,
                                     const bp_val *fres, bp_mat form_ctm, const bp_recorte *recorte,
                                     const uint8_t *clip_mask, bool is_alpha,
                                     const bp_surface *surf, int num_threads, int depth) {
    if (clip_mask || !fdata || flen == 0 || !bp_fj_solo_ops(doc, arena, fdata, flen, fres, true) ||
        !bp_fj_crecer((void **)&R->lums, &R->cap_lum, R->nlum, sizeof(bp_fj_lum))) {
        R->ok = false;
        return NULL;
    }
    bp_fj_rec R3;
    memset(&R3, 0, sizeof(R3));
    R3.depth = depth + 2;
    R3.ok = true;
    R3.modo = 2;
    bp_fj_rec *prev = bp_fj_r;
    bp_fj_r = &R3;
    __atomic_add_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    bp_surface msurf = {surf->w, surf->h, bp_fj_nada, false, NULL, surf->muestras};
    bp_exec_content_stream(doc, arena, fdata, flen, fres, form_ctm, &msurf, num_threads, depth + 2);
    bp_fj_r = prev;
    __atomic_sub_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    if (!R3.ok || R3.nops || R3.nlum) {
        R->ok = false;
        bp_fj_rec_liberar(doc, &R3);
        return NULL;
    }
    bp_fj_lum *L = &R->lums[R->nlum];
    memset(L, 0, sizeof(*L));
    L->tipo = 1;
    L->sh = R3.sh;
    L->nsh = R3.nsh;
    R3.sh = NULL;
    R3.nsh = 0;
    bp_fj_rec_liberar(doc, &R3);
    L->is_alpha = is_alpha;
    L->recortado = recorte != NULL;
    if (recorte) L->recorte = *recorte;
    bp_val *tr_val = bp_dict_get_resolved(doc, arena, smask_dict, "TR");
    if (tr_val && !bp_val_is_name(tr_val, "Identity")) {
        bp_ps_func *tfn = bp_func_cache_get(fc, doc, arena, tr_val);
        if (tfn) {
            for (int k = 0; k < 256; k++) {
                double in = k / 255.0, out = in;
                bp_func_eval(tfn, &in, 1, &out, 1);
                L->lut[k] = bp_clampf((float)out, 0.0f, 1.0f);
            }
            L->has_lut = true;
        }
    }
    L->token = malloc(16);
    if (!L->token) {
        for (int k = 0; k < L->nsh; k++) bp_fijo_sh23_liberar(L->sh[k]);
        free(L->sh);
        L->sh = NULL;
        L->nsh = 0;
        R->ok = false;
        return NULL;
    }
    R->nlum++;
    return (float *)L->token;
}

/* Contenido hecho solo de nombres, números y los operadores q Q cm, más gs y Do de formularios (sombras = false) o
 * sh (sombras = true): cuántos de estos, o 0 si hay algo más. */
static int bp_fj_solo_ops(bp_doc *doc, bp_arena *arena, const uint8_t *d, size_t n, const bp_val *res, bool sombras) {
    bp_val *xd = (!sombras && res && res->type == BP_VAL_DICT) ? bp_dict_get_resolved(doc, arena, res, "XObject") : NULL;
    size_t p = 0;
    char nombre[128];
    int n_do = 0;
    nombre[0] = 0;
    while (p < n) {
        uint8_t c = d[p];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == 0) { p++; continue; }
        if (c == '%') { while (p < n && d[p] != '\r' && d[p] != '\n') p++; continue; }
        size_t s0;
        if (c == '/') {
            s0 = ++p;
            while (p < n && d[p] > 32 && !strchr("/[]()<>{}%", d[p])) p++;
            if (bp_nombre_pdf(d + s0, p - s0, nombre, sizeof(nombre)) <= 0) return 0;
            continue;
        }
        if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') {
            while (p < n && ((d[p] >= '0' && d[p] <= '9') || d[p] == '+' || d[p] == '-' || d[p] == '.')) p++;
            if (p < n && d[p] > 32 && !strchr("/[]()<>{}%", d[p])) return 0;
            continue;
        }
        if (strchr("[]()<>{}", c)) return 0;
        s0 = p;
        while (p < n && d[p] > 32 && !strchr("/[]()<>{}%", d[p])) p++;
        size_t l = p - s0;
        if (l == 1 && (d[s0] == 'q' || d[s0] == 'Q')) continue;
        if (l == 2 && d[s0] == 'c' && d[s0 + 1] == 'm') continue;
        if (sombras) {
            if (l == 2 && d[s0] == 's' && d[s0 + 1] == 'h' && nombre[0] && ++n_do <= 64) continue;
            return 0;
        }
        if (l == 2 && d[s0] == 'g' && d[s0 + 1] == 's') continue;
        if (l == 2 && d[s0] == 'D' && d[s0 + 1] == 'o') {
            if (!xd || xd->type != BP_VAL_DICT || !nombre[0] || ++n_do > 4096) return 0;
            bp_val *xo = bp_dict_get_resolved(doc, arena, xd, nombre);
            if (!xo || xo->type != BP_VAL_STREAM ||
                !bp_val_is_name(bp_dict_get_resolved(doc, arena, xo->u.stream.dict, "Subtype"), "Form")) return 0;
            continue;
        }
        return 0;
    }
    return n_do;
}

typedef void (*bp_fj_conv_fn)(const float *src, uint8_t *dst, size_t i0, size_t i1);

typedef struct bp_fj_tub {
    const bp_fj_rec *R;
    int cw, ch, nb, sig; /* sig: siguiente franja (atómico) */
    float muestras;      /* las de la superficie (bp_surface) */
    float *mem;          /* memoria de trabajo: por_tarea floats para cada una */
    size_t por_tarea;
    bp_surface *dst;     /* superficie sobre la que se compone la única de R, con la máscara lum; o NULL */
    const float *lum;
    int tareas;          /* siguiente tesela (atómico) */
    uint8_t *u8;         /* textura: la cuantización de la caché */
    int f0, f1;          /* con u8, las filas que pinta R; las demás son transparentes */
    bool a_cero;         /* u8 ya está a 0 */
    /* página (u8 == NULL): las filas empiezan con el fondo y acaban en bp_conv_worker sobre la salida */
    float bg[4];
    uint8_t *salida;
    bp_fj_conv_fn conv;
} bp_fj_tub;

/* Superficie de vista completa (cw × ch) cuyas filas [y0, …) viven en la tesela t. */
static inline void *bp_fj_virtual(void *t, int y0, int cw, size_t bpp) {
    return (void *)((uintptr_t)t - (uintptr_t)y0 * (uintptr_t)cw * (uintptr_t)bpp);
}

static void bp_fj_componer_ops(const bp_fj_rec *R, bp_surface *dst, float *mem, int y0, int y1);

/* Floats de trabajo de bp_fj_componer y de bp_fj_componer_ops (franjas de hasta filas filas de w columnas). */
static size_t bp_fj_op_floats(const bp_fj_op *o);
static size_t bp_fj_rec_floats(const bp_fj_rec *R, int w, int filas) {
    size_t m = 0;
    for (int i = 0; i < R->nops; i++) {
        size_t n = bp_fj_op_floats(&R->ops[i]);
        if (n > m) m = n;
    }
    for (int i = 0; i < R->nlum; i++) {
        size_t n = R->lums[i].has_mask_op ? bp_fj_op_floats(&R->lums[i].mask) : 0u;
        if (n > m) m = n;
    }
    return m + (R->nlum > 0 ? (size_t)w * (size_t)filas * 5u : 0u);
}
static size_t bp_fj_op_floats(const bp_fj_op *o) {
    if (!o->sobre) return 0;
    const bp_fj_sobre *b = o->sobre;
    return (size_t)(b->w * b->s) * (size_t)b->s * (b->no_aislado ? 8u : 4u) + bp_fj_rec_floats(&b->R, b->w * b->s, b->s);
}

/* Las filas [y0, y1) de dst de una composición sobremuestreada: para cada una, sus s filas de muestras (a cero, las
 * composiciones de su contenido y el recorte a la /BBox) y la media de cada s × s, que es lo que se compone. Un grupo no
 * aislado empieza con el fondo de cada píxel en sus muestras y al acabar se le quita, con el alfa del mismo contenido
 * aislado, como en bp_grupo_pintar; donde el fondo es transparente da lo mismo que aislado. */
static void bp_fj_componer_sobre(bp_surface *dst, const bp_fj_op *o, const float *lum, float *mem, int y0, int y1) {
    const bp_fj_sobre *b = o->sobre;
    const int s = b->s, ws = b->w * s;
    const size_t fila = (size_t)ws * 4u;
    if (y0 < b->y0) y0 = b->y0;
    if (y1 > b->y0 + b->h) y1 = b->y0 + b->h;
    for (int y = y0; y < y1; y++) {
        const int ys = (y - b->y0) * s;
        int x0 = 0, x1 = ws;
        bp_recorte_columnas(&b->recorte, ys, ys + s, &x0, &x1);
        x0 /= s;
        x1 = (x1 + s - 1) / s;
        if (x0 >= x1) continue;
        const float *fondo = dst->rgba + ((size_t)y * (size_t)dst->w + (size_t)b->x0) * 4u;
        bool con_fondo = false;
        for (int x = x0; b->no_aislado && !con_fondo && x < x1; x++) con_fondo = fondo[(size_t)x * 4u + 3u] > 0.0f;
        const size_t bytes = (size_t)((x1 - x0) * s) * 4u * sizeof(float);
        float *resto = mem + fila * (size_t)s * (b->no_aislado ? 2u : 1u);
        bp_surface t = {ws, b->h * s, (float *)bp_fj_virtual(mem, ys, ws, 16u), false, NULL, (float)s};
        if (con_fondo) {
            float *solo = mem + fila * (size_t)s; /* el contenido aislado */
            for (int j = 0; j < s; j++) {
                float *g = mem + (size_t)j * fila;
                for (int x = x0 * s; x < x1 * s; x++) memcpy(g + (size_t)x * 4u, fondo + (size_t)(x / s) * 4u, 4u * sizeof(float));
                memset(solo + (size_t)j * fila + (size_t)(x0 * s) * 4u, 0, bytes);
            }
            bp_surface ts = t;
            ts.rgba = (float *)bp_fj_virtual(solo, ys, ws, 16u);
            bp_fj_componer_ops(&b->R, &t, resto, ys, ys + s);
            bp_fj_componer_ops(&b->R, &ts, resto, ys, ys + s);
            for (int j = 0; j < s; j++) {
                for (int x = x0 * s; x < x1 * s; x++) {
                    const size_t i = (size_t)j * fila + (size_t)x * 4u;
                    bp_grupo_quitar_fondo_px(mem + i, fondo + (size_t)(x / s) * 4u, solo[i + 3u]);
                }
            }
        } else {
            for (int j = 0; j < s; j++) memset(mem + (size_t)j * fila + (size_t)(x0 * s) * 4u, 0, bytes);
            bp_fj_componer_ops(&b->R, &t, resto, ys, ys + s);
        }
        bp_recorte_filas(&t, &b->recorte, x0 * s, x1 * s, ys, ys + s);
        bp_componer_media(dst, mem, ws, s, b->x0, y, x0, x1, lum, o->alpha, o->bm);
    }
}

static void bp_fj_componer(bp_surface *dst, const bp_fj_op *o, const float *lum, float *mem, int y0, int y1) {
    if (o->sobre) bp_fj_componer_sobre(dst, o, lum, mem, y0, y1);
    else if (o->ident) bp_fijo_comp_surf_filas(dst, &o->tex, lum, o->alpha, o->bm, y0, y1);
    else bp_fijo_comp_affine_filas(dst, &o->tex, o->s2d, lum, o->alpha, o->bm, y0, y1);
}

/* Luminancia (o alfa) de los píxeles [i0, i1) de la superficie mrgba de la máscara grabada L, en lv, con los mismos
 * bucles que bp_render_smask_lum en cada una de sus ramas. */
static void bp_fj_lum_tramo(const bp_fj_lum *L, const float *mrgba, float *lv, size_t i0, size_t i1) {
    const bool alineada = L->tipo == 1;
    if (L->is_alpha || !alineada || BP_P6_LUM_SUP) {
        bp_p6_arg pa = {lv, mrgba, NULL, NULL, NULL};
        (L->is_alpha ? bp_p6_k_f_alpha : alineada ? BP_X86_FN(bp_p6_k_f_lum_sup)
         : L->has_bc ? BP_X86_FN(bp_p6_k_f_lum_bc) : BP_X86_FN(bp_p6_k_f_lum))(&pa, i0, i1);
    } else {
        for (size_t i = i0; i < i1; i++) {
            float a = mrgba[i * 4u + 3u];
            float l = BP_LUMF(mrgba[i * 4u + 0u], mrgba[i * 4u + 1u], mrgba[i * 4u + 2u]) * a;
            lv[i] = bp_clampf(l, 0.0f, 1.0f);
        }
    }
    if (!L->has_lut) return;
    bp_p6_arg pa = {lv, NULL, NULL, NULL, L->lut};
    bp_p6_k_lut(&pa, i0, i1);
}

/* La máscara grabada L en las filas [y0, y1) de dst, en las columnas de la composición o (en todas si es de un
 * formulario y o ocupa más de media anchura). En mem: la superficie de la máscara, la luminancia (de la que devuelve la
 * vista con las coordenadas de dst) y la memoria de bp_fj_componer. */
static const float *bp_fj_lum_filas(const bp_fj_lum *L, const bp_fj_op *o, const bp_surface *dst, float *mem, int y0,
                                    int y1) {
    const int cw = dst->w;
    float *lt = mem + (size_t)(y1 - y0) * (size_t)cw * 4u, *resto = lt + (size_t)(y1 - y0) * (size_t)cw;
    float *lv = (float *)bp_fj_virtual(lt, y0, cw, 4u);
    int x0 = o->x0 > 0 ? o->x0 : 0, x1 = o->x1 < cw ? o->x1 : cw, tramos = y1 - y0;
    if (L->tipo == 1) { /* sus sombreados, en una superficie que solo tiene esas columnas */
        const double caja[4] = {0.0, 0.0, (double)o->tex.w, (double)o->tex.h};
        bp_recorte r;
        if (!o->sobre && !o->ident && bp_recorte_de(caja, o->s2d, &r)) {
            /* bp_recorte_columnas llega a medio píxel de cada lado, y un píxel que la caja toca (bp_tex_huella) puede tener el
             * centro a media diagonal: sin esas columnas, la composición leería una máscara sin calcular. */
            for (int k = 0; k < 4; k++) r.d[k] += 0.20710678118654752; /* (√2 − 1) / 2 */
            bp_recorte_columnas(&r, y0, y1, &x0, &x1);
        }
        const int nc = x1 - x0;
        if (nc <= 0) return lv;
        memset(mem, 0, (size_t)tramos * (size_t)nc * 4u * sizeof(float));
        bp_surface mv = {nc, dst->h, (float *)bp_fj_virtual(mem, y0, nc, 16u), false, NULL, dst->muestras};
        for (int k = 0; k < L->nsh; k++) bp_fijo_sh23_filas(L->sh[k], &mv, x0, y0, y1);
        if (L->recortado) {
            r = L->recorte;
            for (int k = 0; k < 4; k++) r.d[k] += r.nx[k] * (double)x0;
            bp_recorte_filas(&mv, &r, 0, nc, y0, y1);
        }
        for (int y = y0; y < y1; y++) {
            bp_fj_lum_tramo(L, mv.rgba + (size_t)y * (size_t)nc * 4u, lv + (size_t)y * (size_t)cw + (size_t)x0, 0,
                            (size_t)nc);
        }
        return lv;
    }
    bp_surface mv = {cw, dst->h, (float *)bp_fj_virtual(mem, y0, cw, 16u), false, NULL, dst->muestras};
    const size_t paso = (size_t)cw;
    size_t n;
    if (x1 - x0 > cw / 2) { /* todas las filas de una vez */
        x0 = 0;
        n = (size_t)tramos * paso;
        tramos = 1;
    } else {
        n = x1 > x0 ? (size_t)(x1 - x0) : 0;
    }
    const size_t ini = (size_t)y0 * paso + (size_t)x0;
    for (int t = 0; t < tramos; t++) {
        float *f = mv.rgba + (ini + (size_t)t * paso) * 4u;
        if (!L->has_bc) {
            memset(f, 0, n * 4u * sizeof(float));
            continue;
        }
        for (size_t i = 0; i < n; i++) {
            f[i * 4u + 0u] = L->bc[0];
            f[i * 4u + 1u] = L->bc[1];
            f[i * 4u + 2u] = L->bc[2];
            f[i * 4u + 3u] = 1.0f;
        }
    }
    if (L->has_mask_op) bp_fj_componer(&mv, &L->mask, NULL, resto, y0, y1);
    for (int t = 0; t < tramos; t++) {
        const size_t i0 = ini + (size_t)t * paso;
        bp_fj_lum_tramo(L, mv.rgba, lv, i0, i0 + n);
    }
    return lv;
}

/* Las composiciones grabadas en R, en su orden, en las filas [y0, y1) de dst, con mem de bp_fj_rec_floats. */
static void bp_fj_componer_ops(const bp_fj_rec *R, bp_surface *dst, float *mem, int y0, int y1) {
    float *resto = R->nlum > 0 ? mem + (size_t)(y1 - y0) * (size_t)dst->w * 5u : mem;
    for (int k = 0; k < R->nops; k++) {
        const bp_fj_op *o = &R->ops[k];
        if (y1 <= o->y0 || y0 >= o->y1) continue;
        const float *lum = o->lum >= 0 ? bp_fj_lum_filas(&R->lums[o->lum], o, dst, mem, y0, y1) : NULL;
        bp_fj_componer(dst, o, lum, resto, y0, y1);
    }
}

static void *bp_fj_tarea(void *arg) {
    bp_fj_tub *tb = *(bp_fj_tub **)arg;
    const bp_fj_rec *R = tb->R;
    int cw = tb->cw, ch = tb->ch;
    size_t fpx = (size_t)cw * BP_FJ_FILAS;
    float *ft = tb->mem + (size_t)__atomic_fetch_add(&tb->tareas, 1, __ATOMIC_RELAXED) * tb->por_tarea;
    for (;;) {
        int b = __atomic_fetch_add(&tb->sig, 1, __ATOMIC_RELAXED);
        if (b >= tb->nb) break;
        int y0 = b * BP_FJ_FILAS;
        int y1 = y0 + BP_FJ_FILAS < ch ? y0 + BP_FJ_FILAS : ch;
        if (tb->dst) {
            bp_fj_componer(tb->dst, &R->ops[0], tb->lum, ft, y0, y1);
            continue;
        }
        size_t i0 = (size_t)y0 * cw, i1 = (size_t)y1 * cw, n = i1 - i0;
        if (tb->u8 && (y1 <= tb->f0 || y0 >= tb->f1)) {
            if (!tb->a_cero) memset(tb->u8 + i0 * 4u, 0, n * 4u);
            continue;
        }
        if (tb->u8) {
            memset(ft, 0, n * 16u); /* el calloc de frgba de K0 */
        } else {
            for (size_t i = 0; i < n; i++) { /* el relleno de fondo de bp_render_page */
                ft[i * 4u + 0u] = tb->bg[0];
                ft[i * 4u + 1u] = tb->bg[1];
                ft[i * 4u + 2u] = tb->bg[2];
                ft[i * 4u + 3u] = tb->bg[3];
            }
        }
        bp_surface fv = {cw, ch, (float *)bp_fj_virtual(ft, y0, cw, 16u), false, NULL, tb->muestras};
        bp_fj_componer_ops(R, &fv, ft + fpx * 4u, y0, y1);
        const float *frgba = fv.rgba;
        if (!tb->u8) {
            tb->conv(frgba, tb->salida, i0, i1); /* bp_conv_worker de K0 */
            continue;
        }
        /* cuantización de la caché (bp_render_form_xobject_ex, will_try_cache) */
        uint8_t *u8 = tb->u8;
        bp_p6_arg pa = {NULL, frgba, NULL, u8, NULL};
        BP_X86_FN(bp_p6_k_u8)(&pa, i0, i1);
    }
    return NULL;
}

/* Franjas en el grupo de V4P, una tesela por tarea. false sin memoria. */
static bool bp_fj_tubo(bp_fj_tub *tb, int num_threads) {
    tb->nb = (tb->ch + BP_FJ_FILAS - 1) / BP_FJ_FILAS;
    int nt = num_threads > BP_FJ_TAREAS ? BP_FJ_TAREAS : num_threads;
    if (nt > tb->nb) nt = tb->nb;
    if (nt < 1) nt = 1;
    tb->por_tarea = (size_t)tb->cw * BP_FJ_FILAS * 4u + bp_fj_rec_floats(tb->R, tb->cw, BP_FJ_FILAS);
    tb->mem = (float *)bp_malloc_grande((size_t)nt * tb->por_tarea * sizeof(float));
    if (!tb->mem) return false;
    bp_fj_tub *tareas[BP_FJ_TAREAS];
    for (int i = 0; i < nt; i++) tareas[i] = tb;
    bp_v4_lanzar(bp_fj_tarea, tareas, sizeof(tareas[0]), nt);
    free(tb->mem);
    return true;
}

/* Página entera por franjas, ya grabada (R, profundidad 0): fondo, composiciones y conversión a la salida, sin
 * superficie float de página. false: no se hizo (K0). */
static bool bp_fj_pagina_franjas(bp_fj_rec *R, int wpx, int hpx, int num_threads, const float bg[4],
                                 uint8_t *rgba_out, bp_fj_conv_fn conv) {
    if (!R->ok) return false;
    bp_fj_tub tb;
    memset(&tb, 0, sizeof(tb));
    tb.R = R;
    tb.cw = wpx;
    tb.ch = hpx;
    memcpy(tb.bg, bg, sizeof(tb.bg));
    tb.salida = rgba_out;
    tb.conv = conv;
    return bp_fj_tubo(&tb, num_threads);
}

/* Las texturas de un objeto (bp_herencia.capa) de formularios sencillos. El mismo formulario suele llegar con varias opacidades
 * y fusiones, y cada una pide las suyas: se apuntan al grabar, con el contenido descomprimido una vez, y se dibujan al acabar.
 * Una detrás de otra: son pequeñas, y repartirlas en hilos hace esperar al que se quede sin núcleo, varios milisegundos si la
 * máquina está ocupada. Su contenido solo tiene trayectos, sombreados y estado gráfico (bp_her_leer), así que ninguna depende
 * de otra, y son las mismas que se dibujarían en el momento. Las grandes se dibujan como siempre. */
#define BP_FJ_APLAZADAS 16
#define BP_FJ_APLAZADA_PX (256u * 256u)
typedef struct bp_fj_textura {
    const bp_val *res;
    uint8_t *datos;    /* el contenido, de la primera que lo pidió (duena) */
    size_t n;
    bool duena;
    int num, recursos, cw, ch, depth;
    float muestras;
    double region[4];
    unsigned objetos;  /* los que pinta, como en bp_her_usa_pagina */
    bp_herencia her;
    float *rgba;       /* el lienzo, hasta que pasa a u8 */
    uint8_t *u8;       /* la textura, ya dibujada */
    double coste;      /* cobrado al apuntarla (bp_her_cobrar) */
    int contexto;      /* bp_form_contexto() entonces */
    int rellenos[BP_HER_CAPAS]; /* con por_capas, las texturas de cada relleno y sombreado, en orden */
    bool por_capas, trazada;
} bp_fj_textura;

/* El orden (desde 1) en R->aplazadas de esa textura, que entra si no está; 0 si hay que dibujarla ya. */
static int bp_fj_aplazar(bp_doc *doc, bp_arena *arena, bp_fj_rec *R, const bp_val *form_stm, const bp_val *form_res, int num,
                         int recursos, int cw, int ch, float muestras, const double region[4], const bp_herencia *her,
                         int depth) {
    const size_t npx = (size_t)cw * (size_t)ch;
    if (num <= 0 || recursos == BP_FORM_AJENOS || npx > BP_FJ_APLAZADA_PX) return 0;
    uint8_t *datos = NULL;
    size_t n = 0;
    for (int i = 0; i < R->naplazadas; i++) {
        const bp_fj_textura *t = &R->aplazadas[i];
        if (t->num != num) continue;
        /* como en bp_form_cache_lookup */
        if (t->cw == cw && t->ch == ch && t->muestras == muestras && (t->recursos == 0 || t->recursos == recursos) &&
            bp_form_misma_region(t->region, region) && t->her.n == her->n &&
            memcmp(t->her.clave, her->clave, (size_t)her->n) == 0) return i + 1;
        datos = t->datos;
        n = t->n;
    }
    if (R->naplazadas >= BP_FJ_APLAZADAS) return 0;
    if (!R->aplazadas) R->aplazadas = (bp_fj_textura *)malloc(BP_FJ_APLAZADAS * sizeof(*R->aplazadas));
    if (!R->aplazadas) return 0;
    const bool duena = !datos;
    if (duena) datos = bp_her_contenido(doc, arena, form_stm, &n);
    if (!datos || n == 0) {
        free(datos);
        return 0;
    }
    const double coste = her->cobrar ? BP_HER_COSTE(0) + BP_HER_COSTE(n) : 0.0;
    if (coste > 0.0) bp_her_cobrar(coste, (double)npx);
    bp_fj_textura *t = &R->aplazadas[R->naplazadas++];
    *t = (bp_fj_textura){.res = form_res, .datos = datos, .n = n, .duena = duena, .num = num,
                         .recursos = memchr(datos, '/', n) ? recursos : 0, .cw = cw, .ch = ch, .depth = depth,
                         .muestras = muestras, .her = *her, .coste = coste, .contexto = bp_form_contexto(),
                         .objetos = bp_fj_objetos(doc, arena, form_stm)};
    memcpy(t->region, region, sizeof(t->region));
    return R->naplazadas;
}

static int bp_fj_aplazada_recursos(const bp_fj_rec *R, int i) { return R->aplazadas[i - 1].recursos; }

static bool bp_fj_mismas(const bp_fj_textura *a, const bp_fj_textura *b) {
    return a->num == b->num && a->cw == b->cw && a->ch == b->ch && a->muestras == b->muestras && a->recursos == b->recursos &&
           bp_form_misma_region(a->region, b->region) && !a->her.cobrar && !b->her.cobrar &&
           a->her.gs.alfa_forma == b->her.gs.alfa_forma && a->her.gs.tk_no == b->her.gs.tk_no;
}

/* c es la textura del objeto de orden k de t, opaca. */
static bool bp_fj_es_capa(const bp_fj_textura *c, const bp_fj_textura *t, int k) {
    return c->her.capa == k + 1 && c->her.gs.fill_alpha == 1.0f && c->her.gs.bm == BP_BM_NORMAL && bp_fj_mismas(c, t);
}

/* Si t lleva todos los objetos y se han pedido también las texturas de cada relleno y sombreado, se compone con ellas. */
static bool bp_fj_por_capas(const bp_fj_rec *R, bp_fj_textura *t) {
    if (t->her.capa >= 0 || !bp_capas_conviene(t->objetos)) return false;
    const int n = bp_capas_cuantas(t->objetos), trazo = bp_capas_trazo(t->objetos);
    for (int k = 0; k < n; k++) {
        if (k == trazo) continue;
        int i = 0;
        while (i < R->naplazadas && !bp_fj_es_capa(&R->aplazadas[i], t, k)) i++;
        if (i == R->naplazadas) return false;
        t->rellenos[k] = i;
    }
    return true;
}

/* Lo mismo que dibuja bp_render_form_xobject_ex cuando la textura no está en la caché: el contenido de t en su lienzo, con
 * el estado her. */
static void bp_fj_textura_dibujar(bp_doc *doc, bp_fj_textura *t, const bp_herencia *her, int num_threads) {
    if (!t->rgba) t->rgba = (float *)bp_calloc_grande((size_t)t->cw * (size_t)t->ch * 4u, sizeof(float));
    if (!t->rgba) return;
    const double bw = t->region[2] - t->region[0], bh = t->region[3] - t->region[1];
    const bp_mat base = {(double)t->cw / bw, 0.0, 0.0, -(double)t->ch / bh,
                         -t->region[0] * (double)t->cw / bw, t->region[3] * (double)t->ch / bh};
    bp_surface s = {t->cw, t->ch, t->rgba, false, NULL, t->muestras};
    bp_arena arena;
    bp_arena_init(&arena, 8192);
    bp_fj_rec *prev = bp_fj_r;
    bp_fj_r = NULL;
    const bp_vt_cajas cajas = bp_vt_aparte(&s);
    if (her->capa > 0 || !bp_capas_dibujar(doc, &arena, t->datos, t->n, t->res, base, her, t->objetos, &s, num_threads,
                                           t->depth + 1)) {
        bp_her_semilla = her;
        bp_exec_content_stream(doc, &arena, t->datos, t->n, t->res, base, &s, num_threads, t->depth + 1);
    }
    bp_vt_volver(&cajas);
    bp_fj_r = prev;
    bp_arena_free(&arena);
}

/* Compone en t los rellenos y sombreados de orden desde a hasta. */
static void bp_fj_textura_rellenar(const bp_fj_rec *R, bp_fj_textura *t, int desde, int hasta, int num_threads) {
    bp_surface s = {t->cw, t->ch, t->rgba, false, NULL, t->muestras};
    for (int k = desde; k < hasta; k++) bp_capas_poner(&s, R->aplazadas[t->rellenos[k]].rgba, &t->her.gs, num_threads);
}

/* Dibuja el trazo de orden k en t y, de paso, en las que se componen por capas y aún no lo tienen. */
static void bp_fj_textura_trazar(bp_doc *doc, bp_fj_rec *R, bp_fj_textura *t, int k, int num_threads) {
    bp_herencia una;
    bp_capas_una(&una, &t->her, k, true);
    bp_capas_trazos otros = {.n = 0};
    for (int i = 0; i < R->naplazadas; i++) {
        const bp_fj_textura *o = &R->aplazadas[i];
        if (o == t || !o->por_capas || o->trazada || !bp_fj_mismas(o, t) || otros.n == BP_CAPAS_OTROS) continue;
        otros.a[otros.n].s = (bp_surface){o->cw, o->ch, o->rgba, false, NULL, o->muestras};
        otros.a[otros.n].alfa = o->her.gs.stroke_alpha;
        otros.a[otros.n++].bm = o->her.gs.bm;
    }
    una.otros = &otros;
    bp_fj_textura_dibujar(doc, t, &una, num_threads);
    t->trazada = true;
    if (!otros.hecho) return;
    for (int i = 0, m = 0; i < R->naplazadas && m < otros.n; i++) {
        if (R->aplazadas[i].rgba != otros.a[m].s.rgba) continue;
        R->aplazadas[i].trazada = true;
        m++;
    }
}

/* Los lienzos de todas: primero los rellenos y sombreados sueltos; después, los trazos, cada uno en todas las que lo llevan,
 * que ya tienen debajo lo anterior. */
static void bp_fj_lienzos(bp_doc *doc, bp_fj_rec *R, int num_threads) {
    const int n = R->naplazadas;
    bp_fj_textura *const T = R->aplazadas;
    for (int i = 0; i < n; i++) {
        T[i].por_capas = bp_fj_por_capas(R, &T[i]);
        if (T[i].her.capa > 0 && !(T[i].objetos >> (T[i].her.capa - 1) & 1u)) {
            bp_fj_textura_dibujar(doc, &T[i], &T[i].her, num_threads);
        }
    }
    for (int i = 0; i < n; i++) {
        bp_fj_textura *t = &T[i];
        if (!t->por_capas) continue;
        const int capas = bp_capas_cuantas(t->objetos), trazo = bp_capas_trazo(t->objetos);
        for (int k = 0; k < capas; k++) t->por_capas = t->por_capas && (k == trazo || T[t->rellenos[k]].rgba);
        if (t->por_capas) t->rgba = (float *)bp_calloc_grande((size_t)t->cw * (size_t)t->ch * 4u, sizeof(float));
        t->por_capas = t->por_capas && t->rgba;
        if (t->por_capas) bp_fj_textura_rellenar(R, t, 0, trazo, num_threads);
    }
    for (int i = 0; i < n; i++) {
        if (T[i].her.capa > 0 && !T[i].rgba) bp_fj_textura_trazar(doc, R, &T[i], T[i].her.capa - 1, num_threads);
    }
    for (int i = 0; i < n; i++) {
        bp_fj_textura *t = &T[i];
        if (t->her.capa > 0) continue;
        const int capas = bp_capas_cuantas(t->objetos), trazo = bp_capas_trazo(t->objetos);
        if (!t->por_capas) {
            bp_fj_textura_dibujar(doc, t, &t->her, num_threads);
        } else if (trazo < capas) {
            if (!t->trazada) bp_fj_textura_trazar(doc, R, t, trazo, num_threads);
            bp_fj_textura_rellenar(R, t, trazo + 1, capas, num_threads);
        }
    }
    for (int i = 0; i < n; i++) {
        bp_fj_textura *t = &T[i];
        t->u8 = t->rgba ? (uint8_t *)malloc(bp_tex_bytes(t->cw, t->ch)) : NULL;
        if (t->u8) {
            bp_p6_arg pa = {NULL, t->rgba, NULL, t->u8, NULL};
            bp_p6_mapa(BP_X86_FN(bp_p6_k_u8), &pa, (size_t)t->cw * (size_t)t->ch, num_threads);
            if (bp_tex_con_piramide(t->cw, t->ch)) bp_tex_piramide(t->u8, t->cw, t->ch);
            bp_tex_marcar(t->u8, t->cw, t->ch, NULL);
        }
    }
    for (int i = 0; i < n; i++) free(T[i].rgba);
}

/* Dibuja lo que se apuntó en R al grabarlo, lo guarda en la caché y se lo da a sus composiciones. */
static void bp_fj_resolver(bp_doc *doc, bp_fj_rec *R, int num_threads) {
    const int n = R->naplazadas;
    bp_form_antes antes = bp_form_empezar();
    bp_fj_lienzos(doc, R, num_threads);
    for (int i = 0; i < n; i++) {
        bp_fj_textura *t = &R->aplazadas[i];
        const size_t bytes = bp_tex_bytes(t->cw, t->ch);
        bool suya = false, usada = false;
        antes.rt = bp_rt_cupo.pintura;
        bp_form_alto = 0; /* son objetos sueltos */
        bp_hc_cierre her = {NULL, (int8_t)(t->coste > 0.0 ? 0 : -1), true};
        if (t->coste > 0.0) {
            const bp_her_pago p = {t->num, t->recursos, t->cw, t->ch, t->contexto, t->muestras, {t->region[0], t->region[1], t->region[2], t->region[3]},
                                   bp_hc_resumen(t->her.clave, t->her.n), 0, 0, 0, 0};
            her.lista = bp_hc_suelta(p, t->coste);
            her.guardar = her.lista != NULL;
        }
        uint8_t *u8 = t->u8 ? bp_form_cache_insert(doc, t->num, t->recursos, t->cw, t->ch, t->muestras, t->region, t->her.clave,
                                                   t->her.n, antes, t->u8, false, 0, &her, &suya)
                            : NULL;
        if (u8 && !suya) {
            const bp_form_cuenta c = bp_form_cuenta_abrir();
            bp_form_apuntar(doc, u8, &c);
        }
        bp_hc_tirar(&her);
        for (int k = 0; k < R->nops; k++) {
            bp_fj_op *o = &R->ops[k];
            if (o->aplazada != i + 1) continue;
            o->aplazada = 0;
            uint8_t *p = u8;
            if (usada && suya) { /* cada composición libera la suya */
                p = (uint8_t *)malloc(bytes);
                if (p) memcpy(p, u8, bytes);
            } else if (usada && u8) {
                p = bp_form_cache_lookup(doc, t->num, t->recursos, t->cw, t->ch, t->muestras, t->region, t->her.clave,
                                         t->her.n, false, NULL);
            }
            usada = true;
            o->tex.rgba8_direct = p;
            o->own_u8 = suya && p;
            int pinta[4], solo[4] = {0, 0, 0, 0};
            if (p && !o->poco && !o->ident && bp_tex_caja(p, t->cw, t->ch, pinta)) { /* hasta ahora no estaban sus píxeles */
                if (pinta[0] < pinta[2]) bp_textura_caja(o->s2d, pinta, R->ancho, R->alto, solo);
                bp_fj_op_solo(o, solo);
            }
            R->propias += bp_fj_op_propias(o);
            if (!p || R->propias > BP_FJ_PROPIAS_MAX) R->ok = false;
        }
        if (!usada && suya) free(u8);
        else if (!usada && u8) bp_form_cache_soltar(doc, u8);
    }
    for (int i = 0; i < n; i++) {
        if (R->aplazadas[i].duena) free(R->aplazadas[i].datos);
    }
    free(R->aplazadas);
    R->aplazadas = NULL;
    R->naplazadas = 0;
}

/* Textura u8 premultiplicada (la que K0 metería en la caché) o NULL para seguir por K0. */
static uint8_t *bp_fj_franjas(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res,
                              bp_mat f_base, int cw, int ch, float muestras, int num_threads, int depth, int pintada[4], bool *poco) {
    size_t flen = 0;
    uint8_t *fdata = bp_her_contenido(doc, arena, form_stm, &flen);
    if (!fdata || flen == 0 || !bp_fj_solo_ops(doc, arena, fdata, flen, form_res, false)) {
        if (fdata && form_stm->u.stream.obj_num > 0) { /* lo va a pedir quien lo dibuje de la otra manera */
            bp_her_soltar();
            bp_her_abierto.doc = doc;
            bp_her_abierto.num = form_stm->u.stream.obj_num;
            bp_her_abierto.d = fdata;
            bp_her_abierto.n = flen;
        } else {
            free(fdata);
        }
        return NULL;
    }
    if (bp_her_semilla && bp_her_semilla->cobrar) bp_her_cobrar(BP_HER_COSTE(0) + BP_HER_COSTE(flen), (double)cw * ch);
    const int64_t rt_antes = bp_rt_cupo.pintura;
    bp_fj_rec R;
    memset(&R, 0, sizeof(R));
    R.depth = depth;
    R.ok = true;
    R.ancho = cw;
    R.alto = ch;
    R.aplaza = true;
    bp_fj_rec *prev = bp_fj_r;
    bp_fj_r = &R;
    __atomic_add_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    bp_surface fs = {cw, ch, bp_fj_nada, false, NULL, muestras};
    const bp_vt_cajas cajas = bp_vt_aparte(&fs);
    bp_exec_content_stream(doc, arena, fdata, flen, form_res, f_base, &fs, num_threads, depth);
    bp_vt_volver(&cajas);
    bp_fj_r = prev;
    __atomic_sub_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    bp_fj_resolver(doc, &R, num_threads);
    free(fdata);
    /* Lo que puede no ser transparente: la caja de lo que pinta cada uno, si se sabe de todos. */
    int caja[4] = {cw, ch, 0, 0};
    bool sabe = !bp_tex_con_piramide(cw, ch);
    for (int k = 0; k < R.nops && sabe; k++) {
        const bp_fj_op *o = &R.ops[k];
        sabe = o->poco;
        if (o->y0 >= o->y1 || o->px0 >= o->px1) continue;
        caja[0] = o->px0 < caja[0] ? o->px0 : caja[0];
        caja[1] = o->y0 < caja[1] ? o->y0 : caja[1];
        caja[2] = o->px1 > caja[2] ? o->px1 : caja[2];
        caja[3] = o->y1 > caja[3] ? o->y1 : caja[3];
    }
    uint8_t *u8 = !R.ok ? NULL : (uint8_t *)(sabe ? calloc(bp_tex_bytes(cw, ch), 1) : malloc(bp_tex_bytes(cw, ch)));
    if (u8) {
        bp_fj_tub tb;
        memset(&tb, 0, sizeof(tb));
        tb.R = &R;
        tb.cw = cw;
        tb.ch = ch;
        tb.u8 = u8;
        tb.a_cero = sabe;
        tb.f0 = sabe ? caja[1] : 0;
        tb.f1 = sabe ? caja[3] : ch;
        tb.muestras = muestras;
        *poco = sabe;
        memcpy(pintada, caja, sizeof(caja));
        if (!bp_fj_tubo(&tb, num_threads)) {
            free(u8);
            u8 = NULL;
            *poco = false;
        } else {
            if (bp_tex_con_piramide(cw, ch)) bp_tex_piramide(u8, cw, ch);
            bp_tex_marcar(u8, cw, ch, sabe ? caja : NULL);
        }
    }
    /* Las fichas de máscara ya las liberó el operador Do (free(lum)). */
    bp_fj_rec_liberar(doc, &R);
    if (!u8) bp_rt_cupo.pintura = rt_antes; /* se vuelve a dibujar */
    return u8;
}

/* Si los recursos res tienen un estado gráfico con máscara suave o con un modo de fusión que no es Normal. */
static bool bp_fj_fusiona(bp_doc *doc, bp_arena *arena, const bp_val *res) {
    const bp_val *gd = res && res->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, res, "ExtGState") : NULL;
    if (!gd || gd->type != BP_VAL_DICT) return false;
    for (int i = 0; i < gd->u.dict.len && i < 256; i++) {
        const bp_val *g = bp_resolve(doc, arena, gd->u.dict.kvs[i].val);
        if (!g || g->type != BP_VAL_DICT) continue;
        const bp_val *sm = bp_dict_get_resolved(doc, arena, g, "SMask"), *bm = bp_dict_get_resolved(doc, arena, g, "BM");
        if (sm && sm->type == BP_VAL_DICT) return true;
        if (bm && !bp_val_is_name(bm, "Normal") && !bp_val_is_name(bm, "Compatible")) return true;
    }
    return false;
}

static void *bp_grupo_tabla(bp_doc *doc, void **tabla, int *n, size_t tam);
static bp_val *bp_grupo_dic(bp_doc *doc, bp_arena *arena, const bp_val *fdict);

/* ¿Es el contenido del formulario lo que sobremuestrea bp_fj_sobremuestrear: varios Do de formularios, con fusiones? */
static bool bp_fj_compone(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res) {
    if (form_stm->u.stream.data_len > 4096u) return false;
    /* Se pregunta en cada Do: que el contenido no dibuja nada con otro se recuerda por objeto (bit 5 de grupo_hojas). */
    const int num = form_stm->u.stream.obj_num;
    uint8_t *memo = num > 0 ? (uint8_t *)bp_grupo_tabla(doc, &doc->grupo_hojas, &doc->grupo_hojas_n, 1) : NULL;
    if (memo && num >= doc->grupo_hojas_n) memo = NULL;
    if (memo && (__atomic_load_n(&memo[num], __ATOMIC_RELAXED) & 32u)) return false;
    if (!bp_fj_fusiona(doc, arena, form_res)) return false;
    const int64_t leido = __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED);
    size_t n = 0;
    uint8_t *datos = bp_decode_contenido(doc, arena, form_stm, &n);
    const bool si = datos && n > 0 && bp_fj_solo_ops(doc, arena, datos, n, form_res, false) >= 2;
    bool hay_do = !datos;
    for (size_t i = 0; !hay_do && i + 1 < n; i++) hay_do = datos[i] == 'D' && datos[i + 1] == 'o';
    if (memo && !hay_do && !bp_dec_dudar(doc)) {
        __atomic_fetch_or(&memo[num], 32u, __ATOMIC_RELAXED);
        bp_mg_libro.una_vez += __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED) - leido;
    }
    free(datos);
    return si;
}

/* Los presupuestos de la página y del documento (grupos, máscaras anidadas, guiones, relleno y trazo, texto, imágenes en
 * línea, patrones, herencia) se cobran por píxel. bp_fj_sencillo dice si un formulario se dibuja sin gastar de ninguno, a
 * cualquier tamaño: él y los que pinta por dentro solo tienen trayectos sin guiones, colores, sombreados y, en un grupo que
 * no necesita el fondo, otros formularios así con opacidad, fusión y máscara suave, que no hereden color ni trazo.
 *
 * Se pregunta al ir a grabar una copia, que se va a dibujar. De cada formulario se guarda una ficha con lo que dice su
 * contenido y a cuáles llama; se lee una vez por documento, sin apuntarlo a la página, y no depende de quién lo llama. Con
 * más de BP_FJ_OBJETOS formularios o texturas o de BP_FJ_LEER bytes entre todos, no es sencillo. Así la respuesta es siempre la
 * misma, y leer cuesta poco al lado de dibujar.
 *
 * Lo que se guarda tiene que ser lo que el fichero dice, no lo que esta página pudo leer: que una copia vaya densa no puede
 * depender de lo ya dibujado, gastado o guardado, ni de los hilos, la ventana o la memoria. Por eso la ficha trae ella el
 * formulario, con una cuenta de descompresión propia de BP_FJ_GASTO bytes para sus object streams y sin lo que el documento
 * recuerda (bp_leer_propia): no gasta ni mira lo de la página, y si no le basta lo suyo no es sencilla, en ninguna página. Si
 * mientras se lee falla una reserva, lo leído puede estar a medias: no se guarda, esa copia no va densa y otra vez se leerá. No
 * hay tope que se acumule al dibujar (una ventana pide menos que la página): cada copia mira BP_FJ_OBJETOS fichas como mucho, y
 * cada ficha se lee una vez por documento. */
enum { BP_FJ_OBJETOS = 24, BP_FJ_LEER = 64 * 1024, BP_FJ_GASTO = 128 * 1024 };
typedef struct bp_fj_ficha {
    struct bp_fj_ficha *otra; /* la siguiente de su lista; la primera del todo, que bp_close la busca ahí */
    int num;
    bool sencillo, mascaras; /* mascaras: usa alguna suave */
    int bytes, texturas, n; /* texturas: en cuántas se dibuja, una por objeto si no lleva /Group */
    unsigned usa;           /* lo que él, sin los que pinta, hereda y los objetos que tiene, como en bp_her_leer */
    int hijos[BP_FJ_OBJETOS]; /* los números de objeto de los formularios que pinta y, en negativo, de los de sus máscaras */
} bp_fj_ficha;

static bool bp_fj_hijo(bp_fj_ficha *f, const bp_val *x, bool mascara) {
    if (x->type != BP_VAL_STREAM || x->u.stream.obj_num <= 0) return false;
    const int num = mascara ? -x->u.stream.obj_num : x->u.stream.obj_num;
    for (int i = 0; i < f->n; i++) {
        if (f->hijos[i] == num) return true;
    }
    if (f->n == BP_FJ_OBJETOS) return false;
    f->hijos[f->n++] = num;
    return true;
}

/* Apunta en f lo que pinta `nombre Do` o lo que usa `nombre gs` con los recursos res; false si no es sencillo. */
static bool bp_fj_ficha_recurso(bp_doc *doc, bp_arena *arena, const bp_val *res, const char *nombre, bool gs, bp_fj_ficha *f) {
    const bp_val *d = bp_dict_get_resolved(doc, arena, res, gs ? "ExtGState" : "XObject");
    const bp_val *x = d && d->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, d, nombre) : NULL;
    if (!x) return true; /* no hace nada */
    if (!gs) {
        return x->type == BP_VAL_STREAM &&
               bp_val_is_name(bp_dict_get_resolved(doc, arena, x->u.stream.dict, "Subtype"), "Form") && bp_fj_hijo(f, x, false);
    }
    if (x->type != BP_VAL_DICT) return false;
    for (int k = 0; k < x->u.dict.len; k++) { /* con otra cosa, lo de dentro heredaría */
        static const char *const claves[] = {"Type", "ca", "CA", "BM", "SMask"};
        int c = 0;
        while (c < 5 && strcmp(x->u.dict.kvs[k].key, claves[c]) != 0) c++;
        if (c == 5) return false;
    }
    const bp_val *m = bp_dict_get_resolved(doc, arena, x, "SMask");
    if (!m || m->type != BP_VAL_DICT) return true;
    f->mascaras = true;
    const bp_val *g = bp_dict_get_resolved(doc, arena, m, "G");
    return g && bp_fj_hijo(f, g, true);
}

/* Los operadores de un formulario sencillo. Sin /Group (res es NULL), además, no más objetos que los que tienen una textura
 * cada uno (bp_her_leer): los demás se pintan sobre la página. */
static bool bp_fj_ficha_ops(bp_doc *doc, bp_arena *arena, const uint8_t *d, size_t n, const bp_val *res, bp_fj_ficha *f) {
    bp_op_val ops[BP_MAX_OPS];
    bp_tok_buf tb;
    bp_tok_buf_init(&tb);
    const uint8_t *p = d, *fin = d + n;
    char op[32];
    int n_ops = 0, objetos = 0, hondo = 0;
    uint64_t pila = 0; /* de los q abiertos, un bit cada uno: puesto */
    bool si = true, puesto = false; /* puesto: hay color o trazo que un Do heredaría */
    while (si) {
        p = bp_her_saltar(p, fin, ops, &n_ops);
        const bp_op_val tok = bp_next_token_cr(&p, &fin, NULL, &tb, op);
        if (tok.kind == TOK_NONE) break;
        if (n_ops >= BP_MAX_OPS) si = false;
        else if (tok.kind != TOK_OP) ops[n_ops++] = tok;
        if (!si || tok.kind != TOK_OP) continue;
        const size_t l = strlen(op);
        const uint32_t ultimo = n_ops >= 1 ? ops[n_ops - 1].kind : TOK_NONE;
        switch (l > 3 ? 0 : (uint32_t)(uint8_t)op[0] | (l > 1 ? (uint32_t)(uint8_t)op[1] << 8 : 0) |
                                (l > 2 ? (uint32_t)(uint8_t)op[2] << 16 : 0)) {
        case BP_OP1('q'):
            si = ++hondo <= 64;
            pila = pila << 1 | (puesto ? 1u : 0u);
            break;
        case BP_OP1('Q'):
            if (hondo == 0) break;
            hondo--;
            puesto = pila & 1u;
            pila >>= 1;
            break;
        case BP_OP2('c', 'm'): case BP_OP1('i'): case BP_OP2('r', 'i'): case BP_OP1('m'): case BP_OP1('l'): case BP_OP1('c'):
        case BP_OP1('v'): case BP_OP1('y'): case BP_OP1('h'): case BP_OP2('r', 'e'): case BP_OP1('W'): case BP_OP2('W', '*'):
        case BP_OP1('n'): break;
        case BP_OP1('w'): case BP_OP1('J'): case BP_OP1('j'): case BP_OP1('M'): case BP_OP1('g'): case BP_OP1('G'):
        case BP_OP2('r', 'g'): case BP_OP2('R', 'G'): case BP_OP1('k'): case BP_OP1('K'): case BP_OP2('c', 's'):
        case BP_OP2('C', 'S'): puesto = true; break;
        case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'): case BP_OP1('S'): case BP_OP1('s'): case BP_OP2('s', 'h'):
            objetos++;
            break;
        case BP_OP1('d'): si = n_ops < 2 || ops[n_ops - 2].kind != TOK_ARRAY || ops[n_ops - 2].u.arr.count == 0; break;
        /* con un nombre, es un patrón */
        case BP_OP2('s', 'c'): case BP_OP2('S', 'C'): case BP_OP3('s', 'c', 'n'): case BP_OP3('S', 'C', 'N'):
            si = puesto = ultimo == TOK_NUM;
            break;
        case BP_OP2('g', 's'): case BP_OP2('D', 'o'):
            si = res && ultimo == TOK_NAME && !(puesto && op[0] == 'D') &&
                 bp_fj_ficha_recurso(doc, arena, res, bp_op_name(&tb, &ops[n_ops - 1]), op[0] == 'g', f);
            break;
        default: si = false; break;
        }
        n_ops = 0;
        bp_tok_buf_reset(&tb);
    }
    bp_tok_buf_free(&tb);
    f->texturas = res || objetos == 0 ? 1 : objetos;
    return si && (res || objetos <= BP_HER_CAPAS);
}

static void bp_fj_ficha_leer(bp_doc *doc, bp_arena *arena, const bp_val *stm, bp_fj_ficha *f) {
    const bp_val *dic = stm->u.stream.dict, *res = bp_dict_get_resolved(doc, arena, dic, "Resources");
    const bool grupo = bp_dict_get(dic, "Group") != NULL;
    if (res && res->type != BP_VAL_DICT) return;
    if (grupo && (!res || !bp_grupo_dic(doc, arena, dic))) return; /* sin /Resources son los de quien lo dibuja */
    size_t n = 0;
    uint8_t *d = bp_decode_breve(doc, arena, stm, BP_FJ_LEER, &n);
    if (!d) return;
    f->bytes = (int)n;
    const bp_val nada = {.type = BP_VAL_DICT};
    bp_her_lectura l = {0, 0, true};
    f->usa = bp_her_leer(doc, arena, d, n, &nada, 0, &l);
    f->sencillo = bp_fj_ficha_ops(doc, arena, d, n, grupo ? res : NULL, f) && !bp_grupo_modo(doc, arena, stm, res);
    free(d);
}

/* La ficha del formulario num; NULL si ha faltado memoria (y entonces no se guarda nada). */
static const bp_fj_ficha *bp_fj_ficha_de(bp_doc *doc, int num) {
    if (num <= 0) return NULL;
    void **lista = &doc->fj_fichas[num % 1024], *primera = __atomic_load_n(lista, __ATOMIC_ACQUIRE);
    for (const bp_fj_ficha *f = (const bp_fj_ficha *)primera; f; f = f->otra) {
        if (f->num == num) return f;
    }
    bp_fj_ficha nueva = {.num = num};
    /* Con su cuenta y sin lo que el documento recuerda: lo que salga solo depende del fichero. */
    const unsigned faltas = bp_reserva_faltas();
    bp_cuenta propia = {.dec_pagina = bp_dec_para(doc, BP_FJ_GASTO), .dec_objstm = bp_dec_para(doc, BP_FJ_GASTO)};
    bp_cuenta *const fuera = bp_cuenta_abrir(&propia);
    const bool antes = bp_leer_propia(true);
    bp_arena t; /* lo que se lee para mirarlo no se queda en la memoria de la página */
    bp_arena_init(&t, 4096);
    bp_val ref = {.type = BP_VAL_REF, .u.ref = {num, 0}};
    const bp_val *x = bp_resolve(doc, &t, &ref); /* no el que trajo la página: con su presupuesto gastado puede ser otro */
    if (x && x->type == BP_VAL_STREAM) bp_fj_ficha_leer(doc, &t, x, &nueva);
    const bool a_medias = t.falta;
    bp_arena_free(&t);
    const bool cabe = !bp_dec_agotada(doc) && !bp_propia_falto(); /* la suya, y todo lo que ha pedido */
    bp_leer_propia(antes);
    bp_cuenta_abrir(fuera);
    bp_cuenta_pasar(&propia); /* lo que haya faltado leyéndola, también le falta a la página */
    /* Con una reserva fallada lo leído puede estar a medias: no vale para otra vez. */
    if (a_medias || bp_reserva_faltas() != faltas || propia.sin_pila || propia.dudosa) return NULL;
    if (!cabe) nueva = (bp_fj_ficha){.num = num}; /* no le ha bastado lo suyo: no es sencilla */
    bp_fj_ficha *f = (bp_fj_ficha *)malloc(sizeof(nueva));
    if (!f) return NULL;
    *f = nueva;
    do { /* si otro hilo la ha leído a la vez habrá dos, iguales */
        f->otra = (bp_fj_ficha *)primera;
    } while (!__atomic_compare_exchange_n(lista, &primera, f, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return f;
}

/* Los objetos de un formulario, como en bp_her_usa_pagina(...) >> 16. En una textura densa los dice su ficha, sin gastar de
 * lo que la página puede leer y aunque ya no pueda más: sin ellos se pintaría uno a uno, y eso se cobra por píxel
 * (bp_form_por_objetos). */
static unsigned bp_fj_objetos(bp_doc *doc, bp_arena *arena, const bp_val *stm) {
    const bp_fj_ficha *f = bp_fj_en_densa ? bp_fj_ficha_de(doc, stm->u.stream.obj_num) : NULL;
    return f && f->sencillo ? f->usa >> 16 : bp_her_usa_pagina(doc, arena, stm) >> 16;
}

/* En *usa, lo que hereda entre él y los que pinta. */
static bool bp_fj_sencillo(bp_doc *doc, const bp_val *stm, unsigned *usa) {
    int cola[BP_FJ_OBJETOS] = {stm->u.stream.obj_num}, n = 1, bytes = 0, texturas = 0; /* en negativo, dentro de una máscara */
    for (int i = 0; i < n; i++) {
        const bool mascara = cola[i] < 0;
        const bp_fj_ficha *f = bp_fj_ficha_de(doc, abs(cola[i]));
        if (!f || !f->sencillo || (mascara && f->mascaras) || (bytes += f->bytes) > BP_FJ_LEER ||
            (texturas += i ? f->texturas : 0) > BP_FJ_OBJETOS) return false;
        *usa |= f->usa & BP_HER_TODO;
        for (int k = 0; k < f->n; k++) {
            const int h = mascara ? -abs(f->hijos[k]) : f->hijos[k];
            int j = 0;
            while (j < n && cola[j] != h) j++;
            if (j < n) continue;
            if (n == BP_FJ_OBJETOS) return false;
            cola[n++] = h;
        }
    }
    return true;
}

static _Thread_local const struct bp_patron_en_curso *bp_patron_pila; /* kripta_patron_mosaico.inc */
#include "contenido/kripta_formulario_momentos.inc"

/* Desde bp_render_form_xobject_ex, un formulario colocado sobre la página. Si su contenido son al menos dos Do de
 * formularios (y q Q cm gs) con fusiones, se graba en o (con alfa y modo de fusión por poner) para componerlo a
 * BP_FORM_SOBRE muestras por píxel; caja es su /BBox, px, los píxeles a los que llega, y entera, a los que llegaría en la página
 * entera, que es con lo que se decide: también se graban los hijos que solo se ven en ella. Con no_aislado, es un grupo de
 * transparencia que se funde con lo que tiene debajo. false, sin nada en o: el
 * contenido es otro, no cabe en los topes, o algún hijo no lleva un texel por muestra. */
static bool bp_fj_sobremuestrear(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res,
                                 bp_mat form_ctm, const double caja[4], const int px[4], const int entera[4], bool no_aislado, int num_threads,
                                 int depth, bp_fj_op *o) {
    const int w = px[2] - px[0], h = px[3] - px[1];
    if (w <= 0 || h <= 0 || depth + 1 >= 48 || form_stm->u.stream.data_len > 4096u ||
        !(doc->mem_budget_bytes == 0 || doc->mem_budget_bytes >= 192u * 1024u * 1024u)) return false;
    const int s = BP_FORM_SOBRE, ew = entera[2] - entera[0], eh = entera[3] - entera[1];
    const double muestras = (double)ew * s * eh * s, resto = BP_FORM_SOBRE_PAGINA - bp_form_trabajo - muestras;
    if (!(resto > 0.0) || !bp_fj_fusiona(doc, arena, form_res)) return false;
    const int64_t leido = __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED);
    size_t flen = 0;
    uint8_t *fdata = bp_her_contenido(doc, arena, form_stm, &flen);
    bp_fj_sobre *b = NULL;
    const int copias = fdata && flen > 0 ? bp_fj_solo_ops(doc, arena, fdata, flen, form_res, false) : 0;
    if (copias >= 2) b = (bp_fj_sobre *)calloc(1, sizeof(*b));
    if (!b) {
        bp_mg_libro.una_vez += __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED) - leido;
        free(fdata);
        return false;
    }
    bp_mg_libro.mal = true; /* salga bien o no, la próxima vez no se hace */
    b->s = s;
    b->x0 = px[0];
    b->y0 = px[1];
    b->w = w;
    b->h = h;
    b->no_aislado = no_aislado;
    b->R.depth = depth + 1;
    b->R.area_max = resto;
    for (int i = 0; i < 4; i++) b->R.todo[i] = (double)(entera[i] - px[i & 1]) * s;
    b->R.lado = (ew > eh ? ew : eh) * s;
    b->R.ancho = w * s;
    b->R.alto = h * s;
    /* dentro de una máscara, de un glifo Type3 o de la celda de un patrón, todo gasta */
    b->R.densas = copias <= BP_FORM_DENSOS && bp_smask_n == 0 && bp_t3_nivel == 0 && !bp_patron_pila;
    b->R.aplaza = true;
    const bp_mat m = {form_ctm.a * s, form_ctm.b * s, form_ctm.c * s, form_ctm.d * s,
                      (form_ctm.e - px[0]) * s, (form_ctm.f - px[1]) * s};
    b->R.ok = bp_recorte_de(caja, m, &b->recorte);
    const int64_t rt_antes = bp_rt_cupo.pintura;
    bp_fj_rec *prev = bp_fj_r;
    bp_fj_r = &b->R;
    __atomic_add_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    bp_surface fs = {w * s, h * s, bp_fj_nada, false, NULL, (float)s};
    const bp_vt_cajas cajas = bp_vt_aparte(NULL);
    if (b->R.ok) bp_exec_content_stream(doc, arena, fdata, flen, form_res, m, &fs, num_threads, depth + 1);
    bp_vt_volver(&cajas);
    bp_fj_r = prev;
    __atomic_sub_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    bp_fj_resolver(doc, &b->R, num_threads);
    free(fdata);
    bp_form_trabajo += b->R.area; /* también si no vale: los hijos ya se han dibujado */
    if (!b->R.ok) {
        bp_rt_cupo.pintura = rt_antes; /* se vuelve a dibujar */
        bp_fj_rec_liberar(doc, &b->R);
        free(b);
        return false;
    }
    bp_form_marcar_directo(form_stm->u.stream.obj_num);
    bp_form_trabajo += muestras;
    memset(o, 0, sizeof(*o));
    o->sobre = b;
    o->lum = -1;
    o->x0 = px[0];
    o->y0 = px[1];
    o->x1 = px[2];
    o->y1 = px[3];
    return true;
}

/* Compone o sobre surf, por franjas (sin memoria, no se pinta, como cualquier formulario). */
static void bp_fj_op_pintar(bp_surface *surf, bp_fj_op *o, const float *lum, int num_threads) {
    bp_fj_rec R;
    memset(&R, 0, sizeof(R));
    R.ops = o;
    R.nops = 1;
    bp_fj_tub tb;
    memset(&tb, 0, sizeof(tb));
    tb.R = &R;
    tb.cw = surf->w;
    tb.ch = surf->h;
    tb.dst = surf;
    tb.lum = lum;
    bp_fj_tubo(&tb, num_threads);
}

/* bp_fj_sobremuestrear del formulario que en surf, sin sobremuestrear, ocupa sx0..sy1, y su composición. */
static bool bp_form_sobre_pagina(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res, bp_mat form_ctm,
                                 const double caja[4], double sx0, double sy0, double sx1, double sy1,
                                 const bp_herencia *her, bool no_aislado, const float *smask_lum, const uint8_t *clip_mask,
                                 float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads, int depth) {
    const int px[4] = {(int)floor(bp_clampd(sx0, 0.0, surf->w)), (int)floor(bp_clampd(sy0, 0.0, surf->h)),
                       (int)ceil(bp_clampd(sx1, 0.0, surf->w)), (int)ceil(bp_clampd(sy1, 0.0, surf->h))};
    int e[4];
    bp_vt_entera(surf, e);
    const double ex = (double)e[0] + e[2], ey = (double)e[1] + e[3];
    const int entera[4] = {(int)floor(bp_clampd(sx0, e[0], ex)), (int)floor(bp_clampd(sy0, e[1], ey)),
                           (int)ceil(bp_clampd(sx1, e[0], ex)), (int)ceil(bp_clampd(sy1, e[1], ey))};
    bp_fj_op o;
    bp_her_semilla = her;
    const bool hecho = bp_fj_sobremuestrear(doc, arena, form_stm, form_res, form_ctm, caja, px, entera, no_aislado, num_threads,
                                            depth, &o);
    bp_her_semilla = NULL;
    if (!hecho) return false;
    o.alpha = alpha;
    o.bm = bm;
    if (BP_FJ_GRABA(depth)) {
        bp_fj_op_meter(doc, bp_fj_r, o, smask_lum);
        return true;
    }
    float *lum = clip_mask ? bp_form_lum_caja(smask_lum, clip_mask, surf->w, surf->h, px[0], px[1], px[2], px[3], num_threads)
                           : NULL;
    bp_fj_op_pintar(surf, &o, lum ? lum : smask_lum, num_threads);
    bp_fj_op_liberar(doc, &o);
    free(lum);
    return true;
}
