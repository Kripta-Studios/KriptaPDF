/* SPDX-License-Identifier: AGPL-3.0-only */
/* kripta_a2.inc (Kripta Studios, 2026-12-19; abismo_a2): dos normalizaciones exactas del camino general.
 *
 * 1. Bézier recta. Una cúbica cuyos puntos de control están a menos de A2_TOL (1e-9 por coordenada) de sus
 *    extremos (P1 junto a P0 y P2 junto a P3; en `v` P1 es P0 y en `y` P2 es P3) la aplana bp_path_cubic en la
 *    profundidad 0 con un único bp_path_line(x3, y3): sus dos distancias a la cuerda son < 4e-9 y la planitud
 *    nunca baja de 1e-6 (se acota en [1e-6, 100]). Así que es exactamente `x3 y3 l`, sea cual sea la CTM, y se
 *    trata como tal (entra en el escalonado, en el polígono diminuto y en POLY_FILL como cualquier `l`).
 *    Coordenadas acotadas (|v| < 1e8) para que el redondeo de pt_to_seg_dist quede muy por debajo de 1e-6.
 * 2. Vértices colineales. En un subpath cerrado de 5 a 16 vértices, un vértice estrictamente entre sus dos
 *    vecinos sobre la misma vertical u horizontal (con la tolerancia de 1e-9 de la detección de rectángulos de K0)
 *    no cambia ni el relleno ni el trazo (une dos tramos de la misma recta, sin giro). Se quitan; si queda un
 *    rectángulo de ejes según la prueba de K0, se trata como el rectángulo de 4 vértices de K0 (lote de
 *    rectángulos). Si no queda un rectángulo, no se toca nada.
 * No reconoce ningún documento: son reglas sobre el path, válidas en cualquier PDF. */
#ifndef KRIPTA_A2_INC
#define KRIPTA_A2_INC

#define A2_TOL 1e-9
#define A2_MAX 1e8

static inline bool a2_acotado(double x, double y) {
    return fabs(x) < A2_MAX && fabs(y) < A2_MAX;
}

static inline bool a2_cerca(double ax, double ay, double bx, double by) {
    return fabs(ax - bx) <= A2_TOL && fabs(ay - by) <= A2_TOL && a2_acotado(ax, ay) && a2_acotado(bx, by);
}

/* a: los últimos na números del operador; (x0, y0): el punto actual. Cierto si la curva es la recta a (x3, y3)
 * que dejaría bp_path_cubic, que son siempre los dos últimos números. */
static inline bool a2_curva_recta(uint32_t op, const double *a, int na, double x0, double y0) {
    if (op == BP_OP1('c')) {
        if (na < 6) return false;
        a += na - 6;
        return a2_cerca(a[0], a[1], x0, y0) && a2_cerca(a[2], a[3], a[4], a[5]);
    }
    if (op == BP_OP1('v')) {
        if (na < 4) return false;
        a += na - 4;
        return a2_acotado(x0, y0) && a2_cerca(a[0], a[1], a[2], a[3]);
    }
    if (op == BP_OP1('y')) {
        if (na < 4) return false;
        a += na - 4;
        return a2_cerca(a[0], a[1], x0, y0) && a2_acotado(a[2], a[3]);
    }
    return false;
}

/* Lo mismo con los operandos del intérprete (todos han de ser números). */
static inline bool a2_curva_recta_ops(uint32_t op, const bp_op_val *ops, int n_ops, double x0, double y0) {
    int k = (op == BP_OP1('c')) ? 6 : 4;
    if (n_ops < k) return false;
    double a[6];
    for (int i = 0; i < k; i++) {
        const bp_op_val *o = &ops[n_ops - k + i];
        if (o->kind != TOK_NUM) return false;
        a[i] = o->u.num;
    }
    return a2_curva_recta(op, a, k, x0, y0);
}

/* El punto actual que vería bp_path_cubic, cuando se conoce sin vaciar nada: el último vértice escalonado de un
 * subpath abierto, o el punto actual de la ruta si no hay nada escalonado ni lote de rectángulos. */
static inline bool a2_punto_actual(int stag_n, bool stag_closed, const double *sx, const double *sy,
                                   int rb_len, const bp_path *path, double *x0, double *y0) {
    if (stag_n > 0) {
        if (stag_closed) return false;
        *x0 = sx[stag_n - 1];
        *y0 = sy[stag_n - 1];
        return true;
    }
    if (rb_len == 0 && path->has_cur && path->sub_len > 0) {
        *x0 = path->cur_x;
        *y0 = path->cur_y;
        return true;
    }
    return false;
}

static inline bool a2_es_curva(uint32_t op) {
#if defined(KRIPTA_A2_SOLO_RECTS) /* diagnóstico: solo la parte 2 */
    (void)op;
    return false;
#else
    return op == BP_OP1('c') || op == BP_OP1('v') || op == BP_OP1('y');
#endif
}

static inline bool a2_entre(double a, double b, double c) {
    return (a < b && b < c) || (c < b && b < a);
}

/* Quita los vértices colineales de un polígono cerrado de 5 a 16 vértices. Solo escribe (y devuelve cierto) si
 * quedan 4 que forman un rectángulo de ejes con la prueba de K0 (`h` con 4 vértices escalonados). */
static bool a2_rect_colineal(const double *xs, const double *ys, int n, double *ox, double *oy) {
#if defined(KRIPTA_A2_SOLO_CURVAS) /* diagnóstico: solo la parte 1 */
    (void)xs; (void)ys; (void)n; (void)ox; (void)oy;
    return false;
#endif
    if (n < 5 || n > 16) return false;
    double x[16], y[16];
    int m = n;
    for (int i = 0; i < n; i++) { x[i] = xs[i]; y[i] = ys[i]; }
    bool cambio = true;
    while (cambio && m > 4) {
        cambio = false;
        for (int i = 0; i < m; i++) {
            int a = (i + m - 1) % m, b = (i + 1) % m;
            bool col = (fabs(x[a] - x[i]) < 1e-9 && fabs(x[b] - x[i]) < 1e-9 && a2_entre(y[a], y[i], y[b])) ||
                       (fabs(y[a] - y[i]) < 1e-9 && fabs(y[b] - y[i]) < 1e-9 && a2_entre(x[a], x[i], x[b]));
            if (col) {
                for (int k = i; k + 1 < m; k++) { x[k] = x[k + 1]; y[k] = y[k + 1]; }
                m--;
                cambio = true;
                break;
            }
        }
    }
    if (m != 4) return false;
    bool e01_h = fabs(y[0] - y[1]) < 1e-9;
    bool e01_v = fabs(x[0] - x[1]) < 1e-9;
    bool is_rect = (e01_h && fabs(x[1] - x[2]) < 1e-9 && fabs(y[2] - y[3]) < 1e-9 && fabs(x[3] - x[0]) < 1e-9) ||
                   (e01_v && fabs(y[1] - y[2]) < 1e-9 && fabs(x[2] - x[3]) < 1e-9 && fabs(y[3] - y[0]) < 1e-9);
    if (!is_rect) return false;
    for (int i = 0; i < 4; i++) { ox[i] = x[i]; oy[i] = y[i]; }
    return true;
}

#if defined(KRIPTA_A2_DIAG)
#include <stdatomic.h>
static _Atomic long a2_n_curvas, a2_n_rects, a2_n_rects_tok, a2_n_curvas_tok;
#define A2_CUENTA(v) atomic_fetch_add_explicit(&(v), 1, memory_order_relaxed)
static void a2_informe(void) {
    fprintf(stderr, "A2_DIAG curvas_tok=%ld rects_tok=%ld curvas_interp=%ld rects_interp=%ld\n",
            (long)a2_n_curvas_tok, (long)a2_n_rects_tok, (long)a2_n_curvas, (long)a2_n_rects);
}
__attribute__((constructor)) static void a2_informe_reg(void) { atexit(a2_informe); }
#else
#define A2_CUENTA(v) ((void)0)
#endif

#endif /* KRIPTA_A2_INC */
