/* SPDX-License-Identifier: AGPL-3.0-only */
/* KP_CANON (Kripta Studios, 2026-12-22). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). Solo lo incluye
 * src/kripta_ps_lotes_enteros.inc, tras KP16M.
 *
 * Una cadena de pasos (x, y) -> (y, a2*y^2 + a1*y + b1*x + k) mod p, con p primo, se reescribe con una sola ronda por paso
 * cuadrático:  (v, u) -> (u, u^2 + d*v + k'),  más un cambio de coordenadas al entrar y otro al salir. Los pasos lineales no
 * cuestan nada. Mira los coeficientes de la cadena, no el programa.
 *
 * Por qué es exacta. Todo pasa en el cuerpo Z/pZ y cada igualdad es una identidad de polinomios.
 *  1. Una racha de pasos lineales es una aplicación afín (x, y) -> (A x + B y + E, C x + D y + F), con AD - BC != 0 porque
 *     cada paso tiene determinante -b1 != 0.
 *  2. Invariante antes de cada paso cuadrático: y = al*u, x = ga*v + la*u + mu, con al, ga != 0. El paso da
 *     N = a2 al^2 u^2 + (a1 al + b1 la) u + b1 ga v + (b1 mu + k), y la racha que lo sigue, x' = A al u + B N + E e
 *     y' = C al u + D N + F.
 *     - Si D != 0: y' = S*u', con S = D a2 al^2 != 0 y u' = u^2 + a*u + d*v + c, que es la ronda. Despejando N,
 *       x' = ((AD - BC)/D) al u + (B/D)(y' - F) + E: el invariante con v' = u.
 *     - Si D = 0: y' no depende de N. La ronda deja N = S*u', S = a2 al^2, y los dos valores se cambian: el nuevo u es
 *       u + F/(C al) (C != 0, porque AD - BC != 0) y el nuevo v es u'. Es un paso (0, 0, 1, c): un intercambio.
 *  3. Término a*u: 2 es una unidad, así que guardando cada valor menos z, con z = -a/2 de la ronda que lo eleva al cuadrado
 *     (0 si no lo eleva ninguna), queda u^2 + d*v + k' con los z dentro de k'.
 * Los valores intermedios de la cadena no los lee nadie (ver kp_cadena); los dos últimos salen de v y u por el invariante. */

#define KP_CANON_PAD 32     /* e1_ins.pad de una cadena canónica */

/* Entrada: v = A l + B r + E, u = C l + D r + F. Salida: r = al*u, l = ga*v + la*u + mu. Todo en [0, p). */
typedef struct kp_canon_mapa { uint32_t A, B, E, C, D, F, al, ga, la, mu; } kp_canon_mapa;

/* Ronda en carriles de 16 bits: d y su cociente -m, k centrado. tramo: rondas seguidas desde esta hasta el próximo intercambio
 * (0 si esta es un intercambio, u' = v + k). */
typedef struct kp_canon_ronda { int16_t k, d, m; int32_t tramo; } kp_canon_ronda;

static bool kp_primo(uint32_t p) {
    if (p < 2) return false;
    for (uint32_t q = 2; q * q <= p; q++) if (p % q == 0) return false;
    return true;
}

/* Afín del paso lineal u tras la de M. */
static void kp_canon_lineal(uint32_t M[6], const e1_paso *u, uint32_t p) {
    uint32_t N[3];
    for (int i = 0; i < 3; i++)
        N[i] = (uint32_t)(((uint64_t)u->b1 * M[i] + (uint64_t)u->a1 * M[3 + i] + (i == 2 ? u->k2 : 0)) % p);
    for (int i = 0; i < 3; i++) { M[i] = M[3 + i]; M[3 + i] = N[i]; }
}

/* Reescribe ps[0..np) en su sitio y devuelve cuántas rondas quedan; 0: no se puede o no compensa, y ps no cambia. */
static int kp_canon(e1_paso *ps, int np, kp_canon_mapa *Z) {
    const uint32_t p = np > 0 ? ps[0].D : 0;
    if (p < 3 || p > 32767 || !kp_primo(p)) return 0;
    int cuad = 0;
    for (int i = 0; i < np; i++) {
        const e1_paso *u = &ps[i];
        if (u->D != p || u->b1 == 0 || u->a2 >= p || u->a1 >= p || u->b1 >= p || u->k2 >= p) return 0;
        cuad += u->a2 != 0;
    }
    /* Una ronda canónica son unas 7 operaciones; en KP16M, 6 la cuadrática y 4 la lineal. */
    if (cuad == 0 || 4 * (int64_t)(np - cuad) <= cuad) return 0;
    uint16_t *inv = (uint16_t *)malloc(p * sizeof(uint16_t));
    e1_paso *o = (e1_paso *)malloc((size_t)np * sizeof(e1_paso));
    int no = 0;
    if (!inv || !o) goto fin;
    inv[0] = 0; inv[1] = 1;
    for (uint32_t i = 2; i < p; i++) inv[i] = (uint16_t)((uint64_t)(p - p / i) * inv[p % i] % p);
#define KP_M(a, b) ((uint32_t)((uint64_t)(a) * (b) % p))
    uint32_t M[6] = {1, 0, 0, 0, 1, 0}, al = 1, ga = 1, la = 0, mu = 0;
    int i = 0;
    while (ps[i].a2 == 0) kp_canon_lineal(M, &ps[i++], p);      /* cuad > 0: hay una cuadrática */
    *Z = (kp_canon_mapa){.A = M[0], .B = M[1], .E = M[2], .C = M[3], .D = M[4], .F = M[5]};
    while (i < np) {
        const e1_paso q = ps[i++];
        uint32_t T[6] = {1, 0, 0, 0, 1, 0};
        while (i < np && ps[i].a2 == 0) kp_canon_lineal(T, &ps[i++], p);
        const uint32_t A = T[0], B = T[1], E = T[2], C = T[3], D = T[4], F = T[5];
        const uint32_t c = D ? C : 0, d = D ? D : 1, f = D ? F : 0;
        const uint32_t S = KP_M(d, KP_M(q.a2, KP_M(al, al))), s = inv[S];
        const uint32_t a = KP_M(KP_M(d, KP_M(q.a1, al) + KP_M(q.b1, la)) + KP_M(c, al), s);
        const uint32_t k = KP_M(KP_M(d, KP_M(q.b1, mu) + q.k2) + f, s);
        if (no == np) { no = 0; goto fin; }
        o[no++] = (e1_paso){k, 1, a, KP_M(KP_M(d, KP_M(q.b1, ga)), s), p};
        if (D) {
            const uint32_t iD = inv[D], BD = KP_M(B, iD), det = (KP_M(A, D) + p - KP_M(B, C)) % p;
            ga = KP_M(KP_M(det, iD), al); la = KP_M(BD, S); mu = (E + p - KP_M(BD, F)) % p; al = S;
        } else {
            const uint32_t n = KP_M(C, al);
            if (no == np) { no = 0; goto fin; }
            o[no++] = (e1_paso){KP_M(F, inv[n]), 0, 0, 1, p};
            ga = KP_M(B, S); la = KP_M(A, al); mu = (E + p - KP_M(KP_M(A, inv[C]), F)) % p; al = n;
        }
    }
    if (no <= 0) goto fin;
    /* Origen: zu y zv, lo que se ha restado a u y a v. */
    const uint32_t medio = (p + 1) / 2;
    uint32_t zu = KP_M(p - o[0].a1, medio), zv = 0;
    Z->F = (Z->F + p - zu) % p;
    for (int j = 0; j < no; j++) {
        const uint32_t z = (j + 1 < no && o[j + 1].a2) ? KP_M(p - o[j + 1].a1, medio) : 0;
        uint32_t k = KP_M(o[j].b1, zv) + o[j].k2 + p - z;
        if (o[j].a2) k += KP_M(zu + o[j].a1, zu);
        o[j].a1 = 0;
        o[j].k2 = k % p;
        zv = zu;
        zu = z;
    }
    Z->al = al; Z->ga = ga; Z->la = la; Z->mu = (mu + KP_M(ga, zv)) % p;
#undef KP_M
    memcpy(ps, o, (size_t)no * sizeof(e1_paso));
fin:
    free(inv);
    free(o);
    return no;
}

/* Cotas de 16 bits (ver KP16M: s, e, mh y kp16m_mul). La ronda calcula
 *     W = (u^2 - h*e) + (h*e + q1*p) + (v*d + q2*p) + k
 * con h = u^2/e redondeado, q1 = rdmulh(h, -mh) y q2 = rdmulh(v, -m); en el anillo Z/2^16Z es u*u + v*d + (q1 + q2)*p + k. Basta
 * con que |q1 + q2| y |W| quepan en int16, y |W| <= (2^15 - 1) >> s para que la ronda siguiente pueda elevarlo al cuadrado.
 * El intercambio deja W = v + k + q*p con |W| <= p/2 + |v + k|*dx/2^15. false: alguna cota no se cumple. */
static bool kp_canon_plan(const e1_paso *ps, int np, kp_canon_ronda *o) {
    const kp16m_mod M = kp16m_mod_de(ps[0].D);
    const int64_t p = M.p, hp = (p - 1) / 2, lim = 32767 >> M.s;
    int64_t V = hp, U = hp;                 /* cotas de |v| y |u|: a la entrada van centrados */
    if (hp > lim) return false;
    for (int i = 0; i < np; i++) {
        const e1_paso *t = &ps[i];
        const int64_t k = (int64_t)t->k2 > hp ? (int64_t)t->k2 - p : (int64_t)t->k2, d = (int64_t)t->b1 > hp ? (int64_t)t->b1 - p : (int64_t)t->b1;
        int64_t W, q1 = 0, q2 = 0, m = 0;
        if (t->a2) {
            const int64_t ad = llabs(d);
            m = (ad * 32768 + p / 2) / p;
            W = M.e / 2 + kp16m_mul((U * U + M.e / 2) / M.e, M.mh, M.dh, p, &q1) + kp16m_mul(V, m, llabs(ad * 32768 - m * p), p, &q2) + llabs(k);
            if (d < 0) m = -m;
        } else {
            if (V + llabs(k) > 32767) return false;
            W = kp16m_mul(V + llabs(k), M.mx, M.dx, p, &q1);
        }
        if (q1 + q2 > 32767 || W > lim) return false;
        o[i] = (kp_canon_ronda){(int16_t)k, (int16_t)d, (int16_t)-m, 0};
        V = U;
        U = W;
    }
    for (int i = np - 1; i >= 0; i--) o[i].tramo = ps[i].a2 ? 1 + (i + 1 < np ? o[i + 1].tramo : 0) : 0;
    return true;
}

/* Un punto a la entrada y a la salida. l y r, de cualquier signo; v y u salen centrados. */
static inline uint32_t kp_canon_resto(int32_t v, int32_t p) { v %= p; return (uint32_t)(v < 0 ? v + p : v); }
static inline void kp_canon_entra(const kp_canon_mapa *Z, int32_t p, int32_t l, int32_t r, int32_t *v, int32_t *u) {
    const uint32_t x = kp_canon_resto(l, p), y = kp_canon_resto(r, p), P = (uint32_t)p;      /* p < 2^15: caben en 32 bits */
    const int32_t a = (int32_t)((Z->A * x + Z->B * y + Z->E) % P), b = (int32_t)((Z->C * x + Z->D * y + Z->F) % P);
    *v = a > p / 2 ? a - p : a;
    *u = b > p / 2 ? b - p : b;
}
static inline void kp_canon_sale(const kp_canon_mapa *Z, int32_t p, int32_t v, int32_t u, int32_t *l, int32_t *r) {
    const uint32_t x = kp_canon_resto(v, p), y = kp_canon_resto(u, p), P = (uint32_t)p;
    *r = (int32_t)(Z->al * y % P);
    *l = (int32_t)((Z->ga * x + Z->la * y + Z->mu) % P);
}

/* La cadena de la instrucción z (la c de P) pasa a canónica si se puede: sus pasos se reescriben, y k2 es cuántos quedan. */
static bool kp_canon_cadena(e1_prog *P, e1_ins *z, int c) {
    if (!P->mapas && !(P->mapas = (kp_canon_mapa *)calloc((size_t)P->n_code, sizeof(kp_canon_mapa)))) return false;
    if (!P->canon && !(P->canon = (kp_canon_ronda *)calloc((size_t)P->n_pasos, sizeof(kp_canon_ronda)))) return false;
    e1_paso *ps = P->pasos + z->k, *antes = (e1_paso *)malloc((size_t)z->k2 * sizeof(e1_paso));
    if (!antes) return false;
    memcpy(antes, ps, (size_t)z->k2 * sizeof(e1_paso));
    const int no = kp_canon(ps, z->k2, &P->mapas[c]);
    const bool ok = no > 0 && kp_canon_plan(ps, no, P->canon + z->k);
    if (ok) { z->k2 = no; z->pad = KP_CANON_PAD; z->m = (uint32_t)c; }
    else memcpy(ps, antes, (size_t)z->k2 * sizeof(e1_paso));
    free(antes);
    return ok;
}

#define KP_CANON_G 384      /* puntos por bloque: x e y caben de sobra en la caché de datos */

/* Las np rondas sobre n puntos (múltiplo de los carriles): entra x = v, y = u; devuelve true si salen cambiados. */
#define KP_CANON_BLOQUE(NOMBRE, ATR, VEC, CARR, DUP, LEE, PON, DEFS, RONDA, SUELTO) \
ATR static bool NOMBRE(int16_t *restrict a, int16_t *restrict b, int n, const kp_canon_ronda *t, int np, int32_t p) { \
    const kp16m_mod M = kp16m_mod_de(p); \
    const VEC vP = DUP((int16_t)p), vH = DUP((int16_t)-M.mh), vX = DUP((int16_t)-M.mx); \
    DEFS; \
    int16_t *x = a, *y = b; \
    for (const kp_canon_ronda *fin = t + np; t < fin;) { \
        if (t->tramo >= 2) { \
            const VEC k1 = DUP(t[0].k), d1 = DUP(t[0].d), m1 = DUP(t[0].m), k2 = DUP(t[1].k), d2 = DUP(t[1].d), m2 = DUP(t[1].m); \
            E1_DESENROLLA_4 \
            for (int j = 0; j < n; j += (CARR)) { \
                VEC v = LEE(x + j), u = LEE(y + j); \
                RONDA(v, u, k1, d1, m1); \
                RONDA(u, v, k2, d2, m2); \
                PON(x + j, v); PON(y + j, u); \
            } \
            t += 2; \
            continue; \
        } \
        const VEC k1 = DUP(t->k), d1 = DUP(t->d), m1 = DUP(t->m); \
        if (t->tramo) for (int j = 0; j < n; j += (CARR)) { VEC v = LEE(x + j), u = LEE(y + j); RONDA(v, u, k1, d1, m1); PON(x + j, v); } \
        else for (int j = 0; j < n; j += (CARR)) { VEC v = LEE(x + j); SUELTO(v, k1); PON(x + j, v); } \
        int16_t *z = x; x = y; y = z; \
        t++; \
    } \
    return x != a; \
}

/* Núcleos de x86; los crea KP_CANON_TODOS_X86 donde están los de KP16M. rdmulh es vpmulhrsw: el plan no deja
 * que se dé -2^15 por -2^15, lo único en que difieren. */
#define KP_CANON_X86_RONDA(OP, v, u, k, d, m) do { \
        __typeof__(v) h_ = OP(sll_epi16)((u), vS); \
        h_ = OP(mulhrs_epi16)(h_, h_); \
        h_ = OP(add_epi16)(OP(mulhrs_epi16)(h_, vH), OP(mulhrs_epi16)((v), (m))); \
        (v) = OP(add_epi16)(OP(add_epi16)(OP(mullo_epi16)((v), (d)), (k)), \
                            OP(add_epi16)(OP(mullo_epi16)((u), (u)), OP(mullo_epi16)(h_, vP))); } while (0)
#define KP_CANON_X86_SUELTO(OP, v, k) do { (v) = OP(add_epi16)((v), (k)); \
        (v) = OP(add_epi16)((v), OP(mullo_epi16)(OP(mulhrs_epi16)((v), vX), vP)); } while (0)
#define KP_CANON_X86(N, OBJETIVO, VEC, CARR, PRE, SI) \
static inline __attribute__((target(OBJETIVO), always_inline)) VEC kp_canon_lee##N(const int16_t *q) { return PRE##_load_##SI((const VEC *)(const void *)q); } \
static inline __attribute__((target(OBJETIVO), always_inline)) void kp_canon_pon##N(int16_t *q, VEC a) { PRE##_store_##SI((VEC *)(void *)q, a); } \
KP_CANON_BLOQUE(kp_canon_bloque##N, __attribute__((target(OBJETIVO))), VEC, CARR, PRE##_set1_epi16, kp_canon_lee##N, kp_canon_pon##N, \
                const __m128i vS = _mm_cvtsi32_si128(M.s), KP_CANON_X86_RONDA##N, KP_CANON_X86_SUELTO##N)
#define KP_CANON_OP128(f) _mm_##f
#define KP_CANON_OP256(f) _mm256_##f
#define KP_CANON_OP512(f) _mm512_##f
#define KP_CANON_X86_RONDA128(v, u, k, d, m) KP_CANON_X86_RONDA(KP_CANON_OP128, v, u, k, d, m)
#define KP_CANON_X86_RONDA256(v, u, k, d, m) KP_CANON_X86_RONDA(KP_CANON_OP256, v, u, k, d, m)
#define KP_CANON_X86_RONDA512(v, u, k, d, m) KP_CANON_X86_RONDA(KP_CANON_OP512, v, u, k, d, m)
#define KP_CANON_X86_SUELTO128(v, k) KP_CANON_X86_SUELTO(KP_CANON_OP128, v, k)
#define KP_CANON_X86_SUELTO256(v, k) KP_CANON_X86_SUELTO(KP_CANON_OP256, v, k)
#define KP_CANON_X86_SUELTO512(v, k) KP_CANON_X86_SUELTO(KP_CANON_OP512, v, k)
#define KP_CANON_TODOS_X86 \
    KP_CANON_X86(128, "ssse3", __m128i, 8, _mm, si128) \
    KP_CANON_X86(256, "avx2", __m256i, 16, _mm256, si256) \
    KP_CANON_X86(512, "avx512bw", __m512i, 32, _mm512, si512)

/* Núcleo con las operaciones de kp16_v. */
#define KP_CANON_RONDA(v, u, k, d, m) do { \
        kp16_v h_ = kp16_v_izq((u), vS); \
        h_ = kp16_v_rdmulh(h_, h_); \
        h_ = kp16_v_rdmla(kp16_v_rdmulh(h_, vH), (v), (m)); \
        (v) = kp16_v_mla(kp16_v_mla(kp16_v_mla((k), (v), (d)), (u), (u)), h_, vP); } while (0)
#define KP_CANON_SUELTO(v, k) do { (v) = kp16_v_suma((v), (k)); (v) = kp16_v_mla((v), kp16_v_rdmulh((v), vX), vP); } while (0)
#define KP_CANON_KP16_V KP_CANON_BLOQUE(kp_canon_bloque, , kp16_v, KP16M_CARR, kp16_v_dup, kp16_v_lee, kp16_v_pon, \
                                        const kp16_v vS = kp16_v_dup((int16_t)M.s), KP_CANON_RONDA, KP_CANON_SUELTO)
static bool kp_canon_bloque(int16_t *restrict a, int16_t *restrict b, int n, const kp_canon_ronda *t, int np, int32_t p);

/* La cadena de n puntos. Entradas y salidas como en kp_cadena_run. Relleno: el primer punto del bloque. */
static void kp_canon_run(const int32_t *restrict r0, const int32_t *restrict l0, int32_t *restrict dr, int32_t *restrict dl, int n,
                         const kp_canon_ronda *t, const kp_canon_mapa *Z, int np, int32_t p) {
    _Alignas(64) int16_t x[KP_CANON_G], y[KP_CANON_G];
    for (int i0 = 0; i0 < n; i0 += KP_CANON_G) {
        const int cnt = (n - i0 < KP_CANON_G) ? n - i0 : KP_CANON_G, lleno = (cnt + 31) & ~31;
        for (int j = 0; j < cnt; j++) {
            int32_t v, u;
            kp_canon_entra(Z, p, l0[i0 + j], r0[i0 + j], &v, &u);
            x[j] = (int16_t)v; y[j] = (int16_t)u;
        }
        for (int j = cnt; j < lleno; j++) { x[j] = x[0]; y[j] = y[0]; }
        const bool cambio = kp_canon_bloque(x, y, lleno, t, np, p);
        const int16_t *v = cambio ? y : x, *u = cambio ? x : y;
        for (int j = 0; j < cnt; j++) kp_canon_sale(Z, p, v[j], u[j], &dl[i0 + j], &dr[i0 + j]);
    }
}
