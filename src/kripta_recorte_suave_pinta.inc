/* SPDX-License-Identifier: AGPL-3.0-only */
/* Recorte con su cobertura: apuntar, activar y mezclar (Kripta Studios, 2026-12-24). Ver kripta_recorte_suave.inc. */

/* El último nivel de la pila lo comparten los q que no caben: lo de los de fuera está en hondos. */
enum { BP_RS_TOPE = BP_MAX_GSTATE - 1 };

/* Los q abiertos donde gs es el estado actual; -1 si no es de esta pila. */
static int bp_rs_nivel(const bp_rs_marco *m, const bp_gstate *gs) {
    const uintptr_t p = (uintptr_t)gs, b = (uintptr_t)m->base;
    if (p < b || p >= b + (uintptr_t)BP_MAX_GSTATE * sizeof(bp_gstate)) return -1;
    const int i = (int)((p - b) / sizeof(bp_gstate));
    return i == BP_RS_TOPE ? i + m->hondos->n : i;
}

static bp_gstate *bp_rs_estado(const bp_rs_marco *m, int nivel) {
    if (nivel < BP_RS_TOPE) return &m->base[nivel];
    return nivel - BP_RS_TOPE < m->hondos->n ? &m->hondos->v[nivel - BP_RS_TOPE] : &m->base[BP_RS_TOPE];
}

/* Un número para el trayecto y su matriz: el mismo si se repite. */
static uint64_t bp_rs_firmar(const bp_path *path, bp_mat m, bool even_odd) {
    uint64_t f = even_odd ? 3u : 5u, v;
    const struct { const void *p; size_t n; } t[3] = {{&m, sizeof(m)}, {path->pts, (size_t)path->pt_len * sizeof(bp_pt)},
                                                      {path->subs, (size_t)path->sub_len * sizeof(bp_subpath)}};
    for (int k = 0; k < 3; k++) {
        for (size_t i = 0; i + 8 <= t[k].n; i += 8) {
            memcpy(&v, (const uint8_t *)t[k].p + i, 8);
            f = (f ^ v) * 0x9E3779B97F4A7C15u;
            f ^= f >> 32;
        }
    }
    return f;
}

/* ¿Es path, en la superficie, de lados paralelos a los ejes? Lo que no recorta nada, o lo recorta todo, también. */
static bool bp_rs_de_ejes(const bp_path *path, bp_mat m) {
    for (int i = 0; i < path->sub_len; i++) {
        const bp_pt *q = &path->pts[path->subs[i].start];
        const int n = BP_SUB_COUNT(&path->subs[i]);
        for (int j = 0; j < n; j++) {
            const bp_pt a = q[j], b = q[j + 1 < n ? j + 1 : 0];
            const double dx = b.x - a.x, dy = b.y - a.y;
            if (fabs(m.a * dx + m.c * dy) > 1e-4 && fabs(m.b * dx + m.d * dy) > 1e-4) return false;
        }
    }
    return true;
}

/* ¿Es el relleno de path el de un recorte activo? Entonces cubre entero lo que se ve dentro: su borde ya lo lleva el recorte. */
static bool bp_rs_de_recorte(const bp_path *path, bp_mat ctm, bool even_odd) {
    const bp_rs_marco *m = bp_rs_tls;
    uint64_t firma = 0;
    for (int k = 0; m && k < m->n; k++) {
        const bp_rs_entrada *e = &m->e[k];
        if (!e->activo || e->ruta.pt_len != path->pt_len || e->ruta.sub_len != path->sub_len) continue;
        if (firma == 0) firma = bp_rs_firmar(path, ctm, even_odd);
        if (firma == e->firma) return !bp_rs_de_ejes(path, ctm);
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

/* ¿Va algún tramo recto de e por un lado oblicuo del cuadrilátero p, a menos de un píxel? Los de lados rectos no cuentan. */
static bool bp_rs_comparte_lado(const bp_rs_entrada *e, const bp_pt p[4]) {
    if (e->ruta.pt_len > BP_RS_LADOS) return false;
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
                if (d[0] < 1.0 && d[1] < 1.0 && fmin(fmax(t[0], t[1]), largo) - fmax(fmin(t[0], t[1]), 0.0) > 1.0) return true;
            }
        }
    }
    return false;
}

/* gs va a pintar una imagen, el cuadrado unidad: el recorte sin activar que comparte con ella un lado oblicuo se queda como estaba. */
static void bp_rs_ante_imagen(const bp_gstate *gs) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || m->pendientes == 0 || m->roto != BP_RS_SANO || !gs->clip_mask) return;
    bp_pt p[4];
    for (int i = 0; i < 4; i++) bp_mat_apply(gs->ctm, i == 1 || i == 2 ? 1.0 : 0.0, i >= 2 ? 1.0 : 0.0, &p[i].x, &p[i].y);
    const int nivel = bp_rs_nivel(m, gs);
    for (int k = 0; k < m->n; k++) {
        bp_rs_entrada *e = &m->e[k];
        if (e->duro || e->activo || e->nivel > nivel || !bp_rs_comparte_lado(e, p)) continue;
        e->duro = true;
        m->pendientes--;
    }
    bp_rs_ante(gs);
}

/* La caja de path, en caja; false si no lleva cobertura: demasiados puntos o bordes, o puntos demasiado lejos. */
static bool bp_rs_encajar(const bp_path *path, bp_mat m, int ancho, int alto, int caja[4]) {
    if (path->pt_len <= 0 || path->pt_len > BP_RS_PUNTOS || path->sub_len <= 0) return false;
    const double w = ancho, h = alto;
    double x0 = w, x1 = 0.0, y0 = h, y1 = 0.0, bordes = 0.0; /* la caja, y las filas que cruza cada borde, sumadas */
    for (int i = 0; i < path->sub_len; i++) {
        const bp_subpath *u = &path->subs[i];
        const bp_pt *q = &path->pts[u->start];
        double antes = 0.0;
        for (int j = 0; j < BP_SUB_COUNT(u); j++) {
            double x = m.a * q[j].x + m.c * q[j].y + m.e, y = m.b * q[j].x + m.d * q[j].y + m.f;
            if (!(fabs(x) <= BP_RS_LEJOS && fabs(y) <= BP_RS_LEJOS)) return false; /* tampoco si no es un número */
            x = fmin(fmax(x, 0.0), w);
            y = fmin(fmax(y, 0.0), h);
            x0 = fmin(x0, x);
            x1 = fmax(x1, x);
            y0 = fmin(y0, y);
            y1 = fmax(y1, y);
            if (j > 0) bordes += fabs(y - antes);
            antes = y;
        }
    }
    caja[0] = x0 > 1.0 ? (int)x0 - 1 : 0; /* con un píxel de margen para el redondeo */
    caja[1] = y0 > 1.0 ? (int)y0 - 1 : 0;
    caja[2] = x1 < w - 2.0 ? (int)x1 + 2 : ancho;
    caja[3] = y1 < h - 2.0 ? (int)y1 + 2 : alto;
    if (caja[0] > caja[2]) caja[0] = caja[2];
    if (caja[1] > caja[3]) caja[1] = caja[3];
    return bordes <= BP_RS_BORDES + 0.0625 * (double)(caja[2] - caja[0]) * (double)(caja[3] - caja[1]);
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
    return true;
}

/* gs va a recortar con path una superficie de w x h: lo apunta, antes de que cambie su máscara. */
static void bp_rs_apuntar(const bp_gstate *gs, bp_path *path, bool even_odd, int w, int h) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || m->roto != BP_RS_SANO) return; /* hasta que se cierre ese nivel */
    const int nivel = bp_rs_nivel(m, gs);
    if (nivel < 0) return;
    if (m->n == BP_RS_ENTRADAS || w != m->surf->w || h != m->surf->h || (m->n == 0 && gs->clip_owned && gs->clip_mask)) {
        bp_rs_romper(gs);
        return;
    }
    bp_rs_entrada *e = &m->e[m->n];
    if (m->n == m->usadas) {
        memset(e, 0, sizeof(*e));
        m->usadas++;
    }
    bp_path_asentar(path);
    if (path->pt_len > BP_RS_PUNTOS || !bp_rs_copiar(e, path)) {
        bp_rs_romper(gs);
        return;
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
    e->activo = e->repetido = false;
    e->c1 = 0;
    e->primero = !bp_rs_en_c1(gs);
    e->n = 0;
    e->firma = 0;
    const bool cabe = bp_rs_encajar(path, gs->ctm, w, h, e->caja), ejes = bp_rs_de_ejes(path, gs->ctm);
    const bool girado = !ejes && bp_rs_girado(path, gs->ctm);
    e->duro = ejes || girado || !cabe;
    e->recto = cabe && (girado || (ejes && m->surf->muestras > 1.0f));
    m->n++;
    if (!e->duro) m->pendientes++;
}

/* Lo mismo desde una capa oculta: gs es el estado de debajo de ella, y al lote no llega. */
static void bp_rs_apuntar_debajo(const bp_gstate *gs, bp_path *path, bool even_odd, int w, int h) {
    bp_rs_marco *m = bp_rs_tls;
    const int nivel = m ? bp_rs_nivel(m, gs) : -1;
    if (nivel < 0 || m->roto <= nivel) return;
    const int roto = m->roto;
    m->roto = BP_RS_SANO;
    bp_rs_apuntar(gs, path, even_odd, w, h);
    if (m->roto != BP_RS_SANO) return;
    m->e[m->n - 1].c1 = -1;
    m->roto = roto;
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
        if (e->n >= BP_RS_MEDIOS) return false;
        const size_t cap = e->cap ? 2u * e->cap : 256u;
        bp_rs_px *q = (bp_rs_px *)realloc(e->px, cap * sizeof(*q));
        if (!q) return false;
        e->px = q;
        e->cap = cap;
    }
    e->px[e->n].i = i;
    e->px[e->n++].c = c;
    return true;
}

/* Hacia dónde crece la cobertura en el píxel x (Sobel; en la orilla de la superficie se repite la última fila o columna). */
static void bp_rs_lado(const uint8_t *cob, int w, int h, bp_rs_px *x) {
    const int px = (int)(x->i % (uint32_t)w), py = (int)(x->i / (uint32_t)w);
    const int a = px > 0 ? -1 : 0, b = px + 1 < w ? 1 : 0;
    const uint8_t *q = cob + x->i, *s = py > 0 ? q - w : q, *t = py + 1 < h ? q + w : q;
    x->lado[0] = (float)(s[b] - s[a] + 2 * (q[b] - q[a]) + t[b] - t[a]) / 1020.0f;
    x->lado[1] = (float)(t[a] - s[a] + 2 * (t[0] - s[0]) + t[b] - s[b]) / 1020.0f;
}

/* Barre el trayecto de e y deja en mask, con lo vivo dentro de caja, solo lo que cubre algo. Si apunta, los píxeles vivos que
 * cubre a medias van a su lista. Con false, en mask puede faltar ya algo que no cubre. */
static bool bp_rs_barrer(bp_rs_marco *m, bp_rs_entrada *e, const bp_path *ruta, uint8_t *mask, int caja[4], bool apunta) {
    const int w = m->surf->w, h = m->surf->h;
    int c[4] = {e->caja[0] > caja[0] ? e->caja[0] : caja[0], e->caja[1] > caja[1] ? e->caja[1] : caja[1],
                e->caja[2] < caja[2] ? e->caja[2] : caja[2], e->caja[3] < caja[3] ? e->caja[3] : caja[3]};
    if (c[0] >= c[2] || c[1] >= c[3]) c[2] = c[0] = caja[0], c[3] = c[1] = caja[1];
    if (!m->mem->cob) m->mem->cob = (uint8_t *)calloc((size_t)w * (size_t)h, 1);
    uint8_t *cob = m->mem->cob;
    if (!cob) return false;
    if (c[0] < c[2]) bp_rast_cobertura(ruta, e->ctm, e->even_odd, cob, w, h, m->nt);
    if (apunta) e->n = 0;
    bool bien = true;
    for (int y = c[1]; bien && y < c[3]; y++) {
        const size_t fin = (size_t)y * (size_t)w + (size_t)c[2];
        for (size_t i = fin - (size_t)(c[2] - c[0]); bien && i < fin;) {
            uint64_t v = 1u; /* de ocho en ocho: lo normal es que los cubra enteros o nada */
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
    if (bien) {
        for (size_t j = 0; apunta && j < e->n; j++) bp_rs_lado(cob, w, h, &e->px[j]);
        for (int y = caja[1]; y < caja[3]; y++) {
            uint8_t *f = mask + (size_t)y * (size_t)w;
            const bool dentro = y >= c[1] && y < c[3];
            memset(f + caja[0], 0, (size_t)((dentro ? c[0] : caja[2]) - caja[0]));
            if (dentro) memset(f + c[2], 0, (size_t)(caja[2] - c[2]));
        }
        memcpy(caja, c, sizeof(c));
    } else {
        e->n = 0; /* solo pasa si apunta */
    }
    for (int y = e->caja[1]; y < e->caja[3]; y++) memset(cob + (size_t)y * (size_t)w + e->caja[0], 0, (size_t)(e->caja[2] - e->caja[0]));
    return bien;
}

/* Recorte de e con la máscara, como bp_recortar_mascara. */
static void bp_rs_recorte_duro(const bp_rs_marco *m, const bp_rs_entrada *e, uint8_t *mask, int caja[4]) {
    const int w = m->surf->w, h = m->surf->h;
    if (bp_rast_clip_caja(&e->ruta, e->ctm, e->even_odd, mask, w, h, caja, true) >= 0) return;
    bp_rast_clip_filas(&e->ruta, e->ctm, e->even_odd, mask, w, h, caja[1], caja[3], m->nt);
}

static inline void bp_rs_leer(const bp_surface *surf, const float *r, float p[4]) {
    memcpy(p, r, 4 * sizeof(float));
    if (!surf->premul) for (int k = 0; k < 3; k++) p[k] *= p[3];
}

static bp_rs_pieza *bp_rs_pieza_de(const bp_rs_marco *m, uint32_t i, const float *r) {
    const bp_rs_memoria *t = m->mem;
    if (!t->lugar || t->lugar[i] == 0) return NULL;
    bp_rs_pieza *q = &t->v[t->lugar[i] - 1u];
    return memcmp(q->queda, r, sizeof(q->queda)) == 0 ? q : NULL; /* si no, lo ha tocado otro objeto */
}

/* ¿Cubren la pieza q y el píxel x la misma parte del píxel? En un borde basta con que la cobertura crezca hacia el mismo sitio; en
 * una punta o en algo muy fino, donde se juntan las piezas de un abanico, tiene que ser la misma. */
static bool bp_rs_mismo_lado(const bp_rs_pieza *q, const bp_rs_px *x) {
    const float *a = q->lado, *b = x->lado;
    const float aa = a[0] * a[0] + a[1] * a[1], bb = b[0] * b[0] + b[1] * b[1], ab = a[0] * b[0] + a[1] * b[1];
    if (aa > 0.25f && bb > 0.25f) return ab > 0.0f && ab * ab > 0.64f * aa * bb;
    return aa > 0.04f && aa + bb - 2.0f * ab <= 0.0004f * aa;
}

/* Antes de pintar dentro del recorte e: guarda lo que hay en los píxeles a medias, y los deja como tiene que verlos. */
static void bp_rs_empezar(bp_rs_marco *m, bp_rs_entrada *e) {
    for (size_t j = 0; j < e->n; j++) {
        bp_rs_px *x = &e->px[j];
        float *r = &m->surf->rgba[4 * (size_t)x->i];
        const float c = x->c;
        const bp_rs_pieza *q = bp_rs_pieza_de(m, x->i, r);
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
    e->activo = true;
}

/* Sitio para recordar lo del píxel i; NULL si no hay memoria. */
static bp_rs_pieza *bp_rs_recordar(bp_rs_marco *m, uint32_t i) {
    bp_rs_memoria *t = m->mem;
    if (!t->lugar) t->lugar = (uint32_t *)calloc((size_t)m->surf->w * (size_t)m->surf->h, sizeof(uint32_t));
    if (!t->lugar) return NULL;
    if (t->lugar[i]) return &t->v[t->lugar[i] - 1u];
    if (t->n == BP_RS_MEDIOS) {
        for (size_t j = 0; j < t->n; j++) t->lugar[t->v[j].i] = 0;
        t->n = 0;
    }
    if (t->n == t->cap) {
        const size_t cap = t->cap ? 2u * t->cap : 256u;
        bp_rs_pieza *q = (bp_rs_pieza *)realloc(t->v, cap * sizeof(*q));
        if (!q) return NULL;
        t->v = q;
        t->cap = cap;
    }
    bp_rs_pieza *q = &t->v[t->n++];
    q->i = i;
    t->lugar[i] = (uint32_t)t->n;
    return q;
}

/* Al quitar el recorte e: mezcla lo pintado con lo que había. */
static void bp_rs_acabar(bp_rs_marco *m, bp_rs_entrada *e) {
    for (size_t j = 0; j < e->n; j++) {
        const bp_rs_px *x = &e->px[j];
        float *r = &m->surf->rgba[4 * (size_t)x->i];
        if (memcmp(r, x->ini, sizeof(x->ini)) == 0) { /* aquí no se ha pintado */
            memcpy(r, x->orig, sizeof(x->orig));
            continue;
        }
        float dentro[4], p[4];
        memcpy(dentro, r, sizeof(dentro));
        bp_rs_leer(m->surf, r, p);
        for (int k = 0; k < 4; k++) p[k] = x->resto[k] + x->c * p[k];
        p[3] = bp_clampf(p[3], 0.0f, 1.0f);
        for (int k = 0; k < 3; k++) {
            p[k] = bp_clampf(p[k], 0.0f, p[3]);
            r[k] = m->surf->premul ? p[k] : p[3] > 0.0f ? p[k] / p[3] : 0.0f;
        }
        r[3] = p[3];
        bp_rs_pieza *q = bp_rs_recordar(m, x->i);
        if (!q) continue;
        q->c = x->c;
        q->cubierto = x->cubierto;
        memcpy(q->lado, x->lado, sizeof(q->lado));
        q->firma = e->firma;
        memcpy(q->queda, r, sizeof(q->queda));
        memcpy(q->dentro, dentro, sizeof(q->dentro));
        memcpy(q->fondo, x->fondo, sizeof(q->fondo));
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

/* Activa los recortes pendientes, con nivel el estado actual: rehace las máscaras desde el primero de ellos. */
static void bp_rs_activar(bp_rs_marco *m, int nivel) {
    bp_surface *surf = m->surf;
    if (!surf->rgba || bp_fj_sin_pixeles(surf, false)) return;
    int j = 0;
    while (j < m->n && (m->e[j].duro || m->e[j].activo)) j++;
    if (j == m->n || m->e[m->n - 1].nivel > nivel) return;
    if (bp_rs_activar_en_c1(m, j)) return;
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
            if (m->e[j].nivel < m->roto) m->roto = m->e[j].nivel;
            return;
        }
        for (int y = c[1]; y < c[3]; y++) {
            const size_t i = (size_t)y * (size_t)w + (size_t)c[0], n = (size_t)(c[2] - c[0]);
            if (previa) memcpy(mask + i, previa + i, n);
            else memset(mask + i, 255, n);
        }
        for (int k = j; k < fin; k++) bp_rs_aplicar(m, k, mask, c);
        /* La máscara nueva, también donde se compartía la de antes. */
        const uint8_t *vieja = g->clip_mask;
        const int de = m->e[j].nivel, hasta = fin < m->n ? m->e[fin].nivel - 1 : nivel;
        if (g->clip_owned) bp_gstate_clip_retirar(g);
        for (int k = de; k <= hasta; k++) {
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
}

static void bp_rs_cerrar_desde(bp_rs_marco *m, int nivel) {
    bool saldado = false;
    while (m->n > 0 && m->e[m->n - 1].nivel >= nivel) {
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
    if (m->roto >= nivel) m->roto = BP_RS_SANO;
}

/* Un relleno con patrón: su trayecto recorta el patrón, y va igual. mask es la del estado y se queda con lo que cubre algo; false
 * si tiene que ir con la máscara. Al acabar de pintarlo, bp_rs_patron_acabar. */
static bool bp_rs_patron(const bp_path *path, bp_mat ctm, bool even_odd, uint8_t *mask, const bp_surface *surf) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || m->surf != surf || m->en_patron || !surf->rgba || bp_fj_sin_pixeles(surf, false)) return false;
    bp_rs_entrada *e = &m->patron;
    if (bp_rs_de_ejes(path, ctm) || !bp_rs_encajar(path, ctm, surf->w, surf->h, e->caja)) return false;
    bp_rs_saldar(m);
    e->ctm = ctm;
    e->even_odd = even_odd;
    int caja[4] = {0, 0, surf->w, surf->h};
    if (!bp_rs_barrer(m, e, path, mask, caja, true)) return false;
    e->firma = bp_rs_firmar(path, ctm, even_odd);
    bp_rs_empezar(m, e);
    m->en_patron = true;
    return true;
}

static void bp_rs_patron_acabar(void) {
    bp_rs_marco *m = bp_rs_tls;
    bp_rs_acabar(m, &m->patron);
    m->en_patron = false;
}

/* t, un formulario sin componer, va a ir en surf, píxel a píxel, desde (x0, y0); de es lo que se recuerda de cuando se pintó, en
 * pintado (los mismos píxeles, aislados). Lo que ha dejado a medias un recorte se compone aquí como si el recorte fuera de surf, y
 * así casa con las piezas de otros: t se queda con lo de dentro. Si da true, tras componerla, bp_rs_patron_acabar. */
static bool bp_rs_componer(const bp_rs_memoria *de, const float *pintado, bp_surface *t, const bp_surface *surf, int x0, int y0) {
    bp_rs_marco *m = bp_rs_tls;
    if (!m || de->n == 0 || m->surf->rgba != surf->rgba || m->en_patron || t->premul) return false;
    bp_rs_entrada *e = &m->patron;
    e->n = 0;
    e->firma = 0;
    for (size_t j = 0; j < de->n; j++) {
        const bp_rs_pieza *q = &de->v[j];
        float *a = &t->rgba[4 * (size_t)q->i + 3];
        if (q->fondo[3] > 0.0f || q->cubierto > 1.0f - BP_RS_HOLGURA ||
            memcmp(q->queda, &pintado[4 * (size_t)q->i], sizeof(q->queda)) != 0) continue;
        const uint32_t x = q->i % (uint32_t)t->w + (uint32_t)x0, y = q->i / (uint32_t)t->w + (uint32_t)y0;
        if (!bp_rs_medio(e, y * (uint32_t)surf->w + x, q->cubierto)) break;
        memcpy(e->px[e->n - 1].lado, q->lado, sizeof(q->lado));
        *a = fminf(*a / q->cubierto, 1.0f);
    }
    if (e->n == 0) return false;
    bp_rs_empezar(m, e);
    m->en_patron = true;
    return true;
}
