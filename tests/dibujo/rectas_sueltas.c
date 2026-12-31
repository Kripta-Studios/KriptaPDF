/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las rectas sueltas con remate a tope (Kripta Studios; ISO 32000-1, 8.4.3.3 y 8.5.3.2): el trazo de un segmento es
 * un rectángulo, y cada píxel lleva la parte de su área que cubre. El motor las pinta por varias rutas (el lienzo diferido,
 * el lote por franjas, una a una con recorte) y todas dan lo mismo, con 1 y con 8 hilos. La referencia se calcula aquí, sin
 * el motor. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>

#define LADO 100
#define TOL 1

typedef struct punto {
    double x, y;
} punto;

/* Los n puntos de p por el lado de `v` en el eje dado (0: x, 1: y), por debajo o por encima. */
static int recortar(const punto *p, int n, int eje, double v, double lado, punto *o) {
    int k = 0;
    for (int i = 0; i < n; i++) {
        const punto a = p[(i + n - 1) % n], b = p[i];
        const double da = lado * (v - (eje ? a.y : a.x)), db = lado * (v - (eje ? b.y : b.x));
        if ((da > 0.0) != (db > 0.0)) {
            const double t = da / (da - db);
            o[k++] = (punto){a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)};
        }
        if (db > 0.0) o[k++] = b;
    }
    return k;
}

/* El área del rectángulo de eje p-q y grosor w dentro del píxel (x, y), contado desde arriba. */
static double area_recta(punto p, punto q, double w, int x, int y) {
    const double l = hypot(q.x - p.x, q.y - p.y), nx = (p.y - q.y) / l * w / 2, ny = (q.x - p.x) / l * w / 2;
    punto a[12] = {{p.x + nx, p.y + ny}, {q.x + nx, q.y + ny}, {q.x - nx, q.y - ny}, {p.x - nx, p.y - ny}}, b[12];
    const double abajo = LADO - 1 - y;
    int n = recortar(a, 4, 0, x + 1, 1.0, b);
    n = recortar(b, n, 0, x, -1.0, a);
    n = recortar(a, n, 1, abajo + 1, 1.0, b);
    n = recortar(b, n, 1, abajo, -1.0, a);
    double s = 0.0;
    for (int i = 0; i < n; i++) s += a[i].x * a[(i + 1) % n].y - a[(i + 1) % n].x * a[i].y;
    return fabs(s) / 2;
}

typedef struct caso {
    const char *nombre;
    punto p, q;
    double w, alfa;
} caso;

static const caso casos[] = {
    {"oblicua", {20.3, 20.2}, {80.7, 55.1}, 5, 1},
    {"oblicua, al revés", {80.7, 55.1}, {20.3, 20.2}, 5, 1},
    {"baja", {20.3, 70.2}, {60.7, 25.1}, 7.3, 1},
    {"casi horizontal", {20.3, 40.35}, {80.7, 41.35}, 3.4, 1},
    {"casi vertical", {40.3, 20.35}, {41.3, 80.35}, 3.4, 1},
    {"dos píxeles justos", {20.3, 20.3}, {80.6, 70.6}, 2, 1},
    {"translúcida", {20.3, 20.2}, {80.7, 55.1}, 5, .5},
    {"más ancha que larga", {48.3, 47.2}, {51.6, 49.9}, 60, 1},
    {"cruza la página", {-500.3, -420.2}, {700.7, 655.1}, 11, 1},
    {"asoma por una esquina", {-10, 12.4}, {12.6, -9}, 6, 1},
    {"horizontal", {20.3, 40.35}, {80.7, 40.35}, 3.4, 1},
    {"horizontal, al revés y translúcida", {80.7, 40.35}, {20.3, 40.35}, 3.4, .5},
    {"horizontal a la rejilla", {20, 40}, {80, 40}, 4, 1},
    {"vertical", {40.37, 20.3}, {40.37, 80.7}, 2.6, 1},
    {"vertical, al revés y translúcida", {40.37, 80.7}, {40.37, 20.3}, 2.6, .5},
    {"horizontal que cruza la página", {-500, 99.3}, {500, 99.3}, 3, 1},
    {"más corta que un píxel", {50.3, 50.4}, {50.7, 50.6}, 2.5, 1},
};
#define CASOS ((int)(sizeof(casos) / sizeof(casos[0])))

/* W vacía el lienzo diferido; con un recorte que abarca la página, las rectas van una a una. */
static const char *const rutas[] = {"", "q 10 10 50 50 re W n Q ", "-50 -50 m 300 -50 l -50 300 l h W n "};
enum { RUTAS = sizeof(rutas) / sizeof(rutas[0]) };

/* Bastantes rectas translúcidas que se cruzan para que se repartan por franjas. */
static void enredo(texto *t) {
    for (int i = 0; i < 400; i++) {
        poner(t, "%g w %.3f %.3f m %.3f %.3f l S ", 2 + i % 7 * .9, 50 + 60 * sin(i * .37), 50 + 60 * cos(i * .2311),
              50 + 60 * sin(i * .91 + 1), 50 + 60 * cos(i * .53 + 2));
    }
}

int main(void) {
    pdf o = {0};
    texto hijas = {0};
    const int paginas = (CASOS + 1) * RUTAS;
    for (int i = 0; i < paginas; i++) poner(&hijas, " %d 0 R", 3 + 2 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 100 100] /Kids [%s ] /Resources << /ExtGState << "
               "/A1 << /CA 1 >> /A5 << /CA .5 >> /A1b << /CA .1 >> >> >> >>", paginas, hijas.b);
    free(hijas.b);
    for (int i = 0; i < paginas; i++) {
        texto t = {0};
        poner(&t, "%s", rutas[i % RUTAS]);
        if (i / RUTAS == CASOS) {
            poner(&t, "/A1b gs ");
            enredo(&t);
        } else {
            const caso *c = &casos[i / RUTAS];
            poner(&t, "/A%d gs %g w %g %g m %g %g l S", c->alfa < 1 ? 5 : 1, c->w, c->p.x, c->p.y, c->q.x, c->q.y);
        }
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", 4 + 2 * i);
        pdf_contenido(&o, t.b);
        free(t.b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t im[RUTAS][LADO * LADO * 4], im8[LADO * LADO * 4], g[2][4 * LADO * LADO * 16];
    for (int i = 0; i <= CASOS; i++) {
        const caso *c = i < CASOS ? &casos[i] : NULL;
        const char *nombre = c ? c->nombre : "enredo";
        for (int k = 0; k < RUTAS; k++) {
            dibujar(d, i * RUTAS + k, LADO, LADO, 1, im[k]);
            dibujar(d, i * RUTAS + k, LADO, LADO, 8, im8);
            COMPROBAR(memcmp(im[k], im8, sizeof(im8)) == 0, "%s, ruta %d: distinta con 1 y con 8 hilos", nombre, k);
            COMPROBAR(memcmp(im[k], im[0], sizeof(im8)) == 0, "%s: distinta por las rutas 0 y %d", nombre, k);
            dibujar(d, i * RUTAS + k, 4 * LADO, 4 * LADO, 1, g[0]); /* más filas, más franjas */
            dibujar(d, i * RUTAS + k, 4 * LADO, 4 * LADO, 8, g[1]);
            COMPROBAR(memcmp(g[0], g[1], sizeof(g[0])) == 0, "%s, ruta %d, grande: distinta con 1 y con 8 hilos", nombre, k);
        }
        if (!c) continue;
        int peor = 0, px = 0, py = 0;
        for (int y = 0; y < LADO; y++) {
            for (int x = 0; x < LADO; x++) {
                const double a = area_recta(c->p, c->q, c->w, x, y);
                const int e = abs(im[0][(y * LADO + x) * 4] - (int)lround(255.0 * (1.0 - a * c->alfa)));
                if (e > peor) peor = e, px = x, py = y;
            }
        }
        COMPROBAR(peor <= TOL, "%s: %d niveles de diferencia en (%d, %d)", nombre, peor, px, py);
    }
    bp_close(d);
    pdf_liberar(&o);
    return resultado("rectas sueltas");
}
