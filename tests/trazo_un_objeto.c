/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de que un trazo se compone como un solo objeto (Kripta Studios; ISO 32000-1, 8.5.3.1, 11.3.3 y 11.7.4.4): su forma
 * es la unión de sus tramos, uniones y remates, y la opacidad y el modo de fusión se aplican una vez a esa forma. Donde el
 * trazo se pisa a sí mismo (las uniones redondas de una curva de muchos puntos, un cruce, dos subtrayectos que se cortan) y
 * donde dos de sus piezas se tocan (un inglete y los tramos que une) el color es el mismo que en el resto: fondo · (1 - CA) +
 * color · CA, o fondo · color con Multiply. Tenga los puntos que tenga.
 *
 * La referencia se calcula aquí, sin el motor: la distancia de cada píxel al trayecto dice si está bien dentro del trazo,
 * bien fuera o en el borde, que no se mira. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>

#define LADO 200
#define PI 3.14159265358979323846

static const double fondo[3] = {0.93, 0.90, 0.80}, tinta[3] = {0.80, 0.20, 0.20};

typedef struct punto {
    double x, y;
} punto;

typedef enum { ONDA, LAZO, ANILLO, TRAMA, ZIGZAG } forma;

typedef struct caso {
    const char *nombre;
    forma f;
    int puntos;         /* del trayecto; en la trama, rectas */
    double w;           /* grosor */
    int remate, junta;
    const char *estado; /* /A5: CA 0.5; /MU: Multiply con CA 1; /MA: Multiply con CA 0.5 */
    const char *guion;  /* NULL: continuo */
    bool recorte;       /* solo se ve en un rectángulo */
} caso;

static const caso casos[] = {
    {"redondo, 100 puntos", ONDA, 100, 6, 1, 1, "A5", NULL, false},
    {"redondo, 511 puntos", ONDA, 511, 6, 1, 1, "A5", NULL, false},
    {"redondo, 512 puntos", ONDA, 512, 6, 1, 1, "A5", NULL, false},
    {"redondo, 513 puntos", ONDA, 513, 6, 1, 1, "A5", NULL, false},
    {"redondo, 5000 puntos", ONDA, 5000, 6, 1, 1, "A5", NULL, false},
    {"remate redondo e inglete, se cruza", LAZO, 3000, 6, 1, 0, "A5", NULL, false},
    {"a tope y unión redonda, se cruza", LAZO, 3000, 6, 0, 1, "A5", NULL, false},
    {"cuadrado y bisel, se cruza", LAZO, 3000, 6, 2, 2, "A5", NULL, false},
    {"redondo, se cruza", LAZO, 3000, 6, 1, 1, "A5", NULL, false},
    {"redondo, cerrado de 600 puntos", ANILLO, 600, 6, 1, 1, "A5", NULL, false},
    {"Multiply, 300 puntos", LAZO, 300, 6, 1, 1, "MU", NULL, false},
    {"Multiply, 3000 puntos", LAZO, 3000, 6, 1, 1, "MU", NULL, false},
    {"Multiply con CA 0.5, cuadrado y bisel", LAZO, 3000, 6, 2, 2, "MA", NULL, false},
    {"con guiones, se cruza", LAZO, 3000, 6, 1, 1, "A5", "[14 9] 0 d", false},
    {"con guiones a tope, 5000 puntos", ONDA, 5000, 6, 0, 0, "A5", "[7 5] 2 d", false},
    {"dentro de un recorte", LAZO, 3000, 6, 1, 1, "A5", NULL, true},
    {"100 rectas que se cruzan", TRAMA, 100, 4, 0, 0, "A5", NULL, false},
    {"100 rectas redondas que se cruzan", TRAMA, 100, 4, 1, 1, "A5", NULL, false},
    {"de 1,7 píxeles, redondo", LAZO, 3000, 1.7, 1, 1, "A5", NULL, false},
    {"cuadrado e inglete, en zigzag", ZIGZAG, 5, 8, 2, 0, "A5", NULL, false},
    {"Multiply, redondo e inglete, en zigzag", ZIGZAG, 5, 8, 1, 0, "MU", NULL, false},
};
#define CASOS ((int)(sizeof(casos) / sizeof(casos[0])))

static const double recorte[4] = {40.25, 30.5, 150.75, 120.5}; /* x0, y0, x1, y1 */

/* El trayecto del caso: los puntos de cada subtrayecto seguidos, y dónde acaba cada uno. Devuelve cuántos subtrayectos. */
static int trayecto(const caso *c, punto **p, int **fin, bool *cerrado) {
    const int n = c->f == TRAMA ? 2 * c->puntos : c->puntos, subs = c->f == TRAMA ? c->puntos : 1;
    *p = (punto *)malloc((size_t)n * sizeof(punto));
    *fin = (int *)malloc((size_t)subs * sizeof(int));
    if (!*p || !*fin) exit(2);
    *cerrado = c->f == LAZO || c->f == ANILLO;
    for (int i = 0; i < c->puntos; i++) {
        const double t = (double)i / (c->puntos - 1), u = 2 * PI * i / c->puntos;
        if (c->f == ONDA) (*p)[i] = (punto){20.3 + 159.4 * t, 100.2 + 60 * sin(2 * PI * 3 * t)};
        else if (c->f == LAZO) (*p)[i] = (punto){100.3 + 80 * sin(3 * u + 0.3), 100.2 + 80 * sin(2 * u)};
        else if (c->f == ANILLO) (*p)[i] = (punto){100.3 + 70 * cos(u), 100.2 + 70 * sin(u)};
        else if (c->f == ZIGZAG) (*p)[i] = (punto){20.3 + 160 * t, i % 2 ? 140.2 : 60.2};
        else if (i % 2 == 0) (*p)[2 * i] = (punto){20.3 + 160 * t, 20.2}, (*p)[2 * i + 1] = (punto){180.3 - 160 * t, 180.2};
        else (*p)[2 * i] = (punto){20.3, 20.2 + 160 * t}, (*p)[2 * i + 1] = (punto){180.3, 100.2 + 40 * sin(7 * t)};
    }
    for (int s = 0; s < subs; s++) (*fin)[s] = c->f == TRAMA ? 2 * s + 2 : n;
    return subs;
}

static double a_la_recta(punto q, punto a, punto b) {
    const double dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
    double t = l2 > 0 ? ((q.x - a.x) * dx + (q.y - a.y) * dy) / l2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return hypot(q.x - a.x - t * dx, q.y - a.y - t * dy);
}

/* En d, la distancia del centro de cada píxel (contado desde arriba) al trayecto, hasta `lejos`; en extremo, si está a menos de
 * `lejos` de un extremo abierto, donde la forma depende del remate. */
static void distancias(const punto *p, const int *fin, int subs, bool cerrado, double lejos, float *d, bool *extremo) {
    for (int i = 0; i < LADO * LADO; i++) d[i] = (float)lejos, extremo[i] = false;
    for (int s = 0, ini = 0; s < subs; ini = fin[s++]) {
        const int n = fin[s] - ini;
        for (int i = 0; i < (cerrado ? n : n - 1); i++) {
            const punto a = p[ini + i], b = p[ini + (i + 1) % n];
            const bool ea = !cerrado && i == 0, eb = !cerrado && i == n - 2;
            const int x0 = (int)floor(fmin(a.x, b.x) - lejos), x1 = (int)ceil(fmax(a.x, b.x) + lejos);
            const int y0 = (int)floor(fmin(a.y, b.y) - lejos), y1 = (int)ceil(fmax(a.y, b.y) + lejos);
            for (int y = y0 < 0 ? 0 : y0; y < y1 && y < LADO; y++) {
                for (int x = x0 < 0 ? 0 : x0; x < x1 && x < LADO; x++) {
                    const punto q = {x + 0.5, y + 0.5};
                    const int k = (LADO - 1 - y) * LADO + x;
                    const double r = a_la_recta(q, a, b);
                    if (r < d[k]) d[k] = (float)r;
                    if ((ea && hypot(q.x - a.x, q.y - a.y) < lejos) || (eb && hypot(q.x - b.x, q.y - b.y) < lejos)) extremo[k] = true;
                }
            }
        }
    }
}

int main(void) {
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < CASOS; i++) poner(&hijas, " %d 0 R", 3 + 2 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 %d %d] /Kids [%s ] /Resources << /ExtGState << /A5 << /CA .5 >> "
               "/MU << /CA 1 /BM /Multiply >> /MA << /CA .5 /BM /Multiply >> >> >> >>", CASOS, LADO, LADO, hijas.b);
    free(hijas.b);
    for (int i = 0; i < CASOS; i++) {
        const caso *c = &casos[i];
        punto *p;
        int *fin;
        bool cerrado;
        const int subs = trayecto(c, &p, &fin, &cerrado);
        texto t = {0};
        poner(&t, "%g %g %g rg 0 0 %d %d re f ", fondo[0], fondo[1], fondo[2], LADO, LADO);
        if (c->recorte) poner(&t, "%g %g %g %g re W n ", recorte[0], recorte[1], recorte[2] - recorte[0], recorte[3] - recorte[1]);
        poner(&t, "/%s gs %g %g %g RG %g w %d J %d j %s ", c->estado, tinta[0], tinta[1], tinta[2], c->w, c->remate, c->junta,
              c->guion ? c->guion : "");
        for (int s = 0, k = 0; s < subs; s++) {
            for (int primero = k; k < fin[s]; k++) poner(&t, "%.4f %.4f %s ", p[k].x, p[k].y, k == primero ? "m" : "l");
            if (cerrado) poner(&t, "h ");
        }
        poner(&t, "S");
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", 4 + 2 * i);
        pdf_contenido(&o, t.b);
        free(t.b);
        free(p);
        free(fin);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t im[LADO * LADO * 4];
    static float dist[LADO * LADO];
    static bool extremo[LADO * LADO];
    for (int i = 0; i < CASOS; i++) {
        const caso *c = &casos[i];
        punto *p;
        int *fin;
        bool cerrado;
        const int subs = trayecto(c, &p, &fin, &cerrado);
        /* Lo que el trazo puede apartarse de su eje: medio grosor, o su diagonal con remate cuadrado. Las curvas son tan
         * suaves que el inglete no sobresale; el del zigzag, de 53 grados, llega a 2,24 veces el medio grosor (8.4.3.5). */
        const double h = c->w / 2, fuera = h * (c->f == ZIGZAG ? 2.3 : c->remate == 2 ? 1.4143 : 1.0) + 1.0, lejos = fuera + h + 2.0;
        distancias(p, fin, subs, cerrado, lejos, dist, extremo);
        free(p);
        free(fin);
        const bool mult = c->estado[0] == 'M';
        const double ca = c->estado[1] == 'U' ? 1.0 : 0.5;
        int e[3], f[3];
        for (int j = 0; j < 3; j++) {
            f[j] = (int)lround(255 * fondo[j]);
            e[j] = (int)lround(255 * (fondo[j] * (1 - ca) + (mult ? fondo[j] * tinta[j] : tinta[j]) * ca));
        }
        dibujar_igual(d, i, LADO, im);
        int dentro = 0, mal_dentro = 0, mal_fuera = 0, oscuros = 0, peor = 0, px = 0, py = 0;
        for (int y = 0; y < LADO; y++) {
            for (int x = 0; x < LADO; x++) {
                const int k = y * LADO + x;
                const uint8_t *v = im + 4 * k;
                const double cx = x + 0.5, cy = LADO - (y + 0.5);
                const bool visible = !c->recorte || (cx > recorte[0] + 1 && cx < recorte[2] - 1 && cy > recorte[1] + 1 && cy < recorte[3] - 1);
                const bool tapado = c->recorte && (cx < recorte[0] - 1 || cx > recorte[2] + 1 || cy < recorte[1] - 1 || cy > recorte[3] + 1);
                /* Dentro: el píxel entero, con su media diagonal, cabe en el trazo. */
                const bool es_dentro = !c->guion && visible && dist[k] <= h - 0.75 && !(extremo[k] && c->remate != 1);
                const bool es_fuera = tapado || dist[k] >= fuera;
                int err_d = 0, err_f = 0;
                bool oscuro = false;
                for (int j = 0; j < 3; j++) {
                    err_d = abs(v[j] - e[j]) > err_d ? abs(v[j] - e[j]) : err_d;
                    err_f = abs(v[j] - f[j]) > err_f ? abs(v[j] - f[j]) : err_f;
                    oscuro = oscuro || v[j] < e[j] - 2 || v[j] > f[j] + 1; /* ningún píxel lleva el trazo dos veces */
                }
                dentro += es_dentro;
                oscuros += oscuro;
                if (es_dentro && err_d > 2) mal_dentro++;
                if (es_fuera && err_f > 1) mal_fuera++;
                if ((es_dentro && err_d > peor) || (oscuro && peor == 0)) peor = es_dentro ? err_d : 1, px = x, py = y;
            }
        }
        COMPROBAR(c->guion || dentro > (c->w < 3 ? 30 : 150), "%s: solo %d píxeles dentro del trazo", c->nombre, dentro);
        COMPROBAR(mal_dentro == 0, "%s: %d píxeles de dentro no son (%d, %d, %d); el peor, (%d, %d) = (%d, %d, %d)", c->nombre,
                  mal_dentro, e[0], e[1], e[2], px, py, im[4 * (py * LADO + px)], im[4 * (py * LADO + px) + 1],
                  im[4 * (py * LADO + px) + 2]);
        COMPROBAR(mal_fuera == 0, "%s: %d píxeles de fuera no son del fondo", c->nombre, mal_fuera);
        COMPROBAR(oscuros == 0, "%s: %d píxeles más oscuros que el trazo o más claros que el fondo, como (%d, %d)", c->nombre,
                  oscuros, px, py);
        if (c->guion) { /* y los guiones se ven: alguno llega al color del trazo, y entre ellos queda fondo sobre el eje */
            int llenos = 0, huecos = 0;
            for (int k = 0; k < LADO * LADO; k++) {
                if (dist[k] > 1.0) continue;
                llenos += abs(im[4 * k + 1] - e[1]) <= 2;
                huecos += abs(im[4 * k + 1] - f[1]) <= 1;
            }
            COMPROBAR(llenos > 100 && huecos > 30, "%s: %d píxeles del eje con el color del trazo y %d con el del fondo", c->nombre,
                      llenos, huecos);
        }
    }
    bp_close(d);
    pdf_liberar(&o);
    return resultado("un trazo, un objeto");
}
