/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba diferencial de las funciones tipo 4 (Kripta Studios). Un generador determinista escribe programas
 * PostScript válidos: estado de 3 a 6 números, bloques «c {A} if» y «c {A} {B} ifelse» repetidos (de 2 a
 * cientos de veces, con periodo 1 a 3), cuerpos con if/ifelse anidados, comparaciones, and/or/xor/not, roll,
 * index, copy, exch, dup, aritmética, trigonometría, idiv/mod/bitshift sobre enteros acotados, ramas que dejan
 * la pila con alturas distintas (siempre legales), iteraciones tipo Mandelbrot con contador y trampa de senos,
 * órbitas interiores largas en los límites del certificado de KP2_FIRM y cadenas de mod. Cada programa se evalúa:
 *  - con la referencia: el intérprete escalar más simple del motor (código de bytes plano, sin bloques
 *    repetidos, sin tramos, sin E1 ni JIT), que esta prueba compila a mano;
 *  - por cada ruta forzada: K0 (bloques repetidos, escalar y de 4 carriles con su JIT), F1 (tramos, Brent,
 *    R2_JIT, KP2_FIRM) y E1 (E1CF, KP_CADENA, KP16), y la función tal como la compila el motor;
 *  - y por el motor completo (bp_render_shading_type1 con 1 y con 4 hilos) frente a los mismos píxeles pintados
 *    uno a uno con la referencia.
 * Aparte, prueba_ciclos llama al certificado de órbita interior con estados al azar y comprueba, dando las vueltas,
 * todo lo que afirma.
 * Las salidas deben ser idénticas bit a bit (dos NaN cuentan como iguales). Uso: kripta_tipo4_diferencial
 * [PROGRAMAS [SEMILLA [-v]]]; sale con 0 si no hay ninguna diferencia. */
#include "bp_ps.c"

#include <stdarg.h>
#include <stdio.h>

enum { LADO = 24, NSAL = 3, PUNTOS = 64 };

/* ---- texto ---- */

typedef struct texto {
    char *b;
    size_t n, cap;
    bool mal;
} texto;

static void pon(texto *t, const char *fmt, ...) {
    for (;;) {
        va_list ap;
        va_start(ap, fmt);
        int k = vsnprintf(t->b ? t->b + t->n : NULL, t->b ? t->cap - t->n : 0, fmt, ap);
        va_end(ap);
        if (k < 0) { t->mal = true; return; }
        if (t->b && (size_t)k < t->cap - t->n) { t->n += (size_t)k; return; }
        size_t cap = (t->cap ? t->cap : 256) * 2 + (size_t)k;
        char *nb = (char *)realloc(t->b, cap);
        if (!nb) { t->mal = true; return; }
        t->b = nb;
        t->cap = cap;
    }
}

/* ---- azar determinista (xorshift64*) ---- */

static uint64_t g_azar;
static uint32_t azar(void) {
    g_azar ^= g_azar >> 12;
    g_azar ^= g_azar << 25;
    g_azar ^= g_azar >> 27;
    return (uint32_t)((g_azar * 0x2545F4914F6CDD1DULL) >> 32);
}
static int entre(int a, int b) { return a + (int)(azar() % (uint32_t)(b - a + 1)); }
static bool moneda(int pct) { return (int)(azar() % 100u) < pct; }

/* ---- generador ---- */

typedef struct gen {
    texto *t;
    int S;          /* huecos de estado (el 0 es la cima) */
    int extra;      /* valores temporales encima del estado */
    bool b[8];      /* el hueco k es booleano; el tipo de cada hueco no cambia (lo mismo por cualquier rama) */
} gen;

/* un hueco del tipo pedido al azar, o -1 si no hay */
static int hueco_de(const gen *g, bool booleano) {
    int n = 0, k = -1;
    for (int i = 0; i < g->S; i++)
        if (g->b[i] == booleano && entre(0, n++) == 0) k = i;
    return k;
}

static const char *const CONSTANTES[] = {"0", "1", "2", "-1", "0.5", "3", "-2.5", "4", "1000", "0.001", "7",
                                         "-0.75", "1e-300", "1e300", "360", "45", "0.1", "-3", "16", "0.25"};

static void constante(gen *g) {
    if (moneda(80)) pon(g->t, " %s", CONSTANTES[entre(0, (int)(sizeof(CONSTANTES) / sizeof(*CONSTANTES)) - 1)]);
    else pon(g->t, " %d.%d", entre(-9, 9), entre(0, 999));
    g->extra++;
}

static void hueco(gen *g, int k) {
    pon(g->t, " %d index", k + g->extra);
    g->extra++;
}

static void expr(gen *g, int d);
static void cond(gen *g, int d);

static void constante_bool(gen *g) {
    pon(g->t, moneda(50) ? " true" : " false");
    g->extra++;
}

/* entero acotado (|x| < 2^20, sin NaN): lo que idiv, mod, bitshift y and/or/xor de números pueden leer */
static void entero(gen *g, int d) {
    expr(g, d);
    pon(g->t, " dup abs 1048576 lt not { pop %d } if cvi", entre(-5, 5));
}

static void expr(gen *g, int d) {
    int r = entre(0, 99);
    if (d <= 0 || r < 28) {
        int k = hueco_de(g, false);
        if (k >= 0 && moneda(70)) hueco(g, k);
        else constante(g);
        return;
    }
    if (r < 50) {
        static const char *const U[] = {"neg", "abs", "sqrt", "sin", "cos", "floor", "ceiling", "round",
                                        "truncate", "ln", "log", "cvr", "dup mul", "dup add", "1 mul", "0 add"};
        expr(g, d - 1);
        pon(g->t, " %s", U[entre(0, (int)(sizeof(U) / sizeof(*U)) - 1)]);
        return;
    }
    if (r < 80) {
        static const char *const B[] = {"add", "sub", "mul", "div", "atan", "exp", "add", "mul", "sub",
                                        "exch sub", "exch div", "neg add", "mul -1 mul"};
        expr(g, d - 1);
        expr(g, d - 1);
        pon(g->t, " %s", B[entre(0, (int)(sizeof(B) / sizeof(*B)) - 1)]);
        g->extra--;
        return;
    }
    if (r < 90) {
        int e0 = g->extra;
        cond(g, d - 1);
        g->extra = e0;
        pon(g->t, " {");
        expr(g, d - 1);
        g->extra = e0;
        pon(g->t, " } {");
        expr(g, d - 1);
        pon(g->t, " } ifelse");
        return;
    }
    if (r < 95) {
        static const char *const I[] = {"idiv", "mod", "and", "or", "xor"};
        entero(g, d - 1);
        entero(g, d - 1);
        pon(g->t, " %s", I[entre(0, 4)]);
        g->extra--;
        return;
    }
    entero(g, d - 1);
    pon(g->t, " %d bitshift", entre(-6, 6));
}

static void cond(gen *g, int d) {
    int r = entre(0, 99);
    if (d <= 0 || r < 70) {
        static const char *const C[] = {"lt", "le", "gt", "ge", "eq", "ne", "lt not", "ge not"};
        expr(g, d - 1);
        expr(g, d - 1);
        pon(g->t, " %s", C[entre(0, (int)(sizeof(C) / sizeof(*C)) - 1)]);
        g->extra--;
        return;
    }
    if (r < 85) {
        static const char *const L[] = {"and", "or", "xor"};
        cond(g, d - 1);
        cond(g, d - 1);
        pon(g->t, " %s", L[entre(0, 2)]);
        g->extra--;
        return;
    }
    if (r < 92) {
        cond(g, d - 1);
        pon(g->t, " not");
        return;
    }
    int k = hueco_de(g, true);
    if (k >= 0) hueco(g, k);
    else constante_bool(g);
}

/* el valor de la cima pasa al hueco k (y se quita el viejo) */
static void a_hueco(gen *g, int k) {
    if (k == 0) pon(g->t, " exch pop");
    else if (k == 1 && moneda(50)) pon(g->t, " 3 -1 roll pop exch");
    else pon(g->t, " %d -1 roll pop %d 1 roll", k + 2, k + 1);
    g->extra--;
}

static void sentencias(gen *g, int d, int n);

static void sentencia(gen *g, int d) {
    int r = entre(0, 99);
    if (r < 45 || d <= 0) {
        int k = entre(0, g->S - 1);
        if (g->b[k]) cond(g, entre(1, 3));
        else expr(g, entre(1, 3));
        a_hueco(g, k);
        return;
    }
    if (r < 60) {
        cond(g, 2);
        g->extra--;
        pon(g->t, " {");
        sentencias(g, d - 1, entre(1, 3));
        pon(g->t, " } if");
        return;
    }
    if (r < 72) {
        cond(g, 2);
        g->extra--;
        pon(g->t, " {");
        sentencias(g, d - 1, entre(0, 3));
        pon(g->t, " } {");
        sentencias(g, d - 1, entre(0, 3));
        pon(g->t, " } ifelse");
        return;
    }
    if (r < 80) {
        /* rotación que deja cada tipo en su sitio (si no, la de 0) */
        int j = entre(-g->S, g->S);
        for (int k = 0; k < g->S; k++)
            if (g->b[k] != g->b[((k + j) % g->S + g->S) % g->S]) j = 0;
        pon(g->t, " %d %d roll", g->S, j);
        return;
    }
    if (r < 86) {
        int k = hueco_de(g, false);
        if (k < 0) return;
        pon(g->t, " %d index %s", k, moneda(50) ? "1 add" : "-0.5 add");
        g->extra++;
        a_hueco(g, k);
        return;
    }
    static const char *const N[] = {"dup pop", "exch exch", "2 copy pop pop", "1 index pop", "0 index pop",
                                    "true { } if", "false { pop } if", "3 copy pop pop pop"};
    pon(g->t, " %s", N[entre(0, (int)(sizeof(N) / sizeof(*N)) - 1)]);
}

static void sentencias(gen *g, int d, int n) {
    for (int i = 0; i < n; i++) sentencia(g, d);
}

/* Un paso de z -> z^2 + c sobre el estado cx cy n x y (S = 5), escrito de una de varias formas exactas, mientras
 * |z|^2 < rad, y detrás la trampa (o ""). */
static void paso_mandel(gen *g, const int forma[3], bool anidado, double rad, const char *trampa) {
    static const char *const C[] = {"%.17g lt", "%.17g ge not", "%.17g exch gt"};
    static const char *const A[] = {"2 copy mul 2 mul 3 1 roll", "2 copy mul dup add 3 1 roll"};
    static const char *const B[] = {"dup mul exch dup mul exch sub 4 index add exch 3 index add 3 2 roll 1 add 3 1 roll",
                                    "dup mul exch dup mul exch neg add 4 index add exch 3 index add 3 2 roll 1 add 3 1 roll",
                                    "dup mul exch dup mul sub neg 4 index add exch 3 index add 3 2 roll -1 sub 3 1 roll"};
    pon(g->t, " 2 copy dup mul exch dup mul add ");
    pon(g->t, C[forma[0]], rad);
    pon(g->t, " { %s%s %s } if%s", A[forma[1]], anidado ? " dup 1000 gt { pop 1000 } if" : "", B[forma[2]], trampa);
}

/* ---- órbitas interiores ---- */

static double real(double a, double b) { return a + (b - a) * (azar() / 4294967296.0); }
/* 10^-a .. 10^-b, con signo al azar */
static double chico(int a, int b) { return (moneda(50) ? 1.0 : -1.0) * pow(10.0, -real(a, b)); }

typedef struct orbita {
    double cx, cy;         /* c */
    double kx, ky, u;      /* trampa: sen(kx·x)·sen(ky·y) > u */
    double rad;            /* el paso se da mientras |z|^2 < rad */
} orbita;

/* c en la frontera (o cerca, por dentro y por fuera) de la cardioide, del disco de periodo 2 o de una componente de
 * periodo 3 a 8, y una trampa y un radio a poca distancia de lo que alcanza el ciclo atractor. */
static orbita orbita_al_azar(void) {
    static const double CENTRO[][2] = {{-0.12256116687665362, 0.74486176661974424}, {-1.7548776662466927, 0},
                                       {0.28227139076691388, 0.53006061757852530},  {-1.3107026413368329, 0},
                                       {-0.15652016683375509, 1.0322471089228319},  {-0.50434017544624, 0.56276576145298},
                                       {0.37951358801592, 0.33493230559750},        {-1.3815474844320617, 0}};
    orbita o;
    double a = real(0.0, 6.283185307179586), m = moneda(30) ? real(0.0, 1.0) : 1.0 + chico(1, 12);
    double x = m * cos(a), y = m * sin(a);
    int q = entre(0, 2);
    if (q == 0) {          /* mu/2 - mu^2/4 */
        o.cx = 0.5 * x - 0.25 * (x * x - y * y);
        o.cy = 0.5 * y - 0.5 * x * y;
    } else if (q == 1) {
        o.cx = -1.0 + 0.25 * x;
        o.cy = 0.25 * y;
    } else {
        int k = entre(0, (int)(sizeof(CENTRO) / sizeof(*CENTRO)) - 1);
        double e = fabs(chico(1, 6));
        o.cx = CENTRO[k][0] + e * x;
        o.cy = CENTRO[k][1] + e * y;
    }
    if (moneda(15)) o.cy = 0.0;      /* Y vale siempre 0, con un signo o con el otro */
    static const int GRADOS[] = {37, 90, 180, 360, 1000, 4096, 15778, 16593};
    o.kx = GRADOS[entre(0, 7)] * (moneda(20) ? -1.0 : 1.0);
    o.ky = moneda(50) ? o.kx : GRADOS[entre(0, 7)];
    double zx = o.cx, zy = o.cy, prod = -1.0, r2 = 0.0;
    for (int i = 0; i < 2008 && zx * zx + zy * zy < 4.0; i++) {
        if (i >= 2000) {
            const double g = 3.14159265358979323846 / 180.0;
            prod = fmax(prod, sin(zx * o.kx * g) * sin(zy * o.ky * g));
            r2 = fmax(r2, zx * zx + zy * zy);
        }
        double t = zx * zx - zy * zy + o.cx;
        zy = 2.0 * zx * zy + o.cy;
        zx = t;
    }
    o.u = moneda(75) ? prod + chico(1, 12) : real(-0.1, 1.0);
    if (!(o.u > -1.0 && o.u < 1.0)) o.u = 0.86;
    o.rad = moneda(75) || r2 == 0.0 ? 4.0 : r2 + fabs(chico(0, 12));
    return o;
}

/* Programa de una órbita: el dominio es una ventana alrededor de c, las primeras vueltas van sin trampa y al final X e Y
 * se tiran o llegan de alguna forma a las salidas. */
static void programa_orbita(gen *g) {
    /* final, con la pila en cx cy n x y; deja tres números */
    static const char *const FIN[] = {
        "pop pop 3 1 roll pop pop dup dup mul 1 index sqrt",
        "pop pop 3 -2 roll pop pop dup 100 ge { pop 0 0 0 } { sqrt dup 1 add exch dup 2 add exch 3 add } ifelse",
        "2 copy mul 0.5 gt { exch pop 100 exch } if pop pop 3 1 roll pop pop dup dup",       /* muertos tras una rama */
        "pop pop 2 index 3 mul add 3 1 roll pop pop dup dup",                                /* también sale c */
        "0 gt { exch 1 add exch } if pop 3 1 roll pop pop dup dup",                          /* Y decide si n sube */
        "3 index lt { 0.5 } { 0.5 } ifelse 4 1 roll pop pop pop dup 1 add exch 2 index add", /* ramas que dan lo mismo */
        "add 0 mul add 3 1 roll pop pop dup dup",
        "5 2 roll pop pop"};                                                                 /* X e Y son salidas */
    orbita o = orbita_al_azar();
    double w = moneda(20) ? 0.0 : fabs(chico(1, 14));
    pon(g->t, " exch %d sub %.17g mul %.17g add exch %d sub %.17g mul %.17g add", LADO / 2, w, o.cx, LADO / 2, w, o.cy);
    if (moneda(60)) pon(g->t, " 0 0 0");
    else if (moneda(50)) pon(g->t, " 0 2 index 2 index");
    else pon(g->t, " 0 %.17g %.17g", real(-1.5, 1.5), real(-1.5, 1.5));
    g->S = 5;
    char trampa[256];
    snprintf(trampa, sizeof(trampa), " 2 copy %.17g mul %s exch %.17g mul %s mul %.17g gt { exch pop %s exch } if", o.ky,
             moneda(80) ? "sin" : "cos", o.kx, moneda(80) ? "sin" : "cos", o.u, moneda(80) ? "100" : "0.25");
    int puras = moneda(80) ? entre(0, 400) : 0, con = moneda(70) ? entre(1, 500) : 0;
    int forma[3] = {entre(0, 2), entre(0, 1), entre(0, 2)};
    bool mezcla = moneda(40);      /* cada vuelta, de una forma */
    for (int i = 0; i < puras + con; i++) {
        if (mezcla) forma[2] = entre(0, 2);
        paso_mandel(g, forma, false, o.rad, i >= puras ? trampa : "");
    }
    pon(g->t, " %s", FIN[moneda(60) ? entre(0, 3) : entre(4, 7)]);
}

/* Bloque genérico de nivel superior sobre el estado */
static void bloque(gen *g) {
    int e0 = g->extra;
    cond(g, 2);
    g->extra = e0;
    pon(g->t, " {");
    sentencias(g, 2, entre(1, 4));
    if (moneda(50)) {
        pon(g->t, " } if");
    } else {
        pon(g->t, " } {");
        sentencias(g, 2, entre(0, 3));
        pon(g->t, " } ifelse");
    }
}

/* Un programa: texto PostScript de una función de 2 entradas en [0, LADO]^2 y NSAL salidas en [0, 1). */
static void programa(texto *t) {
    gen g = {.t = t};
    int tipo = entre(0, 10);
    pon(t, "{");
    if (tipo <= 2) {
        /* Mandelbrot: cx cy n x y */
        pon(t, " exch %g mul -2 add exch %g mul -1.5 add 0 0 0", 3.0 / LADO, 3.0 / LADO);
        g.S = 5;
        int nb = moneda(30) ? entre(60, 300) : entre(2, 40);
        bool anid = moneda(50), tr = moneda(30), mezcla = moneda(30);
        int k0 = tr ? nb / 2 : nb, forma[3] = {entre(0, 2), entre(0, 1), entre(0, 1)};
        for (int i = 0; i < nb; i++) {
            if (mezcla) forma[entre(0, 2)] = entre(0, 1);
            paso_mandel(&g, forma, anid, 4.0,
                        tr && i >= k0 ? " 2 copy 37 mul sin exch 41 mul sin mul 0.97 gt { exch pop 100 exch } if" : "");
            if (moneda(mezcla ? 4 : 0)) sentencia(&g, 1);
        }
        pon(t, " pop pop 3 1 roll pop pop %d div dup dup mul 1 index sqrt", nb);
    } else if (tipo == 3) {
        /* cadena de mod: x y enteros; y' = (a2 y^2 + a1 y + b1 x + k) mod D */
        int D = entre(2, 1000), a2 = entre(-3, 3), a1 = entre(-9, 9), b1 = entre(-9, 9), k = entre(-50, 50);
        if (moneda(50)) { a2 = abs(a2); a1 = abs(a1); b1 = abs(b1); k = abs(k); }   /* dividendos >= 0 */
        pon(t, " %d mul cvi exch %d mul cvi exch", entre(1, 40), entre(1, 40));
        int n = entre(16, 60), forma = entre(0, 2);
        for (int i = 0; i < n; i++) {
            if (forma == 0)
                pon(t, " dup dup mul %d mul 1 index %d mul add 2 index %d mul add", a2, a1, b1);
            else if (forma == 1)
                pon(t, " dup dup mul 2 index %d mul add", b1);   /* y^2 + b1 x */
            else
                pon(t, " dup %d mul 2 index %d mul add", a1, b1);   /* a1 y + b1 x */
            pon(t, " %d add %d mod 3 -1 roll pop", k, D);
        }
        pon(t, " 2 copy add %d div", D);
    } else if (tipo == 10) {
        programa_orbita(&g);
    } else {
        /* estado genérico de S huecos y bloques repetidos con periodo 1 a 3 */
        int S = entre(3, 6);
        pon(t, " %g mul exch %g mul", 1.0 / LADO * entre(1, 8), 1.0 / LADO * entre(1, 8));
        for (g.S = 2; g.S < S; g.S++) {
            bool bo = moneda(25);
            pon(t, " %d index %s", hueco_de(&g, false), bo ? "0.5 gt" : moneda(50) ? "0.5 mul" : "1 add");
            for (int k = g.S; k > 0; k--) g.b[k] = g.b[k - 1];
            g.b[0] = bo;
        }
        g.extra = 0;
        bool todos_num = hueco_de(&g, true) < 0;
        texto bl[3] = {{0}, {0}, {0}};
        int P = entre(1, 3);
        for (int p = 0; p < P; p++) {
            gen gb = g;
            gb.t = &bl[p];
            bloque(&gb);
        }
        bool sube = moneda(10);
        int nb = moneda(20) ? entre(40, 200) : entre(2, 16);
        for (int i = 0; i < nb; i++) {
            pon(t, "%s", bl[i % P].b ? bl[i % P].b : "");
            t->mal |= bl[i % P].mal;
            if (sube && todos_num && moneda(30)) {
                /* altura variable: legal (solo crece, como mucho una vez por bloque) */
                gen gs = g;
                cond(&gs, 1);
                pon(t, " { %d index } if", entre(0, g.S - 1));
            }
            if (moneda(5)) sentencia(&g, 1);
        }
        for (int p = 0; p < 3; p++) free(bl[p].b);
        /* las salidas son números */
        for (int k = 0; k < NSAL; k++) {
            if (!g.b[k]) continue;
            pon(t, " %d index { 0.25 } { 0.75 } ifelse", k);
            g.extra++;
            a_hueco(&g, k);
            g.b[k] = false;
        }
    }
    /* cada una de las tres salidas: fracción de |x|·0,618..., que conserva los bits bajos de x */
    for (int s = 0; s < NSAL; s++) pon(t, " abs 0.6180339887 mul dup floor sub %d 1 roll", NSAL);
    pon(t, " }");
}

/* ---- referencia: código de bytes plano (if/ifelse con saltos), sin bloques repetidos ---- */

static bool plano(bp_ps_prog *p, const ps_ast_node *it, int n) {
    for (int i = 0; i < n; i++) {
        if (it[i].kind != PS_AST_PROC) {
            if (!emit_straight_item(p, &it[i])) return false;
            continue;
        }
        if (i + 1 < n && it[i + 1].kind == PS_AST_OP && it[i + 1].u.op == PS_OP_IF) {
            int jz = p->code_len;
            if (!bc_emit(p, (bc_insn){BC_JZ, {.target = 0}}) || !plano(p, it[i].u.items, it[i].len))
                return false;
            p->code[jz].u.target = p->code_len;
            i++;
            continue;
        }
        if (i + 2 < n && it[i + 1].kind == PS_AST_PROC && it[i + 2].kind == PS_AST_OP && it[i + 2].u.op == PS_OP_IFELSE) {
            int jz = p->code_len;
            if (!bc_emit(p, (bc_insn){BC_JZ, {.target = 0}}) || !plano(p, it[i].u.items, it[i].len))
                return false;
            int jmp = p->code_len;
            if (!bc_emit(p, (bc_insn){BC_JMP, {.target = 0}})) return false;
            p->code[jz].u.target = p->code_len;
            if (!plano(p, it[i + 1].u.items, it[i + 1].len)) return false;
            p->code[jmp].u.target = p->code_len;
            i += 2;
            continue;
        }
        return false;
    }
    return true;
}

/* ---- PDF de una página con un sombreado tipo 1 de la función ---- */

static uint8_t *pdf_de(const texto *f, size_t *len) {
    texto b = {0};
    size_t off[6];
    pon(&b, "%%PDF-1.4\n");
    off[0] = b.n; pon(&b, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    off[1] = b.n; pon(&b, "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");
    off[2] = b.n; pon(&b, "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R"
                         " /Resources << /Shading << /S1 5 0 R >> >> >>\nendobj\n", LADO, LADO);
    off[3] = b.n; pon(&b, "4 0 obj\n<< /Length 6 >>\nstream\n/S1 sh\nendstream\nendobj\n");
    off[4] = b.n; pon(&b, "5 0 obj\n<< /ShadingType 1 /ColorSpace /DeviceRGB /Domain [0 %d 0 %d] /Function 6 0 R >>\n"
                         "endobj\n", LADO, LADO);
    off[5] = b.n; pon(&b, "6 0 obj\n<< /FunctionType 4 /Domain [0 %d 0 %d] /Range [0 1 0 1 0 1] /Length %zu >>\n"
                         "stream\n%s\nendstream\nendobj\n", LADO, LADO, f->n, f->b);
    size_t xref = b.n;
    pon(&b, "xref\n0 7\n0000000000 65535 f \n");
    for (int i = 0; i < 6; i++) pon(&b, "%010zu 00000 n \n", off[i]);
    pon(&b, "trailer\n<< /Size 7 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xref);
    if (b.mal) { free(b.b); return NULL; }
    *len = b.n;
    return (uint8_t *)b.b;
}

/* ---- comparación ---- */

enum { R_K0, R_K0_4, R_F1, R_E1, R_MOTOR, R_MOTOR_4, R_PINTA1, R_PINTA4, N_RUTAS };
static const char *const RUTA[N_RUTAS] = {"K0 escalar", "K0 4 carriles (JIT)", "F1", "E1", "motor escalar",
                                         "motor 4 carriles", "pintado 1 hilo", "pintado 4 hilos"};
static long probados[N_RUTAS], fallidos[N_RUTAS], progs_malos[N_RUTAS];
static long progs_probados[N_RUTAS];
static bool malo_aqui[N_RUTAS], probado_aqui[N_RUTAS];
static bool verboso;

static bool igual(double a, double b) { return (a != a && b != b) || memcmp(&a, &b, sizeof(double)) == 0; }

static void anota(int ruta, bool mal, const texto *f, double u, double v, const double *ref, const double *got) {
    probados[ruta]++;
    probado_aqui[ruta] = true;
    if (!mal) return;
    fallidos[ruta]++;
    malo_aqui[ruta] = true;
    if (verboso && fallidos[ruta] <= 3) {
        printf("FALLO %s en (%g, %g): ref %.17g %.17g %.17g, ruta %.17g %.17g %.17g\n  %s\n", RUTA[ruta], u, v,
               ref[0], ref[1], ref[2], got[0], got[1], got[2], f->b);
    }
}

static bool salidas_iguales(const double *a, const double *b) {
    for (int k = 0; k < NSAL; k++)
        if (!igual(a[k], b[k])) return false;
    return true;
}

/* Puntos: centros de píxel y bordes del dominio, en grupos de 4 seguidos (como los da el sombreado). */
static void puntos(double *u, double *v) {
    for (int i = 0; i < PUNTOS; i++) {
        int q = i / 4;
        u[i] = (q % 4 == 0) ? (double)(i % 4) * LADO / 3.0 : entre(0, LADO - 1) + 0.5;
        v[i] = (q % 5 == 0) ? (double)LADO : entre(0, LADO - 1) + 0.5;
    }
}

static int fallos_internos = 0;

/* Cobertura: programas en que se ha usado cada pieza (se mira en las estructuras compiladas). */
enum { C_K0_REP, C_K0_JIT, C_F1_BRENT, C_R2_JIT, C_KP2, C_CERT, C_SOLO, C_GUARDAS, C_E1CF, C_CADENA, C_KP16, N_COB };
static const char *const COB[N_COB] = {"K0 bloques repetidos", "K0 con JIT", "F1 con Brent", "F1 con R2_JIT",
                                       "F1 con KP2_FIRM", "KP2_FIRM con certificado", "KP2_FIRM, solo contador",
                                       "KP2_FIRM con guardas",
                                       "E1 con if (E1CF)", "E1 con KP_CADENA", "E1 con KP16"};
static long cobertura[N_COB];

static void cubre(const bp_ps_prog *k0, const bp_ps_prog *f1, const bp_ps_prog *e1p) {
    bool c[N_COB] = {false};
    for (int r = 0; r < k0->repeats_len; r++) {
        c[C_K0_REP] = true;
        c[C_K0_JIT] |= k0->repeats[r].jit_mem != NULL;
    }
    for (int i = 0; f1 && i < f1->f1_n; i++) {
        const f1_seq *q = &f1->f1_seqs[i];
        c[C_F1_BRENT] |= q->n_cnt > 0 && q->n_state > 0;
#if defined(KRIPTA_R2_JIT) && BP_PS_HAVE_JIT_A64
        c[C_R2_JIT] |= q->r2_jit != NULL;
#endif
        c[C_KP2] |= q->kp2_estado == 1;
        c[C_CERT] |= q->kp2_sp > 0;
        c[C_SOLO] |= q->kp2_solo > 0;
        c[C_GUARDAS] |= q->kp2_estado == 1 && q->guardas;
    }
    if (e1p->e1) {
        c[C_E1CF] = e1p->e1->cf;
        c[C_CADENA] = e1p->e1->n_pasos > 0;
        c[C_KP16] = e1p->e1->kp16c != NULL;
    }
    for (int k = 0; k < N_COB; k++) cobertura[k] += c[k];
}

static void prueba_programa(int num) {
    texto f = {0};
    programa(&f);
    size_t len = 0;
    uint8_t *pdf = f.mal ? NULL : pdf_de(&f, &len);
    char err[128] = "";
    bp_doc *doc = pdf ? bp_open_memory(pdf, len, err, sizeof(err)) : NULL;
    if (!doc) { printf("programa %d: no se abre (%s)\n", num, err); fallos_internos++; free(pdf); free(f.b); return; }
    bp_arena ar;
    bp_arena_init(&ar, 0);
    bp_val *fv = bp_load_obj(doc, &ar, 6);
    bp_ps_func *fn = fv ? bp_func_compile(doc, &ar, fv) : NULL;
    ps_ast_node root;
    ps_ast_arena ast = {0};
    ps_ast_scratch scr = {0};
    bool ok_ast = ps_parse_program((const uint8_t *)f.b, f.n, &root, &ast, &scr);
    free(scr.items);
    bp_ps_prog *ref = (bp_ps_prog *)calloc(1, sizeof(bp_ps_prog));
    bp_ps_prog *k0 = (bp_ps_prog *)calloc(1, sizeof(bp_ps_prog));
    bp_ps_prog *e1p = (bp_ps_prog *)calloc(1, sizeof(bp_ps_prog));
    if (!fn || !ok_ast || !ref || !k0 || !e1p || !plano(ref, root.u.items, root.len) ||
        !plano(e1p, root.u.items, root.len) || !compile_proc_items(k0, root.u.items, root.len, 0)) {
        printf("programa %d: no compila\n  %s\n", num, f.b);
        fallos_internos++;
        ps_prog_free(ref); ps_prog_free(k0); ps_prog_free(e1p); bp_func_free(fn); ps_ast_arena_free(&ast);
        bp_arena_free(&ar); bp_close(doc); free(pdf); free(f.b);
        return;
    }
    bp_ps_prog *f1 = f1_compile(&root);
    e1p->e1 = e1_from_ast(&root, fn);
    ps_ast_arena_free(&ast);

    bp_ps_func fr = *fn, fk = *fn, ff = *fn, fe = *fn;
    fr.u.t4.prog = ref;
    fk.u.t4.prog = k0;
    ff.u.t4.prog = f1;
    fe.u.t4.prog = e1p;

    double u[PUNTOS], v[PUNTOS], o_ref[PUNTOS][NSAL];
    puntos(u, v);
    for (int i = 0; i < PUNTOS; i++) {
        double in[2] = {u[i], v[i]};
        bp_func_eval(&fr, in, 2, o_ref[i], NSAL);
    }
    for (int i = 0; i < PUNTOS; i++) {
        double in[2] = {u[i], v[i]}, o[NSAL];
        bp_func_eval(&fk, in, 2, o, NSAL);
        anota(R_K0, !salidas_iguales(o_ref[i], o), &f, u[i], v[i], o_ref[i], o);
        bp_func_eval(fn, in, 2, o, NSAL);
        anota(R_MOTOR, !salidas_iguales(o_ref[i], o), &f, u[i], v[i], o_ref[i], o);
    }
    for (int i = 0; i < PUNTOS; i += 4) {
        double in4[2][4], o4[NSAL][4];
        for (int l = 0; l < 4; l++) { in4[0][l] = u[i + l]; in4[1][l] = v[i + l]; }
        for (int vez = 0; vez < 2; vez++) {
            bp_func_eval4(vez ? fn : &fk, (const double (*)[4])in4, 2, o4, NSAL);
            for (int l = 0; l < 4; l++) {
                double o[NSAL];
                for (int k = 0; k < NSAL; k++) o[k] = o4[k][l];
                anota(vez ? R_MOTOR_4 : R_K0_4, !salidas_iguales(o_ref[i + l], o), &f, u[i + l], v[i + l], o_ref[i + l], o);
            }
        }
    }
    double o_b[PUNTOS * NSAL];
    if (f1) {
        f1_ws ws = {0};
        f1_lanes *L = (f1_lanes *)malloc(sizeof(f1_lanes));
        ws.stk = (double *)malloc((size_t)F1_CHUNK * BP_PS_STACK_MAX * sizeof(double));
        ws.isb = (uint8_t *)malloc((size_t)F1_CHUNK * BP_PS_STACK_MAX);
        if (L && ws.stk && ws.isb && f1_eval_batch(&ff, PUNTOS, u, v, o_b, NSAL, &ws, L)) {
            for (int i = 0; i < PUNTOS; i++)
                anota(R_F1, !salidas_iguales(o_ref[i], &o_b[i * NSAL]), &f, u[i], v[i], o_ref[i], &o_b[i * NSAL]);
        } else {
            printf("programa %d: F1 no evalúa\n", num);
            fallos_internos++;
        }
        free(L); free(ws.stk); free(ws.isb); free(ws.reg);
    }
    if (e1p->e1) {
        e1_ws w;
        if (e1_ws_init(&w, e1p->e1) && e1_eval_batch(&fe, PUNTOS, u, v, o_b, NSAL, &w)) {
            for (int i = 0; i < PUNTOS; i++)
                anota(R_E1, !salidas_iguales(o_ref[i], &o_b[i * NSAL]), &f, u[i], v[i], o_ref[i], &o_b[i * NSAL]);
        } else {
            printf("programa %d: E1 no evalúa\n", num);
            fallos_internos++;
        }
        e1_ws_free(&w);
    }

    cubre(k0, f1, e1p);

    /* motor completo: el sombreado entero frente a los mismos píxeles pintados uno a uno con la referencia */
    if (num % 4 == 0) {
        float *s_ref = (float *)malloc((size_t)LADO * LADO * 4 * sizeof(float));
        float *s_mot = (float *)malloc((size_t)LADO * LADO * 4 * sizeof(float));
        bp_val *sh = bp_load_obj(doc, &ar, 5);
        bp_mat ctm = {1.0, 0.0, 0.0, -1.0, 0.0, (double)LADO};
        if (s_ref && s_mot && sh) {
            for (int i = 0; i < LADO * LADO * 4; i++) s_ref[i] = 1.0f;
            bp_surface sr = {LADO, LADO, s_ref, false, NULL, 0.0f};
            sh_type1_ctx c;
            memset(&c, 0, sizeof(c));
            c.surf = &sr;
            c.clip_w = c.clip_h = LADO;
            c.alpha = 1.0f;
            c.bm = BP_BM_NORMAL;
            c.cs_kind = SH_CS_RGB;
            c.dom[1] = c.dom[3] = LADO;
            c.n_funcs = 1;
            c.funcs[0] = &fr;
            if (!bp_mat_invert(ctm, &c.inv)) fallos_internos++;
            for (int py = 0; py < LADO; py++)
                for (int px = 0; px < LADO; px++) render_sh1_scalar_pixel(&c, py, px, true, true, NSAL);
            for (int hilos = 1; hilos <= 4; hilos += 3) {
                for (int i = 0; i < LADO * LADO * 4; i++) s_mot[i] = 1.0f;
                bp_surface sm = {LADO, LADO, s_mot, false, NULL, 0.0f};
                int rc = bp_render_shading_type1(doc, &ar, sh, ctm, NULL, 0, 0, 1.0f, BP_BM_NORMAL, &sm, hilos);
                int ruta = hilos == 1 ? R_PINTA1 : R_PINTA4;
                probados[ruta]++;
                probado_aqui[ruta] = true;
                if (rc != 0 || memcmp(s_ref, s_mot, (size_t)LADO * LADO * 4 * sizeof(float)) != 0) {
                    fallidos[ruta]++;
                    malo_aqui[ruta] = true;
                    if (verboso && fallidos[ruta] <= 3) printf("FALLO %s, programa %d\n  %s\n", RUTA[ruta], num, f.b);
                }
            }
        } else {
            fallos_internos++;
        }
        free(s_ref);
        free(s_mot);
    }
    ps_prog_free(ref);
    ps_prog_free(k0);
    ps_prog_free(e1p);
    ps_prog_free(f1);
    bp_func_free(fn);
    bp_arena_free(&ar);
    bp_close(doc);
    free(pdf);
    free(f.b);
}

/* El certificado de órbita interior por separado: donde dice que sí, se dan muchas más vueltas desde el estado y desde el
 * centro que devuelve, y ni se deja de cumplir el paso ni salta la trampa (con los senos del intérprete). */
static void prueba_ciclos(int n) {
#if KP2F_OK
    long dados = 0, con_trampa = 0, malos = 0;
    for (int i = 0; i < n; i++) {
        orbita o = orbita_al_azar();
        kp2_ctx c;
        memset(&c, 0, sizeof(c));
        c.cert = true;
        c.p.trap = moneda(70);
        c.p.dyx = 1;
        c.p.cu = c.p.cv = -1;
        c.p.rad = o.rad;
        c.p.k2 = 2.0;
        c.p.tr_k[0] = o.ky;
        c.p.tr_k[1] = o.kx;
        c.p.tlim = o.u - 1e-7;
        c.p.tsgn = c.p.tlim > 0.0;
        if (o.u < 0.0) c.p.trap = 0;   /* los tramos con trampa solo admiten umbrales >= 0 */
        c.d2max = kp2_d2max(&c.p, NULL);
        /* X es la parte imaginaria e Y la real */
        double x = moneda(50) ? 0.0 : real(-1.5, 1.5), y = moneda(50) ? 0.0 : real(-1.5, 1.5);
        bool vivo = true;
        for (int k = entre(0, 1500); vivo && k > 0; k--) vivo = kp2_vuelta(&c.p, &x, &y, o.cy, o.cx);
        double xc = x, yc = y;
        if (!vivo || !kp2_certificado(&c, &xc, &yc, o.cy, o.cx, azar())) continue;
        dados++;
        con_trampa += c.p.trap;
        double z[2][2] = {{x, y}, {xc, yc}};
        bool ok = true;
        for (int k = 0; ok && k < 3000; k++) {
            for (int j = 0; j < 2; j++) {
                ok = ok && !(c.p.trap && sin(z[j][0] * o.ky * BP_PS_DEG_TO_RAD) * sin(z[j][1] * o.kx * BP_PS_DEG_TO_RAD) > o.u) &&
                     kp2_vuelta(&c.p, &z[j][0], &z[j][1], o.cy, o.cx);
            }
        }
        malos += !ok;
        if (!ok && verboso) printf("FALLO certificado: c (%.17g, %.17g) z (%.17g, %.17g) trampa %d %g %g %.17g rad %.17g\n",
                                   o.cx, o.cy, y, x, c.p.trap, o.kx, o.ky, o.u, o.rad);
    }
    printf("certificado de órbita: %d estados, %ld certificados (%ld con trampa), %ld falsos\n", n, dados, con_trampa, malos);
    if (malos || dados == 0) fallos_internos++;
#else
    (void)n;
#endif
}

int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 3000;
    g_azar = argc > 2 ? strtoull(argv[2], NULL, 10) : 20261222u;
    if (g_azar == 0) g_azar = 1;
    verboso = argc > 3;
    for (int i = 0; i < n; i++) {
        memset(malo_aqui, 0, sizeof(malo_aqui));
        memset(probado_aqui, 0, sizeof(probado_aqui));
        prueba_programa(i);
        for (int r = 0; r < N_RUTAS; r++) {
            progs_malos[r] += malo_aqui[r];
            progs_probados[r] += probado_aqui[r];
        }
    }
    prueba_ciclos(10 * n);
    long total = 0;
    for (int r = 0; r < N_RUTAS; r++) {
        printf("%-20s %5ld programas, %7ld comparaciones: %6ld distintas en %ld programas\n", RUTA[r],
               progs_probados[r], probados[r], fallidos[r], progs_malos[r]);
        total += fallidos[r];
    }
    for (int k = 0; k < N_COB; k++) printf("cobertura: %-22s %5ld programas\n", COB[k], cobertura[k]);
    printf("tipo4_diferencial: %d programas, %s\n", n, (total || fallos_internos) ? "FALLA" : "ok");
    return (total || fallos_internos) ? 1 : 0;
}
