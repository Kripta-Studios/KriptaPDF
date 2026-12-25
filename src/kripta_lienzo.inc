/* SPDX-License-Identifier: AGPL-3.0-only */
/* BG1 (Kripta Studios, 2026-12-18): lienzo diferido de la página, que con LD1 (2026-12-20) es una lista de
 * dibujo. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/bp_render.c lo incluye solo con KRIPTA_B1 o
 * KRIPTA_GU1, antes de bp_paint_fill; la grabación de lotes de rectángulos y formularios está en
 * kripta_lienzo_grabar.inc y la tubería por franjas en kripta_lienzo_franjas.inc (los dos después de bp_conv_worker,
 * que la tubería usa tal cual).
 *
 * Contrato (ver kripta_lienzo.h). bp_render_page abre el lienzo en lugar de escribir el fondo, y solo para el
 * intérprete de la página (profundidad 0, sobre esa superficie). Mientras el lienzo está pendiente, la
 * superficie no tiene ningún valor válido y solo se admiten los operadores de bp_bg1_diferible. Los que pintan
 * pasan por un gancho que guarda la operación en la lista, con sus argumentos ya resueltos, si sabe pintarla
 * por filas igual que K0; si no, vacía antes el lienzo y sigue la ruta de K0:
 *   - `S`: el lote de rectángulos (núcleo de K42) o, con GU1, el trazo que V4G aceptaría;
 *   - `f`/`F`/`f*`: el lote de rectángulos, el polígono de un píxel del intérprete, el relleno sólido sin
 *     recorte ni máscara suave que iría por la ruta estándar de bp_rast_fill_path y, con B1, el relleno con
 *     patrón de mosaico (con su máscara de recorte);
 *   - texto que no es Type3 ni recorta (Tr 0..3): el relleno de cada cadena, como relleno sólido
 *     (bp_kf_pintar), y su trazo, si bp_a70_stroke_band sabe pintarlo por filas (menos de 2 px de grosor);
 *   - `Do` de un formulario sin recorte: las composiciones que haría K0 con texturas de la caché, con su máscara
 *     suave (grabadora de FRANJAS, kripta_formulario_franjas.inc) o, en la ruta ajustada (formulario mayor que la
 *     caché), un lienzo hijo con el contenido del formulario.
 * Cualquier otro operador vacía antes el lienzo (bp_bg1_vaciar(ld, false)): fondo y operaciones guardadas por
 * franjas, y desde ahí todo sigue como sin BG1, hasta que una cadena de texto larga vuelve a abrirlo (bp_ld_texto) sobre
 * lo ya pintado, sin fondo. El final del contenido lo vacía con conversión
 * (bp_bg1_vaciar(ld, true)): cada franja, además, pasa a RGBA8 con bp_conv_worker, y bp_render_page no vuelve a
 * convertir. Entre el final del contenido y la conversión de K0 nadie toca la superficie.
 *
 * Un lienzo hijo cumple el mismo contrato sobre la superficie del formulario (la de K0, a cero), con dos
 * diferencias: no tiene fondo ni conversión, y no guarda trazos ni patrones (sus franjas no empiezan en
 * múltiplos de KRIPTA_BG1_FILAS de su superficie). Si el formulario termina con el hijo pendiente, el padre lo
 * pinta en cada franja en una tesela propia y la compone como K0 compone la superficie del formulario. */
typedef enum bp_bg1_tipo {
    BP_BG1_TRAZO = 1,  /* trazo de V4G (GU1) */
    BP_BG1_PATRON,     /* relleno con patrón de mosaico (B1) */
    BP_LD_RELLENO,     /* relleno sólido de la ruta estándar, con las aristas preparadas una vez */
    BP_LD_CONTORNO,    /* trazo del contorno de una cadena de texto, de menos de 2 px */
    BP_LD_RECTS,       /* lote de rectángulos, relleno o trazo (núcleo de K42) */
    BP_LD_PIXEL,       /* polígono de un píxel del intérprete */
    BP_LD_FORMULARIO,  /* composiciones grabadas de un Do de formulario en caché */
    BP_LD_GRUPO,       /* formulario de la ruta ajustada: lienzo hijo pendiente */
    BP_LD_SUPERFICIE,  /* formulario de la ruta ajustada ya pintado en su superficie float */
} bp_bg1_tipo;

/* Los argumentos de bp_a70_stroke_band para un trazo sin guiones ni recorte; la ruta, tras la estructura. */
typedef struct bp_ld_contorno {
    bp_path ruta;
    bp_mat ctm;
    double grosor, inglete;
    int remate, junta;
    float r, g, b, a;
    bp_blend_mode bm;
} bp_ld_contorno;

typedef struct bp_bg1_item {
    bp_bg1_tipo tipo;
    int y0, y1;        /* filas a las que puede llegar */
    int x0, x1;        /* columnas a las que puede llegar */
    float r, g, b, a;  /* color y alfa (RECTS, PIXEL); alfa del grupo (GRUPO, SUPERFICIE) */
    bp_blend_mode bm;
    union {
        struct { bp_v4_trazo t; bp_bg1_geo g; } trazo;
        struct { bp_bg1_patron *pj; uint8_t *clip; /* máscara del relleno, propiedad del lienzo */ } patron;
        bp_ld_relleno *relleno;
        bp_ld_contorno *contorno;
        struct {
            void *rects;          /* copia de bp_dev_rect o bp_dev_rect16 */
            int n;
            bool f32, trazo;
            float half_w;         /* trazo: mitad del grosor, como en bp_k42_paint_stroke */
            bool cubre;           /* un rectángulo opaco que tapa entera la anchura en las filas [cy0, cy1] */
            float cy0, cy1;
        } rects;
        int pixel;                /* índice del píxel */
        bp_fj_rec *formulario;
        struct { struct bp_bg1_lienzo *hijo; int dx0, dy0; } grupo;
        struct { float *rgba; int w, h, dx0, dy0; } superficie;
    } u;
} bp_bg1_item;

typedef struct bp_bg1_lienzo {
    bp_surface *surf;
    float bg[4];
    uint8_t *rgba_out;
    int num_threads;
    bool pendiente;  /* abierto: la superficie no vale hasta vaciarlo */
    bool fondo;      /* página: el fondo aún no está escrito */
    bool convertido; /* rgba_out ya tiene la página */
    bp_bg1_item *it;
    int n, cap;
    int trazos;        /* BP_BG1_TRAZO en it */
    bool corta;        /* el trazo que venga empieza otra serie (bp_op_corta) */
    bp_trama *tramas;  /* al vaciar: los que se pintan juntos */
    int cubiertas;     /* lotes de it con rects.cubre (bp_ld_cubierta no busca si no hay) */
    size_t clip_bytes; /* máscaras (una por relleno, de w x h bytes) y tablas de patrón guardadas */
    bp_doc *doc;
    int prof;          /* profundidad del intérprete que lo llena */
    bool hijo;         /* lienzo de un formulario (BP_LD_GRUPO) */
    bp_surface superficie_hijo;
    bool recortado;    /* hijo: recorte a la /BBox, si no tiene los ejes de la superficie */
    bp_recorte recorte;
    struct bp_bg1_lienzo *pagina; /* el lienzo de la página (él mismo, si lo es) */
    size_t copias;     /* página: bytes de lo que guardan sus listas (y las de sus hijos) desde que se vació */
    bool sin_memoria;  /* página: una franja no tuvo memoria de trabajo y no se pintó */
} bp_bg1_lienzo;

/* Tope de las máscaras y las tablas guardadas: K0 las libera al acabar cada relleno; el lienzo las guarda
 * hasta vaciarse. Pasado el tope, el relleno vacía el lienzo y sigue la ruta de K0. */
#define BP_BG1_CLIP_MAX ((size_t)64u * 1024u * 1024u)
/* Niveles de lienzos hijos anidados (el de la página es el 0). */
#define BP_LD_NIVELES 8
/* Tope de lo que guardan las listas de LD1 (copias de caminos y rectángulos, texturas propias de los
 * formularios y superficies de los grupos), que K0 liberaría al acabar cada operación. Pasado el tope, la
 * operación vacía el lienzo y sigue la ruta de K0. */
#define BP_LD_COPIAS_MAX ((size_t)256u * 1024u * 1024u)

/* Cuenta n bytes más en el presupuesto de la página; false si no caben. */
static inline bool bp_ld_cabe(struct bp_bg1_lienzo *ld, size_t n) {
    struct bp_bg1_lienzo *p = ld->pagina;
    if (n > BP_LD_COPIAS_MAX - p->copias) return false;
    p->copias += n;
    return true;
}

/* El lienzo que está llenando el intérprete de este hilo (lo fijan bp_render_page y la captura de un grupo). */
static _Thread_local bp_bg1_lienzo *bp_bg1_ld;

/* El lienzo pendiente de esta superficie, si el intérprete es el que lo llena. */
static inline bp_bg1_lienzo *bp_bg1_activo(const bp_surface *surf, int depth) {
    bp_bg1_lienzo *ld = bp_bg1_ld;
    return (ld && depth == ld->prof && ld->pendiente && ld->surf == surf) ? ld : NULL;
}

/* Operadores que pueden llegar con el lienzo pendiente: los que no leen ni escriben la superficie y los que
 * pintan solo a través de un gancho del lienzo. Mostrar texto, si no es Type3 (sus CharProcs son contenido
 * que pinta en su sitio) ni recorta (Tr 4..7: el recorte de ET); el resto del texto solo cambia el estado. */
static inline bool bp_bg1_diferible(const bp_gstate *gs, uint32_t op) {
    switch (op) {
    case BP_OP1('m'): case BP_OP1('l'): case BP_OP1('c'): case BP_OP1('v'): case BP_OP1('y'):
    case BP_OP1('h'): case BP_OP2('r', 'e'):
    case BP_OP1('q'): case BP_OP1('Q'): case BP_OP2('c', 'm'):
    case BP_OP1('w'): case BP_OP1('J'): case BP_OP1('j'): case BP_OP1('M'): case BP_OP1('d'):
    case BP_OP1('i'): case BP_OP2('r', 'i'): case BP_OP2('g', 's'):
    case BP_OP1('g'): case BP_OP1('G'): case BP_OP2('r', 'g'): case BP_OP2('R', 'G'):
    case BP_OP1('k'): case BP_OP1('K'): case BP_OP2('c', 's'): case BP_OP2('C', 'S'):
    case BP_OP2('s', 'c'): case BP_OP2('S', 'C'): case BP_OP3('s', 'c', 'n'): case BP_OP3('S', 'C', 'N'):
    case BP_OP3('B', 'M', 'C'): case BP_OP3('B', 'D', 'C'): case BP_OP3('E', 'M', 'C'):
    case BP_OP2('M', 'P'): case BP_OP2('D', 'P'): case BP_OP2('B', 'X'): case BP_OP2('E', 'X'):
    case BP_OP1('n'): /* sin W, que ya lo ha vaciado */
    case BP_OP1('S'): case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'): case BP_OP2('D', 'o'):
        return true;
    case BP_OP2('B', 'T'): case BP_OP2('E', 'T'): case BP_OP2('T', 'f'): case BP_OP2('T', 'd'):
    case BP_OP2('T', 'D'): case BP_OP2('T', 'm'): case BP_OP2('T', '*'): case BP_OP2('T', 'c'):
    case BP_OP2('T', 'w'): case BP_OP2('T', 'z'): case BP_OP2('T', 'L'): case BP_OP2('T', 's'):
    case BP_OP2('T', 'r'):
        return true;
    case BP_OP2('T', 'j'): case BP_OP2('T', 'J'): case BP_OP1('\''): case BP_OP1('"'):
        return !gs->t3_font && !(gs->render_mode >= 4 && gs->render_mode <= 7);
    default:
        return false;
    }
}

static void bp_bg1_vaciar(bp_bg1_lienzo *ld, bool final);

/* Tope de la lista de un lienzo: 512 MiB de operaciones. Lleno, bp_bg1_hueco da NULL y la operación vacía el lienzo
 * (pinta lo guardado) y sigue la ruta de K0, como sin memoria; la lista vuelve a llenarse desde cero. */
#define BP_BG1_ITEMS_MAX ((size_t)512u * 1024u * 1024u)

/* Un hueco para una operación más, a cero; NULL sin memoria o con la lista llena. */
static bp_bg1_item *bp_bg1_hueco(bp_bg1_lienzo *ld) {
    if ((size_t)ld->n >= BP_BG1_ITEMS_MAX / sizeof(bp_bg1_item)) return NULL;
    if (ld->n == ld->cap) {
        int nc = ld->cap ? ld->cap * 2 : 1024;
        bp_bg1_item *ni = (bp_bg1_item *)realloc(ld->it, (size_t)nc * sizeof(*ni));
        if (!ni) return NULL;
        ld->it = ni;
        ld->cap = nc;
    }
    bp_bg1_item *it = &ld->it[ld->n];
    memset(it, 0, sizeof(*it));
    it->x1 = ld->surf->w;
    it->y1 = ld->surf->h;
    return it;
}

/* true si el trazo ha quedado guardado (V4G lo aceptaría); no toca la superficie. */
static bool bp_bg1_meter_trazo(bp_bg1_lienzo *ld, const bp_gstate *gs, const bp_path *path,
                               const bp_surface *surf) {
    if (ld->hijo || gs->clip_mask) return false;
    bp_v4_trazo t;
    if (!bp_rast_v4_preparar(path, gs->ctm, gs->line_width, gs->line_cap,
                             gs->dash_arr, gs->dash_len,
                             gs->stroke_rgb[0], gs->stroke_rgb[1], gs->stroke_rgb[2], gs->stroke_alpha,
                             gs->bm, gs->clip_mask, surf, &t)) {
        return false;
    }
    bp_bg1_item *it = bp_bg1_hueco(ld);
    if (!it) return false;
    it->tipo = BP_BG1_TRAZO;
    it->u.trazo.t = t;
    it->u.trazo.t.corta = ld->corta;
    ld->corta = false;
    ld->trazos++;
    ld->n++;
    return true;
}

/* B2: bp_conv_worker sobre npx píxeles (kripta_lienzo_franjas.inc, después de bp_conv_worker). */
static void bp_b2_conv8(const float *src, uint8_t *dst, size_t npx);

/* 1: guardado (el lienzo se queda clip); 0: K0 no pintaría nada (clip sigue siendo del llamador);
 * -1: no se ha podido guardar (el llamador vacía el lienzo y sigue la ruta de K0). */
static int bp_bg1_meter_patron(bp_bg1_lienzo *ld, bp_doc *doc, bp_arena *arena, const bp_val *pat_stm,
                               const float color[3], bp_mat page_ctm, bp_mat fill_ctm,
                               double rx0, double ry0, double rx1, double ry1,
                               uint8_t *clip, float alpha, bp_blend_mode bm, bp_surface *surf) {
    size_t npx = (size_t)surf->w * (size_t)surf->h;
    if (ld->hijo || ld->clip_bytes + npx > BP_BG1_CLIP_MAX) return -1;
    bp_bg1_item *it = bp_bg1_hueco(ld);
    if (!it) return -1;
    bp_bg1_patron *pj = NULL;
    int y0 = 0, y1 = 0;
    int r = bp_bg1_patron_preparar(doc, arena, pat_stm, color, page_ctm, fill_ctm, rx0, ry0, rx1, ry1,
                                   clip, alpha, bm, surf, ld->num_threads, &pj, &y0, &y1);
    if (r <= 0) return r;
    bp_b2_patron_periodo(pj, bp_b2_conv8);
    it->tipo = BP_BG1_PATRON;
    it->u.patron.pj = pj;
    it->u.patron.clip = clip;
    it->y0 = y0;
    it->y1 = y1;
    ld->n++;
    ld->clip_bytes += npx + bp_bg1_patron_bytes(pj);
    return 1;
}

/* LD1: relleno sólido sin recorte ni máscara suave (bp_paint_fill). true si ha quedado guardado o K0 no
 * pintaría nada; false: el llamador vacía el lienzo y sigue la ruta de K0. Las aristas se construyen al
 * vaciar, en paralelo (kripta_lienzo_franjas.inc); hasta entonces el relleno puede llegar a todas las filas. */
static bool bp_ld_meter_relleno(bp_bg1_lienzo *ld, const bp_gstate *gs, const bp_path *path, bool even_odd,
                                int num_threads) {
    if (gs->clip_mask || gs->smask_dict) return false;
    bp_bg1_item *it = bp_bg1_hueco(ld);
    if (!it) return false;
    int x0 = 0, x1 = 0;
    bool nada = false;
    bp_ld_relleno *f = bp_ld_relleno_preparar(path, gs->ctm, even_odd, gs->fill_rgb[0], gs->fill_rgb[1],
                                              gs->fill_rgb[2], gs->fill_alpha, gs->bm, ld->surf->w, ld->surf->h,
                                              num_threads, &x0, &x1, &nada);
    if (!f) return nada;
    /* la copia del camino y, al vaciar, sus aristas (del mismo orden) */
    if (!bp_ld_cabe(ld, 2u * ((size_t)path->pt_len * sizeof(bp_pt) + (size_t)path->sub_len * sizeof(bp_subpath)))) {
        bp_ld_relleno_liberar(f);
        return false;
    }
    it->tipo = BP_LD_RELLENO;
    it->u.relleno = f;
    it->x0 = x0;
    it->x1 = x1;
    ld->n++;
    return true;
}

static bool bp_ld_contorno_filas(const bp_ld_contorno *c, bp_surface *surf, int Y0, int Y1, bool solo_mirar,
                                 double *medio) {
    return bp_a70_stroke_band(&c->ruta, c->ctm, c->grosor, c->remate, c->junta, c->inglete, NULL, 0, 0.0, c->r, c->g,
                              c->b, c->a, c->bm, NULL, surf, Y0, Y1, solo_mirar, medio);
}

/* LD1: el trazo de grosor `grosor` del contorno de una cadena. true si ha quedado guardado o K0 no pintaría nada;
 * false: el llamador vacía el lienzo y sigue la ruta de K0. */
static bool bp_ld_meter_contorno(bp_bg1_lienzo *ld, const bp_gstate *gs, const bp_path *path, double grosor) {
    if (gs->clip_mask || gs->smask_dict || gs->dash_len > 0) return false;
    bp_ld_contorno c = {*path, gs->ctm, grosor, gs->miter_limit, gs->line_cap, gs->line_join,
                        gs->stroke_rgb[0], gs->stroke_rgb[1], gs->stroke_rgb[2], gs->stroke_alpha, gs->bm};
    double medio = 0.0;
    if (!bp_ld_contorno_filas(&c, ld->surf, 0, ld->surf->h, true, &medio)) return false;
    if (medio <= 0.0) return true;
    /* filas y columnas a las que puede llegar: la caja de los puntos con lo que sobresalen trazo y remates */
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (int i = 0; i < path->pt_len; i++) {
        double x, y;
        bp_mat_apply(gs->ctm, path->pts[i].x, path->pts[i].y, &x, &y);
        x0 = fmin(x0, x);
        y0 = fmin(y0, y);
        x1 = fmax(x1, x);
        y1 = fmax(y1, y);
    }
    if (!(x0 > -1e9 && y0 > -1e9 && x1 < 1e9 && y1 < 1e9)) return false;
    const double pad = 2.0 * medio + 3.0, w = (double)ld->surf->w, h = (double)ld->surf->h;
    bp_bg1_item *it = bp_bg1_hueco(ld);
    bp_ld_contorno *g;
    const size_t np = (size_t)path->pt_len * sizeof(bp_pt), ns = (size_t)path->sub_len * sizeof(bp_subpath);
    if (!it || !bp_ld_cabe(ld, sizeof(*g) + np + ns)) return false;
    g = (bp_ld_contorno *)malloc(sizeof(*g) + np + ns);
    if (!g) return false;
    *g = c;
    g->ruta.pts = (bp_pt *)(g + 1);
    g->ruta.subs = (bp_subpath *)(g->ruta.pts + path->pt_len);
    memcpy(g->ruta.pts, path->pts, np);
    memcpy(g->ruta.subs, path->subs, ns);
    it->tipo = BP_LD_CONTORNO;
    it->u.contorno = g;
    it->x0 = (int)fmin(fmax(floor(x0 - pad), 0.0), w);
    it->y0 = (int)fmin(fmax(floor(y0 - pad), 0.0), h);
    it->x1 = (int)fmin(fmax(ceil(x1 + pad), 0.0), w);
    it->y1 = (int)fmin(fmax(ceil(y1 + pad), 0.0), h);
    ld->n++;
    return true;
}

/* Puntos del contorno de una cadena para volver a abrir el lienzo: pintarla en un hilo cuesta más que repartir las
 * franjas a las que llega. */
#define BP_LD_REABRIR_PTS 2048

/* LD1: una cadena de texto (bp_kf_pintar) con el lienzo pendiente, o que lo vuelve a abrir. Su relleno va a la lista
 * como cualquier relleno sólido, con los argumentos con que bp_kf_pintar llamaría a bp_rast_fill_path (no par, un
 * hilo), y su trazo, detrás; lo guardado queda en false. Si algo no se puede guardar, antes se vacía el lienzo.
 * Con recorta (Tr 4..7, o un recorte de texto que ET aún no ha aplicado) no se vuelve a abrir: lo que se pinta con ese
 * recorte no pasa por la lista y quedaría debajo de la cadena. */
static void bp_ld_texto(const bp_gstate *gs, const bp_path *ruta, bool *rellena, bool *traza, double grosor,
                        bool recorta, bp_surface *surf, int depth) {
    bp_bg1_lienzo *ld = bp_bg1_ld;
    if (!ld || depth != ld->prof || surf != ld->surf) return;
    if (!ld->pendiente) {
        if (recorta || ld->hijo || gs->clip_mask || gs->smask_dict || ruta->pt_len < BP_LD_REABRIR_PTS) return;
        ld->pendiente = true;
    }
    if (*rellena && bp_ld_meter_relleno(ld, gs, ruta, false, 1)) *rellena = false;
    if (*traza && !*rellena && bp_ld_meter_contorno(ld, gs, ruta, grosor)) *traza = false;
    if (*rellena || *traza) bp_bg1_vaciar(ld, false);
}

/* Pinta lo pendiente en surf: lo que sigue la lee. */
static void bp_ld_leer(const bp_surface *surf, int depth) {
    bp_bg1_lienzo *ld = bp_bg1_activo(surf, depth);
    if (ld) bp_bg1_vaciar(ld, false);
}

/* LD1: el polígono de un píxel del intérprete (bp_composite_pixel en idx). */
static bool bp_ld_meter_pixel(bp_bg1_lienzo *ld, int idx, float r, float g, float b, float a, bp_blend_mode bm) {
    bp_bg1_item *it = bp_bg1_hueco(ld);
    if (!it) return false;
    it->tipo = BP_LD_PIXEL;
    it->u.pixel = idx;
    it->x0 = idx % ld->surf->w;
    it->x1 = it->x0 + 1;
    it->y0 = idx / ld->surf->w;
    it->y1 = it->y0 + 1;
    it->r = r; it->g = g; it->b = b; it->a = a;
    it->bm = bm;
    ld->n++;
    return true;
}

/* En kripta_lienzo_grabar.inc. */
static bool bp_ld_meter_rects(bp_bg1_lienzo *ld, const struct bp_rect_batch *rb, const uint8_t *clip_mask, bool trazo,
                              float half_w, float r, float g, float b, float alpha);
static bool bp_ld_meter_formulario(bp_bg1_lienzo *ld, bp_doc *doc, bp_arena *arena, bp_func_cache *fc,
                                   const bp_val *xobj, const bp_val *resources, bp_mat base_ctm, const bp_gstate *gs, int num_threads,
                                   int depth);

