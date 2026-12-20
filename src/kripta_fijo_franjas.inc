/* SPDX-License-Identifier: AGPL-3.0-only */
/* FRANJAS (Kripta Studios, 2026-12-19; fijo_f1/RESULTADO_FIJO.md): textura de un formulario por franjas.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/bp_render.c lo incluye solo con KRIPTA_FIJO_FRANJAS,
 * antes de «Compact Axis-Aligned Rectangle Batch».
 *
 * K0 dibuja la textura de un formulario cacheable (cw × ch) en una superficie float de cw × ch × 16 bytes, la
 * cuantiza a u8 y la mete en la caché; si el contenido usa una máscara suave, la calcula en otra superficie
 * float de cw × ch × 16 más una luminancia de cw × ch × 4. Son memoria nueva que se toca una vez: fallos de
 * página que con 12 hilos se atienden casi en serie (fijo_f1, sonda TECHO).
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
 * encaja (recorte, ruta ajustada, imagen, máscara de otra ruta, entrada de caché expulsada), se descarta lo
 * grabado y sigue la ruta de K0. Nada mira el fichero: solo la forma del contenido. */
#ifndef BP_FIJO_FRANJAS_INC
#define BP_FIJO_FRANJAS_INC

#ifndef BP_FJ_FILAS
#define BP_FJ_FILAS 16
#endif

static float bp_fj_nada[16];
static bool bp_fj_solo_ops(bp_doc *doc, bp_arena *arena, const uint8_t *d, size_t n, const bp_val *res, bool sombras);
#if defined(KRIPTA_FIJO_SONDA)
#include <time.h>
static double bp_fj_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec * 1e-6;
}
#endif /* superficie de grabación: nadie escribe en ella */

static bool bp_fj_crecer(void **p, int *cap, int n, size_t tam) {
    if (n < *cap) return true;
    int nc = *cap ? *cap * 2 : 16;
    void *q = realloc(*p, (size_t)nc * tam);
    if (!q) return false;
    *p = q;
    *cap = nc;
    return true;
}

static void bp_fj_op_liberar(bp_fj_op *o) {
    if (o->own_f) free(o->tex.rgba);
    if (o->own_u8) free(o->tex.rgba8_direct);
    o->own_f = o->own_u8 = false;
}

static void bp_fj_rec_liberar(bp_fj_rec *R) {
    for (int i = 0; i < R->nops; i++) bp_fj_op_liberar(&R->ops[i]);
    for (int i = 0; i < R->nlum; i++) {
        bp_fj_op_liberar(&R->lums[i].mask);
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

/* Desde bp_render_form_xobject_ex, en lugar de componer (hijo directo del contenido que se graba). */
static void bp_fj_grabar(bp_doc *doc, bp_fj_rec *R, int cw, int ch, float *temp_f32, bool is_premul,
                         uint8_t *cached_u8, bool owns_u8, bool is_identity, bp_mat src_to_dst,
                         const float *eff_lum, float alpha, bp_blend_mode bm, int obj_num) {
    bp_fj_op o;
    memset(&o, 0, sizeof(o));
    o.tex = (bp_surface){cw, ch, temp_f32, is_premul, cached_u8};
    o.own_f = (temp_f32 != NULL);
    o.own_u8 = (cached_u8 != NULL && owns_u8);
    o.ident = is_identity;
    o.s2d = src_to_dst;
    o.alpha = alpha;
    o.bm = bm;
    o.lum = -1;
    if (cached_u8 && !owns_u8) {
        o.c_check = true;
        o.c_obj = obj_num;
    }
    (void)doc;
    if (eff_lum) {
        for (int i = R->nlum - 1; i >= 0; i--) {
            if (R->lums[i].token == (const void *)eff_lum) { o.lum = i; break; }
        }
        if (o.lum < 0) { R->ok = false; R->motivo = 3; } /* luminancia de otra ruta */
    }
    if (R->modo == 1 && (R->nops >= 1 || eff_lum)) { R->ok = false; R->motivo = 4; }
    if (!bp_fj_crecer((void **)&R->ops, &R->cap_ops, R->nops, sizeof(bp_fj_op))) {
        R->ok = false;
        bp_fj_op_liberar(&o);
        return;
    }
    R->ops[R->nops++] = o;
}

/* Desde la rama general de bp_render_smask_lum (nb bandas), en lugar de calcular la luminancia. Devuelve
 * una ficha (memoria propia, que el llamador libera con free como haría con la luminancia). */
static float *bp_fj_mascara(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, bp_fj_rec *R,
                            const bp_val *smask_dict, const bp_val *g_stm, const bp_val *parent_res,
                            bp_mat smask_ctm, const uint8_t *clip_mask, int nb, bool is_alpha, bool has_bc,
                            const float bc_rgb[3], int w, int h, int num_threads, int depth) {
    if (nb != 1 || clip_mask || !bp_fj_crecer((void **)&R->lums, &R->cap_lum, R->nlum, sizeof(bp_fj_lum))) {
        R->ok = false;
        R->motivo = 5;
        return NULL;
    }
    bp_fj_rec R2;
    memset(&R2, 0, sizeof(R2));
    R2.depth = depth + 1;
    R2.ok = true;
    R2.modo = 1;
    bp_fj_rec *prev = bp_fj_r;
    bp_fj_r = &R2;
    __atomic_add_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    size_t bpx = (size_t)w * (size_t)h;
    bp_surface msurf = {w, h, bp_fj_nada, false, NULL};
    bp_render_form_xobject_ex(doc, arena, g_stm, parent_res, smask_ctm,
                              NULL, NULL, 1.0f, BP_BM_NORMAL, &msurf, num_threads, depth + 1,
                              bpx <= 256u * 256u);
    bp_fj_r = prev;
    __atomic_sub_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    if (!R2.ok || R2.nops > 1) {
        R->ok = false;
        R->motivo = 60 + R2.motivo;
        bp_fj_rec_liberar(&R2);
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
        bp_fj_op_liberar(&L->mask);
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
        R->motivo = 9;
        return;
    }
    void *p = bp_fijo_sh23_preparar(doc, arena, sh_dict, ctm, alpha, bm);
    if (!p) {
        R->ok = false;
        R->motivo = 10;
        return;
    }
    R->sh[R->nsh++] = p;
}

/* Desde la rama alineada de bp_render_smask_lum (formulario de la máscara 1:1 con la superficie, sin caché): su
 * contenido (solo q Q cm sh) se graba como sombreados preparados; la luminancia se hará por filas. */
static float *bp_fj_mascara_alineada(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, bp_fj_rec *R,
                                     const bp_val *smask_dict, const uint8_t *fdata, size_t flen,
                                     const bp_val *fres, bp_mat form_ctm, const uint8_t *clip_mask, bool is_alpha,
                                     int w, int h, int num_threads, int depth) {
    if (clip_mask || !fdata || flen == 0 || !bp_fj_solo_ops(doc, arena, fdata, flen, fres, true) ||
        !bp_fj_crecer((void **)&R->lums, &R->cap_lum, R->nlum, sizeof(bp_fj_lum))) {
        R->ok = false;
        R->motivo = 11;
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
    bp_surface msurf = {w, h, bp_fj_nada, false, NULL};
    bp_exec_content_stream(doc, arena, fdata, flen, fres, form_ctm, &msurf, num_threads, depth + 2);
    bp_fj_r = prev;
    __atomic_sub_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    if (!R3.ok || R3.nops || R3.nlum) {
        R->ok = false;
        R->motivo = 120 + R3.motivo;
        bp_fj_rec_liberar(&R3);
        return NULL;
    }
    bp_fj_lum *L = &R->lums[R->nlum];
    memset(L, 0, sizeof(*L));
    L->tipo = 1;
    L->sh = R3.sh;
    L->nsh = R3.nsh;
    R3.sh = NULL;
    R3.nsh = 0;
    bp_fj_rec_liberar(&R3);
    L->is_alpha = is_alpha;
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
 * sh (sombras = true). */
static bool bp_fj_solo_ops(bp_doc *doc, bp_arena *arena, const uint8_t *d, size_t n, const bp_val *res, bool sombras) {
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
            size_t l = p - s0;
            if (l == 0 || l >= sizeof(nombre)) return false;
            memcpy(nombre, d + s0, l);
            nombre[l] = 0;
            continue;
        }
        if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') {
            while (p < n && ((d[p] >= '0' && d[p] <= '9') || d[p] == '+' || d[p] == '-' || d[p] == '.')) p++;
            if (p < n && d[p] > 32 && !strchr("/[]()<>{}%", d[p])) return false;
            continue;
        }
        if (strchr("[]()<>{}", c)) return false;
        s0 = p;
        while (p < n && d[p] > 32 && !strchr("/[]()<>{}%", d[p])) p++;
        size_t l = p - s0;
        if (l == 1 && (d[s0] == 'q' || d[s0] == 'Q')) continue;
        if (l == 2 && d[s0] == 'c' && d[s0 + 1] == 'm') continue;
        if (sombras) {
            if (l == 2 && d[s0] == 's' && d[s0 + 1] == 'h' && nombre[0] && ++n_do <= 64) continue;
            return false;
        }
        if (l == 2 && d[s0] == 'g' && d[s0 + 1] == 's') continue;
        if (l == 2 && d[s0] == 'D' && d[s0 + 1] == 'o') {
            if (!xd || xd->type != BP_VAL_DICT || !nombre[0] || ++n_do > 4096) return false;
            bp_val *xo = bp_dict_get_resolved(doc, arena, xd, nombre);
            if (!xo || xo->type != BP_VAL_STREAM ||
                !bp_val_is_name(bp_dict_get_resolved(doc, arena, xo->u.stream.dict, "Subtype"), "Form")) return false;
            continue;
        }
        return false;
    }
    return n_do > 0;
}

/* ¿Sigue en la caché de formularios la textura leída de ella durante la grabación? */
static bool bp_fj_en_cache(bp_doc *doc, const bp_fj_op *o) {
    if (!o->c_check) return true;
    bool ok = false;
    pthread_mutex_lock(&doc->cache_mu);
    for (int i = 0; i < doc->form_cache_len; i++) {
        bp_form_cache_entry *e = &doc->form_cache[i];
        if (e->obj_num == o->c_obj && e->w == o->tex.w && e->h == o->tex.h && e->rgba == o->tex.rgba8_direct) {
            ok = true;
            break;
        }
    }
    pthread_mutex_unlock(&doc->cache_mu);
    return ok;
}

typedef void (*bp_fj_conv_fn)(const float *src, uint8_t *dst, size_t i0, size_t i1);

typedef struct bp_fj_tub {
    const bp_fj_rec *R;
    int cw, ch, nb, sig; /* sig: siguiente franja (atómico) */
    uint8_t *u8;         /* textura: la cuantización de la caché */
    bool con_mascara;
    int fallo;           /* atómico: alguna tesela sin memoria */
    /* página (u8 == NULL): las filas empiezan con el fondo y acaban en bp_conv_worker sobre la salida */
    float bg[4];
    uint8_t *salida;
    bp_fj_conv_fn conv;
} bp_fj_tub;

/* Superficie de vista completa (cw × ch) cuyas filas [y0, …) viven en la tesela t. */
static inline void *bp_fj_virtual(void *t, int y0, int cw, size_t bpp) {
    return (void *)((uintptr_t)t - (uintptr_t)y0 * (uintptr_t)cw * (uintptr_t)bpp);
}

static void bp_fj_componer(bp_surface *dst, const bp_fj_op *o, const float *lum, int y0, int y1) {
    if (o->ident) bp_fijo_comp_surf_filas(dst, &o->tex, lum, o->alpha, o->bm, y0, y1);
    else bp_fijo_comp_affine_filas(dst, &o->tex, o->s2d, lum, o->alpha, o->bm, y0, y1);
}

static void *bp_fj_tarea(void *arg) {
    bp_fj_tub *tb = *(bp_fj_tub **)arg;
    const bp_fj_rec *R = tb->R;
    int cw = tb->cw, ch = tb->ch;
    size_t fpx = (size_t)cw * BP_FJ_FILAS;
    float *ft = (float *)malloc(fpx * 16u);
    float *mt = tb->con_mascara ? (float *)malloc(fpx * 16u) : NULL;
    float *lt = tb->con_mascara ? (float *)malloc(fpx * 4u) : NULL;
    if (!ft || (tb->con_mascara && (!mt || !lt))) {
        __atomic_store_n(&tb->fallo, 1, __ATOMIC_RELAXED);
        free(ft); free(mt); free(lt);
        return NULL;
    }
    for (;;) {
        int b = __atomic_fetch_add(&tb->sig, 1, __ATOMIC_RELAXED);
        if (b >= tb->nb) break;
        int y0 = b * BP_FJ_FILAS;
        int y1 = y0 + BP_FJ_FILAS < ch ? y0 + BP_FJ_FILAS : ch;
        size_t i0 = (size_t)y0 * cw, i1 = (size_t)y1 * cw, n = i1 - i0;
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
        bp_surface fv = {cw, ch, (float *)bp_fj_virtual(ft, y0, cw, 16u), false, NULL};
        for (int k = 0; k < R->nops; k++) {
            const bp_fj_op *o = &R->ops[k];
            const float *lumv = NULL;
            if (o->lum >= 0) {
                const bp_fj_lum *L = &R->lums[o->lum];
                float *lv = (float *)bp_fj_virtual(lt, y0, cw, 4u);
                if (L->tipo == 1) {
                    /* rama alineada de bp_render_smask_lum: superficie a cero, sus sombreados, luminancia */
                    memset(mt, 0, n * 4u * sizeof(float));
                    bp_surface mv = {cw, ch, (float *)bp_fj_virtual(mt, y0, cw, 16u), false, NULL};
                    for (int k2 = 0; k2 < L->nsh; k2++) bp_fijo_sh23_filas(L->sh[k2], &mv, y0, y1);
                    const float *mrgba = mv.rgba;
#if defined(KRIPTA_P6_FM)
                    if (L->is_alpha ? BP_P6_FM(4) : BP_P6_FM(5)) {
                        bp_p6_arg pa = {lv, mrgba, NULL, NULL, NULL, {0}};
                        (L->is_alpha ? bp_p6_k_f_alpha : bp_p6_k_f_lum_sup)(&pa, i0, i1);
                    } else
#endif
                    if (L->is_alpha) {
                        for (size_t i = i0; i < i1; i++) lv[i] = bp_clampf(mrgba[i * 4u + 3u], 0.0f, 1.0f);
                    } else {
                        for (size_t i = i0; i < i1; i++) {
                            float a = mrgba[i * 4u + 3u];
                            float l = (0.30f * mrgba[i * 4u + 0u] + 0.59f * mrgba[i * 4u + 1u] + 0.11f * mrgba[i * 4u + 2u]) * a;
                            lv[i] = bp_clampf(l, 0.0f, 1.0f);
                        }
                    }
                } else {
                /* rama general de bp_render_smask_lum con nb = 1, solo estas filas */
                if (L->has_bc) {
                    for (size_t i = 0; i < n; i++) {
                        mt[i * 4u + 0u] = L->bc[0];
                        mt[i * 4u + 1u] = L->bc[1];
                        mt[i * 4u + 2u] = L->bc[2];
                        mt[i * 4u + 3u] = 1.0f;
                    }
                } else {
                    memset(mt, 0, n * 4u * sizeof(float));
                }
                bp_surface mv = {cw, ch, (float *)bp_fj_virtual(mt, y0, cw, 16u), false, NULL};
                if (L->has_mask_op) bp_fj_componer(&mv, &L->mask, NULL, y0, y1);
                const float *mrgba = mv.rgba;
#if defined(KRIPTA_P6_FM)
                if (L->is_alpha ? BP_P6_FM(6) : L->has_bc ? BP_P6_FM(7) : BP_P6_FM(8)) {
                    bp_p6_arg pa = {lv, mrgba, NULL, NULL, NULL, {0}};
                    (L->is_alpha ? bp_p6_k_f_alpha : L->has_bc ? bp_p6_k_f_lum_bc : bp_p6_k_f_lum)(&pa, i0, i1);
                } else
#endif
                if (L->is_alpha) {
                    for (size_t i = i0; i < i1; i++) lv[i] = bp_clampf(mrgba[i * 4u + 3u], 0.0f, 1.0f);
                } else if (L->has_bc) {
                    for (size_t i = i0; i < i1; i++) {
                        float l = 0.30f * mrgba[i * 4u + 0u] + 0.59f * mrgba[i * 4u + 1u] + 0.11f * mrgba[i * 4u + 2u];
                        lv[i] = bp_clampf(l, 0.0f, 1.0f);
                    }
                } else {
                    for (size_t i = i0; i < i1; i++) {
                        float a = mrgba[i * 4u + 3u];
                        float l = (0.30f * mrgba[i * 4u + 0u] + 0.59f * mrgba[i * 4u + 1u] + 0.11f * mrgba[i * 4u + 2u]) * a;
                        lv[i] = bp_clampf(l, 0.0f, 1.0f);
                    }
                }
                }
                if (L->has_lut) {
#if defined(KRIPTA_P6_FM)
                    if (BP_P6_FM(9)) {
                        bp_p6_arg pa = {lv, NULL, NULL, NULL, L->lut, {0}};
                        bp_p6_k_lut(&pa, i0, i1);
                    } else
#endif
                    for (size_t i = i0; i < i1; i++) {
                        int idx = (int)(lv[i] * 255.0f + 0.5f);
                        if (idx < 0) idx = 0;
                        if (idx > 255) idx = 255;
                        lv[i] = L->lut[idx];
                    }
                }
                lumv = lv;
            }
            bp_fj_componer(&fv, o, lumv, y0, y1);
        }
        const float *frgba = fv.rgba;
        if (!tb->u8) {
            tb->conv(frgba, tb->salida, i0, i1); /* bp_conv_worker de K0 */
            continue;
        }
        /* cuantización de la caché (bp_render_form_xobject_ex, will_try_cache) */
        uint8_t *u8 = tb->u8;
#if defined(KRIPTA_P6_FM)
        if (BP_P6_FM(1)) {
            bp_p6_arg pa = {NULL, frgba, NULL, u8, NULL, {0}};
            bp_p6_k_u8(&pa, i0, i1);
        } else
#endif
        for (size_t i = i0; i < i1; i++) {
            float a = bp_clampf(frgba[i * 4u + 3u], 0.0f, 1.0f);
            float pr = bp_clampf(frgba[i * 4u + 0u] * a, 0.0f, 1.0f);
            float pg = bp_clampf(frgba[i * 4u + 1u] * a, 0.0f, 1.0f);
            float pb = bp_clampf(frgba[i * 4u + 2u] * a, 0.0f, 1.0f);
            u8[i * 4u + 0u] = (uint8_t)(pr * 255.0f + 0.5f);
            u8[i * 4u + 1u] = (uint8_t)(pg * 255.0f + 0.5f);
            u8[i * 4u + 2u] = (uint8_t)(pb * 255.0f + 0.5f);
            u8[i * 4u + 3u] = (uint8_t)(a  * 255.0f + 0.5f);
        }
    }
    free(ft);
    free(mt);
    free(lt);
    return NULL;
}

/* Comprueba que las texturas leídas de la caché siguen en ella; devuelve si alguna composición lleva máscara. */
static bool bp_fj_verificar(bp_doc *doc, bp_fj_rec *R) {
    bool mask = false;
    for (int i = 0; R->ok && i < R->nops; i++) {
        if (!bp_fj_en_cache(doc, &R->ops[i])) { R->ok = false; R->motivo = 7; }
        if (R->ops[i].lum >= 0) mask = true;
    }
    for (int i = 0; R->ok && i < R->nlum; i++) {
        if (R->lums[i].has_mask_op && !bp_fj_en_cache(doc, &R->lums[i].mask)) { R->ok = false; R->motivo = 8; }
    }
    return mask;
}

/* Franjas en el grupo de V4P, una tesela por hilo. false si no se pudieron hacer todas. */
static bool bp_fj_tubo(bp_fj_tub *tb, int num_threads) {
    tb->nb = (tb->ch + BP_FJ_FILAS - 1) / BP_FJ_FILAS;
    tb->sig = 0;
    int nt = num_threads > 16 ? 16 : num_threads;
    if (nt > tb->nb) nt = tb->nb;
    if (nt < 1) nt = 1;
    bp_fj_tub *tareas[16];
    for (int i = 0; i < nt; i++) tareas[i] = tb;
    bp_v4_lanzar(bp_fj_tarea, tareas, sizeof(tareas[0]), nt);
    /* Una franja solo la toma una tarea con tesela. Si ninguna tuvo memoria, lo intenta este hilo. */
    if (tb->sig < tb->nb) {
        bp_fj_tub *yo = tb;
        bp_fj_tarea(&yo);
    }
    return tb->sig >= tb->nb;
}

/* Página entera por franjas, ya grabada (R, profundidad 0): fondo, composiciones y conversión a la salida, sin
 * superficie float de página. false: no se hizo (K0). */
static bool bp_fj_pagina_franjas(bp_doc *doc, bp_fj_rec *R, int wpx, int hpx, int num_threads, const float bg[4],
                                 uint8_t *rgba_out, bp_fj_conv_fn conv) {
    bool mask = bp_fj_verificar(doc, R);
    if (!R->ok) return false;
    bp_fj_tub tb;
    memset(&tb, 0, sizeof(tb));
    tb.R = R;
    tb.cw = wpx;
    tb.ch = hpx;
    tb.con_mascara = mask;
    memcpy(tb.bg, bg, sizeof(tb.bg));
    tb.salida = rgba_out;
    tb.conv = conv;
    return bp_fj_tubo(&tb, num_threads);
}

/* Textura u8 premultiplicada (la que K0 metería en la caché) o NULL para seguir por K0. */
static uint8_t *bp_fj_franjas(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res,
                              bp_mat f_base, int cw, int ch, int num_threads, int depth) {
#if defined(KRIPTA_FIJO_SONDA)
    double fj_t0 = bp_fj_ms();
#endif
    size_t flen = 0;
    uint8_t *fdata = bp_decode_stream(doc, arena, form_stm, &flen);
    if (!fdata || flen == 0 || !bp_fj_solo_ops(doc, arena, fdata, flen, form_res, false)) {
#if defined(KRIPTA_FIJO_SONDA)
        fprintf(stderr, "FIJO_FJ cw=%d ch=%d depth=%d no_solo_formas flen=%zu: %.*s\n", cw, ch, depth, flen,
                (int)(flen > 160 ? 160 : flen), fdata ? (const char *)fdata : "");
#endif
        free(fdata);
        return NULL;
    }
    bp_fj_rec R;
    memset(&R, 0, sizeof(R));
    R.depth = depth;
    R.ok = true;
    bp_fj_rec *prev = bp_fj_r;
    bp_fj_r = &R;
    __atomic_add_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    bp_surface fs = {cw, ch, bp_fj_nada, false, NULL};
    bp_exec_content_stream(doc, arena, fdata, flen, form_res, f_base, &fs, num_threads, depth);
    bp_fj_r = prev;
    __atomic_sub_fetch(&bp_fj_activos, 1, __ATOMIC_RELAXED);
    free(fdata);
#if defined(KRIPTA_FIJO_SONDA)
    double fj_t1 = bp_fj_ms();
#endif
    bool mask = bp_fj_verificar(doc, &R);
    uint8_t *u8 = R.ok ? (uint8_t *)malloc((size_t)cw * (size_t)ch * 4u) : NULL;
    if (u8) {
        bp_fj_tub tb;
        memset(&tb, 0, sizeof(tb));
        tb.R = &R;
        tb.cw = cw;
        tb.ch = ch;
        tb.u8 = u8;
        tb.con_mascara = mask;
        if (!bp_fj_tubo(&tb, num_threads)) {
            free(u8);
            u8 = NULL;
        }
    }
    /* Las fichas de máscara ya las liberó el operador Do (free(lum)). */
#if defined(KRIPTA_FIJO_SONDA)
    fprintf(stderr, "FIJO_FJ ms=%.4f grab=%.4f tubo=%.4f nt=%d cw=%d ch=%d depth=%d ok=%d nops=%d nlum=%d u8=%d motivo=%d\n",
            bp_fj_ms() - fj_t0, fj_t1 - fj_t0, bp_fj_ms() - fj_t1, num_threads, cw, ch, depth, (int)R.ok, R.nops, R.nlum, u8 != NULL, R.motivo);
#endif
    bp_fj_rec_liberar(&R);
    return u8;
}

#endif /* BP_FIJO_FRANJAS_INC */
