/* SPDX-License-Identifier: AGPL-3.0-only */
/* El borde de una imagen girada o sesgada (Kripta Studios, 2026-12-25). Incluido por bp_render.c.
 *
 * Una imagen ocupa el cuadrado unidad de su espacio (ISO 32000-1, 8.9.5.1), que con giro o sesgo es un paralelogramo de lados
 * oblicuos. Por el centro de cada píxel, esos lados salen a escalones. Aquí el paralelogramo es un recorte con su cobertura
 * (kripta_recorte_suave.inc), y la imagen se pinta en todos los píxeles que toca, con la muestra más cercana de su orilla en los
 * que tienen el centro fuera. Como cada píxel recuerda el fondo y lo que cubrieron las piezas de antes, entre las tiras o baldosas
 * de una imagen partida no asoma nada, las separadas por menos de un píxel no engordan y las finas pesan lo que miden.
 *
 * Si un lado es el mismo que uno de su recorte, ese borde contaría dos veces: lo lleva el recorte, y la imagen se alarga por ahí
 * o, si queda al otro lado de él, se encoge. También si el recorte entero cae a un lado de su recta: por ahí no se ve más que él.
 * Si el recorte tiene otra parte cerca, como la celda de al lado de una rejilla, solo hasta la mitad del hueco (bp_ib_hueco).
 * Lo mismo entre los recortes, los de quien pinta el formulario y su /BBox: el de dentro se aparta por el lado que comparte con uno
 * de fuera (bp_ib_ensanchar). Los demás, aunque pasen cerca, van cada uno con su cobertura.
 *
 * Van por centros, como siempre, las de lados rectos, para que casen con la rejilla; de una sesgada, sus dos lados rectos; las que
 * se leen a trozos sin decodificar enteras; las de un grupo knockout; las de una textura, que ya se reduce al ponerla; y las de un
 * formulario cuando no se sabe con qué recorte se pinta. */

/* Un lado que se aparta menos que esto de la horizontal o la vertical, por píxel de largo, es recto. Por píxel, para que todas las
 * baldosas de una imagen un poco girada, las anchas y las estrechas, vayan igual. */
#define BP_IB_RECTO (1.0 / 4096.0)
#define BP_IB_ALARGA 2.0  /* con esto, en píxeles, el lado alargado no corta ningún píxel del recorte */
#define BP_IB_JUNTOS 0.1  /* dos lados a menos de esto, en píxeles, son el mismo: se escriben con pocos decimales */

typedef struct bp_ib_borde {
    const uint8_t *dentro; /* los píxeles que toca, w x h; solo vale en caja. NULL: por centros */
    int caja[4];
    bool vacio; /* no toca ninguno: no hay nada que pintar ni que acabar */
} bp_ib_borde;

static void bp_ib_esquinas(bp_mat m, bp_pt p[4]) {
    for (int i = 0; i < 4; i++) bp_mat_apply(m, i == 1 || i == 2 ? 1.0 : 0.0, i >= 2 ? 1.0 : 0.0, &p[i].x, &p[i].y);
}

static bool bp_ib_recto(double dx, double dy) {
    return fmin(fabs(dx), fabs(dy)) <= BP_IB_RECTO * fmax(fabs(dx), fabs(dy));
}

/* ¿Tiene algún lado oblicuo una imagen con la matriz m? */
static bool bp_ib_oblicua(bp_mat m) {
    return !(bp_ib_recto(m.a, m.b) && bp_ib_recto(m.c, m.d));
}

/* ¿Está el punto (x, y) de la superficie dentro del trayecto de e? */
static bool bp_ib_en_recorte(const bp_rs_entrada *e, double x, double y) {
    int vueltas = 0;
    for (int k = 0; k < e->ruta.sub_len; k++) {
        const bp_pt *q = &e->ruta.pts[e->ruta.subs[k].start];
        const int n = BP_SUB_COUNT(&e->ruta.subs[k]);
        bp_pt a, b;
        if (n > 1) bp_mat_apply(e->ctm, q[n - 1].x, q[n - 1].y, &b.x, &b.y);
        for (int j = 0; j < n && n > 1; j++) {
            a = b;
            bp_mat_apply(e->ctm, q[j].x, q[j].y, &b.x, &b.y);
            if ((a.y <= y) == (b.y <= y)) continue;
            if (a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y) > x) vueltas += b.y > a.y ? 1 : -1;
        }
    }
    return e->even_odd ? (vueltas & 1) != 0 : vueltas != 0;
}

/* Cuánto se puede mover el lado i de p, hacia fuera o hacia dentro, sin llegar a otra parte del recorte e, como la celda de al lado de
 * una rejilla: la mitad del hueco, que la otra mitad es de lo que se pinte en ella. Los lados 1 y 3 se miran con las esquinas que
 * ganan al alargar los otros dos. */
static double bp_ib_hueco(const bp_rs_entrada *e, const bp_pt p[4], int i, bool hacia_dentro) {
    const bp_pt s = p[i], f = p[(i + 1) & 3], z = p[(i + 3) & 3];
    const double ux = f.x - s.x, uy = f.y - s.y, vx = z.x - s.x, vy = z.y - s.y, det = ux * vy - uy * vx;
    if (!(fabs(det) > 1e-9)) return BP_IB_ALARGA;
    const double alto = (hacia_dentro ? 1.0 : -1.0) * fabs(det) / hypot(ux, uy), pixel = hypot(vx, vy) / fabs(det);
    const double borde = fmin(((i & 1) ? BP_IB_JUNTOS - BP_IB_ALARGA : BP_IB_JUNTOS) * pixel, 0.5);
    double hueco = 2.0 * BP_IB_ALARGA;
    for (int k = 0; k < e->ruta.sub_len; k++) {
        const bp_pt *q = &e->ruta.pts[e->ruta.subs[k].start];
        const int n = BP_SUB_COUNT(&e->ruta.subs[k]);
        double t[2] = {0.0, 0.0}, d[2] = {0.0, 0.0}; /* a lo largo del lado, de 0 a 1, y desde él, en píxeles */
        for (int j = 0; j <= n && n > 1; j++) {
            bp_pt a;
            bp_mat_apply(e->ctm, q[j % n].x, q[j % n].y, &a.x, &a.y);
            t[0] = t[1];
            d[0] = d[1];
            t[1] = ((a.x - s.x) * vy - (a.y - s.y) * vx) / det;
            d[1] = alto * (ux * (a.y - s.y) - uy * (a.x - s.x)) / det;
            if (j == 0 || fmax(t[0], t[1]) < borde || fmin(t[0], t[1]) > 1.0 - borde) continue;
            const double dt = t[1] - t[0], paso = dt != 0.0 ? (d[1] - d[0]) / dt : 0.0;
            const double x = dt != 0.0 ? d[0] + paso * (fmin(fmax(t[0], borde), 1.0 - borde) - t[0]) : d[0];
            const double y = dt != 0.0 ? d[0] + paso * (fmin(fmax(t[1], borde), 1.0 - borde) - t[0]) : d[1];
            if (fmax(x, y) > BP_IB_JUNTOS) hueco = fmin(hueco, fmin(x, y) > BP_IB_JUNTOS ? fmin(x, y) : 0.0);
        }
    }
    return 0.5 * hueco;
}

/* Añade a c los lados de p que lleva el recorte e: los que lo dejan entero a un lado de su recta y los que son también, enteros, de su
 * trayecto. Lo que se ve está en todos los recortes, así que de lo que se puede mover cada lado vale lo que más. */
static void bp_ib_comunes(const bp_rs_entrada *e, const bp_pt p[4], bp_ib_lados *c) {
    if (e->ruta.pt_len + (bp_ko_con_forma() ? e->ruta.callados : 0) > BP_RS_LADOS) return;
    for (int i = 0; i < 4; i++) {
        const bp_pt s = p[i], f = p[(i + 1) & 3], z = p[(i + 3) & 3];
        const double dx = f.x - s.x, dy = f.y - s.y, largo = hypot(dx, dy);
        if (!(largo > 1e-6 && largo < BP_RS_LEJOS)) continue;
        const double alto = ((z.x - s.x) * -dy + (z.y - s.y) * dx) / largo, signo = alto < 0.0 ? -1.0 : 1.0;
        double hay = 0.0, menor = INFINITY, mayor = -INFINITY; /* lo que coincide y hasta dónde llega hacia la imagen */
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
                d[1] = signo * ((a.y - s.y) * dx - (a.x - s.x) * dy) / largo;
                menor = fmin(menor, d[1]);
                mayor = fmax(mayor, d[1]);
                d[1] = fabs(d[1]);
                if (d[0] < BP_IB_JUNTOS && d[1] < BP_IB_JUNTOS) hay += fmax(fmin(fmax(t[0], t[1]), largo) - fmax(fmin(t[0], t[1]), 0.0), 0.0);
            }
        }
        bool fuera = menor > -BP_IB_JUNTOS, dentro = !fuera && mayor < BP_IB_JUNTOS; /* fuera, también si no hay trayecto: no se ve nada */
        if (!fuera && !dentro && hay < largo - 2.0 * BP_IB_JUNTOS) continue;
        /* a cada lado, a un cuarto de píxel o, si la imagen es más fina, en su mitad */
        const double paso = signo * fmin(0.25, 0.5 * fabs(alto));
        int suyo = 0, otro = 0;
        for (int k = 1; k <= 3 && !fuera && !dentro; k++) {
            const double x = s.x + 0.25 * k * dx, y = s.y + 0.25 * k * dy, nx = -dy / largo * paso, ny = dx / largo * paso;
            const bool aqui = bp_ib_en_recorte(e, x + nx, y + ny), alli = bp_ib_en_recorte(e, x - nx, y - ny);
            suyo += aqui && !alli;
            otro += !aqui && alli;
        }
        fuera = fuera || suyo == 3;
        dentro = dentro || otro == 3;
        if (fuera) c->fuera |= 1u << i, c->alarga[i] = fmax(c->alarga[i], bp_ib_hueco(e, p, i, false));
        if (dentro) c->dentro |= 1u << i, c->encoge[i] = fmax(c->encoge[i], bp_ib_hueco(e, p, i, true));
    }
}

/* La /BBox de mem, si está girada, como un recorte más: también lleva su cobertura. Lo que devuelve se suelta con bp_path_free. */
static bool bp_ib_bbox(const bp_rs_memoria *mem, bp_rs_entrada *e) {
    if (!mem->bbox || (bp_ib_recto(mem->bbox_ctm.a, mem->bbox_ctm.b) && bp_ib_recto(mem->bbox_ctm.c, mem->bbox_ctm.d))) return false;
    memset(e, 0, sizeof(*e));
    e->ctm = mem->bbox_ctm;
    bp_path_init(&e->ruta);
    bp_path_rect(&e->ruta, mem->bbox[0], mem->bbox[1], mem->bbox[2] - mem->bbox[0], mem->bbox[3] - mem->bbox[1]);
    return true;
}

/* bp_ib_comunes con la /BBox del formulario de m. */
static void bp_ib_comunes_bbox(const bp_rs_marco *m, const bp_pt p[4], bp_ib_lados *lados) {
    bp_rs_entrada e;
    if (!bp_ib_bbox(m->mem, &e)) return;
    bp_ib_comunes(&e, p, lados);
    bp_path_free(&e.ruta);
}

/* 1: los recortes de f, el de quien pinta otra superficie, son rectángulos de ejes, o no hay; 2: no lo son, o no se sabe. */
static int bp_ib_fuera_recta(const bp_rs_marco *f) {
    if (!f) return 1;
    if (f->roto != BP_RS_SANO) return 2;
    for (int k = 0; k < f->n; k++) if (!bp_rs_de_ejes(&f->e[k].ruta, f->e[k].ctm)) return 2;
    return 1;
}

/* bp_ib_comunes con los recortes de quienes pintan el formulario en el que está. false si no se puede saber. */
static bool bp_ib_comunes_fuera(const bp_rs_marco *m, const bp_pt p[4], bp_ib_lados *lados) {
    bp_pt q[4];
    memcpy(q, p, sizeof(q));
    for (const bp_rs_marco *f = m->fuera; f; m = f, f = f->fuera) {
        const bool otra = f->surf->rgba != m->surf->rgba || f->surf->w != m->surf->w || f->surf->h != m->surf->h;
        if (otra) m->mem->fuera = bp_ib_fuera_recta(f);
        if (otra && !m->mem->en_sitio) return m->mem->fuera == 1; /* las coordenadas de fuera son otras */
        if (f->roto != BP_RS_SANO) return false;
        if (otra) {
            for (int i = 0; i < 4; i++) q[i].x += m->mem->x0, q[i].y += m->mem->y0;
        }
        for (int k = 0; k < f->n; k++) bp_ib_comunes(&f->e[k], q, lados);
        bp_ib_comunes_bbox(f, q, lados);
    }
    return true;
}

/* Los lados de p, en la superficie de m, que lleva ya un recorte de quienes pintan ese formulario o su /BBox, con cobertura: en otra
 * superficie, los girados la tendrán al ponerlo (mem->imagen); en la misma, solo los activos. Con propios, también los de m. */
static bp_ib_lados bp_ib_de_fuera(const bp_rs_marco *m, const bp_pt p[4], bool propios) {
    bp_ib_lados c = {0};
    bool otra = propios;
    bp_pt q[4];
    memcpy(q, p, sizeof(q));
    for (const bp_rs_marco *d = m, *f = propios ? m : m->fuera; f && f->roto == BP_RS_SANO; d = f, f = f->fuera) {
        if (f->surf->rgba != d->surf->rgba || f->surf->w != d->surf->w || f->surf->h != d->surf->h) {
            d->mem->fuera = bp_ib_fuera_recta(f);
            if (!d->mem->en_sitio) break; /* las coordenadas de fuera son otras */
            for (int i = 0; i < 4; i++) q[i].x += d->mem->x0, q[i].y += d->mem->y0;
            otra = true;
        }
        for (int k = 0; k < f->n; k++) {
            const bp_rs_entrada *e = &f->e[k];
            if ((e->activo && !e->fino) || (otra && !e->fino && f->surf->muestras <= 1.0f && (!e->duro || e->recto))) bp_ib_comunes(e, q, &c);
        }
        bp_ib_comunes_bbox(f, q, &c);
    }
    if (!propios) bp_ib_comunes_bbox(m, p, &c);
    return c;
}

/* Aparta hacia fuera esos lados del paralelogramo p: en u y v, los nuevos, en partes de sus dos direcciones. */
static bool bp_ib_apartar(const bp_pt p[4], bp_ib_lados l, double u[2], double v[2]) {
    const double a = p[1].x - p[0].x, b = p[1].y - p[0].y, c = p[3].x - p[0].x, d = p[3].y - p[0].y, area = fabs(a * d - b * c);
    u[0] = v[0] = 0.0;
    u[1] = v[1] = 1.0;
    if (!(area > 1e-9) || l.fuera == 0u) return false;
    const double mu = hypot(c, d) / area, mv = hypot(a, b) / area; /* un píxel */
    v[0] = -l.alarga[0] * mv; /* 0 en los que no */
    u[1] = 1.0 + l.alarga[1] * mu;
    v[1] = 1.0 + l.alarga[2] * mv;
    u[0] = -l.alarga[3] * mu;
    return true;
}

/* e, un rectángulo girado de m, va a llevar su cobertura. Por los lados que ya lleva otro de antes, o de quien pinta el formulario,
 * contaría dos veces. */
static void bp_ib_ensanchar(bp_rs_marco *m, bp_rs_entrada *e) {
    if ((!m->fuera && !m->mem->bbox && e == m->e) || bp_rs_de_ejes(&e->ruta, e->ctm)) return;
    bp_pt *const q = &e->ruta.pts[e->ruta.subs[0].start], p[4];
    const int n = BP_SUB_COUNT(&e->ruta.subs[0]);
    for (int i = 0; i < 4; i++) bp_mat_apply(e->ctm, q[i].x, q[i].y, &p[i].x, &p[i].y);
    double u[2], v[2];
    bp_ib_lados l = bp_ib_de_fuera(m, p, false);
    const bool de_fuera = l.fuera != 0u;
    for (const bp_rs_entrada *a = m->e; a < e; a++) if (!a->fino && (a->activo || !a->duro || a->recto)) bp_ib_comunes(a, p, &l);
    if (!bp_ib_apartar(p, l, u, v)) return;
    if (de_fuera) m->mem->imagen = true; /* que los de fuera la lleven */
    for (int i = 0; i < 4; i++) {
        const double du = i == 1 || i == 2 ? u[1] - 1.0 : u[0], dv = i >= 2 ? v[1] - 1.0 : v[0];
        q[i].x = p[i].x + du * (p[1].x - p[0].x) + dv * (p[3].x - p[0].x);
        q[i].y = p[i].y + du * (p[1].y - p[0].y) + dv * (p[3].y - p[0].y);
    }
    if (n > 4) q[4] = q[0];
    e->ctm = bp_mat_identity();
    int caja[4];
    if (bp_rs_encajar(&e->ruta, e->ctm, m->surf->w, m->surf->h, caja)) memcpy(e->caja, caja, sizeof(caja));
}

/* Lo mismo con caja, la /BBox del formulario de t, que gs va a poner en surf. */
static void bp_ib_ensanchar_bbox(const bp_gstate *gs, const bp_rs_memoria *t, const bp_surface *surf, double caja[4]) {
    const bp_rs_marco *m = bp_rs_tls;
    if (!m || m->surf->rgba != surf->rgba || surf->muestras > 1.0f || bp_rs_nivel(m, gs) < 0) return;
    if (bp_ib_recto(t->bbox_ctm.a, t->bbox_ctm.b) && bp_ib_recto(t->bbox_ctm.c, t->bbox_ctm.d)) return;
    bp_pt p[4];
    for (int i = 0; i < 4; i++) {
        bp_mat_apply(t->bbox_ctm, caja[i == 1 || i == 2 ? 2 : 0], caja[i >= 2 ? 3 : 1], &p[i].x, &p[i].y);
        p[i].x += t->x0;
        p[i].y += t->y0;
    }
    double u[2], v[2];
    if (!bp_ib_apartar(p, bp_ib_de_fuera(m, p, true), u, v)) return;
    const double x = caja[0], y = caja[1], ancho = caja[2] - x, alto = caja[3] - y;
    caja[0] = x + u[0] * ancho;
    caja[1] = y + v[0] * alto;
    caja[2] = x + u[1] * ancho;
    caja[3] = y + v[1] * alto;
}

/* Cuánto hay que mover un lado recto, el que va de m aplicada a (x, y) en la dirección (dx, dy), para que caiga entre dos filas o
 * columnas, donde lo dejan los centros de los píxeles; en la medida de (ox, oy), la dirección en la que se mueve. */
static double bp_ib_ajuste(bp_mat m, double x, double y, double dx, double dy, double ox, double oy) {
    double px, py;
    bp_mat_apply(m, x, y, &px, &py);
    return fabs(dx) >= fabs(dy) ? (round(py + 0.5 * dy) - (py + 0.5 * dy)) / oy : (round(px + 0.5 * dx) - (px + 0.5 * dx)) / ox;
}

/* En u y v, entre dónde y dónde va una imagen con la matriz m, de área no nula: de 0 a 1, con sus lados rectos ajustados a la rejilla. */
static void bp_ib_ajustar(bp_mat m, double u[2], double v[2]) {
    u[0] = v[0] = 0.0;
    u[1] = v[1] = 1.0;
    if (bp_ib_recto(m.a, m.b)) {
        const double q[2] = {bp_ib_ajuste(m, 0.0, 0.0, m.a, m.b, m.c, m.d), 1.0 + bp_ib_ajuste(m, 0.0, 1.0, m.a, m.b, m.c, m.d)};
        if (q[1] > q[0] + 1e-6) memcpy(v, q, sizeof(q)); /* si no, es tan fina que por centros no se vería */
    }
    if (bp_ib_recto(m.c, m.d)) {
        const double q[2] = {bp_ib_ajuste(m, 0.0, 0.0, m.c, m.d, m.a, m.b), 1.0 + bp_ib_ajuste(m, 1.0, 0.0, m.c, m.d, m.a, m.b)};
        if (q[1] > q[0] + 1e-6) memcpy(u, q, sizeof(q));
    }
}

/* En caja, los píxeles de una superficie de w x h en los que puede pintar una imagen con la matriz m. En una sesgada no basta la caja de su
 * cuadrado: con sus lados rectos ajustados, los otros dos siguen en su recta, y si está casi aplastada llegan mucho más lejos. Por un lado
 * que lleva su recorte se ve hasta él, que puede estar a BP_IB_JUNTOS. */
static void bp_ib_caja(bp_mat m, int w, int h, int caja[4]) {
    const double area = fabs(m.a * m.d - m.b * m.c);
    double u[2] = {0.0, 1.0}, v[2] = {0.0, 1.0};
    if (bp_ib_oblicua(m) && area > 1e-9) {
        const double mu = BP_IB_JUNTOS * hypot(m.c, m.d) / area, mv = BP_IB_JUNTOS * hypot(m.a, m.b) / area;
        bp_ib_ajustar(m, u, v);
        u[0] = fmin(u[0], 0.0) - mu;
        v[0] = fmin(v[0], 0.0) - mv;
        u[1] = fmax(u[1], 1.0) + mu;
        v[1] = fmax(v[1], 1.0) + mv;
    }
    bp_path cuadro;
    bp_path_init(&cuadro);
    bp_path_rect(&cuadro, u[0], v[0], u[1] - u[0], v[1] - v[0]);
    bp_caja_ruta(&cuadro, m, w, h, caja);
    bp_path_free(&cuadro);
}

/* Prepara el borde de la imagen xobj, que gs va a pintar en surf. false: por centros. Si da true, tras pintarla, bp_rs_patron_acabar. */
static bool bp_ib_empezar(bp_doc *doc, bp_arena *arena, const bp_gstate *gs, const bp_val *xobj, bp_surface *surf, bp_ib_borde *b) {
    bp_rs_marco *m = bp_rs_tls;
    const bp_mat t = gs->ctm;
    const bool u_recta = bp_ib_recto(t.a, t.b), v_recta = bp_ib_recto(t.c, t.d);
    b->dentro = NULL;
    if (!m || m->surf != surf || m->en_patron || bp_rs_sin_imagenes || !surf->rgba || surf->muestras > 1.0f || (u_recta && v_recta) ||
        (gs->clip_mask && m->roto != BP_RS_SANO) || bp_rs_nivel(m, gs) < 0) return false;
    const double lado_u = hypot(t.a, t.b), lado_v = hypot(t.c, t.d), area = fabs(t.a * t.d - t.b * t.c);
    if (!(area > 1e-9)) return false;
    bp_pt p[4];
    bp_ib_esquinas(t, p);
    bp_ib_lados l = {0};
    if (!bp_ib_comunes_fuera(m, p, &l) || bp_imagen_a_trozos(doc, arena, xobj)) return false;
    for (int k = 0; k < m->n; k++) bp_ib_comunes(&m->e[k], p, &l);
    bp_ib_comunes_bbox(m, p, &l);
    bp_rs_ante_sombreado(gs); /* los recortes girados llevan también su cobertura */
    m->mem->imagen = true;

    /* Los lados v = 0 y v = 1 son el 0 y el 2; los u = 0 y u = 1, el 3 y el 1. Si dos recortes piden lo contrario, manda el que la
     * deja al otro lado. */
    const double mu = lado_v / area, mv = lado_u / area; /* un píxel */
    double u[2], v[2];
    bp_ib_ajustar(t, u, v);
    const unsigned comunes = l.fuera | l.dentro;
    if (comunes & 8u) u[0] = l.dentro & 8u ? l.encoge[3] * mu : -l.alarga[3] * mu;
    if (comunes & 2u) u[1] = 1.0 + (l.dentro & 2u ? -l.encoge[1] : l.alarga[1]) * mu;
    if (comunes & 1u) v[0] = l.dentro & 1u ? l.encoge[0] * mv : -l.alarga[0] * mv;
    if (comunes & 4u) v[1] = 1.0 + (l.dentro & 4u ? -l.encoge[2] : l.alarga[2]) * mv;
    memset(b->caja, 0, sizeof(b->caja));
    if (!m->mem->dentro) m->mem->dentro = (uint8_t *)malloc((size_t)surf->w * (size_t)surf->h);
    if (!m->mem->dentro) {
        bp_pintura_dudosa(); /* con el borde duro */
        return false;
    }
    b->dentro = m->mem->dentro;
    if (!(u[0] < u[1] && v[0] < v[1])) return b->vacio = true; /* del otro lado de su recorte: no se ve nada */
    bp_path cuadro;
    bp_path_init(&cuadro);
    bp_path_rect(&cuadro, u[0], v[0], u[1] - u[0], v[1] - v[0]);
    bp_caja_ruta(&cuadro, t, surf->w, surf->h, b->caja);
    if (gs->clip_mask && gs->clip_caja_de == gs->clip_mask) {
        for (int i = 0; i < 2; i++) {
            if (b->caja[i] < gs->clip_caja[i]) b->caja[i] = gs->clip_caja[i];
            if (b->caja[i + 2] > gs->clip_caja[i + 2]) b->caja[i + 2] = gs->clip_caja[i + 2];
        }
    }
    const bool nada = b->caja[0] >= b->caja[2] || b->caja[1] >= b->caja[3];
    for (int y = b->caja[1]; !nada && y < b->caja[3]; y++) {
        const size_t i = (size_t)y * (size_t)surf->w + (size_t)b->caja[0], n = (size_t)(b->caja[2] - b->caja[0]);
        if (gs->clip_mask) memcpy(m->mem->dentro + i, gs->clip_mask + i, n);
        else memset(m->mem->dentro + i, 255, n);
    }
    if (nada) b->vacio = true;
    else if (!bp_rs_patron_en(&cuadro, t, false, false, m->mem->dentro, surf, b->caja)) b->dentro = NULL;
    bp_path_free(&cuadro);
    return b->dentro != NULL;
}
