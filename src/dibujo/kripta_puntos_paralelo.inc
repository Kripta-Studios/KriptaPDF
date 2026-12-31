/* SPDX-License-Identifier: AGPL-3.0-only */
/* Puntos en la ruta pbin (Kripta Studios, 2026-12-22): los trayectos hechos solo de puntos, a la racha sin montar el
 * camino. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). src/contenido/bp_render.c lo incluye solo con KRIPTA_PUNTOS, antes de
 * bp_pbin_on_chunk.
 *
 * Los hilos que leen el contenido, al acabar cada trozo, repasan sus órdenes (bp_pbin_juntar_puntos): cada trayecto se
 * recorre como lo construirían bp_path_move, _line, _close y _rect, con los operadores que sean y en el orden que sea,
 * llevando de cada subcamino solo lo que decide si es degenerado (bp_sub_degenerado). Si lo son todos, el trayecto y su
 * trazo se cambian por una orden BP_PBIN_PUNTOS con los centros; en cuanto un vértice se aparta, el trayecto se queda
 * como está. La repetición (bp_pbin_puntos) lleva los centros a la racha si el estado gráfico lo permite, y si no monta
 * el camino degenerado y lo traza como siempre. Los trazos de un solo punto que siguen a otro (`x y m x y l S`) no llegan
 * a ser órdenes sueltas: los lee seguidos bp_pbin_leer_puntos.
 *
 * Transformar esos centros y sacar las muestras que cubren solo depende de sus coordenadas y de la vista (CTM y forma),
 * que casi nunca cambia: en la tubería (kripta_contenido_tuberia.inc) lo adelanta el hilo que lee el trozo con la vista
 * que supone (ao_adelantar), y la repetición lo usa si la vista es esa. */

/* Orden BP_PBIN_PUNTOS: op_code `S`; str_off, cuántos centros (pares en nums desde arg_off); n_args, estas marcas;
 * str_len, 0 o uno más que los elementos adelantados (ao_adelantar): en tramos desde arg_off / 2 o en centros desde
 * arg_off. */
enum {
    BP_PBIN_PUNTOS_SUELTOS = 1, /* cada punto es un trazo; si no, son todos el mismo */
    BP_PBIN_PUNTOS_TRAMOS = 2   /* lo adelantado son tramos; el 4, BP_PBIN_PUNTOS_CIERRA */
};
enum {
    BP_PBIN_PUNTOS_SERIE = 4096, /* trazos de un punto que se juntan en una orden */
    BP_PBIN_TRAMOS_MIN = 64      /* con menos puntos los tramos no compensan su registro en la cola de las bandas */
};

/* El trayecto que empieza en cmds[i], si acaba en S, s o n y todos sus subcaminos son degenerados o un m suelto: el
 * índice de detrás de ese operador, en nc los puntos que pinta (0 con n) y en ultimo el último. 0 si no es así. Con c,
 * además los escribe todos. */
static size_t bp_pbin_trayecto_puntos(const bp_pbin_cmd *cmds, size_t i, size_t n_cmds, const double *nums,
                                      double *c, uint32_t *nc, double ultimo[2]) {
    double x = 0.0, y = 0.0; /* primer vértice del subcamino */
    bool hay = false, pinta = false; /* hay subcamino; tiene más de un vértice o está cerrado */
    bool cerrado = false;
    uint32_t k = 0;
    for (; i < n_cmds; i++) {
        const bp_pbin_cmd *cmd = &cmds[i];
        const bool caja = cmd->kind == BP_PBIN_CAJA; /* sus números acaban en x0 y0 x1 y1 */
        const double *v = nums + cmd->arg_off + (caja ? 4 : cmd->n_args);
        if (caja ? !(cmd->str_len & BP_CAJA_DEGENERADA) : cmd->kind != BP_PBIN_NUMS) return 0;
        bool nuevo = false, fin = false;
        double nx = x, ny = y;
        switch (cmd->op_code) {
        case BP_OP1('m'):
            if (cmd->n_args < 2) return 0;
            nx = v[-2];
            ny = v[-1];
            nuevo = true;
            break;
        case BP_OP1('l'):
            if (cmd->n_args < 2 || !hay || v[-2] != x || v[-1] != y) return 0;
            if (!cerrado) {
                pinta = true;
                continue;
            }
            nuevo = true; /* tras h, el punto actual es el primero y empieza otro subcamino en él */
            break;
        case BP_OP2('r', 'e'):
            if (!caja && (cmd->n_args < 4 || v[-2] != 0.0 || v[-1] != 0.0)) return 0;
            nx = v[-4];
            ny = v[-3];
            nuevo = true;
            break;
        case BP_OP1('h'):
            if (!hay) return 0;
            pinta = cerrado = true;
            continue;
        case BP_OP1('s'):
            if (!hay) return 0;
            pinta = fin = true;
            break;
        case BP_OP1('S'):
            fin = true;
            break;
        case BP_OP1('n'):
            *nc = 0;
            return i + 1;
        default:
            return 0;
        }
        if (pinta) {
            if (c) {
                c[2 * k] = x;
                c[2 * k + 1] = y;
            }
            ultimo[0] = x;
            ultimo[1] = y;
            k++;
        }
        if (fin) {
            *nc = k;
            return i + 1;
        }
        if (nuevo) {
            x = nx;
            y = ny;
            hay = true;
            pinta = cmd->op_code != BP_OP1('m');
            cerrado = cmd->op_code == BP_OP2('r', 'e');
        }
    }
    return 0;
}

/* Cómo se escribe un número sencillo: con menos de 8 cifras a cada lado del punto y un blanco detrás. */
typedef struct bp_num_forma {
    size_t largo, signo, ne, nd; /* caracteres en total y de signo; cifras enteras y decimales */
    bool punto;
} bp_num_forma;

/* Las cifras de un número sencillo, cada grupo con ceros por delante hasta 8. */
typedef struct bp_num_cifras {
    uint64_t ent, dec;
    bool neg;
} bp_num_cifras;

/* La forma del número que empieza en p; false si no es sencillo. */
static bool bp_num_forma_de(const uint8_t *p, bp_num_forma *f) {
    const uint8_t *q = p;
    f->signo = *q == '-' || *q == '+';
    q += f->signo;
    for (f->ne = 0; f->ne < 8 && (bp_cc[*q] & BP_CC_DIGIT); q++) f->ne++;
    f->punto = *q == '.';
    q += f->punto;
    for (f->nd = 0; f->punto && f->nd < 8 && (bp_cc[*q] & BP_CC_DIGIT); q++) f->nd++;
    f->largo = (size_t)(q - p);
    return f->ne < 8 && f->nd < 8 && f->ne + f->nd > 0 && (bp_cc[*q] & BP_CC_WS);
}

/* Las cifras del número que empieza en p si se escribe con la forma f, sin mirar qué le sigue; false si no. Así dónde
 * acaba no sale de contar sus cifras, y el siguiente se puede ir leyendo a la vez. */
static inline bool bp_num_leer(const uint8_t *p, const bp_num_forma *f, bp_num_cifras *c) {
    const uint8_t *const q = p + f->signo;
    const uint64_t e = bp_num_grupo(q, f->ne), d = bp_num_grupo(q + f->ne + 1, f->nd);
    c->ent = e;
    c->dec = d;
    c->neg = *p == '-';
    return ((((e + 0x0606060606060606u) | e) | ((d + 0x0606060606060606u) | d)) & 0xF0F0F0F0F0F0F0F0u) == 0 &&
           (!f->punto || q[f->ne] == '.') && (f->signo == 0 || c->neg || *p == '+');
}

static inline double bp_num_entero(uint64_t w) { return (double)bp_num_natural(w); }

/* El número de cifras c y forma f, con el valor que le da bp_pbin_on_chunk. */
static inline double bp_num_valor(const bp_num_cifras *c, const bp_num_forma *f) {
    static const double p10[8] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7};
    double v = bp_num_entero(c->ent);
    /* El numerador y el denominador son exactos: el cociente es el double más cercano. */
    if (c->dec != 0) v = (v * p10[f->nd] + bp_num_entero(c->dec)) / p10[f->nd];
    return c->neg ? -v : v;
}

/* ¿Son iguales los n primeros caracteres de a y de b? Lee hasta 7 más. */
static inline bool bp_mismo_texto(const uint8_t *a, const uint8_t *b, size_t n) {
    uint64_t x, y;
    for (; n > 8; n -= 8, a += 8, b += 8) {
        memcpy(&x, a, 8);
        memcpy(&y, b, 8);
        if (x != y) return false;
    }
    memcpy(&x, a, 8);
    memcpy(&y, b, 8);
    return n == 0 || (x ^ y) << (64u - 8u * n) == 0;
}

/* Lo que sigue a los blancos que empiezan en p (al menos uno); NULL si no los hay o llegan a fin. */
static inline const uint8_t *bp_pbin_blancos(const uint8_t *p, const uint8_t *fin) {
    if (!(bp_cc[*p] & BP_CC_WS)) return NULL;
    p++;
    while (bp_cc[*p] & BP_CC_WS) {
        if (++p >= fin) return NULL;
    }
    return p;
}

/* Un trazo `x y m x y l S` y los blancos que le siguen: dónde empieza cada número desde el primero, sus formas y el largo
 * de todo (0: ninguno). */
typedef struct bp_trazo_visto {
    const uint8_t *p;
    size_t en[4], largo;
    bp_num_forma f[4];
    double x, y;
} bp_trazo_visto;

/* Lee en t el trazo de un punto que empieza en p, de números sencillos; false si no es eso o no acaba antes de fin. */
__attribute__((noinline))
static bool bp_pbin_leer_punto(const uint8_t *p, const uint8_t *fin, bp_trazo_visto *t) {
    static const char op[4] = {0, 'm', 0, 'l'}; /* detrás de cada número */
    const uint8_t *q = p;
    double v[4];
    for (int k = 0; k < 4; k++) {
        bp_num_cifras c;
        t->en[k] = (size_t)(q - p);
        if (!bp_num_forma_de(q, &t->f[k]) || !bp_num_leer(q, &t->f[k], &c)) return false;
        v[k] = bp_num_valor(&c, &t->f[k]);
        if (!(q = bp_pbin_blancos(q + t->f[k].largo, fin))) return false;
        if (op[k] && (*q != op[k] || !(q = bp_pbin_blancos(q + 1, fin)))) return false;
    }
    if (*q != 'S' || !(q = bp_pbin_blancos(q + 1, fin)) || v[0] != v[2] || v[1] != v[3]) return false;
    t->p = p;
    t->largo = (size_t)(q - p);
    t->x = v[0];
    t->y = v[1];
    return true;
}

/* Lo mismo si el trazo que empieza en p se escribe como el de t, con la misma y: solo hay que leer las x. */
static inline bool bp_pbin_repetir_punto(const uint8_t *p, bp_trazo_visto *t) {
    const uint8_t *const p2 = p + t->en[2];
    const size_t n0 = t->f[0].largo, n2 = t->en[2] + t->f[2].largo;
    bp_num_cifras a, b;
    if (!bp_num_leer(p, &t->f[0], &a) || !bp_num_leer(p2, &t->f[2], &b) ||
        !bp_mismo_texto(p + n0, t->p + n0, t->en[2] - n0) || !bp_mismo_texto(p + n2, t->p + n2, t->largo - n2)) {
        return false;
    }
    const double x = bp_num_valor(&a, &t->f[0]);
    if ((a.ent != b.ent || (a.dec | b.dec) != 0 || a.neg != b.neg) && x != bp_num_valor(&b, &t->f[2])) return false;
    t->p = p;
    t->x = x;
    return true;
}

/* Detrás del trazo de un punto suelen venir más. Los `x y m x y l S` seguidos desde p van directos a órdenes
 * BP_PBIN_PUNTOS, sin pasar por las de cada operador; con otra cosa, o con un número que no sea sencillo, se para delante
 * de ese trazo y sigue el que llama. Hay 64 bytes legibles desde fin. Devuelve hasta dónde ha leído. */
__attribute__((noinline))
static const uint8_t *bp_pbin_leer_puntos(bp_pbin_slot *s, const uint8_t *p, const uint8_t *fin) {
    enum { TRAZO = 96 }; /* más de lo que ocupan cuatro números sencillos y tres operadores con un blanco detrás */
    const uint8_t *q = p;
    if (fin - p <= TRAZO) return p;
    fin -= TRAZO;
    while (bp_cc[*q] & BP_CC_WS) {
        if (++q >= fin) return p;
    }
    bp_pbin_cmd *serie = NULL;
    bp_trazo_visto t = {.largo = 0};
    while (q < fin) {
        if ((t.largo == 0 || t.largo > TRAZO || !bp_pbin_repetir_punto(q, &t)) && !bp_pbin_leer_punto(q, fin, &t)) break;
        if (!serie || serie->str_off == BP_PBIN_PUNTOS_SERIE) {
            if (!bp_pbin_ensure_cmd(s, 1) || !bp_pbin_ensure_num(s, 2 * BP_PBIN_PUNTOS_SERIE)) break;
            serie = &s->cmds[s->cmds_len++];
            *serie = (bp_pbin_cmd){.op_code = BP_OP1('S'), .arg_off = (uint32_t)s->nums_len,
                                   .n_args = BP_PBIN_PUNTOS_SUELTOS, .kind = BP_PBIN_PUNTOS};
        }
        s->nums[s->nums_len] = t.x;
        s->nums[s->nums_len + 1] = t.y;
        s->nums_len += 2;
        serie->str_off++;
        p = q += t.largo;
    }
    return p;
}

/* Contenido marcado: sin capas apagadas no hace nada. */
static inline bool bp_op_marca(uint32_t op) {
    return op == BP_OP3('B', 'M', 'C') || op == BP_OP3('B', 'D', 'C') || op == BP_OP3('E', 'M', 'C') ||
           op == BP_OP2('M', 'P') || op == BP_OP2('D', 'P');
}

/* Junta en órdenes BP_PBIN_PUNTOS los trayectos de puntos de las órdenes de s (los de bp_pbin_leer_puntos ya lo están), y
 * los trazos seguidos de un punto en una sola. Entre ellos quita lo que no hace nada: los trayectos sin puntos y, con
 * marcas, el contenido marcado. Los centros se escriben sobre los números que sustituyen (cada punto traía dos o más). */
__attribute__((noinline))
static void bp_pbin_juntar_puntos(bp_pbin_slot *s, bool marcas) {
    bp_pbin_cmd *cmds = s->cmds;
    const size_t n = s->cmds_len;
    size_t w = 0;
    bp_pbin_cmd *serie = NULL; /* la última orden escrita, si es de trazos de un punto */
    bool limpio = true;        /* no hay trayecto empezado en este trozo */
    bool fin_visto = false;    /* ni puede quedar uno abierto de antes del trozo */
    s->con_puntos = false;
    for (size_t i = 0; i < n;) {
        const uint32_t op = cmds[i].op_code;
        if (cmds[i].kind == BP_PBIN_PUNTOS) { /* detrás del trazo de un punto: no hay trayecto */
            cmds[w] = cmds[i++];
            serie = &cmds[w++];
            s->con_puntos = true;
            continue;
        }
        if (cmds[i].kind == BP_PBIN_PIEZAS) { /* un trayecto entero cada una */
            cmds[w++] = cmds[i++];
            serie = NULL;
            s->con_puntos = true;
            continue;
        }
        switch (op) {
        case BP_OP1('m'): case BP_OP2('r', 'e'):
            if (limpio) {
                uint32_t nc;
                double p[2];
                const size_t fin = bp_pbin_trayecto_puntos(cmds, i, n, s->nums, NULL, &nc, p);
                if (fin != 0 && (nc > 0 || fin_visto)) {
                    if (nc > 0) {
                        const bool uno = nc == 1;
                        const uint8_t cierra = cmds[fin - 1].op_code == BP_OP1('s') ? BP_PBIN_PUNTOS_CIERRA : 0;
                        if (serie && serie->str_off == BP_PBIN_PUNTOS_SERIE) serie = NULL;
                        const uint32_t off = uno && serie ? serie->arg_off + 2 * serie->str_off : cmds[i].arg_off;
                        if (uno) {
                            s->nums[off] = p[0];
                            s->nums[off + 1] = p[1];
                        } else {
                            bp_pbin_trayecto_puntos(cmds, i, n, s->nums, s->nums + off, &nc, p);
                        }
                        if (uno && serie) {
                            serie->str_off++;
                            serie->n_args |= cierra;
                        } else {
                            cmds[w] = (bp_pbin_cmd){.op_code = BP_OP1('S'), .arg_off = off, .str_off = nc,
                                                    .n_args = (uint8_t)(cierra | (uno ? BP_PBIN_PUNTOS_SUELTOS : 0)),
                                                    .kind = BP_PBIN_PUNTOS};
                            serie = uno ? &cmds[w] : NULL;
                            w++;
                        }
                        s->con_puntos = true;
                    }
                    fin_visto = true;
                    i = fin;
                    continue;
                }
            }
            limpio = false;
            break;
        case BP_OP1('l'): case BP_OP1('c'): case BP_OP1('v'): case BP_OP1('y'): case BP_OP1('h'):
        case BP_OP1('W'): case BP_OP2('W', '*'):
            limpio = false;
            break;
        case BP_OP1('S'): case BP_OP1('s'): case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'):
        case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'): case BP_OP1('n'):
            limpio = fin_visto = true;
            break;
        default:
            if (marcas && limpio && fin_visto && bp_op_marca(op)) {
                i++;
                continue;
            }
            break;
        }
        if (w != i) cmds[w] = cmds[i];
        w++;
        i++;
        serie = NULL;
    }
    s->cmds_len = w;
}

/* Los trazos de una orden BP_PBIN_PUNTOS que no van a la racha: el camino degenerado, por el camino de siempre. */
static void bp_pbin_trazar_puntos(bp_pbin_ctx *ctx, const bp_pbin_cmd *cmd, const double *nums) {
    const double *c = nums + cmd->arg_off;
    const bool sueltos = (cmd->n_args & BP_PBIN_PUNTOS_SUELTOS) != 0;
    for (uint32_t k = 0; k < cmd->str_off; k++) {
        if (k == 0 || sueltos) {
            const bool guiones = ctx->gs_stack[ctx->gs_top].dash_len > 0;
            bp_rect_batch_flush_trazo(&ctx->rbatch, &ctx->path, ctx->pending_clip != 0 || guiones);
            bp_pbin_flush_stag(ctx);
        }
        ctx->puntos.propia = false;
        bp_path_move(&ctx->path, c[2 * k], c[2 * k + 1]);
        bp_path_line(&ctx->path, c[2 * k], c[2 * k + 1]);
        if (sueltos) bp_pbin_trazar(ctx);
    }
    if (!sueltos) bp_pbin_trazar(ctx);
}

enum {
    BP_PBIN_PUNTOS_MAX = 1024, /* puntos de un q ... Q que se llevan sin copiar el estado */
    BP_PBIN_PUNTOS_NIVELES = 8
};

/* Las órdenes de puntos seguidas que empiezan en la ci de s (una de ellas, o un q), con el estado actual: van a la racha,
 * o no pintan (remate que no es redondo, alfa 0). Vale también un `q ... Q` que solo mueva el origen: se lee entero
 * antes de pintar nada, sin copiar el estado gráfico. Devuelve el índice de lo que sigue; ci si no se ha hecho nada. */
__attribute__((noinline))
static size_t bp_pbin_racha(bp_pbin_ctx *ctx, const bp_pbin_slot *s, size_t ci, bool normal) {
    bp_puntos_lote *l = &ctx->puntos;
    const bp_gstate *gs = &ctx->gs_stack[ctx->gs_top];
    bp_punto_forma f;
    const bool racha = normal && bp_puntos_forma(l, gs, &f);
    if (!racha && gs->line_cap == 1 && gs->stroke_alpha > 1e-7f) return ci;
    /* ¿Se ven los puntos como supuso ao_adelantar? */
    const bool acierto = racha && memcmp(&gs->ctm, &s->vista.ctm, sizeof(bp_mat)) == 0 &&
                         memcmp(&f, &s->vista.forma, sizeof(f)) == 0;
    float pend[2 * BP_PBIN_PUNTOS_MAX]; /* centros por poner: los n_firme de los q ... Q ya cerrados y los del abierto */
    uint32_t n_pend = 0, n_firme = 0;
    bool hay_pend = false; /* el q ... Q abierto pinta puntos, aunque ninguno caiga en la superficie */
    bp_mat m = gs->ctm, pila[BP_PBIN_PUNTOS_NIVELES];
    int nivel = 0;
    bool sigue = false; /* la racha es ya la de gs */
    bool directos = false; /* ha habido puntos fuera de q ... Q */
    size_t hecho = ci;
    for (size_t i = ci; i < s->cmds_len; i++) {
        const bp_pbin_cmd *cmd = &s->cmds[i];
        const double *v = s->nums + cmd->arg_off;
        if (cmd->kind == BP_PBIN_PUNTOS) {
            const uint32_t n = cmd->str_off;
            if (!racha) {
                /* no pinta */
            } else if (nivel == 0) {
                if (!sigue) bp_puntos_seguir(l, gs, ctx->surf, &f);
                sigue = directos = true;
                if (n_firme > 0) bp_puntos_poner(l, pend, n_firme);
                n_pend = n_firme = 0;
                if (acierto && cmd->str_len > 0) {
                    const uint32_t na = cmd->str_len - 1u;
                    if (cmd->n_args & BP_PBIN_PUNTOS_TRAMOS) l->a70_sumar(l->a70, l, s->tramos + cmd->arg_off / 2, na);
                    else bp_puntos_poner(l, s->centros + cmd->arg_off, na);
                } else {
                    for (uint32_t k = 0; k < n; k += BP_PBIN_PUNTOS_MAX) {
                        const uint32_t nk = n - k < BP_PBIN_PUNTOS_MAX ? n - k : BP_PBIN_PUNTOS_MAX;
                        bp_puntos_poner(l, pend, bp_puntos_centros(&m, v + 2 * k, nk, ctx->surf, pend));
                    }
                }
            } else {
                /* La forma de los puntos es la de la parte lineal de gs->ctm. */
                if (m.a != gs->ctm.a || m.b != gs->ctm.b || m.c != gs->ctm.c || m.d != gs->ctm.d) break;
                if (n > BP_PBIN_PUNTOS_MAX - n_pend) {
                    if (n_firme > 0) bp_puntos_poner(l, pend, n_firme);
                    n_pend -= n_firme;
                    memmove(pend, pend + 2 * n_firme, 2 * n_pend * sizeof(float));
                    n_firme = 0;
                    if (n > BP_PBIN_PUNTOS_MAX - n_pend) break;
                }
                n_pend += bp_puntos_centros(&m, v, n, ctx->surf, pend + 2 * n_pend);
                hay_pend = true;
            }
        } else if (cmd->op_code == BP_OP1('q')) {
            if (nivel == BP_PBIN_PUNTOS_NIVELES || ctx->gs_top + nivel + 1 >= BP_PAGINA_GSTATE) break;
            pila[nivel++] = m;
        } else if (nivel > 0 && cmd->op_code == BP_OP1('Q')) {
            m = pila[--nivel];
        } else if (nivel > 0 && cmd->op_code == BP_OP2('c', 'm') && cmd->kind == BP_PBIN_NUMS && cmd->n_args >= 6) {
            v += cmd->n_args - 6;
            m = bp_cm((bp_mat){v[0], v[1], v[2], v[3], v[4], v[5]}, m);
        } else {
            break;
        }
        if (nivel == 0) {
            if (hay_pend) {
                if (!sigue) bp_puntos_seguir(l, gs, ctx->surf, &f);
                sigue = true;
                n_firme = n_pend;
                hay_pend = false;
            }
            hecho = i + 1;
        }
    }
    if (n_firme > 0) bp_puntos_poner(l, pend, n_firme);
    if (hecho > ci) l->vigila = true;
    if (directos) {
        ctx->vista = (bp_puntos_vista){gs->ctm, f, gs->line_width, gs->line_cap};
        ctx->hay_vista = true;
    }
    return hecho;
}

static size_t bp_pbin_puntos(bp_pbin_ctx *ctx, const bp_pbin_slot *s, size_t ci) {
    if (!bp_pbin_sin_trayecto(ctx) || ctx->pending_clip != 0 || bp_t3_nivel > 0) return ci;
#if defined(KRIPTA_C1)
    if (ctx->c1.lote && bp_c1_abierto(ctx->c1.lote, NULL, NULL)) return ci; /* lo vacía el trazo, en su caso */
#endif
    bp_puntos_lote *l = &ctx->puntos;
    const bp_gstate *gs = &ctx->gs_stack[ctx->gs_top];
    const bool normal = bp_puntos_pintura(l, gs, ctx->surf);
    const bp_pbin_cmd *primero = &s->cmds[ci];
    /* Una orden de puntos ya trae todos sus centros. Si son discos de al menos un píxel y no
     * hay dibujo diferido por bandas, se pueden pintar por orden sin rehacer cada subcamino.
     * Solo con una semejanza: la imagen de un círculo ha de seguir siendo un círculo. */
    if (normal && primero->kind == BP_PBIN_PUNTOS && gs->stroke_alpha == 1.0f && gs->line_width > 0.0 &&
        (primero->str_off == 1 || (primero->n_args & BP_PBIN_PUNTOS_SUELTOS)) && !l->a70) {
        const bp_mat *m = &gs->ctm;
        if ((m->a == m->d && m->b == -m->c) || (m->a == -m->d && m->b == m->c)) {
            const double escala = bp_mat_scale(*m);
            const double diam = gs->line_width * (escala < 1e-12 ? 1e-12 : escala);
            if (diam >= 1.0 && bp_finito(diam)) {
                l->propia = false;
                bp_puntos_cerrar(l);
                bp_rast_discos(ctx->surf, gs->clip_mask, m, s->nums + primero->arg_off,
                               primero->str_off, diam * 0.5, gs->stroke_rgb);
                return ci + 1;
            }
        }
    }
    return bp_pbin_racha(ctx, s, ci, normal);
}
