/* SPDX-License-Identifier: AGPL-3.0-only */
/* Sombreado de función (tipo 1) en Separation, DeviceN, Indexed o Lab (Kripta Studios). /ColorSpace puede ser cualquiera
 * menos Pattern (ISO 32000-1, 8.7.4.3): cada color de la función pasa por el espacio, píxel a píxel. Los de gris, RGB y CMYK
 * van por bp_render_shading_type1, que incluye este fichero y lo llama. */

typedef struct sh1_tintas {
    sh_type1_ctx c; /* solo su geometría, la superficie y el recorte */
    const struct bp_cs_info *cs;
    int comps, n_fn;
    bp_ps_func *fn[BP_CS_ESPECIAL_MAX];
} sh1_tintas;

/* Las filas 2k y 2k + 1. */
static void sh1_tintas_filas(void *arg, int k) {
    const sh1_tintas *t = (const sh1_tintas *)arg;
    const sh_type1_ctx *c = &t->c;
    const bool opaco = c->alpha == 1.0f && c->bm == BP_BM_NORMAL;
    for (int py = 2 * k; py < 2 * k + 2 && py < c->surf->h; py++) {
        if (c->clip_mask && py >= c->clip_h) return;
        const sh1_fila f = sh1_fila_de(c, py);
        double uv4[2][4]; /* los puntos del grupo de cuatro de la página que empieza en g */
        int g = INT_MIN;
        for (int px = 0; px < c->surf->w; px++) {
            const uint8_t m = !c->clip_mask ? 255 : px < c->clip_w ? c->clip_mask[(size_t)py * (size_t)c->clip_w + (size_t)px] : 0;
            if (m == 0) continue;
            double uv[2], comp[BP_CS_ESPECIAL_MAX] = {0.0};
            const int x = px + c->x0;
            if (g != (x & ~3)) sh1_grupo(c, &f, g = x & ~3, uv4);
            uv[0] = uv4[0][x & 3], uv[1] = uv4[1][x & 3];
            sh1_origen(c, x, py + c->y0, &uv[0], &uv[1]);
            if (!sh1_dentro(c, uv[0], uv[1])) continue;
            if (t->n_fn == 1) bp_func_eval(t->fn[0], uv, 2, comp, t->comps);
            else for (int i = 0; i < t->n_fn; i++) bp_func_eval(t->fn[i], uv, 2, &comp[i], 1);
            float rgb[3];
            bp_cs_especial_rgb(t->cs, comp, rgb);
            sh_write_pixel(c->surf, py * c->surf->w + px, rgb[0], rgb[1], rgb[2], m, opaco, c->alpha, c->bm);
        }
    }
}
BP_X86_VERSION(void, sh1_tintas_filas, (void *arg, int k), (arg, k))

/* Los cuatro números de sh /clave en v, ordenados por pares (a, a + paso); false si no están. */
static bool sh1_tintas_cuatro(bp_doc *doc, bp_arena *arena, const bp_val *sh, const char *clave, int paso, double v[4]) {
    int n = 0;
    double *a = read_num_array(doc, arena, bp_dict_get(sh, clave), &n);
    const bool hay = a && n >= 4;
    for (int i = 0; hay && i < 4; i++) {
        const int otro = i ^ paso;
        v[i] = i < otro ? fmin(a[i], a[otro]) : fmax(a[i], a[otro]);
    }
    free(a);
    return hay;
}

/* sh es un diccionario; cs y comps, de bp_cs_especial. Devuelve lo que bp_render_shading_type1. */
static int sh1_tintas_pintar(bp_doc *doc, bp_arena *arena, const bp_val *sh, const struct bp_cs_info *cs, int comps, bp_mat ctm,
                             const uint8_t *clip_mask, int clip_w, int clip_h, float alpha, bp_blend_mode bm,
                             bp_surface *surf, int hilos) {
    sh1_tintas t = {.cs = cs, .comps = comps};
    t.c.surf = surf;
    t.c.clip_mask = clip_mask;
    t.c.clip_w = clip_w > 0 ? clip_w : surf->w;
    t.c.clip_h = clip_h > 0 ? clip_h : surf->h;
    t.c.alpha = bp_clampf(alpha, 0.0f, 1.0f);
    t.c.bm = bm;
    t.c.dom[1] = t.c.dom[3] = 1.0;
    sh1_tintas_cuatro(doc, arena, sh, "Domain", 1, t.c.dom);
    t.c.has_bbox = sh1_tintas_cuatro(doc, arena, sh, "BBox", 2, t.c.bbox);
    t.c.sh_mat = bp_mat_identity();
    bp_val *matriz = bp_dict_get_resolved(doc, arena, sh, "Matrix");
    if (matriz) bp_read_matrix(doc, arena, matriz, &t.c.sh_mat);
    if (!sh1_geometria(&t.c, ctm)) return 0;
    sh1_bordes(&t.c);

    bp_val *f = bp_dict_get_resolved(doc, arena, sh, "Function");
    if (!f) return -1;
    const bool varias = f->type == BP_VAL_ARRAY;
    const int n = varias ? f->u.arr.len : 1;
    bool ok = n >= 1 && n <= comps;
    while (ok && t.n_fn < n) {
        bp_ps_func *fn = bp_func_compile(doc, arena, varias ? f->u.arr.items[t.n_fn] : f);
        if (fn) t.fn[t.n_fn++] = fn;
        ok = fn && (fn->kind == BP_FUNC_IDENTITY || fn->n_in == 2); /* son de dos entradas (8.7.4.5.2) */
    }
    if (ok) sh1_columnas(&t.c);
    if (ok) bp_p_repartir(BP_X86_FN(sh1_tintas_filas), &t, (surf->h + 1) / 2, hilos < 1 || surf->h < 32 ? 1 : hilos < 64 ? hilos : 64);
    free(t.c.columnas);
    for (int i = 0; i < t.n_fn; i++) bp_func_free(t.fn[i]);
    return ok ? 0 : -1;
}
