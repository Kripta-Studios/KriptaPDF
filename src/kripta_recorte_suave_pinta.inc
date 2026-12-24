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
    e->n = 0;
    e->firma = 0;
    const bool cabe = bp_rs_encajar(path, gs->ctm, w, h, e->caja), ejes = bp_rs_de_ejes(path, gs->ctm);
    e->duro = ejes || !cabe;
    e->recto = ejes && cabe && m->surf->muestras > 1.0f;
    m->n++;
    if (!e->duro) m->pendientes++;
}

/* Lo aplazado se pinta: lo que sigue lee la superficie y cambia las máscaras. */
static void bp_rs_saldar(const bp_rs_marco *m) {
    if (bp_puntos_tls) bp_puntos_cortar(bp_puntos_tls);
    bp_oc_vaciar_lote();
    bp_ld_leer(m->surf, m->depth);
    if (m->rectas && m->rectas->n > 0) bp_v4_lote_vaciar(m->rectas, m->surf, m->nt);
    a70_saldar();
}

static bool bp_rs_medio(bp_rs_entrada *e, uint32_t i, uint8_t c) {
    if (e->n == e->cap) {
        if (e->n >= BP_RS_MEDIOS) return false;
        const size_t cap = e->cap ? 2u * e->cap : 256u;
        bp_rs_px *q = (bp_rs_px *)realloc(e->px, cap * sizeof(*q));
        if (!q) return false;
        e->px = q;
        e->cap = cap;
    }
    e->px[e->n].i = i;
    e->px[e->n++].c = (float)c / 255.0f;
    return true;
}

/* Barre el trayecto de e y deja en mask, con lo vivo dentro de caja, solo lo que cubre algo. Si apunta, los píxeles vivos que
 * cubre a medias van a su lista. Con false no ha tocado mask. */
static bool bp_rs_barrer(bp_rs_marco *m, bp_rs_entrada *e, const bp_path *ruta, uint8_t *mask, int caja[4], bool apunta) {
    const int w = m->surf->w, h = m->surf->h;
    const int x0 = e->caja[0] > caja[0] ? e->caja[0] : caja[0], x1 = e->caja[2] < caja[2] ? e->caja[2] : caja[2];
    const int y0 = e->caja[1] > caja[1] ? e->caja[1] : caja[1], y1 = e->caja[3] < caja[3] ? e->caja[3] : caja[3];
    const bool nada = x0 >= x1 || y0 >= y1;
    bool bien = true;
    if (!nada) {
        if (!m->cob) m->cob = (uint8_t *)calloc((size_t)w * (size_t)h, 1);
        if (!m->cob) return false;
        bp_rast_cobertura(ruta, e->ctm, e->even_odd, m->cob, w, h, m->nt);
        if (apunta) e->n = 0;
        for (int y = y0; apunta && bien && y < y1; y++) {
            const size_t f = (size_t)y * (size_t)w, fin = f + (size_t)x1;
            for (size_t i = f + (size_t)x0; bien && i < fin;) {
                uint64_t v;
                if (i + 8 <= fin) {
                    memcpy(&v, m->cob + i, 8);
                    if (v == 0u || v == UINT64_MAX) {
                        i += 8;
                        continue;
                    }
                }
                for (const size_t t = i + 8 < fin ? i + 8 : fin; bien && i < t; i++) {
                    const uint8_t c = m->cob[i];
                    if (c != 0 && c != 255 && mask[i]) bien = bp_rs_medio(e, (uint32_t)i, c);
                }
            }
        }
    }
    if (bien) {
        for (int y = caja[1]; y < caja[3]; y++) {
            uint8_t *f = mask + (size_t)y * (size_t)w;
            if (nada || y < y0 || y >= y1) {
                memset(f + caja[0], 0, (size_t)(caja[2] - caja[0]));
                continue;
            }
            const uint8_t *c = m->cob + (size_t)y * (size_t)w;
            memset(f + caja[0], 0, (size_t)(x0 - caja[0]));
            for (int x = x0; x < x1; x++) f[x] = c[x] ? f[x] : 0;
            memset(f + x1, 0, (size_t)(caja[2] - x1));
        }
        const int c[4] = {x0, y0, nada ? x0 : x1, nada ? y0 : y1};
        memcpy(caja, c, sizeof(c));
    } else {
        e->n = 0; /* solo pasa si apunta */
    }
    if (!nada) {
        for (int y = e->caja[1]; y < e->caja[3]; y++) {
            memset(m->cob + (size_t)y * (size_t)w + e->caja[0], 0, (size_t)(e->caja[2] - e->caja[0]));
        }
    }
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
    if (!m->lugar || m->lugar[i] == 0) return NULL;
    bp_rs_pieza *q = &m->piezas[m->lugar[i] - 1u];
    return memcmp(q->queda, r, sizeof(q->queda)) == 0 ? q : NULL; /* si no, lo ha tocado otro objeto */
}

/* Antes de pintar dentro del recorte e: guarda lo que hay en los píxeles a medias, y los deja como tiene que verlos. */
static void bp_rs_empezar(bp_rs_marco *m, bp_rs_entrada *e) {
    for (size_t j = 0; j < e->n; j++) {
        bp_rs_px *x = &e->px[j];
        float *r = &m->surf->rgba[4 * (size_t)x->i];
        const float c = x->c;
        const bp_rs_pieza *q = bp_rs_pieza_de(m, x->i, r);
        memcpy(x->orig, r, sizeof(x->orig));
        if (q && q->firma == e->firma) {
            memcpy(x->fondo, q->fondo, sizeof(x->fondo));
            memcpy(x->resto, q->resto, sizeof(x->resto));
            x->cubierto = q->cubierto;
            memcpy(r, q->dentro, sizeof(q->dentro));
        } else if (q && q->cubierto + c <= 1.0f + BP_RS_HOLGURA) {
            float p[4];
            bp_rs_leer(m->surf, r, p);
            memcpy(x->fondo, q->fondo, sizeof(x->fondo));
            for (int k = 0; k < 4; k++) x->resto[k] = p[k] - c * q->fondo[k];
            x->cubierto = q->cubierto + c;
            const float a = q->fondo[3];
            for (int k = 0; k < 3; k++) r[k] = m->surf->premul ? q->fondo[k] : a > 0.0f ? q->fondo[k] / a : 0.0f;
            r[3] = a;
        } else {
            bp_rs_leer(m->surf, r, x->fondo);
            for (int k = 0; k < 4; k++) x->resto[k] = (1.0f - c) * x->fondo[k];
            x->cubierto = c;
        }
        memcpy(x->ini, r, sizeof(x->ini));
    }
    e->activo = true;
}

/* Sitio para recordar lo del píxel i; NULL si no hay memoria. */
static bp_rs_pieza *bp_rs_recordar(bp_rs_marco *m, uint32_t i) {
    if (!m->lugar) m->lugar = (uint32_t *)calloc((size_t)m->surf->w * (size_t)m->surf->h, sizeof(uint32_t));
    if (!m->lugar) return NULL;
    if (m->lugar[i]) return &m->piezas[m->lugar[i] - 1u];
    if (m->n_piezas == BP_RS_MEDIOS) {
        for (size_t j = 0; j < m->n_piezas; j++) m->lugar[m->piezas[j].i] = 0;
        m->n_piezas = 0;
    }
    if (m->n_piezas == m->cap_piezas) {
        const size_t cap = m->cap_piezas ? 2u * m->cap_piezas : 256u;
        bp_rs_pieza *q = (bp_rs_pieza *)realloc(m->piezas, cap * sizeof(*q));
        if (!q) return NULL;
        m->piezas = q;
        m->cap_piezas = cap;
    }
    bp_rs_pieza *q = &m->piezas[m->n_piezas++];
    q->i = i;
    m->lugar[i] = (uint32_t)m->n_piezas;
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
        q->cubierto = x->cubierto;
        q->firma = e->firma;
        memcpy(q->queda, r, sizeof(q->queda));
        memcpy(q->dentro, dentro, sizeof(q->dentro));
        memcpy(q->fondo, x->fondo, sizeof(q->fondo));
        memcpy(q->resto, x->resto, sizeof(q->resto));
    }
    e->n = 0;
    e->activo = false;
}

/* Activa los recortes pendientes, con nivel el estado actual: rehace las máscaras desde el primero de ellos. */
static void bp_rs_activar(bp_rs_marco *m, int nivel) {
    bp_surface *surf = m->surf;
    if (!surf->rgba || bp_fj_sin_pixeles(surf, false)) return;
    int j = 0;
    while (j < m->n && (m->e[j].duro || m->e[j].activo)) j++;
    if (j == m->n || m->e[m->n - 1].nivel > nivel) return;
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
        for (int k = j; k < fin; k++) {
            bp_rs_entrada *e = &m->e[k];
            if (!e->duro && !e->activo) {
                m->pendientes--;
                e->firma = bp_rs_firmar(&e->ruta, e->ctm, e->even_odd);
                for (int q = 0; q < k; q++) e->repetido = e->repetido || (m->e[q].activo && m->e[q].firma == e->firma);
                if (bp_rs_barrer(m, e, &e->ruta, mask, c, !e->repetido)) bp_rs_empezar(m, e);
                else e->duro = true;
            } else if (e->activo && !bp_rs_barrer(m, e, &e->ruta, mask, c, false)) {
                bp_rs_recorte_duro(m, e, mask, c); /* sin memoria */
            }
            if (e->duro) bp_rs_recorte_duro(m, e, mask, c);
        }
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
