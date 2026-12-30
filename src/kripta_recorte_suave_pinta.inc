/* SPDX-License-Identifier: AGPL-3.0-only */
/* Recorte con su cobertura: apuntar, activar y mezclar (Kripta Studios, 2026-12-24). Ver kripta_recorte_suave.inc. */

/* El nivel de la pila que comparten los q que no caben en ella: lo de los de fuera está en hondos. */
static inline int bp_rs_tope(const bp_rs_marco *m) { return m->hondos->n > 0 ? m->hondos->nivel : m->niveles - 1; }

/* Los q abiertos donde gs es el estado actual; -1 si no es de esta pila. */
static int bp_rs_nivel(const bp_rs_marco *m, const bp_gstate *gs) {
    const uintptr_t p = (uintptr_t)gs, b = (uintptr_t)m->base;
    if (p < b || p >= b + (uintptr_t)m->niveles * sizeof(bp_gstate)) return -1;
    const int i = (int)((p - b) / sizeof(bp_gstate));
    return i == bp_rs_tope(m) ? i + m->hondos->n : i;
}

static bp_gstate *bp_rs_estado(const bp_rs_marco *m, int nivel) {
    const int tope = bp_rs_tope(m);
    if (nivel < tope) return &m->base[nivel];
    return nivel - tope < m->hondos->n ? &m->hondos->v[nivel - tope].gs : &m->base[tope];
}

/* Un número para el trayecto, con las cajas que no se ven, y su matriz: el mismo si se repite. */
static uint64_t bp_rs_firmar(const bp_path *path, bp_mat m, bool even_odd) {
    const uint64_t s = bp_path_sello(path) ^ path->cajas_sin_ver;
    return bp_huella(bp_huella(even_odd ? 3u : 5u, &m, sizeof(m)), &s, sizeof(s));
}

/* ¿Es el mismo trayecto? Si a alguno le faltan vértices porque no se ven, por lo que ha escrito el contenido. Si los dos han pasado por el
 * lote de cajas, también: el mismo puede tener otros vértices, porque allí unas van redondeadas y otras no (bp_caja_huella). */
static bool bp_rs_mismo_trayecto(const bp_path *a, const bp_path *b) {
    if (a->sub_len != b->sub_len || a->cajas_sin_ver != b->cajas_sin_ver) return false;
    if (a->resumida || b->resumida) return bp_path_sello(a) == bp_path_sello(b);
    if (a->sello_pts > 0 && b->sello_pts > 0 && bp_path_sello(a) == bp_path_sello(b)) return true;
    return a->pt_len == b->pt_len && (a->pt_len == 0 || memcmp(a->pts, b->pts, (size_t)a->pt_len * sizeof(bp_pt)) == 0) &&
           (a->sub_len == 0 || memcmp(a->subs, b->subs, (size_t)a->sub_len * sizeof(bp_subpath)) == 0);
}

/* ¿Son la misma matriz? Una traslación de ida y vuelta la deja a unas milmillonésimas de píxel, y no lo mismo en cada ventana. */
static bool bp_rs_misma_matriz(const bp_mat *a, const bp_mat *b) {
    const double t = 1e-12 * fmax(fmax(fabs(a->a), fabs(a->b)), fmax(fabs(a->c), fabs(a->d)));
    return fabs(a->a - b->a) <= t && fabs(a->b - b->b) <= t && fabs(a->c - b->c) <= t && fabs(a->d - b->d) <= t &&
           fabs(a->e - b->e) <= 1e-6 && fabs(a->f - b->f) <= 1e-6;
}

/* ¿Es path, en la superficie, de lados paralelos a los ejes? Lo que no recorta nada, o lo recorta todo, también. Con margen: un sesgo de
 * justo .0001 no puede depender del último bit. */
#define BP_RS_EJES (1e-4 + 1e-9)
static bool bp_rs_de_ejes(const bp_path *path, bp_mat m) {
    if (path->resumida && path->curva_fuera) return false; /* en la página no es solo de rectas */
    for (int i = 0; i < path->sub_len; i++) {
        const bp_pt *q = &path->pts[path->subs[i].start];
        const int n = BP_SUB_COUNT(&path->subs[i]);
        for (int j = 0; j < n; j++) {
            const bp_pt a = q[j], b = q[j + 1 < n ? j + 1 : 0];
            const double dx = b.x - a.x, dy = b.y - a.y;
            if (fabs(m.a * dx + m.c * dy) > BP_RS_EJES && fabs(m.b * dx + m.d * dy) > BP_RS_EJES) return false;
        }
    }
    return true;
}

/* ¿Es el relleno de path el de un recorte activo? Entonces cubre entero lo que se ve dentro: su borde ya lo lleva el recorte. */
static bool bp_rs_de_recorte(const bp_path *path, bp_mat ctm, bool even_odd) {
    const bp_rs_marco *m = bp_rs_tls;
    for (int k = 0; m && k < m->n; k++) {
        const bp_rs_entrada *e = &m->e[k];
        if (!e->activo || e->fino || e->ruta.sub_len != path->sub_len) continue;
        if (e->ruta.pt_len != path->pt_len && !e->ruta.resumida && !path->resumida) continue;
        if (e->even_odd == (even_odd && !bp_rs_misma_regla(path, ctm)) && bp_rs_misma_matriz(&e->ctm, &ctm) &&
            bp_rs_mismo_trayecto(&e->ruta, path)) return !bp_rs_de_ejes(path, ctm);
    }
    return false;
}

/* ¿Es path un rectángulo girado o sesgado? Con sus esquinas a menos de medio píxel: se escriben con pocos decimales. */
static bool bp_rs_girado(const bp_path *path, bp_mat m) {
    int n = path->sub_len == 1 ? BP_SUB_COUNT(&path->subs[0]) : 0;
    const bp_pt *q = path->sub_len == 1 ? &path->pts[path->subs[0].start] : NULL;
    if (n == 5 && q[4].x == q[0].x && q[4].y == q[0].y) n = 4;
    if (n != 4) return false;
    const double x = q[0].x - q[1].x + q[2].x - q[3].x, y = q[0].y - q[1].y + q[2].y - q[3].y;
    return fabs(m.a * x + m.c * y) < 0.5 && fabs(m.b * x + m.d * y) < 0.5;
}

/* Los lados oblicuos del cuadrilátero p por los que va algún tramo recto de e, a menos de un píxel: el bit i, el de p[i] a la
 * siguiente. Los de lados rectos no cuentan. */
static unsigned bp_rs_lados(const bp_rs_entrada *e, const bp_pt p[4]) {
    unsigned lados = 0u;
    if (e->ruta.pt_len + (bp_ko_con_forma() ? e->ruta.callados : 0) > BP_RS_LADOS) return 0u; /* en una ventana, como en la página */
    for (int i = 0; i < 4; i++) {
        const bp_pt s = p[i], f = p[(i + 1) & 3];
        const double dx = f.x - s.x, dy = f.y - s.y, largo = hypot(dx, dy);
        if (!(fabs(dx) > 0.0625 && fabs(dy) > 0.0625 && largo < BP_RS_LEJOS)) continue;
        for (int k = 0; k < e->ruta.sub_len; k++) {
            const bp_pt *q = &e->ruta.pts[e->ruta.subs[k].start];
            const int n = BP_SUB_COUNT(&e->ruta.subs[k]);
            double t[2] = {0.0, 0.0}, d[2] = {INFINITY, INFINITY}; /* a lo largo del lado y desde su recta: el punto de antes y éste */
            for (int j = 0; j <= n && n > 1; j++) {
                bp_pt a;
                bp_mat_apply(e->ctm, q[j % n].x, q[j % n].y, &a.x, &a.y);
                t[0] = t[1];
                d[0] = d[1];
                t[1] = ((a.x - s.x) * dx + (a.y - s.y) * dy) / largo;
                d[1] = fabs((a.y - s.y) * dx - (a.x - s.x) * dy) / largo;
                if (d[0] < 1.0 && d[1] < 1.0 && fmin(fmax(t[0], t[1]), largo) - fmax(fmin(t[0], t[1]), 0.0) > 1.0) lados |= 1u << i;
            }
        }
    }
    return lados;
}

/* gs va a pintar una imagen, el cuadrado unidad, por centros: el recorte sin activar que comparte con ella un lado oblicuo se queda como estaba. */
static void bp_rs_ante_imagen(const bp_gstate *gs) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || m->pendientes == 0 || m->roto != BP_RS_SANO || !gs->clip_mask) return;
    bp_pt p[4];
    for (int i = 0; i < 4; i++) bp_mat_apply(gs->ctm, i == 1 || i == 2 ? 1.0 : 0.0, i >= 2 ? 1.0 : 0.0, &p[i].x, &p[i].y);
    const int nivel = bp_rs_nivel(m, gs);
    for (int k = 0; k < m->n; k++) {
        bp_rs_entrada *e = &m->e[k];
        if (e->duro || e->activo || e->nivel > nivel || bp_rs_lados(e, p) == 0u) continue;
        e->duro = true;
        m->pendientes--;
    }
    bp_rs_ante(gs);
}

/* ¿Comparte un lado oblicuo la imagen que va a pintar gs con alguno de sus recortes? Aparte, para que bp_c1_antes_op, por el que pasa
 * cada orden, no cargue con ella. */
__attribute__((noinline)) static bool bp_rs_imagen_comparte(const bp_gstate *gs) {
    const bp_rs_marco *m = bp_rs_tls;
    bp_pt p[4];
    for (int i = 0; i < 4; i++) bp_mat_apply(gs->ctm, i == 1 || i == 2 ? 1.0 : 0.0, i >= 2 ? 1.0 : 0.0, &p[i].x, &p[i].y);
    for (int k = 0; m && k < m->n; k++) if (bp_rs_lados(&m->e[k], p) != 0u) return true;
    return false;
}

/* ¿Caben en BP_RS_MEDIOS los píxeles por los que pasa path? Como mucho son lo que recorre a lo ancho y a lo alto; una curva resumida
 * cuenta lo mismo que entera, y lo que cae fuera de la página, también. */
static bool bp_rs_cabe(const bp_path *path, bp_mat m) {
    double x = path->curvas_largo[0], y = path->curvas_largo[1];
    for (int i = 0; i < path->sub_len; i++) {
        const bp_pt *q = &path->pts[path->subs[i].start];
        const int n = BP_SUB_COUNT(&path->subs[i]);
        for (int j = 0; j < n; j++) {
            x += fabs(q[j + 1 < n ? j + 1 : 0].x - q[j].x);
            y += fabs(q[j + 1 < n ? j + 1 : 0].y - q[j].y);
        }
    }
    return (fabs(m.a) + fabs(m.b)) * x + (fabs(m.c) + fabs(m.d)) * y + (path->faltan_cajas > 0 ? path->cajas_largo : 0.0) <= BP_RS_MEDIOS;
}

/* La caja de path, en caja; 0 si no lleva cobertura: demasiados puntos o bordes, o puntos demasiado lejos; 1 si la lleva, y -1 si por sus
 * bordes solo puede llevarla lo más fino que un píxel, o -2 si además podría pasar de BP_RS_MEDIOS. En una ventana los puntos y los bordes
 * se cuentan en la página entera, contra su área: en una estrecha no pueden ser demasiados unos que en la página no lo son, ni al revés. De
 * una curva que no se ve entera, los vértices que tendría allí. */
static int bp_rs_medir(const bp_path *path, bp_mat m, int ancho, int alto, int caja[4]) {
    if (path->pt_len + path->pagina_puntos > BP_RS_PUNTOS || (path->sub_len <= 0 && path->faltan_cajas == 0)) return 0;
    const double w = ancho, h = alto, *e = bp_c1_entera, suya[4] = {0.0, 0.0, w, h};
    if (!(e[0] < e[2] && e[1] < e[3])) e = suya;
    double x0 = w, x1 = 0.0, y0 = h, y1 = 0.0;
    double g[4] = {e[2], e[3], e[0], e[1]}, bordes = 0.0; /* en la página entera: la caja, y las filas que cruza cada borde, sumadas */
    if (path->faltan_cajas > 0) { /* con las que no se ven */
        memcpy(g, path->cajas_borde, sizeof(g));
        bordes = path->cajas_borde[4];
    }
    if (path->con_pagina) {
        const double *c = path->pagina_borde;
        for (int k = 0; k < 2; k++) {
            if (!(c[k] >= -BP_RS_LEJOS && c[k + 2] <= BP_RS_LEJOS)) return 0;
            g[k] = fmin(g[k], fmin(fmax(c[k], e[k]), e[k + 2]));
            g[k + 2] = fmax(g[k + 2], fmin(fmax(c[k + 2], e[k]), e[k + 2]));
        }
        bordes += c[4];
    }
    for (int i = 0; i < path->sub_len; i++) {
        const bp_subpath *u = &path->subs[i];
        const bp_pt *q = &path->pts[u->start];
        double antes = 0.0;
        for (int j = 0; j < BP_SUB_COUNT(u); j++) {
            double x = m.a * q[j].x + m.c * q[j].y + m.e, y = m.b * q[j].x + m.d * q[j].y + m.f;
            if (!(fabs(x) <= BP_RS_LEJOS && fabs(y) <= BP_RS_LEJOS)) return 0; /* tampoco si no es un número */
            const double gx = fmin(fmax(x, e[0]), e[2]), gy = fmin(fmax(y, e[1]), e[3]);
            g[0] = fmin(g[0], gx);
            g[1] = fmin(g[1], gy);
            g[2] = fmax(g[2], gx);
            g[3] = fmax(g[3], gy);
            if (j > 0) bordes += fabs(gy - antes);
            antes = gy;
            x = fmin(fmax(x, 0.0), w);
            y = fmin(fmax(y, 0.0), h);
            x0 = fmin(x0, x);
            x1 = fmax(x1, x);
            y0 = fmin(y0, y);
            y1 = fmax(y1, y);
        }
    }
    caja[0] = x0 > 1.0 ? (int)x0 - 1 : 0; /* con un píxel de margen para el redondeo */
    caja[1] = y0 > 1.0 ? (int)y0 - 1 : 0;
    caja[2] = x1 < w - 2.0 ? (int)x1 + 2 : ancho;
    caja[3] = y1 < h - 2.0 ? (int)y1 + 2 : alto;
    if (caja[0] > caja[2]) caja[0] = caja[2];
    if (caja[1] > caja[3]) caja[1] = caja[3];
    const double tope = BP_RS_BORDES + 0.0625 * (g[2] - g[0]) * (g[3] - g[1]);
    if (bordes <= tope) return 1;
    return !(bordes <= BP_RS_FINOS * tope) ? 0 : bp_rs_cabe(path, m) ? -1 : -2;
}

static int bp_rs_por_valor(const void *a, const void *b) {
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Una coordenada en partes de píxel (bp_rs_area). Se mueve con la ventana sin que cambie nada, y con margen: un lado justo entre dos
 * partes no puede depender del último bit. De ocho en ocho partes, que son los dieciseisavos del lote de cajas: después de una que se sale
 * mucho las demás van sin redondear, y dos recortes a 0,02 px no pueden ser uno solo o dos según lo que haya delante. Un píxel justo es fino. */
#define BP_RS_UNO 128
#define BP_RS_FINO (BP_RS_UNO + 1)
static inline double bp_rs_partes(double v) { return 8.0 * floor(v * (BP_RS_UNO / 8) + (0.5 + 1e-4 / 8)); }

/* ¿Puede dejar path, de lados de ejes, una figura de un píxel o menos? No, si son cajas de más que no se pisan, ni si no tiene dos lados
 * paralelos a menos de eso. Con muchos trayectos en la página entera no se mira: costaría más que pintar. */
#define BP_RS_FINOS_MAX BP_SIN_VER /* bp_rs_area mira, en cada altura distinta, todos los lados vivos: crece con el cuadrado */
typedef struct { double c[4]; } bp_rs_rect;
static int bp_rs_por_x(const void *a, const void *b) { return bp_rs_por_valor(a, b); }
static bool bp_rs_cajas_gordas(const bp_path *path, bp_mat m) {
    const int todas = path->sub_len + path->faltan_cajas;
    bp_rs_rect pocas[16], *r = todas <= 16 ? pocas : (bp_rs_rect *)malloc((size_t)todas * sizeof(*r));
    bool si = r != NULL;
    if (!si) bp_pintura_dudosa();
    for (int i = path->sub_len; si && i < todas; i++) {
        double *c = r[i].c;
        for (int k = 0; k < 4; k++) c[k] = bp_rs_partes(path->sin_ver[i - path->sub_len][k]);
        si = c[2] - c[0] > BP_RS_FINO && c[3] - c[1] > BP_RS_FINO;
    }
    for (int i = 0; si && i < path->sub_len; i++) {
        const bp_pt *q = &path->pts[path->subs[i].start];
        const int n = BP_SUB_COUNT(&path->subs[i]);
        si = n == 4 || (n == 5 && q[4].x == q[0].x && q[4].y == q[0].y);
        if (!si) break;
        double *c = r[i].c;
        bp_pt a, b;
        bp_mat_apply(m, q[0].x, q[0].y, &a.x, &a.y);
        bp_mat_apply(m, q[2].x, q[2].y, &b.x, &b.y); /* de lados de ejes, la esquina opuesta */
        c[0] = bp_rs_partes(fmin(a.x, b.x));
        c[1] = bp_rs_partes(fmin(a.y, b.y));
        c[2] = bp_rs_partes(fmax(a.x, b.x));
        c[3] = bp_rs_partes(fmax(a.y, b.y));
        si = c[2] - c[0] > BP_RS_FINO && c[3] - c[1] > BP_RS_FINO;
    }
    if (si) qsort(r, (size_t)todas, sizeof(*r), bp_rs_por_x);
    for (int i = 0; si && i < todas; i++)
        for (int j = i + 1; si && j < todas && r[j].c[0] < r[i].c[2]; j++) si = r[j].c[1] >= r[i].c[3] || r[j].c[3] <= r[i].c[1];
    if (r != pocas) free(r);
    return si;
}

/* Los píxeles de la página entera, e, por los que pasa el borde de una caja, en partes: como mucho, los que puede dejar a medias. */
static int64_t bp_rs_tocados(const double c[4], const double e[4]) {
    int64_t p[4], n[2];
    for (int k = 0; k < 4; k++) p[k] = (int64_t)bp_clampd(c[k], (e[k & 1] - 1.0) * BP_RS_UNO, (e[(k & 1) + 2] + 1.0) * BP_RS_UNO);
    for (int k = 0; k < 2; k++) n[k] = (int64_t)floor((double)p[k + 2] / BP_RS_UNO) - (int64_t)floor((double)p[k] / BP_RS_UNO) + 1;
    return n[0] <= 2 || n[1] <= 2 ? n[0] * n[1] : 2 * (n[0] + n[1]);
}

/* Solo lo que pinta la página directamente: una celda, un grupo o un formulario pueden ir en otra superficie según la ventana. */
static bool bp_rs_admite_fino(const bp_rs_marco *m, const bp_path *path) {
    return m->depth == 0 && !(m->surf->muestras > 0.0f) && !path->de_texto;
}

static bool bp_rs_puede_fino(const bp_path *path, bp_mat m, int ancho, int alto_) {
    if ((int64_t)path->sub_len + path->faltan_cajas > BP_RS_FINOS_MAX || path->pt_len + 4LL * path->faltan_cajas > 4 * BP_RS_FINOS_MAX ||
        path->sin_ver_len != path->faltan_cajas || bp_rs_cajas_gordas(path, m)) return false;
    const double suya[4] = {0.0, 0.0, ancho, alto_}, *e = bp_c1_entera[0] < bp_c1_entera[2] && bp_c1_entera[1] < bp_c1_entera[3] ? bp_c1_entera : suya;
    int64_t tocados = 0;
    double corto[256];
    const size_t n = (size_t)path->pt_len + 2u * (size_t)path->faltan_cajas;
    double *v = 2u * n <= 256u ? corto : (double *)malloc(2u * n * sizeof(double));
    if (!v) {
        bp_pintura_dudosa();
        return false;
    }
    size_t nx = 0, ny = 0; /* las x desde el principio, y las y desde el final */
    for (int i = 0; i < path->faltan_cajas; i++) {
        const double *q = path->sin_ver[i];
        double c[4];
        for (int k = 0; k < 4; k++) c[k] = bp_rs_partes(q[k]);
        for (int k = 0; k < 4; k++) {
            if (!(q[(k ^ 1) & 1 ? 3 : 2] - q[(k ^ 1) & 1] > BP_RS_EJES)) continue;
            if (k & 1) v[2u * n - ++ny] = c[k];
            else v[nx++] = c[k];
        }
        tocados += bp_rs_tocados(c, e);
    }
    for (int i = 0; i < path->sub_len; i++) {
        const bp_pt *q = &path->pts[path->subs[i].start];
        const int k = BP_SUB_COUNT(&path->subs[i]);
        const bool caja = k == 4 || (k == 5 && q[4].x == q[0].x && q[4].y == q[0].y); /* de lados de ejes */
        for (int j = 0; j < k; j++) {
            bp_pt a, b;
            bp_mat_apply(m, q[j].x, q[j].y, &a.x, &a.y);
            bp_mat_apply(m, q[j + 1 < k ? j + 1 : 0].x, q[j + 1 < k ? j + 1 : 0].y, &b.x, &b.y);
            if (caja && j == 0) bp_mat_apply(m, q[2].x, q[2].y, &b.x, &b.y);
            if (!caja || j == 0)
                tocados += bp_rs_tocados((double[4]){bp_rs_partes(fmin(a.x, b.x)), bp_rs_partes(fmin(a.y, b.y)), bp_rs_partes(fmax(a.x, b.x)),
                                                     bp_rs_partes(fmax(a.y, b.y))}, e);
            if (caja && j == 0) bp_mat_apply(m, q[1].x, q[1].y, &b.x, &b.y);
            const bool alto = fabs(b.y - a.y) > BP_RS_EJES, ancho = fabs(b.x - a.x) > BP_RS_EJES;
            if (alto) v[nx++] = bp_rs_partes(a.x);
            else if (ancho) v[2u * n - ++ny] = bp_rs_partes(a.y);
        }
    }
    bool puede = false;
    for (int eje = 0; eje < 2 && tocados <= BP_RS_MEDIOS; eje++) {
        double *p = eje ? v + (2u * n - ny) : v;
        const size_t c = eje ? ny : nx;
        qsort(p, c, sizeof(*p), bp_rs_por_valor);
        for (size_t i = 1; i < c && !puede; i++) puede = p[i] - p[i - 1] <= BP_RS_FINO && p[i] > p[i - 1];
    }
    if (v != corto) free(v);
    return puede;
}

/* path va a recortar: deja contado lo que tendrían sus curvas en la página entera. Con lo que sale rápido, si basta: si bp_rs_medir dice
 * lo mismo con lo más que puede medir y con lo menos. */
static void bp_rs_en_pagina(bp_path *path, bp_mat m, int ancho, int alto) {
    if (path->resumidas_len == 0) return;
    int caja[4];
    double grande[4], *t = path->pagina_borde;
    const double margen = bp_path_en_pagina(path, false, grande);
    if (margen > 0.0) {
        t[4] += margen;
        const int mas = bp_rs_medir(path, m, ancho, alto, caja);
        t[4] -= 2.0 * margen;
        memcpy(t, grande, sizeof(grande));
        if (mas != bp_rs_medir(path, m, ancho, alto, caja)) bp_path_en_pagina(path, true, grande);
    }
    path->resumidas_len = 0;
}

/* Copia de path en e, con la memoria que ya tenga. */
static bool bp_rs_copiar(bp_rs_entrada *e, const bp_path *path) {
    bp_path *r = &e->ruta;
    if (path->pt_len > r->pt_cap) {
        bp_pt *q = (bp_pt *)realloc(r->pts, (size_t)path->pt_len * sizeof(bp_pt));
        if (!q) return false;
        r->pts = q;
        r->pt_cap = path->pt_len;
    }
    if (path->sub_len > r->sub_cap) {
        bp_subpath *q = (bp_subpath *)realloc(r->subs, (size_t)path->sub_len * sizeof(bp_subpath));
        if (!q) return false;
        r->subs = q;
        r->sub_cap = path->sub_len;
    }
    if (path->pt_len > 0) memcpy(r->pts, path->pts, (size_t)path->pt_len * sizeof(bp_pt));
    if (path->sub_len > 0) memcpy(r->subs, path->subs, (size_t)path->sub_len * sizeof(bp_subpath));
    r->pt_len = path->pt_len;
    r->sub_len = path->sub_len;
    r->resumida = path->resumida;
    r->callados = path->callados;
    r->pagina_puntos = path->pagina_puntos;
    r->con_pagina = path->con_pagina;
    memcpy(r->pagina_borde, path->pagina_borde, sizeof(r->pagina_borde));
    r->ondula = path->ondula;
    r->curva_fuera = path->curva_fuera;
    r->faltan_cajas = path->faltan_cajas;
    r->cajas_sin_ver = path->cajas_sin_ver;
    memcpy(r->cajas_borde, path->cajas_borde, sizeof(r->cajas_borde));
    r->sello = path->sello;
    r->sello_pts = path->sello_pts;
    r->sello_subs = path->sello_subs;
    return true;
}

/* La caja de path en el dispositivo, si es un rectángulo de ejes. */
static bool bp_rs_caja_ejes(const bp_path *path, const bp_mat *m, double c[4]) {
    const bp_pt *q = path->pts;
    if (path->sub_len != 1 || path->pt_len != 4 || BP_SUB_COUNT(&path->subs[0]) != 4 || !bp_rs_de_ejes(path, *m)) return false;
    double x[4], y[4];
    for (int i = 0; i < 4; i++) bp_mat_apply(*m, q[i].x, q[i].y, &x[i], &y[i]);
    c[0] = fmin(x[0], x[2]);
    c[1] = fmin(y[0], y[2]);
    c[2] = fmax(x[0], x[2]);
    c[3] = fmax(y[0], y[2]);
    return fabs(fabs(x[1] - x[3]) - (c[2] - c[0])) < 1e-3 && fabs(fabs(y[1] - y[3]) - (c[3] - c[1])) < 1e-3; /* sus cuatro esquinas */
}

/* ¿Recortan lo mismo dos trayectos, cada uno con su matriz y su regla? Un rectángulo puede haber pasado por el lote de cajas, que
 * redondea a dieciseisavos de píxel (bp_rect_batch_push), y su repetido no: basta con que no se separen más que eso. Si en la página
 * hay más cajas no es un rectángulo, aunque aquí no se vean. */
static bool bp_rs_mismo(const bp_path *a, const bp_mat *ma, bool ea, const bp_path *b, const bp_mat *mb, bool eb) {
    double p[4], q[4];
    if (a->pt_len == 0 || a->pt_len != b->pt_len || a->sub_len == 0 || a->sub_len != b->sub_len || a->cajas_sin_ver != b->cajas_sin_ver) return false;
    if (!a->faltan_cajas && !b->faltan_cajas && bp_rs_caja_ejes(a, ma, p) && bp_rs_caja_ejes(b, mb, q)) {
        bool cerca = true;
        for (int i = 0; i < 4; i++) cerca = cerca && fabs(p[i] - q[i]) <= 0.5 / 16.0 + 1e-3;
        return cerca;
    }
    return ea == eb && bp_rs_misma_matriz(ma, mb) && bp_rs_mismo_trayecto(a, b);
}

/* El apuntado a nivel o por debajo que recorta lo mismo que path; NULL si no hay. */
static bp_rs_entrada *bp_rs_repite(bp_rs_marco *m, const bp_path *path, bp_mat ctm, bool even_odd, int nivel) {
    for (int k = 0; k < m->n; k++) {
        bp_rs_entrada *e = &m->e[k];
        if (e->nivel > nivel) continue;
        if ((e->duro || e->fino) && bp_rs_mismo(&e->ruta, &e->ctm, e->even_odd, path, &ctm, even_odd)) return e;
        if (e->even_odd == even_odd && bp_rs_misma_matriz(&e->ctm, &ctm) && bp_rs_mismo_trayecto(&e->ruta, path)) return e;
    }
    return NULL;
}

static bool bp_rs_caja_viva(const bp_gstate *gs, int c[4]) {
    const bp_rs_marco *m = bp_rs_tls;
    if (!m || m->roto != BP_RS_SANO || m->n == 0 || !m->e[m->n - 1].fino || m->e[m->n - 1].nivel != bp_rs_nivel(m, gs)) return true;
    const int *e = m->e[m->n - 1].caja;
    if (e[0] >= e[2] || e[1] >= e[3]) return true;
    const bool nada = c[0] >= c[2] || c[1] >= c[3];
    for (int k = 0; k < 2; k++) {
        if (nada || e[k] < c[k]) c[k] = e[k];
        if (nada || e[k + 2] > c[k + 2]) c[k + 2] = e[k + 2];
    }
    return true;
}

/* Se deja de apuntar en gs. Si el lote no lleva todo lo pendiente, se activa ahora: luego ya no se podría, y su borde dependería de
 * si antes se ha pintado algo. Si ya hay rellenos con su cobertura no: asomarían por el borde de lo que se pinte encima. Y en una
 * capa oculta tampoco: los estados de encima usan la misma máscara. */
static void bp_rs_ultima(const bp_gstate *gs) {
    bp_rs_marco *m = bp_rs_tls;
    if (bp_mc.oc_mc != 0 || bp_rs_c1_lleva(m, gs)) return;
    for (int k = 0; k < m->n; k++) if (!m->e[k].duro && !m->e[k].activo && m->e[k].pintado) return;
    bp_rs_ante(gs);
}

/* gs va a recortar con path una superficie de w x h: lo apunta, antes de que cambie su máscara. false si repite uno en vigor: no
 * recorta nada más, y si se aplicara, su borde contaría dos veces. */
static bool bp_rs_apuntar(const bp_gstate *gs, bp_path *path, bool even_odd, int w, int h) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || m->roto != BP_RS_SANO) return true; /* hasta que se cierre ese nivel */
    const int nivel = bp_rs_nivel(m, gs);
    if (nivel < 0) return true;
    bp_path_asentar(path);
    bp_rs_en_pagina(path, gs->ctm, w, h);
    const bool suya = w == m->surf->w && h == m->surf->h;
    even_odd = even_odd && !bp_rs_misma_regla(path, gs->ctm);
    if (suya && m->omitidos > 0 && bp_ld_omitido(path, &gs->ctm, even_odd)) return false;
    bp_rs_entrada *r = suya ? bp_rs_repite(m, path, gs->ctm, even_odd, nivel) : NULL;
    if (r) {
        if (!r->activo && !r->duro) bp_rs_c1_repite(m, gs, r, bp_mc.oc_mc != 0);
        return false;
    }
    if (suya) bp_rs_c1_ante_otro(m, gs);
    if (m->n + m->omitidos >= BP_RS_ENTRADAS || !suya || (m->n == 0 && gs->clip_owned && gs->clip_mask)) {
        if (suya) bp_rs_ultima(gs);
        bp_rs_romper(gs);
        return true;
    }
    bp_rs_entrada *e = &m->e[m->n];
    if (m->n == m->usadas) {
        memset(e, 0, sizeof(*e));
        m->usadas++;
    }
    if (path->pt_len + path->pagina_puntos + 4LL * path->faltan_cajas > BP_RS_PUNTOS || !bp_rs_copiar(e, path)) { /* como en la página entera */
        bp_rs_ultima(gs);
        bp_rs_romper(gs);
        return true;
    }
    if (m->n == 0) {
        m->bajo = gs->clip_mask;
        const bool sabida = gs->clip_mask && gs->clip_caja_de == gs->clip_mask;
        const int toda[4] = {0, 0, w, h};
        memcpy(m->bajo_caja, sabida ? gs->clip_caja : toda, sizeof(m->bajo_caja));
    }
    e->ctm = gs->ctm;
    e->even_odd = even_odd;
    e->nivel = nivel;
    e->activo = e->repetido = e->pintado = false;
    e->c1 = 0;
    e->lote = 0;
    e->primero = !bp_rs_en_c1(gs);
    e->n = 0;
    e->firma = 0;
    const int mide = bp_rs_medir(path, gs->ctm, w, h, e->caja);
    const bool cabe = mide == 1 && path->sub_len > 0, ejes = bp_rs_de_ejes(path, gs->ctm);
    const bool girado = !ejes && !(path->resumida && path->curva_fuera) && !path->faltan_cajas && bp_rs_girado(path, gs->ctm);
    e->fino = mide != 0 && !girado && bp_rs_admite_fino(m, path) &&
              (ejes ? path->sub_len + path->faltan_cajas > 1 && bp_rs_puede_fino(path, gs->ctm, w, h) : mide == -1);
    e->duro = !e->fino && (ejes || girado || !cabe);
    e->recto = cabe && (girado || (ejes && m->surf->muestras > 1.0f));
    m->n++;
    if (!e->duro) m->pendientes++;
    return true;
}

/* Lo mismo desde una capa oculta: gs es el estado de debajo de ella, y al lote no llega. */
static bool bp_rs_apuntar_debajo(const bp_gstate *gs, bp_path *path, bool even_odd, int w, int h) {
    bp_rs_marco *m = bp_rs_tls;
    const int nivel = m ? bp_rs_nivel(m, gs) : -1;
    if (nivel < 0 || m->roto <= nivel) return true;
    const int roto = m->roto;
    m->roto = BP_RS_SANO;
    const bool nuevo = bp_rs_apuntar(gs, path, even_odd, w, h);
    if (m->roto != BP_RS_SANO) return true;
    if (nuevo) m->e[m->n - 1].c1 = -1;
    m->roto = roto;
    return nuevo;
}

/* Lo aplazado se pinta: lo que sigue lee la superficie y cambia las máscaras. */
static void bp_rs_saldar(const bp_rs_marco *m) {
    if (bp_puntos_tls) bp_puntos_cortar(bp_puntos_tls);
    bp_oc_vaciar_lote();
    bp_ld_leer(m->surf, m->depth);
    if (m->rectas && m->rectas->n > 0) bp_v4_lote_vaciar(m->rectas, m->surf, m->nt);
    a70_saldar();
}

static bool bp_rs_medio(bp_rs_entrada *e, uint32_t i, float c) {
    if (e->n == e->cap) {
        if (e->n >= (e->fino ? 2u : 1u) * BP_RS_MEDIOS) return false; /* el fino no llega: bp_rs_cabe, bp_rs_tocados */
        const size_t cap = e->cap ? 2u * e->cap : 256u;
        bp_rs_px *q = (bp_rs_px *)realloc(e->px, cap * sizeof(*q));
        if (!q) {
            bp_pintura_dudosa();
            return false;
        }
        e->px = q;
        e->cap = cap;
    }
    e->px[e->n].i = i;
    e->px[e->n++].c = c;
    return true;
}

/* ¿Es la superficie un trozo de algo mayor? En t, eso: la página entera con lo que la superficie tenga fuera de ella, que en una celda
 * girada puede ser casi todo. */
static bool bp_rs_en_trozo(const bp_rs_marco *m, int t[4]) {
    const double *g = bp_c1_entera, w = m->surf->w, h = m->surf->h;
    if (!(g[0] < g[2] && g[1] < g[3]) || g[0] != floor(g[0]) || g[1] != floor(g[1]) || fmax(-g[0], g[2]) >= 1e8 || fmax(-g[1], g[3]) >= 1e8) return false;
    t[0] = (int)fmin(g[0], 0.0);
    t[1] = (int)fmin(g[1], 0.0);
    t[2] = (int)fmax(g[2], w);
    t[3] = (int)fmax(g[3], h);
    return t[0] < 0 || t[1] < 0 || t[2] > m->surf->w || t[3] > m->surf->h;
}

/* La cobertura de ruta en w x h píxeles desde (x, y) de la superficie; la página entera se pide con margen píxeles más por cada lado. En una
 * ventana, con las cuentas de ella: si no, mover el origen cambia un nivel aquí y allá, y con él lo que se decide por la cobertura (qué
 * deja vivo la máscara, qué es fino, hacia dónde crece un borde). */
static void bp_rs_cobertura(const bp_rs_marco *m, const bp_path *ruta, bp_mat a, bool even_odd, uint8_t *cob, int x, int y, int w, int h, int margen) {
    int g[4];
    if (!bp_rs_en_trozo(m, g)) {
        a.e -= x;
        a.f -= y;
        bp_rast_cobertura(ruta, a, even_odd, cob, w, h, m->nt);
        return;
    }
    const int alto = g[3] - g[1], de = y - g[1]; /* la fila de la página */
    int t[4] = {x - g[0] + margen, de + margen, 0, 0}, filas = alto + 2 * margen;
    a.e += margen - g[0];
    a.f += margen - g[1];
    if (h == 1 && margen == 0 && (de < 0 || de >= alto)) { /* la de encima o la de debajo de la página, como la pide ella (bp_rs_orla) */
        a.f -= de;
        t[1] = 0;
        filas = 1;
    }
    t[2] = t[0] + w;
    t[3] = t[1] + h;
    bp_rast_cobertura_trozo(ruta, a, even_odd, cob, t, filas, m->nt);
}

/* La cobertura de la fila de encima de la superficie o, si abajo, de la de debajo; NULL, sin memoria. La superficie puede ser una
 * banda de la página: con la fila de verdad, lo que se sabe de un píxel de la orilla no depende de dónde se corte. */
static const uint8_t *bp_rs_orla(bp_rs_marco *m, const bp_rs_entrada *e, const bp_path *ruta, bool abajo) {
    const size_t w = (size_t)m->surf->w;
    int g[4];
    if (bp_rs_en_trozo(m, g) && (abajo ? g[3] > m->surf->h : g[1] < 0)) /* sigue la página */
        return m->mem->marco + 1 + (abajo ? ((size_t)m->surf->h + 1u) * (w + 2u) : 0u);
    if (!m->mem->orla) m->mem->orla = (uint8_t *)malloc(2u * w);
    if (!m->mem->orla) {
        bp_pintura_dudosa();
        return NULL;
    }
    uint8_t *fila = m->mem->orla + (abajo ? w : 0u);
    memset(fila, 0, w);
    bp_rs_cobertura(m, ruta, e->ctm, e->even_odd, fila, 0, abajo ? m->surf->h : -1, m->surf->w, 1, 0);
    return fila;
}

/* En una ventana, la cobertura de la columna de su izquierda o, si derecha, de su derecha, desde la fila de encima hasta la de debajo; NULL
 * si ahí acaba la página, si ningún píxel de la orilla cubre a medias o sin memoria. */
static const uint8_t *bp_rs_costado(bp_rs_marco *m, const bp_rs_entrada *e, const bp_path *ruta, bool derecha) {
    const int w = m->surf->w, h = m->surf->h;
    int g[4];
    if (!bp_rs_en_trozo(m, g) || (derecha ? g[2] <= w : g[0] >= 0)) return NULL;
    const uint8_t *cob = m->mem->cob + (derecha ? w - 1 : 0);
    int y = 0;
    while (y < h && (cob[(size_t)y * (size_t)w] == 0 || cob[(size_t)y * (size_t)w] == 255)) y++;
    if (y == h) return NULL;
    const size_t alto = (size_t)h + 2u;
    if (!m->mem->costado) m->mem->costado = (uint8_t *)malloc(2u * alto);
    if (!m->mem->costado) {
        bp_pintura_dudosa();
        return NULL;
    }
    uint8_t *columna = m->mem->costado + (derecha ? alto : 0u);
    const uint8_t *q = m->mem->marco + (derecha ? w + 1 : 0);
    for (size_t i = 0; i < alto; i++) columna[i] = q[i * ((size_t)w + 2u)];
    for (int k = 0; k < 2; k++) { /* encima y debajo de la página, como bp_rs_orla */
        if (k ? g[3] > h : g[1] < 0) continue;
        columna[k ? h + 1 : 0] = 0;
        bp_rs_cobertura(m, ruta, e->ctm, e->even_odd, columna + (k ? h + 1 : 0), derecha ? w : -1, k ? h : -1, 1, 1, 0);
    }
    return columna;
}

/* Hacia dónde crece la cobertura en el píxel x (Sobel; en la orilla, con las filas orla y, a los lados, con las columnas costado o, donde
 * acaba la página, repitiendo la suya). */
static void bp_rs_lado(const uint8_t *cob, const uint8_t *const orla[2], const uint8_t *const costado[2], int w, int h, bp_rs_px *x) {
    const int px = (int)(x->i % (uint32_t)w), py = (int)(x->i / (uint32_t)w);
    const int a = px > 0 ? -1 : 0, b = px + 1 < w ? 1 : 0;
    const uint8_t *q = cob + x->i, *s = py > 0 ? q - w : orla[0] ? orla[0] + px : q, *t = py + 1 < h ? q + w : orla[1] ? orla[1] + px : q;
    uint8_t i[3] = {s[a], q[a], t[a]}, d[3] = {s[b], q[b], t[b]};
    if (px == 0 && costado[0]) memcpy(i, costado[0] + py, sizeof(i));
    if (px + 1 == w && costado[1]) memcpy(d, costado[1] + py, sizeof(d));
    x->lado[0] = (float)(d[0] - i[0] + 2 * (d[1] - i[1]) + d[2] - i[2]) / 1020.0f;
    x->lado[1] = (float)(i[2] - i[0] + 2 * (t[0] - s[0]) + d[2] - d[0]) / 1020.0f;
}

/* Con un recorte grande, lo de sus píxeles va por trozos de filas, o de su lista, en varios hilos. Cada trozo escribe solo lo suyo y
 * en su sitio: queda lo mismo que en uno. */
#define BP_RS_TROZOS 256        /* de filas, como mucho */
#define BP_RS_TROZO 2048u       /* píxeles a medias en cada uno de la lista */
#define BP_RS_REPARTE (1 << 22) /* con menos píxeles en la caja, en un hilo */
typedef struct {
    bp_rs_marco *m;
    bp_rs_entrada *e;
    uint8_t *mask;
    const uint8_t *previa; /* la máscara de la que sale, o NULL */
    const uint8_t *orla[2], *costado[2];
    int c[4], caja[4]; /* lo que cubre algo, y lo vivo de antes */
    int y0, y1, filas; /* las que se reparten, y cuántas van en cada trozo */
    bool apunta, bien;
    uint32_t medios[BP_RS_TROZOS + 1]; /* los píxeles a medias de los trozos de antes */
    uint64_t *mixtos; /* de cada fila de c, un bit por bloque de BP_RS_BLOQUE píxeles en el que alguno cubre a medias */
    size_t palabras;  /* las de cada fila */
} bp_rs_tajo;

#define BP_RS_BLOQUE 64u
/* La cobertura de un bloque: 0, nada; 1, los cubre enteros; 2, hay que mirarlos. Lo normal es que no haya que mirarlos. */
static inline int bp_rs_bloque(const uint8_t *cob) {
    uint64_t v[BP_RS_BLOQUE / 8u], o = 0u, y = UINT64_MAX;
    memcpy(v, cob, sizeof(v));
    for (size_t k = 0; k < BP_RS_BLOQUE / 8u; k++) {
        o |= v[k];
        y &= v[k];
    }
    return o == 0u ? 0 : y == UINT64_MAX ? 1 : 2;
}

static int bp_rs_nt(const bp_rs_marco *m, const int c[4]) {
    return (int64_t)(c[2] - c[0]) * (c[3] - c[1]) < BP_RS_REPARTE ? 1 : m->nt;
}

/* Reparte [y0, y1): cuántos trozos salen. */
static int bp_rs_partir(bp_rs_tajo *t, int y0, int y1) {
    t->y0 = y0;
    t->y1 = y1;
    t->filas = (y1 - y0 + BP_RS_TROZOS - 1) / BP_RS_TROZOS;
    if (t->filas < 16) t->filas = 16;
    return (y1 - y0 + t->filas - 1) / t->filas;
}

static int bp_rs_hasta(const bp_rs_tajo *t, int k) {
    const int y = t->y0 + (k + 1) * t->filas;
    return y < t->y1 ? y : t->y1;
}

/* A 0 en la máscara lo que no cubre nada, y cuenta los píxeles a medias. */
static void bp_rs_contar_trozo(void *arg, int k) {
    bp_rs_tajo *t = (bp_rs_tajo *)arg;
    const size_t w = (size_t)t->m->surf->w;
    const uint8_t *cob = t->m->mem->cob;
    uint8_t *mask = t->mask;
    uint32_t n = 0;
    for (int y = t->y0 + k * t->filas; y < bp_rs_hasta(t, k); y++) {
        const size_t ini = (size_t)y * w + (size_t)t->c[0], fin = (size_t)y * w + (size_t)t->c[2];
        uint64_t *mixtos = t->mixtos + (size_t)(y - t->c[1]) * t->palabras;
        memset(mixtos, 0, t->palabras * sizeof(*mixtos));
        for (size_t a = ini, b = 0; a < fin; a += BP_RS_BLOQUE, b++) {
            const size_t hasta = a + BP_RS_BLOQUE < fin ? a + BP_RS_BLOQUE : fin;
            const int que = hasta - a == BP_RS_BLOQUE ? bp_rs_bloque(cob + a) : 2;
            if (que == 0) memset(mask + a, 0, BP_RS_BLOQUE);
            if (que != 2) continue;
            uint32_t suyos = 0;
            for (size_t i = a; i < hasta; i++) {
                if (cob[i] == 0) mask[i] = 0;
                suyos += cob[i] != 0 && cob[i] != 255 && mask[i];
            }
            if (suyos > 0) mixtos[b / 64u] |= UINT64_C(1) << (b % 64u);
            n += suyos;
        }
    }
    t->medios[k + 1] = n;
}

/* Los píxeles a medias, a la lista; solo los bloques que tienen alguno. */
static void bp_rs_apuntar_trozo(void *arg, int k) {
    const bp_rs_tajo *t = (const bp_rs_tajo *)arg;
    const size_t w = (size_t)t->m->surf->w;
    const uint8_t *cob = t->m->mem->cob, *mask = t->mask;
    if (t->medios[k] == t->medios[k + 1]) return;
    bp_rs_px *x = t->e->px + t->medios[k];
    for (int y = t->y0 + k * t->filas; y < bp_rs_hasta(t, k); y++) {
        const size_t ini = (size_t)y * w + (size_t)t->c[0], fin = (size_t)y * w + (size_t)t->c[2];
        const uint64_t *mixtos = t->mixtos + (size_t)(y - t->c[1]) * t->palabras;
        for (size_t p = 0; p < t->palabras; p++) {
            for (uint64_t v = mixtos[p]; v != 0u; v &= v - 1u) {
                const size_t a = ini + (p * 64u + (size_t)__builtin_ctzll(v)) * BP_RS_BLOQUE, hasta = a + BP_RS_BLOQUE < fin ? a + BP_RS_BLOQUE : fin;
                for (size_t i = a; i < hasta; i++) {
                    if (cob[i] == 0 || cob[i] == 255 || !mask[i]) continue;
                    x->i = (uint32_t)i;
                    x->c = (float)cob[i] / 255.0f;
                    x++;
                }
            }
        }
    }
}

/* Solo la máscara. */
static void bp_rs_barrer_trozo(void *arg, int k) {
    const bp_rs_tajo *t = (const bp_rs_tajo *)arg;
    const size_t w = (size_t)t->m->surf->w;
    const uint8_t *cob = t->m->mem->cob;
    uint8_t *mask = t->mask;
    for (int y = t->y0 + k * t->filas; y < bp_rs_hasta(t, k); y++) {
        const size_t fin = (size_t)y * w + (size_t)t->c[2];
        for (size_t a = (size_t)y * w + (size_t)t->c[0]; a < fin; a += BP_RS_BLOQUE) {
            const size_t hasta = a + BP_RS_BLOQUE < fin ? a + BP_RS_BLOQUE : fin;
            const int que = hasta - a == BP_RS_BLOQUE ? bp_rs_bloque(cob + a) : 2;
            if (que == 0) memset(mask + a, 0, BP_RS_BLOQUE);
            for (size_t i = a; que == 2 && i < hasta; i++) if (cob[i] == 0) mask[i] = 0;
        }
    }
}

static void bp_rs_lado_trozo(void *arg, int k) {
    const bp_rs_tajo *t = (const bp_rs_tajo *)arg;
    const size_t de = (size_t)k * BP_RS_TROZO, hasta = de + BP_RS_TROZO < t->e->n ? de + BP_RS_TROZO : t->e->n;
    for (size_t j = de; j < hasta; j++) bp_rs_lado(t->m->mem->cob, t->orla, t->costado, t->m->surf->w, t->m->surf->h, &t->e->px[j]);
}

/* La máscara, a 0 en lo que no cubre, y la cobertura, limpia para la próxima. */
static void bp_rs_limpiar_trozo(void *arg, int k) {
    const bp_rs_tajo *t = (const bp_rs_tajo *)arg;
    const int *c = t->c, *caja = t->caja, *suya = t->e->caja;
    for (int y = t->y0 + k * t->filas; y < bp_rs_hasta(t, k); y++) {
        const size_t fila = (size_t)y * (size_t)t->m->surf->w;
        if (t->bien && y >= caja[1] && y < caja[3]) {
            uint8_t *f = t->mask + fila;
            const bool dentro = y >= c[1] && y < c[3];
            memset(f + caja[0], 0, (size_t)((dentro ? c[0] : caja[2]) - caja[0]));
            if (dentro) memset(f + c[2], 0, (size_t)(caja[2] - c[2]));
        }
        if (y >= suya[1] && y < suya[3]) memset(t->m->mem->cob + fila + suya[0], 0, (size_t)(suya[2] - suya[0]));
    }
}

/* La máscara nueva, en c, como la de antes. */
static void bp_rs_mascara_trozo(void *arg, int k) {
    const bp_rs_tajo *t = (const bp_rs_tajo *)arg;
    const size_t n = (size_t)(t->c[2] - t->c[0]);
    for (int y = t->y0 + k * t->filas; y < bp_rs_hasta(t, k); y++) {
        const size_t i = (size_t)y * (size_t)t->m->surf->w + (size_t)t->c[0];
        if (t->previa) memcpy(t->mask + i, t->previa + i, n);
        else memset(t->mask + i, 255, n);
    }
}

/* Lo de bp_rs_barrer en c, repartido; false si no caben los píxeles a medias: en la máscara puede faltar ya algo que no cubre. */
static bool bp_rs_barrer_repartido(bp_rs_tajo *t, int nt) {
    bp_rs_entrada *e = t->e;
    const int trozos = bp_rs_partir(t, t->c[1], t->c[3]);
    if (t->apunta) {
        t->medios[0] = 0;
        t->palabras = ((size_t)(t->c[2] - t->c[0]) + 64u * BP_RS_BLOQUE - 1u) / (64u * BP_RS_BLOQUE);
        t->mixtos = (uint64_t *)malloc((size_t)(t->c[3] - t->c[1]) * t->palabras * sizeof(uint64_t));
        if (!t->mixtos) return false;
        bp_p_repartir(bp_rs_contar_trozo, t, trozos, nt);
        for (int k = 0; k < trozos; k++) {
            t->medios[k + 1] += t->medios[k];
            if (t->medios[k + 1] > BP_RS_MEDIOS) {
                free(t->mixtos);
                return false;
            }
        }
        size_t cap = e->cap ? e->cap : 256u;
        while (cap < t->medios[trozos]) cap *= 2u;
        if (cap > e->cap) {
            bp_rs_px *q = (bp_rs_px *)realloc(e->px, cap * sizeof(*q));
            if (!q) {
                free(t->mixtos);
                return false;
            }
            e->px = q;
            e->cap = cap;
        }
        e->n = t->medios[trozos];
        bp_p_repartir(bp_rs_apuntar_trozo, t, trozos, nt);
        free(t->mixtos);
    } else {
        bp_p_repartir(bp_rs_barrer_trozo, t, trozos, nt);
    }
    return true;
}

/* Recorta mask, con lo vivo dentro de caja, con la máscara de siempre, como bp_recortar_mascara. */
static void bp_rs_cortar(const bp_rs_marco *m, const bp_rs_entrada *e, const bp_path *ruta, uint8_t *mask, int caja[4]) {
    const int w = m->surf->w, h = m->surf->h;
    if (bp_rast_clip_caja(ruta, e->ctm, e->even_odd, mask, w, h, caja, true) >= 0) return;
    bp_rast_clip_filas(ruta, e->ctm, e->even_odd, mask, w, h, caja[1], caja[3], m->nt);
}

/* El área de un trayecto de lados de ejes, exacta y en enteros, en partes de píxel: una raya más baja que una de las cuatro subfilas no se
 * pierde entre dos. Lo que mide un píxel o menos a lo ancho o a lo alto, de lado a lado y aunque siga fuera de la caja, deja una marca en los píxeles que toca. */
#define BP_RS_MARCA 0x8000u /* el área llega a 0x4000 */
typedef struct { int x, y0, y1, dir; } bp_rs_vertical;
static int bp_rs_por_y(const void *a, const void *b) {
    const bp_rs_vertical *p = (const bp_rs_vertical *)a, *q = (const bp_rs_vertical *)b;
    return p->y0 != q->y0 ? (p->y0 > q->y0) - (p->y0 < q->y0) : (p->x > q->x) - (p->x < q->x);
}
static int bp_rs_por_entero(const void *a, const void *b) {
    const int p = *(const int *)a, q = *(const int *)b;
    return (p > q) - (p < q);
}

/* Suma en area, de paso columnas, la parte de la caja [x0, x1) x [y0, y1) que cae en z, en partes de píxel (suma), y la marca (fina). */
static void bp_rs_sumar_caja(uint16_t *area, size_t paso, const int z[4], int x0, int y0, int x1, int y1, bool suma, bool fina) {
    if (x0 < z[0] * BP_RS_UNO) x0 = z[0] * BP_RS_UNO;
    if (y0 < z[1] * BP_RS_UNO) y0 = z[1] * BP_RS_UNO;
    if (x1 > z[2] * BP_RS_UNO) x1 = z[2] * BP_RS_UNO;
    if (y1 > z[3] * BP_RS_UNO) y1 = z[3] * BP_RS_UNO;
    if (x0 >= x1 || y0 >= y1) return;
    const int a = x0 / BP_RS_UNO, b = (x1 - 1) / BP_RS_UNO;
    const unsigned marca = fina ? BP_RS_MARCA : 0u;
    for (int y = y0 / BP_RS_UNO; y * BP_RS_UNO < y1; y++) {
        uint16_t *f = area + (size_t)y * paso;
        const int alto = !suma ? 0 : ((y + 1) * BP_RS_UNO < y1 ? (y + 1) * BP_RS_UNO : y1) - (y * BP_RS_UNO > y0 ? y * BP_RS_UNO : y0);
        if (a == b) {
            f[a] = (uint16_t)((f[a] + (unsigned)((x1 - x0) * alto)) | marca);
            continue;
        }
        f[a] = (uint16_t)((f[a] + (unsigned)(((a + 1) * BP_RS_UNO - x0) * alto)) | marca);
        for (int x = a + 1; x < b; x++) f[x] = (uint16_t)((f[x] + (unsigned)(BP_RS_UNO * alto)) | marca);
        f[b] = (uint16_t)((f[b] + (unsigned)((x1 - b * BP_RS_UNO) * alto)) | marca);
    }
}

/* En area, a 0, lo que cubre ruta de cada píxel de z, en 1/16384, y las marcas de lo más estrecho que un píxel; tumbada, solo las de lo más
 * bajo. false sin memoria. */
static bool bp_rs_area(const bp_path *ruta, bp_mat m, bool even_odd, bool tumbada, uint16_t *area, size_t paso, const int z[4]) {
    if (tumbada) m = (bp_mat){m.b, m.a, m.d, m.c, m.f, m.e};
    const int k0 = tumbada ? 1 : 0, k1 = 1 - k0;
    const double c[4] = {z[k0] - 4.0, z[k1] - 4.0, z[k0 + 2] + 4.0, z[k1 + 2] + 4.0}; /* más allá, lo que no se ve puede ir en otro sitio */
    const size_t n = (size_t)ruta->pt_len;
    bp_rs_vertical *v = (bp_rs_vertical *)malloc(n * (sizeof(*v) + 3u * sizeof(int)));
    if (!v) return false;
    int *ys = (int *)(v + n), *vivos = ys + 2u * n;
    size_t nv = 0, ny = 0, na = 0, entra = 0;
    for (int i = 0; i < ruta->sub_len; i++) {
        const bp_pt *q = &ruta->pts[ruta->subs[i].start];
        const int k = BP_SUB_COUNT(&ruta->subs[i]);
        for (int j = 0; j < k; j++) {
            bp_pt a, b;
            bp_mat_apply(m, q[j].x, q[j].y, &a.x, &a.y);
            bp_mat_apply(m, q[j + 1 < k ? j + 1 : 0].x, q[j + 1 < k ? j + 1 : 0].y, &b.x, &b.y);
            const int x = (int)bp_rs_partes(bp_clampd(a.x, c[0], c[2])), y0 = (int)bp_rs_partes(bp_clampd(a.y, c[1], c[3])),
                      y1 = (int)bp_rs_partes(bp_clampd(b.y, c[1], c[3]));
            if (y0 == y1 || fabs(b.y - a.y) <= BP_RS_EJES) continue;
            v[nv++] = (bp_rs_vertical){x, y0 < y1 ? y0 : y1, y0 < y1 ? y1 : y0, y0 < y1 ? 1 : -1};
            ys[ny++] = y0;
            ys[ny++] = y1;
        }
    }
    qsort(v, nv, sizeof(*v), bp_rs_por_y);
    qsort(ys, ny, sizeof(*ys), bp_rs_por_entero);
    for (size_t t = 0; t + 1 < ny; t++) { /* entre dos alturas seguidas, los mismos lados, por orden de x */
        const int y0 = ys[t], y1 = ys[t + 1];
        if (y0 == y1) continue;
        size_t quedan = 0;
        for (size_t k = 0; k < na; k++) if (v[vivos[k]].y1 > y0) vivos[quedan++] = vivos[k];
        na = quedan;
        for (; entra < nv && v[entra].y0 <= y0; entra++) {
            size_t k = na++;
            for (; k > 0 && v[vivos[k - 1]].x > v[entra].x; k--) vivos[k] = vivos[k - 1];
            vivos[k] = (int)entra;
        }
        int vuelta = 0, x0 = 0;
        for (size_t k = 0; k < na; k++) {
            const bp_rs_vertical *l = &v[vivos[k]];
            const bool antes = even_odd ? vuelta & 1 : vuelta != 0;
            vuelta += l->dir;
            while (k + 1 < na && v[vivos[k + 1]].x == l->x) vuelta += v[vivos[++k]].dir; /* a la vez: su orden depende de dónde empiecen */
            const bool ahora = even_odd ? vuelta & 1 : vuelta != 0;
            if (!antes && ahora) x0 = l->x;
            if (!antes || ahora || l->x <= x0) continue;
            const bool fina = l->x - x0 <= BP_RS_FINO;
            if (!tumbada) bp_rs_sumar_caja(area, paso, z, x0, y0, l->x, y1, true, fina);
            else if (fina) bp_rs_sumar_caja(area, paso, z, y0, x0, y1, l->x, false, true);
        }
    }
    free(v);
    return true;
}

/* bp_rs_barrer para un recorte fino: la máscara de siempre y, con su cobertura, los píxeles a medias de las figuras más finas que un píxel
 * donde ella no deja nada, ni en el píxel ni en los cuatro de al lado: son los que van a la lista. Lo que la máscara ya pinta sigue entero:
 * a medias, dos piezas que se tocan (una foto cortada en tiras) dejarían ver el fondo por la junta. */
typedef struct { uint32_t i; uint8_t antes; } bp_rs_vivo;
static bool bp_rs_vivo_mas(bp_rs_vivo **v, size_t *n, size_t *cap, uint32_t i, uint8_t antes) {
    if (*n == *cap) {
        const size_t mas = *cap ? 2u * *cap : 1024u;
        bp_rs_vivo *u = (bp_rs_vivo *)realloc(*v, mas * sizeof(*u));
        if (!u) {
            bp_pintura_dudosa();
            return false;
        }
        *v = u;
        *cap = mas;
    }
    (*v)[(*n)++] = (bp_rs_vivo){i, antes};
    return true;
}

/* A la lista, con la cobertura de él y de los ocho de alrededor, por filas. */
static bool bp_rs_medio_fino(bp_rs_entrada *e, uint32_t i, const int n[9]) {
    if (!bp_rs_medio(e, i, (float)n[4] / 255.0f)) return false;
    float *lado = e->px[e->n - 1u].lado; /* como bp_rs_lado */
    lado[0] = (float)(n[2] - n[0] + 2 * (n[5] - n[3]) + n[8] - n[6]) / 1020.0f;
    lado[1] = (float)(n[6] - n[0] + 2 * (n[7] - n[1]) + n[8] - n[2]) / 1020.0f;
    return true;
}

/* Lo que bp_rs_area deja de un píxel, en 255 partes: entero, solo si lo está. */
static inline int bp_rs_en_255(unsigned r) {
    const unsigned q = r & (BP_RS_MARCA - 1u);
    return (int)(q >= 16384u ? 255u : q >= 16351u ? 254u : (q * 255u + 8192u) >> 14);
}

/* Lo que cubre ruta para la máscara, con más de 127, y un píxel más por cada lado: en una ventana, lo de fuera también cuenta. NULL sin memoria. */
static const uint8_t *bp_rs_dura(bp_rs_marco *m, const bp_rs_entrada *e, const bp_path *ruta, size_t paso) {
    const int h = m->surf->h + 2;
    if (!m->mem->marco) m->mem->marco = (uint8_t *)calloc(paso * (size_t)h, 1);
    if (!m->mem->marco) {
        bp_pintura_dudosa();
        return NULL;
    }
    memset(m->mem->marco + (size_t)e->caja[1] * paso, 0, (size_t)(e->caja[3] + 2 - e->caja[1]) * paso);
    bp_rs_cobertura(m, ruta, e->ctm, e->even_odd, m->mem->marco, -1, -1, (int)paso, h, 1);
    return m->mem->marco + paso + 1u;
}

/* c, lo que hay que mirar de mask. cob es de paso columnas y empieza un píxel antes, arriba y a la izquierda; a, la matriz con él. */
static bool bp_rs_fino_ejes(bp_rs_marco *m, bp_rs_entrada *e, const bp_path *ruta, bp_mat a, uint16_t *cob, size_t paso, uint8_t *mask,
                            int caja[4], const int c[4], bool apunta) {
    const size_t w = (size_t)m->surf->w;
    const int z[4] = {c[0], c[1], c[2] + 2, c[3] + 2};
    const uint64_t marcas = 0x0001000100010001u * BP_RS_MARCA;
    bp_rs_vivo *v = NULL;
    size_t n = 0, cap = 0;
    bool bien = bp_rs_area(ruta, a, e->even_odd, false, cob, paso, z) && bp_rs_area(ruta, a, e->even_odd, true, cob, paso, z);
    if (!bien) bp_pintura_dudosa();
    for (int y = c[1]; bien && y < c[3]; y++) {
        const uint16_t *f = cob + ((size_t)y + 1u) * paso + 1u;
        for (int x = c[0]; bien && x < c[2];) {
            uint64_t cuatro = marcas;
            const int fin = x + 4 <= c[2] ? x + 4 : c[2];
            if (x + 4 <= c[2]) memcpy(&cuatro, f + x, 8);
            if ((cuatro & marcas) == 0u) x = fin;
            for (; bien && x < fin; x++) {
                const uint16_t *q = f + x;
                const size_t i = (size_t)y * w + (size_t)x;
                if (*q < BP_RS_MARCA || !mask[i]) continue;
                const int suyo = bp_rs_en_255(*q);
                if (suyo > 0 && suyo < 255) bien = bp_rs_vivo_mas(&v, &n, &cap, (uint32_t)i, mask[i]);
            }
        }
    }
    if (bien) bp_rs_cortar(m, e, ruta, mask, caja);
    const uint8_t *dura = NULL;
    for (size_t j = 0; bien && j < n; j++) {
        if (mask[v[j].i]) continue;
        if (!dura) dura = bp_rs_dura(m, e, ruta, paso);
        bien = dura != NULL;
        if (!bien) break;
        const int x = (int)(v[j].i % w), y = (int)(v[j].i / w);
        const uint8_t *d = dura + (size_t)y * paso + (size_t)x;
        if (d[-1] > 127 || d[1] > 127 || d[-(ptrdiff_t)paso] > 127 || d[paso] > 127) continue;
        if (apunta) {
            const uint16_t *q = cob + ((size_t)y + 1u) * paso + 1u + (size_t)x;
            int cerca[9];
            for (int k = 0; k < 9; k++) cerca[k] = bp_rs_en_255(q[(k / 3 - 1) * (ptrdiff_t)paso + k % 3 - 1]);
            bien = bp_rs_medio_fino(e, v[j].i, cerca);
            if (!bien) break;
        }
        mask[v[j].i] = v[j].antes;
        if (caja[0] >= caja[2] || caja[1] >= caja[3]) caja[0] = x, caja[1] = y, caja[2] = x + 1, caja[3] = y + 1;
        if (x < caja[0]) caja[0] = x;
        if (y < caja[1]) caja[1] = y;
        if (x >= caja[2]) caja[2] = x + 1;
        if (y >= caja[3]) caja[3] = y + 1;
    }
    for (int y = z[1]; y < z[3]; y++) memset(cob + (size_t)y * paso + (size_t)z[0], 0, (size_t)(z[2] - z[0]) * sizeof(*cob)); /* para la próxima */
    free(v);
    return bien;
}

/* Lo que deja vivo la máscara es lo que bp_rast_cobertura da con más de 127: no hace falta barrer dos veces. */
static bool bp_rs_fino_curvas(bp_rs_marco *m, bp_rs_entrada *e, const bp_path *ruta, uint8_t *cob, size_t paso, uint8_t *mask,
                              int caja[4], const int c[4], bool apunta) {
    const size_t w = (size_t)m->surf->w;
    const ptrdiff_t p = (ptrdiff_t)paso;
    bool bien = true;
    bp_rs_cobertura(m, ruta, e->ctm, e->even_odd, cob, -1, -1, (int)paso, m->surf->h + 2, 1);
    for (int y = caja[1]; y < caja[3]; y++) {
        uint8_t *g = mask + (size_t)y * w;
        const uint8_t *f = cob + ((size_t)y + 1u) * paso + 1u;
        if (y < c[1] || y >= c[3]) {
            memset(g + caja[0], 0, (size_t)(caja[2] - caja[0]));
            continue;
        }
        memset(g + caja[0], 0, (size_t)(c[0] - caja[0]));
        memset(g + c[2], 0, (size_t)(caja[2] - c[2]));
        for (int x = c[0]; x < c[2];) {
            uint64_t ocho = 1u;
            const int fin = x + 8 <= c[2] ? x + 8 : c[2];
            if (x + 8 <= c[2]) memcpy(&ocho, f + x, 8);
            if (ocho == 0u) memset(g + x, 0, 8);
            if (ocho == 0u || ocho == UINT64_MAX) x = fin;
            for (; x < fin; x++) {
                const uint8_t *q = f + x;
                if (*q > 127 || !g[x]) continue;
                bool nada = *q == 0 || q[-1] > 127 || q[1] > 127;
                for (int k = -1; k < 2 && !nada; k++) nada = q[k - p] > 127 || q[k + p] > 127;
                if (nada) {
                    g[x] = 0;
                } else if (apunta && bien) {
                    const int cerca[9] = {q[-p - 1], q[-p], q[1 - p], q[-1], q[0], q[1], q[p - 1], q[p], q[p + 1]};
                    bien = bp_rs_medio_fino(e, (uint32_t)((size_t)y * w + (size_t)x), cerca);
                }
            }
        }
    }
    for (int y = e->caja[1]; y < e->caja[3] + 2; y++) memset(cob + (size_t)y * paso + (size_t)e->caja[0], 0, (size_t)(e->caja[2] + 2 - e->caja[0]));
    if (bien) memcpy(caja, c, 4 * sizeof(*c));
    return bien;
}

static bool bp_rs_barrer_fino(bp_rs_marco *m, bp_rs_entrada *e, const bp_path *ruta, uint8_t *mask, int caja[4], bool apunta) {
    const size_t paso = (size_t)m->surf->w + 2u;
    int c[4];
    for (int k = 0; k < 2; k++) {
        c[k] = e->caja[k] > caja[k] ? e->caja[k] : caja[k];
        c[k + 2] = e->caja[k + 2] < caja[k + 2] ? e->caja[k + 2] : caja[k + 2];
    }
    if (apunta) e->n = 0;
    if (c[0] >= c[2] || c[1] >= c[3]) { /* no queda nada */
        for (int y = caja[1]; y < caja[3] && caja[0] < caja[2]; y++)
            memset(mask + (size_t)y * (size_t)m->surf->w + (size_t)caja[0], 0, (size_t)(caja[2] - caja[0]));
        caja[2] = caja[0];
        caja[3] = caja[1];
        return true;
    }
    if (!m->mem->fina) m->mem->fina = (uint8_t *)calloc(paso * ((size_t)m->surf->h + 2u), sizeof(uint16_t));
    if (!m->mem->fina) {
        bp_pintura_dudosa();
        return false;
    }
    bp_mat a = e->ctm;
    a.e += 1.0;
    a.f += 1.0;
    const bool bien = bp_rs_de_ejes(ruta, e->ctm) ? bp_rs_fino_ejes(m, e, ruta, a, (uint16_t *)(void *)m->mem->fina, paso, mask, caja, c, apunta)
                                                  : bp_rs_fino_curvas(m, e, ruta, m->mem->fina, paso, mask, caja, c, apunta);
    if (!bien && apunta) e->n = 0;
    return bien;
}

/* Barre el trayecto de e y deja en mask, con lo vivo dentro de caja, solo lo que cubre algo. Si apunta, los píxeles vivos que
 * cubre a medias van a su lista. Con false, en mask puede faltar ya algo que no cubre. */
static bool bp_rs_barrer(bp_rs_marco *m, bp_rs_entrada *e, const bp_path *ruta, uint8_t *mask, int caja[4], bool apunta) {
    if (e->fino) return bp_rs_barrer_fino(m, e, ruta, mask, caja, apunta);
    const int w = m->surf->w, h = m->surf->h;
    int c[4] = {e->caja[0] > caja[0] ? e->caja[0] : caja[0], e->caja[1] > caja[1] ? e->caja[1] : caja[1],
                e->caja[2] < caja[2] ? e->caja[2] : caja[2], e->caja[3] < caja[3] ? e->caja[3] : caja[3]};
    if (c[0] >= c[2] || c[1] >= c[3]) c[2] = c[0] = caja[0], c[3] = c[1] = caja[1];
    if (!m->mem->cob) m->mem->cob = (uint8_t *)calloc((size_t)w * (size_t)h, 1);
    uint8_t *cob = m->mem->cob;
    if (!cob) {
        bp_pintura_dudosa();
        return false;
    }
    int g[4];
    if (bp_rs_en_trozo(m, g)) {
        const size_t paso = (size_t)w + 2u;
        const int f0 = e->caja[1] - 1, f1 = e->caja[3] + 1; /* fuera de su caja no cubre nada, y solo se miran las filas de al lado */
        if (!m->mem->marco) m->mem->marco = (uint8_t *)calloc(paso * ((size_t)h + 2u), 1);
        if (!m->mem->marco) {
            bp_pintura_dudosa();
            return false;
        }
        uint8_t *marco = m->mem->marco + (size_t)(f0 + 1) * paso;
        memset(marco, 0, paso * (size_t)(f1 - f0));
        if (c[0] < c[2]) bp_rs_cobertura(m, ruta, e->ctm, e->even_odd, marco, -1, f0, w + 2, f1 - f0, 0);
        for (int y = e->caja[1]; c[0] < c[2] && y < e->caja[3]; y++) memcpy(cob + (size_t)y * (size_t)w, marco + (size_t)(y - f0) * paso + 1u, (size_t)w);
    } else if (c[0] < c[2]) {
        bp_rast_cobertura(ruta, e->ctm, e->even_odd, cob, w, h, m->nt);
    }
    if (apunta) e->n = 0;
    bp_rs_tajo t;
    t.m = m;
    t.e = e;
    t.mask = mask;
    t.apunta = apunta;
    memcpy(t.c, c, sizeof(c));
    memcpy(t.caja, caja, sizeof(t.caja));
    const int nt = bp_rs_nt(m, c);
    const bool hecho = nt > 1 && bp_rs_barrer_repartido(&t, nt);
    bool bien = true;
    for (int y = c[1]; !hecho && bien && y < c[3]; y++) {
        const size_t fin = (size_t)y * (size_t)w + (size_t)c[2];
        for (size_t i = fin - (size_t)(c[2] - c[0]); bien && i < fin;) {
            const int que = i + BP_RS_BLOQUE <= fin ? bp_rs_bloque(cob + i) : 2;
            if (que == 0) memset(mask + i, 0, BP_RS_BLOQUE);
            if (que != 2) {
                i += BP_RS_BLOQUE;
                continue;
            }
            uint64_t v = 1u; /* y dentro, de ocho en ocho */
            if (i + 8 <= fin) memcpy(&v, cob + i, 8);
            if (v == 0u) memset(mask + i, 0, 8);
            const size_t t = i + 8 < fin ? i + 8 : fin;
            if (v == 0u || v == UINT64_MAX) i = t;
            for (; bien && i < t; i++) {
                if (cob[i] == 0) mask[i] = 0;
                else if (apunta && cob[i] != 255 && mask[i]) bien = bp_rs_medio(e, (uint32_t)i, (float)cob[i] / 255.0f);
            }
        }
    }
    t.bien = bien;
    if (bien) {
        t.orla[0] = t.orla[1] = NULL; /* van por filas: los de las orillas, el primero y el último */
        if (apunta && e->n > 0 && e->px[0].i < (uint32_t)w) t.orla[0] = bp_rs_orla(m, e, ruta, false);
        if (apunta && e->n > 0 && (size_t)e->px[e->n - 1].i >= (size_t)(h - 1) * (size_t)w) t.orla[1] = bp_rs_orla(m, e, ruta, true);
        for (int k = 0; k < 2; k++) t.costado[k] = apunta && e->n > 0 ? bp_rs_costado(m, e, ruta, k == 1) : NULL;
        if (apunta) bp_p_repartir(bp_rs_lado_trozo, &t, (int)((e->n + BP_RS_TROZO - 1u) / BP_RS_TROZO), m->nt);
        memcpy(caja, c, sizeof(c));
    } else {
        e->n = 0; /* solo pasa si apunta */
    }
    const int y0 = t.caja[1] < e->caja[1] ? t.caja[1] : e->caja[1], y1 = t.caja[3] > e->caja[3] ? t.caja[3] : e->caja[3];
    const int nl = bp_rs_nt(m, t.caja) > 1 ? m->nt : bp_rs_nt(m, e->caja);
    bp_p_repartir(bp_rs_limpiar_trozo, &t, bp_rs_partir(&t, y0, y1), nl);
    return bien;
}

/* Recorte de e con la máscara. */
static void bp_rs_recorte_duro(const bp_rs_marco *m, const bp_rs_entrada *e, uint8_t *mask, int caja[4]) {
    bp_rs_cortar(m, e, &e->ruta, mask, caja);
}

static inline void bp_rs_leer(const bp_surface *surf, const float *r, float p[4]) {
    memcpy(p, r, 4 * sizeof(float));
    if (!surf->premul) for (int k = 0; k < 3; k++) p[k] *= p[3];
}

/* Hace el mapa de lo que se recuerda, si no lo hay. Sin memoria se queda en NULL, y se olvida todo. */
static void bp_rs_mapa(const bp_rs_marco *m) {
    bp_rs_memoria *t = m->mem;
    if (t->lugar) return;
    t->lugar = (uint32_t *)calloc((size_t)m->surf->w * (size_t)m->surf->h, sizeof(uint32_t));
    if (!t->lugar) {
        t->n = 0;
        bp_pintura_dudosa();
    }
    for (size_t j = 0; j < t->n; j++) t->lugar[t->v[j].i] = (uint32_t)j + 1u;
    t->ntandas = 0;
}

/* Busca el sitio de los píxeles [de, hasta) de e. Sin mapa van en orden, como los de cada tanda: se avanza por las dos listas a la vez. */
static void bp_rs_buscar(const bp_rs_memoria *t, bp_rs_px *px, size_t de, size_t hasta) {
    for (size_t j = de; j < hasta; j++) px[j].sitio = t->lugar ? t->lugar[px[j].i] : 0u;
    for (int k = 0; !t->lugar && k < t->ntandas; k++) {
        size_t a = t->tandas[k];
        const size_t b = k + 1 < t->ntandas ? t->tandas[k + 1] : t->n;
        for (size_t j = de; j < hasta && a < b; j++) {
            const uint32_t i = px[j].i;
            if (t->v[a].i < i) { /* a saltos cada vez mayores hasta pasarse, y luego por mitades */
                size_t salto = 1u;
                while (salto < b - a && t->v[a + salto].i < i) a += salto, salto *= 2u;
                size_t c = salto < b - a ? a + salto : b; /* v[a] se queda corto y v[c] no */
                while (c - a > 1u) {
                    const size_t q = a + (c - a) / 2u;
                    if (t->v[q].i < i) a = q;
                    else c = q;
                }
                a = c;
            }
            if (a < b && t->v[a].i == i) px[j].sitio = (uint32_t)a + 1u;
        }
    }
}

/* ¿Cubren la pieza q y el píxel x la misma parte del píxel? En un borde basta con que la cobertura crezca hacia el mismo sitio; en
 * una punta o en algo muy fino, donde se juntan las piezas de un abanico, tiene que ser la misma. */
static bool bp_rs_mismo_lado(const bp_rs_pieza *q, const bp_rs_px *x) {
    const float *a = q->lado, *b = x->lado;
    const float aa = a[0] * a[0] + a[1] * a[1], bb = b[0] * b[0] + b[1] * b[1], ab = a[0] * b[0] + a[1] * b[1];
    if (aa > 0.25f && bb > 0.25f) return ab > 0.0f && ab * ab > 0.64f * aa * bb;
    return aa > 0.04f && aa + bb - 2.0f * ab <= 0.0004f * aa;
}

static void bp_rs_empezar_trozo(void *arg, int trozo) {
    const bp_rs_tajo *t = (const bp_rs_tajo *)arg;
    const bp_rs_marco *m = t->m;
    bp_rs_entrada *e = t->e;
    const size_t de = (size_t)trozo * BP_RS_TROZO, hasta = de + BP_RS_TROZO < e->n ? de + BP_RS_TROZO : e->n;
    bp_rs_buscar(m->mem, e->px, de, hasta);
    for (size_t j = de; j < hasta; j++) {
        bp_rs_px *x = &e->px[j];
        float *r = &m->surf->rgba[4 * (size_t)x->i];
        const float c = x->c;
        const bp_rs_pieza *q = x->sitio ? &m->mem->v[x->sitio - 1u] : NULL;
        if (q && memcmp(q->queda, r, sizeof(q->queda)) != 0) q = NULL; /* lo ha tocado otro objeto */
        float p[4], v[4]; /* lo que hay en el píxel y, de ello, lo que hay en la parte que cubre e; premultiplicados */
        bool hecho = false;
        bp_rs_leer(m->surf, r, p);
        memcpy(x->orig, r, sizeof(x->orig));
        memcpy(x->fondo, q ? q->fondo : p, sizeof(x->fondo));
        memcpy(v, x->fondo, sizeof(v));
        if (q && ((e->firma != 0 && q->firma == e->firma) || bp_rs_mismo_lado(q, x))) {
            x->cubierto = fminf(q->cubierto + fmaxf(c - q->c, 0.0f), 1.0f);
            bp_rs_leer(m->surf, q->dentro, v);
            hecho = c <= q->c;
            if (hecho) memcpy(r, q->dentro, sizeof(q->dentro));
            else for (int k = 0; k < 4; k++) v[k] = (q->c * v[k] + (c - q->c) * (p[k] - q->c * v[k]) / (1.0f - q->c)) / c;
        } else if (q && q->cubierto + c <= 1.0f + BP_RS_HOLGURA) {
            x->cubierto = q->cubierto + c;
        } else if (q && q->cubierto < 1.0f - BP_RS_HOLGURA && q->lado[0] * x->lado[0] + q->lado[1] * x->lado[1] < 0.0f) {
            const float libre = 1.0f - q->cubierto, pisa = c - libre;
            x->cubierto = 1.0f;
            for (int k = 0; k < 4; k++) v[k] = (libre * v[k] + pisa * (p[k] - libre * v[k]) / q->cubierto) / c;
        } else {
            x->cubierto = c;
            hecho = true;
            memcpy(x->fondo, p, sizeof(x->fondo));
            memcpy(v, p, sizeof(v));
        }
        for (int k = 0; k < 4; k++) x->resto[k] = p[k] - c * v[k];
        if (!hecho) {
            for (int k = 0; k < 3; k++) r[k] = m->surf->premul ? v[k] : v[3] > 0.0f ? bp_clampf(v[k] / v[3], 0.0f, 1.0f) : 0.0f;
            r[3] = v[3];
        }
        memcpy(x->ini, r, sizeof(x->ini));
    }
}

/* Antes de pintar dentro del recorte e: guarda lo que hay en los píxeles a medias, y los deja como tiene que verlos. */
static void bp_rs_empezar(bp_rs_marco *m, bp_rs_entrada *e) {
    if (e->suelto && m->mem->n > 0) bp_rs_mapa(m);
    bp_rs_tajo t;
    t.m = m;
    t.e = e;
    bp_p_repartir(bp_rs_empezar_trozo, &t, (int)((e->n + BP_RS_TROZO - 1u) / BP_RS_TROZO), m->nt);
    e->activo = true;
}

/* Sitio para recordar lo del píxel i, con el mapa; NULL si no hay memoria. */
static bp_rs_pieza *bp_rs_recordar(bp_rs_marco *m, uint32_t i) {
    bp_rs_memoria *t = m->mem;
    if (t->lugar[i]) return &t->v[t->lugar[i] - 1u];
    if (t->n >= m->recuerda) { /* se olvida la mitad más vieja: las piezas de al lado suelen ser de las últimas */
        const size_t fuera = t->n - m->recuerda / 2u;
        for (size_t j = 0; j < fuera; j++) t->lugar[t->v[j].i] = 0;
        t->n -= fuera;
        memmove(t->v, t->v + fuera, t->n * sizeof(*t->v));
        for (size_t j = 0; j < t->n; j++) t->lugar[t->v[j].i] = (uint32_t)j + 1u;
    }
    if (t->n == t->cap) {
        const size_t cap = t->cap ? 2u * t->cap : 256u;
        bp_rs_pieza *q = (bp_rs_pieza *)realloc(t->v, cap * sizeof(*q));
        if (!q) {
            bp_pintura_dudosa();
            return NULL;
        }
        t->v = q;
        t->cap = cap;
    }
    bp_rs_pieza *q = &t->v[t->n++];
    q->i = i;
    t->lugar[i] = (uint32_t)t->n;
    return q;
}

/* Al quitar el recorte e: mezcla lo pintado con lo que había, y recuerda cada píxel. Va por trozos de su lista: primero se mezclan y se
 * cuentan los que no tenían sitio, y luego cada trozo escribe los suyos desde donde acaban los del anterior, en el orden de la lista. */
static void bp_rs_acabar_trozo(void *arg, int trozo) {
    bp_rs_tajo *t = (bp_rs_tajo *)arg;
    const bp_rs_marco *m = t->m;
    const size_t de = (size_t)trozo * BP_RS_TROZO, hasta = de + BP_RS_TROZO < t->e->n ? de + BP_RS_TROZO : t->e->n;
    uint32_t nuevos = 0;
    bp_rs_buscar(m->mem, t->e->px, de, hasta);
    for (size_t j = de; j < hasta; j++) {
        bp_rs_px *x = &t->e->px[j];
        float *r = &m->surf->rgba[4 * (size_t)x->i];
        if (memcmp(r, x->ini, sizeof(x->ini)) == 0) { /* aquí no se ha pintado */
            memcpy(r, x->orig, sizeof(x->orig));
            x->cubierto = -1.0f;
            continue;
        }
        float p[4];
        memcpy(x->ini, r, sizeof(x->ini)); /* desde aquí, lo de dentro */
        bp_rs_leer(m->surf, r, p);
        for (int k = 0; k < 4; k++) p[k] = x->resto[k] + x->c * p[k];
        p[3] = bp_clampf(p[3], 0.0f, 1.0f);
        for (int k = 0; k < 3; k++) {
            p[k] = bp_clampf(p[k], 0.0f, p[3]);
            r[k] = m->surf->premul ? p[k] : p[3] > 0.0f ? p[k] / p[3] : 0.0f;
        }
        r[3] = p[3];
        nuevos += x->sitio == 0;
    }
    t->medios[trozo + 1] = nuevos;
}

static void bp_rs_recordar_trozo(void *arg, int trozo) {
    const bp_rs_tajo *t = (const bp_rs_tajo *)arg;
    bp_rs_memoria *mem = t->m->mem;
    const size_t de = (size_t)trozo * BP_RS_TROZO, hasta = de + BP_RS_TROZO < t->e->n ? de + BP_RS_TROZO : t->e->n;
    size_t n = mem->n + t->medios[trozo];
    for (size_t j = de; j < hasta; j++) {
        const bp_rs_px *x = &t->e->px[j];
        if (x->cubierto < 0.0f) continue;
        bp_rs_pieza *q;
        if (!t->bien) {
            q = bp_rs_recordar(t->m, x->i);
        } else if (x->sitio) {
            q = &mem->v[x->sitio - 1u];
        } else {
            q = &mem->v[n++];
            q->i = x->i;
            if (mem->lugar) mem->lugar[x->i] = (uint32_t)n;
        }
        if (!q) continue;
        q->c = x->c;
        q->cubierto = x->cubierto;
        memcpy(q->lado, x->lado, sizeof(q->lado));
        q->firma = t->e->firma;
        memcpy(q->queda, &t->m->surf->rgba[4 * (size_t)x->i], sizeof(q->queda));
        memcpy(q->dentro, x->ini, sizeof(q->dentro));
        memcpy(q->fondo, x->fondo, sizeof(q->fondo));
    }
}

static void bp_rs_acabar(bp_rs_marco *m, bp_rs_entrada *e) {
    const int trozos = (int)((e->n + BP_RS_TROZO - 1u) / BP_RS_TROZO);
    bp_rs_memoria *mem = m->mem;
    bp_rs_tajo t;
    t.m = m;
    t.e = e;
    t.medios[0] = 0;
    if (e->suelto) bp_rs_mapa(m);
    bp_p_repartir(bp_rs_acabar_trozo, &t, trozos, m->nt);
    for (int k = 0; k < trozos; k++) t.medios[k + 1] += t.medios[k];
    const size_t nuevos = t.medios[trozos];
    size_t cap = mem->cap ? mem->cap : 256u;
    while (cap < mem->n + nuevos) cap *= 2u;
    /* si no caben todos, de uno en uno y en orden: bp_rs_recordar olvida los más viejos */
    t.bien = nuevos == 0 || mem->n + nuevos <= m->recuerda;
    if (t.bien && nuevos > 0 && cap > mem->cap) {
        bp_rs_pieza *q = (bp_rs_pieza *)realloc(mem->v, cap * sizeof(*q));
        t.bien = q != NULL;
        if (q) {
            mem->v = q;
            mem->cap = cap;
        }
    }
    const bool mapa = e->suelto || !t.bien || (nuevos > 0 && mem->ntandas == BP_RS_TANDAS);
    if (mapa) bp_rs_mapa(m);
    if (!mapa || mem->lugar) {
        bp_p_repartir(bp_rs_recordar_trozo, &t, trozos, t.bien ? m->nt : 1);
        if (t.bien && nuevos > 0 && !mem->lugar) mem->tandas[mem->ntandas++] = (uint32_t)mem->n;
        if (t.bien) mem->n += nuevos;
    }
    e->n = 0;
    e->activo = false;
}

/* Recorta mask, con lo vivo dentro de caja, con el k de m; si estaba pendiente, lo activa. */
static void bp_rs_aplicar(bp_rs_marco *m, int k, uint8_t *mask, int caja[4]) {
    bp_rs_entrada *e = &m->e[k];
    if (!e->duro && !e->activo) {
        m->pendientes--;
        e->firma = bp_rs_firmar(&e->ruta, e->ctm, e->even_odd);
        for (int q = 0; q < k; q++) e->repetido = e->repetido || (m->e[q].activo && m->e[q].firma == e->firma);
        if (bp_rs_barrer(m, e, &e->ruta, mask, caja, !e->repetido)) bp_rs_empezar(m, e);
        else e->duro = true;
    } else if (e->activo && !bp_rs_barrer(m, e, &e->ruta, mask, caja, false)) {
        bp_rs_recorte_duro(m, e, mask, caja); /* sin memoria */
    }
    if (e->duro) bp_rs_recorte_duro(m, e, mask, caja);
}

/* Activa los recortes pendientes, con nivel el estado actual: rehace las máscaras desde el primero de ellos. Los que hay desde
 * tope se quedan pendientes y sin aplicar: los aplica quien llama. false si no ha tocado nada o no ha podido acabar. */
static bool bp_rs_activar(bp_rs_marco *m, int nivel, int tope) {
    bp_surface *surf = m->surf;
    if (!surf->rgba || bp_fj_sin_pixeles(surf, false)) return false;
    int j = 0;
    while (j < m->n && (m->e[j].duro || m->e[j].activo)) j++;
    if (j >= tope || m->e[m->n - 1].nivel > nivel) return false;
    if (tope == m->n && bp_rs_activar_en_c1(m, j)) return true;
    while (j > 0 && m->e[j - 1].nivel == m->e[j].nivel) j--;
    bp_rs_saldar(m);
    const int w = surf->w, h = surf->h;
    const uint8_t *previa = m->bajo;
    int caja[4];
    memcpy(caja, m->bajo_caja, sizeof(caja));
    if (j > 0) {
        const bp_gstate *g = bp_rs_estado(m, m->e[j - 1].nivel);
        const int toda[4] = {0, 0, w, h};
        previa = g->clip_mask;
        memcpy(caja, g->clip_caja_de == g->clip_mask ? g->clip_caja : toda, sizeof(caja));
    }
    while (j < m->n) {
        bp_gstate *g = bp_rs_estado(m, m->e[j].nivel);
        int fin = j, c[4];
        memcpy(c, caja, sizeof(c));
        for (; fin < m->n && m->e[fin].nivel == m->e[j].nivel; fin++) {
            const bp_rs_entrada *e = &m->e[fin];
            if (e->duro) continue;
            for (int k = 0; k < 2; k++) {
                if (e->caja[k] > c[k]) c[k] = e->caja[k];
                if (e->caja[k + 2] < c[k + 2]) c[k + 2] = e->caja[k + 2];
            }
        }
        if (c[0] > c[2]) c[2] = c[0];
        if (c[1] > c[3]) c[3] = c[1];
        /* Como bp_gstate_clip_para: del grupo del hilo si es pequeña. */
        bp_mascara *del_grupo = NULL;
        if (bp_mascaras_sirven(w, h) && (size_t)(c[2] - c[0]) * (size_t)(c[3] - c[1]) <= (size_t)w * (size_t)h / 4u)
            del_grupo = bp_mascara_tomar(c);
        uint8_t *mask = del_grupo ? del_grupo->px : (uint8_t *)calloc((size_t)w * (size_t)h, 1);
        if (!mask) {
            bp_pintura_dudosa();
            if (m->e[j].nivel < m->roto) m->roto = m->e[j].nivel;
            return false;
        }
        bp_rs_tajo t;
        t.m = m;
        t.mask = mask;
        t.previa = previa;
        memcpy(t.c, c, sizeof(c));
        bp_p_repartir(bp_rs_mascara_trozo, &t, bp_rs_partir(&t, c[1], c[3]), bp_rs_nt(m, c));
        for (int k = j; k < fin && k < tope; k++) bp_rs_aplicar(m, k, mask, c);
        /* La máscara nueva, también donde se compartía la de antes: hasta el nivel de dentro del todo, aunque luego lleven la suya. La de
         * antes ya está suelta, y para la siguiente puede faltar memoria. */
        const uint8_t *vieja = g->clip_mask;
        const int de = m->e[j].nivel;
        if (g->clip_owned) bp_gstate_clip_retirar(g);
        for (int k = de; k <= nivel; k++) {
            bp_gstate *s = bp_rs_estado(m, k);
            if (k > de && (s->clip_owned || s->clip_mask != vieja)) break;
            s->clip_mask = mask;
            memcpy(s->clip_caja, c, sizeof(c));
            s->clip_caja_de = mask;
        }
        g->clip_owned = true;
        g->clip_grupo = del_grupo;
        previa = mask;
        memcpy(caja, c, sizeof(caja));
        j = fin;
    }
    return true;
}

/* Quita los apuntados, del último hacia atrás, hasta que quedan esos. */
static void bp_rs_quitar(bp_rs_marco *m, int quedan) {
    bool saldado = false;
    while (m->n > quedan) {
        bp_rs_entrada *e = &m->e[m->n - 1];
        if (e->activo) {
            if (!saldado) bp_rs_saldar(m);
            saldado = true;
            bp_rs_acabar(m, e);
        } else if (!e->duro) {
            m->pendientes--;
        }
        m->n--;
    }
}

static void bp_rs_cerrar_desde(bp_rs_marco *m, int nivel) {
    int quedan = m->n;
    while (quedan > 0 && m->e[quedan - 1].nivel >= nivel) quedan--;
    bp_rs_quitar(m, quedan);
    if (m->roto >= nivel) m->roto = BP_RS_SANO;
}

/* Un relleno con patrón: su trayecto recorta el patrón, y va igual. mask es la del estado, solo vale en caja y se queda con lo que
 * cubre algo; false si tiene que ir con la máscara. Al acabar de pintarlo, bp_rs_patron_acabar. */
static bool bp_rs_patron_en(bp_path *path, bp_mat ctm, bool even_odd, bool fino, uint8_t *mask, const bp_surface *surf, int caja[4]) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || m->surf != surf || m->en_patron || !surf->rgba || bp_fj_sin_pixeles(surf, false)) return false;
    bp_rs_entrada *e = &m->patron;
    e->suelto = false;
    bp_rs_en_pagina(path, ctm, surf->w, surf->h);
    const bool ejes = bp_rs_de_ejes(path, ctm);
    const int mide = bp_rs_medir(path, ctm, surf->w, surf->h, e->caja);
    e->fino = fino && mide != 0 && bp_rs_admite_fino(m, path) && (ejes ? bp_rs_puede_fino(path, ctm, surf->w, surf->h) : mide == -1);
    if (!e->fino && (ejes || mide != 1)) return false;
    bp_rs_saldar(m);
    e->ctm = ctm;
    e->even_odd = even_odd;
    if (!bp_rs_barrer(m, e, path, mask, caja, true)) return false;
    e->firma = bp_rs_firmar(path, ctm, even_odd && !bp_rs_misma_regla(path, ctm));
    bp_rs_empezar(m, e);
    m->en_patron = true;
    return true;
}

static void bp_rs_patron_acabar(void) {
    bp_rs_marco *m = bp_rs_tls;
    bp_rs_acabar(m, &m->patron);
    m->en_patron = false;
}

/* ¿Pinta d tan pocas cosas que lo que se recuerda de sus bordes no llega al tope (bp_rs_recordar)? Entonces da igual que falten
 * algunos: no se olvida ninguno. Cada recorte o relleno deja como mucho BP_RS_MEDIOS. */
static bool bp_rs_pocas(const bp_doc *doc, const uint8_t *d, size_t n) {
    if (doc->mem_budget_bytes != 0 || n > 4096u) return false;
    int cosas = 0;
    for (size_t p = 0; p < n;) {
        const size_t p0 = p;
        while (p < n && !(bp_cc[d[p]] & BP_CC_STOP)) p++;
        if (p == p0) {
            if (d[p] == '(' || d[p] == '%') return false;
            if (d[p++] == '/') while (p < n && !(bp_cc[d[p]] & BP_CC_STOP)) p++;
            continue;
        }
        const uint32_t op = p - p0 > 2u ? 0u : (uint32_t)d[p0] | (p - p0 == 2u ? (uint32_t)d[p0 + 1u] << 8 : 0u);
        switch (op) {
        case BP_OP1('q'): case BP_OP1('Q'): case BP_OP2('c', 'm'): case BP_OP2('g', 's'): case BP_OP2('s', 'h'): case BP_OP2('r', 'e'):
        case BP_OP1('m'): case BP_OP1('l'): case BP_OP1('c'): case BP_OP1('v'): case BP_OP1('y'): case BP_OP1('h'): case BP_OP1('n'):
        case BP_OP1('g'): case BP_OP2('r', 'g'): case BP_OP1('k'): break;
        case BP_OP2('D', 'o'): return false; /* un formulario puede traer cualquier cosa */
        default: cosas += !(bp_cc[d[p0]] & (BP_CC_DIGIT | BP_CC_SIGN | BP_CC_DOT)); break;
        }
    }
    return cosas < BP_RS_RECUERDA / BP_RS_MEDIOS;
}

/* t, un formulario sin componer, va a ir en surf, píxel a píxel, desde (x0, y0); de es lo que se recuerda de cuando se pintó, en
 * pintado (los mismos píxeles, aislados). Lo que ha dejado a medias un recorte se compone aquí como si el recorte fuera de surf, y
 * así casa con las piezas de otros: t se queda con lo de dentro. Si da true, tras componerla, bp_rs_patron_acabar. */
static bool bp_rs_componer(const bp_rs_memoria *de, const float *pintado, bp_surface *t, const bp_surface *surf, int x0, int y0) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || de->n == 0 || m->surf->rgba != surf->rgba || m->en_patron || t->premul) return false;
    bp_rs_entrada *e = &m->patron;
    e->suelto = true;
    e->n = 0;
    e->firma = 0;
    int f0 = 0, f1 = surf->h;
    size_t otras = 0; /* las que no hacen falta (bp_utiles) cuentan igual para el tope */
    bp_utiles_de(surf, &f0, &f1);
    for (size_t j = 0; j < de->n; j++) {
        const bp_rs_pieza *q = &de->v[j];
        float *a = &t->rgba[4 * (size_t)q->i + 3];
        if (q->fondo[3] > 0.0f || q->cubierto > 1.0f - BP_RS_HOLGURA ||
            memcmp(q->queda, &pintado[4 * (size_t)q->i], sizeof(q->queda)) != 0) continue;
        const uint32_t x = q->i % (uint32_t)t->w + (uint32_t)x0, y = q->i / (uint32_t)t->w + (uint32_t)y0;
        if (e->n + otras >= BP_RS_MEDIOS) break;
        if (y < (uint32_t)f0 || y >= (uint32_t)f1) {
            otras++;
            continue;
        }
        if (!bp_rs_medio(e, y * (uint32_t)surf->w + x, q->cubierto)) break;
        memcpy(e->px[e->n - 1].lado, q->lado, sizeof(q->lado));
        *a = fminf(*a / q->cubierto, 1.0f);
    }
    if (e->n == 0) return false;
    bp_rs_empezar(m, e);
    m->en_patron = true;
    return true;
}
