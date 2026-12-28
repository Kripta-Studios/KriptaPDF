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
 *    R2_JIT, KP2_FIRM, también sin memoria para él) y E1 (E1CF, KP_CADENA, KP16), y la función tal como la compila el motor;
 *  - y por el motor completo (bp_render_shading_type1 con 1 y con 4 hilos) frente a los mismos píxeles pintados
 *    uno a uno con la referencia.
 * Aparte, prueba_familia pinta por la ruta directa y por F1 pasos cuadráticos a trozos al azar (abs, signos, orden y
 * coeficiente), y prueba_ciclos y prueba_interior llaman a los certificados de órbita interior con estados al azar y
 * comprueban, dando las vueltas, todo lo que afirman.
 * Las salidas deben ser idénticas bit a bit (dos NaN cuentan como iguales). Uso: kripta_tipo4_diferencial
 * [PROGRAMAS [SEMILLA [-v]]]; sale con 0 si no hay ninguna diferencia. */
#include "bp_ps.c"
#include "nivel.h"
#include "falla_memoria.h"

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

/* La fila py, de w píxeles, uno a uno. */
static void punto_a_punto(const sh_type1_ctx *c, int py, int w) {
    const sh1_fila f = sh1_fila_de(c, py);
    for (int px = 0; px < w; px++) render_sh1_scalar_pixel(c, &f, py, px, true, true, NSAL);
}

static int fallos_internos = 0;
static long sin_mesa = 0; /* programas en que a KP2_FIRM le ha faltado la memoria */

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
#if defined(KRIPTA_R2_JIT) && BP_PS_HAVE_JIT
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
#if FALLA_MEMORIA
        if (L && ws.stk && ws.isb && ws.kp2) { /* sin la mesa de KP2_FIRM sigue F2 */
            free(ws.kp2);
            ws.kp2 = NULL;
            cuenta = cual = 0;
            activo = 1;
            const bool bien = f1_eval_batch(&ff, PUNTOS, u, v, o_b, NSAL, &ws, L);
            activo = 0;
            sin_mesa += cuenta > 0;
            if (!bien) fallos_internos++;
            for (int i = 0; bien && i < PUNTOS; i++)
                anota(R_F1, !salidas_iguales(o_ref[i], &o_b[i * NSAL]), &f, u[i], v[i], o_ref[i], &o_b[i * NSAL]);
        }
#endif
        free(L); free(ws.stk); free(ws.isb); free(ws.reg); free(ws.kp2);
    }
    if (e1p->e1) {
        e1_ws w;
        if (e1_ws_init_n(&w, e1p->e1, e1p->e1->lanes) && e1_eval_batch(&fe, PUNTOS, u, v, o_b, NSAL, &w)) {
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
            c.sh_mat = bp_mat_identity();
            if (!sh1_geometria(&c, ctm)) fallos_internos++;
            for (int py = 0; py < LADO; py++) punto_a_punto(&c, py, LADO);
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

#if KP2F_OK
/* Un paso cualquiera de los de kp2_plan: abs, neg, orden y coeficiente. */
static void signos_al_azar(kp2_plan *p) {
    const uint64_t bit = 1ull << 63;
    p->mx = moneda(50) ? bit : 0;
    p->my = moneda(50) ? bit : 0;
    p->da = moneda(50) ? bit : 0;
    p->dn = moneda(30) ? bit : 0;
    p->dyx = moneda(50);
    p->orden = moneda(60) ? 0 : entre(1, 2);
    p->k2 = (moneda(50) ? 1.0 : -1.0) * (moneda(20) ? 2.0 : real(1.5, 2.5));
    p->simple = !(p->mx | p->my | p->da | p->dn) && p->orden == 0;
}
#endif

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
        c.p.simple = true;
        if (i & 1) signos_al_azar(&c.p);
        c.p.kap = fmax(1.0, 0.5 * fabs(c.p.k2));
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
        if (!vivo || !kp2_certificado(&c, &xc, &yc, o.cy, o.cx, azar(), KP2_QMAX)) continue;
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

#if KP2F_OK
/* Ciclo 0,-1: la trampa cos(90 X) cos(180 Y) > 1/4 salta solo en la fase par.
 * En la impar no puede darse por cerrada: falta la fase siguiente. Con seno en X nunca salta. */
static void prueba_fases(void) {
    kp2_plan p = {.rad = 4, .dyx = 1, .k2 = 2};
    kp2_plan t = {.tr_k = {90, 180}, .tr_off = {90, 90}, .tlim = 0.25 - 1e-7, .tsgn = 1};
    double cu[9] = {0}, cv[9] = {0};
    int8_t res[9];
    for (int s = -1; s <= 1; s += 2) {
        p.dyx = s > 0;
        p.k2 = 2.0 * s;
        for (int i = 0; i < 9; i++) cv[i] = -s;
        for (int n = 64; n <= 65; n++) for (int coseno = 0; coseno < 2; coseno++) {
            t.tr_off[0] = coseno ? 90 : 0;
            kp3_decidir(&p, &t, (uint64_t)n, 9, cu, cv, res);
            int esperado = coseno ? (n & 1 ? 0 : -1) : 1;
            for (int i = 0; i < 9; i++) if (res[i] != esperado) fallos_internos++;
        }
    }
    /* Con c=-0,8+0,2i el multiplicador del ciclo es 4(c+1) y su módulo supera 1. */
    cu[0] = 0.2; cv[0] = -0.8;
    kp3_decidir(&p, &t, 512, 1, cu, cv, res);
    if (res[0]) fallos_internos++;
    /* Fijo 1/4 de c=3/16: el producto es cos(45 grados) y la trampa salta ya. */
    cu[0] = 0; cv[0] = 3.0 / 16;
    double x = 0, y = 0.25;
    kp3_revisar(&p, &t, 0, 1, cu, cv, &x, &y, res);
    if (res[0] != -1) fallos_internos++;
}

/* Frontera de los dos certificados. Construir c desde el multiplicador, a ambos lados de los
 * límites de cálculo y de prueba. Verificar los aceptados desde c con raíces, sin el polinomio W.
 * Las colas de 1 a 8 puntos en ambos sentidos prueban también la última lectura y escritura. */
static void prueba_limites(int series) {
    enum { N = 72 };
    double cu[N], cv[N];
    uint8_t si[N + 1];
    long puntos = 0, dentro[2] = {0}, malos = 0;
    for (int p = 0; p < 2; p++) for (int s = -1; s <= 1; s += 2) for (int j = 0; j < series; j++) {
        int n = N - j % 8;
        memset(si, 2, sizeof(si));
        for (int i = 0; i < n; i++) {
            double b = p ? 0x1p-12 : 0x1p-13;
            double l = 1.0 - b * (1.0 + ((i % 9) - 2) * (1.0 / 256.0));
            if (i % 9 == 5) l = nextafter(l, (j & 1) ? 1.0 : 0.0);
            double a = (i + 0.375 * j) * (6.283185307179586 / 71.0);
            double x = l * cos(a), y = l * sin(a);
            cv[i] = s * (p ? -1.0 + x * 0.25 : x * 0.5 - (x * x - y * y) * 0.25);
            cu[i] = p ? y * 0.25 : (1.0 - x) * y * 0.5;
        }
        kp3_dentro(s, KP3_L1, KP3_L2, n, cu, cv, si);
        if (si[n] != 2) malos++;
        for (int i = 0; i < n; i++) {
            puntos++;
            if (si[i] > 1) malos++;
            if (!si[i]) continue;
            dentro[p]++;
            long double x = (long double)s * cv[i], y = cu[i], a = 1 - 4 * x;
            long double m = hypotl(a, 4 * y);
            long double l1 = 1 + m - sqrtl(2 * fmaxl(0, m + a)), l2 = 4 * hypotl(1 + x, y);
            if (!(l1 <= (1 - 0x1p-13L) * (1 - 0x1p-13L) || l2 <= 1 - 0x1p-12L)) malos++;
        }
    }
    printf("límites de interior: %ld puntos, %ld + %ld aceptados, %ld fallos\n", puntos, dentro[0], dentro[1], malos);
    if (!dentro[0] || !dentro[1] || dentro[0] + dentro[1] >= puntos || malos) fallos_internos++;
}

/* Tramos cuadráticos sobre las dos entradas, con ambas orientaciones, distinto signo del producto, estado no nulo,
 * radio variable y trampas antes del paso. Se ve el contador entero en el color. Los tramos incompatibles deben
 * volver a la ruta general. Se comparan las salidas de la ruta directa con el código plano, sin F1. */
static void prueba_directa(int n) {
    long vistos = 0, trampas = 0, rechazados = 0, puntos = 0, malos = 0;
    /* Dos cotas inferiores negativas de Taylor no justifican activar la trampa cerca de ceros simultáneos. */
    kp2_plan t = {0};
    t.tr_k[0] = t.tr_k[1] = 90.0;
    t.tlim = 1e-7;
    t.tsgn = 1;
    kp2_plan p0 = {.rad = 4, .dyx = 1, .k2 = 2};
    double cu = 0x1p-22, cv = 0x1p-22;
    int8_t res = 0;
    kp3_decidir(&p0, &t, 512, 1, &cu, &cv, &res);
    if (res < 0) fallos_internos++;
    for (int j = 0; j < n; j++) {
        int caso = j % 13, s = moneda(50) ? 1 : -1;
        double k = (caso == 4 ? -2.0 : 2.0) * s;
        double rad = caso == 5 ? nextafter(4.0, 0.0) : caso == 6 ? real(3, 100) : 4.0;
        int nt = caso >= 10 ? caso - 7 : (caso == 0 || caso == 4 || caso == 7) ? 1 : 2;
        int cnt = entre(-17, 29), d = moneda(50) ? 3 : -2, total = 0;
        double y0 = caso == 3 ? real(-1.5, 1.5) : 0.0, x0 = caso == 3 ? real(-1.5, 1.5) : 0.0;
        if (caso == 8) k = nextafter(k, 0.0);
        texto f = {0};
        pon(&f, "{ %d %.17g %.17g", cnt, y0, x0);
        for (int h = 0; h < nt; h++) {
            int reps = h == 0 && caso < 4 ? entre(96, 512) : entre(17, 65);
            total += reps;
            double a = real(-20000, 20000), b = real(-20000, 20000);
            double um = caso == 1 ? 2e-7 : real(0.01, 0.99);
            const char *fx = moneda(50) ? "cos" : "sin", *fy = moneda(50) ? "cos" : "sin";
            for (int r = 0; r < reps; r++) {
                if (h > 0) pon(&f, " 2 copy %.17g mul %s exch %.17g mul %s mul %.17g gt { exch pop %d exch } if",
                               a, fx, b, fy, um, caso == 9 ? 0 : 12);
                pon(&f, " 2 copy dup mul exch dup mul add %.17g lt { 2 copy mul %.17g mul 3 1 roll"
                        " dup mul exch dup mul %ssub 4 index add exch 3 index add 3 2 roll %d add 3 1 roll } if",
                    rad, k, s > 0 ? "exch " : "", d);
            }
        }
        if (caso == 7) pon(&f, " pop exch pop 3 1 roll pop pop dup dup }");
        else pon(&f, " pop pop 3 1 roll pop pop %d sub %d div %d div dup dup }", cnt, d, total);
        ps_ast_arena ast = {0};
        ps_ast_scratch scr = {0};
        ps_ast_node root;
        bool ok = !f.mal && ps_parse_program((const uint8_t *)f.b, f.n, &root, &ast, &scr);
        bp_ps_prog *ref = (bp_ps_prog *)calloc(1, sizeof(*ref));
        bp_ps_prog *prog = ok ? f1_compile(&root) : NULL;
        ok = ok && ref && prog && plano(ref, root.u.items, root.len);
        free(scr.items);
        ps_ast_arena_free(&ast);
        double dom[4] = {-2.0, 2.0, 2.0, -2.0}, rango[6] = {0, 1, 0, 1, 1, 0};
        bp_ps_func fn = {.kind = BP_FUNC_TYPE4, .n_in = 2, .n_out = NSAL, .domain = dom, .range = rango};
        fn.u.t4.prog = prog;
        bp_ps_func fr = fn;
        fr.u.t4.prog = ref;
        float pix[PUNTOS * 4], esp[PUNTOS * 4];
        bp_surface sm = {PUNTOS, 1, pix, false, NULL, 0.0f}, sr = {PUNTOS, 1, esp, false, NULL, 0.0f};
        sh_type1_ctx ctx = {.surf = &sm, .cs_kind = SH_CS_RGB, .n_funcs = 1, .funcs = {&fn}, .alpha = 1.0f,
                            .bm = BP_BM_NORMAL, .f1 = true};
        kp3_plan *P = ok ? kp3_nuevo(&ctx) : NULL;
        if (!ok || ((P != NULL) != (caso < 7 || caso == 8))) {
            if (verboso) printf("FALLO plan %d caso %d ok %d tramos %d admitido %d\n", j, caso, ok,
                                prog ? prog->f1_n : 0, P != NULL);
            fallos_internos++;
        }
        if (P) {
            vistos++;
            trampas += P->trampa != NULL;
            kp3_lote *lote = kp3_tomar(P);
            lote->n = PUNTOS - j % 17;
            for (int i = 0; i < PUNTOS * 4; i++) pix[i] = esp[i] = 1.0f;
            for (int i = 0; i < lote->n; i++) {
                double a = real(-3.15, 3.15), l = nextafter(1.0 - 0x1p-11, moneda(50) ? 0.0 : 1.0);
                double x = l * cos(a), y = l * sin(a);
                double u = real(-2.5, 2.5), v = real(-2.5, 2.5);
                switch (i % 8) {
                    case 0: u = nextafter(0.25, i & 8 ? 0.0 : 1.0); v = 0.0; break;
                    case 1: u = nextafter(-0.75, i & 8 ? -1.0 : 0.0); v = 0.0; break;
                    case 2: u = x * 0.5 - (x * x - y * y) * 0.25; v = (1.0 - x) * y * 0.5; break;
                    case 3: u = -1.0 + x * 0.25; v = y * 0.25; break;
                    case 4: u = 0.0; v = 0.5; break;
                    case 5: u = real(-0.5, 0.25); v = real(-0.3, 0.3); break;
                    case 6: u = -1.0; v = 0.0; break;
                }
                double in[2] = {s * u, v}, out[NSAL];
                bp_func_eval(&fr, in, 2, out, NSAL);
                uint8_t mask = i % 7 ? 255 : 127;
                sh_write_pixel(&sr, i, (float)out[0], (float)out[1], (float)out[2], mask, true, 1.0f, BP_BM_NORMAL);
                lote->u[0][i] = in[0];
                lote->u[1][i] = in[1];
                lote->pt[i] = (f1_pt){i, mask};
            }
            int np = lote->n;
            kp3_pintar(P, lote);
            kp3_devolver(P, lote);
            /* Se ha pasado un único lote de puntos sueltos. Si queda un resto, completar la segunda
             * pasada como en kp3_pagina, con una sola tarea para ese lote. */
            if (P->resto) {
                P->tarea = &P->resto;
                kp3_trozo2(P, 0);
                P->tarea = NULL;
                P->resto = NULL;
                P->aplazados = 0;
            }
            puntos += np;
            for (int i = 0; i < np; i++) if (memcmp(esp + i * 4, pix + i * 4, 4 * sizeof(float))) {
                if (verboso && malos < 3) printf("FALLO directo %d caso %d, punto %d: %.9g != %.9g\n", j, caso, i,
                                                 esp[i * 4], pix[i * 4]);
                malos++;
            }
        } else rechazados++;
        /* Una fila oblicua, con máscara, /Domain invertido en un eje y cola de menos de cuatro puntos. Al
         * rechazar el plan se verifica también el camino al que se vuelve. Son valores diádicos para que
         * incrementar u y v en el grupo de cuatro dé las coordenadas del cálculo escalar bit a bit. */
        if (ok) {
            uint8_t mask[PUNTOS];
            for (int i = 0; i < PUNTOS; i++) mask[i] = i % 11 == 0 ? 0 : i % 5 == 0 ? 97 : 255;
            for (int i = 0; i < PUNTOS * 4; i++) pix[i] = esp[i] = 1.0f;
            sm.w = sr.w = PUNTOS - 3;
            ctx.inv = (bp_mat){1.0 / 16, -1.0 / 32, 1.0 / 8, 1.0, -2.0, 0.5};
            sh1_pasos(&ctx);
            ctx.dom[0] = ctx.dom[2] = -1.875;
            ctx.dom[1] = ctx.dom[3] = 1.875;
            ctx.clip_mask = mask;
            ctx.clip_w = sm.w;
            ctx.clip_h = 1;
            sh_type1_ctx cr = ctx;
            cr.surf = &sr;
            cr.funcs[0] = &fr;
            punto_a_punto(&cr, 0, sr.w);
            if (P) kp3_pagina(P, 1);
            else if (!render_sh1_rows_f1(&ctx, 0, 1)) fallos_internos++;
            puntos += sr.w;
            for (int i = 0; i < sr.w; i++) if (memcmp(esp + i * 4, pix + i * 4, 4 * sizeof(float))) {
                if (verboso && malos < 3) printf("FALLO fila %d caso %d, punto %d: %.9g != %.9g\n", j, caso, i,
                                                 esp[i * 4], pix[i * 4]);
                malos++;
            }
        }
        kp3_liberar(P);
        ps_prog_free(prog);
        ps_prog_free(ref);
        free(f.b);
    }
    printf("paso directo: %ld planes (%ld con trampa), %ld rechazados, %ld puntos, %ld distintos\n",
           vistos, trampas, rechazados, puntos, malos);
    if (malos || !vistos || !trampas || !rechazados) fallos_internos++;
}

/* Las dos pruebas de interior que valen con abs y con cualquier coeficiente, por separado: lo que afirman se comprueba dando
 * las vueltas, con los senos del intérprete. */
static void prueba_interior(int n) {
    enum { M = 23 };
    long fijos = 0, saltan = 0, regiones = 0, malos = 0;
    kp3_region *G = (kp3_region *)malloc(sizeof(kp3_region));
    if (!G) { fallos_internos++; return; }
    for (int j = 0; j < n; j++) {
        kp2_plan p = {.rad = moneda(70) ? 4.0 : real(0.05, 9.0), .cu = -1, .cv = -1, .su = 1.0, .sv = 1.0};
        signos_al_azar(&p);
        p.kap = fmax(1.0, 0.5 * fabs(p.k2));
        static const int GRADOS[] = {37, 90, 360, 1000, 4096, 15778, 32768};
        kp2_plan t = {.tr_k = {GRADOS[entre(0, 6)], GRADOS[entre(0, 6)]}, .tr_off = {moneda(20) ? 90 : 0, 0}};
        const double um = real(0.0, 0.99);
        t.tlim = um - 1e-7;
        t.tsgn = t.tlim > 0.0;
        const bool con = moneda(60);
        const int falta = moneda(20) ? 0 : entre(1, 400), m = entre(1, M);
        double cu[M], cv[M], ix[M], iy[M], u0 = real(-0.9, 0.9), v0 = real(-0.9, 0.9), an = fabs(chico(1, 6));
        int8_t dec[M + 1];
        dec[m] = 5;
        for (int i = 0; i < m; i++) {
            cu[i] = u0 + an * real(0.0, 1.0);
            cv[i] = v0 + an * real(0.0, 1.0);
            ix[i] = iy[i] = 0.0;
            for (int k = moneda(50) ? 0 : entre(1, 200); k > 0; k--) if (!kp2_vuelta(&p, &ix[i], &iy[i], cu[i], cv[i])) break;
        }
        kp3_fijo_v(&p, con ? &t : NULL, (uint64_t)falta, m, cu, cv, ix, iy, dec, j % 4 == 0);
        malos += dec[m] != 5;
        for (int i = 0; i < m; i++) {
            if (!dec[i]) continue;
            fijos++;
            saltan += dec[i] < 0;
            double x = ix[i], y = iy[i];
            bool ok = con || dec[i] > 0;
            for (int k = 0; ok && k < 2000; k++) {
                if (con && k >= falta) {
                    double ax = x * t.tr_k[0] * BP_PS_DEG_TO_RAD, sx = t.tr_off[0] == 90.0 ? cos(ax) : sin(ax);
                    bool salta = sx * sin(y * t.tr_k[1] * BP_PS_DEG_TO_RAD) > um;
                    ok = salta == (dec[i] < 0);
                    if (dec[i] < 0) break;
                }
                ok = ok && kp2_vuelta(&p, &x, &y, cu[i], cv[i]);
            }
            malos += !ok;
        }
        /* regiones: toda la caja de c, con sus esquinas */
        double x0 = moneda(60) ? 0.0 : real(-0.7, 0.7), y0 = moneda(60) ? 0.0 : real(-0.7, 0.7), u1 = u0 + an, v1 = v0 + an;
        if (!kp3_encierra(&p, G, x0, y0, u0, u1, v0, v1, KP3_CELDAS * KP3_CELDAS)) continue;
        regiones++;
        for (int i = 0; i < 12; i++) {
            double x = x0, y = y0, u = i < 4 ? (i & 1 ? u1 : u0) : real(u0, u1), v = i < 4 ? (i & 2 ? v1 : v0) : real(v0, v1);
            bool ok = true;
            for (int k = 0; ok && k < 1500; k++) ok = kp2_vuelta(&p, &x, &y, u, v);
            malos += !ok;
        }
    }
    free(G);
    printf("interior: %ld puntos fijos (%ld en que salta la trampa), %ld regiones, %ld falsos\n",
           fijos, saltan, regiones, malos);
    if (malos || !fijos || !saltan || !regiones) fallos_internos++;
}

/* Una vuelta de la familia cuadrática a trozos escrita al azar, con la pila cx cy n x y. Deja p = ±k·x·y y q = ±(x² − y²)
 * con abs donde toque; todas las vueltas de un programa calculan lo mismo, cada una con su texto. */
typedef struct familia {
    int orden, ax, ay, ap, aq;      /* ax, ay, ap, aq: abs en x, en y, en el producto y en la resta */
    int qi, rp, rq, le;             /* resta al revés; p y q restando de c; <= en vez de < */
    double k, rad;
} familia;

static familia familia_al_azar(void) {
    familia f = {.orden = moneda(60) ? 0 : entre(1, 2), .ax = moneda(30), .ay = moneda(30), .ap = moneda(30),
                 .aq = moneda(40), .qi = moneda(50), .rp = moneda(20), .rq = moneda(20), .le = moneda(20)};
    f.k = (moneda(80) ? 1.0 : -1.0) * (moneda(20) ? 2.0 : real(1.5, 2.5));
    f.rad = moneda(75) ? 4.0 : real(0.5, 30.0);
    return f;
}

static void vuelta_familia(texto *t, const familia *f, const char *trampa) {
    static const char *const LT[] = {"%.17g lt", "%.17g ge not", "%.17g exch gt", "%.17g exch le not"};
    static const char *const LE[] = {"%.17g le", "%.17g gt not", "%.17g exch ge", "%.17g exch lt not"};
    pon(t, " %s 2 copy dup mul exch dup mul %sadd ", trampa, moneda(50) ? "exch " : "");
    pon(t, f->le ? LE[entre(0, 3)] : LT[entre(0, 3)], f->rad);
    pon(t, " { 2 copy%s exch%s", f->ay ? " abs" : "", f->ax ? " abs" : "");       /* y x */
    if (f->orden == 0) pon(t, "%s mul %.17g%s mul", moneda(50) ? " exch" : "", f->k, moneda(50) ? " exch" : "");
    else if (f->orden == 1) pon(t, " %.17g%s mul%s mul", f->k, moneda(50) ? " exch" : "", moneda(50) ? " exch" : "");
    else pon(t, " exch %.17g mul%s mul", f->k, moneda(50) ? " exch" : "");
    if (f->ap) pon(t, moneda(50) ? " abs" : " neg abs");
    pon(t, " 3 1 roll dup mul exch dup mul");                                         /* p y² x² */
    if (f->aq) pon(t, moneda(50) ? " sub abs" : " exch sub abs");
    else if (f->qi) pon(t, moneda(50) ? " sub" : " exch sub neg");
    else pon(t, moneda(50) ? " exch sub" : moneda(50) ? " sub neg" : " exch neg add");
    pon(t, f->rq ? " 4 index exch sub" : moneda(50) ? " 4 index add" : " 4 index exch add");
    pon(t, " exch 3 index%s", f->rp ? " exch sub" : " add");                          /* cx cy n x' y' */
    pon(t, " 3 %d roll %s 3 1 roll } if", moneda(50) ? -1 : 2, moneda(50) ? "1 add" : "-1 sub");
}

/* Programas de esa familia pintados por el motor directo, con uno y con cuatro hilos, por F1 y punto a punto con el código
 * plano. Ventanas de c anchas (de todo) y estrechas dentro del conjunto, donde actúan las pruebas de interior. El motor
 * directo se compara bit a bit sin kp3_horizonte. Con él (vía 3) solo pueden cambiar los puntos que escapan entre KP3_DUDA
 * y KP3_DUDA_TOPE vueltas, sin trampa en el programa; la cuenta de cada punto se saca de la primera salida. */
static void prueba_familia(int n) {
    long directos = 0, con_trampa = 0, malos = 0, dentro = 0, medias = 0;
    for (int j = 0; j < n; j++) {
        familia fa = familia_al_azar();
        int puras = moneda(70) ? entre(300, 1400) : entre(20, 300), con = moneda(35) ? entre(20, 200) : 0;
        char trampa[200];
        const double gr = moneda(50) ? 32768 : real(50, 20000);
        snprintf(trampa, sizeof(trampa), "2 copy %.17g mul sin exch %.17g mul sin mul %.17g gt { exch pop 100 exch } if",
                 gr, gr, real(0.1, 0.95));
        texto f = {0};
        if (moneda(75)) pon(&f, "{ 0 0 0");
        else pon(&f, "{ 0 %.17g %.17g", real(-0.7, 0.7), real(-0.7, 0.7));
        /* unos pocos textos distintos, repetidos, como en un fichero generado */
        texto v[6] = {{0}};
        for (int i = 0; i < 6; i++) vuelta_familia(&v[i], &fa, i < 3 ? "" : trampa);
        for (int i = 0; i < puras + con; i++) pon(&f, "%s", v[(i < puras ? 0 : 3) + entre(0, 2)].b);
        const bool vivos = moneda(25);      /* X e Y son salidas: no hay ruta directa ni certificados, solo el núcleo */
        if (vivos) pon(&f, " 0.3 mul 0.5 add exch 0.3 mul 0.5 add 5 2 roll %d div 3 1 roll pop pop }", puras + con);
        else pon(&f, " pop pop 3 1 roll pop pop dup %d div exch 2 copy sqrt 9 div 3 1 roll mul sqrt 0.01 mul }", puras + con);
        for (int i = 0; i < 6; i++) free(v[i].b);
        ps_ast_arena ast = {0};
        ps_ast_scratch scr = {0};
        ps_ast_node root;
        bool ok = !f.mal && ps_parse_program((const uint8_t *)f.b, f.n, &root, &ast, &scr);
        bp_ps_prog *ref = (bp_ps_prog *)calloc(1, sizeof(*ref)), *prog = ok ? f1_compile(&root) : NULL;
        ok = ok && ref && prog && plano(ref, root.u.items, root.len);
        free(scr.items);
        ps_ast_arena_free(&ast);
        double dom[4] = {-3.0, 3.0, -3.0, 3.0}, rango[6] = {0, 1, 0, 1, 0, 1};
        bp_ps_func fn = {.kind = BP_FUNC_TYPE4, .n_in = 2, .n_out = NSAL, .domain = dom, .range = rango};
        fn.u.t4.prog = prog;
        bp_ps_func fr = fn;
        fr.u.t4.prog = ref;
        static float pix[LADO * LADO * 4], esp[LADO * LADO * 4];
        bp_surface sm = {LADO, LADO, pix, false, NULL, 0.0f}, sr = {LADO, LADO, esp, false, NULL, 0.0f};
        /* Coordenadas diádicas, como en prueba_directa: las del grupo de cuatro son las del cálculo punto a punto. */
        const double paso = ldexp(1.0, -(moneda(50) ? entre(3, 5) : entre(6, 16)));
        const double cx = ldexp(entre(-900, 500), -10) - 12 * paso, cy = ldexp(entre(-700, 700), -10) + 12 * paso;
        sh_type1_ctx ctx = {.surf = &sm, .cs_kind = SH_CS_RGB, .n_funcs = 1, .funcs = {&fn}, .alpha = 1.0f,
                            .bm = BP_BM_NORMAL, .f1 = true, .clip_w = LADO, .clip_h = LADO, .dom = {-3.0, 3.0, -3.0, 3.0}};
        ctx.inv = (bp_mat){paso, 0.0, 0.0, -paso, cx, cy};
        sh1_pasos(&ctx);
        sh_type1_ctx cr = ctx;
        cr.surf = &sr;
        cr.funcs[0] = &fr;
        for (int i = 0; i < LADO * LADO * 4; i++) esp[i] = 1.0f;
        for (int py = 0; ok && py < LADO; py++) punto_a_punto(&cr, py, LADO);
        for (int via = vivos ? 2 : 0; ok && via < (vivos ? 3 : 4); via++) {
            for (int i = 0; i < LADO * LADO * 4; i++) pix[i] = 1.0f;
            bool sin_duda = true;
            if (via != 2) {
                kp3_plan *P = kp3_nuevo(&ctx);
                if (!P) {
                    if (verboso) printf("FALLO familia %d: sin plan (%d tramos)\n  %.400s\n", j, prog->f1_n, f.b);
                    fallos_internos++;
                    break;
                }
                directos++;
                con_trampa += P->trampa != NULL;
                if (via < 2) P->duda = 0;
                sin_duda = P->duda == 0;
                kp3_pagina(P, via ? 4 : 1);
                kp3_liberar(P);
            } else if (!render_sh1_rows_f1(&ctx, 0, LADO)) {
                fallos_internos++;
            }
            bool mal = sin_duda && memcmp(esp, pix, sizeof(pix));
            for (int i = 0; !sin_duda && i < LADO * LADO; i++) {
                if (!memcmp(esp + 4 * i, pix + 4 * i, 4 * sizeof(float))) continue;
                const double cuenta = (double)esp[4 * i] * puras;
                mal |= cuenta < KP3_DUDA - 0.5 || cuenta > KP3_DUDA_TOPE - 0.5 || cuenta > puras - 0.5;
                medias++;
            }
            if (mal) {
                if (verboso && malos < 3) printf("FALLO familia %d por la vía %d\n  %.400s\n", j, via, f.b);
                malos++;
            }
        }
        for (int i = 0; i < LADO * LADO; i++) dentro += esp[4 * i] == 1.0f;
        if (!ok) fallos_internos++;
        ps_prog_free(prog);
        ps_prog_free(ref);
        free(f.b);
    }
    printf("familia cuadrática: %ld planes (%ld con trampa), %ld puntos interiores, %ld medias, %ld imágenes distintas\n",
           directos, con_trampa, dentro, medias, malos);
    if (malos || !directos || !con_trampa || !dentro || !medias) fallos_internos++;
}
#endif

#if KP2F_OK
/* La primera vuelta incluye la inicialización, las demás comparten un solo trozo. Los blancos interiores
 * cuentan para el presupuesto de texto distinto, los que separan trozos no. Devuelve si se espera la vía corta. */
static bool frontera_texto(texto *f, int caso) {
    const char *inicio = "0 0 0";
    const char *paso = "2 copy dup mul exch dup mul add 4 lt{ 2 copy mul 2 mul 3 1 roll"
                       " dup mul exch dup mul exch sub 4 index add exch 3 index add 3 2 roll 1 add 3 1 roll}";
    const char *cola = "pop pop 3 1 roll pop pop 480 div dup dup }";
    const int limite = (int)KP3_TEXTO_NUEVO, vuelta = (int)strlen(paso) + 2;  /* con el if */
    /* 0..2 incluyen la cola con llave. 3..5 miden hasta el fin del segundo if. */
    int blancos = limite + caso % 3 - 1 - (int)strlen(inicio) - 2 * vuelta;
    if (caso < 3) blancos -= (int)strlen(cola);
    if (caso == 6) blancos = limite - (int)strlen(inicio) - vuelta - (int)strlen("{0 add}");
    if (caso == 7) blancos = 1;
    pon(f, "{%s%*s%s%s ", inicio, blancos, "", paso, caso == 6 ? "{0 add}ifelse" : "if");
    size_t segundo = f->n;
    for (int i = 1; i < 480; i++) pon(f, "%sif ", paso);
    if (caso == 7) pon(f, "dup%*spop ", 2 * limite, "");
    pon(f, "%s", cola);
    if (f->mal) return false;
    const uint8_t *b = (const uint8_t *)f->b;
    if (caso >= 3 && caso <= 5) {
        size_t usado = segundo - 2;  /* sin la primera llave ni el espacio entre trozos */
        size_t fin = kp3_fin_trozo(b, segundo + KP3_TEXTO_NUEVO - usado, segundo);
        if (fin != (caso == 3 ? segundo + (size_t)vuelta : 0)) fallos_internos++;
    }
    if (caso == 6) {
        size_t corte = 1 + KP3_TEXTO_NUEVO;  /* entre if y else */
        if (kp3_fin_trozo(b, corte, 1) != 0 || kp3_fin_trozo(b, f->n, 1) != corte + 4) fallos_internos++;
    }
    return caso < 2;
}

/* Las marcas de los trozos distintos: con formas que se parecen (un byte cambiado, un trozo quitado o añadido) y hasta las 64,
 * la primera que coincide tiene que estar siempre entre las candidatas y ser la misma que recorriéndolas todas, también con
 * el texto cortado antes de llegar a una marca. */
static void prueba_marcas(int n) {
    static uint8_t b[KP3_FORMAS][64], t[80];
    static kp3_marcas M;
    long iguales = 0, de_mas = 0, malos = 0;
    for (int j = 0; j < n; j++) {
        kp3_forma F[KP3_FORMAS];
        const int total = 1 + (int)(azar() % KP3_FORMAS), letras = 2 + (int)(azar() % 4);
        M.n = 0;
        for (int f = 0; f < total; f++) {
            size_t l = 1 + azar() % 60;
            for (size_t i = 0; i < sizeof(b[f]); i++) b[f][i] = (uint8_t)('a' + azar() % (unsigned)letras);
            if (f > 0 && azar() % 8 != 0) {
                const int o = (int)(azar() % (unsigned)f);
                memcpy(b[f], b[o], sizeof(b[f]));
                l = F[o].n;
                if (azar() % 3 != 0) b[f][azar() % l] ^= 1;
                else l = 1 + azar() % 60;
            }
            F[f] = (kp3_forma){b[f], l, f};
            kp3_marcar(&M, F, f + 1);
        }
        for (int k = 0; k < 40; k++) {
            const int o = (int)(azar() % (unsigned)total);
            memset(t, ' ', sizeof(t));
            memcpy(t, F[o].p, F[o].n);
            if (azar() % 4 == 0) t[azar() % F[o].n] ^= 1;
            const size_t resto = azar() % 3 == 0 ? 1 + azar() % 62 : sizeof(t);
            int primera = 0;
            while (primera < total && !(resto > F[primera].n && memcmp(F[primera].p, t, F[primera].n) == 0)) primera++;
            const uint64_t cand = kp3_candidatas(&M, total, t, resto);
            int f = total;
            for (uint64_t q = cand; q && f == total; q &= q - 1) {
                const int g = __builtin_ctzll(q);
                if (resto > F[g].n && memcmp(F[g].p, t, F[g].n) == 0) f = g;
                else de_mas++;
            }
            iguales += f < total;
            malos += f != primera;
        }
    }
    printf("marcas: %ld trozos reconocidos, %ld comparaciones de más, %ld distintos\n", iguales, de_mas, malos);
    if (malos || !iguales) fallos_internos++;
}

/* Funciones largas con pocos trozos distintos. La sintaxis de if, la eliminación de bloques vacíos y el texto
 * de los comentarios no deben cambiar el corte. Tras una instrucción entre dos tramos hace falta todo el plano. */
static void prueba_trozos(void) {
    long cortos = 0, puntos = 0, malos = 0;
    for (int j = 0; j < 20; j++) {
        texto f = {0};
        bool corto = false;
        if (j >= 12) corto = frontera_texto(&f, j - 12);
        else {
            pon(&f, "%% ignorar } if \r\n{");
            if (j == 1) pon(&f, "true{}if ");
            if (j == 2) pon(&f, "false{pop}if ");
            pon(&f, " 0 0 0 ");
            for (int i = 0; i < 480; i++) {
                if (j == 3) pon(&f, " 0 0 eq{}if ");
                if (j == 4) pon(&f, " true{");
                if (j == 5) pon(&f, " %% if } ifelse true {\r\n");
                if (j == 6 && i == 240) pon(&f, " pop pop 0 0 ");
                if (j == 7) pon(&f, " false{1 add}if ");
                if (j == 8) pon(&f, " 1 1 eq {dup pop} if ");
                if (j == 9) pon(&f, " 0 true{pop}if ");
                if (j == 10) pon(&f, " true { } { pop } ifelse ");
                pon(&f, " 2 copy dup mul exch dup mul add 4 lt{ 2 copy mul 2 mul 3 1 roll"
                        " dup mul exch dup mul exch sub 4 index add exch 3 index add 3 2 roll 1 add 3 1 roll");
                if (j == 11) pon(&f, " %% clase %d if\n", i % 70);
                pon(&f, i % 3 == 0 ? "}{}ifelse" : "}if");
                if (j == 4) pon(&f, "}if");
            }
            pon(&f, " pop pop 3 1 roll pop pop 480 div dup dup }");
        }
        size_t len = 0;
        uint8_t *pdf = f.mal ? NULL : pdf_de(&f, &len);
        char err[128] = "";
        bp_doc *doc = pdf ? bp_open_memory(pdf, len, err, sizeof(err)) : NULL;
        bp_arena ar;
        bp_arena_init(&ar, 0);
        bp_val *fv = doc ? bp_load_obj(doc, &ar, 6) : NULL, *sh = doc ? bp_load_obj(doc, &ar, 5) : NULL;
        bp_ps_func *fn = fv ? func_compile_modo(doc, &ar, fv, true) : NULL;
        ps_ast_arena ast = {0};
        ps_ast_scratch scr = {0};
        ps_ast_node root;
        bp_ps_prog *ref = (bp_ps_prog *)calloc(1, sizeof(*ref));
        bool ok = fn && sh && ref && ps_parse_program((const uint8_t *)f.b, f.n, &root, &ast, &scr) &&
                  plano(ref, root.u.items, root.len);
        if (ok) {
            cortos += fn->u.t4.prog->f1_sin_plano;
            if (j >= 12 && corto != fn->u.t4.prog->f1_sin_plano) {
                if (verboso) printf("FALLO frontera %d, corto esperado %d\n", j - 12, corto);
                fallos_internos++;
            }
            bp_ps_func fr = *fn;
            fr.u.t4.prog = ref;
            float pix[LADO * LADO * 4], esp[LADO * LADO * 4];
            for (int i = 0; i < LADO * LADO * 4; i++) pix[i] = esp[i] = 1.0f;
            bp_surface sm = {LADO, LADO, pix, false, NULL, 0.0f}, sr = {LADO, LADO, esp, false, NULL, 0.0f};
            bp_mat ctm = {256, 0, 0, -256, 0, LADO};
            sh_type1_ctx cr = {.surf = &sr, .cs_kind = SH_CS_RGB, .n_funcs = 1, .funcs = {&fr}, .alpha = 1.0f,
                               .bm = BP_BM_NORMAL, .dom = {0, LADO, 0, LADO}};
            cr.sh_mat = bp_mat_identity();
            if (!sh1_geometria(&cr, ctm)) fallos_internos++;
            for (int y = 0; y < LADO; y++) punto_a_punto(&cr, y, LADO);
            int rc = bp_render_shading_type1(doc, &ar, sh, ctm, NULL, 0, 0, 1.0f, BP_BM_NORMAL, &sm, 1);
            if (rc != 0 || memcmp(esp, pix, sizeof(esp))) {
                if (verboso) printf("FALLO trozos %d rc %d corto %d tramos %d, %.9g != %.9g\n", j, rc,
                                    fn->u.t4.prog->f1_sin_plano, fn->u.t4.prog->f1_n, esp[0], pix[0]);
                malos++;
            }
            puntos += LADO * LADO;
        } else {
            if (verboso) printf("FALLO preparación de trozos %d: %s\n", j, err);
            fallos_internos++;
        }
        free(scr.items);
        ps_ast_arena_free(&ast);
        bp_func_free(fn);
        ps_prog_free(ref);
        bp_arena_free(&ar);
        if (doc) bp_close(doc);
        free(pdf);
        free(f.b);
    }
    printf("lectura por trozos: %ld programas sin plano, %ld puntos, %ld imágenes distintas\n", cortos, puntos, malos);
    if (!cortos || malos) fallos_internos++;
}
#endif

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
#if KP2F_OK
    prueba_fases();
    prueba_limites(32);
    prueba_directa(13 + n / 48);
    prueba_interior(4 * n);
    prueba_familia(12 + n / 25);
    prueba_marcas(2 * n);
    prueba_trozos();
#endif
    long total = 0;
    for (int r = 0; r < N_RUTAS; r++) {
        printf("%-20s %5ld programas, %7ld comparaciones: %6ld distintas en %ld programas\n", RUTA[r],
               progs_probados[r], probados[r], fallidos[r], progs_malos[r]);
        total += fallidos[r];
    }
    for (int k = 0; k < N_COB; k++) printf("cobertura: %-22s %5ld programas\n", COB[k], cobertura[k]);
#if BP_PS_HAVE_JIT
    /* Un JIT que falla su propia comprobación se descarta sin decir nada: aquí tiene que haberse usado. */
    if (BP_PS_JIT_CPU && n >= 1000 && (cobertura[C_K0_JIT] == 0 || cobertura[C_R2_JIT] == 0)) {
        printf("FALLO: algún JIT no se ha usado nunca\n");
        fallos_internos++;
    }
#endif
    printf("KP2_FIRM sin memoria para su mesa: %ld programas\n", sin_mesa);
    if (FALLA_MEMORIA && n >= 1000 && cobertura[C_KP2] > 0 && sin_mesa == 0) fallos_internos++;
    printf("tipo4_diferencial: %d programas, %s\n", n, (total || fallos_internos) ? "FALLA" : "ok");
    return (total || fallos_internos) ? 1 : 0;
}
