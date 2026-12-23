/* SPDX-License-Identifier: AGPL-3.0-only */
/* Rectas sueltas con remate a tope por área exacta (Kripta Studios, 2026-12-23). Incluido por bp_rast.c.
 *
 * Un trazo de dos puntos con 0 J es el rectángulo de su segmento y su grosor (ISO 32000-1, 8.4.3.3), y cada píxel lleva la
 * parte de su área que cubre. En una fila, esa parte es lo que queda a la derecha de los lados izquierdos menos lo que queda
 * a la derecha de los derechos. Solo se calcula en las columnas que cruza algún lado; las de en medio van en un tramo sólido.
 * Cada fila sale de los vértices, sin arrastrar sumas de la anterior: da lo mismo cómo se repartan. */

#define RECTA_AREA_MAX 1e9     /* con coordenadas mayores no hay precisión para el área */
#define RECTA_AREA_NADA 1e-4   /* menos no se pinta, y a menos de esto de la unidad es sólido */

/* La parte de un lado en una fila: va de xa a xb (xa <= xb) y baja d, positivo en los izquierdos; por_x es d / (xb - xa). */
typedef struct recta_tramo {
    double xa, xb, d, por_x;
} recta_tramo;

/* La integral, de menos infinito a u, de lo que queda de un píxel a la izquierda de un punto que lo recorre. */
static inline double recta_integral(double u) { return u <= 0.0 ? 0.0 : (u < 1.0 ? 0.5 * u * u : u - 0.5); }

/* Las columnas [c0, c1) de una fila, que cruzan los n lados de q; los demás suman `resto` en todas. */
static inline void recta_area_borde(bp_surface *surf, const uint8_t *clip_mask, const recta_tramo *q, int n, double resto,
                                    int py, int c0, int c1, float r, float g, float b, float eff_a, bp_blend_mode bm) {
    for (int px = c0; px < c1; px++) {
        const double fin = (double)px + 1.0;
        double cob = resto;
        for (int i = 0; i < n; i++) { /* d por la media de lo que queda del píxel a la derecha del lado */
            const double a = fin - q[i].xa, z = fin - q[i].xb;
            if (a <= 1.0 && z >= 0.0) cob += q[i].d * 0.5 * (a + z);
            else if (q[i].xb - q[i].xa < 1e-9) cob += q[i].d * bp_clampd(a, 0.0, 1.0);
            else cob += q[i].por_x * (recta_integral(a) - recta_integral(z));
        }
        if (cob <= RECTA_AREA_NADA) continue;
        stroke_put_px(surf, clip_mask, NULL, 0, 0, 0, px, py, cob >= 1.0 - RECTA_AREA_NADA ? 1.0f : (float)cob,
                      r, g, b, eff_a, bm);
    }
}

/* ¿Va por área la recta de p0 a p1? Si no, por raster_aa_segment. */
static bool recta_area_vale(bp_pt p0, bp_pt p1, double half_w, int line_cap) {
    if (line_cap != 0 || !(half_w >= 1.0 && half_w < RECTA_AREA_MAX)) return false;
    if (!(fabs(p0.x) < RECTA_AREA_MAX && fabs(p0.y) < RECTA_AREA_MAX && fabs(p1.x) < RECTA_AREA_MAX &&
          fabs(p1.y) < RECTA_AREA_MAX)) return false;
    const double x = p1.x - p0.x, y = p1.y - p0.y;
    return x * x + y * y >= 1e-18; /* con menos, raster_aa_segment no pinta nada */
}

/* Las filas [*y0, *y1) a las que llega; vacío si ninguna. */
static void recta_area_filas(const bp_surface *surf, bp_pt p0, bp_pt p1, double half_w, int *y0, int *y1) {
    const double dx = p1.x - p0.x, dy = p1.y - p0.y, ny = fabs(dx) / sqrt(dx * dx + dy * dy) * half_w;
    *y0 = bp_ent(floor(bp_clampd(fmin(p0.y, p1.y) - ny, 0.0, (double)surf->h)));
    *y1 = bp_ent(ceil(bp_clampd(fmax(p0.y, p1.y) + ny, 0.0, (double)surf->h)));
}

/* Las filas [Y0, Y1) de la recta, que cumple recta_area_vale. opaca: el fondo de esas filas tiene alfa 1 y bm es Normal. */
static void recta_area_pintar(bp_surface *surf, const uint8_t *clip_mask, bp_pt p0, bp_pt p1, double half_w, int Y0, int Y1,
                              float r, float g, float b, float eff_a, bp_blend_mode bm, bool opaca) {
    const double dx = p1.x - p0.x, dy = p1.y - p0.y, k = half_w / sqrt(dx * dx + dy * dy), nx = -dy * k, ny = dx * k;
    const bp_pt v[4] = {{p0.x + nx, p0.y + ny}, {p1.x + nx, p1.y + ny}, {p1.x - nx, p1.y - ny}, {p0.x - nx, p0.y - ny}};
    struct { double x, y0, y1, dx, signo, por_x; } lado[4];
    int lados = 0;
    double miny = v[0].y, maxy = v[0].y;
    for (int i = 0; i < 4; i++) {
        const bp_pt p = v[i], q = v[(i + 1) & 3];
        miny = fmin(miny, p.y);
        maxy = fmax(maxy, p.y);
        if (p.y == q.y) continue;
        const bool baja = q.y > p.y; /* con este orden de vértices, los que bajan son los izquierdos */
        lado[lados].x = baja ? p.x : q.x;
        lado[lados].y0 = baja ? p.y : q.y;
        lado[lados].y1 = baja ? q.y : p.y;
        lado[lados].dx = (q.x - p.x) / (q.y - p.y);
        lado[lados].signo = baja ? 1.0 : -1.0;
        lado[lados].por_x = lado[lados].signo / fmax(fabs(lado[lados].dx), 1e-9);
        lados++;
    }
    int y0, y1;
    recta_area_filas(surf, p0, p1, half_w, &y0, &y1);
    if (y0 < Y0) y0 = Y0;
    if (y1 > Y1) y1 = Y1;
    const double w = (double)surf->w;
    for (int py = y0; py < y1; py++) {
        const double arriba = (double)py, abajo = arriba + 1.0;
        recta_tramo q[4]; /* los izquierdos, desde el principio; los derechos, desde el final */
        int izq = 0, der = 4;
        double izq0 = w, izq1 = 0.0, der0 = w, der1 = 0.0; /* de dónde a dónde van los de cada mano */
        for (int i = 0; i < lados; i++) {
            const double ya = fmax(arriba, lado[i].y0), yb = fmin(abajo, lado[i].y1);
            if (!(yb > ya)) continue;
            const double x0 = lado[i].x + (ya - lado[i].y0) * lado[i].dx, x1 = lado[i].x + (yb - lado[i].y0) * lado[i].dx;
            const recta_tramo t = {fmin(x0, x1), fmax(x0, x1), lado[i].signo * (yb - ya), lado[i].por_x};
            if (t.d > 0.0) {
                izq0 = fmin(izq0, t.xa);
                izq1 = fmax(izq1, t.xb);
                q[izq++] = t;
            } else {
                der0 = fmin(der0, t.xa);
                der1 = fmax(der1, t.xb);
                q[--der] = t;
            }
        }
        if (izq == 0 || der1 <= 0.0 || izq0 >= w) continue;
        const int c0 = bp_ent(floor(fmax(izq0, 0.0))), c1 = bp_ent(ceil(fmin(der1, w)));
        int s0 = bp_ent(ceil(fmin(izq1, w))), s1 = bp_ent(floor(fmax(der0, 0.0)));
        if (s0 >= s1) { /* los de las dos manos comparten columnas */
            for (int i = der; i < 4; i++) q[izq + i - der] = q[i];
            recta_area_borde(surf, clip_mask, q, izq + 4 - der, 0.0, py, c0, c1, r, g, b, eff_a, bm);
            continue;
        }
        const double alto = fmin(abajo, maxy) - fmax(arriba, miny); /* entre unos y otros solo falta lo de encima y debajo */
        recta_area_borde(surf, clip_mask, q, izq, 0.0, py, c0, s0, r, g, b, eff_a, bm);
        if (alto > RECTA_AREA_NADA) {
            const float a = alto >= 1.0 - RECTA_AREA_NADA ? eff_a : eff_a * (float)alto;
            if (opaca && a < 0.9999f) trazo_tramo_opaco(surf, py, s0, s1, r, g, b, a);
            else BP_X86_FN(stroke_span_solid)(surf, clip_mask, NULL, 0, 0, 0, py, s0, s1, r, g, b, a, bm);
        }
        recta_area_borde(surf, clip_mask, q + der, 4 - der, alto, py, s1, c1, r, g, b, eff_a, bm);
    }
}
