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
 * el alfa de su tono. No entran las que llegan con máscara de recorte, que se pintan una a una, ni las de menos de un píxel,
 * que se ensanchan a uno. Otro color, otro modo u otra operación por medio cortan la serie.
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

struct bp_trama_datos {
    double nx, ny;                   /* nx >= 0 */
    double semi, plano, pendiente, cola; /* la proyección de un píxel en la normal: un trapecio */
    float r, g, b;
    int n, curvas;
    trama_recta *recta;
    trama_curva *curva;              /* si todas atraviesan la superficie; si no, NULL */
};

static int trama_por_z(const void *p, const void *q) {
    const double a = ((const trama_borde *)p)->z, b = ((const trama_borde *)q)->z;
    return (a > b) - (a < b);
}

static int trama_curva_por_z(const void *p, const void *q) {
    const double a = ((const trama_curva *)p)->z, b = ((const trama_curva *)q)->z;
    return (a > b) - (a < b);
}

static int trama_por_lo(const void *p, const void *q) {
    const double a = ((const trama_recta *)p)->lo, b = ((const trama_recta *)q)->lo;
    return (a > b) - (a < b);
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
    const size_t bordes = 2u * (size_t)d->n;
    trama_borde *v = (trama_borde *)malloc(bordes * sizeof(*v));
    trama_curva *q = (trama_curva *)malloc(4u * bordes * sizeof(*q));
    if (!v || !q) {
        free(v);
        free(q);
        return false;
    }
    size_t m = 0, n = 0;
    for (int i = 0; i < d->n; i++) {
        const trama_recta *t = &d->recta[i];
        v[m++] = (trama_borde){.z = t->lo, .tinta = t->tinta, .opacas = t->opaca, .son = 1};
        v[m++] = (trama_borde){.z = t->hi, .tinta = -t->tinta, .opacas = -(int)t->opaca, .son = -1};
    }
    qsort(v, m, sizeof(*v), trama_por_z);
    double tinta = 0.0, antes = 0.0;
    int son = 0, opacas = 0;
    for (size_t k = 0; k < m;) {
        const double z = v[k].z;
        do {
            tinta += v[k].tinta;
            opacas += v[k].opacas;
            son += v[k].son;
            k++;
        } while (k < m && v[k].z == z);
        if (son == 0) tinta = 0.0;
        const double a = trama_alfa(son, opacas, tinta), salto = a - antes;
        antes = a;
        if (salto == 0.0) continue;
        if (d->cola > 0.0) {
            q[n++] = (trama_curva){z - d->semi, 0.0, 0.0, salto * d->cola};
            q[n++] = (trama_curva){z - d->plano, 0.0, 0.0, -salto * d->cola};
            q[n++] = (trama_curva){z + d->plano, 0.0, 0.0, -salto * d->cola};
            q[n++] = (trama_curva){z + d->semi, 0.0, 0.0, salto * d->cola};
        } else {
            q[n++] = (trama_curva){z - d->semi, 0.0, salto * d->pendiente, 0.0};
            q[n++] = (trama_curva){z + d->semi, 0.0, -salto * d->pendiente, 0.0};
        }
    }
    free(v);
    qsort(q, n, sizeof(*q), trama_curva_por_z);
    for (size_t k = 1; k < n; k++) { /* de los cambios a las curvas */
        const trama_curva *p = &q[k - 1];
        const double t = q[k].z - p->z;
        q[k].a = p->a + t * (p->b + t * p->c);
        q[k].b += p->b + 2.0 * t * p->c;
        q[k].c += p->c;
        if (fabs(q[k].c) < 1e-9 * d->cola) q[k].c = 0.0; /* lo que queda de sumar y restar lo mismo */
        if (q[k].c == 0.0 && fabs(q[k].b) < 1e-9) q[k].b = 0.0;
    }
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

/* La serie que empieza en el trazo i; *fin, el primero que no es suyo. NULL si no hay nada que juntar, o sin memoria. */
static struct bp_trama_datos *trama_serie(const bp_surface *s, const void *items, int n, bp_trama_leer leer, int i, int *fin) {
    const bp_v4_trazo *t = leer(items, i);
    double nx, ny;
    trama_normal(t, &nx, &ny);
    trama_recta otra;
    *fin = i + 1;
    /* el recorrido de la superficie en la dirección de las rectas */
    const double u0 = fmin(0.0, -ny * s->w), u1 = fmax(0.0, -ny * s->w) + nx * s->h;
    bool atraviesan = true;
    trama_recta *v = NULL;
    int cap = 0, m = 0;
    for (int j = i; j < n && j - i < TRAMA_MAX; j++) {
        const bp_v4_trazo *q = leer(items, j);
        if (!q || (q->corta && j > i) || !trama_tinta(t, q) || !trama_paralela(q, nx, ny)) break;
        trama_medir(s, q, nx, ny, &otra);
        *fin = j + 1;
        if (m == cap) {
            if (j == i && j + 1 < n) { /* lo normal es que el siguiente ya no sea de la serie */
                const bp_v4_trazo *z = leer(items, j + 1);
                if (!z || z->corta || !trama_tinta(t, z) || !trama_paralela(z, nx, ny)) return NULL;
            }
            cap = cap ? 2 * cap : 16;
            trama_recta *mayor = (trama_recta *)realloc(v, (size_t)cap * sizeof(*v));
            if (!mayor) {
                free(v);
                return NULL;
            }
            v = mayor;
        }
        if (otra.y0 >= otra.y1) continue;
        atraviesan = atraviesan && otra.u0 <= u0 && otra.u1 >= u1 && otra.hi - otra.lo - 2.0 * otra.h <= TRAMA_DESVIO;
        v[m++] = otra;
    }
    qsort(v, (size_t)m, sizeof(*v), trama_por_lo);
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

bp_trama *bp_tramas_preparar(const bp_surface *s, const void *items, int n, bp_trama_leer leer) {
    bp_trama *primera = NULL, **cola = &primera;
    if (s->premul) return NULL;
    for (int i = 0; i < n;) {
        const bp_v4_trazo *t = leer(items, i);
        if (!t || !(t->area || t->fina) || t->bm != BP_BM_NORMAL) {
            i++;
            continue;
        }
        int fin;
        struct bp_trama_datos *d = trama_serie(s, items, n, leer, i, &fin);
        bp_trama *g = d ? (bp_trama *)malloc(sizeof(*g)) : NULL;
        if (g) {
            *g = (bp_trama){.desde = i, .hasta = fin, .y0 = s->h, .datos = d};
            for (int k = 0; k < d->n; k++) {
                if (d->recta[k].y0 < g->y0) g->y0 = d->recta[k].y0;
                if (d->recta[k].y1 > g->y1) g->y1 = d->recta[k].y1;
            }
            *cola = g;
            cola = &g->sig;
        } else if (d) {
            trama_soltar(d);
        }
        i = fin;
    }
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
                const float tinta[4] = {r, g, b, 1.0f}; /* el alfa del fondo es 1: se queda igual */
                for (int k = 0; k < n; k++) {
                    for (int c = 0; c < 4; c++) dst[4 * k + c] = BP_SUMAF(dst[4 * k + c], alfa[k], tinta[c] - dst[4 * k + c]);
                }
            } else {
                for (int k = 0; k < n; k++) composite_straight_px(dst + 4 * k, r, g, b, alfa[k], BP_BM_NORMAL);
            }
            x += n;
        }
    }
}

/* Las filas [y0, y1) de la trama. opaca: como en recta_area_pintar. */
void bp_trama_pintar(const bp_trama *g, bp_surface *s, int y0, int y1, bool opaca) {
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
                bp_v4g_segmento(s, q->t, y, fin);
            } else {
                recta_area_pintar(s, NULL, q->p0, q->p1, q->h, y, fin, d->r, d->g, d->b, q->a, BP_BM_NORMAL, opaca);
            }
        }
        for (int py = y; k && py < fin; py++) trama_fila(d, &w, k, s, py, opaca);
        free(sitio);
    }
}
