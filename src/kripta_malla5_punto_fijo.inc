/* SPDX-License-Identifier: AGPL-3.0-only */
/* Contribución de optimización (G2_FIJO): Kripta Studios, 2026-12-19.
 * Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * Idea estudiada en Galgo 0.1.0 (MIT): coordenadas en punto fijo de 8 bits y color de Gouraud en
 * RGB8 con un camino entero por cuadrilátero. No se copia código.
 *
 * Ráster de un cuadrilátero de la malla tipo 5 (los dos triángulos de K0, v00-v10-v01 y
 * v10-v11-v01, con el segundo por encima del primero), con la cobertura en aritmética entera exacta:
 *   - vértices en 1/256 de píxel (redondeo al más cercano), funciones de arista en int64;
 *   - un centro de píxel cuenta si las tres funciones son >= 0 (el borde cuenta; K0 usa un margen
 *     de -1e-4 en float): solo cambian los píxeles cuyo centro cae a menos de 1/512 px de una arista.
 * El color es el de K0: interpolado en float con los pesos baricéntricos y escrito como bp_sh5_write_px.
 * Las filas extremas se ajustan a las de K0 cuando hace falta, para que el resultado no dependa del número
 * de hilos (bp_g2_caja). Si algún vértice está a 2^21 px o más, o no es finito, el cuadrilátero va por el
 * camino de K0 (bp_g2_cuadro devuelve false). Solo se incluye desde bp_mesh_pat.c. */
#ifndef KRIPTA_G2_FIJO_INC
#define KRIPTA_G2_FIJO_INC

#define BP_G2_LIM 2097152.0f /* 2^21 px: |coordenada fija| < 2^29 */

/* Se llama al final del desempaquetado de cada vertice (dx, dy, r, g, b ya escritos). */
static inline void bp_g2_fijar(bp_mesh_vert *v) {
    if (fabsf(v->dx) < BP_G2_LIM && fabsf(v->dy) < BP_G2_LIM) {
        v->fx = (int32_t)lrintf(v->dx * 256.0f);
        v->fy = (int32_t)lrintf(v->dy * 256.0f);
        v->c8[3] = 0u;
    } else {
        v->fx = 0;
        v->fy = 0;
        v->c8[3] = 1u; /* fuera de rango o NaN: camino de K0 */
    }
}

typedef struct bp_g2_tri {
    int64_t A0, B0, C0, A1, B1, C1, A2, B2, C2;
    float inv;
    const bp_mesh_vert *a, *b, *c;
    int ok;
} bp_g2_tri;

static inline void bp_g2_prep(bp_g2_tri *t, const bp_mesh_vert *a, const bp_mesh_vert *b,
                              const bp_mesh_vert *c) {
    int64_t area = (int64_t)(b->fx - a->fx) * (int64_t)(c->fy - a->fy) -
                   (int64_t)(b->fy - a->fy) * (int64_t)(c->fx - a->fx);
    if (area == 0) {
#if defined(BP_X86_ELEGIR)
        *t = (bp_g2_tri){.ok = 0}; /* GCC no ve en las variantes que sin ok no se mira lo demás, y avisa */
#else
        t->ok = 0;
#endif
        return;
    }
    if (area < 0) {
        const bp_mesh_vert *s = b;
        b = c;
        c = s;
        area = -area;
    }
    t->ok = 1;
    t->a = a;
    t->b = b;
    t->c = c;
    t->inv = 1.0f / (float)area;
    /* e0 = area(b, c, p) (peso de a), e1 = area(c, a, p), e2 = area(a, b, p) */
    t->A0 = -(int64_t)(c->fy - b->fy);
    t->B0 = (int64_t)(c->fx - b->fx);
    t->C0 = -(t->A0 * b->fx + t->B0 * b->fy);
    t->A1 = -(int64_t)(a->fy - c->fy);
    t->B1 = (int64_t)(a->fx - c->fx);
    t->C1 = -(t->A1 * c->fx + t->B1 * c->fy);
    t->A2 = -(int64_t)(b->fy - a->fy);
    t->B2 = (int64_t)(b->fx - a->fx);
    t->C2 = -(t->A2 * a->fx + t->B2 * a->fy);
}

/* Prueba el centro (X, Y) (en 1/256 px) y, si esta dentro, escribe el pixel. */
static inline bool bp_g2_px(const bp_g2_tri *t, int64_t X, int64_t Y,
                            float * restrict out_f, uint8_t * restrict out_u8, size_t px_idx) {
    int64_t e0 = t->A0 * X + t->B0 * Y + t->C0;
    int64_t e1 = t->A1 * X + t->B1 * Y + t->C1;
    int64_t e2 = t->A2 * X + t->B2 * Y + t->C2;
    if ((e0 | e1 | e2) < 0) return false;
    float f0 = BP_FIJOF((float)e0 * t->inv), f1 = BP_FIJOF((float)e1 * t->inv), f2 = BP_RESTOF(f0, f1);
    float r = bp_clampf(BP_SP3F(f0, t->a->r, f1, t->b->r, f2, t->c->r), 0.0f, 1.0f);
    float g = bp_clampf(BP_SP3F(f0, t->a->g, f1, t->b->g, f2, t->c->g), 0.0f, 1.0f);
    float b = bp_clampf(BP_SP3F(f0, t->a->b, f1, t->b->b, f2, t->c->b), 0.0f, 1.0f);
    if (out_f) { /* mismas escrituras que bp_sh5_write_px de K0 */
        float *p = out_f + px_idx * 4u;
        p[0] = r; p[1] = g; p[2] = b; p[3] = 1.0f;
    } else {
        uint8_t *p = out_u8 + px_idx * 4u;
        p[0] = (uint8_t)(r * 255.0f + 0.5f);
        p[1] = (uint8_t)(g * 255.0f + 0.5f);
        p[2] = (uint8_t)(b * 255.0f + 0.5f);
        p[3] = 255u;
    }
    return true;
}

/* Caja de pixeles del cuadrilatero dentro de [x_lo, x_hi] x [y_lo, y_hi] (centros px*256+128 dentro
 * de la caja de los vertices fijos). La primera y la ultima fila se recortan a las de la caja en float de K0
 * cuando el centro cae a menos de 2/256 px del borde: el redondeo a 1/256 px puede meter un centro que K0 deja
 * fuera (margen 0,0005 px), y la vía serie descarta filas y bloques con la caja en float por banda; sin el
 * recorte, ese centro se pintaria o no segun donde caigan las bandas, es decir, segun el numero de hilos. De las
 * columnas, igual, la que se queda sola: es la que descarta la serie de cuatro en cuatro o de ocho en ocho. Lejos
 * del borde las dos cajas coinciden, asi que el float solo se calcula en esos casos raros.
 * Devuelve 1 (caja en q[4] = px0, px1, py0, py1), 0 (nada que pintar) o -1 (fuera del rango fijo y
 * quiza dentro de la superficie: camino de K0). */
static inline int bp_g2_caja(const bp_mesh_vert *v00, const bp_mesh_vert *v10, const bp_mesh_vert *v01,
                             const bp_mesh_vert *v11, int x_lo, int x_hi, int y_lo, int y_hi,
                             int q[4]) {
    if (v00->c8[3] | v10->c8[3] | v01->c8[3] | v11->c8[3]) {
        /* Fuera de rango: si todo es finito y la caja queda fuera (mismo descarte que K0), nada. */
        float qxmin = fminf(fminf(v00->dx, v10->dx), fminf(v01->dx, v11->dx));
        float qxmax = fmaxf(fmaxf(v00->dx, v10->dx), fmaxf(v01->dx, v11->dx));
        float qymin = fminf(fminf(v00->dy, v10->dy), fminf(v01->dy, v11->dy));
        float qymax = fmaxf(fmaxf(v00->dy, v10->dy), fmaxf(v01->dy, v11->dy));
        if (isfinite(qxmin) && isfinite(qxmax) && isfinite(qymin) && isfinite(qymax) &&
            (qymax < (float)y_lo + 0.499f || qymin > (float)y_hi + 1.0f - 0.499f ||
             qxmax < (float)x_lo + 0.499f || qxmin > (float)x_hi + 1.0f - 0.499f))
            return 0;
        return -1;
    }
    int32_t a, b;
    a = v00->fx < v10->fx ? v00->fx : v10->fx;
    b = v01->fx < v11->fx ? v01->fx : v11->fx;
    int32_t xmin = a < b ? a : b;
    a = v00->fx > v10->fx ? v00->fx : v10->fx;
    b = v01->fx > v11->fx ? v01->fx : v11->fx;
    int32_t xmax = a > b ? a : b;
    a = v00->fy < v10->fy ? v00->fy : v10->fy;
    b = v01->fy < v11->fy ? v01->fy : v11->fy;
    int32_t ymin = a < b ? a : b;
    a = v00->fy > v10->fy ? v00->fy : v10->fy;
    b = v01->fy > v11->fy ? v01->fy : v11->fy;
    int32_t ymax = a > b ? a : b;
    /* centros px*256+128 dentro de [min, max]: px en [ceil((min-128)/256), floor((max-128)/256)] */
    int px0 = (int)(((int64_t)xmin + 127) >> 8), px1 = (int)(((int64_t)xmax - 128) >> 8);
    int py0 = (int)(((int64_t)ymin + 127) >> 8), py1 = (int)(((int64_t)ymax - 128) >> 8);
    if (px0 < x_lo) px0 = x_lo;
    if (px1 > x_hi) px1 = x_hi;
    if (py0 < y_lo) py0 = y_lo;
    if (py1 > y_hi) py1 = y_hi;
    if (px0 > px1 || py0 > py1) return 0;
    if ((int64_t)py0 * 256 + 128 - ymin <= 2) { /* misma fila de inicio que K0 */
        float qymin = fminf(fminf(v00->dy, v10->dy), fminf(v01->dy, v11->dy));
        float c = qymin > (float)y_lo - 1.0f ? qymin : (float)y_lo - 1.0f;
        int k = (int)floorf(c - 0.5005f) + 1;
        if (py0 < k) py0 = k;
    }
    if ((int64_t)ymax - ((int64_t)py1 * 256 + 128) <= 2) { /* misma fila final que K0 */
        float qymax = fmaxf(fmaxf(v00->dy, v10->dy), fmaxf(v01->dy, v11->dy));
        float c = qymax < (float)y_hi + 2.0f ? qymax : (float)y_hi + 2.0f;
        int k = (int)floorf(c - 0.4995f);
        if (py1 > k) py1 = k;
    }
    if (py0 > py1) return 0;
    if (px0 == px1 && ((int64_t)px0 * 256 + 128 - xmin <= 2 || (int64_t)xmax - ((int64_t)px1 * 256 + 128) <= 2)) {
        float qxmin = fminf(fminf(v00->dx, v10->dx), fminf(v01->dx, v11->dx));
        float qxmax = fmaxf(fmaxf(v00->dx, v10->dx), fmaxf(v01->dx, v11->dx));
        if (qxmax < 0.499f || qxmin > (float)x_hi + 1.0f - 0.499f || floorf(qxmin - 0.5005f) + 1.0f > floorf(qxmax - 0.4995f)) return 0;
    }
    q[0] = px0;
    q[1] = px1;
    q[2] = py0;
    q[3] = py1;
    return 1;
}

/* Mismo contrato que bp_quad_raster_band de K0 (banda [band_y0, band_y1), filas de salida desde
 * out_y_base). Devuelve false sin escribir nada si el cuadrilatero debe ir por el camino de K0. */
static inline bool bp_g2_cuadro(const bp_mesh_vert * restrict v00, const bp_mesh_vert * restrict v10,
                                const bp_mesh_vert * restrict v01, const bp_mesh_vert * restrict v11,
                                int w, int band_y0, int band_y1, int out_y_base,
                                float * restrict out_rgba, uint8_t * restrict out_rgba8) {
    int q[4];
    int k = bp_g2_caja(v00, v10, v01, v11, 0, w - 1, band_y0, band_y1 - 1, q);
    if (k < 0) return false;
    if (k == 0) return true;
    const int px0 = q[0], px1 = q[1], py0 = q[2], py1 = q[3];
    bp_g2_tri t2, t1;
    bp_g2_prep(&t2, v10, v11, v01);
    if (px0 == px1 && py0 == py1) {
        int64_t X = (int64_t)px0 * 256 + 128, Y = (int64_t)py0 * 256 + 128;
        size_t idx = (size_t)(py0 - out_y_base) * (size_t)w + (size_t)px0;
        if (t2.ok && bp_g2_px(&t2, X, Y, out_rgba, out_rgba8, idx)) return true;
        bp_g2_prep(&t1, v00, v10, v01);
        if (t1.ok) bp_g2_px(&t1, X, Y, out_rgba, out_rgba8, idx);
        return true;
    }
    bp_g2_prep(&t1, v00, v10, v01);
    if (!t1.ok && !t2.ok) return true;
    for (int py = py0; py <= py1; py++) {
        int64_t Y = (int64_t)py * 256 + 128;
        size_t idx = (size_t)(py - out_y_base) * (size_t)w + (size_t)px0;
        for (int px = px0; px <= px1; px++, idx++) {
            int64_t X = (int64_t)px * 256 + 128;
            if (t2.ok && bp_g2_px(&t2, X, Y, out_rgba, out_rgba8, idx)) continue;
            if (t1.ok) bp_g2_px(&t1, X, Y, out_rgba, out_rgba8, idx);
        }
    }
    return true;
}

#endif /* KRIPTA_G2_FIJO_INC */
