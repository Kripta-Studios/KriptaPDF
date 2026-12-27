/* SPDX-License-Identifier: AGPL-3.0-only */
/* Relleno del contorno de un trazo con el área exacta (Kripta Studios, 2026-12-23). Incluido por bp_rast.c.
 *
 * El barrido de los rellenos mira cuatro subfilas por píxel, y en un borde casi horizontal se nota. Aquí cada fila se parte
 * en franjas por los vértices que caen en ella: dentro de una franja las aristas van de arriba abajo y, en orden, el número
 * de vueltas dice cuáles separan lo de dentro de lo de fuera. Solo esas dejan, en las celdas que cruzan, lo que cambia la
 * cobertura con el área exacta de su trapecio; el acumulado de la fila la da. Así lo que el contorno se pisa a sí mismo
 * (la cara interior de una curva, un trazo que vuelve por donde fue) no cuenta dos veces.
 *
 * Solo se miran las celdas marcadas: entre dos seguidas la cobertura es constante, así que el interior sale en tramos
 * sólidos y lo de fuera no se recorre. Cada fila depende solo de sus aristas: da lo mismo cómo se repartan las filas. */

#define AREA_CORTES 8        /* con más vértices en una fila, las franjas son iguales, de un octavo */
#define AREA_CORTES_GUIONES 32 /* con guiones de menos de un píxel, que tienen muchos, de un treintaidosavo */

typedef struct area_arista {
    double x, y0, y1, dx; /* y0 < y1, dentro de la superficie; x en y0 */
    int signo;
    int sig;              /* la siguiente que empieza en su fila */
} area_arista;

typedef struct area_tarea {
    const area_arista *a;
    const int *primera;   /* por fila, la primera arista que empieza en ella; -1 si ninguna */
    int y0;               /* la fila de primera[0] */
    int f0, f1;           /* filas que pinta */
    int cortes;           /* AREA_CORTES o AREA_CORTES_GUIONES */
    bp_surface *surf;
    const uint8_t *clip_mask;
    float r, g, b, eff_a;
    bp_blend_mode bm;
    double *celda;        /* w + 2, a cero */
    uint64_t *marca;      /* una celda por bit, a cero */
    int m0, m1;           /* las palabras de marca que tocan las aristas de la fila */
    int *activas;         /* n */
    struct area_cruce *cruce; /* n */
} area_tarea;

/* Una arista en una franja: entra por xa y sale por xb. */
typedef struct area_cruce {
    double x, xa, xb; /* x, la suma de los dos */
    int signo;
    int cual;         /* la arista: a igual x, por orden, para que no dependa de en qué fila se empieza */
} area_cruce;

static inline bool area_despues(const area_cruce *a, const area_cruce *b) { return a->x > b->x || (a->x == b->x && a->cual > b->cual); }

static int area_por_x(const void *a, const void *b) {
    const area_cruce *p = (const area_cruce *)a, *q = (const area_cruce *)b;
    return area_despues(p, q) ? 1 : -1;
}

static inline void area_dejar(double *celda, uint64_t *marca, int c, double x, double d) {
    const double f = x - (double)c; /* la parte de la celda que queda a la izquierda */
    celda[c] += d * (1.0 - f);
    celda[c + 1] += d * f;
    marca[c >> 6] |= 1ull << (c & 63);
    marca[(c + 1) >> 6] |= 1ull << ((c + 1) & 63);
}

/* La parte de una arista en una fila: va de xa a xb y baja d (con signo). Lo que cae a la izquierda de la superficie cuenta
 * entero en la primera celda; lo que cae a la derecha, nada. */
static void area_fila(double *celda, uint64_t *marca, int w, double xa, double xb, double d) {
    if (xa > xb) {
        const double t = xa;
        xa = xb;
        xb = t;
    }
    if (xa >= (double)w) return;
    if (xa < 0.0) {
        const double fuera = xb <= 0.0 ? d : d * (xa / (xa - xb));
        area_dejar(celda, marca, 0, 0.0, fuera);
        if (xb <= 0.0) return;
        d -= fuera;
        xa = 0.0;
    }
    int c = (int)xa;
    const int fin = xb < (double)w ? (int)xb : w;
    if (c == fin || xb - xa < 1e-9) {
        area_dejar(celda, marca, c, 0.5 * (xa + xb) < (double)c + 1.0 ? 0.5 * (xa + xb) : (double)c + 1.0, d);
        return;
    }
    const double por_x = d / (xb - xa);
    for (double x = xa; x < xb && c < w; c++) {
        const double h = fmin(xb, (double)c + 1.0);
        area_dejar(celda, marca, c, 0.5 * (x + h), (h - x) * por_x);
        x = h;
    }
}

/* Dos aristas que se cruzan dentro de una franja cambian de orden en ella, y el orden de la mitad no vale para el resto: con
 * bordes casi horizontales sobra o falta tinta en píxeles enteros. Si el cruce está en el borde de lo pintado y las separa más
 * de esto, en píxeles, la franja se parte en él; como mucho, tantas veces seguidas. */
#define AREA_CRUCE_PX 0.02
#define AREA_CRUCES 6

/* Las aristas activas en la franja [ya, yb] de una fila. */
static void area_franja(area_tarea *t, int n, double ya, double yb, int cruces) {
    const double w = (double)t->surf->w, medio = 0.5 * (ya + yb);
    area_cruce *q = t->cruce;
    int k = 0;
    for (int j = 0; j < n; j++) {
        const area_arista *e = &t->a[t->activas[j]];
        if (e->y0 > medio || e->y1 <= medio) continue;
        area_cruce c;
        c.xa = e->x + (fmax(ya, e->y0) - e->y0) * e->dx;
        c.xb = e->x + (fmin(yb, e->y1) - e->y0) * e->dx;
        c.x = c.xa + c.xb;
        c.signo = e->signo;
        c.cual = t->activas[j];
        int i = k++;
        if (n <= 32) {
            for (; i > 0 && area_despues(&q[i - 1], &c); i--) q[i] = q[i - 1];
        }
        q[i] = c;
    }
    if (n > 32) { /* quedan ordenadas para la siguiente, que cambia poco */
        int pasos = 8 * k;
        for (int j = 1; j < k && pasos >= 0; j++) {
            const area_cruce c = q[j];
            int i = j;
            for (; i > 0 && area_despues(&q[i - 1], &c); i--) q[i] = q[i - 1];
            q[i] = c;
            pasos -= j - i;
        }
        if (pasos < 0) qsort(q, (size_t)k, sizeof(*q), area_por_x);
        for (int i = 0; k == n && i < k; i++) t->activas[i] = q[i].cual;
    }
    for (int i = 0, vueltas = 0; cruces > 0 && i + 1 < k; vueltas += q[i++].signo) {
        const double da = q[i + 1].xa - q[i].xa, db = q[i + 1].xb - q[i].xb;
        if (fmin(da, db) > -AREA_CRUCE_PX || fmax(da, db) < AREA_CRUCE_PX) continue;
        const int uno = vueltas + q[i].signo, otro = vueltas + q[i + 1].signo;
        if (vueltas != 0 && uno != 0 && otro != 0 && uno + q[i + 1].signo != 0) continue;
        const double yc = ya + (yb - ya) * (da / (da - db));
        if (!(yc > ya && yc < yb)) continue;
        area_franja(t, n, ya, yc, cruces - 1);
        area_franja(t, n, yc, yb, cruces - 1);
        return;
    }
    for (int i = 0, vueltas = 0; i < k; i++) {
        const bool dentro = vueltas != 0;
        vueltas += q[i].signo;
        if (dentro == (vueltas != 0)) continue;
        area_fila(t->celda, t->marca, t->surf->w, q[i].xa, q[i].xb, dentro ? ya - yb : yb - ya);
        const int m0 = (int)bp_clampd(fmin(q[i].xa, q[i].xb), 0.0, w) >> 6;
        const int m1 = ((int)bp_clampd(fmax(q[i].xa, q[i].xb), 0.0, w) + 1) >> 6;
        if (m0 < t->m0) t->m0 = m0;
        if (m1 > t->m1) t->m1 = m1;
    }
}

static void *area_pintar_filas(void *arg) {
    area_tarea *t = (area_tarea *)arg;
    const int w = t->surf->w;
    double *celda = t->celda;
    uint64_t *marca = t->marca;
    int *activas = t->activas;
    int n = 0;
    for (int y = t->y0; y < t->f1; y++) {
        for (int i = t->primera[y - t->y0]; i >= 0; i = t->a[i].sig) {
            if (t->a[i].y1 > (double)t->f0) activas[n++] = i;
        }
        if (y < t->f0) continue;
        const double alto = (double)y + 1.0;
        double corte[AREA_CORTES_GUIONES + 1];
        int cortes = 0;
        for (int j = 0; j < n && cortes <= t->cortes; j++) {
            const double v[2] = {t->a[activas[j]].y0, t->a[activas[j]].y1};
            for (int l = 0; l < 2 && cortes <= t->cortes; l++) {
                if (v[l] <= (double)y || v[l] >= alto) continue;
                int i = cortes;
                while (i > 0 && corte[i - 1] > v[l]) i--;
                if (i > 0 && corte[i - 1] == v[l]) continue;
                memmove(corte + i + 1, corte + i, (size_t)(cortes - i) * sizeof(double));
                corte[i] = v[l];
                cortes++;
            }
        }
        if (cortes > t->cortes) {
            cortes = t->cortes - 1;
            for (int i = 0; i < cortes; i++) corte[i] = (double)y + (double)(i + 1) / t->cortes;
        }
        t->m0 = w;
        t->m1 = -1;
        for (int i = 0; i <= cortes; i++) area_franja(t, n, i ? corte[i - 1] : (double)y, i < cortes ? corte[i] : alto, AREA_CRUCES);
        int k = 0;
        for (int j = 0; j < n; j++) {
            if (t->a[activas[j]].y1 > alto) activas[k++] = activas[j];
        }
        n = k;
        double suma = 0.0;
        int solido = -1; /* donde empieza el tramo sólido abierto */
        for (int p = t->m0; p <= t->m1; p++) {
            uint64_t m = marca[p];
            marca[p] = 0;
            while (m) {
                const int c = p * 64 + __builtin_ctzll(m);
                m &= m - 1;
                suma += celda[c];
                celda[c] = 0.0;
                if (c >= w) continue;
                const double cob = fabs(suma);
                /* hasta la próxima celda marcada la cobertura no cambia */
                int hasta = w;
                if (m) hasta = p * 64 + __builtin_ctzll(m);
                else {
                    for (int q = p + 1; q <= t->m1; q++) {
                        if (marca[q]) {
                            hasta = q * 64 + __builtin_ctzll(marca[q]);
                            break;
                        }
                    }
                }
                if (hasta > w) hasta = w;
                if (cob >= 1.0 - 1e-4) {
                    if (solido < 0) solido = c;
                    if (hasta < w) continue;
                }
                const int hasta_solido = cob >= 1.0 - 1e-4 ? w : c;
                if (solido >= 0) {
                    BP_X86_FN(stroke_span_solid)(t->surf, t->clip_mask, NULL, 0, 0, 0, y, solido, hasta_solido, t->r, t->g, t->b,
                                                 t->eff_a, t->bm);
                    solido = -1;
                }
                if (cob >= 1.0 - 1e-4 || cob <= 1e-4) continue;
                if (hasta - c > 1) {
                    BP_X86_FN(stroke_span_solid)(t->surf, t->clip_mask, NULL, 0, 0, 0, y, c, hasta, t->r, t->g, t->b,
                                                 t->eff_a * (float)cob, t->bm);
                } else {
                    stroke_put_px(t->surf, t->clip_mask, NULL, 0, 0, 0, c, y, (float)cob, t->r, t->g, t->b, t->eff_a, t->bm);
                }
            }
        }
    }
    return NULL;
}

static double area_coordenada(double v) { return fabs(v) < 1e9 ? v : (v > 0.0 ? 1e9 : -1e9); } /* también NaN */

/* Rellena los polígonos de out, ya en el dispositivo, en las filas [b0, b1). false, sin pintar nada, si no hay memoria. */
static bool trazo_area_pintar(const bp_path *out, float r, float g, float b, float a, bp_blend_mode bm,
                              const uint8_t *clip_mask, bp_surface *surf, int b0, int b1, int num_threads, int cortes) {
    if (out->pt_len <= 0) return true;
    area_arista *ar = (area_arista *)malloc((size_t)out->pt_len * sizeof(area_arista));
    if (!ar) return false;
    const double alto = (double)surf->h;
    int n = 0, f0 = surf->h, f1 = 0;
    for (int s = 0; s < out->sub_len; s++) {
        const bp_subpath *sub = &out->subs[s];
        const int cnt = BP_SUB_COUNT(sub);
        for (int i = 0; i < cnt; i++) {
            const bp_pt p = out->pts[sub->start + i], q = out->pts[sub->start + (i + 1 == cnt ? 0 : i + 1)];
            double x0 = area_coordenada(p.x), y0 = area_coordenada(p.y), x1 = area_coordenada(q.x), y1 = area_coordenada(q.y);
            int signo = 1;
            if (y0 > y1) {
                double t = x0;
                x0 = x1;
                x1 = t;
                t = y0;
                y0 = y1;
                y1 = t;
                signo = -1;
            }
            if (!(y1 > 0.0) || !(y0 < alto) || !(y1 > y0)) continue;
            area_arista *e = &ar[n];
            e->dx = (x1 - x0) / (y1 - y0);
            e->x = y0 < 0.0 ? x0 - y0 * e->dx : x0;
            e->y0 = fmax(y0, 0.0);
            e->y1 = fmin(y1, alto);
            e->signo = signo;
            if (!(e->y1 > e->y0) || !(e->y1 > (double)b0) || !(e->y0 < (double)b1)) continue;
            f0 = (int)e->y0 < f0 ? (int)e->y0 : f0;
            f1 = (int)ceil(e->y1) > f1 ? (int)ceil(e->y1) : f1;
            n++;
        }
    }
    if (n == 0) {
        free(ar);
        return true;
    }
    int *primera = (int *)malloc((size_t)(f1 - f0) * sizeof(int));
    if (!primera) {
        free(ar);
        return false;
    }
    for (int y = f0; y < f1; y++) primera[y - f0] = -1;
    for (int i = n - 1; i >= 0; i--) {
        const int y = (int)ar[i].y0 - f0;
        ar[i].sig = primera[y];
        primera[y] = i;
    }
    const int p0 = f0 > b0 ? f0 : b0, p1 = f1 < b1 ? f1 : b1; /* las filas que se pintan */
    int nt = n >= 4096 && num_threads > 1 ? num_threads : 1;
    if (nt > (p1 - p0) / 16) nt = (p1 - p0) / 16;
    if (nt > 16) nt = 16;
    if (nt < 1) nt = 1;
    const size_t celdas = (size_t)surf->w + 2u;
    area_tarea t[16];
    bool ok = true;
    for (int i = 0; i < nt; i++) {
        t[i] = (area_tarea){ar, primera, f0, p0 + (int)((int64_t)(p1 - p0) * i / nt),
                            p0 + (int)((int64_t)(p1 - p0) * (i + 1) / nt), cortes, surf, clip_mask, r, g, b, a, bm,
                            (double *)calloc(celdas, sizeof(double)), (uint64_t *)calloc((celdas + 63u) / 64u, sizeof(uint64_t)), 0, 0,
                            (int *)malloc((size_t)n * sizeof(int)), (area_cruce *)malloc((size_t)n * sizeof(area_cruce))};
        ok = ok && t[i].celda && t[i].marca && t[i].activas && t[i].cruce;
    }
    if (ok) {
        if (nt > 1) bp_lanzar(area_pintar_filas, t, sizeof(t[0]), nt);
        else area_pintar_filas(&t[0]);
    }
    for (int i = 0; i < nt; i++) {
        free(t[i].celda);
        free(t[i].marca);
        free(t[i].activas);
        free(t[i].cruce);
    }
    free(ar);
    free(primera);
    return ok;
}
