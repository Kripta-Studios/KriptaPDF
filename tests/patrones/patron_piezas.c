/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de la media por área de las celdas de patrón con paths cualesquiera (src/patrones/kripta_patron_piezas.inc; Kripta
 * Studios). Incluye bp_mesh_pat.c. Con patrones al azar de rectángulos, polígonos que se cortan a sí mismos y paths con
 * agujeros, de las dos reglas, de color o de un patrón hijo, anidados hasta tres niveles:
 *   - el color de la ruta rápida es bit a bit el de bp_pa_exacta, salvo lo que no se distingue de cero;
 *   - el de bp_pa_exacta se acerca al de tomar muchas muestras del patrón, mirando en cada una qué figura se ve;
 *   - la media de la celda es la de la suma de sus figuras.
 * Sale con 0 si todo va bien. */
#include "patrones/bp_mesh_pat.c"

#include <stdio.h>

enum { LADO = 40, CASOS = 3000, MUESTRAS = 48 };

static uint32_t semilla = 88172645u;

static uint32_t azar(uint32_t n) {
    semilla ^= semilla << 13;
    semilla ^= semilla >> 17;
    semilla ^= semilla << 5;
    return (semilla >> 8) % n;
}

static double entre(double a, double b) {
    return a + (b - a) * (double)azar(1u << 20) / (double)(1u << 20);
}

/* Un path de unos cuantos subcaminos dentro de [0, 1] x [0, 1]: estrellas, triángulos, círculos y rectángulos girados. */
static void poligono(bp_pat_path *t, double px, double py, double x0, double y0) {
    const int subs = 1 + (int)azar(3);
    for (int s = 0; s < subs; s++) {
        const double r = entre(0.05, 0.4), cx = entre(r, 1.0 - r), cy = entre(r, 1.0 - r), g = entre(0.0, 6.28);
        const int clase = (int)azar(4), n = clase == 0 ? 5 : clase == 1 ? 3 : clase == 2 ? 24 + (int)azar(40) : 4;
        const int salto = clase == 0 ? 2 : azar(2) ? 1 : n - 1; /* la estrella de cinco puntas se corta a sí misma */
        for (int i = 0; i < n; i++) {
            const double a = (clase == 3 && azar(2) ? 0.0 : g) + 2.0 * M_PI * (double)(i * salto % n) / n;
            const double x = x0 + px * (cx + r * cos(a)), y = y0 + py * (cy + r * sin(a));
            if (i == 0) bp_pp_move(t, x, y);
            else bp_pp_line(t, x, y);
        }
        bp_pp_close(t);
    }
}

static bp_pat_node *celda(bp_arena *arena, double px, double py, int n, const bp_pat_node *hijo, const bp_pat_node *otro,
                          bp_mat m) {
    bp_pat_node *p = (bp_pat_node *)bp_arena_alloc(arena, sizeof(*p));
    memset(p, 0, sizeof(*p));
    p->bx0 = entre(-px, px);
    p->by0 = entre(-py, py);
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
    const bool con_fondo = azar(3) != 0;
    for (int i = 0; i < n; i++) {
        bp_pat_gstate gs;
        bp_pat_path t;
        memset(&gs, 0, sizeof(gs));
        memset(&t, 0, sizeof(t));
        gs.clip[0] = gs.clip[1] = -1e300;
        gs.clip[2] = gs.clip[3] = 1e300;
        for (int k = 0; k < 3; k++) gs.fill_rgb[k] = (float)azar(256) / 255.0f;
        if (i == 0 && con_fondo) {
            bp_pp_rect(&t, bp_mat_identity(), p->bx0, p->by0, px, py);
        } else if (azar(3) == 0) {
            const double x = entre(0.0, 0.8), y = entre(0.0, 0.8);
            bp_pp_rect(&t, bp_mat_identity(), p->bx0 + x * px, p->by0 + y * py, entre(0.05, 1.0 - x) * px,
                       entre(0.05, 1.0 - y) * py);
        } else {
            poligono(&t, px, py, p->bx0, p->by0);
        }
        gs.fill_pat = azar(2) ? hijo : otro;
        gs.fill_is_pat = gs.fill_pat && azar(3) == 0;
        bp_emit_pat_fill(p, arena, &t, &gs, azar(2) != 0);
        bp_pp_free(&t);
    }
    bp_pa_preparar(p, arena);
    return p->pa_ok ? p : NULL;
}

static bp_mat matriz(double e) {
    const double g = entre(0.0, 6.28), c = cos(g), s = sin(g), r = azar(2) ? -1.0 : 1.0;
    return (bp_mat){e * c, e * s, -r * e * s + entre(-0.2, 0.2) * e, r * e * c, entre(-50.0, 50.0), entre(-50.0, 50.0)};
}

/* Lo que se ve en (u, v), mirando las figuras una a una. */
static void punto(const bp_pat_node *p, double u, double v, double c[4]) {
    for (;;) {
        u = bp_wrap_cell(u, p->bx0, p->cell_x1, p->xstep, p->inv_xstep);
        v = bp_wrap_cell(v, p->by0, p->cell_y1, p->ystep, p->inv_ystep);
        int i = u <= p->bx1 && v <= p->by1 ? p->n_ops - 1 : -1;
        while (i >= 0 && !bp_pat_op_hits(&p->ops[i], u, v)) i--;
        if (i < 0) return;
        const bp_pat_op *op = &p->ops[i];
        if (!op->child) {
            for (int k = 0; k < 3; k++) c[k] += op->rgb[k];
            c[3] += 1.0;
            return;
        }
        const bp_mat im = op->child->inv_matrix;
        const double x = im.a * u + im.c * v + im.e, y = im.b * u + im.d * v + im.f;
        p = op->child;
        u = x;
        v = y;
    }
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
    int distintos = 0, planes = 0, con_piezas = 0, tablas = 0, lejos = 0, mirados = 0;
    double suma = 0.0;
    for (int caso = 0; caso < CASOS; caso++) {
        bp_arena arena;
        bp_arena_init(&arena, 0);
        const int niveles = 1 + (int)azar(3);
        const bp_pat_node *hijo = NULL, *otro = NULL;
        for (int k = 0; k < niveles; k++) {
            const double e = entre(0.08, 0.5), px = entre(10.0, 40.0), py = px * entre(0.5, 2.0);
            const bp_pat_node *p = celda(&arena, px, py, 1 + (int)azar(8), hijo, otro, matriz(e));
            const bp_pat_node *q = celda(&arena, py, px, 1 + (int)azar(5), hijo, otro, matriz(e));
            if (p) hijo = p;
            if (q) otro = q;
        }
        const bp_pat_node *p = hijo ? hijo : otro;
        bp_pa_plan *plan = NULL;
        bp_surface surf = {LADO, LADO, NULL, false, NULL, 0.0f};
        bp_pat_job j;
        memset(&j, 0, sizeof(j));
        if (p) {
            const bp_mat m = matriz(pow(10.0, entre(-1.0, 1.0)));
            j.cur_pat = p;
            j.scx = j.scy = 0.5 * LADO;
            j.wx = p->bx0 + entre(0.0, p->xstep);
            j.wy = p->by0 + entre(0.0, p->ystep);
            j.ux = m.a; j.uy = m.b; j.vx = m.c; j.vy = m.d;
            j.surf = &surf;
            plan = bp_pa_planear(&j, &(bp_pa_todo){0, 0, LADO, LADO, LADO * LADO, 2.0 * LADO}, caso % 4 == 3 ? BP_PA_CELDA_HIJA : BP_PA_CELDA);
        }
        if (plan) {
            planes++;
            for (int i = 0; i < plan->n; i++) {
                tablas += plan->est[i].tabla != NULL && plan->est[i].p->pa_piezas;
                con_piezas += plan->est[i].p->pa_piezas != NULL;
            }
            bp_pa_zona z = {0, 0, LADO, LADO, NULL, 0, colores, LADO, 0};
            bp_pa_colores(plan, &z);
            for (int i = 0; i < LADO * LADO; i++) {
                const double x = i % LADO, y = i / LADO;
                float c[4];
                (plan->piezas ? bp_pa_exacta : bp_pr_exacta)(plan, x, y, x + 1.0, y + 1.0, c);
                if (!igual(c, &colores[i * 4]) && distintos++ < 5) {
                    printf("caso %d (%d, %d): %.9g %.9g %.9g %.9g frente a %.9g %.9g %.9g %.9g\n", caso, i % LADO, i / LADO,
                           colores[i * 4], colores[i * 4 + 1], colores[i * 4 + 2], colores[i * 4 + 3], c[0], c[1], c[2], c[3]);
                }
                if (azar(40) != 0 || caso % 4 == 3) continue; /* con la media de los hijos no tiene por qué parecerse */
                double s[4] = {0.0, 0.0, 0.0, 0.0}, d = 0.0;
                for (int k = 0; k < MUESTRAS * MUESTRAS; k++) {
                    const double dx = x + (k % MUESTRAS + 0.5) / MUESTRAS - j.scx, dy = y + (k / MUESTRAS + 0.5) / MUESTRAS - j.scy;
                    punto(p, j.wx + dx * j.ux + dy * j.vx, j.wy + dx * j.uy + dy * j.vy, s);
                }
                for (int k = 0; k < 4; k++) {
                    const double v = k < 3 ? (double)c[k] * c[3] : c[3];
                    d = fmax(d, fabs(s[k] / (MUESTRAS * MUESTRAS) - v));
                }
                suma += d;
                mirados++;
                lejos += d > 0.08;
                if (d > 0.08 && lejos <= 5) printf("caso %d (%d, %d): a %.3f de las muestras\n", caso, i % LADO, i / LADO, d);
            }
        }
        bp_pa_plan_liberar(plan);
        bp_arena_free(&arena);
    }
    printf("patron_piezas: %d patrones, %d nodos con piezas, %d con tabla, %d píxeles distintos; %d píxeles a %.4f de las "
           "muestras de media, %d lejos\n", planes, con_piezas, tablas, distintos, mirados, suma / fmax(mirados, 1.0), lejos);
    return distintos != 0 || lejos > mirados / 500 || suma > 0.01 * mirados || con_piezas < CASOS / 2 || tablas < CASOS / 4;
}
