/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba del borde de los trazos con remate a tope (Kripta Studios; ISO 32000-1, 8.5.3.2 y 11.7.4.4): cada píxel lleva la
 * parte de su área que cubre el trazo, lo que el trazo se pisa a sí mismo no cuenta dos veces y, translúcido, se compone una
 * sola vez. La referencia se calcula aquí, sin el motor. Sale con 0 si todo va bien. */
#include "prueba.h"

#include <math.h>

#define LADO 100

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

/* Lo mismo del anillo de centro c y radio r, con 32 x 32 muestras. */
static double area_anillo(punto c, double r, double w, int x, int y) {
    int dentro = 0;
    for (int i = 0; i < 1024; i++) {
        const double d = hypot(x + (i % 32 + .5) / 32 - c.x, LADO - 1 - y + (i / 32 + .5) / 32 - c.y);
        dentro += fabs(d - r) < w / 2;
    }
    return dentro / 1024.0;
}

typedef struct caso {
    const char *nombre;
    const char *como; /* el trazado de p a q con un vértice en medio; NULL, un anillo */
    punto p, q;       /* en un anillo, el centro y {radio, 0} */
    double w, alfa;
    int tol;
} caso;

#define RECTA "%g %g m %g %g l %g %g l S"
#define VUELTA "%g %g m %g %g l %g %g l h S"
static const caso casos[] = {
    {"oblicua", RECTA, {20.3, 20.2}, {80.7, 55.1}, 5, 1, 2},
    {"casi horizontal", RECTA, {20.3, 40.35}, {80.7, 41.35}, 3.4, 1, 2},
    {"casi vertical", RECTA, {40.3, 20.35}, {41.3, 80.35}, 3.4, 1, 2},
    {"dos píxeles justos", RECTA, {20.3, 20.3}, {80.6, 70.6}, 2, 1, 2},
    {"translúcida", RECTA, {20.3, 20.2}, {80.7, 55.1}, 5, .5, 2},
    {"se sale por los lados", RECTA, {-30.3, 20.2}, {129.7, 80.2}, 6, 1, 2},
    {"se sale, casi horizontal", RECTA, {-90.3, 40.35}, {170.7, 43.35}, 3.4, 1, 2},
    {"vuelve por donde fue", VUELTA, {20.3, 20.2}, {80.7, 55.1}, 5, 1, 2},
    {"vuelve, translúcida", VUELTA, {20.3, 20.2}, {80.7, 55.1}, 5, .5, 2},
    {"anillo", NULL, {50.3, 50.2}, {30.2, 0}, 10, 1, 20},
    {"anillo de hueco pequeño", NULL, {50.3, 50.2}, {20, 0}, 30, 1, 20},
};
#define CASOS ((int)(sizeof(casos) / sizeof(casos[0])))

static void circulo(texto *t, punto c, double r) {
    const double k = r * .5522847498;
    poner(t, "%g %g m %g %g %g %g %g %g c ", c.x + r, c.y, c.x + r, c.y + k, c.x + k, c.y + r, c.x, c.y + r);
    poner(t, "%g %g %g %g %g %g c ", c.x - k, c.y + r, c.x - r, c.y + k, c.x - r, c.y);
    poner(t, "%g %g %g %g %g %g c ", c.x - r, c.y - k, c.x - k, c.y - r, c.x, c.y - r);
    poner(t, "%g %g %g %g %g %g c h S", c.x + k, c.y - r, c.x + r, c.y - k, c.x + r, c.y);
}

/* Muchos tramos cortos en un solo trazo translúcido, que se cruza: se reparte entre hilos y ningún punto pasa del alfa. */
static void enredo(texto *t) {
    poner(t, "/A5 gs 3 w 50 50 m ");
    for (int i = 1; i < 3000; i++) poner(t, "%.3f %.3f l ", 50 + 45 * sin(i * .37), 50 + 45 * cos(i * .2311));
    poner(t, "S");
}

int main(void) {
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i <= CASOS; i++) poner(&hijas, " %d 0 R", 3 + 2 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 100 100] /Kids [%s ] /Resources << /ExtGState << "
               "/A1 << /CA 1 >> /A5 << /CA .5 >> >> >> >>", CASOS + 1, hijas.b);
    free(hijas.b);
    for (int i = 0; i <= CASOS; i++) {
        texto t = {0};
        if (i == CASOS) {
            enredo(&t);
        } else {
            const caso *c = &casos[i];
            poner(&t, "/A%d gs %g w ", c->alfa < 1 ? 5 : 1, c->w);
            if (c->como) poner(&t, c->como, c->p.x, c->p.y, (c->p.x + c->q.x) / 2, (c->p.y + c->q.y) / 2, c->q.x, c->q.y);
            else circulo(&t, c->p, c->q.x);
        }
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", 4 + 2 * i);
        pdf_contenido(&o, t.b);
        free(t.b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static uint8_t im[LADO * LADO * 4], im8[LADO * LADO * 4];
    for (int i = 0; i <= CASOS; i++) {
        const caso *c = i < CASOS ? &casos[i] : NULL;
        const char *nombre = c ? c->nombre : "enredo";
        dibujar(d, i, LADO, LADO, 1, im);
        dibujar(d, i, LADO, LADO, 8, im8);
        COMPROBAR(memcmp(im, im8, sizeof(im)) == 0, "%s: distinta con 1 y con 8 hilos", nombre);
        int peor = 0, px = 0, py = 0, oscuro = 255;
        for (int y = 0; y < LADO; y++) {
            for (int x = 0; x < LADO; x++) {
                const int v = im[(y * LADO + x) * 4];
                if (v < oscuro) oscuro = v;
                if (!c) continue;
                const double a = c->como ? area_recta(c->p, c->q, c->w, x, y) : area_anillo(c->p, c->q.x, c->w, x, y);
                const int e = abs(v - (int)lround(255.0 * (1.0 - a * c->alfa)));
                if (e > peor) peor = e, px = x, py = y;
            }
        }
        if (c) COMPROBAR(peor <= c->tol, "%s: %d niveles de diferencia en (%d, %d); se admiten %d", nombre, peor, px, py, c->tol);
        else COMPROBAR(oscuro >= 126 && oscuro <= 129, "%s: el punto más oscuro es %d, no 127", nombre, oscuro);
    }
    bp_close(d);
    pdf_liberar(&o);
    return resultado("trazos a tope");
}
