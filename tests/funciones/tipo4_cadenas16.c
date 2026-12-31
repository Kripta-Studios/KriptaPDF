/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las cadenas modulares mixtas en carriles de 16 bits (KP16M, kripta_ps_lotes_enteros.inc) (Kripta Studios).
 *  1. Plan: por cada ronda de un plan aceptado se recorren TODOS los valores que admiten sus cotas y se comprueba, en
 *     enteros de 64 bits, que ninguna operación satura, que el resultado cabe en int16 y que es congruente con el exacto.
 *  2. Núcleo: cadenas al azar (semilla fija) con divisores impares primos y compuestos, claves y coeficientes extremos y
 *     de 1 a 200 rondas (solo lineales, solo cuadráticas, alternadas, mezcladas y con y^2 + a*y), sobre lotes de
 *     cualquier tamaño: el mismo entero que la cuenta directa con % y que el núcleo de 32 bits. En x86-64, con cada
 *     núcleo que admita la CPU (SSSE3, AVX2 y AVX-512BW), no solo con el que elige kp16m_run.
 *  3. Rechazos: divisor par, menor que 3, de más de 15 bits o que cambia, b1 distinto de 1 y a2 mayor que 1.
 *  4. Función: programas PostScript con esas cadenas, E1 frente al intérprete escalar, bit a bit; los sumandos, en
 *     cualquier orden, y el resto, escrito con mod y como a - (a idiv K)*K.
 *  5. Ese resto suelto: a y K de los dos signos, con otros lectores del cociente, y lo que no se debe cambiar.
 *  6. Forma canónica: funciones con cambios de origen e intercambios, y una cadena por cada primo impar de 15 bits.
 *     Frente a los polinomios originales en enteros de 64 bits, también en los núcleos x86 de cada ancho disponible.
 *  7. Tramos en Z/2^16Z (KP_ANILLO): programas al azar de 2 a 6 valores con add, sub, mul, neg, and, or, xor, not, bitshift,
 *     mod, idiv y cvi, con negativos, productos de más de 32 bits y módulos que no son potencias de dos por medio, frente al
 *     intérprete; en x86-64, con cada núcleo. Los que son una cadena, por su camino y por el general.
 * Uso: kripta_tipo4_cadenas16; sale con 0 si todo coincide. */
#include "funciones/bp_ps.c"

#include <stdarg.h>
#include <stdio.h>

enum { MAX_RONDAS = 200, MAX_PUNTOS = 1100 };

static int fallos;
static void falla(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (fallos++ < 20) { printf("FALLO: "); vprintf(fmt, ap); printf("\n"); }
    va_end(ap);
}

static uint64_t g_azar = 20261222u;
static uint32_t azar(void) {
    g_azar ^= g_azar >> 12;
    g_azar ^= g_azar << 25;
    g_azar ^= g_azar >> 27;
    return (uint32_t)((g_azar * 0x2545F4914F6CDD1DULL) >> 32);
}
static int entre(int a, int b) { return a + (int)(azar() % (uint32_t)(b - a + 1)); }

enum { MEZCLA, SOLO_LINEAL, SOLO_CUADRATICA, ALTERNA, CON_LINEAL, N_FORMAS };      /* CON_LINEAL: mezcla con y^2 + a*y */

/* Valor en [0, D): la mitad de las veces, un extremo. */
static uint32_t extremo(uint32_t D) {
    const uint32_t v[6] = {0, 1, D - 1, D / 2, D / 2 + 1, D - 2};
    return (azar() & 1) ? v[azar() % 6] % D : azar() % D;
}

static void cadena(e1_paso *ps, int np, uint32_t D, int forma) {
    for (int i = 0; i < np; i++) {
        bool cuad = forma == SOLO_CUADRATICA || (forma == ALTERNA && (i & 1)) || ((forma == MEZCLA || forma == CON_LINEAL) && (azar() & 1));
        ps[i] = (e1_paso){extremo(D), cuad, (cuad && forma != CON_LINEAL) ? 0 : extremo(D), 1, D};
    }
}

/* ---- 1: el plan, por agotamiento ---- */

static int64_t redondeo15(int64_t t) { return (t + 16384) >> 15; }     /* rdmulh sin saturar */
static int64_t mayor(int64_t a, int64_t b) { return a > b ? a : b; }

static void agota_plan(const e1_paso *ps, int np, const kp16m_ronda *u) {
    const int64_t p = ps[0].D;
    const kp16m_mod M = kp16m_mod_de(p);
    int64_t X = p - 1, Y = p - 1;
    for (int i = 0; i < np; i++) {
        const int tipo = u[i].tipo, lineal = tipo & KP16M_LINEAL;
        const bool en_x = tipo & KP16M_K_EN_X;      /* la clave va en x (kx) o, como K = k/p, en el cociente (kq = K*p) */
        const int64_t K = en_x ? 0 : u[i].k, kx = en_x ? u[i].k : 0, kq = (int16_t)(uint16_t)((uint32_t)K * (uint32_t)p);
        if (lineal && (u[i].c - (int64_t)ps[i].a1) % p != 0) falla("p=%lld ronda %d: c no congruente", (long long)p, i);
        /* parte de y: W_y = (y^2 o c*y) + q*p */
        int64_t wy_min = INT64_MAX, wy_max = INT64_MIN, q_min = INT64_MAX, q_max = INT64_MIN;
        for (int64_t y = -Y; y <= Y; y++) {
            int64_t a = y, v = u[i].c * y;
            if (!lineal) {
                const int64_t ys = y * ((int64_t)1 << M.s);
                a = redondeo15(ys * ys);
                v = y * y;
                if (llabs(ys) > 32767 || a > 32767) { falla("p=%lld ronda %d: y=%lld no cabe", (long long)p, i, (long long)y); return; }
            }
            const int64_t q = redondeo15(a * u[i].f), w = v + q * p;
            if (w < wy_min) wy_min = w;
            if (w > wy_max) wy_max = w;
            if (q < q_min) q_min = q;
            if (q > q_max) q_max = q;
        }
        /* parte de x: W_x = x + kx + qx*p */
        int64_t wx_min = INT64_MAX, wx_max = INT64_MIN, qx_min = 0, qx_max = 0;
        for (int64_t x = -X; x <= X; x++) {
            const int64_t xk = x + kx;
            int64_t qx = 0;
            if (tipo & KP16M_RED_X) {
                if (llabs(xk) > 32767) { falla("p=%lld ronda %d: x + k no cabe", (long long)p, i); return; }
                qx = redondeo15(xk * -M.mx);
            }
            const int64_t w = xk + qx * p;
            if (w < wx_min) wx_min = w;
            if (w > wx_max) wx_max = w;
            if (qx < qx_min) qx_min = qx;
            if (qx > qx_max) qx_max = qx;
        }
        if (K + q_min < -32768 || K + q_max > 32767 || K + q_min + qx_min < -32768 || K + q_max + qx_max > 32767)
            falla("p=%lld ronda %d tipo %d: el cociente satura", (long long)p, i, tipo);
        const int64_t W = mayor(wx_max + wy_max + kq, -(wx_min + wy_min + kq));
        if (W > 32767) { falla("p=%lld ronda %d tipo %d: |W| = %lld", (long long)p, i, tipo, (long long)W); return; }
        X = Y;
        Y = W;
    }
}

/* ---- 2: el núcleo ---- */

/* El núcleo de 32 bits vale si la cota de kp_cadena se cumple en todos los pasos. */
static bool cabe_en_32(const e1_paso *ps, int np) {
    const uint64_t H = 2 * (uint64_t)ps[0].D - 1;
    for (int i = 0; i < np; i++)
        if (ps[i].a2 * H * H + ((uint64_t)ps[i].a1 + ps[i].b1) * H + ps[i].k2 >= 2147483648u) return false;
    return true;
}

typedef void (*nucleo16)(const int32_t *, const int32_t *, int32_t *, int32_t *, int, const kp16m_ronda *, kp16m_despl, int, int32_t);
static struct { const char *nombre; nucleo16 f; } nucleos[4] = {{"kp16m_run", kp16m_run}};
static int n_nucleos = 1;

/* Si no los hay, o en el nivel que se prueba no se usan, las cadenas mixtas se quedan en 32 bits. */
static bool hay_carriles(void) {
#if defined(__x86_64__)
    return bp_x86_v2();
#else
    return KP16M_CARR > 1;
#endif
}

static void lista_nucleos(void) {
#if defined(__x86_64__)
    if (__builtin_cpu_supports("ssse3")) { nucleos[n_nucleos].nombre = "SSSE3"; nucleos[n_nucleos++].f = kp16m_run_ssse3; }
    if (__builtin_cpu_supports("avx2")) { nucleos[n_nucleos].nombre = "AVX2"; nucleos[n_nucleos++].f = kp16m_run_avx2; }
    if (__builtin_cpu_supports("avx512bw")) { nucleos[n_nucleos].nombre = "AVX-512BW"; nucleos[n_nucleos++].f = kp16m_run_avx512; }
#endif
    printf("núcleos:");
    for (int i = 0; i < n_nucleos; i++) printf(" %s", nucleos[i].nombre);
    printf("\n");
}

static bool prueba_nucleo(const e1_paso *ps, int np, int n) {
    static kp16m_ronda u[MAX_RONDAS];
    static int32_t r0[MAX_PUNTOS], l0[MAX_PUNTOS], r[2][MAX_PUNTOS + 1], l[2][MAX_PUNTOS + 1];
    const int64_t D = ps[0].D;
    kp16m_despl z;
    if (!kp16m_plan(ps, np, u, &z)) return false;
    for (int j = 0; j < n; j++) { r0[j] = (int32_t)extremo((uint32_t)D); l0[j] = (int32_t)extremo((uint32_t)D); }
    for (int j = 0; j < n; j++) {
        int64_t y = r0[j], x = l0[j];
        for (int i = 0; i < np; i++) { int64_t t = (ps[i].a2 * y * y + ps[i].a1 * y + x + ps[i].k2) % D; x = y; y = t; }
        r[1][j] = (int32_t)y;
        l[1][j] = (int32_t)x;
    }
    for (int i = 0; i < n_nucleos; i++) {
        r[0][n] = l[0][n] = -7;
        nucleos[i].f(r0, l0, r[0], l[0], n, u, z, np, (int32_t)D);
        if (r[0][n] != -7 || l[0][n] != -7) falla("%s, D=%lld n=%d: escribe fuera del lote", nucleos[i].nombre, (long long)D, n);
        if (memcmp(r[0], r[1], (size_t)n * sizeof(int32_t)) || memcmp(l[0], l[1], (size_t)n * sizeof(int32_t)))
            falla("%s, D=%lld np=%d n=%d: no es el resto exacto", nucleos[i].nombre, (long long)D, np, n);
    }
    if (cabe_en_32(ps, np)) {
        kp_cadena_run(r0, l0, r[1], l[1], n, ps, np);
        if (memcmp(r[0], r[1], (size_t)n * sizeof(int32_t)) || memcmp(l[0], l[1], (size_t)n * sizeof(int32_t)))
            falla("D=%lld np=%d n=%d: distinto del núcleo de 32 bits", (long long)D, np, n);
    }
    return true;
}

static void prueba_cadenas(void) {
    static e1_paso ps[MAX_RONDAS];
    static kp16m_ronda u[MAX_RONDAS];
    static long tipos[8];
    long planes[N_FORMAS] = {0}, total = 0;
    /* todos los divisores impares de 15 bits, de uno en uno los pequeños y a saltos los demás */
    for (uint32_t D = 3; D <= 32767; D += (D < 600) ? 2 : (D < 12000) ? 22 : 246) {
        for (int forma = 0; forma < N_FORMAS; forma++) {
            const int np = (D % 5 == 0) ? entre(1, 4) : entre(1, MAX_RONDAS);
            cadena(ps, np, D, forma);
            const int n = (azar() % 3) ? entre(1, 60) : entre(1, MAX_PUNTOS);
            total++;
            if (!prueba_nucleo(ps, np, n)) {
                /* hasta 2^12 todas estas cadenas tienen plan; sin él, la cuenta sería la misma, pero más lenta */
                if (D <= 4096) falla("D=%u forma %d: sin plan", D, forma);
                continue;
            }
            planes[forma]++;
            if (np > 24) continue;
            kp16m_despl z;
            kp16m_plan(ps, np, u, &z);
            for (int i = 0; i < np; i++) tipos[u[i].tipo]++;
            agota_plan(ps, np, u);
        }
    }
    printf("plan y núcleo: %ld cadenas; con plan: mezcla %ld, lineales %ld, cuadráticas %ld, alternas %ld, con a*y %ld\n", total,
           planes[MEZCLA], planes[SOLO_LINEAL], planes[SOLO_CUADRATICA], planes[ALTERNA],
           planes[CON_LINEAL]);
    printf("rondas agotadas por tipo:");
    for (int t = 0; t < 8; t++) {
        printf(" %ld", tipos[t]);
        if (!tipos[t]) falla("ninguna ronda de tipo %d", t);
    }
    printf("\n");
}

/* ---- 3: rechazos ---- */

static void rechaza(const char *que, e1_paso malo, int donde) {
    e1_paso ps[20];
    kp16m_ronda u[20];
    kp16m_despl z;
    cadena(ps, 20, 3001, MEZCLA);
    if (!kp16m_plan(ps, 20, u, &z)) falla("la cadena de partida no tiene plan");
    if (donde < 0) for (int i = 0; i < 20; i++) ps[i] = malo;
    else ps[donde] = malo;
    if (kp16m_plan(ps, 20, u, &z)) falla("plan aceptado con %s", que);
}

static void prueba_rechazos(void) {
    static const uint32_t MALOS[] = {1, 2, 4, 256, 3000, 4096, 32766, 32768, 32769, 65535, 65537, 1000003};
    for (size_t i = 0; i < sizeof(MALOS) / sizeof(*MALOS); i++) rechaza("un divisor no válido", (e1_paso){0, 0, 1, 1, MALOS[i]}, -1);
    for (int i = 0; i < 20; i++) {
        rechaza("dos divisores", (e1_paso){5, 0, 7, 1, 3003}, i);
        rechaza("b1 = 0", (e1_paso){5, 0, 7, 0, 3001}, i);
        rechaza("b1 = 2", (e1_paso){5, 0, 7, 2, 3001}, i);
        rechaza("a2 = 2", (e1_paso){5, 2, 0, 1, 3001}, i);
    }
    kp16m_ronda u;
    kp16m_despl z;
    e1_paso uno = {5, 0, 7, 1, 3001};
    if (kp16m_plan(&uno, 0, &u, &z)) falla("plan aceptado sin rondas");
}

/* ---- Forma canónica. La referencia aplica los polinomios originales en enteros de 64 bits. ---- */

static void cadena_escalar(const e1_paso *ps, int np, int32_t *l, int32_t *r) {
    const int64_t p = ps[0].D;
    int64_t x = (*l % p + p) % p, y = (*r % p + p) % p;
    for (int i = 0; i < np; i++) {
        const int64_t z = ((ps[i].a2 * y + ps[i].a1) * y + ps[i].b1 * x + ps[i].k2) % p;
        x = y;
        y = z;
    }
    *l = (int32_t)x;
    *r = (int32_t)y;
}

#if defined(__x86_64__)
/* El despachador elige el núcleo más ancho. Aquí se fuerzan también los demás, con 32 puntos. */
static void canon_x86(const kp_canon_ronda *t, const kp_canon_mapa *Z, int np, int p, const int32_t *l, const int32_t *r,
                      const int32_t *lx, const int32_t *rx) {
    typedef bool (*bloque)(int16_t *, int16_t *, int, const kp_canon_ronda *, int, int32_t);
    const bloque f[] = {kp_canon_bloque128, kp_canon_bloque256, kp_canon_bloque512};
    const int hay[] = {__builtin_cpu_supports("ssse3"), __builtin_cpu_supports("avx2"), __builtin_cpu_supports("avx512bw")};
    for (int h = 0; h < 3; h++) {
        if (!hay[h]) continue;
        _Alignas(64) int16_t x[32], y[32];
        for (int j = 0; j < 32; j++) {
            int32_t v, u;
            kp_canon_entra(Z, p, l[j], r[j], &v, &u);
            x[j] = (int16_t)v;
            y[j] = (int16_t)u;
        }
        const bool cambia = f[h](x, y, 32, t, np, p);
        for (int j = 0; j < 32; j++) {
            int32_t a, b;
            kp_canon_sale(Z, p, cambia ? y[j] : x[j], cambia ? x[j] : y[j], &a, &b);
            if (a != lx[j] || b != rx[j]) falla("canónica %d bits: p=%d np=%d punto %d", 128 << h, p, np, j);
        }
    }
}
#endif

static void prueba_canon(void) {
    enum { LARGA = 4097 };
    static e1_paso ps[LARGA], orig[LARGA];
    static kp_canon_ronda t[LARGA];
    static int32_t l[MAX_PUNTOS], r[MAX_PUNTOS], lx[MAX_PUNTOS], rx[MAX_PUNTOS], a[MAX_PUNTOS], b[MAX_PUNTOS];
    int casos = 0, reformadas = 0, planes = 0, cambios = 0;
    static bool compuesto[32768];
    for (uint32_t d = 2; d * d < 32768; d++)
        if (!compuesto[d]) for (uint32_t m = d * d; m < 32768; m += d) compuesto[m] = true;
    for (uint32_t p = 3; p <= 32767; p += 2) {
        if (kp_primo(p) == compuesto[p]) falla("p=%u: primalidad incorrecta", p);
        if (compuesto[p]) continue;
        const int caso = casos++;
        const int np = (p == 101 || p == 1009) ? LARGA : 1 + caso % MAX_RONDAS;
        /* Mezcla, rachas lineales y pares de cuadrática e intercambio, también al final. */
        for (int i = 0; i < np; i++) {
            const bool par = (i & 1) == 0;
            const bool cuad = caso % 3 == 0 ? par : caso % 3 == 1 ? i == np / 2 : (azar() & 1) != 0;
            orig[i] = (e1_paso){extremo(p), cuad ? 1 + azar() % (p - 1) : 0, !cuad && caso % 3 == 0 ? 0 : extremo(p),
                                1 + azar() % (p - 1), p};
        }
        memcpy(ps, orig, (size_t)np * sizeof(*ps));
        kp_canon_mapa Z;
        const int m = kp_canon(ps, np, &Z);
        if (!m) {
            if (memcmp(ps, orig, (size_t)np * sizeof(*ps))) falla("p=%u: cambió la cadena sin plan", p);
            continue;
        }
        reformadas++;
        for (int i = 0; i < m; i++) {
            if (ps[i].a1 || ps[i].a2 > 1 || (!ps[i].a2 && ps[i].b1 != 1)) falla("p=%u: ronda %d no canónica", p, i);
            cambios += ps[i].a2 == 0;
        }
        const int n = caso % 41 == 0 ? entre(383, 385) : entre(32, 54);
        for (int j = 0; j < n; j++) {
            l[j] = j == 0 ? INT32_MIN : (int32_t)azar();
            r[j] = j == 0 ? INT32_MAX : (int32_t)azar();
            lx[j] = l[j];
            rx[j] = r[j];
            cadena_escalar(orig, np, &lx[j], &rx[j]);
            int32_t v, u;
            kp_canon_entra(&Z, (int32_t)p, l[j], r[j], &v, &u);
            cadena_escalar(ps, m, &v, &u);
            kp_canon_sale(&Z, (int32_t)p, v, u, &a[j], &b[j]);
            if (a[j] != lx[j] || b[j] != rx[j]) falla("forma canónica: p=%u np=%d punto %d", p, np, j);
            a[j] = b[j] = -1;
        }
        if (!kp_canon_plan(ps, m, t)) continue;
        planes++;
        if (!hay_carriles()) continue;
        kp_canon_run(r, l, b, a, n, t, &Z, m, (int32_t)p);
        if (memcmp(a, lx, (size_t)n * sizeof(*a)) || memcmp(b, rx, (size_t)n * sizeof(*b)))
            falla("canónica 16 bits: p=%u np=%d n=%d", p, np, n);
#if defined(__x86_64__)
        canon_x86(t, &Z, m, (int)p, l, r, lx, rx);
#endif
    }
    if (!planes || !cambios) falla("forma canónica sin planes o sin intercambios");
    printf("canónica: %d cadenas, %d reescritas, %d intercambios, %d planes de 16 bits\n", casos, reformadas, cambios, planes);
}

/* ---- 4 y 5: programas PostScript ---- */

/* Qué núcleos usa el programa E1. */
typedef struct usados { bool kp16m, mod, idiv, canon, sin_e1; int anillo; } usados;

/* E1 frente al intérprete, bit a bit, en una rejilla de [lo, hi]^2. */
static bool puede_no_entrar;      /* no es un fallo que E1 no admita el programa (una conversión sin definir) */
static usados prueba_programa(const char *src, double lo, double hi) {
    enum { LADO = 40, NP = LADO * LADO };
    static double u[NP], v[NP], got[NP * 2];
    usados s = {0};
    ps_ast_node root;
    ps_ast_arena ast = {0};
    ps_ast_scratch scr = {0};
    double dom[4] = {lo, hi, lo, hi};
    bp_ps_func fn = {.kind = BP_FUNC_TYPE4, .n_in = 2, .n_out = 2, .domain = dom};
    bp_ps_prog *prog = (bp_ps_prog *)calloc(1, sizeof(bp_ps_prog));
    bool ok = prog && ps_parse_program((const uint8_t *)src, strlen(src), &root, &ast, &scr);
    free(scr.items);
    for (int i = 0; ok && i < root.len; i++) ok = emit_straight_item(prog, &root.u.items[i]);
    e1_ws w;
    memset(&w, 0, sizeof(w));
    if (ok) {
        fn.u.t4.prog = prog;
        prog->e1 = e1_from_ast(&root, &fn);
        s.sin_e1 = puede_no_entrar && !prog->e1;
        ok = prog->e1 && e1_ws_init_n(&w, prog->e1, prog->e1->lanes);
    }
    if (ok) {
        for (int i = 0; i < NP; i++) {
            u[i] = lo + (hi - lo) * (i % LADO) / (LADO - 1);
            v[i] = lo + (hi - lo) * (i / LADO) / (LADO - 1);
        }
        ok = e1_eval_batch(&fn, NP, u, v, got, 2, &w);
        for (int i = 0; ok && i < NP; i++) {
            double in[2] = {u[i], v[i]}, o[2];
            bp_func_eval(&fn, in, 2, o, 2);
            if (memcmp(o, &got[2 * i], sizeof(o)) == 0) continue;
            falla("E1 distinto del intérprete en (%g, %g): %.120s", u[i], v[i], src);
            break;
        }
        for (int i = 0; i < prog->e1->n_code; i++) {
            const e1_ins *q = &prog->e1->code[i];
            s.canon |= q->op == E1K_CHAINL && q->pad == KP_CANON_PAD;
            if (q->op == E1K_ANILLO) s.anillo += prog->e1->anillo[q->k].n;
            s.kp16m |= q->op == E1K_CHAINL && q->pad == KP16M_PAD;
            s.mod |= q->op == E1K_MODK_U || q->op == E1K_MODK_S || (q->op >= E1K_LMOD_K && q->op <= E1K_LMOD_SC) ||
                     (q->op == E1K_GEN2_F && q->k == PS_OP_MOD);
            s.idiv |= q->op == E1K_IDIVK_U || q->op == E1K_IDIVK_S || (q->op >= E1K_LDIV_K && q->op <= E1K_LDIV_C) ||
                      (q->op == E1K_GEN2_F && q->k == PS_OP_IDIV);
        }
    }
    if (!ok && !s.sin_e1) falla("no compila o no evalúa en E1: %.120s", src);
    e1_ws_free(&w);
    ps_prog_free(prog);
    ps_ast_arena_free(&ast);
    return s;
}

/* Dividendo de un paso, con x e y en la pila (y en la cima): los sumandos (y^2, a*y, x y la clave; o y*(y + a) por
 * los dos primeros) en cualquier orden, sumados de izquierda a derecha o de derecha a izquierda, y a a los dos lados. */
static size_t dividendo(char *s, size_t cabe, const e1_paso *q) {
    enum { X, K, CUADRADO, LINEAL, HORNER };
    int suma[4] = {X, K}, n = 2;
    if (q->a2 && q->a1 && (azar() & 1)) suma[n++] = HORNER;
    else {
        if (q->a2) suma[n++] = CUADRADO;
        if (q->a1 || !q->a2) suma[n++] = LINEAL;
    }
    for (int i = n - 1; i > 0; i--) { const int j = entre(0, i), c = suma[i]; suma[i] = suma[j]; suma[j] = c; }
    const bool derecha = azar() & 1;
    size_t t = 0;
    int e = 0;      /* valores por encima de y */
    for (int i = 0; i < n; i++) {
        switch (suma[i]) {
            case X: t += (size_t)snprintf(s + t, cabe - t, " %d index", e + 1); break;
            case K: t += (size_t)snprintf(s + t, cabe - t, " %u", q->k2); break;
            case CUADRADO: t += (size_t)snprintf(s + t, cabe - t, " %d index dup mul", e); break;
            case HORNER: t += (size_t)snprintf(s + t, cabe - t, " %d index dup %u add mul", e, q->a1); break;
            default:
                if (azar() & 1) t += (size_t)snprintf(s + t, cabe - t, " %d index %u mul", e, q->a1);
                else t += (size_t)snprintf(s + t, cabe - t, " %u %d index mul", q->a1, e + 1);
        }
        e++;
        if (i > 0 && !derecha) { t += (size_t)snprintf(s + t, cabe - t, " add"); e--; }
    }
    for (int i = 1; derecha && i < n; i++) t += (size_t)snprintf(s + t, cabe - t, " add");
    return t;
}

/* Cadenas con el dividendo en cualquier orden y el resto escrito de tres formas. */
static void prueba_programas(void) {
    static const char *const RESTO[3] = {" %u mod", " dup %u idiv %u mul sub", " dup %u idiv %u exch mul sub"};
    static char src[MAX_RONDAS * 120 + 200];
    static e1_paso ps[MAX_RONDAS];
    int con = 0, canon = 0, total = 0;
    for (uint32_t D = 3; D < 4200; D += (D < 60) ? 1 : 37) {
        const int np = entre(20, MAX_RONDAS), a = entre(1, 40), b = entre(1, 40);
        cadena(ps, np, D, (int[3]){MEZCLA, ALTERNA, CON_LINEAL}[azar() % 3]);
        for (int r = 0; r < 3; r++) {
            size_t t = (size_t)snprintf(src, sizeof(src), "{ cvi %d mul exch cvi %d mul exch", a, b);
            for (int i = 0; i < np; i++) {
                t += dividendo(src + t, sizeof(src) - t, &ps[i]);
                t += (size_t)(r ? snprintf(src + t, sizeof(src) - t, RESTO[r], D, D) : snprintf(src + t, sizeof(src) - t, RESTO[r], D));
                t += (size_t)snprintf(src + t, sizeof(src) - t, " 3 -1 roll pop");
            }
            snprintf(src + t, sizeof(src) - t, " }");
            const usados s = prueba_programa(src, 0, 40);
            const bool usa = s.kp16m || s.canon;
            if (usa && !(D & 1)) falla("plan de 16 bits con D=%u par", D);
            if (!usa && (D & 1) && D > 50 && hay_carriles()) falla("D=%u, np=%d, resto %d: la cadena no usa 16 bits", D, np, r);
            con += s.kp16m;
            canon += s.canon;
            total++;
        }
    }
    printf("programas: %d comparados con el intérprete, %d por KP16M, %d por KP_CANON\n", total, con, canon);
}

/* Funciones con a2 y b1 distintos de 1. Los dos primeros restos pertenecen al prólogo de E1.
 * Hay cambios de origen en el primer paso y en el último, y pares de cuadrática e intercambio (D=0). */
static void programas_canon(void) {
    char src[16000];
    int con = 0;
    for (int caso = 0; caso < 6; caso++) {
        const int p = (int[]){101, 257, 1009}[caso / 2], np = 52 + (caso & 1);
        size_t t = (size_t)snprintf(src, sizeof(src), "{ cvi exch cvi exch");
        for (int i = 0; i < np; i++) {
            const bool cuadrado = i % 2 == 0;
            const int a1 = !cuadrado && (i % 8 >= 3 || i == np - 1) ? p : 2 + i;
            t += (size_t)snprintf(src + t, sizeof(src) - t, " 1 index %d mul", 2 + i % 7);
            if (cuadrado) t += (size_t)snprintf(src + t, sizeof(src) - t, " 1 index dup mul %d mul add", 2 + i % 5);
            t += (size_t)snprintf(src + t, sizeof(src) - t, " 1 index %d mul add %d add %d mod 3 -1 roll pop", a1, 1 + i, p);
        }
        snprintf(src + t, sizeof(src) - t, " }");
        const usados s = prueba_programa(src, 0, p - 1);
        if (hay_carriles() && !s.canon) falla("D=%d, np=%d: sin cadena canónica", p, np);
        con += s.canon;
    }
    printf("programas con cambios de origen: 6 comparados con el intérprete, %d por KP_CANON\n", con);
}

/* a - (a idiv K)*K suelto: con a y K de los dos signos, con otros lectores y cuando no es un resto. */
#define ENTERO "floor 37 mul exch floor 1001 mul add 5 add"      /* de los dos signos y sin -0 */
static void prueba_restos(void) {
    static const struct { const char *src; bool mod, idiv; } R[] = {
        {"{ " ENTERO " dup 7 idiv 7 mul sub dup }", true, false},
        {"{ " ENTERO " dup -7 idiv -7 mul sub dup }", true, false},
        {"{ " ENTERO " dup -7 idiv -7 exch mul sub dup }", true, false},
        {"{ " ENTERO " dup 1001 idiv 1001 mul sub dup }", true, false},
        {"{ " ENTERO " dup -1 idiv -1 mul sub dup }", false, false},
        {"{ " ENTERO " dup 2147483647 idiv 2147483647 mul sub dup }", true, false},
        {"{ " ENTERO " 1000003 mul 5 add dup -99991 idiv -99991 mul sub dup }", true, false},     /* |a| > 2^31 */
        {"{ " ENTERO " 1000003 mul 5 add dup 2147483647 idiv 2147483647 mul sub dup }", true, false},
        /* el cociente o el producto se leen también aparte */
        {"{ " ENTERO " dup 7 idiv dup 7 mul 2 index exch sub 3 1 roll exch pop }", true, true},
        {"{ " ENTERO " dup -7 idiv -7 mul 2 copy sub exch }", true, true},
        /* no es un resto, o no se puede asegurar */
        {"{ " ENTERO " dup 7.5 idiv 7.5 mul sub dup }", false, true},
        {"{ " ENTERO " dup 7 idiv 8 mul sub dup }", false, true},
        {"{ " ENTERO " dup 7 idiv -7 mul sub dup }", false, true},
        {"{ " ENTERO " dup 7 idiv 7 mul exch sub dup }", false, true},
        {"{ " ENTERO " dup 2147483648 idiv 2147483648 mul sub dup }", false, true},
        {"{ " ENTERO " dup 1 add 7 idiv 7 mul sub dup }", false, true},
        {"{ " ENTERO " 0.5 add dup 7 idiv 7 mul sub dup }", false, true},
        {"{ " ENTERO " 1e12 mul 5 add dup 7 idiv 7 mul sub dup }", false, true},      /* |a| pasa de 2^53 */
        {"{ cvi exch cvi mul dup 7 idiv 7 mul sub dup }", false, true},              /* a puede ser -0 */
    };
    for (size_t i = 0; i < sizeof(R) / sizeof(*R); i++) {
        const usados s = prueba_programa(R[i].src, -40, 40);
        if (s.mod != R[i].mod || s.idiv != R[i].idiv) falla("mod %d, idiv %d en: %s", s.mod, s.idiv, R[i].src);
    }
}

/* ---- 7: tramos en Z/2^16Z ---- */

static char g_src[1 << 16];
static size_t g_n;
static void pon(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int k = vsnprintf(g_src + g_n, sizeof(g_src) - g_n, fmt, ap);
    va_end(ap);
    if (k > 0) g_n = g_n + (size_t)k < sizeof(g_src) ? g_n + (size_t)k : sizeof(g_src) - 1;
}

static int constante_ent(void) {
    static const int V[] = {0, 1, -1, 2, 3, 7, 255, 4095, 4096, 32767, 32768, 65535, 65536, -4096, -32768, 1000003};
    return (azar() & 1) ? V[azar() % (sizeof(V) / sizeof(*V))] : entre(-5000, 5000);
}

/* Deja encima de la pila un entero de menos de 2^53 hecho con el estado (S valores de menos de 2^16 en valor absoluto, con e
 * temporales encima). Devuelve una cota de su valor absoluto, en bits. */
static int termino(int S, int e) {
    const int i = e + entre(0, S - 1);
    switch (azar() % 9) {
        case 0: pon(" %d index dup mul", i); return 32;
        case 1: pon(" %d index %d index mul", i, e + 1 + entre(0, S - 1)); return 32;
        case 2: pon(" %d index %d mul", i, constante_ent()); return 37;
        case 3: pon(" %d index dup mul %d index mul", i, e + 1 + entre(0, S - 1)); return 48;      /* un real en PostScript */
        case 4: pon(" %d index %d bitshift", i, entre(-17, 15)); return 32;
        case 5: pon(" %d index neg", i); return 16;
        case 6: pon(" %d index not", i); return 17;
        default: pon(" %d index", i); return 16;
    }
}

/* int32: el valor cabe en 32 bits, como pide and. */
static void reduce(bool int32) {
    static const char *const R[] = {" 4096 mod", " 65536 mod", " -256 mod", " 1024 mod", " 4095 and", " 65535 and", " 255 and"};
    pon("%s", R[azar() % (int32 ? 7 : 4)]);
}

/* raro: de cada 100 pasos, cuántos llevan algo que un tramo no admite. */
static void programa_anillo(int S, int pasos, int raro) {
    g_n = 0;
    pon("{ cvi exch cvi exch");
    for (int i = 2; i < S; i++) pon(" 1 index %d mul %d add 65535 and", 3 + 2 * i, 17 * i);
    for (int p = 0; p < pasos; p++) {
        int bits = termino(S, 0);
        for (int n = entre(0, 3); n > 0; n--) {
            switch (azar() % 8) {
                case 0: pon(" %d add", constante_ent()); break;
                case 1: pon(" %d exch sub", constante_ent()); break;
                case 2: pon(" %d sub", constante_ent()); break;
                case 3: { const int b = termino(S, 1); pon(" add"); bits = b > bits ? b : bits; break; }
                case 4: { const int b = termino(S, 1); pon((azar() & 1) ? " sub" : " exch sub"); bits = b > bits ? b : bits; break; }
                default: {
                    /* las operaciones de bits piden operandos de 32 bits */
                    static const char *const B[] = {" and", " or", " xor"};
                    if (bits > 30) { pon(" 1048576 mod"); bits = 20; }
                    if (azar() & 1) pon(" %d", constante_ent()); else pon(" %d index", 1 + entre(0, S - 1));
                    pon("%s", B[azar() % 3]);
                    bits = 31;
                }
            }
            bits++;
        }
        if (entre(1, 100) <= raro) {
            static const char *const R[] = {" 4093 mod", " 7 idiv 4096 mod", " abs 257 mod", " 2 div cvi 511 mod", " 3 1 roll exch 3 -1 roll 12289 mod"};
            pon("%s", R[azar() % 5]);
            pon(" 32768 mod");
        } else if (bits > 30) {
            /* un dividendo negativo tiene el resto negativo: se suma antes un múltiplo de 2^16 que lo tapa */
            pon(" 2251799813685248 add");
            reduce(false);
        } else if (azar() % 4) {
            reduce(true);
        } else {
            pon(" 65535 and");
        }
        if (azar() % 8 == 0) pon(" cvi 1 mul 0 add");
        pon(" %d -1 roll pop", S + 1);
    }
    for (int i = 0; i < S - 2; i++) pon(" xor");
    if (azar() & 1) pon(" 4095 div exch 4095 div exch");
    pon(" }");
}

static void prueba_anillo(void) {
    long con = 0, sin_e1 = 0, total = 0, instr = 0;
#if defined(__x86_64__)
    const int anchos[] = {128, 256, 512};
    const int hay[] = {1, __builtin_cpu_supports("avx2"), __builtin_cpu_supports("avx512bw")};
#endif
    puede_no_entrar = true;
    for (int caso = 0; caso < 1500; caso++) {
        const int raro = caso % 3 == 0 ? 0 : caso % 3 == 1 ? 3 : 30;
        programa_anillo(2 + caso % 5, entre(4, 60), raro);
#if defined(__x86_64__)
        do kz_ancho = anchos[azar() % 3]; while (!hay[kz_ancho == 256 ? 1 : kz_ancho == 512 ? 2 : 0]);
#endif
        const usados s = (caso & 1) ? prueba_programa(g_src, 0, 1000) : prueba_programa(g_src, -40, 41.5);
        total++;
        con += s.anillo > 0;
        instr += s.anillo;
        sin_e1 += s.sin_e1;
    }
    puede_no_entrar = false;
    printf("anillo: %ld programas, %ld con tramos (%ld instrucciones), %ld sin E1\n", total, con, instr, sin_e1);
    if (con < total / 2) falla("pocos tramos en Z/2^16Z");
}

/* Una cadena al azar de n instrucciones en q: entradas en los registros int32 0 (y) y 1 (x), salidas en el 2 y el 3. */
static kz_tramo cadena_anillo(kz_ins *q, int n, bool general, bool signo) {
    kz_tramo t = {.ne = 2, .ns = 2, .n = n, .nreg = 3, .code = q, .cadena = KZ_CADENA_SIMPLE, .ey = 0, .ex = 1};
    if (general) t.cadena = KZ_CADENA_GENERAL;
    int y = 0, x = 1, libre = 2;
    for (int i = 0; i < t.n; i++) {
        const int m = general ? (int)(azar() % 3) : 1 + (int)(azar() & 1);
        q[i] = (kz_ins){(uint8_t)m, (uint8_t)(azar() & 1 ? KZ_XOR : general && (azar() & 1) ? KZ_MENOS : KZ_SUMA), general && (azar() & 1),
                        (uint8_t)libre, (uint8_t)y, (uint8_t)y, (uint8_t)x, 0, (uint16_t)azar(), (uint16_t)azar(), (uint16_t)azar(), (uint16_t)azar()};
        const int d = libre;
        libre = x; x = y; y = d;
    }
    t.e[0] = (kz_puerto){.v = 0, .reg = 0};
    t.e[1] = (kz_puerto){.v = 1, .reg = 1};
    t.s[0] = (kz_puerto){.v = 2, .reg = (uint8_t)y, .masc = 0xFFFF, .ultima = 1};
    t.s[1] = (kz_puerto){.v = 3, .reg = (uint8_t)x, .masc = 0x0FFF, .signo = signo};
    return t;
}

/* Las cadenas simples por su camino y por el general, con cada núcleo de esta CPU. */
static void prueba_anillo_cadenas(void) {
    enum { N = 1100 };
    static int32_t I[2][4 * N];
    static kz_ins q[400];
#if defined(__x86_64__)
    const int anchos[] = {128, 256, 512};
    const int hay[] = {1, __builtin_cpu_supports("avx2"), __builtin_cpu_supports("avx512bw")};
#endif
    for (int caso = 0; caso < 600; caso++) {
        kz_tramo t = cadena_anillo(q, caso < 20 ? 2 + caso : entre(2, 400), false, caso % 3 == 0);
        const int n = entre(1, N);
#if defined(__x86_64__)
        if (!hay[caso % 3]) continue;
        kz_ancho = anchos[caso % 3];
#endif
        for (int i = 0; i < 2 * N; i++) I[0][i] = I[1][i] = (int32_t)azar();
        kz_run(&t, I[0], N, n);
        t.cadena = KZ_CADENA_NO;
        kz_run(&t, I[1], N, n);
        for (int s = 2; s < 4; s++)
            if (memcmp(I[0] + s * N, I[1] + s * N, (size_t)n * sizeof(int32_t))) falla("anillo: cadena %d de %d, %d puntos, salida %d", caso, t.n, n, s);
    }
}

/* Los núcleos de la GPU para los tramos que son una cadena, frente a kz_run. Sin GPU no se prueba. */
static void prueba_anillo_gpu(void) {
    enum { N = 1001 };
    if (!kp_gpu_carga()) { printf("anillo en la GPU: no hay\n"); return; }
    void *pool = kp_mtl.pool_push();
    atomic_uchar tomado;
    atomic_init(&tomado, 0);
    kp_gpu_trabajo T = {.tomado = &tomado};
    pthread_mutex_init(&T.mu, NULL);
    static int32_t I[2][4 * N];
    static kz_ins q[400];
    int casos = 0;
    for (int caso = 0; caso < 60; caso++) {
        const kz_tramo t = cadena_anillo(q, entre(2, 400), caso & 1, caso % 3 == 0);
        struct kp_gpu_lote G = {.T = &T, .io_cap = N};
        G.io = kp_bufer(NULL, 2 * N * sizeof(int32_t));
        G.io_p = G.io ? (int32_t *)kp_contenido(G.io) : NULL;
        if (!G.io_p) break;
        const int n = entre(1, N);
        for (int i = 0; i < 2 * N; i++) I[0][i] = I[1][i] = (int32_t)azar();
        kz_run(&t, I[0], N, n);
        pthread_mutex_lock(&T.mu);
        const bool ok = kp_gpu_anillo(&G, &t, I[1], N, n);
        pthread_mutex_unlock(&T.mu);
        if (!ok) falla("anillo en la GPU: caso %d sin terminar", caso);
        for (int s = 2; ok && s < 4; s++)
            if (memcmp(I[0] + s * N, I[1] + s * N, (size_t)n * sizeof(int32_t))) falla("anillo en la GPU: caso %d, salida %d", caso, s);
        casos++;
        kp_suelta(G.io);
        for (int i = 0; i < G.ncad; i++) { kp_suelta(G.cad[i].kb); free(G.cad[i].kz); }
    }
    pthread_mutex_destroy(&T.mu);
    kp_mtl.pool_pop(pool);
    printf("anillo en la GPU: %d cadenas\n", casos);
}

/* KP16: cadenas y^2 + x + k con todos los primeros divisores, a saltos los demás y los que suman con vuelta (modo 1; cada uno
 * lo hace solo con esa clave), contra la cuenta exacta. Entradas: restos y enteros de 32 bits cualesquiera. */
static void prueba_kp16(void) {
    static const uint32_t vuelta[][2] = {{895, 548}, {1433, 1242}, {2983, 2938}, {5463, 5453}, {6555, 6548}, {10923, 10922}};
    enum { VUELTA = sizeof vuelta / sizeof vuelta[0] };
    static e1_paso ps[MAX_RONDAS];
    static int16_t c[MAX_RONDAS];
    static int32_t r0[MAX_PUNTOS], l0[MAX_PUNTOS], r[MAX_PUNTOS + 1], l[MAX_PUNTOS + 1];
    int chicos = 0, grandes = 0, con_vuelta = 0;
    uint32_t sigue = 3;
    for (int caso = 0; caso < VUELTA || sigue <= 32767; caso++) {
        const uint32_t D = caso < VUELTA ? vuelta[caso][0] : sigue;
        if (caso >= VUELTA) sigue += D < 300 ? 2 : 50;
        const int np = entre(1, MAX_RONDAS), n = entre(1, MAX_PUNTOS);
        for (int i = 0; i < np; i++) ps[i] = (e1_paso){.a2 = 1, .b1 = 1, .k2 = extremo(D), .D = D};
        if (caso < VUELTA) for (int i = 0; i < np; i += 2) ps[i].k2 = vuelta[caso][1];
        uint32_t par = 0;
        const int modo = kp16_prueba(ps, np, c, &par);
        if (!modo) continue;
        if (modo == 1) con_vuelta++;
        else if (D < 300) chicos++;
        else grandes++;
        for (int j = 0; j < n; j++) {
            r0[j] = (int32_t)(azar() & 1 ? extremo(D) : azar());
            l0[j] = (int32_t)(azar() & 1 ? extremo(D) : azar());
        }
        r0[0] = INT32_MIN; l0[0] = INT32_MAX;
        r[n] = l[n] = -7;
        kp16_run(r0, l0, r, l, n, ps, np, c, par, modo);
        if (r[n] != -7 || l[n] != -7) falla("KP16, D=%u n=%d: escribe fuera del lote", D, n);
        for (int j = 0; j < n; j++) {
            const int64_t d = D;
            int64_t y = (r0[j] % d + d) % d, x = (l0[j] % d + d) % d;
            for (int i = 0; i < np; i++) { const int64_t t = (y * y + x + ps[i].k2) % d; x = y; y = t; }
            if (r[j] != y || l[j] != x) { falla("KP16, D=%u np=%d n=%d modo %d: no es el resto exacto", D, np, n, modo); break; }
        }
    }
    printf("KP16: %d cadenas con D < 300, %d mayores y %d con vuelta\n", chicos, grandes, con_vuelta);
    if (chicos < 140 || grandes < 10 || con_vuelta < VUELTA) falla("KP16: faltan cadenas (%d, %d y %d)", chicos, grandes, con_vuelta);
}

int main(void) {
    lista_nucleos();
    prueba_rechazos();
    prueba_cadenas();
    prueba_kp16();
    prueba_programas();
    prueba_restos();
    programas_canon();
    prueba_canon();
    prueba_anillo();
    prueba_anillo_cadenas();
    prueba_anillo_gpu();
    printf("tipo4_cadenas16: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
