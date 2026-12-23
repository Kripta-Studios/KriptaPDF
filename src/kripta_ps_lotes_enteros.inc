/* SPDX-License-Identifier: AGPL-3.0-only */
/* KRIPTA_E1 (Kripta Studios, 2026-12-19). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * Solo se incluye desde src/bp_ps.c bajo #if defined(KRIPTA_E1), que exige KRIPTA_F1.
 *
 * Funciones tipo 4, por lotes y con enteros cuando es exacto. Genérico: no reconoce ninguna prueba.
 *
 *  1. Ejecución simbólica con la semántica del intérprete (todo double y bandera de booleano por hueco,
 *     mismas guardas de pila): dup, exch, pop, index, copy y roll desaparecen; cada operación
 *     aritmética es un nodo SSA. Las constantes se pliegan ejecutando el propio intérprete
 *     sobre la operación (mismos bits). index, copy y roll con operandos no constantes: no entra.
 *     Identidades exactas en IEEE que devuelven un operando (ver e1_mk): x*1, x/1, x-0 y x+(-0),
 *     con x no booleano (el resultado del intérprete lleva bandera 0).
 *     if e ifelse (E1CF, Kripta Studios, 2026-12-22): las dos ramas se ejecutan simbólicamente sobre
 *     copias de la pila; si acaban con la misma altura y las mismas banderas, cada hueco que difiere
 *     pasa a ser un nodo de selección (c != 0 ? rama cierta : rama falsa, la prueba de BC_JZ). Los
 *     nodos de cada rama forman un tramo contiguo (región); al ejecutar, una región cuyos puntos del
 *     lote van todos por la otra rama se salta (E1K_SKIP). Lo que se calcula en los carriles que no
 *     toman la rama se descarta en la selección; los intervalos valen para todos los carriles, así
 *     que ninguna conversión queda indefinida. Ramas de distinta altura o bandera: no entra.
 *  2. Intervalos con el dominio de la función: cada nodo lleva [lo, hi], si es entero, si puede
 *     ser -0 y si puede ser NaN, de forma segura para double IEEE. Un nodo va en int32 si es
 *     entero, sin -0, sin NaN y cabe en int32: entonces las operaciones en double dan
 *     exactamente el entero (sin redondeo) y se hacen en int32. mod e idiv por una constante,
 *     con multiplicación por el recíproco (Granlund-Montgomery, condición comprobada con la cota
 *     del dividendo). Lo demás va en double con la misma expresión que el intérprete, o, si no hay
 *     núcleo propio, punto a punto con él. Conversiones a entero que en C no estarían
 *     definidas (cvi, idiv, mod, and/or/xor/not de enteros, bitshift fuera de rango o NaN): no
 *     entra, y lo hacen F1 o el intérprete.
 *  3. Asignación de registros (lineal) y ejecución por lotes de hasta E1_L puntos: cada
 *     instrucción recorre los puntos (bucles que el compilador vectoriza). Superinstrucciones exactas:
 *     operando constante inmediato, y la suma/producto entero de un solo uso fusionado con el mod/idiv
 *     siguiente.
 * Los puntos con alguna entrada NaN (el recorte del dominio la deja pasar) o -0 se evalúan con el intérprete.
 *
 * KRIPTA_KP_CADENA (Kripta Studios, 2026-12-19; adaptado de kret-pdf-engine arena-5f0974a, ver NOTICE): cadenas
 * largas de mods con el mismo divisor D en que cada paso es un polinomio entero (de grado <= 2 en el último resultado y
 * <= 1 en el de antes), (r, l) -> ((a2*r*r + a1*r + b1*l + k) mod D, r) (ver kp_cadena; se mira el SSA, no el PDF), van
 * por un núcleo con reducción perezosa: q = vqdmulh(t, floor(2^31/D)) da el cociente o el cociente menos uno,
 * el resto queda en [0, 2D) y solo se corrige al final; KP_G carriles en registros y dos rondas por
 * iteración. La reducción perezosa, el bucle de dos rondas, los carriles en registros y la barrera de registros
 * están adaptados de kret-pdf-engine, etiqueta arena-5f0974a (commit 5f0974a), src/bp_int_shade.h y
 * src/bp_int_run.h, © no0bie, AGPL-3.0-only. Las condiciones de validez son cotas de cada paso con su D
 * (ver kp_cadena), no constantes fijas: el resultado es el mismo entero. Si el divisor cabe en 15 bits, la cadena va en
 * carriles de 16 bits: KP16 (todas las rondas y^2 + x + k) o KP16M (mezcladas con c*y + x + k). Lo que cabe módulo 2^16
 * (potencias de dos y operaciones de bits), en kripta_ps_anillo16.inc. */

#if !defined(KRIPTA_F1) || !defined(KRIPTA_KP_CADENA) || !defined(KRIPTA_OF1_SH1P)
#error "KRIPTA_E1 va con KRIPTA_F1, KRIPTA_KP_CADENA y KRIPTA_OF1_SH1P"
#endif

#define E1_L 1024           /* puntos por lote como máximo */
#define E1_CB 8             /* los lotes se rellenan hasta un múltiplo de 8 puntos */
#define KP_NV 13            /* vectores de 4 carriles (kret usa 10). En un Apple M6 y con KP_ESC 4, el mejor de 10 a 14:
                               5,27 us/punto frente a 6,24 con 10 */
#define KP_ESC 4            /* carriles escalares (registros enteros) junto a los vectoriales; múltiplo de 4 */
#define KP_G (4 * KP_NV + KP_ESC)    /* carriles del núcleo perezoso por bloque */
/* KP16: carriles de 16 bits para las cadenas cuyo módulo cabe en 15 bits (ver kp16_prueba y kp16_run). */
#define KP16_NV 12          /* vectores de 8 carriles de 16 bits (el mejor de 10 a 14) */
#define KP16_G (8 * KP16_NV)
#define KP_GL KP16_G        /* bloque que fija lotes y trozos; múltiplo de E1_CB */
#define KP_MIN_PASOS 16
#if defined(__aarch64__)
#include <arm_neon.h>
#elif defined(__x86_64__)
#include <immintrin.h>
#endif
#define E1_MAX_NODES (1 << 23)
#define E1_LCF 128          /* puntos por lote con regiones */
#define E1_MAX_REGS 60000

/* Desenrollado de los bucles de carriles, con el pragma de cada compilador: completo (longitud constante, 16 como
 * mucho), de 4 en 4 y de 2 en 2. */
#if defined(__clang__)
#define E1_DESENROLLA _Pragma("clang loop unroll(full)")
#define E1_DESENROLLA_4 _Pragma("clang loop unroll_count(4)")
#define E1_DESENROLLA_2 _Pragma("clang loop unroll_count(2)")
#else
#define E1_DESENROLLA _Pragma("GCC unroll 16")
#define E1_DESENROLLA_4 _Pragma("GCC unroll 4")
#define E1_DESENROLLA_2 _Pragma("GCC unroll 2")
#endif

/* ---------------------------------------------------------------- nodos */

enum { E1N_IN = 0, E1N_K, E1N_OP };

/* Selección de if/ifelse: op E1_SEL, a = condición, b = rama cierta, s = rama falsa. */
#define E1_SEL PS_OP_IFELSE

typedef struct e1_node {
    uint8_t kind;
    uint8_t op;     /* ps_op_id o E1_SEL */
    uint8_t bl;     /* and/or/xor/not: 1 si los operandos son booleanos */
    uint8_t pad;
    int32_t a, b;
    int32_t s;      /* E1_SEL: rama falsa */
    double c;       /* E1N_K: valor; E1N_IN: índice de la entrada */
} e1_node;

/* Región: nodos [n0, n1) de una rama, que se saltan si en todo el lote la condición vale !pol (pol 1: rama cierta). */
typedef struct e1_region { int32_t cond, n0, n1; uint8_t pol; } e1_region;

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

/* Paso de una cadena (E1K_CHAINL): t = a2*r*r + a1*r + b1*l + k2; l = r; r = t mod D. Coeficientes en [0, D). */
typedef struct e1_paso { uint32_t k2, a2, a1, b1, D; } e1_paso;

/* Ronda de una cadena mixta en carriles de 16 bits (ver kp16m_plan). */
typedef struct kp16m_ronda { int16_t k, c, f; uint8_t tipo; } kp16m_ronda;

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
    uint8_t out_zero[16];   /* salida que el intérprete rellena con 0.0 (pila corta) */
    int lanes;              /* puntos por lote */
    e1_paso *pasos;         /* pasos de las cadenas */
    int n_pasos;
    int16_t *kp16c;         /* KP16: clave de cada paso multiplicada por D^-1 mod 2^16 (ver kp16_prueba) */
    kp16m_ronda *kp16m;     /* KP16M: rondas de las cadenas mixtas, una por paso (ver kp16m_plan) */
    struct kp_canon_ronda *canon;       /* KP_CANON: rondas de las cadenas canónicas, una por paso */
    struct kp_canon_mapa *mapas;        /* KP_CANON: el cambio de coordenadas de cada cadena canónica (e1_ins.m) */
    struct kz_tramo *anillo;            /* KP_ANILLO: tramos en carriles de 16 bits (E1K_ANILLO) */
    int n_anillo;
    int memo_reg;           /* E1K_SIN_F/E1K_COS_F: 8 registros double de memoria por carril (-1 si no hay) */
    bool cf;                /* tiene regiones (if/ifelse) */
} e1_prog;

static void kz_suelta(struct kz_tramo *t, int n);
static void e1_free(struct e1_prog *e) {
    if (!e) return;
    free(e->code);
    free(e->kf);
    free(e->pasos);
    free(e->kp16c);
    free(e->kp16m);
    free(e->canon);
    free(e->mapas);
    kz_suelta(e->anillo, e->n_anillo);
    free(e);
}

/* -0 por sus bits (con -ffast-math, signbit tras x == 0 se puede plegar a falso). */
static bool e1_negzero(double v) {
    uint64_t u;
    memcpy(&u, &v, 8);
    return u == 0x8000000000000000ull;
}

/* idiv/mod con INT64_MIN / -1: en x86 la división del intérprete muere (SIGFPE). No se pliega. */
static bool e1_fold_trap(int op, const double *v) {
    if (op != PS_OP_IDIV && op != PS_OP_MOD) return false;
    int64_t a = (int64_t)v[0], d = (int64_t)v[1];   /* las conversiones del intérprete */
    return d == -1 && a == INT64_MIN;
}

/* Una operación sobre valores concretos, con el intérprete (mismos bits). */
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
    (void)f1_exec_core(&tmp, 0, tmp.code_len, stk, fl, &sp, false);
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
    int kcap, nk;
    e1_region *rg;          /* regiones, por orden de n0 */
    int nrg, crg;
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
    e1_node x = {E1N_K, 0, isb, 0, -1, -1, -1, v};
    int id = e1_push_node(B, x);
    if (B->bad) return 0;
    /* insertar (y crecer la tabla al 50 %) */
    if (2 * (B->nk + 1) > B->kcap) {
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
    B->nk++;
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
    /* x*1, 1*x, x/1, x-(+0), x+(-0) y (-0)+x dan x con todos sus bits (también -0, infinitos y NaN); la bandera
     * del resultado del intérprete es 0. */
    if (nargs == 2) {
        for (int s = 0; s < 2; s++) {
            const e1_node *k = &B->nd[e[1 - s].n];
            if (k->kind != E1N_K) continue;
            bool uno = k->c == 1.0, cero_p = k->c == 0.0 && !e1_negzero(k->c), cero_n = e1_negzero(k->c);
            if ((op == PS_OP_MUL && uno) || (op == PS_OP_ADD && cero_n) ||
                (s == 0 && ((op == PS_OP_DIV && uno) || (op == PS_OP_SUB && cero_p)))) {
                e1_ent out = {e[s].n, 0};
                return out;
            }
        }
    }
    switch (op) {
        case PS_OP_EQ: case PS_OP_NE: case PS_OP_LT: case PS_OP_LE: case PS_OP_GT: case PS_OP_GE:
            risb = 1; break;
        case PS_OP_AND: case PS_OP_OR: case PS_OP_XOR: case PS_OP_NOT:
            risb = bl; break;
        default: risb = 0; break;
    }
    e1_node x = {E1N_OP, (uint8_t)op, bl, 0, e[0].n, nargs > 1 ? e[1].n : -1, -1, 0.0};
    e1_ent out = {e1_push_node(B, x), risb};
    return out;
}

static bool e1_kint(const e1_build *B, e1_ent e, int *out) {
    const e1_node *x = &B->nd[e.n];
    if (x->kind != E1N_K) return false;
    double v = x->c;
    if (!(v > -2147483649.0 && v < 2147483648.0)) return false;
    *out = (int)v;  /* la conversión del intérprete */
    return true;
}

#define E1_PROF 32          /* if/ifelse anidados como mucho */

static bool e1_sym_items(e1_build *B, const ps_ast_node *items, int len, e1_ent *stk, int *spp, int depth);

/* Rama de if/ifelse en una región nueva (pol 1: rama cierta). */
static bool e1_sym_region(e1_build *B, int cond, uint8_t pol, const ps_ast_node *proc, e1_ent *stk, int *spp,
                          int depth) {
    if (B->nrg == B->crg) {
        int nc = B->crg ? B->crg * 2 : 256;
        e1_region *p = (e1_region *)realloc(B->rg, (size_t)nc * sizeof(e1_region));
        if (!p) return false;
        B->rg = p;
        B->crg = nc;
    }
    int r = B->nrg++;
    B->rg[r] = (e1_region){cond, B->n, B->n, pol};
    bool ok = e1_sym_items(B, proc->u.items, proc->len, stk, spp, depth + 1);
    B->rg[r].n1 = B->n;
    return ok;
}

/* {t} if (f NULL) o {t} {f} ifelse, como BC_JZ: sin pila no salta; si no, saca c y va por t si c != 0. */
static bool e1_sym_rama(e1_build *B, const ps_ast_node *t, const ps_ast_node *f, e1_ent *stk, int *spp, int depth) {
    if (depth >= E1_PROF) return false;
    int sp = *spp;
    if (sp == 0) return e1_sym_items(B, t->u.items, t->len, stk, spp, depth + 1);
    e1_ent c = stk[--sp];
    *spp = sp;
    const e1_node *xc = &B->nd[c.n];
    if (xc->kind == E1N_K) {
        if (!(xc->c == 0.0)) return e1_sym_items(B, t->u.items, t->len, stk, spp, depth + 1);
        return f ? e1_sym_items(B, f->u.items, f->len, stk, spp, depth + 1) : true;
    }
    e1_ent alt[BP_PS_STACK_MAX];
    memcpy(alt, stk, (size_t)sp * sizeof(e1_ent));
    int spt = sp, spf = sp;
    if (!e1_sym_region(B, c.n, 1, t, stk, &spt, depth)) return false;
    if (f && !e1_sym_region(B, c.n, 0, f, alt, &spf, depth)) return false;
    if (spt != spf || B->bad) return false;
    for (int k = 0; k < spt; k++) {
        if (stk[k].n == alt[k].n) continue;
        if (stk[k].isb != alt[k].isb) return false;     /* bandera que depende del punto */
        e1_node x = {E1N_OP, E1_SEL, 0, 0, c.n, stk[k].n, alt[k].n, 0.0};
        stk[k].n = e1_push_node(B, x);
    }
    *spp = spt;
    return !B->bad;
}

/* Ejecución simbólica de todo el programa. Devuelve false si no es un programa E1. */
static bool e1_symexec(e1_build *B, const ps_ast_node *items, int len, int n_in, e1_ent *stk, int *sp_out) {
    int sp = 0;
    for (int i = 0; i < n_in && sp < BP_PS_STACK_MAX; i++) {
        e1_node x = {E1N_IN, 0, 0, 0, -1, -1, -1, (double)i};
        stk[sp].n = e1_push_node(B, x);
        stk[sp].isb = 0;
        sp++;
    }
    *sp_out = sp;
    return e1_sym_items(B, items, len, stk, sp_out, 0);
}

static bool e1_sym_items(e1_build *B, const ps_ast_node *items, int len, e1_ent *stk, int *spp, int depth) {
    int sp = *spp;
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
        if (a->kind == PS_AST_PROC) {
            bool si = it + 1 < len && items[it + 1].kind == PS_AST_OP && items[it + 1].u.op == PS_OP_IF;
            bool sino = !si && it + 2 < len && items[it + 1].kind == PS_AST_PROC &&
                        items[it + 2].kind == PS_AST_OP && items[it + 2].u.op == PS_OP_IFELSE;
            if (!si && !sino) return false;     /* procedimiento suelto */
            if (!e1_sym_rama(B, a, sino ? &items[it + 1] : NULL, stk, &sp, depth)) return false;
            it += si ? 1 : 2;
            continue;
        }
        if (a->kind != PS_AST_OP) return false;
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
                break;  /* el intérprete no hace nada */
        }
    }
    *spp = sp;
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
             * (double)(int64_t)x del intérprete en trunc(x), que da -0 en (-1, 0): se admite. */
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
            } else if (op == PS_OP_AND && (a->lo > -1.0 || b->lo > -1.0)) {
                r->lo = 0.0;        /* con un operando >= 0, solo quedan bits suyos */
                r->hi = trunc(a->lo > -1.0 ? a->hi : b->hi);
            }
            return true;
        case PS_OP_BITSHIFT:
            if (!e1_safe_i32(a) || !e1_safe_i32(b)) return false;
            r->lo = E1_I32LO; r->hi = E1_I32HI; r->integ = true; r->mz = false; r->nan = false;
            if (b->lo == b->hi && fabs(b->lo) < 32.0) {
                const int s = (int)b->lo;
                const double f = ldexp(1.0, s), lo = trunc(a->lo), hi = trunc(a->hi);
                if (s >= 0 && lo * f >= E1_I32LO && hi * f <= E1_I32HI) { r->lo = lo * f; r->hi = hi * f; }
                else if (s < 0 && lo >= 0.0) { r->lo = floor(lo * f); r->hi = floor(hi * f); }
                else if (s < 0) { r->lo = 0.0; r->hi = floor(4294967295.0 * f); }     /* desplaza sin signo */
            }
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
    E1K_GEN1_F, E1K_GEN2_F,     /* punto a punto con el intérprete (k = op) */
    E1K_SIN_F, E1K_COS_F,       /* sin y cos de libm, con memoria por carril de los dos últimos argumentos (bits) */
    E1K_NZ_F,                   /* d = a != 0 en el sentido de BC_JZ: !(a == 0.0) */
    E1K_SEL_I, E1K_SEL_F,       /* d = c ? a : b (c int32) */
    E1K_SKIP,                   /* región: si ningún carril (k = 1) o todos (k = 0) tienen a != 0, salta a k2 */
    E1K_FIN,                    /* fin de región */
    E1K_N,
    E1K_CHAINL,     /* KP: d = r final, b = l final (segundo destino), a = r0, c = l0, k = primer paso, k2 = pasos */
    E1K_ANILLO,     /* KP_ANILLO: el tramo k, con sus propias entradas y salidas */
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
    int32_t *vt;            /* por nodo: virtual int32 c != 0 de una condición que no es int32 (-1) */
    e1_paso *ps;            /* pasos de las cadenas */
    int nps, cps;
    /* Regiones abiertas. Una conversión (vfreg, vt) de un nodo de fuera hecha dentro de una región no vale
     * después: si la región se salta, no se calculó. Se apunta (nodo * 2 + cuál) y se olvida al cerrarla. */
    struct { int r, skip, mark; } abiertas[E1_PROF + 2];
    int nab, sig;           /* abiertas y siguiente región por abrir */
    int32_t *apunte;
    int nap, cap_ap;
    bool trig;              /* hay E1K_SIN_F o E1K_COS_F */
    bool bad;
    struct kz_lista *anillo;    /* tramos de KP_ANILLO; sus puertos (v) son virtuales */
} e1_low;
static void kz_lecturas(const struct kz_lista *Z, int k, int32_t *nuse);
static void kz_escrituras(const struct kz_lista *Z, int k, int32_t t, int32_t *def);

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

static void e1_apunta(e1_low *L, int i, int cual) {
    if (L->nab == 0) return;
    if (L->nap == L->cap_ap) {
        int nc = L->cap_ap ? L->cap_ap * 2 : 1024;
        int32_t *p = (int32_t *)realloc(L->apunte, (size_t)nc * sizeof(int32_t));
        if (!p) { L->bad = true; return; }
        L->apunte = p;
        L->cap_ap = nc;
    }
    L->apunte[L->nap++] = i * 2 + cual;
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
    e1_apunta(L, i, 0);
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

/* Virtual int32 que es distinto de 0 si la condición c se cumple (BC_JZ salta con c == 0.0). */
static int e1_vT(e1_low *L, int c) {
    if (e1_hasI(L, c)) return e1_vI(L, c);
    if (L->vt[c] >= 0) return L->vt[c];
    int f = e1_vF(L, c);
    int d = e1_newv(L, false, 0, 0.0);
    e1_emit(L, E1K_NZ_F, d, f, -1, 0);
    L->vt[c] = d;
    e1_apunta(L, c, 1);
    return d;
}

static void e1_reg_cierra(e1_low *L) {
    L->nab--;
    const e1_region *rg = &L->B->rg[L->abiertas[L->nab].r];
    int skip = L->abiertas[L->nab].skip, mark = L->abiertas[L->nab].mark;
    if (L->n == skip + 1) L->v[skip].op = E1K_DEAD;     /* región vacía */
    else e1_emit(L, E1K_FIN, -1, -1, -1, 0);
    for (int e = mark; e < L->nap; e++) {
        int nd = L->apunte[e] >> 1;
        if (nd >= rg->n0 && nd < rg->n1) continue;
        if (L->apunte[e] & 1) L->vt[nd] = -1;
        else L->vfreg[nd] = -1;
    }
    L->nap = mark;
}

/* Antes de bajar el nodo i: cierra las regiones que acaban antes de i y abre las que lo contienen. */
static void e1_reg_sync(e1_low *L, int i) {
    while (L->nab > 0 && L->B->rg[L->abiertas[L->nab - 1].r].n1 <= i) e1_reg_cierra(L);
    while (L->sig < L->B->nrg && L->B->rg[L->sig].n0 <= i && !L->bad) {
        int r = L->sig++;
        const e1_region *rg = &L->B->rg[r];
        if (rg->n1 <= i) continue;
        if (L->nab >= E1_PROF + 2) { L->bad = true; return; }
        int t = e1_vT(L, rg->cond);
        int skip = L->n;
        e1_emit(L, E1K_SKIP, -1, t, -1, rg->pol);
        L->abiertas[L->nab].r = r;
        L->abiertas[L->nab].skip = skip;
        L->abiertas[L->nab].mark = L->nap;
        L->nab++;
    }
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
        if (q->op == E1K_ANILLO) { kz_lecturas(L->anillo, q->k, nuse); kz_escrituras(L->anillo, q->k, t, def); continue; }
        if (q->d >= 0) def[q->d] = t;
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
                    case E1K_LIN_C: case E1K_ADD_I: nop = md ? E1K_LMOD_C : E1K_LDIV_C; break;
                    default: break;
                }
                if (nop < 0) break;
                bool addk = (p->op == E1K_ADDK_I), add = (p->op == E1K_ADD_I);
                q->op = (uint8_t)nop;
                q->k2 = addk ? p->k : add ? 0 : p->k2;
                q->a = p->a;
                q->b = (addk || add) ? -1 : p->b;
                q->c = addk ? -1 : add ? p->b : p->c;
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

static void e1_paso_add(e1_low *L, e1_paso s) {
    if (L->nps == L->cps) {
        int nc = L->cps ? L->cps * 2 : 1024;
        e1_paso *p = (e1_paso *)realloc(L->ps, (size_t)nc * sizeof(e1_paso));
        if (!p) { L->bad = true; return; }
        L->ps = p;
        L->cps = nc;
    }
    L->ps[L->nps++] = s;
}

/* Polinomio de un paso de cadena: y2*y^2 + y*y + x*x + k en y (el resultado del paso anterior) y x (el del de antes). */
typedef struct kp_pol { int64_t y2, y, x, k; } kp_pol;

/* Lectura del dividendo de un paso: las instrucciones que lo calculan, desde la de índice t0 (el paso anterior), se
 * absorben si nadie más las lee. absorbidas las cuenta; ry y rx, las lecturas de y y de x. */
typedef struct kp_lector {
    const e1_low *L;
    const int32_t *def, *nuse;
    int y, x, t0, absorbidas, ry, rx;
} kp_lector;
#define KP_ABSORBE 16       /* instrucciones por paso como mucho */

static kp_pol kp_suma(kp_pol a, kp_pol b, int64_t s) { return (kp_pol){a.y2 + s * b.y2, a.y + s * b.y, a.x + s * b.x, a.k + s * b.k}; }

/* a*b; false si salen términos que un paso no admite (x^2, x*y o de grado 3 o más). */
static bool kp_producto(kp_pol a, kp_pol b, kp_pol *r) {
    if ((a.x && (b.x || b.y)) || (a.y && b.x) || (a.y2 && (b.y2 || b.y || b.x)) || (b.y2 && (a.y || a.x))) return false;
    *r = (kp_pol){a.y2 * b.k + a.k * b.y2 + a.y * b.y, a.y * b.k + a.k * b.y, a.x * b.k + a.k * b.x, a.k * b.k};
    return true;
}

/* Aritmética entera sin mod: lo que un paso puede absorber. */
static bool kp_entera(int op) {
    switch (op) {
        case E1K_ADD_I: case E1K_SUB_I: case E1K_MUL_I: case E1K_ADDK_I: case E1K_SUBK_I: case E1K_RSUBK_I:
        case E1K_MULK_I: case E1K_NEG_I: case E1K_LIN_M: case E1K_LIN_MC: case E1K_LIN_C:
            return true;
        default:
            return false;
    }
}

static bool kp_operando(kp_lector *K, int v, kp_pol *r);

/* Polinomio que calcula q (kp_entera) o el dividendo de q (MODK_U, LMOD_*). Los coeficientes son enteros exactos y las
 * instrucciones, sumas y productos módulo 2^32: el orden y la asociación en que estén escritos los sumandos dan igual. */
static bool kp_poli(kp_lector *K, const e1_vins *q, kp_pol *r) {
    const kp_pol k = {0, 0, 0, q->k}, k2 = {0, 0, 0, q->k2};
    kp_pol a, b, c;
    if (!kp_operando(K, q->a, &a)) return false;
    switch (q->op) {
        case E1K_MODK_U: *r = a; return true;
        case E1K_LMOD_K: *r = kp_suma(a, k2, 1); return true;
        case E1K_ADDK_I: *r = kp_suma(a, k, 1); return true;
        case E1K_SUBK_I: *r = kp_suma(a, k, -1); return true;
        case E1K_RSUBK_I: *r = kp_suma(k, a, -1); return true;
        case E1K_NEG_I: *r = kp_suma((kp_pol){0, 0, 0, 0}, a, -1); return true;
        case E1K_MULK_I: return kp_producto(a, k, r);
        case E1K_LIN_C: case E1K_LMOD_C:
            if (!kp_operando(K, q->c, &c)) return false;
            *r = kp_suma(kp_suma(a, c, 1), k2, 1);
            return true;
        case E1K_ADD_I: case E1K_SUB_I:
            if (!kp_operando(K, q->b, &b)) return false;
            *r = kp_suma(a, b, q->op == E1K_ADD_I ? 1 : -1);
            return true;
        case E1K_MUL_I: case E1K_LIN_M: case E1K_LMOD_M: case E1K_LIN_MC: case E1K_LMOD_MC: case E1K_LMOD_SC:
            if (!kp_operando(K, q->b, &b) || !kp_producto(a, b, r)) return false;
            if (q->op != E1K_MUL_I) *r = kp_suma(*r, k2, 1);
            if (q->op != E1K_LIN_MC && q->op != E1K_LMOD_MC && q->op != E1K_LMOD_SC) return true;
            if (!kp_operando(K, q->c, &c)) return false;
            *r = kp_suma(*r, c, 1);
            return true;
        default: return false;
    }
}

/* Polinomio del virtual v: y, x, una constante o una instrucción del paso con un solo lector. Con coeficientes de hasta
 * 2^30, los productos y las sumas de kp_poli caben en int64. */
static bool kp_operando(kp_lector *K, int v, kp_pol *r) {
    const e1_low *L = K->L;
    const int64_t tope = 1 << 30;
    if (v < 0) return false;
    if (v == K->y) { *r = (kp_pol){0, 1, 0, 0}; K->ry++; }
    else if (v == K->x) { *r = (kp_pol){0, 0, 1, 0}; K->rx++; }
    else if (L->vpin[v] == 1 && !L->vf64[v]) *r = (kp_pol){0, 0, 0, (int64_t)L->vk[v]};
    else {
        if (K->nuse[v] != 1 || K->def[v] <= K->t0 || K->absorbidas >= KP_ABSORBE) return false;
        const e1_vins *q = &L->v[K->def[v]];
        K->absorbidas++;
        if (!kp_entera(q->op) || !kp_poli(K, q, r)) return false;
    }
    return llabs(r->y2) <= tope && llabs(r->y) <= tope && llabs(r->x) <= tope && llabs(r->k) <= tope;
}

/* |c.y2|*h^2 + (|c.y| + |c.x|)*h + |c.k| (en double: exacto mientras no pase de 2^53, y si pasa, el
 * redondeo no lo baja de 2^31). */
static double kp_cota(kp_pol c, double h) {
    return fabs((double)c.y2) * h * h + fabs((double)c.y) * h + fabs((double)c.x) * h + fabs((double)c.k);
}

/* KP_CADENA: rachas de mods por el mismo D (pasos MODK_U o LMOD_*) en que cada dividendo, a partir del tercero, es un
 * polinomio entero a2*y^2 + a1*y + b1*x + k del resultado del paso anterior (y) y del de antes (x): una
 * recurrencia de orden 2 con paso polinómico de grado <= 2 (y^2 + x + k, c*y + x + k, y + x...). Los dos primeros
 * pasos quedan como estaban; del tercero en adelante (KP_MIN_PASOS o más) va un solo E1K_CHAINL, con r y l en
 * registros, y los valores intermedios no se escriben. Las sumas y productos que solo use el paso entran en él, estén
 * en el orden que estén (kp_poli).
 *
 * Por qué es exacta. En el programa exacto, y y x son restos de un mod con dividendo >= 0 (MODK_U): están en
 * [0, D). Si la cota |a2| (D-1)^2 + |a1| (D-1) + |b1| (D-1) + |k| es < 2^31, el polinomio es el dividendo que
 * calcula el paso (los dos son iguales módulo 2^32 y están en (-2^31, 2^31)). Así el resto es el de cualquier
 * dividendo congruente: el núcleo usa los coeficientes reducidos a [0, D) y la reducción perezosa: q =
 * floor(t * floor(2^31/D) / 2^31) es floor(t/D) o floor(t/D) - 1 si 0 <= t < 2^31, así que el resto perezoso es
 * congruente con el exacto y está en [0, 2D); con y, x en [0, 2D), t <= a2 (2D-1)^2 + (a1 + b1) (2D-1) + k, que
 * se exige < 2^31 (aritmética int32 de NEON sin desbordar). Al final, x >= D: x -= D da el mismo entero.
 * Que nadie más lea un valor intermedio: sus usos (nuse) son las lecturas de los dos pasos siguientes. */
static void kp_cadena(e1_low *L, const int *out_v, int n_out) {
    int nv = L->nv;
    int32_t *nuse = (int32_t *)calloc((size_t)(nv + 1), sizeof(int32_t));
    int32_t *def = (int32_t *)malloc(((size_t)nv + 1) * sizeof(int32_t));
    int32_t *run = (int32_t *)malloc(((size_t)L->n + 1) * 2 * sizeof(int32_t));
    e1_paso *pas = (e1_paso *)malloc(((size_t)L->n + 1) * sizeof(e1_paso));
    if (!nuse || !def || !run || !pas) { free(nuse); free(def); free(run); free(pas); return; }
    int32_t *ryv = run + L->n + 1;                          /* por paso: lecturas de y */
    for (int v = 0; v < nv; v++) def[v] = -1;
    for (int t = 0; t < L->n; t++) {
        const e1_vins *q = &L->v[t];
        if (q->op == E1K_DEAD) continue;
        if (q->op == E1K_ANILLO) { kz_lecturas(L->anillo, q->k, nuse); kz_escrituras(L->anillo, q->k, t, def); continue; }
        if (q->d >= 0) def[q->d] = t;
        if (q->a >= 0) nuse[q->a]++;
        if (q->b >= 0) nuse[q->b]++;
        if (q->c >= 0) nuse[q->c]++;
    }
    for (int o = 0; o < n_out; o++) if (out_v[o] >= 0) nuse[out_v[o]] += 8;
    int nr = 0, npend = 0;                /* instrucciones enteras desde el último paso */
    for (int t = 0; t <= L->n && !L->bad; t++) {
        const e1_vins *q = (t < L->n) ? &L->v[t] : NULL;
        if (q && q->op == E1K_DEAD) continue;
        if (q && kp_entera(q->op)) { npend++; continue; }
        bool lmod = q && (q->op == E1K_MODK_U || (q->op >= E1K_LMOD_K && q->op <= E1K_LMOD_SC)) && q->k > 1;
        bool ext = lmod && nr > 0 && q->k == L->v[run[0]].k;
        if (ext && nr >= 2) {
            kp_lector K = {L, def, nuse, L->v[run[nr - 1]].d, L->v[run[nr - 2]].d, run[nr - 1], 0, 0, 0};
            kp_pol c;
            const int64_t D = q->k;
            ext = kp_poli(&K, q, &c) && K.absorbidas == npend && (nr < 4 || nuse[K.x] == ryv[nr - 1] + K.rx) &&
                  kp_cota(c, (double)(D - 1)) < 2147483648.0;
            if (ext) {
                c = (kp_pol){(c.y2 % D + D) % D, (c.y % D + D) % D, (c.x % D + D) % D, (c.k % D + D) % D};
                ext = kp_cota(c, (double)(2 * D - 1)) < 2147483648.0;
                pas[nr] = (e1_paso){(uint32_t)c.k, (uint32_t)c.y2, (uint32_t)c.y, (uint32_t)c.x, (uint32_t)D};
                ryv[nr] = K.ry;
            }
        }
        npend = 0;
        if (ext) { run[nr++] = t; continue; }
        if (nr - 2 >= KP_MIN_PASOS) {
            int first = L->nps;
            for (int j = 2; j < nr; j++) {
                e1_paso_add(L, pas[j]);
                for (int i = run[j - 1] + 1; i < run[j]; i++) L->v[i].op = E1K_DEAD;    /* absorbidas en el paso j */
            }
            e1_vins *z = &L->v[run[nr - 1]];
            int r0 = L->v[run[1]].d, l0 = L->v[run[0]].d, dl = L->v[run[nr - 2]].d;
            for (int j = 2; j < nr - 1; j++) L->v[run[j]].op = E1K_DEAD;
            z->op = E1K_CHAINL; z->a = r0; z->c = l0; z->b = dl; z->k = first; z->k2 = nr - 2;
        }
        nr = 0;
        if (lmod) run[nr++] = t;
    }
    free(nuse);
    free(def);
    free(run);
    free(pas);
}

/* p^-1 mod 2^16, con p impar (una unidad de Z/2^16Z): Newton desde p, que acierta
 * 3 bits (p^2 = 1 mod 8) y los dobla en cada vuelta: 3, 6, 12, 24. */
static uint32_t kp16_inverso(uint32_t p) {
    uint32_t v = p;
    for (int i = 0; i < 3; i++) v = (v * (2u - p * v)) & 0xFFFFu;
    return v;
}

/* KP16 (Kripta Studios, 2026-12-20). Idea de origen: BoquitaPDF 1.5.0 (AlekJulM, MIT) hace las rondas del
 * enigma en carriles NEON de 16 bits con una prueba exhaustiva de que nada desborda. Este código es propio:
 * no se ha leído ni traducido el de BoquitaPDF (ver NOTICE).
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
 * ningún c + q' satura (modo 3); si no, t = c + q' con suma de vuelta (modo 1). 0: no se cumple (o algún paso
 * no es y^2 + x + k), 32 bits. */
static int kp16_prueba(const e1_paso *ps, int np, int16_t *c_out, uint32_t *par_out) {
    const int64_t p = ps[0].D;
    if (np < 1 || p < 3 || p > 32767 || !(p & 1)) return 0;
    for (int i = 0; i < np; i++) if ((int64_t)ps[i].D != p || ps[i].a2 != 1 || ps[i].a1 != 0 || ps[i].b1 != 1) return 0;
    const uint32_t inv = kp16_inverso((uint32_t)p);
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

/* Operaciones de 16 bits de KP16 y KP16M. kp16_v es un vector de KP16M_CARR carriles int16; las sumas y los productos
 * dan la vuelta (anillo Z/2^16Z) y rdmulh(a, b) = floor((2ab + 2^15) / 2^16), o sea, a*b/2^15 redondeado. rdmla(c, a, b)
 * es c + rdmulh(a, b) en una instrucción (FEAT_RDM, ARMv8.1) o en dos: solo difieren si c + rdmulh(a, b) no cabe en
 * int16, y los planes no lo permiten. Fuera de arm64, las mismas operaciones en C y de carril en carril. */
#if defined(__aarch64__)
typedef int16x8_t kp16_v;
enum { KP16M_CARR = 8 };
static inline kp16_v kp16_v_dup(int16_t a) { return vdupq_n_s16(a); }
static inline kp16_v kp16_v_lee(const int16_t *p) { return vld1q_s16(p); }
static inline void kp16_v_pon(int16_t *p, kp16_v a) { vst1q_s16(p, a); }
static inline kp16_v kp16_v_suma(kp16_v a, kp16_v b) { return vaddq_s16(a, b); }
static inline kp16_v kp16_v_mla(kp16_v c, kp16_v a, kp16_v b) { return vmlaq_s16(c, a, b); }
static inline kp16_v kp16_v_izq(kp16_v a, kp16_v s) { return vshlq_s16(a, s); }
static inline kp16_v kp16_v_rdmulh(kp16_v a, kp16_v b) { return vqrdmulhq_s16(a, b); }
#if defined(__ARM_FEATURE_QRDMX)
static inline kp16_v kp16_v_rdmla(kp16_v c, kp16_v a, kp16_v b) { return vqrdmlahq_s16(c, a, b); }
#else
static inline kp16_v kp16_v_rdmla(kp16_v c, kp16_v a, kp16_v b) { return vaddq_s16(c, vqrdmulhq_s16(a, b)); }
#endif
#else
static inline int16_t kp16_w(int32_t v) { return (int16_t)(uint16_t)(uint32_t)v; }
static inline int16_t kp16_sat(int64_t v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
static inline int16_t kp16_qrdmulh(int16_t a, int16_t b) { return kp16_sat((2 * (int64_t)a * b + 32768) >> 16); }
static inline int16_t kp16_qrdmlah(int16_t c, int16_t a, int16_t b) {
    return kp16_sat(((int64_t)c * 65536 + 2 * (int64_t)a * b + 32768) >> 16);
}
typedef int16_t kp16_v;
enum { KP16M_CARR = 1 };
static inline kp16_v kp16_v_dup(int16_t a) { return a; }
static inline kp16_v kp16_v_lee(const int16_t *p) { return *p; }
static inline void kp16_v_pon(int16_t *p, kp16_v a) { *p = a; }
static inline kp16_v kp16_v_suma(kp16_v a, kp16_v b) { return kp16_w((int32_t)a + b); }
static inline kp16_v kp16_v_mla(kp16_v c, kp16_v a, kp16_v b) { return kp16_w(c + (int32_t)a * b); }
static inline kp16_v kp16_v_izq(kp16_v a, kp16_v s) { return kp16_w((int32_t)a * (1 << s)); }
static inline kp16_v kp16_v_rdmulh(kp16_v a, kp16_v b) { return kp16_qrdmulh(a, b); }
static inline kp16_v kp16_v_rdmla(kp16_v c, kp16_v a, kp16_v b) { return kp16_qrdmlah(c, a, b); }
/* De carril en carril no se usa (ver KP16M_CARR en e1_lower): que ocupe poco. */
__attribute__((cold)) static void kp16m_bloque(int16_t *restrict x, int16_t *restrict y, int n, const kp16m_ronda *u, int np,
                                               int32_t p);
#endif

/* KP16M (Kripta Studios, 2026-12-22): cadenas que mezclan rondas y^2 + a*y + x + k y c*y + x + k (mod p), p = D impar de 15
 * bits, en carriles de 16 bits. Cada valor es un int16 congruente (mod p) con el exacto. La ronda calcula un entero W
 * congruente con el exacto; como las cuentas dan la vuelta en Z/2^16Z, basta con que W quepa en int16 para que el
 * carril acabe valiendo W, aunque las sumas y los productos intermedios no quepan.
 *
 * Cociente. Para un multiplicador v >= 0 y m = redondeo(v * 2^15 / p), q = rdmulh(a, -m) está a 1/2 como mucho de
 * -a*m/2^15, así que
 *     |a*v + q*p| <= |a| * |v*2^15 - m*p| / 2^15 + p/2     y     |q| <= |a|*m/2^15 + 1/2        (kp16m_mul)
 *  - Lineal: a = y, v = |c|, con c centrado (|c| <= p/2); el signo de c pasa a -m.
 *  - Cuadrática: y^2 no cabe en 16 bits. Con e = 2^(15 - 2s), h = rdmulh(y << s, y << s) es y^2/e redondeado y
 *    |y^2 - h*e| <= e/2; a = h, v = e. s es el menor con e < p (así m < 2^15); y << s cabe si |y| <= (2^15 - 1) >> s, y
 *    entonces h < 2^15 (nunca -2^15 por -2^15, lo único que satura en rdmulh).
 *  - Reducir x: a = x, v = 1; su cociente se suma al otro.
 * Clave. p es impar, así que tiene inverso en Z/2^16Z: K = k * p^-1 (mod 2^16) cumple K*p = k en el anillo, y sumar K al
 * cociente suma k al resultado sin gastar una operación. Vale si K + q (+ el cociente de x) cabe en int16, porque rdmla
 * satura; si no, k se suma a x antes.
 *
 * Término lineal. 2 es una unidad de Z/pZ (p impar), así que y^2 + a*y = (y - d)^2 - d^2 con d = -a/2 (mod p): si cada
 * valor de la cadena se guarda menos el d de la ronda que lo eleva al cuadrado (0 si es lineal o no la hay), todas las
 * cuadráticas quedan en y^2 + x + k', con los d dentro de k', sin una operación más. Solo r0, al entrar, y l, al salir,
 * se corrigen (kp16m_despl); la r final no la lee ninguna ronda.
 *
 * Plan. kp16m_plan recorre la cadena con una cota X de |x| y otra Y de |y| (al empezar, p - 1) y en cada ronda elige,
 * de la más barata a la más cara, la primera variante con sus condiciones cumplidas y |W| dentro del límite. El límite
 * es el de la ronda siguiente: (2^15 - 1) >> s si es cuadrática; si no, 2^15 - 1 - (p - 1)/2, para que x + k quepa en la
 * de después. Todo en enteros, redondeando las cotas hacia arriba. false: algún paso no es de esas dos formas, los
 * divisores no son iguales o ninguna variante cabe, y la cadena va en 32 bits. Mira los pasos, no el programa. */
enum { KP16M_LINEAL = 1, KP16M_RED_X = 2, KP16M_K_EN_X = 4 };      /* bits de kp16m_ronda.tipo */
#define KP16M_PAD 16        /* e1_ins.pad de una cadena con plan KP16M (KP16 usa 1 y 3) */

/* Constantes de cociente de p: s, m de x (v = 1) y m de h (v = e), con sus errores |v*2^15 - m*p|. */
typedef struct kp16m_mod { int64_t p, e, mx, mh, dx, dh; int s; } kp16m_mod;
static kp16m_mod kp16m_mod_de(int64_t p) {
    kp16m_mod M = {.p = p};
    while (((int64_t)1 << (15 - 2 * M.s)) >= p) M.s++;      /* p >= 3: s <= 7 */
    M.e = (int64_t)1 << (15 - 2 * M.s);
    M.mx = (32768 + p / 2) / p;
    M.mh = (M.e * 32768 + p / 2) / p;
    M.dx = llabs(32768 - M.mx * p);
    M.dh = llabs(M.e * 32768 - M.mh * p);
    return M;
}

/* Cotas de |q| (*q) y de |a*v + q*p| (devuelta) si |a| <= A; son enteros, así que vale el suelo. */
static int64_t kp16m_mul(int64_t A, int64_t m, int64_t d, int64_t p, int64_t *q) {
    *q = (A * m + 16384) >> 15;
    return (A * d + 16384 * p) >> 15;
}

/* Lo que se resta a r0 al entrar y se suma a l al salir, en [0, p). */
typedef struct kp16m_despl { uint16_t r0, l; } kp16m_despl;

/* d de la ronda u: 2*d + a1 = 0 (mod p) si es cuadrática. */
static int64_t kp16m_centro(const e1_paso *u, int64_t p) { return u->a2 == 1 ? (p - u->a1 % p) * ((p + 1) / 2) % p : 0; }

static bool kp16m_plan(const e1_paso *ps, int np, kp16m_ronda *o, kp16m_despl *z) {
    if (np < 1 || ps[0].D < 3 || ps[0].D > 32767 || !(ps[0].D & 1)) return false;
    const kp16m_mod M = kp16m_mod_de(ps[0].D);
    const int64_t p = M.p, hp = (p - 1) / 2, lim_cuad = 32767 >> M.s;
    const uint32_t inv = kp16_inverso((uint32_t)p);
    int64_t X = p - 1, Y = p - 1, dx = 0, dy = kp16m_centro(&ps[0], p);
    z->r0 = (uint16_t)dy;
    for (int i = 0; i < np; i++) {
        const e1_paso *u = &ps[i];
        if (u->D != ps[0].D || u->b1 != 1 || u->a2 > 1) return false;
        const bool lineal = u->a2 == 0;
        const int64_t dt = (i + 1 < np) ? kp16m_centro(&ps[i + 1], p) : 0;
        int64_t c = lineal ? u->a1 % p : 0, k = ((u->a2 * dy + u->a1) * dy + dx + u->k2 + p - dt) % p, m = M.mh, R, Q;
        if (c > hp) c -= p;
        if (k > hp) k -= p;
        if (lineal) {
            const int64_t ac = llabs(c);
            m = (ac * 32768 + p / 2) / p;
            R = kp16m_mul(Y, m, llabs(ac * 32768 - m * p), p, &Q);
            if (c < 0) m = -m;
        } else {
            if (Y > lim_cuad) return false;
            R = M.e / 2 + kp16m_mul((Y * Y + M.e / 2) / M.e, m, M.dh, p, &Q);
        }
        const int64_t ak = llabs(k), K = (int16_t)(uint16_t)((uint32_t)(k & 0xFFFF) * inv), aK = llabs(K);
        const int64_t lim = (i + 1 < np && ps[i + 1].a2 == 1) ? lim_cuad : 32767 - hp;
        int64_t qx, qxk;
        const int64_t rx = kp16m_mul(X, M.mx, M.dx, p, &qx), rxk = kp16m_mul(X + ak, M.mx, M.dx, p, &qxk);
        int64_t W;
        int modo;
        if (aK + Q <= 32767 && (W = X + ak + R) <= lim) modo = 0;
        else if (aK + Q + qx <= 32767 && (W = rx + ak + R) <= lim) modo = KP16M_RED_X;
        else if ((W = X + ak + R) <= lim) modo = KP16M_K_EN_X;
        else if (X + ak <= 32767 && Q + qxk <= 32767 && (W = rxk + R) <= lim) modo = KP16M_K_EN_X | KP16M_RED_X;
        else return false;
        o[i] = (kp16m_ronda){(int16_t)((modo & KP16M_K_EN_X) ? k : K), (int16_t)c, (int16_t)-m,
                             (uint8_t)(modo | (lineal ? KP16M_LINEAL : 0))};
        X = Y;
        Y = W;
        dx = dy;
        dy = dt;
    }
    z->l = (uint16_t)dx;
    return true;
}

/* Una ronda: devuelve W, congruente con y^2 + x + k o c*y + x + k. tipo es constante donde importa la velocidad. */
typedef struct kp16m_cte { kp16_v p, s, mx; } kp16m_cte;
static inline __attribute__((always_inline)) kp16_v kp16m_paso(kp16_v x, kp16_v y, kp16_v k, kp16_v c, kp16_v f,
                                                               kp16m_cte C, int tipo) {
    kp16_v a = y, q;
    if (!(tipo & KP16M_LINEAL)) { kp16_v ys = kp16_v_izq(y, C.s); a = kp16_v_rdmulh(ys, ys); c = y; }
    if (tipo & KP16M_K_EN_X) { x = kp16_v_suma(x, k); q = kp16_v_rdmulh(a, f); }
    else q = kp16_v_rdmla(k, a, f);
    if (tipo & KP16M_RED_X) q = kp16_v_rdmla(q, x, C.mx);
    return kp16_v_mla(kp16_v_mla(x, y, c), q, C.p);
}

/* Las np rondas del plan sobre n puntos (múltiplo de KP16M_CARR): entra x = l, y = r y sale lo mismo. Dos rondas por
 * pasada, con los papeles de x e y cambiados, y un bucle por pareja de tipos. */
#define KP16M_CASO(A, B) case (A) | ((B) << 3): \
        E1_DESENROLLA_4 \
        for (int j = 0; j < n; j += KP16M_CARR) { \
            kp16_v vx = kp16_v_lee(x + j), vy = kp16_v_lee(y + j); \
            vx = kp16m_paso(vx, vy, k1, c1, f1, C, (A)); \
            vy = kp16m_paso(vy, vx, k2, c2, f2, C, (B)); \
            kp16_v_pon(x + j, vx); kp16_v_pon(y + j, vy); \
        } \
        break;
#define KP16M_CASOS(B) KP16M_CASO(0, B) KP16M_CASO(1, B) KP16M_CASO(2, B) KP16M_CASO(3, B) \
                       KP16M_CASO(4, B) KP16M_CASO(5, B) KP16M_CASO(6, B) KP16M_CASO(7, B)
static void kp16m_bloque(int16_t *restrict x, int16_t *restrict y, int n, const kp16m_ronda *u, int np, int32_t p) {
    const kp16m_mod M = kp16m_mod_de(p);
    const kp16m_cte C = {kp16_v_dup((int16_t)p), kp16_v_dup((int16_t)M.s), kp16_v_dup((int16_t)-M.mx)};
    for (; np >= 2; np -= 2, u += 2) {
        const kp16_v k1 = kp16_v_dup(u[0].k), c1 = kp16_v_dup(u[0].c), f1 = kp16_v_dup(u[0].f);
        const kp16_v k2 = kp16_v_dup(u[1].k), c2 = kp16_v_dup(u[1].c), f2 = kp16_v_dup(u[1].f);
        switch (u[0].tipo | (u[1].tipo << 3)) {
            KP16M_CASOS(0) KP16M_CASOS(1) KP16M_CASOS(2) KP16M_CASOS(3)
            KP16M_CASOS(4) KP16M_CASOS(5) KP16M_CASOS(6) KP16M_CASOS(7)
        }
    }
    if (np == 0) return;
    const kp16_v k1 = kp16_v_dup(u->k), c1 = kp16_v_dup(u->c), f1 = kp16_v_dup(u->f);
    for (int j = 0; j < n; j += KP16M_CARR) {
        const kp16_v vx = kp16_v_lee(x + j), vy = kp16_v_lee(y + j);
        kp16_v_pon(x + j, vy);
        kp16_v_pon(y + j, kp16m_paso(vx, vy, k1, c1, f1, C, u->tipo));
    }
}
#undef KP16M_CASO
#undef KP16M_CASOS

#include "kripta_ps_cadena_canonica.inc"
#include "kripta_ps_anillo16.inc"

/* live[i] = 1 en los nodos de los que depende alguna salida, y 0 en los demás. */
static void e1_vivos(const e1_build *B, const int *out_node, int n_out, uint8_t *live) {
    memset(live, 0, (size_t)B->n);
    for (int i = 0; i < n_out; i++) if (out_node[i] >= 0) live[out_node[i]] = 1;
    for (int i = B->n - 1; i >= 0; i--) {
        if (!live[i] || B->nd[i].kind != E1N_OP) continue;
        live[B->nd[i].a] = 1;
        if (B->nd[i].b >= 0) live[B->nd[i].b] = 1;
        if (B->nd[i].op == E1_SEL) live[B->nd[i].s] = 1;
    }
}

/* Resto escrito con idiv: a - (a idiv K)*K (o a - K*(a idiv K)) es a mod K. Con a entero, |a| < 2^53, y K entero
 * constante, 1 <= |K| < 2^31, el intérprete calcula q = a / K y r = a % K con la división entera de C, y a = q*K + r
 * sea cual sea el signo de a y de K. |q*K| <= |a|, así que en double el producto y la resta son exactos y dan r. Un r
 * nulo sale +0 de las dos formas: x - x = +0 si x no es 0, y si a = +0, +0 - (+-0) = +0 (a no puede ser -0). La bandera
 * de booleano es 0 en las dos. El nodo pasa a ser el mod, que tiene la cota |r| < |K|; por intervalos, la resta solo
 * tendría |r| <= 2|a|, que crece en cada vuelta de una cadena. Quien más lea el idiv o el producto los sigue teniendo.
 * true: lo ha cambiado. */
static bool e1_resto(const e1_build *B, const e1_rng *R, e1_node *x) {
    if (x->op != PS_OP_SUB || B->nd[x->b].kind != E1N_OP || B->nd[x->b].op != PS_OP_MUL) return false;
    const e1_node *m = &B->nd[x->b];
    const int q = (B->nd[m->a].kind == E1N_K) ? m->b : m->a, k = (q == m->a) ? m->b : m->a;
    const e1_node *d = &B->nd[q];
    if (d->kind != E1N_OP || d->op != PS_OP_IDIV || d->a != x->a || d->b != k || B->nd[k].kind != E1N_K) return false;
    const double K = B->nd[k].c, tope = 9007199254740992.0;     /* 2^53 */
    const e1_rng *a = &R[x->a];
    if (trunc(K) != K || !(fabs(K) >= 1.0) || !(fabs(K) < 2147483648.0)) return false;
    if (!a->integ || a->nan || a->mz || !(a->lo > -tope) || !(a->hi < tope)) return false;
    x->op = PS_OP_MOD;
    x->b = k;
    return true;
}

/* Un tramo de KP_ANILLO como instrucción: sus puertos pasan a virtuales int32. */
static void kz_baja(e1_low *L, kz_tramo *t, int k) {
    for (int e = 0; e < t->ne; e++) t->e[e].v = e1_vI(L, t->e[e].nodo);
    for (int s = 0; s < t->ns; s++) t->s[s].v = L->vi[t->s[s].nodo] = e1_newv(L, false, 0, 0.0);
    e1_emit(L, E1K_ANILLO, -1, -1, -1, k);
}
static void kz_lecturas(const kz_lista *Z, int k, int32_t *nuse) {
    for (int e = 0; e < Z->t[k].ne; e++) nuse[Z->t[k].e[e].v] += 2;       /* no se funden con el tramo */
}
static void kz_escrituras(const kz_lista *Z, int k, int32_t t, int32_t *def) {
    for (int s = 0; s < Z->t[k].ns; s++) def[Z->t[k].s[s].v] = t;
}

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
    L->vt = (int32_t *)malloc(((size_t)N + 1) * sizeof(int32_t));
    e1_prog *P = NULL;
    int32_t *last = NULL, *phys = NULL, *fri = NULL, *frf = NULL;
    int in_v[16], out_v[16], an = 0;
    bool restos = false;
    kz_lista Z = {0};
    L->anillo = &Z;
    if (!live || !R || !L->vi || !L->vfreg || !L->vt) goto fin;
    e1_vivos(B, out_node, n_out, live);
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
            /* NaN y -0 en la entrada: ese punto lo evalúa el intérprete (e1_eval_batch) */
            R[i].lo = lo; R[i].hi = hi; R[i].integ = false; R[i].nan = false; R[i].mz = false;
        } else if (x->op == E1_SEL) {
            const e1_rng *t = &R[x->b], *f = &R[x->s];
            R[i].lo = fmin(t->lo, f->lo);
            R[i].hi = fmax(t->hi, f->hi);
            R[i].integ = t->integ && f->integ;
            R[i].mz = t->mz || f->mz;
            R[i].nan = t->nan || f->nan;
        } else {
            restos |= e1_resto(B, R, &B->nd[i]);
            if (!e1_range(x->op, x->bl, &R[x->a], x->b >= 0 ? &R[x->b] : &R[x->a], &R[i])) goto fin;
        }
    }
    if (restos) e1_vivos(B, out_node, n_out, live);     /* los idiv y los productos que ya nadie lee */

    P = (e1_prog *)calloc(1, sizeof(e1_prog));
    if (!P) goto fin;
    P->n_in = n_in;
    P->n_out = n_out;
    kz_busca(&Z, B, R, live, out_node, n_out);
    for (int j = 0; j < 16; j++) { P->in_reg[j] = -1; in_v[j] = -1; out_v[j] = -1; }
    for (int i = 0; i < N; i++) { L->vi[i] = -1; L->vfreg[i] = -1; L->vt[i] = -1; }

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
        e1_reg_sync(L, i);
        while (an < Z.n && i >= Z.t[an].n1) an++;
        if (an < Z.n && i >= Z.t[an].n0) {
            if (L->n == 0 || L->v[L->n - 1].op != E1K_ANILLO || L->v[L->n - 1].k != an) kz_baja(L, &Z.t[an], an);
            continue;
        }
        int a = x->a, b = x->b;
        const e1_node *xa = &B->nd[a];
        const e1_node *xb = (b >= 0) ? &B->nd[b] : NULL;
        bool ai = e1_hasI(L, a);
        bool bi = (b >= 0) && e1_hasI(L, b);
        bool ri = e1_isi32(r);
        int op = x->op;
        if (op == PS_OP_ADD && ((xb->kind == E1N_K && xb->c == 0.0 && !e1_negzero(xb->c) && !R[a].mz) ||
                                (xa->kind == E1N_K && xa->c == 0.0 && !e1_negzero(xa->c) && !R[b].mz))) {
            /* x + 0 con x que no puede ser -0: x con todos sus bits */
            int o = (xb->kind == E1N_K && xb->c == 0.0 && !e1_negzero(xb->c) && !R[a].mz) ? a : b;
            if (B->nd[o].kind != E1N_K) {
                L->vi[i] = L->vi[o];
                L->vfreg[i] = L->vfreg[o];
                continue;
            }
        }
        switch (op) {
            case E1_SEL: {
                int t = b, f = x->s;
                int vc = e1_vT(L, a);
                bool sel_i = e1_hasI(L, t) && e1_hasI(L, f) && ri;
                int va = sel_i ? e1_vI(L, t) : e1_vF(L, t), vb = sel_i ? e1_vI(L, f) : e1_vF(L, f);
                int d = e1_newv(L, !sel_i, 0, 0.0);
                e1_emit(L, sel_i ? E1K_SEL_I : E1K_SEL_F, d, va, vb, 0);
                if (!L->bad) L->v[L->n - 1].c = vc;
                if (sel_i) {
                    L->vi[i] = d;
                } else {
                    L->vfreg[i] = d;
                    e1_toI(L, i, d);
                }
                break;
            }
            case PS_OP_SIN: case PS_OP_COS: {
                int fa = e1_vF(L, a);
                int d = e1_newv(L, true, 0, 0.0);
                e1_emit(L, op == PS_OP_SIN ? E1K_SIN_F : E1K_COS_F, d, fa, -1, 0);
                L->vfreg[i] = d;
                L->trig = true;
                break;
            }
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
    e1_reg_sync(L, N);
    P->cf = B->nrg > 0;
    for (int o = 0; o < n_out && !L->bad; o++) {
        P->out_zero[o] = 0;
        int q = out_node[o];
        if (q < 0) { P->out_zero[o] = 1; continue; }
        if (B->nd[q].kind == E1N_K || L->vfreg[q] >= 0) { out_v[o] = e1_vF(L, q); P->out_f64[o] = 1; }
        else { out_v[o] = L->vi[q]; P->out_f64[o] = 0; }
    }
    if (L->bad) goto malo;

    e1_fuse(L, out_v, n_out);
    kp_cadena(L, out_v, n_out);
    if (L->bad) goto malo;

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
            if (q->op == E1K_ANILLO) { for (int e = 0; e < Z.t[q->k].ne; e++) last[Z.t[q->k].e[e].v] = t; continue; }
            if (q->a >= 0) last[q->a] = t;
            if (q->b >= 0 && q->op != E1K_CHAINL) last[q->b] = t;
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
        int salto[E1_PROF + 2], nsalto = 0;
        for (int t = 0; t < L->n; t++) {
            const e1_vins *q = &L->v[t];
            if (q->op == E1K_DEAD) continue;
            if (q->op == E1K_SKIP || q->op == E1K_FIN) {
                e1_ins *pi = &P->code[P->n_code];
                memset(pi, 0, sizeof(*pi));
                pi->op = q->op;
                if (q->op == E1K_SKIP) {
                    if (nsalto >= E1_PROF + 2) goto malo;
                    salto[nsalto++] = P->n_code;
                    pi->a = (uint16_t)phys[q->a];
                    pi->k = q->k;
                    if (last[q->a] == t && !L->vpin[q->a]) fri[nfi++] = phys[q->a];
                } else {
                    if (nsalto == 0) goto malo;
                    P->code[salto[--nsalto]].k2 = P->n_code;
                }
                P->n_code++;
                continue;
            }
            if (q->op == E1K_ANILLO) {
                /* salidas en registros nuevos, distintos de los de las entradas; las que nadie lee quedan libres al momento */
                kz_tramo *z = &Z.t[q->k];
                e1_ins *pi = &P->code[P->n_code++];
                memset(pi, 0, sizeof(*pi));
                pi->op = q->op;
                pi->k = q->k;
                for (int s = 0; s < z->ns; s++) phys[z->s[s].v] = nfi ? fri[--nfi] : nri++;
                for (int e = 0; e < z->ne; e++) {
                    const int v = z->e[e].v;
                    if (last[v] == t && !L->vpin[v]) { fri[nfi++] = phys[v]; last[v] = -2; }     /* una vez */
                    z->e[e].v = phys[v];
                }
                for (int s = 0; s < z->ns; s++) {
                    const int v = z->s[s].v;
                    if (last[v] < 0) fri[nfi++] = phys[v];
                    z->s[s].v = phys[v];
                }
                if (nri > E1_MAX_REGS) goto malo;
                continue;
            }
            bool df = L->vf64[q->d];
            int pd = df ? (nff ? frf[--nff] : nrf++) : (nfi ? fri[--nfi] : nri++);
            phys[q->d] = pd;
            bool cad = (q->op == E1K_CHAINL);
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
        P->memo_reg = -1;
        if (L->trig) { P->memo_reg = nrf; nrf += 8; }
        P->n_ri = nri;
        P->n_rf = nrf;
        P->pasos = L->ps; P->n_pasos = L->nps; L->ps = NULL;
        P->kp16c = NULL;
        P->kp16m = NULL;
        for (int c = 0; c < P->n_code; c++) {
            e1_ins *z = &P->code[c];
            if (z->op != E1K_CHAINL) continue;
            z->pad = 0;
            if (!P->kp16c && !(P->kp16c = (int16_t *)calloc((size_t)P->n_pasos + 1, sizeof(int16_t)))) continue;
            uint32_t par = 0; int modo = kp16_prueba(P->pasos + z->k, z->k2, P->kp16c + z->k, &par);
            if (modo) { z->pad = (uint16_t)modo; z->m = par; continue; }
#if defined(__x86_64__)
            if (!__builtin_cpu_supports("ssse3")) continue;     /* los núcleos de kp16m_run */
#else
            if (KP16M_CARR == 1) continue;      /* sin carriles vectoriales, el núcleo de 32 bits es más rápido */
#endif
            if (kp_canon_cadena(P, z, c)) continue;
            if (!P->kp16m && !(P->kp16m = (kp16m_ronda *)calloc((size_t)P->n_pasos, sizeof(kp16m_ronda)))) continue;
            kp16m_despl des;
            if (kp16m_plan(P->pasos + z->k, z->k2, P->kp16m + z->k, &des)) {
                z->pad = KP16M_PAD;
                z->m = des.r0 | ((uint32_t)des.l << 16);
            }
        }
        for (int o = 0; o < n_out; o++) P->out_reg[o] = (out_v[o] >= 0) ? phys[out_v[o]] : -1;
        size_t por_punto = (size_t)nri * 4 + (size_t)nrf * 8;
        size_t lanes = por_punto ? (size_t)(192 * 1024) / por_punto : E1_L;
        if (lanes > E1_L) lanes = E1_L;
        if (lanes < 64) lanes = 64;
        /* con una cadena perezosa, lotes múltiplos de KP_GL, para no dejar bloques de KP16 a medias */
        bool kp_hay = false;
        for (int c = 0; c < P->n_code; c++) if (P->code[c].op == E1K_CHAINL || P->code[c].op == E1K_ANILLO) kp_hay = true;
        if (kp_hay && lanes >= KP_GL) lanes -= lanes % KP_GL;
        /* con regiones, lotes cortos: una región se salta si todo el lote va por la otra rama */
        if (P->cf && lanes > E1_LCF) lanes = E1_LCF;
        P->lanes = (int)(lanes & ~(size_t)(E1_CB - 1));
        P->anillo = Z.t; P->n_anillo = Z.n;
        memset(&Z, 0, sizeof(Z));
    }
    goto fin;
malo:
    e1_free(P);
    P = NULL;
fin:
    kz_libera(&Z);
    free(live);
    free(R);
    free(L->vi);
    free(L->vfreg);
    free(L->vt);
    free(L->apunte);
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

#define E1_R restrict

#if defined(__x86_64__)
/* kp_cadena_run en x86: la misma ronda y la misma reducción perezosa con CARR carriles de 32 bits por registro (8 con
 * AVX2, 16 con AVX-512) y NR registros para x (= l) y otros tantos para y (= r), dos rondas por iteración
 * intercambiando los papeles. En kp_cadena 0 <= t < 2^31 y D >= 2, así que q = (t * 2*inv0) >> 32 sin signo es el
 * vqdmulh de arm64: dos productos de 32x32 a 64 bits, carriles pares e impares, y las mitades altas juntas. Si en
 * todos los pasos b1 = 1 y a2 es 0 o 1, esos dos productos sobran: a2*y es y con la máscara -a2 (los mismos enteros).
 * El núcleo se elige al ejecutar, según la CPU. */
#define KP_X86_RONDA(OP, SI, ALTAS, x, y, k_, bx_, ay_) do { \
        __typeof__(x) t_ = OP(add_epi32)(OP(add_epi32)(bx_, k_), OP(mullo_epi32)(ay_, (y))); \
        __typeof__(x) p_ = OP(mul_epu32)(t_, vI), i_ = OP(mul_epu32)(OP(srli_epi64)(t_, 32), vI); \
        (x) = OP(sub_epi32)(t_, OP(mullo_epi32)(ALTAS(p_, i_), vD)); } while (0)
#define KP_X86_UNO(OP, SI, ALTAS, x, y, s) \
        KP_X86_RONDA(OP, SI, ALTAS, x, y, k##s, (x), OP(add_epi32)(OP(and_##SI)((y), m##s), l##s))
#define KP_X86_GEN(OP, SI, ALTAS, x, y, s) \
        KP_X86_RONDA(OP, SI, ALTAS, x, y, k##s, OP(mullo_epi32)((x), b##s), \
                     OP(add_epi32)(OP(mullo_epi32)((y), m##s), l##s))
#define KP_X86_PASO(OP, s, q, sg) \
        const __typeof__(vD) k##s = OP(set1_epi32)((int32_t)(q)->k2), l##s = OP(set1_epi32)((int32_t)(q)->a1), \
                             m##s = OP(set1_epi32)((sg) * (int32_t)(q)->a2), b##s = OP(set1_epi32)((int32_t)(q)->b1); \
        (void)b##s
#define KP_X86_RONDAS(OP, SI, ALTAS, RONDA, sg) \
        for (; i + 1 < np; i += 2) { \
            KP_X86_PASO(OP, 1, ps + i, sg); KP_X86_PASO(OP, 2, ps + i + 1, sg); \
            for (int j = 0; j < NR; j++) { RONDA(OP, SI, ALTAS, X[j], Y[j], 1); RONDA(OP, SI, ALTAS, Y[j], X[j], 2); } \
        } \
        if (i < np) { \
            KP_X86_PASO(OP, 1, ps + i, sg); \
            for (int j = 0; j < NR; j++) RONDA(OP, SI, ALTAS, X[j], Y[j], 1); \
        }
#define KP_X86(NOMBRE, OBJETIVO, VEC, CARR, REGS, OP, SI, ALTAS) \
__attribute__((target(OBJETIVO))) \
static void NOMBRE(const int32_t *E1_R r0, const int32_t *E1_R l0, int32_t *E1_R dr, int32_t *E1_R dl, \
                   int n, const e1_paso *ps, int np) { \
    enum { NR = (REGS), G = NR * (CARR) }; \
    const VEC vD = OP(set1_epi32)((int32_t)ps[0].D), vI = OP(set1_epi32)((int32_t)(2147483648u / ps[0].D * 2u)); \
    bool uno = true; \
    for (int i = 0; i < np; i++) uno = uno && ps[i].b1 == 1 && ps[i].a2 <= 1; \
    for (int i0 = 0; i0 < n; i0 += G) { \
        int cnt = (n - i0 < G) ? n - i0 : G, i = 0; \
        int32_t a[G], b[G]; \
        for (int j = 0; j < G; j++) { int s = i0 + (j < cnt ? j : 0); a[j] = l0[s]; b[j] = r0[s]; } \
        VEC X[NR], Y[NR]; \
        for (int j = 0; j < NR; j++) { \
            X[j] = OP(loadu_##SI)((const VEC *)(a + (CARR) * j)); \
            Y[j] = OP(loadu_##SI)((const VEC *)(b + (CARR) * j)); \
        } \
        if (uno) { KP_X86_RONDAS(OP, SI, ALTAS, KP_X86_UNO, -1) } \
        else { KP_X86_RONDAS(OP, SI, ALTAS, KP_X86_GEN, 1) } \
        /* tras un número impar de rondas, x guarda la r nueva e y la l */ \
        for (int j = 0; j < NR; j++) { \
            VEC x = OP(min_epu32)(X[j], OP(sub_epi32)(X[j], vD)), y = OP(min_epu32)(Y[j], OP(sub_epi32)(Y[j], vD)); \
            OP(storeu_##SI)((VEC *)(a + (CARR) * j), (np & 1) ? y : x); \
            OP(storeu_##SI)((VEC *)(b + (CARR) * j), (np & 1) ? x : y); \
        } \
        for (int j = 0; j < cnt; j++) { dr[i0 + j] = b[j]; dl[i0 + j] = a[j]; } \
    } \
}
#define KP_OP256(f) _mm256_##f
#define KP_OP512(f) _mm512_##f
#define KP_ALTAS256(p, i) _mm256_blend_epi32(_mm256_srli_epi64((p), 32), (i), 0xAA)
#define KP_ALTAS512(p, i) _mm512_mask_shuffle_epi32((i), 0x5555, (p), (_MM_PERM_ENUM)0xF5)
KP_X86(kp_cadena_avx2, "avx2", __m256i, 8, 6, KP_OP256, si256, KP_ALTAS256)
KP_X86(kp_cadena_avx512, "avx512f", __m512i, 16, 6, KP_OP512, si512, KP_ALTAS512)
#endif

/* Núcleo de la cadena perezosa (E1K_CHAINL). Entradas r0 (a) y l0 (c); salidas r final (dr) y l final (dl).
 * Ronda (x, y) -> (y, t mod D) con t = k + b1*x + (a2*y + a1)*y; los cuatro coeficientes del paso van en un
 * vector y se usan por carril (vmlaq_laneq_s32). Reducción perezosa con vqdmulhq_s32, carriles en registros,
 * dos rondas por iteración (los papeles de x e y se intercambian sin mover registros), barrera de registros y
 * desenrollado completo: adaptados de kret-pdf-engine arena-5f0974a (commit 5f0974a), src/bp_int_shade.h
 * (ps_int_shade_row), © no0bie, AGPL-3.0-only. Aquí la ronda impar también es perezosa y la corrección final es
 * vminq_u32(x, x - D). Validez: kp_cadena. Los carriles de relleno repiten el primer punto del bloque. */
static void kp_cadena_run(const int32_t *E1_R r0, const int32_t *E1_R l0, int32_t *E1_R dr, int32_t *E1_R dl,
                          int n, const e1_paso *ps, int np) {
#if defined(__x86_64__)
    if (__builtin_cpu_supports("avx512f")) { kp_cadena_avx512(r0, l0, dr, dl, n, ps, np); return; }
    if (__builtin_cpu_supports("avx2")) { kp_cadena_avx2(r0, l0, dr, dl, n, ps, np); return; }
#endif
    const uint32_t Du = ps[0].D;
    const int32_t inv0 = (int32_t)(2147483648u / Du);
    for (int i0 = 0; i0 < n; i0 += KP_G) {
        int cnt = (n - i0 < KP_G) ? n - i0 : KP_G;
        int32_t a[KP_G], b[KP_G];       /* a = l, b = r */
        for (int j = 0; j < KP_G; j++) { int s = i0 + (j < cnt ? j : 0); a[j] = l0[s]; b[j] = r0[s]; }
#if defined(__aarch64__)
        int32x4_t ax[KP_NV], by[KP_NV];
        for (int j = 0; j < KP_NV; j++) { ax[j] = vld1q_s32(a + j * 4); by[j] = vld1q_s32(b + j * 4); }
        uint32_t sa[KP_ESC], sb[KP_ESC];
        for (int s = 0; s < KP_ESC; s++) { sa[s] = (uint32_t)a[4 * KP_NV + s]; sb[s] = (uint32_t)b[4 * KP_NV + s]; }
        int32x4_t inv = vdupq_n_s32(inv0);
        int32x4_t mod = vdupq_n_s32((int32_t)Du);
        __asm__ volatile("" : "+w"(inv), "+w"(mod));
        /* (x, y) -> x = t mod D (perezoso), con C = {k, a2, a1, b1} */
#define KP_RONDA(x, y, C, kk, a1) do { int32x4_t w_ = vmlaq_laneq_s32((kk), (x), (C), 3); \
        int32x4_t t_ = vmlaq_s32(w_, vmlaq_laneq_s32((a1), (y), (C), 1), (y)); \
        (x) = vmlsq_s32(t_, vqdmulhq_s32(t_, inv), mod); } while (0)
#define KP_RONDA_ESC(x, y, p) do { uint32_t t_ = (p)->k2 + (p)->b1 * (x) + ((p)->a2 * (y) + (p)->a1) * (y); \
        (x) = t_ - (uint32_t)(((uint64_t)t_ * (uint32_t)inv0) >> 31) * Du; } while (0)
        int i = 0;
        for (; i + 1 < np; i += 2) {
            int32x4_t c1 = vld1q_s32((const int32_t *)&ps[i].k2), c2 = vld1q_s32((const int32_t *)&ps[i + 1].k2);
            int32x4_t k1 = vdupq_laneq_s32(c1, 0), m1 = vdupq_laneq_s32(c1, 2);
            int32x4_t k2 = vdupq_laneq_s32(c2, 0), m2 = vdupq_laneq_s32(c2, 2);
            E1_DESENROLLA
            for (int j = 0; j < KP_NV; j++) { KP_RONDA(ax[j], by[j], c1, k1, m1); KP_RONDA(by[j], ax[j], c2, k2, m2); }
            /* carriles escalares: la misma ronda perezosa en registros enteros (madd, mul, lsr, msub) */
            E1_DESENROLLA
            for (int s = 0; s < KP_ESC; s++) {
                KP_RONDA_ESC(sa[s], sb[s], &ps[i]);
                KP_RONDA_ESC(sb[s], sa[s], &ps[i + 1]);
                __asm__ volatile("" : "+r"(sa[s]), "+r"(sb[s]));
            }
        }
        if (i < np) {
            int32x4_t c1 = vld1q_s32((const int32_t *)&ps[i].k2);
            int32x4_t k1 = vdupq_laneq_s32(c1, 0), m1 = vdupq_laneq_s32(c1, 2);
            for (int j = 0; j < KP_NV; j++) {
                KP_RONDA(ax[j], by[j], c1, k1, m1);
                int32x4_t tmp = ax[j]; ax[j] = by[j]; by[j] = tmp;
            }
            for (int s = 0; s < KP_ESC; s++) {
                KP_RONDA_ESC(sa[s], sb[s], &ps[i]);
                uint32_t tmp = sa[s]; sa[s] = sb[s]; sb[s] = tmp;
            }
        }
#undef KP_RONDA
#undef KP_RONDA_ESC
        for (int s = 0; s < KP_ESC; s++) {
            a[4 * KP_NV + s] = (int32_t)(sa[s] >= Du ? sa[s] - Du : sa[s]);
            b[4 * KP_NV + s] = (int32_t)(sb[s] >= Du ? sb[s] - Du : sb[s]);
        }
        for (int j = 0; j < KP_NV; j++) {
            uint32x4_t x = vreinterpretq_u32_s32(ax[j]), y = vreinterpretq_u32_s32(by[j]);
            uint32x4_t m = vreinterpretq_u32_s32(mod);
            vst1q_s32(a + j * 4, vreinterpretq_s32_u32(vminq_u32(x, vsubq_u32(x, m))));
            vst1q_s32(b + j * 4, vreinterpretq_s32_u32(vminq_u32(y, vsubq_u32(y, m))));
        }
#else
        /* misma aritmética en C (sqdmulh sin saturación: (2*t*inv) >> 32), para las CPU x86-64 sin
         * AVX2 */
        for (int i = 0; i < np; i++) {
            const e1_paso *p = &ps[i];
            for (int j = 0; j < KP_G; j++) {
                uint32_t x = (uint32_t)a[j], y = (uint32_t)b[j];
                int32_t tt = (int32_t)(p->k2 + p->b1 * x + (p->a2 * y + p->a1) * y);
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

/* KP16: núcleo de 16 bits (ver kp16_prueba). Bloques de KP16_G puntos: KP16_NV vectores de 8 carriles para x
 * (= l) e y (= r), dos rondas por iteración intercambiando los papeles. Relleno: el primer punto del bloque. */
static inline int32_t kp16_canon(int32_t v, int32_t p) { v %= p; return v < 0 ? v + p : v; }
#if defined(__x86_64__)
/* KP16 en x86: las mismas rondas con CARR carriles de 16 bits por registro (16 con AVX2, 32 con AVX-512BW) y
 * KP16_NV / 2 registros para x y otros tantos para y, así que el bloque es de 96 o de 192 puntos. vpmulhrsw es
 * sqrdmulh salvo en -2^15 por -2^15, que kp16_prueba excluye (|y| < 2^15 y M <= 32767), y en el modo 3 c + q' no
 * satura, así que la suma con vuelta da lo mismo en los dos modos. El núcleo se elige al ejecutar, según la CPU. */
_Static_assert(KP16_NV % 2 == 0, "KP16_NV par: dos vectores de 8 carriles por registro de 256 bits");
#define KP16_RONDA(OP, x, y, c) do { __typeof__(x) h_ = OP(mulhrs_epi16)((y), (y)); \
        (x) = OP(add_epi16)((x), OP(mullo_epi16)((y), (y))); \
        (x) = OP(sub_epi16)((x), OP(mullo_epi16)(h_, vR)); \
        __typeof__(x) t_ = OP(add_epi16)((c), OP(mulhrs_epi16)((x), vM)); \
        (x) = OP(add_epi16)((x), OP(mullo_epi16)(t_, vP)); } while (0)
#define KP16_X86(NOMBRE, OBJETIVO, VEC, CARR, OP, CARGA, GUARDA) \
__attribute__((target(OBJETIVO))) \
static void NOMBRE(const int32_t *E1_R r0, const int32_t *E1_R l0, int32_t *E1_R dr, int32_t *E1_R dl, \
                   int n, const e1_paso *ps, int np, const int16_t *cs, uint32_t par) { \
    enum { NR = KP16_NV / 2, G = NR * (CARR) }; \
    const int32_t p = (int32_t)ps[0].D; \
    const VEC vR = OP(set1_epi16)((int16_t)(uint16_t)(par & 0xFFFFu)); \
    const VEC vM = OP(set1_epi16)((int16_t)(uint16_t)(par >> 16)), vP = OP(set1_epi16)((int16_t)p); \
    for (int i0 = 0; i0 < n; i0 += G) { \
        int cnt = (n - i0 < G) ? n - i0 : G; \
        int16_t a[G], b[G]; \
        for (int j = 0; j < G; j++) { \
            int s = i0 + (j < cnt ? j : 0); \
            a[j] = (int16_t)kp16_canon(l0[s], p); b[j] = (int16_t)kp16_canon(r0[s], p); \
        } \
        VEC X[NR], Y[NR]; \
        for (int j = 0; j < NR; j++) { \
            X[j] = CARGA((const VEC *)(a + (CARR) * j)); \
            Y[j] = CARGA((const VEC *)(b + (CARR) * j)); \
        } \
        int i = 0; \
        for (; i + 1 < np; i += 2) { \
            const VEC c1 = OP(set1_epi16)(cs[i]), c2 = OP(set1_epi16)(cs[i + 1]); \
            for (int j = 0; j < NR; j++) { KP16_RONDA(OP, X[j], Y[j], c1); KP16_RONDA(OP, Y[j], X[j], c2); } \
        } \
        bool impar = i < np; \
        if (impar) { \
            const VEC c1 = OP(set1_epi16)(cs[i]); \
            for (int j = 0; j < NR; j++) KP16_RONDA(OP, X[j], Y[j], c1); \
        } \
        /* tras un número impar de rondas, x guarda la r nueva e y la l */ \
        for (int j = 0; j < NR; j++) { \
            GUARDA((VEC *)(a + (CARR) * j), impar ? Y[j] : X[j]); \
            GUARDA((VEC *)(b + (CARR) * j), impar ? X[j] : Y[j]); \
        } \
        for (int j = 0; j < cnt; j++) { dr[i0 + j] = kp16_canon(b[j], p); dl[i0 + j] = kp16_canon(a[j], p); } \
    } \
}
#define KP16_OP256(f) _mm256_##f
#define KP16_OP512(f) _mm512_##f
KP16_X86(kp16_run_avx2, "avx2", __m256i, 16, KP16_OP256, _mm256_loadu_si256, _mm256_storeu_si256)
KP16_X86(kp16_run_avx512, "avx512bw", __m512i, 32, KP16_OP512, _mm512_loadu_si512, _mm512_storeu_si512)
#undef KP16_RONDA

/* KP16M en x86: las rondas de kp16m_paso y el bucle por pareja de tipos de kp16m_bloque, con CARR carriles por registro
 * (8 con SSSE3, 16 con AVX2, 32 con AVX-512BW). rdmulh es vpmulhrsw: solo difieren en -2^15 por -2^15, y el plan no deja
 * que se dé (en y << s por sí mismo, |y << s| < 2^15; los otros factores son -m, con |m| < 2^15). rdmla es la suma con
 * vuelta: el plan acota c + rdmulh(a, b) a int16, así que la que satura da lo mismo. Los 64 bucles se desenrollan solo
 * de dos en dos: enteros (12 vueltas con AVX-512) no caben en la caché de instrucciones. */
#define KP16M_X86_PASO(OP, x, y, k_, c_, f_, T) do { \
        __typeof__(x) a_ = (y), v_ = (c_), q_; \
        if (!((T) & KP16M_LINEAL)) { a_ = OP(sll_epi16)((y), vS); a_ = OP(mulhrs_epi16)(a_, a_); v_ = (y); } \
        q_ = OP(mulhrs_epi16)(a_, (f_)); \
        if ((T) & KP16M_K_EN_X) (x) = OP(add_epi16)((x), (k_)); else q_ = OP(add_epi16)(q_, (k_)); \
        if ((T) & KP16M_RED_X) q_ = OP(add_epi16)(q_, OP(mulhrs_epi16)((x), vMX)); \
        (x) = OP(add_epi16)((x), OP(mullo_epi16)((y), v_)); \
        (x) = OP(add_epi16)((x), OP(mullo_epi16)(q_, vP)); } while (0)
#define KP16M_X86_CTE(OP, s, r) \
        const __typeof__(vP) k##s = OP(set1_epi16)((r)->k), c##s = OP(set1_epi16)((r)->c), f##s = OP(set1_epi16)((r)->f)
#define KP16M_X86_CASO(OP, SI, CARR, A, B) case (A) | ((B) << 3): \
        E1_DESENROLLA_2 \
        for (int j = 0; j < n; j += (CARR)) { \
            __typeof__(vP) X = OP(load_##SI)((const void *)(x + j)), Y = OP(load_##SI)((const void *)(y + j)); \
            KP16M_X86_PASO(OP, X, Y, k1, c1, f1, A); \
            KP16M_X86_PASO(OP, Y, X, k2, c2, f2, B); \
            OP(store_##SI)((void *)(x + j), X); OP(store_##SI)((void *)(y + j), Y); \
        } \
        break;
#define KP16M_X86_CASOS(OP, SI, CARR, B) \
        KP16M_X86_CASO(OP, SI, CARR, 0, B) KP16M_X86_CASO(OP, SI, CARR, 1, B) KP16M_X86_CASO(OP, SI, CARR, 2, B) \
        KP16M_X86_CASO(OP, SI, CARR, 3, B) KP16M_X86_CASO(OP, SI, CARR, 4, B) KP16M_X86_CASO(OP, SI, CARR, 5, B) \
        KP16M_X86_CASO(OP, SI, CARR, 6, B) KP16M_X86_CASO(OP, SI, CARR, 7, B)
/* Resto en [0, p) de un int32: el cociente en doble, truncado, falla como mucho en uno cuando v es múltiplo de p. */
static inline __attribute__((always_inline)) int32_t kp16m_x86_canon(int32_t v, int32_t p, double inv) {
    int32_t r = v - (int32_t)((double)v * inv) * p;
    r += (r >> 31) & p;
    r -= p;
    return r + ((r >> 31) & p);
}
#define KP16M_X86(NOMBRE, OBJETIVO, VEC, CARR, OP, SI) \
__attribute__((target(OBJETIVO))) \
static void NOMBRE(const int32_t *E1_R r0, const int32_t *E1_R l0, int32_t *E1_R dr, int32_t *E1_R dl, int nt, \
                   const kp16m_ronda *u0, kp16m_despl z, int np0, int32_t p) { \
    enum { G = 384 }; \
    _Alignas(64) int16_t x[G], y[G]; \
    const kp16m_mod M = kp16m_mod_de(p); \
    const double inv = 1.0 / p; \
    VEC vP = OP(set1_epi16)((int16_t)p), vMX = OP(set1_epi16)((int16_t)-M.mx); \
    const __m128i vS = _mm_cvtsi32_si128(M.s); \
    for (int i0 = 0; i0 < nt; i0 += G) { \
        const int cnt = (nt - i0 < G) ? nt - i0 : G, n = (cnt + (CARR) - 1) & -(CARR); \
        const kp16m_ronda *u = u0; \
        int np = np0; \
        for (int j = 0; j < cnt; j++) x[j] = (int16_t)kp16m_x86_canon(l0[i0 + j], p, inv); \
        for (int j = 0; j < cnt; j++) y[j] = (int16_t)kp16m_x86_canon(r0[i0 + j] - z.r0, p, inv); \
        for (int j = cnt; j < n; j++) { x[j] = x[0]; y[j] = y[0]; } \
        for (; np >= 2; np -= 2, u += 2) { \
            KP16M_X86_CTE(OP, 1, u); KP16M_X86_CTE(OP, 2, u + 1); \
            switch (u[0].tipo | (u[1].tipo << 3)) { \
                KP16M_X86_CASOS(OP, SI, CARR, 0) KP16M_X86_CASOS(OP, SI, CARR, 1) KP16M_X86_CASOS(OP, SI, CARR, 2) \
                KP16M_X86_CASOS(OP, SI, CARR, 3) KP16M_X86_CASOS(OP, SI, CARR, 4) KP16M_X86_CASOS(OP, SI, CARR, 5) \
                KP16M_X86_CASOS(OP, SI, CARR, 6) KP16M_X86_CASOS(OP, SI, CARR, 7) \
            } \
        } \
        if (np) { \
            KP16M_X86_CTE(OP, 1, u); \
            for (int j = 0; j < n; j += (CARR)) { \
                VEC X = OP(load_##SI)((const void *)(x + j)); \
                const VEC Y = OP(load_##SI)((const void *)(y + j)); \
                KP16M_X86_PASO(OP, X, Y, k1, c1, f1, u->tipo); \
                OP(store_##SI)((void *)(x + j), Y); OP(store_##SI)((void *)(y + j), X); \
            } \
        } \
        for (int j = 0; j < cnt; j++) dr[i0 + j] = kp16m_x86_canon(y[j], p, inv); \
        for (int j = 0; j < cnt; j++) dl[i0 + j] = kp16m_x86_canon(x[j] + z.l, p, inv); \
    } \
}
#define KP16_OP128(f) _mm_##f
KP16M_X86(kp16m_run_ssse3, "ssse3", __m128i, 8, KP16_OP128, si128)
KP16M_X86(kp16m_run_avx2, "avx2", __m256i, 16, KP16_OP256, si256)
KP16M_X86(kp16m_run_avx512, "avx512bw", __m512i, 32, KP16_OP512, si512)
KP_CANON_TODOS_X86
KZ_TODOS_X86
/* Con la CPU de ahora; sin SSSE3 no hay cadenas canónicas (ver e1_lower). */
static bool kp_canon_bloque(int16_t *restrict a, int16_t *restrict b, int n, const kp_canon_ronda *t, int np, int32_t p) {
    if (__builtin_cpu_supports("avx512bw")) return kp_canon_bloque512(a, b, n, t, np, p);
    if (__builtin_cpu_supports("avx2")) return kp_canon_bloque256(a, b, n, t, np, p);
    return kp_canon_bloque128(a, b, n, t, np, p);
}
#else
KP_CANON_KP16_V
static kz_nucleo kz_elige(void) { return kz_bloque; }
#endif
static void kp16_run(const int32_t *E1_R r0, const int32_t *E1_R l0, int32_t *E1_R dr, int32_t *E1_R dl,
                     int n, const e1_paso *ps, int np, const int16_t *cs, uint32_t par, int modo) {
#if defined(__x86_64__)
    if (__builtin_cpu_supports("avx512bw")) { kp16_run_avx512(r0, l0, dr, dl, n, ps, np, cs, par); return; }
    if (__builtin_cpu_supports("avx2")) { kp16_run_avx2(r0, l0, dr, dl, n, ps, np, cs, par); return; }
#endif
    const int32_t p = (int32_t)ps[0].D;
    const int16_t R = (int16_t)(uint16_t)(par & 0xFFFFu), nM = (int16_t)(uint16_t)(par >> 16);
    enum { V = 8 * KP16_NV };
    for (int i0 = 0; i0 < n; i0 += KP16_G) {
        int cnt = (n - i0 < KP16_G) ? n - i0 : KP16_G;
        int16_t a[V], b[V];
        for (int j = 0; j < V; j++) {
            int s = i0 + (j < cnt ? j : 0);
            a[j] = (int16_t)kp16_canon(l0[s], p); b[j] = (int16_t)kp16_canon(r0[s], p);
        }
#if defined(__aarch64__)
        int16x8_t X[KP16_NV], Y[KP16_NV];
        for (int j = 0; j < KP16_NV; j++) { X[j] = vld1q_s16(a + 8 * j); Y[j] = vld1q_s16(b + 8 * j); }
        int16x8_t vR = vdupq_n_s16(R), vM = vdupq_n_s16(nM), vP = vdupq_n_s16((int16_t)p);
        __asm__ volatile("" : "+w"(vR), "+w"(vM), "+w"(vP));
#define KP16_T(c, s) (modo == 3 ? kp16_v_rdmla((c), (s), vM) : vaddq_s16((c), vqrdmulhq_s16((s), vM)))
#define KP16_RONDA(x, y, c) do { int16x8_t h_ = vqrdmulhq_s16((y), (y)); (x) = vmlaq_s16((x), (y), (y)); \
        (x) = vmlsq_s16((x), h_, vR); int16x8_t t_ = KP16_T((c), (x)); (x) = vmlaq_s16((x), t_, vP); } while (0)
        int i = 0;
        if (modo == 3) {
            for (; i + 1 < np; i += 2) {
                int16x8_t c1 = vld1q_dup_s16(cs + i), c2 = vld1q_dup_s16(cs + i + 1);
                E1_DESENROLLA
                for (int j = 0; j < KP16_NV; j++) { KP16_RONDA(X[j], Y[j], c1); KP16_RONDA(Y[j], X[j], c2); }
            }
        } else {
            for (; i + 1 < np; i += 2) {
                int16x8_t c1 = vld1q_dup_s16(cs + i), c2 = vld1q_dup_s16(cs + i + 1);
                E1_DESENROLLA
                for (int j = 0; j < KP16_NV; j++) { KP16_RONDA(X[j], Y[j], c1); KP16_RONDA(Y[j], X[j], c2); }
            }
        }
        bool impar = i < np;
        if (impar) {
            int16x8_t c1 = vld1q_dup_s16(cs + i);
            for (int j = 0; j < KP16_NV; j++) KP16_RONDA(X[j], Y[j], c1);
        }
#undef KP16_RONDA
#undef KP16_T
        /* tras un número impar de rondas, x guarda la r nueva e y la l */
        for (int j = 0; j < KP16_NV; j++) {
            vst1q_s16(a + 8 * j, impar ? Y[j] : X[j]);
            vst1q_s16(b + 8 * j, impar ? X[j] : Y[j]);
        }
#else
        /* misma aritmética de 16 bits en C, instrucción a instrucción, para las CPU x86-64 sin AVX2 */
        for (int i = 0; i < np; i++) {
            for (int j = 0; j < V; j++) {
                int16_t x = a[j], y = b[j];
                int16_t h = kp16_qrdmulh(y, y);
                int16_t s = kp16_w(x + (int32_t)y * y);
                s = kp16_w(s - (int32_t)h * R);
                int16_t t = (modo == 3) ? kp16_qrdmlah(cs[i], s, nM) : kp16_w(cs[i] + kp16_qrdmulh(s, nM));
                a[j] = y; b[j] = kp16_w(s + (int32_t)t * p);
            }
        }
#endif
        for (int j = 0; j < V && j < cnt; j++) { dr[i0 + j] = kp16_canon(b[j], p); dl[i0 + j] = kp16_canon(a[j], p); }
    }
}

/* KP16M: la cadena mixta de n puntos con el plan u, z (ver kp16m_plan). Entradas y salidas como en kp_cadena_run. Los
 * bloques van en memoria, en la caché de datos: caben enteros y el cambio de bucle de cada dos rondas se reparte entre
 * más puntos que si fueran en registros. Relleno: el primer punto del bloque. */
#define KP16M_G 384
static void kp16m_run(const int32_t *E1_R r0, const int32_t *E1_R l0, int32_t *E1_R dr, int32_t *E1_R dl, int n,
                      const kp16m_ronda *u, kp16m_despl z, int np, int32_t p) {
#if defined(__x86_64__)
    if (__builtin_cpu_supports("avx512bw")) { kp16m_run_avx512(r0, l0, dr, dl, n, u, z, np, p); return; }
    if (__builtin_cpu_supports("avx2")) { kp16m_run_avx2(r0, l0, dr, dl, n, u, z, np, p); return; }
    if (__builtin_cpu_supports("ssse3")) { kp16m_run_ssse3(r0, l0, dr, dl, n, u, z, np, p); return; }
#endif
    _Alignas(64) int16_t x[KP16M_G], y[KP16M_G];
    for (int i0 = 0; i0 < n; i0 += KP16M_G) {
        const int cnt = (n - i0 < KP16M_G) ? n - i0 : KP16M_G, lleno = (cnt + 7) & ~7;
        for (int j = 0; j < lleno; j++) {
            const int s = i0 + (j < cnt ? j : 0);
            x[j] = (int16_t)kp16_canon(l0[s], p); y[j] = (int16_t)kp16_canon(r0[s] - z.r0, p);
        }
        kp16m_bloque(x, y, lleno, u, np, p);
        for (int j = 0; j < cnt; j++) { dr[i0 + j] = kp16_canon(y[j], p); dl[i0 + j] = kp16_canon(x[j] + z.l, p); }
    }
}

/* KP_GPU (kripta_ps_gpu_metal.inc): una cadena perezosa de un lote grande, en la GPU. false: no se pudo (el lote se
 * deja). */
struct kp_gpu_lote;
static bool kp_gpu_cadena(struct kp_gpu_lote *G, const e1_paso *ps, int np, const kp_canon_mapa *mapa, const int32_t *r0,
                          const int32_t *l0, int32_t *dr, int32_t *dl, int n);
static bool kp_gpu_anillo(struct kp_gpu_lote *G, const kz_tramo *t, int32_t *I, int L, int n);

/* gpu: NULL en la CPU; si no, las cadenas perezosas van a la GPU y false dice que el lote no se terminó. */
static bool e1_run(const e1_prog *P, int32_t *I, double *F, int n, int L, struct kp_gpu_lote *gpu) {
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
            case E1K_CHAINL:
                if (gpu) {
                    if (!kp_gpu_cadena(gpu, P->pasos + q->k, q->k2, q->pad == KP_CANON_PAD ? P->mapas + q->m : NULL, ai, ci, di,
                                       I + (size_t)q->b * L, n)) return false;
                    break;
                }
                if (q->pad == KP_CANON_PAD) {
                    kp_canon_run(ai, ci, di, I + (size_t)q->b * L, n, P->canon + q->k, P->mapas + q->m, q->k2, (int32_t)P->pasos[q->k].D);
                    break;
                }
                if (q->pad == KP16M_PAD) {
                    kp16m_despl des = {(uint16_t)q->m, (uint16_t)(q->m >> 16)};
                    kp16m_run(ai, ci, di, I + (size_t)q->b * L, n, P->kp16m + q->k, des, q->k2, (int32_t)P->pasos[q->k].D);
                    break;
                }
                if (q->pad) {
                    kp16_run(ai, ci, di, I + (size_t)q->b * L, n, P->pasos + q->k, q->k2, P->kp16c + q->k, q->m, q->pad);
                    break;
                }
                kp_cadena_run(ai, ci, di, I + (size_t)q->b * L, n, P->pasos + q->k, q->k2);
                break;
            case E1K_ANILLO:
                if (gpu && P->anillo[q->k].cadena) { if (!kp_gpu_anillo(gpu, P->anillo + q->k, I, L, n)) return false; }
                else kz_run(P->anillo + q->k, I, L, n);
                break;
            case E1K_LMOD_SC: LOOP { uint32_t y = U(ai[i]); uint32_t t = y * y + U(ci[i]) + k2; di[i] = (int32_t)(t - MAGQ(t) * D); } break;
            case E1K_LDIV_K: LOOP { uint32_t t = U(ai[i]) + k2; di[i] = (int32_t)((MAGQ(t) ^ sk) - sk); } break;
            case E1K_LDIV_M: LOOP { uint32_t t = U(ai[i]) * U(bi[i]) + k2; di[i] = (int32_t)((MAGQ(t) ^ sk) - sk); } break;
            case E1K_LDIV_MC: LOOP { uint32_t t = U(ai[i]) * U(bi[i]) + U(ci[i]) + k2; di[i] = (int32_t)((MAGQ(t) ^ sk) - sk); } break;
            case E1K_LDIV_C: LOOP { uint32_t t = U(ai[i]) + U(ci[i]) + k2; di[i] = (int32_t)((MAGQ(t) ^ sk) - sk); } break;
            case E1K_ADD_F: LOOP df[i] = af[i] + bf[i]; break;
            case E1K_SUB_F: LOOP df[i] = af[i] - bf[i]; break;
            case E1K_MUL_F: LOOP df[i] = af[i] * bf[i]; break;
            case E1K_DIV_F: LOOP df[i] = ps_div(af[i], bf[i]); break;
            case E1K_NEG_F: LOOP df[i] = -af[i]; break;
            case E1K_ABS_F: LOOP df[i] = fabs(af[i]); break;
            case E1K_FLOOR_F: LOOP df[i] = floor(af[i]); break;
            case E1K_CEIL_F: LOOP df[i] = ceil(af[i]); break;
            case E1K_TRUNC_F: LOOP df[i] = trunc(af[i]); break;
            case E1K_ROUND_F: LOOP df[i] = ps_round_val(af[i]); break;
            case E1K_CVI_F: {
                LOOP df[i] = (double)(int64_t)af[i];
                /* signo del cero: con -ffast-math el compilador puede convertir con trunc (que da -0) o no según la
                 * copia; los ceros se rehacen con el intérprete */
                LOOP if (df[i] == 0.0) { uint8_t f1 = 0; df[i] = e1_fold(PS_OP_CVI, af + i, &f1, 1, NULL); }
                break;
            }
            case E1K_EQ_F: LOOP di[i] = af[i] == bf[i]; break;
            case E1K_NE_F: LOOP di[i] = af[i] != bf[i]; break;
            case E1K_LT_F: LOOP di[i] = af[i] < bf[i]; break;
            case E1K_LE_F: LOOP di[i] = af[i] <= bf[i]; break;
            case E1K_GT_F: LOOP di[i] = af[i] > bf[i]; break;
            case E1K_GE_F: LOOP di[i] = af[i] >= bf[i]; break;
            case E1K_SIN_F: case E1K_COS_F: {
                /* sin y cos de libm son funciones: un argumento con los mismos bits que uno de los dos últimos de
                 * este carril da el mismo resultado sin volver a calcularlo */
                double *E1_R a0 = F + (size_t)(P->memo_reg + (q->op == E1K_COS_F ? 4 : 0)) * L;
                double *E1_R r0 = a0 + L, *E1_R a1 = a0 + 2 * (size_t)L, *E1_R r1 = a0 + 3 * (size_t)L;
                const bool cs = q->op == E1K_COS_F;
                LOOP {
                    uint64_t x, y0, y1;
                    memcpy(&x, af + i, 8);
                    memcpy(&y0, a0 + i, 8);
                    if (x == y0) { df[i] = r0[i]; continue; }
                    memcpy(&y1, a1 + i, 8);
                    double r = (x == y1) ? r1[i] : cs ? cos(af[i] * BP_PS_DEG_TO_RAD) : sin(af[i] * BP_PS_DEG_TO_RAD);
                    a1[i] = a0[i]; r1[i] = r0[i];
                    a0[i] = af[i]; r0[i] = r;
                    df[i] = r;
                }
                break;
            }
            case E1K_NZ_F: LOOP di[i] = !(af[i] == 0.0); break;
            case E1K_SEL_I: LOOP di[i] = ci[i] ? ai[i] : bi[i]; break;
            case E1K_SEL_F: LOOP df[i] = ci[i] ? af[i] : bf[i]; break;
            case E1K_SKIP: {
                int32_t hay = 0, falta = 0;
                LOOP { hay |= ai[i]; falta |= (ai[i] == 0); }
                if (k ? hay == 0 : falta == 0) q = P->code + q->k2;
                break;
            }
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
    return true;
}

typedef struct e1_ws {
    int32_t *I;
    double *F;
    uint8_t *malo;              /* puntos que hace el intérprete (entrada NaN o -0) */
    int lanes;
    struct kp_gpu_lote *gpu;    /* NULL: todo en la CPU */
} e1_ws;

static void e1_ws_free(e1_ws *w) { free(w->I); free(w->F); free(w->malo); w->I = NULL; w->F = NULL; w->malo = NULL; }

/* Espacio para lotes de L puntos (L múltiplo de E1_CB; en la CPU, P->lanes). */
static bool e1_ws_init_n(e1_ws *w, const e1_prog *P, int L) {
    w->lanes = L;
    w->gpu = NULL;
    w->I = (int32_t *)malloc((size_t)(P->n_ri > 0 ? P->n_ri : 1) * L * sizeof(int32_t));
    w->F = (double *)malloc((size_t)(P->n_rf > 0 ? P->n_rf : 1) * L * sizeof(double));
    w->malo = (uint8_t *)malloc((size_t)L);
    if (!w->I || !w->F || !w->malo) { e1_ws_free(w); return false; }
    for (int c = 0; c < P->n_kf; c++) {
        const e1_kfill *f = &P->kf[c];
        if (f->f64) { double *d = w->F + (size_t)f->reg * L; for (int i = 0; i < L; i++) d[i] = f->v; }
        else { int32_t *d = w->I + (size_t)f->reg * L; int32_t v = (int32_t)f->v; for (int i = 0; i < L; i++) d[i] = v; }
    }
    /* memoria de sin y cos: argumento +0 con su resultado */
    for (int t = 0; P->memo_reg >= 0 && t < 2; t++) {
        double *m = w->F + (size_t)(P->memo_reg + 4 * t) * L;
        double r = t ? cos(0.0 * BP_PS_DEG_TO_RAD) : sin(0.0 * BP_PS_DEG_TO_RAD);
        for (int i = 0; i < 4 * L; i++) m[i] = (i / L) & 1 ? r : 0.0;
    }
    return true;
}

static bool e1_ws_init(e1_ws *w, const e1_prog *P) { return e1_ws_init_n(w, P, P->lanes); }

/* n puntos (u[i], v[i]) de una función tipo 4 E1; out[i * n_out + k] (como f1_eval_batch). false solo con
 * w->gpu, si la GPU no terminó o si algún punto va por el intérprete, que es trabajo de la CPU (out queda a medias). */
static bool e1_eval_batch(const bp_ps_func *fn, int n, const double *uin, const double *vin,
                          double *out, int n_out, e1_ws *w) {
    const e1_prog *P = fn->u.t4.prog->e1;
    int m = fn->n_in, no = fn->n_out;
    int L = w->lanes;
    uint8_t *malo = w->malo;
    bool hay_malo = false;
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
                    /* NaN o -0: los intervalos no los suponen; ese punto lo hace el intérprete */
                    if (i < cn) malo[i] = 1, hay_malo = true;
                    v = (d0 <= d1) ? d0 : d1;
                }
                if (dst) dst[i] = v;
            }
        }
        if (w->gpu && hay_malo) return false;
        if (!e1_run(P, w->I, w->F, np, L, w->gpu)) return false;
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
    return true;
}

/* ---------------------------------------------------------------- compilación */

static e1_prog *e1_from_ast(const ps_ast_node *root, const bp_ps_func *fn) {
    if (!fn || fn->n_in < 0 || fn->n_in > 16 || fn->n_out < 1 || fn->n_out > 16 || !fn->domain) return NULL;
    e1_build B;
    memset(&B, 0, sizeof(B));
    e1_ent stk[BP_PS_STACK_MAX];
    int sp = 0;
    e1_prog *P = NULL;
    if (e1_symexec(&B, root->u.items, root->len, fn->n_in, stk, &sp)) {
        P = e1_lower(&B, stk, sp, fn->n_in, fn->n_out, fn->domain);
    }
    free(B.nd);
    free(B.kh);
    free(B.rg);
    return P;
}

/* Con if/ifelse, E1 hace todos los bloques en cada punto; F1 y los bloques repetidos de bp_ps.c hacen los tramos
 * periódicos con salto de Brent, pero los bloques fuera de tramo van punto a punto por el intérprete. E1 compensa si no
 * hay bloques o si más de 1 de cada 50 queda fuera. */
static bool e1_cf_compensa(const bp_ps_prog *prog) {
    long plano = 0, total = 0;
    if (prog->f1_mode) {
        plano = prog->f1_plano;
        total = prog->f1_bloques;
    } else {
        for (int i = 0; i < prog->code_len; i++) {
            const bc_insn *c = &prog->code[i];
            if (c->kind == BC_REPEAT_IF) {
                /* el código plano que sigue a los bloques repetidos es solo para cuando no se pueden usar */
                const repeat_if_info *ri = &prog->repeats[c->u.repeat_idx];
                total += (long)ri->repeat_count;
                i = ri->fin - 1;
            } else {
                plano += c->kind == BC_JZ;
            }
        }
        total += plano;
    }
    return total == 0 || plano * 50 > total;
}

/* KP16: clase QoS «interactiva» (macOS) para el hilo que compila una función grande y para los que hacen
 * trozos, una vez por hilo. Sin ella el planificador da a estos hilos menos núcleos rápidos. Solo cambia dónde corren
 * los hilos, no qué calculan. */
#if defined(__APPLE__)
#include <pthread/qos.h>
static void kp16_qos_alta(void) {
    static _Thread_local int hecho;
    if (!hecho) { pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0); hecho = 1; }
}
#else
static void kp16_qos_alta(void) {}
#endif

#define KP16_GRANDE (256u * 1024u)   /* bytes de programa desde los que se compila con QoS alta */

/* Un programa sin procedimientos ni if: f1_compile no tendría nada que hacer y compile_proc_items solo copiaría los items.
 * Esa copia (el código de K0) va en otro hilo mientras este hace E1, que solo lee el mismo árbol. */
typedef struct e1_recto { bp_ps_prog *prog; const ps_ast_node *root; bool ok; } e1_recto;
static void *e1_recto_copia(void *arg) {
    e1_recto *r = (e1_recto *)arg;
    kp16_qos_alta();
    f1_reserve_code(r->prog, r->root->u.items, r->root->len, 16);
    r->ok = true;
    for (int i = 0; r->ok && i < r->root->len; i++) r->ok = emit_straight_item(r->prog, &r->root->u.items[i]);
    return NULL;
}

static void kp_gpu_prepara(void);
#define KP_GPU_MODS 8192    /* mod y and del programa para preparar la GPU al compilarlo: con 2^20 puntos, KP_GPU_MIN_TRABAJO */

/* Compila el programa para F1 (o, si no hay tramos, para el intérprete) y, si compensa, también para E1, con un solo
 * análisis sintáctico. directo: 0, o los hilos de un sombreado tipo 1 que va a usar el programa. Entonces es para
 * KP3_DIRECTO y puede salir sin código plano (prog->f1_sin_plano). */
static bp_ps_prog *e1_ps_compile_bytes(const uint8_t *src, size_t len, const bp_ps_func *fn, int directo) {
    if (directo) {
        if (len >= KP16_GRANDE) kp16_qos_alta();
        bp_ps_prog *p = kp3_compilar_texto(src, len);
        if (p && !e1_cf_compensa(p)) return p;
        ps_prog_free(p);
    }
    ps_ast_node root;
    ps_ast_arena arena = {0};
    ps_ast_scratch scr = {0};
    if (!ps_parse_program(src, len, &root, &arena, &scr)) {
        free(scr.items);
        ps_ast_arena_free(&arena);
        return NULL;
    }
    free(scr.items);
    if (len >= KP16_GRANDE) {
        kp16_qos_alta();
        int mods = 0;
        bool recto = directo > 1;
        for (int i = 0; recto && i < root.len; i++) {
            recto = is_straight_line_item(&root.u.items[i]);
            mods += root.u.items[i].kind == PS_AST_OP && (root.u.items[i].u.op == PS_OP_MOD || root.u.items[i].u.op == PS_OP_AND);
        }
        e1_recto r = {recto ? (bp_ps_prog *)calloc(1, sizeof(bp_ps_prog)) : NULL, &root, false};
        if (r.prog) {
            if (mods >= KP_GPU_MODS) kp_gpu_prepara();
            pthread_t h;
            const bool hilo = pthread_create(&h, NULL, e1_recto_copia, &r) == 0;
            if (!hilo) e1_recto_copia(&r);
            r.prog->e1 = e1_from_ast(&root, fn);
            if (hilo) pthread_join(h, NULL);
            ps_ast_arena_free(&arena);
            if (!r.ok) { ps_prog_free(r.prog); return NULL; }
            return r.prog;
        }
    }
    bp_ps_prog *prog = f1_compile(&root);
    if (!prog) {
        prog = (bp_ps_prog *)calloc(1, sizeof(bp_ps_prog));
        if (prog) f1_reserve_code(prog, root.u.items, root.len, 16);
        if (prog && !compile_proc_items(prog, root.u.items, root.len, 0)) {
            ps_prog_free(prog);
            prog = NULL;
        }
    }
    e1_prog *e1 = (prog && e1_cf_compensa(prog)) ? e1_from_ast(&root, fn) : NULL;
    ps_ast_arena_free(&arena);
    if (!prog) return NULL;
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
        /* Nada dibujado todavía: lo hacen render_sh1_rows_f1 o render_sh1_rows. */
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
                pts[n] = (f1_pt){py * w + px + l, m4[l]};
                pu[n] = uv4[0][l];
                pv[n] = uv4[1][l];
                n++;
            }
        }
        for (; px < w; px++) f1_sh1_push(ctx, py, px, clip_y_ok, pts, pu, pv, &n);
    }
    if (ctx->n_funcs == 1) {
        e1_eval_batch(ctx->funcs[0], n, pu, pv, ev, 4, &ws[0]);
    } else {
        for (int c = 0; c < ctx->n_funcs; c++) {
            e1_eval_batch(ctx->funcs[c], n, pu, pv, tmp, 1, &ws[c]);
            for (int i = 0; i < n; i++) ev[(size_t)i * 4 + c] = tmp[i];
        }
        for (int i = 0; i < n; i++) for (int c = ctx->n_funcs; c < 4; c++) ev[(size_t)i * 4 + c] = 0.0;
    }
    for (int i = 0; i < n; i++) {
        float sr, sg, sb;
        double lc[4] = {ev[(size_t)i * 4 + 0], ev[(size_t)i * 4 + 1], ev[(size_t)i * 4 + 2], ev[(size_t)i * 4 + 3]};
        if (ctx->n_funcs == 1) for (int c = n_comp; c < 4; c++) lc[c] = 0.0;
        sh_comp_to_rgb(ctx->cs_kind, lc, n_comp, &sr, &sg, &sb);
        sh_write_pixel(surf, pts[i].idx, sr, sg, sb, pts[i].mask, fast_opaque, ctx->alpha, ctx->bm);
    }
    }
    free(pts); free(pu); free(ev); free(tmp);
    for (int c = 0; c < 4; c++) e1_ws_free(&ws[c]);
    return true;
}

/* ---------------------------------------------------------------- KP_TROZOS (Kripta Studios, 2026-12-19)
 * Reparto del sombreado tipo 1 con E1 en trozos de KP_TROZO_PX píxeles con bp_p_repartir: son más pequeños que un par
 * de filas y el último trozo de un núcleo lento deja menos cola. Los trozos siguen la imagen como una tira, cruzando
 * filas (kp_sh1_trozo16); si la superficie mide menos de 4 píxeles de ancho, van fila a fila (kp_sh1_trozo). Cada píxel
 * se calcula igual que en render_sh1_rows_e1: los grupos de 4 empiezan con la fila y la cola (w no múltiplo de 4) va
 * por f1_sh1_push. La memoria de trabajo (lote E1 y búferes) sale de un fondo de KP_RANURAS ranuras, tomadas y
 * devueltas con CAS, para no pedir memoria por trozo. */
#if defined(__x86_64__)
#define KP_TROZO_OBJ 384    /* el lote entero de kp16m_run: con registros anchos pesa el salto de cada dos rondas */
#else
#define KP_TROZO_OBJ 200
#endif
#define KP_TROZO_PX (KP_GL * ((KP_TROZO_OBJ + KP_GL / 2) / KP_GL))  /* bloques enteros: el múltiplo más cercano */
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

/* Puntos como máximo de nt trozos seguidos (kp_sh1_trozo16): KP_TROZO_PX por trozo y hasta 3 píxeles de cola por
 * cada fila que toquen. */
static size_t kp_trozos_cap(const sh_type1_ctx *ctx, size_t nt) {
    int gpf = ctx->surf->w / 4;
    if (gpf < 1) gpf = 1;
    return nt * KP_TROZO_PX + 3 * (nt * KP_TROZO_PX / 4 / (size_t)gpf + 2);
}

/* Memoria para cap puntos; el lote E1 de cada función es de lanes puntos (0: el de su programa). */
static bool kp_ranura_reserva(kp_sh1_ranura *s, const sh_type1_ctx *ctx, size_t cap, int lanes) {
    s->pts = (f1_pt *)malloc(cap * sizeof(f1_pt));
    s->pu = (double *)malloc(cap * 2 * sizeof(double));
    s->ev = (double *)malloc(cap * 4 * sizeof(double));
    s->tmp = (double *)malloc(cap * sizeof(double));
    bool ok = s->pts && s->pu && s->ev && s->tmp;
    for (int c = 0; ok && c < ctx->n_funcs; c++) {
        const e1_prog *P = ctx->funcs[c]->u.t4.prog->e1;
        ok = e1_ws_init_n(&s->ws[c], P, lanes ? lanes : P->lanes);
    }
    if (!ok) { kp_ranura_libera(s); return false; }
    s->pv = s->pu + cap;
    return true;
}

static bool kp_ranura_prepara(kp_sh1_ranura *s, const sh_type1_ctx *ctx) {
    if (s->lista) return s->lista > 0;
    s->lista = kp_ranura_reserva(s, ctx, kp_trozos_cap(ctx, 1), 0) ? 1 : -1;
    return s->lista > 0;
}

/* Junta en el lote de la ranura (a partir de *pn) los puntos de la fila py, píxeles [x0, x1), como
 * render_sh1_rows_e1. x0 es múltiplo de 4; x1, múltiplo de 4 o igual a w. */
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
            pts[n] = (f1_pt){py * w + px + l, m4[l]};
            pu[n] = uv4[0][l];
            pv[n] = uv4[1][l];
            n++;
        }
    }
    if (x1 == w) for (; px < w; px++) f1_sh1_push(ctx, py, px, clip_y_ok, pts, pu, pv, &n);
    *pn = n;
}

/* Evalúa con E1 los n puntos juntados en la ranura: ev[i] es el del punto i. false solo si la GPU no terminó. */
static bool kp_sh1_calcula(const sh_type1_ctx *ctx, kp_sh1_ranura *s, int n) {
    double *pu = s->pu, *pv = s->pv, *ev = s->ev, *tmp = s->tmp;
    if (ctx->n_funcs == 1) return e1_eval_batch(ctx->funcs[0], n, pu, pv, ev, 4, &s->ws[0]);
    for (int c = 0; c < ctx->n_funcs; c++) {
        if (!e1_eval_batch(ctx->funcs[c], n, pu, pv, tmp, 1, &s->ws[c])) return false;
        for (int i = 0; i < n; i++) ev[(size_t)i * 4 + c] = tmp[i];
    }
    for (int i = 0; i < n; i++) for (int c = ctx->n_funcs; c < 4; c++) ev[(size_t)i * 4 + c] = 0.0;
    return true;
}

/* Escribe los píxeles de los puntos [i0, i1) de la ranura. */
static void kp_sh1_escribe(const sh_type1_ctx *ctx, const kp_sh1_ranura *s, int i0, int i1) {
    bp_surface *surf = ctx->surf;
    bool fast_opaque = (ctx->alpha == 1.0f && ctx->bm == BP_BM_NORMAL);
    int n_comp = (int)ctx->cs_kind;
    const f1_pt *pts = s->pts;
    const double *ev = s->ev;
    for (int i = i0; i < i1; i++) {
        float sr, sg, sb;
        double lc[4] = {ev[(size_t)i * 4 + 0], ev[(size_t)i * 4 + 1], ev[(size_t)i * 4 + 2], ev[(size_t)i * 4 + 3]};
        if (ctx->n_funcs == 1) for (int c = n_comp; c < 4; c++) lc[c] = 0.0;
        sh_comp_to_rgb(ctx->cs_kind, lc, n_comp, &sr, &sg, &sb);
        sh_write_pixel(surf, pts[i].idx, sr, sg, sb, pts[i].mask, fast_opaque, ctx->alpha, ctx->bm);
    }
}

/* Evalúa con E1 los n puntos juntados en la ranura y escribe sus píxeles. */
static void kp_sh1_evalua(const sh_type1_ctx *ctx, kp_sh1_ranura *s, int n) {
    kp_sh1_calcula(ctx, s, n);
    kp_sh1_escribe(ctx, s, 0, n);
}

static void kp_sh1_seg(const sh_type1_ctx *ctx, kp_sh1_ranura *s, int py, int x0, int x1) {
    int n = 0;
    kp_sh1_junta(ctx, s, py, x0, x1, &n);
    kp_sh1_evalua(ctx, s, n);
}

/* Trozo k de una superficie de menos de 4 píxeles de ancho (w <= KP_TROZO_PX: una fila). */
static void kp_sh1_trozo(void *arg, int k) {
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
        /* sin memoria: el mismo segmento, píxel a píxel por la ruta escalar */
        bool fast_opaque = (ctx->alpha == 1.0f && ctx->bm == BP_BM_NORMAL);
        bool clip_y_ok = (!ctx->clip_mask || py < ctx->clip_h);
        for (int px = x0; px < x1; px++) render_sh1_scalar_pixel(ctx, py, px, clip_y_ok, fast_opaque, (int)ctx->cs_kind);
    }
    __atomic_store_n(&J->ocupada[i], 0, __ATOMIC_RELEASE);
}

/* KP16: trozos lineales. La imagen se recorre como una sola tira de grupos de 4 píxeles (gpf = w/4 por fila; la
 * cola de la fila, w % 4, va con su último grupo, como en render_sh1_rows_e1) y cada trozo son KP_TROZO_PX/4
 * grupos seguidos, aunque crucen de fila: el lote E1 llena bloques enteros del núcleo y no queda un bloque a
 * medias al final de cada fila. El resultado no depende de con qué otros píxeles comparte lote: E1 evalúa cada punto
 * por separado.
 * Trozo k: con s, junta sus puntos en la ranura (a partir de *pn); sin s, lo dibuja píxel a píxel por la ruta
 * escalar. */
static void kp_sh1_trozo16_junta(const sh_type1_ctx *ctx, kp_sh1_ranura *s, int k, int *pn) {
    const int w = ctx->surf->w, gpf = w / 4;
    const long long tot = (long long)gpf * ctx->surf->h, U = KP_TROZO_PX / 4;
    long long u0 = (long long)k * U, u1 = u0 + U;
    if (u1 > tot) u1 = tot;
    bool fast_opaque = (ctx->alpha == 1.0f && ctx->bm == BP_BM_NORMAL);
    for (long long u = u0; u < u1;) {
        int py = (int)(u / gpf), g0 = (int)(u % gpf);
        int g1 = (u1 - u < gpf - g0) ? g0 + (int)(u1 - u) : gpf;
        int x0 = 4 * g0, x1 = (g1 == gpf) ? w : 4 * g1;
        if (s) kp_sh1_junta(ctx, s, py, x0, x1, pn);
        else {
            bool clip_y_ok = (!ctx->clip_mask || py < ctx->clip_h);
            for (int px = x0; px < x1; px++) render_sh1_scalar_pixel(ctx, py, px, clip_y_ok, fast_opaque, (int)ctx->cs_kind);
        }
        u += g1 - g0;
    }
}

static void kp_sh1_trozo16(void *arg, int k) {
    kp16_qos_alta();
    kp_sh1_job *J = (kp_sh1_job *)arg;
    const sh_type1_ctx *ctx = J->ctx;
    int i = 0;
    for (;; i = (i + 1) % KP_RANURAS) {
        int libre = 0;
        if (__atomic_compare_exchange_n(&J->ocupada[i], &libre, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
    }
    kp_sh1_ranura *s = &J->r[i];
    bool ok = kp_ranura_prepara(s, ctx);
    int n = 0;
    kp_sh1_trozo16_junta(ctx, ok ? s : NULL, k, &n);
    if (ok) kp_sh1_evalua(ctx, s, n);
    __atomic_store_n(&J->ocupada[i], 0, __ATOMIC_RELEASE);
}

#include "kripta_ps_gpu_metal.inc"

/* Sustituye a bp_p_repartir(of1_sh1_trozo, ...) cuando ctx->e1. */
static void kp_sh1_repartir(const sh_type1_ctx *ctx, int nt) {
    kp_sh1_job *J = (kp_sh1_job *)calloc(1, sizeof(kp_sh1_job));
    int w = ctx->surf->w, h = ctx->surf->h;
    if (!J) {
        bp_p_repartir(of1_sh1_trozo, (void *)ctx, (h + 1) / 2, nt);
        return;
    }
    J->ctx = ctx;
    if (w >= 4) {
        long long tot = (long long)(w / 4) * h, U = KP_TROZO_PX / 4;
        int m = (int)((tot + U - 1) / U);
        kp_gpu_trabajo *T = kp_gpu_empieza(J, m, nt);
        if (T) {
            bp_p_repartir(kp_sh1_trozo16_gpu, T, m, nt);
            kp_gpu_termina(T);
        } else {
            bp_p_repartir(kp_sh1_trozo16, J, m, nt);
        }
    } else {
        J->por_fila = (w + KP_TROZO_PX - 1) / KP_TROZO_PX;
        bp_p_repartir(kp_sh1_trozo, J, J->por_fila * h, nt);
    }
    for (int i = 0; i < KP_RANURAS; i++) kp_ranura_libera(&J->r[i]);
    free(J);
}
