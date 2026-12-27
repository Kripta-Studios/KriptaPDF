/* SPDX-License-Identifier: AGPL-3.0-only */
/* Relleno no nulo por unión de intervalos (ISO 32000-1, 8.5.3.3).
 *
 * Si cada lazo corta las subfilas en un intervalo y todos tienen el mismo sentido, la cuenta de
 * vueltas solo se anula fuera de su unión. Basta un bit por muestra, y marcar un intervalo cuesta casi
 * lo mismo con cualquier resolución. Por eso lleva más muestras que KR: KU_NSUB subfilas y hasta
 * 1 << KU_LS subcolumnas. Un trazado denso de trazos mucho más finos que un píxel las necesita, porque
 * el error de cada cobertura baja con el número de muestras. El color y el alfa se aplican una vez.
 *
 * Precisión. La de KR: los lados de una banda conservan su orden salvo por el redondeo de los dos
 * cortes, y un intervalo que sale invertido mide menos que una subcolumna. Se da por vacío.
 *
 * Ventanas. Las hipótesis y el ancho medio se miran en todo el trazado, también en lo que no se ve, y cada banda
 * se recorta a la superficie al ponerla. Así se elige lo mismo con la página entera que con cualquier ventana.
 * Quedan dos límites conocidos: a más de 2048 px de ancho hay menos subcolumnas (KU_CELDAS_MAX), y si un trazado es
 * caro (bp_path_caro) se decide con las filas que se ven.
 *
 * Hasta comprobar las hipótesis de todos los lazos y reservar la memoria no se pinta nada. En
 * cualquier otro caso (también par-impar y recortes) se conserva la rejilla de vueltas. */

#define KU_NSUB 8                 /* subfilas por fila */
#define KU_PASO (1.0 / KU_NSUB)
#define KU_LS 10                  /* log2 de las subcolumnas por píxel, menos si la superficie es ancha */
#define KU_LEJOS (1 << 27)        /* subfila más lejana de la superficie que se cuenta */
#define KU_CELDAS_MAX (1 << 21)   /* ancho << ls: el redondeo de un corte no pasa de media subcolumna */
#define KU_NADA 1e-7              /* px: ancho que solo puede ser redondeo */
#define KU_PARTES 5               /* trozos, como mucho, de una banda recortada por la izquierda y por la derecha */
#define KU_MEDIA 16.0             /* subcolumnas por intervalo, de media, que bastan: con más se baja hasta KRIPTA_KR_LS */
_Static_assert(KU_NSUB << KU_LS <= UINT16_MAX, "la cuenta de un píxel no cabe");

typedef struct ku_vertice {
    bp_pt pt;
    int fila, previo;
} ku_vertice;

/* total: las aristas de las listas de todos los trozos, para dejarlo en cuanto pasan de KU_RESTO_MAX. */
typedef struct ku_lista { kr_arista *e; int n, caben; int64_t cortes; bool falta; atomic_int *total; } ku_lista;

typedef struct ku_tarea {
    int sentido, dispares;
    int64_t cortes;
    double area;
    ku_lista resto, gordos;       /* las aristas de los lazos que no son bandas y de los gordos (kripta_relleno_resto.inc) */
    int ngordas;                  /* las bandas de los gordos... */
    double area_gorda;            /* ... y su área */
} ku_tarea;

typedef struct ku_ctx {
    kr_ctx *c;
    ku_tarea *t;
} ku_ctx;

static inline double ku_x(const kr_arista *e, int t) { return kr_x_paso(e, t, KU_PASO); }

/* La arista se evalúa siempre desde su propia primera subfila, también cuando se comparte entre bandas. */
static bool ku_lado(const ku_vertice *a, const ku_vertice *b, kr_arista *e) {
    if (b->pt.y - a->pt.y < 1e-12) return false;
    e->x0 = a->pt.x; e->y0 = a->pt.y;
    e->u = a->fila; e->v = b->fila;
    e->dx = kr_fijo(kr_fijo(b->pt.x - a->pt.x) / kr_fijo(b->pt.y - a->pt.y));
    return true;
}

/* En la subfila t la arista cae a la izquierda de la superficie (-1), dentro (0) o a la derecha (1). */
static inline int ku_lugar(const kr_ctx *c, const kr_arista *e, int t) {
    const double x = ku_x(e, t);
    return x < 0.0 ? -1 : x > (double)c->w;
}

/* La primera subfila de (t, fin) en la que la arista, que en t está en el lugar l, cae en otro; fin si no hay. */
static int ku_cambio(const kr_ctx *c, const kr_arista *e, int t, int fin, int l) {
    if (ku_lugar(c, e, fin - 1) == l) return fin;
    int v = fin - 1;
    while (v - t > 1) {
        const int m = t + (v - t) / 2;
        if (ku_lugar(c, e, m) == l) t = m;
        else v = m;
    }
    return v;
}

/* El lado e de una pareja desde la subfila t, en el lugar l: su x, su paso y la subfila en que empieza a contar. Fuera de
 * la superficie es el borde. */
static int ku_poner_lado(const kr_ctx *c, const kr_arista *e, int t, int l, float *x, float *d) {
    const double S = (double)(1 << c->ls);
    *d = 0.0f;
    if (l) {
        *x = l < 0 ? 0.5f : (float)c->ws + 0.5f;
        return t;
    }
    int u = e->u > 0 ? e->u : 0;
    if (u < t && ku_lugar(c, e, u)) u = t;
    *x = (float)(kr_fijo(ku_x(e, u) * S) + 0.5);
    if (e->v - u > 1) *d = (float)kr_fijo(e->dx * (KU_PASO * S));
    return u;
}

/* Lo que se ve de la banda [u, v) entre la arista a y, a su derecha, la b. */
static void ku_poner(const kr_ctx *c, kr_trozo *tr, ku_tarea *t, const kr_arista *a, const kr_arista *b, int u, int v) {
    if (u < 0) u = 0;
    if (v > c->T) v = c->T;
    while (u < v) {
        const int la = ku_lugar(c, a, u), lb = ku_lugar(c, b, u);
        const int fa = ku_cambio(c, a, u, v, la), fb = ku_cambio(c, b, u, v, lb), fin = fa < fb ? fa : fb;
        if (la <= 0 && lb >= 0) {
            kr_par *p = &tr->p[tr->n++];
            const int ua = ku_poner_lado(c, a, u, la, &p->xa, &p->da), ub = ku_poner_lado(c, b, u, lb, &p->xb, &p->db);
            p->ta = (float)u;
            p->tb = (float)fin;
            p->desfase = ub - ua;
            p->gorda = 0;
            t->dispares += p->desfase != 0;
        }
        u = fin;
    }
}

/* Dos rectas solo pueden intercambiar el orden en la banda si tienen distinto orden en sus dos extremos.
 * El redondeo de los cortes de una banda muy estrecha se ve después, al marcar sus muestras. */
static bool ku_banda(const kr_ctx *c, kr_trozo *tr, ku_tarea *t, const kr_arista *e, const kr_arista *f, int u, int v) {
    const double d0 = ku_x(f, u) - ku_x(e, u), d1 = ku_x(f, v - 1) - ku_x(e, v - 1);
    /* Los lados que se tocan se separan o se cruzan según el redondeo, que cambia con la ventana. Una banda tan
     * estrecha no tapa ninguna muestra. */
    if (fabs(d0) < KU_NADA && fabs(d1) < KU_NADA) return true;
    const int sentido = d0 + d1 > 0.0 ? 1 : -1;
    if (sentido * d0 < -KU_NADA || sentido * d1 < -KU_NADA) return false;
    if (t->sentido && t->sentido != sentido) return false;
    t->sentido = sentido;
    t->cortes += v - u;
    t->area += (fabs(d0) + fabs(d1)) * (0.5 * (v - u));
    if (sentido > 0) ku_poner(c, tr, t, e, f, u, v);
    else ku_poner(c, tr, t, f, e, u, v);
    return true;
}

/* Una cadena de ida y otra de vuelta, ambas monótonas en las subfilas cortadas. La suma de los ascensos
 * ha de ser justamente el desnivel: así las dos cadenas van entre los extremos sin volver atrás. */
static bool ku_lazo(const kr_ctx *c, kr_trozo *tr, ku_tarea *t, const ku_vertice *p, int n) {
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
        if (v <= u || !ku_banda(c, tr, t, &a, &b, u, v)) return false;
        u = v;
    }
    return true;
}

#include "kripta_relleno_resto.inc"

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
        if (kr_enorme(q.x) || kr_enorme(q.y)) return false;
        const unsigned h = ku_casilla(q, l);
        int j = i == n ? 0 : mapa[h] - 1;
        for (int pasos = 0; j >= 0 && (q.x != pila[j].pt.x || q.y != pila[j].pt.y); pasos++) {
            if (pasos >= 16) return false;
            j = pila[j].previo - 1;
        }
        if (j >= 0) {
            if (k - j > 2) {
                const ku_tarea antes = *t;
                const int pares = tr->n;
                if (!ku_lazo(c, tr, t, pila + j, k - j)) {
                    t->cortes = antes.cortes;
                    t->area = antes.area;
                    t->dispares = antes.dispares;
                    tr->n = pares;
                    if (!ku_apartar(&t->resto, pila + j, k - j)) return false;
                } else if (ku_gordo(pila + j, k - j, (t->area - antes.area) * KU_PASO, (double)(t->cortes - antes.cortes) * KU_PASO)) {
                    ku_apartar(&t->gordos, pila + j, k - j);
                    for (int i = pares; i < tr->n; i++) tr->p[i].gorda = 1;
                    t->ngordas += tr->n - pares;
                    t->area_gorda += t->area - antes.area;
                }
            }
            while (k > j + 1) {
                k--;
                mapa[ku_casilla(pila[k].pt, l)] = pila[k].previo;
            }
        } else {
            if (i == n) return false;
            pila[k] = (ku_vertice){q, kr_acotar(ceil(KU_NSUB * q.y - 0.5), -KU_LEJOS, KU_LEJOS), mapa[h]};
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
    size_t caben = 0;
    for (int i = tr->si; i < fin; i++) {
        const int n = BP_SUB_COUNT(&path->subs[i]);
        if (n > maximo) maximo = n;
        if (n > 0) caben += (size_t)n;
    }
    caben += (size_t)maximo * (KU_PARTES - 1);
    if (atomic_load(&c->fallo)) return;
    if (maximo > KR_TROZO) { atomic_store(&c->fallo, 1); return; }
    ku_vertice *pila = (ku_vertice *)malloc((size_t)maximo * sizeof(*pila));
    int *mapa = (int *)malloc((size_t)2 * (size_t)maximo * sizeof(*mapa));
    /* Cada banda termina por lo menos una arista: no hay más bandas que vértices. Solo las recortadas dan más de una pareja. */
    tr->p = (kr_par *)malloc(caben * sizeof(kr_par));
    bool ok = pila && mapa && tr->p;
    for (int i = tr->si; i < fin && ok; i++) {
        const bp_subpath *s = &path->subs[i];
        const int n = BP_SUB_COUNT(s);
        if (n <= 2) continue;
        const size_t hacen = (size_t)tr->n + (size_t)n * KU_PARTES;
        if (hacen > caben) {
            kr_par *mas = (kr_par *)realloc(tr->p, 2 * hacen * sizeof(kr_par));
            if (!mas) { ok = false; break; }
            tr->p = mas;
            caben = 2 * hacen;
        }
        ok = ku_contorno(c, tr, t, path->pts + s->start, n, pila, mapa);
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
        /* Las marcas no se recortan: los extremos, en la misma precisión de los cortes, han de quedar en la fila. */
        const float lim = (float)c->ws + 2.0f;
        if (!(p->xa >= 0 && p->xa < lim && p->xb >= 0 && p->xb < lim && a >= 0 && a < lim && b >= 0 && b < lim)) {
            atomic_store(&c->fallo, 1);
            return;
        }
        cub[kr_cubo(c, p)]++;
    }
}
BP_X86_VERSION(void, ku_extraer, (void *arg, int k), (arg, k))

/* Las muestras [a, b) de una subfila, por palabras. */
static inline void ku_marcar(uint8_t *d, uint32_t a, uint32_t b) {
    if ((int32_t)(b - a) <= 0) return;
    uint64_t *q = (uint64_t *)(void *)d;
    const unsigned i = a >> 6, j = b >> 6;
    const uint64_t va = UINT64_MAX << (a & 63u), vb = (UINT64_C(1) << (b & 63u)) - 1u;
    if (i == j) { q[i] |= va & vb; return; }
    q[i] |= va;
    for (unsigned k = i + 1; k < j; k++) q[k] = UINT64_MAX;
    q[j] |= vb;
}

/* Las tiras de la subfila t, en su mapa. */
static inline void ku_marcar_resto(const ku_resto *r, int t, uint8_t *q) {
    if (t < r->t0 || t >= r->t1) return;
    for (int k = r->ini[t]; k < r->ini[t + 1]; k++) ku_marcar(q, r->tiras[k].a, r->tiras[k].b);
}

/* Los intervalos de un bloque sin desfases en KU_JUNTAS subfilas. Primero sus máscaras y su sitio, en una
 * pasada vectorial; luego las marcas. Las de parejas vecinas suelen caer unas encima de otras: van a saltos
 * por el bloque y alternan las subfilas, para no esperar a la escritura anterior.
 * todas: todas las parejas están activas. Las de relleno del bloque miden cero. */
#define KU_JUNTAS 4
#define KU_TANDAS 32
typedef struct ku_corte { uint32_t pos, m; } ku_corte;      /* juntos: se leen de una vez */
BP_X86_INTEGRAR static inline void ku_cortar(const kr_bloque *restrict b, uint8_t *restrict d, size_t salto, int t, bool todas) {
    enum { CORTO = 25 };              /* con el desplazamiento dentro del octeto, cabe en 32 bits */
    const uint32_t largo = 1u << 31;  /* m y pos llevan entonces la longitud y la primera muestra */
    ku_corte v[KU_JUNTAS][KR_BLQ];
    uint32_t alguno = 0;
    for (int s = 0; s < KU_JUNTAS; s++) {
        const float ts = (float)(t + s);
        ku_corte *restrict vs = v[s];
        for (int i = 0; i < KR_BLQ; i++) {
            const float dt = ts - b->ta[i];
            float xa = BP_MASF(dt, b->da[i], b->xa[i]), xb = BP_MASF(dt, b->db[i], b->xb[i]);
            if (!todas) {
                const bool activa = (dt >= 0.0f) & (ts < b->tb[i]);
                xa = activa ? xa : 0.0f;
                xb = activa ? xb : 0.0f;
            }
            const uint32_t x = (uint32_t)(int32_t)xa, l = (uint32_t)(int32_t)xb - x;
            const uint32_t mascara = ((1u << (l & 31u)) - 1u) << (x & 7u);
            const uint32_t pos = l > CORTO ? largo | x : x >> 3;
            vs[i].m = l > CORTO ? l : mascara;
            vs[i].pos = pos;
            alguno |= pos;
        }
    }
    const bool cortos = (alguno & largo) == 0;       /* lo normal en un trazado denso */
    for (int k = 0; k < KR_BLQ / KU_TANDAS; k++)
        for (int i = k; i < KR_BLQ; i += KR_BLQ / KU_TANDAS)
            for (int s = 0; s < KU_JUNTAS; s++) {
                uint8_t *q = d + (size_t)s * salto;
                const uint32_t p = v[s][i].pos, m = v[s][i].m;
                if (cortos || (p & largo) == 0) {
                    uint32_t x;
                    memcpy(&x, q + p, sizeof(x));
                    x |= m;
                    memcpy(q + p, &x, sizeof(x));
                    continue;
                }
                const uint32_t x = p ^ largo;
                if (m > 57u) { ku_marcar(q, x, x + m); continue; }
                uint64_t y;
                memcpy(&y, q + (x >> 3), sizeof(y));
                y |= ((UINT64_C(1) << m) - 1u) << (x & 7u);
                memcpy(q + (x >> 3), &y, sizeof(y));
            }
}
static void ku_bloque(const kr_bloque *b, uint8_t *d, size_t salto, int t, bool todas) {
    for (int s = 0; s < KU_NSUB; s += KU_JUNTAS)
        if (todas) ku_cortar(b, d + (size_t)s * salto, salto, t + s, true);
        else ku_cortar(b, d + (size_t)s * salto, salto, t + s, false);
}
BP_X86_VERSION_512(void, ku_bloque, (const kr_bloque *b, uint8_t *d, size_t salto, int t, bool todas), (b, d, salto, t, todas))

/* Octetos de una subfila, con una palabra de guarda. */
static inline size_t ku_salto(const kr_ctx *c) { return (size_t)c->ws / 8 + 8; }

static void ku_fila(const kr_ctx *c, int y, uint8_t *d, uint16_t *cnt) {
    const int t0 = y * KU_NSUB, np = 1 << (c->ls - 3);
    const size_t salto = ku_salto(c);
    memset(d, 0, salto * KU_NSUB);
    for (int j = 0; j < c->nblq; j++) {
        const kr_tramo *m = &c->tm[j];
        if (t0 >= m->hi || t0 + KU_NSUB <= m->lo) continue;
        const kr_bloque *b = &c->blq[j];
        if (m->tipo == KR_DOS) {
            BP_X86_FN_512(ku_bloque)(b, d, salto, t0, t0 >= m->lo2 && t0 + KU_NSUB <= m->hi2);
        } else {
            const int n = kr_llenas(c, j, m->tipo);
            const int *dt = c->desfases + (j - c->fin[KR_DOS]) * KR_BLQ;
            for (int s = 0; s < KU_NSUB; s++) {
                const float ts = (float)(t0 + s);
                uint8_t *q = d + (size_t)s * salto;
                for (int i = 0; i < n; i++) {
                    if (ts < b->ta[i] || ts >= b->tb[i]) continue;
                    const float t = ts - b->ta[i];
                    const float sa = t + (float)(dt[i] > 0 ? dt[i] : 0), sb = t + (float)(dt[i] < 0 ? -dt[i] : 0);
                    const int a = (int)BP_MASF(sa, b->da[i], b->xa[i]), z = (int)BP_MASF(sb, b->db[i], b->xb[i]);
                    ku_marcar(q, (uint32_t)a, (uint32_t)z);
                }
            }
        }
    }
    for (int s = 0; c->resto && s < KU_NSUB; s++) ku_marcar_resto(c->resto, t0 + s, d + (size_t)s * salto);
    BP_X86_FN_512(ku_contar)(d, salto, c->w, np, KU_NSUB, cnt);
    kr_pintar_fila(c, cnt, KU_NSUB, y);
}

static void ku_obrero(void *arg, int k) {
    kr_ctx *c = (kr_ctx *)arg;
    uint8_t *d = (uint8_t *)(c->mem + (size_t)k * c->tam);
    uint16_t *cnt = (uint16_t *)(void *)(d + ku_salto(c) * KU_NSUB);
    for (;;) {
        const int y = atomic_fetch_add_explicit(&c->fila, 1, memory_order_relaxed);
        if (y >= c->y1) return;
        ku_fila(c, y, d, cnt);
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
            if (v[j] && intento < 4) { cub[kr_cubo(c, p)]--; continue; }
            if (i != pos) tr->p[pos] = *p;
            v[j] = tr->p + pos++;
        }
        tr->n = pos;
    }
    free(v);
}

/* Hacia dónde gira el trazado, por el signo de su área: 1, -1 o 0 si no se sabe. */
typedef struct ku_giro { const bp_path *path; int trozos; double area[KR_TROZOS_MAX]; } ku_giro;
static void ku_girar(void *arg, int k) {
    ku_giro *g = (ku_giro *)arg;
    const bp_path *path = g->path;
    const int fin = (int)((int64_t)path->sub_len * (k + 1) / g->trozos);
    double area = 0.0;
    for (int i = (int)((int64_t)path->sub_len * k / g->trozos); i < fin; i++) {
        const int n = BP_SUB_COUNT(&path->subs[i]);
        const bp_pt *p = path->pts + path->subs[i].start;
        for (int j = 2; j < n; j++) area += (p[j - 1].x - p[0].x) * (p[j].y - p[0].y) - (p[j].x - p[0].x) * (p[j - 1].y - p[0].y);
    }
    g->area[k] = area;
}
static int ku_giro_de(const bp_path *path, int nt) {
    ku_giro g = {.path = path, .trozos = path->sub_len < KR_TROZOS_MAX ? path->sub_len : KR_TROZOS_MAX};
    if (g.trozos <= 0) return 0;
    bp_p_repartir(ku_girar, &g, g.trozos, nt);
    double area = 0.0;
    for (int k = 0; k < g.trozos; k++) area += g.area[k];
    return (area > 0.0) - (area < 0.0);
}

static bool ku_barrer(kr_ctx c, int h, int64_t total, int nt, int f0, int f1) {
    int ls = KU_LS;
    while (c.w > KU_CELDAS_MAX >> ls) ls--;
    kr_medidas(&c, h * KU_NSUB, ls);
    c.es_union = true;
    c.ntr = (int)((total - 1) / KR_TROZO + 1);
    if (c.ntr > KR_TROZOS_MAX) c.ntr = KR_TROZOS_MAX;
    if (c.ntr > c.path->sub_len) c.ntr = c.path->sub_len;
    ku_tarea tareas[KR_TROZOS_MAX] = {0};
    /* El sentido de las bandas es el del trazado: si las vueltas no bajan de cero, el de su área con signo. */
    const int giro = ku_giro_de(c.path, nt), sentido = c.ctm.a * c.ctm.d - c.ctm.b * c.ctm.c > 0.0 ? -giro : giro;
    atomic_int apartadas[2];
    for (int i = 0; i < 2; i++) atomic_init(&apartadas[i], 0);
    for (int k = 0; k < c.ntr; k++) {
        tareas[k].sentido = sentido;
        tareas[k].resto.total = &apartadas[0];
        tareas[k].gordos.total = &apartadas[1];
    }
    ku_ctx ctx = {&c, tareas};
    c.tr = (kr_trozo *)calloc((size_t)c.ntr, sizeof(kr_trozo));
    c.cubos = (int *)calloc((size_t)c.ntr * (size_t)c.ncub, sizeof(int));
    c.izq = (int *)calloc((size_t)c.T + 1, sizeof(int));
    bool ok = c.tr && c.cubos && c.izq && sentido;
    void *mem_blq = NULL;
    if (ok) {
        int inicio = 0;
        for (int k = 0; k < c.ntr; k++) {
            const int fin = (int)((int64_t)c.path->sub_len * (k + 1) / c.ntr);
            c.tr[k].si = inicio;
            inicio = fin;
        }
        bp_p_repartir(BP_X86_FN(ku_extraer), &ctx, c.ntr, nt);
        ok = !atomic_load(&c.fallo);
    }
    int dispares = 0;
    int64_t cortes = 0;
    double area = 0.0;
    bool hay_resto = false;
    for (int k = 0; k < c.ntr; k++) hay_resto |= tareas[k].resto.n > 0;
    for (int k = 0; k < c.ntr && ok; k++) {
        const ku_tarea *t = &tareas[k];
        dispares += t->dispares;
        cortes += t->cortes;
        area += t->area;
        if (hay_resto) {                /* los gordos no se quedan en las bandas */
            cortes -= t->gordos.cortes / 2;
            area -= t->area_gorda;
        }
    }
    /* Si los intervalos pasan de media de un doceavo de píxel cuesta menos el barrido por diferencias,
     * que solo visita los dos extremos. */
    if (ok && area * 12.0 > (double)cortes) ok = false;
    /* Los intervalos anchos no necesitan subcolumnas tan finas, y con menos se marcan de una vez. */
    int menos = 0;
    while (c.ls - menos > KRIPTA_KR_LS && area * (double)(1 << (c.ls - menos)) > (double)cortes * KU_MEDIA) menos++;
    if (ok && menos) {
        const float f = 1.0f / (float)(1 << menos);
        for (int k = 0; k < c.ntr; k++)
            for (int i = 0; i < c.tr[k].n; i++) {
                kr_par *p = &c.tr[k].p[i];
                p->xa = (p->xa - 0.5f) * f + 0.5f; p->da *= f;
                p->xb = (p->xb - 0.5f) * f + 0.5f; p->db *= f;
            }
        c.ls -= menos;
        c.ws = c.w << c.ls;
        c.por_ws = 1.0f / (float)c.ws;
    }
    ok = ok && ku_tiras(&c, tareas, sentido, cortes);
    if (ok) {
        if (c.resto) ku_quitar_gordas(&c, tareas);
        ku_unicas(&c);
        c.desfases = (int *)malloc(((size_t)dispares + 1) * sizeof(int));
        ok = c.desfases && kr_ordenar(&c, KU_NSUB, nt, &mem_blq);
    }
    for (int k = 0; c.tr && k < c.ntr; k++) free(c.tr[k].p);
    for (int k = 0; k < c.ntr; k++) { free(tareas[k].resto.e); free(tareas[k].gordos.e); }
    if (ok && c.resto && c.resto->t1 > c.resto->t0) {
        const int a = c.resto->t0 / KU_NSUB, b = (c.resto->t1 + KU_NSUB - 1) / KU_NSUB;
        if (a < c.y0) c.y0 = a;
        if (b > c.y1) c.y1 = b;
    }
    if (c.y0 < f0) c.y0 = f0;
    if (c.y1 > f1) c.y1 = f1;
    if (ok && c.y0 < c.y1) {
        if (nt > c.y1 - c.y0) nt = c.y1 - c.y0;
        atomic_init(&c.fila, c.y0);
        c.tam = (ku_salto(&c) * KU_NSUB + ((size_t)c.w + 1) * sizeof(uint16_t) + 63) & ~(size_t)63;
        c.mem = (char *)malloc((size_t)nt * c.tam);
        ok = c.mem != NULL;
        if (ok) bp_p_repartir(ku_obrero, &c, nt, nt);
    }
    free(c.mem);
    free(c.desfases);
    ku_resto_soltar(c.resto);
    free(mem_blq);
    free(c.tm);
    free(c.izq);
    free(c.cubos);
    free(c.cas0);
    free(c.casillas);
    free(c.tr);
    return ok;
}
