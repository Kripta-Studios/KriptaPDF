/* SPDX-License-Identifier: AGPL-3.0-only */
/* Kripta Studios. Antes de sumar coberturas, convertir un solo relleno
 * en cajas disjuntas. Las fronteras interiores no son bordes de tinta. */
typedef struct {
    float x, y;
    int d;
} bp_cambio;

typedef struct {
    float x;
    int d;
} bp_frente;

static int bp_orden_cambio(const void *p, const void *q) {
    const bp_cambio *a = p, *b = q;
    if (a->y != b->y) return a->y < b->y ? -1 : 1;
    return (a->x > b->x) - (a->x < b->x);
}

/* En una tabla ordenada por filas o por columnas, basta comprobar
 * las bandas ya visitadas y las dos puntas de la banda actual. */
static bool bp_bandas_separadas(const bp_rect_batch *rb, bool columnas) {
    float izq, der, bajo, alto;
    if (columnas) bp_rect_batch_get(rb, 0, &bajo, &izq, &alto, &der);
    else bp_rect_batch_get(rb, 0, &izq, &bajo, &der, &alto);
    float y0 = bajo, y1 = alto;
    for (int i = 1; i < rb->len; i++) {
        float a, b, c, d;
        if (columnas) bp_rect_batch_get(rb, i, &b, &a, &d, &c);
        else bp_rect_batch_get(rb, i, &a, &b, &c, &d);
        if (b == y0 && d == y1) {
            if (a >= der) der = c;
            else if (c <= izq) izq = a;
            else return false;
        } else {
            if (b >= alto) alto = d;
            else if (d <= bajo) bajo = b;
            else return false;
            y0 = b;
            y1 = d;
            izq = a;
            der = c;
        }
    }
    return true;
}

/* Si las cajas llegan desordenadas, un bit por píxel basta para
 * descartar un solape. No se repasa un píxel ya marcado: en cuanto
 * aparece una duda se pasa al barrido. Usar el mapa solo si cabe en
 * el espacio que ocuparían los cuatro eventos por caja. */
static bool bp_tiras_aparte(const bp_rect_batch *rb, int w, int h) {
    size_t paso = ((size_t)w + 63) / 64;
    if (!paso || h <= 0 || (size_t)h > (size_t)rb->len * 4 * sizeof(bp_cambio) / sizeof(uint64_t) / paso) return false;
    uint64_t *mapa = calloc(paso * (size_t)h, sizeof(*mapa));
    if (!mapa) return false;
    bool aparte = true;
    for (int i = 0; i < rb->len; i++) {
        float a, b, c, d;
        bp_rect_batch_get(rb, i, &a, &b, &c, &d);
        if (!(a < c && b < d && a < (float)w && b < (float)h && c > 0 && d > 0)) continue;
        int x0 = a > 0 ? (int)a : 0, x1 = c < (float)w ? (int)ceilf(c) : w;
        int y0 = b > 0 ? (int)b : 0, y1 = d < (float)h ? (int)ceilf(d) : h;
        int izq = x0 / 64, der = (x1 - 1) / 64;
        for (int k = izq; k <= der; k++) {
            uint64_t m = k == izq ? UINT64_MAX << (x0 % 64) : UINT64_MAX;
            if (k == der) m &= UINT64_MAX >> (63 - (x1 - 1) % 64);
            for (int y = y0; y < y1; y++) {
                uint64_t *p = mapa + (size_t)y * paso + k;
                if (*p & m) {
                    aparte = false;
                    goto fin;
                }
                *p |= m;
            }
        }
    }
fin:
    free(mapa);
    return aparte;
}

/* Juntar las vueltas en la misma x antes de aplicar la regla de relleno. */
static int bp_actualizar_frente(const bp_frente *a, int na, const bp_cambio *e, int ne, bp_frente *b) {
    int i = 0, j = 0, n = 0;
    while (i < na || j < ne) {
        float x = j == ne || (i < na && a[i].x < e[j].x) ? a[i].x : e[j].x;
        int d = 0;
        if (i < na && a[i].x == x) d = a[i++].d;
        while (j < ne && e[j].x == x) d += e[j++].d;
        if (d) b[n++] = (bp_frente){x, d};
    }
    return n;
}

/* Cada intervalo horizontal continúa hacia abajo mientras no cambien sus
 * extremos. prev y sig son índices en salida, en orden creciente de x.
 * Si la descomposición cuesta demasiado (visitas: unos milisegundos)
 * volvemos al lote original intacto. par_impar: lo que rellena la regla par-impar, en vez de la unión; dos cajas
 * iguales se anulan. NULL: vale el lote, porque ninguna pisa a otra (*cuenta 0), o no se ha podido saber (-1). */
static bp_dev_rect *bp_union_cajas(const bp_rect_batch *rb, const bp_surface *surf, bool par_impar, int *cuenta) {
    int n = rb->len, cap = n;
    *cuenta = -1;
    if (n > (int)((16u << 20) / (4 * sizeof(bp_cambio) + 4 * sizeof(bp_frente) + 2 * sizeof(int)))) return NULL;
    if (bp_bandas_separadas(rb, false) || bp_bandas_separadas(rb, true) || bp_tiras_aparte(rb, surf->w, surf->h)) {
        *cuenta = 0;
        return NULL;
    }
    bp_dev_rect *salida = malloc((size_t)n * sizeof(*salida));
    bp_cambio *ev = malloc(4 * (size_t)n * sizeof(*ev));
    bp_frente *bordes = malloc(4 * (size_t)n * sizeof(*bordes));
    int *v = malloc(2 * (size_t)n * sizeof(*v));
    bool solape = false;
    if (!salida || !ev || !bordes || !v) {
        if (par_impar) bp_pintura_dudosa();
        goto fallo;
    }
    int ne = 0;
    for (int i = 0; i < n; i++) {
        bp_dev_rect c;
        bp_rect_batch_get(rb, i, &c.x0, &c.y0, &c.x1, &c.y1);
        if (c.x1 <= c.x0 || c.y1 <= c.y0) continue;
        ev[ne++] = (bp_cambio){c.x0, c.y0, 1};
        ev[ne++] = (bp_cambio){c.x1, c.y0, -1};
        ev[ne++] = (bp_cambio){c.x0, c.y1, -1};
        ev[ne++] = (bp_cambio){c.x1, c.y1, 1};
    }
    qsort(ev, (size_t)ne, sizeof(*ev), bp_orden_cambio);
    bp_frente *a = bordes, *b = bordes + 2 * n;
    int *prev = v, *sig = v + n;
    int na = 0, np = 0, ns = 0;
    int64_t visitas = 0;
    for (int i = 0; i < ne;) {
        int k = i;
        float y = ev[i].y;
        do i++; while (i < ne && ev[i].y == y);
        if (i == ne) break;
        visitas += na + (i - k);
        if (visitas > (1 << 22) + 128 * (int64_t)n) goto fallo;
        na = bp_actualizar_frente(a, na, ev + k, i - k, b);
        bp_frente *f = a;
        a = b;
        b = f;
        float z = ev[i].y, x = 0.0f;
        int vueltas = 0, p = 0, m = 0;
        bool dentro = false;
        for (int t = 0; t < na; t++) {
            vueltas += a[t].d;
            if (vueltas > 1) solape = true;
            bool sigue = par_impar ? (vueltas & 1) != 0 : vueltas != 0;
            if (dentro == sigue) continue;
            dentro = sigue;
            if (sigue) {
                x = a[t].x;
                continue;
            }
            float u = a[t].x;
            while (p < np && salida[prev[p]].x0 < x) p++;
            if (p < np && salida[prev[p]].x0 == x && salida[prev[p]].x1 == u) {
                salida[prev[p]].y1 = z;
                sig[m++] = prev[p++];
            } else {
                if (ns == cap) {
                    const int max = (int)((16u << 20) / sizeof(*salida));
                    if (cap >= max) goto fallo;
                    cap = cap < max / 2 ? 2 * cap : max;
                    bp_dev_rect *q = realloc(salida, (size_t)cap * sizeof(*q));
                    if (!q) {
                        if (par_impar) bp_pintura_dudosa();
                        goto fallo;
                    }
                    salida = q;
                }
                salida[ns] = (bp_dev_rect){x, y, u, z};
                sig[m++] = ns++;
            }
        }
        int *ant = prev;
        prev = sig;
        sig = ant;
        np = m;
    }
    if (!solape) {
        *cuenta = 0;
        goto fallo;
    }
    *cuenta = ns;
    goto fin;
fallo:
    free(salida);
    salida = NULL;
fin:
    free(v);
    free(bordes);
    free(ev);
    return salida;
}

/* f y F, solo para lotes de un mismo sentido y sin recorte pendiente; con par_impar, f*, de los dos sentidos.
 * Los consumidores copian el lote si el dibujo queda aplazado. */
static bool bp_rellenar_cajas(const bp_rect_batch *rb, const bp_gstate *gs, bp_surface *surf, bool par_impar, int nt, int depth) {
    bp_rect_batch lote;
    bp_dev_rect *piezas = NULL;
    int n = 0;
    if (rb->len > 1) piezas = bp_union_cajas(rb, surf, par_impar, &n);
    if (par_impar && n < 0) return false; /* sumar cajas que se pisan no es esa regla */
    if (piezas) {
        if (n == 0) { /* se anulan todas */
            free(piezas);
            return true;
        }
        lote = *rb;
        lote.use_f32 = true;
        lote.rects = piezas;
        lote.len = n;
        rb = &lote;
    }
    bool ok;
#ifdef KRIPTA_K42
    if (gs->aplazado && gs->fill_cs != BP_CS_PATTERN && !gs->smask_dict && gs->bm == BP_BM_NORMAL && rb->len > 0) {
        int c[4];
        if (!bp_k42_caja_lote(rb, 0.0f, surf, c)) memset(c, 0, sizeof(c));
        if (bp_ld_al_lote(gs, surf, depth, c, NULL, false, rb, true) || c[0] >= c[2] ||
            bp_ld_ante(gs, surf, depth, c, BP_LD_LISO)) {
            free(piezas);
            return true;
        }
    }
    if (nt) ok = bp_c1_rects(rb, gs) || bp_k42_paint_fill(rb, gs, surf, nt, depth);
    else ok = bp_rect_batch_paint_fill(rb, gs, surf);
#else
    (void)nt;
    (void)depth;
    ok = bp_rect_batch_paint_fill(rb, gs, surf);
#endif
    if (piezas) free(piezas);
    return ok;
}

/* t, con el píxel de cada orilla de [lo, hi] estirado: lo que el recorte deja ver de él pasa a ocuparlo entero. */
static double bp_orilla_estirar(double t, double lo, double hi) {
    const double p = floor(lo), u = ceil(hi) - 1.0;
    if (t < p + 1.0) return p + (t - lo) / (fmin(p + 1.0, hi) - lo);
    return t > u ? u + (t - u) / (hi - u) : t;
}

/* Al revés: ese píxel, encogido a lo que el recorte deja ver de él. */
static double bp_orilla_encoger(double t, double lo, double hi) {
    const double p = floor(lo), u = ceil(hi) - 1.0;
    if (t < p + 1.0) return lo + (fmax(t, p) - p) * (fmin(p + 1.0, hi) - lo);
    return t > u ? u + (fmin(t, u + 1.0) - u) * (hi - u) : t;
}

#define BP_ORILLA_FINA 0.99963f /* una de 1 mide a veces algo menos en una ventana, por el redondeo: que no decida */
#define BP_ORILLA_CAJAS 64 /* de un trayecto, contando las que la ventana no ve */
typedef struct bp_orilla {
    bp_rect_batch *rb;
    bp_gstate g; /* sin recorte */
    bp_surface *surf;
    int nt, depth, n;
    bp_dev_rect una[4 * BP_ORILLA_CAJAS];
} bp_orilla;

static bool bp_orilla_pintar(bp_orilla *o, const bp_gstate *gs) {
    bp_rect_batch lote = *o->rb;
    lote.use_f32 = true;
    lote.rects = o->una;
    lote.len = o->n;
    o->n = 0;
    return lote.len == 0 || bp_rellenar_cajas(&lote, gs, o->surf, false, o->nt, o->depth);
}

/* De la caja i, de menos de un píxel en el eje k, lo que cae en [m0, m1): píxeles de la orilla que no están en la máscara. Sin los tramos
 * que pisa otra con f*, o con f una del otro sentido: ahí se anulan. */
static void bp_orilla_muertos(bp_orilla *o, float (*c)[4], int i, int k, double m0, double m1, bool par_impar) {
    const double *r = o->g.clip_ruta;
    const double p0 = floor(m0), p1 = ceil(m1);
    const int e = 1 - k;
    if (m1 - m0 <= 1e-3 || c[i][k] >= p1 || c[i][k + 2] <= p0) return;
    for (float x = c[i][e]; x < c[i][e + 2];) {
        float fin = c[i][e + 2], salta = x;
        for (int j = 0; j < o->rb->len; j++) {
            if (j == i || (!par_impar && (o->rb->recorridos[j] < 0) == (o->rb->recorridos[i] < 0)) || c[j][k] >= c[i][k + 2] ||
                c[j][k + 2] <= c[i][k] || c[j][k] >= p1 || c[j][k + 2] <= p0 || c[j][e + 2] <= x) continue;
            if (c[j][e] <= x) salta = fmaxf(salta, c[j][e + 2]);
            else fin = fminf(fin, c[j][e]);
        }
        if (salta > x) {
            x = salta;
            continue;
        }
        double v[4];
        v[e] = bp_orilla_encoger(x, r[e], r[e + 2]);
        v[e + 2] = bp_orilla_encoger(fin, r[e], r[e + 2]);
        v[k] = fmax(m0, bp_orilla_encoger(c[i][k], r[k], r[k + 2]));
        v[k + 2] = fmin(m1, bp_orilla_encoger(c[i][k + 2], r[k], r[k + 2]));
        if (k == 0) { /* las esquinas, de las bajas */
            v[1] = fmax(v[1], o->g.clip_px[1]);
            v[3] = fmin(v[3], o->g.clip_px[3]);
        }
        if (v[2] > v[0] && v[3] > v[1]) {
            if (o->n == (int)(sizeof(o->una) / sizeof(o->una[0]))) (void)bp_orilla_pintar(o, &o->g);
            o->una[o->n++] = (bp_dev_rect){(float)v[0], (float)v[1], (float)v[2], (float)v[3]};
        }
        x = fin;
    }
}

/* ¿Cierra el lote de C1 la única caja de un f*? Como en c1_admite_corta y bp_caja_sin_ver: menuda, o en la orilla de la página, y no baja. */
static bool bp_orilla_cierra(const bp_rect_batch *rb, const float c[4], const bp_mat *m, const bp_surface *surf) {
    if (bp_caja_es_baja(c[1], c[3])) return false;
    const double *u = rb->exacta, *t = bp_c1_entera, toda[4] = {0.0, 0.0, surf->w, surf->h};
    if (!(t[0] < t[2] && t[1] < t[3])) t = toda;
    const double x0 = m->a * u[0] + m->c * u[1] + m->e, y0 = m->b * u[0] + m->d * u[1] + m->f;
    const double x1 = x0 + m->a * u[2] + m->c * u[3], y1 = y0 + m->b * u[2] + m->d * u[3];
    return (fabs(x1 - x0) <= 2.0 && fabs(y1 - y0) <= 2.0) || fmax(x0, x1) <= t[0] + 1.0 || fmin(x0, x1) >= t[2] - 1.0 ||
           fmax(y0, y1) <= t[1] + 1.0 || fmin(y0, y1) >= t[3] - 1.0;
}

/* Cajas de menos de un píxel de alto, o de ancho, en la orilla de un recorte rectangular. En el lote de C1 el recorte corta por áreas, pero
 * cualquier cosa que lo cierre (un trazo, una foto, un punto, otro recorte) deja solo la máscara, y en ella no están los píxeles que cubre a
 * menos de medias: ahí la raya de arriba de una tabla desaparecía.
 * Una caja sola que perdería algo se cambia por lo que deja ver de ella el recorte, como en bp_raya_en_fino, y se pinta sin él. Con el lote
 * abierto va a él, que no se puede cerrar: una ventana que no la vea no lo cerraría. El lote multiplica lo que cubren la caja y el recorte;
 * con la orilla estirada, eso es lo que cubren los dos a la vez. true: pintada.
 * Si hay más en el trayecto, no se saca ninguna, porque la ventana puede no ver a la que la pisa: con el lote cerrado se añade, solo en los
 * píxeles que no están en la máscara, lo que habría pintado el lote, y el trayecto sigue su camino. false. */
static bool bp_cajas_de_orilla(bp_rect_batch *rb, const bp_path *path, const bp_gstate *gs, bp_surface *surf, bool par_impar, int nt, int depth) {
    const int64_t cajas = (int64_t)rb->len + path->cajas_fuera;
    if ((!gs->clip_mask && !gs->aplazado) || gs->clip_otro || gs->clip_ajeno || bp_mc.oc_mc != 0 || rb->len <= 0 || cajas > BP_ORILLA_CAJAS ||
        gs->fill_cs == BP_CS_PATTERN || gs->smask_dict || gs->bm != BP_BM_NORMAL || gs->fill_alpha <= 1e-7f) return false;
    const double *r = gs->clip_ruta;
    float c[BP_ORILLA_CAJAS][4];
    bool pierde[2] = {false, false};
    for (int i = 0; i < rb->len; i++) {
        bp_rect_batch_get(rb, i, &c[i][0], &c[i][1], &c[i][2], &c[i][3]);
        for (int k = 0; k < 2; k++) {
            const double a = fmax(c[i][k], r[k]), b = fmin(c[i][k + 2], r[k + 2]), e = 1e-3;
            pierde[k] = pierde[k] || (c[i][k + 2] - c[i][k] < BP_ORILLA_FINA && c[i][k + 2] > c[i][k] &&
                                      (cajas > 1 || (b - a > e && (floor(a + e) < gs->clip_px[k] || ceil(b - e) > gs->clip_px[k + 2]))));
        }
    }
    if (!pierde[0] && !pierde[1]) return false;
    bool abierto = bp_relleno_en_lote(gs, surf, depth);
    if (cajas > 1 && abierto) return false;
    if (abierto && par_impar && bp_orilla_cierra(rb, c[0], &gs->ctm, surf)) { /* la ventana que no la vea lo cierra (bp_paint_fill_fino) */
        bp_ld_sin_lote(surf, depth);
        bp_c1_cerrar(gs);
        abierto = false;
    }
    bp_orilla o;
    o.rb = rb;
    o.surf = surf;
    o.nt = nt;
    o.depth = depth;
    o.n = 0;
    o.g = *gs;
    o.g.clip_mask = NULL;
    o.g.clip_owned = o.g.clip_fino = o.g.aplazado_suyo = false;
    o.g.clip_grupo = NULL;
    o.g.clip_caja_de = NULL;
    o.g.aplazado = NULL;
    if (cajas == 1) {
        double v[4];
        for (int k = 0; k < 4; k++) {
            const double lo = r[k & 1], hi = r[(k & 1) + 2], t = fmin(fmax(c[0][k], lo), hi);
            v[k] = abierto ? bp_orilla_estirar(t, lo, hi) : t;
        }
        if (v[2] <= v[0] || v[3] <= v[1]) return false;
        o.una[o.n++] = (bp_dev_rect){(float)v[0], (float)v[1], (float)v[2], (float)v[3]};
        return bp_orilla_pintar(&o, abierto ? gs : &o.g);
    }
    for (int i = 0; i < rb->len; i++) {
        for (int k = 1; k >= 0; k--) {
            if (c[i][k + 2] - c[i][k] >= BP_ORILLA_FINA) continue;
            const double a = fmin(gs->clip_px[k], r[k + 2]), b = fmax(gs->clip_px[k + 2], a);
            bp_orilla_muertos(&o, c, i, k, r[k], a, par_impar);
            bp_orilla_muertos(&o, c, i, k, b, r[k + 2], par_impar);
        }
    }
    (void)bp_orilla_pintar(&o, &o.g);
    return false;
}

/* Con más cajas, f* va a K0. n cajas son como mucho 4n² + 4n visitas y n² piezas de bp_union_cajas: con estas no llega a ninguno de sus
 * topes, que la página podría pasar y una ventana, con menos cajas, no. */
#define BP_PAR_IMPAR_MAX 1000

/* f* de un trayecto que solo son cajas de lados de ejes y alguna tan baja que K0 podría no pintarla (bp_caja_es_baja): con su área,
 * como f. Lo deciden todas las de la página entera, también las que no están en el lote de la ventana. false: lo pinta K0, como un
 * recorte pendiente, un patrón, una máscara suave o un modo de fusión, que con f también van a K0. */
static bool bp_rellenar_par_impar(bp_rect_batch *rb, bp_path *path, const bp_gstate *gs, bp_surface *surf, int pendiente, int stag_n,
                                  int nt, int depth) {
    if (stag_n || pendiente || path->pt_len > 0 || gs->fill_cs == BP_CS_PATTERN || gs->smask_dict || gs->bm != BP_BM_NORMAL) return false;
    if ((int64_t)rb->len + path->cajas_fuera > BP_PAR_IMPAR_MAX) return false;
    if (bp_cajas_de_orilla(rb, path, gs, surf, true, nt, depth)) {
        rb->len = 0;
        rb->degenerados = 0;
        bp_path_sin_cajas(path);
        return true;
    }
    bool baja = path->caja_baja;
    for (int i = 0; i < rb->len && !baja; i++) {
        float x0, y0, x1, y1;
        bp_rect_batch_get(rb, i, &x0, &y0, &x1, &y1);
        baja = bp_caja_es_baja(y0, y1);
    }
    if (!baja) return false;
    path->caja_cierra = false; /* si no se ve, en la página entera va al lote (bp_paint_fill_fino) */
    if (rb->len <= 0 || (gs->fill_alpha > 1e-7f && !bp_rellenar_cajas(rb, gs, surf, true, nt, depth))) return false;
    rb->len = 0;
    rb->degenerados = 0;
    bp_path_sin_cajas(path);
    return true;
}
