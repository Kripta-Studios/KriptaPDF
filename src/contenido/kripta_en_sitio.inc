/* SPDX-License-Identifier: AGPL-3.0-only */
/* Contenido ejecutado donde está (Kripta Studios, 2026-12-25). Lo incluye bp_render.c antes de bp_form_por_objetos.
 *
 * El Do de un formulario guarda el estado gráfico, aplica /Matrix, recorta a la /BBox y pinta el contenido
 * (ISO 32000-1, 8.10.1): sin nada que lo agrupe, da lo mismo que tenerlo escrito en su lugar. Un grupo de transparencia
 * también, si se pone con opacidad 1, en modo Normal y sin máscara: el no aislado ya se funde con lo que hay debajo
 * (11.4.5) y en el aislado basta con que nada se funda, porque la composición Normal es asociativa, o con que debajo no
 * haya nada todavía.
 *
 * El contenido de una página y el de un formulario así pasan por el mismo ejecutor (bp_sitio_ejecutar): los mismos
 * caminos según su tamaño, el lienzo aplazado, el lote de recortes y lo ya pintado debajo. Que un productor de PDF
 * reparta la página en formularios, uno dentro de otro, no cambia ni lo que cuesta ni lo que se ve.
 *
 * Solo lo que pesa (BP_SITIO_PESADO) y la primera vez que la página lo pinta: lo ligero va por su lienzo, entre varios hilos, y lo que
 * se repite, por su textura, que se guarda. */

typedef struct bp_sitio {
    const bp_gstate *gs;     /* el estado con que empieza; su matriz es la del espacio del contenido */
    const bp_val *resources;
    double caja[4];          /* x, y, ancho y alto de la /BBox */
    bool recorta;            /* la /BBox quita algo de la superficie */
    bool en_pagina;          /* la superficie es la de la página, o la de un grupo suyo a la misma escala */
    bool lote;               /* y es pesado: con el lote de recortes, que no apunta los bordes con los que casan las piezas
                              * contiguas de dos formularios, y con lectura en paralelo */
    bool cobra;              /* lo que se lee se cobra (bp_her_cobrar) */
} bp_sitio;

/* Comprimidos, los bytes desde los que un contenido se lee con varios hilos. */
#define BP_SITIO_PARALELO (4u * 1024u * 1024u)
/* Comprimidos, los bytes desde los que un contenido se lee a trozos. */
#define BP_SITIO_A_TROZOS (512u * 1024u)
/* Comprimidos, los bytes desde los que un contenido cuesta más que los píxeles de su textura. */
#define BP_SITIO_PESADO (64u * 1024u)

/* De los últimos formularios de la página, si pesan. */
enum { BP_SITIO_VISTOS = 256 };
typedef struct bp_sitio_visto {
    int num; /* 0: libre */
    bool pesa;
} bp_sitio_visto;
static _Thread_local bp_sitio_visto bp_sitio_vistos[BP_SITIO_VISTOS];

static bool bp_sitio_pesa_pagina(bp_doc *doc, bp_arena *arena, const bp_val *stm);
/* Decididos después, en kripta_en_sitio_do.inc. */
static void bp_sitio_ejecutar(bp_doc *doc, bp_arena *arena, const bp_val **stms, int n_stms, size_t total_raw,
                              const bp_sitio *sitio, bp_surface *surf, int num_threads, int depth);

/* El recorte a la /BBox como lo escribiría el contenido. */
static int bp_sitio_recorte(const bp_sitio *s, char *b, size_t n) {
    const int k = snprintf(b, n, "%.12f %.12f %.12f %.12f re W n ", s->caja[0], s->caja[1], s->caja[2], s->caja[3]);
    return k > 0 && (size_t)k < n ? bp_con_punto(b, k) : 0;
}

/* El contenido de caja c (dos esquinas) con el estado g, ya en su espacio. zona: x0, y0, x1, y1 de lo que puede tocar. */
static bp_sitio bp_sitio_de(const bp_gstate *g, const double c[4], const bp_val *res, const bp_surface *surf, double zona[4]) {
    bp_sitio s = {g, res, {fmin(c[0], c[2]), fmin(c[1], c[3]), fabs(c[2] - c[0]), fabs(c[3] - c[1])}, true, bp_en_pagina, false, false};
    double x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
    for (int i = 0; i < 4; i++) {
        double x, y;
        bp_mat_apply(g->ctm, c[(i & 1) * 2], c[(i & 2) + 1], &x, &y);
        x0 = fmin(x0, x); x1 = fmax(x1, x);
        y0 = fmin(y0, y); y1 = fmax(y1, y);
    }
    const double w = surf->w, h = surf->h;
    const bool ejes = (g->ctm.b == 0.0 && g->ctm.c == 0.0) || (g->ctm.a == 0.0 && g->ctm.d == 0.0);
    s.recorta = !(ejes && x0 <= 1e-6 && y0 <= 1e-6 && x1 >= w - 1e-6 && y1 >= h - 1e-6);
    zona[0] = fmax(x0, 0.0); zona[1] = fmax(y0, 0.0);
    zona[2] = fmin(x1, w); zona[3] = fmin(y1, h);
    return s;
}

/* El estado con que empieza el formulario de diccionario dic cuando lo pinta g. */
static bp_gstate bp_sitio_estado(bp_doc *doc, bp_arena *arena, const bp_val *dic, const bp_gstate *gs, const bp_val *res,
                                 bp_mat base_ctm, int depth) {
    bp_mat m = bp_mat_identity();
    bp_val *v = bp_dict_get_resolved(doc, arena, dic, "Matrix");
    if (v) bp_read_matrix(doc, arena, v, &m);
    bp_gstate g = *gs;
    g.ctm = bp_vt_mul(m, gs->ctm, false);
    g.clip_owned = false;
    g.clip_grupo = NULL;
    if (g.t3_font) g.t3_depth = depth + 1;
    if (g.fill_cs == BP_CS_PATTERN && !g.pat_res) { /* un patrón heredado es de quien lo eligió */
        g.pat_res = res;
        g.pat_ctm = base_ctm;
    }
    if (g.stroke_cs == BP_CS_PATTERN && !g.trz_res) {
        g.trz_res = res;
        g.trz_ctm = base_ctm;
    }
    return g;
}

static bool bp_form_en_sitio(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_val *parent_res, const bp_gstate *gs,
                             bp_mat base_ctm, bp_surface *surf, int num_threads, int depth);
