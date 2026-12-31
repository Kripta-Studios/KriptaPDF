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
    bp_fila_color(w->raw, w->raw_len, w->row_bytes, info, info->tinta, iy, xa, xb, o);
    const bp_image_mask *m = w->smask;
    if (m && m->raw) {
        const size_t moff = (size_t)iy * m->row_bytes;
        if (m->info.img_w == w->native_w && m->info.img_h == w->native_h && m->info.lut_tipo == 1 && !m->info.lut_tinta &&
            m->info.bpc == 8 && moff < m->raw_len && (size_t)xb <= m->raw_len - moff) {
            const uint8_t *q = m->raw + moff;
            const float *l = m->info.lut + (m->stencil ? 3 : 0);
            for (int64_t x = xa; x < xb; x++) o[4 * (x - xa) + 3] *= bp_clampf(l[4u * q[x]], 0.0f, 1.0f);
        } else if (m->info.img_w == w->native_w && m->info.img_h == w->native_h && m->dos) {
            const uint8_t *q = m->raw + moff;
            const float *l = m->info.lut + (m->stencil ? 3 : 0), alfa[2] = {bp_clampf(l[0], 0.0f, 1.0f), bp_clampf(l[4], 0.0f, 1.0f)};
            for (int64_t x = xa; x < xb; x++) o[4 * (x - xa) + 3] *= alfa[q[x >> 3] >> (7 - (x & 7)) & 1];
        } else {
            for (int64_t x = xa; x < xb; x++) o[4 * (x - xa) + 3] *= bp_smask_alpha(m, w->native_w, w->native_h, x, iy);
        }
    }
    if (w->colorkey) {
        for (int64_t x = xa; x < xb; x++)
            if (bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info, w->colorkey, x, iy)) o[4 * (x - xa) + 3] = 0.0f;
    }
}

/* ==================== Reducidas y giradas ==================== */

/* ¿Salen todas las muestras de la tabla de info (bp_lut_muestras), opacas? Las de CMYK no se cuentan: el compilador junta la cuenta
 * de su color con la suma de la caja, y de otra forma no saldría lo mismo. */
static inline bool bp_muestras_en_tabla(const bp_image_info *info, const bp_ps_func *tinta, size_t raw_len, size_t row_bytes) {
    const size_t comps = (size_t)info->comps;
    return info->lut_tipo && info->lut_tipo != 4 && (info->lut_tipo <= 3 || BP_CURVAS_FILA) && info->lut_tinta == tinta && info->bpc == 8 &&
           !info->is_mask && info->img_w > 0 && row_bytes >= (size_t)info->img_w * comps && (uint64_t)info->img_h <= raw_len / row_bytes;
}

/* ¿Es cada píxel una entrada de la tabla de info, la de su única muestra, y están todas en raw? */
static bool bp_indices_en_tabla(const bp_image_info *info, const bp_ps_func *tinta, size_t raw_len, size_t row_bytes) {
    return info->lut_tipo == 1 && info->lut_tinta == tinta && info->img_w > 0 && info->img_h > 0 &&
           row_bytes >= ((uint64_t)info->img_w * (uint64_t)info->bpc + 7u) / 8u && (uint64_t)info->img_h <= raw_len / row_bytes;
}

/* Lo que bp_render_normal_worker suma muestra a muestra, con los cuatro canales a la vez. Si todas son la misma, como en casi
 * todo el papel de una página escaneada, es su color. */
static inline void bp_area_tabla(const uint8_t *raw, size_t row_bytes, const bp_image_info *info, const bp_area_caja *c,
                                 float *r, float *g, float *b, float *a) {
    const int bpc = info->bpc, n = c->nx * c->ny;
    const unsigned tope = (1u << bpc) - 1u;
    unsigned m[9], distintas = 0;
    for (int j = 0, k = 0; j < c->ny; j++) {
        const uint8_t *fila = raw + (size_t)(c->y0 + j) * row_bytes;
        for (int i = 0; i < c->nx; i++, k++) {
            const size_t bit = (size_t)(c->x0 + i) * (size_t)bpc;
            m[k] = (fila[bit >> 3] >> (8 - bpc - (int)(bit & 7u))) & tope;
            distintas |= m[k] ^ m[0];
        }
    }
    const float *l = info->lut + 4u * m[0];
    bp_v4f s = {l[0], l[1], l[2], l[3]};
    if (distintas) {
        s = (bp_v4f){0.0f, 0.0f, 0.0f, 0.0f};
        for (int k = 0; k < n; k++) {
            l = info->lut + 4u * m[k];
            s += (bp_v4f){l[0], l[1], l[2], 1.0f} * (l[3] * (c->qx[k % c->nx] * c->qy[k / c->nx]));
        }
        bp_media(1, s[0], s[1], s[2], s[3], r, g, b, a);
        return;
    }
    *r = s[0];
    *g = s[1];
    *b = s[2];
    *a = s[3];
}

/* La caja c, sin saltos, de una imagen con bp_muestras_en_tabla y su máscara (de su medida y con bp_mascara_en_tabla, o NULL): lo
 * que suman bp_render_normal_worker y bp_render_masked_worker muestra a muestra, en su orden. Devuelve cuántas son. */
static int bp_caja_tabla(const uint8_t *raw, size_t row_bytes, const bp_image_info *info, const bp_image_mask *mascara,
                         const bp_caja_muestras *c, float suma[4]) {
    const float *lut = info->lut, *alfa = mascara ? mascara->info.lut + (mascara->stencil ? 3 : 0) : NULL;
    const bool rgb = info->lut_tipo == 3, curvas = info->lut_tipo >= 4;
    const size_t comps = (size_t)info->comps;
    float fila[16 * 4]; /* sin saltos no pasa de 15 */
    bp_v4f s = {0.0f, 0.0f, 0.0f, 0.0f}, l;
    int cnt = 0;
    for (int64_t y = c->y0; y < c->y1; y++) {
        const uint8_t *p = raw + (size_t)y * row_bytes + (size_t)c->x0 * comps;
        const uint8_t *q = mascara ? mascara->raw + (size_t)y * mascara->row_bytes : NULL;
        if (curvas) bp_fila_curvas(info, p, (size_t)(c->x1 - c->x0), fila);
        for (int64_t x = c->x0; x < c->x1; x++, cnt++, p += comps) {
            if (curvas) memcpy(&l, fila + 4 * (x - c->x0), sizeof(l));
            else if (rgb) l = (bp_v4f){lut[p[0]], lut[256 + p[1]], lut[512 + p[2]], 1.0f};
            else memcpy(&l, lut + 4u * p[0], sizeof(l));
            if (q) BP_MAS4(s, l, bp_clampf(alfa[4u * q[x]], 0.0f, 1.0f));
            else s += l;
            BP_FILAS_FIJAR(s);
        }
    }
    memcpy(suma, &s, sizeof(s));
    return cnt;
}

/* Los colores que ya han hecho falta en bp_caja_cmyk, para todos los hilos y todas las imágenes: una página de iconos repite los mismos, y
 * los sitios de cada obrero empiezan vacíos en cada una. Cada componente va con su muestra en la misma palabra, que se lee y se escribe de
 * una vez: aunque dos hilos escriban en el mismo sitio, la que lleva la muestra lleva su color. Una a cero no se ha usado: el papel, que es
 * la muestra cero, no da cero. */
#define BP_TINTAS_FINAS_BITS 14
static uint64_t bp_tintas_finas[1 << BP_TINTAS_FINAS_BITS][4]; /* la cuarta, sin usar: así un sitio no parte en dos líneas de caché */

/* Lo que da bp_cmyk_color con la muestra de, que está en p. */
static void bp_tinta_fina(const bp_image_info *info, const uint8_t *p, uint32_t de, float rgb[3]) {
    /* sin perfil ni /Decode solo depende de la muestra */
    uint64_t *const sitio = info->cal.tintas || !info->is_default_decode ? NULL : bp_tintas_finas[de * 2654435769u >> (32 - BP_TINTAS_FINAS_BITS)];
    int k = 0;
    for (; sitio && k < 3; k++) {
        const uint64_t e = __atomic_load_n(&sitio[k], __ATOMIC_RELAXED);
        const uint32_t v = (uint32_t)(e >> 32);
        if (!e || (uint32_t)e != de) break;
        memcpy(&rgb[k], &v, sizeof(v));
    }
    if (k == 3) return;
    float lugar[4];
    for (k = 0; k < 4; k++) lugar[k] = info->lut[256 * k + p[k]];
    bp_cmyk_color(info, lugar, rgb);
    for (k = 0; sitio && k < 3; k++) {
        uint32_t v;
        memcpy(&v, &rgb[k], sizeof(v));
        __atomic_store_n(&sitio[k], (uint64_t)v << 32 | de, __ATOMIC_RELAXED);
    }
}

/* La suma de la caja c, sin saltos, de una imagen de CMYK con todas sus filas y con sus curvas en la tabla (bp_lut_muestras): lo mismo que
 * muestra a muestra, y en su orden. Devuelve cuántas son. */
static int bp_caja_cmyk(const uint8_t *raw, size_t row_bytes, const bp_image_info *info, bp_cmyk_visto *vistos, const bp_caja_muestras *c, float suma[4]) {
    bp_v4f s = {0.0f, 0.0f, 0.0f, 0.0f}, l;
    for (int64_t y = c->y0; y < c->y1; y++) {
        const uint8_t *p = raw + (size_t)y * row_bytes + (size_t)c->x0 * 4u;
        for (int64_t x = c->x0; x < c->x1; x++, p += 4) {
            uint32_t de;
            memcpy(&de, p, sizeof(de));
            bp_cmyk_visto *const z = &vistos[de * 2654435769u >> 24];
            if (z->de != de || z->rgba[3] == 0.0f) {
                bp_tinta_fina(info, p, de, z->rgba);
                z->rgba[3] = 1.0f;
                z->de = de;
            }
            memcpy(&l, z->rgba, sizeof(l));
            s += l;
            BP_FILAS_FIJAR(s);
        }
    }
    memcpy(suma, &s, sizeof(s));
    return (int)((c->x1 - c->x0) * (c->y1 - c->y0));
}

/* ¿Es RGB de 8 bits con un perfil de tablas, sin /Decode que valga, y están todas sus filas? No tiene tabla por canal (bp_lut_muestras). */
static inline bool bp_muestras_con_perfil(const bp_image_info *info, const bp_ps_func *tinta, size_t raw_len, size_t row_bytes) {
    return info->cal_tabla && info->cal.tablas && !tinta && info->cs_type == BP_CS_RGB && info->comps == 3 && info->bpc == 8 &&
           !info->is_mask && info->is_default_decode && info->img_w > 0 && row_bytes >= (size_t)info->img_w * 3u &&
           (uint64_t)info->img_h <= raw_len / row_bytes;
}

/* La caja c de una imagen con bp_muestras_con_perfil y su máscara (como en bp_caja_tabla): lo que suman bp_render_normal_worker y
 * bp_render_masked_worker, o a saltos bp_norm_saltos y bp_mask_saltos, en su orden. Lo que la máscara tapa del todo suma cero: no se
 * convierte. Devuelve cuántas son. */
static int bp_caja_perfil(const uint8_t *raw, size_t row_bytes, const bp_image_info *info, const bp_image_mask *mascara,
                          const bp_caja_muestras *c, float suma[4]) {
    const float *alfa = mascara ? mascara->info.lut + (mascara->stencil ? 3 : 0) : NULL;
    const int64_t w = info->img_w, h = info->img_h;
    bp_v4f s = {0.0f, 0.0f, 0.0f, 0.0f};
    int cnt = 0, fila = 0;
    for (int64_t y = c->y0; y < c->y1; y += c->paso_y, fila++) {
        int col = 0;
        for (int64_t x = c->x0; x < c->x1; x += c->paso_x, col++, cnt++) {
            int64_t ix = x, iy = y;
            if (c->paso_x > 1) ix += bp_corrimiento(fila + 2 * col, c->paso_x);
            if (c->paso_y > 1) iy += bp_corrimiento(fila + 3 * col, c->paso_y);
            if (ix >= w) ix = w - 1;
            if (iy >= h) iy = h - 1;
            const float cubre = mascara ? bp_clampf(alfa[4u * mascara->raw[(size_t)iy * mascara->row_bytes + (size_t)ix]], 0.0f, 1.0f) : 1.0f;
            if (cubre == 0.0f) continue;
            const uint8_t *p = raw + (size_t)iy * row_bytes + (size_t)ix * 3u;
            float o[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            bp_v4f l;
            kripta_cal_tabla_de8(info->cal_tabla, p[0], p[1], p[2], o);
            memcpy(&l, o, sizeof(l));
            if (mascara) BP_MAS4(s, l, cubre);
            else s += l;
            BP_FILAS_FIJAR(s);
        }
    }
    memcpy(suma, &s, sizeof(s));
    return cnt;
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
    if (w->info->capa) {
        enum { PASO = 64 };
        float capa[4 * BP_CAPA_TROZO];
        const uint8_t *clip = w->info->capa->clip + i;
        const bool sobra = bp_capa_sobra(w->info->capa, s);
        int corta = bp_capa_corta(clip, n < PASO ? n : PASO);
        for (int x = 0, m, esta; x < n; x += m) {
            esta = corta;
            for (m = n - x < PASO ? n - x : PASO; x + m < n; m += PASO) { /* los que siguen y van igual */
                const int k = n - x - m < PASO ? n - x - m : PASO;
                corta = bp_capa_corta(clip + x + m, k);
                if (corta != esta || ((esta == 1 || !sobra) && m + k > BP_CAPA_TROZO)) break;
                if (k < PASO) {
                    m += k;
                    break;
                }
            }
            if (esta == 0) continue;
            if (esta == 2 && sobra) {
                bp_componer_fila(s->rgba + (size_t)(i + x) * 4u, m, rgba + (size_t)x * 4u, w->alpha);
                continue;
            }
            memset(capa, 0, (size_t)m * 4u * sizeof(float));
            bp_componer_fila(capa, m, rgba + (size_t)x * 4u, w->alpha);
            bp_capa_componer(s, i + x, m, capa, w->info->capa);
        }
        return;
    }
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
        const double v = bp_eje(w->inv_ctm.d, (double)(dy + w->info->en_y) + 0.5, w->inv_ctm.f);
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
        const double u = bp_eje(comun->inv_ctm.a, (double)(comun->dx0 + comun->info->en_x + i) + 0.5, comun->inv_ctm.e);
        const bp_caja_muestras c = bp_caja_de(bp_fija(u * (double)w), 0.0, comun->step_x, comun->step_y, w, h);
        cols[i] = (bp_paleta_col){c.x0, c.x1, c.paso_x, !(u < 0.0 || u > 1.0)};
    }
    bp_paleta_tarea ta[32];
    for (int t = 0; t < nt; t++)
        ta[t] = (bp_paleta_tarea){comun, cols, ma, alfa, bucle, sale + (size_t)t * (size_t)n * 4u,
                                  dy0 + (int)((int64_t)(dy1 - dy0) * t / nt), dy0 + (int)((int64_t)(dy1 - dy0) * (t + 1) / nt)};
    bp_lanzar(bp_paleta_obrero, ta, sizeof(ta[0]), nt);
    free(cols);
    free(sale);
    return true;
}

/* ==================== Ampliadas, o casi a su tamaño ==================== */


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

/* bp_mask_fina de una fila entera. La máscara también va por filas: lo que toca de ella cada columna se calcula una vez por imagen,
 * y cada una de sus filas, el alfa de sus muestras, se lee una vez aunque la pisen muchas de la página. Reducida (bp_reducida) y de 8
 * bits, bp_fina_cajas; las demás reducidas, bp_mask_fina en cada píxel. */
typedef struct bp_fina_col {
    int32_t x, n;  /* la primera muestra, desde xa, y cuántas; en el bilineal, la primera y la segunda */
    float q[3];    /* lo que pesa cada una; en el bilineal, q[0] es tx */
} bp_fina_col;
typedef struct bp_fina_plan {
    enum { BP_FINA_NO, BP_FINA_AREA, BP_FINA_UNA, BP_FINA_BILINEAL, BP_FINA_CAJA } clase;
    int64_t xa, xb;
    int a, n;      /* los píxeles que lleva: n desde dx0 + a */
    double paso_y;
    bp_fina_col *cols; /* n; detrás, en BP_FINA_CAJA, el alfa de cada valor de las muestras */
} bp_fina_plan;
typedef struct bp_fina_hilo {
    const bp_fina_plan *plan;
    float *mem;             /* bp_fina_por: tres filas de la máscara y una de alfa ya hecha */
    int64_t cual[3], hecha; /* la fila de la que sale ella sola la de alfa; -1, ninguna */
} bp_fina_hilo;

enum { BP_FINA_BLOQUE = 32 }; /* píxeles que se miran juntos para saltar los que la máscara no deja ver; múltiplo de 4 */

static inline size_t bp_fina_por(const bp_fina_plan *p) { return p->clase ? 3u * (size_t)(p->xb - p->xa) + (size_t)p->n : 0u; }

/* El de los n píxeles desde dx0 + a, que se suelta con free(cols); de clase BP_FINA_NO si no hay máscara, falta memoria o hay que ir píxel a píxel. */
static bp_fina_plan bp_fina_preparar(const bp_mask_worker_args *w, int a, int n) {
    bp_fina_plan p = {.clase = BP_FINA_NO, .a = a, .n = n};
    const bp_image_mask *m = w->fina;
    if (!m || n <= 0) return p;
    const int64_t mw = m->info.img_w, mh = m->info.img_h;
    const double paso_x = w->step_x * (double)mw / (double)w->native_w;
    p.paso_y = w->step_y * (double)mh / (double)w->native_h;
    if (mw <= 0 || mh <= 0 || mw > INT32_MAX) return p;
    const bool reducida = bp_reducida(paso_x, p.paso_y);
    if (reducida && (m->dos || !bp_mascara_en_tabla(m))) return p;
    const int clase = reducida ? BP_FINA_CAJA : bp_nitida_por_area(&m->info, paso_x, p.paso_y) ? BP_FINA_AREA : bp_fina_escalones(w) ? BP_FINA_UNA : BP_FINA_BILINEAL;
    if (BP_SUMA4_ORDEN == 0 && (clase == BP_FINA_AREA || clase == BP_FINA_BILINEAL)) return p; /* no se sabe repetir la cuenta */
    p.cols = (bp_fina_col *)malloc((size_t)n * sizeof(*p.cols) + (reducida ? 256u * sizeof(float) : 0u));
    if (!p.cols) return p;
    p.xa = mw;
    for (int i = 0; i < n; i++) {
        bp_fina_col *c = &p.cols[i];
        const double u = bp_eje(w->inv_ctm.a, (double)(w->dx0 + w->info->en_x + a + i) + 0.5, w->inv_ctm.e), sx = bp_fija(u * (double)mw);
        int64_t x0, x1;
        if (clase == BP_FINA_AREA) {
            c->n = bp_area_eje(sx, paso_x, mw, &x0, c->q);
            x1 = x0 + c->n - 1;
        } else if (clase == BP_FINA_CAJA) {
            const bp_caja_muestras k = bp_caja_de(sx, 0.0, paso_x, p.paso_y, mw, mh);
            if (k.paso_x > 1) { /* se salta muestras */
                free(p.cols);
                return (bp_fina_plan){.clase = BP_FINA_NO, .a = a, .n = n};
            }
            x0 = k.x0;
            c->n = (int32_t)(k.x1 - k.x0);
            x1 = k.x1 - 1;
        } else {
            const double fx = clase == BP_FINA_UNA ? sx : sx - 0.5;
            const int64_t x = (int64_t)floor(fx);
            c->q[0] = (float)(fx - (double)x);
            x0 = bp_sujetar(x, mw);
            x1 = clase == BP_FINA_UNA ? x0 : bp_sujetar(x + 1, mw);
            c->n = (int32_t)x1;
        }
        c->x = (int32_t)x0;
        if (x0 < p.xa) p.xa = x0;
        if (x1 + 1 > p.xb) p.xb = x1 + 1;
    }
    for (int i = 0; i < n; i++) {
        p.cols[i].x -= (int32_t)p.xa;
        if (clase == BP_FINA_UNA || clase == BP_FINA_BILINEAL) p.cols[i].n -= (int32_t)p.xa;
    }
    float *const alfa = (float *)(void *)(p.cols + n);
    for (int k = 0; reducida && k < 256; k++) alfa[k] = bp_clampf(m->info.lut[4 * k + (m->stencil ? 3 : 0)], 0.0f, 1.0f);
    p.clase = clase;
    return p;
}

static bp_fina_hilo bp_fina_del_hilo(const bp_fina_plan *p, float *mem) { return (bp_fina_hilo){p, mem, {-1, -1, -1}, -1}; }

/* El alfa de las muestras de la fila y de la máscara. */
static const float *bp_fina_leer(bp_fina_hilo *h, const bp_image_mask *m, int64_t y) {
    const bp_fina_plan *p = h->plan;
    float *o = h->mem + (size_t)(y % 3) * (size_t)(p->xb - p->xa);
    if (h->cual[y % 3] == y) return o;
    h->cual[y % 3] = y;
    if (bp_mascara_en_tabla(m)) {
        const float *alfa = m->info.lut + (m->stencil ? 3 : 0);
        const uint8_t *q = m->raw + (size_t)y * m->row_bytes;
        for (int64_t x = p->xa; x < p->xb; x++) o[x - p->xa] = bp_clampf(alfa[4u * q[x]], 0.0f, 1.0f);
    } else if (bp_indices_en_tabla(&m->info, NULL, m->raw_len, m->row_bytes)) { /* de menos de 8 bits */
        const size_t bpc = (size_t)m->info.bpc;
        const unsigned tope = (1u << bpc) - 1u;
        const uint8_t *q = m->raw + (size_t)y * m->row_bytes;
        float alfa[256];
        for (unsigned k = 0; k <= tope; k++) alfa[k] = bp_clampf(m->info.lut[4u * k + (m->stencil ? 3u : 0u)], 0.0f, 1.0f);
        for (size_t x = (size_t)p->xa, bit = x * bpc; x < (size_t)p->xb; x++, bit += bpc)
            o[x - (size_t)p->xa] = alfa[(q[bit >> 3] >> (8u - bpc - (bit & 7u))) & tope];
    } else {
        for (int64_t x = p->xa; x < p->xb; x++) o[x - p->xa] = bp_smask_alpha(m, m->info.img_w, m->info.img_h, x, y);
    }
    return o;
}

/* Las dos cuentas de bp_mask_fina sobre las muestras ya leídas, con los productos agrupados y fundidos como los deja allí el
 * compilador (BP_SUMA4_ORDEN). La media por área: clang en arm64 multiplica antes el alfa por qy; GCC, como está escrita. */
static inline float bp_fina_area(const float *qx, int nx, const float *qy, int ny, const float *const fila[3]) {
    float suma = 0.0f;
    for (int j = 0; j < ny; j++)
        for (int i = 0; i < nx; i++) {
            float p = BP_SUMA4_ORDEN == 1 ? fila[j][i] * qy[j] : qx[i] * qy[j];
            BP_FILAS_FIJAR(p);
            suma += p * (BP_SUMA4_ORDEN == 1 ? qx[i] : fila[j][i]);
            BP_FILAS_FIJAR(suma);
        }
    return fminf(suma, 1.0f);
}
/* La mezcla de cuatro muestras: clang en arm64, a + ty * (b - a); GCC, como está escrita. */
static inline float bp_fina_bilineal(float a00, float a10, float a01, float a11, float tx, float ty) {
    const float cx = 1.0f - tx;
    if (BP_SUMA4_ORDEN != 1) {
        float a = tx * a10, b = tx * a11;
        BP_FILAS_FIJAR(a);
        BP_FILAS_FIJAR(b);
        a += cx * a00;
        b += cx * a01;
        BP_FILAS_FIJAR(a);
        BP_FILAS_FIJAR(b);
        b *= ty;
        BP_FILAS_FIJAR(b);
        return (1.0f - ty) * a + b;
    }
    float a = cx * a00;
    BP_FILAS_FIJAR(a);
    a = __builtin_fmaf(tx, a10, a);
    BP_FILAS_FIJAR(a);
    float b = __builtin_fmaf(cx, a01, -a);
    BP_FILAS_FIJAR(b);
    b = __builtin_fmaf(tx, a11, b);
    BP_FILAS_FIJAR(b);
    return __builtin_fmaf(ty, b, a);
}

/* ¿Son cero las n muestras de f? Ninguna es negativa. */
static inline bool bp_fina_cero(const float *f, int n) {
    float suma = 0.0f;
    for (int i = 0; i < n; i++) suma += f[i];
    return !(suma > 0.0f);
}

/* El alfa de una máscara reducida: la media de la caja de cada píxel. De cada columna de muestras se mira de una vez si vale lo mismo
 * en todas las filas de la caja; si las de un píxel son todas opacas o todas transparentes, la media es justo 1 o 0. Las demás se
 * suman en el orden de bp_mask_fina. false si la caja se salta filas. */
static bool bp_fina_cajas(bp_fina_hilo *h, const bp_image_mask *m, const bp_fina_col *c, int n, double sy, float *restrict o) {
    const bp_fina_plan *p = h->plan;
    const bp_caja_muestras k = bp_caja_de(0.0, sy, 1.0, p->paso_y, m->info.img_w, m->info.img_h);
    if (k.paso_y > 1) return false;
    const float *const alfa = (const float *)(const void *)(p->cols + p->n);
    const size_t ancho = (size_t)(p->xb - p->xa);
    const int64_t filas = k.y1 - k.y0;
    if (filas <= 0) {
        memset(o, 0, (size_t)n * sizeof(*o));
        return true;
    }
    const uint8_t *const q = m->raw + (size_t)k.y0 * m->row_bytes + (size_t)p->xa;
    uint8_t *const todas = (uint8_t *)h->mem, *const alguna = todas + ancho;
    int32_t *const fin = (int32_t *)(void *)(h->mem + ancho); /* dónde acaba el tramo igual que empieza en cada columna */
    memcpy(todas, q, ancho);
    memcpy(alguna, q, ancho);
    for (int64_t y = 1; y < filas; y++) {
        const uint8_t *f = q + (size_t)y * m->row_bytes;
        for (size_t x = 0; x < ancho; x++) {
            todas[x] &= f[x];
            alguna[x] |= f[x];
        }
    }
    float antes = -1.0f;
    for (size_t x = ancho; x-- > 0;) {
        const float v = todas[x] == alguna[x] ? alfa[todas[x]] : -1.0f;
        fin[x] = v != 0.0f && v != 1.0f ? (int32_t)x : v == antes ? fin[x + 1] : (int32_t)x + 1;
        antes = v;
    }
    for (int i = 0; i < n; i++) {
        const int32_t x = c[i].x, x1 = x + c[i].n;
        if (x < x1 && fin[x] >= x1) {
            o[i] = alfa[todas[x]];
            continue;
        }
        float suma = 0.0f;
        for (int64_t y = 0; y < filas; y++) {
            const uint8_t *f = q + (size_t)y * m->row_bytes;
            for (int32_t j = x; j < x1; j++) {
                suma += alfa[f[j]];
                BP_FILAS_FIJAR(suma);
            }
        }
        const int cnt = c[i].n * (int)filas;
        o[i] = cnt > 0 ? suma / (float)cnt : 0.0f;
    }
    return true;
}

/* bp_mask_fina(w, u, v) de los n píxeles desde dx0 + a, siempre los mismos en un hilo; NULL si se cuenta píxel a píxel. */
static const float *bp_fina_alfa(bp_fina_hilo *h, const bp_mask_worker_args *w, int a, int n, double v) {
    const bp_fina_plan *p = h->plan;
    const bp_image_mask *m = w->fina;
    if (!m || p->clase == BP_FINA_NO) return NULL;
    const int64_t mh = m->info.img_h;
    const double sy = bp_fija((1.0 - v) * (double)mh);
    float *alfa = h->mem + 3u * (size_t)(p->xb - p->xa);
    const bp_fina_col *c = p->cols + (a - p->a);
    if (p->clase == BP_FINA_CAJA) return bp_fina_cajas(h, m, c, n, sy, alfa) ? alfa : NULL;
    if (p->clase == BP_FINA_BILINEAL) {
        const double fy = sy - 0.5;
        const int64_t y = (int64_t)floor(fy);
        const float ty = (float)(fy - (double)y);
        const float *f0 = bp_fina_leer(h, m, bp_sujetar(y, mh)), *f1 = bp_fina_leer(h, m, bp_sujetar(y + 1, mh));
        for (int i = 0; i < n; i++) alfa[i] = bp_fina_bilineal(f0[c[i].x], f0[c[i].n], f1[c[i].x], f1[c[i].n], c[i].q[0], ty);
    } else {
        float qy[3] = {1.0f, 0.0f, 0.0f};
        int64_t y = bp_sujetar((int64_t)floor(sy), mh);
        const int ny = p->clase == BP_FINA_AREA ? bp_area_eje(sy, p->paso_y, mh, &y, qy) : 1;
        if (ny > 1 || h->hecha != y) {
            const float *f[3] = {NULL, NULL, NULL};
            for (int k = 0; k < ny; k++) f[k] = bp_fina_leer(h, m, y + k);
            for (int b = 0; b < n; b += BP_FINA_BLOQUE) {
                const int e = n - b < BP_FINA_BLOQUE ? n : b + BP_FINA_BLOQUE;
                if (p->clase == BP_FINA_AREA) { /* las muestras del bloque van seguidas, en un sentido o, reflejada, en el otro */
                    const int32_t ini = c[b].x < c[e - 1].x ? c[b].x : c[e - 1].x;
                    const int32_t fin0 = c[b].x + c[b].n, fin1 = c[e - 1].x + c[e - 1].n, fin = fin0 > fin1 ? fin0 : fin1;
                    bool cero = true;
                    for (int k = 0; cero && k < ny; k++) cero = bp_fina_cero(f[k] + ini, fin - ini);
                    if (cero) {
                        memset(alfa + b, 0, (size_t)(e - b) * sizeof(*alfa));
                        continue;
                    }
                }
                for (int i = b; i < e; i++) {
                    const int32_t x = c[i].x;
                    if (ny == 1 && (p->clase == BP_FINA_UNA || c[i].n == 1)) alfa[i] = f[0][x]; /* pesa uno */
                    else alfa[i] = bp_fina_area(c[i].q, c[i].n, qy, ny, (const float *const[3]){f[0] + x, ny > 1 ? f[1] + x : NULL, ny > 2 ? f[2] + x : NULL});
                }
            }
            h->hecha = ny == 1 ? y : -1;
        }
    }
    return alfa;
}

/* El tramo [*x0, *x1) que sigue a *x1 de los n píxeles en los que se pinta algo: bloques enteros, para que bp_componer_fila haga los
 * mismos grupos de cuatro. Sin alfa, o en una capa, que lleva sus trozos, la fila entera. */
static inline bool bp_fina_tramo(const float *alfa, const bp_mask_worker_args *w, int n, int *x0, int *x1) {
    int x = *x1;
    if (alfa && !w->info->capa)
        while (x < n && bp_fina_cero(alfa + x, n - x < BP_FINA_BLOQUE ? n - x : BP_FINA_BLOQUE)) x += BP_FINA_BLOQUE;
    if (x >= n) return false;
    *x0 = x;
    if (!alfa || w->info->capa) x = n;
    while (x < n && !bp_fina_cero(alfa + x, n - x < BP_FINA_BLOQUE ? n - x : BP_FINA_BLOQUE)) x += BP_FINA_BLOQUE;
    *x1 = x < n ? x : n;
    return true;
}

/* Multiplica por la máscara el alfa de los píxeles RGBA [x0, x1) de o, que empieza en dx0 + a, que no lo tienen a cero. */
static inline void bp_fina_poner(const float *alfa, const bp_mask_worker_args *w, int a, int x0, int x1, double v, float *restrict o) {
    for (int i = x0; i < x1; i++)
        if (o[4 * (size_t)i + 3] > 0.0f)
            o[4 * (size_t)i + 3] *= alfa ? alfa[i] : bp_mask_fina(w, bp_eje(w->inv_ctm.a, (double)(w->dx0 + w->info->en_x + a + i) + 0.5, w->inv_ctm.e), v);
}

typedef struct bp_filas_tarea {
    bp_mask_worker_args w;
    bool cerca;            /* la muestra en la que cae, sin mezclar */
    bp_bucle bucle;
    const int32_t *cols;   /* de cada píxel, su muestra y la siguiente, desde xa; por área, la primera y cuántas */
    const float *tx;
    const float *pesos;    /* por área (bp_area_obrero), lo que pesan las muestras de cada píxel, tres por píxel; si no, NULL */
    int64_t xa, xb;        /* las columnas de la imagen que se usan */
    int a, b;              /* los píxeles de dx0 en adelante cuyo centro cae en la imagen */
    float *mem;            /* dos filas de la imagen y una de salida; por área, una, tres juntadas y la de salida */
    bp_fina_hilo fina;
} bp_filas_tarea;

/* Una de paleta o plantilla algo reducida (bp_nitida_por_area): la media de las muestras que pisa cada píxel. Cada fila de la
 * imagen se junta a lo ancho una vez, con el color por su alfa, y de esas, tres como mucho, sale la de la página. Ampliada, casi
 * todas caen en una sola: la que ya está hecha se vuelve a poner, y la opaca no tiene nada que deshacer. */
static void *bp_area_obrero(void *arg) {
    bp_filas_tarea *t = (bp_filas_tarea *)arg;
    const bp_mask_worker_args *w = &t->w;
    const int n = t->b - t->a;
    const int32_t *cols = t->cols + 2 * (size_t)t->a;
    const float *pesos = t->pesos + 3 * (size_t)t->a;
    float *cruda = t->mem, *junta = cruda + (size_t)(t->xb - t->xa) * 4u, *sale = junta + 12u * (size_t)n;
    int64_t cual[3] = {-1, -1, -1}, hecha = -1; /* la que está en pone, si sale de ella sola */
    bool opaca[3] = {false, false, false};
    const float *pone = sale;
    const bp_mat inv = w->inv_ctm;
    for (int dy = w->y_start; dy < w->y_end; dy++) {
        const double v = bp_eje(inv.d, (double)(dy + w->info->en_y) + 0.5, inv.f);
        if (v < 0.0 || v > 1.0) continue;
        int64_t y0;
        float qy[3] = {1.0f, 0.0f, 0.0f};
        const int ny = bp_area_eje(bp_fija((1.0 - v) * (double)w->native_h), w->step_y, w->native_h, &y0, qy);
        const bool una = ny == 1 && !w->fina;
        if (una && y0 == hecha) {
            bp_poner_fila(w, t->a, dy, n, pone);
            continue;
        }
        hecha = una ? y0 : -1;
        const float *mascara = bp_fina_alfa(&t->fina, w, t->a, n, v);
        int i0 = 0, i1 = 0;
        if (!bp_fina_tramo(mascara, w, n, &i0, &i1)) continue;
        for (int k = 0; k < ny; k++) {
            const int64_t y = y0 + k;
            if (cual[y % 3] == y) continue;
            cual[y % 3] = y;
            bp_fila_rgba(w, y, t->xa, t->xb, cruda);
            bool toda = true;
            for (int64_t x = 0; x < t->xb - t->xa; x++) toda &= cruda[4 * x + 3] == 1.0f;
            for (int64_t x = 0; !toda && x < t->xb - t->xa; x++) {
                float *q = cruda + 4 * x;
                q[0] *= q[3];
                q[1] *= q[3];
                q[2] *= q[3];
            }
            opaca[y % 3] = toda;
            float *o = junta + 4u * (size_t)n * (size_t)(y % 3);
            for (int i = 0; i < n; i++) {
                const int32_t *c = cols + 2 * (size_t)i;
                const float *p = pesos + 3 * (size_t)i;
                bp_v4f m, s;
                memcpy(&m, cruda + 4 * (size_t)c[0], sizeof(m));
                if (c[1] == 1) { /* pesa uno */
                    memcpy(o + 4 * (size_t)i, &m, sizeof(m));
                    continue;
                }
                s = bp_por4(m, p[0]);
                for (int j = 1; j < c[1]; j++) {
                    memcpy(&m, cruda + 4 * ((size_t)c[0] + (size_t)j), sizeof(m));
                    s = bp_mas4(s, m, p[j]);
                }
                if (toda) s[3] = 1.0f;
                memcpy(o + 4 * (size_t)i, &s, sizeof(s));
            }
        }
        bool todas = !w->fina;
        for (int k = 0; k < ny; k++) todas &= opaca[(y0 + k) % 3];
        pone = una && todas ? junta + 4u * (size_t)n * (size_t)(y0 % 3) : sale;
        if (ny == 2 && todas) {
            const float *u = junta + 4u * (size_t)n * (size_t)(y0 % 3), *d = junta + 4u * (size_t)n * (size_t)((y0 + 1) % 3);
            for (int i = 0; i < n; i++) {
                bp_v4f m, s;
                memcpy(&s, u + 4 * (size_t)i, sizeof(s));
                memcpy(&m, d + 4 * (size_t)i, sizeof(m));
                s = bp_mas4(bp_por4(s, qy[0]), m, qy[1]);
                s[3] = 1.0f;
                memcpy(sale + 4 * (size_t)i, &s, sizeof(s));
            }
        }
        do {
            for (int i = i0; pone == sale && !(ny == 2 && todas) && i < i1; i++) {
                bp_v4f m, s;
                memcpy(&m, junta + 4u * ((size_t)n * (size_t)(y0 % 3) + (size_t)i), sizeof(m));
                s = bp_por4(m, qy[0]);
                for (int k = 1; k < ny; k++) {
                    memcpy(&m, junta + 4u * ((size_t)n * (size_t)((y0 + k) % 3) + (size_t)i), sizeof(m));
                    s = bp_mas4(s, m, qy[k]);
                }
                float a = s[3];
                if (a > 0.0f) s /= (bp_v4f){a, a, a, 1.0f};
                a = fminf(a, 1.0f);
                s[3] = a;
                memcpy(sale + 4 * (size_t)i, &s, sizeof(s));
            }
            if (w->fina) bp_fina_poner(mascara, w, t->a, i0, i1, v, sale);
            bp_poner_fila(w, t->a + i0, dy, i1 - i0, pone + 4 * (size_t)i0);
        } while (bp_fina_tramo(mascara, w, n, &i0, &i1));
    }
    return NULL;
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
        const double v = bp_eje(inv.d, (double)(dy + w->info->en_y) + 0.5, inv.f);
        if (v < 0.0 || v > 1.0) continue;
        const float *mascara = bp_fina_alfa(&t->fina, w, t->a, n, v);
        int i0 = 0, i1 = 0;
        if (!bp_fina_tramo(mascara, w, n, &i0, &i1)) continue;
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
        do {
            if (t->cerca) {
                for (int i = i0; i < i1; i++) memcpy(sale + 4 * (size_t)i, arriba + 4 * (size_t)c[2 * i], 4u * sizeof(float));
            } else {
                const float ty = (float)(fy - (double)y0);
                const float *tx = t->tx + t->a;
                for (int i = i0; i < i1; i++) {
                    bp_v4f p00, p10, p01, p11;
                    memcpy(&p00, arriba + 4 * (size_t)c[2 * i], sizeof(p00));
                    memcpy(&p10, arriba + 4 * (size_t)c[2 * i + 1], sizeof(p10));
                    memcpy(&p01, abajo + 4 * (size_t)c[2 * i], sizeof(p01));
                    memcpy(&p11, abajo + 4 * (size_t)c[2 * i + 1], sizeof(p11));
                    const bp_v4f r = bp_bilineal4(p00, p10, p01, p11, tx[i], ty, t->bucle);
                    memcpy(sale + 4 * (size_t)i, &r, sizeof(r));
                }
            }
            if (w->fina) bp_fina_poner(mascara, w, t->a, i0, i1, v, sale);
            bp_poner_fila(w, t->a + i0, dy, i1 - i0, sale + 4 * (size_t)i0);
        } while (bp_fina_tramo(mascara, w, n, &i0, &i1));
    }
    return NULL;
}

/* Una imagen lista para pintarla más tarde por filas (bp_imagen_diferir). Es suyo todo lo que lleva. info, mascara y clave van detrás, en
 * el mismo bloque (bp_plan_nuevo): una página puede tener miles de imágenes de un píxel, y con las tablas de todas ocuparía mucho. */
struct bp_imagen_plan {
    bp_filas_tarea t; /* sin superficie ni memoria de trabajo */
    bp_image_info *info; /* sin su tabla si no la usa; o NULL, con px */
    bp_image_mask *mascara; /* o NULL */
    double *clave; /* o NULL */
    kripta_cal_tabla *cal;
    bp_muestras pixeles; /* suyas o de una guardada */
    int32_t *cols;
    struct bp_caja_plan *caja; /* reducida: la pinta bp_caja_obrero, y t no vale; o NULL */
    float *px; /* o el color y la opacidad de cada píxel, px_w por fila desde (px_x, px_y): solo los pone bp_composite_pixel */
    int px_x, px_y, px_w;
    bool cuarto; /* girada un cuarto de vuelta y reducida, o de 1 bit y sin sumas: la pinta bp_render_normal_worker */
    bool girada; /* girada o inclinada, sin reducir: la pinta bp_girada_obrero */
    struct bp_bits_plan *bits; /* de 1 bit y reducida: la pinta bp_bits_fila; o NULL */
    bool opaca;  /* la pinta bp_filas_obrero con el bilineal y cada píxel sale con alfa 1 y color en [0, 1] (bp_imagen_es_opaca) */
    bp_fina_plan fina;
    int dy0, dy1;
    size_t por, bytes; /* float de trabajo; lo que ocupa */
};
/* Mientras se prepara: bp_pintar_imagen no pinta, y deja aquí el plan o que no se puede. */
typedef struct bp_imagen_captura {
    bp_imagen_plan *plan;
    bool no;
    size_t queda; /* los bytes que puede guardar */
} bp_imagen_captura;
static _Thread_local bp_imagen_captura *bp_img_captura;

/* ==================== La imagen opaca, directa a los bytes ==================== */

/* Una imagen ampliada que tapa con alfa 1 todo lo que pinta deja en la superficie, en modo Normal y con opacidad 1, su color tal cual y alfa
 * 1 (composite_recto_px y componer_fila4, desde 0,9999). Si además es lo último que toca una franja del lienzo, esos float solo los lee la
 * conversión a 8 bits: aquí cada fila va de la imagen a los bytes sin pasar por la superficie, y no hace falta ni el fondo ni la mezcla.
 *
 * Con la cuenta de siempre (bp_bilineal4 y la conversión de la página) los bytes son los mismos por construcción. Donde hay vectores se
 * hace otra más barata, en dos ejes: cada fila de muestras se estira a lo ancho una vez, a + tx (b - a), y cada fila de la página es la
 * mezcla de dos de esas, h0 + ty (h1 - h0). No da los mismos float, pero casi: con muestras en [0, 1] y pesos en [0, 1], cada operación
 * redondea como mucho u = 2^-24, así que las dos mezclas se apartan del valor exacto menos de 6 u, y bp_bilineal4 (cuatro pesos que son
 * productos, y cuatro productos sumados) menos de 12 u; por 255, y con el redondeo de las dos conversiones, las dos cuentas difieren en
 * menos de BP_DIRECTA_COTA = 0,0003 de byte. El byte es la parte entera de 255 v + 0,5: solo puede cambiar si entre las dos cae un entero.
 * Por eso, si algún canal de un bloque de ocho píxeles queda a BP_DIRECTA_UMBRAL = 1/1024 de byte o menos de un entero (más de tres veces
 * la cota), el bloque se repite con la cuenta de siempre. tests/imagen/imagen_directa.c comprueba la cota (con el umbral bajado hasta ella no
 * cambia ningún byte) y que sin repetir sí cambian.
 *
 * Qué imágenes valen (bp_imagen_es_opaca): las que pinta bp_filas_obrero con el bilineal, de 8 bits con tabla de un canal o de RGB
 * (bp_fila_color pone entonces el alfa de la tabla o 1), con todas sus filas en los datos, sin máscara, clave de color, plantilla ni capa,
 * con opacidad 1 y en modo Normal. Y en cada franja se mira qué filas y columnas pinta de verdad, con la misma cuenta que bp_filas_obrero. */
#define BP_DIRECTA_COTA 0.0003f
#define BP_DIRECTA_UMBRAL (1.0f / 1024.0f)
#define BP_DIRECTA_PASO 0.82 /* muestras por píxel hacia abajo: con más, casi cada fila de la página estrena una de la imagen y estirarla no compensa */

typedef void (*bp_directa_conv)(const float *rgba, uint8_t *bytes, size_t npx);

static bool bp_imagen_es_opaca(const bp_filas_tarea *t) {
    const bp_mask_worker_args *w = &t->w;
    const bp_image_info *i = w->info;
    if (t->cerca || t->pesos || !t->tx || !t->cols || w->smask || w->fina || w->colorkey || w->dentro || i->capa || i->is_mask ||
        w->alpha != 1.0f || w->bm != BP_BM_NORMAL) return false;
    if ((i->lut_tipo != 1 && i->lut_tipo != 3) || i->tinta != i->lut_tinta || i->bpc != 8) return false;
    if (w->native_w <= 0 || w->native_h <= 0 || w->row_bytes == 0 || (uint64_t)w->native_h > w->raw_len / w->row_bytes ||
        (uint64_t)w->native_w > w->row_bytes / (size_t)i->lut_tipo) return false; /* una fila que no está en los datos sale transparente */
    for (int k = 0; k < (i->lut_tipo == 3 ? 768 : 1024); k++) {
        if (!(i->lut[k] >= 0.0f && i->lut[k] <= 1.0f)) return false;
        if (i->lut_tipo == 1 && (k & 3) == 3 && i->lut[k] != 1.0f) return false;
    }
    return true;
}

/* La fila de muestras `de` estirada a lo ancho: los n píxeles de t, uno por columna. */
static void bp_directa_estirar(const bp_filas_tarea *t, const float *restrict de, int n, float *restrict h) {
    const int32_t *c = t->cols + 2 * (size_t)t->a;
    const float *tx = t->tx + t->a;
    for (int i = 0; i < n; i++) {
        bp_v4f z, r;
        memcpy(&z, de + 4 * (size_t)c[2 * i], sizeof(z));
        memcpy(&r, de + 4 * (size_t)c[2 * i + 1], sizeof(r));
        z += (r - z) * tx[i];
        memcpy(h + 4 * (size_t)i, &z, sizeof(z));
    }
}

/* Los píxeles [i0, i1) de una fila con la cuenta de bp_filas_obrero, y a bytes como los dejaría la superficie: su color y alfa 1. sale:
 * 4 (i1 - i0) float de trabajo. */
static void bp_directa_exacta(const bp_filas_tarea *t, const float *arriba, const float *abajo, float ty, int i0, int i1, float *sale,
                              bp_directa_conv conv, uint8_t *d) {
    const int32_t *c = t->cols + 2 * (size_t)t->a;
    const float *tx = t->tx + t->a;
    for (int i = i0; i < i1; i++) {
        bp_v4f p00, p10, p01, p11;
        memcpy(&p00, arriba + 4 * (size_t)c[2 * i], sizeof(p00));
        memcpy(&p10, arriba + 4 * (size_t)c[2 * i + 1], sizeof(p10));
        memcpy(&p01, abajo + 4 * (size_t)c[2 * i], sizeof(p01));
        memcpy(&p11, abajo + 4 * (size_t)c[2 * i + 1], sizeof(p11));
        bp_v4f r = bp_bilineal4(p00, p10, p01, p11, tx[i], ty, t->bucle);
        r[3] = 1.0f;
        memcpy(sale + 4 * (size_t)(i - i0), &r, sizeof(r));
    }
    conv(sale, d + 4 * (size_t)i0, (size_t)(i1 - i0));
}

/* Una fila de n píxeles a los bytes d. Con h0 y h1 (las dos filas de muestras ya estiradas), por bloques de ocho en dos ejes, y con la
 * cuenta de siempre los que quedan a `umbral` o menos de un cambio de nivel y los que sobran al final; sin ellas, todos con la de siempre.
 * cuenta: suma los píxeles que han ido por bloques y los que ha habido que repetir. */
static void bp_directa_fila(const bp_filas_tarea *t, const float *arriba, const float *abajo, const float *h0, const float *h1, float ty,
                            int n, float umbral, float *sale, bp_directa_conv conv, uint8_t *d, unsigned cuenta[2]) {
    int i = 0;
    for (; h0 && i + 8 <= n; i += 8) {
        cuenta[0] += 8;
        if (BP_DIRECTA_BLOQUE(h0 + 4 * (size_t)i, h1 + 4 * (size_t)i, ty, umbral, d + 4 * (size_t)i)) {
            cuenta[1] += 8;
            bp_directa_exacta(t, arriba, abajo, ty, i, i + 8, sale, conv, d);
        }
    }
    if (i < n) bp_directa_exacta(t, arriba, abajo, ty, i, n, sale, conv, d);
}

/* Un plan a cero con las copias de info, de la máscara y de los n números de la clave; de lo que sea NULL, no. En bytes, lo que ocupan. */
static bp_imagen_plan *bp_plan_nuevo(const bp_image_info *info, const bp_image_mask *mascara, const double *clave, size_t n) {
    const size_t junto = 15u, de = (sizeof(bp_imagen_plan) + junto) & ~junto;
    const size_t ti = !info ? 0u : info->lut_tipo ? sizeof(*info) : offsetof(bp_image_info, lut), si = (ti + junto) & ~junto;
    const size_t tm = mascara ? (sizeof(*mascara) + junto) & ~junto : 0u, tc = clave ? n * sizeof(double) : 0u;
    char *b = (char *)malloc(de + si + tm + tc);
    if (!b) return NULL;
    bp_imagen_plan *p = (bp_imagen_plan *)memset(b, 0, sizeof(*p));
    if (info) p->info = (bp_image_info *)memcpy(b + de, info, ti);
    if (mascara) p->mascara = (bp_image_mask *)memcpy(b + de + si, mascara, sizeof(*mascara));
    if (clave) p->clave = (double *)memcpy(b + de + si + tm, clave, tc);
    p->bytes = si + tm + tc;
    return p;
}

static bool bp_imagen_guardar(const bp_filas_tarea *t, int32_t *cols, const bp_fina_plan *fina, int dy0, int dy1, size_t por) {
    const bp_mask_worker_args *w = &t->w;
    bp_imagen_plan *p = bp_plan_nuevo(w->info, w->smask ? w->smask : w->fina, w->colorkey, 2u * (size_t)w->info->comps);
    if (!p) return false;
    p->t = *t;
    p->t.w.surf = NULL;
    p->t.w.info = p->info;
    if (w->smask) p->t.w.smask = p->mascara;
    if (w->fina) p->t.w.fina = p->mascara;
    if (w->colorkey) p->t.w.colorkey = p->clave;
    p->cols = cols;
    p->fina = *fina;
    p->dy0 = dy0;
    p->dy1 = dy1;
    p->por = por;
    p->opaca = bp_imagen_es_opaca(&p->t);
    bp_img_captura->plan = p;
    return true;
}

/* (dx, dy): el píxel de la página en que cae el primero de la superficie de la imagen; las filas [y0, y1) y `ancho` son de la página.
 * rec: el recorte que se aplicaría luego a esa superficie, o NULL. */
static bool bp_imagen_directa(const bp_imagen_plan *p, uint8_t *bytes, int ancho, int y0, int y1, const uint8_t *fondo, float *mem,
                              float *aparte, bp_directa_conv conv, float umbral, bool vector, int dx, int dy, const bp_recorte *rec) {
    if (!p || !p->opaca || p->caja || p->px || p->cuarto || !bytes || !mem || !conv || y0 >= y1) return false;
    const bp_filas_tarea *t = &p->t;
    const bp_mask_worker_args *w = &t->w;
    const int64_t desde = (int64_t)w->dx0 + t->a + dx;
    const int n = t->b - t->a;
    if (desde < 0 || n < 1 || desde > ancho - n) return false;
    const int x0 = (int)desde;
    const bp_mat inv = w->inv_ctm;
    /* Las filas que pinta bp_filas_obrero, con su misma cuenta. Si no las pinta todas de lado a lado, lo demás es el fondo. */
    bool todas = x0 == 0 && n == ancho;
    for (int y = y0; y < y1 && todas; y++) {
        const double v = bp_eje(inv.d, (double)(y - dy + w->info->en_y) + 0.5, inv.f);
        todas = y - dy >= p->dy0 && y - dy < p->dy1 && !(v < 0.0 || v > 1.0);
    }
    if (!todas && !fondo) return false;
    for (int y = y0; rec && y < y1; y++) { /* el recorte no puede cambiar ninguno de los píxeles que pinta: dejarían de tener alfa 1 */
        const double v = bp_eje(inv.d, (double)(y - dy + w->info->en_y) + 0.5, inv.f);
        if (y - dy < p->dy0 || y - dy >= p->dy1 || v < 0.0 || v > 1.0) continue;
        if (!bp_recorte_dentro(rec, w->dx0 + t->a, w->dx0 + t->b, y - dy, y - dy + 1)) return false;
    }
    const size_t m = (size_t)(t->xb - t->xa) * 4u;
    float *fila[2] = {mem, mem + m}, *sale = mem + 2u * m, *h[2] = {aparte, aparte ? aparte + 4u * (size_t)n : NULL};
    int64_t cual[2] = {-1, -1}, estirada[2] = {-1, -1};
    bool ejes = vector && aparte && n >= 8 && w->step_y < BP_DIRECTA_PASO;
    unsigned cuenta[2] = {0, 0};
    for (int y = y0; y < y1; y++) {
        uint8_t *d = bytes + (size_t)y * (size_t)ancho * 4u;
        const double v = bp_eje(inv.d, (double)(y - dy + w->info->en_y) + 0.5, inv.f);
        if (y - dy < p->dy0 || y - dy >= p->dy1 || v < 0.0 || v > 1.0) {
            for (int j = 0; j < ancho; j++) memcpy(d + 4 * (size_t)j, fondo, 4);
            continue;
        }
        for (int j = 0; j < x0; j++) memcpy(d + 4 * (size_t)j, fondo, 4);
        for (int j = x0 + n; j < ancho; j++) memcpy(d + 4 * (size_t)j, fondo, 4);
        const double sy = bp_fija((1.0 - v) * (double)w->native_h);
        const double fy = sy - 0.5;
        const int64_t ya = (int64_t)floor(fy);
        const int64_t ys[2] = {bp_sujetar(ya, w->native_h), bp_sujetar(ya + 1, w->native_h)};
        if (cual[0] != ys[0]) {
            if (cual[1] == ys[0]) { /* la de abajo pasa arriba, con su fila estirada */
                float *f = fila[0], *g = h[0];
                const int64_t e = estirada[0];
                fila[0] = fila[1];
                fila[1] = f;
                h[0] = h[1];
                h[1] = g;
                estirada[0] = estirada[1];
                estirada[1] = e;
                cual[1] = cual[0];
                cual[0] = ys[0];
            } else {
                bp_fila_rgba(w, ys[0], t->xa, t->xb, fila[0]);
                cual[0] = ys[0];
            }
        }
        int k = 0;
        if (ys[1] != ys[0]) {
            if (cual[1] != ys[1]) {
                bp_fila_rgba(w, ys[1], t->xa, t->xb, fila[1]);
                cual[1] = ys[1];
            }
            k = 1;
        }
        for (int j = 0; ejes && j <= k; j++) {
            if (estirada[j] == cual[j]) continue;
            bp_directa_estirar(t, fila[j], n, h[j]);
            estirada[j] = cual[j];
        }
        bp_directa_fila(t, fila[0], fila[k], ejes ? h[0] : NULL, ejes ? h[k] : NULL, (float)(fy - (double)ya), n, umbral, sale, conv,
                        d + 4 * (size_t)x0, cuenta);
        if (ejes && cuenta[0] >= 256u && 4u * cuenta[1] > cuenta[0]) ejes = false; /* demasiados empates: la cuenta de siempre es más barata */
    }
    return true;
}

/* Una reducida y girada un cuarto de vuelta, al plan: cada franja pintará sus filas con el bucle que la pintaría entera. */
static bool bp_cuarto_guardar(const bp_mask_worker_args *comun, int dy0, int dy1) {
    const bp_mat inv = comun->inv_ctm;
    const bool recta = comun->info->bpc == 1 && inv.b == 0.0 && inv.c == 0.0; /* bp_bits_se_espera */
    if (!(recta || (inv.a == 0.0 && inv.d == 0.0)) || !bp_reducida(comun->step_x, comun->step_y)) return false;
    const bp_filas_tarea t = {.w = *comun, .bucle = BP_BUCLE_NORMAL, .a = 0, .b = comun->dx1 - comun->dx0};
    const bp_fina_plan fina = {0};
    if (!bp_imagen_guardar(&t, NULL, &fina, dy0, dy1, 0)) return false;
    bp_img_captura->plan->cuarto = true;
    return true;
}

/* La pinta bp_area_obrero, o va al plan. false sin pintar nada si no hay memoria. */
static bool bp_area_filas(const bp_mask_worker_args *comun, bp_bucle bucle, int dy0, int dy1, int nt) {
    const bp_mat inv = comun->inv_ctm;
    const int ancho = comun->dx1 - comun->dx0;
    const int64_t w = comun->native_w;
    int32_t *cols = (int32_t *)malloc((size_t)ancho * (2u * sizeof(int32_t) + 3u * sizeof(float)));
    if (!cols) return false;
    float *pesos = (float *)(void *)(cols + 2 * (size_t)ancho);
    int a = 0, b = 0;
    int64_t xa = w, xb = 0;
    for (int i = 0; i < ancho; i++) {
        const double u = bp_eje(inv.a, (double)(comun->dx0 + comun->info->en_x + i) + 0.5, inv.e);
        if (u < 0.0 || u > 1.0) continue; /* los que caen en la imagen van seguidos */
        if (b == 0) a = i;
        b = i + 1;
        int64_t x0;
        const int c = bp_area_eje(bp_fija(u * (double)w), comun->step_x, w, &x0, pesos + 3 * (size_t)i);
        cols[2 * i] = (int32_t)x0;
        cols[2 * i + 1] = c;
        if (x0 < xa) xa = x0;
        if (x0 + c > xb) xb = x0 + c;
    }
    if (a >= b) {
        free(cols);
        return true;
    }
    for (int i = a; i < b; i++) cols[2 * i] -= (int32_t)xa;
    const bp_fina_plan fina = bp_fina_preparar(comun, a, b - a);
    const size_t suya = (size_t)(xb - xa) * 4u + (size_t)(b - a) * 16u, por = suya + bp_fina_por(&fina);
    const bp_filas_tarea una = {*comun, true, bucle, cols, NULL, pesos, xa, xb, a, b, NULL, {0}};
    float *mem = NULL;
    if (bp_img_captura ? !bp_imagen_guardar(&una, cols, &fina, dy0, dy1, por) : !(mem = (float *)malloc((size_t)nt * por * sizeof(float)))) {
        free(fina.cols);
        free(cols);
        return false;
    }
    if (bp_img_captura) return true; /* todo es ya del plan */
    bp_filas_tarea ta[32];
    for (int t = 0; t < nt; t++) {
        ta[t] = una;
        ta[t].mem = mem + (size_t)t * por;
        ta[t].fina = bp_fina_del_hilo(&fina, ta[t].mem + suya);
        ta[t].w.y_start = dy0 + (int)((int64_t)(dy1 - dy0) * t / nt);
        ta[t].w.y_end = dy0 + (int)((int64_t)(dy1 - dy0) * (t + 1) / nt);
    }
    bp_lanzar(bp_area_obrero, ta, sizeof(ta[0]), nt);
    free(mem);
    free(fina.cols);
    free(cols);
    return true;
}

/* bp_render_normal_worker y bp_render_masked_worker para una imagen con los ejes en los de la página: sin reducción, si no hay
 * clave de color que mezclar; con ella, las de bp_paleta_reducida. comun lleva la imagen; filas [dy0, dy1) en nt hilos.
 * bucle: el que la pintaría. false sin pintar nada si no se puede. */
static bool bp_imagen_filas(const bp_mask_worker_args *comun, bp_bucle bucle, int dy0, int dy1, int nt) {
    const bp_mat inv = comun->inv_ctm;
    if (bp_reducida(comun->step_x, comun->step_y)) return !bp_img_captura && bp_paleta_reducida(comun, bucle, dy0, dy1, nt);
    const bool cerca = bp_ampliada_nitida(comun->info);
    if (BP_SUMA4_ORDEN == 0 && !cerca) return false; /* no se sabe repetir la cuenta: la hace quien la hacía */
    const int ancho = comun->dx1 - comun->dx0;
    const int64_t w = comun->native_w;
    if (inv.b != 0.0 || inv.c != 0.0 || (comun->colorkey && !cerca)) return false;
    if (w > INT32_MAX || ancho <= 0 || dy1 <= dy0) return false;
    if (bp_nitida_por_area(comun->info, comun->step_x, comun->step_y)) return bp_area_filas(comun, bucle, dy0, dy1, nt);
    int32_t *cols = (int32_t *)malloc((size_t)ancho * (2u * sizeof(int32_t) + sizeof(float)));
    if (!cols) return false;
    float *tx = (float *)(void *)(cols + 2 * (size_t)ancho);
    int a = ancho, b = 0;
    int64_t xa = w, xb = 0;
    for (int i = 0; i < ancho; i++) {
        const double u = bp_eje(inv.a, (double)(comun->dx0 + comun->info->en_x + i) + 0.5, inv.e);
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
    const bp_fina_plan fina = bp_fina_preparar(comun, a, b - a);
    const size_t suya = (size_t)(xb - xa) * 8u + (size_t)(b - a) * 4u, por = suya + bp_fina_por(&fina);
    if (bp_img_captura) {
        const bp_filas_tarea t = {*comun, cerca, bucle, cols, tx, NULL, xa, xb, a, b, NULL, {0}};
        if (bp_imagen_guardar(&t, cols, &fina, dy0, dy1, por)) return true;
        free(fina.cols);
        free(cols);
        return false;
    }
    float *mem = (float *)malloc((size_t)nt * por * sizeof(float));
    if (!mem) {
        free(fina.cols);
        free(cols);
        return false;
    }
    bp_filas_tarea ta[32];
    for (int t = 0; t < nt; t++) {
        float *const suyo = mem + (size_t)t * por;
        ta[t] = (bp_filas_tarea){*comun, cerca, bucle, cols, tx, NULL, xa, xb, a, b, suyo, bp_fina_del_hilo(&fina, suyo + suya)};
        ta[t].w.y_start = dy0 + (int)((int64_t)(dy1 - dy0) * t / nt);
        ta[t].w.y_end = dy0 + (int)((int64_t)(dy1 - dy0) * (t + 1) / nt);
    }
    bp_lanzar(bp_filas_obrero, ta, sizeof(ta[0]), nt);
    free(mem);
    free(fina.cols);
    free(cols);
    return true;
}

/* ==================== Giradas o inclinadas, sin reducir ==================== */

typedef struct bp_girada_tarea {
    bp_mask_worker_args w;
    bool cerca;            /* la muestra en la que cae, sin mezclar */
    bp_bucle bucle;
    float *tabla;          /* las muestras [xa, xb) x [ya, yb), en RGBA: las del cuadro que se está pintando */
    int64_t xa, xb, ya, yb;
    float *mem;            /* una fila de salida */
} bp_girada_tarea;

/* Se pinta por cuadros de este lado: sus muestras caben en la caché. */
#define BP_GIRADA_LADO 128
/* Lo que se añade por cada lado a las muestras en las que cae un cuadro: la vecina con que se mezcla, y el redondeo. */
#define BP_GIRADA_ORILLA 2

/* Las muestras, por ejes, en las que caen las esquinas del rectángulo de píxeles [x0, x1) x [y0, y1) de la superficie. */
static void bp_girada_esquinas(const bp_mask_worker_args *w, int x0, int x1, int y0, int y1, double p[4][2]) {
    for (int k = 0; k < 4; k++) { /* dando la vuelta */
        double *q = p[k];
        bp_mat_apply(w->inv_ctm, (k == 1 || k == 2 ? x1 : x0) + w->info->en_x, (k & 2 ? y1 : y0) + w->info->en_y, &q[0], &q[1]);
        q[0] *= (double)w->native_w;
        q[1] = (1.0 - q[1]) * (double)w->native_h;
    }
}

/* Las muestras de [0, n) a las que llega lo que va de lo a hi. */
static void bp_girada_tramo(double lo, double hi, int64_t n, int64_t *a, int64_t *b) {
    *a = bp_sujetar((int64_t)floor(bp_clampd(lo, 0.0, (double)n)) - BP_GIRADA_ORILLA, n);
    *b = bp_sujetar((int64_t)floor(bp_clampd(hi, 0.0, (double)n)) + BP_GIRADA_ORILLA, n) + 1;
}

/* Convierte las del cuadro de esquinas p: de cada fila, el tramo en el que cae. */
static void bp_girada_tabla(bp_girada_tarea *t, double p[4][2]) {
    double lo[2] = {INFINITY, INFINITY}, hi[2] = {-INFINITY, -INFINITY};
    for (int k = 0; k < 4; k++) {
        for (int e = 0; e < 2; e++) {
            lo[e] = fmin(lo[e], p[k][e]);
            hi[e] = fmax(hi[e], p[k][e]);
        }
    }
    bp_girada_tramo(lo[0], hi[0], t->w.native_w, &t->xa, &t->xb);
    bp_girada_tramo(lo[1], hi[1], t->w.native_h, &t->ya, &t->yb);
    for (int64_t y = t->ya; y < t->yb; y++) {
        /* las filas de los extremos valen por todas las que se sujetan a ellas */
        const double de = y == 0 ? -INFINITY : (double)(y - BP_GIRADA_ORILLA), hasta = y == t->w.native_h - 1 ? INFINITY : (double)(y + BP_GIRADA_ORILLA + 1);
        double a = INFINITY, b = -INFINITY;
        for (int k = 0; k < 4; k++) { /* cada lado, entre las filas de y */
            const double *q = p[k], *r = p[(k + 1) & 3];
            if (fmax(q[1], r[1]) < de || fmin(q[1], r[1]) > hasta) continue;
            const double alto = r[1] - q[1];
            for (int e = 0; e < 2; e++) {
                const double f = bp_clampd(e ? r[1] : q[1], de, hasta), x = alto == 0.0 ? (e ? r[0] : q[0]) : q[0] + (r[0] - q[0]) * ((f - q[1]) / alto);
                a = fmin(a, x);
                b = fmax(b, x);
            }
        }
        if (a > b) continue;
        int64_t xa, xb;
        bp_girada_tramo(a, b, t->w.native_w, &xa, &xb);
        if (xa < t->xa) xa = t->xa;
        if (xb > t->xb) xb = t->xb;
        if (xa < xb) bp_fila_rgba(&t->w, y, xa, xb, t->tabla + ((size_t)(y - t->ya) * (size_t)(t->xb - t->xa) + (size_t)(xa - t->xa)) * 4u);
    }
}

/* Los píxeles [i0, i1) de la fila dy, que caen todos en la imagen y a más de una muestra de su borde: las mismas cuentas que en
 * bp_girada_cuadro, sin sujetar nada. */
static inline __attribute__((always_inline)) void bp_girada_dentro(const bp_girada_tarea *t, int i0, int i1, double ku, double kv, bp_bucle bucle) {
    const bp_mask_worker_args *w = &t->w;
    const bp_mat inv = w->inv_ctm;
    const double iw = (double)w->native_w, ih = (double)w->native_h;
    const ptrdiff_t paso = (ptrdiff_t)(t->xb - t->xa) * 4;
    const float *const base = t->tabla - (ptrdiff_t)t->ya * paso - (ptrdiff_t)t->xa * 4;
    float *o = t->mem;
    for (int i = i0; i < i1; i++, o += 4) {
        const double px = (double)(w->dx0 + w->info->en_x + i) + 0.5;
        const double fx = bp_fija(bp_eje(inv.a, px, ku) * iw) - 0.5, fy = bp_fija((1.0 - bp_eje(inv.b, px, kv)) * ih) - 0.5;
        const int32_t ix = (int32_t)fx, iy = (int32_t)fy; /* positivos: lo mismo que floor */
        const float *const arriba = base + (ptrdiff_t)iy * paso + (ptrdiff_t)ix * 4, *const abajo = arriba + paso;
        bp_v4f p00, p10, p01, p11;
        memcpy(&p00, arriba, sizeof(p00));
        memcpy(&p10, arriba + 4, sizeof(p10));
        memcpy(&p01, abajo, sizeof(p01));
        memcpy(&p11, abajo + 4, sizeof(p11));
        const bp_v4f r = bp_bilineal4(p00, p10, p01, p11, (float)(fx - (double)ix), (float)(fy - (double)iy), bucle);
        memcpy(o, &r, sizeof(r));
    }
}

/* Las coordenadas, con los redondeos de bp_mat_apply en esos bucles: lo que no depende de la columna se calcula fuera. entero: el
 * cuadro vale para bp_girada_dentro. */
static void bp_girada_cuadro(const bp_girada_tarea *t, int i0, int i1, int y0, int y1, bool entero) {
    const bp_mask_worker_args *w = &t->w;
    const bp_mat inv = w->inv_ctm;
    const int64_t iw = w->native_w, ih = w->native_h;
    const size_t paso = (size_t)(t->xb - t->xa) * 4u;
    for (int dy = y0; dy < y1; dy++) {
        const double py = (double)(dy + w->info->en_y) + 0.5, ku = bp_eje(inv.c, py, inv.e), kv = bp_eje(inv.d, py, inv.f);
        const uint8_t *dentro = w->dentro ? w->dentro + (size_t)dy * (size_t)w->surf->w + (size_t)w->dx0 : NULL;
        if (entero && !(dentro && memchr(dentro + i0, 0, (size_t)(i1 - i0)))) {
            if (t->bucle == BP_BUCLE_NORMAL) bp_girada_dentro(t, i0, i1, ku, kv, BP_BUCLE_NORMAL);
            else if (t->bucle == BP_BUCLE_MASCARA) bp_girada_dentro(t, i0, i1, ku, kv, BP_BUCLE_MASCARA);
            else bp_girada_dentro(t, i0, i1, ku, kv, BP_BUCLE_TABLA);
            bp_poner_fila(w, i0, dy, i1 - i0, t->mem);
            continue;
        }
        int hay = 0; /* los que ya están en mem, justo antes de i */
        for (int i = i0; i <= i1; i++) {
            bool pinta = false;
            double u = 0.0, v = 0.0;
            if (i < i1 && (!dentro || dentro[i])) {
                const double px = (double)(w->dx0 + w->info->en_x + i) + 0.5;
                u = bp_eje(inv.a, px, ku);
                v = bp_eje(inv.b, px, kv);
                if (dentro) {
                    u = bp_clampd(u, 0.0, 1.0);
                    v = bp_clampd(v, 0.0, 1.0);
                }
                pinta = !(u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0);
            }
            if (!pinta) {
                if (hay) bp_poner_fila(w, i - hay, dy, hay, t->mem);
                hay = 0;
                continue;
            }
            const float mascara = w->fina ? bp_mask_fina(w, u, v) : 1.0f;
            if (!(mascara > 0.0f)) { /* no se ve: ocupa su sitio, para que bp_componer_fila haga los mismos grupos de cuatro */
                memset(t->mem + 4 * (size_t)hay++, 0, 4u * sizeof(float));
                continue;
            }
            const double sx = bp_fija(u * (double)iw), sy = bp_fija((1.0 - v) * (double)ih);
            const double fx = t->cerca ? sx : sx - 0.5, fy = t->cerca ? sy : sy - 0.5;
            const int64_t ix = (int64_t)floor(fx), iy = (int64_t)floor(fy);
            const float *arriba = t->tabla + (size_t)(bp_sujetar(iy, ih) - t->ya) * paso;
            const size_t c0 = 4u * (size_t)(bp_sujetar(ix, iw) - t->xa);
            bp_v4f r;
            memcpy(&r, arriba + c0, sizeof(r));
            if (!t->cerca) {
                const float *abajo = t->tabla + (size_t)(bp_sujetar(iy + 1, ih) - t->ya) * paso;
                const size_t c1 = 4u * (size_t)(bp_sujetar(ix + 1, iw) - t->xa);
                bp_v4f p10, p01, p11;
                memcpy(&p10, arriba + c1, sizeof(p10));
                memcpy(&p01, abajo + c0, sizeof(p01));
                memcpy(&p11, abajo + c1, sizeof(p11));
                r = bp_bilineal4(r, p10, p01, p11, (float)(fx - (double)ix), (float)(fy - (double)iy), t->bucle);
            }
            if (w->fina && r[3] > 0.0f) r[3] *= mascara;
            memcpy(t->mem + 4 * (size_t)hay++, &r, sizeof(r));
        }
    }
}

/* ¿Pinta algo la imagen en ese cuadro, de esquinas p? */
static bool bp_girada_toca(const bp_mask_worker_args *w, int i0, int i1, int y0, int y1, double p[4][2]) {
    for (int dy = y0; w->dentro && dy < y1; dy++) {
        const uint8_t *d = w->dentro + (size_t)dy * (size_t)w->surf->w + (size_t)w->dx0;
        for (int i = i0; i < i1; i++) if (d[i]) return true;
    }
    if (w->dentro) return false;
    const double n[2] = {(double)w->native_w, (double)w->native_h};
    for (int e = 0; e < 2; e++) {
        if (fmax(fmax(p[0][e], p[1][e]), fmax(p[2][e], p[3][e])) < -1.0 || fmin(fmin(p[0][e], p[1][e]), fmin(p[2][e], p[3][e])) > n[e] + 1.0) return false;
    }
    return true;
}

static void *bp_girada_obrero(void *arg) {
    bp_girada_tarea *t = (bp_girada_tarea *)arg;
    const bp_mask_worker_args *w = &t->w;
    const int n = w->dx1 - w->dx0;
    for (int y0 = w->y_start; y0 < w->y_end; y0 += BP_GIRADA_LADO) {
        const int y1 = w->y_end - y0 < BP_GIRADA_LADO ? w->y_end : y0 + BP_GIRADA_LADO;
        for (int i0 = 0; i0 < n; i0 += BP_GIRADA_LADO) {
            const int i1 = n - i0 < BP_GIRADA_LADO ? n : i0 + BP_GIRADA_LADO;
            double p[4][2];
            bp_girada_esquinas(w, w->dx0 + i0, w->dx0 + i1, y0, y1, p);
            if (!bp_girada_toca(w, i0, i1, y0, y1, p)) continue;
            bp_girada_tabla(t, p);
            bool entero = !t->cerca && !w->fina && w->native_w < INT32_MAX && w->native_h < INT32_MAX;
            for (int k = 0; k < 4; k++)
                entero = entero && p[k][0] >= 1.0 && p[k][0] <= (double)(w->native_w - 1) && p[k][1] >= 1.0 && p[k][1] <= (double)(w->native_h - 1);
            bp_girada_cuadro(t, i0, i1, y0, y1, entero);
        }
    }
    return NULL;
}

/* ==================== Giradas un cuarto de vuelta y reducidas ==================== */

/* Lo que bp_render_normal_worker pinta de una imagen girada un cuarto de vuelta justo, con las mismas sumas. Las columnas de cada caja
 * dependen solo de la fila de la hoja, y sus filas, solo de la columna: se calculan una vez. Y como una fila de la hoja baja por una
 * columna de la imagen, va por teselas: así, las muestras de una fila de la imagen se leen juntas. */
enum { BP_CUARTO_ALTO = 16, BP_CUARTO_ANCHO = 64 };

static bool bp_cuarto_filas(const bp_norm_worker_args *n, bp_cmyk_visto *vistos, bool perfil) {
    const bp_mat inv = n->inv_ctm;
    const bp_image_info *info = n->info;
    const int64_t iw = info->img_w, ih = info->img_h;
    /* Con saltos, las cajas las lee bp_norm_saltos. Con /ca, bp_render_normal_worker: el compilador junta su media con la mezcla y por
     * filas puede redondear distinto. Sin él, estas muestras son todas opacas y no hay mezcla. */
    if (inv.a != 0.0 || inv.d != 0.0 || !(n->step_x < 14.0) || !(n->step_y < 14.0) || !(n->alpha >= 1.0f)) return false;
    const bp_mask_worker_args w = {.info = info, .alpha = n->alpha, .bm = n->bm, .surf = n->surf, .dx0 = n->dx0};
    for (int dy = n->y_start; dy < n->y_end; dy += BP_CUARTO_ALTO) {
        const int alto = n->y_end - dy < BP_CUARTO_ALTO ? n->y_end - dy : BP_CUARTO_ALTO;
        bp_caja_muestras c[BP_CUARTO_ALTO];
        bool toca[BP_CUARTO_ALTO];
        for (int j = 0; j < alto; j++) {
            const double u = bp_eje(inv.c, (double)(dy + j + info->en_y) + 0.5, inv.e);
            toca[j] = n->dentro || (u >= 0.0 && u <= 1.0);
            c[j] = bp_caja_de(bp_fija(bp_clampd(u, 0.0, 1.0) * (double)iw), 0.0, n->step_x, n->step_y, iw, ih);
        }
        for (int dx = n->dx0; dx < n->dx1; dx += BP_CUARTO_ANCHO) {
            const int ancho = n->dx1 - dx < BP_CUARTO_ANCHO ? n->dx1 - dx : BP_CUARTO_ANCHO;
            float px[BP_CUARTO_ALTO][BP_CUARTO_ANCHO][4];
            for (int i = 0; i < ancho; i++) {
                const double v = bp_eje(inv.b, (double)(dx + i + info->en_x) + 0.5, inv.f);
                const bool fuera = !n->dentro && !(v >= 0.0 && v <= 1.0);
                const bp_caja_muestras f = bp_caja_de(0.0, bp_fija((1.0 - bp_clampd(v, 0.0, 1.0)) * (double)ih), n->step_x, n->step_y, iw, ih);
                for (int j = 0; j < alto; j++) {
                    px[j][i][3] = 0.0f;
                    if (fuera || !toca[j] || (n->dentro && !n->dentro[(size_t)(dy + j) * (size_t)n->surf->w + (size_t)(dx + i)])) continue;
                    c[j].y0 = f.y0;
                    c[j].y1 = f.y1;
                    c[j].paso_y = f.paso_y;
                    bp_v4f s;
                    float suma[4];
                    const int cnt = vistos ? bp_caja_cmyk(n->raw, n->row_bytes, info, vistos, &c[j], suma)
                                    : perfil ? bp_caja_perfil(n->raw, n->row_bytes, info, NULL, &c[j], suma)
                                             : bp_caja_tabla(n->raw, n->row_bytes, info, NULL, &c[j], suma);
                    memcpy(&s, suma, sizeof(s));
                    if (cnt > 0 && suma[3] > 0.0f) bp_media_fila(cnt, s, px[j][i], BP_BUCLE_NORMAL);
                }
            }
            for (int j = 0; j < alto; j++) {
                for (int i = 0, de; i < ancho; i++) {
                    if (!(px[j][i][3] > 0.0f)) continue;
                    for (de = i; i < ancho && px[j][i][3] > 0.0f; i++) {}
                    bp_poner_fila(&w, dx - n->dx0 + de, dy + j, i - de, px[j][de]);
                }
            }
        }
    }
    return true;
}

/* Cuántos píxeles de las filas [dy0, dy1) pinta bp_girada_obrero, más o menos: de una imagen girada puede asomar solo una esquina. */
static uint64_t bp_girada_ven(const bp_mask_worker_args *w, int dy0, int dy1) {
    const bp_mat inv = w->inv_ctm;
    uint64_t ven = 0;
    for (int dy = dy0; dy < dy1; dy++) {
        if (w->dentro) {
            const uint8_t *dentro = w->dentro + (size_t)dy * (size_t)w->surf->w;
            for (int dx = w->dx0; dx < w->dx1; dx++) ven += dentro[dx] != 0;
            continue;
        }
        const double py = (double)(dy + w->info->en_y) + 0.5, k[2] = {inv.a, inv.b}, c[2] = {inv.c * py + inv.e, inv.d * py + inv.f};
        double de = (double)(w->dx0 + w->info->en_x), a = (double)(w->dx1 + w->info->en_x);
        for (int e = 0; e < 2; e++) { /* 0 <= k x + c <= 1 */
            if (k[e] == 0.0) {
                if (c[e] < 0.0 || c[e] > 1.0) a = de;
                continue;
            }
            const double p = -c[e] / k[e], q = (1.0 - c[e]) / k[e];
            de = fmax(de, fmin(p, q));
            a = fmin(a, fmax(p, q));
        }
        if (a > de) ven += (uint64_t)(a - de);
    }
    return ven;
}

/* Lo de bp_imagen_filas para una imagen girada: por cuadros, las muestras de cada uno en una tabla, y de ahí los cuatro canales a la
 * vez. false sin pintar nada si no se puede o no compensa. */
static bool bp_imagen_girada(const bp_mask_worker_args *comun, bp_bucle bucle, int dy0, int dy1, int nt) {
    const bp_mat inv = comun->inv_ctm;
    const bool cerca = bp_ampliada_nitida(comun->info);
    const int64_t w = comun->native_w, h = comun->native_h;
    const int n = comun->dx1 - comun->dx0;
    if ((inv.b == 0.0 && inv.c == 0.0) || bp_reducida(comun->step_x, comun->step_y)) return false;
    if ((BP_SUMA4_ORDEN == 0 || comun->colorkey) && !cerca) return false;
    if (bp_nitida_por_area(comun->info, comun->step_x, comun->step_y) || w <= 0 || h <= 0 || n <= 0 || dy1 <= dy0) return false;
    bp_girada_tarea t = {.w = *comun, .cerca = cerca, .bucle = bucle};
    double p[4][2], lo[2] = {(double)w, (double)h}, hi[2] = {0.0, 0.0}, muestras = 1.0;
    bp_girada_esquinas(comun, comun->dx0, comun->dx1, dy0, dy1, p);
    for (int e = 0; e < 2; e++) {
        for (int k = 0; k < 4; k++) {
            lo[e] = fmin(lo[e], bp_clampd(p[k][e], 0.0, e ? (double)h : (double)w));
            hi[e] = fmax(hi[e], bp_clampd(p[k][e], 0.0, e ? (double)h : (double)w));
        }
        muestras *= hi[e] - lo[e] + 2.0 * BP_GIRADA_ORILLA;
    }
    /* sin la tabla, cada píxel convierte la suya o las cuatro que mezcla */
    if (!bp_img_captura && muestras > (cerca ? 1.0 : 4.0) * (double)bp_girada_ven(comun, dy0, dy1)) return false;
    /* las que coge un cuadro, en su sitio más alto y más ancho */
    const double lado = BP_GIRADA_LADO, sobra = 2.0 * BP_GIRADA_ORILLA + 3.0;
    const size_t cw = (size_t)fmin((fabs(inv.a) + fabs(inv.c)) * lado * (double)w + sobra, (double)w);
    const size_t ch = (size_t)fmin((fabs(inv.b) + fabs(inv.d)) * lado * (double)h + sobra, (double)h);
    const size_t tabla = cw * ch * 4u, por = tabla + (size_t)BP_GIRADA_LADO * 4u;
    if (bp_img_captura) { /* cada franja pintará sus filas */
        const bp_filas_tarea una = {.w = *comun, .cerca = cerca, .bucle = bucle, .a = 0, .b = n};
        const bp_fina_plan fina = {0};
        if (!bp_imagen_guardar(&una, NULL, &fina, dy0, dy1, por)) return false;
        bp_img_captura->plan->girada = true;
        return true;
    }
    float *const mem = (float *)malloc((size_t)nt * por * sizeof(float));
    if (!mem) return false;
    bp_girada_tarea ta[32];
    for (int k = 0; k < nt; k++) {
        ta[k] = t;
        ta[k].tabla = mem + (size_t)k * por;
        ta[k].mem = ta[k].tabla + tabla;
        ta[k].w.y_start = dy0 + (int)((int64_t)(dy1 - dy0) * k / nt);
        ta[k].w.y_end = dy0 + (int)((int64_t)(dy1 - dy0) * (k + 1) / nt);
    }
    bp_lanzar(bp_girada_obrero, ta, sizeof(ta[0]), nt);
    free(mem);
    return true;
}

/* ==================== Un JPEG muy reducido o con perfil, por filas ==================== */

/* Con más muestras por píxel que BP_CAJA_MAX_PASO, o con el color de un perfil o Cal, la imagen es de bp_render_normal_worker. Las de una
 * fila de la página están en unas filas seguidas de la imagen: se convierten esas de los planos, se pinta la fila, y a la siguiente. */
typedef struct bp_lejos_tarea {
    bp_norm_worker_args w; /* sin raw */
    const stbi_kripta_planos *jpeg;
    uint8_t *mem;          /* las filas, y detrás lo que pide stbi_kripta_filas */
    size_t filas;          /* lo que ocupan */
} bp_lejos_tarea;

/* Las filas [r[0], r[1]) de la imagen que puede leer la fila dy de la página. A saltos se lee hasta un salto más allá de la caja
 * (bp_corrimiento). Con una matriz casi alineada v cambia a lo largo de la fila: se miran sus dos puntas. Y una fila más por cada lado,
 * por si el último bit de v sale otro. */
static void bp_lejos_filas(const bp_norm_worker_args *w, int dy, int64_t r[2]) {
    const int64_t iw = w->info->img_w, ih = w->info->img_h;
    r[0] = ih;
    r[1] = 0;
    for (int i = 0; i < 2; i++) {
        double u, v;
        bp_mat_apply(w->inv_ctm, (double)((i ? w->dx1 - 1 : w->dx0) + w->info->en_x) + 0.5, (double)(dy + w->info->en_y) + 0.5, &u, &v);
        const bp_caja_muestras c = bp_caja_de(0.0, (1.0 - bp_clampd(v, 0.0, 1.0)) * (double)ih, w->step_x, w->step_y, iw, ih);
        const int64_t a = c.y0 - 1, b = c.y1 + c.paso_y + 1;
        if (a < r[0]) r[0] = a < 0 ? 0 : a;
        if (b > r[1]) r[1] = b > ih ? ih : b;
    }
}

static void *bp_lejos_obrero(void *arg) {
    const bp_lejos_tarea *t = (const bp_lejos_tarea *)arg;
    const size_t fila = t->w.row_bytes;
    const int n = t->w.y_end - t->w.y_start;
    int64_t hay0 = 0, hay1 = 0; /* las que están en mem */
    for (int k = 0; k < n; k++) { /* hacia abajo en la imagen, y así las que comparte con la fila de antes no se convierten otra vez */
        const int dy = t->w.inv_ctm.d < 0.0 ? t->w.y_start + k : t->w.y_end - 1 - k;
        int64_t r[2];
        bp_lejos_filas(&t->w, dy, r);
        if (r[0] >= hay0 && r[0] < hay1) memmove(t->mem, t->mem + (size_t)(r[0] - hay0) * fila, (size_t)(hay1 - r[0]) * fila);
        else hay1 = r[0];
        hay0 = r[0];
        if (r[1] > hay1) {
            stbi_kripta_filas(t->jpeg, (int)hay1, (int)r[1], t->mem + (size_t)(hay1 - hay0) * fila, t->mem + t->filas);
            hay1 = r[1];
        }
        bp_norm_worker_args w = t->w;
        w.raw = (const uint8_t *)((uintptr_t)t->mem - (uintptr_t)hay0 * (uintptr_t)fila); /* donde empezaría la imagen */
        w.y_start = dy;
        w.y_end = dy + 1;
        bp_render_normal_worker(&w);
    }
    return NULL;
}

/* Pinta w, sin raw, de los planos de su JPEG: lo mismo que bp_render_normal_worker con la imagen entera. false sin pintar nada si no
 * se puede. */
static bool bp_imagen_lejos(const bp_norm_worker_args *w, const stbi_kripta_planos *jpeg, int hilos, double lecturas) {
    const int64_t ih = w->info->img_h;
    const int dst_h = w->y_end - w->y_start;
    if (!bp_reducida(w->step_x, w->step_y) || dst_h <= 0 || w->dx1 <= w->dx0) return false;
    int64_t caben = 0; /* filas de la imagen a la vez, como mucho */
    for (int dy = w->y_start; dy < w->y_end; dy++) {
        int64_t r[2];
        bp_lejos_filas(w, dy, r);
        if (r[1] - r[0] > caben) caben = r[1] - r[0];
    }
    int nt = bp_imagen_hilos(hilos, dst_h, lecturas + (double)w->info->img_w * (double)ih);
    while (nt > 1 && 2 * nt * caben > ih) nt--; /* entre todos, media imagen */
    const size_t filas = (size_t)caben * w->row_bytes + 8u, sitio = (filas + stbi_kripta_sitio(jpeg) + 63u) & ~(size_t)63u;
    uint8_t *mem = (uint8_t *)malloc((size_t)nt * sitio);
    if (!mem) return false;
    bp_lejos_tarea ta[32];
    for (int t = 0; t < nt; t++) {
        ta[t] = (bp_lejos_tarea){*w, jpeg, mem + (size_t)t * sitio, filas};
        ta[t].w.y_start = w->y_start + (int)((int64_t)dst_h * t / nt);
        ta[t].w.y_end = w->y_start + (int)((int64_t)dst_h * (t + 1) / nt);
    }
    bp_lanzar(bp_lejos_obrero, ta, sizeof(ta[0]), nt);
    free(mem);
    return true;
}
