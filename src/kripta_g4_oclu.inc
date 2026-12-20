/* SPDX-License-Identifier: AGPL-3.0-only */
/* Contribucion de optimizacion (G4_OCLU, -DKRIPTA_G4_OCLU sobre G2_FUSION): Kripta Studios, 2026-12-19
 * (contra_galgo_g1, encargo 4). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * Idea publica (autor de PDFinitivo): con relleno opaco el color de una muestra lo pone el ultimo
 * triangulo que la cubre; recorriendo los bloques de atras hacia delante con un mapa de cobertura por
 * teselas, un bloque cuya caja cae entera en teselas ya cubiertas del todo no se rasteriza. No se copia
 * codigo.
 *
 * Sobre la fusion de G3 (kripta_g2_fusion.inc), misma salida bit a bit ("ultimo gana" = maximo del orden):
 *   - fase 3 (durante el inflado): cada trabajo de filas NO se pinta. Se calcula la caja de pixeles de cada
 *     bloque de BP_G4_BLQ cuadrilateros a partir de las coordenadas crudas (minimo y maximo enteros de los
 *     vertices del bloque, llevados por la matriz afin: la caja de las cuatro esquinas contiene la de todos
 *     los vertices; margen de 1 px, mas que el redondeo del float y del punto fijo) y el trabajo se guarda
 *     (sus bytes) hasta el final. Sin desempaquetar ni color: lo hace la pasada inversa solo si hace falta.
 *     Un bloque "especial" (alguna esquina no finita o a 2^20 px o mas) se pinta ahi mismo como en G3
 *     (maximo atomico, mismo error y misma caida serie con NaN/infinito) y no entra en la pasada inversa;
 *     Un bloque cuya caja (finita, < 1e38) cae entera fuera de la superficie con 1 px de margen no pinta nada
 *     ni da error en G3: se salta (sea especial o no);
 *   - fase 5 (tras el inflado): franjas de 2^KRIPTA_G4_OCLU_FRANJA_LOG2 filas (teselas de
 *     2^KRIPTA_G4_OCLU_TESELA_LOG2 px) repartidas entre los hilos del pool por un contador; cada hilo recorre los bloques de su franja del ultimo al primero (y dentro de cada bloque, los
 *     cuadrilateros del ultimo al primero, el segundo triangulo antes que el primero). Un pixel "visto" (lo
 *     cubre ya un triangulo posterior no especial) es definitivo y no se vuelve a probar; las teselas
 *     cuentan sus pixeles vistos. Un bloque (o un cuadrilatero) cuya caja cae en teselas llenas se salta
 *     sin desempaquetar; cuando todas las teselas de la franja estan llenas, la franja acaba. Cada pixel es
 *     de un solo hilo: sin atomicos. Se escribe si el pixel no tiene ya un orden mayor (de un bloque
 *     especial): el resultado es el maximo de G3 con la misma prueba de cobertura (camino de un pixel con
 *     la caja entera, franjas de los cuadrilateros grandes como G3) y el mismo color;
 *   - si falta memoria o hay error, se cae a la via serie de K0 como en G3 (la superficie no se ha tocado).
 * Solo se activa con la fusion (superficie directa: relleno opaco, sin alfa, modo normal, sin mascara) y
 * si la shading no tiene /BBox ni /Background (K0 no los aplica en el tipo 5; por prudencia). Generico:
 * nada depende del PDF. Solo desde kripta_g2_fusion.inc. */
#ifndef KRIPTA_G4_OCLU_INC
#define KRIPTA_G4_OCLU_INC

#ifndef KRIPTA_G4_OCLU_TESELA_LOG2
#define KRIPTA_G4_OCLU_TESELA_LOG2 3 /* teselas de 8 x 8 px */
#endif
#ifndef KRIPTA_G4_OCLU_FRANJA_LOG2
#define KRIPTA_G4_OCLU_FRANJA_LOG2 4 /* franjas de 16 filas (>= tesela) */
#endif
#ifndef KRIPTA_G4_OCLU_BLQ
#define KRIPTA_G4_OCLU_BLQ 16 /* cuadrilateros por bloque de oclusion */
#endif
#if KRIPTA_G4_OCLU_FRANJA_LOG2 < KRIPTA_G4_OCLU_TESELA_LOG2
#error "KRIPTA_G4_OCLU_FRANJA_LOG2 < KRIPTA_G4_OCLU_TESELA_LOG2"
#endif
#ifndef KRIPTA_G4_OCLU_MAX_MIB
#define KRIPTA_G4_OCLU_MAX_MIB 512u /* bytes guardados como maximo; si se pasa, el resto se pinta como G3 */
#endif
#define BP_G4_T (1 << KRIPTA_G4_OCLU_TESELA_LOG2)
#define BP_G4_F (1 << KRIPTA_G4_OCLU_FRANJA_LOG2)
#define BP_G4_BLQ KRIPTA_G4_OCLU_BLQ
#define BP_G4_LIM 1048576.0 /* 2^20 px: por debajo, ningun vertice del bloque sale del rango fijo */

typedef struct bp_g4_caja {
    int32_t x0, x1, y0, y1; /* pixeles [x0, x1] x [y0, y1]; vacia si x0 > x1 */
} bp_g4_caja;

static inline size_t bp_g4_extra(const bp_g2_fus *f, int nq) {
    return 16u + (size_t)nq * (size_t)(f->g4_nblk + 1) * sizeof(bp_g4_caja);
}

/* Cajas del trabajo: nq * nblk cajas de bloque y despues nq cajas de fila (solo y0, y1). */
static inline bp_g4_caja *bp_g4_cajas(bp_g2_trabajo *t) {
    return (bp_g4_caja *)(void *)(t->d.bytes + ((t->nb + 15u) & ~(size_t)15u));
}

static inline uint32_t bp_g4_coord(const uint8_t *vp, int bpc, int idx) {
    switch (bpc) {
    case 8: return vp[idx];
    case 16: return ((uint32_t)vp[2 * idx] << 8) | (uint32_t)vp[2 * idx + 1];
    case 24: return bp_read_uint_be(vp + 3 * idx, 3);
    case 32: return bp_read_uint_be(vp + 4 * idx, 4);
    default: {
        size_t pos = (size_t)idx * (size_t)bpc;
        return bp_read_bits(vp, &pos, bpc);
    }
    }
}

/* Pinta un bloque especial como G3 (desempaqueta las columnas c0..c1 de las filas k y k+1). */
static void bp_g4_especial(bp_g2_fus *f, bp_sh5_ctx *lc, const uint8_t *fila0, int c0, int c1, uint64_t o,
                           bp_mesh_vert *r0, bp_mesh_vert *r1) {
    const size_t bpv = f->ctx->bytes_per_vert;
    lc->vpr = c1 - c0 + 1;
    lc->stm_data = fila0 + (size_t)c0 * bpv;
    bp_unpack_mesh_row(lc, 0, r0);
    lc->stm_data = fila0 + f->row_bytes + (size_t)c0 * bpv;
    bp_unpack_mesh_row(lc, 0, r1);
    for (int c = 0; c < c1 - c0; c++, o += 2u) bp_g2_cuadro_max(&r0[c], &r0[c + 1], &r1[c], &r1[c + 1], f, o);
}

/* Fase 3: cajas de los bloques de un trabajo de filas (y los bloques especiales, pintados). */
static int bp_g4_preparar(bp_g2_fus *f, bp_g2_trabajo *t) {
    const int vpr = f->vpr, nblk = f->g4_nblk, q0 = t->q0, nq = t->nq;
    if (nq <= 0) return 0;
    if ((uint64_t)(q0 + nq) * (uint64_t)(vpr - 1) * 2u + 2u > BP_G2_ORDEN_MAX) return -1;
    const bp_sh5_ctx *ctx = f->ctx;
    const int bpc = ctx->bpc;
    const size_t bpv = ctx->bytes_per_vert, rb = f->row_bytes;
    const double m_ax = ctx->m_ax, m_cx = ctx->m_cx, m_ex = ctx->m_ex;
    const double m_by = ctx->m_by, m_dy = ctx->m_dy, m_fy = ctx->m_fy;
    const int w = f->w, h = f->h;
    bp_g4_caja *cj = bp_g4_cajas(t), *cf = cj + (size_t)nq * (size_t)nblk;
    bp_sh5_ctx *lc = NULL;
    bp_mesh_vert *buf = NULL;
    int rc = 0;
    for (int k = 0; k < nq; k++) {
        const uint8_t *fila0 = t->d.bytes + (size_t)k * rb;
        int32_t ry0 = INT32_MAX, ry1 = INT32_MIN;
        for (int b = 0; b < nblk; b++) {
            const int c0 = b * BP_G4_BLQ, c1 = c0 + BP_G4_BLQ < vpr - 1 ? c0 + BP_G4_BLQ : vpr - 1;
            uint32_t xmn = UINT32_MAX, xmx = 0, ymn = UINT32_MAX, ymx = 0;
            for (int j = 0; j < 2; j++) {
                const uint8_t *vp = fila0 + (size_t)j * rb + (size_t)c0 * bpv;
                if (bpc == 16) {
                    for (int c = c0; c <= c1; c++, vp += bpv) {
                        uint32_t x = ((uint32_t)vp[0] << 8) | vp[1], y = ((uint32_t)vp[2] << 8) | vp[3];
                        xmn = x < xmn ? x : xmn;
                        xmx = x > xmx ? x : xmx;
                        ymn = y < ymn ? y : ymn;
                        ymx = y > ymx ? y : ymx;
                    }
                } else {
                    for (int c = c0; c <= c1; c++, vp += bpv) {
                        uint32_t x = bp_g4_coord(vp, bpc, 0), y = bp_g4_coord(vp, bpc, 1);
                        xmn = x < xmn ? x : xmn;
                        xmx = x > xmx ? x : xmx;
                        ymn = y < ymn ? y : ymn;
                        ymx = y > ymx ? y : ymx;
                    }
                }
            }
            /* Caja de las cuatro esquinas por la matriz afin (contiene la imagen de todos los vertices). */
            double X[2] = {(double)xmn, (double)xmx}, Y[2] = {(double)ymn, (double)ymx};
            double dxn = HUGE_VAL, dxx = -HUGE_VAL, dyn = HUGE_VAL, dyx = -HUGE_VAL;
            for (int a = 0; a < 2; a++) {
                for (int e = 0; e < 2; e++) {
                    double dx = m_ax * X[a] + m_cx * Y[e] + m_ex, dy = m_by * X[a] + m_dy * Y[e] + m_fy;
                    dxn = dx < dxn ? dx : dxn;
                    dxx = dx > dxx ? dx : dxx;
                    dyn = dy < dyn ? dy : dyn;
                    dyx = dy > dyx ? dy : dyx;
                }
            }
            bp_g4_caja *q = &cj[(size_t)k * (size_t)nblk + (size_t)b];
            q->x0 = 1;
            q->x1 = 0;
            q->y0 = 1;
            q->y1 = 0;
            if (dxn > -1e38 && dxx < 1e38 && dyn > -1e38 && dyx < 1e38 &&
                (dxx < -1.0 || dxn > (double)w + 1.0 || dyx < -1.0 || dyn > (double)h + 1.0))
                continue; /* fuera de la superficie (vertices finitos en float): G3 no pinta ni da error */
            if (!(dxn > -BP_G4_LIM && dxx < BP_G4_LIM && dyn > -BP_G4_LIM && dyx < BP_G4_LIM)) {
                /* Especial (o NaN): se pinta ya, como G3. */
                if (!lc) {
                    lc = (bp_sh5_ctx *)malloc(sizeof(bp_sh5_ctx));
                    buf = (bp_mesh_vert *)malloc(2u * (BP_G4_BLQ + 1u) * sizeof(bp_mesh_vert));
                    if (!lc || !buf) {
                        rc = -1;
                        goto fin;
                    }
                    *lc = *ctx;
                }
                bp_g4_especial(f, lc, fila0, c0, c1, 2u + 2u * ((uint64_t)(q0 + k) * (uint64_t)(vpr - 1) + (uint64_t)c0),
                               buf, buf + BP_G4_BLQ + 1);
                if (atomic_load_explicit(&f->error, memory_order_relaxed)) {
                    rc = -1;
                    goto fin;
                }
                continue;
            }
            /* Un centro px*256+128 esta en la caja fija si px >= (min - 0,5 px): margen de 1 px. */
            int32_t x0 = (int32_t)floor(dxn - 1.0), x1 = (int32_t)floor(dxx + 1.0);
            int32_t y0 = (int32_t)floor(dyn - 1.0), y1 = (int32_t)floor(dyx + 1.0);
            if (x0 < 0) x0 = 0;
            if (x1 > w - 1) x1 = w - 1;
            if (y0 < 0) y0 = 0;
            if (y1 > h - 1) y1 = h - 1;
            if (x0 > x1 || y0 > y1) continue;
            q->x0 = x0;
            q->x1 = x1;
            q->y0 = y0;
            q->y1 = y1;
            ry0 = y0 < ry0 ? y0 : ry0;
            ry1 = y1 > ry1 ? y1 : ry1;
        }
        cf[k].x0 = 0;
        cf[k].x1 = 0;
        cf[k].y0 = ry0;
        cf[k].y1 = ry1;
    }
fin:
    free(lc);
    free(buf);
    return rc;
}


/* Estado de un hilo en la fase 5 (una franja cada vez). */
typedef struct bp_g4_loc {
    int sy0, sy1, w, nfull, ntx, nte; /* nte: teselas de la franja actual */
    uint8_t *vis;   /* BP_G4_F * w: pixel visto */
    uint32_t *cnt;  /* pixeles vistos por tesela */
    uint32_t *area; /* pixeles de cada tesela de la franja */
    uint8_t *llena; /* tesela llena */
    bp_mesh_vert *r0, *r1;
    bp_sh5_ctx lc;
    long long n_blq, n_salt, n_cuad, n_csalt;
} bp_g4_loc;

/* Teselas de [x0, x1] x [y0, y1] (filas recortadas a la franja) todas llenas. */
static inline bool bp_g4_llenas(const bp_g4_loc *L, int x0, int x1, int y0, int y1) {
    if (y0 < L->sy0) y0 = L->sy0;
    if (y1 > L->sy1) y1 = L->sy1;
    const int t0 = x0 >> KRIPTA_G4_OCLU_TESELA_LOG2, t1 = x1 >> KRIPTA_G4_OCLU_TESELA_LOG2;
    for (int ty = (y0 - L->sy0) >> KRIPTA_G4_OCLU_TESELA_LOG2; ty <= ((y1 - L->sy0) >> KRIPTA_G4_OCLU_TESELA_LOG2); ty++) {
        const uint8_t *ll = L->llena + (size_t)ty * (size_t)L->ntx;
        for (int tx = t0; tx <= t1; tx++) {
            if (!ll[tx]) return false;
        }
    }
    return true;
}

static inline void bp_g4_visto(bp_g4_loc *L, uint8_t *v, int px, int py) {
    *v = 1u;
    int ti = ((py - L->sy0) >> KRIPTA_G4_OCLU_TESELA_LOG2) * L->ntx + (px >> KRIPTA_G4_OCLU_TESELA_LOG2);
    if (++L->cnt[ti] == L->area[ti]) {
        L->llena[ti] = 1u;
        L->nfull++;
    }
}

/* Mismo test y mismo color que bp_g2_px_max; escritura simple (el pixel es de este hilo). */
static inline bool bp_g4_px(const bp_g2_tri *t, int64_t X, int64_t Y, uint64_t *px, uint64_t orden) {
    int64_t e0 = t->A0 * X + t->B0 * Y + t->C0;
    int64_t e1 = t->A1 * X + t->B1 * Y + t->C1;
    int64_t e2 = t->A2 * X + t->B2 * Y + t->C2;
    if ((e0 | e1 | e2) < 0) return false;
    if ((*px >> 33) > orden) return true;
    float f0 = (float)e0 * t->inv, f1 = (float)e1 * t->inv, f2 = 1.0f - f0 - f1;
    uint32_t r = bp_g2_canal(bp_clampf(f0 * t->a->r + f1 * t->b->r + f2 * t->c->r, 0.0f, 1.0f));
    uint32_t g = bp_g2_canal(bp_clampf(f0 * t->a->g + f1 * t->b->g + f2 * t->c->g, 0.0f, 1.0f));
    uint32_t b = bp_g2_canal(bp_clampf(f0 * t->a->b + f1 * t->b->b + f2 * t->c->b, 0.0f, 1.0f));
    *px = (orden << 33) | ((uint64_t)r << 22) | ((uint64_t)g << 11) | b;
    return true;
}

/* Mismo test y mismo color que bp_g2_px1; escritura simple. */
static inline bool bp_g4_px1(const bp_mesh_vert *a, const bp_mesh_vert *b, const bp_mesh_vert *c, int64_t X,
                             int64_t Y, uint64_t *px, uint64_t orden) {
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
    if ((*px >> 33) > orden) return true;
    float inv = 1.0f / (float)area;
    float f0 = (float)e0 * inv, f1 = (float)e1 * inv, f2 = 1.0f - f0 - f1;
    uint32_t r = bp_g2_canal(bp_clampf(f0 * a->r + f1 * b->r + f2 * c->r, 0.0f, 1.0f));
    uint32_t g = bp_g2_canal(bp_clampf(f0 * a->g + f1 * b->g + f2 * c->g, 0.0f, 1.0f));
    uint32_t bl = bp_g2_canal(bp_clampf(f0 * a->b + f1 * b->b + f2 * c->b, 0.0f, 1.0f));
    *px = (orden << 33) | ((uint64_t)r << 22) | ((uint64_t)g << 11) | bl;
    return true;
}

/* Un pixel (caja de un solo pixel): como el camino de un pixel de G3. */
static inline void bp_g4_uno(bp_g2_fus *f, bp_g4_loc *L, const bp_mesh_vert *v00, const bp_mesh_vert *v10,
                             const bp_mesh_vert *v01, const bp_mesh_vert *v11, uint64_t orden2, int px0, int py0) {
    uint8_t *v = L->vis + (size_t)(py0 - L->sy0) * (size_t)L->w + (size_t)px0;
    if (*v) return;
    uint64_t *p = f->px + (size_t)py0 * (size_t)f->w + (size_t)px0;
    if ((*p >> 33) > orden2) return; /* de un bloque especial posterior: ninguno gana (sin marcar) */
    int64_t X = (int64_t)px0 * 256 + 128, Y = (int64_t)py0 * 256 + 128;
    if (bp_g4_px1(v10, v11, v01, X, Y, p, orden2) || bp_g4_px1(v00, v10, v01, X, Y, p, orden2 - 1u))
        bp_g4_visto(L, v, px0, py0);
}

/* Filas [y0, y1] (dentro de la franja) de la caja [px0, px1]. */
static inline void bp_g4_rect(bp_g2_fus *f, bp_g4_loc *L, const bp_g2_tri *t2, const bp_g2_tri *t1,
                              uint64_t orden2, int px0, int px1, int y0, int y1) {
    const int w = f->w;
    for (int py = y0; py <= y1; py++) {
        int64_t Y = (int64_t)py * 256 + 128;
        uint64_t *p = f->px + (size_t)py * (size_t)w;
        uint8_t *vr = L->vis + (size_t)(py - L->sy0) * (size_t)w;
        for (int px = px0; px <= px1; px++) {
            if (vr[px]) continue;
            int64_t X = (int64_t)px * 256 + 128;
            if ((t2->ok && bp_g4_px(t2, X, Y, p + px, orden2)) || (t1->ok && bp_g4_px(t1, X, Y, p + px, orden2 - 1u)))
                bp_g4_visto(L, vr + px, px, py);
        }
    }
}

/* Un cuadrilatero en la franja de L, con las mismas decisiones que bp_g2_cuadro_max (caja entera). */
static void bp_g4_cuadro(bp_g2_fus *f, bp_g4_loc *L, const bp_mesh_vert *v00, const bp_mesh_vert *v10,
                         const bp_mesh_vert *v01, const bp_mesh_vert *v11, uint64_t orden2) {
    int q[4];
    int k = bp_g2_caja(v00, v10, v01, v11, 0, f->w - 1, 0, f->h - 1, false, q);
    if (k == 0) return;
    if (k < 0) { /* no puede pasar en un bloque no especial */
        atomic_store_explicit(&f->error, 1, memory_order_relaxed);
        return;
    }
    const int px0 = q[0], px1 = q[1], py0 = q[2], py1 = q[3];
    if (py1 < L->sy0 || py0 > L->sy1) return;
    if (px0 == px1 && py0 == py1) {
        bp_g4_uno(f, L, v00, v10, v01, v11, orden2, px0, py0);
        return;
    }
    if (bp_g4_llenas(L, px0, px1, py0, py1)) {
        L->n_csalt++;
        return;
    }
    const int y0 = py0 > L->sy0 ? py0 : L->sy0, y1 = py1 < L->sy1 ? py1 : L->sy1;
    L->n_cuad++;
    bp_g2_tri t2, t1;
    if ((uint64_t)(px1 - px0 + 1) * (uint64_t)(py1 - py0 + 1) > (uint64_t)KRIPTA_G2_FUSION_GRANDE_PX) {
        /* G3 lo reparte en franjas de filas desde py0 (bp_g2_partir) y cada franja recorta su caja: se
         * reproducen esas franjas (el camino de un pixel puede salir en una franja de una fila). */
        int filas = (int)(BP_G2_FRANJA_PX / (unsigned)f->w);
        if (filas < 1) filas = 1;
        bool prep = false;
        int64_t ini = py0 + ((int64_t)(y0 - py0) / filas) * filas;
        for (int64_t fy = ini; fy <= y1; fy += filas) {
            int fy1 = (int)(fy + filas - 1 < py1 ? fy + filas - 1 : py1);
            int q2[4];
            if (bp_g2_caja(v00, v10, v01, v11, 0, f->w - 1, (int)fy, fy1, false, q2) <= 0) continue;
            if (q2[0] == q2[1] && q2[2] == q2[3]) {
                if (q2[2] >= y0 && q2[2] <= y1) bp_g4_uno(f, L, v00, v10, v01, v11, orden2, q2[0], q2[2]);
                continue;
            }
            if (!prep) {
                bp_g2_prep(&t2, v10, v11, v01);
                bp_g2_prep(&t1, v00, v10, v01);
                prep = true;
                if (!t1.ok && !t2.ok) return;
            }
            int a = q2[2] > y0 ? q2[2] : y0, e = q2[3] < y1 ? q2[3] : y1;
            if (a <= e) bp_g4_rect(f, L, &t2, &t1, orden2, q2[0], q2[1], a, e);
        }
        return;
    }
    bp_g2_prep(&t2, v10, v11, v01);
    bp_g2_prep(&t1, v00, v10, v01);
    if (!t1.ok && !t2.ok) return;
    bp_g4_rect(f, L, &t2, &t1, orden2, px0, px1, y0, y1);
}

/* Una franja: bloques del ultimo al primero. */
static void bp_g4_franja(bp_g2_fus *f, bp_g4_loc *L, int s) {
    const int w = f->w, h = f->h, vpr = f->vpr, nblk = f->g4_nblk;
    const size_t bpv = f->ctx->bytes_per_vert, rb = f->row_bytes;
    L->sy0 = s << KRIPTA_G4_OCLU_FRANJA_LOG2;
    L->sy1 = L->sy0 + BP_G4_F - 1 < h - 1 ? L->sy0 + BP_G4_F - 1 : h - 1;
    const int filas = L->sy1 - L->sy0 + 1;
    const int nty = (filas + BP_G4_T - 1) >> KRIPTA_G4_OCLU_TESELA_LOG2;
    memset(L->vis, 0, (size_t)filas * (size_t)w);
    for (int ty = 0; ty < nty; ty++) {
        int y0 = ty << KRIPTA_G4_OCLU_TESELA_LOG2, y1 = y0 + BP_G4_T < filas ? y0 + BP_G4_T : filas;
        for (int tx = 0; tx < L->ntx; tx++) {
            int x0 = tx << KRIPTA_G4_OCLU_TESELA_LOG2, x1 = x0 + BP_G4_T < w ? x0 + BP_G4_T : w;
            size_t i = (size_t)ty * (size_t)L->ntx + (size_t)tx;
            L->cnt[i] = 0;
            L->llena[i] = 0;
            L->area[i] = (uint32_t)(x1 - x0) * (uint32_t)(y1 - y0);
        }
    }
    L->nte = nty * L->ntx;
    L->nfull = 0;
    for (int q = f->g4_nq - 1; q >= 0; q--) {
        bp_g2_trabajo *t = f->g4_idx[q];
        if (!t) continue; /* pintada en la fase 3 */
        const int k = q - t->q0;
        bp_g4_caja *cj = bp_g4_cajas(t);
        const bp_g4_caja *cf = cj + (size_t)t->nq * (size_t)nblk + (size_t)k;
        if (cf->y0 > L->sy1 || cf->y1 < L->sy0) continue;
        const uint8_t *fila0 = t->d.bytes + (size_t)k * rb;
        const bp_g4_caja *cb = cj + (size_t)k * (size_t)nblk;
        for (int b = nblk - 1; b >= 0; b--) {
            const bp_g4_caja *c = &cb[b];
            if (c->x0 > c->x1 || c->y0 > L->sy1 || c->y1 < L->sy0) continue;
            if (bp_g4_llenas(L, c->x0, c->x1, c->y0, c->y1)) {
                L->n_salt++;
                continue;
            }
            L->n_blq++;
            const int c0 = b * BP_G4_BLQ, c1 = c0 + BP_G4_BLQ < vpr - 1 ? c0 + BP_G4_BLQ : vpr - 1;
            L->lc.vpr = c1 - c0 + 1;
            L->lc.stm_data = fila0 + (size_t)c0 * bpv;
            bp_unpack_mesh_row(&L->lc, 0, L->r0);
            L->lc.stm_data = fila0 + rb + (size_t)c0 * bpv;
            bp_unpack_mesh_row(&L->lc, 0, L->r1);
            uint64_t o = 2u + 2u * ((uint64_t)q * (uint64_t)(vpr - 1) + (uint64_t)(c1 - 1));
            for (int cc = c1 - c0 - 1; cc >= 0; cc--, o -= 2u) {
                bp_g4_cuadro(f, L, &L->r0[cc], &L->r0[cc + 1], &L->r1[cc], &L->r1[cc + 1], o);
            }
            if (L->nfull == L->nte) return; /* franja cubierta: lo que queda no se ve */
        }
    }
}

/* Fase 5 (pool): franjas por un contador atomico. */
static void bp_g4_fase5(bp_g2_fus *f) {
    const int w = f->w;
    bp_g4_loc *L = (bp_g4_loc *)malloc(sizeof(bp_g4_loc));
    if (!L) {
        atomic_store_explicit(&f->error, 1, memory_order_relaxed);
        return;
    }
    memset(L, 0, offsetof(bp_g4_loc, lc));
    L->w = w;
    L->ntx = (w + BP_G4_T - 1) >> KRIPTA_G4_OCLU_TESELA_LOG2;
    const size_t nt = (size_t)(BP_G4_F / BP_G4_T) * (size_t)L->ntx;
    L->vis = (uint8_t *)malloc((size_t)BP_G4_F * (size_t)w);
    L->cnt = (uint32_t *)malloc(nt * sizeof(uint32_t));
    L->area = (uint32_t *)malloc(nt * sizeof(uint32_t));
    L->llena = (uint8_t *)malloc(nt);
    L->r0 = (bp_mesh_vert *)malloc(2u * (BP_G4_BLQ + 1u) * sizeof(bp_mesh_vert));
    L->r1 = L->r0 ? L->r0 + BP_G4_BLQ + 1 : NULL;
    L->lc = *f->ctx;
    L->n_blq = L->n_salt = L->n_cuad = L->n_csalt = 0;
    if (!L->vis || !L->cnt || !L->area || !L->llena || !L->r0) {
        atomic_store_explicit(&f->error, 1, memory_order_relaxed);
    } else {
        const int ns = (f->h + BP_G4_F - 1) >> KRIPTA_G4_OCLU_FRANJA_LOG2;
        for (int s; (s = atomic_fetch_add_explicit(&f->g4_sig, 1, memory_order_relaxed)) < ns;) {
            if (atomic_load_explicit(&f->error, memory_order_relaxed)) break;
            bp_g4_franja(f, L, s);
        }
    }
    free(L->vis);
    free(L->cnt);
    free(L->area);
    free(L->llena);
    free(L->r0);
    free(L);
}


/* Tras drenar la fase 3: indice fila -> trabajo y fase 5. Devuelve 0, o -1 (caida serie). */
static int bp_g4_cerrar(bp_g2_fus *f) {
    const int nq = f->q_sig;
    if (nq <= 0) return 0;
    f->g4_idx = (bp_g2_trabajo **)calloc((size_t)nq, sizeof(bp_g2_trabajo *));
    if (!f->g4_idx) return -1;
    int64_t total = atomic_load(&f->g4_q3); /* filas ya pintadas en la fase 3 (tope de memoria) */
    for (bp_g2_trabajo *t = f->g4_hechos; t; t = t->sig) {
        if (t->q0 < 0 || t->q0 + t->nq > nq) return -1;
        for (int q = t->q0; q < t->q0 + t->nq; q++) {
            if (f->g4_idx[q]) return -1;
            f->g4_idx[q] = t;
        }
        total += t->nq;
    }
    if (total != nq) return -1; /* no deberia pasar: cada fila de cuadrilateros, en un solo trabajo */
    f->g4_nq = nq;
    atomic_store(&f->g4_sig, 0);
    bp_g2_pool_fase(f->pool, f->ctx, 5, f->n_bg, f->nt, true);
    return atomic_load_explicit(&f->error, memory_order_relaxed) ? -1 : 0;
}

#endif /* KRIPTA_G4_OCLU_INC */
