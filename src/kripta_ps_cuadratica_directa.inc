/* SPDX-License-Identifier: AGPL-3.0-only */
/* KP3_DIRECTO (Kripta Studios, 2026-12-22): sombreados tipo 1 cuya función es un paso cuadrático repetido (KP2_FIRM)
 * del que solo se pinta la cuenta de vueltas. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). En lugar de llevar la
 * pila de cada punto por el intérprete, el tramo y otra vez el intérprete:
 *  1. el código anterior al primer tramo solo apila números y mueve la pila, así que se sabe qué hueco es cada entrada;
 *  2. si el paso es z² + c, los puntos del interior cuya órbita sale de (0, 0) se deciden con una cuenta cerrada
 *     (kp3_dentro); con abs o con otro coeficiente, los que caen en un punto fijo, con kp3_fijo_v;
 *  3. los demás dan vueltas en vectores (kp3_tandas); entre tanda y tanda salen los que escapan y los que cierra un
 *     certificado (kp2_certificado, kp3_revisar). Los que pasan de KP3_CORTE se juntan de toda la página en una segunda
 *     pasada, y lo que quede lo da kp2_correr. Antes de esa pasada, con abs o con otro coeficiente, se buscan regiones
 *     que el paso lleva dentro de sí mismas para bloques enteros de píxeles (kp3_encierra);
 *  4. el color sale de una tabla por cuenta de vueltas; cada casilla la rellena el intérprete la primera vez.
 * Las cuentas son las del intérprete: mismas operaciones IEEE en 3, y en 2 y en los certificados solo se deduce que el paso
 * se cumple siempre. El color también, salvo donde la cuenta depende del redondeo de la entrada (kp3_horizonte).
 *
 * Interior. Con s = 1 si Y ← V + (Y² − X²) y s = −1 si Y ← V + (X² − Y²), y con k = 2s, z = s·Y + iX sigue z² + c con
 * c = s·V + iU (con k = −2s sería conj(z)² + c, y esto no vale). Sea α un punto fijo con multiplicador λ = 2α,
 * l = |λ| < 1, B su cuenca inmediata y φ el isomorfismo conforme del disco unidad en B con φ(0) = α.
 *  - En esa coordenada el paso es un producto de Blaschke de grado 2 con b(0) = 0 y |b'(0)| = l, luego
 *    |b(w)| <= ρ' = ρ(ρ + l)/(1 + lρ) < ρ si |w| <= ρ < 1, y su punto crítico (z = 0) está en |w| = l/(1 + √(1 − l²)).
 *    Con ese ρ, T = φ(|w| <= ρ) contiene a z = 0 y el paso exacto la lleva dentro de φ(|w| <= ρ').
 *  - Por Koebe, todo punto a menos de H = ¼·R·((1 − ρ')/(1 + ρ'))²·(ρ − ρ')/(1 − ρρ') de φ(|w| <= ρ') está en T, con
 *    R <= |φ'(0)|; vale R = 1 − l, porque el disco D(α, 1 − l) está en B.
 *  - Si el error de redondeo de una vuelta es menor que H, la órbita en coma flotante que sale de z = 0 no deja T, que
 *    está en el conjunto de Julia lleno: |z| <= (1 + √(1 + 4|c|))/2 <= 3/2, y |z|² < rad en todas las vueltas.
 *  - Con periodo 2 (|c + 1| < 1/4, λ = 4(c + 1)) lo mismo para dos vueltas en la componente que contiene a z = 0, con
 *    R = (1 − l)/4, |z| <= (1 + √6)/2 también en la vuelta intermedia y un error de dos vueltas <= 4,46 veces el de una.
 *    Vale ese R: con d = c + 1, los centros son p = (−1 + √(1 − 4d))/2 y q = −1 − p, |p| <= (1 − √(1 − l))/2 y
 *    |q| <= 1 + |p|. Si |z − p| <= t < (1 − l)/4, u = 2|p| + t < 1 y |g²(z) − p| <= t·u·(2|q| + t·u) <= t·(l + t·(2|q| + u²))
 *    < t, porque 2|q| + u² <= 4. Que 0 está del lado de p se ve en d = 0 y no cambia en el disco |d| < 1/4: en él, el
 *    lado al que va la órbita de 0 es localmente constante.
 *  - Con el error de KP2_ERR(3), H lo supera 8 veces si l <= 1 − 2^-13 (periodo 1) y 3,5 veces si l <= 1 − 2^-12
 *    (periodo 2); H va como (1 − l)³ (con el ρ del l mayor), así que basta con ese extremo.
 * El redondeo de la propia prueba (kp3_dentro) mueve l menos de 1e-8: con el 1 % que dejan KP3_L1 y KP3_L2 sobra. */

#include "kripta_ps_cuadratica_region.inc"

#define KP3_TRAMOS 4
#define KP3_LOTE KP2_N
#define KP3_VUELTAS 32          /* vueltas en vectores antes de nada; luego, tandas de 1, 2, 4... veces más */
#define KP3_TANDAS 16384        /* hasta aquí, por tandas; el resto lo da kp2_correr */
#define KP3_REVISA 128          /* a esta vuelta, y al llegar a la trampa, se vuelve a mirar si la trampa se decide */
#define KP3_CORTE 256           /* los que llegan a esta vuelta esperan a la segunda pasada */
#define KP3_JUNTOS 64           /* puntos por tarea de la segunda pasada, como poco */
#define KP3_BLOQUE 64           /* lado en píxeles de los bloques de kp3_por_bloques, como mucho */
#define KP3_APLAZADOS (1 << 20) /* tope de puntos en espera (48 MB) */
#define KP3_APLAZADO UINT32_MAX /* en lugar de la cuenta */
#define KP3_DUDA 48             /* desde esta cuenta se comprueba si la cuenta depende del redondeo */
#define KP3_DUDA_TOPE 10000     /* y hasta esta: más allá quedan pocos puntos */
#define KP3_CERCA 3             /* si las dos cuentas se llevan esto o menos, vale la primera */
#define KP3_CUANTILES 16        /* cuentas con las que se resume la distribución de un punto dudoso */
#define KP3_LOTES 64            /* como los hilos de bp_render_shading_type1 */
#define KP3_REPASO_MAX (1 << 19) /* puntos del repaso, como mucho: 24 MB, y otros tantos al juntarlos */
#define KP3_COLORES 65536       /* cuentas con casilla en la tabla de colores */
#define KP3_L1 ((1.0 - 0x1.03p-13) * (1.0 - 0x1.03p-13))    /* |λ|² máximo con periodo 1 */
#define KP3_L2 ((1.0 - 0x1.03p-12) * (1.0 - 0x1.03p-12))    /* y con periodo 2 */

typedef struct kp3_color {
    float r, g, b;
    int estado;                 /* 0 vacía, 2 la rellena otro hilo, 1 lista */
} kp3_color;

typedef struct kp3_lote {
    kp2_ctx c[KP3_TRAMOS];
    int n;
    f1_pt pt[KP3_LOTE];
    double u[2][KP3_LOTE];
    double v[6][KP3_LOTE];      /* X, Y, CU, CV de los que siguen; X e Y al salir de un tramo */
    uint64_t adv[KP3_LOTE];
    uint32_t cuenta[KP3_LOTE];
    int lista[KP3_LOTE];
    int32_t sigue[KP3_LOTE];
    uint8_t si[KP3_LOTE];
    kp3_region region;
    int duda[KP3_LOTE];         /* puntos por comprobar, y la cuenta que tienen */
    uint32_t primera[KP3_LOTE];
    double reg[64 * F1_L];      /* registros del intérprete de F1 (kp2_plan no admite más de 64) */
} kp3_lote;

/* Puntos de un lote que siguen dando vueltas; detrás van X, Y, CU, CV y los f1_pt de los n. */
typedef struct kp3_resto {
    struct kp3_resto *sig;
    uint64_t hechas;
    int n;
} kp3_resto;

typedef struct kp3_plan {
    const sh_type1_ctx *sh;
    const bp_ps_func *fn;
    const bp_ps_prog *prog;
    int nt;                     /* tramos seguidos con el mismo paso */
    kp2_ctx c[KP3_TRAMOS];
    int fin;                    /* pc tras el último */
    int sp;                     /* huecos en la pila al empezar */
    int de[BP_PS_STACK_MAX];    /* por hueco: 0 o 1, la entrada que lleva; -1, el valor de val */
    double val[BP_PS_STACK_MAX];
    double x0, y0;              /* X e Y al empezar */
    double cnt0;                /* contador al empezar */
    uint64_t total;             /* vueltas de todos los tramos */
    uint64_t antes;             /* las de todos menos el último */
    const kp2_plan *trampa;     /* la del último tramo, o NULL */
    uint32_t duda;              /* se comprueban las cuentas de KP3_DUDA hasta esta (kp3_horizonte); 0, ninguna */
    bool cerrado;               /* salen de (0, 0) y z sigue z² + c: valen kp3_dentro y kp3_decidir */
    double s;
    kp3_color *col;             /* total + 1 casillas, o NULL */
    int aplazados;              /* puntos para la segunda pasada */
    kp3_resto *resto;           /* lo aplazado por la primera */
    kp3_lote *lotes[KP3_LOTES]; /* libres; uno está reservado desde el principio */
    kp3_resto **tarea;          /* segunda pasada: la tarea k son los restos encadenados en tarea[k] */
    struct kp3_dudosos *dudosos; /* para el repaso (kripta_ps_cuadratica_vecinos.inc) */
    int n_dudosos;
    uint64_t dudosas;           /* vueltas que dan entre todos en una ronda de copias, más o menos */
    uint64_t puntos;            /* los que se han pintado */
    bool sin_repaso;            /* ha faltado memoria para alguno */
} kp3_plan;

/* ---- plan ---- */

/* Pila al llegar a pc1 si hasta ahí el código solo apila números y mueve la pila: el propio intérprete dice de qué
 * entrada viene cada hueco, con dos valores que no puede confundir con los del programa. */
static bool kp3_prologo(kp3_plan *P, int pc1) {
    const bc_insn *code = P->prog->code;
    int lit = 0;
    for (int pc = 0; pc < pc1; pc++) {
        const bc_insn *in = &code[pc];
        if (in->kind == BC_PUSH_NUM) { lit++; continue; }
        if (in->kind != BC_OP) return false;
        ps_op_id op = in->u.op;
        bool vale = op == PS_OP_POP || op == PS_OP_DUP || op == PS_OP_EXCH ||
                    ((op == PS_OP_INDEX || op == PS_OP_COPY) && lit >= 1) || (op == PS_OP_ROLL && lit >= 2);
        if (!vale) return false;
        if (op == PS_OP_INDEX || op == PS_OP_COPY || op == PS_OP_ROLL)
            for (int k = 1; k <= (op == PS_OP_ROLL ? 2 : 1); k++)
                if (!(fabs(code[pc - k].u.num) <= 1e6)) return false;
        lit = 0;
    }
    static const double marca[2][2] = {{0x1.5a3c96e1b7d24p-801, 0x1.9e4b7d30c8f16p-813}, {-0x1.3b8d5f60a92c7p-777, 0x1.c71e2a94d6b38p-789}};
    double stk[2][BP_PS_STACK_MAX];
    uint8_t isb[BP_PS_STACK_MAX];
    int sp[2];
    for (int r = 0; r < 2; r++) {
        sp[r] = 2;
        memcpy(stk[r], marca[r], sizeof(marca[r]));
        isb[0] = isb[1] = 0;
        f1_exec_core(P->prog, 0, pc1, stk[r], isb, &sp[r], false);
    }
    if (sp[0] != sp[1] || sp[0] < 1 || sp[0] >= BP_PS_STACK_MAX) return false;
    P->sp = sp[0];
    for (int i = 0; i < P->sp; i++) {
        uint64_t a = kp2_bits(stk[0][i]), b = kp2_bits(stk[1][i]);
        P->de[i] = -1;
        P->val[i] = stk[0][i];
        for (int k = 0; k < 2; k++) if (a == kp2_bits(marca[0][k]) && b == kp2_bits(marca[1][k])) P->de[i] = k;
        if (P->de[i] < 0 && (a != b || !isfinite(stk[0][i]))) return false;
    }
    return true;
}

/* Hueco h (contado desde la cima) con valor fijo. */
static bool kp3_fijo(const kp3_plan *P, int h, double *v) {
    int i = P->sp - 1 - h;
    if (i < 0 || P->de[i] >= 0) return false;
    *v = P->val[i];
    return true;
}

static bool kp3_planear(kp3_plan *P) {
    const sh_type1_ctx *sh = P->sh;
    if (sh->n_funcs != 1 || !sh->f1) return false;
    const bp_ps_func *fn = P->fn = sh->funcs[0];
    const bp_ps_prog *prog = P->prog = fn->u.t4.prog;
    if (fn->n_in != 2 || fn->n_out < 1 || fn->n_out > 4 || prog->f1_n < 1) return false;
    int pc = 0;
    while (pc < prog->code_len && prog->code[pc].kind != BC_REPEAT_SEQ) pc++;
    if (pc >= prog->code_len || !kp3_prologo(P, pc)) return false;
    /* Las coordenadas de la página y el dominio de la función son finitos: ningún punto da NaN. */
    double lado = fabs(sh->inv.a) + fabs(sh->inv.b) + fabs(sh->inv.c) + fabs(sh->inv.d);
    if (!(lado * 1e6 + fabs(sh->inv.e) + fabs(sh->inv.f) < 1e300)) return false;
    double cota = 0.0;
    for (int k = 0; k < 4; k++) {
        if (!(fabs(fn->domain[k]) < 1e6)) return false;
        cota = fmax(cota, fabs(fn->domain[k]));
    }
    P->nt = 0;
    P->total = 0;
    while (pc < prog->code_len && prog->code[pc].kind == BC_REPEAT_SEQ) {
        int idx = prog->code[pc].u.repeat_idx;
        const f1_seq *s = &prog->f1_seqs[idx];
        /* Con trampa, solo en el último: el certificado de los anteriores mira la del último y ninguna otra. */
        if (P->nt == KP3_TRAMOS || P->trampa || !f1_seq_feasible(prog, idx, P->sp)) return false;
        kp2_ctx *c = &P->c[P->nt];
        memset(c, 0, sizeof(*c));
        c->s = s;
        if (!kp2_planear(s, &c->p) || c->p.cnt < 0) return false;
        const kp2_plan *p = &c->p, *q = &P->c[0].p;
        if (!kp2_mismo_paso(p, q) || p->cnt != q->cnt || p->d != q->d) return false;
        if (p->trap) P->trampa = p;
        P->total += s->reps;
        P->nt++;
        pc = s->skip;
    }
    const kp2_plan *p = &P->c[0].p;
    P->fin = pc;
    if (P->nt > 0) P->antes = P->total - P->c[P->nt - 1].s->reps;
    if (P->nt != prog->f1_n) return false;      /* después no queda ningún tramo (con f1_sin_plano no se podría interpretar) */
    if (P->total >= UINT32_MAX || !kp2_con_certificado(p)) return false;
    double x0, y0;
    if (!kp3_fijo(P, p->xs, &P->x0) || !kp3_fijo(P, p->ys, &P->y0) || !kp3_fijo(P, p->cnt, &P->cnt0)) return false;
    x0 = P->x0;
    y0 = P->y0;
    if (!(fabs(P->cnt0) < 1099511627776.0 && floor(P->cnt0) == P->cnt0) || !(fabs(x0) < 1e6 && fabs(y0) < 1e6)) return false;
    if (P->trampa) {
        /* Un punto que dejó de cumplir el paso no lo vuelve a cumplir (la trampa solo lo aleja), y los argumentos de
         * los senos caben en |a| <= 1e7 (ver KP2_COTA). */
        const kp2_plan *q = P->trampa;
        double B = fabs(p->k2) * p->rad + p->rad + fabs(q->tval) + fabs(x0) + fabs(y0) + cota + fabs(p->cuc) + fabs(p->cvc);
        for (int i = 0; i < P->sp; i++) if (P->de[i] < 0 && i != P->sp - 1 - p->cnt) B += fabs(P->val[i]);
        if (!(q->tval * q->tval >= p->rad)) return false;
        for (int k = 0; k < 2; k++) if (!(B * fabs(q->tr_k[k]) + 360.0 <= 1e7)) return false;
    }
    /* Tras el último tramo las salidas solo dependen del contador. */
    if (!kp2_muertos(prog, P->fin, P->sp, p->cnt, p->cnt, true)) return false;
    P->s = p->dyx ? 1.0 : -1.0;
    P->cerrado = p->simple && x0 == 0.0 && y0 == 0.0 && p->k2 == 2.0 * P->s && p->rad >= 4.0;
    for (int t = 0; t < P->nt; t++) {
        kp2_ctx *c = &P->c[t];
        c->cert = true;
        c->sig = t + 1 < P->nt ? P->trampa : NULL;
        c->d2max = kp2_d2max(&c->p, c->sig);
    }
    return true;
}

/* Puntos cuya cuenta depende del redondeo, para el repaso (kripta_ps_cuadratica_vecinos.inc). */
typedef struct kp3_dudoso {
    double t[2];                /* las entradas del paso (kp3_termino) */
    float antes[4];             /* lo que había en el píxel, para volver a componerlo */
    uint32_t n0, n1;            /* las dos primeras cuentas */
    int idx;
    uint8_t mask;
} kp3_dudoso;

typedef struct kp3_dudosos {
    struct kp3_dudosos *sig;
    int n;
    kp3_dudoso d[];
} kp3_dudosos;

/* Sitio para apartar n puntos más, o NULL si no caben o no hay memoria. */
static kp3_dudosos *kp3_sitio(kp3_plan *P, int n) {
    if (n == 0 || __atomic_load_n(&P->n_dudosos, __ATOMIC_RELAXED) > KP3_REPASO_MAX ||
        __atomic_add_fetch(&P->n_dudosos, n, __ATOMIC_RELAXED) > KP3_REPASO_MAX) return NULL;
    kp3_dudosos *L = (kp3_dudosos *)malloc(sizeof(kp3_dudosos) + (size_t)n * sizeof(kp3_dudoso));
    if (L) L->n = 0;
    else __atomic_store_n(&P->sin_repaso, true, __ATOMIC_RELAXED);
    return L;
}

/* Aparta para el repaso los puntos dudosos de un lote, que dan entre todos vueltas. */
static void kp3_apartar(kp3_plan *P, kp3_dudosos *L, uint64_t vueltas) {
    __atomic_fetch_add(&P->dudosas, vueltas, __ATOMIC_RELAXED);
    L->sig = __atomic_load_n(&P->dudosos, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&P->dudosos, &L->sig, L, true, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {}
}

/* Pone las constantes del tramo en los registros del intérprete de F1. */
static void kp3_constantes(kp2_ctx *c, double *reg) {
    c->reg = reg;
    for (int k = 0; k < c->s->n_consts; k++) reg[(size_t)(c->s->R + k) * F1_L] = c->s->consts[k];
}

/* Plan del sombreado, o NULL si no encaja. */
static kp3_plan *kp3_nuevo(const sh_type1_ctx *sh) {
    kp3_plan *P = (kp3_plan *)calloc(1, sizeof(kp3_plan));
    if (!P) return NULL;
    P->sh = sh;
    P->lotes[0] = (kp3_lote *)malloc(sizeof(kp3_lote));
    bool ok = P->lotes[0] && kp3_planear(P);
    for (int t = 0; ok && t < P->nt; t++) {
        /* La misma autoprueba de kp2_tramo, sin el certificado, que no deja el estado final. */
        kp2_ctx c = P->c[t];
        c.cert = false;
        kp3_constantes(&c, P->lotes[0]->reg);
        ok = kp2_probar(&c);
    }
    if (!ok) {
        free(P->lotes[0]);
        free(P);
        return NULL;
    }
    if (P->total < KP3_COLORES) P->col = (kp3_color *)calloc((size_t)P->total + 1, sizeof(kp3_color));
    /* Sin tabla, cada cuenta es una pasada del programa de color, que puede ser muy largo: no se repite ningún punto. */
    if (!P->trampa && P->col) P->duda = P->total < KP3_DUDA_TOPE ? (uint32_t)P->total : KP3_DUDA_TOPE;
    return P;
}

static void kp3_liberar(kp3_plan *P) {
    for (int i = 0; P && i < KP3_LOTES; i++) free(P->lotes[i]);
    for (kp3_dudosos *L = P ? P->dudosos : NULL, *sig; L; L = sig) {
        sig = L->sig;
        free(L);
    }
    if (P) free(P->col);
    free(P);
}

/* ---- color ---- */

static kp3_color kp3_calcular(const kp3_plan *P, uint64_t cuenta) {
    double stk[BP_PS_STACK_MAX], out[32], lc[4] = {0.0, 0.0, 0.0, 0.0};
    uint8_t isb[BP_PS_STACK_MAX] = {0};
    int sp = P->sp, n_comp = SH_COMPS(P->sh->cs_kind);
    memcpy(stk, P->val, (size_t)sp * sizeof(double));
    stk[sp - 1 - P->c[0].p.cnt] = P->cnt0 + (double)((int64_t)cuenta * (int64_t)P->c[0].p.d);
    f1_exec_core(P->prog, P->fin, P->prog->code_len, stk, isb, &sp, false);
    f1_copy_out(stk, sp, out, P->fn->n_out);
    for (int j = 0; j < P->fn->n_out; j++) {
        if (P->fn->range) {
            double r0 = P->fn->range[2 * j], r1 = P->fn->range[2 * j + 1];
            out[j] = (r0 <= r1) ? bp_clampd(out[j], r0, r1) : bp_clampd(out[j], r1, r0);
        }
        if (j < n_comp) lc[j] = out[j];
    }
    kp3_color k = {0.0f, 0.0f, 0.0f, 1};
    sh_comp_to_rgb(P->sh, lc, n_comp, &k.r, &k.g, &k.b);
    return k;
}

static kp3_color kp3_de_cuenta(const kp3_plan *P, uint64_t cuenta) {
    if (!P->col) return kp3_calcular(P, cuenta);
    kp3_color *k = &P->col[cuenta];
    if (__atomic_load_n(&k->estado, __ATOMIC_ACQUIRE) == 1) return (kp3_color){.r = k->r, .g = k->g, .b = k->b};
    kp3_color v = kp3_calcular(P, cuenta);
    int cero = 0;
    if (__atomic_compare_exchange_n(&k->estado, &cero, 2, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        k->r = v.r; k->g = v.g; k->b = v.b;
        __atomic_store_n(&k->estado, 1, __ATOMIC_RELEASE);
    }
    return v;
}

/* ---- puntos ---- */

/* Tras h vueltas del primer tramo, saca de los q puntos de B->v y B->lista los que caen en un punto fijo y ya se sabe cómo
 * acaban. Devuelve los que siguen. */
static int kp3_mirar(const kp3_plan *P, kp3_lote *B, int q, uint64_t h) {
    double *IX = B->v[0], *IY = B->v[1], *CU = B->v[2], *CV = B->v[3];
    int8_t *dec = (int8_t *)B->si;
    uint64_t n = P->trampa ? P->antes - h : 0;
    if (P->cerrado) kp3_revisar(&P->c[0].p, P->trampa, n, q, CU, CV, IX, IY, dec);
    else kp3_fijo_v(&P->c[0].p, P->trampa, n, q, CU, CV, IX, IY, dec, h < KP3_REVISA && !P->c[0].p.trap);
    int r = 0;
    for (int i = 0; i < q; i++) {
        if (dec[i]) {
            B->cuenta[B->lista[i]] = (uint32_t)(dec[i] < 0 ? P->antes : P->total);
            continue;
        }
        IX[r] = IX[i]; IY[r] = IY[i]; CU[r] = CU[i]; CV[r] = CV[i];
        B->lista[r++] = B->lista[i];
    }
    return r;
}

/* Vueltas del primer tramo desde la hechas para los q puntos de B->v y B->lista, en tandas cada vez más largas y hasta la
 * vuelta fin. Entre tandas salen los que han escapado y los que cierra el certificado. Devuelve los que siguen. */
static int kp3_tandas(const kp3_plan *P, kp3_lote *B, int q, uint64_t *hechas, uint64_t fin) {
    const kp2_ctx *c = &B->c[0];
    double *IX = B->v[0], *IY = B->v[1], *CU = B->v[2], *CV = B->v[3];
    uint64_t *adv = B->adv, h = *hechas;
    int32_t *sigue = B->sigue;
    int *lista = B->lista;
    while (q > 0 && h < fin) {
        uint64_t k = h ? h : KP3_VUELTAS;
        if (k > fin - h) k = fin - h;
        kp3_escapar(&c->p, (int)k, q, IX, IY, CU, CV, adv);
        int r = 0;
        for (int i = 0; i < q; i++) {
            B->cuenta[lista[i]] = (uint32_t)(h + adv[i]);       /* la definitiva solo si ha escapado */
            sigue[r] = i;
            r += adv[i] == k;
        }
        h += k;
        int qmax = kp2_periodos(h / 16);     /* el filtro cuesta como mucho 1/16 más de lo que ya se ha gastado */
        bool cierra = h >= 2 * KP3_VUELTAS;
        q = r;
        for (int j = 0; j < q; j++) {
            int i = sigue[j];
            IX[j] = IX[i]; IY[j] = IY[i]; CU[j] = CU[i]; CV[j] = CV[i];
            lista[j] = lista[i];
        }
        if (P->cerrado ? P->trampa && (h == KP3_REVISA || h == P->antes) : h <= KP3_REVISA || (P->trampa && h == P->antes))
            q = kp3_mirar(P, B, q, h);
        if (!cierra) continue;
        kp3_cerca(&c->p, c->d2max, qmax, q, IX, IY, CU, CV, B->si);
        r = 0;
        for (int i = 0; i < q; i++) {
            double x = IX[i], y = IY[i];
            if (B->si[i] && kp2_certificado(c, &x, &y, CU[i], CV[i], 0, qmax)) {
                B->cuenta[lista[i]] = (uint32_t)P->total;
                continue;
            }
            IX[r] = IX[i]; IY[r] = IY[i]; CU[r] = CU[i]; CV[r] = CV[i];
            lista[r++] = lista[i];
        }
        q = r;
    }
    *hechas = h;
    return q;
}

/* Acaba los q puntos que llevan hechas vueltas del primer tramo. */
static void kp3_acabar(const kp3_plan *P, kp3_lote *B, int q, uint64_t hechas) {
    double *IX = B->v[0], *IY = B->v[1], *CU = B->v[2], *CV = B->v[3], *OX = B->v[4], *OY = B->v[5];
    uint64_t reps0 = P->c[0].s->reps;
    if (!P->c[0].p.trap) q = kp3_tandas(P, B, q, &hechas, reps0 < KP3_TANDAS ? reps0 : KP3_TANDAS);
    for (int i = 0; i < q; i++) B->cuenta[B->lista[i]] = (uint32_t)hechas;
    for (int t = 0; t < P->nt && q > 0; t++) {
        uint64_t reps = P->c[t].s->reps - (t == 0 ? hechas : 0);
        if (reps == 0) continue;
        kp3_constantes(&B->c[t], B->reg);
        kp2_io io = {IX, IY, CU, CV, OX, OY, B->adv, B->si, q, 0, reps, t == 0 ? hechas : 0};
        kp2_correr(&B->c[t], &io);
        int r = 0;
        for (int i = 0; i < q; i++) {
            B->cuenta[B->lista[i]] += (uint32_t)B->adv[i];
            if (B->adv[i] < reps) continue;
            if (B->si[i] == 4) {    /* el certificado vale también para los tramos que siguen */
                B->cuenta[B->lista[i]] = (uint32_t)P->total;
                continue;
            }
            IX[r] = OX[i]; IY[r] = OY[i]; CU[r] = CU[i]; CV[r] = CV[i];
            B->lista[r++] = B->lista[i];
        }
        q = r;
    }
}

/* Deja los q puntos para la segunda pasada, donde se juntan con los de otros lotes: aquí quedan tan pocos que los
 * vectores irían casi vacíos. false si no hay memoria o ya son demasiados. */
static bool kp3_aplazar(kp3_plan *P, kp3_lote *B, int q, uint64_t hechas) {
    kp3_resto *R = NULL;
    if (__atomic_fetch_add(&P->aplazados, q, __ATOMIC_RELAXED) <= KP3_APLAZADOS - q)
        R = (kp3_resto *)malloc(sizeof(kp3_resto) + (size_t)q * (4 * sizeof(double) + sizeof(f1_pt)));
    if (!R) {
        __atomic_fetch_sub(&P->aplazados, q, __ATOMIC_RELAXED);
        return false;
    }
    R->n = q;
    R->hechas = hechas;
    double *d = (double *)(R + 1);
    for (int k = 0; k < 4; k++) memcpy(d + (size_t)k * (size_t)q, B->v[k], (size_t)q * sizeof(double));
    f1_pt *pt = (f1_pt *)(d + 4 * (size_t)q);
    for (int i = 0; i < q; i++) {
        pt[i] = B->pt[B->lista[i]];
        B->cuenta[B->lista[i]] = KP3_APLAZADO;
    }
    R->sig = __atomic_load_n(&P->resto, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&P->resto, &R->sig, R, true, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {}
    return true;
}

/* Cuentas de los n puntos del lote. */
static void kp3_contar(kp3_plan *P, kp3_lote *B) {
    const kp2_plan *p = &P->c[0].p;
    double *IX = B->v[0], *IY = B->v[1], *CU = B->v[2], *CV = B->v[3];
    double fu = 0.0, fv = 0.0;
    const double *pu = NULL, *pv = NULL;
    int n = B->n, m = 0;
    if (p->cu < 0) fu = p->cuc;
    else if (!kp3_fijo(P, p->cu, &fu)) pu = B->u[P->de[P->sp - 1 - p->cu]];
    if (p->cv < 0) fv = p->cvc;
    else if (!kp3_fijo(P, p->cv, &fv)) pv = B->u[P->de[P->sp - 1 - p->cv]];
    if (p->cu >= 0) fu *= p->su;
    if (p->cv >= 0) fv *= p->sv;
    for (int i = 0; i < n; i++) CU[i] = pu ? p->su * pu[i] : fu;
    for (int i = 0; i < n; i++) CV[i] = pv ? p->sv * pv[i] : fv;
    for (int i = 0; i < n; i++) B->cuenta[i] = (uint32_t)P->total;
    if (P->cerrado && !P->trampa) kp3_dentro(P->s, KP3_L1, KP3_L2, n, CU, CV, B->si);
    else memset(B->si, 0, sizeof(B->si));
    for (int i = 0; i < n; i++) {
        CU[m] = CU[i];
        CV[m] = CV[i];
        B->lista[m] = i;
        m += B->si[i] == 0;
    }
    if (P->cerrado && P->trampa) {
        /* Si la trampa salta a la primera, la cuenta se queda en las vueltas de los tramos anteriores. */
        int8_t *dec = (int8_t *)B->si;
        kp3_decidir(p, P->trampa, P->antes, m, CU, CV, dec);
        int r = 0;
        for (int i = 0; i < m; i++) {
            if (dec[i] < 0) B->cuenta[i] = (uint32_t)P->antes;
            CU[r] = CU[i]; CV[r] = CV[i];
            B->lista[r] = i;
            r += dec[i] == 0;
        }
        m = r;
    }
    for (int i = 0; i < m; i++) { IX[i] = P->x0; IY[i] = P->y0; }
    if (!P->cerrado) m = kp3_mirar(P, B, m, 0);
    uint64_t hechas = 0, reps0 = P->c[0].s->reps;
    if (!p->trap) m = kp3_tandas(P, B, m, &hechas, reps0 < KP3_CORTE ? reps0 : KP3_CORTE);
    if (m > 0 && !kp3_aplazar(P, B, m, hechas)) kp3_acabar(P, B, m, hechas);
}

/* U y V del paso en el punto i del lote. En la segunda pasada (junto), B->u ya las lleva. */
static double kp3_termino(const kp3_plan *P, const kp3_lote *B, int i, int h, double fijo, double signo) {
    if (h < 0) return fijo;
    int k = P->de[P->sp - 1 - h];
    return signo * (k < 0 ? P->val[P->sp - 1 - h] : B->u[k][i]);
}

/* Más allá del horizonte. En la frontera del conjunto la órbita dobla su error en cada vuelta, más o menos: pasadas unas
 * decenas, en doble precisión no queda ni una cifra del punto de partida. El color exacto existe, pero pide miles de bits;
 * la cuenta que sale es una muestra al azar entre las de los puntos que se redondean a la misma entrada. De esa
 * distribución se pinta el color medio, que se acerca más al exacto que el de una muestra.
 *
 * Cada punto que escapa entre KP3_DUDA y KP3_DUDA_TOPE vueltas se repite con la entrada movida en la última cifra, que ya
 * venía redondeada de la matriz, hasta KP3_DUDA_TOPE vueltas. La copia de un punto cuesta de media lo que él. Los que dan otra
 * cuenta se apartan, y al acabar el sombreado se repasan con más copias (kripta_ps_cuadratica_vecinos.inc). Si son tantos que el
 * repaso saldría caro, se quedan con el color que se deduce de las dos primeras:
 *  - Si se llevan KP3_CERCA o menos, vale la primera: a la entrada aún le quedan cifras, y la primera parte de más cerca.
 *    Contra 1500 bits o más acierta el 65 % de las que se llevan una vuelta.
 *  - Si la copia es del interior, la media de los dos colores.
 *  - Si no, son dos muestras, m y m + d. Se toma que la órbita escapa con la misma probabilidad en cada vuelta, como en las
 *    aplicaciones expansivas (Pianigiani y Yorke, 1979), y la cuenta sigue una exponencial desplazada. Sin saber nada antes
 *    de su principio ni de su ritmo (previa 1/ritmo), la siguiente queda por debajo de m con probabilidad 1/3, y
 *        P(y < m - d·t/2) = 1/(3(1 + t))        P(y > m + d·t) = 2/(3(1 + t)).
 *    Las colas son muy largas, porque dos muestras dicen poco del ritmo, y con colores que crecen y se saturan estropearían
 *    la media: se pintan KP3_CUANTILES cuentas del 75 % central (entre el 66 y el 90 % sale casi lo mismo). Las que se salen
 *    de las cuentas posibles se quedan en m o en m + d: ni el interior ni las primeras vueltas se pintan sin haberlos visto. */
static kp3_color kp3_esperado(const kp3_plan *P, uint32_t n0, uint32_t n1) {
    const kp3_color a = kp3_de_cuenta(P, n0);
    const double m = n0 < n1 ? n0 : n1, d = n0 < n1 ? n1 - n0 : n0 - n1;
    if (d <= KP3_CERCA) return a;
    if (n1 == P->total) {
        const kp3_color b = kp3_de_cuenta(P, n1);
        return (kp3_color){(a.r + b.r) / 2, (a.g + b.g) / 2, (a.b + b.b) / 2, 1};
    }
    kp3_color c = {0.0f, 0.0f, 0.0f, 1};
    for (int i = 0; i < KP3_CUANTILES; i++) {
        const double p = 0.125 + 0.75 * (i + 0.5) / KP3_CUANTILES;
        double y = p < 1.0 / 3.0 ? m - 0.5 * d * (1.0 / (3.0 * p) - 1.0) : m + d * (2.0 / (3.0 * (1.0 - p)) - 1.0);
        if (y < KP3_DUDA) y = m;
        if (y > (double)P->total - 1.0) y = m + d;
        const kp3_color q = kp3_de_cuenta(P, (uint64_t)(y + 0.5));
        c.r += q.r; c.g += q.g; c.b += q.b;
    }
    c.r /= KP3_CUANTILES; c.g /= KP3_CUANTILES; c.b /= KP3_CUANTILES;
    return c;
}

/* La entrada h del paso (kp3_termino) para la copia. Lo que no viene redondeado de la matriz no se mueve: ni una constante
 * del programa ni un borde del dominio de la función, donde se recorta. Lo demás, eps épsilons. */
static double kp3_mover(const kp3_plan *P, int h, double v, int eps) {
    const int k = h < 0 ? -1 : P->de[P->sp - 1 - h];
    if (k < 0) return v;
    const double *dom = P->fn->domain + 2 * k, e = fabs(v);
    return e == fabs(dom[0]) || e == fabs(dom[1]) ? v : v * (1.0 + eps * 0x1p-52);
}

/* Vueltas de una copia, como mucho: las del primer tramo o KP3_DUDA_TOPE. */
static uint32_t kp3_tope(const kp3_plan *P) {
    const uint64_t reps0 = P->c[0].s->reps;
    return reps0 < KP3_DUDA_TOPE ? (uint32_t)reps0 : KP3_DUDA_TOPE;
}

static void kp3_horizonte(kp3_plan *P, kp3_lote *B, int nd, bool junto) {
    const sh_type1_ctx *sh = P->sh;
    const kp2_plan *p = &P->c[0].p;
    bool fast_opaque = (sh->alpha == 1.0f && sh->bm == BP_BM_NORMAL);
    for (int j = 0; j < nd; j++) {
        int i = B->duda[j];
        B->v[0][j] = P->x0;
        B->v[1][j] = P->y0;
        B->v[2][j] = kp3_mover(P, p->cu, junto ? B->u[0][i] : kp3_termino(P, B, i, p->cu, p->cuc, p->su), 1);
        B->v[3][j] = kp3_mover(P, p->cv, junto ? B->u[1][i] : kp3_termino(P, B, i, p->cv, p->cvc, p->sv), 1);
        B->lista[j] = j;
    }
    /* Sin trampa (kp3_nuevo): las de kp3_tandas son las mismas cuentas que daría kp3_acabar. */
    const uint32_t tope = kp3_tope(P);
    uint64_t hechas = 0, vueltas = 0;
    kp3_tandas(P, B, nd, &hechas, tope);
#define KP3_CORTA(n0, n1) ((n1) == tope && tope < P->total && (n0) >= tope)  /* la copia se ha parado antes: no dice nada */
    int distintas = 0;
    for (int j = 0; j < nd; j++) distintas += B->primera[j] != B->cuenta[j] && !KP3_CORTA(B->primera[j], B->cuenta[j]);
    kp3_dudosos *L = kp3_sitio(P, distintas);
    for (int j = 0; j < nd; j++) {
        const uint32_t n0 = B->primera[j], n1 = B->cuenta[j];
        const bool corta = KP3_CORTA(n0, n1);
        const kp3_color c = corta ? kp3_de_cuenta(P, n0) : kp3_esperado(P, n0, n1);
        const int i = B->duda[j];
        const f1_pt *pt = &B->pt[i];
        if (L && n0 != n1 && !corta) {
            kp3_dudoso *d = &L->d[L->n++];
            *d = (kp3_dudoso){.n0 = n0, .n1 = n1, .idx = pt->idx, .mask = pt->mask};
            d->t[0] = junto ? B->u[0][i] : kp3_termino(P, B, i, p->cu, p->cuc, p->su);
            d->t[1] = junto ? B->u[1][i] : kp3_termino(P, B, i, p->cv, p->cvc, p->sv);
            memcpy(d->antes, &sh->surf->rgba[(size_t)pt->idx * 4], sizeof(d->antes));
            vueltas += n1 < tope ? n1 : tope;
        }
        sh_write_pixel(sh->surf, pt->idx, c.r, c.g, c.b, pt->mask, fast_opaque, sh->alpha, sh->bm);
    }
#undef KP3_CORTA
    if (L) kp3_apartar(P, L, vueltas);
}

static void kp3_volcar(kp3_plan *P, kp3_lote *B, bool junto) {
    const sh_type1_ctx *sh = P->sh;
    bool fast_opaque = (sh->alpha == 1.0f && sh->bm == BP_BM_NORMAL);
    uint32_t ult = KP3_APLAZADO;
    uint64_t puntos = 0;
    int nd = 0;
    kp3_color c = {0.0f, 0.0f, 0.0f, 0};
    for (int i = 0; i < B->n; i++) {
        if (B->cuenta[i] == KP3_APLAZADO) continue;
        puntos++;
        if (B->cuenta[i] >= KP3_DUDA && B->cuenta[i] < P->duda) {
            B->primera[nd] = B->cuenta[i];
            B->duda[nd++] = i;
            continue;
        }
        if (B->cuenta[i] != ult) c = kp3_de_cuenta(P, ult = B->cuenta[i]);
        sh_write_pixel(sh->surf, B->pt[i].idx, c.r, c.g, c.b, B->pt[i].mask, fast_opaque, sh->alpha, sh->bm);
    }
    if (nd) kp3_horizonte(P, B, nd, junto);
    __atomic_fetch_add(&P->puntos, puntos, __ATOMIC_RELAXED);
    B->n = 0;
}

static void kp3_pintar(kp3_plan *P, kp3_lote *B) {
    const double *d = P->fn->domain;
    if (B->n == 0) return;
    for (int k = 0; k < 2; k++) {
        double d0 = d[2 * k] <= d[2 * k + 1] ? d[2 * k] : d[2 * k + 1], d1 = d[2 * k] <= d[2 * k + 1] ? d[2 * k + 1] : d[2 * k];
        for (int i = 0; i < B->n; i++) B->u[k][i] = bp_clampd(B->u[k][i], d0, d1);
    }
    kp3_contar(P, B);
    kp3_volcar(P, B, false);
}

/* Un lote para el hilo que llama. No es memoria de hilo: ocupa cientos de KB, que en glibc saldrían de la pila de todos los
 * hilos del proceso, y los hay con 512 KB. Sin memoria se espera a que otro hilo devuelva el suyo. */
static kp3_lote *kp3_tomar(kp3_plan *P) {
    kp3_lote *B = NULL;
    while (!B) {
        for (int i = 0; !B && i < KP3_LOTES; i++) B = __atomic_exchange_n(&P->lotes[i], NULL, __ATOMIC_ACQUIRE);
        if (!B) B = (kp3_lote *)malloc(sizeof(kp3_lote));
    }
    memcpy(B->c, P->c, sizeof(B->c));
    B->n = 0;
    return B;
}

static void kp3_devolver(kp3_plan *P, kp3_lote *B) {
    for (int i = 0; i < KP3_LOTES; i++) {
        kp3_lote *nada = NULL;
        if (__atomic_compare_exchange_n(&P->lotes[i], &nada, B, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) return;
    }
    free(B);
}

#include "kripta_ps_cuadratica_vecinos.inc"

#define KP3_FILAS 4             /* filas por trozo de reparto */

static void kp3_trozo(void *arg, int k) {
    kp3_plan *P = (kp3_plan *)arg;
    const sh_type1_ctx *sh = P->sh;
    int w = sh->surf->w, y0 = k * KP3_FILAS, y1 = y0 + KP3_FILAS < sh->surf->h ? y0 + KP3_FILAS : sh->surf->h;
    kp3_lote *B = kp3_tomar(P);
    for (int py = y0; py < y1; py++) {
        for (int px = 0; px < w; px += KP3_LOTE / 2) {
            int px1 = px + KP3_LOTE / 2 < w ? px + KP3_LOTE / 2 : w;
            if (B->n + (px1 - px) > KP3_LOTE) kp3_pintar(P, B);
            f1_sh1_fila(sh, py, px, px1, B->pt, B->u[0], B->u[1], &B->n);
        }
    }
    kp3_pintar(P, B);
    kp3_devolver(P, B);
}

/* Todos los puntos de R cumplen el paso en todas las vueltas, sin darlas. */
static bool kp3_resto_dentro(const kp3_plan *P, kp3_lote *B, const kp3_resto *R) {
    if (P->cerrado || P->trampa) return false;
    const double *cu = (const double *)(R + 1) + 2 * (size_t)R->n, *cv = cu + R->n;
    double u0 = cu[0], u1 = cu[0], v0 = cv[0], v1 = cv[0];
    for (int i = 1; i < R->n; i++) {
        u0 = fmin(u0, cu[i]); u1 = fmax(u1, cu[i]);
        v0 = fmin(v0, cv[i]); v1 = fmax(v1, cv[i]);
    }
    /* La prueba no cuesta más que la mitad de lo que ahorra. */
    uint64_t t = (P->total - R->hechas) * (uint64_t)R->n / KP3_PASOS_CELDA;
    int tope = t < KP3_CELDAS * KP3_CELDAS ? (int)t : KP3_CELDAS * KP3_CELDAS;
    return tope > 9 && kp3_encierra(&P->c[0].p, &B->region, P->x0, P->y0, u0, u1, v0, v1, tope);
}

/* Una tarea de la segunda pasada: los puntos de varios restos, juntos. */
static void kp3_trozo2(void *arg, int k) {
    kp3_plan *P = (kp3_plan *)arg;
    kp3_lote *B = kp3_tomar(P);
    int n = 0, m = 0;
    uint64_t hechas = 0;
    for (kp3_resto *R = P->tarea[k], *sig; R; R = sig) {
        const double *d = (const double *)(R + 1);
        size_t q = (size_t)R->n;
        memcpy(B->pt + n, d + 4 * q, q * sizeof(f1_pt));
        for (int j = 0; j < 2; j++) memcpy(B->u[j] + n, d + (size_t)(2 + j) * q, q * sizeof(double));
        if (kp3_resto_dentro(P, B, R)) {
            for (int i = 0; i < R->n; i++) B->cuenta[n + i] = (uint32_t)P->total;
        } else {
            for (int j = 0; j < 4; j++) memcpy(B->v[j] + m, d + (size_t)j * q, q * sizeof(double));
            for (int i = 0; i < R->n; i++) B->lista[m++] = n + i;
        }
        n += R->n;
        hechas = R->hechas;         /* la misma en todos: KP3_CORTE o el primer tramo entero */
        sig = R->sig;
        free(R);
    }
    B->n = n;
    kp3_acabar(P, B, m, hechas);
    kp3_volcar(P, B, true);
    kp3_devolver(P, B);
}

/* Reparte los puntos aplazados en un resto por bloque de píxeles vecinos, para kp3_resto_dentro. El bloque abarca en el
 * plano de c algo menos que una celda: más ancho, la caja de c es lo que impide la prueba; más estrecho, hay más pruebas.
 * Sin memoria se quedan como están. */
static void kp3_por_bloques(kp3_plan *P) {
    const sh_type1_ctx *sh = P->sh;
    double paso = fmax(fabs(sh->inv.a) + fabs(sh->inv.c), fabs(sh->inv.b) + fabs(sh->inv.d));
    double celda = 2.0 * fmin(2.0, sqrt(P->c[0].p.rad)) / KP3_CELDAS;
    int T = 1;
    while (T < KP3_BLOQUE && 2 * T * paso <= celda) T *= 2;
    int w = sh->surf->w, bw = (w + T - 1) / T, bh = (sh->surf->h + T - 1) / T;
    kp3_resto **b = (kp3_resto **)calloc((size_t)bw * (size_t)bh, sizeof(kp3_resto *));
    int *cuantos = (int *)calloc((size_t)bw * (size_t)bh, sizeof(int));
    bool ok = b && cuantos;
    size_t nb = (size_t)bw * (size_t)bh;
#define KP3_SU_BLOQUE(pt) ((size_t)((pt).idx / w / T) * (size_t)bw + (size_t)((pt).idx % w / T))
    for (kp3_resto *R = P->resto; ok && R; R = R->sig) {
        const f1_pt *pt = (const f1_pt *)((const double *)(R + 1) + 4 * (size_t)R->n);
        for (int i = 0; i < R->n; i++) cuantos[KP3_SU_BLOQUE(pt[i])]++;
    }
    for (size_t k = 0; ok && k < nb; k++) {
        if (!cuantos[k]) continue;
        b[k] = (kp3_resto *)malloc(sizeof(kp3_resto) + (size_t)cuantos[k] * (4 * sizeof(double) + sizeof(f1_pt)));
        if (!b[k]) { ok = false; break; }
        b[k]->n = 0;
        b[k]->hechas = P->resto->hechas;    /* la misma en todos */
    }
    if (ok) {
        for (kp3_resto *R = P->resto, *sig; R; R = sig) {
            const double *d = (const double *)(R + 1);
            const f1_pt *pt = (const f1_pt *)(d + 4 * (size_t)R->n);
            for (int i = 0; i < R->n; i++) {
                size_t k = KP3_SU_BLOQUE(pt[i]), q = (size_t)cuantos[k], e = (size_t)b[k]->n++;
                double *dst = (double *)(b[k] + 1);
                for (size_t j = 0; j < 4; j++) dst[j * q + e] = d[j * (size_t)R->n + (size_t)i];
                ((f1_pt *)(dst + 4 * q))[e] = pt[i];
            }
            sig = R->sig;
            free(R);
        }
        P->resto = NULL;
        for (size_t k = nb; k-- > 0;) if (b[k]) { b[k]->sig = P->resto; P->resto = b[k]; }
    } else if (b) {
        for (size_t k = 0; k < nb; k++) free(b[k]);
    }
#undef KP3_SU_BLOQUE
    free(b);
    free(cuantos);
}

/* Las dos pasadas, con nt hilos. */
static void kp3_pasadas(kp3_plan *P, int nt) {
    int trozos = (P->sh->surf->h + KP3_FILAS - 1) / KP3_FILAS;
    bool uno = nt <= 1 || P->sh->surf->h < 32;
    if (uno) for (int k = 0; k < trozos; k++) kp3_trozo(P, k);
    else bp_p_repartir(kp3_trozo, P, trozos, nt);
    if (P->resto && !P->cerrado && !P->trampa) kp3_por_bloques(P);
    int nr = 0, nk = 0, n = 0;
    for (kp3_resto *R = P->resto; R; R = R->sig) nr++;
    if (nr == 0) return;
    P->tarea = (kp3_resto **)malloc((size_t)nr * sizeof(kp3_resto *));
    if (!P->tarea) {        /* sin memoria: uno a uno */
        for (kp3_resto *R = P->resto, *sig; R; R = sig) {
            sig = R->sig;
            R->sig = NULL;
            P->tarea = &R;
            kp3_trozo2(P, 0);
        }
        P->tarea = NULL;
        P->resto = NULL;
        return;
    }
    /* Restos seguidos hasta juntar KP3_JUNTOS puntos, sin pasar de un lote. */
    for (kp3_resto *R = P->resto, *sig; R; R = sig) {
        sig = R->sig;
        if (nk == 0 || n >= KP3_JUNTOS || n + R->n > KP3_LOTE) {
            P->tarea[nk++] = NULL;
            n = 0;
        }
        R->sig = P->tarea[nk - 1];
        P->tarea[nk - 1] = R;
        n += R->n;
    }
    P->resto = NULL;
    if (uno || nk < 2) for (int k = 0; k < nk; k++) kp3_trozo2(P, k);
    else bp_p_repartir(kp3_trozo2, P, nk, nt);
    free(P->tarea);
    P->tarea = NULL;
}

/* Pinta el sombreado entero con nt hilos. */
static void kp3_pagina(kp3_plan *P, int nt) {
    kp3_pasadas(P, nt);
    kp3_repasar_pagina(P, nt);
}
