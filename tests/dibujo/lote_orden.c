/* SPDX-License-Identifier: AGPL-3.0-only */
/* Por ventanas, un relleno que tapa lo que se ve de una fila tiene que taparla también fuera (c1_ruta_llega). Aquí se pregunta directamente:
 * lo que responde es lo mismo que ordenando en cada subfila todos los cortes, y el trabajo, contado y no medido con el reloj, no crece con el
 * cuadrado de las puntas aunque vengan en el peor orden. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "dibujo/bp_rast.c"
#include "prueba.h"

enum { ANCHO = 500, ALTO = 1000, FILAS = 16, PUNTAS = 248 };

static uint64_t semilla = 20261230;
static double azar(void) {
    semilla = semilla * 6364136223846793005ull + 1442695040888963407ull;
    return (double)(semilla >> 33) / 2147483648.0;
}
static int entre(int a, int b) { return a + (int)(azar() * (b - a + 1)); }

/* Un relleno guardado en un lote, como lo deja bp_c1_meter_ruta. */
typedef struct {
    struct { bp_pt pts[C1_MIRA_PUNTOS]; bp_subpath subs[4]; } arena;
    bp_c1_lote l;
    c1_op o;
} caso;

static void preparar(caso *k, const int *puntos, int subs, bool eo, float vx0, float vx1) {
    memset(&k->l, 0, sizeof(k->l));
    memset(&k->o, 0, sizeof(k->o));
    k->l.w = ANCHO;
    k->l.h = ALTO;
    k->l.x.arena = (uint8_t *)&k->arena;
    k->o.tipo = C1_RUTA;
    k->o.mira = true;
    k->o.eo = eo;
    k->o.ctm = (bp_mat){1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
    k->o.vx0 = vx0;
    k->o.vx1 = vx1;
    k->o.o_subs = offsetof(__typeof__(k->arena), subs);
    k->o.nsubs = subs;
    for (int s = 0; s < subs; s++) {
        k->arena.subs[s] = (bp_subpath){k->o.npts, (uint32_t)puntos[s] | BP_SUB_CLOSED_BIT};
        k->o.npts += puntos[s];
    }
}

/* La respuesta por definición: todos los cortes de cada subfila, ordenados. */
typedef struct { double x; int d; } corte;
static int por_x(const void *p, const void *q) {
    const double a = ((const corte *)p)->x, b = ((const corte *)q)->x;
    return (a > b) - (a < b);
}
static bool cubre(const caso *k, double yc) {
    const c1_op *o = &k->o;
    const double a = o->vx0 < 0.0f ? (double)o->vx0 : ANCHO - 0.5, b = o->vx1 > (float)ANCHO ? (double)o->vx1 : 0.5, e = 1e-4;
    corte c[C1_MIRA_PUNTOS];
    int n = 0;
    for (int s = 0; s < o->nsubs; s++) {
        const bp_pt *p = k->arena.pts + k->arena.subs[s].start;
        const int m = BP_SUB_COUNT(&k->arena.subs[s]);
        for (int i = 0; i < m; i++) {
            const bp_pt u = p[i], v = p[i + 1 < m ? i + 1 : 0];
            if ((u.y <= yc) != (v.y <= yc)) c[n++] = (corte){u.x + (v.x - u.x) * ((yc - u.y) / (v.y - u.y)), u.y <= yc ? 1 : -1};
        }
    }
    qsort(c, (size_t)n, sizeof(corte), por_x);
    double desde = 0.0;
    for (int i = 0, vueltas = 0; i < n;) {
        const double x = c[i].x;
        const bool antes = o->eo ? (vueltas & 1) != 0 : vueltas != 0;
        for (; i < n && c[i].x <= x + e; i++) vueltas += c[i].d;
        const bool ahora = o->eo ? (vueltas & 1) != 0 : vueltas != 0;
        if (!antes && ahora) desde = x;
        else if (antes && !ahora && desde <= a + e && x >= b - e) return true;
    }
    return false;
}
static bool llega(const caso *k, int lo, int hi) {
    for (int f = 4 * lo; f < 4 * hi; f++) {
        if (!cubre(k, 0.25 * f + 0.125) && !cubre(k, 0.25 * f + 0.249) && !cubre(k, 0.25 * f + 0.001)) return false;
    }
    return true;
}

/* Todas las filas, como en el lote: de una vez si se puede y si no, por franjas, primero la franja entera y luego fila a fila. Devuelve
 * cuántas filas tapa; pasos, el trabajo. */
static int tapadas(caso *k, int64_t *pasos) {
    int n = 0;
    c1_cortan T;
    T.pasos = 0;
    k->o.y1 = ALTO;
    c1_mira_entera(&k->l, &k->l.x, &k->o, &T);
    *pasos += T.pasos;
    if (!k->o.mira) return k->o.corta ? 0 : ALTO;
    for (int lo = 0; lo < ALTO; lo += FILAS) {
        c1_cortan A;
        A.lo = lo;
        A.hi = lo + FILAS < ALTO ? lo + FILAS : ALTO;
        A.n = -1;
        A.pasos = 0;
        if (c1_ruta_llega(&k->l, &k->o, A.lo, A.hi, &A)) {
            n += A.hi - A.lo;
        } else {
            for (int y = A.lo; y < A.hi; y++) n += c1_ruta_llega(&k->l, &k->o, y, y + 1, &A);
        }
        *pasos += A.pasos;
    }
    return n;
}

/* Rellenos al azar, con cortes pegados a los dos extremos de lo que hay que cubrir y unos a otros: la respuesta, fila a fila y por franjas. */
static void iguales(caso *k) {
    int si = 0, no = 0, mal = 0, enteras[2] = {0, 0};
    for (int v = 0; v < 8000; v++) {
        const float vx0 = v % 3 == 1 ? 0.0f : (float)(-1.0 - 300.0 * azar()), vx1 = v % 3 == 2 ? 0.0f : (float)(ANCHO + 1.0 + 300.0 * azar());
        const double lejos = v % 7 == 0 ? 1e14 : v % 7 == 1 ? 1e300 : 2000.0, a = vx0 < 0.0f ? (double)vx0 : ANCHO - 0.5, b = vx1 > ANCHO ? (double)vx1 : 0.5;
        int puntos[4];
        const int subs = entre(1, 4), lo = 32;
        for (int s = 0, n = 0; s < subs; s++) {
            puntos[s] = entre(0, 3) ? entre(3, 8) : entre(3, 64);
            const bool caja = entre(0, 2) > 0; /* una que lo cubre: sin ella casi todas las respuestas son que no */
            if (caja) puntos[s] = 4;
            const bool vuelta = entre(0, 1), lado = entre(0, 1);
            for (int i = 0; i < puntos[s]; i++) {
                bp_pt *p = &k->arena.pts[n++];
                const int cual = entre(0, 5);
                const double cerca = (cual & 1 ? a : b) + (cual < 4 ? 0.3e-4 * entre(-12, 12) : 0.3 * (azar() - 0.5));
                p->x = caja ? ((i == 1 || i == 2) != vuelta ? b + 3e-4 * azar() + (i & 1) : a - 3e-4 * azar() - (i & 1)) : entre(0, 2) ? cerca : lejos * (azar() - 0.5);
                if (v & 1) p->x = (caja ? (i == 1 || i == 2) != vuelta : lado) ? b + 0.11 + 300.0 * azar() : a - 0.11 - 300.0 * azar(); /* nada entra */
                p->y = caja ? (i < 2 ? -5.0 : ALTO + 5.0) : entre(0, 3) ? lo + FILAS * (1.5 * azar() - 0.25) : entre(0, 1) ? -1e3 : 1e4;
            }
        }
        /* Aristas larguísimas, con un extremo a cada lado, que pasan por cualquier sitio de las filas o cerca de ellas */
        for (int s = 0, n = 0; s < subs && v % 4 == 2; n += puntos[s++]) {
            for (int i = 0; i + 1 < puntos[s] && puntos[s] != 4; i += 2) {
                const double x = entre(0, 1) ? (entre(0, 1) ? a : b) + 0.3 * (azar() - 0.5) : 2000.0 * (azar() - 0.5), y = lo + FILAS * (3.0 * azar() - 1.0);
                const double dx = 1e9 * (azar() - 0.5), dy = 1e9 * (azar() - 0.5);
                k->arena.pts[n + i] = (bp_pt){x - dx, y - dy};
                k->arena.pts[n + i + 1] = (bp_pt){x + dx, y + dy};
            }
        }
        preparar(k, puntos, subs, v % 5 == 0, vx0, vx1);
        c1_cortan A;
        A.lo = lo;
        A.hi = lo + FILAS;
        A.n = -1;
        A.pasos = 0;
        bool todas = true, alguna = false;
        for (int y = lo; y < lo + FILAS; y++) {
            const bool es = llega(k, y, y + 1);
            mal += c1_ruta_llega(&k->l, &k->o, y, y + 1, &A) != es;
            todas = todas && es;
            alguna = alguna || es;
            si += es;
            no += !es;
        }
        A.n = -1;
        mal += c1_ruta_llega(&k->l, &k->o, lo, lo + FILAS, &A) != todas;
        k->o.y0 = lo;
        k->o.y1 = lo + FILAS;
        c1_mira_entera(&k->l, &k->l.x, &k->o, &A);
        if (k->o.mira) continue;
        enteras[k->o.corta]++;
        mal += k->o.corta ? alguna : !todas;
    }
    COMPROBAR(mal == 0, "%d respuestas distintas", mal);
    COMPROBAR(si > 9000 && no > 9000, "la prueba no prueba: %d que sí y %d que no", si, no);
    COMPROBAR(enteras[0] > 100 && enteras[1] > 100, "la prueba no prueba: de una vez, %d que sí y %d que no", enteras[0], enteras[1]);
}

/* Coordenadas que se salen de lo que cabe en un double al pasar a la página: la respuesta da igual, pero tiene que llegar. */
static void enormes(caso *k) {
    for (int v = 0; v < 2000; v++) {
        const int puntos[1] = {entre(3, 40)};
        for (int i = 0; i < puntos[0]; i++) {
            const double g = 1.7e308 * (entre(0, 1) ? 1.0 : -1.0);
            k->arena.pts[i] = (bp_pt){entre(0, 1) ? g : 600.0 * azar(), entre(0, 1) ? g : ALTO * azar()};
        }
        preparar(k, puntos, 1, v & 1, v % 3 == 1 ? 0.0f : -200.0f, v % 3 == 2 ? 0.0f : 800.0f);
        k->o.ctm.a = k->o.ctm.d = 2.5;
        int64_t p = 0;
        const int n = tapadas(k, &p);
        COMPROBAR(n >= 0 && n <= ALTO, "tapa %d filas", n);
    }
}

/* Un peine de aristas de arriba abajo entre x0 y x1, en el orden dado; el otro borde del relleno, en fuera. */
enum { SEGUIDAS, AL_REVES, MEZCLADAS, CRUZADAS };
static void peine(caso *k, double fuera, double x0, double x1, int orden, int cajas, float vx0, float vx1) {
    int puntos[4] = {0}, n = 0;
    for (int s = 0; s < cajas; s++, n += 4) {
        const bp_pt q[4] = {{-900.0, -50.0}, {1900.0, -50.0}, {1900.0, ALTO + 50.0}, {-900.0, ALTO + 50.0}};
        memcpy(k->arena.pts + n, q, sizeof(q));
        puntos[s] = 4;
    }
    int cual[PUNTAS - 4];
    const int m = PUNTAS - 4; /* par: el peine acaba en el lado en que empieza */
    for (int i = 0; i < m; i++) cual[i] = orden == AL_REVES ? m - 1 - i : i;
    for (int i = m - 1; orden == MEZCLADAS && i > 0; i--) {
        const int j = entre(0, i), t = cual[i];
        cual[i] = cual[j];
        cual[j] = t;
    }
    k->arena.pts[n++] = (bp_pt){fuera, -50.0};
    for (int i = 0; i < m; i++) {
        const int c = orden == CRUZADAS && (i & 1) ? m - 1 - cual[i] : cual[i];
        k->arena.pts[n++] = (bp_pt){x0 + (x1 - x0) * c / m, i & 1 ? ALTO + 50.0 : -50.0};
    }
    k->arena.pts[n++] = (bp_pt){fuera, ALTO + 50.0};
    puntos[cajas] = m + 2;
    preparar(k, puntos, cajas + 1, false, vx0, vx1);
}

int main(void) {
    static caso k;
    iguales(&k);
    enormes(&k);
    static const char *const nombre[] = {"seguidas", "al revés", "mezcladas", "cruzadas"};
    const int franjas = (ALTO + FILAS - 1) / FILAS;
    for (int orden = SEGUIDAS; orden <= CRUZADAS; orden++) {
        int64_t p = 0;
        int n;
        /* Las puntas, más allá de lo que hay que cubrir: basta con mirarlas una vez. */
        static const double lejos[3] = {1.0, 1e9, 1e200};
        for (int i = 0; i < 3; i++) {
            peine(&k, -50.0, 900.0 * lejos[i], 950.0 * lejos[i], orden, 0, 0.0f, 875.0f);
            n = tapadas(&k, &p);
            COMPROBAR(n == ALTO, "%s, a la derecha: tapa %d filas", nombre[orden], n);
            peine(&k, 550.0, -450.0 * lejos[i], -400.0 * lejos[i], orden, 0, -375.0f, 0.0f);
            n = tapadas(&k, &p);
            COMPROBAR(n == ALTO, "%s, a la izquierda: tapa %d filas", nombre[orden], n);
        }
        COMPROBAR(p <= 6 * PUNTAS * 4, "%s, fuera: %lld pasos", nombre[orden], (long long)p);
        /* Inclinadas y larguísimas: cada una empieza a un lado y acaba al otro, pero pasa lejos de la página. Tampoco hay que ordenarlas. */
        static const double largas[3] = {1e6, 1e9, 1e12};
        for (int i = 0; i < 6; i++) {
            const double g = largas[i / 2], lado = i & 1 ? -1.0 : 1.0; /* por la derecha y por la izquierda */
            p = 0;
            peine(&k, 0.0, -0.5 * g, 0.5 * g, orden, 2, 0.0f, 875.0f);
            for (bp_pt *q = k.arena.pts + 8; q < k.arena.pts + k.o.npts; q++) { /* las 8 primeras puntas son las dos cajas */
                const bool arriba = q->y < 0.0;
                *q = (bp_pt){q->x + lado * (arriba ? 3.0 * g : -g), arriba ? -g : g};
            }
            n = tapadas(&k, &p);
            COMPROBAR(n == ALTO, "%s, larguísimas: tapa %d filas", nombre[orden], n);
            COMPROBAR(p <= 6 * PUNTAS, "%s, larguísimas: %lld pasos", nombre[orden], (long long)p);
        }
        /* Una arista entra por arriba en lo que hay que cubrir: ya no se sabe de una vez, pero sí por franjas. */
        p = 0;
        peine(&k, -50.0, 900.0, 950.0, orden, 0, 0.0f, 875.0f);
        k.arena.pts[1] = (bp_pt){870.0, 5.0};
        n = tapadas(&k, &p);
        int es = 0;
        for (int y = 0; y < ALTO; y++) es += llega(&k, y, y + 1);
        COMPROBAR(n == es && n > ALTO / 2 && n < ALTO, "%s, una entra: tapa %d filas y son %d", nombre[orden], n, es);
        COMPROBAR(p <= 2 * PUNTAS * franjas + 60 * ALTO, "%s, una entra: %lld pasos", nombre[orden], (long long)p);
        /* En medio, y tapado por dos cajas más: hay que mirarlas en cada subfila, pero no ordenarlas cada vez desde el principio. */
        p = 0;
        peine(&k, -50.0, 600.0, 800.0, orden, 2, 0.0f, 875.0f);
        n = tapadas(&k, &p);
        es = 0;
        for (int y = 0; y < ALTO; y++) es += llega(&k, y, y + 1);
        COMPROBAR(n == es && (orden > AL_REVES || n == ALTO), "%s, en medio: tapa %d filas y son %d", nombre[orden], n, es);
        COMPROBAR(p <= 3 * PUNTAS * 4 * ALTO, "%s, en medio: %lld pasos", nombre[orden], (long long)p);
        /* Y sin tapar: no llega en ninguna fila. */
        p = 0;
        peine(&k, -50.0, 600.0, 800.0, orden, 0, 0.0f, 875.0f);
        n = tapadas(&k, &p);
        COMPROBAR(n == 0, "%s, a la vista: tapa %d filas", nombre[orden], n);
        COMPROBAR(p <= 6 * PUNTAS * ALTO, "%s, a la vista: %lld pasos", nombre[orden], (long long)p);
    }
    return resultado("lote_orden");
}
