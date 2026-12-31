/* SPDX-License-Identifier: AGPL-3.0-only */
/* C1 (Kripta Studios, 2026-12-23): recortes que cortan alguna horizontal en más de un tramo (polígonos no convexos, con
 * agujeros, de varios trayectos o que se cruzan), por franjas como los demás. Solo se incluye desde
 * kripta_recortes_lote_franjas.inc.
 *
 * Para un solo contorno se conserva la cobertura de área de C1: cada subfila pierde los huecos del recorte
 * (kripta_recortes_tramos.inc). Con varias subrutas, o si los huecos no caben, se vuelve a la máscara binaria.
 *
 * En la máscara binaria, como en K0, la fila se cierra (lo parcial se materializa y la máscara queda viva donde el área es >= 0,5) y
 * mueren los píxeles con cobertura < 0,5, con la cuenta de scanline_fill_worker (c1_tramos). La fila cerrada es
 * binaria: su parte viva son los píxeles vivos de la máscara, enteros. Ahí el relleno pendiente sigue pendiente, y solo
 * lo recibe el píxel que muere. Al cerrar una fila uniforme, los píxeles que eran parciales y siguen vivos quedan con un
 * color propio (c1_sueltos), que casi siempre tapa el relleno siguiente: hasta saberlo no se escribe el resto de la fila.
 *
 * En los recortes binarios, en casi todas las filas no muere nada. c1_franja_varios lo sabe sin contar la
 * cobertura: entre vértices, una arista corta las cuatro subfilas de la fila en x repartidas por igual alrededor de su
 * corte c con el centro de la fila, así que lo que tapa del píxel p es 1/2 o más si y solo si p + 1/2 queda de su lado
 * de c. Con las aristas a más de un píxel unas de otras, los que pueden morir son los que tienen el centro en un hueco
 * entre dos aristas (con el margen C1_VARIOS_M), y si ninguno está vivo la fila no cambia. Donde no se sabe (un vértice en
 * la fila, aristas que se cruzan o se juntan), se cuenta. */

/* Aristas a la vista de la franja con las que se prueban los huecos; con más, se cuenta en todas las filas. */
#define C1_VARIOS_MAX 32
_Static_assert(KRIPTA_C1_FILAS < 32, "c1_franja_varios: un bit por fila de la franja, y uno más");
/* Margen de los huecos en px, muy por encima del redondeo de las x (float), que crece con el ancho. */
#define C1_VARIOS_M(w) (0.01 + 1e-6 * (double)(w))

/* ¿Es la parte viva de la fila su vano entero (los píxeles vivos de la máscara, sin fracciones)? */
static inline bool c1_fila_binaria(const c1_fila *f) {
    return f->nv == 0 && c1_m4_todos((c1_v4_de(f->xl) == c1_v4_todo((float)f->lx0)) & (c1_v4_de(f->xr) == c1_v4_todo((float)f->lx1)));
}

/* El vano de la fila binaria, sin los píxeles muertos de los extremos. */
static void c1_vano_binario(c1_fila *f, const uint8_t *m) {
    int a = f->lx0, z = f->lx1;
    while (a < z && !m[a]) a++;
    while (z > a && !m[z - 1]) z--;
    if (a >= z) {
        c1_fila_vacia(f);
        return;
    }
    f->lx0 = a;
    f->lx1 = z;
    f->nv = 0;
    for (int k = 0; k < 4; k++) {
        f->xl[k] = (float)a;
        f->xr[k] = (float)z;
    }
}

/* Píxeles vivos de una fila uniforme que no tienen ni su color m ni el pendiente, sino el suyo c, desde la operación seq. */
#define C1_SUELTOS 8
typedef struct c1_sueltos {
    long long seq;
    int n, px[C1_SUELTOS];
    c1_v4 c[C1_SUELTOS];
} c1_sueltos;

/* Cierra la fila y antes de la operación seq, como c1_cerrar_fila, y la deja binaria. Si es uniforme y tiene pocos
 * píxeles parciales, solo se escriben esos (los que siguen vivos van a X) y lo pendiente sigue pendiente. */
static void c1_fila_a_enteros(bp_c1_lote *l, int y, long long seq, c1_sueltos *X) {
    c1_fila *f = &l->F[y];
    uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
    int n = 0;
    c1_cursor q = c1_llenos_vano(l, y);
    if (f->uni && (q.fa - f->lx0) + (f->lx1 - q.fb) <= C1_SUELTOS) {
        const float *rgb = c1_pend(l, y);
        const c1_v4 dif = rgb ? c1_dif(rgb, f->m) : c1_v4_todo(0.0f);
        for (int px = f->lx0; px < f->lx1; px++) {
            if (px == q.fa) {
                px = q.fb - 1;
                c1_llenos_sigue(l, y, &q);
                continue;
            }
            if (!m[px]) continue;
            float a = c1_area_viva(l, y, px, &q);
            if (rgb && a > 0.0f) c1_depositar(&d[(size_t)px * 4u], dif, a);
            if (a < 0.5f) {
                m[px] = 0;
                continue;
            }
            X->px[n] = px;
            X->c[n++] = c1_v4_de(&d[(size_t)px * 4u]);
        }
        X->n = n;
        X->seq = seq;
    } else {
        c1_cerrar_fila(l, y, seq);
        c1_desunificar(l, y);
    }
    c1_vano_binario(f, m);
}

/* Los sueltos X de la fila y, tras matar píxeles con el pendiente: recuperan su color, y los muertos dejan de contar. */
static void c1_sueltos_reponer(bp_c1_lote *l, int y, c1_sueltos *X) {
    const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
    int n = 0;
    for (int i = 0; i < X->n; i++) {
        memcpy(&d[(size_t)X->px[i] * 4u], &X->c[i], sizeof X->c[i]);
        if (!m[X->px[i]]) continue;
        X->px[n] = X->px[i];
        X->c[n++] = X->c[i];
    }
    X->n = n;
}

/* La fila y, antes de otra operación que la toque. Si un relleno posterior a sus sueltos X la ha cubierto entera, da igual
 * de qué color sean y pasan a ser del de la fila; si no, se materializa lo demás y deja de ser uniforme. */
static void c1_sueltos_saldar(bp_c1_lote *l, int y, c1_sueltos *X) {
    if (X->n == 0) return;
    c1_fila *f = &l->F[y];
    float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
    const long long bseq = l->B[y / KRIPTA_C1_FILAS].bseq;
    if ((bseq > f->pseq ? bseq : f->pseq) > X->seq) {
        const c1_v4 c = {f->m[0], f->m[1], f->m[2], 1.0f};
        for (int i = 0; i < X->n; i++) memcpy(&d[(size_t)X->px[i] * 4u], &c, sizeof c);
    } else {
        c1_materializar_fila(l, y, X->seq);
        c1_sueltos_reponer(l, y, X);
        c1_desunificar(l, y);
    }
    X->n = 0;
}

/* Los píxeles vivos de [a, b) mueren, con el pendiente rgb (NULL: ninguno). false si no había ninguno. */
static bool c1_matar_tramo(float *d, uint8_t *m, int a, int b, const float *rgb) {
    if (!c1_hay_vivo(m, a, b)) return false;
    if (rgb) c1_vivos_opacos(d, m, a, b, rgb);
    memset(m + a, 0, (size_t)(b - a));
    return true;
}

/* Cortes de la subfila ys con las *n aristas activas act, como c1_cortes, y act queda en el orden de los cortes (y detrás
 * las que no cortan): la subfila siguiente los encuentra casi ordenados. xs: sitio para 2 n cortes; otras: para n + 1 enteros. */
static int c1_cortes_orden(const bp_edge *edges, int *act, int n, int *otras, double ys, int w, bp_act_x *xs, int *winding) {
    int n_xs = 0, no = 0;
    for (int i = 0; i < n; i++) {
        const bp_edge *e = &edges[act[i]];
        if (e->ymin <= ys && ys < bp_edge_ymax(e)) {
            double ex = e->x0 + (ys - e->ymin) * e->dx_dy;
            int d = bp_edge_dir(e);
            if (ex <= 0.0) {
                *winding += d;
            } else if (ex < (double)w) {
                xs[n_xs].x = ex;
                xs[n_xs].dir = d;
                xs[n_xs].e = act[i];
                n_xs++;
                continue;
            }
        }
        otras[no++] = act[i];
    }
    memcpy(act + n_xs, otras, (size_t)no * sizeof(int));
    sort_act_x_aux(xs, n_xs, xs + n, otras);
    for (int i = 0; i < n_xs; i++) act[i] = xs[i].e;
    return n_xs;
}

/* El recorte o sobre la fila binaria y con las n aristas act (las que pueden cortarla, que cambian de orden). false si
 * no muere nada. Las aportaciones de cada subfila van de izquierda a derecha: se recorren las cuatro a la vez, por
 * tramos de píxeles con las mismas, y se suman en el orden de K0. */
static bool c1_fila_varios(bp_c1_lote *l, c1_tmp *t, const c1_op *o, int *act, int n, int y) {
    c1_fila *f = &l->F[y];
    uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
    const float *rgb = c1_pend(l, y);
    const int *lw = o->left_w ? &o->left_w[(size_t)y * 4u] : NULL;
    const int lx1 = f->lx1;
    c1_ent *e[4], *fin[4];
    int ne = 0;
    for (int k = 0; k < 4; k++) {
        int winding = lw ? lw[k] : 0;
        int n_xs = c1_cortes_orden(o->edges, act, n, t->bp, (double)y + c1_sub[k], l->w, t->xs, &winding);
        int mn = l->w, mx = -1;
        e[k] = t->E + ne;
        ne += c1_tramos_subfila(t->xs, n_xs, winding, o->eo, l->w, k, t->E + ne, &mn, &mx);
        fin[k] = t->E + ne;
    }
    bool cambio = false;
    for (int x = f->lx0; x < lx1;) {
        float suma = 0.0f;
        int sig = lx1;
        for (int k = 0; k < 4; k++) {
            c1_ent *p = e[k];
            while (p < fin[k] && (p->b < 0 ? p->a < x : p->b <= x)) p++;
            e[k] = p;
            if (p == fin[k]) continue;
            int cambia = p->a > x ? p->a : p->b < 0 ? x + 1 : p->b;
            if (cambia < sig) sig = cambia;
            if (p->a > x) continue;
            if (p->b >= 0) {
                suma += 1.0f;
                C1_OPACO(suma);
                continue;
            }
            for (; p < fin[k] && p->b < 0 && p->a == x; p++) {
                suma += p->v;
                C1_OPACO(suma);
            }
        }
        if (suma * 0.25f < 0.5f) cambio |= c1_matar_tramo(d, m, x, sig, rgb);
        x = sig;
    }
    if (cambio) c1_vano_binario(f, m);
    return cambio;
}

/* Una arista en la franja: x = x0 + dx (fila - la primera) en el centro de la fila, y las subfilas [s0, s1) que corta,
 * contadas desde la primera. */
typedef struct c1_lado {
    double x0, dx;
    int s0, s1, dir;
    const bp_edge *arista;
} c1_lado;

/* Hueco del recorte entre dos aristas (NULL: hasta el borde de la página). */
typedef struct c1_hueco { const c1_lado *a, *b; } c1_hueco;

static inline bool c1_dentro(bool eo, int vuelta) { return eo ? (vuelta & 1) != 0 : vuelta != 0; }

/* Huecos del recorte en las filas [r0, r1) de la franja, en las que cada arista de L corta todas las subfilas o ninguna, con
 * la vuelta v a su izquierda. -1 si dos aristas pasan a menos de aparte píxeles (y lo que se desvían del centro de la
 * fila): con 0, basta con que no se crucen en ninguna subfila. */
static int c1_huecos(const c1_lado *L, int n, bool eo, int v, int r0, int r1, double aparte, double mar, c1_hueco *H) {
    const c1_lado *P[C1_VARIOS_MAX];
    int np = 0;
    for (int i = 0; i < n; i++) {
        const c1_lado *q = &L[i];
        if (q->s0 > 4 * r0 || q->s1 < 4 * r1) continue;
        double x = q->x0 + q->dx * r0;
        int j = np++;
        for (; j > 0 && P[j - 1]->x0 + P[j - 1]->dx * r0 > x; j--) P[j] = P[j - 1];
        P[j] = q;
    }
    int nh = 0;
    bool dentro = c1_dentro(eo, v);
    const c1_lado *abre = NULL;
    for (int i = 0; i < np; i++) {
        const c1_lado *q = P[i];
        if (i > 0) {
            /* La distancia es lineal en la fila: basta con la primera y la última. */
            const c1_lado *p = P[i - 1];
            double sep = aparte + 2.0 * mar + 0.375 * (fabs(p->dx) + fabs(q->dx)), x = q->x0 - p->x0, dx = q->dx - p->dx;
            if (!(x + dx * r0 > sep && x + dx * (r1 - 1) > sep)) return -1;
        }
        v += q->dir;
        bool ahora = c1_dentro(eo, v);
        if (dentro && !ahora) abre = q;
        if (!dentro && ahora) H[nh++] = (c1_hueco){abre, q};
        dentro = ahora;
    }
    if (!dentro) H[nh++] = (c1_hueco){abre, NULL};
    return nh;
}

/* ¿Tiene la fila y (la r de la franja) algún píxel vivo con el centro en un hueco? */
static inline bool c1_fila_en_hueco(const bp_c1_lote *l, int y, int r, const c1_hueco *H, int nh, double mar) {
    const c1_fila *f = &l->F[y];
    const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
    for (int i = 0; i < nh; i++) {
        double a = H[i].a ? H[i].a->x0 + H[i].a->dx * r - mar - 0.5 : -1.0;
        double b = H[i].b ? H[i].b->x0 + H[i].b->dx * r + mar - 0.5 : (double)l->w;
        /* Los píxeles a < p < b; los de los extremos del vano están vivos. */
        if (!(a < (double)(f->lx1 - 1) && b > (double)f->lx0)) continue;
        if (a < (double)f->lx0 || b > (double)(f->lx1 - 1)) return true;
        if (c1_hay_vivo(m, (int)a + 1, (int)ceil(b))) return true;
    }
    return false;
}

/* c1_sueltos_saldar en las filas [lo, hi) de la franja; X, desde la primera fila de la franja. */
static __attribute__((noinline)) void c1_franja_saldar(bp_c1_lote *l, c1_sueltos *X, int lo, int hi) {
    for (int y = lo; y < hi; y++) c1_sueltos_saldar(l, y, &X[y % KRIPTA_C1_FILAS]);
}

/* La misma x que en c1_cortes en cada una de las cuatro subfilas. */
static inline c1_v4 c1_lado_fila(const bp_edge *e, int y) {
    const c1_d2 a = {0.125, 0.375}, b = {0.625, 0.875};
    double x = e->x0, y0 = e->ymin, dx = e->dx_dy;
    return c1_v4_de_d2(x + ((double)y + a - y0) * dx, x + ((double)y + b - y0) * dx);
}

/* Las filas [lo, hi) pierden los nh huecos H, con sitio para ellos. El primero puede llegar al borde izquierdo de la página
 * y el último al derecho: son los que mueven los extremos de la parte viva. */
static bool c1_filas_huecos(bp_c1_lote *l, int lo, int hi, const c1_hueco *H, int nh) {
    const bool izq = !H[0].a, der = !H[nh - 1].b;
    if (izq && der && nh == 1) {
        for (int y = lo; y < hi; y++) c1_matar_fila(l, y);
        return true;
    }
    bool cambio = false;
    for (int y = lo; y < hi; y++) {
        const c1_fila *f = &l->F[y];
        if (f->lx0 >= f->lx1) continue;
        c1_v4 iz = izq ? c1_lado_fila(H[0].b->arista, y) : c1_v4_de(f->xl);
        c1_v4 de = der ? c1_lado_fila(H[nh - 1].a->arista, y) : c1_v4_de(f->xr);
        if (!c1_m4_todos((iz <= c1_v4_de(f->xl)) & (de >= c1_v4_de(f->xr)))) cambio |= c1_fila_recorte(l, y, iz, de);
        if (nh == izq + der || f->lx0 >= f->lx1) continue;
        const float *rgb = c1_pend(l, y);
        const c1_v4 xl = c1_v4_de(f->xl), xr = c1_v4_de(f->xr);
        for (int i = izq; i < nh - der; i++) {
            cambio |= c1_fila_quitar(l, y, c1_lado_fila(H[i].a->arista, y), c1_lado_fila(H[i].b->arista, y), rgb);
        }
        if (c1_m4_alguno((xl != c1_v4_de(f->xl)) | (xr != c1_v4_de(f->xr)))) c1_fila_ajustar(l, y);
    }
    return cambio;
}

/* El recorte o sobre la fila y, con las n aristas act que pueden cortarla y en cualquier posición (vértices, cruces): cada
 * subfila pierde los huecos que salen de sus cortes. -1, sin tocar la fila, si no hay sitio para ellos; si no, si ha
 * cambiado. */
static int c1_fila_cortar(bp_c1_lote *l, c1_tmp *t, const c1_op *o, int *act, int n, int y) {
    const c1_fila *f = &l->F[y];
    const int *lw = o->left_w ? &o->left_w[(size_t)y * 4u] : NULL;
    float iz[4], de[4];
    /* Sin huecos en la fila, los del recorte no se juntan con ninguno: en cuanto una subfila pasa de C1_HUECOS, no caben. */
    const int cabe = f->nv == 0 ? C1_HUECOS : C1_HUECOS_RECORTE;
    c1_quita q;
    bool alguno = false;
    for (int k = 0; k < 4; k++) {
        const float xl = f->xl[k], xr = f->xr[k];
        iz[k] = -C1_VACIO;
        de[k] = C1_VACIO;
        q.n[k] = 0;
        if (!(xl < xr)) continue;
        int vuelta = lw ? lw[k] : 0;
        const int n_xs = c1_cortes_orden(o->edges, act, n, t->bp, (double)y + c1_sub[k], l->w, t->xs, &vuelta);
        bool dentro = c1_dentro(o->eo, vuelta);
        float a = -C1_VACIO; /* donde empieza el hueco, si se está fuera */
        for (int i = 0; i <= n_xs; i++) {
            bool ahora = true;
            float x = C1_VACIO;
            if (i < n_xs) {
                vuelta += t->xs[i].dir;
                ahora = c1_dentro(o->eo, vuelta);
                x = (float)t->xs[i].x;
            }
            if (ahora == dentro) continue;
            dentro = ahora;
            if (!ahora) {
                a = x;
                continue;
            }
            if (!(a < x) || x <= xl || a >= xr) continue;
            if (a <= xl) {
                iz[k] = x;
            } else if (x >= xr) {
                de[k] = a;
            } else {
                if (q.n[k] == cabe) return -1;
                q.h[k][q.n[k]][0] = a;
                q.h[k][q.n[k]++][1] = x;
            }
        }
        alguno |= q.n[k] > 0;
    }
    /* Los de dentro van antes: si no caben, la fila sigue como estaba. */
    int quita = 0;
    if (alguno) {
        quita = c1_fila_unir(l, y, &q, c1_pend(l, y));
        if (quita < 0) return -1;
    }
    const bool cambio = c1_fila_recorte(l, y, c1_v4_de(iz), c1_v4_de(de));
    return cambio || quita;
}

/* Cierra solo las filas que se van a tratar como binarias. */
static bool c1_fila_entera(bp_c1_lote *l, int y, const c1_op *o, c1_sueltos *X, bool *debe) {
    const c1_fila *f = &l->F[y];
    if (f->lx0 >= f->lx1 || c1_fila_binaria(f)) return false;
    if (!*debe) {
        for (int i = 0; i < KRIPTA_C1_FILAS; i++) X[i].n = 0;
        *debe = true;
    }
    c1_fila_a_enteros(l, y, o->seq, &X[y % KRIPTA_C1_FILAS]);
    return true;
}

/* Recorte de varios tramos sobre las filas vivas [lo, hi) de la franja, con los sueltos X (una por fila de la franja, ya
 * saldados) si los deja (*debe). false si ninguna fila ha cambiado. Sin integrar en c1_tarea_franja: es larga y le
 * quitaría registros al bucle de las operaciones que se saltan. */
static BP_X86_SUELTA bool c1_franja_varios(bp_c1_lote *l, c1_tmp *t, const c1_op *o, int lo, int hi,
                                           c1_sueltos *X, bool *debe, const float viva[4]) {
    int ya = lo > o->y0 ? lo : o->y0, yb = hi < o->y1 ? hi : o->y1;
    bool cambio = ya > lo || yb < hi || ya >= yb;
    for (int y = lo; y < hi && (y < ya || ya >= yb); y++) c1_matar_fila(l, y);
    for (int y = yb > lo ? yb : lo; y < hi; y++) c1_matar_fila(l, y);
    if (ya >= yb || !c1_tmp_asegurar(t, o->ne + 1, l->w)) return cambio; /* como en c1_franja_barrido */
    bool contorno = o->nsubs == 1 && !o->varios;
    if (!contorno) {
        for (int y = ya; y < yb; y++) cambio |= c1_fila_entera(l, y, o, X, debe);
    }
    /* La caja de la franja antes de este recorte aún contiene las filas que no han muerto. Al pasar la máscara a
     * entera se conservan, como mucho, los píxeles que tocaban esa caja. */
    double bx0 = floor(viva[0]), bx1 = ceil(viva[1]);
    if (bx0 >= bx1) return cambio;

    /* L: las aristas que pasan por la caja de lo vivo. Las de su izquierda van a vuelta, por
     * subfilas, y las de su derecha no cuentan. corta: filas donde empieza otro juego de aristas; mixta: filas con
     * subfilas distintas. */
    const int nr = yb - ya, ns = 4 * nr;
    const double mar = C1_VARIOS_M(l->w);
    c1_lado L[C1_VARIOS_MAX];
    int vuelta[4 * KRIPTA_C1_FILAS + 1] = {0};
    int nl = 0, nf = 0;
    bool contar = false, izq = o->left_w != NULL;
    int ini = 0; /* vuelta de las aristas a la izquierda que cortan todas las subfilas */
    uint32_t corta = 0, mixta = 0;
    int *act = t->act, sigue = kp2_primera(o->edges, o->ne, o->kp2_hmax, ya);
    for (int i = sigue; i < o->ne && !contar && o->edges[i].ymin < (float)yb; i++) {
        const bp_edge *e = &o->edges[i];
        if (!(bp_edge_ymax(e) > (float)ya)) continue;
        double s0 = arista_subfila(e->ymin) - 4.0 * ya, s1 = arista_subfila(bp_edge_ymax(e)) - 4.0 * ya;
        c1_lado q = {.dx = e->dx_dy, .s0 = s0 > 0.0 ? (int)s0 : 0, .s1 = s1 < (double)ns ? (int)s1 : ns,
                     .dir = bp_edge_dir(e), .arista = e};
        if (q.s0 >= q.s1) continue;
        if (!(bp_finito(e->x0) && bp_finito(e->dx_dy) && fabsf(e->x0) < 1e6f && fabsf(e->dx_dy) < 1e6f)) {
            contar = true; /* la x no es fiable */
            continue;
        }
        q.x0 = e->x0 + ((double)ya + 0.5 - e->ymin) * q.dx;
        double xa = q.x0 + q.dx * (0.25 * q.s0 - 0.375), xb = q.x0 + q.dx * (0.25 * q.s1 - 0.625);
        if (c1_mind(xa, xb) >= (double)bx1 + mar) continue;
        if (c1_maxd(xa, xb) <= (double)bx0 - mar) {
            if (q.s0 == 0 && q.s1 == ns) ini += q.dir;
            else {
                vuelta[q.s0] += q.dir;
                vuelta[q.s1] -= q.dir;
                izq = true;
            }
            continue;
        }
        if (nl == C1_VARIOS_MAX) {
            contar = true;
            continue;
        }
        L[nl++] = q;
        for (int k = 0; k < 2; k++) {
            int s = k ? q.s1 : q.s0, r = s >> 2;
            if (s == 0 || s == ns) continue;
            corta |= 1u << r;
            if (s & 3) {
                corta |= 2u << r;
                mixta |= 1u << r;
            }
        }
    }
    /* Solo hay que reconstruir la vuelta en cada subfila si puede cambiar dentro de la franja. */
    if (izq && !contar) {
        const int *lw = o->left_w ? &o->left_w[(size_t)ya * 4u] : NULL;
        for (int s = 0, v = ini, antes = 0; s < ns; s++) {
            v += vuelta[s];
            vuelta[s] = v + (lw ? lw[s] : 0);
            if (s > 0 && vuelta[s] != antes) {
                corta |= 1u << (s >> 2);
                if (s & 3) {
                    corta |= 2u << (s >> 2);
                    mixta |= 1u << (s >> 2);
                }
            }
            antes = vuelta[s];
        }
    }
    for (int r = 0; r < nr;) {
        int z = r + 1;
        c1_hueco H[C1_VARIOS_MAX + 1];
        int nh = -1;
        if (!contar && !(mixta >> r & 1u)) {
            while (z < nr && !(corta >> z & 1u)) z++;
            nh = c1_huecos(L, nl, o->eo, izq ? vuelta[4 * r] : ini, r, z, 1.0, mar, H);
        }
        if (nh == 0) { /* ningún hueco en estas filas */
            r = z;
            continue;
        }
        if (contorno && !contar && !(mixta >> r & 1u)) {
            c1_hueco G[C1_VARIOS_MAX + 1];
            const c1_hueco *q = H;
            int ng = nh, nv = 0;
            if (ng < 0) {
                q = G;
                ng = c1_huecos(L, nl, o->eo, izq ? vuelta[4 * r] : ini, r, z, 0.0, mar, G);
            }
            for (int y = ya + r; y < ya + z; y++) nv = l->F[y].nv > nv ? l->F[y].nv : nv;
            if (ng >= 0 && nv + ng <= C1_HUECOS) {
                if (ng > 0) cambio |= c1_filas_huecos(l, ya + r, ya + z, q, ng);
                r = z;
                continue;
            }
        }
        for (; r < z; r++) {
            int y = ya + r;
            if (l->F[y].lx0 >= l->F[y].lx1 || (!contorno && nh >= 0 && !c1_fila_en_hueco(l, y, r, H, nh, mar))) continue;
            /* Las de la fila son las de la última contada que no han acabado y las que empiezan después. */
            int k = 0;
            for (int i = 0; i < nf; i++) {
                if (bp_edge_ymax(&o->edges[act[i]]) > (float)y) act[k++] = act[i];
            }
            for (; sigue < o->ne && o->edges[sigue].ymin < (float)(y + 1); sigue++) {
                if (bp_edge_ymax(&o->edges[sigue]) > (float)y) act[k++] = sigue;
            }
            nf = k;
            if (contorno) {
                int c = c1_fila_cortar(l, t, o, act, nf, y);
                if (c >= 0) {
                    cambio |= c != 0;
                    continue;
                }
                cambio |= c1_fila_entera(l, y, o, X, debe);
                if (l->F[y].lx0 >= l->F[y].lx1 || (nh >= 0 && !c1_fila_en_hueco(l, y, r, H, nh, mar))) continue;
            }
            bool muere = c1_fila_varios(l, t, o, act, nf, y);
            if (muere && *debe) c1_sueltos_reponer(l, y, &X[y % KRIPTA_C1_FILAS]);
            cambio |= muere;
        }
    }
    return cambio;
}
BP_X86_VERSION(bool, c1_franja_varios,
               (bp_c1_lote *l, c1_tmp *t, const c1_op *o, int lo, int hi, c1_sueltos *X, bool *debe, const float viva[4]),
               (l, t, o, lo, hi, X, debe, viva))
