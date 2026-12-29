/* SPDX-License-Identifier: AGPL-3.0-only */
/* Recortes de millones de puntos que pasan muchas veces por las mismas aristas. Kripta Studios, 2026-12-29. Lo incluye bp_rast.c.
 *
 * Barrer cuesta aristas por subfilas: con un millón de puntos de lado a lado de la página son miles de millones de cortes. Pero
 * recorrer dos veces la misma arista solo suma dos veces lo mismo a la vuelta (ISO 32000-1, 8.5.3.3), y con las dos reglas da igual en
 * qué orden: basta barrer cada una distinta, con cuántas veces va. Las que se recorren tantas veces hacia arriba como hacia abajo no
 * cuentan. Son iguales si lo son sus cuatro números, así que los cortes no cambian.
 *
 * La ruta se lee por trozos, para no tener nunca todas las aristas a la vez: cada trozo es un polígono cerrado, y al lado va el de las
 * puntas de los trozos. Lo que cierra cada uno es una arista de ese, en sentido contrario, y se quitan entre ellas. Si no se repiten lo
 * bastante se deja en cuanto se sabe, y se recorta como siempre. */

#define BP_JUNTAS_PUNTOS (1 << 17)   /* desde cuántos puntos se mira */
#define BP_JUNTAS_TROZO (1 << 16)    /* los de cada trozo */
#define BP_JUNTAS_PARTE 8            /* una arista distinta, como mucho, por cada tantos puntos */

typedef struct bp_juntas {
    bp_edge *e;
    int *veces, *tabla; /* tabla abierta de 1 << bits: sitio en e más uno, o 0 */
    int n, cap, bits, tope;
    int *izq;           /* la vuelta que traen de la izquierda, por subfila */
    int y0, y1;
} bp_juntas;

static void juntas_liberar(bp_juntas *j) {
    free(j->e);
    free(j->veces);
    free(j->tabla);
    free(j->izq);
}

/* La casilla de a en la tabla: la suya o una vacía. Sus ymax van sin el sentido. */
static uint32_t juntas_casilla(const bp_juntas *j, const bp_edge *a) {
    uint64_t v[2];
    memcpy(v, a, sizeof(v));
    v[0] = (v[0] ^ (v[1] * 0x9E3779B97F4A7C15u)) * 0xD6E8FEB86659FD93u;
    const uint32_t m = (1u << j->bits) - 1u;
    uint32_t k = (uint32_t)((v[0] ^ (v[0] >> 32)) * 0x9E3779B97F4A7C15u >> 32) & m;
    while (j->tabla[k] && memcmp(&j->e[j->tabla[k] - 1], a, sizeof(*a)) != 0) k = (k + 1u) & m;
    return k;
}

static bool juntas_crecer(bp_juntas *j) {
    const int cap = j->cap ? j->cap * 2 : 1 << 12, bits = j->bits ? j->bits + 1 : 13;
    bp_edge *e = (bp_edge *)realloc(j->e, (size_t)cap * sizeof(*e));
    if (e) j->e = e;
    int *v = e ? (int *)realloc(j->veces, (size_t)cap * sizeof(*v)) : NULL;
    if (v) j->veces = v;
    int *t = v ? (int *)calloc((size_t)1 << bits, sizeof(*t)) : NULL;
    if (!t) return false;
    free(j->tabla);
    j->tabla = t;
    j->bits = bits;
    j->cap = cap;
    for (int i = 0; i < j->n; i++) t[juntas_casilla(j, &j->e[i])] = i + 1;
    return true;
}

/* Suma las aristas del trozo p. false sin memoria o si ya hay demasiadas distintas. */
static bool juntas_sumar(bp_juntas *j, const bp_path *p, bp_mat ctm, int w, int h) {
    int ne = 0, y0 = 0, y1 = 0, *izq = NULL;
    bp_edge *e = build_clipped_edges_band(p, ctm, w, h, 0, h, &ne, &y0, &y1, &izq, ARISTAS_LETRAS);
    if (!e && !izq) return true; /* no corta nada */
    if (y0 < j->y0) j->y0 = y0;
    if (y1 > j->y1) j->y1 = y1;
    bool bien = true;
    for (int s = 0; izq && s < h * BP_K0_SUBFILAS; s++) j->izq[s] += izq[s];
    for (int i = 0; bien && e && i < ne; i++) {
        const int dir = bp_edge_dir(&e[i]);
        e[i].ymax_s = bp_edge_ymax(&e[i]);
        uint32_t k = juntas_casilla(j, &e[i]);
        if (j->tabla[k]) {
            j->veces[j->tabla[k] - 1] += dir;
            continue;
        }
        if (j->n == j->cap) {
            bien = j->n < j->tope && juntas_crecer(j);
            if (!bien) break;
            k = juntas_casilla(j, &e[i]);
        }
        j->e[j->n] = e[i];
        j->veces[j->n++] = dir;
        j->tabla[k] = j->n;
    }
    free(e);
    free(izq);
    return bien;
}

/* Todas las de path, trozo a trozo. */
static bool juntas_leer(bp_juntas *j, const bp_path *path, bp_mat ctm, int w, int h) {
    bp_path p = {.pts = path->pts};
    for (int si = 0; si < path->sub_len; si++) {
        const bp_subpath *sub = &path->subs[si];
        const int cnt = BP_SUB_COUNT(sub);
        if (cnt <= BP_JUNTAS_TROZO) { /* enteros, los que quepan */
            int n = cnt, k = 1;
            while (si + k < path->sub_len && BP_SUB_COUNT(&path->subs[si + k]) <= BP_JUNTAS_TROZO - n) n += BP_SUB_COUNT(&path->subs[si + k++]);
            p.subs = &path->subs[si];
            p.sub_len = k;
            p.pt_len = n;
            if (!juntas_sumar(j, &p, ctm, w, h)) return false;
            si += k - 1;
            continue;
        }
        const int trozos = (cnt - 2) / BP_JUNTAS_TROZO + 1; /* de BP_JUNTAS_TROZO aristas; el último, con las que queden */
        bp_pt *puntas = (bp_pt *)malloc(((size_t)trozos + 1) * sizeof(*puntas));
        if (!puntas) return false;
        bp_subpath uno;
        p.subs = &uno;
        p.sub_len = 1;
        bool bien = true;
        for (int k = 0; bien && k < trozos; k++) {
            const int a = k * BP_JUNTAS_TROZO, z = cnt - 1 - a > BP_JUNTAS_TROZO ? a + BP_JUNTAS_TROZO : cnt - 1;
            puntas[k] = path->pts[sub->start + a];
            puntas[k + 1] = path->pts[sub->start + z];
            uno = (bp_subpath){sub->start + a, (uint32_t)(z - a + 1)};
            p.pt_len = z - a + 1;
            bien = juntas_sumar(j, &p, ctm, w, h);
        }
        if (bien) {
            uno = (bp_subpath){0, (uint32_t)trozos + 1u};
            bien = juntas_sumar(j, &(bp_path){.pts = puntas, .pt_len = trozos + 1, .subs = &uno, .sub_len = 1}, ctm, w, h);
        }
        free(puntas);
        if (!bien) return false;
    }
    return true;
}

typedef struct junta_fila { bp_edge e; int veces; } junta_fila;
static int cmp_junta_fila(const void *a, const void *b) {
    const float x = ((const junta_fila *)a)->e.ymin, y = ((const junta_fila *)b)->e.ymin;
    return (x > y) - (x < y);
}

/* Recorta las filas [f0, f1) como bp_rast_clip_filas. false, sin tocar nada, si no hay bastantes repetidas, si barrerlo ya cuesta poco o
 * sin memoria. */
static bool juntas_recortar(const bp_path *path, bp_mat ctm, bool even_odd, uint8_t *mask, int w, int h, int f0, int f1, int num_threads) {
    if (path->pt_len < BP_JUNTAS_PUNTOS || !bp_path_caro(path, ctm, h)) return false;
    bp_juntas j = {.tope = path->pt_len / BP_JUNTAS_PARTE, .y0 = h, .y1 = 0};
    j.izq = (int *)calloc((size_t)h * BP_K0_SUBFILAS + 1u, sizeof(int));
    junta_fila *o = NULL;
    bool bien = j.izq && juntas_crecer(&j) && juntas_leer(&j, path, ctm, w, h) &&
                (o = (junta_fila *)malloc(((size_t)j.n + 1u) * sizeof(*o))) != NULL;
    if (bien) {
        int n = 0;
        for (int i = 0; i < j.n; i++)
            if (even_odd ? j.veces[i] & 1 : j.veces[i]) o[n++] = (junta_fila){j.e[i], even_odd ? 1 : j.veces[i]};
        qsort(o, (size_t)n, sizeof(*o), cmp_junta_fila); /* por filas, como las quiere el barrido */
        for (int i = 0; i < n; i++) {
            j.e[i] = o[i].e;
            j.veces[i] = o[i].veces;
        }
        const int y0 = j.y0 > f0 ? j.y0 : f0, y1 = j.y1 < f1 ? j.y1 : f1;
        memset(mask + (size_t)f0 * (size_t)w, 0, (size_t)((y0 < y1 ? y0 : f1) - f0) * (size_t)w);
        if (y0 < y1) {
            memset(mask + (size_t)y1 * (size_t)w, 0, (size_t)(f1 - y1) * (size_t)w);
            k0_barrer(&(scanline_fill_task){.edges = j.e, .num_edges = n, .veces = j.veces, .left_w = j.izq, .even_odd = even_odd, .band_y0 = y0,
                                            .band_y1 = y1, .w = w, .clip_mask_out = mask, .bm = BP_BM_NORMAL}, num_threads);
        }
    }
    free(o);
    juntas_liberar(&j);
    return bien;
}
