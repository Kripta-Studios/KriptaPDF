/* SPDX-License-Identifier: AGPL-3.0-only */
#include <stdatomic.h>
/* Imágenes de 1 bit reducidas, contando bits (Kripta Studios, 2026-12-25). bp_stream.c lo incluye.
 *
 * Una página escaneada en blanco y negro trae de 9 a 40 muestras por píxel, y bp_render_normal_worker las suma de una en una.
 * Con dos valores, lo que suma una caja sale de cuántos unos tiene. Ese total es el mismo float si en cada canal uno de los
 * dos valores es cero (la suma solo avanza con el otro, siempre igual) o si las sumas son exactas; los demás casos no van
 * por aquí. */

#define BP_BITS_LADO 15 /* de una caja sin saltos (bp_caja_de) */
#define BP_BITS_CAJA (BP_BITS_LADO * BP_BITS_LADO)

struct bp_bits {
    float suma[2][BP_BITS_CAJA + 1][4]; /* [s][k]: k muestras de valor s, por su alfa */
};

/* false si la imagen no es de estas o sus sumas dependen del orden. */
static bool bp_bits_iniciar(bp_bits *t, const bp_image_info *info, size_t raw_len, size_t row_bytes) {
    if (info->bpc != 1 || info->comps != 1 || info->lut_tipo != 1 || info->lut_tinta || info->img_w <= 0 || info->img_h <= 0) return false;
    if (row_bytes < ((size_t)info->img_w + 7u) / 8u || (uint64_t)info->img_h > raw_len / row_bytes) return false;
    float v[2][4];
    for (int s = 0; s < 2; s++) {
        const float *l = info->lut + 4 * s;
        if (l[3] != 0.0f && l[3] != 1.0f) return false;
        for (int c = 0; c < 4; c++) v[s][c] = l[3] == 0.0f ? 0.0f : l[c];
    }
    for (int c = 0; c < 4; c++) {
        if (v[0][c] == 0.0f || v[1][c] == 0.0f) continue;
        for (int s = 0; s < 2; s++) { /* 225 veces algo de hasta 1 en 1/65536: cabe en 24 bits */
            const float e = v[s][c] * 65536.0f;
            if (!(e >= 0.0f && e <= 65536.0f) || (float)(int)e != e) return false;
        }
    }
    for (int s = 0; s < 2; s++) {
        bp_v4f a = {0.0f, 0.0f, 0.0f, 0.0f}, l;
        memcpy(&l, v[s], sizeof(l));
        for (int k = 0; k <= BP_BITS_CAJA; k++) {
            memcpy(t->suma[s][k], &a, sizeof(a));
            a += l;
            BP_FILAS_FIJAR(a);
        }
    }
    return true;
}

/* Lo que suman unos muestras a uno y ceros a cero. */
static inline bp_v4f bp_bits_suma(const bp_bits *t, int unos, int ceros) {
    bp_v4f a, b;
    memcpy(&a, t->suma[1][unos], sizeof(a));
    memcpy(&b, t->suma[0][ceros], sizeof(b));
    return a + b;
}

/* Cuántas muestras tiene la caja c, sin saltos, y cuántas son unos. */
static int bp_bits_unos(const uint8_t *raw, size_t row_bytes, const bp_caja_muestras *c, int *unos) {
    const int n = (int)(c->x1 - c->x0), filas = (int)(c->y1 - c->y0), corre = 24 - (int)(c->x0 & 7) - n;
    *unos = 0;
    if (n <= 0 || filas <= 0) return 0; /* una imagen enorme puede dejar cajas vacías en su borde: ahí ya no hay bytes que leer */
    const size_t b = (size_t)(c->x0 >> 3), fin = (size_t)((c->x1 - 1) >> 3);
    const uint32_t vale = (1u << n) - 1u;
    uint64_t junta = 0;
    const uint8_t *p = raw + (size_t)c->y0 * row_bytes + b;
    for (int y = 0; y < filas; y++, p += row_bytes) {
        uint32_t v = (uint32_t)p[0] << 16;
        if (fin > b) v |= (uint32_t)p[1] << 8;
        if (fin > b + 1) v |= p[2];
        junta = junta << 16 | (v >> corre & vale);
        if ((y & 3) == 3) *unos += __builtin_popcountll(junta), junta = 0;
    }
    *unos += __builtin_popcountll(junta);
    return n * filas;
}

/* La caja c, sin saltos, para bp_render_normal_worker, que cuenta también las giradas. Devuelve cuántas muestras son. */
static int bp_bits_caja(const bp_bits *t, const uint8_t *raw, size_t row_bytes, const bp_caja_muestras *c, float suma[4]) {
    int unos;
    const int n = bp_bits_unos(raw, row_bytes, c, &unos);
    const bp_v4f s = bp_bits_suma(t, unos, n - unos);
    memcpy(suma, &s, sizeof(s));
    return n;
}

/* ==================== Sin giro ==================== */

/* Los ocho bits de b, del más alto al más bajo, uno por byte en el orden de la memoria. */
static inline uint64_t bp_bits_abrir(uint8_t b) {
    const uint64_t v = (uint64_t)b * 0x0101010101010101u & 0x0102040810204080u;
    return (v + 0x7F7F7F7F7F7F7F7Fu) >> 7 & 0x0101010101010101u;
}

typedef struct bp_bits_col {
    int32_t x; /* la primera columna de su caja, desde la primera que se cuenta */
    int32_t n; /* cuántas; 0, el píxel no es de la imagen */
} bp_bits_col;

typedef struct bp_bits_trabajo {
    const bp_mask_worker_args *w;
    const bp_bits *t;
    const bp_bits_col *cols;
    size_t b0, nb; /* los bytes de cada fila que se cuentan */
    size_t por;    /* lo que ocupa la memoria de un hilo */
    uint8_t *mem;
    int dy0, dy1, a, b; /* las filas y las columnas que se pintan */
    atomic_int sig, hilo;
} bp_bits_trabajo;

#define BP_BITS_FILAS 16 /* las que toma un hilo cada vez */

static void bp_bits_fila(const bp_bits_trabajo *j, int dy, uint64_t *cuenta, float *sale) {
    const bp_mask_worker_args *w = j->w;
    const int64_t iw = w->native_w, ih = w->native_h;
    const double v = bp_eje(w->inv_ctm.d, (double)(dy + w->info->en_y) + 0.5, w->inv_ctm.f);
    if (v < 0.0 || v > 1.0) return;
    const bp_caja_muestras c = bp_caja_de(0.0, bp_fija((1.0 - v) * (double)ih), w->step_x, w->step_y, iw, ih);
    const int filas = (int)(c.y1 - c.y0);
    memset(cuenta, 0, (j->nb + 2u) * sizeof(*cuenta));
    for (int64_t y = c.y0; y < c.y1; y++) {
        const uint8_t *p = w->raw + (size_t)y * w->row_bytes + j->b0;
        for (size_t i = 0; i < j->nb; i++) cuenta[i] += bp_bits_abrir(p[i]);
    }
    const uint8_t *uno = (const uint8_t *)cuenta;
    int antes = -1, cajas = 0;
    for (int i = j->a; i < j->b; i++) {
        float *o = sale + 4 * (size_t)i;
        const int m = j->cols[i].n;
        if (m == 0) {
            o[0] = o[1] = o[2] = o[3] = 0.0f;
            antes = -1;
            continue;
        }
        uint64_t a, b;
        memcpy(&a, uno + j->cols[i].x, sizeof(a));
        memcpy(&b, uno + j->cols[i].x + 8, sizeof(b));
        if (m <= 8) a &= UINT64_MAX >> (64 - 8 * m), b = 0;
        else b &= UINT64_MAX >> (128 - 8 * m);
        const int unos = (int)(a * 0x0101010101010101u >> 56) + (int)(b * 0x0101010101010101u >> 56);
        if (unos == antes && m == cajas) { /* el papel y las manchas */
            memcpy(o, o - 4, 4 * sizeof(float));
            continue;
        }
        antes = unos;
        cajas = m;
        o[0] = o[1] = o[2] = o[3] = 0.0f;
        const bp_v4f s = bp_bits_suma(j->t, unos, m * filas - unos);
        if (s[3] > 0.0f) bp_media_fila(m * filas, s, o, BP_BUCLE_NORMAL);
    }
    bp_poner_fila(w, j->a, dy, j->b - j->a, sale + 4 * (size_t)j->a);
}

static void *bp_bits_obrero(void *arg) {
    bp_bits_trabajo *j = (bp_bits_trabajo *)arg;
    uint8_t *mem = j->mem + (size_t)atomic_fetch_add_explicit(&j->hilo, 1, memory_order_relaxed) * j->por;
    float *sale = (float *)(void *)mem;
    uint64_t *cuenta = (uint64_t *)(void *)(mem + (size_t)(j->w->dx1 - j->w->dx0) * 4u * sizeof(float));
    for (;;) {
        const int y = j->dy0 + atomic_fetch_add_explicit(&j->sig, 1, memory_order_relaxed) * BP_BITS_FILAS;
        if (y >= j->dy1) return NULL;
        for (int dy = y; dy < y + BP_BITS_FILAS && dy < j->dy1; dy++) bp_bits_fila(j, dy, cuenta, sale);
    }
}

/* Lo que hace falta para pintarla más tarde por filas (bp_imagen_plan.bits). */
struct bp_bits_plan {
    bp_bits t;
    bp_bits_col *cols;
    size_t b0, nb;
};

static void bp_bits_plan_liberar(struct bp_bits_plan *b) {
    if (b) free(b->cols);
    free(b);
}

/* El trabajo j pasa a la captura, con sus columnas. false, sin quedarse nada, si no hay memoria. */
static bool bp_bits_guardar(const bp_bits_trabajo *j, bp_bits_col *cols) {
    const bp_filas_tarea t = {.w = *j->w, .bucle = BP_BUCLE_NORMAL, .a = j->a, .b = j->b};
    const bp_fina_plan fina = {0};
    struct bp_bits_plan *b = (struct bp_bits_plan *)malloc(sizeof(*b));
    if (!b || !bp_imagen_guardar(&t, NULL, &fina, j->dy0, j->dy1, j->por / sizeof(float) + 4u)) {
        free(b);
        return false;
    }
    *b = (struct bp_bits_plan){*j->t, cols, j->b0, j->nb};
    bp_img_captura->plan->bits = b;
    bp_img_captura->plan->bytes += sizeof(*b) + (size_t)j->b * sizeof(*cols);
    return true;
}

/* Las filas [y0, y1) y las columnas [a, b) de la imagen w; mem, los float que pidió. */
static void bp_bits_plan_filas(const struct bp_bits_plan *p, const bp_mask_worker_args *w, int a, int b, float *mem, int y0, int y1) {
    float *sale = (float *)(((uintptr_t)mem + 15u) & ~(uintptr_t)15u);
    const bp_bits_trabajo j = {.w = w, .t = &p->t, .cols = p->cols, .b0 = p->b0, .nb = p->nb, .a = a, .b = b};
    for (int dy = y0; dy < y1; dy++) bp_bits_fila(&j, dy, (uint64_t *)(void *)(sale + (size_t)(w->dx1 - w->dx0) * 4u), sale);
}

/* Pinta la imagen de comun en las filas [dy0, dy1), o la deja en la captura; false, sin hacer nada, si está girada o su caja va a
 * saltos. */
static bool bp_bits_reducida(const bp_mask_worker_args *comun, const bp_bits *t, int dy0, int dy1, int nt) {
    const uint16_t orden = 1;
    const int64_t w = comun->native_w;
    const int n = comun->dx1 - comun->dx0;
    if (comun->inv_ctm.b != 0.0 || comun->inv_ctm.c != 0.0 || comun->dentro || n <= 0 || dy1 <= dy0 || w > INT32_MAX) return false;
    /* bp_caja_de no pasa de paso + 2 muestras */
    if (!(comun->step_x <= BP_BITS_LADO - 2) || !(comun->step_y <= BP_BITS_LADO - 2) || *(const uint8_t *)&orden != 1) return false;
    bp_bits_col *cols = (bp_bits_col *)malloc((size_t)n * sizeof(*cols));
    if (!cols) return false;
    int64_t xa = w, xb = 0;
    for (int i = 0; i < n; i++) {
        const double u = bp_eje(comun->inv_ctm.a, (double)(comun->dx0 + comun->info->en_x + i) + 0.5, comun->inv_ctm.e);
        cols[i] = (bp_bits_col){0, 0};
        if (u < 0.0 || u > 1.0) continue;
        const bp_caja_muestras c = bp_caja_de(bp_fija(u * (double)w), 0.0, comun->step_x, comun->step_y, w, comun->native_h);
        cols[i] = (bp_bits_col){(int32_t)c.x0, (int32_t)(c.x1 - c.x0)};
        if (c.x0 < xa) xa = c.x0;
        if (c.x1 > xb) xb = c.x1;
    }
    if (xa >= xb) {
        free(cols);
        return true;
    }
    bp_bits_trabajo j = {.w = comun, .t = t, .cols = cols, .b0 = (size_t)(xa >> 3), .dy0 = dy0, .dy1 = dy1, .b = n};
    j.nb = (size_t)((xb + 7) >> 3) - j.b0;
    for (int i = 0; i < n; i++) cols[i].x -= cols[i].n ? (int32_t)(j.b0 * 8u) : 0;
    j.por = ((size_t)n * 4u * sizeof(float) + (j.nb + 2u) * 8u + 127u) & ~(size_t)127u;
    if (bp_img_captura) {
        const bool guardada = bp_bits_guardar(&j, cols);
        if (!guardada) free(cols);
        return guardada;
    }
    const int trozos = (dy1 - dy0 + BP_BITS_FILAS - 1) / BP_BITS_FILAS;
    if (nt > trozos) nt = trozos;
    if (nt < 1) nt = 1;
    j.mem = (uint8_t *)malloc((size_t)nt * j.por);
    if (!j.mem) {
        free(cols);
        return false;
    }
    atomic_init(&j.sig, 0);
    atomic_init(&j.hilo, 0);
    if (nt == 1) bp_bits_obrero(&j);
    else bp_lanzar(bp_bits_obrero, &j, 0, nt); /* todas las tareas, el mismo trabajo */
    free(j.mem);
    free(cols);
    return true;
}
