/* SPDX-License-Identifier: AGPL-3.0-only */
/* Celdas de los patrones con las curvas aplanadas a la escala a la que se ven (Kripta Studios, 2026-12-23). Obra derivada
 * de Kret-PDF-Engine v0.1.0 (no0bie). src/patrones/kripta_patron_media_area.inc lo incluye.
 *
 * Una curva se aplana al leer la celda, sin saber a qué escala se va a ver. En una celda de un par de píxeles, un círculo
 * de treinta y tantos lados cuesta lo que uno grande y no se distingue de otro de ocho. Aquí se quitan los vértices
 * seguidos de una curva mientras lo que queda entre la cuerda y ellos no llegue a un área, y los que se dejan se separan
 * para compensar parte del área que se pierde: lo que falta en unos sitios sobra al lado. Las esquinas no se tocan. */

#define BP_PA_LIGERO (1.0 / 512.0) /* área (px²) entre la curva y cada lado que la sustituye */
#define BP_PA_LIGERO_MIN 3         /* 4 elevado a esto: lo más que se quita, en celdas partidas por área */
#define BP_PA_ESQUINA 0.8          /* coseno del giro desde el que un vértice es una esquina */

/* Quita vértices del subcamino p, de n, y deja en o los que quedan (a lo más n), dentro de caja. Devuelve cuántos. */
static int bp_pa_aligerar_sub(const bp_pt *p, int n, double tope, const double caja[4], bp_pt *o) {
    int *queda = (int *)malloc((size_t)(n + 1) * (sizeof(int) + 2 * sizeof(double)) + sizeof(double));
    if (!queda || n < 6) {
        free(queda);
        memcpy(o, p, (size_t)n * sizeof(*o));
        return n;
    }
    double *giro = (double *)(((uintptr_t)(queda + n + 1) + 7u) & ~(uintptr_t)7u); /* de cada vértice; INFINITY, esquina */
    double *flecha = giro + n;                                                      /* de cada tramo, con signo */
    int primero = 0, m = 0;
    for (int i = n - 1; i >= 0; i--) {
        const bp_pt a = p[i > 0 ? i - 1 : n - 1], b = p[i], c = p[i + 1 < n ? i + 1 : 0];
        const double x0 = b.x - a.x, y0 = b.y - a.y, x1 = c.x - b.x, y1 = c.y - b.y;
        const double cruz = x0 * y1 - x1 * y0, punto = x0 * x1 + y0 * y1;
        giro[i] = punto > BP_PA_ESQUINA * sqrt((x0 * x0 + y0 * y0) * (x1 * x1 + y1 * y1)) ? cruz / punto : INFINITY;
        if (isinf(giro[i])) primero = i;
    }
    for (int a = 0; a < n;) { /* desde primero */
        const bp_pt A = p[(primero + a) % n];
        double area = 0.0, vuelta = 0.0;
        int b = a + 1;
        for (; b < n; b++) { /* ¿se puede quitar b? */
            const double g = giro[(primero + b) % n];
            const bp_pt B = p[(primero + b) % n], C = p[(primero + b + 1) % n];
            const double mas = 0.5 * ((B.x - A.x) * (C.y - A.y) - (C.x - A.x) * (B.y - A.y));
            if (isinf(g) || g * vuelta < 0.0 || fabs(vuelta + g) > 1.2 || !(fabs(area + mas) <= tope)) break;
            vuelta += g;
            area += mas;
        }
        const bp_pt B = p[(primero + b) % n];
        const double cuerda = hypot(B.x - A.x, B.y - A.y);
        flecha[m] = cuerda > 0.0 ? area / cuerda : 0.0;
        queda[m++] = (primero + a) % n;
        a = b;
    }
    if (m < 3) {
        memcpy(o, p, (size_t)n * sizeof(*o));
        free(queda);
        return n;
    }
    for (int i = 0; i < m; i++) {
        const int k = queda[i];
        const bp_pt a = p[queda[i > 0 ? i - 1 : m - 1]], b = p[queda[i + 1 < m ? i + 1 : 0]];
        const double dx = b.x - a.x, dy = b.y - a.y, l = hypot(dx, dy);
        const double d = isinf(giro[k]) || !(l > 0.0) ? 0.0 : 0.5 * (flecha[i] + flecha[i > 0 ? i - 1 : m - 1]) / l;
        o[i].x = bp_clampd(p[k].x + d * dy, caja[0], caja[2]);
        o[i].y = bp_clampd(p[k].y - d * dx, caja[1], caja[3]);
    }
    free(queda);
    return m;
}

/* node con sus paths aligerados, preparado; NULL si no salen bastantes vértices menos, no hay memoria o no puede ser. */
static bp_pat_node *bp_pa_aligerar(const bp_pat_node *node, double tope) {
    bp_arena *arena = node->pa_arena;
    bp_pat_node *o = (bp_pat_node *)bp_arena_alloc(arena, sizeof(*o));
    bp_pat_op *ops = (bp_pat_op *)bp_arena_alloc(arena, (size_t)node->n_ops * sizeof(*ops));
    if (!o || !ops) return NULL;
    int antes = 0, ahora = 0;
    memcpy(ops, node->ops, (size_t)node->n_ops * sizeof(*ops));
    for (int i = 0; i < node->n_ops; i++) {
        bp_pat_op *op = &ops[i];
        if (!op->pts) continue;
        const double caja[4] = {op->x0, op->y0, op->x1, op->y1};
        op->pts = (bp_pt *)bp_arena_alloc(arena, (size_t)op->n_pts * sizeof(*op->pts));
        op->subs = (bp_pat_subpath *)bp_arena_alloc(arena, (size_t)op->n_subs * sizeof(*op->subs));
        if (!op->pts || !op->subs) return NULL;
        int n = 0;
        for (int s = 0; s < op->n_subs; s++) {
            const bp_pat_subpath sub = node->ops[i].subs[s];
            op->subs[s] = sub;
            op->subs[s].start = n;
            op->subs[s].count = bp_pa_aligerar_sub(node->ops[i].pts + sub.start, sub.count, tope, caja, op->pts + n);
            n += op->subs[s].count;
        }
        antes += op->n_pts;
        op->n_pts = n;
        ahora += n;
    }
    if (4 * ahora > 3 * antes) return NULL;
    for (int i = 0; i < node->n_ops; i++) {
        if (ops[i].pts && !bp_pat_poly_franjas(&ops[i], arena)) return NULL;
    }
    *o = *node;
    o->ops = ops;
    o->pa = NULL;
    o->pa_rejilla = NULL;
    o->pa_piezas = NULL;
    o->pa_hijos = NULL;
    o->n_pa_hijos = 0;
    o->pv_queda = NULL;
    bp_pa_preparar(o, arena);
    return o->pa_ok ? o : NULL;
}

/* El nodo con el que se pinta p si un área de 1 en su espacio mide jac px². */
static const bp_pat_node *bp_pa_a_escala(const bp_pat_node *p, double jac) {
    if (!p->pa_piezas || !p->pa_arena) return p;
    const double celda = p->xstep * p->ystep, area = BP_PA_LIGERO / jac;
    double tope = celda;
    int k = 0;
    for (; k < BP_PA_LIGEROS + BP_PA_LIGERO_MIN && (k < BP_PA_LIGERO_MIN || tope > area); k++) tope *= 0.25;
    k -= BP_PA_LIGERO_MIN;
    if (k >= BP_PA_LIGEROS) return p;
    bp_pat_node *n = (bp_pat_node *)p; /* solo se apunta lo que ya se ha mirado: el nodo es del relleno que lo pinta */
    if (!n->pa_mirado[k]) {
        n->pa_mirado[k] = true;
        n->pa_ligero[k] = bp_pa_aligerar(p, tope);
    }
    return p->pa_ligero[k] ? p->pa_ligero[k] : p;
}
