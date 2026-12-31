/* SPDX-License-Identifier: AGPL-3.0-only */
/* Piezas subpíxel en la ruta pbin (Kripta Studios, 2026-12-23). src/contenido/bp_render.c lo incluye solo con KRIPTA_PUNTOS, detrás de
 * kripta_puntos_paralelo.inc, del que usa los números sencillos.
 *
 * Detrás de un trayecto corto recién pintado (`x y m x y l S`, `x y w h re f`, `m l l l h f`...) suelen venir más escritos
 * igual, y el dibujo de millones de ellos no puede costar una orden por operador. Los que leen el contenido los leen
 * seguidos (bp_pbin_leer_piezas) y juntan los que tienen la misma forma, vértice a vértice, en una orden BP_PBIN_PIEZAS:
 * una cabecera con el trayecto y dónde empieza cada uno. Qué es una pieza de verdad depende del estado gráfico y lo decide
 * la repetición (bp_pbin_piezas): lo que no va a la racha se vuelve a montar operador a operador, con los mismos números. */

enum { BP_PBIN_PIEZA_LARGO = 256, BP_PBIN_PIEZA_NUMS = 2 * BP_PIEZA_VERT };

/* El trayecto de una orden BP_PBIN_PIEZAS, en sus primeros números (arg_off); detrás, los str_off primeros vértices. */
typedef struct bp_piezas_cab {
    uint32_t op;         /* el que lo pinta */
    uint8_t n, mx, my;   /* vértices; cifras decimales de sus x y de sus y */
    uint8_t escrito;     /* 0, abierto; 1, acaba en h; 2, es un re */
    uint32_t hechos;     /* 1: sus tramos ya se han calculado (ao_adelantar) */
    uint32_t n_tramos;
    uint64_t tramos;     /* en pz_tramos */
    double v[2 * BP_PIEZA_VERT]; /* lo que dista cada vértice del primero, en 10^-mx y 10^-my; con re, anchura y altura */
} bp_piezas_cab;
#define BP_PIEZAS_CAB (sizeof(bp_piezas_cab) / sizeof(double))
_Static_assert(sizeof(bp_piezas_cab) % sizeof(double) == 0, "la cabecera va entre los números");

/* Un trayecto leído: dónde está cada número, qué es y cómo se escribe. */
typedef struct bp_pieza_vista {
    const uint8_t *p;
    size_t largo; /* con los blancos que le siguen; 0: ninguno */
    int nn;
    size_t en[BP_PBIN_PIEZA_NUMS];
    bp_num_forma f[BP_PBIN_PIEZA_NUMS];
    uint8_t eje[BP_PBIN_PIEZA_NUMS];       /* 0, una x; 1, una y; 2, una medida */
    int64_t mas[BP_PBIN_PIEZA_NUMS];       /* lo que se suma al primero de su eje */
    /* Lo que ha de estar escrito igual si solo cambian las x (0), solo las y (1) o las dos (2). */
    struct bp_pieza_texto {
        int n;
        uint16_t de[BP_PBIN_PIEZA_NUMS + 1], lon[BP_PBIN_PIEZA_NUMS + 1];
    } texto[3];
    int cambia; /* cuál acertó la última vez */
    int64_t o[2]; /* el primer vértice */
    bp_piezas_cab cab;
} bp_pieza_vista;

static const int64_t bp_e10[8] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000};

/* El número de cifras c y forma f, en unidades de 10^-m (m >= f->nd). */
static inline int64_t bp_num_escala(const bp_num_cifras *c, const bp_num_forma *f, int m) {
    int64_t v = (int64_t)bp_num_natural(c->ent) * bp_e10[m];
    if (f->nd != 0) v += (int64_t)bp_num_natural(c->dec) * bp_e10[m - (int)f->nd];
    return c->neg ? -v : v;
}

static inline double bp_pieza_coord(int64_t v, int m) {
    return m == 0 ? (double)v : (double)v / (double)bp_e10[m]; /* las dos exactas: el más cercano, como al leerlo */
}

/* Lee en t el trayecto que empieza en p, de números sencillos y con blancos entre todo; false si no es de los de una pieza
 * o no acaba antes de fin. */
__attribute__((noinline))
static bool bp_pbin_leer_pieza(const uint8_t *p, const uint8_t *fin, bp_pieza_vista *t) {
    bp_num_cifras c[BP_PBIN_PIEZA_NUMS];
    const uint8_t *q = p;
    int nn = 0, nv = 0, pend = 0;
    bool cerrado = false, re = false;
    uint32_t op = 0;
    t->largo = 0;
    while (op == 0) {
        if (q >= fin || q - p > BP_PBIN_PIEZA_LARGO) return false;
        if (bp_cc[*q] & BP_CC_NUM0) {
            if (nn == BP_PBIN_PIEZA_NUMS || pend == 4 || !bp_num_forma_de(q, &t->f[nn]) ||
                !bp_num_leer(q, &t->f[nn], &c[nn])) {
                return false;
            }
            t->en[nn] = (size_t)(q - p);
            if (!(q = bp_pbin_blancos(q + t->f[nn].largo, fin))) return false;
            nn++;
            pend++;
            continue;
        }
        const uint8_t o = *q++;
        if ((o == 'm' && nv == 0 && pend == 2) || (o == 'l' && nv > 0 && !cerrado && pend == 2)) {
            t->eje[nn - 2] = 0;
            t->eje[nn - 1] = 1;
            nv++;
        } else if (o == 'r' && *q == 'e' && nv == 0 && pend == 4) {
            q++;
            t->eje[0] = 0;
            t->eje[1] = 1;
            t->eje[2] = t->eje[3] = 2;
            nv = 4;
            cerrado = re = true;
        } else if (o == 'h' && nv > 2 && !cerrado && pend == 0) {
            cerrado = true;
        } else if (pend == 0 && (o == 'S' || o == 'f' || o == 'F')) {
            op = o;
            if (o == 'f' && *q == '*') {
                q++;
                op = BP_OP2('f', '*');
            }
        } else {
            return false;
        }
        pend = 0;
        if (!(q = bp_pbin_blancos(q, fin))) return false;
    }
    if (op == BP_OP1('S') ? nv != 2 || cerrado : nv < 3) return false;
    if (q - p > BP_PBIN_PIEZA_LARGO) return false;
    size_t m[2] = {0, 0};
    for (int k = 0; k < nn; k++) {
        if (t->eje[k] < 2 && t->f[k].nd > m[t->eje[k]]) m[t->eje[k]] = t->f[k].nd;
    }
    bp_piezas_cab *cab = &t->cab;
    memset(cab, 0, sizeof(*cab));
    cab->op = op;
    cab->n = (uint8_t)nv;
    cab->mx = (uint8_t)m[0];
    cab->my = (uint8_t)m[1];
    cab->escrito = re ? 2 : cerrado ? 1 : 0;
    for (int k = 0; k < nn; k++) {
        const int e = t->eje[k];
        if (e == 2) {
            cab->v[k - 2] = bp_num_valor(&c[k], &t->f[k]);
            continue;
        }
        const int64_t v = bp_num_escala(&c[k], &t->f[k], (int)m[e]);
        if (k < 2) t->o[e] = v;
        t->mas[k] = v - t->o[e];
        cab->v[k] = (double)t->mas[k];
    }
    if (op == BP_OP1('S') && t->mas[2] == 0 && t->mas[3] == 0) return false; /* un punto */
    t->p = p;
    t->nn = nn;
    t->largo = (size_t)(q - p);
    for (int e = 0; e < 3; e++) {
        struct bp_pieza_texto *x = &t->texto[e];
        size_t de = 0;
        x->n = 0;
        for (int k = 0; k <= nn; k++) {
            if (k < nn && t->eje[k] != e && !(e == 2 && t->eje[k] < 2)) continue; /* también ha de ser igual */
            if (e == 2 && k < nn && t->eje[k] == 2) continue;
            const size_t a = k < nn ? t->en[k] : t->largo;
            if (a > de) {
                x->de[x->n] = (uint16_t)de;
                x->lon[x->n++] = (uint16_t)(a - de);
            }
            if (k < nn) de = a + t->f[k].largo;
        }
    }
    return true;
}

/* ¿Se escribe el trayecto que empieza en p como el de t, cambiando solo lo que dice e (texto), y tiene su forma? */
static inline bool bp_pbin_repetir_como(const uint8_t *p, bp_pieza_vista *t, int e) {
    const struct bp_pieza_texto *x = &t->texto[e];
    for (int k = 0; k < x->n; k++) {
        if (!bp_mismo_texto(p + x->de[k], t->p + x->de[k], x->lon[k])) return false;
    }
    int64_t o[2] = {t->o[0], t->o[1]};
    const int m[2] = {t->cab.mx, t->cab.my};
    bool bien = true;
    for (int k = 0; k < t->nn; k++) {
        const int j = t->eje[k];
        if (j == 2 || (e != 2 && j != e)) continue;
        bp_num_cifras c;
        bien = bien && bp_num_leer(p + t->en[k], &t->f[k], &c);
        if (!bien) return false;
        const int64_t v = bp_num_escala(&c, &t->f[k], m[j]);
        if (k < 2) o[j] = v;
        bien = v - o[j] == t->mas[k];
    }
    if (!bien) return false;
    t->p = p;
    t->o[0] = o[0];
    t->o[1] = o[1];
    return true;
}

static inline bool bp_pbin_repetir_pieza(const uint8_t *p, bp_pieza_vista *t) {
    if (bp_pbin_repetir_como(p, t, t->cambia)) return true;
    for (int e = 0; e < 3; e++) {
        if (e != t->cambia && bp_pbin_repetir_como(p, t, e)) {
            t->cambia = e;
            return true;
        }
    }
    return false;
}

/* Los trayectos de pieza seguidos desde p, a órdenes BP_PBIN_PIEZAS; con otra cosa se para delante. Hay 64 bytes legibles
 * desde fin. Devuelve hasta dónde ha leído. */
__attribute__((noinline))
static const uint8_t *bp_pbin_leer_piezas(bp_pbin_slot *s, const uint8_t *p, const uint8_t *fin) {
    const uint8_t *q = p;
    if (fin - p <= BP_PBIN_PIEZA_LARGO) return p;
    fin -= BP_PBIN_PIEZA_LARGO;
    while (bp_cc[*q] & BP_CC_WS) {
        if (++q >= fin) return p;
    }
    bp_pbin_cmd *serie = NULL;
    bp_piezas_cab de_serie;
    bp_pieza_vista t;
    t.largo = 0;
    t.cambia = 0;
    while (q < fin) {
        const bool igual = t.largo != 0 && bp_pbin_repetir_pieza(q, &t);
        if (!igual) {
            if (!bp_pbin_leer_pieza(q, fin, &t)) break;
            bp_pieza_vista sig = t; /* uno que no se repite no merece una orden */
            if (q + t.largo >= fin || !bp_pbin_repetir_pieza(q + t.largo, &sig)) break;
        }
        if (!serie || serie->str_off == BP_PBIN_PUNTOS_SERIE || (!igual && memcmp(&de_serie, &t.cab, sizeof(t.cab)) != 0)) {
            if (!bp_pbin_ensure_cmd(s, 1) || !bp_pbin_ensure_num(s, BP_PIEZAS_CAB + 2 * BP_PBIN_PUNTOS_SERIE)) break;
            serie = &s->cmds[s->cmds_len++];
            *serie = (bp_pbin_cmd){.op_code = t.cab.op, .arg_off = (uint32_t)s->nums_len, .kind = BP_PBIN_PIEZAS};
            de_serie = t.cab;
            memcpy(s->nums + s->nums_len, &t.cab, sizeof(t.cab));
            s->nums_len += BP_PIEZAS_CAB;
        }
        s->nums[s->nums_len] = bp_pieza_coord(t.o[0], t.cab.mx);
        s->nums[s->nums_len + 1] = bp_pieza_coord(t.o[1], t.cab.my);
        s->nums_len += 2;
        serie->str_off++;
        p = q += t.largo;
    }
    return p;
}

/* ¿Acaban las órdenes de s pintando un trayecto que puede ser una pieza? */
static bool bp_pbin_acaba_en_pieza(const bp_pbin_slot *s) {
    if (s->cmds_len == 0) return false;
    size_t i = s->cmds_len - 1;
    if (s->cmds[i].kind == BP_PBIN_POLY_FILL) return s->cmds[i].n_args <= BP_PIEZA_VERT;
    if (i == 0 || s->cmds[i].kind != BP_PBIN_NUMS) return false;
    i--;
    if (s->cmds[i].op_code == BP_OP2('r', 'e')) return true;
    if (s->cmds[i].op_code == BP_OP1('h') && i > 0) i--;
    int nl = 0;
    while (i > 0 && nl < BP_PIEZA_VERT && s->cmds[i].op_code == BP_OP1('l') && s->cmds[i].kind == BP_PBIN_NUMS) {
        i--;
        nl++;
    }
    return nl > 0 && nl < BP_PIEZA_VERT && s->cmds[i].op_code == BP_OP1('m');
}

/* Detrás de un operador que pinta un trayecto: si era un punto o podía ser una pieza, lee los que le siguen. Devuelve hasta
 * dónde ha leído. Donde los rellenos no se repiten, cada vez que no lee nada deja pasar más antes de volver a mirar. */
static inline const uint8_t *bp_pbin_tras_pintar(bp_pbin_slot *s, uint32_t op, const uint8_t *p, const uint8_t *fin) {
    enum { SALTO_MAX = 63 };
    if (op != BP_OP1('S') && s->pz_saltar > 0) {
        s->pz_saltar--;
        return p;
    }
    if (!bp_pbin_acaba_en_pieza(s)) return p;
    const uint8_t *const de = p;
    for (const uint8_t *q;; p = q) {
        q = bp_pbin_leer_piezas(s, bp_pbin_leer_puntos(s, p, fin), fin);
        if (q == p) break;
    }
    s->pz_salto = p != de ? 0 : s->pz_salto >= SALTO_MAX ? SALTO_MAX : 2 * s->pz_salto + 1;
    s->pz_saltar = s->pz_salto;
    return p;
}

/* El trayecto de la cabecera cab como pieza que empieza en el origen. */
static void bp_piezas_de_cab(const bp_piezas_cab *cab, bp_pieza *pz) {
    memset(pz, 0, sizeof(*pz));
    pz->n = cab->n;
    pz->trazo = cab->op == BP_OP1('S');
    if (cab->escrito == 2) {
        pz->dx[1] = pz->dx[2] = cab->v[0];
        pz->dy[2] = pz->dy[3] = cab->v[1];
        return;
    }
    for (int k = 1; k < cab->n; k++) {
        pz->dx[k] = cab->v[2 * k] / (double)bp_e10[cab->mx];
        pz->dy[k] = cab->v[2 * k + 1] / (double)bp_e10[cab->my];
    }
}

/* n trayectos de cabecera cab, que empiezan en los puntos de v, por el camino de siempre: operador a operador. */
static void bp_pbin_montar_piezas(bp_pbin_ctx *ctx, const bp_piezas_cab *cab, const double *v, uint32_t n) {
    enum { LOTE = 32 };
    bp_pbin_cmd cmds[LOTE * (BP_PIEZA_VERT + 2)];
    double nums[LOTE * 2 * BP_PIEZA_VERT];
    bp_pbin_slot s;
    memset(&s, 0, sizeof(s));
    s.cmds = cmds;
    s.nums = nums;
    const double px = (double)bp_e10[cab->mx], py = (double)bp_e10[cab->my];
    while (n > 0) {
        s.cmds_len = s.nums_len = 0;
        for (int j = 0; j < LOTE && n > 0; j++, n--, v += 2) {
            const bool re = cab->escrito == 2;
            const double ox = rint(v[0] * px), oy = rint(v[1] * py);
            for (int k = 0; k < (re ? 1 : cab->n); k++) {
                cmds[s.cmds_len++] = (bp_pbin_cmd){
                    .op_code = re ? BP_OP2('r', 'e') : k == 0 ? BP_OP1('m') : BP_OP1('l'),
                    .arg_off = (uint32_t)s.nums_len, .n_args = re ? 4 : 2, .kind = BP_PBIN_NUMS};
                nums[s.nums_len++] = k == 0 ? v[0] : (ox + cab->v[2 * k]) / px;
                nums[s.nums_len++] = k == 0 ? v[1] : (oy + cab->v[2 * k + 1]) / py;
            }
            if (re) {
                nums[s.nums_len++] = cab->v[0];
                nums[s.nums_len++] = cab->v[1];
            }
            if (cab->escrito == 1) cmds[s.cmds_len++] = (bp_pbin_cmd){.op_code = BP_OP1('h'), .kind = BP_PBIN_NUMS};
            cmds[s.cmds_len++] = (bp_pbin_cmd){.op_code = cab->op, .kind = BP_PBIN_NUMS};
        }
        bp_pbin_replay_slot(ctx, &s);
    }
}

/* La vista de las piezas con gs. */
static bp_puntos_vista bp_piezas_vista(bp_puntos_lote *l, const bp_gstate *gs) {
    bp_puntos_vista v;
    memset(&v, 0, sizeof(v));
    v.ctm = gs->ctm;
    bp_punto_forma f;
    if (bp_puntos_forma(l, gs, &f)) v.forma = f;
    v.grosor = gs->line_width;
    v.remate = gs->line_cap;
    return v;
}

/* Ejecuta la orden cmd, BP_PBIN_PIEZAS. Va entera a la racha en cuanto a una de sus piezas le toca. */
__attribute__((noinline))
static void bp_pbin_piezas(bp_pbin_ctx *ctx, const bp_pbin_slot *s, const bp_pbin_cmd *cmd) {
    bp_puntos_lote *l = &ctx->puntos;
    const bp_gstate *gs = &ctx->gs_stack[ctx->gs_top];
    const uint32_t n = cmd->str_off;
    const double *v = s->nums + cmd->arg_off + BP_PIEZAS_CAB;
    bp_piezas_cab cab;
    memcpy(&cab, s->nums + cmd->arg_off, sizeof(cab));
    bp_pieza pz;
    bp_piezas_de_cab(&cab, &pz);
    bp_pieza_clave clave;
    if (!bp_pbin_sin_trayecto(ctx) || ctx->pending_clip != 0 || bp_t3_nivel > 0 ||
        !bp_piezas_pintura(l, gs, pz.trazo, ctx->surf) ||
        !bp_pieza_clave_de(&pz, gs->ctm, gs->line_width, gs->line_cap, &clave) || !bp_pieza_medir(l, &clave) ||
        (pz.trazo && gs->line_cap == 1 && bp_punto_casi_igual(gs->ctm, pz.dx[1], pz.dy[1]))) {
        bp_pbin_montar_piezas(ctx, &cab, v, n);
        return;
    }
    uint32_t k = 0;
    for (; k < n; k++) {
        if (bp_puntos_pendiente(l) && bp_puntos_misma(l, gs, bp_pieza_color(&pz, gs)) &&
            (l->abierta || l->espera >= BP_PIEZAS_ESPERA)) {
            break;
        }
        bp_pbin_montar_piezas(ctx, &cab, v + 2 * k, 1);
    }
    if (k == n) return;
    bp_pbin_serie_vaciar(ctx);
    bp_pbin_c1_vaciar(ctx);
    bp_piezas_seguir(l, gs, &pz, ctx->surf);
    ctx->vista = bp_piezas_vista(l, gs);
    ctx->hay_vista = true;
    if (k == 0 && cab.hechos && !l->contar && memcmp(&ctx->vista.ctm, &s->vista.ctm, sizeof(bp_mat)) == 0 &&
        (!pz.trazo || (ctx->vista.grosor == s->vista.grosor && ctx->vista.remate == s->vista.remate))) {
        bp_piezas_encolar(l, s->pz_tramos + cab.tramos, cab.n_tramos);
        return;
    }
    bp_pieza_medir(l, &clave); /* repone su forma, si al pintar las de antes se ha visto otra */
    float c[2 * BP_PUNTOS_BUFER];
    for (; k < n; k += BP_PUNTOS_BUFER) {
        const uint32_t m = n - k < BP_PUNTOS_BUFER ? n - k : BP_PUNTOS_BUFER;
        bp_piezas_poner(l, c, bp_piezas_centros(&gs->ctm, &l->pz_forma, v + 2 * k, m, ctx->surf, c));
    }
}
