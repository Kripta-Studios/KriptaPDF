/* SPDX-License-Identifier: AGPL-3.0-only */
/* KRIPTA_E1 (Kripta Studios, 2026-12-19). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * Solo se incluye desde src/bp_ps.c bajo #if defined(KRIPTA_E1), que exige KRIPTA_F1.
 *
 * Funciones tipo 4 sin control de flujo (sin procedimientos, if ni ifelse), por lotes y con
 * enteros cuando es exacto. Genérico: no reconoce ninguna prueba.
 *
 *  1. Ejecución simbólica con la semántica de K0 (todo double y bandera de booleano por hueco,
 *     mismas guardas de pila): dup, exch, pop, index, copy y roll desaparecen; cada operación
 *     aritmética es un nodo SSA. Las constantes se pliegan ejecutando el propio intérprete de K0
 *     sobre la operación (mismos bits). index, copy y roll con operandos no constantes: no entra.
 *  2. Intervalos con el dominio de la función: cada nodo lleva [lo, hi], si es entero, si puede
 *     ser -0 y si puede ser NaN, de forma segura para double IEEE. Un nodo va en int32 si es
 *     entero, sin -0, sin NaN y cabe en int32: entonces las operaciones de K0 en double dan
 *     exactamente el entero (sin redondeo) y se hacen en int32. mod e idiv por una constante,
 *     con multiplicación por el recíproco (Granlund-Montgomery, condición comprobada con la cota
 *     del dividendo). Lo demás va en double con la misma expresión que K0, o, si no hay núcleo
 *     propio, punto a punto con el intérprete de K0. Conversiones a entero que en C no estarían
 *     definidas (cvi, idiv, mod, and/or/xor/not de enteros, bitshift fuera de rango o NaN): no
 *     entra, y lo hace K0 como siempre.
 *  3. Asignación de registros (lineal) y ejecución por lotes de hasta E1_L puntos: cada
 *     instrucción recorre los puntos (bucles que el compilador vectoriza: NEON en arm64, AVX2
 *     en x86). Superinstrucciones exactas: operando constante inmediato, y la suma/producto
 *     entero de un solo uso fusionado con el mod/idiv siguiente.
 * Los puntos con alguna entrada NaN (el recorte del dominio la deja pasar) se evalúan con K0.
 *
 * KRIPTA_KP_CADENA (kret_port, Kripta Studios, 2026-12-19): cadenas largas de LMOD_SC con el mismo
 * divisor D (forma (r, l) -> ((r*r + l + k) mod D, r), detectada en el SSA, no en el PDF) van por un
 * núcleo con reducción perezosa: q = vqdmulh(t, floor(2^31/D)) da el cociente o el cociente menos uno,
 * el resto queda en [0, 2D) y solo se corrige al final; 40 carriles en registros y dos rondas por
 * iteración. La reducción perezosa, el bucle de dos rondas, los 40 carriles y la barrera de registros
 * están adaptados de kret-pdf-engine, etiqueta arena-5f0974a (commit 5f0974a), src/bp_int_shade.h y
 * src/bp_int_run.h, © no0bie, AGPL-3.0-only. Las condiciones de validez se toman de los intervalos de
 * E1 (cota exacta del dividendo de cada paso), no de constantes fijas: el resultado es el mismo entero. */

#if !defined(KRIPTA_F1)
#error "KRIPTA_E1 va sobre KRIPTA_F1"
#endif

#define E1_L 1024           /* puntos por lote como máximo */
#if defined(KRIPTA_KP_CADENA)
#define E1_CB 8             /* KP: relleno del lote a múltiplo de 8 (el núcleo perezoso va de 40 en 40) */
#if !defined(KP_NV)
#define KP_NV 13            /* vectores de 4 carriles (kret usa 10). En el M6, con 4 carriles escalares, 13 es el
                               mejor del barrido 10-14 del arnés: 5,27 us/punto frente a 6,24 con 10 (-16 %) */
#endif
#if !defined(KP_ESC)
#define KP_ESC 4            /* carriles escalares (registros enteros) junto a los vectoriales: 0, 4 u 8 */
#endif
#if (KP_ESC % 4) != 0
#error "KP_ESC tiene que ser múltiplo de 4"
#endif
#define KP_G (4 * KP_NV + KP_ESC)    /* carriles del núcleo perezoso por bloque */
#if defined(KRIPTA_KP16)
/* KP16: carriles de 16 bits para las cadenas cuyo módulo cabe en 15 bits (ver kp16_prueba y kp16_run). */
#if !defined(KP16_NV)
#define KP16_NV 12          /* vectores de 8 carriles de 16 bits (barrido 10-14 en el M6: 12) */
#endif
#if !defined(KP16_ESC)
#define KP16_ESC 0          /* carriles escalares de 32 bits (0, 4, 8): en el M6 frenan el núcleo de 16 bits */
#endif
#if (KP16_ESC % 4) != 0
#error "KP16_ESC tiene que ser múltiplo de 4"
#endif
#define KP16_G (8 * KP16_NV + KP16_ESC)
#define KP_GA KP16_G        /* bloque que fija lotes y trozos */
#else
#define KP_GA KP_G
#endif
#define KP_GL ((KP_GA % 8) ? 2 * KP_GA : KP_GA)   /* múltiplo común del bloque y de E1_CB (8) */
#define KP_MIN_PASOS 16
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#elif defined(__aarch64__)
#define E1_CB 64            /* puntos de una cadena en registros */
#else
#define E1_CB 128
#endif
#define E1_MAX_NODES (1 << 23)
#define E1_MAX_REGS 60000

/* ---------------------------------------------------------------- nodos */

enum { E1N_IN = 0, E1N_K, E1N_OP };

typedef struct e1_node {
    uint8_t kind;
    uint8_t op;     /* ps_op_id */
    uint8_t bl;     /* and/or/xor/not: 1 si los operandos son booleanos */
    uint8_t pad;
    int32_t a, b;
    double c;       /* E1N_K: valor; E1N_IN: índice de la entrada */
} e1_node;

typedef struct e1_ent { int32_t n; uint8_t isb; } e1_ent;

/* Instrucción del ejecutor (registros físicos). */
typedef struct e1_ins {
    uint8_t op;
    uint8_t sh;         /* desplazamiento del recíproco */
    uint16_t d, a, b, c;
    uint16_t pad;
    int32_t k;          /* inmediato, divisor o desplazamiento; GEN: ps_op_id */
    int32_t k2;         /* sumando constante de las formas lineales */
    uint32_t m;         /* recíproco */
} e1_ins;

typedef struct e1_kfill { uint16_t reg; uint8_t f64; double v; } e1_kfill;

/* Paso de una cadena (E1K_CHAIN): t = r*r + l + k2; l = r; r = t mod D (recíproco m, sh). */
typedef struct e1_paso { uint32_t k2, m, D, sh; } e1_paso;

typedef struct e1_prog {
    int n_in, n_out;
    e1_ins *code;
    int n_code;
    int n_ri, n_rf;         /* registros int32 y double */
    e1_kfill *kf;           /* constantes: se rellenan al preparar el espacio */
    int n_kf;
    int16_t in_reg[16];     /* registro double de cada entrada (-1 si no se usa) */
    int32_t out_reg[16];    /* registro de la salida; out_f64: tipo */
    uint8_t out_f64[16];
    uint8_t out_zero[16];   /* salida que K0 rellena con 0.0 (pila corta) */
    int lanes;              /* puntos por lote */
    e1_paso *pasos;         /* pasos de las cadenas */
    int n_pasos;
#if defined(KRIPTA_KP16)
    int16_t *kp16c;         /* KP16: clave de cada paso multiplicada por D^-1 mod 2^16 (ver kp16_prueba) */
#endif
} e1_prog;

static void e1_free(struct e1_prog *e) {
    if (!e) return;
    free(e->code);
    free(e->kf);
    free(e->pasos);
#if defined(KRIPTA_KP16)
    free(e->kp16c);
#endif
    free(e);
}

/* -0 por sus bits (con -ffast-math, signbit tras x == 0 se puede plegar a falso). */
static bool e1_negzero(double v) {
    uint64_t u;
    memcpy(&u, &v, 8);
    return u == 0x8000000000000000ull;
}

/* idiv/mod de K0 con INT64_MIN / -1: el intérprete de K0 muere (SIGFPE). No se pliega. */
static bool e1_fold_trap(int op, const double *v) {
    if (op != PS_OP_IDIV && op != PS_OP_MOD) return false;
    int64_t a = (int64_t)v[0], d = (int64_t)v[1];   /* las mismas conversiones que K0 */
    return d == -1 && a == INT64_MIN;
}

/* Una operación de K0 sobre valores concretos, con el intérprete de K0 (mismos bits). */
static double e1_fold(int op, const double *v, const uint8_t *isb, int nargs, uint8_t *res_isb) {
    double stk[4];
    uint8_t fl[4];
    for (int i = 0; i < nargs; i++) { stk[i] = v[i]; fl[i] = isb[i]; }
    bc_insn ins;
    memset(&ins, 0, sizeof(ins));
    ins.kind = BC_OP;
    ins.u.op = (ps_op_id)op;
    bp_ps_prog tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.code = &ins;
    tmp.code_len = 1;
    int sp = nargs;
    (void)f1_exec_core(&tmp, 0, stk, fl, &sp, false);
    if (res_isb) *res_isb = fl[sp - 1];
    return stk[sp - 1];
}

static int e1_nargs(int op) {
    switch (op) {
        case PS_OP_ABS: case PS_OP_CEILING: case PS_OP_COS: case PS_OP_CVI: case PS_OP_FLOOR:
        case PS_OP_LN: case PS_OP_LOG: case PS_OP_NEG: case PS_OP_ROUND: case PS_OP_SIN:
        case PS_OP_SQRT: case PS_OP_TRUNCATE: case PS_OP_NOT:
            return 1;
        default:
            return 2;
    }
}

typedef struct e1_build {
    e1_node *nd;
    int n, cap;
    /* constantes únicas: tabla abierta por (bits, bandera) */
    int32_t *kh;
    int kcap;
    bool bad;
} e1_build;

static int e1_push_node(e1_build *B, e1_node x) {
    if (B->n >= E1_MAX_NODES) { B->bad = true; return 0; }
    if (B->n == B->cap) {
        int nc = B->cap ? B->cap * 2 : 4096;
        e1_node *p = (e1_node *)realloc(B->nd, (size_t)nc * sizeof(e1_node));
        if (!p) { B->bad = true; return 0; }
        B->nd = p;
        B->cap = nc;
    }
    B->nd[B->n] = x;
    return B->n++;
}

static int e1_const(e1_build *B, double v, uint8_t isb) {
    uint64_t bits;
    memcpy(&bits, &v, 8);
    uint64_t h = hash_mix64(bits ^ ((uint64_t)isb << 63) ^ 0x9e3779b97f4a7c15ull);
    if (!B->kh) {
        B->kcap = 1024;
        B->kh = (int32_t *)malloc((size_t)B->kcap * sizeof(int32_t));
        if (!B->kh) { B->bad = true; return 0; }
        for (int i = 0; i < B->kcap; i++) B->kh[i] = -1;
    }
    for (size_t i = h & (size_t)(B->kcap - 1);; i = (i + 1) & (size_t)(B->kcap - 1)) {
        int32_t id = B->kh[i];
        if (id < 0) break;
        uint64_t b2;
        memcpy(&b2, &B->nd[id].c, 8);
        if (b2 == bits && B->nd[id].bl == isb) return id;
    }
    e1_node x = {E1N_K, 0, isb, 0, -1, -1, v};
    int id = e1_push_node(B, x);
    if (B->bad) return 0;
    /* insertar (y crecer la tabla al 50 %) */
    int nk = 0;
    for (int i = 0; i < B->kcap; i++) nk += (B->kh[i] >= 0);
    if (2 * (nk + 1) > B->kcap) {
        int ncap = B->kcap * 2;
        int32_t *t = (int32_t *)malloc((size_t)ncap * sizeof(int32_t));
        if (!t) { B->bad = true; return 0; }
        for (int i = 0; i < ncap; i++) t[i] = -1;
        for (int i = 0; i < B->kcap; i++) {
            int32_t q = B->kh[i];
            if (q < 0) continue;
            uint64_t bq;
            memcpy(&bq, &B->nd[q].c, 8);
            uint64_t hq = hash_mix64(bq ^ ((uint64_t)B->nd[q].bl << 63) ^ 0x9e3779b97f4a7c15ull);
            size_t j = hq & (size_t)(ncap - 1);
            while (t[j] >= 0) j = (j + 1) & (size_t)(ncap - 1);
            t[j] = q;
        }
        free(B->kh);
        B->kh = t;
        B->kcap = ncap;
    }
    size_t j = h & (size_t)(B->kcap - 1);
    while (B->kh[j] >= 0) j = (j + 1) & (size_t)(B->kcap - 1);
    B->kh[j] = id;
    return id;
}

/* Nodo para op con los huecos e[0..nargs); pliega si todos son constantes. */
static e1_ent e1_mk(e1_build *B, int op, const e1_ent *e, int nargs) {
    bool allk = true;
    for (int i = 0; i < nargs; i++) allk = allk && B->nd[e[i].n].kind == E1N_K;
    uint8_t bl = 0;
    if (op == PS_OP_AND || op == PS_OP_OR || op == PS_OP_XOR || op == PS_OP_NOT) {
        bl = 1;
        for (int i = 0; i < nargs; i++) bl = bl && e[i].isb;
    }
    uint8_t risb = 0;
    if (allk) {
        double v[2];
        uint8_t fl[2];
        for (int i = 0; i < nargs; i++) { v[i] = B->nd[e[i].n].c; fl[i] = e[i].isb; }
        if (nargs == 2 && e1_fold_trap(op, v)) { B->bad = true; e1_ent z = {e[0].n, 0}; return z; }
        double r = e1_fold(op, v, fl, nargs, &risb);
        e1_ent out = {e1_const(B, r, risb), risb};
        return out;
    }
    switch (op) {
        case PS_OP_EQ: case PS_OP_NE: case PS_OP_LT: case PS_OP_LE: case PS_OP_GT: case PS_OP_GE:
            risb = 1; break;
        case PS_OP_AND: case PS_OP_OR: case PS_OP_XOR: case PS_OP_NOT:
            risb = bl; break;
        default: risb = 0; break;
    }
    e1_node x = {E1N_OP, (uint8_t)op, bl, 0, e[0].n, nargs > 1 ? e[1].n : -1, 0.0};
    e1_ent out = {e1_push_node(B, x), risb};
    return out;
}

static bool e1_kint(const e1_build *B, e1_ent e, int *out) {
    const e1_node *x = &B->nd[e.n];
    if (x->kind != E1N_K) return false;
    double v = x->c;
    if (!(v > -2147483649.0 && v < 2147483648.0)) return false;
    *out = (int)v;  /* la misma conversión que K0 */
    return true;
}

/* Ejecución simbólica de items (todo el programa). Devuelve false si no es un programa E1. */
static bool e1_symexec(e1_build *B, const ps_ast_node *items, int len, int n_in, e1_ent *stk, int *sp_out) {
    int sp = 0;
    for (int i = 0; i < n_in && sp < BP_PS_STACK_MAX; i++) {
        e1_node x = {E1N_IN, 0, 0, 0, -1, -1, (double)i};
        stk[sp].n = e1_push_node(B, x);
        stk[sp].isb = 0;
        sp++;
    }
    for (int it = 0; it < len && !B->bad; it++) {
        const ps_ast_node *a = &items[it];
        if (a->kind == PS_AST_NUM) {
            if (sp < BP_PS_STACK_MAX) { stk[sp].n = e1_const(B, a->u.num, 0); stk[sp].isb = 0; sp++; }
            continue;
        }
        if (a->kind == PS_AST_BOOL) {
            if (sp < BP_PS_STACK_MAX) { stk[sp].n = e1_const(B, a->u.bval ? 1.0 : 0.0, 1); stk[sp].isb = 1; sp++; }
            continue;
        }
        if (a->kind != PS_AST_OP) return false;     /* procedimiento */
        int op = a->u.op;
        switch (op) {
            case PS_OP_IF: case PS_OP_IFELSE:
                return false;
            case PS_OP_ABS: case PS_OP_CEILING: case PS_OP_COS: case PS_OP_CVI: case PS_OP_FLOOR:
            case PS_OP_LN: case PS_OP_LOG: case PS_OP_NEG: case PS_OP_ROUND: case PS_OP_SIN:
            case PS_OP_SQRT: case PS_OP_TRUNCATE: case PS_OP_NOT:
                if (sp >= 1) stk[sp - 1] = e1_mk(B, op, &stk[sp - 1], 1);
                break;
            case PS_OP_CVR:
                if (sp >= 1) {
                    if (stk[sp - 1].isb && B->nd[stk[sp - 1].n].kind == E1N_K)
                        stk[sp - 1].n = e1_const(B, B->nd[stk[sp - 1].n].c, 0);
                    stk[sp - 1].isb = 0;
                }
                break;
            case PS_OP_ADD: case PS_OP_ATAN: case PS_OP_DIV: case PS_OP_EXP: case PS_OP_IDIV:
            case PS_OP_MOD: case PS_OP_MUL: case PS_OP_SUB: case PS_OP_AND: case PS_OP_OR:
            case PS_OP_XOR: case PS_OP_BITSHIFT: case PS_OP_EQ: case PS_OP_NE: case PS_OP_LT:
            case PS_OP_LE: case PS_OP_GT: case PS_OP_GE:
                if (sp >= 2) { stk[sp - 2] = e1_mk(B, op, &stk[sp - 2], 2); sp--; }
                break;
            case PS_OP_DUP:
                if (sp >= 1 && sp < BP_PS_STACK_MAX) { stk[sp] = stk[sp - 1]; sp++; }
                break;
            case PS_OP_POP:
                if (sp >= 1) sp--;
                break;
            case PS_OP_EXCH:
                if (sp >= 2) { e1_ent t = stk[sp - 1]; stk[sp - 1] = stk[sp - 2]; stk[sp - 2] = t; }
                break;
            case PS_OP_INDEX:
                if (sp >= 1) {
                    int n;
                    if (!e1_kint(B, stk[sp - 1], &n)) return false;
                    sp--;
                    if (n >= 0 && n < sp && sp < BP_PS_STACK_MAX) { stk[sp] = stk[sp - 1 - n]; sp++; }
                }
                break;
            case PS_OP_COPY:
                if (sp >= 1) {
                    int n;
                    if (!e1_kint(B, stk[sp - 1], &n)) return false;
                    sp--;
                    if (n > 0 && n <= sp && sp + n <= BP_PS_STACK_MAX) {
                        for (int k = 0; k < n; k++) stk[sp + k] = stk[sp - n + k];
                        sp += n;
                    }
                }
                break;
            case PS_OP_ROLL:
                if (sp >= 2) {
                    int j, n;
                    if (!e1_kint(B, stk[sp - 1], &j) || !e1_kint(B, stk[sp - 2], &n)) return false;
                    sp -= 2;
                    if (n > 1 && n <= sp) {
                        int k = ((j % n) + n) % n;
                        if (k != 0) {
                            e1_ent tmp[BP_PS_STACK_MAX];
                            int start = sp - n;
                            for (int p = 0; p < n; p++) tmp[(p + k) % n] = stk[start + p];
                            memcpy(stk + start, tmp, (size_t)n * sizeof(e1_ent));
                        }
                    }
                }
                break;
            default:
                break;  /* K0 no hace nada */
        }
    }
    *sp_out = sp;
    return !B->bad;
}

/* ---------------------------------------------------------------- intervalos */

typedef struct e1_rng {
    double lo, hi;
    bool integ;     /* todos los valores posibles (no NaN) son enteros */
    bool mz;        /* puede ser -0 */
    bool nan;       /* puede ser NaN */
} e1_rng;

#define E1_I32LO (-2147483648.0)
#define E1_I32HI (2147483647.0)
#define E1_2P63 (9223372036854775808.0)

static e1_rng e1_any(void) {
    e1_rng r = {-INFINITY, INFINITY, false, true, true};
    return r;
}
static bool e1_canzero(const e1_rng *r) { return r->mz || (r->lo <= 0.0 && r->hi >= 0.0); }
static bool e1_isi32(const e1_rng *r) {
    return r->integ && !r->mz && !r->nan && r->lo >= E1_I32LO && r->hi <= E1_I32HI;
}
/* Conversión a int64 bien definida en C para todo el intervalo. */
static bool e1_safe_i64(const e1_rng *r) { return !r->nan && r->lo > -E1_2P63 && r->hi < E1_2P63; }
/* Conversión a int32 (cast de C) bien definida. */
static bool e1_safe_i32(const e1_rng *r) { return !r->nan && r->lo > -2147483649.0 && r->hi < 2147483648.0; }
static double e1_max4(double a, double b, double c, double d) {
    double m = a; if (b > m) m = b; if (c > m) m = c; if (d > m) m = d; return m;
}
static double e1_min4(double a, double b, double c, double d) {
    double m = a; if (b < m) m = b; if (c < m) m = c; if (d < m) m = d; return m;
}
static double e1_pow2ceil_m1(double h) {  /* 2^k - 1 >= h, h >= 0 entero < 2^31 */
    double p = 1.0;
    while (p - 1.0 < h) p *= 2.0;
    return p - 1.0;
}

/* Intervalo del resultado de op. false: el programa no entra en E1 (conversión indefinida). */
static bool e1_range(int op, uint8_t bl, const e1_rng *a, const e1_rng *b, e1_rng *r) {
    *r = e1_any();
    switch (op) {
        case PS_OP_ADD: case PS_OP_SUB: {
            double lo, hi;
            if (op == PS_OP_ADD) { lo = a->lo + b->lo; hi = a->hi + b->hi; }
            else { lo = a->lo - b->hi; hi = a->hi - b->lo; }
            bool nan = a->nan || b->nan || lo != lo || hi != hi || isinf(a->lo) || isinf(a->hi) || isinf(b->lo) || isinf(b->hi);
            if (lo != lo || hi != hi) return true;
            r->lo = lo; r->hi = hi; r->nan = nan;
            r->integ = a->integ && b->integ;
            r->mz = (op == PS_OP_ADD) ? (a->mz && b->mz) : (a->mz && b->lo <= 0.0 && b->hi >= 0.0);
            return true;
        }
        case PS_OP_MUL: {
            double p1 = a->lo * b->lo, p2 = a->lo * b->hi, p3 = a->hi * b->lo, p4 = a->hi * b->hi;
            if (p1 != p1 || p2 != p2 || p3 != p3 || p4 != p4) return true;
            r->lo = e1_min4(p1, p2, p3, p4);
            r->hi = e1_max4(p1, p2, p3, p4);
            r->nan = a->nan || b->nan || isinf(a->lo) || isinf(a->hi) || isinf(b->lo) || isinf(b->hi);
            r->integ = a->integ && b->integ;
            bool nonneg = a->lo >= 0.0 && !a->mz && b->lo >= 0.0 && !b->mz;
            r->mz = !nonneg && (e1_canzero(a) || e1_canzero(b) || isinf(r->lo) || isinf(r->hi) || !(a->integ && b->integ));
            return true;
        }
        case PS_OP_DIV: {
            if (b->lo > 0.0 || b->hi < 0.0) {
                double p1 = a->lo / b->lo, p2 = a->lo / b->hi, p3 = a->hi / b->lo, p4 = a->hi / b->hi;
                if (p1 != p1 || p2 != p2 || p3 != p3 || p4 != p4) return true;
                r->lo = e1_min4(p1, p2, p3, p4);
                r->hi = e1_max4(p1, p2, p3, p4);
                r->nan = a->nan || b->nan || isinf(a->lo) || isinf(a->hi);
                r->integ = false;
                r->mz = true;
            }
            return true;
        }
        case PS_OP_IDIV: case PS_OP_MOD: {
            if (!e1_safe_i64(a) || !e1_safe_i64(b)) return false;
            double alo = trunc(a->lo), ahi = trunc(a->hi), blo = trunc(b->lo), bhi = trunc(b->hi);
            double amax = fmax(fabs(alo), fabs(ahi));
            double bmax = fmax(fabs(blo), fabs(bhi));
            r->integ = true; r->mz = false; r->nan = false;
            if (op == PS_OP_MOD) {
                double m = fmin(amax, bmax > 0 ? bmax - 1.0 : 0.0);
                r->lo = (alo >= 0.0) ? 0.0 : -m;
                r->hi = (ahi <= 0.0) ? 0.0 : m;
            } else {
                double bmin = (blo > 0.0) ? blo : (bhi < 0.0 ? -bhi : 1.0);
                double q = floor(amax / bmin);
                bool pos = (alo >= 0.0 && blo >= 0.0) || (ahi <= 0.0 && bhi <= 0.0);
                bool neg = (alo >= 0.0 && bhi <= 0.0) || (ahi <= 0.0 && blo >= 0.0);
                r->lo = pos ? 0.0 : -q;
                r->hi = neg ? 0.0 : q;
            }
            return true;
        }
        case PS_OP_NEG:
            r->lo = -a->hi; r->hi = -a->lo; r->integ = a->integ; r->nan = a->nan;
            r->mz = (a->lo <= 0.0 && a->hi >= 0.0);
            return true;
        case PS_OP_ABS:
            r->lo = (a->lo >= 0.0) ? a->lo : (a->hi <= 0.0 ? -a->hi : 0.0);
            r->hi = fmax(fabs(a->lo), fabs(a->hi));
            r->integ = a->integ; r->nan = a->nan; r->mz = false;
            return true;
        case PS_OP_CVI:
            if (!e1_safe_i64(a)) return false;
            /* Con -ffast-math (sin ceros con signo) el compilador puede convertir el
             * (double)(int64_t)x de K0 en trunc(x), que da -0 en (-1, 0): se admite. */
            r->lo = trunc(a->lo); r->hi = trunc(a->hi); r->integ = true; r->nan = false;
            r->mz = a->mz || (a->lo < 0.0 && a->hi > -1.0);
            return true;
        case PS_OP_FLOOR: case PS_OP_CEILING: case PS_OP_TRUNCATE: case PS_OP_ROUND: {
            double (*f)(double) = (op == PS_OP_FLOOR) ? floor : (op == PS_OP_CEILING) ? ceil :
                                  (op == PS_OP_TRUNCATE) ? trunc : ps_round_val;
            r->lo = f(a->lo); r->hi = f(a->hi);
            r->integ = true; r->nan = a->nan;
            if (op == PS_OP_FLOOR) r->mz = a->mz;
            else if (op == PS_OP_ROUND) r->mz = false;
            else r->mz = a->mz || (a->lo < 0.0 && a->hi > -1.0);
            if (r->lo != r->lo || r->hi != r->hi) *r = e1_any();
            return true;
        }
        case PS_OP_SQRT:
            r->lo = 0.0; r->hi = (a->hi > 0.0) ? sqrt(a->hi) : 0.0;
            if (isinf(a->hi)) r->hi = INFINITY;
            r->integ = false; r->nan = false; r->mz = a->mz;
            return true;
        case PS_OP_SIN: case PS_OP_COS:
            r->lo = -1.0; r->hi = 1.0; r->integ = false; r->mz = true;
            r->nan = a->nan || isinf(a->lo) || isinf(a->hi);
            return true;
        case PS_OP_ATAN:
            r->lo = 0.0; r->hi = 360.0; r->integ = false; r->mz = true; r->nan = a->nan || b->nan;
            return true;
        case PS_OP_LN: case PS_OP_LOG:
            r->lo = -INFINITY; r->hi = INFINITY; r->integ = false; r->mz = false; r->nan = false;
            return true;
        case PS_OP_EXP:
            return true;
        case PS_OP_EQ: case PS_OP_NE: case PS_OP_LT: case PS_OP_LE: case PS_OP_GT: case PS_OP_GE:
            r->lo = 0.0; r->hi = 1.0; r->integ = true; r->mz = false; r->nan = false;
            return true;
        case PS_OP_AND: case PS_OP_OR: case PS_OP_XOR: case PS_OP_NOT:
            r->integ = true; r->mz = false; r->nan = false;
            if (bl) { r->lo = 0.0; r->hi = 1.0; return true; }
            if (!e1_safe_i32(a) || (op != PS_OP_NOT && !e1_safe_i32(b))) return false;
            r->lo = E1_I32LO; r->hi = E1_I32HI;
            if (op == PS_OP_NOT) {
                r->lo = -trunc(a->hi) - 1.0; r->hi = -trunc(a->lo) - 1.0;
            } else if (a->lo > -1.0 && b->lo > -1.0) {
                double ha = trunc(a->hi), hb = trunc(b->hi);
                r->lo = 0.0;
                r->hi = (op == PS_OP_AND) ? fmin(ha, hb) : e1_pow2ceil_m1(fmax(ha, hb));
            }
            return true;
        case PS_OP_BITSHIFT:
            if (!e1_safe_i32(a) || !e1_safe_i32(b)) return false;
            r->lo = E1_I32LO; r->hi = E1_I32HI; r->integ = true; r->mz = false; r->nan = false;
            return true;
        default:
            return true;
    }
}

/* ---------------------------------------------------------------- núcleos */

enum {
    E1K_I2F = 0, E1K_F2I,
    E1K_ADD_I, E1K_SUB_I, E1K_MUL_I, E1K_ADDK_I, E1K_SUBK_I, E1K_RSUBK_I, E1K_MULK_I,
    E1K_NEG_I, E1K_ABS_I,
    E1K_MODK_U, E1K_MODK_S, E1K_IDIVK_U, E1K_IDIVK_S,
    E1K_MOD_I, E1K_IDIV_I,
    E1K_EQ_I, E1K_NE_I, E1K_LT_I, E1K_LE_I, E1K_GT_I, E1K_GE_I,
    E1K_AND_I, E1K_OR_I, E1K_XOR_I, E1K_NOT_I, E1K_BNOT_I, E1K_SHLK_I, E1K_SHRK_I,
    /* formas lineales enteras (aritmética módulo 2^32: el resultado final cabe en int32, así que
     * es exacto aunque se reasocie): M = a*b, C = + c; siempre + k2 */
    E1K_LIN_M, E1K_LIN_MC, E1K_LIN_C,
    /* forma lineal >= 0 seguida de mod / idiv por constante */
    E1K_LMOD_K, E1K_LMOD_M, E1K_LMOD_MC, E1K_LMOD_C, E1K_LMOD_SC,  /* SC: a*a + c */
    E1K_LDIV_K, E1K_LDIV_M, E1K_LDIV_MC, E1K_LDIV_C,
    E1K_ADD_F, E1K_SUB_F, E1K_MUL_F, E1K_DIV_F, E1K_NEG_F, E1K_ABS_F,
    E1K_FLOOR_F, E1K_CEIL_F, E1K_TRUNC_F, E1K_ROUND_F, E1K_CVI_F,
    E1K_EQ_F, E1K_NE_F, E1K_LT_F, E1K_LE_F, E1K_GT_F, E1K_GE_F,
    E1K_GEN1_F, E1K_GEN2_F,     /* punto a punto con el intérprete de K0 (k = op) */
    E1K_N,
    E1K_CHAIN,      /* d = r final, b = l final (segundo destino), a = r0, c = l0, k = primer paso, k2 = pasos */
    E1K_CHAINL,     /* KP: lo mismo, mismo D en todos los pasos, con reducción perezosa */
    E1K_DEAD = 255
};

/* Recíproco para a/D con 0 <= a <= A < 2^31: q = ((a*m) >> 32) >> (K - 32) (Granlund-Montgomery:
 * basta e*A < 2^K con e = m*D - 2^K, 0 <= e < D). K >= 32 siempre existe para D >= 2 (K = 31 +
 * ceil(log2 D) vale) y deja la parte alta de un producto 32x32 (umull/uzp2 en NEON). */
static bool e1_magic(uint32_t D, uint32_t A, uint32_t *m, int *K) {
    if (D < 2 || A > 0x7FFFFFFFu) return false;
    for (int k = 32; k < 64; k++) {
        uint64_t p2 = 1ull << k;
        uint64_t mm = p2 / D + (p2 % D != 0);
        if (mm > 0xFFFFFFFFull) return false;
        uint64_t e = mm * D - p2;
        if (e * (uint64_t)A < p2) { *m = (uint32_t)mm; *K = k; return true; }
    }
    return false;
}

/* ---------------------------------------------------------------- bajada */

typedef struct e1_vins {   /* instrucción con registros virtuales */
    uint8_t op, sh;
    int32_t d, a, b, c;
    int32_t k, k2;
    uint32_t m;
    uint32_t amax;          /* mod/idiv por constante: cota de |dividendo| (intervalos) */
} e1_vins;

typedef struct e1_low {
    const e1_build *B;
    const e1_rng *R;
    e1_vins *v;
    int n, cap;
    int nv, vcap;
    uint8_t *vf64;          /* tipo de cada virtual */
    uint8_t *vpin;          /* 1 constante, 2 entrada: registro fijo */
    double *vk;             /* valor de la constante */
    int32_t *vi, *vfreg;    /* por nodo: virtual int32 y double (-1) */
    e1_paso *ps;            /* pasos de las cadenas */
    int nps, cps;
    bool bad;
} e1_low;

static int e1_newv(e1_low *L, bool f64, uint8_t pin, double kv) {
    if (L->nv == L->vcap) {
        int nc = L->vcap ? L->vcap * 2 : 4096;
        uint8_t *p = (uint8_t *)realloc(L->vf64, (size_t)nc);
        if (p) L->vf64 = p;
        uint8_t *q = p ? (uint8_t *)realloc(L->vpin, (size_t)nc) : NULL;
        if (q) L->vpin = q;
        double *r = q ? (double *)realloc(L->vk, (size_t)nc * sizeof(double)) : NULL;
        if (r) L->vk = r;
        if (!p || !q || !r) { L->bad = true; return 0; }
        L->vcap = nc;
    }
    L->vf64[L->nv] = f64;
    L->vpin[L->nv] = pin;
    L->vk[L->nv] = kv;
    return L->nv++;
}

static void e1_emit(e1_low *L, int op, int d, int a, int b, int32_t k) {
    if (L->n == L->cap) {
        int nc = L->cap ? L->cap * 2 : 4096;
        e1_vins *p = (e1_vins *)realloc(L->v, (size_t)nc * sizeof(e1_vins));
        if (!p) { L->bad = true; return; }
        L->v = p;
        L->cap = nc;
    }
    e1_vins x = {(uint8_t)op, 0, d, a, b, -1, k, 0, 0, 0};
    L->v[L->n++] = x;
}

/* Virtual int32 del nodo i (el llamador sabe que es int32). */
static int e1_vI(e1_low *L, int i) {
    if (L->vi[i] >= 0) return L->vi[i];
    if (L->B->nd[i].kind == E1N_K) L->vi[i] = e1_newv(L, false, 1, L->B->nd[i].c);
    else { L->bad = true; return 0; }
    return L->vi[i];
}

/* Virtual double del nodo i (con conversión exacta si solo existe en int32). */
static int e1_vF(e1_low *L, int i) {
    if (L->vfreg[i] >= 0) return L->vfreg[i];
    if (L->B->nd[i].kind == E1N_K) {
        L->vfreg[i] = e1_newv(L, true, 1, L->B->nd[i].c);
        return L->vfreg[i];
    }
    if (L->vi[i] < 0) { L->bad = true; return 0; }
    int d = e1_newv(L, true, 0, 0.0);
    e1_emit(L, E1K_I2F, d, L->vi[i], -1, 0);
    L->vfreg[i] = d;
    return d;
}

/* El nodo i existe (o puede existir) en int32. */
static bool e1_hasI(const e1_low *L, int i) {
    return e1_isi32(&L->R[i]) && (L->B->nd[i].kind == E1N_K || L->vi[i] >= 0);
}

/* Resultado en double cuyos valores son int32 exactos (sin -0 ni NaN): copia int32. */
static void e1_toI(e1_low *L, int i, int fd) {
    if (!e1_isi32(&L->R[i])) return;
    int di = e1_newv(L, false, 0, 0.0);
    e1_emit(L, E1K_F2I, di, fd, -1, 0);
    L->vi[i] = di;
}

/* Fusión de formas lineales enteras y de su mod / idiv por constante (lista virtual). */
static void e1_fuse(e1_low *L, const int *out_v, int n_out) {
    int nv = L->nv;
    int32_t *def = (int32_t *)malloc((size_t)(nv + 1) * sizeof(int32_t));
    int32_t *nuse = (int32_t *)calloc((size_t)(nv + 1), sizeof(int32_t));
    if (!def || !nuse) { free(def); free(nuse); return; }
    for (int v = 0; v < nv; v++) def[v] = -1;
    for (int t = 0; t < L->n; t++) {
        const e1_vins *q = &L->v[t];
        def[q->d] = t;
        if (q->a >= 0) nuse[q->a]++;
        if (q->b >= 0) nuse[q->b]++;
        if (q->c >= 0) nuse[q->c]++;
    }
    for (int o = 0; o < n_out; o++) if (out_v[o] >= 0) nuse[out_v[o]] += 2;
#define E1_SOLO(v_) ((v_) >= 0 && nuse[(v_)] == 1 && def[(v_)] >= 0 && !L->vpin[(v_)] && L->v[def[(v_)]].op != E1K_DEAD)
    for (int t = 0; t < L->n; t++) {
        e1_vins *q = &L->v[t];
        switch (q->op) {
            case E1K_ADDK_I: {
                if (!E1_SOLO(q->a)) break;
                e1_vins *p = &L->v[def[q->a]];
                if (p->op == E1K_MUL_I) {
                    q->op = E1K_LIN_M; q->k2 = q->k; q->k = 0; q->a = p->a; q->b = p->b; q->c = -1;
                    p->op = E1K_DEAD;
                } else if (p->op == E1K_LIN_M || p->op == E1K_LIN_MC || p->op == E1K_LIN_C) {
                    int d = q->d;
                    uint32_t k2 = (uint32_t)p->k2 + (uint32_t)q->k;
                    *q = *p;
                    q->d = d;
                    q->k2 = (int32_t)k2;
                    p->op = E1K_DEAD;
                } else if (p->op == E1K_ADDK_I) {
                    q->k = (int32_t)((uint32_t)p->k + (uint32_t)q->k);
                    q->a = p->a;
                    p->op = E1K_DEAD;
                }
                break;
            }
            case E1K_ADD_I: {
                for (int s = 0; s < 2; s++) {
                    int xv = s ? q->b : q->a, yv = s ? q->a : q->b;
                    if (!E1_SOLO(xv)) continue;
                    e1_vins *p = &L->v[def[xv]];
                    int d = q->d;
                    if (p->op == E1K_LIN_M) {
                        *q = *p; q->d = d; q->op = E1K_LIN_MC; q->c = yv; p->op = E1K_DEAD;
                        break;
                    }
                    if (p->op == E1K_ADDK_I) {
                        q->op = E1K_LIN_C; q->a = p->a; q->b = -1; q->c = yv; q->k2 = p->k; q->k = 0; p->op = E1K_DEAD;
                        break;
                    }
                    if (p->op == E1K_MUL_I) {
                        q->op = E1K_LIN_MC; q->a = p->a; q->b = p->b; q->c = yv; q->k2 = 0; q->k = 0; p->op = E1K_DEAD;
                        break;
                    }
                }
                break;
            }
            case E1K_MODK_U: case E1K_IDIVK_U: {
                if (!E1_SOLO(q->a)) break;
                e1_vins *p = &L->v[def[q->a]];
                bool md = (q->op == E1K_MODK_U);
                int nop = -1;
                switch (p->op) {
                    case E1K_ADDK_I: nop = md ? E1K_LMOD_K : E1K_LDIV_K; break;
                    case E1K_LIN_M: nop = md ? E1K_LMOD_M : E1K_LDIV_M; break;
                    case E1K_LIN_MC: nop = md ? E1K_LMOD_MC : E1K_LDIV_MC; break;
                    case E1K_LIN_C: nop = md ? E1K_LMOD_C : E1K_LDIV_C; break;
                    default: break;
                }
                if (nop < 0) break;
                bool addk = (p->op == E1K_ADDK_I);
                q->op = (uint8_t)nop;
                q->k2 = addk ? p->k : p->k2;
                q->a = p->a;
                q->b = addk ? -1 : p->b;
                q->c = addk ? -1 : p->c;
                if (q->op == E1K_LMOD_MC && q->a == q->b) q->op = E1K_LMOD_SC;
                p->op = E1K_DEAD;
                break;
            }
            default:
                break;
        }
    }
#undef E1_SOLO
    free(def);
    free(nuse);
}

/* Cadenas de LMOD_SC encadenadas como una recurrencia de dos términos (r, l) -> ((r*r + l + k) mod D, r):
 * paso j lee a = d(j-1) y c = d(j-2) (j = 1: c = a del paso 0). Los valores intermedios que solo usa la
 * cadena no se escriben: el lote recorre los pasos con r y l en registros. */
#if defined(KRIPTA_E1_CADENA) || defined(KRIPTA_KP_CADENA)
static void e1_paso_add(e1_low *L, const e1_vins *q) {
    if (L->nps == L->cps) {
        int nc = L->cps ? L->cps * 2 : 1024;
        e1_paso *p = (e1_paso *)realloc(L->ps, (size_t)nc * sizeof(e1_paso));
        if (!p) { L->bad = true; return; }
        L->ps = p;
        L->cps = nc;
    }
    e1_paso s = {(uint32_t)q->k2, q->m, (uint32_t)q->k, q->sh};
    L->ps[L->nps++] = s;
}
#endif

#if defined(KRIPTA_E1_CADENA)
static void e1_chain(e1_low *L, const int *out_v, int n_out) {
    int nv = L->nv;
    int32_t *nuse = (int32_t *)calloc((size_t)(nv + 1), sizeof(int32_t));
    int32_t *run = (int32_t *)malloc(((size_t)L->n + 1) * sizeof(int32_t));
    if (!nuse || !run) { free(nuse); free(run); return; }
    for (int t = 0; t < L->n; t++) {
        const e1_vins *q = &L->v[t];
        if (q->op == E1K_DEAD) continue;
        if (q->a >= 0) nuse[q->a]++;
        if (q->b >= 0) nuse[q->b]++;
        if (q->c >= 0) nuse[q->c]++;
    }
    for (int o = 0; o < n_out; o++) if (out_v[o] >= 0) nuse[out_v[o]] += 8;
    int nr = 0;
    for (int t = 0; t <= L->n && !L->bad; t++) {
        const e1_vins *q = (t < L->n) ? &L->v[t] : NULL;
        if (q && q->op == E1K_DEAD) continue;
        bool sc = q && q->op == E1K_LMOD_SC && q->k > 1;
        bool ext = false;
        if (sc && nr > 0) {
            const e1_vins *p1 = &L->v[run[nr - 1]];
            int lprev = (nr == 1) ? L->v[run[0]].a : L->v[run[nr - 2]].d;
            /* al alargar, d(nr-2) pasa a intermedio: solo puede usarlo la cadena (a, b del paso nr-1 y c de este) */
            bool interno_ok = (nr == 1) || (nuse[lprev] == 3 && !L->vpin[lprev]);
            ext = q->a == p1->d && q->c == lprev && interno_ok;
        }
        if (ext) { run[nr++] = t; continue; }
        if (nr >= 2) {
            int first = L->nps;
            for (int j = 0; j < nr; j++) e1_paso_add(L, &L->v[run[j]]);
            e1_vins *z = &L->v[run[nr - 1]];
            int r0 = L->v[run[0]].a, l0 = L->v[run[0]].c;
            int dl = L->v[run[nr - 2]].d;
            for (int j = 0; j < nr - 1; j++) L->v[run[j]].op = E1K_DEAD;
            z->op = E1K_CHAIN; z->a = r0; z->c = l0; z->b = dl; z->k = first; z->k2 = nr;
        }
        nr = 0;
        if (sc) run[nr++] = t;
    }
    free(nuse);
    free(run);
}
#endif

#if defined(KRIPTA_KP_CADENA)
/* KP: como e1_chain, pero solo rachas de KP_MIN_PASOS o más con el mismo D en todos los pasos y en las
 * que la reducción perezosa es exacta. Rachas más cortas o que no cumplen: se quedan como LMOD_SC.
 *
 * Por qué es exacta. Paso j: t = r*r + l + k, r' = t mod D (MODK_U: el dividendo exacto está en
 * [0, amax_j], amax_j < 2^31, comprobado por los intervalos al elegir el recíproco). En el núcleo,
 * q = floor(t * floor(2^31/D) / 2^31) es floor(t/D) o floor(t/D) - 1 si 0 <= t < 2^31, así que el resto
 * perezoso es r_exacto + e*D con e en {0, 1}. Como (r + D)^2 = r^2 (mod D) y l + D = l (mod D), todos
 * los pasos siguientes son congruentes con los exactos, y la corrección final (x >= D: x -= D) da el
 * mismo entero. El dividendo perezoso, para j >= 1, es el exacto más (2 r e D + e D^2) + e' D <=
 * 3 D^2 - D, y nunca menor que el exacto (r, l >= 0 desde el paso 1; en el paso 0 las entradas son las
 * exactas): basta amax_j + 3 D^2 < 2^31 para que esté en [0, 2^31) y la aritmética int32 de NEON no
 * desborde. */
static void kp_cadena(e1_low *L, const int *out_v, int n_out) {
    int nv = L->nv;
    int32_t *nuse = (int32_t *)calloc((size_t)(nv + 1), sizeof(int32_t));
    int32_t *run = (int32_t *)malloc(((size_t)L->n + 1) * sizeof(int32_t));
    if (!nuse || !run) { free(nuse); free(run); return; }
    for (int t = 0; t < L->n; t++) {
        const e1_vins *q = &L->v[t];
        if (q->op == E1K_DEAD) continue;
        if (q->a >= 0) nuse[q->a]++;
        if (q->b >= 0) nuse[q->b]++;
        if (q->c >= 0) nuse[q->c]++;
    }
    for (int o = 0; o < n_out; o++) if (out_v[o] >= 0) nuse[out_v[o]] += 8;
    int nr = 0;
    for (int t = 0; t <= L->n && !L->bad; t++) {
        const e1_vins *q = (t < L->n) ? &L->v[t] : NULL;
        if (q && q->op == E1K_DEAD) continue;
        bool sc = q && q->op == E1K_LMOD_SC && q->k > 1 && q->amax <= 0x7FFFFFFFu;
        bool ext = false;
        if (sc && nr > 0) {
            const e1_vins *p0 = &L->v[run[0]];
            const e1_vins *p1 = &L->v[run[nr - 1]];
            int lprev = (nr == 1) ? p0->a : L->v[run[nr - 2]].d;
            bool interno_ok = (nr == 1) || (nuse[lprev] == 3 && !L->vpin[lprev]);
            uint64_t D = (uint64_t)(uint32_t)q->k;
            bool perezosa = q->k == p0->k && (uint64_t)q->amax + 3u * D * D < 0x80000000ull;
            ext = q->a == p1->d && q->c == lprev && interno_ok && perezosa;
        }
        if (ext) { run[nr++] = t; continue; }
        if (nr >= KP_MIN_PASOS) {
            int first = L->nps;
            for (int j = 0; j < nr; j++) e1_paso_add(L, &L->v[run[j]]);
            e1_vins *z = &L->v[run[nr - 1]];
            int r0 = L->v[run[0]].a, l0 = L->v[run[0]].c;
            int dl = L->v[run[nr - 2]].d;
            for (int j = 0; j < nr - 1; j++) L->v[run[j]].op = E1K_DEAD;
            z->op = E1K_CHAINL; z->a = r0; z->c = l0; z->b = dl; z->k = first; z->k2 = nr;
        }
        nr = 0;
        if (sc) run[nr++] = t;
    }
    free(nuse);
    free(run);
}
#endif

#if defined(KRIPTA_KP16)
/* KP16 (Kripta Studios, 2026-12-20). Idea de origen: BoquitaPDF 1.5.0 (AlekJulM, MIT) hace las rondas del
 * enigma en carriles NEON de 16 bits con una prueba exhaustiva de que nada desborda. Este código es propio:
 * no se ha leído ni traducido el de BoquitaPDF (ver kret_port/CREDITOS.md).
 *
 * Representación: cada valor de la cadena es un int16 v en [-B, B] con v = valor exacto (mod p), p = D impar.
 * Ronda (x, y) -> (y, x + y^2 + k mod p), en aritmética de 16 bits con vuelta (mod 2^16):
 *   h = sqrdmulh(y, y)        = floor((2 y^2 + 2^15) / 2^16), sin saturar si |y| < 2^15
 *   s = x + y*y - h*R         con R = 2^15 - r (mod 2^16) y r = 2^15 (mod p)
 *       el entero S = x + e + h*r, e = y^2 - h*2^15 en [-2^14, 2^14], es = x + y^2 (mod p) y = s (mod 2^16)
 *   t = c + sqrdmulh(s, -M)   con M ~ 2^15/p y c = k * p^-1 (mod 2^16)  (q' = t - c ~ -S/p)
 *   y' = s + t*p              = S + q' p + k (mod 2^16), y como entero es = x + y^2 + k (mod p)
 * Si |S| y |S + q' p + k| caben en int16, las cuentas con vuelta dan esos enteros exactos. La prueba recorre
 * todos los y de [-B, B] (cota de S) y todos los S posibles (cota de y'), con k en el representante centrado
 * [-(p-1)/2, (p-1)/2], y sube B hasta un punto fijo: y' en [-B, B] cuando x, y lo están. Las entradas se
 * reducen antes a [0, p) (congruentes con las exactas: los dividendos de la cadena son enteros exactos) y el
 * resultado se lleva a [0, p) al final. Con sqrdmlah, t sale en una instrucción (c + q' saturado): solo si
 * ningún c + q' satura (modo 3); si no, t = c + q' con suma de vuelta (modo 1). 0: no se cumple, 32 bits. */
static int kp16_prueba(const e1_paso *ps, int np, int16_t *c_out, uint32_t *par_out) {
    const int64_t p = ps[0].D;
    if (np < 1 || p < 3 || p > 32767 || !(p & 1)) return 0;
    for (int i = 0; i < np; i++) if ((int64_t)ps[i].D != p) return 0;
    uint32_t inv = (uint32_t)p;                         /* p^-1 mod 2^16 (Newton) */
    for (int i = 0; i < 5; i++) inv = (inv * (2u - (uint32_t)p * inv)) & 0xFFFFu;
    if ((((uint32_t)p * inv) & 0xFFFFu) != 1u) return 0;
    const int64_t hk = (p - 1) / 2, r0 = 32768 % p;
    const int64_t m0 = (32768 + p / 2) / p;
    static const int dm[5] = {0, -1, 1, -2, 2};
    for (int ir = 0; ir < 2; ir++) {
        const int64_t rr = ir ? r0 - p : r0;
        for (int im = 0; im < 5; im++) {
            const int64_t M = m0 + dm[im];
            if (M < 1 || M > 32767) continue;
            int64_t B = p - 1, qmin = 0, qmax = 0;
            bool ok = false;
            for (int it = 0; it < 64; it++) {
                int64_t emin = INT64_MAX, emax = INT64_MIN;
                for (int64_t y = 0; y <= B; y++) {      /* y^2 es par en y: basta [0, B] */
                    int64_t h = (2 * y * y + 32768) >> 16, e = y * y - h * 32768 + h * rr;
                    if (e < emin) emin = e;
                    if (e > emax) emax = e;
                }
                int64_t smin = -B + emin, smax = B + emax;
                if (smin < -32768 || smax > 32767) break;
                int64_t fmin = INT64_MAX, fmax = INT64_MIN;
                qmin = INT64_MAX; qmax = INT64_MIN;
                for (int64_t s = smin; s <= smax; s++) {
                    int64_t q = (2 * s * (-M) + 32768) >> 16;     /* sqrdmulh(s, -M), sin saturar */
                    int64_t f = s + q * p;
                    if (f < fmin) fmin = f;
                    if (f > fmax) fmax = f;
                    if (q < qmin) qmin = q;
                    if (q > qmax) qmax = q;
                }
                int64_t ymin = fmin - hk, ymax = fmax + hk;
                if (ymin < -32768 || ymax > 32767) break;
                int64_t nb = (-ymin > ymax) ? -ymin : ymax;
                if (nb <= B) { ok = true; break; }
                B = nb;
            }
            if (!ok) continue;
            int modo = 3;
            for (int i = 0; i < np; i++) {
                int64_t k = (int64_t)(int32_t)ps[i].k2 % p;
                if (k < 0) k += p;
                if (k > hk) k -= p;
                int16_t c = (int16_t)(uint16_t)(((uint32_t)(k & 0xFFFF) * inv) & 0xFFFFu);
                c_out[i] = c;
                if (c + qmin < -32768 || c + qmax > 32767) modo = 1;
            }
            *par_out = (uint32_t)((32768 - rr) & 0xFFFF) | ((uint32_t)(uint16_t)(int16_t)(-M) << 16);
            return modo;
        }
    }
    return 0;
}
#endif

/* Compila el programa a e1_prog. Devuelve NULL si no entra. */
static e1_prog *e1_lower(e1_build *B, const e1_ent *stk, int sp, int n_in, int n_out, const double *domain) {
    int N = B->n;
    if (n_in > 16 || n_out > 16 || n_out < 1) return NULL;
    int out_node[16];
    int base = (sp >= n_out) ? (sp - n_out) : 0;
    for (int i = 0; i < n_out; i++) out_node[i] = (base + i < sp) ? stk[base + i].n : -1;

    uint8_t *live = (uint8_t *)calloc((size_t)N + 1, 1);
    e1_rng *R = (e1_rng *)malloc(((size_t)N + 1) * sizeof(e1_rng));
    e1_low Lw;
    memset(&Lw, 0, sizeof(Lw));
    e1_low *L = &Lw;
    L->B = B;
    L->R = R;
    L->vi = (int32_t *)malloc(((size_t)N + 1) * sizeof(int32_t));
    L->vfreg = (int32_t *)malloc(((size_t)N + 1) * sizeof(int32_t));
    e1_prog *P = NULL;
    int32_t *last = NULL, *phys = NULL, *fri = NULL, *frf = NULL;
    int in_v[16], out_v[16];
    if (!live || !R || !L->vi || !L->vfreg) goto fin;
    for (int i = 0; i < n_out; i++) if (out_node[i] >= 0) live[out_node[i]] = 1;
    for (int i = N - 1; i >= 0; i--) {
        if (!live[i] || B->nd[i].kind != E1N_OP) continue;
        live[B->nd[i].a] = 1;
        if (B->nd[i].b >= 0) live[B->nd[i].b] = 1;
    }
    for (int i = 0; i < N; i++) {
        const e1_node *x = &B->nd[i];
        if (!live[i]) continue;
        if (x->kind == E1N_K) {
            double v = x->c;
            R[i].lo = R[i].hi = v;
            R[i].nan = (v != v);
            R[i].integ = (v == v) && !isinf(v) && (trunc(v) == v);
            R[i].mz = e1_negzero(v);
            if (v != v) { R[i].lo = -INFINITY; R[i].hi = INFINITY; }
        } else if (x->kind == E1N_IN) {
            int j = (int)x->c;
            double d0 = domain[2 * j], d1 = domain[2 * j + 1];
            double lo = (d0 <= d1) ? d0 : d1, hi = (d0 <= d1) ? d1 : d0;
            if (lo != lo || hi != hi) goto fin;
            /* NaN y -0 en la entrada: ese punto lo evalúa K0 (e1_eval_batch) */
            R[i].lo = lo; R[i].hi = hi; R[i].integ = false; R[i].nan = false; R[i].mz = false;
        } else {
            if (!e1_range(x->op, x->bl, &R[x->a], x->b >= 0 ? &R[x->b] : &R[x->a], &R[i])) goto fin;
        }
    }

    P = (e1_prog *)calloc(1, sizeof(e1_prog));
    if (!P) goto fin;
    P->n_in = n_in;
    P->n_out = n_out;
    for (int j = 0; j < 16; j++) { P->in_reg[j] = -1; in_v[j] = -1; out_v[j] = -1; }
    for (int i = 0; i < N; i++) { L->vi[i] = -1; L->vfreg[i] = -1; }

    for (int i = 0; i < N && !L->bad; i++) {
        if (!live[i]) continue;
        const e1_node *x = &B->nd[i];
        const e1_rng *r = &R[i];
        if (x->kind == E1N_K) continue;     /* en registro solo bajo demanda */
        if (x->kind == E1N_IN) {
            int j = (int)x->c;
            L->vfreg[i] = e1_newv(L, true, 2, 0.0);
            in_v[j] = L->vfreg[i];
            continue;
        }
        int a = x->a, b = x->b;
        const e1_node *xa = &B->nd[a];
        const e1_node *xb = (b >= 0) ? &B->nd[b] : NULL;
        bool ai = e1_hasI(L, a);
        bool bi = (b >= 0) && e1_hasI(L, b);
        bool ri = e1_isi32(r);
        int op = x->op;
        switch (op) {
            case PS_OP_ADD: case PS_OP_SUB: case PS_OP_MUL:
                if (ai && bi && ri) {
                    bool ka = xa->kind == E1N_K, kb = xb->kind == E1N_K;
                    int va = ka ? -1 : e1_vI(L, a), vb = kb ? -1 : e1_vI(L, b);
                    if (ka && kb) { va = e1_vI(L, a); vb = e1_vI(L, b); ka = kb = false; }
                    int d = e1_newv(L, false, 0, 0.0);
                    if (kb) e1_emit(L, op == PS_OP_ADD ? E1K_ADDK_I : op == PS_OP_SUB ? E1K_SUBK_I : E1K_MULK_I, d, va, -1, (int32_t)xb->c);
                    else if (ka) e1_emit(L, op == PS_OP_ADD ? E1K_ADDK_I : op == PS_OP_SUB ? E1K_RSUBK_I : E1K_MULK_I, d, vb, -1, (int32_t)xa->c);
                    else e1_emit(L, op == PS_OP_ADD ? E1K_ADD_I : op == PS_OP_SUB ? E1K_SUB_I : E1K_MUL_I, d, va, vb, 0);
                    L->vi[i] = d;
                } else {
                    int fa = e1_vF(L, a), fb = e1_vF(L, b);
                    int d = e1_newv(L, true, 0, 0.0);
                    e1_emit(L, op == PS_OP_ADD ? E1K_ADD_F : op == PS_OP_SUB ? E1K_SUB_F : E1K_MUL_F, d, fa, fb, 0);
                    L->vfreg[i] = d;
                    e1_toI(L, i, d);
                }
                break;
            case PS_OP_DIV: {
                int fa = e1_vF(L, a), fb = e1_vF(L, b);
                int d = e1_newv(L, true, 0, 0.0);
                e1_emit(L, E1K_DIV_F, d, fa, fb, 0);
                L->vfreg[i] = d;
                break;
            }
            case PS_OP_MOD: case PS_OP_IDIV: {
                /* e1_range ya exigió que los dos casts a int64 estén definidos */
                double kb = (xb->kind == E1N_K) ? trunc(xb->c) : 0.0;
                uint32_t mm = 0; int K = 0;
                if (ai && xa->kind != E1N_K && xb->kind == E1N_K && fabs(kb) >= 2.0 && fabs(kb) <= 2147483647.0 &&
                    R[a].lo > E1_I32LO && ri &&
                    e1_magic((uint32_t)fabs(kb), (uint32_t)fmax(fabs(R[a].lo), fabs(R[a].hi)), &mm, &K)) {
                    bool u = R[a].lo >= 0.0;
                    int va = e1_vI(L, a);
                    int d = e1_newv(L, false, 0, 0.0);
                    int kop = (op == PS_OP_MOD) ? (u ? E1K_MODK_U : E1K_MODK_S) : (u ? E1K_IDIVK_U : E1K_IDIVK_S);
                    e1_emit(L, kop, d, va, -1, (int32_t)kb);
                    if (!L->bad) {
                        L->v[L->n - 1].m = mm; L->v[L->n - 1].sh = (uint8_t)(K - 32);
                        L->v[L->n - 1].amax = (uint32_t)fmax(fabs(R[a].lo), fabs(R[a].hi));
                    }
                    L->vi[i] = d;
                } else if (ai && bi && ri && R[a].lo > E1_I32LO) {
                    int va = e1_vI(L, a), vb = e1_vI(L, b);
                    int d = e1_newv(L, false, 0, 0.0);
                    e1_emit(L, op == PS_OP_MOD ? E1K_MOD_I : E1K_IDIV_I, d, va, vb, 0);
                    L->vi[i] = d;
                } else {
                    int fa = e1_vF(L, a), fb = e1_vF(L, b);
                    int d = e1_newv(L, true, 0, 0.0);
                    e1_emit(L, E1K_GEN2_F, d, fa, fb, op);
                    L->vfreg[i] = d;
                    e1_toI(L, i, d);
                }
                break;
            }
            case PS_OP_NEG: case PS_OP_ABS:
                if (ai && ri) {
                    int va = e1_vI(L, a);
                    int d = e1_newv(L, false, 0, 0.0);
                    e1_emit(L, op == PS_OP_NEG ? E1K_NEG_I : E1K_ABS_I, d, va, -1, 0);
                    L->vi[i] = d;
                } else {
                    int fa = e1_vF(L, a);
                    int d = e1_newv(L, true, 0, 0.0);
                    e1_emit(L, op == PS_OP_NEG ? E1K_NEG_F : E1K_ABS_F, d, fa, -1, 0);
                    L->vfreg[i] = d;
                    e1_toI(L, i, d);
                }
                break;
            case PS_OP_CVI: case PS_OP_FLOOR: case PS_OP_CEILING: case PS_OP_TRUNCATE: case PS_OP_ROUND:
                if (ai && xa->kind != E1N_K) {
                    L->vi[i] = L->vi[a];        /* identidad en enteros int32 sin -0 */
                    L->vfreg[i] = L->vfreg[a];
                } else {
                    int fa = e1_vF(L, a);
                    if (op == PS_OP_CVI && ri) {
                        int di = e1_newv(L, false, 0, 0.0);
                        e1_emit(L, E1K_F2I, di, fa, -1, 0);   /* (int32_t)x = (int64_t)x en este rango */
                        L->vi[i] = di;
                    } else {
                        int kop = op == PS_OP_CVI ? E1K_CVI_F : op == PS_OP_FLOOR ? E1K_FLOOR_F :
                                  op == PS_OP_CEILING ? E1K_CEIL_F : op == PS_OP_TRUNCATE ? E1K_TRUNC_F : E1K_ROUND_F;
                        int d = e1_newv(L, true, 0, 0.0);
                        e1_emit(L, kop, d, fa, -1, 0);
                        L->vfreg[i] = d;
                        e1_toI(L, i, d);
                    }
                }
                break;
            case PS_OP_EQ: case PS_OP_NE: case PS_OP_LT: case PS_OP_LE: case PS_OP_GT: case PS_OP_GE: {
                int off = op == PS_OP_EQ ? 0 : op == PS_OP_NE ? 1 : op == PS_OP_LT ? 2 : op == PS_OP_LE ? 3 : op == PS_OP_GT ? 4 : 5;
                if (ai && bi) {
                    int va = e1_vI(L, a), vb = e1_vI(L, b);
                    int d = e1_newv(L, false, 0, 0.0);
                    e1_emit(L, E1K_EQ_I + off, d, va, vb, 0);
                    L->vi[i] = d;
                } else {
                    int fa = e1_vF(L, a), fb = e1_vF(L, b);
                    int d = e1_newv(L, false, 0, 0.0);
                    e1_emit(L, E1K_EQ_F + off, d, fa, fb, 0);
                    L->vi[i] = d;
                }
                break;
            }
            case PS_OP_AND: case PS_OP_OR: case PS_OP_XOR: case PS_OP_NOT: {
                /* booleanos (0/1) o enteros con cast a int32 bien definido (e1_range) */
                int va, vb = -1;
                if (ai) va = e1_vI(L, a);
                else { int fa = e1_vF(L, a); va = e1_newv(L, false, 0, 0.0); e1_emit(L, E1K_F2I, va, fa, -1, 0); }
                if (op != PS_OP_NOT) {
                    if (bi) vb = e1_vI(L, b);
                    else { int fb = e1_vF(L, b); vb = e1_newv(L, false, 0, 0.0); e1_emit(L, E1K_F2I, vb, fb, -1, 0); }
                }
                int d = e1_newv(L, false, 0, 0.0);
                if (op == PS_OP_NOT) e1_emit(L, x->bl ? E1K_BNOT_I : E1K_NOT_I, d, va, -1, 0);
                else e1_emit(L, op == PS_OP_AND ? E1K_AND_I : op == PS_OP_OR ? E1K_OR_I : E1K_XOR_I, d, va, vb, 0);
                L->vi[i] = d;
                break;
            }
            case PS_OP_BITSHIFT:
                if (ai && xb->kind == E1N_K && xb->c > -32.0 && xb->c < 32.0) {
                    int s = (int)xb->c;     /* el cast de ps_bitshift_val */
                    int va = e1_vI(L, a);
                    int d = e1_newv(L, false, 0, 0.0);
                    e1_emit(L, s >= 0 ? E1K_SHLK_I : E1K_SHRK_I, d, va, -1, s >= 0 ? s : -s);
                    L->vi[i] = d;
                    break;
                }
                /* fallthrough */
            default: {
                int na = e1_nargs(op);
                int fa = e1_vF(L, a), fb = (na > 1) ? e1_vF(L, b) : -1;
                int d = e1_newv(L, true, 0, 0.0);
                e1_emit(L, na > 1 ? E1K_GEN2_F : E1K_GEN1_F, d, fa, fb, op);
                L->vfreg[i] = d;
                e1_toI(L, i, d);
                break;
            }
        }
    }
    for (int o = 0; o < n_out && !L->bad; o++) {
        P->out_zero[o] = 0;
        int q = out_node[o];
        if (q < 0) { P->out_zero[o] = 1; continue; }
        if (B->nd[q].kind == E1N_K || L->vfreg[q] >= 0) { out_v[o] = e1_vF(L, q); P->out_f64[o] = 1; }
        else { out_v[o] = L->vi[q]; P->out_f64[o] = 0; }
    }
    if (L->bad) goto malo;

    e1_fuse(L, out_v, n_out);
#if defined(KRIPTA_E1_CADENA)
    /* En el PC (AVX-512) la cadena no gana al recorrido por instrucción (19 frente a 15 us/punto):
     * queda para medirla en el M1 y para la GPU. */
    e1_chain(L, out_v, n_out);
    if (L->bad) goto malo;
#endif
#if defined(KRIPTA_KP_CADENA)
    kp_cadena(L, out_v, n_out);
    if (L->bad) goto malo;
#endif

    /* asignación de registros (lineal; el destino nunca coincide con un operando) */
    {
        int nv = L->nv;
        last = (int32_t *)malloc(((size_t)nv + 1) * sizeof(int32_t));
        phys = (int32_t *)malloc(((size_t)nv + 1) * sizeof(int32_t));
        fri = (int32_t *)malloc(((size_t)nv + 1) * sizeof(int32_t));
        frf = (int32_t *)malloc(((size_t)nv + 1) * sizeof(int32_t));
        P->kf = (e1_kfill *)malloc(((size_t)nv + 1) * sizeof(e1_kfill));
        P->code = (e1_ins *)malloc(((size_t)L->n + 1) * sizeof(e1_ins));
        if (!last || !phys || !fri || !frf || !P->kf || !P->code) goto malo;
        for (int v = 0; v < nv; v++) { last[v] = -1; phys[v] = -1; }
        for (int t = 0; t < L->n; t++) {
            const e1_vins *q = &L->v[t];
            if (q->op == E1K_DEAD) continue;
            if (q->a >= 0) last[q->a] = t;
            if (q->b >= 0 && q->op != E1K_CHAIN && q->op != E1K_CHAINL) last[q->b] = t;
            if (q->c >= 0) last[q->c] = t;
        }
        for (int o = 0; o < n_out; o++) if (out_v[o] >= 0) last[out_v[o]] = INT32_MAX;
        int nri = 0, nrf = 0, nfi = 0, nff = 0;
        for (int v = 0; v < nv; v++) {
            if (!L->vpin[v] || last[v] < 0) continue;
            if (L->vf64[v]) phys[v] = nrf++; else phys[v] = nri++;
            if (L->vpin[v] == 1) P->kf[P->n_kf++] = (e1_kfill){(uint16_t)phys[v], L->vf64[v], L->vk[v]};
        }
        for (int j = 0; j < n_in; j++) if (in_v[j] >= 0 && last[in_v[j]] >= 0) P->in_reg[j] = (int16_t)phys[in_v[j]];
        for (int t = 0; t < L->n; t++) {
            const e1_vins *q = &L->v[t];
            if (q->op == E1K_DEAD) continue;
            bool df = L->vf64[q->d];
            int pd = df ? (nff ? frf[--nff] : nrf++) : (nfi ? fri[--nfi] : nri++);
            phys[q->d] = pd;
            bool cad = (q->op == E1K_CHAIN || q->op == E1K_CHAINL);
            int pd2 = 0;
            if (cad) { pd2 = nfi ? fri[--nfi] : nri++; phys[q->b] = pd2; }
            int opv[3] = {q->a, cad ? -1 : q->b, q->c};
            for (int s = 0; s < 3; s++) {
                int v = opv[s];
                if (v < 0 || last[v] != t || L->vpin[v]) continue;
                if ((s >= 1 && opv[0] == v) || (s == 2 && opv[1] == v)) continue;
                if (L->vf64[v]) frf[nff++] = phys[v]; else fri[nfi++] = phys[v];
            }
            if (last[q->d] < 0) { if (df) frf[nff++] = pd; else fri[nfi++] = pd; }
            if (cad && last[q->b] < 0) fri[nfi++] = pd2;
            if (nri > E1_MAX_REGS || nrf > E1_MAX_REGS) goto malo;
            e1_ins *pi = &P->code[P->n_code++];
            memset(pi, 0, sizeof(*pi));
            pi->op = q->op;
            pi->sh = q->sh;
            pi->d = (uint16_t)pd;
            pi->a = (uint16_t)(q->a >= 0 ? phys[q->a] : 0);
            pi->b = (uint16_t)(cad ? pd2 : q->b >= 0 ? phys[q->b] : 0);
            pi->c = (uint16_t)(q->c >= 0 ? phys[q->c] : 0);
            pi->k = q->k;
            pi->k2 = q->k2;
            pi->m = q->m;
        }
        P->n_ri = nri;
        P->n_rf = nrf;
        P->pasos = L->ps; P->n_pasos = L->nps; L->ps = NULL;
#if defined(KRIPTA_KP16)
        P->kp16c = NULL;
        for (int c = 0; c < P->n_code; c++) {
            e1_ins *z = &P->code[c];
            if (z->op != E1K_CHAINL) continue;
            z->pad = 0;
            if (!P->kp16c && !(P->kp16c = (int16_t *)calloc((size_t)P->n_pasos + 1, sizeof(int16_t)))) continue;
            uint32_t par = 0; int modo = kp16_prueba(P->pasos + z->k, z->k2, P->kp16c + z->k, &par);
            if (modo) { z->pad = (uint16_t)modo; z->m = par; }
        }
#endif
        for (int o = 0; o < n_out; o++) P->out_reg[o] = (out_v[o] >= 0) ? phys[out_v[o]] : -1;
        size_t por_punto = (size_t)nri * 4 + (size_t)nrf * 8;
        size_t lanes = por_punto ? (size_t)(192 * 1024) / por_punto : E1_L;
        if (lanes > E1_L) lanes = E1_L;
        if (lanes < 64) lanes = 64;
#if defined(KRIPTA_KP_CADENA)
        /* con una cadena perezosa, lotes múltiplos de KP_G y de E1_CB, para no dejar bloques a medias */
        bool kp_hay = false;
        for (int c = 0; c < P->n_code; c++) if (P->code[c].op == E1K_CHAINL) kp_hay = true;
        if (kp_hay && lanes >= KP_GL) lanes -= lanes % KP_GL;
#endif
        P->lanes = (int)(lanes & ~(size_t)(E1_CB - 1));
    }
    goto fin;
malo:
    e1_free(P);
    P = NULL;
fin:
    free(live);
    free(R);
    free(L->vi);
    free(L->vfreg);
    free(L->v);
    free(L->vf64);
    free(L->vpin);
    free(L->vk);
    free(L->ps);
    free(last);
    free(phys);
    free(fri);
    free(frf);
    return P;
}

/* ---------------------------------------------------------------- ejecución */

#if defined(__GNUC__) || defined(__clang__)
#define E1_R __restrict__
#else
#define E1_R
#endif

#if defined(KRIPTA_KP_CADENA)
/* Núcleo de la cadena perezosa (E1K_CHAINL). Entradas r0 (a) y l0 (c); salidas r final (dr) y l final (dl).
 * Reducción perezosa con vqdmulhq_s32, 40 carriles en registros, dos rondas por iteración (los papeles de
 * x e y se intercambian sin mover registros), barrera de registros y desenrollado completo: adaptados de
 * kret-pdf-engine arena-5f0974a (commit 5f0974a), src/bp_int_shade.h (ps_int_shade_row), © no0bie,
 * AGPL-3.0-only. Aquí la ronda impar también es perezosa y la corrección final es vminq_u32(x, x - D).
 * Validez: kp_cadena (cota de intervalos). Los carriles de relleno repiten el primer punto del bloque. */
static void kp_cadena_run(const int32_t *E1_R r0, const int32_t *E1_R l0, int32_t *E1_R dr, int32_t *E1_R dl,
                          int n, const e1_paso *ps, int np) {
    const uint32_t Du = ps[0].D;
    const int32_t inv0 = (int32_t)(2147483648u / Du);
    for (int i0 = 0; i0 < n; i0 += KP_G) {
        int cnt = (n - i0 < KP_G) ? n - i0 : KP_G;
        int32_t a[KP_G], b[KP_G];       /* a = l, b = r */
        for (int j = 0; j < KP_G; j++) { int s = i0 + (j < cnt ? j : 0); a[j] = l0[s]; b[j] = r0[s]; }
#if defined(__aarch64__)
        int32x4_t ax[KP_NV], by[KP_NV];
        for (int j = 0; j < KP_NV; j++) { ax[j] = vld1q_s32(a + j * 4); by[j] = vld1q_s32(b + j * 4); }
#if KP_ESC > 0
        uint32_t sa[KP_ESC], sb[KP_ESC];
        for (int s = 0; s < KP_ESC; s++) { sa[s] = (uint32_t)a[4 * KP_NV + s]; sb[s] = (uint32_t)b[4 * KP_NV + s]; }
#endif
        int32x4_t inv = vdupq_n_s32(inv0);
        int32x4_t mod = vdupq_n_s32((int32_t)Du);
        __asm__ volatile("" : "+w"(inv), "+w"(mod));
        int i = 0;
        for (; i + 1 < np; i += 2) {
            int32x4_t c1 = vld1q_dup_s32((const int32_t *)&ps[i].k2);
            int32x4_t c2 = vld1q_dup_s32((const int32_t *)&ps[i + 1].k2);
#pragma clang loop unroll(full)
            for (int j = 0; j < KP_NV; j++) {
                int32x4_t tt = vmlaq_s32(vaddq_s32(ax[j], c1), by[j], by[j]);
                int32x4_t qq = vqdmulhq_s32(tt, inv);
                int32x4_t n1 = vmlsq_s32(tt, qq, mod);
                tt = vmlaq_s32(vaddq_s32(by[j], c2), n1, n1);
                qq = vqdmulhq_s32(tt, inv);
                by[j] = vmlsq_s32(tt, qq, mod);
                ax[j] = n1;
            }
#if KP_ESC > 0
            /* carriles escalares: la misma ronda perezosa en registros enteros (madd, mul, lsr, msub) */
            {
                const uint32_t k1 = ps[i].k2, k2 = ps[i + 1].k2;
#pragma clang loop unroll(full)
                for (int s = 0; s < KP_ESC; s++) {
                    uint32_t x = sa[s], y = sb[s];
                    uint32_t t1 = x + k1 + y * y;
                    uint32_t m1 = t1 - (uint32_t)(((uint64_t)t1 * (uint32_t)inv0) >> 31) * Du;
                    uint32_t t2 = y + k2 + m1 * m1;
                    sb[s] = t2 - (uint32_t)(((uint64_t)t2 * (uint32_t)inv0) >> 31) * Du;
                    sa[s] = m1;
                    __asm__ volatile("" : "+r"(sa[s]), "+r"(sb[s]));
                }
            }
#endif
        }
        if (i < np) {
            int32x4_t c1 = vld1q_dup_s32((const int32_t *)&ps[i].k2);
            for (int j = 0; j < KP_NV; j++) {
                int32x4_t tt = vmlaq_s32(vaddq_s32(ax[j], c1), by[j], by[j]);
                int32x4_t n1 = vmlsq_s32(tt, vqdmulhq_s32(tt, inv), mod);
                ax[j] = by[j];
                by[j] = n1;
            }
#if KP_ESC > 0
            for (int s = 0; s < KP_ESC; s++) {
                uint32_t t1 = sa[s] + ps[i].k2 + sb[s] * sb[s];
                sa[s] = sb[s];
                sb[s] = t1 - (uint32_t)(((uint64_t)t1 * (uint32_t)inv0) >> 31) * Du;
            }
#endif
        }
#if KP_ESC > 0
        for (int s = 0; s < KP_ESC; s++) {
            a[4 * KP_NV + s] = (int32_t)(sa[s] >= Du ? sa[s] - Du : sa[s]);
            b[4 * KP_NV + s] = (int32_t)(sb[s] >= Du ? sb[s] - Du : sb[s]);
        }
#endif
        for (int j = 0; j < KP_NV; j++) {
            uint32x4_t x = vreinterpretq_u32_s32(ax[j]), y = vreinterpretq_u32_s32(by[j]);
            uint32x4_t m = vreinterpretq_u32_s32(mod);
            vst1q_s32(a + j * 4, vreinterpretq_s32_u32(vminq_u32(x, vsubq_u32(x, m))));
            vst1q_s32(b + j * 4, vreinterpretq_s32_u32(vminq_u32(y, vsubq_u32(y, m))));
        }
#else
        /* misma aritmética en C (sqdmulh sin saturación: (2*t*inv) >> 32), para probar fuera de arm64 */
        for (int i = 0; i < np; i++) {
            const uint32_t kk = ps[i].k2;
            for (int j = 0; j < KP_G; j++) {
                int32_t tt = (int32_t)((uint32_t)a[j] + (uint32_t)b[j] * (uint32_t)b[j] + kk);
                int32_t qq = (int32_t)(((int64_t)tt * inv0 * 2) >> 32);
                a[j] = b[j];
                b[j] = (int32_t)((uint32_t)tt - (uint32_t)qq * Du);
            }
        }
        for (int j = 0; j < KP_G; j++) {
            if ((uint32_t)a[j] >= Du) a[j] -= (int32_t)Du;
            if ((uint32_t)b[j] >= Du) b[j] -= (int32_t)Du;
        }
#endif
        for (int j = 0; j < cnt; j++) { dr[i0 + j] = b[j]; dl[i0 + j] = a[j]; }
    }
}
#endif

#if defined(KRIPTA_KP16)
/* KP16: núcleo de 16 bits (ver kp16_prueba). Bloques de KP16_G puntos: KP16_NV vectores de 8 carriles para x
 * (= l) e y (= r), dos rondas por iteración intercambiando los papeles, y KP16_ESC carriles escalares que hacen
 * la cadena perezosa de 32 bits de kp_cadena_run con las entradas exactas. Relleno: el primer punto del bloque. */
static inline int32_t kp16_canon(int32_t v, int32_t p) { v %= p; return v < 0 ? v + p : v; }
#if !defined(KP16_LD)
#define KP16_LD 0          /* 1: clave cargada con ld1r en cada vector (en el M6, un 13 % más lento) */
#endif
#if defined(__aarch64__)
static inline int16x8_t kp16_ld1r(const int16_t *p) {
    int16x8_t r;
    __asm__ volatile("ld1r {%0.8h}, [%1]" : "=w"(r) : "r"(p), "m"(*p));
    return r;
}
#endif
#if !defined(__aarch64__)
static inline int16_t kp16_w(int32_t v) { return (int16_t)(uint16_t)(uint32_t)v; }
static inline int16_t kp16_sat(int64_t v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
static inline int16_t kp16_qrdmulh(int16_t a, int16_t b) { return kp16_sat((2 * (int64_t)a * b + 32768) >> 16); }
static inline int16_t kp16_qrdmlah(int16_t c, int16_t a, int16_t b) {
    return kp16_sat(((int64_t)c * 65536 + 2 * (int64_t)a * b + 32768) >> 16);
}
#endif
static void kp16_run(const int32_t *E1_R r0, const int32_t *E1_R l0, int32_t *E1_R dr, int32_t *E1_R dl,
                     int n, const e1_paso *ps, int np, const int16_t *cs, uint32_t par, int modo) {
    const int32_t p = (int32_t)ps[0].D;
    const int16_t R = (int16_t)(uint16_t)(par & 0xFFFFu), nM = (int16_t)(uint16_t)(par >> 16);
#if KP16_ESC > 0
    const uint32_t Du = ps[0].D;
    const int32_t inv0 = (int32_t)(2147483648u / Du);
#endif
    enum { V = 8 * KP16_NV };
    for (int i0 = 0; i0 < n; i0 += KP16_G) {
        int cnt = (n - i0 < KP16_G) ? n - i0 : KP16_G;
        int16_t a[V], b[V];
        for (int j = 0; j < V; j++) {
            int s = i0 + (j < cnt ? j : 0);
            a[j] = (int16_t)kp16_canon(l0[s], p); b[j] = (int16_t)kp16_canon(r0[s], p);
        }
#if KP16_ESC > 0
        uint32_t sa[KP16_ESC], sb[KP16_ESC];
        for (int s = 0; s < KP16_ESC; s++) {
            int x = i0 + (V + s < cnt ? V + s : 0);
            sa[s] = (uint32_t)l0[x]; sb[s] = (uint32_t)r0[x];
        }
#endif
#if defined(__aarch64__)
        int16x8_t X[KP16_NV], Y[KP16_NV];
        for (int j = 0; j < KP16_NV; j++) { X[j] = vld1q_s16(a + 8 * j); Y[j] = vld1q_s16(b + 8 * j); }
        int16x8_t vR = vdupq_n_s16(R), vM = vdupq_n_s16(nM), vP = vdupq_n_s16((int16_t)p);
        __asm__ volatile("" : "+w"(vR), "+w"(vM), "+w"(vP));
#if defined(__ARM_FEATURE_QRDMX) && KP16_LD
        /* t se carga de memoria en cada vector (puerto de carga) en lugar de copiar un registro con la clave */
#define KP16_T(c, s) (modo == 3 ? vqrdmlahq_s16(kp16_ld1r(cs + (c)), (s), vM) : vaddq_s16(kp16_ld1r(cs + (c)), vqrdmulhq_s16((s), vM)))
#elif defined(__ARM_FEATURE_QRDMX)
#define KP16_T(c, s) (modo == 3 ? vqrdmlahq_s16((c), (s), vM) : vaddq_s16((c), vqrdmulhq_s16((s), vM)))
#else
#define KP16_T(c, s) vaddq_s16((c), vqrdmulhq_s16((s), vM))
#endif
#define KP16_RONDA(x, y, c) do { int16x8_t h_ = vqrdmulhq_s16((y), (y)); (x) = vmlaq_s16((x), (y), (y)); \
        (x) = vmlsq_s16((x), h_, vR); int16x8_t t_ = KP16_T((c), (x)); (x) = vmlaq_s16((x), t_, vP); } while (0)
        int i = 0;
#if defined(KP16_MODO1)
        modo = 1;
#endif
#if defined(__ARM_FEATURE_QRDMX) && KP16_LD
#define KP16_C1 i
#define KP16_C2 (i + 1)
#else
#define KP16_C1 c1
#define KP16_C2 c2
#endif
        if (modo == 3) {
            for (; i + 1 < np; i += 2) {
                int16x8_t c1 = vld1q_dup_s16(cs + i), c2 = vld1q_dup_s16(cs + i + 1); (void)c1; (void)c2;
#pragma clang loop unroll(full)
                for (int j = 0; j < KP16_NV; j++) { KP16_RONDA(X[j], Y[j], KP16_C1); KP16_RONDA(Y[j], X[j], KP16_C2); }
#if KP16_ESC > 0
                for (int s = 0; s < KP16_ESC; s++) {
                    uint32_t t1 = sa[s] + ps[i].k2 + sb[s] * sb[s];
                    uint32_t m1 = t1 - (uint32_t)(((uint64_t)t1 * (uint32_t)inv0) >> 31) * Du;
                    uint32_t t2 = sb[s] + ps[i + 1].k2 + m1 * m1;
                    sb[s] = t2 - (uint32_t)(((uint64_t)t2 * (uint32_t)inv0) >> 31) * Du;
                    sa[s] = m1;
                    __asm__ volatile("" : "+r"(sa[s]), "+r"(sb[s]));
                }
#endif
            }
        } else {
            for (; i + 1 < np; i += 2) {
                int16x8_t c1 = vld1q_dup_s16(cs + i), c2 = vld1q_dup_s16(cs + i + 1); (void)c1; (void)c2;
#pragma clang loop unroll(full)
                for (int j = 0; j < KP16_NV; j++) { KP16_RONDA(X[j], Y[j], KP16_C1); KP16_RONDA(Y[j], X[j], KP16_C2); }
#if KP16_ESC > 0
                for (int s = 0; s < KP16_ESC; s++) {
                    uint32_t t1 = sa[s] + ps[i].k2 + sb[s] * sb[s];
                    uint32_t m1 = t1 - (uint32_t)(((uint64_t)t1 * (uint32_t)inv0) >> 31) * Du;
                    uint32_t t2 = sb[s] + ps[i + 1].k2 + m1 * m1;
                    sb[s] = t2 - (uint32_t)(((uint64_t)t2 * (uint32_t)inv0) >> 31) * Du;
                    sa[s] = m1;
                    __asm__ volatile("" : "+r"(sa[s]), "+r"(sb[s]));
                }
#endif
            }
        }
        bool impar = i < np;
        if (impar) {
            int16x8_t c1 = vld1q_dup_s16(cs + i); (void)c1;
            for (int j = 0; j < KP16_NV; j++) KP16_RONDA(X[j], Y[j], KP16_C1);
#if KP16_ESC > 0
            for (int s = 0; s < KP16_ESC; s++) {
                uint32_t t1 = sa[s] + ps[i].k2 + sb[s] * sb[s];
                sa[s] = sb[s];
                sb[s] = t1 - (uint32_t)(((uint64_t)t1 * (uint32_t)inv0) >> 31) * Du;
            }
#endif
        }
#undef KP16_RONDA
#undef KP16_T
#undef KP16_C1
#undef KP16_C2
        /* tras un número impar de rondas, x guarda la r nueva e y la l */
        for (int j = 0; j < KP16_NV; j++) {
            vst1q_s16(a + 8 * j, impar ? Y[j] : X[j]);
            vst1q_s16(b + 8 * j, impar ? X[j] : Y[j]);
        }
#else
        /* misma aritmética de 16 bits en C, instrucción a instrucción, para probar fuera de arm64 */
        for (int i = 0; i < np; i++) {
            for (int j = 0; j < V; j++) {
                int16_t x = a[j], y = b[j];
                int16_t h = kp16_qrdmulh(y, y);
                int16_t s = kp16_w(x + (int32_t)y * y);
                s = kp16_w(s - (int32_t)h * R);
                int16_t t = (modo == 3) ? kp16_qrdmlah(cs[i], s, nM) : kp16_w(cs[i] + kp16_qrdmulh(s, nM));
                a[j] = y; b[j] = kp16_w(s + (int32_t)t * p);
            }
#if KP16_ESC > 0
            for (int s = 0; s < KP16_ESC; s++) {
                uint32_t t1 = sa[s] + ps[i].k2 + sb[s] * sb[s];
                sa[s] = sb[s];
                sb[s] = t1 - (uint32_t)(((uint64_t)t1 * (uint32_t)inv0) >> 31) * Du;
            }
#endif
        }
#endif
        for (int j = 0; j < V && j < cnt; j++) { dr[i0 + j] = kp16_canon(b[j], p); dl[i0 + j] = kp16_canon(a[j], p); }
#if KP16_ESC > 0
        for (int s = 0; s < KP16_ESC && V + s < cnt; s++) {
            dr[i0 + V + s] = (int32_t)(sb[s] >= Du ? sb[s] - Du : sb[s]);
            dl[i0 + V + s] = (int32_t)(sa[s] >= Du ? sa[s] - Du : sa[s]);
        }
#endif
    }
}
#endif

static void e1_run(const e1_prog *P, int32_t *I, double *F, int n, int L) {
    const e1_ins *end = P->code + P->n_code;
    for (const e1_ins *q = P->code; q < end; q++) {
        int32_t *E1_R di = I + (size_t)q->d * L;
        const int32_t *E1_R ai = I + (size_t)q->a * L;
        const int32_t *E1_R bi = I + (size_t)q->b * L;
        const int32_t *E1_R ci = I + (size_t)q->c * L;
        double *E1_R df = F + (size_t)q->d * L;
        const double *E1_R af = F + (size_t)q->a * L;
        const double *E1_R bf = F + (size_t)q->b * L;
        const uint32_t k = (uint32_t)q->k, k2 = (uint32_t)q->k2;
#if defined(__aarch64__)
        const uint32_t m = q->m;    /* parte alta de 32x32: umull/umull2 + uzp2 */
#else
        const uint64_t m = q->m;    /* gcc x86: así elige el producto de 64 bits en AVX-512 (medido) */
#endif
        const int sh = q->sh;
        const uint32_t D = (q->k < 0) ? 0u - (uint32_t)q->k : (uint32_t)q->k;
        const uint32_t sk = (q->k < 0) ? 0xFFFFFFFFu : 0u;
#define LOOP for (int i = 0; i < n; i++)
#define U(x) ((uint32_t)(x))
#if defined(__aarch64__)
#define MAGQ(t) (((uint32_t)(((uint64_t)(uint32_t)(t) * m) >> 32)) >> sh)
#else
#define MAGQ(t) ((uint32_t)(((uint64_t)(uint32_t)(t) * m) >> (sh + 32)))
#endif
        switch (q->op) {
            case E1K_I2F: LOOP df[i] = (double)ai[i]; break;
            case E1K_F2I: LOOP di[i] = (int32_t)af[i]; break;
            case E1K_ADD_I: LOOP di[i] = (int32_t)(U(ai[i]) + U(bi[i])); break;
            case E1K_SUB_I: LOOP di[i] = (int32_t)(U(ai[i]) - U(bi[i])); break;
            case E1K_MUL_I: LOOP di[i] = (int32_t)(U(ai[i]) * U(bi[i])); break;
            case E1K_ADDK_I: LOOP di[i] = (int32_t)(U(ai[i]) + k); break;
            case E1K_SUBK_I: LOOP di[i] = (int32_t)(U(ai[i]) - k); break;
            case E1K_RSUBK_I: LOOP di[i] = (int32_t)(k - U(ai[i])); break;
            case E1K_MULK_I: LOOP di[i] = (int32_t)(U(ai[i]) * k); break;
            case E1K_NEG_I: LOOP di[i] = (int32_t)(0u - U(ai[i])); break;
            case E1K_ABS_I: LOOP di[i] = ai[i] < 0 ? (int32_t)(0u - U(ai[i])) : ai[i]; break;
            case E1K_MODK_U: LOOP { uint32_t t = U(ai[i]); di[i] = (int32_t)(t - MAGQ(t) * D); } break;
            case E1K_MODK_S: LOOP {
                uint32_t s = U(ai[i] >> 31);
                uint32_t t = (U(ai[i]) ^ s) - s;
                uint32_t r = t - MAGQ(t) * D;
                di[i] = (int32_t)((r ^ s) - s);
            } break;
            case E1K_IDIVK_U: LOOP { uint32_t qq = MAGQ(U(ai[i])); di[i] = (int32_t)((qq ^ sk) - sk); } break;
            case E1K_IDIVK_S: LOOP {
                uint32_t s = U(ai[i] >> 31);
                uint32_t t = (U(ai[i]) ^ s) - s;
                uint32_t sg = s ^ sk;
                di[i] = (int32_t)((MAGQ(t) ^ sg) - sg);
            } break;
            case E1K_MOD_I: LOOP { int64_t d = bi[i]; di[i] = d ? (int32_t)((int64_t)ai[i] % d) : 0; } break;
            case E1K_IDIV_I: LOOP { int64_t d = bi[i]; di[i] = d ? (int32_t)((int64_t)ai[i] / d) : 0; } break;
            case E1K_EQ_I: LOOP di[i] = ai[i] == bi[i]; break;
            case E1K_NE_I: LOOP di[i] = ai[i] != bi[i]; break;
            case E1K_LT_I: LOOP di[i] = ai[i] < bi[i]; break;
            case E1K_LE_I: LOOP di[i] = ai[i] <= bi[i]; break;
            case E1K_GT_I: LOOP di[i] = ai[i] > bi[i]; break;
            case E1K_GE_I: LOOP di[i] = ai[i] >= bi[i]; break;
            case E1K_AND_I: LOOP di[i] = ai[i] & bi[i]; break;
            case E1K_OR_I: LOOP di[i] = ai[i] | bi[i]; break;
            case E1K_XOR_I: LOOP di[i] = ai[i] ^ bi[i]; break;
            case E1K_NOT_I: LOOP di[i] = ~ai[i]; break;
            case E1K_BNOT_I: LOOP di[i] = ai[i] == 0; break;
            case E1K_SHLK_I: LOOP di[i] = (int32_t)(U(ai[i]) << k); break;
            case E1K_SHRK_I: LOOP di[i] = (int32_t)(U(ai[i]) >> k); break;
            case E1K_LIN_M: LOOP di[i] = (int32_t)(U(ai[i]) * U(bi[i]) + k2); break;
            case E1K_LIN_MC: LOOP di[i] = (int32_t)(U(ai[i]) * U(bi[i]) + U(ci[i]) + k2); break;
            case E1K_LIN_C: LOOP di[i] = (int32_t)(U(ai[i]) + U(ci[i]) + k2); break;
            case E1K_LMOD_K: LOOP { uint32_t t = U(ai[i]) + k2; di[i] = (int32_t)(t - MAGQ(t) * D); } break;
            case E1K_LMOD_M: LOOP { uint32_t t = U(ai[i]) * U(bi[i]) + k2; di[i] = (int32_t)(t - MAGQ(t) * D); } break;
            case E1K_LMOD_MC: LOOP { uint32_t t = U(ai[i]) * U(bi[i]) + U(ci[i]) + k2; di[i] = (int32_t)(t - MAGQ(t) * D); } break;
            case E1K_LMOD_C: LOOP { uint32_t t = U(ai[i]) + U(ci[i]) + k2; di[i] = (int32_t)(t - MAGQ(t) * D); } break;
            case E1K_CHAIN: {
                /* pasos encadenados con r, l en registros; E1_CB lotes independientes dan paralelismo */
                const e1_paso *ps = P->pasos + q->k;
                const int np = q->k2;
                int32_t *E1_R dl = I + (size_t)q->b * L;
                for (int i0 = 0; i0 < n; i0 += E1_CB) {
                    uint32_t r[E1_CB], l[E1_CB];
                    for (int i = 0; i < E1_CB; i++) { r[i] = U(ai[i0 + i]); l[i] = U(ci[i0 + i]); }
                    for (int j = 0; j < np; j++) {
                        const uint32_t kk = ps[j].k2, DD = ps[j].D;
#if defined(__aarch64__)
                        const uint32_t mm = ps[j].m;
#else
                        const uint64_t mm = ps[j].m;
#endif
                        const int ss = (int)ps[j].sh;
                        for (int i = 0; i < E1_CB; i++) {
                            uint32_t y = r[i], tt = y * y + l[i] + kk;
#if defined(__aarch64__)
                            uint32_t qq = ((uint32_t)(((uint64_t)tt * mm) >> 32)) >> ss;
#else
                            uint32_t qq = (uint32_t)(((uint64_t)tt * mm) >> (ss + 32));
#endif
                            l[i] = y;
                            r[i] = tt - qq * DD;
                        }
                    }
                    for (int i = 0; i < E1_CB; i++) { di[i0 + i] = (int32_t)r[i]; dl[i0 + i] = (int32_t)l[i]; }
                }
                break;
            }
#if defined(KRIPTA_KP_CADENA)
            case E1K_CHAINL:
#if defined(KRIPTA_KP16)
                if (q->pad) {
                    kp16_run(ai, ci, di, I + (size_t)q->b * L, n, P->pasos + q->k, q->k2, P->kp16c + q->k, q->m, q->pad);
                    break;
                }
#endif
                kp_cadena_run(ai, ci, di, I + (size_t)q->b * L, n, P->pasos + q->k, q->k2);
                break;
#endif
            case E1K_LMOD_SC: LOOP { uint32_t y = U(ai[i]); uint32_t t = y * y + U(ci[i]) + k2; di[i] = (int32_t)(t - MAGQ(t) * D); } break;
            case E1K_LDIV_K: LOOP { uint32_t t = U(ai[i]) + k2; di[i] = (int32_t)((MAGQ(t) ^ sk) - sk); } break;
            case E1K_LDIV_M: LOOP { uint32_t t = U(ai[i]) * U(bi[i]) + k2; di[i] = (int32_t)((MAGQ(t) ^ sk) - sk); } break;
            case E1K_LDIV_MC: LOOP { uint32_t t = U(ai[i]) * U(bi[i]) + U(ci[i]) + k2; di[i] = (int32_t)((MAGQ(t) ^ sk) - sk); } break;
            case E1K_LDIV_C: LOOP { uint32_t t = U(ai[i]) + U(ci[i]) + k2; di[i] = (int32_t)((MAGQ(t) ^ sk) - sk); } break;
            case E1K_ADD_F: LOOP df[i] = af[i] + bf[i]; break;
            case E1K_SUB_F: LOOP df[i] = af[i] - bf[i]; break;
            case E1K_MUL_F: LOOP df[i] = af[i] * bf[i]; break;
            case E1K_DIV_F: {
                LOOP { double d = bf[i]; df[i] = (d != 0.0) ? (af[i] / d) : 0.0; }
                /* signo del cero: con -ffast-math el guarda de K0 puede devolver el divisor (-0) o +0
                 * según cómo lo compile; los ceros se rehacen con el intérprete de K0 */
                LOOP if (df[i] == 0.0) { double v2[2] = {af[i], bf[i]}; uint8_t f2[2] = {0, 0};
                                         df[i] = e1_fold(PS_OP_DIV, v2, f2, 2, NULL); }
                break;
            }
            case E1K_NEG_F: LOOP df[i] = -af[i]; break;
            case E1K_ABS_F: LOOP df[i] = fabs(af[i]); break;
            case E1K_FLOOR_F: LOOP df[i] = floor(af[i]); break;
            case E1K_CEIL_F: LOOP df[i] = ceil(af[i]); break;
            case E1K_TRUNC_F: LOOP df[i] = trunc(af[i]); break;
            case E1K_ROUND_F: LOOP df[i] = ps_round_val(af[i]); break;
            case E1K_CVI_F: {
                LOOP df[i] = (double)(int64_t)af[i];
                LOOP if (df[i] == 0.0) { uint8_t f1 = 0; df[i] = e1_fold(PS_OP_CVI, af + i, &f1, 1, NULL); }  /* idem */
                break;
            }
            case E1K_EQ_F: LOOP di[i] = af[i] == bf[i]; break;
            case E1K_NE_F: LOOP di[i] = af[i] != bf[i]; break;
            case E1K_LT_F: LOOP di[i] = af[i] < bf[i]; break;
            case E1K_LE_F: LOOP di[i] = af[i] <= bf[i]; break;
            case E1K_GT_F: LOOP di[i] = af[i] > bf[i]; break;
            case E1K_GE_F: LOOP di[i] = af[i] >= bf[i]; break;
            case E1K_GEN1_F: case E1K_GEN2_F: {
                int na = (q->op == E1K_GEN1_F) ? 1 : 2;
                static const uint8_t fl0[2] = {0, 0};
                LOOP {
                    double v[2] = {af[i], (na > 1) ? bf[i] : 0.0};
                    df[i] = e1_fold(q->k, v, fl0, na, NULL);
                }
                break;
            }
            default:
                break;
        }
#undef LOOP
#undef U
#undef MAGQ
    }
}

typedef struct e1_ws {
    int32_t *I;
    double *F;
    int lanes;
} e1_ws;

static void e1_ws_free(e1_ws *w) { free(w->I); free(w->F); w->I = NULL; w->F = NULL; }

static bool e1_ws_init(e1_ws *w, const e1_prog *P) {
    int L = P->lanes;
    w->lanes = L;
    w->I = (int32_t *)malloc((size_t)(P->n_ri > 0 ? P->n_ri : 1) * L * sizeof(int32_t));
    w->F = (double *)malloc((size_t)(P->n_rf > 0 ? P->n_rf : 1) * L * sizeof(double));
    if (!w->I || !w->F) { e1_ws_free(w); return false; }
    for (int c = 0; c < P->n_kf; c++) {
        const e1_kfill *f = &P->kf[c];
        if (f->f64) { double *d = w->F + (size_t)f->reg * L; for (int i = 0; i < L; i++) d[i] = f->v; }
        else { int32_t *d = w->I + (size_t)f->reg * L; int32_t v = (int32_t)f->v; for (int i = 0; i < L; i++) d[i] = v; }
    }
    return true;
}

/* n puntos (u[i], v[i]) de una función tipo 4 E1; out[i * n_out + k] (como f1_eval_batch). */
static void e1_eval_batch(const bp_ps_func *fn, int n, const double *uin, const double *vin,
                          double *out, int n_out, e1_ws *w) {
    const e1_prog *P = fn->u.t4.prog->e1;
    int m = fn->n_in, no = fn->n_out;
    int L = w->lanes;
    uint8_t malo[E1_L];
    for (int c0 = 0; c0 < n; c0 += L) {
        int cn = (n - c0 < L) ? n - c0 : L;
        int np = (cn + E1_CB - 1) & ~(E1_CB - 1);   /* relleno con puntos válidos */
        if (np > L) np = L;
        for (int i = 0; i < cn; i++) malo[i] = 0;
        for (int k = 0; k < m; k++) {
            double d0 = fn->domain[2 * k], d1 = fn->domain[2 * k + 1];
            double *dst = (P->in_reg[k] >= 0) ? w->F + (size_t)P->in_reg[k] * L : NULL;
            for (int i = 0; i < np; i++) {
                int s = (i < cn) ? i : 0;
                double v = (k == 0) ? uin[c0 + s] : (k == 1) ? vin[c0 + s] : 0.0;
                v = (d0 <= d1) ? bp_clampd(v, d0, d1) : bp_clampd(v, d1, d0);
                if (v != v || e1_negzero(v)) {
                    /* NaN o -0: los intervalos no los suponen; ese punto lo hace K0 */
                    if (i < cn) malo[i] = 1;
                    v = (d0 <= d1) ? d0 : d1;
                }
                if (dst) dst[i] = v;
            }
        }
        e1_run(P, w->I, w->F, np, L);
        for (int i = 0; i < cn; i++) {
            double cout[16];
            if (malo[i]) {
                double cin[16];
                for (int k = 0; k < m; k++) {
                    double v = (k == 0) ? uin[c0 + i] : (k == 1) ? vin[c0 + i] : 0.0;
                    double d0 = fn->domain[2 * k], d1 = fn->domain[2 * k + 1];
                    cin[k] = (d0 <= d1) ? bp_clampd(v, d0, d1) : bp_clampd(v, d1, d0);
                }
                for (int j = 0; j < no; j++) cout[j] = 0.0;
                ps_prog_exec(fn->u.t4.prog, cin, m, cout, no);
            } else {
                for (int j = 0; j < no; j++) {
                    if (P->out_zero[j]) cout[j] = 0.0;
                    else if (P->out_f64[j]) cout[j] = w->F[(size_t)P->out_reg[j] * L + i];
                    else cout[j] = (double)w->I[(size_t)P->out_reg[j] * L + i];
                }
            }
            if (fn->range) {
                for (int j = 0; j < no; j++) {
                    double r0 = fn->range[2 * j], r1 = fn->range[2 * j + 1];
                    cout[j] = (r0 <= r1) ? bp_clampd(cout[j], r0, r1) : bp_clampd(cout[j], r1, r0);
                }
            }
            double *o = out + (size_t)(c0 + i) * n_out;
            for (int j = 0; j < n_out; j++) o[j] = (j < no) ? cout[j] : 0.0;
        }
    }
}

/* ---------------------------------------------------------------- compilación */

static e1_prog *e1_from_ast(const ps_ast_node *root, const bp_ps_func *fn) {
    if (!fn || fn->n_in < 0 || fn->n_in > 16 || fn->n_out < 1 || fn->n_out > 16 || !fn->domain) return NULL;
    e1_build B;
    memset(&B, 0, sizeof(B));
    e1_ent stk[BP_PS_STACK_MAX];
    int sp = 0;
    e1_prog *P = NULL;
    if (e1_symexec(&B, root->u.proc.items, root->u.proc.len, fn->n_in, stk, &sp)) {
#if defined(KRIPTA_KP_SONDA)
        kp_sonda_t[KP_S_SIM] = kp_ahora();
#endif
        P = e1_lower(&B, stk, sp, fn->n_in, fn->n_out, fn->domain);
    }
    free(B.nd);
    free(B.kh);
    return P;
}

#if defined(KRIPTA_KP16)
/* KP16: clase QoS «interactiva» (macOS) para el hilo que compila una función grande y para los que hacen
 * trozos, una vez por hilo. Sin ella el planificador del M6 da a estos hilos menos núcleos rápidos: en el
 * enigma, 27 ms más (datos16/tiempos16_qos.jsonl). Solo cambia dónde corren los hilos, no qué calculan. */
#if !defined(KP16_QOS)
#define KP16_QOS 1
#endif
#if defined(__APPLE__) && KP16_QOS
#include <pthread/qos.h>
static void kp16_qos_alta(void) {
    static _Thread_local int hecho;
    if (!hecho) { pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0); hecho = 1; }
}
#else
static void kp16_qos_alta(void) {}
#endif

#define KP16_GRANDE (256u * 1024u)   /* función "grande" (el enigma: 4,7 MB): su compilación va con QoS alta */
#endif

/* ps_compile_bytes con E1: un solo análisis sintáctico; el programa de K0/F1 se compila igual. */
static bp_ps_prog *e1_ps_compile_bytes(const uint8_t *src, size_t len, const bp_ps_func *fn) {
    (void)ps_compile_bytes;     /* lo sustituye esta función (analiza una vez para E1 y para F1/K0) */
    ps_ast_node root;
    ps_ast_arena arena = {0};
    ps_ast_scratch scr = {0};
    if (!ps_parse_program(src, len, &root, &arena, &scr)) {
        free(scr.items);
        ps_ast_arena_free(&arena);
        return NULL;
    }
    free(scr.items);
#if defined(KRIPTA_KP_SONDA)
    kp_sonda_t[KP_S_PARSE] = kp_ahora();
#endif
#if defined(KRIPTA_KP16)
    if (len >= KP16_GRANDE) kp16_qos_alta();
#endif
    e1_prog *e1 = e1_from_ast(&root, fn);
#if defined(KRIPTA_KP_SONDA)
    kp_sonda_t[KP_S_E1] = kp_ahora();
#endif
    bp_ps_prog *prog = f1_compile(&root);
    if (!prog) {
        prog = (bp_ps_prog *)calloc(1, sizeof(bp_ps_prog));
        if (prog && !compile_proc_items(prog, root.u.proc.items, root.u.proc.len, 0)) {
            ps_prog_free(prog);
            prog = NULL;
        }
    }
    ps_ast_arena_free(&arena);
#if defined(KRIPTA_KP_SONDA)
    kp_sonda_t[KP_S_F1] = kp_ahora();
#endif
    if (!prog) { e1_free(e1); return NULL; }
    prog->e1 = e1;
    return prog;
}

/* ---------------------------------------------------------------- sombreado tipo 1 */

#define E1_ROWS 2

static bool e1_sh1_usable(const sh_type1_ctx *ctx) {
    if (ctx->n_funcs < 1 || ctx->n_funcs > 4) return false;
    for (int c = 0; c < ctx->n_funcs; c++) {
        const bp_ps_func *f = ctx->funcs[c];
        if (!f || f->kind != BP_FUNC_TYPE4 || !f->u.t4.prog || !f->u.t4.prog->e1) return false;
        if (f->n_in > 16 || f->n_out > 16) return false;
    }
    return true;
}

/* Mismas coordenadas, recortes y escritura que render_sh1_rows (y que render_sh1_rows_f1). */
static bool render_sh1_rows_e1(const sh_type1_ctx *ctx, int y0, int y1) {
    bp_surface *surf = ctx->surf;
    int w = surf->w;
    const uint8_t *cm = ctx->clip_mask;
    int cw = ctx->clip_w;
    int ch = ctx->clip_h;
    bool fast_opaque = (ctx->alpha == 1.0f && ctx->bm == BP_BM_NORMAL);
    int n_comp = (int)ctx->cs_kind;
    double du = ctx->inv.a;
    double dv = ctx->inv.b;
    if (y1 <= y0) return true;
    /* De E1_ROWS en E1_ROWS filas (la memoria no depende del alto de la superficie). */
    size_t cap = (size_t)w * E1_ROWS;
    f1_pt *pts = (f1_pt *)malloc(cap * sizeof(f1_pt));
    double *pu = (double *)malloc(cap * 2 * sizeof(double));
    double *ev = (double *)malloc(cap * 4 * sizeof(double));
    double *tmp = (double *)malloc(cap * sizeof(double));
    e1_ws ws[4];
    memset(ws, 0, sizeof(ws));
    bool ok = pts && pu && ev && tmp;
    for (int c = 0; ok && c < ctx->n_funcs; c++) ok = e1_ws_init(&ws[c], ctx->funcs[c]->u.t4.prog->e1);
    if (!ok) {
        /* Nada dibujado todavía: lo hace la ruta de siempre. */
        free(pts); free(pu); free(ev); free(tmp);
        for (int c = 0; c < 4; c++) e1_ws_free(&ws[c]);
        return false;
    }
    double *pv = pu + cap;
    for (int gy = y0; gy < y1; gy += E1_ROWS) {
    int gy1 = (gy + E1_ROWS < y1) ? gy + E1_ROWS : y1;
    int n = 0;
    for (int py = gy; py < gy1; py++) {
        double y_center = (double)py + 0.5;
        bool clip_y_ok = (!cm || py < ch);
        int px = 0;
        for (; px + 4 <= w; px += 4) {
            uint8_t m4[4] = {255, 255, 255, 255};
            if (cm) {
                if (!clip_y_ok || px + 3 >= cw) {
                    for (int l = 0; l < 4; l++) f1_sh1_push(ctx, py, px + l, clip_y_ok, pts, pu, pv, &n);
                    continue;
                }
                const uint8_t *mp = &cm[py * cw + px];
                m4[0] = mp[0]; m4[1] = mp[1]; m4[2] = mp[2]; m4[3] = mp[3];
                if ((m4[0] | m4[1] | m4[2] | m4[3]) == 0) continue;
                if (m4[0] == 0 || m4[1] == 0 || m4[2] == 0 || m4[3] == 0) {
                    for (int l = 0; l < 4; l++) f1_sh1_push(ctx, py, px + l, clip_y_ok, pts, pu, pv, &n);
                    continue;
                }
            }
            double u0, v0;
            bp_mat_apply(ctx->inv, (double)px + 0.5, y_center, &u0, &v0);
            double uv4[2][4] = {
                {u0, u0 + du, u0 + 2.0 * du, u0 + 3.0 * du},
                {v0, v0 + dv, v0 + 2.0 * dv, v0 + 3.0 * dv}
            };
            bool all_ok = true;
            for (int l = 0; l < 4; l++) {
                double u = uv4[0][l], v = uv4[1][l];
                if (ctx->has_bbox) {
                    double sx, sy;
                    bp_mat_apply(ctx->sh_mat, u, v, &sx, &sy);
                    if (sx < ctx->bbox[0] || sx > ctx->bbox[2] || sy < ctx->bbox[1] || sy > ctx->bbox[3]) {
                        all_ok = false; break;
                    }
                }
                if (u < ctx->dom[0] || u > ctx->dom[1] || v < ctx->dom[2] || v > ctx->dom[3]) {
                    all_ok = false; break;
                }
            }
            if (!all_ok) {
                for (int l = 0; l < 4; l++) f1_sh1_push(ctx, py, px + l, clip_y_ok, pts, pu, pv, &n);
                continue;
            }
            for (int l = 0; l < 4; l++) {
                pts[n] = (f1_pt){py * w + px + l, m4[l], 0};
                pu[n] = uv4[0][l];
                pv[n] = uv4[1][l];
                n++;
            }
        }
        for (; px < w; px++) f1_sh1_push(ctx, py, px, clip_y_ok, pts, pu, pv, &n);
    }
    /* Compactar los puntos que se evalúan (los de fondo no). */
    int ne = 0;
    for (int i = 0; i < n; i++) {
        if (pts[i].bg) continue;
        pu[ne] = pu[i];
        pv[ne] = pv[i];
        ne++;
    }
    if (ctx->n_funcs == 1) {
        e1_eval_batch(ctx->funcs[0], ne, pu, pv, ev, 4, &ws[0]);
    } else {
        for (int c = 0; c < ctx->n_funcs; c++) {
            e1_eval_batch(ctx->funcs[c], ne, pu, pv, tmp, 1, &ws[c]);
            for (int i = 0; i < ne; i++) ev[(size_t)i * 4 + c] = tmp[i];
        }
        for (int i = 0; i < ne; i++) for (int c = ctx->n_funcs; c < 4; c++) ev[(size_t)i * 4 + c] = 0.0;
    }
    for (int i = 0, k = 0; i < n; i++) {
        float sr, sg, sb;
        if (pts[i].bg) {
            sr = ctx->bg_rgb[0]; sg = ctx->bg_rgb[1]; sb = ctx->bg_rgb[2];
        } else {
            double lc[4] = {ev[(size_t)k * 4 + 0], ev[(size_t)k * 4 + 1], ev[(size_t)k * 4 + 2], ev[(size_t)k * 4 + 3]};
            if (ctx->n_funcs == 1) for (int c = n_comp; c < 4; c++) lc[c] = 0.0;
            k++;
            sh_comp_to_rgb(ctx->cs_kind, lc, n_comp, &sr, &sg, &sb);
        }
        sh_write_pixel(surf, pts[i].idx, sr, sg, sb, pts[i].mask, fast_opaque, ctx->alpha, ctx->bm);
    }
    }
    free(pts); free(pu); free(ev); free(tmp);
    for (int c = 0; c < 4; c++) e1_ws_free(&ws[c]);
    return true;
}

#if defined(KRIPTA_KP_TROZOS)
/* ---------------------------------------------------------------- KP_TROZOS (kret_port, 2026-12-19)
 * Reparto del sombreado tipo 1 con E1 en trozos de KP_TROZO_PX píxeles de una fila (múltiplo de 4, desde
 * el inicio de la fila) con el contador atómico de bp_p_repartir, en vez de pares de filas: el último
 * trozo de un núcleo lento deja menos cola. Cada píxel se calcula exactamente igual que en
 * render_sh1_rows_e1: los grupos de 4 siguen alineados con el inicio de la fila y la cola de la fila
 * (w no múltiplo de 4) va por f1_sh1_push igual que allí. La memoria de trabajo (lote E1 y búferes)
 * sale de un pequeño fondo por ranura, tomada y devuelta con CAS, para no pedir memoria por trozo. */
#if !defined(KRIPTA_OF1_SH1P)
#error "KRIPTA_KP_TROZOS va sobre KRIPTA_OF1_SH1P"
#endif
#if defined(KP_G)
#if defined(KRIPTA_KP16)
#define KP_TROZO_PX (KP_GL * ((200 + KP_GL / 2) / KP_GL > 0 ? (200 + KP_GL / 2) / KP_GL : 1))  /* ~200 px, bloques enteros */
#else
#define KP_TROZO_PX ((KP_GL == KP_G) ? 5 * KP_G : 2 * KP_GL)  /* bloques enteros del núcleo perezoso y múltiplo de 8 */
#endif
#else
#define KP_TROZO_PX 200
#endif
#define KP_RANURAS 64
static void of1_sh1_trozo(void *arg, int k);

typedef struct kp_sh1_ranura {
    f1_pt *pts;
    double *pu, *pv, *ev, *tmp;
    e1_ws ws[4];
    int lista;      /* 0 sin preparar, 1 lista, -1 sin memoria */
} kp_sh1_ranura;

typedef struct kp_sh1_job {
    const sh_type1_ctx *ctx;
    int por_fila;
    int ocupada[KP_RANURAS];
    kp_sh1_ranura r[KP_RANURAS];
} kp_sh1_job;

static void kp_ranura_libera(kp_sh1_ranura *s) {
    free(s->pts); free(s->pu); free(s->ev); free(s->tmp);
    for (int c = 0; c < 4; c++) e1_ws_free(&s->ws[c]);
    memset(s, 0, sizeof(*s));
}

static bool kp_ranura_prepara(kp_sh1_ranura *s, const sh_type1_ctx *ctx) {
    if (s->lista) return s->lista > 0;
    size_t cap = KP_TROZO_PX;
#if defined(KRIPTA_KP16)
    {   /* trozos lineales (kp_sh1_trozo16): hasta 3 píxeles de cola por cada fila que toque el trozo */
        int gpf = ctx->surf->w / 4;
        if (gpf < 1) gpf = 1;
        cap = KP_TROZO_PX + 3 * ((size_t)KP_TROZO_PX / 4 / (size_t)gpf + 2);
    }
#endif
    s->pts = (f1_pt *)malloc(cap * sizeof(f1_pt));
    s->pu = (double *)malloc(cap * 2 * sizeof(double));
    s->ev = (double *)malloc(cap * 4 * sizeof(double));
    s->tmp = (double *)malloc(cap * sizeof(double));
    bool ok = s->pts && s->pu && s->ev && s->tmp;
    for (int c = 0; ok && c < ctx->n_funcs; c++) ok = e1_ws_init(&s->ws[c], ctx->funcs[c]->u.t4.prog->e1);
    if (!ok) { kp_ranura_libera(s); s->lista = -1; return false; }
    s->pv = s->pu + cap;
    s->lista = 1;
    return true;
}

/* Fila py, píxeles [x0, x1): x0 múltiplo de 4; x1 múltiplo de 4 o igual a w. Mismo cuerpo que una fila de
 * render_sh1_rows_e1. */
/* Junta en el lote de la ranura (a partir de *pn) los puntos de la fila py, píxeles [x0, x1). */
static void kp_sh1_junta(const sh_type1_ctx *ctx, kp_sh1_ranura *s, int py, int x0, int x1, int *pn) {
    bp_surface *surf = ctx->surf;
    int w = surf->w;
    const uint8_t *cm = ctx->clip_mask;
    int cw = ctx->clip_w;
    int ch = ctx->clip_h;
    double du = ctx->inv.a;
    double dv = ctx->inv.b;
    f1_pt *pts = s->pts;
    double *pu = s->pu, *pv = s->pv;
    int n = *pn;
    double y_center = (double)py + 0.5;
    bool clip_y_ok = (!cm || py < ch);
    int px = x0;
    for (; px + 4 <= x1; px += 4) {
        uint8_t m4[4] = {255, 255, 255, 255};
        if (cm) {
            if (!clip_y_ok || px + 3 >= cw) {
                for (int l = 0; l < 4; l++) f1_sh1_push(ctx, py, px + l, clip_y_ok, pts, pu, pv, &n);
                continue;
            }
            const uint8_t *mp = &cm[py * cw + px];
            m4[0] = mp[0]; m4[1] = mp[1]; m4[2] = mp[2]; m4[3] = mp[3];
            if ((m4[0] | m4[1] | m4[2] | m4[3]) == 0) continue;
            if (m4[0] == 0 || m4[1] == 0 || m4[2] == 0 || m4[3] == 0) {
                for (int l = 0; l < 4; l++) f1_sh1_push(ctx, py, px + l, clip_y_ok, pts, pu, pv, &n);
                continue;
            }
        }
        double u0, v0;
        bp_mat_apply(ctx->inv, (double)px + 0.5, y_center, &u0, &v0);
        double uv4[2][4] = {
            {u0, u0 + du, u0 + 2.0 * du, u0 + 3.0 * du},
            {v0, v0 + dv, v0 + 2.0 * dv, v0 + 3.0 * dv}
        };
        bool all_ok = true;
        for (int l = 0; l < 4; l++) {
            double u = uv4[0][l], v = uv4[1][l];
            if (ctx->has_bbox) {
                double sx, sy;
                bp_mat_apply(ctx->sh_mat, u, v, &sx, &sy);
                if (sx < ctx->bbox[0] || sx > ctx->bbox[2] || sy < ctx->bbox[1] || sy > ctx->bbox[3]) {
                    all_ok = false; break;
                }
            }
            if (u < ctx->dom[0] || u > ctx->dom[1] || v < ctx->dom[2] || v > ctx->dom[3]) {
                all_ok = false; break;
            }
        }
        if (!all_ok) {
            for (int l = 0; l < 4; l++) f1_sh1_push(ctx, py, px + l, clip_y_ok, pts, pu, pv, &n);
            continue;
        }
        for (int l = 0; l < 4; l++) {
            pts[n] = (f1_pt){py * w + px + l, m4[l], 0};
            pu[n] = uv4[0][l];
            pv[n] = uv4[1][l];
            n++;
        }
    }
    if (x1 == w) for (; px < w; px++) f1_sh1_push(ctx, py, px, clip_y_ok, pts, pu, pv, &n);
    *pn = n;
}

/* Evalúa con E1 los n puntos juntados en la ranura y escribe sus píxeles. */
static void kp_sh1_evalua(const sh_type1_ctx *ctx, kp_sh1_ranura *s, int n) {
    bp_surface *surf = ctx->surf;
    bool fast_opaque = (ctx->alpha == 1.0f && ctx->bm == BP_BM_NORMAL);
    int n_comp = (int)ctx->cs_kind;
    f1_pt *pts = s->pts;
    double *pu = s->pu, *pv = s->pv, *ev = s->ev, *tmp = s->tmp;
    int ne = 0;
    for (int i = 0; i < n; i++) {
        if (pts[i].bg) continue;
        pu[ne] = pu[i];
        pv[ne] = pv[i];
        ne++;
    }
    if (ctx->n_funcs == 1) {
        e1_eval_batch(ctx->funcs[0], ne, pu, pv, ev, 4, &s->ws[0]);
    } else {
        for (int c = 0; c < ctx->n_funcs; c++) {
            e1_eval_batch(ctx->funcs[c], ne, pu, pv, tmp, 1, &s->ws[c]);
            for (int i = 0; i < ne; i++) ev[(size_t)i * 4 + c] = tmp[i];
        }
        for (int i = 0; i < ne; i++) for (int c = ctx->n_funcs; c < 4; c++) ev[(size_t)i * 4 + c] = 0.0;
    }
    for (int i = 0, k = 0; i < n; i++) {
        float sr, sg, sb;
        if (pts[i].bg) {
            sr = ctx->bg_rgb[0]; sg = ctx->bg_rgb[1]; sb = ctx->bg_rgb[2];
        } else {
            double lc[4] = {ev[(size_t)k * 4 + 0], ev[(size_t)k * 4 + 1], ev[(size_t)k * 4 + 2], ev[(size_t)k * 4 + 3]};
            if (ctx->n_funcs == 1) for (int c = n_comp; c < 4; c++) lc[c] = 0.0;
            k++;
            sh_comp_to_rgb(ctx->cs_kind, lc, n_comp, &sr, &sg, &sb);
        }
        sh_write_pixel(surf, pts[i].idx, sr, sg, sb, pts[i].mask, fast_opaque, ctx->alpha, ctx->bm);
    }
}

static void kp_sh1_seg(const sh_type1_ctx *ctx, kp_sh1_ranura *s, int py, int x0, int x1) {
    int n = 0;
    kp_sh1_junta(ctx, s, py, x0, x1, &n);
    kp_sh1_evalua(ctx, s, n);
}

static void kp_sh1_trozo(void *arg, int k) {
#if defined(KRIPTA_KP_SONDA)
    double t0 = kp_ahora();
#endif
    kp_sh1_job *J = (kp_sh1_job *)arg;
    const sh_type1_ctx *ctx = J->ctx;
    int py = k / J->por_fila, x0 = (k % J->por_fila) * KP_TROZO_PX;
    int x1 = x0 + KP_TROZO_PX;
    if (x1 > ctx->surf->w) x1 = ctx->surf->w;
    int i = 0;
    for (;; i = (i + 1) % KP_RANURAS) {
        int libre = 0;
        if (__atomic_compare_exchange_n(&J->ocupada[i], &libre, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
    }
    kp_sh1_ranura *s = &J->r[i];
    if (kp_ranura_prepara(s, ctx)) {
        kp_sh1_seg(ctx, s, py, x0, x1);
    } else {
        /* sin memoria: el mismo segmento, píxel a píxel por la ruta escalar de siempre */
        bool fast_opaque = (ctx->alpha == 1.0f && ctx->bm == BP_BM_NORMAL);
        bool clip_y_ok = (!ctx->clip_mask || py < ctx->clip_h);
        for (int px = x0; px < x1; px++) render_sh1_scalar_pixel(ctx, py, px, clip_y_ok, fast_opaque, (int)ctx->cs_kind);
    }
    __atomic_store_n(&J->ocupada[i], 0, __ATOMIC_RELEASE);
#if defined(KRIPTA_KP_SONDA)
    kp_sonda_hilo(t0, kp_ahora());
#endif
}

#if defined(KRIPTA_KP16)
/* KP16: trozos lineales. La imagen se recorre como una sola tira de grupos de 4 píxeles (gpf = w/4 por fila; la
 * cola de la fila, w % 4, va con su último grupo, como en render_sh1_rows_e1) y cada trozo son KP_TROZO_PX/4
 * grupos seguidos, aunque crucen de fila: el lote E1 llena bloques enteros del núcleo y no queda un bloque a
 * medias al final de cada fila (1000 = 10 x 96 + 40). Cada píxel se calcula igual que antes; solo cambia con
 * qué otros píxeles comparte lote, y E1 evalúa cada punto por separado. */
static void kp_sh1_trozo16(void *arg, int k) {
    kp16_qos_alta();
#if defined(KRIPTA_KP_SONDA)
    double t0 = kp_ahora();
#endif
    kp_sh1_job *J = (kp_sh1_job *)arg;
    const sh_type1_ctx *ctx = J->ctx;
    const int w = ctx->surf->w, gpf = w / 4;
    const long long tot = (long long)gpf * ctx->surf->h, U = KP_TROZO_PX / 4;
    long long u0 = (long long)k * U, u1 = u0 + U;
    if (u1 > tot) u1 = tot;
    int i = 0;
    for (;; i = (i + 1) % KP_RANURAS) {
        int libre = 0;
        if (__atomic_compare_exchange_n(&J->ocupada[i], &libre, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
    }
    kp_sh1_ranura *s = &J->r[i];
    bool ok = kp_ranura_prepara(s, ctx);
    bool fast_opaque = (ctx->alpha == 1.0f && ctx->bm == BP_BM_NORMAL);
    int n = 0;
    for (long long u = u0; u < u1;) {
        int py = (int)(u / gpf), g0 = (int)(u % gpf);
        int g1 = (u1 - u < gpf - g0) ? g0 + (int)(u1 - u) : gpf;
        int x0 = 4 * g0, x1 = (g1 == gpf) ? w : 4 * g1;
        if (ok) kp_sh1_junta(ctx, s, py, x0, x1, &n);
        else {
            bool clip_y_ok = (!ctx->clip_mask || py < ctx->clip_h);
            for (int px = x0; px < x1; px++) render_sh1_scalar_pixel(ctx, py, px, clip_y_ok, fast_opaque, (int)ctx->cs_kind);
        }
        u += g1 - g0;
    }
    if (ok) kp_sh1_evalua(ctx, s, n);
    __atomic_store_n(&J->ocupada[i], 0, __ATOMIC_RELEASE);
#if defined(KRIPTA_KP_SONDA)
    kp_sonda_hilo(t0, kp_ahora());
#endif
}
#endif

/* Sustituye a bp_p_repartir(of1_sh1_trozo, ...) cuando ctx->e1. */
static void kp_sh1_repartir(const sh_type1_ctx *ctx, int nt) {
    kp_sh1_job *J = (kp_sh1_job *)calloc(1, sizeof(kp_sh1_job));
    int w = ctx->surf->w, h = ctx->surf->h;
    if (!J) {
        bp_p_repartir(of1_sh1_trozo, (void *)ctx, (h + 1) / 2, nt);
        return;
    }
    J->ctx = ctx;
#if defined(KRIPTA_KP16)
    if (w >= 4) {
        long long tot = (long long)(w / 4) * h, U = KP_TROZO_PX / 4;
        bp_p_repartir(kp_sh1_trozo16, J, (int)((tot + U - 1) / U), nt);
    } else
#endif
    {
        J->por_fila = (w + KP_TROZO_PX - 1) / KP_TROZO_PX;
        bp_p_repartir(kp_sh1_trozo, J, J->por_fila * h, nt);
    }
    for (int i = 0; i < KP_RANURAS; i++) kp_ranura_libera(&J->r[i]);
    free(J);
}
#endif
