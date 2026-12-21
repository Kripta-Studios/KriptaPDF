/* SPDX-License-Identifier: AGPL-3.0-only */
/* OV2 (Kripta Studios, 2026-12-19). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie), AGPL-3.0-only. Solo con KRIPTA_OV2 (rama Mac del perfil);
 * bp_rast.c lo incluye justo antes de bp_rast_fill_path.
 *
 * Qué es. Un relleno general por acumulación de área con signo (el de FreeType, font-rs, vello o
 * stb_truetype) para los paths cuyo coste en la barrida estándar de K0 es patológico. K0 recorre
 * 4 subscanlines por fila con la lista de aristas activas entera y la ordena en cada una: con
 * decenas de miles de aristas activas por fila son segundos. Aquí cada arista deja en las celdas
 * que cruza su área con signo, y una suma prefija por fila da el número de vueltas por área de
 * cada píxel. El coste es lineal en lo que recorren las aristas, sin ordenar nada.
 *
 * Cuándo. Solo por coste, nunca por la forma: la suma de las alturas de las aristas (recortadas a
 * la superficie) entre la altura de la superficie es la media de aristas activas por fila. Si pasa
 * de KRIPTA_OV2_MIN_ACT (8192), la barrida de K0 haría al menos 4 * 8192 cruces por fila con su
 * ordenación, y se usa la acumulación. No mira número de subpaths, grosor, vértices ni curvas.
 *
 * Exactitud. Con regla no nula, la cobertura de un píxel es min(|A|, 1), donde A es el área con
 * signo acumulada: es exacta mientras el path no se solape consigo mismo dentro del píxel (y
 * oscurece donde se solapa, como todo rasterizador por acumulación). Par-impar: |A| plegado a
 * [0, 1] (triángulo de periodo 2). Los tramos que el path recorre en los dos sentidos se anulan:
 * son el mismo segmento con dirección opuesta. Las Bézier rectas ya llegan como una línea
 * (bp_path_cubic las da por planas a la primera). Las aristas se recortan de forma exacta a la
 * superficie: lo que queda a la izquierda de x = 0 pasa a ser vertical en x = 0 (deja la misma
 * cobertura en las columnas visibles) y lo que queda a la derecha de x = w no deja nada.
 *
 * Determinismo. La superficie se reparte en franjas fijas de KRIPTA_OV2_FILAS filas (no dependen
 * de los hilos). Cada franja la pinta un solo hilo, que recorre las aristas en el orden del path:
 * cada celda recibe las mismas sumas en el mismo orden con cualquier número de hilos.
 *
 * Por contornos (OV2_SUB): con regla no nula, alfa 1 y modo normal, cada subpath se parte antes en
 * contornos cerrados (ov2_partir). Si hay más de uno y todos encierran área del mismo signo, cada
 * contorno se resuelve por separado y se combinan como capas del mismo color (1 - prod(1 - c_i)),
 * como pintarlos uno tras otro.
 *
 * Partición. Un subpath es un recorrido cerrado. Cuando vuelve a un vértice exactamente igual (en
 * espacio de usuario) a uno que sigue abierto en la pila del recorrido, el tramo entre los dos es un
 * recorrido cerrado y se separa como contorno. El número de vueltas es aditivo, así que la suma de los
 * de los contornos es la del subpath en todo punto: vale para cualquier path y las dos reglas. Un
 * contorno de dos vértices (un tramo seguido de su inverso) no encierra nada y se quita. Así, un mismo
 * dibujo escrito como un subpath por pieza o como piezas unidas por tramos de ida y vuelta da los
 * mismos contornos. Idea de Teseo (github.com/aintoniodev/teseo, MIT), sin su código. */
#ifndef BP_OV2_INC
#define BP_OV2_INC

#include <stdatomic.h>

/* Reservas: una prueba de fallo de memoria puede sustituirlas definiendo OV2_MALLOC antes. */
#ifndef OV2_MALLOC
#define OV2_MALLOC(n) malloc(n)
#define OV2_CALLOC(n, s) calloc((n), (s))
#define OV2_REALLOC(p, n) realloc((p), (n))
#endif
#ifndef OV2_MALLOC_PAR
#define OV2_MALLOC_PAR(n) OV2_MALLOC(n) /* parejas: si falla, se pinta sin parejas */
#endif

#if KRIPTA_OV2_MIN_ACT < 1024 || KRIPTA_OV2_FILAS < 1 || KRIPTA_OV2_FILAS > 1024 || KRIPTA_OV2_TROZO < 1024
#error "OV2: parámetros fuera de rango"
#endif

typedef struct ov2_arista {
    double xt, yt, yb;     /* píxeles: extremo de arriba (yt < yb) y y del de abajo */
    double dxdy;           /* (x abajo - x arriba) / (yb - yt) */
    double xb;             /* x del extremo de abajo (exacta) */
    float dir;             /* +1 si el path va de arriba abajo, -1 al revés */
    float sinv;            /* 1 / |dxdy| (0 si vertical): se calcula una vez, no en cada franja */
} ov2_arista;

typedef struct ov2_trozo {
    int s0, s1;            /* subpaths [s0, s1) */
    ov2_arista *e;         /* aristas, en el orden del path */
    uint32_t *filas;       /* (fila mínima << 16) | fila máxima, por arista (de la pareja entera si la encabeza) */
    int8_t *par;           /* KRIPTA_OV2_PAREJAS: > 0 encabeza pareja con la arista i + par; < 0 va en otra pareja */
    int *sub_ini;          /* con OV2_SUB: arista inicial de cada contorno del trozo (ncont + 1) */
    uint32_t *otras;       /* con OV2_SUB, por contorno de una sola pareja: (fila mínima << 16) | fila máxima de
                            * sus demás aristas; si no, todas las filas */
    int ncont;
    int n, cap;
    int *dif;              /* aristas que empiezan (+1) y acaban (-1) en cada fila: coste de cada franja */
    int signo;             /* con OV2_SUB: signo común del área de sus contornos (0 ninguno, 2 mezcla) */
    bool fallo;
} ov2_trozo;

typedef struct ov2_ctx {
    const bp_path *path;
    bp_mat ctm;
    int w, h;
    ov2_trozo *tr;
    int ntr;
    bool even_odd, por_sub;
    float r, g, b, a;
    bp_blend_mode bm;
    const uint8_t *clip;
    bp_surface *surf;
    int nfr;
    float *buf;            /* huecos (uno por hilo): acumulador, rampas y P con OV2_SUB; reservados antes de pintar */
    size_t hueco;          /* floats por hueco */
    atomic_uint_fast64_t libres;   /* bit i: el hueco i está libre */
    bool usado[64];        /* el hueco i ya lo usó otra franja (su dueño en cada momento es uno solo) */
    int *orden;            /* franjas de más a menos coste (el orden no cambia el resultado, solo el reparto) */
    atomic_int fallo;
} ov2_ctx;

/* Coste: media de aristas activas por fila >= KRIPTA_OV2_MIN_ACT. Sale en cuanto se alcanza. */
static bool ov2_caro(const bp_path *path, bp_mat m, int h) {
    if (h <= 0 || path->pt_len < KRIPTA_OV2_MIN_ACT) return false;
    const double lim = (double)KRIPTA_OV2_MIN_ACT * (double)h, fh = (double)h;
    double suma = 0.0;
    for (int si = 0; si < path->sub_len; si++) {
        const bp_subpath *sub = &path->subs[si];
        int cnt = BP_SUB_COUNT(sub);
        if (cnt < 2) continue;
        const bp_pt *p = &path->pts[sub->start];
        double y0 = m.b * p[0].x + m.d * p[0].y + m.f;
        double yp = y0 < 0.0 ? 0.0 : (y0 > fh ? fh : y0), yf = yp;
        for (int i = 1; i < cnt; i++) {
            double y = m.b * p[i].x + m.d * p[i].y + m.f;
            y = y < 0.0 ? 0.0 : (y > fh ? fh : y);
            suma += fabs(y - yp);
            yp = y;
        }
        suma += fabs(yf - yp);
        if (suma >= lim) return true;
    }
    return false;
}

static bool ov2_crecer(ov2_trozo *t, int nc) {
    ov2_arista *ne = (ov2_arista *)OV2_REALLOC(t->e, (size_t)nc * sizeof(ov2_arista));
    if (!ne) return false;
    t->e = ne;
    uint32_t *nf = (uint32_t *)OV2_REALLOC(t->filas, (size_t)nc * sizeof(uint32_t));
    if (!nf) return false;
    t->filas = nf;
    int8_t *np = (int8_t *)OV2_REALLOC(t->par, (size_t)nc * sizeof(int8_t));
    if (!np) return false;
    t->par = np;
    t->cap = nc;
    return true;
}

static bool ov2_poner(ov2_trozo *t, double xa, double ya, double xb, double yb, int h) {
    if (t->n == t->cap) {
        int nc = t->cap ? t->cap + (t->cap >> 2) + 1024 : 4096;
        if (!ov2_crecer(t, nc)) return false;
    }
    double lo = ya < yb ? ya : yb, hi = ya < yb ? yb : ya;
    int f0 = (int)floor(lo), f1 = (int)ceil(hi) - 1;
    if (f0 < 0) f0 = 0;
    if (f1 > h - 1) f1 = h - 1;
    if (f1 < f0) f1 = f0;
    ov2_arista *e = &t->e[t->n];
    if (ya < yb) { e->xt = xa; e->yt = ya; e->xb = xb; e->yb = yb; e->dir = 1.0f; }
    else { e->xt = xb; e->yt = yb; e->xb = xa; e->yb = ya; e->dir = -1.0f; }
    e->dxdy = (e->xb - e->xt) / (e->yb - e->yt);
    e->sinv = e->dxdy != 0.0 ? (float)(1.0 / fabs(e->dxdy)) : 0.0f;
    t->filas[t->n] = ((uint32_t)f0 << 16) | (uint32_t)f1;
    t->dif[f0]++;
    t->dif[f1 + 1]--;
    t->par[t->n] = 0;
    t->n++;
    return true;
}

/* Un segmento en píxeles, recortado de forma exacta a [0, w] x [0, h]. Con NaN (una coordenada de usuario
 * enorme por la matriz, inf - inf) no hay área que dejar: se salta. */
static bool ov2_segmento(ov2_trozo *t, double x0, double y0, double x1, double y1, int w, int h) {
    if (isnan(x0) || isnan(y0) || isnan(x1) || isnan(y1)) return true;
    if (y0 == y1) return true;
    const double fh = (double)h, fw = (double)w;
    if ((y0 <= 0.0 && y1 <= 0.0) || (y0 >= fh && y1 >= fh)) return true;
    if (x0 >= fw && x1 >= fw) return true;
    /* recorte vertical: la parte fuera de [0, h] no toca ninguna fila */
    if (y0 < 0.0 || y1 < 0.0 || y0 > fh || y1 > fh) {
        double dxdy = (x1 - x0) / (y1 - y0);
        if (y0 < 0.0) { x0 += (0.0 - y0) * dxdy; y0 = 0.0; }
        else if (y0 > fh) { x0 += (fh - y0) * dxdy; y0 = fh; }
        if (y1 < 0.0) { x1 += (0.0 - y1) * dxdy; y1 = 0.0; }
        else if (y1 > fh) { x1 += (fh - y1) * dxdy; y1 = fh; }
        if (y0 == y1 || isnan(x0) || isnan(x1)) return true;
        if (x0 >= fw && x1 >= fw) return true;
    }
    if (x0 >= 0.0 && x1 >= 0.0 && x0 <= fw && x1 <= fw) return ov2_poner(t, x0, y0, x1, y1, h);
    if (x0 <= 0.0 && x1 <= 0.0) return ov2_poner(t, 0.0, y0, 0.0, y1, h);
    /* cruza x = 0 o x = w: se parte por donde cruza, con los cortes calculados desde el extremo de arriba (un lado
     * recorrido en un sentido o en el otro da los mismos trozos) y dejados en el sentido del recorrido */
    const bool sube = y1 < y0;
    const double ux = sube ? x1 : x0, uy = sube ? y1 : y0, vx = sube ? x0 : x1, vy = sube ? y0 : y1;
    double cortes[4] = {0.0, 1.0, 1.0, 1.0};
    int nc = 1;
    double dx = vx - ux;
    double ta = (0.0 - ux) / dx, tb = (fw - ux) / dx;
    if (ta > 0.0 && ta < 1.0) cortes[nc++] = ta;
    if (tb > 0.0 && tb < 1.0) cortes[nc++] = tb;
    if (nc == 3 && cortes[1] > cortes[2]) { double q = cortes[1]; cortes[1] = cortes[2]; cortes[2] = q; }
    cortes[nc++] = 1.0;
    double qx[4], qy[4];
    for (int k = 0; k < nc; k++) {
        qx[k] = k == 0 ? ux : (k == nc - 1 ? vx : ux + dx * cortes[k]);
        qy[k] = k == 0 ? uy : (k == nc - 1 ? vy : uy + (vy - uy) * cortes[k]);
    }
    for (int j = 1; j < nc; j++) {
        const int k = sube ? nc - j : j, a = sube ? k : k - 1, b = sube ? k - 1 : k;
        if (qy[a] == qy[b]) continue;
        double mx = 0.5 * (qx[a] + qx[b]);
        if (mx >= fw) continue;   /* a la derecha: nada */
        if (mx <= 0.0) {
            if (!ov2_poner(t, 0.0, qy[a], 0.0, qy[b], h)) return false;
        } else {
            double ax = qx[a] < 0.0 ? 0.0 : (qx[a] > fw ? fw : qx[a]);
            double bx = qx[b] < 0.0 ? 0.0 : (qx[b] > fw ? fw : qx[b]);
            if (!ov2_poner(t, ax, qy[a], bx, qy[b], h)) return false;
        }
    }
    return true;
}

/* Parejas: dos aristas cercanas del mismo subpath (a menos de 4 posiciones) que salen o llegan al mismo
 * vértice en sentidos opuestos (un extremo en y del contorno) recorren casi las mismas filas: se recorren
 * juntas en esas filas (ov2_pareja). Es la misma suma de áreas; solo se ahorra recorrido. Cada arista elige
 * la compañera con más filas en común; se emparejan las que se eligen mutuamente. */
#define OV2_VENT 3
static double ov2_comun(const ov2_arista *e, const ov2_arista *g) {
    if (e->dir == g->dir) return 0.0;
    double lo, hi;
    if (e->xb == g->xb && e->yb == g->yb) { lo = e->yt > g->yt ? e->yt : g->yt; hi = e->yb; }
    else if (e->xt == g->xt && e->yt == g->yt) { lo = e->yt; hi = e->yb < g->yb ? e->yb : g->yb; }
    else return 0.0;
    return hi - lo;
}

static void ov2_emparejar(ov2_trozo *t, int a, int b) {
    int *mejor = NULL;
    if (b - a < 2) return;
    mejor = (int *)OV2_MALLOC_PAR((size_t)(b - a) * sizeof(int));
    if (!mejor) return;                     /* sin parejas: mismo resultado, más lento */
    for (int i = a; i < b; i++) {
        double m = 0.0; int k = -1;
        int j0 = i - OV2_VENT < a ? a : i - OV2_VENT, j1 = i + OV2_VENT >= b ? b - 1 : i + OV2_VENT;
        for (int j = j0; j <= j1; j++) {
            if (j == i) continue;
            double c = ov2_comun(&t->e[i], &t->e[j]);
            if (c > m) { m = c; k = j; }
        }
        mejor[i - a] = k;
    }
    for (int i = a; i < b; i++) {
        int j = mejor[i - a];
        if (j <= i || mejor[j - a] != i) continue;
        t->par[i] = (int8_t)(j - i);
        t->par[j] = -1;
        uint32_t fi = t->filas[i], fj = t->filas[j];
        uint32_t f0 = (fi >> 16) < (fj >> 16) ? (fi >> 16) : (fj >> 16);
        uint32_t f1 = (fi & 0xFFFFu) > (fj & 0xFFFFu) ? (fi & 0xFFFFu) : (fj & 0xFFFFu);
        t->filas[i] = (f0 << 16) | f1;
    }
    free(mejor);
}

static inline bool ov2_menor(const bp_pt *u, const bp_pt *v) { return u->y < v->y || (u->y == v->y && u->x < v->x); }

/* El contorno cerrado p[idx[0]], ..., p[idx[m - 1]] (idx == NULL: p[0], ..., p[m - 1]) como aristas. El orden de las
 * aristas decide las parejas y cuál va primero en cada una, y con él el redondeo, así que se recorre siempre igual:
 * desde su vértice menor (y, luego x) hacia el menor de sus dos vecinos. Si ese no es el sentido del path, cada
 * arista cambia de signo (dir = -dir, exacto) y el área también: un contorno da los mismos píxeles empiece el path
 * por el vértice que empiece y lo recorra en el sentido que lo recorra. */
static bool ov2_contorno(const ov2_ctx *c, ov2_trozo *t, const bp_pt *p, const int *idx, int m) {
    const bp_mat M = c->ctm;
    const int e_ini = t->n;
    if (t->sub_ini) t->sub_ini[t->ncont++] = e_ini;
    int r = 0;
    for (int i = 1; i < m; i++)
        if (ov2_menor(&p[idx ? idx[i] : i], &p[idx ? idx[r] : r])) r = i;
    const int sig = r + 1 < m ? r + 1 : 0, ant = r > 0 ? r - 1 : m - 1;
    const int paso = ov2_menor(&p[idx ? idx[ant] : ant], &p[idx ? idx[sig] : sig]) ? m - 1 : 1;
    const bp_pt *q = &p[idx ? idx[r] : r];
    const double fx = M.a * q->x + M.c * q->y + M.e;
    const double fy = M.b * q->x + M.d * q->y + M.f;
    double ax = fx, ay = fy, area2 = 0.0;
    for (int i = 1, j = r; i <= m; i++) {
        double bx, by;
        if (i == m) { bx = fx; by = fy; }
        else {
            j = j + paso < m ? j + paso : j + paso - m;
            q = &p[idx ? idx[j] : j];
            bx = M.a * q->x + M.c * q->y + M.e;
            by = M.b * q->x + M.d * q->y + M.f;
        }
        if (c->por_sub) area2 += (ax - fx) * (by - fy) - (bx - fx) * (ay - fy);
        if (!ov2_segmento(t, ax, ay, bx, by, c->w, c->h)) return false;
        ax = bx;
        ay = by;
    }
    if (paso != 1) {
        for (int i = e_ini; i < t->n; i++) t->e[i].dir = -t->e[i].dir;
        area2 = -area2;
    }
    if (KRIPTA_OV2_PAREJAS) ov2_emparejar(t, e_ini, t->n);
    if (t->otras) {
        uint32_t u0 = 0xFFFFu, u1 = 0u;
        int npar = 0;
        for (int i = e_ini; i < t->n; i++) {
            if (t->par[i] != 0) { npar += t->par[i] > 0; continue; }
            uint32_t f = t->filas[i];
            if ((f >> 16) < u0) u0 = f >> 16;
            if ((f & 0xFFFFu) > u1) u1 = f & 0xFFFFu;
        }
        t->otras[t->ncont - 1] = npar == 1 ? (u0 << 16) | u1 : 0xFFFFu;
    }
    if (c->por_sub && (area2 > 0.0 || area2 < 0.0)) {
        int sg = area2 > 0.0 ? 1 : -1;
        if (t->signo == 0) t->signo = sg;
        else if (t->signo != sg) t->signo = 2;
    }
    return true;
}

/* Partición de un subpath en contornos (ver la cabecera). Pila de vértices abiertos y tabla de dispersión con
 * sondeo lineal acotado: punto -> posición en la pila. No se borra nada de la tabla: una entrada vale si su
 * posición sigue en la pila con el mismo punto. Cada vértice entra una vez, así que con el doble de huecos que
 * vértices la carga no pasa de 1/2. Si el sondeo se agota (tabla llena o claves que chocan), el vértice no
 * se reconoce y su contorno queda más grande: igual de correcto. Coste lineal en el número de vértices. */
#define OV2_SONDAS 32
#define OV2_TABLA_MAX (1 << 22)
typedef struct ov2_abierto { int ip, pos; } ov2_abierto;   /* ip < 0: hueco libre */

typedef struct ov2_part {
    int *pila;
    ov2_abierto *tabla;
    int cap_tabla;         /* potencia de 2 */
} ov2_part;

static inline bool ov2_igual(const bp_pt *a, const bp_pt *b) { return a->x == b->x && a->y == b->y; }

static inline uint32_t ov2_disp(const bp_pt *p) {
    double x = p->x == 0.0 ? 0.0 : p->x, y = p->y == 0.0 ? 0.0 : p->y;   /* -0 y +0 son el mismo punto */
    uint64_t a, b;
    memcpy(&a, &x, sizeof a);
    memcpy(&b, &y, sizeof b);
    uint64_t z = a * 0x9E3779B97F4A7C15ull ^ (b + 0x632BE59BD9B4E019ull) * 0xC2B2AE3D27D4EB4Full;
    z ^= z >> 31;
    z *= 0xBF58476D1CE4E5B9ull;
    z ^= z >> 29;
    return (uint32_t)z;
}

static bool ov2_partir(const ov2_ctx *c, ov2_trozo *t, const bp_pt *p, int cnt, ov2_part *P) {
    int nt = 16;
    while (nt < 2L * cnt && nt < P->cap_tabla) nt <<= 1;
    const uint32_t mask = (uint32_t)nt - 1u;
    ov2_abierto *T = P->tabla;
    memset(T, 0xFF, (size_t)nt * sizeof(ov2_abierto));
    int *S = P->pila, top = 0;
    S[0] = 0;
    T[ov2_disp(&p[0]) & mask] = (ov2_abierto){0, 0};
    for (int i = 1; i < cnt; i++) {
        if (ov2_igual(&p[i], &p[S[top]])) continue;            /* tramo de longitud 0 */
        uint32_t hs = ov2_disp(&p[i]) & mask;
        ov2_abierto *e = NULL;
        for (int s = 0; s < OV2_SONDAS; s++, hs = (hs + 1u) & mask) {
            if (T[hs].ip < 0 || ov2_igual(&p[T[hs].ip], &p[i])) { e = &T[hs]; break; }
        }
        if (e && e->ip >= 0 && e->pos <= top && S[e->pos] == e->ip) {
            /* vuelve a un vértice abierto: S[j..top] es un recorrido cerrado */
            const int j = e->pos;
            if (top - j >= 2 && !ov2_contorno(c, t, p, S + j, top - j + 1)) return false;
            top = j;
            continue;
        }
        S[++top] = i;
        if (e) *e = (ov2_abierto){i, top};
    }
    /* lo que queda se cierra con el lado final del subpath, hacia S[0] = p[0] */
    return top < 2 || ov2_contorno(c, t, p, S, top + 1);
}

static void ov2_extraer(void *vctx, int k) {
    ov2_ctx *c = (ov2_ctx *)vctx;
    ov2_trozo *t = &c->tr[k];
    const bp_path *path = c->path;
    ov2_part P = {NULL, NULL, 0};
    t->dif = (int *)OV2_CALLOC((size_t)c->h + 1, sizeof(int));
    if (!t->dif) goto fallo;
    long pts = 0;
    int max_cnt = 0;
    for (int si = t->s0; si < t->s1; si++) {
        int cnt = BP_SUB_COUNT(&path->subs[si]);
        pts += cnt;
        if (cnt > max_cnt) max_cnt = cnt;
    }
    /* casi siempre una arista por punto: se reserva de una vez (sin la holgura de ir doblando) */
    if (pts > 0 && pts < (1L << 30) && !ov2_crecer(t, (int)(pts + (pts >> 6) + 64))) goto fallo;
    if (c->por_sub) {
        /* cada contorno de la partición gasta al menos 3 lados del subpath; sin partición, uno por subpath */
        const size_t nsub = (size_t)(t->s1 - t->s0);
        int nt = 16;
        while (nt < 2L * max_cnt && nt < OV2_TABLA_MAX) nt <<= 1;
        t->sub_ini = (int *)OV2_MALLOC(((size_t)pts / 3u + nsub + 1u) * sizeof(int));
        t->otras = (uint32_t *)OV2_MALLOC(((size_t)pts / 3u + nsub + 1u) * sizeof(uint32_t));
        P.pila = (int *)OV2_MALLOC(((size_t)max_cnt + 1u) * sizeof(int));
        P.tabla = (ov2_abierto *)OV2_MALLOC((size_t)nt * sizeof(ov2_abierto));
        P.cap_tabla = nt;
        if (!t->sub_ini || !t->otras || !P.pila || !P.tabla) {
            /* sin memoria para partir: cada subpath es un contorno */
            free(t->sub_ini);
            free(t->otras);
            free(P.pila);
            free(P.tabla);
            P.pila = NULL;
            P.tabla = NULL;
            t->sub_ini = (int *)OV2_MALLOC((nsub + 1u) * sizeof(int));
            t->otras = (uint32_t *)OV2_MALLOC((nsub + 1u) * sizeof(uint32_t));
            if (!t->sub_ini || !t->otras) goto fallo;
        }
    }
    for (int si = t->s0; si < t->s1; si++) {
        const bp_subpath *sub = &path->subs[si];
        int cnt = BP_SUB_COUNT(sub);
        if (cnt < 2) continue;
        const bp_pt *p = &path->pts[sub->start];
        if (!(P.pila ? ov2_partir(c, t, p, cnt, &P) : ov2_contorno(c, t, p, NULL, cnt))) goto fallo;
    }
    if (t->sub_ini) t->sub_ini[t->ncont] = t->n;
    free(P.pila);
    free(P.tabla);
    return;
fallo:
    free(P.pila);
    free(P.tabla);
    t->fallo = true;
    atomic_store(&c->fallo, 1);
}

/* Una fila (o parte de fila, de altura dy) de la arista, de x0 a x1: la acumulación de font-rs (la suma
 * prefija de cada fila da el área con signo de cada píxel). Devuelve la última columna tocada. */
static inline int ov2_fila(float *restrict row, double x0, double x1, double dy, float dir, double sinv, int *restrict pil) {
    float d = (float)dy * dir;
    double xl = x0 < x1 ? x0 : x1, xr = x0 < x1 ? x1 : x0;
    int il = (int)xl;
    double fl = xl - (double)il, wd = xr - xl;
    *pil = il;
    if (fl + wd <= 1.0) {
        float xmf = (float)(fl + 0.5 * wd);
        row[il] += d - d * xmf;
        row[il + 1] += d * xmf;
        return il + 1;
    }
    double s = (dy == 1.0) ? sinv : 1.0 / wd;
    double a0 = 0.5 * s * (1.0 - fl) * (1.0 - fl);
    if (fl + wd <= 2.0) {
        double x1f = fl + wd - 1.0;
        double am = 0.5 * s * x1f * x1f;
        row[il] += (float)(d * a0);
        row[il + 1] += (float)(d * (1.0 - a0 - am));
        row[il + 2] += (float)(d * am);
        return il + 2;
    }
    int ir = (int)ceil(xr);
    double x1f = xr - (double)ir + 1.0;
    double am = 0.5 * s * x1f * x1f;
    double a1 = s * (1.5 - fl);
    row[il] += (float)(d * a0);
    row[il + 1] += (float)(d * (a1 - a0));
    float ds = (float)(d * s);
    for (int xi = il + 2; xi < ir - 1; xi++) row[xi] += ds;
    double a2 = a1 + (double)(ir - il - 3) * s;
    row[ir - 1] += (float)(d * (1.0 - a2 - am));
    row[ir] += (float)(d * am);
    return ir;
}

/* Deja en las filas [ys0, ys1) de acc (fila ys0 en acc[0], paso st) el área con signo de la arista.
 * Con cmin != NULL, amplía el intervalo de columnas tocadas de cada fila. x >= 0 siempre (recorte).
 * Las filas enteras de una arista empinada (|dx/dy| <= 1) cruzan como mucho un borde de columna: se
 * parten en ese borde y cada trozo deja su área en su columna y la siguiente, sin ramas. */
static inline bool ov2_tramo(float *restrict acc, int st, const ov2_arista *restrict e, double ya, double yz,
                             int ys0, int ys1, int *restrict cmin, int *restrict cmax) {
    const double yt = e->yt, yb = e->yb, xt = e->xt, dxdy = e->dxdy;
    double ylo = yt > (double)ys0 ? yt : (double)ys0;
    double yhi = yb < (double)ys1 ? yb : (double)ys1;
    if (ya > ylo) ylo = ya;
    if (yz < yhi) yhi = yz;
    if (!(ylo < yhi)) return false;
    const float dir = e->dir;
    int ry = (int)ylo;
    const int r1 = (int)ceil(yhi);
    double t0 = ylo;
    double x0 = (ylo == yt) ? xt : xt + (ylo - yt) * dxdy;
    float *restrict row = acc + (size_t)(ry - ys0) * (size_t)st;
    const double adx = fabs(dxdy);
    const double sinv_f = e->sinv;
    if (KRIPTA_OV2_EMPINADA && adx <= 1.0 && r1 - ry >= 3) {
        /* primera fila (quizá parcial) */
        double t1 = (double)(ry + 1);
        double x1 = xt + (t1 - yt) * dxdy;
        int il;
        int ir0 = ov2_fila(row, x0, x1, t1 - t0, dir, sinv_f, &il);
        if (cmin) {
            if (il < cmin[ry - ys0]) cmin[ry - ys0] = il;
            if (ir0 > cmax[ry - ys0]) cmax[ry - ys0] = ir0;
        }
        ry++; row += st; t0 = t1; x0 = x1;
        /* filas enteras: hasta la última, que puede ser parcial */
        const double sinv = sinv_f;
        const float fd = dir;
        for (; ry < r1 - 1; ry++, row += st) {
            double x1b = x0 + dxdy;
            double xl = x0 < x1b ? x0 : x1b, xr = x0 < x1b ? x1b : x0;
            int jl = (int)xl;
            double c1 = (double)(jl + 1);
            double ex = xr - c1;
            ex = ex > 0.0 ? ex : 0.0;              /* lo que pasa del borde de la columna jl */
            double h2 = ex * sinv;                  /* fracción de la altura en la columna jl + 1 */
            double xm1 = 0.5 * (xl + (xr < c1 ? xr : c1)) - (double)jl;
            float H1 = (float)(1.0 - h2) * fd, H2 = (float)h2 * fd;
            float m1 = (float)xm1, m2 = (float)(0.5 * ex);
            row[jl] += H1 - H1 * m1;
            row[jl + 1] += H1 * m1 + (H2 - H2 * m2);
            row[jl + 2] += H2 * m2;
            if (cmin) {
                if (jl < cmin[ry - ys0]) cmin[ry - ys0] = jl;
                if (jl + 2 > cmax[ry - ys0]) cmax[ry - ys0] = jl + 2;
            }
            x0 = x1b;
        }
        t0 = (double)ry;
        x0 = xt + (t0 - yt) * dxdy;
    }
    for (; ry < r1; ry++, row += st) {
        double t1 = (double)(ry + 1) < yhi ? (double)(ry + 1) : yhi;
        double x1 = (t1 == yb) ? e->xb : xt + (t1 - yt) * dxdy;
        int il;
        int ir = ov2_fila(row, x0, x1, t1 - t0, dir, sinv_f, &il);
        if (cmin) {
            int fr = ry - ys0;
            if (il < cmin[fr]) cmin[fr] = il;
            if (ir > cmax[fr]) cmax[fr] = ir;
        }
        t0 = t1;
        x0 = x1;
    }
    return true;
}

static inline bool ov2_depositar(float *restrict acc, int st, const ov2_arista *restrict e, int ys0, int ys1,
                                 int *restrict cmin, int *restrict cmax) {
    return ov2_tramo(acc, st, e, e->yt, e->yb, ys0, ys1, cmin, cmax);
}

static inline double ov2_x(const ov2_arista *e, double y) {
    return (y == e->yb) ? e->xb : (y == e->yt ? e->xt : e->xt + (y - e->yt) * e->dxdy);
}

/* Lo que deja una fila de una arista, en la forma de ov2_fila: celdas il, il + 1, il + 2 .. ir - 2 (vm cada
 * una), ir - 1 e ir. Estrecha (ir = il + 1): v0 y v1. Dos columnas (ir = il + 2): v0, v1 y vr. */
typedef struct ov2_dep { int il, ir; double v0, v1, vm, vr1, vr; } ov2_dep;

static inline void ov2_desc(double x0, double x1, double dy, double dir, double sinv, ov2_dep *D) {
    double d = dy * dir;
    double xl = x0 < x1 ? x0 : x1, xr = x0 < x1 ? x1 : x0;
    int il = (int)xl;
    double fl = xl - (double)il, wd = xr - xl;
    D->il = il;
    if (fl + wd <= 1.0) {
        double xmf = fl + 0.5 * wd;
        D->ir = il + 1; D->v0 = d - d * xmf; D->v1 = d * xmf; D->vm = D->vr1 = D->vr = 0.0;
        return;
    }
    double s = (dy == 1.0) ? sinv : 1.0 / wd;
    double a0 = 0.5 * s * (1.0 - fl) * (1.0 - fl);
    if (fl + wd <= 2.0) {
        double x1f = fl + wd - 1.0, am = 0.5 * s * x1f * x1f;
        D->ir = il + 2; D->v0 = d * a0; D->v1 = d * (1.0 - a0 - am); D->vr = d * am; D->vm = D->vr1 = 0.0;
        return;
    }
    int ir = (int)ceil(xr);
    double x1f = xr - (double)ir + 1.0, am = 0.5 * s * x1f * x1f, a1 = s * (1.5 - fl);
    double a2 = a1 + (double)(ir - il - 3) * s;
    D->ir = ir; D->v0 = d * a0; D->v1 = d * (a1 - a0); D->vm = d * s; D->vr1 = d * (1.0 - a2 - am); D->vr = d * am;
}

static inline void ov2_aplicar(float *restrict row, const ov2_dep *D) {
    int il = D->il, ir = D->ir;
    row[il] += (float)D->v0;
    row[il + 1] += (float)D->v1;
    if (ir == il + 1) return;
    if (ir == il + 2) { row[ir] += (float)D->vr; return; }
    float vm = (float)D->vm;
    for (int xi = il + 2; xi < ir - 1; xi++) row[xi] += vm;
    row[ir - 1] += (float)D->vr1;
    row[ir] += (float)D->vr;
}

/* Una fila de la pareja: si las dos tocan las mismas columnas, una sola escritura por celda. */
static inline void ov2_par_fila(float *restrict row, double xa0, double xa1, double xb0, double xb1, double dy,
                                double da, double db, double sa, double sb, int fr,
                                int *restrict cmin, int *restrict cmax) {
    ov2_dep P, Q;
    ov2_desc(xa0, xa1, dy, da, sa, &P);
    ov2_desc(xb0, xb1, dy, db, sb, &Q);
    int il = P.il < Q.il ? P.il : Q.il, ir = P.ir > Q.ir ? P.ir : Q.ir;
    if (P.il == Q.il && P.ir == Q.ir) {
        P.v0 += Q.v0; P.v1 += Q.v1; P.vm += Q.vm; P.vr1 += Q.vr1; P.vr += Q.vr;
        ov2_aplicar(row, &P);
    } else {
        ov2_aplicar(row, &P);
        ov2_aplicar(row, &Q);
    }
    if (cmin) {
        if (il < cmin[fr]) cmin[fr] = il;
        if (ir > cmax[fr]) cmax[fr] = ir;
    }
}

/* Hueco de una franja: acumulador (float, KRIPTA_OV2_FILAS x st), rampas (double, mismo tamaño, alineadas) y, con
 * OV2_SUB, P (double, KRIPTA_OV2_FILAS x st; las dos columnas de más no se pintan). Las rampas van en double:
 * cada una deja +d s y -d s en columnas distintas, y en float la suma por prefijo de cientos de miles por fila
 * pierde precisión. P va en double para que 1 - c no pierda las capas muy finas (en float, 1 - 1e-7 ya se
 * redondea a un 20 %). */
static inline size_t ov2_od(int st) { return ((size_t)KRIPTA_OV2_FILAS * (size_t)st + 1u) & ~(size_t)1u; }

/* Fila entera (dy = 1) de una arista tendida (|dx/dy| >= 1), sin ramas: celdas il, il + 1, ir - 1 e ir en row, y
 * el tramo constante d s de il + 2 a ir - 2 como rampa en drow (+d s en il + 2, -d s en ir - 1; drow se suma
 * por prefijo antes que row). Con ir = il + 2 la rampa deja -d s en il + 1, que es justo lo que sobra en las
 * fórmulas generales: el caso de dos columnas sale igual sin rama. Solo cae al caso general si ir < il + 2. */
static inline void ov2_llana(float *restrict row, double *restrict drow, double x0, double x1, double d, double s,
                             double sinv_d, int *restrict pil, int *restrict pir) {
    double xl = x0 < x1 ? x0 : x1, xr = x0 < x1 ? x1 : x0;
    int il = (int)xl, ir = (int)ceil(xr);
    *pil = il;
    if (ir < il + 2) { *pir = ov2_fila(row, x0, x1, 1.0, (float)d, sinv_d, pil); return; }
    double fl = xl - (double)il, x1f = xr - (double)ir + 1.0;
    double a0 = 0.5 * s * (1.0 - fl) * (1.0 - fl), am = 0.5 * s * x1f * x1f;
    double a1 = s * (1.5 - fl), a2 = a1 + (double)(ir - il - 3) * s;
    double ds = d * s;
    row[il] += (float)(d * a0);
    row[il + 1] += (float)(d * (a1 - a0));
    drow[il + 2] += ds;
    drow[ir - 1] -= ds;
    row[ir - 1] += (float)(d * (1.0 - a2 - am));
    row[ir] += (float)(d * am);
    *pir = ir;
}

static inline float ov2_cob(float s, bool eo) {
    float c = fabsf(s);
    if (eo) {
        c = fmodf(c, 2.0f);
        if (c > 1.0f) c = 2.0f - c;
    } else if (c > 1.0f) {
        c = 1.0f;
    }
    return c;
}

/* Capa de cobertura min(|s|, 1) en la celda x de la fila pr de P (sin ramas: con s = 0 multiplica por 1). */
static inline void ov2_capa(double *restrict pr, int x, float s) {
    pr[x] *= 1.0 - (double)ov2_cob(s, false);
}

/* n filas enteras seguidas (la primera, fila fr de la franja) que el contorno solo cruza con dos aristas tendidas
 * (|dx/dy| >= 1), con x arriba xa la de dirección da y xb la de dirección db: la suma por prefijo de la celda c es
 * da R_a(c) + db R_b(c), donde R(c) es el área de la celda a la derecha de la arista, Q(c + 1 - l) - Q(c - l) con l
 * el extremo izquierdo de la arista en la fila, k = |dx/dy| y Q(v) = 0 (v <= 0), v^2 / 2k (0 <= v <= k), v - k/2
 * (v >= k). A la izquierda de las dos y a la derecha de las dos (da + db = 0) no queda nada; como da = -db, la capa
 * de la celda c es |R_a(c) - R_b(c)|.
 *
 * R de una celda que empieza a p de l: Q(p + 1) - Q(p) = (u1 - u0)(u1 + u0) / 2k + clamp(p + 1 - k, 0, 1), con
 * u = clamp(p, 0, k). R solo cambia con p en [-1, k] y lo hace como mucho tanto como p; cada término está en [0, 1]. */
static inline float ov2_r(float p, float k, float i2k) {
    const float u0 = fminf(fmaxf(p, 0.0f), k), u1 = fminf(fmaxf(p + 1.0f, 0.0f), k);
    return (u1 - u0) * (u1 + u0) * i2k + fminf(fmaxf(p + 1.0f - k, 0.0f), 1.0f);
}

/* Las celdas se calculan en float, cuatro filas por instrucción: p = (j - o) - f, con o la columna de la celda donde
 * empieza la arista respecto a c0 y f su parte fraccionaria, y j - o un entero exacto (anchos de menos de 2^24 px).
 * Donde R cambia, |p| <= k + 1, así que el error de p es de 2^-24 (k + 1) como mucho, y el de la capa, de unos
 * 2^-23 (k + 2) + 4e-7 (el de las operaciones con términos en [0, 1]); P sigue en double. */
static void ov2_tendidas(double *restrict P, int st, int fr, int n, double xa, double dxa, double xb, double dxb) {
    double c0[KRIPTA_OV2_FILAS];
    float oa[KRIPTA_OV2_FILAS], fa[KRIPTA_OV2_FILAS], ob[KRIPTA_OV2_FILAS], fb[KRIPTA_OV2_FILAS];
    float m[8][KRIPTA_OV2_FILAS];
    const double ka = fabs(dxa), kb = fabs(dxb);
    const float fka = (float)ka, fkb = (float)kb, ia = (float)(0.5 / ka), ib = (float)(0.5 / kb);
    const double la0 = xa + (dxa < 0.0 ? dxa : 0.0), lb0 = xb + (dxb < 0.0 ? dxb : 0.0);
    int K = 0;
    for (int k = 0; k < n; k++) {
        const double la = fmax(la0 + (double)k * dxa, 0.0), lb = fmax(lb0 + (double)k * dxb, 0.0);   /* x >= 0 */
        const double r = fmax(la + ka, lb + kb), ea = floor(la), eb = floor(lb);
        c0[k] = fmin(ea, eb);
        const int nc = (int)ceil(r) - (int)c0[k];
        K = nc > K ? nc : K;
        oa[k] = (float)(ea - c0[k]);
        ob[k] = (float)(eb - c0[k]);
        fa[k] = (float)(la - ea);
        fb[k] = (float)(lb - eb);
    }
    /* de 8 en 8 columnas relativas, todas las filas a la vez; a la derecha de las dos aristas la capa es 0 (las dos
     * R valen 1), así que cada fila pone las K celdas (las que caben) */
    for (int j0 = 0; j0 < K; j0 += 8) {
        const int nj = K - j0 < 8 ? K - j0 : 8;
        for (int j = 0; j < nj; j++) {
            const float d = (float)(j0 + j);
            for (int k = 0; k < n; k++) {
                float v = fabsf(ov2_r((d - oa[k]) - fa[k], fka, ia) - ov2_r((d - ob[k]) - fb[k], fkb, ib));
                m[j][k] = 1.0f - fminf(v, 1.0f);
            }
        }
        for (int k = 0; k < n; k++) {
            double *restrict pr = P + (size_t)(fr + k) * (size_t)st + (size_t)c0[k] + (size_t)j0;
            const int resto = st - (int)c0[k] - j0, hasta = resto < nj ? resto : nj;
            for (int j = 0; j < hasta; j++) pr[j] *= (double)m[j][k];
        }
    }
}

enum { OV2_ACC = 1, OV2_RAMPA = 2 };   /* lo que deja una pareja: algo en acc, algo en las rampas */

/* n filas enteras seguidas (la primera, fila fr de la franja) que el contorno solo cruza con una pareja de aristas
 * empinadas (|dx/dy| <= 1), con x arriba xa y xb en la primera. Si las dos empiezan cada fila en la misma columna il,
 * cada una cruza como mucho el borde il + 1. El área de la celda il a la derecha de una arista es
 * 1 - m + R1, con m su x media relativa a il y R1 = e^2 / 2|dx/dy| lo que pasa a il + 1 (e = lo que la arista
 * sobrepasa il + 1, con su extremo izquierdo l y |dx/dy| = k, e = l + k - il - 1); las dos van en sentidos opuestos,
 * así que las capas son |wm + R1a - R1b| en il y |R1a - R1b| en il + 1, con wm la distancia entre sus x medias, que
 * es lineal en la fila, igual que l. Primero todas las filas (sin ramas, vectorizable), luego las capas; una fila
 * en la que empiezan en columnas distintas va al acumulador. */
static int ov2_empinadas(double *restrict P, float *restrict acc, int st, int fr, int n, double xa, double dxa,
                         double xb, double dxb, double da, double db, double sa, double sb,
                         int *restrict cmin, int *restrict cmax) {
    double m[2 * KRIPTA_OV2_FILAS];
    long col[KRIPTA_OV2_FILAS];
    const double ka1 = fabs(dxa) - 1.0, kb1 = fabs(dxb) - 1.0, ha = 0.5 * sa, hb = 0.5 * sb;
    const double la0 = xa + (dxa < 0.0 ? dxa : 0.0), lb0 = xb + (dxb < 0.0 ? dxb : 0.0);
    const double w0 = (xb + 0.5 * dxb) - (xa + 0.5 * dxa), dw = dxb - dxa;
    for (int k = 0; k < n; k++) {
        const double la = la0 + (double)k * dxa, lb = lb0 + (double)k * dxb;
        const double fa = floor(la), fb = floor(lb);
        const double ea = fmax(la - fa + ka1, 0.0), eb = fmax(lb - fa + kb1, 0.0);
        const double r1 = ha * ea * ea - hb * eb * eb;
        const double c0 = fabs((w0 + (double)k * dw) + r1), c1 = fabs(r1);
        col[k] = (long)((fa == fb && fa >= 0.0) ? fa : -1.0);
        m[2 * k] = 1.0 - fmin(c0, 1.0);
        m[2 * k + 1] = 1.0 - fmin(c1, 1.0);
    }
    int hecho = 0;
    double *restrict pf = P + (size_t)fr * (size_t)st;
    for (int k = 0; k < n; k++, pf += st) {
        if (col[k] >= 0) {
            pf[col[k]] *= m[2 * k];
            pf[col[k] + 1] *= m[2 * k + 1];
        } else {
            double a0 = xa + (double)k * dxa, b0 = xb + (double)k * dxb;
            ov2_par_fila(acc + (size_t)(fr + k) * (size_t)st, a0, a0 + dxa, b0, b0 + dxb, 1.0, da, db, sa, sb,
                         fr + k, cmin, cmax);
            hecho = OV2_ACC;
        }
    }
    return hecho;
}

/* La pareja (A, B), de sentidos opuestos y con un extremo común: en las filas que recorren las dos, si en una
 * fila las dos tocan las mismas columnas, sus áreas se suman antes de dejarlas (la mitad de escrituras y un
 * solo recorrido); si no, cada una deja la suya. Fuera de esas filas, la que sobresale va sola.
 * Con P (capas), en las filas enteras que el contorno solo cruza con esta pareja (fuera de otras, ver
 * ov2_trozo) la suma por prefijo de cada celda se calcula directamente y su capa se pone al momento, sin pasar
 * por el acumulador. Devuelve OV2_ACC si ha dejado algo en acc y OV2_RAMPA si en las rampas. */
static int ov2_pareja(float *restrict acc, int st, const ov2_arista *A, const ov2_arista *B, int ys0, int ys1,
                       int *restrict cmin, int *restrict cmax, double *restrict P, uint32_t otras) {
    double c0, c1;
    int hecho;
    if (A->xb == B->xb && A->yb == B->yb) {
        c0 = A->yt > B->yt ? A->yt : B->yt; c1 = A->yb;
        const ov2_arista *L = A->yt < B->yt ? A : B;
        hecho = ov2_tramo(acc, st, L, L->yt, c0, ys0, ys1, cmin, cmax) ? OV2_ACC : 0;
    } else {
        c0 = A->yt; c1 = A->yb < B->yb ? A->yb : B->yb;
        const ov2_arista *L = A->yb > B->yb ? A : B;
        hecho = ov2_tramo(acc, st, L, c1, L->yb, ys0, ys1, cmin, cmax) ? OV2_ACC : 0;
    }
    double ylo = c0 > (double)ys0 ? c0 : (double)ys0;
    double yhi = c1 < (double)ys1 ? c1 : (double)ys1;
    if (!(ylo < yhi)) return hecho;
    const double da = A->dir, db = B->dir;
    const double sa = A->sinv, sb = B->sinv;
    int ry = (int)ylo;
    const int r1 = (int)ceil(yhi);
    double t0 = ylo, xa0 = ov2_x(A, t0), xb0 = ov2_x(B, t0);
    float *restrict row = acc + (size_t)(ry - ys0) * (size_t)st;
    const bool empinadas = fabs(A->dxdy) <= 1.0 && fabs(B->dxdy) <= 1.0;
    if (empinadas) {
        /* primera fila si es parcial; filas enteras sin ramas (también las que siguen de la franja anterior);
         * la última fila, si es parcial, en el bucle general de abajo */
        if (t0 > (double)ry) {
            double t1 = (double)(ry + 1) < yhi ? (double)(ry + 1) : yhi;
            double xa1 = ov2_x(A, t1), xb1 = ov2_x(B, t1);
            ov2_par_fila(row, xa0, xa1, xb0, xb1, t1 - t0, da, db, sa, sb, ry - ys0, cmin, cmax);
            hecho |= OV2_ACC;
            ry++; row += st; xa0 = xa1; xb0 = xb1;
        }
        const int rf = (int)yhi;
        double xa1, xb1;
        const double dxa = A->dxdy, dxb = B->dxdy;
        const int o0 = (int)(otras >> 16), o1 = (int)(otras & 0xFFFFu);
        for (; ry < rf; ry++, row += st) {
            if (P && (ry < o0 || ry > o1)) {
                /* las filas que el contorno solo cruza con esta pareja, de una vez */
                const int fin = ry < o0 && o0 < rf ? o0 : rf, n = fin - ry;
                hecho |= ov2_empinadas(P, acc, st, ry - ys0, n, xa0, dxa, xb0, dxb, da, db, sa, sb, cmin, cmax);
                xa0 += (double)n * dxa;
                xb0 += (double)n * dxb;
                ry = fin - 1;
                row += (size_t)(n - 1) * (size_t)st;
                continue;
            }
            xa1 = xa0 + dxa; xb1 = xb0 + dxb;
            double la = xa0 < xa1 ? xa0 : xa1, ra = xa0 < xa1 ? xa1 : xa0;
            double lb = xb0 < xb1 ? xb0 : xb1, rb = xb0 < xb1 ? xb1 : xb0;
            int il = (int)la;
            if ((int)lb != il) {
                ov2_par_fila(row, xa0, xa1, xb0, xb1, 1.0, da, db, sa, sb, ry - ys0, cmin, cmax);
                hecho |= OV2_ACC;
            } else {
                /* cada una cruza como mucho el borde il + 1: se parte ahí (alturas 1 - h y h, h = e s). Una
                 * arista deja (1 - h)(1 - m) en il, h e / 2 en il + 2 y el resto de su dirección en il + 1; las
                 * dos de la pareja van en sentidos opuestos y cruzan la fila entera, así que lo de il + 1 es
                 * -(lo de il + lo de il + 2). Coordenadas relativas a la columna il. */
                double fi = (double)il;
                double ua = la - fi, va = ra - fi, ub = lb - fi, vb = rb - fi;
                double ea = va - 1.0, eb = vb - 1.0;
                ea = ea > 0.0 ? ea : 0.0;
                eb = eb > 0.0 ? eb : 0.0;
                double ma = 0.5 * (ua + (va < 1.0 ? va : 1.0)), mb = 0.5 * (ub + (vb < 1.0 ? vb : 1.0));
                double qa = ea * sa, qb = eb * sb;
                float v0 = (float)(da * ((1.0 - qa) * (1.0 - ma) - (1.0 - qb) * (1.0 - mb)));
                float v2 = (float)(da * 0.5 * (qa * ea - qb * eb));
                hecho |= OV2_ACC;
                row[il] += v0;
                row[il + 1] -= v0 + v2;
                row[il + 2] += v2;
                if (cmin) {
                    int fr = ry - ys0;
                    int m0 = cmin[fr], m1 = cmax[fr];   /* sin ramas: se escriben siempre */
                    cmin[fr] = il < m0 ? il : m0;
                    cmax[fr] = il + 2 > m1 ? il + 2 : m1;
                }
            }
            xa0 = xa1; xb0 = xb1;
        }
        t0 = (double)ry;
        if (ry < r1) { xa0 = ov2_x(A, t0); xb0 = ov2_x(B, t0); }
    } else if (KRIPTA_OV2_RAMPA && fabs(A->dxdy) >= 1.0 && fabs(B->dxdy) >= 1.0) {
        /* las dos tendidas: filas enteras sin ramas (ov2_llana), con la rampa en el bloque de detrás de acc */
        if (t0 > (double)ry) {
            double t1 = (double)(ry + 1) < yhi ? (double)(ry + 1) : yhi;
            double xa1 = ov2_x(A, t1), xb1 = ov2_x(B, t1);
            ov2_par_fila(row, xa0, xa1, xb0, xb1, t1 - t0, da, db, sa, sb, ry - ys0, cmin, cmax);
            hecho |= OV2_ACC;
            ry++; row += st; xa0 = xa1; xb0 = xb1;
        }
        const int rf = (int)yhi;
        const double dxa = A->dxdy, dxb = B->dxdy;
        const int o0 = (int)(otras >> 16), o1 = (int)(otras & 0xFFFFu);
        double *restrict drow = (double *)(acc + ov2_od(st)) + (size_t)(ry - ys0) * (size_t)st;
        for (; ry < rf; ry++, row += st, drow += st) {
            if (P && (ry < o0 || ry > o1)) {
                /* las filas que el contorno solo cruza con esta pareja, de una vez */
                const int fin = ry < o0 && o0 < rf ? o0 : rf, n = fin - ry;
                ov2_tendidas(P, st, ry - ys0, n, xa0, dxa, xb0, dxb);
                xa0 += (double)n * dxa;
                xb0 += (double)n * dxb;
                ry = fin - 1;
                row += (size_t)(n - 1) * (size_t)st;
                drow += (size_t)(n - 1) * (size_t)st;
                continue;
            }
            double xa1 = xa0 + dxa, xb1 = xb0 + dxb;
            hecho |= OV2_ACC | OV2_RAMPA;
            int ila, ira, ilb, irb;
            ov2_llana(row, drow, xa0, xa1, da, sa, sa, &ila, &ira);
            ov2_llana(row, drow, xb0, xb1, db, sb, sb, &ilb, &irb);
            if (cmin) {
                int fr = ry - ys0, il = ila < ilb ? ila : ilb, ir = ira > irb ? ira : irb;
                int m0 = cmin[fr], m1 = cmax[fr];
                cmin[fr] = il < m0 ? il : m0;
                cmax[fr] = ir > m1 ? ir : m1;
            }
            xa0 = xa1; xb0 = xb1;
        }
        t0 = (double)ry;
        if (ry < r1) { xa0 = ov2_x(A, t0); xb0 = ov2_x(B, t0); }
    }
    for (; ry < r1; ry++, row += st) {
        double t1 = (double)(ry + 1) < yhi ? (double)(ry + 1) : yhi;
        double xa1 = ov2_x(A, t1), xb1 = ov2_x(B, t1);
        ov2_par_fila(row, xa0, xa1, xb0, xb1, t1 - t0, da, db, sa, sb, ry - ys0, cmin, cmax);
        hecho |= OV2_ACC;
        t0 = t1; xa0 = xa1; xb0 = xb1;
    }
    return hecho;
}

static inline void ov2_pixel(const ov2_ctx *c, size_t idx, float cov) {
    if (cov <= 1e-6f) return;
    if (c->clip && !c->clip[idx]) return;
    if (!c->surf->premul) composite_straight_px(&c->surf->rgba[idx * 4], c->r, c->g, c->b, c->a * cov, c->bm);
    else bp_composite_pixel(c->surf, (int)idx, c->r, c->g, c->b, c->a * cov, c->bm);
}

/* Un hueco libre. Nunca corren a la vez más franjas que huecos (ver ov2_rellenar), así que siempre hay uno. */
static int ov2_tomar(ov2_ctx *c) {
    uint_fast64_t m = atomic_load_explicit(&c->libres, memory_order_acquire);
    for (;;) {
        int i = __builtin_ctzll((unsigned long long)m);
        if (atomic_compare_exchange_weak_explicit(&c->libres, &m, m & ~((uint_fast64_t)1 << i), memory_order_acq_rel,
                                                  memory_order_acquire))
            return i;
    }
}

static void ov2_franja(void *vctx, int kl) {
    ov2_ctx *c = (ov2_ctx *)vctx;
    const int w = c->w, st = w + 2;
    const int k = c->orden[kl];
    const int ys0 = k * KRIPTA_OV2_FILAS;
    const int ys1 = (ys0 + KRIPTA_OV2_FILAS < c->h) ? ys0 + KRIPTA_OV2_FILAS : c->h;
    const int nf = ys1 - ys0;
    /* sin reservas aquí: todo lo que usa la franja se reservó antes de pintar nada */
    const int hu = ov2_tomar(c);
    float *acc = c->buf + (size_t)hu * c->hueco;
    double *P = NULL;
    int cmin[KRIPTA_OV2_FILAS], cmax[KRIPTA_OV2_FILAS];
    if (c->usado[hu]) memset(acc, 0, c->hueco * sizeof(float));
    c->usado[hu] = true;
    if (c->por_sub) {
        /* P: lo que dejan sin cubrir las capas hechas, prod(1 - c_i) */
        P = (double *)(acc + ov2_od(st) + 2 * (size_t)KRIPTA_OV2_FILAS * (size_t)st);
        for (size_t i = 0; i < (size_t)nf * (size_t)st; i++) P[i] = 1.0;
        for (int i = 0; i < nf; i++) { cmin[i] = st; cmax[i] = -1; }
    }
    const uint32_t lo = (uint32_t)ys0, hi = (uint32_t)(ys1 - 1);
    bool sucio = false, rampa = false;
    for (int ti = 0; ti < c->ntr; ti++) {
        const ov2_trozo *t = &c->tr[ti];
        const uint32_t *fil = t->filas;
        if (!c->por_sub) {
            const int8_t *par = t->par;
            for (int i = 0; i < t->n; i++) {
                uint32_t f = fil[i];
                if ((f >> 16) > hi || (f & 0xFFFFu) < lo || par[i] < 0) continue;
                if (par[i] > 0) ov2_pareja(acc, st, &t->e[i], &t->e[i + par[i]], ys0, ys1, NULL, NULL, NULL, 0u);
                else ov2_depositar(acc, st, &t->e[i], ys0, ys1, NULL, NULL);
            }
            continue;
        }
        for (int s = 0; s < t->ncont; s++) {
            int i0 = t->sub_ini[s], i1 = t->sub_ini[s + 1];
            const int8_t *par = t->par;
            for (int i = i0; i < i1; i++) {
                uint32_t f = fil[i];
                if ((f >> 16) > hi || (f & 0xFFFFu) < lo || par[i] < 0) continue;
                if (par[i] > 0) {
                    int hecho = ov2_pareja(acc, st, &t->e[i], &t->e[i + par[i]], ys0, ys1, cmin, cmax, P, t->otras[s]);
                    sucio |= (hecho & OV2_ACC) != 0;
                    rampa |= (hecho & OV2_RAMPA) != 0;
                } else {
                    sucio |= ov2_depositar(acc, st, &t->e[i], ys0, ys1, cmin, cmax);
                }
            }
            if (!sucio) continue;
            /* resolver el contorno: capa del mismo color encima de las anteriores */
            for (int fr = 0; fr < nf; fr++) {
                if (cmax[fr] < 0) continue;
                float *row = acc + (size_t)fr * (size_t)st;
                double *pr = P + (size_t)fr * (size_t)st;
                int x0 = cmin[fr] < 0 ? 0 : cmin[fr], x1 = cmax[fr] + 1;
                if (x1 > st) x1 = st;
                float sacc = 0.0f;
                if (rampa) {
                    double *drow = (double *)(acc + ov2_od(st)) + (size_t)fr * (size_t)st;
                    double sd = 0.0;
                    for (int x = x0; x < x1; x++) {
                        sd += drow[x];
                        drow[x] = 0.0;
                        sacc += row[x] + (float)sd;
                        row[x] = 0.0f;
                        ov2_capa(pr, x, sacc);
                    }
                } else {
                    for (int x = x0; x < x1; x++) {
                        sacc += row[x];
                        row[x] = 0.0f;
                        ov2_capa(pr, x, sacc);
                    }
                }
                cmin[fr] = st;
                cmax[fr] = -1;
            }
            sucio = false;
            rampa = false;
        }
    }
    for (int fr = 0; fr < nf; fr++) {
        size_t base = (size_t)(ys0 + fr) * (size_t)w;
        if (!c->por_sub) {
            float *row = acc + (size_t)fr * (size_t)st;
            const double *drow = (const double *)(acc + ov2_od(st)) + (size_t)fr * (size_t)st;
            float s = 0.0f;
            double sd = 0.0;
            for (int x = 0; x < w; x++) {
                sd += drow[x];
                s += row[x] + (float)sd;
                float cv = ov2_cob(s, c->even_odd);
                ov2_pixel(c, base + (size_t)x, cv);
            }
        } else {
            const double *pr = P + (size_t)fr * (size_t)st;
            for (int x = 0; x < w; x++) {
                if (pr[x] < 1.0) ov2_pixel(c, base + (size_t)x, (float)(1.0 - pr[x]));
            }
        }
    }
    atomic_fetch_or_explicit(&c->libres, (uint_fast64_t)1 << hu, memory_order_release);
}

static void ov2_liberar(ov2_ctx *c) {
    for (int i = 0; i < c->ntr; i++) {
        free(c->tr[i].e);
        free(c->tr[i].filas);
        free(c->tr[i].par);
        free(c->tr[i].dif);
        free(c->tr[i].sub_ini);
        free(c->tr[i].otras);
    }
    free(c->tr);
}

typedef void (*ov2_fn)(void *ctx, int k);

static void ov2_repartir(ov2_fn fn, void *ctx, int m, int nt) {
    bp_p_repartir(fn, ctx, m, nt);
}

/* true: pintado (o nada que pintar). false: no aplica o falta memoria, y la superficie no se ha tocado. */
static bool ov2_rellenar(const bp_path *path, bp_mat ctm, bool even_odd,
                         float r, float g, float b, float a, bp_blend_mode bm,
                         const uint8_t *clip_mask, bp_surface *surf, int num_threads) {
    const int w = surf->w, h = surf->h;
    if (w <= 0 || h <= 0 || h > 65535 || w > (1 << 26)) return false;
    if (!ov2_caro(path, ctm, h)) return false;

    ov2_ctx c;
    memset(&c, 0, sizeof(c));
    c.path = path; c.ctm = ctm; c.w = w; c.h = h;
    c.even_odd = even_odd;
    c.r = r; c.g = g; c.b = b; c.a = a; c.bm = bm;
    c.clip = clip_mask; c.surf = surf;
    atomic_init(&c.fallo, 0);
    c.por_sub = !even_odd && a >= 1.0f && bm == BP_BM_NORMAL;
    /* trozos de subpaths con unos KRIPTA_OV2_TROZO puntos cada uno (no dependen de los hilos) */
    int cap = path->pt_len / KRIPTA_OV2_TROZO + 2;
    if (cap > path->sub_len) cap = path->sub_len;
    c.tr = (ov2_trozo *)OV2_CALLOC((size_t)cap, sizeof(ov2_trozo));
    if (!c.tr) return false;
    int s = 0;
    while (s < path->sub_len && c.ntr < cap) {
        int s1 = s, pts = 0;
        while (s1 < path->sub_len && (pts < KRIPTA_OV2_TROZO || s1 == s)) {
            pts += BP_SUB_COUNT(&path->subs[s1]);
            s1++;
        }
        if (c.ntr == cap - 1) s1 = path->sub_len;
        c.tr[c.ntr].s0 = s;
        c.tr[c.ntr].s1 = s1;
        c.ntr++;
        s = s1;
    }
    int nt = num_threads > 1 ? num_threads : 1;
    if (nt > 64) nt = 64;
    ov2_repartir(ov2_extraer, &c, c.ntr, nt);
    if (atomic_load(&c.fallo)) { ov2_liberar(&c); return false; }
    if (c.por_sub) {
        /* capas solo con más de un contorno y todos del mismo signo */
        long ncont = 0;
        for (int i = 0; i < c.ntr; i++) ncont += c.tr[i].ncont;
        if (ncont < 2) c.por_sub = false;
        int signo = 0;
        for (int i = 0; i < c.ntr && c.por_sub; i++) {
            int sg = c.tr[i].signo;
            if (sg == 0) continue;
            if (sg == 2 || (signo != 0 && sg != signo)) c.por_sub = false;
            else signo = sg;
        }
    }
    c.nfr = (h + KRIPTA_OV2_FILAS - 1) / KRIPTA_OV2_FILAS;
    /* Un hueco por hilo, todos reservados ANTES de pintar: cada franja toma uno libre y lo devuelve al acabar
     * (el contenido no depende de qué hueco sea: se limpia). Si no hay memoria para todos, menos hilos (hasta
     * uno); si ni para uno, se devuelve false con la superficie intacta y sigue la barrida de K0. */
    c.hueco = ((ov2_od(w + 2) + 2 * (size_t)KRIPTA_OV2_FILAS * (size_t)(w + 2) + (c.por_sub ? 2 * (size_t)KRIPTA_OV2_FILAS * (size_t)(w + 2) : 0)) + 1u) & ~(size_t)1u; /* par: cada hueco empieza alineado para las rampas (double) */
    int nh = nt < c.nfr ? nt : c.nfr;
    while (nh > 0 && !(c.buf = (float *)OV2_CALLOC((size_t)nh * c.hueco, sizeof(float)))) nh /= 2;
    double *cf = (double *)OV2_MALLOC((size_t)c.nfr * (sizeof(double) + sizeof(int)));
    if (!c.buf || !cf) { free(c.buf); free(cf); ov2_liberar(&c); return false; }
    atomic_init(&c.libres, nh == 64 ? ~(uint_fast64_t)0 : (((uint_fast64_t)1 << nh) - 1u));
    c.orden = (int *)(cf + c.nfr);
    {
        /* coste de cada franja: suma de aristas activas en sus filas; de más a menos */
        long act = 0;
        for (int k = 0; k < c.nfr; k++) { cf[k] = 0.0; c.orden[k] = k; }
        for (int y = 0; y < h; y++) {
            for (int i = 0; i < c.ntr; i++) act += c.tr[i].dif[y];
            cf[y / KRIPTA_OV2_FILAS] += (double)act;
        }
        for (int i = 1; i < c.nfr; i++) {   /* inserción: pocas franjas */
            int v = c.orden[i], j = i;
            while (j > 0 && cf[c.orden[j - 1]] < cf[v]) { c.orden[j] = c.orden[j - 1]; j--; }
            c.orden[j] = v;
        }
    }
    ov2_repartir(ov2_franja, &c, c.nfr, nh);
    free(c.buf);
    free(cf);
    ov2_liberar(&c);
    return true;
}

#endif /* BP_OV2_INC */
