/* SPDX-License-Identifier: AGPL-3.0-only */
/* KP2_FIRM (Kripta Studios, kret_port2, 2026-12-19): núcleo en flujo para tramos F2 de paso cuadrático (con o sin
 * trampa de senos). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). Esquema adaptado de kret-pdf-engine, etiqueta
 * arena-5f0974a (commit 5f0974a), src/bp_ps_fast.h (PSF_P_ONE, psf_p_slow, psf_p_step: 3 ranuras de 2 carriles
 * float64 en registros, relleno carril a carril, comparación con la instantánea en cada vuelta) y src/bp_ps.c
 * (pair_quadratic: reconocer el paso por dependencias), (c) no0bie, AGPL-3.0-only. Cambios frente a upstream:
 *  - Igualdad de bits siempre (también en lo que upstream hace con tolerancia 1e-15 en los tramos IF).
 *  - Salida por rama, sin mezclar: la vuelta rápida calcula el paso sin condiciones; escape, trampa dudosa o
 *    cierta, igualdad con la instantánea, fin y renovación de la instantánea salen todos por una sola rama a la
 *    ruta lenta, que rehace esa vuelta en escalar con las mismas operaciones IEEE. Así la cadena de cada vuelta es
 *    solo x·y → ·k → +c (upstream mezcla la trampa en el estado con bsl y la mete en la cadena).
 *  - El contador sale de las marcas de vuelta, no de un vector.
 *  - Ventana de Brent creciente por carril (KP2_W0, KP2_WS), no fija de 64: ve periodos de cualquier longitud.
 *  - La trampa usa la cota de R2_JIT (empaque_e1), solo para descartar; la decisión exacta la toma el intérprete de
 *    F1 (f1_ir_list, con el mismo seno F1B_SIN que la ruta de referencia).
 *  - Al primer uso de cada tramo, autoprueba bit a bit contra el intérprete de F1 vuelta a vuelta (como
 *    r2_jit_probar); si algo no coincide, el tramo sigue por F2.
 * El paso que se reconoce (por la forma del IR, no por constantes ni número de vueltas):
 *   unidad paso:   c = (A·A + B·B) < K;  si c: X ← U + k·(X·Y), Y' ← V + (P·P − Q·Q), contador += d
 *   unidad trampa: c = c0 < sin|cos(a0)·sin|cos(a1), con a_t = hueco·const; si c: hueco ← const
 * con {A,B} = {X,Y} = {P,Q} los dos huecos de estado, U y V huecos que no cambian o constantes. Exactitud: el
 * resultado de cada punto es el de ejecutar las vueltas una a una (como F1), porque la ruta rápida hace las mismas
 * operaciones IEEE sin contraer (barreras de compilador), y cualquier vuelta con un evento se rehace en escalar.
 * Solo se incluye desde kripta_f1_exec.inc bajo KRIPTA_KP2_FIRM. */

#if (defined(__GNUC__) || defined(__clang__)) && (defined(__aarch64__) || defined(__x86_64__))
#define KP2F_OK 1
#else
#define KP2F_OK 0
#endif

#if KP2F_OK
#if defined(__aarch64__)
#include <arm_neon.h>
#define KP2_BV(v) __asm__("" : "+w"(v))
#else
#include <smmintrin.h>
#define KP2_BV(v) __asm__("" : "+x"(v))
#endif

#if defined(KRIPTA_KP2_W0)
#define KP2_W0 KRIPTA_KP2_W0
#endif
#if defined(KRIPTA_KP2_WS)
#define KP2_WS KRIPTA_KP2_WS
#endif
#if defined(KRIPTA_KP2_SLOTS)
#define KP2_SLOTS KRIPTA_KP2_SLOTS
#endif
#ifndef KP2_W0
#define KP2_W0 16      /* primera ventana de Brent (vueltas); censo: RESULTADO_KRETPORT2.md */
#endif
#ifndef KP2_WS
#define KP2_WS 3       /* crecimiento: w += w >> KP2_WS */
#endif
#ifndef KP2_SLOTS
#define KP2_SLOTS 3
#endif
#if defined(KRIPTA_KP2_SLOTS_T)
#define KP2_SLOTS_T KRIPTA_KP2_SLOTS_T
#endif
#ifndef KP2_SLOTS_T
#define KP2_SLOTS_T KP2_SLOTS   /* ranuras de los núcleos con trampa */
#endif
#if defined(KRIPTA_KP2_PAR)
#define KP2_PAR KRIPTA_KP2_PAR
#endif
#ifndef KP2_PAR
#define KP2_PAR 0      /* 1: dos vueltas por paso del bucle (igualdad y eventos una vez por par); en el M6 no gana */
#endif
#define KP2_N 4096     /* puntos por llamada del núcleo (F1_CHUNK) */
/* Autoprueba (kp2_probar): puntos y vueltas de la ronda larga. Antes 128 y 1000 (unos 15 ms de intérprete por tramo con
 * la trampa de senos); 32 y 401 cubren lo mismo (puntos fijos, ciclos, -0.0, escapes, periodos largos) por ~1/10. */
#ifndef KP2_PRUEBA_NP
#define KP2_PRUEBA_NP 32
#endif
#ifndef KP2_PRUEBA_LARGA
#define KP2_PRUEBA_LARGA 401
#endif

typedef double kp2_v __attribute__((vector_size(16)));
typedef long long kp2_m __attribute__((vector_size(16)));

static inline kp2_v kp2_floor(kp2_v a) {
#if defined(__aarch64__)
    float64x2_t r = vrndmq_f64((float64x2_t)a);
    return (kp2_v)r;
#else
    return (kp2_v)_mm_floor_pd((__m128d)a);
#endif
}
/* Redondeo al entero más cercano (los empates no importan: ver KP2_COTA). */
static inline kp2_v kp2_round(kp2_v a) {
#if defined(__aarch64__)
    return (kp2_v)vrndaq_f64((float64x2_t)a);
#else
    return (kp2_v)_mm_round_pd((__m128d)a, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
#endif
}
static inline kp2_v kp2_abs(kp2_v a) {
    kp2_m m = {0x7FFFFFFFFFFFFFFFLL, 0x7FFFFFFFFFFFFFFFLL};
    return (kp2_v)((kp2_m)a & m);
}
static inline uint64_t kp2_bits(double v) { uint64_t u; memcpy(&u, &v, 8); return u; }

/* ---------------------------------------------------------------- plan */

typedef struct kp2_plan {
    int trap;              /* P == 2: unidad 0 trampa, unidad 1 paso */
    int xs, ys;            /* huecos de estado: X recibe U + k·(X·Y); Y recibe V + (P·P − Q·Q) */
    int dyx;               /* 1: P·P − Q·Q = Y·Y − X·X; 0: X·X − Y·Y */
    int cu, cv;            /* hueco de U y de V, o -1 */
    double cuc, cvc;       /* constante de U y de V si cu/cv = -1 */
    double rad, k2;
    int cnt;               /* hueco del contador o -1 */
    double d;              /* delta del contador */
    /* trampa */
    int tr_src[2];         /* 0: X, 1: Y */
    double tr_k[2];
    int tr_hk[2];          /* 1: argumento = hueco·k; 0: el hueco */
    double tr_off[2];      /* 90 si es coseno */
    double tlim;           /* c − 1e-7 */
    int tsgn;              /* aplicar la prueba de signos */
    int tdst;              /* 0: X, 1: Y */
    double tval;
} kp2_plan;

static int kp2_def(const f1_seq *s, int i0, int i1, int r) {
    int d = -1;
    for (int i = i0; i < i1; i++) if (s->insns[i].dst == r) d = i;
    return d;
}
/* Hojas: hueco (0..R-1) o constante (R..R+nc-1). Devuelve -1 si r se calcula dentro de [i0, i1). */
static int kp2_hoja(const f1_seq *s, int i0, int i1, int r) {
    if (r < 0 || r >= s->R + s->n_consts) return -1;
    return kp2_def(s, i0, i1, r) < 0 ? r : -1;
}
static bool kp2_es(const f1_seq *s, int i0, int i1, int r, ir_op op, int *a, int *b) {
    int d = kp2_def(s, i0, i1, r);
    if (d < 0 || s->insns[d].op != op) return false;
    *a = s->insns[d].a;
    *b = s->insns[d].b;
    return true;
}
/* r = MUL(h, h) con h hoja hueco. */
static int kp2_cuadrado(const f1_seq *s, int i0, int i1, int r) {
    int a, b;
    if (!kp2_es(s, i0, i1, r, IR_MUL, &a, &b) || a != b) return -1;
    int h = kp2_hoja(s, i0, i1, a);
    return (h >= 0 && h < s->R) ? h : -1;
}
static bool kp2_const(const f1_seq *s, int r, double *v) {
    if (r < s->R || r >= s->R + s->n_consts) return false;
    *v = s->consts[r - s->R];
    return true;
}
/* r = ADD(c, w) o ADD(w, c) con c hoja: devuelve w y la hoja en *c. */
static int kp2_suma_hoja(const f1_seq *s, int i0, int i1, int r, int *c) {
    int a, b;
    if (!kp2_es(s, i0, i1, r, IR_ADD, &a, &b)) return -1;
    if (kp2_hoja(s, i0, i1, a) >= 0 && kp2_hoja(s, i0, i1, b) < 0) { *c = a; return b; }
    if (kp2_hoja(s, i0, i1, b) >= 0 && kp2_hoja(s, i0, i1, a) < 0) { *c = b; return a; }
    return -1;
}

static bool kp2_escrito(const f1_seq *s, int slot) {
    for (int r = 0; r < s->P; r++)
        for (int o = 0; o < s->u[r].n_out; o++) if (s->u[r].out[o].slot == slot) return true;
    for (int c = 0; c < s->n_cnt; c++) if (s->cnt_slots[c] == slot) return true;
    return false;
}

/* U o V: hueco que no escribe nadie, o constante. */
static bool kp2_fijo(const f1_seq *s, int h, int *slot, double *c) {
    if (h < s->R) {
        if (kp2_escrito(s, h)) return false;
        *slot = h;
        *c = 0.0;
        return true;
    }
    *slot = -1;
    return kp2_const(s, h, c);
}

static bool kp2_plan_paso(const f1_seq *s, const f1_unit *u, kp2_plan *p) {
    int i0 = u->pre0, i1 = u->body1;
    if (u->n_tr || u->n_out != 2 || !(u->pre0 <= u->post1 && u->post1 <= u->body1)) return false;
    int sum, kr, m1, m2;
    if (!kp2_es(s, i0, i1, u->cond_reg, IR_LT, &sum, &kr) || !kp2_const(s, kr, &p->rad) || !(p->rad > 0.0)) return false;
    if (!kp2_es(s, i0, i1, sum, IR_ADD, &m1, &m2)) return false;
    int A = kp2_cuadrado(s, i0, i1, m1), B = kp2_cuadrado(s, i0, i1, m2);
    if (A < 0 || B < 0 || A == B) return false;
    int iu = -1, iv = -1;
    for (int o = 0; o < 2; o++) {
        const f1_out *ou = &u->out[o];
        if (ou->kind != 0 || ou->flag != 0) return false;
        if (ou->slot != A && ou->slot != B) return false;
        int c, w = kp2_suma_hoja(s, i0, i1, ou->src, &c);
        if (w < 0) return false;
        int a, b;
        if (kp2_es(s, i0, i1, w, IR_MUL, &a, &b)) {
            /* k·(X·Y) */
            int kk = kp2_hoja(s, i0, i1, a) >= 0 ? a : b, pr = kk == a ? b : a;
            int x1, y1;
            if (!kp2_const(s, kk, &p->k2) || !kp2_es(s, i0, i1, pr, IR_MUL, &x1, &y1)) return false;
            x1 = kp2_hoja(s, i0, i1, x1);
            y1 = kp2_hoja(s, i0, i1, y1);
            if (!((x1 == A && y1 == B) || (x1 == B && y1 == A))) return false;
            if (iu >= 0 || !kp2_fijo(s, c, &p->cu, &p->cuc)) return false;
            iu = o;
        } else if (kp2_es(s, i0, i1, w, IR_SUB, &a, &b)) {
            int P2 = kp2_cuadrado(s, i0, i1, a), Q2 = kp2_cuadrado(s, i0, i1, b);
            if (P2 < 0 || Q2 < 0 || P2 == Q2 || !((P2 == A && Q2 == B) || (P2 == B && Q2 == A))) return false;
            if (iv >= 0 || !kp2_fijo(s, c, &p->cv, &p->cvc)) return false;
            iv = o;
            p->dyx = P2;   /* se resuelve abajo */
        } else {
            return false;
        }
    }
    if (iu < 0 || iv < 0) return false;
    p->xs = u->out[iu].slot;
    p->ys = u->out[iv].slot;
    if (p->xs == p->ys) return false;
    p->dyx = (p->dyx == p->ys);
    /* contador: como mucho uno, solo en el paso, entero */
    p->cnt = -1;
    p->d = 0.0;
    if (s->n_cnt > 1) return false;
    if (s->n_cnt == 1) {
        int c = s->cnt_slots[0];
        if (!u->cnt_on[0]) return false;
        double d = u->cnt_delta[0];
        if (!(d == floor(d) && d != 0.0 && fabs(d) <= 1048576.0)) return false;
        if (c == p->xs || c == p->ys || c == p->cu || c == p->cv) return false;
        p->cnt = c;
        p->d = d;
    }
    return true;
}

static bool kp2_plan_trampa(const f1_seq *s, const f1_unit *u, kp2_plan *p) {
#if F1B_FILTRO
    if (!u->sc || u->n_tr != 2 || u->n_out != 1 || u->post1 != u->body1 || !(u->pre0 <= u->preA && u->preA < u->post1)) return false;
    for (int c = 0; c < s->n_cnt; c++) if (u->cnt_on[c]) return false;
    const f1_out *ou = &u->out[0];
    if (ou->kind != 0 || ou->flag != 0 || !kp2_const(s, ou->src, &p->tval)) return false;
    if (ou->slot == p->xs) p->tdst = 0;
    else if (ou->slot == p->ys) p->tdst = 1;
    else return false;
    /* todas las hojas de la unidad: X, Y o constantes */
    for (int i = u->pre0; i < u->post1; i++) {
        const ir_insn *in = &s->insns[i];
        int ops[2] = {in->a, in->b}, n = (in->op == IR_NEG || in->op == IR_ABS || in->op == IR_SIN || in->op == IR_COS) ? 1 : 2;
        for (int k = 0; k < n; k++) {
            int h = kp2_hoja(s, u->pre0, i, ops[k]);
            if (kp2_def(s, u->pre0, i, ops[k]) >= 0) continue;
            if (h < 0) return false;
            if (h < s->R && h != p->xs && h != p->ys) return false;
        }
    }
    for (int t = 0; t < 2; t++) {
        int r = u->tr_reg[t], a, b;
        p->tr_off[t] = u->tr_cos[t] ? 90.0 : 0.0;
        int h = kp2_hoja(s, u->pre0, u->preA, r);
        if (h >= 0) {
            if (h != p->xs && h != p->ys) return false;
            p->tr_src[t] = h == p->ys;
            p->tr_hk[t] = 0;
            p->tr_k[t] = 1.0;
            continue;
        }
        if (!kp2_es(s, u->pre0, u->preA, r, IR_MUL, &a, &b)) return false;
        int ha = kp2_hoja(s, u->pre0, u->preA, a), hb = kp2_hoja(s, u->pre0, u->preA, b);
        if (ha < 0 || hb < 0) return false;
        int hs = ha < s->R ? ha : hb, hc = hs == ha ? hb : ha;
        if (hs >= s->R || (hs != p->xs && hs != p->ys) || !kp2_const(s, hc, &p->tr_k[t])) return false;
        p->tr_src[t] = hs == p->ys;
        p->tr_hk[t] = 1;
    }
    if (p->tr_src[0] == p->tr_src[1]) return false;
    if (p->tr_src[0] == 1) {
        double k = p->tr_k[0], o = p->tr_off[0];
        p->tr_k[0] = p->tr_k[1]; p->tr_off[0] = p->tr_off[1];
        p->tr_k[1] = k; p->tr_off[1] = o;
        p->tr_src[0] = 0; p->tr_src[1] = 1;
    }
    p->tlim = u->sc_c - 1e-7;
    p->tsgn = p->tlim > 0.0;
    return true;
#else
    (void)s; (void)u; (void)p;
    return false;
#endif
}

static bool kp2_planear(const f1_seq *s, kp2_plan *p) {
    memset(p, 0, sizeof(*p));
    if (s->n_state != 2 || s->reps == 0 || s->reps > (1ull << 31) || s->n_regs > 64) return false;
    if (s->P == 1) {
        if (!kp2_plan_paso(s, &s->u[0], p)) return false;
        p->trap = 0;
    } else if (s->P == 2) {
        if (!kp2_plan_paso(s, &s->u[1], p) || !kp2_plan_trampa(s, &s->u[0], p)) return false;
        p->trap = 1;
    } else {
        return false;
    }
    int st0 = s->state_slots[0], st1 = s->state_slots[1];
    if (!((st0 == p->xs && st1 == p->ys) || (st0 == p->ys && st1 == p->xs))) return false;
    return true;
}

/* ---------------------------------------------------------------- vuelta escalar (ruta lenta) */

typedef struct kp2_ctx {
    const f1_seq *s;
    kp2_plan p;
    double *reg;           /* ws->reg: el carril 0 sirve para la trampa exacta */
} kp2_ctx;

#define KP2_GRAD2 ((3.14159265358979323846 / 180.0) * (3.14159265358979323846 / 180.0))
#define KP2_CONSTANTES \
    const kp2_v trk[2] = {{c->p.tr_k[0], c->p.tr_k[0]}, {c->p.tr_k[1], c->p.tr_k[1]}}; \
    const kp2_v trof9[2] = {{c->p.tr_off[0] - 90.0, c->p.tr_off[0] - 90.0}, {c->p.tr_off[1] - 90.0, c->p.tr_off[1] - 90.0}}; \
    const kp2_v inv180 = {1.0 / 180.0, 1.0 / 180.0}, c180 = {180.0, 180.0}; \
    const kp2_v cA = {KP2_GRAD2 * KP2_GRAD2 / 24.0, KP2_GRAD2 * KP2_GRAD2 / 24.0}, cB = {KP2_GRAD2 * 0.5, KP2_GRAD2 * 0.5}; \
    const kp2_m uno_i = {1, 1}, cero_i = {0, 0}; \
    const kp2_v one = {1.0, 1.0}, tlim = {c->p.tlim, c->p.tlim}; \
    (void)trk; (void)trof9; (void)inv180; (void)c180; (void)cA; (void)cB; (void)uno_i; (void)cero_i; (void)one; (void)tlim;

/* Cota de la trampa (la de R2_JIT): máscara de carriles en que la condición puede ser cierta. */
#define KP2_CVT(v) __builtin_convertvector((v), kp2_m)
/* X alimenta el factor 0 e Y el 1 (kp2_plan_trampa los ordena); sin barreras: es una cota con margen de 1e-7, y
 * kp2_tramo comprueba antes que |argumento| <= 1e7 en todo el tramo. */
/* a = k·X + off en grados; |sin a| = |cos r| con r = a - 90 - 180·n, n = round((a - 90)/180), |r| <= 90. Cota de Taylor:
 * |cos r| <= 1 - w·g/2 + (w·g)²/24 con w = r² y g = (π/180)² (cA y cB llevan g). El signo de sin a es (-1)^n salvo en
 * los empates (r = ±90, |sin a| = 0, donde la cota ya es falsa). Con TSGN, el producto debe ser positivo: n0 y n1 de
 * igual paridad. */
#define KP2_COTA(AMB, X, Y, TSGN) do { \
    kp2_v a0_ = (X) * trk[0] + trof9[0], a1_ = (Y) * trk[1] + trof9[1]; \
    kp2_v n0_ = kp2_round(a0_ * inv180), n1_ = kp2_round(a1_ * inv180); \
    kp2_v r0_ = a0_ - n0_ * c180, r1_ = a1_ - n1_ * c180; \
    kp2_v w0_ = r0_ * r0_, w1_ = r1_ * r1_; \
    kp2_v u0_ = one + w0_ * (w0_ * cA - cB), u1_ = one + w1_ * (w1_ * cA - cB); \
    kp2_m gt_ = (u0_ * u1_) > tlim; \
    if (TSGN) { kp2_m p_ = (KP2_CVT(n0_) ^ KP2_CVT(n1_)) & uno_i; gt_ &= (p_ == cero_i); } \
    (AMB) = gt_; \
} while (0)

/* La cota en un punto: true si la trampa puede cumplirse (hay que decidirla con el intérprete). */
static inline bool kp2_amb1(const kp2_ctx *c, double x, double y) {
    KP2_CONSTANTES;
    kp2_m amb;
    kp2_v X = {x, x}, Y = {y, y};
    KP2_COTA(amb, X, Y, c->p.tsgn);
    return amb[0] != 0;
}

/* Una vuelta exacta de un punto: devuelve si se cumplió alguna condición; *adv cuenta los pasos. */
static int kp2_paso(const kp2_ctx *c, double *x, double *y, double cu, double cv, uint64_t *adv) {
    const kp2_plan *p = &c->p;
    int fired = 0;
    if (p->trap && kp2_amb1(c, *x, *y)) {
        const f1_seq *s = c->s;
        const f1_unit *u = &s->u[0];
        c->reg[(size_t)p->xs * F1_L] = *x;
        c->reg[(size_t)p->ys * F1_L] = *y;
        int idx[1] = {0};
        f1_ir_list(s->insns, u->pre0, u->post1, c->reg, idx, 1);
        if (c->reg[(size_t)u->cond_reg * F1_L] != 0.0) {
            if (p->tdst) *y = p->tval;
            else *x = p->tval;
            fired = 1;
        }
    }
    double xv = *x, yv = *y;
    double xx = xv * xv; KP2_BV(xx);
    double yy = yv * yv; KP2_BV(yy);
    double sum = xx + yy; KP2_BV(sum);
    if (sum < p->rad) {
        double pr = xv * yv; KP2_BV(pr);
        double t = p->k2 * pr; KP2_BV(t);
        double un = cu + t; KP2_BV(un);
        double d = p->dyx ? yy - xx : xx - yy; KP2_BV(d);
        double vn = cv + d; KP2_BV(vn);
        *x = un;
        *y = vn;
        (*adv)++;
        fired = 1;
    }
    return fired;
}

/* ---------------------------------------------------------------- núcleo */

typedef struct kp2_io {
    const double *IX, *IY, *ICU, *ICV;
    double *OX, *OY;
    uint64_t *OADV;
    uint8_t *OFIN;         /* para el censo y las pruebas: 1 fin por no cumplir, 2 por vueltas, 3 por ciclo */
    int n, next;
    uint64_t reps;
} kp2_io;

typedef struct kp2_slot {
    kp2_v x, y, cu, cv, sx, sy, x2, y2;
    kp2_m on;
    int id[2];
    int64_t start[2], base[2], snapit[2], snapnext[2], win[2], ev[2];
    uint64_t snapadv[2];
} kp2_slot;

#ifdef KRIPTA_KP2_DIAG
#include <time.h>
static double kp2_d_ns(void) { struct timespec q; clock_gettime(CLOCK_MONOTONIC, &q); return q.tv_sec * 1e9 + q.tv_nsec; }
static _Atomic long long kp2_d_t_nucleo, kp2_d_t_tramo, kp2_d_vc;
static _Atomic long long kp2_d_fin[4], kp2_d_lam_le64, kp2_d_lam_gt64, kp2_d_vueltas, kp2_d_lentas, kp2_d_puntos[3];
#endif

/* Marca de evento del carril: instantánea o fin. Con KP2_PAR las instantáneas caen en vueltas globales pares (al final
 * de un par), y así se toman con el estado del par sin rehacerlo. */
static inline void kp2_prog(kp2_slot *S, const kp2_io *io, int l) {
    if (KP2_PAR && ((S->start[l] + S->snapnext[l]) & 1)) S->snapnext[l]++;
    int64_t e = S->start[l] + S->snapnext[l], f = S->start[l] + (int64_t)io->reps;
    S->ev[l] = e < f ? e : f;
}

static void kp2_cargar(const kp2_ctx *c, kp2_slot *S, kp2_io *io, int l, int64_t tn) {
    double *x = (double *)&S->x, *y = (double *)&S->y, *cu = (double *)&S->cu, *cv = (double *)&S->cv;
    double *sx = (double *)&S->sx, *sy = (double *)&S->sy;
    long long *on = (long long *)&S->on;
    if (io->next < io->n) {
        int id = io->next++;
        S->id[l] = id;
        x[l] = io->IX[id];
        y[l] = io->IY[id];
        cu[l] = c->p.cu >= 0 ? io->ICU[id] : c->p.cuc;
        cv[l] = c->p.cv >= 0 ? io->ICV[id] : c->p.cvc;
        sx[l] = x[l];
        sy[l] = y[l];
        on[l] = -1;
        S->start[l] = S->base[l] = tn;
        S->snapit[l] = 0;
        S->snapadv[l] = 0;
        S->win[l] = KP2_W0;
        S->snapnext[l] = KP2_W0;
        kp2_prog(S, io, l);
    } else {
        S->id[l] = -1;
        x[l] = y[l] = cu[l] = cv[l] = 0.0;
        sx[l] = sy[l] = 1.0;
        on[l] = 0;
        S->ev[l] = INT64_MAX;
    }
}

static void kp2_terminar(kp2_slot *S, kp2_io *io, int l, double xv, double yv, uint64_t adv, int motivo) {
    int id = S->id[l];
    io->OX[id] = xv;
    io->OY[id] = yv;
    io->OADV[id] = adv;
    if (io->OFIN) io->OFIN[id] = (uint8_t)motivo;
#ifdef KRIPTA_KP2_DIAG
    kp2_d_fin[motivo & 3]++;
#endif
}

/* Ruta lenta: rehace en escalar la vuelta tn de los dos carriles (desde el estado de antes) y trata los eventos. */
__attribute__((noinline))
static void kp2_lento(const kp2_ctx *c, kp2_slot *S, kp2_io *io, int64_t tn) {
#ifdef KRIPTA_KP2_DIAG
    kp2_d_lentas++;
#endif
    for (int l = 0; l < 2; l++) {
        if (S->id[l] < 0) continue;
        double *xa = (double *)&S->x, *ya = (double *)&S->y;
        double xv = xa[l], yv = ya[l];
        double cu = ((double *)&S->cu)[l], cv = ((double *)&S->cv)[l];
        uint64_t adv = (uint64_t)((tn - 1) - S->base[l]);
        int fired = kp2_paso(c, &xv, &yv, cu, cv, &adv);
        uint64_t it = (uint64_t)(tn - S->start[l]);
        if (!fired) { kp2_terminar(S, io, l, xv, yv, adv, 1); kp2_cargar(c, S, io, l, tn); continue; }
        if (it >= io->reps) { kp2_terminar(S, io, l, xv, yv, adv, 2); kp2_cargar(c, S, io, l, tn); continue; }
        double *sx = (double *)&S->sx, *sy = (double *)&S->sy;
        if (kp2_bits(xv) == kp2_bits(sx[l]) && kp2_bits(yv) == kp2_bits(sy[l])) {
            /* Ciclo exacto: el estado de la vuelta it es el de snapit. */
            uint64_t lam = it - (uint64_t)S->snapit[l];
#ifdef KRIPTA_KP2_DIAG
            if (lam <= 64) kp2_d_lam_le64++; else kp2_d_lam_gt64++;
#endif
            uint64_t rem = io->reps - it, q = rem / lam, rr = rem % lam;
            adv += q * (adv - S->snapadv[l]);
            for (uint64_t k = 0; k < rr; k++)
                if (!kp2_paso(c, &xv, &yv, cu, cv, &adv)) break;
            kp2_terminar(S, io, l, xv, yv, adv, 3);
            kp2_cargar(c, S, io, l, tn);
            continue;
        }
        if ((int64_t)it >= S->snapnext[l]) {
            sx[l] = xv;
            sy[l] = yv;
            S->snapit[l] = (int64_t)it;
            S->snapadv[l] = adv;
            S->win[l] += S->win[l] >> KP2_WS;
            S->snapnext[l] = (int64_t)it + S->win[l];
        }
        xa[l] = xv;
        ya[l] = yv;
        S->base[l] = tn - (int64_t)adv;
        kp2_prog(S, io, l);
    }
}

/* Marca de vuelta sin eventos de datos (la vuelta rápida vale): fin por número de vueltas o renovación de la
 * instantánea en los carriles cuya marca es tn. */
__attribute__((noinline))
static void kp2_marca(const kp2_ctx *c, kp2_slot *S, kp2_io *io, int64_t tn) {
    for (int l = 0; l < 2; l++) {
        if (S->id[l] < 0 || S->ev[l] != tn) continue;
        double *xa = (double *)&S->x, *ya = (double *)&S->y;
        uint64_t it = (uint64_t)(tn - S->start[l]), adv = (uint64_t)(tn - S->base[l]);
        if (it >= io->reps) { kp2_terminar(S, io, l, xa[l], ya[l], adv, 2); kp2_cargar(c, S, io, l, tn); continue; }
        double *sx = (double *)&S->sx, *sy = (double *)&S->sy;
        sx[l] = xa[l];
        sy[l] = ya[l];
        S->snapit[l] = (int64_t)it;
        S->snapadv[l] = adv;
        S->win[l] += S->win[l] >> KP2_WS;
        S->snapnext[l] = (int64_t)it + S->win[l];
        kp2_prog(S, io, l);
    }
}


/* Una vuelta rápida de una ranura: si nada pasa, el estado avanza sin condiciones; si no, una sola rama. */
#define KP2_UNA(S, X, Y, CU, CV, SX, SY, ON, EV0, EV1, ACT, TRAP) do { \
    if (ACT) { \
        kp2_m amb_ = {0, 0}; \
        if (TRAP) KP2_COTA(amb_, X, Y, kp2_TSGN); \
        kp2_v xx_ = (X) * (X); KP2_BV(xx_); \
        kp2_v yy_ = (Y) * (Y); KP2_BV(yy_); \
        kp2_v su_ = xx_ + yy_; KP2_BV(su_); \
        kp2_v pr_ = (X) * (Y); KP2_BV(pr_); \
        kp2_v t_ = k2v * pr_; KP2_BV(t_); \
        kp2_v un_ = (CU) + t_; KP2_BV(un_); \
        kp2_v dd_ = dyx ? yy_ - xx_ : xx_ - yy_; KP2_BV(dd_); \
        kp2_v vn_ = (CV) + dd_; KP2_BV(vn_); \
        kp2_m tr_ = (~(su_ < radv)) | ((un_ == (SX)) & (vn_ == (SY))) | amb_; \
        if (kp2_ONM) tr_ &= (ON); \
        if (__builtin_expect(((tr_[0] | tr_[1]) != 0) | (tn == (EV0)) | (tn == (EV1)), 0)) { \
            if ((tr_[0] | tr_[1]) == 0) { (S)->x = un_; (S)->y = vn_; kp2_marca(c, (S), io, tn); } \
            else { (S)->x = (X); (S)->y = (Y); kp2_lento(c, (S), io, tn); } \
            (X) = (S)->x; (Y) = (S)->y; (CU) = (S)->cu; (CV) = (S)->cv; \
            (SX) = (S)->sx; (SY) = (S)->sy; (ON) = (S)->on; \
            (EV0) = (S)->ev[0]; (EV1) = (S)->ev[1]; \
            (ACT) = ((S)->id[0] >= 0) | ((S)->id[1] >= 0); \
        } else { \
            (X) = un_; (Y) = vn_; \
        } \
    } \
} while (0)

/* Par de vueltas tn+1, tn+2 con algún evento: si solo hay marcas en tn+2, vale el estado del par; si no, las dos
 * vueltas se rehacen una a una por la ruta lenta. */
__attribute__((noinline))
static void kp2_evento2(const kp2_ctx *c, kp2_slot *S, kp2_io *io, int64_t tn, int datos) {
    if (!datos && S->ev[0] != tn + 1 && S->ev[1] != tn + 1) {
        S->x = S->x2;
        S->y = S->y2;
        kp2_marca(c, S, io, tn + 2);
        return;
    }
    kp2_lento(c, S, io, tn + 1);
    kp2_lento(c, S, io, tn + 2);
}

#define KP2_PASO(X, Y, CU, CV, UN, VN, SU) \
    kp2_v UN, VN, SU; { \
        kp2_v xx_ = (X) * (X); KP2_BV(xx_); \
        kp2_v yy_ = (Y) * (Y); KP2_BV(yy_); \
        SU = xx_ + yy_; KP2_BV(SU); \
        kp2_v pr_ = (X) * (Y); KP2_BV(pr_); \
        kp2_v t_ = k2v * pr_; KP2_BV(t_); \
        UN = (CU) + t_; KP2_BV(UN); \
        kp2_v dd_ = dyx ? yy_ - xx_ : xx_ - yy_; KP2_BV(dd_); \
        VN = (CV) + dd_; KP2_BV(VN); }

/* Dos vueltas de una ranura. Sin trampa, los carriles vacíos (0, 0, c = 0) no disparan nada y no hace falta máscara. */
#define KP2_DOS(S, X, Y, CU, CV, SX, SY, ON, EV0, EV1, ACT, TRAP) do { \
    if (ACT) { \
        kp2_m amb_ = {0, 0}, amb2_ = {0, 0}; \
        if (TRAP) KP2_COTA(amb_, X, Y, kp2_TSGN); \
        KP2_PASO(X, Y, CU, CV, un_, vn_, su_); \
        if (TRAP) KP2_COTA(amb2_, un_, vn_, kp2_TSGN); \
        KP2_PASO(un_, vn_, CU, CV, un2_, vn2_, su2_); \
        kp2_m tr_ = (~(su_ < radv)) | (~(su2_ < radv)) | ((un2_ == (SX)) & (vn2_ == (SY))) | amb_ | amb2_; \
        if (kp2_ONM) tr_ &= (ON); \
        int64_t em_ = (EV0) < (EV1) ? (EV0) : (EV1); \
        if (__builtin_expect(((tr_[0] | tr_[1]) != 0) | (em_ <= tn + 2), 0)) { \
            (S)->x = (X); (S)->y = (Y); (S)->x2 = un2_; (S)->y2 = vn2_; \
            kp2_evento2(c, (S), io, tn, (tr_[0] | tr_[1]) != 0); \
            (X) = (S)->x; (Y) = (S)->y; (CU) = (S)->cu; (CV) = (S)->cv; \
            (SX) = (S)->sx; (SY) = (S)->sy; (ON) = (S)->on; \
            (EV0) = (S)->ev[0]; (EV1) = (S)->ev[1]; \
            (ACT) = ((S)->id[0] >= 0) | ((S)->id[1] >= 0); \
        } else { \
            (X) = un2_; (Y) = vn2_; \
        } \
    } \
} while (0)

#ifdef KRIPTA_KP2_DIAG
#define KP2_DVC kp2_d_vc++
#else
#define KP2_DVC (void)0
#endif
/* Una función por combinación (constantes de compilación): DYX (Y ← V + (Y² − X²) o + (X² − Y²)), TSGN (prueba de
 * signos de la trampa) y ONM (máscara de carriles vivos: hace falta solo si la cota de la trampa puede ser cierta en
 * los carriles vacíos, (0, 0); si no, un carril vacío no dispara nada: no escapa, no cumple la trampa y su
 * instantánea (1, 1) no se repite). Así no se lee el plan en el bucle y hay menos registros vivos. */
#define KP2_NUCLEO(NOMBRE, TRAP, DYX, TSGN, ONM) \
static void NOMBRE(const kp2_ctx *c, kp2_io *io) { \
    const kp2_v radv = {c->p.rad, c->p.rad}, k2v = {c->p.k2, c->p.k2}; \
    const int dyx = (DYX); \
    enum { kp2_TSGN = (TSGN), kp2_ONM = (ONM), kp2_NS = (TRAP) ? KP2_SLOTS_T : KP2_SLOTS }; \
    KP2_CONSTANTES; \
    kp2_slot SL[4]; \
    int64_t tn = 0; \
    for (int k = 0; k < 4; k++) { \
        if (k < kp2_NS) { kp2_cargar(c, &SL[k], io, 0, 0); kp2_cargar(c, &SL[k], io, 1, 0); } \
        else { int n_ = io->n; io->n = 0; kp2_cargar(c, &SL[k], io, 0, 0); kp2_cargar(c, &SL[k], io, 1, 0); io->n = n_; } \
    } \
    kp2_v x0 = SL[0].x, y0 = SL[0].y, cu0 = SL[0].cu, cv0 = SL[0].cv, sx0 = SL[0].sx, sy0 = SL[0].sy; kp2_m on0 = SL[0].on; \
    kp2_v x1 = SL[1].x, y1 = SL[1].y, cu1 = SL[1].cu, cv1 = SL[1].cv, sx1 = SL[1].sx, sy1 = SL[1].sy; kp2_m on1 = SL[1].on; \
    kp2_v x2 = SL[2].x, y2 = SL[2].y, cu2 = SL[2].cu, cv2 = SL[2].cv, sx2 = SL[2].sx, sy2 = SL[2].sy; kp2_m on2 = SL[2].on; \
    kp2_v x3 = SL[3].x, y3 = SL[3].y, cu3 = SL[3].cu, cv3 = SL[3].cv, sx3 = SL[3].sx, sy3 = SL[3].sy; kp2_m on3 = SL[3].on; \
    int64_t e00 = SL[0].ev[0], e01 = SL[0].ev[1], e10 = SL[1].ev[0], e11 = SL[1].ev[1], e20 = SL[2].ev[0], e21 = SL[2].ev[1]; \
    int64_t e30 = SL[3].ev[0], e31 = SL[3].ev[1]; \
    int a0 = (SL[0].id[0] >= 0) | (SL[0].id[1] >= 0); \
    int a1 = kp2_NS > 1 && ((SL[1].id[0] >= 0) | (SL[1].id[1] >= 0)); \
    int a2 = kp2_NS > 2 && ((SL[2].id[0] >= 0) | (SL[2].id[1] >= 0)); \
    int a3 = kp2_NS > 3 && ((SL[3].id[0] >= 0) | (SL[3].id[1] >= 0)); \
    if (KP2_PAR) { \
        while (a0 | a1 | a2 | a3) { \
            KP2_DVC; \
            KP2_DOS(&SL[0], x0, y0, cu0, cv0, sx0, sy0, on0, e00, e01, a0, TRAP); \
            if (kp2_NS > 1) KP2_DOS(&SL[1], x1, y1, cu1, cv1, sx1, sy1, on1, e10, e11, a1, TRAP); \
            if (kp2_NS > 2) KP2_DOS(&SL[2], x2, y2, cu2, cv2, sx2, sy2, on2, e20, e21, a2, TRAP); \
            if (kp2_NS > 3) KP2_DOS(&SL[3], x3, y3, cu3, cv3, sx3, sy3, on3, e30, e31, a3, TRAP); \
            tn += 2; \
        } \
    } else { \
        while (a0 | a1 | a2 | a3) { \
            tn++; \
            KP2_DVC; \
            KP2_UNA(&SL[0], x0, y0, cu0, cv0, sx0, sy0, on0, e00, e01, a0, TRAP); \
            if (kp2_NS > 1) KP2_UNA(&SL[1], x1, y1, cu1, cv1, sx1, sy1, on1, e10, e11, a1, TRAP); \
            if (kp2_NS > 2) KP2_UNA(&SL[2], x2, y2, cu2, cv2, sx2, sy2, on2, e20, e21, a2, TRAP); \
            if (kp2_NS > 3) KP2_UNA(&SL[3], x3, y3, cu3, cv3, sx3, sy3, on3, e30, e31, a3, TRAP); \
        } \
    } \
    _Static_assert(KP2_SLOTS >= 1 && kp2_NS <= 4 && KP2_SLOTS_T >= 1 && KP2_SLOTS_T <= 4, "kp2_NS"); \
    (void)cu1; (void)cv1; (void)sx1; (void)sy1; (void)on1; (void)e10; (void)e11; \
    (void)cu2; (void)cv2; (void)sx2; (void)sy2; (void)on2; (void)e20; (void)e21; \
    (void)cu3; (void)cv3; (void)sx3; (void)sy3; (void)on3; (void)e30; (void)e31; \
}
KP2_NUCLEO(kp2_n_p0, 0, 0, 0, 0)
KP2_NUCLEO(kp2_n_p1, 0, 1, 0, 0)
KP2_NUCLEO(kp2_n_t000, 1, 0, 0, 0)
KP2_NUCLEO(kp2_n_t001, 1, 0, 0, 1)
KP2_NUCLEO(kp2_n_t010, 1, 0, 1, 0)
KP2_NUCLEO(kp2_n_t011, 1, 0, 1, 1)
KP2_NUCLEO(kp2_n_t100, 1, 1, 0, 0)
KP2_NUCLEO(kp2_n_t101, 1, 1, 0, 1)
KP2_NUCLEO(kp2_n_t110, 1, 1, 1, 0)
KP2_NUCLEO(kp2_n_t111, 1, 1, 1, 1)

static inline bool kp2_amb1(const kp2_ctx *c, double x, double y);
static void kp2_correr(const kp2_ctx *c, kp2_io *io) {
    io->next = 0;
    if (!c->p.trap) {
        if (c->p.dyx) kp2_n_p1(c, io);
        else kp2_n_p0(c, io);
        return;
    }
    static void (*const tab[8])(const kp2_ctx *, kp2_io *) = {
        kp2_n_t000, kp2_n_t001, kp2_n_t010, kp2_n_t011, kp2_n_t100, kp2_n_t101, kp2_n_t110, kp2_n_t111};
    int onm = kp2_amb1(c, 0.0, 0.0);
    tab[(c->p.dyx ? 4 : 0) + (c->p.tsgn ? 2 : 0) + onm](c, io);
}

/* ---------------------------------------------------------------- autoprueba y enganche */

/* Referencia: vueltas una a una con el intérprete de F1 (f1_ir_list) en el carril l, como F1 sin Brent. */
static void kp2_ref(const f1_seq *s, double *reg, int l, uint64_t reps) {
    double tmp[BP_PS_SLOT_MAX];
    int idx[1] = {l};
    for (uint64_t it = 0; it < reps; it++) {
        int fired = 0;
        for (int q = 0; q < s->P; q++) {
            const f1_unit *u = &s->u[q];
            f1_ir_list(s->insns, u->pre0, u->post1, reg, idx, 1);
            if (!(reg[(size_t)u->cond_reg * F1_L + l] != 0.0)) continue;
            f1_ir_list(s->insns, u->post1, u->body1, reg, idx, 1);
            for (int o = 0; o < u->n_out; o++) tmp[o] = reg[(size_t)u->out[o].src * F1_L + l];
            for (int o = 0; o < u->n_out; o++) reg[(size_t)u->out[o].slot * F1_L + l] = tmp[o];
            for (int k = 0; k < s->n_cnt; k++)
                if (u->cnt_on[k]) { double *x = &reg[(size_t)s->cnt_slots[k] * F1_L + l]; *x = *x + u->cnt_delta[k]; }
            fired = 1;
        }
        if (!fired) break;
    }
}

/* Compara el núcleo con la referencia en F1_L puntos de escalas variadas y con varias cuentas de vueltas (incluidas
 * algunas que obligan a saltar ciclos y a rellenar carriles). */
static bool kp2_probar(const kp2_ctx *c0, f1_ws *ws) {
    const f1_seq *s = c0->s;
    enum { NP = KP2_PRUEBA_NP };
    double *ref = (double *)calloc((size_t)s->n_regs * F1_L, sizeof(double));
    double *buf = (double *)malloc((size_t)NP * 8 * sizeof(double));
    uint64_t *adv = (uint64_t *)malloc((size_t)NP * sizeof(uint64_t));
    bool ok = ref && buf && adv;
    static const uint64_t cuentas[3] = {7, 97, KP2_PRUEBA_LARGA};
    uint64_t g = 0x9E3779B97F4A7C15ull;
    for (int ronda = 0; ok && ronda < 3; ronda++) {
        uint64_t reps = cuentas[ronda] < s->reps ? cuentas[ronda] : s->reps;
        double *IX = buf, *IY = buf + NP, *ICU = buf + 2 * NP, *ICV = buf + 3 * NP, *OX = buf + 4 * NP, *OY = buf + 5 * NP;
        for (int i = 0; i < NP; i++) {
            double v[4];
            for (int q = 0; q < 4; q++) {
                g = g * 6364136223846793005ull + 1442695040888963407ull;
                v[q] = ((double)(g >> 11) * (1.0 / 9007199254740992.0)) * 2.0 - 1.0;
            }
            static const double esc[6] = {0.25, 0.6, 1.0, 1.5, 2.5, 100.0};
            double e = esc[(i + ronda) % 6];
            IX[i] = v[0] * e; IY[i] = v[1] * e;
            ICU[i] = v[2] * 0.8; ICV[i] = v[3] * 0.8;
            if (i % 9 == 4) { ICU[i] = -1.0; ICV[i] = 0.0; IX[i] = 0.0; IY[i] = 0.0; }   /* puntos fijos y ciclos */
            if (i % 9 == 7) { ICU[i] = -0.1; ICV[i] = 0.65; }
            if (i == 5) IX[i] = -0.0;
        }
        kp2_io io = {IX, IY, ICU, ICV, OX, OY, adv, NULL, NP, 0, reps};
        kp2_correr(c0, &io);
        for (int i = 0; ok && i < NP; i++) {
            for (int k = 0; k < s->n_regs; k++) ref[(size_t)k * F1_L] = 0.0;
            for (int k = 0; k < s->n_consts; k++) ref[(size_t)(s->R + k) * F1_L] = s->consts[k];
            ref[(size_t)c0->p.xs * F1_L] = IX[i];
            ref[(size_t)c0->p.ys * F1_L] = IY[i];
            if (c0->p.cu >= 0) ref[(size_t)c0->p.cu * F1_L] = ICU[i];
            if (c0->p.cv >= 0) ref[(size_t)c0->p.cv * F1_L] = ICV[i];
            if (c0->p.cnt >= 0) ref[(size_t)c0->p.cnt * F1_L] = 0.0;
            kp2_ref(s, ref, 0, reps);
            if (kp2_bits(ref[(size_t)c0->p.xs * F1_L]) != kp2_bits(OX[i]) ||
                kp2_bits(ref[(size_t)c0->p.ys * F1_L]) != kp2_bits(OY[i])) ok = false;
            if (c0->p.cnt >= 0 && ref[(size_t)c0->p.cnt * F1_L] != (double)adv[i] * c0->p.d) ok = false;
        }
    }
    free(ref); free(buf); free(adv);
    (void)ws;
    return ok;
}

#if defined(KRIPTA_KP2_DIAG)
#include <stdio.h>
__attribute__((destructor)) static void kp2_d_imprimir(void) {
    fprintf(stderr, "KP2_FIRM: tramos P1 %lld P2 %lld; fines: no cumple %lld, vueltas %lld, ciclo %lld (periodo <=64 %lld, >64 %lld); "
            "rutas lentas %lld; tiempo núcleo %.1f ms, tramo %.1f ms; vueltas-ranura %lld\n", (long long)kp2_d_puntos[1], (long long)kp2_d_puntos[2], (long long)kp2_d_fin[1],
            (long long)kp2_d_fin[2], (long long)kp2_d_fin[3], (long long)kp2_d_lam_le64, (long long)kp2_d_lam_gt64,
            (long long)kp2_d_lentas, kp2_d_t_nucleo / 1e6, kp2_d_t_tramo / 1e6, (long long)kp2_d_vc);
}
#endif

#if defined(KRIPTA_KP2_CENSO)
#include <stdio.h>
/* Censo (solo para medir políticas): por punto, vuelta de entrada mu y periodo lambda exactos (Brent con igualdad de
 * bits sobre X e Y) o la vuelta en que deja de cumplirse; una línea «P reps fin mu lambda» en KP2_CENSO. */
static void kp2_censo(const kp2_ctx *c, double x0, double y0, double cu, double cv, uint64_t reps) {
    static FILE *f;
    if (!f) { const char *e = getenv("KP2_CENSO"); f = fopen(e ? e : "kp2_censo.txt", "a"); if (!f) return; }
    double tx = x0, ty = y0, hx = x0, hy = y0;
    uint64_t n = 0, pot = 1, lam = 0, adv = 0;
    for (;;) {
        if (!kp2_paso(c, &hx, &hy, cu, cv, &adv)) { fprintf(f, "%d %llu E %llu 0\n", c->s->P, (unsigned long long)reps, (unsigned long long)(n + 1)); return; }
        n++;
        if (n >= reps) { fprintf(f, "%d %llu R %llu 0\n", c->s->P, (unsigned long long)reps, (unsigned long long)n); return; }
        lam++;
        if (kp2_bits(tx) == kp2_bits(hx) && kp2_bits(ty) == kp2_bits(hy)) break;
        if (lam == pot) { tx = hx; ty = hy; pot *= 2; lam = 0; }
    }
    tx = x0; ty = y0; hx = x0; hy = y0;
    for (uint64_t k = 0; k < lam; k++) kp2_paso(c, &hx, &hy, cu, cv, &adv);
    uint64_t mu = 0;
    while (!(kp2_bits(tx) == kp2_bits(hx) && kp2_bits(ty) == kp2_bits(hy))) {
        kp2_paso(c, &tx, &ty, cu, cv, &adv);
        kp2_paso(c, &hx, &hy, cu, cv, &adv);
        mu++;
    }
    fprintf(f, "%d %llu C %llu %llu\n", c->s->P, (unsigned long long)reps, (unsigned long long)mu, (unsigned long long)lam);
}
#endif

/* Hilo: memoria de trabajo de los arrays de entrada y salida. */
static _Thread_local double kp2_tb[8][KP2_N];
static _Thread_local uint64_t kp2_tadv[KP2_N];

/* Enganche desde f2_run_seq: el tramo para los puntos de la lista. false si no encaja (no se ha tocado nada). */
static bool kp2_tramo(const f1_seq *s, f1_ws *ws, const int *list, int nlist, const int *spv, const uint64_t *remp) {
    if (remp || nlist <= 0 || nlist > KP2_N) return false;
    int estado = __atomic_load_n(&((f1_seq *)s)->kp2_estado, __ATOMIC_ACQUIRE);
    if (estado < 0 || estado == 2) return false;   /* 2: otro hilo hace la autoprueba; mientras, F2 */
    kp2_ctx c;
    c.s = s;
    c.reg = ws->reg;
    if (!kp2_planear(s, &c.p)) {
        __atomic_store_n(&((f1_seq *)s)->kp2_estado, -1, __ATOMIC_RELEASE);
        return false;
    }
    /* constantes en el carril 0 (para la trampa exacta) */
    for (int k = 0; k < s->n_consts; k++) ws->reg[(size_t)(s->R + k) * F1_L] = s->consts[k];
    if (estado == 0) {
        /* Solo un hilo hace la autoprueba (antes la hacían todos a la vez al empezar la página: con 12 hilos eso
         * era trabajo repetido en cada hilo y no escalaba). Los demás siguen por F2 hasta que acabe. */
        int cero = 0;
        if (!__atomic_compare_exchange_n(&((f1_seq *)s)->kp2_estado, &cero, 2, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return false;
        bool ok = kp2_probar(&c, ws);
        __atomic_store_n(&((f1_seq *)s)->kp2_estado, ok ? 1 : -1, __ATOMIC_RELEASE);
        if (!ok) return false;
        for (int k = 0; k < s->n_consts; k++) ws->reg[(size_t)(s->R + k) * F1_L] = s->consts[k];
    }
    /* Entradas: banderas de los huecos modificados a 0 y contador entero acotado; si no, F2. */
    double *IX = kp2_tb[0], *IY = kp2_tb[1], *ICU = kp2_tb[2], *ICV = kp2_tb[3], *OX = kp2_tb[4], *OY = kp2_tb[5];
    for (int q = 0; q < nlist; q++) {
        int px = list[q], sp = spv[px];
        const double *stk = ws->stk + (size_t)px * BP_PS_STACK_MAX;
        const uint8_t *isb = ws->isb + (size_t)px * BP_PS_STACK_MAX;
        for (int m = 0; m < s->n_mod; m++) if (isb[sp - 1 - s->mod_slots[m]]) return false;
        if (c.p.cnt >= 0) {
            double v = stk[sp - 1 - c.p.cnt];
            if (!(fabs(v) < 1099511627776.0 && floor(v) == v)) return false;
        }
        IX[q] = stk[sp - 1 - c.p.xs];
        IY[q] = stk[sp - 1 - c.p.ys];
        ICU[q] = c.p.cu >= 0 ? stk[sp - 1 - c.p.cu] : 0.0;
        ICV[q] = c.p.cv >= 0 ? stk[sp - 1 - c.p.cv] : 0.0;
    }
    /* Cota de |X|, |Y| en todo el tramo: los argumentos de la trampa caben en |a| <= 1e7 (ver KP2_COTA). */
    if (c.p.trap) {
        double B = fabs(c.p.tval), km = fmax(fabs(c.p.tr_k[0]), fabs(c.p.tr_k[1]));
        double gx = fabs(c.p.k2) * c.p.rad * 0.5, gy = c.p.rad;
        if (!(c.p.rad > 0.0 && c.p.rad < 1e6 && fabs(c.p.k2) < 1e6)) return false;
        for (int q = 0; q < nlist; q++) {
            double cu = c.p.cu >= 0 ? ICU[q] : c.p.cuc, cv = c.p.cv >= 0 ? ICV[q] : c.p.cvc;
            B = fmax(B, fmax(fmax(fabs(IX[q]), fabs(IY[q])), fmax(fabs(cu) + gx, fabs(cv) + gy)));
        }
        if (!(B * km + 360.0 <= 1e7)) return false;
    }
#ifdef KRIPTA_KP2_DIAG
    kp2_d_puntos[s->P]++;
#endif
    kp2_io io = {IX, IY, ICU, ICV, OX, OY, kp2_tadv, NULL, nlist, 0, s->reps};
#ifdef KRIPTA_KP2_DIAG
    double t0_ = kp2_d_ns();
#endif
    kp2_correr(&c, &io);
#ifdef KRIPTA_KP2_DIAG
    kp2_d_t_nucleo += (long long)(kp2_d_ns() - t0_);
#endif
#if defined(KRIPTA_KP2_CENSO)
    for (int q = 0; q < nlist; q++) kp2_censo(&c, IX[q], IY[q], c.p.cu >= 0 ? ICU[q] : c.p.cuc, c.p.cv >= 0 ? ICV[q] : c.p.cvc, s->reps);
#endif
    for (int q = 0; q < nlist; q++) {
        int px = list[q], sp = spv[px];
        double *stk = ws->stk + (size_t)px * BP_PS_STACK_MAX;
        stk[sp - 1 - c.p.xs] = OX[q];
        stk[sp - 1 - c.p.ys] = OY[q];
        if (c.p.cnt >= 0 && kp2_tadv[q]) {
            double *v = &stk[sp - 1 - c.p.cnt];
            *v = *v + (double)((int64_t)kp2_tadv[q] * (int64_t)c.p.d);
        }
    }
    return true;
}

#else /* !KP2F_OK */
static bool kp2_tramo(const f1_seq *s, f1_ws *ws, const int *list, int nlist, const int *spv, const uint64_t *remp) {
    (void)s; (void)ws; (void)list; (void)nlist; (void)spv; (void)remp;
    return false;
}
#endif
