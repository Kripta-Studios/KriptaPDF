/* SPDX-License-Identifier: AGPL-3.0-only */
/* Qué parte de su textura pinta un formulario (Kripta Studios, 2026-12-26). Hay programas que envuelven cada trazo de una figura en un
 * formulario con el /BBox de la figura entera: la textura mide lo que ella y casi toda queda a cero. Antes de dibujarlo se lee su contenido:
 * si solo lleva trayectos, imágenes y otros formularios, no pinta fuera de una caja, y pasar la textura a 8 bits y componerla basta hacerlo
 * ahí, que lo demás es transparente. Con cualquier otra cosa, o si no se entiende del todo, la caja es la textura entera, como siempre.
 * Los formularios de dentro dan la suya al componerse (bp_pintado_sumar). */

enum { BP_PINTADO_LEER = 1 << 16, BP_PINTADO_PILA = 32, BP_PINTADO_MARGEN = 4 };

typedef struct bp_pintado_estado {
    bp_mat ctm;
    double grosor, inglete;
    int union_;
} bp_pintado_estado;

static bool bp_pintado_punto(double p[4], bp_mat m, double x, double y) {
    double dx, dy;
    bp_mat_apply(m, x, y, &dx, &dy);
    if (!(fabs(dx) < 1e7 && fabs(dy) < 1e7)) return false; /* ni NaN */
    if (dx < p[0]) p[0] = dx;
    if (dy < p[1]) p[1] = dy;
    if (dx > p[2]) p[2] = dx;
    if (dy > p[3]) p[3] = dy;
    return true;
}

static void bp_pintado_unir(int caja[4], const double p[4], double margen, int w, int h) {
    if (p[0] > p[2]) return;
    const double m = margen + BP_PINTADO_MARGEN;
    const int c[4] = {(int)bp_clampd(floor(p[0] - m), 0.0, w), (int)bp_clampd(floor(p[1] - m), 0.0, h),
                      (int)bp_clampd(ceil(p[2] + m), 0.0, w), (int)bp_clampd(ceil(p[3] + m), 0.0, h)};
    if (c[0] >= c[2] || c[1] >= c[3]) return;
    if (c[0] < caja[0]) caja[0] = c[0];
    if (c[1] < caja[1]) caja[1] = c[1];
    if (c[2] > caja[2]) caja[2] = c[2];
    if (c[3] > caja[3]) caja[3] = c[3];
}

/* La caja [x0, y0, x1, y1) de una textura de w x h, con la matriz base, de la que no sale lo que pinta el contenido d con los recursos res.
 * *formularios, los que nombra, que no cuenta. false si no se sabe. El estado de partida es el inicial. */
static bool bp_pintado_leer(bp_doc *doc, bp_arena *arena, const bp_val *res, const uint8_t *d, size_t n, bp_mat base, int w, int h,
                            int caja[4], int *formularios) {
    caja[0] = w;
    caja[1] = h;
    caja[2] = caja[3] = 0;
    *formularios = 0;
    if (n > BP_PINTADO_LEER) return false;
    bp_pintado_estado pila[BP_PINTADO_PILA], *e = pila;
    *e = (bp_pintado_estado){base, 1.0, 10.0, 0};
    int tope = 0, n_ops = 0;
    double p[4] = {1e30, 1e30, -1e30, -1e30}, v[6] = {0.0};
    bool hay = false, bien = true; /* hay: un trayecto empezado */
    bp_op_val ops[6];
    bp_tok_buf tb;
    bp_tok_buf_init(&tb);
    const bp_val *xo = bp_dict_get_resolved(doc, arena, res, "XObject"), *eg = bp_dict_get_resolved(doc, arena, res, "ExtGState");
    const uint8_t *q = d, *fin = d + n;
    char op[32];
    while (bien) {
        const bp_op_val tok = bp_next_token_cr(&q, &fin, NULL, &tb, op);
        if (tok.kind == TOK_NONE) break;
        if (tok.kind != TOK_OP) {
            if (n_ops < 6) ops[n_ops] = tok;
            n_ops++;
            continue;
        }
        int nums = n_ops <= 6 ? n_ops : 0;
        for (int i = 0; i < nums; i++) {
            if (ops[i].kind != TOK_NUM) nums = 0;
            else v[i] = ops[i].u.num;
        }
        const size_t l = strlen(op);
        bool pinta = false, traza = false, cierra = false;
        switch (l > 3 ? 0 : (uint32_t)(uint8_t)op[0] | (l > 1 ? (uint32_t)(uint8_t)op[1] << 8 : 0) | (l > 2 ? (uint32_t)(uint8_t)op[2] << 16 : 0)) {
        case BP_OP1('q'):
            bien = !hay && tope + 1 < BP_PINTADO_PILA;
            if (bien) pila[tope + 1] = *e, e = &pila[++tope];
            break;
        case BP_OP1('Q'):
            bien = !hay && tope > 0;
            if (bien) e = &pila[--tope];
            break;
        case BP_OP2('c', 'm'):
            bien = !hay && nums == 6;
            if (bien) e->ctm = bp_mat_mul((bp_mat){v[0], v[1], v[2], v[3], v[4], v[5]}, e->ctm);
            break;
        case BP_OP1('w'): bien = nums == 1; e->grosor = fabs(v[0]); break;
        case BP_OP1('M'): bien = nums == 1; e->inglete = v[0]; break;
        case BP_OP1('j'): bien = nums == 1; e->union_ = v[0] == 0.0 || !(v[0] == 1.0 || v[0] == 2.0) ? 0 : 1; break;
        case BP_OP1('J'): case BP_OP1('i'): case BP_OP1('d'): case BP_OP2('r', 'i'):
        case BP_OP1('g'): case BP_OP1('G'): case BP_OP2('r', 'g'): case BP_OP2('R', 'G'): case BP_OP1('k'): case BP_OP1('K'):
        case BP_OP2('c', 's'): case BP_OP2('C', 'S'): case BP_OP2('s', 'c'): case BP_OP2('S', 'C'):
        case BP_OP3('s', 'c', 'n'): case BP_OP3('S', 'C', 'N'): case BP_OP1('W'): case BP_OP2('W', '*'):
            break;
        case BP_OP2('g', 's'): { /* puede cambiar el grosor, los ingletes o la letra */
            const bp_val *g = n_ops == 1 && ops[0].kind == TOK_NAME && eg ? bp_dict_get_resolved(doc, arena, eg, bp_op_name(&tb, &ops[0])) : NULL;
            bien = g && g->type == BP_VAL_DICT && !bp_dict_get(g, "LW") && !bp_dict_get(g, "ML") && !bp_dict_get(g, "LJ");
            break;
        }
        case BP_OP1('m'): case BP_OP1('l'):
            bien = nums == 2 && (hay || op[0] == 'm') && bp_pintado_punto(p, e->ctm, v[0], v[1]);
            hay = true;
            break;
        case BP_OP1('c'): bien = nums == 6 && hay && bp_pintado_punto(p, e->ctm, v[4], v[5]); /* fallthrough */
        case BP_OP1('v'): case BP_OP1('y'):
            bien = bien && nums == (op[0] == 'c' ? 6 : 4) && hay && bp_pintado_punto(p, e->ctm, v[0], v[1]) && bp_pintado_punto(p, e->ctm, v[2], v[3]);
            break;
        case BP_OP2('r', 'e'):
            bien = nums == 4 && bp_pintado_punto(p, e->ctm, v[0], v[1]) && bp_pintado_punto(p, e->ctm, v[0] + v[2], v[1]) &&
                   bp_pintado_punto(p, e->ctm, v[0], v[1] + v[3]) && bp_pintado_punto(p, e->ctm, v[0] + v[2], v[1] + v[3]);
            hay = true;
            break;
        case BP_OP1('h'): bien = hay; break;
        case BP_OP1('n'): cierra = true; break;
        case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'): pinta = cierra = true; break;
        case BP_OP1('S'): case BP_OP1('s'): case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'):
            pinta = traza = cierra = true;
            break;
        case BP_OP2('D', 'o'): {
            const bp_val *x = !hay && n_ops == 1 && ops[0].kind == TOK_NAME && xo ? bp_dict_get_resolved(doc, arena, xo, bp_op_name(&tb, &ops[0])) : NULL;
            const bp_val *t = x && x->type == BP_VAL_STREAM ? bp_dict_get_resolved(doc, arena, x->u.stream.dict, "Subtype") : NULL;
            bien = t != NULL;
            if (bien && bp_val_is_name(t, "Form")) {
                ++*formularios;
            } else if (bien && bp_val_is_name(t, "Image")) {
                bien = bp_pintado_punto(p, e->ctm, 0.0, 0.0) && bp_pintado_punto(p, e->ctm, 1.0, 0.0) && bp_pintado_punto(p, e->ctm, 0.0, 1.0) &&
                       bp_pintado_punto(p, e->ctm, 1.0, 1.0);
                pinta = cierra = true;
            } else {
                bien = false;
            }
            break;
        }
        default: bien = false;
        }
        if (bien && pinta) { /* como bp_caja_trazo */
            const bp_mat m = e->ctm;
            const double medio = 0.5 * fmax(1.0, e->grosor * sqrt(m.a * m.a + m.b * m.b + m.c * m.c + m.d * m.d));
            const double margen = traza ? medio * (e->union_ == 0 ? fmax(1.5, e->inglete > 0.0 ? e->inglete : 10.0) : 1.5) + 2.0 : 0.0;
            bien = margen < 1e7;
            if (bien) bp_pintado_unir(caja, p, margen, w, h);
        }
        if (cierra) {
            p[0] = p[1] = 1e30;
            p[2] = p[3] = -1e30;
            hay = false;
        }
        n_ops = 0;
        bp_tok_buf_reset(&tb);
    }
    bp_tok_buf_free(&tb);
    return bien;
}
