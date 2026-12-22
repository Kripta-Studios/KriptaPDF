/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las cadenas modulares mixtas en carriles de 16 bits (KP16M, kripta_e1.inc) (Kripta Studios).
 *  1. Plan: por cada ronda de un plan aceptado se recorren TODOS los valores que admiten sus cotas y se comprueba, en
 *     enteros de 64 bits, que ninguna operación satura, que el resultado cabe en int16 y que es congruente con el exacto.
 *  2. Núcleo: cadenas al azar (semilla fija) con divisores impares primos y compuestos, claves y coeficientes extremos y
 *     de 1 a 200 rondas (solo lineales, solo cuadráticas, alternadas y mezcladas), sobre lotes de cualquier tamaño: el
 *     mismo entero que la cuenta directa con % y que el núcleo de 32 bits.
 *  3. Rechazos: divisor par, menor que 3, de más de 15 bits o que cambia, b1 distinto de 1, a2 mayor que 1, y^2 con c*y.
 *  4. Función: programas PostScript con esas cadenas, E1 frente al intérprete escalar, bit a bit.
 * Uso: kripta_tipo4_cadenas16; sale con 0 si todo coincide. */
#include "bp_ps.c"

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

enum { MEZCLA, SOLO_LINEAL, SOLO_CUADRATICA, ALTERNA, N_FORMAS };

/* Valor en [0, D): la mitad de las veces, un extremo. */
static uint32_t extremo(uint32_t D) {
    const uint32_t v[6] = {0, 1, D - 1, D / 2, D / 2 + 1, D - 2};
    return (azar() & 1) ? v[azar() % 6] % D : azar() % D;
}

static void cadena(e1_paso *ps, int np, uint32_t D, int forma) {
    for (int i = 0; i < np; i++) {
        bool cuad = forma == SOLO_CUADRATICA || (forma == ALTERNA && (i & 1)) || (forma == MEZCLA && (azar() & 1));
        ps[i] = (e1_paso){extremo(D), cuad, cuad ? 0 : extremo(D), 1, D};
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
        if ((kx + kq - (int64_t)ps[i].k2) % p != 0 || (lineal && (u[i].c - (int64_t)ps[i].a1) % p != 0))
            falla("p=%lld ronda %d: coeficientes no congruentes", (long long)p, i);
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

static bool prueba_nucleo(const e1_paso *ps, int np, int n) {
    static kp16m_ronda u[MAX_RONDAS];
    static int32_t r0[MAX_PUNTOS], l0[MAX_PUNTOS], r[2][MAX_PUNTOS + 1], l[2][MAX_PUNTOS + 1];
    const int64_t D = ps[0].D;
    if (!kp16m_plan(ps, np, u)) return false;
    for (int j = 0; j < n; j++) { r0[j] = (int32_t)extremo((uint32_t)D); l0[j] = (int32_t)extremo((uint32_t)D); }
    r[0][n] = l[0][n] = -7;
    kp16m_run(r0, l0, r[0], l[0], n, u, np, (int32_t)D);
    if (r[0][n] != -7 || l[0][n] != -7) falla("D=%lld n=%d: escribe fuera del lote", (long long)D, n);
    for (int j = 0; j < n; j++) {
        int64_t y = r0[j], x = l0[j];
        for (int i = 0; i < np; i++) { int64_t t = (ps[i].a2 * y * y + ps[i].a1 * y + x + ps[i].k2) % D; x = y; y = t; }
        if (r[0][j] != y || l[0][j] != x) { falla("D=%lld np=%d n=%d punto %d: no es el resto exacto", (long long)D, np, n, j); break; }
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
            kp16m_plan(ps, np, u);
            for (int i = 0; i < np; i++) tipos[u[i].tipo]++;
            agota_plan(ps, np, u);
        }
    }
    printf("plan y núcleo: %ld cadenas; con plan: mezcla %ld, lineales %ld, cuadráticas %ld, alternas %ld\n", total,
           planes[MEZCLA], planes[SOLO_LINEAL], planes[SOLO_CUADRATICA], planes[ALTERNA]);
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
    cadena(ps, 20, 3001, MEZCLA);
    if (!kp16m_plan(ps, 20, u)) falla("la cadena de partida no tiene plan");
    if (donde < 0) for (int i = 0; i < 20; i++) ps[i] = malo;
    else ps[donde] = malo;
    if (kp16m_plan(ps, 20, u)) falla("plan aceptado con %s", que);
}

static void prueba_rechazos(void) {
    static const uint32_t MALOS[] = {1, 2, 4, 256, 3000, 4096, 32766, 32768, 32769, 65535, 65537, 1000003};
    for (size_t i = 0; i < sizeof(MALOS) / sizeof(*MALOS); i++) rechaza("un divisor no válido", (e1_paso){0, 0, 1, 1, MALOS[i]}, -1);
    for (int i = 0; i < 20; i++) {
        rechaza("dos divisores", (e1_paso){5, 0, 7, 1, 3003}, i);
        rechaza("b1 = 0", (e1_paso){5, 0, 7, 0, 3001}, i);
        rechaza("b1 = 2", (e1_paso){5, 0, 7, 2, 3001}, i);
        rechaza("a2 = 2", (e1_paso){5, 2, 0, 1, 3001}, i);
        rechaza("y^2 + c*y", (e1_paso){5, 1, 7, 1, 3001}, i);
    }
    kp16m_ronda u;
    e1_paso uno = {5, 0, 7, 1, 3001};
    if (kp16m_plan(&uno, 0, &u)) falla("plan aceptado sin rondas");
}

/* ---- 4: programas PostScript ---- */

/* E1 frente al intérprete; devuelve si la cadena va por KP16M. */
static bool prueba_programa(uint32_t D, int np, int forma) {
    static e1_paso ps[MAX_RONDAS];
    enum { LADO = 40, NP = LADO * LADO };
    static char src[MAX_RONDAS * 80 + 200];
    static double u[NP], v[NP], got[NP * 2];
    cadena(ps, np, D, forma);
    for (int i = 0; i < np; i++) if (!ps[i].a2 && ps[i].a1 < 2) ps[i].a1 = 2 % D;     /* con 0 y 1 la ronda es otra */
    int t = snprintf(src, sizeof(src), "{ cvi %d mul exch cvi %d mul exch", entre(1, 40), entre(1, 40));
    for (int i = 0; i < np; i++) {
        t += ps[i].a2 ? snprintf(src + t, sizeof(src) - (size_t)t, " dup dup mul")
                      : snprintf(src + t, sizeof(src) - (size_t)t, " dup %u mul", ps[i].a1);
        t += snprintf(src + t, sizeof(src) - (size_t)t, " %u add 2 index add %u mod 3 -1 roll pop", ps[i].k2, D);
    }
    t += snprintf(src + t, sizeof(src) - (size_t)t, " }");
    ps_ast_node root;
    ps_ast_arena ast = {0};
    ps_ast_scratch scr = {0};
    double dom[4] = {0, LADO, 0, LADO};
    bp_ps_func fn = {.kind = BP_FUNC_TYPE4, .n_in = 2, .n_out = 2, .domain = dom};
    bp_ps_prog *prog = (bp_ps_prog *)calloc(1, sizeof(bp_ps_prog));
    bool ok = prog && ps_parse_program((const uint8_t *)src, (size_t)t, &root, &ast, &scr);
    free(scr.items);
    for (int i = 0; ok && i < root.len; i++) ok = emit_straight_item(prog, &root.u.items[i]);
    bool kp16m = false;
    e1_ws w;
    memset(&w, 0, sizeof(w));
    if (ok) {
        fn.u.t4.prog = prog;
        prog->e1 = e1_from_ast(&root, &fn);
        ok = prog->e1 && e1_ws_init(&w, prog->e1);
    }
    if (ok) {
        for (int i = 0; i < NP; i++) { u[i] = i % LADO + 0.5; v[i] = i / LADO + 0.5; }
        ok = e1_eval_batch(&fn, NP, u, v, got, 2, &w);
        for (int i = 0; ok && i < NP; i++) {
            double in[2] = {u[i], v[i]}, o[2];
            bp_func_eval(&fn, in, 2, o, 2);
            if (memcmp(o, &got[2 * i], sizeof(o)) != 0) { falla("programa D=%u np=%d: E1 distinto del intérprete", D, np); break; }
        }
        for (int i = 0; i < prog->e1->n_code; i++)
            kp16m |= prog->e1->code[i].op == E1K_CHAINL && prog->e1->code[i].pad == KP16M_PAD;
    }
    if (!ok) falla("programa D=%u np=%d: no compila o no evalúa en E1", D, np);
    e1_ws_free(&w);
    ps_prog_free(prog);
    ps_ast_arena_free(&ast);
    return kp16m;
}

static void prueba_programas(void) {
    int con = 0, total = 0;
    for (uint32_t D = 3; D < 4200; D += (D < 60) ? 1 : 37) {
        const int np = entre(20, MAX_RONDAS), forma = entre(0, 1) ? MEZCLA : ALTERNA;
        const bool usa = prueba_programa(D, np, forma);
        if (usa && !(D & 1)) falla("KP16M con D=%u par", D);
        if (!usa && (D & 1) && D > 50 && KP16M_CARR > 1) falla("D=%u, np=%d: la cadena no va por KP16M", D, np);
        con += usa;
        total++;
    }
    printf("programas: %d iguales al intérprete, %d por KP16M\n", total, con);
}

int main(void) {
    prueba_cadenas();
    prueba_rechazos();
    prueba_programas();
    printf("tipo4_cadenas16: %s\n", fallos ? "FALLA" : "ok");
    return fallos ? 1 : 0;
}
