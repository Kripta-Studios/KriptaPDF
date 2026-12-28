/* SPDX-License-Identifier: AGPL-3.0-only */
#include <stdatomic.h>
/* Imágenes de 1 bit reducidas, contando bits (Kripta Studios, 2026-12-25). bp_stream.c lo incluye.
 *
 * Una página escaneada en blanco y negro trae de 9 a 40 muestras por píxel, y bp_render_normal_worker las suma de una en una.
 * Con dos valores, la media de un píxel sale de qué parte de lo que pisa vale uno. Cada muestra cuenta por la parte que el píxel
 * pisa de ella: con todas al mismo peso, la caja de 2,2 muestras mide unas veces 3 y otras 4, y eso le hace aguas a una trama. */

#define BP_BITS_PASO 16.0 /* muestras por píxel, como mucho: las cuentas de una columna caben en 8 bits y las de una caja en un float */
#define BP_BITS_UNO 256   /* una muestra entera */

struct bp_bits {
    bp_v4f v[2]; /* el color de cada valor, por su alfa, y su alfa */
    bool opaca;  /* los dos tapan del todo */
};

/* false si la imagen no es de estas. */
static bool bp_bits_iniciar(bp_bits *t, const bp_image_info *info, size_t raw_len, size_t row_bytes, double step_x, double step_y) {
    if (info->bpc != 1 || info->comps != 1 || info->tinta || info->img_w <= 0 || info->img_h <= 0) return false;
    if (!(step_x <= BP_BITS_PASO) || !(step_y <= BP_BITS_PASO)) return false;
    if (row_bytes < ((size_t)info->img_w + 7u) / 8u || (uint64_t)info->img_h > raw_len / row_bytes) return false;
    for (int s = 0; s < 2; s++) {
        const uint8_t fila[1] = {(uint8_t)(s << 7)};
        float r, g, b, a;
        bp_sample_decoded_pixel(fila, 1, 1, info, 0, 0, &r, &g, &b, &a);
        t->v[s] = (bp_v4f){r * a, g * a, b * a, a};
    }
    t->opaca = t->v[0][3] == 1.0f && t->v[1][3] == 1.0f;
    return true;
}

/* Lo que mide un píxel de `paso` muestras. */
static inline int64_t bp_bits_largo(double paso) { return (int64_t)(bp_area_redonda(paso) * BP_BITS_UNO + 0.5); }
static inline bp_bits_eje bp_bits_pisa_largo(double s, double paso, int64_t largo, int64_t n) {
    const int64_t fin = n * BP_BITS_UNO;
    int64_t a = (int64_t)floor(bp_area_redonda(s - 0.5 * paso) * BP_BITS_UNO + 0.5), b = a + largo;
    if (a < 0) a = 0;
    if (b > fin) b = fin;
    if (b <= a) { /* muy ampliada en este eje */
        a = a < fin ? a - a % BP_BITS_UNO : fin - BP_BITS_UNO;
        b = a + BP_BITS_UNO;
    }
    const int64_t i0 = a >> 8, i1 = (b + BP_BITS_UNO - 1) >> 8; /* BP_BITS_UNO, y no son negativos */
    return (bp_bits_eje){i0, (int32_t)(i1 - i0), (int32_t)(a - i0 * BP_BITS_UNO), (int32_t)(i1 * BP_BITS_UNO - b)};
}
/* El píxel de centro s y de `paso` muestras, en una imagen de n. Todos miden lo mismo, menos los del borde. Redondeada antes, como en
 * bp_area_eje, para que un trozo de la página dé lo mismo que la página. */
static inline bp_bits_eje bp_bits_pisa(double s, double paso, int64_t n) {
    return bp_bits_pisa_largo(s, paso, bp_bits_largo(paso), n);
}
static inline uint32_t bp_bits_mide(const bp_bits_eje *e) { return (uint32_t)(e->n * BP_BITS_UNO - e->falta0 - e->falta1); }

/* Las filas, a menos: una entera vale lo que devuelve, lo más con lo que la suma de una columna sigue cabiendo en un byte. */
static inline int bp_bits_filas_a(bp_bits_eje *e) {
    const int uno = 255 / e->n;
    e->falta0 = (int32_t)((uint32_t)(e->falta0 * uno + BP_BITS_UNO / 2) / BP_BITS_UNO);
    e->falta1 = (int32_t)((uint32_t)(e->falta1 * uno + BP_BITS_UNO / 2) / BP_BITS_UNO);
    if (e->n * uno == e->falta0 + e->falta1) e->falta0--; /* pisa de una tan poco que no llega a contar */
    return uno;
}
static inline bp_bits_eje bp_bits_pisa_filas(double s, double paso, int64_t n, int *uno) {
    bp_bits_eje e = bp_bits_pisa(s, paso, n);
    *uno = bp_bits_filas_a(&e);
    return e;
}

/* El color de un píxel que pisa `todo`, y de ello `unos` de muestras a uno; inv, 1 / todo. Paso a paso, para que salgan los mismos
 * bits se llame desde donde se llame. */
static inline float bp_bits_inverso(uint32_t todo) {
    float inv = 1.0f / (float)todo;
    BP_FILAS_FIJAR(inv);
    return inv;
}
static inline void bp_bits_color(const bp_bits *t, uint32_t unos, uint32_t todo, float inv, float *o) {
    bp_v4f c;
    if (unos == 0 || unos == todo) {
        c = t->v[unos != 0];
    } else {
        float parte = (float)unos * inv;
        BP_FILAS_FIJAR(parte);
        c = (t->v[1] - t->v[0]) * parte;
        BP_FILAS_FIJAR(c);
        c += t->v[0];
        BP_FILAS_FIJAR(c);
    }
    if (!t->opaca && c[3] > 0.0f) {
        const float a = c[3];
        c /= a;
        c[3] = a;
    }
    memcpy(o, &c, sizeof(c));
}

/* El color de los píxeles que solo pisan ceros y el de los que solo pisan unos. */
static void bp_bits_lisos(const bp_bits *t, float o[8]) {
    bp_bits_color(t, 0, 1, 1.0f, o);
    bp_bits_color(t, 1, 1, 1.0f, o + 4);
}

/* Un píxel de bp_render_normal_worker, que lleva también las giradas: el de centro (sx, sy), y su color en o.
 * true si solo pisa ceros o solo unos. */
static bool bp_bits_en(const bp_norm_worker_args *w, bp_bits_caja *caja, double sx, double sy, float *o) {
    bp_bits_eje *const x = &caja->x, *const y = &caja->y;
    if (x->n == 0) {
        caja->largo_x = bp_bits_largo(w->step_x);
        caja->largo_y = bp_bits_largo(w->step_y);
    }
    if (x->n == 0 || sx != caja->sx) *x = bp_bits_pisa_largo(sx, w->step_x, caja->largo_x, w->info->img_w);
    if (y->n == 0 || sy != caja->sy) {
        *y = bp_bits_pisa_largo(sy, w->step_y, caja->largo_y, w->info->img_h);
        caja->uno = bp_bits_filas_a(y);
    }
    caja->sx = sx;
    caja->sy = sy;
    const int uno = caja->uno, n = y->n;
    const size_t row_bytes = w->row_bytes, b = (size_t)(x->i0 >> 3);
    const uint32_t vale = (1u << x->n) - 1u;
    const uint8_t *p = w->raw + (size_t)y->i0 * row_bytes + b;
    uint32_t v[17], alguno = 0, todos = vale;
    if (b + 4u <= row_bytes) {
        const int corre = 32 - (int)(x->i0 & 7) - x->n;
        for (int k = 0; k < n; k++, p += row_bytes) {
            v[k] = ((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]) >> corre & vale;
            alguno |= v[k];
            todos &= v[k];
        }
    } else {
        const size_t fin = (size_t)((x->i0 + x->n - 1) >> 3);
        const int corre = 32 - (int)(x->i0 & 7) - x->n;
        for (int k = 0; k < n; k++, p += row_bytes) {
            uint32_t t = (uint32_t)p[0] << 24;
            for (size_t i = 1; i <= fin - b; i++) t |= (uint32_t)p[i] << (24u - 8u * i);
            v[k] = t >> corre & vale;
            alguno |= v[k];
            todos &= v[k];
        }
    }
    if (alguno == 0 || todos == vale) {
        bp_bits_color(w->bits, alguno != 0, 1, 1.0f, o);
        return true;
    }
    uint32_t suma = 0;
    for (int k = 0; k < n; k++) {
        const uint32_t fila = (uint32_t)__builtin_popcount(v[k]) * BP_BITS_UNO - (v[k] >> (x->n - 1)) * (uint32_t)x->falta0 - (v[k] & 1u) * (uint32_t)x->falta1;
        suma += fila * (uint32_t)(uno - (k == 0 ? y->falta0 : 0) - (k == n - 1 ? y->falta1 : 0));
    }
    const uint32_t todo = bp_bits_mide(x) * (uint32_t)(n * uno - y->falta0 - y->falta1);
    bp_bits_color(w->bits, suma, todo, bp_bits_inverso(todo), o);
    return false;
}

/* ==================== Las cajas de una máscara (bp_mask_fina) ==================== */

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

/* ==================== Sin giro ==================== */

/* Los ocho bits de b, del más alto al más bajo, uno por byte en el orden de la memoria. */
static inline uint64_t bp_bits_abrir(uint8_t b) {
    const uint64_t v = (uint64_t)b * 0x0101010101010101u & 0x0102040810204080u;
    return (v + 0x7F7F7F7F7F7F7F7Fu) >> 7 & 0x0101010101010101u;
}

typedef struct bp_bits_trabajo {
    const bp_mask_worker_args *w;
    const bp_bits *t;
    const bp_bits_eje *cols; /* de cada píxel, desde la primera columna que se cuenta; con n a cero, no es de la imagen */
    size_t b0, nb;           /* los bytes de cada fila que se cuentan */
    size_t por;              /* lo que ocupa la memoria de un hilo */
    uint8_t *mem;
    int dy0, dy1, a, b; /* las filas y las columnas que se pintan */
    atomic_int sig, hilo;
} bp_bits_trabajo;

#define BP_BITS_FILAS 16 /* las que toma un hilo cada vez */

/* sale: la fila; hasta: lo que suman las columnas anteriores a cada una; cuenta: lo que suma cada una, en un byte. */
static void bp_bits_fila(const bp_bits_trabajo *j, int dy, float *sale, uint32_t *restrict hasta, uint64_t *restrict cuenta) {
    const bp_mask_worker_args *w = j->w;
    const size_t nb = j->nb, salto = w->row_bytes;
    const double v = bp_eje(w->inv_ctm.d, (double)(dy + w->info->en_y) + 0.5, w->inv_ctm.f);
    if (v < 0.0 || v > 1.0) return;
    int entera;
    const bp_bits_eje y = bp_bits_pisa_filas(bp_fija((1.0 - v) * (double)w->native_h), w->step_y, w->native_h, &entera);
    const uint8_t *const p = w->raw + (size_t)y.i0 * w->row_bytes + j->b0, *const ultima = p + (size_t)(y.n - 1) * w->row_bytes;
    uint8_t alguno = 0, todos = 255;
    for (int k = 0; k < y.n; k++)
        for (size_t i = 0; i < nb; i++) alguno |= p[(size_t)k * salto + i], todos &= p[(size_t)k * salto + i];
    if (alguno == 0 || todos == 255) { /* el papel */
        const float nada[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float liso[4];
        bp_bits_color(j->t, alguno != 0, 1, 1.0f, liso);
        if (liso[3] == 0.0f) return;
        for (int i = j->a; i < j->b; i++) memcpy(sale + 4 * (size_t)i, j->cols[i].n ? liso : nada, sizeof(nada));
        bp_poner_fila(w, j->a, dy, j->b - j->a, sale + 4 * (size_t)j->a);
        return;
    }
    memset(cuenta, 0, nb * sizeof(*cuenta));
    for (int k = 1; k < y.n - 1; k++)
        for (size_t i = 0; i < nb; i++) cuenta[i] += bp_bits_abrir(p[(size_t)k * salto + i]);
    uint8_t *const suma = (uint8_t *)cuenta;
    const uint8_t uno = (uint8_t)entera, uno0 = (uint8_t)(y.n > 1 ? entera - y.falta0 : entera - y.falta0 - y.falta1),
                  uno1 = (uint8_t)(y.n > 1 ? entera - y.falta1 : 0);
    for (size_t i = 0; i < 8 * nb; i++) suma[i] = (uint8_t)(suma[i] * uno);
    for (size_t i = 0; i < nb; i++) cuenta[i] += bp_bits_abrir(p[i]) * uno0 + bp_bits_abrir(ultima[i]) * uno1;
    uint32_t van = 0;
    hasta[0] = 0;
    uint16_t m[8] = {0};
    uint64_t hecho = 0;
    for (size_t i = 0; i < nb; i++) {
        if (cuenta[i] != hecho) { /* en cada cuarto del producto, la suma de los que van hasta él */
            hecho = cuenta[i];
            for (int k = 0; k < 8; k++) m[k] = suma[8 * i + (size_t)k];
            uint64_t q[2];
            memcpy(q, m, sizeof(q));
            q[0] *= 0x0001000100010001u;
            q[1] *= 0x0001000100010001u;
            memcpy(m, q, sizeof(m));
            for (int k = 4; k < 8; k++) m[k] = (uint16_t)(m[k] + m[3]);
        }
        uint32_t *h = hasta + 8 * i + 1;
        for (int k = 0; k < 8; k++) h[k] = van + m[k];
        van += m[7];
    }
    const uint32_t alto = (uint32_t)(y.n * entera - y.falta0 - y.falta1);
    uint32_t antes = 0, area = 0;
    float inv = 0.0f;
    for (int i = j->a; i < j->b; i++) {
        const bp_bits_eje *c = &j->cols[i];
        float *o = sale + 4 * (size_t)i;
        if (c->n == 0) {
            o[0] = o[1] = o[2] = o[3] = 0.0f;
            antes = area = 0;
            continue;
        }
        const uint32_t *h = hasta + c->i0, *f = h + c->n;
        const uint32_t unos = (f[0] - h[0]) * BP_BITS_UNO - (h[1] - h[0]) * (uint32_t)c->falta0 - (f[0] - f[-1]) * (uint32_t)c->falta1,
                       todo = bp_bits_mide(c) * alto;
        if (unos == antes && todo == area) { /* las manchas */
            memcpy(o, o - 4, 4 * sizeof(float));
            continue;
        }
        if (todo != area) inv = bp_bits_inverso(todo);
        bp_bits_color(j->t, unos, todo, inv, o);
        antes = unos;
        area = todo;
    }
    bp_poner_fila(w, j->a, dy, j->b - j->a, sale + 4 * (size_t)j->a);
}

/* Las filas [y0, y1) con la memoria de un hilo, de j->por bytes. */
static void bp_bits_filas(const bp_bits_trabajo *j, uint8_t *mem, int y0, int y1) {
    float *sale = (float *)(void *)mem;
    uint64_t *cuenta = (uint64_t *)(void *)(mem + (size_t)(j->w->dx1 - j->w->dx0) * 4u * sizeof(float));
    for (int dy = y0; dy < y1; dy++) bp_bits_fila(j, dy, sale, (uint32_t *)(void *)(cuenta + j->nb), cuenta);
}

static void *bp_bits_obrero(void *arg) {
    bp_bits_trabajo *j = (bp_bits_trabajo *)arg;
    uint8_t *mem = j->mem + (size_t)atomic_fetch_add_explicit(&j->hilo, 1, memory_order_relaxed) * j->por;
    for (;;) {
        const int y = j->dy0 + atomic_fetch_add_explicit(&j->sig, 1, memory_order_relaxed) * BP_BITS_FILAS;
        if (y >= j->dy1) return NULL;
        bp_bits_filas(j, mem, y, y + BP_BITS_FILAS < j->dy1 ? y + BP_BITS_FILAS : j->dy1);
    }
}

/* Lo que hace falta para pintarla más tarde por filas (bp_imagen_plan.bits). */
struct bp_bits_plan {
    bp_bits t;
    bp_bits_eje *cols;
    size_t b0, nb;
};

static void bp_bits_plan_liberar(struct bp_bits_plan *b) {
    if (b) free(b->cols);
    free(b);
}

/* El trabajo j pasa a la captura, con sus columnas. false, sin quedarse nada, si no hay memoria. */
static bool bp_bits_guardar(const bp_bits_trabajo *j, bp_bits_eje *cols) {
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
    const bp_bits_trabajo j = {.w = w, .t = &p->t, .cols = p->cols, .b0 = p->b0, .nb = p->nb, .a = a, .b = b};
    bp_bits_filas(&j, (uint8_t *)(((uintptr_t)mem + 15u) & ~(uintptr_t)15u), y0, y1);
}

/* Pinta la imagen de comun en las filas [dy0, dy1), o la deja en la captura; false, sin hacer nada, si está girada. */
static bool bp_bits_reducida(const bp_mask_worker_args *comun, const bp_bits *t, int dy0, int dy1, int nt) {
    const uint16_t orden = 1;
    const int64_t w = comun->native_w;
    const int n = comun->dx1 - comun->dx0;
    if (comun->inv_ctm.b != 0.0 || comun->inv_ctm.c != 0.0 || comun->dentro || n <= 0 || dy1 <= dy0 || w > INT32_MAX) return false;
    if (*(const uint8_t *)&orden != 1) return false;
    bp_bits_eje *cols = (bp_bits_eje *)malloc((size_t)n * sizeof(*cols));
    if (!cols) return false;
    int64_t xa = w, xb = 0;
    for (int i = 0; i < n; i++) {
        const double u = bp_eje(comun->inv_ctm.a, (double)(comun->dx0 + comun->info->en_x + i) + 0.5, comun->inv_ctm.e);
        cols[i] = (bp_bits_eje){0, 0, 0, 0};
        if (u < 0.0 || u > 1.0) continue;
        const bp_bits_eje c = cols[i] = bp_bits_pisa(bp_fija(u * (double)w), comun->step_x, w);
        if (c.i0 < xa) xa = c.i0;
        if (c.i0 + c.n > xb) xb = c.i0 + c.n;
    }
    if (xa >= xb) {
        free(cols);
        return true;
    }
    bp_bits_trabajo j = {.w = comun, .t = t, .cols = cols, .b0 = (size_t)(xa >> 3), .dy0 = dy0, .dy1 = dy1, .b = n};
    j.nb = (size_t)((xb + 7) >> 3) - j.b0;
    for (int i = 0; i < n; i++) cols[i].i0 -= cols[i].n ? (int64_t)(j.b0 * 8u) : 0;
    j.por = ((size_t)n * 4u * sizeof(float) + j.nb * 8u + (j.nb * 8u + 1u) * sizeof(uint32_t) + 127u) & ~(size_t)127u;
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
