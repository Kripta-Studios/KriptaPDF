/* SPDX-License-Identifier: AGPL-3.0-only */
/* Rellenos de pocas aristas: las letras de una cadena y casi todo lo demás (Kripta Studios, 2026-12-25). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/dibujo/bp_rast.c lo incluye tras barrido_subfila.
 *
 * scanline_fill_worker recorre en cada subfila todas las aristas activas, y las de una letra duran una o dos filas: en una
 * cadena casi todo es recorrer listas. Aquí manda la arista: cada una deja sus cortes en las subfilas que cruza, y después cada
 * subfila ordena los suyos. Las aristas llegan en el orden del trayecto, letra tras letra, y así los cortes casi vienen en orden.
 *
 * Los mismos bits que scanline_fill_worker: el corte es la misma cuenta, y se ordenan igual, por x y, a igual x, por la fila en
 * que empieza la arista y su sitio en el trayecto (ordenar_aristas). La clave de un corte es un entero: los bits de x, que es
 * positiva, y detrás ese desempate y el sentido. tests/dibujo/relleno_letras.c compara los dos caminos. */
enum {
    LETRAS_ARISTAS = 8192,    /* en 13 bits */
    LETRAS_FILAS = 1 << 18,   /* en los 18 de delante */
    LETRAS_CORTES = 1 << 19,
};

/* false si están demasiado desordenados. */
static inline bool letras_ordenar(uint64_t *k, int n) {
    int64_t presu = 8 * (int64_t)n + 64;
    for (int i = 1; i < n; i++) {
        const uint64_t v = k[i];
        int j = i - 1;
        if (k[j] <= v) continue;
        do {
            k[j + 1] = k[j];
            j--;
        } while (j >= 0 && k[j] > v);
        k[j + 1] = v;
        presu -= i - 1 - j;
        if (presu < 0) return false;
    }
    return true;
}

/* barrido_subfila con los cortes en claves y toda la anchura. */
static inline void letras_subfila(const uint64_t *k, int n, int winding, bool even_odd, int w, float *row_cov, int *min_tx,
                                  int *max_tx) {
    const int mascara = even_odd ? 1 : -1;
    bool dentro = (winding & mascara) != 0;
    float x0 = 0.0f;
    for (int i = 0; i <= n; i++) {
        float x;
        bool ahora = false;
        if (i < n) {
            const uint32_t bits = (uint32_t)(k[i] >> 32);
            memcpy(&x, &bits, sizeof(x));
            winding += (k[i] & 1u) ? 1 : -1;
            ahora = (winding & mascara) != 0;
        } else {
            x = (float)w;
        }
        if (ahora == dentro) continue;
        if (!dentro) {
            x0 = x;
            dentro = true;
            continue;
        }
        dentro = false;
        const double sx0 = x0, sx1 = x;
        if (!(sx1 > sx0)) continue;
        const int ix0 = (int)sx0, ix1 = (int)sx1;
        if (ix0 < *min_tx) *min_tx = ix0;
        if (ix1 > *max_tx) *max_tx = ix1 < w ? ix1 : w - 1;
        if (ix0 == ix1) {
            row_cov[ix0] += (float)(sx1 - sx0);
        } else {
            row_cov[ix0] += (float)((double)(ix0 + 1) - sx0);
            for (int px = ix0 + 1; px < ix1; px++) row_cov[px] += 1.0f;
            if (ix1 < w) row_cov[ix1] += (float)(sx1 - (double)ix1);
        }
    }
}

enum { ALT_PIXEL = 1 << 22 }; /* un píxel cubierto en una subfila, en kripta_relleno_turnos.inc */
typedef uint32_t alt_u32 __attribute__((may_alias)); /* la cobertura, que puede ser de enteros o de floats */

/* Los píxeles [x0, x1) de una fila con la cobertura cov, en cuartos, que queda a cero: lo que hace scanline_fill_worker con ella.
 * Con saltos, cov lleva enteros, en partes de ALT_PIXEL: lo que cambia cada píxel respecto al de su izquierda. Con v no se tocan los
 * de px: sobre el fondo de v, y a la fila d de su salida de 8 bits. */
static inline __attribute__((always_inline)) void letras_componer_de(float *px, uint8_t *d, const relleno_directo *v, float *cov, bool saltos,
                                                                     const uint8_t *recorte, int x0, int x1, float r, float g, float b, float a) {
    int x = x0;
    uint32_t suma = 0;
#if defined(KRIPTA_COMP4)
    const float32x4_t color[3] = {vdupq_n_f32(r), vdupq_n_f32(g), vdupq_n_f32(b)}, uno = vdupq_n_f32(1.0f);
    const float opaco[4] = {r, g, b, 1.0f};
    for (; x + 4 <= x1; x += 4) {
        uint64_t hay[2];
        memcpy(hay, cov + x, sizeof(hay));
        uint32_t dentro = UINT32_MAX;
        if (recorte) memcpy(&dentro, recorte + x, sizeof(dentro));
        if (saltos) {
            if ((hay[0] | hay[1]) == 0) {
                if (suma == 0) continue;
                if (suma == 4u * ALT_PIXEL && a >= 0.9999f && dentro == UINT32_MAX) { /* el interior */
                    if (v) memcpy(d + (size_t)x * 4u, v->tinta, sizeof(v->tinta));
                    else for (int i = 0; i < 4; i++) memcpy(px + (size_t)(x + i) * 4u, opaco, sizeof(opaco));
                    continue;
                }
            }
            uint32x4_t s;
            memcpy(&s, hay, sizeof(s));
            s = s + C4_CORRER(s, 1);
            s = s + C4_CORRER(s, 2) + vdupq_n_u32(suma);
            suma = s[3];
            const float32x4_t c = vcvtq_f32_u32(s) * vdupq_n_f32(1.0f / (float)ALT_PIXEL);
            memcpy(cov + x, &c, sizeof(c));
        } else if ((hay[0] | hay[1]) == 0) {
            continue;
        }
        if (dentro != UINT32_MAX) {
            for (int i = 0; i < 4; i++) {
                if (!recorte[x + i]) cov[x + i] = 0.0f;
            }
        }
        const float32x4_t c = c4_fijo(vld1q_f32(cov + x) * vdupq_n_f32(0.25f));
        memset(cov + x, 0, 4 * sizeof(*cov));
        const float32x4_t sa = c4_fijo(vminq_f32(vbslq_f32(vcgtq_f32(c, vdupq_n_f32(1e-6f)), c, vdupq_n_f32(0.0f)), uno) * vdupq_n_f32(a));
        if (C4_TODOS(vcgeq_f32(sa, vdupq_n_f32(0.9999f)))) {
            if (v) memcpy(d + (size_t)x * 4u, v->tinta, sizeof(v->tinta));
            else for (int i = 0; i < 4; i++) memcpy(px + (size_t)(x + i) * 4u, opaco, sizeof(opaco));
            continue;
        }
        if (v) { /* solo los cubiertos: los que deja fuera el recorte pueden ser de otro que ya está en la salida */
            const uint32x4_t suyos = vcgtq_f32(sa, vdupq_n_f32(0.0f));
            if (!C4_ALGUNO(suyos)) continue;
            float cuatro[16];
            uint32x4_t van, estan;
            memcpy(cuatro, v->fondo, sizeof(cuatro));
            comp4_px(cuatro, color, sa, BP_BM_NORMAL);
            directo_px((uint8_t *)&van, cuatro, 4);
            memcpy(&estan, d + (size_t)x * 4u, sizeof(estan));
            van = (van & suyos) | (estan & ~suyos);
            memcpy(d + (size_t)x * 4u, &van, sizeof(van));
        } else {
            comp4_px(px + (size_t)x * 4u, color, sa, BP_BM_NORMAL);
        }
    }
#endif
    for (; x < x1; x++) {
        if (saltos) {
            suma += ((const alt_u32 *)(const void *)cov)[x];
            cov[x] = (float)(int32_t)suma * (1.0f / (float)ALT_PIXEL);
        }
        float c = cov[x] * 0.25f;
        cov[x] = 0.0f;
        if (c <= 1e-6f || (recorte && !recorte[x])) continue;
        if (c > 1.0f) c = 1.0f;
        if (v) {
            float uno_solo[4];
            memcpy(uno_solo, v->fondo, sizeof(uno_solo));
            composite_straight_px(uno_solo, r, g, b, a * c, BP_BM_NORMAL);
            directo_px(d + (size_t)x * 4u, uno_solo, 1);
        } else {
            composite_straight_px(px + (size_t)x * 4u, r, g, b, a * c, BP_BM_NORMAL);
        }
    }
}
static void letras_componer(float *px, float *cov, const uint8_t *recorte, int x0, int x1, float r, float g, float b, float a) {
    letras_componer_de(px, NULL, NULL, cov, false, recorte, x0, x1, r, g, b, a);
}
static void alt_componer(float *px, alt_u32 *acum, const uint8_t *recorte, int x0, int x1, float r, float g, float b, float a) {
    letras_componer_de(px, NULL, NULL, (float *)(void *)acum, true, recorte, x0, x1, r, g, b, a);
}
static void alt_componer8(uint8_t *d, const relleno_directo *v, alt_u32 *acum, const uint8_t *recorte, int x0, int x1, float r, float g, float b,
                          float a) {
    letras_componer_de(NULL, d, v, (float *)(void *)acum, true, recorte, x0, x1, r, g, b, a);
}
BP_X86_VERSION(void, alt_componer8, (uint8_t *d, const relleno_directo *v, alt_u32 *acum, const uint8_t *recorte, int x0, int x1, float r, float g,
                                    float b, float a),
               (d, v, acum, recorte, x0, x1, r, g, b, a))
BP_X86_VERSION(void, alt_componer, (float *px, alt_u32 *acum, const uint8_t *recorte, int x0, int x1, float r, float g, float b, float a),
               (px, acum, recorte, x0, x1, r, g, b, a))
BP_X86_VERSION(void, letras_componer, (float *px, float *cov, const uint8_t *recorte, int x0, int x1, float r, float g, float b, float a),
               (px, cov, recorte, x0, x1, r, g, b, a))

/* El relleno de t, cuyas aristas están en el orden del trayecto. Devuelve la primera fila que deja sin pintar, o t->band_y1: la primera de
 * todas si no cabe en los topes o no hay memoria, y otra si los cortes de una subfila vienen tan desordenados que sale mejor
 * llevarlos ya ordenados de una subfila a la siguiente, como scanline_fill_worker. */
static int letras_barrer(const scanline_fill_task *t) {
    const int w = t->w, ne = t->num_edges, filas = t->band_y1 - t->band_y0;
    if (!t->surf || ne > LETRAS_ARISTAS || filas > LETRAS_CORTES / 4 || t->band_y1 > LETRAS_FILAS) return t->band_y0;
    if (filas <= 0) return t->band_y1;
    const int ns = 4 * filas;
    const double base = 4.0 * (double)t->band_y0 + 0.5;
    /* por subfila: dónde empiezan sus cortes, cuántos lleva y la vuelta que le dan los de la izquierda; por arista, sus subfilas */
    int *const inicio = (int *)calloc(3 * ((size_t)ns + 1) + 2 * (size_t)ne, sizeof(int));
    float *const row_cov = (float *)calloc((size_t)w + 4u, sizeof(float));
    if (!inicio || !row_cov) {
        free(inicio);
        free(row_cov);
        return t->band_y0;
    }
    int *const lleva = inicio + ns + 1, *const izq = lleva + ns + 1, *const tramo = izq + ns + 1;
    size_t total = 0;
    for (int i = 0; i < ne; i++) {
        const bp_edge *e = &t->edges[i];
        /* de la primera subfila en ymin o por debajo a la primera en ymax o por debajo */
        const double a = ceil(4.0 * (double)e->ymin - base), b = ceil(4.0 * (double)bp_edge_ymax(e) - base);
        const int s0 = a > 0.0 ? a < (double)ns ? (int)a : ns : 0, s1 = b > 0.0 ? b < (double)ns ? (int)b : ns : 0;
        tramo[2 * i] = s0;
        tramo[2 * i + 1] = s1;
        if (s0 >= s1) continue;
        total += (size_t)(s1 - s0);
        inicio[s0]++;
        inicio[s1]--;
    }
    uint64_t *const cortes = total > LETRAS_CORTES ? NULL : (uint64_t *)malloc((total + 1) * sizeof(*cortes));
    if (!cortes) {
        free(inicio);
        free(row_cov);
        return t->band_y0;
    }
    for (int s = 0, activas = 0, pos = 0; s < ns; s++) {
        activas += inicio[s];
        inicio[s] = pos;
        pos += activas;
    }
    for (int i = 0; i < ne; i++) {
        const bp_edge *e = &t->edges[i];
        const int s1 = tramo[2 * i + 1], d = bp_edge_dir(e);
        const uint32_t orden = (((uint32_t)(int)e->ymin << 13 | (uint32_t)i) << 1) | (d > 0);
        for (int s = tramo[2 * i]; s < s1; s++) {
            const double ys = (double)(t->band_y0 + (s >> 2)) + k0_sub[s & 3];
            const double ex = e->x0 + (ys - e->ymin) * e->dx_dy;
            if (ex <= 0.0) {
                izq[s] += d;
            } else if (ex < (double)w) {
                const float x = (float)ex;
                uint32_t bits;
                memcpy(&bits, &x, sizeof(bits));
                cortes[inicio[s] + lleva[s]++] = (uint64_t)bits << 32 | orden;
            }
        }
    }
    const bool normal = t->bm == BP_BM_NORMAL && !t->surf->premul;
    int hasta = t->band_y1;
    for (int f = 0; f < filas && hasta == t->band_y1; f++) {
        const int y = t->band_y0 + f;
        const int *lw = t->left_w ? &t->left_w[(y - t->left_y0) * 4] : NULL;
        int min_tx = w, max_tx = -1;
        for (int s = 4 * f; s < 4 * f + 4; s++) {
            const int vuelta = izq[s] + (lw ? lw[s & 3] : 0);
            if (!lleva[s] && !vuelta) continue;
            if (!letras_ordenar(cortes + inicio[s], lleva[s])) {
                hasta = y;
                break;
            }
            letras_subfila(cortes + inicio[s], lleva[s], vuelta, t->even_odd, w, row_cov, &min_tx, &max_tx);
        }
        if (max_tx < min_tx || hasta == y) continue;
        const size_t fila = (size_t)y * (size_t)w;
        const uint8_t *recorte = t->clip_mask ? t->clip_mask + fila : NULL;
        if (normal) {
            BP_X86_FN(letras_componer)(t->surf->rgba + fila * 4u, row_cov, recorte, min_tx, max_tx + 1, t->r, t->g, t->b, t->a);
            continue;
        }
        for (int px = min_tx; px <= max_tx; px++) {
            float c = row_cov[px] * 0.25f;
            row_cov[px] = 0.0f;
            if (c <= 1e-6f || (recorte && !recorte[px])) continue;
            if (c > 1.0f) c = 1.0f;
            bp_composite_pixel(t->surf, (int)(fila + (size_t)px), t->r, t->g, t->b, t->a * c, t->bm);
        }
    }
    free(cortes);
    free(inicio);
    free(row_cov);
    return hasta;
}
