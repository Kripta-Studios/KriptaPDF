/* SPDX-License-Identifier: AGPL-3.0-only */
/* Contribucion de optimizacion (G2_FUSION, -DKRIPTA_G2_FUSION sobre G2_FIJO y K31): Kripta Studios,
 * 2026-12-19 (contra_galgo_g1, encargos 2 y 3). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * Ideas estudiadas en Galgo 0.1.0 (MIT): pintar la malla segun se descomprime y resolver el orden
 * con un maximo atomico por pixel (orden en los bits altos, color en los bajos). No se copia codigo.
 *
 * Malla tipo 5 por la via paralela de bp_par_flate (work_steal), superficie directa:
 *   - on_chunk (hilos de inflado, en paralelo y en cualquier orden): las filas enteras del tramo se
 *     copian a un trabajo y se encolan; los hilos del pool del raster (fase 3) los pintan en cuanto
 *     llegan, en paralelo con el inflado y sin bins ni barreras por tramo, con el raster entero de
 *     G2_FIJO sobre un bufer de uint64 por pixel mediante max atomico de (orden << 33) | color, con
 *     el color en 3 x 11 bits (ver bp_g2_canal: los 8 bits exactos de K0 y 3 bits de fraccion).
 *     orden = 1 + 2*(q*(vpr-1)+c) + t (t = 1 para el segundo triangulo) es el orden del pintor de K0:
 *     el maximo es el ultimo que escribiria K0, sea cual sea el orden de los hilos (determinista).
 *     (Pintar dentro de on_chunk alarga cada ola y la barrera de fin de ola espera al tramo mas lento:
 *     en el PC con 10 nucleos era mas lento que G2_FIJO; con la cola es mas rapido.)
 *   - on_wave (coordinador): sella los tramos como K31 (orden y continuidad) y encola tambien las
 *     costuras (cuadrilateros con filas en dos tramos u olas), copiadas de los tramos y de la cola
 *     de bytes que se guarda entre olas.
 *   - los trabajos se trocean en ~KRIPTA_G2_FUSION_TRABAJO_KIB (un tramo grande lo pintan varios hilos);
 *   - la cola se limita a KRIPTA_G2_FUSION_COLA_MIB: si se llena, on_chunk espera (el pool siempre
 *     avanza; sin hilos de pool la fusion no arranca).
 *   - al final: se drenan los trabajos y una fase 4 vuelca el bufer a la superficie (solo los pixeles
 *     tocados).
 * Si bp_par_flate falla, no se ha tocado la superficie: se descarta el bufer y sigue la caida serie de
 * K0. Cambia pixeles (la cobertura de G2_FIJO y el color a 1/8 de nivel antes de componer). Solo desde
 * bp_mesh_pat.c. Orden de 31 bits: si una malla tiene mas de 2^30 triangulos se cae a la via serie.
 *
 * G3 (encargo 3; ninguna macro nueva obligatoria, todo generico):
 *   - un cuadrilatero finito fuera del rango fijo (|d| >= 2^21 px) cuya caja toca la superficie ya no
 *     aborta la fusion (G2 la abortaba y la malla entera se repintaba por la via serie de K0: +70 ms en
 *     una malla fuera de la pagina): se pinta con la prueba en float de K0 (bp_g2_tri_k0_max), tras una
 *     prueba exacta de separacion en double. Con NaN o infinito se cae a la via serie, como en G2;
 *   - descarte perezoso por bloques de BP_G2_BLQ cuadrilateros con su caja envolvente (bp_g2_bloque_fuera),
 *     que solo se evalua despues de un bloque que no ha pintado nada: una malla en la pagina no lo paga;
 *   - los cuadrilateros de mas de KRIPTA_G2_FUSION_GRANDE_PX pixeles de caja (y los de fuera del rango
 *     fijo) se reparten por franjas de filas entre los hilos del pool (bp_g2_partir): G2 los pintaba
 *     enteros en el hilo de su trabajo;
 *   - color en 3 x 11 bits con los 8 bits de K0 exactos (G2: 3 x 10 bits con doble redondeo);
 *   - antes de interpolar el color se mira si el pixel ya es de un triangulo posterior (no se calcula ni
 *     se intenta el maximo atomico de un triangulo que pierde); camino de un solo centro de pixel sin
 *     coeficientes ni division salvo si acierta (bp_g2_px1); trabajos de 512 KiB (G2: 256);
 *   - KRIPTA_G2_FUSION_LDUMAX (opcional, solo arm64 con Clang): maximo atomico de una instruccion
 *     (__atomic_fetch_max: LDUMAX de LSE) en lugar del bucle de comparar e intercambiar.
 *
 * G4 (encargo 4, -DKRIPTA_G4_OCLU, opcional): los trabajos de filas no se pintan en la fase 3; se guardan con
 * las cajas de sus bloques y una fase 5 los recorre de atras hacia delante con oclusion por teselas
 * (kripta_g4_oclu.inc). Misma salida bit a bit. Sin la macro, este fichero es el de G3. */
#ifndef KRIPTA_G2_FUSION_INC
#define KRIPTA_G2_FUSION_INC
#if !defined(KRIPTA_G2_FIJO) || !defined(KRIPTA_K31)
#error "KRIPTA_G2_FUSION requiere KRIPTA_G2_FIJO y KRIPTA_K31"
#endif

#ifndef KRIPTA_G2_FUSION_MAX_PX
#define KRIPTA_G2_FUSION_MAX_PX (16u * 1024u * 1024u) /* bufer de 8 B/pixel: 128 MiB como maximo */
#endif
#ifndef KRIPTA_G2_FUSION_COLA_MIB
#define KRIPTA_G2_FUSION_COLA_MIB 64u /* bytes copiados pendientes como maximo */
#endif
#ifndef KRIPTA_G2_FUSION_TRABAJO_KIB
#define KRIPTA_G2_FUSION_TRABAJO_KIB 512u /* bytes por trabajo (aprox.): reparte el raster entre hilos (G3: 512; G2: 256) */
#endif
#define BP_G2_ORDEN_MAX ((1ull << 31) - 1ull) /* G3: 31 bits de orden y 33 de color (G2: 34 y 30) */
#define BP_G2_BLQ 64 /* cuadrilateros por bloque del descarte por caja (G3) */

typedef struct bp_g2_trabajo {
    struct bp_g2_trabajo *sig;
    size_t nb;       /* bytes del trabajo (para el limite de la cola) */
    int q0;          /* primer cuadrilatero (fila de malla) */
    int nq;          /* filas de cuadrilateros; los bytes son nq + 1 filas desde q0 */
    int tipo;        /* G3: 0 = filas de la malla; 1 = franja de un cuadrilatero grande (entero);
                      * 2 = franja de un cuadrilatero fuera del rango fijo (float de K0) */
    int y0, y1;      /* G3 (tipos 1 y 2): filas de pixeles [y0, y1] */
    uint64_t orden2; /* G3 (tipos 1 y 2): orden del segundo triangulo */
    union {
        bp_mesh_vert v[4]; /* G3 (tipos 1 y 2): v00, v10, v01, v11 */
        uint8_t bytes[1];  /* tipo 0: (nq + 1) * row_bytes (el trabajo se reserva con ese tamano) */
    } d;
} bp_g2_trabajo;

#ifndef KRIPTA_G2_FUSION_GRANDE_PX
#define KRIPTA_G2_FUSION_GRANDE_PX 32768u /* G3: caja de mas pixeles: el cuadrilatero se reparte por franjas */
#endif
#define BP_G2_FRANJA_PX 16384u /* G3: pixeles de caja por franja (aprox.) */

typedef struct bp_g2_fus {
    uint64_t *px;            /* w * h, 0 = sin tocar */
    int w, h, vpr;
    size_t row_bytes;
    const bp_sh5_ctx *ctx;
    bp_sh5_pool *pool;
    int n_bg, nt;
    /* cola de trabajos de costura */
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
#ifdef KRIPTA_G4_OCLU
    int g4;                  /* G4: oclusion inversa activa */
    int g4_nblk;             /* bloques de BP_G4_BLQ cuadrilateros por fila */
    int g4_nq;               /* cuadrilateros (filas) en g4_idx */
    bp_g2_trabajo *g4_hechos; /* trabajos de filas guardados (bajo mu) */
    bp_g2_trabajo **g4_idx;  /* fila de cuadrilateros -> trabajo (NULL: pintada en la fase 3) */
    atomic_size_t g4_bytes;  /* bytes guardados */
    atomic_int g4_q3;        /* filas pintadas en la fase 3 (tope de memoria) */
    atomic_int g4_sig;       /* siguiente franja de la fase 5 */
#endif /* KRIPTA_G4_OCLU */
} bp_g2_fus;

static void bp_g2_encolar(bp_g2_fus *f, bp_g2_trabajo *t, bool esperar);

/* Filas de cuadrilateros por trabajo: un tramo grande (o un flujo inflado de una vez) se trocea para
 * que lo pinten varios hilos; sin trocear, un tramo de todo el flujo lo pinta un solo hilo. */
static inline int bp_g2_trozo(const bp_g2_fus *f) {
    size_t q = ((size_t)KRIPTA_G2_FUSION_TRABAJO_KIB << 10) / f->row_bytes;
    return q < 1u ? 1 : (q > 1048576u ? 1048576 : (int)q);
}

/* G3: canal de color en 11 bits: u = floor(v*2040) = floor(8*v*255), los octavos de nivel truncados.
 * El byte que escribe la conversion final de K0 (bp_render: (uint8)(clamp(v)*255+0,5)) sale exacto de u:
 * floor(v*255 + 0,5) = (u + 4) >> 3, porque sumar la fraccion de 8*v*255 a un entero no cruza un
 * multiplo de 8 (salvo empates del redondeo float en x + 0,5, de medida nula). Al volcar se escribe el
 * centro del octavo, (u + 0,5)/2040, que la conversion final lleva al mismo byte (margen 1/16 de nivel) y
 * que para componer encima tiene un error <= 1/16 de nivel (G2: <= 1/8). Con salida RGBA8, (u+4) >> 3.
 * G2 guardaba round(v*1023): el doble redondeo 1023 -> 255 cambiaba +-1 los pixeles que no se componen
 * despues, y un degradado casi plano que K0 no deja de un solo color podia quedar de un solo color.
 * Mismo coste que G2: una multiplicacion y una conversion por canal. */
static inline uint32_t bp_g2_canal(float v) {
    /* v ya pinzado a [0, 1]: trunca = suelo, 0..2040. La mascara solo protege el orden si v fuese NaN. */
    return (uint32_t)(v * 2040.0f) & 2047u;
}

static inline float bp_g2_canal_f(uint32_t u) {
    float v = ((float)u + 0.5f) * (1.0f / 2040.0f);
    return v > 1.0f ? 1.0f : v;
}

static inline uint8_t bp_g2_canal_8(uint32_t u) {
    return (uint8_t)((u + 4u) >> 3);
}

#if defined(KRIPTA_G2_FUSION_LDUMAX) && KRIPTA_G2_FUSION_LDUMAX && defined(__aarch64__) && \
    defined(__has_builtin)
#if __has_builtin(__atomic_fetch_max)
#define BP_G2_LDUMAX 1
#endif
#endif
static inline void bp_g2_max(uint64_t *p, uint64_t v) {
#ifdef BP_G2_LDUMAX
    /* G3 (opcional): maximo atomico sin signo de una instruccion (LDUMAX con LSE); mismo resultado. */
    (void)__atomic_fetch_max(p, v, __ATOMIC_RELAXED);
    return;
#endif
    uint64_t o = __atomic_load_n(p, __ATOMIC_RELAXED);
    while (o < v && !__atomic_compare_exchange_n(p, &o, v, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
    }
}

/* Mismo test entero que bp_g2_px. */
static inline bool bp_g2_px_max(const bp_g2_tri *t, int64_t X, int64_t Y, uint64_t *px, uint64_t orden) {
    int64_t e0 = t->A0 * X + t->B0 * Y + t->C0;
    int64_t e1 = t->A1 * X + t->B1 * Y + t->C1;
    int64_t e2 = t->A2 * X + t->B2 * Y + t->C2;
    if ((e0 | e1 | e2) < 0) return false;
    /* G3: si el pixel ya es de un triangulo posterior, este pierde: ni color ni maximo atomico. */
    if ((__atomic_load_n(px, __ATOMIC_RELAXED) >> 33) > orden) return true;
    float f0 = (float)e0 * t->inv, f1 = (float)e1 * t->inv, f2 = 1.0f - f0 - f1;
    uint32_t r = bp_g2_canal(bp_clampf(f0 * t->a->r + f1 * t->b->r + f2 * t->c->r, 0.0f, 1.0f));
    uint32_t g = bp_g2_canal(bp_clampf(f0 * t->a->g + f1 * t->b->g + f2 * t->c->g, 0.0f, 1.0f));
    uint32_t b = bp_g2_canal(bp_clampf(f0 * t->a->b + f1 * t->b->b + f2 * t->c->b, 0.0f, 1.0f));
    bp_g2_max(px, (orden << 33) | ((uint64_t)r << 22) | ((uint64_t)g << 11) | b);
    return true;
}

/* G3: un solo centro de pixel (X, Y): las mismas funciones de arista enteras que bp_g2_prep + bp_g2_px_max
 * (e0 = A0*X + B0*Y + C0 = (c-b) x (P-b), etc.: mismos enteros, misma cobertura), pero sin los
 * coeficientes C ni la division salvo si el centro esta dentro. Es el caso comun de una malla densa
 * (cuadrilateros de menos de un pixel). El color es la misma formula; con -ffast-math el compilador puede
 * reordenarla de otra forma aqui que en bp_g2_px_max (en el PC, 332 pixeles de Malla a +-1 octavo de
 * nivel frente a la version anterior); sigue siendo determinista. */
static inline bool bp_g2_px1(const bp_mesh_vert *a, const bp_mesh_vert *b, const bp_mesh_vert *c, int64_t X,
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
    float inv = 1.0f / (float)area;
    float f0 = (float)e0 * inv, f1 = (float)e1 * inv, f2 = 1.0f - f0 - f1;
    uint32_t r = bp_g2_canal(bp_clampf(f0 * a->r + f1 * b->r + f2 * c->r, 0.0f, 1.0f));
    uint32_t g = bp_g2_canal(bp_clampf(f0 * a->g + f1 * b->g + f2 * c->g, 0.0f, 1.0f));
    uint32_t bl = bp_g2_canal(bp_clampf(f0 * a->b + f1 * b->b + f2 * c->b, 0.0f, 1.0f));
    bp_g2_max(px, (orden << 33) | ((uint64_t)r << 22) | ((uint64_t)g << 11) | bl);
    return true;
}

/* G3: triangulo finito con algun vertice fuera del rango fijo (|d| >= 2^21 px) cuya caja toca la
 * superficie. G2 abortaba la fusion entera (y se repintaba por la via serie de K0); ahora se pinta aqui
 * con la misma prueba en float de K0 (centro de pixel, margen -1e-4, color baricentrico pinzado) sobre
 * el bufer de maximos, con su orden. Antes, una prueba exacta en double: si el rectangulo de la
 * superficie ampliado 2 px queda entero al otro lado de una arista, el triangulo no toca ningun centro
 * (a mas de 2,5 px) y se salta sin recorrer su caja. Es determinista (no depende de hilos ni bandas). */
static void bp_g2_tri_k0_max(const bp_mesh_vert *pa, const bp_mesh_vert *pb, const bp_mesh_vert *pc,
                             bp_g2_fus *f, uint64_t orden, int ylo, int yhi) {
    float area2 = (pb->dx - pa->dx) * (pc->dy - pa->dy) - (pb->dy - pa->dy) * (pc->dx - pa->dx);
    if (fabsf(area2) < 1e-8f) return;
    if (area2 < 0.0f) {
        const bp_mesh_vert *s = pb;
        pb = pc;
        pc = s;
        area2 = -area2;
    }
    const bp_mesh_vert a = *pa, b = *pb, c = *pc;
    const int w = f->w, h = f->h;
    const float fw = (float)w, fh = (float)h;
    float fxmin = fminf(a.dx, fminf(b.dx, c.dx)), fxmax = fmaxf(a.dx, fmaxf(b.dx, c.dx));
    float fymin = fminf(a.dy, fminf(b.dy, c.dy)), fymax = fmaxf(a.dy, fmaxf(b.dy, c.dy));
    if (fxmax < 0.499f || fxmin > fw - 0.499f || fymax < 0.499f || fymin > fh - 0.499f) return;
    {
        const double P[3][2] = {{a.dx, a.dy}, {b.dx, b.dy}, {c.dx, c.dy}};
        const double R[4][2] = {{-2.0, -2.0}, {(double)w + 2.0, -2.0}, {-2.0, (double)h + 2.0},
                                {(double)w + 2.0, (double)h + 2.0}};
        double A = (P[1][0] - P[0][0]) * (P[2][1] - P[0][1]) - (P[1][1] - P[0][1]) * (P[2][0] - P[0][0]);
        if (A > 0.0) {
            for (int i = 0; i < 3; i++) {
                const double *p0 = P[i], *p1 = P[(i + 1) % 3];
                int fuera = 0;
                for (int k = 0; k < 4; k++) {
                    double e = (p1[0] - p0[0]) * (R[k][1] - p0[1]) - (p1[1] - p0[1]) * (R[k][0] - p0[0]);
                    fuera += e < 0.0;
                }
                if (fuera == 4) return;
            }
        }
    }
    float cxmin = fxmin > -1.0f ? fxmin : -1.0f, cxmax = fxmax < fw + 1.0f ? fxmax : fw + 1.0f;
    float cymin = fymin > -1.0f ? fymin : -1.0f, cymax = fymax < fh + 1.0f ? fymax : fh + 1.0f;
    int ix0 = bp_fast_floorf(cxmin - 0.5005f) + 1, ix1 = bp_fast_floorf(cxmax - 0.4995f);
    int iy0 = bp_fast_floorf(cymin - 0.5005f) + 1, iy1 = bp_fast_floorf(cymax - 0.4995f);
    if (ix0 < 0) ix0 = 0;
    if (ix1 >= w) ix1 = w - 1;
    if (iy0 < ylo) iy0 = ylo; /* G3: franja [ylo, yhi] (0 <= ylo, yhi < h) */
    if (iy1 > yhi) iy1 = yhi;
    if (ix0 > ix1 || iy0 > iy1) return;
    const float a0_dx = -(c.dy - b.dy), a0_dy = (c.dx - b.dx);
    const float a1_dx = -(a.dy - c.dy), a1_dy = (a.dx - c.dx);
    const float a2_dx = -(b.dy - a.dy), a2_dy = (b.dx - a.dx);
    const float eps0 = -1e-4f * (fabsf(a0_dx) + fabsf(a0_dy));
    const float eps1 = -1e-4f * (fabsf(a1_dx) + fabsf(a1_dy));
    const float eps2 = -1e-4f * (fabsf(a2_dx) + fabsf(a2_dy));
    const float inv_area2 = 1.0f / area2;
    for (int py = iy0; py <= iy1; py++) {
        const float cy = (float)py + 0.5f;
        uint64_t *p = f->px + (size_t)py * (size_t)w;
        for (int px = ix0; px <= ix1; px++) {
            const float cx = (float)px + 0.5f;
            float e0 = a0_dy * (cy - b.dy) + a0_dx * (cx - b.dx);
            if (e0 < eps0) continue;
            float e1 = a1_dy * (cy - c.dy) + a1_dx * (cx - c.dx);
            if (e1 < eps1) continue;
            float e2 = a2_dy * (cy - a.dy) + a2_dx * (cx - a.dx);
            if (e2 < eps2) continue;
            float w0 = e0 * inv_area2, w1 = e1 * inv_area2;
            uint32_t r = bp_g2_canal(bp_clampf(c.r + w0 * (a.r - c.r) + w1 * (b.r - c.r), 0.0f, 1.0f));
            uint32_t g = bp_g2_canal(bp_clampf(c.g + w0 * (a.g - c.g) + w1 * (b.g - c.g), 0.0f, 1.0f));
            uint32_t bl = bp_g2_canal(bp_clampf(c.b + w0 * (a.b - c.b) + w1 * (b.b - c.b), 0.0f, 1.0f));
            bp_g2_max(p + px, (orden << 33) | ((uint64_t)r << 22) | ((uint64_t)g << 11) | bl);
        }
    }
}

/* Un cuadrilatero (dos triangulos de K0) sobre toda la superficie. orden2 = orden del segundo.
 * Devuelve 0 si su caja no tiene ningun centro de pixel de la superficie (no pinta nada). */
static void bp_g2_partir(bp_g2_fus *f, const bp_mesh_vert *v00, const bp_mesh_vert *v10, const bp_mesh_vert *v01,
                         const bp_mesh_vert *v11, uint64_t orden2, int tipo, int y0, int y1);

/* ylo..yhi: filas de pixeles a pintar (toda la superficie, o una franja de un trabajo de tipo 1 o 2).
 * partir: true desde las filas de la malla; los cuadrilateros grandes se reparten por franjas. */
static int bp_g2_cuadro_max_y(const bp_mesh_vert *v00, const bp_mesh_vert *v10, const bp_mesh_vert *v01,
                              const bp_mesh_vert *v11, bp_g2_fus *f, uint64_t orden2, int ylo, int yhi,
                              bool partir) {
    int q[4];
    int k = bp_g2_caja(v00, v10, v01, v11, 0, f->w - 1, ylo, yhi, false, q);
    if (k == 0) return 0;
    if (k < 0) {
        /* Fuera del rango fijo y quiza en la superficie. G3: si los cuatro vertices son finitos, los dos
         * triangulos se pintan con la prueba en float de K0 (bp_g2_tri_k0_max). Con NaN o infinito se
         * marca error y se cae a la via serie de K0, como en G2. */
        if (!(isfinite(v00->dx) && isfinite(v00->dy) && isfinite(v10->dx) && isfinite(v10->dy) &&
              isfinite(v01->dx) && isfinite(v01->dy) && isfinite(v11->dx) && isfinite(v11->dy))) {
            atomic_store_explicit(&f->error, 1, memory_order_relaxed);
            return 1;
        }
        if (partir) { /* casi siempre cubren toda la pagina: se reparten por franjas (tipo 2) */
            bp_g2_partir(f, v00, v10, v01, v11, orden2, 2, ylo, yhi);
            return 1;
        }
        bp_g2_tri_k0_max(v00, v10, v01, f, orden2 - 1u, ylo, yhi);
        bp_g2_tri_k0_max(v10, v11, v01, f, orden2, ylo, yhi);
        return 1;
    }
    const int w = f->w, px0 = q[0], px1 = q[1], py0 = q[2], py1 = q[3];
    bp_g2_tri t2, t1;
    if (px0 == px1 && py0 == py1) {
        uint64_t *p = f->px + (size_t)py0 * (size_t)w + (size_t)px0;
        /* Si el pixel ya es de un triangulo posterior, ninguno de los dos puede ganar. */
        if ((__atomic_load_n(p, __ATOMIC_RELAXED) >> 33) > orden2) return 1;
        int64_t X = (int64_t)px0 * 256 + 128, Y = (int64_t)py0 * 256 + 128;
        if (!bp_g2_px1(v10, v11, v01, X, Y, p, orden2)) bp_g2_px1(v00, v10, v01, X, Y, p, orden2 - 1u);
        return 1;
    }
    if (partir && (uint64_t)(px1 - px0 + 1) * (uint64_t)(py1 - py0 + 1) > (uint64_t)KRIPTA_G2_FUSION_GRANDE_PX) {
        /* G3: un cuadrilatero grande lo pintaba entero el hilo de su trabajo; se reparte por franjas de
         * filas entre los hilos del pool (tipo 1). Cada pixel se resuelve igual (maximo atomico). */
        bp_g2_partir(f, v00, v10, v01, v11, orden2, 1, py0, py1);
        return 1;
    }
    bp_g2_prep(&t2, v10, v11, v01);
    bp_g2_prep(&t1, v00, v10, v01);
    if (!t1.ok && !t2.ok) return 1;
    for (int py = py0; py <= py1; py++) {
        int64_t Y = (int64_t)py * 256 + 128;
        uint64_t *p = f->px + (size_t)py * (size_t)w + (size_t)px0;
        for (int px = px0; px <= px1; px++, p++) {
            int64_t X = (int64_t)px * 256 + 128;
            if (t2.ok && bp_g2_px_max(&t2, X, Y, p, orden2)) continue;
            if (t1.ok) bp_g2_px_max(&t1, X, Y, p, orden2 - 1u);
        }
    }
    return 1;
}

static inline int bp_g2_cuadro_max(const bp_mesh_vert *v00, const bp_mesh_vert *v10, const bp_mesh_vert *v01,
                                   const bp_mesh_vert *v11, bp_g2_fus *f, uint64_t orden2) {
    return bp_g2_cuadro_max_y(v00, v10, v01, v11, f, orden2, 0, f->h - 1, true);
}

/* G3: encola un cuadrilatero por franjas de ~BP_G2_FRANJA_PX pixeles (filas y0..y1). Solo desde la fase 3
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
    if (t->tipo == 2) {
        bp_g2_tri_k0_max(&v[0], &v[1], &v[2], f, t->orden2 - 1u, t->y0, t->y1);
        bp_g2_tri_k0_max(&v[1], &v[3], &v[2], f, t->orden2, t->y0, t->y1);
    } else {
        bp_g2_cuadro_max_y(&v[0], &v[1], &v[2], &v[3], f, t->orden2, t->y0, t->y1, false);
    }
    return 0;
}

/* G3 (descarte por bloques): n + 1 vertices de dos filas seguidas (los n cuadrilateros de un bloque).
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
    bp_unpack_mesh_row(&lc, 0, r0);
    for (int k = 0; k < nq; k++) {
        bp_unpack_mesh_row(&lc, k + 1, r1);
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

#ifdef KRIPTA_G4_OCLU
static void bp_g2_pool_fase(bp_sh5_pool *pool, const bp_sh5_ctx *ctx, int fase, int n_bg, int nt, bool esperar);
#include "kripta_g4_oclu.inc"
#endif /* KRIPTA_G4_OCLU */

/* Filas enteras de [off, off + len): primera fila entera y fin (exclusivo). */
static inline void bp_g2_rango(uint64_t off, size_t len, size_t rb, int64_t *rf, int64_t *re) {
    *rf = (int64_t)((off + rb - 1u) / rb);
    *re = (int64_t)((off + len) / rb);
}

static int bp_g2_fus_chunk(int tid, uint64_t off, const uint8_t *data, size_t len, bp_sh5_pf_ctx *pc) {
    (void)tid;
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
#ifdef KRIPTA_G4_OCLU
            size_t nbx = f->g4 ? nb + bp_g4_extra(f, nq) : nb; /* G4: y las cajas de sus bloques */
            bp_g2_trabajo *t = (bp_g2_trabajo *)malloc(offsetof(bp_g2_trabajo, d) + (nbx > sizeof(t->d) ? nbx : sizeof(t->d)));
#else
            bp_g2_trabajo *t = (bp_g2_trabajo *)malloc(offsetof(bp_g2_trabajo, d) + (nb > sizeof(t->d) ? nb : sizeof(t->d)));
#endif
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

static int bp_g2_fus_wave(uint64_t total, bp_sh5_pf_ctx *pc) {
    bp_g2_fus *f = pc->g2;
    int n = bp_k31_seal(&pc->k31, total, NULL);
    if (n < 0 || atomic_load_explicit(&f->error, memory_order_relaxed)) return -1;
    const size_t rb = f->row_bytes;
    const int64_t R = (int64_t)(total / rb); /* filas enteras disponibles */
    if (R > INT32_MAX) return -1;
    const int q_fin = R >= 1 ? (int)(R - 1) : 0; /* cuadrilateros disponibles: [q_sig, q_fin) */
    /* [q_sig, q_fin) menos lo que pinto cada on_chunk de esta ola ([rf, re-1) de cada tramo, en orden
     * creciente y disjunto): el resto son costuras, que se copian y se encolan. */
    int64_t q = f->q_sig;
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
#ifdef KRIPTA_G4_OCLU
            size_t nbx = f->g4 ? nb + bp_g4_extra(f, nq) : nb; /* G4: y las cajas de sus bloques */
            bp_g2_trabajo *t = (bp_g2_trabajo *)malloc(offsetof(bp_g2_trabajo, d) + (nbx > sizeof(t->d) ? nbx : sizeof(t->d)));
#else
            bp_g2_trabajo *t = (bp_g2_trabajo *)malloc(offsetof(bp_g2_trabajo, d) + (nb > sizeof(t->d) ? nb : sizeof(t->d)));
#endif
            if (!t) return -1;
            t->tipo = 0;
            t->q0 = (int)c;
            t->nq = nq;
            t->nb = nb;
            bp_g2_copiar(f, &pc->k31, n, (uint64_t)c * rb, (uint64_t)(c + nq + 1) * rb, t->d.bytes);
            bp_g2_encolar(f, t, false); /* el coordinador no espera: los on_chunk ya no corren */
        }
        if (d1 > q) q = d1;
    }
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

/* Fase 3 (pool): pinta trabajos de costura hasta que la cola se cierra y queda vacia.
 * Fase 4 (pool): vuelca el bufer a la superficie por franjas de filas. */
static void bp_g2_fus_fase(bp_sh5_pool *pool, const bp_sh5_ctx *ctx, int tid) {
    bp_g2_fus *f = (bp_g2_fus *)ctx->g2_fus;
#ifdef KRIPTA_G4_OCLU
    if (pool->phase == 5) { /* G4: pasada inversa por franjas */
        bp_g4_fase5(f);
        return;
    }
#endif /* KRIPTA_G4_OCLU */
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
#ifdef KRIPTA_G4_OCLU
            /* G4: un trabajo de filas se guarda con las cajas de sus bloques (salvo pasado el tope de memoria:
             * entonces se pinta ya, como G3; el maximo no depende del orden). */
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
#endif /* KRIPTA_G4_OCLU */
            if (!atomic_load_explicit(&f->error, memory_order_relaxed) &&
                (t->tipo == 0 ? bp_g2_filas(f, t->d.bytes, t->q0, t->nq) : bp_g2_franja(f, t)) != 0) {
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
        const uint64_t *p = f->px + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            uint64_t v = p[x];
            if (!v) continue;
            size_t k = ((size_t)y * (size_t)w + (size_t)x) * 4u;
            uint32_t r = (uint32_t)(v >> 22) & 2047u, g = (uint32_t)(v >> 11) & 2047u, b = (uint32_t)v & 2047u;
            if (of) {
                of[k] = bp_g2_canal_f(r);
                of[k + 1] = bp_g2_canal_f(g);
                of[k + 2] = bp_g2_canal_f(b);
                of[k + 3] = 1.0f;
            } else {
                o8[k] = bp_g2_canal_8(r);
                o8[k + 1] = bp_g2_canal_8(g);
                o8[k + 2] = bp_g2_canal_8(b);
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

/* Arranque: true si la fusion queda activa (fase 3 lanzada en el pool). */
static bool bp_g2_fus_abrir(bp_g2_fus *f, bp_sh5_pool *pool, bp_sh5_ctx *ctx, int n_bg, int nt, size_t row_bytes) {
    memset(f, 0, sizeof(*f));
    if (!ctx->direct_surf || ctx->vpr < 2 || row_bytes == 0 || n_bg < 1) return false;
    if (!ctx->out_rgba8 && !ctx->surf->rgba) return false;
    size_t npx = (size_t)ctx->surf->w * (size_t)ctx->surf->h;
    if (npx == 0 || npx > KRIPTA_G2_FUSION_MAX_PX) return false;
    f->px = (uint64_t *)calloc(npx, sizeof(uint64_t));
    f->cola_buf = (uint8_t *)malloc(2u * row_bytes);
    if (!f->px || !f->cola_buf) {
        free(f->px);
        free(f->cola_buf);
        return false;
    }
    if (pthread_mutex_init(&f->mu, NULL) != 0) {
        free(f->px);
        free(f->cola_buf);
        return false;
    }
    if (pthread_cond_init(&f->cv, NULL) != 0) {
        pthread_mutex_destroy(&f->mu);
        free(f->px);
        free(f->cola_buf);
        return false;
    }
    if (pthread_cond_init(&f->cv_hueco, NULL) != 0) {
        pthread_cond_destroy(&f->cv);
        pthread_mutex_destroy(&f->mu);
        free(f->px);
        free(f->cola_buf);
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
#ifdef KRIPTA_G4_OCLU
    /* G4: solo con relleno opaco seguro (superficie directa, modo normal, sin alfa ni mascara) y sin /BBox
     * ni /Background en la shading (ctx->g4_veto). */
    f->g4 = !ctx->g4_veto && ctx->bm == BP_BM_NORMAL && !ctx->clip_mask && ctx->alpha >= 1.0f - 1e-6f;
    f->g4_nblk = (ctx->vpr - 1 + BP_G4_BLQ - 1) / BP_G4_BLQ;
    atomic_init(&f->g4_bytes, 0);
    atomic_init(&f->g4_q3, 0);
    atomic_init(&f->g4_sig, 0);
#endif /* KRIPTA_G4_OCLU */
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
#ifdef KRIPTA_G4_OCLU
    if (rc == 0 && f->g4) rc = bp_g4_cerrar(f); /* G4: fase 5 (pasada inversa) */
    while (f->g4_hechos) {
        bp_g2_trabajo *t = f->g4_hechos;
        f->g4_hechos = t->sig;
        free(t);
    }
    free(f->g4_idx);
    f->g4_idx = NULL;
#endif /* KRIPTA_G4_OCLU */
    if (rc == 0) bp_g2_pool_fase(f->pool, ctx, 4, f->n_bg, f->nt, true);
    while (f->cab) {
        bp_g2_trabajo *t = f->cab;
        f->cab = t->sig;
        free(t);
    }
    pthread_cond_destroy(&f->cv_hueco);
    pthread_cond_destroy(&f->cv);
    pthread_mutex_destroy(&f->mu);
    free(f->px);
    free(f->cola_buf);
    ctx->g2_fus = NULL;
    return rc;
}

#endif /* KRIPTA_G2_FUSION_INC */
