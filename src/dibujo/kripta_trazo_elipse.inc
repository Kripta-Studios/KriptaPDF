/* SPDX-License-Identifier: AGPL-3.0-only */
/* Trazos con una CTM que deforma (Kripta Studios, 2026-12-23; ISO 32000-1, 8.4.3.2 y 8.5.3.2). Incluido por bp_rast.c.
 *
 * El grosor se mide en el espacio de usuario: la pluma es un círculo allí y, con escalas distintas en cada eje o con
 * inclinación, una elipse en el dispositivo, así que el grosor en píxeles depende de la dirección del trazo. Las rutas
 * por segmentos de bp_rast.c llevan un solo medio grosor en píxeles, que vale para las matrices que conservan los
 * ángulos; cuando la diferencia se ve (bp_trazo_deformado), el trazo es el relleno de su contorno, construido aquí.
 *
 * El contorno de un subcamino abierto es un polígono: el lado izquierdo de ida, el remate, el lado izquierdo de vuelta
 * y el otro remate. El de uno cerrado son dos, uno por sentido. En cada vértice, el lado de fuera del giro lleva la
 * unión y el de dentro pasa por el vértice o ataja (elipse_union): la ruta equivale a un rectángulo por tramo y una cuña por unión,
 * todos con el mismo sentido, y su relleno con la regla del número de vueltas no nulo es exactamente la unión. */

typedef struct trazo_elipse {
    bp_path *out;      /* en el dispositivo */
    bp_mat m, inv;     /* solo su parte lineal */
    double hw;         /* medio grosor, en el espacio de usuario */
    double paso;       /* ángulo máximo entre dos vértices de un arco */
    double max_arco;   /* vértices de un arco, como mucho */
    double r_min;      /* lo que mide la pluma, en píxeles, en su dirección más corta */
    double w, h;       /* la superficie */
    int cap, join;
    double miter;
} trazo_elipse;

/* c más el vector (x, y) del espacio de usuario por el medio grosor. */
static inline void elipse_poner(const trazo_elipse *e, bp_pt c, double x, double y, bool primero) {
    const double px = c.x + e->hw * (e->m.a * x + e->m.c * y), py = c.y + e->hw * (e->m.b * x + e->m.d * y);
    if (primero) bp_path_move(e->out, px, py);
    else bp_path_line(e->out, px, py);
}

/* Un arco de más vértices no se parte más: con 4096 la flecha de 0,03 px vale hasta un radio de 400.000 px en media vuelta.
 * Con muchos arcos, el tope baja para que juntos no pasen de ELIPSE_PUNTOS (64 MiB), y nunca de 32, los que pide esa flecha
 * con 25 px de radio. */
#define ELIPSE_ARCO_MAX 4096.0
#define ELIPSE_ARCO_MIN 32.0
#define ELIPSE_PUNTOS 4194304

/* Los vértices interiores del arco de centro c que empieza en el vector unidad n y gira `giro` a la derecha. Si la pluma
 * puesta en c rebasa toda la superficie, el arco no se ve: basta con que sus cuerdas tampoco la toquen, y las de un cuarto de
 * vuelta quedan a cos(45°) del radio. */
static void elipse_arco(const trazo_elipse *e, bp_pt c, bp_pt n, double giro) {
    const double lejos = hypot(fmax(fabs(c.x), fabs(e->w - c.x)), fmax(fabs(c.y), fabs(e->h - c.y)));
    const double paso = 0.7 * e->r_min > lejos + 1.0 ? 0.5 * M_PI : e->paso;
    const int k = (int)fmin(ceil(giro / paso), e->max_arco);
    for (int i = 1; i < k; i++) {
        const double t = giro * i / k, co = cos(t), se = sin(t);
        elipse_poner(e, c, n.x * co + n.y * se, n.y * co - n.x * se, false);
    }
}

/* Dirección unidad y largo, en el espacio de usuario, de a hacia b (puntos del dispositivo). false si coinciden. */
static bool elipse_dir(const trazo_elipse *e, bp_pt a, bp_pt b, bp_pt *u, double *largo) {
    const double dx = b.x - a.x, dy = b.y - a.y;
    const double x = e->inv.a * dx + e->inv.c * dy, y = e->inv.b * dx + e->inv.d * dy, l = hypot(x, y);
    if (!(l > 0.0) || !bp_finito(l)) return false;
    *u = (bp_pt){x / l, y / l};
    *largo = l;
    return true;
}

/* El lado izquierdo en el vértice v, donde se pasa de la dirección u0 a la u1; `corto` es el largo del menor de los dos
 * tramos. Si los bordes de los dos se cortan, con ese punto basta: por fuera es el pico del inglete y, por dentro, lo que
 * se quita ya lo cubre el otro tramo. En media vuelta los bordes son la misma recta y no se cortan: ninguno de los dos lados
 * es el de dentro, y los dos llevan la unión. */
static void elipse_union(const trazo_elipse *e, bp_pt v, bp_pt u0, bp_pt u1, double corto, bool primero) {
    const bp_pt n0 = {-u0.y, u0.x}, n1 = {-u1.y, u1.x};
    const double cruz = u0.x * u1.y - u0.y * u1.x, punto = u0.x * u1.x + u0.y * u1.y;
    const bool dentro = cruz > 1e-7;
    if (fabs(cruz) < 1e-7 && punto > 0.0) {
        elipse_poner(e, v, n0.x, n0.y, primero);
        return;
    }
    if (dentro ? 2.0 * e->hw * cruz <= corto * (1.0 + punto)
               : e->join == 0 && 1.0 + punto > 1e-9 && 2.0 / (1.0 + punto) <= e->miter * e->miter) {
        elipse_poner(e, v, (n0.x + n1.x) / (1.0 + punto), (n0.y + n1.y) / (1.0 + punto), primero);
        return;
    }
    elipse_poner(e, v, n0.x, n0.y, primero);
    if (dentro) bp_path_line(e->out, v.x, v.y);
    else if (e->join == 1) elipse_arco(e, v, n0, atan2(fabs(cruz), punto));
    elipse_poner(e, v, n1.x, n1.y, false);
}

/* Del lado izquierdo al derecho en el extremo v, al que se llega con la dirección u. */
static void elipse_remate(const trazo_elipse *e, bp_pt v, bp_pt u, bool primero) {
    const bp_pt n = {-u.y, u.x};
    elipse_poner(e, v, n.x, n.y, primero);
    if (e->cap == 1) {
        elipse_arco(e, v, n, M_PI);
    } else if (e->cap == 2) {
        elipse_poner(e, v, n.x + u.x, n.y + u.y, false);
        elipse_poner(e, v, u.x - n.x, u.y - n.y, false);
    }
    elipse_poner(e, v, -n.x, -n.y, false);
}

/* El contorno de la poligonal de los n puntos de p, que pierde los repetidos. */
static void elipse_poligonal(const trazo_elipse *e, bp_pt *p, int n, bool cerrada) {
    bp_pt u = {0.0, 0.0}, v;
    double lu = 0.0, lv = 0.0;
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (!bp_finito(p[i].x) || !bp_finito(p[i].y)) return;
        if (k == 0 || elipse_dir(e, p[k - 1], p[i], &u, &lu)) p[k++] = p[i];
    }
    while (cerrada && k > 1 && !elipse_dir(e, p[k - 1], p[0], &u, &lu)) k--;
    if (k == 0) return;
    if (k == 1) { /* 8.5.3.2: un punto solo se ve con remate redondo */
        if (e->cap != 1) return;
        const bp_pt n0 = {1.0, 0.0};
        elipse_poner(e, p[0], n0.x, n0.y, true);
        elipse_arco(e, p[0], n0, 2.0 * M_PI);
        bp_path_close(e->out);
        return;
    }
    for (int s = 0; s < 2; s++) { /* de ida y de vuelta */
#define ELIPSE_P(i) p[s == 0 ? (i) : k - 1 - (i)]
        const int uniones = cerrada ? k : k - 2;
        bool dir = elipse_dir(e, ELIPSE_P(0), ELIPSE_P(1), &u, &lu);
        for (int i = 0; i < uniones && dir; i++) {
            const bp_pt q = ELIPSE_P((i + 1) % k);
            dir = elipse_dir(e, q, ELIPSE_P((i + 2) % k), &v, &lv);
            if (dir) elipse_union(e, q, u, v, fmin(lu, lv), i == 0 && (cerrada || s == 0));
            u = v;
            lu = lv;
        }
        if (!cerrada && dir) elipse_remate(e, ELIPSE_P(k - 1), u, uniones == 0 && s == 0);
        if (cerrada || s == 1) bp_path_close(e->out);
#undef ELIPSE_P
    }
}

/* Ninguna dirección de la pluma mide más que esto, en píxeles. Un line_width negativo es el de la línea más fina, en píxeles: mide lo
 * mismo en todas las direcciones, así que su pluma es un círculo en el dispositivo, deforme lo que deforme la CTM (ISO 32000-1,
 * 8.4.3.2). */
static double trazo_elipse_radio(bp_mat ctm, double line_width) {
    if (line_width < 0.0) return -sqrt(0.5) * line_width;
    return 0.5 * line_width * sqrt(ctm.a * ctm.a + ctm.b * ctm.b + ctm.c * ctm.c + ctm.d * ctm.d);
}

/* A cuánto de su eje puede llegar el trazo, en píxeles. */
static double trazo_elipse_margen(bp_mat ctm, double line_width, int join, double miter) {
    return trazo_elipse_radio(ctm, line_width) * (join == 0 ? fmax(miter, 1.5) : 1.5) + 2.0;
}

/* Con más radio, en píxeles, la pluma se queda en este: un borde a esa distancia de su vértice ya no pasa por ninguna
 * superficie, y las coordenadas del contorno conservan los decimales (trazo_area_pintar las sujeta a 1e9). */
#define ELIPSE_RADIO_MAX 1e8

/* Los contornos de los guiones se rellenan por tandas de estos puntos (16 MiB): con la pluma ancha, uno solo tiene cientos, y
 * todos juntos crecían sin tope. Un trazo con menos, casi cualquiera, va en una sola tanda, directo a la superficie. */
#define ELIPSE_TANDA 1048576

/* Lo que cubren las tandas: en cada píxel, la mayor de sus coberturas, y se compone una vez al final, como si fueran un solo
 * contorno. En los bordes que se cruzan dentro de un píxel queda algo por debajo de la unión exacta; sumarlas oscurecería
 * el borde común de los guiones de una recta. */
typedef struct elipse_tandas {
    float *cob;     /* NULL: ninguna */
    bp_surface una; /* donde se rellena cada una */
} elipse_tandas;

/* Rellena out en las tandas t y lo vacía. false, sin tocar nada, si no hay memoria. */
static bool elipse_tanda(elipse_tandas *t, bp_path *out, const bp_surface *surf, int num_threads) {
    const size_t n = (size_t)surf->w * (size_t)surf->h;
    if (!t->cob) {
        t->una = (bp_surface){.w = surf->w, .h = surf->h, .rgba = (float *)calloc(n, 4u * sizeof(float)), .muestras = surf->muestras};
        t->cob = (float *)calloc(n, sizeof(float));
        if (!t->cob || !t->una.rgba) {
            free(t->cob);
            free(t->una.rgba);
            *t = (elipse_tandas){0};
            return false;
        }
    }
    bp_rast_fill_path(out, bp_mat_identity(), false, 0.0f, 0.0f, 0.0f, 1.0f, BP_BM_NORMAL, NULL, &t->una, num_threads);
    for (size_t i = 0; i < n; i++) t->cob[i] = fmaxf(t->cob[i], t->una.rgba[4 * i + 3]);
    memset(t->una.rgba, 0, n * 4u * sizeof(float));
    bp_path_reset(out);
    return true;
}

/* El trazo de path, o el de los guiones segs, que ya vienen en el dispositivo; con `cortes`
 * (AREA_CORTES o AREA_CORTES_GUIONES), por su área exacta y no por el barrido de los rellenos. Solo las filas [y0, y1), que
 * salen igual que en la superficie entera; sin ser todas, únicamente un trazo continuo con `cortes`, y false, sin pintar nada, si
 * no hay memoria. */
static bool trazo_elipse_filas(const bp_path *path, const bp_seg *segs, int n_segs, bp_mat ctm, double line_width, int cap,
                               int join, double miter, float r, float g, float b, float a, bp_blend_mode bm,
                               const uint8_t *clip_mask, bp_surface *surf, int fila0, int fila1, int num_threads, int cortes) {
    bp_mat lineal = ctm;
    lineal.e = lineal.f = 0.0;
    if (line_width < 0.0) {
        lineal = bp_mat_identity();
        line_width = -line_width;
    }
    bp_path out;
    bp_path_init(&out);
    const double radio = fmax(trazo_elipse_radio(lineal, line_width), 1e-300);
    trazo_elipse e = {.out = &out, .m = lineal, .inv = bp_mat_identity(), .hw = 0.5 * line_width * fmin(1.0, ELIPSE_RADIO_MAX / radio),
                      .w = surf->w, .h = surf->h, .cap = cap, .join = join, .miter = miter};
    if (!bp_mat_invert(lineal, &e.inv)) return true;
    /* la flecha de cada arco, 0,03 px */
    e.paso = fmin(sqrt(0.24 / fmax(radio, 0.24)), 0.25 * M_PI);
    const double margen = trazo_elipse_margen(lineal, line_width, join, miter);
    /* El producto de la dirección más larga y la más corta es el determinante. */
    e.r_min = e.hw * e.hw * fabs(lineal.a * lineal.d - lineal.b * lineal.c) / fmin(radio, ELIPSE_RADIO_MAX);
    e.max_arco = segs ? ELIPSE_ARCO_MAX : bp_clampd(ELIPSE_PUNTOS / (2.0 * path->pt_len + 1.0), ELIPSE_ARCO_MIN, ELIPSE_ARCO_MAX);

    elipse_tandas tandas = {0};
    bp_pt *p = NULL;
    int cap_p = 0;
    const int total = segs ? n_segs : path->sub_len;
    for (int i = 0; i < total;) {
        int n;
        bool cerrada = false;
        const bp_subpath *sub = NULL;
        if (segs) { /* un guion, con los vértices en los que dobla */
            n = 2;
            while (i + n - 1 < n_segs && segs[i + n - 1].sigue) n++;
        } else {
            sub = &path->subs[i];
            n = BP_SUB_COUNT(sub);
            cerrada = BP_SUB_CLOSED(sub);
        }
        if (n > cap_p) {
            bp_pt *q = (bp_pt *)realloc(p, (size_t)n * sizeof(*p));
            if (!q) break;
            p = q;
            cap_p = n;
        }
        double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
        for (int k = 0; k < n; k++) {
            if (segs) p[k] = k == 0 ? segs[i].p0 : segs[i + k - 1].p1;
            else bp_mat_apply(ctm, path->pts[sub->start + k].x, path->pts[sub->start + k].y, &p[k].x, &p[k].y);
            x0 = fmin(x0, p[k].x);
            x1 = fmax(x1, p[k].x);
            y0 = fmin(y0, p[k].y);
            y1 = fmax(y1, p[k].y);
        }
        i += segs ? n - 1 : 1;
        if (n <= 0 || x1 + margen < 0.0 || y1 + margen < fila0 || x0 - margen > surf->w || y0 - margen > fila1) continue;
        elipse_poligonal(&e, p, n, cerrada);
        if (segs && out.pt_len >= ELIPSE_TANDA) {
            if (trazo_no_captura()) break;
            elipse_tanda(&tandas, &out, surf, num_threads);
        }
    }
    free(p);
    if (tandas.cob && elipse_tanda(&tandas, &out, surf, num_threads)) {
        for (int y = 0; y < surf->h; y++) {
            for (int x = 0; x < surf->w; x++) {
                stroke_put_px(surf, clip_mask, NULL, 0, 0, 0, x, y, tandas.cob[(size_t)y * (size_t)surf->w + (size_t)x], r, g, b, a, bm);
            }
        }
        free(tandas.cob);
        free(tandas.una.rgba);
        bp_path_free(&out);
        return true;
    }
    if (trazo_cap) {
        trazo_capturar_contorno(&out, r, g, b, a, bm, surf, cortes);
        bp_path_free(&out);
        return true;
    }
    bool hecho = true;
    if (!cortes || !trazo_area_pintar(&out, r, g, b, a, bm, clip_mask, surf, fila0, fila1, num_threads, cortes)) {
        hecho = fila0 <= 0 && fila1 >= surf->h;
        if (hecho) bp_rast_fill_path(&out, bp_mat_identity(), false, r, g, b, a, bm, clip_mask, surf, num_threads);
    }
    bp_path_free(&out);
    return hecho;
}

static void trazo_elipse_pintar(const bp_path *path, const bp_seg *segs, int n_segs, bp_mat ctm, double line_width, int cap,
                                int join, double miter, float r, float g, float b, float a, bp_blend_mode bm,
                                const uint8_t *clip_mask, bp_surface *surf, int num_threads, int cortes) {
    (void)trazo_elipse_filas(path, segs, n_segs, ctm, line_width, cap, join, miter, r, g, b, a, bm, clip_mask, surf, 0, surf->h,
                             num_threads, cortes);
}
