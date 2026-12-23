/* SPDX-License-Identifier: AGPL-3.0-only */
/* C1 (Kripta Studios, 2026-12-23): varios tramos vivos por subfila. Solo se incluye desde
 * kripta_recortes_lote_franjas.inc.
 *
 * La intersección de recortes no convexos, con agujeros o de varios trayectos puede dejar en una subfila más de un tramo
 * vivo (ISO 32000-1, 8.5.4: el recorte nuevo es la intersección del que había con el interior del trayecto). La parte viva
 * es entonces [xl, xr) menos los huecos de la fila: intervalos disjuntos, de dentro de (xl, xr) y en orden en cada
 * subfila. Un recorte quita a la parte viva cada uno de sus propios huecos, y lo que muere recibe el pendiente en su área
 * exacta en x, como en los extremos.
 *
 * El hueco i de la fila guarda los de las cuatro subfilas: lo normal es que sean el mismo hueco de la figura y que crezca
 * un poco en cada recorte, y así va con una cuenta para las cuatro. Las subfilas que tienen menos llevan el resto vacío.
 * En una subfila caben C1_HUECOS; si un recorte deja más en alguna, la fila se cierra en binario
 * (kripta_recortes_varios.inc) y vuelve a empezar sin ninguno. Depende solo de la fila y de sus recortes. */

enum { C1_HUECOS = 32 };
struct c1_vacio { c1_v4 a, b; }; /* [a[k], b[k]) en la subfila k; sin hueco, a = C1_VACIO y b = -C1_VACIO */

static inline struct c1_vacio *c1_vacios(const bp_c1_lote *l, int y) { return l->V + (size_t)y * (size_t)C1_HUECOS; }

/* Quien recorre los píxeles de una fila de izquierda a derecha: los llenos (área viva 1) van por rachas, y los demás piden
 * su área. Los huecos se recorren una vez. Lo que sigue a fin solo vale si la fila tiene huecos. */
typedef struct c1_cursor {
    int fa, fb;     /* la racha de llenos en curso o, si no, la siguiente */
    int fin;        /* desde aquí no hay más */
    int j[4], i[4]; /* por subfila, el primer hueco que acaba después de fb y del último píxel que pidió su área */
    int hasta;      /* antes de este píxel, los huecos lo tapan todo (nada) o no tocan ninguno */
    bool nada;
} c1_cursor;

/* La racha siguiente a [fa, fb): los llenos de [fb, fin) hasta el próximo hueco. Sin ninguna, ningún píxel llega a fa. */
static __attribute__((noinline)) void c1_racha(const bp_c1_lote *l, int y, c1_cursor *q) {
    const struct c1_vacio *V = c1_vacios(l, y);
    const int nv = l->F[y].nv, fin = q->fin;
    int x = q->fb, e = x;
    while (x < fin) {
        float a = C1_VACIO, b = C1_VACIO; /* el primer hueco que acaba después de x */
        for (int k = 0; k < 4; k++) {
            int i = q->j[k];
            while (i < nv && V[i].b[k] <= (float)x) i++;
            q->j[k] = i;
            if (i < nv && V[i].a[k] < a) {
                a = V[i].a[k];
                b = V[i].b[k];
            }
        }
        e = a < (float)fin ? (int)a : fin;
        if (e > x) break;
        x = b < (float)fin ? (int)ceilf(b) : fin;
    }
    if (x >= fin) x = e = 1 << 30;
    q->fa = x;
    q->fb = e;
}

/* Prepara el recorrido de la fila y. */
static inline c1_cursor c1_llenos_fila(const bp_c1_lote *l, int y) {
    const c1_fila *f = &l->F[y];
    c1_cursor q;
    c1_llenos(f->xl, f->xr, &q.fa, &q.fb);
    q.fin = q.fb;
    if (__builtin_expect(f->nv != 0, 0)) {
        q.fb = q.fa;
        memset(q.j, 0, sizeof q.j);
        memset(q.i, 0, sizeof q.i);
        q.hasta = 0;
        q.nada = false;
        c1_racha(l, y, &q);
    }
    return q;
}

/* Lo mismo dentro de su vano [lx0, lx1); sin llenos, fa = fb = lx1. */
static inline c1_cursor c1_llenos_vano(const bp_c1_lote *l, int y) {
    const c1_fila *f = &l->F[y];
    c1_cursor q = c1_llenos_fila(l, y);
    if (q.fa < f->lx0) q.fa = f->lx0;
    if (q.fb > f->lx1) q.fb = f->lx1;
    if (q.fin > f->lx1) q.fin = f->lx1;
    if (q.fa >= q.fb) q.fa = q.fb = q.fin = f->lx1;
    return q;
}

/* Pasada la racha q->fa, la siguiente. */
static inline void c1_llenos_sigue(const bp_c1_lote *l, int y, c1_cursor *q) {
    if (__builtin_expect(q->fb < q->fin, 0)) c1_racha(l, y, q);
}

/* ¿Está lleno el píxel px? */
static inline bool c1_lleno(const bp_c1_lote *l, int y, int px, c1_cursor *q) {
    while (__builtin_expect(px >= q->fb && q->fb < q->fin, 0)) c1_racha(l, y, q);
    return px >= q->fa && px < q->fb;
}

/* Lo que queda del área a, la que tiene [px, px + 1) sin contar los huecos de la fila. */
static __attribute__((noinline)) float c1_area_huecos(const bp_c1_lote *l, int y, int px, float a, c1_cursor *q) {
    const struct c1_vacio *V = c1_vacios(l, y);
    const int nv = l->F[y].nv;
    const float p0 = (float)px, p1 = p0 + 1.0f;
    float libre = C1_VACIO, tapado = C1_VACIO; /* hasta dónde sigue igual en todas las subfilas */
    double s = 0.0;
    for (int k = 0; k < 4; k++) {
        int i = q->i[k];
        while (i < nv && V[i].b[k] <= p0) i++;
        q->i[k] = i;
        const float x0 = i < nv ? V[i].a[k] : C1_VACIO;
        libre = c1_minf(libre, x0);
        tapado = c1_minf(tapado, x0 <= p0 ? V[i].b[k] : p0);
        for (; i < nv && V[i].a[k] < p1; i++) s += (double)c1_minf(V[i].b[k], p1) - (double)c1_maxf(V[i].a[k], p0);
    }
    q->nada = tapado >= p1;
    q->hasta = (int)c1_minf(q->nada ? tapado : libre, (float)l->w);
    a -= (float)(s * 0.25);
    return a < 1e-6f ? 0.0f : a; /* con menos, solo es redondeo */
}

/* Área viva de [px, px + 1) en la fila y (0..1). */
static inline float c1_area_viva(const bp_c1_lote *l, int y, int px, c1_cursor *q) {
    const c1_fila *f = &l->F[y];
    if (__builtin_expect(f->nv == 0, 1)) return c1_area(f->xl, f->xr, px);
    if (px < q->hasta && q->nada) return 0.0f;
    const float a = c1_area(f->xl, f->xr, px);
    return px < q->hasta || !(a > 0.0f) ? a : c1_area_huecos(l, y, px, a, q);
}

/* ¿Quedan todos los huecos de la fila dentro de los extremos nuevos (nl, nr)? */
static bool c1_huecos_dentro(const bp_c1_lote *l, int y, c1_v4 nl, c1_v4 nr) {
    const struct c1_vacio *V = c1_vacios(l, y);
    const c1_v4 vac = c1_v4_todo(C1_VACIO);
    for (int i = 0; i < l->F[y].nv; i++) {
        if (!c1_m4_todos((V[i].a >= vac) | ((V[i].a > nl) & (V[i].b < nr)))) return false;
    }
    return true;
}

/* Los huecos de la subfila k pasan a ser los que no caen fuera de [xl, xr), y los que tocan un extremo lo mueven. */
static void c1_huecos_ajustar(bp_c1_lote *l, int y) {
    c1_fila *f = &l->F[y];
    struct c1_vacio *V = c1_vacios(l, y);
    int nv = 0;
    for (int k = 0; k < 4; k++) {
        float xl = f->xl[k], xr = f->xr[k];
        int n = 0;
        for (int i = 0; i < f->nv; i++) {
            float a = V[i].a[k], b = V[i].b[k];
            V[i].a[k] = C1_VACIO;
            V[i].b[k] = -C1_VACIO;
            if (!(a < b) || b <= xl || a >= xr) continue;
            if (a <= xl) {
                xl = b;
            } else if (b >= xr) {
                xr = a;
            } else {
                V[n].a[k] = a;
                V[n++].b[k] = b;
            }
        }
        f->xl[k] = xl < xr ? xl : C1_VACIO;
        f->xr[k] = xl < xr ? xr : -C1_VACIO;
        if (n > nv) nv = n;
    }
    f->nv = (uint8_t)nv;
}

/* El trozo [a, b) de una subfila deja de estar vivo: cada píxel vivo que toca recibe el pendiente en su área. */
static void c1_depositar_trozo(float *d, const uint8_t *m, c1_v4 dif, float a, float b) {
    for (int px = (int)a; (float)px < b; px++) {
        if (!m[px]) continue;
        float p = (float)px;
        c1_depositar(&d[(size_t)px * 4u], dif, (c1_minf(b, p + 1.0f) - c1_maxf(a, p)) * 0.25f);
    }
}

/* Los huecos que un recorte quita a una fila: n[k] en la subfila k, en orden y sin tocarse. */
enum { C1_HUECOS_RECORTE = 2 * C1_HUECOS };
typedef struct c1_quita {
    int n[4];
    float h[4][C1_HUECOS_RECORTE][2];
} c1_quita;

/* La fila y pierde los huecos q: en cada subfila pasan a ser la unión de los suyos y los de q, que se recorren una vez, y los
 * que tocan un extremo lo mueven (el vano lo ajusta quien llama, con c1_fila_ajustar). -1, sin tocar la fila, si en alguna
 * quedarían más de C1_HUECOS; si no, si ha cambiado. */
static int c1_fila_unir(bp_c1_lote *l, int y, const c1_quita *q, const float *rgb) {
    c1_fila *f = &l->F[y];
    struct c1_vacio *V = c1_vacios(l, y);
    float u[4][C1_HUECOS + C1_HUECOS_RECORTE][2], xl[4], xr[4];
    int de[4], a[4], nv = 0;
    bool cambio = false;
    for (int k = 0; k < 4; k++) {
        xl[k] = f->xl[k];
        xr[k] = f->xr[k];
        int n = 0, i = 0, j = 0;
        const float (*h)[2] = q->h[k];
        while (xl[k] < xr[k]) {
            const bool suyo = i < f->nv && V[i].a[k] < C1_VACIO, otro = j < q->n[k];
            if (!suyo && !otro) break;
            float x0, x1;
            if (suyo && (!otro || V[i].a[k] <= h[j][0])) {
                x0 = V[i].a[k];
                x1 = V[i++].b[k];
            } else {
                x0 = c1_maxf(h[j][0], xl[k]);
                x1 = c1_minf(h[j++][1], xr[k]);
                if (!(x0 < x1)) continue;
                /* Nada nuevo si ya estaba dentro del último o del siguiente. */
                cambio |= !((n > 0 && u[k][n - 1][1] >= x1) || (i < f->nv && V[i].a[k] <= x0 && V[i].b[k] >= x1));
            }
            if (n > 0 && x0 <= u[k][n - 1][1]) {
                u[k][n - 1][1] = c1_maxf(u[k][n - 1][1], x1);
            } else {
                u[k][n][0] = x0;
                u[k][n++][1] = x1;
            }
        }
        de[k] = 0;
        if (n > 0 && u[k][0][0] <= xl[k]) {
            xl[k] = u[k][0][1];
            de[k] = 1;
        }
        if (n > de[k] && u[k][n - 1][1] >= xr[k]) xr[k] = u[k][--n][0];
        if (!(xl[k] < xr[k])) {
            xl[k] = C1_VACIO;
            xr[k] = -C1_VACIO;
            n = de[k];
        }
        a[k] = n;
        nv = n - de[k] > nv ? n - de[k] : nv;
    }
    if (!cambio) return 0;
    if (nv > C1_HUECOS) return -1;
    if (rgb) {
        const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
        float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
        const c1_v4 dif = c1_dif(rgb, f->m);
        for (int k = 0; k < 4; k++) {
            int i = 0;
            for (int j = 0; j < q->n[k]; j++) { /* de cada hueco nuevo muere lo que dejan los que había */
                float x0 = c1_maxf(q->h[k][j][0], f->xl[k]), x1 = c1_minf(q->h[k][j][1], f->xr[k]);
                while (i < f->nv && V[i].b[k] <= x0) i++;
                for (int c = i; x0 < x1; c++) {
                    const bool hay = c < f->nv && V[c].a[k] < x1;
                    const float hasta = hay ? V[c].a[k] : x1;
                    if (x0 < hasta) c1_depositar_trozo(d, m, dif, x0, hasta);
                    x0 = hay ? V[c].b[k] : x1;
                }
            }
        }
    }
    for (int k = 0; k < 4; k++) {
        f->xl[k] = xl[k];
        f->xr[k] = xr[k];
        for (int i = 0; i < nv; i++) {
            const bool hay = i < a[k] - de[k];
            V[i].a[k] = hay ? u[k][de[k] + i][0] : C1_VACIO;
            V[i].b[k] = hay ? u[k][de[k] + i][1] : -C1_VACIO;
        }
    }
    f->nv = (uint8_t)nv;
    return 1;
}

/* La fila y pierde el hueco [a[k], b[k]) de un recorte, con sitio para uno más. Lo corriente: es nuevo, ya estaba o
 * agranda uno de los que hay, y lo mismo en las cuatro subfilas. */
static bool c1_fila_quitar(bp_c1_lote *l, int y, c1_v4 a, c1_v4 b, const float *rgb) {
    c1_fila *f = &l->F[y];
    const c1_v4 xl = c1_v4_de(f->xl), xr = c1_v4_de(f->xr);
    if (!c1_m4_alguno((a < xr) & (b > xl))) return false;
    if (c1_m4_todos((a < b) & (a > xl) & (b < xr))) {
        struct c1_vacio *V = c1_vacios(l, y);
        const uint8_t *m = l->mask + (size_t)y * (size_t)l->w;
        float *d = l->rgba + (size_t)y * (size_t)l->w * 4u;
        const c1_v4 dif = rgb ? c1_dif(rgb, f->m) : c1_v4_todo(0.0f);
        if (f->nv == 0) {
            if (rgb) c1_depositar_trozos(d, m, dif, a, b);
            V[0] = (struct c1_vacio){a, b};
            f->nv = 1;
            return true;
        }
        for (int i = 0; i < f->nv; i++) {
            c1_v4 va = V[i].a, vb = V[i].b;
            if (!c1_m4_todos((va <= b) & (vb >= a))) continue;
            if (c1_m4_todos((va <= a) & (vb >= b))) return false;
            if ((i > 0 && !c1_m4_todos(V[i - 1].b < a)) || (i + 1 < f->nv && !c1_m4_todos(V[i + 1].a > b))) break;
            if (rgb) {
                c1_depositar_trozos(d, m, dif, a, va);
                c1_depositar_trozos(d, m, dif, vb, b);
            }
            V[i].a = c1_v4_sel(a < va, a, va);
            V[i].b = c1_v4_sel(b > vb, b, vb);
            return true;
        }
    }
    c1_quita q;
    for (int k = 0; k < 4; k++) {
        q.n[k] = a[k] < b[k];
        q.h[k][0][0] = a[k];
        q.h[k][0][1] = b[k];
    }
    return c1_fila_unir(l, y, &q, rgb) > 0;
}
