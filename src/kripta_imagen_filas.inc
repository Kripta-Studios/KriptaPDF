/* SPDX-License-Identifier: AGPL-3.0-only */
/* Imágenes alineadas con los ejes, por filas (Kripta Studios, 2026-12-25). bp_stream.c lo incluye.
 *
 * Los mismos dibujos que bp_render_normal_worker, bp_render_masked_worker y la caja con máscara, bit a bit: cada muestra se
 * convierte una vez por fila, y lo que depende solo de la columna o solo de la fila se calcula una vez. Las sumas son en coma
 * flotante, así que van en el orden de esos bucles y con el juego de instrucciones de toda la biblioteca (nada de copias con
 * AVX2, que funde productos y sumas): otro orden cambiaría el redondeo y, con él, algún píxel. */

typedef float bp_v4f __attribute__((vector_size(16)));
typedef double bp_v2d __attribute__((vector_size(16)));

/* El bucle que haría la cuenta: sus sumas no salen agrupadas igual en los tres. */
typedef enum bp_bucle {
    BP_BUCLE_NORMAL,  /* bp_render_normal_worker */
    BP_BUCLE_MASCARA, /* bp_render_masked_worker, sin tabla de muestras */
    BP_BUCLE_TABLA    /* bp_render_masked_worker, con ella */
} bp_bucle;

/* Una coordenada, ya redondeada: fundida con la resta de medio paso, un borde que cae justo en una muestra se iría a la de al
 * lado. */
static inline double bp_fija(double x) {
    BP_FILAS_FIJAR(x);
    return x;
}

/* bp_mat_apply de una matriz sin giro (b y c a cero), en un eje: escala * p + origen, con el único redondeo que le queda en
 * esos bucles, donde lo que no depende de la columna se calcula fuera. */
static inline double bp_eje(double escala, double p, double origen) { return bp_fija(escala * p + origen); }

/* Las muestras [xa, xb) de la fila iy de la imagen, con su máscara: bp_mask_muestra de cada una. */
static void bp_fila_rgba(const bp_mask_worker_args *w, int64_t iy, int64_t xa, int64_t xb, float *restrict o) {
    const bp_image_info *info = w->info;
    const size_t off = (size_t)iy * w->row_bytes;
    const size_t hay = off < w->raw_len ? w->raw_len - off : 0;
    const uint8_t *p = w->raw + (hay ? off : 0);
    const bool lut = info->lut_tipo && info->tinta == info->lut_tinta && info->bpc == 8;
    if (lut && info->lut_tipo == 1 && (size_t)xb <= hay) {
        for (int64_t x = xa; x < xb; x++) memcpy(o + 4 * (x - xa), info->lut + 4u * p[x], 4u * sizeof(float));
    } else if (lut && info->lut_tipo == 3 && (size_t)xb * 3u <= hay) {
        for (int64_t x = xa; x < xb; x++) {
            float *d = o + 4 * (x - xa);
            d[0] = info->lut[p[3 * x]];
            d[1] = info->lut[256 + p[3 * x + 1]];
            d[2] = info->lut[512 + p[3 * x + 2]];
            d[3] = 1.0f;
        }
    } else {
        for (int64_t x = xa; x < xb; x++) {
            float *d = o + 4 * (x - xa);
            bp_mask_sample(w, x, iy, &d[0], &d[1], &d[2], &d[3]);
        }
    }
    const bp_image_mask *m = w->smask;
    if (m && m->raw) {
        const size_t moff = (size_t)iy * m->row_bytes;
        if (m->info.img_w == w->native_w && m->info.img_h == w->native_h && m->info.lut_tipo == 1 && !m->info.lut_tinta &&
            m->info.bpc == 8 && moff < m->raw_len && (size_t)xb <= m->raw_len - moff) {
            const uint8_t *q = m->raw + moff;
            const float *l = m->info.lut + (m->stencil ? 3 : 0);
            for (int64_t x = xa; x < xb; x++) o[4 * (x - xa) + 3] *= bp_clampf(l[4u * q[x]], 0.0f, 1.0f);
        } else {
            for (int64_t x = xa; x < xb; x++) o[4 * (x - xa) + 3] *= bp_smask_alpha(m, w->native_w, w->native_h, x, iy);
        }
    }
    if (w->colorkey) {
        for (int64_t x = xa; x < xb; x++)
            if (bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info, w->colorkey, x, iy)) o[4 * (x - xa) + 3] = 0.0f;
    }
}

/* ==================== Reducidas, de una componente ==================== */

typedef struct bp_paleta_col {
    int64_t x0, x1, paso;
    bool dentro;
} bp_paleta_col;

/* La suma de la caja c, con la tabla lut. ma, si no es NULL, es la máscara (w muestras por fila) y alfa, lo que vale cada
 * una de las suyas. Devuelve cuántas muestras son. El total se fija tras cada una: al desenrollar el bucle, GCC las sumaría antes
 * entre ellas. */
static inline int bp_paleta_caja(const uint8_t *raw, const float *lut, const uint8_t *ma, const float *alfa, int64_t w, int64_t h,
                                 const bp_caja_muestras *c, bp_v4f *suma) {
    bp_v4f s = {0.0f, 0.0f, 0.0f, 0.0f}, l;
    int cnt = 0;
    if (c->paso_x > 1 || c->paso_y > 1) { /* a saltos, como bp_norm_saltos y bp_mask_saltos */
        int fila = 0;
        for (int64_t y = c->y0; y < c->y1; y += c->paso_y, fila++) {
            int col = 0;
            for (int64_t x = c->x0; x < c->x1; x += c->paso_x, col++, cnt++) {
                int64_t ix = x + bp_corrimiento(fila + 2 * col, c->paso_x), iy = y + bp_corrimiento(fila + 3 * col, c->paso_y);
                if (ix >= w) ix = w - 1;
                if (iy >= h) iy = h - 1;
                memcpy(&l, lut + 4u * raw[iy * w + ix], sizeof(l));
                if (ma) BP_MAS4(s, l, alfa[ma[iy * w + ix]]);
                else s += l;
                BP_FILAS_FIJAR(s);
            }
        }
        *suma = s;
        return cnt;
    }
    for (int64_t y = c->y0; y < c->y1; y++) {
        const uint8_t *f = raw + y * w, *m = ma ? ma + y * w : NULL;
        if (m) {
            for (int64_t x = c->x0; x < c->x1; x++, cnt++) {
                memcpy(&l, lut + 4u * f[x], sizeof(l));
                BP_MAS4(s, l, alfa[m[x]]);
                BP_FILAS_FIJAR(s);
            }
        } else {
            for (int64_t x = c->x0; x < c->x1; x++, cnt++) {
                memcpy(&l, lut + 4u * f[x], sizeof(l));
                s += l;
                BP_FILAS_FIJAR(s);
            }
        }
    }
    *suma = s;
    return cnt;
}

/* Los n píxeles RGBA de la fila dy desde dx0 + a. En los modos que no son Normal, con la función de siempre: dentro de otro
 * bucle, el compilador redondearía la mezcla de otra forma. */
static void bp_poner_fila(const bp_mask_worker_args *w, int a, int dy, int n, const float *rgba) {
    bp_surface *s = w->surf;
    const int i = dy * s->w + w->dx0 + a;
    if (w->bm == BP_BM_NORMAL && !s->premul) {
        bp_componer_fila(s->rgba + (size_t)i * 4u, n, rgba, w->alpha);
        return;
    }
    for (int x = 0; x < n; x++, rgba += 4) bp_composite_pixel(s, i + x, rgba[0], rgba[1], rgba[2], rgba[3] * w->alpha, w->bm);
}

/* bp_media como sale en ese bucle: por los recíprocos, que hay que fijar para que el compilador no vuelva a la división. Con
 * máscara, GCC en x86-64 divide el alfa. */
static inline void bp_media_fila(int cnt, bp_v4f s, float *o, bp_bucle bucle) {
    float inv = 1.0f / s[3], a = 1.0f / (float)cnt;
    BP_FILAS_FIJAR(inv);
    if (BP_SUMA4_ORDEN == 2 && bucle != BP_BUCLE_NORMAL) a = s[3] / (float)cnt;
    else a *= s[3];
    s *= inv;
    memcpy(o, &s, sizeof(s));
    o[3] = a;
}

typedef struct bp_paleta_tarea {
    const bp_mask_worker_args *w;
    const bp_paleta_col *cols;
    const uint8_t *ma;
    const float *alfa;
    bp_bucle bucle;
    float *sale;
    int y0, y1;
} bp_paleta_tarea;

static void *bp_paleta_obrero(void *arg) {
    const bp_paleta_tarea *t = (const bp_paleta_tarea *)arg;
    const bp_mask_worker_args *w = t->w;
    const int64_t iw = w->native_w, ih = w->native_h;
    const int n = w->dx1 - w->dx0;
    for (int dy = t->y0; dy < t->y1; dy++) {
        const double v = bp_eje(w->inv_ctm.d, (double)dy + 0.5, w->inv_ctm.f);
        if (v < 0.0 || v > 1.0) continue;
        bp_caja_muestras c = bp_caja_de(0.0, bp_fija((1.0 - v) * (double)ih), w->step_x, w->step_y, iw, ih);
        for (int i = 0; i < n; i++) {
            float *o = t->sale + 4 * (size_t)i;
            o[0] = o[1] = o[2] = o[3] = 0.0f;
            if (!t->cols[i].dentro) continue;
            c.x0 = t->cols[i].x0;
            c.x1 = t->cols[i].x1;
            c.paso_x = t->cols[i].paso;
            bp_v4f s;
            const int cnt = bp_paleta_caja(w->raw, w->info->lut, t->ma, t->alfa, iw, ih, &c, &s);
            if (cnt > 0 && s[3] > 0.0f) bp_media_fila(cnt, s, o, t->bucle);
        }
        bp_poner_fila(w, 0, dy, n, t->sale);
    }
    return NULL;
}

/* La reducción de bp_render_normal_worker y bp_render_masked_worker para una imagen de una componente de 8 bits (paleta,
 * gris o una tinta) con la tabla de bp_lut_muestras, y con una máscara de 8 bits de sus medidas o sin ella. false, sin pintar
 * nada, si la imagen no es de estas. */
static bool bp_paleta_reducida(const bp_mask_worker_args *comun, bp_bucle bucle, int dy0, int dy1, int nt) {
    const bp_image_info *info = comun->info;
    const bp_image_mask *mask = comun->smask;
    const int64_t w = info->img_w, h = info->img_h;
    const int n = comun->dx1 - comun->dx0;
    if (comun->inv_ctm.b != 0.0 || comun->inv_ctm.c != 0.0 || comun->colorkey || comun->fina || n <= 0 || dy1 <= dy0) return false;
    if (info->lut_tipo != 1 || info->tinta != info->lut_tinta || info->bpc != 8 || info->is_mask || w <= 0 || h <= 0) return false;
    if (comun->row_bytes != (size_t)w || (uint64_t)h > comun->raw_len / comun->row_bytes) return false;
    const uint8_t *ma = NULL;
    float alfa[256];
    if (mask && mask->raw) {
        const bp_image_info *mi = &mask->info;
        if (mi->lut_tipo != 1 || mi->lut_tinta || mi->bpc != 8 || mi->img_w != w || mi->img_h != h) return false;
        if (mask->row_bytes != (size_t)w || (uint64_t)h > mask->raw_len / mask->row_bytes) return false;
        ma = mask->raw;
        for (int s = 0; s < 256; s++) alfa[s] = bp_clampf(mi->lut[4 * s + (mask->stencil ? 3 : 0)], 0.0f, 1.0f);
    }
    bp_paleta_col *cols = (bp_paleta_col *)malloc((size_t)n * sizeof(*cols));
    float *sale = (float *)malloc((size_t)nt * (size_t)n * 4u * sizeof(float));
    if (!cols || !sale) {
        free(cols);
        free(sale);
        return false;
    }
    /* Sin giro, u sale solo de la columna y v solo de la fila. */
    for (int i = 0; i < n; i++) {
        const double u = bp_eje(comun->inv_ctm.a, (double)(comun->dx0 + i) + 0.5, comun->inv_ctm.e);
        const bp_caja_muestras c = bp_caja_de(bp_fija(u * (double)w), 0.0, comun->step_x, comun->step_y, w, h);
        cols[i] = (bp_paleta_col){c.x0, c.x1, c.paso_x, !(u < 0.0 || u > 1.0)};
    }
    bp_paleta_tarea ta[32];
    for (int t = 0; t < nt; t++)
        ta[t] = (bp_paleta_tarea){comun, cols, ma, alfa, bucle, sale + (size_t)t * (size_t)n * 4u,
                                  dy0 + (int)((int64_t)(dy1 - dy0) * t / nt), dy0 + (int)((int64_t)(dy1 - dy0) * (t + 1) / nt)};
    bp_tabla_lanzar(bp_paleta_obrero, ta, sizeof(ta[0]), nt);
    free(cols);
    free(sale);
    return true;
}

/* ==================== Ampliadas, o casi a su tamaño ==================== */

typedef struct bp_filas_tarea {
    bp_mask_worker_args w;
    bool cerca;            /* la muestra en la que cae, sin mezclar */
    bp_bucle bucle;
    const int32_t *cols;   /* de cada píxel, su muestra y la siguiente, desde xa */
    const float *tx;
    int64_t xa, xb;        /* las columnas de la imagen que se usan */
    int a, b;              /* los píxeles de dx0 en adelante cuyo centro cae en la imagen */
    float *mem;            /* dos filas de la imagen y una de salida */
} bp_filas_tarea;

static inline int64_t bp_sujetar(int64_t i, int64_t n) { return i < 0 ? 0 : i >= n ? n - 1 : i; }

/* s + p * w, ya redondeado: en un paso si la CPU los funde y en dos si no, como el resto de la biblioteca. Se pide a las
 * claras: con p * w en dos sumas, GCC lo calcula una vez y ya no lo funde. */
static inline __attribute__((always_inline)) bp_v4f bp_mas4(bp_v4f s, bp_v4f p, float w) {
    BP_MAS4(s, p, w);
    BP_FILAS_FIJAR(s);
    return s;
}
static inline __attribute__((always_inline)) bp_v4f bp_por4(bp_v4f p, float w) {
    p *= w;
    BP_FILAS_FIJAR(p);
    return p;
}

/* El bilineal de ese bucle en los cuatro canales a la vez, con las sumas en el orden en que las deja allí el compilador
 * (BP_SUMA4_ORDEN). Con tabla, GCC redondea los productos del alfa antes de sumarlos: los usa también bp_bilineal_pintadas. */
static inline __attribute__((always_inline)) bp_v4f bp_bilineal4(bp_v4f p00, bp_v4f p10, bp_v4f p01, bp_v4f p11, float tx,
                                                                 float ty, bp_bucle bucle) {
    const float w00 = (1.0f - tx) * (1.0f - ty), w10 = tx * (1.0f - ty), w01 = (1.0f - tx) * ty, w11 = tx * ty;
    if (BP_SUMA4_ORDEN < 2) return bp_mas4(bp_mas4(bp_mas4(bp_por4(p00, w00), p10, w10), p01, w01), p11, w11);
    bp_v4f r, a = bp_mas4(bp_por4(p10, w10), p00, w00);
    if (BP_SUMA4_ORDEN == 2) {
        r = a + bp_mas4(bp_por4(p11, w11), p01, w01);
    } else {
        r = bp_mas4(bp_mas4(a, p01, w01), p11, w11);
        if (bucle == BP_BUCLE_MASCARA) {
            const float alfa = r[3];
            r = bp_mas4(bp_mas4(a, p11, w11), p01, w01);
            r[3] = alfa;
        }
    }
    if (bucle == BP_BUCLE_TABLA) {
        float a00 = p00[3] * w00, a10 = p10[3] * w10, a01 = p01[3] * w01, a11 = p11[3] * w11;
        BP_FILAS_FIJAR(a00);
        BP_FILAS_FIJAR(a10);
        BP_FILAS_FIJAR(a01);
        BP_FILAS_FIJAR(a11);
        a00 += a10;
        BP_FILAS_FIJAR(a00);
        if (BP_SUMA4_ORDEN == 2) {
            a01 += a11;
            BP_FILAS_FIJAR(a01);
            r[3] = a00 + a01;
        } else {
            a00 += a01;
            BP_FILAS_FIJAR(a00);
            r[3] = a00 + a11;
        }
    }
    return r;
}

static void *bp_filas_obrero(void *arg) {
    bp_filas_tarea *t = (bp_filas_tarea *)arg;
    const bp_mask_worker_args *w = &t->w;
    const size_t m = (size_t)(t->xb - t->xa) * 4u;
    float *fila[2] = {t->mem, t->mem + m}, *sale = t->mem + 2u * m;
    int64_t cual[2] = {-1, -1};
    const bp_mat inv = w->inv_ctm;
    const int n = t->b - t->a;
    for (int dy = w->y_start; dy < w->y_end; dy++) {
        const double v = bp_eje(inv.d, (double)dy + 0.5, inv.f);
        if (v < 0.0 || v > 1.0) continue;
        const double sy = bp_fija((1.0 - v) * (double)w->native_h);
        const double fy = sy - 0.5;
        const int64_t y0 = (int64_t)floor(t->cerca ? sy : fy);
        const int64_t ys[2] = {bp_sujetar(y0, w->native_h), bp_sujetar(t->cerca ? y0 : y0 + 1, w->native_h)};
        if (cual[0] != ys[0]) {
            if (cual[1] == ys[0]) { /* la de abajo pasa arriba */
                float *f = fila[0];
                fila[0] = fila[1];
                fila[1] = f;
                cual[1] = cual[0];
                cual[0] = ys[0];
            } else {
                bp_fila_rgba(w, ys[0], t->xa, t->xb, fila[0]);
                cual[0] = ys[0];
            }
        }
        const float *arriba = fila[0], *abajo = fila[0];
        if (ys[1] != ys[0]) {
            if (cual[1] != ys[1]) {
                bp_fila_rgba(w, ys[1], t->xa, t->xb, fila[1]);
                cual[1] = ys[1];
            }
            abajo = fila[1];
        }
        const int32_t *c = t->cols + 2 * (size_t)t->a;
        if (t->cerca) {
            for (int i = 0; i < n; i++) memcpy(sale + 4 * (size_t)i, arriba + 4 * (size_t)c[2 * i], 4u * sizeof(float));
        } else {
            const float ty = (float)(fy - (double)y0);
            const float *tx = t->tx + t->a;
            for (int i = 0; i < n; i++) {
                bp_v4f p00, p10, p01, p11;
                memcpy(&p00, arriba + 4 * (size_t)c[2 * i], sizeof(p00));
                memcpy(&p10, arriba + 4 * (size_t)c[2 * i + 1], sizeof(p10));
                memcpy(&p01, abajo + 4 * (size_t)c[2 * i], sizeof(p01));
                memcpy(&p11, abajo + 4 * (size_t)c[2 * i + 1], sizeof(p11));
                const bp_v4f r = bp_bilineal4(p00, p10, p01, p11, tx[i], ty, t->bucle);
                memcpy(sale + 4 * (size_t)i, &r, sizeof(r));
            }
        }
        if (w->fina) {
            for (int i = 0; i < n; i++) {
                float *o = sale + 4 * (size_t)i + 3;
                if (!(*o > 0.0f)) continue;
                *o *= bp_mask_fina(w, bp_eje(inv.a, (double)(w->dx0 + t->a + i) + 0.5, inv.e), v);
            }
        }
        bp_poner_fila(w, t->a, dy, n, sale);
    }
    return NULL;
}

/* bp_render_normal_worker y bp_render_masked_worker para una imagen con los ejes en los de la página: sin reducción, si no hay
 * clave de color que mezclar; con ella, las de bp_paleta_reducida. comun lleva la imagen; filas [dy0, dy1) en nt hilos.
 * bucle: el que la pintaría. false sin pintar nada si no se puede. */
static bool bp_imagen_filas(const bp_mask_worker_args *comun, bp_bucle bucle, int dy0, int dy1, int nt) {
    const bp_mat inv = comun->inv_ctm;
    if (comun->step_x > 1.5 || comun->step_y > 1.5) return bp_paleta_reducida(comun, bucle, dy0, dy1, nt);
    const bool cerca = bp_ampliada_nitida(comun->info);
    if (BP_SUMA4_ORDEN == 0 && !cerca) return false; /* no se sabe repetir la cuenta: la hace quien la hacía */
    const int ancho = comun->dx1 - comun->dx0;
    const int64_t w = comun->native_w;
    if (inv.b != 0.0 || inv.c != 0.0 || (comun->colorkey && !cerca)) return false;
    if (w > INT32_MAX || ancho <= 0 || dy1 <= dy0) return false;
    int32_t *cols = (int32_t *)malloc((size_t)ancho * (2u * sizeof(int32_t) + sizeof(float)));
    if (!cols) return false;
    float *tx = (float *)(void *)(cols + 2 * (size_t)ancho);
    int a = ancho, b = 0;
    int64_t xa = w, xb = 0;
    for (int i = 0; i < ancho; i++) {
        const double u = bp_eje(inv.a, (double)(comun->dx0 + i) + 0.5, inv.e);
        if (u < 0.0 || u > 1.0) continue;
        const double sx = bp_fija(u * (double)w), fx = sx - 0.5;
        const int64_t x0 = (int64_t)floor(cerca ? sx : fx);
        tx[i] = (float)(fx - (double)x0);
        const int64_t c0 = bp_sujetar(x0, w), c1 = bp_sujetar(cerca ? x0 : x0 + 1, w);
        cols[2 * i] = (int32_t)c0;
        cols[2 * i + 1] = (int32_t)c1;
        if (c0 < xa) xa = c0;
        if (c1 + 1 > xb) xb = c1 + 1;
        if (i < a) a = i;
        b = i + 1;
    }
    if (a >= b) {
        free(cols);
        return true;
    }
    for (int i = 2 * a; i < 2 * b; i++) cols[i] -= (int32_t)xa;
    const size_t por = (size_t)(xb - xa) * 8u + (size_t)(b - a) * 4u;
    float *mem = (float *)malloc((size_t)nt * por * sizeof(float));
    if (!mem) {
        free(cols);
        return false;
    }
    bp_filas_tarea ta[32];
    for (int t = 0; t < nt; t++) {
        ta[t] = (bp_filas_tarea){*comun, cerca, bucle, cols, tx, xa, xb, a, b, mem + (size_t)t * por};
        ta[t].w.y_start = dy0 + (int)((int64_t)(dy1 - dy0) * t / nt);
        ta[t].w.y_end = dy0 + (int)((int64_t)(dy1 - dy0) * (t + 1) / nt);
    }
    bp_tabla_lanzar(bp_filas_obrero, ta, sizeof(ta[0]), nt);
    free(mem);
    free(cols);
    return true;
}
