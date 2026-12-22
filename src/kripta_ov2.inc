/* SPDX-License-Identifier: AGPL-3.0-only */
/* OV2 (Kripta Studios, 2026-12-19). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie), AGPL-3.0-only. Solo con KRIPTA_OV2 (src/kripta_profile.h);
 * bp_rast.c lo incluye justo antes de bp_rast_fill_path.
 *
 * Estado: apagado (OV2_CAPAS 0). ov2_rellenar devuelve siempre false y todos los paths los pinta K0; de este fichero
 * solo se usa ov2_caro, con la que la lista de dibujo y el lote de recortes dejan los paths caros a bp_rast_fill_path.
 * El motivo es la hipótesis de las capas (abajo, «Finos»): que los finos que caen en un píxel se solapan al azar.
 * Comparada con K0 por teselas de 16 px en seis dibujos de un tercio de millón de agujas que cruzan la página (el
 * caso para el que se hizo), la cobertura media se aparta más de 0,02 en el 42-50 % de las teselas y hasta 0,27-0,29
 * donde las agujas van casi paralelas; en una banda de finos que se solapan un poco y la cubren entera, 0,27. No hay,
 * pues, una tolerancia que separe los casos buenos de los malos. K0 se aparta como mucho 0,015 por tesela de sí mismo
 * con cuatro veces más subfilas (medido en dos de los seis dibujos). Lo que sigue describe el código tal como
 * funciona si se enciende.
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
 * ordenación, y el path pasa por aquí si cumple las condiciones de las capas (abajo); si no, lo pinta entero K0,
 * el camino general, cueste lo que cueste. No mira número de subpaths, grosor, vértices ni curvas.
 *
 * Exactitud. Cada contorno deja en las celdas su área con signo A; la cobertura de su capa en un píxel es min(|A|, 1),
 * exacta para un contorno que no se solapa consigo mismo dentro del píxel. Los tramos que el path recorre en los dos
 * sentidos se anulan. Las Bézier rectas ya llegan como una línea (bp_path_cubic las da por planas a la primera). Las
 * aristas se recortan de forma exacta a la superficie: lo que queda a la izquierda de x = 0 pasa a ser vertical en
 * x = 0 (deja la misma cobertura en las columnas visibles) y lo que queda a la derecha de x = w no deja nada.
 *
 * Determinismo. La superficie se reparte en franjas fijas de KRIPTA_OV2_FILAS filas (no dependen de los hilos).
 * Cada franja la pinta un solo hilo, que recorre las aristas en el orden del path: cada celda recibe las mismas
 * sumas en el mismo orden con cualquier número de hilos.
 *
 * Partición. Un subpath es un recorrido cerrado. Cuando vuelve a un vértice exactamente igual (en espacio de
 * usuario) a uno que sigue abierto en la pila del recorrido, el tramo entre los dos es un recorrido cerrado y se
 * separa como contorno. El número de vueltas es aditivo, así que la suma de los de los contornos es la del subpath
 * en todo punto: vale para cualquier path y las dos reglas. Un contorno de dos vértices (un tramo seguido de su
 * inverso) no encierra nada y se quita. Así, un mismo dibujo escrito como un subpath por pieza o como piezas unidas
 * por tramos de ida y vuelta da los mismos contornos. Idea de Teseo (github.com/aintoniodev/teseo, MIT), sin su
 * código.
 *
 * Capas (OV2_SUB): con regla no nula, alfa 1, modo normal, todos los contornos con área del mismo signo (salvo un área
 * despreciable, OV2_AREA_SUELTA) y alguno fino. Si no, K0.
 *  - Gruesos: un contorno que no cabe en una banda de 1 / BP_K0_SUBFILAS px (ov2_contorno) lo resuelve el
 *    muestreo de K0, así que lo pinta K0 (con todos los gruesos del path, antes que las capas).
 *  - Finos: el muestreo no los resuelve. Cada uno es una capa del mismo color, con la cobertura exacta de su área
 *    en cada píxel, y las capas se combinan como pintarlas una tras otra, 1 - prod(1 - c_i). Es una hipótesis: que
 *    los finos que caen en un píxel se solapan al azar. Para capas finas es el modelo 1 - exp(-suma de áreas) de
 *    ref_ovillo en medir/referencia.py de PDF Arena (github.com/devruso-php-caca/pdf-arena, MIT, (c) 2026 devruso
 *    y colaboradores), la respuesta que esa referencia da por buena en el ovillo, y ya venía en la base:
 *    try_fast_thin_fill («Fast Path 2», src/bp_rast.c de kret-pdf-engine v0.1.0, quitada de este motor) pintaba
 *    1 - expf(-suma de áreas) en los subpaths finos. Lo que añade OV2: los contornos salen de la partición, las
 *    piezas contiguas se unen y solo van como capas los finos.
 *  - Piezas contiguas: dos contornos que comparten un lado exactamente igual (en píxeles, también los
 *    horizontales) recorrido en sentidos opuestos están a los dos lados de él: son piezas de una misma región.
 *    Cada componente de piezas así unidas es una sola capa, con su área sumada (exacta en una teselación sin
 *    solapes); si alguna de sus piezas es gruesa, la componente entera es gruesa (ov2_union, ov2_grupos).
 * Límites: N copias del mismo contorno fino, o finos solapados de forma coherente, dan 1 - (1 - c)^N y no c (ni
 * min(Nc, 1)); finos contiguos que no se solapan (un abanico de agujas casi paralelas) dan 1 - prod(1 - c_i) y no
 * la suma de sus áreas, que es la cobertura exacta: más claro que el área exacta; las piezas que se tocan sin un lado común exacto (uniones en T, vértices desplazados) no se unen y
 * dejan costura; y el régimen cambia con el zoom alrededor de esa banda (un contorno fino ampliado pasa a grueso). */
#ifndef BP_OV2_INC
#define BP_OV2_INC

#include <stdatomic.h>

/* El modo de capas está apagado: su hipótesis (los contornos finos que caen en un píxel se solapan al azar) no se
 * comprueba, y donde no se cumple el dibujo sale mal: finos que se solapan de forma ordenada, sin lados comunes,
 * hasta cubrir una zona entera dan 1 - prod(1 - c_i) (0,73 con una suma de áreas de 1,25) donde la cobertura es 1.
 * Mientras no haya una comprobación, todos los paths los pinta K0, el camino general. */
#define OV2_CAPAS 0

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
    int *sub_ini;          /* arista inicial de cada contorno del trozo (ncont + 1) */
    uint32_t *otras;       /* por contorno de una sola pareja: (fila mínima << 16) | fila máxima de
                            * sus demás aristas; si no, todas las filas */
    int ncont;
    int n, cap;
    int *dif;              /* aristas que empiezan (+1) y acaban (-1) en cada fila: coste de cada franja */
    double area[2];        /* suma de las áreas (px^2) de sus contornos de área positiva y negativa */
    uint8_t *fino;         /* por contorno: cabe en una banda de 1 / BP_K0_SUBFILAS px (ov2_contorno) */
    int8_t *sg;            /* por contorno: signo de su área (0 si no encierra nada) */
    int *grupo;            /* por contorno (NULL: todos capa propia): OV2_PROPIA, OV2_K0 o su grupo */
    int g0;                /* número del primer contorno del trozo entre todos los del path */
    struct ov2_ld *lados;  /* los lados de sus contornos con área, por cubos (ov2_cubos) */
    int nlados, cap_lados;
    int *cubo;             /* lados del cubo b: lados[cubo[b] .. cubo[b + 1]) */
    bool sin_lados;        /* sin memoria para lados u hz: el path no se une */
    struct ov2_hz *hz;     /* lados horizontales de los contornos (no dejan aristas, pero unen piezas) */
    int nhz, cap_hz;
    bool fallo;
} ov2_trozo;

typedef struct ov2_ld { uint64_t z; int s, i; } ov2_ld;   /* dispersión del lado, contorno s; arista i, u hz -1 - i */
typedef struct ov2_hz { double y, x0, x1; int s; float dir; } ov2_hz;   /* x0 < x1; dir: +1 hacia x creciente */

/* Cubos de ov2_union: los lados se reparten por los OV2_CUBOS_BITS bits altos de su dispersión (no depende de los
 * hilos), así que dos lados iguales caen en el mismo cubo. */
#define OV2_CUBOS_BITS 8
#define OV2_CUBOS (1 << OV2_CUBOS_BITS)

/* Área total (px^2) de los contornos de signo contrario al de la mayoría que el modo de capas admite: los pinta como
 * capas de su cobertura, y quitarlos o ponerlos cambia cada píxel en menos de su área (en la regla no nula y en las
 * capas), así que con 1/1024 el error no llega a medio nivel de 8 bits (1/510). Son los contornos degenerados, como
 * un triángulo de vértices alineados en el PDF: su área es 0, o casi 0 tras redondear, y en coma flotante sale con
 * un signo cualquiera, que dependería de la escala. */
#define OV2_AREA_SUELTA (1.0 / 1024.0)

enum { OV2_PROPIA = -1, OV2_K0 = -2 };   /* contorno que es una capa él solo; contorno que pinta K0 */
typedef struct ov2_ref { int t, s; } ov2_ref;   /* contorno s del trozo t */

typedef struct ov2_ctx {
    const bp_path *path;
    bp_mat ctm;
    int w, h;
    ov2_trozo *tr;
    int ntr;
    float r, g, b, a;
    bp_blend_mode bm;
    const uint8_t *clip;
    bp_surface *surf;
    int nfr;
    float *buf;            /* huecos (uno por hilo): acumulador, rampas y P; reservados antes de pintar */
    size_t hueco;          /* floats por hueco */
    atomic_uint_fast64_t libres;   /* bit i: el hueco i está libre */
    bool usado[64];        /* el hueco i ya lo usó otra franja (su dueño en cada momento es uno solo) */
    int *orden;            /* franjas de más a menos coste (el orden no cambia el resultado, solo el reparto) */
    atomic_int fallo;
    int *pares[OV2_CUBOS]; /* contornos que se unen, de dos en dos, por cubo (ov2_cubo) */
    int npares[OV2_CUBOS];
    atomic_int sin_unir;   /* algún cubo se quedó sin memoria */
    int ngr;               /* grupos: varias piezas que son una sola capa (ov2_grupos) */
    int *gr_ini;           /* miembros del grupo g: gr_m[gr_ini[g] .. gr_ini[g + 1]) */
    ov2_ref *gr_m;
    int *gr_cab;           /* número del primer miembro de cada grupo en el orden del path: ahí se pinta */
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
     * recorrido en un sentido o en el otro da los mismos trozos, ver ov2_union) y dejados en el sentido del recorrido */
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

/* Lados para ov2_union: cada uno con una dispersión exacta de sus extremos en píxeles (-0 y +0 iguales). */
static inline double ov2_cero(double v) { return v == 0.0 ? 0.0 : v; }   /* -0 y +0 son la misma coordenada */

static inline uint64_t ov2_clave(const ov2_arista *e) {
    const double v[4] = {ov2_cero(e->xt), ov2_cero(e->yt), ov2_cero(e->xb), ov2_cero(e->yb)};
    uint64_t u[4];
    memcpy(u, v, sizeof u);
    uint64_t z = (u[0] * 0x9E3779B97F4A7C15ull) ^ (u[1] * 0xC2B2AE3D27D4EB4Full) ^ (u[2] * 0x165667B19E3779F9ull) ^
                 (u[3] * 0xD6E8FEB86659FD93ull);
    z ^= z >> 29;
    z *= 0xBF58476D1CE4E5B9ull;
    return z ^ (z >> 32);
}

/* Los lados en x = 0 que deja el recorte de lo que queda a la izquierda no son lados del dibujo: no se unen por
 * ellos (cualquier pieza que salga por la izquierda los tendría en común con otra). */
static inline bool ov2_de_corte(const ov2_arista *e) { return e->xt == 0.0 && e->xb == 0.0; }

/* Lado i de un trozo como arista: la arista i, o el lado horizontal -1 - i (yt = yb). */
static inline ov2_arista ov2_lado_de(const ov2_trozo *t, int i) {
    if (i >= 0) return t->e[i];
    const ov2_hz *z = &t->hz[-1 - i];
    return (ov2_arista){z->x0, z->y, z->y, 0.0, z->x1, z->dir, 0.0f};
}

/* Un lado horizontal del contorno en curso, de ax a bx en la fila y, si se ve (dentro de la superficie): no deja
 * área, pero dos piezas pueden compartirlo. Sin memoria, el path queda sin unir (sin_lados). */
static void ov2_horizontal(const ov2_ctx *c, ov2_trozo *t, double ax, double bx, double y) {
    const double x0 = ax < bx ? ax : bx, x1 = ax < bx ? bx : ax;
    if (t->sin_lados || !(y >= 0.0 && y <= (double)c->h && x1 > 0.0 && x0 < (double)c->w) || !isfinite(x1 - x0)) return;
    if (t->nhz == t->cap_hz) {
        const int nc = t->cap_hz ? 2 * t->cap_hz : 64;
        ov2_hz *n = (ov2_hz *)OV2_REALLOC(t->hz, (size_t)nc * sizeof(ov2_hz));
        if (!n) { t->sin_lados = true; return; }
        t->hz = n;
        t->cap_hz = nc;
    }
    t->hz[t->nhz++] = (ov2_hz){y, x0, x1, t->ncont - 1, bx > ax ? 1.0f : -1.0f};
}

/* El lado i (ov2_lado_de) del contorno s, para ov2_union; no los de corte. */
static void ov2_lado(ov2_trozo *t, int s, int i) {
    const ov2_arista e = ov2_lado_de(t, i);
    if (t->sin_lados || ov2_de_corte(&e)) return;
    if (t->nlados == t->cap_lados) {
        const int nc = t->cap_lados ? t->cap_lados + (t->cap_lados >> 1) : 4096;
        ov2_ld *n = (ov2_ld *)OV2_REALLOC(t->lados, (size_t)nc * sizeof(ov2_ld));
        if (!n) { t->sin_lados = true; return; }
        t->lados = n;
        t->cap_lados = nc;
    }
    t->lados[t->nlados++] = (ov2_ld){ov2_clave(&e), s, i};
}

/* El contorno cerrado p[idx[0]], ..., p[idx[m - 1]] (idx == NULL: p[0], ..., p[m - 1]) como aristas. El orden de las
 * aristas decide las parejas y cuál va primero en cada una, y con él el redondeo, así que se recorre siempre igual:
 * desde su vértice menor (y, luego x) hacia el menor de sus dos vecinos. Si ese no es el sentido del path, cada
 * arista cambia de signo (dir = -dir, exacto) y el área también: un contorno da los mismos píxeles empiece el path
 * por el vértice que empiece y lo recorra en el sentido que lo recorra.
 *
 * Con capas se anota además el signo de su área y si es fino: si cabe en una banda de 1 / BP_K0_SUBFILAS px de
 * ancho (el paso entre las subfilas de K0) alrededor de la recta que va del vértice de partida al más lejano de él
 * (a igual distancia, el menor). Es el ancho en una dirección, así que nunca es menor que el ancho mínimo del
 * contorno. Con coordenadas no finitas no es fino. */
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
    double gx = fx, gy = fy;
    if (t->fino) {
        const bp_pt *gq = q;
        double l2 = 0.0;
        for (int i = 0; i < m; i++) {
            const bp_pt *u = &p[idx ? idx[i] : i];
            const double ux = M.a * u->x + M.c * u->y + M.e, uy = M.b * u->x + M.d * u->y + M.f;
            const double d2 = (ux - fx) * (ux - fx) + (uy - fy) * (uy - fy);
            if (d2 > l2 || (d2 == l2 && ov2_menor(u, gq))) { l2 = d2; gq = u; gx = ux; gy = uy; }
        }
    }
    double ax = fx, ay = fy, area2 = 0.0, cmin = 0.0, cmax = 0.0;
    bool finito = true;
    const int h_ini = t->nhz;
    for (int i = 1, j = r; i <= m; i++) {
        double bx, by;
        if (i == m) { bx = fx; by = fy; }
        else {
            j = j + paso < m ? j + paso : j + paso - m;
            q = &p[idx ? idx[j] : j];
            bx = M.a * q->x + M.c * q->y + M.e;
            by = M.b * q->x + M.d * q->y + M.f;
        }
        area2 += (ax - fx) * (by - fy) - (bx - fx) * (ay - fy);
        const double cr = (gx - fx) * (by - fy) - (gy - fy) * (bx - fx);
        finito = finito && isfinite(cr);
        cmin = cr < cmin ? cr : cmin;
        cmax = cr > cmax ? cr : cmax;
        if (!ov2_segmento(t, ax, ay, bx, by, c->w, c->h)) return false;
        if (ay == by && ax != bx) ov2_horizontal(c, t, ax, bx, ay);
        ax = bx;
        ay = by;
    }
    if (paso != 1) {
        for (int i = e_ini; i < t->n; i++) t->e[i].dir = -t->e[i].dir;
        for (int i = h_ini; i < t->nhz; i++) t->hz[i].dir = -t->hz[i].dir;
        area2 = -area2;
    }
    if (t->fino) {
        const double l2 = (gx - fx) * (gx - fx) + (gy - fy) * (gy - fy), banda = (cmax - cmin) * BP_K0_SUBFILAS;
        t->fino[t->ncont - 1] = finito && isfinite(l2) && banda * banda <= l2;
        t->sg[t->ncont - 1] = (int8_t)(area2 > 0.0 ? 1 : (area2 < 0.0 ? -1 : 0));
    }
    if (area2 > 0.0 || area2 < 0.0) {
        for (int i = e_ini; i < t->n; i++) ov2_lado(t, t->ncont - 1, i);
        for (int i = h_ini; i < t->nhz; i++) ov2_lado(t, t->ncont - 1, -1 - i);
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
    if (area2 > 0.0 || area2 < 0.0) t->area[area2 < 0.0] += 0.5 * fabs(area2);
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

/* Los lados del trozo, ordenados por cubo (recuento), sin cambiar su orden dentro de cada cubo. */
static void ov2_cubos(ov2_trozo *t) {
    if (t->sin_lados) return;
    t->cubo = (int *)OV2_CALLOC(OV2_CUBOS + 1, sizeof(int));
    ov2_ld *o = (ov2_ld *)OV2_MALLOC((size_t)(t->nlados > 0 ? t->nlados : 1) * sizeof(ov2_ld));
    if (!t->cubo || !o) {
        free(o);
        t->sin_lados = true;
        return;
    }
    for (int i = 0; i < t->nlados; i++) t->cubo[(t->lados[i].z >> (64 - OV2_CUBOS_BITS)) + 1]++;
    for (int b = 0; b < OV2_CUBOS; b++) t->cubo[b + 1] += t->cubo[b];
    for (int i = 0; i < t->nlados; i++) o[t->cubo[t->lados[i].z >> (64 - OV2_CUBOS_BITS)]++] = t->lados[i];
    for (int b = OV2_CUBOS; b > 0; b--) t->cubo[b] = t->cubo[b - 1];
    t->cubo[0] = 0;
    free(t->lados);
    t->lados = o;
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
    {
        /* cada contorno de la partición gasta al menos 3 lados del subpath; sin partición, uno por subpath */
        const size_t nsub = (size_t)(t->s1 - t->s0), ncm = (size_t)pts / 3u + nsub + 1u;
        int nt = 16;
        while (nt < 2L * max_cnt && nt < OV2_TABLA_MAX) nt <<= 1;
        t->sub_ini = (int *)OV2_MALLOC(ncm * sizeof(int));
        t->otras = (uint32_t *)OV2_MALLOC(ncm * sizeof(uint32_t));
        t->fino = (uint8_t *)OV2_MALLOC(ncm * (sizeof(uint8_t) + sizeof(int8_t)));
        P.pila = (int *)OV2_MALLOC(((size_t)max_cnt + 1u) * sizeof(int));
        P.tabla = (ov2_abierto *)OV2_MALLOC((size_t)nt * sizeof(ov2_abierto));
        P.cap_tabla = nt;
        if (!t->sub_ini || !t->otras || !t->fino || !P.pila || !P.tabla) {
            /* sin memoria para partir: cada subpath es un contorno */
            free(t->sub_ini);
            free(t->otras);
            free(t->fino);
            free(P.pila);
            free(P.tabla);
            P.pila = NULL;
            P.tabla = NULL;
            t->sub_ini = (int *)OV2_MALLOC((nsub + 1u) * sizeof(int));
            t->otras = (uint32_t *)OV2_MALLOC((nsub + 1u) * sizeof(uint32_t));
            t->fino = (uint8_t *)OV2_MALLOC((nsub + 1u) * (sizeof(uint8_t) + sizeof(int8_t)));
            if (!t->sub_ini || !t->otras || !t->fino) goto fallo;
            t->sg = (int8_t *)(t->fino + nsub + 1u);
        } else {
            t->sg = (int8_t *)(t->fino + ncm);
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
    ov2_cubos(t);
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

/* Hueco de una franja: acumulador (float, KRIPTA_OV2_FILAS x st), rampas (double, mismo tamaño, alineadas) y
 * P (double, KRIPTA_OV2_FILAS x st; las dos columnas de más no se pintan). Las rampas van en double:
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

/* Capa de cobertura min(|s|, 1) en la celda x de la fila pr de P (sin ramas: con s = 0 multiplica por 1). */
static inline void ov2_capa(double *restrict pr, int x, float s) {
    pr[x] *= 1.0 - (double)fminf(fabsf(s), 1.0f);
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

#if defined(__x86_64__) && defined(__GNUC__)
/* x86-64. GCC llama a libm por cada fminf y fmaxf (sin -ffinite-math-only) y con esas llamadas no vectoriza nada de lo
 * de abajo; además, con -ffast-math reasocia y funde de otra manera que clang, y salían píxeles distintos de los de
 * arm64. Aquí van las cuentas de clang, en su orden y con sus dos sumas fundidas (OV2_ORDEN impide que GCC las cambie;
 * clang llega a ellas solo): el dibujo es el de arm64 con cualquier -march. Las variantes _v3, para CPU con AVX2 y
 * FMA, se eligen al ejecutar. */
#include <immintrin.h>
#if defined(__clang__)
#define OV2_ORDEN
#else
#define OV2_ORDEN __attribute__((optimize("no-associative-math", "fp-contract=off")))
#endif
#define OV2_ORDEN_V3 OV2_ORDEN __attribute__((target("avx2,fma")))

/* a * b + c con un solo redondeo a float: el producto de dos float es exacto en double. */
static inline OV2_ORDEN float ov2_masf(float a, float b, float c) { return (float)((double)a * (double)b + (double)c); }

static inline OV2_ORDEN float ov2_dif(float d, float oa, float fa, float ka, float ia, float ob, float fb, float kb,
                                      float ib) {
    const float pa = d - (oa + fa), qa = pa + 1.0f, ta = qa - ka, pb = d - (ob + fb), qb = pb + 1.0f, tb = qb - kb;
    float a0 = pa > 0.0f ? pa : 0.0f, a1 = qa > 0.0f ? qa : 0.0f, am = ta > 0.0f ? ta : 0.0f;
    float b0 = pb > 0.0f ? pb : 0.0f, b1 = qb > 0.0f ? qb : 0.0f, bm = tb > 0.0f ? tb : 0.0f;
    a0 = a0 < ka ? a0 : ka; a1 = a1 < ka ? a1 : ka; am = am < 1.0f ? am : 1.0f;
    b0 = b0 < kb ? b0 : kb; b1 = b1 < kb ? b1 : kb; bm = bm < 1.0f ? bm : 1.0f;
    return fabsf(ov2_masf(-(b1 + b0) * ib, b1 - b0, ov2_masf((a1 + a0) * ia, a1 - a0, am) - bm));
}

/* ov2_dif en ocho columnas; oa y ob ya llevan sumada la parte fraccionaria. */
OV2_ORDEN_V3 static inline __m256 ov2_dif_v3(__m256 d, __m256 oa, __m256 ka, __m256 ia, __m256 ob, __m256 kb,
                                              __m256 ib) {
    const __m256 cero = _mm256_setzero_ps(), uno = _mm256_set1_ps(1.0f), signo = _mm256_set1_ps(-0.0f);
    __m256 pa = _mm256_sub_ps(d, oa), qa = _mm256_add_ps(pa, uno), pb = _mm256_sub_ps(d, ob), qb = _mm256_add_ps(pb, uno);
    __m256 a0 = _mm256_min_ps(_mm256_max_ps(pa, cero), ka), a1 = _mm256_min_ps(_mm256_max_ps(qa, cero), ka);
    __m256 b0 = _mm256_min_ps(_mm256_max_ps(pb, cero), kb), b1 = _mm256_min_ps(_mm256_max_ps(qb, cero), kb);
    __m256 am = _mm256_min_ps(_mm256_max_ps(_mm256_sub_ps(qa, ka), cero), uno);
    __m256 bm = _mm256_min_ps(_mm256_max_ps(_mm256_sub_ps(qb, kb), cero), uno);
    __m256 v = _mm256_fmadd_ps(_mm256_mul_ps(_mm256_add_ps(a1, a0), ia), _mm256_sub_ps(a1, a0), am);
    v = _mm256_fnmadd_ps(_mm256_mul_ps(_mm256_add_ps(b1, b0), ib), _mm256_sub_ps(b1, b0), _mm256_sub_ps(v, bm));
    return _mm256_andnot_ps(signo, v);
}

/* ov2_tendidas por filas: ocho columnas por instrucción. */
OV2_ORDEN_V3 static void ov2_tendidas_v3(double *restrict P, int st, int fr, int n, double xa, double dxa, double xb,
                                         double dxb) {
    const double ka = fabs(dxa), kb = fabs(dxb);
    const __m256 vka = _mm256_set1_ps((float)ka), vkb = _mm256_set1_ps((float)kb), uno = _mm256_set1_ps(1.0f);
    const __m256 via = _mm256_set1_ps((float)(0.5 / ka)), vib = _mm256_set1_ps((float)(0.5 / kb));
    const __m256 ocho = _mm256_set1_ps(8.0f), d0 = _mm256_setr_ps(0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f);
    const __m256d cero = _mm256_setzero_pd(), vka2 = _mm256_set1_pd(ka), vkb2 = _mm256_set1_pd(kb);
    const __m256d vdxa = _mm256_set1_pd(dxa), vdxb = _mm256_set1_pd(dxb);
    const __m256d la0 = _mm256_set1_pd(xa + (dxa < 0.0 ? dxa : 0.0)), lb0 = _mm256_set1_pd(xb + (dxb < 0.0 ? dxb : 0.0));
    double *restrict pf = P + (size_t)fr * (size_t)st;
    for (int k0 = 0; k0 < n; k0 += 4) {
        const __m256d k = _mm256_cvtepi32_pd(_mm_add_epi32(_mm_set1_epi32(k0), _mm_setr_epi32(0, 1, 2, 3)));
        const __m256d la = _mm256_max_pd(_mm256_fmadd_pd(k, vdxa, la0), cero);
        const __m256d lb = _mm256_max_pd(_mm256_fmadd_pd(k, vdxb, lb0), cero);
        const __m256d r = _mm256_max_pd(_mm256_add_pd(la, vka2), _mm256_add_pd(lb, vkb2));
        const __m256d ea = _mm256_floor_pd(la), eb = _mm256_floor_pd(lb), c = _mm256_min_pd(ea, eb);
        int c0[4], c1[4];
        float oa[4], ob[4];
        _mm_storeu_si128((__m128i *)c0, _mm256_cvttpd_epi32(c));
        _mm_storeu_si128((__m128i *)c1, _mm256_cvttpd_epi32(_mm256_ceil_pd(r)));
        _mm_storeu_ps(oa, _mm_add_ps(_mm256_cvtpd_ps(_mm256_sub_pd(ea, c)), _mm256_cvtpd_ps(_mm256_sub_pd(la, ea))));
        _mm_storeu_ps(ob, _mm_add_ps(_mm256_cvtpd_ps(_mm256_sub_pd(eb, c)), _mm256_cvtpd_ps(_mm256_sub_pd(lb, eb))));
        for (int i = 0; i < 4 && k0 + i < n; i++, pf += st) {
            const __m256 voa = _mm256_set1_ps(oa[i]), vob = _mm256_set1_ps(ob[i]);
            const int fin = c1[i] < st ? c1[i] : st;
            __m256 d = d0;
            for (int x = c0[i]; x < fin; x += 8, d = _mm256_add_ps(d, ocho)) {
                __m256 m = _mm256_sub_ps(uno, _mm256_min_ps(ov2_dif_v3(d, voa, vka, via, vob, vkb, vib), uno));
                if (x + 8 <= st) {
                    /* a la derecha de las dos aristas m = 1: no cambia nada */
                    _mm256_storeu_pd(pf + x, _mm256_mul_pd(_mm256_loadu_pd(pf + x),
                                                           _mm256_cvtps_pd(_mm256_castps256_ps128(m))));
                    _mm256_storeu_pd(pf + x + 4, _mm256_mul_pd(_mm256_loadu_pd(pf + x + 4),
                                                               _mm256_cvtps_pd(_mm256_extractf128_ps(m, 1))));
                } else {
                    float v[8];
                    _mm256_storeu_ps(v, m);
                    for (int j = 0; x + j < fin; j++) pf[x + j] *= (double)v[j];
                }
            }
        }
    }
}

/* ov2_emp_capas de cuatro en cuatro filas. */
OV2_ORDEN_V3 static void ov2_emp_capas_v3(double *restrict m, long *restrict col, int n, double xa, double dxa, double xb,
                                          double dxb, double sa, double sb) {
    const __m256d cero = _mm256_setzero_pd(), uno = _mm256_set1_pd(1.0), signo = _mm256_set1_pd(-0.0);
    const __m256d ka1 = _mm256_set1_pd(fabs(dxa) - 1.0), kb1 = _mm256_set1_pd(fabs(dxb) - 1.0);
    const __m256d ha = _mm256_set1_pd(0.5 * sa), hb = _mm256_set1_pd(0.5 * sb);
    const __m256d vdxa = _mm256_set1_pd(dxa), vdxb = _mm256_set1_pd(dxb), dw = _mm256_set1_pd(dxb - dxa);
    const __m256d la0 = _mm256_set1_pd(xa + (dxa < 0.0 ? dxa : 0.0)), lb0 = _mm256_set1_pd(xb + (dxb < 0.0 ? dxb : 0.0));
    const __m256d w0 = _mm256_set1_pd((xb - xa) + 0.5 * (dxb - dxa));
    for (int k0 = 0; k0 < n; k0 += 4) {
        const __m256d k = _mm256_cvtepi32_pd(_mm_add_epi32(_mm_set1_epi32(k0), _mm_setr_epi32(0, 1, 2, 3)));
        const __m256d la = _mm256_fmadd_pd(k, vdxa, la0), lb = _mm256_fmadd_pd(k, vdxb, lb0);
        const __m256d fa = _mm256_floor_pd(la), fb = _mm256_floor_pd(lb);
        const __m256d ea = _mm256_max_pd(_mm256_sub_pd(_mm256_add_pd(la, ka1), fa), cero);
        const __m256d eb = _mm256_max_pd(_mm256_sub_pd(_mm256_add_pd(lb, kb1), fa), cero);
        const __m256d r1 = _mm256_fmsub_pd(_mm256_mul_pd(ea, ea), ha, _mm256_mul_pd(_mm256_mul_pd(eb, eb), hb));
        const __m256d c0 = _mm256_andnot_pd(signo, _mm256_add_pd(_mm256_fmadd_pd(k, dw, w0), r1));
        const __m256d m0 = _mm256_sub_pd(uno, _mm256_min_pd(c0, uno));
        const __m256d m1 = _mm256_sub_pd(uno, _mm256_min_pd(_mm256_andnot_pd(signo, r1), uno));
        const __m256d v = _mm256_and_pd(_mm256_cmp_pd(fa, fb, _CMP_EQ_OQ), _mm256_cmp_pd(fa, cero, _CMP_GE_OQ));
        const __m256d a = _mm256_unpacklo_pd(m0, m1), b = _mm256_unpackhi_pd(m0, m1);
        _mm256_storeu_pd(m + 2 * k0, _mm256_permute2f128_pd(a, b, 0x20));
        _mm256_storeu_pd(m + 2 * k0 + 4, _mm256_permute2f128_pd(a, b, 0x31));
        const __m128i c = _mm256_cvttpd_epi32(_mm256_blendv_pd(_mm256_set1_pd(-1.0), fa, v));
        _mm256_storeu_si256((__m256i *)(col + k0), _mm256_cvtepi32_epi64(c));
    }
}
_Static_assert(KRIPTA_OV2_FILAS % 4 == 0, "ov2_emp_capas_v3 escribe filas de cuatro en cuatro");
#define OV2_FN(f) (bp_x86_v3() ? f##_v3 : f)
#else
#define OV2_FN(f) f
#define OV2_ORDEN
static inline float ov2_dif(float d, float oa, float fa, float ka, float ia, float ob, float fb, float kb, float ib) {
    return fabsf(ov2_r((d - oa) - fa, ka, ia) - ov2_r((d - ob) - fb, kb, ib));
}
#endif

/* Las celdas se calculan en float, cuatro filas por instrucción: p = (j - o) - f, con o la columna de la celda donde
 * empieza la arista respecto a c0 y f su parte fraccionaria, y j - o un entero exacto (anchos de menos de 2^24 px).
 * Donde R cambia, |p| <= k + 1, así que el error de p es de 2^-24 (k + 1) como mucho, y el de la capa, de unos
 * 2^-23 (k + 2) + 4e-7 (el de las operaciones con términos en [0, 1]); P sigue en double. */
static OV2_ORDEN void ov2_tendidas(double *restrict P, int st, int fr, int n, double xa, double dxa, double xb, double dxb) {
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
                float v = ov2_dif(d, oa[k], fa[k], fka, ia, ob[k], fb[k], fkb, ib);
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

/* Las capas de n filas de ov2_empinadas (dos por fila, en m) y su columna il en col (-1 si las dos aristas empiezan en
 * columnas distintas). */
static inline void ov2_emp_capas(double *restrict m, long *restrict col, int n, double xa, double dxa, double xb,
                                 double dxb, double sa, double sb) {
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
}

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
    OV2_FN(ov2_emp_capas)(m, col, n, xa, dxa, xb, dxb, sa, sb);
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
 * por el acumulador. Devuelve OV2_ACC si ha dejado algo en acc y OV2_RAMPA si en las rampas. Fuera de línea: con
 * una sola llamada, el compilador la mete en ov2_dejar y el bucle de los contornos va un 7 % más lento. */
__attribute__((noinline))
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
                OV2_FN(ov2_tendidas)(P, st, ry - ys0, n, xa0, dxa, xb0, dxb);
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

/* Lo que deja en las filas [ys0, ys1) el contorno s del trozo t: OV2_ACC si algo en acc, OV2_RAMPA si en las rampas
 * (lo demás, como capa directa en P). */
static int ov2_dejar(const ov2_trozo *t, int s, float *restrict acc, int st, int ys0, int ys1, int *restrict cmin,
                     int *restrict cmax, double *restrict P) {
    const uint32_t lo = (uint32_t)ys0, hi = (uint32_t)(ys1 - 1);
    const uint32_t *fil = t->filas;
    const int8_t *par = t->par;
    int hecho = 0;
    for (int i = t->sub_ini[s], i1 = t->sub_ini[s + 1]; i < i1; i++) {
        uint32_t f = fil[i];
        if ((f >> 16) > hi || (f & 0xFFFFu) < lo || par[i] < 0) continue;
        if (par[i] > 0) hecho |= ov2_pareja(acc, st, &t->e[i], &t->e[i + par[i]], ys0, ys1, cmin, cmax, P, t->otras[s]);
        else if (ov2_depositar(acc, st, &t->e[i], ys0, ys1, cmin, cmax)) hecho |= OV2_ACC;
    }
    return hecho;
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
    int cmin[KRIPTA_OV2_FILAS], cmax[KRIPTA_OV2_FILAS];
    if (c->usado[hu]) memset(acc, 0, c->hueco * sizeof(float));
    c->usado[hu] = true;
    /* P: lo que dejan sin cubrir las capas hechas, prod(1 - c_i) */
    double *P = (double *)(acc + ov2_od(st) + 2 * (size_t)KRIPTA_OV2_FILAS * (size_t)st);
    for (size_t i = 0; i < (size_t)nf * (size_t)st; i++) P[i] = 1.0;
    for (int i = 0; i < nf; i++) { cmin[i] = st; cmax[i] = -1; }
    for (int ti = 0; ti < c->ntr; ti++) {
        const ov2_trozo *t = &c->tr[ti];
        for (int s = 0; s < t->ncont; s++) {
            const int g = t->grupo ? t->grupo[s] : OV2_PROPIA;
            int hecho = 0;
            if (g == OV2_PROPIA) {
                hecho = ov2_dejar(t, s, acc, st, ys0, ys1, cmin, cmax, P);
            } else if (g >= 0 && t->g0 + s == c->gr_cab[g]) {
                /* las piezas del grupo, una sola capa: se pinta en el sitio de su primera pieza */
                for (int j = c->gr_ini[g]; j < c->gr_ini[g + 1]; j++)
                    hecho |= ov2_dejar(&c->tr[c->gr_m[j].t], c->gr_m[j].s, acc, st, ys0, ys1, cmin, cmax, P);
            }
            if (!(hecho & OV2_ACC)) continue;
            const bool rampa = (hecho & OV2_RAMPA) != 0;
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
        }
    }
    for (int fr = 0; fr < nf; fr++) {
        const size_t base = (size_t)(ys0 + fr) * (size_t)w;
        const double *pr = P + (size_t)fr * (size_t)st;
        for (int x = 0; x < w; x++) {
            if (pr[x] < 1.0) ov2_pixel(c, base + (size_t)x, (float)(1.0 - pr[x]));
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
        free(c->tr[i].fino);
        free(c->tr[i].grupo);
        free(c->tr[i].lados);
        free(c->tr[i].cubo);
        free(c->tr[i].hz);
    }
    free(c->tr);
    free(c->gr_ini);
    free(c->gr_m);
    free(c->gr_cab);
}

typedef void (*ov2_fn)(void *ctx, int k);

static void ov2_repartir(ov2_fn fn, void *ctx, int m, int nt) {
    bp_p_repartir(fn, ctx, m, nt);
}

static inline bool ov2_mismo_lado(const ov2_arista *a, const ov2_arista *b) {
    return a->xt == b->xt && a->yt == b->yt && a->xb == b->xb && a->yb == b->yb;
}

/* Cubo b: los lados de todos los trozos que caen en él, en una tabla exacta (dispersión y extremos), y por cada
 * lado que esté recorrido en los dos sentidos, las parejas (primer contorno, cada uno de los demás) en
 * c->pares[b]. Cada cubo lo hace un solo hilo, recorriendo los trozos en orden: el resultado no depende de los
 * hilos. Sin memoria, sin_unir. */
typedef struct ov2_en { int t, j, sig; } ov2_en;   /* lado j del trozo t; sig: el siguiente con el mismo lado */

static void ov2_cubo(void *vctx, int b) {
    ov2_ctx *c = (ov2_ctx *)vctx;
    long n = 0;
    for (int ti = 0; ti < c->ntr; ti++) n += c->tr[ti].cubo[b + 1] - c->tr[ti].cubo[b];
    if (n < 2) return;
    long nt = 16;
    while (nt < 2 * n) nt <<= 1;
    const uint64_t mask = (uint64_t)nt - 1u;
    ov2_en *L = (ov2_en *)OV2_MALLOC((size_t)n * sizeof(ov2_en));
    int *T = (int *)OV2_MALLOC((size_t)nt * sizeof(int));
    int np = 0, cap = 0;
    if (!L || !T) goto sin_memoria;
    memset(T, 0xFF, (size_t)nt * sizeof(int));
    int k = 0;
    for (int ti = 0; ti < c->ntr; ti++) {
        const ov2_trozo *t = &c->tr[ti];
        for (int j = t->cubo[b]; j < t->cubo[b + 1]; j++, k++) {
            const ov2_ld *d = &t->lados[j];
            L[k] = (ov2_en){ti, j, -1};
            for (uint64_t h = d->z & mask;; h = (h + 1u) & mask) {
                if (T[h] < 0) { T[h] = k; break; }
                const ov2_en *o = &L[T[h]];
                const ov2_ld *od = &c->tr[o->t].lados[o->j];
                if (od->z != d->z) continue;
                const ov2_arista e = ov2_lado_de(t, d->i), oe = ov2_lado_de(&c->tr[o->t], od->i);
                if (ov2_mismo_lado(&oe, &e)) { L[k].sig = o->sig; L[T[h]].sig = k; break; }
            }
        }
    }
    for (long h = 0; h < nt; h++) {
        if (T[h] < 0 || L[T[h]].sig < 0) continue;
        bool mas = false, menos = false;
        for (int q = T[h]; q >= 0; q = L[q].sig) {
            const ov2_trozo *t = &c->tr[L[q].t];
            const float d = ov2_lado_de(t, t->lados[L[q].j].i).dir;
            mas |= d > 0.0f;
            menos |= d < 0.0f;
        }
        if (!(mas && menos)) continue;
        const ov2_trozo *t0 = &c->tr[L[T[h]].t];
        const int g = t0->g0 + t0->lados[L[T[h]].j].s;
        for (int q = L[T[h]].sig; q >= 0; q = L[q].sig) {
            if (np + 2 > cap) {
                cap = cap ? 2 * cap : 256;
                int *nb = (int *)OV2_REALLOC(c->pares[b], (size_t)cap * sizeof(int));
                if (!nb) goto sin_memoria;
                c->pares[b] = nb;
            }
            const ov2_trozo *t = &c->tr[L[q].t];
            c->pares[b][np++] = g;
            c->pares[b][np++] = t->g0 + t->lados[L[q].j].s;
        }
    }
    c->npares[b] = np;
    free(L);
    free(T);
    return;
sin_memoria:
    free(L);
    free(T);
    atomic_store(&c->sin_unir, 1);
}

static int ov2_raiz(int *padre, int x) {
    while (padre[x] != x) {
        padre[x] = padre[padre[x]];
        x = padre[x];
    }
    return x;
}

/* Piezas contiguas: dos contornos con área (todos del mismo signo) que tienen un lado exactamente igual recorrido en
 * sentidos opuestos están a los dos lados de él, así que son piezas de una misma región. Lados por cubos (ov2_cubo)
 * y unión-búsqueda por número de contorno (la raíz es el menor, así que las componentes no dependen del orden de
 * las uniones). Devuelve padre (nc contornos) o NULL si no hay nada que unir o falta memoria. */
static int *ov2_union(ov2_ctx *c, int nc, int nt) {
    for (int ti = 0; ti < c->ntr; ti++)
        if (c->tr[ti].sin_lados) return NULL;
    atomic_init(&c->sin_unir, 0);
    ov2_repartir(ov2_cubo, c, OV2_CUBOS, nt);
    int *padre = NULL;
    if (!atomic_load(&c->sin_unir)) {
        for (int b = 0; b < OV2_CUBOS; b++) {
            for (int q = 0; q < c->npares[b]; q += 2) {
                if (!padre) {
                    if (!(padre = (int *)OV2_MALLOC((size_t)nc * sizeof(int)))) break;
                    for (int i = 0; i < nc; i++) padre[i] = i;
                }
                const int r0 = ov2_raiz(padre, c->pares[b][q]), r = ov2_raiz(padre, c->pares[b][q + 1]);
                if (r < r0) padre[r0] = r;
                else if (r > r0) padre[r] = r0;
            }
        }
    }
    for (int b = 0; b < OV2_CUBOS; b++) {
        free(c->pares[b]);
        c->pares[b] = NULL;
    }
    return padre;
}

/* Orden canónico de las piezas de un grupo: por su lado menor (y, x de arriba; y, x de abajo; sentido) y, a igualdad,
 * por número de contorno. Así el redondeo de la suma no depende del orden en que el path escribe las piezas. */
typedef struct ov2_llave { double yt, xt, yb, xb, dir; int gid; ov2_ref r; } ov2_llave;

static int ov2_cmp_llave(const void *pa, const void *pb) {
    const ov2_llave *a = (const ov2_llave *)pa, *b = (const ov2_llave *)pb;
    const double va[5] = {a->yt, a->xt, a->yb, a->xb, a->dir}, vb[5] = {b->yt, b->xt, b->yb, b->xb, b->dir};
    for (int k = 0; k < 5; k++)
        if (va[k] != vb[k]) return va[k] < vb[k] ? -1 : 1;
    return (a->gid > b->gid) - (a->gid < b->gid);
}

static ov2_llave ov2_llave_de(const ov2_ctx *c, ov2_ref r) {
    const ov2_trozo *t = &c->tr[r.t];
    ov2_llave m = {INFINITY, INFINITY, INFINITY, INFINITY, INFINITY, t->g0 + r.s, r};
    for (int i = t->sub_ini[r.s]; i < t->sub_ini[r.s + 1]; i++) {
        const ov2_arista *e = &t->e[i];
        ov2_llave v = {e->yt, e->xt, e->yb, e->xb, e->dir, m.gid, r};
        if (ov2_cmp_llave(&v, &m) < 0) m = v;
    }
    return m;
}

/* Grueso: no es fino o está unido a uno que no lo es (gruesa: por raíz de componente). */
static inline bool ov2_grueso(const ov2_trozo *t, int s, int *padre, const uint8_t *gruesa) {
    return !t->fino[s] || (padre && gruesa[ov2_raiz(padre, t->g0 + s)]);
}

/* Grupos y gruesos (ver la cabecera). padre: piezas contiguas (ov2_union), o NULL. Los gruesos los pinta K0 (*k0,
 * *nk0: sus aristas, ordenadas por fila). Las componentes de varias piezas finas son un grupo cada una; los demás
 * contornos, capa propia. Sin grupos ni gruesos no se reserva nada (t->grupo NULL). false sin memoria. */
static bool ov2_grupos(ov2_ctx *c, int *padre, int nc, bp_edge **k0, int *nk0) {
    *k0 = NULL;
    *nk0 = 0;
    /* id: tamaño de cada componente en su raíz; luego, número de grupo de las de varias piezas finas, o -1 */
    int *id = padre ? (int *)OV2_CALLOC((size_t)nc, sizeof(int)) : NULL;
    uint8_t *gruesa = padre ? (uint8_t *)OV2_CALLOC((size_t)nc, 1) : NULL;
    ov2_llave *ll = NULL;
    long ng = 0, neg = 0, nm = 0;
    int ngf = 0;
    if (padre && (!id || !gruesa)) goto sin_memoria;
    if (padre) {
        for (int ti = 0; ti < c->ntr; ti++)
            for (int s = 0; s < c->tr[ti].ncont; s++) {
                const int r = ov2_raiz(padre, c->tr[ti].g0 + s);
                id[r]++;
                if (!c->tr[ti].fino[s]) gruesa[r] = 1;
            }
    }
    for (int ti = 0; ti < c->ntr; ti++) {
        const ov2_trozo *t = &c->tr[ti];
        for (int s = 0; s < t->ncont; s++) {
            const int gid = t->g0 + s, r = padre ? ov2_raiz(padre, gid) : gid;
            if (ov2_grueso(t, s, padre, gruesa)) {
                ng++;
                neg += t->sub_ini[s + 1] - t->sub_ini[s];
            } else if (padre && id[r] >= 2) {
                nm++;
                ngf += r == gid;
            }
        }
    }
    if (ng == 0 && ngf == 0) {
        free(id);
        free(gruesa);
        return true;
    }
    if (padre) {
        int g = 0;
        for (int i = 0; i < nc; i++)
            if (padre[i] == i) id[i] = (id[i] >= 2 && !gruesa[i]) ? g++ : -1;
    }
    if (ng > 0) {
        bp_edge *E = neg < (1L << 30) ? (bp_edge *)OV2_MALLOC((size_t)(neg > 0 ? neg : 1) * sizeof(bp_edge)) : NULL;
        if (!E) goto sin_memoria;
        int n = 0;
        for (int ti = 0; ti < c->ntr; ti++) {
            const ov2_trozo *t = &c->tr[ti];
            for (int s = 0; s < t->ncont; s++) {
                if (!ov2_grueso(t, s, padre, gruesa)) continue;
                for (int i = t->sub_ini[s]; i < t->sub_ini[s + 1]; i++) {
                    const ov2_arista *e = &t->e[i];
                    E[n++] = (bp_edge){(float)e->yt, e->dir > 0.0f ? (float)e->yb : -(float)e->yb, (float)e->xt,
                                       (float)e->dxdy};
                }
            }
        }
        bp_edge *o = n > 1 ? ordenar_aristas(E, n) : E;
        if (!o) { free(E); goto sin_memoria; }
        *k0 = o;
        *nk0 = n;
    }
    const int ngr = ngf;
    for (int ti = 0; ti < c->ntr; ti++)
        if (!(c->tr[ti].grupo = (int *)OV2_MALLOC(((size_t)c->tr[ti].ncont + 1u) * sizeof(int)))) goto sin_memoria;
    c->gr_ini = (int *)OV2_CALLOC((size_t)ngr + 1u, sizeof(int));
    c->gr_cab = (int *)OV2_MALLOC(((size_t)ngr + 1u) * sizeof(int));
    c->gr_m = (ov2_ref *)OV2_MALLOC(((size_t)nm + 1u) * sizeof(ov2_ref));
    ll = (ov2_llave *)OV2_MALLOC(((size_t)nm + 1u) * sizeof(ov2_llave));
    if (!c->gr_ini || !c->gr_cab || !c->gr_m || !ll) goto sin_memoria;
    /* contorno -> grupo, y cuántos miembros tiene cada grupo (gr_ini[g + 1]) y cuál es el primero */
    for (int ti = 0; ti < c->ntr; ti++) {
        ov2_trozo *t = &c->tr[ti];
        for (int s = 0; s < t->ncont; s++) {
            int g = OV2_PROPIA;
            if (ov2_grueso(t, s, padre, gruesa)) g = OV2_K0;
            else if (padre && id[ov2_raiz(padre, t->g0 + s)] >= 0) g = id[ov2_raiz(padre, t->g0 + s)];
            t->grupo[s] = g;
            if (g < 0) continue;
            if (c->gr_ini[g + 1]++ == 0) c->gr_cab[g] = t->g0 + s;
            t->otras[s] = 0xFFFFu;   /* sin capas directas en P: el grupo es una sola capa */
        }
    }
    for (int g = 0; g < ngr; g++) c->gr_ini[g + 1] += c->gr_ini[g];
    /* miembros de cada grupo en orden canónico */
    for (int ti = 0; ti < c->ntr; ti++)
        for (int s = 0; s < c->tr[ti].ncont; s++) {
            const int g = c->tr[ti].grupo[s];
            if (g >= 0) ll[c->gr_ini[g]++] = ov2_llave_de(c, (ov2_ref){ti, s});
        }
    for (int g = ngr; g > 0; g--) c->gr_ini[g] = c->gr_ini[g - 1];
    c->gr_ini[0] = 0;
    for (int g = 0; g < ngr; g++) {
        const int a = c->gr_ini[g], b = c->gr_ini[g + 1];
        qsort(ll + a, (size_t)(b - a), sizeof(ov2_llave), ov2_cmp_llave);
        for (int j = a; j < b; j++) c->gr_m[j] = ll[j].r;
    }
    c->ngr = ngr;
    free(ll);
    free(id);
    free(gruesa);
    return true;
sin_memoria:
    for (int ti = 0; ti < c->ntr; ti++) {
        free(c->tr[ti].grupo);
        c->tr[ti].grupo = NULL;
    }
    free(c->gr_ini);
    free(c->gr_cab);
    free(c->gr_m);
    c->gr_ini = c->gr_cab = NULL;
    c->gr_m = NULL;
    free(*k0);
    *k0 = NULL;
    *nk0 = 0;
    free(ll);
    free(id);
    free(gruesa);
    return false;
}

/* true: pintado (o nada que pintar). false: no aplica o falta memoria, y la superficie no se ha tocado. */
static bool ov2_rellenar(const bp_path *path, bp_mat ctm, bool even_odd,
                         float r, float g, float b, float a, bp_blend_mode bm,
                         const uint8_t *clip_mask, bp_surface *surf, int num_threads) {
    const int w = surf->w, h = surf->h;
    if (w <= 0 || h <= 0 || h > 65535 || w > (1 << 26)) return false;
    /* capas: regla no nula, alfa 1 y modo normal */
    if (even_odd || a < 1.0f || bm != BP_BM_NORMAL || !ov2_caro(path, ctm, h)) return false;
    if (!OV2_CAPAS) return false;

    ov2_ctx c;
    memset(&c, 0, sizeof(c));
    c.path = path; c.ctm = ctm; c.w = w; c.h = h;
    c.r = r; c.g = g; c.b = b; c.a = a; c.bm = bm;
    c.clip = clip_mask; c.surf = surf;
    atomic_init(&c.fallo, 0);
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
    /* capas: todos los contornos con área del mismo signo, salvo una área suelta, y alguno fino; si no, K0 */
    long finos = 0;
    int nc = 0;
    double area[2] = {0.0, 0.0};
    for (int i = 0; i < c.ntr; i++) {
        ov2_trozo *t = &c.tr[i];
        t->g0 = nc;
        nc += t->ncont;
        for (int s = 0; s < t->ncont; s++) finos += t->fino[s];
        area[0] += t->area[0];
        area[1] += t->area[1];
    }
    if ((area[0] < area[1] ? area[0] : area[1]) > OV2_AREA_SUELTA || finos == 0) { ov2_liberar(&c); return false; }
    bp_edge *k0 = NULL;
    int nk0 = 0;
    int *padre = ov2_union(&c, nc, nt);
    const bool grupos = ov2_grupos(&c, padre, nc, &k0, &nk0);
    free(padre);
    if (!grupos) { ov2_liberar(&c); return false; }
    c.nfr = (h + KRIPTA_OV2_FILAS - 1) / KRIPTA_OV2_FILAS;
    /* Un hueco por hilo, todos reservados ANTES de pintar: cada franja toma uno libre y lo devuelve al acabar
     * (el contenido no depende de qué hueco sea: se limpia). Si no hay memoria para todos, menos hilos (hasta
     * uno); si ni para uno, se devuelve false con la superficie intacta y sigue la barrida de K0. */
    c.hueco = ((ov2_od(w + 2) + 2 * (size_t)KRIPTA_OV2_FILAS * (size_t)(w + 2) + 2 * (size_t)KRIPTA_OV2_FILAS * (size_t)(w + 2)) + 1u) & ~(size_t)1u; /* par: cada hueco empieza alineado para las rampas (double) */
    int nh = nt < c.nfr ? nt : c.nfr;
    while (nh > 0 && !(c.buf = (float *)OV2_CALLOC((size_t)nh * c.hueco, sizeof(float)))) nh /= 2;
    double *cf = (double *)OV2_MALLOC((size_t)c.nfr * (sizeof(double) + sizeof(int)));
    if (!c.buf || !cf) { free(c.buf); free(cf); free(k0); ov2_liberar(&c); return false; }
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
    if (k0) {
        /* los gruesos, antes que las capas finas */
        float y0 = (float)h, y1 = 0.0f;
        for (int i = 0; i < nk0; i++) {
            y0 = k0[i].ymin < y0 ? k0[i].ymin : y0;
            y1 = bp_edge_ymax(&k0[i]) > y1 ? bp_edge_ymax(&k0[i]) : y1;
        }
        const int ky0 = (int)floorf(y0), ky1 = (int)ceilf(y1);
        if (ky0 < ky1) k0_barrer(&(scanline_fill_task){k0, nk0, NULL, 0, false, ky0, ky1 < h ? ky1 : h, w,
                                                       surf, clip_mask, NULL, r, g, b, a, bm}, nt);
        free(k0);
    }
    ov2_repartir(ov2_franja, &c, c.nfr, nh);
    free(c.buf);
    free(cf);
    ov2_liberar(&c);
    return true;
}

#endif /* BP_OV2_INC */
