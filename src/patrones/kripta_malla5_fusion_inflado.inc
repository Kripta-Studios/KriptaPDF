/* SPDX-License-Identifier: AGPL-3.0-only */
/* Contribución de optimización (G2_FUSION, sobre G2_FIJO y K31): Kripta Studios, 2026-12-19.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * Ideas estudiadas en Galgo 0.1.0 (MIT): pintar la malla según se descomprime y resolver el orden
 * con un máximo atómico por píxel (orden en los bits altos, color en los bajos). No se copia código.
 *
 * Malla tipo 5 por la vía paralela de bp_par_flate (work_steal), con superficie directa. Solo se incluye
 * desde bp_mesh_pat.c.
 *   - on_chunk (hilos de inflado, en paralelo y en cualquier orden): copia las filas enteras del tramo en
 *     trabajos de unos KRIPTA_G2_FUSION_TRABAJO_KIB, para que un tramo grande se reparta, y los encola para
 *     los hilos del pool del ráster (fase 3). Pintar dentro de on_chunk alargaría la ola, cuya barrera espera
 *     al tramo más lento.
 *   - on_wave (coordinador): sella los tramos como K31 (orden y continuidad) y encola las costuras
 *     (cuadriláteros con filas en dos tramos u olas), copiadas de los tramos y de los bytes que se guardan
 *     entre olas (cola_buf).
 *   - La cola se limita a KRIPTA_G2_FUSION_COLA_MIB: si se llena, on_chunk espera. El pool siempre avanza: sin
 *     hilos de pool la fusión no arranca.
 *   - Cada píxel guarda un orden y un color, y se resuelve con un máximo atómico (bp_g2_max). El orden,
 *     1 + 2*(q*(vpr-1)+c) + t (t = 1 para el segundo triángulo), es el del pintor de K0: gana el último que
 *     escribiría K0, sea cual sea el orden de los hilos. El color es el de la vía serie, entero: con menos bits, lo
 *     que se compone encima saldría a un nivel del que da con menos hilos.
 *   - La cobertura es la entera de G2_FIJO. Un cuadrilátero finito fuera del rango fijo (|d| >= 2^21 px) cuya
 *     caja toca la superficie lo pinta la funcion de la via serie (bp_g2_lejos).
 *   - Con G4 (kripta_malla5_oclusion_inversa.inc) la fase 3 no pinta los trabajos de filas: los guarda con las cajas de
 *     sus bloques, y la fase 5 los recorre de atrás hacia delante con oclusión por teselas. Sin G4 (/BBox o
 *     /Background en el sombreado), o pasado su tope de memoria, los pinta la fase 3 (bp_g2_filas). El
 *     resultado es el mismo bit a bit.
 *   - En la fase 3, los cuadriláteros de más de KRIPTA_G2_FUSION_GRANDE_PX píxeles de caja y los de fuera del
 *     rango fijo se reparten por franjas de filas entre los hilos (bp_g2_partir).
 *   - La fase 4 vuelca a la superficie los píxeles tocados.
 * Hasta la fase 4 no se toca la superficie: si bp_par_flate falla, falta memoria, un vértice es NaN o infinito
 * o el orden no cabe en 31 bits (unos 2^30 cuadriláteros), se descarta el búfer y la malla va por la vía serie
 * de K0. */
#ifndef KRIPTA_G2_FUSION_INC
#define KRIPTA_G2_FUSION_INC

#define BP_G2_ORDEN_MAX ((1ull << 31) - 1ull) /* 31 bits de orden y el de bp_g2_max */
#define BP_G2_BLQ 64 /* cuadrilateros por bloque del descarte por caja (bp_g2_filas) */

typedef struct bp_g2_trabajo {
    struct bp_g2_trabajo *sig;
    size_t nb;       /* bytes del trabajo (para el limite de la cola) */
    int q0;          /* primer cuadrilatero (fila de malla) */
    int nq;          /* filas de cuadrilateros; los bytes son nq + 1 filas desde q0 */
    int tipo;        /* 0 = filas de la malla; 1 = franja de un cuadrilatero grande (entero);
                      * 2 = franja de un cuadrilatero fuera del rango fijo (float de K0) */
    int y0, y1;      /* tipos 1 y 2: filas de pixeles [y0, y1] */
    uint64_t orden2; /* tipos 1 y 2: orden del segundo triangulo */
    union {
        bp_mesh_vert v[4]; /* tipos 1 y 2: v00, v10, v01, v11 */
        uint8_t bytes[1];  /* tipo 0: (nq + 1) * row_bytes (el trabajo se reserva con ese tamano) */
    } d;
} bp_g2_trabajo;

#define BP_G2_FRANJA_PX 16384u /* pixeles de caja por franja (aprox.) */

typedef struct bp_g2_fus {
    uint32_t *orden;         /* w * h; el doble del orden, 0 = sin tocar */
    float *color;            /* 3 por píxel, o NULL con salida de 8 bits */
    uint8_t *color8;         /* 4 por píxel, o NULL */
    int w, h, vpr;
    size_t row_bytes;
    const bp_sh5_ctx *ctx;
    bp_sh5_pool *pool;
    int n_bg, nt;
    /* cola de trabajos */
    pthread_mutex_t mu;
    pthread_cond_t cv;
    pthread_cond_t cv_hueco;
    size_t pend_bytes;       /* bytes de trabajos encolados y aun no tomados */
    bp_g2_trabajo *cab, *cola;
    bool cerrada;
    atomic_int error;
    /* estado del coordinador (solo on_wave) */
    int q_sig;               /* primer cuadrilatero aun no disponible */
    uint64_t cola_off;       /* bytes [cola_off, cola_off + cola_len) guardados de olas previas */
    size_t cola_len;
    uint8_t *cola_buf;       /* capacidad 2 * row_bytes */
    int g4;                  /* G4: oclusion inversa activa */
    int g4_nblk;             /* bloques de BP_G4_BLQ cuadrilateros por fila */
    int g4_nq;               /* cuadrilateros (filas) en g4_idx */
    bp_g2_trabajo *g4_hechos; /* trabajos de filas guardados (bajo mu) */
    bp_g2_trabajo **g4_idx;  /* fila de cuadrilateros -> trabajo (NULL: pintada en la fase 3) */
    atomic_size_t g4_bytes;  /* bytes guardados */
    atomic_int g4_q3;        /* filas pintadas en la fase 3 (tope de memoria) */
    atomic_int g4_sig;       /* siguiente franja de la fase 5 */
} bp_g2_fus;

static void bp_g2_encolar(bp_g2_fus *f, bp_g2_trabajo *t, bool esperar);

/* Filas de cuadrilateros por trabajo: un tramo grande (o un flujo inflado de una vez) se trocea para
 * que lo pinten varios hilos; sin trocear, un tramo de todo el flujo lo pinta un solo hilo. */
static inline int bp_g2_trozo(const bp_g2_fus *f) {
    size_t q = ((size_t)KRIPTA_G2_FUSION_TRABAJO_KIB << 10) / f->row_bytes;
    return q < 1u ? 1 : (q > 1048576u ? 1048576 : (int)q);
}

/* El orden que tiene el píxel i, o 0. */
static inline uint32_t bp_g2_orden(const bp_g2_fus *f, size_t i) {
    return __atomic_load_n(&f->orden[i], __ATOMIC_RELAXED) >> 1;
}

/* El color, como lo escribe la vía serie (bp_g2_px). */
static inline void bp_g2_color(bp_g2_fus *f, size_t i, float r, float g, float b) {
    if (f->color) {
        float *c = f->color + i * 3u;
        c[0] = r; c[1] = g; c[2] = b;
    } else {
        uint8_t *c = f->color8 + i * 4u;
        c[0] = (uint8_t)(r * 255.0f + 0.5f);
        c[1] = (uint8_t)(g * 255.0f + 0.5f);
        c[2] = (uint8_t)(b * 255.0f + 0.5f);
    }
}

/* El píxel i se queda con este color si su orden es el mayor. El bit bajo dice que otro hilo está escribiendo las tres
 * componentes: si va a perder, no se espera; si no, son unas pocas instrucciones. */
static inline void bp_g2_max(bp_g2_fus *f, size_t i, uint64_t orden, float r, float g, float b) {
    uint32_t *p = &f->orden[i];
    const uint32_t mio = (uint32_t)orden << 1;
    uint32_t o = __atomic_load_n(p, __ATOMIC_RELAXED);
    for (int vueltas = 0; o < mio;) {
        if (o & 1u) {
            if (++vueltas > 256) sched_yield();
            o = __atomic_load_n(p, __ATOMIC_RELAXED);
        } else if (__atomic_compare_exchange_n(p, &o, mio | 1u, true, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            bp_g2_color(f, i, r, g, b);
            __atomic_store_n(p, mio, __ATOMIC_RELEASE);
            return;
        }
    }
}

/* Mismo test entero que bp_g2_px. */
static inline bool bp_g2_px_max(const bp_g2_tri *t, int64_t X, int64_t Y, bp_g2_fus *f, size_t i, uint64_t orden) {
    int64_t e0 = t->A0 * X + t->B0 * Y + t->C0;
    int64_t e1 = t->A1 * X + t->B1 * Y + t->C1;
    int64_t e2 = t->A2 * X + t->B2 * Y + t->C2;
    if ((e0 | e1 | e2) < 0) return false;
    /* Si el pixel ya es de un triangulo posterior, este pierde: ni color ni maximo atomico. */
    if (bp_g2_orden(f, i) > orden) return true;
    float f0 = BP_FIJOF((float)e0 * t->inv), f1 = BP_FIJOF((float)e1 * t->inv), f2 = BP_RESTOF(f0, f1);
    const float r = bp_clampf(BP_SP3F(f0, t->a->r, f1, t->b->r, f2, t->c->r), 0.0f, 1.0f);
    const float g = bp_clampf(BP_SP3F(f0, t->a->g, f1, t->b->g, f2, t->c->g), 0.0f, 1.0f);
    const float b = bp_clampf(BP_SP3F(f0, t->a->b, f1, t->b->b, f2, t->c->b), 0.0f, 1.0f);
    bp_g2_max(f, i, orden, r, g, b);
    return true;
}

/* Un solo centro de pixel (X, Y): las mismas funciones de arista enteras que bp_g2_prep + bp_g2_px_max
 * (e0 = A0*X + B0*Y + C0 = (c-b) x (P-b), etc.: mismos enteros, misma cobertura), pero sin los
 * coeficientes C ni la division salvo si el centro esta dentro. Es el caso comun de una malla densa
 * (cuadrilateros de menos de un pixel). El color es la misma formula, pero con -ffast-math puede salir a
 * +-1 octavo de nivel del de bp_g2_px_max: que camino se toma no puede depender de los hilos. */
static inline bool bp_g2_px1(const bp_mesh_vert *a, const bp_mesh_vert *b, const bp_mesh_vert *c, int64_t X,
                             int64_t Y, bp_g2_fus *f, size_t i, uint64_t orden) {
    int64_t area = (int64_t)(b->fx - a->fx) * (int64_t)(c->fy - a->fy) -
                   (int64_t)(b->fy - a->fy) * (int64_t)(c->fx - a->fx);
    if (area == 0) return false;
    if (area < 0) {
        const bp_mesh_vert *s = b;
        b = c;
        c = s;
        area = -area;
    }
    int64_t e0 = (int64_t)(c->fx - b->fx) * (Y - b->fy) - (int64_t)(c->fy - b->fy) * (X - b->fx);
    int64_t e1 = (int64_t)(a->fx - c->fx) * (Y - c->fy) - (int64_t)(a->fy - c->fy) * (X - c->fx);
    int64_t e2 = (int64_t)(b->fx - a->fx) * (Y - a->fy) - (int64_t)(b->fy - a->fy) * (X - a->fx);
    if ((e0 | e1 | e2) < 0) return false;
    float inv = 1.0f / (float)area;
    float f0 = BP_FIJOF((float)e0 * inv), f1 = BP_FIJOF((float)e1 * inv), f2 = BP_RESTOF(f0, f1);
    const float r = bp_clampf(BP_SP3F(f0, a->r, f1, b->r, f2, c->r), 0.0f, 1.0f);
    const float g = bp_clampf(BP_SP3F(f0, a->g, f1, b->g, f2, c->g), 0.0f, 1.0f);
    const float bl = bp_clampf(BP_SP3F(f0, a->b, f1, b->b, f2, c->b), 0.0f, 1.0f);
    bp_g2_max(f, i, orden, r, g, bl);
    return true;
}

/* ¿No toca el triángulo las filas [y0, y1]? Con las cuentas de bp_rasterize_tri_band. */
static bool bp_g2_tri_fuera(const bp_mesh_vert *a, const bp_mesh_vert *b, const bp_mesh_vert *c, int w, int y0, int y1) {
    const float area2 = BP_RESTAF((b->dx - a->dx) * (c->dy - a->dy), b->dy - a->dy, c->dx - a->dx);
    return fabsf(area2) < 1e-8f || (area2 < 0.0f ? bp_tri_banda_fuera(a, c, b, w, y0, y1 + 1) : bp_tri_banda_fuera(a, b, c, w, y0, y1 + 1));
}

static inline bool bp_g2_cuadro_fuera(const bp_mesh_vert *v00, const bp_mesh_vert *v10, const bp_mesh_vert *v01, const bp_mesh_vert *v11, int w,
                                      int y0, int y1) {
    return bp_g2_tri_fuera(v00, v10, v01, w, y0, y1) && bp_g2_tri_fuera(v10, v11, v01, w, y0, y1);
}

/* Un cuadrilatero finito con algun vertice fuera del rango fijo (|d| >= 2^21 px), en las filas [y0, y1]: lo pinta aparte la misma función
 * que en la vía serie, y sus píxeles entran con el orden del segundo triángulo, que en ella va encima del primero. */
static int bp_g2_lejos(bp_g2_fus *f, const bp_mesh_vert v[4], uint64_t orden2, int y0, int y1) {
    if (bp_g2_cuadro_fuera(&v[0], &v[1], &v[2], &v[3], f->w, y0, y1)) return 0;
    const size_t n = (size_t)(y1 - y0 + 1) * (size_t)f->w, i0 = (size_t)y0 * (size_t)f->w;
    float *px = (float *)calloc(n, 4u * sizeof(float));
    if (!px) return -1;
    bp_quad_raster_band(&v[0], &v[1], &v[2], &v[3], f->w, y0, y1 + 1, (float)y0, (float)(y1 + 1), (float)f->w, y0, px, NULL);
    for (size_t i = 0; i < n; i++) {
        const float *c = px + 4u * i;
        if (c[3] > 0.0f) bp_g2_max(f, i0 + i, orden2, c[0], c[1], c[2]);
    }
    free(px);
    return 0;
}

static void bp_g2_partir(bp_g2_fus *f, const bp_mesh_vert *v00, const bp_mesh_vert *v10, const bp_mesh_vert *v01,
                         const bp_mesh_vert *v11, uint64_t orden2, int tipo, int y0, int y1);

/* Un cuadrilatero (dos triangulos de K0); orden2 = orden del segundo. Devuelve 0 si su caja no tiene ningun
 * centro de pixel en esas filas (no pinta nada).
 * ylo..yhi: filas de pixeles a pintar (toda la superficie, o una franja de un trabajo de tipo 1 o 2).
 * partir: true desde las filas de la malla; los cuadrilateros grandes se reparten por franjas. */
static int bp_g2_cuadro_max_y(const bp_mesh_vert *v00, const bp_mesh_vert *v10, const bp_mesh_vert *v01,
                              const bp_mesh_vert *v11, bp_g2_fus *f, uint64_t orden2, int ylo, int yhi,
                              bool partir) {
    int q[4];
    int k = bp_g2_caja(v00, v10, v01, v11, 0, f->w - 1, ylo, yhi, q);
    if (k == 0) return 0;
    if (k < 0) {
        /* Fuera del rango fijo y quiza en la superficie: con los cuatro vertices finitos se reparte por franjas (tipo 2),
         * que casi siempre cubre toda la pagina; con NaN o infinito, error, y la malla va por la via serie. */
        if (!(isfinite(v00->dx) && isfinite(v00->dy) && isfinite(v10->dx) && isfinite(v10->dy) &&
              isfinite(v01->dx) && isfinite(v01->dy) && isfinite(v11->dx) && isfinite(v11->dy)) || !partir) {
            atomic_store_explicit(&f->error, 1, memory_order_relaxed);
            return 1;
        }
        if (bp_g2_cuadro_fuera(v00, v10, v01, v11, f->w, ylo, yhi)) return 0;
        bp_g2_partir(f, v00, v10, v01, v11, orden2, 2, ylo, yhi);
        return 1;
    }
    const int w = f->w, px0 = q[0], px1 = q[1], py0 = q[2], py1 = q[3];
    bp_g2_tri t2, t1;
    if (px0 == px1 && py0 == py1) {
        const size_t i = (size_t)py0 * (size_t)w + (size_t)px0;
        /* Si el pixel ya es de un triangulo posterior, ninguno de los dos puede ganar. */
        if (bp_g2_orden(f, i) > orden2) return 1;
        int64_t X = (int64_t)px0 * 256 + 128, Y = (int64_t)py0 * 256 + 128;
        if (!bp_g2_px1(v10, v11, v01, X, Y, f, i, orden2)) bp_g2_px1(v00, v10, v01, X, Y, f, i, orden2 - 1u);
        return 1;
    }
    if (partir && (uint64_t)(px1 - px0 + 1) * (uint64_t)(py1 - py0 + 1) > (uint64_t)KRIPTA_G2_FUSION_GRANDE_PX) {
        /* Un cuadrilatero grande se reparte por franjas de filas entre los hilos del pool (tipo 1). Cada pixel se
         * resuelve igual (maximo atomico). */
        bp_g2_partir(f, v00, v10, v01, v11, orden2, 1, py0, py1);
        return 1;
    }
    bp_g2_prep(&t2, v10, v11, v01);
    bp_g2_prep(&t1, v00, v10, v01);
    if (!t1.ok && !t2.ok) return 1;
    for (int py = py0; py <= py1; py++) {
        int64_t Y = (int64_t)py * 256 + 128;
        size_t i = (size_t)py * (size_t)w + (size_t)px0;
        for (int px = px0; px <= px1; px++, i++) {
            int64_t X = (int64_t)px * 256 + 128;
            if (t2.ok && bp_g2_px_max(&t2, X, Y, f, i, orden2)) continue;
            if (t1.ok) bp_g2_px_max(&t1, X, Y, f, i, orden2 - 1u);
        }
    }
    return 1;
}

static inline int bp_g2_cuadro_max(const bp_mesh_vert *v00, const bp_mesh_vert *v10, const bp_mesh_vert *v01,
                                   const bp_mesh_vert *v11, bp_g2_fus *f, uint64_t orden2) {
    return bp_g2_cuadro_max_y(v00, v10, v01, v11, f, orden2, 0, f->h - 1, true);
}

/* Encola un cuadrilatero por franjas de ~BP_G2_FRANJA_PX pixeles (filas y0..y1). Solo desde la fase 3
 * (hilos del pool o el llamador en bp_g2_fus_cerrar): no espera hueco en la cola (si esperase, todos los
 * hilos que pintan podrian quedarse esperando). Si falta memoria, error: caida serie de K0. */
static void bp_g2_partir(bp_g2_fus *f, const bp_mesh_vert *v00, const bp_mesh_vert *v10, const bp_mesh_vert *v01,
                         const bp_mesh_vert *v11, uint64_t orden2, int tipo, int y0, int y1) {
    int filas = (int)(BP_G2_FRANJA_PX / (unsigned)f->w);
    if (filas < 1) filas = 1;
    for (int y = y0; y <= y1; y += filas) {
        bp_g2_trabajo *t = (bp_g2_trabajo *)malloc(sizeof(bp_g2_trabajo));
        if (!t) {
            atomic_store_explicit(&f->error, 1, memory_order_relaxed);
            return;
        }
        t->tipo = tipo;
        t->q0 = 0;
        t->nq = 0;
        t->nb = sizeof(bp_g2_trabajo);
        t->y0 = y;
        t->y1 = y + filas - 1 < y1 ? y + filas - 1 : y1;
        t->orden2 = orden2;
        t->d.v[0] = *v00;
        t->d.v[1] = *v10;
        t->d.v[2] = *v01;
        t->d.v[3] = *v11;
        bp_g2_encolar(f, t, false);
    }
}

static int bp_g2_franja(bp_g2_fus *f, const bp_g2_trabajo *t) {
    const bp_mesh_vert *v = t->d.v;
    if (t->tipo == 2) return bp_g2_lejos(f, v, t->orden2, t->y0, t->y1);
    bp_g2_cuadro_max_y(&v[0], &v[1], &v[2], &v[3], f, t->orden2, t->y0, t->y1, false);
    return 0;
}
BP_X86_VERSION(int, bp_g2_franja, (bp_g2_fus *f, const bp_g2_trabajo *t), (f, t))

/* n + 1 vertices de dos filas seguidas (los n cuadrilateros de un bloque).
 * true si todos son finitos y su caja queda fuera de la superficie con margen: ningun cuadrilatero del
 * bloque tiene un centro de pixel dentro, ni por el camino entero (|redondeo| <= 1/512 px < 0,01 px)
 * ni por el de K0 (margen 0,499), asi que saltarlo no cambia nada (ni el error de fuera de rango). */
static bool bp_g2_bloque_fuera(const bp_mesh_vert *a, const bp_mesh_vert *b, int n, float fw, float fh) {
    float xmn = FLT_MAX, xmx = -FLT_MAX, ymn = FLT_MAX, ymx = -FLT_MAX;
    uint32_t em = 0;
    for (int i = 0; i <= n; i++) {
        const bp_mesh_vert *v[2] = {a + i, b + i};
        for (int j = 0; j < 2; j++) {
            float x = v[j]->dx, y = v[j]->dy;
            uint32_t bx, by;
            memcpy(&bx, &x, 4);
            memcpy(&by, &y, 4);
            bx &= 0x7f800000u;
            by &= 0x7f800000u;
            em = bx > em ? bx : em;
            em = by > em ? by : em;
            xmn = x < xmn ? x : xmn;
            xmx = x > xmx ? x : xmx;
            ymn = y < ymn ? y : ymn;
            ymx = y > ymx ? y : ymx;
        }
    }
    if (em == 0x7f800000u) return false; /* infinito o NaN: decide cada cuadrilatero */
    return ymx < 0.49f || ymn > fh - 0.49f || xmx < 0.49f || xmn > fw - 0.49f;
}

/* Pinta los cuadrilateros q0 .. q0+nq-1; base apunta a los bytes de la fila q0. */
static int bp_g2_filas(bp_g2_fus *f, const uint8_t *base, int q0, int nq) {
    if (nq <= 0) return 0;
    const int vpr = f->vpr;
    if ((uint64_t)(q0 + nq) * (uint64_t)(vpr - 1) * 2u + 2u > BP_G2_ORDEN_MAX) return -1;
    bp_mesh_vert *buf = (bp_mesh_vert *)malloc(2u * (size_t)vpr * sizeof(bp_mesh_vert));
    if (!buf) return -1;
    bp_sh5_ctx lc = *f->ctx;
    lc.stm_data = base;
    bp_mesh_vert *r0 = buf, *r1 = buf + vpr;
    const float fw = (float)f->w, fh = (float)f->h;
    bool probar = true;
    BP_X86_FN(bp_unpack_mesh_row)(&lc, 0, r0);
    for (int k = 0; k < nq; k++) {
        BP_X86_FN(bp_unpack_mesh_row)(&lc, k + 1, r1);
        uint64_t o = 2u + 2u * (uint64_t)(q0 + k) * (uint64_t)(vpr - 1);
        /* Descarte perezoso por bloques de BP_G2_BLQ cuadrilateros: la caja del bloque solo se mira
         * despues de un bloque que no ha pintado nada (malla fuera de la pagina, o en parte), asi que
         * una malla que cae en la pagina no paga nada. */
        for (int c0 = 0; c0 < vpr - 1; c0 += BP_G2_BLQ) {
            int c1 = c0 + BP_G2_BLQ < vpr - 1 ? c0 + BP_G2_BLQ : vpr - 1;
            if (probar && bp_g2_bloque_fuera(&r0[c0], &r1[c0], c1 - c0, fw, fh)) {
                o += 2u * (uint64_t)(c1 - c0);
                continue;
            }
            int toca = 0;
            for (int c = c0; c < c1; c++, o += 2u) {
                toca |= bp_g2_cuadro_max(&r0[c], &r0[c + 1], &r1[c], &r1[c + 1], f, o);
            }
            probar = !toca;
        }
        bp_mesh_vert *s = r0;
        r0 = r1;
        r1 = s;
    }
    free(buf);
    return 0;
}
BP_X86_VERSION(int, bp_g2_filas, (bp_g2_fus *f, const uint8_t *base, int q0, int nq), (f, base, q0, nq))

static void bp_g2_pool_fase(bp_sh5_pool *pool, const bp_sh5_ctx *ctx, int fase, int n_bg, int nt, bool esperar);
#include "patrones/kripta_malla5_oclusion_inversa.inc"

/* Filas enteras de [off, off + len): primera fila entera y fin (exclusivo). */
static inline void bp_g2_rango(uint64_t off, size_t len, size_t rb, int64_t *rf, int64_t *re) {
    *rf = (int64_t)((off + rb - 1u) / rb);
    *re = (int64_t)((off + len) / rb);
}

static int bp_g2_fus_chunk(uint64_t off, const uint8_t *data, size_t len, bp_sh5_pf_ctx *pc) {
    bp_g2_fus *f = pc->g2;
    if (bp_k31_put(&pc->k31, off, data, len) != 0) return -1;
    if (len == 0) return 0;
    const size_t rb = f->row_bytes;
    int64_t rf, re;
    bp_g2_rango(off, len, rb, &rf, &re);
    if (re - rf >= 2) {
        if (re > INT32_MAX) return -1;
        const int trozo = bp_g2_trozo(f);
        for (int64_t q = rf; q < re - 1; q += trozo) {
            int nq = (int)((re - 1 - q) < trozo ? (re - 1 - q) : trozo);
            size_t nb = (size_t)(nq + 1) * rb;
            size_t nbx = f->g4 ? nb + bp_g4_extra(f, nq) : nb; /* G4: y las cajas de sus bloques */
            bp_g2_trabajo *t = (bp_g2_trabajo *)malloc(offsetof(bp_g2_trabajo, d) + (nbx > sizeof(t->d) ? nbx : sizeof(t->d)));
            if (!t) return -1;
            t->tipo = 0;
            t->q0 = (int)q;
            t->nq = nq;
            t->nb = nb;
            memcpy(t->d.bytes, data + (size_t)((uint64_t)q * rb - off), nb);
            bp_g2_encolar(f, t, true);
        }
    }
    return atomic_load_explicit(&f->error, memory_order_relaxed) ? -1 : 0;
}

/* Copia [lo, hi) desde la cola guardada y los tramos sellados (ordenados y contiguos). */
static void bp_g2_copiar(bp_g2_fus *f, const bp_k31_set *ks, int n, uint64_t lo, uint64_t hi, uint8_t *dst) {
    uint64_t c_fin = f->cola_off + f->cola_len;
    if (lo < c_fin) {
        uint64_t e = hi < c_fin ? hi : c_fin;
        memcpy(dst, f->cola_buf + (lo - f->cola_off), (size_t)(e - lo));
        dst += e - lo;
        lo = e;
    }
    for (int i = 0; i < n && lo < hi; i++) {
        uint64_t so = ks->s[i].off, se = so + ks->s[i].len;
        if (se <= lo) continue;
        uint64_t e = hi < se ? hi : se;
        memcpy(dst, ks->s[i].data + (lo - so), (size_t)(e - lo));
        dst += e - lo;
        lo = e;
    }
}

static void bp_g2_encolar(bp_g2_fus *f, bp_g2_trabajo *t, bool esperar) {
    t->sig = NULL;
    pthread_mutex_lock(&f->mu);
    while (esperar && f->pend_bytes > 0 && f->pend_bytes + t->nb > (size_t)KRIPTA_G2_FUSION_COLA_MIB << 20) {
        pthread_cond_wait(&f->cv_hueco, &f->mu);
    }
    f->pend_bytes += t->nb;
    if (f->cola) f->cola->sig = t;
    else f->cab = t;
    f->cola = t;
    pthread_cond_signal(&f->cv);
    pthread_mutex_unlock(&f->mu);
}

/* Encola de una vez la lista cab..cola (ya enlazada, nb bytes) con un solo aviso. */
static void bp_g2_encolar_lista(bp_g2_fus *f, bp_g2_trabajo *cab, bp_g2_trabajo *cola, size_t nb) {
    if (!cab) return;
    pthread_mutex_lock(&f->mu);
    f->pend_bytes += nb;
    if (f->cola) f->cola->sig = cab;
    else f->cab = cab;
    f->cola = cola;
    pthread_cond_signal(&f->cv);
    pthread_mutex_unlock(&f->mu);
}

static int bp_g2_fus_wave(uint64_t total, bp_sh5_pf_ctx *pc) {
    bp_g2_fus *f = pc->g2;
    int n = bp_k31_seal(&pc->k31, total);
    if (n < 0 || atomic_load_explicit(&f->error, memory_order_relaxed)) return -1;
    const size_t rb = f->row_bytes;
    const int64_t R = (int64_t)(total / rb); /* filas enteras disponibles */
    if (R > INT32_MAX) return -1;
    const int q_fin = R >= 1 ? (int)(R - 1) : 0; /* cuadrilateros disponibles: [q_sig, q_fin) */
    /* [q_sig, q_fin) menos lo que pinto cada on_chunk de esta ola ([rf, re-1) de cada tramo, en orden
     * creciente y disjunto): el resto son costuras, que se copian y se encolan. */
    int64_t q = f->q_sig;
    /* Las costuras de la ola se encolan juntas al final, con un solo aviso: despertar a un hilo por cada una le
     * cuesta tiempo al coordinador, sobre todo en una maquina virtual. */
    bp_g2_trabajo *l_cab = NULL, *l_cola = NULL;
    size_t l_nb = 0;
    for (int i = 0; i <= n; i++) {
        int64_t d0 = q_fin, d1 = q_fin;
        if (i < n) {
            int64_t rf, re;
            bp_g2_rango(pc->k31.s[i].off, pc->k31.s[i].len, rb, &rf, &re);
            if (re - rf < 2) continue;
            d0 = rf;
            d1 = re - 1;
        }
        const int trozo = bp_g2_trozo(f);
        for (int64_t c = q; c < d0; c += trozo) {
            int nq = (int)((d0 - c) < trozo ? (d0 - c) : trozo);
            size_t nb = (size_t)(nq + 1) * rb;
            size_t nbx = f->g4 ? nb + bp_g4_extra(f, nq) : nb; /* G4: y las cajas de sus bloques */
            bp_g2_trabajo *t = (bp_g2_trabajo *)malloc(offsetof(bp_g2_trabajo, d) + (nbx > sizeof(t->d) ? nbx : sizeof(t->d)));
            if (!t) {
                bp_g2_encolar_lista(f, l_cab, l_cola, l_nb);
                return -1;
            }
            t->tipo = 0;
            t->q0 = (int)c;
            t->nq = nq;
            t->nb = nb;
            t->sig = NULL;
            bp_g2_copiar(f, &pc->k31, n, (uint64_t)c * rb, (uint64_t)(c + nq + 1) * rb, t->d.bytes);
            if (l_cola) l_cola->sig = t;
            else l_cab = t;
            l_cola = t;
            l_nb += nb;
        }
        if (d1 > q) q = d1;
    }
    bp_g2_encolar_lista(f, l_cab, l_cola, l_nb); /* el coordinador no espera hueco: los on_chunk ya no corren */
    if (q_fin > f->q_sig) f->q_sig = q_fin;
    /* Nueva cola: desde la fila q_sig (la primera de los cuadrilateros pendientes) hasta total. */
    uint64_t nlo = (uint64_t)f->q_sig * rb;
    if (total - nlo > 2u * rb) return -1; /* no puede pasar: q_sig = R - 1 */
    uint8_t *nb = (uint8_t *)malloc(2u * rb);
    if (!nb) return -1;
    bp_g2_copiar(f, &pc->k31, n, nlo, total, nb);
    free(f->cola_buf);
    f->cola_buf = nb;
    f->cola_off = nlo;
    f->cola_len = (size_t)(total - nlo);
    return 0;
}

/* Fase 3 (pool): toma trabajos hasta que la cola se cierra y queda vacia; los pinta o, con G4, guarda los de filas.
 * Fase 4 (pool): vuelca el bufer a la superficie por franjas de filas.
 * Fase 5 (pool, entre las dos): pasada inversa de G4 (bp_g4_fase5). */
static void bp_g2_fus_fase(bp_sh5_pool *pool, const bp_sh5_ctx *ctx, int tid) {
    bp_g2_fus *f = (bp_g2_fus *)ctx->g2_fus;
    if (pool->phase == 5) {
        BP_X86_FN(bp_g4_fase5)(f);
        return;
    }
    if (pool->phase == 3) {
        for (;;) {
            pthread_mutex_lock(&f->mu);
            while (!f->cab && !f->cerrada) pthread_cond_wait(&f->cv, &f->mu);
            bp_g2_trabajo *t = f->cab;
            if (t) {
                f->cab = t->sig;
                if (!f->cab) f->cola = NULL;
                f->pend_bytes -= t->nb;
                pthread_cond_broadcast(&f->cv_hueco);
            }
            pthread_mutex_unlock(&f->mu);
            if (!t) return;
            /* G4: un trabajo de filas se guarda con las cajas de sus bloques (salvo pasado el tope de memoria:
             * entonces se pinta ya; el maximo no depende del orden). */
            if (f->g4 && t->tipo == 0 && !atomic_load_explicit(&f->error, memory_order_relaxed) &&
                atomic_fetch_add(&f->g4_bytes, t->nb) + t->nb <= ((size_t)KRIPTA_G4_OCLU_MAX_MIB << 20)) {
                if (bp_g4_preparar(f, t) != 0) {
                    atomic_store_explicit(&f->error, 1, memory_order_relaxed);
                    free(t);
                    continue;
                }
                pthread_mutex_lock(&f->mu);
                t->sig = f->g4_hechos;
                f->g4_hechos = t;
                pthread_mutex_unlock(&f->mu);
                continue;
            }
            if (f->g4 && t->tipo == 0) atomic_fetch_add(&f->g4_q3, t->nq);
            if (!atomic_load_explicit(&f->error, memory_order_relaxed) &&
                (t->tipo == 0 ? BP_X86_FN(bp_g2_filas)(f, t->d.bytes, t->q0, t->nq) : BP_X86_FN(bp_g2_franja)(f, t)) != 0) {
                atomic_store_explicit(&f->error, 1, memory_order_relaxed);
            }
            free(t);
        }
    }
    /* fase 4 */
    const int w = f->w;
    int y0 = (f->h * tid) / pool->n_workers, y1 = (f->h * (tid + 1)) / pool->n_workers;
    float *of = ctx->out_rgba8 ? NULL : ctx->surf->rgba;
    uint8_t *o8 = ctx->out_rgba8;
    for (int y = y0; y < y1; y++) {
        size_t i = (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++, i++) {
            if (!f->orden[i]) continue;
            const size_t k = i * 4u;
            if (of) {
                memcpy(of + k, f->color + i * 3u, 3u * sizeof(float));
                of[k + 3] = 1.0f;
            } else {
                memcpy(o8 + k, f->color8 + k, 3u);
                o8[k + 3] = 255u;
            }
        }
    }
}

static void bp_g2_pool_fase(bp_sh5_pool *pool, const bp_sh5_ctx *ctx, int fase, int n_bg, int nt, bool esperar) {
    pthread_mutex_lock(&pool->mu);
    pool->phase = fase;
    pool->active = n_bg;
    pool->gen++;
    pthread_cond_broadcast(&pool->cv_start);
    pthread_mutex_unlock(&pool->mu);
    if (!esperar) return;
    bp_sh5_run_worker_phase(pool, ctx, 0);
    for (int t = 1; t < nt; t++) {
        if (!pool->thread_ok[t]) bp_sh5_run_worker_phase(pool, ctx, t);
    }
    pthread_mutex_lock(&pool->mu);
    while (pool->active > 0) pthread_cond_wait(&pool->cv_done, &pool->mu);
    pthread_mutex_unlock(&pool->mu);
}

static void bp_g2_fus_soltar(bp_g2_fus *f) {
    free(f->orden);
    free(f->color);
    free(f->color8);
    free(f->cola_buf);
}

/* Arranque: true si la fusion queda activa (fase 3 lanzada en el pool). tope: lo que pueden ocupar sus pixeles; sin ella el dibujo es el
 * mismo. */
static bool bp_g2_fus_abrir(bp_g2_fus *f, bp_sh5_pool *pool, bp_sh5_ctx *ctx, int n_bg, int nt, size_t row_bytes, size_t tope) {
    memset(f, 0, sizeof(*f));
    if (!ctx->direct_surf || ctx->vpr < 2 || row_bytes == 0 || n_bg < 1) return false;
    if (!ctx->out_rgba8 && !ctx->surf->rgba) return false;
    size_t npx = (size_t)ctx->surf->w * (size_t)ctx->surf->h;
    if (npx == 0 || npx > KRIPTA_G2_FUSION_MAX_PX || npx * (ctx->out_rgba8 ? 8u : 16u) > tope) return false;
    f->orden = (uint32_t *)calloc(npx, sizeof(uint32_t));
    if (ctx->out_rgba8) f->color8 = (uint8_t *)malloc(npx * 4u);
    else f->color = (float *)malloc(npx * 3u * sizeof(float));
    f->cola_buf = (uint8_t *)malloc(2u * row_bytes);
    if (!f->orden || (!f->color && !f->color8) || !f->cola_buf) {
        bp_g2_fus_soltar(f);
        return false;
    }
    if (pthread_mutex_init(&f->mu, NULL) != 0) {
        bp_g2_fus_soltar(f);
        return false;
    }
    if (pthread_cond_init(&f->cv, NULL) != 0) {
        pthread_mutex_destroy(&f->mu);
        bp_g2_fus_soltar(f);
        return false;
    }
    if (pthread_cond_init(&f->cv_hueco, NULL) != 0) {
        pthread_cond_destroy(&f->cv);
        pthread_mutex_destroy(&f->mu);
        bp_g2_fus_soltar(f);
        return false;
    }
    atomic_init(&f->error, 0);
    f->w = ctx->surf->w;
    f->h = ctx->surf->h;
    f->vpr = ctx->vpr;
    f->row_bytes = row_bytes;
    f->ctx = ctx;
    f->pool = pool;
    f->n_bg = n_bg;
    f->nt = nt;
    ctx->g2_fus = f;
    /* G4: solo con relleno opaco seguro (superficie directa, modo normal, sin alfa ni mascara) y sin /BBox
     * ni /Background en la shading (ctx->g4_veto). */
    f->g4 = !ctx->g4_veto && ctx->bm == BP_BM_NORMAL && !ctx->clip_mask && ctx->alpha >= 1.0f - 1e-6f;
    f->g4_nblk = (ctx->vpr - 1 + BP_G4_BLQ - 1) / BP_G4_BLQ;
    atomic_init(&f->g4_bytes, 0);
    atomic_init(&f->g4_q3, 0);
    atomic_init(&f->g4_sig, 0);
    bp_g2_pool_fase(pool, ctx, 3, n_bg, nt, false);
    return true;
}

/* Cierre: drena los trabajos (el llamador ayuda), y si rc == 0 y no hubo error vuelca el bufer.
 * Devuelve el rc que debe ver el llamador (distinto de 0: caida serie, superficie intacta). */
static int bp_g2_fus_cerrar(bp_g2_fus *f, int rc) {
    bp_sh5_ctx *ctx = (bp_sh5_ctx *)f->ctx;
    pthread_mutex_lock(&f->mu);
    f->cerrada = true;
    pthread_cond_broadcast(&f->cv);
    pthread_mutex_unlock(&f->mu);
    /* El llamador drena lo que quede y espera al pool (misma pauta que bp_sh5_process_chunk). */
    bp_sh5_run_worker_phase(f->pool, ctx, 0);
    for (int t = 1; t < f->nt; t++) {
        if (!f->pool->thread_ok[t]) bp_sh5_run_worker_phase(f->pool, ctx, t);
    }
    pthread_mutex_lock(&f->pool->mu);
    while (f->pool->active > 0) pthread_cond_wait(&f->pool->cv_done, &f->pool->mu);
    pthread_mutex_unlock(&f->pool->mu);
    if (rc == 0 && atomic_load_explicit(&f->error, memory_order_relaxed)) rc = -1;
    if (rc == 0 && f->g4) rc = bp_g4_cerrar(f); /* G4: fase 5 (pasada inversa) */
    while (f->g4_hechos) {
        bp_g2_trabajo *t = f->g4_hechos;
        f->g4_hechos = t->sig;
        free(t);
    }
    free(f->g4_idx);
    f->g4_idx = NULL;
    if (rc == 0) bp_g2_pool_fase(f->pool, ctx, 4, f->n_bg, f->nt, true);
    while (f->cab) {
        bp_g2_trabajo *t = f->cab;
        f->cab = t->sig;
        free(t);
    }
    pthread_cond_destroy(&f->cv_hueco);
    pthread_cond_destroy(&f->cv);
    pthread_mutex_destroy(&f->mu);
    bp_g2_fus_soltar(f);
    ctx->g2_fus = NULL;
    return rc;
}

#endif /* KRIPTA_G2_FUSION_INC */
