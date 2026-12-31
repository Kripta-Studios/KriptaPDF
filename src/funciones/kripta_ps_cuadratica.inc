/* SPDX-License-Identifier: AGPL-3.0-only */
/* KP2_FIRM (Kripta Studios, 2026-12-19): núcleo en flujo para tramos F2 de paso cuadrático (con o sin
 * trampa de senos). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). Esquema adaptado de kret-pdf-engine, etiqueta
 * arena-5f0974a (commit 5f0974a), src/bp_ps_fast.h (PSF_P_ONE, psf_p_slow, psf_p_step: 3 ranuras de 2 carriles
 * float64 en registros, relleno carril a carril, comparación con la instantánea en cada vuelta) y src/funciones/bp_ps.c
 * (pair_quadratic: reconocer el paso por dependencias), (c) no0bie, AGPL-3.0-only. Cambios frente a upstream:
 *  - Igualdad de bits siempre (también en lo que upstream hace con tolerancia 1e-15 en los tramos IF).
 *  - Salida por rama, sin mezclar: la vuelta rápida calcula el paso sin condiciones; escape, trampa dudosa o
 *    cierta, igualdad con la instantánea, fin y renovación de la instantánea salen todos por una sola rama a la
 *    ruta lenta, que rehace esa vuelta en escalar con las mismas operaciones IEEE. Así la cadena de cada vuelta es
 *    solo x·y → ·k → +c (upstream mezcla la trampa en el estado con bsl y la mete en la cadena).
 *  - El contador sale de las marcas de vuelta, no de un vector.
 *  - Ventana de Brent creciente por carril (KP2_W0, KP2_WS), no fija de 64: ve periodos de cualquier longitud.
 *  - La trampa usa la cota de R2_JIT, solo para descartar; la decisión exacta la toma el intérprete de
 *    F1 (f1_ir_list, con el seno de libm, como el intérprete).
 *  - Al primer uso de cada tramo, autoprueba bit a bit contra el intérprete de F1 vuelta a vuelta (como
 *    r2_jit_probar); si algo no coincide, el tramo sigue por F2.
 *  - Ranuras de 2 carriles en arm64; en x86-64, de 4 (AVX2) u 8 (AVX-512F) si la CPU los tiene (kp2_correr elige al
 *    ejecutar) y si no de 2 (SSE2). Cada carril hace las mismas operaciones con cualquier ancho
 *    (kripta_ps_cuadratica_nucleo.inc se incluye una vez por ancho). Una marca de vuelta por ranura (la menor de sus
 *    carriles).
 * El paso que se reconoce (por la forma del IR, no por constantes ni número de vueltas):
 *   unidad paso:   c = (A·A + B·B) < K (o <= K);  si c: X ← ±U + k·(X·Y), Y' ← ±V + (P·P − Q·Q), contador += d
 *   con abs y neg donde sea: en X, en Y, en el producto, en k·X·Y o en la resta (kp2_termino)
 *   unidad trampa: c = c0 < sin|cos(a0)·sin|cos(a1), con a_t = hueco·const; si c: hueco ← const
 * con {A,B} = {X,Y} = {P,Q} los dos huecos de estado, U y V huecos que no cambian o constantes. Exactitud: el
 * resultado de cada punto es el de ejecutar las vueltas una a una (como F1), porque la ruta rápida hace las mismas
 * operaciones IEEE sin contraer (barreras de compilador), y cualquier vuelta con un evento se rehace en escalar.
 * Solo se incluye desde kripta_ps_tramos_ejecuta.inc bajo KRIPTA_KP2_FIRM. */

#define KP2F_OK 1      /* lo mira tests/funciones/tipo4_diferencial.c */
#define KP2_W0 16      /* primera ventana de Brent (vueltas) */
#define KP2_WS 3       /* crecimiento: w += w >> KP2_WS */
#define KP2_N 4096     /* puntos por llamada del núcleo (F1_CHUNK) */
/* Entradas y salidas del núcleo. Van con la memoria de trabajo de quien pinta, y solo si hacen falta. No por hilo: macOS reserva y
 * rellena todas las variables _Thread_local de un hilo la primera vez que toca una, y con estas eran cuatro veces más. */
typedef struct kp2_mesa {
    double ix[KP2_N], iy[KP2_N], icu[KP2_N], icv[KP2_N], ox[KP2_N], oy[KP2_N];
    uint64_t adv[KP2_N];
} kp2_mesa;
/* Autoprueba (kp2_probar): vueltas de la ronda larga. Bastan para puntos fijos, ciclos, escapes y periodos largos; con
 * más, el intérprete tarda demasiado en los tramos con trampa de senos. */
#define KP2_PRUEBA_LARGA 401

#if defined(__aarch64__)
#include <arm_neon.h>
#define KP2_BV(v) __asm__("" : "+w"(v))
#else
#include <immintrin.h>
#define KP2_BV(v) __asm__("" : "+v"(v))    /* admite los 32 registros de AVX-512 */
#endif

static inline uint64_t kp2_bits(double v) { uint64_t u; memcpy(&u, &v, 8); return u; }

/* ---------------------------------------------------------------- plan */

typedef struct kp2_plan {
    int trap;              /* P == 2: unidad 0 trampa, unidad 1 paso */
    int xs, ys;            /* huecos de estado: X recibe U + k·(X·Y); Y recibe V + (P·P − Q·Q) */
    int dyx;               /* 1: P·P − Q·Q = Y·Y − X·X; 0: X·X − Y·Y */
    /* Signos. En IEEE, abs y neg solo cambian el bit de signo y el módulo de un producto no depende de los signos: k·X·Y con
     * cualquier abs o neg en medio es k2·X·Y con el signo quitado por X si mx, y por Y si my. La resta lleva abs si da, y
     * detrás neg si dn. */
    uint64_t mx, my;       /* bit de signo o 0 */
    uint64_t da, dn;       /* bit de signo o 0 */
    int orden;             /* 0: k·(X·Y); 1: (k·X)·Y; 2: (k·Y)·X */
    bool simple;           /* sin nada de lo anterior */
    double su, sv;         /* U y V entran multiplicados por esto, 1 o -1 */
    double kap;            /* max(1, |k2|/2): ver kripta_ps_cuadratica_certificado.inc */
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
/* r sin los abs y neg que lleve encima. *signo: 1 si queda un neg; *abs: 1 si hay algún abs. */
static int kp2_sin_signo(const f1_seq *s, int i0, int i1, int r, int *signo, int *abs) {
    *signo = *abs = 0;
    for (int d; (d = kp2_def(s, i0, i1, r)) >= 0; r = s->insns[d].a) {
        if (s->insns[d].op == IR_ABS) *abs = 1;
        else if (s->insns[d].op == IR_NEG) *signo ^= !*abs;     /* los de debajo de un abs no cuentan */
        else break;
    }
    return r;
}
/* r = MUL(h, h) con h hoja hueco, o abs o neg de ella. */
static int kp2_cuadrado(const f1_seq *s, int i0, int i1, int r) {
    int a, b;
    if (!kp2_es(s, i0, i1, r, IR_MUL, &a, &b) || a != b) return -1;
    a = kp2_sin_signo(s, i0, i1, a, &(int){0}, &(int){0});
    int h = kp2_hoja(s, i0, i1, a);
    return (h >= 0 && h < s->R) ? h : -1;
}
static bool kp2_const(const f1_seq *s, int r, double *v) {
    if (r < s->R || r >= s->R + s->n_consts) return false;
    *v = s->consts[r - s->R];
    return true;
}
/* r = ±c ± w con c hoja: devuelve w y la hoja en *c; *sc y *sw, 1 si van restando. */
static int kp2_suma_hoja(const f1_seq *s, int i0, int i1, int r, int *c, int *sc, int *sw) {
    int a, b, resta = 0;
    if (!kp2_es(s, i0, i1, r, IR_ADD, &a, &b)) {
        resta = 1;
        if (!kp2_es(s, i0, i1, r, IR_SUB, &a, &b)) return -1;
    }
    bool ha = kp2_hoja(s, i0, i1, a) >= 0, hb = kp2_hoja(s, i0, i1, b) >= 0;
    if (ha == hb) return -1;
    *c = ha ? a : b;
    *sc = hb && resta;
    *sw = ha && resta;
    return ha ? b : a;
}

/* Un factor o un producto de factores: el módulo es el de los que lleva y el signo, neg y los de X e Y que no quite un
 * abs. */
typedef struct kp2_factor {
    int x, y, k;           /* cuántas veces entra cada uno */
    double kv;
    int neg, sx, sy;
} kp2_factor;

/* El producto r de X, Y y una constante, en cualquier orden y con abs y neg en cualquier sitio. */
static bool kp2_factores(const f1_seq *s, int i0, int i1, int r, int X, int Y, kp2_factor *f, int *orden) {
    int neg, abs, a, b;
    r = kp2_sin_signo(s, i0, i1, r, &neg, &abs);
    memset(f, 0, sizeof(*f));
    int h = kp2_hoja(s, i0, i1, r);
    if (h >= 0) {
        if (h == X) f->x = f->sx = 1;
        else if (h == Y) f->y = f->sy = 1;
        else if (kp2_const(s, h, &f->kv)) f->k = 1;
        else return false;
        if (f->k && signbit(f->kv)) { f->kv = -f->kv; f->neg = 1; }
    } else {
        kp2_factor g[2];
        if (!kp2_es(s, i0, i1, r, IR_MUL, &a, &b)) return false;
        for (int j = 0; j < 2; j++) if (!kp2_factores(s, i0, i1, j ? b : a, X, Y, &g[j], orden)) return false;
        f->x = g[0].x + g[1].x;
        f->y = g[0].y + g[1].y;
        f->k = g[0].k + g[1].k;
        f->kv = g[0].kv + g[1].kv;      /* a lo sumo una lleva constante */
        f->neg = g[0].neg ^ g[1].neg;
        f->sx = g[0].sx | g[1].sx;
        f->sy = g[0].sy | g[1].sy;
        if (f->x > 1 || f->y > 1 || f->k > 1) return false;
        if (f->x + f->y + f->k == 2) *orden = !f->k ? 0 : f->x ? 1 : 2;
    }
    if (abs) f->neg = f->sx = f->sy = 0;
    f->neg ^= neg;
    return true;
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
    bool menor = kp2_es(s, i0, i1, u->cond_reg, IR_LT, &sum, &kr);
    if (!menor && !kp2_es(s, i0, i1, u->cond_reg, IR_LE, &sum, &kr)) return false;
    if (!kp2_const(s, kr, &p->rad) || !(p->rad > 0.0)) return false;
    if (!menor) {          /* a <= K es a < (el siguiente de K) */
        if (!(p->rad < 1e300)) return false;
        p->rad = nextafter(p->rad, HUGE_VAL);
    }
    if (!kp2_es(s, i0, i1, sum, IR_ADD, &m1, &m2)) return false;
    int A = kp2_cuadrado(s, i0, i1, m1), B = kp2_cuadrado(s, i0, i1, m2);
    if (A < 0 || B < 0 || A == B) return false;
    int iu = -1, iv = -1;
    const uint64_t bit = 1ull << 63;
    for (int o = 0; o < 2; o++) {
        const f1_out *ou = &u->out[o];
        if (ou->kind != 0 || ou->flag != 0) return false;
        if (ou->slot != A && ou->slot != B) return false;
        int c, sc, sw, w = kp2_suma_hoja(s, i0, i1, ou->src, &c, &sc, &sw);
        if (w < 0) return false;
        int a, b, neg, abs;
        w = kp2_sin_signo(s, i0, i1, w, &neg, &abs);
        if (kp2_es(s, i0, i1, w, IR_MUL, &a, &b)) {
            /* k·X·Y; el hueco X de la vuelta es el de esta salida */
            kp2_factor f;
            int X = ou->slot, Y = X == A ? B : A;
            if (!kp2_factores(s, i0, i1, w, X, Y, &f, &p->orden) || f.x != 1 || f.y != 1 || f.k != 1) return false;
            if (abs) f.neg = f.sx = f.sy = 0;
            p->k2 = (f.neg ^ neg ^ sw) ? -f.kv : f.kv;
            p->mx = f.sx ? 0 : bit;
            p->my = f.sy ? 0 : bit;
            p->su = sc ? -1.0 : 1.0;
            if (iu >= 0 || !kp2_fijo(s, c, &p->cu, &p->cuc)) return false;
            p->cuc *= p->su;
            iu = o;
        } else if (kp2_es(s, i0, i1, w, IR_SUB, &a, &b)) {
            int P2 = kp2_cuadrado(s, i0, i1, a), Q2 = kp2_cuadrado(s, i0, i1, b);
            if (P2 < 0 || Q2 < 0 || P2 == Q2 || !((P2 == A && Q2 == B) || (P2 == B && Q2 == A))) return false;
            if (iv >= 0 || !kp2_fijo(s, c, &p->cv, &p->cvc)) return false;
            p->da = abs ? bit : 0;
            p->dn = (neg ^ sw) ? bit : 0;
            p->sv = sc ? -1.0 : 1.0;
            p->cvc *= p->sv;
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
    p->simple = !(p->mx | p->my | p->da | p->dn) && p->orden == 0;
    p->kap = fmax(1.0, 0.5 * fabs(p->k2));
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

/* Los dos planes dan el mismo paso (aparte de la trampa). */
static bool kp2_mismo_paso(const kp2_plan *p, const kp2_plan *q) {
    return p->xs == q->xs && p->ys == q->ys && p->dyx == q->dyx && p->cu == q->cu && p->cv == q->cv && p->cuc == q->cuc &&
           p->cvc == q->cvc && p->rad == q->rad && p->k2 == q->k2 && p->mx == q->mx && p->my == q->my && p->da == q->da &&
           p->dn == q->dn && p->orden == q->orden && p->su == q->su && p->sv == q->sv;
}

/* ---------------------------------------------------------------- núcleo */

typedef struct kp2_ctx {
    const f1_seq *s;
    kp2_plan p;
    double *reg;           /* ws->reg: el carril 0 sirve para la trampa exacta */
    bool cert;             /* X e Y mueren tras el tramo: vale el certificado de órbita interior */
    const kp2_plan *sig;   /* con cert: el tramo siguiente, si da la misma vuelta con una trampa, o NULL */
    double d2max;          /* con cert: ver kp2_d2max */
} kp2_ctx;

static inline double kp2_de_bits(uint64_t u) { double v; memcpy(&v, &u, 8); return v; }

/* Una vuelta del paso, sin trampa. false (y x, y intactos) si no se cumple su condición. */
static inline bool kp2_vuelta(const kp2_plan *p, double *x, double *y, double cu, double cv) {
    double xv = *x, yv = *y;
    double xx = xv * xv; KP2_BV(xx);
    double yy = yv * yv; KP2_BV(yy);
    double sum = xx + yy; KP2_BV(sum);
    if (!(sum < p->rad)) return false;
    double d = p->dyx ? yy - xx : xx - yy; KP2_BV(d);
    double pr, t;
    if (p->simple) {
        pr = xv * yv; KP2_BV(pr);
        t = p->k2 * pr; KP2_BV(t);
    } else {
        pr = p->orden == 0 ? xv * yv : p->k2 * (p->orden == 1 ? xv : yv); KP2_BV(pr);
        t = pr * (p->orden == 0 ? p->k2 : p->orden == 1 ? yv : xv); KP2_BV(t);
        t = kp2_de_bits(kp2_bits(t) ^ (kp2_bits(xv) & p->mx) ^ (kp2_bits(yv) & p->my)); KP2_BV(t);
        d = kp2_de_bits((kp2_bits(d) & ~p->da) ^ p->dn); KP2_BV(d);
    }
    double un = cu + t; KP2_BV(un);
    double vn = cv + d; KP2_BV(vn);
    *x = un;
    *y = vn;
    return true;
}

typedef struct kp2_io {
    const double *IX, *IY, *ICU, *ICV;
    double *OX, *OY;
    uint64_t *OADV;
    uint8_t *OFIN;         /* motivo del fin, o NULL: 1 no se cumple, 2 vueltas, 3 ciclo, 4 certificado */
    int n, next;
    uint64_t reps;
    uint64_t antes;        /* vueltas que ya ha dado la órbita: solo decide cuándo se prueba el certificado */
} kp2_io;

#include "funciones/kripta_ps_cuadratica_certificado.inc"

/* Lo que define kripta_ps_cuadratica_nucleo.inc lleva el sufijo del ancho, KP2_(nombre): así se puede incluir una vez
 * por ancho y el fichero se lee con los nombres sin sufijo (una macro no se vuelve a expandir dentro de sí misma). */
#define kp2_v KP2_(kp2_v)
#define kp2_m KP2_(kp2_m)
#define kp2_round KP2_(kp2_round)
#define kp2_amb1 KP2_(kp2_amb1)
#define kp2_paso KP2_(kp2_paso)
#define kp2_slot KP2_(kp2_slot)
#define kp2_prog KP2_(kp2_prog)
#define kp2_cargar KP2_(kp2_cargar)
#define kp2_terminar KP2_(kp2_terminar)
#define kp2_lento1 KP2_(kp2_lento1)
#define kp2_lento KP2_(kp2_lento)
#define kp2_foto KP2_(kp2_foto)
#define kp2_marca1 KP2_(kp2_marca1)
#define kp2_marca KP2_(kp2_marca)
#define kp2_n_p00 KP2_(kp2_n_p00)
#define kp2_n_p10 KP2_(kp2_n_p10)
#define kp2_n_p01 KP2_(kp2_n_p01)
#define kp2_n_p11 KP2_(kp2_n_p11)
#define kp2_n_p02 KP2_(kp2_n_p02)
#define kp2_n_p12 KP2_(kp2_n_p12)
#define kp2_n_p03 KP2_(kp2_n_p03)
#define kp2_n_p13 KP2_(kp2_n_p13)
#define kp2_n_t0000 KP2_(kp2_n_t0000)
#define kp2_n_t0010 KP2_(kp2_n_t0010)
#define kp2_n_t0100 KP2_(kp2_n_t0100)
#define kp2_n_t0110 KP2_(kp2_n_t0110)
#define kp2_n_t1000 KP2_(kp2_n_t1000)
#define kp2_n_t1010 KP2_(kp2_n_t1010)
#define kp2_n_t1100 KP2_(kp2_n_t1100)
#define kp2_n_t1110 KP2_(kp2_n_t1110)
#define kp2_n_t0011 KP2_(kp2_n_t0011)
#define kp2_n_t0111 KP2_(kp2_n_t0111)
#define kp2_n_t1011 KP2_(kp2_n_t1011)
#define kp2_n_t1111 KP2_(kp2_n_t1111)
#define kp2_n_t0012 KP2_(kp2_n_t0012)
#define kp2_n_t0112 KP2_(kp2_n_t0112)
#define kp2_n_t1012 KP2_(kp2_n_t1012)
#define kp2_n_t1112 KP2_(kp2_n_t1112)
#define kp2_n_t0013 KP2_(kp2_n_t0013)
#define kp2_n_t0113 KP2_(kp2_n_t0113)
#define kp2_n_t1013 KP2_(kp2_n_t1013)
#define kp2_n_t1113 KP2_(kp2_n_t1113)
#define kp2_correr KP2_(kp2_correr)
#define kp3_escapar KP2_(kp3_escapar)
#define kp3_escapar_forma KP2_(kp3_escapar_forma)
#define kp3_escapar_0_0 KP2_(kp3_escapar_0_0)
#define kp3_escapar_0_1 KP2_(kp3_escapar_0_1)
#define kp3_escapar_1_0 KP2_(kp3_escapar_1_0)
#define kp3_escapar_1_1 KP2_(kp3_escapar_1_1)
#define kp3_escapar_2_0 KP2_(kp3_escapar_2_0)
#define kp3_escapar_2_1 KP2_(kp3_escapar_2_1)
#define kp3_escapar_3_0 KP2_(kp3_escapar_3_0)
#define kp3_escapar_3_1 KP2_(kp3_escapar_3_1)
#define kp3_escapar_9_0 KP2_(kp3_escapar_9_0)
#define kp3_escapar_9_1 KP2_(kp3_escapar_9_1)
#define kp3_escapar_10_0 KP2_(kp3_escapar_10_0)
#define kp3_escapar_10_1 KP2_(kp3_escapar_10_1)
#define kp3_escapar_11_0 KP2_(kp3_escapar_11_0)
#define kp3_escapar_11_1 KP2_(kp3_escapar_11_1)
#define kp3_escapar_12_1 KP2_(kp3_escapar_12_1)
#define kp3_escapar_13_1 KP2_(kp3_escapar_13_1)
#define kp3_escapar_14_1 KP2_(kp3_escapar_14_1)
#define kp3_escapar_15_1 KP2_(kp3_escapar_15_1)
#define kp3_cerca KP2_(kp3_cerca)
#define kp3_cerca_forma KP2_(kp3_cerca_forma)
#define kp3_dentro KP2_(kp3_dentro)
#define kp3_decidir KP2_(kp3_decidir)
#define kp3_factor KP2_(kp3_factor)
#define kp3_fijo_v KP2_(kp3_fijo_v)

#if defined(__aarch64__)
#define KP2_PARIDAD(a, b) (__builtin_convertvector((a), kp2_m) ^ __builtin_convertvector((b), kp2_m))
#define KP2_L 2
#define KP2_(n) n
#define KP2_ATR
#define KP2_DUP(a) {a, a}
#define KP2_ALGUNO(m) ((m)[0] | (m)[1])
#define KP2_SLOTS 3
#define KP3_GRUPO 4     /* vectores por grupo de kp3_escapar */
#define KP2_REJILLA 1
#define KP2_PRUEBA_NP 32        /* puntos de la autoprueba: 16 por carril */
#define KP3_RAIZ(a) ((kp2_v)vsqrtq_f64((float64x2_t)(a)))
#include "funciones/kripta_ps_cuadratica_nucleo.inc"
#else
/* x86-64: ranuras de 2 carriles (SSE2, cualquier x86-64), de 4 (AVX2) o de 8 (AVX-512F); kp2_correr elige al
 * ejecutar. Medido en un Ryzen 9 9955HX: 8 carriles en 2 ranuras y 4 en 3, con las instantáneas en múltiplos de 128
 * vueltas (con 1, cada marca de carril sale sola de la ranura y con 8 carriles las salidas cuestan más que el bucle). */
/* Paridad de n0 + n1 (la de n0 ^ n1): con 1,5·2^52 sumado, el bit bajo de la mantisa; n0 y n1 son enteros pequeños,
 * así que la suma es exacta en cualquier orden. */
#define KP2_PARIDAD(a, b) ((kp2_m)((a) + ((b) + 0x1.8p52)))
#define KP2_PRUEBA_NP 128       /* puntos de la autoprueba: 16 por carril del núcleo más ancho */
#define KP2_REJILLA 128

#define KP2_L 2
#define KP2_(n) n##_2
#define KP2_ATR
#define KP2_DUP(a) {a, a}
#define KP2_ALGUNO(m) _mm_movemask_pd((__m128d)(m))
#define KP2_SLOTS 3
#define KP3_GRUPO 4     /* vectores por grupo de kp3_escapar */
#define KP3_RAIZ(a) ((kp2_v)_mm_sqrt_pd((__m128d)(a)))
#include "funciones/kripta_ps_cuadratica_nucleo.inc"
#undef KP2_L
#undef KP2_
#undef KP2_ATR
#undef KP2_DUP
#undef KP2_ALGUNO
#undef KP2_SLOTS
#undef KP3_GRUPO

#define KP2_L 4
#define KP2_(n) n##_4
#define KP2_ATR __attribute__((target("avx2")))
#define KP2_DUP(a) {a, a, a, a}
#define KP2_ALGUNO(m) _mm256_movemask_pd((__m256d)(m))
#define KP2_SLOTS 3
#define KP3_GRUPO 4     /* vectores por grupo de kp3_escapar */
#define KP3_RAIZ(a) ((kp2_v)_mm256_sqrt_pd((__m256d)(a)))
#include "funciones/kripta_ps_cuadratica_nucleo.inc"
#undef KP2_L
#undef KP2_
#undef KP2_ATR
#undef KP2_DUP
#undef KP2_ALGUNO
#undef KP2_SLOTS
#undef KP3_GRUPO

#define KP2_L 8
#define KP2_(n) n##_8
#define KP2_ATR __attribute__((target("avx512f")))
#define KP2_DUP(a) {a, a, a, a, a, a, a, a}
#define KP2_ALGUNO(m) _mm512_test_epi64_mask((__m512i)(m), (__m512i)(m))
#define KP2_SLOTS 2
#define KP3_GRUPO 4
#define KP3_RAIZ(a) ((kp2_v)_mm512_sqrt_pd((__m512d)(a)))
#include "funciones/kripta_ps_cuadratica_nucleo.inc"

#undef kp3_dentro
static void kp3_dentro(double s, double L1, double L2, int n, const double *CU, const double *CV, uint8_t *si) {
    if (bp_x86_v4()) kp3_dentro_8(s, L1, L2, n, CU, CV, si);
    else if (bp_x86_v3()) kp3_dentro_4(s, L1, L2, n, CU, CV, si);
    else kp3_dentro_2(s, L1, L2, n, CU, CV, si);
}
#undef kp3_cerca
static void kp3_cerca(const kp2_plan *p, double d2max, int qmax, int n, const double *X, const double *Y,
                      const double *CU, const double *CV, uint8_t *si) {
    if (bp_x86_v4()) kp3_cerca_8(p, d2max, qmax, n, X, Y, CU, CV, si);
    else if (bp_x86_v3()) kp3_cerca_4(p, d2max, qmax, n, X, Y, CU, CV, si);
    else kp3_cerca_2(p, d2max, qmax, n, X, Y, CU, CV, si);
}
static void kp3_revisar(const kp2_plan *p, const kp2_plan *tr, uint64_t n, int m, const double *cu, const double *cv,
                        const double *ix, const double *iy, int8_t *dec) {
    if (bp_x86_v4()) kp3_revisar_8(p, tr, n, m, cu, cv, ix, iy, dec);
    else if (bp_x86_v3()) kp3_revisar_4(p, tr, n, m, cu, cv, ix, iy, dec);
    else kp3_revisar_2(p, tr, n, m, cu, cv, ix, iy, dec);
}

#undef kp3_decidir
static void kp3_decidir(const kp2_plan *p, const kp2_plan *tr, uint64_t n, int m, const double *cu, const double *cv,
                        int8_t *dec) {
    if (bp_x86_v4()) kp3_decidir_8(p, tr, n, m, cu, cv, dec);
    else if (bp_x86_v3()) kp3_decidir_4(p, tr, n, m, cu, cv, dec);
    else kp3_decidir_2(p, tr, n, m, cu, cv, dec);
}
#undef kp3_fijo_v
static void kp3_fijo_v(const kp2_plan *p, const kp2_plan *tr, uint64_t n, int m, const double *cu, const double *cv,
                       const double *ix, const double *iy, int8_t *dec, bool sondeo) {
    if (bp_x86_v4()) kp3_fijo_v_8(p, tr, n, m, cu, cv, ix, iy, dec, sondeo);
    else if (bp_x86_v3()) kp3_fijo_v_4(p, tr, n, m, cu, cv, ix, iy, dec, sondeo);
    else kp3_fijo_v_2(p, tr, n, m, cu, cv, ix, iy, dec, sondeo);
}
#undef kp3_escapar
static void kp3_escapar(const kp2_plan *p, int K, int n, double *X, double *Y, const double *CU, const double *CV,
                        uint64_t *adv) {
    if (bp_x86_v4()) kp3_escapar_8(p, K, n, X, Y, CU, CV, adv);
    else if (bp_x86_v3()) kp3_escapar_4(p, K, n, X, Y, CU, CV, adv);
    else kp3_escapar_2(p, K, n, X, Y, CU, CV, adv);
}
#undef kp2_correr
static void kp2_correr(const kp2_ctx *c, kp2_io *io) {
    if (bp_x86_v4()) kp2_correr_8(c, io);
    else if (bp_x86_v3()) kp2_correr_4(c, io);
    else kp2_correr_2(c, io);
}
#endif

/* ---------------------------------------------------------------- autoprueba y enganche */

/* Referencia: vueltas una a una con el intérprete de F1 (f1_ir_list) en los carriles 0..n-1, como F1 sin Brent. */
static void kp2_ref(const f1_seq *s, double *reg, int n, uint64_t reps) {
    double tmp[BP_PS_SLOT_MAX][F1_L];
    int viva[F1_L], nv = n;
    for (int l = 0; l < n; l++) viva[l] = l;
    for (uint64_t it = 0; it < reps && nv > 0; it++) {
        uint8_t fired[F1_L] = {0};
        for (int q = 0; q < s->P; q++) {
            const f1_unit *u = &s->u[q];
            const double *cond = reg + (size_t)u->cond_reg * F1_L;
            int si[F1_L], k = 0;
            f1_ir_list(s->insns, u->pre0, u->post1, reg, viva, nv);
            for (int i = 0; i < nv; i++) if (cond[viva[i]] != 0.0) si[k++] = viva[i];
            f1_ir_list(s->insns, u->post1, u->body1, reg, si, k);
            for (int o = 0; o < u->n_out; o++)
                for (int i = 0; i < k; i++) tmp[o][si[i]] = reg[(size_t)u->out[o].src * F1_L + si[i]];
            for (int o = 0; o < u->n_out; o++)
                for (int i = 0; i < k; i++) reg[(size_t)u->out[o].slot * F1_L + si[i]] = tmp[o][si[i]];
            for (int c = 0; c < s->n_cnt; c++) {
                double *x = reg + (size_t)s->cnt_slots[c] * F1_L;
                if (u->cnt_on[c]) for (int i = 0; i < k; i++) x[si[i]] += u->cnt_delta[c];
            }
            for (int i = 0; i < k; i++) fired[si[i]] = 1;
        }
        int m = 0;
        for (int i = 0; i < nv; i++) if (fired[viva[i]]) viva[m++] = viva[i];
        nv = m;
    }
}

/* Compara el núcleo con la referencia en KP2_PRUEBA_NP puntos de escalas variadas y con varias cuentas de vueltas
 * (incluidas algunas que obligan a saltar ciclos y a rellenar carriles). Con 16 puntos por carril de una
 * ranura y 2 o 3 ranuras, cada carril se rellena varias veces y al final se vacía. */
static bool kp2_probar(const kp2_ctx *c0) {
    const f1_seq *s = c0->s;
    enum { NP = KP2_PRUEBA_NP };
    _Static_assert(KP2_PRUEBA_NP <= F1_L, "KP2_PRUEBA_NP");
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
        kp2_io io = {IX, IY, ICU, ICV, OX, OY, adv, NULL, NP, 0, reps, 0};
        kp2_correr(c0, &io);
        memset(ref, 0, (size_t)s->n_regs * F1_L * sizeof(double));
        double *RX = ref + (size_t)c0->p.xs * F1_L, *RY = ref + (size_t)c0->p.ys * F1_L;
        for (int k = 0; k < s->n_consts; k++)
            for (int i = 0; i < NP; i++) ref[(size_t)(s->R + k) * F1_L + i] = s->consts[k];
        for (int i = 0; i < NP; i++) {
            RX[i] = IX[i];
            RY[i] = IY[i];
            if (c0->p.cu >= 0) ref[(size_t)c0->p.cu * F1_L + i] = c0->p.su * ICU[i];
            if (c0->p.cv >= 0) ref[(size_t)c0->p.cv * F1_L + i] = c0->p.sv * ICV[i];
        }
        kp2_ref(s, ref, NP, reps);
        for (int i = 0; i < NP; i++) {
            if (kp2_bits(RX[i]) != kp2_bits(OX[i]) || kp2_bits(RY[i]) != kp2_bits(OY[i])) ok = false;
            if (c0->p.cnt >= 0 && ref[(size_t)c0->p.cnt * F1_L + i] != (double)adv[i] * c0->p.d) ok = false;
        }
    }
    free(ref); free(buf); free(adv);
    return ok;
}

/* Enganche desde f2_run_seq: el tramo para los puntos de la lista. false si no encaja (no se ha tocado nada). */
static bool kp2_tramo(const bp_ps_prog *prog, const f1_seq *s, f1_ws *ws, const int *list, int nlist, const int *spv) {
    if (nlist <= 0 || nlist > KP2_N) return false;
    int estado = __atomic_load_n(&((f1_seq *)s)->kp2_estado, __ATOMIC_ACQUIRE);
    if (estado < 0 || estado == 2) return false;   /* 2: otro hilo hace la autoprueba; mientras, F2 */
    kp2_ctx c;
    c.s = s;
    c.reg = ws->reg;
    c.cert = false;
    c.sig = NULL;
    if (!kp2_planear(s, &c.p)) {
        __atomic_store_n(&((f1_seq *)s)->kp2_estado, -1, __ATOMIC_RELEASE);
        return false;
    }
    /* constantes en el carril 0 (para la trampa exacta) */
    for (int k = 0; k < s->n_consts; k++) ws->reg[(size_t)(s->R + k) * F1_L] = s->consts[k];
    if (estado == 0) {
        /* La autoprueba la hace un solo hilo; los demás siguen por F2 hasta que acabe. */
        int cero = 0;
        if (!__atomic_compare_exchange_n(&((f1_seq *)s)->kp2_estado, &cero, 2, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return false;
        bool ok = kp2_probar(&c);
        if (ok && kp2_estado_muere(prog, s, &c.p, spv[list[0]])) {
            ((f1_seq *)s)->kp2_sp = spv[list[0]];
            if (c.p.cnt >= 0 && kp2_muertos(prog, s->skip, spv[list[0]], c.p.cnt, c.p.cnt, true))
                ((f1_seq *)s)->kp2_solo = 1 + c.p.cnt;
        }
        if (s->guardas && !s->kp2_sp) ok = false;
        __atomic_store_n(&((f1_seq *)s)->kp2_estado, ok ? 1 : -1, __ATOMIC_RELEASE);
        if (!ok) return false;
        for (int k = 0; k < s->n_consts; k++) ws->reg[(size_t)(s->R + k) * F1_L] = s->consts[k];
    }
    /* Entradas: banderas de los huecos modificados a 0 y contador entero acotado; si no, F2. */
    if (!ws->kp2 && !(ws->kp2 = (kp2_mesa *)(calloc)(1, sizeof(kp2_mesa)))) return false; /* sin memoria, F2: los mismos bits */
    kp2_mesa *const mesa = ws->kp2;
    double *IX = mesa->ix, *IY = mesa->iy, *ICU = mesa->icu, *ICV = mesa->icv, *OX = mesa->ox, *OY = mesa->oy;
    kp2_plan psig;
    c.cert = s->kp2_sp > 0 && kp2_con_certificado(&c.p);
    if (c.cert && kp2_siguiente(prog, s, &c.p, &psig) && psig.trap) c.sig = &psig;
    if (c.cert) c.d2max = kp2_d2max(&c.p, c.sig);
    for (int q = 0; q < nlist; q++) {
        int px = list[q], sp = spv[px];
        if (sp != s->kp2_sp) {
            if (s->guardas) return false;
            c.cert = false;
        }
        const double *stk = ws->stk + (size_t)px * ws->paso;
        const uint8_t *isb = ws->isb + (size_t)px * ws->paso;
        for (int m = 0; m < s->n_mod; m++) if (isb[sp - 1 - s->mod_slots[m]]) return false;
        if (c.p.cnt >= 0) {
            double v = stk[sp - 1 - c.p.cnt];
            if (!(fabs(v) < 1099511627776.0 && floor(v) == v)) return false;
        }
        IX[q] = stk[sp - 1 - c.p.xs];
        IY[q] = stk[sp - 1 - c.p.ys];
        ICU[q] = c.p.cu >= 0 ? c.p.su * stk[sp - 1 - c.p.cu] : 0.0;
        ICV[q] = c.p.cv >= 0 ? c.p.sv * stk[sp - 1 - c.p.cv] : 0.0;
        if (s->guardas && !(isfinite(IX[q]) && isfinite(IY[q]) && isfinite(ICU[q]) && isfinite(ICV[q]))) return false;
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
    kp2_io io = {IX, IY, ICU, ICV, OX, OY, mesa->adv, NULL, nlist, 0, s->reps, 0};
    kp2_correr(&c, &io);
    for (int q = 0; q < nlist; q++) {
        int px = list[q], sp = spv[px];
        double *stk = ws->stk + (size_t)px * ws->paso;
        stk[sp - 1 - c.p.xs] = OX[q];
        stk[sp - 1 - c.p.ys] = OY[q];
        if (c.p.cnt >= 0 && mesa->adv[q]) {
            double *v = &stk[sp - 1 - c.p.cnt];
            *v = *v + (double)((int64_t)mesa->adv[q] * (int64_t)c.p.d);
        }
    }
    return true;
}

/* Tras el tramo s, el hueco del contador del que dependen solo las salidas (con s->kp2_sp huecos en la pila), o -1. */
static int kp2_solo_contador(const f1_seq *s) {
    return __atomic_load_n(&((f1_seq *)s)->kp2_estado, __ATOMIC_ACQUIRE) == 1 ? s->kp2_solo - 1 : -1;
}
