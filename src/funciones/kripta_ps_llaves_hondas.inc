/* SPDX-License-Identifier: AGPL-3.0-only */
/* Funciones de tipo 4 con más de PS_LLAVES_MAX niveles de llaves (Kripta Studios). ISO 32000-1, 7.10.5, no pone tope al
 * anidamiento. Las rutas de siempre hacen un árbol y lo recorren llamándose a sí mismas, con varios KB de pila por
 * nivel; esta va del texto al código del intérprete en una pasada, con los procedimientos abiertos en el montículo.
 * Solo entra cuando ps_parse_program se ha negado por la profundidad: a los demás programas no les cuesta nada.
 * Un if o ifelse con la condición escrita (true o false) se resuelve aquí, como en ps_peep_if. */

/* Niveles de llaves del programa, sin contar los de los comentarios. */
static int ps_llaves(const uint8_t *src, size_t len) {
    int prof = 0, max = 0;
    for (size_t p = 0; p < len; p++) {
        if (src[p] == '{') { if (++prof > max) max = prof; }
        else if (src[p] == '}') { if (--prof <= 0) break; }
        else if (src[p] == '%') while (p + 1 < len && src[p + 1] != '\n' && src[p + 1] != '\r') p++;
    }
    return max;
}

typedef struct ps_abierto {
    int salto;      /* su BC_JZ o, en la segunda rama, el BC_JMP del final de la primera */
    int ini;        /* dónde empieza su código */
    int8_t cond;    /* la condición, si está escrita: 0 o 1; si no, -1 (y entonces hay saltos) */
    bool segunda;   /* rama falsa de un ifelse */
} ps_abierto;

/* El símbolo siguiente, con las reglas de ps_parse_proc. Una llave sale como PS_AST_PROC, con len 1 si abre y -1 si
 * cierra. false al acabarse el texto o si no se conoce. */
static bool ps_simbolo(const uint8_t *src, size_t len, size_t *pos, ps_ast_node *it) {
    for (;;) {
        ps_skip_ws_comments(src, len, pos);
        if (*pos >= len) return false;
        const uint8_t c = src[*pos];
        if (!ps_is_delim(c)) break;
        (*pos)++;
        if (c != '{' && c != '}') continue;
        *it = (ps_ast_node){PS_AST_PROC, c == '{' ? 1 : -1, {.items = NULL}};
        return true;
    }
    const size_t ini = *pos;
    size_t p = ini + 1;
    while (p < len && ps_char_cls[src[p]] == 0) p++;
    *pos = p;
    const char *tok = (const char *)(src + ini);
    double num = 0.0;
    ps_op_id op;
    bool es_bool = false;
    int bval = 0;
    if (ps_try_parse_number(tok, p - ini, &num)) *it = (ps_ast_node){PS_AST_NUM, 0, {.num = num}};
    else if (!ps_lookup_op(tok, p - ini, &op, &es_bool, &bval)) return false;
    else if (es_bool) *it = (ps_ast_node){PS_AST_BOOL, 0, {.bval = bval}};
    else *it = (ps_ast_node){PS_AST_OP, 0, {.op = op}};
    return true;
}

static bool ps_hondo_llena(bp_ps_prog *prog, const uint8_t *src, size_t len, ps_abierto **pila) {
    int n = 0, cap = 0;
    int junta = 0;      /* la última posición a la que va un salto: lo de antes no se puede quitar */
    size_t pos = 0;
    ps_ast_node it;
    if (!ps_simbolo(src, len, &pos, &it) || it.kind != PS_AST_PROC || it.len != 1) return false;
    while (ps_simbolo(src, len, &pos, &it)) {
        if (it.kind != PS_AST_PROC) {
            if (!is_straight_line_item(&it) || !emit_straight_item(prog, &it)) return false;
            continue;
        }
        if (it.len == 1) {
            if (n == cap) {
                cap = cap ? 2 * cap : 256;
                ps_abierto *q = (ps_abierto *)realloc(*pila, (size_t)cap * sizeof(ps_abierto));
                if (!q) return false;
                *pila = q;
            }
            const int ini = n ? (*pila)[n - 1].ini : 0, ult = prog->code_len - 1;
            ps_abierto a = {ult + 1, 0, -1, false};
            if (ult >= ini && ult >= junta && prog->code[ult].kind == BC_PUSH_BOOL) {
                a.cond = prog->code[ult].u.bval != 0;
                prog->code_len--;
            } else if (!bc_emit(prog, (bc_insn){BC_JZ, {.target = 0}})) {
                return false;
            }
            a.ini = prog->code_len;
            (*pila)[n++] = a;
            continue;
        }
        if (n == 0) return true;    /* la llave que cierra el programa */
        ps_abierto *a = &(*pila)[n - 1];
        if (a->cond == (a->segunda ? 1 : 0)) {      /* la rama que no se toma */
            prog->code_len = a->ini;
            if (junta > a->ini) junta = a->ini;
        }
        if (!ps_simbolo(src, len, &pos, &it)) return false;
        if (!a->segunda && it.kind == PS_AST_PROC && it.len == 1) {
            if (a->cond < 0) {
                if (!bc_emit(prog, (bc_insn){BC_JMP, {.target = 0}})) return false;
                prog->code[a->salto].u.target = junta = prog->code_len;
                a->salto = prog->code_len - 1;
            }
            a->ini = prog->code_len;
            a->segunda = true;
            continue;
        }
        if (it.kind != PS_AST_OP || it.u.op != (a->segunda ? PS_OP_IFELSE : PS_OP_IF)) return false;
        if (a->cond < 0) prog->code[a->salto].u.target = junta = prog->code_len;
        n--;
    }
    return false;
}

/* El programa, para el intérprete; NULL si no tiene tantos niveles o está mal escrito. */
static bp_ps_prog *ps_compila_hondo(const uint8_t *src, size_t len) {
    if (ps_llaves(src, len) <= PS_LLAVES_MAX) return NULL;
    bp_ps_prog *prog = (bp_ps_prog *)calloc(1, sizeof(bp_ps_prog));
    if (!prog) return NULL;
    ps_abierto *pila = NULL;
    const bool bien = ps_hondo_llena(prog, src, len, &pila);
    free(pila);
    if (bien) return prog;
    ps_prog_free(prog);
    return NULL;
}
