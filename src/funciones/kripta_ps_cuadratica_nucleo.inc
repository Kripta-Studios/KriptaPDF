/* SPDX-License-Identifier: AGPL-3.0-only */
/* KP2_FIRM (Kripta Studios, 2026-12-21): núcleo en flujo con ranuras de KP2_L carriles float64. Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie); esquema adaptado de kret-pdf-engine arena-5f0974a, src/bp_ps_fast.h (ver la
 * cabecera de kripta_ps_cuadratica.inc), (c) no0bie, AGPL-3.0-only.
 * kripta_ps_cuadratica.inc lo incluye una vez por ancho con KP2_L (carriles), KP2_DUP (inicializador con el mismo valor
 * en cada carril), KP2_ALGUNO (algún carril de una máscara), KP2_ATR (atributo de las funciones), KP2_SLOTS
 * (ranuras, 2 o 3), KP2_REJILLA (ver KP2_HUECO) y KP2_ (sufijo de los nombres de este ancho). Cada carril hace
 * las mismas operaciones IEEE con cualquier ancho. */

typedef double kp2_v __attribute__((vector_size(8 * KP2_L)));
typedef long long kp2_m __attribute__((vector_size(8 * KP2_L)));

/* Redondeo al entero más cercano (los empates no importan: ver KP2_COTA). */
#if defined(__aarch64__)
static inline kp2_v kp2_round(kp2_v a) {
    return (kp2_v)vrndaq_f64((float64x2_t)a);
}
#else
/* Sumar y restar 1,5·2^52 deja el entero más cercano si |a| < 2^51 (aquí |a| <= 1e7/180). Las barreras impiden que
 * el compilador anule la suma con la resta o la junte con KP2_PARIDAD. */
KP2_ATR static inline kp2_v kp2_round(kp2_v a) {
    kp2_v t = a + 0x1.8p52; KP2_BV(t);
    t = t - 0x1.8p52; KP2_BV(t);
    return t;
}
#endif

/* Constantes de la vuelta. */
#define KP2_CONST_PASO(P) \
    const kp2_v radv = KP2_DUP((P)->rad), k2v = KP2_DUP((P)->k2); \
    const kp2_m mxv = KP2_DUP((long long)(P)->mx), myv = KP2_DUP((long long)(P)->my), \
                dav = KP2_DUP((long long)~(P)->da), dnv = KP2_DUP((long long)(P)->dn); \
    (void)radv; (void)mxv; (void)myv; (void)dav; (void)dnv;

/* Una vuelta de (X, Y): UN y VN son el punto siguiente y SU, X² + Y². Las mismas operaciones que kp2_vuelta; FORMA y dyx son
 * constantes al compilar: 0, el paso simple; 1 a 3, con signos (kp2_plan) y orden FORMA - 1. De KP2_FIJA en adelante, los
 * signos más corrientes con orden 0, sin leerlos del plan: KP2_FIJA + 1 quita el de X, + 2 el de Y (con los dos, el del
 * producto) y + 4 el de la resta. */
#define KP2_FIJA 8
#define KP2_SIN(v) ((kp2_v)((kp2_m)(v) & INT64_MAX))
#define KP2_PASO(FORMA, X, Y, CU, CV, UN, VN, SU) \
    kp2_v UN, VN, SU; { \
        kp2_v xx_ = (X) * (X); KP2_BV(xx_); \
        kp2_v yy_ = (Y) * (Y); KP2_BV(yy_); \
        SU = xx_ + yy_; KP2_BV(SU); \
        const int xy_ = (FORMA) < 2 || (FORMA) >= KP2_FIJA, fs_ = (FORMA) >= KP2_FIJA ? (FORMA) - KP2_FIJA : 0; \
        kp2_v pr_ = xy_ ? ((fs_ & 3) == 1 ? KP2_SIN(X) : (X)) * ((fs_ & 3) == 2 ? KP2_SIN(Y) : (Y)) \
                        : k2v * ((FORMA) == 2 ? (X) : (Y)); KP2_BV(pr_); \
        if ((fs_ & 3) == 3) { pr_ = KP2_SIN(pr_); KP2_BV(pr_); } \
        kp2_v t_ = pr_ * (xy_ ? k2v : (FORMA) == 2 ? (Y) : (X)); KP2_BV(t_); \
        kp2_v dd_ = dyx ? yy_ - xx_ : xx_ - yy_; KP2_BV(dd_); \
        if (fs_ & 4) { dd_ = KP2_SIN(dd_); KP2_BV(dd_); } \
        if ((FORMA) > 0 && (FORMA) < KP2_FIJA) { \
            t_ = (kp2_v)((kp2_m)t_ ^ (((kp2_m)(X) & mxv) ^ ((kp2_m)(Y) & myv))); KP2_BV(t_); \
            dd_ = (kp2_v)(((kp2_m)dd_ & dav) ^ dnv); KP2_BV(dd_); \
        } \
        UN = (CU) + t_; KP2_BV(UN); \
        VN = (CV) + dd_; KP2_BV(VN); }

#include "funciones/kripta_ps_cuadratica_trampa.inc"

#define KP2_GRAD2 ((3.14159265358979323846 / 180.0) * (3.14159265358979323846 / 180.0))
#define KP2_CONSTANTES \
    const kp2_v trk[2] = {KP2_DUP(c->p.tr_k[0]), KP2_DUP(c->p.tr_k[1])}; \
    const kp2_v trof9[2] = {KP2_DUP(c->p.tr_off[0] - 90.0), KP2_DUP(c->p.tr_off[1] - 90.0)}; \
    const kp2_v inv180 = KP2_DUP(1.0 / 180.0), c180 = KP2_DUP(180.0); \
    const kp2_v cA = KP2_DUP(KP2_GRAD2 * KP2_GRAD2 / 24.0), cB = KP2_DUP(KP2_GRAD2 * 0.5); \
    const kp2_m uno_i = KP2_DUP(1), cero_i = KP2_DUP(0); \
    const kp2_v one = KP2_DUP(1.0), tlim = KP2_DUP(c->p.tlim); \
    (void)trk; (void)trof9; (void)inv180; (void)c180; (void)cA; (void)cB; (void)uno_i; (void)cero_i; (void)one; (void)tlim;

/* Cota de la trampa (la de R2_JIT): máscara de carriles en que la condición puede ser cierta. X alimenta el factor 0 e
 * Y el 1 (kp2_plan_trampa los ordena). Sin barreras: es una cota con margen de 1e-7, y kp2_tramo comprueba antes que
 * |argumento| <= 1e7 en todo el tramo.
 * a = k·X + off en grados; |sin a| = |cos r| con r = a - 90 - 180·n, n = round((a - 90)/180), |r| <= 90. Cota de
 * Taylor: |cos r| <= 1 - w·g/2 + (w·g)²/24 con w = r² y g = (π/180)² (cA y cB llevan g). El signo de sin a es (-1)^n
 * salvo en los empates (r = ±90, |sin a| = 0, donde la cota ya es falsa). Con TSGN, el producto debe ser positivo: n0 y
 * n1 de igual paridad. */
#define KP2_COTA(AMB, X, Y, TSGN) do { \
    kp2_v a0_ = (X) * trk[0] + trof9[0], a1_ = (Y) * trk[1] + trof9[1]; \
    kp2_v n0_ = kp2_round(a0_ * inv180), n1_ = kp2_round(a1_ * inv180); \
    kp2_v r0_ = a0_ - n0_ * c180, r1_ = a1_ - n1_ * c180; \
    kp2_v w0_ = r0_ * r0_, w1_ = r1_ * r1_; \
    kp2_v u0_ = one + w0_ * (w0_ * cA - cB), u1_ = one + w1_ * (w1_ * cA - cB); \
    kp2_m gt_ = (u0_ * u1_) > tlim; \
    if (TSGN) { kp2_m p_ = KP2_PARIDAD(n0_, n1_) & uno_i; gt_ &= (p_ == cero_i); } \
    (AMB) = gt_; \
} while (0)

/* La cota en un punto: true si la trampa puede cumplirse (hay que decidirla con el intérprete). */
KP2_ATR static inline bool kp2_amb1(const kp2_ctx *c, double x, double y) {
    KP2_CONSTANTES;
    kp2_m amb;
    kp2_v X = KP2_DUP(x), Y = KP2_DUP(y);
    KP2_COTA(amb, X, Y, c->p.tsgn);
    return amb[0] != 0;
}

/* Una vuelta exacta de un punto: devuelve si se cumplió alguna condición; *adv cuenta los pasos. */
KP2_ATR static int kp2_paso(const kp2_ctx *c, double *x, double *y, double cu, double cv, uint64_t *adv) {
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
    if (kp2_vuelta(p, x, y, cu, cv)) {
        (*adv)++;
        fired = 1;
    }
    return fired;
}

/* Vueltas que faltan desde la vuelta global t hasta la siguiente que sea múltiplo de KP2_REJILLA (una potencia de 2): las
 * instantáneas de Brent se toman en esas vueltas, así que los carriles de una ranura las comparten y salen juntos a la
 * ruta lenta. Con KP2_REJILLA 1, cada carril a su ventana exacta. */
#define KP2_HUECO(t) ((-(t)) & (KP2_REJILLA - 1))

typedef struct kp2_slot {
    kp2_v x, y, cu, cv, sx, sy, x2, y2;
    kp2_m on, tr;          /* tr: carriles con evento de datos en la vuelta que trata kp2_lento */
    int id[KP2_L];
    int64_t start[KP2_L], base[KP2_L], snapit[KP2_L], snapnext[KP2_L], win[KP2_L], ev[KP2_L];
    uint64_t snapadv[KP2_L], cert[KP2_L];   /* cert: vuelta desde la que toca otro intento de certificado */
    int64_t evmin;         /* la menor ev de los carriles; INT64_MAX si la ranura está vacía */
} kp2_slot;

/* Marca de evento del carril: instantánea o fin. */
KP2_ATR static inline void kp2_prog(kp2_slot *S, const kp2_io *io, int l) {
    int64_t e = S->start[l] + S->snapnext[l], f = S->start[l] + (int64_t)io->reps;
    S->ev[l] = e < f ? e : f;
}

KP2_ATR static void kp2_terminar(kp2_slot *S, kp2_io *io, int l, double xv, double yv, uint64_t adv, int motivo) {
    int id = S->id[l];
    io->OX[id] = xv;
    io->OY[id] = yv;
    io->OADV[id] = adv;
    if (io->OFIN) io->OFIN[id] = (uint8_t)motivo;
}

KP2_ATR static void kp2_cargar(const kp2_ctx *c, kp2_slot *S, kp2_io *io, int l, int64_t tn) {
    double *x = (double *)&S->x, *y = (double *)&S->y, *cu = (double *)&S->cu, *cv = (double *)&S->cv;
    double *sx = (double *)&S->sx, *sy = (double *)&S->sy;
    long long *on = (long long *)&S->on;
    /* Con trampa la vuelta es cara y el estado suele venir de un tramo sin ella: se prueba el certificado al entrar. */
    while (c->cert && c->p.trap && io->next < io->n) {
        int id = io->next;
        double xv = io->IX[id], yv = io->IY[id];
        if (!kp2_certificado(c, &xv, &yv, c->p.cu >= 0 ? io->ICU[id] : c->p.cuc,
                             c->p.cv >= 0 ? io->ICV[id] : c->p.cvc, io->reps, KP2_QMIN)) break;
        S->id[l] = id;
        kp2_terminar(S, io, l, xv, yv, io->reps, 4);
        io->next++;
    }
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
        S->cert[l] = io->antes >> 1;
        S->win[l] = KP2_W0;
        S->snapnext[l] = KP2_W0 + KP2_HUECO(tn + KP2_W0);
        kp2_prog(S, io, l);
    } else {
        S->id[l] = -1;
        x[l] = y[l] = cu[l] = cv[l] = 0.0;
        sx[l] = sy[l] = 1.0;
        on[l] = 0;
        S->ev[l] = INT64_MAX;
    }
}

/* Marca del carril tras it vueltas, con el estado (xv, yv) y adv pasos: o el certificado dice cómo acaba, o se renueva la
 * instantánea. true si el carril acabó (y ya lleva otro punto). */
KP2_ATR static bool kp2_foto(const kp2_ctx *c, kp2_slot *S, kp2_io *io, int l, int64_t tn, uint64_t it, double xv, double yv,
                             uint64_t adv) {
    if (c->cert && it >= S->cert[l]) {
        S->cert[l] = it + ((it + io->antes) >> 1);
        double xc = xv, yc = yv;
        uint64_t quedan = io->reps - it;
        if (kp2_certificado(c, &xc, &yc, ((double *)&S->cu)[l], ((double *)&S->cv)[l], quedan,
                            kp2_periodos((it + io->antes) / 64))) {
            kp2_terminar(S, io, l, xc, yc, adv + quedan, 4);
            kp2_cargar(c, S, io, l, tn);
            return true;
        }
    }
    ((double *)&S->sx)[l] = xv;
    ((double *)&S->sy)[l] = yv;
    S->snapit[l] = (int64_t)it;
    S->snapadv[l] = adv;
    S->win[l] += S->win[l] >> KP2_WS;
    S->snapnext[l] = (int64_t)it + S->win[l] + KP2_HUECO(tn + S->win[l]);
    return false;
}

/* Ruta lenta de un carril vivo con evento de datos: rehace en escalar su vuelta tn (desde el estado de antes) y trata
 * los eventos. */
KP2_ATR static void kp2_lento1(const kp2_ctx *c, kp2_slot *S, kp2_io *io, int l, int64_t tn) {
    double *xa = (double *)&S->x, *ya = (double *)&S->y;
    double xv = xa[l], yv = ya[l];
    double cu = ((double *)&S->cu)[l], cv = ((double *)&S->cv)[l];
    uint64_t adv = (uint64_t)((tn - 1) - S->base[l]);
    int fired = kp2_paso(c, &xv, &yv, cu, cv, &adv);
    uint64_t it = (uint64_t)(tn - S->start[l]);
    if (!fired) { kp2_terminar(S, io, l, xv, yv, adv, 1); kp2_cargar(c, S, io, l, tn); return; }
    if (it >= io->reps) { kp2_terminar(S, io, l, xv, yv, adv, 2); kp2_cargar(c, S, io, l, tn); return; }
    double *sx = (double *)&S->sx, *sy = (double *)&S->sy;
    if (kp2_bits(xv) == kp2_bits(sx[l]) && kp2_bits(yv) == kp2_bits(sy[l])) {
        /* Ciclo exacto: el estado de la vuelta it es el de snapit. */
        uint64_t lam = it - (uint64_t)S->snapit[l];
        uint64_t rem = io->reps - it, q = rem / lam, rr = rem % lam;
        adv += q * (adv - S->snapadv[l]);
        for (uint64_t k = 0; k < rr; k++)
            if (!kp2_paso(c, &xv, &yv, cu, cv, &adv)) break;
        kp2_terminar(S, io, l, xv, yv, adv, 3);
        kp2_cargar(c, S, io, l, tn);
        return;
    }
    if ((int64_t)it >= S->snapnext[l] && kp2_foto(c, S, io, l, tn, it, xv, yv, adv)) return;
    xa[l] = xv;
    ya[l] = yv;
    S->base[l] = tn - (int64_t)adv;
    kp2_prog(S, io, l);
}

/* Marca de un carril sin eventos de datos (la vuelta rápida vale): fin por número de vueltas o kp2_foto. */
KP2_ATR static void kp2_marca1(const kp2_ctx *c, kp2_slot *S, kp2_io *io, int l, int64_t tn) {
    double *xa = (double *)&S->x, *ya = (double *)&S->y;
    uint64_t it = (uint64_t)(tn - S->start[l]), adv = (uint64_t)(tn - S->base[l]);
    if (it >= io->reps) { kp2_terminar(S, io, l, xa[l], ya[l], adv, 2); kp2_cargar(c, S, io, l, tn); return; }
    if (!kp2_foto(c, S, io, l, tn, it, xa[l], ya[l], adv)) kp2_prog(S, io, l);
}

/* Las dos rutas de la ranura en la vuelta tn. lento: los carriles de tr la rehacen en escalar desde x, y; los demás
 * toman la vuelta rápida (x2, y2), que vale igual (mismas operaciones y sin evento de datos), y su marca si es tn.
 * marca: la vuelta rápida vale en todos (ya en x, y) y se tratan los carriles cuya marca es tn. Las dos dejan en evmin
 * la menor marca, carril a carril (leer las ev recién escritas con un vector obligaría a esperar a que se escriban). */
__attribute__((noinline))
KP2_ATR static void kp2_lento(const kp2_ctx *c, kp2_slot *S, kp2_io *io, int64_t tn) {
    const long long *tr = (const long long *)&S->tr;
    double *xa = (double *)&S->x, *ya = (double *)&S->y, *x2 = (double *)&S->x2, *y2 = (double *)&S->y2;
    int64_t e = INT64_MAX;
    for (int l = 0; l < KP2_L; l++) {
        if (S->id[l] >= 0) {
            if (tr[l]) {
                kp2_lento1(c, S, io, l, tn);
            } else {
                xa[l] = x2[l];
                ya[l] = y2[l];
                if (S->ev[l] == tn) kp2_marca1(c, S, io, l, tn);
            }
        }
        e = S->ev[l] < e ? S->ev[l] : e;
    }
    S->evmin = e;
}

__attribute__((noinline))
KP2_ATR static void kp2_marca(const kp2_ctx *c, kp2_slot *S, kp2_io *io, int64_t tn) {
    int64_t e = INT64_MAX;
    for (int l = 0; l < KP2_L; l++) {
        if (S->id[l] >= 0 && S->ev[l] == tn) kp2_marca1(c, S, io, l, tn);
        e = S->ev[l] < e ? S->ev[l] : e;
    }
    S->evmin = e;
}

/* Una vuelta rápida de una ranura: si nada pasa, el estado avanza sin condiciones; si no, una sola rama. EV es la
 * menor marca de los carriles de la ranura (INT64_MAX si está vacía). */
#define KP2_UNA(S, X, Y, CU, CV, SX, SY, ON, EV, ACT, TRAP, FORMA) do { \
    if (ACT) { \
        kp2_m amb_ = KP2_DUP(0); \
        if (TRAP) KP2_COTA(amb_, X, Y, kp2_TSGN); \
        KP2_PASO(FORMA, X, Y, CU, CV, un_, vn_, su_) \
        kp2_m tr_ = (~(su_ < radv)) | ((un_ == (SX)) & (vn_ == (SY))) | amb_; \
        if (kp2_ONM) tr_ &= (ON); \
        if (__builtin_expect((KP2_ALGUNO(tr_) != 0) | (tn == (EV)), 0)) { \
            if (KP2_ALGUNO(tr_) == 0) { (S)->x = un_; (S)->y = vn_; kp2_marca(c, (S), io, tn); } \
            else { (S)->x = (X); (S)->y = (Y); (S)->x2 = un_; (S)->y2 = vn_; (S)->tr = tr_; kp2_lento(c, (S), io, tn); } \
            (X) = (S)->x; (Y) = (S)->y; (CU) = (S)->cu; (CV) = (S)->cv; \
            (SX) = (S)->sx; (SY) = (S)->sy; (ON) = (S)->on; \
            (EV) = (S)->evmin; \
            (ACT) = (EV) != INT64_MAX; \
        } else { \
            (X) = un_; (Y) = vn_; \
        } \
    } \
} while (0)

/* Una función por combinación (constantes de compilación): DYX (Y ← V + (Y² − X²) o + (X² − Y²)), TSGN (prueba de
 * signos de la trampa), FORMA (la de KP2_PASO) y ONM (máscara de carriles vivos: hace falta solo si la cota de la trampa
 * puede ser cierta en los carriles vacíos, (0, 0); si no, un carril vacío no dispara nada: no escapa, no cumple la trampa
 * y su instantánea (1, 1) no se repite). Así no se lee el plan en el bucle y hay menos registros vivos. */
#define KP2_NUCLEO(NOMBRE, TRAP, DYX, TSGN, ONM, FORMA) \
KP2_ATR static void NOMBRE(const kp2_ctx *c, kp2_io *io) { \
    KP2_CONST_PASO(&c->p) \
    const int dyx = (DYX); \
    enum { kp2_TSGN = (TSGN), kp2_ONM = (ONM) }; \
    KP2_CONSTANTES; \
    kp2_slot SL[4]; \
    int64_t tn = 0; \
    for (int k = 0; k < 4; k++) { \
        int n_ = io->n; \
        int64_t e_ = INT64_MAX; \
        if (k >= KP2_SLOTS) io->n = 0; \
        for (int l = 0; l < KP2_L; l++) { kp2_cargar(c, &SL[k], io, l, 0); e_ = SL[k].ev[l] < e_ ? SL[k].ev[l] : e_; } \
        io->n = n_; \
        SL[k].evmin = e_; \
    } \
    kp2_v x0 = SL[0].x, y0 = SL[0].y, cu0 = SL[0].cu, cv0 = SL[0].cv, sx0 = SL[0].sx, sy0 = SL[0].sy; kp2_m on0 = SL[0].on; \
    kp2_v x1 = SL[1].x, y1 = SL[1].y, cu1 = SL[1].cu, cv1 = SL[1].cv, sx1 = SL[1].sx, sy1 = SL[1].sy; kp2_m on1 = SL[1].on; \
    kp2_v x2 = SL[2].x, y2 = SL[2].y, cu2 = SL[2].cu, cv2 = SL[2].cv, sx2 = SL[2].sx, sy2 = SL[2].sy; kp2_m on2 = SL[2].on; \
    kp2_v x3 = SL[3].x, y3 = SL[3].y, cu3 = SL[3].cu, cv3 = SL[3].cv, sx3 = SL[3].sx, sy3 = SL[3].sy; kp2_m on3 = SL[3].on; \
    int64_t e0 = SL[0].evmin, e1 = SL[1].evmin, e2 = SL[2].evmin, e3 = SL[3].evmin; \
    int a0 = e0 != INT64_MAX; \
    int a1 = KP2_SLOTS > 1 && e1 != INT64_MAX; \
    int a2 = KP2_SLOTS > 2 && e2 != INT64_MAX; \
    int a3 = KP2_SLOTS > 3 && e3 != INT64_MAX; \
    while (a0 | a1 | a2 | a3) { \
        tn++; \
        KP2_UNA(&SL[0], x0, y0, cu0, cv0, sx0, sy0, on0, e0, a0, TRAP, FORMA); \
        if (KP2_SLOTS > 1) KP2_UNA(&SL[1], x1, y1, cu1, cv1, sx1, sy1, on1, e1, a1, TRAP, FORMA); \
        if (KP2_SLOTS > 2) KP2_UNA(&SL[2], x2, y2, cu2, cv2, sx2, sy2, on2, e2, a2, TRAP, FORMA); \
        if (KP2_SLOTS > 3) KP2_UNA(&SL[3], x3, y3, cu3, cv3, sx3, sy3, on3, e3, a3, TRAP, FORMA); \
    } \
    _Static_assert(KP2_SLOTS >= 1 && KP2_SLOTS <= 4, "KP2_SLOTS"); \
    (void)cu1; (void)cv1; (void)sx1; (void)sy1; (void)on1; (void)e1; \
    (void)cu2; (void)cv2; (void)sx2; (void)sy2; (void)on2; (void)e2; \
    (void)cu3; (void)cv3; (void)sx3; (void)sy3; (void)on3; (void)e3; \
}
/* kp2_n_p<dyx><forma> y kp2_n_t<dyx><tsgn><onm><forma>. Con forma > 0, la trampa va siempre con máscara. */
KP2_NUCLEO(kp2_n_p00, 0, 0, 0, 0, 0)
KP2_NUCLEO(kp2_n_p10, 0, 1, 0, 0, 0)
KP2_NUCLEO(kp2_n_t0000, 1, 0, 0, 0, 0)
KP2_NUCLEO(kp2_n_t0010, 1, 0, 0, 1, 0)
KP2_NUCLEO(kp2_n_t0100, 1, 0, 1, 0, 0)
KP2_NUCLEO(kp2_n_t0110, 1, 0, 1, 1, 0)
KP2_NUCLEO(kp2_n_t1000, 1, 1, 0, 0, 0)
KP2_NUCLEO(kp2_n_t1010, 1, 1, 0, 1, 0)
KP2_NUCLEO(kp2_n_t1100, 1, 1, 1, 0, 0)
KP2_NUCLEO(kp2_n_t1110, 1, 1, 1, 1, 0)
#define KP2_NUCLEOS_CON_SIGNOS(FORMA) \
KP2_NUCLEO(kp2_n_p0##FORMA, 0, 0, 0, 0, FORMA) \
KP2_NUCLEO(kp2_n_p1##FORMA, 0, 1, 0, 0, FORMA) \
KP2_NUCLEO(kp2_n_t001##FORMA, 1, 0, 0, 1, FORMA) \
KP2_NUCLEO(kp2_n_t011##FORMA, 1, 0, 1, 1, FORMA) \
KP2_NUCLEO(kp2_n_t101##FORMA, 1, 1, 0, 1, FORMA) \
KP2_NUCLEO(kp2_n_t111##FORMA, 1, 1, 1, 1, FORMA)
KP2_NUCLEOS_CON_SIGNOS(1)
KP2_NUCLEOS_CON_SIGNOS(2)
KP2_NUCLEOS_CON_SIGNOS(3)

/* KP3_DIRECTO: hasta K vueltas del paso, sin trampa, de n puntos con estado X, Y. En grupos de carriles que no
 * se rellenan: los puntos seguidos son píxeles vecinos y acaban casi a la vez. Deja el estado en X, Y y las vueltas
 * cumplidas en adv.
 * En las tandas largas casi ningún punto escapa: se dan KP3_VISTA vueltas seguidas y, si no ha escapado ninguno de los
 * vivos, se cuentan de golpe; si no, se rehacen desde donde estaban contando cada una. */
#define KP3_VISTA 16
#define KP3_LARGA 256
#define KP3_ESCAPAR(NOMBRE, FORMA, DYX) \
KP2_ATR static void NOMBRE(const kp2_plan *p, int K, int n, double *X, double *Y, const double *CU, const double *CV, \
                           uint64_t *adv) { \
    kp3_escapar_forma(p, K, n, X, Y, CU, CV, adv, FORMA, DYX); \
}
KP2_ATR static inline __attribute__((always_inline))
void kp3_escapar_forma(const kp2_plan *p, int K, int n, double *X, double *Y, const double *CU, const double *CV,
                       uint64_t *adv, const int forma, const int dyx) {
    enum { G = KP3_GRUPO, C = KP3_GRUPO * KP2_L };
    KP2_CONST_PASO(p)
    for (int i = 0; i < n; i += C) {
        kp2_v x[G], y[G], cu[G], cv[G];
        kp2_m viva[G], cuenta[G];
        int m = n - i < C ? n - i : C;
        if (m == C) {
            memcpy(x, X + i, sizeof(x));
            memcpy(y, Y + i, sizeof(y));
            memcpy(cu, CU + i, sizeof(cu));
            memcpy(cv, CV + i, sizeof(cv));
        } else {
            /* Los carriles de más no dan ninguna vuelta: |z|² no es menor que rad. */
            for (int g = 0; g < G; g++) x[g] = y[g] = radv + (kp2_v)KP2_DUP(1.0);
            memset(cu, 0, sizeof(cu));
            memset(cv, 0, sizeof(cv));
            memcpy(x, X + i, (size_t)m * sizeof(double));
            memcpy(y, Y + i, (size_t)m * sizeof(double));
            memcpy(cu, CU + i, (size_t)m * sizeof(double));
            memcpy(cv, CV + i, (size_t)m * sizeof(double));
        }
        for (int g = 0; g < G; g++) {
            viva[g] = (kp2_m)KP2_DUP(-1);
            cuenta[g] = (kp2_m)KP2_DUP(0);
        }
        /* Los carriles que escapan siguen dando vueltas sin contar: su estado ya no se usa (puede llegar a infinito o a NaN,
         * y ninguno es menor que rad). Si quedan vivos se mira cada dos vueltas. */
#define KP3_CONTADA(ALGUNA) \
            for (int g = 0; g < G; g++) { \
                KP2_PASO(forma, x[g], y[g], cu[g], cv[g], un_, vn_, su_) \
                viva[g] &= su_ < radv; \
                cuenta[g] -= viva[g]; \
                x[g] = un_; \
                y[g] = vn_; \
                ALGUNA |= viva[g]; \
            }
        int k = 0;
        while (K >= KP3_LARGA && K - k >= KP3_VISTA) {
            kp2_v xa[G], ya[G];
            kp2_m todas[G], falta = KP2_DUP(0), quedan;
            memcpy(xa, x, sizeof(x));
            memcpy(ya, y, sizeof(y));
            for (int g = 0; g < G; g++) todas[g] = viva[g];
            for (int j = 0; j < KP3_VISTA; j++) {
                for (int g = 0; g < G; g++) {
                    KP2_PASO(forma, x[g], y[g], cu[g], cv[g], un_, vn_, su_)
                    todas[g] &= su_ < radv;
                    x[g] = un_;
                    y[g] = vn_;
                }
            }
            k += KP3_VISTA;
            for (int g = 0; g < G; g++) falta |= viva[g] ^ todas[g];
            if (KP2_ALGUNO(falta) == 0) {
                for (int g = 0; g < G; g++) cuenta[g] += viva[g] & KP3_VISTA;
                continue;
            }
            memcpy(x, xa, sizeof(x));
            memcpy(y, ya, sizeof(y));
            for (int j = 0; j < KP3_VISTA; j++) {
                quedan = (kp2_m)KP2_DUP(0);
                KP3_CONTADA(quedan)
            }
            if (KP2_ALGUNO(quedan) == 0) k = K;
        }
        for (; k < K; k++) {
            kp2_m alguna = KP2_DUP(0);
            KP3_CONTADA(alguna)
            if ((k & 1) && KP2_ALGUNO(alguna) == 0) break;
        }
#undef KP3_CONTADA
        if (m == C) {
            memcpy(X + i, x, sizeof(x));
            memcpy(Y + i, y, sizeof(y));
            memcpy(adv + i, cuenta, sizeof(cuenta));
        } else {
            memcpy(X + i, x, (size_t)m * sizeof(double));
            memcpy(Y + i, y, (size_t)m * sizeof(double));
            memcpy(adv + i, cuenta, (size_t)m * sizeof(uint64_t));
        }
    }
}
KP3_ESCAPAR(kp3_escapar_0_0, 0, 0)
KP3_ESCAPAR(kp3_escapar_0_1, 0, 1)
KP3_ESCAPAR(kp3_escapar_1_0, 1, 0)
KP3_ESCAPAR(kp3_escapar_1_1, 1, 1)
KP3_ESCAPAR(kp3_escapar_2_0, 2, 0)
KP3_ESCAPAR(kp3_escapar_2_1, 2, 1)
KP3_ESCAPAR(kp3_escapar_3_0, 3, 0)
KP3_ESCAPAR(kp3_escapar_3_1, 3, 1)
KP3_ESCAPAR(kp3_escapar_9_0, 9, 0)
KP3_ESCAPAR(kp3_escapar_9_1, 9, 1)
KP3_ESCAPAR(kp3_escapar_10_0, 10, 0)
KP3_ESCAPAR(kp3_escapar_10_1, 10, 1)
KP3_ESCAPAR(kp3_escapar_11_0, 11, 0)
KP3_ESCAPAR(kp3_escapar_11_1, 11, 1)
KP3_ESCAPAR(kp3_escapar_12_1, 12, 1)
KP3_ESCAPAR(kp3_escapar_13_1, 13, 1)
KP3_ESCAPAR(kp3_escapar_14_1, 14, 1)
KP3_ESCAPAR(kp3_escapar_15_1, 15, 1)
KP2_ATR static void kp3_escapar(const kp2_plan *p, int K, int n, double *X, double *Y, const double *CU, const double *CV,
                                uint64_t *adv) {
    typedef void (*kp3_fn)(const kp2_plan *, int, int, double *, double *, const double *, const double *, uint64_t *);
    static const kp3_fn tab[3][2] = {
        {kp3_escapar_1_0, kp3_escapar_1_1},
        {kp3_escapar_2_0, kp3_escapar_2_1},
        {kp3_escapar_3_0, kp3_escapar_3_1}};
    static const kp3_fn fija[2][4][2] = {
        {{kp3_escapar_0_0, kp3_escapar_0_1}, {kp3_escapar_9_0, kp3_escapar_9_1},
         {kp3_escapar_10_0, kp3_escapar_10_1}, {kp3_escapar_11_0, kp3_escapar_11_1}},
        {{kp3_escapar_12_1, kp3_escapar_12_1}, {kp3_escapar_13_1, kp3_escapar_13_1},
         {kp3_escapar_14_1, kp3_escapar_14_1}, {kp3_escapar_15_1, kp3_escapar_15_1}}};
    if (p->orden == 0 && !p->dn) fija[p->da != 0][(p->mx ? 1 : 0) + (p->my ? 2 : 0)][p->dyx](p, K, n, X, Y, CU, CV, adv);
    else tab[p->orden][p->dyx](p, K, n, X, Y, CU, CV, adv);
}

/* si[i] = 1 si merece la pena probar kp2_certificado desde el estado i: alguna de sus qmax vueltas siguientes vuelve cerca y
 * el ciclo contrae. Es algo más estricto que las comprobaciones de kp2_certificado ((1 - t)/2 <= 1 - sqrt(t)); solo ahorra
 * intentos, porque sin certificado la órbita sigue dando vueltas. Los que no llenan un grupo van todos a 1. */
KP2_ATR static inline __attribute__((always_inline))
void kp3_cerca_forma(const kp2_plan *p, double d2max, int qmax, int n, const double *X, const double *Y, const double *CU,
                     const double *CV, uint8_t *si, const int forma) {
    enum { G = KP3_GRUPO, C = KP3_GRUPO * KP2_L };
    const kp2_v lim = KP2_DUP(d2max), dk2 = KP2_DUP(4.0 * p->kap * p->kap);
    const int dyx = p->dyx;
    KP2_CONST_PASO(p)
    int i = 0;
    for (; i + C <= n; i += C) {
        kp2_v x[G], y[G], cu[G], cv[G], x0[G], y0[G], t[G];
        kp2_m f[G];
        memcpy(x, X + i, sizeof(x));
        memcpy(y, Y + i, sizeof(y));
        memcpy(cu, CU + i, sizeof(cu));
        memcpy(cv, CV + i, sizeof(cv));
        for (int g = 0; g < G; g++) {
            x0[g] = x[g];
            y0[g] = y[g];
            t[g] = (kp2_v)KP2_DUP(1.0);
            f[g] = (kp2_m)KP2_DUP(0);
        }
        for (int q = 0; q < qmax; q++) {
            for (int g = 0; g < G; g++) {
                KP2_PASO(forma, x[g], y[g], cu[g], cv[g], un_, vn_, su_);
                t[g] *= dk2 * su_;
                x[g] = un_;
                y[g] = vn_;
                kp2_v dx = un_ - x0[g], dy = vn_ - y0[g], u = 0.5 * (1.0 - t[g]), d2 = dx * dx + dy * dy, uu = u * u;
                f[g] |= (t[g] < 1.0) & (d2 < uu * lim) & (d2 < KP2_CIERRE * uu * uu);
            }
        }
        for (int g = 0; g < G; g++) for (int l = 0; l < KP2_L; l++) si[i + g * KP2_L + l] = f[g][l] != 0;
    }
    for (; i < n; i++) si[i] = 1;
}
KP2_ATR static void kp3_cerca(const kp2_plan *p, double d2max, int qmax, int n, const double *X, const double *Y,
                              const double *CU, const double *CV, uint8_t *si) {
    if (p->simple) kp3_cerca_forma(p, d2max, qmax, n, X, Y, CU, CV, si, 0);
    else if (p->orden == 0) kp3_cerca_forma(p, d2max, qmax, n, X, Y, CU, CV, si, 1);
    else if (p->orden == 1) kp3_cerca_forma(p, d2max, qmax, n, X, Y, CU, CV, si, 2);
    else kp3_cerca_forma(p, d2max, qmax, n, X, Y, CU, CV, si, 3);
}

/* si[i] = 1 certifica que z² + c, c = (s·CV, CU), tiene un punto fijo con |λ| <= 1 - 2^-13 o un ciclo de periodo 2 con
 * |λ| <= 1 - 2^-12. Los límites de la cuenta, |λ|² <= L1 y |λ|² <= L2, son algo menores: el redondeo los puede cruzar. Con
 * a + bi = 1 - 4c y m = |1 - 4c|, |λ|² = 1 + m - sqrt(2(m + a)), y |λ|² <= L equivale a W <= 0 o W² <= 4L²m², con
 * W = m² - 2a + (1 - L)². Fuera de 1e-4 <= m² <= 16,5 no se decide: dentro, el redondeo mueve |λ|² menos de 1e-8. Con
 * periodo 2, λ = 4(c + 1). */
KP2_ATR static void kp3_dentro(double s, double L1, double L2, int n, const double *CU, const double *CV, uint8_t *si) {
    const double h = (1.0 - L1) * (1.0 - L1), l4 = 4.0 * L1 * L1, l16 = L2 * (1.0 / 16.0);
    for (int i = 0; i < n; i += KP2_L) {
        int m = n - i < KP2_L ? n - i : KP2_L;
        kp2_v u = KP2_DUP(0.0), v = KP2_DUP(0.0);
        if (m == KP2_L) {
            memcpy(&u, CU + i, sizeof(u));
            memcpy(&v, CV + i, sizeof(v));
        } else {
            memcpy(&u, CU + i, (size_t)m * sizeof(double));
            memcpy(&v, CV + i, (size_t)m * sizeof(double));
        }
        v *= s;
        kp2_v a = 1.0 - 4.0 * v, b = 4.0 * u, m2 = a * a + b * b, w = m2 - 2.0 * a + h, d = v + 1.0;
        kp2_m si_ = ((m2 >= 1e-4) & (m2 <= 16.5) & ((w <= 0.0) | (w * w <= l4 * m2))) | (d * d + u * u <= l16);
        typedef uint8_t kp3_oct __attribute__((vector_size(KP2_L)));
        kp3_oct r = __builtin_convertvector(si_ & 1LL, kp3_oct);
        if (m == KP2_L) memcpy(si + i, &r, sizeof(r));
        else memcpy(si + i, &r, (size_t)m);
    }
}

KP2_ATR static void kp2_correr(const kp2_ctx *c, kp2_io *io) {
    io->next = 0;
    const int forma = c->p.simple ? 0 : 1 + c->p.orden;
    if (!c->p.trap) {
        static void (*const tab[4][2])(const kp2_ctx *, kp2_io *) = {
            {kp2_n_p00, kp2_n_p10}, {kp2_n_p01, kp2_n_p11}, {kp2_n_p02, kp2_n_p12}, {kp2_n_p03, kp2_n_p13}};
        tab[forma][c->p.dyx](c, io);
        return;
    }
    static void (*const tab[4][8])(const kp2_ctx *, kp2_io *) = {
        {kp2_n_t0000, kp2_n_t0010, kp2_n_t0100, kp2_n_t0110, kp2_n_t1000, kp2_n_t1010, kp2_n_t1100, kp2_n_t1110},
        {kp2_n_t0011, kp2_n_t0011, kp2_n_t0111, kp2_n_t0111, kp2_n_t1011, kp2_n_t1011, kp2_n_t1111, kp2_n_t1111},
        {kp2_n_t0012, kp2_n_t0012, kp2_n_t0112, kp2_n_t0112, kp2_n_t1012, kp2_n_t1012, kp2_n_t1112, kp2_n_t1112},
        {kp2_n_t0013, kp2_n_t0013, kp2_n_t0113, kp2_n_t0113, kp2_n_t1013, kp2_n_t1013, kp2_n_t1113, kp2_n_t1113}};
    int onm = kp2_amb1(c, 0.0, 0.0);
    tab[forma][(c->p.dyx ? 4 : 0) + (c->p.tsgn ? 2 : 0) + onm](c, io);
}
