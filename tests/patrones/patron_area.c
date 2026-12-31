/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la media por área de los patrones de mosaico (src/patrones/kripta_patron_media_area.inc y
 * kripta_patron_integral_lados.inc; Kripta Studios). Incluye bp_mesh_pat.c. Con patrones de rectángulos al azar,
 * anidados hasta cuatro niveles, el color que da la ruta rápida (bloques de píxeles y tablas) es bit a bit el de bajar
 * con cada píxel por los árboles de cortes (bp_pa_exacta), salvo lo que no se distingue de cero. Hay celdas con huecos,
 * no cuadradas y con BBox menor que el paso, matrices con giros, reflejos y cizallas, y casos con todo en fracciones
 * exactas de píxel. Sale con 0 si todo va bien. */
#include "patrones/bp_mesh_pat.c"

#include <stdio.h>

enum { LADO = 48, CASOS = 400 };

static uint32_t semilla = 2463534242u;

static uint32_t azar(uint32_t n) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return (semilla >> 8) % n;
}

static double entre(double a, double b) {
    return a + (b - a) * (double)azar(1u << 20) / (double)(1u << 20);
}

/* Celda de paso px x py con n rectángulos; con hijo, unos cuantos son del patrón hijo. exacto: medidas enteras. */
static bp_pat_node *celda(bp_arena *arena, double px, double py, int n, const bp_pat_node *hijo, const bp_pat_node *otro,
                          bp_mat m, bool exacto) {
    bp_pat_node *p = (bp_pat_node *)bp_arena_alloc(arena, sizeof(*p));
    bp_pat_op *ops = (bp_pat_op *)bp_arena_alloc(arena, (size_t)n * sizeof(*ops));
    memset(p, 0, sizeof(*p));
    memset(ops, 0, (size_t)n * sizeof(*ops));
    p->bx0 = exacto ? -4.0 : entre(-px, px);
    p->by0 = exacto ? 8.0 : entre(-py, py);
    p->xstep = px;
    p->ystep = py;
    p->bx1 = p->bx0 + (azar(4) ? px : 0.75 * px);
    p->by1 = p->by0 + (azar(4) ? py : 0.75 * py);
    p->inv_xstep = 1.0 / px;
    p->inv_ystep = 1.0 / py;
    p->cell_x1 = p->bx0 + px;
    p->cell_y1 = p->by0 + py;
    p->matrix = m;
    p->has_inv = bp_mat_invert(m, &p->inv_matrix);
    p->all_rects = p->ops_within_cell = true;
    p->ops = ops;
    p->n_ops = n;
    const bool con_fondo = azar(3) != 0;
    for (int i = 0; i < n; i++) {
        double x0 = entre(0.0, 0.9) * px, x1 = x0 + entre(0.02, 0.6) * px;
        double y0 = entre(0.0, 0.9) * py, y1 = y0 + entre(0.02, 0.6) * py;
        if (exacto) { x0 = floor(x0); x1 = ceil(x1); y0 = floor(y0); y1 = ceil(y1); }
        if (i == 0 && con_fondo) { x0 = y0 = 0.0; x1 = px; y1 = py; }
        ops[i].x0 = p->bx0 + x0;
        ops[i].x1 = p->bx0 + fmin(x1, px);
        ops[i].y0 = p->by0 + y0;
        ops[i].y1 = p->by0 + fmin(y1, py);
        ops[i].kind = BP_PAT_OP_RECT_FILL;
        for (int k = 0; k < 3; k++) ops[i].rgb[k] = (float)azar(256) / 255.0f;
        const bp_pat_node *h = azar(2) ? hijo : otro;
        if (h && azar(2)) {
            ops[i].kind = BP_PAT_OP_RECT_PAT;
            ops[i].child = h;
        }
    }
    bp_pa_preparar(p, arena);
    return p->pa_ok ? p : NULL;
}

/* Matriz de escala e con giro, reflejo o cizalla; exacto: solo cuartos de vuelta y reflejos. */
static bp_mat matriz(double e, bool exacto) {
    const double g = exacto ? 0.0 : entre(0.0, 6.28), c = cos(g), s = sin(g), r = azar(2) ? -1.0 : 1.0;
    if (exacto && azar(2)) return (bp_mat){0.0, r * e, -e, 0.0, azar(9), azar(9)};
    if (exacto) return (bp_mat){e, 0.0, 0.0, r * e, azar(9), azar(9)};
    return (bp_mat){e * c, e * s, -r * e * s + entre(-0.2, 0.2) * e, r * e * c, entre(-50.0, 50.0), entre(-50.0, 50.0)};
}

static bool igual(const float a[4], const float b[4]) {
    if (memcmp(a, b, 4 * sizeof(float)) == 0) return true;
    for (int k = 0; k < 4; k++) {
        if (a[k] != b[k] && fmaxf(fabsf(a[k]), fabsf(b[k])) > 1e-6f) return false;
    }
    return true;
}

int main(void) {
    static float colores[LADO * LADO * 4];
    int distintos = 0, planes = 0, tablas = 0;
    for (int caso = 0; caso < CASOS; caso++) {
        bp_arena arena;
        bp_arena_init(&arena, 0);
        const bool exacto = caso % 4 == 0;
        const int niveles = 1 + (int)azar(4);
        const bp_pat_node *hijo = NULL, *otro = NULL, *p = NULL;
        for (int k = 0; k < niveles; k++) {
            const double e = exacto ? 1.0 / (double)(2 << azar(3)) : entre(0.08, 0.5);
            const double px = exacto ? 16.0 : entre(10.0, 40.0), py = exacto ? 16.0 : px * entre(0.5, 2.0);
            p = celda(&arena, px, py, 1 + (int)azar(12), hijo, otro, matriz(e, exacto), exacto);
            const bp_pat_node *q = celda(&arena, py, px, 1 + (int)azar(6), hijo, otro, matriz(e, exacto), exacto);
            if (p) hijo = p;
            if (q) otro = q;
        }
        p = hijo ? hijo : otro;
        if (p) {
            bp_surface surf = {LADO, LADO, NULL, false, NULL, 0.0f};
            const double e = exacto ? 0.25 * (double)(1 << azar(4)) : pow(10.0, entre(-1.0, 1.0));
            const bp_mat m = matriz(e, exacto);
            bp_pat_job j;
            memset(&j, 0, sizeof(j));
            j.cur_pat = p;
            j.scx = j.scy = 0.5 * LADO;
            j.wx = p->bx0 + (exacto ? 3.0 : entre(0.0, p->xstep));
            j.wy = p->by0 + (exacto ? 5.0 : entre(0.0, p->ystep));
            j.ux = m.a; j.uy = m.b; j.vx = m.c; j.vy = m.d;
            j.surf = &surf;
            bp_pa_plan *plan = bp_pa_planear(&j, &(bp_pa_todo){0, 0, LADO, LADO, LADO * LADO, 2.0 * LADO}, BP_PA_CELDA);
            if (plan) {
                planes++;
                for (int i = 0; i < plan->n; i++) tablas += plan->est[i].tabla != NULL;
                bp_pa_zona z = {0, 0, LADO, LADO, NULL, 0, colores, LADO, 0};
                bp_pa_colores(plan, &z);
                for (int i = 0; i < LADO * LADO; i++) {
                    const double x = i % LADO, y = i / LADO;
                    float c[4];
                    (plan->piezas ? bp_pa_exacta : bp_pr_exacta)(plan, x, y, x + 1.0, y + 1.0, c);
                    if (!igual(c, &colores[i * 4]) && distintos++ < 5) {
                        printf("caso %d (%d, %d): %.9g %.9g %.9g %.9g frente a %.9g %.9g %.9g %.9g\n", caso, i % LADO,
                               i / LADO, colores[i * 4], colores[i * 4 + 1], colores[i * 4 + 2], colores[i * 4 + 3], c[0],
                               c[1], c[2], c[3]);
                    }
                }
                bp_pa_plan_liberar(plan);
            }
        }
        bp_arena_free(&arena);
    }
    printf("patron_area: %d patrones, %d nodos con tabla, %d píxeles distintos\n", planes, tablas, distintos);
    return distintos != 0 || planes < CASOS / 2 || tablas < CASOS / 4;
}
