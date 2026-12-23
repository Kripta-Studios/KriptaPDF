/* SPDX-License-Identifier: AGPL-3.0-only */
/* Relleno no nulo por unión de intervalos (ISO 32000-1, 8.5.3.3).
 *
 * Si cada lazo corta las subfilas en un intervalo y todos tienen el mismo sentido, la cuenta de
 * vueltas solo se anula fuera de su unión. Basta un bit por muestra. Una inversión del orden al
 * redondear dos cortes obliga a volver a contar en esas muestras, incluidas las multiplicidades.
 * Se usan las mismas subfilas, pasos y cortes de KR. El color y el alfa se aplican una sola vez.
 *
 * Hasta comprobar las hipótesis de todos los lazos y reservar la memoria no se pinta nada. En
 * cualquier otro caso (también par-impar y recortes) se conserva la rejilla de vueltas. */

typedef struct ku_vertice {
    bp_pt pt;
    int fila, previo;
} ku_vertice;

typedef struct ku_tarea {
    int sentido, dispares;
    int64_t cortes;
    double area;
} ku_tarea;

typedef struct ku_ctx {
    kr_ctx *c;
    ku_tarea *t;
} ku_ctx;

/* La arista se evalúa siempre desde su propia primera subfila, también cuando se comparte entre bandas. */
static bool ku_lado(const ku_vertice *a, const ku_vertice *b, kr_arista *e) {
    if (b->pt.y - a->pt.y < 1e-12) return false;
    e->x0 = a->pt.x; e->y0 = a->pt.y;
    e->u = a->fila; e->v = b->fila;
    e->dx = kr_fijo(kr_fijo(b->pt.x - a->pt.x) / kr_fijo(b->pt.y - a->pt.y));
    return true;
}

/* Dos rectas solo pueden intercambiar el orden en la banda si tienen distinto orden en sus dos extremos.
 * El redondeo de los cortes de una banda muy estrecha se comprueba después, al marcar sus muestras. */
static bool ku_banda(kr_trozo *tr, ku_tarea *t, const kr_arista *e, const kr_arista *f, int u, int v, double S) {
    const double d0 = kr_x(f, u) - kr_x(e, u), d1 = kr_x(f, v - 1) - kr_x(e, v - 1);
    /* Si la única muestra está justo en un vértice común y ambas aristas arrancan en ella,
     * los dos cortes tienen el mismo origen y paso acumulado cero, incluso al cuantizar. */
    if (d0 == 0.0 && d1 == 0.0 && v == u + 1 && e->u == u && f->u == u) return true;
    int sentido;
    if (e->x0 == f->x0 && e->y0 == f->y0) {
        /* Dos rectas con el mismo origen ya no pueden cruzarse. Su orden después del vértice
         * lo dan las pendientes, incluso si la primera resta de abscisas redondea al revés. */
        if (e->dx == f->dx) return true;
        sentido = f->dx > e->dx ? 1 : -1;
    } else {
        if (d0 == 0.0 && d1 == 0.0) return false;
        sentido = d0 < 0.0 || d1 < 0.0 ? -1 : 1;
        if (sentido < 0 && (d0 > 0.0 || d1 > 0.0)) return false;
    }
    if (t->sentido && t->sentido != sentido) return false;
    t->sentido = sentido;
    t->cortes += v - u;
    t->area += (fabs(d0) + fabs(d1)) * (0.5 * (v - u));
    const kr_arista *a = sentido > 0 ? e : f, *b = sentido > 0 ? f : e;
    kr_par *p = &tr->p[tr->n++];
    p->peso = 1;
    p->xa = (float)(kr_fijo(kr_x(a, a->u) * S) + 0.5);
    p->da = a->v - a->u > 1 ? (float)kr_fijo(a->dx * (0.25 * S)) : 0.0f;
    p->xb = (float)(kr_fijo(kr_x(b, b->u) * S) + 0.5);
    p->db = b->v - b->u > 1 ? (float)kr_fijo(b->dx * (0.25 * S)) : 0.0f;
    p->ta = (float)u;
    p->tb = (float)v;
    p->desfase = b->u - a->u;
    t->dispares += p->desfase != 0;
    return true;
}

/* Una cadena de ida y otra de vuelta, ambas monótonas en las subfilas cortadas. La suma de los ascensos
 * ha de ser justamente el desnivel: así las dos cadenas van entre los extremos sin volver atrás. */
static bool ku_lazo(kr_trozo *tr, ku_tarea *t, const ku_vertice *p, int n, double S) {
    int i = 0, fin = p[0].fila, previo = p[n - 1].fila;
    int64_t ascenso = 0;
    for (int j = 0; j < n; j++) {
        const int y = p[j].fila;
        if (y < p[i].fila) i = j;
        if (y > fin) fin = y;
        if (y > previo) ascenso += y - previo;
        previo = y;
    }
    int u = p[i].fila, j = i;
    if (ascenso != fin - u) return false;
    kr_arista a = {.v = u}, b = {.v = u};
    while (u < fin) {
        if (a.v == u) {
            int k = i;
            do { i = i + 1 == n ? 0 : i + 1; if (p[i].fila == u) k = i; } while (p[i].fila == u);
            if (!ku_lado(p + k, p + i, &a)) return false;
        }
        if (b.v == u) {
            int k = j;
            do { j = j ? j - 1 : n - 1; if (p[j].fila == u) k = j; } while (p[j].fila == u);
            if (!ku_lado(p + k, p + j, &b)) return false;
        }
        const int v = a.v < b.v ? a.v : b.v;
        if (v <= u || !ku_banda(tr, t, &a, &b, u, v, S)) return false;
        u = v;
    }
    return true;
}

/* Tabla de los vértices aún en la pila, con cadenas acotadas. Volver a un vértice deshace el sufijo de
 * la pila y emite ese lazo. Los tramos de ida y vuelta por la misma arista se anulan. */
static unsigned ku_casilla(bp_pt p, int l) {
    uint64_t x, y;
    memcpy(&x, &p.x, sizeof(x)); memcpy(&y, &p.y, sizeof(y));
    return (unsigned)((x ^ (y * UINT64_C(0x9E3779B97F4A7C15))) * UINT64_C(0xBF58476D1CE4E5B9) >> (64 - l));
}

static bool ku_contorno(const kr_ctx *c, kr_trozo *tr, ku_tarea *t, const bp_pt *pts, int n, ku_vertice *pila, int *mapa) {
    const bp_mat m = c->ctm;
    const int l = 32 - __builtin_clz((unsigned)n);
    memset(mapa, 0, ((size_t)1 << l) * sizeof(int));
    int k = 0;
    for (int i = 0; i <= n; i++) {
        const bp_pt a = pts[i == n ? 0 : i];
        const bp_pt q = {BP_AFIN(m.a, a.x, m.c, a.y, m.e), BP_AFIN(m.b, a.x, m.d, a.y, m.f)};
        if (kr_enorme(q.x) || kr_enorme(q.y) || q.x < 0.0 || q.x > c->w) return false;
        const unsigned h = ku_casilla(q, l);
        int j = i == n ? 0 : mapa[h] - 1;
        for (int pasos = 0; j >= 0 && (q.x != pila[j].pt.x || q.y != pila[j].pt.y); pasos++) {
            if (pasos >= 16) return false;
            j = pila[j].previo - 1;
        }
        if (j >= 0) {
            if (k - j > 2 && !ku_lazo(tr, t, pila + j, k - j, (double)(1 << c->ls))) return false;
            while (k > j + 1) {
                k--;
                mapa[ku_casilla(pila[k].pt, l)] = pila[k].previo;
            }
        } else {
            if (i == n) return false;
            pila[k] = (ku_vertice){q, kr_acotar(ceil(4.0 * q.y - 0.5), 0, c->T), mapa[h]};
            mapa[h] = ++k;
        }
    }
    return true;
}

static void ku_extraer(void *arg, int k) {
    ku_ctx *ctx = (ku_ctx *)arg;
    kr_ctx *c = ctx->c;
    kr_trozo *tr = &c->tr[k];
    ku_tarea *t = &ctx->t[k];
    const bp_path *path = c->path;
    const int fin = k + 1 < c->ntr ? c->tr[k + 1].si : path->sub_len;
    int maximo = 1;
    for (int i = tr->si; i < fin; i++) {
        const int n = BP_SUB_COUNT(&path->subs[i]);
        if (n > maximo) maximo = n;
    }
    if (atomic_load(&c->fallo)) return;
    if (maximo > KR_TROZO) { atomic_store(&c->fallo, 1); return; }
    ku_vertice *pila = (ku_vertice *)malloc((size_t)maximo * sizeof(*pila));
    int *mapa = (int *)malloc((size_t)2 * (size_t)maximo * sizeof(*mapa));
    bool ok = pila && mapa;
    for (int i = tr->si; i < fin && ok; i++) {
        const bp_subpath *s = &path->subs[i];
        const int n = BP_SUB_COUNT(s);
        if (n > 2) ok = ku_contorno(c, tr, t, path->pts + s->start, n, pila, mapa);
    }
    free(pila);
    free(mapa);
    if (!ok) { atomic_store(&c->fallo, 1); return; }
    int *cub = c->cubos + (size_t)k * (size_t)c->ncub;
    for (int j = 0; j < tr->n; j++) {
        const kr_par *p = &tr->p[j];
        const float ta = p->ta - (float)(p->desfase > 0 ? p->desfase : 0);
        const float tb = p->ta + (float)(p->desfase < 0 ? p->desfase : 0);
        const float a = BP_MASF(p->tb - 1.0f - ta, p->da, p->xa);
        const float b = BP_MASF(p->tb - 1.0f - tb, p->db, p->xb);
        /* Solo se marcan sin recortar los intervalos cuyas dos rectas quedan dentro de la fila.
         * Se comprueban los extremos en la misma precisión de los cortes. */
        const float lim = (float)c->ws + 1.0f;
        if (!(p->xa >= 0 && p->xa < lim && p->xb >= 0 && p->xb < lim && a >= 0 && a < lim && b >= 0 && b < lim)) {
            atomic_store(&c->fallo, 1);
            return;
        }
        cub[kr_cubo(c, p)]++;
    }
}

/* Intervalos de cortes invertidos por el redondeo. Si hay muchos se unen los últimos en una sola
 * consulta a la cuenta de vueltas, con coste y memoria acotados por teselas. */
typedef struct ku_vuelta { int a, b; } ku_vuelta;
enum { KU_INVERSIONES = 8 };
typedef struct ku_reves { ku_vuelta v[KU_INVERSIONES]; int n; } ku_reves;

/* Una subcolumna. Como la coordenada ya lleva media celda de sesgo, el corte es como mucho x
 * si y solo si su valor antes de truncar es menor que x + 1. */
static inline bool ku_en_muestra(const kr_ctx *c, int t, int x) {
    const float f = (float)t, limite = (float)(x + 1);
    int w = 0;
    for (int j = 0; j < c->nblq; j++) {
        const kr_tramo *m = &c->tm[j];
        if (t >= m->hi || t < m->lo) continue;
        const double dt = (double)(t - m->lo);
        if (m->tipo == KR_DOS && (m->x0 + m->m0 * dt >= x + 1 || m->x1 + m->m1 * dt < x)) continue;
        const kr_bloque *b = c->blq + j;
        const int *peso = c->pesos + j * KR_BLQ;
        const int n = kr_llenas(c, j, m->tipo);
        if (m->tipo == KR_DOS) {
            for (int i = 0; i < n; i++) {
                const float s = f - b->ta[i];
                const int a = BP_MASF(s, b->da[i], b->xa[i]) < limite;
                const int z = BP_MASF(s, b->db[i], b->xb[i]) < limite;
                w += (a - z) * (((s >= 0.0f) & (f < b->tb[i])) ? peso[i] : 0);
            }
        } else {
            const int *desfase = c->desfases + (j - c->fin[KR_DOS]) * KR_BLQ;
            for (int i = 0; i < n; i++) {
                const float s = f - b->ta[i];
                const int u = desfase[i];
                const float sa = s + (float)(u > 0 ? u : 0), sz = s + (float)(u < 0 ? -u : 0);
                const int a = BP_MASF(sa, b->da[i], b->xa[i]) < limite;
                const int z = BP_MASF(sz, b->db[i], b->xb[i]) < limite;
                w += (a - z) * (((s >= 0.0f) & (f < b->tb[i])) ? peso[i] : 0);
            }
        }
    }
    return w != 0;
}

static void ku_corregir(const kr_ctx *c, uint8_t *d, int t, ku_vuelta tramo) {
    if (tramo.a + 1 == tramo.b) {
        uint64_t *q = (uint64_t *)(void *)d + (tramo.a >> 6);
        const uint64_t bit = UINT64_C(1) << (tramo.a & 63);
        if (ku_en_muestra(c, t, tramo.a)) *q |= bit;
        else *q &= ~bit;
        return;
    }
    enum { PASO = 4096 };
    int v[PASO];
    for (int x = tramo.a; x < tramo.b; x += PASO) {
        const int n = tramo.b - x < PASO ? tramo.b - x : PASO;
        memset(v, 0, (size_t)n * sizeof(*v));
        for (int j = 0; j < c->nblq; j++) {
            const kr_tramo *m = &c->tm[j];
            if (t >= m->hi || t < m->lo) continue;
            const double dt = (double)(t - m->lo);
            if (m->tipo == KR_DOS && (m->x0 + m->m0 * dt >= x + n || m->x1 + m->m1 * dt < x)) continue;
            const kr_bloque *b = c->blq + j;
            const int *peso = c->pesos + j * KR_BLQ;
            const int *desfase = m->tipo == KR_DOS ? NULL : c->desfases + (j - c->fin[KR_DOS]) * KR_BLQ;
            const int l = kr_llenas(c, j, m->tipo);
            for (int i = 0; i < l; i++) {
                const float f = (float)t;
                if (f < b->ta[i] || f >= b->tb[i]) continue;
                const int u = desfase ? desfase[i] : 0;
                const float sa = f - b->ta[i] + (float)(u > 0 ? u : 0);
                const float sb = f - b->ta[i] + (float)(u < 0 ? -u : 0);
                const int a = (int)BP_MASF(sa, b->da[i], b->xa[i]) - x;
                const int z = (int)BP_MASF(sb, b->db[i], b->xb[i]) - x;
                if (a < n) v[a < 0 ? 0 : a] += peso[i];
                if (z < n) v[z < 0 ? 0 : z] -= peso[i];
            }
        }
        uint64_t *q = (uint64_t *)(void *)d;
        for (int i = 0, w = 0; i < n; i++) {
            w += v[i];
            const uint64_t bit = UINT64_C(1) << ((x + i) & 63);
            if (w) q[(x + i) >> 6] |= bit;
            else q[(x + i) >> 6] &= ~bit;
        }
    }
}

/* Un bit por muestra, también en las palabras que cruzan el límite del intervalo. */
static inline void ku_marcar(uint8_t *d, uint32_t a, uint32_t b, ku_reves *r) {
    const uint32_t n = b - a;
    uint64_t *q = (uint64_t *)(void *)d;
#if defined(__aarch64__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    /* En NEON suele ser más barato modificar cuatro bytes sin alinear. Hay ocho bytes de guarda
     * detrás de la última palabra de cada subfila, también si a == b == ws. */
    if (n <= 25u) {
        uint8_t *p = d + (a >> 3);
        uint32_t v;
        memcpy(&v, p, sizeof(v));
        v |= ((1u << n) - 1u) << (a & 7u);
        memcpy(p, &v, sizeof(v));
        return;
    }
#endif
    if (n <= 63u) {
        const uint64_t v = (UINT64_C(1) << n) - 1u;
        const unsigned bit = a & 63u;
        q[a >> 6] |= v << bit;
        if (n + bit > 64u) q[(a >> 6) + 1] |= v >> (64u - bit);
    } else if (b > a) {
        const unsigned i = a >> 6, j = b >> 6;
        q[i] |= UINT64_MAX << (a & 63u);
        if (j > i + 1) memset(q + i + 1, 255, (size_t)(j - i - 1) * sizeof(*q));
        q[j] |= (UINT64_C(1) << (b & 63u)) - 1u;
    } else {
        if (r->n < KU_INVERSIONES) r->v[r->n++] = (ku_vuelta){(int)b, (int)a};
        else {
            if ((int)b < r->v[KU_INVERSIONES - 1].a) r->v[KU_INVERSIONES - 1].a = (int)b;
            if ((int)a > r->v[KU_INVERSIONES - 1].b) r->v[KU_INVERSIONES - 1].b = (int)a;
        }
    }
}

static void ku_fila(const kr_ctx *c, int y, uint8_t *d, uint16_t *cnt, kr_corte *o, kr_cortes_fn cortes) {
    const int t0 = y * KR_NSUB, np = 1 << (c->ls - 3), stride = c->ws / 8 + 8;
    ku_reves vuelta[KR_NSUB] = {0};
    memset(d, 0, (size_t)stride * KR_NSUB);
    for (int j = 0; j < c->nblq; j++) {
        const kr_tramo *m = &c->tm[j];
        if (t0 >= m->hi || t0 + KR_NSUB <= m->lo) continue;
        const kr_bloque *b = &c->blq[j];
        if (m->tipo == KR_DOS) {
            const bool todas = t0 >= m->lo2 && t0 + KR_NSUB <= m->hi2;
            if (todas) kr8_celdas(cortes, b, (float)t0, (float)c->ws, ~0u, c->lut, o);
            else cortes(b, (float)t0, (float)c->ws, ~0u, false, false, c->lut, o);
            for (int s = 0; s < KR_NSUB; s++) {
                uint8_t *q = d + s * stride;
                for (int i = 0; i < o->n[s]; i++) ku_marcar(q, o->a[s][i], o->b[s][i], &vuelta[s]);
            }
        } else {
            const int n = kr_llenas(c, j, m->tipo);
            const int *dt = c->desfases + (j - c->fin[KR_DOS]) * KR_BLQ;
            for (int s = 0; s < KR_NSUB; s++) {
                const float ts = (float)(t0 + s);
                uint8_t *q = d + s * stride;
                for (int i = 0; i < n; i++) {
                    if (ts < b->ta[i] || ts >= b->tb[i]) continue;
                    const float t = ts - b->ta[i];
                    const float sa = t + (float)(dt[i] > 0 ? dt[i] : 0), sb = t + (float)(dt[i] < 0 ? -dt[i] : 0);
                    const int a = (int)BP_MASF(sa, b->da[i], b->xa[i]), z = (int)BP_MASF(sb, b->db[i], b->xb[i]);
                    ku_marcar(q, (uint32_t)a, (uint32_t)z, &vuelta[s]);
                }
            }
        }
    }
    memset(cnt, 0, (size_t)c->w * sizeof(*cnt));
    for (int s = 0; s < KR_NSUB; s++) {
        for (int i = 0; i < vuelta[s].n; i++) ku_corregir(c, d + s * stride, t0 + s, vuelta[s].v[i]);
        for (int x = 0; x < c->w; x++) {
            const uint8_t *q = d + s * stride + x * np;
            unsigned sum = 0;
            for (int i = 0; i < np; i += 8) {
                uint64_t mask;
                memcpy(&mask, q + i, sizeof(mask));
                sum += (unsigned)__builtin_popcountll(mask);
            }
            cnt[x] += (uint16_t)sum;
        }
    }
    kr_pintar_fila(c, cnt, y);
}

static void ku_obrero(void *arg, int k) {
    kr_ctx *c = (kr_ctx *)arg;
    uint8_t *d = (uint8_t *)(c->mem + (size_t)k * c->tam);
    uint16_t *cnt = (uint16_t *)(void *)(d + (c->ws / 8 + 8) * KR_NSUB);
    kr_corte *o = (kr_corte *)(void *)(cnt + ((c->w + 1) & ~1));
    kr_cortes_fn cortes = kr_cortes_elegir();
    for (;;) {
        const int y = atomic_fetch_add_explicit(&c->fila, 1, memory_order_relaxed);
        if (y >= c->y1) return;
        ku_fila(c, y, d, cnt, o, cortes);
    }
}

/* Dos bandas con los mismos cortes aportan exactamente los mismos bits. Tabla limitada: si hay demasiadas
 * colisiones o falta memoria se conserva la banda; la unión no cambia. */
static void ku_unicas(kr_ctx *c) {
    unsigned n = 0;
    for (int k = 0; k < c->ntr; k++) n += (unsigned)c->tr[k].n;
    if (n < 4096) return;
    unsigned m = 8192;
    while (m < 2 * n && m < (1u << 20)) m <<= 1;
    kr_par **v = (kr_par **)calloc(m, sizeof(*v));
    if (!v) return;
    for (int k = 0; k < c->ntr; k++) {
        kr_trozo *tr = &c->tr[k];
        int *cub = c->cubos + (size_t)k * (size_t)c->ncub;
        int pos = 0;
        for (int i = 0; i < tr->n; i++) {
            const kr_par *p = tr->p + i;
            uint32_t xa, xb, da, db;
            memcpy(&xa, &p->xa, sizeof(xa)); memcpy(&da, &p->da, sizeof(da));
            memcpy(&xb, &p->xb, sizeof(xb)); memcpy(&db, &p->db, sizeof(db));
            const uint64_t a = (uint64_t)da << 32 | xa, b = (uint64_t)db << 32 | xb;
            const uint64_t h = (a ^ (b * UINT64_C(0x9E3779B97F4A7C15))) * UINT64_C(0xBF58476D1CE4E5B9);
            unsigned j = (unsigned)(h >> 32) & (m - 1);
            int intento = 0;
            while (v[j] && intento < 4) {
                const kr_par *q = v[j];
                if (q->xa == p->xa && q->da == p->da && q->xb == p->xb && q->db == p->db &&
                    q->ta == p->ta && q->tb == p->tb && q->desfase == p->desfase) break;
                j = (j + 1) & (m - 1);
                intento++;
            }
            if (v[j] && intento < 4) { v[j]->peso++; cub[kr_cubo(c, p)]--; continue; }
            if (i != pos) tr->p[pos] = *p;
            v[j] = tr->p + pos++;
        }
        tr->n = pos;
    }
    free(v);
}

static bool ku_barrer(kr_ctx c, int64_t total, int nt, int f0, int f1) {
    c.ntr = (int)((total - 1) / KR_TROZO + 1);
    if (c.ntr > KR_TROZOS_MAX) c.ntr = KR_TROZOS_MAX;
    if (c.ntr > c.path->sub_len) c.ntr = c.path->sub_len;
    ku_tarea tareas[KR_TROZOS_MAX] = {0};
    ku_ctx ctx = {&c, tareas};
    /* Cada banda termina por lo menos una arista. Hay a lo sumo total parejas. Los dos tipos
     * de bloque se completan por separado. Tras los pesos ordenados se reserva un peso temporal
     * por pareja para conservar su multiplicidad al calcular la casilla. */
    kr_par *pares = (kr_par *)malloc((size_t)total * sizeof(kr_par));
    c.pesos = (int *)malloc((2 * (size_t)total + 2 * KR_BLQ) * sizeof(int));
    c.tr = (kr_trozo *)calloc((size_t)c.ntr, sizeof(kr_trozo));
    c.cubos = (int *)calloc((size_t)c.ntr * (size_t)c.ncub, sizeof(int));
    c.izq = (int *)calloc((size_t)c.T + 1, sizeof(int));
    bool ok = pares && c.pesos && c.tr && c.cubos && c.izq;
    void *mem_blq = NULL;
    if (ok) {
        int inicio = 0;
        kr_par *p = pares;
        for (int k = 0; k < c.ntr; k++) {
            const int fin = (int)((int64_t)c.path->sub_len * (k + 1) / c.ntr);
            c.tr[k].si = inicio;
            c.tr[k].p = p;
            c.tr[k].pesos = c.pesos + total + 2 * KR_BLQ + (p - pares);
            for (; inicio < fin; inicio++) {
                const int n = BP_SUB_COUNT(&c.path->subs[inicio]);
                if (n >= 2) p += n;
            }
        }
        bp_p_repartir(ku_extraer, &ctx, c.ntr, nt);
        ok = !atomic_load(&c.fallo);
    }
    int sentido = 0, dispares = 0;
    int64_t cortes = 0;
    double area = 0.0;
    for (int k = 0; k < c.ntr && ok; k++) {
        const ku_tarea *t = &tareas[k];
        if (sentido && t->sentido && sentido != t->sentido) ok = false;
        if (t->sentido) sentido = t->sentido;
        dispares += t->dispares;
        cortes += t->cortes;
        area += t->area;
    }
    /* Coste de marcar las palabras interiores. Con más de una palabra por intervalo de media
     * conviene el barrido por diferencias, que solo visita los dos extremos. */
    if (ok && area * (1 << c.ls) > (double)cortes * 64.0) ok = false;
    if (ok) {
        ku_unicas(&c);
        c.desfases = (int *)malloc(((size_t)dispares + 1) * sizeof(int));
        ok = c.desfases && kr_ordenar(&c, nt, &mem_blq);
    }
    free(pares);
    if (c.y0 < f0) c.y0 = f0;
    if (c.y1 > f1) c.y1 = f1;
    if (ok && c.y0 < c.y1) {
        if (nt > c.y1 - c.y0) nt = c.y1 - c.y0;
        uint8_t lut[256][16];
        kr_tabla(lut);
        c.lut = lut;
        atomic_init(&c.fila, c.y0);
        c.tam = ((size_t)(c.ws / 8 + 8) * KR_NSUB + ((size_t)c.w + 1) * sizeof(uint16_t) + sizeof(kr_corte) + 63) & ~(size_t)63;
        c.mem = (char *)malloc((size_t)nt * c.tam);
        ok = c.mem != NULL;
        if (ok) bp_p_repartir(ku_obrero, &c, nt, nt);
    }
    free(c.mem);
    free(c.pesos);
    free(c.desfases);
    free(mem_blq);
    free(c.tm);
    free(c.izq);
    free(c.cubos);
    free(c.cas0);
    free(c.casillas);
    free(c.tr);
    return ok;
}
