/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lazos sueltos de las celdas de los patrones (Kripta Studios, 2026-12-23). Obra derivada de Kret-PDF-Engine v0.1.0
 * (no0bie). src/patrones/kripta_patron_piezas.inc lo incluye.
 *
 * Partir una celda por las rectas de los lados de un círculo deja el círculo entero, pero su alrededor en tantos trozos
 * como lados: un anillo, o un círculo sobre otra figura, salen caros. Un subcamino convexo que no corta a ningún otro y
 * que solo tiene dentro otros así no hace falta partirlo: por dentro (menos los que lleve dentro) se ve una sola cosa, y
 * por fuera, junto a él, otra. Se quita de los lados que parten la celda y se queda en una pieza que cambia la de fuera
 * por la de dentro. */

#define BP_PZ_LAZOS 512          /* subcaminos de una celda con los que se busca */
#define BP_PZ_LAZOS_TRABAJO 4e6  /* lados mirados al buscarlos */

typedef struct bp_pz_lazo {
    int v0, n;       /* sus vértices, sin repetir y en sentido positivo */
    double caja[4];
    bool suelto;
    int hondo;       /* sueltos que lo tienen dentro */
} bp_pz_lazo;

/* Los subcaminos de las figuras de una celda, en orden; primero, el primero de cada figura. */
typedef struct bp_pz_lazos {
    bp_pz_lazo *l;
    int *primero;
    bp_pt *v;
    bool *dentro;    /* [k * n + i]: i está dentro de k, si k es convexo */
    int n;
} bp_pz_lazos;

static void bp_pz_lazos_soltar(bp_pz_lazos *Z) {
    free(Z->l);
    free(Z->primero);
    free(Z->v);
    free(Z->dentro);
    memset(Z, 0, sizeof(*Z));
}

/* Los vértices de p en v, sin los que están encima del anterior, en sentido positivo. 0 si no es convexo. */
static int bp_pz_convexo(const bp_pt *p, int n, double fino, bp_pt *v) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (!(isfinite(p[i].x) && isfinite(p[i].y))) return 0;
        if (m == 0 || hypot(p[i].x - v[m - 1].x, p[i].y - v[m - 1].y) > 4.0 * fino) v[m++] = p[i];
    }
    while (m > 1 && hypot(v[0].x - v[m - 1].x, v[0].y - v[m - 1].y) <= 4.0 * fino) m--;
    if (m < 3) return 0;
    double area = 0.0;
    for (int i = 0; i < m; i++) {
        const bp_pt a = v[i], b = v[(i + 1) % m];
        area += (a.x - v[0].x) * (b.y - v[0].y) - (b.x - v[0].x) * (a.y - v[0].y);
    }
    if (area < 0.0) {
        for (int i = 0, k = m - 1; i < k; i++, k--) {
            const bp_pt t = v[i];
            v[i] = v[k];
            v[k] = t;
        }
    }
    /* siempre gira a la izquierda y da una sola vuelta: cada coordenada sube una vez y baja una */
    int vueltas = 0;
    double ex = 0.0, ey = 0.0;
    for (int i = 0; i < 2 * m; i++) {
        const bp_pt a = v[i % m], b = v[(i + 1) % m], c = v[(i + 2) % m];
        const double dx = b.x - a.x, dy = b.y - a.y;
        if (dx * (c.y - b.y) - dy * (c.x - b.x) < -fino * hypot(dx, dy)) return 0;
        if (dx * (c.x - b.x) + dy * (c.y - b.y) < 0.0 && dx * (c.y - b.y) - dy * (c.x - b.x) <= fino * hypot(dx, dy)) return 0;
        const double sx = fabs(dx) > fino ? dx : ex, sy = fabs(dy) > fino ? dy : ey;
        if (i >= m) vueltas += (sx < 0.0) != (ex < 0.0);
        if (i >= m) vueltas += (sy < 0.0) != (ey < 0.0);
        ex = sx;
        ey = sy;
    }
    return vueltas <= 4 ? m : 0;
}

/* Dónde está el lado s respecto al lazo convexo de vértices v: 1, dentro; 0, fuera; -1, lo corta o lo roza. */
static int bp_pz_lado_en(const bp_pt *v, int n, const double s[4], double fino) {
    bool dentro = true;
    for (int i = 0, k = n - 1; i < n; k = i++) {
        const double dx = v[i].x - v[k].x, dy = v[i].y - v[k].y, r = fino * hypot(dx, dy);
        const double a = dx * (s[1] - v[k].y) - dy * (s[0] - v[k].x), b = dx * (s[3] - v[k].y) - dy * (s[2] - v[k].x);
        if (a < -r && b < -r) return 0;
        dentro = dentro && a > r && b > r;
    }
    if (dentro) return 1;
    const double dx = s[2] - s[0], dy = s[3] - s[1], r = fino * hypot(dx, dy);
    int lados = 0;
    for (int i = 0; i < n && lados != 3; i++) {
        const double d = dx * (v[i].y - s[1]) - dy * (v[i].x - s[0]);
        lados |= d > r ? 1 : d < -r ? 2 : 3;
    }
    return lados == 3 ? -1 : 0;
}

/* Los lazos de node, de lados l, cada uno del lazo de[i] (-1 si es de un rectángulo). rectos: también se buscan entre los
 * de lados en los ejes. Si no hay memoria o son demasiados, ninguno. */
static void bp_pz_lazos_hacer(const bp_pat_node *node, double fino, bool rectos, const double (*l)[4], const int *de, int n,
                              bp_pz_lazos *Z) {
    size_t vertices = 0;
    memset(Z, 0, sizeof(*Z));
    for (int i = 0; i < node->n_ops; i++) {
        const bp_pat_op *op = &node->ops[i];
        for (int s = 0; op->pts && s < op->n_subs; s++) {
            vertices += op->subs[s].count > 0 ? (size_t)op->subs[s].count : 0;
            Z->n++;
        }
    }
    if (Z->n == 0 || Z->n > BP_PZ_LAZOS) goto nada;
    Z->l = (bp_pz_lazo *)calloc((size_t)Z->n, sizeof(*Z->l));
    Z->primero = (int *)malloc((size_t)node->n_ops * sizeof(*Z->primero));
    Z->v = (bp_pt *)malloc((vertices + 1) * sizeof(*Z->v));
    Z->dentro = (bool *)calloc((size_t)Z->n * (size_t)Z->n, sizeof(*Z->dentro));
    if (!Z->l || !Z->primero || !Z->v || !Z->dentro) goto nada;
    int k = 0, nv = 0;
    for (int i = 0; i < node->n_ops; i++) {
        const bp_pat_op *op = &node->ops[i];
        Z->primero[i] = k;
        for (int s = 0; op->pts && s < op->n_subs; s++, k++) {
            bp_pz_lazo *z = &Z->l[k];
            const bp_pt *p = op->pts + op->subs[s].start;
            const int m = op->subs[s].count;
            if (m < 3 || (!rectos && bp_pz_recto(p, m, fino))) continue;
            z->v0 = nv;
            z->n = bp_pz_convexo(p, m, fino, Z->v + nv);
            if (z->n == 0) continue;
            z->suelto = true;
            z->caja[0] = z->caja[2] = Z->v[nv].x;
            z->caja[1] = z->caja[3] = Z->v[nv].y;
            for (int j = nv; j < nv + z->n; j++) {
                z->caja[0] = fmin(z->caja[0], Z->v[j].x); z->caja[2] = fmax(z->caja[2], Z->v[j].x);
                z->caja[1] = fmin(z->caja[1], Z->v[j].y); z->caja[3] = fmax(z->caja[3], Z->v[j].y);
            }
            nv += z->n;
        }
    }
    const double cerca = 4.0 * fino;
    double trabajo = 0.0;
    for (k = 0; k < Z->n; k++) {
        bp_pz_lazo *z = &Z->l[k];
        for (int i = 0; i < n && z->suelto; i++) {
            const double *s = l[i];
            if (de[i] == k || fmax(s[0], s[2]) < z->caja[0] - cerca || fmin(s[0], s[2]) > z->caja[2] + cerca ||
                fmax(s[1], s[3]) < z->caja[1] - cerca || fmin(s[1], s[3]) > z->caja[3] + cerca) {
                continue;
            }
            trabajo += z->n;
            const int donde = bp_pz_lado_en(Z->v + z->v0, z->n, s, cerca);
            if (donde < 0 || (donde > 0 && de[i] < 0)) z->suelto = false;
            else if (donde > 0) Z->dentro[k * Z->n + de[i]] = true;
        }
        if (trabajo > BP_PZ_LAZOS_TRABAJO) goto nada;
    }
    /* Con algo que no es un lazo suelto dentro, tampoco lo es: lo que está dentro de uno de dentro también lo está en él,
     * así que basta mirarlo una vez, con los que cortan a otros. hondo guarda mientras tanto si lo sigue siendo. */
    for (k = 0; k < Z->n; k++) {
        Z->l[k].hondo = Z->l[k].suelto;
        for (int i = 0; i < Z->n; i++) {
            if (Z->dentro[k * Z->n + i] && !Z->l[i].suelto) Z->l[k].hondo = 0;
        }
    }
    for (k = 0; k < Z->n; k++) Z->l[k].suelto = Z->l[k].hondo != 0;
    for (k = 0; k < Z->n; k++) {
        Z->l[k].hondo = 0;
        for (int i = 0; i < Z->n; i++) Z->l[k].hondo += Z->l[i].suelto && Z->dentro[i * Z->n + k];
    }
    return;
nada:
    bp_pz_lazos_soltar(Z);
}

/* ¿Contiene la figura op al punto, sin contar sus lazos quitados? Los de op empiezan en quitado. */
static bool bp_pz_dentro_sin(const bp_pat_op *op, const bool *quitado, double x, double y) {
    int vueltas = 0;
    for (int s = 0; s < op->n_subs; s++) {
        const bp_pt *p = op->pts + op->subs[s].start;
        const int n = op->subs[s].count;
        if (quitado[s] || n < 3) continue;
        for (int i = 0, k = n - 1; i < n; k = i++) {
            const bool sube = p[k].y <= y;
            if (sube == (p[i].y <= y)) continue;
            const double d = (p[i].x - p[k].x) * (y - p[k].y) - (x - p[k].x) * (p[i].y - p[k].y);
            if (sube && d > 0.0) vueltas++;
            if (!sube && d < 0.0) vueltas--;
        }
    }
    return op->even_odd ? (vueltas & 1) != 0 : vueltas != 0;
}
