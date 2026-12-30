/* SPDX-License-Identifier: AGPL-3.0-only */
/* Tramas de rectas paralelas (Kripta Studios, 2026-12-23). Incluido por kripta_trazo_guiones_franjas.inc.
 *
 * La transparencia se define punto a punto (ISO 32000-1, 11.3): un píxel es la media de lo que queda en sus puntos después de
 * componer todos los trazos. Componer cada trazo con su área da lo mismo si en cada píxel solo cae el borde de uno; si caen
 * los de dos que se tocan, asoma el papel entre ellos. En una serie seguida de rectas a tope de la misma tinta, en modo Normal
 * y paralelas, el orden no cuenta y la media se puede calcular: en cada punto queda el producto de las transmisiones (uno
 * menos el alfa) de los trazos que lo cubren, que es constante en rectángulos con los lados de los trazos.
 *
 * Entran las de un píxel o más de grosor, con el alfa y el grosor de cada una, y los guiones más finos que la resolución, con
 * el alfa de su tono. Las de dentro de un recorte se pintan igual y se dejan ver por la máscara (bp_v4g_trama_recortada).
 * No entran las de menos de un píxel, que se ensanchan a uno. Otro color, otro modo u otra operación por medio cortan la serie.
 *
 * Las rectas de la serie que no se acercan a otra se pintan como si fueran sueltas. En las demás, los píxeles que un trazo
 * cubre enteros se componen igual que siempre (su factor sale de la media), y en los que caen bordes de varios se integra el
 * producto, también con los extremos dentro. Si todas atraviesan la superficie, el producto solo depende de la posición en la
 * normal y se prepara una vez para todas las filas.
 *
 * Dónde acaba una serie no depende de cómo llega el contenido: la corta el primer trazo que no es suyo o cualquier operador
 * que no esté en bp_op_inocuo, igual en el lienzo diferido, en el lote y en el contenido por trozos. */

#define TRAMA_CERCA 1.42             /* dos bordes a más distancia no caen en el mismo píxel */
#define TRAMA_SENO (1.0 / 256.0)     /* paralelas: en un píxel, sus bordes se separan menos de 0,003 píxeles */
#define TRAMA_DESVIO 1e-3            /* las que atraviesan la superficie: cuánto se aparta un extremo del otro en la normal */
#define TRAMA_CORTES 8               /* con más extremos en un píxel, se parte en franjas iguales */
#define TRAMA_FILAS 16
/* Bordes por tramos que se integran en un píxel. Con más, muchos trazos se amontonan en él, casi no queda papel que asome, y
 * cada uno se compone con su área: el trabajo por píxel no crece más deprisa que pintándolos sueltos. */
#define TRAMA_TRABAJO 64
#define TRAMA_REPARTO 256            /* con menos rectas en total, un hilo prepara todas las series */
#define TRAMA_MAX 65536              /* trazos de una serie; el siguiente empieza otra */

typedef struct trama_recta {
    const bp_v4_trazo *t;
    bp_pt p0, p1;
    double h, nx, ny, c;             /* medio grosor; normal, y posición del eje en ella */
    double u0, u1;                   /* los extremos, en la dirección (-ny, nx) */
    double lo, hi;                   /* a dónde llega en la normal de la serie */
    double tinta;                    /* logaritmo de la transmisión, si no es opaca */
    float a;
    bool opaca, junta;               /* junta: tiene otra cerca */
    int y0, y1;
} trama_recta;

typedef struct trama_borde {
    double z;                        /* posición en la normal */
    double tinta;                    /* lo que cambia la suma de logaritmos */
    int opacas, son;                 /* lo que cambian los trazos opacos y todos */
    double ua, ub;                   /* los extremos de su trazo */
    double hasta;                    /* trama_esquina en el corte `corte` */
    int corte;
} trama_borde;

/* El alfa medio de un píxel según la posición z de su centro: desde aquí, a + t (b + t c), con t = z - su z. */
typedef struct trama_curva {
    double z, a, b, c;
} trama_curva;

/* Donde el alfa cambia, y cuánto. */
typedef struct trama_salto {
    double z, salto;
} trama_salto;

struct bp_trama_datos {
    double nx, ny;                   /* nx >= 0 */
    double semi, plano, pendiente, cola; /* la proyección de un píxel en la normal: un trapecio */
    float r, g, b;
    int n, curvas;
    trama_recta *recta;
    trama_curva *curva;              /* si todas atraviesan la superficie; si no, NULL */
};

typedef struct trama_clave {
    double z;
    int i;
} trama_clave;

static int trama_por_clave(const void *p, const void *q) {
    const trama_clave *a = (const trama_clave *)p, *b = (const trama_clave *)q;
    if (a->z != b->z) return a->z < b->z ? -1 : 1;
    return (a->i > b->i) - (a->i < b->i);
}

/* Las m rectas de v, por lo. Suelen venir ya en orden, o en el contrario. Devuelve v u otra memoria en su lugar; sin memoria
 * suelta v y da NULL. */
static trama_recta *trama_ordenar(trama_recta *v, int m) {
    int sube = 1, baja = 1;
    while (sube < m && v[sube - 1].lo <= v[sube].lo) sube++;
    if (sube >= m) return v;
    while (baja < m && v[baja - 1].lo > v[baja].lo) baja++;
    if (baja >= m) {
        for (int a = 0, b = m - 1; a < b; a++, b--) {
            const trama_recta t = v[a];
            v[a] = v[b];
            v[b] = t;
        }
        return v;
    }
    trama_clave *k = (trama_clave *)malloc((size_t)m * sizeof(*k));
    trama_recta *w = (trama_recta *)malloc((size_t)m * sizeof(*w));
    if (k && w) {
        for (int i = 0; i < m; i++) k[i] = (trama_clave){v[i].lo, i};
        qsort(k, (size_t)m, sizeof(*k), trama_por_clave);
        for (int i = 0; i < m; i++) w[i] = v[k[i].i];
    } else {
        free(w);
        w = NULL;
    }
    free(k);
    free(v);
    return w;
}

/* La recta en la serie de normal (nx, ny). */
static void trama_medir(const bp_surface *s, const bp_v4_trazo *t, double nx, double ny, trama_recta *q) {
    double x = t->p1.x - t->p0.x, y = t->p1.y - t->p0.y;
    const double l = sqrt(x * x + y * y);
    x /= l;
    y /= l;
    if (nx * y - ny * x < 0.0) { /* en el sentido (-ny, nx) */
        x = -x;
        y = -y;
    }
    *q = (trama_recta){.t = t, .p0 = t->p0, .p1 = t->p1, .h = t->half_w, .nx = y, .ny = -x, .a = t->a};
    q->c = q->nx * t->p0.x + q->ny * t->p0.y;
    const double a = x * t->p0.x + y * t->p0.y, b = x * t->p1.x + y * t->p1.y;
    q->u0 = fmin(a, b);
    q->u1 = fmax(a, b);
    const double da = nx * t->p0.x + ny * t->p0.y, db = nx * t->p1.x + ny * t->p1.y;
    q->lo = fmin(da, db) - t->half_w;
    q->hi = fmax(da, db) + t->half_w;
    q->opaca = t->a >= 0.9999f;
    q->tinta = q->opaca ? 0.0 : log1p(-(double)t->a);
    recta_area_filas(s, t->p0, t->p1, t->half_w + (t->fina ? 1.0 : 0.0), &q->y0, &q->y1);
}

/* El alfa que dejan los trazos abiertos. */
static inline double trama_alfa(int son, int opacas, double tinta) {
    return son <= 0 ? 0.0 : (opacas > 0 ? 1.0 : 1.0 - exp(tinta));
}

/* El alfa medio en la normal de unas rectas que atraviesan la superficie. Un borde donde el alfa salta s aporta s por la parte
 * del píxel que lo ha pasado, que es de segundo grado al entrar y al salir y lineal en medio: cuatro cambios de curva. false
 * sin memoria. */
static bool trama_perfil(struct bp_trama_datos *d) {
    const int n_rectas = d->n;
    trama_salto *p = (trama_salto *)malloc(2u * (size_t)n_rectas * sizeof(*p));
    if (!p) return false;
    /* las rectas ya van por lo, y con el mismo grosor también por hi: basta con mezclar los dos bordes */
    trama_clave *porhi = NULL;
    for (int i = 1; i < n_rectas; i++) {
        if (d->recta[i - 1].hi <= d->recta[i].hi) continue;
        porhi = (trama_clave *)malloc((size_t)n_rectas * sizeof(*porhi));
        if (!porhi) {
            free(p);
            return false;
        }
        for (int k = 0; k < n_rectas; k++) porhi[k] = (trama_clave){d->recta[k].hi, k};
        qsort(porhi, (size_t)n_rectas, sizeof(*porhi), trama_por_clave);
        break;
    }
    size_t saltos = 0;
    double tinta = 0.0, antes = 0.0;
    int son = 0, opacas = 0;
    for (int i = 0, j = 0; j < n_rectas;) {
        const trama_recta *cierra = &d->recta[porhi ? porhi[j].i : j];
        const double z = i < n_rectas && d->recta[i].lo < cierra->hi ? d->recta[i].lo : cierra->hi;
        for (; i < n_rectas && d->recta[i].lo == z; i++) {
            tinta += d->recta[i].tinta;
            opacas += d->recta[i].opaca;
            son++;
        }
        while (!(cierra->hi > z)) { /* así avanza siempre, también con un NaN (recta_area_vale no los deja pasar) */
            tinta -= cierra->tinta;
            opacas -= cierra->opaca;
            son--;
            if (++j == n_rectas) break;
            cierra = &d->recta[porhi ? porhi[j].i : j];
        }
        if (son == 0) tinta = 0.0;
        const double a = trama_alfa(son, opacas, tinta), salto = a - antes;
        antes = a;
        if (salto != 0.0) p[saltos++] = (trama_salto){z, salto};
    }
    free(porhi);
    trama_curva *q = (trama_curva *)malloc(4u * saltos * sizeof(*q) + 1u);
    if (!q) {
        free(p);
        return false;
    }
    /* cada salto cambia la curva en los mismos sitios respecto a él: tantas listas ya en orden como sitios */
    const int listas = d->cola > 0.0 ? 4 : 2;
    const double paso[4] = {-d->semi, listas == 4 ? -d->plano : d->semi, d->plano, d->semi};
    size_t va[4] = {0, 0, 0, 0}, n = 0;
    double z[4];
    for (int l = 0; l < 4; l++) z[l] = l < listas && saltos ? p[0].z + paso[l] : INFINITY;
    trama_curva r = {0.0, 0.0, 0.0, 0.0};
    for (const size_t total = saltos * (size_t)listas; n < total; n++) {
        const int a = z[1] < z[0] ? 1 : 0, b = z[3] < z[2] ? 3 : 2, l = z[b] < z[a] ? b : a;
        const double t = n ? z[l] - r.z : 0.0, salto = p[va[l]].salto;
        r.z = z[l];
        r.a += t * (r.b + t * r.c);
        r.b += 2.0 * t * r.c;
        if (listas == 4) r.c += l == 0 || l == 3 ? salto * d->cola : -salto * d->cola;
        else r.b += l == 0 ? salto * d->pendiente : -salto * d->pendiente;
        if (fabs(r.c) < 1e-9 * d->cola) r.c = 0.0; /* lo que queda de sumar y restar lo mismo */
        if (r.c == 0.0 && fabs(r.b) < 1e-9) r.b = 0.0;
        q[n] = r;
        z[l] = ++va[l] < saltos ? p[va[l]].z + paso[l] : INFINITY;
    }
    free(p);
    d->curva = q;
    d->curvas = (int)n;
    return true;
}

static void trama_soltar(struct bp_trama_datos *d) {
    free(d->recta);
    free(d->curva);
    free(d);
}

/* ¿Puede ir t en una serie de la tinta de primero? */
static inline bool trama_tinta(const bp_v4_trazo *primero, const bp_v4_trazo *t) {
    return (t->area || t->fina) && t->bm == BP_BM_NORMAL && t->r == primero->r && t->g == primero->g && t->b == primero->b;
}

/* La normal de una serie que empieza en t. */
static inline void trama_normal(const bp_v4_trazo *t, double *nx, double *ny) {
    const double x = t->p1.x - t->p0.x, y = t->p1.y - t->p0.y, l = sqrt(x * x + y * y), sg = y < 0.0 ? -1.0 : 1.0;
    *nx = sg * y / l;
    *ny = -sg * x / l;
}

static inline bool trama_paralela(const bp_v4_trazo *t, double nx, double ny) {
    const double x = t->p1.x - t->p0.x, y = t->p1.y - t->p0.y;
    return fabs(nx * x + ny * y) <= TRAMA_SENO * sqrt(x * x + y * y);
}

bool bp_trama_sigue(const bp_v4_trazo *primero, int n, const bp_v4_trazo *t) {
    double nx, ny;
    if (n >= TRAMA_MAX || !trama_tinta(primero, primero) || !trama_tinta(primero, t)) return false;
    trama_normal(primero, &nx, &ny);
    return trama_paralela(t, nx, ny);
}

/* Los trazos [desde, hasta) forman una serie; datos: lo que da trama_serie. */
typedef struct trama_tramo {
    int desde, hasta;
    struct bp_trama_datos *datos;
} trama_tramo;

/* El primer trazo que no es de la serie que empieza en el i. */
static int trama_fin(const void *items, int n, bp_trama_leer leer, int i) {
    const bp_v4_trazo *t = leer(items, i);
    double nx, ny;
    trama_normal(t, &nx, &ny);
    int j = i + 1;
    if (!trama_paralela(t, nx, ny)) return j;
    for (; j < n && j - i < TRAMA_MAX; j++) {
        const bp_v4_trazo *q = leer(items, j);
        if (!q || q->corta || !trama_tinta(t, q) || !trama_paralela(q, nx, ny)) break;
    }
    return j;
}

/* Prepara la serie de los trazos [i, fin). NULL si no hay nada que juntar, o sin memoria. */
static struct bp_trama_datos *trama_serie(const bp_surface *s, const void *items, bp_trama_leer leer, int i, int fin) {
    const bp_v4_trazo *t = leer(items, i);
    double nx, ny;
    trama_normal(t, &nx, &ny);
    /* el recorrido de la superficie en la dirección de las rectas */
    const double u0 = fmin(0.0, -ny * s->w), u1 = fmax(0.0, -ny * s->w) + nx * s->h;
    bool atraviesan = true;
    trama_recta *v = (trama_recta *)malloc((size_t)(fin - i) * sizeof(*v));
    if (!v) return NULL;
    int m = 0;
    for (int j = i; j < fin; j++) {
        trama_recta *q = &v[m];
        trama_medir(s, leer(items, j), nx, ny, q);
        if (q->y0 >= q->y1) continue;
        atraviesan = atraviesan && q->u0 <= u0 && q->u1 >= u1 && q->hi - q->lo - 2.0 * q->h <= TRAMA_DESVIO;
        m++;
    }
    v = trama_ordenar(v, m);
    if (!v) return NULL;
    bool alguna = false;
    for (int k = 1, lejos = 0; k < m; k++) { /* lejos: la que llega más allá de las anteriores */
        if (v[k].lo < v[lejos].hi + TRAMA_CERCA) alguna = v[k].junta = v[lejos].junta = true;
        if (v[k].hi > v[lejos].hi) lejos = k;
    }
    struct bp_trama_datos *d = alguna ? (struct bp_trama_datos *)calloc(1, sizeof(*d)) : NULL;
    if (!d) {
        free(v);
        return NULL;
    }
    const double my = fabs(ny);
    const bool recta = fmin(nx, my) < 1e-7; /* paralelas a un eje: el píxel se proyecta en un rectángulo */
    *d = (struct bp_trama_datos){.nx = nx, .ny = ny, .semi = 0.5 * (nx + my), .plano = 0.5 * (recta ? nx + my : fabs(nx - my)),
                                 .pendiente = 1.0 / fmax(nx, my), .cola = recta ? 0.0 : 0.5 / (nx * my),
                                 .r = t->r, .g = t->g, .b = t->b, .n = m, .recta = v};
    if (atraviesan) (void)trama_perfil(d); /* sin memoria, como las demás */
    return d;
}

typedef struct trama_reparto {
    const bp_surface *s;
    const void *items;
    bp_trama_leer leer;
    trama_tramo *tramo;
    int n, sig;                      /* sig: la siguiente por hacer; atómico */
} trama_reparto;

static void *trama_tarea(void *arg) {
    trama_reparto *r = (trama_reparto *)arg;
    for (int k; (k = __atomic_fetch_add(&r->sig, 1, __ATOMIC_RELAXED)) < r->n;) {
        trama_tramo *t = &r->tramo[k];
        t->datos = trama_serie(r->s, r->items, r->leer, t->desde, t->hasta);
    }
    return NULL;
}

bp_trama *bp_tramas_preparar(const bp_surface *s, const void *items, int n, bp_trama_leer leer, int hilos) {
    if (s->premul) return NULL;
    trama_reparto r = {.s = s, .items = items, .leer = leer};
    int cap = 0, rectas = 0;
    for (int i = 0; i < n;) {
        const bp_v4_trazo *t = leer(items, i);
        if (!t || !(t->area || t->fina) || t->bm != BP_BM_NORMAL) {
            i++;
            continue;
        }
        const int fin = trama_fin(items, n, leer, i);
        if (fin - i > 1) {
            if (r.n == cap) {
                cap = cap ? 2 * cap : 16;
                trama_tramo *mayor = (trama_tramo *)realloc(r.tramo, (size_t)cap * sizeof(*mayor));
                if (!mayor) break; /* las que faltan, sueltas */
                r.tramo = mayor;
            }
            r.tramo[r.n++] = (trama_tramo){.desde = i, .hasta = fin};
            rectas += fin - i;
        }
        i = fin;
    }
    /* cada serie es independiente de las demás */
    const int nt = rectas < TRAMA_REPARTO ? 1 : (hilos < r.n ? hilos : r.n);
    if (nt > 1) bp_lanzar(trama_tarea, &r, 0, nt < 64 ? nt : 64);
    else (void)trama_tarea(&r);
    bp_trama *primera = NULL, **cola = &primera;
    for (int i = 0; i < r.n; i++) {
        struct bp_trama_datos *d = r.tramo[i].datos;
        if (!d) continue;
        bp_trama *g = (bp_trama *)malloc(sizeof(*g));
        if (!g) {
            trama_soltar(d);
            continue;
        }
        *g = (bp_trama){.desde = r.tramo[i].desde, .hasta = r.tramo[i].hasta, .y0 = s->h, .datos = d};
        for (int k = 0; k < d->n; k++) {
            if (d->recta[k].y0 < g->y0) g->y0 = d->recta[k].y0;
            if (d->recta[k].y1 > g->y1) g->y1 = d->recta[k].y1;
        }
        *cola = g;
        cola = &g->sig;
    }
    free(r.tramo);
    return primera;
}

void bp_tramas_soltar(bp_trama *g, void (*soltar)(void *, void *, size_t), void *con) {
    while (g) {
        bp_trama *sig = g->sig;
        struct bp_trama_datos *d = g->datos;
        soltar(con, d->recta, (size_t)d->n * sizeof(*d->recta));
        if (d->curva) soltar(con, d->curva, (size_t)d->curvas * sizeof(*d->curva));
        soltar(con, d, sizeof(*d));
        soltar(con, g, sizeof(*g));
        g = sig;
    }
}

static void trama_libre(void *con, void *p, size_t bytes) {
    (void)con, (void)bytes;
    free(p);
}

void bp_tramas_liberar(bp_trama *g) { bp_tramas_soltar(g, trama_libre, NULL); }

/* La parte del píxel que queda por debajo de z en la normal, desde su centro. */
static inline double trama_area(const struct bp_trama_datos *d, double z) {
    const double v = fabs(z), h = fmax(d->semi - v, 0.0), c = h * h * d->cola;
    return v <= d->plano ? 0.5 + z * d->pendiente : (z < 0.0 ? c : 1.0 - c);
}

/* Lo mismo, y además por debajo de u en la dirección de las rectas. */
static double trama_esquina(const struct bp_trama_datos *d, double z, double u) {
    if (z <= -d->semi || u <= -d->semi) return 0.0;
    if (u >= d->semi) return trama_area(d, z);
    bp_pt p[8] = {{-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {-0.5, 0.5}}, q[8];
    int n = 4;
    for (int lado = 0; lado < 2; lado++) {
        const double a = lado ? -d->ny : d->nx, b = lado ? d->nx : d->ny, c = lado ? u : z;
        int m = 0;
        for (int i = 0; i < n; i++) {
            const bp_pt e = p[i], f = p[i + 1 == n ? 0 : i + 1];
            const double de = c - a * e.x - b * e.y, df = c - a * f.x - b * f.y;
            if (de > 0.0) q[m++] = e;
            if ((de > 0.0) != (df > 0.0)) {
                const double t = de / (de - df);
                q[m++] = (bp_pt){e.x + t * (f.x - e.x), e.y + t * (f.y - e.y)};
            }
        }
        n = m;
        memcpy(p, q, (size_t)n * sizeof(*p));
    }
    double s = 0.0;
    for (int i = 0; i < n; i++) s += p[i].x * p[i + 1 == n ? 0 : i + 1].y - p[i + 1 == n ? 0 : i + 1].x * p[i].y;
    return 0.5 * s;
}

/* El alfa medio de un píxel de centro (x, y) con los n trazos de k; negativo si pasa de TRAMA_TRABAJO. v: sitio para 2n
 * bordes. */
static double trama_pixel(const struct bp_trama_datos *d, const trama_recta *const *recta, const int *k, int n, double x,
                          double y, trama_borde *v) {
    if (2 * n > TRAMA_TRABAJO) return -1.0;
    const double s = d->semi;
    double corte[TRAMA_CORTES + 2];
    int m = 0, cortes = 1;
    for (int i = 0; i < n; i++) {
        const trama_recta *q = recta[k[i]];
        const double c = q->c - (q->nx * x + q->ny * y), u = q->nx * y - q->ny * x, ua = q->u0 - u, ub = q->u1 - u;
        const double lo = c - q->h, hi = c + q->h;
        if (lo >= s || hi <= -s || ua >= s || ub <= -s) continue;
        for (int j = 0; j < 2; j++) {
            const double e = j ? ub : ua;
            if (cortes > TRAMA_CORTES || e <= -s || e >= s) continue;
            int l = cortes;
            while (l > 1 && corte[l - 1] > e) l--;
            if ((l > 1 && e - corte[l - 1] < 1e-9) || (l < cortes && corte[l] - e < 1e-9)) continue;
            memmove(corte + l + 1, corte + l, (size_t)(cortes - l) * sizeof(*corte));
            corte[l] = e;
            cortes++;
        }
        v[m++] = (trama_borde){.z = fmax(lo, -s), .tinta = q->tinta, .opacas = q->opaca, .son = 1, .ua = ua, .ub = ub};
        v[m++] = (trama_borde){.z = fmin(hi, s), .tinta = -q->tinta, .opacas = -(int)q->opaca, .son = -1, .ua = ua, .ub = ub};
    }
    if ((cortes < TRAMA_CORTES ? cortes : TRAMA_CORTES) * m > TRAMA_TRABAJO) return -1.0;
    for (int i = 1; i < m; i++) {
        const trama_borde e = v[i];
        int l = i;
        for (; l > 0 && v[l - 1].z > e.z; l--) v[l] = v[l - 1];
        v[l] = e;
    }
    const bool cortado = cortes > 1;
    if (cortes > TRAMA_CORTES) {
        for (int i = 1; i < TRAMA_CORTES; i++) corte[i] = s * (2.0 * i / TRAMA_CORTES - 1.0);
        cortes = TRAMA_CORTES;
    }
    corte[0] = -s;
    corte[cortes] = s;
    double alfa = 0.0;
    for (int f = 0; f < cortes; f++) {
        const double ua = corte[f], ub = corte[f + 1], medio = 0.5 * (ua + ub);
        double tinta = 0.0, antes = 0.0, a = 0.0;
        int son = 0, opacas = 0;
        for (int i = 0; i < m; i++) {
            if (cortado && (v[i].ua > medio || v[i].ub < medio)) continue;
            double area;
            if (cortado) {
                const double desde = v[i].corte == f && f > 0 ? v[i].hasta : trama_esquina(d, v[i].z, ua);
                v[i].hasta = trama_esquina(d, v[i].z, ub);
                v[i].corte = f + 1;
                area = v[i].hasta - desde;
            } else {
                area = trama_area(d, v[i].z);
            }
            alfa += a * (area - antes);
            antes = area;
            tinta += v[i].tinta;
            opacas += v[i].opacas;
            son += v[i].son;
            a = trama_alfa(son, opacas, tinta);
        }
    }
    return alfa;
}

/* Lo que un trazo deja a medias en una fila: los lados izquierdos, los derechos o lo que corta su canto de arriba o abajo. */
typedef enum trama_que { TRAMA_IZQUIERDA, TRAMA_DERECHA, TRAMA_CANTO } trama_que;
typedef struct trama_resto {
    int x0, x1, k;
    trama_que que;
} trama_resto;

typedef struct trama_trabajo {
    const trama_recta **recta;
    recta_area *area;
    recta_fila *fila;
    trama_resto *resto;              /* 3 por recta */
    int *vivos, *cuales;
    trama_borde *borde;              /* 2 por recta */
} trama_trabajo;

static int trama_por_x(const void *p, const void *q) {
    const trama_resto *a = (const trama_resto *)p, *b = (const trama_resto *)q;
    if (a->x0 != b->x0) return a->x0 < b->x0 ? -1 : 1;
    return (a->k > b->k) - (a->k < b->k);
}

/* Las columnas [x0, x1) de los n restos de k, cada uno con su área. */
static void trama_sueltos(const struct bp_trama_datos *d, const trama_trabajo *w, const int *k, int n, bp_surface *s, int py,
                          int x0, int x1, bool opaca) {
    for (int j = 0; j < n; j++) {
        const trama_resto *e = &w->resto[k[j]];
        const recta_fila *f = &w->fila[e->k];
        const float a = w->recta[e->k]->a;
        const bool izq = e->que == TRAMA_IZQUIERDA;
        if (e->que != TRAMA_CANTO) {
            recta_area_borde(s, NULL, izq ? f->q : f->q + f->der, izq ? f->izq : 4 - f->der, izq ? 0.0 : f->alto, py, x0, x1,
                             d->r, d->g, d->b, a, BP_BM_NORMAL);
        } else if (f->alto > RECTA_AREA_NADA) {
            recta_area_tramo(s, NULL, py, x0, x1, d->r, d->g, d->b, a * (float)f->alto, BP_BM_NORMAL,
                             opaca);
        }
    }
}

static void trama_fila(const struct bp_trama_datos *d, const trama_trabajo *w, int n, bp_surface *s, int py, bool opaca) {
    trama_resto *r = w->resto;
    int nr = 0;
    for (int k = 0; k < n; k++) {
        recta_fila *f = &w->fila[k];
        if (py < w->area[k].y0 || py >= w->area[k].y1 || !recta_area_fila(&w->area[k], (double)s->w, py, f)) continue;
        if (f->c0 < f->s0) r[nr++] = (trama_resto){f->c0, f->s0, k, TRAMA_IZQUIERDA};
        if (f->s0 >= f->s1) continue;
        if (f->alto >= 1.0 - RECTA_AREA_NADA) {
            recta_area_tramo(s, NULL, py, f->s0, f->s1, d->r, d->g, d->b, w->recta[k]->a, BP_BM_NORMAL, opaca);
        } else {
            r[nr++] = (trama_resto){f->s0, f->s1, k, TRAMA_CANTO};
        }
        if (f->s1 < f->c1) r[nr++] = (trama_resto){f->s1, f->c1, k, TRAMA_DERECHA};
    }
    if (nr > 64) {
        qsort(r, (size_t)nr, sizeof(*r), trama_por_x);
    } else {
        for (int i = 1; i < nr; i++) {
            const trama_resto e = r[i];
            int l = i;
            for (; l > 0 && trama_por_x(&r[l - 1], &e) > 0; l--) r[l] = r[l - 1];
            r[l] = e;
        }
    }
    int i = 0, vivos = 0, x = 0;
    while (i < nr || vivos) {
        if (!vivos) x = r[i].x0;
        while (i < nr && r[i].x0 <= x) w->vivos[vivos++] = i++;
        int fin = i < nr ? r[i].x0 : s->w;
        bool cantos = true;
        for (int j = 0; j < vivos; j++) {
            const trama_resto *e = &r[w->vivos[j]];
            if (e->x1 < fin) fin = e->x1;
            cantos = cantos && e->que == TRAMA_CANTO;
            w->cuales[j] = e->k;
        }
        const recta_fila *f = &w->fila[w->cuales[0]];
        const float a = w->recta[w->cuales[0]]->a;
        if (vivos == 1 && !cantos) { /* un solo trazo a medias: su área */
            const bool izq = r[w->vivos[0]].que == TRAMA_IZQUIERDA;
            recta_area_borde(s, NULL, izq ? f->q : f->q + f->der, izq ? f->izq : 4 - f->der, izq ? 0.0 : f->alto, py, x, fin,
                             d->r, d->g, d->b, a, BP_BM_NORMAL);
        } else if (2 * vivos > TRAMA_TRABAJO) {
            trama_sueltos(d, w, w->vivos, vivos, s, py, x, fin, opaca);
        } else {
            for (int px = x; px < fin; px = cantos ? fin : px + 1) { /* entre los lados, el canto no cambia con x */
                const double alfa = vivos == 1 ? (double)(a * (float)f->alto)
                                               : trama_pixel(d, w->recta, w->cuales, vivos, px + 0.5, py + 0.5, w->borde);
                if (alfa < 0.0) trama_sueltos(d, w, w->vivos, vivos, s, py, px, cantos ? fin : px + 1, opaca);
                if (alfa <= RECTA_AREA_NADA) continue;
                recta_area_tramo(s, NULL, py, px, cantos ? fin : px + 1, d->r, d->g, d->b,
                                 alfa >= 1.0 - RECTA_AREA_NADA ? 1.0f : (float)alfa, BP_BM_NORMAL, opaca);
            }
        }
        x = fin;
        int quedan = 0;
        for (int j = 0; j < vivos; j++) {
            if (r[w->vivos[j]].x1 > x) w->vivos[quedan++] = w->vivos[j];
        }
        vivos = quedan;
    }
}

/* Con todas de lado a lado, cada fila recorre las curvas. */
static void trama_pintar_perfil(const struct bp_trama_datos *d, bp_surface *s, int y0, int y1, bool opaca) {
    enum { TROZO = 256 };
    const trama_curva *q = d->curva;
    const double nx = d->nx, inv = nx > 1e-7 ? 1.0 / nx : 0.0;
    const float r = d->r, g = d->g, b = d->b;
    for (int y = y0; y < y1; y++) {
        const double d0 = 0.5 * nx + (y + 0.5) * d->ny;
        int i = -1, fin = d->curvas; /* la última curva que empieza antes de d0 */
        while (fin - i > 1) {
            const int k = i + (fin - i) / 2;
            if (q[k].z <= d0) i = k;
            else fin = k;
        }
        for (int x = 0; x < s->w;) {
            const double z = d0 + nx * x;
            while (i + 1 < d->curvas && q[i + 1].z <= z) i++;
            if (i < 0 || nx < 1e-7 || (q[i].b == 0.0 && q[i].c == 0.0)) { /* no cambia hasta la siguiente */
                int hasta = s->w;
                if (nx >= 1e-7 && i + 1 < d->curvas) {
                    hasta = bp_ent(ceil(fmin((double)s->w, (q[i + 1].z - d0) * inv)));
                    if (hasta <= x) hasta = x + 1;
                }
                const double t = i < 0 ? 0.0 : z - q[i].z, a = i < 0 ? 0.0 : q[i].a + t * (q[i].b + t * q[i].c);
                if (a > RECTA_AREA_NADA) {
                    recta_area_tramo(s, NULL, y, x, hasta, r, g, b, a >= 1.0 - RECTA_AREA_NADA ? 1.0f : (float)a, BP_BM_NORMAL,
                                     opaca);
                }
                x = hasta;
                continue;
            }
            float alfa[TROZO];
            const int cabe = s->w - x < TROZO ? s->w - x : TROZO;
            int n = 0;
            for (; n < cabe; n++) {
                const double zn = d0 + nx * (x + n);
                while (i + 1 < d->curvas && q[i + 1].z <= zn) i++;
                if (q[i].b == 0.0 && q[i].c == 0.0) break;
                const double t = zn - q[i].z;
                alfa[n] = (float)bp_clampd(q[i].a + t * (q[i].b + t * q[i].c), 0.0, 1.0);
            }
            float *dst = s->rgba + ((size_t)y * (size_t)s->w + (size_t)x) * 4u;
            if (opaca) {
                /* Las cuentas de composite_recto_px con el alfa del fondo a 1, que se queda igual: con un hilo la página va por ella. */
                const float tinta[4] = {r, g, b, 1.0f};
                for (int k = 0; k < n; k++) {
                    const float sa = alfa[k] <= 1e-7f ? 0.0f : (alfa[k] >= 0.9999f ? 1.0f : alfa[k]), inv_sa = 1.0f - sa;
                    for (int c = 0; c < 4; c++) dst[4 * k + c] = BP_MEZCLAF(dst[4 * k + c], inv_sa, tinta[c], sa);
                }
            } else {
                for (int k = 0; k < n; k++) composite_straight_px(dst + 4 * k, r, g, b, alfa[k], BP_BM_NORMAL);
            }
            x += n;
        }
    }
}

/* Las filas [y0, y1) de la trama. opaca: como en recta_area_pintar. */
static void trama_pintar(const bp_trama *g, bp_surface *s, int y0, int y1, bool opaca) {
    const struct bp_trama_datos *d = g->datos;
    if (y0 < g->y0) y0 = g->y0;
    if (y1 > g->y1) y1 = g->y1;
    if (d->curva) {
        trama_pintar_perfil(d, s, y0, y1, opaca);
        return;
    }
    for (int y = y0, fin; y < y1; y = fin) {
        fin = y1 - y > TRAMA_FILAS ? y + TRAMA_FILAS : y1;
        size_t n = 0;
        for (int i = 0; i < d->n; i++) n += d->recta[i].junta && d->recta[i].y0 < fin && d->recta[i].y1 > y;
        trama_trabajo w = {0};
        const size_t una = sizeof(*w.area) + sizeof(*w.fila) + 2 * sizeof(*w.borde) + 3 * sizeof(*w.resto) + sizeof(*w.recta) +
                           4 * sizeof(int);
        char *sitio = n ? (char *)malloc(n * una) : NULL;
        if (sitio) { /* de más a menos alineación */
            w.area = (recta_area *)sitio;
            w.fila = (recta_fila *)(w.area + n);
            w.borde = (trama_borde *)(w.fila + n);
            w.recta = (const trama_recta **)(w.borde + 2 * n);
            w.resto = (trama_resto *)(w.recta + n);
            w.vivos = (int *)(w.resto + 3 * n);
            w.cuales = w.vivos + 3 * n;
        }
        int k = 0;
        for (int i = 0; i < d->n; i++) {
            const trama_recta *q = &d->recta[i];
            if (q->y0 >= fin || q->y1 <= y) continue;
            if (q->junta && sitio) {
                w.recta[k] = q;
                recta_area_medir(s, q->p0, q->p1, q->h, &w.area[k++]);
            } else if (q->t->fina) { /* suelta, o sin memoria */
                bp_v4g_segmento(s, NULL, q->t, y, fin);
            } else {
                recta_area_pintar(s, NULL, q->p0, q->p1, q->h, y, fin, d->r, d->g, d->b, q->a, BP_BM_NORMAL, opaca);
            }
        }
        for (int py = y; k && py < fin; py++) trama_fila(d, &w, k, s, py, opaca);
        free(sitio);
    }
}
BP_X86_VERSION(void, trama_pintar, (const bp_trama *g, bp_surface *s, int y0, int y1, bool opaca), (g, s, y0, y1, opaca))
void bp_trama_pintar(const bp_trama *g, bp_surface *s, int y0, int y1, bool opaca) {
    BP_X86_FN(trama_pintar)(g, s, y0, y1, opaca);
}
