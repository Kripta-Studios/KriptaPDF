/* SPDX-License-Identifier: AGPL-3.0-only */
/* KP_ANILLO (Kripta Studios, 2026-12-23). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). Solo lo incluye
 * src/kripta_ps_lotes_enteros.inc, tras KP_CANON.
 *
 * Tramos de una función tipo 4 que caben en carriles de 16 bits aunque sus valores no quepan. Se mira el SSA de E1 (nodos e
 * intervalos), no el programa: un tramo es una tira de nodos seguidos, de cualquier forma y con cualquier número de valores
 * vivos (hasta KZ_REGS), hechos con add, sub, mul, neg, and, or, xor, not, bitshift, y mod e idiv por potencias de dos.
 *
 * Por qué es exacto. v -> v mod 2^16 es un homomorfismo de anillos Z -> Z/2^16Z, y también conmuta con las operaciones de bits
 * en complemento a dos: los 16 bits bajos de add, sub, mul, neg, and, or, xor, not, a*2^s y a mod 2^j (a >= 0) dependen solo
 * de los 16 bits bajos de los operandos. Así, si cada carril guarda los 16 bits bajos del entero que calcula el intérprete, la
 * igualdad se conserva operación a operación, aunque el entero llegue a 2^53. Hace falta:
 *  - que el valor del intérprete sea ese entero sin redondeo: doubles enteros de menos de 2^53 (intervalos de e1_range); en
 *    and, or, xor, not y bitshift, además, que la conversión a int32 esté definida (e1_range ya lo exige). Un producto de más
 *    de 32 bits es un real para el intérprete, pero con el mismo valor, así que no estorba;
 *  - en a >> s y a idiv 2^s, que a entero quepa en 16 bits sin signo (los bits altos bajan);
 *  - que lo que se lee fuera del tramo quepa en 16 bits (con o sin signo, según su intervalo): se extiende al salir.
 * Lo que no lo cumple corta el tramo, y va por el resto de E1; los demás tramos siguen igual.
 *
 * Bits que hacen falta. De atrás adelante, cada nodo recibe cuántos bits bajos suyos leen sus lectores (KZ_BITS). Una máscara
 * que no quita ninguno de esos bits sobra: en una red de rondas con módulo 2^12 solo quedan las de la salida.
 *
 * Código. Cada instrucción es t = m(a) + k, con m(a) = a, a*b, a*kb o a >> kb; después t combinado con otro registro c
 * (suma, resta, xor, and, or) y, si hace falta, (t & pm) ^ px, que es cualquier and/or/xor/not con constantes. Todo en C con
 * uint16_t: el mismo resultado en cualquier máquina. */

#define KZ_REGS 32          /* registros de 16 bits por tramo */
#define KZ_PUERTOS 8        /* entradas y salidas de un tramo, como mucho */
#if defined(__APPLE__)
#define KZ_G 384            /* puntos por bloque como mucho */
#define KZ_JUNTA false      /* las cadenas simples, de tres en tres instrucciones (kz_de_tres) */
#else
#define KZ_G 1024           /* más: aquí pesa el salto mal predicho de cada instrucción */
#define KZ_JUNTA true
#endif
#define KZ_L1 12288         /* carriles de todos los registros de un bloque, para que quepan en la caché de datos */
#define KZ_MIN 16           /* nodos de un tramo como mínimo, y KZ_POR_PUERTO más por cada entrada y salida */
#define KZ_POR_PUERTO 4

enum { KZ_COPIA = 0, KZ_POR, KZ_POR_K, KZ_BAJA };                                  /* m(a) */
enum { KZ_NADA = 0, KZ_SUMA, KZ_MENOS, KZ_RESTA, KZ_XOR, KZ_AND, KZ_OR };          /* t; c + t; c - t; t - c; bits */

typedef struct kz_ins { uint8_t m, j, post, d, a, b, c, libre; uint16_t k, kb, pm, px; } kz_ins;

/* Salida: los bits de abajo que dice masc, o los 16 con signo. */
typedef struct kz_puerto { int32_t nodo, v; uint16_t masc; uint8_t reg, signo, ultima; } kz_puerto;

typedef struct kz_tramo {
    kz_ins *code;
    int32_t n0, n1;         /* nodos */
    int ne, ns, n, nreg;
    uint8_t cadena, ex, ey;     /* kz_cadena, y las entradas que son la x y la y de la primera ronda */
    kz_puerto e[KZ_PUERTOS], s[KZ_PUERTOS];
} kz_tramo;

typedef struct kz_lista { kz_tramo *t; int n, cap; } kz_lista;

static void kz_suelta(kz_tramo *t, int n) {
    for (int i = 0; i < n; i++) free(t[i].code);
    free(t);
}
static void kz_libera(kz_lista *Z) {
    kz_suelta(Z->t, Z->n);
    memset(Z, 0, sizeof(*Z));
}

/* ---- qué nodos caben ---- */

static bool kz_entero(const e1_rng *r) {
    const double tope = 9007199254740992.0;     /* 2^53 */
    return r->integ && !r->nan && r->lo > -tope && r->hi < tope;
}
static bool kz_sin_signo(const e1_rng *r) { return r->integ && !r->nan && r->lo >= 0.0 && r->hi <= 65535.0; }
static bool kz_sale(const e1_rng *r) { return !r->mz && (kz_sin_signo(r) || (kz_entero(r) && r->lo >= -32768.0 && r->hi <= 32767.0)); }

/* s si |v| = 2^s, con v entero; -1 si no. */
static int kz_log2(double v) {
    v = fabs(v);
    if (!(v >= 1.0 && v < 9007199254740992.0) || trunc(v) != v) return -1;
    const uint64_t u = (uint64_t)v;
    return (u & (u - 1)) ? -1 : __builtin_ctzll(u);
}

/* Desplazamiento constante de bitshift; false si no es una constante entera pequeña. */
static bool kz_desplaza(const e1_node *k, int *s) {
    if (k->kind != E1N_K || !(fabs(k->c) < 32.0) || trunc(k->c) != k->c) return false;
    *s = (int)k->c;
    return true;
}

static bool kz_cabe(const e1_build *B, const e1_rng *R, int i) {
    const e1_node *x = &B->nd[i];
    if (x->kind != E1N_OP || x->bl || x->op == E1_SEL) return false;
    const e1_rng *a = &R[x->a], *b = x->b >= 0 ? &R[x->b] : a;
    if (!kz_entero(&R[i]) || !kz_entero(a) || !kz_entero(b)) return false;
    int s;
    switch (x->op) {
        case PS_OP_ADD: case PS_OP_SUB: case PS_OP_MUL: case PS_OP_NEG:
        case PS_OP_AND: case PS_OP_OR: case PS_OP_XOR: case PS_OP_NOT:
        case PS_OP_CVI: case PS_OP_FLOOR: case PS_OP_CEILING: case PS_OP_TRUNCATE: case PS_OP_ROUND:
            return true;
        case PS_OP_MOD: return a->lo >= 0.0 && B->nd[x->b].kind == E1N_K && kz_log2(B->nd[x->b].c) >= 0;
        case PS_OP_IDIV: return kz_sin_signo(a) && B->nd[x->b].kind == E1N_K && B->nd[x->b].c >= 1.0 && kz_log2(B->nd[x->b].c) >= 0;
        case PS_OP_BITSHIFT: return kz_desplaza(&B->nd[x->b], &s) && (s >= 0 || kz_sin_signo(a));
        default: return false;
    }
}

/* ---- de nodos a instrucciones ---- */

/* Cada nodo del tramo: bits que hacen falta, lecturas y su instrucción, que se emite cuando alguien la lee entera. Los
 * registros (a, b, c, reg) son virtuales: 0 a ne - 1, las entradas. */
typedef struct kz_nodo {
    int32_t igual;          /* nodo con el mismo valor en los bits que hacen falta, o -1 */
    int32_t a, b, c, reg;   /* reg: -1 sin emitir */
    uint16_t k, kb, pm, px;
    uint8_t m, j, post, bits;
    uint8_t usos;           /* 0, 1 o 2 (más de uno) */
} kz_nodo;

typedef struct kz_virt { uint8_t m, j, post; int32_t a, b, c; uint16_t k, kb, pm, px; } kz_virt;

typedef struct kz_obra {
    const e1_build *B;
    kz_tramo *t;
    kz_nodo *x;             /* x[i - n0] */
    kz_virt *v;             /* instrucción i: define el virtual KZ_PUERTOS + i */
    int nv;
    bool mal;
} kz_obra;

static uint16_t kz_k(const e1_node *k) { return (uint16_t)(int64_t)k->c; }
static uint32_t kz_mascara(int bits) { return (1u << bits) - 1u; }

static void kz_lee(kz_obra *O, int i, int bits, int usos) {
    if (i < O->t->n0 || O->B->nd[i].kind != E1N_OP) return;
    kz_nodo *x = &O->x[i - O->t->n0];
    if (bits > x->bits) x->bits = (uint8_t)bits;
    x->usos = (uint8_t)(x->usos + usos > 2 ? 2 : x->usos + usos);
}

/* De atrás adelante: bits que hacen falta de cada operando y nodos que dan lo mismo que su operando. */
static void kz_bits(kz_obra *O, int i) {
    const e1_node *n = &O->B->nd[i];
    kz_nodo *x = &O->x[i - O->t->n0];
    const int d = x->bits;
    x->igual = -1;
    x->reg = -1;
    if (d == 0) return;
    const e1_node *kb = (n->b >= 0 && O->B->nd[n->b].kind == E1N_K) ? &O->B->nd[n->b] : NULL;
    const e1_node *ka = (n->b >= 0 && O->B->nd[n->a].kind == E1N_K) ? &O->B->nd[n->a] : NULL;
    const e1_node *k = kb ? kb : ka;
    const int otro = kb ? n->a : n->b;
    const uint32_t md = kz_mascara(d), kv = k ? kz_k(k) & md : 0;
    int s = 0, da = d;
    switch (n->op) {
        case PS_OP_CVI: case PS_OP_FLOOR: case PS_OP_CEILING: case PS_OP_TRUNCATE: case PS_OP_ROUND: x->igual = n->a; break;
        case PS_OP_ADD: case PS_OP_XOR: case PS_OP_OR: if (k && kv == 0) x->igual = otro; break;
        case PS_OP_SUB: if (kb && kv == 0) x->igual = n->a; break;
        case PS_OP_MUL: if (k && kv == (1u & md)) x->igual = otro; break;
        case PS_OP_AND:
            if (!k) break;
            if (kv == md) x->igual = otro;
            else da = kv ? 32 - __builtin_clz(kv) : 0;
            break;
        case PS_OP_MOD:
            s = kz_log2(kb->c);
            if (s >= d) x->igual = n->a; else da = s;
            break;
        case PS_OP_IDIV: s = kz_log2(kb->c); da = d + s < 16 ? d + s : 16; if (s == 0) x->igual = n->a; break;
        case PS_OP_BITSHIFT:
            (void)kz_desplaza(kb, &s);
            if (s == 0) x->igual = n->a;
            da = s >= 0 ? (d > s ? d - s : 0) : (d - s < 16 ? d - s : 16);
            break;
        default: break;
    }
    if (x->igual >= 0) { kz_lee(O, x->igual, d, x->usos); return; }
    kz_lee(O, n->a, da, 1);
    if (n->b >= 0) kz_lee(O, n->b, da, 1);
}

static int kz_real(const kz_obra *O, int i) {
    while (i >= O->t->n0 && O->B->nd[i].kind == E1N_OP && O->x[i - O->t->n0].igual >= 0) i = O->x[i - O->t->n0].igual;
    return i;
}

/* Registro virtual del nodo i (ya sin iguales), que no es constante. */
static int kz_valor(kz_obra *O, int i) {
    kz_tramo *t = O->t;
    if (i < t->n0) {
        for (int e = 0; e < t->ne; e++) if (t->e[e].nodo == i) return e;
        if (t->ne == KZ_PUERTOS) { O->mal = true; return 0; }
        t->e[t->ne].nodo = i;
        return t->ne++;
    }
    kz_nodo *x = &O->x[i - t->n0];
    if (x->bits == 0) return 0;     /* cualquier valor vale: la entrada 0 */
    if (x->reg < 0) {
        O->v[O->nv] = (kz_virt){x->m, x->j, x->post, x->a, x->b, x->c, x->k, x->kb, x->pm, x->px};
        x->reg = KZ_PUERTOS + O->nv++;
    }
    return x->reg;
}

/* La instrucción del nodo i si solo la lee quien pregunta y aún se puede ampliar: nivel 0, m(a) + k; 1, sumas y restas con c (k
 * sigue siendo un sumando); 2, todo. */
static const kz_nodo *kz_plegable(const kz_obra *O, int i, int nivel) {
    if (i < O->t->n0) return NULL;
    const kz_nodo *x = &O->x[i - O->t->n0];
    if (!x->bits || x->usos != 1 || x->reg >= 0) return NULL;
    return (nivel >= 2 || (!x->post && x->j <= (nivel ? KZ_RESTA : KZ_NADA))) ? x : NULL;
}

/* t = m(a) + k del nodo x pasa a ser la de y, que conserva sus bits, usos y registro. */
static void kz_copia(kz_nodo *y, const kz_nodo *x) {
    y->a = x->a; y->b = x->b; y->c = x->c; y->m = x->m; y->j = x->j; y->post = x->post;
    y->k = x->k; y->kb = x->kb; y->pm = x->pm; y->px = x->px;
}
static void kz_simple(kz_obra *O, kz_nodo *y, int i, int m, uint16_t kb) {
    y->m = (uint8_t)m; y->kb = kb; y->k = 0; y->j = KZ_NADA; y->post = 0; y->b = y->c = -1; y->pm = 0xFFFF; y->px = 0;
    y->a = kz_valor(O, i);
}
static void kz_toma(kz_obra *O, kz_nodo *y, int i, int nivel) {
    const kz_nodo *x = kz_plegable(O, i, nivel);
    if (x) kz_copia(y, x); else kz_simple(O, y, i, KZ_COPIA, 0);
}

/* y = i * f (mod 2^16). */
static void kz_escala(kz_obra *O, kz_nodo *y, int i, uint16_t f) {
    const kz_nodo *x = kz_plegable(O, i, 0);
    if (!x || (x->m != KZ_COPIA && x->m != KZ_POR_K)) { kz_simple(O, y, i, KZ_POR_K, f); return; }
    kz_copia(y, x);
    y->kb = (uint16_t)((y->m == KZ_COPIA ? 1u : y->kb) * (uint32_t)f);
    y->k = (uint16_t)((uint32_t)y->k * f);
    y->m = KZ_POR_K;
}

/* y = (i & pm) ^ px. */
static void kz_mascaras(kz_obra *O, kz_nodo *y, int i, uint16_t pm, uint16_t px) {
    kz_toma(O, y, i, 2);
    y->px = (uint16_t)((y->px & pm) ^ px);
    y->pm = y->pm & pm;
    y->post = 1;
}

/* y = a j b, con j simétrica (suma, xor, and, or) y a y b sin constantes. */
static void kz_junta(kz_obra *O, kz_nodo *y, int a, int b, int j) {
    const kz_nodo *pa = kz_plegable(O, a, 0), *pb = kz_plegable(O, b, 0);
    if (!pa || (pb && pa->m == KZ_COPIA)) {
        const int s = a; a = b; b = s;
        const kz_nodo *p = pa; pa = pb; pb = p;
    }
    if (pa && pb && j == KZ_SUMA && pb->m == KZ_COPIA) {      /* (m(a) + k) + (c + k') */
        const uint16_t k = pb->k;
        const int32_t c = pb->a;
        kz_copia(y, pa);
        y->k = (uint16_t)(y->k + k);
        y->c = c;
    } else {
        const int c = kz_valor(O, b);
        kz_toma(O, y, a, 0);
        y->c = c;
    }
    y->j = (uint8_t)j;
}

/* De delante atrás: la instrucción del nodo i, con la de un operando dentro si nadie más la lee. */
static void kz_nodo_ins(kz_obra *O, int i) {
    const e1_build *B = O->B;
    const e1_node *n = &B->nd[i];
    kz_nodo *y = &O->x[i - O->t->n0];
    if (y->bits == 0 || y->igual >= 0) return;
    const int a = kz_real(O, n->a), b = n->b >= 0 ? kz_real(O, n->b) : -1;
    const bool ka = B->nd[a].kind == E1N_K, kb = b >= 0 && B->nd[b].kind == E1N_K;
    const int v = ka ? b : a;                       /* el operando que no es constante */
    const uint16_t k = (ka || kb) ? kz_k(&B->nd[ka ? a : b]) : 0;
    int s = 0;
    switch (n->op) {
        case PS_OP_ADD:
            if (ka || kb) { kz_toma(O, y, v, 1); y->k = (uint16_t)(y->j == KZ_MENOS ? y->k - k : y->k + k); }
            else if (a == b) kz_escala(O, y, a, 2);
            else kz_junta(O, y, a, b, KZ_SUMA);
            break;
        case PS_OP_SUB:
            if (kb) { kz_toma(O, y, a, 1); y->k = (uint16_t)(y->j == KZ_MENOS ? y->k + k : y->k - k); }
            else if (ka) { kz_escala(O, y, b, 0xFFFF); y->k = (uint16_t)(y->k + k); }
            else {
                const kz_nodo *pa = kz_plegable(O, a, 0), *pb = kz_plegable(O, b, 0);
                const bool resta = pa && !pb;
                const int c = kz_valor(O, resta ? b : a);
                kz_toma(O, y, resta ? a : b, 0);
                y->c = c;
                y->j = resta ? KZ_RESTA : KZ_MENOS;
            }
            break;
        case PS_OP_NEG: kz_escala(O, y, a, 0xFFFF); break;
        case PS_OP_MUL:
            if (ka || kb) { kz_escala(O, y, v, k); break; }
            kz_simple(O, y, a, KZ_POR, 0);
            y->b = kz_valor(O, b);
            break;
        case PS_OP_XOR: if (ka || kb) kz_mascaras(O, y, v, 0xFFFF, k); else kz_junta(O, y, a, b, KZ_XOR); break;
        case PS_OP_AND: if (ka || kb) kz_mascaras(O, y, v, k, 0); else kz_junta(O, y, a, b, KZ_AND); break;
        case PS_OP_OR: if (ka || kb) kz_mascaras(O, y, v, (uint16_t)~k, k); else kz_junta(O, y, a, b, KZ_OR); break;
        case PS_OP_NOT: kz_mascaras(O, y, a, 0xFFFF, 0xFFFF); break;
        case PS_OP_MOD: kz_mascaras(O, y, a, (uint16_t)kz_mascara(kz_log2(B->nd[b].c)), 0); break;     /* s < bits <= 16 */
        case PS_OP_IDIV: case PS_OP_BITSHIFT:
            if (n->op == PS_OP_IDIV) s = -kz_log2(B->nd[b].c); else (void)kz_desplaza(&B->nd[b], &s);
            if (s >= 0) kz_escala(O, y, a, s < 16 ? (uint16_t)(1u << s) : 0);
            else if (s > -16) kz_simple(O, y, a, KZ_BAJA, (uint16_t)-s);
            else kz_simple(O, y, a, KZ_POR_K, 0);
            break;
        default: O->mal = true; break;
    }
}

/* Registros de verdad, en orden; el destino nunca es un operando. false: no caben. */
static bool kz_registros(kz_obra *O) {
    kz_tramo *t = O->t;
    const int nv = KZ_PUERTOS + O->nv;
    int32_t *ult = (int32_t *)malloc((size_t)nv * sizeof(int32_t));
    uint8_t *reg = (uint8_t *)malloc((size_t)nv), libre[KZ_REGS];
    t->code = (kz_ins *)calloc((size_t)O->nv + 1, sizeof(kz_ins));
    bool ok = ult && reg && t->code;
    int nl = 0;
    for (int v = 0; ok && v < nv; v++) ult[v] = -1;
    for (int i = 0; ok && i < O->nv; i++) {
        const kz_virt *q = &O->v[i];
        ult[q->a] = i;
        if (q->b >= 0) ult[q->b] = i;
        if (q->c >= 0) ult[q->c] = i;
    }
    for (int s = 0; ok && s < t->ns; s++) ult[t->s[s].v] = INT32_MAX;
    for (int e = 0; ok && e < t->ne; e++) t->e[e].reg = reg[e] = (uint8_t)t->nreg++;
    for (int i = 0; ok && i < O->nv; i++) {
        const kz_virt *q = &O->v[i];
        const int d = KZ_PUERTOS + i;
        if (nl) reg[d] = libre[--nl];
        else if (t->nreg < KZ_REGS) reg[d] = (uint8_t)t->nreg++;
        else { ok = false; break; }
        t->code[i] = (kz_ins){q->m, q->j, q->post, reg[d], reg[q->a], q->b >= 0 ? reg[q->b] : reg[q->a], q->c >= 0 ? reg[q->c] : reg[q->a],
                              0, q->k, q->kb, q->pm, q->px};
        if (ult[q->a] == i) libre[nl++] = reg[q->a];
        if (q->b >= 0 && q->b != q->a && ult[q->b] == i) libre[nl++] = reg[q->b];
        if (q->c >= 0 && q->c != q->a && q->c != q->b && ult[q->c] == i) libre[nl++] = reg[q->c];
        if (ult[d] < 0) libre[nl++] = reg[d];
    }
    for (int s = 0; ok && s < t->ns; s++) t->s[s].reg = reg[t->s[s].v];
    t->n = O->nv;
    free(ult);
    free(reg);
    return ok;
}

/* Un tramo es una cadena si su instrucción i es (x, y) -> (y, z) con y = la i - 1, x = la i - 2 y z = (x + t o x ^ t, & pm, ^ px),
 * t = a2*y^2 + a1*y + k, y solo se leen fuera las dos últimas. Simple: a2 = 1 y a1 = 0, o a2 = 0, y sin máscaras. Así puede
 * ir en la GPU, con el estado en dos registros. */
enum { KZ_CADENA_NO = 0, KZ_CADENA_SIMPLE, KZ_CADENA_GENERAL };
typedef struct kz_ronda { uint16_t k, a1, a2, x, pm, px; } kz_ronda;       /* x: xor en vez de suma */
static kz_ronda kz_ronda_de(const kz_ins *q) {
    const uint16_t f = q->j == KZ_MENOS ? 0xFFFF : 1;       /* c - t = c + (-t) */
    const uint16_t a1 = q->m == KZ_COPIA ? 1 : q->m == KZ_POR_K ? q->kb : 0, a2 = q->m == KZ_POR;
    return (kz_ronda){(uint16_t)((uint32_t)f * q->k), (uint16_t)((uint32_t)f * a1), (uint16_t)((uint32_t)f * a2), q->j == KZ_XOR,
                      q->post ? q->pm : 0xFFFF, q->post ? q->px : 0};
}
static void kz_cadena(const kz_obra *O) {
    kz_tramo *t = O->t;
    if (O->nv < 2) return;
    int x = O->v[0].c, y = O->v[0].a, tipo = KZ_CADENA_SIMPLE;
    if (x < 0 || x >= KZ_PUERTOS || y >= KZ_PUERTOS) return;
    t->ex = (uint8_t)x;
    t->ey = (uint8_t)y;
    for (int i = 0; i < O->nv; i++) {
        const kz_virt *q = &O->v[i];
        if (q->a != y || q->c != x || q->m == KZ_BAJA || (q->m == KZ_POR && q->b != y)) return;
        if (q->j != KZ_SUMA && q->j != KZ_XOR && q->j != KZ_MENOS) return;
        if (q->j == KZ_MENOS || q->post) tipo = KZ_CADENA_GENERAL;
        x = y;
        y = KZ_PUERTOS + i;
    }
    for (int s = 0; s < t->ns; s++) {
        t->s[s].ultima = t->s[s].v == y;
        if (t->s[s].v != y && t->s[s].v != x) return;
    }
    t->cadena = (uint8_t)tipo;
}

/* El tramo [t->n0, t->n1): sus instrucciones. lector[i]: el último nodo que lee i. */
static bool kz_compila(kz_tramo *t, const e1_build *B, const e1_rng *R, const uint8_t *live, const int32_t *lector) {
    const size_t n = (size_t)(t->n1 - t->n0);
    kz_obra O = {.B = B, .t = t, .x = (kz_nodo *)calloc(n, sizeof(kz_nodo)), .v = (kz_virt *)malloc(n * sizeof(kz_virt))};
    bool ok = O.x && O.v;
#define KZ_NODOS_DE(i) if (!live[i] || B->nd[i].kind != E1N_OP) continue
    for (int i = t->n1 - 1; ok && i >= t->n0; i--) {
        KZ_NODOS_DE(i);
        if (lector[i] >= t->n1) {
            if (t->ns == KZ_PUERTOS) { ok = false; break; }
            kz_puerto *s = &t->s[t->ns++];
            const bool signo = R[i].lo < 0.0;
            const int hi = (int)R[i].hi, bits = signo ? 16 : hi ? 32 - __builtin_clz((unsigned)hi) : 1;
            *s = (kz_puerto){i, -1, (uint16_t)kz_mascara(bits), 0, signo, 0};
            kz_lee(&O, i, bits, 2);
        }
        kz_bits(&O, i);
    }
    for (int i = t->n0; ok && !O.mal && i < t->n1; i++) { KZ_NODOS_DE(i); kz_nodo_ins(&O, i); }
#undef KZ_NODOS_DE
    for (int s = 0; ok && !O.mal && s < t->ns; s++) t->s[s].v = kz_valor(&O, kz_real(&O, t->s[s].nodo));
    ok = ok && !O.mal && t->ne > 0 && kz_registros(&O);
    if (ok) kz_cadena(&O);
    free(O.x);
    free(O.v);
    return ok;
}

/* Añade a Z los tramos del programa que compensan. */
static void kz_busca(kz_lista *Z, const e1_build *B, const e1_rng *R, const uint8_t *live, const int *out_node, int n_out) {
    const int N = B->n;
    if (N < KZ_MIN) return;
    int32_t *lector = (int32_t *)malloc((size_t)N * sizeof(int32_t));
    uint8_t *corte = (uint8_t *)calloc((size_t)N + 1, 1);       /* 1: empieza o acaba una región de if/ifelse */
    if (!lector || !corte) goto fin;
    for (int i = 0; i < N; i++) {
        const e1_node *x = &B->nd[i];
        lector[i] = -1;
        if (!live[i] || x->kind != E1N_OP) continue;
        lector[x->a] = i;
        if (x->b >= 0) lector[x->b] = i;
        if (x->op == E1_SEL) lector[x->s] = i;
    }
    for (int r = 0; r < B->nrg; r++) {
        const e1_region *g = &B->rg[r];
        corte[g->n0] = corte[g->n1] = 1;
        if (lector[g->cond] < g->n0) lector[g->cond] = g->n0;      /* la condición se lee al abrir la región */
    }
    for (int o = 0; o < n_out; o++) if (out_node[o] >= 0) lector[out_node[o]] = INT32_MAX;
    int64_t repasados = 0;
    for (int n0 = 0; n0 < N;) {
        /* tramo desde n0: crece mientras los nodos quepan y lo que lea de fuera sea int32; vale hasta donde ningún valor de más
         * de 16 bits se lee después (bien) */
        int i = n0, bien = n0, nodos = 0, nbien = 0, ancho = -1, lejos = -1;
        for (; i < N && !(corte[i] && i > n0); i++) {
            const e1_node *x = &B->nd[i];
            if (!live[i] || x->kind == E1N_K) continue;
            if (!kz_cabe(B, R, i)) break;
            if (x->a < n0 && B->nd[x->a].kind != E1N_K && !e1_isi32(&R[x->a])) break;
            if (x->b >= 0 && x->b < n0 && B->nd[x->b].kind != E1N_K && !e1_isi32(&R[x->b])) break;
            nodos++;
            if (!kz_sale(&R[i]) && lector[i] > lejos) { lejos = lector[i]; ancho = i; }
            if (lejos <= i) { bien = i + 1; nbien = nodos; }
        }
        const int sigue = i > n0 ? i : n0 + 1;
        if (nbien < KZ_MIN) {
            /* un valor ancho que se lee lejos: otra vez desde el siguiente, sin repasar en total más de 4 programas */
            if (nodos >= KZ_MIN && ancho >= n0 && (repasados += i - n0) < 4 * (int64_t)N) n0 = ancho + 1;
            else n0 = sigue;
            continue;
        }
        kz_tramo t = {.n0 = n0, .n1 = bien};
        if (kz_compila(&t, B, R, live, lector) && nbien >= KZ_MIN + KZ_POR_PUERTO * (t.ne + t.ns)) {
            if (Z->n == Z->cap) {
                const int nc = Z->cap ? 2 * Z->cap : 8;
                kz_tramo *p = (kz_tramo *)realloc(Z->t, (size_t)nc * sizeof(kz_tramo));
                if (!p) { free(t.code); break; }
                Z->t = p;
                Z->cap = nc;
            }
            Z->t[Z->n++] = t;
        } else {
            free(t.code);
        }
        n0 = sigue;
    }
fin:
    free(lector);
    free(corte);
}

/* ---- ejecución ---- */

#define KZ_BUCLE(M, J, P) \
    for (int j = 0; j < n; j += 32) for (int l = j; l < j + 32; l++) { \
        const uint32_t a_ = a[l], c_ = c[l]; \
        uint32_t t_ = ((M) == KZ_POR ? a_ * b[l] : (M) == KZ_POR_K ? a_ * kb : (M) == KZ_BAJA ? a_ >> kb : a_) + k; \
        t_ = (J) == KZ_SUMA ? c_ + t_ : (J) == KZ_MENOS ? c_ - t_ : (J) == KZ_RESTA ? t_ - c_ : (J) == KZ_XOR ? c_ ^ t_ : \
             (J) == KZ_AND ? c_ & t_ : (J) == KZ_OR ? c_ | t_ : t_; \
        d[l] = (uint16_t)((P) ? (t_ & pm) ^ px : t_); \
    } \
    break;
#define KZ_CASO(M, J) \
    case (M) | ((J) << 2): KZ_BUCLE(M, J, 0) \
    case (M) | ((J) << 2) | 32: KZ_BUCLE(M, J, 1)
#define KZ_CASOS(J) KZ_CASO(KZ_COPIA, J) KZ_CASO(KZ_POR, J) KZ_CASO(KZ_POR_K, J) KZ_CASO(KZ_BAJA, J)
/* n: múltiplo de 32. */
static inline __attribute__((always_inline)) void kz_codigo(uint16_t (*r)[KZ_G], int n, const kz_ins *q, const kz_ins *fin) {
    for (; q < fin; q++) {
        const uint16_t *restrict a = r[q->a], *restrict b = r[q->b], *restrict c = r[q->c];
        uint16_t *restrict d = r[q->d];
        const uint16_t k = q->k, kb = q->kb, pm = q->pm, px = q->px;
        switch (q->m | (q->j << 2) | (q->post << 5)) {
            KZ_CASOS(KZ_NADA) KZ_CASOS(KZ_SUMA) KZ_CASOS(KZ_MENOS) KZ_CASOS(KZ_RESTA) KZ_CASOS(KZ_XOR) KZ_CASOS(KZ_AND) KZ_CASOS(KZ_OR)
            default: break;
        }
    }
}
#undef KZ_CASOS
#undef KZ_CASO
#undef KZ_BUCLE

/* Las instrucciones de una KZ_CADENA_SIMPLE, de tres en tres en la misma pasada: (x, y) -> (z2, z3). z1 no llega a la memoria,
 * porque ya no lo lee nadie, y hay un salto difícil de predecir cada tres instrucciones y no en cada una. Tipo de una
 * instrucción: 1 si multiplica por kb y no por y, más 2 si combina con xor. Las que sobran, en kz_codigo. */
#define KZ_Z(T, x, y, i) ((T) & 2 ? (x) ^ ((y) * ((T) & 1 ? f##i : (y)) + k##i) : (x) + (y) * ((T) & 1 ? f##i : (y)) + k##i)
#define KZ_TRES(A, B, C) \
    case (A) | ((B) << 2) | ((C) << 4): \
        E1_SIN_CRUCES \
        for (int l = 0; l < n; l++) { \
            const uint32_t x = a[l], y = b[l], z1 = KZ_Z(A, x, y, 1), z2 = KZ_Z(B, y, z1, 2), z3 = KZ_Z(C, z1, z2, 3); \
            c[l] = (uint16_t)z2; d[l] = (uint16_t)z3; \
        } \
        break;
#define KZ_TRES_4(B, C) KZ_TRES(0, B, C) KZ_TRES(1, B, C) KZ_TRES(2, B, C) KZ_TRES(3, B, C)
#define KZ_TRES_16(C) KZ_TRES_4(0, C) KZ_TRES_4(1, C) KZ_TRES_4(2, C) KZ_TRES_4(3, C)
static inline int kz_tipo(const kz_ins *q) { return (q->m == KZ_POR_K) | (q->j == KZ_XOR) << 1; }
static inline __attribute__((always_inline)) const kz_ins *kz_de_tres(uint16_t (*r)[KZ_G], int n, const kz_ins *q, const kz_ins *fin) {
    n &= ~31;
    for (; fin - q >= 3; q += 3) {
        /* c y d pueden ser a y b, pero enteros: ningún punto lee lo que escribe otro */
        const uint16_t *a = r[q[0].c], *b = r[q[0].a];
        uint16_t *c = r[q[1].d], *d = r[q[2].d];
        const uint32_t k1 = q[0].k, k2 = q[1].k, k3 = q[2].k, f1 = q[0].kb, f2 = q[1].kb, f3 = q[2].kb;
        switch (kz_tipo(q) | kz_tipo(q + 1) << 2 | kz_tipo(q + 2) << 4) { KZ_TRES_16(0) KZ_TRES_16(1) KZ_TRES_16(2) KZ_TRES_16(3) }
    }
    return q;
}
#undef KZ_TRES_16
#undef KZ_TRES_4
#undef KZ_TRES
#undef KZ_Z

/* simple: las instrucciones son una KZ_CADENA_SIMPLE. */
typedef void (*kz_nucleo)(uint16_t (*)[KZ_G], int, const kz_ins *, const kz_ins *, bool);
#define KZ_NUCLEO(NOMBRE) \
static void NOMBRE(uint16_t (*r)[KZ_G], int n, const kz_ins *q, const kz_ins *fin, bool simple) { \
    if (KZ_JUNTA && simple) q = kz_de_tres(r, n, q, fin); \
    kz_codigo(r, n, q, fin); \
}
KZ_NUCLEO(kz_bloque)

/* El núcleo de esta CPU: el mismo código compilado para AVX2 y AVX-512BW, donde están los demás de x86 (KZ_TODOS_X86); si no,
 * kz_bloque. kz_ancho: 0, o los bits de registro que se quieren (para probar cada núcleo). */
static kz_nucleo kz_elige(void);
#define KZ_X86(N, OBJETIVO) \
__attribute__((target(OBJETIVO))) \
KZ_NUCLEO(kz_bloque##N)
#define KZ_TODOS_X86 \
    KZ_X86(256, "avx2") \
    KZ_X86(512, "avx512bw") \
    static int kz_ancho; \
    static kz_nucleo kz_elige(void) { \
        if (kz_ancho ? kz_ancho == 512 : __builtin_cpu_supports("avx512bw")) return kz_bloque512; \
        if (kz_ancho ? kz_ancho == 256 : __builtin_cpu_supports("avx2")) return kz_bloque256; \
        return kz_bloque; \
    }

/* n puntos: lee e[] de los registros int32 I (L puntos por registro) y escribe s[]. Relleno: el primer punto del bloque. */
static void kz_run(const kz_tramo *t, int32_t *I, int L, int n) {
    _Alignas(64) uint16_t r[KZ_REGS][KZ_G];
    const kz_nucleo bloque = kz_elige();
    const int G = KZ_G * t->nreg <= KZ_L1 ? KZ_G : KZ_L1 / t->nreg & ~31;
    for (int i0 = 0; i0 < n; i0 += G) {
        const int cnt = (n - i0 < G) ? n - i0 : G, lleno = (cnt + 31) & ~31;
        for (int e = 0; e < t->ne; e++) {
            const int32_t *v = I + (size_t)t->e[e].v * L + i0;
            uint16_t *x = r[t->e[e].reg];
            for (int j = 0; j < cnt; j++) x[j] = (uint16_t)v[j];
            for (int j = cnt; j < lleno; j++) x[j] = x[0];
        }
        bloque(r, lleno, t->code, t->code + t->n, t->cadena == KZ_CADENA_SIMPLE);
        for (int s = 0; s < t->ns; s++) {
            int32_t *v = I + (size_t)t->s[s].v * L + i0;
            const uint16_t *x = r[t->s[s].reg], m = t->s[s].masc;
            if (t->s[s].signo) for (int j = 0; j < cnt; j++) v[j] = (int16_t)x[j];
            else for (int j = 0; j < cnt; j++) v[j] = x[j] & m;
        }
    }
}
