/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que se ve de un patrón hijo en cada sitio de la celda que lo usa (Kripta Studios, 2026-12-29). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/patrones/kripta_patron_media_area.inc lo incluye.
 *
 * El espacio de un patrón hijo es el de la celda que lo usa (ISO 32000-1, 8.7.3.1): dónde cae cada una de sus celdas
 * respecto a la de fuera es fijo. Si una figura deja ver solo un trozo del hijo, su color medio es el de ese trozo y no el
 * de todo el hijo: media celda rellena con un hijo de dos franjas puede enseñar solo una. Aquí se integra el hijo en cada
 * hoja del árbol de cortes de la celda, y en lo que se ve de cada figura en las hojas mixtas. Esas medias valen para la de
 * la celda, para los hijos demasiado pequeños para bajar a ellos y para las muestras.
 *
 * Un hijo que se ve igual en todas partes (!vario) no pasa por aquí. El trabajo está acotado por celda y por relleno
 * (BP_PV_NODO y BP_PV_ARBOL); agotado, vale la media del hijo. */

/* Suma en s la integral del hijo ch en el polígono convexo q (los dos en el espacio de ch), de área area, con n muestras. */
static void bp_pv_muestras(const bp_pat_node *ch, const bp_pa_pol *q, double area, int n, double s[4]) {
    for (int t = 1; t + 1 < q->n; t++) { /* en abanico; cada triángulo, las que le tocan */
        const double ax = q->x[t] - q->x[0], ay = q->y[t] - q->y[0], bx = q->x[t + 1] - q->x[0], by = q->y[t + 1] - q->y[0];
        const double suya = 0.5 * fabs(ax * by - bx * ay);
        const int m = (int)ceil(n * suya / area);
        double suma[4] = {0.0, 0.0, 0.0, 0.0};
        for (int i = 0; i < m; i++) {
            double a, b;
            bp_pv_punto(i, &a, &b);
            if (a + b > 1.0) {
                a = 1.0 - a;
                b = 1.0 - b;
            }
            float c[4];
            bp_pat_eval_sample(ch, q->x[0] + a * ax + b * bx, q->y[0] + a * ay + b * by, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0, c, &c[3]);
            for (int k = 0; k < 4; k++) suma[k] += c[k];
        }
        for (int k = 0; k < 4 && m > 0; k++) s[k] += suya * suma[k] / m;
    }
}

/* Suma en s, veces veces, la integral de e->p en el polígono convexo q de su espacio, celda a celda: así el tope de trabajo
 * de bp_pa_nodo es para cada una, y lo que no quepa en él se mira con muestras solo ahí. false si no es exacta. */
static bool bp_pv_celdas(bp_pv_obra *V, const bp_pa_est *e, const bp_pa_pol *q, double veces, double s[4]) {
    const bp_pat_node *ch = e->p;
    const double entera = ch->xstep * ch->ystep;
    double c[4];
    bool exacta = true;
    bp_pa_caja(q, c);
    const double i0 = floor((c[0] - ch->bx0) * ch->inv_xstep), j0 = floor((c[1] - ch->by0) * ch->inv_ystep);
    const int ni = (int)(floor((c[2] - ch->bx0) * ch->inv_xstep) - i0) + 1, nj = (int)(floor((c[3] - ch->by0) * ch->inv_ystep) - j0) + 1;
    bp_pa_pol resto[2], fila[2], columna, celda;
    resto[0] = *q;
    for (int i = 0; i < ni && resto[i & 1].n >= 3; i++) {
        bp_pa_partir(&resto[i & 1], false, ch->bx0 + (i0 + i + 1.0) * ch->xstep, &columna, &resto[~i & 1]);
        fila[0] = columna;
        for (int j = 0; j < nj && fila[j & 1].n >= 3; j++) {
            bp_pa_partir(&fila[j & 1], true, ch->by0 + (j0 + j + 1.0) * ch->ystep, &celda, &fila[~j & 1]);
            if (celda.n < 3) continue;
            const double area = fabs(bp_pa_area(&celda));
            if (!(area > 1e-12 * entera)) continue;
            double t[4];
            for (int k = 0; k < 4; k++) t[k] = area * ch->pa_media[k];
            V->queda--;
            if (area < entera * (1.0 - 1e-12) && V->queda > 0) {
                bp_pa_copiar(&celda, &celda, -(i0 + i) * ch->xstep, -(j0 + j) * ch->ystep);
                bp_pa_acum ac = {.rapido = false};
                bp_pa_pol trozo = celda; /* bp_pa_kd lo gasta */
                bp_pa_kd(e, 0, &trozo, &ac);
                V->queda -= ac.trabajo;
                const int cuesta = bp_pv_cuesta(ch), n = V->queda / cuesta < BP_PV_MUESTRAS ? V->queda / cuesta : BP_PV_MUESTRAS;
                exacta = exacta && !ac.dudoso;
                if (!ac.dudoso) {
                    for (int k = 0; k < 4; k++) t[k] = ac.s[k] / e->jac;
                } else if (n >= BP_PV_MUESTRAS_MIN) {
                    V->queda -= n * cuesta;
                    for (int k = 0; k < 4; k++) t[k] = 0.0;
                    bp_pv_muestras(ch, &celda, area, n, t);
                }
            } else {
                exacta = exacta && V->queda > 0;
            }
            for (int k = 0; k < 4; k++) s[k] += veces * t[k];
        }
    }
    return exacta;
}

/* Los tramos de [a, b] en un eje del hijo, de paso p y origen o: todas sus vueltas enteras (una celda, *veces veces) y lo
 * que sobra. */
static int bp_pv_tramos(double a, double b, double o, double p, double t[2][2], double veces[2]) {
    int n = 0;
    const double vueltas = floor((b - a) / p + 1e-9);
    if (vueltas >= 1.0) {
        t[n][0] = o;
        t[n][1] = o + p;
        veces[n++] = vueltas;
        a += vueltas * p;
    }
    if (b - a > 1e-9 * p || n == 0) {
        t[n][0] = a;
        t[n][1] = b;
        veces[n++] = 1.0;
    }
    return n;
}

/* La integral de lo que pinta el hijo ch en el polígono convexo q, de área area, los dos en el espacio de V->node: color
 * premultiplicado y cobertura. recto: q es un rectángulo en los ejes. false si no es exacta. */
static bool bp_pv_integral(bp_pv_obra *V, const bp_pat_node *ch, const bp_pa_pol *q, double area, bool recto, double s[4]) {
    for (int k = 0; k < 4; k++) s[k] = area * ch->pa_media[k];
    if (V->queda <= 0) return false;
    const bp_mat im = ch->inv_matrix;
    bp_pa_pol h;
    h.n = q->n;
    for (int i = 0; i < q->n; i++) {
        h.x[i] = im.a * q->x[i] + im.c * q->y[i] + im.e;
        h.y[i] = im.b * q->x[i] + im.d * q->y[i] + im.f;
    }
    double c[4];
    bp_pa_caja(&h, c);
    /* Como si la celda de V->node midiera BP_PV_LADO píxeles de lado. */
    const double ex = BP_PV_LADO * V->node->inv_xstep, ey = BP_PV_LADO * V->node->inv_ystep;
    bp_pa_est fuera = {.p = V->node, .D = {ex, 0.0, 0.0, ey}, .prof = -1, .corta = BP_PA_CELDA * BP_PA_CELDA, .pieza = -1.0};
    bp_pa_est e;
    bp_pa_bajar(&fuera, ch, &e);
    if (e.menuda || !(e.jac > 0.0)) return true; /* no se distingue de su media */
    double suma[4] = {0.0, 0.0, 0.0, 0.0};
    bool exacta = true;
    if (recto && ((im.b == 0.0 && im.c == 0.0) || (im.a == 0.0 && im.d == 0.0))) {
        /* Sus vueltas enteras se integran una vez, sean las que sean. */
        double tx[2][2], ty[2][2], vx[2], vy[2];
        const int nx = bp_pv_tramos(c[0], c[2], ch->bx0, ch->xstep, tx, vx), ny = bp_pv_tramos(c[1], c[3], ch->by0, ch->ystep, ty, vy);
        for (int j = 0; j < ny; j++) {
            for (int i = 0; i < nx; i++) {
                const bp_pa_pol r = {4, {tx[i][0], tx[i][1], tx[i][1], tx[i][0]}, {ty[j][0], ty[j][0], ty[j][1], ty[j][1]}};
                exacta = bp_pv_celdas(V, &e, &r, vx[i] * vy[j], suma) && exacta;
            }
        }
    } else {
        if (!(((c[2] - c[0]) * ch->inv_xstep + 1.0) * ((c[3] - c[1]) * ch->inv_ystep + 1.0) < BP_PV_CELDAS)) return false; /* tantas, que da igual */
        exacta = bp_pv_celdas(V, &e, &h, 1.0, suma);
    }
    const double jac = fabs(ch->matrix.a * ch->matrix.d - ch->matrix.b * ch->matrix.c);
    for (int k = 0; k < 4; k++) s[k] = jac * suma[k];
    return exacta;
}

/* El color medio (premultiplicado, con su cobertura) de la figura d de V->node donde su integral, en un área area, es s; y
 * lo apunta para la media de la figura. */
static void bp_pv_color(bp_pv_obra *V, int d, const double s[4], double area, float c[4]) {
    const bp_pat_node *ch = V->node->ops[d].child;
    bool igual = true;
    for (int k = 0; k < 4; k++) {
        c[k] = bp_clampf((float)(s[k] / area), 0.0f, 1.0f);
        igual = igual && fabsf(c[k] - ch->pa_media[k]) < 1e-6f;
    }
    if (igual) memcpy(c, ch->pa_media, 4 * sizeof(*c));
    if (ch->pa_media[3] >= 1.0f) c[3] = 1.0f;
    for (int k = 0; k < 4; k++) V->suma[d][k] += area * c[k];
    V->suma[d][4] += area;
}

static void bp_pv_hoja(bp_pv_obra *V, int d, double x0, double y0, double x1, double y1, float c[4]) {
    const bp_pa_pol q = {4, {x0, x1, x1, x0}, {y0, y0, y1, y1}};
    const double area = (x1 - x0) * (y1 - y0);
    double s[4];
    (void)bp_pv_integral(V, V->node->ops[d].child, &q, area, true, s);
    bp_pv_color(V, d, s, area, c);
}

/* Los colores de las mixtas m (nm) y de sus piezas p, con vértices en v. fondos y de, como en bp_pz_lista. Cada figura tiene
 * un color en cada mixta, el medio de todo lo que se ve de ella ahí: el fondo se ve donde no hay piezas, y una pieza, donde
 * no tiene otras dentro. Así, lo que suma una pieza y lo que quita la de dentro casan. */
static void bp_pv_mixtas(bp_pv_obra *V, bp_pz_mixta *m, int nm, bp_pz_pieza *p, const double *v, const int *fondos,
                         const int (*de)[2]) {
    const bp_pat_node *node = V->node;
    for (int i = 0; i < nm; i++) {
        const int p1 = m[i].p0 + m[i].n;
        const double w = BP_PZ_CUADROS / m[i].ix, h = BP_PZ_CUADROS / m[i].iy;
        for (int d = 0; d < node->n_ops; d++) {
            const bp_pat_node *ch = node->ops[d].child;
            if (!ch || !ch->vario) continue;
            bool esta = fondos[i] == d;
            for (int k = m[i].p0; k < p1 && !esta; k++) esta = de[k][0] == d || de[k][1] == d;
            if (!esta) continue;
            double s[4] = {0.0, 0.0, 0.0, 0.0}, area = 0.0, parte[4];
            bool exacta = true;
            if (fondos[i] == d) {
                const bp_pa_pol q = {4, {m[i].x0, m[i].x0 + w, m[i].x0 + w, m[i].x0}, {m[i].y0, m[i].y0, m[i].y0 + h, m[i].y0 + h}};
                area = w * h;
                exacta = bp_pv_integral(V, ch, &q, area, true, s);
            }
            for (int k = m[i].p0; k < p1; k++) {
                const double signo = (de[k][0] == d) - (de[k][1] == d);
                if (signo == 0.0 || !(p[k].area > 0.0)) continue;
                const bp_pz_verts z = bp_pz_vertices(v, &p[k]);
                bp_pa_pol q;
                q.n = p[k].n;
                for (int j = 0; j < q.n; j++) {
                    q.x[j] = p[k].cx + z.x[j];
                    q.y[j] = p[k].cy + z.y[j];
                }
                exacta = bp_pv_integral(V, ch, &q, p[k].area, false, parte) && exacta;
                for (int c = 0; c < 4; c++) s[c] += signo * parte[c];
                area += signo * p[k].area;
            }
            /* de una resta de cosas aproximadas no sale nada bueno si queda poco */
            if (!(area > (exacta ? 1e-6 : 0.05) * w * h)) continue;
            float c[4];
            bp_pv_color(V, d, s, area, c);
            if (fondos[i] == d) {
                memcpy(m[i].pm, c, sizeof(m[i].pm));
                m[i].a = c[3];
            }
            for (int k = m[i].p0; k < p1; k++) {
                if (de[k][0] == d) {
                    memcpy(p[k].pm, c, sizeof(p[k].pm));
                    p[k].a = c[3];
                }
                if (de[k][1] == d) {
                    memcpy(p[k].pm_fuera, c, sizeof(p[k].pm_fuera));
                    p[k].a_fuera = c[3];
                }
            }
        }
        for (int k = m[i].p0; k < p1; k++) bp_pz_pieza_cambio(&p[k]);
        bp_pz_mixta_media(&m[i], p);
    }
}

/* Lo que queda por gastar en el nodo; sin cuenta del relleno (un nodo afinado o aligerado), lo de un nodo. */
static int bp_pv_queda(const bp_pat_node *node) {
    return node->pv_queda && *node->pv_queda < BP_PV_NODO ? *node->pv_queda : BP_PV_NODO;
}

/* Al acabar con el nodo de V: la media de lo que se ve de cada figura. */
static void bp_pv_acabar(bp_pv_obra *V) {
    if (V->node->pv_queda) *V->node->pv_queda -= bp_pv_queda(V->node) - V->queda;
    for (int i = 0; V->suma && i < V->node->n_ops; i++) {
        bp_pat_op *op = &V->node->ops[i];
        op->con_vista = V->suma[i][4] > 0.0;
        for (int k = 0; k < 4 && op->con_vista; k++) op->vista[k] = (float)(V->suma[i][k] / V->suma[i][4]);
    }
    free(V->suma);
}

/* ¿Puede no verse igual en toda la celda? */
static bool bp_pv_vario(const bp_pat_node *node) {
    if (node->n_ops == 0) return false;
    if (!node->pa_ok || node->n_pa > 1 || node->pa[0].mixta) return true;
    return node->pa[0].hijo && node->pa[0].hijo->vario;
}
