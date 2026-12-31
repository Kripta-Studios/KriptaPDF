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

/* La recta con remate cuadrado es la de remate a tope con medio grosor más en cada punta (ISO 32000-1, 8.4.3.3): la alarga y
 * devuelve el remate con el que hay que seguir. */
static int recta_area_remate(bp_pt *p0, bp_pt *p1, double half_w, int line_cap) {
    const double x = p1->x - p0->x, y = p1->y - p0->y, l = sqrt(x * x + y * y);
    if (line_cap != 2 || !(l >= 1e-9)) return line_cap;
    const double ux = x / l * half_w, uy = y / l * half_w;
    *p0 = (bp_pt){p0->x - ux, p0->y - uy};
    *p1 = (bp_pt){p1->x + ux, p1->y + uy};
    return 0;
}

/* ¿Va por área la recta de p0 a p1, desde ese medio grosor? Si no, por raster_aa_segment. */
static bool recta_area_vale(bp_pt p0, bp_pt p1, double half_w, int line_cap, double minimo) {
    if (line_cap != 0 || !(half_w >= minimo && half_w < RECTA_AREA_MAX)) return false;
    if (!(fabs(p0.x) < RECTA_AREA_MAX && fabs(p0.y) < RECTA_AREA_MAX && fabs(p1.x) < RECTA_AREA_MAX &&
          fabs(p1.y) < RECTA_AREA_MAX)) return false;
    const double x = p1.x - p0.x, y = p1.y - p0.y;
    return x * x + y * y >= 1e-18; /* con menos, raster_aa_segment no pinta nada */
}

/* ¿Caen los cuatro lados en la rejilla de píxeles? Entonces no hay parte que calcular: basta con mirar los centros. El
 * margen, dos centésimas de píxel, es lo que mueven un lado los números de un PDF, que suelen llevar dos decimales. */
static bool recta_en_rejilla(bp_pt p0, bp_pt p1, double half_w) {
    const bool horizontal = fabs(p1.y - p0.y) < 1e-6;
    if (!horizontal && fabs(p1.x - p0.x) >= 1e-6) return false;
    const double c = horizontal ? p0.y : p0.x;
    const double v[4] = {horizontal ? p0.x : p0.y, horizontal ? p1.x : p1.y, c - half_w, c + half_w};
    for (int i = 0; i < 4; i++) {
        if (fabs(v[i] - floor(v[i] + 0.5)) > 0.02) return false;
    }
    return true;
}

/* Las filas [*y0, *y1) a las que llega; vacío si ninguna. */
static void recta_area_filas(const bp_surface *surf, bp_pt p0, bp_pt p1, double half_w, int *y0, int *y1) {
    const double dx = p1.x - p0.x, dy = p1.y - p0.y, ny = fabs(dx) / sqrt(dx * dx + dy * dy) * half_w;
    *y0 = bp_ent(floor(bp_clampd(fmin(p0.y, p1.y) - ny, 0.0, (double)surf->h)));
    *y1 = bp_ent(ceil(bp_clampd(fmax(p0.y, p1.y) + ny, 0.0, (double)surf->h)));
}

typedef struct recta_lado {
    double x, y0, y1, dx, signo, por_x; /* de y0 a y1, con x en y0; signo 1 en los izquierdos */
} recta_lado;

typedef struct recta_area {
    recta_lado lado[4];
    int lados;
    double miny, maxy;
    int y0, y1; /* las filas a las que llega */
} recta_area;

static void recta_area_medir(const bp_surface *surf, bp_pt p0, bp_pt p1, double half_w, recta_area *a) {
    const double dx = p1.x - p0.x, dy = p1.y - p0.y, k = half_w / sqrt(dx * dx + dy * dy), nx = -dy * k, ny = dx * k;
    const bp_pt v[4] = {{p0.x + nx, p0.y + ny}, {p1.x + nx, p1.y + ny}, {p1.x - nx, p1.y - ny}, {p0.x - nx, p0.y - ny}};
    a->lados = 0;
    a->miny = a->maxy = v[0].y;
    for (int i = 0; i < 4; i++) {
        const bp_pt p = v[i], q = v[(i + 1) & 3];
        a->miny = fmin(a->miny, p.y);
        a->maxy = fmax(a->maxy, p.y);
        if (p.y == q.y) continue;
        const bool baja = q.y > p.y; /* con este orden de vértices, los que bajan son los izquierdos */
        recta_lado *l = &a->lado[a->lados++];
        l->x = baja ? p.x : q.x;
        l->y0 = baja ? p.y : q.y;
        l->y1 = baja ? q.y : p.y;
        l->dx = (q.x - p.x) / (q.y - p.y);
        l->signo = baja ? 1.0 : -1.0;
        l->por_x = l->signo / fmax(fabs(l->dx), 1e-9);
    }
    recta_area_filas(surf, p0, p1, half_w, &a->y0, &a->y1);
}

/* Lo de una fila: de c0 a s0, los lados izquierdos; de s0 a s1, solo falta lo de encima y debajo (queda `alto`); de s1 a c1,
 * los derechos. Si unos y otros comparten columnas, todos son los `izq` primeros de q y van de c0 a c1. */
typedef struct recta_fila {
    recta_tramo q[4]; /* los izquierdos, desde el principio; los derechos, desde el final */
    int izq, der;
    int c0, s0, s1, c1;
    double alto;
} recta_fila;

static inline bool recta_area_fila(const recta_area *a, double w, int py, recta_fila *f) {
    const double arriba = (double)py, abajo = arriba + 1.0;
    int izq = 0, der = 4;
    double izq0 = w, izq1 = 0.0, der0 = w, der1 = 0.0; /* de dónde a dónde van los de cada mano */
    for (int i = 0; i < a->lados; i++) {
        const recta_lado *l = &a->lado[i];
        const double ya = fmax(arriba, l->y0), yb = fmin(abajo, l->y1);
        if (!(yb > ya)) continue;
        const double x0 = l->x + (ya - l->y0) * l->dx, x1 = l->x + (yb - l->y0) * l->dx;
        const recta_tramo t = {fmin(x0, x1), fmax(x0, x1), l->signo * (yb - ya), l->por_x};
        if (t.d > 0.0) {
            izq0 = fmin(izq0, t.xa);
            izq1 = fmax(izq1, t.xb);
            f->q[izq++] = t;
        } else {
            der0 = fmin(der0, t.xa);
            der1 = fmax(der1, t.xb);
            f->q[--der] = t;
        }
    }
    if (izq == 0 || der1 <= 0.0 || izq0 >= w) return false;
    f->c0 = bp_ent(floor(fmax(izq0, 0.0)));
    f->c1 = bp_ent(ceil(fmin(der1, w)));
    f->s0 = bp_ent(ceil(fmin(izq1, w)));
    f->s1 = bp_ent(floor(fmax(der0, 0.0)));
    if (f->s0 >= f->s1) {
        for (int i = der; i < 4; i++) f->q[izq + i - der] = f->q[i];
        izq += 4 - der;
        der = 4;
        f->s0 = f->s1 = f->c1;
    }
    f->izq = izq;
    f->der = der;
    f->alto = fmin(abajo, a->maxy) - fmax(arriba, a->miny);
    return true;
}

/* Las columnas [s0, s1) de una fila con la misma opacidad a. */
static inline void recta_area_tramo(bp_surface *surf, const uint8_t *clip_mask, int py, int s0, int s1, float r, float g, float b,
                                    float a, bp_blend_mode bm, bool opaca) {
    if (opaca && a < 0.9999f) trazo_tramo_opaco(surf, py, s0, s1, r, g, b, a);
    else BP_X86_FN(stroke_span_solid)(surf, clip_mask, NULL, 0, 0, 0, py, s0, s1, r, g, b, a, bm);
}

/* Las filas [Y0, Y1) de la recta, que cumple recta_area_vale. opaca: el fondo de esas filas tiene alfa 1 y bm es Normal. */
static void recta_area_por_filas(bp_surface *surf, const uint8_t *clip_mask, bp_pt p0, bp_pt p1, double half_w, int Y0, int Y1,
                                 float r, float g, float b, float eff_a, bp_blend_mode bm, bool opaca) {
    recta_area a;
    recta_area_medir(surf, p0, p1, half_w, &a);
    const int y0 = a.y0 > Y0 ? a.y0 : Y0, y1 = a.y1 < Y1 ? a.y1 : Y1;
    for (int py = y0; py < y1; py++) {
        recta_fila f;
        if (!recta_area_fila(&a, (double)surf->w, py, &f)) continue;
        recta_area_borde(surf, clip_mask, f.q, f.izq, 0.0, py, f.c0, f.s0, r, g, b, eff_a, bm);
        if (f.s0 >= f.s1) continue;
        if (f.alto > RECTA_AREA_NADA) {
            recta_area_tramo(surf, clip_mask, py, f.s0, f.s1, r, g, b,
                             f.alto >= 1.0 - RECTA_AREA_NADA ? eff_a : eff_a * (float)f.alto, bm, opaca);
        }
        recta_area_borde(surf, clip_mask, f.q + f.der, 4 - f.der, f.alto, py, f.s1, f.c1, r, g, b, eff_a, bm);
    }
}
BP_X86_VERSION(void, recta_area_por_filas,
              (bp_surface *surf, const uint8_t *clip_mask, bp_pt p0, bp_pt p1, double half_w, int Y0, int Y1, float r,
               float g, float b, float eff_a, bp_blend_mode bm, bool opaca),
              (surf, clip_mask, p0, p1, half_w, Y0, Y1, r, g, b, eff_a, bm, opaca))
static void recta_area_pintar(bp_surface *surf, const uint8_t *clip_mask, bp_pt p0, bp_pt p1, double half_w, int Y0, int Y1, float r,
                              float g, float b, float eff_a, bp_blend_mode bm, bool opaca) {
    BP_X86_FN(recta_area_por_filas)(surf, clip_mask, p0, p1, half_w, Y0, Y1, r, g, b, eff_a, bm, opaca);
}
