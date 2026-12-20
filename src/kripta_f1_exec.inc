/* SPDX-License-Identifier: AGPL-3.0-only */
/* KRIPTA_F1 (Kripta Studios, 2026-12-18), parte de ejecución. Obra derivada de Kret-PDF-Engine
 * v0.1.0 (no0bie). Solo se incluye desde src/bp_ps.c bajo #if defined(KRIPTA_F1).
 *
 * Evaluación por lotes de un programa F1 (ver kripta_f1_comp.inc). Cada punto corre el código
 * plano hasta un BC_REPEAT_SEQ que pueda ejecutarse (pila suficiente); los puntos parados en el
 * mismo tramo se ejecutan juntos en F1_L carriles (estructura de arrays: cada instrucción del IR
 * recorre los carriles; los carriles que acaban se rellenan con puntos nuevos o se compactan).
 * Salida temprana exacta:
 *  - si en una vuelta (P bloques) no se cumple ninguna condición, el estado no cambia: fin;
 *  - Brent sobre el estado (huecos modificados que no son contadores) y las banderas de booleano,
 *    con igualdad de bits. Si se repite, lo que queda es periódico: se saltan los periodos enteros
 *    que caben y los contadores (huecos que solo suman constantes y nadie lee) avanzan lo medido en
 *    un periodo, solo si todo es entero y cabe en 2^53 (así la suma es exacta); el resto se ejecuta.
 * Con F1B_SIN=0 el resultado es bit a bit el de ejecutar todas las vueltas con este IR, que hace las
 * mismas operaciones que el intérprete (sin FMA, mismas guardas y la misma libm).
 *
 * F1B (2026-12-19), por omisión:
 *  - F1B_SIN=1: sin y cos propios y vectorizables (pocos ULP de libm; no los mismos bits que libm);
 *  - R2 (empaque_e1, 2026-12-19): Brent compara siempre los bits (antes, F1B_TOL=1e-9 admitía |a - b| <= 1e-9·|a|);
 *  - exactos: cota barata de |sin|,|cos| que descarta antes de calcular «c < sin·sin» (F1B_FILTRO),
 *    ventana de Brent con razón 9/8 (F1B_PWS), contador global de vueltas, instantáneas por
 *    máscara, memoria de trabajo una vez por hilo y lotes de F1_ROWS filas. */

#ifndef F1_L
#define F1_L 128
#endif
#ifndef F1_CHUNK
#define F1_CHUNK 4096
#endif
#ifndef F1_ROWS
#define F1_ROWS 4
#endif

static bool f1_seq_feasible(const bp_ps_prog *prog, int idx, int sp) {
    if (idx < 0 || idx >= prog->f1_n) return false;
    const f1_seq *s = &prog->f1_seqs[idx];
    return sp >= s->R && sp + s->low >= 0 && sp + s->high <= BP_PS_STACK_MAX;
}

__attribute__((noinline))
static double f1_op1(ir_op op, double a, double b) {
    switch (op) {
        case IR_NEG:      return -a;
        case IR_ABS:      return fabs(a);
        case IR_SQRT:     return (a >= 0.0) ? sqrt(a) : 0.0;
        case IR_SIN:      return sin(a * BP_PS_DEG_TO_RAD);
        case IR_COS:      return cos(a * BP_PS_DEG_TO_RAD);
        case IR_EXP:      return pow(a, b);
        case IR_LN:       return (a > 0.0) ? log(a) : 0.0;
        case IR_LOG:      return (a > 0.0) ? log10(a) : 0.0;
        case IR_FLOOR:    return floor(a);
        case IR_CEIL:     return ceil(a);
        case IR_ROUND:    return ps_round_val(a);
        case IR_TRUNC:    return trunc(a);
        case IR_CVI:      return (double)(int64_t)a;
        case IR_ADD:      return a + b;
        case IR_SUB:      return a - b;
        case IR_MUL:      return a * b;
        case IR_DIV:      return (b != 0.0) ? (a / b) : 0.0;
        /* Divisor -1: el intérprete solo llega aquí si se cumple la condición (y con INT64_MIN cae,
         * fallo de K0); el ejecutor por carriles también calcula carriles cuyo bloque no se cumple
         * y descarta el valor, así que no puede caer. Mismo resultado en todo lo demás. */
        case IR_IDIV:     return ((int64_t)b != 0) ? ((int64_t)b == -1 ? (double)(int64_t)(0 - (uint64_t)(int64_t)a)
                                                                         : (double)((int64_t)a / (int64_t)b)) : 0.0;
        case IR_MOD:      return ((int64_t)b != 0) ? ((int64_t)b == -1 ? 0.0 : (double)((int64_t)a % (int64_t)b)) : 0.0;
        case IR_ATAN:     return ps_atan_deg(a, b);
        case IR_EQ:       return (a == b) ? 1.0 : 0.0;
        case IR_LT:       return (a < b) ? 1.0 : 0.0;
        case IR_LNOT:     return (a == 0.0) ? 1.0 : 0.0;
        default:          return 0.0;   /* no se emiten en modo estricto */
    }
}

/* Cota de |sin| (cos = 0) o |cos| (cos = 1) de x grados, con error < 1e-10 para |x·π/180| <= 1e5
 * (reducción de Cody y Waite en dos partes y Taylor hasta grado 11/12 en |r| <= π/4); fuera de ese
 * rango o con NaN da 2 (no descarta). Solo decide si se puede saltar libm: nunca da un resultado. */
static inline double f1_trig_bound(double x, int cos_) {
    double y = x * BP_PS_DEG_TO_RAD;
    int ok = fabs(y) <= 1e5;
    y = ok ? y : 0.0;
    double k = floor(y * 0.63661977236758134308 + 0.5);
    double r = (y - k * 1.57079632673412561417e+00) - k * 6.07710050650619224932e-11;
    int odd = (int)(((int64_t)k ^ cos_) & 1);
    double r2 = r * r;
    double sn = r * (1.0 + r2 * (-1.0 / 6 + r2 * (1.0 / 120 + r2 * (-1.0 / 5040 + r2 * (1.0 / 362880 + r2 * (-1.0 / 39916800))))));
    double cs = 1.0 + r2 * (-0.5 + r2 * (1.0 / 24 + r2 * (-1.0 / 720 + r2 * (1.0 / 40320 + r2 * (-1.0 / 3628800 + r2 * (1.0 / 479001600))))));
    double v = fabs(odd ? cs : sn);
    return ok ? v : 2.0;
}

/* F1B_SIN (por defecto 1): sin y cos en grados propios, sin llamar a libm, para |x·π/180| <= 1e5.
 * Mismo argumento en radianes que el intérprete (x·π/180 redondeado), reducción de Cody y Waite en
 * tres partes con fma (no se puede reasociar) y los polinomios de fdlibm en |r| <= π/4: error de
 * pocos ULP frente a libm, no los mismos bits. Sin ramas: el compilador lo vectoriza (NEON en
 * arm64, AVX en x86). Fuera de rango, NaN o infinito: libm. */
#ifndef F1B_PWS
#define F1B_PWS 3
#endif
#if defined(KRIPTA_F2_SINFILTRO) && !defined(F1B_FILTRO)
#define F1B_FILTRO 0   /* F2: sin la cota previa de sin|cos (con F1B_SIN el seno propio ya es tan barato como la cota) */
#endif
#ifndef F1B_FILTRO
#define F1B_FILTRO 1
#endif
#ifndef F1B_SIN
#define F1B_SIN 1
#endif
static inline double f1_sin_fast(double x, int cos_) {
    double y = x * BP_PS_DEG_TO_RAD;
    double k = floor(y * 0.63661977236758134308 + 0.5);
    double r = fma(-k, 1.57079632673412561417e+00, y);
    r = fma(-k, 6.07710050650619224932e-11, r);
    r = fma(-k, 2.02226624879595063154e-21, r);
    int64_t q = ((int64_t)k + cos_) & 3;
    double z = r * r;
    double sn = r + r * z * (-1.66666666666666324348e-01 + z * (8.33333333332248946124e-03 + z * (-1.98412698298579493134e-04 +
                z * (2.75573137070700676789e-06 + z * (-2.50507602534068634195e-08 + z * 1.58969099521155010221e-10)))));
    double cs = 1.0 - 0.5 * z + z * z * (4.16666666666666019037e-02 + z * (-1.38888888888741095749e-03 + z * (2.48015872894767294178e-05 +
                z * (-2.75573143513906633035e-07 + z * (2.08757232129817482790e-09 + z * -1.13596475577881948265e-11)))));
    double v = (q & 1) ? cs : sn;
    return (q & 2) ? -v : v;
}
static inline bool f1_sin_fast_ok(double x) { return fabs(x * BP_PS_DEG_TO_RAD) <= 1e5; }

static void f1_trig_all(double *restrict d, const double *x, int n, int cos_) {
#if F1B_SIN
    int bad = 0;
    for (int l = 0; l < n; l++) {
        double a = x[l];
        int ok = f1_sin_fast_ok(a);
        bad += !ok;
        d[l] = f1_sin_fast(ok ? a : 0.0, cos_);
    }
    if (bad) for (int l = 0; l < n; l++) if (!f1_sin_fast_ok(x[l])) d[l] = cos_ ? cos(x[l] * BP_PS_DEG_TO_RAD) : sin(x[l] * BP_PS_DEG_TO_RAD);
#else
    if (cos_) for (int l = 0; l < n; l++) d[l] = cos(x[l] * BP_PS_DEG_TO_RAD);
    else for (int l = 0; l < n; l++) d[l] = sin(x[l] * BP_PS_DEG_TO_RAD);
#endif
}
static inline double f1_trig1(double a, int cos_) {
#if F1B_SIN
    if (f1_sin_fast_ok(a)) return f1_sin_fast(a, cos_);
#endif
    return cos_ ? cos(a * BP_PS_DEG_TO_RAD) : sin(a * BP_PS_DEG_TO_RAD);
}

/* Instrucciones [s,e) en los carriles 0..n-1. */
static void f1_ir_all(const ir_insn *ins, int s, int e, double *reg, int n) {
    for (int i = s; i < e; i++) {
        const ir_insn in = ins[i];
        double *restrict d = reg + (size_t)in.dst * F1_L;
        const double *x = reg + (size_t)in.a * F1_L;
        const double *y = reg + (size_t)in.b * F1_L;
        switch (in.op) {
            case IR_ADD: for (int l = 0; l < n; l++) d[l] = x[l] + y[l]; break;
            case IR_SUB: for (int l = 0; l < n; l++) d[l] = x[l] - y[l]; break;
            case IR_MUL: for (int l = 0; l < n; l++) d[l] = x[l] * y[l]; break;
            case IR_NEG: for (int l = 0; l < n; l++) d[l] = -x[l]; break;
            case IR_ABS: for (int l = 0; l < n; l++) d[l] = fabs(x[l]); break;
            case IR_LT:  for (int l = 0; l < n; l++) d[l] = (x[l] < y[l]) ? 1.0 : 0.0; break;
            case IR_EQ:  for (int l = 0; l < n; l++) d[l] = (x[l] == y[l]) ? 1.0 : 0.0; break;
            case IR_SIN: f1_trig_all(d, x, n, 0); break;
            case IR_COS: f1_trig_all(d, x, n, 1); break;
            default:     for (int l = 0; l < n; l++) d[l] = f1_op1(in.op, x[l], y[l]); break;
        }
    }
}

/* Instrucciones [s,e) solo en los carriles de la lista. */
static void f1_ir_list(const ir_insn *ins, int s, int e, double *reg, const int *idx, int k) {
    for (int i = s; i < e; i++) {
        const ir_insn in = ins[i];
        double *d = reg + (size_t)in.dst * F1_L;
        const double *x = reg + (size_t)in.a * F1_L;
        const double *y = reg + (size_t)in.b * F1_L;
        switch (in.op) {
            case IR_ADD: for (int q = 0; q < k; q++) { int l = idx[q]; d[l] = x[l] + y[l]; } break;
            case IR_SUB: for (int q = 0; q < k; q++) { int l = idx[q]; d[l] = x[l] - y[l]; } break;
            case IR_MUL: for (int q = 0; q < k; q++) { int l = idx[q]; d[l] = x[l] * y[l]; } break;
            case IR_NEG: for (int q = 0; q < k; q++) { int l = idx[q]; d[l] = -x[l]; } break;
            case IR_LT:  for (int q = 0; q < k; q++) { int l = idx[q]; d[l] = (x[l] < y[l]) ? 1.0 : 0.0; } break;
            case IR_SIN: for (int q = 0; q < k; q++) { int l = idx[q]; d[l] = f1_trig1(x[l], 0); } break;
            case IR_COS: for (int q = 0; q < k; q++) { int l = idx[q]; d[l] = f1_trig1(x[l], 1); } break;
            default:     for (int q = 0; q < k; q++) { int l = idx[q]; d[l] = f1_op1(in.op, x[l], y[l]); } break;
        }
    }
}

typedef struct f1_ws {
    double *reg;                    /* n_regs * F1_L */
    double *stk;                    /* F1_CHUNK * BP_PS_STACK_MAX */
    uint8_t *isb;
    int cap_regs;
} f1_ws;

typedef struct f1_lanes {
    uint8_t flg[BP_PS_SLOT_MAX][F1_L];
    double snapS[BP_PS_SLOT_MAX][F1_L];     /* estado */
    double snapC[BP_PS_SLOT_MAX][F1_L];     /* contadores */
    uint8_t snapF[BP_PS_SLOT_MAX][F1_L];    /* banderas de los huecos modificados */
    double tmp[BP_PS_SLOT_MAX][F1_L];
    uint8_t tmpf[BP_PS_SLOT_MAX][F1_L];
    /* Contador global de vueltas g: la vuelta del carril es g - (g al cargarlo). endg: g en que acaba;
     * snapg: g de la instantánea; nextg: g en que se renueva (UINT64_MAX sin Brent); pw: ventana. */
    uint64_t g;
    uint64_t endg[F1_L], snapg[F1_L], nextg[F1_L], pw[F1_L];
    uint8_t brent[F1_L];
    int px[F1_L];
} f1_lanes;

static void f1_lane_snap(const f1_seq *s, f1_lanes *L, const double *reg, int l) {
    for (int t = 0; t < s->n_state; t++) L->snapS[t][l] = reg[(size_t)s->state_slots[t] * F1_L + l];
    for (int c = 0; c < s->n_cnt; c++) L->snapC[c][l] = reg[(size_t)s->cnt_slots[c] * F1_L + l];
    for (int m = 0; m < s->n_mod; m++) L->snapF[m][l] = L->flg[s->mod_slots[m]][l];
}

static void f1_lane_load(const f1_seq *s, f1_lanes *L, double *reg, int l, int px,
                         const double *stk, const uint8_t *isb, int sp) {
    for (int j = 0; j < s->R; j++) {
        reg[(size_t)j * F1_L + l] = stk[sp - 1 - j];
        L->flg[j][l] = isb[sp - 1 - j];
    }
    L->px[l] = px;
    L->endg[l] = L->g + s->reps;
    L->snapg[l] = L->g;
    L->pw[l] = 1;
    L->nextg[l] = L->g + 1;
    L->brent[l] = 1;
    f1_lane_snap(s, L, reg, l);
}

static void f1_lane_store(const f1_seq *s, const f1_lanes *L, const double *reg, int l,
                          double *stk, uint8_t *isb, int sp) {
    for (int j = 0; j < s->R; j++) {
        stk[sp - 1 - j] = reg[(size_t)j * F1_L + l];
        isb[sp - 1 - j] = L->flg[j][l];
    }
}

static void f1_lane_move(const f1_seq *s, f1_lanes *L, double *reg, int dst, int src) {
    for (int j = 0; j < s->R; j++) {
        reg[(size_t)j * F1_L + dst] = reg[(size_t)j * F1_L + src];
        L->flg[j][dst] = L->flg[j][src];
    }
    for (int t = 0; t < s->n_state; t++) L->snapS[t][dst] = L->snapS[t][src];
    for (int c = 0; c < s->n_cnt; c++) L->snapC[c][dst] = L->snapC[c][src];
    for (int m = 0; m < s->n_mod; m++) L->snapF[m][dst] = L->snapF[m][src];
    L->endg[dst] = L->endg[src];
    L->snapg[dst] = L->snapg[src];
    L->nextg[dst] = L->nextg[src];
    L->pw[dst] = L->pw[src];
    L->brent[dst] = L->brent[src];
    L->px[dst] = L->px[src];
}

/* Brent encontró que el estado de la vuelta it es el de la vuelta it - lam: salto exacto. */
static void f1_lane_jump(const f1_seq *s, f1_lanes *L, double *reg, int l) {
    uint64_t rem = L->endg[l] - L->g;
    uint64_t lam = L->g - L->snapg[l];
    uint64_t full = rem / lam;
    const double lim = 9007199254740992.0;   /* 2^53 */
    bool ok = (double)rem < lim;
    double dc[BP_PS_SLOT_MAX];
    for (int c = 0; ok && c < s->n_cnt; c++) {
        double x = reg[(size_t)s->cnt_slots[c] * F1_L + l];
        dc[c] = x - L->snapC[c][l];
        if (dc[c] == 0.0) continue;
        if (!s->cnt_int[c] || !isfinite(x) || floor(x) != x || floor(dc[c]) != dc[c] ||
            fabs(x) + (double)rem * s->cnt_step[c] > lim) ok = false;
    }
    if (ok) {
        for (int c = 0; c < s->n_cnt; c++) {
            if (dc[c] == 0.0) continue;
            reg[(size_t)s->cnt_slots[c] * F1_L + l] += (double)full * dc[c];
        }
        L->endg[l] = L->g + (rem - full * lam);
    }
    L->brent[l] = 0;
    L->nextg[l] = UINT64_MAX;
}

/* Ejecuta el tramo para los puntos de la lista (pila de cada uno en ws). */
#if defined(KRIPTA_F2_BLOQUE) || defined(KRIPTA_F2_SONDA)
__attribute__((unused))
#endif
static void f1_run_seq(const f1_seq *s, f1_ws *ws, f1_lanes *L, const int *list, int nlist, const int *spv) {
    double *reg = ws->reg;
    for (int c = 0; c < s->n_consts; c++) {
        double v = s->consts[c];
        double *r = reg + (size_t)(s->R + c) * F1_L;
        for (int l = 0; l < F1_L; l++) r[l] = v;
    }
    int next = 0, nact = 0;
    L->g = 0;
    while (nact < F1_L && next < nlist) {
        int px = list[next++];
        f1_lane_load(s, L, reg, nact++, px, ws->stk + (size_t)px * BP_PS_STACK_MAX,
                     ws->isb + (size_t)px * BP_PS_STACK_MAX, spv[px]);
    }
    uint8_t fired[F1_L], cnd[F1_L], eqm[F1_L];
    int idx[F1_L];
    while (nact > 0) {
        memset(fired, 0, sizeof(fired));
        for (int r = 0; r < s->P; r++) {
            const f1_unit *u = &s->u[r];
            const double *cr = reg + (size_t)u->cond_reg * F1_L;
            int ntrue = 0;
            if (u->n_tr && F1B_FILTRO) {
                /* c < sin|cos(a)·sin|cos(b), c >= 0: falsa si alguna cota da <= c - 1e-7. */
                f1_ir_all(s->insns, u->pre0, u->preA, reg, nact);
                const double lim = u->sc_c - 1e-7;
                uint8_t keep[F1_L];
                memset(keep, 1, (size_t)nact);
                for (int t = 0; t < u->n_tr; t++) {
                    const double *ar = reg + (size_t)u->tr_reg[t] * F1_L;
                    const int cz = u->tr_cos[t];
                    for (int l = 0; l < nact; l++) keep[l] &= (uint8_t)(f1_trig_bound(ar[l], cz) > lim);
                }
                int k = 0;
                for (int l = 0; l < nact; l++) {
                    cnd[l] = 0;
                    idx[k] = l;
                    k += keep[l];
                }
                if (k > 0) {
                    f1_ir_list(s->insns, u->preA, u->post1, reg, idx, k);
                    for (int q = 0; q < k; q++) {
                        int l = idx[q];
                        cnd[l] = (cr[l] != 0.0);
                        ntrue += cnd[l];
                    }
                }
            } else if (u->sc) {
                f1_ir_all(s->insns, u->pre0, u->pre1, reg, nact);
                const double *pr = reg + (size_t)u->sc_reg * F1_L;
                int k = 0;
                for (int l = 0; l < nact; l++) {
                    cnd[l] = 0;
                    if (!(fabs(pr[l]) <= u->sc_c)) idx[k++] = l;
                }
                if (k > 0) {
                    f1_ir_list(s->insns, u->pre1, u->post1, reg, idx, k);
                    for (int q = 0; q < k; q++) {
                        int l = idx[q];
                        cnd[l] = (cr[l] != 0.0);
                        ntrue += cnd[l];
                    }
                }
            } else {
                f1_ir_all(s->insns, u->pre0, u->pre1, reg, nact);
                for (int l = 0; l < nact; l++) {
                    cnd[l] = (cr[l] != 0.0);
                    ntrue += cnd[l];
                }
            }
            if (ntrue == 0) continue;
            if (ntrue == nact) {
                /* Todos los carriles: bucles densos. */
                if (u->body1 > u->post1) f1_ir_all(s->insns, u->post1, u->body1, reg, nact);
                /* Los movimientos entre huecos (kind 1) pasan por tmp; los registros temporales
                 * (kind 0, >= R) no los pisa ninguna escritura de hueco y se copian directos. */
                for (int o = 0; o < u->n_out; o++) {
                    const f1_out *ou = &u->out[o];
                    if (!ou->kind) continue;
                    memcpy(L->tmp[o], reg + (size_t)ou->src * F1_L, (size_t)nact * sizeof(double));
                    memcpy(L->tmpf[o], L->flg[ou->src], (size_t)nact);
                }
                for (int o = 0; o < u->n_out; o++) {
                    const f1_out *ou = &u->out[o];
                    if (ou->kind) {
                        memcpy(reg + (size_t)ou->slot * F1_L, L->tmp[o], (size_t)nact * sizeof(double));
                        memcpy(L->flg[ou->slot], L->tmpf[o], (size_t)nact);
                    } else {
                        memcpy(reg + (size_t)ou->slot * F1_L, reg + (size_t)ou->src * F1_L, (size_t)nact * sizeof(double));
                        memset(L->flg[ou->slot], ou->flag, (size_t)nact);
                    }
                }
                for (int c = 0; c < s->n_cnt; c++) {
                    if (!u->cnt_on[c]) continue;
                    int j = s->cnt_slots[c];
                    double dlt = u->cnt_delta[c];
                    double *dst = reg + (size_t)j * F1_L;
                    for (int l = 0; l < nact; l++) dst[l] = dst[l] + dlt;
                    memset(L->flg[j], 0, (size_t)nact);
                }
                memset(fired, 1, (size_t)nact);
                continue;
            }
            int k = 0;
            for (int l = 0; l < nact; l++) if (cnd[l]) idx[k++] = l;
            if (u->body1 > u->post1) {
                if (k * 4 >= nact) f1_ir_all(s->insns, u->post1, u->body1, reg, nact);
                else f1_ir_list(s->insns, u->post1, u->body1, reg, idx, k);
            }
            for (int o = 0; o < u->n_out; o++) {
                const f1_out *ou = &u->out[o];
                const double *src = reg + (size_t)ou->src * F1_L;
                for (int q = 0; q < k; q++) {
                    int l = idx[q];
                    L->tmp[o][l] = src[l];
                    L->tmpf[o][l] = ou->kind ? L->flg[ou->src][l] : ou->flag;
                }
            }
            for (int o = 0; o < u->n_out; o++) {
                const f1_out *ou = &u->out[o];
                double *dst = reg + (size_t)ou->slot * F1_L;
                for (int q = 0; q < k; q++) {
                    int l = idx[q];
                    dst[l] = L->tmp[o][l];
                    L->flg[ou->slot][l] = L->tmpf[o][l];
                }
            }
            for (int c = 0; c < s->n_cnt; c++) {
                if (!u->cnt_on[c]) continue;
                int j = s->cnt_slots[c];
                double dlt = u->cnt_delta[c];
                double *dst = reg + (size_t)j * F1_L;
                for (int q = 0; q < k; q++) {
                    int l = idx[q];
                    dst[l] = dst[l] + dlt;
                    L->flg[j][l] = 0;
                }
            }
            for (int q = 0; q < k; q++) fired[idx[q]] = 1;
        }
        /* Igualdad de bits del estado con la instantánea de Brent, en todos los carriles a la vez
         * (+0 y -0 son distintos; un NaN solo es igual a sí mismo); las banderas de booleano, también. */
        memset(eqm, 1, (size_t)nact);
        for (int t = 0; t < s->n_state; t++) {
            const uint64_t *ai = (const uint64_t *)(const void *)(reg + (size_t)s->state_slots[t] * F1_L);
            const uint64_t *bi = (const uint64_t *)(const void *)L->snapS[t];
            for (int l = 0; l < nact; l++) eqm[l] &= (uint8_t)(ai[l] == bi[l]);
        }
        for (int m = 0; m < s->n_mod; m++) {
            const uint8_t *fa = L->flg[s->mod_slots[m]], *fb = L->snapF[m];
            for (int l = 0; l < nact; l++) eqm[l] &= (uint8_t)(fa[l] == fb[l]);
        }
        /* Máscaras por carril (vectorizables): fin, salto de Brent y renovación de la instantánea.
         * Los saltos (uno por carril y tramo como mucho) y los fines van uno a uno; las instantáneas,
         * en bloque con mezclas por máscara. */
        uint8_t spc[F1_L], snp[F1_L];
        const uint64_t g = ++L->g;
        int nspc = 0, nsnp = 0;
        for (int l = 0; l < nact; l++) {
            uint8_t fin = (uint8_t)((fired[l] == 0) | (g >= L->endg[l]));
            uint8_t jmp = (uint8_t)((fin ^ 1) & L->brent[l] & eqm[l]);
            uint8_t sn = (uint8_t)((fin ^ 1) & L->brent[l] & (eqm[l] ^ 1) & (g >= L->nextg[l]));
            spc[l] = (uint8_t)(fin | jmp);
            snp[l] = sn;
            nspc += spc[l];
            nsnp += sn;
        }
        if (nsnp > 0) {
            for (int t = 0; t < s->n_state; t++) {
                const double *a = reg + (size_t)s->state_slots[t] * F1_L;
                double *b = L->snapS[t];
                for (int l = 0; l < nact; l++) b[l] = snp[l] ? a[l] : b[l];
            }
            for (int c = 0; c < s->n_cnt; c++) {
                const double *a = reg + (size_t)s->cnt_slots[c] * F1_L;
                double *b = L->snapC[c];
                for (int l = 0; l < nact; l++) b[l] = snp[l] ? a[l] : b[l];
            }
            for (int m = 0; m < s->n_mod; m++) {
                const uint8_t *fa = L->flg[s->mod_slots[m]];
                uint8_t *fb = L->snapF[m];
                for (int l = 0; l < nact; l++) fb[l] = snp[l] ? fa[l] : fb[l];
            }
            for (int l = 0; l < nact; l++) {
                uint64_t pw = L->pw[l], npw = pw + (pw >> F1B_PWS) + 1;
                L->pw[l] = snp[l] ? npw : pw;
                L->snapg[l] = snp[l] ? g : L->snapg[l];
                L->nextg[l] = snp[l] ? g + npw : L->nextg[l];
            }
        }
        for (int l = nact - 1; nspc > 0 && l >= 0; l--) {
            if (!spc[l]) continue;
            nspc--;
            bool fin = !fired[l] || g >= L->endg[l];
            if (!fin) {
                f1_lane_jump(s, L, reg, l);
                fin = g >= L->endg[l];
            }
            if (!fin) continue;
            int px = L->px[l];
            f1_lane_store(s, L, reg, l, ws->stk + (size_t)px * BP_PS_STACK_MAX,
                          ws->isb + (size_t)px * BP_PS_STACK_MAX, spv[px]);
            if (next < nlist) {
                int np = list[next++];
                f1_lane_load(s, L, reg, l, np, ws->stk + (size_t)np * BP_PS_STACK_MAX,
                             ws->isb + (size_t)np * BP_PS_STACK_MAX, spv[np]);
            } else {
                if (l != nact - 1) f1_lane_move(s, L, reg, l, nact - 1);
                nact--;
            }
        }
    }
}

#if defined(KRIPTA_F2_BLOQUE) || defined(KRIPTA_F2_SONDA)
/* F2 (Kripta Studios, 2026-12-19; firmamento_f2/RESULTADO_F2.md). Mismo trabajo por vuelta que
 * f1_run_seq (el cuerpo de f2_vuelta y de f2_cierre es el suyo, copiado), con otro calendario:
 *  - KRIPTA_F2_BLOQUE=K: K vueltas seguidas (como mucho las que le queden al carril que menos tenga) y solo
 *    entonces fin, Brent, instantáneas y saltos. Exacto: si un carril no dispara ninguna condición en una
 *    vuelta, su estado ya no cambia y tampoco dispara en las siguientes (basta mirar la última); y si el
 *    estado de la vuelta g es el de la vuelta g - lam, el resto es periódico se compruebe en la vuelta que
 *    se compruebe. Cambia en qué vuelta se detecta el ciclo, no lo que vale.
 *  - KRIPTA_F2_SONDA: la primera vuelta de cada punto del tramo va en lotes de F1_L carriles sin bloques;
 *    los que acaban en ella salen, y los demás se guardan en su pila (exacto: es el estado del intérprete)
 *    con las vueltas que les faltan y siguen después en bloques. Si en un lote acaba menos de 1/4, se deja
 *    de sondear. Es lo que evita que los puntos que llegan ya convergidos hagan K vueltas en vez de 1.
 *  - KRIPTA_F2_ANGULO: en «c < sin|cos(a)·sin|cos(b)» (c >= 0), el filtro previo es un intervalo de ángulo en
 *    lugar de la cota polinómica: |sin x°| > c - 1e-7 solo si x mod 180 está en (th, 180 - th), con th =
 *    asin(c - 1e-7) en grados menos 1e-6 (cos: x + 90). Descarta un subconjunto de lo que descarta la cota (los
 *    carriles que quedan se calculan igual), así que el resultado no cambia; cuesta una reducción y dos
 *    comparaciones en vez de dos polinomios. Fuera de |x| <= 1e7, o con NaN, no descarta.
 *  - KRIPTA_F2_MEZCLA: cuando una condición se cumple en al menos 1/4 de los carriles pero no en todos (con
 *    bloques pasa a menudo: un carril que ya escapó sigue en el lote hasta el cierre), las salidas y los
 *    contadores se escriben por mezcla con máscara en lugar de carril a carril. */
#ifndef KRIPTA_F2_BLOQUE
#define KRIPTA_F2_BLOQUE 1
#endif
#ifndef F2_SONDA_MIN
#define F2_SONDA_MIN (2 * F1_L)   /* puntos mínimos del tramo para sondear (el fuzz lo baja a 1) */
#endif

#if defined(KRIPTA_F2_ANGULO)
/* Ángulo límite (grados) del filtro de KRIPTA_F2_ANGULO para la constante c de la condición. */
static double f2_angulo_lim(double c) {
    double v = c - 1e-7;
    if (!(v > 0.0)) return -1.0;           /* no descarta nada */
    if (v >= 1.0) return 90.0;             /* |sin| <= 1 < c: siempre falsa */
    return asin(v) * (180.0 / 3.14159265358979323846) - 1e-6;
}
/* keep[l] &= el ángulo x[l] (grados; cos: +90) puede dar |sin| > c - 1e-7. */
static void f2_angulo_keep(uint8_t *restrict keep, const double *restrict x, int n, int cos_, double th) {
    const double off = cos_ ? 90.0 : 0.0, hi = 180.0 - th;
    for (int l = 0; l < n; l++) {
        double a = x[l] + off;
        double r = a - 180.0 * floor(a * (1.0 / 180.0));
        int fuera = (r <= th) | (r >= hi);
        int ok = fabs(a) <= 1e7;            /* NaN: falso, no descarta */
        keep[l] &= (uint8_t)!(fuera & ok);
    }
}
#endif

static void f2_vuelta(const f1_seq *s, f1_lanes *L, double *reg, int nact, uint8_t *fired) {
    uint8_t cnd[F1_L];
    int idx[F1_L];
    memset(fired, 0, F1_L);
    for (int r = 0; r < s->P; r++) {
        const f1_unit *u = &s->u[r];
        const double *cr = reg + (size_t)u->cond_reg * F1_L;
        int ntrue = 0;
        if (u->n_tr && F1B_FILTRO) {
            /* c < sin|cos(a)·sin|cos(b), c >= 0: falsa si alguna cota da <= c - 1e-7. */
            f1_ir_all(s->insns, u->pre0, u->preA, reg, nact);
            const double lim = u->sc_c - 1e-7;
            uint8_t keep[F1_L];
            memset(keep, 1, (size_t)nact);
#if defined(KRIPTA_F2_ANGULO)
            (void)lim;
            const double th = f2_angulo_lim(u->sc_c);
            for (int t = 0; t < u->n_tr; t++)
                f2_angulo_keep(keep, reg + (size_t)u->tr_reg[t] * F1_L, nact, u->tr_cos[t], th);
#else
            for (int t = 0; t < u->n_tr; t++) {
                const double *ar = reg + (size_t)u->tr_reg[t] * F1_L;
                const int cz = u->tr_cos[t];
                for (int l = 0; l < nact; l++) keep[l] &= (uint8_t)(f1_trig_bound(ar[l], cz) > lim);
            }
#endif
            int k = 0;
            for (int l = 0; l < nact; l++) {
                cnd[l] = 0;
                idx[k] = l;
                k += keep[l];
            }
            if (k > 0) {
                f1_ir_list(s->insns, u->preA, u->post1, reg, idx, k);
                for (int q = 0; q < k; q++) {
                    int l = idx[q];
                    cnd[l] = (cr[l] != 0.0);
                    ntrue += cnd[l];
                }
            }
        } else if (u->sc) {
            f1_ir_all(s->insns, u->pre0, u->pre1, reg, nact);
            const double *pr = reg + (size_t)u->sc_reg * F1_L;
            int k = 0;
            for (int l = 0; l < nact; l++) {
                cnd[l] = 0;
                if (!(fabs(pr[l]) <= u->sc_c)) idx[k++] = l;
            }
            if (k > 0) {
                f1_ir_list(s->insns, u->pre1, u->post1, reg, idx, k);
                for (int q = 0; q < k; q++) {
                    int l = idx[q];
                    cnd[l] = (cr[l] != 0.0);
                    ntrue += cnd[l];
                }
            }
        } else {
            f1_ir_all(s->insns, u->pre0, u->pre1, reg, nact);
            for (int l = 0; l < nact; l++) {
                cnd[l] = (cr[l] != 0.0);
                ntrue += cnd[l];
            }
        }
        if (ntrue == 0) continue;
        if (ntrue == nact) {
            /* Todos los carriles: bucles densos. */
            if (u->body1 > u->post1) f1_ir_all(s->insns, u->post1, u->body1, reg, nact);
            /* Los movimientos entre huecos (kind 1) pasan por tmp; los registros temporales
             * (kind 0, >= R) no los pisa ninguna escritura de hueco y se copian directos. */
            for (int o = 0; o < u->n_out; o++) {
                const f1_out *ou = &u->out[o];
                if (!ou->kind) continue;
                memcpy(L->tmp[o], reg + (size_t)ou->src * F1_L, (size_t)nact * sizeof(double));
                memcpy(L->tmpf[o], L->flg[ou->src], (size_t)nact);
            }
            for (int o = 0; o < u->n_out; o++) {
                const f1_out *ou = &u->out[o];
                if (ou->kind) {
                    memcpy(reg + (size_t)ou->slot * F1_L, L->tmp[o], (size_t)nact * sizeof(double));
                    memcpy(L->flg[ou->slot], L->tmpf[o], (size_t)nact);
                } else {
                    memcpy(reg + (size_t)ou->slot * F1_L, reg + (size_t)ou->src * F1_L, (size_t)nact * sizeof(double));
                    memset(L->flg[ou->slot], ou->flag, (size_t)nact);
                }
            }
            for (int c = 0; c < s->n_cnt; c++) {
                if (!u->cnt_on[c]) continue;
                int j = s->cnt_slots[c];
                double dlt = u->cnt_delta[c];
                double *dst = reg + (size_t)j * F1_L;
                for (int l = 0; l < nact; l++) dst[l] = dst[l] + dlt;
                memset(L->flg[j], 0, (size_t)nact);
            }
            memset(fired, 1, (size_t)nact);
            continue;
        }
        int k = 0;
        for (int l = 0; l < nact; l++) if (cnd[l]) idx[k++] = l;
        if (u->body1 > u->post1) {
            if (k * 4 >= nact) f1_ir_all(s->insns, u->post1, u->body1, reg, nact);
            else f1_ir_list(s->insns, u->post1, u->body1, reg, idx, k);
        }
#if defined(KRIPTA_F2_MEZCLA)
        if (k * 4 >= nact) {
            /* F2_MEZCLA: con muchos carriles, salidas y contadores por mezcla con máscara (vectorizable) en vez de
             * listas de índices. Mismos valores: los carriles sin condición conservan los suyos (el contador
             * se escribe c ? x + d : x, que conserva -0). */
            for (int o = 0; o < u->n_out; o++) {
                const f1_out *ou = &u->out[o];
                if (!ou->kind) continue;
                memcpy(L->tmp[o], reg + (size_t)ou->src * F1_L, (size_t)nact * sizeof(double));
                memcpy(L->tmpf[o], L->flg[ou->src], (size_t)nact);
            }
            for (int o = 0; o < u->n_out; o++) {
                const f1_out *ou = &u->out[o];
                double *restrict dst = reg + (size_t)ou->slot * F1_L;
                uint8_t *restrict fd = L->flg[ou->slot];
                const double *src = ou->kind ? L->tmp[o] : reg + (size_t)ou->src * F1_L;
                if (ou->kind) {
                    const uint8_t *fs = L->tmpf[o];
                    for (int l = 0; l < nact; l++) {
                        dst[l] = cnd[l] ? src[l] : dst[l];
                        fd[l] = cnd[l] ? fs[l] : fd[l];
                    }
                } else {
                    const uint8_t fl = ou->flag;
                    for (int l = 0; l < nact; l++) {
                        dst[l] = cnd[l] ? src[l] : dst[l];
                        fd[l] = cnd[l] ? fl : fd[l];
                    }
                }
            }
            for (int c = 0; c < s->n_cnt; c++) {
                if (!u->cnt_on[c]) continue;
                int j = s->cnt_slots[c];
                double dlt = u->cnt_delta[c];
                double *restrict dst = reg + (size_t)j * F1_L;
                uint8_t *restrict fd = L->flg[j];
                for (int l = 0; l < nact; l++) {
                    dst[l] = cnd[l] ? dst[l] + dlt : dst[l];
                    fd[l] = cnd[l] ? 0 : fd[l];
                }
            }
            for (int l = 0; l < nact; l++) fired[l] |= cnd[l];
            continue;
        }
#endif
        for (int o = 0; o < u->n_out; o++) {
            const f1_out *ou = &u->out[o];
            const double *src = reg + (size_t)ou->src * F1_L;
            for (int q = 0; q < k; q++) {
                int l = idx[q];
                L->tmp[o][l] = src[l];
                L->tmpf[o][l] = ou->kind ? L->flg[ou->src][l] : ou->flag;
            }
        }
        for (int o = 0; o < u->n_out; o++) {
            const f1_out *ou = &u->out[o];
            double *dst = reg + (size_t)ou->slot * F1_L;
            for (int q = 0; q < k; q++) {
                int l = idx[q];
                dst[l] = L->tmp[o][l];
                L->flg[ou->slot][l] = L->tmpf[o][l];
            }
        }
        for (int c = 0; c < s->n_cnt; c++) {
            if (!u->cnt_on[c]) continue;
            int j = s->cnt_slots[c];
            double dlt = u->cnt_delta[c];
            double *dst = reg + (size_t)j * F1_L;
            for (int q = 0; q < k; q++) {
                int l = idx[q];
                dst[l] = dst[l] + dlt;
                L->flg[j][l] = 0;
            }
        }
        for (int q = 0; q < k; q++) fired[idx[q]] = 1;
    }
}

/* Fin de un bloque de kb vueltas: igualdad, máscaras, instantáneas y saltos. fin[l]: el carril acabó. */
static int f2_cierre(const f1_seq *s, f1_lanes *L, double *reg, int nact, uint64_t kb,
                     const uint8_t *fired, uint8_t *fin_out) {
    uint8_t eqm[F1_L];
    /* Igualdad de bits (R2: sin tolerancia), como en f1_run_seq. */
    memset(eqm, 1, (size_t)nact);
    for (int t = 0; t < s->n_state; t++) {
        const uint64_t *ai = (const uint64_t *)(const void *)(reg + (size_t)s->state_slots[t] * F1_L);
        const uint64_t *bi = (const uint64_t *)(const void *)L->snapS[t];
        for (int l = 0; l < nact; l++) eqm[l] &= (uint8_t)(ai[l] == bi[l]);
    }
    for (int m = 0; m < s->n_mod; m++) {
        const uint8_t *fa = L->flg[s->mod_slots[m]], *fb = L->snapF[m];
        for (int l = 0; l < nact; l++) eqm[l] &= (uint8_t)(fa[l] == fb[l]);
    }
    /* Máscaras por carril (vectorizables): fin, salto de Brent y renovación de la instantánea.
     * Los saltos (uno por carril y tramo como mucho) y los fines van uno a uno; las instantáneas,
     * en bloque con mezclas por máscara. */
    uint8_t spc[F1_L], snp[F1_L];
    const uint64_t g = (L->g += kb);
    int nspc = 0, nsnp = 0;
    for (int l = 0; l < nact; l++) {
        uint8_t fin = (uint8_t)((fired[l] == 0) | (g >= L->endg[l]));
        uint8_t jmp = (uint8_t)((fin ^ 1) & L->brent[l] & eqm[l]);
        uint8_t sn = (uint8_t)((fin ^ 1) & L->brent[l] & (eqm[l] ^ 1) & (g >= L->nextg[l]));
        spc[l] = (uint8_t)(fin | jmp);
        snp[l] = sn;
        nspc += spc[l];
        nsnp += sn;
    }
    if (nsnp > 0) {
        for (int t = 0; t < s->n_state; t++) {
            const double *a = reg + (size_t)s->state_slots[t] * F1_L;
            double *b = L->snapS[t];
            for (int l = 0; l < nact; l++) b[l] = snp[l] ? a[l] : b[l];
        }
        for (int c = 0; c < s->n_cnt; c++) {
            const double *a = reg + (size_t)s->cnt_slots[c] * F1_L;
            double *b = L->snapC[c];
            for (int l = 0; l < nact; l++) b[l] = snp[l] ? a[l] : b[l];
        }
        for (int m = 0; m < s->n_mod; m++) {
            const uint8_t *fa = L->flg[s->mod_slots[m]];
            uint8_t *fb = L->snapF[m];
            for (int l = 0; l < nact; l++) fb[l] = snp[l] ? fa[l] : fb[l];
        }
        for (int l = 0; l < nact; l++) {
            uint64_t pw = L->pw[l], npw = pw + (pw >> F1B_PWS) + 1;
            L->pw[l] = snp[l] ? npw : pw;
            L->snapg[l] = snp[l] ? g : L->snapg[l];
            L->nextg[l] = snp[l] ? g + npw : L->nextg[l];
        }
    }
    if (nspc == 0) {
        memset(fin_out, 0, (size_t)nact);
        return 0;
    }
    int nfin = 0;
    for (int l = 0; l < nact; l++) {
        uint8_t fin = 0;
        if (spc[l]) {
            fin = (uint8_t)(!fired[l] || g >= L->endg[l]);
            if (!fin) {
                f1_lane_jump(s, L, reg, l);
                fin = (uint8_t)(g >= L->endg[l]);
            }
        }
        fin_out[l] = fin;
        nfin += fin;
    }
    return nfin;
}

static void f2_lane_load(const f1_seq *s, f1_lanes *L, f1_ws *ws, int l, int px, const int *spv, const uint64_t *rem) {
    f1_lane_load(s, L, ws->reg, l, px, ws->stk + (size_t)px * BP_PS_STACK_MAX,
                 ws->isb + (size_t)px * BP_PS_STACK_MAX, spv[px]);
    if (rem) L->endg[l] = L->g + rem[px];
}

#if defined(KRIPTA_R2_JIT) && BP_PS_HAVE_JIT_A64
/* R2_JIT (Kripta Studios, empaque_e1, 2026-12-19). JIT ARM64 (NEON, 2 carriles por registro) de las kb vueltas
 * de un bloque F2. Hace lo mismo que kb llamadas a f2_vuelta, carril a carril y con las mismas operaciones IEEE
 * (sin FMA; LT y EQ dan 1.0 o +0.0; la condición es «valor != 0»), con el estado en registros: por cada par de
 * carriles carga los huecos, hace kb vueltas y los guarda. Salidas y contadores se mezclan con la máscara de la
 * condición (BIT), que es lo que hace el intérprete escribiendo solo los carriles con la condición cierta
 * (contador: c ? x + d : x). «fired» es el de la última vuelta, como en f2_vuelta.
 * Unidades admitidas: aritmética simple (ADD SUB MUL NEG ABS LT EQ) sin atajo sc; y unidades trampa (n_tr,
 * «c < sin|cos(a)·sin|cos(b)») cuya parte previa (pre0..preA) es aritmética simple: el JIT calcula la cota de
 * ángulo de F2_ANGULO (las mismas operaciones que f2_angulo_keep) y, si algún carril del par la pasa, llama al
 * intérprete (f1_ir_list de preA..post1, el mismo código que f2_vuelta) para esos carriles. La cota solo
 * descarta carriles donde la condición es falsa (por eso la condición sale igual aunque la cota no fuese la
 * misma bit a bit), así que la condición es exacta.
 * Salidas a temporales o constantes con bandera 0; las banderas de los huecos no se tocan: el JIT solo corre si las banderas
 * de los huecos modificados son 0 en todos los carriles activos (si no, f2_vuelta).
 * Al compilar se compara con el intérprete (f1_ir_list carril a carril, sin cota) en 16 carriles y 7 vueltas;
 * si algo no coincide bit a bit, no se usa. Memoria MAP_JIT en macOS (W^X por hilo); mmap + mprotect en Linux. */
static bool r2_jit_op_ok(ir_op op) {
    switch (op) {
        case IR_ADD: case IR_SUB: case IR_MUL: case IR_NEG: case IR_ABS: case IR_LT: case IR_EQ: return true;
        default: return false;
    }
}

typedef void (*r2_jit_fn)(double *reg, int64_t npares, int64_t kb, uint64_t *fired, const f1_seq *s);

static void r2_a64_bit(a64_buf *j, int d, int n, int m) { a64_emit(j, 0x6EA01C00u | ((uint32_t)m << 16) | ((uint32_t)n << 5) | (uint32_t)d); }
static void r2_a64_not(a64_buf *j, int d, int n) { a64_emit(j, 0x6E205800u | ((uint32_t)n << 5) | (uint32_t)d); }
static void r2_a64_fcmeq0(a64_buf *j, int d, int n) { a64_emit(j, 0x4EE0D800u | ((uint32_t)n << 5) | (uint32_t)d); }
static void r2_a64_fcvtzs(a64_buf *j, int d, int n) { a64_emit(j, 0x4EE1B800u | ((uint32_t)n << 5) | (uint32_t)d); }
static void r2_a64_frintm(a64_buf *j, int d, int n) { a64_emit(j, 0x4E619800u | ((uint32_t)n << 5) | (uint32_t)d); }
static void r2_a64_ldr_x(a64_buf *j, int t, int n, int off) { a64_emit(j, 0xF9400000u | (((uint32_t)off >> 3) << 10) | ((uint32_t)n << 5) | (uint32_t)t); }

/* Intérprete para los carriles del par con la cota pasada (m0, m1 != 0): lo mismo que hace f2_vuelta. */
static void r2_jit_cb(const f1_seq *s, int64_t r, double *base, uint64_t m0, uint64_t m1) {
    int idx[2], k = 0;
    if (m0) idx[k++] = 0;
    if (m1) idx[k++] = 1;
    f1_ir_list(s->insns, s->u[r].preA, s->u[r].post1, base, idx, k);
}

static bool r2_es_trampa(const f1_unit *u) {
#if defined(KRIPTA_F2_ANGULO)
    return u->n_tr && F1B_FILTRO;
#else
    (void)u;
    return false;
#endif
}

/* Unidades admitidas; operandos definidos antes en la misma unidad (o huecos y constantes). */
static bool r2_jit_apto(const f1_seq *s) {
    const int RC = s->R + s->n_consts;
    if (s->n_regs > 63 || s->P > F1_PMAX) return false;
    int def[64];
    for (int r = 0; r < s->P; r++) {
        const f1_unit *u = &s->u[r];
        const bool tr = r2_es_trampa(u);
        if (u->n_tr && !tr) return false;
        if (!tr && u->sc) return false;
        if (!(u->pre0 <= u->post1 && u->post1 <= u->body1 && u->body1 <= s->n_insns)) return false;
        if (tr && !(u->pre0 <= u->preA && u->preA < u->post1)) return false;
        for (int i = 0; i < s->n_regs; i++) def[i] = i < RC;
        for (int i = u->pre0; i < u->body1; i++) {
            const ir_insn *in = &s->insns[i];
            const bool interp = tr && i >= u->preA && i < u->post1;
            if (!interp && !r2_jit_op_ok(in->op)) return false;
            if (in->dst >= s->n_regs || in->dst < RC) return false;
            if (!interp) {
                if (in->a >= s->n_regs || !def[in->a]) return false;
                if (in->op != IR_NEG && in->op != IR_ABS && (in->b >= s->n_regs || !def[in->b])) return false;
            }
            def[in->dst] = 1;
        }
        if (u->cond_reg < 0 || u->cond_reg >= s->n_regs || !def[u->cond_reg]) return false;
        if (tr) {
            if (u->cond_reg < RC) return false;
            for (int t = 0; t < u->n_tr; t++) {
                int a = u->tr_reg[t];
                if (a < 0 || a >= s->n_regs) return false;
                bool ok = a < RC;
                for (int i = u->pre0; i < u->preA; i++) ok |= s->insns[i].dst == a;
                if (!ok) return false;
            }
        }
        for (int o = 0; o < u->n_out; o++) {
            const f1_out *ou = &u->out[o];
            if (ou->kind != 0 || ou->flag != 0 || ou->slot < 0 || ou->slot >= s->R || ou->src < s->R ||
                ou->src >= s->n_regs || !def[ou->src]) return false;
        }
    }
    for (int c = 0; c < s->n_cnt; c++) if (s->cnt_slots[c] < 0 || s->cnt_slots[c] >= s->R) return false;
    return true;
}

/* Registros: los 32 (v8..v15 se guardan en el prólogo). W pares de carriles por vuelta del bucle (W = 2: dos
 * pares independientes intercalados, para que la ejecución fuera de orden solape sus cadenas). Huecos de cada
 * par y constantes, fijos; temporales de cada unidad por intervalos de vida, compartidos entre los pares (el
 * renombrado de registros los separa). Pila: [0] x30, [8] s, [16..96) x0-x6, x9-x11 en la llamada,
 * [128..640) los 32 registros V en la llamada, [640..768) q8..q15 del llamante. */
#define R2_NV 32
#define R2_FR 768
static void *r2_jit_emitir(const f1_seq *s, int W, size_t *cap_out) {
    static const int libres[R2_NV] = {0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
                                      8, 9, 10, 11, 12, 13, 14, 15};
    const int RC = s->R + s->n_consts;
    if (W < 1 || W > 2) return NULL;
    int nl = 0;
    int loc[64], locS[2][64];
    for (int i = 0; i < 64; i++) loc[i] = locS[0][i] = locS[1][i] = -1;
    for (int i = 0; i < RC; i++) {
        if (i < s->R) {
            for (int h = 0; h < W; h++) {
                if (nl >= R2_NV) return NULL;
                locS[h][i] = libres[nl++];
            }
            loc[i] = locS[0][i];
        } else {
            if (nl >= R2_NV) return NULL;
            loc[i] = locS[0][i] = locS[1][i] = libres[nl++];
        }
    }
    if (nl + 8 + W > R2_NV) return NULL;
    const int vm = libres[nl++], vone = libres[nl++], vt = libres[nl++];
    int vfh[2];
    for (int h = 0; h < W; h++) vfh[h] = libres[nl++];
    const int s1 = libres[nl++], s2 = libres[nl++], s3 = libres[nl++], s4 = libres[nl++], s5 = libres[nl++];
    /* Literales (16 bytes cada uno, duplicados): 1.0, deltas, y por unidad trampa 0|90, 1/180, 180, th, hi, 1e7;
     * al final, de 8 bytes en un hueco de 16, r2_jit_cb. s llega en x4 y se guarda en la pila. */
    double lit[4 + 2 * BP_PS_SLOT_MAX + 15 * F1_PMAX];
    int nlit = 0;
    lit[nlit++] = 1.0;
    int dreg[F1_PMAX][BP_PS_SLOT_MAX];
    int dlit[BP_PS_SLOT_MAX], dv[BP_PS_SLOT_MAX], nd = 0;
    for (int r = 0; r < s->P; r++) {
        for (int c = 0; c < s->n_cnt; c++) {
            dreg[r][c] = -1;
            if (!s->u[r].cnt_on[c]) continue;
            double d = s->u[r].cnt_delta[c];
            int k = 0;
            while (k < nd && memcmp(&lit[dlit[k]], &d, sizeof d) != 0) k++;
            if (k == nd) {
                if (nl >= R2_NV) return NULL;
                dlit[nd] = nlit;
                lit[nlit++] = d;
                dv[nd++] = libres[nl++];
            }
            dreg[r][c] = dv[k];
        }
    }
    const int nfijo = nl;
    int trlit[F1_PMAX];
    for (int r = 0; r < s->P; r++) {
        const f1_unit *u = &s->u[r];
        if (!r2_es_trampa(u)) continue;
#if defined(KRIPTA_F2_ANGULO)
        const double th = f2_angulo_lim(u->sc_c);
#else
        const double th = -1.0;
#endif
        (void)th;
        trlit[r] = nlit;
        for (int t = 0; t < u->n_tr; t++) {
            lit[nlit++] = u->tr_cos[t] ? 90.0 : 0.0;
            lit[nlit++] = 1.0 / 180.0;
            lit[nlit++] = 180.0;
            lit[nlit++] = 1e7;
            lit[nlit++] = 90.0;
            lit[nlit++] = 3.14159265358979323846 / 180.0;
        }
        lit[nlit++] = 0.5;
        lit[nlit++] = 1.0 / 24.0;
        lit[nlit++] = u->sc_c - 1e-7;
    }
    const int SLOT = F1_L * (int)sizeof(double);
    if (s->n_regs * SLOT > 65520 || (nlit + 1) * 16 > 32000) return NULL;
    /* Temporales por unidad: posición de definición y último uso (en una unidad trampa, lo de preA..post1 cuenta
     * en preA: la llamada lee y escribe en memoria). */
    int vtmp[F1_PMAX][64];
    for (int r = 0; r < s->P; r++) {
        const f1_unit *u = &s->u[r];
        const bool tr = r2_es_trampa(u);
        int ini[64], fin[64];
        for (int i = 0; i < 64; i++) { ini[i] = INT32_MAX; fin[i] = -1; vtmp[r][i] = -1; }
        for (int i = u->pre0; i < u->body1; i++) {
            const ir_insn *in = &s->insns[i];
            const bool interp = tr && i >= u->preA && i < u->post1;
            int p = interp ? u->preA : i;
            if (!interp) {
                if (in->a >= RC && fin[in->a] < p) fin[in->a] = p;
                if (in->op != IR_NEG && in->op != IR_ABS && in->b >= RC && fin[in->b] < p) fin[in->b] = p;
            } else {
                /* la llamada lee de memoria lo calculado antes */
                if (in->a < 64 && in->a >= RC && ini[in->a] < u->preA && fin[in->a] < p) fin[in->a] = p;
                if (in->b < 64 && in->b >= RC && ini[in->b] < u->preA && fin[in->b] < p) fin[in->b] = p;
            }
            if (ini[in->dst] == INT32_MAX) ini[in->dst] = p;
        }
        if (tr) {
            for (int t = 0; t < u->n_tr; t++) if (u->tr_reg[t] >= RC && fin[u->tr_reg[t]] < u->preA) fin[u->tr_reg[t]] = u->preA;
        }
        if (fin[u->cond_reg] < u->post1) fin[u->cond_reg] = u->post1;
        for (int o = 0; o < u->n_out; o++) if (fin[u->out[o].src] < u->body1) fin[u->out[o].src] = u->body1;
        /* lo calculado por la llamada y sin uso después no necesita registro */
        int libre_hasta[R2_NV];
        for (int k = 0; k < R2_NV; k++) libre_hasta[k] = -1;
        for (int p = u->pre0; p <= u->body1; p++) {
            for (int t = RC; t < s->n_regs; t++) {
                if (ini[t] != p) continue;
                if (tr && p == u->preA && fin[t] <= u->preA && ini[t] == u->preA) continue;
                int e = fin[t] < 0 ? p : fin[t];
                int k = nfijo;
                while (k < R2_NV && libre_hasta[k] >= p) k++;
                if (k >= R2_NV) return NULL;
                libre_hasta[k] = e;
                vtmp[r][t] = libres[k];
            }
        }
    }
    size_t cap = ((size_t)W * ((size_t)s->n_insns * 16u + (size_t)s->P * 1024u + (size_t)s->n_regs * 16u) + (size_t)nlit * 16u + 16384u + 4095u) & ~(size_t)4095u;
#ifdef __APPLE__
    void *code = mmap(NULL, cap, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
#else
    void *code = mmap(NULL, cap, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
    if (code == MAP_FAILED) return NULL;
#ifdef __APPLE__
    pthread_jit_write_protect_np(0);
#endif
    a64_buf jb = {(uint32_t *)code, 0, cap / sizeof(uint32_t), false};
    a64_buf *j = &jb;
    a64_emit(j, 0xD10003FFu | ((uint32_t)R2_FR << 10));   /* sub sp, sp, #FR */
    a64_emit(j, 0xF90003FEu);                              /* str x30, [sp] */
    for (int k = 8; k < 16; k += 2) a64_stp_q(j, k, k + 1, 31, 640 + 16 * (k - 8));
    size_t adr_at = j->len;
    a64_emit(j, 0x10000009u);                              /* adr x9, literales (se parchea) */
    for (int c = 0; c < s->n_consts; c++) a64_ldr_q(j, loc[s->R + c], 0, (s->R + c) * SLOT);
    a64_ldr_q(j, vone, 9, 0);
    for (int k = 0; k < nd; k++) a64_ldr_q(j, dv[k], 9, 16 * dlit[k]);
    a64_emit(j, 0xF90007E4u);   /* str x4 (s), [sp, #8] */
    a64_emit(j, 0xD2800004u);   /* mov x4, #0: desplazamiento del par (bytes) */
    size_t lazo_par = j->len;
    size_t cbz_fin = j->len;
    a64_emit(j, 0xF100003Fu);   /* cmp x1, #0 */
    a64_emit(j, 0x5400000Du);   /* b.le fin */
    a64_emit(j, 0x8B040005u);   /* add x5, x0, x4 */
    a64_emit(j, 0x910040AAu);   /* add x10, x5, #16: segundo par */
    static const int xb[2] = {5, 10};
    for (int h = 0; h < W; h++)
        for (int q = 0; q < s->R; q++) a64_ldr_q(j, locS[h][q], xb[h], q * SLOT);
    a64_emit(j, 0xAA0203E6u);   /* mov x6, x2 */
    size_t lazo_k = j->len;
    for (int h = 0; h < W; h++)
    for (int r = 0; r < s->P; r++) {
        const f1_unit *u = &s->u[r];
        const bool tr = r2_es_trampa(u);
        const int vf = vfh[h], xp = xb[h];
        int L2[64];
        for (int i = 0; i < 64; i++) L2[i] = i < RC ? locS[h][i] : vtmp[r][i];
        int mask_listo = 0;
        size_t cbz_salta = SIZE_MAX;
        if (r == 0) a64_emit(j, 0x6F00E400u | (uint32_t)vf);   /* movi vf, #0 */
        for (int i = u->pre0; i < u->body1; i++) {
            if (tr && i == u->preA) {
                /* Cota exacta por trampa (seno en grados; cos: +90). a = x + off, k = floor(a/180), r = a - 180k,
                 * d = |r - 90|·π/180, z = d²: |sin| <= U = 1 - z/2 + z²/24 (cos d <= 1 - d²/2 + d⁴/24 para todo d).
                 * Se descarta el carril si |a| <= 1e7 en las trampas y U0·U1 <= c - 1e-7 (n_tr 1: U0 <= c - 1e-7,
                 * pues T² <= |T|), o, con dos factores y c - 1e-7 > 0, si sus signos ((-1)^k) son distintos:
                 * entonces T0·T1 <= 0 < c, salvo un factor de módulo < 1e-10 (argumento en un múltiplo de 180,
                 * donde el signo calculado puede no ser el de k), y ahí T0·T1 < 1e-10 < c también. Los errores de
                 * redondeo de U y de r (|a| <= 1e7: < 1e-9) quedan muy por debajo del margen 1e-7. */
                {
                    const int b0 = 16 * trlit[r], bt = b0 + 16 * 6 * u->n_tr;
                    for (int t = 0; t < u->n_tr; t++) {
                        int b = b0 + 16 * 6 * t;
                        a64_ldr_q(j, vt, 9, b);
                        a64_fadd(j, s1, L2[u->tr_reg[t]], vt);
                        a64_ldr_q(j, vt, 9, b + 16);
                        a64_fmul(j, s2, s1, vt);
                        r2_a64_frintm(j, s2, s2);
                        r2_a64_fcvtzs(j, t == 0 ? s5 : s3, s2);
                        a64_ldr_q(j, vt, 9, b + 32);
                        a64_fmul(j, s2, s2, vt);
                        a64_fsub(j, s2, s1, s2);
                        a64_fabs(j, s1, s1);
                        a64_ldr_q(j, vt, 9, b + 48);
                        a64_fcmge(j, s1, vt, s1);
                        if (t == 0) a64_vmov(j, vm, s1); else a64_andv(j, vm, vm, s1);
                        a64_ldr_q(j, vt, 9, b + 64);
                        a64_fsub(j, s2, s2, vt);
                        a64_fabs(j, s2, s2);
                        a64_ldr_q(j, vt, 9, b + 80);
                        a64_fmul(j, s2, s2, vt);
                        a64_fmul(j, s2, s2, s2);
                        a64_ldr_q(j, vt, 9, bt + 16);
                        a64_fmul(j, s1, s2, vt);
                        a64_fmul(j, s1, s1, s2);
                        a64_ldr_q(j, vt, 9, bt);
                        a64_fmul(j, s2, s2, vt);
                        a64_fsub(j, s2, vone, s2);
                        a64_fadd(j, s2, s2, s1);
                        if (t == 0) a64_vmov(j, s4, s2); else a64_fmul(j, s4, s4, s2);
                    }
                    a64_ldr_q(j, vt, 9, bt + 32);
                    a64_fcmgt(j, s1, s4, vt);
                    if (u->n_tr == 2 && u->sc_c - 1e-7 > 0.0) {
                        a64_eorv(j, s3, s5, s3);
                        a64_emit(j, 0x4F7F5400u | ((uint32_t)s3 << 5) | (uint32_t)s3);   /* shl s3.2d, #63 */
                        a64_emit(j, 0x4F410400u | ((uint32_t)s3 << 5) | (uint32_t)s3);   /* sshr s3.2d, #63 */
                        a64_bicv(j, s1, s1, s3);
                    }
                    a64_bicv(j, vm, vm, s1);   /* descartar */
                    r2_a64_not(j, vm, vm);     /* quedan */
                }
                a64_addp_2d(j, s1, vm);
                a64_emit(j, 0x9E660000u | ((uint32_t)s1 << 5) | 7u);   /* fmov x7, d(s1) */
                /* Sin carriles que pasen la cota (lo normal) se salta hasta el final de la unidad: así el estado no
                 * depende por datos de la cota (la rama se predice) y la cadena de la vuelta es solo la aritmética. */
                cbz_salta = j->len;
                a64_emit(j, 0xB4000007u);                               /* cbz x7, fin de la unidad */
                a64_stp_x(j, 0, 1, 31, 16);
                a64_stp_x(j, 2, 3, 31, 32);
                a64_stp_x(j, 4, 5, 31, 48);
                a64_stp_x(j, 6, 9, 31, 64);
                a64_stp_x(j, 10, 11, 31, 80);
                for (int k = 0; k < R2_NV; k += 2) a64_stp_q(j, libres[k], libres[k + 1], 31, 128 + 16 * k);
                for (int q = 0; q < s->R; q++) a64_str_q(j, L2[q], xp, q * SLOT);
                for (int t = RC; t < s->n_regs; t++)
                    if (L2[t] >= 0) {
                        /* temporales vivos calculados antes de preA */
                        bool antes = false;
                        for (int i2 = u->pre0; i2 < u->preA; i2++) antes |= s->insns[i2].dst == t;
                        if (antes) a64_str_q(j, L2[t], xp, t * SLOT);
                    }
                a64_emit(j, 0x9E660000u | ((uint32_t)vm << 5) | 3u);    /* fmov x3, d(vm) */
                a64_emit(j, 0x4E183C00u | ((uint32_t)vm << 5) | 4u);    /* umov x4, vm.d[1] */
                a64_emit(j, 0xAA0003E2u | ((uint32_t)xp << 16));        /* mov x2, xp */
                a64_emit(j, 0xF94007E0u);                               /* ldr x0, [sp, #8]: s */
                a64_emit(j, 0xD2800001u | ((uint32_t)r << 5));         /* mov x1, #r */
                r2_a64_ldr_x(j, 16, 9, 16 * nlit);
                a64_emit(j, 0xD63F0200u);                               /* blr x16 */
                for (int k = 0; k < R2_NV; k += 2) a64_ldp_q(j, libres[k], libres[k + 1], 31, 128 + 16 * k);
                a64_ldp_x(j, 0, 1, 31, 16);
                a64_ldp_x(j, 2, 3, 31, 32);
                a64_ldp_x(j, 4, 5, 31, 48);
                a64_ldp_x(j, 6, 9, 31, 64);
                a64_ldp_x(j, 10, 11, 31, 80);
                for (int t = RC; t < s->n_regs; t++)
                    if (L2[t] >= 0) {
                        bool dentro = false;
                        for (int i2 = u->preA; i2 < u->post1; i2++) dentro |= s->insns[i2].dst == t;
                        if (dentro) a64_ldr_q(j, L2[t], xp, t * SLOT);
                    }
                r2_a64_fcmeq0(j, vt, L2[u->cond_reg]);
                a64_bicv(j, vm, vm, vt);
                mask_listo = 1;
                i = u->post1 - 1;
                continue;
            }
            const ir_insn *in = &s->insns[i];
            int d = L2[in->dst], a = L2[in->a], b = (in->op == IR_NEG || in->op == IR_ABS) ? 0 : L2[in->b];
            if (d < 0 || a < 0 || b < 0) { j->err = true; break; }
            switch (in->op) {
                case IR_ADD: a64_fadd(j, d, a, b); break;
                case IR_SUB: a64_fsub(j, d, a, b); break;
                case IR_MUL: a64_fmul(j, d, a, b); break;
                case IR_NEG: a64_fneg(j, d, a); break;
                case IR_ABS: a64_fabs(j, d, a); break;
                case IR_LT: a64_fcmgt(j, vt, b, a); a64_andv(j, d, vt, vone); break;
                case IR_EQ: a64_fcmeq(j, vt, a, b); a64_andv(j, d, vt, vone); break;
                default: j->err = true; break;
            }
            if (!tr && i + 1 == u->post1) {
                r2_a64_fcmeq0(j, vm, L2[u->cond_reg]);
                r2_a64_not(j, vm, vm);
                mask_listo = 1;
            }
        }
        if (!mask_listo) {
            if (L2[u->cond_reg] < 0) { j->err = true; break; }
            r2_a64_fcmeq0(j, vm, L2[u->cond_reg]);
            r2_a64_not(j, vm, vm);
        }
        for (int o = 0; o < u->n_out; o++) r2_a64_bit(j, L2[u->out[o].slot], L2[u->out[o].src], vm);
        for (int c = 0; c < s->n_cnt; c++) {
            if (dreg[r][c] < 0) continue;
            int q = L2[s->cnt_slots[c]];
            a64_fadd(j, vt, q, dreg[r][c]);
            r2_a64_bit(j, q, vt, vm);
        }
        a64_orrv(j, vf, vf, vm);
        if (cbz_salta != SIZE_MAX) a64_patch_imm19(j, cbz_salta, j->len);
    }
    {
        a64_emit(j, 0xF10004C6u);   /* subs x6, x6, #1 */
        int32_t d = (int32_t)((int64_t)lazo_k - (int64_t)j->len);
        if (d < -262144) j->err = true;
        a64_emit(j, 0x54000001u | (((uint32_t)d & 0x7FFFFu) << 5));   /* b.ne lazo_k */
    }
    for (int h = 0; h < W; h++)
        for (int q = 0; q < s->R; q++) a64_str_q(j, locS[h][q], xb[h], q * SLOT);
    a64_emit(j, 0x8B040068u);   /* add x8, x3, x4 */
    for (int h = 0; h < W; h++) a64_str_q(j, vfh[h], 8, 16 * h);
    a64_emit(j, 0x91000084u | ((uint32_t)(16 * W) << 10));   /* add x4, x4, #16W */
    a64_emit(j, 0xD1000021u | ((uint32_t)W << 10));           /* sub x1, x1, #W */
    {
        int32_t d = (int32_t)((int64_t)lazo_par - (int64_t)j->len);
        a64_emit(j, 0x14000000u | ((uint32_t)d & 0x3FFFFFFu));   /* b lazo_par */
    }
    a64_patch_imm19(j, cbz_fin + 1, j->len);
    for (int k = 8; k < 16; k += 2) a64_ldp_q(j, k, k + 1, 31, 640 + 16 * (k - 8));
    a64_emit(j, 0xF94003FEu);                              /* ldr x30, [sp] */
    a64_emit(j, 0x910003FFu | ((uint32_t)R2_FR << 10));   /* add sp, sp, #FR */
    a64_emit(j, 0xD65F03C0u);                              /* ret */
    while (j->len & 3u) a64_emit(j, 0xD503201Fu);         /* nop: literales alineados a 16 */
    size_t lit0 = j->len;
    {
        int32_t d = (int32_t)(((int64_t)lit0 - (int64_t)adr_at) * 4);
        if (d >= (1 << 20)) j->err = true;
        else if (!j->err) j->buf[adr_at] = 0x10000009u | (((uint32_t)d & 3u) << 29) | ((((uint32_t)d >> 2) & 0x7FFFFu) << 5);
    }
    for (int k = 0; k < nlit; k++) {
        uint32_t w[2];
        memcpy(w, &lit[k], 8);
        for (int rep = 0; rep < 2; rep++) { a64_emit(j, w[0]); a64_emit(j, w[1]); }
    }
    {
        uint64_t p = (uint64_t)(uintptr_t)&r2_jit_cb;
        a64_emit(j, (uint32_t)p); a64_emit(j, (uint32_t)(p >> 32));
        a64_emit(j, 0); a64_emit(j, 0);
    }
#ifdef __APPLE__
    pthread_jit_write_protect_np(1);
    if (j->err) { munmap(code, cap); return NULL; }
    sys_icache_invalidate(code, j->len * sizeof(uint32_t));
#else
    if (j->err || mprotect(code, cap, PROT_READ | PROT_EXEC) != 0) { munmap(code, cap); return NULL; }
    __builtin___clear_cache((char *)code, (char *)code + j->len * sizeof(uint32_t));
#endif
    *cap_out = cap;
    return code;
}

/* Referencia: kb vueltas de f2_vuelta en un carril, sin cota (la condición exacta de todas las unidades). */
static uint8_t r2_jit_ref(const f1_seq *s, double *reg, int l, int kb) {
    uint8_t fired = 0;
    double tmp[BP_PS_SLOT_MAX];
    int idx[1] = {l};
    for (int it = 0; it < kb; it++) {
        fired = 0;
        for (int q = 0; q < s->P; q++) {
            const f1_unit *u = &s->u[q];
            f1_ir_list(s->insns, u->pre0, u->post1, reg, idx, 1);
            if (!(reg[(size_t)u->cond_reg * F1_L + l] != 0.0)) continue;
            f1_ir_list(s->insns, u->post1, u->body1, reg, idx, 1);
            for (int o = 0; o < u->n_out; o++) tmp[o] = reg[(size_t)u->out[o].src * F1_L + l];
            for (int o = 0; o < u->n_out; o++) reg[(size_t)u->out[o].slot * F1_L + l] = tmp[o];
            for (int c = 0; c < s->n_cnt; c++)
                if (u->cnt_on[c]) { double *x = &reg[(size_t)s->cnt_slots[c] * F1_L + l]; *x = *x + u->cnt_delta[c]; }
            fired = 1;
        }
    }
    return fired;
}

/* Compila y comprueba contra la referencia; deja s->r2_jit a NULL si no es apto o no coincide. */
static bool r2_jit_probar(f1_seq *s, int W);
static void r2_jit_compilar(f1_seq *s) {
    s->r2_jit = NULL;
    s->r2_jit_cap = 0;
    if (!r2_jit_apto(s)) return;
    for (int W = (F1_L % 4 == 0) ? 2 : 1; W >= 1; W--) {
        if (r2_jit_probar(s, W)) return;
    }
}

/* Compila con W pares por vuelta y compara con la referencia en todos los carriles (escalas variadas, para que
 * haya escapes, trampas que pasan la cota y trampas ciertas). */
static bool r2_jit_probar(f1_seq *s, int W) {
    size_t cap = 0;
    void *code = r2_jit_emitir(s, W, &cap);
    if (!code) return false;
    enum { NL = F1_L & ~3, KB = 9 };
    double *reg = (double *)calloc((size_t)s->n_regs * F1_L, sizeof(double));
    double *ref = (double *)calloc((size_t)s->n_regs * F1_L, sizeof(double));
    uint64_t fq[F1_L];
    bool ok = reg && ref;
    uint64_t g = 0x9E3779B97F4A7C15ull;
    for (int l = 0; ok && l < NL; l++) {
        for (int q = 0; q < s->R; q++) {
            g = g * 6364136223846793005ull + 1442695040888963407ull;
            double v = ((double)(g >> 11) * (1.0 / 9007199254740992.0)) * 2.0 - 1.0;
            /* escalas variadas: dentro, cerca del borde y fuera (escape); enteros; y unos pocos especiales */
            static const double esc[8] = {0.5, 1.0, 1.5, 2.5, 8.0, 100.0, 1e6, 1e9};
            v *= esc[(l + q) & 7];
            if ((l & 15) == 3) v = (double)(int)(v * 8.0);
            if (l == 5 && q == 0) v = -0.0;
            if (l == 6 && q == 1) v = 0.0;
            reg[(size_t)q * F1_L + l] = ref[(size_t)q * F1_L + l] = v;
        }
    }
    for (int c = 0; ok && c < s->n_consts; c++)
        for (int l = 0; l < F1_L; l++) reg[(size_t)(s->R + c) * F1_L + l] = ref[(size_t)(s->R + c) * F1_L + l] = s->consts[c];
    if (ok) {
        ((r2_jit_fn)(uintptr_t)code)(reg, NL / 2, KB, fq, s);
        for (int l = 0; l < NL; l++) {
            uint8_t f = r2_jit_ref(s, ref, l, KB);
            if ((fq[l] != 0) != (f != 0)) ok = false;
            for (int q = 0; q < s->R; q++)
                if (memcmp(&ref[(size_t)q * F1_L + l], &reg[(size_t)q * F1_L + l], sizeof(double)) != 0) ok = false;
        }
    }
    free(reg);
    free(ref);
    if (!ok) { munmap(code, cap); return false; }
    s->r2_jit = code;
    s->r2_jit_cap = cap;
    s->r2_jit_w = W;
    return true;
}

static void r2_jit_liberar(f1_seq *s) {
    if (s->r2_jit) munmap(s->r2_jit, s->r2_jit_cap);
    s->r2_jit = NULL;
}

/* kb vueltas con el JIT si las banderas de los huecos modificados son 0 en todos los carriles activos. */
static bool r2_jit_vueltas(const f1_seq *s, f1_lanes *L, double *reg, int nact, uint64_t kb, uint8_t *fired) {
    if (!s->r2_jit || kb == 0) return false;
    for (int m = 0; m < s->n_mod; m++) {
        const uint8_t *fl = L->flg[s->mod_slots[m]];
        uint8_t o = 0;
        for (int l = 0; l < nact; l++) o |= fl[l];
        if (o) return false;
    }
    uint64_t fq[F1_L];
    /* Pares redondeados a W; los carriles de más (libres) se ponen a 0 para no calcular sobre basura. */
    const int W = s->r2_jit_w;
    const int np = ((nact + 1) / 2 + W - 1) / W * W;
    for (int q = 0; q < s->R; q++)
        for (int l = nact; l < 2 * np; l++) reg[(size_t)q * F1_L + l] = 0.0;
    ((r2_jit_fn)(uintptr_t)s->r2_jit)(reg, np, (int64_t)kb, fq, s);
    for (int l = 0; l < nact; l++) fired[l] = (uint8_t)(fq[l] != 0);
    return true;
}
#endif /* KRIPTA_R2_JIT && BP_PS_HAVE_JIT_A64 */

#if defined(KRIPTA_KP2_FIRM)
#include "kripta_kp2_firm.inc"
#endif

static void f2_run_seq(const f1_seq *s, f1_ws *ws, f1_lanes *L, const int *list, int nlist, const int *spv) {
    double *reg = ws->reg;
    for (int c = 0; c < s->n_consts; c++) {
        double v = s->consts[c];
        double *r = reg + (size_t)(s->R + c) * F1_L;
        for (int l = 0; l < F1_L; l++) r[l] = v;
    }
    uint8_t fired[F1_L], fin[F1_L];
#if defined(KRIPTA_KP2_FIRM)
    /* KP2_FIRM: núcleo en flujo si el tramo encaja (si no, devuelve false sin tocar nada); antes de la sonda. */
    if (kp2_tramo(s, ws, list, nlist, spv, NULL)) return;
#endif
    L->g = 0;
    const int *lst = list;
    int nl = nlist;
    const uint64_t *remp = NULL;
#if defined(KRIPTA_F2_SONDA)
    uint64_t rem[F1_CHUNK];
    int l2[F1_CHUNK];
    if (nlist >= F2_SONDA_MIN) {
        int a = 0, n2 = 0;
        while (a < nlist) {
            int cn = (nlist - a < F1_L) ? nlist - a : F1_L;
            for (int l = 0; l < cn; l++) f2_lane_load(s, L, ws, l, list[a + l], spv, NULL);
            f2_vuelta(s, L, reg, cn, fired);
            f2_cierre(s, L, reg, cn, 1, fired, fin);
            int nf = 0;
            for (int l = 0; l < cn; l++) {
                int px = L->px[l];
                f1_lane_store(s, L, reg, l, ws->stk + (size_t)px * BP_PS_STACK_MAX,
                              ws->isb + (size_t)px * BP_PS_STACK_MAX, spv[px]);
                if (fin[l]) {
                    nf++;
                } else {
                    rem[px] = L->endg[l] - L->g;
                    l2[n2++] = px;
                }
            }
            a += cn;
            if (nf * 4 < cn) break;
        }
        for (int i = a; i < nlist; i++) {
            rem[list[i]] = s->reps;
            l2[n2++] = list[i];
        }
        lst = l2;
        nl = n2;
        remp = rem;
    }
#endif
    int next = 0, nact = 0;
    while (nact < F1_L && next < nl) {
        f2_lane_load(s, L, ws, nact, lst[next], spv, remp);
        next++;
        nact++;
    }
    while (nact > 0) {
        uint64_t kb = KRIPTA_F2_BLOQUE;
        for (int l = 0; l < nact; l++) {
            uint64_t dl = L->endg[l] - L->g;
            kb = dl < kb ? dl : kb;
        }
        if (kb == 0) kb = 1;
#if defined(KRIPTA_R2_JIT) && BP_PS_HAVE_JIT_A64
        if (!r2_jit_vueltas(s, L, reg, nact, kb, fired))
#endif
        for (uint64_t j = 0; j < kb; j++) f2_vuelta(s, L, reg, nact, fired);
        if (f2_cierre(s, L, reg, nact, kb, fired, fin) == 0) continue;
        for (int l = nact - 1; l >= 0; l--) {
            if (!fin[l]) continue;
            int px = L->px[l];
            f1_lane_store(s, L, reg, l, ws->stk + (size_t)px * BP_PS_STACK_MAX,
                          ws->isb + (size_t)px * BP_PS_STACK_MAX, spv[px]);
            if (next < nl) {
                f2_lane_load(s, L, ws, l, lst[next], spv, remp);
                next++;
            } else {
                if (l != nact - 1) f1_lane_move(s, L, ws->reg, l, nact - 1);
                nact--;
            }
        }
    }
}
#endif

static bool f1_ws_regs(f1_ws *ws, int n_regs) {
    if (n_regs <= ws->cap_regs) return true;
    double *n = (double *)realloc(ws->reg, (size_t)n_regs * F1_L * sizeof(double));
    if (!n) return false;
    ws->reg = n;
    ws->cap_regs = n_regs;
    return true;
}

/* n puntos (u[i], v[i]) de una función tipo 4 F1 de 2 entradas; out[i * n_out + k]. */
static bool f1_eval_batch(const bp_ps_func *fn, int n, const double *uin, const double *vin,
                          double *out, int n_out, f1_ws *ws, f1_lanes *L) {
    const bp_ps_prog *prog = fn->u.t4.prog;
    int m = fn->n_in, no = fn->n_out;
    if (m > 32 || no > 32) return false;
    for (int i = 0; i < prog->f1_n; i++) {
        if (!f1_ws_regs(ws, prog->f1_seqs[i].n_regs)) return false;
    }
    int pcv[F1_CHUNK], spv[F1_CHUNK], list[F1_CHUNK];
    for (int c0 = 0; c0 < n; c0 += F1_CHUNK) {
        int cn = (n - c0 < F1_CHUNK) ? n - c0 : F1_CHUNK;
        for (int i = 0; i < cn; i++) {
            double *stk = ws->stk + (size_t)i * BP_PS_STACK_MAX;
            uint8_t *isb = ws->isb + (size_t)i * BP_PS_STACK_MAX;
            int sp = 0;
            for (int k = 0; k < m && sp < BP_PS_STACK_MAX; k++) {
                double v = (k == 0) ? uin[c0 + i] : (k == 1) ? vin[c0 + i] : 0.0;
                double d0 = fn->domain[2 * k], d1 = fn->domain[2 * k + 1];
                stk[sp] = (d0 <= d1) ? bp_clampd(v, d0, d1) : bp_clampd(v, d1, d0);
                isb[sp] = 0;
                sp++;
            }
            pcv[i] = f1_exec_core(prog, 0, stk, isb, &sp, true);
            spv[i] = sp;
        }
        for (;;) {
            int pmin = -1;
            for (int i = 0; i < cn; i++) if (pcv[i] >= 0 && (pmin < 0 || pcv[i] < pmin)) pmin = pcv[i];
            if (pmin < 0) break;
            int k = 0;
            for (int i = 0; i < cn; i++) if (pcv[i] == pmin) list[k++] = i;
            const f1_seq *s = &prog->f1_seqs[prog->code[pmin].u.repeat_idx];
#if defined(KRIPTA_F2_BLOQUE) || defined(KRIPTA_F2_SONDA)
            f2_run_seq(s, ws, L, list, k, spv);
#else
            f1_run_seq(s, ws, L, list, k, spv);
#endif
            for (int q = 0; q < k; q++) {
                int i = list[q];
                int sp = spv[i];
                pcv[i] = f1_exec_core(prog, s->skip, ws->stk + (size_t)i * BP_PS_STACK_MAX,
                                      ws->isb + (size_t)i * BP_PS_STACK_MAX, &sp, true);
                spv[i] = sp;
            }
        }
        for (int i = 0; i < cn; i++) {
            double cout[32];
            f1_copy_out(ws->stk + (size_t)i * BP_PS_STACK_MAX, spv[i], cout, no);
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

/* ---- Sombreado tipo 1: mismas coordenadas y escritura que render_sh1_rows, evaluación por lotes ---- */

static bool f1_sh1_usable(const sh_type1_ctx *ctx) {
    if (ctx->n_funcs < 1 || ctx->n_funcs > 4) return false;
    for (int c = 0; c < ctx->n_funcs; c++) {
        const bp_ps_func *f = ctx->funcs[c];
        if (!f || f->kind != BP_FUNC_TYPE4 || !f->u.t4.prog || f->u.t4.prog->f1_mode != 1) return false;
        if (f->n_in > 16 || f->n_out > 16) return false;
    }
    return true;
}

typedef struct f1_pt {
    int idx;
    uint8_t mask;
    uint8_t bg;
} f1_pt;

static void f1_sh1_push(const sh_type1_ctx *ctx, int py, int px, bool clip_y_ok,
                        f1_pt *pts, double *pu, double *pv, int *n) {
    const uint8_t *cm = ctx->clip_mask;
    uint8_t mask_val = 255;
    if (cm) {
        if (!clip_y_ok || px >= ctx->clip_w) return;
        mask_val = cm[py * ctx->clip_w + px];
        if (mask_val == 0) return;
    }
    double u, v;
    bp_mat_apply(ctx->inv, (double)px + 0.5, (double)py + 0.5, &u, &v);
    if (ctx->has_bbox) {
        double sx, sy;
        bp_mat_apply(ctx->sh_mat, u, v, &sx, &sy);
        if (sx < ctx->bbox[0] || sx > ctx->bbox[2] || sy < ctx->bbox[1] || sy > ctx->bbox[3]) return;
    }
    bool bg = false;
    if (u < ctx->dom[0] || u > ctx->dom[1] || v < ctx->dom[2] || v > ctx->dom[3]) {
        if (!ctx->has_bg) return;
        bg = true;
    }
    pts[*n] = (f1_pt){py * ctx->surf->w + px, mask_val, bg ? 1 : 0};
    pu[*n] = u;
    pv[*n] = v;
    (*n)++;
}

/* Memoria de trabajo de un hilo: se reserva una vez por hilo (no por cada par de filas, que
 * costaba megas de páginas nuevas en cada llamada). */
typedef struct f1_sh1_buf {
    f1_ws ws;
    f1_lanes *L;
    f1_pt *pts;
    double *pu, *ev, *tmp;
} f1_sh1_buf;

static void f1_sh1_buf_free(f1_sh1_buf *b) {
    if (!b) return;
    free(b->L); free(b->pts); free(b->pu); free(b->ev); free(b->tmp);
    free(b->ws.stk); free(b->ws.isb); free(b->ws.reg);
    free(b);
}

static f1_sh1_buf *f1_sh1_buf_new(const sh_type1_ctx *ctx) {
    f1_sh1_buf *b = (f1_sh1_buf *)calloc(1, sizeof(f1_sh1_buf));
    if (!b) return NULL;
    size_t cap = (size_t)ctx->surf->w * F1_ROWS;
    size_t nst = cap < F1_CHUNK ? cap : F1_CHUNK;
    b->L = (f1_lanes *)malloc(sizeof(f1_lanes));
    b->pts = (f1_pt *)malloc(cap * sizeof(f1_pt));
    b->pu = (double *)malloc(cap * 2 * sizeof(double));
    b->ev = (double *)malloc(cap * 4 * sizeof(double));
    b->tmp = (double *)malloc(cap * sizeof(double));
    b->ws.stk = (double *)malloc(nst * BP_PS_STACK_MAX * sizeof(double));
    b->ws.isb = (uint8_t *)malloc(nst * BP_PS_STACK_MAX);
    bool ok = b->L && b->pts && b->pu && b->ev && b->tmp && b->ws.stk && b->ws.isb;
    for (int c = 0; ok && c < ctx->n_funcs; c++) {
        const bp_ps_prog *pg = ctx->funcs[c]->u.t4.prog;
        for (int i = 0; ok && i < pg->f1_n; i++) ok = f1_ws_regs(&b->ws, pg->f1_seqs[i].n_regs);
    }
    if (!ok) {
        f1_sh1_buf_free(b);
        return NULL;
    }
    return b;
}

static void f1_sh1_rows_buf(const sh_type1_ctx *ctx, f1_sh1_buf *B, int y0, int y1) {
    bp_surface *surf = ctx->surf;
    int w = surf->w;
    const uint8_t *cm = ctx->clip_mask;
    int cw = ctx->clip_w;
    int ch = ctx->clip_h;
    bool fast_opaque = (ctx->alpha == 1.0f && ctx->bm == BP_BM_NORMAL);
    int n_comp = (int)ctx->cs_kind;
    double du = ctx->inv.a;
    double dv = ctx->inv.b;

    f1_lanes *L = B->L;
    size_t cap = (size_t)w * F1_ROWS;
    f1_pt *pts = B->pts;
    double *pu = B->pu, *ev = B->ev, *tmp = B->tmp;
    double *pv = pu + cap;
    double *eu = pu, *evv = pv;

    for (int gy = y0; gy < y1; gy += F1_ROWS) {
      int gy1 = (gy + F1_ROWS < y1) ? gy + F1_ROWS : y1;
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
            eu[ne] = pu[i];
            evv[ne] = pv[i];
            ne++;
        }
        /* Con los registros ya reservados y n_in, n_out <= 16, f1_eval_batch no puede fallar. */
        if (ctx->n_funcs == 1) {
            (void)f1_eval_batch(ctx->funcs[0], ne, eu, evv, ev, 4, &B->ws, L);
        } else {
            for (int c = 0; c < ctx->n_funcs; c++) {
                (void)f1_eval_batch(ctx->funcs[c], ne, eu, evv, tmp, 1, &B->ws, L);
                for (int i = 0; i < ne; i++) ev[(size_t)i * 4 + c] = tmp[i];
            }
            for (int i = 0; i < ne; i++) {
                for (int c = ctx->n_funcs; c < 4; c++) ev[(size_t)i * 4 + c] = 0.0;
            }
        }
        for (int i = 0, k = 0; i < n; i++) {
            float sr, sg, sb;
            if (pts[i].bg) {
                sr = ctx->bg_rgb[0]; sg = ctx->bg_rgb[1]; sb = ctx->bg_rgb[2];
            } else {
                double lc[4] = {ev[(size_t)k * 4 + 0], ev[(size_t)k * 4 + 1], ev[(size_t)k * 4 + 2], ev[(size_t)k * 4 + 3]};
                if (ctx->n_funcs == 1) {
                    for (int c = n_comp; c < 4; c++) lc[c] = 0.0;
                }
                k++;
                sh_comp_to_rgb(ctx->cs_kind, lc, n_comp, &sr, &sg, &sb);
            }
            sh_write_pixel(surf, pts[i].idx, sr, sg, sb, pts[i].mask, fast_opaque, ctx->alpha, ctx->bm);
        }
    }
}

#if defined(KRIPTA_FIJO_F1WS)
/* FIJO F1WS (fijo_f1, 2026-12-19): con OF1_SH1P cada trozo de 2 filas pedía y soltaba la memoria de trabajo
 * (unos 9 MB: páginas nuevas en cada trozo). Aquí cada hilo guarda la suya (clave de pthread, se libera al acabar
 * el hilo) y la reutiliza mientras el ancho de la superficie no cambie; los registros crecen si hace falta, como en
 * sh1_worker. Misma memoria de trabajo que la ruta de un solo hilo: mismos píxeles. */
typedef struct f1_fijo_ranura { f1_sh1_buf *b; size_t cap; } f1_fijo_ranura;
static pthread_key_t f1_fijo_clave;
static pthread_once_t f1_fijo_una = PTHREAD_ONCE_INIT;
static bool f1_fijo_clave_ok;
static void f1_fijo_soltar(void *p) {
    f1_fijo_ranura *r = (f1_fijo_ranura *)p;
    if (!r) return;
    f1_sh1_buf_free(r->b);
    free(r);
}
static void f1_fijo_ini(void) { f1_fijo_clave_ok = pthread_key_create(&f1_fijo_clave, f1_fijo_soltar) == 0; }
static bool render_sh1_rows_f1(const sh_type1_ctx *ctx, int y0, int y1) {
    (void)pthread_once(&f1_fijo_una, f1_fijo_ini);
    f1_fijo_ranura *r = f1_fijo_clave_ok ? (f1_fijo_ranura *)pthread_getspecific(f1_fijo_clave) : NULL;
    if (f1_fijo_clave_ok && !r) {
        r = (f1_fijo_ranura *)calloc(1, sizeof(*r));
        if (r && pthread_setspecific(f1_fijo_clave, r) != 0) {
            free(r);
            r = NULL;
        }
    }
    size_t cap = (size_t)ctx->surf->w * F1_ROWS;
    if (r && r->b && r->cap != cap) {
        f1_sh1_buf_free(r->b);
        r->b = NULL;
    }
    if (r && r->b) {
        bool ok = true;
        for (int c = 0; ok && c < ctx->n_funcs; c++) {
            const bp_ps_prog *pg = ctx->funcs[c]->u.t4.prog;
            for (int i = 0; ok && i < pg->f1_n; i++) ok = f1_ws_regs(&r->b->ws, pg->f1_seqs[i].n_regs);
        }
        if (!ok) return false;   /* nada dibujado todavía: lo hace render_sh1_rows de K0 */
    } else {
        f1_sh1_buf *b = f1_sh1_buf_new(ctx);
        if (!b) return false;
        if (!r) {                /* sin clave: como el original */
            f1_sh1_rows_buf(ctx, b, y0, y1);
            f1_sh1_buf_free(b);
            return true;
        }
        r->b = b;
        r->cap = cap;
    }
    f1_sh1_rows_buf(ctx, r->b, y0, y1);
    return true;
}
#else
static bool render_sh1_rows_f1(const sh_type1_ctx *ctx, int y0, int y1) {
    f1_sh1_buf *b = f1_sh1_buf_new(ctx);
    if (!b) return false;   /* nada dibujado todavía: lo hace render_sh1_rows de K0 */
    f1_sh1_rows_buf(ctx, b, y0, y1);
    f1_sh1_buf_free(b);
    return true;
}
#endif /* KRIPTA_FIJO_F1WS */
