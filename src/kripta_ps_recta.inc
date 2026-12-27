/* SPDX-License-Identifier: AGPL-3.0-only */
/* Funciones de tipo 4 sin saltos (Kripta Studios, 2026-12-27). Incluido por bp_ps.c.
 *
 * El color de una tinta (Separation, DeviceN) suele ser un programa corto que casi todo lo gasta en mover la pila: `roll`, `index`, `exch`.
 * Con argumentos constantes, qué valor acaba en qué sitio no depende de la entrada: se sigue una vez al compilar, y quedan solo las
 * cuentas que llegan a la salida, las mismas y en el mismo orden que haría ps_prog_exec: el resultado es igual bit a bit. */
#define PS_RECTA_VALORES 96 /* entradas, constantes y cuentas */
#define PS_RECTA_CODIGO 1024

typedef struct ps_recta {
    int n_in, n_op, n_out;
    double v[PS_RECTA_VALORES]; /* las constantes, en su sitio */
    struct { uint8_t op, dst, a, b; } op[PS_RECTA_VALORES];
    int out[16]; /* de dónde sale cada una; -1: 0 */
} ps_recta;

typedef struct ps_recta_obra {
    ps_recta r;
    uint8_t cte[PS_RECTA_VALORES];
    int n; /* valores */
    int pila[BP_PS_STACK_MAX], sp;
} ps_recta_obra;

static bool ps_recta_meter(ps_recta_obra *o, int valor) {
    if (o->sp < BP_PS_STACK_MAX) o->pila[o->sp++] = valor; /* llena, ps_prog_exec no hace nada */
    return true;
}

static bool ps_recta_cuenta(ps_recta_obra *o, ps_op_id op, int a, int b) {
    if (o->n == PS_RECTA_VALORES) return false;
    const int k = o->r.n_op++;
    o->r.op[k].op = (uint8_t)op;
    o->r.op[k].dst = (uint8_t)o->n;
    o->r.op[k].a = (uint8_t)a;
    o->r.op[k].b = (uint8_t)b;
    o->pila[o->sp - 1] = o->n++;
    return true;
}

/* En *n, el entero de lo alto de la pila, que se quita. false: no es constante. */
static bool ps_recta_entero(ps_recta_obra *o, int *n) {
    const int v = o->pila[--o->sp];
    if (!o->cte[v]) return false;
    *n = ps_i32(o->r.v[v]);
    return true;
}

/* Una orden, como en ps_prog_exec. false: no se sabe seguir. */
static bool ps_recta_orden(ps_recta_obra *o, ps_op_id op) {
    int *p = o->pila, n, j;
    switch (op) {
    case PS_OP_ADD:
    case PS_OP_SUB:
    case PS_OP_MUL:
        if (o->sp < 2) return true;
        o->sp--;
        return ps_recta_cuenta(o, op, p[o->sp - 1], p[o->sp]);
    case PS_OP_NEG:
    case PS_OP_ABS:
        return o->sp < 1 || ps_recta_cuenta(o, op, p[o->sp - 1], 0);
    case PS_OP_CVR:
        return true;
    case PS_OP_DUP:
        return o->sp < 1 || ps_recta_meter(o, p[o->sp - 1]);
    case PS_OP_POP:
        if (o->sp >= 1) o->sp--;
        return true;
    case PS_OP_EXCH:
        if (o->sp >= 2) {
            const int t = p[o->sp - 1];
            p[o->sp - 1] = p[o->sp - 2];
            p[o->sp - 2] = t;
        }
        return true;
    case PS_OP_INDEX:
        if (o->sp < 1) return true;
        if (!ps_recta_entero(o, &n)) return false;
        return n < 0 || n >= o->sp || ps_recta_meter(o, p[o->sp - 1 - n]);
    case PS_OP_COPY:
        if (o->sp < 1) return true;
        if (!ps_recta_entero(o, &n)) return false;
        if (n > 0 && n <= o->sp && o->sp + n <= BP_PS_STACK_MAX) {
            memcpy(p + o->sp, p + o->sp - n, (size_t)n * sizeof(*p));
            o->sp += n;
        }
        return true;
    case PS_OP_ROLL:
        if (o->sp < 2) return true;
        if (!ps_recta_entero(o, &j) || !ps_recta_entero(o, &n)) return false;
        if (n > 1 && n <= o->sp) {
            int t[BP_PS_STACK_MAX];
            const int k = ((j % n) + n) % n;
            for (int i = 0; i < n; i++) t[(i + k) % n] = p[o->sp - n + i];
            memcpy(p + o->sp - n, t, (size_t)n * sizeof(*p));
        }
        return true;
    default:
        return false;
    }
}

/* Las cuentas de prog con n_in entradas y n_out salidas, o NULL. */
static ps_recta *ps_recta_hacer(const bp_ps_prog *prog, int n_in, int n_out) {
    if (prog->code_len > PS_RECTA_CODIGO || n_in < 0 || n_in > 32 || n_out < 1 || n_out > 16) return NULL;
    for (int i = 0; i < prog->code_len; i++) if (prog->code[i].kind != BC_PUSH_NUM && prog->code[i].kind != BC_OP) return NULL;
    ps_recta_obra *o = (ps_recta_obra *)calloc(1, sizeof(*o));
    if (!o) return NULL;
    bool bien = true;
    for (int i = 0; i < n_in; i++) ps_recta_meter(o, o->n++);
    for (int i = 0; i < prog->code_len && bien; i++) {
        const bc_insn *bi = &prog->code[i];
        if (bi->kind == BC_OP) {
            bien = ps_recta_orden(o, bi->u.op);
        } else if ((bien = o->n < PS_RECTA_VALORES)) {
            o->cte[o->n] = 1;
            o->r.v[o->n] = bi->u.num;
            ps_recta_meter(o, o->n++);
        }
    }
    ps_recta *r = bien ? (ps_recta *)malloc(sizeof(*r)) : NULL;
    if (r) {
        uint8_t hace_falta[PS_RECTA_VALORES] = {0};
        *r = o->r;
        r->n_in = n_in;
        r->n_out = n_out;
        const int base = o->sp >= n_out ? o->sp - n_out : 0;
        for (int i = 0; i < n_out; i++) {
            r->out[i] = base + i < o->sp ? o->pila[base + i] : -1;
            if (r->out[i] >= 0) hace_falta[r->out[i]] = 1;
        }
        int k = PS_RECTA_VALORES;
        for (int i = o->r.n_op - 1; i >= 0; i--) {
            if (!hace_falta[o->r.op[i].dst]) continue;
            hace_falta[o->r.op[i].a] = hace_falta[o->r.op[i].b] = 1;
            r->op[--k] = o->r.op[i];
        }
        r->n_op = PS_RECTA_VALORES - k;
        memmove(r->op, r->op + k, (size_t)r->n_op * sizeof(r->op[0]));
    }
    free(o);
    return r;
}

static void ps_recta_eval(const ps_recta *r, const double *in, double *out) {
    double v[PS_RECTA_VALORES];
    memcpy(v, r->v, sizeof(v));
    for (int i = 0; i < r->n_in; i++) v[i] = in[i];
    for (int i = 0; i < r->n_op; i++) {
        const double a = v[r->op[i].a], b = v[r->op[i].b];
        double x;
        switch (r->op[i].op) {
        case PS_OP_ADD: x = a + b; break;
        case PS_OP_SUB: x = a - b; break;
        case PS_OP_MUL: x = a * b; break;
        case PS_OP_NEG: x = -a; break;
        default: x = fabs(a); break;
        }
        v[r->op[i].dst] = x;
    }
    for (int i = 0; i < r->n_out; i++) out[i] = r->out[i] >= 0 ? v[r->out[i]] : 0.0;
}
