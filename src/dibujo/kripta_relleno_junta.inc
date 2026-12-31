/* SPDX-License-Identifier: AGPL-3.0-only */
/* La junta de dos rellenos seguidos que se tocan (Kripta Studios, 2026-12-25). Incluido por bp_render.c.
 *
 * Dos cuadriláteros opacos con un lado común, como las franjas de un fondo a rayas girado, cubren entre los dos cada píxel de la
 * junta: a uno le toca a y al otro 1 - a. Compuestos por separado, como si no tuvieran que ver, asoma a (1 - a) del fondo, una raya
 * clara. Lo exacto (ISO 32000-1, 11.3: la composición es punto a punto) es a A + (1 - a) B.
 *
 * Al pintar B justo después de A, B se mete unos píxeles por debajo de A, hasta donde A cubre entero, y se repinta la orilla de A:
 * cada píxel de la junta queda con a A + (1 - a) B, en la superficie, en el lote de C1 o en la cola que sea, porque son dos
 * rellenos más. Los extremos de la junta, donde A tiene otro borde, se quedan como estaban. Los de lados rectos no entran: casan
 * con la rejilla. Tampoco los translúcidos ni las franjas más estrechas que lo que se repinta. Con un recorte, los tres rellenos se
 * pintan dentro de él y su cobertura cuenta una vez, al quitarlo (bp_rs_ante_junta). */

#define BP_JT_MISMO 0.02 /* dos esquinas a menos de esto son la misma, en píxeles: se escriben con pocos decimales */
#define BP_JT_HOLGURA 0.1 /* en píxeles, para el redondeo */
#define BP_JT_ALTO 5.0   /* lo que tiene que medir A, para que lo repintado no llegue a sus otros bordes */
#define BP_JT_LADO_B 3.6 /* a los lados, lo que se deja sin tocar: en B y en A */
#define BP_JT_LADO_A 0.8

/* El último relleno, si es un cuadrilátero de los que entran y desde entonces no se ha pintado ni recortado nada. */
enum { BP_JT_HAY = 1,    /* lo hay */
       BP_JT_SIGUE = 2,  /* lo había al llegar la orden de rellenar en curso */
       BP_JT_ESPERA = 4  /* la orden en curso es un relleno que aún no ha pasado por bp_paint_fill */ };
typedef struct bp_jt_estado {
    unsigned que;
    const float *rgba;
    bp_pt p[4];
    float rgb[3];
} bp_jt_estado;
static _Thread_local bp_jt_estado bp_jt;

/* Operadores que no leen ni escriben la superficie: con ellos puede seguir pendiente el lote. `S` lo decide su
 * propio caso. Los demás cortan también la serie de rectas que se pintan juntas (kripta_trazo_trama.inc), aunque no lleguen a
 * pintar nada: así las series son las mismas en el lote, en el lienzo diferido (bp_bg1_lienzo.corta) y en el contenido por
 * trozos. n solo puede recortar detrás de W, que ya corta; ET y Q, bp_v4_lote_recorte. */
static inline bool bp_op_inocuo(uint32_t op) {
    switch (op) {
    case BP_OP1('m'): case BP_OP1('l'): case BP_OP1('c'): case BP_OP1('v'): case BP_OP1('y'):
    case BP_OP1('h'): case BP_OP2('r', 'e'):
    case BP_OP1('S'): case BP_OP1('n'):
    case BP_OP1('q'): case BP_OP1('Q'): case BP_OP2('c', 'm'):
    case BP_OP1('w'): case BP_OP1('J'): case BP_OP1('j'): case BP_OP1('M'): case BP_OP1('d'):
    case BP_OP1('i'): case BP_OP2('r', 'i'): case BP_OP2('g', 's'):
    case BP_OP1('g'): case BP_OP1('G'): case BP_OP2('r', 'g'): case BP_OP2('R', 'G'):
    case BP_OP1('k'): case BP_OP1('K'): case BP_OP2('c', 's'): case BP_OP2('C', 'S'):
    case BP_OP2('s', 'c'): case BP_OP2('S', 'C'): case BP_OP3('s', 'c', 'n'): case BP_OP3('S', 'C', 'N'):
    case BP_OP3('B', 'M', 'C'): case BP_OP3('B', 'D', 'C'): case BP_OP3('E', 'M', 'C'):
    case BP_OP2('M', 'P'): case BP_OP2('D', 'P'): case BP_OP2('B', 'X'): case BP_OP2('E', 'X'):
    case BP_OP2('B', 'T'): case BP_OP2('E', 'T'): case BP_OP2('T', 'f'): case BP_OP2('T', 'd'):
    case BP_OP2('T', 'D'): case BP_OP2('T', 'm'): case BP_OP2('T', '*'): case BP_OP2('T', 'c'):
    case BP_OP2('T', 'w'): case BP_OP2('T', 'z'): case BP_OP2('T', 'L'): case BP_OP2('T', 's'):
    case BP_OP2('T', 'r'):
        return true;
    default:
        return false;
    }
}

static inline bool bp_jt_op_rellena(uint32_t op) { return op == BP_OP1('f') || op == BP_OP1('F') || op == BP_OP2('f', '*'); }

/* Ante cada orden, antes de pintar lo aplazado: solo las que no pintan ni recortan dejan la junta pendiente. vale: el relleno no va a
 * un grupo knockout ni lleva un recorte pendiente. Los dos rellenos tienen que verse con el mismo recorte: W y lo demás que lo cambia
 * corta, y Q y las marcas de una capa, si lo cambian. No vale comparar la máscara: entre uno y otro puede rehacerse la misma.
 * Solo hace falta llamarla con jt->que distinto de 0: son millones de órdenes, y con casi ninguna lo está. jt es &bp_jt. */
static void bp_jt_orden(bp_jt_estado *jt, const bp_doc *doc, uint32_t op, const bp_gstate *pila, int gs_top, bool vale) {
    if (bp_jt_op_rellena(op)) {
        jt->que = vale && (jt->que & BP_JT_HAY) ? BP_JT_SIGUE | BP_JT_ESPERA : 0u;
        return;
    }
    bool hay = (jt->que & BP_JT_HAY) && bp_op_inocuo(op) && op != BP_OP1('S');
    if (hay && op == BP_OP1('Q')) hay = gs_top == 0 || (gs_top < BP_MAX_GSTATE - 1 && bp_gs_recorte(&pila[gs_top]) == bp_gs_recorte(&pila[gs_top - 1]));
    else if (hay && (op == BP_OP3('B', 'D', 'C') || op == BP_OP3('E', 'M', 'C'))) hay = !bp_oc_activo(doc);
    jt->que = hay ? BP_JT_HAY : 0u;
}

/* Justo antes del bp_paint_fill de la orden de rellenar en curso. */
static inline void bp_jt_rellenar(int pending_clip) {
    if (bp_jt.que == 0u && pending_clip == 0) bp_jt.que = BP_JT_ESPERA;
}

/* Las cuatro esquinas de path en la superficie, si es un paralelogramo oblicuo de lados de más de un píxel. */
static bool bp_jt_cuadro(const bp_path *path, bp_mat m, bp_pt p[4]) {
    if (path->sub_len != 1) return false;
    const bp_pt *q = &path->pts[path->subs[0].start];
    int n = BP_SUB_COUNT(&path->subs[0]);
    if (n == 5 && q[4].x == q[0].x && q[4].y == q[0].y) n = 4;
    if (n != 4) return false;
    for (int i = 0; i < 4; i++) {
        bp_mat_apply(m, q[i].x, q[i].y, &p[i].x, &p[i].y);
        if (!(fabs(p[i].x) < 1e6 && fabs(p[i].y) < 1e6)) return false;
    }
    if (hypot(p[0].x - p[1].x + p[2].x - p[3].x, p[0].y - p[1].y + p[2].y - p[3].y) > BP_JT_MISMO) return false;
    bool oblicuo = false;
    for (int i = 0; i < 2; i++) {
        const double dx = fabs(p[i + 1].x - p[i].x), dy = fabs(p[i + 1].y - p[i].y);
        if (!(hypot(dx, dy) > 1.0)) return false;
        oblicuo |= dx > 0.0625 && dy > 0.0625;
    }
    return oblicuo;
}

static inline bool bp_jt_igual(bp_pt a, bp_pt b) { return fabs(a.x - b.x) < BP_JT_MISMO && fabs(a.y - b.y) < BP_JT_MISMO; }

static inline bp_pt bp_jt_punto(bp_pt o, bp_pt u, double s, bp_pt v, double t) {
    return (bp_pt){o.x + s * u.x + t * v.x, o.y + s * u.y + t * v.y};
}

/* El relleno de path con gs, el de la orden en curso (BP_JT_ESPERA): si toca al de antes, deja en *mas el suyo alargado por debajo de él
 * y en *orilla la del otro, con su color en rgb, y da true. Si vale, lo apunta. */
static bool bp_jt_relleno(const bp_gstate *gs, const bp_path *path, const bp_surface *surf, bp_path *mas, bp_path *orilla, float rgb[3]) {
    bp_pt b[4];
    const unsigned que = bp_jt.que;
    bp_jt.que = 0u;
    const bool vale = !bp_jt_sin_cupo && gs->fill_alpha >= 0.999f && gs->bm == BP_BM_NORMAL && !gs->smask_dict && gs->fill_cs != BP_CS_PATTERN &&
                      surf->rgba && bp_jt_cuadro(path, gs->ctm, b);
    const bool sigue = vale && (que & BP_JT_SIGUE) && bp_jt.rgba == surf->rgba;
    bp_pt a[4];
    memcpy(a, bp_jt.p, sizeof(a));
    memcpy(rgb, bp_jt.rgb, 3 * sizeof(float));
    if (!vale) return false;
    bp_jt.que = BP_JT_HAY;
    bp_jt.rgba = surf->rgba;
    memcpy(bp_jt.p, b, sizeof(b));
    memcpy(bp_jt.rgb, gs->fill_rgb, sizeof(bp_jt.rgb));
    for (int k = 0; sigue && k < 16; k++) {
        const int i = k >> 2, j = k & 3;
        const bp_pt s = a[i], f = a[(i + 1) & 3], z = a[(i + 3) & 3], b0 = b[j], b1 = b[(j + 1) & 3], w = b[(j + 3) & 3];
        const bool recta = bp_jt_igual(s, b0) && bp_jt_igual(f, b1);
        if (!recta && !(bp_jt_igual(s, b1) && bp_jt_igual(f, b0))) continue;
        /* u, a lo largo de la junta, y v, por el otro lado de A: los dos, por píxel de distancia a los bordes que cruzan. */
        const double ux = f.x - s.x, uy = f.y - s.y, vx = z.x - s.x, vy = z.y - s.y, area = fabs(ux * vy - uy * vx);
        const double alto = area / hypot(ux, uy), ancho = area / hypot(vx, vy);
        if (!(alto >= BP_JT_ALTO && ancho > 2.0 * BP_JT_LADO_B + 1.0)) return false;
        if ((ux * (w.y - b0.y) - uy * (w.x - b0.x)) * (ux * vy - uy * vx) >= 0.0) return false; /* B está encima de A */
        const bp_pt u = {ux, uy}, v = {vx, vy};
        /* Un píxel cortado por la junta no llega más allá de lo que mide a lo ancho de ella: hasta ahí se mete B, y de A se repinta lo
         * que cubre entero todo píxel que B toque. */
        const double pixel = (fabs(ux) + fabs(uy)) / hypot(ux, uy) + BP_JT_HOLGURA;
        const double su = BP_JT_LADO_B / ancho, sa = BP_JT_LADO_A / ancho, tv = pixel / alto, ta = 2.0 * pixel / alto;
        const bp_pt e[4] = {bp_jt_punto(s, u, su, v, 0.0), bp_jt_punto(s, u, su, v, tv), bp_jt_punto(s, u, 1.0 - su, v, tv),
                            bp_jt_punto(s, u, 1.0 - su, v, 0.0)};
        /* B desde su esquina j, con el saliente por medio de la junta. */
        bp_path_move(mas, b0.x, b0.y);
        for (int q = 0; q < 4; q++) bp_path_line(mas, e[recta ? q : 3 - q].x, e[recta ? q : 3 - q].y);
        for (int q = 1; q < 4; q++) bp_path_line(mas, b[(j + q) & 3].x, b[(j + q) & 3].y);
        bp_path_close(mas);
        const bp_pt o[4] = {bp_jt_punto(s, u, sa, v, 0.0), bp_jt_punto(s, u, 1.0 - sa, v, 0.0), bp_jt_punto(s, u, 1.0 - sa, v, ta),
                            bp_jt_punto(s, u, sa, v, ta)};
        for (int q = 0; q < 4; q++) (q ? bp_path_line : bp_path_move)(orilla, o[q].x, o[q].y);
        bp_path_close(orilla);
        return true;
    }
    return false;
}
