/* SPDX-License-Identifier: AGPL-3.0-only */
/* KRIPTA_F1 (Kripta Studios, 2026-12-18), parte de compilación. Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). Solo se incluye desde src/funciones/bp_ps.c bajo #if defined(KRIPTA_F1).
 *
 * Bucles de secuencias en funciones tipo 4. El PostScript de tipo 4 no tiene bucles: un programa es una lista de
 * bloques «cond {cuerpo} if» (y otras operaciones). Se resume cada forma de bloque distinta por ejecución simbólica en
 * un DAG estricto (reescrituras exactas en IEEE-754 y con la bandera de booleano del intérprete, o con una guarda que
 * se comprueba al ejecutar; ver f1_strict_*), se le da una clase y se buscan tramos periódicos de clases (periodo
 * F1_PMIN..F1_PMAX). Si el programa tiene al menos un tramo, se compila entero aquí: cada tramo es un BC_REPEAT_SEQ
 * seguido del código plano de sus bloques (lo que ejecuta quien no sabe de tramos, que se salta BC_REPEAT_SEQ), y el
 * resto, plano y sin reescrituras. Si no hay ninguno, se devuelve NULL y compila compile_proc_items.
 * La ejecución de los tramos está en kripta_ps_tramos_ejecuta.inc. */

#include <limits.h>

#if !defined(KRIPTA_R2_JIT) || !defined(KRIPTA_R2_P1) || !defined(KRIPTA_KP2_FIRM)
#error "KRIPTA_F1 va con KRIPTA_R2_JIT, KRIPTA_R2_P1 y KRIPTA_KP2_FIRM"
#endif

/* Periodo de los tramos. R2_P1 (Kripta Studios, 2026-12-19): también los de periodo 1, que así van por F2 y R2_JIT. */
#define F1_PMIN 1
#define F1_PMAX 8
#define F1_SPLIT_MAX 64

typedef struct f1_out {
    int16_t slot;
    int16_t src;        /* kind 0: registro con el valor; kind 1: hueco de origen */
    uint8_t kind;
    uint8_t flag;       /* kind 0: bandera de booleano del resultado */
    uint8_t cero;       /* kind 0: guarda de cero (ver f1_strict_*) */
} f1_out;

typedef struct f1_unit {
    int pre0, pre1, post1, body1;   /* [pre0,pre1) condición (o su factor a); [pre1,post1) resto; [post1,body1) cuerpo */
    int cond_reg;
    bool sc;                        /* condición c < a*sin|cos(...) con c >= 0: falsa si |a| <= c */
    int sc_reg;
    double sc_c;
    /* Si los dos factores son sin|cos: [pre0,preA) calcula sus argumentos y un filtro por el ángulo descarta, antes de
     * llamar a libm, los carriles en que el producto no puede pasar de c - 1e-7 (f2_angulo_keep, o la cota de R2_JIT).
     * n_tr: factores distintos (1 si es el cuadrado de uno). */
    int n_tr, preA;
    int tr_reg[2];
    uint8_t tr_cos[2];
    int n_out;
    f1_out out[BP_PS_SLOT_MAX];
    int n_nan;                      /* guardas NaN: registros que no pueden ser NaN */
    int16_t nan_reg[F1_GUARDAS_MAX];
    uint8_t cnt_on[BP_PS_SLOT_MAX]; /* por contador */
    double cnt_delta[BP_PS_SLOT_MAX];
} f1_unit;

typedef struct f1_seq {
    int P;
    uint64_t reps;
    int R, low, high, n_regs;
    int n_consts;
    double *consts;                 /* registros R .. R+n_consts-1 */
    ir_insn *insns;
    int n_insns;
    f1_unit *u;
    int n_state, state_slots[BP_PS_SLOT_MAX];
    int n_mod, mod_slots[BP_PS_SLOT_MAX];
    int n_cnt, cnt_slots[BP_PS_SLOT_MAX];
    double cnt_step[BP_PS_SLOT_MAX];
    bool cnt_int[BP_PS_SLOT_MAX];
    int skip;
    bool guardas;                   /* alguna unidad tiene guardas */
    int *vpc;                       /* código plano: comienzo de cada vuelta (reps + 1) */
    int kp2_estado;                 /* KP2_FIRM: 0 sin probar, 2 en autoprueba, 1 núcleo en flujo verificado, -1 no encaja */
    int kp2_sp;                     /* huecos de la pila con los que se sabe que X e Y no llegan a las salidas, o 0 */
    int kp2_solo;                   /* 1 + el contador, si con kp2_sp huecos las salidas solo dependen de él; o 0 */
#if BP_PS_HAVE_JIT
    void *r2_jit;                   /* R2_JIT (kripta_ps_tramos_ejecuta.inc): vueltas compiladas, o NULL */
    size_t r2_jit_cap;
    int r2_jit_w;                   /* vectores por vuelta del JIT (1 o 2) */
#endif
} f1_seq;

#if BP_PS_HAVE_JIT
static void r2_jit_compilar(f1_seq *s);
static void r2_jit_liberar(f1_seq *s);
#endif

static void f1_free_seqs(bp_ps_prog *p) {
    for (int i = 0; i < p->f1_n; i++) {
#if BP_PS_HAVE_JIT
        r2_jit_liberar(&p->f1_seqs[i]);
#endif
        free(p->f1_seqs[i].consts);
        free(p->f1_seqs[i].insns);
        free(p->f1_seqs[i].u);
        free(p->f1_seqs[i].vpc);
    }
    free(p->f1_seqs);
    p->f1_seqs = NULL;
    p->f1_n = p->f1_cap = 0;
}

/* ---- Altura de la pila: mínimo accedido y máximo, relativos a la entrada del bloque ---- */

static bool f1_int_lit(const ps_ast_node *x, int lo, int hi, int *v) {
    if (x->kind != PS_AST_NUM) return false;
    double d = x->u.num;
    if (!(d >= (double)lo && d <= (double)hi)) return false;
    int k = (int)d;
    if ((double)k != d) return false;
    *v = k;
    return true;
}

static bool f1_sim(const ps_ast_node *it, int n, int *h, int *low, int *high, int depth) {
    if (depth > 32) return false;
    for (int i = 0; i < n; i++) {
        const ps_ast_node *x = &it[i];
        if (x->kind == PS_AST_NUM || x->kind == PS_AST_BOOL) {
            (*h)++;
        } else if (x->kind == PS_AST_PROC) {
            /* {t} if o {t} {f} ifelse: saca la condición; las dos ramas tienen que acabar a la misma altura */
            bool si = i + 1 < n && it[i + 1].kind == PS_AST_OP && it[i + 1].u.op == PS_OP_IF;
            bool sino = !si && i + 2 < n && it[i + 1].kind == PS_AST_PROC && it[i + 2].kind == PS_AST_OP &&
                        it[i + 2].u.op == PS_OP_IFELSE;
            if (!si && !sino) return false;
            if (*h - 1 < *low) *low = *h - 1;
            (*h)--;
            int ht = *h, hf = *h;
            if (!f1_sim(x->u.items, x->len, &ht, low, high, depth + 1)) return false;
            if (sino && !f1_sim(it[i + 1].u.items, it[i + 1].len, &hf, low, high, depth + 1)) return false;
            if (ht != hf) return false;
            *h = ht;
            i += si ? 1 : 2;
        } else if (x->kind == PS_AST_OP) {
            int need = 0, d = 0, k = 0, k2 = 0;
            switch (x->u.op) {
                case PS_OP_ABS: case PS_OP_CEILING: case PS_OP_COS: case PS_OP_CVI: case PS_OP_CVR:
                case PS_OP_FLOOR: case PS_OP_LN: case PS_OP_LOG: case PS_OP_NEG: case PS_OP_ROUND:
                case PS_OP_SIN: case PS_OP_SQRT: case PS_OP_TRUNCATE: case PS_OP_NOT:
                    need = 1; break;
                case PS_OP_POP: need = 1; d = -1; break;
                case PS_OP_DUP: need = 1; d = 1; break;
                case PS_OP_EXCH: need = 2; break;
                case PS_OP_INDEX:
                    if (i < 1 || !f1_int_lit(&it[i - 1], 0, BP_PS_STACK_MAX - 2, &k)) return false;
                    if (*h - 1 < *low) *low = *h - 1;
                    (*h)--;
                    if (*h - (k + 1) < *low) *low = *h - (k + 1);
                    (*h)++;
                    goto alto;
                case PS_OP_COPY:
                    if (i < 1 || !f1_int_lit(&it[i - 1], 0, BP_PS_STACK_MAX / 2, &k)) return false;
                    if (*h - 1 < *low) *low = *h - 1;
                    (*h)--;
                    if (k > 0 && *h - k < *low) *low = *h - k;
                    *h += k;
                    goto alto;
                case PS_OP_ROLL:
                    if (i < 2 || !f1_int_lit(&it[i - 2], 0, BP_PS_STACK_MAX, &k) ||
                        !f1_int_lit(&it[i - 1], -1000000, 1000000, &k2)) return false;
                    if (*h - 2 < *low) *low = *h - 2;
                    *h -= 2;
                    if (k > 1 && *h - k < *low) *low = *h - k;
                    goto alto;
                case PS_OP_IF: case PS_OP_IFELSE:
                    return false;
                default:
                    need = 2; d = -1; break;   /* binarios */
            }
            if (*h - need < *low) *low = *h - need;
            *h += d;
        } else {
            return false;
        }
alto:
        if (*h > *high) *high = *h;
    }
    return true;
}

/* Guardas de cero: -(p + -q) y -p + q (el nodo de f1_cero) solo difieren en el signo de un resultado cero.
 * Esa diferencia sigue siendo solo de signo de cero tras -, +, *, / (numerador), sqrt, sin, floor, ceiling,
 * truncate, cvi (que es trunc) y select (valores), y desaparece en abs, cos, round, idiv, mod, ln, log, / (divisor)
 * y las comparaciones (+0 = -0; las de PostScript no la ven). Un hueco de salida que la arrastra lleva guarda: si sale
 * cero, el ejecutor rehace la vuelta. En exp y atan sí se vería (pow(-0, -1) = -inf; atan(0, -0) = 180): no se
 * admite. Devuelve 1 si el valor de id puede llevar el signo cambiado; *mal si llega a exp o atan. */
static int f1_cero_visita(const sym_dag *d, int id, uint8_t *est, bool *mal, int prof) {
    if (id < 0 || *mal) return 0;
    if (est[id]) return est[id] - 1;
    if (prof > 4096) { *mal = true; return 0; }
    const dag_node *n = &d->nodes[id];
    int t = 0;
    for (int k = 0; k < d->f1_n_cero; k++) t |= d->f1_cero[k] == id;
    if (n->op != DAG_CONST && n->op != DAG_SLOT) {
        int ta = f1_cero_visita(d, n->a, est, mal, prof + 1);
        int tb = (n->op >= DAG_ADD && n->op <= DAG_SELECT) ? f1_cero_visita(d, n->b, est, mal, prof + 1) : 0;
        int tc = (n->op == DAG_SELECT) ? f1_cero_visita(d, n->c, est, mal, prof + 1) : 0;
        switch (n->op) {
            case DAG_NEG: case DAG_SQRT: case DAG_SIN: case DAG_FLOOR: case DAG_CEIL: case DAG_TRUNC:
            case DAG_CVI:
                t |= ta; break;
            case DAG_ADD: case DAG_MUL:
                t |= ta | tb; break;
            case DAG_DIV:
                t |= ta; break;
            case DAG_SELECT:
                t |= tb | tc; break;
            case DAG_ABS: case DAG_COS: case DAG_ROUND: case DAG_IDIV: case DAG_MOD:
            case DAG_LN: case DAG_LOG: case DAG_EQ: case DAG_LT: case DAG_LE: case DAG_LNOT:
                break;
            default:
                if (ta | tb | tc) *mal = true;
                break;
        }
    }
    est[id] = (uint8_t)(t + 1);
    return t;
}

/* Pasa las guardas del DAG al resumen; false si alguna no se puede vigilar (entonces se resume sin guardas). La de un hueco que se
 * queda como está no tiene salida en la que mirarla: la comprueba f1_summarize. */
static bool f1_guardas_resumen(const sym_dag *dag, if_summary *sum) {
    for (int k = 0; k < dag->f1_n_nan; k++) {
        int x = dag->f1_nan[k], dup = 0;
        for (int i = 0; i < sum->n_nan; i++) dup |= sum->nan_nodes[i] == x;
        if (!dup) sum->nan_nodes[sum->n_nan++] = x;
    }
    if (dag->f1_n_cero == 0) return true;
    if (dag->f1_cero_lleno) return false;
    uint8_t *est = (uint8_t *)calloc((size_t)dag->len, 1);
    if (!est) return false;
    bool mal = false;
    f1_cero_visita(dag, sum->cond_expr, est, &mal, 0);
    for (int j = 0; j < sum->K; j++) {
        if (!f1_cero_visita(dag, sum->out_exprs[j], est, &mal, 0)) continue;
        const dag_node *n = &dag->nodes[sum->out_exprs[j]];
        if (n->op == DAG_SLOT && n->a == j) continue;
        sum->cero_slots |= 1ull << j;
    }
    free(est);
    return !mal;
}

/* Resumen de un trozo de programa [items, items + len) que acaba en if o ifelse, por su efecto y no por cómo está
 * escrito: se ejecuta simbólicamente entero (DAG estricto, con DAG_SELECT para los if/ifelse) y es un bloque si deja
 * la pila a la misma altura y cada hueco que cambia es select(c, x, hueco) con la misma condición c (o todos
 * select(c, hueco, x), y entonces la condición es not c, con c booleana). Así {A} if, {A} {} ifelse, c not {} {A}
 * ifelse o {A true {B} if} if dan el mismo bloque. Devuelve 1 si es un bloque, 2 si no cambia ningún hueco (un
 * trozo neutro, como true {} if) y 0 si no es ni lo uno ni lo otro. */
static int f1_resumen_tramo(sym_dag *dag, const ps_ast_node *items, int len, if_summary *out) {
    sym_state st;
    if (!sym_init(&st, dag, 8) || !sym_exec_items(&st, items, len, 0) || st.sp != st.base_depth) return 0;
    int cond = -1, K = 0;
    bool neg = false;
    for (int j = 0; j < st.base_depth; j++) {
        int x = st.stk[st.sp - 1 - j], h = dag_slot(dag, j);
        if (h < 0) return 0;
        if (x == h) continue;
        const dag_node *n = &dag->nodes[x];
        if (n->op != DAG_SELECT || j >= BP_PS_SLOT_MAX || (n->b != h && n->c != h)) return 0;
        bool ng = n->b == h;
        if (cond < 0) {
            cond = n->a;
            neg = ng;
        } else if (cond != n->a || neg != ng) {
            return 0;
        }
        K = j + 1;
    }
    if (cond < 0) return 2;
    for (int j = 0; j < K; j++) {
        int x = st.stk[st.sp - 1 - j], h = dag_slot(dag, j);
        if (h < 0) return 0;
        out->out_exprs[j] = (x == h) ? h : neg ? dag->nodes[x].c : dag->nodes[x].b;
        if (dag->nodes[out->out_exprs[j]].tiene_sel) return 0;
    }
    if (neg) {
        if (!dag->nodes[cond].is_bool) return 0;
        cond = dag_make_unary(dag, DAG_LNOT, cond);
        if (cond < 0) return 0;
    }
    if (dag->nodes[cond].tiene_sel) return 0;
    out->cond_expr = cond;
    out->K = K;
    out->n_nan = 0;
    out->cero_slots = 0;
    int max_slot = K;
    if ((int)dag->nodes[cond].max_slot > max_slot) max_slot = dag->nodes[cond].max_slot;
    for (int j = 0; j < K; j++) {
        if ((int)dag->nodes[out->out_exprs[j]].max_slot > max_slot) max_slot = dag->nodes[out->out_exprs[j]].max_slot;
    }
    if (max_slot > BP_PS_SLOT_MAX) return 0;
    out->max_slot_read = max_slot;
    uint64_t fp = hash_mix64((uint64_t)K * 0x9e3779b97f4a7c15ULL ^ (uint64_t)(uint32_t)cond);
    for (int j = 0; j < K; j++) fp = hash_mix64(fp ^ (uint64_t)(uint32_t)out->out_exprs[j]);
    out->fingerprint = fp;
    return 1;
}

/* El hueco j se queda como está en el resumen s, de resultado r (1 bloque, 2 neutro). */
static bool f1_hueco_igual(const sym_dag *d, const if_summary *s, int r, int j) {
    if (r == 2 || j >= s->K) return true;
    const dag_node *n = &d->nodes[s->out_exprs[j]];
    return n->op == DAG_SLOT && n->a == j;
}

/* Resumen estricto del trozo [cs,e). Primero con las reescrituras con guarda (así las formas equivalentes de un
 * mismo paso dan la misma clase) y, si no se pueden vigilar, sin ellas. Tampoco se puede si un hueco apuntado en f1_cero parece
 * quedarse como está y sin ellas cambia (x 0 add), o si sin ellas no sale un bloque (c {A} {0 add} ifelse): la guarda solo se mira en
 * las salidas de las vueltas que cumplen la condición. 1 bloque, 2 neutro, 0 ninguno. */
static int f1_summarize(sym_dag *dag, const ps_ast_node *items, int cs, int e, if_summary *sum, int *low, int *high) {
    dag->f1_strict = true;
    dag->f1_sel = true;
    dag->f1_bad = false;
    dag->f1_guardas = true;
    dag->f1_n_nan = dag->f1_n_cero = 0;
    dag->f1_cero_lleno = false;
    int r = f1_resumen_tramo(dag, items + cs, e - cs, sum);
    if (r == 0 || dag->f1_bad) return 0;
    bool vale = r == 2 ? !dag->f1_cero_lleno : f1_guardas_resumen(dag, sum), hueco = false;
    for (int k = 0; k < dag->f1_n_cero; k++) hueco |= dag->nodes[dag->f1_cero[k]].op == DAG_SLOT;
    if (!vale || hueco) {
        if_summary exacto;
        dag->f1_guardas = false;
        const int re = f1_resumen_tramo(dag, items + cs, e - cs, &exacto);
        if (re == 0 || dag->f1_bad) return 0;
        for (int k = 0; vale && k < dag->f1_n_cero; k++) {
            const dag_node *n = &dag->nodes[dag->f1_cero[k]];
            if (n->op == DAG_SLOT && f1_hueco_igual(dag, sum, r, n->a)) vale = f1_hueco_igual(dag, &exacto, re, n->a);
        }
        if (!vale) {
            *sum = exacto;
            r = re;
        }
    }
    int h = 0, lo = 0, hi = 0;
    if (!f1_sim(items + cs, e - cs, &h, &lo, &hi, 0) || h != 0) return 0;
    if (r == 1 && (sum->max_slot_read > BP_PS_SLOT_MAX || sum->K > BP_PS_SLOT_MAX)) return 0;
    *low = lo;
    *high = hi;
    return r;
}

/* ---- Bloques de una lista de items, con su clase ---- */

/* Trozo que acaba en if o ifelse: prefijo plano [s,cs) y bloque [cs,e), con el procedimiento del if o el primero
 * del ifelse en p; otro: [s,e) con p = -1. */
typedef struct f1_piece {
    int s, cs, p, e;
    int cls;            /* clase del bloque, -1 o F1_NEUTRO */
    int low, high;
    int igual;          /* trozo anterior con los mismos items (KP3_TEXTO), o -1 */
} f1_piece;

#define F1_NEUTRO (-2)  /* trozo que no cambia la pila (ver f1_resumen_tramo) */

typedef struct f1_memo {
    uint64_t h;
    const ps_ast_node *c;   /* el trozo [s,e) */
    int clen;
    int split;          /* desde p hacia atrás: cs = p - split */
    int cls, low, high;
    bool used;
} f1_memo;

typedef struct f1_cc {
    sym_dag dag;
    if_summary *cls;
    int n_cls, cap_cls;
    f1_memo *memo;
    int memo_cap, memo_n;
} f1_cc;

/* Clase de un resumen; las guardas de la clase son la unión de las de sus formas. */
static int f1_class_of(f1_cc *cc, const if_summary *s) {
    for (int i = 0; i < cc->n_cls; i++) {
        if_summary *c = &cc->cls[i];
        if (!summaries_equal(c, s)) continue;
        int nan[F1_GUARDAS_MAX], n = c->n_nan;
        memcpy(nan, c->nan_nodes, sizeof nan);
        for (int k = 0; k < s->n_nan; k++) {
            int dup = 0;
            for (int q = 0; q < n; q++) dup |= nan[q] == s->nan_nodes[k];
            if (dup) continue;
            if (n >= F1_GUARDAS_MAX) return -1;
            nan[n++] = s->nan_nodes[k];
        }
        memcpy(c->nan_nodes, nan, sizeof nan);
        c->n_nan = n;
        c->cero_slots |= s->cero_slots;
        return i;
    }
    if (cc->n_cls >= 4096) return -1;
    if (cc->n_cls >= cc->cap_cls) {
        int nc = cc->cap_cls ? cc->cap_cls * 2 : 16;
        if_summary *n = (if_summary *)realloc(cc->cls, (size_t)nc * sizeof(if_summary));
        if (!n) return -1;
        cc->cls = n;
        cc->cap_cls = nc;
    }
    cc->cls[cc->n_cls] = *s;
    return cc->n_cls++;
}

static bool f1_memo_grow(f1_cc *cc) {
    int nc = cc->memo_cap ? cc->memo_cap * 2 : 1024;
    f1_memo *n = (f1_memo *)calloc((size_t)nc, sizeof(f1_memo));
    if (!n) return false;
    for (int i = 0; i < cc->memo_cap; i++) {
        if (!cc->memo[i].used) continue;
        int k = (int)(cc->memo[i].h & (uint64_t)(nc - 1));
        while (n[k].used) k = (k + 1) & (nc - 1);
        n[k] = cc->memo[i];
    }
    free(cc->memo);
    cc->memo = n;
    cc->memo_cap = nc;
    return true;
}

static void f1_classify(f1_cc *cc, const ps_ast_node *items, f1_piece *pc) {
    pc->cls = -1;
    pc->cs = pc->s;
    const ps_ast_node *c = items + pc->s;
    int clen = pc->e - pc->s, pre = pc->p - pc->s;
    uint64_t h = ast_slice_hash(c, clen);
    if ((cc->memo_n + 1) * 2 > cc->memo_cap && !f1_memo_grow(cc)) return;
    int k = (int)(h & (uint64_t)(cc->memo_cap - 1));
    while (cc->memo[k].used) {
        f1_memo *m = &cc->memo[k];
        if (m->h == h && ast_slice_eq(m->c, m->clen, c, clen)) {
            pc->cls = m->cls;
            pc->cs = pc->p - m->split;
            pc->low = m->low;
            pc->high = m->high;
            return;
        }
        k = (k + 1) & (cc->memo_cap - 1);
    }
    f1_memo nm = {h, c, clen, 0, -1, 0, 0, true};
    if_summary sum;
    int lo = 0, hi = 0;
    int dl = 0;
    bool est = estimate_straight_delta(c, pre, &dl);
    int r = (!est || dl == 1) ? f1_summarize(&cc->dag, items, pc->s, pc->e, &sum, &lo, &hi) : 0;
    if (r != 0) {
        nm.split = pre;
        nm.cls = (r == 1) ? f1_class_of(cc, &sum) : F1_NEUTRO;
    } else if (pre > 1 && est && dl != 1) {
        /* Prefijo con preparación: el bloque es el sufijo más corto que lo es. */
        int cmin = (pre > F1_SPLIT_MAX) ? pc->p - F1_SPLIT_MAX : pc->s + 1;
        for (int cs = pc->p - 1; cs >= cmin; cs--) {
            int d2 = 0;
            if (!estimate_straight_delta(items + cs, pc->p - cs, &d2) || d2 != 1) continue;
            if (f1_summarize(&cc->dag, items, cs, pc->e, &sum, &lo, &hi) == 1) {
                nm.split = pc->p - cs;
                nm.cls = f1_class_of(cc, &sum);
                break;
            }
        }
    }
    nm.low = lo;
    nm.high = hi;
    cc->memo[k] = nm;
    cc->memo_n++;
    pc->cls = nm.cls;
    pc->cs = (nm.cls >= 0 || nm.cls == F1_NEUTRO) ? pc->p - nm.split : pc->s;
    pc->low = lo;
    pc->high = hi;
}

/* ---- Emisión plana: la semántica del intérprete, sin reescrituras ---- */

static bool f1_plain(bp_ps_prog *prog, const ps_ast_node *items, int len, int depth) {
    if (depth > 64) return false;
    for (int i = 0; i < len; i++) {
        const ps_ast_node *it = &items[i];
        if (it->kind != PS_AST_PROC) {
            if (it->kind == PS_AST_OP && (it->u.op == PS_OP_IF || it->u.op == PS_OP_IFELSE)) return false;
            if (!emit_straight_item(prog, it)) return false;
            continue;
        }
        if (i + 1 < len && items[i + 1].kind == PS_AST_OP && items[i + 1].u.op == PS_OP_IF) {
            int jz = prog->code_len;
            if (!bc_emit(prog, (bc_insn){BC_JZ, {.target = 0}})) return false;
            if (!f1_plain(prog, it->u.items, it->len, depth + 1)) return false;
            prog->code[jz].u.target = prog->code_len;
            i += 1;
            continue;
        }
        if (i + 2 < len && items[i + 1].kind == PS_AST_PROC &&
            items[i + 2].kind == PS_AST_OP && items[i + 2].u.op == PS_OP_IFELSE) {
            int jz = prog->code_len;
            if (!bc_emit(prog, (bc_insn){BC_JZ, {.target = 0}})) return false;
            if (!f1_plain(prog, it->u.items, it->len, depth + 1)) return false;
            int jmp = prog->code_len;
            if (!bc_emit(prog, (bc_insn){BC_JMP, {.target = 0}})) return false;
            prog->code[jz].u.target = prog->code_len;
            if (!f1_plain(prog, items[i + 1].u.items, items[i + 1].len, depth + 1)) return false;
            prog->code[jmp].u.target = prog->code_len;
            i += 2;
            continue;
        }
        return false;
    }
    return true;
}

/* ---- Construcción de un tramo ---- */

static bool f1_is_trig(const sym_dag *d, int id) {
    return d->nodes[id].op == DAG_SIN || d->nodes[id].op == DAG_COS;
}

static int f1_build_seq(f1_cc *cc, bp_ps_prog *prog, const int *cls, int P, uint64_t reps, int low, int high) {
    const sym_dag *dag = &cc->dag;
    const if_summary *T[F1_PMAX];
    int R = 0;
    for (int r = 0; r < P; r++) {
        T[r] = &cc->cls[cls[r]];
        if (T[r]->max_slot_read > R) R = T[r]->max_slot_read;
        if (T[r]->K > R) R = T[r]->K;
    }
    if (R <= 0 || R > BP_PS_SLOT_MAX) return -1;

    bool modified[BP_PS_SLOT_MAX] = {0}, used_other[BP_PS_SLOT_MAX] = {0}, counter[BP_PS_SLOT_MAX] = {0};
    uint8_t *vis = (uint8_t *)calloc((size_t)dag->len + 1, 1);
    if (!vis) return -1;
    for (int r = 0; r < P; r++) {
        memset(vis, 0, (size_t)dag->len + 1);
        mark_slots_used(dag, T[r]->cond_expr, -1, vis, used_other);
        for (int j = 0; j < T[r]->K; j++) {
            memset(vis, 0, (size_t)dag->len + 1);
            mark_slots_used(dag, T[r]->out_exprs[j], j, vis, used_other);
            const dag_node *on = &dag->nodes[T[r]->out_exprs[j]];
            if (!(on->op == DAG_SLOT && on->a == j)) modified[j] = true;
        }
    }
    f1_seq sq;
    memset(&sq, 0, sizeof(sq));
    sq.P = P;
    sq.reps = reps;
    sq.R = R;
    sq.low = low;
    sq.high = high;
    for (int j = 0; j < R; j++) {
        if (!modified[j]) continue;
        bool cnt = !used_other[j];
        double step = 0.0;
        bool isint = true;
        for (int r = 0; cnt && r < P; r++) {
            if (j >= T[r]->K) continue;
            const dag_node *on = &dag->nodes[T[r]->out_exprs[j]];
            if (on->op == DAG_SLOT && on->a == j) continue;
            if (on->op != DAG_ADD) { cnt = false; break; }
            const dag_node *na = &dag->nodes[on->a], *nb = &dag->nodes[on->b];
            double dlt;
            if (na->op == DAG_SLOT && na->a == j && nb->op == DAG_CONST) dlt = nb->cval;
            else if (nb->op == DAG_SLOT && nb->a == j && na->op == DAG_CONST) dlt = na->cval;
            else { cnt = false; break; }
            if (!isfinite(dlt)) { cnt = false; break; }
            step += fabs(dlt);
            if (floor(dlt) != dlt) isint = false;
        }
        if (cnt) {
            counter[j] = true;
            sq.cnt_step[sq.n_cnt] = step;
            sq.cnt_int[sq.n_cnt] = isint;
            sq.cnt_slots[sq.n_cnt++] = j;
        } else {
            sq.state_slots[sq.n_state++] = j;
        }
        sq.mod_slots[sq.n_mod++] = j;
    }

    ir_builder b;
    memset(&b, 0, sizeof(b));
    b.dag = dag;
    b.R = R;
    b.node_reg = (int *)malloc((size_t)dag->len * sizeof(int));
    sq.u = (f1_unit *)calloc((size_t)P, sizeof(f1_unit));
    bool ok = b.node_reg && sq.u;
    memset(vis, 0, (size_t)dag->len + 1);
    for (int r = 0; ok && r < P; r++) {
        ok = ir_collect_consts(&b, T[r]->cond_expr, vis);
        for (int j = 0; ok && j < T[r]->K; j++) {
            if (!counter[j]) ok = ir_collect_consts(&b, T[r]->out_exprs[j], vis);
        }
    }
    b.next_reg = R + b.n_consts;
    if (b.next_reg >= BP_PS_IR_REGS_MAX) ok = false;
    for (int r = 0; ok && r < P; r++) {
        f1_unit *u = &sq.u[r];
        for (int i = 0; i < dag->len; i++) b.node_reg[i] = -1;
        u->pre0 = b.n_insns;
        int ce = T[r]->cond_expr;
        const dag_node *cn = &dag->nodes[ce];
        int pn = -1;
        if (cn->op == DAG_LT && dag->nodes[cn->a].op == DAG_CONST &&
            dag->nodes[cn->a].cval >= 0.0 && isfinite(dag->nodes[cn->a].cval) &&
            dag->nodes[cn->b].op == DAG_MUL) {
            const dag_node *mn = &dag->nodes[cn->b];
            if (f1_is_trig(dag, mn->b) && mn->a != mn->b) pn = mn->a;
            else if (f1_is_trig(dag, mn->a)) pn = mn->b;
        }
        if (pn >= 0) {
            const dag_node *mn = &dag->nodes[cn->b];
            int tr[2], nt = 0;
            if (f1_is_trig(dag, mn->a)) tr[nt++] = mn->a;
            if (f1_is_trig(dag, mn->b) && mn->b != mn->a) tr[nt++] = mn->b;
            if (nt == 2 || (nt == 1 && mn->a == mn->b)) {
                for (int t = 0; ok && t < nt; t++) {
                    u->tr_reg[t] = ir_emit_node(&b, dag->nodes[tr[t]].a);
                    u->tr_cos[t] = dag->nodes[tr[t]].op == DAG_COS;
                    if (u->tr_reg[t] < 0) ok = false;
                }
                if (!ok) break;
                u->n_tr = nt;
            }
            u->preA = b.n_insns;
            u->sc = true;
            u->sc_c = dag->nodes[cn->a].cval;
            u->sc_reg = ir_emit_node(&b, pn);
            if (u->sc_reg < 0) { ok = false; break; }
        }
        u->pre1 = b.n_insns;
        u->cond_reg = ir_emit_node(&b, ce);
        if (u->cond_reg < 0) { ok = false; break; }
        if (!u->sc) u->pre1 = b.n_insns;
        u->post1 = b.n_insns;
        int c = 0;
        for (int j = 0; j < R; j++) {
            if (!counter[j]) continue;
            if (j < T[r]->K) {
                const dag_node *on = &dag->nodes[T[r]->out_exprs[j]];
                if (!(on->op == DAG_SLOT && on->a == j)) {
                    const dag_node *na = &dag->nodes[on->a];
                    u->cnt_on[c] = 1;
                    u->cnt_delta[c] = (na->op == DAG_CONST) ? na->cval : dag->nodes[on->b].cval;
                }
            }
            c++;
        }
        for (int j = 0; ok && j < T[r]->K; j++) {
            if (counter[j]) continue;
            int on_id = T[r]->out_exprs[j];
            const dag_node *on = &dag->nodes[on_id];
            if (on->op == DAG_SLOT && on->a == j) continue;
            f1_out o;
            o.slot = (int16_t)j;
            if (on->op == DAG_SLOT) {
                if (on->a < 0 || on->a >= R) { ok = false; break; }
                o.kind = 1;
                o.src = (int16_t)on->a;
                o.flag = 0;
            } else {
                int rr = ir_emit_node(&b, on_id);
                /* El ejecutor copia las salidas kind 0 sin pasar por tmp: deben ser temporales. */
                if (rr < R) { ok = false; break; }
                o.kind = 0;
                o.src = (int16_t)rr;
                o.flag = on->is_bool ? 1 : 0;
            }
            o.cero = (uint8_t)((T[r]->cero_slots >> j) & 1u);
            if (o.cero) sq.guardas = true;
            u->out[u->n_out++] = o;
        }
        /* Un contador no lleva guarda (su salida la calcula el ejecutor, no el IR). */
        for (int j = 0; ok && j < T[r]->K; j++) if (counter[j] && ((T[r]->cero_slots >> j) & 1u)) ok = false;
        for (int g = 0; ok && g < T[r]->n_nan; g++) {
            int rg = b.node_reg[T[r]->nan_nodes[g]];
            if (rg < 0 || (rg >= R && rg < R + b.n_consts)) continue;   /* no se usa en la unidad, o constante */
            u->nan_reg[u->n_nan++] = (int16_t)rg;
            sq.guardas = true;
        }
        /* El filtro sc descarta un carril sin calcular la condición si |pn| <= c, pero el otro factor puede ser NaN
         * (sin de un infinito) y entonces la guarda no se vería: con guardas NaN, la condición se calcula siempre.
         * Con n_tr no hace falta: el filtro solo descarta ángulos finitos (senos finitos). */
        if (u->n_nan > 0 && u->sc && !u->n_tr) { u->sc = false; u->pre1 = u->post1; }
        u->body1 = b.n_insns;
        if (b.next_reg >= BP_PS_IR_REGS_MAX) ok = false;
    }
    free(vis);
    free(b.node_reg);
    if (!ok) {
        free(b.consts);
        free(b.insns);
        free(sq.u);
        return -1;
    }
    sq.n_consts = b.n_consts;
    sq.consts = b.consts;
    sq.insns = b.insns;
    sq.n_insns = b.n_insns;
    sq.n_regs = b.next_reg;
#if BP_PS_HAVE_JIT
    r2_jit_compilar(&sq);
#endif
    if (prog->f1_n >= prog->f1_cap) {
        int nc = prog->f1_cap ? prog->f1_cap * 2 : 4;
        f1_seq *ns = (f1_seq *)realloc(prog->f1_seqs, (size_t)nc * sizeof(f1_seq));
        if (!ns) {
#if BP_PS_HAVE_JIT
            r2_jit_liberar(&sq);
#endif
            free(sq.consts);
            free(sq.insns);
            free(sq.u);
            return -1;
        }
        prog->f1_seqs = ns;
        prog->f1_cap = nc;
    }
    prog->f1_seqs[prog->f1_n] = sq;
    return prog->f1_n++;
}

/* Cota del código plano: una instrucción por elemento y una más por procedimiento. */
static size_t f1_count_items(const ps_ast_node *items, int len, int depth) {
    size_t n = (size_t)len;
    if (depth > 64) return n;
    for (int i = 0; i < len; i++) {
        if (items[i].kind == PS_AST_PROC) n += 1 + f1_count_items(items[i].u.items, items[i].len, depth + 1);
    }
    return n;
}

/* Reserva de una vez el código de prog (vacío), con esa cota más extra: en programas grandes, crecer doblando se va en
 * copias. Si no se puede, bc_emit crece solo. */
static void f1_reserve_code(bp_ps_prog *prog, const ps_ast_node *items, int len, size_t extra) {
    size_t cap = f1_count_items(items, len, 0) + extra;
    if (cap >= (size_t)INT_MAX / 2) return;
    prog->code = (bc_insn *)malloc(cap * sizeof(bc_insn));
    if (prog->code) prog->code_cap = (int)cap;
}

/* Corta los items [i, len) en trozos; devuelve cuántos (como mucho cap). */
static int f1_trocear(const ps_ast_node *items, int i, int len, f1_piece *pcs, int cap) {
    int np = 0;
    while (i < len && np < cap) {
        int j = i;
        while (j < len && is_straight_line_item(&items[j])) j++;
        int e = -1;
        if (j + 1 < len && items[j].kind == PS_AST_PROC && items[j + 1].kind == PS_AST_OP && items[j + 1].u.op == PS_OP_IF) {
            e = j + 2;
        } else if (j + 2 < len && items[j].kind == PS_AST_PROC && items[j + 1].kind == PS_AST_PROC &&
                   items[j + 2].kind == PS_AST_OP && items[j + 2].u.op == PS_OP_IFELSE) {
            e = j + 3;
        }
        if (e >= 0) {
            pcs[np++] = (f1_piece){i, i, j, e, -1, 0, 0, -1};
            i = e;
            continue;
        }
        e = (j < len) ? j + 1 : j;   /* procedimiento suelto u operador if/ifelse sin procedimientos: lo decide f1_plain */
        pcs[np++] = (f1_piece){i, i, -1, e, -1, 0, 0, -1};
        i = e;
    }
    return np;
}

/* ---- Compilación F1 de un programa: NULL si no hay ningún tramo de periodo >= 2 ---- */

/* Los np trozos de pcs, en orden (los cambia). Sin plano no escribe el código plano de los tramos (f1_sin_plano). */
static bp_ps_prog *f1_compile_trozos(const ps_ast_node *items, int len, f1_piece *pcs, int np, bool plano) {
    f1_cc cc;
    memset(&cc, 0, sizeof(cc));
    dag_init(&cc.dag);
    cc.dag.f1_strict = true;
    bool neutro = false;
    for (int k = 0; k < np; k++) {
        if (pcs[k].igual >= 0) pcs[k] = pcs[pcs[k].igual];
        else if (pcs[k].p >= 0) f1_classify(&cc, items, &pcs[k]);
        neutro |= pcs[k].cls == F1_NEUTRO;
    }
    /* Un trozo neutro (true {} if, false {pop} if...) va con el siguiente: el resumen de los dos es el del siguiente. */
    int nq = 0;
    for (int k = 0; k < np; k++) {
        f1_piece pc = pcs[k];
        while (pc.cls == F1_NEUTRO && k + 1 < np && pcs[k + 1].p >= 0) {
            f1_piece m = {pc.s, pc.s, pcs[k + 1].p, pcs[k + 1].e, -1, 0, 0, -1};
            f1_classify(&cc, items, &m);
            if (m.cls == -1) break;
            pc = m;
            k++;
        }
        if (pc.cls == F1_NEUTRO) pc.cls = -1;
        pcs[nq++] = pc;
    }
    np = nq;

    /* Tramos: el de más bloques en cada punto (periodo menor si empatan). */
    int *seq_P = (int *)calloc((size_t)np + 1, sizeof(int));
    int *seq_n = (int *)calloc((size_t)np + 1, sizeof(int));
    uint8_t *en_tramo = (uint8_t *)calloc((size_t)np + 1, 1);
    bool hay_tramo = false;
    for (int k = 0; seq_P && seq_n && k < np;) {
        if (pcs[k].p < 0 || pcs[k].cls < 0) { k++; continue; }
        int bestP = 0, bestN = 0;
        for (int P = 1; P <= F1_PMAX; P++) {
            int m = 1;
            while (k + m < np && pcs[k + m].p >= 0 && pcs[k + m].cls >= 0 && pcs[k + m].cs == pcs[k + m].s &&
                   (m < P || pcs[k + m].cls == pcs[k + (m % P)].cls)) m++;
            int reps = m / P;
            if (reps >= 4 && reps * P >= 16 && reps * P > bestN) { bestN = reps * P; bestP = P; }
        }
        if (bestP > 0) {
            seq_P[k] = bestP;
            seq_n[k] = bestN;
            if (bestP >= F1_PMIN) hay_tramo = true;
            k += bestN;
        } else {
            k++;
        }
    }

    bp_ps_prog *prog = NULL;
    /* Juntar un trozo neutro con el siguiente pide items seguidos, y con trozos repetidos no lo son. */
    bool ok = hay_tramo && en_tramo && (plano || !neutro);
    if (ok) {
        prog = (bp_ps_prog *)calloc(1, sizeof(bp_ps_prog));
        ok = prog != NULL;
        if (ok) {
            prog->f1_mode = 1;
            prog->f1_sin_plano = !plano;
            if (plano) f1_reserve_code(prog, items, len, 2 * (size_t)np + 16);
        }
    }
    for (int k = 0; ok && k < np;) {
        f1_piece *pc = &pcs[k];
        if (seq_n[k] > 0) {
            int P = seq_P[k], n = seq_n[k];
            int cl[F1_PMAX];
            int lo = 0, hi = 0;
            for (int r = 0; r < P; r++) cl[r] = pcs[k + r].cls;
            for (int q = 0; q < n; q++) {
                if (pcs[k + q].low < lo) lo = pcs[k + q].low;
                if (pcs[k + q].high > hi) hi = pcs[k + q].high;
            }
            ok = f1_plain(prog, items + pc->s, pc->cs - pc->s, 0);
            int idx = ok ? f1_build_seq(&cc, prog, cl, P, (uint64_t)(n / P), lo, hi) : -1;
            int *vpc = NULL;
            if (idx >= 0) {
                if (plano) vpc = (int *)malloc((size_t)(n / P + 1) * sizeof(int));
                ok = (vpc || !plano) && bc_emit(prog, (bc_insn){BC_REPEAT_SEQ, {.repeat_idx = idx}});
            }
            ok = ok && (plano || idx >= 0);
            for (int q = 0; ok && plano && q < n; q++) {
                const f1_piece *u = &pcs[k + q];
                if (vpc && q % P == 0) vpc[q / P] = prog->code_len;
                ok = f1_plain(prog, items + u->cs, u->e - u->cs, 0);
            }
            if (vpc) vpc[n / P] = prog->code_len;
            if (idx >= 0) prog->f1_seqs[idx].vpc = vpc;
            if (ok && idx >= 0) prog->f1_seqs[idx].skip = prog->code_len;
            for (int q = 0; idx >= 0 && q < n; q++) en_tramo[k + q] = 1;
            k += n;
            continue;
        }
        ok = f1_plain(prog, items + pc->s, pc->e - pc->s, 0);
        k++;
    }
    if (prog) {
        for (int k = 0; k < np; k++) {
            prog->f1_bloques += pcs[k].p >= 0;
            prog->f1_plano += pcs[k].p >= 0 && !en_tramo[k];
        }
    }
    bool compilado = false;
    for (int i = 0; prog && i < prog->f1_n; i++) if (prog->f1_seqs[i].P >= F1_PMIN) compilado = true;
    if (prog && (!ok || !compilado)) {
        ps_prog_free(prog);
        prog = NULL;
    }
    free(seq_P);
    free(seq_n);
    free(en_tramo);
    free(cc.cls);
    free(cc.memo);
    dag_free(&cc.dag);
    return prog;
}

static bp_ps_prog *f1_compile(const ps_ast_node *root) {
    if (root->len < 2 * 16) return NULL;
    f1_piece *pcs = (f1_piece *)malloc((size_t)(root->len + 1) * sizeof(f1_piece));
    if (!pcs) return NULL;
    int np = f1_trocear(root->u.items, 0, root->len, pcs, root->len + 1);
    bp_ps_prog *prog = f1_compile_trozos(root->u.items, root->len, pcs, np, true);
    free(pcs);
    return prog;
}
