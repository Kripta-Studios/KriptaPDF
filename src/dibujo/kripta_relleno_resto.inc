/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que no son bandas en un relleno por unión de intervalos (Kripta Studios).
 *
 * Un trazado denso de trazos finos puede llevar además unas cuantas figuras: letras, estrellas, anillos. Un contorno que no
 * es una cadena de ida y otra de vuelta, o que gira al revés que los trazos (un agujero), no da un intervalo por subfila, y
 * antes bastaba uno para dejar todo el trazado a la rejilla de vueltas.
 *
 * Aquí esos lazos se apartan, y con ellos los gordos, que pueden tener dentro un agujero. Sus vueltas se cuentan por separado,
 * en cada subfila y con las aristas exactas. Las vueltas de un punto son las de los trazos, que nunca restan, más las del
 * resto (ISO 32000-1, 8.5.3.3.2). Si las del resto tampoco son negativas en ningún sitio, la suma solo es cero donde lo son
 * las dos: lo pintado es la unión de los intervalos de los trazos y de los tramos del resto con alguna vuelta. Un agujero
 * dentro de su figura cumple la condición; uno suelto, no, y entonces se conserva la rejilla.
 *
 * Los tramos se calculan antes de pintar, porque de ellos depende que se pueda. Se mira todo el resto, también lo que cae
 * fuera de la superficie: así una ventana se dibuja como la página entera. El trabajo está acotado (KU_RESTO_CORTES). */

#define KU_RESTO_MAX 16384            /* aristas apartadas */
#define KU_RESTO_CORTES (1 << 15)     /* y sus cortes por subfila de cada fila, que cuestan más que los de las bandas... */
#define KU_RESTO_PARTE 16             /* ... y que además no pasan de uno por cada tantos de ellas */
#define KU_RESTO_CAMBIOS 8            /* puestos que se mueve una arista, de media, al ordenar una subfila desde la anterior */

typedef struct ku_tira { uint32_t a, b; } ku_tira;      /* muestras [a, b) */
typedef struct ku_resto {
    int t0, t1;                       /* las subfilas de la superficie en las que tiene tiras */
    int *ini;                         /* la primera de cada subfila; las de t acaban donde empiezan las de t + 1 */
    ku_tira *tiras;
} ku_resto;

/* Las aristas de un lazo, a una lista. false (y l->falta) si no caben o falta memoria. */
static bool ku_apartar(ku_lista *l, const ku_vertice *p, int n) {
    const int antes = l->n;
    for (int i = 0; i < n && !l->falta; i++) {
        const ku_vertice *a = &p[i], *b = &p[i + 1 == n ? 0 : i + 1];
        if (a->fila == b->fila) continue;
        if (l->n == l->caben) {
            const int caben = l->caben ? 2 * l->caben : 256;
            kr_arista *mas = l->n < KU_RESTO_MAX ? (kr_arista *)realloc(l->e, (size_t)caben * sizeof(kr_arista)) : NULL;
            l->falta = !mas;
            if (!mas) break;
            l->e = mas;
            l->caben = caben;
        }
        kr_arista *e = &l->e[l->n++];
        const bool baja = a->fila < b->fila;
        l->falta = !ku_lado(baja ? a : b, baja ? b : a, e);
        e->dir = baja ? 1 : -1;
        l->cortes += e->v - e->u;
    }
    if (atomic_fetch_add_explicit(l->total, l->n - antes, memory_order_relaxed) > KU_RESTO_MAX) l->falta = true;
    return !l->falta;
}

/* Un lazo es gordo si su ancho medio, a lo largo de su lado mayor, pasa de medio píxel: puede tener agujeros dentro. area, en
 * px²; alto, en px. */
static bool ku_gordo(const ku_vertice *p, int n, double area, double alto) {
    if (area <= 0.5 * alto) return false;
    double x0 = p[0].pt.x, x1 = x0;
    for (int i = 1; i < n; i++) {
        x0 = p[i].pt.x < x0 ? p[i].pt.x : x0;
        x1 = p[i].pt.x > x1 ? p[i].pt.x : x1;
    }
    return area > 0.5 * (x1 - x0);
}

/* Los gordos van con el resto: fuera sus bandas. */
static void ku_quitar_gordas(kr_ctx *c, const ku_tarea *tareas) {
    for (int k = 0; k < c->ntr; k++) {
        if (!tareas[k].ngordas) continue;
        kr_trozo *tr = &c->tr[k];
        int *cub = c->cubos + (size_t)k * (size_t)c->ncub, pos = 0;
        for (int i = 0; i < tr->n; i++) {
            if (tr->p[i].gorda) cub[kr_cubo(c, &tr->p[i])]--;
            else tr->p[pos++] = tr->p[i];
        }
        tr->n = pos;
    }
}

static int ku_por_fila(const void *a, const void *b) {
    const kr_arista *x = (const kr_arista *)a, *y = (const kr_arista *)b;
    return (x->u > y->u) - (x->u < y->u);
}

typedef struct ku_cruce { double x; int dir; const kr_arista *e; } ku_cruce;
/* Ordena una subfila desde el orden de la anterior, que casi siempre vale. Devuelve los cambios. */
static int64_t ku_ordenar_cruces(ku_cruce *v, int m, int64_t quedan) {
    int64_t cambios = 0;
    for (int k = 1; k < m && cambios <= quedan; k++) {
        const ku_cruce q = v[k];
        int j = k;
        for (; j > 0 && v[j - 1].x > q.x; j--) v[j] = v[j - 1];
        v[j] = q;
        cambios += k - j;
    }
    return cambios;
}

static void ku_resto_soltar(ku_resto *r) {
    if (!r) return;
    free(r->ini);
    free(r->tiras);
    free(r);
}

/* Las tiras del resto, con las ntr tareas ya hechas. false si no se puede unir con las bandas o falta memoria. sentido: el de
 * las bandas; cortes: los suyos. */
static bool ku_tiras(kr_ctx *c, const ku_tarea *tareas, int sentido, int64_t cortes) {
    int64_t n = 0, suyos = 0;
    bool falta = false;
    for (int k = 0; k < c->ntr; k++) n += tareas[k].resto.n;
    if (n == 0) return true;
    for (int k = 0; k < c->ntr; k++) {
        n += tareas[k].gordos.n;
        suyos += tareas[k].resto.cortes + tareas[k].gordos.cortes;
        falta |= tareas[k].gordos.falta;
    }
    if (falta) return false;
    if (n > KU_RESTO_MAX || suyos > (int64_t)KU_RESTO_CORTES * c->nsub || suyos > cortes / KU_RESTO_PARTE) return false;
    kr_arista *e = (kr_arista *)malloc((size_t)n * sizeof(kr_arista));
    ku_cruce *v = (ku_cruce *)malloc((size_t)n * sizeof(ku_cruce));
    ku_resto *r = c->resto = (ku_resto *)calloc(1, sizeof(ku_resto));
    bool ok = e && v && r;
    if (ok) {
        r->tiras = (ku_tira *)malloc(((size_t)suyos + 1) * sizeof(ku_tira));
        r->ini = (int *)calloc((size_t)c->T + 1, sizeof(int));
        ok = r->tiras && r->ini;
    }
    if (ok) {
        n = 0;
        for (int k = 0; k < 2 * c->ntr; k++) {
            const ku_lista *l = k & 1 ? &tareas[k >> 1].gordos : &tareas[k >> 1].resto;
            if (l->n) memcpy(e + n, l->e, (size_t)l->n * sizeof(kr_arista));
            n += l->n;
        }
        qsort(e, (size_t)n, sizeof(kr_arista), ku_por_fila);
    }
    const double S = (double)(1 << c->ls);
    int64_t quedan = KU_RESTO_CAMBIOS * (suyos + KU_RESTO_MAX);
    int puestas = 0, vivas = 0, sig = 0;             /* sig: la primera subfila sin apuntar en ini */
    for (int i = 0, t = ok ? e[0].u : 0; ok && (i < n || vivas); t++) {
        if (!vivas && e[i].u > t) t = e[i].u;
        int m = 0;
        for (int k = 0; k < vivas; k++) if (v[k].e->v > t) v[m++] = v[k];
        for (; i < n && e[i].u == t; i++) v[m++] = (ku_cruce){.dir = e[i].dir * sentido, .e = &e[i]};
        vivas = m;
        if (!m) continue;
        for (int k = 0; k < m; k++) v[k].x = ku_x(c, v[k].e, t);
        quedan -= ku_ordenar_cruces(v, m, quedan);
        if (quedan < 0) { ok = false; break; }
        const bool dentro = t >= 0 && t < c->T;
        if (dentro) while (sig <= t) r->ini[sig++] = puestas;
        int vueltas = 0;
        for (int k = 0; k + 1 < m && ok; k++) {
            vueltas += v[k].dir;
            double a = v[k].x, b = v[k + 1].x;
            if (vueltas < 0 && b - a > KU_NADA) ok = false;
            if (vueltas <= 0 || !dentro) continue;
            a = a > 0.0 ? a : 0.0;
            b = b < (double)c->w ? b : (double)c->w;
            if (!(a < b)) continue;
            const uint32_t p = (uint32_t)(kr_fijo(a * S) + 0.5), q = (uint32_t)(kr_fijo(b * S) + 0.5);
            if (p >= q) continue;
            if (!puestas) r->t0 = t;
            r->t1 = t + 1;
            r->tiras[puestas++] = (ku_tira){p, q};
        }
    }
    while (ok && sig <= c->T) r->ini[sig++] = puestas;
    free(e);
    free(v);
    return ok;
}
