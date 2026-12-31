/* SPDX-License-Identifier: AGPL-3.0-only */
/* Certificado de órbita interior para los tramos de KP2_FIRM (Kripta Studios, 2026-12-22): si la órbita ha entrado en
 * una cadena de discos que la vuelta lleva dentro de sí misma, se cumplirá el paso en todas las vueltas que quedan y el
 * contador se sabe sin darlas. Solo vale si X e Y ya no influyen en ninguna salida (kp2_muertos).
 * Con X e Y muertos valen también los tramos con guardas (kripta_ps_tramos_compila.inc): partiendo de números finitos,
 * una vuelta de este paso no da ningún NaN, y las formas que la guarda de cero junta en una clase solo difieren en el
 * signo de algún cero de X o de Y, que ni la condición ni la trampa ven y que no llega a ninguna salida.
 *
 * La vuelta exacta es F(X, Y) = (U + k·X·Y, V ± (Y² − X²)), con los abs que lleve. Sin ellos y con |k| = 2 es z² + c salvo
 * un giro o una simetría fijos. Con K = max(1, |k|/2) (kap en el plan),
 *     |F(z) − F(p)| <= K·|z − p|·|z + p| <= K·r·(2|p| + r)   para todo z del disco D(p, r),
 * porque el producto se estira |k|/2 veces y la resta ninguna. Los abs no aumentan ninguna distancia: ||a| − |b|| <=
 * |a − b| en la resta y en el producto, y con |X|·Y se compara (|X|, Y) con (|pX|, Y), que está igual de lejos o menos y
 * tiene el mismo módulo. Así vale igual con el pliegue de un abs dentro del disco, sin mirar de qué lado cae cada punto.
 * La vuelta en coma flotante se aparta de F menos de K·KP2_ERR(rad) mientras |z|² y |F(z)|² < rad: entre todos los
 * redondeos (dos en el producto, uno en cada suma, tres en la resta) no pasan de 2^-53·(5·K·rad + 2).
 * Los centros son la propia órbita: p0 el estado, p1..pq sus q vueltas siguientes. Con r0 y r(i+1) = K·ri·(2|pi| + ri) +
 * 2·K·KP2_ERR (una vez por z y otra por p), si rq + |pq − p0| <= r0 el último disco cae dentro del primero: ningún z de
 * los discos sale de ellos. Si además |pi| + ri < sqrt(rad) y la trampa no salta en ningún punto de ningún disco, el
 * paso se cumple siempre.
 * La idea del certificado por discos es de Teseo (ver NOTICE). Solo se incluye desde kripta_ps_cuadratica.inc. */

#define KP2_QMAX 64                      /* periodo más largo que se prueba */
#define KP2_QMIN 8                       /* y el que se prueba siempre */
#define KP2_ERR(rad) (0x1p-49 * ((rad) + 1.0))
#define KP2_HOLGURA (1.0 + 0x1p-40)      /* cubre el redondeo de las cuentas del propio certificado */
#define KP2_MUERTOS_MAX 4096             /* instrucciones que recorre kp2_muertos como mucho */

/* ---- X e Y no llegan a ninguna salida ---- */

/* Pila abstracta: cada hueco lleva la marca del valor que tiene (dos huecos con la misma marca valen lo mismo) o 0 si el
 * valor puede depender de X o de Y. */
typedef struct kp2_pila {
    int sp;
    int m[BP_PS_STACK_MAX];
} kp2_pila;

typedef struct kp2_rec {
    const bc_insn *code;
    int marca;             /* última marca dada */
    int quedan;            /* instrucciones que aún se pueden recorrer */
} kp2_rec;

/* Huecos que toma una operación que deja un único resultado; 0 si mueve la pila. */
static int kp2_operandos(ps_op_id op) {
    switch (op) {
        case PS_OP_ABS: case PS_OP_CEILING: case PS_OP_COS: case PS_OP_CVI: case PS_OP_CVR: case PS_OP_FLOOR:
        case PS_OP_LN: case PS_OP_LOG: case PS_OP_NEG: case PS_OP_ROUND: case PS_OP_SIN: case PS_OP_SQRT:
        case PS_OP_TRUNCATE: case PS_OP_NOT:
            return 1;
        case PS_OP_ADD: case PS_OP_ATAN: case PS_OP_DIV: case PS_OP_EXP: case PS_OP_IDIV: case PS_OP_MOD:
        case PS_OP_MUL: case PS_OP_SUB: case PS_OP_AND: case PS_OP_OR: case PS_OP_XOR: case PS_OP_BITSHIFT:
        case PS_OP_EQ: case PS_OP_NE: case PS_OP_LT: case PS_OP_LE: case PS_OP_GT: case PS_OP_GE:
            return 2;
        default:
            return 0;
    }
}

/* index, copy y roll con los lit operandos literales que acaban en code[pc - 1]. */
static bool kp2_mover(const kp2_rec *R, int pc, int lit, ps_op_id op, kp2_pila *p) {
    int na = op == PS_OP_ROLL ? 2 : 1;
    if (lit < na || p->sp < na) return false;
    double a = R->code[pc - na].u.num, b = R->code[pc - 1].u.num;
    if (!(fabs(a) <= 1e6 && fabs(b) <= 1e6)) return false;
    int n = (int)a, sp = p->sp - na;
    if (n < 0 || n > sp) return false;
    if (op == PS_OP_INDEX) {
        if (n >= sp) return false;
        p->m[sp] = p->m[sp - 1 - n];
        p->sp = sp + 1;
    } else if (op == PS_OP_COPY) {
        if (sp + n > BP_PS_STACK_MAX) return false;
        memcpy(p->m + sp, p->m + sp - n, (size_t)n * sizeof(int));
        p->sp = sp + n;
    } else {
        int tmp[BP_PS_STACK_MAX], j = (int)b;
        for (int i = 0; i < n; i++) tmp[(((i + j) % n) + n) % n] = p->m[sp - n + i];
        memcpy(p->m + sp - n, tmp, (size_t)n * sizeof(int));
        p->sp = sp;
    }
    return true;
}

/* Recorre [pc, fin) por todas sus ramas. false si algo no se puede seguir. */
static bool kp2_recorrer(kp2_rec *R, int pc, int fin, kp2_pila *p, int prof) {
    int lit = 0;           /* literales numéricos seguidos justo antes de pc */
    if (prof > 8) return false;
    while (pc < fin) {
        const bc_insn *in = &R->code[pc];
        if (R->quedan-- <= 0) return false;
        int lit0 = lit;
        lit = 0;
        switch (in->kind) {
            case BC_PUSH_NUM:
                lit = lit0 + 1;
                /* fallthrough */
            case BC_PUSH_BOOL:
                if (p->sp >= BP_PS_STACK_MAX) return false;
                p->m[p->sp++] = ++R->marca;
                break;
            case BC_REPEAT_SEQ:    /* detrás va el código plano del tramo, que hace lo mismo */
                break;
            case BC_JZ: {
                /* {si} if o {si} {no} ifelse: en el segundo caso, si acaba en un salto a la juntura. */
                int no = in->u.target, si_fin = no, junta = no;
                if (no <= pc || no > fin || p->sp < 1) return false;
                if (no - 1 > pc && R->code[no - 1].kind == BC_JMP) {
                    si_fin = no - 1;
                    junta = R->code[no - 1].u.target;
                    if (junta < no || junta > fin) return false;
                }
                bool limpia = p->m[--p->sp] != 0;
                kp2_pila q = *p;
                if (!kp2_recorrer(R, pc + 1, si_fin, p, prof + 1) || !kp2_recorrer(R, no, junta, &q, prof + 1) ||
                    p->sp != q.sp) return false;
                for (int i = 0; i < p->sp; i++) {
                    if (p->m[i] == q.m[i]) continue;
                    p->m[i] = (limpia && p->m[i] && q.m[i]) ? ++R->marca : 0;
                }
                pc = junta;
                continue;
            }
            case BC_OP: {
                ps_op_id op = in->u.op;
                int n = kp2_operandos(op);
                if (n > 0) {
                    if (p->sp < n) return false;
                    bool limpio = p->m[p->sp - 1] != 0 && p->m[p->sp - n] != 0;
                    p->sp -= n;
                    p->m[p->sp++] = limpio ? ++R->marca : 0;
                } else if (op == PS_OP_POP) {
                    if (p->sp < 1) return false;
                    p->sp--;
                } else if (op == PS_OP_DUP) {
                    if (p->sp < 1 || p->sp >= BP_PS_STACK_MAX) return false;
                    p->m[p->sp] = p->m[p->sp - 1];
                    p->sp++;
                } else if (op == PS_OP_EXCH) {
                    if (p->sp < 2) return false;
                    int t = p->m[p->sp - 1];
                    p->m[p->sp - 1] = p->m[p->sp - 2];
                    p->m[p->sp - 2] = t;
                } else if (op == PS_OP_INDEX || op == PS_OP_COPY || op == PS_OP_ROLL) {
                    if (!kp2_mover(R, pc, lit0, op, p)) return false;
                } else {
                    return false;
                }
                break;
            }
            default:
                return false;
        }
        pc++;
    }
    return true;
}

/* Con sp huecos al llegar a pc, ningún hueco que quede al final del programa depende de los huecos h1 y h2; con otros,
 * de ninguno salvo de esos dos. */
static bool kp2_muertos(const bp_ps_prog *prog, int pc, int sp, int h1, int h2, bool otros) {
    kp2_pila p;
    kp2_rec R = {prog->code, 0, KP2_MUERTOS_MAX};
    p.sp = sp;
    for (int i = 0; i < sp; i++) {
        int h = sp - 1 - i;
        p.m[i] = ((h == h1 || h == h2) == otros) ? ++R.marca : 0;
    }
    if (!kp2_recorrer(&R, pc, prog->code_len, &p, 0)) return false;
    for (int i = 0; i < p.sp; i++) if (!p.m[i]) return false;
    return true;
}

/* El tramo que empieza justo donde acaba s, si da la misma vuelta (con otra trampa o sin ella): su plan en *q. */
static const f1_seq *kp2_siguiente(const bp_ps_prog *prog, const f1_seq *s, const kp2_plan *p, kp2_plan *q) {
    if (s->skip >= prog->code_len || prog->code[s->skip].kind != BC_REPEAT_SEQ) return NULL;
    const f1_seq *t = &prog->f1_seqs[prog->code[s->skip].u.repeat_idx];
    if (!kp2_planear(t, q)) return NULL;
    return kp2_mismo_paso(p, q) ? t : NULL;
}

/* Con sp huecos en la pila, X e Y mueren al acabar el tramo s, o al acabar el que lo sigue. */
static bool kp2_estado_muere(const bp_ps_prog *prog, const f1_seq *s, const kp2_plan *p, int sp) {
    kp2_plan q;
    const f1_seq *t = kp2_siguiente(prog, s, p, &q);
    if (t && !f1_seq_feasible(prog, (int)(t - prog->f1_seqs), sp)) return false;
    return kp2_muertos(prog, t ? t->skip : s->skip, sp, p->xs, p->ys, false);
}

/* ---- el certificado ---- */

/* Los números del paso caben de sobra en las cuentas del certificado. */
static bool kp2_con_certificado(const kp2_plan *p) { return p->rad < 1e6 && p->kap < 1e3; }

/* La trampa de p no salta en ningún punto del disco D((x, y), r). Es la cota de KP2_COTA con cada ángulo en un
 * intervalo: |sen| = |cos| de la distancia a la cima más cercana, y la cota de Taylor del coseno en la menor. */
static bool kp2_nunca(const kp2_plan *p, double x, double y, double r) {
    const double g = 3.14159265358979323846 / 180.0, z[2] = {x, y};
    double cota = 1.0;
    int impar = 0;
    bool signo = true;     /* ningún seno cambia de signo en el disco */
    for (int t = 0; t < 2; t++) {
        double a = z[t] * p->tr_k[t] + p->tr_off[t] - 90.0, da = fabs(p->tr_k[t]) * r;
        if (!(fabs(a) <= 1e7 && da < 90.0)) return false;
        double n = nearbyint(a * (1.0 / 180.0)), d = fabs(a - 180.0 * n);
        impar ^= (int)n & 1;
        signo = signo && d + da < 90.0 - 1e-6;
        double q = d > da ? (d - da) * g : 0.0, w = q * q;
        cota *= 1.0 + w * (w * (1.0 / 24.0) - 0.5);
    }
    return cota < p->tlim || (p->tsgn && signo && impar);
}

/* Cuadrado de la mayor |pq − p0| / (1 − derivada del ciclo), que es r0/2, con la que se intenta: más allá los discos casi
 * nunca cierran, o abarcan más de 30 grados de la trampa y no la deciden. Solo ahorra intentos: no afecta a la prueba. */
static double kp2_d2max(const kp2_plan *p, const kp2_plan *sig) {
    double d = 0.25;
    for (int t = 0; t < 2; t++) {
        if (p->trap) d = fmin(d, 15.0 / fabs(p->tr_k[t]));
        if (sig) d = fmin(d, 15.0 / fabs(sig->tr_k[t]));
    }
    return d * d;
}

/* Con periodo 1 el disco cierra si |p1 - p0| <= u²/4, u = 1 - derivada; con otros, más o menos. Más lejos no se intenta. */
#define KP2_CIERRE 0.0625

/* Periodos que se prueban cuando compensa gastar hasta q vueltas. */
static inline int kp2_periodos(uint64_t q) { return q < KP2_QMIN ? KP2_QMIN : q > KP2_QMAX ? KP2_QMAX : (int)q; }

/* Desde el estado (*x, *y), con quedan vueltas por dar: true si se sabe que el paso se cumple en todas. Deja en (*x, *y)
 * el centro del disco en que acabará la órbita: un tramo siguiente que dé la misma vuelta cuenta lo mismo desde él. */
static bool kp2_certificado(const kp2_ctx *c, double *x, double *y, double cu, double cv, uint64_t quedan, int qmax) {
    const kp2_plan *p = &c->p;
    const double e2 = 2.0 * p->kap * KP2_ERR(p->rad), dk = 2.0 * p->kap;
    double px[KP2_QMAX + 1], py[KP2_QMAX + 1], m[KP2_QMAX], R[KP2_QMAX];
    double prod2 = 1.0;    /* cuadrado de la derivada del ciclo */
    int gasto = 0;
    px[0] = *x;
    py[0] = *y;
    for (int q = 1; q <= qmax; q++) {
        double xv = px[q - 1], yv = py[q - 1];
        prod2 *= dk * dk * (xv * xv + yv * yv);
        if (!kp2_vuelta(p, &xv, &yv, cu, cv)) return false;
        px[q] = xv;
        py[q] = yv;
        double dx = xv - px[0], dy = yv - py[0], d2 = dx * dx + dy * dy;
        if (!(prod2 < 1.0) || !(d2 < c->d2max)) continue;
        double u = 1.0 - sqrt(prod2);
        if (!(d2 < u * u * c->d2max && d2 < KP2_CIERRE * (u * u) * (u * u))) continue;
        if ((gasto += q) > 2 * qmax) return false;     /* cada disco que no cierra cuesta q */
        double ec = 0.0;   /* error acumulado en el ciclo */
        for (int i = 0; i < q; i++) {
            m[i] = sqrt(px[i] * px[i] + py[i] * py[i]) * KP2_HOLGURA;
            ec = ec * dk * m[i] + e2;
        }
        double d = sqrt(d2) * KP2_HOLGURA, r0 = 2.0 * (d + ec) / u, r = r0;
        bool ok = true;
        for (int i = 0; ok && i < q; i++) {
            double b = (m[i] + r) * KP2_HOLGURA;
            ok = b * b < p->rad;
            R[i] = r;
            r = (p->kap * r * (2.0 * m[i] + r) + e2) * KP2_HOLGURA;
        }
        ok = ok && (r + d) * KP2_HOLGURA <= r0;
        bool cierra = ok;
        for (int i = 0; ok && i < q; i++)
            ok = !(p->trap && !kp2_nunca(p, px[i], py[i], R[i])) && !(c->sig && !kp2_nunca(c->sig, px[i], py[i], R[i]));
        /* Con los múltiplos de q los discos miden lo mismo: si la trampa no se decide aquí, tampoco con ellos. */
        if (cierra && !ok) return false;
        if (!ok) continue;
        *x = px[quedan % (uint64_t)q];
        *y = py[quedan % (uint64_t)q];
        return true;
    }
    return false;
}
