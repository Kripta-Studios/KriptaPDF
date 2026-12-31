/* SPDX-License-Identifier: AGPL-3.0-only */
/* Máscaras de recorte reutilizables (Kripta Studios, 2026-12-22). Un recorte que solo deja viva una caja pequeña de la
 * página toma una máscara que ya está entera a 0: basta escribir la caja, y al soltarla se vuelve a poner a 0 solo la
 * caja. Los bytes son los de una máscara nueva, así que quien la lee no distingue una de otra. El grupo es del
 * intérprete de más fuera del hilo (los anidados toman del suyo) y tiene como mucho BP_MASCARAS_MAX máscaras; sin
 * ninguna libre, o con otra superficie, la máscara sale de malloc.
 *
 * Con A70 el grupo de la página queda vacío y todas salen de malloc: lo encolado puede leer una máscara después de su
 * Q, y A70 las libera cuando ya nadie la lee. */

enum { BP_MASCARAS_MAX = 8, BP_CEROS_MAX = 2 };

/* Las de los recortes sobre la superficie entera se quedan hechas hasta que hace falta su sitio: muchos programas ponen antes de cada
 * palabra el mismo rectángulo, el de la celda o el de la caja de texto. */
enum { BP_FIJAS_MAX = 4, BP_FIJAS_PTS = 5, BP_FIJAS_BYTES = 32 << 20 };

typedef struct bp_mascara {
    uint8_t *px;     /* w * h bytes; fuera de caja, 0 */
    int w;
    int caja[4];     /* [x0, y0, x1, y1): lo único que puede no ser 0 mientras está tomada */
    bool tomada;     /* sin tomar está entera a 0 */
    struct bp_mascara_fija *fija; /* si no es NULL, sin tomar tiene lo que diga ella, y caja está vacía */
} bp_mascara;

typedef struct bp_mascara_fija {
    bp_mascara m;
    bp_c1_fija e;           /* HECHA: 255 en toda la superficie, y el recorte por p */
    bp_pt p[BP_FIJAS_PTS];  /* los n puntos de la ruta */
    int n;
    bp_mat ctm;
    bool par_impar;
    uint64_t uso;
} bp_mascara_fija;

typedef struct bp_mascaras {
    int w, h;
    bp_mascara m[BP_MASCARAS_MAX];
    bp_mascara_fija fijas[BP_FIJAS_MAX];
    uint64_t uso;
    float *ceros[BP_CEROS_MAX]; /* superficies float enteras a 0, de n_ceros números cada una */
    size_t n_ceros[BP_CEROS_MAX];
    int hilos; /* para estrenar una de fijas; 0: solo quien llama */
} bp_mascaras;

/* El grupo del intérprete que se ejecuta en este hilo (NULL: ninguno). */
static _Thread_local bp_mascaras *bp_mascaras_tls;

static void bp_mascaras_iniciar(bp_mascaras *g, const bp_surface *surf) {
    memset(g, 0, sizeof(*g));
    g->w = surf->w;
    g->h = surf->h;
}

static void bp_mascaras_liberar(bp_mascaras *g) {
    for (int i = 0; i < BP_MASCARAS_MAX; i++) free(g->m[i].px);
    for (int i = 0; i < BP_FIJAS_MAX; i++) free(g->fijas[i].m.px);
    for (int i = 0; i < BP_CEROS_MAX; i++) free(g->ceros[i]);
    memset(g, 0, sizeof(*g));
}

/* ¿Hay grupo en este hilo para una superficie de w x h? */
static inline bool bp_mascaras_sirven(int w, int h) {
    return bp_mascaras_tls && bp_mascaras_tls->w == w && bp_mascaras_tls->h == h;
}

/* n números a 0: una de las superficies del grupo del hilo, o memoria nueva. Se suelta con bp_ceros_dejar o con free. */
static float *bp_ceros_tomar(size_t n) {
    bp_mascaras *g = bp_mascaras_tls;
    for (int i = 0; g && i < BP_CEROS_MAX; i++) {
        float *const p = g->ceros[i];
        if (!p || g->n_ceros[i] != n) continue;
        g->ceros[i] = NULL;
        return p;
    }
    return (float *)bp_calloc_grande(n, sizeof(float));
}

/* p, de w x h píxeles y a 0 fuera de caja: se queda en el grupo, otra vez a 0, si es de las que compensa y cabe. */
static void bp_ceros_dejar(float *p, int w, int h, const int caja[4]) {
    const size_t n = (size_t)w * (size_t)h * 4u;
    bp_mascaras *g = n >= 1u << 18 && (size_t)(caja[2] - caja[0]) * (size_t)(caja[3] - caja[1]) <= n / 16u ? bp_mascaras_tls : NULL;
    for (int i = 0; g && i < BP_CEROS_MAX; i++) {
        if (g->ceros[i]) continue;
        for (int y = caja[1]; y < caja[3]; y++)
            memset(p + ((size_t)y * (size_t)w + (size_t)caja[0]) * 4u, 0, (size_t)(caja[2] - caja[0]) * 4u * sizeof(float));
        g->ceros[i] = p;
        g->n_ceros[i] = n;
        return;
    }
    free(p);
}

/* Una máscara del grupo del hilo (bp_mascaras_sirven) entera a 0, en la que quien llama solo escribirá dentro de caja;
 * NULL si no queda ninguna. */
static bp_mascara *bp_mascara_tomar(const int caja[4]) {
    bp_mascaras *g = bp_mascaras_tls;
    for (int i = 0; i < BP_MASCARAS_MAX; i++) {
        bp_mascara *m = &g->m[i];
        if (m->tomada) continue;
        if (!m->px) m->px = (uint8_t *)calloc((size_t)g->w * (size_t)g->h, 1);
        if (!m->px) return NULL;
        m->w = g->w;
        memcpy(m->caja, caja, sizeof(m->caja));
        m->tomada = true;
        return m;
    }
    return NULL;
}

static void bp_mascara_soltar(bp_mascara *m) {
    for (int y = m->caja[1]; y < m->caja[3]; y++) {
        memset(m->px + (size_t)y * (size_t)m->w + m->caja[0], 0, (size_t)(m->caja[2] - m->caja[0]));
    }
    m->tomada = false;
}

/* El trozo k de una máscara, a 255. */
enum { BP_MASCARA_TROZO = 512 << 10 };
typedef struct bp_mascara_llena {
    uint8_t *px;
    size_t n;
} bp_mascara_llena;

static void bp_mascara_llenar(void *arg, int k) {
    const bp_mascara_llena *m = (const bp_mascara_llena *)arg;
    const size_t i = (size_t)k * BP_MASCARA_TROZO, n = m->n - i;
    memset(m->px + i, 255, n < BP_MASCARA_TROZO ? n : BP_MASCARA_TROZO);
}

/* Suelta la máscara px: m, si es del grupo; si no, es de malloc. */
static void bp_mascara_dejar(bp_mascara *m, uint8_t *px) {
    if (m) bp_mascara_soltar(m);
    else free(px);
}

/* La máscara para recortar toda la superficie con path: la que ya lo está o, si crear, una entera a 255, PENDIENTE. NULL si no hay
 * sitio o la ruta no es de las que se guardan. */
static bp_mascara *bp_mascara_fija_tomar(const bp_path *path, bp_mat ctm, bool par_impar, bool crear) {
    bp_mascaras *g = bp_mascaras_tls;
    const size_t bytes = (size_t)g->w * (size_t)g->h, pts = (size_t)path->pt_len * sizeof(bp_pt);
    if (path->sub_len != 1 || path->por_aplanar || path->pt_len < 1 || path->pt_len > BP_FIJAS_PTS) return NULL;
    bp_mascara_fija *f = NULL;
    for (int i = 0; i < BP_FIJAS_MAX && (i == 0 || (size_t)(i + 1) * bytes <= BP_FIJAS_BYTES); i++) {
        bp_mascara_fija *x = &g->fijas[i];
        if (x->m.tomada) continue;
        if (x->e.estado == BP_FIJA_HECHA && x->n == path->pt_len && x->par_impar == par_impar &&
            memcmp(&x->ctm, &ctm, sizeof(ctm)) == 0 && memcmp(x->p, path->pts, pts) == 0) {
            f = x;
            break;
        }
        if (crear && (!f || x->uso < f->uso)) f = x;
    }
    if (!f) return NULL;
    if (f->e.estado != BP_FIJA_HECHA || crear) {
        const bool nueva = !f->m.px; /* estrenar la memoria cuesta cinco veces más que volver a escribirla: entre varios hilos */
        if (nueva) f->m.px = (uint8_t *)bp_malloc_grande(bytes);
        if (!f->m.px) return NULL;
        bp_mascara_llena t = {f->m.px, bytes};
        bp_p_repartir(bp_mascara_llenar, &t, (int)((bytes + BP_MASCARA_TROZO - 1u) / BP_MASCARA_TROZO), nueva && bytes >= 8u * BP_MASCARA_TROZO ? g->hilos : 1);
        f->m.w = g->w;
        f->m.fija = f;
        f->e.estado = BP_FIJA_PENDIENTE;
        f->n = path->pt_len;
        f->par_impar = par_impar;
        f->ctm = ctm;
        memcpy(f->p, path->pts, pts);
    }
    f->uso = ++g->uso;
    f->m.tomada = true;
    return &f->m;
}
