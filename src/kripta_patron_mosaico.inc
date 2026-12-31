/* SPDX-License-Identifier: AGPL-3.0-only */
/* Patrones de mosaico por el intérprete (Kripta Studios, 2026-12-22; ISO 32000-1, 8.7.3). Incluido por bp_render.c
 * después de bp_exec_content_stream_impl.
 *
 * bp_mesh_pat.c dibuja las celdas de trayectos opacos con un árbol que evalúa por muestras. Una celda con cualquier otra
 * cosa (imágenes, sombreados, texto, transparencia, guiones, recortes que no son rectángulos…) la rechaza y se pinta
 * aquí: su contenido se ejecuta con el intérprete en una superficie transparente, como un grupo aislado (11.6.7), y el
 * resultado se compone una vez con el recorte, el alfa, el modo de fusión y la máscara suave del relleno. Si algo suyo
 * lleva un modo de fusión, la celda se funde con lo que tiene debajo y no se puede repetir: bp_patron_fundido. Según cómo
 * caiga la rejilla en los píxeles:
 *   - paso y origen de píxeles enteros, en los ejes: se pinta un periodo y se copia; es la celda repetida, exacta;
 *   - si no, se pinta un periodo a BP_PATRON_MUESTRAS veces la resolución de la página, con el borde de la celda en el
 *     borde de la superficie (dos celdas vecinas no dejan junta), y cada píxel es la media de 4 x 4 muestras;
 *   - si la celda es tan grande que esa superficie no cabe, se pinta cada celda visible en su sitio.
 *
 * Con patrones dentro de patrones, cada superficie se pinta una vez y se guarda mientras dura el relleno de fuera: N
 * niveles son del orden de N superficies, y no una por cada camino de uso. Las de fuera de todo patrón, si caben, se quedan
 * hasta el final de la página. Agotados el presupuesto o la profundidad, el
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

/* Presupuesto de pintura por página, en píxeles, como el de las imágenes en línea (kripta_imagen_inline.inc): cada
 * celda pintada cuenta su superficie, un mínimo y lo que se interpreta. Patrones dentro de patrones multiplican las
 * celdas. Las celdas reducidas pueden gastar otro tanto. */
#define BP_PATRON_MAX_PINTURA 1073741824.0
_Static_assert((int64_t)BP_PATRON_MAX_PINTURA == (int64_t)BP_INL_MAX_PINTURA, "bp_ko_silueta los suma");
#define BP_PATRON_PINTURA_MIN 16384.0

typedef struct bp_patron_celda {
    const bp_val *stm, *res;
    bool heredados; /* res es de quien usa el patrón */
    double bx0, by0, bx1, by1, xs, ys;
    bool incoloro;
    float color[3]; /* el de un patrón incoloro */
    bool una;       /* de bp_patron_una: una sola, sin el recorte por su /BBox */
    bool trozo;     /* de bp_patron_trozo: la superficie es una parte de la que se pintaría con la página entera */
    int entera[4];  /* trozo: la caja de esa en la superficie */
} bp_patron_celda;

/* Patrones que se están pintando en este hilo: uno que se usa a sí mismo no pinta nada. */
typedef struct bp_patron_en_curso {
    int obj_num;
    const struct bp_patron_en_curso *padre;
} bp_patron_en_curso;
static _Thread_local const bp_patron_en_curso *bp_patron_pila;
static bool bp_patron_dentro(void) { return bp_patron_pila != NULL; }

/* Los píxeles de una superficie: de la mesa y de los mosaicos que el lienzo diferido tiene guardados con ella. */
typedef struct bp_patron_px {
    int usos;      /* quién los tiene */
    int en_lienzo; /* cuántos de ellos son del lienzo: se cuentan en su tope una vez */
    float rgba[];
} bp_patron_px;

static void bp_patron_px_soltar(bp_patron_px *p) {
    if (p && --p->usos == 0) free(p);
}

/* Una celda pintada: el contenido depende solo de lo de aquí. */
typedef struct bp_patron_sup {
    int obj_num, w, h;
    const bp_val *res; /* los heredados, o NULL */
    bp_mat m; /* del espacio del patrón a la superficie */
    float muestras, color[3];
    bp_patron_px *px;
    int64_t rt_gasto; /* bp_rt_gasto */
    uint64_t uso;
    int depth;
    bool sola;    /* pintada fuera de cualquier otro patrón, y sin que le faltara o le contara ningún presupuesto de la página */
    bool quedada; /* de otro relleno de la página */
    bool una, orillas; /* de bp_patron_una, y con los bordes ya corregidos */
    bool forma;   /* sin opacidad, también si se queda entre rellenos */
    int entera[4]; /* la de bp_patron_celda */
} bp_patron_sup;

/* Las del relleno de fuera. */
typedef struct bp_patron_guardadas {
    bp_patron_sup *s;
    int n, cap;
    size_t bytes;
    uint64_t uso;
    int *recorridos; /* patrones por los que ha pasado bp_patron_reducidas (bp_patron_ver), o NULL */
    int n_recorridos;
} bp_patron_guardadas;
static _Thread_local bp_patron_guardadas *bp_patron_mesa;

/* Las que se quedan entre rellenos de una página: un mosaico que se usa miles de veces se pinta una. Solo las de patrones con sus propios
 * recursos y fuera de otro patrón, que no dependen de quien los usa, y que no han dependido de lo que quedara de los presupuestos de la
 * página: pintada otra vez saldría distinta, y lo que se guarde con ella solo valdría en esta página. */
#define BP_PATRON_QUEDAN_BYTES 16777216u
#define BP_PATRON_QUEDAN       64
static _Thread_local struct {
    bp_patron_guardadas g;
    bool abierta;
} bp_patron_entre;

static void bp_patron_quitar(bp_patron_guardadas *g, int i);

/* Al acabar un relleno: fuera las que no se quedan, y las que hace más que no se usan si no caben. */
static void bp_patron_recoger(bp_patron_guardadas *g, bool quedan) {
    for (int i = g->n - 1; i >= 0; i--) {
        bp_patron_sup *s = &g->s[i];
        s->quedada = quedan && s->sola && s->depth < BP_PATRON_PROF;
        if (!s->quedada) bp_patron_quitar(g, i);
    }
    while (g->n > BP_PATRON_QUEDAN || g->bytes > BP_PATRON_QUEDAN_BYTES) {
        int peor = 0;
        for (int i = 1; i < g->n; i++)
            if (g->s[i].uso < g->s[peor].uso) peor = i;
        bp_patron_quitar(g, peor);
    }
    free(g->recorridos);
    g->recorridos = NULL;
    g->n_recorridos = 0;
    if (g->n > 0) return;
    free(g->s);
    *g = (bp_patron_guardadas){0};
}

static void bp_patron_pagina(void) {
    bp_cupo.patrones = 0;
    bp_patron_recoger(&bp_patron_entre.g, false);
}

/* Desde aquí hasta bp_patron_cerrar, en este hilo, las celdas se quedan entre rellenos. */
static void bp_patron_abrir(void) {
    bp_patron_entre.abierta = true;
}

static void bp_patron_cerrar(void) {
    bp_patron_recoger(&bp_patron_entre.g, false);
    bp_patron_entre.abierta = false;
}

/* Las celdas reducidas (y lo que se dibuja con ellas) tienen el doble de límite. */
static bool bp_patron_gastar(double px, bool reducida) {
    const double tope = reducida ? 2.0 * BP_PATRON_MAX_PINTURA : BP_PATRON_MAX_PINTURA;
    if ((double)bp_cupo.patrones + px + BP_PATRON_PINTURA_MIN > tope) {
        bp_cupo.usos++; /* lo que se guarde sin esto es solo de esta página */
        return false;
    }
    bp_cupo.patrones += (int64_t)(px + BP_PATRON_PINTURA_MIN);
    return true;
}

/* ¿Queda presupuesto para pintar otra celda, aunque sea reducida? Si no, una alargada (bp_mesh_pat.c) va con su color medio y no se queda sin
 * pintar. */
bool bp_patron_holgado(void) {
    if ((double)bp_cupo.patrones <= 1.9 * BP_PATRON_MAX_PINTURA) return true;
    bp_cupo.usos++;
    return false;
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

/* Las celdas [i0, i1] que se pintan en un eje: como mucho BP_PATRON_TESELAS, las últimas. Devuelve cuántas y deja en *i0 la
 * primera. Con una /BBox o una matriz desmesuradas sus números pasan de 2^53: sumarles uno no los cambia, así que contar con
 * ellos no acaba, y dos vecinas son la misma. */
static int bp_patron_cuantas(double *i0, double i1) {
    if (!(*i0 <= i1) || !bp_finito(*i0) || !bp_finito(i1)) return 0;
    const int n = fmax(fabs(*i0), fabs(i1)) < 9007199254740992.0 ? (int)fmin(i1 - *i0, BP_PATRON_TESELAS - 1) + 1 : 1;
    *i0 = i1 - (n - 1);
    return n;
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
    const int ni = bp_patron_cuantas(&i0, i1), nj = bp_patron_cuantas(&j0, j1);
    const size_t npx = (size_t)s->w * (size_t)s->h;
    const bool ejes = (m.b == 0.0 && m.c == 0.0) || (m.a == 0.0 && m.d == 0.0);
    bp_path borde;
    bp_path_init(&borde);
    bp_path_rect(&borde, c->bx0, c->by0, c->bx1 - c->bx0, c->by1 - c->by0);
    for (int fila = 0; fila < nj; fila++) {
        const double j = j0 + fila;
        for (int col = 0; col < ni; col++) {
            const double i = i0 + col;
            const bp_mat t = {1.0, 0.0, 0.0, 1.0, i * c->xs, j * c->ys};
            bp_gstate gs;
            bp_gstate_init_default(&gs, bp_mat_mul(t, m));
            double b[4];
            bp_patron_caja_dev(gs.ctm, c->bx0, c->by0, c->bx1, c->by1, b);
            if (b[0] >= s->w || b[1] >= s->h || b[2] <= 0.0 || b[3] <= 0.0) continue;
            cabe = bp_patron_gastar((double)npx + 16.0 * (double)len, reducida);
            if (!cabe) goto fin;
            memcpy(gs.fill_rgb, c->color, sizeof(gs.fill_rgb));
            memcpy(gs.stroke_rgb, c->color, sizeof(gs.stroke_rgb));
            gs.sin_color = c->incoloro;
            if (ejes) memcpy(gs.clip_ruta, b, sizeof(gs.clip_ruta));
            gs.clip_ajeno = !ejes;
            uint8_t *mascara = NULL;
            const double tol = 1e-6;
            if (!(ejes && b[0] <= tol && b[1] <= tol && b[2] >= s->w - tol && b[3] >= s->h - tol)) {
                mascara = (uint8_t *)malloc(npx);
                if (!mascara) {
                    bp_pintura_perdida();
                    goto fin;
                }
                memset(mascara, 255, npx);
                bp_rast_clip_path(&borde, gs.ctm, false, mascara, s->w, s->h, num_threads);
                gs.clip_mask = mascara;
                gs.clip_otro = true;
            }
            bp_t3_semilla = &gs;
            const bool parte = c->una || c->trozo; /* s es un trozo de ella, como en una ventana */
            const bp_vt_cajas cajas = parte ? (bp_vt_cajas){{0.0}, {0.0}} : bp_vt_aparte(NULL);
            const bp_vt_medidas ventana = bp_vt_entrar(parte ? s : NULL);
            bp_exec_content_stream(doc, arena, datos, len, c->res, gs.ctm, s, num_threads, depth + 1);
            bp_vt = ventana;
            if (!parte) bp_vt_volver(&cajas);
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
    bp_patron_px_soltar(g->s[i].px);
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
    const bool forma = bp_ko_solo_forma();
    for (int i = g->n - 1; i >= 0 && obj > 0; i--) {
        bp_patron_sup *s = &g->s[i];
        if (s->obj_num == obj && s->w == w && s->h == h && s->res == res && s->muestras == muestras && s->una == c->una && s->forma == forma &&
            memcmp(s->entera, c->entera, sizeof(s->entera)) == 0 &&
            s->m.a == m.a && s->m.b == m.b && s->m.c == m.c && s->m.d == m.d && s->m.e == m.e && s->m.f == m.f &&
            memcmp(s->color, c->color, sizeof(s->color)) == 0 && (!s->quedada || (!bp_patron_pila && s->depth == depth)) &&
            bp_rt_reutilizar(s->rt_gasto)) {
            s->uso = ++g->uso;
            return s;
        }
    }
    const int64_t rt_antes = bp_rt_cupo.pintura;
    const unsigned usos = bp_cupo.usos;
    const size_t n = (size_t)w * (size_t)h;
    size_t len = 0;
    uint8_t *datos = bp_decode_contenido(doc, arena, c->stm, &len);
    bp_patron_px *px = (bp_patron_px *)calloc(1, sizeof(*px) + n * 4u * sizeof(float));
    bp_surface s = {w, h, px ? px->rgba : NULL, false, NULL, muestras};
    bool bien = px != NULL;
    if (!bien) bp_pintura_dudosa();
    if (bien && datos && len > 0) {
        /* Las filas de la celda se estrenan a la vez, como las de la página. */
        if (num_threads > 1) bp_memoria_partir(s.rgba, n * 4u * sizeof(float));
        const bp_patron_en_curso yo = {obj, bp_patron_pila};
        bp_patron_pila = &yo;
        bp_mg_libro.mal = true;
        bien = bp_patron_pintar(doc, arena, c, datos, len, m, &s, reducida, num_threads, depth);
        bp_patron_pila = yo.padre;
    }
    free(datos);
    if (!bien || !bp_patron_sitio(g, n * 4u * sizeof(float))) {
        free(px);
        return NULL;
    }
    px->usos = 1;
    bp_patron_sup *r = &g->s[g->n++];
    *r = (bp_patron_sup){obj, w, h, res, m, muestras, {c->color[0], c->color[1], c->color[2]}, px,
                         bp_rt_gasto(rt_antes), ++g->uso, depth, obj > 0 && !c->heredados && !bp_patron_pila && usos == bp_cupo.usos, false,
                         c->una, false, forma, {c->entera[0], c->entera[1], c->entera[2], c->entera[3]}};
    g->bytes += n * 4u * sizeof(float);
    return r;
}

/* El color medio de una superficie, premultiplicado. */
static void bp_patron_color_medio(const bp_patron_sup *s, float media[4]) {
    const size_t n = (size_t)s->w * (size_t)s->h;
    double t[4] = {0.0, 0.0, 0.0, 0.0};
    for (size_t i = 0; i < n; i++) {
        const float *p = s->px->rgba + i * 4u;
        for (int e = 0; e < 3; e++) t[e] += (double)p[e] * (double)p[3];
        t[3] += (double)p[3];
    }
    for (int e = 0; e < 4; e++) media[e] = (float)(t[e] / (double)n);
}

/* v en píxeles enteros, sin que el error se note tras n repeticiones; 0 si no lo es. */
static int bp_patron_entero(double v, double n) {
    double r = floor(v + 0.5);
    return r >= 1.0 && r < 1e9 && fabs(v - r) * n < 0.01 ? (int)r : 0;
}

/* Un mosaico listo para pintarse por filas en la zona [x0, x1) x [y0, y1) del dispositivo: qué píxeles o qué muestras de su superficie
 * tocan a cada uno. Cada fila se puede hacer en un hilo distinto y sin las demás. */
typedef struct bp_patron_filas {
    bp_patron_px *px;  /* los de la superficie, de w x h */
    const float *rgba;
    int w, h;
    int x0, y0, x1, y1;
    bool copia;        /* el píxel (x0 + i, y0 + j) es el (fx + i, fy + j) de la superficie, que se repite; si no, media de muestras */
    int fx, fy;
    int lado;          /* lado x lado muestras por píxel */
    bool lisa;         /* todas valen media */
    float media[4];
    uint32_t dux, dvx; /* vueltas de la superficie por píxel de la fila, en u y en v */
    uint32_t *fases;   /* por fila de la zona, las vueltas de las muestras de su primer píxel: las u y luego las v */
    uint32_t *col;     /* con la rejilla en los ejes, dónde empieza en la fila de la superficie cada muestra de cada columna; o NULL */
} bp_patron_filas;

/* Fracción de vuelta de v en 32 bits: las sumas dan la vuelta solas. */
static inline uint32_t bp_patron_fase(double v) {
    return (uint32_t)(uint64_t)((v - floor(v)) * 4294967296.0);
}

static inline uint32_t bp_patron_texel(uint32_t fase, int n) {
    return (uint32_t)(((uint64_t)fase * (uint64_t)n) >> 32);
}

typedef float bp_patron_v4 __attribute__((vector_size(16)));

/* Suma a a el texel p, premultiplicado: una muestra detrás de otra, sin que el compilador las agrupe según el bucle de quien llama. */
static inline __attribute__((always_inline)) void bp_patron_sumar(bp_patron_v4 *a, const float *p) {
    bp_patron_v4 t;
    memcpy(&t, p, sizeof(t));
    const bp_patron_v4 m = {p[3], p[3], p[3], 1.0f};
    bp_patron_v4 u = t * m;
    BP_PRODUCTO_SUELTO(u);
    *a += u;
    BP_FIJARF(*a);
}

/* La media de las muestras de un píxel, con los colores sin premultiplicar. */
static inline __attribute__((always_inline)) void bp_patron_media(const bp_patron_v4 *a, int nq, float *d) {
    float s[4];
    memcpy(s, a, sizeof(s));
    if (s[3] <= 1e-6f) {
        memset(d, 0, 4u * sizeof(float));
        return;
    }
    const float inv = BP_INVERSOF(s[3]);
    d[0] = BP_ENTREF(s[0], inv);
    d[1] = BP_ENTREF(s[1], inv);
    d[2] = BP_ENTREF(s[2], inv);
    d[3] = s[3] * (1.0f / (float)nq);
}

/* En d, los n píxeles desde el x de la fila y de la zona, RGBA recto. */
static void bp_patron_fila(const bp_patron_filas *q, int y, int x, int n, float *d) {
    if (q->copia) {
        const float *fila = q->rgba + (size_t)(((int64_t)q->fy + y) % q->h) * (size_t)q->w * 4u;
        for (int k = (int)(((int64_t)q->fx + x) % q->w); n > 0; k = 0) {
            const int m = q->w - k < n ? q->w - k : n;
            memcpy(d, fila + (size_t)k * 4u, (size_t)m * 4u * sizeof(float));
            d += (size_t)m * 4u;
            n -= m;
        }
        return;
    }
    const int lado = q->lado, nq = lado * lado;
    if (q->lisa) {
        const float t = (float)nq;
        const bp_patron_v4 a = {t * q->media[0], t * q->media[1], t * q->media[2], t * q->media[3]};
        for (int i = 0; i < n; i++, d += 4) bp_patron_media(&a, nq, d);
        return;
    }
    const uint32_t *fase = q->fases + (size_t)y * (size_t)(2 * nq);
    if (q->col) {
        const float *fila[4];
        for (int k = 0; k < lado; k++) fila[k] = q->rgba + (size_t)bp_patron_texel(fase[nq + k * lado], q->h) * (size_t)q->w * 4u;
        const uint32_t *c = q->col + (size_t)x * (size_t)lado;
        for (int i = 0; i < n; i++, d += 4, c += lado) {
            bp_patron_v4 a = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int k = 0; k < lado; k++) {
                for (int e = 0; e < lado; e++) bp_patron_sumar(&a, fila[k] + c[e]);
            }
            bp_patron_media(&a, nq, d);
        }
        return;
    }
    uint32_t fu[16], fv[16];
    for (int k = 0; k < nq; k++) {
        fu[k] = fase[k] + (uint32_t)x * q->dux;
        fv[k] = fase[nq + k] + (uint32_t)x * q->dvx;
    }
    for (int i = 0; i < n; i++, d += 4) {
        bp_patron_v4 a = {0.0f, 0.0f, 0.0f, 0.0f};
        for (int k = 0; k < nq; k++) {
            bp_patron_sumar(&a, q->rgba + ((size_t)bp_patron_texel(fv[k], q->h) * (size_t)q->w + bp_patron_texel(fu[k], q->w)) * 4u);
            fu[k] += q->dux;
            fv[k] += q->dvx;
        }
        bp_patron_media(&a, nq, d);
    }
}

#define BP_PATRON_TRAMO 256 /* píxeles de una fila que se hacen y se componen juntos; múltiplo de 4, como el compositor */

/* En una rejilla alineada, toda la fila lee las mismas cuatro filas de la celda. Si se van a leer varias
 * veces, mirar sus alfas una vez: -1 si están vacías, 1 si son opacas y 0 si hace falta el cálculo normal. */
static int bp_patron_alfas(const bp_patron_filas *q, int y, const float *f[4]) {
    if (!q->col || q->lado != 4 || (unsigned)q->w > 2u * (unsigned)(q->x1 - q->x0)) return 0;
    const uint32_t *fv = q->fases + (size_t)y * 32u + 16u;
    for (int k = 0; k < 4; k++)
        f[k] = q->rgba + (size_t)bp_patron_texel(fv[4 * k], q->h) * (size_t)q->w * 4u;
    const float a = f[0][3];
    if (a != 0.0f && a != 1.0f) return 0;
    for (int k = 0; k < 4; k++) {
        int igual = 1;
        for (int i = 0; i < q->w; i++) igual &= f[k][4 * i + 3] == a;
        if (!igual) return 0;
    }
    return a == 0.0f ? -1 : 1;
}

/* La misma suma que en bp_patron_fila, de izquierda a derecha y de arriba abajo. Con alfa uno se
 * puede omitir el producto de cada muestra. Ni al desenrollar el bucle se pueden reagrupar las sumas. */
static void bp_patron_opaca(const float *const f[4], const uint32_t *c, int n, float *d) {
    for (int i = 0; i < n; i++, d += 4, c += 4) {
        bp_patron_v4 a = {0.0f, 0.0f, 0.0f, 0.0f};
        for (int k = 0; k < 4; k++) {
            for (int e = 0; e < 4; e++) {
                bp_patron_v4 t;
                memcpy(&t, f[k] + c[e], sizeof(t));
                a += t;
                BP_FIJARF(a);
                BP_PRODUCTO_SUELTO(a);
            }
        }
        a *= 1.0f / 16.0f;
        memcpy(d, &a, sizeof(a));
    }
}

/* De dieciséis en dieciséis para no partir ningún grupo de cuatro del compositor. Los bordes se
 * componen con su máscara, los interiores sin ella y fuera del recorte no se toman muestras. */
static inline int bp_patron_cobertura(const uint8_t *c, int n) {
    if (n >= 16) {
        uint64_t a, b;
        memcpy(&a, c, sizeof(a));
        memcpy(&b, c + 8, sizeof(b));
        return !(a | b) ? 0 : (a & b) == UINT64_MAX ? 1 : 2;
    }
    unsigned todo = 255, algo = 0;
    for (int i = 0; i < n; i++) {
        todo &= c[i];
        algo |= c[i];
    }
    return !algo ? 0 : todo == 255 ? 1 : 2;
}

/* Las filas [Y0, Y1) de surf con el mosaico q encima: con lo que deja clip, el alfa y el modo de fusión. clip
 * empieza en la esquina de la zona de q y tiene paso bytes por fila; NULL: lo deja todo. */
static void bp_patron_pintar_filas(const bp_patron_filas *q, const uint8_t *clip, size_t paso, float alfa, bp_blend_mode bm, bp_surface *surf,
                                   int Y0, int Y1) {
    float px[BP_PATRON_TRAMO * 4], lum[BP_PATRON_TRAMO];
    if (Y0 < q->y0) Y0 = q->y0;
    if (Y1 > q->y1) Y1 = q->y1;
    for (int y = Y0; y < Y1; y++) {
        const float *filas[4];
        int clase = 0;
        bool mirada = false;
        for (int sig = q->x0; sig < q->x1;) {
            const int x = sig;
            int n = q->x1 - x < BP_PATRON_TRAMO ? q->x1 - x : BP_PATRON_TRAMO;
            const size_t i = (size_t)y * (size_t)surf->w + (size_t)x;
            const uint8_t *c = clip ? clip + (size_t)(y - q->y0) * paso + (size_t)(x - q->x0) : NULL;
            const int cobertura = c ? bp_patron_cobertura(c, n) : 1;
            for (int k = 16; c && k < n; k += 16) {
                if (bp_patron_cobertura(c + k, n - k) != cobertura) n = k;
            }
            sig += n;
            if (!cobertura) continue;
            if (!mirada) {
                clase = bp_patron_alfas(q, y - q->y0, filas);
                if (clase < 0) break;
                mirada = true;
            }
            if (clase > 0) {
                const bool tapa = cobertura == 1 && alfa == 1.0f && bm == BP_BM_NORMAL && !surf->premul;
                bp_patron_opaca(filas, q->col + (size_t)(x - q->x0) * 4u, n, tapa ? surf->rgba + i * 4u : px);
                if (tapa) continue;
            } else {
                bp_patron_fila(q, y - q->y0, x - q->x0, n, px);
            }
            for (int k = 0; k < n && cobertura == 2; k++) lum[k] = (float)c[k] * (1.0f / 255.0f);
            bp_surface d = *surf;
            d.w = n;
            d.h = 1;
            d.rgba = surf->rgba + i * 4u;
            const bp_surface s = {n, 1, px, false, NULL, 0.0f};
            bp_composite_surface_offset(&d, &s, 0, 0, cobertura == 1 ? NULL : lum, alfa, bm, 1);
        }
    }
}

typedef struct bp_patron_reparto {
    const bp_patron_filas *q;
    float *zona; /* o las filas sin componer */
    const uint8_t *clip; /* desde la esquina de la zona, con el paso de surf */
    float alfa;
    bp_blend_mode bm;
    bp_surface *surf;
    int sig; /* la siguiente fila de la zona */
} bp_patron_reparto;

static void *bp_patron_obrero(void *arg) {
    bp_patron_reparto *r = (bp_patron_reparto *)arg;
    const bp_patron_filas *q = r->q;
    const int w = q->x1 - q->x0, h = q->y1 - q->y0;
    for (;;) {
        const int y0 = __atomic_fetch_add(&r->sig, 16, __ATOMIC_RELAXED), y1 = h - y0 < 16 ? h : y0 + 16;
        if (y0 >= h) return NULL;
        if (!r->zona) bp_patron_pintar_filas(q, r->clip, (size_t)r->surf->w, r->alfa, r->bm, r->surf, q->y0 + y0, q->y0 + y1);
        for (int y = y0; r->zona && y < y1; y++) bp_patron_fila(q, y, 0, w, r->zona + (size_t)y * (size_t)w * 4u);
    }
}

/* Todas las filas de q, entre los hilos: en r->zona o, sin ella, compuestas en r->surf. */
static void bp_patron_repartir(bp_patron_reparto *r, int num_threads) {
    const int w = r->q->x1 - r->q->x0, h = r->q->y1 - r->q->y0;
    int nt = (size_t)w * (size_t)h < 16384u ? 1 : num_threads;
    if (nt > (h + 15) / 16) nt = (h + 15) / 16;
    if (nt > 64) nt = 64;
    if (nt > 1) bp_lanzar(bp_patron_obrero, r, 0, nt);
    else (void)bp_patron_obrero(r);
}

/* La caja de un relleno en la página entera, pag, desde la esquina de esta, que en la superficie del relleno cae en esq. */
static void bp_patron_caja_pagina(const bp_pat_pagina *pag, const int esq[2], int c[4]) {
    c[0] = (int)floor(pag->x0) - esq[0];
    c[1] = (int)floor(pag->y0) - esq[1];
    c[2] = (int)ceil(pag->x1) - esq[0];
    c[3] = (int)ceil(pag->y1) - esq[1];
}

/* bp_patron_superficie en una ventana, cuando la superficie, con la esquina en (zx, zy) de la página, es solo un trozo de la que se
 * pintaría con la página entera, de caja entera: lo de dentro tiene que decidir lo mismo que allí (qué otros patrones van por muestras,
 * por ejemplo). Con entera NULL no lo es. */
static const bp_patron_sup *bp_patron_trozo(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, int w, int h, float muestras,
                                            int zx, int zy, const int *entera, const int esq[2], int num_threads, int depth) {
    if (!entera || bp_vt.w <= 0) return bp_patron_superficie(doc, arena, c, m, w, h, muestras, false, num_threads, depth);
    bp_patron_celda parte = *c;
    parte.trozo = true;
    bp_vt_cajas antes;
    memcpy(antes.entera, bp_c1_entera, sizeof(antes.entera));
    memcpy(antes.pagina, bp_c1_pagina, sizeof(antes.pagina));
    for (int k = 0; k < 4; k++) {
        parte.entera[k] = entera[k] - (k & 1 ? zy : zx);
        bp_c1_pagina[k] += parte.entera[k & 1] - esq[k & 1];
        bp_c1_entera[k] = parte.entera[k];
    }
    const bp_patron_sup *s = bp_patron_superficie(doc, arena, &parte, m, w, h, muestras, false, num_threads, depth);
    bp_vt_volver(&antes);
    return s;
}

/* En un eje en el que la página repite un periodo de P píxeles desde o, y la zona [x0, x1) de una ventana no: el periodo en el que cae, en
 * [*a, *b), o false si toca dos. */
static bool bp_patron_en_un_periodo(double o, int P, int x0, int x1, int *a, int *b) {
    const double k = floor((x0 - o) / P);
    if (k != floor((x1 - 1 - o) / P)) return false;
    *a = (int)(o + k * P);
    *b = *a + P;
    return true;
}

/* Lo mismo con una superficie de lado píxeles desde x0: si cae en uno solo, el trozo que ve de él, *w píxeles desde *z. */
static bool bp_patron_visto(double o, int P, int x0, int lado, int *z, int *w) {
    int a, b;
    if (lado <= 0 || !bp_patron_en_un_periodo(o, P, x0, x0 + lado, &a, &b)) return false;
    *z = x0;
    *w = lado;
    return true;
}

/* Rejilla de píxeles enteros en los ejes: pinta un periodo (o, en un eje cuyo periodo no cabe en la zona de q, la zona), que se
 * repite. En una ventana, con pag, si cabe se mira en la zona que tendría el relleno en la página, y el periodo se pinta aunque sea mayor que
 * la ventana, hasta BP_PATRON_PERIODO píxeles; en un eje en el que toda la superficie, de sw x sh, cae en el mismo, solo lo que se ve de él: es
 * igual para todos sus rellenos, que lo aprovechan. false si la rejilla no es así o no se puede. */
#define BP_PATRON_PERIODO 262144.0
static bool bp_patron_periodo(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, float muestras, bp_patron_filas *q,
                              const bp_pat_pagina *pag, const int esq[2], int sw, int sh, int num_threads, int depth) {
    const bool recta = m.b == 0.0 && m.c == 0.0, girada = m.a == 0.0 && m.d == 0.0;
    if (!recta && !girada) return false;
    const int dw = q->x1 - q->x0, dh = q->y1 - q->y0;
    const double px = recta ? fabs(m.a) * c->xs : fabs(m.c) * c->ys;
    const double py = recta ? fabs(m.d) * c->ys : fabs(m.b) * c->xs;
    double b[4];
    bp_patron_caja_dev(m, c->bx0, c->by0, c->bx0 + c->xs, c->by0 + c->ys, b);
    int en[4] = {q->x0, q->y0, q->x1, q->y1}, *entera = NULL;
    if (pag) bp_patron_caja_pagina(pag, esq, en);
    const double lejos_x = (fabs(b[0]) + en[2]) / px + 1.0, lejos_y = (fabs(b[1]) + en[3]) / py + 1.0;
    const int P = bp_patron_entero(px, lejos_x), Q = bp_patron_entero(py, lejos_y);
    if (P == 0 || Q == 0 || fabs(b[0]) > 1e9 || fabs(b[1]) > 1e9) return false;
    const double ox = floor(b[0] + 0.5), oy = floor(b[1] + 0.5);
    if (fabs(b[0] - ox) > 1e-3 || fabs(b[1] - oy) > 1e-3) return false;

    bool rep_x = P < dw, rep_y = Q < dh;
    int zx = q->x0, zy = q->y0, zw = dw, zh = dh, vx = 0, vy = 0;
    if (pag) {
        const bool en_x = P < en[2] - en[0], en_y = Q < en[3] - en[1]; /* en la página */
        const double suyos = (double)(en_x ? P : en[2] - en[0]) * (en_y ? Q : en[3] - en[1]);
        if (suyos <= BP_PATRON_PERIODO) {
            rep_x = en_x && !bp_patron_visto(ox, P, -esq[0], sw, &zx, &zw);
            rep_y = en_y && !bp_patron_visto(oy, Q, -esq[1], sh, &zy, &zh);
        }
        const bool uno_x = rep_x || !en_x || bp_patron_en_un_periodo(ox, P, q->x0, q->x1, &en[0], &en[2]);
        const bool uno_y = rep_y || !en_y || bp_patron_en_un_periodo(oy, Q, q->y0, q->y1, &en[1], &en[3]);
        /* el trozo se pinta en el primer periodo, que es el que pinta la página: con las mismas celdas y los mismos redondeos */
        if (en_x && uno_x) vx = (rep_x ? 0 : en[0] - (int)ox), en[2] = (en[0] = (int)ox) + P;
        if (en_y && uno_y) vy = (rep_y ? 0 : en[1] - (int)oy), en[3] = (en[1] = (int)oy) + Q;
        if (uno_x && uno_y && !(rep_x && rep_y)) entera = en;
    }
    if (rep_x) zx = (int)ox, zw = P;
    if (rep_y) zy = (int)oy, zh = Q;
    bp_mat ms = m;
    ms.e -= (double)(zx - vx);
    ms.f -= (double)(zy - vy);
    const bp_patron_sup *s = bp_patron_trozo(doc, arena, c, ms, zw, zh, muestras, zx - vx, zy - vy, entera, esq, num_threads, depth);
    if (!s) return false;
    q->copia = true;
    q->px = s->px;
    q->rgba = s->px->rgba;
    q->w = s->w;
    q->h = s->h;
    q->fx = (int)(((int64_t)q->x0 - zx) % s->w);
    if (q->fx < 0) q->fx += s->w;
    q->fy = (int)(((int64_t)q->y0 - zy) % s->h);
    if (q->fy < 0) q->fy += s->h;
    return true;
}

/* Medida de una superficie dentro de otro patrón: con cuatro cifras binarias, para que las de los distintos caminos por los
 * que se llega a él coincidan. */
static int bp_patron_redonda(int n) {
    int p = 1;
    while (n > 16 * p) p *= 2;
    return (n + p - 1) / p * p;
}

/* Cuánto se amplía cada lado de una celda de cw x ch píxeles. Una muy estrecha y tan larga que no cabe, menos a lo largo: pintadas una a
 * una (bp_patron_directo) se verían muchas más de BP_PATRON_TESELAS. false si no cabe ni así. */
static bool bp_patron_escalas(double cw, double ch, float muestras, double *kw, double *kh) {
    const double quiero = fmax(BP_PATRON_MUESTRAS / fmax((double)muestras, 1.0), 1.0);
    const double k = fmin(quiero, sqrt((bp_patron_pila ? 0.0625 : 1.0) * BP_PATRON_TEXELES / (cw * ch)));
    *kw = *kh = k;
    if (k >= 0.5 * quiero && !(k * cw > BP_PATRON_LADO || k * ch > BP_PATRON_LADO)) return true;
    *kw = fmin(quiero, BP_PATRON_LADO / cw);
    *kh = fmin(quiero, BP_PATRON_LADO / ch);
    return quiero * fmin(cw, ch) <= BP_PATRON_REDUCIDA && *kw >= 1.0 && *kh >= 1.0;
}

/* Cualquier rejilla: un periodo ampliado (o la celda reducida), por muestras. En desde, la columna en la que empieza el relleno,
 * que en una ventana es otra que la de z. false si la superficie ampliada no cabe o no se puede pintar. */
static bool bp_patron_muestreo(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, bp_mat inv, float muestras,
                               bp_patron_filas *z, int desde, bool reducida, int num_threads, int depth) {
    BP_EN_ORDEN
    const double cw = c->xs * hypot(m.a, m.b), ch = c->ys * hypot(m.c, m.d);
    int w = BP_PATRON_REDUCIDA, h = BP_PATRON_REDUCIDA;
    if (!reducida) {
        double kw, kh;
        if (!bp_patron_escalas(cw, ch, muestras, &kw, &kh)) return false;
        w = (int)fmax(ceil(kw * cw * (1.0 - 1e-9)), w); /* sin que el redondeo haga crecer las de una cadena */
        h = (int)fmax(ceil(kh * ch * (1.0 - 1e-9)), h);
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
    bp_patron_filas q = *z;
    const int dw = q.x1 - q.x0, dh = q.y1 - q.y0;
    q.copia = false;
    q.px = s->px;
    q.rgba = s->px->rgba;
    q.w = w;
    q.h = h;
    /* del dispositivo a vueltas de la superficie */
    const double ixs = BP_INVERSO(c->xs), iys = BP_INVERSO(c->ys);
    const double ux = BP_ENTRE(sx * inv.a, c->xs, ixs), uy = BP_ENTRE(sx * inv.c, c->xs, ixs);
    const double vx = BP_ENTRE(sy * inv.b, c->ys, iys), vy = BP_ENTRE(sy * inv.d, c->ys, iys);
    q.dux = bp_patron_fase(ux);
    q.dvx = bp_patron_fase(vx);
    q.lisa = cw <= 0.5 && ch <= 0.5; /* varias celdas por píxel: las muestras podrían caer todas en un sitio */
    if (q.lisa) bp_patron_color_medio(s, q.media);
    /* en una grande que ya se va a promediar basta con 2 x 2 */
    q.lado = muestras > 1.0f && (double)dw * dh > BP_PATRON_TEXELES / 16.0 ? 2 : 4;
    const int lado = q.lado, nq = lado * lado;
    q.fases = !q.lisa && dh > 0 ? (uint32_t *)malloc((size_t)dh * (size_t)(2 * nq) * sizeof(uint32_t)) : NULL;
    const int filas = q.fases ? dh : 0;
    /* Todas aquí, en este orden y sin salir antes: con una muestra justo entre dos téxeles elige el último bit, y con -ffast-math este
     * depende de los bucles y las salidas que haya alrededor de la cuenta. */
    for (int y = 0; y < filas; y++) {
        uint32_t *fu = q.fases + (size_t)y * (size_t)(2 * nq), *fv = fu + nq;
        for (int k = 0; k < nq; k++) {
            double px = desde + (k % lado + 0.5) / lado, py = q.y0 + y + (k / lado + 0.5) / lado;
            fu[k] = bp_patron_fase(ux * px + uy * py + BP_ENTRE(sx * (inv.e - c->bx0), c->xs, ixs));
            fv[k] = bp_patron_fase(vx * px + vy * py + BP_ENTRE(sy * (inv.f - c->by0), c->ys, iys));
        }
    }
    if (!q.lisa && filas < dh) return false;
    for (int y = 0; y < filas && q.x0 != desde; y++) {
        uint32_t *fu = q.fases + (size_t)y * (size_t)(2 * nq);
        for (int k = 0; k < nq; k++) {
            fu[k] += (uint32_t)(q.x0 - desde) * q.dux;
            fu[nq + k] += (uint32_t)(q.x0 - desde) * q.dvx;
        }
    }
    /* con la rejilla en los ejes, la columna no depende de la fila, ni la fila de la columna */
    q.col = q.fases && uy == 0.0 && vx == 0.0 && dw > 0 ? (uint32_t *)malloc((size_t)dw * (size_t)lado * sizeof(uint32_t)) : NULL;
    for (int e = 0; e < lado && q.col; e++) {
        for (int x = 0; x < dw; x++) q.col[(size_t)x * (size_t)lado + (size_t)e] = bp_patron_texel(q.fases[e] + (uint32_t)x * q.dux, w) * 4u;
    }
    *z = q;
    return true;
}

/* Sin rejilla que repetir: cada celda visible en su sitio. */
static bool bp_patron_directo(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, float muestras, bp_patron_filas *q,
                              const bp_pat_pagina *pag, const int esq[2], int num_threads, int depth) {
    m.e -= (double)q->x0;
    m.f -= (double)q->y0;
    int en[4];
    if (pag) bp_patron_caja_pagina(pag, esq, en);
    const bp_patron_sup *s = bp_patron_trozo(doc, arena, c, m, q->x1 - q->x0, q->y1 - q->y0, muestras, q->x0, q->y0, pag ? en : NULL, esq,
                                             num_threads, depth);
    if (!s) return false;
    q->copia = true;
    q->px = s->px;
    q->rgba = s->px->rgba;
    q->w = s->w;
    q->h = s->h;
    q->fx = q->fy = 0;
    return true;
}

/* La caja en el dispositivo de path, por m, si es un solo rectángulo en los ejes y nada más: tampoco algo que se haya quitado por
 * caer fuera de la superficie, que en una ventana mayor estaría. */
static bool bp_patron_rectangulo(const bp_path *path, bp_mat m, double c[4]) {
    if (path->sub_len != 1 || path->pt_len > 5 || path->falta || path->por_aplanar) return false;
    const bp_pt *q = &path->pts[path->subs[0].start];
    const int n = BP_SUB_COUNT(&path->subs[0]);
    if (n != 4 && !(n == 5 && q[4].x == q[0].x && q[4].y == q[0].y)) return false;
    if (!bp_rs_de_ejes(path, m)) return false;
    bp_path_bbox_dev(path, m, &c[0], &c[1], &c[2], &c[3]);
    return true;
}

/* Devuelve a los píxeles que parten los lados de la celda, de caja d en la superficie, la opacidad que les quita el dibujo si acaba
 * justo ahí: el relleno no sale de la celda y ya cuenta lo que cubre de ellos. Con a en un píxel cubierto en c, es la del vecino de
 * dentro si está entre a (el dibujo sigue fuera) y a / c (acaba en el lado). */
static void bp_patron_orillas(float *rgba, int w, int h, const double d[4]) {
    for (int k = 0; k < 4; k++) {
        const bool filas = k & 1;
        const double e = floor(d[k]), c = k < 2 ? e + 1.0 - d[k] : d[k] - e;
        const int n = filas ? h : w, otros = filas ? w : h;
        if (!(c > 1e-3 && c < 1.0 - 1e-6) || !(e >= 0.0 && e < (double)n)) continue;
        const ptrdiff_t paso = filas ? (ptrdiff_t)w * 4 : 4, sigue = filas ? 4 : (ptrdiff_t)w * 4;
        const int j = (int)e, v = k < 2 ? j + 1 : j - 1;
        if (v < 0 || v >= n) continue;
        float *p = rgba + (ptrdiff_t)j * paso + 3;
        for (int q = 0; q < otros; q++, p += sigue) *p = bp_clampf(p[(v - j) * paso], *p, fminf(*p / (float)c, 1.0f));
    }
}

/* Un rectángulo, de caja f en el dispositivo (con los recortes rectangulares, y sin cortarla a la superficie), dentro de una sola celda
 * y con buena parte de ella, de un patrón que la página no usa en más rellenos: no hay rejilla que repetir ni junta que cuidar, y su
 * contenido se pinta a la resolución de la página en vez de ampliado. Lo que decide no depende de la superficie, para que una ventana
 * dé lo mismo que la página; los límites no son números redondos por lo mismo, que ningún redondeo caiga a un lado en una y al otro en
 * la otra. En rellenos pequeños compensa pintar la celda una vez y guardarla; con imágenes o formularios, siempre ampliada. Las celdas
 * más grandes ya se pintan en su sitio (bp_patron_directo). m, f y q se miden desde la esquina de la página, que en surf cae en esq. */
#define BP_PATRON_UNA_LADO  61.7
#define BP_PATRON_UNA_PARTE 0.2371
#define BP_PATRON_UNA_SALE  0.045 /* px: los re cercanos a la superficie llegan en dieciseisavos */
#define BP_PATRON_UNA_CANTO 1.37e-6 /* px: lo que baila en el redondeo un lado que cae en el canto de un píxel */
static bool bp_patron_una(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, bp_mat inv, const double *f,
                          const int esq[2], const bp_val *resources, const bp_surface *surf, bp_patron_filas *q, int num_threads, int depth) {
    if (!f || depth != 0 || bp_patron_pila || m.b != 0.0 || m.c != 0.0) return false;
    const double cw = c->xs * fabs(m.a), ch = c->ys * fabs(m.d);
    if (!(cw >= BP_PATRON_UNA_LADO) || !(ch >= BP_PATRON_UNA_LADO) || !(4.0 * cw * ch <= BP_PATRON_TEXELES) ||
        !(fabs(c->bx1 - c->bx0 - c->xs) <= 1e-6 * c->xs) || !(fabs(c->by1 - c->by0 - c->ys) <= 1e-6 * c->ys) ||
        !((f[2] - f[0]) * (f[3] - f[1]) >= BP_PATRON_UNA_PARTE * cw * ch))
        return false;
    const bp_val *xo = c->res ? bp_dict_get_resolved(doc, arena, c->res, "XObject") : NULL;
    if (xo && xo->type == BP_VAL_DICT && xo->u.dict.len > 0) return false;
    double x, y, d[4];
    bp_mat_apply(inv, 0.5 * (f[0] + f[2]), 0.5 * (f[1] + f[3]), &x, &y);
    x = floor((x - c->bx0) / c->xs) * c->xs;
    y = floor((y - c->by0) / c->ys) * c->ys;
    bp_patron_caja_dev(m, c->bx0 + x, c->by0 + y, c->bx1 + x, c->by1 + y, d);
    for (int k = 0; k < 2; k++)
        if (!(f[k] >= d[k] - BP_PATRON_UNA_SALE) || !(f[k + 2] <= d[k + 2] + BP_PATRON_UNA_SALE)) return false;
    if (!bp_patron_uso_unico(doc, arena, resources, c->stm->u.stream.obj_num)) return false;

    /* la celda y, si el rectángulo se sale por el redondeo, sus píxeles; de la superficie, uno más para bp_patron_orillas. La caja de q sale de
     * los mismos lados medidos en la superficie, que en una ventana pueden caer al otro lado del canto. */
    const double u = BP_PATRON_UNA_CANTO;
    const double e[4] = {floor(fmin(d[0] + 1e-3, f[0] - u)), floor(fmin(d[1] + 1e-3, f[1] - u)), ceil(fmax(d[2] - 1e-3, f[2] + u)),
                         ceil(fmax(d[3] - 1e-3, f[3] + u))};
    const int x0 = (int)fmax(e[0], -1.0 - esq[0]), x1 = (int)fmin(e[2], surf->w + 1.0 - esq[0]);
    const int y0 = (int)fmax(e[1], -1.0 - esq[1]), y1 = (int)fmin(e[3], surf->h + 1.0 - esq[1]);
    if (q->x0 < x0 || q->y0 < y0 || q->x1 > x1 || q->y1 > y1) return false;
    const bp_mat ms = {m.a, 0.0, 0.0, m.d, m.e + x * m.a - x0, m.f + y * m.d - y0};
    bp_patron_celda sola = *c; /* sin vecinas, y su /BBox un píxel más allá: el borde ya lo pone el relleno */
    sola.una = true;
    sola.xs *= 1e6;
    sola.ys *= 1e6;
    sola.bx0 -= 1.0 / fabs(m.a);
    sola.bx1 += 1.0 / fabs(m.a);
    sola.by0 -= 1.0 / fabs(m.d);
    sola.by1 += 1.0 / fabs(m.d);
    /* lo que la superficie corta de la celda no cambia lo que queda: se dibuja como un trozo de la celda entera */
    double pagina[4], entera[4];
    const bp_vt_medidas ventana = bp_vt;
    memcpy(pagina, bp_c1_pagina, sizeof(pagina));
    memcpy(entera, bp_c1_entera, sizeof(entera));
    for (int k = 0; k < 4; k++) {
        bp_c1_pagina[k] -= k & 1 ? y0 + esq[1] : x0 + esq[0];
        bp_c1_entera[k] = e[k] - (k & 1 ? y0 : x0);
    }
    bp_vt = (bp_vt_medidas){x1 - x0, y1 - y0};
    bp_patron_sup *s = (bp_patron_sup *)bp_patron_superficie(doc, arena, &sola, ms, x1 - x0, y1 - y0, surf->muestras, false, num_threads, depth);
    bp_vt = ventana;
    memcpy(bp_c1_pagina, pagina, sizeof(pagina));
    memcpy(bp_c1_entera, entera, sizeof(entera));
    if (!s) return false;
    if (!s->orillas) {
        for (int k = 0; k < 4; k++) d[k] -= k & 1 ? y0 : x0;
        bp_patron_orillas(s->px->rgba, s->w, s->h, d);
        s->orillas = true;
    }
    q->copia = true;
    q->px = s->px;
    q->rgba = s->px->rgba;
    q->w = s->w;
    q->h = s->h;
    q->fx = q->x0 - x0;
    q->fy = q->y0 - y0;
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
    *m = bp_mat_mul(bp_pat_acercar(*m, c->xs, c->ys), base);
    c->incoloro = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "PaintType"), 1) == 2;
    if (c->incoloro) memcpy(c->color, color, sizeof(c->color));
    const bp_val *res = bp_dict_get_resolved(doc, arena, dict, "Resources");
    c->heredados = !res || res->type != BP_VAL_DICT;
    c->res = c->heredados ? resources : res;
    return true;
}

/* Un patrón o un formulario de los que usa un relleno. */
typedef struct bp_patron_nodo {
    const bp_val *stm, *res, *dic[2]; /* sus /Pattern y sus /XObject */
    int padre, d, k;
    bool patron;
} bp_patron_nodo;

/* Números de los objetos ya vistos; 0, sitio libre. */
#define BP_PATRON_VISTOS (4 * BP_PATRON_GUARDADAS)

static int *bp_patron_ver(int *t, int obj) {
    uint32_t k = (uint32_t)obj % BP_PATRON_VISTOS;
    while (t[k] != 0 && t[k] != obj) k = (k + 1) % BP_PATRON_VISTOS;
    return &t[k];
}

/* Apunta el patrón obj en g; false si ya estaba, o si no caben más. */
static bool bp_patron_recorrer(bp_patron_guardadas *g, int obj) {
    if (!g->recorridos) g->recorridos = (int *)calloc(BP_PATRON_VISTOS, sizeof(int));
    if (!g->recorridos || g->n_recorridos >= BP_PATRON_VISTOS / 2) return false;
    int *t = bp_patron_ver(g->recorridos, obj);
    if (*t == obj) return false;
    *t = obj;
    g->n_recorridos++;
    return true;
}

/* Al acabarse la profundidad: las celdas reducidas de los patrones encadenados bajo stm, de dentro afuera, que así pintar
 * una no baja más de un nivel. Una vez por patrón en cada relleno de fuera. */
static void bp_patron_reducidas(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_val *resources, int num_threads,
                                int depth) {
    if (!bp_patron_recorrer(bp_patron_mesa, stm->u.stream.obj_num)) return;
    bp_patron_nodo *v = (bp_patron_nodo *)malloc(BP_PATRON_GUARDADAS * sizeof(*v));
    int *orden = (int *)malloc(BP_PATRON_GUARDADAS * sizeof(*orden));
    int *vistos = (int *)calloc(BP_PATRON_VISTOS, sizeof(*vistos));
    int descartados = 0;
    int n = 0, no = 0;
    const bp_val *entra = stm, *res = resources;
    bool patron = true;
    for (int i = -1; v && orden && vistos;) {
        if (entra) {
            bp_patron_nodo *q = &v[n];
            const bp_val *r = bp_dict_get_resolved(doc, arena, entra->u.stream.dict, "Resources");
            *q = (bp_patron_nodo){entra, r && r->type == BP_VAL_DICT ? r : res, {NULL, NULL}, i, 0, 0, patron};
            q->dic[0] = bp_dict_get_resolved(doc, arena, q->res, "Pattern");
            q->dic[1] = bp_dict_get_resolved(doc, arena, q->res, "XObject");
            if (entra->u.stream.obj_num > 0) *bp_patron_ver(vistos, entra->u.stream.obj_num) = entra->u.stream.obj_num;
            i = n++;
            entra = NULL;
        }
        bp_patron_nodo *q = &v[i];
        const bp_val *dic = q->d < 2 ? q->dic[q->d] : NULL;
        if (q->d == 2) {
            orden[no++] = i;
            i = q->padre;
            if (i < 0) break;
        } else if (!dic || dic->type != BP_VAL_DICT || q->k >= dic->u.dict.len) {
            q->d++;
            q->k = 0;
        } else {
            bp_val *h = dic->u.dict.kvs[q->k++].val;
            const int num = h && h->type == BP_VAL_REF ? h->u.ref.num : 0;
            if (num <= 0) continue; /* una corriente siempre es un objeto indirecto */
            int *t = bp_patron_ver(vistos, num);
            if (*t == num) continue; /* sin leerlo otra vez: con recursos heredados, cada nodo recorre los mismos */
            h = bp_resolve(doc, arena, h);
            patron = q->d == 0;
            bool vale = h && h->type == BP_VAL_STREAM && h->u.stream.obj_num == num;
            if (vale && !patron) {
                const bp_val *f = bp_dict_get_resolved(doc, arena, h->u.stream.dict, "Subtype");
                vale = f && f->type == BP_VAL_NAME && strcmp(f->u.str.s, "Form") == 0;
            }
            if (!vale || n == BP_PATRON_GUARDADAS) {
                if (descartados++ < 2 * BP_PATRON_GUARDADAS) *t = num;
                continue;
            }
            res = q->res;
            entra = h;
        }
    }
    for (int i = 0; i < no; i++) {
        const bp_patron_nodo *q = &v[orden[i]];
        if (q->patron) (void)bp_patron_recorrer(bp_patron_mesa, q->stm->u.stream.obj_num);
        static const float negro[3] = {0.0f, 0.0f, 0.0f};
        bp_patron_celda c;
        bp_mat m;
        if (!q->patron || !bp_patron_leer(doc, arena, q->stm, q->res, bp_mat_identity(), negro, &c, &m)) continue;
        if (bp_val_int(bp_dict_get_resolved(doc, arena, q->stm->u.stream.dict, "PaintType"), 1) == 2) continue;
        bp_patron_filas nada = {0};
        (void)bp_patron_muestreo(doc, arena, &c, m, m, 0.0f, &nada, 0, true, num_threads, depth);
    }
    free(vistos);
    free(orden);
    free(v);
}

#define BP_PATRON_FUNDIDA_COSTE 1024 /* de cada celda, en píxeles, además de los suyos y de su contenido */

/* Una muestra de la zona de píxeles w x h, RGBA recto, en premultiplicado: el píxel en que cae, o el del borde. */
static inline void bp_patron_fondo_en(const float *z, int w, int h, double x, double y, float p[4]) {
    const int i = (int)bp_clampd(x, 0.0, w - 1), j = (int)bp_clampd(y, 0.0, h - 1);
    const float *q = z + ((size_t)j * (size_t)w + (size_t)i) * 4u;
    for (int e = 0; e < 3; e++) p[e] = q[e] * q[3];
    p[3] = q[3];
}

/* El patrón c, cuyo contenido tiene modos de fusión, en la zona [x0, x0 + dst->w) x [y0, y0 + dst->h) de una superficie:
 * dst trae lo que hay en ella y se queda con las celdas pintadas encima (11.6.7: el mosaico es un grupo no aislado, así
 * que cada celda ve lo que tiene debajo). Si las celdas se pisan, si solo se ve una o si caen en píxeles enteros, se
 * pintan en su sitio, una detrás de otra. Si no, cada una en una superficie con sus lados, a k veces la resolución y con
 * el fondo ya puesto, y al píxel va la media de lo que cambia en sus muestras: dos vecinas no dejan junta. Lo que
 * cuesta ejecutar una celda se mide en la tercera (cual): la primera puede salir recortada, y paga lo que luego queda guardado.
 * kmax: lo más que puede valer k. false si no hay presupuesto (el de los grupos de la página) para todas, o memoria: dst ya
 * no vale. */
static bool bp_patron_fundido(bp_doc *doc, bp_arena *arena, const bp_patron_celda *c, bp_mat m, bp_surface *dst, int x0,
                              int y0, int num_threads, int depth, double kmax) {
    bp_mat inv;
    const bp_mat m0 = m;
    bool otra_vez = false; /* si, medida la celda, no caben todas ampliadas, a la resolución del destino */
    m.e -= (double)x0;
    m.f -= (double)y0;
    if (!bp_mat_invert(m, &inv)) return false;
    const int w = dst->w, h = dst->h;
    const size_t n = (size_t)w * (size_t)h;
    double u[4], i0, i1, j0, j1;
    bp_patron_caja_dev(inv, 0.0, 0.0, w, h, u);
    bp_patron_celdas(u[0], u[2], c->bx0, c->bx1, c->xs, &i0, &i1);
    bp_patron_celdas(u[1], u[3], c->by0, c->by1, c->ys, &j0, &j1);
    if (i0 > i1 || j0 > j1) return true;
    const double nc = (i1 - i0 + 1.0) * (j1 - j0 + 1.0), bw = c->bx1 - c->bx0, bh = c->by1 - c->by0;
    if (!(nc <= 65536.0)) return false;
    /* más lejos, los números de las celdas y sus cajas pierden los decimales */
    if (!(fmax(fabs(i0), fabs(i1)) <= 1e9) || !(fmax(fabs(j0), fabs(j1)) <= 1e9) || !(fmax(fabs(c->bx0), fabs(c->bx1)) <= 1e9) ||
        !(fmax(fabs(c->by0), fabs(c->by1)) <= 1e9)) return false;

    const bool ejes = (m.b == 0.0 && m.c == 0.0) || (m.a == 0.0 && m.d == 0.0);
    double b[4], p[4];
    bp_patron_caja_dev(m, c->bx0, c->by0, c->bx1, c->by1, b);
    bp_patron_caja_dev(m, 0.0, 0.0, c->xs, c->ys, p);
    bool enteros = ejes;
    for (int k = 0; k < 4; k++) enteros = enteros && fabs(b[k] - floor(b[k] + 0.5)) < 1e-3 &&
                                          fabs(p[k] - floor(p[k] + 0.5)) * 65536.0 < 0.01;
    const bool pisadas = bw > c->xs * (1.0 + 1e-6) || bh > c->ys * (1.0 + 1e-6);
    const bool en_sitio = enteros || pisadas || nc == 1.0;

    /* la superficie de una celda: su caja en la zona o, ampliada, sus lados */
    const double lx = bw * hypot(m.a, m.b), ly = bh * hypot(m.c, m.d);
    /* con lo que cuesten todas, que quede presupuesto para los grupos que lleven dentro */
    const double todas = nc * lx * ly, tope = (double)bp_cupo.tope;
    const double k = fmin(kmax, dst->muestras > 1.0f || todas * 4.0 > tope * 0.5 ? 1.0 : todas * 16.0 > tope * 0.0625 ? 2.0 : 4.0);
    int cw = w, ch = h;
    if (!en_sitio) {
        if (!(lx * k <= BP_PATRON_LADO) || !(ly * k <= BP_PATRON_LADO)) return false;
        cw = (int)fmax(ceil(lx * k * (1.0 - 1e-9)), 1.0);
        ch = (int)fmax(ceil(ly * k * (1.0 - 1e-9)), 1.0);
    } else {
        cw = (int)fmin(ceil(b[2] - b[0]) + 2.0, w);
        ch = (int)fmin(ceil(b[3] - b[1]) + 2.0, h);
    }
    const size_t nt = (size_t)cw * (size_t)ch;
    size_t len = 0;
    uint8_t *datos = bp_decode_contenido(doc, arena, c->stm, &len);
    if (!datos || len == 0) {
        free(datos);
        return true;
    }
    const double coste = (double)n + nc * ((double)nt + (double)len + BP_PATRON_FUNDIDA_COSTE);
    float *t = NULL, *t0 = NULL, *suma = NULL;
    uint8_t *mascara = NULL;
    bool bien = !(doc->mem_budget_bytes > 0 && (double)(2u * nt + n) * 4.0 * sizeof(float) > (double)doc->mem_budget_bytes / 4.0) &&
                (sizeof(size_t) > 4u || nt <= SIZE_MAX / 16u) && coste < 1e15 && bp_grupos_cobrar_si_cabe((size_t)coste);
    const bool cobrado = bien;
    if (bien) bien = (t = (float *)malloc(nt * 4u * sizeof(float))) != NULL;
    if (bien && en_sitio) bien = enteros || (mascara = (uint8_t *)malloc(nt)) != NULL;
    if (bien && !en_sitio) {
        t0 = (float *)malloc(nt * 4u * sizeof(float));
        suma = (float *)malloc(n * 4u * sizeof(float));
        bien = t0 && suma;
        for (size_t i = 0; bien && i < n; i++) {
            const float *q = dst->rgba + i * 4u;
            for (int e = 0; e < 3; e++) suma[i * 4u + e] = q[e] * q[3];
            suma[i * 4u + 3u] = q[3];
        }
    }
    if (!bien) {
        if (cobrado) bp_pintura_dudosa();
        goto fin;
    }

    const bp_patron_en_curso yo = {c->stm->u.stream.obj_num, bp_patron_pila};
    bp_patron_pila = &yo;
    bp_mg_libro.mal = true;
    bp_path borde;
    bp_path_init(&borde);
    bp_path_rect(&borde, c->bx0, c->by0, bw, bh);
    /* Dentro de otro patrón, en la primera: con tres, cada nivel multiplicaría por tres lo que se pinta antes de saberlo. */
    const int cual = nc == 1.0 ? 0 : yo.padre ? 1 : 3;
    int hechas = 0;
    for (double j = j0; bien && j <= j1; j += 1.0) {
        for (double i = i0; bien && i <= i1; i += 1.0) {
            const bp_mat en = bp_mat_mul((bp_mat){1.0, 0.0, 0.0, 1.0, i * c->xs, j * c->ys}, m); /* de la celda a la zona */
            bp_patron_caja_dev(en, c->bx0, c->by0, c->bx1, c->by1, b);
            /* con cajas enteras, sin el píxel que un error de redondeo pueda añadir */
            const double tol = enteros ? 0.01 : 0.0;
            const int cx0 = (int)fmax(floor(b[0] + tol), 0.0), cy0 = (int)fmax(floor(b[1] + tol), 0.0);
            int cx1 = (int)fmin(ceil(b[2] - tol), w), cy1 = (int)fmin(ceil(b[3] - tol), h);
            if (en_sitio && cx1 > cx0 + cw) cx1 = cx0 + cw; /* lo que mide t */
            if (en_sitio && cy1 > cy0 + ch) cy1 = cy0 + ch;
            if (cx0 >= cx1 || cy0 >= cy1) continue;
            bp_gstate gs;
            bp_surface s = {cw, ch, t, false, NULL, dst->muestras};
            bp_mat a_celda = {0};
            if (en_sitio) {
                s.w = cx1 - cx0;
                s.h = cy1 - cy0;
                for (int y = 0; y < s.h; y++) {
                    memcpy(t + (size_t)y * (size_t)s.w * 4u, dst->rgba + ((size_t)(cy0 + y) * (size_t)w + (size_t)cx0) * 4u,
                           (size_t)s.w * 4u * sizeof(float));
                }
                bp_mat mc = en;
                mc.e -= (double)cx0;
                mc.f -= (double)cy0;
                bp_gstate_init_default(&gs, mc);
                if (!enteros) {
                    memset(mascara, 255, (size_t)s.w * (size_t)s.h);
                    bp_rast_clip_path(&borde, mc, false, mascara, s.w, s.h, num_threads);
                    gs.clip_mask = mascara;
                    gs.clip_otro = gs.clip_ajeno = true;
                }
            } else {
                const double ex = cw / bw, ey = ch / bh;
                bp_gstate_init_default(&gs, (bp_mat){ex, 0.0, 0.0, ey, -c->bx0 * ex, -c->by0 * ey});
                s.muestras = (float)k * fmaxf(dst->muestras, 1.0f);
                bp_mat inv_en;
                if (!bp_mat_invert(en, &inv_en)) continue;
                a_celda = bp_mat_mul(inv_en, gs.ctm);
                bp_mat a_zona;
                if (!bp_mat_invert(a_celda, &a_zona)) continue;
                for (int y = 0; y < ch; y++) {
                    for (int x = 0; x < cw; x++) {
                        double px, py;
                        float *q = t + ((size_t)y * (size_t)cw + (size_t)x) * 4u, *q0 = t0 + ((size_t)y * (size_t)cw + (size_t)x) * 4u;
                        bp_mat_apply(a_zona, x + 0.5, y + 0.5, &px, &py);
                        bp_patron_fondo_en(dst->rgba, w, h, px, py, q0);
                        for (int e = 0; e < 3; e++) q[e] = q0[3] > 0.0f ? q0[e] / q0[3] : 0.0f;
                        q[3] = q0[3];
                    }
                }
            }
            memcpy(gs.fill_rgb, c->color, sizeof(gs.fill_rgb));
            memcpy(gs.stroke_rgb, c->color, sizeof(gs.stroke_rgb));
            gs.sin_color = c->incoloro;
            const int64_t antes = bp_cupo.trabajo;
            const bool midiendo = bp_cupo.midiendo;
            const bool una = ++hechas == cual && cual == 1 && !en_sitio; /* las demás celdas llevan la misma matriz */
            const bp_malla5_medida de_fuera = bp_malla5_primera;
            if (una) bp_malla5_primera = (bp_malla5_medida){.espera = true};
            if (hechas == cual) bp_cupo.midiendo = true;
            bp_t3_semilla = &gs;
            const bp_vt_cajas cajas = bp_vt_aparte(NULL);
            const bp_vt_medidas ventana = bp_vt_entrar(NULL);
            bp_exec_content_stream(doc, arena, datos, len, c->res, gs.ctm, &s, num_threads, depth + 1);
            bp_vt = ventana;
            bp_vt_volver(&cajas);
            bp_t3_semilla = NULL;
            bp_cupo.midiendo = midiendo;
            if (hechas == cual) { /* len ya está cobrado */
                int64_t guardada = 0;
                if (una) {
                    /* la primera malla, si también es la última y se ha quedado guardada (con poca memoria no se guarda), ya
                     * está hecha en la celda siguiente */
                    const bp_malla5_id *id = &bp_malla5_primera.id;
                    if (!bp_malla5_primera.espera && bp_malla5_misma(id, &bp_malla5_ultima)) {
                        const float *hecha = bp_sh_cache_lookup(doc, id->obj, id->w, id->h, id->m);
                        if (hecha) {
                            guardada = bp_malla5_primera.coste;
                            bp_sh_cache_soltar(doc, hecha);
                        }
                    }
                    bp_malla5_primera = de_fuera;
                }
                const double mas = nc * ((double)(bp_cupo.trabajo - antes - guardada) - (double)len);
                bien = mas <= 0.0 || (mas < 1e15 && bp_grupos_cobrar_si_cabe((size_t)mas));
                if (!bien) {
                    bp_cupo.grupos -= (int64_t)coste;
                    otra_vez = !en_sitio && k > 1.0 && !yo.padre;
                    break;
                }
            }
            if (en_sitio) {
                for (int y = 0; y < s.h; y++) {
                    memcpy(dst->rgba + ((size_t)(cy0 + y) * (size_t)w + (size_t)cx0) * 4u, t + (size_t)y * (size_t)s.w * 4u,
                           (size_t)s.w * 4u * sizeof(float));
                }
                continue;
            }
            for (size_t q = 0; q < nt; q++) { /* lo que cambia, en premultiplicado */
                float *v = t + q * 4u, *v0 = t0 + q * 4u;
                for (int e = 0; e < 3; e++) v[e] = v[e] * v[3] - v0[e];
                v[3] -= v0[3];
            }
            for (int y = cy0; y < cy1; y++) {
                for (int x = cx0; x < cx1; x++) {
                    float *d = suma + ((size_t)y * (size_t)w + (size_t)x) * 4u;
                    for (int q = 0; q < 16; q++) {
                        double tx, ty;
                        bp_mat_apply(a_celda, x + ((q & 3) + 0.5) * 0.25, y + ((q >> 2) + 0.5) * 0.25, &tx, &ty);
                        if (!(tx >= 0.0) || !(ty >= 0.0) || tx >= cw || ty >= ch) continue;
                        const float *v = t + ((size_t)(int)ty * (size_t)cw + (size_t)(int)tx) * 4u;
                        for (int e = 0; e < 4; e++) d[e] += v[e] * (1.0f / 16.0f);
                    }
                }
            }
        }
    }
    bp_path_free(&borde);
    bp_patron_pila = yo.padre;
    for (size_t i = 0; bien && suma && i < n; i++) {
        const float *q = suma + i * 4u;
        float *d = dst->rgba + i * 4u;
        const float a = bp_clampf(q[3], 0.0f, 1.0f);
        for (int e = 0; e < 3; e++) d[e] = a > 1e-7f ? bp_clampf(q[e] / a, 0.0f, 1.0f) : 0.0f;
        d[3] = a;
    }
fin:
    free(datos);
    free(t);
    free(t0);
    free(suma);
    free(mascara);
    if (otra_vez) return bp_patron_fundido(doc, arena, c, m0, dst, x0, y0, num_threads, depth, 1.0);
    return bien;
}

/* Pone en surf, desde (x0, y0), la zona s, que ya lleva debajo lo que había en surf, en la proporción lum · alfa. Da lo mismo
 * que componer con esa opacidad, en modo Normal, el grupo sin su fondo (11.4.8). */
static void bp_patron_sustituir(bp_surface *surf, const bp_surface *s, int x0, int y0, const float *lum, float alfa) {
    for (int y = 0; y < s->h; y++) {
        const size_t fila = (size_t)(y0 + y) * (size_t)surf->w + (size_t)x0;
        const float *g = s->rgba + (size_t)y * (size_t)s->w * 4u;
        float *d = surf->rgba + fila * 4u;
        for (int x = 0; x < s->w; x++, g += 4, d += 4) {
            const float t = bp_clampf(lum[fila + (size_t)x] * alfa, 0.0f, 1.0f);
            if (t <= 0.0f) continue;
            const float ad = d[3] * (1.0f - t), ag = g[3] * t, a = ad + ag;
            for (int e = 0; e < 3; e++) d[e] = a > 1e-7f ? (d[e] * ad + g[e] * ag) / a : 0.0f;
            d[3] = a;
        }
    }
}

/* Rellena con el patrón pat_stm lo que deja clip (el recorte por la ruta) en la caja [x0, y0, x1, y1) de surf. Con el lienzo de surf
 * pendiente se guarda en él, si se puede; si no, lo vacía. rect: la caja del relleno sin cortarla a surf, si es un rectángulo del
 * contenido; si no, NULL. */
static void bp_patron_rellenar(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *pat_stm,
                              const bp_val *resources, bp_mat base_ctm, const bp_gstate *gs, const uint8_t *clip,
                              const int caja[4], const double *rect, bp_surface *surf, int num_threads, int depth) {
    const int x0 = caja[0] > 0 ? caja[0] : 0, y0 = caja[1] > 0 ? caja[1] : 0;
    const int x1 = caja[2] < surf->w ? caja[2] : surf->w, y1 = caja[3] < surf->h ? caja[3] : surf->h;
    const bp_pat_pagina *entera = bp_pat_entera;
    bp_pat_entera = NULL;
    if (x0 >= x1 || y0 >= y1 || depth >= BP_PATRON_PROF_MAX) return;
    /* En una ventana, la rejilla se mide desde la esquina de la página: con otro origen, el último bit manda a la celda de al lado las
     * muestras que caen justo en la orilla. */
    int e[4];
    if (!bp_vt_entera(surf, e) || e[2] > BP_VT_LADO || e[3] > BP_VT_LADO) e[0] = e[1] = 0;
    const int px0 = x0 - e[0], py0 = y0 - e[1], desde = entera ? (int)floor(entera->x0) - e[0] : px0;
    base_ctm.e -= e[0];
    base_ctm.f -= e[1];
    double de_pagina[4];
    for (int k = 0; rect && k < 4; k++) de_pagina[k] = rect[k] - e[k & 1];
    const int obj = pat_stm->u.stream.obj_num;
    for (const bp_patron_en_curso *p = bp_patron_pila; p && obj > 0; p = p->padre) {
        if (p->obj_num != obj) continue;
        bp_form_cortar(doc);
        return;
    }

    bp_patron_celda c;
    bp_mat m, inv;
    if (!bp_patron_leer(doc, arena, pat_stm, resources, base_ctm, gs->fill_rgb, &c, &m)) return;
    if (!bp_mat_razonable(m, 1e12) || !bp_mat_invert(m, &inv)) return;

    bp_surface zona = {x1 - x0, y1 - y0, NULL, false, NULL, surf->muestras};
    const size_t npx = (size_t)zona.w * (size_t)zona.h;
    bool fina = depth < BP_PATRON_PROF && bp_patron_gastar((double)npx, false);
    if (!fina && !bp_patron_gastar((double)npx, true)) return;
    bp_patron_filas filas = {.x0 = px0, .y0 = py0, .x1 = px0 + x1 - x0, .y1 = py0 + y1 - y0}; /* hasta que se compone, desde la página */
    bp_patron_guardadas mesa = {0};
    const bool fuera = bp_patron_mesa == NULL;
    if (fuera) bp_patron_mesa = bp_patron_entre.abierta ? &bp_patron_entre.g : &mesa;
    /* Con un modo de fusión dentro: el mosaico pintado sobre lo que ya hay, aparte. */
    bp_surface sobre = zona;
    sobre.rgba = NULL;
    if (fina && surf->rgba && !surf->premul && bp_patron_funde(doc, pat_stm)) {
        bp_ld_leer(surf, depth);
        sobre.rgba = (float *)malloc(npx * 4u * sizeof(float));
        if (!sobre.rgba) bp_pintura_dudosa();
        for (int y = 0; sobre.rgba && y < zona.h; y++) {
            memcpy(sobre.rgba + (size_t)y * (size_t)zona.w * 4u, surf->rgba + ((size_t)(y0 + y) * (size_t)surf->w + (size_t)x0) * 4u,
                   (size_t)zona.w * 4u * sizeof(float));
        }
        if (sobre.rgba && !bp_patron_fundido(doc, arena, &c, m, &sobre, px0, py0, num_threads, depth, 4.0)) {
            free(sobre.rgba);
            sobre.rgba = NULL;
        }
    }
    const bool directo = sobre.rgba && gs->bm == BP_BM_NORMAL; /* no hace falta el alfa del grupo */
    if (depth >= BP_PATRON_PROF && obj > 0) bp_patron_reducidas(doc, arena, pat_stm, resources, num_threads, depth);
    fina = fina && (directo || bp_patron_periodo(doc, arena, &c, m, zona.muestras, &filas, entera, e, surf->w, surf->h, num_threads, depth) ||
                    bp_patron_una(doc, arena, &c, m, inv, rect ? de_pagina : NULL, e, resources, surf, &filas, num_threads, depth) ||
                    bp_patron_muestreo(doc, arena, &c, m, inv, zona.muestras, &filas, desde, false, num_threads, depth) ||
                    bp_patron_directo(doc, arena, &c, m, zona.muestras, &filas, entera, e, num_threads, depth));
    fina = fina || bp_patron_muestreo(doc, arena, &c, m, inv, zona.muestras, &filas, desde, true, num_threads, depth);
    filas.x0 = x0;
    filas.y0 = y0;
    filas.x1 = x1;
    filas.y1 = y1;
    /* Sin máscara suave ni fondo que quitar, cada fila se compone al hacerla. */
    const bool por_filas = fina && !sobre.rgba && !gs->smask_dict;
    bp_patron_reparto r = {&filas, NULL, clip + (size_t)y0 * (size_t)surf->w + (size_t)x0, gs->fill_alpha, gs->bm, surf, 0};
    if (fina && !por_filas && !directo) {
        r.zona = zona.rgba = (float *)malloc(npx * 4u * sizeof(float));
        fina = zona.rgba != NULL;
        if (!fina) bp_pintura_dudosa();
    }
    const bool guardado = fina && bp_patron_guardar(surf, depth, por_filas, &filas, clip, gs->fill_alpha, gs->bm);
    if (!guardado) {
        if (por_filas || (fina && !directo)) bp_patron_repartir(&r, num_threads);
        free(filas.col);
        free(filas.fases);
    }
    if (fina && !por_filas) {
        float *mascara = NULL;
        if (gs->smask_dict)
            mascara = bp_render_smask_lum(doc, arena, fc, gs->smask_dict, resources, gs->smask_ctm, NULL, surf, caja,
                                          num_threads, depth);
        float *lum = bp_form_lum_caja(mascara, clip, surf->w, surf->h, x0, y0, x1, y1, num_threads);
        if (lum && directo) {
            bp_patron_sustituir(surf, &sobre, x0, y0, lum, gs->fill_alpha);
        } else if (lum) {
            for (int y = 0; sobre.rgba && y < zona.h; y++) { /* su color, sin lo que ya había */
                for (int x = 0; x < zona.w; x++) {
                    const size_t i = ((size_t)y * (size_t)zona.w + (size_t)x) * 4u;
                    const float a = zona.rgba[i + 3u];
                    memcpy(zona.rgba + i, sobre.rgba + i, 3u * sizeof(float));
                    bp_grupo_quitar_fondo_px(zona.rgba + i, surf->rgba + ((size_t)(y0 + y) * (size_t)surf->w + (size_t)(x0 + x)) * 4u, a);
                }
            }
            bp_composite_surface_offset(surf, &zona, x0, y0, lum, gs->fill_alpha, gs->bm, num_threads);
        }
        free(lum);
        free(mascara);
    }
    if (fuera) {
        bp_patron_recoger(bp_patron_mesa, bp_patron_mesa != &mesa);
        bp_patron_mesa = NULL;
    }
    free(sobre.rgba);
    free(zona.rgba);
}

/* Todos los usos del mosaico (relleno, trazo, texto o estarcido) llegan aquí con su cobertura ya calculada.
 * La forma se pinta con el mismo recorte y la misma fase, sin repetir el trazado ni alterar el estado de texto. */
static void bp_patron_general(bp_doc *doc, bp_arena *arena, bp_func_cache *fc, const bp_val *pat_stm,
                              const bp_val *resources, bp_mat base_ctm, const bp_gstate *gs, const uint8_t *clip,
                              const int caja[4], const double *rect, bp_surface *surf, int num_threads, int depth) {
    const bp_pat_pagina *entera = bp_pat_entera;
    bp_patron_rellenar(doc, arena, fc, pat_stm, resources, base_ctm, gs, clip, caja, rect, surf, num_threads, depth);
    if (!bp_ko_trama(surf, fc) || bp_ko_alfa_es_forma(doc, pat_stm)) return;
    bp_ko *ko = bp_ko_actual;
    bp_ko_otra otra;
    if (!bp_ko_silueta_empezar(ko, pat_stm->u.stream.data_len, &otra)) return;
    bp_pat_entera = entera;
    bp_patron_rellenar(doc, arena, fc, pat_stm, resources, base_ctm, gs, clip, caja, rect, &otra.surf, num_threads, depth);
    bp_ko_silueta_acabar(ko, &otra);
}
