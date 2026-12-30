/* SPDX-License-Identifier: AGPL-3.0-only */
/* C1 (Kripta Studios, 2026-12-24): pisos en el tiempo para las series de recortes parecidos. Solo se incluye desde
 * kripta_recortes_lote_franjas.inc.
 *
 * Una serie larga de recortes que cambian poco de uno a otro casi nunca toca lo vivo de una franja, y aun así cada uno se
 * mira en cada franja. Como en una skip list (Pugh, 1990) o en los resúmenes por bloques de una base de datos (Moerkotte,
 * 1998), las operaciones de la tanda se agrupan en bloques seguidos de 8, 32 y 128 y, si una sola prueba dice que ningún
 * recorte del bloque cambia la franja, se salta entero; si no, se baja un piso, y en el último se va de una en una.
 *
 * Un bloque sirve si solo tiene recortes de un contorno, con el mismo número de vértices y la misma regla, y rellenos de la
 * página entera. De cada vértice se guarda la caja que lo contiene en todos los recortes del bloque. El contorno medio C une
 * los centros de esas cajas, y (dx, dy) es la mayor semicaja.
 *
 * Por qué no cambia ningún píxel. Sea R un recorte del bloque. Al llevar cada vértice de C en línea recta hasta el suyo de
 * R, cada punto de una arista es una media de sus dos vértices y tampoco se aparta más de (dx, dy) del que era en C. Un
 * punto que está fuera de las aristas de C engordadas en ese rectángulo no lo cruza el contorno en ningún momento, así que
 * tiene las mismas vueltas en C y en R. Si todo lo vivo de la franja está fuera de las aristas engordadas y C lo deja
 * dentro, cada R lo deja dentro. Las aristas con las que recorta C1 no son exactamente las de R: van en float. El
 * engorde lleva además C1_PISO_M, por encima de lo que se apartan (c1_piso_cerrar), y los bloques con algún vértice en que el
 * redondeo pueda cambiar las vueltas no se usan (c1_vaiven_recorte). Entonces los huecos de R caen fuera de lo vivo o en
 * huecos que ya había, y ni c1_franja_varios ni c1_franja_recorte tocan la fila: tampoco la cierran en binario por falta de
 * sitio, porque con C1_PISO_VERT vértices R no tiene más huecos de los que caben. */

enum { C1_PISO_BLOQUE = 128, C1_PISOS_BLOQUE = 16 + 4 + 1, C1_PISO_VERT = 64 };
_Static_assert(C1_PISO_VERT / 2 <= C1_HUECOS_RECORTE, "los huecos de un recorte de un bloque caben en c1_quita");

/* Un bloque de operaciones que se puede saltar de una vez. La arista i de C va del vértice i al i + 1. */
struct c1_piso {
    float dx, dy;  /* engorde de las aristas */
    int n;         /* vértices */
    int pagina;    /* su último relleno de la página (-1: ninguno) */
    bool eo;
    float x[C1_PISO_VERT + 4], y[C1_PISO_VERT + 4];
    float s[C1_PISO_VERT + 4]; /* dx/dy de la arista (0 si es casi horizontal) */
    float t[C1_PISO_VERT + 4]; /* lo que se aparta de su recta en x el engorde (enorme si es casi horizontal) */
};

/* Las cajas de los vértices de unos recortes. */
typedef struct c1_vaiven {
    int recortes, n, pagina;
    bool eo;
    double mayor; /* la mayor coordenada */
    double pend;  /* la mayor |dx/dy| de las aristas que pueden cortar alguna subfila */
    double x0[C1_PISO_VERT], x1[C1_PISO_VERT], y0[C1_PISO_VERT], y1[C1_PISO_VERT];
} c1_vaiven;

/* Añade el recorte o a g. false si no puede ir en un bloque con los que ya hay. */
static bool c1_vaiven_recorte(c1_vaiven *g, const c1_tanda *t, const c1_op *o) {
    if (o->circulo || o->nsubs != 1 || o->varios) return false;
    bp_path p;
    c1_ruta_de(t, o, &p);
    const int n = BP_SUB_COUNT(&p.subs[0]);
    if (n < 3 || n > C1_PISO_VERT || (g->recortes > 0 && (n != g->n || o->eo != g->eo))) return false;
    const bp_pt *v = p.pts + p.subs[0].start;
    const bp_mat m = o->ctm;
    double xa = BP_AFIN(m.a, v[n - 1].x, m.c, v[n - 1].y, m.e), ya = BP_AFIN(m.b, v[n - 1].x, m.d, v[n - 1].y, m.f);
    for (int i = 0; i < n; i++) {
        const double x = BP_AFIN(m.a, v[i].x, m.c, v[i].y, m.e), y = BP_AFIN(m.b, v[i].x, m.d, v[i].y, m.f);
        if (!(fabs(x) <= 1e6 && fabs(y) <= 1e6)) return false;
        g->mayor = c1_maxd(g->mayor, c1_maxd(fabs(x), fabs(y)));
        /* build_clipped_edges_band cuenta con y en double las aristas a la izquierda de la página y en float las demás: si un
         * vértice de ahí cae a un redondeo de una subfila, una arista puede contarla y la que sigue no. */
        if (x < 1.0) {
            const double s = 4.0 * y - 0.5;
            if (fabs(s - rint(s)) <= 5e-7 * fabs(y) + 1e-7) return false;
        }
        /* Una arista que corta alguna subfila: el float de sus y la aparta en x en proporción a su pendiente. Las de menos de
         * 1e-12 px de alto no se hacen, y las vecinas pueden no casar. 1e-8: lo que cambie la y según cómo se redondee. */
        const double lo = c1_mind(y, ya), hi = c1_maxd(y, ya), alto = hi - lo, ancho = fabs(x - xa);
        if (arista_subfila((float)(lo - 1e-8)) != arista_subfila((float)(hi + 1e-8))) {
            if (alto < 1e-7) return false;
            if (ancho > g->pend * alto) g->pend = ancho / alto;
        }
        xa = x;
        ya = y;
        if (g->recortes == 0) {
            g->x0[i] = g->x1[i] = x;
            g->y0[i] = g->y1[i] = y;
        } else {
            g->x0[i] = c1_mind(g->x0[i], x);
            g->x1[i] = c1_maxd(g->x1[i], x);
            g->y0[i] = c1_mind(g->y0[i], y);
            g->y1[i] = c1_maxd(g->y1[i], y);
        }
    }
    g->n = n;
    g->eo = o->eo;
    g->recortes++;
    return true;
}

/* Añade a g los de b, que van detrás. false si no pueden ir juntos. */
static bool c1_vaiven_unir(c1_vaiven *g, const c1_vaiven *b) {
    if (g->recortes == 0) {
        *g = *b;
        return true;
    }
    if (b->n != g->n || b->eo != g->eo) return false;
    for (int i = 0; i < g->n; i++) {
        g->x0[i] = c1_mind(g->x0[i], b->x0[i]);
        g->x1[i] = c1_maxd(g->x1[i], b->x1[i]);
        g->y0[i] = c1_mind(g->y0[i], b->y0[i]);
        g->y1[i] = c1_maxd(g->y1[i], b->y1[i]);
    }
    g->mayor = c1_maxd(g->mayor, b->mayor);
    g->pend = c1_maxd(g->pend, b->pend);
    if (b->pagina >= 0) g->pagina = b->pagina;
    g->recortes += b->recortes;
    return true;
}

/* El bloque de g en q. false si los recortes se parecen tan poco que la prueba no pasaría casi nunca. */
#define C1_PISO_M 0.01
static bool c1_piso_cerrar(const bp_c1_lote *l, const c1_vaiven *g, struct c1_piso *q) {
    const int n = g->n;
    double dx = 0.0, dy = 0.0, x0 = DBL_MAX, x1 = -DBL_MAX, y0 = DBL_MAX, y1 = -DBL_MAX;
    for (int i = 0; i < n; i++) {
        dx = c1_maxd(dx, g->x1[i] - g->x0[i]);
        dy = c1_maxd(dy, g->y1[i] - g->y0[i]);
        x0 = c1_mind(x0, g->x0[i]);
        x1 = c1_maxd(x1, g->x1[i]);
        y0 = c1_mind(y0, g->y0[i]);
        y1 = c1_maxd(y1, g->y1[i]);
    }
    if (dx > 0.25 * (x1 - x0) || dy > 0.25 * (y1 - y0)) return false;
    /* x0, dx_dy y la y de los extremos de una arista van en float, con un error relativo de 6e-8: su x en una subfila se aparta
     * de la de R en menos de 6e-8 (2 mayor + 2 h pend), y los centros y las cuentas de c1_piso_igual, también en float, en
     * unas pocas veces 6e-8 (mayor + w + h), en x o en y. */
    const double m = C1_PISO_M + 1e-6 * (g->mayor + (double)l->w + (double)l->h) + 2e-7 * (double)l->h * g->pend;
    if (!(m < 4.0)) return false;
    q->dx = (float)(0.5 * dx + m);
    q->dy = (float)(0.5 * dy + m);
    q->n = n;
    q->eo = g->eo;
    q->pagina = g->pagina;
    for (int i = 0; i < n; i++) {
        q->x[i] = (float)(0.5 * (g->x0[i] + g->x1[i]));
        q->y[i] = (float)(0.5 * (g->y0[i] + g->y1[i]));
    }
    q->x[n] = q->x[0];
    q->y[n] = q->y[0];
    for (int i = 0; i < n; i++) {
        const float ax = q->x[i + 1] - q->x[i], ay = q->y[i + 1] - q->y[i];
        const bool recta = fabsf(ax) < 1e4f * fabsf(ay);
        q->s[i] = recta ? ax / ay : 0.0f;
        q->t[i] = recta ? fabsf(q->s[i]) * q->dy + q->dx : 1e30f;
    }
    for (int i = n; i < ((n + 3) & ~3); i++) { /* relleno de la última cuarteta: aristas que no están en ninguna franja */
        q->x[i + 1] = q->x[n];
        q->y[i + 1] = q->y[n];
    }
    return true;
}

/* ¿Es la operación k de la tanda t un relleno que cubre la página (C1_BR_PAGINA)? Con las cuentas de c1_tarea_aristas, que
 * puede no haber pasado aún por ella. */
static bool c1_piso_pagina(const bp_c1_lote *l, const c1_tanda *t, const c1_op *o) {
    if (o->tipo == C1_RECTS) {
        return o->nrect <= 4 && c1_rects_cubren(l, o, (const float *)(t->arena + o->o_rect), 0, l->h, 0, l->w, false);
    }
    if (o->nsubs != 1 || o->varios) return false;
    bp_path p;
    c1_ruta_de(t, o, &p);
    return c1_ruta_pagina(l, o, &p);
}

/* Sitio para los pisos de la tanda t. Sin memoria, o con menos operaciones de las de un bloque, va sin ellos. */
static void c1_pisos_sitio(c1_tanda *t) {
    const int nb = t->nops >= 8 ? (t->nops + C1_PISO_BLOQUE - 1) / C1_PISO_BLOQUE : 0;
    if (nb <= t->cap_pisos) return;
    free(t->pisos);
    t->pisos = (struct c1_piso *)malloc((size_t)nb * C1_PISOS_BLOQUE * sizeof *t->pisos);
    t->cap_pisos = t->pisos ? nb : 0;
}

/* Fase A: los pisos de las operaciones [k, k + C1_PISO_BLOQUE) de la tanda t. br->piso de la primera de cada bloque dice en
 * qué pisos sirve (bit 0: 8 operaciones; 1: 32; 2: 128). */
static void c1_pisos_hacer(const bp_c1_lote *l, c1_tanda *t, int k) {
    const int fin = t->nops - k < C1_PISO_BLOQUE ? t->nops : k + C1_PISO_BLOQUE;
    for (int i = k; i < fin; i += 8) t->br[i].piso = 0;
    if (fin > t->cap_pisos * C1_PISO_BLOQUE) return;
    struct c1_piso *P = t->pisos + (size_t)(k / C1_PISO_BLOQUE) * C1_PISOS_BLOQUE;
    c1_vaiven g[3];
    bool vale[3] = {true, true, true};
    for (int j = 0; k + 8 * j + 8 <= fin; j++) {
        const int a = k + 8 * j;
        if (j % 4 == 0) {
            g[1].recortes = 0;
            vale[1] = true;
        }
        if (j == 0) g[2].recortes = 0;
        c1_vaiven *b = &g[0];
        b->recortes = 0;
        b->pagina = -1;
        b->mayor = b->pend = 0.0;
        int rec = 0;
        for (int i = a; i < a + 8; i++) rec += t->ops[i].tipo == C1_RECORTE;
        bool ok = rec >= 2;
        for (int i = a; i < a + 8 && ok; i++) {
            const c1_op *o = &t->ops[i];
            if (o->tipo == C1_RECORTE) {
                ok = c1_vaiven_recorte(b, t, o);
            } else {
                ok = c1_piso_pagina(l, t, o);
                b->pagina = i;
            }
        }
        if (ok && c1_piso_cerrar(l, b, &P[j])) t->br[a].piso |= 1;
        vale[1] = vale[1] && ok && c1_vaiven_unir(&g[1], b);
        if (j % 4 != 3) continue;
        if (vale[1] && c1_piso_cerrar(l, &g[1], &P[16 + j / 4])) t->br[a - 24].piso |= 2;
        vale[2] = vale[2] && vale[1] && c1_vaiven_unir(&g[2], &g[1]);
        if (j == 15 && vale[2] && c1_piso_cerrar(l, &g[2], &P[20])) t->br[k].piso |= 4;
    }
}

static inline c1_v4 c1_v4_mayor(c1_v4 a, c1_v4 b) { return c1_v4_sel(a > b, a, b); }
static inline c1_v4 c1_v4_menor(c1_v4 a, c1_v4 b) { return c1_v4_sel(a < b, a, b); }
static inline c1_m4 c1_m4_todo(int x) { return (c1_m4){x, x, x, x}; }

/* ¿Deja igual cada recorte del bloque q las filas [lo, hi) de la franja, con lo vivo en la caja viva (c1_caja_viva)?
 * Cada arista engordada que pasa por una subfila viva tiene que quedar entera a un lado de su parte viva o dentro de uno de
 * sus huecos, y las vueltas que da C a cada tramo vivo, que son las de las aristas que cortan la subfila a su izquierda, tienen
 * que dejarlo dentro: las de cada hueco suman 0, así que todos los tramos tienen las del primero. */
static bool c1_piso_igual(const bp_c1_lote *l, const struct c1_piso *q, int lo, int hi, const float viva[4]) {
    const c1_v4 off = {0.125f, 0.375f, 0.625f, 0.875f};
    const float dx = q->dx, dy = q->dy;
    const c1_v4 arriba = c1_v4_todo(viva[2] - dy), abajo = c1_v4_todo(viva[3] + dy), der = c1_v4_todo(viva[1] + dx);
    const float medio = 0.5f * (viva[2] + viva[3]), semi = 0.5f * (viva[3] - viva[2]);
    c1_m4 vuelta[KRIPTA_C1_FILAS], vh[KRIPTA_C1_FILAS][C1_HUECOS];
    int comun = 0;        /* vueltas de las aristas a la izquierda de la caja que cortan todas las subfilas */
    bool varias = false;  /* hay más, por subfilas, en vuelta */
    uint32_t con = 0;     /* filas con aristas en sus huecos (vh) */
    for (int c = 0; c < q->n; c += 4) {
        /* De cuatro en cuatro: las que pasan por las filas de la franja y no quedan a la derecha de lo vivo. */
        const c1_v4 xa4 = c1_v4_de(&q->x[c]), xb4 = c1_v4_de(&q->x[c + 1]), ya4 = c1_v4_de(&q->y[c]), yb4 = c1_v4_de(&q->y[c + 1]);
        const c1_m4 pasa = ((ya4 >= arriba) | (yb4 >= arriba)) & ((ya4 <= abajo) | (yb4 <= abajo)) & ((xa4 < der) | (xb4 < der));
        if (!c1_m4_alguno(pasa)) continue;
        for (int j = 0; j < 4 && c + j < q->n; j++) {
            if (!pasa[j]) continue;
            const int i = c + j;
            const float x0 = q->x[i], x1 = q->x[i + 1], y0 = q->y[i], y1 = q->y[i + 1], s = q->s[i], t = q->t[i];
            const float ymin = c1_minf(y0, y1), ymax = c1_maxf(y0, y1), xa = c1_minf(x0, x1) - dx, xb = c1_maxf(x0, x1) + dx;
            const int dir = y0 < y1 ? 1 : -1;
            const float xm = x0 + (medio - y0) * s, ancho = fabsf(s) * semi + t;
            if (c1_maxf(xa, xm - ancho) >= viva[1]) continue;
            const bool izq = c1_minf(xb, xm + ancho) <= viva[0];
            if (izq && ymin <= viva[2] && ymax > viva[3]) {
                comun += dir;
                continue;
            }
            if (!varias) {
                memset(vuelta, 0, (size_t)(hi - lo) * sizeof vuelta[0]);
                varias = true;
            }
            const float fa = floorf(ymin - dy), fb = ceilf(ymax + dy);
            const int ra = fa > (float)lo ? (int)fa : lo, rb = fb < (float)hi ? (int)fb : hi;
            const c1_v4 cy = c1_v4_todo(y0), cs = c1_v4_todo(s), ct = c1_v4_todo(t), cx = c1_v4_todo(x0);
            const c1_v4 ca = c1_v4_todo(xa), cb = c1_v4_todo(xb), c0 = c1_v4_todo(ymin), c1 = c1_v4_todo(ymax);
            const c1_v4 e0 = c1_v4_todo(ymin - dy), e1 = c1_v4_todo(ymax + dy);
            const c1_m4 cdir = c1_m4_todo(dir);
            for (int y = ra; y < rb; y++) {
                const c1_fila *f = &l->F[y];
                if (f->lx0 >= f->lx1) continue;
                const c1_v4 ys = (float)y + off;
                const c1_m4 corta = (ys >= c0) & (ys < c1) & cdir;
                if (izq) {
                    vuelta[y - lo] += corta;
                    continue;
                }
                const c1_v4 xs = cx + (ys - cy) * cs, p = c1_v4_mayor(ca, xs - ct), z = c1_v4_menor(cb, xs + ct);
                const c1_m4 a_izq = z <= c1_v4_de(f->xl);
                c1_m4 toca = ~(a_izq | (p >= c1_v4_de(f->xr)) | (ys < e0) | (ys > e1));
                vuelta[y - lo] += corta & a_izq;
                if (!c1_m4_alguno(toca)) continue;
                if (f->nv == 0) return false;
                const struct c1_vacio *V = c1_vacios(l, y);
                c1_m4 *h = vh[y - lo];
                if (!(con >> (y - lo) & 1u)) {
                    memset(h, 0, (size_t)f->nv * sizeof *h);
                    con |= 1u << (y - lo);
                }
                for (int k = 0; k < f->nv; k++) {
                    const c1_m4 en = toca & (V[k].a <= p) & (V[k].b >= z);
                    h[k] += en & corta;
                    toca &= ~en;
                }
                if (c1_m4_alguno(toca)) return false;
            }
        }
    }
    if (!varias) return c1_dentro(q->eo, comun);
    const c1_m4 cero = c1_m4_todo(0), uno = c1_m4_todo(1), base = c1_m4_todo(comun);
    for (int y = lo; y < hi; y++) {
        const c1_fila *f = &l->F[y];
        if (f->lx0 >= f->lx1) continue;
        const c1_m4 v = vuelta[y - lo] + base;
        const c1_m4 dentro = q->eo ? (v & uno) != cero : v != cero;
        if (!c1_m4_todos(dentro | (c1_v4_de(f->xl) >= c1_v4_de(f->xr)))) return false;
        if (!(con >> (y - lo) & 1u)) continue;
        for (int k = 0; k < f->nv; k++) {
            if (c1_m4_alguno(vh[y - lo][k] != cero)) return false;
        }
    }
    return true;
}

/* Las operaciones desde k, la primera de algún bloque, que se saltan de una vez en las filas [lo, hi) de la franja: las del
 * mayor bloque que no la cambia (0: ninguno). Los rellenos de la página del bloque solo quedan pendientes si la franja es
 * uniforme; *pagina pasa a ser el último. Sin integrar en c1_tarea_franja, como c1_franja_varios. */
static __attribute__((noinline)) int c1_pisos_saltar(const bp_c1_lote *l, int k, int lo, int hi, const float viva[4],
                                                     bool uni, int *pagina) {
    const struct c1_piso *P = l->x.pisos + (size_t)(k / C1_PISO_BLOQUE) * C1_PISOS_BLOQUE;
    const int en = k % C1_PISO_BLOQUE, cual[3] = {en / 8, 16 + en / 32, 20};
    for (int n = 2; n >= 0; n--) {
        if (!(l->x.br[k].piso >> n & 1)) continue;
        const struct c1_piso *q = &P[cual[n]];
        const int ops = 8 << (2 * n);
        if (k + ops > l->xk1 || (q->pagina >= 0 && !uni) || !c1_piso_igual(l, q, lo, hi, viva)) continue;
        if (q->pagina >= 0) *pagina = q->pagina;
        return ops;
    }
    return 0;
}

/* Cuándo merece la pena la prueba en una franja. Si nunca pasa cuesta más que lo que ahorra: con polígonos convexos que
 * contienen lo vivo, que ya se saltan con la cuenta de la elipse, un 50 % más de instrucciones. Por eso no se prueba si el
 * primer recorte del bloque se salta así, y tras C1_PISO_FALLOS fallos seguidos se deja pasar un bloque de 8, luego 2, 4... */
enum { C1_PISO_FALLOS = 6, C1_PISO_ESPERA = 5 };
typedef struct c1_ritmo { int fallos, espera; } c1_ritmo;

static inline bool c1_pisos_conviene(c1_ritmo *r, const c1_breve *br, const float viva[4]) {
    if (r->espera > 0) {
        r->espera--;
        return false;
    }
    const c1_breve *b = br->clase == C1_BR_PAGINA ? br + 1 : br; /* un bloque tiene al menos dos recortes */
    return !(b->clase == C1_BR_DENTRO && c1_breve_contiene(b, viva));
}

static inline void c1_pisos_apuntar(c1_ritmo *r, bool pasa) {
    r->fallos = pasa ? 0 : r->fallos + 1;
    const int n = r->fallos - C1_PISO_FALLOS;
    if (n >= 0) r->espera = 1 << (n < C1_PISO_ESPERA ? n : C1_PISO_ESPERA);
}
