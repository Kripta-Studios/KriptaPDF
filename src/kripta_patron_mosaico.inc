/* SPDX-License-Identifier: AGPL-3.0-only */
/* Patrones de mosaico por el intérprete (Kripta Studios, 2026-12-22; ISO 32000-1, 8.7.3). Incluido por bp_render.c
 * después de bp_exec_content_stream_impl.
 *
 * bp_mesh_pat.c dibuja las celdas de trayectos opacos con un árbol que evalúa por muestras. Una celda con cualquier otra
 * cosa (imágenes, sombreados, texto, transparencia, guiones, recortes que no son rectángulos…) la rechaza y se pinta
 * aquí: su contenido se ejecuta con el intérprete en una superficie transparente, como un grupo aislado (11.6.7), y el
 * resultado se compone una vez con el recorte, el alfa, el modo de fusión y la máscara suave del relleno. Según cómo
 * caiga la rejilla en los píxeles:
 *   - paso y origen de píxeles enteros, en los ejes: se pinta un periodo y se copia; es la celda repetida, exacta;
 *   - si no, se pinta un periodo a BP_PATRON_MUESTRAS veces la resolución de la página, con el borde de la celda en el
 *     borde de la superficie (dos celdas vecinas no dejan junta), y cada píxel es la media de 4 x 4 muestras;
 *   - si la celda es tan grande que esa superficie no cabe, se pinta cada celda visible en su sitio.
 *
 * Con patrones dentro de patrones, cada superficie se pinta una vez y se guarda mientras dura el relleno de fuera: N
 * niveles son del orden de N superficies, y no una por cada camino de uso. Agotados el presupuesto o la profundidad, el
 * patrón se dibuja con su celda reducida a BP_PATRON_REDUCIDA píxeles de lado: menos fina, con su color medio. */

#define BP_PATRON_MUESTRAS 4.0
#define BP_PATRON_TEXELES  4194304.0  /* de la superficie de una celda ampliada; dentro de otra, 1/16 */
#define BP_PATRON_TESELAS  64         /* celdas por eje que se pueden pintar una a una */
#define BP_PATRON_LADO     16384.0
#define BP_PATRON_REDUCIDA 32

#define BP_PATRON_GUARDADAS       4096        /* superficies guardadas a la vez */
#define BP_PATRON_GUARDADAS_BYTES 268435456u
#define BP_PATRON_PROF            46          /* desde aquí, solo celdas reducidas */
#define BP_PATRON_PROF_MAX        50
#define BP_PATRON_ALTO            16          /* con más patrones encadenados, las celdas reducidas se pintan antes */

/* Presupuesto de pintura por página, en píxeles, como el de las imágenes en línea (kripta_imagen_inline.inc): cada
 * celda pintada cuenta su superficie, un mínimo y lo que se interpreta. Patrones dentro de patrones multiplican las
 * celdas. Las celdas reducidas pueden gastar otro tanto. */
#define BP_PATRON_MAX_PINTURA 1073741824.0
#define BP_PATRON_PINTURA_MIN 16384.0

typedef struct bp_patron_celda {
    const bp_val *stm, *res;
    bool heredados; /* res es de quien usa el patrón */
    double bx0, by0, bx1, by1, xs, ys;
    float color[3]; /* el de un patrón incoloro */
} bp_patron_celda;

/* Patrones que se están pintando en este hilo: uno que se usa a sí mismo no pinta nada. */
typedef struct bp_patron_en_curso {
    int obj_num;
    const struct bp_patron_en_curso *padre;
} bp_patron_en_curso;
static _Thread_local const bp_patron_en_curso *bp_patron_pila;

/* Una celda pintada: el contenido depende solo de lo de aquí. */
typedef struct bp_patron_sup {
    int obj_num, w, h;
    const bp_val *res; /* los heredados, o NULL */
    bp_mat m; /* del espacio del patrón a la superficie */
    float muestras, color[3];
    float *rgba;
    float media[4]; /* premultiplicada */
    uint64_t uso;
} bp_patron_sup;

/* Las del relleno de fuera, que las crea y las libera. */
typedef struct bp_patron_guardadas {
    bp_patron_sup *s;
    int n, cap;
    size_t bytes;
    uint64_t uso;
} bp_patron_guardadas;
static _Thread_local bp_patron_guardadas *bp_patron_mesa;

static void bp_patron_pagina(bp_doc *doc) {
    __atomic_store_n(&doc->pat_pintura, 0, __ATOMIC_RELAXED);
    __atomic_add_fetch(&doc->pat_pagina, 1, __ATOMIC_RELAXED);
}

/* Las celdas reducidas (y lo que se dibuja con ellas) tienen el doble de límite. */
static bool bp_patron_gastar(bp_doc *doc, double px, bool reducida) {
    const double tope = reducida ? 2.0 * BP_PATRON_MAX_PINTURA : BP_PATRON_MAX_PINTURA;
    if ((double)__atomic_load_n(&doc->pat_pintura, __ATOMIC_RELAXED) + px + BP_PATRON_PINTURA_MIN > tope) return false;
    __atomic_add_fetch(&doc->pat_pintura, (int64_t)(px + BP_PATRON_PINTURA_MIN), __ATOMIC_RELAXED);
    return true;
}

/* Caja en el dispositivo de [x0, x1] x [y0, y1] por m. */
static void bp_patron_caja_dev(bp_mat m, double x0, double y0, double x1, double y1, double c[4]) {
    c[0] = c[1] = 1e300;
    c[2] = c[3] = -1e300;
    for (int i = 0; i < 4; i++) {
        double x, y;
        bp_mat_apply(m, (i & 1) ? x1 : x0, (i & 2) ? y1 : y0, &x, &y);
        c[0] = fmin(c[0], x);
        c[1] = fmin(c[1], y);
        c[2] = fmax(c[2], x);
        c[3] = fmax(c[3], y);
    }
}

/* Celdas [*k0, *k1] cuya caja [b0, b1] + k·paso corta (lo, hi). */
static void bp_patron_celdas(double lo, double hi, double b0, double b1, double paso, double *k0, double *k1) {
    const double tol = 1e-9 * (hi - lo);
    *k0 = floor((lo + tol - b1) / paso) + 1.0;
    *k1 = ceil((hi - tol - b0) / paso) - 1.0;
}

/* Pinta en s, con m del espacio del patrón al de s, las celdas que caen en ella, cada una recortada a su /BBox. Con más
 * de BP_PATRON_TESELAS por eje, las últimas (las que quedan encima). false si se agota el presupuesto. */
static bool bp_patron_pintar(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, const uint8_t *datos, size_t len,
                             bp_mat m, bp_surface *s, bool reducida, int num_threads, int depth) {
    bp_mat inv;
    if (!bp_mat_invert(m, &inv)) return true;
    bool cabe = true;
    double u[4], i0, i1, j0, j1;
    bp_patron_caja_dev(inv, 0.0, 0.0, s->w, s->h, u);
    bp_patron_celdas(u[0], u[2], c->bx0, c->bx1, c->xs, &i0, &i1);
    bp_patron_celdas(u[1], u[3], c->by0, c->by1, c->ys, &j0, &j1);
    i0 = fmax(i0, i1 - (BP_PATRON_TESELAS - 1));
    j0 = fmax(j0, j1 - (BP_PATRON_TESELAS - 1));
    const size_t npx = (size_t)s->w * (size_t)s->h;
    const bool ejes = (m.b == 0.0 && m.c == 0.0) || (m.a == 0.0 && m.d == 0.0);
    bp_path borde;
    bp_path_init(&borde);
    bp_path_rect(&borde, c->bx0, c->by0, c->bx1 - c->bx0, c->by1 - c->by0);
    for (double j = j0; j <= j1; j += 1.0) {
        for (double i = i0; i <= i1; i += 1.0) {
            const bp_mat t = {1.0, 0.0, 0.0, 1.0, i * c->xs, j * c->ys};
            bp_gstate gs;
            bp_gstate_init_default(&gs, bp_mat_mul(t, m));
            double b[4];
            bp_patron_caja_dev(gs.ctm, c->bx0, c->by0, c->bx1, c->by1, b);
            if (b[0] >= s->w || b[1] >= s->h || b[2] <= 0.0 || b[3] <= 0.0) continue;
            cabe = bp_patron_gastar(doc, (double)npx + 16.0 * (double)len, reducida);
            if (!cabe) goto fin;
            memcpy(gs.fill_rgb, c->color, sizeof(gs.fill_rgb));
            memcpy(gs.stroke_rgb, c->color, sizeof(gs.stroke_rgb));
            uint8_t *mascara = NULL;
            const double tol = 1e-6;
            if (!(ejes && b[0] <= tol && b[1] <= tol && b[2] >= s->w - tol && b[3] >= s->h - tol)) {
                mascara = (uint8_t *)malloc(npx);
                if (!mascara) goto fin;
                memset(mascara, 255, npx);
                bp_rast_clip_path(&borde, gs.ctm, false, mascara, s->w, s->h, num_threads);
                gs.clip_mask = mascara;
            }
            bp_t3_semilla = &gs;
            bp_exec_content_stream(doc, arena, datos, len, c->res, gs.ctm, s, num_threads, depth + 1);
            bp_t3_semilla = NULL;
            free(mascara);
        }
    }
fin:
    bp_path_free(&borde);
    return cabe;
}

static void bp_patron_quitar(bp_patron_guardadas *g, int i) {
    g->bytes -= (size_t)g->s[i].w * (size_t)g->s[i].h * 4u * sizeof(float);
    free(g->s[i].rgba);
    g->s[i] = g->s[--g->n];
}

/* Hace sitio para una más: fuera las que hace más que no se usan; las reducidas, solo si no hay otras y faltan sitios. */
static bool bp_patron_sitio(bp_patron_guardadas *g, size_t bytes) {
    while (g->n > 0 && (g->n >= BP_PATRON_GUARDADAS || g->bytes + bytes > BP_PATRON_GUARDADAS_BYTES)) {
        int peor = -1;
        for (int k = 0; k < 2 && peor < 0; k++) {
            for (int i = 0; i < g->n; i++) {
                if (k == 0 && g->s[i].w <= BP_PATRON_REDUCIDA && g->s[i].h <= BP_PATRON_REDUCIDA) continue;
                if (peor < 0 || g->s[i].uso < g->s[peor].uso) peor = i;
            }
            if (peor < 0 && g->n < BP_PATRON_GUARDADAS) break;
        }
        if (peor < 0) break; /* solo hay reducidas, que son pequeñas: la nueva cabe con ellas */
        bp_patron_quitar(g, peor);
    }
    if (g->n < g->cap) return true;
    const int cap = g->cap ? 2 * g->cap : 16;
    bp_patron_sup *s = (bp_patron_sup *)realloc(g->s, (size_t)cap * sizeof(*s));
    if (!s) return false;
    g->s = s;
    g->cap = cap;
    return true;
}

/* La superficie w x h con las celdas de c por m, pintada ahora o antes. Vale hasta la siguiente llamada. NULL si no hay
 * presupuesto o memoria. */
static const bp_patron_sup *bp_patron_superficie(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, int w,
                                                 int h, float muestras, bool reducida, int num_threads, int depth) {
    bp_patron_guardadas *g = bp_patron_mesa;
    const int obj = c->stm->u.stream.obj_num;
    const bp_val *res = c->heredados ? c->res : NULL;
    for (int i = g->n - 1; i >= 0 && obj > 0; i--) {
        bp_patron_sup *s = &g->s[i];
        if (s->obj_num == obj && s->w == w && s->h == h && s->res == res && s->muestras == muestras &&
            s->m.a == m.a && s->m.b == m.b && s->m.c == m.c && s->m.d == m.d && s->m.e == m.e && s->m.f == m.f &&
            memcmp(s->color, c->color, sizeof(s->color)) == 0) {
            s->uso = ++g->uso;
            return s;
        }
    }
    const size_t n = (size_t)w * (size_t)h;
    size_t len = 0;
    uint8_t *datos = bp_decode_stream(doc, arena, c->stm, &len);
    bp_surface s = {w, h, (float *)calloc(n * 4u, sizeof(float)), false, NULL, muestras};
    bool bien = s.rgba != NULL;
    if (bien && datos && len > 0) {
        const bp_patron_en_curso yo = {obj, bp_patron_pila};
        bp_patron_pila = &yo;
        bien = bp_patron_pintar(doc, arena, c, datos, len, m, &s, reducida, num_threads, depth);
        bp_patron_pila = yo.padre;
    }
    free(datos);
    if (!bien || !bp_patron_sitio(g, n * 4u * sizeof(float))) {
        free(s.rgba);
        return NULL;
    }
    bp_patron_sup *r = &g->s[g->n++];
    *r = (bp_patron_sup){obj, w, h, res, m, muestras, {c->color[0], c->color[1], c->color[2]}, s.rgba, {0}, ++g->uso};
    g->bytes += n * 4u * sizeof(float);
    double t[4] = {0.0, 0.0, 0.0, 0.0};
    for (size_t i = 0; i < n; i++) {
        const float *p = s.rgba + i * 4u;
        for (int e = 0; e < 3; e++) t[e] += (double)p[e] * (double)p[3];
        t[3] += (double)p[3];
    }
    for (int e = 0; e < 4; e++) r->media[e] = (float)(t[e] / (double)n);
    return r;
}

/* v en píxeles enteros, sin que el error se note tras n repeticiones; 0 si no lo es. */
static int bp_patron_entero(double v, double n) {
    double r = floor(v + 0.5);
    return r >= 1.0 && r < 1e9 && fabs(v - r) * n < 0.01 ? (int)r : 0;
}

/* Rejilla de píxeles enteros en los ejes: pinta un periodo (o, en un eje cuyo periodo no cabe en la zona, la zona) y lo
 * repite en dst, que es la zona del dispositivo que empieza en (x0, y0). false si la rejilla no es así o no se puede. */
static bool bp_patron_periodo(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, bp_surface *dst, int x0,
                              int y0, int num_threads, int depth) {
    const bool recta = m.b == 0.0 && m.c == 0.0, girada = m.a == 0.0 && m.d == 0.0;
    if (!recta && !girada) return false;
    const double px = recta ? fabs(m.a) * c->xs : fabs(m.c) * c->ys;
    const double py = recta ? fabs(m.d) * c->ys : fabs(m.b) * c->xs;
    double b[4];
    bp_patron_caja_dev(m, c->bx0, c->by0, c->bx0 + c->xs, c->by0 + c->ys, b);
    const double lejos_x = (fabs(b[0]) + x0 + dst->w) / px + 1.0, lejos_y = (fabs(b[1]) + y0 + dst->h) / py + 1.0;
    const int P = bp_patron_entero(px, lejos_x), Q = bp_patron_entero(py, lejos_y);
    if (P == 0 || Q == 0 || fabs(b[0]) > 1e9 || fabs(b[1]) > 1e9) return false;
    const double ox = floor(b[0] + 0.5), oy = floor(b[1] + 0.5);
    if (fabs(b[0] - ox) > 1e-3 || fabs(b[1] - oy) > 1e-3) return false;

    const bool rep_x = P < dst->w, rep_y = Q < dst->h;
    const int zx = rep_x ? (int)ox : x0, zy = rep_y ? (int)oy : y0;
    bp_mat ms = m;
    ms.e -= (double)zx;
    ms.f -= (double)zy;
    const bp_patron_sup *s = bp_patron_superficie(doc, arena, c, ms, rep_x ? P : dst->w, rep_y ? Q : dst->h, dst->muestras,
                                                  false, num_threads, depth);
    if (!s) return false;
    int fx = (int)(((int64_t)x0 - zx) % s->w);
    if (fx < 0) fx += s->w;
    for (int y = 0; y < dst->h; y++) {
        int fy = (int)(((int64_t)y0 + y - zy) % s->h);
        if (fy < 0) fy += s->h;
        const float *fila = s->rgba + (size_t)fy * (size_t)s->w * 4u;
        float *d = dst->rgba + (size_t)y * (size_t)dst->w * 4u;
        for (int x = 0, q = fx; x < dst->w;) {
            int n = s->w - q < dst->w - x ? s->w - q : dst->w - x;
            memcpy(d + (size_t)x * 4u, fila + (size_t)q * 4u, (size_t)n * 4u * sizeof(float));
            x += n;
            q = 0;
        }
    }
    return true;
}

/* Fracción de vuelta de v en 32 bits: las sumas dan la vuelta solas. */
static inline uint32_t bp_patron_fase(double v) {
    return (uint32_t)(uint64_t)((v - floor(v)) * 4294967296.0);
}

/* Medida de una superficie dentro de otro patrón: con cuatro cifras binarias, para que las de los distintos caminos por los
 * que se llega a él coincidan. */
static int bp_patron_redonda(int n) {
    int p = 1;
    while (n > 16 * p) p *= 2;
    return (n + p - 1) / p * p;
}

/* Cualquier rejilla: un periodo ampliado (o la celda reducida), por muestras. false si la superficie ampliada no cabe o no
 * se puede pintar. */
static bool bp_patron_muestreo(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, bp_mat inv,
                               bp_surface *dst, int x0, int y0, bool reducida, int num_threads, int depth) {
    const double cw = c->xs * hypot(m.a, m.b), ch = c->ys * hypot(m.c, m.d);
    int w = BP_PATRON_REDUCIDA, h = BP_PATRON_REDUCIDA;
    if (!reducida) {
        const double quiero = fmax(BP_PATRON_MUESTRAS / fmax((double)dst->muestras, 1.0), 1.0);
        const double k = fmin(quiero, sqrt((bp_patron_pila ? 0.0625 : 1.0) * BP_PATRON_TEXELES / (cw * ch)));
        if (!(k >= 0.5 * quiero) || k * cw > BP_PATRON_LADO || k * ch > BP_PATRON_LADO) return false;
        w = (int)fmax(ceil(k * cw * (1.0 - 1e-9)), w); /* sin que el redondeo haga crecer las de una cadena */
        h = (int)fmax(ceil(k * ch * (1.0 - 1e-9)), h);
        if (bp_patron_pila) {
            w = bp_patron_redonda(w);
            h = bp_patron_redonda(h);
        }
    }
    /* con los ejes hacia donde van en el dispositivo: el intérprete empieza los guiones de `re` según él; en la celda
     * más pequeña no se ve, y así es la reducida */
    const bool minima = w == BP_PATRON_REDUCIDA && h == BP_PATRON_REDUCIDA;
    const double sx = m.a < 0.0 && !minima ? -1.0 : 1.0, sy = m.d < 0.0 && !minima ? -1.0 : 1.0;
    const double ex = sx * w / c->xs, ey = sy * h / c->ys;
    const bp_mat ms = {ex, 0.0, 0.0, ey, (sx < 0.0 ? w : 0.0) - c->bx0 * ex, (sy < 0.0 ? h : 0.0) - c->by0 * ey};
    const bp_patron_sup *s = bp_patron_superficie(doc, arena, c, ms, w, h, (float)BP_PATRON_MUESTRAS, reducida, num_threads,
                                                  depth);
    if (!s) return false;
    /* del dispositivo a vueltas de la superficie */
    const double ux = sx * inv.a / c->xs, uy = sx * inv.c / c->xs, vx = sy * inv.b / c->ys, vy = sy * inv.d / c->ys;
    const uint32_t dux = bp_patron_fase(ux), dvx = bp_patron_fase(vx);
    const bool lisa = cw <= 0.5 && ch <= 0.5; /* varias celdas por píxel: las muestras podrían caer todas en un sitio */
    /* en una grande que ya se va a promediar basta con 2 x 2 */
    const int lado = dst->muestras > 1.0f && (double)dst->w * dst->h > BP_PATRON_TEXELES / 16.0 ? 2 : 4, nq = lado * lado;
    for (int y = 0; y < dst->h; y++) {
        uint32_t fu[16], fv[16];
        for (int q = 0; q < nq; q++) {
            double px = x0 + (q % lado + 0.5) / lado, py = y0 + y + (q / lado + 0.5) / lado;
            fu[q] = bp_patron_fase(ux * px + uy * py + sx * (inv.e - c->bx0) / c->xs);
            fv[q] = bp_patron_fase(vx * px + vy * py + sy * (inv.f - c->by0) / c->ys);
        }
        float *d = dst->rgba + (size_t)y * (size_t)dst->w * 4u;
        for (int x = 0; x < dst->w; x++, d += 4) {
            float a[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int q = 0; q < nq && !lisa; q++) {
                const size_t tx = (size_t)(((uint64_t)fu[q] * (uint64_t)w) >> 32);
                const size_t ty = (size_t)(((uint64_t)fv[q] * (uint64_t)h) >> 32);
                const float *p = s->rgba + (ty * (size_t)w + tx) * 4u;
                for (int e = 0; e < 3; e++) a[e] += p[e] * p[3];
                a[3] += p[3];
                fu[q] += dux;
                fv[q] += dvx;
            }
            for (int e = 0; e < 4 && lisa; e++) a[e] = (float)nq * s->media[e];
            if (a[3] <= 1e-6f) continue;
            d[0] = a[0] / a[3];
            d[1] = a[1] / a[3];
            d[2] = a[2] / a[3];
            d[3] = a[3] * (1.0f / (float)nq);
        }
    }
    return true;
}

/* Sin rejilla que repetir: cada celda visible en su sitio. */
static bool bp_patron_directo(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, bp_surface *dst, int x0,
                              int y0, int num_threads, int depth) {
    m.e -= (double)x0;
    m.f -= (double)y0;
    const bp_patron_sup *s = bp_patron_superficie(doc, arena, c, m, dst->w, dst->h, dst->muestras, false, num_threads,
                                                  depth);
    if (!s) return false;
    memcpy(dst->rgba, s->rgba, (size_t)dst->w * (size_t)dst->h * 4u * sizeof(float));
    return true;
}

/* Lee el patrón y su matriz, hasta el espacio de base. */
static bool bp_patron_leer(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_val *resources, bp_mat base,
                           const float color[3], bp_patron_celda *c, bp_mat *m) {
    bp_val *dict = stm->u.stream.dict;
    memset(c, 0, sizeof(*c));
    c->stm = stm;
    double b[4];
    if (!bp_read_rect(doc, arena, bp_dict_get_resolved(doc, arena, dict, "BBox"), b)) return false;
    c->bx0 = fmin(b[0], b[2]);
    c->by0 = fmin(b[1], b[3]);
    c->bx1 = fmax(b[0], b[2]);
    c->by1 = fmax(b[1], b[3]);
    c->xs = fabs(bp_val_num(bp_dict_get_resolved(doc, arena, dict, "XStep"), 0.0));
    c->ys = fabs(bp_val_num(bp_dict_get_resolved(doc, arena, dict, "YStep"), 0.0));
    if (c->xs <= 1e-30) c->xs = c->bx1 - c->bx0;
    if (c->ys <= 1e-30) c->ys = c->by1 - c->by0;
    if (!(c->xs > 1e-30) || !(c->ys > 1e-30) || !(c->bx1 > c->bx0) || !(c->by1 > c->by0)) return false;
    *m = bp_mat_identity();
    bp_val *mv = bp_dict_get_resolved(doc, arena, dict, "Matrix");
    if (mv) bp_read_matrix(doc, arena, mv, m);
    *m = bp_mat_mul(*m, base);
    if (bp_val_int(bp_dict_get_resolved(doc, arena, dict, "PaintType"), 1) == 2) memcpy(c->color, color, sizeof(c->color));
    const bp_val *res = bp_dict_get_resolved(doc, arena, dict, "Resources");
    c->heredados = !res || res->type != BP_VAL_DICT;
    c->res = c->heredados ? resources : res;
    return true;
}

/* Un patrón o un formulario de los que usa un relleno. */
typedef struct bp_patron_nodo {
    const bp_val *stm, *res, *dic[2]; /* sus /Pattern y sus /XObject */
    int padre, d, k, alto;
    bool patron;
} bp_patron_nodo;

/* Objetos ya vistos, por su número: su nodo, o -1 si no son ni patrón ni formulario. */
typedef struct bp_patron_visto {
    int obj, nodo;
} bp_patron_visto;
#define BP_PATRON_VISTOS (4 * BP_PATRON_GUARDADAS)

static bp_patron_visto *bp_patron_ver(bp_patron_visto *t, int obj) {
    uint32_t k = (uint32_t)obj % BP_PATRON_VISTOS;
    while (t[k].obj != 0 && t[k].obj != obj) k = (k + 1) % BP_PATRON_VISTOS;
    return &t[k];
}

/* Celdas reducidas de los patrones encadenados bajo stm, de dentro afuera, si son más de BP_PATRON_ALTO: así pintar una
 * no baja más de un nivel, y las hay cuando se acaba la profundidad. */
static void bp_patron_reducidas(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_val *resources, int num_threads,
                                int depth) {
    const int obj = stm->u.stream.obj_num;
    const bp_val *suyos = bp_dict_get_resolved(doc, arena, stm->u.stream.dict, "Resources");
    const uint32_t pagina = suyos && suyos->type == BP_VAL_DICT ? 0 : __atomic_load_n(&doc->pat_pagina, __ATOMIC_RELAXED);
    const uint64_t bajo = (uint64_t)pagina << 32 | (uint32_t)obj;
    uint64_t *memo = obj > 0 ? &doc->pat_bajos[obj % 4096] : NULL;
    if (memo && __atomic_load_n(memo, __ATOMIC_RELAXED) == bajo) return; /* puede haber miles de rellenos con él */
    bp_patron_nodo *v = (bp_patron_nodo *)malloc(BP_PATRON_GUARDADAS * sizeof(*v));
    int *orden = (int *)malloc(BP_PATRON_GUARDADAS * sizeof(*orden));
    bp_patron_visto *vistos = (bp_patron_visto *)calloc(BP_PATRON_VISTOS, sizeof(*vistos));
    int descartados = 0;
    int n = 0, no = 0, alto = 0;
    const bp_val *entra = stm, *res = resources;
    bool patron = true;
    for (int i = -1; v && orden && vistos;) {
        if (entra) {
            bp_patron_nodo *q = &v[n];
            const bp_val *r = bp_dict_get_resolved(doc, arena, entra->u.stream.dict, "Resources");
            *q = (bp_patron_nodo){entra, r && r->type == BP_VAL_DICT ? r : res, {NULL, NULL}, i, 0, 0, patron, patron};
            q->dic[0] = bp_dict_get_resolved(doc, arena, q->res, "Pattern");
            q->dic[1] = bp_dict_get_resolved(doc, arena, q->res, "XObject");
            if (entra->u.stream.obj_num > 0) *bp_patron_ver(vistos, entra->u.stream.obj_num) = (bp_patron_visto){entra->u.stream.obj_num, n};
            i = n++;
            entra = NULL;
        }
        bp_patron_nodo *q = &v[i];
        const bp_val *dic = q->d < 2 ? q->dic[q->d] : NULL;
        if (q->d == 2) {
            orden[no++] = i;
            if (q->alto > alto) alto = q->alto;
            i = q->padre;
            if (i < 0) break;
            if (v[i].alto < q->alto + v[i].patron) v[i].alto = q->alto + v[i].patron;
        } else if (!dic || dic->type != BP_VAL_DICT || q->k >= dic->u.dict.len) {
            q->d++;
            q->k = 0;
        } else {
            bp_val *h = dic->u.dict.kvs[q->k++].val;
            const int num = h && h->type == BP_VAL_REF ? h->u.ref.num : 0;
            if (num <= 0) continue; /* una corriente siempre es un objeto indirecto */
            bp_patron_visto *t = bp_patron_ver(vistos, num);
            if (t->obj == num) { /* sin leerlo otra vez: con recursos heredados, cada nodo recorre los mismos */
                if (t->nodo >= 0 && q->alto < v[t->nodo].alto + q->patron) q->alto = v[t->nodo].alto + q->patron;
                continue;
            }
            h = bp_resolve(doc, arena, h);
            patron = q->d == 0;
            bool vale = h && h->type == BP_VAL_STREAM && h->u.stream.obj_num == num;
            if (vale && !patron) {
                const bp_val *f = bp_dict_get_resolved(doc, arena, h->u.stream.dict, "Subtype");
                vale = f && f->type == BP_VAL_NAME && strcmp(f->u.str.s, "Form") == 0;
            }
            if (!vale || n == BP_PATRON_GUARDADAS) {
                if (descartados++ < 2 * BP_PATRON_GUARDADAS) *t = (bp_patron_visto){num, -1};
                continue;
            }
            res = q->res;
            entra = h;
        }
    }
    if (memo && vistos && no > 0 && alto <= BP_PATRON_ALTO) __atomic_store_n(memo, bajo, __ATOMIC_RELAXED);
    for (int i = 0; i < no && alto > BP_PATRON_ALTO; i++) {
        const bp_patron_nodo *q = &v[orden[i]];
        static const float negro[3] = {0.0f, 0.0f, 0.0f};
        bp_patron_celda c;
        bp_mat m;
        if (!q->patron || !bp_patron_leer(doc, arena, q->stm, q->res, bp_mat_identity(), negro, &c, &m)) continue;
        if (bp_val_int(bp_dict_get_resolved(doc, arena, q->stm->u.stream.dict, "PaintType"), 1) == 2) continue;
        bp_surface nada = {0, 0, NULL, false, NULL, 0.0f};
        (void)bp_patron_muestreo(doc, arena, &c, m, m, &nada, 0, 0, true, num_threads, depth);
    }
    free(vistos);
    free(orden);
    free(v);
}

/* Rellena con el patrón pat_stm lo que deja clip (el recorte por la ruta) en la caja [x0, y0, x1, y1) de surf. */
static void bp_patron_general(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *pat_stm,
                              const bp_val *resources, bp_mat base_ctm, const bp_gstate *gs, const uint8_t *clip,
                              const int caja[4], bp_surface *surf, int num_threads, int depth) {
    const int x0 = caja[0] > 0 ? caja[0] : 0, y0 = caja[1] > 0 ? caja[1] : 0;
    const int x1 = caja[2] < surf->w ? caja[2] : surf->w, y1 = caja[3] < surf->h ? caja[3] : surf->h;
    if (x0 >= x1 || y0 >= y1 || depth >= BP_PATRON_PROF_MAX) return;
    const int obj = pat_stm->u.stream.obj_num;
    for (const bp_patron_en_curso *p = bp_patron_pila; p && obj > 0; p = p->padre) {
        if (p->obj_num == obj) return;
    }

    bp_patron_celda c;
    bp_mat m, inv;
    if (!bp_patron_leer(doc, arena, pat_stm, resources, base_ctm, gs->fill_rgb, &c, &m)) return;
    if (!bp_mat_razonable(m, 1e12) || !bp_mat_invert(m, &inv)) return;

    bp_surface zona = {x1 - x0, y1 - y0, NULL, false, NULL, surf->muestras};
    const size_t npx = (size_t)zona.w * (size_t)zona.h;
    bool fina = depth < BP_PATRON_PROF && bp_patron_gastar(doc, (double)npx, false);
    if (!fina && !bp_patron_gastar(doc, (double)npx, true)) return;
    zona.rgba = (float *)calloc(npx * 4u, sizeof(float));
    if (!zona.rgba) return;
    bp_patron_guardadas mesa = {NULL, 0, 0, 0, 0};
    const bool fuera = bp_patron_mesa == NULL;
    if (fuera) {
        bp_patron_mesa = &mesa;
        bp_patron_reducidas(doc, arena, pat_stm, resources, num_threads, depth);
    }
    fina = fina && (bp_patron_periodo(doc, arena, &c, m, &zona, x0, y0, num_threads, depth) ||
                    bp_patron_muestreo(doc, arena, &c, m, inv, &zona, x0, y0, false, num_threads, depth) ||
                    bp_patron_directo(doc, arena, &c, m, &zona, x0, y0, num_threads, depth));
    if (fina || bp_patron_muestreo(doc, arena, &c, m, inv, &zona, x0, y0, true, num_threads, depth)) {
        float *mascara = NULL;
        if (gs->smask_dict)
            mascara = bp_render_smask_lum(doc, arena, fc, gs->smask_dict, resources, gs->smask_ctm, NULL, surf, caja,
                                          num_threads, depth);
        float *lum = bp_form_lum_caja(mascara, clip, surf->w, surf->h, x0, y0, x1, y1, num_threads);
        if (lum) bp_composite_surface_offset(surf, &zona, x0, y0, lum, gs->fill_alpha, gs->bm, num_threads);
        free(lum);
        free(mascara);
    }
    if (fuera) {
        while (mesa.n > 0) bp_patron_quitar(&mesa, mesa.n - 1);
        free(mesa.s);
        bp_patron_mesa = NULL;
    }
    free(zona.rgba);
}
